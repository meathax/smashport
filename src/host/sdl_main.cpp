#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include "stv/game/cosched.hpp"
#include "stv/gsp/rom_import.hpp"
#include "stv/host/bonus_skip.hpp"
#include "stv/host/drop_player.hpp"
#include "stv/host/recomp_achievements.hpp"
#include "stv/host/scale.hpp"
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

struct Options {
    fs::path data, rom;
    bool wide = true;
    unsigned frames = 0;
    bool swap_pads = false;
    bool swap_pads_set = false;
    int deadzone = 12000;
    bool deadzone_set = false;
};

bool parse(Options& options, int argc, char** argv) {
    if (const auto* data = std::getenv("RECOMPLAUNCHER_DATA")) options.data = data;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--classic") options.wide = false;
        else if (arg == "--widescreen") options.wide = true;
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

enum class StartContext { Other, Attract, Continue };

StartContext start_context(const Machine& m, int player) {
    const auto scene = game_scene_state(m);
    const auto lives = m.ram[((player ? 0x01086520u : 0x01086360u) - 0x01000000u) >> 4];
    if (scene == 0x30) return StartContext::Attract;
    if ((scene == 0x10 || scene == 0x18 || scene == 0x50) && lives == 0) return StartContext::Continue;
    return StartContext::Other;
}

struct Controls {
    enum Action {
        P1_UP, P1_DOWN, P1_LEFT, P1_RIGHT, P1_FUP, P1_FDOWN, P1_FLEFT, P1_FRIGHT,
        P2_UP, P2_DOWN, P2_LEFT, P2_RIGHT, P2_FUP, P2_FDOWN, P2_FLEFT, P2_FRIGHT,
        COIN1, COIN2, START1, START2, ACTION_COUNT
    };
    static_assert(ACTION_COUNT == stv::host::PadBindings::Count);

    static constexpr std::array<SDL_Scancode, ACTION_COUNT> kDefaultKeys = {
        SDL_SCANCODE_W, SDL_SCANCODE_S, SDL_SCANCODE_A, SDL_SCANCODE_D,
        SDL_SCANCODE_UP, SDL_SCANCODE_DOWN, SDL_SCANCODE_LEFT, SDL_SCANCODE_RIGHT,
        SDL_SCANCODE_I, SDL_SCANCODE_K, SDL_SCANCODE_J, SDL_SCANCODE_L,
        SDL_SCANCODE_KP_8, SDL_SCANCODE_KP_5, SDL_SCANCODE_KP_4, SDL_SCANCODE_KP_6,
        SDL_SCANCODE_5, SDL_SCANCODE_6, SDL_SCANCODE_1, SDL_SCANCODE_2,
    };

    std::array<SDL_Scancode, ACTION_COUNT> keys = kDefaultKeys;
    stv::host::PadRouter router;
    stv::host::PadBindings bindings;
    stv::host::ConfirmStartRouter confirm_start;
    stv::host::BonusSkipRouter bonus_skip;
    std::array<bool, 2> firing{};
    int deadzone = 12000;
    bool swap_pads = false;
    bool keyboard_blocked = false;
    bool was_focused = true;
    bool was_paused = false;

    void load_config(const fs::path& file, const Options& options) {
        keys = kDefaultKeys;
        bindings.reset();
        deadzone = 12000;
        swap_pads = false;
        if (std::ifstream in(file); in) {
            std::string line;
            while (std::getline(in, line)) {
                int idx = 0, val = 0;
                unsigned btn = 0;
                if (std::sscanf(line.c_str(), "key %d %d", &idx, &val) == 2 &&
                    idx >= 0 && idx < ACTION_COUNT && val > 0 && val < SDL_SCANCODE_COUNT) {
                    keys[std::size_t(idx)] = static_cast<SDL_Scancode>(val);
                } else if (std::sscanf(line.c_str(), "pad %d %u", &idx, &btn) == 2) {
                    bindings.assign(idx, btn);
                } else if (std::sscanf(line.c_str(), "deadzone %d", &val) == 1 &&
                           val >= 4000 && val <= 24000) {
                    deadzone = val;
                } else if (std::sscanf(line.c_str(), "swap_pads %d", &val) == 1) {
                    swap_pads = val != 0;
                }
            }
        }
        if (options.deadzone_set) deadzone = options.deadzone;
        if (options.swap_pads_set) swap_pads = options.swap_pads;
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
        else if (sc == keys[START1]) bonus_skip.note_key_press(0);
        else if (sc == keys[START2]) bonus_skip.note_key_press(1);
    }

    void sample(Machine& m, const bool* keyboard, stv::host::SdlPads& pads,
                SDL_Window* window, bool& paused, bool& quit, bool wide) {
        using namespace stv::host;
        const bool focused = (SDL_GetWindowFlags(window) & SDL_WINDOW_INPUT_FOCUS) != 0;
        if (focused != was_focused) {
            was_focused = focused;
            suppress_keyboard();
            router.suppress_until_neutral();
        }
        if (paused != was_paused) {
            was_paused = paused;
            suppress_keyboard();
        }
        router.set_overlay(paused);
        pads.refresh();
        for (const auto& n : pads.take_notices()) {
            const int player = swap_pads ? 1 - n.slot : n.slot;
            if (n.kind == PadNotice::Kind::Connected) {
                std::cerr << "Pad: Player " << (player + 1) << " connected"
                          << (n.name.empty() ? "" : ": " + n.name) << '\n';
            } else if (n.kind == PadNotice::Kind::Disconnected) {
                std::cerr << "Pad: Player " << (player + 1) << " disconnected\n";
                if (!paused && player_active(m, player)) {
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
                                deadzone, wide, firing[std::size_t(slot)], kPixelAspect);
            const auto event = router.update(slot, pad.state, focused, now);
            if (event == PadEvent::Open || (paused && event == PadEvent::Back)) {
                paused = !paused;
                was_paused = paused;
                suppress_keyboard();
                router.set_overlay(paused);
            }
            if (paused && event == PadEvent::Confirm) quit = true;
            if (!paused && m.bonus_skip_enabled && in_bonus_results_screen(m) &&
                (router.fresh(slot) & PadA) != 0) {
                bonus_skip.note_key_press(swap_pads ? 1 - slot : slot);
            }
        }
        if (paused) {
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
            for (int i = 0; i < ACTION_COUNT; ++i) held = held || keyboard[keys[std::size_t(i)]];
            if (!held) keyboard_blocked = false;
        }
        const auto key = [&](SDL_Scancode code) { return focused && !keyboard_blocked && keyboard[code]; };
        const bool on_bonus = m.bonus_skip_enabled && in_bonus_results_screen(m);
        const u16 bonus_status = m.ram[(0x010ee600u - 0x01000000u) >> 4];
        std::array<bool, 2> bonus_slot_held{false, false};
        std::array<u32, 2> angles{};
        u16 in0 = 0, in1 = 0;
        for (int p = 0; p < 2; ++p) {
            u16 mv = 0, fr = 0;
            for (int b = 0; b < 4; ++b) {
                if (key(keys[std::size_t(p * 8 + b)])) mv |= u16(1 << b);
                if (key(keys[std::size_t(p * 8 + 4 + b)])) fr |= u16(1 << b);
            }
            auto state = router.game(swap_pads ? 1 - p : p);
            // A stick bound to actions gives up its built-in move/fire role.
            if (bindings.uses(p, PadLeftStick)) { state.move = 0; state.motion = 0; }
            if (bindings.uses(p, PadRightStick)) { state.fire = 0; state.aim = 0; }
            if (state.connected) {
                mv |= state.move;
                fr |= state.fire;
                for (int b = 0; b < 4; ++b) {
                    if (bindings.held(p * 8 + b, state)) mv |= u16(1 << b);
                    if (bindings.held(p * 8 + 4 + b, state)) fr |= u16(1 << b);
                }
                if (bindings.held(COIN1 + p, state)) in1 |= u16(1 << p);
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
            const bool start_key = key(keys[std::size_t(START1 + p)]);
            const bool confirm = start_key || (state.connected && (state.buttons & PadA));
            const bool attract_fire = context == StartContext::Attract && wide && fr != 0;
            const bool fresh_confirm = confirm_start.update(p, confirm || attract_fire, context != StartContext::Other);
            const bool mapped_start = start_key || bindings.held(START1 + p, state);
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
        if (key(keys[COIN1])) in1 |= 0x0001;
        if (key(keys[COIN2])) in1 |= 0x0002;
        if (key(SDL_SCANCODE_F2)) in1 |= 0x0010;
        if (key(SDL_SCANCODE_9)) in1 |= 0x0040;
        m.move_inputs = {u16(angles[0] >> 16), u16(angles[1] >> 16)};
        m.aim_inputs = wide
            ? std::array<u16, 2>{u16(angles[0] | (in0 & 0xf0)), u16(angles[1] | ((in0 >> 8) & 0xf0))}
            : std::array<u16, 2>{};
        m.ports[0] = u16(~in0);
        m.ports[1] = u16(~in1);
    }
};

int play(Options options) {
    using namespace stv;
    if (options.data.empty()) {
        std::unique_ptr<char, decltype(&SDL_free)> pref(SDL_GetPrefPath("SmashTV", "SmashTV"), SDL_free);
        if (!pref) throw std::runtime_error(SDL_GetError());
        options.data = pref.get();
    }
    fs::create_directories(options.data);
    const auto cmos = options.data / (options.wide ? "cmos-l8-16x9.bin" : "cmos-l8.bin");
    Machine m;
    snd::Board sound;
    std::string error;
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
    if (!import_rom_set(options.rom, import / "chips.bin", error) ||
        !load_imported_roms(m, import / "chips.bin", error)) throw std::runtime_error(error);
    m.enhanced = options.wide;
    m.bonus_skip_enabled = options.wide;
    if (options.wide) {
        m.variant_mode = stv::gsp::kWidescreenVariantMode;
        m.set_wide(1024, 137);
        if (!apply_enhanced(m, 137)) throw std::runtime_error("The enhanced table does not match retail L8");
    }
    m.reset();
    if (!options.frames) {
        std::ifstream file(cmos, std::ios::binary);
        std::vector<u16> saved(m.cmos.size());
        if (file.read(reinterpret_cast<char*>(saved.data()), saved.size() * sizeof(u16))) m.cmos = std::move(saved);
    }
    if (!sound.load_roms(m.snd_u4, m.snd_u19, m.snd_u20, error)) throw std::runtime_error(error);
    snd::Mixer mixer(48000);
    sound.mixer = &mixer;
    sound.power_on();
    game::CoScheduler scheduler(m, sound);
    bool frame_done = false;
    std::vector<float> pcm;
    scheduler.on_base = [&](const snd::Atto& time) {
        sound.ym_update(time);
        mixer.render_until(time, pcm);
    };
    m.on_sound_write = [&](u32, u16 data) { scheduler.main_sound_write(data); };
    m.on_vblank = [&] { frame_done = true; scheduler.request_stop(); };

    const auto* mode = std::getenv("RECOMPLAUNCHER_MODE");
    bool fullscreen = mode && std::string_view(mode) == "bigpicture";
    SDL_Window* window = nullptr;
    SDL_Renderer* renderer = nullptr;
    if (!SDL_CreateWindowAndRenderer("Smash T.V.", 960, 540,
                                    SDL_WINDOW_RESIZABLE | (fullscreen ? SDL_WINDOW_FULLSCREEN : 0),
                                    &window, &renderer)) throw std::runtime_error(SDL_GetError());
    std::unique_ptr<SDL_Window, decltype(&SDL_DestroyWindow)> window_owner(window, SDL_DestroyWindow);
    std::unique_ptr<SDL_Renderer, decltype(&SDL_DestroyRenderer)> renderer_owner(renderer, SDL_DestroyRenderer);
    std::unique_ptr<SDL_Texture, decltype(&SDL_DestroyTexture)> texture(
        SDL_CreateTexture(renderer, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_STREAMING, max_width, height),
        SDL_DestroyTexture);
    if (!texture || !SDL_SetTextureScaleMode(texture.get(), SDL_SCALEMODE_NEAREST))
        throw std::runtime_error(SDL_GetError());
    SDL_AudioSpec spec{SDL_AUDIO_F32, 1, 48000};
    std::unique_ptr<SDL_AudioStream, decltype(&SDL_DestroyAudioStream)> audio(
        SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr),
        SDL_DestroyAudioStream);
    if (audio) SDL_ResumeAudioStreamDevice(audio.get());
    host::SdlPads pads;
    host::RecompAchievements achievements;
    achievements.start(options.frames != 0, options.data / "achievements.txt");
    m.on_object = [&](ObjectEvent event, u32 node, u32 partner) { achievements.object(m, event, node, partner); };
    m.on_variant_pickup = [&](int player, std::uint16_t id) { achievements.pickup(m, player, id); };
    Controls controls;
    controls.load_config(options.data / "keys.cfg", options);
    std::vector<u32> pixels(max_width * height);
    bool quit = false, paused = false;
    auto deadline = SDL_GetTicksNS();
    auto previous_paused = paused;
    unsigned frames = 0;
    scheduler.start(m.reset_vector());
    while (!quit && (!options.frames || frames < options.frames)) {
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            if (event.type == SDL_EVENT_QUIT) quit = true;
            if (event.type != SDL_EVENT_KEY_DOWN || event.key.repeat) continue;
            const auto sc = event.key.scancode;
            if (sc == SDL_SCANCODE_ESCAPE || sc == SDL_SCANCODE_F1 || sc == SDL_SCANCODE_P) {
                paused = !paused;
                if (paused && audio) SDL_ClearAudioStream(audio.get());
            } else if (paused && sc == SDL_SCANCODE_Q) {
                quit = true;
            } else if (sc == SDL_SCANCODE_F11 ||
                       ((event.key.mod & SDL_KMOD_ALT) &&
                        (sc == SDL_SCANCODE_RETURN || sc == SDL_SCANCODE_KP_ENTER))) {
                fullscreen = !fullscreen;
                SDL_SetWindowFullscreen(window, fullscreen);
            } else {
                controls.note_key_down(m, sc, paused);
            }
        }
        controls.sample(m, SDL_GetKeyboardState(nullptr), pads, window, paused, quit, options.wide);
        if (paused != previous_paused) {
            if (paused && audio) SDL_ClearAudioStream(audio.get());
            SDL_SetWindowTitle(window, paused ? "Smash T.V. | Paused: Esc/P/B resume, Q/A quit" : "Smash T.V.");
            previous_paused = paused;
        }
        if (quit) break;
        if (paused) { deadline = SDL_GetTicksNS(); SDL_Delay(8); continue; }
        if (const auto now = SDL_GetTicksNS(); now < deadline) SDL_DelayNS(deadline - now);
        deadline = std::max(deadline + PS_PER_FRAME / 1000, SDL_GetTicksNS());
        frame_done = false;
        scheduler.resume();
        if (!frame_done || m.stop || !sound.fault.empty())
            throw std::runtime_error("The translated game stopped: " + sound.fault);
        ++frames;
        achievements.frame(m, false);
        if (audio && SDL_GetAudioStreamQueued(audio.get()) < 48000 * int(sizeof(float)) / 10)
            SDL_PutAudioStreamData(audio.get(), pcm.data(), static_cast<int>(pcm.size() * sizeof(float)));
        pcm.clear();
        const int width = enhanced_scene(m) ? max_width : VIS_MAXX - VIS_MINX + 1;
        for (int y = 0; y < height; ++y)
            for (int x = 0; x < width; ++x)
                pixels[y * max_width + x] = m.pens[m.frame[(y + VIS_MINY) * m.vram_w + VIS_MINX + x] & 0xfff];
        const SDL_Rect updated{0, 0, width, height};
        SDL_UpdateTexture(texture.get(), &updated, pixels.data(), max_width * sizeof(u32));
        int w = 0, h = 0;
        if (SDL_GetRenderOutputSize(renderer, &w, &h)) {
            const float aspect = float(width) / height * (5.f / 6.f);
            const float show_w = std::min(float(w), float(h) * aspect);
            const float show_h = show_w / aspect;
            const SDL_FRect source{0, 0, float(width), float(height)};
            const SDL_FRect dest{(w - show_w) / 2, (h - show_h) / 2, show_w, show_h};
            SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
            SDL_RenderClear(renderer);
            SDL_RenderTexture(renderer, texture.get(), &source, &dest);
            SDL_RenderPresent(renderer);
        }
    }
    if (!options.frames) {
        auto temporary = cmos;
        temporary += ".tmp";
        std::ofstream file(temporary, std::ios::binary | std::ios::trunc);
        file.write(reinterpret_cast<const char*>(m.cmos.data()), m.cmos.size() * sizeof(u16));
        file.close();
        if (!file) throw std::runtime_error("Could not save the arcade CMOS");
        fs::rename(temporary, cmos);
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
        std::cerr << "Usage: SmashTV --rom=<retail L8 ZIP> [--data=<path>] [--classic|--widescreen] [--swap-pads] [--deadzone=4000..24000]\n";
        return 64;
    }
    if (!SDL_Init(SDL_INIT_VIDEO)) { std::cerr << SDL_GetError() << '\n'; return 1; }
    SDL_InitSubSystem(SDL_INIT_AUDIO);
    int result = 1;
    try { result = (!options.rom.empty() || select_rom(options)) ? play(std::move(options)) : 0; }
    catch (const std::exception& error) { std::cerr << error.what() << '\n'; }
    SDL_Quit();
    return result;
}
