// Pickup toast queue + pixel-font rasteriser. Glyphs: Press Start 2P (SIL OFL 1.1),
// baked by tools/fonts/bake_pixel_font.py into pixel_font_data.hpp.
#include "stv/host/variant_toast.hpp"

#include <cstddef>
#include "stv/gsp/variants.hpp"
#include "stv/gsp/variant_emblems.hpp"
#include "stv/host/pixel_font_data.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace stv::host {
namespace {
float ramp(float t) { return std::clamp(t, 0.f, 1.f); }
constexpr std::uint32_t kCard = 0x0B1220;
// Game-show palette: studio blue, marquee gold, chrome and bulb whites.
constexpr std::uint32_t kPanelHi = 0x2338A8, kPanelLo = 0x070C3C, kOutline = 0x140A00;
constexpr std::uint32_t kGoldLit = 0xFFE27A, kGold = 0xE0A22A, kGoldShade = 0x8C5812;
constexpr std::uint32_t kBulbGlow = 0xFFD84A, kBulbCore = 0xFFFFF0, kBulbOff = 0x6A3E0C;
constexpr std::uint32_t kChromeHi = 0xE8EEF6, kChromeLo = 0x7A8496;
constexpr std::uint32_t kTitle = 0xFFE040, kTitleShadow = 0x3A1400, kBlurb = 0xBFE6FF;
std::uint32_t mix(std::uint32_t a, std::uint32_t b, float k) {
    auto ch = [&](int s) {
        const float x = float((a >> s) & 255u), y = float((b >> s) & 255u);
        return std::uint32_t(x + (y - x) * k + 0.5f) << s;
    };
    return ch(16) | ch(8) | ch(0);
}

void fill(std::vector<std::uint32_t>& px, const ToastLayout& l, int x, int y, int w, int h, std::uint32_t c) {
    for (int j = std::max(0, y); j < std::min(l.height, y + h); ++j)
        for (int i = std::max(0, x); i < std::min(l.width, x + w); ++i)
            px[std::size_t(j) * std::size_t(l.width) + std::size_t(i)] = c;
}
void text(std::vector<std::uint32_t>& px, const ToastLayout& l, int x, int y, const char* s, int scale, std::uint32_t c,
          int clip_l = 0, int clip_r = 1 << 30) {
    for (; *s; ++s, x += 8 * scale) {
        if (x >= clip_r) break;
        const unsigned char ch = static_cast<unsigned char>(*s);
        const auto* glyph = kPixelFont8x8[(ch >= 32 && ch < 127 ? ch : '?') - 32];
        for (int row = 0; row < 8; ++row)
            for (int col = 0; col < 8; ++col) {
                const int gx = x + col * scale;
                if (gx < clip_l || gx + scale > clip_r) continue;
                if (glyph[row] & (0x80 >> col)) fill(px, l, gx, y + row * scale, scale, scale, c);
            }
    }
}
}  // namespace

void VariantToastQueue::push(int player, std::uint16_t variant, const std::uint32_t* icon) {
    const auto& info = stv::gsp::pickup_toast_info(variant);
    VariantToast t;
    t.player = player ? 1 : 0;
    t.variant = variant;
    t.name = info.name;
    t.blurb = info.blurb;
    t.tint = info.tint;
    t.rare = info.very_rare;
    if (icon) { std::copy(icon, icon + t.icon.size(), t.icon.begin()); t.has_icon = true; }
    // One card per player and never two at once: a card still waiting is dropped,
    // the card on screen fades out from its current opacity, then the new one fades in.
    items_.erase(std::remove_if(items_.begin(), items_.end(), [&](const VariantToast& it) {
                     return it.player == t.player && it.phase == VariantToast::Phase::Wait; }), items_.end());
    for (auto& it : items_) {
        if (it.player != t.player || it.phase == VariantToast::Phase::Out) continue;
        const double shown = it.phase == VariantToast::Phase::In ? ramp(float(it.phase_ms / kFadeInMs)) : 1.0;
        it.phase = VariantToast::Phase::Out;
        it.phase_ms = (1.0 - shown) * kFadeOutMs;
    }
    bool busy = false;
    for (const auto& it : items_) busy = busy || it.player == t.player;
    t.phase = busy ? VariantToast::Phase::Wait : VariantToast::Phase::In;
    items_.push_back(t);
}

void VariantToastQueue::advance(double dt_ms, const HeldFn& held) {
    if (dt_ms < 0) dt_ms = 0;
    using P = VariantToast::Phase;
    for (auto& t : items_) {
        if (t.phase == P::Wait) continue;
        t.age_ms += dt_ms;
        t.phase_ms += dt_ms;
        if (t.phase == P::In && t.phase_ms >= kFadeInMs) { t.phase = P::Hold; t.phase_ms -= kFadeInMs; }
        if (t.phase == P::Hold) {
            // Held items stay up for as long as the player has them; items with no
            // observable hold (or no observer) use the fixed hold time.
            const int h = held ? held(t.player, t.variant) : -1;
            if (h < 0 && t.phase_ms >= kHoldMs) { t.phase = P::Out; t.phase_ms -= kHoldMs; }
            else if (h == 0 && t.phase_ms >= kMinHoldMs) { t.phase = P::Out; t.phase_ms = 0; }
        }
    }
    items_.erase(std::remove_if(items_.begin(), items_.end(), [](const VariantToast& t) {
                     return t.phase == VariantToast::Phase::Out && t.phase_ms >= kFadeOutMs; }), items_.end());
    // A waiting card enters once its side is clear.
    for (int p = 0; p < 2; ++p) {
        bool busy = false;
        for (const auto& t : items_) busy = busy || (t.player == p && t.phase != P::Wait);
        if (busy) continue;
        for (auto& t : items_)
            if (t.player == p && t.phase == P::Wait) { t.phase = P::In; t.phase_ms = 0; break; }
    }
}

std::vector<VariantToastView> VariantToastQueue::views() const {
    std::vector<VariantToastView> out;
    using P = VariantToast::Phase;
    for (auto it = items_.rbegin(); it != items_.rend(); ++it) {
        if (it->phase == P::Wait) continue;
        float shown = 1.f;
        if (it->phase == P::In) shown = ramp(float(it->phase_ms / kFadeInMs));
        else if (it->phase == P::Out) shown = 1.f - ramp(float(it->phase_ms / kFadeOutMs));
        out.push_back({&*it, 0.f, shown});
    }
    return out;
}

int pixel_text_width(const char* s, int scale) { return int(std::strlen(s)) * 8 * scale; }

void toast_dissolve(std::vector<std::uint32_t>& px, int w, int h, float shown, int sx, int sy) {
    static constexpr int kBayer[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};
    const int keep = int(std::clamp(shown, 0.f, 1.f) * 16.f + 0.5f);
    if (keep >= 16) return;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            if (kBayer[(y + sy) & 3][(x + sx) & 3] >= keep) px[std::size_t(y) * std::size_t(w) + std::size_t(x)] = kToastKeyClear;
}

int toast_unit(int, int game_height) { return std::max(1, game_height / 360); }

int toast_icon(int unit) { return 13 * unit; }

// Lives-box (TV) edges in native game pixels, measured from the retail HUD art in a
// 16:9 arena frame: the P1 box covers x 15..63, the P2 box x 482..530, both y 9..54.
// Both track the lives digit X (WAVES.ASM:3415/3394: P1 34 wide / 30 classic, P2
// 502 / 361), so the box edge is that digit X +30 (P1) or -20 (P2).
ToastHudEdge toast_hud_edge(int player, bool wide) {
    if (player) return {(wide ? 502 : 361) - 20, 9};
    return {(wide ? 34 : 30) + 30, 9};
}

