// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026, Sebastian Toyos
// Adapted settings/name handling from cheviman/tmnt-port ports/sdl2/main.c,
// commit 401c3694e5f89fa5844c384cfd82512803202cf9. Smash adds a versioned,
// bounded parser and atomic replacement; only local PC preferences are saved.
// Full upstream notice: third_party/tmnt-port/LICENSE.
#include <algorithm>
#include "stv/host/pc_settings.hpp"
#include "stv/host/video_filter.hpp"
#include <charconv>
#include <fstream>
#include <iterator>
#include <set>
#include <sstream>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace stv::host {

std::string pc_player_name(std::string_view text) {
    std::string result;
    for (char c : text) {
        if (c >= 'a' && c <= 'z') c = char(c - 'a' + 'A');
        if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '-' || c == ' ') {
            if (result.empty() && c == ' ') continue;
            result.push_back(c);
            if (result.size() == 10) break;
        }
    }
    while (!result.empty() && result.back() == ' ') result.pop_back();
    return result.empty() ? "PLAYER" : result;
}

namespace {
constexpr std::size_t kMaxSettingsBytes = 16384;
bool valid(const PcSettings& s) {
    return s.run_ahead >= 0 && s.run_ahead <= 3 && s.window_scale >= 0 && s.window_scale <= 6 && s.scaling >= 0 && s.scaling <= 2 &&
           s.filter >= 0 && s.filter < kVideoFilterCount && s.glow >= 0 && s.glow <= 3 && s.sharpen >= 0 && s.sharpen <= 3 &&
           s.room_cinema >= 0 && s.room_cinema <= 3 && s.particle_budget >= 0 && s.particle_budget <= 3 &&
           s.atmosphere >= 0 && s.atmosphere <= 3 && s.sprite_rim >= 0 && s.sprite_rim <= 3 &&
           s.contact_shadows >= 0 && s.contact_shadows <= 3 && s.wet_materials >= 0 && s.wet_materials <= 3 &&
           s.heat_distortion >= 0 && s.heat_distortion <= 3 && s.emissive_spill >= 0 && s.emissive_spill <= 3 &&
           s.cinematic_grade >= 0 && s.cinematic_grade <= 3 && s.rt_bounce >= 0 && s.rt_bounce <= 3 && s.vol_light >= 0 && s.vol_light <= 3 &&
           s.combat_feedback >= 0 && s.combat_feedback <= 3 &&
           s.camera_shake >= 0 && s.camera_shake <= 3 && s.zoom_punch >= 0 && s.zoom_punch <= 3 &&
           s.hit_flash >= 0 && s.hit_flash <= 3 && s.edge_effects >= 0 && s.edge_effects <= 3 &&
           s.weapon_signatures >= 0 && s.weapon_signatures <= 3 &&
           s.post_heat_haze >= 0 && s.post_heat_haze <= 3 &&
           s.post_radial_blur >= 0 && s.post_radial_blur <= 3 &&
           s.post_broadcast_glitch >= 0 && s.post_broadcast_glitch <= 3 &&
           s.post_halation_grain >= 0 && s.post_halation_grain <= 3 &&
           s.post_room_grade >= 0 && s.post_room_grade <= 3 &&
           s.volume >= 0 && s.volume <= 100 && s.reverb >= 0 && s.reverb <= 2 &&
           s.player_marker >= 0 && s.player_marker <= 4 &&
           s.pixel_rim_intensity >= 0 && s.pixel_rim_intensity <= 100 &&
           s.announcer >= 0 && s.announcer <= 3 && s.prompt_style >= 0 && s.prompt_style <= 3 &&
           s.difficulty >= 0 && s.difficulty <= 2 &&
           std::all_of(s.outfit.begin(), s.outfit.end(), [](int v) { return v >= 0 && v <= 15; }) &&
           std::all_of(s.character.begin(), s.character.end(), [](int v) { return v >= 0 && v <= 255; }) &&
           [&] {
               for (const auto& c : s.companions)
                   if (c.character < 0 || c.character > 255 || c.outfit < 0 || c.outfit > 15 || c.style < 0 || c.style > 5) return false;
               return true;
           }() &&
           s.player_name == pc_player_name(s.player_name);
}
bool number(std::string_view value, int& result) {
    if (value.empty()) return false;
    const auto parsed = std::from_chars(value.data(), value.data() + value.size(), result);
    return parsed.ec == std::errc{} && parsed.ptr == value.data() + value.size();
}
bool number64(std::string_view value, std::uint64_t& result) {
    if (value.empty()) return false;
    const auto parsed = std::from_chars(value.data(), value.data() + value.size(), result);
    return parsed.ec == std::errc{} && parsed.ptr == value.data() + value.size();
}
bool valid_char_id(std::string_view id) {
    if (id.empty() || id.size() > 32) return false;
    for (char c : id) if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_')) return false;
    return true;
}
}

