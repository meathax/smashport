// UDP transport (PLAN P10). See include/stv/net/udp.hpp.
#include "stv/net/udp.hpp"
#include "stv/net/handshake.hpp"
#include "stv/net/interfaces.hpp"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>

#include <cstring>
#include <utility>

namespace stv::net {

namespace {
struct WsaInit {
    bool ok = false;
    WsaInit() { WSADATA d; ok = WSAStartup(MAKEWORD(2, 2), &d) == 0; }
    ~WsaInit() { if (ok) WSACleanup(); }
};
WsaInit& wsa() { static WsaInit w; return w; }
SOCKET S(uintptr_t s) { return static_cast<SOCKET>(s); }
}  // namespace

UdpTransport::UdpTransport() {
    if (!wsa().ok) return;
    SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == INVALID_SOCKET) return;
    u_long nb = 1;
    ioctlsocket(s, FIONBIO, &nb);
    // An ICMP port-unreachable (peer not listening yet, or a brief route loss)
    // otherwise surfaces as WSAECONNRESET from recvfrom and, repeated, starves the
    // receive loop of genuine datagrams. Gameplay UDP is connectionless: ignore it.
    BOOL no_reset = FALSE;
    DWORD returned = 0;
    WSAIoctl(s, _WSAIOW(IOC_VENDOR, 12) /* SIO_UDP_CONNRESET */, &no_reset, sizeof no_reset, nullptr, 0,
             &returned, nullptr, nullptr);
    // Rollback re-simulation or a window drag can hold the loop for tens of ms;
    // keep the burst (snapshot chunks, input bundles) in the kernel meanwhile.
    int buffer = 256 * 1024;
    setsockopt(s, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char*>(&buffer), sizeof buffer);
    setsockopt(s, SOL_SOCKET, SO_SNDBUF, reinterpret_cast<const char*>(&buffer), sizeof buffer);
    sock_ = uintptr_t(s);
}

UdpTransport::~UdpTransport() {
    if (S(sock_) != INVALID_SOCKET) closesocket(S(sock_));
}

bool UdpTransport::bind(uint16_t port, std::string& error) {
    if (S(sock_) == INVALID_SOCKET) { error = "no socket (Winsock unavailable)"; return false; }
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(port);
    a.sin_addr.s_addr = htonl(INADDR_ANY);
    if (::bind(S(sock_), reinterpret_cast<sockaddr*>(&a), sizeof a) != 0) {
        error = "cannot listen on UDP port " + std::to_string(port) + " (in use?)";
        return false;
    }
    return true;
}

bool UdpTransport::set_peer(const std::string& host, uint16_t port, std::string& error) {
    addrinfo hints{}, *res = nullptr;
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    if (getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &res) != 0 || !res) {
        error = "cannot resolve " + host;
        return false;
    }
    std::memcpy(peer_, res->ai_addr, sizeof(sockaddr_in));
    freeaddrinfo(res);
    peer_set_ = true;
    return true;
}

void UdpTransport::send(const std::vector<u8>& d) {
    if (!peer_set_ || S(sock_) == INVALID_SOCKET) return;
    sendto(S(sock_), reinterpret_cast<const char*>(d.data()), int(d.size()), 0,
           reinterpret_cast<const sockaddr*>(peer_), sizeof(sockaddr_in));
}

std::vector<std::vector<u8>> UdpTransport::poll() {
    std::vector<std::vector<u8>> out;
    if (S(sock_) == INVALID_SOCKET) return out;
    char buf[2048];
    for (int received = 0; received < 256; ++received) {
        sockaddr_in from{};
        int len = sizeof from;
        const int n = recvfrom(S(sock_), buf, sizeof buf, 0, reinterpret_cast<sockaddr*>(&from), &len);
        if (n == SOCKET_ERROR) {
            const int code = WSAGetLastError();
            if (code == WSAEMSGSIZE || code == WSAECONNRESET || code == WSAENETRESET || code == WSAEINTR) continue;
            break;
        }
        if (n == 0) continue;
        if (n == 8 && std::memcmp(buf, "STVDISC1", 8) == 0) {   // LAN discovery probe: answer, do not adopt
            if (!peer_set_) sendto(S(sock_), "STVHERE1", 8, 0, reinterpret_cast<const sockaddr*>(&from), sizeof from);
            continue;
        }
        if (!peer_set_) {
            if (expected_ip_ && ntohl(from.sin_addr.s_addr) != expected_ip_) continue;
            if (!Handshake::is_client_hello({buf, buf + n}, expected_guest_)) continue;
            std::memcpy(peer_, &from, sizeof from);
            peer_set_ = true;
        } else if (std::memcmp(&reinterpret_cast<sockaddr_in*>(peer_)->sin_addr, &from.sin_addr, sizeof from.sin_addr) != 0 ||
                   reinterpret_cast<sockaddr_in*>(peer_)->sin_port != from.sin_port) {
            continue;       // not our peer
        }
        out.emplace_back(buf, buf + n);
    }
    return out;
}

