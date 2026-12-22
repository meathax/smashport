#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include "stv/game/cosched.hpp"
#include "stv/gsp/rom_import.hpp"
#include "stv/host/aim_crosshair.hpp"
#include "stv/host/display_sync.hpp"
#include "stv/host/audio_fx.hpp"
#include "stv/host/bonus_skip.hpp"
#include "stv/host/drop_player.hpp"
#include "stv/host/recomp_achievements.hpp"
#include "stv/host/scale.hpp"
#include "stv/host/sdl_menu.hpp"
#include "stv/host/sdl_pads.hpp"
#include "stv/snd/audio.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <memory>
#include <random>

namespace {
using namespace stv::gsp;
namespace fs = std::filesystem;
constexpr int height = VIS_MAXY - VIS_MINY + 1;
constexpr int max_width = VIS_MAXX - VIS_MINX + 1 + 137;

static_assert(stv::host::sdl_scancode::kW == SDL_SCANCODE_W);
static_assert(stv::host::sdl_scancode::kS == SDL_SCANCODE_S);
static_assert(stv::host::sdl_scancode::kA == SDL_SCANCODE_A);
static_assert(stv::host::sdl_scancode::kD == SDL_SCANCODE_D);
static_assert(stv::host::sdl_scancode::kI == SDL_SCANCODE_I);
static_assert(stv::host::sdl_scancode::kK == SDL_SCANCODE_K);
static_assert(stv::host::sdl_scancode::kJ == SDL_SCANCODE_J);
static_assert(stv::host::sdl_scancode::kL == SDL_SCANCODE_L);
static_assert(stv::host::sdl_scancode::kUp == SDL_SCANCODE_UP);
static_assert(stv::host::sdl_scancode::kDown == SDL_SCANCODE_DOWN);
static_assert(stv::host::sdl_scancode::kLeft == SDL_SCANCODE_LEFT);
static_assert(stv::host::sdl_scancode::kRight == SDL_SCANCODE_RIGHT);
static_assert(stv::host::sdl_scancode::kKp8 == SDL_SCANCODE_KP_8);
static_assert(stv::host::sdl_scancode::kKp5 == SDL_SCANCODE_KP_5);
static_assert(stv::host::sdl_scancode::kKp4 == SDL_SCANCODE_KP_4);
static_assert(stv::host::sdl_scancode::kKp6 == SDL_SCANCODE_KP_6);
static_assert(stv::host::sdl_scancode::k5 == SDL_SCANCODE_5);
static_assert(stv::host::sdl_scancode::k6 == SDL_SCANCODE_6);
static_assert(stv::host::sdl_scancode::k1 == SDL_SCANCODE_1);
static_assert(stv::host::sdl_scancode::k2 == SDL_SCANCODE_2);
static_assert(stv::host::sdl_scancode::kEscape == SDL_SCANCODE_ESCAPE);
static_assert(stv::host::sdl_scancode::kF1 == SDL_SCANCODE_F1);
static_assert(stv::host::sdl_scancode::kF2 == SDL_SCANCODE_F2);
static_assert(stv::host::sdl_scancode::kF11 == SDL_SCANCODE_F11);
static_assert(stv::host::sdl_scancode::kCount == SDL_SCANCODE_COUNT);

struct Options {
    fs::path data, rom;
    bool wide = true;
    bool wide_set = false;
    bool portable = false;
    bool steam_deck = false;
    bool fullscreen = false;
    bool fullscreen_set = false;
    unsigned frames = 0;
    bool benchmark = false;
    bool swap_pads = false;
    bool swap_pads_set = false;
    int deadzone = 12000;
    bool deadzone_set = false;
};

bool parse(Options& options, int argc, char** argv) {
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--classic") { options.wide = false; options.wide_set = true; }
        else if (arg == "--widescreen") { options.wide = true; options.wide_set = true; }
        else if (arg == "--portable") options.portable = true;
        else if (arg == "--steamdeck") options.steam_deck = true;
        else if (arg == "--benchmark") options.benchmark = true;
        else if (arg == "--fullscreen") { options.fullscreen = true; options.fullscreen_set = true; }
        else if (arg == "--windowed") { options.fullscreen = false; options.fullscreen_set = true; }
        else if (arg == "--swap-pads") { options.swap_pads = true; options.swap_pads_set = true; }
        else if (arg.starts_with("--deadzone=")) {
            const auto value = arg.substr(11);
            int dz = 0;
            const auto result = std::from_chars(value.data(), value.data() + value.size(), dz);
            if (result.ec != std::errc{} || result.ptr != value.data() + value.size() || dz < 4000 || dz > 24000) return false;
            options.deadzone = dz;
            options.deadzone_set = true;
        }
        else if (arg.starts_with("--data=")) options.data = arg.substr(7);
        else if (arg.starts_with("--rom=")) options.rom = arg.substr(6);
        else if (arg.starts_with("--frames=")) {
            const auto value = arg.substr(9);
            const auto result = std::from_chars(value.data(), value.data() + value.size(), options.frames);
            if (result.ec != std::errc{} || result.ptr != value.data() + value.size() || !options.frames) return false;
        } else return false;
    }
    if (options.benchmark && !options.frames) return false;
    return !options.frames || !options.rom.empty();
}

bool select_rom(Options& options) {
    struct Selection {
        std::string path, error;
        std::atomic<bool> done = false;
    } selection;
    static constexpr SDL_DialogFileFilter filters[] = {{"Retail L8 ROM archive", "zip"}};
    SDL_ShowOpenFileDialog([](void* opaque, const char* const* files, int) {
        auto& result = *static_cast<Selection*>(opaque);
        if (!files) result.error = SDL_GetError();
        else if (*files) result.path = *files;
        result.done.store(true, std::memory_order_release);
    }, &selection, nullptr, filters, 1, nullptr, false);
    while (!selection.done.load(std::memory_order_acquire)) {
        SDL_PumpEvents();
        SDL_Delay(16);
    }
    if (!selection.error.empty()) throw std::runtime_error(selection.error);
    options.rom = selection.path;
    return !options.rom.empty();
}

