// Global online leaderboards for the Windows player: retail score capture,
// navigation state and the GDI browser screen. Network I/O lives in the
// shared recomp client (third_party/recomp_leaderboard).
#pragma once
#include <windows.h>
#include "rl_leaderboard.hpp"
#include "stv/host/arcade_menu_win.hpp"
#include "stv/host/arcade_scores.hpp"
#include "stv/host/pad.hpp"
#include "stv/host/replay_proof.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <deque>
#include <functional>
#include <set>
#include <string>
#include <vector>

namespace stv::host {

// ---------------------------------------------------------------- score capture
// The retail table reader lives in arcade_scores.hpp (shared with the replay verifier).

// Reports entries the retail game has just inserted. The first observation of
// a profile is a baseline. Both players' initials entries can time out on the
// same frame, so up to two new entries at once are real; more than that (table
// reset, CMOS load or profile/online image swap) is re-baselined instead of
// being reported, so factory/default tables are never uploaded.
class ArcadeScoreWatch {
    static constexpr std::size_t kMaxPlayers = 2;
    std::set<ArcadeScore> previous_, seen_;
    bool primed_ = false;
public:
    void reset() { previous_.clear(); seen_.clear(); primed_ = false; }
    std::vector<ArcadeScore> update(const std::vector<std::uint16_t>& cmos) {
        auto now = arcade_score_records(cmos);
        std::vector<ArcadeScore> fresh;
        if (now == previous_) return fresh;
        std::set<std::array<unsigned char, 8>> distinct;
        for (const auto& s : now)
            if (!previous_.count(s) && !seen_.count(s)) distinct.insert(s.raw);
        if (primed_ && distinct.size() <= kMaxPlayers)
            for (const auto& raw : distinct)
                for (const auto& s : now)
                    if (s.raw == raw) { fresh.push_back(s); break; }
        for (const auto& s : now) seen_.insert(s);
        previous_ = std::move(now);
        primed_ = true;
        return fresh;
    }
};

// ---------------------------------------------------------------- navigation
// The Widescreen board is derived from the ruleset ("wide" + kWidescreenRuleset),
// so a ruleset bump moves to a fresh board automatically; the Worker accepts
// any "wideN" whose replay proof carries ruleset N. Ruleset 14 ("wide14": final
// Widescreen balance pass — unlocked robot wave counts, higher crowd caps,
// fixed 6-bar GETCNT variant ammo, progressive boss armor, tightened par and
// skill bonuses) follows ruleset 13 ("wide13": 280 crazy.md catalogue variants),
// ruleset 12 ("wide12": per-floor/game DOUBLE MONEY re-roll), ruleset 11
// ("wide11": retail extra-man drops), ruleset 10 ("wide10": money rooms,
// later chaser, encore seasons), ruleset 9 ("wide9": spaced pickups), and
// "wide8". Retired "wide" (v1.0.0-v1.0.4), "wide2"
// (v1.0.5-v1.0.8), "wide3" (crowd rebalance), "wide4" (always-on variants),
// "wide5" (pressure rebalance), "wide6" (equal drops) and "wide7" (final
// pressure pass, retail kill points) keep earlier scores.
struct LeaderboardBoardName { char text[8]; };
constexpr LeaderboardBoardName widescreen_board_name(unsigned ruleset) {
    LeaderboardBoardName b{{'w', 'i', 'd', 'e'}};
    int i = 4;
    if (ruleset >= 10) b.text[i++] = char('0' + ruleset / 10 % 10);
    b.text[i++] = char('0' + ruleset % 10);
    b.text[i] = 0;
    return b;
}
static_assert(kWidescreenRuleset >= 2 && kWidescreenRuleset < 100, "Widescreen board name needs a two-digit ruleset");
inline constexpr LeaderboardBoardName kWidescreenBoard = widescreen_board_name(kWidescreenRuleset);
// Build label sent with every submission. The Worker accepts scores only from
// the release labels listed in its GAMES "versions" rule, so bump this with
// each public release and add the new label there before publishing.
inline constexpr const char* kLeaderboardClientVersion = "l8-player-1.0.10";
inline constexpr const char* kLeaderboardBoards[2] = {"arcade", kWidescreenBoard.text};
inline constexpr const char* kLeaderboardBoardLabels[2] = {"ARCADE  4:3", "WIDESCREEN  16:9"};
inline constexpr const char* kLeaderboardPeriods[3] = {"all", "week", "day"};
inline constexpr const char* kLeaderboardPeriodLabels[3] = {"ALL TIME", "LAST 7 DAYS", "LAST 24 HOURS"};

enum class LeaderboardInput { Up, Down, Left, Right, PageUp, PageDown, Home, End,
                              PrevPeriod, NextPeriod, FindMe, Refresh, Back };

struct LeaderboardNav {
    int board = 0, period = 0;
    int selected = 0, top = 0;
    int total = 0;     // rows available on the server (-1 = unknown)
    int visible = 10;  // rows the last draw could show
    bool find_me = false;
    bool refresh = false;