struct UdpHub::Guest : Transport {
    UdpHub* hub = nullptr;
    sockaddr_in addr{};
    bool bound = true;                    // false: a reserved seat whose hello has not arrived
    uint32_t want_ip = 0;
    uint16_t want_port = 0;
    uint64_t want_guest = 0;
    uint64_t last_hello = 0;
    std::vector<std::vector<u8>> queue;
    void send(const std::vector<u8>& d) override {
        if (!bound) return;
        sendto(S(hub->sock_), reinterpret_cast<const char*>(d.data()), int(d.size()), 0,
               reinterpret_cast<const sockaddr*>(&addr), sizeof addr);
    }
    std::vector<std::vector<u8>> poll() override {
        hub->pump();
        return std::exchange(queue, {});
    }
};

UdpHub::UdpHub() {
    if (!wsa().ok) return;
    SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == INVALID_SOCKET) return;
    u_long nb = 1;
    ioctlsocket(s, FIONBIO, &nb);
    BOOL no_reset = FALSE;
    DWORD returned = 0;
    WSAIoctl(s, _WSAIOW(IOC_VENDOR, 12) /* SIO_UDP_CONNRESET */, &no_reset, sizeof no_reset, nullptr, 0,
             &returned, nullptr, nullptr);
    int buffer = 512 * 1024;   // three guests' bursts
    setsockopt(s, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char*>(&buffer), sizeof buffer);
    setsockopt(s, SOL_SOCKET, SO_SNDBUF, reinterpret_cast<const char*>(&buffer), sizeof buffer);
    sock_ = uintptr_t(s);
}

UdpHub::~UdpHub() {
    if (S(sock_) != INVALID_SOCKET) closesocket(S(sock_));
}

bool UdpHub::bind(uint16_t port, std::string& error) {
    if (S(sock_) == INVALID_SOCKET) { error = "no socket (Winsock unavailable)"; return false; }
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(port);
    a.sin_addr.s_addr = htonl(INADDR_ANY);
    if (::bind(S(sock_), reinterpret_cast<sockaddr*>(&a), sizeof a) != 0) {
        error = "cannot listen on UDP port " + std::to_string(port) + " (in use?)";
        return false;
    }
    return true;
}

Transport& UdpHub::guest(int i) { return *guests_[std::size_t(i)]; }

void UdpHub::expire_waiting(uint64_t now_ms, uint64_t timeout_ms) {
    if (!open_) return;  // never move reserved seats or live rollback links
    std::erase_if(guests_, [&](const auto& g) {
        return now_ms >= g->last_hello && now_ms - g->last_hello >= timeout_ms;
    });
}

void UdpHub::reserve(const std::vector<Seat>& seats) {
    guests_.clear();
    for (const auto& [ip, port, guest_id] : seats) {
        auto g = std::make_unique<Guest>();
        g->hub = this;
        g->bound = false;
        g->want_ip = ip;
        g->want_port = port;
        g->want_guest = guest_id;
        guests_.push_back(std::move(g));
    }
    capacity_ = int(guests_.size());
    open_ = false;
}

bool UdpHub::admitted(int i) const { return guests_[std::size_t(i)]->bound; }

void UdpHub::replace(int index, Seat seat) {
    auto g = std::make_unique<Guest>();
    g->hub = this;
    g->bound = false;
    g->want_ip = seat.ip;
    g->want_port = seat.port;
    g->want_guest = seat.guest_id;
    guests_.at(std::size_t(index)) = std::move(g);
}
void UdpHub::allow_walkins(int capacity, unsigned reserved) {
    walkins_ = capacity;
    reserved_ = reserved;
    while (guests() < capacity) {
        guests_.push_back(nullptr);
        replace(guests()-1);
    }
}

std::string UdpHub::guest_name(int i) const {
    char ip[64] = "";
    const auto& a = guests_[std::size_t(i)]->addr;
    inet_ntop(AF_INET, &a.sin_addr, ip, sizeof ip);
    return std::string(ip) + ":" + std::to_string(ntohs(a.sin_port));
}

uint16_t UdpHub::local_port() const {
    sockaddr_in a{};
    int len = sizeof a;
    if (S(sock_) == INVALID_SOCKET || getsockname(S(sock_), reinterpret_cast<sockaddr*>(&a), &len) != 0) return 0;
    return ntohs(a.sin_port);
}

