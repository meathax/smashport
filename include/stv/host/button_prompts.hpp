#pragma once
// Button prompts for every menu hint, in the game's pixel style: Xbox One, PlayStation 5 and
// keyboard glyphs drawn procedurally (original port art, no console artwork files), with a
// tiny built-in 3x5 pixel font so any renderer (GDI menu font, in-game canvases) can use them.
//
// Markup inside hint text:  {PAD}  or  {PAD:KEYS}
//   PAD  : A B X Y  LB RB LT RT  START SELECT  UD LR DPAD  LS RS
//          (Xbox names; PlayStation shows cross / circle / square / triangle, L1 R1 L2 R2,
//          OPTIONS / CREATE)
//   KEYS : keyboard keycaps, '/'-separated (ENTER, ESC, BKSP, PGUP, F1, Q, UP, DOWN, LEFT,
//          RIGHT, UD, LR, ARROWS ...). Omitted -> the action's usual key (A ENTER, B ESC,
//          UD/LR/DPAD arrows, START F1, LB Q, RB E, LT PGUP, RT PGDN, X/Y none).
// The device shown follows active(): the host sets it from the setting (AUTO follows the
// last device touched; pads report their family through SDL) and defaults to Xbox.
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace stv::host::prompts {

enum class Device : std::uint8_t { Keyboard, Xbox, PlayStation };
inline Device& active() { static Device d = Device::Xbox; return d; }
inline const char* style_name(int s) {
    static constexpr const char* k[4] = {"AUTO", "XBOX", "PLAYSTATION", "KEYBOARD"};
    return k[std::clamp(s, 0, 3)];
}

struct Token { std::string pad, keys; };

// Parses a {..} token starting at text[i] == '{'. end = index past '}'.
inline bool parse(const std::string& text, std::size_t i, Token& t, std::size_t& end) {
    if (i >= text.size() || text[i] != '{') return false;
    const std::size_t close = text.find('}', i);
    if (close == std::string::npos || close - i > 40) return false;
    const std::string body = text.substr(i + 1, close - i - 1);
    const std::size_t colon = body.find(':');
    t.pad = body.substr(0, colon);
    t.keys = colon == std::string::npos ? "" : body.substr(colon + 1);
    for (auto* s : {&t.pad, &t.keys}) for (char& c : *s) if (c >= 'a' && c <= 'z') c = char(c - 'a' + 'A');
    static constexpr const char* kPads[] = {"A", "B", "X", "Y", "LB", "RB", "LT", "RT", "START", "SELECT",
                                            "UD", "LR", "DPAD", "LS", "RS"};
    bool known = false;
    for (auto* p : kPads) known |= t.pad == p;
    if (!known) return false;
    if (colon == std::string::npos) {
        if (t.pad == "A") t.keys = "ENTER";
        else if (t.pad == "B") t.keys = "ESC";
        else if (t.pad == "UD") t.keys = "UD";
        else if (t.pad == "LR") t.keys = "LR";
        else if (t.pad == "DPAD") t.keys = "ARROWS";
        else if (t.pad == "START") t.keys = "F1";
        else if (t.pad == "LB") t.keys = "Q";
        else if (t.pad == "RB") t.keys = "E";
        else if (t.pad == "LT") t.keys = "PGUP";
        else if (t.pad == "RT") t.keys = "PGDN";
    }
    end = close + 1;
    return true;
}

inline std::vector<std::string> split_keys(const std::string& keys) {
    std::vector<std::string> out;
    std::size_t a = 0;
    while (a <= keys.size() && !keys.empty()) {
        const std::size_t b = keys.find('/', a);
        out.push_back(keys.substr(a, b == std::string::npos ? std::string::npos : b - a));
        if (b == std::string::npos) break;
        a = b + 1;
    }
    return out;
}

// Plain-text label of a token for the active device (fallback renderers, logs, tests).
inline std::string label(const Token& t, Device d) {
    if (d == Device::Keyboard) {
        std::string s;
        for (const auto& k : split_keys(t.keys)) s += (s.empty() ? "" : "/") + k;
        return s;
    }
    if (d == Device::PlayStation) {
        static const std::pair<const char*, const char*> ps[] = {
            {"A", "CROSS"}, {"B", "CIRCLE"}, {"X", "SQUARE"}, {"Y", "TRIANGLE"}, {"LB", "L1"}, {"RB", "R1"},
            {"LT", "L2"}, {"RT", "R2"}, {"START", "OPTIONS"}, {"SELECT", "CREATE"}, {"LS", "L3"}, {"RS", "R3"}};
        for (const auto& [x, p] : ps) if (t.pad == x) return p;
    }
    if (t.pad == "START") return "MENU";
    if (t.pad == "SELECT") return "VIEW";
    if (t.pad == "UD" || t.pad == "LR" || t.pad == "DPAD") return "D-PAD";
    return t.pad;
}
inline std::string plain(const std::string& text, Device d = active()) {
    std::string out;
    for (std::size_t i = 0; i < text.size();) {
        Token t;
        std::size_t end = 0;
        if (text[i] == '{' && parse(text, i, t, end)) {
            const std::string l = label(t, d);
            if (!l.empty()) out += l;
            i = end;
        } else out += text[i++];
    }
    return out;
}

// ---- icons: 0x00RRGGBB pixels, kNone = transparent
inline constexpr std::uint32_t kNone = 0xff000000u;
struct Icon {
    int w = 0, h = 0;
    std::vector<std::uint32_t> px;
    void init(int w_, int h_) { w = w_; h = h_; px.assign(std::size_t(w) * std::size_t(h), kNone); }
    void put(int x, int y, std::uint32_t c) { if (x >= 0 && y >= 0 && x < w && y < h) px[std::size_t(y) * w + x] = c; }
    std::uint32_t at(int x, int y) const { return x >= 0 && y >= 0 && x < w && y < h ? px[std::size_t(y) * w + x] : kNone; }
};

// 3x5 pixel letters for button and key labels (rows top to bottom, bit 2 = left column).
inline const std::uint8_t* glyph3x5(char c) {
    static constexpr std::uint8_t kAlpha[26][5] = {
        {2,5,7,5,5},{6,5,6,5,6},{3,4,4,4,3},{6,5,5,5,6},{7,4,6,4,7},{7,4,6,4,4},{3,4,5,5,3},{5,5,7,5,5},
        {7,2,2,2,7},{1,1,1,5,2},{5,5,6,5,5},{4,4,4,4,7},{5,7,5,5,5},{5,7,7,5,5},{2,5,5,5,2},{6,5,6,4,4},
        {2,5,5,7,3},{6,5,6,5,5},{3,4,2,1,6},{7,2,2,2,2},{5,5,5,5,7},{5,5,5,5,2},{5,5,7,7,5},{5,5,2,5,5},
        {5,5,2,2,2},{7,1,2,4,7}};
    static constexpr std::uint8_t kDigit[10][5] = {
        {7,5,5,5,7},{2,6,2,2,7},{6,1,2,4,7},{6,1,2,1,6},{5,5,7,1,1},{7,4,6,1,6},{3,4,7,5,7},{7,1,2,2,2},
        {7,5,7,5,7},{7,5,7,1,6}};
    static constexpr std::uint8_t kDash[5] = {0,0,7,0,0};
    if (c >= 'A' && c <= 'Z') return kAlpha[c - 'A'];
    if (c >= '0' && c <= '9') return kDigit[c - '0'];
    if (c == '-') return kDash;
    return nullptr;
}
inline int text3x5_width(const std::string& s, int k) { return s.empty() ? 0 : int(s.size()) * 4 * k - k; }
inline void text3x5(Icon& ic, const std::string& s, int x, int y, int k, std::uint32_t col) {
    for (char c : s) {
        if (const auto* g = glyph3x5(c))
            for (int r = 0; r < 5; ++r) for (int b = 0; b < 3; ++b)
                if (g[r] & (4 >> b)) for (int j = 0; j < k; ++j) for (int i = 0; i < k; ++i) ic.put(x + b * k + i, y + r * k + j, col);
        x += 4 * k;
    }
}

namespace detail {
inline constexpr std::uint32_t kBody = 0x23272du, kBodyHi = 0x3a404au, kRim = 0x0b0d10u, kWhite = 0xf2f2eeu;
inline void disc(Icon& ic, int d, std::uint32_t body, std::uint32_t rim) {
    const double r = d / 2.0;
    for (int y = 0; y < d; ++y)
        for (int x = 0; x < d; ++x) {
            const double dx = x + .5 - r, dy = y + .5 - r, q = dx * dx + dy * dy;
            if (q <= r * r) ic.put(x, y, q >= (r - 1) * (r - 1) ? rim : (dy < -r / 3 && q < (r - 2) * (r - 2) ? kBodyHi : body));
        }
}
inline void pill(Icon& ic, int w, int h, std::uint32_t body, std::uint32_t rim, bool trigger = false) {
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const bool corner = (y == 0 || y == h - 1) && (x == 0 || x == w - 1);
            const bool tcorner = trigger && y < 2 && (x < 2 - y || x > w - 3 + y);
            if (corner || tcorner) continue;
            const bool edge = x == 0 || y == 0 || x == w - 1 || y == h - 1 || (trigger && y == 1 && (x == 1 || x == w - 2));
            ic.put(x, y, edge ? rim : (y < h / 3 ? kBodyHi : body));
        }
}
inline void arrow(Icon& ic, int cx, int cy, int dir, int s, std::uint32_t c) {   // dir 0 up 1 down 2 left 3 right
    for (int i = 0; i < s; ++i)
        for (int j = -i; j <= i; ++j) {
            if (dir == 0) ic.put(cx + j, cy - s / 2 + i, c);
            if (dir == 1) ic.put(cx + j, cy + s / 2 - i, c);
            if (dir == 2) ic.put(cx - s / 2 + i, cy + j, c);
            if (dir == 3) ic.put(cx + s / 2 - i, cy + j, c);
        }
}
inline Icon keycap(const std::string& key, int h) {
    const int k = h >= 16 ? 2 : 1;
    Icon ic;
    const bool arrowkey = key == "UP" || key == "DOWN" || key == "LEFT" || key == "RIGHT";
    const int inner = arrowkey ? 5 * k : text3x5_width(key, k);
    ic.init(std::max(h, inner + 4 * k + 2), h);
    const int w = ic.w;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            if ((y == 0 || y == h - 1) && (x == 0 || x == w - 1)) continue;
            const bool edge = x == 0 || y == 0 || x == w - 1 || y == h - 1;
            ic.put(x, y, edge ? 0x14161au : y >= h - 1 - k ? 0x8d887cu : y <= k ? 0xfffdf4u : 0xe4dfd0u);
        }
    const std::uint32_t ink = 0x1c1e24u;
    const int ty = (h - 1 - k - 5 * k) / 2 + 1;
    if (arrowkey) {
        const int d = key == "UP" ? 0 : key == "DOWN" ? 1 : key == "LEFT" ? 2 : 3;
        arrow(ic, w / 2, (h - k) / 2, d, 3 * k, ink);
    } else text3x5(ic, key, (w - inner) / 2, ty, k, ink);
    return ic;
}
inline void append(Icon& out, const Icon& part, int gap) {
    if (!out.w) { out = part; return; }
    Icon n;
    n.init(out.w + gap + part.w, std::max(out.h, part.h));
    for (int y = 0; y < out.h; ++y) for (int x = 0; x < out.w; ++x) n.put(x, y + (n.h - out.h) / 2, out.at(x, y));
    for (int y = 0; y < part.h; ++y) for (int x = 0; x < part.w; ++x) n.put(out.w + gap + x, y + (n.h - part.h) / 2, part.at(x, y));
    out = std::move(n);
}
}  // namespace detail

