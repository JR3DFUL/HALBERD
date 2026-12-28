// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// HALBERD's Windows installer: what it does.
//
// The release's .zip is attached to the end of this program
// (tools/release.py), so HALBERD-v<version>-Setup.exe is also a zip file. It
// is opened with miniz, which checks each file's CRC-32.
//
//   - It installs for the Windows user who runs it, into
//     %LOCALAPPDATA%\Programs\HALBERD or a chosen folder: no administrator,
//     nothing outside that folder but the shortcuts and the entry in
//     Windows' list of apps (HKEY_CURRENT_USER).
//   - Everything is unpacked beside the old files first and only then put in
//     their place: one that is stopped or fails before that changes nothing.
//   - kList names the files that are HALBERD's. An update removes those the
//     new version does not have, the uninstaller all of them, and neither
//     anything else (Portable Mode's halberd-data, a player's own files).
//   - halberd-setup.exe, which stays in the folder and in the Start Menu as
//     HALBERD Setup, is this program without the .zip: it looks for updates
//     (updates.cpp), and removes HALBERD.
//
//   HALBERD-v<version>-Setup.exe [--now | --quiet [--folder DIR] [--no-start-menu] [--desktop]]
//   halberd-setup.exe [--remove [--quiet]]

#include <windows.h>
#include <objbase.h>
#include <shlobj.h>
#include <shobjidl.h>

#include <cstdint>
#include <cwctype>
#include <fstream>
#include <set>
#include <string_view>
#include <vector>

#include "files.hpp"
#include "miniz.h"

