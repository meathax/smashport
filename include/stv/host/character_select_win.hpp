#pragma once
// PLAY setup (and the pause menu) > CHARACTER: pick each player's contestant and style, fighting-game style.
// A 320x180 pixel stage (integer-scaled): rotating studio sunburst, chasing marquee bulbs, a
// clean single-screen 100-character roster wall (13x8 grid with subtle per-character signature
// backlights, diagonal wave deal-in, and '?' random tile), and compact spotlit hero podiums on either side with 8-way turntables and comic typewriter catchphrase
// speech bubbles. Choices apply immediately; game state, RAM, replays and netplay hashes never change.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include "stv/host/arcade_menu_win.hpp"
#include "stv/host/characters.hpp"
#include "stv/host/outfits.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace stv::host {

class CharacterSelect {
public:
    static constexpr int kW = 320, kH = 180;

    // All characters sorted alphabetically (case-insensitive) by display name.
    static const std::vector<int>& roster_order() {
        static const auto order = [] {
            std::vector<int> v;
            v.reserve(std::size_t(character::kCount));
            for (int c = 0; c < character::kCount; ++c) v.push_back(c);
            auto less_ci = [](int a, int b) {
                const char* sa = character::name(a);
                const char* sb = character::name(b);
                while (*sa && *sb) {
                    const int ca = std::toupper(static_cast<unsigned char>(*sa++));
                    const int cb = std::toupper(static_cast<unsigned char>(*sb++));
                    if (ca != cb) return ca < cb;
                }
                if (*sa != *sb) return *sa == '\0';
                return a < b;
            };
            std::sort(v.begin(), v.end(), less_ci);
            return v;
        }();
        return order;
    }

    // Vibrant signature backlight colour extracted once per character from their pack palette.
    static std::uint32_t signature_colour(int c) {
        static const auto cols = [] {
            std::array<std::uint32_t, character::kCount> out{};
            out[0] = 0xffb830u;   // THE CONTESTANT: classic Smash TV studio gold
            for (int i = 1; i < character::kCount; ++i) {
                const auto& pk = character::kPack[i - 1];
                std::uint32_t best = 0x5c3c98u;
                int best_score = -1;
                for (int j = 0; j < pk.pen_count; ++j) {
                    const std::uint32_t rgb = pk.pens[j].rgb;
                    const int r = int((rgb >> 16) & 255), g = int((rgb >> 8) & 255), b = int(rgb & 255);
                    const int mx = std::max({r, g, b}), mn = std::min({r, g, b});
                    const int chroma = mx - mn;
                    const int lum = (r * 3 + g * 6 + b) / 10;
                    if (lum < 42 || lum > 238) continue;
                    const int score = chroma * 3 + lum / 2;
                    if (score > best_score) { best_score = score; best = rgb; }
                }
                out[std::size_t(i)] = best;
            }
            return out;
        }();
        return cols[std::size_t(std::clamp(c, 0, character::kCount - 1))];
    }

    static int slot_of(int c) {
        const auto& order = roster_order();
        for (int i = 0; i < int(order.size()); ++i)
            if (order[std::size_t(i)] == c) return i;
        return 0;
    }

    enum class Action {
        Up, Down, Left, Right, Home, End, Confirm, Random, Style, Done, Back
    };

    void open() {
        accepted_ = false;
        open_ = true;
        active_ = 0;
        joined_ = {true, false};
        locked_ = {false, false};
        opened_ = 0;
        on_random_ = {false, false};
    }
    void close() { open_ = false; }
    bool is_open() const { return open_; }
    // How the page was left: true = the contestants were accepted (Done), false = backed out.
    bool accepted() const { return accepted_; }
    bool player_joined(int player) const { return joined_[std::size_t(player & 1)]; }

    // 13x8 grid inside the centre glass panel: 100 characters + '?' RANDOM + 3 corner trim tiles.
    static constexpr int kPanelX0 = 56, kPanelX1 = 264, kPanelY0 = 20, kPanelY1 = 166;
    static constexpr int kCols = 13, kRows = 8, kCell = 14, kGap = 1, kPitch = kCell + kGap;
    static constexpr int kGridW = kCols * kPitch - kGap;   // 194 px
    static constexpr int kGridH = kRows * kPitch - kGap;   // 119 px
    static constexpr int kGridX = kPanelX0 + (kPanelX1 - kPanelX0 - kGridW) / 2;   // 63
    static constexpr int kGridY = 26;

    // Returns character id, or -1 when landing on the '?' RANDOM tile.
    static int step_grid(int cur_slot, int dx, int dy) {
        const auto& order = roster_order();
        const int n = int(order.size());
        if (n <= 0) return 0;
        const bool has_rand = n < kCols * kRows;
        const int total = n + (has_rand ? 1 : 0);
        const int idx = std::clamp(cur_slot, 0, total - 1);
        int col = idx % kCols, row = idx / kCols;
        if (dx) {
            const int len = row == kRows - 1 ? total - row * kCols : kCols;
            col = (col + dx + len) % len;
        }
        if (dy) {
            do { row = (row + dy + kRows) % kRows; } while (row * kCols + col >= total);
        }
        const int next = row * kCols + col;
        return (has_rand && next == n) ? -1 : order[std::size_t(next)];
    }

