// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: Online, Co-Op with others over the internet (online.cpp).

#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace halberd::online {

constexpr int kPeople = 4;  // on one PC, and in a game that is everyone's (Share::Screen)
constexpr int kSeats = 16;  // in a room, with a game each

// How much everyone shares: one game with one picture (Screen), or a game each
// (visitors.cpp): all in one room, in one stage, on the host's planet, or anywhere.
enum class Share { Screen, Room, Stage, Planet, Nothing };
constexpr int kShares = 5;

// ---- for the menu

enum class Place {
    None,     // in no room
    Opening,  // the host's room is not open yet
    Joining,  // the room has not answered yet
    Room,     // in one, before the game
    Starting, // the host's game is on its way to the others
    Playing,
};
struct Person {
    std::string name;  // "" nobody
    int ping = 0;      // ms to the host and back
    bool here = false;
    int pc = 0;        // their PC: the seat of the first player there
    int pad = 0;       // which of the players there (0 the first)
    uint32_t from = 0; // the step their input starts at (who joined while playing)
    int color = 0;     // Kirby Colors' pick: 0 Default, 1-4 the game's own, 5 a line of colors.txt
    std::string color_name, color_line;
};
struct View {
    Place place = Place::None;
    bool host = false;
    int me = 0;
    Share share = Share::Screen;
    std::string code;     // the room's, the host has it
    std::string own_code; // joining, and no answer yet: what the host can let this PC in with
    std::string problem;  // why there is no room, or not any more
    std::string note;     // about the one there is
    std::array<Person, kSeats> people;  // by seat
    int pcs = 0;          // how many are in
    std::string waiting_for;  // the game waits for them (a name)
    std::vector<std::string> want_in;  // they get in with Start Again
    bool waits = false;       // joining: this one is let in with the host's Start Again
};
View view();
void host_room(const std::string& name, int players, Share share);  // (players: on this PC)
void join_room(const std::string& code, const std::string& name, int players);
// The host's router lets in only whom this PC has sent something: it does, to
// the PC that shows this code (View::own_code). False: not one for this room.
bool let_in(const std::string& code);
void set_share(Share share);  // the host's, in the room
bool may_share(Share share);  // everyone in the room has a place with it
void set_colors();  // this PC's players' Kirby Colors, as they are now (while playing: the host's)
void start();  // the host's, for everyone: HALBERD starts again, in the same game
void leave();
void shut_down();  // HALBERD ends

// ---- a game with others

// Before anything of the data folder is read: is this HALBERD one of those
// that start() started?
void session_begin();
bool in_session();
bool session_known();  // session_begin has run
Share session_share();
bool shared_game();  // in one, and it is everyone's (online_sync.cpp)
bool own_games();    // in one, each PC with its own
// Co-Op's options: the host's are everyone's, also as they change while
// playing. `own` in, those that count for this update out.
using Rules = std::array<uint16_t, 9>;
Rules session_rules(const Rules& own);
bool host_rules(Rules& rules);                    // with a game each: what the host's PC tells the others (visitors.cpp)
void take_rules(const Rules& rules, Share share);  // and what a guest hears
void visit_send(const std::vector<uint8_t>& data);  // to the others (visitors.cpp)
void local_players(uint32_t pads);  // who plays here (a bit each), for the room's list
bool seat_free(int pad);            // whether this one of this PC's players may join
// What the game reads and writes (save, mods, their options, cheats): the
// player's own, or while a guest what the host sent.
std::filesystem::path state_dir();
void session_settings();  // after the settings are read: the host's mods and cheats
bool session_mod_allowed(const std::string& id);
bool session_cheat(const std::string& id);  // everyone has its codes
Person session_color(int player);  // (color and color_line)
// Someone else on this PC: joins if a place is free, and gives it back.
void want_player(int local);
void player_gone(int local);
float session_wide(float own);  // how wide the game thinks the picture is: the widest one's

// ---- the steps (online_sync.cpp), on the game's threads

struct StepInput {
    uint16_t buttons = 0;
    int8_t x = 0, y = 0;  // the stick, -80 to 80
    bool here = false;    // the player is there
};
using StepInputs = std::array<StepInput, kPeople>;

// Puts in this PC's input as of now (its players from 0), and waits (calling `yield`) until
// everyone's for `step` is there.
// The host's changes to mods and cheats (add_ons.cpp) in the one game for all:
// told with the inputs, they count from the same step on for everyone.
void step_change(const std::string& line);
std::vector<std::string> step_changes(uint32_t step);  // those that count from this one on
StepInputs take_step(uint32_t step, const StepInputs& own, void (*yield)(uint8_t*), uint8_t* rdram);
void checked(uint32_t step, uint32_t sum);  // what the game holds at this step, to compare
uint32_t session_players();                 // a bit each, as the game started
int session_me();
int session_local(int player);  // which of this PC's players, -1 another PC's
uint32_t session_seed();

} // namespace halberd::online
