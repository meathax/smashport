#pragma once
// Online co-op, PLAN P10 (D9): rollback on D3 snapshots. Only the main machine
// is rolled back: the translated main program does not read the sound board, so
// the sound board is driven from confirmed frames only (their latch writes, at
// their times), which also makes "audio only from confirmed frames" hold.
//
// A frame is the MAME frame_done cycle: the machine runs to the next vblank, the
// frame's input ports are applied there (as record.lua / stv_l8_lockstep do), and
// the machine stops at the next instruction boundary. Both peers apply both
// players' inputs of frame f at vblank f, so their machines stay identical.
#include "stv/gsp/machine.hpp"

#include <array>
#include <cstdint>
#include <deque>
#include <functional>
#include <random>
#include <string>
#include <vector>

namespace stv::net {

using stv::gsp::u8;
using stv::gsp::u16;
using stv::gsp::u32;
using stv::gsp::u64;

// One player's controls for a frame: stick (bits 0..3 up/down/left/right),
// fire (bits 4..7), coin (bit 8), start (bit 9). Active high.
// Bits 10..15 encode fine aim; bits 16..23 and 24..31 carry signed movement X/Y.
// Low 32 bits: this peer's player (P1 host, P2 guest). High 32 bits: the peer's second local
// player in Widescreen (P3 on the host, P4 on the guest; stv::gsp::ExtraPlayer::input layout).
using PlayerInput = u64;
inline constexpr u32 primary_input(PlayerInput v) { return u32(v); }
inline constexpr u32 extra_input(PlayerInput v) { return u32(v >> 32); }
inline constexpr PlayerInput make_input(u32 primary, u32 extra = 0) { return PlayerInput(primary) | (PlayerInput(extra) << 32); }

// Port values for a frame from both players (Y-unit IN0/IN1, active low).
void apply_inputs(stv::gsp::Machine& m, PlayerInput p1, PlayerInput p2);

// A star session's per-PC inputs (index = player - 1) as the two machine words above.
// Two PCs: unchanged. Three or four PCs (Widescreen): each PC plays one seat, PC k
// player k; with three PCs the host's second local player takes the free P4 seat.
void compose_inputs(int players, const PlayerInput* per_pc, PlayerInput& p1, PlayerInput& p2);

// Per-frame controls of each player from a record.lua-style input file
// ("frame :IN0|:IN1 hexmask 0|1" lines), for frames [0, frames).
bool load_scripted_inputs(const std::string& path, u32 frames, std::vector<PlayerInput>& p1, std::vector<PlayerInput>& p2);

// Steps a Machine one frame at a time (main program only).
class FrameRunner {
public:
    explicit FrameRunner(stv::gsp::Machine& m);
    void start();                                  // from reset
    void begin_session() { frame_ = 0; } // current machine becomes the new connection epoch
    void step(PlayerInput p1, PlayerInput p2, u8 drops = 0);
    u32 pc() const { return pc_; }
    u32 frame() const { return frame_; }           // frames stepped so far
    void save(std::vector<u8>& out) const;         // snapshot without the program image
    bool load(const std::vector<u8>& in, u32 frame);   // frame: frames stepped at that snapshot
    u32 ram_hash() const;                          // FNV-1a of main RAM (desync checks)
    // latch writes of the last step (bit address, data) for the sound board
    const std::vector<std::pair<u64, u16>>& sound_writes() const { return sound_; }
    std::function<void()> before_step;             // optional host presentation hook before each stepped frame

private:
    stv::gsp::Machine& m_;
    u32 pc_ = 0, frame_ = 0;
    bool at_vblank_ = false;
    PlayerInput next_p1_ = 0, next_p2_ = 0;
    std::vector<std::pair<u64, u16>> sound_;
};

// Unreliable datagram link. send() may lose, delay or reorder; poll() returns
// the datagrams that have arrived.
struct Transport {
    virtual ~Transport() = default;
    virtual void send(const std::vector<u8>& datagram) = 0;
    virtual std::vector<std::vector<u8>> poll() = 0;
};

// In-process pair of transports with simulated latency, jitter and loss, measured
// in "ticks" (one tick per frame advanced by the test driver).
class LoopbackLink {
public:
    struct Conditions { int latency_ticks = 0; int jitter_ticks = 0; double loss = 0.0; u64 outage_from = 0, outage_to = 0; };
    LoopbackLink(Conditions c, u32 seed);
    Transport& end(int i) { return i ? static_cast<Transport&>(b_) : a_; }
    void tick() { ++now_; }

private:
    struct End : Transport {
        LoopbackLink* link;
        int side;
        void send(const std::vector<u8>& d) override;
        std::vector<std::vector<u8>> poll() override;
    };
    struct InFlight { u64 due; std::vector<u8> data; };
    Conditions c_;
    std::mt19937 rng_;
    u64 now_ = 0;
    std::deque<InFlight> q_[2];   // q_[i]: datagrams on their way to end i
    End a_, b_;
};

// Rollback session for one peer. Two PCs: local_player is 1 or 2 and the link joins them.
// Three or four PCs: a host-authoritative star. The host (player 1) links to every guest
// and relays each guest's inputs, pause and resync state to the others; a guest links
// only to the host. Two-PC sessions keep their original 'I' datagrams byte for byte;
// star sessions use 'N' datagrams (per-player input blocks and holdings).
class RollbackSession {
public:
    struct Stats { u64 rollbacks = 0, resimulated = 0, stalls = 0, desyncs = 0, hashes_checked = 0, resyncs = 0, time_sync_waits = 0; };
    static constexpr int kMaxPlayers = 4;
    static constexpr int kWindow = 20;     // frames the local side may run ahead of confirmed input
    static constexpr int kHashEvery = 30;  // confirmed-frame RAM hash exchange period
    // Time sync: when this side runs this many frames further ahead of the
    // other than the other runs ahead of it, tick() holds one frame (at most
    // once per kSyncSpacing ticks) so both clocks meet in the middle and
    // rollbacks stay as short as the link allows.
    static constexpr int kSyncLead = 2, kSyncSpacing = 6;
    // Live host: a guest's missing controls become neutral this many frames behind the host
    // clock. Raised from the minimum for a guest whose link is measurably slower. The maximum
    // stays well under kWindow, where the guests themselves stall.
    static constexpr u32 kSealMin = 8, kSealMax = 14;
    static constexpr u32 kRepairIdle = 550, kRepairLimit = 2475;   // host pumps: 10 s and 45 s
    int frame_advantage() const;            // (local lead - peer lead) / 2, in frames