    // Independent per-player controls (player 0 = P1, player 1 = P2):
    //   P1 controls ONLY select P1's character; P2 controls ONLY select P2's character.
    //   If P2 never presses a control, P2 stays at default.
    bool input(int player, Action act, std::array<int, 2>& chr, std::array<int, 2>& style, unsigned long long ms) {
        if (act == Action::Done || act == Action::Back) {
            open_ = false;
            accepted_ = act == Action::Done;
            return false;
        }
        const std::size_t p = std::size_t(player & 1);
        active_ = int(p);
        joined_[p] = true;
        const int n_styles = int(outfit::kOutfits.size());
        const auto& order = roster_order();
        const int n = int(order.size());
        bool changed = false;

        auto pick = [&](int c) {
            c = std::clamp(c, 0, character::kCount - 1);
            on_random_[p] = false;
            if (c == chr[p]) return;
            chr[p] = c;
            swap_ms_[p] = ms ? ms : 1;
            locked_[p] = false;
            changed = true;
        };
        auto roll_random = [&] {
            if (character::kCount <= 1) return;
            rng_ ^= ms + 0x9e3779b97f4a7c15ull + std::uint64_t(p) * 0x517cc1b727220a95ull;
            rng_ ^= rng_ << 13; rng_ ^= rng_ >> 7; rng_ ^= rng_ << 17;
            const int cur = std::clamp(chr[p], 0, character::kCount - 1);
            pick((cur + 1 + int(rng_ % std::uint64_t(character::kCount - 1))) % character::kCount);
        };
        auto cur_slot = [&] {
            if (on_random_[p]) return n;
            return slot_of(std::clamp(chr[p], 0, character::kCount - 1));
        };
        auto move = [&](int dx, int dy) {
            const int res = step_grid(cur_slot(), dx, dy);
            if (res == -1) { on_random_[p] = true; swap_ms_[p] = ms ? ms : 1; locked_[p] = false; return; }
            pick(res);
        };

        switch (act) {
        case Action::Left:  move(-1,  0); break;
        case Action::Right: move( 1,  0); break;
        case Action::Up:    move( 0, -1); break;
        case Action::Down:  move( 0,  1); break;
        case Action::Home:  if (!order.empty()) pick(order.front()); break;
        case Action::End:   if (!order.empty()) pick(order.back()); break;
        case Action::Random: roll_random(); break;
        case Action::Style:
            if (!character::has_styles(chr[p]) || on_random_[p]) break;
            style[p] = (std::clamp(style[p], 0, n_styles - 1) + 1) % n_styles;
            style_ms_[p] = ms ? ms : 1;
            locked_[p] = false;
            changed = true;
            break;
        case Action::Confirm: {
            if (on_random_[p]) { roll_random(); break; }
            const bool all_ready = locked_[0] && (!joined_[1] || locked_[1]);
            if (all_ready) { open_ = false; accepted_ = true; break; }
            if (!locked_[p]) {
                locked_[p] = true;
                lock_ms_[p] = swap_ms_[p] = ms ? ms : 1;
            }
            break;
        }
        case Action::Done:
        case Action::Back:
            open_ = false;
            break;
        }
        return changed;
    }

