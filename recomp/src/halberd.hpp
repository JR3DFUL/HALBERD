// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: shared declarations for the host application.

#ifndef HALBERD_RECOMP_HPP
#define HALBERD_RECOMP_HPP

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "ultramodern/ultramodern.hpp"
#include "ultramodern/renderer_context.hpp"
#include "ultramodern/input.hpp"
#include "librecomp/game.hpp"
#include "librecomp/rsp.hpp"

union SDL_Event;
struct SDL_Window;

namespace RT64 {
struct Application;
}

namespace halberd {
    inline constexpr const char* kVersion = "0.3.1";
    inline constexpr const char* kModGameId = "kirby64";  // a mod.json's game_id
    inline constexpr const char* kExpectedRomSha1 = "6cea2d46b929a3bb347b060a77fccc83526fb855";
    inline constexpr const char8_t* kGameId = u8"kirby64.n64.us.1.0";
    inline constexpr const char* kDisplayName = "Kirby 64: The Crystal Shards (US)";

    // ------------------------------------------------------------ app_state.cpp
    struct Options {
        std::optional<std::filesystem::path> rom_path;  // --rom / positional argument
        std::filesystem::path data_dir;                 // --data-dir / see default_data_dir()
        bool renderer_test = false;                     // --renderer-test
        bool check_recompiler = false;                  // --check-recompiler
        bool check_filters = false;                     // --check-filters
        double renderer_test_seconds = 3.0;
        uint64_t quit_after_frames = 0;                 // --quit-after-frames / HALBERD_QUIT_AFTER_FRAMES
        std::optional<bool> fullscreen;                 // --fullscreen / --windowed (else settings.toml)
        std::filesystem::path settings_path;            // --settings (else <data dir>/settings.toml)
    };

    Options& options();
    std::filesystem::path executable_dir();
    std::filesystem::path program_folder();     // the AppImage's or .app's own folder, else executable_dir()
    std::filesystem::path default_data_dir();
    std::filesystem::path standard_data_dir();  // not portable: the system's place for it

    // ------------------------------------------------------------ portable.cpp
    bool portable_now();
    bool portable_wanted();  // as the menu's switch has it, for the next start
    bool portable_can_switch(std::string& why);
    bool portable_request(bool on, std::string& why);
    void portable_finish();  // as the process ends

    // ------------------------------------------------------------ rom_picker.cpp
    // Message boxes for a player who started the program by double-clicking.
    // Off in unattended runs (scripted input, test pads, a frame limit,
    // HALBERD_NO_DIALOGS=1). ask_for_rom shows `why` and a file dialog;
    // nullopt if the player quits.
    bool dialogs_allowed();
    void show_error(const std::string& message);
    std::optional<std::filesystem::path> ask_for_rom(const std::string& why);

    // Any thread may ask to quit; the main thread (update_gfx) acts on it.
    void request_quit(int exit_code, const std::string& why);
    bool quit_requested();
    int exit_code();

    // ------------------------------------------------------------ restart.cpp
    // The command line to start HALBERD again with (main, at startup), then
    // quit and start it again (menu), done as the process ends.
    void restart_prepare(int argc, char** argv);
    void request_restart();
    void restart_if_requested();  // just before the process exits

    void set_window(SDL_Window* window);
    SDL_Window* window();

    // The window's width / height, kept current by the main thread
    // (note_window_size, from update_gfx); any thread may read it.
    void note_window_size(int width, int height);
    void window_size(int& width, int& height);  // as last noted
    // How much wider than the game's 4:3 the 3D picture is drawn (RT64's
    // aspect handling: the window's ratio for "expand", the target for
    // "manual", never narrower than 4:3); 1 for "original".
    float widescreen_factor();
    // The shape a widened picture is asked to have (the window's for
    // "expand", the target for "manual"), at least 4:3.
    double widescreen_target();
    // RDRAM, for reading game state from host threads (set once by the
    // renderer context); gGameState (0x800BE4F0), 15 while a level is played.
    void note_rdram(uint8_t* rdram);
    uint8_t* rdram_now();  // null before the renderer is up
    uint32_t game_state();
    // Whether the picture is widened: a wide aspect ratio.
    bool widescreen_now();