ToastPlacement toast_place(int player, bool wide, int frame_w, int frame_h, int x0, int y0, int w, int h,
                           int unit, int card_width, int reserve) {
    ToastHudEdge e = toast_hud_edge(player, wide);
    if (reserve > 0) e.x = player ? std::min(e.x, frame_w - reserve - 4) : std::max(e.x, reserve + 4);
    const int gap = 2 * std::max(1, unit);
    const int centre = x0 + w / 2;
    ToastPlacement p;
    p.y = y0 + int((std::int64_t(e.top) * h + frame_h / 2) / frame_h);   // flush with the box top
    if (player) {
        // Floor: the card's right edge never reaches the P2 box's first column.
        const int right = x0 + int((std::int64_t(e.x) * w) / frame_w) - gap;
        p.max_width = std::max(0, right - (centre + gap));
        p.x = right - card_width;
    } else {
        // Ceil: the card's left edge always clears the P1 box's last column.
        const int left = x0 + int((std::int64_t(e.x) * w + frame_w - 1) / frame_w) + gap;
        p.max_width = std::max(0, (centre - gap) - left);
        p.x = left;
    }
    return p;
}

ToastLayout toast_layout(const VariantToast& t, int unit, int max_width) {
    ToastLayout l;
    for (l.unit = std::max(1, unit);; --l.unit) {
        // One integer step above the base unit (title 4x / blurb 3x at 1080p).
        l.title_scale = l.unit + 1;
        l.blurb_scale = l.unit;
        l.pad = 4 * l.unit;   // 1u outline + 2u marquee band + 1u margin
        l.gap = 2 * l.unit;
        const int icon = toast_icon(l.unit);
        const int tag = pixel_text_width("P1", l.title_scale) + 4 * l.unit;   // badge
        const int tier = std::max(stv::gsp::pickup_tier(t.variant), t.rare ? 4 : 0);
        const char* badge_txt = tier >= 4 ? (stv::gsp::pickup_tier(t.variant) == 4 ? "ULTRA" : "RARE") : tier == 3 ? "PWR" : nullptr;
        const int rare = badge_txt ? pixel_text_width(badge_txt, l.blurb_scale) + 4 * l.unit + l.gap : 0;
        const int title_row = pixel_text_width(t.name, l.title_scale) + 4 * l.unit + rare + tag;
        const int blurb_row = pixel_text_width(t.blurb, l.blurb_scale);
        l.width = l.pad + icon + 2 * l.unit + std::max(title_row, blurb_row) + l.pad;
        l.height = 2 * l.pad + 8 * l.title_scale + (*t.blurb ? l.gap + 8 * l.blurb_scale : 0);
        if (l.width <= max_width || l.unit == 1) break;
    }
    if (l.width > max_width) {   // the longest names in the smallest windows: title at the blurb size
        l.title_scale = l.unit;
        const int icon = toast_icon(l.unit);
        const int tag = pixel_text_width("P1", l.title_scale) + 4 * l.unit;
        const int tier = std::max(stv::gsp::pickup_tier(t.variant), t.rare ? 4 : 0);
        const char* badge_txt = tier >= 4 ? (stv::gsp::pickup_tier(t.variant) == 4 ? "ULTRA" : "RARE") : tier == 3 ? "PWR" : nullptr;
        const int rare = badge_txt ? pixel_text_width(badge_txt, l.blurb_scale) + 4 * l.unit + l.gap : 0;
        const int title_row = pixel_text_width(t.name, l.title_scale) + 4 * l.unit + rare + tag;
        l.width = l.pad + icon + 2 * l.unit + std::max(title_row, pixel_text_width(t.blurb, l.blurb_scale)) + l.pad;
        l.height = 2 * l.pad + 8 * l.title_scale + (*t.blurb ? l.gap + 8 * l.blurb_scale : 0);
    }
    return l;
}

