// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: a mod's switch or option, or a cheat, changed in the menu.
// Alone it counts at once. Online the host changes them for everyone: with a
// game each it goes to the others as it is changed here (visitors.cpp); with one
// game for all it counts from the same step on everywhere (online.cpp).
//
// A change is a line: "m|<mod>|0 or 1", "o|<mod>|<option>|<b, u or n><value>",
// "c|<cheat>|0 or 1", "v|<cheat>|<value>".

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>
#include <variant>
#include <vector>

#include "halberd.hpp"
#include "librecomp/mods.hpp"
#include "menu.hpp"
#include "online.hpp"
#include "settings.hpp"
#include "visitors.hpp"

namespace {
constexpr const char* kColors = "halberd_kirby_colors";  // (its picks are each player's own: online.cpp)
constexpr const char* kCoOp = "halberd_co_op";            // (on for everyone; its options go with online.cpp's Rules)

std::vector<std::string> parts_of(const std::string& line) {
    std::vector<std::string> parts;
    for (size_t at = 0; at <= line.size();) {
        const size_t end = std::min(line.find('|', at), line.size());
        parts.push_back(line.substr(at, end - at));
        at = end + 1;
    }
    return parts;
}
} // namespace

// Main or game thread. Another PC's too: only of what is here.
void halberd::add_on_apply(const std::string& line) {
    const std::vector<std::string> p = parts_of(line);
    if (p.size() < 3 || p[0].size() != 1) return;
    if (online::in_session()) {
        fprintf(stdout, "[halberd] online: the host's %s\n", line.c_str());
        fflush(stdout);
        if (online::session_me() == 0) menu_save_soon();  // (the menu may be closed by now)
    }
    if (p[0] == "c") return cheat_set_enabled(p[1], p[2] == "1");
    if (p[0] == "v") return cheat_set_value(p[1], std::atoi(p[2].c_str()));
    if (p[0] == "m") {
        if (!online::in_session() || mod_switches_online(p[1])) mod_set_enabled(p[1], p[2] == "1");
        return;
    }
    if (p[0] != "o" || p.size() < 4 || p[3].size() < 2) return;
    const char* value = p[3].c_str() + 1;
    for (const auto& o : recomp::mods::get_mod_config_schema(p[1]).options) {
        if (o.id != p[2]) continue;
        switch (p[3][0]) {
            case 'b': recomp::mods::set_mod_config_value(p[1], p[2], *value == '1'); break;
            case 'u': recomp::mods::set_mod_config_value(p[1], p[2], static_cast<uint32_t>(std::strtoul(value, nullptr, 10))); break;
            case 'n': recomp::mods::set_mod_config_value(p[1], p[2], std::strtod(value, nullptr)); break;
            default: return;
        }
        mod_options_changed();
    }
}

namespace {
void change(const std::string& line) {
    namespace online = halberd::online;
    if (!online::in_session()) return halberd::add_on_apply(line);
    if (online::session_me() != 0) return;  // (the host's)
    if (line.rfind(std::string("o|") + kCoOp, 0) == 0) return halberd::add_on_apply(line);
    if (line.rfind(std::string("o|") + kColors, 0) == 0) {
        halberd::add_on_apply(line);
        return online::set_colors();
    }
    if (online::shared_game()) return online::step_change(line);
    halberd::add_on_apply(line);
    halberd::visitors::tell_change(line);
}
} // namespace

void halberd::change_mod(const std::string& id, bool on) { change("m|" + id + (on ? "|1" : "|0")); }
void halberd::change_cheat(const std::string& id, bool on) { change("c|" + id + (on ? "|1" : "|0")); }
void halberd::change_cheat_value(const std::string& id, int value) { change("v|" + id + "|" + std::to_string(value)); }
void halberd::change_option(const std::string& id, const std::string& option, const recomp::config::ConfigValueVariant& value) {
    const std::string to = "o|" + id + "|" + option + "|";
    if (const bool* b = std::get_if<bool>(&value)) return change(to + (*b ? "b1" : "b0"));
    if (const uint32_t* u = std::get_if<uint32_t>(&value)) return change(to + "u" + std::to_string(*u));
    if (const double* n = std::get_if<double>(&value)) {
        char text[40];
        snprintf(text, sizeof(text), "n%.9g", *n);
        return change(to + text);
    }
    if (online::in_session()) return;
    recomp::mods::set_mod_config_value(id, option, value);
    mod_options_changed();
}

// Whether a mod's switch may change while playing online: one that comes with
// HALBERD, so everyone has it. (Those switch without a new start.)
bool halberd::mod_switches_online(const std::string& id) {
    if (id == kColors || id == kCoOp) return false;
    for (const ModInfo& m : mods_list()) {
        if (m.id == id) return m.included && m.usable;
    }
    return false;
}

// Test aid: HALBERD_TEST_CHANGES=<update>=<line>;...: changed as from the menu
// Also what the Online page does: "host|<n>" (a room; its code goes to the file
// HALBERD_TEST_CODE), "join|" (with the code there), "start|", and in the game
// "share|<n>", "again|", "leave|".
void halberd::add_ons_test() {
    static const char* const env = std::getenv("HALBERD_TEST_CHANGES");
    if (env == nullptr) return;
    static uint32_t updates = 0;
    updates++;
    if (const char* file = std::getenv("HALBERD_TEST_CODE"); file != nullptr && updates % 30 == 0) {
        if (const online::View v = online::view(); v.host && !v.code.empty()) std::ofstream(file) << v.code << "\n";
    }
    const std::string all = env;
    for (size_t at = 0; at < all.size();) {
        const size_t end = std::min(all.find(';', at), all.size()), is = all.find('=', at);
        if (is < end && std::strtoul(all.c_str() + at, nullptr, 10) == updates) {
            const std::string line = all.substr(is + 1, end - is - 1);
            const char* const file = std::getenv("HALBERD_TEST_CODE");
            const std::string what = line.substr(0, line.find('|'));
            const auto share = static_cast<online::Share>(std::atoi(line.c_str() + std::min(line.size(), what.size() + 1)));
            const bool on = online::in_session();
            if (what == "host" && !on) online::host_room(settings().online_name, settings().online_players, share);
            else if (what == "start" && !on) online::start();
            else if (what == "again" && on) online::start();
            else if (what == "leave" && on) online::leave();
            else if (what == "share" && on) online::set_share(share);
            else if (what == "join" && !on && file != nullptr) {
                std::string code;
                std::ifstream(file) >> code;
                online::join_room(code, settings().online_name, settings().online_players);
            } else if (what.size() == 1) change(line);
        }
        at = end + 1;
    }
}
