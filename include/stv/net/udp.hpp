#pragma once
// UDP datagram transport for online co-op (PLAN P10). Windows sockets, non-blocking.
// Rollback traffic is unreliable by design (inputs are resent until acked); the
// session handshake and CMOS transfer use the same socket with their own acks.
#include "stv/net/rollback.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace stv::net {

class UdpTransport : public Transport {
public:
    UdpTransport();
    ~UdpTransport() override;
    UdpTransport(const UdpTransport&) = delete;
    UdpTransport& operator=(const UdpTransport&) = delete;

    bool bind(uint16_t port, std::string& error);          // host: listen on port (0 = any)
    bool set_peer(const std::string& host, uint16_t port, std::string& error);
    void expect_ip(uint32_t ip, uint64_t guest_id = 0) { expected_ip_ = ip; expected_guest_ = guest_id; }
    bool has_peer() const { return peer_set_; }
    // until a peer is set, the first sender becomes the peer (the host learns the client)
    void send(const std::vector<u8>& datagram) override;
    std::vector<std::vector<u8>> poll() override;
    uint16_t local_port() const;
    std::string peer_name() const;

private:
    uintptr_t sock_ = ~uintptr_t(0);
    uint32_t expected_ip_ = 0;
    uint64_t expected_guest_ = 0;
    bool peer_set_ = false;
    unsigned char peer_[16] = {};   // sockaddr_in
};

// Host of a star session (three or four PCs): one UDP socket, one Transport per guest.
// While admission is open, a client hello from a new address becomes the next guest
// (seat order = arrival order). Each guest's poll() drains the socket into every queue.
class UdpHub {
public:
    UdpHub();
    ~UdpHub();
    UdpHub(const UdpHub&) = delete;
    UdpHub& operator=(const UdpHub&) = delete;
    bool bind(uint16_t port, std::string& error);
    void set_capacity(int guests) { capacity_ = guests; }
    // Before a command-line host starts, release seats whose hellos stopped.
    void expire_waiting(uint64_t now_ms, uint64_t timeout_ms);
    void close_admission() { open_ = false; }
    // A room's seats are chosen in the lobby: guest i (seat i + 2) is admitted only by a
    // client hello from its expected IPv4 address (host order, a<<24|...) and port; port 0
    // takes any port from that address with the expected lobby ID (routes through NAT).
    struct Seat { uint32_t ip; uint16_t port; uint64_t guest_id; };
    void reserve(const std::vector<Seat>& seats);
    void replace(int index, Seat seat = {0,0,0});
    void allow_walkins(int capacity, unsigned reserved = 0);
    bool admitted(int i) const;
    int guests() const { return int(guests_.size()); }
    Transport& guest(int i);
    std::string guest_name(int i) const;
    uint16_t local_port() const;
    void pump();

private:
    struct Guest;
    uintptr_t sock_ = ~uintptr_t(0);
    int capacity_ = 3;
    int walkins_ = 0;
    unsigned reserved_ = 0;
    bool open_ = true;
    std::vector<std::unique_ptr<Guest>> guests_;
};

// Broadcast a discovery probe on the local network; returns the first host that
// is waiting for a player ("a.b.c.d"), or "" after timeout_ms.
std::string discover_lan_host(uint16_t port, int timeout_ms);

}  // namespace stv::net
