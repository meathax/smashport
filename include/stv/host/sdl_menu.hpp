#pragma once

#include "stv/host/aim_crosshair.hpp"
#include "stv/host/audio_fx.hpp"
#include "stv/host/display_sync.hpp"
#include "stv/host/pad.hpp"
#include "stv/host/pixel_font_data.hpp"
#include "stv/host/scale.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace stv::host {

// USB HID / SDL3 scancode constants for default bindings (verified against SDL3
// in sdl_main.cpp via static_assert).
namespace sdl_scancode {
inline constexpr int kA = 4, kD = 7, kI = 12, kJ = 13, kK = 14, kL = 15, kS = 22, kW = 26;
inline constexpr int kP = 19;
inline constexpr int k1 = 30, k2 = 31, k5 = 34, k6 = 35, k9 = 38;
inline constexpr int kEscape = 41, kF1 = 58, kF2 = 59, kF11 = 68;
inline constexpr int kRight = 79, kLeft = 80, kDown = 81, kUp = 82;
inline constexpr int kKp4 = 92, kKp5 = 93, kKp6 = 94, kKp8 = 96;
inline constexpr int kCount = 512;
}  // namespace sdl_scancode

enum SdlAction : int {
    SDL_ACT_P1_UP = 0,
    SDL_ACT_P1_DOWN,
    SDL_ACT_P1_LEFT,
    SDL_ACT_P1_RIGHT,
    SDL_ACT_P1_FUP,
    SDL_ACT_P1_FDOWN,
    SDL_ACT_P1_FLEFT,
    SDL_ACT_P1_FRIGHT,
    SDL_ACT_P2_UP,
    SDL_ACT_P2_DOWN,
    SDL_ACT_P2_LEFT,
    SDL_ACT_P2_RIGHT,
    SDL_ACT_P2_FUP,
    SDL_ACT_P2_FDOWN,
    SDL_ACT_P2_FLEFT,
    SDL_ACT_P2_FRIGHT,
    SDL_ACT_COIN1,
    SDL_ACT_COIN2,
    SDL_ACT_START1,
    SDL_ACT_START2,
    SDL_ACTION_COUNT
};
static_assert(SDL_ACTION_COUNT == PadBindings::Count);

inline constexpr std::array<int, SDL_ACTION_COUNT> kDefaultSdlScancodes = {
    sdl_scancode::kW, sdl_scancode::kS, sdl_scancode::kA, sdl_scancode::kD,
    sdl_scancode::kUp, sdl_scancode::kDown, sdl_scancode::kLeft, sdl_scancode::kRight,
    sdl_scancode::kI, sdl_scancode::kK, sdl_scancode::kJ, sdl_scancode::kL,
    sdl_scancode::kKp8, sdl_scancode::kKp5, sdl_scancode::kKp4, sdl_scancode::kKp6,
    sdl_scancode::k5, sdl_scancode::k6, sdl_scancode::k1, sdl_scancode::k2,
};

inline constexpr std::array<const char*, SDL_ACTION_COUNT> kSdlActionNames = {
    "P1 MOVE UP", "P1 MOVE DOWN", "P1 MOVE LEFT", "P1 MOVE RIGHT",
    "P1 FIRE UP", "P1 FIRE DOWN", "P1 FIRE LEFT", "P1 FIRE RIGHT",
    "P2 MOVE UP", "P2 MOVE DOWN", "P2 MOVE LEFT", "P2 MOVE RIGHT",
    "P2 FIRE UP", "P2 FIRE DOWN", "P2 FIRE LEFT", "P2 FIRE RIGHT",
    "P1 COIN", "P2 COIN", "P1 START", "P2 START",
};

inline const char* sdl_pad_button_name(std::uint32_t button) {
    switch (button) {
    case 0: return "UNBOUND";
    case PadUp: return "D-UP";
    case PadDown: return "D-DOWN";
    case PadLeft: return "D-LEFT";
    case PadRight: return "D-RIGHT";
    case PadBack: return "BACK/SELECT";
    case PadL3: return "L3";
    case PadR3: return "R3";
    case PadLB: return "LB";
    case PadRB: return "RB";
    case PadA: return "A / CROSS";
    case PadB: return "B / CIRCLE";
    case PadX: return "X / SQUARE";
    case PadY: return "Y / TRIANGLE";
    case PadLT: return "LT";
    case PadRT: return "RT";
    case PadLSUp: return "LS UP";
    case PadLSDown: return "LS DOWN";
    case PadLSLeft: return "LS LEFT";
    case PadLSRight: return "LS RIGHT";
    case PadRSUp: return "RS UP";
    case PadRSDown: return "RS DOWN";
    case PadRSLeft: return "RS LEFT";
    case PadRSRight: return "RS RIGHT";
    default: return "CUSTOM";
    }
}

inline bool is_reserved_sdl_scancode(int sc) {
    return sc <= 0 || sc >= sdl_scancode::kCount ||
           sc == sdl_scancode::kEscape || sc == sdl_scancode::kF1 ||
           sc == sdl_scancode::kF2 || sc == sdl_scancode::kF11 ||
           sc == sdl_scancode::kP || sc == sdl_scancode::k9;   // the menu and Service Credit
}

// Pure Steam Deck / SteamOS detection helper for unit tests and runtime.
inline bool detect_steam_deck_env(
    const char* steam_deck_env,
    const char* steam_deck_alt,
    const char* gamescope_wayland,
    const char* xdg_current_desktop,
    const char* steam_gamepad_ui,
    std::string_view os_release_text) {
    auto is_truthy = [](const char* s) {
        return s && s[0] != '\0' && std::string_view(s) != "0" && std::string_view(s) != "false";
    };
    if (is_truthy(steam_deck_env) || is_truthy(steam_deck_alt) || is_truthy(steam_gamepad_ui)) return true;
    if (gamescope_wayland && gamescope_wayland[0] != '\0') return true;
    if (xdg_current_desktop) {
        std::string low(xdg_current_desktop);
        for (char& c : low) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (low.find("gamescope") != std::string::npos) return true;
    }
    if (!os_release_text.empty()) {
        std::string low(os_release_text);
        for (char& c : low) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (low.find("id=steamos") != std::string::npos ||
            low.find("id=\"steamos\"") != std::string::npos ||
            low.find("variant_id=steamdeck") != std::string::npos ||
            low.find("variant_id=\"steamdeck\"") != std::string::npos) {
            return true;
        }
    }
    return false;
}

// True only inside a gamescope session (Steam Deck Gaming Mode and similar):
// the compositor owns presentation there, so the player does not need its own
// VSync and avoids one frame of latency and refresh-cap slowdowns.
inline bool detect_gamescope_env(const char* gamescope_wayland, const char* xdg_current_desktop) {
    if (gamescope_wayland && gamescope_wayland[0] != '\0') return true;
    if (xdg_current_desktop) {
        std::string low(xdg_current_desktop);
        for (char& c : low) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (low.find("gamescope") != std::string::npos) return true;
    }
    return false;
}

