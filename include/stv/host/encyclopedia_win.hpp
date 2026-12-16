#pragma once
// MAIN MENU > ENCYCLOPEDIA: every enemy and boss in the game, all on file from the start.
// A 320x180 pixel stage (integer-scaled) dressed as the show's own set: bulb marquee, the roster
// down the left, the selected enemy big on a spotlit podium in front of the studio curtain
// playing its animations, and its file on the right (role, threat, attack, how to beat it and
// what the host has to say). Sprites and palettes are drawn from the player's own L8 ROM through
// the address tables in encyclopedia_frames.inc (tools/dev/encyclopedia_export.py); an image
// whose ROM pixels do not match the expected CRC is skipped. The set is original port art.
// Host presentation only: never touches machine state.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include "stv/gsp/machine.hpp"
#include "stv/host/arcade_menu_win.hpp"
#include "stv/host/characters.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <iterator>
#include <string>
#include <vector>

namespace stv::host {

namespace ency {
#include "stv/host/encyclopedia_frames.inc"

enum class Class : std::uint8_t { Foot, Machine, Hazard, Boss };
inline constexpr const char* kClassName[4] = {"FOOT SOLDIERS", "MACHINES", "HAZARDS", "BOSSES"};
inline constexpr std::uint32_t kClassRgb[4] = {0x4ade5au, 0x46c8f0u, 0xffa030u, 0xff3c3cu};

inline constexpr int kRetailEnemies = int(std::size(kEncyEnemyFrames));

// Integrated roster: all retail enemies grouped cleanly into the 4 classes.
struct Info { Class cls; const char* role; int threat; const char* attack; const char* beat; const char* note; };
struct RosterEntry { int src_idx; Info info; };
inline constexpr RosterEntry kRoster[] = {
    // ---- FOOT SOLDIERS
    {0, {Class::Foot, "CLUB GRUNT", 1,
     "Pours through the doors by the dozen and clubs any contestant he can reach.",
     "One hit drops him. Keep moving, fire into the crowd and never let a gang pin you in a corner.",
     "The studio's cheapest labour. Ratings soar every time a wave gets mowed down."}},
    {1, {Class::Foot, "HEAVY BRAWLER", 2,
     "A purple bruiser who stomps in with the grunts and pounds you with a heavy two-handed swing.",
     "Keep him at range and hold your fire on him. Do not let him close the gap.",
     "Twice the meat, half the brains."}},
    {2, {Class::Foot, "WALKING BOMB", 3,
     "Waddles in, swells up and blows himself apart in a spray of red-hot shrapnel.",
     "Pop him at long range so the shrapnel lands far from you, then dodge the fragments.",
     "Contestants agree: the fragments hurt more than the bang."}},
    // ---- MACHINES
    {3, {Class::Machine, "ROLLING DROID", 2,
     "Rolls straight at you in packs. A hit sends it spinning back toward the wall before it recovers and comes again.",
     "Keep firing to keep it spinning, and finish the pack before it closes in.",
     "Comes in several paint jobs. They all crash the same."}},
    {4, {Class::Machine, "HEAVY DROID", 3,
     "The bigger model of the rolling droid, barrelling through the crowd to run you down.",
     "Focus your fire on it early. Spread shots and rockets make short work of it.",
     "Built from the same kit, just more of it."}},
    {5, {Class::Machine, "HUNTER DROID", 3,
     "Picks a contestant and floats after them, glowing through warning colours and zapping laser fire.",
     "Track it as it drifts and keep shooting. It bursts in a splash of light.",
     "The crew calls them the studio lights that bite back."}},
    {6, {Class::Machine, "ARMOURED UNIT", 4,
     "Rolls in on treads while its gunner swings the turret to track you and fires shells that bounce round the room.",
     "Circle it so the turret is always catching up, and pour fire into it. Watch the rebounds.",
     "Every arena needs a little heavy armour."}},
    {7, {Class::Machine, "TURRET GUNNER", 3,
     "Mans a gun post on the arena wall, swings to the best angle and blasts flames at the nearest player.",
     "Stay off his line of fire and take him out from the side.",
     "Paid by the hour. Shoots by the second."}},
    {8, {Class::Machine, "FLYING SAUCER", 3,
     "Bounces around the arena and fills it with swarms of glowing balls.",
     "Blow it up before the room fills. Enough hits and the whole saucer goes up.",
     "Out of this world. Out of your way? Never."}},
    // ---- HAZARDS
    {9, {Class::Hazard, "CREEPER", 2,
     "Slithers across the arena floor in winding paths. One touch is all it takes.",
     "It is thin and fast: aim ahead of the bends and do not stand in its path.",
     "Fresh from the jungle set."}},
    {10, {Class::Hazard, "LAND MINE", 2,
     "Scattered across the floor when the wave begins. Step on one and you are toast.",
     "Watch your footing and weave between them. No boots make you safe.",
     "Sit still. Look innocent. Ruin your day."}},
    {11, {Class::Hazard, "RAZOR CHASER", 4,
     "A lethal spinning razor blade that bursts from arena doors during combat waves and surges faster with white sparks when critically damaged.",
     "Concentrated fire pushes it back and detonates it in a chain-reacting mine blast; grenades, blades, and rings shred it fast.",
     "It used to wait for stragglers. Now it brings its own fireworks!"}},
    // ---- BOSSES
    {12, {Class::Boss, "ARENA 1 BOSS", 5,
     "A giant on tank treads. He rolls after you, flails his fists and fires beams across the floor.",
     "Blast him apart piece by piece while you circle. Dodge the fists and the beams.",
     "The host's favourite. Half man, half tank, all attitude."}},
    {13, {Class::Boss, "ARENA 2 BOSS", 5,
     "A huge face behind a ring of armoured shells. The shells open to unleash photon blasts and cannon fire.",
     "Hit him hard when the shells open, and keep moving through the photon storm.",
     "Under that face, something far uglier is waiting."}},
    {14, {Class::Boss, "ARENA 3 BOSS", 5,
     "A monstrous armoured cobra with a body of steel balls that breathes fire across the arena.",
     "Stay clear of the head and its flames, and pick its body apart.",
     "Big. Mean. Scaly. Fire-breathing. Next question."}},
};
static_assert(std::size(kRoster) == std::size(kEncyEnemyFrames), "one roster entry per enemy");
inline constexpr int kEnemies = int(std::size(kRoster));
}  // namespace ency

class EnemyEncyclopedia {
public:
    static constexpr int kW = 320, kH = 180;