    RollbackSession(FrameRunner& runner, Transport& link, int local_player);
    // links: the host's guests in seat order (links[i] plays player i + 2), or a guest's host.
    RollbackSession(FrameRunner& runner, const std::vector<Transport*>& links, int local_player, int players);
    // Live rooms retain a four-channel clock even with empty seats. A guest
    // starts at the confirmed snapshot boundary and receives the missing tail.
    void open_live(u64 cookie = 0, u32 epoch = 0);
    void attach(int seat, Transport& link, u32 base, u64 cookie);
    void detach(int seat);
    bool catching_up() const;
    u32 epoch() const { return epoch_; }
    u8 live_layout() const;
    void reserve_pads(unsigned mask) { pad_mask_ = mask; }
    u8 dropped(u32 frame) const;
    int players() const { return players_; }
    int local_player() const { return local_; }
    // Advance one frame with this frame's local input, if within the window.
    // Returns false (a stall) when the remote side is too far behind.
    bool advance(PlayerInput local);
    bool tick(PlayerInput local); // publish sampled input before simulation and service the link
    void pump();                            // send and receive; roll back on corrected input
    u32 frame() const { return runner_.frame(); }
    u32 confirmed() const { return confirmed_; }   // every frame below this has every input final
    // final machine words of a confirmed frame (f < confirmed()), see compose_inputs
    void confirmed_inputs(u32 f, PlayerInput& p1, PlayerInput& p2) const;
    PlayerInput confirmed_input(int player, u32 f) const { return st_[std::size_t(player - 1)].in[f]; }
    // Checkpoint resync after a desync: player 1 (the host) is authoritative. Both sides
    // hold; once the host has confirmed every frame the client has, it sends its
    // snapshot at its confirmed frame B (1 KB chunks, resent from the client's
    // acknowledged offset) and the client loads it and resimulates from B.
    bool resyncing() const { return resync_wait_ || tx_pending_ || tx_active_; }
    // coordinated pause: while either side is paused, neither advances
    void set_paused(bool p) { paused_local_ = p; }
    bool paused_by_peer() const;
    u64 last_receive_tick() const;                       // pump() count at the last datagram from the stalest peer
    int peer_count() const { return int(peers_.size()); }
    int peer_player(int i) const { return peers_[std::size_t(i)].player; }
    u64 peer_last_receive(int i) const { return peers_[std::size_t(i)].last_rx; }
    u32 peer_confirmed(int i) const { return peers_[std::size_t(i)].ack; }   // as the peer last reported
    bool repair_stalled(int i) const;                    // live host: guest i holds up a resync
    u64 pumps() const { return pumps_; }
    const Stats& stats() const { return stats_; }
    // called once per frame as it becomes confirmed (frame index, RAM hash after it)
    std::function<void(u32, u32)> on_confirmed;
    std::function<void(u32, u32, u32)> on_desync;   // frame, local hash, remote hash
    std::function<void(u32)> after_step;            // test hook: after frame f is (re)simulated
    // client: the host's state before frame B was loaded (B, snapshot without program)
    std::function<void(u32, const std::vector<u8>&)> on_resync;

private:
    static constexpr u32 kNone = ~0u;
    static constexpr u32 kAckBytes = 128; // 1024 chunks following the contiguous prefix
    // Absolute frame numbers on the wire, storage only from the snapshot.
    // A new guest must not allocate all the history before its arrival.
    template<class T> struct History {
        u32 base = 0;
        std::vector<T> values;
        std::size_t end_frame() const { return base + values.size(); }
        void resize(std::size_t end) { values.resize(end - base); }
        T& operator[](u32 frame) { return values[frame-base]; }
        const T& operator[](u32 frame) const { return values[frame-base]; }
    };
    struct Stream {
        History<PlayerInput> in, used;
        History<u8> known;
        u32 contiguous = 0;                // every input below this is known
    };
    struct Peer {                          // one link (a guest's host, or one of the host's guests)
        u64 cookie = 0;
        u32 base = 0;
        Transport* link = nullptr;
        int player = 0;
        u32 ack = 0;                       // the peer's confirmed frame
        std::array<u32, kMaxPlayers> held{};   // each player's inputs the peer holds, contiguous
        u64 sequence = 0, last_rx = 0;
        u8 paused = 0;                     // players the peer reports paused (bit player - 1)
        bool holding = false, lead_known = false;
        int lead = 0;
        double smoothed_gap = 0;
        u32 grace = kSealMin;              // live host: seal_late() limit for this guest
        u64 grace_since = 0;
        u32 repaired = 0;                  // host: most snapshot bytes reported held in this epoch
        u64 progress = 0;
        u32 frame = 0, epoch = 0, rx_epoch = 0, rx_have = 0;
        std::array<u8, kAckBytes> chunks{};
        std::vector<u64> retry_at;         // host resync: per-chunk retry tick
        std::vector<std::pair<u32, u32>> hashes;   // exchanged hashes not yet compared
        std::vector<u8> checked;
    };
    PlayerInput input_for(int player, u32 f) const;
    void composed(u32 f, PlayerInput& p1, PlayerInput& p2) const;
    bool remote_unknown(u32 f) const;
    void predict(u32 f);
    void seal_missing(u32 end, int only = 0);
    void seal_late(u32& redo);
    void begin_repair();
    void compose_live(u32 f, const PlayerInput* in, PlayerInput& p1, PlayerInput& p2) const;
    void grow(std::size_t n);
    void learn(int player, u32 g, PlayerInput v, u32& redo);
    bool resimulate_from(u32 f);
    bool advance_frame(PlayerInput local, bool publish_input);
    void send_state(u32 input_end);
    void send_pair(Peer& p, u32 input_end);
    void send_star(Peer& p, u32 input_end);
    void exchange_inputs(u32 input_end);
    void receive_input(Peer& p, const std::vector<u8>& d, u8 type, u32& redo);
    void receive_snapshot_chunk(const std::vector<u8>& d);
    void finish_pump();
    void desync_seen(u32 f, u32 remote_hash);
    void host_resync_step();
    void client_apply_resync();
    u8 paused_mask_for(const Peer* to) const;