inline bool detect_gamescope() {
    return detect_gamescope_env(std::getenv("GAMESCOPE_WAYLAND_DISPLAY"), std::getenv("XDG_CURRENT_DESKTOP"));
}

inline bool detect_steam_deck() {
    std::string os_release;
#if !defined(_WIN32) && !defined(__APPLE__)
    for (const char* path : {"/etc/os-release", "/usr/lib/os-release"}) {
        std::ifstream in(path);
        if (in) {
            std::ostringstream ss;
            ss << in.rdbuf();
            os_release = ss.str();
            break;
        }
    }
#endif
    return detect_steam_deck_env(
        std::getenv("SteamDeck"),
        std::getenv("STEAM_DECK"),
        std::getenv("GAMESCOPE_WAYLAND_DISPLAY"),
        std::getenv("XDG_CURRENT_DESKTOP"),
        std::getenv("SteamGamepadUI"),
        os_release);
}

// Resolve the default Linux/Unix user data directory consistently with
// player_setup_linux.py:
//   1. explicit --data
//   2. --portable (or portable.txt beside the executable) -> <exe_dir>/data
//   3. RECOMPLAUNCHER_DATA
//   4. XDG_DATA_HOME/SmashTV
//   5. HOME/.local/share/SmashTV
//   6. fallback_pref (e.g. SDL_GetPrefPath(nullptr, "SmashTV"))
inline std::filesystem::path resolve_linux_data_dir(
    const std::filesystem::path& explicit_data,
    bool portable,
    const std::filesystem::path& exe_dir,
    const char* recomplauncher_data,
    const char* xdg_data_home,
    const char* home_dir,
    const std::filesystem::path& fallback_pref = {}) {
    if (!explicit_data.empty()) return explicit_data;
    if (!exe_dir.empty()) {
        std::error_code ec;
        if (portable || std::filesystem::is_regular_file(exe_dir / "portable.txt", ec)) {
            return exe_dir / "data";
        }
    }
    if (recomplauncher_data && recomplauncher_data[0] != '\0') {
        return std::filesystem::path(recomplauncher_data);
    }
    if (xdg_data_home && xdg_data_home[0] != '\0') {
        return std::filesystem::path(xdg_data_home) / "SmashTV";
    }
    if (home_dir && home_dir[0] != '\0') {
        return std::filesystem::path(home_dir) / ".local" / "share" / "SmashTV";
    }
    return fallback_pref;
}

struct SdlKeyConfig {
    std::array<int, SDL_ACTION_COUNT> keys = kDefaultSdlScancodes;
    PadBindings bindings;
    int deadzone = 12000;
    bool swap_pads = false;

    void reset_defaults(bool steam_deck = false) {
        keys = kDefaultSdlScancodes;
        bindings.reset();
        // Steam Deck sticks are tighter and benefit from a ~30% deadzone vs ~37% on desktop pads.
        deadzone = steam_deck ? 10000 : 12000;
        swap_pads = false;
    }

    // Assign a keyboard scancode to an action, swapping if another action already
    // uses that scancode. Returns -2 on invalid/reserved scancode, -1 on clean
    // assign, or the swapped action index.
    int assign_key(int action, int scancode) {
        if (action < 0 || action >= SDL_ACTION_COUNT || is_reserved_sdl_scancode(scancode)) {
            return -2;
        }
        int conflict = -1;
        for (int i = 0; i < SDL_ACTION_COUNT; ++i) {
            if (i != action && keys[std::size_t(i)] == scancode) {
                conflict = i;
                break;
            }
        }
        if (conflict >= 0) {
            keys[std::size_t(conflict)] = keys[std::size_t(action)];
        }
        keys[std::size_t(action)] = scancode;
        return conflict;
    }

    bool load(const std::filesystem::path& file, bool steam_deck = false) {
        reset_defaults(steam_deck);
        std::ifstream in(file);
        if (!in) return false;
        std::string line;
        while (std::getline(in, line)) {
            if (const auto hash = line.find('#'); hash != std::string::npos) {
                line.erase(hash);
            }
            int idx = 0, val = 0;
            unsigned btn = 0;
            if (std::sscanf(line.c_str(), "key %d %d", &idx, &val) == 2 &&
                idx >= 0 && idx < SDL_ACTION_COUNT && val > 0 && val < sdl_scancode::kCount) {
                keys[std::size_t(idx)] = val;
            } else if (std::sscanf(line.c_str(), "pad %d %u", &idx, &btn) == 2) {
                bindings.assign(idx, btn);
            } else if (std::sscanf(line.c_str(), "deadzone %d", &val) == 1 &&
                       val >= 4000 && val <= 24000) {
                deadzone = val;
            } else if (std::sscanf(line.c_str(), "swap_pads %d", &val) == 1) {
                swap_pads = val != 0;
            }
        }
        return true;
    }

    template <typename KeyNameFn>
    bool save(const std::filesystem::path& file, KeyNameFn&& key_name_fn) const {
        std::error_code ec;
        if (file.has_parent_path()) {
            std::filesystem::create_directories(file.parent_path(), ec);
        }
        auto tmp = file;
        tmp += ".tmp";
        {
            std::ofstream out(tmp, std::ios::trunc);
            if (!out) return false;
            out << "# Smash T.V. (Linux/SDL3) controls configuration\n";
            out << "# You can edit this file directly or use the in-game menu (Esc / F1 / P / Pad Start).\n";
            out << "# Format: key <action_index> <SDL_Scancode> | pad <action_index> <button_mask>\n\n";
            for (int i = 0; i < SDL_ACTION_COUNT; ++i) {
                const int sc = keys[std::size_t(i)];
                const std::string name = key_name_fn(sc);
                out << "key " << i << ' ' << sc << "  # " << kSdlActionNames[std::size_t(i)];
                if (!name.empty()) out << " (" << name << ")";
                out << '\n';
            }
            out << '\n';
            for (int i = 0; i < SDL_ACTION_COUNT; ++i) {
                const auto btn = bindings.buttons[std::size_t(i)];
                out << "pad " << i << ' ' << btn << "  # " << kSdlActionNames[std::size_t(i)]
                    << " (" << sdl_pad_button_name(btn) << ")\n";
            }
            out << "\ndeadzone " << deadzone << "  # 4000..24000\n";
            out << "swap_pads " << (swap_pads ? 1 : 0) << "  # 0=normal, 1=swap P1/P2 pads\n";
            out.flush();
            if (!out) return false;
        }
        std::filesystem::rename(tmp, file, ec);
        if (ec) {
            std::filesystem::remove(file, ec);
            ec.clear();
            std::filesystem::rename(tmp, file, ec);
            if (ec) {
                std::filesystem::remove(tmp, ec);
                return false;
            }
        }
        return true;
    }

    bool save(const std::filesystem::path& file) const {
        return save(file, [](int) { return std::string{}; });
    }
};