    // ------------------------------------------------------------ main.cpp
    // Flips between windowed and fullscreen. Main thread only.
    void toggle_fullscreen();

    // ------------------------------------------------------------ app_icon.cpp
    void set_window_icon(SDL_Window* window);

    // Set by the RT64 context once the device is up.
    void note_renderer_ready(const std::string& api, const std::string& device_name);
    bool renderer_ready();

    // Counters for HALBERD_STATS=<frames> (a line every <frames> VIs).
    struct Stats {
        std::atomic<uint64_t> gfx_tasks{0};
        std::atomic<uint64_t> audio_tasks{0};
        std::atomic<uint64_t> input_polls{0};
        std::atomic<uint64_t> screen_updates{0};
        std::atomic<uint64_t> presented_frames{0};  // RT64's present thread (menu_render.cpp)
        std::atomic<uint32_t> last_ucode{0};
    };
    Stats& stats();

    // ------------------------------------------------------------ s2dex_bg_copy.cpp
    // Called by the RT64 context before each graphics task: replaces the S2DEX2
    // G_BG_COPY commands RT64 would draw wrong (4/8-bit or scrolled images) with
    // equivalent RDP command lists. See the file for why.
    void fix_bg_copy(uint8_t* rdram, uint32_t dl_address, uint32_t ucode_data_address);
    void bg_blocks_restore(uint8_t* rdram);  // the pictures fix_bg_copy drew in blocks: the game's commands again
    // RT64's extended commands (opcode 0x64) can be 16 or 24 bytes long: the
    // bytes that follow the first 8 of the one starting with `w0`. They are
    // data, and a list reader has to step over them.
    constexpr uint32_t ex_command_data(uint32_t w0) {
        if ((w0 >> 24) != 0x64) return 0;
        switch (w0 & 0x00FFFFFF) {
            case 0x02: case 0x08: return 16;  // G_EX_TEXRECT, G_EX_SETSCISSORALIGN
            case 0x03: case 0x04: case 0x05: case 0x06: case 0x07: case 0x0C:
            case 0x13: case 0x14: case 0x30: case 0x31: return 8;
            default: return 0;
        }
    }
    // Whether the microcode whose data segment starts there is S2DEX.
    bool ucode_is_s2dex(const uint8_t* rdram, uint32_t ucode_data_address);

    // ------------------------------------------------------------ texture_filter.cpp
    // [graphics] texture_filter / texture_filter_2d choices RT64 lacks
    // ("nearest"): the texture filter field of the task's othermode commands
    // is set before RT64 reads the list, and put back afterwards.
    struct FilterUndo {
        uint32_t address;
        uint32_t word;
    };
    bool texture_filter_active();
    void texture_filter_apply(uint8_t* rdram, uint32_t dl_address, uint32_t ucode_data_address,
                              std::vector<FilterUndo>& undo);
    void texture_filter_restore(uint8_t* rdram, const std::vector<FilterUndo>& undo);

    // ------------------------------------------------------------ cheats.cpp
    struct CheatInfo {
        std::string id;       // the file name without .toml (and its name, in a group); its key in [cheats]
        std::string name;
        std::string author;
        std::string group;    // listed with the others of its file under this name, empty for a file's only cheat
        std::string problem;  // why it cannot be used, empty if it can
        bool enabled_at_start = false;
        bool changes_code = false;  // writes game code: takes effect at the next start
        bool changes_save = false;
        bool uses_buttons = false;
        bool needs_value = false;   // it has ?s: 0 to value_max
        bool picks_power = false;   // the value is a copy ability (power_names)
        int value_max = 0;
        bool enabled = false;       // (cheats_list) now
        int value = 0;
    };
    struct CodeRange {
        uint32_t start, end;
    };
    const std::vector<std::string>& power_names();  // Kirby's copy abilities by the game's number
    void cheats_load();  // main thread, after load_settings, before mods_before_game
    // Called by the game code build with the game's functions and loaded
    // parts, and a way to change an instruction's bytes: compiles in the
    // code writes of the cheats that are on. True if there were any.
    bool cheats_apply_code(std::vector<CodeRange> functions, std::vector<CodeRange> parts,
                           const std::function<void(uint32_t, uint32_t, int)>& poke);
    void cheats_code_failed();  // the build did not work with them: off
    void cheats_apply_ram(uint8_t* rdram);  // each VI
    std::vector<CheatInfo> cheats_list();
    void cheat_set_enabled(const std::string& id, bool on);  // the menu: also its [cheats] entry
    void cheat_set_value(const std::string& id, int value);
    // Writes pasted codes to the cheats folder and lists them; false and why.
    bool cheats_add(const std::string& name, const std::string& text, std::string& why);