    void open(unsigned long long ms) { open_ = true; opened_ = 0; anim_ = 0; anim_ms_ = switch_ms_ = ms ? ms : 1; cursor_y_ = -1; }
    void close() { open_ = false; }
    bool is_open() const { return open_; }
    int selected() const { return sel_; }

    // Controls: UP/DOWN (D-PAD) pick the enemy, LEFT/RIGHT its animation, LB/RB (Q/E, PGUP/PGDN)
    // jump between classes, A (ENTER) toggles AUTO (cycle every animation) / HOLD (loop one),
    // HOME/END first/last, B (ESC) backs out.
    void key(WPARAM wp, unsigned long long ms) {
        const int n = ency::kEnemies;
        auto pick = [&](int s) {
            s = (s % n + n) % n;
            if (s == sel_) return;
            sel_ = s; anim_ = 0; anim_ms_ = switch_ms_ = ms ? ms : 1;
        };
        auto cls = [](int s) { return int(ency::kRoster[s].info.cls); };
        switch (wp) {
        case VK_UP: pick(sel_ - 1); break;
        case VK_DOWN: pick(sel_ + 1); break;
        case VK_LEFT: case VK_RIGHT: {
            const int c = anim_count(sel_);
            anim_ = (anim_ + (wp == VK_LEFT ? c - 1 : 1)) % c; anim_ms_ = ms ? ms : 1; anim_pop_ = anim_ms_;
            break;
        }
        case 'Q': case VK_PRIOR: {   // first enemy of this class, or of the previous class if already there
            auto start = [&](int s) { while (s > 0 && cls(s - 1) == cls(s)) --s; return s; };
            const int here = start(sel_);
            pick(sel_ > here ? here : start((here + n - 1) % n));
            break;
        }
        case 'E': case VK_NEXT: {
            int s = sel_;
            while (s < n && cls(s) == cls(sel_)) ++s;
            pick(s >= n ? 0 : s);
            break;
        }
        case VK_HOME: pick(0); break;
        case VK_END: pick(n - 1); break;
        case VK_RETURN: case VK_SPACE: auto_ = !auto_; anim_ms_ = ms ? ms : 1; anim_pop_ = anim_ms_; break;
        case VK_ESCAPE: case VK_BACK: open_ = false; break;
        default: break;
        }
    }

