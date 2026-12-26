// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Co-Op, part of co_op.cpp: RDRAM, the state of the players, their places among the objects.

// ---------------------------------------------------------------- RDRAM
// N64Recomp keeps RDRAM as native-endian 32-bit words (byte address ^ 3).
inline uint32_t& word(uint8_t* rdram, uint32_t a) {
    return *reinterpret_cast<uint32_t*>(rdram + (a & 0x00FFFFFC));
}
inline uint8_t& byte_at(uint8_t* rdram, uint32_t a) {
    return rdram[(a & 0x00FFFFFF) ^ 3];
}
inline uint16_t& half(uint8_t* rdram, uint32_t a) {
    return *reinterpret_cast<uint16_t*>(rdram + ((a & 0x00FFFFFE) ^ 2));
}
inline float word_float(uint8_t* rdram, uint32_t a) {
    float f;
    std::memcpy(&f, &word(rdram, a), sizeof(f));
    return f;
}

void swap_slots(uint8_t* rdram, uint32_t a, uint32_t b) {
    for (const ObjectArray& arr : kObjectArrays) {
        switch (arr.element) {
            case 1: std::swap(byte_at(rdram, arr.address + a), byte_at(rdram, arr.address + b)); break;
            case 2: std::swap(half(rdram, arr.address + 2 * a), half(rdram, arr.address + 2 * b)); break;
            default:
                for (uint32_t k = 0; k < arr.element; k += 4) {
                    std::swap(word(rdram, arr.address + arr.element * a + k), word(rdram, arr.address + arr.element * b + k));
                }
                break;
        }
    }
}

void copy_slot_word(uint8_t* rdram, uint32_t array, uint32_t from, uint32_t to) {
    word(rdram, array + 4 * to) = word(rdram, array + 4 * from);
}

// ---------------------------------------------------------------- state

struct Pad {
    uint16_t held = 0, pressed = 0, held_long = 0, released = 0;
    int8_t x = 0, y = 0;
    int repeat = 0;
};

// A Kirby going down while another plays on (see "lives").
// A place a Kirby stood on in this room (see "footing").
struct Footing {
    uint32_t area = ~0u;  // D_800BE508 then (~0: none)
    uint32_t rail[std::size(kRailArrays)] = {};
    std::array<uint8_t, kPositionStateSize> state{};
};

struct Down {
    bool active = false;
    uint32_t gobj = 0;    // the Kirby going down
    bool anim = false;    // through the game's death; else (a pit) out at once
    bool done = false;    // its death process is over; its animation plays on
    int shown = 0;        // frames of it since
};

// A partner too far away flies back to the lead as a star (see "return").
struct Return {
    bool active = false;
    int frame = 0, frames = 0;
    float from[3] = {};
    uint32_t sparkle = 0;  // the star's sparkles (an effect generator)
    uint32_t star = 0;     // the spinning star with them (flyback_star_make), its slot
    int to = 0;            // the place it flies to (set down by it as it is then), or -1: the spot below
    uint32_t rail[std::size(kRailArrays)] = {};  // that spot on the path (kRailArrays)
    std::array<uint8_t, kPositionStateSize> state{};  // and its idea of it (gPositionState)
    bool pose = false;     // it holds up the boss's crystal as it lands
    bool seat = false;     // to its seat on a helper's ride ("dedede"): it rides from when it lands
};

// A partner inhaled by another Kirby (see "gulp"): one per partner place,
// its victim's.
struct Gulp {
    enum Phase { kNone, kPull, kMouth, kFlying } phase = kNone;
    int holder = 0;  // the place of the Kirby holding it
    uint32_t victim_gobj = 0;
    uint32_t star = 0, star_gobj = 0;  // the dump star standing in for it
    int frames = 0;
    float from[3] = {};
    float scale[3] = {1.0f, 1.0f, 1.0f};  // its model's, before
    float damage = 0.0f;       // what a swallow costs it (gulp_begin)
    float hp = 0.0f;           // the health the gulp gives
    uint32_t power = 0;        // its power, which the star carries (the gulp gives it)
    bool swallowing = false;   // the holder swallowing it (the gulp, or its star told to go)
    bool hit = false;          // the star hit an enemy
    uint32_t anim = 0;         // what its model plays (see victim_anim); 0 its own
    bool up = false;           // held up over the holder's head (it shows there)
    float yaw = 0.0f;          // its model's turn while it flies
    bool stopped = false;      // the star hit something (an enemy or not)
    uint32_t rail[4] = {};     // where the star was last on the path, and its position
    float at[3] = {};
    float facing = 1.0f;
    // where it was caught: its place on the path, and its idea of it
    uint32_t caught_rail[std::size(kRailArrays)] = {};
    std::array<uint8_t, kPositionStateSize> caught_state{};
};

// A Kirby by its place (0 the lead, 1-3 the partners; see the top).
struct Kirby {
    int person = -1;  // who plays it (0-3), -1 nobody; place 0 always has one
    // partners
    bool active = false;
    uint32_t gobj = 0;
    std::vector<uint8_t> globals;  // its copy of kPlayerGlobals, in order (bytes, N64 order)
    bool fell = false;
    Return ret;
    int offscreen_frames = 0;
    int far_frames = 0;
    int beside = -1;        // in the last boss's fight: frames left of its way out from behind the lead (-1: not there yet)
    int fresh_windows = 0;  // windows left in which it starts at the lead's spot
    bool stacked = false;   // put on the lead's spot (a start, catch_up): steps out of it (step_out)
    int step_frames = 0;
    float step_best = 0.0f;
    bool step_back = false;  // its spot ahead was taken (a wall, a ledge): it steps behind the lead instead
    uint32_t target[5] = {};  // where the door on its piece of path leads (around_door_target)
    bool target_set = false;
    Gulp gulp;  // it is held by another Kirby
    // any place
    Down down;
    float hp_seen = -1.0f;  // its health last frame (-1: not yet)
    float meal = 0.0f;      // what it ate since would heal, its own health full or not (change_kirby_hp)
    bool squeezed = false;   // under a door closing as it came in: to the lead
    Footing footing[2];      // where it last stood: [0] lately, [1] the one before ("footing")
    int footing_frames = 0;
};

