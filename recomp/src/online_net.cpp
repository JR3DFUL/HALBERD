// Copyright (C) 2026 HALBERD contributors
// SPDX-License-Identifier: GPL-3.0-or-later
//
// halberd-recomp: Online's network: a UDP socket, the way in from the
// internet and the room's code. There is no server of HALBERD's: the code is
// the host's address.
//
// The way in: the host's router is asked to send the room's port on to this
// PC (UPnP, which most home routers do), and says what its address on the
// internet is. If it does not answer, a public STUN server is asked for the
// address (it sees only that), and the port has to be open already.
//
// HALBERD_NET_TEST=<ms>:<ms more, at random>:<percent lost> makes what is sent
// late, out of order and lost, for tests on one PC.

#include "online_net.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <random>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
using SocketLength = int;
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
using SocketLength = socklen_t;
#endif

namespace halberd::online {
namespace {

using Clock = std::chrono::steady_clock;

#if defined(_WIN32)
using Handle = SOCKET;
constexpr Handle kNone = INVALID_SOCKET;
void close_handle(Handle h) { closesocket(h); }
void start_sockets() {
    static std::once_flag once;
    std::call_once(once, [] {
        WSADATA data;
        WSAStartup(MAKEWORD(2, 2), &data);
    });
}
int wait_for(Handle h, bool write, int ms) {
    WSAPOLLFD p{h, static_cast<SHORT>(write ? POLLOUT : POLLIN), 0};
    return WSAPoll(&p, 1, ms);
}
void no_waiting(Handle h) {
    u_long on = 1;
    ioctlsocket(h, FIONBIO, &on);
}
#else
using Handle = int;
constexpr Handle kNone = -1;
void close_handle(Handle h) { ::close(h); }
void start_sockets() {}
int wait_for(Handle h, bool write, int ms) {
    pollfd p{h, static_cast<short>(write ? POLLOUT : POLLIN), 0};
    return ::poll(&p, 1, ms);
}
void no_waiting(Handle h) { fcntl(h, F_SETFL, fcntl(h, F_GETFL, 0) | O_NONBLOCK); }
#endif

sockaddr_in to_system(const Address& a) {
    sockaddr_in s{};
    s.sin_family = AF_INET;
    s.sin_addr.s_addr = htonl(a.ip);
    s.sin_port = htons(a.port);
    return s;
}
Address from_system(const sockaddr_in& s) { return {ntohl(s.sin_addr.s_addr), ntohs(s.sin_port)}; }

std::mt19937& chance() {
    static thread_local std::mt19937 r{std::random_device{}()};
    return r;
}

bool look_up(const std::string& host, uint16_t port, Address& out) {
    start_sockets();
    addrinfo hints{}, *found = nullptr;
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    if (getaddrinfo(host.c_str(), nullptr, &hints, &found) != 0 || found == nullptr) return false;
    sockaddr_in s{};
    std::memcpy(&s, found->ai_addr, sizeof(s));
    freeaddrinfo(found);
    out = {ntohl(s.sin_addr.s_addr), port};
    return true;
}

} // namespace

// ---------------------------------------------------------------- a socket

struct Socket::Test {
    double late = 0, more = 0, lost = 0;
    struct Packet {
        Clock::time_point at;
        Address to;
        std::vector<uint8_t> data;
    };
    std::mutex mutex;
    std::vector<Packet> waiting;
};

Socket::~Socket() {
    if (handle_ != -1) close_handle(static_cast<Handle>(handle_));
}

std::unique_ptr<Socket> Socket::open(uint16_t port) {
    start_sockets();
    const Handle h = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (h == kNone) return nullptr;
    int on = 1;
    setsockopt(h, SOL_SOCKET, SO_BROADCAST, reinterpret_cast<const char*>(&on), sizeof(on));
#if defined(_WIN32)
    // (Else a packet to a PC whose HALBERD is gone makes the next receive fail.)
    BOOL off = FALSE;
    DWORD got = 0;
    constexpr DWORD kConnReset = _WSAIOW(IOC_VENDOR, 12);  // SIO_UDP_CONNRESET
    WSAIoctl(h, kConnReset, &off, sizeof(off), nullptr, 0, &got, nullptr, nullptr);
#endif
    sockaddr_in s = to_system({0, port});
    SocketLength len = sizeof(s);
    if (::bind(h, reinterpret_cast<sockaddr*>(&s), sizeof(s)) != 0 || getsockname(h, reinterpret_cast<sockaddr*>(&s), &len) != 0) {
        close_handle(h);
        return nullptr;
    }
    no_waiting(h);
    auto out = std::make_unique<Socket>();
    out->handle_ = static_cast<intptr_t>(h);
    out->port_ = ntohs(s.sin_port);
    if (const char* e = std::getenv("HALBERD_NET_TEST"); e != nullptr) {
        out->test_ = std::make_unique<Test>();
        std::sscanf(e, "%lf:%lf:%lf", &out->test_->late, &out->test_->more, &out->test_->lost);
    }
    return out;
}

// The game's packets (not those that ask routers and servers) end with a sum
// of the rest: one that was damaged on its way is dropped. (UDP's own has 16 bits.)
namespace {
bool game_packet(const std::vector<uint8_t>& d) {
    return d.size() >= 4 && (uint32_t(d[0]) << 24 | uint32_t(d[1]) << 16 | uint32_t(d[2]) << 8 | d[3]) == kGamePacket;
}
uint32_t sum_of(const uint8_t* d, size_t n) {
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < n; i++) h = (h ^ d[i]) * 16777619u;
    return h ^ h >> 15;
}
} // namespace