SettingsLoad load_pc_settings(const std::filesystem::path& file, PcSettings& settings, std::string& error) {
    settings = PcSettings{};
    error.clear();
    std::error_code ec;
    const bool exists = std::filesystem::exists(file, ec);
    if (!exists && !ec) { settings = first_run_settings(); return SettingsLoad::Defaults; }
    const auto size = std::filesystem::file_size(file, ec);
    if (ec || size > kMaxSettingsBytes) { error = "PC settings could not be read (maximum 16384 bytes)"; return SettingsLoad::Invalid; }
    std::ifstream input(file, std::ios::binary);
    if (!input) { error = "PC settings could not be opened"; return SettingsLoad::Invalid; }
    std::string text((std::istreambuf_iterator<char>(input)), {});
    if (text.size() != size || text.find('\0') != std::string::npos) {
        error = "PC settings are incomplete or contain invalid text"; return SettingsLoad::Invalid;
    }
    PcSettings candidate;
    std::set<std::string> seen;
    std::istringstream lines(text);
    std::string line;
    bool version = false, hasVisualOptions = false, hasRoomCinema = false;
    std::set<std::string> legacyOn; // retired keys an old build saved as 1 (migration only)
    int versionNumber = 0;
    auto invalid = [&] { error = "Invalid PC setting: " + line.substr(0, 80); return SettingsLoad::Invalid; };
    while (std::getline(lines, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line.front() == '#') continue;
        if (line.size() > 160) return invalid();
        const auto equals = line.find('=');
        if (equals == std::string::npos) return invalid();
        const std::string key = line.substr(0, equals), value = line.substr(equals + 1);
        if (!seen.insert(key).second) return invalid();
        if (key == "name") { candidate.player_name = pc_player_name(value); continue; }
        if (key.rfind("char_kills.", 0) == 0) {
            const std::string_view cid = std::string_view(key).substr(11);
            std::uint64_t k = 0;
            if (!valid_char_id(cid) || !number64(value, k)) return invalid();
            if (k > 0) candidate.character_kills[std::string(cid)] = k;
            continue;
        }
        int n = 0;
        if (!number(value, n)) return invalid();
        if (key == "version") { if (n < 1 || n > 4) return invalid(); version = true; versionNumber = n; }
        else if (key == "window_scale") candidate.window_scale = n;
        else if (key == "scaling") candidate.scaling = n;
        else if (key == "filter") candidate.filter = n;
        else if (key == "glow") candidate.glow = n;
        else if (key == "sharpen") candidate.sharpen = n;
        else if (key == "curvature") { if (n < 0 || n > 3) return invalid(); } // retired: the picture is always flat
        else if (key == "atmosphere") candidate.atmosphere = n;
        else if (key == "sprite_rim") candidate.sprite_rim = n;
        else if (key == "contact_shadows") candidate.contact_shadows = n;
        else if (key == "wet_materials") candidate.wet_materials = n;
        else if (key == "heat_distortion") candidate.heat_distortion = n;
        else if (key == "emissive_spill") candidate.emissive_spill = n;
        else if (key == "rt_bounce") candidate.rt_bounce = n;
        else if (key == "vol_light") candidate.vol_light = n;
        else if (key == "rt_reflect") { /* removed option; old files stay valid */ }
        else if (key == "cinematic_grade") candidate.cinematic_grade = n;
        else if (key == "volume") candidate.volume = n;
        else if (key == "hardware_rt" || key == "explosive_debris" || key == "enhance" || key == "particles" || key == "blood" || key == "debris" || key == "smoke" || key == "fire" || key == "lighting" || key == "ray_tracing" || key == "voxels" || key == "shockwaves" || key == "tracers" || key == "brass" || key == "muzzle_flash" || key == "room_lights" || key == "persistent_gore" || key == "materials" || key == "destruction" || key == "studio" || key == "weapon_impacts" || key == "fluid_smoke") {
            if (n != 0 && n != 1) return invalid();
            if (key == "enhance") candidate.enhance = n != 0;
            if (key == "particles") candidate.particles = n != 0;
            if (key == "blood") candidate.blood = n != 0;
            if (key == "debris") candidate.debris = n != 0;
            if (key == "smoke") candidate.smoke = n != 0;
            if (key == "fire") candidate.fire = n != 0;
            // Retired options that never rendered anything: accepted, remembered for migration, not saved.
            if (key == "lighting" || key == "ray_tracing" || key == "tracers" || key == "room_lights") { if (n) legacyOn.insert(key); }
            if (key == "hardware_rt") candidate.hardware_rt = n != 0;
            if (key == "shockwaves") candidate.shockwaves = n != 0;
            if (key == "persistent_gore") { candidate.persistent_gore = n != 0; hasVisualOptions = true; }
            if (key == "materials") hasVisualOptions = true; // retired preference
            if (key == "destruction") { candidate.destruction = n != 0; hasVisualOptions = true; }
            if (key == "studio") hasVisualOptions = true; // retired preference
            if (key == "weapon_impacts") { candidate.weapon_impacts = n != 0; hasVisualOptions = true; }
            if (key == "fluid_smoke") { candidate.fluid_smoke = n != 0; hasVisualOptions = true; }
            if (key == "explosive_debris") candidate.explosive_debris = n != 0;
            if (key == "muzzle_flash") candidate.muzzle_flash = n != 0;
            if (key == "brass") candidate.brass = n != 0;
            if (key == "voxels") candidate.voxels = n != 0;
        }
        else if (key == "run_ahead") candidate.run_ahead = n;
        else if (key == "room_cinema") { candidate.room_cinema = n; hasRoomCinema = true; }
        else if (key == "combat_feedback") candidate.combat_feedback = n;
        else if (key == "camera_shake") candidate.camera_shake = n;
        else if (key == "zoom_punch") candidate.zoom_punch = n;
        else if (key == "hit_flash") candidate.hit_flash = n;
        else if (key == "edge_effects") candidate.edge_effects = n;
        else if (key == "weapon_signatures") candidate.weapon_signatures = n;
        else if (key == "post_prismatic_waves") { if (n != 0 && n != 1) return invalid(); candidate.post_prismatic_waves = n != 0; }
        else if (key == "post_heat_haze") candidate.post_heat_haze = n;
        else if (key == "post_puddle_reflections" || key == "post_lens_optics" ||
                 key == "post_phosphor_trails" || key == "post_motion_blur") { /* removed option; old files stay valid */ }
        else if (key == "post_radial_blur") candidate.post_radial_blur = n;
        else if (key == "post_broadcast_glitch") candidate.post_broadcast_glitch = n;
        else if (key == "post_halation_grain") candidate.post_halation_grain = n;
        else if (key == "post_room_grade") candidate.post_room_grade = n;
        else if (key == "particle_budget") candidate.particle_budget = n;
        else if (key == "ultra_plus") { if (n != 0 && n != 1) return invalid(); candidate.ultra_plus = n != 0; }
        else if (key == "test_graphics") { if (n != 0 && n != 1) return invalid(); } // retired: native grid is the default outside Ultra+
        else if (key == "temporal_trails") { if (n < 0 || n > 3) return invalid(); } // retired preference
        else if (key == "reverb") candidate.reverb = n;
        else if (key == "weapon_variants") { if (n < 0 || n > 2) return invalid(); candidate.weapon_variants = n != 0; }
        else if (key == "variant_notify") { if (n != 0 && n != 1) return invalid(); candidate.variant_notify = n != 0; }
        else if (key == "update_check") { if (n != 0 && n != 1) return invalid(); candidate.update_check = n != 0; }
        else if (key == "score_popups" || key == "room_clear_show" || key == "prize_bursts" || key == "instant_replay") {
            if (n != 0 && n != 1) return invalid();
            (key == "score_popups" ? candidate.score_popups : key == "room_clear_show" ? candidate.room_clear_show :
             key == "prize_bursts" ? candidate.prize_bursts : candidate.instant_replay) = n != 0;
        }
        else if (key == "announcer") { if (n < 0 || n > 3) return invalid(); candidate.announcer = n; }
        else if (key == "difficulty") { if (n < 0 || n > 2) return invalid(); candidate.difficulty = n; }
        else if (key == "player_marker") candidate.player_marker = n;
        else if (key == "pixel_rim_intensity") candidate.pixel_rim_intensity = n;
        else if (key == "item_names") { if (n != 0 && n != 1) return invalid(); candidate.item_names = n != 0; }
        else if (key.size() == 9 && key.rfind("outfit_p", 0) == 0 && key[8] >= '1' && key[8] <= '4') { if (n < 0 || n > 15) return invalid(); candidate.outfit[std::size_t(key[8] - '1')] = n; }
        else if (key == "button_prompts") { if (n < 0 || n > 3) return invalid(); candidate.prompt_style = n; }
        else if (key.size() == 12 && key.rfind("character_p", 0) == 0 && key[11] >= '1' && key[11] <= '4') { if (n < 0 || n > 255) return invalid(); candidate.character[std::size_t(key[11] - '1')] = n; }
        else if (key.rfind("companion_", 0) == 0 && key.size() >= 13 && key[10] >= '0' && key[10] <= '3' && key[11] == '_') {
            const std::size_t idx = std::size_t(key[10] - '0');
            const std::string_view field = std::string_view(key).substr(12);
            if (field == "on") { if (n != 0 && n != 1) return invalid(); if (idx < candidate.companions.size()) candidate.companions[idx].enabled = n != 0; }
            else if (field == "char") { if (n < 0 || n > 255) return invalid(); if (idx < candidate.companions.size()) candidate.companions[idx].character = n; }
            else if (field == "outfit") { if (n < 0 || n > 15) return invalid(); if (idx < candidate.companions.size()) candidate.companions[idx].outfit = n; }
            else if (field == "style") { if (n < 0 || n > 5) return invalid(); if (idx < candidate.companions.size()) candidate.companions[idx].style = 0; }
            else return invalid();
        }
        else if (key == "reduce_shake" || key == "reduce_flashing" || key == "reduce_motion") {
            if (n != 0 && n != 1) return invalid();
            if (key == "reduce_shake") candidate.reduce_shake = n != 0;
            if (key == "reduce_flashing") candidate.reduce_flashing = n != 0;
            if (key == "reduce_motion") candidate.reduce_motion = n != 0;
        }
        else if (key == "soundtrack") { if (n < 0 || n > 2) return invalid(); }   // retired preference
        else if (key == "dash_enabled") {
            // Accept the retired setting from existing player profiles.
            if (n != 0 && n != 1) return invalid();
        }
        else if (key == "extended_sound" || key == "audio_wide" || key == "audio_hifi" || key == "hires_audio" || key == "kill_tick" || key == "remaster_music") {
            if (n != 0 && n != 1) return invalid();
            if (key == "extended_sound") candidate.extended_sound = n != 0;
            if (key == "audio_wide") candidate.audio_wide = n != 0;
            if (key == "audio_hifi") candidate.audio_hifi = n != 0;
            if (key == "hires_audio") candidate.hires_audio = n != 0;
            if (key == "kill_tick") candidate.kill_tick = n != 0;
        }
        else if (key == "smooth_motion" || key == "unlocked_fps" || key == "fullscreen" || key == "exclusive_fullscreen" || key == "menu_3d" || key == "vsync" || key == "fps" || key == "muted" || key == "swap_pads") {
            if (n != 0 && n != 1) return invalid();
            // smooth_motion is retired; old values are accepted and ignored.
            if (key == "fullscreen") candidate.fullscreen = n != 0;
            if (key == "exclusive_fullscreen") candidate.exclusive_fullscreen = n != 0;
            if (key == "menu_3d") candidate.menu_3d = n != 0;
            if (key == "vsync") candidate.vsync = n != 0;
            if (key == "unlocked_fps") candidate.unlocked_fps = n != 0;
            if (key == "fps") candidate.show_fps = n != 0;
            if (key == "muted") candidate.muted = n != 0;
            if (key == "swap_pads") candidate.swap_pads = n != 0;
        } else return invalid();
    }
    auto has = [&](std::string_view key) { return seen.find(std::string(key)) != seen.end(); };
    const bool hasIntegratedSettings =
        has("room_cinema") && has("atmosphere") && has("sprite_rim") &&
        has("contact_shadows") && has("wet_materials") && has("heat_distortion") &&
        has("emissive_spill") && has("cinematic_grade") && has("combat_feedback") &&
        has("camera_shake") && has("zoom_punch") && has("hit_flash") &&
        has("edge_effects") && has("weapon_signatures") &&
        has("reduce_shake") && has("reduce_flashing") && has("reduce_motion");
    if (!version || (versionNumber >= 2 && !hasRoomCinema) ||
        (versionNumber >= 3 && !hasIntegratedSettings) || !valid(candidate)) {
        error = "PC settings version or range is invalid"; return SettingsLoad::Invalid;
    }
    if (versionNumber == 1 && !hasRoomCinema) candidate.room_cinema = 0;
    if (versionNumber < 4) {
        // Older files always stored the old frame-rate and run-ahead defaults,
        // so a stored 0 cannot be told apart from an untouched default. Start
        // those profiles on the new defaults; a later change is saved as 4.
        candidate.unlocked_fps = PcSettings{}.unlocked_fps;
        candidate.vsync = PcSettings{}.vsync;
        if (!candidate.run_ahead) candidate.run_ahead = 1;
    }
    // A file from before the visual options, saved with every effect on, turns the later effects on too.
    if (!hasVisualOptions && candidate.enhance && candidate.shockwaves && legacyOn.count("tracers") && candidate.brass && candidate.voxels && legacyOn.count("ray_tracing") && legacyOn.count("lighting") && candidate.particles && candidate.blood && candidate.smoke && candidate.fire && candidate.debris && legacyOn.count("room_lights") && candidate.muzzle_flash)
        candidate.persistent_gore = candidate.destruction = candidate.weapon_impacts = candidate.fluid_smoke = true;
    if (candidate.ultra_plus && !has("particle_budget")) candidate.particle_budget = 3;
    settings = candidate;
    return SettingsLoad::Loaded;
}