// Who plays: each person's controller, read once a frame.
struct Person {
    Pad pad;
    float step = 0.0f;   // step_out: the stick pushed for it while it does not move itself
    bool own = false;    // its controller moves it (this frame)
    int start_held = 0;
    int cooldown = 0;
    bool plugged = false;  // its controller has been there
    int unplugged = 0;     // frames since it went
    float left_with = 0.0f;  // the health it had as it left the game (0: it did not)
    enum class Life { None, Paid, Owed } life = Life::None;  // went down: with a life to spare or not ("lives")
};

struct Coop {
    Kirby k[kPlayers];  // by place
    Person people[kPlayers];
    // inside a partner's window
    bool swapped = false;
    std::thread::id window_thread;  // the game thread that opened it (thread_ended)
    int in = 0;  // the partner whose window it is
    uint32_t p1_gobj = 0;
    uint32_t counts_before[3] = {};
    std::array<bool, 0x70> free_before{};
    std::array<uint8_t, 10> saved_pad0{};
    uint32_t saved_entry_node = 0, saved_entry_progress = 0;
    bool lead_fell = false;
    int hud_split = 0;  // the HUD shows the players (draw_split_hud): 2 in rows, 4 in quadrants; 0 not
    // The ability box as the HUD picture had it (its frame is part of the
    // picture), kept while it is split; empty when not kept.
    std::vector<uint16_t> hud_box;
    uint16_t hud_band[26] = {};  // the health bar's own colour by line, behind the pips (draw_quarter_pip)
    bool final_down = false;  // all down: the game's own death, a life lost
    int door_in = 0;          // a Kirby walks into a door alone (1, 2 once its walk shows), the others stay
    bool life_lost = false;   // that death ended the room: it starts again (life_lost())
    uint32_t played = 0;      // the people who played in this level (by bit), but for those who dropped out
    // While Kirbys go down, the level's song and its end (see "lives").
    bool song_pending = false;  // the level's song comes back after the death music
    uint32_t song = 0;
    int song_wait = 0;
    uint32_t level_end[3] = {};  // D_800D6B54, D_800D6B58, D_800BE4F8 before
    int partner_door = 0;   // a partner went into a door: it leads through it (its place)
    int partner_boards = 0; // a partner walked up to a helper's ride: it leads onto it (its place)
    bool pose = false;      // everyone holding up a boss's crystal (around_crystal_pose)
    int pose_by = 0;        // the place whose pickup byte leads
    bool pose_lead_pending = false;  // the lead's pose still to start (level_frame)
    float cam_shift[3] = {};  // where the camera leans from the lead now (eased as the camera moves)
    float cam_target[3] = {};  // where it should lean (level_frame)
    int cam_node = -1;          // the lead's path node at the last camera tick (-1: none yet in this room)
    bool cam_new_lead = false;  // another Kirby leads since that tick (swap_roles): its own place on the path
    float cam_last[2][6] = {};  // the camera's look-at point and eye at the last two ticks
    float cam_carry[6] = {};    // a jump at a node change, eased out (around_camera_limits)
    bool door_through = false;  // a partner went into its door: that target stands
    uint32_t door_target[5] = {};
    int lead_back = 0;  // player 1 came back as a partner (its place): it leads again once it is set up
    uint32_t boss_gobj = 0;  // the boss whose health was made more (around_boss_health)
    // Health sharing (see "share"): a while after one eats, touching
    // another gives them as much.
    struct Share {
        int frames = 0;  // left of the while
        int giver = 0;   // its place
        float amount = 0.0f;
        bool candy = false;  // the giver ate the invincibility candy: those touched are invincible too
        uint32_t sparkle = 0;
        int sparkle_frames = 0;
        bool waited = false;  // (trace)
        uint32_t level_song = 0;      // as that began
        int candy_far[kPlayers] = {};  // by place: frames of it another PC's Kirby shares (0 none)
        int candy_seen[kPlayers] = {-1, -1, -1, -1};  // by place: its invincibility frames left last frame (0 none)
        // a partner's health pips, by person, ticking to its health as the
        // game's own do (tick_partner_pips); -1 shown as it is
        int pips[kPlayers] = {-1, -1, -1, -1};
        int pip_wait[kPlayers] = {};
        // a kiss (see "smooch"): the two kissing (their objects, the giver's
        // first), every Kirby held for it, those that gain at its end
        int kiss_frame = -1;
        uint32_t kiss_gobj[2] = {};
        uint32_t kiss_held[kPlayers] = {};
        uint32_t kiss_gets[kPlayers] = {};
        float kiss_gain = 0.0f;  // (each gets what fits of it)
        uint32_t kiss_candy = 0;  // the object of the one whose invincibility is shared; 0 none
        float kiss_mid[3] = {};
        bool kiss_far = false;  // with a Kirby of another PC (kiss_gobj[1] none): each PC has its own one's
    } share;
    // The goal room's game for everyone (see "goal").
    uint32_t goal_end = 0xFFFFFFFF;  // the level-end object the first to finish made
    uint32_t goal_prizes[7] = {};
    bool goal_prizes_restore = false;
    int goal_taken[7] = {};        // each prize: the place (+1) of the Kirby that landed on it
    uint32_t goal_hidden[7] = {};  // prizes out of a Kirby's clean-up loop, until it sleeps
    bool goal_hiding = false;
    float goal_line = 0.0f;  // the z the lead walked in along
    bool goal_line_set = false;
    float goal_in_x[kPlayers] = {};  // each place: the x where its walk in ended
    bool goal_in_set[kPlayers] = {};
    uint32_t boss_hp_bits = 0;  // and what it was made
    uint32_t boss_slot = 0;     // the last boss whose bar started (for the test aid)
    int boss_bar_frame = -1;
    int stutter = 0;  // frames in which nothing runs
    int frames = 0;
};
Coop g;

