// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: Online. Everyone's PC runs the whole game, and they send each
// other only what is pressed: the game does the same with the same input
// (online_sync.cpp), so all see the same one, with Co-Op's one screen.
//
//   - A room: the host's PC answers on a UDP port, the others find it by the
//     room's code (online_net.cpp). They only talk to the host, which passes on.
//   - start(): the host sends its save, which of the mods that come with HALBERD
//     and which cheats are on, and their options. Then every HALBERD starts
//     again, as the game has to be the same from its first update on. The
//     guests keep what they were sent apart (data folder/online), so nothing of
//     theirs changes; only the host's save goes on.
//   - Playing: the input a PC reads now is for a few updates later (`delay`), so
//     that it is there in time. Each packet has all the other does not have yet,
//     so a lost one costs nothing but time. A game that lacks someone's input
//     waits for it. Who makes others wait gives their own input later from then on.
//   - Someone who is gone (they say so, or are silent for long) is one who
//     presses nothing: the host decides from which update on, for everyone.
//     The input of a place nobody has is the host's (nothing pressed).
//   - One more player on a PC (START on another controller) asks the host for a
//     place. It gives one from an update a little later on (Person::from): up to
//     there the input is the host's, then that PC's. Giving it back ends that
//     PC's input at some update, from which on it is the host's again.

#include "online.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <random>
#include <sstream>
#include <thread>
#include <utility>

#include "halberd.hpp"
#include "online_net.hpp"
#include "settings.hpp"
#include "visitors.hpp"

namespace fs = std::filesystem;

