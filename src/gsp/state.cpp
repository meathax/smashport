// Machine state snapshot (PLAN D3): everything the translated program and the
// native platform services read, taken at an instruction boundary. Used by the
// development harness (--save-state / --load-state) and later by rollback (P10).
// Host hooks (std::function members, replay pointer) are not state.
#include "stv/gsp/machine.hpp"

#include <cstddef>
#include <cstring>
#include <type_traits>
#include <new>

namespace stv::gsp {

namespace {
constexpr char kMagic[8] = {'S', 'T', 'V', 'M', 'S', '0', '0', '3'};   // 003: original/native data images and latched scene width
// Optional enhanced trailer: weapon/power-up variant state (VariantState, version-checked).
constexpr char kVariantTag[4] = {'V', 'A', 'R', '1'};
// Optional enhanced trailer: Widescreen scoring owner (Machine::EnhancedScore, non-empty only).
constexpr char kSkillTag[4] = {'S', 'K', 'L', '1'};
// Optional enhanced trailer: Widescreen deployable turrets (TurretState, non-empty only).
constexpr char kTurretTag[4] = {'T', 'U', 'R', '1'};
// Optional enhanced trailer: Widescreen AI companions and the shared runtime P3/P4 bodies use (non-empty only).
constexpr char kCompanionTag[4] = {'C', 'M', 'P', '1'};
// Optional enhanced trailer: Widescreen combat wave director (CombatWaveState, non-empty only).
constexpr char kCombatWaveTag[4] = {'C', 'W', 'V', '1'};
// Widescreen difficulty above NORMAL (one byte). NORMAL writes nothing: its snapshots keep the previous layout.
constexpr char kDifficultyTag[4] = {'D', 'I', 'F', '1'};
// Optional enhanced trailer: Widescreen players 3 and 4 (ExtraPlayerState, non-empty only).
constexpr char kExtraPlayersTag[4] = {'X', 'P', 'L', '1'};
// Crowd timing has hysteresis. Death facing changes the display queue in RAM.
// Neither latch can be reconstructed from the current enemy/player positions.
constexpr char kLatchTag[4] = {'L', 'T', 'C', '1'};
template<class Writer> void write_latches(Writer& w, const Machine& m) {
    if (!m.crowd && !m.death_mirror[0] && !m.death_mirror[1]) return;
    w.raw(kLatchTag, sizeof kLatchTag);
    w.pod(m.crowd);
    w.pod(m.death_mirror);
}
template<class Reader> void read_latches(Reader& r, bool& crowd, std::array<u8,2>& facing) {
    if (!r.ok || r.b.size() - r.at < sizeof kLatchTag ||
        std::memcmp(r.b.data() + r.at, kLatchTag, sizeof kLatchTag)) return;
    r.at += sizeof kLatchTag;
    r.pod(crowd);
    r.pod(facing);
    if (facing[0] > 2 || facing[1] > 2) r.ok = false;
}
static_assert(std::is_trivially_copyable_v<VariantState>);
static_assert(std::is_trivially_copyable_v<TurretState>);
static_assert(std::is_trivially_copyable_v<CompanionState>);
static_assert(std::is_trivially_copyable_v<Machine::CombatWaveState>);
// No padding: an uninitialized gap would put stack bytes in a snapshot (and its hash).
static_assert(std::has_unique_object_representations_v<VariantState> && std::has_unique_object_representations_v<TurretState> &&
              std::has_unique_object_representations_v<CompanionState> && std::has_unique_object_representations_v<ExtraPlayerState> &&
              std::has_unique_object_representations_v<Machine::CombatWaveState>);
static_assert(sizeof(kExtraPlayersTag) + sizeof(ExtraPlayerState) != 24, "must not look like the legacy 24-byte tail");
bool valid_xplayers(const ExtraPlayerState& x) {
    for (const auto& p : x.p)
        if (p.joined > 1 || p.char_id >= kCompanionCharacterCount || p.outfit > 15 || p.played > 1 ||
            p.msg >= u8(ExtraMessage::Count) || p.body.aggro_guard >= 2 || p.body.state > u8(CompanionPhase::RoomClearExit) ||
            p.body_config.enabled > 1 || p.body_config.char_id >= kCompanionCharacterCount ||
            (p.body_config.enabled && p.body_config.style != kCompanionHumanStyle)) return false;
    for (const auto& k : x.marks)
        if (k.player >= kExtraPlayers || k.obj > object_slots) return false;
    return x.next_mark < ExtraPlayerState::kMarks && x.game <= 2 && x.team_seat <= 1 && x.any_joined <= 1 && x.bomb_by <= kExtraPlayers;
}

// CMP1 keeps its layout: the roster's slots 0..3 and the shared beams/lobs. Players 3/4's bodies
// (slots 4/5) ride in XPL1 (ExtraPlayer::body), so games without them keep their bytes.
struct CompanionStateV1 {
    CompanionSlotConfig config[kMaxCompanions]{};
    CompanionActor actors[kMaxCompanions]{};
    CompanionBeam beams[CompanionState::kMaxBeams]{};
    CompanionLob lobs[CompanionState::kMaxLobs]{};
    u16 active_circuit{0xffffu}, active_wave{0xffffu}, last_gamestate{0}, door_open_ticks{0};
    s16 prev_world_x{0}, prev_world_y{0};
    u8 room1_entered{0}, had_prev_room{0}, trans_door{0}, room_flags{0};
    u32 rng_state{0x434d5031u}, last_sfx_frame{0}, last_hurt_sfx_frame{0};
};
static_assert(std::is_trivially_copyable_v<CompanionStateV1>);
static_assert(sizeof(CompanionStateV1) + (kCompanionSlots - kMaxCompanions) * (sizeof(CompanionSlotConfig) + sizeof(CompanionActor)) ==
              sizeof(CompanionState), "CMP1 is CompanionState without the player 3/4 slots");
CompanionStateV1 legacy_companions(const CompanionState& c) {
    CompanionStateV1 v{};
    std::memcpy(v.config, c.config, sizeof v.config);
    std::memcpy(v.actors, c.actors, sizeof v.actors);
    std::memcpy(v.beams, c.beams, sizeof v.beams);
    std::memcpy(v.lobs, c.lobs, sizeof v.lobs);
    v.active_circuit = c.active_circuit; v.active_wave = c.active_wave; v.last_gamestate = c.last_gamestate;
    v.door_open_ticks = c.door_open_ticks; v.prev_world_x = c.prev_world_x; v.prev_world_y = c.prev_world_y;
    v.room1_entered = c.room1_entered; v.had_prev_room = c.had_prev_room; v.trans_door = c.trans_door;
    v.room_flags = c.room_flags; v.rng_state = c.rng_state; v.last_sfx_frame = c.last_sfx_frame;
    v.last_hurt_sfx_frame = c.last_hurt_sfx_frame;
    return v;
}
// Slots 0..3 and the shared state from CMP1; slots 4/5 cleared (restore_xplayer_bodies fills them).
void set_legacy_companions(CompanionState& c, const CompanionStateV1& v) {
    c = {};
    std::memcpy(c.config, v.config, sizeof v.config);
    std::memcpy(c.actors, v.actors, sizeof v.actors);
    std::memcpy(c.beams, v.beams, sizeof v.beams);
    std::memcpy(c.lobs, v.lobs, sizeof v.lobs);
    c.active_circuit = v.active_circuit; c.active_wave = v.active_wave; c.last_gamestate = v.last_gamestate;
    c.door_open_ticks = v.door_open_ticks; c.prev_world_x = v.prev_world_x; c.prev_world_y = v.prev_world_y;
    c.room1_entered = v.room1_entered; c.had_prev_room = v.had_prev_room; c.trans_door = v.trans_door;
    c.room_flags = v.room_flags; c.rng_state = v.rng_state; c.last_sfx_frame = v.last_sfx_frame;
    c.last_hurt_sfx_frame = v.last_hurt_sfx_frame;
}
bool legacy_companions_empty(const CompanionState& c) {
    for (int i = 0; i < kMaxCompanions; ++i)
        if (c.config[i].enabled || c.actors[i].state != u8(CompanionPhase::Inactive)) return false;
    for (const auto& b : c.beams) if (b.active) return false;
    for (const auto& l : c.lobs) if (l.active) return false;
    return true;
}
// CMP1 also carries the shared runtime scalars (room/wave tracking, RNG) that P3/P4's
// bodies depend on, so it is written whenever either part is in use.
bool companions_in_snapshot(const CompanionState& c) {
    if (!legacy_companions_empty(c)) return true;
    for (int i = kMaxCompanions; i < kCompanionSlots; ++i)
        if (c.config[i].enabled || c.actors[i].state != u8(CompanionPhase::Inactive)) return true;
    // The scalars outlive the bodies: the game after a player 3/4 game starts from this RNG
    // and room tracking. A game nobody joined never moves them, so its snapshots stay the same.
    const CompanionState fresh{};
    return c.active_circuit != fresh.active_circuit || c.active_wave != fresh.active_wave ||
           c.last_gamestate != fresh.last_gamestate || c.door_open_ticks != fresh.door_open_ticks ||
           c.prev_world_x != fresh.prev_world_x || c.prev_world_y != fresh.prev_world_y ||
           c.room1_entered != fresh.room1_entered || c.had_prev_room != fresh.had_prev_room ||
           c.trans_door != fresh.trans_door || c.room_flags != fresh.room_flags || c.rng_state != fresh.rng_state;
}
// The turret RNG runs on after the last turret is gone; without it a restored game aims and
// scatters the next turret differently from the one that was saved.
bool turrets_in_snapshot(const TurretState& t) {
    return !t.empty() || t.rng_state != TurretState{}.rng_state;
}
// XPL1 as written: the live players 3/4 plus their bodies.
ExtraPlayerState xplayers_out(const Machine& m) {
    ExtraPlayerState x = m.xplayers;
    for (int k = 0; k < kExtraPlayers; ++k) {
        x.p[k].body = m.companions.actors[extra_player_slot(k)];
        x.p[k].body_config = m.companions.config[extra_player_slot(k)];
    }
    return x;
}
void restore_xplayer_bodies(CompanionState& c, ExtraPlayerState& x) {
    for (int k = 0; k < kExtraPlayers; ++k) {
        auto& p = x.p[k];
        const int slot = extra_player_slot(k);
        c.actors[slot] = p.body;
        c.config[slot] = p.body_config;
        p.body = {};
        p.body_config = {};
    }
}

// Every index a snapshot carries into the variant runtime (a damaged file or a peer's bytes).
bool valid_variants(const VariantState& v) {
    if (v.version != VariantState::kVersion || v.spawn_count > v.spawn.size()) return false;
    for (const u8 owner : v.proc_owner) if (owner > 2) return false;
    for (u16 i = 0; i < v.spawn_count; ++i) if (v.spawn[i].owner > 2) return false;
    return true;
}
bool valid_turrets(const TurretState& ts) {
    for (const auto& t : ts.turrets) {
        if (t.active && (t.type >= kTurretTypeCount || t.owner >= 2)) return false;
    }
    return true;
}
bool valid_companions(const CompanionState& cs) {
    for (const auto& cfg : cs.config) {
        if (cfg.char_id >= kCompanionCharacterCount) return false;
    }
    for (const auto& a : cs.actors) {
        if (a.aggro_guard >= 2) return false;
    }
    for (const auto& b : cs.beams) {
        if (b.active && b.slot >= kCompanionSlots) return false;
    }
    for (const auto& l : cs.lobs) {
        if (l.active && (l.slot >= kCompanionSlots || l.char_id >= kCompanionCharacterCount || l.owner >= 2)) return false;
    }
    return true;
}

struct SizeCalc {
    std::size_t n = 0;
    void raw(const void*, std::size_t k) { n += k; }
    template <class T> void pod(const T&) { n += sizeof(T); }
    template <class T> void vec(const std::vector<T>& v) { n += sizeof(u64) + v.size() * sizeof(T); }
};
struct Out {
    u8* p;
    void raw(const void* src, std::size_t n) {
        if (n) { std::memcpy(p, src, n); p += n; }
    }
    template <class T> void pod(const T& v) { raw(&v, sizeof v); }
    template <class T> void vec(const std::vector<T>& v) { const u64 n = v.size(); pod(n); raw(v.data(), std::size_t(n) * sizeof(T)); }
};
struct In {
    const std::vector<u8>& b;
    std::size_t at = 0;
    bool ok = true;
    void raw(void* p, std::size_t n) {
        if (!ok || n > b.size() - at) { ok = false; return; }
        std::memcpy(p, b.data() + at, n);
        at += n;
    }
    template <class T> void pod(T& v) {
        if constexpr (std::is_same_v<T, bool>) {
            u8 value = 0;
            raw(&value, 1);
            if (value > 1) { ok = false; return; }
            v = value != 0;
        } else raw(&v, sizeof v);
    }
    template <class T> void vec(std::vector<T>& v) {
        u64 n = 0;
        pod(n);
        if (!ok || n > (b.size() - at) / sizeof(T)) { ok = false; return; }
        if (v.size() != std::size_t(n)) v.resize(std::size_t(n));
        raw(v.data(), std::size_t(n) * sizeof(T));
    }
};
struct CheckIn {
    const std::vector<u8>& b;
    std::size_t at = 0;
    bool ok = true;
    void skip(std::size_t n) {
        if (!ok || n > b.size() - at) { ok = false; return; }
        at += n;
    }
    template <class T> void pod(T& v) {
        if constexpr (std::is_same_v<T, bool>) {
            u8 value = 0;
            if (!ok || 1 > b.size() - at) { ok = false; return; }
            value = b[at++];
            if (value > 1) { ok = false; return; }
            v = value != 0;
        } else {
            if (!ok || sizeof(T) > b.size() - at) { ok = false; return; }
            std::memcpy(&v, b.data() + at, sizeof(T));
            at += sizeof(T);
        }
    }
    template <class T> bool vec_expect(std::size_t expected) {
        u64 n = 0;
        pod(n);
        if (!ok || n != expected || n > (b.size() - at) / sizeof(T)) { ok = false; return false; }
        at += std::size_t(n) * sizeof(T);
        return true;
    }
};

void copy_scalars(Machine& dst, const Machine& src) {
    dst.c = src.c;
    dst.vram_w = src.vram_w; dst.vis_extra = src.vis_extra; dst.frame_vis_extra = src.frame_vis_extra;
    dst.io = src.io; dst.dma = src.dma; dst.cmos_page = src.cmos_page;
    dst.videobank_select = src.videobank_select; dst.autoerase_enable = src.autoerase_enable; dst.ports = src.ports;
    dst.convsp = src.convsp; dst.convdp = src.convdp; dst.pixelshift = src.pixelshift; dst.gfxcycles = src.gfxcycles;
    dst.vblank_start_ps = src.vblank_start_ps; dst.scan_next_ps = src.scan_next_ps; dst.scan_param = src.scan_param;
    dst.dma_done_ps = src.dma_done_ps; dst.vblank_next_ps = src.vblank_next_ps;
    dst.vblank_end_ps = src.vblank_end_ps; dst.next_event_cycle = src.next_event_cycle;
    dst.frame_number = src.frame_number; dst.stop = src.stop; dst.enhanced = src.enhanced;
    dst.big_field_quirks = src.big_field_quirks; dst.external_timers = src.external_timers;
    dst.check_requested = src.check_requested;
}

template <class S, class M> void fields(S& s, M& m, bool with_prog) {
    s.pod(m.c);
    s.vec(m.ram); s.vec(m.palette); s.vec(m.pens); s.vec(m.cmos); s.vec(m.vram); s.vec(m.frame);
    // Program, native tables and derived graphics are immutable during play.
    // Full snapshots own them; rollback uses the verified local data. Carrying
    // gfx includes the enhanced layout's derived strip tail on a fresh restore.
    if (with_prog) { s.vec(m.prog); s.vec(m.enhanced_data); s.vec(m.gfx); }
    s.pod(m.vram_w); s.pod(m.vis_extra); s.pod(m.frame_vis_extra);
    s.pod(m.io); s.pod(m.dma); s.pod(m.cmos_page); s.pod(m.videobank_select); s.pod(m.autoerase_enable); s.pod(m.ports);
    s.pod(m.convsp); s.pod(m.convdp); s.pod(m.pixelshift); s.pod(m.gfxcycles);
    s.pod(m.vblank_start_ps); s.pod(m.scan_next_ps); s.pod(m.scan_param); s.pod(m.dma_done_ps); s.pod(m.vblank_next_ps);
    s.pod(m.vblank_end_ps); s.pod(m.next_event_cycle); s.pod(m.frame_number); s.pod(m.stop); s.pod(m.enhanced);
    s.pod(m.big_field_quirks); s.pod(m.external_timers); s.pod(m.check_requested);
}
}  // namespace

void Machine::save_state(std::vector<u8>& out, u32 pc, bool with_prog) const {
    SizeCalc sz;
    sz.raw(kMagic, sizeof kMagic);
    sz.pod(pc);
    const u8 flags = with_prog ? 1 : 0;
    sz.pod(flags);
    fields(sz, *this, with_prog);
    const CompanionStateV1 cmp1 = enhanced ? legacy_companions(companions) : CompanionStateV1{};
    const ExtraPlayerState xpl1 = enhanced ? xplayers_out(*this) : ExtraPlayerState{};
    // Even with no remaining bodies, a continue reuses the room flags and RNG.
    // Losing them on a rollback between last life and buy-in changes the entry door.
    const bool keep_companions = enhanced && (xpl1.any_joined || companions_in_snapshot(companions));
    if (enhanced) {
        sz.pod(aim_inputs); sz.pod(shot_aim); sz.pod(shot_muzzles); sz.pod(move_inputs);
        if (variant_mode || !variant_state_empty()) { sz.raw(kVariantTag, sizeof kVariantTag); sz.pod(variants); }
        if (!skill.empty()) { sz.raw(kSkillTag, sizeof kSkillTag); sz.pod(skill); }
        if (turrets_in_snapshot(turrets)) { sz.raw(kTurretTag, sizeof kTurretTag); sz.pod(turrets); }
        if (keep_companions) { sz.raw(kCompanionTag, sizeof kCompanionTag); sz.pod(cmp1); }
        if (!combat_wave.empty()) { sz.raw(kCombatWaveTag, sizeof kCombatWaveTag); sz.pod(combat_wave); }
        if (difficulty) { sz.raw(kDifficultyTag, sizeof kDifficultyTag); sz.pod(difficulty); }
        if (!xpl1.empty()) { sz.raw(kExtraPlayersTag, sizeof kExtraPlayersTag); sz.pod(xpl1); }
        write_latches(sz, *this);
    }
    out.resize(sz.n);
    Out o{out.data()};
    o.raw(kMagic, sizeof kMagic);
    o.pod(pc);
    o.pod(flags);
    fields(o, *this, with_prog);
    if (enhanced) {
        o.pod(aim_inputs); o.pod(shot_aim); o.pod(shot_muzzles); o.pod(move_inputs);
        // Variants off and never used: the snapshot keeps its previous layout.
        if (variant_mode || !variant_state_empty()) { o.raw(kVariantTag, sizeof kVariantTag); o.pod(variants); }
        if (!skill.empty()) { o.raw(kSkillTag, sizeof kSkillTag); o.pod(skill); }
        if (turrets_in_snapshot(turrets)) { o.raw(kTurretTag, sizeof kTurretTag); o.pod(turrets); }
        if (keep_companions) { o.raw(kCompanionTag, sizeof kCompanionTag); o.pod(cmp1); }
        if (!combat_wave.empty()) { o.raw(kCombatWaveTag, sizeof kCombatWaveTag); o.pod(combat_wave); }
        if (difficulty) { o.raw(kDifficultyTag, sizeof kDifficultyTag); o.pod(difficulty); }
        if (!xpl1.empty()) { o.raw(kExtraPlayersTag, sizeof kExtraPlayersTag); o.pod(xpl1); }
        write_latches(o, *this);
    }
}

bool Machine::load_state(const std::vector<u8>& in, u32& pc) {
    In i{in};
    char magic[8];
    i.raw(magic, sizeof magic);
    if (!i.ok || std::memcmp(magic, kMagic, sizeof magic) != 0) return false;
    u32 next_pc = 0;
    i.pod(next_pc);
    u8 flags = 0;
    i.pod(flags);
    if (!i.ok || (flags & ~u8(1)) != 0) return false;
    // Fast zero-allocation rollback path (flags == 0): validate the entire
    // buffer first without mutating live state, then decode in-place once.
    if (!flags && ram.size() == 0x10000 && palette.size() == 0x2000 && pens.size() == 0x1000 &&
        cmos.size() == 0x4000 && vram.size() == std::size_t(vram_w) * 512 &&
        frame.size() == std::size_t(vram_w) * SCREEN_H) {
        CheckIn chk{in, i.at};
        chk.skip(sizeof(c));
        chk.vec_expect<u16>(0x10000);
        chk.vec_expect<u16>(0x2000);
        chk.vec_expect<u32>(0x1000);
        chk.vec_expect<u16>(0x4000);
        chk.vec_expect<u16>(std::size_t(vram_w) * 512);
        chk.vec_expect<u16>(std::size_t(vram_w) * SCREEN_H);
        u32 vw = 0, ve = 0, fve = 0, cp = 0;
        bool vbs = false, aee = false, stp = false, enh = false, ext = false, crq = false;
        int ps = 0;
        chk.pod(vw); chk.pod(ve); chk.pod(fve);
        chk.skip(sizeof(io) + sizeof(dma));
        chk.pod(cp); chk.pod(vbs); chk.pod(aee);
        chk.skip(sizeof(ports) + sizeof(convsp) + sizeof(convdp));
        chk.pod(ps);
        chk.skip(sizeof(gfxcycles) + sizeof(vblank_start_ps) + sizeof(scan_next_ps) + sizeof(scan_param) +
                 sizeof(dma_done_ps) + sizeof(vblank_next_ps) + sizeof(vblank_end_ps) + sizeof(next_event_cycle) +
                 sizeof(frame_number));
        chk.pod(stp); chk.pod(enh);
        chk.skip(sizeof(big_field_quirks));
        chk.pod(ext); chk.pod(crq);
        if (!chk.ok || (vw != 512 && vw != 1024) || ve > vw - 410 || fve > ve ||
            vw != vram_w || ve != vis_extra || enh != enhanced ||
            cp > 0x3000 || (cp & 0xfff) || ps < 0 || ps > 4)
            return false;
        bool saved_crowd = false;
        std::array<u8,2> saved_facing{};
        if (enh && chk.at < in.size()) {
            chk.skip(sizeof(aim_inputs) + sizeof(shot_aim));
            if (chk.ok && chk.at < in.size()) chk.skip(sizeof(shot_muzzles));
            if (chk.ok && chk.at < in.size()) chk.skip(sizeof(move_inputs));
            if (chk.ok && in.size() - chk.at >= sizeof kVariantTag + sizeof(VariantState) &&
                std::memcmp(in.data() + chk.at, kVariantTag, sizeof kVariantTag) == 0) {
                chk.at += sizeof kVariantTag;
                VariantState vs{};
                chk.pod(vs);
                if (!chk.ok || !valid_variants(vs)) return false;
            }
            if (chk.ok && in.size() - chk.at >= sizeof kSkillTag + sizeof(skill) &&
                std::memcmp(in.data() + chk.at, kSkillTag, sizeof kSkillTag) == 0) {
                chk.at += sizeof kSkillTag;
                chk.skip(sizeof(skill));
            }
            if (chk.ok && in.size() - chk.at >= sizeof kTurretTag + sizeof(turrets) &&
                std::memcmp(in.data() + chk.at, kTurretTag, sizeof kTurretTag) == 0) {
                chk.at += sizeof kTurretTag;
                TurretState ts{};
                chk.pod(ts);
                if (!chk.ok || !valid_turrets(ts)) return false;
            }
            if (chk.ok && in.size() - chk.at >= sizeof kCompanionTag + sizeof(CompanionStateV1) &&
                std::memcmp(in.data() + chk.at, kCompanionTag, sizeof kCompanionTag) == 0) {
                chk.at += sizeof kCompanionTag;
                CompanionStateV1 v{};
                chk.pod(v);
                CompanionState cs{};
                set_legacy_companions(cs, v);
                if (!chk.ok || !valid_companions(cs)) return false;
            }
            if (chk.ok && in.size() - chk.at >= sizeof kCombatWaveTag + sizeof(combat_wave) &&
                std::memcmp(in.data() + chk.at, kCombatWaveTag, sizeof kCombatWaveTag) == 0) {
                chk.at += sizeof kCombatWaveTag;
                chk.skip(sizeof(combat_wave));
            }
            if (chk.ok && in.size() - chk.at >= sizeof kDifficultyTag + sizeof(difficulty) &&
                std::memcmp(in.data() + chk.at, kDifficultyTag, sizeof kDifficultyTag) == 0) {
                chk.at += sizeof kDifficultyTag;
                u8 level = 0;
                chk.pod(level);
                if (level == 0 || level >= kDifficultyCount) return false;
            }
            if (chk.ok && in.size() - chk.at >= sizeof kExtraPlayersTag + sizeof(xplayers) &&
                std::memcmp(in.data() + chk.at, kExtraPlayersTag, sizeof kExtraPlayersTag) == 0) {
                chk.at += sizeof kExtraPlayersTag;
                ExtraPlayerState xs{};
                chk.pod(xs);
                if (!chk.ok || !valid_xplayers(xs)) return false;
            }
            read_latches(chk, saved_crowd, saved_facing);
            if (chk.ok && in.size() - chk.at == 24) chk.at += 24;
        }
        if (!chk.ok || chk.at != in.size()) return false;
        // Validation passed: decode once in-place (zero allocations).
        fields(i, *this, false);
        // Assign from static empties only when the corresponding trailer tag is absent:
        // a VariantState{} temporary is 22.5 KB of stack in a frame that already holds the
        // slow path's Machine (stack overflow), and avoiding redundant copies saves ~30 KB/rollback.
        static const VariantState kNoVariants{};
        static const EnhancedScore kNoSkill{};
        static const TurretState kNoTurrets{};
        static const CompanionState kNoCompanions{};
        static const CombatWaveState kNoCombatWave{};
        bool has_var = false, has_skl = false, has_tur = false, has_cmp = false, has_cwv = false, has_dif = false, has_xpl = false;
        if (enhanced && i.at < in.size()) {
            i.pod(aim_inputs); i.pod(shot_aim);
            if (i.at < in.size()) i.pod(shot_muzzles); else shot_muzzles = {};
            if (i.at < in.size()) i.pod(move_inputs); else move_inputs = {};
            if (i.ok && in.size() - i.at >= sizeof kVariantTag + sizeof(VariantState) &&
                std::memcmp(in.data() + i.at, kVariantTag, sizeof kVariantTag) == 0) {
                i.at += sizeof kVariantTag;
                i.pod(variants);
                has_var = true;
            }
            if (i.ok && in.size() - i.at >= sizeof kSkillTag + sizeof(skill) &&
                std::memcmp(in.data() + i.at, kSkillTag, sizeof kSkillTag) == 0) {
                i.at += sizeof kSkillTag;
                i.pod(skill);
                has_skl = true;
            }
            if (i.ok && in.size() - i.at >= sizeof kTurretTag + sizeof(turrets) &&
                std::memcmp(in.data() + i.at, kTurretTag, sizeof kTurretTag) == 0) {
                i.at += sizeof kTurretTag;
                i.pod(turrets);
                has_tur = true;
            }
            if (i.ok && in.size() - i.at >= sizeof kCompanionTag + sizeof(CompanionStateV1) &&
                std::memcmp(in.data() + i.at, kCompanionTag, sizeof kCompanionTag) == 0) {
                i.at += sizeof kCompanionTag;
                CompanionStateV1 v{};
                i.pod(v);
                set_legacy_companions(companions, v);
                has_cmp = true;
            }
            if (i.ok && in.size() - i.at >= sizeof kCombatWaveTag + sizeof(combat_wave) &&
                std::memcmp(in.data() + i.at, kCombatWaveTag, sizeof kCombatWaveTag) == 0) {
                i.at += sizeof kCombatWaveTag;
                i.pod(combat_wave);
                has_cwv = true;
            }
            if (i.ok && in.size() - i.at >= sizeof kDifficultyTag + sizeof(difficulty) &&
                std::memcmp(in.data() + i.at, kDifficultyTag, sizeof kDifficultyTag) == 0) {
                i.at += sizeof kDifficultyTag;
                i.pod(difficulty);
                has_dif = true;
            }
            if (i.ok && in.size() - i.at >= sizeof kExtraPlayersTag + sizeof(xplayers) &&
                std::memcmp(in.data() + i.at, kExtraPlayersTag, sizeof kExtraPlayersTag) == 0) {
                i.at += sizeof kExtraPlayersTag;
                i.pod(xplayers);
                has_xpl = true;
            }
        } else {
            aim_inputs = {}; shot_aim = {}; shot_muzzles = {}; move_inputs = {};
        }
        if (!has_var) variants = kNoVariants;
        if (!has_skl) skill = kNoSkill;
        if (!has_tur) turrets = kNoTurrets;
        if (!has_cmp) companions = kNoCompanions;
        if (!has_cwv) combat_wave = kNoCombatWave;
        if (!has_dif) difficulty = 0;
        if (!has_xpl) xplayers = {};
        if (enhanced) restore_xplayer_bodies(companions, xplayers);
        crowd = saved_crowd;
        death_mirror = saved_facing;
        ++palette_epoch;
        if (!sprite_coverage.empty()) {
            enable_sprite_coverage();
        } else {
            muzzle_markers.clear(); visible_muzzles.clear();
            vanish_fx.clear(); vanish_now.clear(); vanish_row_mask.fill(0);
            clear_motion_layer();
        }
        icon_capture_ok.clear();
        refresh_scene_cache();
        rebuild_ram_watch();
        pc = next_pc;
        run_until_cycle = ~0ull;
        return true;
    }
    // Decode into an isolated owner. Neither malformed input nor allocation
    // failure can alter live state, its hooks, or the caller's program counter.
    try {
        Machine staged;
        fields(i, staged, flags != 0);
        // Older enhanced snapshots predate analog input.
        if (staged.enhanced && i.at < in.size()) {
            i.pod(staged.aim_inputs); i.pod(staged.shot_aim);
            if (i.at < in.size()) i.pod(staged.shot_muzzles);
            if (i.at < in.size()) i.pod(staged.move_inputs);
            if (i.ok && in.size() - i.at >= sizeof kVariantTag + sizeof(VariantState) &&
                std::memcmp(in.data() + i.at, kVariantTag, sizeof kVariantTag) == 0) {
                i.at += sizeof kVariantTag;
                i.pod(staged.variants);
                if (i.ok && !valid_variants(staged.variants)) return false;
            }
            if (i.ok && in.size() - i.at >= sizeof kSkillTag + sizeof staged.skill &&
                std::memcmp(in.data() + i.at, kSkillTag, sizeof kSkillTag) == 0) {
                i.at += sizeof kSkillTag;
                i.pod(staged.skill);
            }
            if (i.ok && in.size() - i.at >= sizeof kTurretTag + sizeof staged.turrets &&
                std::memcmp(in.data() + i.at, kTurretTag, sizeof kTurretTag) == 0) {
                i.at += sizeof kTurretTag;
                i.pod(staged.turrets);
                if (i.ok && !valid_turrets(staged.turrets)) return false;
            }
            if (i.ok && in.size() - i.at >= sizeof kCompanionTag + sizeof(CompanionStateV1) &&
                std::memcmp(in.data() + i.at, kCompanionTag, sizeof kCompanionTag) == 0) {
                i.at += sizeof kCompanionTag;
                CompanionStateV1 v{};
                i.pod(v);
                set_legacy_companions(staged.companions, v);
                if (i.ok && !valid_companions(staged.companions)) return false;
            }
            if (i.ok && in.size() - i.at >= sizeof kCombatWaveTag + sizeof staged.combat_wave &&
                std::memcmp(in.data() + i.at, kCombatWaveTag, sizeof kCombatWaveTag) == 0) {
                i.at += sizeof kCombatWaveTag;
                i.pod(staged.combat_wave);
            }
            if (i.ok && in.size() - i.at >= sizeof kDifficultyTag + sizeof staged.difficulty &&
                std::memcmp(in.data() + i.at, kDifficultyTag, sizeof kDifficultyTag) == 0) {
                i.at += sizeof kDifficultyTag;
                i.pod(staged.difficulty);
                if (i.ok && (staged.difficulty == 0 || staged.difficulty >= kDifficultyCount)) return false;
            }
            if (i.ok && in.size() - i.at >= sizeof kExtraPlayersTag + sizeof staged.xplayers &&
                std::memcmp(in.data() + i.at, kExtraPlayersTag, sizeof kExtraPlayersTag) == 0) {
                i.at += sizeof kExtraPlayersTag;
                i.pod(staged.xplayers);
                if (i.ok && !valid_xplayers(staged.xplayers)) return false;
            }
            restore_xplayer_bodies(staged.companions, staged.xplayers);
            read_latches(i, staged.crowd, staged.death_mirror);
            // Older widescreen snapshots appended two 12-byte movement records.
            if (i.ok && in.size() - i.at == 24) i.at += 24;
        }
        if (!i.ok || i.at != in.size()) return false;
        if (staged.ram.size() != 0x10000 || staged.palette.size() != 0x2000 ||
            staged.pens.size() != 0x1000 || staged.cmos.size() != 0x4000 ||
            (staged.vram_w != 512 && staged.vram_w != 1024) ||
            staged.vis_extra > staged.vram_w - 410 || staged.frame_vis_extra > staged.vis_extra ||
            staged.vram.size() != std::size_t(staged.vram_w) * 512 ||
            staged.frame.size() != std::size_t(staged.vram_w) * SCREEN_H ||
            staged.cmos_page > 0x3000 || (staged.cmos_page & 0xfff) || staged.pixelshift < 0 || staged.pixelshift > 4)
            return false;
        if (!flags && (staged.vram_w != vram_w || staged.vis_extra != vis_extra || staged.enhanced != enhanced))
            return false;
        if (flags && ((!prog.empty() && staged.prog.empty()) ||
                      (!staged.prog.empty() && staged.prog.size() != 0x80000) ||
                      (!staged.enhanced_data.empty() && staged.enhanced_data.size() != 0x80000) ||
                      ((!staged.prog.empty() || !staged.gfx.empty()) && staged.gfx.size() < 0x800000))) return false;
        if(!sprite_coverage.empty())staged.enable_sprite_coverage();
        // All allocation has finished: commit by swapping memories and copying scalars once.
        ram.swap(staged.ram); palette.swap(staged.palette); pens.swap(staged.pens);
        cmos.swap(staged.cmos); vram.swap(staged.vram); frame.swap(staged.frame);
        if (flags) {
            prog.swap(staged.prog); enhanced_data.swap(staged.enhanced_data); gfx.swap(staged.gfx);
            static_data_replaced();
            retail_shadow_pixels=std::move(staged.retail_shadow_pixels);
            aimed_shot_pixels=std::move(staged.aimed_shot_pixels);
        }
        copy_scalars(*this, staged);
        move_inputs=staged.move_inputs;
        aim_inputs=staged.aim_inputs; shot_aim=staged.shot_aim; shot_muzzles=staged.shot_muzzles;
        variants=staged.variants;
        skill=staged.skill;
        turrets=staged.turrets;
        companions=staged.companions;
        combat_wave=staged.combat_wave;
        difficulty=staged.difficulty;
        xplayers=staged.xplayers;
        ++palette_epoch;
        sprite_coverage.swap(staged.sprite_coverage);
        display_queue_coverage.swap(staged.display_queue_coverage);
        display_queue_blast.swap(staged.display_queue_blast);
        display_queue_torso.swap(staged.display_queue_torso);
        display_queue_depth.swap(staged.display_queue_depth);
        presentation_frame.swap(staged.presentation_frame);
        shadow_underlay.swap(staged.shadow_underlay);
        presentation_without_blobs.swap(staged.presentation_without_blobs);
        vram_tag.swap(staged.vram_tag); vram_back.swap(staged.vram_back); vram_depth.swap(staged.vram_depth);
        presentation_tag.swap(staged.presentation_tag); presentation_back.swap(staged.presentation_back); presentation_depth.swap(staged.presentation_depth);
        muzzle_markers.clear(); visible_muzzles.clear();
        vanish_fx.clear(); vanish_now.clear(); vanish_row_mask.fill(0);
        icon_capture_ok.clear();
        clear_motion_layer();
        pc = next_pc;
        run_until_cycle = ~0ull;
        crowd = staged.crowd;
        death_mirror = staged.death_mirror;
        refresh_scene_cache();
        rebuild_ram_watch();
        return true;
    } catch (const std::bad_alloc&) {
        return false;
    }
}

}  // namespace stv::gsp
