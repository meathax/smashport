#pragma once
// PLAY setup > companions: P1 picks up to four AI bodyguards for Widescreen.
// The alphabetical, full-body roster surrounds four guard cards. The active empty
// card previews the highlighted character before assignment.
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
    // Two rows above and below the cards, plus six guards on each side.
    static constexpr int kCols = 22, kRows = 10, kTileW = 42, kTileH = CharacterSelect::kTileH;
    static constexpr int kRingW = kCols * kTileW, kRingH = kRows * kTileH;
    static constexpr int kGridX = (kW - kRingW / 3) / 2;
    static constexpr int kInX0 = kGridX + kTileW / 3, kInX1 = kW - kInX0;
    static constexpr int kInY0 = 2 * kTileH / 3, kInY1 = kH - kInY0;
    static_assert(kRingH == 3 * kH && 4 * kCols + 2 * (kRows - 4) >= character::kCount);
    static constexpr int kMidX = 160, kMidY = 88;
    // The four guard cards.
    static constexpr int kCardW = 64, kCardPitch = 69, kCardX = 25, kCardY0 = 46, kCardY1 = 135;
    static constexpr int kHeadH = 8, kFloor = 102, kPlateY = 106, kPhraseY = 119;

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
              const std::array<int, 4>& /*human_chr*/, bool enhanced, unsigned long long ms) {
        if (!open_ || cw < 320 || ch < 180) return;
        if (!opened_) opened_ = ms ? ms : 1;
        const unsigned long long t = ms >= opened_ ? ms - opened_ : 0;
        const int w = std::min(cw, ch * kW / kH), h = std::min(ch, cw * kH / kW);
        const CharacterSelect::Viewport view{(cw - w) / 2, (ch - h) / 2, w, h};

        canvas_.assign(std::size_t(kW) * kH, 0);
        backdrop(t);
        ring(m, slots, t);
        strip();
        for (int i = 0; i < kSlots; ++i) card(m, i, slots[std::size_t(i)], t, ms);
        rect(kInX0 + 1, 137, 236, kInY1, kDark);
        rect(239, 137, kInX1 - 1, kInY1, 0xffd44eu);
        rect(240, 138, kInX1 - 2, kInY1 - 1, kRed);
        if (confirm_) {
            for (auto& px : canvas_) px = mix(px, kDimTo, kDimAmt);
            for (auto& px : grid_.pixels) px = mix(px, kDimTo, kDimAmt);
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
        StretchDIBits(dc, view.x, view.y, w, h, 0, 0, kW, kH, canvas_.data(), &bi, DIB_RGB_COLORS, SRCCOPY);

        // Keep the central stage and the confirmation dialog clear of the finer roster layer.
        const RECT outer = view(kGridX, 0, kW - kGridX, kH);
        const RECT inside = view(kInX0, kInY0, kInX1, kInY1);
        const int saved = SaveDC(dc);
        if (saved) {
            ExcludeClipRect(dc, inside.left, inside.top, inside.right, inside.bottom);
            bi.bmiHeader.biWidth = kRingW; bi.bmiHeader.biHeight = -kRingH;
            StretchDIBits(dc, outer.left, outer.top, outer.right - outer.left, outer.bottom - outer.top,
                          0, 0, kRingW, kRingH, grid_.pixels.data(), &bi, DIB_RGB_COLORS, SRCCOPY);
            RestoreDC(dc, saved);
        }
        text_layer(dc, font, view, slots, enhanced, t, ms);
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
    CharacterSelect::RosterGrid grid_;
    std::vector<std::uint32_t> canvas_, layer_;
    static constexpr std::uint32_t kClear = 0xff00ff01u;
    static constexpr unsigned long long kPhraseMs = 3200;
    static constexpr std::uint32_t kDark = 0x0c0816u, kRed = 0x7f1a1cu, kPanel = 0x110921u;
    static constexpr std::uint32_t kDimTo = 0x04020au;   // the page behind the start prompt
    static constexpr int kDimAmt = 176;

    struct Cell { int x, y; };
    // Ring cells in reading order, so the alphabetical roster reads left to right, top to bottom.
    static const std::vector<Cell>& cells() {
        static const std::vector<Cell> v = [] {
            std::vector<Cell> out;
            for (int row = 0; row < kRows; ++row)
                for (int col = 0; col < kCols; ++col)
                    if (row < 2 || row >= kRows - 2 || col == 0 || col == kCols - 1)
                        out.push_back({col * kTileW, row * kTileH});
            return out;
        }();
        return v;
    }
    static int ring_count() {
        return std::min(int(CharacterSelect::roster_order().size()), int(cells().size()));
    }
    // The nearest tile straight along (dx,dy); off the edge, or across the open stage, it carries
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
        return mix(gsp::companion_slot_color(slot), 0x0a0612u, active ? 125 : 205);
    }
    // Stagger the guards' catchphrases.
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

    void ring(const gsp::Machine& m, const Slots& slots, unsigned long long t) {
        const auto& order = CharacterSelect::roster_order();
        grid_.reset(kRingW, kRingH);
        const auto& positions = cells();
        for (int i = 0; i < int(order.size()); ++i) {
            const auto [x, y] = positions[i];
            const int cid = order[i], owner = slot_of_char(slots, cid);
            const bool hot = cursor_ == cid;
            const auto colour = owner >= 0 ? gsp::companion_slot_color(owner)
                              : hot ? 0xffc334u : CharacterSelect::signature_colour(cid);
            grid_.tile(m, x, y, kTileW, cid, 0, owner >= 0 ? slots[owner].outfit : 0,
                       colour, owner >= 0 || hot, hot, false, t);
            if (owner >= 0) grid_.badge(owner, x, y, kTileW, false, colour, false);
        }
    }

    // Keep every guard facing the camera, including while firing their signature weapon.
    void sprite(const gsp::Machine& m, int c, int outfit, int px, int floor_y, int k,
                unsigned long long since, bool showcase, std::uint32_t outline_c, int flash) {
        const auto& wspec = gsp::companion_weapon(c);
        const unsigned long long beat = since % 7600;
        const int wblock = std::clamp(int(wspec.torso_block), 0, character::kWeaponBlocks - 1);
        const int tsteps = std::max(1, character::torso_steps(6, wblock));
        const bool firing = showcase && tsteps > 1 &&
            ((beat >= 1100 && beat < 2200) || (beat >= 3200 && ((beat / 700) & 1) != 0));
        layer_.assign(std::size_t(kW) * kH, kClear);
        CharacterSelect::front_view(m, 0, c, outfit, layer_, kW, kH, px, floor_y, k,
                                    wblock, firing ? int(since / 110) % tsteps : 0);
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
        rect(kInX0, kInY0, kInX1, 45, 0xffd44eu);
        rect(kInX0 + 1, kInY0 + 1, kInX1 - 1, 44, kDark);
        rect(kInX0 + 1, kInY0 + 1, 82, 44, kRed);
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
        if (sl.enabled || active)   // backlight
            for (int y = kCardY0 + kHeadH; y < kFloor + 2; ++y)
                for (int dx = -24; dx <= 24; ++dx)
                    blend(cx + dx, y, scol, std::max(0, (24 - std::abs(dx)) * (active ? 60 : 26) / 24));
        rect(x0, kCardY0, x1, kCardY0 + kHeadH, head_paper(slot, active));
        rect(x0 + 2, kPlateY - 1, x1 - 2, kCardY1 - 2, kDark);
        rect(x0 + 8, kPhraseY - 1, x1 - 8, kPhraseY, mix(scol, kDark, 215));

        const std::uint32_t edge = active ? (flash ? 0xffffffu : 0xffd44eu)
                                 : sl.enabled ? mix(scol, 0x0a0612u, 110) : 0x2c2440u;
        auto frame = [&](int g, std::uint32_t c, int a) {
            const int fx0 = x0 - g, fy0 = kCardY0 - g, fx1 = x1 - 1 + g, fy1 = kCardY1 - 1 + g;
            for (int x = fx0; x <= fx1; ++x) { blend(x, fy0, c, a); blend(x, fy1, c, a); }
            for (int y = fy0 + 1; y < fy1; ++y) { blend(fx0, y, c, a); blend(fx1, y, c, a); }
        };
        frame(0, edge, 256);
        if (active) { frame(1, edge, 256); frame(2, 0xffd44eu, 110); frame(3, 0xffd44eu, 45); }

        if (!sl.enabled && !active) {
            disc(cx, kFloor + 1, 20, 4, 0x3a3052u, 0x161224u);
            const std::uint32_t plus = 0x534668u;
            rect(cx - 1, 70, cx + 1, 84, plus);
            rect(cx - 7, 76, cx + 7, 78, plus);
            return;
        }
        const int c = sl.enabled ? std::clamp(int(sl.character), 0, character::kCount - 1) : cursor_;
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

    void text_layer(HDC dc, const ArcadeMenuFont* font, const CharacterSelect::Viewport& R,
                    const Slots& slots, bool enhanced, unsigned long long t, unsigned long long ms) {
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
            text(R(23, 37, 80, 44), "AI BODYGUARDS", gold, kRed);
            text(R(86, 37, 182, 44), character::name(cursor_), white, kDark, DT_RIGHT);
            text(R(184, 37, 192, 44), "*", gold, kDark);
            if (enhanced) text(R(194, 37, 296, 44), wspec.name, wspec.tint, kDark, DT_LEFT);
            else text(R(194, 37, 296, 44), "WIDESCREEN 16:9 ONLY", gold, kDark, DT_LEFT);
        }

        // The four guard cards.
        for (int i = 0; i < kSlots; ++i) {
            const auto& sl = slots[std::size_t(i)];
            const int x0 = card_x(i), x1 = x0 + kCardW;
            const bool active = i == slot_;
            const std::uint32_t scol = gsp::companion_slot_color(i);
            const std::uint32_t head = head_paper(i, active);
            text(R(x0 + 3, kCardY0 + 1, x1 - 3, kCardY0 + kHeadH - 1), (active && !sl.enabled ? "PICK GUARD " : "GUARD ") + std::to_string(i + 1),
                 active ? 0xffffffu : mix(scol, 0xffffffu, 60), head);
            if (!sl.enabled) {
                text(R(x0 + 4, kPlateY, x1 - 4, kPlateY + 7), active ? "PREVIEW" : "EMPTY", active ? gold : quiet, kDark);
                if (active) text(R(x0 + 4, kPhraseY + 4, x1 - 4, kPhraseY + 11), "{A} PICK  {Y:R} RANDOM", hint, kDark);
                continue;
            }
            const int c = std::clamp(int(sl.character), 0, character::kCount - 1);
            text(R(x0 + 4, kPlateY, x1 - 4, kPlateY + 6), character::name(c), mix(scol, 0xffffffu, active ? 150 : 70), kDark);
            if (enhanced) text(R(x0 + 4, kPlateY + 7, x1 - 4, kPlateY + 12), gsp::companion_weapon(c).name, gsp::companion_weapon(c).tint, kDark);

            if (confirm_ && (i == 1 || i == 2)) continue;   // half a quote would show under the prompt
            // Their catchphrase: a new line every few seconds, typed on.
            const unsigned long long said = spoken(i, t, ms);
            const auto all = phrases(c);
            const auto lines = CharacterSelect::wrap_quote(all[std::size_t(said / kPhraseMs) % all.size()], 3);
            const unsigned long long age = said % kPhraseMs;
            std::size_t total = 0;
            for (const auto& l : lines) total += l.size();
            std::size_t reveal = age >= 260 ? total : std::max<std::size_t>(2, total * std::size_t(age) / 260);
            const int nl = int(lines.size()), line_h = nl == 1 ? 7 : nl == 2 ? 6 : 4;
            const int top = kPhraseY + (14 - nl * line_h - (nl - 1)) / 2;
            for (int li = 0; li < nl && reveal > 0; ++li) {
                const auto& full = lines[std::size_t(li)];
                const std::size_t take = std::min(reveal, full.size());
                reveal -= take;
                const int ly = top + li * (line_h + 1);
                text(R(x0 + 4, ly, x1 - 4, ly + line_h), full.substr(0, take), active ? 0xfff6c4u : 0xb8b0a0u, kDark);
            }
        }

        // One line of controls.
        text(R(kInX0 + 3, 138, 234, 143),
             std::string("{LB:Q}{RB:E} SLOT  {A} PICK  ") +
                 (slots[std::size_t(slot_)].enabled ? "{X:DEL} REMOVE  " : "") + "{Y:R} RANDOM  {B} BACK",
             hint, kDark, DT_LEFT);
        text(R(241, 138, kInX1 - 3, 143),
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
