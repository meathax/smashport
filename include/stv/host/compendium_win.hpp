#pragma once
// Main-menu Compendium: every Widescreen weapon/power-up variant (all 325) on one
// game-show prize wall. Thirteen rows, one per family, 25 prizes each, Normal on the
// left through Strong and Powerful to the Ultras glowing at the right end. A prize
// stays blanked out (a dark silhouette in a dimmed tier frame) until it has been
// picked up in a Widescreen game (AchievementProfile::seen); then the wall shows
// its emblem and the detail card its name, tier, pickup, effect, show notes
// (crazy.md), kill tally and boss-room rule. Beside the wall, the TEST RANGE
// (compendium_demo.hpp) has the player's contestant use the highlighted prize live. Prizes found since the last visit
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
#include "stv/host/compendium_demo.hpp"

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
    static constexpr int kTileW = 16, kTileH = 15;
    static constexpr const char* kFamily[kRows] = {"RIFLE MODS", "SPREAD SHOTS", "ROCKETS", "POD GUNS", "LOBBERS", "BOOTS",
                                                   "SHIELDS", "BUZZSAWS", "HELPERS", "EXTRA MEN", "SMART BOMBS", "SHOTGUNS", "TURRETS"};   // prize frame pixels: a 1-pixel rim around the 14x13 emblem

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

    void draw(HDC dc, int cw, int ch, const ArcadeMenuFont* font, const AchievementProfile& p, unsigned long long ms,
              const gsp::Machine* machine = nullptr, int character = 0, int style = 0) {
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
        // Every pixel is painted about once: margins, then frames as border strips (no stacked
        // full-size fills; at 4K each one is ~33 MB of writes).
        const int m = std::max(8, std::min(cw, ch) / 40);
        const int x0 = m, y0 = m, x1 = cw - m, y1 = ch - m, w = x1 - x0, h = y1 - y0;
        const int u = std::max(2, h / 270);
        const COLORREF bg = RGB(6, 10, 16);
        fill(0, 0, cw, y0, bg); fill(0, y1, cw, ch, bg); fill(0, y0, x0, y1, bg); fill(x1, y0, cw, y1, bg);
        panel(fill, x0, y0, x1, y1, std::max(1, u / 2), 0, ink, RGB(36, 60, 66), -1);
        // Minimal header: the title on the board colour over one thin gold rule.
        const int head = std::max(30, h / 13);
        fill(x0 + u, y0 + u, x1 - u, y0 + head, dark);
        fill(x0 + m, y0 + head, x1 - m, y0 + head + std::max(1, u / 2), gold);
        text({x0 + w / 4, y0 + head / 4, x1 - w / 4, y0 + head * 3 / 4}, "THE COMPENDIUM", true, gold, dark, DT_CENTER);

        // One line under the marquee: how many are found, and a progress bar.
        const int strip_t = y0 + head + u * 3, strip_h = std::max(14, h / 34);
        // Layout: the prize wall on the left at the largest integer scale that leaves the test
        // range at least 28% of the board, the range standing tall on the right, the detail card
        // under the wall. Family names live on the range header and the card, not a label column.
        const int foot = std::max(16, h / 26);
        const int wall_t = strip_t + strip_h + u * 3, min_detail = std::max(100, h / 6);
        const int inner = w - 2 * m;
        int s = std::max(1, std::min(inner * 72 / 100 / (kCols * (kTileW + 1)),
                                     (y1 - foot - min_detail - u * 8 - wall_t) / (kRows * (kTileH + 1))));
        const int px = (kTileW + 1) * s, py = (kTileH + 1) * s;
        const int grid_w = kCols * px - s, grid_h = kRows * py - s;
        const int star_w = kTileH * s * 2 / 3 + s * 5;
        const int bx = x0 + m + u, gx = bx;
        const int gy = wall_t + u * 2;
        const int detail_h = std::max(min_detail, y1 - foot - u * 4 - (gy + grid_h + u * 4));
        const int arena_l = gx + grid_w + star_w + m / 2, arena_r = x1 - m;
        const bool range = arena_r - arena_l >= 120;
        const int card_r = range ? gx + grid_w + star_w - u * 2 : x1 - m;
        {   // The dark board, painted only where nothing else will paint (the wall, card and range
            // cover the rest), so the frame costs about one screen of writes, not three.
            const int L = x0 + u, R = x1 - u, B = y1 - u;
            fill(L, y0 + head + std::max(1, u / 2), R, gy, dark); fill(L, y0 + head, x0 + m, y0 + head + std::max(1, u / 2), dark); fill(x1 - m, y0 + head, R, y0 + head + std::max(1, u / 2), dark);                                       // band under the marquee
            fill(L, gy, gx, B, dark);                                                  // left gutter
            fill(gx + grid_w, gy, range ? arena_l : R, B, dark);                       // star column and the gap
            if (range) fill(arena_r, gy, R, B, dark);                                  // right of the range
            if (range) fill(arena_l, y1 - foot - u, arena_r, B, dark);                  // footer under the range
            fill(gx, gy + grid_h, gx + grid_w, B, dark);                               // under the wall: card, footer
        }
        char line[128];
        static constexpr const char* kTierName[5] = {"", "NORMAL", "STRONG", "POWERFUL", "ULTRA"};
        std::snprintf(line, sizeof line, "%d / %d FOUND", found, int(gsp::kVariantCount) - 1);
        const int count_r = x0 + w * 20 / 100;
        text({x0 + m, strip_t, count_r, strip_t + strip_h}, line, true, gold, dark);
        char tline[128];
        std::snprintf(tline, sizeof tline, "N:%d/%d  S:%d/%d  P:%d/%d  U:%d/%d",
                      tier_found[1], tier_total[1], tier_found[2], tier_total[2],
                      tier_found[3], tier_total[3], tier_found[4], tier_total[4]);
        const int tier_l = x1 - m - w * 34 / 100;
        const int bar_h = std::max(6, strip_h / 2), bar_t = strip_t + (strip_h - bar_h) / 2, bar_l = count_r + u * 6, bar_r = tier_l - u * 8;
        if (bar_r > bar_l + 24) {
            fill(bar_l, bar_t, bar_r, bar_t + bar_h, ink);
            fill(bar_l + u, bar_t + u, bar_l + u + int(double(bar_r - bar_l - 2 * u) * found / std::max(1, int(gsp::kVariantCount) - 1)),
                 bar_t + bar_h - u, gold);
        }
        text({tier_l, strip_t, x1 - m, strip_t + strip_h}, tline, false, steel, dark, DT_RIGHT);
        (void)fresh;

        for (int r = 0; r < kRows; ++r) {
            const int ry = gy + r * py, rh = kTileH * s;
            const bool on = r == row_;
            if (on) {   // the selected family row is lit like a game-show lane
                fill(bx - u * 3, ry - s, gx + grid_w + s, ry + rh + s, RGB(28, 44, 58));
                fill(bx - u * 3, ry - s, bx - u, ry + rh + s, gold);
            }
            const bool complete = row_found[std::size_t(r)] == t.count[r];
            if (complete) {   // set complete: a gold star at the end of the row
                const int sx = gx + grid_w + s * 4, cy = ry + rh / 2, k = std::max(3, rh / 3);
                fill(sx, cy - k / 4, sx + 2 * k, cy + k / 4 + 1, gold);
                fill(sx + k - k / 4, cy - k, sx + k + k / 4 + 1, cy + k, gold);
                fill(sx + k / 3, cy - k / 2, sx + 2 * k - k / 3, cy + k / 2, gold);
            }
        }
        {   // The prize wall is composed at native tile pixels into one bitmap and stretched once
            // (an integer scale, so it is pixel-identical to 325 separate tile blits, at 1/325 the GDI calls).
            const int WW = kCols * (kTileW + 1) - 1, WH = kRows * (kTileH + 1) - 1;
            wall_.resize(std::size_t(WW) * WH);
            auto px_at = [&](int x, int y, std::uint32_t c) { if (x >= 0 && y >= 0 && x < WW && y < WH) wall_[std::size_t(y) * WW + x] = c; };
            auto box = [&](int l, int tp, int r, int b, std::uint32_t c) { for (int y = tp; y < b; ++y) for (int x = l; x < r; ++x) px_at(x, y, c); };
            for (int r = 0; r < kRows; ++r) box(0, r * (kTileH + 1) - 1, WW, r * (kTileH + 1) + kTileH, r == row_ ? 0x1c2c3au : 0x09151eu);
            const std::uint32_t kGold = 0xffd44eu;
            for (int r = 0; r < kRows; ++r)
                for (int c = 0; c < t.count[r]; ++c) {
                    const auto v = t.id[r][c];
                    const int tx = c * (kTileW + 1), ty = r * (kTileH + 1);
                    if (age < unsigned(c + r * 2) * 6u) { box(tx, ty, tx + kTileW, ty + kTileH, 0x0c141cu); continue; }
                    const std::uint32_t* src = tile(v, p.seen[v]);
                    for (int y = 0; y < kTileH; ++y) std::copy_n(src + y * kTileW, kTileW, &wall_[std::size_t(ty + y) * WW + tx]);
                    if (p.seen[v] && gsp::variant_tier(gsp::Variant(v)) == 4 && ((ms / 240u + unsigned(r * 3 + c)) % 4u == 0u)) {
                        px_at(tx + 1, ty + 1, 0xffffffu); px_at(tx + kTileW - 2, ty + 1, kGold);
                    }
                    if (is_new(p, v)) box(tx + kTileW - 3, ty, tx + kTileW, ty + 3, kGold);   // NEW: a small steady gold corner
                }
            BITMAPINFO bi{};
            bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER); bi.bmiHeader.biWidth = WW; bi.bmiHeader.biHeight = -WH;
            bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32;
            SetStretchBltMode(dc, COLORONCOLOR);
            StretchDIBits(dc, gx, gy, WW * s, WH * s, 0, 0, WW, WH, wall_.data(), &bi, DIB_RGB_COLORS, SRCCOPY);
        }
        {   // Cursor: a crisp pulsing white-gold box round the selected prize.
            const int tx = gx + col_ * px, ty = gy + row_ * py, tw = kTileW * s, th = kTileH * s, b = std::max(2, s), o = b;
            const COLORREF cur = ((ms / 220u) & 1u) ? gold : white;
            fill(tx - o, ty - o, tx + tw + o, ty - o + b, cur); fill(tx - o, ty + th + o - b, tx + tw + o, ty + th + o, cur);
            fill(tx - o, ty - o, tx - o + b, ty + th + o, cur); fill(tx + tw + o - b, ty - o, tx + tw + o, ty + th + o, cur);
        }

        // Detail card: found prizes get their name, tier, effect, show notes and kill tally;
        // unfound ones only their silhouette and where to look.
        const std::uint16_t v = selected();
        const bool got = p.seen[v];
        const int tier = gsp::variant_tier(gsp::Variant(v));
        const int dl = x0 + m, dr = card_r, dt = y1 - foot - detail_h - u, db = y1 - foot - u;
        const COLORREF paper = got ? purple : slate;
        panel(fill, dl, dt, dr, db, std::max(1, u / 2), 0, ink, got ? rim_rgb(tier, true) : rim_dim, paper);
        const int dh = db - dt;
        const int S = std::max(1, (dh - u * 12) / kTileH), iw = kTileW * S, ih = kTileH * S;
        const int ix = dl + u * 8, iy = dt + (dh - ih) / 2;
        blit(dc, ix, iy, S, tile(v, got));
        if (got && tier == 4) {   // Ultra portrait twinkle star on top-right bezel
            const bool big = ((ms / 240u) & 1u) != 0;
            const int sx = ix + iw - S * 2, sy = iy + S * 2, arm = big ? S * 2 : S;
            fill(sx - arm, sy, sx + arm + S, sy + S, gold);
            fill(sx, sy - arm, sx + S, sy + arm + S, gold);
            fill(sx, sy, sx + S, sy + S, white);
        }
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
            const auto fam_idx = std::size_t(gsp::variant_family(gsp::Variant(v)));
            const bool boss_ok = v < gsp::kVariantCount && gsp::kVariantBossOk[v];
            std::snprintf(line, sizeof line, "%s  |  %s  |  %s",
                          fam_idx < kRows ? kFamily[fam_idx] : "",
                          base >= 0 ? gsp::kBasePickupInfo[base].name : "PICKUP",
                          boss_ok ? "BOSS OK" : "ARENA ONLY");
            text({tl + pw + u * 5, y + r2 / 8, text_r, y + r2 * 7 / 8}, line, false, steel, paper);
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

        if (range) draw_range(dc, {arena_l, gy - u * 2, arena_r, db}, u, font, machine, character, style, v, got, ms, fill, text);

        // Footer: just the controls.
        text({x0 + m, y1 - foot, x1 - m, y1 - u * 2}, "{DPAD} BROWSE      {A} NEXT FAMILY      {B} BACK", false, steel, dark, DT_CENTER);
    }

    // A framed panel: drop shadow (right and bottom strips only), rim border strips, then the
    // paper (paper < 0: interior left to the caller).
    template <class Fill>
    static void panel(Fill& fill, int l, int t, int r, int b, int bw, int off, COLORREF shadow, COLORREF rim, long long paper) {
        fill(r, t + off, r + off, b + off, shadow); fill(l + off, b, r, b + off, shadow);
        fill(l, t, r, t + bw, rim); fill(l, b - bw, r, b, rim); fill(l, t + bw, l + bw, b - bw, rim); fill(r - bw, t + bw, r, b - bw, rim);
        if (paper >= 0) fill(l + bw, t + bw, r - bw, b - bw, COLORREF(paper));
    }

    // The TEST RANGE panel: a studio monitor whose screen is the live demo of prize v.
    template <class Fill, class Text>
    void draw_range(HDC dc, RECT b, int u, const ArcadeMenuFont* font, const gsp::Machine* m, int character, int style,
                    std::uint16_t v, bool got, unsigned long long ms, Fill& fill, Text& text) {
        (void)font;
        const COLORREF steel = RGB(84, 159, 158), ink = RGB(4, 8, 12), gold = RGB(255, 212, 78), red = RGB(127, 26, 28);
        const COLORREF hot = RGB(255, 60, 50), screen = RGB(6, 10, 16), white = RGB(236, 240, 232), blue = RGB(170, 220, 255);
        const int tier = gsp::variant_tier(gsp::Variant(v));
        const int bw = b.right - b.left, bh = b.bottom - b.top;
        const int hb = std::max(18, bh / 22), fb = std::max(18, bh / 18);
        const COLORREF rim = got ? ((tier == 4 && ((ms / 240u) & 1u)) ? RGB(255, 240, 150) : rim_rgb(tier, true)) : RGB(48, 86, 90);
        const COLORREF head_c = RGB(9, 21, 30);
        panel(fill, b.left, b.top, b.right, b.bottom, 2 * u, 0, ink, rim, -1);   // the interior is all header, screen and footer
        fill(b.left + 2 * u, b.top + 2 * u, b.right - 2 * u, b.top + hb + u, head_c);
        if (got) {   // blinking studio ON-AIR lamp + live TEST RANGE title + live hit counter
            const int dot = std::max(4, hb / 3), dy = b.top + (hb + 2 * u - dot) / 2;
            const bool blink = ((ms / 420u) & 1u) == 0;
            fill(b.left + u * 4, dy, b.left + u * 4 + dot, dy + dot, blink ? hot : red);
            text({b.left + u * 6 + dot, b.top + u * 3, b.right - bw / 3, b.top + hb - u}, "LIVE RANGE", false, white, head_c, DT_LEFT);
            char hbuf[32];
            std::snprintf(hbuf, sizeof hbuf, "HITS:%d", demo_.hits());
            text({b.right - bw / 2, b.top + u * 3, b.right - u * 4, b.top + hb - u}, hbuf, false, gold, head_c, DT_RIGHT);
        } else {
            text({b.left + u * 4, b.top + u * 3, b.right - u * 4, b.top + hb - u}, "TEST RANGE", false, steel, head_c, DT_CENTER);
        }
        const RECT scr{b.left + u * 2, b.top + hb + u * 2, b.right - u * 2, b.bottom - fb - u};
        fill(b.left + 2 * u, b.top + hb + u, b.right - 2 * u, scr.top, rim);
        fill(b.left + 2 * u, scr.bottom, b.right - 2 * u, b.bottom - fb, rim);
        if (!got) fill(scr.left, scr.top, scr.right, scr.bottom, screen);   // found: the range paints its own screen
        const auto fam = std::size_t(gsp::variant_family(gsp::Variant(v)));
        const COLORREF fpaper = RGB(9, 21, 30);
        fill(b.left + u, b.bottom - fb, b.right - u, b.bottom - u, fpaper);
        if (got) {
            demo_.draw(dc, scr, m, character, style, v, ms);
            // the family, and one quiet line of what the item does (read off its recipe)
            const int th = hb * 3 / 4;
            text({scr.left + u * 3, scr.top + u * 2, scr.right - u * 3, scr.top + u * 2 + th}, fam < kRows ? kFamily[fam] : "", false, steel, RGB(6, 10, 16));
            if (tags_v_ != v) {
                tags_v_ = v;
                const auto all = WeaponDemo::tags(v);
                tags_line_.clear();
                for (std::size_t i = 0; i < all.size() && i < 3; ++i) {   // at most ~30 characters, so it never shrinks small
                    const std::string next = tags_line_.empty() ? all[i] : tags_line_ + "  /  " + all[i];
                    if (!tags_line_.empty() && next.size() > 30) break;
                    tags_line_ = next;
                }
            }
            if (!tags_line_.empty())
                text({b.left + u * 4, b.bottom - fb + u, b.right - u * 4, b.bottom - u * 2}, tags_line_, false, blue, fpaper, DT_CENTER);
        } else {   // locked: dead air
            // TV snow on a small bitmap, stretched once (was one FillRect per lit cell).
            const unsigned f = unsigned(ms / 50);
            const int cell = std::max(2, u * 2), sw = std::max(1, int(scr.right - scr.left) / cell), sh = std::max(1, int(scr.bottom - scr.top) / cell);
            static_.resize(std::size_t(sw) * sh);
            for (int y = 0; y < sh; ++y)
                for (int x = 0; x < sw; ++x) {
                    const unsigned hsh = (unsigned(x) * 73856093u ^ unsigned(y) * 19349663u ^ f * 83492791u) >> 7;
                    const unsigned g = 30u + hsh % 50u;
                    static_[std::size_t(y) * sw + x] = hsh % 5 == 0 ? (g << 16 | (g + 4) << 8 | (g + 8)) : 0x060a10u;
                }
            BITMAPINFO bi{};
            bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER); bi.bmiHeader.biWidth = sw; bi.bmiHeader.biHeight = -sh;
            bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32;
            SetStretchBltMode(dc, COLORONCOLOR);
            StretchDIBits(dc, scr.left, scr.top, sw * cell, sh * cell, 0, 0, sw, sh, static_.data(), &bi, DIB_RGB_COLORS, SRCCOPY);
            const int mid = (scr.top + scr.bottom) / 2, lh = std::max(16, bh / 16);
            fill(scr.left, mid - lh, scr.right, mid + lh, RGB(10, 16, 22));
            text({scr.left, mid - lh, scr.right, mid + lh}, "NO SIGNAL", true, RGB(150, 172, 176), RGB(10, 16, 22), DT_CENTER);
            text({b.left + u * 4, b.bottom - fb + u, b.right - u * 4, b.bottom - u * 2}, "FIND IT TO TEST IT", false, steel, fpaper, DT_CENTER);
        }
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
                px[(y + 1) * kTileW + (x + 1)] = found ? std::uint32_t(c & 0xffffffu) : ghost;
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
    WeaponDemo demo_;
    std::vector<std::uint32_t> wall_, static_;
    std::uint16_t tags_v_ = 0xffff;
    std::string tags_line_;
    int row_ = 0, col_ = 0;
    unsigned long long opened_ = 0;
};

}  // namespace stv::host
