#pragma once
// Variant pickup emblems: original 12x11 port art (tools/variant_icons/emblems.py), no game data.
// At draw time each emblem replaces the inner box (columns 2-13, rows 3-13) of the retail 19x19 pickup
// icon; the frame, backing pen and palette come from the player's imported ROM.
#include "stv/gsp/variants.hpp"
#include <cstddef>

namespace stv::gsp {
#include "stv/gsp/variant_emblems.inc"

inline constexpr int kEmblemX = 2, kEmblemY = 3, kEmblemW = 12, kEmblemH = 11, kEmblemIcon = 19;
inline constexpr std::size_t kEmblemKeyCount = sizeof(kEmblemKeys) - 1;
static_assert(sizeof(kEmblems) / sizeof(kEmblems[0]) == std::size_t(Variant::Count) - 1, "one emblem per variant");
static_assert(sizeof(kEmblemRgb) / sizeof(kEmblemRgb[0]) == kEmblemKeyCount, "one colour per emblem key");

inline const EmblemRow* variant_emblem(Variant v) {
    const auto i = std::size_t(v);
    return i >= 1 && i < std::size_t(Variant::Count) ? &kEmblems[i - 1] : nullptr;
}

// Index of an emblem colour key, or -1 for '.' (retail backing pen) and unknown characters.
inline int emblem_key_index(char ch) {
    for (std::size_t i = 0; i < kEmblemKeyCount; ++i)
        if (kEmblemKeys[i] == ch) return int(i);
    return -1;
}
} // namespace stv::gsp