// The mod's switch and options (mod.json), as they were when this game
// update began.
struct Options {
    bool on = false;
    bool deaths_use_lives = true;   // a Kirby going down costs a life (none left: back with half the health)
    enum Battles : uint32_t { kPermadeath, kTogether, kRevive };
    uint32_t boss_battles = kPermadeath;  // one who goes down there: out until the run ends, takes the others along, or is back at the next boss
    bool leave_on_unplug = false;   // a player whose controller is unplugged leaves
    bool friendly_fire = false;     // a Kirby's ability attacks hurt the other Kirbys
    enum Damage : uint32_t { kNoDamage, kOneHealth, kAllHealth };
    uint32_t swallow_damage = kOneHealth;  // what a swallowed Kirby loses
    enum Steals : uint32_t { kStealHealth = 1, kStealPower = 2 };
    uint32_t swallow_steals = kStealHealth | kStealPower;  // what of it the other one gets
    int boss_health = 100;          // % of a boss's own health added per extra player
    bool side_by_side = true;       // the HUD's layout: everyone's health and ability at full size
    int flight_exhaustion = 100;    // % of a floating Kirby's tiring added per Kirby on its head ("ride")
} g_options;

int g_windows = 0;  // partner windows since the last trace
const bool g_trace = [] {
    const char* t = std::getenv("HALBERD_COOP_TRACE");
    return t != nullptr && t[0] == '1';
}();

recomp_func_t* g_request_track_general = nullptr;
recomp_func_t* g_crystal_pose = nullptr;  // func_8011E438, seen by around_crystal_pose
recomp_func_t* g_despawn = nullptr;       // func_800B1900(slot)
recomp_func_t* g_kirby_guarded = nullptr; // func_801103C4(slot): nonzero while Kirby cannot be hurt
recomp_func_t* g_hud_picture = nullptr;   // func_800A8BAC(id): a HUD picture (16-byte header)
recomp_func_t* g_draw_pip = nullptr;      // draw_hp_segment(i, filled)
recomp_func_t* g_change_hp = nullptr;     // change_kirby_hp(f32)
recomp_func_t* g_rect_colour = nullptr;   // utilSetRectColorFullScreen(r, g, b)
recomp_func_t* g_spawn_rect = nullptr;    // utilSpawnRect(alpha, rate, end)
recomp_func_t* g_free_shadow = nullptr;   // func_800FF1CC(particle): a ground shadow given back
recomp_func_t* g_play_music = nullptr;    // play_music(player, song)
recomp_func_t* g_bgm_volume = nullptr;    // auSetBGMVolume(player, volume)
recomp_func_t* g_puff = nullptr;          // func_800FD754(kind, x, y, z): an enemy's death effect
recomp_func_t* g_effect = nullptr;        // func_800A8234(bank, layer, kind): an effect generator
recomp_func_t* g_effect_end = nullptr;    // func_800A22D4(generator)
recomp_func_t* g_play_sound = nullptr;    // play_sound(id)
recomp_func_t* g_sleep = nullptr;         // ohSleep(frames), in a process

bool goal_room(uint8_t* rdram);  // goal, below
void scene_frame(uint8_t* rdram);  // scenes, below
bool scene_holds(uint8_t* rdram, int i);
bool scene_hides(uint8_t* rdram, int i);
bool is_scene_action(uint32_t action);  // a move the game makes for Kirby (scenes, below)
void step_out(uint8_t* rdram);
void lead_to_partner(uint8_t* rdram, int i);  // lives, below
uint32_t pickup_word(uint8_t* rdram, int i);  // the crystal pose, below
void follow_pickup(uint8_t* rdram, int i, uint32_t from);
void let_go_climb(uint8_t* rdram, int i);
void scene_draw(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original, uint32_t gobj);
void scene_partner_left(int person);
void test_p2_input(int person, uint16_t& buttons, float& x);  // power stars, below (a test aid)
void star_test_aids(uint8_t* rdram, bool in_level);
uint32_t flyback_star_make(uint8_t* rdram, const recomp_context* ctx, int person);  // (power stars, below)
void flyback_star_place(uint8_t* rdram, uint32_t star, const float pos[3], int frame);
void flyback_star_remove(uint8_t* rdram, const recomp_context* ctx, uint32_t star);
void pass_powers(uint8_t* rdram, const recomp_context* ctx);
bool star_hit_test(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original);
void other_caught(uint8_t* rdram, int i, int by, uint32_t slot, uint16_t inhaling);
void update_ride(uint8_t* rdram);  // piggyback, below
void ride_pad(uint8_t* rdram, int place);
void ride_draw(uint8_t* rdram, uint32_t gobj, bool before);
int smooch_pair(uint8_t* rdram, int giver, int taker, float d2);  // smooch, below
void smooch_begin(uint8_t* rdram, const recomp_context* ctx, int giver, int taker, float gain, const float mid[3]);
int stack_base(int p);
uint32_t ks_get(uint8_t* rdram, int i, uint32_t address, int n);  // gulp, below
void ks_set(uint8_t* rdram, int i, uint32_t address, int n, uint32_t v);
int ride_under(int place);  // the place a Kirby rides on, -1 none (piggyback, below)
void smooch_cancel(uint8_t* rdram);
void far_share(uint8_t* rdram, const recomp_context* ctx, const float hp[]);  // ("others")
bool smooching(uint8_t* rdram, int i);
bool in_ride(int place);  // riding or carrying (piggyback, below)
bool riding(int place);
bool ride_pair(int a, int b);
void update_dedede(uint8_t* rdram, const recomp_context* ctx);  // King Dedede, below
bool dedede_carries(uint8_t* rdram);
bool dedede_aboard(int place);
bool dedede_together(int a, int b);
bool dedede_seat_at(uint8_t* rdram, int i, float out[3]);
void dedede_seated(int i);
bool lead_boards(uint8_t* rdram);
bool lead_watches(uint8_t* rdram);
void dedede_pad(uint8_t* rdram);
bool dedede_swap(uint8_t* rdram, int i);
void dedede_draw(uint8_t* rdram, recomp_context* ctx, recomp_func_t* draw, uint32_t gobj);
bool helper_stays(uint8_t* rdram, uint32_t slot);
bool boards_another(uint8_t* rdram, uint32_t node);
void helper_colours(uint8_t* rdram, uint32_t gobj);
void start_frame(uint8_t* rdram, recomp_context* ctx);  // start, below
bool ring_node(uint8_t* rdram, uint32_t node);  // a ring arena's path ("the camera's focus")
uint32_t ports_in_use(uint8_t* rdram);  // a bit a player: those with a controller the game counts, and player 1
bool here(int person);                  // has a controller, or the keyboard
bool scene_shows(uint8_t* rdram, int person);  // stands beside Kirby in the cutscenes and the like
void start_out(int person, bool out);
void start_down(uint8_t* rdram, int person);  // the player went down
bool start_lost(uint8_t* rdram, int person);  // and stays out (the Boss Battles)
bool start_any_lost(uint8_t* rdram);
bool perfect_draw(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original, uint32_t gobj);  // ("results")
void start_refused(int person, int cooldown);
bool start_shows(uint8_t* rdram, int person);
void select_draw(uint8_t* rdram, recomp_context* ctx, recomp_func_t* original, uint32_t gobj, uint32_t slot);
bool ride_process(uint8_t* rdram, const recomp_context* ctx, uint32_t proc, uint32_t gobj);
bool ride_seated(uint8_t* rdram, int place);