    void draw(HDC dc, int cw, int ch, const ArcadeMenuFont* font, const gsp::Machine& m, unsigned long long ms) {
        if (!open_ || cw < kW || ch < kH) return;
        if (!opened_) opened_ = ms ? ms : 1;
        const unsigned long long t = ms >= opened_ ? ms - opened_ : 0;
        bind(m);
        advance(ms);
        const int k = std::max(1, std::min(cw / kW, ch / kH));
        const int ox = (cw - kW * k) / 2, oy = (ch - kH * k) / 2;
        canvas_.assign(std::size_t(kW) * kH, 0);
        backdrop(t);
        roster_stage(ms);
        chamber(m, k, t, ms);
        dossier_stage(t);
        RECT all{0, 0, cw, ch};
        SetDCBrushColor(dc, RGB(2, 4, 8));
        FillRect(dc, &all, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
        BITMAPINFO bi{};
        bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bi.bmiHeader.biWidth = kW; bi.bmiHeader.biHeight = -kH;
        bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32;
        SetStretchBltMode(dc, COLORONCOLOR);
        StretchDIBits(dc, ox, oy, kW * k, kH * k, 0, 0, kW, kH, canvas_.data(), &bi, DIB_RGB_COLORS, SRCCOPY);
        specimen(dc, m, k, ox, oy, ms);
        text_layer(dc, font, k, ox, oy, ms);
    }

private:
    // ---- layout (stage pixels)
    static constexpr int kListX0 = 5, kListX1 = 80, kListY = 24, kRowH = 9;
    static constexpr int kChX0 = 85, kChX1 = 215, kChY0 = 22, kChY1 = 166, kPadY = 139;
    static constexpr int kInX0 = 219, kInX1 = 315, kInY0 = 22, kInY1 = 166, kQuoteY = 130;
    static constexpr std::uint32_t kClear = 0xff00ff01u;
    static constexpr std::uint32_t kPanel = 0x120a1au, kGold = 0xffd24eu, kRed = 0x7f1a1cu, kDark = 0x0a0610u;

    // ---- ROM binding: decoded image headers and palettes for this ROM revision
    struct Img { int w = 0, h = 0, ax = 0, ay = 0, stride = 0; std::size_t off = 0; bool ok = false; };
    mutable std::vector<Img> img_;
    mutable std::vector<std::vector<std::uint8_t>> shadow_;   // per image: 1 = retail drop-shadow pixel, not drawn
    mutable std::vector<std::uint8_t> img_ready_;
    mutable std::vector<std::uint8_t> decode_px_;
    std::vector<std::array<std::uint32_t, 64>> pal_;
    std::vector<std::array<bool, 64>> dark_;   // pens dark enough to be the retail checker drop shadow
    std::vector<int> pal_n_;
    std::uint64_t rev_ = ~0ull; std::size_t gfx_size_ = 0;
    void bind(const gsp::Machine& m) {
        if (rev_ == m.static_revision && gfx_size_ == m.gfx.size() && img_.size() == std::size(ency::kEncyImage)) return;
        rev_ = m.static_revision; gfx_size_ = m.gfx.size();
        content_ok_.clear();
        auto word = [&](std::uint32_t a) -> std::uint32_t {
            const std::uint32_t i = (a - 0xff800000u) >> 4;
            return a >= 0xff800000u && i < m.prog.size() ? m.prog[i] : 0u;
        };
        pal_.assign(std::size(ency::kEncyPalette), {});
        pal_n_.assign(std::size(ency::kEncyPalette), 0);
        dark_.assign(std::size(ency::kEncyPalette), {});
        for (std::size_t p = 0; p < std::size(ency::kEncyPalette); ++p) {
            const std::uint32_t a = ency::kEncyPalette[p].addr;
            const int n = std::min<int>(64, int(word(a)));
            auto ch5 = [](unsigned f) { return (f << 3) | (f >> 2); };
            for (int i = 0; i < n; ++i) {
                const std::uint32_t v = word(a + 16u * std::uint32_t(i + 1));
                pal_[p][std::size_t(i)] = (ch5((v >> 10) & 31u) << 16) | (ch5((v >> 5) & 31u) << 8) | ch5(v & 31u);
                dark_[p][std::size_t(i)] = ((v >> 10) & 31u) <= 4 && ((v >> 5) & 31u) <= 4 && (v & 31u) <= 4;
            }
            pal_n_[p] = n;
        }
        img_.assign(std::size(ency::kEncyImage), {});
        shadow_.assign(std::size(ency::kEncyImage), {});
        img_ready_.assign(std::size(ency::kEncyImage), 0);
    }
    void ensure_img(const gsp::Machine& m, std::size_t i) const {
        if (i >= img_ready_.size() || img_ready_[i]) return;
        img_ready_[i] = 1;
        auto word = [&](std::uint32_t a) -> std::uint32_t {
            const std::uint32_t idx = (a - 0xff800000u) >> 4;
            return a >= 0xff800000u && idx < m.prog.size() ? m.prog[idx] : 0u;
        };
        const auto& e = ency::kEncyImage[i];
        Img& r = img_[i];
        r.w = int(word(e.header)); r.h = int(word(e.header + 0x10));
        r.ax = std::int16_t(word(e.header + 0x20)); r.ay = std::int16_t(word(e.header + 0x30));
        std::uint32_t src = word(e.header + 0x40) | (word(e.header + 0x50) << 16);
        if (src >= 0x02000000u) src -= 0x02000000u;
        r.off = src >> 3; r.stride = (r.w + 3) & ~3;
        if (r.w <= 0 || r.h <= 0 || r.w > 400 || r.h > 300 || r.off + std::size_t(r.stride) * std::size_t(r.h) > m.gfx.size()) return;
        auto& px = decode_px_;
        px.resize(std::size_t(r.w) * std::size_t(r.h));
        for (int y = 0; y < r.h; ++y)
            std::copy_n(m.gfx.begin() + std::ptrdiff_t(r.off + std::size_t(y) * std::size_t(r.stride)), r.w, px.begin() + std::ptrdiff_t(y * r.w));
        r.ok = character::crc32(px.data(), px.size()) == e.crc;
        if (!r.ok) return;
        // Retail drop shadow: a checker of one dark pen. Seeds are dark pixels with no same-pen
        // 4-neighbour; from there it is followed up and along the checker (diagonal-below or
        // two-apart in the row), so dots that touch a same-coloured body go too while solid
        // dark body pixels and outlines stay.
        const auto& dark = dark_[e.palette];
        auto& sh = shadow_[i];
        sh.assign(px.size(), 0);
        auto pen = [&](int x, int y) -> int { return x < 0 || y < 0 || x >= r.w || y >= r.h ? -1 : px[std::size_t(y * r.w + x)]; };
        auto gone = [&](int x, int y) { return x >= 0 && y >= 0 && x < r.w && y < r.h && sh[std::size_t(y * r.w + x)]; };
        for (int y = r.h - 1; y >= 0; --y) {
            auto cand = [&](int x) {
                const int c = pen(x, y);
                return c > 0 && c < 64 && dark[std::size_t(c)] && pen(x - 1, y) != c && pen(x + 1, y) != c && (pen(x, y + 1) != c || gone(x, y + 1));
            };
            for (int x = 0; x < r.w; ++x)
                if (cand(x) && (pen(x, y - 1) != pen(x, y) || gone(x - 1, y + 1) || gone(x + 1, y + 1)) &&
                    (gone(x - 1, y + 1) || gone(x + 1, y + 1) || (pen(x, y - 1) != pen(x, y) && pen(x, y + 1) != pen(x, y))))
                    sh[std::size_t(y * r.w + x)] = 1;
            for (int x = 2; x < r.w; ++x) if (!gone(x, y) && cand(x) && gone(x - 2, y)) sh[std::size_t(y * r.w + x)] = 1;
            for (int x = r.w - 3; x >= 0; --x) if (!gone(x, y) && cand(x) && gone(x + 2, y)) sh[std::size_t(y * r.w + x)] = 1;
        }
    }

    // ---- animation clock
    static constexpr int kVisRows = 15;
    bool open_ = false, auto_ = true;
    int sel_ = 0, anim_ = 0, scroll_ = 0;
    unsigned long long opened_ = 0, anim_ms_ = 1, switch_ms_ = 1, anim_pop_ = 0;
    float cursor_y_ = -1.f;
    static int src_idx(int s) { return ency::kRoster[s].src_idx; }
    static const ency::Info& info_of(int s) { return ency::kRoster[s].info; }
    static const char* enemy_name(int s) {
        return ency::kEncyEnemyFrames[src_idx(s)].name;
    }
    static int anim_count(int s) { return ency::kEncyEnemyFrames[src_idx(s)].count; }
    const char* anim_name() const {
        return ency::kEncyAnim[ency::kEncyEnemyFrames[src_idx(sel_)].first + anim_].name;
    }
    int anim_frame_count() const {
        return ency::kEncyAnim[ency::kEncyEnemyFrames[src_idx(sel_)].first + anim_].count;
    }
    unsigned anim_tick_ms() const {
        const unsigned t = unsigned(ency::kEncyAnim[ency::kEncyEnemyFrames[src_idx(sel_)].first + anim_].ticks);
        return std::max(1u, t * 1000u / 60u);
    }
    int frame_index(unsigned long long ms) const {
        const int cnt = anim_frame_count();
        const unsigned long long age = ms >= anim_ms_ ? ms - anim_ms_ : 0;
        return cnt ? int((age / anim_tick_ms()) % cnt) : 0;
    }
    void advance(unsigned long long ms) {
        if (!auto_) return;
        const int cnt = anim_frame_count();
        const unsigned long long loop = std::max(1ull, std::uint64_t(anim_tick_ms()) * std::uint64_t(cnt));
        const unsigned long long dwell = std::max(2600ull, loop * (loop < 700 ? 3 : 2));
        if (ms >= anim_ms_ && ms - anim_ms_ >= dwell) {
            anim_ = (anim_ + 1) % anim_count(sel_);
            anim_ms_ = anim_pop_ = ms ? ms : 1;
        }
    }

    // ---- pixel helpers
    std::vector<std::uint32_t> canvas_, layer_;
    void put(int x, int y, std::uint32_t c) { if (x >= 0 && y >= 0 && x < kW && y < kH) canvas_[std::size_t(y) * kW + x] = c; }
    void rect(int x0, int y0, int x1, int y1, std::uint32_t c) {
        for (int y = std::max(0, y0); y < std::min(kH, y1); ++y) for (int x = std::max(0, x0); x < std::min(kW, x1); ++x) canvas_[std::size_t(y) * kW + x] = c;
    }
    static std::uint32_t mix(std::uint32_t a, std::uint32_t b, int t256) {
        t256 = std::clamp(t256, 0, 256);
        auto c = [&](int s) { const int x = int((a >> s) & 255), y = int((b >> s) & 255); return std::uint32_t(x + (y - x) * t256 / 256) << s; };
        return c(16) | c(8) | c(0);
    }
    void blend(int x, int y, std::uint32_t c, int t256) {
        if (x >= 0 && y >= 0 && x < kW && y < kH) { auto& d = canvas_[std::size_t(y) * kW + x]; d = mix(d, c, t256); }
    }
    void frame_box(int x0, int y0, int x1, int y1, std::uint32_t rim, std::uint32_t face) {
        rect(x0 + 2, y0 + 2, x1 + 2, y1 + 2, 0x020306u);   // drop shadow
        rect(x0, y0, x1, y1, rim);
        rect(x0 + 1, y0 + 1, x1 - 1, y1 - 1, face);
    }
    static std::uint32_t cls_rgb(int s) { return ency::kClassRgb[int(info_of(s).cls)]; }
    static COLORREF cref(std::uint32_t c) { return RGB((c >> 16) & 255, (c >> 8) & 255, c & 255); }

    // ---- set: dark studio, bulb marquee across the top
    void backdrop(unsigned long long t) {
        for (int y = 0; y < kH; ++y) { const std::uint32_t c = mix(0x180a1eu, 0x06030au, y * 256 / kH); for (int x = 0; x < kW; ++x) put(x, y, c); }
        rect(0, 0, kW, 17, kRed);
        rect(0, 17, kW, 18, kGold);
        const int chase = int(t / 110);
        for (int i = 0, x = 3; x < kW - 4; ++i, x += 6) {
            rect(x, 1, x + 2, 3, (i + chase) % 3 == 0 ? 0xfffadcu : 0xc86e1eu);
            rect(x, 14, x + 2, 16, (i + chase + 1) % 3 == 0 ? 0xfffadcu : 0xc86e1eu);
        }
        rect(0, kH - 12, kW, kH - 11, kRed);
        rect(0, kH - 11, kW, kH, kDark);
    }

    // ---- roster: one row per enemy, class tab, sliding cursor glow, boss skulls
    void skull(int x, int y, std::uint32_t c) {
        static constexpr const char* kSkull[5] = {".XXX.", "X.X.X", "XXXXX", ".XXX.", ".X.X."};
        for (int j = 0; j < 5; ++j) for (int i = 0; i < 5; ++i) if (kSkull[j][i] == 'X') put(x + i, y + j, c);
    }
    std::uint32_t row_paper(int s) const { return s == sel_ ? mix(cls_rgb(s), 0x000000u, 150) : (s & 1 ? 0x1a1024u : 0x160c20u); }
    void roster_stage(unsigned long long ms) {
        const int n = ency::kEnemies;
        const int vis = std::min(n, kVisRows);
        if (sel_ < scroll_) scroll_ = sel_;
        if (sel_ >= scroll_ + vis) scroll_ = sel_ - vis + 1;
        scroll_ = std::clamp(scroll_, 0, std::max(0, n - vis));

        frame_box(kListX0 - 2, kChY0, kListX1 + 2, kListY + vis * kRowH + 2, kGold, kPanel);
        for (int row = 0; row < vis; ++row) {
            const int s = scroll_ + row;
            const int y = kListY + row * kRowH;
            const std::uint32_t c = cls_rgb(s);
            const bool on = s == sel_;
            rect(kListX0, y, kListX0 + 2, y + kRowH - 1, on ? c : mix(c, kPanel, 150));
            rect(kListX0 + 3, y, kListX1, y + kRowH - 1, row_paper(s));
            if (row > 0 && info_of(s).cls != info_of(s - 1).cls) rect(kListX0, y - 1, kListX1, y, 0x5a4a20u);
            if (info_of(s).cls == ency::Class::Boss) skull(kListX1 - 7, y + 1, on ? 0xffffffu : 0xb03030u);
        }
        // Crisp gold scroll triangles when more enemies exist above/below
        const int midx = (kListX0 + kListX1) / 2;
        if (scroll_ > 0) {
            put(midx, kChY0 + 1, kGold);
            rect(midx - 1, kChY0 + 2, midx + 2, kChY0 + 3, kGold);
            rect(midx - 2, kChY0 + 3, midx + 3, kChY0 + 4, kGold);
        }
        if (scroll_ + vis < n) {
            const int by = kListY + vis * kRowH;
            rect(midx - 2, by - 1, midx + 3, by, kGold);
            rect(midx - 1, by, midx + 2, by + 1, kGold);
            put(midx, by + 1, kGold);
        }

        // Cursor glow eases toward the selected visible row.
        const float target = float(kListY + (sel_ - scroll_) * kRowH);
        if (cursor_y_ < 0) cursor_y_ = target;
        cursor_y_ += (target - cursor_y_) * 0.35f;
        if (std::fabs(target - cursor_y_) < 0.5f) cursor_y_ = target;
        const int cy = int(std::lround(cursor_y_));
        const int pulse = 120 + int(80 * std::sin(double(ms) / 160.0));
        const std::uint32_t g = cls_rgb(sel_);
        for (int x = kListX0 - 1; x <= kListX1; ++x) { blend(x, cy - 1, g, pulse); blend(x, cy + kRowH - 1, g, pulse); }
        for (int y = cy - 1; y <= cy + kRowH - 1; ++y) { blend(kListX0 - 1, y, g, pulse); blend(kListX1, y, g, pulse); }
        const int ax = kListX1 + 1 + int((ms / 200) & 1);
        for (int i = 0; i < 3; ++i) rect(ax + i, cy + 1 + i, ax + i + 1, cy + kRowH - 2 - i, g);
    }

    // ---- specimen chamber
    struct Box { int x0 = 0, y0 = 0, x1 = 0, y1 = 0; };
    // Every drawn pixel of frame f as f(x, y, rgb), x/y in sprite pixels relative to the object
    // point. The retail drop shadow (a checker of one dark pen: no same-pen 4-neighbour) is left
    // out: the podium draws its own, and the shadow must not count as the enemy's feet.
    template <class F>
    void each_pixel(const gsp::Machine& m, int f, F&& fn) const {
        const auto& fr = ency::kEncyFrame[f];
        for (int p = fr.first; p < fr.first + fr.count; ++p) {
            const auto& pt = ency::kEncyPart[p];
            ensure_img(m, std::size_t(pt.image));
            const Img& im = img_[pt.image];
            if (!im.ok) continue;
            const int pi = ency::kEncyImage[pt.image].palette;
            const auto& pal = pal_[std::size_t(pi)];
            const int pn = pal_n_[std::size_t(pi)];
            const auto& sh = shadow_[pt.image];
            auto at = [&](int i, int j) { return m.gfx[im.off + std::size_t(j) * std::size_t(im.stride) + std::size_t(i)]; };
            auto one = [&](bool mir) {
                for (int j = 0; j < im.h; ++j)
                    for (int i = 0; i < im.w; ++i) {
                        const std::uint8_t pen = at(i, j);
                        if (!pen || pen >= pn) continue;
                        if (sh[std::size_t(j * im.w + i)]) continue;
                        fn((mir ? im.ax - 1 - i : i - im.ax) + pt.dx, j - im.ay + pt.dy, pal[pen]);
                    }
            };
            if (pt.flags & 2) { one(false); one(true); } else one((pt.flags & 1) != 0);
        }
    }
    // What animation a actually draws (union of its frames, shadow excluded): the enemy is
    // scaled, centred and stood on the podium by this box, never by the image headers.
    std::vector<Box> content_;
    std::vector<char> content_ok_;
    const Box& content_box(const gsp::Machine& m, int a) {
        if (content_ok_.size() != std::size(ency::kEncyAnim)) { content_.assign(std::size(ency::kEncyAnim), {}); content_ok_.assign(std::size(ency::kEncyAnim), 0); }
        if (content_ok_[std::size_t(a)]) return content_[std::size_t(a)];
        Box b{1 << 20, 1 << 20, -(1 << 20), -(1 << 20)};
        const auto& an = ency::kEncyAnim[a];
        for (int f = an.first; f < an.first + an.count; ++f)
            each_pixel(m, f, [&](int x, int y, std::uint32_t) {
                b.x0 = std::min(b.x0, x); b.x1 = std::max(b.x1, x + 1); b.y0 = std::min(b.y0, y); b.y1 = std::max(b.y1, y + 1);
            });
        if (b.x1 <= b.x0) b = {-8, -8, 8, 8};
        content_ok_[std::size_t(a)] = 1;
        return content_[std::size_t(a)] = b;
    }
    // Room for the enemy on the stage (stage pixels): between the header strip and the podium top.
    static constexpr int kRoomW = kChX1 - kChX0 - 8, kRoomTop = kChY0 + 11, kFeetY = kPadY + 1;
    // Screen pixels per sprite pixel: twice the in-game size (the game shows 256 lines in the
    // height the 180-line stage fills), reduced only if the enemy's animations would not fit the room.
    int sprite_px(const gsp::Machine& m, int k) {
        auto fit = [&](const Box& b) {
            return std::min(kRoomW * k / std::max(1, b.x1 - b.x0 + 2), (kFeetY - kRoomTop) * k / std::max(1, b.y1 - b.y0 + 2));
        };
        const auto& ef = ency::kEncyEnemyFrames[src_idx(sel_)];
        return std::clamp(std::min(fit(content_box(m, ef.first)), fit(content_box(m, ef.first + anim_))), 1, std::max(1, (2 * k * 180 + 128) / 256));
    }
    // The enemy itself, drawn straight onto the window over the blitted stage: horizontally
    // centred on the podium, lowest drawn row on the podium top, footlight rim round it.
    std::vector<std::uint32_t> spr_, mask_;
    void specimen(HDC dc, const gsp::Machine& m, int k, int ox, int oy, unsigned long long ms) {
        const int cnt = anim_frame_count();
        if (!cnt) return;
        const Box b = content_box(m, ency::kEncyEnemyFrames[src_idx(sel_)].first + anim_);
        const int px = sprite_px(m, k);
        const int W = b.x1 - b.x0 + 2, H = b.y1 - b.y0 + 2;   // one sprite pixel of margin for the rim
        layer_.assign(std::size_t(W) * std::size_t(H), kClear);
        auto plot = [&](int x, int y, std::uint32_t c) {
            const int lx = x - b.x0 + 1, ly = y - b.y0 + 1;
            if (lx >= 0 && ly >= 0 && lx < W && ly < H) layer_[std::size_t(ly) * std::size_t(W) + std::size_t(lx)] = c;
        };
        const auto& an = ency::kEncyAnim[ency::kEncyEnemyFrames[src_idx(sel_)].first + anim_];
        each_pixel(m, an.first + frame_index(ms), plot);
        const unsigned long long since = ms >= switch_ms_ ? ms - switch_ms_ : 0;
        const bool flash = since < 110;
        spr_.assign(layer_.size(), 0); mask_.assign(layer_.size(), 0x00ffffffu);
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x) {
                const std::size_t i = std::size_t(y) * std::size_t(W) + std::size_t(x);
                if (layer_[i] != kClear) { spr_[i] = flash ? 0xffffffu : (layer_[i] ? layer_[i] : 0x010101u); mask_[i] = 0; continue; }
                const bool edge = y < H - 1 && ((x > 0 && layer_[i - 1] != kClear) || (x < W - 1 && layer_[i + 1] != kClear) ||
                                                (y > 0 && layer_[i - std::size_t(W)] != kClear) || layer_[i + std::size_t(W)] != kClear);
                if (edge) { spr_[i] = 0x2a1410u; mask_[i] = 0; }   // dark outline so the enemy reads on the curtain (none under the feet)
            }
        const int cx = ox + (kChX0 + kChX1) * k / 2;
        const int drop = since < 180 ? int(180 - since) * k / 12 : 0;   // drops in on a switch
        const int left = cx - W * px / 2, top = oy + kFeetY * k - (H - 1) * px - drop;
        BITMAPINFO bi{};
        bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER); bi.bmiHeader.biWidth = W; bi.bmiHeader.biHeight = -H;
        bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32;
        const int saved = SaveDC(dc);
        IntersectClipRect(dc, ox + (kChX0 + 1) * k, oy + (kChY0 + 9) * k, ox + (kChX1 - 1) * k, oy + (kChY1 - 1) * k);
        SetStretchBltMode(dc, COLORONCOLOR);
        StretchDIBits(dc, left, top, W * px, H * px, 0, 0, W, H, mask_.data(), &bi, DIB_RGB_COLORS, SRCAND);
        StretchDIBits(dc, left, top, W * px, H * px, 0, 0, W, H, spr_.data(), &bi, DIB_RGB_COLORS, SRCPAINT);
        RestoreDC(dc, saved);
    }