void UdpHub::pump() {
    if (S(sock_) == INVALID_SOCKET) return;
    char buf[2048];
    for (int received = 0; received < 512; ++received) {
        sockaddr_in from{};
        int len = sizeof from;
        const int n = recvfrom(S(sock_), buf, sizeof buf, 0, reinterpret_cast<sockaddr*>(&from), &len);
        if (n == SOCKET_ERROR) {
            const int code = WSAGetLastError();
            if (code == WSAEMSGSIZE || code == WSAECONNRESET || code == WSAENETRESET || code == WSAEINTR) continue;
            break;
        }
        if (n == 0) continue;
        if (n == 8 && std::memcmp(buf, "STVDISC1", 8) == 0) {   // LAN discovery probe: answer while seats are open
            if (open_ && int(guests_.size()) < capacity_)
                sendto(S(sock_), "STVHERE1", 8, 0, reinterpret_cast<const sockaddr*>(&from), sizeof from);
            continue;
        }
        Guest* to = nullptr;
        for (auto& g : guests_)
            if (g->bound && g->addr.sin_addr.s_addr == from.sin_addr.s_addr && g->addr.sin_port == from.sin_port) { to = g.get(); break; }
        if (!to && buf[0] == 'H') {
            const std::vector<u8> hello(buf, buf + n);
            // A reserved seat: the exact endpoint first, then any port from its address.
            const uint32_t ip = ntohl(from.sin_addr.s_addr);
            const uint16_t port = ntohs(from.sin_port);
            if (walkins_ && Handshake::is_client_hello(hello)) {
                for (int i = 0; i < walkins_ && i < guests(); ++i) {
                    auto& g = guests_[std::size_t(i)];
                    if (g->bound || (reserved_ & (2u << i))) continue;
                    g->bound = true; g->addr = from; to = g.get();
                    break;
                }
            }
            for (int pass = 0; pass < 2 && !to; ++pass)
                for (auto& g : guests_)
                    if (!g->bound && g->want_ip == ip && (pass ? g->want_port == 0 : g->want_port == port) &&
                        Handshake::is_client_hello(hello, g->want_guest)) {
                        g->bound = true;
                        g->addr = from;
                        to = g.get();
                        break;
                    }
        }
        if (!to) {
            if (!open_ || int(guests_.size()) >= capacity_ || !Handshake::is_client_hello({buf, buf + n})) continue;
            auto g = std::make_unique<Guest>();
            g->hub = this;
            g->addr = from;
            to = g.get();
            guests_.push_back(std::move(g));
        }
        if (open_ && buf[0] == 'H' && Handshake::is_client_hello({buf, buf + n}))
            to->last_hello = GetTickCount64();
        if (to->queue.size() < 1024) to->queue.emplace_back(buf, buf + n);
    }
}

std::string discover_lan_host(uint16_t port, int timeout_ms) {
    if (!wsa().ok) return "";
    SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == INVALID_SOCKET) return "";
    BOOL on = TRUE;
    setsockopt(s, SOL_SOCKET, SO_BROADCAST, reinterpret_cast<const char*>(&on), sizeof on);
    DWORD to = 100;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&to), sizeof to);
    sockaddr_in b{};
    b.sin_family = AF_INET;
    b.sin_port = htons(port);
    b.sin_addr.s_addr = htonl(INADDR_BROADCAST);
    std::string found;
    const ULONGLONG start_ms = GetTickCount64();
    ULONGLONG next_probe_ms = start_ms;
    while (found.empty()) {
        const ULONGLONG now_ms = GetTickCount64();
        if (now_ms - start_ms >= ULONGLONG(std::max(0, timeout_ms))) break;
        if (now_ms >= next_probe_ms) {
            next_probe_ms = now_ms + 500;
            sendto(s, "STVDISC1", 8, 0, reinterpret_cast<const sockaddr*>(&b), sizeof b);
            // also every attached network, not just the default-route adapter
            for (const auto ip : local_broadcast_addresses()) {
                sockaddr_in d = b;
                d.sin_addr.s_addr = htonl(ip);
                sendto(s, "STVDISC1", 8, 0, reinterpret_cast<const sockaddr*>(&d), sizeof d);
            }
        }
        char buf[16];
        sockaddr_in from{};
        int len = sizeof from;
        const int n = recvfrom(s, buf, sizeof buf, 0, reinterpret_cast<sockaddr*>(&from), &len);
        if (n == 8 && std::memcmp(buf, "STVHERE1", 8) == 0) {
            char ip[64] = "";
            inet_ntop(AF_INET, &from.sin_addr, ip, sizeof ip);
            found = ip;
        }
    }
    closesocket(s);
    return found;
}

uint16_t UdpTransport::local_port() const {
    sockaddr_in a{};
    int len = sizeof a;
    if (S(sock_) == INVALID_SOCKET || getsockname(S(sock_), reinterpret_cast<sockaddr*>(&a), &len) != 0) return 0;
    return ntohs(a.sin_port);
}

std::string UdpTransport::peer_name() const {
    if (!peer_set_) return "";
    char ip[64] = "";
    const sockaddr_in* p = reinterpret_cast<const sockaddr_in*>(peer_);
    inet_ntop(AF_INET, &p->sin_addr, ip, sizeof ip);
    return std::string(ip) + ":" + std::to_string(ntohs(p->sin_port));
}

}  // namespace stv::net