struct SdlHostSettings {
    // Video
    bool fullscreen = false;
    int scaling = 0;         // 0 = Smooth, 1 = Integer Fill, 2 = Integer Exact
    int filter = 0;          // 0 = Nearest, 1 = Linear, 2 = Sharp (integer prescale + linear)
    bool vsync = true;
    int defaults_rev = kDefaultsRev;  // first-run defaults revision stored in the file

    // Advance one game frame per display refresh when the display runs within
    // 1% of a multiple of the board rate (55/110/165 Hz). See display_sync.hpp.
    bool display_sync = false;

    static constexpr int kDefaultsRev = 3;
    static constexpr int kBalanced = 3;
    static constexpr int kFilterCount = 4;
    // Limit the intermediate surface to 2x per axis on a handheld GPU.
    // A software renderer should never have to run a second scaling pass.
    int prescale(int output, int source, bool software) const noexcept {
        if (filter != 2 && filter != kBalanced) return 1;
        if (filter == kBalanced && software) return 1;
        return std::clamp((output + source - 1) / source, 1, filter == kBalanced ? 2 : 8);
    }
    int scanlines = 0;       // 0 = Off, 1 = Subtle, 2 = Classic, 3 = Strong
    bool show_fps = false;

    // Game
    bool wide = true;        // true = Widescreen 16:9, false = Classic 4:3
    bool weapon_variants = true;
    int crosshair = int(crosshair::kDefaultStyle);  // 0..crosshair::kStyleCount-1
    bool bonus_skip = true;

    // Audio
    int volume = 100;        // 0..100
    bool muted = false;
    bool audio_hifi = true;
    bool audio_wide = true;
    int audio_reverb = 1;    // 0 = Off, 1 = Studio, 2 = Arena

    static SdlHostSettings first_run_defaults(bool steam_deck, bool bigpicture = false,
                                              bool gamescope = false) {
        SdlHostSettings s;
        s.fullscreen = steam_deck || bigpicture;
        s.scaling = 0;                 // Smooth fills 1280x720 on Steam Deck 1280x800 cleanly
        s.filter = 0;                  // Single-pass nearest keeps the handheld GPU workload low.
        s.vsync = !gamescope;          // gamescope already presents tear-free; skip the extra latency
        s.display_sync = steam_deck;   // Deck at 55 Hz: every picture held equally, no repeated frames
        s.scanlines = 0;
        s.show_fps = false;
        s.wide = true;
        s.weapon_variants = true;
        s.crosshair = int(crosshair::kDefaultStyle);
        s.bonus_skip = true;
        s.volume = 100;
        s.muted = false;
        s.audio_hifi = true;
        s.audio_wide = true;
        s.audio_reverb = 1;
        return s;
    }

    static int default_window_width(bool steam_deck) noexcept {
        return steam_deck ? 1280 : 1280;
    }

    static int default_window_height(bool steam_deck) noexcept {
        return steam_deck ? 800 : 720;
    }

    ScaleMode scale_mode() const noexcept {
        if (scaling == 1) return ScaleMode::IntegerFill;
        if (scaling == 2) return ScaleMode::IntegerExact;
        return ScaleMode::Smooth;
    }

    crosshair::Style crosshair_style() const noexcept {
        return static_cast<crosshair::Style>(std::clamp(crosshair, 0, crosshair::kStyleCount - 1));
    }

    AudioFxSettings audio_fx() const noexcept {
        return AudioFxSettings{audio_hifi, audio_wide, std::clamp(audio_reverb, 0, 2)};
    }

    float audio_gain() const noexcept {
        if (muted || volume <= 0) return 0.0f;
        return float(std::clamp(volume, 0, 100)) / 100.0f;
    }

    // One-time upgrade of untouched older handheld defaults (rev 1: Linear + VSync)
    // to the current ones. Settings the player changed are left alone.
    bool upgrade_defaults(bool steam_deck, bool gamescope) {
        if (defaults_rev >= kDefaultsRev) return false;
        if (defaults_rev < 2) {
            if (steam_deck && filter == 1 && scaling == 0) filter = 2;
            if (steam_deck && gamescope && vsync) vsync = false;
        }
        if (steam_deck) display_sync = true;   // new in rev 3: no earlier choice to keep
        defaults_rev = kDefaultsRev;
        return true;
    }

    bool load(const std::filesystem::path& file) {
        std::ifstream in(file);
        if (!in) return false;
        defaults_rev = 1;
        std::string line;
        while (std::getline(in, line)) {
            if (const auto hash = line.find('#'); hash != std::string::npos) {
                line.erase(hash);
            }
            int val = 0;
            if (std::sscanf(line.c_str(), "fullscreen %d", &val) == 1) fullscreen = val != 0;
            else if (std::sscanf(line.c_str(), "scaling %d", &val) == 1 && val >= 0 && val <= 2) scaling = val;
            else if (std::sscanf(line.c_str(), "linear_filter %d", &val) == 1) filter = std::clamp(val, 0, kFilterCount - 1);
            else if (std::sscanf(line.c_str(), "defaults_rev %d", &val) == 1) defaults_rev = val;
            else if (std::sscanf(line.c_str(), "display_sync %d", &val) == 1) display_sync = val != 0;
            else if (std::sscanf(line.c_str(), "vsync %d", &val) == 1) vsync = val != 0;
            else if (std::sscanf(line.c_str(), "scanlines %d", &val) == 1 && val >= 0 && val <= 3) scanlines = val;
            else if (std::sscanf(line.c_str(), "show_fps %d", &val) == 1) show_fps = val != 0;
            else if (std::sscanf(line.c_str(), "wide %d", &val) == 1) wide = val != 0;
            else if (std::sscanf(line.c_str(), "weapon_variants %d", &val) == 1) weapon_variants = val != 0;
            else if (std::sscanf(line.c_str(), "crosshair %d", &val) == 1 && val >= 0 && val < crosshair::kStyleCount) crosshair = val;
            else if (std::sscanf(line.c_str(), "bonus_skip %d", &val) == 1) bonus_skip = val != 0;
            else if (std::sscanf(line.c_str(), "volume %d", &val) == 1 && val >= 0 && val <= 100) volume = val;
            else if (std::sscanf(line.c_str(), "muted %d", &val) == 1) muted = val != 0;
            else if (std::sscanf(line.c_str(), "audio_hifi %d", &val) == 1) audio_hifi = val != 0;
            else if (std::sscanf(line.c_str(), "audio_wide %d", &val) == 1) audio_wide = val != 0;
            else if (std::sscanf(line.c_str(), "audio_reverb %d", &val) == 1 && val >= 0 && val <= 2) audio_reverb = val;
        }
        return true;
    }

