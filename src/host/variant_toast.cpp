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
                           int unit, int card_width) {
    const ToastHudEdge e = toast_hud_edge(player, wide);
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
        const int rare = t.rare ? pixel_text_width("RARE", l.blurb_scale) + 4 * l.unit + l.gap : 0;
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
        const int rare = t.rare ? pixel_text_width("RARE", l.blurb_scale) + 4 * l.unit + l.gap : 0;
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
    px.assign(std::size_t(W) * std::size_t(H), kPanelLo);
    // Studio panel: vertical blue gradient, darker scanline every other unit row.
    for (int y = 0; y < H; ++y) {
        std::uint32_t c = mix(kPanelHi, kPanelLo, H > 1 ? float(y) / float(H - 1) : 0.f);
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
    if (t.rare) {
        // Gold light sweep across the panel, repeating every 1.4 s.
        const int sweep = int(std::fmod(t.age_ms, 1400.0) * (W + 2 * H) / 700.0) - H;
        for (int y = 0; y < H; ++y)
            for (int x = std::max(0, sweep - y); x < std::min(W, sweep - y + 5 * u); ++x)
                px[std::size_t(y) * W + std::size_t(x)] = mix(px[std::size_t(y) * W + std::size_t(x)], kGoldLit, 0.35f);
    }
    ring(0, kOutline, kOutline);
    ring(1, kGoldLit, kGold);
    ring(2, kGold, kGoldShade);
    // Chasing marquee bulbs around the gold band: every third bulb dark, moving.
    const int phase = int(t.age_ms / (t.rare ? 60.0 : 110.0));
    const int bulb = 2 * u, step = 5 * u;
    int index = 0;
    auto light = [&](int x, int y) {
        const int k = index++ + phase;
        if (t.rare) {   // every bulb lit, a white-hot pair chasing through the gold
            const bool hot = k % 6 < 2;
            fill(px, l, x, y, bulb, bulb, hot ? kBulbCore : kBulbGlow);
            fill(px, l, x + u / 2, y + u / 2, u, u, hot ? 0xFFFFFF : kBulbCore);
            return;
        }
        const bool on = k % 3 != 0;
        fill(px, l, x, y, bulb, bulb, on ? kBulbGlow : kBulbOff);
        if (on) fill(px, l, x + u / 2, y + u / 2, u, u, kBulbCore);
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
    if (t.rare) {   // white-gold shimmer, 0.8 s cycle
        const float k = 0.5f + 0.5f * float(std::sin(t.age_ms * 0.00785));
        title = mix(kGoldLit, 0xFFFFFF, k * 0.8f);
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
    if (t.rare) {
        // Gold "RARE" plate, vertically centred on the badge.
        const int rw = pixel_text_width("RARE", l.blurb_scale) + 4 * u, rh = 8 * l.blurb_scale + 2 * u;
        const int rx = bx - l.gap - rw, ry = by + (bh - rh) / 2;
        fill(px, l, rx, ry, rw, rh, kOutline);
        fill(px, l, rx + u, ry + u, rw - 2 * u, rh - 2 * u, kGold);
        fill(px, l, rx + u, ry + u, rw - 2 * u, u, kGoldLit);
        text(px, l, rx + 2 * u, ry + u, "RARE", l.blurb_scale, kTitleShadow);
    }
    if (*t.blurb) {
        const int ty = l.pad + 8 * l.title_scale + l.gap, sh = std::max(1, u / 2);
        text(px, l, tx + sh, ty + sh, t.blurb, l.blurb_scale, 0x000418);
        text(px, l, tx, ty, t.blurb, l.blurb_scale, kBlurb);
    }
    if (t.rare) {
        // Twinkling gold stars over the panel: fixed spots, each on its own 0.9 s cycle.
        for (int i = 0; i < 7; ++i) {
            const std::uint32_t hsh = std::uint32_t(i + 1) * 2654435761u;
            const int sx = 4 * u + int(hsh % std::uint32_t(std::max(1, W - 8 * u)));
            const int sy = 4 * u + int((hsh >> 12) % std::uint32_t(std::max(1, H - 8 * u)));
            const double ph = std::fmod(t.age_ms + i * 130.0, 900.0);
            if (ph > 360.0) continue;
            const int arm = ph < 120.0 || ph > 240.0 ? 1 : 2;
            fill(px, l, sx, sy, u, u, 0xFFFFFF);
            for (int a = 1; a <= arm; ++a) {
                const std::uint32_t c = a == 1 ? kBulbCore : kGoldLit;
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
    l.width = std::max(l.width, fixed + title_row);
    l.height = 2 * l.pad + 8 * (l.unit + 1) + l.gap + 8 * l.blurb_scale;   // same height as a pickup card
    overflow_px = std::max(0, ticker - (l.width - fixed));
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
    text(px, l, tx + u, l.pad + u, t.title.c_str(), l.title_scale, kTitleShadow);
    text(px, l, tx, l.pad, t.title.c_str(), l.title_scale, kTitle);
    if (t.points > 0) {
        const std::string pts = "+" + std::to_string(t.points);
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
    const std::string head = t.ticker.substr(0, std::min<std::size_t>(t.ticker.size(), 9));
    text(px, l, x + sh, ty + sh, t.ticker.c_str(), l.blurb_scale, 0x000418, tx, tr);
    text(px, l, x, ty, t.ticker.c_str(), l.blurb_scale, kBlurb, tx, tr);
    text(px, l, x, ty, head.c_str(), l.blurb_scale, kGoldLit, tx, tr);
}

void LeaderboardToastQueue::push(std::string name, std::uint64_t score, int rank, bool wide) {
    if (items_.size() >= kMaxQueued) items_.erase(items_.begin() + (items_.front().age_ms > 0 ? 1 : 0));
    std::string digits = std::to_string(score), text;
    for (std::size_t i = 0; i < digits.size(); ++i) {
        if (i && (digits.size() - i) % 3 == 0) text.push_back(',');
        text.push_back(digits[i]);
    }
    for (auto& c : name) if (c >= 'a' && c <= 'z') c = char(c - 'a' + 'A');
    items_.push_back({std::move(name), std::move(text), rank, wide, 0});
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
std::string leaderboard_header(const LeaderboardToast& t) {
    return std::string(t.wide ? "WIDESCREEN" : "ARCADE") + " GLOBAL #" + std::to_string(t.rank);
}
// The TV icon fills the plate inside the bulb frame: 13 cells of an integer size.
int leaderboard_cell(const ToastLayout& l) { return std::max(1, (l.height - 6 * l.unit) / 13); }
int leaderboard_icon(const ToastLayout& l) { return 13 * leaderboard_cell(l); }
}  // namespace

ToastLayout leaderboard_layout(const LeaderboardToast& t, int unit, int max_width) {
    ToastLayout l;
    const std::string head = leaderboard_header(t);
    const std::string line = t.name + "  " + t.score;
    for (l.unit = std::max(1, unit);; --l.unit) {
        l.title_scale = l.unit;          // small gold header
        l.blurb_scale = l.unit + 1;      // name + score, the part that matters
        l.pad = 5 * l.unit;
        l.gap = 2 * l.unit;
        l.height = 2 * l.pad + 8 * l.title_scale + l.gap + 8 * l.blurb_scale;
        const int fixed = 4 * l.unit + leaderboard_icon(l) + 3 * l.unit + l.pad;
        l.width = fixed + std::max(pixel_text_width(head.c_str(), l.title_scale), pixel_text_width(line.c_str(), l.blurb_scale));
        if (l.width <= max_width || l.unit == 1) break;
    }
    return l;
}

void render_leaderboard(const LeaderboardToast& t, const ToastLayout& l, bool keyed, std::vector<std::uint32_t>& px) {
    const int u = l.unit, W = l.width, H = l.height;
    constexpr std::uint32_t kRed = 0xC8102E, kRedLit = 0xFF4A4A, kRedShade = 0x6A0612;
    px.assign(std::size_t(W) * std::size_t(H), kPanelLo);
    // Studio-blue plate with CRT scanlines.
    for (int y = 0; y < H; ++y) {
        std::uint32_t c = mix(kPanelHi, kPanelLo, H > 1 ? float(y) / float(H - 1) : 0.f);
        if ((y / u) & 1) c = mix(c, 0x000000, 0.22f);
        fill(px, l, 0, y, W, 1, c);
    }
    // A spotlight sweep as it lands.
    const int sweep = int((t.age_ms - LeaderboardToastQueue::kOpenMs) * W / 550.0);
    if (sweep > -H && sweep < W + H)
        for (int y = 0; y < H; ++y)
            for (int x = std::max(0, sweep - y); x < std::min(W, sweep - y + 6 * u); ++x)
                px[std::size_t(y) * W + std::size_t(x)] = mix(px[std::size_t(y) * W + std::size_t(x)], 0xFFFFFF, 0.28f);
    auto ring = [&](int k, std::uint32_t top, std::uint32_t bottom) {
        fill(px, l, k * u, k * u, W - 2 * k * u, u, top);
        fill(px, l, k * u, H - (k + 1) * u, W - 2 * k * u, u, bottom);
        fill(px, l, k * u, k * u, u, H - 2 * k * u, top);
        fill(px, l, W - (k + 1) * u, k * u, u, H - 2 * k * u, bottom);
    };
    ring(0, kOutline, kOutline);
    ring(1, kRedLit, kRed);
    ring(2, kRed, kRedShade);
    // Chasing marquee bulbs, gold on the red frame.
    const int phase = int(t.age_ms / 80.0), bulb = 2 * u, step = 5 * u;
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
    // Icon: a little TV set with antennae showing a gold star.
    static constexpr const char* tv[13] = {
        "...A.....A...", "....A...A....", ".....A.A.....", "OOOOOOOOOOOOO", "OHHHHHHHHHHHO",
        "OHRRRRYRRRHKO", "OHRRRYYYRRHLO", "OHRRYYYYYRHKO", "OHRRRYYYRRHLO", "OHRRRYRYRRHLO",
        "OHHHHHHHHHHHO", "OLLLLLLLLLLLO", ".OO.......OO."};
    const int cell = leaderboard_cell(l), icon = 13 * cell, ix = 4 * u, iy = (H - icon) / 2;
    const bool blink = int(t.age_ms / 260.0) & 1;
    for (int r = 0; r < 13; ++r)
        for (int k = 0; k < 13; ++k) {
            std::uint32_t c;
            switch (tv[r][k]) {
            case 'A': case 'H': c = kChromeHi; break;
            case 'O': c = kOutline; break;
            case 'L': c = kChromeLo; break;
            case 'K': c = kGold; break;
            case 'R': c = 0xD8203A; break;
            case 'Y': c = blink ? kBulbCore : kGoldLit; break;
            default: continue;
            }
            fill(px, l, ix + k * cell, iy + r * cell, cell, cell, c);
        }
    // Line 1: header; line 2: NAME (white) then the score (gold).
    const int tx = ix + icon + 3 * u, sh = std::max(1, u / 2);
    const std::string head = leaderboard_header(t);
    text(px, l, tx + sh, l.pad + sh, head.c_str(), l.title_scale, kTitleShadow);
    text(px, l, tx, l.pad, head.c_str(), l.title_scale, kTitle);
    const int ly = l.pad + 8 * l.title_scale + l.gap;
    const std::string line = t.name + "  " + t.score;
    text(px, l, tx + sh, ly + sh, line.c_str(), l.blurb_scale, 0x000418);
    text(px, l, tx, ly, t.name.c_str(), l.blurb_scale, 0xFFFFFF);
    text(px, l, tx + pixel_text_width((t.name + "  ").c_str(), l.blurb_scale), ly, t.score.c_str(), l.blurb_scale, kGoldLit);
}

}  // namespace stv::host
