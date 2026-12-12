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
#include "stv/host/update_check.hpp"

#include <algorithm>
#include <array>
#include <cmath>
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
// any "wideN" whose replay proof carries ruleset N. Ruleset 20 ("wide20" and the COMPANIONS
// board "comp20": one team-scaling model for solo, co-op and AI companions, 7 December 2026)
// follows ruleset 19 ("wide19": the Insane Widescreen rebalance). Ruleset 18 ("wide18": every enemy
// variant removed from the game, 4 December 2026; enemies are the Ruleset 14 game again) follows ruleset 17 ("wide17": all 96 enemy
// variants live, recipe engine and placed hazards, phase 3) follows ruleset 16 ("wide16": host-owned
// mob tides and Bubble Machine units, enemy variants phase 2) follows ruleset 15
// ("wide15": enemy variants phase 1, newenemies.md), which follows ruleset 14 ("wide14": final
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
struct LeaderboardBoardName { char text[12]; };
constexpr LeaderboardBoardName ruleset_board_name(const char* prefix, unsigned ruleset) {
    LeaderboardBoardName b{};
    int i = 0;
    for (; prefix[i] && i < 8; ++i) b.text[i] = prefix[i];
    if (ruleset >= 10) b.text[i++] = char('0' + ruleset / 10 % 10);
    b.text[i++] = char('0' + ruleset % 10);
    b.text[i] = 0;
    return b;
}
constexpr LeaderboardBoardName widescreen_board_name(unsigned ruleset) { return ruleset_board_name("wide", ruleset); }
static_assert(kWidescreenRuleset >= 2 && kWidescreenRuleset < 100, "Widescreen board name needs a two-digit ruleset");
inline constexpr LeaderboardBoardName kWidescreenBoard = widescreen_board_name(kWidescreenRuleset);
// Ruleset 21 ("wide21"): one Widescreen board for every difficulty and team. Each row carries
// the difficulty the run was played on and how many AI companions fought (LeaderboardRunTag);
// the former COMPANIONS ("compN") and INSANE ("insaneN") boards are retired. Ruleset 22
// ("wide22", 10 December 2026) keeps that board layout for the tank-shot and companion AI changes.
// Worker allowlist token. This was shared across releases and cannot by
// itself identify the executable that produced a historical score.
inline constexpr const char* kLeaderboardClientVersion = "l8-player-1.0.15";
inline constexpr int kLeaderboardBoardCount = 2;
enum : int { kBoardArcade = 0, kBoardWidescreen = 1 };
inline constexpr const char* kLeaderboardBoards[kLeaderboardBoardCount] = {"arcade", kWidescreenBoard.text};
inline constexpr const char* kLeaderboardBoardLabels[kLeaderboardBoardCount] = {"ARCADE  4:3", "WIDESCREEN  16:9"};
inline constexpr const char* kLeaderboardBoardTabs[kLeaderboardBoardCount] = {"ARCADE", "WIDESCREEN"};
inline constexpr const char* kLeaderboardBoardNotes[kLeaderboardBoardCount] = {
    "ORIGINAL 4:3", "16:9  NORMAL / HARD / INSANE"};
inline constexpr const char* kLeaderboardBoardEntry[kLeaderboardBoardCount] = {
    "NO SCORE HERE YET  -  PLAY ARCADE 4:3 TO ENTER",
    "NO SCORE HERE YET  -  PLAY WIDESCREEN TO ENTER"};
// What a Widescreen row says about its run: the difficulty (0 NORMAL, 1 HARD, 2 INSANE) and the
// AI companions that fought (0-4). The leaderboard service has kills, character and deaths
// columns only, so both ride in the deaths column of a Widescreen row:
// deaths (at most 999) + 1000 x (difficulty x 5 + companions). Arcade rows keep plain deaths.
inline constexpr const char* kLeaderboardDifficultyNames[3] = {"NORMAL", "HARD", "INSANE"};
struct LeaderboardRunTag {
    int difficulty = 0, companions = 0, deaths = -1;   // deaths -1: the row carries no run details
};
constexpr int leaderboard_pack_deaths(int deaths, int difficulty, int companions) {
    const int d = deaths < 0 ? 0 : deaths > 999 ? 999 : deaths;
    const int diff = difficulty < 0 ? 0 : difficulty > 2 ? 2 : difficulty;
    const int comp = companions < 0 ? 0 : companions > 4 ? 4 : companions;
    return d + 1000 * (diff * 5 + comp);
}
constexpr LeaderboardRunTag leaderboard_run_tag(int packed_deaths, bool wide) {
    if (packed_deaths < 0) return {};
    if (!wide) return {0, 0, packed_deaths};
    const int tag = packed_deaths / 1000;
    if (tag >= 15) return {0, 0, packed_deaths % 1000};   // not a tag this build knows
    return {tag / 5, tag % 5, packed_deaths % 1000};
}
inline constexpr const char* kLeaderboardPeriods[3] = {"all", "week", "day"};
inline constexpr const char* kLeaderboardPeriodLabels[3] = {"ALL TIME", "LAST 7 DAYS", "LAST 24 HOURS"};
// The board a finished run ranks on, and the profile a board's replays play in.
constexpr int leaderboard_board_for(bool wide) { return wide ? kBoardWidescreen : kBoardArcade; }
constexpr bool leaderboard_board_wide(int board) { return board != kBoardArcade; }

enum class LeaderboardInput { Up, Down, Left, Right, PageUp, PageDown, Home, End,
                              PrevPeriod, NextPeriod, FindMe, Refresh, Back, Replay,
                              Arcade, Widescreen };

struct LeaderboardNav {
    int board = 0, period = 0;
    int selected = 0, top = 0;
    int total = 0;     // rows available on the server (-1 = unknown)
    int visible = 10;  // rows the last draw could show
    int my_row = -1;   // the player's own row on this view (-1 = none or not known yet)
    bool find_me = false;
    bool refresh = false;
    int restore = -1;  // the row to return to once this view's total is known
    std::array<std::array<int, 3>, kLeaderboardBoardCount> kept{};   // each view remembers its cursor