    // ------------------------------------------------------------ border_zoom.cpp
    // [enhancements] remove_black_border: the game leaves a 10-pixel black
    // frame around the picture inside its framebuffer, which no RT64 option
    // can crop, so the task's drawing is scaled about the centre until the
    // frame is just outside the picture. Returns a copy of the task's list
    // made for that (game memory is not changed), or 0 to use the list as it is.
    uint32_t border_zoom(uint8_t* rdram, uint32_t dl_address, uint32_t ucode_data_address);
    // ------------------------------------------------------------ menu_widescreen.cpp
    // Before RT64 reads a task: the menus' 2D backdrops at 4:3, continued
    // out to the widened sides (in the game's list, as fix_bg_copy).
    void menu_widescreen(uint8_t* rdram, uint32_t dl_address, uint32_t ucode_data_address);

    // interp_guard.cpp: while a cutscene plays, a list that sends `dl`
    // without RT64's in-between frames (0: send `dl` as it is).
    uint32_t interp_guard(uint8_t* rdram, uint32_t dl_address, uint32_t game_dl);  // (game_dl: the game's own list, `dl` may be border_zoom's copy)
    void set_cutscene_playing(bool playing);
    // The next frame drawn goes without in-between frames (the planet select's
    // jumps); skip_between_drawing: a frame is being drawn, its list so far to `list`.
    void skip_between_frame();
    void skip_between_drawing(uint32_t list);
    bool cutscene_playing();  // (rt64_context.cpp: RT64 at the original refresh rate)

    // ------------------------------------------------------------ texture_upscale.cpp
    // [graphics] texture_filter_preset: textures enlarged with xBRZ (CPU),
    // Pixelated or a shader preset through RT64's texture dump and
    // replacements. _init: main thread, after filters::load; _gfx: send_dl's
    // thread, each task;
    // _present: RT64's present thread (menu draw hook); _stop: before RT64 ends.
    void texture_upscale_init();
    void texture_upscale_gfx(RT64::Application* app);
    void texture_upscale_present(RT64::Application* app);
    void texture_upscale_stop(RT64::Application* app);
    // Clear Filter Cache (the menu, on the present thread): the size of
    // cache/textures (and the older textures/ folder) when last measured;
    // _measure: measure it now; _clear: delete it all on the next frame, and
    // a filter that is on starts again from what is drawn.
    uint64_t texture_cache_bytes();
    void texture_cache_measure();
    void texture_cache_clear();
    // Rows of the game's frame shown with it on (the VI registers RT64 is
    // given say so, which also makes 320 x 228 RT64's source shape).
    inline constexpr int kBorderCropRows = 228;

    // ------------------------------------------------------------ frame_margins.cpp
    // Makes the task about to be drawn first repaint the frame's 10-pixel black
    // margins (which the game never redraws), for use after RT64 recreated its
    // render targets. Returns false if the list was left alone.
    bool fix_frame_margins(uint8_t* rdram, uint32_t dl_address);

    // ------------------------------------------------------------ sha1.cpp
    std::string sha1_hex(const uint8_t* data, size_t size);

    // ------------------------------------------------------------ rom.cpp
    struct RomInfo {
        std::filesystem::path path;
        std::string sha1;          // of the big-endian (.z64) image
        uint64_t xxh3 = 0;         // what librecomp keys stored ROMs on
        std::string internal_name; // header bytes 0x20..0x33, trailing spaces trimmed
        std::string byte_order;    // "z64", "v64" or "n64" as found on disk
        bool unpacked = false;     // path is a temporary .z64 unpacked from a .zip
        std::vector<uint8_t> image; // the ROM in big-endian (.z64) order
    };