void Socket::send_now(const Address& to, const std::vector<uint8_t>& whole) {
    std::vector<uint8_t> data = whole;
    if (game_packet(data)) {
        const uint32_t sum = sum_of(data.data(), data.size());
        for (const int by : {24, 16, 8, 0}) data.push_back(static_cast<uint8_t>(sum >> by));
    }
    const sockaddr_in s = to_system(to);
    ::sendto(static_cast<Handle>(handle_), reinterpret_cast<const char*>(data.data()), static_cast<int>(data.size()), 0,
             reinterpret_cast<const sockaddr*>(&s), sizeof(s));
}

void Socket::send(const Address& to, const std::vector<uint8_t>& data) {
    if (test_ == nullptr) {
        send_now(to, data);
        return;
    }
    std::uniform_real_distribution<double> any(0.0, 1.0);
    if (any(chance()) * 100.0 < test_->lost) return;
    const double ms = test_->late + any(chance()) * test_->more;
    std::lock_guard lock{test_->mutex};
    test_->waiting.push_back({Clock::now() + std::chrono::microseconds(static_cast<int64_t>(ms * 1000.0)), to, data});
}

bool Socket::receive(int ms, Address& from, std::vector<uint8_t>& data) {
    if (test_ != nullptr) {
        std::vector<Test::Packet> due;
        {
            std::lock_guard lock{test_->mutex};
            auto& w = test_->waiting;
            const auto now = Clock::now();
            const auto rest = std::stable_partition(w.begin(), w.end(), [&](const Test::Packet& p) { return p.at > now; });
            due.assign(std::make_move_iterator(rest), std::make_move_iterator(w.end()));
            w.erase(rest, w.end());
        }
        for (const Test::Packet& p : due) send_now(p.to, p.data);
        ms = std::min(ms, 2);
    }
    if (wait_for(static_cast<Handle>(handle_), false, ms) <= 0) return false;
    data.resize(2048);
    sockaddr_in s{};
    SocketLength len = sizeof(s);
    const auto n = ::recvfrom(static_cast<Handle>(handle_), reinterpret_cast<char*>(data.data()), static_cast<int>(data.size()), 0,
                              reinterpret_cast<sockaddr*>(&s), &len);
    if (n <= 0) return false;
    data.resize(static_cast<size_t>(n));
    from = from_system(s);
    if (game_packet(data)) {
        const size_t rest = data.size() - 4;
        const uint32_t sum = uint32_t(data[rest]) << 24 | uint32_t(data[rest + 1]) << 16 | uint32_t(data[rest + 2]) << 8 | data[rest + 3];
        if (rest < 4 || sum != sum_of(data.data(), rest)) data.clear();
        else data.resize(rest);
    }
    return true;
}

uint32_t local_ip() {
    start_sockets();
    const Handle h = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (h == kNone) return 0;
    // (Nothing is sent: the system only says which of its addresses it would use.)
    sockaddr_in s = to_system({0x08080808, 53});
    SocketLength len = sizeof(s);
    uint32_t ip = 0;
    if (::connect(h, reinterpret_cast<sockaddr*>(&s), sizeof(s)) == 0 && getsockname(h, reinterpret_cast<sockaddr*>(&s), &len) == 0) {
        ip = ntohl(s.sin_addr.s_addr);
    }
    close_handle(h);
    return ip;
}

