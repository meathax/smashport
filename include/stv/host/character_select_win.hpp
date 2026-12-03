#pragma once
// MAIN MENU > CHARACTER: pick each player's contestant and style, fighting-game style.
// A 320x180 pixel stage (integer-scaled): rotating studio sunburst, chasing marquee bulbs, the
// whole roster as a portrait grid in the centre (every character visible at once, no scrolling),
// and a spotlit podium either side where each player's pick runs a full 8-way turntable and
// cycles through the six weapons. Each player has a 1P / 2P cursor on the grid.
// Contestants are drawn from the player's own ROM frames through characters.hpp (the stage
// art is original port art; no ROM pixels are stored). Choices apply immediately.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include "stv/host/arcade_menu_win.hpp"
#include "stv/host/characters.hpp"
#include "stv/host/outfits.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace stv::host {

class CharacterSelect {
public:
    static constexpr int kW = 320, kH = 180;

    void open() { open_ = true; active_ = 0; locked_ = {false, false}; opened_ = 0; }
    void close() { open_ = false; }
    bool is_open() const { return open_; }
    // A second pad drives its own player's cursor directly (the host calls this before the key).
    void focus(int player) { active_ = player & 1; }

    // Roster grid geometry on the 320x180 stage: the column count that gives the largest
    // portraits while every character stays on screen (8 x 5 at 22 px for a 40-strong cast).
    struct Grid { int cols = 1, rows = 1, cell = 0, x0 = 0, y0 = 0; };
    static constexpr int kGap = 2, kGridX = 65, kGridY = 25, kGridW = 190, kGridH = 118;
    static Grid grid() {
        const int n = character::kCount;
        Grid g;
        for (int cols = 4; cols <= 16; ++cols) {
            const int rows = (n + cols - 1) / cols;
            const int cell = std::min({(kGridW + kGap) / cols, (kGridH + kGap) / rows, 26}) - kGap;
            if (cell > g.cell) g = {cols, rows, cell, 0, 0};
        }
        g.x0 = kGridX + (kGridW - (g.cols * (g.cell + kGap) - kGap)) / 2;
        g.y0 = kGridY + (kGridH - (g.rows * (g.cell + kGap) - kGap)) / 2;
        return g;
    }
    // Cursor step on the grid: wraps inside the row and the column, skipping the empty slots
    // of a short last row.
    static int step(int c, int dx, int dy) {
        const Grid g = grid();
        const int n = character::kCount;
        c = std::clamp(c, 0, n - 1);
        int col = c % g.cols, row = c / g.cols;
        if (dx) {
            const int len = row == g.rows - 1 ? n - row * g.cols : g.cols;
            col = (col + dx + len) % len;
        }
        if (dy) do { row = (row + dy + g.rows) % g.rows; } while (row * g.cols + col >= n);
        return row * g.cols + col;
    }

    // Controls (pad -> host key): D-PAD / stick (arrows) move the edited player's cursor round
    // the grid with wrap-around (held directions repeat), LB/RB (Q/E, TAB) switch the player
    // being edited, LT/RT (PGUP/PGDN) change the style, Y (R) picks at random, HOME/END jump to
    // the first/last character, A (ENTER) locks the pick in and, once both are locked, is DONE,
    // X (D) is DONE, B (ESC) backs out.
    // Returns true when a player's character or style changed (the host saves settings).
    bool key(WPARAM wp, std::array<int, 2>& chr, std::array<int, 2>& style, unsigned long long ms) {
        const std::size_t p = std::size_t(active_);
        const int n = int(outfit::kOutfits.size());
        bool changed = false;
        auto pick = [&](int c) {
            if (c == chr[p]) return;
            chr[p] = c;
            swap_ms_[p] = ms ? ms : 1;
            locked_[p] = false;
            changed = true;
        };
        switch (wp) {
        case 'Q': case 'E': case VK_TAB: active_ ^= 1; break;
        case VK_LEFT: pick(step(chr[p], -1, 0)); break;
        case VK_RIGHT: pick(step(chr[p], 1, 0)); break;
        case VK_UP: pick(step(chr[p], 0, -1)); break;
        case VK_DOWN: pick(step(chr[p], 0, 1)); break;
        case VK_HOME: pick(0); break;
        case VK_END: pick(character::kCount - 1); break;
        case 'R': case 'Y':
            if (character::kCount > 1) {
                rng_ ^= ms + 0x9e3779b97f4a7c15ull; rng_ ^= rng_ << 13; rng_ ^= rng_ >> 7; rng_ ^= rng_ << 17;
                const int cur = std::clamp(chr[p], 0, character::kCount - 1);
                pick((cur + 1 + int(rng_ % std::uint64_t(character::kCount - 1))) % character::kCount);   // never the same one
            }
            break;
        case VK_PRIOR: case VK_NEXT:
            if (!character::has_styles(chr[p])) break;
            style[p] = (std::clamp(style[p], 0, n - 1) + (wp == VK_PRIOR ? n - 1 : 1)) % n;
            style_ms_[p] = ms ? ms : 1;
            locked_[p] = false;
            changed = true;
            break;
        case VK_RETURN: case VK_SPACE:
            if (locked_[0] && locked_[1]) { open_ = false; break; }   // both in: A is DONE
            if (!locked_[p]) {
                locked_[p] = true;
                lock_ms_[p] = swap_ms_[p] = ms ? ms : 1;   // the swap ring doubles as the lock flash
            }
            if (!locked_[p ^ 1]) active_ ^= 1;   // hand over to the other player
            break;
        case 'X': case 'D': case VK_ESCAPE: case VK_BACK: open_ = false; break;
        default: break;
        }
        return changed;
    }

