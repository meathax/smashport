#pragma once
// MAIN MENU > COMPANIONS: P1 picks up to 2 smart AI Bodyguards (Guard 1 left, Guard 2 right)
// for Widescreen single-player and local 2P co-op (strictly excluded from Online/LAN multiplayer).
// Built in the same 320x180 Smash TV broadcast-studio visual style as CharacterSelect:
//   - Left bay:   Guard 1 companion podium + Signature Weapon
//   - Centre bay: 100-character skin wall (13x8 grid + '?' random) + Leaderboard / difficulty notice
//   - Right bay:  Guard 2 companion podium + Signature Weapon (controlled by P1 via slot switch / auto-advance)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include "stv/gsp/companions.hpp"
#include "stv/gsp/companion_weapons.hpp"
#include "stv/host/arcade_menu_win.hpp"
#include "stv/host/character_select_win.hpp"
#include "stv/host/characters.hpp"
#include "stv/host/outfits.hpp"
#include "stv/host/pc_settings.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace stv::host {

class CompanionsSelect {
public:
    static constexpr int kW = 320, kH = 180;
    static constexpr int kPanelX0 = 56, kPanelX1 = 264, kPanelY0 = 20, kPanelY1 = 166;
    static constexpr int kCols = 13, kRows = 8, kCell = 14, kGap = 1, kPitch = kCell + kGap;
    static constexpr int kGridW = kCols * kPitch - kGap;   // 194 px
    static constexpr int kGridX = kPanelX0 + (kPanelX1 - kPanelX0 - kGridW) / 2;   // 63
    static constexpr int kGridY = 23;
    static constexpr int kFloorY = 90;

    enum class Action {
        Up, Down, Left, Right, Home, End, Confirm, Remove, Random, SwitchSlot, Back
    };

    void open(const std::array<PcSettings::CompanionSlot, 2>& slots) {
        open_ = true;
        opened_ = 0;
        active_slot_ = 0;
        browsing_ = {slots[0].enabled, slots[1].enabled};
        locked_ = {false, false};
        on_random_ = {false, false};
    }
    void close() { open_ = false; }
    bool is_open() const { return open_; }

    // P1 controls both companion slots (Guard 1 and Guard 2) via auto-advance on Confirm
    // and explicit slot switching (LB/RB, Q/E, or Tab), so 1 player can pick 2 companions.
    bool input(Action act, std::array<PcSettings::CompanionSlot, 2>& slots, unsigned long long ms) {
        if (act == Action::Back) {
            open_ = false;
            return false;
        }
        if (act == Action::SwitchSlot) {
            active_slot_ ^= 1;
            locked_[std::size_t(active_slot_)] = false;
            swap_ms_[std::size_t(active_slot_)] = ms ? ms : 1;
            return false;
        }
        const std::size_t p = std::size_t(active_slot_ & 1);
        auto& cur = slots[p];
        const auto& order = CharacterSelect::roster_order();
        const int n = int(order.size());
        bool changed = false;

        auto pick_char = [&](int c) {
            c = std::clamp(c, 0, character::kCount - 1);
            on_random_[p] = false;
            browsing_[p] = true;
            locked_[p] = false;
            if (cur.character == c) return;
            cur.character = c;
            cur.style = 0;
            swap_ms_[p] = ms ? ms : 1;
            if (cur.enabled) changed = true;
        };
        auto roll_random = [&] {
            if (character::kCount <= 1) return;
            rng_ ^= ms + 0x9e3779b97f4a7c15ull + std::uint64_t(p) * 0x517cc1b727220a95ull;
            rng_ ^= rng_ << 13; rng_ ^= rng_ >> 7; rng_ ^= rng_ << 17;
            int pick = int(rng_ % std::uint64_t(character::kCount));
            const std::size_t other = p ^ 1u;
            for (int tries = 0; tries < 8; ++tries) {
                const bool dup = slots[other].enabled && slots[other].character == pick;
                if (!dup && pick != cur.character) break;
                rng_ ^= rng_ << 13; rng_ ^= rng_ >> 7; rng_ ^= rng_ << 17;
                pick = int(rng_ % std::uint64_t(character::kCount));
            }
            cur.enabled = true;
            cur.character = pick;
            cur.style = 0;
            browsing_[p] = true;
            on_random_[p] = false;
            locked_[p] = false;
            swap_ms_[p] = ms ? ms : 1;
            changed = true;
        };
        auto cur_grid_slot = [&] {
            if (on_random_[p]) return n;
            return CharacterSelect::slot_of(std::clamp(cur.character, 0, character::kCount - 1));
        };
        auto move = [&](int dx, int dy) {
            const int res = CharacterSelect::step_grid(cur_grid_slot(), dx, dy);
            if (res == -1) {
                on_random_[p] = true;
                browsing_[p] = true;
                locked_[p] = false;
                swap_ms_[p] = ms ? ms : 1;
                return;
            }
            pick_char(res);
        };

        switch (act) {
        case Action::Left:  move(-1,  0); break;
        case Action::Right: move( 1,  0); break;
        case Action::Up:    move( 0, -1); break;
        case Action::Down:  move( 0,  1); break;
        case Action::Home:  if (!order.empty()) pick_char(order.front()); break;
        case Action::End:   if (!order.empty()) pick_char(order.back()); break;
        case Action::Random: roll_random(); break;
        case Action::Confirm:
            if (on_random_[p]) { roll_random(); break; }
            if (!cur.enabled) {
                cur.enabled = true;
                cur.style = 0;
                browsing_[p] = true;
                locked_[p] = true;
                swap_ms_[p] = ms ? ms : 1;
                changed = true;
                if (p == 0 && !locked_[1]) {
                    active_slot_ = 1;
                    swap_ms_[1] = ms ? ms : 1;
                }
            } else if (!locked_[p]) {
                locked_[p] = true;
                swap_ms_[p] = ms ? ms : 1;
                if (p == 0 && !locked_[1]) {
                    active_slot_ = 1;
                    swap_ms_[1] = ms ? ms : 1;
                }
            } else {
                if (p == 0) {
                    active_slot_ = 1;
                    locked_[1] = false;
                    swap_ms_[1] = ms ? ms : 1;
                } else {
                    open_ = false;
                }
            }
            break;
        case Action::Remove:
            if (cur.enabled || browsing_[p] || on_random_[p]) {
                if (cur.enabled) changed = true;
                cur.enabled = false;
                browsing_[p] = false;
                locked_[p] = false;
                on_random_[p] = false;
                swap_ms_[p] = ms ? ms : 1;
            }
            break;
        case Action::SwitchSlot:
        case Action::Back:
            break;
        }
        return changed;
    }