std::string sdl_scancode_label(int sc) {
    const char* name = SDL_GetScancodeName(static_cast<SDL_Scancode>(sc));
    return (name && name[0]) ? std::string(name) : ("Key " + std::to_string(sc));
}

enum class StartContext { Other, Attract, Continue };

StartContext start_context(const Machine& m, int player) {
    const auto scene = game_scene_state(m);
    const auto lives = m.ram[((player ? 0x01086520u : 0x01086360u) - 0x01000000u) >> 4];
    if (scene == 0x30) return StartContext::Attract;
    if ((scene == 0x10 || scene == 0x18 || scene == 0x50) && lives == 0) return StartContext::Continue;
    return StartContext::Other;
}

struct Controls {
    stv::host::SdlKeyConfig config;
    stv::host::PadRouter router;
    stv::host::ConfirmStartRouter confirm_start;
    stv::host::BonusSkipRouter bonus_skip;
    std::array<bool, 4> firing{};   // pads 1-2: players 1-2; pads 3-4: Widescreen players 3-4
    bool keyboard_blocked = false;
    bool was_focused = true;
    bool was_paused = false;
    int test_frames = 0;

    bool load_config(const fs::path& file, const Options& options, bool steam_deck) {
        const bool loaded = config.load(file, steam_deck);
        if (options.deadzone_set) config.deadzone = options.deadzone;
        if (options.swap_pads_set) config.swap_pads = options.swap_pads;
        return loaded;
    }

    bool save_config(const fs::path& file) const {
        return config.save(file, sdl_scancode_label);
    }

    void suppress_keyboard() {
        keyboard_blocked = true;
        confirm_start.reset();
        bonus_skip.suppress_until_release();
    }

    void note_key_down(const Machine& m, SDL_Scancode sc, bool paused) {
        if (paused || !m.bonus_skip_enabled || !in_bonus_results_screen(m)) return;
        if (sc == SDL_SCANCODE_RETURN || sc == SDL_SCANCODE_KP_ENTER || sc == SDL_SCANCODE_SPACE)
            bonus_skip.note_key_press(-1);
        else if (int(sc) == config.keys[stv::host::SDL_ACT_START1]) bonus_skip.note_key_press(0);
        else if (int(sc) == config.keys[stv::host::SDL_ACT_START2]) bonus_skip.note_key_press(1);
    }