namespace setup {

namespace {

constexpr const wchar_t* kKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\HALBERD";
constexpr const wchar_t* kGame = L"halberd-recomp.exe";
constexpr const wchar_t* kStays = L"halberd-setup.exe";
constexpr const wchar_t* kList = L"installed-files.txt";
constexpr const wchar_t* kUnpacked = L"halberd-setup.tmp";  // in the folder, while it installs

fs::path known_folder(REFKNOWNFOLDERID id) {
    PWSTR p = nullptr;
    fs::path r;
    if (SUCCEEDED(SHGetKnownFolderPath(id, KF_FLAG_CREATE, nullptr, &p))) r = p;
    CoTaskMemFree(p);
    return r;
}

// This program's file in memory, and where the .zip starts in it.
class Own {
public:
    Own() {
        file_ = CreateFileW(own_exe().c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
        LARGE_INTEGER n{};
        if (file_ == INVALID_HANDLE_VALUE || !GetFileSizeEx(file_, &n)) return;
        map_ = CreateFileMappingW(file_, nullptr, PAGE_READONLY, 0, 0, nullptr);
        if (map_ != nullptr) data_ = static_cast<const uint8_t*>(MapViewOfFile(map_, FILE_MAP_READ, 0, 0, 0));
        if (data_ == nullptr) return;
        size_ = static_cast<size_t>(n.QuadPart);
        // The zip's end record is the file's last 22 bytes (it has no comment): the
        // directory's size and place, counted from where the zip starts.
        constexpr size_t kEnd = 22;
        if (size_ < kEnd) return;
        const uint8_t* e = data_ + size_ - kEnd;
        const auto u32 = [&](size_t at) { return uint32_t(e[at]) | uint32_t(e[at + 1]) << 8 | uint32_t(e[at + 2]) << 16 | uint32_t(e[at + 3]) << 24; };
        const uint64_t zip = uint64_t(u32(12)) + u32(16) + kEnd;
        if (u32(0) == 0x06054B50 && zip <= size_) start_ = size_ - static_cast<size_t>(zip);
    }
    ~Own() {
        if (data_ != nullptr) UnmapViewOfFile(data_);
        if (map_ != nullptr) CloseHandle(map_);
        if (file_ != INVALID_HANDLE_VALUE) CloseHandle(file_);
    }
    Own(const Own&) = delete;
    Own& operator=(const Own&) = delete;
    const uint8_t* data() const { return data_; }
    size_t size() const { return size_; }
    size_t start() const { return start_; }  // 0: no zip
private:
    HANDLE file_ = INVALID_HANDLE_VALUE, map_ = nullptr;
    const uint8_t* data_ = nullptr;
    size_t size_ = 0, start_ = 0;
};

struct Zip {
    mz_zip_archive a{};
    bool open = false;
    explicit Zip(const Own& own) { open = own.start() != 0 && mz_zip_reader_init_mem(&a, own.data() + own.start(), own.size() - own.start(), 0); }
    ~Zip() {
        if (open) mz_zip_reader_end(&a);
    }
};

// A name in the zip or the list, only if it stays inside the folder.
bool inside(const std::wstring& name) {
    if (name.empty() || name.front() == L'/' || name.front() == L'\\' || name.find(L':') != name.npos) return false;
    for (const fs::path& part : fs::path(name)) {
        if (part == L"..") return false;
    }
    return true;
}

std::wstring lower(std::wstring s) {
    for (wchar_t& c : s) c = c == L'/' ? L'\\' : static_cast<wchar_t>(std::towlower(c));
    return s;
}

std::vector<std::wstring> listed(const fs::path& folder) {
    std::vector<std::wstring> names;
    std::ifstream f(folder / kList, std::ios::binary);
    for (std::string line; std::getline(f, line);) {
        while (!line.empty() && line.back() == '\r') line.pop_back();
        if (const std::wstring w = wide(line); inside(w)) names.push_back(w);
    }
    return names;
}

bool write_file(const fs::path& path, const void* data, size_t size) {
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    f.write(static_cast<const char*>(data), static_cast<std::streamsize>(size));
    f.close();
    return f.good();
}

// Its file, and the folders it leaves empty up to `folder`.
void remove_named(const fs::path& folder, const std::wstring& name) {
    std::error_code ec;
    fs::remove(folder / name, ec);
    for (fs::path p = fs::path(name).parent_path(); !p.empty(); p = p.parent_path()) RemoveDirectoryW((folder / p).c_str());
}

// Windows lets nobody write to a program that runs.
bool game_runs(const fs::path& folder) {
    const fs::path exe = folder / kGame;
    const HANDLE h = CreateFileW(exe.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h != INVALID_HANDLE_VALUE) return CloseHandle(h), false;
    const DWORD e = GetLastError();
    return e == ERROR_SHARING_VIOLATION || e == ERROR_USER_MAPPED_FILE || e == ERROR_LOCK_VIOLATION;
}

fs::path shortcut(bool desktop, const wchar_t* name = L"HALBERD.lnk") {
    const fs::path in = known_folder(desktop ? FOLDERID_Desktop : FOLDERID_Programs);
    return in.empty() ? in : in / name;
}
void set_shortcut(const fs::path& at, bool wanted, const fs::path& folder, const wchar_t* program, const wchar_t* about) {
    if (at.empty()) return;
    if (!wanted) {
        DeleteFileW(at.c_str());
        return;
    }
    IShellLinkW* link = nullptr;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IShellLinkW, reinterpret_cast<void**>(&link)))) return;
    link->SetPath((folder / program).c_str());
    link->SetWorkingDirectory(folder.c_str());
    link->SetDescription(about);
    link->SetIconLocation((folder / kStays).c_str(), 0);
    IPersistFile* file = nullptr;
    if (SUCCEEDED(link->QueryInterface(IID_IPersistFile, reinterpret_cast<void**>(&file)))) {
        file->Save(at.c_str(), TRUE);
        file->Release();
    }
    link->Release();
}

void set_shortcuts(bool start_menu, bool desktop, const fs::path& folder) {
    constexpr const wchar_t* kAbout = L"Kirby 64: The Crystal Shards, recompiled for PC";
    set_shortcut(shortcut(false), start_menu, folder, kGame, kAbout);
    set_shortcut(shortcut(false, L"HALBERD Setup.lnk"), start_menu, folder, kStays, L"Updates or removes HALBERD");
    set_shortcut(shortcut(true), desktop, folder, kGame, kAbout);
}