    bool save(const std::filesystem::path& file) const {
        std::error_code ec;
        if (file.has_parent_path()) {
            std::filesystem::create_directories(file.parent_path(), ec);
        }
        auto tmp = file;
        tmp += ".tmp";
        {
            std::ofstream out(tmp, std::ios::trunc);
            if (!out) return false;
            out << "# Smash T.V. (Linux/SDL3) host settings\n";
            out << "fullscreen " << (fullscreen ? 1 : 0) << '\n';
            out << "scaling " << std::clamp(scaling, 0, 2) << "  # 0=smooth, 1=integer-fill, 2=integer-exact\n";
            out << "linear_filter " << std::clamp(filter, 0, kFilterCount - 1) << "  # 0=nearest, 1=linear, 2=sharp, 3=balanced\n";
            out << "defaults_rev " << defaults_rev << '\n';
            out << "display_sync " << (display_sync ? 1 : 0) << "  # 1=one game frame per refresh on 55/110/165 Hz displays\n";
            out << "vsync " << (vsync ? 1 : 0) << '\n';
            out << "scanlines " << std::clamp(scanlines, 0, 3) << "  # 0=off, 1=subtle, 2=classic, 3=strong\n";
            out << "show_fps " << (show_fps ? 1 : 0) << '\n';
            out << "wide " << (wide ? 1 : 0) << "  # 1=widescreen 16:9, 0=classic 4:3\n";
            out << "weapon_variants " << (weapon_variants ? 1 : 0) << '\n';
            out << "crosshair " << std::clamp(crosshair, 0, crosshair::kStyleCount - 1) << "  # 0=off..5=corner-dots\n";
            out << "bonus_skip " << (bonus_skip ? 1 : 0) << '\n';
            out << "volume " << std::clamp(volume, 0, 100) << "  # 0..100\n";
            out << "muted " << (muted ? 1 : 0) << '\n';
            out << "audio_hifi " << (audio_hifi ? 1 : 0) << '\n';
            out << "audio_wide " << (audio_wide ? 1 : 0) << '\n';
            out << "audio_reverb " << std::clamp(audio_reverb, 0, 2) << "  # 0=off, 1=studio, 2=arena\n";
            out.flush();
            if (!out) return false;
        }
        std::filesystem::rename(tmp, file, ec);
        if (ec) {
            std::filesystem::remove(file, ec);
            ec.clear();
            std::filesystem::rename(tmp, file, ec);
            if (ec) {
                std::filesystem::remove(tmp, ec);
                return false;
            }
        }
        return true;
    }
};

enum class SdlMenuPage : std::uint8_t {
    Main,
    Game,
    Controls,
    KeyboardBindings,
    PadBindings,
    Video,
    Audio,
};

enum class SdlMenuNav : std::uint8_t { Up, Down, Left, Right, Confirm, Back, Reset };

enum class SdlMenuCommand : std::uint8_t {
    None,
    Resume,
    OperatorMenu,
    RestartGame,
    Quit,
    SaveKeys,
    SaveSettings,
    ApplyVideo,
    ApplyAudio,
    ApplyGame,
    SwitchPlayfieldMode,
};

struct SdlMenuResult {
    SdlMenuCommand command = SdlMenuCommand::None;
    bool keys_changed = false;
    bool settings_changed = false;
    bool video_changed = false;
    bool audio_changed = false;
    bool game_changed = false;
    bool mode_changed = false;
};

struct SdlMenuRow {
    std::string label;
    std::string value;
    bool selected = false;
    bool capturing = false;
};

class SdlMenu {
public:
    explicit SdlMenu(bool steam_deck = false) : steam_deck_(steam_deck) {}

    void set_steam_deck(bool steam_deck) noexcept { steam_deck_ = steam_deck; }
    bool steam_deck() const noexcept { return steam_deck_; }
    bool open() const noexcept { return open_; }
    SdlMenuPage page() const noexcept { return page_; }
    int cursor() const noexcept { return cursor_; }
    bool capturing_key() const noexcept { return capture_key_ >= 0; }
    bool capturing_pad() const noexcept { return capture_pad_ >= 0; }
    int capture_action() const noexcept { return capture_key_ >= 0 ? capture_key_ : capture_pad_; }
    const std::string& status() const noexcept { return status_; }

    void set_status(std::string text) { status_ = std::move(text); }

    void show(std::string notice = {}) {
        open_ = true;
        page_ = SdlMenuPage::Main;
        cursor_ = 0;
        scroll_ = 0;
        capture_key_ = -1;
        capture_pad_ = -1;
        status_ = std::move(notice);
    }

    void hide() {
        open_ = false;
        capture_key_ = -1;
        capture_pad_ = -1;
    }

    const char* title() const noexcept {
        switch (page_) {
        case SdlMenuPage::Main: return steam_deck_ ? "SMASH T.V. - STEAM DECK MENU" : "SMASH T.V. - PAUSE MENU";
        case SdlMenuPage::Game: return "GAME OPTIONS";
        case SdlMenuPage::Controls: return "CONTROLS";
        case SdlMenuPage::KeyboardBindings: return "KEYBOARD BINDINGS";
        case SdlMenuPage::PadBindings: return "GAMEPAD BINDINGS";
        case SdlMenuPage::Video: return "VIDEO";
        case SdlMenuPage::Audio: return "AUDIO";
        }
        return "MENU";
    }

    int row_count() const noexcept {
        switch (page_) {
        case SdlMenuPage::Main: return 8;
        case SdlMenuPage::Game: return 5;
        case SdlMenuPage::Controls: return 6;
        case SdlMenuPage::KeyboardBindings: return SDL_ACTION_COUNT + 2;  // 20 actions + Reset + Back
        case SdlMenuPage::PadBindings: return SDL_ACTION_COUNT + 2;       // 20 actions + Reset + Back
        case SdlMenuPage::Video: return 8;
        case SdlMenuPage::Audio: return 6;
        }
        return 0;
    }

    int scroll() const noexcept { return scroll_; }

    void cancel_capture() {
        if (capture_key_ >= 0 || capture_pad_ >= 0) {
            capture_key_ = -1;
            capture_pad_ = -1;
            status_ = "BINDING CANCELLED";
        }
    }

    SdlMenuResult capture_keyboard(int scancode, SdlKeyConfig& cfg) {
        SdlMenuResult res;
        if (capture_key_ < 0) return res;
        if (scancode == sdl_scancode::kEscape) {
            cancel_capture();
            return res;
        }
        const int action = capture_key_;
        const int swapped = cfg.assign_key(action, scancode);
        if (swapped == -2) {
            status_ = "KEY RESERVED - PICK ANOTHER KEY";
            return res;
        }
        capture_key_ = -1;
        res.keys_changed = true;
        res.command = SdlMenuCommand::SaveKeys;
        if (swapped >= 0) {
            status_ = std::string("SWAPPED WITH ") + kSdlActionNames[std::size_t(swapped)] + " - SAVED keys.cfg";
        } else {
            status_ = std::string("BOUND ") + kSdlActionNames[std::size_t(action)] + " - SAVED keys.cfg";
        }
        return res;
    }

