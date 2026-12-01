#pragma once
// Main-menu Compendium: every Widescreen weapon/power-up variant (all 300) on one
// game-show prize wall. Twelve rows, one per family, 25 prizes each, Normal on the
// left through Strong and Powerful to the Ultras glowing at the right end. A prize
// stays blanked out (a dark silhouette in a dimmed tier frame) until it has been
// picked up in a Widescreen game (AchievementProfile::seen); then the wall shows
// its emblem and the detail card its name, tier, pickup, effect, show notes
// (crazy.md), kill tally and boss-room rule. Prizes found since the last visit
// flash NEW until the cursor lands on them (AchievementProfile::viewed).
// Host presentation only: reads the saved profile and generated tables, never
// machine state. The prize frame is original port art (no ROM pixels).
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include "stv/gsp/variant_emblems.hpp"
#include "stv/gsp/variants.hpp"
#include "stv/host/achievements.hpp"
#include "stv/host/arcade_menu_win.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace stv::host {

#include "stv/host/compendium_text.inc"
static_assert(sizeof(kVariantNotes) / sizeof(kVariantNotes[0]) == gsp::kVariantCount, "one note per variant");

class CompendiumBrowser {
public:
    static constexpr int kRows = int(gsp::VariantFamily::Count), kCols = 25;
    static constexpr int kTileW = 16, kTileH = 15;   // prize frame pixels: 2-pixel rim + bevel around the 12x11 emblem

    // Opens on the first prize found since the last visit, else where the cursor was left.
    void open(const AchievementProfile& p) {
        open_ = true;
        opened_ = 0;   // the wall lights up on the first frame drawn
        const auto& t = table();
        for (int r = 0; r < kRows; ++r)
            for (int c = 0; c < t.count[r]; ++c)
                if (is_new(p, t.id[r][c])) { row_ = r; col_ = c; return; }
    }
    void close() { open_ = false; }
    bool is_open() const { return open_; }
    std::uint16_t selected() const { return table().id[row_][col_]; }

    void key(WPARAM wp) {
        const auto& t = table();
        switch (wp) {
        case VK_UP: row_ = (row_ + kRows - 1) % kRows; break;
        case VK_DOWN: row_ = (row_ + 1) % kRows; break;
        case VK_LEFT:
            if (--col_ < 0) { row_ = (row_ + kRows - 1) % kRows; col_ = t.count[row_] - 1; }
            break;
        case VK_RIGHT:
            if (++col_ >= t.count[row_]) { row_ = (row_ + 1) % kRows; col_ = 0; }
            break;
        case VK_RETURN: case VK_NEXT: row_ = (row_ + 1) % kRows; break;   // A: next family
        case VK_PRIOR: row_ = (row_ + kRows - 1) % kRows; break;
        case VK_HOME: row_ = col_ = 0; break;
        case VK_END: row_ = kRows - 1; col_ = t.count[row_] - 1; break;
        case VK_ESCAPE: case VK_BACK: open_ = false; break;
        default: break;
        }
        col_ = std::clamp(col_, 0, std::max(0, t.count[row_] - 1));
    }