    void reset_view() { selected = top = 0; find_me = false; }
    void clamp() {
        const int count = std::max(0, total);
        selected = count ? std::clamp(selected, 0, count - 1) : 0;
        const int view = std::max(1, visible);
        if (selected < top) top = selected;
        if (selected >= top + view) top = selected - view + 1;
        top = std::clamp(top, 0, std::max(0, count - view));
    }
    // Returns false when the screen should close.
    bool apply(LeaderboardInput in) {
        const int view = std::max(1, visible);
        switch (in) {
        case LeaderboardInput::Up: --selected; break;
        case LeaderboardInput::Down: ++selected; break;
        case LeaderboardInput::PageUp: selected -= view; top -= view; break;
        case LeaderboardInput::PageDown: selected += view; top += view; break;
        case LeaderboardInput::Home: selected = top = 0; break;
        case LeaderboardInput::End: selected = std::max(0, total - 1); break;
        case LeaderboardInput::Left: case LeaderboardInput::Right:
            board ^= 1; reset_view(); break;
        case LeaderboardInput::PrevPeriod: period = (period + 2) % 3; reset_view(); break;
        case LeaderboardInput::NextPeriod: period = (period + 1) % 3; reset_view(); break;
        case LeaderboardInput::FindMe: find_me = true; break;
        case LeaderboardInput::Refresh: refresh = true; break;
        case LeaderboardInput::Back: return false;
        }
        clamp();
        return true;
    }
};

inline bool leaderboard_key(WPARAM vk, LeaderboardInput& out) {
    switch (vk) {
    case VK_UP: out = LeaderboardInput::Up; return true;
    case VK_DOWN: out = LeaderboardInput::Down; return true;
    case VK_LEFT: out = LeaderboardInput::Left; return true;
    case VK_RIGHT: out = LeaderboardInput::Right; return true;
    case VK_PRIOR: out = LeaderboardInput::PageUp; return true;
    case VK_NEXT: out = LeaderboardInput::PageDown; return true;
    case VK_HOME: out = LeaderboardInput::Home; return true;
    case VK_END: out = LeaderboardInput::End; return true;
    case 'Q': out = LeaderboardInput::PrevPeriod; return true;
    case 'E': case VK_TAB: case VK_RETURN: out = LeaderboardInput::NextPeriod; return true;
    case 'F': case 'Y': out = LeaderboardInput::FindMe; return true;
    case 'R': case VK_F5: out = LeaderboardInput::Refresh; return true;
    case VK_ESCAPE: case VK_BACK: out = LeaderboardInput::Back; return true;
    default: return false;
    }
}

// Pad buttons the shared menu router does not translate (A/B/X and the
// directions arrive as menu keys). LB/RB period, LT/RT page, Y find me.
inline int leaderboard_pad(std::uint32_t fresh, LeaderboardInput* out) {
    int n = 0;
    if (fresh & PadLB) out[n++] = LeaderboardInput::PrevPeriod;
    if (fresh & PadRB) out[n++] = LeaderboardInput::NextPeriod;
    if (fresh & PadLT) out[n++] = LeaderboardInput::PageUp;
    if (fresh & PadRT) out[n++] = LeaderboardInput::PageDown;
    if (fresh & PadY) out[n++] = LeaderboardInput::FindMe;
    return n;
}

inline std::string leaderboard_score_text(std::uint64_t score) {
    std::string digits = std::to_string(score), out;
    for (std::size_t i = 0; i < digits.size(); ++i) {
        if (i && (digits.size() - i) % 3 == 0) out.push_back(',');
        out.push_back(digits[i]);
    }
    return out;
}

inline std::string leaderboard_age_text(std::int64_t then, std::int64_t now) {
    const std::int64_t age = std::max<std::int64_t>(0, now - then);
    if (age < 60) return "JUST NOW";
    if (age < 3600) return std::to_string(age / 60) + "M AGO";
    if (age < 86400) return std::to_string(age / 3600) + "H AGO";
    if (age < 7 * 86400) return std::to_string(age / 86400) + "D AGO";
    std::time_t t = std::time_t(then);
    std::tm tm{};
    if (gmtime_s(&tm, &t)) return "";
    static const char* months[] = {"JAN","FEB","MAR","APR","MAY","JUN","JUL","AUG","SEP","OCT","NOV","DEC"};
    char text[24];
    std::snprintf(text, sizeof text, "%02d %s %04d", tm.tm_mday, months[tm.tm_mon % 12], tm.tm_year + 1900);
    return text;
}

// ---------------------------------------------------------------- board renderer
// The leaderboard as a minimal game-show board in the style of the Options and Compendium
// screens: marquee header, mode plates, period pills and a centred ranking list (medals for the
// podium, a cyan stripe on the player's own row, a green dot on verified runs). Original port art.
struct LeaderboardView {
    int board = 0, period = 0, total = -1, top = 0, selected = 0;
    bool configured = false, offline = false, loading = false, have_me = false, status_warn = false;
    rl::lb::MyRank me;
    std::string me_pid, status, pending;
    std::int64_t now = 0;
    std::function<const rl::lb::Row*(int)> row;   // null when the entry is not loaded
};

// Draws the board; returns how many ranking rows fit.
inline int draw_leaderboard_board(HDC dc, int cw, int ch, const ArcadeMenuFont* font, const LeaderboardView& v,
                                  unsigned long long ms) {
    auto fill = [&](int l, int t, int r, int b, COLORREF c) {
        RECT box{l, t, r, b};
        SetDCBrushColor(dc, c);
        FillRect(dc, &box, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    };
    HFONT gdi = nullptr;
    int gdi_height = 0;
    auto text = [&](RECT r, const std::string& s, bool large, COLORREF ink, COLORREF paper, UINT align = DT_LEFT) {
        if (s.empty() || r.right <= r.left || r.bottom <= r.top) return;
        if (font) { font->draw(dc, r, s, large, ink, paper, align); return; }
        const int h = std::max(8, int(r.bottom - r.top));
        if (!gdi || gdi_height != h) {
            if (gdi) DeleteObject(gdi);
            gdi = CreateFontW(-h, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                              CLIP_DEFAULT_PRECIS, NONANTIALIASED_QUALITY, FIXED_PITCH | FF_MODERN, L"Terminal");
            gdi_height = h;
        }
        const HGDIOBJ old = SelectObject(dc, gdi);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, ink);
        DrawTextA(dc, s.c_str(), int(s.size()), &r, align | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
        SelectObject(dc, old);
    };
    const COLORREF steel = RGB(84, 159, 158), dark = RGB(9, 21, 30), red = RGB(127, 26, 28), hot = RGB(170, 36, 34);
    const COLORREF gold = RGB(255, 212, 78), white = RGB(236, 240, 232), ink = RGB(4, 8, 12), slate = RGB(18, 34, 46);
    const COLORREF slate2 = RGB(22, 40, 54), dim = RGB(96, 112, 120), cyan = RGB(106, 204, 221);
    const COLORREF bulb_on = RGB(255, 250, 220), bulb_off = RGB(200, 110, 30), silver = RGB(205, 214, 222);
    const COLORREF bronze = RGB(214, 140, 76), mine = RGB(14, 70, 80), green = RGB(96, 208, 128);
    const COLORREF pale = RGB(255, 240, 180), maroon = RGB(60, 10, 12);
    auto medal_of = [&](int rank) { return rank == 1 ? gold : rank == 2 ? silver : bronze; };
    const bool blink = ((ms / 450) & 1) != 0;

    fill(0, 0, cw, ch, RGB(5, 9, 16));
    // Board frame: centred, a shadow, steel rim, dark face.
    const int bw = std::min(cw - 24, std::max(std::min(cw - 24, 560), cw * 70 / 100));
    const int bh = std::min(ch - 24, std::max(std::min(ch - 24, 400), ch * 92 / 100));
    const int x0 = (cw - bw) / 2, y0 = (ch - bh) / 2, x1 = x0 + bw, y1 = y0 + bh;
    const int u = std::max(1, bh / 270);
    fill(x0 + 3 * u, y0 + 3 * u, x1 + 3 * u, y1 + 3 * u, ink);
    fill(x0, y0, x1, y1, steel);
    fill(x0 + u, y0 + u, x1 - u, y1 - u, dark);

    // Marquee header: chasing bulbs and the title between two trophies.
    const int head = std::max(32, bh / 9);
    fill(x0 + u, y0 + u, x1 - u, y0 + head, red);
    fill(x0 + u, y0 + head, x1 - u, y0 + head + u, gold);
    const int bulb = std::max(2, head / 11), step = bulb * 3, chase = int(ms / 110);
    for (int i = 0, bx = x0 + 2 * u + bulb; bx < x1 - 2 * u - bulb; ++i, bx += step) {
        fill(bx, y0 + u + bulb / 2, bx + bulb, y0 + u + bulb / 2 + bulb, (i + chase) % 3 == 0 ? bulb_on : bulb_off);
        fill(bx, y0 + head - bulb - bulb / 2, bx + bulb, y0 + head - bulb / 2, (i + chase + 1) % 3 == 0 ? bulb_on : bulb_off);
    }
    const int title_l = x0 + bw / 6, title_r = x1 - bw / 6;
    text({title_l, y0 + head / 4, title_r, y0 + head * 3 / 4}, "LEADERBOARDS", true, gold, red, DT_CENTER);
    {
        const int tsz = std::max(9, (head / 2) / 9 * 9), ty = y0 + (head - tsz) / 2;
        draw_board_icon(dc, BoardIcon::Trophy, title_l - tsz, ty, tsz, gold, pale);
        draw_board_icon(dc, BoardIcon::Trophy, title_r, ty, tsz, gold, pale);
    }

    const int m = std::max(6, bw / 50);
    const int foot = std::max(18, bh / 16);
    const int list_l = x0 + m * 2, list_r = x1 - m * 2;
    int y = y0 + head + u + m;

    // Mode plates.
    const int tab_h = std::max(18, bh / 13), tab_w = (list_r - list_l - m) / 2;
    for (int i = 0; i < 2; ++i) {
        const int l = list_l + i * (tab_w + m), r = l + tab_w;
        const bool on = i == v.board;
        const COLORREF plate = on ? red : slate;
        fill(l + u, y + u, r + u, y + tab_h + u, ink);
        fill(l, y, r, y + tab_h, plate);
        if (on) { fill(l, y, r, y + u, gold); fill(l, y + tab_h - u, r, y + tab_h, gold); }
        text({l + m, y + tab_h / 5, r - m, y + tab_h * 4 / 5}, i ? "WIDESCREEN" : "ARCADE", true, on ? gold : dim, plate, DT_CENTER);
    }
    y += tab_h + m;

    // Period pills.
    const int pill_h = std::max(14, bh / 22), pill_w = (list_r - list_l - 2 * m) / 3;
    for (int i = 0; i < 3; ++i) {
        const int l = list_l + i * (pill_w + m), r = l + pill_w;
        const bool on = i == v.period;
        if (on) { fill(l, y, r, y + pill_h, cyan); fill(l + u, y + u, r - u, y + pill_h - u, mine); }
        text({l + m, y + pill_h / 5, r - m, y + pill_h * 4 / 5}, kLeaderboardPeriodLabels[i], false, on ? white : dim,
             on ? mine : dark, DT_CENTER);
    }
    y += pill_h + m;

    // Ranking rows as plates: rank (medal on the podium), name, score.
    const int bar_w = std::max(4, m / 3);
    const int rows_r = list_r - bar_w - 2 * u, tw = rows_r - list_l;
    const int rows_t = y, rows_b = y1 - foot - m;
    const int row_h = std::max(14, std::min(bh / 15, (rows_b - rows_t) / 8));
    const int gap = std::max(1, row_h / 8);
    const int visible = std::max(1, (rows_b - rows_t + gap) / (row_h + gap));
    const int count = std::max(0, v.total);
    const int top = std::clamp(v.top, 0, std::max(0, count - visible));
    const int c_rank_r = list_l + tw * 16 / 100, c_name = list_l + tw * 21 / 100, c_score_r = rows_r - m;
    for (int k = 0; k < visible; ++k) {
        const int index = top + k;
        if (v.total >= 0 && index >= v.total) break;
        const rl::lb::Row* r = v.row ? v.row(index) : nullptr;
        const int t = rows_t + k * (row_h + gap), b = t + row_h;
        const bool on = index == v.selected;
        const bool own = r && !v.me_pid.empty() && r->pid == v.me_pid;
        const COLORREF plate = on ? (blink ? hot : red) : (k & 1) ? slate2 : slate;
        fill(list_l, t, rows_r, b, plate);
        if (on) { fill(list_l, t, rows_r, t + u, gold); fill(list_l, b - u, rows_r, b, gold); }
        if (own) fill(list_l, t, list_l + 3 * u, b, cyan);
        const int tt = t + row_h / 6, tb = b - row_h / 6;
        if (!r) {
            text({c_name, tt, c_score_r, tb}, v.loading ? "..." : "-", false, dim, plate);
            continue;
        }
        if (r->rank <= 3) {   // medal plate
            const COLORREF medal = medal_of(r->rank), face = on ? maroon : ink;
            const int ml = list_l + m, mr = c_rank_r;
            fill(ml, t + u * 2, mr, b - u * 2, medal);
            fill(ml + u, t + u * 3, mr - u, b - u * 3, face);
            text({ml + u * 2, tt, mr - u * 2, tb}, std::to_string(r->rank), true, medal, face, DT_CENTER);
        } else {
            text({list_l + m, tt, c_rank_r, tb}, std::to_string(r->rank), false, on ? gold : dim, plate, DT_CENTER);
        }
        text({c_name, tt, c_name + tw * 11 / 100, tb}, r->name, true, on ? gold : own ? cyan : white, plate);
        if (r->verified) {   // the server re-simulated this run's replay and the score matched
            const int d = std::max(3, row_h / 6), dx = c_name + tw * 12 / 100, dy = (t + b) / 2;
            fill(dx, dy - d / 2, dx + d, dy + d / 2 + 1, green);
        }
        text({c_name + tw * 36 / 100, tt, c_score_r, tb}, leaderboard_score_text(r->score), true,
             on ? white : r->rank <= 3 ? medal_of(r->rank) : gold, plate, DT_RIGHT);
    }
    if (v.total == 0 || (v.total < 0 && !v.loading && v.offline)) {
        const int mid = (rows_t + rows_b) / 2;
        const int isz = std::max(9, (row_h * 2) / 9 * 9);
        draw_board_icon(dc, BoardIcon::Trophy, (list_l + rows_r - isz) / 2, mid - isz - m, isz, gold, pale);
        text({list_l, mid, rows_r, mid + row_h}, v.total == 0 ? (v.configured ? "BE THE FIRST!" : "NOT SET UP") : "OFFLINE",
             true, gold, dark, DT_CENTER);
    }
    if (count > visible) {   // scroll track and thumb
        const int bx0 = list_r - bar_w, bb = rows_t + visible * (row_h + gap) - gap;
        fill(bx0, rows_t, list_r, bb, ink);
        const int th = std::max(row_h, (bb - rows_t) * visible / count);
        const int tp = rows_t + (bb - rows_t - th) * top / std::max(1, count - visible);
        fill(bx0 + 1, tp, list_r - 1, tp + th, gold);
    }

    // Footer: the player's rank (or offline) on the left, prompts on the right.
    fill(x0 + u, y1 - foot - u, x1 - u, y1 - u, ink);
    fill(x0 + u, y1 - foot - u, x1 - u, y1 - foot, gold);
    const int ft = y1 - foot + foot / 5, fb = y1 - foot / 5 - u;
    std::string left;
    COLORREF left_ink = cyan;
    if (v.status_warn || (v.configured && v.offline)) { left = "OFFLINE"; left_ink = bronze; }
    else if (v.have_me && v.me.found) left = "YOU  #" + std::to_string(v.me.rank);
    text({x0 + m, ft, x0 + bw * 30 / 100, fb}, left, false, left_ink, ink);
    text({x0 + bw * 30 / 100, ft, x1 - m, fb}, "{LR} MODE  {LB:Q}{RB:E} PERIOD  {Y:F} ME  {B} BACK", false, white, ink, DT_RIGHT);
    if (gdi) DeleteObject(gdi);
    return visible;
}

// ---------------------------------------------------------------- screen
class GlobalLeaderboardScreen {
public:
    LeaderboardNav nav;
    bool is_open() const { return open_; }
    void open(int board) {
        open_ = true;
        nav = {};
        nav.board = board & 1;
        nav.total = -1;
        first_request_ = true;
    }
    void close() { open_ = false; }
    bool input(LeaderboardInput in) {
        if (!nav.apply(in)) { open_ = false; return false; }
        if (in == LeaderboardInput::Left || in == LeaderboardInput::Right ||
            in == LeaderboardInput::PrevPeriod || in == LeaderboardInput::NextPeriod) {
            nav.total = -1;
            first_request_ = true;
        }
        return true;
    }

    // Issue only the requests the current view needs (client throttles repeats).
    void sync(rl::lb::Client& client, std::int64_t now) {
        if (!open_ || !client.configured()) return;
        const std::string board = kLeaderboardBoards[nav.board], period = kLeaderboardPeriods[nav.period];
        const int size = client.page_size();
        const bool force = nav.refresh;
        nav.refresh = false;
        if (first_request_ || force) {
            client.request_rank(board, period, force);
            first_request_ = false;
        }
        rl::lb::MyRank me;
        if (nav.find_me && client.rank(board, period, me)) {
            nav.find_me = false;
            if (me.found) {
                nav.total = std::max(nav.total, me.total);
                nav.selected = me.rank - 1;
                nav.top = nav.selected - nav.visible / 2;
                nav.clamp();
            }
        }
        const int first = (nav.top / size) * size;
        const int last = ((nav.top + nav.visible + 8) / size) * size;
        for (int offset = first; offset <= last; offset += size) {
            if (nav.total >= 0 && offset >= std::max(1, nav.total)) break;
            client.request(board, period, offset, force);
        }
        rl::lb::Page head;
        if (client.page(board, period, 0, head)) {
            nav.total = head.total;
            nav.clamp();
        }
        (void)now;
    }

    void draw(HDC dc, int cw, int ch, const ArcadeMenuFont* font, const rl::lb::Client& client,
              std::int64_t now) {
        if (cw < 160 || ch < 120) return;
        const std::string board = kLeaderboardBoards[nav.board], period = kLeaderboardPeriods[nav.period];
        LeaderboardView v;
        v.board = nav.board; v.period = nav.period; v.total = nav.total; v.top = nav.top; v.selected = nav.selected;
        v.configured = client.configured();
        v.offline = client.offline();
        v.have_me = client.rank(board, period, v.me);
        v.now = now;
        v.me_pid = client.pid();
        const int size = std::max(1, client.page_size());
        // Rows come from the cached pages; the fetch time is taken from the first page shown.
        std::deque<rl::lb::Page> pages;   // stable addresses for returned rows
        std::vector<int> page_offsets;
        std::int64_t fetched = 0;
        auto page_for = [&](int offset) -> const rl::lb::Page* {
            for (std::size_t i = 0; i < page_offsets.size(); ++i)
                if (page_offsets[i] == offset) return pages[i].rows.empty() ? nullptr : &pages[i];
            rl::lb::Page p;
            std::int64_t when = 0;
            if (!client.page(board, period, offset, p, &when)) p.rows.clear();
            else if (!offset || !fetched) fetched = when;
            if (client.loading(board, period, offset)) v.loading = true;
            page_offsets.push_back(offset);
            pages.push_back(std::move(p));
            return pages.back().rows.empty() ? nullptr : &pages.back();
        };
        v.row = [&](int index) -> const rl::lb::Row* {
            const int offset = (index / size) * size;
            const rl::lb::Page* p = page_for(offset);
            const int local = index - offset;
            return p && local >= 0 && local < int(p->rows.size()) ? &p->rows[std::size_t(local)] : nullptr;
        };
        // Touch the visible window first so loading/fetched are known for the status line.
        for (int i = 0; i < std::max(1, nav.visible); ++i) {
            if (nav.total >= 0 && nav.top + i >= nav.total) break;
            (void)v.row(nav.top + i);
        }
        if (!v.configured) { v.status = "OFFLINE BUILD"; v.status_warn = true; }
        else if (v.loading) v.status = "UPDATING ...";
        else if (v.offline) {
            v.status = fetched ? "OFFLINE  -  RANKINGS FROM " + leaderboard_age_text(fetched, now) : "OFFLINE";
            v.status_warn = true;
        } else if (!client.last_error().empty()) { v.status = client.last_error(); v.status_warn = true; }
        else if (fetched) v.status = "ONLINE  -  UPDATED " + leaderboard_age_text(fetched, now);
        if (const auto waiting = client.pending())
            v.pending = std::to_string(waiting) + (waiting == 1 ? " SCORE" : " SCORES") + " WAITING TO UPLOAD";
        nav.visible = draw_leaderboard_board(dc, cw, ch, font, v, GetTickCount64());
        nav.clamp();
    }

private:
    bool open_ = false;
    bool first_request_ = true;
};

}  // namespace stv::host