    FrameRunner& runner_;
    bool live_ = false;
    unsigned pad_mask_ = 0;
    bool host_p4_ = false;
    u8 pending_drops_ = 0;
    History<u8> layouts_;  // high nibble occupied PCs, bit 0 host drives P4, bits 1-3 departures
    History<PlayerInput> samples_;
    int local_, players_;
    std::vector<Peer> peers_;
    std::array<Stream, kMaxPlayers> st_;
    std::vector<std::vector<u8>> states_;   // snapshot before a predicted frame, indexed modulo kRing
    std::vector<u8> input_packet_;
    History<u32> hashes_;               // RAM hash after frame f, for confirmed frames
    u32 confirmed_ = 0;
    u64 pumps_ = 0;
    bool paused_local_ = false;
    u64 last_sync_wait_ = 0;
    // checkpoint resync; each resync has an epoch number chosen by the host
    u32 resync_floor_ = 0;                   // frames below this come from the host's state
    bool resync_wait_ = false;               // guest: holding until the host's state is loaded
    bool tx_pending_ = false, tx_active_ = false;   // host: resync wanted / snapshot being sent
    u32 epoch_ = 0;                          // host: current epoch; guest: last epoch loaded
    u32 tx_base_ = kNone;
    u64 repair_since_ = 0;
    std::vector<u8> tx_blob_;
    u32 rx_epoch_ = 0, rx_base_ = kNone, rx_have_ = 0;
    std::vector<u8> rx_blob_;
    std::vector<u8> rx_chunks_;             // complete out-of-order snapshot chunks
    Stats stats_;
};

}  // namespace stv::net