    // Searches the command line, $KIRBY_ROM, the binary's directory, the
    // working directory and the data directory. Returns nullopt and fills
    // `why` when nothing usable is found.
    std::optional<RomInfo> find_rom(std::string& why);
    std::vector<std::filesystem::path> rom_search_paths();

    // ------------------------------------------------------------ rt64_context.cpp
    std::unique_ptr<ultramodern::renderer::RendererContext> create_render_context(
        uint8_t* rdram, ultramodern::renderer::WindowHandle window_handle, bool developer_mode);

    // ------------------------------------------------------------ input.cpp
    void input_init();
    // Main thread, after SDL_Init and before the game boots.
    void input_open_connected_pads();
    void input_handle_event(const SDL_Event& event);
    // Windows: Alt+Enter kept from DXGI (main.cpp), once RT64's swap chain is made.
    void guard_alt_enter(uint32_t window_thread_id);
    void input_poll();
    bool input_get(int controller_num, uint16_t* buttons, float* x, float* y);
    void input_set_rumble(int controller_num, bool on);
    ultramodern::input::connected_device_info_t input_device_info(int controller_num);
    void input_on_vi();
    // Gives every connected controller its port again, in the order they
    // connected (after the menu changed keyboard_port). Any thread.
    void input_reassign_ports();
    // Before the game maps its players to ports (func_80003DC0, each
    // frame): a port connected since its boot-time count joins the map.
    void input_sync_game_ports(uint8_t* rdram, recomp_context* ctx);
    // Co-op: player `player` (0-3) plays as the game's player, so the
    // game's controller 1 and theirs trade places (0: as they are).
    void input_set_lead(int player);
    // A player's own controller (port `player`), whoever leads.
    bool input_get_player(int player, uint16_t* buttons, float* x, float* y);
    // Whether that port has a controller plugged in now, or the keyboard.
    bool input_player_plugged(int player);
    // A port's buttons whether or not the game counts it (co-op's log).
    uint16_t input_port_buttons(int port);
    // VIs counted by input_on_vi (the clock of the scripted inputs).
    uint64_t input_game_frames();

    // ------------------------------------------------------------ test_pads.cpp
    // HALBERD_TEST_PADS: virtual controllers for unattended tests.
    bool test_pads_init(const char* text);
    void test_pads_update();  // main thread

    // ------------------------------------------------------------ input_script.cpp
    struct ScriptOutput {
        uint16_t buttons = 0;
        float x = 0.0f;
        float y = 0.0f;
        bool active = false;
    };
    // Parses KIRBY_INPUT_SCRIPT. Returns false (and prints why) on a syntax error.
    bool script_init(const char* text);
    bool script_enabled();
    // `frame` counts VIs since the game started.
    ScriptOutput script_sample(uint64_t frame);
    // Called once per VI with the VI count: advances the script (wait steps
    // poll game RAM here) and returns true when a QUIT entry is due.
    bool script_quit_due(uint64_t frame);

    // ------------------------------------------------------------ test_aids.cpp
    // Game RAM as the N64 sees it (vaddr 0x80000000.., big-endian values),
    // available once the game has started; false before that or when the
    // address is out of range or misaligned. size is 1, 2 or 4.
    bool test_ram_read(uint32_t vaddr, int size, uint32_t& out);
    bool test_ram_write(uint32_t vaddr, int size, uint32_t value);

    // ------------------------------------------------------------ audio.cpp
    void audio_init(bool have_audio_ucode);
    void audio_queue_samples(int16_t* data, size_t sample_count);
    size_t audio_frames_remaining();
    void audio_set_frequency(uint32_t freq);
    const char* audio_mode_description();
    // Output volume, 0.0 (mute) to 1.0 (full); any thread.
    void audio_set_volume(float volume);

