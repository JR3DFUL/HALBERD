// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// HALBERD's Windows installer: newer versions.
//
// GitHub is asked for HALBERD's latest release when the installer's window
// opens, never otherwise. If that is newer than what is here and has an
// installer, the window offers it: it is downloaded to Windows' folder for
// temporary files, compared with the SHA-256 GitHub gives for it, and started
// (--now), and this program ends so that it can be replaced. Only HTTPS, and
// only from HALBERD's own releases.

#include <windows.h>
#include <bcrypt.h>
#include <shellapi.h>
#include <winhttp.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <vector>

#include "files.hpp"

#ifndef HALBERD_RELEASES_HOST  // (another one only in tests)
#define HALBERD_RELEASES_HOST L"api.github.com"
#define HALBERD_RELEASES_PORT INTERNET_DEFAULT_HTTPS_PORT
#define HALBERD_RELEASES_FLAGS WINHTTP_FLAG_SECURE
#define HALBERD_RELEASES_FROM "https://github.com/JR3DFUL/HALBERD/releases/download/"
#endif

namespace setup {

namespace {

struct Handle {
    HINTERNET h = nullptr;
    explicit Handle(HINTERNET from) : h(from) {}
    ~Handle() {
        if (h != nullptr) WinHttpCloseHandle(h);
    }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
};

// `more` gets what comes, and how much there is in all (0: not said); false stops it.
bool fetch(const std::wstring& host, INTERNET_PORT port, DWORD flags, const std::wstring& path, const std::function<bool(const uint8_t*, size_t, uint64_t)>& more) {
    const Handle session(WinHttpOpen(L"HALBERD-Setup", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    if (session.h == nullptr) return false;
    WinHttpSetTimeouts(session.h, 8000, 8000, 15000, 15000);
    const Handle connection(WinHttpConnect(session.h, host.c_str(), port, 0));
    if (connection.h == nullptr) return false;
    const Handle request(WinHttpOpenRequest(connection.h, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags));
    // (WinHTTP goes along with a redirect, but not from HTTPS to HTTP.)
    if (request.h == nullptr || !WinHttpSendRequest(request.h, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) || !WinHttpReceiveResponse(request.h, nullptr)) return false;
    DWORD status = 0, size = sizeof(status);
    if (!WinHttpQueryHeaders(request.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX) || status != 200) return false;
    DWORD length = 0;
    size = sizeof(length);
    if (!WinHttpQueryHeaders(request.h, WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &length, &size, WINHTTP_NO_HEADER_INDEX)) length = 0;
    std::vector<uint8_t> part(64 * 1024);
    for (;;) {
        DWORD got = 0;
        if (!WinHttpReadData(request.h, part.data(), static_cast<DWORD>(part.size()), &got)) return false;
        if (got == 0) return true;
        if (!more(part.data(), got, length)) return false;
    }
}

// The text after "name": in JSON from `at` on, if it is a string; what GitHub
// says of a release has no escapes in the ones asked for here.
std::string said(const std::string& json, const std::string& name, size_t at = 0) {
    const size_t k = json.find("\"" + name + "\"", at);
    size_t from = k == json.npos ? k : json.find_first_not_of(" \t\r\n:", k + name.size() + 2);
    if (from == json.npos || json[from] != '"') return "";
    const size_t to = json.find('"', ++from);
    return to == json.npos ? "" : json.substr(from, to - from);
}

using Version = std::array<int, 3>;
bool read_version(const std::string& s, Version& v) {
    char rest = 0;
    return std::sscanf(s.c_str(), "%d.%d.%d%c", &v[0], &v[1], &v[2], &rest) == 3;
}

class Sha256 {
public:
    Sha256() {
        if (BCryptOpenAlgorithmProvider(&way_, BCRYPT_SHA256_ALGORITHM, nullptr, 0) == 0) BCryptCreateHash(way_, &hash_, nullptr, 0, nullptr, 0, 0);
    }
    ~Sha256() {
        if (hash_ != nullptr) BCryptDestroyHash(hash_);
        if (way_ != nullptr) BCryptCloseAlgorithmProvider(way_, 0);
    }
    Sha256(const Sha256&) = delete;
    Sha256& operator=(const Sha256&) = delete;
    void add(const uint8_t* data, size_t size) {
        if (hash_ != nullptr) BCryptHashData(hash_, const_cast<PUCHAR>(data), static_cast<ULONG>(size), 0);
    }
    std::string text() {
        uint8_t sum[32] = {};
        std::string s;
        if (hash_ == nullptr || BCryptFinishHash(hash_, sum, sizeof(sum), 0) != 0) return s;
        for (const uint8_t b : sum) s += "0123456789abcdef"[b >> 4], s += "0123456789abcdef"[b & 15];
        return s;
    }
private:
    BCRYPT_ALG_HANDLE way_ = nullptr;
    BCRYPT_HASH_HANDLE hash_ = nullptr;
};

}  // namespace

bool newer(const std::wstring& than, Release& latest) {
    std::string json;
    if (!fetch(HALBERD_RELEASES_HOST, HALBERD_RELEASES_PORT, HALBERD_RELEASES_FLAGS, L"/repos/JR3DFUL/HALBERD/releases/latest", [&](const uint8_t* d, size_t n, uint64_t) {
            json.append(reinterpret_cast<const char*>(d), n);
            return json.size() < 4 * 1024 * 1024;
        })) {
        return false;
    }
    const std::string tag = said(json, "tag_name");
    Version here{}, there{};
    if (tag.size() < 2 || tag[0] != 'v' || !read_version(tag.substr(1), there)) return false;
    latest = {};
    if (!read_version(narrow(than), here) || there <= here) return true;
    // Its installer among the release's files.
    const std::string name = "HALBERD-" + tag + "-Setup.exe", from = HALBERD_RELEASES_FROM + tag + "/" + name;
    const size_t file = json.find("\"" + name + "\"");
    if (file == json.npos || json.find("\"" + from + "\"") == json.npos) return true;
    const std::string sum = said(json, "digest", file);
    if (sum.size() != 7 + 64 || sum.compare(0, 7, "sha256:") != 0) return true;
    latest.version = wide(tag.substr(1));
    latest.url = wide(from);
    latest.sha256 = sum.substr(7);
    return true;
}

std::wstring get(const Release& release, fs::path& file, Progress& progress) {
    constexpr const wchar_t* kFailed = L"The download did not finish. Are you online?";
    URL_COMPONENTS u{};
    u.dwStructSize = sizeof(u);
    u.dwHostNameLength = u.dwUrlPathLength = static_cast<DWORD>(-1);
    if (!WinHttpCrackUrl(release.url.c_str(), 0, 0, &u)) return kFailed;
    wchar_t temp[MAX_PATH + 1] = {};
    GetTempPathW(MAX_PATH, temp);
    file = fs::path(temp) / (L"HALBERD-v" + release.version + L"-Setup.exe");
    const HANDLE out = CreateFileW(file.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (out == INVALID_HANDLE_VALUE) return L"The download cannot be written to this PC's folder for temporary files.";
    Sha256 sum;
    uint64_t done = 0, whole = 0;
    const bool came = fetch(std::wstring(u.lpszHostName, u.dwHostNameLength), u.nPort, u.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0, std::wstring(u.lpszUrlPath, u.dwUrlPathLength),
                            [&](const uint8_t* d, size_t n, uint64_t all) {
        DWORD written = 0;
        sum.add(d, n);
        done += n, whole = all;
        if (all != 0) progress.part = static_cast<float>(std::min(1.0, static_cast<double>(done) / static_cast<double>(all)));
        return !progress.stop && WriteFile(out, d, static_cast<DWORD>(n), &written, nullptr) && written == n;
    });
    CloseHandle(out);
    const wchar_t* wrong = !came || done < whole ? (progress.stop ? L"" : kFailed) : sum.text() != release.sha256 ? L"The download is damaged. Try again." : nullptr;
    if (wrong != nullptr) {
        DeleteFileW(file.c_str());
        return wrong;
    }
    progress.part = 1.0f;
    return L"";
}

void open_notes(const Release& release) {
    ShellExecuteW(nullptr, L"open", (L"https://github.com/JR3DFUL/HALBERD/releases/tag/v" + release.version).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

bool start_installer(const fs::path& file) {
    std::wstring line = L"\"" + file.wstring() + L"\" --now";
    STARTUPINFOW s{};
    s.cb = sizeof(s);
    PROCESS_INFORMATION p{};
    if (!CreateProcessW(file.c_str(), line.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &s, &p)) return false;
    AllowSetForegroundWindow(p.dwProcessId);
    CloseHandle(p.hThread);
    CloseHandle(p.hProcess);
    return true;
}

}  // namespace setup