// ---------------------------------------------------------------- places
// Helpers by place: `for_partners` runs f(i) for places 1-3.

template <typename F>
void for_partners(F&& f) {
    for (int i = 1; i < kPlayers; i++) f(i);
}

int lead_person() {
    return g.k[0].person < 0 ? 0 : g.k[0].person;
}

// Any partner in the game (its object made; it may be going down).
bool any_active() {
    for (int i = 1; i < kPlayers; i++) {
        if (g.k[i].active) return true;
    }
    return false;
}

size_t globals_size() {
    size_t n = 0;
    for (const Region& r : kPlayerGlobals) n += r.size;
    return n;
}

// Where a global's bytes are in a partner's copy (-1: not a player global).
long globals_at(uint32_t address, uint32_t size) {
    size_t at = 0;
    for (const Region& r : kPlayerGlobals) {
        if (address >= r.address && address + size <= r.address + r.size) return static_cast<long>(at + address - r.address);
        at += r.size;
    }
    return -1;
}

// The HUD's own words (what it shows, the boss bar) are the screen's, not a
// player's: they stay. The HUD's tick can run, or go on, while a partner's
// object waits in its window, and with the partner's words in place it
// painted the boss bar out.
void swap_globals(uint8_t* rdram, Kirby& p) {
    const auto screen = [](uint32_t a) {
        return a >= kHudScreen.address && a < kHudScreen.address + kHudScreen.size &&
               std::find(std::begin(kHudOwn), std::end(kHudOwn), a & ~3u) == std::end(kHudOwn);
    };
    size_t at = 0;
    for (const Region& r : kPlayerGlobals) {
        for (uint32_t i = 0; i < r.size; i++, at++) {
            if (!screen(r.address + i)) std::swap(byte_at(rdram, r.address + i), p.globals[at]);
        }
    }
}

void copy_globals_out(uint8_t* rdram, Kirby& p) {
    p.globals.resize(globals_size());
    size_t at = 0;
    for (const Region& r : kPlayerGlobals) {
        for (uint32_t i = 0; i < r.size; i++) {
            p.globals[at++] = byte_at(rdram, r.address + i);
        }
    }
}

// A partner's copy of one global word (outside its window).
void set_word(int i, uint32_t address, uint32_t value) {
    const long at = globals_at(address, 4);
    if (at < 0 || g.k[i].globals.empty()) return;
    for (int b = 0; b < 4; b++) g.k[i].globals[at + b] = static_cast<uint8_t>(value >> (24 - 8 * b));
}
uint32_t get_word(int i, uint32_t address) {
    const long at = globals_at(address, 4);
    if (at < 0 || g.k[i].globals.empty()) return 0;
    const std::vector<uint8_t>& v = g.k[i].globals;
    return (uint32_t(v[at]) << 24) | (uint32_t(v[at + 1]) << 16) | (uint32_t(v[at + 2]) << 8) | v[at + 3];
}

// A partner's copy of a run of global bytes, from where they are in RDRAM.
void set_bytes(uint8_t* rdram, int i, uint32_t address, uint32_t size, uint32_t from) {
    const long at = globals_at(address, size);
    if (at < 0 || g.k[i].globals.empty()) return;
    for (uint32_t b = 0; b < size; b++) g.k[i].globals[at + b] = byte_at(rdram, from + b);
}
void get_bytes(uint8_t* rdram, int i, uint32_t address, uint32_t size, uint32_t to) {
    const long at = globals_at(address, size);
    if (at < 0 || g.k[i].globals.empty()) return;
    for (uint32_t b = 0; b < size; b++) byte_at(rdram, to + b) = g.k[i].globals[at + b];
}