// Smash TV game-show card: a gold marquee frame with chasing bulbs around a deep
// studio-blue panel, a chrome-bezelled prize screen in the item's tint, a yellow
// drop-shadowed title and a player badge. The bulbs chase on the toast's own age.
void render_toast(const VariantToast& t, const ToastLayout& l, bool keyed, std::vector<std::uint32_t>& px) {
    const int u = l.unit, W = l.width, H = l.height;
    const int tier = std::max(stv::gsp::pickup_tier(t.variant), t.rare ? 4 : 0);
    const std::uint32_t hi = tier >= 4 ? mix(0x4A2688, t.tint, 0.25f)
                           : tier == 3 ? mix(0x52186A, t.tint, 0.28f)
                           : tier == 2 ? mix(kPanelHi, t.tint, 0.22f)
                           : kPanelHi;
    const std::uint32_t lo = tier >= 4 ? 0x120828
                           : tier == 3 ? 0x16052A
                           : tier == 2 ? mix(kPanelLo, t.tint, 0.14f)
                           : kPanelLo;
    px.assign(std::size_t(W) * std::size_t(H), lo);
    // Studio panel: vertical gradient themed by tier, darker scanline every other unit row.
    for (int y = 0; y < H; ++y) {
        std::uint32_t c = mix(hi, lo, H > 1 ? float(y) / float(H - 1) : 0.f);
        if ((y / u) & 1) c = mix(c, 0x000000, 0.22f);
        fill(px, l, 0, y, W, 1, c);
    }
    // Frame rings k units in: outline, then a two-unit gold band (lit top/left,
    // shaded bottom/right).
    auto ring = [&](int k, std::uint32_t top, std::uint32_t bottom) {
        fill(px, l, k * u, k * u, W - 2 * k * u, u, top);
        fill(px, l, k * u, H - (k + 1) * u, W - 2 * k * u, u, bottom);
        fill(px, l, k * u, k * u, u, H - 2 * k * u, top);
        fill(px, l, W - (k + 1) * u, k * u, u, H - 2 * k * u, bottom);
    };
    if (tier >= 3) {
        // Light sweep across the panel: gold for Ultra (1.2 s), tinted sheen for Powerful (2.0 s).
        const double period = tier >= 4 ? 1200.0 : 2000.0;
        const std::uint32_t sweep_col = tier >= 4 ? kGoldLit : mix(t.tint, 0xFFFFFF, 0.55f);
        const float sweep_k = tier >= 4 ? 0.38f : 0.24f;
        const int sweep = int(std::fmod(t.age_ms, period) * (W + 2 * H) / (period * 0.5)) - H;
        for (int y = 0; y < H; ++y)
            for (int x = std::max(0, sweep - y); x < std::min(W, sweep - y + 5 * u); ++x)
                px[std::size_t(y) * W + std::size_t(x)] = mix(px[std::size_t(y) * W + std::size_t(x)], sweep_col, sweep_k);
    }
    ring(0, kOutline, kOutline);
    ring(1, tier >= 4 ? 0xFFF2A0 : kGoldLit, tier >= 3 ? kGoldLit : kGold);
    ring(2, tier >= 2 ? mix(kGold, t.tint, tier >= 3 ? 0.30f : 0.22f) : kGold, kGoldShade);
    // Chasing marquee bulbs around the gold band: faster and brighter by tier.
    const double bulb_ms = tier >= 4 ? 55.0 : tier == 3 ? 75.0 : tier == 2 ? 95.0 : 110.0;
    const int phase = int(t.age_ms / bulb_ms);
    const int bulb = 2 * u, step = 5 * u;
    int index = 0;
    auto light = [&](int x, int y) {
        const int k = index++ + phase;
        if (tier >= 4) {   // Ultra: every bulb lit, a white-hot pair chasing through the gold
            const bool hot = k % 6 < 2;
            fill(px, l, x, y, bulb, bulb, hot ? kBulbCore : kBulbGlow);
            fill(px, l, x + u / 2, y + u / 2, u, u, hot ? 0xFFFFFF : kBulbCore);
            return;
        }
        if (tier == 3) {   // Powerful: bright gold/tint chasers with white spark heads
            const bool hot = k % 5 == 0;
            const bool on = k % 5 < 3;
            fill(px, l, x, y, bulb, bulb, hot ? kBulbCore : on ? kBulbGlow : kBulbOff);
            if (on) fill(px, l, x + u / 2, y + u / 2, u, u, hot ? 0xFFFFFF : mix(kBulbCore, t.tint, 0.25f));
            return;
        }
        const bool on = k % 3 != 0;
        fill(px, l, x, y, bulb, bulb, on ? kBulbGlow : kBulbOff);
        if (on) fill(px, l, x + u / 2, y + u / 2, u, u, tier == 2 && (k & 1) ? mix(kBulbCore, t.tint, 0.30f) : kBulbCore);
    };
    for (int x = 2 * u; x + bulb <= W - 2 * u; x += step) light(x, u);                 // top
    for (int y = u + step; y + bulb <= H - 2 * u; y += step) light(W - u - bulb, y);    // right
    for (int x = W - 2 * u - bulb; x >= 2 * u; x -= step) light(x, H - u - bulb);       // bottom
    for (int y = H - u - bulb - step; y >= 2 * u; y -= step) light(u, y);              // left
    // Pixel-art rounded corners: cut 2 units off the first row, 1 off the second.
    const std::uint32_t cut = keyed ? kToastKeyClear : kCard;
    for (int row = 0; row < 2 * u; ++row) {
        const int w = row < u ? 2 * u : u;
        fill(px, l, 0, row, w, 1, cut);
        fill(px, l, W - w, row, w, 1, cut);
        fill(px, l, 0, H - 1 - row, w, 1, cut);
        fill(px, l, W - w, H - 1 - row, w, 1, cut);
    }
    const int icon = toast_icon(u), ix = l.pad, iy = (H - icon) / 2;
    const int is = icon / 19;
    if (t.has_icon && is >= 1) {
        // The real pickup icon, exactly as it was drawn on the arena floor, at an integer scale.
        const int ox = ix + (icon - 19 * is) / 2, oy = iy + (icon - 19 * is) / 2;
        for (int row = 0; row < 19; ++row)
            for (int col = 0; col < 19; ++col) {
                const std::uint32_t c = t.icon[std::size_t(row * 19 + col)];
                if (c >> 24) fill(px, l, ox + col * is, oy + row * is, is, is, c & 0xFFFFFF);
            }
    } else {
        // Prize screen: outline, chrome bezel, tinted face with glare and a sparkle.
        fill(px, l, ix, iy, icon, icon, kOutline);
        fill(px, l, ix + u, iy + u, icon - 2 * u, icon - 2 * u, kChromeLo);
        fill(px, l, ix + u, iy + u, icon - 2 * u, u, kChromeHi);
        fill(px, l, ix + u, iy + u, u, icon - 2 * u, kChromeHi);
        const int fx = ix + 2 * u, fy = iy + 2 * u, fs = icon - 4 * u;
        fill(px, l, fx, fy, fs, fs, mix(t.tint, 0x000000, 0.35f));
        fill(px, l, fx, fy, fs - u, fs - u, t.tint);
        fill(px, l, fx, fy, fs - u, u, mix(t.tint, 0xFFFFFF, 0.45f));
        const auto* emblem = stv::gsp::variant_emblem(stv::gsp::Variant(t.variant));
        const int es = (fs - u) / stv::gsp::kEmblemW;
        if (emblem && es > 0) {   // the pickup's own emblem on the tinted face
            const int ex = fx + (fs - u - es * stv::gsp::kEmblemW) / 2, ey = fy + (fs - u - es * stv::gsp::kEmblemH) / 2;
            for (int row = 0; row < stv::gsp::kEmblemH; ++row)
                for (int col = 0; col < stv::gsp::kEmblemW; ++col) {
                    const int key = stv::gsp::emblem_key_index(emblem->rows[row][col]);
                    if (key >= 0) fill(px, l, ex + col * es, ey + row * es, es, es, stv::gsp::kEmblemRgb[std::size_t(key)]);
                }
        } else {
            const int sx = fx + (fs - u) / 2, sy = fy + (fs - u) / 2;
            fill(px, l, sx - 2 * u, sy, 5 * u, u, 0xFFFFFF);
            fill(px, l, sx, sy - 2 * u, u, 5 * u, 0xFFFFFF);
        }
    }
    // Title: hard drop shadow, game-show yellow.
    const int tx = l.pad + icon + 2 * u;
    text(px, l, tx + u, l.pad + u, t.name, l.title_scale, kTitleShadow);
    std::uint32_t title = kTitle;
    if (tier >= 4) {   // white-gold shimmer, 0.8 s cycle
        const float k = 0.5f + 0.5f * float(std::sin(t.age_ms * 0.00785));
        title = mix(kGoldLit, 0xFFFFFF, k * 0.85f);
    } else if (tier == 3) {   // vivid tinted shimmer
        const float k = 0.5f + 0.5f * float(std::sin(t.age_ms * 0.006));
        title = mix(mix(t.tint, 0xFFFFFF, 0.45f), kGoldLit, k * 0.55f);
    } else if (tier == 2) {
        title = mix(kTitle, 0xFFFFFF, 0.18f);
    }
    text(px, l, tx, l.pad, t.name, l.title_scale, title);
    // Player badge: outlined pill in the player colour with a white tag.
    const char* tag = t.player ? "P2" : "P1";
    const std::uint32_t pc = t.player ? kToastP2 : kToastP1;
    const int bw = pixel_text_width(tag, l.title_scale) + 4 * u, bh = 8 * l.title_scale + 2 * u;
    const int bx = W - l.pad - bw, by = l.pad - u;
    fill(px, l, bx, by, bw, bh, kOutline);
    fill(px, l, bx + u, by + u, bw - 2 * u, bh - 2 * u, pc);
    fill(px, l, bx + u, by + u, bw - 2 * u, u, mix(pc, 0xFFFFFF, 0.4f));
    text(px, l, bx + 2 * u + std::max(1, u / 2), by + u + std::max(1, u / 2), tag, l.title_scale, kTitleShadow);
    text(px, l, bx + 2 * u, by + u, tag, l.title_scale, 0xFFFFFF);
    if (tier >= 3) {
        // Tier plate: gold ULTRA (or RARE) for tier 4, crimson-gold PWR for tier 3.
        const char* badge_txt = tier >= 4 ? (stv::gsp::pickup_tier(t.variant) == 4 ? "ULTRA" : "RARE") : "PWR";
        const int rw = pixel_text_width(badge_txt, l.blurb_scale) + 4 * u, rh = 8 * l.blurb_scale + 2 * u;
        const int rx = bx - l.gap - rw, ry = by + (bh - rh) / 2;
        fill(px, l, rx, ry, rw, rh, kOutline);
        fill(px, l, rx + u, ry + u, rw - 2 * u, rh - 2 * u, tier >= 4 ? kGold : 0xB81850);
        fill(px, l, rx + u, ry + u, rw - 2 * u, u, tier >= 4 ? kGoldLit : 0xFF6898);
        text(px, l, rx + 2 * u, ry + u, badge_txt, l.blurb_scale, tier >= 4 ? kTitleShadow : 0xFFFFFF);
    }
    if (*t.blurb) {
        const int ty = l.pad + 8 * l.title_scale + l.gap, sh = std::max(1, u / 2);
        text(px, l, tx + sh, ty + sh, t.blurb, l.blurb_scale, 0x000418);
        text(px, l, tx, ty, t.blurb, l.blurb_scale, kBlurb);
    }
    if (tier >= 3) {
        // Twinkling stars over the panel: 9 for Ultra, 3 for Powerful.
        const int stars = tier >= 4 ? 9 : 3;
        for (int i = 0; i < stars; ++i) {
            const std::uint32_t hsh = std::uint32_t(i + 1) * 2654435761u;
            const int sx = 4 * u + int(hsh % std::uint32_t(std::max(1, W - 8 * u)));
            const int sy = 4 * u + int((hsh >> 12) % std::uint32_t(std::max(1, H - 8 * u)));
            const double ph = std::fmod(t.age_ms + i * 130.0, 900.0);
            if (ph > 360.0) continue;
            const int arm = ph < 120.0 || ph > 240.0 ? 1 : 2;
            fill(px, l, sx, sy, u, u, 0xFFFFFF);
            for (int a = 1; a <= arm; ++a) {
                const std::uint32_t c = a == 1 ? kBulbCore : (tier >= 4 ? kGoldLit : mix(t.tint, 0xFFFFFF, 0.5f));
                fill(px, l, sx - a * u, sy, u, u, c); fill(px, l, sx + a * u, sy, u, u, c);
                fill(px, l, sx, sy - a * u, u, u, c); fill(px, l, sx, sy + a * u, u, u, c);
            }
        }
    }
}

