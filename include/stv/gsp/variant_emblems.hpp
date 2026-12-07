#pragma once
// Variant pickup emblems: original 14x13 port art (tools/variant_catalog/icons.py), no game data.
// At draw time each emblem replaces the face (columns 1-14, rows 2-14) of the retail 19x19 pickup icon:
// the retail backing (columns 2-13, rows 3-13) plus its inner bevel, so the art is as large as the frame
// allows. The outer frame, stripes, backing pen and palette come from the player's imported ROM.
#include "stv/gsp/variants.hpp"
#include <cstddef>

namespace stv::gsp {
#include "stv/gsp/variant_emblems.inc"

inline constexpr int kEmblemX = 1, kEmblemY = 2, kEmblemW = 14, kEmblemH = 13, kEmblemIcon = 19;
// A pixel that is retail backing in every framed icon (the backing pen is sampled here).
inline constexpr int kEmblemBackX = 3, kEmblemBackY = 3;
// Retail floor icons DMA as a 20x19 box: a 16x16 framed face plus its drop-shadow dither on the
// right and below (measured from ROM icon art). Captures stay 19x19 (column 19 is shadow dither only).
inline constexpr int kEmblemIconW = 20, kEmblemFrame = 16;
constexpr bool emblem_icon_box(int width, int height) {
    return height == kEmblemIcon && (width == kEmblemIconW || width == kEmblemIcon);
}
// Last row/column of the framed face inside a DMA box of this width (fixtures use a 19x19 face).
constexpr int emblem_frame_last(int width) { return (width == kEmblemIconW ? kEmblemFrame : width) - 1; }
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