    void reset_view() { selected = top = 0; find_me = false; }
    void clamp() {
        const int count = std::max(0, total);
        selected = count ? std::clamp(selected, 0, count - 1) : 0;
        const int view = std::max(1, visible);
        if (selected < top) top = selected;
        if (selected >= top + view) top = selected - view + 1;
        top = std::clamp(top, 0, std::max(0, count - view));
    }
    // Change board and/or period; the view left keeps its cursor for the next visit.
    void show(int new_board, int new_period) {
        new_board = (new_board % kLeaderboardBoardCount + kLeaderboardBoardCount) % kLeaderboardBoardCount;
        new_period = (new_period % 3 + 3) % 3;
        if (new_board == board && new_period == period) return;
        kept[std::size_t(board)][std::size_t(period)] = selected;
        board = new_board;
        period = new_period;
        reset_view();
        my_row = -1;
        restore = kept[std::size_t(board)][std::size_t(period)];
    }
    // Called once the view's total is known: return to the remembered row.
    void settle() {
        if (restore < 0 || total < 0) return;
        selected = restore;
        top = selected - std::max(1, visible) / 2;
        restore = -1;
        clamp();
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
        case LeaderboardInput::Left: show(board - 1, period); break;
        case LeaderboardInput::Right: show(board + 1, period); break;
        case LeaderboardInput::Arcade: show(kBoardArcade, period); break;
        case LeaderboardInput::Widescreen: show(kBoardWidescreen, period); break;
        case LeaderboardInput::PrevPeriod: show(board, period - 1); break;
        case LeaderboardInput::NextPeriod: show(board, period + 1); break;
        case LeaderboardInput::FindMe:
            // On the player's own row already: back to the top of the board.
            if (my_row >= 0 && selected == my_row) { selected = top = 0; find_me = false; }
            else find_me = true;
            break;
        case LeaderboardInput::Refresh: refresh = true; break;
        case LeaderboardInput::Back: return false;
        case LeaderboardInput::Replay: break;   // the screen owner starts the selected row's replay
        }
        if (in == LeaderboardInput::Up || in == LeaderboardInput::Down || in == LeaderboardInput::PageUp ||
            in == LeaderboardInput::PageDown || in == LeaderboardInput::Home || in == LeaderboardInput::End)
            restore = -1;   // the viewer moved before the remembered row arrived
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
    case 'E': case VK_TAB: out = LeaderboardInput::NextPeriod; return true;
    case VK_RETURN: case VK_SPACE: out = LeaderboardInput::Replay; return true;
    case 'F': case 'Y': out = LeaderboardInput::FindMe; return true;
    case 'R': case VK_F5: out = LeaderboardInput::Refresh; return true;
    case '1': case VK_NUMPAD1: out = LeaderboardInput::Arcade; return true;
    case '2': case VK_NUMPAD2: out = LeaderboardInput::Widescreen; return true;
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

// Preserve release identity when the service shares an allowlist token.
// Append one board per new release. Never relabel an existing board.
inline constexpr const char* kWideReleases[] = {"1.0.24"}; // starting at wide24
static_assert(kWidescreenRuleset == 23 + std::size(kWideReleases) &&
              std::string_view(kWideReleases[std::size(kWideReleases)-1]) == kPlayerVersion,
              "Add the new player version and advance the Widescreen board together");

inline std::string wide_release(int rules, const std::string& recorded) {
    if (rules >= 24 && rules <= kWidescreenRuleset) return kWideReleases[rules - 24];
    if (rules == 22) return "1.0.23";
    if (rules == 21) return "1.0.21-22";
    if (rules == 20) return "1.0.15-20";
    if (rules == 14 && recorded == "l8-player-1.0.11") return "1.0.11-14";
    if (rules == 2 && recorded == "l8-player") return "1.0.5-8";
    if (recorded.empty() || recorded == "l8-player") return "R" + std::to_string(rules);
    return recorded;
}

// Combine the best runs from each ruleset, keeping submission and verification
// on the original board. Rebuild only on a cache change or a timed refresh.
struct WideStandings {
    struct Score : rl::lb::Row {
        bool archived_replay = false;
        bool team_board = false;
        bool untagged = false;
    };
    std::vector<Score> rows;
    rl::lb::MyRank me{};
    std::int64_t fetched = 0, refresh_at = 0;
    std::uint64_t revision = 0;
    bool loading = false, available = false;
    void sync(rl::lb::Client& client, const std::string& period, std::int64_t now, bool force) {
        if (!force && revision == client.revision() && now < refresh_at) return;
        revision = client.revision();
        refresh_at = now + 120;
        rows.clear();
        me = {};
        fetched = 0;
        loading = available = false;
        const int size = std::max(1, client.page_size());
        auto collect = [&](const std::string& board, int rules) {
            for (int offset = 0; ; offset += size) {
                client.request(board, period, offset, force);
                loading |= client.loading(board, period, offset);
                rl::lb::Page page;
                std::int64_t when = 0;
                if (!client.page(board, period, offset, page, &when) || page.board != board ||
                    page.period != period || page.offset != offset) break;
                available = true;
                fetched = std::max(fetched, when);
                for (auto& row : page.rows) {
                    row.version = wide_release(rules, row.version);
                    // The local simulation can only play its own ruleset.
                    const bool archived = rules != kWidescreenRuleset && row.replay_id;
                    if (archived) row.replay_id = 0;
                    if (board == "insane20" && row.deaths >= 0)
                        row.deaths = leaderboard_pack_deaths(row.deaths, 2, 0);
                    rows.push_back({std::move(row), archived, board == "comp20", rules == 20 && board != "insane20"});
                }
                if (int(page.rows.size()) < size || page.total - offset <= size) break;
            }
        };
        for (int n = kWidescreenRuleset; n >= 2; --n) collect("wide" + std::to_string(n), n);
        collect("wide", 1);
        collect("comp20", 20);
        collect("insane20", 20);
        std::stable_sort(rows.begin(), rows.end(), [](const auto& a, const auto& b) {
            return a.score != b.score ? a.score > b.score : a.ts < b.ts;
        });
        const auto pid = client.pid();
        int rank = 0;
        for (auto& row : rows) {
            row.rank = ++rank;
            if (!me.found && !pid.empty() && row.pid == pid) {
                me.found = true; me.rank = rank; me.name = row.name; me.score = row.score;
            }
        }
        me.total = rank;
    }
};

// ---------------------------------------------------------------- board renderer
// The leaderboard as a Smash TV broadcast-studio stage matching CharacterSelect and
// CompanionsSelect: rotating studio sunburst tinted by the active board, perspective-scrolling
// tiled floor with gold stage trim, chasing incandescent marquee bulbs around the perimeter,
// gold-framed dark-glass panels, a spotlit turntable podium in the Spotlight bay, a pinned
// personal-best strip, and the studio controls bar with a gold-framed BACK plate.
// Narrow windows drop the spotlight for a one-line info bar. Original port art.
struct LeaderboardView {
    bool older_replay = false;
    const WideStandings* standings = nullptr;
    const WideStandings::Score* wide_row(int rank) const {
        return standings && rank > 0 && rank <= int(standings->rows.size()) ? &standings->rows[rank-1] : nullptr;
    }
    int board = 0, period = 0, total = -1, top = 0, selected = 0;
    bool configured = false, offline = false, loading = false, have_me = false, status_warn = false;
    rl::lb::MyRank me;
    std::string me_pid, status, pending;
    std::int64_t now = 0;
    std::function<const rl::lb::Row*(int)> row;   // null when the entry is not loaded
    // Draws character c's front view fitted into box (null: no sprites). lit = selected row.
    std::function<void(HDC, int c, RECT box, bool lit)> sprite;
    std::function<const char*(int c)> character_name;   // null or unknown id: no name shown
    // A replay being prepared: its row id, progress 0..1 (negative = downloading) and a note
    // (an error such as "REPLAY UNAVAILABLE", shown by the replay button).
    std::uint64_t replay_busy = 0;
    double replay_progress = -1.0;
    std::string replay_note;
    std::function<bool(std::uint64_t)> replay_cached;   // true when the replay is already saved locally
};

inline std::string leaderboard_kills_text(int kills) {
    return kills < 0 ? std::string("-") : leaderboard_score_text(std::uint64_t(kills));
}

inline std::string leaderboard_deaths_text(int deaths) {
    return deaths < 0 ? std::string("-") : leaderboard_score_text(std::uint64_t(deaths));
}

inline std::string leaderboard_version_text(const std::string& ver) {
    if (ver.empty()) return "-";
    std::string s = ver;
    constexpr const char* kPrefix = "l8-player-";
    if (s.rfind(kPrefix, 0) == 0) s.erase(0, 10);
    if (s.empty()) return "-";
    for (char& c : s) if (c >= 'a' && c <= 'z') c = char(c - 'a' + 'A');
    if (s[0] >= '0' && s[0] <= '9') s.insert(s.begin(), 'V');
    return s;
}

// Draws the board; returns how many ranking rows fit.
inline int draw_leaderboard_board(HDC dc, int cw, int ch, const ArcadeMenuFont* font, const LeaderboardView& v,
                                  unsigned long long ms) {
    auto fill = [&](int l, int t, int r, int b, COLORREF c) {
        if (r <= l || b <= t) return;
        RECT box{l, t, r, b};
        SetDCBrushColor(dc, c);
        FillRect(dc, &box, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    };
    auto mix_rgb = [](std::uint32_t a, std::uint32_t b, int t256) -> std::uint32_t {
        auto ch_mix = [&](int s) {
            const int x = int((a >> s) & 255), y = int((b >> s) & 255);
            return std::uint32_t(x + (y - x) * t256 / 256) << s;
        };
        return ch_mix(16) | ch_mix(8) | ch_mix(0);
    };
    auto mix_cr = [](COLORREF a, COLORREF b, int t256) -> COLORREF {
        const int r = int(GetRValue(a)) + (int(GetRValue(b)) - int(GetRValue(a))) * t256 / 256;
        const int g = int(GetGValue(a)) + (int(GetGValue(b)) - int(GetGValue(a))) * t256 / 256;
        const int bl = int(GetBValue(a)) + (int(GetBValue(b)) - int(GetBValue(a))) * t256 / 256;
        return RGB(r, g, bl);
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
    // Filled right-pointing play triangle in a box.
    auto play_icon = [&](int l, int t, int size, COLORREF c) {
        const HGDIOBJ old_pen = SelectObject(dc, GetStockObject(DC_PEN));
        const HGDIOBJ old_brush = SelectObject(dc, GetStockObject(DC_BRUSH));
        SetDCPenColor(dc, c);
        SetDCBrushColor(dc, c);
        const POINT tri[3] = {{l, t}, {l, t + size}, {l + size * 7 / 8, t + size / 2}};
        Polygon(dc, tri, 3);
        SelectObject(dc, old_brush);
        SelectObject(dc, old_pen);
    };
    auto draw_ellipse = [&](int l, int t, int r, int b, COLORREF stroke, COLORREF fill_c) {
        const HGDIOBJ old_pen = SelectObject(dc, GetStockObject(DC_PEN));
        const HGDIOBJ old_brush = SelectObject(dc, GetStockObject(DC_BRUSH));
        SetDCPenColor(dc, stroke);
        SetDCBrushColor(dc, fill_c);
        Ellipse(dc, l, t, r, b);
        SelectObject(dc, old_brush);
        SelectObject(dc, old_pen);
    };

    // Studio palette matching CharacterSelect and CompanionsSelect.
    const COLORREF gold = RGB(255, 212, 78), pale = RGB(255, 240, 180), espresso = RGB(48, 24, 8);
    const COLORREF red = RGB(127, 26, 28), hot = RGB(156, 32, 34), maroon = RGB(60, 10, 14);
    const COLORREF white = RGB(240, 240, 232), ink = RGB(5, 3, 10), dark = RGB(12, 8, 22);
    const COLORREF glass_a = RGB(24, 16, 42), glass_b = RGB(11, 7, 22);
    const COLORREF row_a = RGB(22, 16, 38), row_b = RGB(29, 21, 48), dim = RGB(136, 138, 164);
    const COLORREF hint = RGB(150, 210, 215), cyan = RGB(106, 204, 221);
    const COLORREF silver = RGB(212, 222, 232), bronze = RGB(224, 148, 78);
    const COLORREF mine = RGB(18, 56, 72), green = RGB(96, 224, 138);
    const COLORREF go = RGB(24, 118, 58), go_hot = RGB(38, 168, 86);
    const COLORREF off_plate = RGB(28, 24, 42), off_ink = RGB(92, 90, 114), blood = RGB(244, 98, 84);
    const COLORREF bar_dim = RGB(132, 104, 42), bar_bg = RGB(9, 6, 18);

    // Per-board broadcast studio themes: Arcade crimson, Widescreen electric teal.
    const COLORREF toxic = RGB(178, 255, 58), coral = RGB(255, 146, 96);
    const COLORREF board_plate[kLeaderboardBoardCount] = {red, RGB(14, 82, 112)};
    const COLORREF board_accent[kLeaderboardBoardCount] = {RGB(255, 126, 92), cyan};
    const BoardIcon board_icon[kLeaderboardBoardCount] = {BoardIcon::Trophy, BoardIcon::Monitor};
    const std::uint32_t stage_accent[kLeaderboardBoardCount] = {0xff3c48u, 0x38c8f4u};
    const std::uint32_t stage_ray_a[kLeaderboardBoardCount] = {0x380e34u, 0x141840u};
    const std::uint32_t stage_ray_b[kLeaderboardBoardCount] = {0x1c072cu, 0x0a0b24u};
    // Difficulty colours of a Widescreen row: NORMAL green, HARD amber, INSANE crimson with toxic ink.
    const COLORREF diff_plate[3] = {RGB(34, 150, 72), RGB(236, 150, 24), RGB(206, 22, 40)};
    const COLORREF diff_ink[3] = {RGB(232, 255, 236), RGB(40, 20, 0), toxic};
    const int board = std::clamp(v.board, 0, kLeaderboardBoardCount - 1);
    const COLORREF accent = board_accent[board];
    const bool flash = ((ms / 220) & 1) != 0;
    const bool pulse = ((ms / 450) & 1) != 0;
    auto medal_of = [&](int rank) { return rank == 1 ? gold : rank == 2 ? silver : bronze; };
    auto deaths_ink = [&](int deaths, bool on) {
        if (deaths < 0) return off_ink;
        if (deaths == 0) return on ? pale : green;
        if (deaths <= 5) return on ? pale : RGB(240, 220, 152);
        return on ? pale : coral;
    };

    // 1) 320x180 Smash TV studio stage: rotating sunburst, subtle CRT scanline sheen,
    //    scrolling tiled floor, glowing gold horizon trim, and chasing incandescent marquee bulbs.
    {
        static constexpr int kW = 320, kH = 180, kFloorY = 122;
        thread_local std::vector<std::uint32_t> stage(std::size_t(kW) * kH);
        auto put = [&](int x, int y, std::uint32_t c) {
            if (x >= 0 && y >= 0 && x < kW && y < kH) stage[std::size_t(y) * kW + std::size_t(x)] = c;
        };
        auto srect = [&](int x0, int y0, int x1, int y1, std::uint32_t c) {
            for (int y = std::max(0, y0); y < std::min(kH, y1); ++y)
                for (int x = std::max(0, x0); x < std::min(kW, x1); ++x)
                    stage[std::size_t(y) * kW + std::size_t(x)] = c;
        };
        auto sblend = [&](int x, int y, std::uint32_t c, int t256) {
            if (x >= 0 && y >= 0 && x < kW && y < kH) {
                auto& d = stage[std::size_t(y) * kW + std::size_t(x)];
                d = mix_rgb(d, c, t256);
            }
        };
        const std::uint32_t ray_a = mix_rgb(stage_ray_a[board], stage_accent[board], 52);
        const std::uint32_t ray_b = mix_rgb(stage_ray_b[board], stage_accent[board], 16);
        const double spin = double(ms % 22000ull) / 22000.0 * 6.2831853;
        const int cx = kW / 2, cy = 72;
        for (int y = 0; y < kFloorY; ++y) {
            const int scan = (y & 1) ? 20 : 0;
            for (int x = 0; x < kW; ++x) {
                const double a = std::atan2(double(y - cy), double(x - cx)) + spin;
                const int ray = int(std::floor((a + 3.1415927) / (6.2831853 / 24.0))) & 1;
                const int d = int(std::hypot(double(x - cx), double(y - cy)));
                std::uint32_t c = mix_rgb(ray ? ray_a : ray_b, 0x06030cu, std::min(256, d * 2));
                if (scan) c = mix_rgb(c, 0x000000u, scan);
                put(x, y, c);
            }
        }
        const int scroll = int(ms / 60) % 16;
        const std::uint32_t tile_a = 0x1d4454u;
        const std::uint32_t tile_b = 0x143240u;
        const std::uint32_t grout_c = 0x09171eu;
        for (int y = kFloorY; y < kH; ++y)
            for (int x = 0; x < kW; ++x) {
                const int ty = (y - kFloorY + scroll) / 8, tx = (x + (y - kFloorY) / 2) / 16;
                const bool grout = (y - kFloorY + scroll) % 8 == 0 || (x + (y - kFloorY) / 2) % 16 == 0;
                const std::uint32_t tile = (tx + ty) & 1 ? tile_a : tile_b;
                put(x, y, grout ? grout_c : mix_rgb(tile, 0x04070au, (kH - y) * 3));
            }
        // Soft horizon glow band + gold stage trim
        for (int dy = 1; dy <= 5; ++dy)
            for (int x = 0; x < kW; ++x)
                sblend(x, kFloorY - 1 - dy, stage_accent[board], (6 - dy) * 14);
        srect(0, kFloorY - 1, kW, kFloorY + 1, 0xffd44eu);
        // Perimeter marquee frame with chasing incandescent bulbs.
        const int chase = int(ms / 85);
        int bi_idx = 0;
        auto bulb = [&](int x, int y) {
            const int phase = (bi_idx++ + chase) % 4;
            const bool on = phase == 0;
            const std::uint32_t lit_c = 0xfffadcu;
            const std::uint32_t glow_c = 0xffe6a0u;
            srect(x, y, x + 2, y + 2, on ? lit_c : 0xc86e1eu);
            if (on) { sblend(x - 1, y, glow_c, 120); sblend(x + 2, y, glow_c, 120); }
        };
        const std::uint32_t rim_bg = 0x7f1a1cu;
        srect(0, 0, kW, 4, rim_bg); srect(0, kH - 4, kW, kH, rim_bg);
        srect(0, 0, 4, kH, rim_bg); srect(kW - 4, 0, kW, kH, rim_bg);
        for (int x = 2; x < kW - 2; x += 6) bulb(x, 1);
        for (int y = 7; y < kH - 2; y += 6) bulb(kW - 3, y);
        for (int x = kW - 6; x > 1; x -= 6) bulb(x, kH - 3);
        for (int y = kH - 8; y > 2; y -= 6) bulb(1, y);

        BITMAPINFO bi{};
        bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bi.bmiHeader.biWidth = kW; bi.bmiHeader.biHeight = -kH;
        bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32;
        SetStretchBltMode(dc, COLORONCOLOR);
        StretchDIBits(dc, 0, 0, cw, ch, 0, 0, kW, kH, stage.data(), &bi, DIB_RGB_COLORS, SRCCOPY);
    }

    // Gold-framed dark-glass studio panel helper with specular top highlight.
    const int u = std::max(1, ch / 260);
    auto glass_panel = [&](int l, int t, int r, int b, COLORREF rim, COLORREF top_c, COLORREF bot_c) {
        fill(l + 2 * u, t + 2 * u, r + 2 * u, b + 2 * u, ink);
        fill(l, t, r, b, rim);
        fill(l + u, t + u, r - u, b - u, espresso);
        const int il = l + 2 * u, it = t + 2 * u, ir = r - 2 * u, ib = b - 2 * u;
        const int bands = 8, h = std::max(1, ib - it);
        for (int i = 0; i < bands; ++i) {
            const int bt = it + h * i / bands, bb = it + h * (i + 1) / bands;
            fill(il, bt, ir, bb, mix_cr(top_c, bot_c, i * 256 / std::max(1, bands - 1)));
        }
        fill(il, it, ir, it + u, mix_cr(top_c, pale, 44));
    };
    // The band a glass panel shows at height y: the paper for text drawn straight onto the panel.
    auto glass_paper = [&](int t, int b, int y, COLORREF top_c, COLORREF bot_c) {
        const int it = t + 2 * u, h = std::max(1, b - 2 * u - it), bands = 8;
        return mix_cr(top_c, bot_c, std::clamp((y - it) * bands / h, 0, bands - 1) * 256 / (bands - 1));
    };

    // Layout inside the marquee bulb border.
    const int edge_x = std::max(10, cw * 5 / 320);
    const int edge_y = std::max(10, ch * 5 / 180);
    const int m = std::max(6, cw / 96);
    const int x0 = edge_x + m, x1 = cw - edge_x - m;
    const int y0 = edge_y + m / 2, y1 = ch - edge_y - m / 2;
    const int bw = x1 - x0, bh = y1 - y0;
    const bool wide_hdr = bw >= 720;

    // 2) Top broadcast marquee title plate + beveled side status pills.
    const int head = std::max(28, bh / 12);
    const int title_w = wide_hdr ? bw * 52 / 100 : bw;
    const int title_x0 = x0 + (bw - title_w) / 2, title_x1 = title_x0 + title_w;
    const COLORREF hdr_rim = gold;
    const COLORREF hdr_face = red;
    fill(title_x0 + 2 * u, y0 + 2 * u, title_x1 + 2 * u, y0 + head + 2 * u, ink);
    fill(title_x0, y0, title_x1, y0 + head, hdr_rim);
    fill(title_x0 + u, y0 + u, title_x1 - u, y0 + head - u, espresso);
    fill(title_x0 + 2 * u, y0 + 2 * u, title_x1 - 2 * u, y0 + head - 2 * u, hdr_face);
    fill(title_x0 + 2 * u, y0 + 2 * u, title_x1 - 2 * u, y0 + 3 * u, mix_cr(hdr_face, pale, 70));
    {
        const int tsz = std::max(9, (head * 56 / 100) / 9 * 9);
        const int ty = y0 + (head - tsz) / 2;
        const int pad_t = std::max(8, title_w / 24);
        const BoardIcon title_icon = BoardIcon::Trophy;
        const COLORREF ti_a = gold;
        const COLORREF ti_b = pale;
        draw_board_icon(dc, title_icon, title_x0 + pad_t, ty, tsz, ti_a, ti_b);
        draw_board_icon(dc, title_icon, title_x1 - pad_t - tsz, ty, tsz, ti_a, ti_b);
        text({title_x0 + pad_t + tsz + m / 2, y0 + head * 18 / 100, title_x1 - pad_t - tsz - m / 2, y0 + head * 82 / 100},
             "GLOBAL LEADERBOARDS", true, gold, hdr_face, DT_CENTER);
    }
    if (wide_hdr) {
        // Left header pill: live service / upload status.
        const int pl = x0, pr = title_x0 - m;
        const int pt = y0 + head * 12 / 100, pb = y0 + head * 88 / 100;
        const COLORREF dot_c = !v.pending.empty() ? gold : v.status_warn ? bronze : v.loading ? cyan : green;
        const COLORREF rim_c = !v.pending.empty() ? gold : v.status_warn ? bronze : RGB(86, 76, 124);
        fill(pl + u, pt + u, pr + u, pb + u, ink);
        fill(pl, pt, pr, pb, rim_c);
        fill(pl + u, pt + u, pr - u, pb - u, dark);
        fill(pl + u, pt + u, pr - u, pt + 2 * u, mix_cr(dark, white, 24));
        const int dsz = std::max(4, (pb - pt) / 3);
        fill(pl + m, (pt + pb - dsz) / 2, pl + m + dsz, (pt + pb + dsz) / 2, dot_c);
        const std::string hdr_status = !v.pending.empty() ? v.pending
            : !v.configured ? "NO SERVICE"
            : v.loading ? "UPDATING"
            : v.offline ? "OFFLINE"
            : !v.status.empty() ? "ONLINE" : "READY";
        text({pl + m + dsz + m / 2, pt + (pb - pt) / 5, pr - m / 2, pb - (pb - pt) / 5}, hdr_status, false,
             !v.pending.empty() ? gold : v.status_warn ? bronze : white, dark);

        // Right header pill: total contestants on this board.
        const int rl = title_x1 + m, rr = x1;
        fill(rl + u, pt + u, rr + u, pb + u, ink);
        fill(rl, pt, rr, pb, accent);
        fill(rl + u, pt + u, rr - u, pb - u, dark);
        fill(rl + u, pt + u, rr - u, pt + 2 * u, mix_cr(dark, accent, 48));
        const std::string count_str = v.total > 0
            ? leaderboard_score_text(std::uint64_t(v.total)) + (v.total == 1 ? " CONTESTANT" : " CONTESTANTS")
            : v.total == 0 ? "0 CONTESTANTS"
            : v.loading ? "TUNING IN ..." : "NO SIGNAL";
        text({rl + m / 2, pt + (pb - pt) / 6, rr - m / 2, pb - (pb - pt) / 6}, count_str, false,
             v.total > 0 ? gold : dim, dark, DT_CENTER);
    }

    int y = y0 + head + m;
    const int foot = std::max(22, bh / 16);

    // 3) Board selector tabs: ARCADE / WIDESCREEN.
    const int tab_h = std::max(28, bh / 10);
    const int tab_gap = std::max(4, m * 3 / 4);
    const int tab_w = (bw - (kLeaderboardBoardCount - 1) * tab_gap) / kLeaderboardBoardCount;
    for (int i = 0; i < kLeaderboardBoardCount; ++i) {
        const int l = x0 + i * (tab_w + tab_gap), r = i == kLeaderboardBoardCount - 1 ? x1 : l + tab_w;
        const bool on = i == board;
        const COLORREF plate = on ? board_plate[i] : RGB(20, 14, 34);
        const COLORREF border = on ? gold : RGB(68, 56, 98);
        fill(l + 2 * u, y + 2 * u, r + 2 * u, y + tab_h + 2 * u, ink);
        fill(l, y, r, y + tab_h, border);
        fill(l + u, y + u, r - u, y + tab_h - u, plate);
        if (on) {
            fill(l + u, y + u, r - u, y + 2 * u, pale);
            fill(l + u, y + tab_h - 3 * u, r - u, y + tab_h - u, board_accent[i]);
        } else {
            fill(l + u, y + u, r - u, y + 2 * u, mix_cr(plate, white, 18));
            fill(l + u, y + tab_h - 2 * u, r - u, y + tab_h - u, board_plate[i]);
        }
        int tx0 = l + m / 2;
        if (tab_w >= 180) {
            const int isz = std::max(9, (tab_h * 44 / 100) / 9 * 9);
            const int ix = l + m * 3 / 4, iy = y + (tab_h - isz) / 2;
            draw_board_icon(dc, board_icon[i], ix, iy, isz,
                            on ? board_accent[i] : dim,
                            on ? pale : RGB(120, 118, 146));
            tx0 = ix + isz + m / 3;
        }
        text({tx0, y + tab_h * 13 / 100, r - m / 2, y + tab_h * 56 / 100}, kLeaderboardBoardTabs[i], true,
             on ? gold : RGB(176, 172, 202), plate, DT_CENTER);
        text({tx0, y + tab_h * 60 / 100, r - m / 2, y + tab_h * 87 / 100}, kLeaderboardBoardNotes[i], false,
             on ? white : dim, plate, DT_CENTER);
    }
    y += tab_h + m * 3 / 4;

    // 4) Period pills on the left, live status detail on the right.
    const int pill_h = std::max(16, bh / 22);
    const int pills_r = wide_hdr ? x0 + bw * 64 / 100 : x1;
    const int pill_w = (pills_r - x0 - 2 * m) / 3;
    for (int i = 0; i < 3; ++i) {
        const int l = x0 + i * (pill_w + m), r = i == 2 ? pills_r : l + pill_w;
        const bool on = i == v.period;
        fill(l + u, y + u, r + u, y + pill_h + u, ink);
        fill(l, y, r, y + pill_h, on ? gold : RGB(58, 48, 86));
        const COLORREF pbg = on ? mix_cr(board_plate[board], dark, 78) : dark;
        fill(l + u, y + u, r - u, y + pill_h - u, pbg);
        if (on) fill(l + u, y + pill_h - 2 * u, r - u, y + pill_h - u, accent);
        text({l + m / 2, y + pill_h / 5, r - m / 2, y + pill_h * 4 / 5}, kLeaderboardPeriodLabels[i], false,
             on ? pale : dim, pbg, DT_CENTER);
    }
    if (wide_hdr) {
        const int rl = pills_r + m, rr = x1;
        if (!v.status.empty()) {
            text({rl, y + pill_h / 5, rr, y + pill_h * 4 / 5}, v.status, false,
                 v.status_warn ? bronze : hint, dark, DT_RIGHT);
        }
    }
    y += pill_h + m * 3 / 4;

    // 5) Vertical stack above the bottom controls bar: pinned own-best strip, optional narrow info bar.
    const bool spot = bw >= 740 && bh >= 380;
    const int mine_h = std::max(20, bh / 15), info_h = spot ? 0 : std::max(18, bh / 16);
    int stack = y1 - foot - m * 3 / 4;
    const int mine_b = stack, mine_t = mine_b - mine_h;
    stack = mine_t - m * 3 / 4;
    const int info_b = stack, info_t = info_b - info_h;
    if (info_h) stack = info_t - m / 2;
    const int body_t = y, body_b = stack;

    // Main ranking glass panel (left) and Spotlight podium glass panel (right).
    const int spot_w = spot ? bw * 30 / 100 : 0;
    const int list_panel_r = spot ? x1 - spot_w - m : x1;
    const COLORREF panel_tint = mix_cr(glass_a, board_plate[board], 40);
    glass_panel(x0, body_t, list_panel_r, body_b, gold, panel_tint, glass_b);

    const int pad_x = std::max(6, m);
    const int list_l = x0 + 2 * u + pad_x;
    const int bar_w = std::max(5, m / 2);
    const int list_inner_r = list_panel_r - 2 * u - pad_x;
    const int rows_r = list_inner_r - bar_w - 2 * u;
    const bool show_ver = leaderboard_board_wide(board);
    const int tw = rows_r - list_l;
    // Widescreen rows add the difficulty plate (MODE) and the AI companion count (AI).
    const int c_rank_r = list_l + tw * (show_ver ? 9 : 10) / 100;
    const int c_sprite = list_l + tw * (show_ver ? 10 : 11) / 100;
    const int c_name = list_l + tw * (show_ver ? 17 : 19) / 100;
    const int c_name_r = list_l + tw * (show_ver ? 26 : 37) / 100;
    const int c_mode_l = list_l + tw * 27 / 100, c_mode_r = list_l + tw * 38 / 100;
    const int c_ai_l = list_l + tw * 39 / 100, c_ai_r = list_l + tw * 43 / 100;
    const int c_ver_l = list_l + tw * 43 / 100, c_ver_r = list_l + tw * 54 / 100;
    const int c_kills_l = list_l + tw * (show_ver ? 54 : 38) / 100;
    const int c_kills_r = list_l + tw * (show_ver ? 59 : 51) / 100;
    const int c_deaths_l = list_l + tw * (show_ver ? 60 : 53) / 100;
    const int c_deaths_r = list_l + tw * (show_ver ? 68 : 65) / 100;
    const int c_score_l = list_l + tw * (show_ver ? 69 : 68) / 100;
    const int c_score_r = list_l + tw * 93 / 100;
    const int c_play_l = list_l + tw * 94 / 100;

    // Column captions inside the ranking glass panel.
    const int cap_t = body_t + 2 * u + m / 2;
    const int cap_h = std::max(11, pill_h * 7 / 10);
    text({list_l, cap_t, c_rank_r, cap_t + cap_h}, "RANK", false, hint, panel_tint, DT_CENTER);
    text({c_sprite, cap_t, c_name_r, cap_t + cap_h}, show_ver ? "PLAYER" : "CONTESTANT", false, hint, panel_tint);
    if (show_ver) {
        text({c_mode_l, cap_t, c_mode_r, cap_t + cap_h}, "MODE", false, hint, panel_tint, DT_CENTER);
        text({c_ai_l, cap_t, c_ai_r, cap_t + cap_h}, "AI", false, hint, panel_tint, DT_CENTER);
        text({c_ver_l, cap_t, c_ver_r, cap_t + cap_h}, "VER", false, hint, panel_tint, DT_CENTER);
    }
    text({c_kills_l, cap_t, c_kills_r, cap_t + cap_h}, "KILLS", false, hint, panel_tint, DT_RIGHT);
    text({c_deaths_l, cap_t, c_deaths_r, cap_t + cap_h}, tw < 440 ? "DTH" : "DEATHS", false, hint, panel_tint, DT_CENTER);
    text({c_score_l, cap_t, c_score_r, cap_t + cap_h}, "SCORE", false, hint, panel_tint, DT_RIGHT);
    const int rule_y = cap_t + cap_h + u;
    fill(list_l, rule_y, list_inner_r, rule_y + u, mix_cr(RGB(78, 64, 112), accent, 64));

    // Ranking rows.
    const int rows_t = rule_y + u + m / 2;
    const int rows_b = body_b - 2 * u - m / 2;
    const int row_h = std::max(18, std::min(bh / 12, (rows_b - rows_t) / 7));
    const int gap = std::max(2, row_h / 9);
    const int visible = std::max(1, (rows_b - rows_t + gap) / (row_h + gap));
    const int count = std::max(0, v.total);
    const int top = std::clamp(v.top, 0, std::max(0, count - visible));
    const rl::lb::Row* selected_row = nullptr;
    const rl::lb::Row* first_row = v.row && count ? v.row(0) : nullptr;
    const std::uint64_t best = first_row ? first_row->score : 0;
    const bool dead = v.total < 0 && !v.loading && v.offline;

    for (int k = 0; k < visible && !dead; ++k) {
        const int index = top + k;
        if (v.total >= 0 && index >= v.total) break;
        const rl::lb::Row* r = v.row ? v.row(index) : nullptr;
        const int t = rows_t + k * (row_h + gap), b = t + row_h;
        const bool on = index == v.selected;
        if (on) selected_row = r;
        const bool own = r && !v.me_pid.empty() && r->pid == v.me_pid;
        const COLORREF plate = on ? (pulse ? hot : red) : (k & 1) ? row_b : row_a;
        fill(list_l + u, t + u, rows_r + u, b + u, ink);
        fill(list_l, t, rows_r, b, plate);
        if (on) {
            fill(list_l, t, list_l + 3 * u, b, gold);
            fill(list_l, t, rows_r, t + u, gold);
            fill(list_l, b - u, rows_r, b, gold);
            fill(list_l + 3 * u, t + u, rows_r, t + 2 * u, mix_cr(plate, pale, 48));
        } else if (own) {
            fill(list_l, t, list_l + 3 * u, b, cyan);
        }
        const int bar_h = std::max(2, u);
        const int tt = t + row_h * 14 / 100;
        const int tb = b - row_h * 20 / 100 - bar_h;
        if (!r) {
            text({c_name, tt, c_score_r, tb}, v.loading ? "..." : "-", false, dim, plate);
            continue;
        }
        if (r->rank <= 3) {
            const COLORREF medal = medal_of(r->rank), face = on ? maroon : dark;
            const int ml = list_l + 4 * u, mr = c_rank_r - u;
            fill(ml, t + u * 2, mr, b - u * 2, medal);
            fill(ml + u, t + u * 3, mr - u, b - u * 3, face);
            fill(ml + u, t + u * 3, mr - u, t + u * 4, mix_cr(face, medal, 60));
            text({ml + u, tt, mr - u, tb + bar_h / 2}, std::to_string(r->rank), true, medal, face, DT_CENTER);
        } else {
            text({list_l + 4 * u, tt, c_rank_r - u, tb + bar_h / 2}, std::to_string(r->rank), false,
                 on ? gold : dim, plate, DT_CENTER);
        }
        {   // Mini contestant booth
            const int sh = row_h - 3 * u, sw = std::min(c_name - c_sprite - m / 2, sh * 4 / 5);
            const int sl = c_sprite, st = t + (row_h - sh) / 2;
            fill(sl, st, sl + sw, st + sh, on ? gold : RGB(56, 46, 82));
            fill(sl + u, st + u, sl + sw - u, st + sh - u, on ? maroon : dark);
            if (r->character >= 0 && v.sprite) v.sprite(dc, r->character, RECT{sl + u, st + u, sl + sw - u, st + sh - u}, on);
            else text({sl + u, st + u, sl + sw - u, st + sh - u}, "?", true, off_ink, on ? maroon : dark, DT_CENTER);
        }
        text({c_name, tt, c_name_r, tb}, r->name, true, on ? gold : own ? cyan : white, plate);
        const LeaderboardRunTag tag = leaderboard_run_tag(r->deaths, show_ver);
        if (show_ver) {
            const auto* entry = v.wide_row(r->rank);
            const int vpad = (tb - tt) / 6;
            {   // Difficulty plate: the colour is the indicator, the name says it outright.
                const COLORREF dp = diff_plate[tag.difficulty];
                fill(c_mode_l, tt, c_mode_r, tb, on ? gold : mix_cr(dp, ink, 96));
                fill(c_mode_l + u, tt + u, c_mode_r - u, tb - u, dp);
                text({c_mode_l + u, tt + vpad, c_mode_r - u, tb - vpad}, entry && entry->untagged ? "-" : kLeaderboardDifficultyNames[tag.difficulty], true,
                     diff_ink[tag.difficulty], dp, DT_CENTER);
            }
            text({c_ai_l, tt, c_ai_r, tb}, entry && entry->team_board ? "AI" : tag.companions ? "+" + std::to_string(tag.companions) : std::string("-"), true,
                 tag.companions ? (on ? pale : green) : off_ink, plate, DT_CENTER);
            text({c_ver_l, tt + vpad, c_ver_r, tb - vpad}, leaderboard_version_text(r->version), false,
                 r->version.empty() ? off_ink : on ? pale : hint, plate, DT_CENTER);
        }
        text({c_kills_l, tt, c_kills_r, tb}, leaderboard_kills_text(r->kills), true,
             r->kills < 0 ? off_ink : on ? pale : blood, plate, DT_RIGHT);
        text({c_deaths_l, tt, c_deaths_r, tb}, leaderboard_deaths_text(tag.deaths), true,
             deaths_ink(tag.deaths, on), plate, DT_CENTER);
        text({c_score_l, tt, c_score_r, tb}, leaderboard_score_text(r->score), true,
             on ? white : r->rank <= 3 ? medal_of(r->rank) : gold, plate, DT_RIGHT);
        if (best) {   // recessed score bar at the bottom edge of the row
            const int span = c_score_r - c_name;
            const int w = int(std::uint64_t(span) * std::min(r->score, best) / best);
            const int by = b - bar_h - u;
            fill(c_name, by, c_score_r, by + bar_h, on ? maroon : bar_bg);
            const COLORREF bar_c = on ? pale : r->rank <= 3 ? medal_of(r->rank) : bar_dim;
            fill(c_name, by, c_name + std::max(w, u), by + bar_h, bar_c);
            if (w > 2 * u) fill(c_name + w - 2 * u, by, c_name + w, by + bar_h, pale);
        }
        if (r->replay_id) {
            // Green: the server re-simulated this replay and the score held. Bronze: recorded, not checked yet.
            const int isz = std::max(4, std::min(rows_r - m / 2 - c_play_l, row_h / 2));
            const int it = (t + b - isz) / 2;
            play_icon(c_play_l, it, isz, on ? gold : r->verified ? go_hot : bronze);
        }
    }
    if (v.total == 0 || (v.total < 0 && !v.loading && v.offline)) {
        const int mid = (rows_t + rows_b) / 2;
        const int isz = std::max(9, (row_h * 2) / 9 * 9);
        draw_board_icon(dc, BoardIcon::Trophy, (list_l + rows_r - isz) / 2, mid - isz - m,
                        isz, gold, pale);
        text({list_l, mid, rows_r, mid + row_h}, v.total == 0 ? (v.configured ? "BE THE FIRST!" : "NOT SET UP") : "OFFLINE",
             true, gold, glass_paper(body_t, body_b, mid + row_h / 2, panel_tint, glass_b), DT_CENTER);
    } else if (v.total < 0 && v.loading) {
        const int mid = (rows_t + rows_b) / 2;
        text({list_l, mid - row_h / 2, rows_r, mid + row_h / 2}, "TUNING IN ...", true, hint,
             glass_paper(body_t, body_b, mid, panel_tint, glass_b), DT_CENTER);
    }
    if (count > visible) {
        const int bx0 = list_inner_r - bar_w, bb = rows_t + visible * (row_h + gap) - gap;
        fill(bx0, rows_t, list_inner_r, bb, dark);
        const int th = std::max(row_h, (bb - rows_t) * visible / count);
        const int tp = rows_t + (bb - rows_t - th) * top / std::max(1, count - visible);
        fill(bx0 + 1, tp, list_inner_r - 1, tp + th, gold);
    }

    // Selected run replay state (shared by Spotlight and narrow info bar).
    const bool sel_can = selected_row && selected_row->replay_id != 0;
    const bool sel_busy = sel_can && selected_row->replay_id == v.replay_busy;
    const bool sel_cached = sel_can && !sel_busy && v.replay_cached && v.replay_cached(selected_row->replay_id);
    const bool sel_own = selected_row && !v.me_pid.empty() && selected_row->pid == v.me_pid;
    const char* sel_who = selected_row && selected_row->character >= 0 && v.character_name
                              ? v.character_name(selected_row->character) : nullptr;

    // 6) Right bay: Hero Spotlight podium (styled like Companions / Character Select bays).
    if (spot) {
        const int px0 = list_panel_r + m, px1 = x1, pt = body_t, pb = body_b;
        const int pw = px1 - px0, ph = pb - pt;
        const COLORREF spot_rim = selected_row && selected_row->rank <= 3 ? medal_of(selected_row->rank) : gold;
        glass_panel(px0, pt, px1, pb, spot_rim, panel_tint, glass_b);
        const int pad = std::max(6, pw / 18), cl = px0 + 2 * u + pad, cr = px1 - 2 * u - pad;
        if (!selected_row) {
            text({cl, pt + ph * 44 / 100, cr, pt + ph * 54 / 100},
                 v.total == 0 ? "NO RUNS YET" : v.loading ? "TUNING IN ..." : v.total < 0 ? "NO SIGNAL" : "PICK A RUN",
                 true, dim, glass_paper(pt, pb, pt + ph * 49 / 100, panel_tint, glass_b), DT_CENTER);
        } else {
            const rl::lb::Row& s = *selected_row;
            const COLORREF rank_ink = s.rank <= 3 ? medal_of(s.rank) : gold;
            int c = pt + 2 * u + pad / 2;

            // Top rank header plate (like GUARD 1 / P1 header plate).
            const int hdr_h = std::max(16, ph * 8 / 100);
            const COLORREF hdr_bg = s.rank <= 3 ? maroon : board_plate[board];
            fill(cl, c, cr, c + hdr_h, rank_ink);
            fill(cl + u, c + u, cr - u, c + hdr_h - u, hdr_bg);
            text({cl + pad / 2, c + hdr_h / 6, cl + (cr - cl) * 48 / 100, c + hdr_h * 5 / 6},
                 "#" + std::to_string(s.rank), true, rank_ink, hdr_bg);
            if (v.total > 0)
                text({cl + (cr - cl) * 48 / 100, c + hdr_h / 4, cr - pad / 2, c + hdr_h * 3 / 4},
                     "OF " + leaderboard_score_text(std::uint64_t(v.total)), false, pale, hdr_bg, DT_RIGHT);
            c += hdr_h + pad / 3;

            // Spotlit turntable podium booth.
            const int booth_h = std::max(38, ph * 22 / 100);
            const int booth_w = cr - cl;
            const int bt0 = c, bb0 = c + booth_h;
            fill(cl, bt0, cr, bb0, dark);
            // Studio vertical backlight pillar tinted by medal or board accent.
            const COLORREF beam_c = s.rank <= 3 ? medal_of(s.rank) : accent;
            const int bcx = (cl + cr) / 2;
            for (int band = 4; band >= 0; --band) {
                const int half = booth_w * (band + 1) * 8 / 100;
                const int alpha = 52 - band * 9;
                fill(std::max(cl, bcx - half), bt0, std::min(cr, bcx + half), bb0, mix_cr(dark, beam_c, alpha));
            }
            // Lit elliptical turntable disc at the bottom of the booth (chunky rim that scales with u).
            const int disc_w = std::min(booth_w - pad, booth_h * 11 / 10);
            const int disc_h = std::max(12, booth_h * 22 / 100);
            const int disc_l = bcx - disc_w / 2, disc_r = bcx + disc_w / 2;
            const int disc_b = bb0 - u * 2, disc_t = disc_b - disc_h;
            draw_ellipse(disc_l, disc_t, disc_r, disc_b, rank_ink, rank_ink);
            draw_ellipse(disc_l + 2 * u, disc_t + u, disc_r - 2 * u, disc_b - u,
                         mix_cr(board_plate[board], dark, 100), mix_cr(board_plate[board], dark, 120));
            draw_ellipse(disc_l + 5 * u, disc_t + 2 * u, disc_r - 5 * u, disc_b - 2 * u,
                         mix_cr(beam_c, dark, 150), mix_cr(beam_c, dark, 175));
            // Contestant sprite standing on the turntable.
            const int spr_h = std::max(24, booth_h * 76 / 100);
            const int spr_w = std::min(booth_w - pad, spr_h * 85 / 100);
            const int sl = bcx - spr_w / 2, st = disc_b - disc_h / 2 - spr_h;
            if (s.character >= 0 && v.sprite) {
                const int bob = ((ms / 280) & 1) ? -u : 0;
                v.sprite(dc, s.character, RECT{sl, st + bob, sl + spr_w, st + spr_h + bob}, true);
            } else {
                text({sl, bt0 + booth_h / 5, sl + spr_w, bt0 + booth_h * 7 / 10}, "?", true, off_ink, dark, DT_CENTER);
            }
            c = bb0 + pad / 3;

            // Nameplate (Companions / Character Select style) + character + score.
            const int name_h = std::max(15, ph * 7 / 100);
            fill(cl, c, cr, c + name_h, sel_own ? cyan : gold);
            fill(cl + u, c + u, cr - u, c + name_h - u, red);
            text({cl + pad / 2, c + name_h / 6, cr - pad / 2, c + name_h * 5 / 6}, s.name, true,
                 sel_own ? cyan : gold, red, DT_CENTER);
            c += name_h + u * 2;

            const int small_h = std::max(9, ph * 36 / 1000);
            text({cl, c, cr, c + small_h}, sel_who ? std::string(sel_who) : std::string("UNKNOWN CONTESTANT"),
                 false, hint, glass_paper(pt, pb, c + small_h / 2, panel_tint, glass_b), DT_CENTER);
            c += small_h + pad / 4;

            const int score_h = std::max(13, ph * 65 / 1000);
            text({cl, c, cr, c + score_h}, leaderboard_score_text(s.score), true, white,
                 glass_paper(pt, pb, c + score_h / 2, panel_tint, glass_b), DT_CENTER);
            c += score_h + pad / 3;

            // Replay action button anchored at the bottom of the Spotlight panel.
            const int btn_h = std::max(20, ph * 9 / 100);
            const int btn_b = pb - 2 * u - pad / 2, btn_t = btn_b - btn_h;
            const int note_h = v.replay_note.empty() ? 0 : small_h + pad / 3;

            // Compact recessed Facts card between score and replay button.
            struct Fact { std::string label, value; COLORREF ink; };
            std::vector<Fact> facts;
            const LeaderboardRunTag stag = leaderboard_run_tag(s.deaths, show_ver);
            if (show_ver) {
                const auto* entry = v.wide_row(s.rank);
                facts.push_back({"DIFFICULTY", entry && entry->untagged ? "UNKNOWN" : kLeaderboardDifficultyNames[stag.difficulty],
                                 stag.difficulty == 2 ? toxic : mix_cr(diff_plate[stag.difficulty], white, 96)});
                facts.push_back({"AI COMPANIONS", entry && entry->team_board ? "YES" : stag.companions ? std::to_string(stag.companions) : std::string("NONE"),
                                 stag.companions ? green : hint});
            }
            // The Widescreen row already carries kills and deaths beside four more columns, so there
            // they come last and are the first lines dropped when the card is short.
            auto kills_deaths = [&] {
                if (s.kills >= 0) facts.push_back({"KILLS", leaderboard_kills_text(s.kills), blood});
                if (stag.deaths >= 0)
                    facts.push_back({"DEATHS", stag.deaths == 0 ? "0  (FLAWLESS)" : leaderboard_deaths_text(stag.deaths),
                                     deaths_ink(stag.deaths, false)});
            };
            if (!show_ver) kills_deaths();
            facts.push_back({"REPLAY", s.verified ? "VERIFIED" : s.replay_id ? "NOT CHECKED YET" : "NONE",
                             s.verified ? green : s.replay_id ? bronze : dim});
            if (s.ts > 0 && v.now > 0) facts.push_back({"PLAYED", leaderboard_age_text(s.ts, v.now), white});
            if (v.selected > 0) {
                const rl::lb::Row* above = v.row ? v.row(v.selected - 1) : nullptr;
                if (above && above->score >= s.score)
                    facts.push_back({"TO #" + std::to_string(above->rank), "+" + leaderboard_score_text(above->score - s.score), gold});
            }
            if (sel_own) facts.push_back({"THIS RUN", "YOUR BEST", cyan});
            else if (v.have_me && v.me.found) {
                if (v.me.score >= s.score) facts.push_back({"YOU", "+" + leaderboard_score_text(v.me.score - s.score), green});
                else facts.push_back({"YOU", "-" + leaderboard_score_text(s.score - v.me.score), bronze});
            }
            if (show_ver) kills_deaths();
            const int card_b = btn_t - note_h - pad / 3;
            if (card_b - c >= small_h + 4 * u) {
                fill(cl, c, cr, card_b, RGB(64, 54, 96));
                fill(cl + u, c + u, cr - u, card_b - u, dark);
                fill(cl + u, c + u, cr - u, c + 2 * u, mix_cr(dark, accent, 48));
                int fc = c + pad / 3;
                // Lines tighten a little to fit every fact; past that the last ones are dropped.
                const int room = card_b - 2 * u - fc, want = std::max(8, ph * 34 / 1000);
                const int per = std::max(1, room / std::max<int>(1, int(facts.size())));
                const int line_h = std::clamp(per * 4 / 5, std::max(8, want * 85 / 100), want);
                const int line_gap = std::max(2, line_h / 4);
                for (const auto& f : facts) {
                    if (fc + line_h > card_b - u * 2) break;
                    text({cl + pad / 2, fc, cl + (cr - cl) * 40 / 100, fc + line_h}, f.label, false, dim, dark);
                    text({cl + (cr - cl) * 40 / 100, fc, cr - pad / 2, fc + line_h}, f.value, false, f.ink, dark, DT_RIGHT);
                    fc += line_h + line_gap;
                }
            }
            if (note_h) text({cl, btn_t - note_h, cr, btn_t - u}, v.replay_note, false, bronze,
                             glass_paper(pt, pb, btn_t - note_h / 2, panel_tint, glass_b), DT_CENTER);

            // Replay button: gold-framed green when playable, smooth progress fill while cueing/fetching.
            const COLORREF face = !sel_can ? off_plate : sel_busy ? go : go_hot;
            const COLORREF bdr = !sel_can ? RGB(58, 52, 80) : sel_busy ? cyan : (flash ? pale : gold);
            fill(cl + u, btn_t + u, cr + u, btn_b + u, ink);
            fill(cl, btn_t, cr, btn_b, bdr);
            fill(cl + u, btn_t + u, cr - u, btn_b - u, face);
            if (sel_busy && v.replay_progress >= 0.0) {
                fill(cl + u, btn_t + u, cl + u + int((cr - cl - 2 * u) * std::clamp(v.replay_progress, 0.0, 1.0)),
                     btn_b - u, go_hot);
            } else if (sel_busy) {
                const int inner_w = std::max(1, cr - cl - 2 * u);
                const int span = std::max(4, inner_w / 4);
                const int at = int((ms / 6) % unsigned(inner_w + span)) - span;
                fill(std::max(cl + u, cl + u + at), btn_t + u, std::min(cr - u, cl + u + at + span), btn_b - u, go_hot);
            }
            if (sel_cached) fill(cr - 3 * u, btn_t + u, cr - u, btn_b - u, cyan);
            const std::string label = v.older_replay ? "OLDER RULESET" : !sel_can ? "NO REPLAY"
                : sel_busy ? (v.replay_progress >= 0.0 ? "CUEING " + std::to_string(int(v.replay_progress * 100.0 + 0.5)) + "%"
                                                       : "FETCHING ...")
                : sel_cached ? "{A} REPLAY (SAVED)" : "{A} WATCH REPLAY";
            text({cl + pad / 2, btn_t + btn_h / 5, cr - pad / 2, btn_b - btn_h / 5}, label, false,
                 !sel_can ? off_ink : white, sel_busy ? go : face, DT_CENTER);
        }
    } else {
        // Narrow window info bar below the ranking list.
        fill(x0, info_t, x1, info_b, RGB(68, 56, 98));
        fill(x0 + u, info_t + u, x1 - u, info_b - u, dark);
        fill(x0 + u, info_t + u, x0 + 3 * u, info_b - u, accent);
        const int tt = info_t + info_h / 5, tb = info_b - info_h / 5;
        std::string left, right;
        COLORREF right_ink = dim;
        if (selected_row) {
            left = sel_who ? std::string(sel_who) : std::string("UNKNOWN CONTESTANT");
            if (show_ver && !selected_row->version.empty())
                left += " - " + leaderboard_version_text(selected_row->version);
            const LeaderboardRunTag ltag = leaderboard_run_tag(selected_row->deaths, show_ver);
            if (show_ver) {
                const auto* entry = v.wide_row(selected_row->rank);
                if (!entry || !entry->untagged) left += std::string(" - ") + kLeaderboardDifficultyNames[ltag.difficulty];
                if (entry && entry->team_board) left += " + AI";
                if (ltag.companions) left += " +" + std::to_string(ltag.companions) + " AI";
            }
            if (selected_row->kills >= 0) left += " - " + leaderboard_kills_text(selected_row->kills) + " KILLS";
            if (ltag.deaths >= 0)
                left += " - " + leaderboard_deaths_text(ltag.deaths) + (ltag.deaths == 1 ? " DEATH" : " DEATHS");
            if (selected_row->ts > 0 && v.now > 0) left += " - " + leaderboard_age_text(selected_row->ts, v.now);
            if (!v.replay_note.empty()) { right = v.replay_note; right_ink = bronze; }
            else if (sel_busy)
                right = v.replay_progress >= 0.0 ? "CUEING " + std::to_string(int(v.replay_progress * 100.0 + 0.5)) + "%"
                                                 : "FETCHING ...";
            else if (sel_can) {
                right = sel_cached ? "{A} REPLAY (SAVED)" : "{A} WATCH REPLAY";
                right_ink = sel_cached ? cyan : green;
            } else right = v.older_replay ? "REPLAY NEEDS OLDER RULESET" : "NO REPLAY";
        }
        text({x0 + m, tt, x0 + bw * 60 / 100, tb}, left, false, selected_row ? white : dim, dark);
        text({x0 + bw * 60 / 100, tt, x1 - m, tb}, right, false, right_ink, dark, DT_RIGHT);
    }

    // 7) Pinned personal-best strip.
    {
        const bool found = v.have_me && v.me.found;
        const COLORREF plate = found ? mine : dark;
        const COLORREF border = found ? cyan : RGB(78, 66, 110);
        fill(x0 + u, mine_t + u, x1 + u, mine_b + u, ink);
        fill(x0, mine_t, x1, mine_b, border);
        fill(x0 + u, mine_t + u, x1 - u, mine_b - u, plate);
        fill(x0 + u, mine_t + u, x0 + 4 * u, mine_b - u, found ? cyan : gold);
        const int tt = mine_t + mine_h / 5, tb = mine_b - mine_h / 5;
        if (found) {
            std::string place = "YOUR BEST   #" + std::to_string(v.me.rank);
            if (v.me.total > 0) place += " OF " + leaderboard_score_text(std::uint64_t(v.me.total));
            text({x0 + m + 4 * u, tt, x0 + bw * 36 / 100, tb}, place, false, cyan, plate);
            text({x0 + bw * 37 / 100, tt, x0 + bw * 52 / 100, tb}, v.me.name, false, white, plate);
            text({x0 + bw * 53 / 100, tt, x0 + bw * 73 / 100, tb}, leaderboard_score_text(v.me.score), false, gold, plate, DT_RIGHT);
            text({x0 + bw * 75 / 100, tt, x1 - m, tb}, sel_own ? "{Y:F} BACK TO #1" : "{Y:F} JUMP TO ME", false, pale, plate, DT_RIGHT);
        } else if (!v.configured) {
            text({x0 + m + 4 * u, tt, x1 - m, tb}, "THIS BUILD HAS NO LEADERBOARD SERVICE", false, dim, plate);
        } else if (v.total < 0) {
            // Nothing is known about this board yet: say so, not "no score here".
            text({x0 + m + 4 * u, tt, x1 - m, tb}, v.loading ? "TUNING IN ..." : "NO SIGNAL  -  SCORES YOU SET ARE KEPT AND SENT LATER",
                 false, dim, plate);
        } else {
            text({x0 + m + 4 * u, tt, x1 - m, tb}, kLeaderboardBoardEntry[board], false, pale, plate);
        }
    }

    // 8) Bottom controls bar (exact Companions / Character Select style: dark bar + gold-rimmed red BACK plate).
    {
        const int fy0 = y1 - foot, fy1 = y1;
        const int back_w = std::max(108, bw * 16 / 100);
        const int back_x0 = x1 - back_w;
        fill(x0, fy0, back_x0 - m / 2, fy1, dark);
        const std::string prompts = (font && bw >= 860)
            ? "{A} REPLAY  {LR} BOARD  {LB:Q}{RB:E} PERIOD  {LT:PGUP}{RT:PGDN} PAGE  {Y:F} ME"
            : bw >= 740
                ? "{A} REPLAY  {LR} BOARD  {LB:Q}{RB:E} PERIOD  {Y:F} ME"
                : "{A} REPLAY  {LR} BOARD  {LB:Q}{RB:E} TIME  {Y:F} ME";
        text({x0 + m / 2, fy0 + foot * 26 / 100, back_x0 - m, fy1 - foot * 26 / 100}, prompts, false, hint, dark);

        fill(back_x0, fy0, x1, fy1, flash ? gold : RGB(190, 150, 60));
        fill(back_x0 + u, fy0 + u, x1 - u, fy1 - u, red);
        text({back_x0 + u * 2, fy0 + foot * 24 / 100, x1 - u * 2, fy1 - foot * 24 / 100}, "{B} BACK", false, white, red, DT_CENTER);
    }

    if (gdi) DeleteObject(gdi);
    return visible;
}

// ---------------------------------------------------------------- screen
class GlobalLeaderboardScreen {
public:
    bool archived_replay(int rank) const {
        const auto& rows = wide_[nav.period].rows;
        return nav.board == kBoardWidescreen && rank > 0 && rank <= int(rows.size()) && rows[rank-1].archived_replay;
    }
    const WideStandings& menu_standings(rl::lb::Client& client, std::int64_t now) {
        wide_[0].sync(client, "all", now, false);
        return wide_[0];
    }
    LeaderboardNav nav;
    bool is_open() const { return open_; }
    void open(int board) {
        open_ = true;
        nav = {};
        nav.board = std::clamp(board, 0, kLeaderboardBoardCount - 1);
        nav.total = -1;
        first_request_ = true;
        replay_wanted_ = false;
    }
    // Reopen where the viewer left (after a replay), refetching nothing that is still fresh.
    void reopen() { open_ = true; first_request_ = true; replay_wanted_ = false; }
    void close() { open_ = false; }
    bool input(LeaderboardInput in) {
        if (in == LeaderboardInput::Replay) { replay_wanted_ = true; return true; }
        const int board = nav.board, period = nav.period;
        if (!nav.apply(in)) { open_ = false; return false; }
        if (nav.board != board || nav.period != period) {
            nav.total = -1;
            first_request_ = true;
            replay_note.clear();
        }
        return true;
    }
    // A REPLAY press on a loaded row: that row (its replay_id may be 0 = no replay).
    bool take_replay_request(const rl::lb::Client& client, rl::lb::Row& out) {
        if (!replay_wanted_) return false;
        replay_wanted_ = false;
        return selected_row(client, out);
    }
    bool selected_row(const rl::lb::Client& client, rl::lb::Row& out) const { return row_at(client, nav.selected, out); }
    // Any loaded row of the open view by its index (rank - 1).
    bool row_at(const rl::lb::Client& client, int index, rl::lb::Row& out) const {
        if (index < 0) return false;
        if (nav.board == kBoardWidescreen) {
            const auto& rows = wide_[nav.period].rows;
            if (index >= int(rows.size())) return false;
            out = rows[index];
            return true;
        }
        const int size = std::max(1, client.page_size());
        const int offset = (index / size) * size;
        rl::lb::Page page;
        if (!client.page(kLeaderboardBoards[nav.board], kLeaderboardPeriods[nav.period], offset, page)) return false;
        const int local = index - offset;
        if (local < 0 || local >= int(page.rows.size())) return false;
        out = page.rows[std::size_t(local)];
        return true;
    }
    // Replay preparation shown on the selected row (see LeaderboardView).
    std::uint64_t replay_busy = 0;
    double replay_progress = -1.0;
    std::string replay_note;
    std::function<void(HDC, int, RECT, bool)> sprite;
    std::function<const char*(int)> character_name;

    // Issue only the requests the current view needs (client throttles repeats).
    void sync(rl::lb::Client& client, std::int64_t now) {
        if (!open_ || !client.configured()) return;
        const std::string board = kLeaderboardBoards[nav.board], period = kLeaderboardPeriods[nav.period];
        const int size = client.page_size();
        const bool force = nav.refresh;
        nav.refresh = false;
        if (nav.board == kBoardWidescreen) {
            auto& w = wide_[nav.period];
            w.sync(client, period, now, force);
            nav.my_row = w.me.found ? w.me.rank - 1 : -1;
            nav.total = w.available && (!w.rows.empty() || !w.loading) ? int(w.rows.size()) : -1;
            if (nav.find_me && (w.me.found || !w.loading)) {
                nav.find_me = false;
                if (w.me.found) nav.restore = nav.my_row;
            }
            if (!w.loading) nav.settle();
            nav.clamp();
            return;
        }
        if (first_request_ || force) {
            client.request_rank(board, period, force);
            first_request_ = false;
        }
        rl::lb::MyRank me;
        const bool have_me = client.rank(board, period, me);
        nav.my_row = have_me && me.found ? me.rank - 1 : -1;
        if (nav.find_me && have_me) {
            nav.find_me = false;
            if (me.found) {
                nav.total = std::max(nav.total, me.total);
                nav.restore = -1;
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
            nav.settle();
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
        v.older_replay = archived_replay(nav.selected + 1);
        v.configured = client.configured();
        v.offline = client.offline();
        const auto& wide = wide_[nav.period];
        if (nav.board == kBoardWidescreen) {
            v.standings = &wide;
            v.me = wide.me; v.have_me = wide.available; v.loading = wide.loading;
        } else v.have_me = client.rank(board, period, v.me);
        v.now = now;
        v.me_pid = client.pid();
        v.sprite = sprite;
        v.character_name = character_name;
        v.replay_busy = replay_busy;
        v.replay_progress = replay_progress;
        v.replay_note = replay_note;
        v.replay_cached = [&client](std::uint64_t id) { return client.has_cached_replay(id); };
        const int size = std::max(1, client.page_size());
        // Rows come from the cached pages; the fetch time is taken from the first page shown.
        std::deque<rl::lb::Page> pages;   // stable addresses for returned rows
        std::vector<int> page_offsets;
        std::int64_t fetched = nav.board == kBoardWidescreen ? wide.fetched : 0;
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
            if (index < 0) return nullptr;
            if (nav.board == kBoardWidescreen)
                return index < int(wide.rows.size()) ? &wide.rows[index] : nullptr;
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
    WideStandings wide_[3];
    bool open_ = false;
    bool first_request_ = true;
    bool replay_wanted_ = false;
};

// Watches global leaderboard snapshots across every board and emits only newly
// entered scores from any player in the world since this session began. The
// first snapshot per board seeds the baseline without announcing historical
// scores, and locally submitted scores are deduplicated.
class GlobalLeaderboardFeed {
public:
    struct Entry {
        std::string name;
        std::uint64_t score = 0;
        int rank = 0;
        int board = 0;   // kBoardArcade / kBoardWidescreen
    };

    explicit GlobalLeaderboardFeed(std::int64_t session_start_unix = 0) : session_start_(session_start_unix) {
        watermark_.fill(session_start_unix);
    }

    void reset(std::int64_t session_start_unix) {
        session_start_ = session_start_unix;
        seeded_.fill(false);
        watermark_.fill(session_start_unix);
        for (auto& s : seen_) s.clear();
        for (auto& l : local_) l.clear();
    }

    void note_local(int board, const std::string& name, std::uint64_t score) {
        auto& loc = local_[slot(board)];
        if (loc.size() >= 64) loc.erase(loc.begin());
        loc.push_back(upper(name) + "\t" + std::to_string(score));
    }

    std::vector<Entry> ingest(int board, const rl::lb::Page& page) {
        const std::size_t b = slot(board);
        std::vector<Entry> fresh;
        std::int64_t max_ts = watermark_[b];
        if (!seeded_[b]) {
            seeded_[b] = true;
            for (const auto& r : page.rows) {
                if (r.ts > max_ts) max_ts = r.ts;
                remember(seen_[b], row_key(r));
            }
            watermark_[b] = std::max(session_start_, max_ts);
            return fresh;
        }
        struct Candidate { Entry e; std::int64_t ts; };
        std::vector<Candidate> found;
        for (const auto& r : page.rows) {
            if (r.ts > max_ts) max_ts = r.ts;
            const std::string key = row_key(r);
            if (r.rank <= 0 || r.ts <= watermark_[b] || r.ts < session_start_) {
                remember(seen_[b], key);
                continue;
            }
            if (has(seen_[b], key)) continue;
            remember(seen_[b], key);
            const std::string lkey = upper(r.name) + "\t" + std::to_string(r.score);
            if (consume_local(local_[b], lkey)) continue;
            found.push_back({{r.name, r.score, r.rank, int(b)}, r.ts});
        }
        watermark_[b] = max_ts;
        std::sort(found.begin(), found.end(), [](const Candidate& a, const Candidate& b) {
            if (a.ts != b.ts) return a.ts < b.ts;
            return a.e.rank < b.e.rank;
        });
        fresh.reserve(found.size());
        for (auto& c : found) fresh.push_back(std::move(c.e));
        return fresh;
    }

private:
    static std::size_t slot(int board) { return std::size_t(std::clamp(board, 0, kLeaderboardBoardCount - 1)); }
    static std::string upper(std::string s) {
        for (char& c : s) if (c >= 'a' && c <= 'z') c = char(c - 'a' + 'A');
        return s;
    }
    static std::string row_key(const rl::lb::Row& r) {
        return r.pid + "\t" + upper(r.name) + "\t" + std::to_string(r.score) + "\t" + std::to_string(r.ts);
    }
    static bool has(const std::deque<std::string>& q, const std::string& k) {
        return std::find(q.begin(), q.end(), k) != q.end();
    }
    static void remember(std::deque<std::string>& q, const std::string& k) {
        if (has(q, k)) return;
        if (q.size() >= 256) q.pop_front();
        q.push_back(k);
    }
    static bool consume_local(std::vector<std::string>& loc, const std::string& k) {
        const auto it = std::find(loc.begin(), loc.end(), k);
        if (it == loc.end()) return false;
        loc.erase(it);
        return true;
    }

    std::int64_t session_start_ = 0;
    std::array<bool, kLeaderboardBoardCount> seeded_{};
    std::array<std::int64_t, kLeaderboardBoardCount> watermark_{};
    std::array<std::deque<std::string>, kLeaderboardBoardCount> seen_{};
    std::array<std::vector<std::string>, kLeaderboardBoardCount> local_{};
};

}  // namespace stv::host