    SdlMenuResult capture_pad_button(std::uint32_t fresh_buttons, SdlKeyConfig& cfg) {
        SdlMenuResult res;
        if (capture_pad_ < 0 || fresh_buttons == 0) return res;
        const int action = capture_pad_;
        if ((fresh_buttons & PadClear) != 0) {
            cfg.bindings.assign(action, 0);
            capture_pad_ = -1;
            res.keys_changed = true;
            res.command = SdlMenuCommand::SaveKeys;
            status_ = std::string("CLEARED ") + kSdlActionNames[std::size_t(action)] + " - SAVED keys.cfg";
            return res;
        }
        const std::uint32_t assignable = fresh_buttons & PadAssignable;
        if (!assignable) return res;
        // Take the lowest set bit so a single button or stick direction is bound.
        const std::uint32_t single = assignable & (~assignable + 1u);
        const int swapped = cfg.bindings.assign(action, single);
        if (swapped == -2) {
            status_ = "BUTTON NOT ASSIGNABLE";
            return res;
        }
        capture_pad_ = -1;
        res.keys_changed = true;
        res.command = SdlMenuCommand::SaveKeys;
        if (swapped >= 0) {
            status_ = std::string("SWAPPED WITH ") + kSdlActionNames[std::size_t(swapped)] + " - SAVED keys.cfg";
        } else {
            status_ = std::string("BOUND ") + kSdlActionNames[std::size_t(action)] + " TO " +
                      sdl_pad_button_name(single) + " - SAVED keys.cfg";
        }
        return res;
    }