void set_text(HKEY key, const wchar_t* name, const std::wstring& text) {
    RegSetValueExW(key, name, 0, REG_SZ, reinterpret_cast<const BYTE*>(text.c_str()), static_cast<DWORD>((text.size() + 1) * sizeof(wchar_t)));
}
void set_number(HKEY key, const wchar_t* name, DWORD n) { RegSetValueExW(key, name, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&n), sizeof(n)); }
std::wstring text_of(const wchar_t* name) {
    wchar_t text[1024] = {};
    DWORD size = sizeof(text) - sizeof(wchar_t);
    return RegGetValueW(HKEY_CURRENT_USER, kKey, name, RRF_RT_REG_SZ, nullptr, text, &size) == ERROR_SUCCESS ? text : L"";
}

void tell_windows(const fs::path& folder, uint64_t bytes) {
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) != ERROR_SUCCESS) return;
    const std::wstring stays = L"\"" + (folder / kStays).wstring() + L"\"", remove = stays + L" --remove";
    set_text(key, L"DisplayName", L"HALBERD");
    set_text(key, L"DisplayVersion", HALBERD_VERSION);
    set_text(key, L"DisplayIcon", (folder / kStays).wstring());
    set_text(key, L"Publisher", L"HALBERD contributors");
    set_text(key, L"URLInfoAbout", L"https://github.com/JR3DFUL/HALBERD");
    set_text(key, L"InstallLocation", folder.wstring());
    set_text(key, L"ModifyPath", stays);
    set_text(key, L"UninstallString", remove);
    set_text(key, L"QuietUninstallString", remove + L" --quiet");
    set_number(key, L"EstimatedSize", static_cast<DWORD>(bytes / 1024));
    set_number(key, L"NoRepair", 1);
    RegCloseKey(key);
}

constexpr const wchar_t* kRuns = L"HALBERD is open. Close it, then try again.";
constexpr const wchar_t* kNoWriting = L"HALBERD cannot be written to this folder. Choose another one.";
constexpr const wchar_t* kDamaged = L"This installer is damaged. Download it again.";

}  // namespace

std::wstring wide(std::string_view s) {
    std::wstring w(MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), w.data(), int(w.size()));
    return w;
}
std::string narrow(const std::wstring& w) {
    std::string s(WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), nullptr, 0, nullptr, nullptr), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), s.data(), int(s.size()), nullptr, nullptr);
    return s;
}

fs::path own_exe() {
    std::wstring p(1024, L'\0');
    p.resize(GetModuleFileNameW(nullptr, p.data(), static_cast<DWORD>(p.size())));
    return p;
}

Installed installed() {
    Installed i;
    i.folder = text_of(L"InstallLocation");
    i.version = text_of(L"DisplayVersion");
    std::error_code ec;
    i.there = !i.folder.empty() && fs::exists(i.folder / kGame, ec);
    return i;
}

fs::path usual_folder() {
    if (const Installed i = installed(); i.there) return i.folder;
    return known_folder(FOLDERID_LocalAppData) / L"Programs" / L"HALBERD";
}

fs::path in_own_folder(const fs::path& chosen) {
    std::error_code ec;
    if (lower(chosen.filename().wstring()) == L"halberd" || fs::exists(chosen / kList, ec)) return chosen;
    return chosen / L"HALBERD";
}

bool has_files() {
    const Own own;
    return own.start() != 0;
}

bool shortcut_there(bool desktop) {
    std::error_code ec;
    const fs::path at = shortcut(desktop);
    return !at.empty() && fs::exists(at, ec);
}

