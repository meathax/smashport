#pragma once
// The PC options menu as a game-show board, in the style of the Compendium, Achievements and
// Character screens: marquee header with chasing bulbs and a breadcrumb, a row list of plates
// (pixel icons on submenus, value pills with arrows on adjustable rows, disabled rows with their
// reason, scroll bar and MORE markers on long pages), a detail card for the selected row, and a
// button-prompt footer. Original port art; text in the ROM menu font.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include "stv/host/arcade_menu_win.hpp"

#include <algorithm>
#include <functional>
#include <string>
#include <vector>

namespace stv::host {

struct BoardRow {
    enum class Kind : std::uint8_t { Submenu, Command, Adjust, Back, Section };
    std::string label, value, reason;
    Kind kind = Kind::Command;
    bool enabled = true, selected = false;
    BoardIcon icon = BoardIcon::None;
    std::string tag;   // the original menu line, for row decorations (crosshair preview)
};
struct BoardView {
    std::string title, crumb, help, status, footer;
    std::vector<BoardRow> rows;
    BoardIcon icon = BoardIcon::Gear;   // page icon for the detail card when no row icon applies
};

// Word-wrap for the detail card: about `chars` characters a line.
inline std::vector<std::string> board_wrap(const std::string& s, std::size_t chars) {
    std::vector<std::string> out;
    std::string line, word;
    auto flush_word = [&] {
        if (word.empty()) return;
        if (!line.empty() && line.size() + 1 + word.size() > chars) { out.push_back(line); line.clear(); }
        line += (line.empty() ? "" : " ") + word;
        word.clear();
    };
    for (char c : s) { if (c == ' ') flush_word(); else word += c; }
    flush_word();
    if (!line.empty()) out.push_back(line);
    return out;
}

inline void draw_options_board(HDC dc, int cw, int ch, const ArcadeMenuFont& font, const BoardView& v, unsigned long long ms,
                               const std::function<void(HDC, const std::string&, RECT)>& decorate = {}) {
    if (cw < 320 || ch < 200) return;
    auto fill = [&](int l, int t, int r, int b, COLORREF c) {
        RECT box{l, t, r, b}; SetDCBrushColor(dc, c); FillRect(dc, &box, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    };
    auto text = [&](RECT r, const std::string& s, bool large, COLORREF ink, COLORREF paper, UINT align = DT_LEFT) {
        font.draw(dc, r, s, large, ink, paper, align);
    };
    const COLORREF steel = RGB(84, 159, 158), dark = RGB(9, 21, 30), red = RGB(127, 26, 28), hot = RGB(170, 36, 34);
    const COLORREF gold = RGB(255, 212, 78), white = RGB(236, 240, 232), ink = RGB(4, 8, 12), slate = RGB(18, 34, 46);
    const COLORREF dim = RGB(96, 112, 120), cyan = RGB(106, 204, 221), bulb_on = RGB(255, 250, 220), bulb_off = RGB(200, 110, 30);
    const COLORREF purple = RGB(36, 14, 52);

    // Board frame: centred, a shadow, steel rim, dark face.
    const int bw = std::min(cw - 24, std::max(640, cw * 86 / 100)), bh = std::min(ch - 24, std::max(400, ch * 88 / 100));
    const int x0 = (cw - bw) / 2, y0 = (ch - bh) / 2, x1 = x0 + bw, y1 = y0 + bh;
    const int u = std::max(2, bh / 270);
    fill(x0 + 3 * u, y0 + 3 * u, x1 + 3 * u, y1 + 3 * u, ink);
    fill(x0, y0, x1, y1, steel);
    fill(x0 + u, y0 + u, x1 - u, y1 - u, dark);

    // Marquee header with chasing bulbs, title and breadcrumb.
    const int head = std::max(40, bh / 9);
    fill(x0 + u, y0 + u, x1 - u, y0 + head, red);
    fill(x0 + u, y0 + head, x1 - u, y0 + head + u, gold);
    const int bulb = std::max(3, head / 11), step = bulb * 3, chase = int(ms / 110);
    for (int i = 0, bx = x0 + 2 * u + bulb; bx < x1 - 2 * u - bulb; ++i, bx += step) {
        fill(bx, y0 + u + bulb / 2, bx + bulb, y0 + u + bulb / 2 + bulb, (i + chase) % 3 == 0 ? bulb_on : bulb_off);
        fill(bx, y0 + head - bulb - bulb / 2, bx + bulb, y0 + head - bulb / 2, (i + chase + 1) % 3 == 0 ? bulb_on : bulb_off);
    }
    text({x0 + bw / 5, y0 + head / 4, x1 - bw / 5, y0 + head * 3 / 4}, v.title, true, gold, red, DT_CENTER);
    if (!v.crumb.empty()) text({x0 + 4 * bulb, y0 + head * 3 / 8, x0 + bw / 5 - u, y0 + head * 5 / 8}, v.crumb, false, RGB(255, 190, 170), red);

    // Layout: list on the left, detail card on the right, prompt footer.
    const int m = std::max(10, bw / 60);
    const int foot = std::max(22, bh / 16);
    const int body_t = y0 + head + u + m, body_b = y1 - foot - m;
    const int list_l = x0 + m, list_r = x0 + bw * 61 / 100, card_l = list_r + m, card_r = x1 - m;
    // Rows fill the page when there are few of them (up to bh/11 tall), and shrink to 13 visible on long pages.
    const int row_h = std::clamp((body_b - body_t) / std::clamp(int(v.rows.size()), 9, 13), 20, std::max(20, bh / 11));
    const int gap = std::max(2, row_h / 9);
    const int visible = std::max(3, (body_b - body_t + gap) / (row_h + gap));

    // Scroll window that keeps the selection in view.
    int sel = 0;
    for (std::size_t i = 0; i < v.rows.size(); ++i) if (v.rows[i].selected) sel = int(i);
    const int total = int(v.rows.size());
    int first = std::clamp(sel - visible / 2, 0, std::max(0, total - visible));
    const bool scroll = total > visible;
    const int bar_w = scroll ? std::max(6, m / 2) : 0;

    for (int k = 0; k < visible && first + k < total; ++k) {
        const BoardRow& r = v.rows[std::size_t(first + k)];
        const int t = body_t + k * (row_h + gap), b = t + row_h;
        const int l = list_l, rr = list_r - bar_w - (scroll ? u * 2 : 0);
        if (r.kind == BoardRow::Kind::Section) {   // divider: cyan caption between two rules
            const int mid = (t + b) / 2;
            fill(l, mid, l + (rr - l) / 6, mid + u, cyan);
            fill(rr - (rr - l) / 6, mid, rr, mid + u, cyan);
            text({l + (rr - l) / 6 + m, t + row_h / 5, rr - (rr - l) / 6 - m, b - row_h / 5}, r.label, false, cyan, dark, DT_CENTER);
            continue;
        }
        const bool on = r.selected;
        const COLORREF plate = on ? (((ms / 450) & 1) ? hot : red) : (r.enabled ? slate : RGB(14, 22, 30));
        fill(l + u, t + u, rr + u, b + u, ink);
        fill(l, t, rr, b, plate);
        if (on) { fill(l, t, l + 3 * u, b, gold); fill(l, t, rr, t + u, gold); fill(l, b - u, rr, b, gold); }
        int tx = l + m;
        const int isz = (row_h * 7 / 10) / 9 * 9;
        if (r.icon != BoardIcon::None && isz >= 9) {
            draw_board_icon(dc, r.icon, tx, t + (row_h - isz) / 2, isz, on ? gold : steel, on ? RGB(255, 240, 180) : RGB(150, 210, 205));
            tx += isz + m;
        }
        const COLORREF label_ink = !r.enabled ? dim : on ? gold : white;
        const int value_w = (rr - l) * 42 / 100;
        const int label_r = (r.kind == BoardRow::Kind::Adjust || !r.enabled) ? rr - value_w - m : rr - m * 3;
        text({tx, t + row_h / 5, label_r, b - row_h / 5}, r.label, false, label_ink, plate);
        if (!r.enabled) {
            text({rr - value_w, t + row_h * 3 / 10, rr - m, b - row_h * 3 / 10}, r.reason, false, dim, plate, DT_RIGHT);
        } else if (r.kind == BoardRow::Kind::Adjust) {   // value pill, arrows when selected
            const int pl = rr - value_w, pr = rr - m / 2, pt = t + row_h / 6, pb = b - row_h / 6;
            fill(pl, pt, pr, pb, on ? RGB(60, 10, 12) : dark);
            fill(pl, pt, pr, pt + u, on ? gold : RGB(40, 70, 80));
            const int a = std::max(3, (pb - pt) / 3);
            auto tri = [&](int cx, int dir) {
                for (int i = 0; i < a; ++i) fill(cx + (dir < 0 ? a - i : i), (pt + pb) / 2 - i, cx + (dir < 0 ? a - i : i) + 1, (pt + pb) / 2 + i + 1, on ? gold : dim);
            };
            if (on) { tri(pl + m / 2, -1); tri(pr - m / 2 - a, 1); }
            text({pl + m + a, pt + (pb - pt) / 6, pr - m - a, pb - (pb - pt) / 6}, r.value, false, on ? white : gold, on ? RGB(60, 10, 12) : dark, DT_CENTER);
        } else if (r.kind == BoardRow::Kind::Submenu) {  // chevron
            const int cx = rr - m * 2, cy = (t + b) / 2, a = std::max(3, row_h / 5);
            for (int i = 0; i < a; ++i) { fill(cx + i, cy - a + i, cx + i + u, cy - a + i + u, on ? gold : steel); fill(cx + i, cy + a - i, cx + i + u, cy + a - i + u, on ? gold : steel); }
        } else if (!r.value.empty()) {
            text({rr - value_w, t + row_h / 4, rr - m, b - row_h / 4}, r.value, false, on ? white : gold, plate, DT_RIGHT);
        }
    }
    if (scroll) {   // scroll track and thumb, MORE markers
        const int bx = list_r - bar_w, bt = body_t, bb = body_t + visible * (row_h + gap) - gap;
        fill(bx, bt, list_r, bb, ink);
        const int th = std::max(row_h, (bb - bt) * visible / total), tt = bt + (bb - bt - th) * first / std::max(1, total - visible);
        fill(bx + 1, tt, list_r - 1, tt + th, gold);
        if (first > 0) text({list_l, body_t - m + 1, list_r - bar_w, body_t - 1}, "MORE ABOVE", false, steel, dark, DT_CENTER);
        if (first + visible < total) text({list_l, bb + 1, list_r - bar_w, bb + m - 1}, "MORE BELOW", false, steel, dark, DT_CENTER);
    }

    // Detail card: icon, the selected row, its value and help.
    fill(card_l + u, body_t + u, card_r + u, body_b + u, ink);
    fill(card_l, body_t, card_r, body_b, steel);
    fill(card_l + u, body_t + u, card_r - u, body_b - u, purple);
    const BoardRow* cur = sel < total ? &v.rows[std::size_t(sel)] : nullptr;
    const int cwid = card_r - card_l;
    const int big = std::max(9, std::min(cwid / 4, (body_b - body_t) / 5) / 9 * 9);
    const BoardIcon ci = cur && cur->icon != BoardIcon::None ? cur->icon : v.icon;
    const int iy = body_t + m * 2;
    fill(card_l + (cwid - big) / 2 - m, iy - m / 2, card_l + (cwid + big) / 2 + m, iy + big + m / 2, dark);
    draw_board_icon(dc, ci, card_l + (cwid - big) / 2, iy, big, gold, RGB(255, 240, 180));
    int cy = iy + big + m * 2;
    if (cur) {
        const int lh = std::max(16, row_h);
        text({card_l + m, cy, card_r - m, cy + lh}, cur->label, true, gold, purple, DT_CENTER);
        cy += lh + m / 2;
        const std::string val = !cur->enabled ? cur->reason : cur->value;
        if (!val.empty()) {
            fill(card_l + m * 2, cy, card_r - m * 2, cy + lh, dark);
            text({card_l + m * 3, cy + lh / 6, card_r - m * 3, cy + lh - lh / 6}, val, false, cur->enabled ? white : dim, dark, DT_CENTER);
            cy += lh + m;
        }
    }
    const std::string help = v.status.empty() ? v.help : v.status;
    const int hl = std::max(12, row_h * 3 / 4);
    for (const auto& line : board_wrap(help, 26)) {
        if (cy + hl > body_b - m) break;
        text({card_l + m, cy, card_r - m, cy + hl}, line, false, v.status.empty() ? RGB(200, 216, 214) : gold, purple, DT_CENTER);
        cy += hl + u;
    }
    // Selected row's live preview (e.g. crosshair), in the card space below the help text.
    if (decorate && cur && !cur->tag.empty() && body_b - m - (cy + m) >= 16)
        decorate(dc, cur->tag, RECT{card_l + m * 2, cy + m, card_r - m * 2, body_b - m});

    // Prompt footer.
    fill(x0 + u, y1 - foot - u, x1 - u, y1 - u, ink);
    fill(x0 + u, y1 - foot - u, x1 - u, y1 - foot, gold);
    text({x0 + m, y1 - foot + foot / 5, x1 - m, y1 - foot / 5 - u}, v.footer, false, white, ink, DT_CENTER);
}

}  // namespace stv::host
