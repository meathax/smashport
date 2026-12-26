#pragma once
// PC-only preferences inspired by TMNT-port's OPTIONS persistence. They never
// replace game CMOS or participate in the original machine's state.
#include <array>
#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <string_view>

namespace stv::host {

struct PcSettings {
    int window_scale = 0;  // 0 = automatic, 1..6 = requested window size
    int scaling = 1;       // matches ScaleMode: IntegerExact, IntegerFill, Smooth
    int filter = 0;        // matches VideoFilterMode: Nearest, Linear, Sharp, CRT
    int glow = 0, sharpen = 0; // optional GPU effects: off/low/medium/high (picture is always flat)
    // Engine baseline. A first run (no settings file) starts from first_run_settings().
    bool enhance = false;
    bool particles = true, blood = true, debris = true, smoke = true, fire = true;
    bool hardware_rt = false;
    int rt_bounce = 2; // ray-traced bounce light (radiance cascades): off/low/medium/high
    int vol_light = 2; // ray-traced volumetric light in haze and smoke: off/low/medium/high
    bool voxels = false;
    bool shockwaves = false, brass = false, muzzle_flash = true;
    int room_cinema = 2; // 0 off, 1 low, 2 medium, 3 high
    bool persistent_gore = false, destruction = false, weapon_impacts = false, fluid_smoke = false;
    bool explosive_debris = true;
    int atmosphere = 2, sprite_rim = 1, contact_shadows = 2, wet_materials = 2;
    int heat_distortion = 1, emissive_spill = 2, cinematic_grade = 2;
    // Next-gen SDR post-processing toggles & levels (0 = off, 1 = low, 2 = medium, 3 = high).
    bool post_prismatic_waves = true;
    int post_heat_haze = 2, post_radial_blur = 1;
    int post_broadcast_glitch = 1, post_halation_grain = 2, post_room_grade = 2;
    // Native-grid pixel-art graphics mode (default on; retired Options toggle).
    bool test_graphics = true;
    bool ultra_plus = false;
    int particle_budget = 0; // Additional GPU simulation: off / 250k / 500k / 1M
    // Ultra+, and hardware ray tracing on its own, light the room themselves.
    bool native_grid() const { return test_graphics && !(enhance ? ultra_plus : hardware_rt); }
    // Cosmetic combat feedback. Levels are 0 = off, 1 = low, 2 = medium, 3 = high.
    int combat_feedback = 1;
    int camera_shake = 1, zoom_punch = 1, hit_flash = 0, edge_effects = 0;
    int weapon_signatures = 1;
    bool reduce_shake = false, reduce_flashing = false, reduce_motion = false;
    // Camera motion is no longer a setting: presentation is always arcade exact
    // (each original game frame is shown as the board drew it).
    int run_ahead = 1; // offline speculative video frames, 0..3
    bool fullscreen = false;   // first_run_settings() turns borderless fullscreen on
    // Fullscreen mode: borderless (default) or DXGI exclusive. Exclusive avoids
    // the desktop compositor and can raise the display rate on high-refresh and
    // variable-refresh displays; it changes Alt-Tab behaviour.
    bool exclusive_fullscreen = false;
    // Main-menu background: the static menu poster image (default, no scene
    // rendering) or the live 3D booth.
    bool menu_3d = false;
    bool vsync = true;     // default: display sync (presentation follows the desktop compositor)
    // Frame rate. Arcade (default, false): one picture per game frame, capped at
    // the board's exact 54.7 Hz; VSync on shows each on the next compositor
    // refresh. Unlocked presents straight to the swap chain: with VSync on, one
    // interpolated picture per display refresh (no tearing); with VSync off, as
    // fast as the GPU allows (flip-model tearing). The game still advances at
    // the arcade rate either way.
    bool unlocked_fps = false;
    // Compositor-gated presentation (DwmFlush); swap-chain VSync follows vsync.
    bool sync_presentation() const noexcept { return !unlocked_fps && vsync; }
    bool show_fps = false;
    int volume = 100;
    bool muted = false;
    // Sound enhancements (output only; the retail board stream is unchanged).
    bool extended_sound = true;   // extra sound boards: nothing is cut off
    int reverb = 1;               // 0 off, 1 studio, 2 arena
    bool audio_wide = true;       // stereo widening
    bool audio_hifi = true;       // analog-style smoothing, bass and limiter
    bool hires_audio = true;      // hi-res FM, band-limited DAC/CVSD, stereo YM, lookahead limiter
    bool kill_tick = true;        // Widescreen: quiet host tick per enemy death
    // Widescreen 300+ custom powerups/weapons toggle (default on; Widescreen only).
    bool weapon_variants = true;
    bool variant_notify = true;    // presentation only: pickup toast
    bool update_check = true;      // main menu "update available" notice
    // Widescreen game-show presentation (host overlay only, never game state).
    bool score_popups = true, room_clear_show = true, prize_bursts = true, instant_replay = true;
    int pixel_rim_intensity = 40; // Percent of full rim opacity
    int player_marker = 4;   // Widescreen only, off / split ring / chevron / P1 and P2 tags / pixel rim
    bool item_names = true;   // Widescreen: name label for every collected item
    // Per player 1-4 (3-4: the Widescreen players 3/4 on pads 3/4, docs/FOUR_PLAYER.md).
    std::array<int, 4> outfit{0, 0, 2, 3};   // contestant style per player (outfits.hpp; 0 = classic), all selectable
    std::array<int, 4> character{};   // playable character per player (characters.hpp; 0 = the contestant)
    struct CompanionSlot {
        bool enabled = false;
        int character = 0;   // 0..99 (characters.hpp)
        int outfit = 0;      // 0..15 (outfits.hpp when character == 0)
        int style = 0;       // reserved (0 = Balanced; legacy values 0..5 normalized on load)
        bool operator==(const CompanionSlot&) const = default;
    };
    // Widescreen local solo / 2P co-op AI companions: up to 4 bodyguards (off by default).
    std::array<CompanionSlot, 4> companions{{
        {false, 11, 1, 0}, // Guard 1 default: Bill Rizer
        {false,  5, 2, 0}, // Guard 2 default: Ash Williams
        {false, 23, 0, 0}, // Guard 3 default
        {false, 42, 0, 0}, // Guard 4 default
    }};
    int difficulty = 0;            // Widescreen difficulty last chosen at PLAY: 0 NORMAL, 1 HARD, 2 INSANE
    int active_companion_count() const noexcept {
        int n = 0;
        for (const auto& c : companions) if (c.enabled) ++n;
        return n;
    }
    std::map<std::string, std::uint64_t> character_kills;   // lifetime enemies killed per character id
    int announcer = 2;             // call-outs: 0 off, 1 rarely, 2 normal, 3 frequent
    bool swap_pads = false;
    int prompt_style = 0;   // button prompts: 0 auto (last device; Xbox until known), 1 Xbox, 2 PlayStation, 3 keyboard
    std::string player_name = "PLAYER";
    bool operator==(const PcSettings&) const = default;
};

inline constexpr unsigned HardwareRayTracingEffectMask = 1u << 21;
inline constexpr unsigned RoomCinemaEffectMask = 1u << 29;
inline constexpr unsigned TestGraphicsEffectMask = 1u << 30;

inline unsigned environment_levels(const PcSettings& settings) {
    return unsigned(settings.atmosphere) |
           (unsigned(settings.sprite_rim) << 2) |
           (unsigned(settings.contact_shadows) << 4) |
           (unsigned(settings.wet_materials) << 6) |
           (unsigned(settings.heat_distortion) << 8) |
           (unsigned(settings.emissive_spill) << 10) |
           (unsigned(settings.cinematic_grade) << 12);
}

inline unsigned environment_effect_mask(const PcSettings& settings) {
    return (settings.atmosphere ? 1u << 22 : 0u) |
           (settings.sprite_rim ? 1u << 23 : 0u) |
           (settings.contact_shadows ? 1u << 24 : 0u) |
           (settings.wet_materials ? 1u << 25 : 0u) |
           (settings.heat_distortion ? 1u << 26 : 0u) |
           (settings.emissive_spill ? 1u << 27 : 0u) |
           (settings.cinematic_grade ? 1u << 28 : 0u);
}

inline void enable_all_visual_effects(PcSettings& settings) {
    settings.enhance = true;
    settings.particles = settings.blood = settings.debris = true;
    settings.smoke = settings.fire = true;
    settings.voxels = settings.shockwaves = true;
    settings.brass = settings.muzzle_flash = true;
    settings.persistent_gore = settings.destruction = true;
    settings.weapon_impacts = settings.fluid_smoke = settings.explosive_debris = true;
    settings.atmosphere = settings.sprite_rim = settings.contact_shadows = 3;
    settings.wet_materials = settings.heat_distortion = settings.emissive_spill = 3;
    settings.cinematic_grade = settings.room_cinema = 3;
    settings.combat_feedback = settings.camera_shake = settings.zoom_punch = 3;
    settings.hit_flash = settings.edge_effects = settings.weapon_signatures = 3;
    settings.post_prismatic_waves = true;
    settings.post_heat_haze = settings.post_radial_blur = 3;
    settings.post_broadcast_glitch = settings.post_halation_grain = settings.post_room_grade = 3;
}

// Enhancement presets (Options > Enhance > PRESETS): 0 LOW, 1 MEDIUM, 2 HIGH,
// 3 ULTRA (first-run default), 4 ULTRA+ (material and studio lighting).
// Graphics only: GAME-page toggles, video-page picture settings, accessibility,
// audio and outfits are untouched.
inline constexpr const char* kVisualPresetNames[] = {"LOW", "MEDIUM", "HIGH", "ULTRA", "ULTRA+"};
inline void apply_visual_preset(PcSettings& s, int preset) {
    preset = preset < 0 ? 0 : preset > 4 ? 4 : preset;
    s.ultra_plus = preset == 4;
    s.particle_budget = s.ultra_plus ? 3 : 0;
    if (preset >= 3) {
        enable_all_visual_effects(s);
        s.hardware_rt = true; s.rt_bounce = s.vol_light = 3;
        return;
    }
    const bool med = preset >= 1, high = preset >= 2;
    s.enhance = true;
    s.particles = s.blood = s.smoke = s.fire = s.muzzle_flash = true;
    s.debris = s.explosive_debris = s.shockwaves = s.brass = s.weapon_impacts = med;
    s.persistent_gore = s.destruction = s.fluid_smoke = s.voxels = high;
    s.hardware_rt = high;
    s.rt_bounce = s.vol_light = high ? 2 : 1;
    s.atmosphere = s.contact_shadows = s.emissive_spill = s.cinematic_grade = s.room_cinema = preset + 1;
    s.sprite_rim = s.wet_materials = s.heat_distortion = preset;
    s.combat_feedback = s.camera_shake = s.weapon_signatures = preset + 1;
    s.zoom_punch = s.hit_flash = s.edge_effects = preset;
    s.post_prismatic_waves = med;
    s.post_heat_haze = preset;
    s.post_radial_blur = s.post_broadcast_glitch = high ? 1 : 0;
    s.post_halation_grain = s.post_room_grade = high ? 2 : 1;
}
// The preset the settings match (hardware RT ignored: it may be unavailable), or -1 = custom.
inline int detect_visual_preset(const PcSettings& s) {
    for (int p = 4; p >= 0; --p) {
        PcSettings c = s;
        apply_visual_preset(c, p);
        c.hardware_rt = s.hardware_rt;
        c.test_graphics = s.test_graphics;
        if (c == s) return p;
    }
    return -1;
}

// What a brand-new install starts with: ULTRA enhancements, borderless fullscreen,
// display-synced frame rate,
// every GAME-page element on.
inline PcSettings first_run_settings() {
    PcSettings s;
    apply_visual_preset(s, 3);
    s.fullscreen = true;
    return s;
}

enum class SettingsLoad { Defaults, Loaded, Invalid };
std::string pc_player_name(std::string_view text);
SettingsLoad load_pc_settings(const std::filesystem::path& file, PcSettings& settings, std::string& error);
bool save_pc_settings(const std::filesystem::path& file, const PcSettings& settings, std::string& error);

} // namespace stv::host
