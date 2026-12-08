#pragma once
// PLAY setup > companions: P1 picks up to 4 smart AI Bodyguards for Widescreen single-player,
// local 2P co-op and the rooms P1 hosts.
// One 320x180 stage in the Smash TV broadcast-studio style:
//   - The whole roster frames the screen as a ring of portrait chips (two rows top and bottom,
//     one column each side); the cursor walks it in all four directions.
//   - Centre stage: four guard cards side by side, each with its bodyguard, their Signature
//     Weapon and their catchphrases. One card is the active slot (LB / RB).
// Confirm puts the character under the cursor into the active slot, Remove empties it, Random
// fills it; Done asks before the game starts.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include "stv/gsp/companions.hpp"
#include "stv/gsp/companion_weapons.hpp"
#include "stv/host/arcade_menu_win.hpp"
#include "stv/host/character_calls.hpp"
#include "stv/host/character_select_win.hpp"
#include "stv/host/characters.hpp"
#include "stv/host/outfits.hpp"
#include "stv/host/pc_settings.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <vector>

namespace stv::host {

class CompanionsSelect {
public:
    static constexpr int kW = 320, kH = 180;
    // Roster ring: a 21x12 grid of chips with the middle left open for the stage.
    static constexpr int kCols = 21, kRows = 12, kCell = 14, kPitch = 15;
    static constexpr int kGridX = 3, kGridY = 0;
    // The open stage inside the ring.
    static constexpr int kInX0 = 19, kInX1 = 301, kInY0 = 31, kInY1 = 149;
    static constexpr int kMidX = 160, kMidY = 88;
    // The four guard cards.
    static constexpr int kCardW = 64, kCardPitch = 69, kCardX = 25, kCardY0 = 45, kCardY1 = 140;
    static constexpr int kHeadH = 9, kFloor = 100, kPlateY = 105, kPhraseY = 121;

    static constexpr int kSlots = gsp::kMaxMenuCompanions;   // four bodyguards
    using Slots = std::array<PcSettings::CompanionSlot, std::size_t(kSlots)>;

    enum class Action {
        Up, Down, Left, Right, Home, End, Confirm, Remove, Random, SwitchSlot, PrevSlot, Done, Back
    };

    void open(const Slots& slots) {
        open_ = true;
        accepted_ = false;
        confirm_ = false;
        opened_ = 0;
        slot_ms_ = 0;
        pop_ms_ = {};
        slot_ = 0;
        for (int i = 0; i < kSlots; ++i)
            if (!slots[std::size_t(i)].enabled) { slot_ = i; break; }
        cursor_ = std::clamp(int(slots[std::size_t(slot_)].character), 0, character::kCount - 1);
    }
    void close() { open_ = false; }
    bool is_open() const { return open_; }
    // How the page was left: true = the squad was accepted at the start prompt, false = backed out.
    bool accepted() const { return accepted_; }
    bool confirming() const { return confirm_; }
    int slot() const { return slot_; }