    // ------------------------------------------------------------ rsp_ucode.cpp
    bool have_audio_microcode();
    const char* audio_microcode_description();
    // rsp_interp.cpp: n_aspMain from the ROM, interpreted.
    bool rsp_audio_load(const std::vector<uint8_t>& rom);
    bool rsp_audio_loaded();
    RspExitReason rsp_audio_run(uint8_t* rdram, uint32_t ucode_addr);
    RspUcodeFunc* get_rsp_microcode(const OSTask* task);

    // ------------------------------------------------------------ game_code.cpp
    // Recompiles the game code from the ROM (N64Recomp's live recompiler).
    bool game_code_build(std::vector<uint8_t>&& rom, std::string& why);
    void register_game_code();
    void game_code_offer_to_mods(bool loading);  // around librecomp's mod loading (game_registration.cpp)
    recomp_func_t* game_code_entrypoint();

    // ------------------------------------------------------------ mods.cpp
    struct ModInfo {
        std::string id;           // empty: it could not be opened
        std::string name;
        std::string version;
        std::string authors;
        std::string description;
        std::string problem;      // why it is off
        std::string note;         // about its files, on or off
        bool usable = true;
        bool included = false;    // comes with HALBERD (recomp/mods)
        bool loaded = false;      // included, with game code: loaded on or off (it asks: halberd_mod_on)
        bool live = false;        // switches while the game runs (else at the next start)
        bool on_at_start = false;
        bool patch = false;       // a ROM patch (patch.bps)
        bool only_patch = false;  // and nothing else
    };
    void mods_prepare();       // before the runtime starts
    void mods_patch_rom(std::vector<uint8_t>& image);  // before the game code is made
    void mods_patch_loaded_rom();  // before mods load
    void mods_before_game();   // before recomp::start_game
    bool mods_with_code();     // one of the mods that are on has game code
    bool mods_load_failed(const std::string& message);
    bool mods_retry_start();
    void mods_game_starts();   // game thread, the game's entry point
    // The menu's: a mod's options are librecomp's (get_mod_config).
    std::vector<ModInfo> mods_list();
    bool mod_enabled(const std::string& id);
    std::string mod_option_line(const std::string& id, const std::string& option);  // (mods.cpp, "options_from")
    void mod_option_unread(const std::string& id, const std::string& option);
    bool included_mod_on(const std::string& id);  // for the game's thread
    void mod_set_enabled(const std::string& id, bool on);
    void mod_options_changed();
    std::vector<std::string> mods_load_order();
    void mod_move(const std::string& id, int by);

    // ------------------------------------------------------------ crystal_tracker.cpp
    // [enhancements] crystal_tracker: the level's crystal shards under the
    // HUD's lives box, made shorter (wraps draw_kirby_lives).
    void crystal_tracker_around_lives(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);

    // ------------------------------------------------------------ kirby_looks.cpp
    void register_mod_exports();            // what mods can call of HALBERD's, before they load
    void kirby_looks_frame(uint8_t* rdram);  // once per game update (func_80000510)

    // ------------------------------------------------------------ boss_battles.cpp
    // Boss Battles Extended: three more bosses, a random order.
    void boss_battles_around_run(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);      // func_800A34C8
    void boss_battles_around_crystal(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);  // func_801D447C_ovl8

    // ------------------------------------------------------------ achievements.cpp
    // Recomp Achievements (RecompLauncher): once per game update, the entry
    // of func_80000510 (gtlMain's stack check). Does nothing off the launcher.
    void achievements_frame(uint8_t* rdram, recomp_context* ctx);