// ------------------------------------------------------------------ achievements
void AchievementToastQueue::push(std::string title, std::string description, int points) {
    if (items_.size() >= 16) return;
    AchievementToast t;
    for (char& ch : title) if (ch >= 'a' && ch <= 'z') ch = char(ch - 32);
    t.title = std::move(title);
    t.ticker = "UNLOCKED! " + description;
    t.points = points;
    items_.push_back(std::move(t));
}
double AchievementToastQueue::life_ms(const AchievementToast& t) {
    return kOpenMs + std::max(kHoldMs, kTickDelayMs + t.need_ms + kTickTailMs) + kCloseMs;
}
float AchievementToastQueue::shown(const AchievementToast& t) {
    const double life = life_ms(t);
    if (t.age_ms < kOpenMs) return float(t.age_ms / kOpenMs);
    if (t.age_ms > life - kCloseMs) return float(std::max(0.0, (life - t.age_ms) / kCloseMs));
    return 1.f;
}
void AchievementToastQueue::advance(double dt_ms) {
    if (items_.empty() || dt_ms <= 0) return;
    auto& t = items_.front();
    t.age_ms += dt_ms;
    if (t.age_ms >= life_ms(t)) items_.erase(items_.begin());
}

// Text that does not fit `width` loses its tail to "...", never scrolls or clips mid-glyph.
static std::string fit_ellipsis(const std::string& s, int scale, int width) {
    if (pixel_text_width(s.c_str(), scale) <= width) return s;
    std::string cut = s;
    while (!cut.empty()) {
        cut.pop_back();
        while (!cut.empty() && cut.back() == ' ') cut.pop_back();
        if (pixel_text_width((cut + "...").c_str(), scale) <= width) break;
    }
    return cut + "...";
}

ToastLayout achievement_layout(const AchievementToast& t, int unit, int max_width, int& overflow_px) {
    ToastLayout l;
    l.unit = std::max(1, unit);
    l.title_scale = l.unit + 1;
    l.blurb_scale = l.unit;
    l.pad = 4 * l.unit;
    l.gap = 2 * l.unit;
    const int icon = toast_icon(l.unit);
    const std::string pts = "+" + std::to_string(t.points);
    const int badge = t.points > 0 ? pixel_text_width(pts.c_str(), l.title_scale) + 4 * l.unit : 0;
    int title_scale = l.title_scale;
    const int fixed = l.pad + icon + 2 * l.unit + l.pad;
    // Title never scrolls: drop a step if it would not fit beside the badge.
    while (title_scale > 1 && fixed + pixel_text_width(t.title.c_str(), title_scale) + 4 * l.unit + badge > max_width) --title_scale;
    l.title_scale = title_scale;
    const int title_row = pixel_text_width(t.title.c_str(), l.title_scale) + 4 * l.unit + badge;
    const int ticker = pixel_text_width(t.ticker.c_str(), l.blurb_scale);
    l.width = std::min(max_width, fixed + std::max(title_row, ticker));
    l.height = 2 * l.pad + 8 * (l.unit + 1) + l.gap + 8 * l.blurb_scale;   // same height as a pickup card
    overflow_px = 0;   // over-long lines end in "..." (render_achievement) instead of scrolling
    return l;
}