    // ---- the stage: curtain, spotlight, podium, the enemy
    void chamber(const gsp::Machine& m, int k, unsigned long long t, unsigned long long ms) {
        const std::uint32_t tint = cls_rgb(sel_);
        frame_box(kChX0, kChY0, kChX1, kChY1, kGold, kDark);
        const int cx = (kChX0 + kChX1) / 2, floor_y = kPadY - 5;
        for (int y = kChY0 + 9; y < floor_y; ++y)   // curtain folds, darker toward the wings
            for (int x = kChX0 + 1; x < kChX1 - 1; ++x) {
                const int fold = (x - kChX0) % 13, shade = fold < 7 ? fold : 13 - fold;
                put(x, y, mix(mix(0x5a1018u, 0x24060cu, shade * 40), 0x08020au, std::min(210, std::abs(x - cx) * 3 + (floor_y - y) / 2)));
            }
        for (int y = floor_y; y < kChY1 - 1; ++y)   // stage floor
            for (int x = kChX0 + 1; x < kChX1 - 1; ++x) put(x, y, mix(0x2a2030u, 0x0c0810u, (y - floor_y) * 11));
        rect(kChX0 + 1, floor_y, kChX1 - 1, floor_y + 1, 0xb08a30u);
        rect(kChX0 + 1, kChY0 + 1, kChX1 - 1, kChY0 + 9, kDark);   // header strip (class, file number)
        // Spotlight on the podium.
        for (int y = kChY0 + 9; y < kPadY; ++y) {
            const int half = 9 + (y - kChY0 - 9) * 34 / (kPadY - kChY0 - 9);
            for (int x = cx - half; x <= cx + half; ++x) blend(x, y, 0xfff0c8u, 30 + 22 * (y - kChY0) / (kPadY - kChY0));
        }
        // Podium: gold rim, class colour top, chasing rim bulbs.
        const int pr = 42;
        for (int y = -7; y <= 7; ++y)
            for (int x = -pr; x <= pr; ++x) {
                const double e = double(x * x) / double(pr * pr) + double(y * y) / 49.0;
                if (e <= 1.0) put(cx + x, kPadY + y, e > 0.74 ? kGold : mix(tint, 0x100810u, std::clamp(90 + (y + 7) * 10, 0, 230)));
            }
        for (int a = 0; a < 14; ++a) {
            const double ang = a * 6.2831853 / 14 + double(t) / 900.0;
            if (std::sin(ang) < -0.15) continue;
            const int bx = cx + int(std::lround((pr - 3) * std::cos(ang))), by = kPadY + int(std::lround(6 * std::sin(ang)));
            rect(bx, by, bx + 2, by + 1, ((a + int(t / 130)) & 3) == 0 ? 0xffffffu : 0xc86e1eu);
        }

        // Soft shadow under the enemy (the enemy itself goes on in specimen()).
        const Box b = content_box(m, ency::kEncyEnemyFrames[src_idx(sel_)].first + anim_);
        const int shw = std::clamp((b.x1 - b.x0) * sprite_px(m, k) * 4 / (10 * k), 6, pr - 6);
        for (int y = -2; y <= 2; ++y)
            for (int x = -shw; x <= shw; ++x)
                if (double(x * x) / double(shw * shw) + double(y * y) / 5.0 <= 1.0) blend(cx + x, kPadY + y, 0x000000u, 130);

        // Animation name plate under the podium, a dot per animation, arrows either side.
        const int py = kPadY + 11;
        frame_box(cx - 43, py, cx + 43, py + 10, kGold, kRed);
        const int nudge = int((ms / 250) & 1);
        for (int i = 0; i < 3; ++i) {
            rect(cx - 49 - nudge + i, py + 4 - i, cx - 48 - nudge + i, py + 6 + i, kGold);
            rect(cx + 48 + nudge - i, py + 4 - i, cx + 49 + nudge - i, py + 6 + i, kGold);
        }
        const int n = anim_count(sel_), w = n * 4 + (n - 1) * 2, x0 = cx - w / 2;
        for (int i = 0; i < n; ++i) rect(x0 + i * 6, py + 12, x0 + i * 6 + 4, py + 14, i == anim_ ? kGold : 0x4a3a40u);
    }