    void draw(HDC dc, int cw, int ch, const ArcadeMenuFont* font, const gsp::Machine& m,
              const std::array<int, 2>& chr, const std::array<int, 2>& style, unsigned long long ms,
              const std::map<std::string, std::uint64_t>* kills = nullptr) {
        if (!open_ || cw < 320 || ch < 180) return;
        if (!opened_) opened_ = ms ? ms : 1;
        const unsigned long long t = ms >= opened_ ? ms - opened_ : 0;
        const int k = std::max(1, std::min(cw / kW, ch / kH));
        const int ox = (cw - kW * k) / 2, oy = (ch - kH * k) / 2;
        canvas_.assign(std::size_t(kW) * kH, 0);
        stage(chr, t);
        roster(m, chr, style, t, ms);
        for (int p = 0; p < 2; ++p) podium(m, p, chr[std::size_t(p)], style[std::size_t(p)], t, ms);
        celebration_fx(t, ms);
        RECT all{0, 0, cw, ch};
        SetDCBrushColor(dc, RGB(4, 2, 8));
        FillRect(dc, &all, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
        BITMAPINFO bi{};
        bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bi.bmiHeader.biWidth = kW; bi.bmiHeader.biHeight = -kH;
        bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32;
        SetStretchBltMode(dc, COLORONCOLOR);
        StretchDIBits(dc, ox, oy, kW * k, kH * k, 0, 0, kW, kH, canvas_.data(), &bi, DIB_RGB_COLORS, SRCCOPY);
        text_layer(dc, font, k, ox, oy, chr, style, t, ms, kills);
    }

private:
    friend class CompanionsSelect;   // shares the bubble word-wrap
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
    static int podium_x(int p) { return p ? 290 : 30; }
    static constexpr int kFloorY = 116;

    static COLORREF to_colorref(std::uint32_t rgb) {
        return RGB((rgb >> 16) & 255, (rgb >> 8) & 255, rgb & 255);
    }

    int bubble_bob(int p, unsigned long long ms) const {
        const auto at = swap_ms_[std::size_t(p)];
        if (!at || ms < at || ms - at >= 200) return 0;
        return int(200 - (ms - at)) / 55;
    }

    // ---- Smash TV studio: clean rotating sunburst subtly tinted by the active pick, floor, marquee
    void stage(const std::array<int, 2>& chr, unsigned long long t) {
        const int active_c = std::clamp(chr[std::size_t(active_)], 0, character::kCount - 1);
        const bool all_ready = locked_[0] && (!joined_[1] || locked_[1]);
        const std::uint32_t team_accent = all_ready ? 0x38e078u : (active_ ? 0x3c78ffu : 0xff3848u);
        const std::uint32_t accent = mix(team_accent, signature_colour(active_c), 72);
        const std::uint32_t ray_a = mix(0x360c34u, accent, 52);
        const std::uint32_t ray_b = mix(0x1b072eu, accent, 20);
        const double spin = double(t) / 22000.0 * 6.2831853;
        const int cx = kW / 2, cy = 72;
        for (int y = 0; y < kFloorY + 10; ++y)
            for (int x = 0; x < kW; ++x) {
                const double a = std::atan2(double(y - cy), double(x - cx)) + spin;
                const int ray = int(std::floor((a + 3.1415927) / (6.2831853 / 24.0))) & 1;
                const int d = int(std::hypot(double(x - cx), double(y - cy)));
                put(x, y, mix(ray ? ray_a : ray_b, 0x07020cu, std::min(256, d * 2)));
            }

        // Perspective-scrolling studio floor + gold stage trim.
        const int scroll = int(t / 60) % 16;
        for (int y = kFloorY + 10; y < kH; ++y)
            for (int x = 0; x < kW; ++x) {
                const int ty = (y - kFloorY - 10 + scroll) / 8, tx = (x + (y - kFloorY) / 2) / 16;
                const bool grout = (y - kFloorY - 10 + scroll) % 8 == 0 || (x + (y - kFloorY) / 2) % 16 == 0;
                const std::uint32_t tile = (tx + ty) & 1 ? 0x204d56u : 0x173a42u;
                put(x, y, grout ? 0x0b1c22u : mix(tile, 0x04080au, (kH - y) * 3));
            }
        rect(0, kFloorY + 9, kW, kFloorY + 11, 0xffd24eu);

        // Chasing incandescent marquee bulbs around the perimeter.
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

    // ---- one player's compact hero podium: character aura pillar, spotlight, comic speech bubble,
    //      spinning turntable disc, 2x 8-way contestant, swap & lock-in FX
    void podium(const gsp::Machine& m, int p, int c, int s, unsigned long long t, unsigned long long ms) {
        const int px = podium_x(p);
        const int bay_x0 = p ? kPanelX1 : 4;
        const int bay_x1 = p ? kW - 4 : kPanelX0;
        const bool on = joined_[std::size_t(p)], locked = locked_[std::size_t(p)];
        const std::uint32_t team = p ? 0x2a64e6u : 0xe62a2au;
        const std::uint32_t sig = signature_colour(c);
        const std::uint32_t rim = locked ? 0x40e070u : on ? 0xffd24eu : mix(team, 0x403058u, 100);

        // Character-coloured vertical studio backlight pillar behind the contestant.
        const int pulse = 18 + int(10.0 * std::sin(double(t) / 260.0 + p * 3.14));
        for (int y = 46; y < kFloorY + 6; ++y) {
            for (int dx = -16; dx <= 16; ++dx) {
                const int a = std::max(0, (16 - std::abs(dx)) * (on ? pulse + 16 : pulse) / 16);
                blend(px + dx, y, locked ? 0x40ff88u : sig, a);
            }
        }

        // Warm overhead spotlight cone from below the speech bubble down to the disc.
        for (int y = 44; y < kFloorY + 9; ++y) {
            const int half = 6 + (y - 44) * 16 / (kFloorY - 36);
            for (int x = std::max(bay_x0, px - half); x <= std::min(bay_x1 - 1, px + half); ++x)
                blend(x, y, 0xfff0b4u, 28 + 26 * (y - 44) / (kFloorY - 34));
        }

        // Compact spotlit turntable disc (rx=22, ry=6) with glowing neon rim.
        for (int y = -6; y <= 6; ++y)
            for (int x = -22; x <= 22; ++x) {
                const double e = double(x * x) / (22.0 * 22.0) + double(y * y) / (6.0 * 6.0);
                if (e > 1.0) continue;
                const std::uint32_t ring_col = locked ? 0x58ff90u : 0xffd24eu;
                const std::uint32_t c2 = e > 0.72 ? ring_col : mix(mix(team, sig, 64), 0x100810u, std::clamp(int((y + 6) * 16), 0, 200));
                put(px + x, kFloorY + 3 + y, c2);
            }
        for (int a = 0; a < 14; ++a) {
            const double ang = a * 6.2831853 / 14 + double(t) / 620.0;
            const int bx = px + int(std::lround(19.5 * std::cos(ang))), by = kFloorY + 3 + int(std::lround(5.0 * std::sin(ang)));
            if (std::sin(ang) > -0.2) rect(bx, by, bx + 2, by + 1, ((a + int(t / 110)) & 3) == 0 ? 0xffffffu : 0xffb43cu);
        }

        // 2x turntable contestant clipped cleanly inside the side bay.
        static constexpr int kDir[8] = {6, 8, 9, 10, 12, 10, 9, 8};
        static constexpr bool kMirror[8] = {false, false, false, false, false, true, true, true};
        const unsigned long long since = swap_ms_[std::size_t(p)] && ms >= swap_ms_[std::size_t(p)] ? ms - swap_ms_[std::size_t(p)] : t;
        const unsigned long long beat = since % 9000;
        const int facing = beat < 4200 ? 0 : int((beat - 4200) / 600) % 8;
        const int weapon = int(since / 9000 + std::size_t(p) * 2) % character::kWeaponBlocks;
        const int dir = kDir[facing];
        const int steps = std::max(1, character::run_steps(dir));
        const int step = int(since / 75) % steps;
        const auto pal = character::palette(m, p, c, s);
        const int stance = character::find_frame(1, dir, 0);
        const int legs = facing == 0 && stance >= 0 ? stance : character::find_frame(0, dir, 0, step);
        const int tsteps = std::max(1, character::torso_steps(dir, weapon));
        const bool firing = tsteps > 1 &&
            ((beat >= 1300 && beat < 2600) ||
             (beat >= 4200 && ((beat / 750) & 1) != 0) ||
             (locked && ((since / 800) & 1) == 0));
        const int torso = character::find_frame(2, dir, weapon, firing ? int(since / 110) % tsteps : 0);
        const int X = px / 2, Y = (kFloorY + 2) / 2 - character::foot_row(m, dir);
        const bool mirror = kMirror[facing];
        layer_.assign(std::size_t(kW) * kH, kClear);
        if (legs >= 0) character::draw_frame(m, c, pal, legs, layer_, kW, kH, X, Y, 2, mirror, false);
        if (torso >= 0) character::draw_frame(m, c, pal, torso, layer_, kW, kH, X, Y, 2, mirror);
        const std::uint32_t outline_c = locked ? 0x90ffb8u : mix(0xfff4c8u, sig, 64);
        for (int y = 46; y < kH - 1; ++y)
            for (int x = std::max(bay_x0, 1); x < std::min(bay_x1, kW - 1); ++x) {
                const std::size_t i = std::size_t(y) * kW + std::size_t(x);
                if (layer_[i] != kClear) continue;
                auto body = [&](std::size_t j) { return layer_[j] != kClear; };
                if (body(i - 1) || body(i + 1) || body(i - kW) || body(i + kW)) blend(x, y, outline_c, 165);
            }
        for (int y = 46; y < kH; ++y)
            for (int x = bay_x0; x < bay_x1; ++x) {
                const std::size_t i = std::size_t(y) * kW + std::size_t(x);
                if (layer_[i] != kClear) canvas_[i] = layer_[i];
            }

        // Swap / lock-in energy burst + rising sparks around the character.
        if (swap_ms_[std::size_t(p)] && ms >= swap_ms_[std::size_t(p)] && ms - swap_ms_[std::size_t(p)] < 480) {
            const int age = int(ms - swap_ms_[std::size_t(p)]);
            const int r = 5 + age / 11;
            const std::uint32_t burst = locked ? 0x60ff98u : mix(0xfffadcu, sig, 96);
            for (int a = 0; a < 56; ++a) {
                const double ang = a * 6.2831853 / 56;
                const int fx = px + int(r * std::cos(ang)), fy = kFloorY - 34 + int(r * std::sin(ang) * 0.9);
                if (fx >= bay_x0 && fx < bay_x1) blend(fx, fy, burst, 255 - age * 255 / 480);
            }
            for (int sp = 0; sp < 14; ++sp) {
                const double ang = sp * 2.39996 + 0.5;
                const int d = age / 6 + (sp * 7) % 9;
                const int fx = px + int(d * std::cos(ang)), fy = kFloorY - 34 + int(d * std::sin(ang));
                if (fx >= bay_x0 && fx < bay_x1) put(fx, fy, sp & 1 ? 0xffd24eu : 0xffffffu);
            }
        }

        // Comic / TV-show catchphrase speech bubble floating right above the contestant!
        const int bob = bubble_bob(p, ms);
        const int bx0 = px - 24, bx1 = px + 24, by0 = 19 - bob, by1 = 45 - bob;
        const std::uint32_t bg_top = mix(0x180d2eu, sig, on ? 54 : 26);
        const std::uint32_t bg_bot = mix(0x090514u, team, on ? 32 : 14);
        // Drop shadow
        for (int y = by0 + 2; y < by1 + 2; ++y)
            for (int x = bx0 + 2; x < bx1 + 2; ++x)
                blend(x, y, 0x040208u, 155);
        // Rounded double-bevel bubble frame
        rect(bx0 + 1, by0, bx1 - 1, by1, rim);
        rect(bx0, by0 + 1, bx1, by1 - 1, rim);
        for (int y = by0 + 1; y < by1 - 1; ++y) {
            const std::uint32_t row_c = mix(bg_top, bg_bot, (y - by0) * 256 / std::max(1, by1 - by0));
            const int inset = (y == by0 + 1 || y == by1 - 2) ? 2 : 1;
            rect(bx0 + inset, y, bx1 - inset, y + 1, row_c);
        }
        // Bright neon top highlight + subtle corner sparkles on character change
        rect(bx0 + 3, by0 + 1, bx1 - 3, by0 + 2, mix(rim, 0xffffffu, 110));
        if (swap_ms_[std::size_t(p)] && ms >= swap_ms_[std::size_t(p)] && ms - swap_ms_[std::size_t(p)] < 240) {
            const int age = int(ms - swap_ms_[std::size_t(p)]);
            const int a = 240 - age;
            blend(bx0 - 1, by0, 0xfff8a0u, a); blend(bx1, by0, 0xfff8a0u, a);
            blend(bx0, by0 - 1, 0xffffffu, a); blend(bx1 - 1, by0 - 1, 0xffffffu, a);
        }
        // Speech pointer tail pointing right at the contestant's head
        for (int dy = 0; dy < 5; ++dy) {
            const int half = 4 - dy;
            put(px - half, by1 - 1 + dy, rim);
            put(px + half, by1 - 1 + dy, rim);
            for (int x = px - half + 1; x < px + half; ++x) put(x, by1 - 1 + dy, bg_bot);
        }
        put(px, by1 + 4, rim);
    }

    // ---- dual-lock celebration fireworks over the stage wings when BOTH players are locked in!
    void celebration_fx(unsigned long long t, unsigned long long ms) {
        if (!locked_[0] || !locked_[1]) return;
        const unsigned long long both_at = std::max(lock_ms_[0], lock_ms_[1]);
        const unsigned long long age = (both_at && ms >= both_at) ? (ms - both_at) : t;
        static constexpr std::uint32_t kFire[5] = {0xffd24eu, 0xff4878u, 0x48e8ffu, 0x60ff90u, 0xffffffu};
        for (int p = 0; p < 2; ++p) {
            const int cx = podium_x(p), cy = 62;
            const unsigned long long phase = (age + std::uint64_t(p * 320)) % 900;
            const int r = 4 + int(phase / 24);
            const int alpha = std::max(0, 230 - int(phase * 230 / 900));
            for (int s = 0; s < 12; ++s) {
                const double ang = s * 6.2831853 / 12.0 + double(p) * 0.3;
                const int fx = cx + int(r * std::cos(ang));
                const int fy = cy + int(r * std::sin(ang)) + int(phase * phase / 120000);
                if ((p == 0 && fx >= 4 && fx < kPanelX0) || (p == 1 && fx >= kPanelX1 && fx < kW - 4))
                    blend(fx, fy, kFire[(s + int(t / 160)) % 5], alpha);
            }
        }
    }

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

    // ---- dazzling 100-character alphabetical roster wall (13x8 @ 14x14) with per-character
    //      signature aura backlights, diagonal deal-in, sweeping sheen, and live studio VU tiles
    void roster(const gsp::Machine& m, const std::array<int, 2>& chr, const std::array<int, 2>& style,
                unsigned long long t, unsigned long long ms) {
        const auto& order = roster_order();
        const int n = int(order.size());
        const int active_c = std::clamp(chr[std::size_t(active_)], 0, character::kCount - 1);
        const std::uint32_t accent = (locked_[0] && locked_[1]) ? 0x40e070u : mix(active_ ? 0x3c78ffu : 0xff3848u, signature_colour(active_c), 80);

        // Outer gold frame + neon corner rivets + deep tinted glass interior.
        rect(kPanelX0, kPanelY0, kPanelX1, kPanelY1, 0xffd24eu);
        rect(kPanelX0 + 1, kPanelY0 + 1, kPanelX1 - 1, kPanelY1 - 1, 0x301808u);
        const std::uint32_t glass_top = mix(0x160c28u, accent, 40);
        for (int y = kPanelY0 + 2; y < kPanelY1 - 2; ++y)
            for (int x = kPanelX0 + 2; x < kPanelX1 - 2; ++x)
                put(x, y, mix(glass_top, 0x06030cu, (y - kPanelY0 - 2) * 256 / (kPanelY1 - kPanelY0 - 4)));

        // Clean gold divider above the bottom selection info bar.
        rect(kPanelX0 + 2, 149, kPanelX1 - 2, 150, mix(0xffd24eu, accent, 72));

        const int f = character::find_frame(2, 6, 0);
        const int sheen = int(t % 6800) / 3 - 60;
        const int cur[2] = {std::clamp(chr[0], 0, character::kCount - 1), std::clamp(chr[1], 0, character::kCount - 1)};
        const bool has_rand = n < kCols * kRows;

        for (int slot = 0; slot < kCols * kRows; ++slot) {
            const int col = slot % kCols, row = slot / kCols;
            const int x = kGridX + col * kPitch, y = kGridY + row * kPitch;
            const unsigned long long born = std::uint64_t(col + row) * 12;
            if (slot > n || (slot == n && !has_rand)) {
                // Clean recessed studio trim in the 3 unused corner slots.
                rect(x, y, x + kCell, y + kCell, 0x0a0614u);
                for (int yy = 3; yy < kCell - 2; yy += 3)
                    rect(x + 2, y + yy, x + kCell - 2, y + yy + 1, 0x161028u);
                continue;
            }
            if (t < born) { rect(x, y, x + kCell, y + kCell, 0x0c0616u); continue; }
            if (slot == n) {
                // Classic '?' RANDOM mystery tile
                const bool pulse = ((t / 260) & 1) != 0;
                const std::uint32_t top = pulse ? 0x7630a8u : 0x421c68u;
                for (int yy = 0; yy < kCell; ++yy) rect(x, y + yy, x + kCell, y + yy + 1, mix(top, 0x0c0618u, yy * 195 / kCell));
                rect(x, y, x + kCell, y + 1, mix(top, 0xffffffu, 70));
                static constexpr const char* kQ[7] = {".XXX.", "X...X", "...XX", "..XX.", "..X..", ".....", "..X.."};
                const int qx = x + (kCell - 5) / 2, qy = y + (kCell - 7) / 2;
                const std::uint32_t qcol = pulse ? 0xfff498u : 0xffd24eu;
                for (int j = 0; j < 7; ++j)
                    for (int i = 0; i < 5; ++i)
                        if (kQ[j][i] == 'X') put(qx + i, qy + j, qcol);
                continue;
            }
            const int cid = order[std::size_t(slot)];
            const bool p1 = joined_[0] && !on_random_[0] && cur[0] == cid;
            const bool p2 = joined_[1] && !on_random_[1] && cur[1] == cid;
            const bool hot = !on_random_[std::size_t(active_)] && cur[active_] == cid;
            // Subtle signature-colour tint behind each portrait so all 100 pop without visual clutter.
            const std::uint32_t sig = signature_colour(cid);
            const std::uint32_t idle_top = mix(0x261a44u, sig, 54);
            const std::uint32_t top = p1 && p2 ? 0x943ab0u : p1 ? 0xa02838u : p2 ? 0x2846b8u : idle_top;
            const std::uint32_t bot = mix(0x0c0718u, sig, 18);
            for (int yy = 0; yy < kCell; ++yy) rect(x, y + yy, x + kCell, y + yy + 1, mix(top, bot, yy * 200 / kCell));
            // Subtle glossy top edge highlight on every portrait cell.
            rect(x, y, x + kCell, y + 1, mix(top, 0xffffffu, 45));

            const int pal_p = (p2 && !p1) ? 1 : 0;
            const auto pal = character::palette(m, pal_p, cid, cid == 0 ? style[std::size_t(pal_p)] : 0);
            chip_canvas_.assign(std::size_t(kCell) * kCell, kClear);
            if (f >= 0) character::draw_frame(m, cid, pal, f, chip_canvas_, kCell, kCell, kCell / 2 + 2, -27, 1, false);
            for (int yy = 0; yy < kCell; ++yy)
                for (int xx = 0; xx < kCell; ++xx) {
                    const auto v = chip_canvas_[std::size_t(yy) * kCell + xx];
                    if (v != kClear) put(x + xx, y + yy, v);
                    const int d = (x + xx + y + yy) - sheen;
                    if (d >= 0 && d < 6) blend(x + xx, y + yy, 0xffffffu, 36);
                }
            if (t < born + 120)
                for (int yy = 0; yy < kCell; ++yy) for (int xx = 0; xx < kCell; ++xx)
                    blend(x + xx, y + yy, 0xfffadcu, int(220 - (t - born) * 220 / 120));
            if (hot) {
                const auto at = swap_ms_[std::size_t(active_)];
                if (at && ms >= at && ms - at < 170)
                    for (int yy = 0; yy < kCell; ++yy) for (int xx = 0; xx < kCell; ++xx)
                        blend(x + xx, y + yy, 0xffffffu, int(165 - (ms - at) * 165 / 170));
            }
        }

        // High-visibility glowing P1 / P2 arcade cursors with orbiting corner sparks.
        const bool flash = ((t / 190) & 1) != 0;
        auto colour = [&](int p) -> std::uint32_t {
            if (locked_[std::size_t(p)]) return 0x40e070u;
            const std::uint32_t team = p ? 0x3c78ffu : 0xff3030u;
            return active_ == p && flash ? 0xffffffu : team;
        };
        for (int pass = 0; pass < 2; ++pass) {
            const int pl = pass ? active_ : active_ ^ 1;
            if (!joined_[std::size_t(pl)]) continue;
            const int slot = (on_random_[std::size_t(pl)] && has_rand) ? n : slot_of(cur[pl]);
            if (slot < 0) continue;
            const int x = kGridX + (slot % kCols) * kPitch, y = kGridY + (slot / kCols) * kPitch;
            const bool shared = joined_[0] && joined_[1] && !on_random_[0] && !on_random_[1] && cur[0] == cur[1];
            const std::uint32_t tl = colour(shared ? 0 : pl), br = colour(shared ? 1 : pl);
            const int pad = 1;
            if (pass) {
                const std::uint32_t glow = locked_[std::size_t(pl)] ? 0x40e070u : pl ? 0x3c78ffu : 0xff3030u;
                for (int r = 1; r <= 2; ++r) {
                    const int a = r == 1 ? 135 : 55;
                    const int x0 = x - pad - r, y0 = y - pad - r, x1 = x + kCell + pad - 1 + r, y1 = y + kCell + pad - 1 + r;
                    for (int i = x0; i <= x1; ++i) { blend(i, y0, glow, a); blend(i, y1, glow, a); }
                    for (int j = y0 + 1; j < y1; ++j) { blend(x0, j, glow, a); blend(x1, j, glow, a); }
                }
            }
            rect(x - pad, y - pad, x + kCell + pad, y - pad + 2, tl);
            rect(x - pad, y - pad, x - pad + 2, y + kCell + pad, tl);
            rect(x - pad, y + kCell + pad - 2, x + kCell + pad, y + kCell + pad, br);
            rect(x + kCell + pad - 2, y - pad, x + kCell + pad, y + kCell + pad, br);
            // Compact 1P / 2P corner badge tucked cleanly at the bottom corner.
            const int tx = pl ? x + kCell - 8 : x - 1, ty = y + kCell - 6;
            rect(tx, ty, tx + 9, ty + 7, locked_[std::size_t(pl)] ? 0x1c8038u : pl ? 0x2a64e6u : 0xe62a2au);
            glyphs(tx + 1, ty + 1, pl, 0xffffffu);
            if (locked_[std::size_t(pl)]) {   // locked in: a tick stays on the portrait
                static constexpr const char* kTick[4] = {"....X", "...X.", "X.X..", ".X..."};
                const int bx = pl ? x - 2 : x + kCell - 6, by = y - 2;
                rect(bx - 1, by - 1, bx + 8, by + 7, 0x0a2c14u);
                rect(bx, by, bx + 7, by + 6, 0x24b050u);
                for (int j = 0; j < 4; ++j)
                    for (int i = 0; i < 5; ++i)
                        if (kTick[j][i] == 'X') put(bx + 1 + i, by + 1 + j, 0xffffffu);
            }
        }
    }

    // Balanced word-wrap for comic speech bubbles (1..3 lines).
    static std::vector<std::string> wrap_quote(const std::string& raw, int max_lines = 3) {
        const std::string s = "\"" + raw + "\"";
        if (s.size() <= 13) return {s};
        const int target_lines = s.size() <= 26 ? 2 : std::min(3, max_lines);
        const std::size_t max_chars = std::max<std::size_t>(10, (s.size() + std::size_t(target_lines) - 1) / std::size_t(target_lines) + 2);
        std::vector<std::string> lines;
        std::size_t i = 0;
        while (i < s.size()) {
            while (i < s.size() && s[i] == ' ') ++i;
            if (i >= s.size()) break;
            if (int(lines.size()) == target_lines - 1 || s.size() - i <= max_chars) {
                lines.push_back(s.substr(i));
                break;
            }
            std::size_t cut = i + max_chars;
            std::size_t sp = s.rfind(' ', cut);
            if (sp != std::string::npos && sp > i) {
                lines.push_back(s.substr(i, sp - i));
                i = sp + 1;
            } else {
                lines.push_back(s.substr(i, max_chars));
                i += max_chars;
            }
        }
        if (lines.empty()) lines.push_back(s);
        return lines;
    }

    static std::uint64_t kill_count(const std::map<std::string, std::uint64_t>* kills, int c) {
        if (!kills) return 0;
        const auto it = kills->find(character::id(c));
        return it != kills->end() ? it->second : 0;
    }
    static std::string format_kills(std::uint64_t n) {
        std::string s = std::to_string(n), out;
        for (std::size_t i = 0; i < s.size(); ++i) {
            if (i && (s.size() - i) % 3 == 0) out.push_back(',');
            out.push_back(s[i]);
        }
        return out + (n == 1 ? " KILL" : " KILLS");
    }

    // ---- arcade-font marquee, typewriter catchphrase bubbles, showcase bar & footer
    void text_layer(HDC dc, const ArcadeMenuFont* font, int k, int ox, int oy, const std::array<int, 2>& chr,
                    const std::array<int, 2>& style, unsigned long long t, unsigned long long ms,
                    const std::map<std::string, std::uint64_t>* kills) {
        auto R = [&](int x0, int y0, int x1, int y1) { return RECT{ox + x0 * k, oy + y0 * k, ox + x1 * k, oy + y1 * k}; };
        auto fill = [&](RECT r, COLORREF c) { SetDCBrushColor(dc, c); FillRect(dc, &r, static_cast<HBRUSH>(GetStockObject(DC_BRUSH))); };
        auto text = [&](RECT r, const std::string& s, bool large, COLORREF ink, COLORREF paper, UINT align = DT_CENTER) {
            if (font) { font->draw(dc, r, s, large, ink, paper, align); return; }
            SetBkMode(dc, TRANSPARENT); SetTextColor(dc, ink);
            DrawTextA(dc, s.c_str(), int(s.size()), &r, align | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
        };

        const COLORREF red = RGB(127, 26, 28), gold = RGB(255, 212, 78), dark = RGB(14, 8, 22), white = RGB(240, 240, 232);
        const COLORREF hot = RGB(196, 40, 36), green = RGB(28, 128, 56), dim = RGB(60, 40, 70), hint = RGB(150, 200, 200);
        const bool flash = (t / 180) & 1;
        const bool ready = locked_[0] && (!joined_[1] || locked_[1]);
        const COLORREF team_of[2] = {RGB(230, 42, 42), RGB(42, 100, 230)};

        // Top marquee title banner aligned flush with the centre roster panel.
        RECT title = R(kPanelX0 + 2, 6, kPanelX1 - 2, 18);
        fill(R(kPanelX0, 5, kPanelX1, 19), ready && flash ? RGB(100, 255, 145) : gold);
        fill(title, ready ? green : red);
        InflateRect(&title, -k * 2, -k);
        const std::string headline = ready ? (joined_[1] ? "* BOTH PLAYERS READY! *" : "* PLAYER 1 READY! *")
                                           : "* 100 CONTESTANTS! PICK YOUR FIGHTER! *";
        text(title, headline, true, ready && flash ? white : gold, ready ? green : red);

        // Left (P1) & Right (P2) compact podium headers, typewriter catchphrase bubbles, and name/kill plates.
        for (int p = 0; p < 2; ++p) {
            const int cx = podium_x(p);
            const bool on = joined_[std::size_t(p)], locked = locked_[std::size_t(p)];
            const COLORREF team = team_of[p];
            const COLORREF team_dim = p ? RGB(24, 40, 84) : RGB(84, 24, 30);
            const int c = std::clamp(chr[std::size_t(p)], 0, character::kCount - 1);
            const std::uint32_t sig = signature_colour(c);

            // Player header plate (vertically aligned with the top marquee banner).
            RECT tag = R(cx - 23, 8, cx + 23, 16);
            const COLORREF tag_paper = locked ? green : on ? team : team_dim;
            fill(R(cx - 24, 7, cx + 24, 17), on ? gold : dim);
            fill(tag, tag_paper);
            std::string label = p ? (on ? "PLAYER 2" : "P2 DEFAULT") : "PLAYER 1";
            if (locked) label = p ? "P2 LOCKED!" : "P1 LOCKED!";
            else if (on) label = flash ? "> " + label + " <" : ">  " + label + "  <";
            text(tag, label, false, on || locked ? white : RGB(155, 155, 168), tag_paper);

            // Catchphrase text inside the comic speech bubble above the character (snappy 200ms typewriter reveal!).
            const int bob = bubble_bob(p, ms);
            const COLORREF bub_bg = to_colorref(mix(0x110921u, sig, on ? 42 : 20));
            const COLORREF bub_ink = locked ? RGB(175, 255, 198) : on ? RGB(255, 246, 196) : RGB(222, 222, 236);
            const auto lines = wrap_quote(character::tagline(c), 3);
            std::size_t total_chars = 0;
            for (const auto& l : lines) total_chars += l.size();
            const unsigned long long since_swap = (swap_ms_[std::size_t(p)] && ms >= swap_ms_[std::size_t(p)]) ? (ms - swap_ms_[std::size_t(p)]) : 1000;
            std::size_t reveal = since_swap >= 200 ? total_chars : std::max<std::size_t>(2, total_chars * std::size_t(since_swap) / 200);

            const int bx0 = cx - 22, bx1 = cx + 22;
            const int by0 = 21 - bob, by1 = 43 - bob;
            const int avail_h = by1 - by0;
            const int nlines = int(lines.size());
            const int line_h = nlines == 1 ? 11 : (nlines == 2 ? 9 : 7);
            const int total_h = nlines * line_h + (nlines - 1);
            const int start_y = by0 + (avail_h - total_h) / 2;
            for (int li = 0; li < nlines && reveal > 0; ++li) {
                const auto& full = lines[std::size_t(li)];
                const std::size_t take = std::min(reveal, full.size());
                reveal -= take;
                const int ly0 = start_y + li * (line_h + 1);
                text(R(bx0, ly0, bx1, ly0 + line_h), full.substr(0, take), false, bub_ink, bub_bg);
            }

            // Name plate below the podium disc.
            RECT plate = R(cx - 23, kFloorY + 13, cx + 23, kFloorY + 23);
            const COLORREF paper = locked ? green : on ? red : dark;
            fill(R(cx - 24, kFloorY + 12, cx + 24, kFloorY + 24), locked || on ? gold : dim);
            fill(plate, paper);
            text(plate, character::name(c), false, locked ? white : on ? gold : white, paper);

            const std::uint64_t kc = kill_count(kills, c);
            if (character::has_styles(c)) {
                RECT sub = R(cx - 23, kFloorY + 26, cx + 23, kFloorY + 35);
                fill(sub, dark);
                text(sub, outfit::kOutfits[std::size_t(std::clamp(style[std::size_t(p)], 0, int(outfit::kOutfits.size()) - 1))].name, false, gold, dark);
                RECT kr = R(cx - 23, kFloorY + 37, cx + 23, kFloorY + 46);
                fill(kr, dark);
                text(kr, format_kills(kc), false, kc ? RGB(130, 232, 255) : RGB(120, 120, 138), dark);
            } else {
                RECT kr = R(cx - 23, kFloorY + 26, cx + 23, kFloorY + 35);
                fill(kr, dark);
                text(kr, format_kills(kc), false, kc ? RGB(130, 232, 255) : RGB(120, 120, 138), dark);
                RECT rk = R(cx - 23, kFloorY + 37, cx + 23, kFloorY + 46);
                fill(rk, dark);
                text(rk, "#" + std::to_string(slot_of(c) + 1) + " OF " + std::to_string(character::kCount), false, to_colorref(mix(sig, 0xffe8a0u, 150)), dark);
            }

            if (locked) {
                const unsigned long long age = lock_ms_[std::size_t(p)] && ms >= lock_ms_[std::size_t(p)] ? ms - lock_ms_[std::size_t(p)] : 1000;
                const int drop = age < 200 ? int(200 - age) / 20 : 0;
                RECT stamp = R(cx - 22, 68 - drop, cx + 22, 77 - drop);
                fill(R(cx - 23, 67 - drop, cx + 23, 78 - drop), gold);
                fill(stamp, green);
                text(stamp, "LOCKED IN!", false, age < 400 && ((age / 80) & 1) ? gold : white, green);
            }
        }

        // Bottom showcase bar inside the centre panel: active pick + kills (or outfit style / mystery roll).
        {
            const std::size_t p = std::size_t(active_);
            const int c = std::clamp(chr[p], 0, character::kCount - 1);
            const bool locked = locked_[p];
            RECT bar = R(kPanelX0 + 2, 150, kPanelX1 - 2, 164);
            RECT inner = R(kPanelX0 + 4, 151, kPanelX1 - 4, 163);
            if (on_random_[p]) {
                const COLORREF purple = RGB(126, 46, 168);
                fill(bar, purple);
                text(inner, "MYSTERY CONTESTANT (?) - PRESS {A} TO ROLL", false, gold, purple);
            } else {
                const COLORREF paper = locked ? green : team_of[p];
                fill(bar, paper);
                if (character::has_styles(c)) {
                    const std::string sname = outfit::kOutfits[std::size_t(std::clamp(style[p], 0, int(outfit::kOutfits.size()) - 1))].name;
                    const bool pop = style_ms_[p] && ms >= style_ms_[p] && ms - style_ms_[p] < 250;
                    text(inner, std::string(character::name(c)) + " - {S} STYLE: " + sname, false, pop ? gold : white, paper);
                } else {
                    const std::uint64_t kc = kill_count(kills, c);
                    const int rank = slot_of(c) + 1;
                    text(inner, std::string(character::name(c)) + " (#" + std::to_string(rank) + "/" + std::to_string(character::kCount) + ") - " + format_kills(kc), true, white, paper);
                }
            }
        }

        // Footer: controls, DONE, player switch / back.
        RECT help = R(6, kH - 12, 126, kH - 5);
        fill(help, dark);
        text(help, "{DPAD} MOVE  {A} LOCK  {Y:R} RAND", false, hint, dark);
        const COLORREF dpaper = ready ? (flash ? hot : red) : red;
        fill(R(129, kH - 13, 191, kH - 4), gold);
        RECT done = R(130, kH - 12, 190, kH - 5);
        fill(done, dpaper);
        text(done, ready ? "{A} DONE" : "{X:D} DONE", false, ready ? white : gold, dpaper);
        RECT back = R(194, kH - 12, 314, kH - 5);
        fill(back, dark);
        text(back, "OWN PAD/KEYS  {B} BACK", false, hint, dark);
    }

    bool open_ = false;
    bool accepted_ = false;
    int active_ = 0;
    std::array<bool, 2> joined_{true, false};
    std::array<bool, 2> locked_{}, on_random_{};
    unsigned long long opened_ = 0;
    std::array<unsigned long long, 2> swap_ms_{}, style_ms_{}, lock_ms_{};
    std::uint64_t rng_ = 0x2545f4914f6cdd1dull;
    static constexpr std::uint32_t kClear = 0xff00ff01u;
    std::vector<std::uint32_t> chip_canvas_, layer_;
};

}  // namespace stv::host