void render_achievement(const AchievementToast& t, const ToastLayout& l, bool keyed, int scroll_px,
                        std::vector<std::uint32_t>& px) {
    const int u = l.unit, W = l.width, H = l.height;
    constexpr std::uint32_t kPlumHi = 0x5A1C82, kPlumLo = 0x1E0832;
    px.assign(std::size_t(W) * std::size_t(H), kPlumLo);
    for (int y = 0; y < H; ++y) {
        std::uint32_t c = mix(kPlumHi, kPlumLo, H > 1 ? float(y) / float(H - 1) : 0.f);
        if ((y / u) & 1) c = mix(c, 0x000000, 0.22f);
        fill(px, l, 0, y, W, 1, c);
    }
    // Light sweep across the plate as it lands.
    const int sweep = int((t.age_ms - AchievementToastQueue::kOpenMs) * W / 600.0);
    if (sweep > -H && sweep < W + H)
        for (int y = 0; y < H; ++y)
            for (int x = std::max(0, sweep - y); x < std::min(W, sweep - y + 6 * u); ++x)
                px[std::size_t(y) * W + std::size_t(x)] = mix(px[std::size_t(y) * W + std::size_t(x)], 0xFFFFFF, 0.25f);
    auto ring = [&](int k, std::uint32_t top, std::uint32_t bottom) {
        fill(px, l, k * u, k * u, W - 2 * k * u, u, top);
        fill(px, l, k * u, H - (k + 1) * u, W - 2 * k * u, u, bottom);
        fill(px, l, k * u, k * u, u, H - 2 * k * u, top);
        fill(px, l, W - (k + 1) * u, k * u, u, H - 2 * k * u, bottom);
    };
    ring(0, kOutline, kOutline);
    ring(1, kGoldLit, kGold);
    ring(2, kGold, kGoldShade);
    const int phase = int(t.age_ms / 90.0);
    const int bulb = 2 * u, step = 5 * u;
    int index = 0;
    auto light = [&](int x, int y) {
        const bool on = (index++ + phase) % 3 != 0;
        fill(px, l, x, y, bulb, bulb, on ? kBulbGlow : kBulbOff);
        if (on) fill(px, l, x + u / 2, y + u / 2, u, u, kBulbCore);
    };
    for (int x = 2 * u; x + bulb <= W - 2 * u; x += step) light(x, u);
    for (int y = u + step; y + bulb <= H - 2 * u; y += step) light(W - u - bulb, y);
    for (int x = W - 2 * u - bulb; x >= 2 * u; x -= step) light(x, H - u - bulb);
    for (int y = H - u - bulb - step; y >= 2 * u; y -= step) light(u, y);
    const std::uint32_t cut = keyed ? kToastKeyClear : kCard;
    for (int row = 0; row < 2 * u; ++row) {
        const int w = row < u ? 2 * u : u;
        fill(px, l, 0, row, w, 1, cut); fill(px, l, W - w, row, w, 1, cut);
        fill(px, l, 0, H - 1 - row, w, 1, cut); fill(px, l, W - w, H - 1 - row, w, 1, cut);
    }
    // Trophy screen: chrome bezel, red face, gold cup.
    const int icon = toast_icon(u), ix = l.pad, iy = (H - icon) / 2;
    fill(px, l, ix, iy, icon, icon, kOutline);
    fill(px, l, ix + u, iy + u, icon - 2 * u, icon - 2 * u, kChromeLo);
    fill(px, l, ix + u, iy + u, icon - 2 * u, u, kChromeHi);
    fill(px, l, ix + u, iy + u, u, icon - 2 * u, kChromeHi);
    const int fx = ix + 2 * u, fy = iy + 2 * u, fs = icon - 4 * u;
    fill(px, l, fx, fy, fs, fs, 0x8A0C22);
    fill(px, l, fx, fy, fs - u, fs - u, 0xD8203A);
    static constexpr const char* cup[9] = {"GGGGGGGGG", "GHGGGGGGG", "G.GGGGG.G", ".GHGGGGG.", "..GGGGG..", "...GGG...",
                                           "....G....", "...GGG...", "..GGGGG.."};
    const int cs = std::max(1, (fs - u) / 9), cx = fx + (fs - u - 9 * cs) / 2, cy = fy + (fs - u - 9 * cs) / 2;
    for (int r = 0; r < 9; ++r)
        for (int k = 0; k < 9; ++k) {
            const char g = cup[r][k];
            if (g == '.') continue;
            fill(px, l, cx + k * cs, cy + r * cs, cs, cs, g == 'H' ? 0xFFF4B8 : k > 5 ? 0xC8841E : 0xFFD23A);
        }
    // Line 1: title (drop shadow) and the points badge.
    const int tx = l.pad + icon + 2 * u, tr = W - l.pad;
    const std::string pts = "+" + std::to_string(t.points);
    const int badge = t.points > 0 ? pixel_text_width(pts.c_str(), l.title_scale) + 4 * u : 0;
    const std::string title = fit_ellipsis(t.title, l.title_scale, tr - tx - (badge ? badge + 4 * u : 0));
    text(px, l, tx + u, l.pad + u, title.c_str(), l.title_scale, kTitleShadow);
    text(px, l, tx, l.pad, title.c_str(), l.title_scale, kTitle);
    if (t.points > 0) {
        const int bw = pixel_text_width(pts.c_str(), l.title_scale) + 4 * u, bh = 8 * l.title_scale + 2 * u;
        const int bx = W - l.pad - bw, by = l.pad - u;
        fill(px, l, bx, by, bw, bh, kOutline);
        fill(px, l, bx + u, by + u, bw - 2 * u, bh - 2 * u, 0xC8102E);
        fill(px, l, bx + u, by + u, bw - 2 * u, u, 0xFF5A5A);
        text(px, l, bx + 2 * u, by + u, pts.c_str(), l.title_scale, 0xFFFFFF);
    }
    // Line 2: the ticker, clipped to the text column; "UNLOCKED!" in gold.
    const int ty = l.pad + 8 * (u + 1) + l.gap, sh = std::max(1, u / 2);
    const int x = tx - scroll_px;
    const std::string ticker = fit_ellipsis(t.ticker, l.blurb_scale, tr - tx);
    const std::string head = ticker.substr(0, std::min<std::size_t>(ticker.size(), 9));
    text(px, l, x + sh, ty + sh, ticker.c_str(), l.blurb_scale, 0x000418, tx, tr);
    text(px, l, x, ty, ticker.c_str(), l.blurb_scale, kBlurb, tx, tr);
    text(px, l, x, ty, head.c_str(), l.blurb_scale, kGoldLit, tx, tr);
}

void LeaderboardToastQueue::push(std::string name, std::uint64_t score, int rank, int board) {
    if (items_.size() >= kMaxQueued) items_.erase(items_.begin() + (items_.front().age_ms > 0 ? 1 : 0));
    std::string digits = std::to_string(score), text;
    for (std::size_t i = 0; i < digits.size(); ++i) {
        if (i && (digits.size() - i) % 3 == 0) text.push_back(',');
        text.push_back(digits[i]);
    }
    for (auto& c : name) if (c >= 'a' && c <= 'z') c = char(c - 'a' + 'A');
    items_.push_back({std::move(name), std::move(text), rank, std::clamp(board, 0, 2), 0});
}

bool LeaderboardToastQueue::advance(double dt_ms, bool open) {
    if (items_.empty()) return false;
    auto& t = items_.front();
    if (!open) {   // a round is on: hide; a card cut short replays in full at the next break
        if (t.age_ms >= kOpenMs + kHoldMs) items_.erase(items_.begin());
        else t.age_ms = 0;
        return false;
    }
    if (dt_ms <= 0) return false;
    const bool started = t.age_ms <= 0;
    t.age_ms += dt_ms;
    if (t.age_ms >= life_ms()) items_.erase(items_.begin());
    return started;
}

float LeaderboardToastQueue::shown(const LeaderboardToast& t) {
    if (t.age_ms <= 0) return 0.f;
    if (t.age_ms < kOpenMs) return ramp(float(t.age_ms / kOpenMs));
    const double out = t.age_ms - kOpenMs - kHoldMs;
    return out > 0 ? 1.f - ramp(float(out / kCloseMs)) : 1.f;
}

namespace {
const char* leaderboard_headline(int rank) {
    if (rank == 1) return "NEW WORLD RECORD!";
    if (rank > 0 && rank <= 3) return "GLOBAL PODIUM!";
    if (rank > 0 && rank <= 10) return "GLOBAL TOP 10!";
    return "GLOBAL LEADERBOARD";
}
const char* leaderboard_mode_tag(int board) {
    return board == 1 ? "16:9 WIDE" : "4:3 ARCADE";
}

void text_grad(std::vector<std::uint32_t>& px, const ToastLayout& l, int x, int y, const char* s, int scale,
               std::uint32_t top, std::uint32_t mid, std::uint32_t bot) {
    for (; *s; ++s, x += 8 * scale) {
        const unsigned char ch = static_cast<unsigned char>(*s);
        const auto* glyph = kPixelFont8x8[(ch >= 32 && ch < 127 ? ch : '?') - 32];
        for (int row = 0; row < 8; ++row) {
            const std::uint32_t c = row < 3 ? top : (row < 5 ? mid : bot);
            for (int col = 0; col < 8; ++col)
                if (glyph[row] & (0x80 >> col)) fill(px, l, x + col * scale, y + row * scale, scale, scale, c);
        }
    }
}

int leaderboard_tab_height(int u) { return 8 * u + 4 * u; }
}  // namespace

ToastPlacement leaderboard_place(int x0, int y0, int w, int h, int unit,
                                 int card_width, int card_height, float shown) {
    const int u = std::max(1, unit);
    ToastPlacement p;
    p.max_width = std::max(1, (w * 64) / 100);
    p.x = x0 + (w - card_width) / 2;
    const float ease = 1.f - std::pow(1.f - std::clamp(shown, 0.f, 1.f), 3.f);
    const int slide = int((1.f - ease) * float(12 * u) + 0.5f);
    p.y = y0 + h - card_height - 5 * u + slide;
    return p;
}