// One region of the player globals traded with a partner's copy.
void swap_region(uint8_t* rdram, int i, uint32_t address, uint32_t size) {
    const long at = globals_at(address, size);
    if (at < 0 || g.k[i].globals.empty()) return;
    for (uint32_t b = 0; b < size; b++) std::swap(byte_at(rdram, address + b), g.k[i].globals[at + b]);
}

uint32_t float_bits(float f) {
    uint32_t b;
    std::memcpy(&b, &f, sizeof(b));
    return b;
}

void write_pad(uint8_t* rdram, uint32_t address, const Pad& p) {
    half(rdram, address + 0) = p.held;
    half(rdram, address + 2) = p.pressed;
    half(rdram, address + 4) = p.held_long;
    half(rdram, address + 6) = p.released;
    byte_at(rdram, address + 8) = static_cast<uint8_t>(p.x);
    byte_at(rdram, address + 9) = static_cast<uint8_t>(p.y);
}

// Partner i's object is there (outside its window).
bool alive(uint8_t* rdram, int i) {
    const uint32_t slot = kSlotOf[i];
    return g.k[i].active && word(rdram, kJobKind + 4 * slot) == kKirbyJob && word(rdram, kGObjOf + 4 * slot) == g.k[i].gobj;
}

bool going_down(int i) {
    return g.k[i].down.active;
}

bool any_down() {
    for (const Kirby& k : g.k) {
        if (k.down.active) return true;
    }
    return false;
}

// Partner i plays: in the game and not going down.
bool playing(uint8_t* rdram, int i) {
    return alive(rdram, i) && !going_down(i);
}

// Partner i is held in another Kirby's mouth (or rides its star): see "gulp".
bool held_far(int i);     // in one on another PC's ("others")
bool holding_far(int i);  // it holds one of another PC's
bool far_holds(uint32_t gobj);
bool held(int i) {
    return (i > 0 && g.k[i].gulp.phase != Gulp::kNone) || held_far(i);
}
// Kirby i holds a partner; or takes part in a gulp either way.
bool holding(int i) {
    for (int v = 1; v < kPlayers; v++) {
        if (g.k[v].gulp.phase != Gulp::kNone && g.k[v].gulp.holder == i) return true;
    }
    return holding_far(i);
}
bool any_gulp() {
    for (int v = 1; v < kPlayers; v++) {
        if (g.k[v].gulp.phase != Gulp::kNone) return true;
    }
    return false;
}

// A partner playing, the first; 0 if none. `free`: one not held in a
// mouth (to take the lead's place).
int first_playing(uint8_t* rdram, bool free = false) {
    for (int i = 1; i < kPlayers; i++) {
        if (playing(rdram, i) && !(free && held(i))) return i;
    }
    return 0;
}

int playing_count(uint8_t* rdram) {
    int n = 0;
    for_partners([&](int i) { n += playing(rdram, i) ? 1 : 0; });
    return n;
}

// The partner whose object `gobj` is (outside a window); 0 if none.
int partner_of_gobj(uint32_t gobj) {
    if (g.swapped || gobj == 0) return 0;
    for (int i = 1; i < kPlayers; i++) {
        if (g.k[i].active && g.k[i].gobj == gobj) return i;
    }
    return 0;
}

// The partner whose slot is `slot`; 0 if none.
int partner_of_slot(uint32_t slot) {
    for (int i = 1; i < kPlayers; i++) {
        if (g.k[i].active && kSlotOf[i] == slot) return i;
    }
    return 0;
}

// An object a partner made (its inhale, its shots, enemies it caught):
// parent its slot. Runs as the partner's, in its place; 0 if none.
int owned_by(uint8_t* rdram, uint32_t gobj) {
    if (g.swapped || gobj == 0) return 0;
    const uint32_t slot = word(rdram, gobj + kGObjObjId);
    if (slot == 0 || slot >= kSlots || word(rdram, kGObjOf + 4 * slot) != gobj) return 0;
    const int i = partner_of_slot(word(rdram, kParentOf + 4 * slot));
    return (i != 0 && slot != kSlotOf[i] && alive(rdram, i)) ? i : 0;
}

bool is_partner_slot(uint32_t slot) {
    for (int i = 1; i < kPlayers; i++) {
        if (kSlotOf[i] == slot) return true;
    }
    return false;
}

bool node_ok(uint8_t* rdram, uint32_t node);  // (on a piece of this room's path, below)

// A level, or a boss in Boss Battles (func_800A34C8: one after the other).
bool level_played(uint8_t* rdram) {
    const uint32_t state = word(rdram, kGameState);
    return state == kStateInLevel || state == kStateBossBattles;
}

// Partner i becomes player 1 for one call (see the top of the file).
// `itself`: the partner's own object runs (not one of its belongings).
void enter(uint8_t* rdram, int i, bool itself = true) {
    Kirby& p = g.k[i];
    const uint32_t slot = kSlotOf[i];
    g.p1_gobj = word(rdram, kJobKind) == kKirbyJob ? word(rdram, kGObjOf) : 0;
    swap_slots(rdram, 0, slot);
    swap_globals(rdram, p);
    word(rdram, p.gobj + kGObjObjId) = 0;
    if (g.p1_gobj != 0) {
        word(rdram, g.p1_gobj + kGObjObjId) = slot;
    }
    for (int b = 0; b < 10; b++) {
        g.saved_pad0[b] = byte_at(rdram, kPlayerController0 + b);
    }
    const Pad& pad = g.people[p.person < 0 ? 0 : p.person].pad;
    write_pad(rdram, kPlayerController0, pad);
    write_pad(rdram, kKirbyController, pad);
    g.counts_before[0] = word(rdram, kBodies.count);
    g.counts_before[1] = word(rdram, kShots.count);
    g.counts_before[2] = word(rdram, kEffects.count);
    for (uint32_t s = 0; s < kSlots; s++) g.free_before[s] = word(rdram, kJobKind + 4 * s) == 0xFFFFFFFF;
    const bool fresh = itself && p.fresh_windows > 0;
    if (fresh) p.fresh_windows--;
    // (once the lead's start has run, in a new room: until then the room's own entry)
    if (fresh && node_ok(rdram, word(rdram, kRailNode + 4 * slot))) {
        g.saved_entry_node = word(rdram, kEntryNode);
        g.saved_entry_progress = word(rdram, kEntryProgress);
        word(rdram, kEntryNode) = word(rdram, kRailNode + 4 * slot);  // player 1's, in the partner's slot now
        word(rdram, kEntryProgress) = word(rdram, kRailProgress + 4 * slot);
    } else {
        g.saved_entry_node = g.saved_entry_progress = 0xFFFFFFFF;
    }
    g.swapped = true;
    g.in = i;
    g.window_thread = std::this_thread::get_id();
    g_windows++;
}