    template <typename MenuActionFn>
    void sample(Machine& m, const bool* keyboard, stv::host::SdlPads& pads,
                SDL_Window* window, stv::host::SdlMenu& menu,
                stv::host::SdlHostSettings& host_settings, bool wide,
                MenuActionFn&& on_menu_result) {
        using namespace stv::host;
        const bool focused = (SDL_GetWindowFlags(window) & SDL_WINDOW_INPUT_FOCUS) != 0;
        if (focused != was_focused) {
            was_focused = focused;
            suppress_keyboard();
            router.suppress_until_neutral();
        }
        bool paused = menu.open();
        if (paused != was_paused) {
            was_paused = paused;
            suppress_keyboard();
        }
        router.set_overlay(paused);
        pads.refresh();
        for (const auto& n : pads.take_notices()) {
            const int player = config.swap_pads && n.slot < 2 ? 1 - n.slot : n.slot;
            if (n.kind == PadNotice::Kind::Connected) {
                std::cerr << "Pad: Player " << (player + 1) << " connected"
                          << (n.name.empty() ? "" : ": " + n.name) << '\n';
            } else if (n.kind == PadNotice::Kind::Disconnected) {
                std::cerr << "Pad: Player " << (player + 1) << " disconnected\n";
                if (!menu.open() && player_active(m, player)) {
                    menu.show("PLAYER " + std::to_string(player + 1) + " PAD DISCONNECTED");
                    paused = true;
                    was_paused = true;
                    suppress_keyboard();
                    router.set_overlay(true);
                }
            } else if (n.kind == PadNotice::Kind::BatteryLow) {
                std::cerr << "Pad: Player " << (player + 1) << " battery low\n";
            }
        }
        const auto now = SDL_GetTicks();
        for (int slot = 0; slot < 2; ++slot) {
            auto pad = pads.read(slot);
            apply_analog_sticks(pad.state, pad.lx, pad.ly, pad.rx, pad.ry,
                                config.deadzone, wide, firing[std::size_t(slot)], kPixelAspect);
            const auto event = router.update(slot, pad.state, focused, now);
            if (menu.open()) {
                if (menu.capturing_pad()) {
                    if (event == PadEvent::Open) {
                        menu.cancel_capture();
                    } else if (const auto fresh = router.fresh(slot)) {
                        on_menu_result(menu.capture_pad_button(fresh, config));
                    }
                    continue;
                }
                if (event == PadEvent::Open) {
                    menu.hide();
                    was_paused = false;
                    suppress_keyboard();
                    router.set_overlay(false);
                } else if (event == PadEvent::Up) {
                    on_menu_result(menu.navigate(SdlMenuNav::Up, config, host_settings));
                } else if (event == PadEvent::Down) {
                    on_menu_result(menu.navigate(SdlMenuNav::Down, config, host_settings));
                } else if (event == PadEvent::Left) {
                    on_menu_result(menu.navigate(SdlMenuNav::Left, config, host_settings));
                } else if (event == PadEvent::Right) {
                    on_menu_result(menu.navigate(SdlMenuNav::Right, config, host_settings));
                } else if (event == PadEvent::Confirm) {
                    on_menu_result(menu.navigate(SdlMenuNav::Confirm, config, host_settings));
                } else if (event == PadEvent::Back) {
                    on_menu_result(menu.navigate(SdlMenuNav::Back, config, host_settings));
                } else if (event == PadEvent::Reset) {
                    on_menu_result(menu.navigate(SdlMenuNav::Reset, config, host_settings));
                }
                continue;
            }
            if (event == PadEvent::Open) {
                menu.show();
                paused = true;
                was_paused = true;
                suppress_keyboard();
                router.set_overlay(true);
                continue;
            }
            if (m.bonus_skip_enabled && in_bonus_results_screen(m) &&
                (router.fresh(slot) & PadA) != 0) {
                bonus_skip.note_key_press(config.swap_pads ? 1 - slot : slot);
            }
        }
        // Pads 3/4: the Widescreen players 3/4 (game controls only; never the menu).
        for (int slot = 2; slot < 4; ++slot) {
            auto pad = pads.read(slot);
            apply_analog_sticks(pad.state, pad.lx, pad.ly, pad.rx, pad.ry,
                                config.deadzone, wide, firing[std::size_t(slot)], kPixelAspect);
            router.update(slot, pad.state, focused, now);
        }
        if (menu.open()) {
            if (wide) stv::gsp::extra_players_apply_input(m, 0, 0);
            bonus_skip.clear_pending_keys();
            m.move_inputs = {};
            m.aim_inputs = {};
            m.ports[0] = 0xffff;
            m.ports[1] = 0xffff;
            return;
        }
        if (keyboard_blocked && focused) {
            bool held = keyboard[SDL_SCANCODE_F2] || keyboard[SDL_SCANCODE_9] ||
                        keyboard[SDL_SCANCODE_RETURN] || keyboard[SDL_SCANCODE_SPACE];
            for (int i = 0; i < SDL_ACTION_COUNT; ++i)
                held = held || keyboard[static_cast<SDL_Scancode>(config.keys[std::size_t(i)])];
            if (!held) keyboard_blocked = false;
        }
        const auto key = [&](SDL_Scancode code) { return focused && !keyboard_blocked && keyboard[code]; };
        const auto action_key = [&](int action) {
            return key(static_cast<SDL_Scancode>(config.keys[std::size_t(action)]));
        };
        const bool on_bonus = m.bonus_skip_enabled && in_bonus_results_screen(m);
        const u16 bonus_status = m.ram[(0x010ee600u - 0x01000000u) >> 4];
        std::array<bool, 2> bonus_slot_held{false, false};
        std::array<u32, 2> angles{};
        u16 in0 = 0, in1 = 0;
        for (int p = 0; p < 2; ++p) {
            u16 mv = 0, fr = 0;
            for (int b = 0; b < 4; ++b) {
                if (action_key(p * 8 + b)) mv |= u16(1 << b);
                if (action_key(p * 8 + 4 + b)) fr |= u16(1 << b);
            }
            auto state = router.game(config.swap_pads ? 1 - p : p);
            // A stick bound to actions gives up its built-in move/fire role.
            if (config.bindings.uses(p, PadLeftStick)) { state.move = 0; state.motion = 0; }
            if (config.bindings.uses(p, PadRightStick)) { state.fire = 0; state.aim = 0; }
            if (state.connected) {
                mv |= state.move;
                fr |= state.fire;
                for (int b = 0; b < 4; ++b) {
                    if (config.bindings.held(p * 8 + b, state)) mv |= u16(1 << b);
                    if (config.bindings.held(p * 8 + 4 + b, state)) fr |= u16(1 << b);
                }
                if (config.bindings.held(SDL_ACT_COIN1 + p, state)) in1 |= u16(1 << p);
            }
            if (wide && state.motion) {
                const int dx = static_cast<std::int8_t>(state.motion & 255);
                const int dy = static_cast<std::int8_t>(state.motion >> 8);
                mv = u16((dx < 0 ? 4 : dx > 0 ? 8 : 0) | (dy < 0 ? 1 : dy > 0 ? 2 : 0));
                angles[std::size_t(p)] = u32(state.motion) << 16;
            }
            if (wide && state.aim) {
                fr = state.fire;
                angles[std::size_t(p)] |= u32(state.aim << 10);
            }
            mv = arcade_contacts(mv);
            fr = arcade_contacts(fr);
            const auto context = start_context(m, p);
            const bool start_key = action_key(SDL_ACT_START1 + p);
            const bool confirm = start_key || (state.connected && (state.buttons & PadA));
            const bool attract_fire = context == StartContext::Attract && wide && fr != 0;
            const bool fresh_confirm = confirm_start.update(p, confirm || attract_fire, context != StartContext::Other);
            const bool mapped_start = start_key || config.bindings.held(SDL_ACT_START1 + p, state);
            const bool active_on_bonus = on_bonus && ((bonus_status & (1u << p)) != 0);
            if (active_on_bonus) {
                bonus_slot_held[std::size_t(p)] = confirm || mapped_start;
            } else if (fresh_confirm || (context != StartContext::Continue && mapped_start)) {
                in1 |= p ? 0x20 : 4;
            }
            in0 |= u16((mv | (fr << 4)) << (8 * p));
        }
        const auto skip_res = bonus_skip.step(on_bonus, bonus_status, false, false, bonus_slot_held,
                                              key(SDL_SCANCODE_RETURN) || key(SDL_SCANCODE_KP_ENTER) || key(SDL_SCANCODE_SPACE));
        if (skip_res.in1_mask) in1 |= skip_res.in1_mask;
        if (action_key(SDL_ACT_COIN1)) in1 |= 0x0001;
        if (action_key(SDL_ACT_COIN2)) in1 |= 0x0002;
        if (key(SDL_SCANCODE_F2) || test_frames > 0) {
            in1 |= 0x0010;
            if (test_frames > 0) --test_frames;
        }
        if (key(SDL_SCANCODE_9)) in1 |= 0x0040;
        if (wide) {
            // Players 3/4 (src/gsp/extra_players.cpp): BACK coins into the shared credits, START or
            // A joins as the contestant in a distinct style.
            u32 extra[2]{};
            for (int k = 0; k < 2; ++k) {
                const auto st = router.game(2 + k);
                if (!st.connected) continue;
                u32 mv = u32(st.move) | (st.buttons & 15u), v = 0;
                if (st.motion) {
                    const int dx = static_cast<std::int8_t>(st.motion & 255), dy = static_cast<std::int8_t>(st.motion >> 8);
                    mv = u32((dx < 0 ? 4 : dx > 0 ? 8 : 0) | (dy < 0 ? 1 : dy > 0 ? 2 : 0));
                    v |= u32(st.motion) << 16;
                }
                if (st.aim) v |= u32(st.aim) << 10;
                v |= u32(arcade_contacts(u16(mv))) | (u32(arcade_contacts(u16(st.fire))) << 4);
                if (st.buttons & PadBack) v |= stv::gsp::kXpCoin;
                if (st.buttons & (PadStart | PadA)) v |= stv::gsp::kXpStart;
                if ((v & stv::gsp::kXpStart) && !m.xplayers.p[k].joined) v = stv::gsp::xp_join_input(v, 0, 2 + k);
                extra[k] = v;
            }
            if (extra[0] & stv::gsp::kXpCoin) in1 |= 0x0001;
            if (extra[1] & stv::gsp::kXpCoin) in1 |= 0x0002;
            stv::gsp::extra_players_apply_input(m, extra[0], extra[1]);
        }
        m.move_inputs = {u16(angles[0] >> 16), u16(angles[1] >> 16)};
        m.aim_inputs = wide
            ? std::array<u16, 2>{u16(angles[0] | (in0 & 0xf0)), u16(angles[1] | ((in0 >> 8) & 0xf0))}
            : std::array<u16, 2>{};
        m.ports[0] = u16(~in0);
        m.ports[1] = u16(~in1);
    }
};