    SdlMenuResult navigate(SdlMenuNav nav, SdlKeyConfig& cfg, SdlHostSettings& settings) {
        SdlMenuResult res;
        if (!open_) return res;
        if (capturing_key() || capturing_pad()) {
            if (nav == SdlMenuNav::Back) cancel_capture();
            return res;
        }

        const int count = row_count();
        if (nav == SdlMenuNav::Up) {
            cursor_ = (cursor_ + count - 1) % count;
            ensure_visible();
            return res;
        }
        if (nav == SdlMenuNav::Down) {
            cursor_ = (cursor_ + 1) % count;
            ensure_visible();
            return res;
        }
        if (nav == SdlMenuNav::Back) {
            if (page_ == SdlMenuPage::Main) {
                hide();
                res.command = SdlMenuCommand::Resume;
            } else if (page_ == SdlMenuPage::KeyboardBindings || page_ == SdlMenuPage::PadBindings) {
                const int return_row = page_ == SdlMenuPage::KeyboardBindings ? 0 : 1;
                page_ = SdlMenuPage::Controls;
                cursor_ = return_row;
                scroll_ = 0;
                status_.clear();
            } else {
                const int return_row = page_ == SdlMenuPage::Game     ? 1
                                     : page_ == SdlMenuPage::Controls ? 2
                                     : page_ == SdlMenuPage::Video    ? 3
                                                                      : 4;
                page_ = SdlMenuPage::Main;
                cursor_ = return_row;
                scroll_ = 0;
                status_.clear();
            }
            return res;
        }
        if (nav == SdlMenuNav::Reset) {
            if (page_ == SdlMenuPage::KeyboardBindings) {
                cfg.keys = kDefaultSdlScancodes;
                res.keys_changed = true;
                res.command = SdlMenuCommand::SaveKeys;
                status_ = "KEYBOARD RESET TO DEFAULTS - SAVED keys.cfg";
            } else if (page_ == SdlMenuPage::PadBindings) {
                cfg.bindings.reset();
                res.keys_changed = true;
                res.command = SdlMenuCommand::SaveKeys;
                status_ = "GAMEPAD RESET TO DEFAULTS - SAVED keys.cfg";
            }
            return res;
        }

        const int delta = (nav == SdlMenuNav::Left) ? -1 : (nav == SdlMenuNav::Right || nav == SdlMenuNav::Confirm) ? 1 : 0;
        const bool confirm = (nav == SdlMenuNav::Confirm);

        switch (page_) {
        case SdlMenuPage::Main:
            if (!confirm) return res;
            switch (cursor_) {
            case 0: hide(); res.command = SdlMenuCommand::Resume; break;
            case 1: page_ = SdlMenuPage::Game; cursor_ = 0; scroll_ = 0; status_.clear(); break;
            case 2: page_ = SdlMenuPage::Controls; cursor_ = 0; scroll_ = 0; status_.clear(); break;
            case 3: page_ = SdlMenuPage::Video; cursor_ = 0; scroll_ = 0; status_.clear(); break;
            case 4: page_ = SdlMenuPage::Audio; cursor_ = 0; scroll_ = 0; status_.clear(); break;
            case 5: hide(); res.command = SdlMenuCommand::OperatorMenu; break;
            case 6: hide(); res.command = SdlMenuCommand::RestartGame; break;
            case 7: hide(); res.command = SdlMenuCommand::Quit; break;
            default: break;
            }
            return res;

        case SdlMenuPage::Game:
            switch (cursor_) {
            case 0:
                if (delta != 0) {
                    settings.wide = !settings.wide;
                    res.settings_changed = true;
                    res.mode_changed = true;
                    res.command = SdlMenuCommand::SwitchPlayfieldMode;
                    status_ = settings.wide ? "SWITCHED TO WIDESCREEN 16:9" : "SWITCHED TO CLASSIC 4:3";
                }
                break;
            case 1:
                if (delta != 0) {
                    settings.weapon_variants = !settings.weapon_variants;
                    res.settings_changed = true;
                    res.game_changed = true;
                    res.command = SdlMenuCommand::ApplyGame;
                    status_ = "SAVED sdl-settings.cfg";
                }
                break;
            case 2:
                if (delta != 0) {
                    settings.crosshair = (settings.crosshair + crosshair::kStyleCount + delta) % crosshair::kStyleCount;
                    res.settings_changed = true;
                    res.game_changed = true;
                    res.command = SdlMenuCommand::ApplyGame;
                    status_ = "SAVED sdl-settings.cfg";
                }
                break;
            case 3:
                if (delta != 0) {
                    settings.bonus_skip = !settings.bonus_skip;
                    res.settings_changed = true;
                    res.game_changed = true;
                    res.command = SdlMenuCommand::ApplyGame;
                    status_ = "SAVED sdl-settings.cfg";
                }
                break;
            case 4:
                if (confirm) return navigate(SdlMenuNav::Back, cfg, settings);
                break;
            default: break;
            }
            return res;

        case SdlMenuPage::Controls:
            switch (cursor_) {
            case 0:
                if (confirm) { page_ = SdlMenuPage::KeyboardBindings; cursor_ = 0; scroll_ = 0; status_.clear(); }
                break;
            case 1:
                if (confirm) { page_ = SdlMenuPage::PadBindings; cursor_ = 0; scroll_ = 0; status_.clear(); }
                break;
            case 2:
                if (delta != 0) {
                    cfg.swap_pads = !cfg.swap_pads;
                    res.keys_changed = true;
                    res.command = SdlMenuCommand::SaveKeys;
                    status_ = "SAVED keys.cfg";
                }
                break;
            case 3:
                if (delta != 0) {
                    int next = cfg.deadzone + delta * 1000;
                    if (next < 4000) next = 4000;
                    if (next > 24000) next = 24000;
                    if (next != cfg.deadzone) {
                        cfg.deadzone = next;
                        res.keys_changed = true;
                        res.command = SdlMenuCommand::SaveKeys;
                        status_ = "SAVED keys.cfg";
                    }
                }
                break;
            case 4:
                if (confirm) {
                    cfg.reset_defaults(steam_deck_);
                    res.keys_changed = true;
                    res.command = SdlMenuCommand::SaveKeys;
                    status_ = "CONTROLS RESET TO DEFAULTS - SAVED keys.cfg";
                }
                break;
            case 5:
                if (confirm) return navigate(SdlMenuNav::Back, cfg, settings);
                break;
            default: break;
            }
            return res;

        case SdlMenuPage::KeyboardBindings:
            if (!confirm) return res;
            if (cursor_ < SDL_ACTION_COUNT) {
                capture_key_ = cursor_;
                status_ = std::string("PRESS A KEY FOR ") + kSdlActionNames[std::size_t(cursor_)] + " (ESC CANCEL)";
            } else if (cursor_ == SDL_ACTION_COUNT) {
                cfg.keys = kDefaultSdlScancodes;
                res.keys_changed = true;
                res.command = SdlMenuCommand::SaveKeys;
                status_ = "KEYBOARD RESET TO DEFAULTS - SAVED keys.cfg";
            } else {
                return navigate(SdlMenuNav::Back, cfg, settings);
            }
            return res;

        case SdlMenuPage::PadBindings:
            if (!confirm) return res;
            if (cursor_ < SDL_ACTION_COUNT) {
                capture_pad_ = cursor_;
                status_ = std::string("PRESS PAD INPUT FOR ") + kSdlActionNames[std::size_t(cursor_)] + " (RB CLEAR)";
            } else if (cursor_ == SDL_ACTION_COUNT) {
                cfg.bindings.reset();
                res.keys_changed = true;
                res.command = SdlMenuCommand::SaveKeys;
                status_ = "GAMEPAD RESET TO DEFAULTS - SAVED keys.cfg";
            } else {
                return navigate(SdlMenuNav::Back, cfg, settings);
            }
            return res;

        case SdlMenuPage::Video:
            switch (cursor_) {
            case 0:
                if (delta != 0) {
                    settings.fullscreen = !settings.fullscreen;
                    res.settings_changed = true;
                    res.video_changed = true;
                    res.command = SdlMenuCommand::ApplyVideo;
                    status_ = "SAVED sdl-settings.cfg";
                }
                break;
            case 1:
                if (delta != 0) {
                    settings.scaling = (settings.scaling + 3 + delta) % 3;
                    res.settings_changed = true;
                    res.video_changed = true;
                    res.command = SdlMenuCommand::ApplyVideo;
                    status_ = "SAVED sdl-settings.cfg";
                }
                break;
            case 2:
                if (delta != 0) {
                    settings.filter = (settings.filter + SdlHostSettings::kFilterCount + delta) % SdlHostSettings::kFilterCount;
                    res.settings_changed = true;
                    res.video_changed = true;
                    res.command = SdlMenuCommand::ApplyVideo;
                    status_ = "SAVED sdl-settings.cfg";
                }
                break;
            case 3:
                if (delta != 0) {
                    settings.vsync = !settings.vsync;
                    res.settings_changed = true;
                    res.video_changed = true;
                    res.command = SdlMenuCommand::ApplyVideo;
                    status_ = "SAVED sdl-settings.cfg";
                }
                break;
            case 4:
                if (delta != 0) {
                    settings.scanlines = (settings.scanlines + 4 + delta) % 4;
                    res.settings_changed = true;
                    res.video_changed = true;
                    res.command = SdlMenuCommand::ApplyVideo;
                    status_ = "SAVED sdl-settings.cfg";
                }
                break;
            case 5:
                if (delta != 0) {
                    settings.show_fps = !settings.show_fps;
                    res.settings_changed = true;
                    res.video_changed = true;
                    res.command = SdlMenuCommand::ApplyVideo;
                    status_ = "SAVED sdl-settings.cfg";
                }
                break;
            case 6:
                if (delta != 0) {
                    settings.display_sync = !settings.display_sync;
                    res.settings_changed = true;
                    res.video_changed = true;
                    res.command = SdlMenuCommand::ApplyVideo;
                    status_ = settings.display_sync ? "LOCKS TO A 55/110/165 HZ DISPLAY (+0.5% SPEED)"
                                                    : "SAVED sdl-settings.cfg";
                }
                break;
            case 7:
                if (confirm) return navigate(SdlMenuNav::Back, cfg, settings);
                break;
            default: break;
            }
            return res;

        case SdlMenuPage::Audio:
            switch (cursor_) {
            case 0:
                if (delta != 0) {
                    const int next = std::clamp(settings.volume + delta * 10, 0, 100);
                    if (next != settings.volume) {
                        settings.volume = next;
                        res.settings_changed = true;
                        res.audio_changed = true;
                        res.command = SdlMenuCommand::ApplyAudio;
                        status_ = "SAVED sdl-settings.cfg";
                    }
                }
                break;
            case 1:
                if (delta != 0) {
                    settings.muted = !settings.muted;
                    res.settings_changed = true;
                    res.audio_changed = true;
                    res.command = SdlMenuCommand::ApplyAudio;
                    status_ = "SAVED sdl-settings.cfg";
                }
                break;
            case 2:
                if (delta != 0) {
                    settings.audio_hifi = !settings.audio_hifi;
                    res.settings_changed = true;
                    res.audio_changed = true;
                    res.command = SdlMenuCommand::ApplyAudio;
                    status_ = "SAVED sdl-settings.cfg";
                }
                break;
            case 3:
                if (delta != 0) {
                    settings.audio_wide = !settings.audio_wide;
                    res.settings_changed = true;
                    res.audio_changed = true;
                    res.command = SdlMenuCommand::ApplyAudio;
                    status_ = "SAVED sdl-settings.cfg";
                }
                break;
            case 4:
                if (delta != 0) {
                    settings.audio_reverb = (settings.audio_reverb + 3 + delta) % 3;
                    res.settings_changed = true;
                    res.audio_changed = true;
                    res.command = SdlMenuCommand::ApplyAudio;
                    status_ = "SAVED sdl-settings.cfg";
                }
                break;
            case 5:
                if (confirm) return navigate(SdlMenuNav::Back, cfg, settings);
                break;
            default: break;
            }
            return res;
        }
        return res;
    }

