// Retail L8 operator adjustments as the original service menu changes them.
// Platform neutral; used by the player's Options > Service page and its tests.
//
// Source: ADJUST.ASM (MEN_ADJ / MEN_CUST, DO_* structures, INC_ADJ/DEC_ADJ,
// PUT_IN_RANGE, DIRTY_IF_NEC), AUDIT.ASM (FORM_ADC/F_ADC_S, LD_CTAB, NO_CREDS,
// FORM_COIN_CKSUM), HSTD.ASM (INIT_HSR/PUT_HSC), MENU.ASM (CSELCT) and LINK.EQU.
// Every DO_* range/step/flag word and all 27 CSELCT pricing rows were found
// byte-for-byte in the retail L8 program ROM (u105/u89 interleaved), so the
// surviving 5.00 source matches retail for this table.
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "stv/host/operator_settings.hpp"

namespace stv::host::service {

// AUDIT.EQU adjustment numbers.
enum : std::uint8_t {
    ADJPRICE = 1, ADJLMULT = 2, ADJRMULT = 3, ADJCMULT = 4, ADJXMULT = 5, ADJCUNIT = 6, ADJBUNIT = 7,
    ADJMUNIT = 8, ADJCDIV = 9, ADJFRAC = 10, ADJCSTRT = 11, ADJCCONT = 12, ADJDIFF = 13, ADJHSRES = 14,
    ADJLIVES = 15, ADJMUSIC = 16, ADJMAXC = 17, ADJFREPL = 18, ADJVIRGIN = 19, ADJGORE = 20, ADJ1ST6 = 21,
    ADJNOCPAG = 22, ADJCNTR = 23
};

// MENU.EQU AD_FLAGS bits.
enum : std::uint16_t { WRAP = 1, BCD = 2, VIRG = 4, SIX = 8, HSR = 16 };

// How the original prints the value (AD_NAMEIT).
enum class Show : std::uint8_t { List, Number, NumberOrMessage, Pricing };

struct Adjust {
    std::uint8_t number;       // AD_CMOS
    const char* name;          // menu text
    std::uint32_t min, max, delta;
    std::uint16_t flags;
    Show show;
    const char* const* list;   // List: values min..max; NumberOrMessage: [0] shown at min
    const char* help;
};

namespace detail {
inline constexpr const char* kCounter[] = {"1 (PROPORTIONAL)", "2 (1 COUNT/COIN)", "3 (2 COUNTERS)"};
inline constexpr const char* kDiff[] = {"1 (EXTRA EASY)", "2 (EASIER)", "3 (EASY)", "4 (MEDIUM-EASY)", "5 (MEDIUM)",
                                         "6 (MEDIUM-HARD)", "7 (HARD)", "8 (HARDER)", "9 (EXTRA HARD)", "10 (EXTRA HARD)"};
inline constexpr const char* kLives[] = {"1 LIFE", "2 LIVES", "3 LIVES", "4 LIVES", "5 LIVES", "6 LIVES", "7 LIVES"};
inline constexpr const char* kOnOff[] = {"ON", "OFF"};
inline constexpr const char* kGore[] = {"NORMAL", "LESS VIOLENT"};
inline constexpr const char* kNoYes[] = {"NO", "YES"};
inline constexpr const char* kYesNo[] = {"YES", "NO"};
inline constexpr const char* kOff[] = {"OFF"};
inline constexpr const char* kNoBonus[] = {"NO BONUS CREDIT"};
inline constexpr const char* kNoMin[] = {"NO MINIMUM"};
inline constexpr const char* kNoTotals[] = {"NO MONEY TOTALS"};
}  // namespace detail

// MENU.ASM CSELCT: the nine words LD_CTAB copies to ADJLMULT..ADJFRAC, and the title.
struct Pricing { std::array<std::uint16_t, 9> values; const char* title; };
inline constexpr std::array<Pricing, 27> kPricing = {{
    {{1, 1, 4, 0, 1, 0, 0, 4, 1}, "U.S.A. 1"},       {{1, 1, 4, 0, 2, 0, 0, 4, 1}, "U.S.A. 2"},
    {{3, 3, 4, 0, 4, 0, 0, 4, 0}, "U.S.A. 3"},       {{6, 30, 12, 0, 5, 0, 0, 1, 0}, "GERMAN 1"},
    {{6, 30, 12, 0, 5, 30, 0, 1, 0}, "GERMAN 2"},    {{30, 12, 6, 0, 5, 0, 0, 1, 0}, "GERMAN 3 ELECT."},
    {{2, 4, 0, 0, 1, 4, 0, 1, 0}, "FRANCE 1"},       {{2, 4, 0, 0, 1, 0, 0, 1, 0}, "FRANCE 2"},
    {{2, 10, 20, 0, 5, 20, 0, 1, 0}, "FRANCE 3 ELECT."}, {{6, 30, 0, 0, 5, 0, 0, 1, 0}, "SWISS 1"},
    {{1, 1, 0, 0, 1, 0, 0, 1, 0}, "ITALY"},          {{6, 15, 0, 0, 5, 0, 0, 10, 0}, "U.K. 1"},
    {{2, 5, 0, 0, 1, 0, 0, 10, 0}, "U.K. 2"},        {{20, 10, 4, 2, 5, 0, 0, 10, 0}, "U.K. 3 ELECT."},
    {{1, 4, 0, 0, 1, 4, 0, 1, 0}, "SPAIN 1"},        {{2, 10, 0, 0, 5, 0, 0, 5, 0}, "AUSTRALIA 1"},
    {{1, 1, 1, 0, 1, 0, 0, 1, 1}, "JAPAN 1"},        {{2, 2, 2, 0, 1, 0, 0, 1, 1}, "JAPAN 2"},
    {{1, 2, 0, 0, 2, 4, 0, 1, 1}, "AUSTRIA 1"},      {{30, 12, 3, 0, 4, 0, 0, 1, 1}, "BELGIUM 1 EL."},
    {{3, 3, 0, 0, 1, 0, 0, 1, 1}, "BELGIUM 2"},      {{2, 10, 0, 0, 5, 0, 0, 1, 0}, "SWEDEN"},
    {{1, 1, 0, 0, 3, 0, 0, 5, 1}, "NEW ZEALAND 1"},  {{6, 15, 0, 0, 5, 0, 0, 2, 0}, "NETHERLANDS"},
    {{3, 15, 0, 0, 5, 0, 0, 1, 0}, "FINLAND"},       {{3, 3, 0, 0, 5, 0, 0, 1, 0}, "NORWAY"},
    {{3, 15, 0, 0, 5, 30, 0, 1, 0}, "DENMARK"},
}};

// MEN_ADJ (game adjustments) then MEN_CUST (custom pricing), in menu order.
inline constexpr std::size_t kGameAdjustCount = 7;
inline constexpr std::array<Adjust, 21> kAdjusts = {{
    {ADJPRICE, "Standard pricing", 1, 27, 1, WRAP, Show::Pricing, nullptr,
     "COIN MODE PRESET / RESETS CUSTOM PRICING AND CLEARS CREDITS"},
    {ADJCNTR, "Coin counter mode", 1, 3, 1, 0, Show::List, detail::kCounter, "HOW THE CABINET COIN METERS COUNT"},
    {ADJDIFF, "Game difficulty", 1, 10, 1, 0, Show::List, detail::kDiff, "HOW HARD THE SHOW PLAYS"},
    {ADJLIVES, "Lives per play", 1, 7, 1, 0, Show::List, detail::kLives, "LIVES EACH CONTESTANT STARTS WITH"},
    {ADJMUSIC, "Attract-mode sound", 0, 1, 1, WRAP, Show::List, detail::kOnOff, "SOUND DURING THE ATTRACT DEMO"},
    {ADJHSRES, "Auto high score reset", 0, 25000, 250, WRAP | HSR, Show::NumberOrMessage, detail::kOff,
     "PLAYS BEFORE THE HIGH SCORE TABLE RESETS"},
    {ADJGORE, "Violence level", 0, 1, 1, WRAP, Show::List, detail::kGore, "NORMAL OR LESS VIOLENT DEATHS"},
    {ADJLMULT, "Left chute (1) units", 0, 99, 1, WRAP | VIRG | SIX, Show::Number, nullptr, "UNITS GIVEN BY A COIN IN CHUTE 1"},
    {ADJRMULT, "Right chute (2) units", 0, 99, 1, WRAP | VIRG | SIX, Show::Number, nullptr, "UNITS GIVEN BY A COIN IN CHUTE 2"},
    {ADJCMULT, "Chute (3) units", 0, 99, 1, WRAP | VIRG | SIX, Show::Number, nullptr, "UNITS GIVEN BY A COIN IN CHUTE 3"},
    {ADJXMULT, "Chute (4) units", 0, 99, 1, WRAP | VIRG | SIX, Show::Number, nullptr, "UNITS GIVEN BY A COIN IN CHUTE 4"},
    {ADJCUNIT, "Units / credit", 1, 99, 1, WRAP | VIRG | SIX, Show::Number, nullptr, "UNITS NEEDED FOR ONE CREDIT"},
    {ADJBUNIT, "Units / bonus", 0, 99, 1, WRAP | VIRG | SIX, Show::NumberOrMessage, detail::kNoBonus,
     "UNITS THAT EARN ONE BONUS CREDIT"},
    {ADJMUNIT, "Min. units required", 0, 99, 1, WRAP | VIRG | SIX, Show::NumberOrMessage, detail::kNoMin,
     "UNITS NEEDED BEFORE ANY CREDIT IS GIVEN"},
    {ADJCSTRT, "Credits to start", 1, 4, 1, VIRG, Show::Number, nullptr, "CREDITS A NEW GAME COSTS"},
    {ADJCCONT, "Credits to continue", 1, 4, 1, VIRG, Show::Number, nullptr, "CREDITS A CONTINUE COSTS"},
    {ADJNOCPAG, "Coin page help", 0, 1, 1, WRAP, Show::List, detail::kYesNo, "SHOW THE PRICING PAGE IN ATTRACT MODE"},
    {ADJFRAC, "Show credit fractions", 0, 1, 1, WRAP, Show::List, detail::kNoYes, "SHOW PART CREDITS (1/2, 1/4...)"},
    {ADJCDIV, "Coins per dollar", 0, 20, 1, 0, Show::NumberOrMessage, detail::kNoTotals, "USED FOR THE MONEY TOTALS AUDIT"},
    {ADJFREPL, "Free play", 0, 1, 1, WRAP, Show::List, detail::kNoYes, "NO COINS NEEDED TO PLAY"},
    {ADJMAXC, "Maximum credits", 5, 99, 1, WRAP, Show::Number, nullptr, "MOST CREDITS THE GAME WILL HOLD"},
}};

// LINK.EQU CMOS layout, host words (one CMOS byte per word). Audit page 1
// starts at 0x1000; ADJUSTORG = WPCMOS (+0x400). Verified on saved images.
inline constexpr std::size_t kAdjustBytes = kAdjustmentCount * 4 + 25 * 3 + 2;   // ADJ_BYTES_TO_CHECK
inline constexpr std::size_t kAdjustChecksum = kAdjustmentWord + kAdjustBytes;   // ADJ_CKSUM word
inline constexpr std::size_t kCredits = 0x1000 + 45 * 6;                          // CREDITS
inline constexpr std::size_t kCoinChecksum = kCredits + 7;                        // COIN_CKSUM
inline constexpr std::size_t kHighScoreReset = kCoinChecksum + 1 + 4;             // HRESET_COUNTER

inline std::uint8_t byte_at(const std::vector<std::uint16_t>& c, std::size_t w) { return std::uint8_t(c[w] & 0xFF); }
inline void put_byte(std::vector<std::uint16_t>& c, std::size_t w, std::uint32_t v) {
    c[w] = std::uint16_t((c[w] & 0xFF00u) | (v & 0xFFu));
}
inline void put_long(std::vector<std::uint16_t>& c, std::size_t w, std::uint32_t v) {
    for (int k = 0; k < 4; ++k) put_byte(c, w + std::size_t(k), v >> (24 - 8 * k));
}
inline bool fits(const std::vector<std::uint16_t>& c) { return c.size() > kAdjustChecksum + 1; }

// FORM_ADC: complemented byte sum of the adjustments and custom message.
inline std::uint16_t adjust_checksum(const std::vector<std::uint16_t>& c) {
    std::uint32_t sum = 0;
    for (std::size_t i = 0; i < kAdjustBytes; ++i) sum += byte_at(c, kAdjustmentWord + i);
    return std::uint16_t(~sum);
}
// The game's own adjustments are in place (boot has initialised them).
inline bool ready(const std::vector<std::uint16_t>& c) {
    return fits(c) && ((std::uint16_t(byte_at(c, kAdjustChecksum)) << 8 | byte_at(c, kAdjustChecksum + 1)) == adjust_checksum(c));
}

inline std::uint32_t get(const std::vector<std::uint16_t>& c, std::uint8_t number) {
    std::uint32_t v = 0;
    adjustment_value(c, number, v);
    return v;
}

// PUT_ADJ plus what FINISH_CHANGE does after a change: DIRTY_IF_NEC (coin
// "untouched" flags, INIT_HSR), LD_CTAB + NO_CREDS on a pricing change, then
// F_ADC_S. Returns false (and writes nothing) when the value is unchanged.
inline bool set(std::vector<std::uint16_t>& c, const Adjust& a, std::uint32_t value) {
    if (!fits(c) || get(c, a.number) == value) return false;
    put_long(c, kAdjustmentWord + a.number * 4u, value);
    if (a.flags & VIRG) put_long(c, kAdjustmentWord + ADJVIRGIN * 4u, 0);
    if (a.flags & SIX) put_long(c, kAdjustmentWord + ADJ1ST6 * 4u, 0);
    if (a.flags & HSR) {   // PUT_HSC: counter then its complement
        put_long(c, kHighScoreReset, value);
        put_long(c, kHighScoreReset + 4, ~value);
    }
    if (a.number == ADJPRICE) {
        if (value >= 1 && value <= kPricing.size()) {
            const auto& p = kPricing[value - 1].values;
            for (std::size_t i = 0; i < p.size(); ++i) put_long(c, kAdjustmentWord + (ADJLMULT + i) * 4u, p[i]);
        }
        put_long(c, kAdjustmentWord + ADJVIRGIN * 4u, 1);
        put_long(c, kAdjustmentWord + ADJ1ST6 * 4u, 1);
        std::uint32_t sum = 0;   // NO_CREDS: a deliberately bad coin checksum clears credits
        for (std::size_t i = kCredits; i < kCoinChecksum; ++i) sum += byte_at(c, i);
        put_byte(c, kCoinChecksum, ((~sum) & 0xFFu) + 1);
    }
    const std::uint16_t ck = adjust_checksum(c);
    put_byte(c, kAdjustChecksum, ck >> 8);
    put_byte(c, kAdjustChecksum + 1, ck);
    return true;
}

// Options > Service "Restore factory settings": every row back to the retail
// factory value through set() (pricing first, so LD_CTAB loads U.S.A. 1), then
// the coin block's "untouched" flags as a fresh CMOS has them. Returns whether
// anything changed.
inline bool factory_reset(std::vector<std::uint16_t>& c) {
    if (!fits(c)) return false;
    bool changed = false;
    for (const auto& a : kAdjusts) changed |= set(c, a, kRetailFactoryAdjustments[a.number]);
    for (const std::uint8_t n : {std::uint8_t(ADJVIRGIN), std::uint8_t(ADJ1ST6)}) {
        if (get(c, n) == kRetailFactoryAdjustments[n]) continue;
        put_long(c, kAdjustmentWord + n * 4u, kRetailFactoryAdjustments[n]);
        changed = true;
    }
    if (changed) {
        const std::uint16_t ck = adjust_checksum(c);
        put_byte(c, kAdjustChecksum, ck >> 8);
        put_byte(c, kAdjustChecksum + 1, ck);
    }
    return changed;
}

// INC_ADJ / DEC_ADJ value (no adjustment uses BCD), then PUT_IN_RANGE.
inline std::uint32_t stepped(const Adjust& a, std::uint32_t value, int direction) {
    std::uint32_t v = direction < 0 ? value - a.delta : value + a.delta;
    if (a.flags & WRAP) {
        if (v > 0x90000000u || v < a.min) return a.max;
        if (v > a.max) return a.min;
        return v;
    }
    if (v < a.min || v > 0x90000000u) return a.min;
    return v > a.max ? a.max : v;
}

inline bool step(std::vector<std::uint16_t>& c, const Adjust& a, int direction) {
    return set(c, a, stepped(a, get(c, a.number), direction));
}

inline std::string with_commas(std::uint32_t v) {
    std::string s = std::to_string(v);
    for (int i = int(s.size()) - 3; i > 0; i -= 3) s.insert(std::size_t(i), ",");
    return s;
}

// The value text the original menu prints for this adjustment.
inline std::string value_text(const std::vector<std::uint16_t>& c, const Adjust& a) {
    const std::uint32_t v = get(c, a.number);
    switch (a.show) {
    case Show::Pricing:
        if (!get(c, ADJ1ST6)) return "NON-STANDARD";
        return v >= 1 && v <= kPricing.size() ? kPricing[v - 1].title : "";
    case Show::List: return v >= a.min && v <= a.max ? a.list[v - a.min] : "";
    case Show::NumberOrMessage: if (v == a.min) return a.list[0]; [[fallthrough]];
    case Show::Number: return with_commas(v);
    }
    return "";
}

}  // namespace stv::host::service
