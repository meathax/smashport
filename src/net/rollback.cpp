// Online co-op rollback (PLAN P10, D9). See include/stv/net/rollback.hpp.
#include "stv/net/rollback.hpp"

#include "stv/gsp/ops.hpp"
#include "stv/host/drop_player.hpp"

#include <algorithm>
#include <stdexcept>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>

namespace stv::net {

using stv::gsp::Machine;

void apply_inputs(Machine& m, PlayerInput p1x, PlayerInput p2x) {
    const u32 p1 = primary_input(p1x), p2 = primary_input(p2x);
    const u16 in0 = u16((p1 & 0xff) | ((p2 & 0xff) << 8));
    u16 in1 = 0;
    if (p1 & 0x100) in1 |= 0x0001;   // coin 1
    if (p2 & 0x100) in1 |= 0x0002;   // coin 2
    if (p1 & 0x200) in1 |= 0x0004;   // start 1
    if (p2 & 0x200) in1 |= 0x0020;   // start 2
    if (m.enhanced) {
        m.move_inputs = {u16(p1>>16),u16(p2>>16)};
        m.aim_inputs = {u16(p1 & 0xfcf0),u16(p2 & 0xfcf0)};
        // Players 3/4 (the peers' second players): their coins drop into the retail coin 1/2
        // slots, the shared credit pool; the rest is theirs (src/gsp/extra_players.cpp).
        const u32 p3 = extra_input(p1x), p4 = extra_input(p2x);
        if (p3 & 0x100) in1 |= 0x0001;
        if (p4 & 0x100) in1 |= 0x0002;
        stv::gsp::extra_players_apply_input(m, p3, p4);
    } else {
        m.move_inputs = {};
        m.aim_inputs = {};
    }
    m.ports[0] = u16(~in0);
    m.ports[1] = u16(~in1);
}

void compose_inputs(int players, const PlayerInput* in, PlayerInput& p1, PlayerInput& p2) {
    if (players <= 2) { p1 = in[0]; p2 = in[1]; return; }
    p1 = make_input(primary_input(in[0]), primary_input(in[2]));
    p2 = make_input(primary_input(in[1]), players >= 4 ? primary_input(in[3]) : extra_input(in[0]));
}

bool load_scripted_inputs(const std::string& path, u32 frames, std::vector<PlayerInput>& p1, std::vector<PlayerInput>& p2) {
    std::ifstream in(path);
    if (!in) return false;
    struct Ev { u32 f; int port; u16 mask; int v; };
    std::vector<Ev> ev;
    std::string line;
    while (std::getline(in, line)) {
        std::istringstream s(line);
        u32 f;
        std::string tag, mask;
        int v;
        if (!(s >> f >> tag >> mask >> v)) continue;
        ev.push_back({f, tag == ":IN0" ? 0 : 1, u16(std::stoul(mask, nullptr, 16)), v});
    }
    p1.clear(), p2.clear();
    u16 in0 = 0, in1 = 0;   // active high
    std::size_t k = 0;
    for (u32 f = 0; f < frames; ++f) {
        for (; k < ev.size() && ev[k].f == f; ++k) {
            u16& p = ev[k].port ? in1 : in0;
            p = ev[k].v ? u16(p | ev[k].mask) : u16(p & ~ev[k].mask);
        }
        p1.push_back(PlayerInput((in0 & 0xff) | (in1 & 0x1 ? 0x100 : 0) | (in1 & 0x4 ? 0x200 : 0)));
        p2.push_back(PlayerInput((in0 >> 8) | (in1 & 0x2 ? 0x100 : 0) | (in1 & 0x20 ? 0x200 : 0)));
    }
    return true;
}

FrameRunner::FrameRunner(Machine& m) : m_(m) {
    m_.on_vblank = [this] {
        apply_inputs(m_, next_p1_, next_p2_);
        at_vblank_ = true;
        m_.run_until_cycle = m_.c.cyc;   // l8_run returns at the next instruction boundary
        m_.recompute_next_event();
    };
    m_.on_sound_write = [this](u32, u16 d) { sound_.push_back({m_.now_ps(), d}); };
}

void FrameRunner::start() {
    m_.reset();
    pc_ = m_.reset_vector();
    frame_ = 0;
}

void FrameRunner::step(PlayerInput p1, PlayerInput p2, u8 drops) {
    for (int p = 1; p < 4; ++p) if (drops & (1u << p)) stv::host::drop_player(m_, p);
    if (before_step) before_step();
    next_p1_ = p1, next_p2_ = p2;
    at_vblank_ = false;
    sound_.clear();
    while (!at_vblank_ && !m_.stop) pc_ = stv::gsp::l8_run(m_, pc_, m_.c.cyc + 1000000);
    ++frame_;
}

void FrameRunner::save(std::vector<u8>& out) const { m_.save_state(out, pc_, false); }

bool FrameRunner::load(const std::vector<u8>& in, u32 frame) {
    // Network/rollback snapshots never replace verified local program or graphics.
    if (in.size() < 13 || in[12] != 0 || !m_.load_state(in, pc_)) return false;
    frame_ = frame;
    return true;
}

u32 FrameRunner::ram_hash() const {
    u32 h = 2166136261u;
    for (u16 w : m_.ram) h = (h ^ w) * 16777619u;
    return h;
}

LoopbackLink::LoopbackLink(Conditions c, u32 seed) : c_(c), rng_(seed) {
    a_.link = this, a_.side = 0;
    b_.link = this, b_.side = 1;
}

void LoopbackLink::End::send(const std::vector<u8>& d) {
    LoopbackLink& l = *link;
    if (std::uniform_real_distribution<double>(0, 1)(l.rng_) < l.c_.loss) return;
    if (l.now_ >= l.c_.outage_from && l.now_ < l.c_.outage_to) return;   // link down
    const int jitter = l.c_.jitter_ticks ? std::uniform_int_distribution<int>(-l.c_.jitter_ticks, l.c_.jitter_ticks)(l.rng_) : 0;
    const u64 due = l.now_ + u64(std::max(0, l.c_.latency_ticks + jitter));
    l.q_[1 - side].push_back({due, d});   // jitter can reorder: poll() takes whatever is due
}

std::vector<std::vector<u8>> LoopbackLink::End::poll() {
    std::vector<std::vector<u8>> out;
    auto& q = link->q_[side];
    for (auto it = q.begin(); it != q.end();) {
        if (it->due <= link->now_) {
            out.push_back(std::move(it->data));
            it = q.erase(it);
        } else {
            ++it;
        }
    }
    return out;
}

namespace {
constexpr int kRing = RollbackSession::kWindow + 4;
constexpr u32 kChunk = 1024;
constexpr u32 kChunksPerPump = 32;
constexpr u16 kStarBlock = 48;   // inputs per player block of a star datagram (3 blocks fit one MTU)
// Four 64-bit streams plus one layout byte per frame. Leave room for the
// full hash trailer and Epic's 32-byte live envelope inside 1170 bytes.
constexpr u16 kLiveBlock = 30;
template <class T> void put(std::vector<u8>& b, T v) { const u8* p = reinterpret_cast<const u8*>(&v); b.insert(b.end(), p, p + sizeof v); }
template <class T> bool get(const std::vector<u8>& b, std::size_t& at, T& v) {
    if (at + sizeof v > b.size()) return false;
    std::memcpy(&v, b.data() + at, sizeof v);
    at += sizeof v;
    return true;
}
}  // namespace

RollbackSession::RollbackSession(FrameRunner& runner, Transport& link, int local_player)
    : RollbackSession(runner, std::vector<Transport*>{&link}, local_player, 2) {}

RollbackSession::RollbackSession(FrameRunner& runner, const std::vector<Transport*>& links, int local_player, int players)
    : runner_(runner), local_(local_player), players_(std::clamp(players, 2, kMaxPlayers)), states_(kRing) {
    if (local_ < 1 || local_ > players_) throw std::invalid_argument("rollback: local player outside the session");
    const std::size_t want = local_ == 1 ? std::size_t(players_ - 1) : 1;
    if (links.size() != want && !(players_ == 4 && local_ == 1 && links.empty()))
        throw std::invalid_argument("rollback: the host links to every guest, a guest to the host");
    for (std::size_t i = 0; i < links.size(); ++i) {
        Peer p;
        p.link = links[i];
        p.player = local_ == 1 ? int(i) + 2 : 1;
        peers_.push_back(std::move(p));
    }
}

void RollbackSession::open_live(u64 cookie, u32 epoch) {
    if (players_ != 4 || (local_ == 1 ? !peers_.empty() : !cookie))
        throw std::invalid_argument("rollback: invalid live seat");
    live_ = true;
    epoch_ = epoch;
    confirmed_ = resync_floor_ = runner_.frame();
    hashes_.base = layouts_.base = samples_.base = confirmed_;
    for (auto& s : st_) s.in.base = s.used.base = s.known.base = s.contiguous = confirmed_;
    if (local_ != 1) {
        auto& p = peers_.front();
        p.cookie = cookie;
        p.base = p.ack = p.frame = confirmed_;
        p.held.fill(confirmed_);
    }
}

void RollbackSession::attach(int seat, Transport& link, u32 base, u64 cookie) {
    if (!live_ || local_ != 1 || seat < 2 || seat > 4 || !cookie || base > confirmed_ ||
        (live_layout() & (1u << (seat-1))) || resyncing())
        throw std::invalid_argument("rollback: invalid live attachment");
    Peer p;
    p.link = &link; p.player = seat; p.cookie = cookie;
    p.base = p.ack = p.frame = base; p.held.fill(base);
    p.last_rx = pumps_;
    peers_.push_back(std::move(p));
    if (seat == 3 && !(pad_mask_ & 8)) host_p4_ = true;
}

void RollbackSession::detach(int seat) {
    if (!live_ || local_ != 1 || seat < 2 || seat > 4) return;
    const auto it = std::find_if(peers_.begin(), peers_.end(), [=](const Peer& p) { return p.player == seat; });
    if (it == peers_.end()) return;
    peers_.erase(it);
    const u32 f = runner_.frame();
    auto& s = st_[std::size_t(seat-1)];
    // Only simulated frames have been relayed. Discard any future samples
    // belonging to the old endpoint before a replacement can claim the seat.
    std::fill(s.known.values.begin() + (f - s.known.base), s.known.values.end(), u8(0));
    s.contiguous = std::min(s.contiguous, f);
    seal_missing(f, seat);
    pending_drops_ |= u8(1u << (seat-1));
    if (seat == 2 && !host_p4_ && !(live_layout() & 8)) {
        pending_drops_ |= 8;
        if (live_layout() & 4) host_p4_ = true;
    }
    if (seat == 3 && !(pad_mask_ & 8)) host_p4_ = false;
}

bool RollbackSession::catching_up() const {
    return live_ && local_ != 1 && (!peers_[0].sequence || runner_.frame() < peers_[0].frame);
}

u8 RollbackSession::live_layout() const {
    if (!live_) return 0;
    if (local_ != 1) {
        const auto n = st_[0].contiguous;
        return n > layouts_.base ? u8((layouts_[n-1] >> 4) | ((layouts_[n-1] & 1) << 4)) : 0;
    }
    u8 mask = 1;
    for (const auto& p : peers_) mask |= u8(1u << (p.player-1));
    return u8(mask | (host_p4_ ? 16 : 0));
}

u8 RollbackSession::dropped(u32 f) const {
    return live_ && f >= layouts_.base && f < layouts_.end_frame() ? u8(layouts_[f] & 14) : u8(0);
}

void RollbackSession::compose_live(u32 f, const PlayerInput* in, PlayerInput& p1, PlayerInput& p2) const {
    if (!live_) { compose_inputs(players_, in, p1, p2); return; }
    const unsigned seats = layouts_[f] >> 4;
    const bool host4 = (layouts_[f] & 1) != 0;
    p1 = make_input(primary_input(in[0]), seats & 4 ? primary_input(in[2]) : host4 ? 0 : extra_input(in[0]));
    p2 = make_input(seats & 2 ? primary_input(in[1]) : 0,
                    seats & 8 ? primary_input(in[3]) : host4 ? extra_input(in[0]) :
                    seats & 2 ? extra_input(in[1]) : 0);
}

// How far behind the host clock a guest's controls may arrive before they are finalized as
// neutral. A guest's input for frame f reaches the host about a round trip after the host ran
// f, so the limit follows the lateness measured on that guest's link.
void RollbackSession::seal_late(u32& redo) {
    const u32 f = runner_.frame();
    std::array<u32, kMaxPlayers + 1> grace;
    grace.fill(kSealMin);
    for (const auto& p : peers_) grace[std::size_t(p.player)] = p.grace;
    for (int k = 2; k <= kMaxPlayers; ++k) {
        const u32 g = grace[std::size_t(k)];
        auto& s = st_[std::size_t(k - 1)];
        while (s.contiguous + g < f) learn(k, s.contiguous, 0, redo);
    }
}

void RollbackSession::seal_missing(u32 end, int only) {
    u32 redo = kNone;
    for (int k = 2; k <= 4; ++k) {
        if (only && k != only) continue;
        auto& s = st_[std::size_t(k-1)];
        while (s.contiguous < end) learn(k, s.contiguous, 0, redo);
    }
    if (redo != kNone && !resimulate_from(redo)) throw std::runtime_error("rollback: lost seat snapshot");
}

void RollbackSession::grow(std::size_t n) {
    if (hashes_.end_frame() >= n) return;
    for (int k = 0; k < players_; ++k) {
        auto& s = st_[std::size_t(k)];
        s.in.resize(n), s.used.resize(n), s.known.resize(n);
    }
    hashes_.resize(n);
    if (live_) { layouts_.resize(n); samples_.resize(n); }
}

PlayerInput RollbackSession::input_for(int player, u32 f) const {
    const auto& s = st_[std::size_t(player - 1)];
    return player == local_ && !live_ ? s.in[f] : s.used[f];
}

void RollbackSession::composed(u32 f, PlayerInput& p1, PlayerInput& p2) const {
    std::array<PlayerInput, kMaxPlayers> in{};
    for (int k = 1; k <= players_; ++k) in[std::size_t(k - 1)] = input_for(k, f);
    compose_live(f, in.data(), p1, p2);
}

void RollbackSession::confirmed_inputs(u32 f, PlayerInput& p1, PlayerInput& p2) const {
    std::array<PlayerInput, kMaxPlayers> in{};
    for (int k = 0; k < players_; ++k) in[std::size_t(k)] = st_[std::size_t(k)].in[f];
    compose_live(f, in.data(), p1, p2);
}

bool RollbackSession::remote_unknown(u32 f) const {
    for (int k = 1; k <= players_; ++k)
        if ((live_ || k != local_) && !st_[std::size_t(k - 1)].known[f]) return true;
    return false;
}

// Predict each remote input of frame f: the latest one known.
void RollbackSession::predict(u32 f) {
    if (live_ && !st_[0].known[f]) layouts_[f] = f > layouts_.base ? u8(layouts_[f-1] & 0xf1) : 0;
    for (int k = 1; k <= players_; ++k) {
        if (k == local_) {
            if (live_) {
                auto& s = st_[std::size_t(k-1)];
                s.used[f] = s.known[f] ? s.in[f] : samples_[f];
            }
            continue;
        }
        auto& s = st_[std::size_t(k - 1)];
        if (s.known[f]) { s.used[f] = s.in[f]; continue; }
        // every input below contiguous is known: look past it only for out-of-order arrivals
        PlayerInput guess = s.contiguous > s.in.base ? s.in[s.contiguous - 1] : 0;
        for (u32 j = f; j > s.contiguous; --j)
            if (s.known[j - 1]) { guess = s.in[j - 1]; break; }
        s.used[f] = guess;
    }
}

bool RollbackSession::paused_by_peer() const {
    const u8 mine = u8(1u << (local_ - 1));
    for (const auto& p : peers_)
        if (p.paused & ~mine) return true;
    return false;
}

u64 RollbackSession::last_receive_tick() const {
    u64 oldest = ~u64(0);
    for (const auto& p : peers_) oldest = std::min(oldest, p.last_rx);
    return peers_.empty() ? 0 : oldest;
}

bool RollbackSession::advance(PlayerInput local) {
    return advance_frame(local, false);
}

int RollbackSession::frame_advantage() const {
    const int local_lead = int(runner_.frame()) - int(confirmed_);
    int best = 0;
    bool any = false;
    for (const auto& p : peers_) {
        if (!p.lead_known) continue;
        const int adv = (local_lead - p.lead) / 2;
        best = any ? std::max(best, adv) : adv;
        any = true;
    }
    return best;
}

bool RollbackSession::tick(PlayerInput local) {
    if (live_) {
        // A live room follows the host clock. Missing input gets a bounded
        // rollback interval and never puts the remaining PCs into lockstep.
        const u32 f = runner_.frame();
        if (local_ != 1 && (!peers_[0].sequence || f > peers_[0].frame + 3)) {
            pump();
            return false;
        }
        if (!advance_frame(local, true)) { pump(); return false; }
        finish_pump();
        return true;
    }
    // A late packet inflates the instantaneous lead even with identical clocks.
    // Require both a current lead and a persistent trend before skipping a tick.
    // Keep half-frame precision (the difference of the two leads is doubled).
    // A star host keeps time with its furthest-behind guest.
    bool wait = false;
    const int local_lead = int(runner_.frame()) - int(confirmed_);
    for (auto& p : peers_) {
        if (!p.lead_known || paused_local_ || paused_by_peer() || resyncing() || pumps_ - p.last_rx > kSyncSpacing) {
            p.smoothed_gap = 0;
            continue;
        }
        const int gap = local_lead - p.lead;
        p.smoothed_gap += (gap - p.smoothed_gap) * 0.25;
        if ((local_lead - p.lead) / 2 >= kSyncLead && p.smoothed_gap >= 2 * kSyncLead - 1) wait = true;
    }
    wait = wait && pumps_ >= last_sync_wait_ + kSyncSpacing;
    if (wait) last_sync_wait_ = pumps_, ++stats_.time_sync_waits;
    const bool advanced = !wait && advance_frame(local, true);
    if (!advanced) pump(); // keep acknowledgements flowing while held
    else finish_pump();
    return advanced;
}

bool RollbackSession::advance_frame(PlayerInput local, bool publish_input) {
    const u32 f = runner_.frame();
    // The host may have finalized neutral controls for frames a live guest has not run yet. It
    // sends the repair snapshot only when every guest has reached its confirmed frame, so the
    // guest runs that far before it holds.
    const bool finish = live_ && local_ != 1 && resync_wait_ && f < peers_[0].ack;
    if (paused_local_ || paused_by_peer() || (resyncing() && !finish)) return false;   // paused or resyncing: all hold
    if (f >= confirmed_ + kWindow) {
        ++stats_.stalls;
        return false;
    }
    grow(f + 1);
    auto& mine = st_[std::size_t(local_ - 1)];
    if (live_ && local_ != 1) {
        // The host echoes even our own input, since it may have finalized
        // neutral controls during an outage. Never revise confirmed audio.
        samples_[f] = local;
    } else {
        mine.in[f] = local, mine.known[f] = 1, mine.used[f] = local;
        mine.contiguous = std::max(mine.contiguous, f + 1);
        if (live_) {
            const auto seats = live_layout();
            layouts_[f] = u8((seats << 4) | (seats >> 4) | pending_drops_);
            pending_drops_ = 0;
            for (int k = 2; k <= 4; ++k)
                if (!(seats & (1u << (k-1)))) seal_missing(f + 1, k);
        }
    }
    // The input is final as soon as it is sampled. Put it on the wire before
    // taking the rollback snapshot, running the CPU, and hashing this frame.
    if (publish_input) {
        // Correct older predictions before simulating this committed frame.
        // Pause/hold changes apply to the next input, never retract a sent one.
        exchange_inputs(f + 1);
    }
    predict(f);
    // A correction can only start at an unknown input. A host repair uses
    // either the live state or the first unconfirmed (also unknown) input.
    if (remote_unknown(f)) runner_.save(states_[f % kRing]);
    PlayerInput p1, p2;
    composed(f, p1, p2);
    runner_.step(p1, p2, dropped(f));
    if (after_step) after_step(f);
    hashes_[f] = runner_.ram_hash();
    return true;
}

bool RollbackSession::resimulate_from(u32 g) {
    const u32 end = runner_.frame();
    if (!runner_.load(states_[g % kRing], g)) return false;
    ++stats_.rollbacks;
    for (u32 k = g; k < end; ++k) {
        predict(k);
        if (k != g && remote_unknown(k)) runner_.save(states_[k % kRing]);
        PlayerInput p1, p2;
        composed(k, p1, p2);
        runner_.step(p1, p2, dropped(k));
        if (after_step) after_step(k);
        hashes_[k] = runner_.ram_hash();
        ++stats_.resimulated;
    }
    return true;
}

// Players this side reports paused to a peer: its own player, and for a star host
// every other guest's (so each guest sees a pause anywhere in the session).
u8 RollbackSession::paused_mask_for(const Peer* to) const {
    u8 mask = paused_local_ ? u8(1u << (local_ - 1)) : u8(0);
    if (local_ == 1 && players_ > 2)
        for (const auto& p : peers_)
            if (&p != to) mask |= u8(p.paused & (1u << (p.player - 1)));
    return mask;
}

void RollbackSession::send_state(u32 input_end) {
    for (auto& p : peers_) {
        if (players_ == 2) send_pair(p, input_end);
        else send_star(p, input_end);
    }
}

// Two-PC datagram (unchanged wire format).
void RollbackSession::send_pair(Peer& p, u32 input_end) {
    auto& d = input_packet_;
    d.clear();
    d.reserve(512);
    const u32 f = runner_.frame();
    const auto& mine = st_[std::size_t(local_ - 1)];
    // from the first input the peer lacks (so it catches up after an outage), 64 at most
    const u32 first = std::min(p.held[std::size_t(local_ - 1)], input_end);
    const u16 n = u16(std::min<u32>(input_end - first, 64));
    put(d, u8('I'));
    put(d, first);
    put(d, n);
    for (u32 k = first; k < first + n; ++k) put(d, mine.in[k]);
    put(d, confirmed_);   // how much of the remote input stream we hold, contiguous
    // the last few confirmed-frame hashes on the exchange grid
    const u32 count = confirmed_ ? 1 + (confirmed_ - 1) / kHashEvery : 0;
    const u8 nh = u8(std::min(count, 4u));
    put(d, nh);
    for (u32 i = 0; i < nh; ++i) {
        const u32 g = (count - 1 - i) * kHashEvery;
        put(d, g); put(d, hashes_[g]);
    }
    put(d, u8(paused_local_ ? 1 : 0));   // coordinated pause
    // resync: holding, this side's frame, epoch (host: current, client: last loaded),
    // client: snapshot being received and bytes held in order
    put(d, u8(resyncing() ? 1 : 0));
    put(d, f);
    put(d, epoch_);
    put(d, rx_epoch_);
    put(d, rx_have_);
    put(d, pumps_); // frame numbers alone cannot order pause/resume while held
    if (resync_wait_ && rx_epoch_ > epoch_ && !rx_chunks_.empty()) {
        // Selective ACKs are only needed during a repair. Repeat them with
        // each heartbeat so losing one feedback packet costs no extra round trip.
        const auto start = d.size();
        d.resize(start + kAckBytes, 0);
        const u32 first_chunk = rx_have_ / kChunk;
        for (u32 i = 0; i < kAckBytes * 8 && first_chunk + i < rx_chunks_.size(); ++i)
            if (rx_chunks_[first_chunk + i]) d[start + i / 8] |= u8(1u << (i % 8));
    }
    p.link->send(d);
}

// Star datagram: 'N', blocks {player, first, n, inputs}, the holdings of every player,
// confirmed frame, hashes, paused players, then the same resync tail as 'I'.
// A guest sends its own inputs; the host sends its own and relays every other guest's.
void RollbackSession::send_star(Peer& p, u32 input_end) {
    auto& d = input_packet_;
    d.clear();
    d.reserve(1400);
    const u32 f = runner_.frame();
    put(d, u8(live_ ? 'D' : 'N'));
    if (live_) put(d, p.cookie);
    const auto count_at = d.size();
    put(d, u8(0));
    u8 blocks = 0;
    for (int k = 1; k <= players_; ++k) {
        if ((!live_ && k == p.player) || (local_ != 1 && k != local_)) continue;
        const auto& s = st_[std::size_t(k - 1)];
        const u32 end = k == local_ ? input_end : live_ ? std::min(input_end, s.contiguous) : s.contiguous;
        const u32 first = std::min(p.held[std::size_t(k - 1)], end);
        const u16 n = u16(std::min<u32>(end - first, live_ ? kLiveBlock : kStarBlock));
        put(d, u8(k));
        put(d, first);
        put(d, n);
        for (u32 j = first; j < first + n; ++j) {
            put(d, live_ && local_ != 1 ? samples_[j] : s.in[j]);
            if (live_ && k == 1) put(d, layouts_[j]);
        }
        ++blocks;
    }
    d[count_at] = blocks;
    put(d, u8(players_));
    for (int k = 0; k < players_; ++k)
        put(d, std::min(st_[std::size_t(k)].contiguous, live_ || k + 1 == local_ ? input_end : ~0u));
    put(d, confirmed_);
    const u32 count = confirmed_ ? 1 + (confirmed_ - 1) / kHashEvery : 0;
    const u32 skip = live_ ? (p.base + kHashEvery - 1) / kHashEvery : 0;
    const u8 nh = u8(std::min(count - std::min(count, skip), 4u));
    put(d, nh);
    for (u32 i = 0; i < nh; ++i) {
        const u32 g = (count - 1 - i) * kHashEvery;
        put(d, g); put(d, hashes_[g]);
    }
    put(d, paused_mask_for(&p));
    put(d, u8(resyncing() ? 1 : 0));
    put(d, f);
    put(d, epoch_);
    put(d, rx_epoch_);
    put(d, rx_have_);
    put(d, pumps_);
    if (resync_wait_ && rx_epoch_ > epoch_ && !rx_chunks_.empty()) {
        const auto start = d.size();
        d.resize(start + kAckBytes, 0);
        const u32 first_chunk = rx_have_ / kChunk;
        for (u32 i = 0; i < kAckBytes * 8 && first_chunk + i < rx_chunks_.size(); ++i)
            if (rx_chunks_[first_chunk + i]) d[start + i / 8] |= u8(1u << (i % 8));
    }
    p.link->send(d);
}

// A hash mismatch on any side starts a resync; the host is authoritative.
void RollbackSession::desync_seen(u32 f, u32 remote_hash) {
    ++stats_.desyncs;
    if (on_desync) on_desync(f, hashes_[f], remote_hash);
    if (local_ == 1) {
        if (!tx_pending_ && !tx_active_) begin_repair();
    } else {
        resync_wait_ = true;
    }
}

void RollbackSession::begin_repair() {
    tx_pending_ = true, ++epoch_, repair_since_ = pumps_;
    for (auto& p : peers_) p.repaired = 0, p.progress = pumps_;
}

// A repair holds the whole room. True once guest i has neither run nor received anything
// towards it for ten seconds, or has not finished it in forty-five: release that seat.
bool RollbackSession::repair_stalled(int i) const {
    const auto& p = peers_[std::size_t(i)];
    return live_ && local_ == 1 && (tx_pending_ || tx_active_) && p.epoch != epoch_ &&
           (pumps_ - p.progress > kRepairIdle || pumps_ - repair_since_ > kRepairLimit);
}

// Host: once every side holds and the host has confirmed every frame any side has
// simulated, send the snapshot before confirmed frame B to every guest.
void RollbackSession::host_resync_step() {
    if (tx_pending_ && !tx_active_) {
        u32 lowest = runner_.frame();
        for (const auto& p : peers_) {
            if (!p.holding || p.ack > confirmed_) return;
            lowest = std::min(lowest, p.frame);
        }
        if (confirmed_ != lowest) return;
        tx_base_ = confirmed_;
        if (tx_base_ == runner_.frame()) runner_.save(tx_blob_);
        else tx_blob_ = states_[tx_base_ % kRing];
        for (auto& p : peers_) p.retry_at.assign((tx_blob_.size() + kChunk - 1) / kChunk, 0);
        tx_active_ = true;
    }
    if (!tx_active_) return;
    bool all_loaded = true;
    for (const auto& p : peers_) all_loaded = all_loaded && p.epoch == epoch_;
    if (all_loaded) {   // every guest has loaded it
        tx_active_ = tx_pending_ = false;
        resync_floor_ = tx_base_;
        for (auto& p : peers_) p.hashes.clear(), p.retry_at.clear();
        tx_blob_.clear();
        ++stats_.resyncs;
        return;
    }
    const u32 total = u32(tx_blob_.size());
    std::vector<u8> d;
    for (auto& p : peers_) {
        if (p.epoch == epoch_) continue;
        const bool feedback = p.rx_epoch == epoch_ && p.rx_have < total && p.rx_have % kChunk == 0;
        const u32 first = feedback ? p.rx_have / kChunk : 0;
        u32 sent = 0;
        for (u32 i = 0; i < kAckBytes * 8 && first + i < p.retry_at.size() && sent < kChunksPerPump; ++i) {
            if (feedback && (p.chunks[i / 8] & (1u << (i % 8)))) continue;
            auto& retry = p.retry_at[first + i];
            if (pumps_ < retry) continue;
            // Allow about 365 ms for a round trip before retrying an unacked chunk.
            retry = pumps_ + 20;
            ++sent;
            const u32 offset = (first + i) * kChunk;
            const u32 len = std::min(kChunk, total - offset);
            d.clear();
            d.reserve(kChunk + 19);
            put(d, u8('S'));
            if (live_) put(d, p.cookie);
            put(d, epoch_);
            put(d, tx_base_);
            put(d, total);
            put(d, offset);
            put(d, u16(len));
            d.insert(d.end(), tx_blob_.begin() + offset, tx_blob_.begin() + offset + len);
            p.link->send(d);
        }
    }
}

// Guest: the whole snapshot is here; load it at B and resimulate to the current frame.
void RollbackSession::client_apply_resync() {
    const u32 b = rx_base_;
    states_[b % kRing].swap(rx_blob_);
    if (!resimulate_from(b)) {
        states_[b % kRing].swap(rx_blob_);
        rx_epoch_ = 0; rx_base_ = kNone; rx_have_ = 0;
        rx_blob_.clear(); rx_chunks_.clear();
        return;
    }
    rx_blob_.clear();
    rx_chunks_.clear();
    resync_floor_ = b;
    epoch_ = rx_epoch_;
    resync_wait_ = false;
    ++stats_.resyncs;
    if (on_resync) on_resync(b, states_[b % kRing]);
}

void RollbackSession::pump() {
    exchange_inputs(runner_.frame());
    finish_pump();
}

void RollbackSession::learn(int player, u32 g, PlayerInput v, u32& redo) {
    grow(g + 1);
    auto& s = st_[std::size_t(player - 1)];
    if (s.known[g]) return;
    s.known[g] = 1, s.in[g] = v;
    while (s.contiguous < s.known.end_frame() && s.known[s.contiguous]) ++s.contiguous;
    // frames below the resync floor came from the host's state: nothing to redo
    if (g < runner_.frame() && g >= resync_floor_ && s.used[g] != v) redo = std::min(redo, g);
}

void RollbackSession::receive_snapshot_chunk(const std::vector<u8>& d) {
    std::size_t at = 1;
    u64 cookie = 0;
    if (live_ && (local_ == 1 || !get(d, at, cookie) || cookie != peers_[0].cookie)) return;
    u32 ep = 0, base = 0, total = 0, off = 0;
    u16 len = 0;
    if (local_ == 1 || !get(d, at, ep) || !get(d, at, base) || !get(d, at, total) || !get(d, at, off) ||
        !get(d, at, len) || at + len != d.size() || ep <= epoch_ || ep < rx_epoch_ ||
        !total || total > (64u << 20) || off >= total || off % kChunk ||
        len != std::min(kChunk, total - off))
        return;
    // The host snapshots the minimum confirmed peer frame. Never skip
    // local simulation or replay inputs older than the retained window.
    if (base > runner_.frame() || runner_.frame() - base > kWindow || base < resync_floor_)
        return;
    if (ep != rx_epoch_) {
        rx_epoch_ = ep, rx_base_ = base, rx_blob_.assign(total, 0), rx_have_ = 0;
        rx_chunks_.assign((total + kChunk - 1) / kChunk, 0);
    } else if (base != rx_base_ || total != rx_blob_.size()) {
        return;   // a snapshot's extent and frame cannot change within its epoch
    }
    peers_.front().last_rx = pumps_;
    resync_wait_ = true;
    if (!rx_chunks_[off / kChunk]) {
        std::memcpy(rx_blob_.data() + off, d.data() + at, len);
        rx_chunks_[off / kChunk] = 1;
    }
    // Slide the selective ACK window past the contiguous prefix.
    while (rx_have_ < total && rx_chunks_[rx_have_ / kChunk])
        rx_have_ += std::min(kChunk, total - rx_have_);
}

void RollbackSession::exchange_inputs(u32 input_end) {
    ++pumps_;
    // A relay can include already queued guest inputs in this tick's packet.
    // Direct peers and guests still send immediately, before polling.
    const bool relay = local_ == 1 && players_ > 2;
    if (!relay) send_state(input_end);
    u32 redo = kNone;
    for (auto& p : peers_) {
        for (const auto& d : p.link->poll()) {
            if (d.empty()) continue;
            const u8 type = d[0];
            if (type == 'S') receive_snapshot_chunk(d);
            else if (type == (live_ ? 'D' : players_ == 2 ? 'I' : 'N')) receive_input(p, d, type, redo);
        }
    }
    // Give queued controls priority over neutral fallback. Combine corrections
    // into one replay and put the relay on the wire before doing that work.
    if (relay) {
        if (live_) seal_late(redo);
        send_state(input_end);
    }
    if (redo != kNone && !resimulate_from(redo))
        throw std::runtime_error("rollback: invalid local snapshot");
}

void RollbackSession::receive_input(Peer& p, const std::vector<u8>& d, u8 type, u32& redo) {
    std::size_t at = 1;
    u64 cookie = 0;
    if (live_ && (!get(d, at, cookie) || cookie != p.cookie)) return;
    const bool tail = live_ && local_ != 1;
    std::array<u8, 32> layouts{};
    // A peer stalls kWindow frames past the inputs it holds from this side, so
    // a genuine datagram never names a frame far beyond the local one. A corrupt
    // or hostile first frame must not index or grow the per-frame histories.
    const u64 horizon = u64(runner_.frame()) + u64(kWindow) * 4;
    struct Block { int player; u32 first; u16 n; std::array<PlayerInput, 64> in; };
    std::array<Block, kMaxPlayers> blocks;
    u8 nblocks = 0;
    std::array<u32, kMaxPlayers> held{};
    u32 ack = 0;
    if (type == 'I') {
        Block& b = blocks[0];
        b.player = p.player;
        if (!get(d, at, b.first) || !get(d, at, b.n)) return;
        if (b.n > 64 || u64(b.first) + b.n > horizon) return;
        // Parse the entire datagram before committing even one input. A
        // truncated first copy must not override a complete redundant copy.
        const auto input_bytes = b.n * sizeof(PlayerInput);
        if (d.size() - at < input_bytes) return;
        std::memcpy(b.in.data(), d.data() + at, input_bytes);
        at += input_bytes;
        nblocks = 1;
    } else {
        if (!get(d, at, nblocks) || nblocks > players_ - (tail ? 0 : 1)) return;
        for (u8 i = 0; i < nblocks; ++i) {
            Block& b = blocks[i];
            u8 who = 0;
            if (!get(d, at, who) || !get(d, at, b.first) || !get(d, at, b.n)) return;
            b.player = who;
            // a guest speaks only for itself; the host may relay any other seat
            if (who < 1 || who > players_ || (who == local_ && !tail) || (local_ == 1 && who != p.player)) return;
            for (u8 j = 0; j < i; ++j) if (blocks[j].player == who) return;
            if (b.n > kStarBlock || u64(b.first) + b.n > horizon) return;
            if (live_ && (b.n > 32 || b.first < p.base)) return;
            if (tail && who == 1) {
                for (u16 j = 0; j < b.n; ++j)
                    if (!get(d, at, b.in[j]) || !get(d, at, layouts[j]) || !(layouts[j] & 16)) return;
                continue;
            }
            const auto input_bytes = b.n * sizeof(PlayerInput);
            if (d.size() - at < input_bytes) return;
            std::memcpy(b.in.data(), d.data() + at, input_bytes);
            at += input_bytes;
        }
        u8 np = 0;
        if (!get(d, at, np) || np != players_) return;
        for (int k = 0; k < players_; ++k)
            if (!get(d, at, held[std::size_t(k)]) || (!tail && held[std::size_t(k)] > horizon)) return;
    }
    u8 nh = 0, pause = 0, hold = 0;
    if (!get(d, at, ack) || (!tail && ack > runner_.frame()) || !get(d, at, nh) || nh > 4) return;
    std::array<std::pair<u32, u32>, 4> hs;
    if (d.size() - at < nh * 8u + 18u) return;
    for (u8 i = 0; i < nh; ++i) {
        get(d, at, hs[i].first);
        get(d, at, hs[i].second);
    }
    u32 pf = 0, ep = 0, rxe = 0, rxh = 0;
    const u8 pause_limit = type == 'I' ? 1 : u8((1u << players_) - 1);
    if (!get(d, at, pause) || !get(d, at, hold) || !get(d, at, pf) || !get(d, at, ep) ||
        !get(d, at, rxe) || !get(d, at, rxh) || pause > pause_limit || hold > 1 || pf > horizon + (tail ? 8192u : 0u) ||
        ack > pf) return;
    for (u8 i = 0; i < nblocks; ++i)   // the sender's own inputs never run past its own frame
        if (blocks[i].player == p.player && u64(blocks[i].first) + blocks[i].n > u64(pf) + 1) return;
    u64 sequence = 0;
    const bool sequenced = get(d, at, sequence);
    if (live_ && (!sequenced || !sequence)) return;
    if (d.size() != at && !(sequenced && local_ == 1 && hold && rxe > ep && d.size() - at == kAckBytes))
        return;
    if (live_ && local_ == 1 && sequence > p.sequence) {
        // Lateness of the newest control in this datagram, plus jitter. A guest
        // still catching up from its join snapshot says nothing about its link. Raise the
        // limit at once; lower it one frame every two seconds of steadily earlier arrivals.
        const u32 late = runner_.frame() > pf ? runner_.frame() - pf : 0;
        const u32 want = std::clamp<u32>(late + 3, kSealMin, kSealMax);
        if (late < u32(kWindow) && want >= p.grace) p.grace = want, p.grace_since = pumps_;
        else if (late < u32(kWindow) && pumps_ - p.grace_since > 110) --p.grace, p.grace_since = pumps_;
    }
    p.last_rx = pumps_;
    p.ack = std::max(p.ack, ack);
    if (type == 'I') p.held[std::size_t(local_ - 1)] = std::max(p.held[std::size_t(local_ - 1)], ack);
    else
        for (int k = 0; k < players_; ++k) p.held[std::size_t(k)] = std::max(p.held[std::size_t(k)], held[std::size_t(k)]);
    for (u8 i = 0; i < nblocks; ++i)
        for (u32 k = 0; k < blocks[i].n; ++k) {
            const auto g = blocks[i].first + k;
            if (tail && blocks[i].player == 1) {
                grow(g+1);
                if (!st_[0].known[g]) {
                    if (g < runner_.frame() && layouts_[g] != layouts[k]) redo = std::min(redo, g);
                    layouts_[g] = layouts[k];
                }
            }
            learn(blocks[i].player, g, blocks[i].in[k], redo);
        }
    // Inputs are immutable, control fields are ordered even while paused.
    if (sequenced ? sequence <= p.sequence : p.sequence || pf < p.frame) return;
    p.sequence = sequence;
    p.paused = type == 'I' ? u8(pause ? 1u << (p.player - 1) : 0u) : pause;
    if (local_ == 1) p.paused &= live_ ? u8(0) : u8(1u << (p.player - 1));   // a guest pauses only for itself, and never a live room
    if (local_ == 1 && (pf > p.frame || (rxe == epoch_ && rxh > p.repaired))) {
        if (rxe == epoch_) p.repaired = std::max(p.repaired, rxh);
        p.progress = pumps_;
    }
    p.holding = hold != 0, p.frame = pf, p.epoch = ep;
    // The peer's lead over the inputs it holds.
    p.lead = int(pf) - int(ack), p.lead_known = true;
    if (local_ == 1) {
        p.rx_epoch = rxe, p.rx_have = rxh;
        p.chunks.fill(0);
        if (d.size() - at == kAckBytes && hold && rxe == epoch_)
            std::memcpy(p.chunks.data(), d.data() + at, kAckBytes);
        // the guest saw a desync (it holds without a resync under way)
        if (hold && !tx_pending_ && !tx_active_ && ep == epoch_) begin_repair();
        // its hashes count only once it runs on the host's latest snapshot
        if (ep != epoch_) nh = 0;
    } else if (hold && ep > epoch_) {
        resync_wait_ = true;   // the host started a resync
    }
    if (!resyncing()) {
        for (u8 i = 0; i < nh; ++i) {
            const auto& entry = hs[i];
            if (entry.first < resync_floor_ || entry.first < p.base) continue;
            // A peer's confirmed frames never run far past the local frame: a corrupt or
            // hostile frame number must not sit in the pending list for the whole session.
            if (u64(entry.first) > u64(runner_.frame()) + u64(kWindow) * 4 || p.hashes.size() >= 1024) continue;
            const auto index = entry.first - p.base;
            if (index < p.checked.size() && p.checked[index]) continue;
            const bool dup = std::any_of(p.hashes.begin(), p.hashes.end(),
                                         [&](const auto& existing) { return existing.first == entry.first; });
            if (!dup) p.hashes.push_back(entry);
        }
    }
}

void RollbackSession::finish_pump() {
    // confirmed: every input final for every frame below
    u32 c = confirmed_;
    u32 limit = runner_.frame();
    for (int k = 0; k < players_; ++k) limit = std::min(limit, st_[std::size_t(k)].contiguous);
    while (c < limit) {
        if (on_confirmed) on_confirmed(c, hashes_[c]);
        ++c;
    }
    confirmed_ = c;
    if (local_ == 1) host_resync_step();
    else if (resync_wait_ && rx_epoch_ > epoch_ && rx_have_ == rx_blob_.size()) client_apply_resync();
    if (resyncing()) return;
    // compare exchanged hashes for frames confirmed on both sides
    for (auto& p : peers_) {
        for (auto it = p.hashes.begin(); it != p.hashes.end();) {
            if (it->first < resync_floor_) { it = p.hashes.erase(it); continue; }
            if (it->first < confirmed_) {
                const auto index = it->first - p.base;
                if (p.checked.size() <= index) p.checked.resize(index + 1);
                if (p.checked[index]) { it = p.hashes.erase(it); continue; }
                p.checked[index] = 1;
                ++stats_.hashes_checked;
                const u32 remote_hash = it->second;
                const bool bad = hashes_[it->first] != remote_hash;
                const u32 g = it->first;
                it = p.hashes.erase(it);
                if (bad) {
                    desync_seen(g, remote_hash);
                    return;
                }
            } else {
                ++it;
            }
        }
    }
}

}  // namespace stv::net