// The glyph of one token for device d, h pixels tall (9 beside small text, 16 beside large).
inline Icon icon(const Token& t, Device d, int h) {
    using namespace detail;
    const int k = h >= 16 ? 2 : 1;
    Icon ic;
    if (d == Device::Keyboard) {
        for (const auto& key : split_keys(t.keys)) {
            if (key == "UD") { append(ic, keycap("UP", h), k); append(ic, keycap("DOWN", h), k); }
            else if (key == "LR") { append(ic, keycap("LEFT", h), k); append(ic, keycap("RIGHT", h), k); }
            else if (key == "ARROWS") for (const char* a : {"LEFT", "UP", "DOWN", "RIGHT"}) append(ic, keycap(a, h), k);
            else if (!key.empty()) append(ic, keycap(key, h), k);
        }
        return ic;
    }
    const bool ps = d == Device::PlayStation;
    const std::string& p = t.pad;
    if (p == "A" || p == "B" || p == "X" || p == "Y") {
        ic.init(h, h);
        if (!ps) {   // Xbox One: dark button, coloured rim and letter
            const std::uint32_t col = p == "A" ? 0x5fd23cu : p == "B" ? 0xf0463cu : p == "X" ? 0x3c8cffu : 0xf7c623u;
            disc(ic, h, kBody, col);
            text3x5(ic, p, (h - 3 * k) / 2, (h - 5 * k) / 2, k, col);
        } else {     // PlayStation 5: dark button, grey rim, coloured symbol
            disc(ic, h, kBody, 0x7d828cu);
            const int c0 = h / 2, r = std::max(2, h / 2 - 2 * k);
            if (p == "A") {   // cross
                const std::uint32_t col = 0x92b8ffu;
                for (int i = -r; i <= r; ++i) for (int w = 0; w < k; ++w) { ic.put(c0 + i + w, c0 + i, col); ic.put(c0 + i + w, c0 - i, col); }
            } else if (p == "B") {   // circle
                const std::uint32_t col = 0xff6b7au;
                for (int y = -r; y <= r; ++y) for (int x = -r; x <= r; ++x) {
                    const int q = x * x + y * y;
                    if (q <= r * r + r / 2 && q > (r - k) * (r - k)) ic.put(c0 + x, c0 + y, col);
                }
            } else if (p == "X") {   // square
                const std::uint32_t col = 0xf09ad2u;
                for (int i = -r; i <= r; ++i) for (int w = 0; w < k; ++w) {
                    ic.put(c0 + i, c0 - r + w, col); ic.put(c0 + i, c0 + r - w, col);
                    ic.put(c0 - r + w, c0 + i, col); ic.put(c0 + r - w, c0 + i, col);
                }
            } else {   // triangle
                const std::uint32_t col = 0x3fe0b4u;
                for (int y = 0; y <= 2 * r; ++y) {
                    const int half = y / 2;
                    for (int w = 0; w < k; ++w) { ic.put(c0 - half + w, c0 - r + y, col); ic.put(c0 + half - w, c0 - r + y, col); }
                }
                for (int x = -r; x <= r; ++x) for (int w = 0; w < k; ++w) ic.put(c0 + x, c0 + r - w, col);
            }
        }
        return ic;
    }
    if (p == "LB" || p == "RB" || p == "LT" || p == "RT") {
        const std::string text = ps ? std::string(1, p[0]) + (p[1] == 'B' ? "1" : "2") : p;
        const int w = text3x5_width(text, k) + 6 * k;
        ic.init(w, h);
        pill(ic, w, h, kBody, kRim, p[1] == 'T');
        text3x5(ic, text, (w - text3x5_width(text, k)) / 2, (h - 5 * k) / 2 + (p[1] == 'T' ? 1 : 0), k, kWhite);
        return ic;
    }
    if (p == "START" || p == "SELECT") {
        const int w = ps ? h + 2 * k : h;
        ic.init(w, h);
        if (ps) pill(ic, w, h, kBody, kRim); else disc(ic, h, kBody, kRim);
        const int cx = w / 2, cy = h / 2;
        if (p == "START") {   // menu: three lines
            for (int l = -1; l <= 1; ++l) for (int x = -2 * k; x <= 2 * k; ++x) for (int w2 = 0; w2 < k; ++w2) ic.put(cx + x, cy + l * 2 * k + w2 - (k - 1), kWhite);
        } else if (!ps) {     // view: two overlapping windows
            for (int i = 0; i <= 3 * k; ++i) { ic.put(cx - 2 * k + i, cy - 2 * k, kWhite); ic.put(cx - 2 * k, cy - 2 * k + i, kWhite); }
            for (int i = 0; i <= 3 * k; ++i) { ic.put(cx - k + i, cy + k, kWhite); ic.put(cx + 2 * k, cy - k + i, kWhite);
                                              ic.put(cx - k + i, cy - k, kWhite); ic.put(cx - k, cy - k + i, kWhite); }
        } else {              // create: three short rays
            for (int i = 0; i < 2 * k; ++i) { ic.put(cx - 2 * k + i, cy - 2 * k + i, kWhite); ic.put(cx, cy - 2 * k + i, kWhite); ic.put(cx + 2 * k - i, cy - 2 * k + i, kWhite); }
        }
        return ic;
    }
    if (p == "UD" || p == "LR" || p == "DPAD") {   // cross-shaped pad, the used arms lit
        ic.init(h, h);
        const int a = std::max(3, h / 3 + (h / 3) % 2 - (h % 2 ? 0 : 1)), o = (h - a) / 2;
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < h; ++x) {
                const bool in = (x >= o && x < o + a) || (y >= o && y < o + a);
                if (!in) continue;
                const bool edge = (x == o || x == o + a - 1 || y == o || y == o + a - 1 || x == 0 || y == 0 || x == h - 1 || y == h - 1)
                                  && !((x > o && x < o + a - 1) && (y > o && y < o + a - 1));
                ic.put(x, y, edge ? kRim : 0x5b616cu);
            }
        const bool ud = p != "LR", lr = p != "UD";
        const int cx = h / 2, cy = h / 2, s = std::max(1, a / 2);
        const std::uint32_t lit = kWhite, dim = 0x30343bu;
        arrow(ic, cx, o / 2 + 1, 0, s, ud ? lit : dim); arrow(ic, cx, h - 2 - o / 2, 1, s, ud ? lit : dim);
        arrow(ic, o / 2 + 1, cy, 2, s, lr ? lit : dim); arrow(ic, h - 2 - o / 2, cy, 3, s, lr ? lit : dim);
        return ic;
    }
    // sticks
    ic.init(h, h);
    disc(ic, h, kBody, kRim);
    for (int y = 0; y < h; ++y) for (int x = 0; x < h; ++x) {
        const double dx = x + .5 - h / 2.0, dy = y + .5 - h / 2.0, q = dx * dx + dy * dy, r = h / 2.0 - 2.5;
        if (q <= r * r && q >= (r - 1) * (r - 1)) ic.put(x, y, kBodyHi);
    }
    const std::string l = ps ? (p == "LS" ? "L" : "R") : (p == "LS" ? "L" : "R");
    text3x5(ic, l, (h - 3 * k) / 2, (h - 5 * k) / 2, k, kWhite);
    return ic;
}

}  // namespace stv::host::prompts