void leave(uint8_t* rdram) {
    const int i = g.in;
    Kirby& p = g.k[i];
    const uint32_t slot = kSlotOf[i];
    // Hit list entries made just now carry slot 0: they are the partner's.
    const HitList* lists[] = {&kBodies, &kShots, &kEffects};
    for (int l = 0; l < 3; l++) {
        const uint32_t count = std::min<uint32_t>(word(rdram, lists[l]->count), lists[l]->capacity);
        for (uint32_t e = g.counts_before[l]; e < count; e++) {
            uint32_t& owner = word(rdram, lists[l]->entries + kHitStride * e);
            if (owner == 0) owner = slot;
        }
    }
    for (int b = 0; b < 10; b++) {
        byte_at(rdram, kPlayerController0 + b) = g.saved_pad0[b];
    }
    if (g.saved_entry_node != 0xFFFFFFFF) {
        word(rdram, kEntryNode) = g.saved_entry_node;
        word(rdram, kEntryProgress) = g.saved_entry_progress;
    }
    swap_globals(rdram, p);
    swap_slots(rdram, 0, slot);
    if (g.p1_gobj != 0) {
        word(rdram, g.p1_gobj + kGObjObjId) = 0;
    }
    // Objects made just now with parent slot 0 were made by the partner.
    for (uint32_t s = 1; s < kSlots; s++) {
        if (!is_partner_slot(s) && g.free_before[s] && word(rdram, kJobKind + 4 * s) != 0xFFFFFFFF &&
            word(rdram, kParentOf + 4 * s) == 0) {
            word(rdram, kParentOf + 4 * s) = slot;
            colour_slot(rdram, s, false, p.person);
        }
    }
    g.swapped = false;
    g.in = 0;
    if (word(rdram, kJobKind + 4 * slot) == kKirbyJob && word(rdram, kGObjOf + 4 * slot) == p.gobj) {
        word(rdram, p.gobj + kGObjObjId) = slot;
    } else {
        p.active = false;  // its object went away during the call
    }
}

// Calls a game function from a hook, on a copy of the registers (same
// stack), so the hooked function's own registers are left as they were.
int32_t call(uint8_t* rdram, const recomp_context* ctx, recomp_func_t* f, uint32_t a0, uint32_t a1 = 0,
             uint32_t a2 = 0, uint32_t a3 = 0) {
    recomp_context c = *ctx;
    c.r4 = static_cast<gpr>(static_cast<int32_t>(a0));
    c.r5 = static_cast<gpr>(static_cast<int32_t>(a1));
    c.r6 = static_cast<gpr>(static_cast<int32_t>(a2));
    c.r7 = static_cast<gpr>(static_cast<int32_t>(a3));
    f(rdram, &c);
    return static_cast<int32_t>(c.r2);
}

void call_f(uint8_t* rdram, const recomp_context* ctx, recomp_func_t* f, float a) {
    recomp_context c = *ctx;
    c.f12.fl = a;
    f(rdram, &c);
}

// Every player's controller (their own port, whoever leads).
void update_pads() {
    for (int person = 0; person < kPlayers; person++) {
        uint16_t buttons = 0;
        float x = 0.0f;
        float y = 0.0f;
        if (!halberd::input_get_player(person, &buttons, &x, &y)) {
            buttons = 0;
            x = y = 0.0f;
        }
        test_p2_input(person, buttons, x);
        Person& who = g.people[person];
        who.own = x != 0.0f || y != 0.0f || (buttons & 0x0F00) != 0;
        if (!who.own && who.step != 0.0f) {  // as if its player pushed the stick (step_out)
            x = who.step;
            buttons |= who.step < 0.0f ? 0x0200 : 0x0100;  // L_JPAD / R_JPAD, as the stick gives them
        }
        Pad& p = who.pad;
        p.pressed = buttons & ~p.held;
        p.released = p.held & ~buttons;
        // the game's auto-repeat (contpad.c): on a change, then every 4 frames after 15
        if (buttons != p.held) {
            p.held_long = p.pressed;
            p.repeat = 15;
        } else if (--p.repeat > 0) {
            p.held_long = 0;
        } else {
            p.held_long = buttons;
            p.repeat = 4;
        }
        p.held = buttons;
        p.x = static_cast<int8_t>(std::lround(std::clamp(x, -1.0f, 1.0f) * 80.0f));
        p.y = static_cast<int8_t>(std::lround(std::clamp(y, -1.0f, 1.0f) * 80.0f));
    }
}

void gulp_clear_mouth(uint8_t* rdram, int i);  // ("gulp")
void spot_new(int i);  // ("spots", below)
void spot_fresh(uint8_t* rdram, const recomp_context* ctx, int i);
bool spot_waits(int i);
void react_traded(uint8_t* rdram, int i);  // ("reactions")
void spot_scene_over(int i);
void spot_frame(uint8_t* rdram, const recomp_context* ctx);
void spot_glide(int i, uint8_t* rdram, uint32_t dobj);

