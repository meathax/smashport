#pragma once
// Main-menu achievements browser: a Smash T.V. "Hall of Fame" board. Won
// achievements are listed first, then the ones still to win, each as a prize
// card with a trophy (or lock) medallion, points badge and, for lifetime
// targets, a running tally bar. Host presentation only; reads the saved
// achievement profile and never touches machine state.
#include <windows.h>
#include "stv/host/achievements.hpp"
#include "stv/host/arcade_menu_win.hpp"

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

namespace stv::host {

// One unlockable reward (contestant outfit) shown in the browser's REWARDS strip:
// a 24x40 0x00RRGGBB picture of the contestant in that suit.
struct RewardChip { std::vector<std::uint32_t> px; const char* name = ""; int need = 0; bool got = false; };

class AchievementsBrowser {
public:
    void open() { open_ = true; sel_ = 0; top_ = 0; }
    void close() { open_ = false; }
    bool is_open() const { return open_; }

    // Keyboard / mapped pad keys. Returns false once the browser closes.
    void key(WPARAM wp) {
        const int n = kAchievementCount;
        switch (wp) {
        case VK_UP: sel_ = sel_ >= kCols ? sel_ - kCols : sel_; break;
        case VK_DOWN: sel_ = sel_ + kCols < n ? sel_ + kCols : sel_; break;
        case VK_LEFT: sel_ = std::max(0, sel_ - 1); break;
        case VK_RIGHT: sel_ = std::min(n - 1, sel_ + 1); break;
        case VK_PRIOR: sel_ = std::max(0, sel_ - page_); break;
        case VK_NEXT: sel_ = std::min(n - 1, sel_ + page_); break;
        case VK_HOME: sel_ = 0; break;
        case VK_END: sel_ = n - 1; break;
        case VK_ESCAPE: case VK_BACK: case VK_RETURN: open_ = false; break;
        default: break;
        }
    }