bool public_ip(uint32_t ip) {
    const uint32_t a = ip >> 24, b = ip >> 16 & 0xFF;
    return !(a == 0 || a == 10 || a == 127 || a >= 224 || (a == 100 && b >= 64 && b < 128) || (a == 169 && b == 254) ||
             (a == 172 && b >= 16 && b < 32) || (a == 192 && b == 168));
}

// ---------------------------------------------------------------- the router

namespace {

std::atomic<bool> g_hurry{false};

struct Router {
    Address address;
    std::string path, service;
    uint32_t own_ip = 0;  // of this PC, as it sees it
};
std::mutex g_router_mutex;
Router g_router;

std::string between(const std::string& text, const std::string& from, const std::string& to, size_t at = 0) {
    const size_t a = text.find(from, at);
    if (a == std::string::npos) return "";
    const size_t b = text.find(to, a + from.size());
    return b == std::string::npos ? "" : text.substr(a + from.size(), b - a - from.size());
}

// One HTTP request, to the router only; its whole answer, "" if there is none.
std::string ask_http(const Address& to, const std::string& request, uint32_t* own_ip = nullptr) {
    const Handle h = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (h == kNone) return "";
    no_waiting(h);
    const sockaddr_in s = to_system(to);
    ::connect(h, reinterpret_cast<const sockaddr*>(&s), sizeof(s));
    std::string out;
    if (wait_for(h, true, 1500) > 0) {
        sockaddr_in own{};
        SocketLength len = sizeof(own);
        if (own_ip != nullptr && getsockname(h, reinterpret_cast<sockaddr*>(&own), &len) == 0) *own_ip = ntohl(own.sin_addr.s_addr);
        if (::send(h, request.data(), static_cast<int>(request.size()), 0) == static_cast<int>(request.size())) {
            const auto until = Clock::now() + std::chrono::seconds(3);
            char buf[4096];
            while (Clock::now() < until && out.size() < (1u << 18) && wait_for(h, false, 1500) > 0) {
                const auto n = ::recv(h, buf, sizeof(buf), 0);
                if (n <= 0) break;
                out.append(buf, static_cast<size_t>(n));
            }
        }
    }
    close_handle(h);
    return out;
}

std::string dotted(uint32_t ip) {
    char b[32];
    snprintf(b, sizeof(b), "%u.%u.%u.%u", ip >> 24, ip >> 16 & 255, ip >> 8 & 255, ip & 255);
    return b;
}
uint32_t from_dotted(const std::string& text) {
    unsigned a = 0, b = 0, c = 0, d = 0;
    if (std::sscanf(text.c_str(), "%u.%u.%u.%u", &a, &b, &c, &d) != 4 || a > 255 || b > 255 || c > 255 || d > 255) return 0;
    return a << 24 | b << 16 | c << 8 | d;
}

// "http://192.168.1.1:5000/x.xml"; only of the PC that answered.
bool read_url(const std::string& url, uint32_t of, Address& address, std::string& path) {
    if (url.rfind("http://", 0) != 0) return false;
    const size_t slash = url.find('/', 7);
    const std::string where = url.substr(7, slash == std::string::npos ? std::string::npos : slash - 7);
    const size_t colon = where.find(':');
    const int port = colon == std::string::npos ? 80 : std::atoi(where.c_str() + colon + 1);
    address = {from_dotted(where.substr(0, colon)), static_cast<uint16_t>(port)};
    path = slash == std::string::npos ? "/" : url.substr(slash);
    return address.ip == of && port > 0 && port < 65536 && path.find_first_of("\r\n ") == std::string::npos;
}

std::string soap(const Router& r, const std::string& action, const std::string& arguments) {
    const std::string body = "<?xml version=\"1.0\"?><s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\" "
                             "s:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/\"><s:Body><u:" + action + " xmlns:u=\"" +
                             r.service + "\">" + arguments + "</u:" + action + "></s:Body></s:Envelope>";
    return ask_http(r.address, "POST " + r.path + " HTTP/1.1\r\nHost: " + dotted(r.address.ip) + ":" + std::to_string(r.address.port) +
                                   "\r\nContent-Type: text/xml; charset=\"utf-8\"\r\nSOAPAction: \"" + r.service + "#" + action +
                                   "\"\r\nConnection: close\r\nContent-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body);
}
bool worked(const std::string& answer) { return answer.rfind("HTTP/1.", 0) == 0 && answer.compare(8, 4, " 200") == 0; }

bool find_router(Router& r) {
    const std::unique_ptr<Socket> s = Socket::open(0);
    if (s == nullptr) return false;
    for (const char* what : {"urn:schemas-upnp-org:device:InternetGatewayDevice:1", "urn:schemas-upnp-org:service:WANIPConnection:1"}) {
        const std::string ask = std::string("M-SEARCH * HTTP/1.1\r\nHOST: 239.255.255.250:1900\r\nMAN: \"ssdp:discover\"\r\nMX: 1\r\nST: ") + what + "\r\n\r\n";
        s->send({0xEFFFFFFA, 1900}, {ask.begin(), ask.end()});
    }
    const auto until = Clock::now() + std::chrono::milliseconds(2500);
    while (Clock::now() < until && !g_hurry.load()) {
        Address from;
        std::vector<uint8_t> data;
        if (!s->receive(100, from, data)) continue;
        std::string answer(data.begin(), data.end()), low = answer;
        std::transform(low.begin(), low.end(), low.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        const size_t at = low.find("\nlocation:");
        if (at == std::string::npos) continue;
        std::string url = answer.substr(at + 10, answer.find_first_of("\r\n", at + 10) - at - 10);
        url.erase(0, url.find_first_not_of(' '));
        Address where;
        std::string path;
        if (!read_url(url, from.ip, where, path)) continue;
        const std::string about = ask_http(where, "GET " + path + " HTTP/1.1\r\nHost: " + dotted(where.ip) + ":" + std::to_string(where.port) + "\r\nConnection: close\r\n\r\n", &r.own_ip);
        for (const char* service : {"urn:schemas-upnp-org:service:WANIPConnection:1", "urn:schemas-upnp-org:service:WANIPConnection:2", "urn:schemas-upnp-org:service:WANPPPConnection:1"}) {
            const size_t found = about.find(service);
            if (found == std::string::npos) continue;
            std::string control = between(about, "<controlURL>", "</controlURL>", found);
            if (control.empty() || control.size() > 512) continue;
            if (control.rfind("http://", 0) == 0) {
                if (!read_url(control, from.ip, where, control)) continue;
            } else if (control[0] != '/') {
                control = "/" + control;
            }
            if (control.find_first_of("\r\n ") != std::string::npos) continue;
            r.address = where;
            r.path = control;
            r.service = service;
            return true;
        }
    }
    return false;
}

// STUN (RFC 5389): a binding request.
std::vector<uint8_t> stun_request() {
    std::vector<uint8_t> ask = {0, 1, 0, 0, 0x21, 0x12, 0xA4, 0x42};
    for (int i = 0; i < 12; i++) ask.push_back(static_cast<uint8_t>(chance()()));
    return ask;
}
std::atomic<uint64_t> g_stun{0};  // the server that answered: address and port

} // namespace

bool seen_as(Socket& socket, Address& out) {
    for (const auto& [host, port] : {std::pair{"stun.cloudflare.com", 3478}, std::pair{"stun.l.google.com", 19302}}) {
        Address server;
        if (g_hurry.load() || !look_up(host, static_cast<uint16_t>(port), server)) continue;
        const std::vector<uint8_t> ask = stun_request();
        for (int turn = 0; turn < 3 && !g_hurry.load(); turn++) {
            socket.send(server, ask);
            const auto until = Clock::now() + std::chrono::milliseconds(500);
            while (Clock::now() < until && !g_hurry.load()) {
                Address from;
                std::vector<uint8_t> d;
                if (!socket.receive(50, from, d) || !(from == server) || d.size() < 20 || !std::equal(ask.begin() + 4, ask.end(), d.begin() + 4)) continue;
                for (size_t i = 20; i + 4 <= d.size();) {
                    const uint32_t type = d[i] << 8 | d[i + 1], size = d[i + 2] << 8 | d[i + 3];
                    if (type == 0x20 && size >= 8 && i + 12 <= d.size() && d[i + 5] == 1) {  // XOR-MAPPED-ADDRESS
                        out.port = static_cast<uint16_t>((d[i + 6] << 8 | d[i + 7]) ^ 0x2112);
                        out.ip = (uint32_t(d[i + 8]) << 24 | d[i + 9] << 16 | d[i + 10] << 8 | d[i + 11]) ^ 0x2112A442u;
                        g_stun = uint64_t(server.ip) << 16 | server.port;
                        return true;
                    }
                    i += 4 + ((size + 3) & ~3u);
                }
            }
        }
    }
    return false;
}

uint64_t seen_by() { return g_stun.load(); }
void stay_seen(Socket& socket, uint64_t server) {
    if (server != 0) socket.send({static_cast<uint32_t>(server >> 16), static_cast<uint16_t>(server)}, stun_request());
}

void hurry(bool on) { g_hurry.store(on); }

Way open_way(Socket& socket) {
    Way way;
    Router r;
    const std::string port = std::to_string(socket.port());
    if (find_router(r)) {
        const std::string rest = "<NewInternalPort>" + port + "</NewInternalPort><NewInternalClient>" + dotted(r.own_ip) +
                                 "</NewInternalClient><NewEnabled>1</NewEnabled><NewPortMappingDescription>HALBERD</NewPortMappingDescription>";
        const std::string head = "<NewRemoteHost></NewRemoteHost><NewExternalPort>" + port + "</NewExternalPort><NewProtocol>UDP</NewProtocol>";
        // For a day; some routers only know "for good".
        way.opened = worked(soap(r, "AddPortMapping", head + rest + "<NewLeaseDuration>86400</NewLeaseDuration>")) ||
                     worked(soap(r, "AddPortMapping", head + rest + "<NewLeaseDuration>0</NewLeaseDuration>"));
        const uint32_t ip = from_dotted(between(soap(r, "GetExternalIPAddress", ""), "<NewExternalIPAddress>", "</NewExternalIPAddress>"));
        way.asked = way.opened;
        if (way.opened) {
            std::lock_guard lock{g_router_mutex};
            g_router = r;
        }
        if (public_ip(ip)) {
            way.address = {ip, socket.port()};
            return way;
        }
        way.opened = false;  // (another router is before it)
    }
    if (Address seen; seen_as(socket, seen) && public_ip(seen.ip)) {
        way.address = seen;
        return way;
    }
    way.address = {local_ip(), socket.port()};
    return way;
}

void close_way(uint16_t port) {
    Router r;
    {
        std::lock_guard lock{g_router_mutex};
        r = g_router;
        g_router = {};
    }
    if (r.path.empty() && !find_router(r)) return;
    soap(r, "DeletePortMapping", "<NewRemoteHost></NewRemoteHost><NewExternalPort>" + std::to_string(port) + "</NewExternalPort><NewProtocol>UDP</NewProtocol>");
}

// ---------------------------------------------------------------- the code

namespace {
constexpr char kLetters[] = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";  // (no I, O, 0 or 1)
constexpr uint64_t kStir = 0x5A3C96E1B47D28Full;                 // so that codes do not all start alike
uint64_t stir(uint64_t v) {
    // The key's 12 bits, last, go over all the others: another room of the
    // same host has quite another code.
    const uint64_t key = v & 0xFFF;
    return ((v >> 12) ^ (key << 36 | key << 24 | key << 12 | key)) << 12 | key;
}
} // namespace

std::string make_code(const Address& a, uint16_t key) {
    uint64_t v = stir(uint64_t(a.ip) << 28 | uint64_t(a.port) << 12 | (key & 0xFFF));
    v ^= kStir & 0xFFFFFFFFFFFFFFFull;
    std::string out;
    for (int i = 11; i >= 0; i--) {
        out += kLetters[v >> (5 * i) & 31];
        if (i == 8 || i == 4) out += '-';
    }
    return out;
}

bool read_code(const std::string& code, Address& a, uint16_t& key) {
    uint64_t v = 0;
    int n = 0;
    for (unsigned char c : code) {
        if (c == '-' || std::isspace(c)) continue;
        c = static_cast<unsigned char>(std::toupper(c));
        const char* at = std::strchr(kLetters, c);
        if (at == nullptr || c == 0 || ++n > 12) return false;
        v = v << 5 | static_cast<uint64_t>(at - kLetters);
    }
    if (n != 12) return false;
    v = stir(v ^ (kStir & 0xFFFFFFFFFFFFFFFull));
    a = {static_cast<uint32_t>(v >> 28), static_cast<uint16_t>(v >> 12)};
    key = static_cast<uint16_t>(v & 0xFFF);
    return a.ip != 0 && a.port != 0;
}

} // namespace halberd::online
