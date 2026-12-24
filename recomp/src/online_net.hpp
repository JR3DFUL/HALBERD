// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: Online's network (online_net.cpp).

#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace halberd::online {

constexpr uint32_t kGamePacket = 0x484F4233;  // "HOB3", how the game's packets begin: the last one goes up when what is sent changes

// An IPv4 address and port, in the PC's own byte order.
struct Address {
    uint32_t ip = 0;
    uint16_t port = 0;
    bool operator==(const Address&) const = default;
};
constexpr uint16_t kPort = 26464, kPorts = 10;  // the first a room tries, and how many

class Socket {
public:
    ~Socket();
    // A UDP socket on that port (0 any); null if it is taken.
    static std::unique_ptr<Socket> open(uint16_t port);
    uint16_t port() const { return port_; }
    void send(const Address& to, const std::vector<uint8_t>& data);
    // Waits up to `ms` for a packet.
    bool receive(int ms, Address& from, std::vector<uint8_t>& data);

private:
    struct Test;
    intptr_t handle_ = -1;
    uint16_t port_ = 0;
    std::unique_ptr<Test> test_;  // HALBERD_NET_TEST
    void send_now(const Address& to, const std::vector<uint8_t>& data);
};

// This PC's address in its own network; 0 if there is none.
uint32_t local_ip();
bool public_ip(uint32_t ip);  // reachable from anywhere, as addresses go

// This socket's address as the internet sees it (it asks a public server). May take seconds.
bool seen_as(Socket& socket, Address& out);
// Asks that server (seen_by: the one that answered, 0 none) again, without
// waiting: the router goes on keeping the address for the socket.
uint64_t seen_by();
void stay_seen(Socket& socket, uint64_t server);

// How others get to a port of this PC. Takes a few seconds.
struct Way {
    Address address;     // where to
    bool opened = false;  // the router was asked to let them in, and does
    bool asked = false;   // it has the port open (close_way), whether or not that is all it takes
};
Way open_way(Socket& socket);
void hurry(bool on);  // open_way and seen_as end at once: nobody waits for what they find
void close_way(uint16_t port);

// A room's code: where it is, and 12 bits only its host knows.
std::string make_code(const Address& address, uint16_t key);
bool read_code(const std::string& code, Address& address, uint16_t& key);

} // namespace halberd::online