std::wstring install(const Wish& wish, Progress& progress) {
    const fs::path& folder = wish.folder;
    if (!folder.is_absolute()) return kNoWriting;
    const Own own;
    Zip zip(own);
    if (!zip.open) return kDamaged;
    if (game_runs(folder)) return kRuns;

    const fs::path unpacked = folder / kUnpacked;
    std::error_code ec;
    fs::remove_all(unpacked, ec);
    fs::create_directories(unpacked, ec);
    if (ec) return kNoWriting;
    const auto give_up = [&](const wchar_t* why) -> std::wstring {
        fs::remove_all(unpacked, ec);
        RemoveDirectoryW(folder.c_str());  // (only if it is empty)
        return why;
    };

    std::vector<std::wstring> names;
    uint64_t bytes = 0, done = 0;
    const mz_uint count = mz_zip_reader_get_num_files(&zip.a);
    mz_zip_archive_file_stat st;
    for (mz_uint i = 0; i < count; i++) {
        if (!mz_zip_reader_file_stat(&zip.a, i, &st)) return give_up(kDamaged);
        bytes += st.m_uncomp_size;
    }
    for (mz_uint i = 0; i < count; i++) {
        if (progress.stop) return give_up(L"");
        if (mz_zip_reader_is_file_a_directory(&zip.a, i)) continue;
        mz_zip_reader_file_stat(&zip.a, i, &st);
        const std::wstring name = wide(st.m_filename);
        size_t size = 0;
        void* data = inside(name) ? mz_zip_reader_extract_to_heap(&zip.a, i, &size, 0) : nullptr;  // (null too when its CRC is wrong)
        if (data == nullptr) return give_up(kDamaged);
        const bool written = write_file(unpacked / name, data, size);
        mz_free(data);
        if (!written) return give_up(GetLastError() == ERROR_DISK_FULL ? L"There is not enough space on this drive." : kNoWriting);
        names.push_back(name);
        done += size;
        progress.part = 0.95f * static_cast<float>(done) / static_cast<float>(std::max<uint64_t>(bytes, 1));
    }
    if (names.empty()) return give_up(kDamaged);
    if (!write_file(unpacked / kStays, own.data(), own.start())) return give_up(kNoWriting);
    names.push_back(kStays);
    names.push_back(kList);
    std::string list;
    for (const std::wstring& n : names) list += narrow(n) + "\r\n";
    if (!write_file(unpacked / kList, list.data(), list.size())) return give_up(kNoWriting);
    if (game_runs(folder)) return give_up(kRuns);

    // From here on the old files make way.
    const std::vector<std::wstring> before = listed(folder);
    for (const std::wstring& n : names) {
        const fs::path to = folder / n;
        fs::create_directories(to.parent_path(), ec);
        SetFileAttributesW(to.c_str(), FILE_ATTRIBUTE_NORMAL);
        // (The HALBERD Setup that started this update may take a moment to end.)
        bool moved = false;
        for (int k = 0; k < 24 && !(moved = MoveFileExW((unpacked / n).c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING) != 0); k++) Sleep(250);
        if (!moved) return kNoWriting;  // (trying again completes it)
    }
    std::set<std::wstring> now;
    for (const std::wstring& n : names) now.insert(lower(n));
    for (const std::wstring& n : before) {
        if (now.count(lower(n)) == 0) remove_named(folder, n);
    }
    fs::remove_all(unpacked, ec);
    set_shortcuts(wish.start_menu, wish.desktop, folder);
    tell_windows(folder, bytes + own.start());
    progress.part = 1.0f;
    return L"";
}