ToastLayout leaderboard_layout(const LeaderboardToast& t, int unit, int max_width) {
    ToastLayout l;
    const char* head = leaderboard_headline(t.rank);
    const char* mode = leaderboard_mode_tag(t.board);
    const std::string rank_str = "#" + std::to_string(std::max(1, t.rank));
    for (l.unit = std::max(1, unit);; --l.unit) {
        const int u = l.unit;
        l.title_scale = u + 1;
        l.blurb_scale = u + 2;   // hero score scale
        l.pad = 5 * u;
        l.gap = 3 * u;
        auto compute = [&]() {
            const int tab_h = leaderboard_tab_height(u);
            const int body_y = tab_h - u;
            const int row1_h = 8 * l.title_scale + 4 * u;
            const int row2_h = 8 * l.blurb_scale;
            const int inner_h = row1_h + l.gap + row2_h;
            const int body_h = 2 * l.pad + inner_h + 3 * u;
            l.height = body_y + body_h;
            const int med = inner_h;
            const int rank_w = pixel_text_width(rank_str.c_str(), l.title_scale) + 4 * u;
            const int name_w = pixel_text_width(t.name.c_str(), l.title_scale);
            const int mode_w = pixel_text_width(mode, u) + 4 * u;
            const int row1_w = rank_w + 3 * u + name_w + 5 * u + mode_w;
            const int score_w = pixel_text_width(t.score.c_str(), l.blurb_scale) + 2 * u + pixel_text_width("PTS", u);
            const int tab_w = 4 * u + 5 * u + pixel_text_width(head, u) + 4 * u;
            l.width = std::max(l.pad + med + 4 * u + std::max(row1_w, score_w) + l.pad, tab_w + 10 * u);
        };
        compute();
        if (l.width > max_width && l.blurb_scale > u + 1) {
            l.blurb_scale = u + 1;
            compute();
        }
        if (l.width > max_width && l.title_scale > u) {
            l.title_scale = u;
            compute();
        }
        if (l.width <= max_width || l.unit == 1) break;
    }
    return l;
}