namespace halberd::online {
namespace {

using Clock = std::chrono::steady_clock;
using Bytes = std::vector<uint8_t>;

constexpr uint32_t kMagic = kGamePacket;
constexpr const char* kCoOp = "halberd_co_op";
constexpr const char* kColors = "halberd_kirby_colors";
constexpr size_t kPartSize = 1000, kMostParts = 1024;
constexpr size_t kMostInputs = 48;  // of a player in one packet
constexpr uint32_t kCheckEvery = 32;

double ms_since(Clock::time_point t) { return std::chrono::duration<double, std::milli>(Clock::now() - t).count(); }
uint32_t now_ms() { return static_cast<uint32_t>(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count()); }

// ---------------------------------------------------------------- packets

enum class Type : uint8_t { Join = 1, Welcome, Refuse, Room, Ping, Pong, Part, Need, Go, Input, Bye, Colors, Want, Give, Visit, Players, Wait, Knock };

struct Writer {
    Bytes data;
    Writer(Type type, uint64_t token, int me) {
        u32(kMagic);
        u8(static_cast<uint8_t>(type));
        u64(token);
        u8(static_cast<uint32_t>(me));  // who it is from
    }
    void u8(uint32_t v) { data.push_back(static_cast<uint8_t>(v)); }
    void u16(uint32_t v) { u8(v >> 8), u8(v); }
    void u32(uint32_t v) { u16(v >> 16), u16(v); }
    void u64(uint64_t v) { u32(static_cast<uint32_t>(v >> 32)), u32(static_cast<uint32_t>(v)); }
    void text(const std::string& s) {
        const size_t n = std::min<size_t>(s.size(), 255);
        u8(static_cast<uint32_t>(n));
        data.insert(data.end(), s.begin(), s.begin() + static_cast<std::ptrdiff_t>(n));
    }
};
struct Reader {
    const Bytes& data;
    size_t at = 0;
    bool ok = true;
    explicit Reader(const Bytes& d) : data(d) {}
    uint32_t u8() {
        if (at >= data.size()) return ok = false, 0;
        return data[at++];
    }
    uint32_t u16() { const uint32_t a = u8(); return a << 8 | u8(); }
    uint32_t u32() { const uint32_t a = u16(); return a << 16 | u16(); }
    uint64_t u64() { const uint64_t a = u32(); return a << 32 | u32(); }
    std::string text() {
        const size_t n = u8();
        if (at + n > data.size()) return ok = false, "";
        std::string s(data.begin() + static_cast<std::ptrdiff_t>(at), data.begin() + static_cast<std::ptrdiff_t>(at + n));
        at += n;
        return s;
    }
};

// Letters, digits and such only: names are shown on others' PCs.
std::string clean(const std::string& name, size_t most = 16) {
    std::string out;
    for (const unsigned char c : name) {
        if (c >= 0x20 && c < 0x7F && out.size() < most) out += static_cast<char>(c);
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    out.erase(0, std::min(out.find_first_not_of(' '), out.size()));
    return out.empty() ? "Kirby" : out;
}

// ---------------------------------------------------------------- the game that is sent
//
// Names and values, one after the other: "mod:<id>", "cheat:<id>",
// "value:<id>", "file:<path in the data folder>", and a few of its own.

struct Pack {
    std::vector<std::pair<std::string, std::string>> all;
    const std::string* find(const std::string& key) const {
        for (const auto& [k, v] : all) {
            if (k == key) return &v;
        }
        return nullptr;
    }
    std::string get(const std::string& key) const {
        const std::string* v = find(key);
        return v != nullptr ? *v : "";
    }
    void set(const std::string& key, const std::string& value) {
        for (auto& [k, v] : all) {
            if (k == key) {
                v = value;
                return;
            }
        }
        all.emplace_back(key, value);
    }
};

void put(Bytes& out, const std::string& s) {
    for (int i = 3; i >= 0; i--) out.push_back(static_cast<uint8_t>(s.size() >> (8 * i)));
    out.insert(out.end(), s.begin(), s.end());
}
Bytes to_bytes(const Pack& p) {
    Bytes out;
    for (const auto& [k, v] : p.all) put(out, k), put(out, v);
    return out;
}
bool from_bytes(const Bytes& in, Pack& p) {
    size_t at = 0;
    auto take = [&](std::string& s) {
        if (in.size() - at < 4) return false;
        const size_t n = size_t(in[at]) << 24 | size_t(in[at + 1]) << 16 | size_t(in[at + 2]) << 8 | in[at + 3];
        at += 4;
        if (n > in.size() - at) return false;
        s.assign(in.begin() + static_cast<std::ptrdiff_t>(at), in.begin() + static_cast<std::ptrdiff_t>(at + n));
        at += n;
        return true;
    };
    while (at < in.size()) {
        std::string k, v;
        if (!take(k) || !take(v)) return false;
        p.all.emplace_back(std::move(k), std::move(v));
    }
    return true;
}

std::string read_file(const fs::path& path) {
    std::ifstream f(path, std::ios::binary);
    std::stringstream s;
    s << f.rdbuf();
    return s.str();
}
bool write_file(const fs::path& path, const void* data, size_t size) {
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    f.write(static_cast<const char*>(data), static_cast<std::streamsize>(size));
    f.close();
    return f.good();
}

// (By player: two HALBERDs on one PC may share the data folder.)
fs::path online_dir(int player) { return options().data_dir / "online" / ("player-" + std::to_string(player + 1)); }
std::string save_name() { return "saves/" + std::string(reinterpret_cast<const char*>(kGameId)) + ".bin"; }

// Only these are taken from a host: folder, one more at most, plain name.
bool good_path(const std::string& path) {
    if (path == save_name()) return true;
    if (path.size() > 200 || path.find("..") != std::string::npos) return false;
    for (const unsigned char c : path) {
        if (!(std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '/' || c == ' ')) return false;
    }
    auto is = [&](const char* folder, const char* end, int slashes) {
        return path.rfind(folder, 0) == 0 && path.size() > std::strlen(folder) + std::strlen(end) && path.ends_with(end) &&
               std::count(path.begin(), path.end(), '/') == slashes;
    };
    return is("mod_config/", ".json", 1) || is("cheats/", ".toml", 1) || is("mods/", ".txt", 2);
}

Pack make_pack() {
    Pack p;
    const fs::path own = options().data_dir;
    auto file = [&](const fs::path& path, const std::string& name) {
        std::error_code ec;
        if (!fs::is_regular_file(path, ec) || fs::file_size(path, ec) > (256u << 10) || !good_path(name)) return;
        p.set("file:" + name, read_file(path));
    };
    file(own / save_name(), save_name());
    for (const ModInfo& m : mods_list()) {
        if (!m.included) continue;
        p.set("mod:" + m.id, m.id == kCoOp || mod_enabled(m.id) ? "1" : "0");
        file(own / "mod_config" / (m.id + ".json"), "mod_config/" + m.id + ".json");
    }
    std::error_code ec;
    for (const auto& folder : fs::directory_iterator(own / "mods", ec)) {  // (changed Kirby colors)
        if (!folder.is_directory(ec)) continue;
        for (const auto& f : fs::directory_iterator(folder.path(), ec)) {
            if (f.path().extension() == ".txt") file(f.path(), "mods/" + folder.path().filename().string() + "/" + f.path().filename().string());
        }
    }
    // (Those that are off too: the host may switch them on later.)
    size_t codes = 0;
    for (const CheatInfo& c : cheats_list()) {
        const std::string name = c.id.substr(0, c.id.find('/')), to = "file:cheats/" + name + ".toml";
        for (const char* folder : {"cheats", "patches"}) {
            const fs::path path = own / folder / (name + ".toml");
            if (!fs::is_regular_file(path, ec) || !p.get(to).empty()) continue;
            if (!c.enabled && codes + fs::file_size(path, ec) > (128u << 10)) continue;
            file(path, "cheats/" + name + ".toml");
            codes += p.get(to).size();
        }
        const bool ours = !fs::exists(own / "cheats" / (name + ".toml"), ec) && !fs::exists(own / "patches" / (name + ".toml"), ec);
        if (ours || !p.get(to).empty()) p.set("has:" + c.id, "1");
        if (c.needs_value) p.set("value:" + c.id, std::to_string(c.value));
        if (c.enabled) p.set("cheat:" + c.id, "1");
    }
    return p;
}

// ---------------------------------------------------------------- the state

struct Link {  // a PC this one talks to: the host's three guests, a guest's host
    Address address;
    std::string name;
    uint32_t nonce = 0;  // the guest's own number: a second Join of the same one
    float wide = 1.0f;
    int ping = 0;
    Clock::time_point heard = Clock::now(), pinged{}, sent{};
    bool known = false;  // the address is
    bool met = false;    // it was heard from (not yet: its HALBERD may still be starting)
    int count = 1;       // players it asked for
    size_t need = 0;     // parts it has
    bool full = false;   // all of them
    bool joins = false;  // comes into a game that goes on: it is sent the game, and starts
    std::array<uint32_t, kPeople> has{};   // how many inputs of each it has
    std::array<uint16_t, kPeople> late{};  // how many updates it waited for each
};

struct Waiting {  // who asked to join a game that goes on
    uint32_t nonce = 0;
    std::string name;
    int count = 1;
    float wide = 1.0f;
    Address address;
    Clock::time_point heard{};
};

struct Knock {  // a PC the host's router is to let in: it is sent something, until it answers
    Address address;
    Clock::time_point until{};
};

struct State {
    std::mutex mutex;
    std::vector<Knock> knocks;
    uint64_t seen_by = 0;  // the host, when its router did not open the port (stay_seen)
    bool opened = false;   // it did (a guest's too), and is told when this PC leaves
    std::vector<Waiting> waiting_room;
    Bytes late_pack;            // the game for who joins now
    Clock::time_point late_since{};
    Place place = Place::None;
    bool host = false;
    int me = 0;
    std::string name, code, own_code, problem, note;
    uint16_t key = 0;
    uint64_t token = 0;
    uint32_t nonce = 0;
    int count = 1;  // players on this PC
    Share share = Share::Screen;
    std::array<Person, kSeats> people;  // by seat
    std::array<Person, kPeople> colors;  // this PC's players', only that of them
    std::array<Link, kSeats> links;  // the host's by seat; a guest's is [0]
    Clock::time_point since = Clock::now();

    // Starting
    Bytes pack;                 // the host's
    std::vector<Bytes> parts;   // a guest's, as they come
    size_t have_parts = 0, size = 0;
    uint32_t pack_id = 0;       // which pack that is (id_of)
    Clock::time_point go{};     // the host said Go from then on
    bool gone = false;          // on the way to the next HALBERD
    bool waits = false;         // a guest, until the host's Start Again

    // Playing
    std::array<std::vector<StepInput>, kPeople> inputs;
    uint32_t room_number = 0;  // of the Room packets, the last one sent or taken
    std::array<bool, kPeople> wants{};      // this PC's players who ask for a place
    std::array<Clock::time_point, kPeople> wants_since{};
    std::array<uint32_t, kPeople> giving{};  // places going back: where this PC's input ends, 0: none
    std::array<uint16_t, kPeople> late{};
    uint32_t step = 0, delay = 3, least_delay = 2;
    uint16_t made_late = 0, made_late_before = 0;  // how many updates others waited for this one
    int calm = 0;
    bool tell = false;         // the host: people changed, a Room packet at once
    int waiting = -1;
    Clock::time_point waiting_since{};
    bool changed = false;      // own input since the last packet
    std::array<uint32_t, 64> sums{};
    uint32_t summed = 0;       // steps, of the last one
    std::array<std::pair<uint32_t, uint32_t>, kPeople> their_sum{};
    bool apart = false;
    bool alone = false;        // a guest whose host is gone
    uint32_t pads = 0;         // with a game each: who plays on this PC
    // Co-Op's options: those now, and those from a step on (with one game for
    // everyone they go with the inputs: who has the inputs of that step has them).
    Rules rules{}, next_rules{};
    uint32_t rules_from = 0;
    bool rules_known = false;
    // The host's changes to mods and cheats in the one game for all.
    struct Change {
        uint32_t number, from;  // it counts from this step on
        std::string line;
        bool done = false;
    };
    std::deque<Change> changes;                   // on their way to the others, or to come
    std::map<std::string, std::string> to_change;  // the host: the ones to send next, by what they change
    uint32_t change_number = 0;
};
State g;
std::unique_ptr<Socket> g_socket;  // the thread's
std::thread g_thread;
std::atomic<bool> g_stop{false};

// The session this HALBERD was started for.
struct Session {
    bool on = false, host = false;
    int me = 0;
    Share share = Share::Screen;
    uint32_t players = 0;
    float wide = 1.0f;
    uint32_t seed = 0;
    Pack pack;
};
Session g_session;
bool g_begun = false;
std::atomic<bool> g_late_wanted{false};  // State::late_pack is to be made
std::atomic<int> g_share{0};  // the session's now (the host may change the bounds while playing)
// Which of this PC's players has each place, -1: none (any thread).
std::array<std::atomic<int>, kPeople> g_local{-1, -1, -1, -1};

std::mt19937_64& chance() {
    static std::mt19937_64 r{(uint64_t(std::random_device{}()) << 32) ^ std::random_device{}()};
    return r;
}

void say(const std::string& what) {
    fprintf(stdout, "[halberd] online: %s\n", what.c_str());
    fflush(stdout);
}

bool playing() { return g.place == Place::Playing; }

int seats() { return g.share == Share::Screen ? kPeople : kSeats; }  // (locked)

// A PC goes by the first of its players: g.me, `from`, a link's place.
template <class F>
void for_links(F&& f) {  // (locked) those there are: player, link
    for (int p = 0; p < kSeats; p++) {
        if (g.host ? (p != 0 && g.people[p].here && g.people[p].pc == p) : p == 0) f(p, g.links[p]);
    }
}
int pcs_here() {  // (locked)
    int n = 0;
    for (int p = 0; p < kSeats; p++) n += g.people[p].here && g.people[p].pc == p;
    return n;
}
void add_people(int first, int count, const std::string& name, const std::vector<int>& places) {  // (locked)
    for (int i = 0; i < count; i++) {
        Person& p = g.people[places[static_cast<size_t>(i)]];
        p = {};
        p.name = i == 0 ? name : name + "-" + std::to_string(i + 1);
        p.here = true;
        p.pc = first;
        p.pad = i;
    }
}

void fill_people(Writer& w) {
    w.u32(++g.room_number);
    w.u8(static_cast<uint32_t>(g.share));
    w.u8(static_cast<uint32_t>(std::count_if(g.people.begin(), g.people.end(), [](const Person& p) { return p.here || !p.name.empty(); })));
    for (int seat = 0; seat < kSeats; seat++) {
        const Person& p = g.people[seat];
        if (!p.here && p.name.empty()) continue;
        w.u8(static_cast<uint32_t>(seat));
        w.u8(p.here ? 1 : 0);
        w.text(p.name);
        w.u16(static_cast<uint32_t>(std::clamp(p.ping, 0, 9999)));
        w.u8(static_cast<uint32_t>(p.pc));
        w.text(p.color_name);
        w.u8(static_cast<uint32_t>(p.pad));
        w.u32(p.from);
        w.u8(static_cast<uint32_t>(p.color));
        w.text(g.share == Share::Screen ? p.color_line : "");  // (else visitors.cpp tells)
    }
}

// A player of `pc` gets a place, if one is free (the host's to give; or this
// PC's own, once the host is gone). As `look`: their color.
bool give_place(int pc, int pad, const Person& look) {  // (locked)
    int at = -1;
    for (int p = 0; p < kPeople; p++) {
        if (g.people[p].here && g.people[p].pc == pc && g.people[p].pad == pad) return true;
        if (!g.people[p].here && g.giving[p] == 0 && at < 0) at = p;
    }
    if (at < 0) return false;
    auto& in = g.inputs[at];
    // Another PC hears of it before then.
    const size_t later = pc == g.me ? 1 : 20 + static_cast<size_t>(std::clamp(g.links[pc].ping, 0, 1000)) / 8;
    const size_t from = std::max<size_t>(in.size(), g.step + g.delay) + later;
    in.resize(from);
    const std::string name = g.people[pc].name;
    Person& p = g.people[at];
    p = look;
    p.name = name + "-" + std::to_string(pad + 1);
    p.here = true;
    p.pc = pc;
    p.pad = pad;
    p.ping = g.people[pc].ping;
    int& count = pc == g.me ? g.count : g.links[pc].count;  // (asked for: not one that only lies there)
    count = std::max(count, pad + 1);
    p.from = static_cast<uint32_t>(from);
    if (pc == g.me) g_local[at] = pad;
    say(p.name + " joined as player " + std::to_string(at + 1));
    return true;
}

// With a game each: who plays on a PC now, of those there is a seat for.
void seat_pads(int pc, uint32_t pads) {  // (locked) the host
    for (int pad = 1; pad < kPeople; pad++) {
        int at = -1, free = -1;
        for (int p = 0; p < kSeats; p++) {
            if (g.people[p].here && g.people[p].pc == pc && g.people[p].pad == pad) at = p;
            if (!g.people[p].here && free < 0 && p < seats()) free = p;
        }
        const bool in = (pads >> pad & 1) != 0;
        if (in == (at >= 0) || (in && free < 0)) continue;
        if (in) {
            Person& p = g.people[free];
            p = {};
            p.name = g.people[pc].name + "-" + std::to_string(pad + 1);
            p.here = true;
            p.pc = pc;
            p.pad = pad;
            if (pc == g.me) {
                p.color = g.colors[pad].color;
                p.color_name = g.colors[pad].color_name;
                p.color_line = g.colors[pad].color_line;
            }
        } else {
            g.people[at] = {};
        }
        g.tell = true;
    }
}

// This PC's players in the room, a bit each: as many as were asked for, and
// everyone who has a controller. (One place of a shared game is a guest's.)
uint32_t room_pads() {  // (locked)
    uint32_t pads = (1u << g.count) - 1;
    for (int i = 0; i < kPeople; i++) pads |= input_own_plugged(i) ? 1u << i : 0u;
    if (g.host && g.share == Share::Screen && pads == 15) pads = 7;
    return pads;
}

void drop(int p, const char* why) {  // (locked) the host: someone is gone
    if (!g.people[p].here) return;
    say(g.people[p].name + " " + why);
    visitors::gone(p);
    if (playing()) g.note = g.people[p].name + " left.";
    else g.links[p] = {};
    for (int q = 0; q < kSeats; q++) {
        if (!g.people[q].here || g.people[q].pc != p) continue;
        g.people[q].here = false;
        if (!playing()) g.people[q] = {};
    }
}

void lost_host(const char* why) {  // (locked) a guest
    if (g.alone) return;
    say(why);
    if (playing() || (g_session.on && g.place == Place::Starting && !g.gone)) {  // (Starting: the host's Start Again)
        g.place = Place::Playing;
        g.alone = true;
        for (Person& p : g.people) p.here = p.here && p.pc == g.me;
        for (int p = 0; p < kPeople; p++) {  // (a place just given here: the host's part up to it may lack)
            if (g_local[p] >= 0) g.people[p].from = static_cast<uint32_t>(std::min<size_t>(g.people[p].from, g.inputs[p].size()));
        }
        g.giving = {};
        for (int p = 0; p < kSeats; p++) visitors::gone(p);
        g.note = "The host left. This game is not saved.";
    } else {
        g.place = Place::None;
        g.problem = why;
    }
}

// A pack by what is in it: two are not mixed up, though of one size.
uint32_t id_of(const Bytes& pack) {
    static Bytes last;
    static uint32_t id = 0;
    if (pack != last) {
        last = pack;
        id = 2166136261u;
        for (const uint8_t b : pack) id = (id ^ b) * 16777619u;
    }
    return id;
}

// ---------------------------------------------------------------- what comes in

void take_inputs(Reader& r, Link& link, int from) {  // (locked)
    for (int p = 0; p < kPeople; p++) link.has[p] = std::max(link.has[p], r.u32());
    for (int p = 0; p < kPeople; p++) link.late[p] = static_cast<uint16_t>(r.u16());
    const uint16_t made_late = static_cast<uint16_t>(r.u16());
    const uint32_t sum_step = r.u32(), sum = r.u32();
    if (!g.host) {
        const bool known = r.u8() != 0;
        const uint32_t rules_from = r.u32();
        Rules now, next;
        for (uint16_t& v : now) v = static_cast<uint16_t>(r.u16());
        for (uint16_t& v : next) v = static_cast<uint16_t>(r.u16());
        if (r.ok && known && (!g.rules_known || rules_from > g.rules_from)) {
            // (`now` is the host's, who may be some steps on.)
            if (!g.rules_known) g.rules = now;
            else if (g.step >= g.rules_from) g.rules = g.next_rules;
            g.next_rules = next;
            g.rules_from = rules_from;
            g.rules_known = true;
        }
    }
    for (int n = g.host ? 0 : static_cast<int>(r.u8()); n > 0 && r.ok; n--) {
        const uint32_t number = r.u32(), starts = r.u32();
        const std::string line = r.text();
        if (!r.ok || number <= g.change_number) continue;
        g.change_number = number;
        g.changes.push_back({number, starts, line});
    }
    if (!r.ok) return;
    if (!g.host) g.made_late = made_late;
    if (g.host && sum_step != 0) g.their_sum[from] = {sum_step, sum};
    for (int k = static_cast<int>(r.u8()); k > 0 && r.ok; k--) {
        const uint32_t p = r.u8(), first = r.u32(), n = r.u8();
        for (uint32_t i = 0; i < n; i++) {
            StepInput in;
            in.buttons = static_cast<uint16_t>(r.u16());
            in.x = static_cast<int8_t>(std::clamp<int>(static_cast<int8_t>(r.u8()), -80, 80));
            in.y = static_cast<int8_t>(std::clamp<int>(static_cast<int8_t>(r.u8()), -80, 80));
            in.here = r.u8() != 0;
            // (A guest only speaks for itself; the host for everyone but this one.)
            if (!r.ok || p >= kPeople) continue;
            const Person& who = g.people[p];
            if (g.host ? !who.here || who.pc != from : (g_local[p] >= 0 || g.giving[p] != 0) && first + i >= who.from) continue;
            if (first + i == g.inputs[p].size()) g.inputs[p].push_back(in);
        }
    }
}

// A color's name, or its line of colors.txt.
std::string clean_color(const std::string& text, size_t most = 24) {
    std::string out;
    for (const unsigned char c : text) {
        if (c >= 0x20 && c < 0x7F && c != '=' && out.size() < most) out += static_cast<char>(c);
    }
    return out;
}

// (Each PC works the game out for itself: two builds would not stay the same.)
std::string this_build() { return std::string(kVersion) + " " + kBuild; }

void refuse(const Address& to, const std::string& why) {
    Writer w(Type::Refuse, 0, g.me);
    w.text(why);
    g_socket->send(to, w.data);
}

// Places for a PC that comes in. "", or why not. (A controller that lies there
// is a player as long as nobody needs the place.)
std::string seat_pc(uint32_t nonce, const std::string& name, int count, float wide, const Address& from) {  // (locked)
    std::vector<int> places;
    for (int p = 1; p < seats() && static_cast<int>(places.size()) < count; p++) {
        if (!g.people[p].here) places.push_back(p);
    }
    for (int p = seats() - 1; p > 0 && static_cast<int>(places.size()) < count && !(playing() && own_games()); p--) {
        const Person& o = g.people[p];
        if (o.here && o.pad >= (o.pc == 0 ? g.count : g.links[o.pc].count)) places.push_back(p);
    }
    std::sort(places.begin(), places.end());
    if (places.empty()) return "The room is full.";
    if (static_cast<int>(places.size()) < count) return "The room has no place for " + std::to_string(count) + " more.";
    const int at = places[0];
    visitors::gone(at);
    Link& l = g.links[at];
    l = {};
    l.nonce = nonce;
    l.address = from;
    l.known = true;
    l.name = name;
    l.wide = wide;
    l.count = count;
    for (const int p : places) g.people[p] = {};
    if (g.note.ends_with(" left.")) g.note.clear();
    add_people(at, count, name, places);
    say(name + " joined" + (count > 1 ? " with " + std::to_string(count) + " players" : ""));
    return "";
}

void take_join(Reader& r, const Address& from) {  // (locked) the host
    const uint32_t key = r.u16(), nonce = r.u32();
    const std::string version = r.text(), name = clean(r.text());
    const float said = static_cast<float>(r.u16()) / 1000.0f, wide = std::clamp(std::isfinite(said) ? said : 1.0f, 1.0f, 4.0f);
    const int count = std::clamp(static_cast<int>(r.u8()), 1, g.share == Share::Screen ? kPeople - 1 : kPeople);
    if (!r.ok || key != g.key || (g.place != Place::Room && g.place != Place::Starting && g.place != Place::Playing)) return;
    const auto seat = [&] {
        for (int p = 1; p < kSeats; p++) {
            if (g.people[p].here && g.people[p].pc == p && g.links[p].nonce == nonce) return p;
        }
        return -1;
    };
    if (seat() < 0) {
        if (version != this_build()) {
            const bool same = version.substr(0, version.find(' ')) == kVersion;
            return refuse(from, same ? "The host has another build of HALBERD " + std::string(kVersion) + "." : "The host has HALBERD " + std::string(kVersion) + ".");
        }
        // With one game for all, and while it starts: they wait until the host's Start Again.
        if (g.place == Place::Starting || (playing() && shared_game())) {
            auto w = std::find_if(g.waiting_room.begin(), g.waiting_room.end(), [&](const Waiting& o) { return o.nonce == nonce; });
            if (w == g.waiting_room.end()) {
                std::erase_if(g.waiting_room, [](const Waiting& o) { return ms_since(o.heard) > 3000; });  // (gave up)
                w = g.waiting_room.end();
                if (g.waiting_room.size() >= 8) return refuse(from, "The room is full.");
                w = g.waiting_room.insert(w, Waiting{});
                say(name + " waits for Start Again");
            }
            *w = {nonce, name, count, wide, from, Clock::now()};
            Writer out(Type::Wait, 0, g.me);
            g_socket->send(from, out.data);
            return;
        }
        for (int p = 1; p < kSeats; p++) {  // (it was on its way in, or its HALBERD ended, and it starts over)
            const Link& l = g.links[p];
            if (g.people[p].here && g.people[p].pc == p && (l.joins ? l.name : g.people[p].name) == name && l.address.ip == from.ip && ms_since(l.heard) > (l.joins && l.full ? 45000 : playing() && !l.joins ? 10000 : 3000)) drop(p, "starts over");  // (full: its HALBERD is starting; one that plays may only have lost its connection for a moment)
        }
        if (const std::string why = seat_pc(nonce, name, count, wide, from); !why.empty()) return refuse(from, why);
        if (playing()) {  // (a game each: right into it)
            g.links[seat()].joins = true;
            g.late_since = Clock::now();
            g.late_pack.clear();
            for_links([&](int, Link& l) { if (l.joins && !l.full) l.need = 0; });
            g_late_wanted.store(true);
        }
        g.tell = true;
    }
    const int at = seat();
    Link& l = g.links[at];
    l.address = from;
    l.known = true;
    l.heard = Clock::now();
    l.name = name;
    l.wide = wide;
    Writer w(Type::Welcome, g.token, g.me);
    w.u8(static_cast<uint32_t>(at));
    fill_people(w);
    g_socket->send(from, w.data);
}

void take_people(Reader& r) {
    std::array<Person, kSeats> people;
    const uint32_t number = r.u32();
    const Share share = static_cast<Share>(std::min(r.u8(), static_cast<uint32_t>(kShares - 1)));
    for (int n = static_cast<int>(r.u8()); n > 0 && r.ok; n--) {
        const uint32_t seat = r.u8();
        if (!r.ok || seat >= kSeats) return;
        Person& p = people[seat];
        p.here = r.u8() != 0;
        const std::string name = r.text();
        p.name = name.empty() ? "" : clean(name, 20);
        p.ping = static_cast<int>(r.u16());
        p.pc = std::min(static_cast<int>(r.u8()), kSeats - 1);
        p.color_name = clean_color(r.text());
        p.pad = std::min(static_cast<int>(r.u8()), kPeople - 1);
        p.from = r.u32();
        p.color = std::min(static_cast<int>(r.u8()), 5);
        p.color_line = clean_color(r.text(), 100);
        if (!p.here && !playing()) p.name.clear();
    }
    if (!r.ok || number <= g.room_number) return;  // (an older one, late)
    g.room_number = number;
    if (!playing()) g.share = share;
    if (playing()) {
        for (int p = 0; p < kPeople && shared_game(); p++) {
            const bool own = people[p].here && people[p].pc == g.me;
            if (g.giving[p] != 0 && (!own || people[p].from > g.giving[p])) g.giving[p] = 0;  // (the host has it back)
            if (!own || g.giving[p] != 0 || g_local[p] >= 0) continue;
            g_local[p] = people[p].pad;
            g.wants[people[p].pad] = false;
            say("player " + std::to_string(p + 1) + " is on this PC too");
        }
        for (int p = 0; p < kSeats; p++) {
            if (g.people[p].here && !people[p].here && g.people[p].pc == p) g.note = g.people[p].name + " left.";
        }
    }
    g.people = people;
}

void take(const Address& from, const Bytes& data) {
    Reader r(data);
    if (r.u32() != kMagic) return;
    const Type type = static_cast<Type>(r.u8());
    const uint64_t token = r.u64();
    const int sender = static_cast<int>(r.u8());
    if (!r.ok) return;
    std::lock_guard lock{g.mutex};
    if (type == Type::Join) {
        if (g.host) take_join(r, from);
        return;
    }
    if (g.place == Place::Joining) {
        if (type == Type::Refuse) {
            std::string why = r.text();
            why.erase(std::remove_if(why.begin(), why.end(), [](unsigned char c) { return c < 0x20 || c >= 0x7F; }), why.end());
            g.problem = why;
            g.place = Place::None;
        } else if (type == Type::Wait) {
            g.since = Clock::now();  // (as long as the host answers)
            g.waits = true;
            g.own_code.clear();
        } else if (type == Type::Welcome) {
            const int me = static_cast<int>(r.u8());
            if (me < 1 || me >= kSeats) return;
            g.me = me;
            g.token = token;
            g.links[0].address = from;
            g.links[0].known = true;
            g.links[0].heard = Clock::now();
            take_people(r);
            g.place = Place::Room;
            say("in the room");
        } else if (type == Type::Knock && r.u16() == g.key && r.ok) {
            g.links[0].address = from;  // (the host's router may have another port for each it sends to)
        }
        return;
    }
    if (g.place == Place::None || token != g.token || g.alone) return;
    // (Whoever has the token is in the room. By number, not by address: that
    // is another one after the start, and may be in one's own network.)
    const int who = g.host ? sender : 0;
    if (sender < 0 || sender >= kSeats || (sender == 0) == g.host || (g.host && (!g.people[who].here || g.people[who].pc != who))) return;
    Link& l = g.links[who];
    l.address = from;
    l.known = l.met = true;
    l.heard = Clock::now();
    switch (type) {
        case Type::Room:
            if (!g.host && !g.alone) take_people(r);
            break;
        case Type::Ping: {
            Writer w(Type::Pong, g.token, g.me);
            w.u32(r.u32());
            g_socket->send(from, w.data);
            break;
        }
        case Type::Pong: {
            const int ping = static_cast<int>(now_ms() - r.u32());
            if (!r.ok || ping < 0 || ping > 5000) break;
            l.ping = l.ping == 0 ? ping : (l.ping * 3 + ping) / 4;
            for (Person& p : g.people) {
                if (g.host && p.here && p.pc == who) p.ping = l.ping;
            }
            break;
        }
        case Type::Part: {
            const uint32_t id = r.u32(), size = r.u32(), index = r.u32();
            const size_t count = (size + kPartSize - 1) / kPartSize;
            if (g.host || !r.ok || size == 0 || count > kMostParts || index >= count) break;
            if (g.pack_id != id || g.size != size || g.parts.size() != count) {
                g.pack_id = id;
                g.size = size;
                g.parts.assign(count, {});
                g.have_parts = 0;
            }
            if (g.place == Place::Room || playing()) {  // (playing: Start Again)
                g.place = Place::Starting;
                g.since = Clock::now();
                g.go = {};
            }
            g.parts[index].assign(data.begin() + static_cast<std::ptrdiff_t>(r.at), data.end());
            while (g.have_parts < count && !g.parts[g.have_parts].empty()) g.have_parts++;
            break;
        }
        case Type::Need:
            // (Not of a pack before this one, late.)
            if (const Bytes& pack = l.joins ? g.late_pack : g.pack; g.host && !pack.empty() && r.u32() == id_of(pack)) {
                l.need = std::max<size_t>(l.need, r.u32());
                l.full = l.full || r.u8() != 0;
            }
            break;
        case Type::Go:
            if (!g.host && g.size != 0 && g.have_parts == g.parts.size() && g.go == Clock::time_point{}) g.go = Clock::now();
            break;
        case Type::Input:
            if (playing() && shared_game()) take_inputs(r, l, who);
            break;
        case Type::Colors:
            if (!g.host || (g.place != Place::Room && !(playing() && l.joins))) break;
            for (int pad = 0; pad < kPeople; pad++) {
                const int color = static_cast<int>(r.u8());
                const std::string name = clean_color(r.text()), line = clean_color(r.text(), 100);
                if (!r.ok) break;
                for (Person& p : g.people) {
                    if (!p.here || p.pc != who || p.pad != pad) continue;
                    p.color = std::min(color, 5);
                    p.color_name = name;
                    p.color_line = line;
                }
            }
            break;
        case Type::Players: {
            const uint32_t pads = r.u8();
            if (g.host && r.ok && (g.place == Place::Room || (playing() && own_games()))) seat_pads(who, pads);
            break;
        }
        case Type::Want: {
            if (!g.host || !shared_game()) break;
            const int pad = static_cast<int>(r.u8());
            Person look;
            look.color = std::min(static_cast<int>(r.u8()), 5);
            look.color_name = clean_color(r.text());
            look.color_line = clean_color(r.text(), 100);
            if (r.ok && pad > 0 && pad < kPeople && give_place(who, pad, look)) g.tell = true;
            break;
        }
        case Type::Give: {
            const uint32_t p = r.u8(), end = r.u32();
            if (!g.host || !playing() || !r.ok || p >= kPeople || static_cast<int>(p) == who) break;
            if (!g.people[p].here || g.people[p].pc != who || g.people[p].from > end || g.inputs[p].size() < end) break;
            g.people[p].here = false;
            g.tell = true;
            say(g.people[p].name + " left");
            break;
        }
        case Type::Visit: {
            const int pc = static_cast<int>(r.u8());
            if (!own_games() || !playing() || g.alone || !r.ok || pc >= kSeats || pc == g.me || (g.host && pc != who)) break;
            l.joins = false;  // (it plays)
            const uint8_t* body = data.data() + r.at;
            const size_t size = data.size() - r.at;
            visitors::take(pc, body, size);
            for_links([&](int p, Link& other) {
                if (!g.host || p == who || !other.known || !visitors::wanted(p, body, size)) return;
                Writer w(Type::Visit, g.token, g.me);
                w.u8(static_cast<uint32_t>(pc));
                w.data.insert(w.data.end(), body, body + size);
                g_socket->send(other.address, w.data);
            });
            break;
        }
        case Type::Bye:
            if (g.host) drop(who, "left");
            else lost_host("The host closed the room.");
            break;
        default: break;
    }
}

// ---------------------------------------------------------------- what goes out

void send_inputs(int to, Link& l) {  // (locked) all the other one lacks
    Writer w(Type::Input, g.token, g.me);
    for (int p = 0; p < kPeople; p++) w.u32(static_cast<uint32_t>(g.inputs[p].size()));
    for (int p = 0; p < kPeople; p++) w.u16(g.late[p]);
    uint32_t made_late = 0;
    if (g.host) {
        made_late = g.late[to];
        for_links([&](int p, Link& other) { if (p != to) made_late += other.late[to]; });
    }
    w.u16(made_late);
    w.u32(g.summed);
    w.u32(g.sums[g.summed / kCheckEvery % g.sums.size()]);
    if (g.host) {
        w.u8(g.rules_known ? 1 : 0);
        w.u32(g.rules_from);
        for (const uint16_t v : g.rules) w.u16(v);
        for (const uint16_t v : g.next_rules) w.u16(v);
        w.u8(static_cast<uint32_t>(g.changes.size()));
        for (const State::Change& c : g.changes) w.u32(c.number), w.u32(c.from), w.text(c.line);
    }
    const size_t count_at = w.data.size();
    uint32_t streams = 0;
    w.u8(0);
    for (int p = 0; p < kPeople; p++) {
        // (The host has everyone's but the other one's own, that only up to
        // where it starts; a guest its own.)
        const bool theirs = g.host && g.people[p].here && g.people[p].pc == to;
        if (!g.host && g_local[p] < 0 && g.giving[p] == 0) continue;
        const auto& in = g.inputs[p];
        const size_t end = theirs ? std::min<size_t>(in.size(), g.people[p].from) : in.size();
        const size_t first = std::min<size_t>(l.has[p], end), n = std::min(end - first, kMostInputs);
        if (n == 0) continue;
        streams++;
        w.u8(static_cast<uint32_t>(p));
        w.u32(static_cast<uint32_t>(first));
        w.u8(static_cast<uint32_t>(n));
        for (size_t i = first; i < first + n; i++) {
            w.u16(in[i].buttons);
            w.u8(static_cast<uint8_t>(in[i].x));
            w.u8(static_cast<uint8_t>(in[i].y));
            w.u8(in[i].here ? 1 : 0);
        }
    }
    w.data[count_at] = static_cast<uint8_t>(streams);
    g_socket->send(l.address, w.data);
    l.sent = Clock::now();
}

float own_wide() { return widescreen_factor(); }

void join_again() {  // (locked) a guest, until the room answers
    static Clock::time_point last{};
    if (ms_since(last) < 400) return;
    last = Clock::now();
    Writer w(Type::Join, 0, g.me);
    w.u16(g.key);
    w.u32(g.nonce);
    w.text(this_build());
    w.text(g.name);
    w.u16(static_cast<uint32_t>(own_wide() * 1000.0f));
    w.u8(static_cast<uint32_t>(g.count));
    const uint16_t port = g.links[0].address.port;
    g_socket->send(g.links[0].address, w.data);
    // The same house: a router may not send its own address back in, and may
    // show another port to the internet than the room has.
    const auto near_by = [&](uint16_t at) {
        g_socket->send({0xFFFFFFFF, at}, w.data);
        g_socket->send({0x7F000001, at}, w.data);
    };
    if (port < kPort || port >= kPort + kPorts) near_by(port);
    for (uint16_t at = kPort; at < kPort + kPorts; at++) near_by(at);
    if (ms_since(g.since) > (g.own_code.empty() ? 12000 : 300000)) {
        g.own_code.clear();
        g.place = Place::None;
        g.problem = "No answer. Check the code; the host's router may not let you in.";
    }
}

// Writes what the next HALBERD is to play and starts it.
void go_there(Pack pack) {  // (locked)
    if (g.gone) return;
    g.gone = true;
    // (Another one than the room's: until it has ended, the HALBERD before this one still answers on the same port.)
    pack.set("token", pack.get("next_token").empty() ? std::to_string(g.token) : std::string(pack.get("next_token")));
    pack.set("me", std::to_string(g.me));
    pack.set("host", g.host ? "1" : "0");
    pack.set("ip", std::to_string(g.links[0].address.ip));
    pack.set("port", std::to_string(g.host ? g_socket->port() : g.links[0].address.port));
    pack.set("code", g.code);
    if (g.host) {  // (their routers' and this one's know each other by these)
        for_links([&](int p, Link& l) {
            if (l.known) pack.set("at" + std::to_string(p), std::to_string(uint64_t(l.address.ip) << 16 | l.address.port));
        });
        pack.set("seen_by", std::to_string(g.seen_by));
    } else {
        pack.set("own_port", std::to_string(g_socket->port()));
    }
    pack.set("opened", g.opened ? "1" : "0");
    for (int i = 0; i < kPeople; i++) {  // (for those who join later)
        const std::string number = std::to_string(i);
        pack.set("own_color" + number, std::to_string(g.colors[i].color));
        pack.set("own_color_name" + number, g.colors[i].color_name);
        pack.set("own_color_line" + number, g.colors[i].color_line);
    }
    for (int p = 0; p < kSeats && g.host; p++) {  // (went away since the pack was made: not waited for)
        const std::string number = std::to_string(p);
        if (!pack.get("name" + number).empty() && !g.people[p].here) pack.set("gone" + number, "1");
    }
    const Bytes all = to_bytes(pack);
    std::error_code ec;
    fs::remove_all(online_dir(g.me), ec);  // (HALBERD's own folder: the last session's)
    if (!write_file(online_dir(g.me) / "session", all.data(), all.size())) {
        g.place = Place::None;
        g.problem = "The game could not be written to the data folder.";
        return;
    }
#if defined(_WIN32)
    _putenv_s("HALBERD_ONLINE", std::to_string(g.me + 1).c_str());
#else
    setenv("HALBERD_ONLINE", std::to_string(g.me + 1).c_str(), 1);
#endif
    say("starting the game with everyone");
    request_restart();
}

void send_parts(const Link& l, const Bytes& pack) {  // (locked) the next ones it lacks
    const size_t count = (pack.size() + kPartSize - 1) / kPartSize;
    const uint32_t id = id_of(pack);
    for (size_t i = l.need; i < std::min(count, l.need + 24); i++) {
        Writer w(Type::Part, g.token, g.me);
        w.u32(id);
        w.u32(static_cast<uint32_t>(pack.size()));
        w.u32(static_cast<uint32_t>(i));
        const size_t from = i * kPartSize, to = std::min(from + kPartSize, pack.size());
        w.data.insert(w.data.end(), pack.begin() + static_cast<std::ptrdiff_t>(from), pack.begin() + static_cast<std::ptrdiff_t>(to));
        g_socket->send(l.address, w.data);
    }
}

// Who joins a game that goes on (a game each): sent the game, then told to start.
void send_late() {  // (locked) the host
    static Clock::time_point last{};
    if (g.late_pack.empty() || ms_since(last) < 20) return;
    last = Clock::now();
    for_links([&](int, Link& l) {
        if (!l.joins || !l.known) return;
        if (l.full) g_socket->send(l.address, Writer(Type::Go, g.token, g.me).data);
        else send_parts(l, g.late_pack);
    });
}

void starting() {  // (locked)
    static Clock::time_point last{};
    if (g.gone || ms_since(last) < 20) return;
    last = Clock::now();
    if (g.host) {
        bool all = true;
        for_links([&](int p, Link& l) {
            if (l.full) return;
            all = false;
            if (ms_since(g.since) > 20000) return drop(p, "did not get the game");
            send_parts(l, g.pack);
        });
        if (!all) return;
        if (pcs_here() < 2) {
            g.place = g_session.on ? Place::Playing : Place::Room;
            g.note = "The others did not get the game.";
            return;
        }
        if (g.go == Clock::time_point{}) g.go = Clock::now();
        for_links([&](int, Link& l) { g_socket->send(l.address, Writer(Type::Go, g.token, g.me).data); });
        if (ms_since(g.go) < 600) return;
        Pack pack;
        from_bytes(g.pack, pack);
        go_there(std::move(pack));
        return;
    }
    const bool full = g.size != 0 && g.have_parts == g.parts.size();
    Writer w(Type::Need, g.token, g.me);
    w.u32(g.pack_id);
    w.u32(static_cast<uint32_t>(g.have_parts));
    w.u8(full ? 1 : 0);
    g_socket->send(g.links[0].address, w.data);
    // (All here, but the host is off already: every Go was lost.)
    const bool off = full && ms_since(g.links[0].heard) > 1500;
    if (!full || (!off && (g.go == Clock::time_point{} || ms_since(g.go) < 300))) return;
    Bytes all;
    for (const Bytes& p : g.parts) all.insert(all.end(), p.begin(), p.end());
    Pack pack;
    if (all.size() != g.size || !from_bytes(all, pack)) {
        g.place = Place::None;
        g.problem = "The host's game did not arrive whole.";
        return;
    }
    go_there(std::move(pack));
}

void turn() {  // (locked) every few milliseconds
    if (g.place == Place::Joining) return join_again();
    if (g.place != Place::Room && g.place != Place::Starting && !playing()) return;
    if (static Clock::time_point last{}; g.host && !g.knocks.empty() && ms_since(last) > 300) {
        last = Clock::now();
        std::erase_if(g.knocks, [&](const Knock& k) {
            bool in = false;
            for_links([&](int, Link& l) { in = in || (l.known && l.address == k.address); });
            return in || Clock::now() > k.until;
        });
        for (const Knock& k : g.knocks) {
            Writer w(Type::Knock, g.token, g.me);
            w.u16(g.key);
            g_socket->send(k.address, w.data);
        }
    }
    if (static Clock::time_point last{}; g.host && g.seen_by != 0 && ms_since(last) > 15000) {
        last = Clock::now();
        stay_seen(*g_socket, g.seen_by);
    }
    // Silence: long at first, while the others' HALBERDs start. With a game each
    // nobody waits for one who is not heard: time for its router to come back.
    const auto silence = [&](const Link& l) { return !playing() ? 10000.0 : !l.met || l.joins ? 90000.0 : own_games() ? 60000.0 : 10000.0; };
    if (g.host) {
        for (int p = 1; p < kSeats; p++) {
            if (g.people[p].here && g.people[p].pc == p && ms_since(g.links[p].heard) > silence(g.links[p])) drop(p, "is gone");
        }
        static Clock::time_point last{};
        if (std::exchange(g.tell, false) || ms_since(last) > 500) {
            last = Clock::now();
            for_links([&](int, Link& l) {
                if (!l.known) return;
                Writer w(Type::Room, g.token, g.me);
                fill_people(w);
                g_socket->send(l.address, w.data);
            });
        }
    } else if (!g.alone && ms_since(g.links[0].heard) > silence(g.links[0])) {
        lost_host("The host is gone.");
        if (!playing()) return;
    }
    if (static Clock::time_point last{}; g.place == Place::Room && g.host && ms_since(last) > 250) {
        last = Clock::now();
        seat_pads(g.me, room_pads());
    } else if (!g.host && g.place == Place::Room && ms_since(last) > 250) {
        last = Clock::now();
        Writer here(Type::Players, g.token, g.me);
        here.u8(room_pads());
        g_socket->send(g.links[0].address, here.data);
        Writer w(Type::Colors, g.token, g.me);
        for (int i = 0; i < kPeople; i++) {
            w.u8(static_cast<uint32_t>(g.colors[i].color));
            w.text(g.colors[i].color_name);
            w.text(g.colors[i].color_line);
        }
        g_socket->send(g.links[0].address, w.data);
    }
    for_links([&](int, Link& l) {
        if (!l.known || g.alone || ms_since(l.pinged) < 500) return;
        l.pinged = Clock::now();
        Writer w(Type::Ping, g.token, g.me);
        w.u32(now_ms());
        g_socket->send(l.address, w.data);
    });
    if (g.host && playing() && own_games()) send_late();
    if (g.place == Place::Starting) return starting();
    if (playing() && own_games() && g.pads != 0) {
        if (g.host) seat_pads(g.me, g.pads);
        else if (static Clock::time_point last{}; !g.alone && ms_since(last) > 500) {
            last = Clock::now();
            Writer w(Type::Players, g.token, g.me);
            w.u8(g.pads);
            g_socket->send(g.links[0].address, w.data);
        }
    }
    if (!playing() || own_games()) return;
    if (static Clock::time_point last{}; ms_since(last) > 100) {
        last = Clock::now();
        for (int i = 1; i < kPeople; i++) {
            if (!g.wants[i]) continue;
            const Person& look = g.colors[i];
            if (g.host || g.alone) {
                g.wants[i] = false;
                if (give_place(g.me, i, look)) g.tell = true;
                else g.note = "All four players are in already.";
            } else if (ms_since(g.wants_since[i]) > 3000) {
                g.wants[i] = false;
                g.note = "All four players are in already.";
            } else {
                Writer w(Type::Want, g.token, g.me);
                w.u8(static_cast<uint32_t>(i));
                w.u8(static_cast<uint32_t>(look.color));
                w.text(look.color_name);
                w.text(look.color_line);
                g_socket->send(g.links[0].address, w.data);
            }
        }
        for (int p = 0; p < kPeople && !g.host && !g.alone; p++) {
            if (g.giving[p] == 0) continue;
            Writer w(Type::Give, g.token, g.me);
            w.u8(static_cast<uint32_t>(p));
            w.u32(g.giving[p]);
            g_socket->send(g.links[0].address, w.data);
        }
    }
    // A PC that answers but whose game does not go on: not for ever.
    // (At first the others' HALBERDs are still starting.)
    if (g.waiting >= 0 && !g.alone && ms_since(g.waiting_since) > (g.host ? 15000 : 25000) + (g.step < 60 ? 75000 : 0)) {
        const int pc = g.people[g.waiting].pc;
        g.waiting_since = Clock::now();
        if (g.host && pc != g.me && g.people[pc].here) {
            g_socket->send(g.links[pc].address, Writer(Type::Bye, g.token, g.me).data);
            drop(pc, "does not go on");
        } else if (!g.host) {
            lost_host("The host's game does not go on.");
        }
    }
    if (!g.alone) {
        for_links([&](int p, Link& l) {
            if (l.known && (g.changed || ms_since(l.sent) > 20)) send_inputs(p, l);
        });
    }
    g.changed = false;
    if (!g.host || g.apart) return;
    for (int p = 1; p < kPeople; p++) {
        const auto [step, sum] = g.their_sum[p];
        if (step == 0 || step > g.summed || g.summed - step >= kCheckEvery * g.sums.size()) continue;
        if (g.sums[step / kCheckEvery % g.sums.size()] == sum) continue;
        g.apart = true;
        g.note = g.people[p].name + "'s game is not the same any more. Start Again puts everyone back together.";
        say(g.note + " (step " + std::to_string(step) + ")");
        break;
    }
}

void fill_session(Pack& p);
void run(bool open) {
    if (open) {
        const Way way = open_way(*g_socket);
        std::lock_guard lock{g.mutex};
        if (g.place == Place::Opening) {
            g.code = make_code(way.address, g.key);
            g.place = Place::Room;
            if (!public_ip(way.address.ip)) g.note = "Only players in your own network can join: your address on the internet could not be found.";
            g.opened = way.asked;
            g.seen_by = way.opened ? 0 : seen_by();
            say("room open" + std::string(way.opened ? ", the router lets others in" : ", the router did not open UDP port " + std::to_string(g_socket->port())));
        }
    }
    bool asked = false;
    while (!g_stop.load()) {
        Address from;
        Bytes data;
        for (int n = 0; n < 200 && g_socket->receive(n == 0 ? 4 : 0, from, data); n++) take(from, data);
        if (g_late_wanted.load()) {  // (a moment later: its players and colors are known then)
            bool now = false;
            {
                std::lock_guard lock{g.mutex};
                now = ms_since(g.late_since) > 900;
            }
            if (now && g_late_wanted.exchange(false)) {
                Pack p = make_pack();  // (not locked)
                std::lock_guard lock{g.mutex};
                fill_session(p);
                p.set("next_token", std::to_string(g.token));
                p.set("seed", std::to_string(g_session.seed));  // (the game that goes on)
                g.late_pack = to_bytes(p);
                if (g.late_pack.size() > kPartSize * kMostParts) g.late_pack.clear();
            }
        }
        // A host that does not answer: this PC's own code, for it to let this one in
        // (or for it to get through to this one, if this one's router opens the port).
        bool ask = false;
        {
            std::lock_guard lock{g.mutex};
            ask = g.place == Place::Joining && !g.waits && !asked && ms_since(g.since) > 4000;
        }
        if (ask) {
            asked = true;
            const Clock::time_point before = Clock::now();
            const Way way = open_way(*g_socket);
            std::lock_guard lock{g.mutex};
            g.opened = way.asked;
            g.since += Clock::now() - before;  // (it did not listen meanwhile)
            if (public_ip(way.address.ip) && g.place == Place::Joining && !g.waits) g.own_code = make_code(way.address, g.key);
            continue;
        }
        std::lock_guard lock{g.mutex};
        turn();
    }
}

void start_thread(bool open) {
    g_stop.store(false);
    g_thread = std::thread{run, open};
}

// Out of the room; the others hear of it.
void stop(bool say_bye) {
    if (g_thread.joinable()) {
        g_stop.store(true);
        hurry(true);
        g_thread.join();
        hurry(false);
    }
    if (g_socket == nullptr) return;
    std::unique_lock lock{g.mutex};
    if (say_bye) {
        for (int i = 0; i < 3; i++) {
            for_links([&](int, Link& l) { if (l.known) g_socket->send(l.address, Writer(Type::Bye, g.token, g.me).data); });
        }
    }
    const uint16_t open = say_bye && g.opened ? g_socket->port() : 0;
    g_socket.reset();
    lock.unlock();
    if (open != 0) close_way(open);  // (asks the router: may take seconds)
}

void forget() {  // (locked)
    g.place = Place::None;
    g.host = false;
    g.share = Share::Screen;
    g.me = 0;
    g.code.clear(), g.own_code.clear(), g.note.clear(), g.problem.clear();
    g.knocks.clear();
    g.seen_by = 0;
    g.opened = false;
    g.people = {};
    g.links = {};
    g.pack.clear(), g.parts.clear();
    for (auto& in : g.inputs) in.clear();
    g.have_parts = g.size = 0, g.pack_id = 0;
    g.go = {};
    g.gone = false;
    g.since = Clock::now();
    g.room_number = 0;
    g.wants = {};
    g.pads = 0;
    g.rules_from = 0;
    g.rules_known = false;
    g.changes.clear(), g.to_change.clear();
    g.waiting_room.clear();
    g.waits = false;
    g.late_pack.clear();
    g.change_number = 0;
    g.giving = {};
    for (auto& l : g_local) l = -1;
}

} // namespace

// ---------------------------------------------------------------- the menu's

View view() {
    std::lock_guard lock{g.mutex};
    View v;
    v.place = g.place;
    v.host = g.host;
    v.me = g.me;
    v.share = g.share;
    v.code = g.code;
    v.own_code = g.place == Place::Joining && !g.waits ? g.own_code : "";
    v.problem = g.problem;
    v.note = g.note;
    v.people = g.people;
    v.pcs = pcs_here();
    v.waits = g.waits && g.place == Place::Joining;
    for (const Waiting& w : g.waiting_room) {
        if (ms_since(w.heard) < 3000) v.want_in.push_back(w.name);
    }
    if (g.waiting >= 0 && ms_since(g.waiting_since) > 700) v.waiting_for = g.people[g.waiting].name;
    return v;
}

void host_room(const std::string& name, int players, Share share) {
    stop(true);
    std::unique_lock lock{g.mutex};
    forget();
    for (uint16_t port = kPort; port < kPort + kPorts && g_socket == nullptr; port++) g_socket = Socket::open(port);
    if (g_socket == nullptr) {
        g.problem = "No network.";
        return;
    }
    g.host = true;
    g.share = share;
    g.name = clean(name);
    g.count = std::clamp(players, 1, share == Share::Screen ? kPeople - 1 : kPeople);
    add_people(0, g.count, g.name, {0, 1, 2, 3});
    g.key = static_cast<uint16_t>(chance()() & 0xFFF);
    g.token = chance()() | 1;
    g.place = Place::Opening;
    lock.unlock();
    set_colors();
    start_thread(true);
}

bool let_in(const std::string& code) {
    Address to;
    uint16_t key = 0;
    if (!read_code(code, to, key) || !public_ip(to.ip)) return false;
    std::lock_guard lock{g.mutex};
    if (!g.host || (g.place != Place::Room && !playing()) || key != g.key || code == g.code) return false;
    std::erase_if(g.knocks, [&](const Knock& k) { return k.address == to; });
    if (g.knocks.size() >= kSeats) g.knocks.erase(g.knocks.begin());
    g.knocks.push_back({to, Clock::now() + std::chrono::minutes(5)});
    say("letting a player in");
    return true;
}

void set_share(Share share) {
    std::lock_guard lock{g.mutex};
    if (g.host && playing() && own_games() && share != Share::Screen) {  // (the bounds, while playing)
        if (g.share != share) say("stay in: " + std::to_string(static_cast<int>(share)));
        g.share = share;
        g_share.store(static_cast<int>(share));
        g.tell = true;
        return;
    }
    if (!g.host || g.place != Place::Room) return;
    if (share == Share::Screen && std::any_of(g.people.begin() + kPeople, g.people.end(), [](const Person& p) { return p.here; })) return;
    g.share = share;
    g.tell = true;
}

bool may_share(Share share) {
    std::lock_guard lock{g.mutex};
    return share != Share::Screen || std::none_of(g.people.begin() + kPeople, g.people.end(), [](const Person& p) { return p.here; });
}

void set_colors() {
    std::array<Person, kPeople> now;
    for (int i = 0; i < kPeople; i++) {
        const std::string option = "p" + std::to_string(i + 1);
        if (!mod_enabled(kColors)) break;
        now[i].color = static_cast<int>(std::min(mod_option_pick(kColors, option, &now[i].color_name, true), 5u));
        now[i].color_line = mod_option_line(kColors, option, true);
        now[i].color_name = now[i].color == 0 ? "" : clean_color(now[i].color_name);
    }
    std::lock_guard lock{g.mutex};
    if (g.place == Place::Starting || (playing() && !g.host)) return;
    g.colors = now;
    g.tell = true;
    for (int p = 0; p < kSeats && g.host; p++) {
        if (!g.people[p].here || g.people[p].pc != 0) continue;
        const auto i = static_cast<size_t>(g.people[p].pad);
        g.people[p].color = now[i].color;
        g.people[p].color_name = now[i].color_name;
        g.people[p].color_line = now[i].color_line;
    }
}

void join_room(const std::string& code, const std::string& name, int players) {
    stop(true);
    std::unique_lock lock{g.mutex};
    forget();
    Address to;
    uint16_t key = 0;
    if (!read_code(code, to, key)) {
        g.problem = "That is not a room code.";
        return;
    }
    g_socket = Socket::open(0);
    if (g_socket == nullptr) {
        g.problem = "No network.";
        return;
    }
    g.name = clean(name);
    g.key = key;
    g.count = std::clamp(players, 1, kPeople);
    g.nonce = static_cast<uint32_t>(chance()()) | 1;
    g.links[0].address = to;
    g.place = Place::Joining;
    lock.unlock();
    set_colors();
    start_thread(false);
}

namespace {
// The pack for a session: `p` as make_pack left it, and who plays.
void fill_session(Pack& p) {  // (locked)
    float wide = own_wide();
    int slowest = 0, second = 0;
    p.set("mod:" + std::string(kColors), "1");  // (on for everyone: who joins later may have picked one)
    for (int i = 0; i < kSeats; i++) {
        if (!g.people[i].here) continue;
        const std::string number = std::to_string(i);
        p.set("name" + number, g.people[i].name);
        p.set("pc" + number, std::to_string(g.people[i].pc));
        p.set("pad" + number, std::to_string(g.people[i].pad));
        if (g.people[i].color != 0) {
            p.set("color" + number, std::to_string(g.people[i].color));
            p.set("color_name" + number, g.people[i].color_name);
            p.set("color_line" + number, g.people[i].color_line);
        }
        if (g.people[i].pc == i) p.set("count" + number, std::to_string(i == g.me ? g.count : g.links[i].count));
        if (i == 0 || g.people[i].pc != i) continue;
        wide = std::max(wide, g.links[i].wide);
        const int ping = g.links[i].ping;
        if (ping > slowest) second = std::exchange(slowest, ping);
        else second = std::max(second, ping);
    }
    // From one PC through the host to another, in updates of 1/60 s, and one to spare.
    const double way = (slowest + second) / 2.0;
    p.set("delay", std::to_string(std::clamp(static_cast<int>(way / (1000.0 / 60.0)) + 2, 2, 15)));
    p.set("wide", std::to_string(wide));
    p.set("share", std::to_string(static_cast<int>(g.share)));
    p.set("seed", std::to_string(static_cast<uint32_t>(chance()())));
}

} // namespace

void start() {
    {
        std::lock_guard lock{g.mutex};
        if (!g.host || (g.place != Place::Room && !playing())) return;
    }
    // (An option changed just now is not in its file yet.)
    if (const double left = 1.3 - mod_options_changed_ago(); left > 0.0) std::this_thread::sleep_for(std::chrono::duration<double>(left));
    Pack p = make_pack();  // (not locked: it asks the mods and cheats)
    std::lock_guard lock{g.mutex};
    if (to_bytes(p).size() + 8192 > kPartSize * kMostParts) {  // (fill_session adds a little)
        g.note = "Your cheats and colors are too large to send.";
        return;
    }
    for (int i = 0; i < kPeople && playing() && shared_game(); i++) {  // (who pressed anything plays: that place is not free)
        const Person& who = g.people[i];
        if (!who.here || std::none_of(g.inputs[i].begin(), g.inputs[i].end(), [](const StepInput& in) { return in.buttons != 0; })) continue;
        int& count = who.pc == g.me ? g.count : g.links[who.pc].count;
        count = std::max(count, who.pad + 1);
    }
    for (const Waiting& w : std::exchange(g.waiting_room, {})) {  // (they come in now)
        if (ms_since(w.heard) < 3000 && seat_pc(w.nonce, w.name, w.count, w.wide, w.address).empty()) g.tell = true;
    }
    const int n = pcs_here();
    if (n < 2) return;
    fill_session(p);
    p.set("next_token", std::to_string(chance()() | 1));
    g.pack = to_bytes(p);
    for (Link& l : g.links) l.need = 0, l.full = false, l.joins = false;
    g.go = {};
    g.since = Clock::now();
    g.place = Place::Starting;
    say("sending the game (" + std::to_string(g.pack.size()) + " bytes) to " + std::to_string(n - 1));
}

void leave() {
    const bool was = in_session();
    stop(true);
    {
        std::lock_guard lock{g.mutex};
        forget();
    }
    if (was) request_restart();  // (back to the player's own game)
}

void shut_down() {
    bool on = false;
    {
        std::lock_guard lock{g.mutex};
        on = !g.gone;  // (else the next HALBERD goes on)
    }
    stop(on);
    if (!g_session.on) return;
    std::error_code ec;  // (librecomp's copy of the player's ROM: 32 MB of no use after the game)
    for (const auto& f : fs::directory_iterator(online_dir(g_session.me), ec)) {
        std::error_code failed;
        if (f.path().extension() == ".z64") fs::remove(f.path(), failed);
    }
}

// ---------------------------------------------------------------- the session

void session_begin() {
    g_begun = true;
    const char* e = std::getenv("HALBERD_ONLINE");
    const int player = e != nullptr ? std::atoi(e) - 1 : -1;
    // (Only this start: the menu's Restart is the player's own game again.)
#if defined(_WIN32)
    _putenv_s("HALBERD_ONLINE", "");
#else
    unsetenv("HALBERD_ONLINE");
#endif
    if (player < 0 || player >= kSeats) return;
    Session s;
    const std::string all = read_file(online_dir(player) / "session");
    if (all.empty() || !from_bytes({all.begin(), all.end()}, s.pack)) return;
    auto number = [&](const char* key) { return std::strtoull(s.pack.get(key).c_str(), nullptr, 10); };
    s.host = number("host") != 0;
    s.me = static_cast<int>(number("me"));
    s.seed = static_cast<uint32_t>(number("seed"));
    s.wide = std::clamp(static_cast<float>(std::atof(s.pack.get("wide").c_str())), 1.0f, 4.0f);
    s.share = static_cast<Share>(std::min<uint64_t>(number("share"), kShares - 1));
    if (s.me != player) return;
    std::lock_guard lock{g.mutex};
    forget();
    g.host = s.host;
    g.me = s.me;
    g.token = number("token");
    g.code = s.pack.get("code");
    if (Address own; s.host) read_code(g.code, own, g.key);  // (for who joins later)
    g.share = s.share;
    g.delay = std::clamp<uint32_t>(static_cast<uint32_t>(number("delay")), 2, 15);
    for (int p = 0; p < seats(); p++) {
        const std::string name = s.pack.get("name" + std::to_string(p));
        if (name.empty()) continue;
        g.people[p] = {};
        g.people[p].name = clean(name, 20);
        g.people[p].here = s.pack.get("gone" + std::to_string(p)).empty();
        const std::string pc = s.pack.get("pc" + std::to_string(p));
        g.people[p].pc = pc.empty() ? p : std::clamp(std::atoi(pc.c_str()), 0, kSeats - 1);
        if (const std::string count = s.pack.get("count" + std::to_string(p)); !count.empty()) (p == g.me ? g.count : g.links[p].count) = std::clamp(std::atoi(count.c_str()), 1, kPeople);
        g.people[p].color = std::atoi(s.pack.get("color" + std::to_string(p)).c_str());
        g.people[p].color_name = clean_color(s.pack.get("color_name" + std::to_string(p)));
        g.people[p].color_line = clean_color(s.pack.get("color_line" + std::to_string(p)), 100);
        g.people[p].pad = std::clamp(std::atoi(s.pack.get("pad" + std::to_string(p)).c_str()), 0, kPeople - 1);
        if (g.share != Share::Screen) continue;
        if (g.people[p].pc == g.me) g_local[p] = g.people[p].pad;
        s.players |= 1u << p;
    }
    for (int i = 0; i < kPeople; i++) {
        const std::string n = std::to_string(i);
        g.colors[i].color = std::clamp(std::atoi(s.pack.get("own_color" + n).c_str()), 0, 5);
        g.colors[i].color_name = clean_color(s.pack.get("own_color_name" + n));
        g.colors[i].color_line = clean_color(s.pack.get("own_color_line" + n), 100);
    }
    const uint16_t port = static_cast<uint16_t>(number("port"));
    g.opened = number("opened") != 0;
    if (s.host) {
        g.seen_by = number("seen_by");
        for (int p = 1; p < kSeats; p++) {
            const uint64_t at = number(("at" + std::to_string(p)).c_str());
            if (at != 0) g.knocks.push_back({{static_cast<uint32_t>(at >> 16), static_cast<uint16_t>(at)}, Clock::now() + std::chrono::minutes(5)});
        }
        // (The HALBERD before may be a moment in letting go of it.)
        for (int i = 0; i < 50 && g_socket == nullptr; i++) {
            g_socket = Socket::open(port);
            if (g_socket == nullptr) std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
    } else {
        // (The same port as before: the host's router may let in no other.)
        const uint16_t own = static_cast<uint16_t>(number("own_port"));
        for (int i = 0; i < 50 && own != 0 && g_socket == nullptr; i++) {
            g_socket = Socket::open(own);
            if (g_socket == nullptr) std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
        if (g_socket == nullptr) g_socket = Socket::open(0), g.opened = false;
        g.links[0].address = {static_cast<uint32_t>(number("ip")), port};
        g.links[0].known = true;
        for (const auto& [key, value] : s.pack.all) {
            if (key.rfind("file:", 0) == 0 && good_path(key.substr(5))) write_file(online_dir(s.me) / key.substr(5), value.data(), value.size());
        }
    }
    if (g_socket == nullptr) {
        forget();
        g.problem = "No network.";
        return;
    }
    for (Link& l : g.links) l.heard = Clock::now();
    g.place = Place::Playing;
    s.on = true;
    g_share.store(static_cast<int>(s.share));
    g_session = std::move(s);
    if (g.share != Share::Screen) say(std::string("playing a game of one's own as PC ") + std::to_string(g.me + 1) + ", stay in: " + std::to_string(static_cast<int>(g.share)));
    else say(std::string("playing as player ") + std::to_string(g.me + 1) + (g.host ? ", the host" : "") + ", input " + std::to_string(g.delay) + " updates ahead");
    start_thread(false);
}

bool in_session() { return g_session.on; }
bool session_known() { return g_begun; }
Share session_share() { return static_cast<Share>(g_share.load()); }
bool shared_game() { return g_session.on && g_session.share == Share::Screen; }
bool own_games() { return g_session.on && g_session.share != Share::Screen; }

Rules session_rules(const Rules& own) {
    if (!g_session.on) return own;
    std::lock_guard lock{g.mutex};
    if (own_games()) {
        if (g_session.host) g.rules = own, g.rules_known = true;
        return g.rules_known ? g.rules : own;
    }
    if (g.host) {
        if (!g.rules_known) g.rules = g.next_rules = own, g.rules_known = true;
        if (g.step >= g.rules_from) {
            g.rules = g.next_rules;
            // (No input of that step has gone out yet; and everyone is past the last change.)
            if (own != g.rules && (g.rules_from == 0 || g.step >= g.rules_from + 120)) g.next_rules = own, g.rules_from = static_cast<uint32_t>(std::max<size_t>(g.inputs[0].size(), g.step + g.delay)) + 2;
        }
        return g.rules;
    }
    if (!g.rules_known) return own;  // (the same: they came with the game)
    if (g.step >= g.rules_from) g.rules = g.next_rules;
    return g.rules;
}
bool host_rules(Rules& rules) {
    std::lock_guard lock{g.mutex};
    rules = g.rules;
    return g.rules_known;
}
void take_rules(const Rules& rules, Share share) {  // (locked: from take, through visitors.cpp)
    if (!own_games() || g_session.host || share == Share::Screen) return;
    if (g.share != share) say("stay in: " + std::to_string(static_cast<int>(share)));
    g_share.store(static_cast<int>(share));
    g.share = share;
    g.rules = rules;
    g.rules_known = true;
}

void visit_send(const std::vector<uint8_t>& data) {
    std::lock_guard lock{g.mutex};
    if (!playing() || g.alone || g_socket == nullptr) return;
    g.step++;
    for_links([&](int p, Link& l) {
        if (!l.known || (g.host && !visitors::wanted(p, data.data(), data.size()))) return;  // (a guest's go to the host, for all)
        Writer w(Type::Visit, g.token, g.me);
        w.u8(static_cast<uint32_t>(g.me));
        w.data.insert(w.data.end(), data.begin(), data.end());
        g_socket->send(l.address, w.data);
    });
}
void local_players(uint32_t pads) {
    std::lock_guard lock{g.mutex};
    g.pads = pads | 1;
}
bool seat_free(int pad) {
    if (!own_games()) return true;
    std::lock_guard lock{g.mutex};
    for (const Person& p : g.people) {
        if (!p.here || (p.pc == g.me && p.pad == pad)) return true;
    }
    return false;
}
int session_me() { return g_session.me; }
int session_local(int player) { return player >= 0 && player < kPeople ? g_local[player].load() : -1; }
Person session_color(int player) {
    std::lock_guard lock{g.mutex};
    if (player < 0 || player >= kPeople) return {};
    return own_games() ? g.colors[player] : g.people[player];
}
void want_player(int local) {
    std::lock_guard lock{g.mutex};
    if (local < 1 || local >= kPeople || !playing() || g.wants[local]) return;
    g.wants[local] = true;
    g.wants_since[local] = Clock::now();
}
void player_gone(int local) {
    std::lock_guard lock{g.mutex};
    for (int p = 0; p < kPeople; p++) {
        if (local < 1 || g_local[p] != local) continue;
        g_local[p] = -1;
        if (g.host || g.alone) {
            g.people[p].here = false;
            g.tell = true;
            say(g.people[p].name + " left");
            continue;
        }
        // (The others go on with these until the host hears of it.)
        g.inputs[p].resize(std::max<size_t>(g.inputs[p].size(), g.people[p].from) + 30);
        g.giving[p] = static_cast<uint32_t>(g.inputs[p].size());
        g.changed = true;
    }
}
uint32_t session_players() { return g_session.players; }
uint32_t session_seed() { return g_session.seed; }
float session_wide(float own) { return shared_game() ? g_session.wide : own; }
fs::path state_dir() { return g_session.on && !g_session.host ? online_dir(g_session.me) : options().data_dir; }
bool session_mod_allowed(const std::string& id) { return !g_session.on || g_session.pack.get("mod:" + id) == "1"; }
bool session_cheat(const std::string& id) { return !g_session.on || g_session.pack.get("has:" + id) == "1"; }

void session_settings() {
    if (!g_session.on) return;
    Settings& s = settings_for_menu();
    for (auto& [id, on] : s.mods) on = false;
    s.cheats.clear();
    s.cheat_values.clear();
    s.infinite_flight = false;  // (a cheat too)
    for (const auto& [key, value] : g_session.pack.all) {
        if (key.rfind("mod:", 0) == 0) {
            const std::string id = key.substr(4);
            const auto at = std::find_if(s.mods.begin(), s.mods.end(), [&](const auto& m) { return m.first == id; });
            if (at != s.mods.end()) at->second = value == "1";
            else s.mods.emplace_back(id, value == "1");
        } else if (key.rfind("cheat:", 0) == 0) {
            s.cheats.emplace_back(key.substr(6), value == "1");
        } else if (key.rfind("value:", 0) == 0) {
            s.cheat_values.emplace_back(key.substr(6), std::atoi(value.c_str()));
        }
    }
}

// ---------------------------------------------------------------- the steps

void step_change(const std::string& line) {
    std::lock_guard lock{g.mutex};
    g.to_change[line.substr(0, line.rfind('|'))] = line;
}

std::vector<std::string> step_changes(uint32_t step) {
    std::lock_guard lock{g.mutex};
    std::vector<std::string> now;
    for (State::Change& c : g.changes) {
        if (c.from <= step && !std::exchange(c.done, true)) now.push_back(c.line);
    }
    // (By then everyone is past them: nobody is that many steps behind.)
    while (!g.changes.empty() && g.changes.front().done && step >= g.changes.front().from + 120) g.changes.pop_front();
    return now;
}

namespace {
void send_changes(uint32_t step) {  // (locked) the host, once its own input for the step is in
    // (No input of that step has gone out yet: who has it has the change.)
    const uint32_t from = static_cast<uint32_t>(std::max<size_t>(g.inputs[0].size(), step + g.delay)) + 2;
    size_t size = 0;
    for (const State::Change& c : g.changes) size += c.line.size() + 9;
    for (auto it = g.to_change.begin(); it != g.to_change.end();) {
        if (it->second.size() > 255) {
            it = g.to_change.erase(it);
            continue;
        }
        if (size != 0 && size + it->second.size() > 350) break;  // (the next ones when these are through)
        size += it->second.size() + 9;
        g.changes.push_back({++g.change_number, from, it->second});
        it = g.to_change.erase(it);
    }
}
} // namespace

StepInputs take_step(uint32_t step, const StepInputs& own, void (*yield)(uint8_t*), uint8_t* rdram) {
    StepInputs out;
    bool waited[kPeople] = {};
    for (bool first = true;; first = false) {
        {
            std::lock_guard lock{g.mutex};
            for (int p = 0; p < kPeople; p++) {
                const int local = session_local(p);
                auto& in = g.inputs[p];
                if (local < 0 || (!first && in.size() > step)) continue;  // (later: a place that became this PC's while it waited)
                const uint32_t from = g.people[p].from;
                while (in.size() >= from && in.size() <= step + g.delay) {
                    in.push_back(own[static_cast<size_t>(local)]);
                    if (!first) in.back().here = true;
                    // (The START that asked for the place is long over.)
                    if (from != 0 && in.size() > from + 12 && in.size() <= from + 16) in.back().buttons |= 0x1000;
                    g.changed = true;
                }
            }
            if (first) {
                g.step = step;
                if (g.host && !g.to_change.empty()) send_changes(step);
                g.changed = true;
                // Others waited for this one's input: give it later. A long
                // while of none: sooner again.
                if (step >= 240 && step % 60 == 0) {
                    const int more = static_cast<uint16_t>(g.made_late - g.made_late_before);
                    if (g.host) {
                        uint32_t all = 0;
                        for_links([&](int, Link& l) { all += l.late[0]; });
                        g.made_late = static_cast<uint16_t>(all);
                    }
                    g.made_late_before = g.made_late;
                    if (more >= 4 && g.delay < 15) {
                        g.delay++;
                        g.calm = 0;
                        say("input " + std::to_string(g.delay) + " updates ahead");
                    } else if (more != 0) {
                        g.calm = 0;
                    } else if (++g.calm >= 45 && g.delay > g.least_delay) {
                        g.delay--;
                        g.calm = 0;
                        say("input " + std::to_string(g.delay) + " updates ahead");
                    }
                }
            }
            int lacks = -1;
            for (int p = 0; p < kPeople; p++) {
                auto& in = g.inputs[p];
                // Nobody, or someone who is gone: presses nothing.
                if (session_local(p) < 0 && (g.alone || (g.host && !g.people[p].here))) {
                    while (in.size() <= step + (g.host ? g.delay : 0)) in.push_back({});
                }
                if (in.size() <= step && lacks < 0) lacks = p;
                if (in.size() <= step) waited[p] = true;
            }
            if (lacks < 0) {
                for (int p = 0; p < kPeople; p++) {
                    out[p] = g.inputs[p][step];
                    if (waited[p] && step >= 240) g.late[p]++;
                }
                g.waiting = -1;
                return out;
            }
            if (g.waiting != lacks) g.waiting_since = Clock::now();
            g.waiting = lacks;
            if (quit_requested()) return out;
        }
        yield(rdram);
    }
}

void checked(uint32_t step, uint32_t sum) {
    if (step == 0 || step % kCheckEvery != 0) return;
    std::lock_guard lock{g.mutex};
    g.sums[step / kCheckEvery % g.sums.size()] = sum;
    g.summed = step;
}

} // namespace halberd::online