    // P1 alone drives the page. Returns true when the squad changed (the caller saves it).
    bool input(Action act, Slots& slots, unsigned long long ms) {
        const unsigned long long now = ms ? ms : 1;
        if (confirm_) {   // READY TO START?
            switch (act) {
            case Action::Left: case Action::Right: case Action::Up: case Action::Down:
                confirm_choice_ ^= 1; break;
            case Action::Confirm:
                if (confirm_choice_ == 0) { open_ = false; accepted_ = true; }
                confirm_ = false;
                break;
            case Action::Done: open_ = false; accepted_ = true; confirm_ = false; break;
            case Action::Back: confirm_ = false; break;
            default: break;
            }
            return false;
        }
        if (act == Action::Back) { open_ = false; accepted_ = false; return false; }
        if (act == Action::Done) { confirm_ = true; confirm_choice_ = 0; return false; }
        const auto& order = CharacterSelect::roster_order();
        const int n = ring_count();
        bool changed = false;

        auto focus = [&](int c) { cursor_ = std::clamp(c, 0, character::kCount - 1); };
        auto to_slot = [&](int s) {
            slot_ = ((s % kSlots) + kSlots) % kSlots;
            slot_ms_ = now;
        };
        // Put c in the active slot. A character already guarding another slot trades places.
        auto assign = [&](int c) {
            auto& mine = slots[std::size_t(slot_)];
            const int other = slot_of_char(slots, c);
            if (other == slot_) return;
            if (other >= 0) {
                std::swap(mine, slots[std::size_t(other)]);
                pop_ms_[std::size_t(other)] = now;
            } else {
                mine.enabled = true;
                mine.character = c;
                mine.style = 0;
            }
            pop_ms_[std::size_t(slot_)] = now;
            changed = true;
        };
        auto move = [&](int dx, int dy) {
            const int at = CharacterSelect::slot_of(cursor_);
            const int to = step_ring(at, dx, dy, n);
            if (to >= 0 && to < n) focus(order[std::size_t(to)]);
        };
        auto switch_slot = [&](int dir) {   // the cursor follows to that slot's guard
            to_slot(slot_ + dir);
            const auto& sl = slots[std::size_t(slot_)];
            if (sl.enabled) focus(sl.character);
        };

        switch (act) {
        case Action::Left:  move(-1,  0); break;
        case Action::Right: move( 1,  0); break;
        case Action::Up:    move( 0, -1); break;
        case Action::Down:  move( 0,  1); break;
        case Action::Home:  if (n > 0) focus(order.front()); break;
        case Action::End:   if (n > 0) focus(order[std::size_t(n - 1)]); break;
        case Action::SwitchSlot: switch_slot(1); break;
        case Action::PrevSlot:   switch_slot(-1); break;
        case Action::Confirm: {
            assign(cursor_);
            for (int i = 1; i < kSlots; ++i) {   // on to the next free slot
                const int s = (slot_ + i) % kSlots;
                if (!slots[std::size_t(s)].enabled) { to_slot(s); break; }
            }
            break;
        }
        case Action::Remove:
            if (slots[std::size_t(slot_)].enabled) { slots[std::size_t(slot_)].enabled = false; changed = true; }
            break;
        case Action::Random: {   // someone new, not already in the squad; the slot stays active to re-roll
            if (character::kCount <= kSlots) break;
            int pick = -1;
            for (int tries = 0; tries < 64; ++tries) {
                rng_ ^= now + 0x9e3779b97f4a7c15ull;
                rng_ ^= rng_ << 13; rng_ ^= rng_ >> 7; rng_ ^= rng_ << 17;
                const int c = int(rng_ % std::uint64_t(character::kCount));
                if (slot_of_char(slots, c) < 0) { pick = c; break; }
            }
            if (pick < 0) break;
            slots[std::size_t(slot_)].enabled = false;
            focus(pick);
            assign(pick);
            break;
        }
        case Action::Done:
        case Action::Back:
            break;
        }
        return changed;
    }