    void draw(HDC dc, int cw, int ch, const ArcadeMenuFont* font, const AchievementProfile& p, unsigned long long ms,
              const std::vector<RewardChip>* rewards = nullptr) {
        if (!open_ || cw < 200 || ch < 150) return;
        auto fill = [&](int l, int t, int r, int b, COLORREF c) {
            RECT box{l, t, r, b}; SetDCBrushColor(dc, c); FillRect(dc, &box, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
        };
        auto text = [&](RECT r, const std::string& s, bool large, COLORREF ink, COLORREF paper, UINT align = DT_LEFT) {
            if (font) { font->draw(dc, r, s, large, ink, paper, align); return; }
            SetBkMode(dc, TRANSPARENT); SetTextColor(dc, ink);
            DrawTextA(dc, s.c_str(), int(s.size()), &r, align | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
        };
        const COLORREF steel = RGB(84, 159, 158), dark = RGB(9, 21, 30), red = RGB(127, 26, 28), gold = RGB(255, 212, 78);
        const COLORREF white = RGB(236, 240, 232), ink = RGB(4, 8, 12), purple = RGB(52, 16, 74);
        const COLORREF locked_bg = RGB(16, 28, 38), locked_rim = RGB(48, 86, 90), blue = RGB(170, 220, 255);

        // Order: won first, then still to win (each by id).
        std::vector<int> order;
        for (int pass = 0; pass < 2; ++pass)
            for (int id = 1; id <= kAchievementCount; ++id)
                if (p.unlocked[std::size_t(id)] == (pass == 0)) order.push_back(id);
        int won = 0, pts = 0, all_pts = 0;
        for (int id = 1; id <= kAchievementCount; ++id) {
            all_pts += kAchievements[id - 1].points;
            if (p.unlocked[std::size_t(id)]) { ++won; pts += kAchievements[id - 1].points; }
        }

        // Backdrop and frame.
        fill(0, 0, cw, ch, RGB(6, 10, 16));
        const int m = std::max(10, std::min(cw, ch) / 30);
        const int x0 = m, y0 = m, x1 = cw - m, y1 = ch - m, w = x1 - x0, h = y1 - y0;
        const int u = std::max(2, h / 240);   // frame unit
        fill(x0 + 3 * u, y0 + 3 * u, x1 + 3 * u, y1 + 3 * u, ink);
        fill(x0, y0, x1, y1, steel);
        fill(x0 + u, y0 + u, x1 - u, y1 - u, dark);

        // Header: red marquee with chasing bulbs.
        const int head = std::max(36, h / 9);
        fill(x0 + u, y0 + u, x1 - u, y0 + head, red);
        fill(x0 + u, y0 + head, x1 - u, y0 + head + u, gold);
        const int bulb = std::max(3, head / 10), step = bulb * 3, chase = int(ms / 120);
        for (int i = 0, bx = x0 + 2 * u + bulb; bx < x1 - 2 * u - bulb; ++i, bx += step) {
            const bool lit = (i + chase) % 3 == 0;
            fill(bx, y0 + u + bulb / 2, bx + bulb, y0 + u + bulb / 2 + bulb, lit ? RGB(255, 250, 220) : RGB(200, 110, 30));
            fill(bx, y0 + head - bulb - bulb / 2, bx + bulb, y0 + head - bulb / 2, (i + chase + 1) % 3 == 0 ? RGB(255, 250, 220) : RGB(200, 110, 30));
        }
        text({x0 + w / 8, y0 + head / 4, x1 - w / 8, y0 + head * 3 / 4}, "ACHIEVEMENTS", true, gold, red, DT_CENTER);

        // Score strip: won count, points and a gold progress bar.
        const int strip_t = y0 + head + u * 3, strip_h = std::max(18, h / 18);
        char line[96];
        std::snprintf(line, sizeof line, "WON %d OF %d", won, kAchievementCount);
        text({x0 + m, strip_t, x0 + w / 2, strip_t + strip_h}, line, false, gold, dark);
        std::snprintf(line, sizeof line, "POINTS %d / %d", pts, all_pts);
        text({x0 + w / 2, strip_t, x1 - m, strip_t + strip_h}, line, false, white, dark, DT_RIGHT);
        const int bar_t = strip_t + strip_h + u * 2, bar_h = std::max(6, strip_h / 3);
        fill(x0 + m, bar_t, x1 - m, bar_t + bar_h, ink);
        fill(x0 + m + u, bar_t + u, x0 + m + u + int(double(w - 2 * m - 2 * u) * pts / std::max(1, all_pts)), bar_t + bar_h - u, gold);

        // REWARDS strip: every outfit as a contestant chip, the next one pulsing.
        int band_b = bar_t + bar_h;
        if (rewards && !rewards->empty()) {
            const int nr = int(rewards->size());
            int next = -1;
            for (int i = 0; i < nr; ++i) if (!(*rewards)[std::size_t(i)].got) { next = i; break; }
            const int line_t = bar_t + bar_h + u * 3;
            text({x0 + m, line_t, x0 + w / 3, line_t + strip_h}, "REWARDS", false, gold, dark);
            if (next >= 0) {
                const auto& nx = (*rewards)[std::size_t(next)];
                std::snprintf(line, sizeof line, "NEXT: %s OUTFIT - %d MORE POINTS", nx.name, std::max(1, nx.need - pts));
            } else std::snprintf(line, sizeof line, "EVERY OUTFIT UNLOCKED!");
            text({x0 + w / 3, line_t, x1 - m, line_t + strip_h}, line, false, next >= 0 ? white : gold, dark, DT_RIGHT);
            const int chip_t = line_t + strip_h + u * 2, chip_h = std::max(64, h / 4);
            const int cgap = std::max(4, m / 3), chip_w = (w - 2 * m - cgap * (nr - 1)) / nr;
            const int label_h = std::max(14, chip_h / 6);
            for (int i = 0; i < nr; ++i) {
                const auto& rc = (*rewards)[std::size_t(i)];
                const int cl = x0 + m + i * (chip_w + cgap), cr = cl + chip_w, cb = chip_t + chip_h;
                const bool pulse = i == next && ((ms / 300) & 1);
                fill(cl + u * 2, chip_t + u * 2, cr + u * 2, cb + u * 2, ink);
                fill(cl, chip_t, cr, cb, rc.got ? gold : pulse ? red : locked_rim);
                const COLORREF bg = rc.got ? purple : locked_bg;
                fill(cl + u, chip_t + u, cr - u, cb - u, bg);
                // Contestant picture, integer-scaled to fit above the label.
                const int ph = chip_h - label_h - u * 4, scale = std::max(1, std::min(ph / 40, (chip_w - u * 4) / 24));
                const int iw = 24 * scale, ih = 40 * scale, ix = cl + (chip_w - iw) / 2, iy = chip_t + u * 2 + std::max(0, (ph - ih) / 2);
                if (rc.px.size() == 24u * 40u) {
                    BITMAPINFO bi{};
                    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER); bi.bmiHeader.biWidth = 24; bi.bmiHeader.biHeight = -40;
                    bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32;
                    SetStretchBltMode(dc, COLORONCOLOR);
                    StretchDIBits(dc, ix, iy, iw, ih, 0, 0, 24, 40, rc.px.data(), &bi, DIB_RGB_COLORS, SRCCOPY);
                }
                if (!rc.got) {   // locked: the target count, no overlay cutting the contestant
                    std::snprintf(line, sizeof line, "%d PTS", rc.need);
                    text({cl + u, cb - label_h - u, cr - u, cb - u}, line, false, pulse ? gold : blue, bg, DT_CENTER);
                } else text({cl + u, cb - label_h - u, cr - u, cb - u}, rc.name, false, gold, bg, DT_CENTER);
            }
            band_b = cb_of(chip_t, chip_h);
        }

        // Card list.
        const int foot = std::max(18, h / 18);
        const int list_t = band_b + u * 4, list_b = y1 - foot - u * 2;
        const int card_h = std::max(34, h / 11), gap = std::max(3, card_h / 10);
        const int col_gap = std::max(6, m / 2), grid_l = x0 + m, grid_r = x1 - m - m / 2;
        const int card_w = (grid_r - grid_l - col_gap * (kCols - 1)) / kCols;
        const int rows = std::max(1, (list_b - list_t + gap) / (card_h + gap));
        const int total_rows = (kAchievementCount + kCols - 1) / kCols;
        page_ = rows * kCols;
        int top_row = top_ / kCols;
        const int sel_row = sel_ / kCols;
        if (sel_row < top_row) top_row = sel_row;
        if (sel_row >= top_row + rows) top_row = sel_row - rows + 1;
        top_row = std::clamp(top_row, 0, std::max(0, total_rows - rows));
        top_ = top_row * kCols;
        const HRGN clip = CreateRectRgn(x0 + u, list_t, x1 - u, list_b);
        SelectClipRgn(dc, clip);
        for (int slot = 0; slot < page_ && top_ + slot < kAchievementCount; ++slot) {
            const int idx = top_ + slot, id = order[std::size_t(idx)];
            const int row = slot / kCols, col = slot % kCols;
            const auto& def = kAchievements[id - 1];
            const bool got = p.unlocked[std::size_t(id)], on = idx == sel_;
            const int cl = grid_l + col * (card_w + col_gap), cr = cl + card_w;
            const int ct = list_t + row * (card_h + gap), cb = ct + card_h;
            // Card plate and rim.
            fill(cl + u * 2, ct + u * 2, cr + u * 2, cb + u * 2, ink);
            fill(cl, ct, cr, cb, on ? white : got ? gold : locked_rim);
            fill(cl + u, ct + u, cr - u, cb - u, got ? purple : locked_bg);
            if (on) fill(cl + u, ct + u, cl + u * 4, cb - u, red);
            if (got) {   // marquee bulbs along the top rim of won cards
                for (int i = 0, bx = cl + card_h; bx < cr - u * 4; ++i, bx += u * 6)
                    fill(bx, ct, bx + u * 2, ct + u, (i + chase) % 3 == 0 ? RGB(255, 250, 220) : RGB(255, 170, 40));
            }
            // Medallion: gold trophy on red when won, padlock on steel when not.
            const int md = card_h - u * 6, mx = cl + u * 6, my = ct + u * 3;
            medallion(dc, fill, mx, my, md, got);
            // Points badge (right), widescreen tag under it.
            const int bw = std::max(card_h * 3 / 4, card_w / 8), bl = cr - u * 4 - bw;
            const int bt = ct + u * 4, bh = card_h / 3;
            fill(bl, bt, bl + bw, bt + bh, got ? red : RGB(60, 30, 34));
            text({bl + u, bt + u, bl + bw - u, bt + bh - u}, "+" + std::to_string(def.points), true, got ? gold : RGB(170, 140, 120),
                 got ? red : RGB(60, 30, 34), DT_CENTER);
            const COLORREF plate = got ? purple : locked_bg;
            text({bl, bt + bh + u * 2, bl + bw, bt + bh + u * 2 + card_h / 5},   // badge column only: never over the text
                 got ? "WON!" : def.wide ? "WIDESCREEN" : "ANY MODE", false, got ? gold : steel, plate, DT_CENTER);
            // Title, description and running tally.
            const int tl = mx + md + u * 5, tr = bl - u * 6;
            const int title_h = card_h * 3 / 10;
            text({tl, ct + u * 3, tr, ct + u * 3 + title_h}, def.title, true, got ? gold : white,
                 got ? purple : locked_bg);
            AchievementProgress prog;
            const bool tally = !got && achievement_progress(p, id, prog) && prog.need > 1;
            const int desc_t = ct + u * 4 + title_h, desc_b = tally ? cb - card_h / 4 - u * 2 : cb - u * 3;
            const int scale = std::max(1, (card_h / 5) / 9);
            const int chars = std::max(16, (tr - tl) / (6 * scale));
            auto lines = wrap(def.description, chars);
            const int lh = std::max(1, std::min(9 * scale + scale, (desc_b - desc_t) / std::max<int>(1, int(lines.size()))));
            for (std::size_t i = 0; i < lines.size() && desc_t + int(i + 1) * lh <= desc_b + lh / 3; ++i)
                text({tl, desc_t + int(i) * lh, tr, desc_t + int(i) * lh + lh - scale}, lines[i], false, got ? blue : RGB(150, 172, 176), plate);
            if (tally) {
                const int pt = cb - card_h / 4, pb = cb - u * 3;
                const std::string count = number(prog.have) + " / " + number(prog.need) + (prog.unit[0] ? std::string(" ") + prog.unit : "");
                const int label_w = (tr - tl) / 3;
                fill(tl, pt, tr - label_w - u * 3, pb, ink);
                const int full = tr - label_w - u * 3 - tl - 2 * u;
                fill(tl + u, pt + u, tl + u + int(double(full) * double(prog.have) / double(prog.need)), pb - u,
                     prog.have * 2 >= prog.need ? gold : RGB(255, 150, 40));
                text({tr - label_w, pt - u, tr, pb + u}, count, false, gold, plate, DT_RIGHT);
            }
        }
        SelectClipRgn(dc, nullptr);
        DeleteObject(clip);
        // Scroll pips and footer.
        if (kAchievementCount > page_) {
            const int track_t = list_t, track_b = list_b, tx = x1 - m / 2 - u;
            fill(tx, track_t, tx + u * 2, track_b, locked_rim);
            const int th = std::max(u * 6, (track_b - track_t) * rows / total_rows);
            const int ty = track_t + (track_b - track_t - th) * top_row / std::max(1, total_rows - rows);
            fill(tx - u, ty, tx + u * 3, ty + th, gold);
        }
        std::snprintf(line, sizeof line, "%d / %d", sel_ + 1, kAchievementCount);
        text({x0 + m, y1 - foot, x0 + w / 4, y1 - u * 2}, line, false, steel, dark);
        text({x0 + w / 4, y1 - foot, x1 - m, y1 - u * 2}, "ARROWS  BROWSE    PGUP / PGDN  PAGE    B / ESC  BACK", false,
             steel, dark, DT_RIGHT);
    }

private:
    static int cb_of(int t, int h) { return t + h; }
    template <class Fill> static void medallion(HDC, Fill& fill, int x, int y, int d, bool got) {
        // 13x13 pixel art scaled to the medallion.
        static constexpr const char* disc[13] = {
            "....OOOOO....", "..OOrrrrrOO..", ".OrrrrrrrrrO.", ".OrrrrrrrrrO.", "OrrrrrrrrrrrO", "OrrrrrrrrrrrO",
            "OrrrrrrrrrrrO", "OrrrrrrrrrrrO", "OrrrrrrrrrrrO", ".OrrrrrrrrrO.", ".OrrrrrrrrrO.", "..OOrrrrrOO..", "....OOOOO...."};
        static constexpr const char* cup[13] = {
            ".............", ".............", "...GGGGGGG...", "..GHGGGGGGG..", "..G.GGGGG.G..", "...GHGGGGG...",
            "....GGGGG....", ".....GGG.....", "......G......", ".....GGG.....", "....GGGGG....", ".............", "............."};
        static constexpr const char* lock[13] = {
            ".............", ".............", ".....LLL.....", "....L...L....", "....L...L....", "...BBBBBBB...",
            "...BBBBBBB...", "...BBB.BBB...", "...BBB.BBB...", "...BBBBBBB...", ".............", ".............", "............."};
        const int px = std::max(1, d / 13), ox = x + (d - px * 13) / 2, oy = y + (d - px * 13) / 2;
        for (int r = 0; r < 13; ++r)
            for (int c = 0; c < 13; ++c) {
                COLORREF col = 0; bool draw = true;
                const char k = disc[r][c];
                if (k == 'O') col = got ? RGB(255, 226, 122) : RGB(100, 116, 122);
                else if (k == 'r') col = got ? (r < 6 ? RGB(232, 40, 60) : RGB(168, 12, 34)) : (r < 6 ? RGB(44, 58, 66) : RGB(30, 40, 48));
                else draw = false;
                const char a = got ? cup[r][c] : lock[r][c];
                if (a == 'G') { col = c > 7 ? RGB(200, 132, 30) : RGB(255, 210, 58); draw = true; }
                if (a == 'H') { col = RGB(255, 244, 184); draw = true; }
                if (a == 'L') { col = RGB(150, 166, 172); draw = true; }
                if (a == 'B') { col = RGB(120, 136, 142); draw = true; }
                if (draw) fill(ox + c * px, oy + r * px, ox + (c + 1) * px, oy + (r + 1) * px, col);
            }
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
    static std::string number(std::uint64_t v) {
        std::string s = std::to_string(v);
        for (int i = int(s.size()) - 3; i > 0; i -= 3) s.insert(std::size_t(i), ",");
        return s;
    }
    bool open_ = false;
    static constexpr int kCols = 2;
    int sel_ = 0, top_ = 0, page_ = 10;
};

}  // namespace stv::host