void save_cmos_file(const fs::path& path, const std::vector<u16>& cmos) {
    auto temporary = path;
    temporary += ".tmp";
    std::ofstream file(temporary, std::ios::binary | std::ios::trunc);
    file.write(reinterpret_cast<const char*>(cmos.data()), cmos.size() * sizeof(u16));
    file.close();
    if (!file) throw std::runtime_error("Could not save the arcade CMOS");
    fs::rename(temporary, path);
}

int play(Options options) {
    using namespace stv;
    {
        const char* base = SDL_GetBasePath();
        const fs::path exe_dir = (base && base[0]) ? fs::path(base) : fs::path{};
        std::unique_ptr<char, decltype(&SDL_free)> pref(SDL_GetPrefPath(nullptr, "SmashTV"), SDL_free);
        const fs::path fallback_pref = pref ? fs::path(pref.get()) : fs::path{};
        options.data = host::resolve_linux_data_dir(
            options.data, options.portable, exe_dir,
            std::getenv("RECOMPLAUNCHER_DATA"),
            std::getenv("XDG_DATA_HOME"),
            std::getenv("HOME"),
            fallback_pref);
        if (options.data.empty()) throw std::runtime_error("Could not determine the SmashTV data folder");
    }
    fs::create_directories(options.data);
    const auto keys_file = options.data / "keys.cfg";
    const auto settings_file = options.data / "sdl-settings.cfg";

    const bool steam_deck = options.steam_deck || host::detect_steam_deck();
    const auto* mode = std::getenv("RECOMPLAUNCHER_MODE");
    const bool bigpicture = mode && std::string_view(mode) == "bigpicture";

    const bool gamescope = host::detect_gamescope();
    host::SdlHostSettings host_settings = host::SdlHostSettings::first_run_defaults(steam_deck, bigpicture, gamescope);
    const bool had_settings = host_settings.load(settings_file);
    if (had_settings && host_settings.upgrade_defaults(steam_deck, gamescope) && !options.frames)
        host_settings.save(settings_file);
    if (options.benchmark) host_settings.vsync = false;
    if (options.wide_set) host_settings.wide = options.wide;
    if (options.fullscreen_set) host_settings.fullscreen = options.fullscreen;
    else if (bigpicture) host_settings.fullscreen = true;
    if (!options.frames && !had_settings) host_settings.save(settings_file);

    const auto cmos_path_for = [&](bool wide) {
        return options.data / (wide ? "cmos-l8-16x9.bin" : "cmos-l8.bin");
    };

    const auto import = options.data / ("import-" + std::to_string(std::random_device{}()));
    if (!fs::create_directory(import)) throw std::runtime_error("Cannot create an import directory");
    struct RemoveImport {
        fs::path directory;
        ~RemoveImport() {
            std::error_code ignored;
            fs::remove(directory / "chips.bin", ignored);
            fs::remove(directory, ignored);
        }
    } remove_import{import};
    std::string error;
    const auto chips_path = import / "chips.bin";
    if (!import_rom_set(options.rom, chips_path, error)) throw std::runtime_error(error);

    Machine m;
    snd::Board sound;
    snd::Mixer mixer(48000);
    host::AudioFx audio_fx;
    audio_fx.configure(48000, host_settings.audio_fx());
    bool frame_done = false;
    std::vector<float> pcm;
    std::vector<float> stereo_pcm;
    std::unique_ptr<game::CoScheduler> scheduler;
    std::array<host::crosshair::Tracker, 2> crosshairs{};
    std::vector<host::crosshair::Pixel> crosshair_pixels;
    host::RecompAchievements achievements;
    achievements.start(options.frames != 0, options.data / "achievements.txt");

    std::vector<u16> cmos_on_disk;
    auto init_machine = [&](bool wide) {
        m = Machine{};
        if (!load_imported_roms(m, chips_path, error)) throw std::runtime_error(error);
        m.enhanced = wide;
        m.bonus_skip_enabled = wide && host_settings.bonus_skip;
        if (wide) {
            m.variant_mode = host_settings.weapon_variants ? stv::gsp::kWidescreenVariantMode : 0;
            m.set_wide(1024, 137);
            if (!apply_enhanced(m, 137)) throw std::runtime_error("The enhanced table does not match retail L8");
        }
        m.reset();
        // The indexed frame also needs the scanned sprite depths for turret occlusion.
        if (wide) m.enable_sprite_coverage();
        if (!options.frames) {
            std::ifstream file(cmos_path_for(wide), std::ios::binary);
            std::vector<u16> saved(m.cmos.size());
            if (file.read(reinterpret_cast<char*>(saved.data()), saved.size() * sizeof(u16))) m.cmos = std::move(saved);
        }
        cmos_on_disk = m.cmos;
        if (!sound.load_roms(m.snd_u4, m.snd_u19, m.snd_u20, error)) throw std::runtime_error(error);
        mixer = snd::Mixer(48000);   // its clock restarts with the board's; an old one stays silent until caught up
        sound.mixer = &mixer;
        sound.power_on();
        audio_fx.reset();
        pcm.clear();
        stereo_pcm.clear();
        crosshairs[0].reset();
        crosshairs[1].reset();
        scheduler = std::make_unique<game::CoScheduler>(m, sound);
        scheduler->on_base = [&](const snd::Atto& time) {
            sound.ym_update(time);
            mixer.render_until(time, pcm);
        };
        m.on_sound_write = [&](u32 address, u16 data) {
            if (address >= 0x01e00000u && address < 0x01e00020u) scheduler->main_sound_write(data);
        };
        m.on_vblank = [&] { frame_done = true; scheduler->request_stop(); };
        m.on_object = [&](ObjectEvent event, u32 node, u32 partner) { achievements.object(m, event, node, partner); };
        m.on_variant_pickup = [&](int player, std::uint16_t id) { achievements.pickup(m, player, id); };
        scheduler->start(m.reset_vector());
    };

    // High scores and operator settings reach the disk while playing, not only on a clean exit.
    auto autosave_cmos = [&] {
        if (options.frames || m.cmos == cmos_on_disk) return;
        try {
            save_cmos_file(cmos_path_for(m.enhanced), m.cmos);
            cmos_on_disk = m.cmos;
        } catch (const std::exception& e) {   // a full disk must not end the game; tried again later
            std::cerr << e.what() << '\n';
        }
    };

    init_machine(host_settings.wide);

    const int init_w = host::SdlHostSettings::default_window_width(steam_deck);
    const int init_h = host::SdlHostSettings::default_window_height(steam_deck);
    SDL_Window* window = nullptr;
    SDL_Renderer* renderer = nullptr;
    if (!SDL_CreateWindowAndRenderer("Smash T.V.", init_w, init_h,
                                     SDL_WINDOW_RESIZABLE | (host_settings.fullscreen ? SDL_WINDOW_FULLSCREEN : 0),
                                     &window, &renderer)) throw std::runtime_error(SDL_GetError());
    std::unique_ptr<SDL_Window, decltype(&SDL_DestroyWindow)> window_owner(window, SDL_DestroyWindow);
    std::unique_ptr<SDL_Renderer, decltype(&SDL_DestroyRenderer)> renderer_owner(renderer, SDL_DestroyRenderer);
    SDL_SetRenderVSync(renderer, host_settings.vsync ? 1 : 0);
    std::unique_ptr<SDL_Texture, decltype(&SDL_DestroyTexture)> texture(
        SDL_CreateTexture(renderer, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_STREAMING, max_width, height),
        SDL_DestroyTexture);
    if (!texture || !SDL_SetTextureScaleMode(texture.get(),
            host_settings.filter == 1 ? SDL_SCALEMODE_LINEAR : SDL_SCALEMODE_NEAREST))
        throw std::runtime_error(SDL_GetError());
    // Sharp filter: whole-number nearest prescale into this target, then one
    // linear resample to the window. Crisp pixels at any (non-integer) size.
    std::unique_ptr<SDL_Texture, decltype(&SDL_DestroyTexture)> sharp(nullptr, SDL_DestroyTexture);
    int sharp_kx = 0, sharp_ky = 0;
    // Display lock state (display_sync.hpp).
    host::DisplayLock lock{};
    bool lock_failed = false, lock_force = true, vsync_on = host_settings.vsync;
    double lock_period_ns = 0.0;
    Uint64 lock_poll = 0, lock_last = 0;
    int lock_count = 0, lock_good = 0;
    SDL_AudioSpec spec{SDL_AUDIO_F32, 2, 48000};
    std::unique_ptr<SDL_AudioStream, decltype(&SDL_DestroyAudioStream)> audio(
        SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr),
        SDL_DestroyAudioStream);
    if (audio) SDL_ResumeAudioStreamDevice(audio.get());

    host::SdlPads pads;
    Controls controls;
    const bool had_keys = controls.load_config(keys_file, options, steam_deck);
    if (!had_keys) controls.save_config(keys_file);

    host::SdlMenu menu(steam_deck);
    std::vector<u32> upload_fallback;
    int last_width = host_settings.wide ? max_width : VIS_MAXX - VIS_MINX + 1;
    bool quit = false;
    bool previous_paused = false;

    double fps_display = 54.7;
    unsigned fps_frames = 0;
    auto fps_window_start = SDL_GetTicksNS();

    auto apply_video = [&] {
        if (bool(SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN) != host_settings.fullscreen)
            SDL_SetWindowFullscreen(window, host_settings.fullscreen);
        if (host_settings.filter < 2) sharp.reset();
        SDL_SetTextureScaleMode(texture.get(),
            host_settings.filter == 1 ? SDL_SCALEMODE_LINEAR : SDL_SCALEMODE_NEAREST);
        lock_failed = false;
        lock_force = true;   // VSync and the display lock are applied by refresh_lock
    };

    auto apply_audio = [&] {
        audio_fx.configure(48000, host_settings.audio_fx());
    };

    auto apply_game = [&] {
        m.bonus_skip_enabled = m.enhanced && host_settings.bonus_skip;
        m.variant_mode = (m.enhanced && host_settings.weapon_variants) ? stv::gsp::kWidescreenVariantMode : 0;
    };

    auto handle_menu_result = [&](const host::SdlMenuResult& res) {
        if (res.keys_changed) {
            if (!controls.save_config(keys_file)) menu.set_status("ERROR SAVING keys.cfg");
        }
        if (res.video_changed) apply_video();
        if (res.audio_changed) apply_audio();
        if (res.game_changed) apply_game();
        if (res.mode_changed) {
            autosave_cmos();
            if (audio) SDL_ClearAudioStream(audio.get());
            init_machine(host_settings.wide);
            last_width = host_settings.wide ? max_width : VIS_MAXX - VIS_MINX + 1;
        }
        if (res.settings_changed) {
            if (!host_settings.save(settings_file)) menu.set_status("ERROR SAVING sdl-settings.cfg");
        }
        if (res.command == host::SdlMenuCommand::OperatorMenu) {
            controls.test_frames = 30;
        } else if (res.command == host::SdlMenuCommand::RestartGame) {
            const auto saved_cmos = m.cmos;
            m.reset();
            m.cmos = saved_cmos;
            apply_game();
            mixer = snd::Mixer(48000);
            sound.power_on();
            audio_fx.reset();
            pcm.clear();
            stereo_pcm.clear();
            crosshairs[0].reset();
            crosshairs[1].reset();
            if (audio) SDL_ClearAudioStream(audio.get());
            scheduler->start(m.reset_vector());
        } else if (res.command == host::SdlMenuCommand::Quit) {
            quit = true;
        }
    };

    unsigned frames = 0;
    const char* driver = SDL_GetRendererName(renderer);
    const bool software = driver && std::string_view(driver) == "software";
    bool sharp_ready = false;
    auto present_frame = [&](int width, bool repeat = false) {
        int w = 0, h = 0;
        if (!SDL_GetRenderOutputSize(renderer, &w, &h) || w <= 0 || h <= 0) return;
        const auto scaled = host::compute_scale(w, h, width, height, host_settings.scale_mode());
        const SDL_FRect source{0.0f, 0.0f, float(width), float(height)};
        const SDL_FRect dest{std::floor((w - scaled.w) * 0.5f), std::floor((h - scaled.h) * 0.5f),
                             float(scaled.w), float(scaled.h)};
        bool drawn = false;
        // An exact whole-number size is already crisp with nearest sampling.
        const int kx = host_settings.prescale(scaled.w, width, software);
        const int ky = host_settings.prescale(scaled.h, height, software);
        if (!repeat) sharp_ready = false;
        if ((kx > 1 || ky > 1) && (scaled.w % width != 0 || scaled.h % height != 0)) {
            if (!sharp || kx != sharp_kx || ky != sharp_ky) {
                sharp_ready = false;
                sharp.reset(SDL_CreateTexture(renderer, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_TARGET,
                                              max_width * kx, height * ky));
                if (sharp) SDL_SetTextureScaleMode(sharp.get(), SDL_SCALEMODE_LINEAR);
                sharp_kx = kx;
                sharp_ky = ky;
            }
            const SDL_FRect big{0.0f, 0.0f, float(width * kx), float(height * ky)};
            if (!sharp_ready && sharp && SDL_SetRenderTarget(renderer, sharp.get())) {
                sharp_ready = SDL_RenderTexture(renderer, texture.get(), &source, &big);
                if (!SDL_SetRenderTarget(renderer, nullptr)) throw std::runtime_error(SDL_GetError());
            }
        }
        // Both source formats are opaque. Only clear if the presentation
        // leaves bars around the image.
        if (scaled.w != w || scaled.h != h) {
            SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
            SDL_RenderClear(renderer);
        }
        if (sharp_ready && sharp && (scaled.w % width || scaled.h % height)) {
            const SDL_FRect big{0.0f, 0.0f, float(width * sharp_kx), float(height * sharp_ky)};
            drawn = SDL_RenderTexture(renderer, sharp.get(), &big, &dest);
        }
        if (!drawn) SDL_RenderTexture(renderer, texture.get(), &source, &dest);
        if (host_settings.scanlines > 0) {
            host::sdl_render_scanlines(renderer, dest, host_settings.scanlines);
        }
        if (host_settings.show_fps && !menu.open()) {
            host::sdl_render_fps(renderer, w, fps_display);
        }
        if (menu.open()) {
            host::sdl_render_menu(renderer, w, h, menu, controls.config, host_settings, options.data);
        }
        SDL_RenderPresent(renderer);
    };

    auto deadline = SDL_GetTicksNS();
    Uint64 bench_game = 0, bench_audio = 0, bench_video = 0;
    const double game_hz = 1e12 / double(PS_PER_FRAME);
    auto refresh_lock = [&](bool force) {
        const auto now = SDL_GetTicksNS();
        if (!force && now < lock_poll) return;
        lock_poll = now + 2000000000ULL;   // the Deck refresh slider sends no reliable event
        host::DisplayLock next{};
        if (host_settings.display_sync && !lock_failed && !options.benchmark) {
            if (const auto* mode = SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(window))) {
                double hz = mode->refresh_rate_numerator > 0 && mode->refresh_rate_denominator > 0
                    ? double(mode->refresh_rate_numerator) / double(mode->refresh_rate_denominator)
                    : double(mode->refresh_rate);
                // Diagnostic override of the reported rate (tests the lock and its fallback).
                if (const char* forced = std::getenv("STV_DISPLAY_HZ")) hz = std::atof(forced);
                next = host::plan_display_lock(hz, game_hz);
                if (next.repeats) lock_period_ns = 1e9 * double(next.repeats) / hz;
            }
        }
        const bool want_vsync = host_settings.vsync || next.repeats > 0;
        if (force || want_vsync != vsync_on) {
            const bool ok = SDL_SetRenderVSync(renderer, want_vsync ? 1 : 0);
            if (!ok && want_vsync) next = {};
            vsync_on = ok && want_vsync;
        }
        if (next.repeats != lock.repeats) {
            lock_last = 0;
            lock_count = lock_good = 0;
            deadline = now;
            std::cerr << "Display sync: " << (next.repeats ? "locked" : "timer") << '\n';
        }
        lock = next;
    };
    const auto bench_start = SDL_GetTicksNS();
    while (!quit && (!options.frames || frames < options.frames)) {
        // A minimized window presents nothing, so no VSync paces it: the timer does.
        const bool hidden = !options.frames && (SDL_GetWindowFlags(window) & SDL_WINDOW_MINIMIZED);
        // Wait before polling so the simulation sees the latest controller state.
        if (!menu.open()) {
            refresh_lock(lock_force);
            lock_force = false;
            if (lock.repeats && !hidden) {
                // The display's VSync paces the game. The floor only matters when
                // VSync does not block; the check below then returns to the timer.
                const auto floor_at = lock_last + Uint64(lock_period_ns * 0.90);
                if (const auto now = SDL_GetTicksNS(); lock_last && now < floor_at) SDL_DelayPrecise(floor_at - now);
            } else if (const auto now = SDL_GetTicksNS(); now < deadline && !options.benchmark) {
                // Precise wait: an early or late wake shows as judder at 54.7 Hz.
                SDL_DelayPrecise(deadline - now);
            }
        }
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            if (event.type == SDL_EVENT_QUIT) { quit = true; continue; }
            if (event.type == SDL_EVENT_JOYSTICK_ADDED || event.type == SDL_EVENT_GAMEPAD_ADDED) pads.rescan();
            if (event.type == SDL_EVENT_WINDOW_DISPLAY_CHANGED ||
                event.type == SDL_EVENT_DISPLAY_CURRENT_MODE_CHANGED) { lock_failed = false; lock_force = true; }
            if (event.type != SDL_EVENT_KEY_DOWN || event.key.repeat) continue;
            const auto sc = event.key.scancode;
            if (sc == SDL_SCANCODE_F11 ||
                ((event.key.mod & SDL_KMOD_ALT) &&
                 (sc == SDL_SCANCODE_RETURN || sc == SDL_SCANCODE_KP_ENTER))) {
                host_settings.fullscreen = !host_settings.fullscreen;
                apply_video();
                if (!options.frames) host_settings.save(settings_file);
                continue;
            }
            if (menu.open()) {
                if (menu.capturing_key()) {
                    handle_menu_result(menu.capture_keyboard(int(sc), controls.config));
                } else if (sc == SDL_SCANCODE_UP || sc == SDL_SCANCODE_W) {
                    handle_menu_result(menu.navigate(host::SdlMenuNav::Up, controls.config, host_settings));
                } else if (sc == SDL_SCANCODE_DOWN || sc == SDL_SCANCODE_S) {
                    handle_menu_result(menu.navigate(host::SdlMenuNav::Down, controls.config, host_settings));
                } else if (sc == SDL_SCANCODE_LEFT || sc == SDL_SCANCODE_A) {
                    handle_menu_result(menu.navigate(host::SdlMenuNav::Left, controls.config, host_settings));
                } else if (sc == SDL_SCANCODE_RIGHT || sc == SDL_SCANCODE_D) {
                    handle_menu_result(menu.navigate(host::SdlMenuNav::Right, controls.config, host_settings));
                } else if (sc == SDL_SCANCODE_RETURN || sc == SDL_SCANCODE_KP_ENTER || sc == SDL_SCANCODE_SPACE) {
                    handle_menu_result(menu.navigate(host::SdlMenuNav::Confirm, controls.config, host_settings));
                } else if (sc == SDL_SCANCODE_ESCAPE || sc == SDL_SCANCODE_BACKSPACE ||
                           sc == SDL_SCANCODE_F1 || sc == SDL_SCANCODE_P) {
                    handle_menu_result(menu.navigate(host::SdlMenuNav::Back, controls.config, host_settings));
                } else if (sc == SDL_SCANCODE_R) {
                    handle_menu_result(menu.navigate(host::SdlMenuNav::Reset, controls.config, host_settings));
                }
                continue;
            }
            if (sc == SDL_SCANCODE_ESCAPE || sc == SDL_SCANCODE_F1 || sc == SDL_SCANCODE_P) {
                menu.show();
                if (audio) SDL_ClearAudioStream(audio.get());
            } else {
                controls.note_key_down(m, sc, false);
            }
        }
        controls.sample(m, SDL_GetKeyboardState(nullptr), pads, window, menu, host_settings, m.enhanced, handle_menu_result);
        const bool paused = menu.open();
        if (paused != previous_paused) {
            if (paused && audio) SDL_ClearAudioStream(audio.get());
            SDL_SetWindowTitle(window, paused ? "Smash T.V. | Menu (Esc/B back)" : "Smash T.V.");
            previous_paused = paused;
        }
        if (quit) break;
        if (paused) {
            present_frame(last_width);
            deadline = SDL_GetTicksNS();
            fps_window_start = deadline;
            fps_frames = 0;
            SDL_Delay(16);
            continue;
        }
        const auto frame_now = SDL_GetTicksNS();
        if (hidden) { lock_last = 0; lock_count = lock_good = 0; }
        if (lock.repeats && !hidden) {
            if (lock_last) {
                const double dt = double(frame_now - lock_last);
                if (std::fabs(dt - lock_period_ns) < lock_period_ns * 0.06) ++lock_good;
                if (++lock_count == 120) {
                    // Fewer than half the frames on the display cadence: the mode
                    // report was wrong or something else limits the rate.
                    if (lock_good < 60) { lock_failed = true; lock_force = true; }
                    lock_count = lock_good = 0;
                }
            }
            lock_last = frame_now;
            deadline = frame_now;
        } else {
            deadline = std::max(deadline + PS_PER_FRAME / 1000, frame_now);
        }
        ++fps_frames;
        if (frame_now >= fps_window_start + 500000000ULL) {
            fps_display = double(fps_frames) * 1e9 / double(frame_now - fps_window_start);
            fps_window_start = frame_now;
            fps_frames = 0;
        }

        frame_done = false;
        scheduler->resume();
        if (!frame_done || m.stop || !sound.fault.empty())
            throw std::runtime_error("The translated game stopped: " + sound.fault);
        ++frames;
        if (frames % (55u * 60u) == 0) autosave_cmos();
        const auto bench_t1 = SDL_GetTicksNS();
        bench_game += bench_t1 - frame_now;
        achievements.frame(m, false);
        static constexpr int kAudioBytesPerSecond = 48000 * 2 * int(sizeof(float));
        static constexpr double kAudioCushionSeconds = 0.030;
        const int audio_queued = audio ? SDL_GetAudioStreamQueued(audio.get()) : 0;
        if (audio && !pcm.empty() && audio_queued < kAudioBytesPerSecond / 5) {
            if (audio_queued <= 0) {
                // Empty (start, menu, underrun): lay down the cushion the rate control then holds.
                static const std::array<float, 48000 * 2 * 30 / 1000> silence{};
                SDL_PutAudioStreamData(audio.get(), silence.data(), int(sizeof silence));
            }
            const std::size_t n = pcm.size();
            stereo_pcm.resize(n * 2);
            for (std::size_t i = 0; i < n; ++i) {
                stereo_pcm[i * 2] = pcm[i];
                stereo_pcm[i * 2 + 1] = pcm[i];
            }
            if (host_settings.audio_fx().any()) {
                audio_fx.process(stereo_pcm.data(), n);
            }
            const float gain = host_settings.audio_gain();
            if (gain <= 0.0f) {
                std::fill(stereo_pcm.begin(), stereo_pcm.end(), 0.0f);
            } else if (gain < 0.999f) {
                for (float& s : stereo_pcm) s *= gain;
            }
            SDL_PutAudioStreamData(audio.get(), stereo_pcm.data(), static_cast<int>(stereo_pcm.size() * sizeof(float)));
            SDL_SetAudioStreamFrequencyRatio(audio.get(), host::audio_rate_ratio(
                lock.repeats && !hidden ? lock.speed : 1.0, double(audio_queued) / double(kAudioBytesPerSecond), kAudioCushionSeconds));
        }
        pcm.clear();
        const auto bench_t2 = SDL_GetTicksNS();
        bench_audio += bench_t2 - bench_t1;
        const int width = enhanced_scene(m) ? max_width : VIS_MAXX - VIS_MINX + 1;
        last_width = width;
        // A minimized window shows nothing: keep the game and audio running, skip the drawing.
        if (!options.frames && (SDL_GetWindowFlags(window) & SDL_WINDOW_MINIMIZED)) continue;
        // Write the whole visible rectangle, including the crosshair, directly
        // into the streaming texture. SDL can pad rows independently of width.
        const SDL_Rect updated{0, 0, width, height};
        void* mapped = nullptr;
        int pitch = 0;
        const bool locked = SDL_LockTexture(texture.get(), &updated, &mapped, &pitch);
        if (!locked) {
            upload_fallback.resize(max_width * height);
            mapped = upload_fallback.data();
            pitch = max_width * sizeof(u32);
        }
        const auto pixel_row = [&](int y) {
            return reinterpret_cast<u32*>(static_cast<unsigned char*>(mapped) + std::size_t(y) * pitch);
        };
        {
            const auto* pens = m.pens.data();
            for (int y = 0; y < height; ++y) {
                const auto* src = &m.frame[std::size_t((y + VIS_MINY) * m.vram_w + VIS_MINX)];
                u32* dst = pixel_row(y);
                for (int x = 0; x < width; ++x) dst[x] = pens[src[x] & 0xfff];
            }
        }

        // Presentation-only Widescreen aim crosshair overlay (never touches machine state).
        const auto ch_style = host_settings.crosshair_style();
        if (m.enhanced && ch_style != host::crosshair::Style::Off && enhanced_scene(m) && m.ram.size() > 0x29u) {
            const int cam_x = int(std::int16_t(m.ram[(0x01000280u - 0x01000000u) >> 4]));
            const int cam_y = int(std::int16_t(m.ram[(0x01000290u - 0x01000000u) >> 4]));
            for (int p = 0; p < 2; ++p) {
                const auto pivot = host::crosshair::torso_pivot(m.ram, p, cam_x, cam_y);
                if (!pivot.valid) { crosshairs[std::size_t(p)].reset(); continue; }
                double angle = 0.0;
                const bool aiming = host::crosshair::aim_angle(m.aim_inputs[std::size_t(p)], angle);
                crosshairs[std::size_t(p)].step(aiming, angle, false);
                if (!crosshairs[std::size_t(p)].aiming) continue;
                crosshairs[std::size_t(p)].place(host::crosshair::kRadius);
                crosshair_pixels.clear();
                host::crosshair::rasterise(ch_style, p,
                    pivot.x + crosshairs[std::size_t(p)].ox,
                    pivot.y + crosshairs[std::size_t(p)].oy,
                    false, crosshairs[std::size_t(p)].flash > 0, crosshair_pixels);
                for (const auto& px : crosshair_pixels) {
                    const int gx = px.x - VIS_MINX;
                    const int gy = px.y - VIS_MINY;
                    if (gx >= 0 && gx < width && gy >= 0 && gy < height) {
                        pixel_row(gy)[gx] = px.rgb;
                    }
                }
            }
        }

        if (locked) SDL_UnlockTexture(texture.get());
        else if (!SDL_UpdateTexture(texture.get(), &updated, mapped, pitch)) throw std::runtime_error(SDL_GetError());
        present_frame(width);
        for (int extra = 1; extra < lock.repeats; ++extra) present_frame(width, true);
        bench_video += SDL_GetTicksNS() - bench_t2;
    }
    if (options.benchmark && frames) {
        const double total = double(SDL_GetTicksNS() - bench_start) / 1e6 / frames;
        std::printf("Benchmark ms/frame: total %.3f game+sound %.3f audio-out %.3f video %.3f (budget %.3f)\n",
                    total, double(bench_game) / 1e6 / frames, double(bench_audio) / 1e6 / frames,
                    double(bench_video) / 1e6 / frames, double(PS_PER_FRAME) / 1e9);
    }
    if (!options.frames) {
        save_cmos_file(cmos_path_for(m.enhanced), m.cmos);
    } else {
        std::cout << "Native SDL frames: " << frames << '\n';
        if (frames != options.frames) return 1;
    }
    return 0;
}
}

int main(int argc, char** argv) {
    Options options;
    if (!parse(options, argc, argv)) {
        std::cerr << "Usage: SmashTV --rom=<retail L8 ZIP> [--data=<path>] [--portable] [--steamdeck] [--classic|--widescreen] [--fullscreen|--windowed] [--swap-pads] [--deadzone=4000..24000] [--frames=N [--benchmark]]\n";
        return 64;
    }
    SDL_SetAppMetadata("Smash T.V.", nullptr, "org.smashport.player");
    if (!SDL_Init(SDL_INIT_VIDEO)) { std::cerr << SDL_GetError() << '\n'; return 1; }
    SDL_InitSubSystem(SDL_INIT_AUDIO);
    int result = 1;
    try { result = (!options.rom.empty() || select_rom(options)) ? play(std::move(options)) : 0; }
    catch (const std::exception& error) { std::cerr << error.what() << '\n'; }
    SDL_Quit();
    return result;
}
