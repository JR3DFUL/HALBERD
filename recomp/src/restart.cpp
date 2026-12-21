// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: the menu's Restart. HALBERD quits as usual (settings and
// saves written, the runtime stopped) and, as the very last thing the
// process does, starts itself again with the same command line. The command
// line is taken at startup, so nothing has to be built while exiting (which
// can happen from a failed teardown, main.cpp).
//
// The new process is on its own: HALBERD_LAUNCHER (the one-click launcher's
// marker, which leaves the crash window to the launcher) is cleared for it,
// since the launcher stops waiting when this process exits.

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <spawn.h>
#include <unistd.h>
#if defined(__APPLE__)
#include <mach-o/dyld.h>
#endif
extern char** environ;
#endif

#include "halberd.hpp"

namespace {

std::atomic<bool> g_restart{false};
std::atomic<bool> g_vanilla{false};

#if defined(_WIN32)
std::wstring g_exe;
std::wstring g_command_line;
#else
std::string g_exe;
std::vector<std::string> g_args;
#endif

} // namespace

void halberd::restart_prepare(int argc, char** argv) {
#if defined(_WIN32)
    (void)argc;
    (void)argv;
    std::vector<wchar_t> buf(32768);
    const DWORD n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
    if (n > 0 && n < buf.size()) {
        g_exe.assign(buf.data(), n);
    }
    g_command_line = GetCommandLineW();
#else
    // An AppImage runs from a mount that goes away with this process: start
    // the AppImage file itself.
    if (const char* appimage = std::getenv("APPIMAGE"); appimage != nullptr && appimage[0] != '\0') {
        g_exe = appimage;
    } else {
#if defined(__APPLE__)
        uint32_t size = 0;
        _NSGetExecutablePath(nullptr, &size);
        std::vector<char> buf(size + 1);
        if (_NSGetExecutablePath(buf.data(), &size) == 0) g_exe = buf.data();
#else
        std::vector<char> buf(4096);
        const ssize_t n = readlink("/proc/self/exe", buf.data(), buf.size() - 1);
        if (n > 0) g_exe.assign(buf.data(), static_cast<size_t>(n));
#endif
    }
    if (g_exe.empty() && argc > 0) {
        g_exe = argv[0];
    }
    for (int i = 0; i < argc; i++) {
        g_args.emplace_back(argv[i]);
    }
#endif
}

void halberd::request_restart(bool vanilla) {
    g_vanilla.store(vanilla);
    g_restart.store(true);
    request_quit(0, "restart from the menu");
}

void halberd::restart_if_requested() {
    if (!g_restart.exchange(false) || g_exe.empty()) {
        return;
    }
#if defined(_WIN32)
    SetEnvironmentVariableW(L"HALBERD_LAUNCHER", nullptr);
    std::wstring cmd = g_command_line;
    const std::wstring flag = L" --vanilla";
    for (size_t at; (at = cmd.find(flag)) != std::wstring::npos;) cmd.erase(at, flag.size());
    if (g_vanilla.load()) cmd += flag;
    cmd.push_back(L'\0');
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (CreateProcessW(g_exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        fprintf(stdout, "[halberd] restarting\n");
    } else {
        fprintf(stderr, "[halberd] could not restart (error %lu)\n", GetLastError());
    }
#else
    unsetenv("HALBERD_LAUNCHER");
    g_args.erase(std::remove(g_args.begin(), g_args.end(), "--vanilla"), g_args.end());
    if (g_args.empty()) g_args.push_back(g_exe);
    if (g_vanilla.load()) g_args.emplace_back("--vanilla");
    std::vector<char*> argv;
    for (std::string& a : g_args) {
        argv.push_back(a.data());
    }
    argv.push_back(nullptr);
    pid_t pid = 0;
    if (posix_spawn(&pid, g_exe.c_str(), nullptr, nullptr, argv.data(), environ) == 0) {
        fprintf(stdout, "[halberd] restarting (pid %d)\n", static_cast<int>(pid));
    } else {
        fprintf(stderr, "[halberd] could not restart\n");
    }
#endif
    fflush(stdout);
}