// Partner place i made for `person`.
void spawn(uint8_t* rdram, recomp_context* ctx, int i, int person, bool new_room = false) {
    Kirby& p = g.k[i];
    const uint32_t slot = kSlotOf[i];
    const uint32_t saved_current = word(rdram, kOmCurrentObj);
    word(rdram, kOmCurrentObj) = 0;
    const int32_t made = call(rdram, ctx, g_request_track_general, kKirbyJob, slot, slot + 1);
    word(rdram, kOmCurrentObj) = saved_current;
    if (made != static_cast<int32_t>(slot)) {
        fprintf(stdout, "[halberd] co-op: no room for player %d (slot taken)\n", person + 1);
        fflush(stdout);
        return;
    }
    p.gobj = word(rdram, kGObjOf + 4 * slot);
    p.person = person;
    word(rdram, p.gobj + kGObjOnAnimate) = kKirbyOnAnimate;
    copy_globals_out(rdram, p);           // starts as a copy of player 1's, set up by plyInit on its first run
    gulp_clear_mouth(rdram, i);           // but not what is in player 1's mouth (plyInit would make it again)
    set_word(i, kShadow, 0);              // nor player 1's shadow (its own is made in plyInit; none in the last boss's fight)
    p.active = true;
    set_word(i, kKirbyHp, 0x40C00000);    // 6.0f until level_frame sets what it gets
    set_word(i, kHudHpTarget, 6);
    set_word(i, kKirbyHp + 4, 0);         // no ability
    set_word(i, kHudPower, 0);            // (its HUD copy too: player 1's was copied)
    p.fell = false;
    p.ret = {};
    p.down = {};
    p.hp_seen = -1.0f;  // (its health is set just after)
    p.target_set = false;
    g.final_down = false;
    g.share.frames = 0;
    models_gone(true);  // (model caches may have moved)
    p.beside = -1;
    p.fresh_windows = 30;  // its first frames: update and processes, plyInit among them
    p.stacked = true;
    spot_new(i);  // (put beside the lead once it is set up)
    p.step_frames = 0;
    p.step_best = 0.0f;
    p.step_back = false;
    bool others = false;
    for_partners([&](int o) { others = others || (o != i && alive(rdram, o)); });
    if (!others) {  // the first (or a new room): the camera starts on the lead
        g.cam_shift[0] = g.cam_shift[1] = g.cam_shift[2] = 0.0f;
        g.cam_target[0] = g.cam_target[1] = g.cam_target[2] = 0.0f;
        g.cam_node = -1;
        g.frames = 0;
    }
    p.far_frames = 0;
    p.offscreen_frames = 0;
    if (new_room) {
        fprintf(stdout, "[halberd] co-op: player %d comes along to the new room\n", person + 1);
    } else {
        fprintf(stdout, "[halberd] co-op: player %d joined\n", person + 1);
    }
    fflush(stdout);
}

void restore_hud(uint8_t* rdram, const recomp_context* ctx);

// The puff enemies go in (their usual death effect, kind 0), where Kirby i is.
void puff_out(uint8_t* rdram, recomp_context* ctx, int i) {
    const uint32_t slot = kSlotOf[i];
    if (g_puff == nullptr || !alive(rdram, i)) return;
    call(rdram, ctx, g_puff, 0, word(rdram, kPosX + 4 * slot), word(rdram, kPosY + 4 * slot), word(rdram, kPosZ + 4 * slot));
}

// Whether a ground shadow is one of this room's in use: its model part
// (func_800FF144) is there, points back at it and hangs on the shadows'
// object. Giving back another room's crashed the game (func_80009DF4(NULL)).
bool shadow_ok(uint8_t* rdram, uint32_t shadow) {
    constexpr uint32_t kShadowPart = 0x24, kPartShadow = 0x84, kPartObject = 0x04, kShadowsObject = 0x8012B998;
    if ((shadow >> 24) != 0x80 || !halberd::game_ram(shadow) || (shadow & 3) != 0) return false;
    const uint32_t part = word(rdram, shadow + kShadowPart);
    if ((part >> 24) != 0x80 || !halberd::game_ram(part) || (part & 3) != 0) return false;
    return word(rdram, part + kPartShadow) == shadow && word(rdram, part + kPartObject) == word(rdram, kShadowsObject);
}

void despawn(uint8_t* rdram, recomp_context* ctx, int i, const char* why) {
    Kirby& p = g.k[i];
    const uint32_t slot = kSlotOf[i];
    const bool was_alive = alive(rdram, i);
    if (p.ret.active && was_alive && p.ret.sparkle != 0 && g_effect_end != nullptr) call(rdram, ctx, g_effect_end, p.ret.sparkle);
    if (p.ret.active && was_alive) flyback_star_remove(rdram, ctx, p.ret.star);
    p.ret = {};
    if (g.share.sparkle != 0 && was_alive && g_effect_end != nullptr) call(rdram, ctx, g_effect_end, g.share.sparkle);
    smooch_cancel(rdram);
    g.share = {};
    if (g.lead_back == i) g.lead_back = 0;
    g.pose = g.pose_lead_pending = false;
    g.pose_by = 0;
    p.target_set = false;
    if (g.partner_door == i) g.partner_door = 0;
    if (g.partner_boards == i) g.partner_boards = 0;
    if (was_alive && g_despawn != nullptr) {
        call(rdram, ctx, g_despawn, slot);
    }
    // Its ground shadow (D_8012E944, made by Kirby's init; the game only
    // gives it back when the room goes).
    if (was_alive && g_free_shadow != nullptr && shadow_ok(rdram, get_word(i, kShadow))) {
        call(rdram, ctx, g_free_shadow, get_word(i, kShadow));
    }
    if (was_alive) set_word(i, kShadow, 0);
    // What the partner made goes with them (an enemy they were holding
    // would otherwise be pulled to an empty slot).
    for (uint32_t s = 1; s < kSlots && g_despawn != nullptr && was_alive; s++) {
        if (!is_partner_slot(s) && word(rdram, kJobKind + 4 * s) != 0xFFFFFFFF && word(rdram, kParentOf + 4 * s) == slot) {
            call(rdram, ctx, g_despawn, s);
        }
    }
    p.active = false;
    p.down = {};
    p.hp_seen = -1.0f;
    if (p.person >= 0) g.people[p.person].cooldown = 30;
    fprintf(stdout, "[halberd] co-op: player %d left (%s)\n", p.person + 1, why);
    fflush(stdout);
    p.person = -1;
    if (!any_active()) restore_hud(rdram, ctx);
}

