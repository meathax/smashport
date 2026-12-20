#pragma once
// Phone-style pickup notification for weapon variants. Presentation only: the
// queue is fed by Machine::on_variant_pickup and advanced on host time; it never
// touches machine state, replays or the game framebuffer. Platform neutral so
// the timing, stacking and raster are unit-testable without a GPU.
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace stv::host {

struct VariantToast {
    int player = 0;                // 0 = P1, 1 = P2
    std::uint16_t variant = 0;     // stv::gsp::Variant or kBasePickupToast + BasePickup
    const char* name = "";
    const char* blurb = "";
    std::uint32_t tint = 0;        // 0xRRGGBB
    bool rare = false;             // very rare variant: gold RARE tag, sweep and sparkles
    // The collected pickup's own 19x19 icon as drawn on the floor (0xFFRRGGBB, 0 = transparent).
    std::array<std::uint32_t, 19 * 19> icon{};
    bool has_icon = false;
    double age_ms = 0;             // time on screen (not counted while waiting)
    enum class Phase : std::uint8_t { Wait, In, Hold, Out };
    Phase phase = Phase::Wait;     // Wait: queued behind the card leaving this side
    double phase_ms = 0;
};

struct VariantToastView {
    const VariantToast* toast = nullptr;
    float slot = 0;                // stack position (always 0: one card per side)
    float shown = 0;               // 0 invisible .. 1 fully faded in (drawn in place)
};

class VariantToastQueue {
public:
    // One card per player on screen. kHoldMs is the fixed hold for items whose
    // possession cannot be observed; held items stay while the player has them
    // (at least kMinHoldMs) and leave when they lose them.
    static constexpr double kFadeInMs = 140, kHoldMs = 2500, kMinHoldMs = 1200, kFadeOutMs = 200;
    // held(player, toast id): 1 still held, 0 no longer held, -1 unknown (fixed hold).
    using HeldFn = std::function<int(int, std::uint16_t)>;

    // A new pickup fades that player's card out first, then fades in.
    void push(int player, std::uint16_t variant, const std::uint32_t* icon = nullptr);
    // dt_ms of host time. Pass 0 while the PC menu is open (toasts wait there).
    void advance(double dt_ms, const HeldFn& held = {});
    void clear() { items_.clear(); }
    bool active() const { return !items_.empty(); }
    std::vector<VariantToastView> views() const;   // newest first
    std::size_t size() const { return items_.size(); }
private:
    std::vector<VariantToast> items_;   // oldest .. newest
};

struct ToastLayout {
    int unit = 1, title_scale = 1, blurb_scale = 1;
    int width = 0, height = 0, pad = 0, gap = 0;
};
// unit = integer pixel scale of the 8px font, from the displayed game height.
int toast_unit(int game_width, int game_height);
int toast_icon(int unit);
// Card placement beside each player's lives box (P1 to its right, P2 to its left),
// top-aligned with the box. Native edge from the retail HUD; screen mapping uses the
// displayed game image (x0, y0, w, h) showing frame_w x frame_h native pixels.
struct ToastHudEdge { int x; int top; };   // P1: first column right of box; P2: box's first column
ToastHudEdge toast_hud_edge(int player, bool wide);
struct ToastPlacement { int x = 0, y = 0, max_width = 0; };
// Pass card_width 0 to obtain max_width, then again with the laid-out width for x.
// reserve: frame pixels from that player's screen edge already taken beside the lives box
// (the Widescreen player 3/4 text, stv::gsp::extra_players_hud_extent); the card starts past it.
ToastPlacement toast_place(int player, bool wide, int frame_w, int frame_h, int x0, int y0, int w, int h,
                           int unit, int card_width, int reserve = 0);
// Reduces the unit until the card fits in max_width.
ToastLayout toast_layout(const VariantToast&, int unit, int max_width);
// Fills layout.width*layout.height pixels (0x00RRGGBB). keyed=true uses the host
// overlay keys: 0xFF00FF transparent (rounded corners), 0xFF0080 translucent glass.
// keyed=false paints an opaque card (the software presenter has no overlay keys).
void render_toast(const VariantToast&, const ToastLayout&, bool keyed, std::vector<std::uint32_t>& pixels);
// Text width in pixels at an integer scale (8px advance per character).
int pixel_text_width(const char* text, int scale);
// Fade for keyed overlays (no alpha channel): an ordered 4x4 dither keeps a `shown`
// fraction of pixels and sets the rest to kToastKeyClear. Anchored at screen (sx, sy).
void toast_dissolve(std::vector<std::uint32_t>& pixels, int width, int height, float shown, int sx, int sy);

// Achievement unlock card: same marquee style and pixel-font scale as the pickup
// card, shown in the strip directly under the P1 pickup card (top wall, above the
// score panel), one at a time. Line 1: title + points badge. Line 2: a ticker
// "UNLOCKED! <description>" that scrolls once to its end before the card leaves.
struct AchievementToast {
    std::string title, ticker;
    int points = 0;
    double age_ms = 0, need_ms = 0;   // need_ms: ticker scroll time, set by the presenter
};
class AchievementToastQueue {
public:
    static constexpr double kOpenMs = 140, kHoldMs = 6000, kTickDelayMs = 900, kTickTailMs = 1500, kCloseMs = 200;
    static constexpr double kTickCharsPerSecond = 9;   // 8 font pixels per character
    void push(std::string title, std::string description, int points);
    void advance(double dt_ms);
    void clear() { items_.clear(); }
    bool active() const { return !items_.empty(); }
    AchievementToast* front() { return items_.empty() ? nullptr : &items_.front(); }
    // 0..1 opacity: quick fade in at its final position, then fade out.
    static float shown(const AchievementToast& t);
    static double life_ms(const AchievementToast& t);
private:
    std::vector<AchievementToast> items_;
};
// Card layout at `unit` within max_width; sets the ticker overflow (pixels).
ToastLayout achievement_layout(const AchievementToast&, int unit, int max_width, int& overflow_px);
// Fills the card (0x00RRGGBB, keyed like render_toast); `scroll_px` shifts the ticker.
void render_achievement(const AchievementToast&, const ToastLayout&, bool keyed, int scroll_px,
                        std::vector<std::uint32_t>& pixels);

// Global leaderboard broadcast chyron: a show-stopping game-show breaking-news
// plate naming the player, rank, mode and score just entered on the online
// board. Appears right after the slo-mo replay ends after a screen (or as soon
// as the round ends when slo-mo replay is disabled), and outside arena play;
// never shown if no new entry arrived, and rewinds if a round starts mid-card.
struct LeaderboardToast {
    std::string name, score;   // score already formatted (1,234,560)
    int rank = 0;
    int board = 0;             // 0 arcade, 1 widescreen, 2 companions
    double age_ms = 0;         // 0 = waiting for a break
};
class LeaderboardToastQueue {
public:
    static constexpr double kOpenMs = 240, kHoldMs = 5200, kCloseMs = 260;
    static constexpr std::size_t kMaxQueued = 6;
    void push(std::string name, std::uint64_t score, int rank, int board);
    // dt_ms of host time; open = eligible window (after slo-mo replay / round end / out of arena).
    // Returns true on the frame a card first appears (the presenter plays the jingle).
    bool advance(double dt_ms, bool open);
    void clear() { items_.clear(); }
    bool pending() const { return !items_.empty(); }
    bool visible() const { return !items_.empty() && items_.front().age_ms > 0; }
    const LeaderboardToast* front() const { return items_.empty() ? nullptr : &items_.front(); }
    static float shown(const LeaderboardToast& t);
    static double life_ms() { return kOpenMs + kHoldMs + kCloseMs; }
private:
    std::vector<LeaderboardToast> items_;
};
// Centered lower-third broadcast placement inside the displayed game viewport
// (x0, y0, w, h). Pass card_width=0, card_height=0 to obtain max_width first.
ToastPlacement leaderboard_place(int x0, int y0, int w, int h, int unit,
                                 int card_width, int card_height, float shown = 1.f);
ToastLayout leaderboard_layout(const LeaderboardToast&, int unit, int max_width);
void render_leaderboard(const LeaderboardToast&, const ToastLayout&, bool keyed, std::vector<std::uint32_t>& pixels);

inline constexpr std::uint32_t kToastKeyClear = 0xFF00FF, kToastKeyGlass = 0xFF0080;
inline constexpr std::uint32_t kToastP1 = 0x4DA6FF, kToastP2 = 0xFF5050;

}  // namespace stv::host