    void draw(HDC dc, int cw, int ch, const ArcadeMenuFont* font, const AchievementProfile& p, unsigned long long ms) {
        if (!open_ || cw < 320 || ch < 200) return;
        const auto& t = table();
        if (!opened_) opened_ = ms ? ms : 1;
        const unsigned long long age = ms >= opened_ ? ms - opened_ : 0;
        auto fill = [&](int l, int tp, int r, int b, COLORREF c) {
            RECT box{l, tp, r, b}; SetDCBrushColor(dc, c); FillRect(dc, &box, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
        };
        auto text = [&](RECT r, const std::string& s, bool large, COLORREF ink, COLORREF paper, UINT align = DT_LEFT) {
            if (font) { font->draw(dc, r, s, large, ink, paper, align); return; }
            SetBkMode(dc, TRANSPARENT); SetTextColor(dc, ink);
            DrawTextA(dc, s.c_str(), int(s.size()), &r, align | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
        };
        const COLORREF steel = RGB(84, 159, 158), dark = RGB(9, 21, 30), red = RGB(127, 26, 28), gold = RGB(255, 212, 78);
        const COLORREF white = RGB(236, 240, 232), ink = RGB(4, 8, 12), blue = RGB(170, 220, 255), slate = RGB(16, 28, 38);
        const COLORREF rim_dim = RGB(48, 86, 90), purple = RGB(36, 12, 54), bulb_on = RGB(255, 250, 220), bulb_off = RGB(200, 110, 30);

        // Tallies.
        int found = 0, fresh = 0;
        std::array<int, 5> tier_found{}, tier_total{};
        std::array<int, kRows> row_found{};
        for (int r = 0; r < kRows; ++r)
            for (int c = 0; c < t.count[r]; ++c) {
                const auto v = t.id[r][c];
                const int tier = gsp::variant_tier(gsp::Variant(v));
                ++tier_total[std::size_t(tier)];
                if (p.seen[v]) { ++found; ++tier_found[std::size_t(tier)]; ++row_found[std::size_t(r)]; }
                fresh += is_new(p, v);
            }

        // Backdrop, frame, marquee.
        fill(0, 0, cw, ch, RGB(6, 10, 16));
        const int m = std::max(8, std::min(cw, ch) / 40);
        const int x0 = m, y0 = m, x1 = cw - m, y1 = ch - m, w = x1 - x0, h = y1 - y0;
        const int u = std::max(2, h / 270);
        fill(x0 + 3 * u, y0 + 3 * u, x1 + 3 * u, y1 + 3 * u, ink);
        fill(x0, y0, x1, y1, steel);
        fill(x0 + u, y0 + u, x1 - u, y1 - u, dark);
        const int head = std::max(34, h / 11);
        fill(x0 + u, y0 + u, x1 - u, y0 + head, red);
        fill(x0 + u, y0 + head, x1 - u, y0 + head + u, gold);
        const int bulb = std::max(3, head / 10), step = bulb * 3, chase = int(ms / 110);
        for (int i = 0, bx = x0 + 2 * u + bulb; bx < x1 - 2 * u - bulb; ++i, bx += step) {
            fill(bx, y0 + u + bulb / 2, bx + bulb, y0 + u + bulb / 2 + bulb, (i + chase) % 3 == 0 ? bulb_on : bulb_off);
            fill(bx, y0 + head - bulb - bulb / 2, bx + bulb, y0 + head - bulb / 2, (i + chase + 1) % 3 == 0 ? bulb_on : bulb_off);
        }
        text({x0 + w / 5, y0 + head / 4, x1 - w / 5, y0 + head * 3 / 4}, "THE COMPENDIUM", true, gold, red, DT_CENTER);

        // One line under the marquee: how many are found, and a progress bar.
        const int strip_t = y0 + head + u * 3, strip_h = std::max(14, h / 34);
        char line[128];
        static constexpr const char* kTierName[5] = {"", "NORMAL", "STRONG", "POWERFUL", "ULTRA"};
        std::snprintf(line, sizeof line, "%d / %d FOUND", found, int(gsp::kVariantCount) - 1);
        const int count_r = x0 + w * 22 / 100;
        text({x0 + m, strip_t, count_r, strip_t + strip_h}, line, true, gold, dark);
        const int bar_h = std::max(6, strip_h / 2), bar_t = strip_t + (strip_h - bar_h) / 2, bar_l = count_r + m;
        fill(bar_l, bar_t, x1 - m, bar_t + bar_h, ink);
        fill(bar_l + u, bar_t + u, bar_l + u + int(double(x1 - m - bar_l - 2 * u) * found / (int(gsp::kVariantCount) - 1)),
             bar_t + bar_h - u, gold);
        (void)tier_found; (void)tier_total; (void)fresh;

        // Prize wall geometry: integer pixel scale so every emblem stays crisp.
        const int foot = std::max(16, h / 26);
        // The wall takes the largest integer scale that leaves the detail card at least a fifth
        // of the board; the card then grows into whatever height is left.
        const int wall_t = strip_t + strip_h + u * 3, min_detail = std::max(100, h / 6);
        const int label_w = std::max(70, w * 11 / 100);
        const int s = std::max(1, std::min((w - 2 * m - label_w) / (kCols * (kTileW + 1)),
                                           (y1 - foot - min_detail - u * 8 - wall_t) / (kRows * (kTileH + 1))));
        const int px = (kTileW + 1) * s, py = (kTileH + 1) * s;
        const int grid_w = kCols * px - s, grid_h = kRows * py - s;
        const int bx = x0 + (w - label_w - grid_w) / 2, gx = bx + label_w;
        const int gy = wall_t + u * 2;
        const int detail_h = std::max(min_detail, y1 - foot - u * 4 - (gy + grid_h + u * 4));
        static constexpr const char* kFamily[kRows] = {"RIFLE MODS", "SPREAD SHOTS", "ROCKETS", "POD GUNS", "LOBBERS", "BOOTS",
                                                       "SHIELDS", "BUZZSAWS", "HELPERS", "EXTRA MEN", "SMART BOMBS", "SHOTGUNS"};
        for (int r = 0; r < kRows; ++r) {
            const int ry = gy + r * py, rh = kTileH * s;
            const bool on = r == row_;
            if (on) {   // the selected family row is lit like a game-show lane
                fill(bx - u, ry - s, gx + grid_w + s, ry + rh + s, RGB(28, 44, 58));
                fill(bx - u, ry - s, bx + u, ry + rh + s, gold);
            }
            const COLORREF lab = on ? RGB(28, 44, 58) : dark;
            const bool complete = row_found[std::size_t(r)] == t.count[r];
            text({bx + u * 3, ry + rh / 6, gx - u * 4, ry + rh * 5 / 6}, kFamily[r], true, complete ? gold : on ? white : steel, lab);
            if (complete) {   // set complete: a gold star at the end of the row
                const int sx = gx + grid_w + s * 4, cy = ry + rh / 2, k = std::max(3, rh / 3);
                fill(sx, cy - k / 4, sx + 2 * k, cy + k / 4 + 1, gold);
                fill(sx + k - k / 4, cy - k, sx + k + k / 4 + 1, cy + k, gold);
                fill(sx + k / 3, cy - k / 2, sx + 2 * k - k / 3, cy + k / 2, gold);
                if ((ms / 300 + unsigned(r)) % 4 == 0) fill(sx + k - 1, cy - 1, sx + k + 2, cy + 2, bulb_on);
            }
            for (int c = 0; c < t.count[r]; ++c) {
                const auto v = t.id[r][c];
                const int tx = gx + c * px;
                if (age < unsigned(c + r * 2) * 14u) { fill(tx, ry, tx + kTileW * s, ry + kTileH * s, RGB(12, 20, 28)); continue; }
                const bool flash = age < unsigned(c + r * 2) * 14u + 70u && p.seen[v];   // a white pop as each found prize lights
                blit(dc, tx, ry, s, tile(v, p.seen[v]));
                if (flash) { fill(tx, ry, tx + kTileW * s, ry + s, white); fill(tx, ry + (kTileH - 1) * s, tx + kTileW * s, ry + kTileH * s, white); }
                if (is_new(p, v) && ((ms / 250) & 1)) {   // NEW: a flashing red/gold flag on the top-right corner
                    fill(tx + (kTileW - 5) * s, ry - s, tx + (kTileW + 1) * s, ry + 4 * s, red);
                    fill(tx + (kTileW - 4) * s, ry, tx + kTileW * s, ry + 3 * s, gold);
                }
                if (p.seen[v] && gsp::variant_tier(gsp::Variant(v)) == 4 && (ms / 70 + v * 13) % 29 == 0) {
                    const int sx = tx + ((v * 5) % 12 + 2) * s, sy = ry + ((v * 3) % 10 + 2) * s;   // Ultra twinkle
                    fill(sx - s, sy, sx + 2 * s, sy + s, bulb_on); fill(sx, sy - s, sx + s, sy + 2 * s, bulb_on);
                }
            }
        }
        {   // Cursor: a breathing white/gold box with lock-on corners around the selected prize.
            const int tx = gx + col_ * px, ty = gy + row_ * py, tw = kTileW * s, th = kTileH * s;
            const int b = std::max(2, s), o = b + ((ms / 160) & 1 ? s : 0);
            const COLORREF cc = (ms / 200) & 1 ? white : gold;
            fill(tx - o, ty - o, tx + tw + o, ty - o + b, cc); fill(tx - o, ty + th + o - b, tx + tw + o, ty + th + o, cc);
            fill(tx - o, ty - o, tx - o + b, ty + th + o, cc); fill(tx + tw + o - b, ty - o, tx + tw + o, ty + th + o, cc);
            const int k = std::max(3, tw / 4);
            for (int sx : {-1, 1}) for (int sy : {-1, 1}) {
                const int cx = sx < 0 ? tx - o - b * 2 : tx + tw + o + b * 2, cy = sy < 0 ? ty - o - b * 2 : ty + th + o + b * 2;
                fill(std::min(cx, cx - sx * k), cy - b / 2, std::max(cx, cx - sx * k), cy + b / 2 + 1, red);
                fill(cx - b / 2, std::min(cy, cy - sy * k), cx + b / 2 + 1, std::max(cy, cy - sy * k), red);
            }
        }

        // Detail card: found prizes get their name, tier, effect, show notes and kill tally;
        // unfound ones only their silhouette and where to look.
        const std::uint16_t v = selected();
        const bool got = p.seen[v];
        const int tier = gsp::variant_tier(gsp::Variant(v));
        const int dl = x0 + m, dr = x1 - m, dt = y1 - foot - detail_h - u, db = y1 - foot - u;
        const COLORREF paper = got ? purple : slate;
        fill(dl + u * 2, dt + u * 2, dr + u * 2, db + u * 2, ink);
        fill(dl, dt, dr, db, got ? rim_rgb(tier, true) : rim_dim);
        fill(dl + u, dt + u, dr - u, db - u, paper);
        const int dh = db - dt;
        const int S = std::max(1, (dh - u * 12) / kTileH), iw = kTileW * S, ih = kTileH * S;
        const int ix = dl + u * 8, iy = dt + (dh - ih) / 2;
        if (got && tier >= 3) {   // Powerful: a breathing red halo; Ultra: chasing marquee bulbs round the prize
            const int g = u * 3 + (tier == 3 ? int((ms / 140) % 3) * u : 0);
            fill(ix - g, iy - g, ix + iw + g, iy + ih + g, tier == 4 ? RGB(80, 50, 10) : RGB(70, 20, 24));
            if (tier == 4) {
                const int bs = std::max(2, S), per = 2 * (iw + ih) + 8 * g, gap = bs * 3;
                for (int i = 0, n = per / gap; i < n; ++i) {
                    int q = i * gap, qx, qy;
                    const int W2 = iw + 2 * g, H2 = ih + 2 * g;
                    if (q < W2) { qx = q; qy = 0; } else if ((q -= W2) < H2) { qx = W2; qy = q; }
                    else if ((q -= H2) < W2) { qx = W2 - q; qy = H2; } else { q -= W2; qx = 0; qy = H2 - std::min(q, H2); }
                    const bool lit = (i + int(ms / 90)) % 3 == 0;
                    fill(ix - g + qx - bs / 2, iy - g + qy - bs / 2, ix - g + qx + bs / 2 + 1, iy - g + qy + bs / 2 + 1, lit ? bulb_on : gold);
                }
            }
        }
        blit(dc, ix, iy, S, tile(v, got));
        const int tl = ix + iw + u * 12, tr = dr - u * 8;
        const int base = achievement_detail::base_of_variant(v);
        if (!got) {   // locked: two calm lines, nothing else
            text({tl, dt + dh * 22 / 100, tr, dt + dh * 50 / 100}, "NOT FOUND YET", true, RGB(150, 172, 176), paper);
            std::snprintf(line, sizeof line, "LOOK IN %s PICKUPS", base >= 0 ? gsp::kBasePickupInfo[base].name : "WEAPON");
            text({tl, dt + dh * 58 / 100, tr, dt + dh * 74 / 100}, line, false, steel, paper);
        } else {
            const int stat_w = std::max(90, (tr - tl) / 6), text_r = tr - stat_w - u * 6;
            int y = dt + u * 5;
            const int r1 = dh * 24 / 100, r2 = dh * 16 / 100, r3 = dh * 15 / 100;
            text({tl, y, text_r, y + r1}, gsp::variant_info(gsp::Variant(v)).name, true, gold, paper);
            y += r1 + u * 3;
            const int pw = std::max(60, (text_r - tl) / 6);
            fill(tl, y, tl + pw, y + r2, rim_rgb(tier, true));
            text({tl + u * 2, y + u, tl + pw - u * 2, y + r2 - u}, kTierName[tier], true, ink, rim_rgb(tier, true), DT_CENTER);
            text({tl + pw + u * 5, y + r2 / 8, text_r, y + r2 * 7 / 8}, kFamily[std::size_t(gsp::variant_family(gsp::Variant(v)))], false, steel, paper);   // the name already says what it does
            y += r2 + u * 5;
            // Show notes: the largest line height (up to a seventh of the card) at which they fit.
            const std::string notes = kVariantNotes[v];
            const int avail = db - u * 4 - y;
            std::vector<std::string> lines;
            int lh = std::max(8, std::min(r3, dh / 7));
            for (; lh > 8; --lh) {
                lines = wrap(notes, std::max(20, (text_r - tl) * 9 / (lh * 6)));
                if (int(lines.size()) * lh <= avail) break;
            }
            if (lh <= 8) lines = wrap(notes, std::max(20, (text_r - tl) * 9 / (lh * 6)));
            for (std::size_t i = 0; i < lines.size() && y + int(i + 1) * lh <= db - u * 2; ++i)
                text({tl, y + int(i) * lh, text_r, y + int(i) * lh + lh * 8 / 10}, lines[i], false, blue, paper);
            // kill tally
            const int sl = tr - stat_w, sh = dh / 5;
            text({sl, dt + dh / 2 - sh, tr, dt + dh / 2 - sh / 4}, "KILLS", false, steel, paper, DT_RIGHT);
            text({sl, dt + dh / 2 - sh / 8, tr, dt + dh / 2 + sh}, number(p.variant_kills[v]), true, gold, paper, DT_RIGHT);
        }

        // Footer: just the controls.
        text({x0 + m, y1 - foot, x1 - m, y1 - u * 2}, "ARROWS  BROWSE        A  NEXT FAMILY        B  BACK", false, steel, dark, DT_CENTER);
    }

    // Prize-frame pixels (0x00RRGGBB, kTileW x kTileH) of variant v, found or blanked out.
    static const std::uint32_t* tile(std::uint16_t v, bool found) {
        static const auto tiles = [] {
            std::vector<std::uint32_t> all(gsp::kVariantCount * 2 * kTileW * kTileH, 0);
            for (std::size_t id = 1; id < gsp::kVariantCount; ++id)
                for (int f = 0; f < 2; ++f) paint(std::uint16_t(id), f != 0, &all[(id * 2 + std::size_t(f)) * kTileW * kTileH]);
            return all;
        }();
        return &tiles[(std::size_t(v < gsp::kVariantCount ? v : 0) * 2 + (found ? 1 : 0)) * kTileW * kTileH];
    }

    // Family rows: catalogue order, each sorted Normal..Ultra then by id.
    struct Table { std::uint16_t id[kRows][kCols]{}; int count[kRows]{}; };
    static const Table& table() {
        static const Table t = [] {
            Table x;
            for (int tier = 1; tier <= 4; ++tier)
                for (std::size_t id = 1; id < gsp::kVariantCount; ++id) {
                    if (gsp::variant_tier(gsp::Variant(id)) != tier) continue;
                    const int r = int(gsp::variant_family(gsp::Variant(id)));
                    if (r >= 0 && r < kRows && x.count[r] < kCols) x.id[r][x.count[r]++] = std::uint16_t(id);
                }
            return x;
        }();
        return t;
    }
    static bool is_new(const AchievementProfile& p, std::uint16_t v) { return v && v < p.seen.size() && p.seen[v] && !p.viewed[v]; }

private:
    static std::uint32_t rgb(int r, int g, int b) { return std::uint32_t(r) << 16 | std::uint32_t(g) << 8 | std::uint32_t(b); }
    static COLORREF rim_rgb(int tier, bool lit) {
        static constexpr int on[5][3] = {{120, 132, 150}, {120, 132, 150}, {240, 150, 40}, {235, 55, 55}, {255, 214, 64}};
        static constexpr int off[5][3] = {{44, 52, 62}, {44, 52, 62}, {96, 64, 30}, {96, 30, 34}, {116, 96, 30}};
        const auto& c = lit ? on[std::clamp(tier, 0, 4)] : off[std::clamp(tier, 0, 4)];
        return RGB(c[0], c[1], c[2]);
    }
    static void paint(std::uint16_t v, bool found, std::uint32_t* px) {
        const int tier = gsp::variant_tier(gsp::Variant(v));
        const COLORREF rc = rim_rgb(tier, found);
        const std::uint32_t rim = rgb(GetRValue(rc), GetGValue(rc), GetBValue(rc));
        const std::uint32_t face = found ? rgb(44, 14, 64) : rgb(16, 22, 30), lite = found ? rgb(92, 48, 124) : rgb(30, 40, 50);
        const std::uint32_t shade = found ? rgb(20, 6, 30) : rgb(8, 12, 16), ghost = rgb(40, 54, 66);
        for (int y = 0; y < kTileH; ++y)
            for (int x = 0; x < kTileW; ++x) {
                std::uint32_t c = face;
                if (x == 0 || y == 0 || x == kTileW - 1 || y == kTileH - 1) c = rim;
                else if (x == 1 || y == 1) c = lite;
                else if (x == kTileW - 2 || y == kTileH - 2) c = shade;
                px[y * kTileW + x] = c;
            }
        const auto* e = gsp::variant_emblem(gsp::Variant(v));
        if (!e) return;
        for (int y = 0; y < gsp::kEmblemH; ++y)
            for (int x = 0; x < gsp::kEmblemW; ++x) {
                const int k = gsp::emblem_key_index(e->rows[y][x]);
                if (k < 0) continue;
                const unsigned c = gsp::kEmblemRgb[k];
                px[(y + 2) * kTileW + (x + 2)] = found ? std::uint32_t(c & 0xffffffu) : ghost;
            }
    }
    static void blit(HDC dc, int x, int y, int scale, const std::uint32_t* px) {
        BITMAPINFO bi{};
        bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER); bi.bmiHeader.biWidth = kTileW; bi.bmiHeader.biHeight = -kTileH;
        bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32;
        SetStretchBltMode(dc, COLORONCOLOR);
        StretchDIBits(dc, x, y, kTileW * scale, kTileH * scale, 0, 0, kTileW, kTileH, px, &bi, DIB_RGB_COLORS, SRCCOPY);
    }
    static std::vector<std::string> wrap(const std::string& s, int chars) {
        std::vector<std::string> out;
        std::string line, word;
        auto push = [&] {
            if (word.empty()) return;
            if (line.empty()) line = word;
            else if (int(line.size() + 1 + word.size()) <= chars) line += " " + word;
            else { out.push_back(line); line = word; }
            word.clear();
        };
        for (char c : s) { if (c == ' ') push(); else word += c; }
        push();
        if (!line.empty()) out.push_back(line);
        return out;
    }
    static std::string number(std::uint64_t n) {
        std::string s = std::to_string(n);
        for (int i = int(s.size()) - 3; i > 0; i -= 3) s.insert(std::size_t(i), ",");
        return s;
    }
    bool open_ = false;
    int row_ = 0, col_ = 0;
    unsigned long long opened_ = 0;
};

}  // namespace stv::host