    // ------------------------------------------------------------ coop.cpp
    // [enhancements] coop: up to three more Kirbys on controllers 2-4 (see coop.cpp).
    void coop_bind(recomp_func_t* request_track_general, recomp_func_t* despawn, recomp_func_t* kirby_guarded,
                   recomp_func_t* hud_picture, recomp_func_t* draw_pip, recomp_func_t* change_hp,
                   recomp_func_t* rect_colour, recomp_func_t* spawn_rect, recomp_func_t* free_shadow,
                   recomp_func_t* play_music, recomp_func_t* bgm_volume, recomp_func_t* puff,
                   recomp_func_t* effect, recomp_func_t* effect_end, recomp_func_t* sound,
                   recomp_func_t* sleep);
    void coop_gulp_bind(recomp_func_t* dump_star, recomp_func_t* assign_process);  // a Kirby inhaling the other
    void coop_gulp_anim_bind(recomp_func_t* anim_set, recomp_func_t* anim_step);  // the one inhaled tumbling
    void coop_colours(uint8_t* rdram);  // once per game update, after kirby_looks_frame
    void coop_frame(uint8_t* rdram, recomp_context* ctx);  // entry of func_800F61A0
    void coop_new_game(uint8_t* rdram, recomp_context* ctx);  // entry of func_800A2CE4 (a game from the file select)
    void coop_thread_ended(uint8_t* rdram);  // a game thread ended (halberd_run_hook): its partner window closed
    // [enhancements] coop_friendly_fire: func_8010FC30 (a player entry against
    // an enemy's) and func_801105E8 (a player body hurt).
    void coop_bind_friendly_fire(recomp_func_t* overlap, recomp_func_t* hurt);
    // "Around" wraps: run with the wrapped function's original body.
    void coop_around_update(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);   // omGUpdateObj
    void coop_around_process(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);  // omGDispatchProc
    void coop_around_hurt(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);     // func_801105E8
    void coop_around_boarding(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original, uint32_t node);  // a helper's ride waits for Kirby on that node
    void coop_around_body(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);     // func_80111574
    void coop_around_shot(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);     // func_801117BC
    void coop_around_effect(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);   // func_80111A04
    void coop_around_draw(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);     // func_80123354
    void coop_around_hud_pip(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);  // draw_hp_segment
    void coop_around_hud_power(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);  // func_800BDAA8
    void around_change_hp(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);  // change_kirby_hp: Max Health
    void coop_around_hud_tick(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);  // func_800BD6E0
    void coop_around_lost(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);     // func_8011D40C
    void coop_around_crush(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);
    void coop_around_death(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);    // Kirby's death
    void coop_around_camera(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);        // func_800FBA98
    void coop_around_camera_focus(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);  // func_800FA5C0
    void coop_around_camera_limits(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);  // func_800FA92C
    void coop_around_door(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);  // func_80156050_ovl3
    void coop_around_crystal_pose(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);  // func_8011E438
    void coop_around_door_target(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);  // func_800F9438
    void coop_around_boss_health(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);  // func_800BC1FC
    void coop_around_small_tree_hit(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);  // func_801DDBA4_ovl11
    void coop_around_goal_game(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);    // func_801F0050_ovl10
    void coop_around_anim_wait(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);    // func_800AF27C
    void coop_around_request_track(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);  // request_track_general
    void coop_around_goal_hit(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);     // func_801F0EC8_ovl10
    void coop_around_sleep(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);        // ohSleep
    void coop_around_pool_pop(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);     // HS64_AObjPop, HS64_DObjPop, ...
    void coop_around_last_boss_made(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);  // func_801E0A74_ovl17
    void coop_around_last_boss_tick(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);  // func_801DBA8C_ovl17
    void coop_around_hud(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);           // func_800BDD08
    void coop_around_last_boss_camera(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);  // func_801DC98C_ovl17
    void coop_around_heap_reset(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);   // gtlResetHeap
    void coop_around_heap_check(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);   // gtlCheckBuffers
    // Whether an address (physical or 0x80......) is the game's memory: its
    // 8 MB, or what co-op adds to its pools and frames (coop.cpp).
    inline bool game_ram(uint32_t a) {
        a &= 0x00FFFFFF;
        return a < 0x00800000 || (a >= 0x00810000 && a < 0x00A00000);
    }
    void coop_around_om_init(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);      // HS64_omInit
    void coop_around_down_skip(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);  // (see coop.cpp)
    void coop_around_bgm_volume(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);  // auSetBGMVolume
    // A down's death music on a second sequence player, the level's song held (coop.cpp, "music").
    void coop_bind_music(recomp_func_t* seqp_new, recomp_func_t* seqp_bank, recomp_func_t* rom_read,
                         recomp_func_t* cseq_new, recomp_func_t* seqp_seq, recomp_func_t* seqp_play,
                         recomp_func_t* seqp_stop, recomp_func_t* seqp_vol, recomp_func_t* seqp_priority,
                         recomp_func_t* voice_vol);
    void coop_around_play_music(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);   // play_music
    void coop_around_audio_frame(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);  // alAudioFrame
    void coop_around_seq_handler(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);  // func_8002901C
    void coop_around_voice_pull(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);   // n_alEnvmixerPull
    void coop_around_seq_volume(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);   // alCSPSetVol
    void coop_around_sleep_forever(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);  // curObjSleepForever
    void coop_around_hold_process(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);  // func_800B1E08
    void coop_around_contact(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);  // func_80110150/B00/FD4
    void coop_around_show(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);  // func_800AFBB4: an object shown or hidden
    void coop_around_request_job(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);  // request_job
    void coop_around_scene_model(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);  // func_80152DB8_ovl6, func_80152EA8_ovl6
    void coop_around_scene_draw(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);   // func_8015170C_ovl6 and kin
    void coop_around_cutscene(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);     // func_80154D60_ovl6
    void coop_around_title(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);        // func_80151CEC_ovl4
    void coop_around_battle_results(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);  // func_80182FE8_ovl5
    bool coop_battles_perfect();  // (every player's health full after the Boss Battles)
    void coop_around_actor_draw(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);  // func_8019E128_ovl7
    void coop_around_title_draw(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);   // func_800AB2C0
    void coop_around_gameover_draw(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);  // func_800AB314
    void coop_around_level_run(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);    // func_800F6AD4
    // Power stars between the players (coop.cpp, "power stars").
    void coop_bind_stars(recomp_func_t* combine);
    void coop_around_model_is(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);       // func_800AA888
    void coop_around_slot_model_is(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);  // func_800AA8E4
    void coop_around_star_old(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);   // func_801C0588_ovl7, func_801C05E0_ovl7
    void coop_around_star_gone(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);  // func_801C06C8_ovl7
    void coop_around_star_combine(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);  // func_801A0244_ovl7
    void coop_bind_flyback_star(recomp_func_t* set_model);  // func_800A9864: the fly-back star's model
    void coop_bind_star_mix(recomp_func_t* mix);  // func_801BC27C_ovl7 (reqMixStarTrk), called
    void coop_around_held(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);  // func_801A9930_ovl7
    // Piggyback (coop.cpp, "ride"): func_801529C0_ovl3, Kirby's collision commit.
    void coop_around_ground(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);
    void coop_bind_ride(recomp_func_t* model_set);  // func_800A9760, an object's model (the Dedede ride's pose)
    // An enemy catching a Kirby (coop.cpp, "caught"): func_80169430_ovl3; func_8016BD24_ovl3 lets go.
    void coop_bind_caught(recomp_func_t* let_go);
    // Partners put beside the lead as they start (coop.cpp, "spots"): func_800F98EC, func_800F9020.
    void coop_bind_path(recomp_func_t* move, recomp_func_t* point);
    void coop_around_caught(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);
    void coop_around_stood_on(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);  // func_8011E244
    // King Dedede (coop.cpp, "dedede"): func_800F8560, the area's kind.
    void coop_around_area_kind(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);
    void coop_around_change_hp(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);

    // Names a code address inside the recompiled code ("func+0x1C"), for
    // crash reports; false if the address is not in it. No allocation.
    bool game_code_describe(const void* address, char* out, size_t out_size);
    // main.cpp: crash reporting for the calling thread (Windows keeps the
    // terminate handler per thread; every game thread calls this).
    void install_thread_crash_handlers();
    // Logs the message, opens the crash report window, ends the program.
    [[noreturn]] void fatal_error(const std::string& message);
    int32_t game_code_entrypoint_address();

    // ------------------------------------------------------------ game_registration.cpp
    recomp::GameEntry make_game_entry(const RomInfo& rom);
    std::string game_thread_name(const OSThread* t);
}

#endif
