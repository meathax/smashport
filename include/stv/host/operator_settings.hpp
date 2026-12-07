// Retail operator adjustment check shared by the player (leaderboard gating)
// and the replay verifier. Platform neutral.
#pragma once
#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace stv::host {

// LINK.EQU: ADJUSTORG = WPCMOS (CMOS page 1, upper half), N_ADJUSTS = 24 longs
// of ADJ_SIZE = C_LONG_SIZE. One CMOS byte per host word, so page 1 starts at
// word 0x1000, WPCMOS is +0x400 and each adjustment is four words, high byte first.
inline constexpr std::size_t kAdjustmentWord = 0x1400;
inline constexpr std::size_t kAdjustmentCount = 24;

// Retail L8 factory adjustments (AUDIT.EQU ADJNULL..LAST_ADJUST). Read from
// the reference L8 factory CMOS images in build/audit-20261112-audit-reset-game
// (audits-no and audits-yes); identical to the source 5.00 default table.
inline constexpr std::array<std::uint32_t, kAdjustmentCount> kRetailFactoryAdjustments = {
    0, 1, 1, 1, 4, 0, 1, 0, 0, 4, 1, 1, 1, 3, 5000, 3, 0, 60, 0, 1, 0, 1, 0, 1};

// Short names for the operator notice. ADJVIRGIN (19) and ADJ1ST6 (21) are the
// game's own "coin block untouched" bookkeeping flags; ADJNULL (0) is unused.
// Those three are not compared; all 21 Service menu adjustments (1..18, 20, 22, 23) are.
inline constexpr const char* kAdjustmentNames[kAdjustmentCount] = {
    nullptr, "PRICING", "LEFT COIN", "RIGHT COIN", "CENTER COIN", "4TH COIN", "CREDIT UNITS", "BONUS UNITS",
    "MINIMUM UNITS", "COIN DIVISOR", "HALF CREDITS", "START CREDITS", "CONTINUE CREDITS",
    "DIFFICULTY", "HIGH SCORE RESET", "LIVES", "ATTRACT MUSIC", "MAX CREDITS", "FREE PLAY",
    nullptr, "VIOLENCE", nullptr, "COIN PAGE", "COIN COUNTER"};

inline bool adjustment_value(const std::vector<std::uint16_t>& cmos, std::size_t index, std::uint32_t& out) {
    const std::size_t at = kAdjustmentWord + index * 4;
    if (index >= kAdjustmentCount || at + 4 > cmos.size()) return false;
    out = 0;
    for (int k = 0; k < 4; ++k) out = (out << 8) | (cmos[at + k] & 0xFFu);
    return true;
}

// Indices of compared operator adjustments that differ from the retail factory
// value. A CMOS image too short to hold the block reports every compared index.
inline std::vector<std::size_t> non_default_adjustments(const std::vector<std::uint16_t>& cmos) {
    std::vector<std::size_t> out;
    for (std::size_t i = 0; i < kAdjustmentCount; ++i) {
        if (!kAdjustmentNames[i]) continue;
        std::uint32_t v = 0;
        if (!adjustment_value(cmos, i, v) || v != kRetailFactoryAdjustments[i]) out.push_back(i);
    }
    return out;
}

// The 24 adjustment longs as "0.1.1.1.4...", sent with each leaderboard score
// (c=) so the server can refuse scores made with non-factory settings. Empty
// when the CMOS image cannot hold the block.
inline std::string adjustment_text(const std::vector<std::uint16_t>& cmos) {
    std::string text;
    for (std::size_t i = 0; i < kAdjustmentCount; ++i) {
        std::uint32_t v = 0;
        if (!adjustment_value(cmos, i, v)) return {};
        text += (i ? "." : "") + std::to_string(v);
    }
    return text;
}

// "DIFFICULTY, LIVES" style list, cut to fit the notice line.
inline std::string adjustment_list(const std::vector<std::size_t>& changed, std::size_t max_chars = 40) {
    std::string text;
    for (std::size_t n = 0; n < changed.size(); ++n) {
        const std::string name = kAdjustmentNames[changed[n]] ? kAdjustmentNames[changed[n]] : "?";
        const std::string next = text.empty() ? name : text + ", " + name;
        if (next.size() > max_chars) { text += text.empty() ? "SETTINGS" : ", ..."; break; }
        text = next;
    }
    return text;
}

}  // namespace stv::host