    // ---- file panel: header band, threat skulls, the host's quote box
    void dossier_stage(unsigned long long t) {
        const std::uint32_t tint = cls_rgb(sel_);
        frame_box(kInX0, kInY0, kInX1, kInY1, kGold, kPanel);
        rect(kInX0 + 1, kInY0 + 1, kInX1 - 1, kInY0 + 15, mix(tint, 0x000000u, 120));
        const int threat = info_of(sel_).threat;
        for (int i = 0; i < 5; ++i)
            skull(kInX0 + 44 + i * 8, kInY0 + 26, i < threat ? mix(0xff3030u, 0xffd060u, int(128 + 120 * std::sin(double(t) / 220.0 + i))) : 0x3a2a40u);
        rect(kInX0 + 3, kQuoteY, kInX1 - 3, kInY1 - 3, kGold);
        rect(kInX0 + 4, kQuoteY + 1, kInX1 - 4, kInY1 - 4, kQuote);
    }
    static constexpr std::uint32_t kQuote = 0x2a1808u;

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

    void text_layer(HDC dc, const ArcadeMenuFont* font, int k, int ox, int oy, unsigned long long ms) {
        auto R = [&](int x0, int y0, int x1, int y1) { return RECT{ox + x0 * k, oy + y0 * k, ox + x1 * k, oy + y1 * k}; };
        auto text = [&](RECT r, const std::string& s, bool large, COLORREF ink, COLORREF paper, UINT align = DT_LEFT) {
            if (font) { font->draw(dc, r, s, large, ink, paper, align); return; }
            SetBkMode(dc, TRANSPARENT); SetTextColor(dc, ink);
            DrawTextA(dc, s.c_str(), int(s.size()), &r, align | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
        };
        const COLORREF gold = cref(kGold), white = RGB(240, 240, 232), soft = RGB(200, 190, 205), panel = cref(kPanel), dark = cref(kDark);
        const std::uint32_t tint = cls_rgb(sel_);
        const auto& inf = info_of(sel_);
        text(R(70, 4, 250, 13), "ENCYCLOPEDIA", true, gold, cref(kRed), DT_CENTER);

        // Roster (15-row window covering all 15 enemies).
        const int vis = std::min(ency::kEnemies, kVisRows);
        for (int row = 0; row < vis; ++row) {
            const int s = scroll_ + row;
            const int y = kListY + row * kRowH;
            const bool on = s == sel_;
            const COLORREF paper = cref(row_paper(s));
            char num[8]; std::snprintf(num, sizeof num, "%02d", s + 1);
            text(R(kListX0 + 4, y + 1, kListX0 + 13, y + kRowH - 2), num, false, on ? white : cref(mix(cls_rgb(s), kPanel, 90)), paper);
            const int right = info_of(s).cls == ency::Class::Boss ? kListX1 - 9 : kListX1 - 2;
            text(R(kListX0 + 15, y + 1, right, y + kRowH - 2), enemy_name(s), false, on ? white : soft, paper);
        }
        // Stage header and animation plate.
        char file[24]; std::snprintf(file, sizeof file, "%02d / %02d", sel_ + 1, ency::kEnemies);
        text(R(kChX0 + 4, kChY0 + 2, kChX0 + 70, kChY0 + 8), ency::kClassName[int(inf.cls)], false, cref(tint), dark);
        text(R(kChX1 - 40, kChY0 + 2, kChX1 - 4, kChY0 + 8), file, false, soft, dark, DT_RIGHT);
        const int cx = (kChX0 + kChX1) / 2, py = kPadY + 11;
        const bool pop = anim_pop_ && ms >= anim_pop_ && ms - anim_pop_ < 220;
        text(R(cx - 40, py + 2, cx + 40, py + 8), anim_name(), false, pop ? white : gold, cref(kRed), DT_CENTER);

        // File.
        text(R(kInX0 + 4, kInY0 + 3, kInX1 - 4, kInY0 + 13), enemy_name(sel_), true, white, cref(mix(tint, 0x000000u, 120)), DT_CENTER);
        text(R(kInX0 + 4, kInY0 + 17, kInX1 - 4, kInY0 + 23), inf.role, false, cref(tint), panel, DT_CENTER);
        text(R(kInX0 + 6, kInY0 + 26, kInX0 + 41, kInY0 + 31), "THREAT", false, soft, panel);
        struct Sec { const char* head; const char* body; };
        const Sec secs[2] = {{"ATTACK", inf.attack}, {"HOW TO BEAT IT", inf.beat}};
        const int left = kInX0 + 5, right = kInX1 - 5, top = kInY0 + 36, bottom = kQuoteY - 2;
        // Body text sizes in screen pixels: the largest line height at which everything fits.
        auto P = [&](int x0, int y0, int x1, int y1) { return RECT{ox + x0, oy + y0, ox + x1, oy + y1}; };
        const int L = left * k, Rr = right * k;
        int lh = 8 * k;
        std::vector<std::string> lines[2];
        for (; lh > 4 * k; --lh) {
            int used = 0;
            for (int i = 0; i < 2; ++i) {
                lines[i] = wrap(secs[i].body, std::max(10, (Rr - L) * 9 / (lh * 6)));
                used += lh + k + int(lines[i].size()) * lh + 3 * k;
            }
            if (top * k + used - 3 * k <= bottom * k) break;
        }
        int y = top * k;
        for (int i = 0; i < 2; ++i) {
            text(P(L, y, Rr, y + lh - k), secs[i].head, false, cref(tint), panel);
            y += lh + k;
            for (const auto& l : lines[i]) {
                if (y + lh - k > bottom * k) break;
                text(P(L, y, Rr, y + lh - k), l, false, white, panel);
                y += lh;
            }
            y += 3 * k;
        }
        // The host's line.
        const COLORREF quote = cref(kQuote);
        text(R(left + 1, kQuoteY + 3, right - 1, kQuoteY + 9), "THE HOST SAYS", false, gold, quote);
        const int qt = (kQuoteY + 11) * k, qb = (kInY1 - 5) * k, ql = L + k, qr = Rr - k;
        int qh = 8 * k;
        std::vector<std::string> q;
        for (; qh > 4 * k; --qh) {
            q = wrap(std::string("\"") + inf.note + "\"", std::max(10, (qr - ql) * 9 / (qh * 6)));
            if (qt + int(q.size()) * qh <= qb) break;
        }
        for (std::size_t n = 0; n < q.size() && qt + int(n + 1) * qh <= qb + k; ++n)
            text(P(ql, qt + int(n) * qh, qr, qt + int(n + 1) * qh - k), q[n], false, RGB(255, 236, 190), quote);
        // Footer: controls.
        const std::string mode = auto_ ? "{A} HOLD THIS MOVE" : "{A} PLAY ALL MOVES";
        text(R(6, kH - 9, kW - 6, kH - 2), "{UD} ENEMY    {LR} MOVE    " + mode + "    {LB}{RB} CLASS    {B} BACK", false, RGB(170, 200, 200), dark, DT_CENTER);
    }
};

}  // namespace stv::host