void render_leaderboard(const LeaderboardToast& t, const ToastLayout& l, bool keyed, std::vector<std::uint32_t>& px) {
    const int u = l.unit, W = l.width, H = l.height;
    const int rank = std::max(1, t.rank);
    const bool is_wr = rank == 1;
    const bool is_podium = rank <= 3;
    const bool is_top10 = rank <= 10;
    const std::uint32_t cut = keyed ? kToastKeyClear : kCard;
    px.assign(std::size_t(W) * std::size_t(H), cut);

    const int tab_h = leaderboard_tab_height(u);
    const int body_y = tab_h - u;
    const int body_h = H - body_y;

    // Rank-tiered broadcast studio palette.
    const std::uint32_t panel_hi = is_wr ? 0x4A1D88 : is_podium ? 0x1F3EA6 : is_top10 ? 0x1B3696 : 0x1C3080;
    const std::uint32_t panel_lo = is_wr ? 0x14062C : is_podium ? 0x070E36 : is_top10 ? 0x060C2E : 0x060A26;
    const std::uint32_t frame_hi = is_wr ? 0xFFF4A8 : is_podium ? 0xFFE680 : 0xFF5660;
    const std::uint32_t frame_mid = is_wr ? 0xE8A620 : is_podium ? 0xD89824 : 0xC8102E;
    const std::uint32_t frame_lo = is_wr ? 0x8C520C : is_podium ? 0x7A4A0E : 0x6A0614;

    // 1. Studio panel fill with vertical gradient, CRT scanlines and broadcast chevrons.
    for (int y = body_y; y < H; ++y) {
        const float fy = body_h > 1 ? float(y - body_y) / float(body_h - 1) : 0.f;
        std::uint32_t base = mix(panel_hi, panel_lo, fy);
        if (((y - body_y) / u) & 1) base = mix(base, 0x000000, 0.18f);
        for (int x = 0; x < W; ++x) {
            std::uint32_t c = base;
            // Subtle diagonal broadcast chevrons on the right half of the chyron.
            if (x > W / 2) {
                const int rel_y = (y - body_y) - body_h / 2;
                const int band = ((x - std::abs(rel_y)) / (4 * u)) & 3;
                if (band == 0) c = mix(c, is_wr ? 0xFFE070 : 0x60C8FF, 0.08f);
            }
            px[std::size_t(y) * std::size_t(W) + std::size_t(x)] = c;
        }
    }

    // 2. Periodic diagonal spotlight sweep across the main plate.
    const double sweep_period = is_wr ? 1350.0 : 1850.0;
    const double sweep_t = std::fmod(std::max(0.0, t.age_ms - LeaderboardToastQueue::kOpenMs * 0.4), sweep_period);
    const int sweep = int(sweep_t * double(W + 2 * body_h) / (sweep_period * 0.55)) - body_h;
    const std::uint32_t sweep_col = is_wr ? 0xFFF2A8 : 0xFFFFFF;
    const float sweep_k = is_wr ? 0.30f : 0.22f;
    if (sweep > -body_h && sweep < W + body_h) {
        for (int y = body_y; y < H; ++y) {
            const int dy = y - body_y;
            for (int x = std::max(0, sweep - dy); x < std::min(W, sweep - dy + 7 * u); ++x) {
                const int d = x - (sweep - dy);
                const float k = d >= 2 * u && d < 5 * u ? sweep_k : sweep_k * 0.45f;
                auto& dst = px[std::size_t(y) * std::size_t(W) + std::size_t(x)];
                dst = mix(dst, sweep_col, k);
            }
        }
    }

    // 3. Bottom broadcast energy accent bar inside the plate.
    const int bar_x = 4 * u, bar_w = W - 8 * u, bar_y = H - 5 * u, bar_h = 2 * u;
    const int pulse_x = bar_w > 0 ? int(std::fmod(t.age_ms * 0.35 * u, double(bar_w + 16 * u))) - 8 * u : 0;
    const std::uint32_t bar_lo = is_wr ? 0x8A5208 : (t.board == 3 ? 0x8A0C18 : t.board == 2 ? 0x0C5A30 : t.board == 1 ? 0x0A4A68 : 0x7A0C1E);
    const std::uint32_t bar_hi = is_wr ? 0xFFE870 : (t.board == 3 ? 0xB2FF3A : t.board == 2 ? 0x50E890 : t.board == 1 ? 0x38D8FF : 0xFF5A5A);
    for (int x = 0; x < bar_w; ++x) {
        const float dist = std::abs(float(x - pulse_x)) / float(std::max(1, 8 * u));
        const float glow = std::max(0.f, 1.f - dist);
        const std::uint32_t c = mix(mix(bar_lo, bar_hi, 0.35f), 0xFFFFFF, glow * 0.72f);
        fill(px, l, bar_x + x, bar_y, 1, bar_h, c);
    }

    // 4. Triple-beveled outer marquee frame around the main plate.
    auto ring = [&](int k, std::uint32_t top, std::uint32_t bottom) {
        fill(px, l, k * u, body_y + k * u, W - 2 * k * u, u, top);
        fill(px, l, k * u, H - (k + 1) * u, W - 2 * k * u, u, bottom);
        fill(px, l, k * u, body_y + k * u, u, body_h - 2 * k * u, top);
        fill(px, l, W - (k + 1) * u, body_y + k * u, u, body_h - 2 * k * u, bottom);
    };
    ring(0, kOutline, kOutline);
    ring(1, frame_hi, frame_mid);
    ring(2, frame_mid, frame_lo);
    ring(3, 0x080614, 0x080614);

    // 5. Chasing marquee bulbs around the perimeter (skipping the centre tab opening).
    const char* head = leaderboard_headline(rank);
    const int tab_w = 4 * u + 5 * u + pixel_text_width(head, u) + 4 * u;
    const int tab_x = (W - tab_w) / 2;
    const double bulb_ms = is_wr ? 55.0 : is_podium ? 68.0 : 82.0;
    const int phase = int(t.age_ms / bulb_ms), bulb = 2 * u, step = 5 * u;
    int bidx = 0;
    auto light = [&](int x, int y) {
        const int k = bidx++ + phase;
        if (is_wr) {
            const bool hot = (k % 6) < 2;
            fill(px, l, x, y, bulb, bulb, hot ? kBulbCore : kBulbGlow);
            fill(px, l, x + u / 2, y + u / 2, u, u, hot ? 0xFFFFFF : kBulbCore);
            return;
        }
        const bool hot = is_podium && (k % 5 == 0);
        const bool on = (k % 3) != 0 || hot;
        fill(px, l, x, y, bulb, bulb, hot ? kBulbCore : on ? kBulbGlow : kBulbOff);
        if (on) fill(px, l, x + u / 2, y + u / 2, u, u, hot ? 0xFFFFFF : kBulbCore);
    };
    for (int x = 2 * u; x + bulb <= W - 2 * u; x += step) {
        if (x + bulb > tab_x - u && x < tab_x + tab_w + u) { ++bidx; continue; }
        light(x, body_y + u);
    }
    for (int y = body_y + u + step; y + bulb <= H - 2 * u; y += step) light(W - u - bulb, y);
    for (int x = W - 2 * u - bulb; x >= 2 * u; x -= step) light(x, H - u - bulb);
    for (int y = H - u - bulb - step; y >= body_y + 2 * u; y -= step) light(u, y);

    // Chamfered 2u corners on the main plate.
    for (int row = 0; row < 2 * u; ++row) {
        const int cw = row < u ? 2 * u : u;
        fill(px, l, 0, body_y + row, cw, 1, cut);
        fill(px, l, W - cw, body_y + row, cw, 1, cut);
        fill(px, l, 0, H - 1 - row, cw, 1, cut);
        fill(px, l, W - cw, H - 1 - row, cw, 1, cut);
    }

    // 6. Protruding top broadcast eyebrow tab ("● NEW WORLD RECORD!" / "● GLOBAL LEADERBOARD").
    const std::uint32_t tab_hi = is_wr ? 0xFFE468 : 0xE81C38;
    const std::uint32_t tab_lo = is_wr ? 0xB87010 : 0x7E0818;
    const std::uint32_t tab_rim = is_wr ? 0xFFF8C0 : 0xFF6A78;
    fill(px, l, tab_x, 0, tab_w, tab_h, kOutline);
    for (int y = u; y < tab_h; ++y) {
        const float fy = float(y - u) / float(std::max(1, tab_h - u - 1));
        fill(px, l, tab_x + u, y, tab_w - 2 * u, 1, mix(tab_hi, tab_lo, fy));
    }
    fill(px, l, tab_x + u, u, tab_w - 2 * u, u, tab_rim);   // specular top lip
    fill(px, l, tab_x + u, tab_h - u, tab_w - 2 * u, u, frame_mid);   // seamless join to frame
    // Chamfer top corners of the tab.
    for (int row = 0; row < 2 * u; ++row) {
        const int cw = row < u ? 2 * u : u;
        fill(px, l, tab_x, row, cw, 1, cut);
        fill(px, l, tab_x + tab_w - cw, row, cw, 1, cut);
    }
    // Pulsing LIVE broadcast tally LED + headline text.
    const bool led_on = (int(t.age_ms / 320.0) & 1) == 0 || is_wr;
    const int led_s = 3 * u, led_x = tab_x + 3 * u, led_y = 2 * u + (8 * u - led_s) / 2;
    fill(px, l, led_x, led_y, led_s, led_s, kOutline);
    fill(px, l, led_x + u / 2, led_y + u / 2, led_s - u, led_s - u,
         led_on ? (is_wr ? 0xFFF8D0 : 0xFF2840) : 0x520812);
    if (led_on) fill(px, l, led_x + u, led_y + u, std::max(1, u / 2), std::max(1, u / 2), 0xFFFFFF);
    const int htx = tab_x + 8 * u, hty = 2 * u, hsh = std::max(1, u / 2);
    text(px, l, htx + hsh, hty + hsh, head, u, is_wr ? 0xFFF4A8 : 0x2A040A);
    text(px, l, htx, hty, head, u, is_wr ? 0x280E00 : 0xFFF4B8);

    // 7. Left Hero Medallion: double-beveled chrome/gold shield + 15x15 rank emblem.
    const int row1_h = 8 * l.title_scale + 4 * u;
    const int row2_h = 8 * l.blurb_scale;
    const int inner_h = row1_h + l.gap + row2_h;
    const int med = inner_h;
    const int mx = l.pad, my = body_y + l.pad;
    fill(px, l, mx, my, med, med, kOutline);
    fill(px, l, mx + u, my + u, med - 2 * u, med - 2 * u, is_wr ? kGoldShade : kChromeLo);
    fill(px, l, mx + u, my + u, med - 2 * u, u, is_wr ? 0xFFF4A8 : kChromeHi);
    fill(px, l, mx + u, my + u, u, med - 2 * u, is_wr ? 0xFFF4A8 : kChromeHi);
    const int fx = mx + 2 * u, fy = my + 2 * u, fs = med - 4 * u;
    const std::uint32_t m_ctr = is_wr ? 0x6A169E : is_podium ? 0xA81230 : 0x162E78;
    const std::uint32_t m_edge = is_wr ? 0x24063E : is_podium ? 0x420612 : 0x070E28;
    for (int y = 0; y < fs; ++y) {
        for (int x = 0; x < fs; ++x) {
            const float dx = (float(x) + 0.5f) / float(std::max(1, fs)) * 2.f - 1.f;
            const float dy = (float(y) + 0.5f) / float(std::max(1, fs)) * 2.f - 1.f;
            const float d = std::min(1.f, std::sqrt(dx * dx + dy * dy));
            px[std::size_t(fy + y) * std::size_t(W) + std::size_t(fx + x)] = mix(m_ctr, m_edge, d * d);
        }
    }
    fill(px, l, fx, fy, fs, u, mix(m_ctr, 0xFFFFFF, 0.35f));   // top glass glare

    // 15x15 pixel-art emblems: Crown (#1), Championship Trophy (#2..#10), Smash TV Set (#11+).
    static constexpr const char* kCrown[15] = {
        "...............",
        "......Y.Y......",
        ".......W.......",
        ".Y....GGG....Y.",
        ".W...GHGHG...W.",
        "GGG..GGGGG..GGG",
        "GHGG.GRRRG.GGBG",
        "GGGGGGGGGGGGGGG",
        "GGWGGGRRRGGGWGG",
        ".GGGGGGGGGGGGG.",
        ".GCCCCCCCCCCCG.",
        ".GHHHHHHHHHHHG.",
        "..GGGGGGGGGGG..",
        "..SSSSSSSSSSS..",
        "..............."};
    static constexpr const char* kTrophy[15] = {
        "...............",
        "..GGGGGGGGGGG..",
        ".GHHHHHHHHHHHG.",
        "GGGGGGGGGGGGGGG",
        "G.GHGGWGGGGGG.G",
        "G.GHHGGGGGGSG.G",
        ".GGHGGGGGGGSGG.",
        "..GGGGGGGGGSG..",
        "...GGGGGGGSG...",
        "....GGGGGSG....",
        "......GGG......",
        ".....GGGGG.....",
        "...GHHHHHHHG...",
        "..SSSSSSSSSSS..",
        "..............."};
    static constexpr const char* kTvSet[15] = {
        "....A.....A....",
        ".....A...A.....",
        "......A.A......",
        ".OOOOOOOOOOOOO.",
        ".OHHHHHHHHHHHO.",
        ".OHRRRRRRRRHKO.",
        ".OHRRRYRYRRHLO.",
        ".OHRRYWYRYRHKO.",
        ".OHRRYYYYRRHLO.",
        ".OHRRRYRYRRHLO.",
        ".OHRRRRRRRRHKO.",
        ".OHHHHHHHHHHHO.",
        ".OLLLLLLLLLLLO.",
        "..OO.......OO..",
        "..............."};
    const char* const* art = is_wr ? kCrown : is_top10 ? kTrophy : kTvSet;
    const int cell = std::max(1, (fs - 2 * u) / 15);
    const int ax = fx + (fs - 15 * cell) / 2, ay = fy + (fs - 15 * cell) / 2;
    const bool glint = (int(t.age_ms / 240.0) & 1) == 0;
    for (int r = 0; r < 15; ++r) {
        for (int k = 0; k < 15; ++k) {
            std::uint32_t c;
            switch (art[r][k]) {
            case 'G': c = 0xF0B228; break;
            case 'H': c = 0xFFF098; break;
            case 'S': c = 0x9C6010; break;
            case 'W': c = glint ? 0xFFFFFF : 0xFFF4B8; break;
            case 'Y': c = glint ? 0xFFF8D0 : 0xFFD030; break;
            case 'R': c = 0xE01838; break;
            case 'B': c = 0x38D8FF; break;
            case 'C': c = 0xA81234; break;
            case 'A': c = kChromeHi; break;
            case 'O': c = kOutline; break;
            case 'L': c = kChromeLo; break;
            case 'K': c = kGold; break;
            default: continue;
            }
            fill(px, l, ax + k * cell, ay + r * cell, cell, cell, c);
        }
    }

    // 8. Right content column: Row 1 (Rank Shield + Name + Mode Pill), Row 2 (Hero Score + PTS).
    const int cx = mx + med + 4 * u;
    const int r1y = body_y + l.pad;
    const int sh = std::max(1, u / 2);

    // Rank Shield Pill
    const std::string rank_str = "#" + std::to_string(rank);
    const int rw = pixel_text_width(rank_str.c_str(), l.title_scale) + 4 * u;
    const int rh = row1_h;
    const std::uint32_t r_bg = rank == 1 ? 0xE6A418 : rank == 2 ? 0xA8B8CC : rank == 3 ? 0xB85E20 : 0xC81432;
    const std::uint32_t r_hi = rank == 1 ? 0xFFF4A0 : rank == 2 ? 0xF0F8FF : rank == 3 ? 0xFFC080 : 0xFF6878;
    const std::uint32_t r_fg = rank <= 2 ? 0x1A0A00 : (rank == 3 ? 0xFFF4DC : 0xFFFFFF);
    fill(px, l, cx, r1y, rw, rh, kOutline);
    fill(px, l, cx + u, r1y + u, rw - 2 * u, rh - 2 * u, r_bg);
    fill(px, l, cx + u, r1y + u, rw - 2 * u, u, r_hi);
    if (rank >= 3) text(px, l, cx + 2 * u + sh, r1y + 2 * u + sh, rank_str.c_str(), l.title_scale, 0x2A040A);
    text(px, l, cx + 2 * u, r1y + 2 * u, rank_str.c_str(), l.title_scale, r_fg);

    // Player Name
    const int nx = cx + rw + 3 * u;
    const int ny = r1y + 2 * u;
    const std::uint32_t name_col = is_wr
        ? mix(0xFFFFFF, 0xFFF2A0, 0.5f + 0.5f * float(std::sin(t.age_ms * 0.008)))
        : 0xFFFFFF;
    text(px, l, nx + u, ny + u, t.name.c_str(), l.title_scale, 0x060414);
    text(px, l, nx, ny, t.name.c_str(), l.title_scale, name_col);

    // Mode Badge Pill (right-aligned)
    const char* mode = leaderboard_mode_tag(t.board);
    const int mw = pixel_text_width(mode, u) + 4 * u;
    const int mh = 8 * u + 4 * u;
    const int modex = W - l.pad - mw;
    const int modey = r1y + (rh - mh) / 2;
    const std::uint32_t m_bg = t.board == 2 ? 0x127A44 : t.board == 1 ? 0x0C6888 : 0x982414;
    const std::uint32_t m_hi = t.board == 2 ? 0x7CF0A8 : t.board == 1 ? 0x68E8FF : 0xFFB868;
    fill(px, l, modex, modey, mw, mh, kOutline);
    fill(px, l, modex + u, modey + u, mw - 2 * u, mh - 2 * u, m_bg);
    fill(px, l, modex + u, modey + u, mw - 2 * u, u, m_hi);
    text(px, l, modex + 2 * u + sh, modey + 2 * u + sh, mode, u, 0x040814);
    text(px, l, modex + 2 * u, modey + 2 * u, mode, u, 0xFFFFFF);

    // Subtle divider hairline between Row 1 and Row 2.
    const int div_y = r1y + rh + l.gap / 2;
    for (int x = cx; x < W - l.pad; ++x) {
        auto& dst = px[std::size_t(div_y) * std::size_t(W) + std::size_t(x)];
        dst = mix(dst, is_wr ? 0xFFE880 : 0x80C8FF, 0.28f);
    }

    // Row 2: Massive 3-stop gleaming gold-chrome Score + PTS label.
    const int sy = r1y + rh + l.gap;
    text(px, l, cx + u, sy + u, t.score.c_str(), l.blurb_scale, 0x160800);
    text_grad(px, l, cx, sy, t.score.c_str(), l.blurb_scale, 0xFFF8C0, 0xFFD838, 0xE08A10);
    const int pts_x = cx + pixel_text_width(t.score.c_str(), l.blurb_scale) + 2 * u;
    const int pts_y = sy + 8 * l.blurb_scale - 8 * u;
    text(px, l, pts_x + sh, pts_y + sh, "PTS", u, 0x060A1E);
    text(px, l, pts_x, pts_y, "PTS", u, 0x9EE8FF);

    // 9. Twinkling 4-point pixel sparkle stars over the broadcast plate.
    const int stars = is_wr ? 8 : is_podium ? 5 : is_top10 ? 3 : 2;
    for (int i = 0; i < stars; ++i) {
        const std::uint32_t star_hash = std::uint32_t(i + 7) * 2654435761u;
        const int sx = 4 * u + int(star_hash % std::uint32_t(std::max(1, W - 8 * u)));
        const int spy = body_y + 4 * u + int((star_hash >> 12) % std::uint32_t(std::max(1, body_h - 10 * u)));
        const double ph = std::fmod(t.age_ms + i * 165.0, 960.0);
        if (ph > 380.0) continue;
        const int arm = ph < 120.0 || ph > 260.0 ? 1 : 2;
        fill(px, l, sx, spy, u, u, 0xFFFFFF);
        for (int a = 1; a <= arm; ++a) {
            const std::uint32_t sc = a == 1 ? kBulbCore : (is_wr ? kGoldLit : 0x9EE8FF);
            fill(px, l, sx - a * u, spy, u, u, sc);
            fill(px, l, sx + a * u, spy, u, u, sc);
            fill(px, l, sx, spy - a * u, u, u, sc);
            fill(px, l, sx, spy + a * u, u, u, sc);
        }
    }
}

}  // namespace stv::host
