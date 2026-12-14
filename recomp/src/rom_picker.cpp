// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Asking the player for their ROM when none was found, so that starting
// halberd-recomp by double-clicking works: a message box says what is
// wrong and offers a file dialog (nativefiledialog-extended, which RT64
// already builds). Once a good ROM is chosen, librecomp keeps a copy in the
// data directory and later starts find it there without asking.
//
// Never shown in unattended runs: scripted input, test pads, a frame limit
// or HALBERD_NO_DIALOGS=1 turn it off (the error then only goes to stderr).

#include <cstdio>
#include <cstdlib>
#include <string>

#include <SDL2/SDL.h>
#include <nfd.h>

#include "halberd.hpp"

namespace {

bool env_set(const char* name) {
    const char* v = std::getenv(name);
    return v != nullptr && v[0] != '\0';
}

} // namespace

bool halberd::dialogs_allowed() {
    return !env_set("HALBERD_NO_DIALOGS") && !env_set("KIRBY_INPUT_SCRIPT") && !env_set("HALBERD_TEST_PADS") &&
           options().quit_after_frames == 0;
}

void halberd::show_error(const std::string& message) {
    if (!dialogs_allowed()) {
        return;
    }
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Kirby 64 (HALBERD recomp)", message.c_str(), nullptr);
}

std::optional<std::filesystem::path> halberd::ask_for_rom(const std::string& why) {
    if (!dialogs_allowed()) {
        return std::nullopt;
    }
    std::string text =
        "HALBERD needs your own copy of Kirby 64: The Crystal Shards (USA), as a .z64, .v64 or .n64 file "
        "(or a .zip holding one).\n\n";
    text += why;
    if (!text.empty() && text.back() != '\n') {
        text += '\n';
    }
    text += "\nChoose the ROM file now? It is checked, and HALBERD keeps a copy in its data folder, "
            "so this is only asked once.";

    const SDL_MessageBoxButtonData buttons[] = {
        {SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 0, "Quit"},
        {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 1, "Choose ROM..."},
    };
    const SDL_MessageBoxData box = {
        SDL_MESSAGEBOX_INFORMATION, nullptr, "Kirby 64 (HALBERD recomp)", text.c_str(),
        SDL_arraysize(buttons), buttons, nullptr,
    };
    int pressed = 0;
    if (SDL_ShowMessageBox(&box, &pressed) != 0 || pressed != 1) {
        return std::nullopt;
    }

    if (NFD_Init() != NFD_OKAY) {
        fprintf(stderr, "[halberd] file dialog unavailable: %s\n", NFD_GetError());
        return std::nullopt;
    }
    const nfdu8filteritem_t filters[] = {{"N64 ROM", "z64,v64,n64,zip"}};
    nfdu8char_t* out = nullptr;
    std::optional<std::filesystem::path> picked;
    if (NFD_OpenDialogU8(&out, filters, 1, nullptr) == NFD_OKAY && out != nullptr) {
        picked = std::filesystem::u8path(out);
        NFD_FreePathU8(out);
    }
    NFD_Quit();
    return picked;
}