    template <typename KeyNameFn>
    std::vector<SdlMenuRow> rows(const SdlKeyConfig& cfg, const SdlHostSettings& settings,
                                 KeyNameFn&& key_name_fn) const {
        std::vector<SdlMenuRow> out;
        auto add = [&](std::string label, std::string value = {}, bool cap = false) {
            const int idx = static_cast<int>(out.size());
            out.push_back({std::move(label), std::move(value), idx == cursor_, cap});
        };
        switch (page_) {
        case SdlMenuPage::Main:
            add("RESUME GAME");
            add("GAME", ">");
            add("CONTROLS", ">");
            add("VIDEO", ">");
            add("AUDIO", ">");
            add("OPERATOR / SERVICE MENU");
            add("RESTART GAME");
            add("QUIT");
            break;
        case SdlMenuPage::Game:
            add("PLAYFIELD MODE", settings.wide ? "WIDESCREEN 16:9" : "CLASSIC 4:3");
            add("WEAPON VARIANTS", settings.wide ? (settings.weapon_variants ? "ON" : "OFF") : "16:9 ONLY");
            add("AIM CROSSHAIR", settings.wide ? crosshair::style_name(settings.crosshair_style()) : "16:9 ONLY");
            add("BONUS SCREEN SKIP", settings.wide ? (settings.bonus_skip ? "ON" : "OFF") : "16:9 ONLY");
            add("BACK");
            break;
        case SdlMenuPage::Controls:
            add("KEYBOARD BINDINGS", ">");
            add("GAMEPAD BINDINGS", ">");
            add("SWAP P1 / P2 PADS", cfg.swap_pads ? "ON" : "OFF");
            add("STICK DEADZONE", std::to_string(cfg.deadzone) + " (" + std::to_string((cfg.deadzone * 100 + 16383) / 32767) + "%)");
            add("RESET CONTROLS TO DEFAULTS");
            add("BACK");
            break;
        case SdlMenuPage::KeyboardBindings:
            for (int i = 0; i < SDL_ACTION_COUNT; ++i) {
                const bool cap = capture_key_ == i;
                add(kSdlActionNames[std::size_t(i)], cap ? "[PRESS KEY]" : key_name_fn(cfg.keys[std::size_t(i)]), cap);
            }
            add("RESET KEYBOARD TO DEFAULTS");
            add("BACK");
            break;
        case SdlMenuPage::PadBindings:
            for (int i = 0; i < SDL_ACTION_COUNT; ++i) {
                const bool cap = capture_pad_ == i;
                add(kSdlActionNames[std::size_t(i)],
                    cap ? "[PRESS PAD]" : sdl_pad_button_name(cfg.bindings.buttons[std::size_t(i)]), cap);
            }
            add("RESET GAMEPAD TO DEFAULTS");
            add("BACK");
            break;
        case SdlMenuPage::Video: {
            static constexpr const char* kScaleNames[] = {"SMOOTH", "INTEGER FILL", "INTEGER EXACT"};
            static constexpr const char* kScanlineNames[] = {"OFF", "SUBTLE", "CLASSIC", "STRONG"};
            add("FULLSCREEN", settings.fullscreen ? "ON" : "OFF");
            add("SCALING", kScaleNames[std::clamp(settings.scaling, 0, 2)]);
            static constexpr const char* kFilterNames[] = {"NEAREST", "LINEAR", "SHARP", "BALANCED"};
            add("FILTER", kFilterNames[std::clamp(settings.filter, 0, SdlHostSettings::kFilterCount - 1)]);
            add("VSYNC", settings.vsync ? "ON" : "OFF");
            add("CRT SCANLINES", kScanlineNames[std::clamp(settings.scanlines, 0, 3)]);
            add("SHOW FPS", settings.show_fps ? "ON" : "OFF");
            add("DISPLAY SYNC", settings.display_sync ? "ON" : "OFF");
            add("BACK");
            break;
        }
        case SdlMenuPage::Audio: {
            static constexpr const char* kReverbNames[] = {"OFF", "STUDIO", "ARENA"};
            add("MASTER VOLUME", std::to_string(settings.volume) + "%");
            add("MUTE", settings.muted ? "ON" : "OFF");
            add("HI-FI AUDIO", settings.audio_hifi ? "ON" : "OFF");
            add("STEREO WIDE", settings.audio_wide ? "ON" : "OFF");
            add("REVERB", kReverbNames[std::clamp(settings.audio_reverb, 0, 2)]);
            add("BACK");
            break;
        }
        }
        return out;
    }

    static constexpr int kMaxVisibleRows = 12;

private:
    void ensure_visible() {
        if (cursor_ < scroll_) scroll_ = cursor_;
        if (cursor_ >= scroll_ + kMaxVisibleRows) scroll_ = cursor_ - kMaxVisibleRows + 1;
    }

    bool steam_deck_ = false;
    bool open_ = false;
    SdlMenuPage page_ = SdlMenuPage::Main;
    int cursor_ = 0;
    int scroll_ = 0;
    int capture_key_ = -1;
    int capture_pad_ = -1;
    std::string status_;
};

#ifdef SDL_h_
// Minimal, crisp Press Start 2P bitmap text & panel renderer using SDL3's
// built-in 2D renderer (no external fonts or SDL_ttf needed).
inline void sdl_draw_text(SDL_Renderer* renderer, float x, float y, float scale,
                          std::string_view text, SDL_Color color) {
    SDL_SetRenderDrawColor(renderer, color.r, color.g, color.b, color.a);
    float cx = x;
    for (unsigned char ch : text) {
        if (ch >= 'a' && ch <= 'z') ch = static_cast<unsigned char>(ch - 'a' + 'A');
        if (ch >= 32 && ch <= 126) {
            const auto& glyph = kPixelFont8x8[ch - 32];
            for (int row = 0; row < 8; ++row) {
                const std::uint8_t bits = glyph[row];
                if (!bits) continue;
                for (int col = 0; col < 8; ++col) {
                    if (bits & (0x80u >> col)) {
                        const SDL_FRect px{cx + col * scale, y + row * scale, scale, scale};
                        SDL_RenderFillRect(renderer, &px);
                    }
                }
            }
        }
        cx += 8.0f * scale;
    }
}

inline void sdl_render_scanlines(SDL_Renderer* renderer, const SDL_FRect& dest, int level) {
    if (level <= 0 || dest.h < 4.0f) return;
    static constexpr std::uint8_t kAlpha[4] = {0, 42, 82, 128};
    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(renderer, 0, 0, 0, kAlpha[std::clamp(level, 0, 3)]);
    const float pitch = std::max(2.0f, std::floor(dest.h / 256.0f));
    const float bar = std::max(1.0f, std::floor(pitch * 0.45f));
    for (float y = dest.y; y < dest.y + dest.h; y += pitch) {
        const SDL_FRect line{dest.x, y, dest.w, bar};
        SDL_RenderFillRect(renderer, &line);
    }
}

inline void sdl_render_fps(SDL_Renderer* renderer, int out_w, double fps) {
    if (out_w <= 0) return;
    char buf[24];
    std::snprintf(buf, sizeof buf, "%.1f FPS", fps);
    const std::string_view text(buf);
    const float scale = out_w >= 1200 ? 2.0f : 1.0f;
    const float w = float(text.size()) * 8.0f * scale + 10.0f * scale;
    const float h = 12.0f * scale;
    const float x = float(out_w) - w - 8.0f;
    const float y = 8.0f;
    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(renderer, 8, 12, 22, 185);
    const SDL_FRect bg{x, y, w, h};
    SDL_RenderFillRect(renderer, &bg);
    sdl_draw_text(renderer, x + 5.0f * scale, y + 2.0f * scale, scale, text, {110, 255, 175, 255});
}

