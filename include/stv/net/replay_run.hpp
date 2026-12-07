// Re-simulates a recorded leaderboard run on the main-only machine (the same
// deterministic runner the online drop-in history uses) and checks the claimed
// high-score entry. Shared by tools/replay_verify and the regression test.
#pragma once
#include "stv/gsp/machine.hpp"
#include "stv/gsp/variants.hpp"
#include "stv/host/arcade_scores.hpp"
#include "stv/host/replay_proof.hpp"
#include "stv/net/rollback.hpp"

#include <string>
#include <utility>

namespace stv::net {

struct ReplayResult {
    bool ok = false;               // the run completed (not that the score matched)
    bool companions = false;       // AI companions fought in some game of the recording
    bool insane = false;           // Insane Mode was active in some game of the recording
    // Every high-score record the recording created, in order, and whether AI companions fought
    // in the game that set it (true: the score belongs on the COMPANIONS board).
    std::vector<std::pair<stv::host::ArcadeScore, bool>> entries;
    bool entry_with_companions(const std::string& name, std::uint64_t score, bool& companions_out) const {
        for (const auto& e : entries)
            if (e.first.score == score && e.first.name == name) { companions_out = e.second; return true; }
        return false;
    }
    std::vector<std::uint16_t> final_cmos;
    std::uint64_t frames = 0;
    std::string error;
};

// A proof's companion roster bytes as the machine's slot configuration (and back).
static_assert(std::tuple_size<stv::host::ReplayProof::Roster>::value == std::size_t(stv::gsp::kMaxMenuCompanions) * 3,
              "a proof roster holds enabled, character and outfit for each ranked companion slot");
struct CompanionRoster { stv::gsp::CompanionSlotConfig slot[stv::gsp::kMaxCompanions]{}; };
inline CompanionRoster companion_roster(const stv::host::ReplayProof::Roster& bytes) {
    CompanionRoster r;
    for (int i = 0; i < stv::gsp::kMaxMenuCompanions; ++i) {
        const std::size_t at = std::size_t(i) * 3;
        r.slot[i].enabled = bytes[at] ? 1 : 0;
        r.slot[i].char_id = bytes[at] ? bytes[at + 1] : 0;
        r.slot[i].outfit = bytes[at] ? bytes[at + 2] : 0;
    }
    return r;
}
inline stv::host::ReplayProof::Roster companion_roster_bytes(const stv::gsp::Machine& m) {
    stv::host::ReplayProof::Roster bytes{};
    for (int i = 0; i < stv::gsp::kMaxMenuCompanions; ++i) {
        const auto& c = m.companions.config[i];
        if (!c.enabled) continue;
        bytes[std::size_t(i) * 3] = 1;
        bytes[std::size_t(i) * 3 + 1] = c.char_id;
        bytes[std::size_t(i) * 3 + 2] = c.outfit;
    }
    return bytes;
}
inline CompanionRoster insane_roster(const stv::host::ReplayProof::InsaneRoster& bytes) {
    CompanionRoster r;
    for (int i = 0; i < stv::gsp::kMaxCompanions; ++i) {
        const std::size_t at = std::size_t(i) * 3;
        r.slot[i].enabled = bytes[at] ? 1 : 0;
        r.slot[i].char_id = bytes[at] ? bytes[at + 1] : 0;
        r.slot[i].outfit = bytes[at] ? bytes[at + 2] : 0;
    }
    return r;
}
inline stv::host::ReplayProof::InsaneRoster insane_roster_bytes(const stv::gsp::Machine& m) {
    stv::host::ReplayProof::InsaneRoster bytes{};
    for (int i = 0; i < stv::gsp::kMaxCompanions; ++i) {
        const auto& c = m.companions.config[i];
        if (!c.enabled) continue;
        bytes[std::size_t(i) * 3] = 1;
        bytes[std::size_t(i) * 3 + 1] = c.char_id;
        bytes[std::size_t(i) * 3 + 2] = c.outfit;
    }
    return bytes;
}

// Builds the machine exactly as the player does at power-on, then steps every
// recorded frame. `m` must have its ROMs loaded.
inline ReplayResult run_replay(stv::gsp::Machine& m, const stv::host::ReplayProof::Decoded& proof) {
    ReplayResult result;
    m.bonus_skip_enabled = proof.wide;
    if (proof.wide) {
        m.enhanced = true;
        m.set_wide(1024, 137);
        if (!stv::gsp::apply_enhanced(m, 137)) { result.error = "enhanced tables do not match the ROM"; return result; }
        m.variant_mode = stv::gsp::kWidescreenVariantMode;   // Widescreen rules always include variants
    }
    FrameRunner runner(m);
    runner.start();
    if (proof.boot_cmos.size() != m.cmos.size()) { result.error = "CMOS size mismatch"; return result; }
    m.cmos = proof.boot_cmos;
    stv::gsp::CompanionRunWatch watch;
    auto known = stv::host::arcade_score_records(m.cmos);
    // The two retail score tables (today, all time), hashed so a table change is noticed cheaply.
    auto tables = [&m] {
        std::uint64_t h = 14695981039346656037ull;
        for (std::size_t base : {std::size_t(0x0000), std::size_t(0x2000)})
            for (std::size_t i = base; i < base + 0x80 && i < m.cmos.size(); ++i) { h ^= m.cmos[i]; h *= 1099511628211ull; }
        return h;
    };
    std::uint64_t table_hash = tables();
    std::size_t event = 0, insane_event = 0;
    std::uint64_t frame = 0;
    for (const auto& s : proof.segments) {
        for (unsigned i = 0; i < s.frames; ++i, ++frame) {
            // The roster in force for this frame, applied where the player applies it (before the frame).
            if (event < proof.companions.size() && proof.companions[event].frame == frame)
                stv::gsp::companions_apply_roster(m, companion_roster(proof.companions[event++].roster).slot);
            if (insane_event < proof.insane_events.size() && proof.insane_events[insane_event].frame == frame) {
                m.insane_mode = true;
                result.insane = true;
                stv::gsp::companions_apply_roster(m, insane_roster(proof.insane_events[insane_event++].roster).slot);
            }
            if (s.before) {
                apply_inputs(m, s.p1, s.p2);
                m.ports[1] = s.switches;
            }
            runner.step(s.p1, s.p2);
            if (s.before) m.ports[1] = s.switches;
            watch.frame(m);
            if (watch.used) result.companions = true;
            if (const std::uint64_t h = tables(); h != table_hash) {
                table_hash = h;
                for (const auto& record : stv::host::arcade_score_records(m.cmos))
                    if (known.insert(record).second) result.entries.emplace_back(record, watch.used);
            }
            if (m.stop) { result.error = "machine stopped at frame " + std::to_string(runner.frame()); return result; }
        }
    }
    result.ok = true;
    result.frames = runner.frame();
    result.final_cmos = m.cmos;
    return result;
}

// The entry must be new in this run: present at the end, absent from the boot table.
inline bool replay_has_new_entry(const stv::host::ReplayProof::Decoded& proof, const std::vector<std::uint16_t>& final_cmos,
                                 const std::string& name, std::uint64_t score) {
    const auto boot = stv::host::arcade_score_records(proof.boot_cmos);
    for (const auto& entry : stv::host::arcade_score_records(final_cmos))
        if (entry.score == score && entry.name == name && !boot.count(entry))
            return true;
    return false;
}

}  // namespace stv::net