    void draw(HDC dc, int cw, int ch, const ArcadeMenuFont* font, const gsp::Machine& m,
              const Slots& slots,
              const std::array<int, 2>& /*human_chr*/, bool enhanced, unsigned long long ms) {
        if (!open_ || cw < 320 || ch < 180) return;
        if (!opened_) opened_ = ms ? ms : 1;
        const unsigned long long t = ms >= opened_ ? ms - opened_ : 0;
        const int k = std::max(1, std::min(cw / kW, ch / kH));
        const int ox = (cw - kW * k) / 2, oy = (ch - kH * k) / 2;

        canvas_.assign(std::size_t(kW) * kH, 0);
        backdrop(t);
        ring(m, slots, t);
        strip();
        for (int i = 0; i < kSlots; ++i) card(m, i, slots[std::size_t(i)], t, ms);
        rect(kInX0 + 1, 142, 236, 149, kDark);   // controls line
        {
            const bool flash = ((t / 200) & 1) != 0;
            rect(239, 142, kInX1 - 1, 149, flash ? 0xffd44eu : 0xbe963cu);
            rect(240, 143, kInX1 - 2, 148, kRed);
        }
        if (confirm_) {
            for (auto& px : canvas_) px = mix(px, kDimTo, kDimAmt);
            prompt_panel(t);
        }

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

    // The character under the cursor and the lines a guard speaks (tests / previews).
    int cursor() const { return cursor_; }
    static std::vector<const char*> phrases(int c) {
        std::vector<const char*> v{character::tagline(c)};
        if (const auto* cc = character::calls(c)) {
            using K = character::CallKind;
            for (const K kind : {K::Taunt, K::Big, K::Kill})
                for (const char* line : cc->say[std::size_t(kind)])
                    if (line) v.push_back(line);
        }
        return v;
    }

private:
    std::vector<std::uint32_t> canvas_, chip_canvas_, layer_;
    static constexpr std::uint32_t kClear = 0xff00ff01u;
    static constexpr unsigned long long kPhraseMs = 3200;
    static constexpr std::uint32_t kDark = 0x0c0816u, kRed = 0x7f1a1cu, kPanel = 0x110921u;
    static constexpr std::uint32_t kDimTo = 0x04020au;   // the page behind the start prompt
    static constexpr int kDimAmt = 176;

    struct Cell { int x, y; };
    // Ring cells in reading order, so the alphabetical roster reads left to right, top to bottom.
    // A roster above 100 spills into a second column each side.
    static const std::vector<Cell>& cells() {
        static const std::vector<Cell> v = [] {
            std::vector<Cell> out;
            auto at = [&](int col, int row) { out.push_back({kGridX + col * kPitch, kGridY + row * kPitch}); };
            for (int row = 0; row < kRows; ++row)
                for (int col = 0; col < kCols; ++col)
                    if (row < 2 || row >= kRows - 2 || col == 0 || col == kCols - 1) at(col, row);
            for (int row = 2; row < kRows - 2; ++row) { at(1, row); at(kCols - 2, row); }
            return out;
        }();
        return v;
    }
    static int ring_count() {
        return std::min(int(CharacterSelect::roster_order().size()), int(cells().size()));
    }
    // The nearest chip straight along (dx,dy); off the edge, or across the open stage, it carries
    // on to the far side.
    static int step_ring(int cur, int dx, int dy, int n) {
        const auto& cs = cells();
        if (n <= 0) return -1;
        if (cur < 0 || cur >= n) return 0;
        for (int pass = 0; pass < 2; ++pass) {
            int best = -1;
            long best_score = 0;
            for (int j = 0; j < n; ++j) {
                if (j == cur) continue;
                const int ax = cs[std::size_t(j)].x - cs[std::size_t(cur)].x;
                const int ay = cs[std::size_t(j)].y - cs[std::size_t(cur)].y;
                const int prim = ax * dx + ay * dy, sec = std::abs(ax * dy) + std::abs(ay * dx);
                if (pass == 0 ? prim <= 0 : prim >= 0) continue;
                const long score = (sec ? 100000L + sec * 8L : 0L) + prim;
                if (best < 0 || score < best_score) { best = j; best_score = score; }
            }
            if (best >= 0) return best;
        }
        return cur;
    }
    static int slot_of_char(const Slots& slots, int c) {
        for (int i = 0; i < kSlots; ++i)
            if (slots[std::size_t(i)].enabled && slots[std::size_t(i)].character == c) return i;
        return -1;
    }
    static int count(const Slots& slots) {
        int n = 0;
        for (const auto& s : slots) if (s.enabled) ++n;
        return n;
    }
    static int card_x(int slot) { return kCardX + (slot & 3) * kCardPitch; }
    static int card_mid(int slot) { return card_x(slot) + kCardW / 2; }
    static std::uint32_t head_paper(int slot, bool active) {
        return mix(gsp::companion_slot_color(slot), 0x0a0612u, active ? 70 : 205);
    }
    // How long this guard has been speaking; the cards are staggered so they do not all turn at once.
    unsigned long long spoken(int slot, unsigned long long t, unsigned long long ms) const {
        const auto at = pop_ms_[std::size_t(slot)];
        return at && ms >= at ? ms - at : t + std::uint64_t(slot) * 800;
    }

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
    void digit(int x, int y, int slot, std::uint32_t ink) {   // guard number 1-4, 3x5
        static constexpr const char* kDigit[4][5] = {
            {".X.", "XX.", ".X.", ".X.", "XXX"}, {"XXX", "..X", "XXX", "X..", "XXX"},
            {"XXX", "..X", ".XX", "..X", "XXX"}, {"X.X", "X.X", "XXX", "..X", "..X"}};
        for (int j = 0; j < 5; ++j)
            for (int i = 0; i < 3; ++i)
                if (kDigit[slot & 3][j][i] == 'X') put(x + i, y + j, ink);
    }
    void disc(int cx, int cy, int rx, int ry, std::uint32_t rim, std::uint32_t fill_c) {
        for (int y = -ry; y <= ry; ++y)
            for (int x = -rx; x <= rx; ++x) {
                const double e = double(x * x) / double(rx * rx) + double(y * y) / double(ry * ry);
                if (e > 1.0) continue;
                put(cx + x, cy + y, e > 0.72 ? rim : mix(fill_c, 0x0a0612u, std::clamp((y + ry) * 100 / ry, 0, 200)));
            }
    }

    // Slow studio light rays in the cursor character's colour, falling off to black at the ring.
    void backdrop(unsigned long long t) {
        const std::uint32_t sig = CharacterSelect::signature_colour(cursor_);
        const std::uint32_t ray_a = mix(0x161238u, sig, 60), ray_b = mix(0x0c0824u, sig, 24);
        const double spin = double(t) / 26000.0 * 6.2831853;
        const int cx = kMidX, cy = kMidY;
        for (int y = 0; y < kH; ++y)
            for (int x = 0; x < kW; ++x) {
                const double a = std::atan2(double(y - cy), double(x - cx)) + spin;
                const int ray = int(std::floor((a + 3.1415927) / (6.2831853 / 20.0))) & 1;
                const int d = int(std::hypot(double(x - cx), double(y - cy) * 1.6));
                put(x, y, mix(ray ? ray_a : ray_b, 0x05030cu, std::min(256, d * 2)));
            }
    }

    // The roster ring: every character as a portrait chip around the edge of the screen.
    void ring(const gsp::Machine& m, const Slots& slots, unsigned long long t) {
        const auto& order = CharacterSelect::roster_order();
        const auto& cs = cells();
        const int n = ring_count();
        const int f = character::find_frame(2, 6, 0);
        const int at = CharacterSelect::slot_of(cursor_);

        for (int i = 0; i < n; ++i) {
            const int x = cs[std::size_t(i)].x, y = cs[std::size_t(i)].y;
            if (t < std::uint64_t(i) * 4) {   // the ring deals in around the screen
                rect(x, y, x + kCell, y + kCell, 0x0a0614u);
                continue;
            }
            const int cid = order[std::size_t(i)];
            const int owner = slot_of_char(slots, cid);
            const bool lit = owner >= 0 || i == at;
            const std::uint32_t sig = CharacterSelect::signature_colour(cid);
            const std::uint32_t top = owner >= 0 ? mix(gsp::companion_slot_color(owner), sig, 70) : mix(0x261a44u, sig, 50);
            const std::uint32_t bot = mix(0x0c0718u, sig, 18);
            for (int yy = 0; yy < kCell; ++yy) rect(x, y + yy, x + kCell, y + yy + 1, mix(top, bot, yy * 200 / kCell));

            const auto pal = character::palette(m, 0, cid, 0);
            chip_canvas_.assign(std::size_t(kCell) * kCell, kClear);
            if (f >= 0) character::draw_frame(m, cid, pal, f, chip_canvas_, kCell, kCell, kCell / 2 + 2, -27, 1, false);
            for (int yy = 0; yy < kCell; ++yy)
                for (int xx = 0; xx < kCell; ++xx) {
                    const auto v = chip_canvas_[std::size_t(yy) * kCell + xx];
                    if (v != kClear) put(x + xx, y + yy, v);
                    if (!lit) blend(x + xx, y + yy, 0x06030cu, 84);   // the crowd sits back
                }

            if (owner >= 0) {   // in the squad: framed in the guard's colour, numbered
                const std::uint32_t col = gsp::companion_slot_color(owner);
                const bool live = owner == slot_ && ((t / 260) & 1) != 0;   // the active slot's guard pulses
                const std::uint32_t edge = live ? mix(col, 0xffffffu, 150) : col;
                for (int g = -1; g <= kCell; ++g) {   // soft glow in the gap between chips
                    blend(x + g, y - 1, col, 130); blend(x + g, y + kCell, col, 130);
                    blend(x - 1, y + g, col, 130); blend(x + kCell, y + g, col, 130);
                }
                rect(x, y, x + kCell, y + 1, edge); rect(x, y + kCell - 1, x + kCell, y + kCell, edge);
                rect(x, y, x + 1, y + kCell, edge); rect(x + kCell - 1, y, x + kCell, y + kCell, edge);
                for (int g = 1; g < kCell - 1; ++g) {   // dark inner line keeps the frame off the portrait
                    blend(x + g, y + 1, 0x000000u, 110); blend(x + g, y + kCell - 2, 0x000000u, 110);
                    blend(x + 1, y + g, 0x000000u, 110); blend(x + kCell - 2, y + g, 0x000000u, 110);
                }
                rect(x + kCell - 6, y + kCell - 8, x + kCell - 1, y + kCell - 1, mix(col, 0x000000u, 150));
                digit(x + kCell - 5, y + kCell - 7, owner, 0xffffffu);
            }
        }
        if (at >= 0 && at < n) {   // the cursor
            const int x = cs[std::size_t(at)].x, y = cs[std::size_t(at)].y;
            const std::uint32_t col = ((t / 180) & 1) ? 0xffffffu : 0xffd24eu;
            rect(x - 1, y - 1, x + kCell + 1, y + 1, col);
            rect(x - 1, y + kCell - 1, x + kCell + 1, y + kCell + 1, col);
            rect(x - 1, y - 1, x + 1, y + kCell + 1, col);
            rect(x + kCell - 1, y - 1, x + kCell + 1, y + kCell + 1, col);
        }
    }

    // A character standing at (px, floor_y) at k times size, holding their Signature Weapon.
    // showcase: turn on the spot and fire it off; otherwise stand at ease facing the camera.
    void sprite(const gsp::Machine& m, int c, int outfit, int px, int floor_y, int k,
                unsigned long long since, bool showcase, std::uint32_t outline_c, int flash) {
        static constexpr int kDir[8] = {6, 8, 9, 10, 12, 10, 9, 8};
        static constexpr bool kMirror[8] = {false, false, false, false, false, true, true, true};
        const auto& wspec = gsp::companion_weapon(c);
        const unsigned long long beat = since % 7600;
        const int facing = showcase && beat >= 3200 ? int((beat - 3200) / 550) % 8 : 0;
        const int dir = kDir[facing];
        const int steps = std::max(1, character::run_steps(dir));
        const auto pal = character::palette(m, 0, c, c == 0 ? outfit : 0);
        const int stance = character::find_frame(1, dir, 0);
        const int legs = facing == 0 && stance >= 0 ? stance : character::find_frame(0, dir, 0, int(since / 75) % steps);
        const int wblock = std::clamp(int(wspec.torso_block), 0, character::kWeaponBlocks - 1);
        const int tsteps = std::max(1, character::torso_steps(dir, wblock));
        const bool firing = showcase && tsteps > 1 &&
            ((beat >= 1100 && beat < 2200) || (beat >= 3200 && ((beat / 700) & 1) != 0));
        const int torso = character::find_frame(2, dir, wblock, firing ? int(since / 110) % tsteps : 0);
        const int X = px / k, Y = floor_y / k - character::foot_row(m, dir);
        const bool mirror = kMirror[facing];
        layer_.assign(std::size_t(kW) * kH, kClear);
        if (legs >= 0) character::draw_frame(m, c, pal, legs, layer_, kW, kH, X, Y, k, mirror, false);
        if (torso >= 0) character::draw_frame(m, c, pal, torso, layer_, kW, kH, X, Y, k, mirror);
        const int x0 = std::max(kInX0, px - 18 * k), x1 = std::min(kInX1, px + 18 * k);
        const int y0 = std::max(kCardY0 + kHeadH, floor_y - 34 * k), y1 = std::min(kInY1, floor_y + 4 * k);
        for (int y = y0; y < y1; ++y)
            for (int x = x0; x < x1; ++x) {
                const std::size_t i = std::size_t(y) * kW + std::size_t(x);
                if (layer_[i] != kClear) { canvas_[i] = flash > 0 ? mix(layer_[i], 0xffffffu, flash) : layer_[i]; continue; }
                if (layer_[i - 1] != kClear || layer_[i + 1] != kClear || layer_[i - kW] != kClear || layer_[i + kW] != kClear)
                    blend(x, y, outline_c, 150);
            }
    }

    // The plate across the top of the stage naming the character under the cursor.
    void strip() {
        rect(76, 33, 244, 43, 0xffd44eu);
        rect(77, 34, 243, 42, kDark);
        rect(159, 37, 161, 39, 0xffd44eu);
    }

    // One of the four guard cards.
    void card(const gsp::Machine& m, int slot, const PcSettings::CompanionSlot& sl,
              unsigned long long t, unsigned long long ms) {
        const int x0 = card_x(slot), x1 = x0 + kCardW, cx = card_mid(slot);
        const bool active = slot == slot_;
        const bool flash = ((t / 200) & 1) != 0;
        const std::uint32_t scol = gsp::companion_slot_color(slot);
        for (int y = kCardY0; y < kCardY1; ++y)
            for (int x = x0; x < x1; ++x) blend(x, y, 0x07040eu, active ? 110 : 170);
        if (sl.enabled)   // backlight
            for (int y = kCardY0 + kHeadH; y < kFloor + 2; ++y)
                for (int dx = -24; dx <= 24; ++dx)
                    blend(cx + dx, y, scol, std::max(0, (24 - std::abs(dx)) * (active ? 60 : 26) / 24));
        rect(x0, kCardY0, x1, kCardY0 + kHeadH, head_paper(slot, active));
        rect(x0 + 2, kPlateY - 1, x1 - 2, kCardY1 - 2, kDark);
        rect(x0 + 8, kPhraseY - 2, x1 - 8, kPhraseY - 1, mix(scol, kDark, sl.enabled ? 120 : 215));

        const std::uint32_t edge = active ? (flash ? 0xffffffu : 0xffd44eu)
                                 : sl.enabled ? mix(scol, 0x0a0612u, 110) : 0x2c2440u;
        auto frame = [&](int g, std::uint32_t c, int a) {
            const int fx0 = x0 - g, fy0 = kCardY0 - g, fx1 = x1 - 1 + g, fy1 = kCardY1 - 1 + g;
            for (int x = fx0; x <= fx1; ++x) { blend(x, fy0, c, a); blend(x, fy1, c, a); }
            for (int y = fy0 + 1; y < fy1; ++y) { blend(fx0, y, c, a); blend(fx1, y, c, a); }
        };
        frame(0, edge, 256);
        if (active) { frame(1, edge, 256); frame(2, 0xffd44eu, 110); frame(3, 0xffd44eu, 45); }

        if (!sl.enabled) {
            disc(cx, kFloor + 1, 20, 4, 0x3a3052u, 0x161224u);
            const std::uint32_t plus = active ? (flash ? 0xffd44eu : 0x8a7430u) : 0x2c2440u;
            rect(cx - 1, 70, cx + 1, 84, plus);
            rect(cx - 7, 76, cx + 7, 78, plus);
            return;
        }
        const int c = std::clamp(int(sl.character), 0, character::kCount - 1);
        disc(cx, kFloor + 1, 20, 4, scol, mix(scol, 0x0a0612u, 170));
        const auto at = pop_ms_[std::size_t(slot)];
        const int pop = at && ms >= at && ms - at < 200 ? int(220 - (ms - at) * 220 / 200) : 0;
        const unsigned long long since = active && slot_ms_ && ms >= slot_ms_ ? ms - slot_ms_ : t;
        sprite(m, c, sl.outfit, cx, kFloor, 2, since, active, mix(0xfff4c8u, scol, 120), pop);
    }

    // READY TO START? over the dimmed page (the words go on in text_layer).
    void prompt_panel(unsigned long long t) {
        const bool flash = ((t / 200) & 1) != 0;
        const int x0 = 92, x1 = 228, y0 = 58, y1 = 124;
        for (int y = y0 + 3; y < y1 + 3; ++y)
            for (int x = x0 + 3; x < x1 + 3; ++x) blend(x, y, 0x000000u, 170);
        rect(x0, y0, x1, y1, 0xffd44eu);
        rect(x0 + 1, y0 + 1, x1 - 1, y1 - 1, kPanel);
        rect(x0 + 1, y0 + 1, x1 - 1, y0 + 15, kRed);
        for (int b = 0; b < 2; ++b) {
            const int bx0 = b ? 163 : 98, bx1 = bx0 + 59;
            const bool on = confirm_choice_ == b;
            rect(bx0, 90, bx1, 104, on ? (flash ? 0xffffffu : 0xffd44eu) : 0x3a3052u);
            rect(bx0 + 1, 91, bx1 - 1, 103, on ? kRed : kDark);
        }
    }

    void text_layer(HDC dc, const ArcadeMenuFont* font, int k, int ox, int oy,
                    const Slots& slots, bool enhanced, unsigned long long t, unsigned long long ms) {
        auto R = [&](int x0, int y0, int x1, int y1) { return RECT{ox + x0 * k, oy + y0 * k, ox + x1 * k, oy + y1 * k}; };
        auto raw = [&](RECT r, const std::string& s, bool large, std::uint32_t ink, std::uint32_t paper, UINT align) {
            if (font) { font->draw(dc, r, s, large, to_colorref(ink), to_colorref(paper), align); return; }
            SetBkMode(dc, TRANSPARENT); SetTextColor(dc, to_colorref(ink));
            DrawTextA(dc, s.c_str(), int(s.size()), &r, align | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
        };
        // The page's own words sit back with the page while the start prompt is up.
        auto text = [&](RECT r, const std::string& s, std::uint32_t ink, std::uint32_t paper, UINT align = DT_CENTER) {
            if (confirm_) {
                const RECT panel = R(92, 58, 231, 127);   // and nothing writes over the prompt
                if (r.left < panel.right && r.right > panel.left && r.top < panel.bottom && r.bottom > panel.top) return;
                ink = mix(ink, kDimTo, kDimAmt); paper = mix(paper, kDimTo, kDimAmt);
            }
            raw(r, s, false, ink, paper, align);
        };
        const std::uint32_t gold = 0xffd44eu, white = 0xf0f0e8u, hint = 0x96d2d7u, quiet = 0x605a78u;
        const bool flash = ((t / 200) & 1) != 0;
        const int picked = count(slots);

        // Under the cursor: name, then their Signature Weapon.
        {
            const auto& wspec = gsp::companion_weapon(cursor_);
            text(R(80, 35, 157, 41), character::name(cursor_), white, kDark, DT_RIGHT);
            if (enhanced) text(R(163, 35, 240, 41), wspec.name, wspec.tint, kDark, DT_LEFT);
            else text(R(163, 35, 240, 41), "WIDESCREEN 16:9 ONLY", gold, kDark, DT_LEFT);
        }

        // The four guard cards.
        for (int i = 0; i < kSlots; ++i) {
            const auto& sl = slots[std::size_t(i)];
            const int x0 = card_x(i), x1 = x0 + kCardW;
            const bool active = i == slot_;
            const std::uint32_t scol = gsp::companion_slot_color(i);
            const std::uint32_t head = head_paper(i, active);
            text(R(x0 + 3, kCardY0 + 1, x1 - 3, kCardY0 + kHeadH - 1), "GUARD " + std::to_string(i + 1),
                 active ? 0xffffffu : mix(scol, 0xffffffu, 60), head);
            if (!sl.enabled) {
                text(R(x0 + 4, kPlateY, x1 - 4, kPlateY + 7), "EMPTY", quiet, kDark);
                if (active) text(R(x0 + 4, kPhraseY + 4, x1 - 4, kPhraseY + 11), "{A} PICK  {Y:R} RANDOM", hint, kDark);
                continue;
            }
            const int c = std::clamp(int(sl.character), 0, character::kCount - 1);
            text(R(x0 + 4, kPlateY, x1 - 4, kPlateY + 7), character::name(c), mix(scol, 0xffffffu, active ? 150 : 70), kDark);
            if (enhanced) text(R(x0 + 4, kPlateY + 8, x1 - 4, kPlateY + 13), gsp::companion_weapon(c).name, gsp::companion_weapon(c).tint, kDark);

            if (confirm_ && (i == 1 || i == 2)) continue;   // half a quote would show under the prompt
            // Their catchphrase: a new line every few seconds, typed on.
            const unsigned long long said = spoken(i, t, ms);
            const auto all = phrases(c);
            const auto lines = CharacterSelect::wrap_quote(all[std::size_t(said / kPhraseMs) % all.size()], 3);
            const unsigned long long age = said % kPhraseMs;
            std::size_t total = 0;
            for (const auto& l : lines) total += l.size();
            std::size_t reveal = age >= 260 ? total : std::max<std::size_t>(2, total * std::size_t(age) / 260);
            const int nl = int(lines.size()), line_h = nl == 1 ? 7 : 5;
            const int top = kPhraseY + (17 - nl * line_h - (nl - 1)) / 2;
            for (int li = 0; li < nl && reveal > 0; ++li) {
                const auto& full = lines[std::size_t(li)];
                const std::size_t take = std::min(reveal, full.size());
                reveal -= take;
                const int ly = top + li * (line_h + 1);
                text(R(x0 + 4, ly, x1 - 4, ly + line_h), full.substr(0, take), active ? 0xfff6c4u : 0xb8b0a0u, kDark);
            }
        }

        // One line of controls.
        text(R(kInX0 + 3, 143, 234, 148),
             std::string("{LB:Q}{RB:E} SLOT  {A} PICK  ") +
                 (slots[std::size_t(slot_)].enabled ? "{X:DEL} REMOVE  " : "") + "{Y:R} RANDOM  {B} BACK",
             hint, kDark, DT_LEFT);
        text(R(241, 143, kInX1 - 3, 148),
             "{START:SPACE} START " + std::to_string(picked) + "/" + std::to_string(kSlots), white, kRed);

        if (!confirm_) return;
        raw(R(96, 61, 224, 71), "READY TO START?", true, flash ? white : gold, kRed, DT_CENTER);
        const std::string squad = picked == 0 ? "NO BODYGUARDS - GOING IN ALONE"
                                : std::to_string(picked) + (picked == 1 ? " BODYGUARD" : " BODYGUARDS") + " READY";
        raw(R(98, 77, 222, 84), squad, false, white, kPanel, DT_CENTER);
        raw(R(101, 93, 154, 101), "START GAME", false, confirm_choice_ == 0 ? white : quiet, confirm_choice_ == 0 ? kRed : kDark, DT_CENTER);
        raw(R(166, 93, 219, 101), "CHANGE GUARDS", false, confirm_choice_ == 1 ? white : quiet, confirm_choice_ == 1 ? kRed : kDark, DT_CENTER);
        raw(R(98, 110, 222, 117), "{LR} CHOOSE  {A} SELECT  {B} BACK", false, hint, kPanel, DT_CENTER);
    }

    bool open_ = false;
    bool accepted_ = false;
    bool confirm_ = false;                  // the READY TO START? prompt is up
    int confirm_choice_ = 0;                // 0 start the game, 1 change the guards
    int cursor_ = 0;                        // the character under the roster cursor
    int slot_ = 0;                          // the active guard slot
    unsigned long long opened_ = 0;
    unsigned long long slot_ms_ = 0;        // when the active slot last changed
    std::array<unsigned long long, std::size_t(kSlots)> pop_ms_{};   // when each guard joined
    std::uint64_t rng_ = 0x7a1c0b3e5d94f211ull;
};

} // namespace stv::host