inline void sdl_render_menu(SDL_Renderer* renderer, int out_w, int out_h,
                            const SdlMenu& menu, const SdlKeyConfig& cfg,
                            const SdlHostSettings& settings,
                            const std::filesystem::path& data_dir) {
    if (!menu.open() || out_w <= 0 || out_h <= 0) return;

    SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
    // Dim the paused arcade frame behind the overlay.
    SDL_SetRenderDrawColor(renderer, 6, 8, 16, 205);
    const SDL_FRect full{0.0f, 0.0f, float(out_w), float(out_h)};
    SDL_RenderFillRect(renderer, &full);

    const float scale = std::min(out_w / 448.0f, out_h / 270.0f);
    const float glyph_w = 8.0f * scale;
    const float line_h = 14.0f * scale;
    const float panel_w = std::min(float(out_w) - 24.0f, 52.0f * glyph_w);

    auto key_name = [](int sc) -> std::string {
        const char* name = SDL_GetScancodeName(static_cast<SDL_Scancode>(sc));
        return (name && name[0]) ? std::string(name) : ("KEY " + std::to_string(sc));
    };
    const auto all_rows = menu.rows(cfg, settings, key_name);
    const int total = static_cast<int>(all_rows.size());
    const int visible = std::min(total, SdlMenu::kMaxVisibleRows);
    const int start = std::clamp(menu.scroll(), 0, std::max(0, total - visible));

    const float header_h = 30.0f * scale;
    const float footer_h = 38.0f * scale;
    const float panel_h = std::min(float(out_h) - 20.0f, header_h + visible * line_h + footer_h + 12.0f * scale);
    const float px = std::floor((out_w - panel_w) * 0.5f);
    const float py = std::floor((out_h - panel_h) * 0.5f);

    const SDL_Color steel{84,159,158,255}, dark{9,21,30,255}, red{127,26,28,255};
    const SDL_Color gold{255,212,78,255}, white{236,240,232,255}, ink{4,8,12,255};
    auto fill = [&](float x, float y, float w, float h, SDL_Color c) {
        SDL_SetRenderDrawColor(renderer,c.r,c.g,c.b,c.a);
        const SDL_FRect rect{x,y,w,h};
        SDL_RenderFillRect(renderer,&rect);
    };
    fill(px+3*scale,py+3*scale,panel_w,panel_h,ink);
    fill(px,py,panel_w,panel_h,steel);
    fill(px+scale,py+scale,panel_w-2*scale,panel_h-2*scale,dark);
    fill(px+scale,py+scale,panel_w-2*scale,header_h-4*scale,red);
    fill(px+scale,py+header_h-3*scale,panel_w-2*scale,scale,gold);
    const int chase = int((SDL_GetTicks()/110)%3);
    for (int i = 0; (i*7+7)*scale < panel_w; ++i) {
        for (int band = 0; band < 2; ++band)
            fill(px+(i*7+4)*scale,py+(3+19*band)*scale,2*scale,2*scale,
                 (i+band+chase)%3 == 0 ? SDL_Color{255,250,220,255} : SDL_Color{200,110,30,255});
    }
    const std::string title = menu.title();
    const float title_x = px + std::max(10.0f * scale, (panel_w - title.size() * glyph_w) * 0.5f);
    sdl_draw_text(renderer, title_x, py + 10.0f * scale, scale, title, gold);

    // Menu rows.
    const float row_x = px + 14.0f * scale;
    const float val_right = px + panel_w - 14.0f * scale;
    for (int i = 0; i < visible; ++i) {
        const auto& row = all_rows[std::size_t(start + i)];
        const float ry = py + header_h + 4.0f * scale + i * line_h;
        const float left = px+8*scale, width = panel_w-16*scale;
        fill(left,ry-2*scale,width,line_h-2*scale,row.selected ? red : SDL_Color{18,34,46,255});
        if (row.selected) {
            fill(left,ry-2*scale,3*scale,line_h-2*scale,gold);
            fill(left,ry-2*scale,width,scale,gold);
            fill(left,ry+9*scale,width,scale,gold);
        }
        const SDL_Color label_col = row.selected ? gold : white;
        const SDL_Color val_col = row.capturing ? gold : row.selected ? white : SDL_Color{106,204,221,255};
        const std::string prefix = row.selected ? "> " : "  ";
        const auto label = prefix + row.label;
        const float chars = float(label.size() + (row.value.empty() ? 0 : 2 + row.value.size()));
        const float size = std::min(scale, (val_right-row_x)/(8*chars));
        const float baseline = ry + 4*(scale-size);
        sdl_draw_text(renderer, row_x, baseline, size, label, label_col);
        if (!row.value.empty())
            sdl_draw_text(renderer, val_right - row.value.size()*8*size, baseline, size, row.value, val_col);
    }

    // Scroll indicator when list exceeds visible rows.
    if (total > visible) {
        std::string scroll_hint;
        if (start > 0) scroll_hint += "^ ";
        scroll_hint += std::to_string(start + 1) + "-" + std::to_string(start + visible) + "/" + std::to_string(total);
        if (start + visible < total) scroll_hint += " V";
        const float sx = val_right - scroll_hint.size() * glyph_w * 0.75f;
        sdl_draw_text(renderer, sx, py + 11.0f * scale, scale * 0.75f, scroll_hint, {150, 190, 210, 255});
    }

    // Status line + controls hint at bottom of panel.
    const float footer_y = py + panel_h - footer_h + 4.0f * scale;
    fill(px+scale,footer_y-6*scale,panel_w-2*scale,footer_h,ink);
    fill(px+scale,footer_y-6*scale,panel_w-2*scale,scale,gold);
    const float small = scale * 0.75f;
    std::string status = menu.status();
    if (status.empty()) {
        status = (menu.steam_deck() ? "STEAM DECK | " : "") + std::string("CONFIG: ") + (data_dir / "keys.cfg").string();
    }
    const std::size_t max_chars = static_cast<std::size_t>(std::max(16.0f, (panel_w - 24.0f * scale) / (8.0f * small)));
    if (status.size() > max_chars) {
        status = "..." + status.substr(status.size() - (max_chars - 3));
    }
    sdl_draw_text(renderer, row_x, footer_y, small, status, {106,204,221,255});

    const char* hint = menu.capturing_key()
        ? "PRESS ANY KEY TO BIND   ESC: CANCEL"
        : menu.capturing_pad()
        ? "PRESS PAD BUTTON/STICK   RB: CLEAR   START/ESC: CANCEL"
        : menu.steam_deck()
        ? "DPAD/LS: MOVE  L/R: CHANGE  A: SELECT  B: BACK"
        : "UP/DN: MOVE  LT/RT: CHANGE  ENTER/A: OK  ESC/B: BACK";
    const float hint_scale = std::min(small, (val_right-row_x)/(8.0f*std::string_view(hint).size()));
    sdl_draw_text(renderer, row_x, footer_y + 14.0f * scale, hint_scale, hint, white);
}
#endif

}  // namespace stv::host