    void draw(HDC dc, int cw, int ch, const ArcadeMenuFont* font, const gsp::Machine& m,
              const std::array<int, 2>& chr, const std::array<int, 2>& style, unsigned long long ms) {
        if (!open_ || cw < 320 || ch < 180) return;
        if (!opened_) opened_ = ms ? ms : 1;
        const unsigned long long t = ms >= opened_ ? ms - opened_ : 0;
        const int k = std::max(1, std::min(cw / kW, ch / kH));
        const int ox = (cw - kW * k) / 2, oy = (ch - kH * k) / 2;
        canvas_.assign(std::size_t(kW) * kH, 0);   // every pixel is painted by stage()
        stage(t);
        roster(m, chr, style, t, ms);
        for (int p = 0; p < 2; ++p) podium(m, p, chr[std::size_t(p)], style[std::size_t(p)], t, ms);
        // Blit the stage, letterbox in studio black.
        RECT all{0, 0, cw, ch};
        SetDCBrushColor(dc, RGB(4, 2, 8));
        FillRect(dc, &all, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
        BITMAPINFO bi{};
        bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bi.bmiHeader.biWidth = kW; bi.bmiHeader.biHeight = -kH;
        bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32;
        SetStretchBltMode(dc, COLORONCOLOR);
        StretchDIBits(dc, ox, oy, kW * k, kH * k, 0, 0, kW, kH, canvas_.data(), &bi, DIB_RGB_COLORS, SRCCOPY);
        text_layer(dc, font, k, ox, oy, chr, style, t, ms);
    }

private:
    // ---- pixel helpers (canvas is 0x00RRGGBB)
    std::vector<std::uint32_t> canvas_;
    void put(int x, int y, std::uint32_t c) { if (x >= 0 && y >= 0 && x < kW && y < kH) canvas_[std::size_t(y) * kW + x] = c; }
    void rect(int x0, int y0, int x1, int y1, std::uint32_t c) {
        for (int y = std::max(0, y0); y < std::min(kH, y1); ++y) for (int x = std::max(0, x0); x < std::min(kW, x1); ++x) canvas_[std::size_t(y) * kW + x] = c;
    }
    static std::uint32_t mix(std::uint32_t a, std::uint32_t b, int t256) {
        auto ch = [&](int s) { const int x = int((a >> s) & 255), y = int((b >> s) & 255); return std::uint32_t(x + (y - x) * t256 / 256) << s; };
        return ch(16) | ch(8) | ch(0);
    }
    void blend(int x, int y, std::uint32_t c, int t256) {
        if (x >= 0 && y >= 0 && x < kW && y < kH) { auto& d = canvas_[std::size_t(y) * kW + x]; d = mix(d, c, t256); }
    }
    static int podium_x(int p) { return p ? 287 : 33; }
    static constexpr int kFloorY = 128;   // feet line of both contestants

    // ---- studio: sunburst, floor, marquee
    void stage(unsigned long long t) {
        const double spin = double(t) / 24000.0 * 6.2831853;   // slow: the grid is the star
        const int cx = kW / 2, cy = 70;
        for (int y = 0; y < kFloorY + 8; ++y)
            for (int x = 0; x < kW; ++x) {
                const double a = std::atan2(double(y - cy), double(x - cx)) + spin;
                const int ray = int(std::floor((a + 3.1415927) / (6.2831853 / 24.0))) & 1;
                const int d = int(std::hypot(double(x - cx), double(y - cy)));
                const std::uint32_t base = ray ? 0x3c0c30u : 0x2a0a38u;
                put(x, y, mix(base, 0x08020cu, std::min(256, d * 2)));
            }
        // Arena floor: teal tiles with the retail-style grout, scrolling slowly toward camera.
        const int scroll = int(t / 60) % 16;
        for (int y = kFloorY + 8; y < kH; ++y)
            for (int x = 0; x < kW; ++x) {
                const int ty = (y - kFloorY - 8 + scroll) / 8, tx = (x + (y - kFloorY) / 2) / 16;
                const bool grout = (y - kFloorY - 8 + scroll) % 8 == 0 || (x + (y - kFloorY) / 2) % 16 == 0;
                const std::uint32_t tile = (tx + ty) & 1 ? 0x1f4a52u : 0x173a42u;
                put(x, y, grout ? 0x0b1c22u : mix(tile, 0x04080au, (kH - y) * 3));
            }
        rect(0, kFloorY + 7, kW, kFloorY + 9, 0xffd24eu);   // stage edge strip
        // Marquee: chasing bulbs round the whole frame.
        const int chase = int(t / 90);
        int i = 0;
        auto bulb = [&](int x, int y) {
            const bool on = (i++ + chase) % 4 == 0;
            const std::uint32_t c = on ? 0xfffadcu : 0xc86e1eu;
            rect(x, y, x + 2, y + 2, c);
            if (on) { blend(x - 1, y, 0xffe6a0, 120); blend(x + 2, y, 0xffe6a0, 120); blend(x, y - 1, 0xffe6a0, 120); blend(x, y + 2, 0xffe6a0, 120); }
        };
        rect(0, 0, kW, 4, 0x7f1a1cu); rect(0, kH - 4, kW, kH, 0x7f1a1cu); rect(0, 0, 4, kH, 0x7f1a1cu); rect(kW - 4, 0, kW, kH, 0x7f1a1cu);
        for (int x = 2; x < kW - 2; x += 6) bulb(x, 1);
        for (int y = 7; y < kH - 2; y += 6) bulb(kW - 3, y);
        for (int x = kW - 6; x > 1; x -= 6) bulb(x, kH - 3);
        for (int y = kH - 8; y > 2; y -= 6) bulb(1, y);
    }

    // ---- one player's podium: spotlight, disc, contestant, swap flash
    void podium(const gsp::Machine& m, int p, int c, int s, unsigned long long t, unsigned long long ms) {
        const int px = podium_x(p);
        const std::uint32_t team = p ? 0x2a64e6u : 0xe62a2au;
        // Spotlight cone from the rig above.
        for (int y = 20; y < kFloorY + 10; ++y) {
            const int half = 5 + (y - 20) * 21 / (kFloorY - 20);
            for (int x = px - half; x <= px + half; ++x) blend(x, y, 0xfff0b4u, 34 + 24 * (y - 20) / kFloorY);
        }
        rect(px - 5, 18, px + 6, 22, 0x30303au); rect(px - 3, 22, px + 4, 24, 0xfff0b4u);
        // Disc: gold rim, team colour top, rim bulbs.
        for (int y = -7; y <= 7; ++y)
            for (int x = -27; x <= 27; ++x) {
                const double e = double(x * x) / (27.0 * 27.0) + double(y * y) / (7.0 * 7.0);
                if (e > 1.0) continue;
                const std::uint32_t c2 = e > 0.72 ? 0xffd24eu : mix(team, 0x100810u, std::clamp(int((y + 7) * 14), 0, 200));
                put(px + x, kFloorY + 3 + y, c2);
            }
        for (int a = 0; a < 16; ++a) {
            const double ang = a * 6.2831853 / 16 + double(t) / 700.0;
            const int bx = px + int(std::lround(24 * std::cos(ang))), by = kFloorY + 3 + int(std::lround(6 * std::sin(ang)));
            if (std::sin(ang) > -0.2) rect(bx, by, bx + 2, by + 1, ((a + int(t / 120)) & 3) == 0 ? 0xffffffu : 0xffb43cu);
        }
        // Contestant: 8-way turntable, run cycle, weapon changes every full turn.
        static constexpr int kDir[8] = {6, 8, 9, 10, 12, 10, 9, 8};      // stored directions, last three mirrored
        static constexpr bool kMirror[8] = {false, false, false, false, false, true, true, true};
        const unsigned long long since = swap_ms_[std::size_t(p)] && ms >= swap_ms_[std::size_t(p)] ? ms - swap_ms_[std::size_t(p)] : t;
        // Faces the camera by default; every 9 s a quick turntable spin shows all eight views.
        const unsigned long long beat = since % 9000;
        const int facing = beat < 4200 ? 0 : int((beat - 4200) / 600) % 8;
        const int weapon = int(since / 9000 + std::size_t(p) * 2) % character::kWeaponBlocks;
        const int dir = kDir[facing];
        const int steps = std::max(1, character::run_steps(dir));
        const int step = int(since / 75) % steps;
        const auto pal = character::palette(m, p, c, s);
        // Presenting: planted in the shooting stance (soles exactly on the disc centre). The run
        // cycle, whose feet lift up to 6 rows, plays only during the turntable spin.
        const int stance = character::find_frame(1, dir, 0);
        const int legs = facing == 0 && stance >= 0 ? stance : character::find_frame(0, dir, 0, step);
        const int torso = character::find_frame(2, dir, weapon);
        // 2x on the stage. Retail anchors put the frame's top-left at (object - anchor), the legs
        // 37 and the feet 57 sprite rows below the object point, so the feet land on the floor line.
        // The planted soles' bottom edge on the disc's centre line (kFloorY + 3), whatever the
        // character or view: at 2x the sole row covers stage rows 2*(Y+foot) and 2*(Y+foot)+1.
        const int X = px / 2, Y = (kFloorY + 2) / 2 - character::foot_row(m, dir);
        const bool mirror = kMirror[facing];
        layer_.assign(std::size_t(kW) * kH, kClear);
        if (legs >= 0) character::draw_frame(m, c, pal, legs, layer_, kW, kH, X, Y, 2, mirror, false);
        if (torso >= 0) character::draw_frame(m, c, pal, torso, layer_, kW, kH, X, Y, 2, mirror);
        // Studio rim light: a pale outline so dark suits read against the dark stage.
        for (int y = 1; y < kH - 1; ++y)
            for (int x = 1; x < kW - 1; ++x) {
                const std::size_t i = std::size_t(y) * kW + std::size_t(x);
                if (layer_[i] != kClear) continue;
                auto body = [&](std::size_t j) { return layer_[j] != kClear; };
                if (body(i - 1) || body(i + 1) || body(i - kW) || body(i + kW)) blend(x, y, 0xfff4c8u, 150);
            }
        for (std::size_t i = 0; i < layer_.size(); ++i) if (layer_[i] != kClear) canvas_[i] = layer_[i];
        // Swap flash: a ring of light and sparks for 450 ms after a change.
        if (swap_ms_[std::size_t(p)] && ms >= swap_ms_[std::size_t(p)] && ms - swap_ms_[std::size_t(p)] < 450) {
            const int age = int(ms - swap_ms_[std::size_t(p)]);
            const int r = 6 + age / 10;
            for (int a = 0; a < 64; ++a) {
                const double ang = a * 6.2831853 / 64;
                blend(px + int(r * std::cos(ang)), kFloorY - 40 + int(r * std::sin(ang) * 0.9), 0xfffadcu, 255 - age * 255 / 450);
            }
            for (int sp = 0; sp < 10; ++sp) {
                const double ang = sp * 2.39996 + 0.5;
                const int d = age / 6 + (sp * 7) % 9;
                put(px + int(d * std::cos(ang)), kFloorY - 40 + int(d * std::sin(ang)), sp & 1 ? 0xffd24eu : 0xffffffu);
            }
        }
    }

    // ---- roster grid: every character at once, head-and-shoulders portraits in a backlit
    // panel. Cells deal in diagonally when the page opens, a sheen sweeps across every few
    // seconds, and each player has a flashing cursor with a 1P / 2P tab (red / blue; a shared
    // cell splits the frame). Locked picks turn the cursor green.
    void glyphs(int x, int y, int p, std::uint32_t ink) {
        static constexpr const char* kOne[5] = {".X.", "XX.", ".X.", ".X.", "XXX"};
        static constexpr const char* kTwo[5] = {"XXX", "..X", "XXX", "X..", "XXX"};
        static constexpr const char* kP[5] = {"XXX", "X.X", "XXX", "X..", "X.."};
        for (int j = 0; j < 5; ++j)
            for (int i = 0; i < 3; ++i) {
                if ((p ? kTwo : kOne)[j][i] == 'X') put(x + i, y + j, ink);
                if (kP[j][i] == 'X') put(x + 4 + i, y + j, ink);
            }
    }
    void roster(const gsp::Machine& m, const std::array<int, 2>& chr, const std::array<int, 2>& style,
                unsigned long long t, unsigned long long ms) {
        const Grid g = grid();
        const int n = character::kCount, cell = g.cell, pitch = cell + kGap;
        // Panel: gold rim, dark glass over the sunburst.
        rect(kGridX - 3, 21, kGridX + kGridW + 3, 167, 0xffd24eu);
        for (int y = 23; y < 165; ++y)
            for (int x = kGridX - 2; x < kGridX + kGridW + 2; ++x) put(x, y, mix(0x140a24u, 0x06030cu, (y - 23) * 256 / 142));
        const int f = character::find_frame(2, 6, 0);
        const int sheen = int(t % 7000) / 3 - 60;   // diagonal band position, off-panel most of the cycle
        const int cur[2] = {std::clamp(chr[0], 0, n - 1), std::clamp(chr[1], 0, n - 1)};
        for (int slot = 0; slot < g.cols * g.rows; ++slot) {
            const int col = slot % g.cols, row = slot / g.cols;
            const int x = g.x0 + col * pitch, y = g.y0 + row * pitch;
            const unsigned long long born = std::uint64_t(col + row) * 35;
            if (slot >= n || t < born) { rect(x, y, x + cell, y + cell, 0x0c0616u); continue; }
            const bool p1 = cur[0] == slot, p2 = cur[1] == slot;
            const bool hot = cur[active_] == slot;
            // Backdrop: team-tinted when a cursor is on it, studio purple otherwise.
            const std::uint32_t top = p1 && p2 ? 0x7a3a8au : p1 ? 0x8a2430u : p2 ? 0x2438a0u : 0x38285eu;
            for (int yy = 0; yy < cell; ++yy) rect(x, y + yy, x + cell, y + yy + 1, mix(top, 0x100a20u, yy * 190 / cell));
            const int pal_p = (p2 && !p1) ? 1 : 0;
            const auto pal = character::palette(m, pal_p, slot, slot == 0 ? style[std::size_t(pal_p)] : 0);
            chip_canvas_.assign(std::size_t(cell) * cell, kClear);
            if (f >= 0) character::draw_frame(m, slot, pal, f, chip_canvas_, cell, cell, cell / 2 + 2, -27 + (cell - 14) / 3, 1, false);
            for (int yy = 0; yy < cell; ++yy)
                for (int xx = 0; xx < cell; ++xx) {
                    const auto v = chip_canvas_[std::size_t(yy) * cell + xx];
                    if (v != kClear) put(x + xx, y + yy, v);
                    const int d = (x + xx + y + yy) - sheen;
                    if (d >= 0 && d < 5) blend(x + xx, y + yy, 0xffffffu, 30);
                }
            if (t < born + 140) for (int yy = 0; yy < cell; ++yy) for (int xx = 0; xx < cell; ++xx) blend(x + xx, y + yy, 0xfffadcu, int(255 - (t - born) * 255 / 140));
            if (hot) {   // move flash on the cell the cursor just landed on
                const auto at = swap_ms_[std::size_t(active_)];
                if (at && ms >= at && ms - at < 160)
                    for (int yy = 0; yy < cell; ++yy) for (int xx = 0; xx < cell; ++xx) blend(x + xx, y + yy, 0xffffffu, int(150 - (ms - at) * 150 / 160));
            }
        }
        // Cursors on top of every cell (the frame sits in the gap round the cell).
        const bool flash = ((t / 200) & 1) != 0;   // a steady pulse, not a strobe
        auto colour = [&](int p) -> std::uint32_t {
            if (locked_[std::size_t(p)]) return 0x40e070u;
            const std::uint32_t team = p ? 0x3c78ffu : 0xff3030u;
            return active_ == p && flash ? 0xffffffu : team;
        };
        for (int pass = 0; pass < 2; ++pass) {
            const int pl = pass ? active_ : active_ ^ 1;   // the edited player's cursor is drawn last (on top)
            const int slot = cur[pl], x = g.x0 + (slot % g.cols) * pitch, y = g.y0 + (slot / g.cols) * pitch;
            const bool shared = cur[0] == cur[1];
            const std::uint32_t tl = colour(shared ? 0 : pl), br = colour(shared ? 1 : pl);
            if (pass) {   // soft team glow round the edited player's cursor
                const std::uint32_t glow = locked_[std::size_t(pl)] ? 0x40e070u : pl ? 0x3c78ffu : 0xff3030u;
                for (int r = 1; r <= 2; ++r) {
                    const int a = r == 1 ? 120 : 50, x0 = x - 2 - r, y0 = y - 2 - r, x1 = x + cell + 1 + r, y1 = y + cell + 1 + r;
                    for (int i = x0; i <= x1; ++i) { blend(i, y0, glow, a); blend(i, y1, glow, a); }
                    for (int j = y0 + 1; j < y1; ++j) { blend(x0, j, glow, a); blend(x1, j, glow, a); }
                }
            }
            rect(x - 2, y - 2, x + cell + 2, y, tl); rect(x - 2, y - 2, x, y + cell + 2, tl);
            rect(x - 2, y + cell, x + cell + 2, y + cell + 2, br); rect(x + cell, y - 2, x + cell + 2, y + cell + 2, br);
            // 1P tab bottom-left, 2P tab bottom-right.
            const int tx = pl ? x + cell - 9 : x, ty = y + cell - 7;
            rect(tx, ty, tx + 9, ty + 7, locked_[std::size_t(pl)] ? 0x1c8038u : pl ? 0x2a64e6u : 0xe62a2au);
            glyphs(tx + 1, ty + 1, pl, 0xffffffu);
        }
    }

    // ---- arcade-font plates over the stage
    void text_layer(HDC dc, const ArcadeMenuFont* font, int k, int ox, int oy, const std::array<int, 2>& chr,
                    const std::array<int, 2>& style, unsigned long long t, unsigned long long ms) {
        auto R = [&](int x0, int y0, int x1, int y1) { return RECT{ox + x0 * k, oy + y0 * k, ox + x1 * k, oy + y1 * k}; };
        auto fill = [&](RECT r, COLORREF c) { SetDCBrushColor(dc, c); FillRect(dc, &r, static_cast<HBRUSH>(GetStockObject(DC_BRUSH))); };
        auto text = [&](RECT r, const std::string& s, bool large, COLORREF ink, COLORREF paper, UINT align = DT_CENTER) {
            if (font) { font->draw(dc, r, s, large, ink, paper, align); return; }
            SetBkMode(dc, TRANSPARENT); SetTextColor(dc, ink);
            DrawTextA(dc, s.c_str(), int(s.size()), &r, align | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
        };
        const COLORREF red = RGB(127, 26, 28), gold = RGB(255, 212, 78), dark = RGB(14, 8, 22), white = RGB(240, 240, 232);
        const COLORREF hot = RGB(196, 40, 36);
        // Title plate.
        RECT title = R(78, 6, 242, 19);
        fill(R(76, 4, 244, 21), gold); fill(title, red);
        InflateRect(&title, -k * 2, -k);
        text(title, "PICK YOUR CONTESTANT!", true, gold, red);
        const COLORREF green = RGB(28, 128, 56), dim = RGB(60, 40, 70), hint = RGB(150, 200, 200);
        const bool flash = (t / 180) & 1;
        const COLORREF team_of[2] = {RGB(230, 42, 42), RGB(42, 100, 230)};
        // Per player: team tag over the spotlight, name plate under the podium, lock stamp.
        for (int p = 0; p < 2; ++p) {
            const int cx = podium_x(p);
            const bool on = active_ == p, locked = locked_[std::size_t(p)];
            const COLORREF team = team_of[p];
            const COLORREF team_dim = p ? RGB(24, 40, 84) : RGB(84, 24, 30);
            RECT tag = R(cx - 27, 8, cx + 27, 16);
            const COLORREF tag_paper = locked ? green : on ? team : team_dim;
            fill(R(cx - 28, 7, cx + 28, 17), on ? gold : dim);
            fill(tag, tag_paper);
            std::string label = p ? "PLAYER 2" : "PLAYER 1";
            if (locked) label = p ? "P2 LOCKED IN!" : "P1 LOCKED IN!";
            else if (on) label = flash ? "> " + label + " <" : ">  " + label + "  <";
            text(tag, label, false, on || locked ? white : RGB(150, 150, 160), tag_paper);
            const int c = chr[std::size_t(p)];
            RECT plate = R(cx - 27, kFloorY + 12, cx + 27, kFloorY + 21);
            const COLORREF paper = locked ? green : on ? red : dark;
            fill(R(cx - 28, kFloorY + 11, cx + 28, kFloorY + 22), locked || on ? gold : dim);
            fill(plate, paper);
            text(plate, character::name(c), false, locked ? white : on ? gold : white, paper);
            // The contestant's style under the name plate.
            if (character::has_styles(c)) {
                RECT sub = R(cx - 27, kFloorY + 24, cx + 27, kFloorY + 31);
                fill(sub, dark);
                text(sub, outfit::kOutfits[std::size_t(std::clamp(style[std::size_t(p)], 0, int(outfit::kOutfits.size()) - 1))].name, false, gold, dark);
            }
            // Lock stamp: drops in over the spotlight and settles.
            if (locked) {
                const unsigned long long age = lock_ms_[std::size_t(p)] && ms >= lock_ms_[std::size_t(p)] ? ms - lock_ms_[std::size_t(p)] : 1000;
                const int drop = age < 200 ? int(200 - age) / 20 : 0;
                RECT stamp = R(cx - 26, 52 - drop, cx + 26, 61 - drop);   // above the contestant's head
                fill(R(cx - 27, 51 - drop, cx + 27, 62 - drop), gold);
                fill(stamp, green);
                text(stamp, "LOCKED IN!", false, age < 400 && ((age / 80) & 1) ? gold : white, green);
            }
        }
        // Under the grid: the edited player's pick in full, then its style selector or tagline.
        {
            const std::size_t p = std::size_t(active_);
            const int c = chr[p];
            const bool locked = locked_[p];
            RECT nm = R(kGridX, 146, kGridX + kGridW, 156);
            const COLORREF paper = locked ? green : team_of[p];
            fill(nm, paper);
            text(nm, character::name(c), true, white, paper);
            RECT ln = R(kGridX, 157, kGridX + kGridW, 165);
            fill(R(kGridX, 156, kGridX + kGridW, 157), dark);
            fill(ln, dark);
            if (character::has_styles(c)) {
                const std::string name = outfit::kOutfits[std::size_t(std::clamp(style[p], 0, int(outfit::kOutfits.size()) - 1))].name;
                const bool pop = style_ms_[p] && ms >= style_ms_[p] && ms - style_ms_[p] < 250;
                text(ln, "{LT} STYLE: " + name + " {RT}", false, pop ? white : gold, dark);
            } else {
                text(ln, std::string("\"") + character::tagline(c) + "\"", false, RGB(200, 200, 210), dark);
            }
        }
        // Footer: controls, DONE (pulses once both picks are locked), back.
        const bool ready = locked_[0] && locked_[1];
        RECT help = R(6, kH - 12, 126, kH - 5);
        fill(help, dark);
        text(help, "{DPAD} MOVE  {A} LOCK IN  {Y:R} RANDOM", false, hint, dark);
        const COLORREF dpaper = ready ? (flash ? hot : red) : red;
        fill(R(129, kH - 13, 191, kH - 4), gold);
        RECT done = R(130, kH - 12, 190, kH - 5);
        fill(done, dpaper);
        text(done, ready ? "{A} DONE" : "{X:D} DONE", false, ready ? white : gold, dpaper);
        RECT back = R(196, kH - 12, 314, kH - 5);
        fill(back, dark);
        text(back, "{LB}{RB} PLAYER   {B} BACK", false, hint, dark);
    }

    bool open_ = false;
    int active_ = 0;                       // player whose pick LEFT/RIGHT, LT/RT and A act on
    std::array<bool, 2> locked_{};
    unsigned long long opened_ = 0;
    std::array<unsigned long long, 2> swap_ms_{}, style_ms_{}, lock_ms_{};
    std::uint64_t rng_ = 0x2545f4914f6cdd1dull;
    static constexpr std::uint32_t kClear = 0xff00ff01u;   // not a 24-bit colour: marks empty layer pixels
    std::vector<std::uint32_t> chip_canvas_, layer_;
};

}  // namespace stv::host
