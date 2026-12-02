#pragma once
// MAIN MENU > CHARACTER: pick each player's contestant and style, game-show style.
// A 320x180 pixel stage (integer-scaled): rotating studio sunburst, chasing marquee
// bulbs, two spotlit podiums with each player's contestant running a full 8-way turntable
// and cycling through the six weapons, a cast strip, and arcade-font name plates on top.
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

    // Controls (pad -> host key): LB/RB (Q/E, TAB) switch the player being edited, LEFT/RIGHT
    // change that player's contestant, LT/RT (PGUP/PGDN) change the style, A (ENTER) locks the
    // pick in, X (D) is DONE, B (ESC) backs out. UP/DOWN do nothing here.
    // Returns true when a player's character or style changed (the host saves settings).
    bool key(WPARAM wp, std::array<int, 2>& chr, std::array<int, 2>& style, unsigned long long ms) {
        const std::size_t p = std::size_t(active_);
        const int n = int(outfit::kOutfits.size());
        bool changed = false;
        switch (wp) {
        case 'Q': case 'E': case VK_TAB: active_ ^= 1; break;
        case VK_LEFT: case VK_RIGHT:
            chr[p] = character::cycle(chr[p], wp == VK_LEFT ? -1 : 1);
            swap_ms_[p] = ms ? ms : 1;
            locked_[p] = false;
            changed = true;
            break;
        case VK_UP: case VK_DOWN:
            for (int step = 0; step < 5; ++step)
                chr[p] = character::cycle(chr[p], wp == VK_UP ? -1 : 1);
            swap_ms_[p] = ms ? ms : 1;
            locked_[p] = false;
            changed = true;
            break;
        case VK_PRIOR: case VK_NEXT:
            if (!character::has_styles(chr[p])) break;
            style[p] = (std::clamp(style[p], 0, n - 1) + (wp == VK_PRIOR ? n - 1 : 1)) % n;
            style_ms_[p] = ms ? ms : 1;
            locked_[p] = false;
            changed = true;
            break;
        case VK_RETURN: case VK_SPACE:
            if (locked_[p]) break;
            locked_[p] = true;
            lock_ms_[p] = swap_ms_[p] = ms ? ms : 1;   // the swap ring doubles as the lock flash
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
        for (int p = 0; p < 2; ++p) podium(m, p, chr[std::size_t(p)], style[std::size_t(p)], t, ms);
        cast_strip(m, chr, style, t);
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
    static int podium_x(int p) { return p ? 238 : 82; }
    static constexpr int kFloorY = 128;   // feet line of both contestants

    // ---- studio: sunburst, floor, marquee
    void stage(unsigned long long t) {
        const double spin = double(t) / 9000.0 * 6.2831853;
        const int cx = kW / 2, cy = 70;
        for (int y = 0; y < kFloorY + 8; ++y)
            for (int x = 0; x < kW; ++x) {
                const double a = std::atan2(double(y - cy), double(x - cx)) + spin;
                const int ray = int(std::floor((a + 3.1415927) / (6.2831853 / 24.0))) & 1;
                const int d = int(std::hypot(double(x - cx), double(y - cy)));
                const std::uint32_t base = ray ? 0x4a0c2cu : 0x2a0838u;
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
        wheel(t);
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

    // ---- the prize wheel: eight wedges spinning behind the hosts' marquee, pointer on top
    void wheel(unsigned long long t) {
        static constexpr std::uint32_t kWedge[8] = {0xe62a2au, 0xffd24eu, 0x2a64e6u, 0x30c060u,
                                                    0xe62a2au, 0xffd24eu, 0x9a4dffu, 0x20e0d0u};
        const int cx = kW / 2, cy = 84, r = 30;
        const double spin = double(t) / 1600.0;
        for (int y = -r - 2; y <= r + 2; ++y)
            for (int x = -r - 2; x <= r + 2; ++x) {
                const double d = std::sqrt(double(x * x + y * y));
                if (d > r + 2) continue;
                if (d > r) { put(cx + x, cy + y, ((int(std::atan2(double(y), double(x)) * 8) + int(t / 120)) & 1) ? 0xfffadcu : 0xc86e1eu); continue; }
                if (d < 5) { put(cx + x, cy + y, d < 3 ? 0xfffadcu : 0xb08020u); continue; }
                const double a = std::atan2(double(y), double(x)) + spin;
                const int w = int(std::floor((a + 31.4159265) / (6.2831853 / 8))) & 7;
                const bool edge = std::fmod(a + 31.4159265, 6.2831853 / 8) < 0.06;
                put(cx + x, cy + y, edge ? 0x200810u : mix(kWedge[w], 0x200810u, int(d * 3)));
            }
        // "$" on every other wedge, riding the spin.
        for (int k = 0; k < 8; k += 2) {
            const double a = k * 6.2831853 / 8 + 6.2831853 / 16 - spin;
            const int sx = cx + int(std::lround(19 * std::cos(a))), sy = cy + int(std::lround(19 * std::sin(a)));
            static constexpr const char* kDollar[7] = {"..X..", ".XXXX", "X.X..", ".XXX.", "..X.X", "XXXX.", "..X.."};
            for (int j = 0; j < 7; ++j) for (int i = 0; i < 5; ++i) if (kDollar[j][i] == 'X') put(sx - 2 + i, sy - 3 + j, 0xffffffu);
        }
        // Pointer at the top and the stand down to the stage.
        for (int j = 0; j < 6; ++j) rect(cx - 3 + j / 2, cy - r - 4 + j, cx + 4 - j / 2, cy - r - 3 + j, j < 2 ? 0xfffadcu : 0xe62a2au);
        rect(cx - 2, cy + r + 2, cx + 3, kFloorY + 7, 0x30303au);
        rect(cx - 8, kFloorY + 4, cx + 9, kFloorY + 7, 0xffd24eu);
    }

    // ---- one player's podium: spotlight, disc, contestant, swap flash
    void podium(const gsp::Machine& m, int p, int c, int s, unsigned long long t, unsigned long long ms) {
        const int px = podium_x(p);
        const std::uint32_t team = p ? 0x2a64e6u : 0xe62a2au;
        // Spotlight cone from the rig above.
        for (int y = 8; y < kFloorY + 10; ++y) {
            const int half = 6 + (y - 8) * 30 / (kFloorY - 8);
            for (int x = px - half; x <= px + half; ++x) blend(x, y, 0xfff0b4u, 34 + 24 * (y - 8) / kFloorY);
        }
        rect(px - 5, 6, px + 6, 10, 0x30303au); rect(px - 3, 10, px + 4, 12, 0xfff0b4u);
        // Disc: gold rim, team colour top, rim bulbs.
        for (int y = -7; y <= 7; ++y)
            for (int x = -34; x <= 34; ++x) {
                const double e = double(x * x) / (34.0 * 34.0) + double(y * y) / (7.0 * 7.0);
                if (e > 1.0) continue;
                const std::uint32_t c2 = e > 0.72 ? 0xffd24eu : mix(team, 0x100810u, std::clamp(int((y + 7) * 14), 0, 200));
                put(px + x, kFloorY + 3 + y, c2);
            }
        for (int a = 0; a < 16; ++a) {
            const double ang = a * 6.2831853 / 16 + double(t) / 700.0;
            const int bx = px + int(std::lround(31 * std::cos(ang))), by = kFloorY + 3 + int(std::lround(6 * std::sin(ang)));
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

    // ---- cast strip: full-width shared arcade roster centered under both podiums.
    // Fits up to 16 characters at once; beyond 16 it scrolls smoothly around the active player's
    // pick with gold overflow chevrons. P1 frames in red, P2 in blue (split frame when shared).
    void cast_strip(const gsp::Machine& m, const std::array<int, 2>& chr, const std::array<int, 2>& style, unsigned long long t) {
        const int n = character::kCount, chip = 14, y0 = kFloorY + 23;
        constexpr int kMaxVis = 16;
        const bool scroll = n > kMaxVis;
        const int vis = scroll ? 15 : n;
        const int gap = vis <= 14 ? 4 : vis <= 16 ? 3 : 2;
        const int focus = std::clamp(chr[std::size_t(active_)], 0, std::max(0, n - 1));
        const int first = scroll ? std::clamp(focus - vis / 2, 0, n - vis) : 0;
        const int total_w = vis * chip + (vis - 1) * gap;
        const int x0 = (kW - total_w) / 2;
        const int f = character::find_frame(2, 6, 0);
        const bool pulse = ((t / 250) & 1) != 0;
        const std::uint32_t col_p1 = pulse ? 0xff4040u : 0xe62a2au;
        const std::uint32_t col_p2 = pulse ? 0x6090ffu : 0x2a64e6u;

        for (int i = 0; i < vis; ++i) {
            const int c = first + i;
            const int x = x0 + i * (chip + gap);
            const bool p1 = chr[0] == c, p2 = chr[1] == c, picked = p1 || p2;
            rect(x - 1, y0 - 1, x + chip + 1, y0 + chip + 1, 0x0b1c22u);
            rect(x, y0, x + chip, y0 + chip, picked ? 0x3a1450u : 0x1a0c26u);
            const int pal_p = (p2 && !p1) ? 1 : 0;
            const auto pal = character::palette(m, pal_p, c, c == 0 ? style[std::size_t(pal_p)] : 0);
            chip_canvas_.assign(std::size_t(chip) * chip, kClear);
            if (f >= 0) character::draw_frame(m, c, pal, f, chip_canvas_, chip, chip, 9, -27, 1, false);   // head and shoulders
            for (int y = 0; y < chip; ++y)
                for (int xx = 0; xx < chip; ++xx) {
                    const auto v = chip_canvas_[std::size_t(y) * chip + xx];
                    if (v != kClear) put(x + xx, y0 + y, picked ? v : mix(v, 0x1a0c26u, 120));   // unpicked dimmed
                }
            if (!picked) continue;
            // P1 = red, P2 = blue; when both pick the same character, top+left is red and bottom+right is blue.
            const std::uint32_t top_left = p1 ? col_p1 : col_p2;
            const std::uint32_t bot_right = p2 ? col_p2 : col_p1;
            rect(x - 2, y0 - 2, x + chip + 2, y0 - 1, top_left);
            rect(x - 2, y0 - 2, x - 1, y0 + chip + 2, top_left);
            rect(x - 2, y0 + chip + 1, x + chip + 2, y0 + chip + 2, bot_right);
            rect(x + chip + 1, y0 - 2, x + chip + 2, y0 + chip + 2, bot_right);
        }
        // Gold overflow chevrons when the roster scrolls beyond kMaxVis.
        if (scroll) {
            const std::uint32_t arrow = pulse ? 0xfffadcu : 0xffd24eu;
            const int mid_y = y0 + chip / 2;
            if (first > 0) {
                const int ax = x0 - 6;
                for (int d = 0; d < 4; ++d) { put(ax + d, mid_y - d, arrow); put(ax + d, mid_y + d, arrow); }
            }
            if (first + vis < n) {
                const int ax = x0 + total_w + 5;
                for (int d = 0; d < 4; ++d) { put(ax - d, mid_y - d, arrow); put(ax - d, mid_y + d, arrow); }
            }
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
        RECT title = R(70, 8, 250, 24);
        fill(R(68, 6, 252, 26), gold); fill(title, red);
        InflateRect(&title, -k * 2, -k);
        const bool pulse = (t / 400) & 1;
        text(title, "PICK YOUR CONTESTANT!", true, pulse ? white : gold, red);
        const COLORREF green = RGB(28, 128, 56), dim = RGB(60, 40, 70), hint = RGB(150, 200, 200);
        const bool flash = (t / 180) & 1;
        // Shoulder buttons switch the player being edited.
        RECT sw = R(128, 28, 192, 36);
        fill(R(127, 27, 193, 37), RGB(60, 40, 70)); fill(sw, dark);
        text(sw, "{LB}{RB} SWITCH", false, hint, dark);
        // Per player: team tag, style plate, name plate, lock stamp.
        for (int p = 0; p < 2; ++p) {
            const int cx = podium_x(p);
            const bool on = active_ == p, locked = locked_[std::size_t(p)];
            const COLORREF team = p ? RGB(42, 100, 230) : RGB(230, 42, 42);
            const COLORREF team_dim = p ? RGB(24, 40, 84) : RGB(84, 24, 30);
            // Tag: the edited player's is framed in gold and flashes arrows.
            RECT tag = R(cx - 30, 28, cx + 30, 36);
            const COLORREF tag_paper = locked ? green : on ? team : team_dim;
            fill(R(cx - 31, 27, cx + 31, 37), on ? gold : dim);
            fill(tag, tag_paper);
            std::string label = p ? "PLAYER 2" : "PLAYER 1";
            if (locked) label = p ? "P2 LOCKED IN!" : "P1 LOCKED IN!";
            else if (on) label = flash ? "> " + label + " <" : ">  " + label + "  <";
            text(tag, label, false, on || locked ? white : RGB(150, 150, 160), tag_paper);
            const int c = chr[std::size_t(p)];
            // Style plate (contestant only) with the trigger prompts, or the tagline.
            RECT st = R(cx - 56, 38, cx + 56, 46);
            if (character::has_styles(c)) {
                const COLORREF sp = on && !locked ? red : dark;
                fill(st, sp);
                const std::string name = outfit::kOutfits[std::size_t(std::clamp(style[std::size_t(p)], 0, int(outfit::kOutfits.size()) - 1))].name;
                const bool pop = style_ms_[std::size_t(p)] && ms >= style_ms_[std::size_t(p)] && ms - style_ms_[std::size_t(p)] < 250;
                text(st, on ? "{LT} STYLE: " + name + " {RT}" : "STYLE: " + name, false, pop ? white : on ? gold : white, sp);
            } else {
                fill(st, dark);
                text(st, character::tagline(c), false, gold, dark);
            }
            // Name plate under the podium.
            RECT plate = R(cx - 56, kFloorY + 10, cx + 56, kFloorY + 20);
            const COLORREF paper = locked ? green : on ? (flash ? hot : red) : dark;
            fill(R(cx - 57, kFloorY + 9, cx + 57, kFloorY + 21), locked || on ? gold : dim);
            fill(plate, paper);
            text(plate, locked ? std::string(character::name(c)) : std::string("< ") + character::name(c) + " >", false,
                 locked ? white : on ? gold : white, paper);
            // Lock stamp: drops in over the spotlight and settles.
            if (locked) {
                const unsigned long long age = lock_ms_[std::size_t(p)] && ms >= lock_ms_[std::size_t(p)] ? ms - lock_ms_[std::size_t(p)] : 1000;
                const int drop = age < 200 ? int(200 - age) / 20 : 0;
                RECT stamp = R(cx - 34, 52 - drop, cx + 34, 61 - drop);   // above the contestant's head
                fill(R(cx - 35, 51 - drop, cx + 35, 62 - drop), gold);
                fill(stamp, green);
                text(stamp, "LOCKED IN!", false, age < 400 && ((age / 80) & 1) ? gold : white, green);
            }
        }
        // Footer: controls, DONE (pulses once both picks are locked), back.
        const bool ready = locked_[0] && locked_[1];
        RECT help = R(6, kH - 13, 124, kH - 5);
        fill(help, dark);
        text(help, "{LR} PICK   {A} LOCK IN", false, hint, dark);
        const COLORREF dpaper = ready ? (flash ? hot : red) : red;
        fill(R(129, kH - 14, 191, kH - 4), gold);
        RECT done = R(130, kH - 13, 190, kH - 5);
        fill(done, dpaper);
        text(done, "{X:D} DONE", false, ready ? white : gold, dpaper);
        RECT back = R(196, kH - 13, 314, kH - 5);
        fill(back, dark);
        const int cur = std::clamp(chr[std::size_t(active_)], 0, std::max(0, character::kCount - 1)) + 1;
        text(back, std::to_string(cur) + "/" + std::to_string(character::kCount) + "   {B} BACK", false, hint, dark);
    }

    bool open_ = false;
    int active_ = 0;                       // player whose pick LEFT/RIGHT, LT/RT and A act on
    std::array<bool, 2> locked_{};
    unsigned long long opened_ = 0;
    std::array<unsigned long long, 2> swap_ms_{}, style_ms_{}, lock_ms_{};
    static constexpr std::uint32_t kClear = 0xff00ff01u;   // not a 24-bit colour: marks empty layer pixels
    std::vector<std::uint32_t> chip_canvas_, layer_;
};

}  // namespace stv::host