    void draw(HDC dc, int cw, int ch, const ArcadeMenuFont* font, const gsp::Machine& m,
              const std::array<PcSettings::CompanionSlot, 2>& slots,
              const std::array<int, 2>& human_chr, bool enhanced, unsigned long long ms) {
        if (!open_ || cw < 320 || ch < 180) return;
        if (!opened_) opened_ = ms ? ms : 1;
        const unsigned long long t = ms >= opened_ ? ms - opened_ : 0;
        const int k = std::max(1, std::min(cw / kW, ch / kH));
        const int ox = (cw - kW * k) / 2, oy = (ch - kH * k) / 2;

        canvas_.assign(std::size_t(kW) * kH, 0);
        stage(slots, t);
        roster(m, slots, human_chr, t, ms);
        for (int p = 0; p < 2; ++p) podium(m, p, slots[std::size_t(p)], t, ms);

        RECT all{0, 0, cw, ch};
        SetDCBrushColor(dc, RGB(4, 2, 8));
        FillRect(dc, &all, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
        BITMAPINFO bi{};
        bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bi.bmiHeader.biWidth = kW; bi.bmiHeader.biHeight = -kH;
        bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32;
        SetStretchBltMode(dc, COLORONCOLOR);
        StretchDIBits(dc, ox, oy, kW * k, kH * k, 0, 0, kW, kH, canvas_.data(), &bi, DIB_RGB_COLORS, SRCCOPY);
        text_layer(dc, font, k, ox, oy, slots, enhanced, t, ms);
    }

private:
    std::vector<std::uint32_t> canvas_, chip_canvas_, layer_;
    static constexpr std::uint32_t kClear = 0xff00ff01u;

    static int podium_x(int p) { return p ? 290 : 30; }

    void put(int x, int y, std::uint32_t c) { if (x >= 0 && y >= 0 && x < kW && y < kH) canvas_[std::size_t(y) * kW + x] = c; }
    void rect(int x0, int y0, int x1, int y1, std::uint32_t c) {
        for (int y = std::max(0, y0); y < std::min(kH, y1); ++y)
            for (int x = std::max(0, x0); x < std::min(kW, x1); ++x)
                canvas_[std::size_t(y) * kW + x] = c;
    }
    static std::uint32_t mix(std::uint32_t a, std::uint32_t b, int t256) {
        auto ch = [&](int s) { const int x = int((a >> s) & 255), y = int((b >> s) & 255); return std::uint32_t(x + (y - x) * t256 / 256) << s; };
        return ch(16) | ch(8) | ch(0);
    }
    void blend(int x, int y, std::uint32_t c, int t256) {
        if (x >= 0 && y >= 0 && x < kW && y < kH) { auto& d = canvas_[std::size_t(y) * kW + x]; d = mix(d, c, t256); }
    }
    static COLORREF to_colorref(std::uint32_t rgb) {
        return RGB((rgb >> 16) & 255, (rgb >> 8) & 255, rgb & 255);
    }

    void glyphs(int x, int y, int slot, std::uint32_t ink) {
        static constexpr const char* kC[5] = {"XXX", "X..", "X..", "X..", "XXX"};
        static constexpr const char* kOne[5] = {".X.", "XX.", ".X.", ".X.", "XXX"};
        static constexpr const char* kTwo[5] = {"XXX", "..X", "XXX", "X..", "XXX"};
        for (int j = 0; j < 5; ++j)
            for (int i = 0; i < 3; ++i) {
                if (kC[j][i] == 'X') put(x + i, y + j, ink);
                if ((slot ? kTwo : kOne)[j][i] == 'X') put(x + 4 + i, y + j, ink);
            }
    }

    void stage(const std::array<PcSettings::CompanionSlot, 2>& slots, unsigned long long t) {
        const int p = active_slot_ & 1;
        const auto& cur = slots[std::size_t(p)];
        const std::uint32_t slot_col = gsp::companion_slot_color(p);
        const std::uint32_t accent = mix(slot_col, CharacterSelect::signature_colour(cur.character), 64);
        const std::uint32_t ray_a = mix(0x161238u, accent, 50);
        const std::uint32_t ray_b = mix(0x0c0824u, accent, 20);
        const double spin = double(t) / 22000.0 * 6.2831853;
        const int cx = kW / 2, cy = 72;
        for (int y = 0; y < kFloorY + 12; ++y)
            for (int x = 0; x < kW; ++x) {
                const double a = std::atan2(double(y - cy), double(x - cx)) + spin;
                const int ray = int(std::floor((a + 3.1415927) / (6.2831853 / 24.0))) & 1;
                const int d = int(std::hypot(double(x - cx), double(y - cy)));
                put(x, y, mix(ray ? ray_a : ray_b, 0x060410u, std::min(256, d * 2)));
            }
        const int scroll = int(t / 60) % 16;
        for (int y = kFloorY + 12; y < kH; ++y)
            for (int x = 0; x < kW; ++x) {
                const int ty = (y - kFloorY - 12 + scroll) / 8, tx = (x + (y - kFloorY) / 2) / 16;
                const bool grout = (y - kFloorY - 12 + scroll) % 8 == 0 || (x + (y - kFloorY) / 2) % 16 == 0;
                const std::uint32_t tile = (tx + ty) & 1 ? 0x1d4454u : 0x143240u;
                put(x, y, grout ? 0x09171eu : mix(tile, 0x04070au, (kH - y) * 3));
            }
        rect(0, kFloorY + 11, kW, kFloorY + 13, 0xffd24eu);

        // Chasing marquee bulbs around the perimeter
        const int chase = int(t / 90);
        int i = 0;
        auto bulb = [&](int x, int y) {
            const bool on = (i++ + chase) % 4 == 0;
            const std::uint32_t c = on ? 0xfffadcu : 0xc86e1eu;
            rect(x, y, x + 2, y + 2, c);
            if (on) { blend(x - 1, y, 0xffe6a0u, 110); blend(x + 2, y, 0xffe6a0u, 110); }
        };
        rect(0, 0, kW, 4, 0x7f1a1cu); rect(0, kH - 4, kW, kH, 0x7f1a1cu);
        rect(0, 0, 4, kH, 0x7f1a1cu); rect(kW - 4, 0, kW, kH, 0x7f1a1cu);
        for (int x = 2; x < kW - 2; x += 6) bulb(x, 1);
        for (int y = 7; y < kH - 2; y += 6) bulb(kW - 3, y);
        for (int x = kW - 6; x > 1; x -= 6) bulb(x, kH - 3);
        for (int y = kH - 8; y > 2; y -= 6) bulb(1, y);
    }

    // Center 100-character skin wall (reuses CharacterSelect alphabetical layout)
    void roster(const gsp::Machine& m, const std::array<PcSettings::CompanionSlot, 2>& slots,
                const std::array<int, 2>& human_chr, unsigned long long t, unsigned long long ms) {
        const auto& order = CharacterSelect::roster_order();
        const int n = int(order.size());
        const int p_last = active_slot_ & 1;
        const std::uint32_t scol = gsp::companion_slot_color(p_last);

        rect(kPanelX0, kPanelY0, kPanelX1, kPanelY1, 0xffd24eu);
        rect(kPanelX0 + 1, kPanelY0 + 1, kPanelX1 - 1, kPanelY1 - 1, 0x301808u);
        const std::uint32_t glass_top = mix(0x160c28u, scol, 36);
        for (int y = kPanelY0 + 2; y < kPanelY1 - 2; ++y)
            for (int x = kPanelX0 + 2; x < kPanelX1 - 2; ++x)
                put(x, y, mix(glass_top, 0x06030cu, (y - kPanelY0 - 2) * 256 / (kPanelY1 - kPanelY0 - 4)));

        // Gold divider above the friendly Leaderboard / Local Co-op notice bar
        rect(kPanelX0 + 2, 146, kPanelX1 - 2, 147, 0xffd24eu);

        const int f = character::find_frame(2, 6, 0);
        const bool has_rand = n < kCols * kRows;
        const int cur[2] = {
            std::clamp(slots[0].character, 0, character::kCount - 1),
            std::clamp(slots[1].character, 0, character::kCount - 1)
        };

        for (int slot = 0; slot < kCols * kRows; ++slot) {
            const int col = slot % kCols, row = slot / kCols;
            const int x = kGridX + col * kPitch, y = kGridY + row * kPitch;
            if (slot > n || (slot == n && !has_rand)) {
                rect(x, y, x + kCell, y + kCell, 0x0a0614u);
                continue;
            }
            if (slot == n) {
                const bool pulse = ((t / 260) & 1) != 0;
                const std::uint32_t top = pulse ? 0x7630a8u : 0x421c68u;
                for (int yy = 0; yy < kCell; ++yy) rect(x, y + yy, x + kCell, y + yy + 1, mix(top, 0x0c0618u, yy * 195 / kCell));
                static constexpr const char* kQ[7] = {".XXX.", "X...X", "...XX", "..XX.", "..X..", ".....", "..X.."};
                const int qx = x + (kCell - 5) / 2, qy = y + (kCell - 7) / 2;
                for (int j = 0; j < 7; ++j)
                    for (int i = 0; i < 5; ++i)
                        if (kQ[j][i] == 'X') put(qx + i, qy + j, pulse ? 0xfff498u : 0xffd24eu);
                continue;
            }
            const int cid = order[std::size_t(slot)];
            const bool c1 = slots[0].enabled && cur[0] == cid;
            const bool c2 = slots[1].enabled && cur[1] == cid;
            const std::uint32_t sig = CharacterSelect::signature_colour(cid);
            const std::uint32_t top = (c1 && c2) ? 0x48e8c0u
                                    : c1 ? mix(gsp::companion_slot_color(0), sig, 70)
                                    : c2 ? mix(gsp::companion_slot_color(1), sig, 70)
                                    : mix(0x261a44u, sig, 50);
            const std::uint32_t bot = mix(0x0c0718u, sig, 18);
            for (int yy = 0; yy < kCell; ++yy) rect(x, y + yy, x + kCell, y + yy + 1, mix(top, bot, yy * 200 / kCell));
            rect(x, y, x + kCell, y + 1, mix(top, 0xffffffu, 40));

            const auto pal = character::palette(m, c2 && !c1 ? 1 : 0, cid, 0);
            chip_canvas_.assign(std::size_t(kCell) * kCell, kClear);
            if (f >= 0) character::draw_frame(m, cid, pal, f, chip_canvas_, kCell, kCell, kCell / 2 + 2, -27, 1, false);
            for (int yy = 0; yy < kCell; ++yy)
                for (int xx = 0; xx < kCell; ++xx) {
                    const auto v = chip_canvas_[std::size_t(yy) * kCell + xx];
                    if (v != kClear) put(x + xx, y + yy, v);
                }

            // Corner pips showing equipped companions (or player characters)
            if (c1 || c2) {
                rect(x + kCell - 4, y + kCell - 4, x + kCell, y + kCell, gsp::companion_slot_color(c1 ? 0 : 1));
            } else if (human_chr[0] == cid || human_chr[1] == cid) {
                rect(x, y + kCell - 3, x + 3, y + kCell, human_chr[0] == cid ? 0xff3848u : 0x3c78ffu);
            }

            for (int pl = 0; pl < 2; ++pl) {
                const bool visible = (pl == (active_slot_ & 1)) || slots[std::size_t(pl)].enabled;
                if (!visible || on_random_[std::size_t(pl)] || cur[pl] != cid) continue;
                const auto at = swap_ms_[std::size_t(pl)];
                if (at && ms >= at && ms - at < 160)
                    for (int yy = 0; yy < kCell; ++yy)
                        for (int xx = 0; xx < kCell; ++xx)
                            blend(x + xx, y + yy, 0xffffffu, int(150 - (ms - at) * 150 / 160));
            }
        }

        // Draw inactive equipped slot outline first, then P1's active slot cursor on top.
        const bool flash = ((t / 180) & 1) != 0;
        const int order_pl[2] = { (active_slot_ ^ 1) & 1, active_slot_ & 1 };
        for (int idx = 0; idx < 2; ++idx) {
            const int pl = order_pl[idx];
            const bool is_active = (pl == (active_slot_ & 1));
            if (!is_active && !slots[std::size_t(pl)].enabled) continue;
            const int cur_slot = (is_active && on_random_[std::size_t(pl)] && has_rand) ? n : CharacterSelect::slot_of(cur[pl]);
            if (cur_slot < 0) continue;
            const int x = kGridX + (cur_slot % kCols) * kPitch, y = kGridY + (cur_slot / kCols) * kPitch;
            const std::uint32_t base = pl ? 0x5cff7au : 0x38e0ffu;
            const std::uint32_t col = is_active ? (flash ? 0xffffffu : base) : mix(base, 0x202030u, 96);
            const int pad = 1;
            rect(x - pad, y - pad, x + kCell + pad, y - pad + 2, col);
            rect(x - pad, y - pad, x - pad + 2, y + kCell + pad, col);
            rect(x - pad, y + kCell + pad - 2, x + kCell + pad, y + kCell + pad, col);
            rect(x + kCell + pad - 2, y - pad, x + kCell + pad, y + kCell + pad, col);

            const int tx = pl ? x + kCell - 8 : x - 1, ty = y + kCell - 6;
            rect(tx, ty, tx + 9, ty + 7, is_active ? (pl ? 0x1c8038u : 0x187098u) : 0x2a2440u);
            glyphs(tx + 1, ty + 1, pl, 0xffffffu);
        }
    }

    // Left (Guard 1) & Right (Guard 2) companion podiums
    void podium(const gsp::Machine& m, int p, const PcSettings::CompanionSlot& sl,
                unsigned long long t, unsigned long long ms) {
        const int px = podium_x(p);
        const int bay_x0 = p ? kPanelX1 + 1 : 4;
        const int bay_x1 = p ? kW - 4 : kPanelX0 - 1;
        const bool is_active = (p == (active_slot_ & 1));
        const bool show_char = sl.enabled || (is_active && browsing_[std::size_t(p)]);
        const int c = std::clamp(sl.character, 0, character::kCount - 1);
        const auto& wspec = gsp::companion_weapon(c);
        const std::uint32_t scol = gsp::companion_slot_color(p);
        const std::uint32_t team = p ? 0x2a64e6u : 0xe62a2au;
        const std::uint32_t sig = CharacterSelect::signature_colour(c);

        // Backlight pillar
        if (show_char) {
            for (int y = 26; y < kFloorY + 6; ++y)
                for (int dx = -18; dx <= 18; ++dx) {
                    const int a = std::max(0, (18 - std::abs(dx)) * (sl.enabled ? 42 : 24) / 18);
                    blend(px + dx, y, sl.enabled ? wspec.tint : scol, a);
                }
        }

        // Turntable disc
        for (int y = -5; y <= 5; ++y)
            for (int x = -22; x <= 22; ++x) {
                const double e = double(x * x) / (22.0 * 22.0) + double(y * y) / (5.0 * 5.0);
                if (e > 1.0) continue;
                const std::uint32_t rim = sl.enabled ? (locked_[std::size_t(p)] ? 0x58ff90u : scol)
                                                     : (show_char ? 0xffd24eu : 0x3a3052u);
                const std::uint32_t fill_c = show_char ? mix(team, sig, 64) : 0x161224u;
                put(px + x, kFloorY + 2 + y, e > 0.72 ? rim : mix(fill_c, 0x0a0612u, std::clamp((y + 5) * 20, 0, 200)));
            }

        if (!show_char) return;

        // 2x character sprite holding their exact Signature Weapon block (`wspec.torso_block`)
        static constexpr int kDir[8] = {6, 8, 9, 10, 12, 10, 9, 8};
        static constexpr bool kMirror[8] = {false, false, false, false, false, true, true, true};
        const unsigned long long since = swap_ms_[std::size_t(p)] && ms >= swap_ms_[std::size_t(p)]
                                             ? ms - swap_ms_[std::size_t(p)] : t;
        const unsigned long long beat = since % 7600;
        const int facing = beat < 3200 ? 0 : int((beat - 3200) / 550) % 8;
        const int dir = kDir[facing];
        const int steps = std::max(1, character::run_steps(dir));
        const int step = int(since / 75) % steps;
        const auto pal = character::palette(m, p, c, c == 0 ? sl.outfit : 0);
        const int stance = character::find_frame(1, dir, 0);
        const int legs = facing == 0 && stance >= 0 ? stance : character::find_frame(0, dir, 0, step);
        const int wblock = std::clamp(int(wspec.torso_block), 0, character::kWeaponBlocks - 1);
        const int tsteps = std::max(1, character::torso_steps(dir, wblock));
        const bool firing = tsteps > 1 &&
            ((beat >= 1100 && beat < 2200) || (beat >= 3200 && ((beat / 700) & 1) != 0));
        const int torso = character::find_frame(2, dir, wblock, firing ? int(since / 110) % tsteps : 0);
        const int X = px / 2, Y = (kFloorY + 1) / 2 - character::foot_row(m, dir);
        const bool mirror = kMirror[facing];
        layer_.assign(std::size_t(kW) * kH, kClear);
        if (legs >= 0) character::draw_frame(m, c, pal, legs, layer_, kW, kH, X, Y, 2, mirror, false);
        if (torso >= 0) character::draw_frame(m, c, pal, torso, layer_, kW, kH, X, Y, 2, mirror);
        const std::uint32_t outline_c = sl.enabled ? mix(0xfff4c8u, wspec.tint, 90) : 0x7080a0u;
        for (int y = 26; y < kFloorY + 10; ++y)
            for (int x = std::max(bay_x0, 1); x < std::min(bay_x1, kW - 1); ++x) {
                const std::size_t i = std::size_t(y) * kW + std::size_t(x);
                if (layer_[i] != kClear) continue;
                if (layer_[i - 1] != kClear || layer_[i + 1] != kClear || layer_[i - kW] != kClear || layer_[i + kW] != kClear)
                    blend(x, y, outline_c, sl.enabled ? 155 : 95);
            }
        for (int y = 26; y < kFloorY + 10; ++y)
            for (int x = bay_x0; x < bay_x1; ++x) {
                const std::size_t i = std::size_t(y) * kW + std::size_t(x);
                if (layer_[i] != kClear)
                    canvas_[i] = sl.enabled ? layer_[i] : mix(layer_[i], 0x161224u, 75);
            }
    }

    void text_layer(HDC dc, const ArcadeMenuFont* font, int k, int ox, int oy,
                    const std::array<PcSettings::CompanionSlot, 2>& slots, bool enhanced,
                    unsigned long long t, unsigned long long ms) {
        auto R = [&](int x0, int y0, int x1, int y1) { return RECT{ox + x0 * k, oy + y0 * k, ox + x1 * k, oy + y1 * k}; };
        auto fill = [&](RECT r, COLORREF c) { SetDCBrushColor(dc, c); FillRect(dc, &r, static_cast<HBRUSH>(GetStockObject(DC_BRUSH))); };
        auto text = [&](RECT r, const std::string& s, bool large, COLORREF ink, COLORREF paper, UINT align = DT_CENTER) {
            if (font) { font->draw(dc, r, s, large, ink, paper, align); return; }
            SetBkMode(dc, TRANSPARENT); SetTextColor(dc, ink);
            DrawTextA(dc, s.c_str(), int(s.size()), &r, align | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
        };

        const COLORREF red = RGB(127, 26, 28), gold = RGB(255, 212, 78), dark = RGB(12, 8, 22), white = RGB(240, 240, 232);
        const COLORREF green = RGB(24, 118, 56), dim_bg = RGB(22, 18, 34), hint = RGB(150, 210, 215);
        const COLORREF team_of[2] = {RGB(210, 42, 46), RGB(42, 100, 220)};
        const bool flash = ((t / 200) & 1) != 0;

        int on_count = 0;
        for (const auto& s : slots) if (s.enabled) ++on_count;

        // Top marquee title aligned with the centre roster panel
        fill(R(kPanelX0, 5, kPanelX1, 19), gold);
        RECT tb = R(kPanelX0 + 2, 6, kPanelX1 - 2, 18);
        fill(tb, red);
        const std::string title = "* BODYGUARD COMPANIONS (" + std::to_string(on_count) + "/2) *";
        text(R(kPanelX0 + 4, 7, kPanelX1 - 4, 17), title, true, gold, red);

        // Left (Guard 1) and Right (Guard 2) Companion Bays
        for (int p = 0; p < 2; ++p) {
            const int cx = podium_x(p);
            const int bx0 = p ? kPanelX1 + 2 : 5;
            const int bx1 = p ? kW - 5 : kPanelX0 - 2;
            const auto& sl = slots[std::size_t(p)];
            const bool active = (p == (active_slot_ & 1));
            const bool show_char = sl.enabled || (active && browsing_[std::size_t(p)]);
            const COLORREF scol = to_colorref(gsp::companion_slot_color(p));
            const COLORREF team = team_of[p];
            const COLORREF hdr_bg = active ? (sl.enabled ? green : team) : (sl.enabled ? RGB(20, 74, 42) : RGB(32, 26, 48));

            // Companion slot header plate
            fill(R(bx0, 7, bx1, 18), active ? (flash ? white : gold) : (sl.enabled ? scol : RGB(60, 48, 76)));
            fill(R(bx0 + 1, 8, bx1 - 1, 17), hdr_bg);
            std::string hlabel = p ? "GUARD 2" : "GUARD 1";
            if (sl.enabled) hlabel = p ? "GUARD 2 OK" : "GUARD 1 OK";
            text(R(bx0 + 2, 9, bx1 - 2, 16), hlabel, false, (sl.enabled || active) ? white : RGB(145, 140, 165), hdr_bg);

            if (!show_char) {
                // Clean NONE state on empty pedestal
                fill(R(bx0, 52, bx1, 74), active ? gold : RGB(50, 40, 70));
                fill(R(bx0 + 1, 53, bx1 - 1, 73), dark);
                text(R(bx0 + 2, 55, bx1 - 2, 63), "NONE", false, RGB(150, 145, 170), dark);
                text(R(bx0 + 2, 64, bx1 - 2, 72), active ? "MOVE TO PICK" : "{LB}{RB} EDIT", false, active ? hint : RGB(115, 155, 170), dark);

                fill(R(bx0, kFloorY + 10, bx1, kFloorY + 38), active ? scol : RGB(44, 36, 62));
                fill(R(bx0 + 1, kFloorY + 11, bx1 - 1, kFloorY + 37), dim_bg);
                text(R(bx0 + 2, kFloorY + 13, bx1 - 2, kFloorY + 21), "NO BODYGUARD", false, RGB(140, 136, 158), dim_bg);
                text(R(bx0 + 2, kFloorY + 23, bx1 - 2, kFloorY + 34),
                     active ? "{A} ADD  {Y:R} RAND" : "{LB}{RB} SWITCH",
                     false, active ? hint : RGB(120, 150, 190), dim_bg);
                continue;
            }

            const int cid = std::clamp(sl.character, 0, character::kCount - 1);
            const auto& wspec = gsp::companion_weapon(cid);
            const COLORREF wcol = to_colorref(wspec.tint);

            // Character name plate
            fill(R(bx0, kFloorY + 9, bx1, kFloorY + 20), sl.enabled ? gold : scol);
            fill(R(bx0 + 1, kFloorY + 10, bx1 - 1, kFloorY + 19), sl.enabled ? red : dim_bg);
            text(R(bx0 + 2, kFloorY + 11, bx1 - 2, kFloorY + 18),
                 (active && on_random_[std::size_t(p)]) ? "RANDOM (?)" : character::name(cid),
                 false, sl.enabled ? gold : white, sl.enabled ? red : dim_bg);

            // Signature weapon card
            fill(R(bx0, kFloorY + 22, bx1, kFloorY + 47), wcol);
            fill(R(bx0 + 1, kFloorY + 23, bx1 - 1, kFloorY + 46), dark);
            text(R(bx0 + 2, kFloorY + 24, bx1 - 2, kFloorY + 30), "WEAPON", false, RGB(150, 175, 190), dark);
            text(R(bx0 + 2, kFloorY + 31, bx1 - 2, kFloorY + 39), wspec.name, false, wcol, dark);
            text(R(bx0 + 2, kFloorY + 39, bx1 - 2, kFloorY + 45), wspec.blurb, false, white, dark);

            // Action prompt card
            const bool pop = swap_ms_[std::size_t(p)] && ms >= swap_ms_[std::size_t(p)] && (ms - swap_ms_[std::size_t(p)]) < 180;
            fill(R(bx0, kFloorY + 49, bx1, kFloorY + 74), pop ? RGB(255, 255, 255) : (active ? (sl.enabled ? scol : gold) : RGB(60, 52, 82)));
            fill(R(bx0 + 1, kFloorY + 50, bx1 - 1, kFloorY + 73), dim_bg);
            if (!active) {
                text(R(bx0 + 2, kFloorY + 52, bx1 - 2, kFloorY + 61),
                     sl.enabled ? "READY!" : "EMPTY",
                     false, sl.enabled ? RGB(120, 244, 156) : RGB(150, 145, 170), dim_bg);
                text(R(bx0 + 2, kFloorY + 62, bx1 - 2, kFloorY + 71), "{LB}{RB} EDIT", false, hint, dim_bg);
            } else if (!sl.enabled) {
                text(R(bx0 + 2, kFloorY + 52, bx1 - 2, kFloorY + 61), "{A} EQUIP", false, flash ? white : gold, dim_bg);
                text(R(bx0 + 2, kFloorY + 62, bx1 - 2, kFloorY + 71), "{Y:R} RANDOM", false, hint, dim_bg);
            } else {
                text(R(bx0 + 2, kFloorY + 52, bx1 - 2, kFloorY + 61),
                     locked_[std::size_t(p)] ? "LOCKED IN!" : (p == 0 ? "{A} NEXT SLOT" : "{A} CONFIRM"),
                     false, RGB(120, 244, 156), dim_bg);
                text(R(bx0 + 2, kFloorY + 62, bx1 - 2, kFloorY + 71), "{X:DEL} NONE", false, RGB(255, 130, 130), dim_bg);
            }
            (void)cx;
        }

        // Centre bottom notice bar: what companions cost and where they play
        {
            const COLORREF bar_bg = enhanced ? RGB(16, 26, 44) : RGB(68, 36, 14);
            fill(R(kPanelX0 + 2, 147, kPanelX1 - 2, kPanelY1 - 2), bar_bg);
            if (!enhanced) {
                text(R(kPanelX0 + 4, 148, kPanelX1 - 4, 156),
                     "SWITCH GAME MODE TO WIDESCREEN 16:9 TO DEPLOY COMPANIONS", false, gold, bar_bg);
                text(R(kPanelX0 + 4, 156, kPanelX1 - 4, 164),
                     "UP TO 2 AI BODYGUARDS - SOLO, 2P CO-OP AND ONLINE", false, RGB(220, 210, 185), bar_bg);
            } else {
                text(R(kPanelX0 + 4, 148, kPanelX1 - 4, 156),
                     "P1 PICKS UP TO 2 BODYGUARDS (+15% ENEMIES EACH)", false, gold, bar_bg);
                text(R(kPanelX0 + 4, 156, kPanelX1 - 4, 164),
                     "SOLO, CO-OP AND ONLINE - RANKS ON THE COMPANIONS BOARD", false, RGB(145, 236, 180), bar_bg);
            }
        }

        // Bottom controls bar
        fill(R(6, kH - 13, 314, kH - 5), dark);
        text(R(8, kH - 12, 232, kH - 6),
             "{DPAD} PICK  {A} EQUIP  {LB}{RB} SLOT  {X:DEL} NONE  {Y:R} RAND",
             false, hint, dark, DT_LEFT);
        fill(R(236, kH - 13, 314, kH - 5), flash ? gold : RGB(190, 150, 60));
        fill(R(237, kH - 12, 313, kH - 6), red);
        text(R(238, kH - 12, 312, kH - 6), "{B} DONE", false, white, red);
    }

    bool open_ = false;
    int active_slot_ = 0;
    std::array<bool, 2> browsing_{false, false};
    std::array<bool, 2> locked_{false, false};
    std::array<bool, 2> on_random_{false, false};
    unsigned long long opened_ = 0;
    std::array<unsigned long long, 2> swap_ms_{};
    std::uint64_t rng_ = 0x7a1c0b3e5d94f211ull;
};

} // namespace stv::host