std::wstring uninstall(const fs::path& folder, bool and_data, Progress& progress) {
    const std::vector<std::wstring> names = listed(folder);
    if (names.empty()) return L"This is not a folder that HALBERD was installed to.";
    if (game_runs(folder)) return kRuns;
    std::error_code ec;
    for (size_t i = 0; i < names.size(); i++) {
        if (lower(names[i]) != lower(kStays)) remove_named(folder, names[i]);
        progress.part = 0.9f * static_cast<float>(i + 1) / static_cast<float>(names.size());
    }
    if (and_data) {  // the data folder (docs/player/saves.md), and Portable Mode's
        if (const fs::path data = known_folder(FOLDERID_RoamingAppData); !data.empty()) fs::remove_all(data / L"halberd-recomp", ec);
        fs::remove_all(folder / L"halberd-data", ec);
        fs::remove(folder / L"portable.txt", ec);
    }
    set_shortcuts(false, false, folder);
    RegDeleteKeyW(HKEY_CURRENT_USER, kKey);
    // A program that runs cannot be deleted, but moved: to Windows' folder for
    // temporary files, which Windows clears. Not to another drive: there a copy
    // of it deletes this one, once it has ended (clear_away).
    const fs::path self = own_exe();
    if (lower(self.wstring()) == lower((folder / kStays).wstring())) {
        wchar_t temp[MAX_PATH + 1] = {};
        GetTempPathW(MAX_PATH, temp);
        SetCurrentDirectoryW(temp);
        const fs::path away = fs::path(temp) / (L"halberd-uninstall-" + std::to_wstring(GetTickCount64()) + L".exe");
        if (!MoveFileExW(self.c_str(), away.c_str(), 0) && CopyFileW(self.c_str(), away.c_str(), FALSE)) {
            std::wstring line = L"\"" + away.wstring() + L"\" --clear \"" + folder.wstring() + L"\"";
            STARTUPINFOW how{};
            how.cb = sizeof(how);
            PROCESS_INFORMATION made{};
            if (CreateProcessW(away.c_str(), line.data(), nullptr, nullptr, FALSE, 0, nullptr, temp, &how, &made)) CloseHandle(made.hThread), CloseHandle(made.hProcess);
        }
    } else {
        fs::remove(folder / kStays, ec);
    }
    RemoveDirectoryW(folder.c_str());  // (only if it is empty)
    progress.part = 1.0f;
    return L"";
}

// The uninstaller left in `folder`, and that if it is empty then.
void clear_away(const fs::path& folder) {
    for (int k = 0; k < 40 && !DeleteFileW((folder / kStays).c_str()) && GetLastError() != ERROR_FILE_NOT_FOUND && GetLastError() != ERROR_PATH_NOT_FOUND; k++) Sleep(250);
    RemoveDirectoryW(folder.c_str());
}

void start_game(const fs::path& folder) {
    ShellExecuteW(nullptr, L"open", (folder / kGame).c_str(), nullptr, folder.c_str(), SW_SHOWNORMAL);
}

}  // namespace setup

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE))) return 1;
    int n = 0;
    LPWSTR* args = CommandLineToArgvW(GetCommandLineW(), &n);
    if (n == 3 && std::wstring_view(args[1]) == L"--clear") return setup::clear_away(args[2]), 0;
    const bool stays = !setup::has_files();
    bool quiet = false, remove = false, now = false;
    setup::Wish wish;
    wish.folder = stays ? setup::own_exe().parent_path() : setup::usual_folder();
    wish.desktop = setup::shortcut_there(true);
    for (int i = 1; i < n; i++) {
        const std::wstring a = args[i];
        if (a == L"--quiet") quiet = true;
        else if (a == L"--now") now = true;
        else if (a == L"--remove") remove = stays;
        else if (a == L"--no-start-menu") wish.start_menu = false;
        else if (a == L"--desktop") wish.desktop = true;
        else if (a == L"--folder" && i + 1 < n && !stays) wish.folder = args[++i];
    }
    LocalFree(args);
    int result = 0;
    if (quiet) {
        setup::Progress progress;
        result = stays && !remove ? 1 : (stays ? setup::uninstall(wish.folder, false, progress) : setup::install(wish, progress)).empty() ? 0 : 1;
    } else {
        result = show_window(remove ? Task::kRemove : stays ? Task::kManage : now ? Task::kInstallNow : Task::kInstall);
    }
    CoUninitialize();
    return result;
}
