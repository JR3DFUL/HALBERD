// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The in-game settings menu: Dear ImGui (built into RT64 already), drawn on
// top of the game through RT64's render hook, themed after the game. Opened
// with Escape (settings.toml [hotkeys] menu) or a controller's Back button.
// Changes apply while the game runs and are saved to settings.toml when the
// menu closes.
//
// Threads: events arrive on the main thread (menu_handle_event); the menu
// itself is built and drawn on RT64's present thread (menu_render.cpp);
// graphics changes are applied by the renderer on the game's graphics
// thread (menu_take_changes, rt64_context.cpp); fullscreen changes by the
// main thread (menu_take_fullscreen_request, main.cpp).

#ifndef HALBERD_MENU_HPP
#define HALBERD_MENU_HPP

#include <cstdint>
#include <string>

#include <SDL2/SDL.h>

struct ImDrawData;
struct ImFont;

namespace RT64 {
struct Application;
}

namespace halberd {

// ------------------------------------------------------------ main thread
bool menu_open();
// The game's loop, once per game update: with menu_pauses_game it waits here
// while the menu is open.
void menu_hold_game();
bool menu_holds_game();  // it is waiting there now
void menu_set_open(bool open);
// Opens/closes the menu on its hotkey or a controller's Back button, and
// while it is open hands keyboard, mouse and controller events to it.
// True if the event was the menu toggle, or a press taken for a key or
// button binding (nothing else should act on it).
bool menu_handle_event(const SDL_Event& event);
// Each main loop pass: the clipboard, when the menu wants it.
void menu_main_thread();
bool menu_take_clipboard(std::string& text);  // (present thread) the text, once it is there
// A fullscreen change made in the menu: true once, with the wanted state.
bool menu_take_fullscreen_request(bool& fullscreen);
// A window size picked in the menu: true once, with the size.
bool menu_take_window_size_request(int& width, int& height);

// Any thread: what was changed outside the menu is saved with its settings.
void menu_save_soon();

// ------------------------------------------------------------ graphics thread
enum MenuChange : uint32_t {
    kMenuChangeGraphics = 1u << 0,    // RT64 user configuration (resolution, aspect, ...)
    kMenuChangeMsaa = 1u << 1,        // multisampling
    kMenuChangeVsync = 1u << 2,       // swap chain present mode
};
uint32_t menu_take_changes();
// What the renderer can do, shown in the menu (set once RT64 is up).
void menu_set_renderer_info(const std::string& api, const std::string& device);

// ------------------------------------------------------------ present thread
// RT64 is set up: install the draw hook that renders the menu.
void menu_render_attach(RT64::Application* app);
// The title's font (menu_render.cpp).
ImFont* menu_title_font();
// Called by the draw hook every presented frame with the ImGui context
// current. Returns the frame to draw, or null when the menu is closed.
ImDrawData* menu_build_frame(int width, int height);

} // namespace halberd

#endif