bool save_pc_settings(const std::filesystem::path& file, const PcSettings& settings, std::string& error) {
    error.clear();
    if (!valid(settings)) { error = "PC settings contain an invalid value"; return false; }
    std::ostringstream output;
    output << "version=4\nwindow_scale=" << settings.window_scale << "\nscaling=" << settings.scaling
           << "\nglow=" << settings.glow << "\nsharpen=" << settings.sharpen
           << "\nenhance=" << int(settings.enhance)
           << "\nparticles=" << int(settings.particles)
           << "\nblood=" << int(settings.blood)
           << "\ndebris=" << int(settings.debris)
           << "\nsmoke=" << int(settings.smoke)
           << "\nfire=" << int(settings.fire)
           << "\nhardware_rt=" << int(settings.hardware_rt)
           << "\nrt_bounce=" << settings.rt_bounce
           << "\nvol_light=" << settings.vol_light
           << "\nvoxels=" << int(settings.voxels)
           << "\nshockwaves=" << int(settings.shockwaves) << "\nbrass=" << int(settings.brass) << "\nmuzzle_flash=" << int(settings.muzzle_flash)
           << "\npersistent_gore=" << int(settings.persistent_gore)
           << "\nexplosive_debris=" << int(settings.explosive_debris)
           << "\ndestruction=" << int(settings.destruction)
           << "\nweapon_impacts=" << int(settings.weapon_impacts)
           << "\nfluid_smoke=" << int(settings.fluid_smoke)
           << "\natmosphere=" << settings.atmosphere
           << "\nsprite_rim=" << settings.sprite_rim
           << "\ncontact_shadows=" << settings.contact_shadows
           << "\nwet_materials=" << settings.wet_materials
           << "\nheat_distortion=" << settings.heat_distortion
           << "\nemissive_spill=" << settings.emissive_spill
           << "\ncinematic_grade=" << settings.cinematic_grade
           << "\nroom_cinema=" << settings.room_cinema
           << "\ncombat_feedback=" << settings.combat_feedback
           << "\ncamera_shake=" << settings.camera_shake
           << "\nzoom_punch=" << settings.zoom_punch
           << "\nhit_flash=" << settings.hit_flash
           << "\nedge_effects=" << settings.edge_effects
           << "\nweapon_signatures=" << settings.weapon_signatures
           << "\npost_prismatic_waves=" << int(settings.post_prismatic_waves)
           << "\npost_heat_haze=" << settings.post_heat_haze
           << "\npost_radial_blur=" << settings.post_radial_blur
           << "\npost_broadcast_glitch=" << settings.post_broadcast_glitch
           << "\npost_halation_grain=" << settings.post_halation_grain
           << "\nultra_plus=" << settings.ultra_plus
           << "\nparticle_budget=" << settings.particle_budget
           << "\npost_room_grade=" << settings.post_room_grade
           << "\nreduce_shake=" << int(settings.reduce_shake)
           << "\nreduce_flashing=" << int(settings.reduce_flashing)
           << "\nreduce_motion=" << int(settings.reduce_motion)
           << "\nfilter=" << settings.filter << "\nfullscreen=" << int(settings.fullscreen)
           << "\nexclusive_fullscreen=" << int(settings.exclusive_fullscreen)
           << "\nmenu_3d=" << int(settings.menu_3d)
           << "\nsmooth_motion=0\nrun_ahead=" << settings.run_ahead
           << "\nvsync=" << int(settings.vsync) << "\nunlocked_fps=" << int(settings.unlocked_fps) << "\nfps=" << int(settings.show_fps)
           << "\nvolume=" << settings.volume << "\nmuted=" << int(settings.muted)
           << "\nextended_sound=" << int(settings.extended_sound) << "\nreverb=" << settings.reverb
           << "\naudio_wide=" << int(settings.audio_wide) << "\naudio_hifi=" << int(settings.audio_hifi) << "\nhires_audio=" << int(settings.hires_audio) << "\nkill_tick=" << int(settings.kill_tick)
           << "\nweapon_variants=" << int(settings.weapon_variants)
           << "\nvariant_notify=" << int(settings.variant_notify)
           << "\nupdate_check=" << int(settings.update_check)
           << "\nscore_popups=" << int(settings.score_popups)
           << "\nroom_clear_show=" << int(settings.room_clear_show)
           << "\nprize_bursts=" << int(settings.prize_bursts)
           << "\ninstant_replay=" << int(settings.instant_replay)
           << "\nannouncer=" << settings.announcer
           << "\ndifficulty=" << settings.difficulty
           << "\nplayer_marker=" << settings.player_marker
           << "\npixel_rim_intensity=" << settings.pixel_rim_intensity
           << "\nitem_names=" << int(settings.item_names)
           << "\noutfit_p1=" << settings.outfit[0] << "\noutfit_p2=" << settings.outfit[1]
           << "\noutfit_p3=" << settings.outfit[2] << "\noutfit_p4=" << settings.outfit[3]
           << "\nbutton_prompts=" << settings.prompt_style
           << "\ncharacter_p1=" << settings.character[0] << "\ncharacter_p2=" << settings.character[1]
           << "\ncharacter_p3=" << settings.character[2] << "\ncharacter_p4=" << settings.character[3]
           << "\nswap_pads=" << int(settings.swap_pads)<< "\nname=" << settings.player_name << '\n';
    for (std::size_t i = 0; i < settings.companions.size(); ++i) {
        const auto& c = settings.companions[i];
        output << "companion_" << i << "_on=" << int(c.enabled) << '\n'
               << "companion_" << i << "_char=" << c.character << '\n'
               << "companion_" << i << "_outfit=" << c.outfit << '\n';
    }
    for (const auto& [cid, k] : settings.character_kills) {
        if (!k) continue;
        if (!valid_char_id(cid)) { error = "Invalid character ID in lifetime kills"; return false; }
        output << "char_kills." << cid << "=" << k << '\n';
    }
    const auto text = output.str();
    if (!output || text.size() > kMaxSettingsBytes) { error = "PC settings exceed the save limit"; return false; }
    auto temporary = file;
    temporary += ".tmp";
    std::ofstream stream(temporary, std::ios::binary | std::ios::trunc);
    if (!stream) { error = "PC settings could not be saved"; return false; }
    stream << text;
    stream.close();
    if (!stream) { error = "PC settings write failed"; return false; }
#ifdef _WIN32
    if (!MoveFileExW(temporary.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        error = "PC settings replacement failed"; return false;
    }
#else
    std::error_code ec;
    std::filesystem::rename(temporary, file, ec);
    if (ec) { error = "PC settings replacement failed: " + ec.message(); return false; }
#endif
    return true;
}

} // namespace stv::host