// A Kirby's piece of path (D_800E5F90, per slot) indexes the room's track
// nodes (D_80129114: their count, then 0x10-byte records, the Kirby node
// first): func_800F9438 and the path code read the record's node with no
// check. A partner's from elsewhere (another room's, another Kirby's
// stale copy) would be read past them (a NULL node: a crash).
constexpr uint32_t kTrackTable = 0x80129114;
bool in_kseg0(uint32_t a) {
    return (a >> 24) == 0x80 && halberd::game_ram(a);
}
bool node_ok(uint8_t* rdram, uint32_t node) {
    const uint32_t table = word(rdram, kTrackTable);
    if (!in_kseg0(table)) return true;  // no track to go by
    const uint32_t count = word(rdram, table), nodes = word(rdram, table + 4);
    if (!in_kseg0(nodes) || count == 0 || count > 0x10000) return true;
    return node < count && in_kseg0(word(rdram, nodes + 0x10 * node));
}

// Partner i to where player 1 is on the level's path.
void catch_up(uint8_t* rdram, int i) {
    const uint32_t slot = kSlotOf[i];
    if (!node_ok(rdram, word(rdram, kRailNode))) return;  // (the lead's start not run yet: on no piece of this room's path)
    for (uint32_t a : kRailArrays) copy_slot_word(rdram, a, 0, slot);
    for (uint32_t a : kVelocities) word(rdram, a + 4 * slot) = 0;
    // and its own idea of where it is on the path (else it moves back)
    set_bytes(rdram, i, kPositionState, kPositionStateSize, kPositionState);
    g.k[i].offscreen_frames = 0;
    g.k[i].far_frames = 0;
    g.k[i].stacked = true;
    g.k[i].step_frames = 0;
    g.k[i].step_best = 0.0f;
    g.k[i].step_back = false;
    let_go_climb(rdram, i);
}

// Before partner i runs (past its first windows, whose start sets its
// own): on no piece of this room's path, it is put on the lead's. Told once
// for each of its objects.
void rail_check(uint8_t* rdram, int i) {
    const uint32_t slot = kSlotOf[i], node = word(rdram, kRailNode + 4 * slot);
    if (g.swapped || g.k[i].fresh_windows > 0 || node_ok(rdram, node) || !node_ok(rdram, word(rdram, kRailNode))) return;
    static uint32_t told[kPlayers] = {};
    if (g_trace || told[i] != g.k[i].gobj) {
        fprintf(stdout, "[halberd] co-op: player %d put back on the path (node %d of %u)\n", g.k[i].person + 1, static_cast<int32_t>(node),
                word(rdram, word(rdram, kTrackTable)));
        fflush(stdout);
        told[i] = g.k[i].gobj;
    }
    catch_up(rdram, i);
}

// Whether a slot's position is in the picture, by the game's own view x
// projection (widened as the picture is, game_code.cpp).
bool on_screen(uint8_t* rdram, uint32_t slot) {
    auto m = [&](int i, int j) { return word_float(rdram, kViewProjection + 4 * (4 * i + j)); };
    const float x = word_float(rdram, kPosX + 4 * slot);
    const float y = word_float(rdram, kPosY + 4 * slot) + 20.0f;  // Kirby's middle, not his feet
    const float z = word_float(rdram, kPosZ + 4 * slot);
    const float w = m(0, 3) * x + m(1, 3) * y + m(2, 3) * z + m(3, 3);
    if (!(w > 0.0f)) {
        return false;
    }
    const float sx = (m(0, 0) * x + m(1, 0) * y + m(2, 0) * z + m(3, 0)) / w;
    const float sy = (m(0, 1) * x + m(1, 1) * y + m(2, 1) * z + m(3, 1)) / w;
    return std::fabs(sx) <= 1.05f && std::fabs(sy) <= 1.15f;
}

// A Kirby's health: the lead's own, a partner's copy.
float health(uint8_t* rdram, int i) {
    if (i == 0) return word_float(rdram, kKirbyHp);
    float hp;
    const uint32_t bits = get_word(i, kKirbyHp);
    std::memcpy(&hp, &bits, sizeof(hp));
    return hp;
}

void set_partner_health(int i, float hp) {
    set_word(i, kKirbyHp, float_bits(hp));
    set_word(i, kHudHpTarget, static_cast<uint32_t>(static_cast<int32_t>(hp)));
}

// The slot (and player) drawn recoloured when `gobj` is drawn: a Kirby of
// player 2-4, the lead's or a partner's; slot 0xFFFFFFFF for anything else.
uint32_t person_slot(uint8_t* rdram, uint32_t gobj, int& person) {
    person = 0;
    if (!g_options.on || gobj == 0 || g.swapped) return 0xFFFFFFFF;
    if (recoloured(lead_person()) && gobj == word(rdram, kGObjOf)) {
        person = lead_person();
        return 0;
    }
    const int i = partner_of_gobj(gobj);
    if (i != 0 && recoloured(g.k[i].person)) {
        person = g.k[i].person;
        return kSlotOf[i];
    }
    return 0xFFFFFFFF;
}
