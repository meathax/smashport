// SmashTV.exe: Windows host for the natively translated L8 program (PLAN P4/P6/P8).
// Runs the translated main and sound programs on the native Y-unit services under
// the machine scheduler (stv::game::CoScheduler), presents the visible 410x256
// area with nearest-neighbour scaling, plays the sound board through WASAPI,
// maps keyboard and XInput pads to the original switch ports, and keeps CMOS
// under %LOCALAPPDATA%\SmashTV (or --data, e.g. a portable folder). No emulator or interpreter: the game and sound
// code are compiled C++ (generated/private).
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <deque>
#include <future>
#include <windows.h>
#include <commdlg.h>
#include <objbase.h>
#include <shellapi.h>
#include <xinput.h>
#include "stv/game/cosched.hpp"
#include "stv/gsp/ops.hpp"
#include "stv/gsp/scene.hpp"
#include "stv/snd/board.hpp"
#include "stv/host/scale.hpp"
#include "stv/host/frame_clock.hpp"
#include "stv/host/camera_motion.hpp"
#include "stv/host/audio_telemetry.hpp"
#include "stv/host/compositor_wait.hpp"
#include "stv/host/pad.hpp"
#include "stv/host/recomp_achievements.hpp"
#ifdef STV_SDL_PADS
#include "stv/host/sdl_pads.hpp"
#define SDL_MAIN_HANDLED
#include <SDL3/SDL_main.h>
#endif
#include "stv/host/net_audio_audit.hpp"
#include "stv/host/net_fault.hpp"
#include "stv/host/pc_menu.hpp"
#include "stv/host/menu_draw_win.hpp"
#include "stv/host/room_board_win.hpp"
#include "stv/host/global_leaderboard.hpp"
#include "stv/host/replay_proof.hpp"
#include "stv/host/operator_settings.hpp"
#include "stv/host/variant_toast.hpp"
#include "stv/host/outfits.hpp"
#include "stv/host/characters.hpp"
#include "stv/host/character_select_win.hpp"
#include "stv/host/options_board_win.hpp"
#include "stv/host/room_splits.hpp"
#include "stv/host/update_check.hpp"
#include "stv/host/aim_crosshair.hpp"
#include "stv/host/pickup_chime.hpp"
#include "stv/host/kill_tick.hpp"
#include "stv/host/replay_audio.hpp"
#include "stv/host/achievements_browser_win.hpp"
#include "stv/host/compendium_win.hpp"
#include "stv/host/game_show.hpp"
#include "stv/gsp/variants.hpp"
#include "stv/host/gpu_filter.hpp"
#include "stv/gsp/rom_import.hpp"
#include "resources/resource.h"
#include "stv/host/enhance.hpp"
#include "stv/host/gpu_resident.hpp"
#include "stv/host/pc_settings.hpp"
#include "stv/host/video_filter.hpp"
#include "stv/net/handshake.hpp"
#include "stv/net/udp.hpp"
#include "stv/net/lobby.hpp"
#if STV_HAS_EOS
#include "stv/net/epic_rooms.hpp"
#endif
#include "wasapi.hpp"
#include "title_background.hpp"
#include "stv/host/firing_point.hpp"
#include "stv/host/drop_player.hpp"
#include "stv/host/audio_fx.hpp"
#include "stv/snd/hifi.hpp"
#include "stv/host/menu_music.hpp"
#include "stv/host/menu_sfx.hpp"
#include "stv/host/room_cinema.hpp"
#include "stv/snd/voices.hpp"
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <cstring>
#include <cwchar>
#include <filesystem>
#include <atomic>
#include <mutex>
#include <thread>
#include <optional>
#include <string>
#include <vector>

using namespace stv::gsp;

namespace {
// Host wall clock in ms from QueryPerformanceCounter. GetTickCount64 advances in
// ~15.6 ms steps, which makes render-rate animation (toasts, pad polling) judder.
double host_ms() {
    static const double scale = [] { LARGE_INTEGER f{}; QueryPerformanceFrequency(&f); return 1000.0 / double(f.QuadPart); }();
    LARGE_INTEGER n{}; QueryPerformanceCounter(&n);
    return double(n.QuadPart) * scale;
}
constexpr int VIS_W = VIS_MAXX - VIS_MINX + 1;   // 410
constexpr int VIS_H = VIS_MAXY - VIS_MINY + 1;   // 256
constexpr double FRAME_SECONDS = double(PS_PER_FRAME) * 1e-12;

Machine g_m;
stv::snd::Board g_snd;
std::unique_ptr<stv::game::CoScheduler> g_sched;
std::unique_ptr<stv::snd::Mixer> g_mixer;
stv::snd::Atto g_last_sound_base;   // last completed sound timeslice base (worker-YM frame render)
bool g_host_sound_base = false;      // the host on_base below ran this frame (it owns the frame render)
stv::host::AudioOut g_audio;
stv::host::MenuMusic g_menu_music;
// Room-clear replay sound: the current tune keeps going on a copy of the board,
// the effects the player heard replay at the replay's speed, and every kill zings.
stv::host::MenuMusic g_replay_music;
stv::host::ReplaySfxRing g_replay_sfx;
stv::host::ReplaySound g_replay_sound;
std::vector<float> g_sfx_tap, g_music_stem, g_sfx_stereo, g_replay_mix, g_replay_music_pcm;
double g_replay_audio_acc = 0;
bool g_replay_cued_play = false, g_replay_cued_slow = false;
stv::host::AudioTelemetry g_audio_telemetry;
std::vector<float> g_pcm;
stv::host::AudioPeakObserver g_audio_peaks;
// Enhanced sound output (presentation only; g_pcm stays the retail board PCM).
stv::snd::VoiceBank g_voices;
stv::host::AudioFx g_fx;
stv::host::AudioFxSettings g_fx_applied{false, false, 0};
// Hi-res presentation of the retail board (host only; g_pcm and its audits are
// never changed): hi-res FM, band-limited DAC/CVSD, stereo YM, lookahead limiter.
std::unique_ptr<stv::snd::HiFiMixer> g_hifi;
std::vector<float> g_hifi_lr;
stv::snd::PeakLimiter g_hifi_limiter;
uint32_t g_hifi_limiter_rate = 0;
bool g_hifi_limiter_live = false;    // the limiter shaped the previous delivered frame
std::vector<float> g_hifi_retail_tail;  // last HiFiMixer::latency() retail samples (crossfade alignment)
float g_hifi_fade = 0.0f;            // retail -> hi-res crossfade after each (re)alignment
bool g_fx_configured = false;
std::vector<float> g_stereo;
uint64_t g_voice_starts = 0;
u32 g_probe_table = 0;
bool g_probe_pending = false;
bool g_started = false;
u32 g_pc = 0;
bool g_frame_done = false;
bool g_paused = false;
bool g_fullscreen = false;
stv::host::ScaleMode g_scale_mode = stv::host::ScaleMode::IntegerFill;
stv::host::PcSettings g_settings;
stv::host::PcMenu g_pc_menu;
stv::host::VideoFilterBuffer g_filter_buffer;
using DwmFlushFn = HRESULT(WINAPI*)();
DwmFlushFn g_dwm_flush = nullptr;
stv::host::CompositorWait g_compositor;
bool g_compositor_failed = false;
double g_display_fps = 0, g_simulation_hz = 0;
u64 g_simulation_steps = 0;
int g_frame_width = VIS_W; // captured with the completed framebuffer, never live GAMSTATE
u64 g_pixel_revision = 0, g_frame_captures = 0;
bool g_frame_ready = false, g_last_paint_ok = false;
struct PresentationStats {
    u64 count{}, failures{}, last{}, frequency{}, rate_start{}, rate_count{}, rate_steps{};
    std::array<u64, 41> histogram{};
    double maximum_ms{};
    RECT destination{};
    int client_width{}, client_height{};
    void record() {
        LARGE_INTEGER stamp{}, hz{};
        QueryPerformanceCounter(&stamp);
        if (!frequency) { QueryPerformanceFrequency(&hz); frequency = u64(hz.QuadPart); }
        const auto now = u64(stamp.QuadPart);
        ++count;
        if (last) {
            const double ms = 1000.0 * double(now - last) / double(frequency);
            ++histogram[std::min<std::size_t>(std::size_t(ms), histogram.size() - 1)];
            maximum_ms = std::max(maximum_ms, ms);
        }
        last = now;
        if (!rate_start) { rate_start = now; rate_count = count; rate_steps = g_simulation_steps; }
        if (now - rate_start >= frequency) {
            const double elapsed = double(now - rate_start) / double(frequency);
            g_display_fps = double(count - rate_count) / elapsed;
            g_simulation_hz = double(g_simulation_steps - rate_steps) / elapsed;
            rate_start = now; rate_count = count; rate_steps = g_simulation_steps;
        }
    }
} g_present;
// Host CPU stage costs for the smoke report (simulation, scene/effects
// preparation and window presentation). Measurement only; never paces work.
struct StageTiming {
    std::vector<float> samples;
    void add(const LARGE_INTEGER& a, const LARGE_INTEGER& b, u64 frequency) {
        if (samples.size() < (1u << 20)) samples.push_back(float(1000.0 * double(b.QuadPart - a.QuadPart) / double(frequency)));
    }
    void write(FILE* f, const char* name, bool comma) const {
        std::vector<float> s = samples;
        std::sort(s.begin(), s.end());
        double sum = 0; for (float v : s) sum += v;
        auto at = [&](double q) { return s.empty() ? 0.0 : double(s[std::min(s.size() - 1, std::size_t(q * double(s.size())))]); };
        std::fprintf(f, "\"%s\": {\"count\": %zu, \"mean_ms\": %.4f, \"p50_ms\": %.4f, \"p95_ms\": %.4f, \"p99_ms\": %.4f, \"max_ms\": %.4f}%s",
                     name, s.size(), s.empty() ? 0.0 : sum / double(s.size()), at(.5), at(.95), at(.99), s.empty() ? 0.0 : double(s.back()),
                     comma ? ", " : "");
    }
};
StageTiming g_time_sim, g_time_scene, g_time_present;
std::filesystem::path g_rom_path;
bool g_restart_requested = false, g_disconnect_requested = false;
bool g_connecting = false, g_cancel_connect = false;
enum class ConfirmAction { None, Restart, MainMenu, Disconnect, Quit };
ConfirmAction g_confirm = ConfirmAction::None;
bool g_confirm_yes = false;
bool g_name_edit = false;
std::string g_name_draft;
std::size_t g_name_cursor = 0;
std::string g_menu_status;
void save_preferences();
void save_cmos();
void service_lobby();
void start_lobby_host(bool online = false, bool epic = false);
void start_lobby_search(bool epic = false);
std::wstring exe_dir();
bool handle_lobby_key(WPARAM key);
void service_quick_join(ULONGLONG now);
const stv::net::LobbyRoom* selected_room();
void select_room(const stv::net::LobbyRoom& room);
bool lobby_menu_lines(std::vector<std::string>& lines);
bool reset_coupled_game(bool keep_cmos = true);
u64 g_machine_resets = 0;   // reset_coupled_game() count (main-loop boot re-arm)
u32 g_preboot_frames = 0;   // power-on frames already run behind the main menu
bool scripted_run();
void poll_pad_controls();
void write_player_log(std::string_view text);
void frontend_event(const char* event, std::uint64_t value = 0, const std::string& detail = "");
int vis_w() { return VIS_W + int(g_m.vis_extra); }
const char* scale_name() {
    switch (g_scale_mode) {
    case stv::host::ScaleMode::IntegerExact: return "integer, exact aspect";
    case stv::host::ScaleMode::IntegerFill: return "integer, fill";
    default: return "fit, exact aspect";
    }
}
void cycle_scale() {
    g_scale_mode = g_scale_mode == stv::host::ScaleMode::IntegerFill ? stv::host::ScaleMode::IntegerExact
                 : g_scale_mode == stv::host::ScaleMode::IntegerExact ? stv::host::ScaleMode::Smooth
                                                                       : stv::host::ScaleMode::IntegerFill;
}
HWND g_wnd = nullptr;
WINDOWPLACEMENT g_place{sizeof(WINDOWPLACEMENT)};
std::vector<u32> g_pixels;
std::wstring g_data_dir;
// Weapon variants (gameplay option) and their pickup notification (presentation only).
stv::host::VariantToastQueue g_variant_toasts;
stv::host::UpdateCheck g_update_check;   // main-menu notice only; silent on any failure
double g_variant_toast_last = 0;   // host_ms of the previous paint
void sync_variant_state();
bool g_enhanced = true;        // default to the enhanced_l8_16_9 widened playfield
std::string g_status;
std::string g_toast;           // short notice (pad connected), shown for 3 s
std::wstring exe_dir();
ULONGLONG g_toast_until = 0;
using XInputGetStateFn = DWORD(WINAPI*)(DWORD, XINPUT_STATE*);
XInputGetStateFn g_xinput = nullptr;
stv::host::RecompAchievements g_achievements;
stv::host::AchievementsBrowser g_ach_browser;   // main menu Hall of Fame
stv::host::CompendiumBrowser g_compendium;     // main menu prize wall of every weapon variant
stv::host::CharacterSelect g_char_select;      // MAIN MENU > CHARACTER: contestant and style per player
#ifdef STV_SDL_PADS
std::unique_ptr<stv::host::SdlPads> g_sdl_pads;
#endif

// Remappable keyboard actions (PC menu > Controls); saved in keys.cfg.
enum Action { P1_UP, P1_DOWN, P1_LEFT, P1_RIGHT, P1_FUP, P1_FDOWN, P1_FLEFT, P1_FRIGHT,
              P2_UP, P2_DOWN, P2_LEFT, P2_RIGHT, P2_FUP, P2_FDOWN, P2_FLEFT, P2_FRIGHT,
              COIN1, COIN2, START1, START2, ACTION_COUNT };
const char* const kActionNames[ACTION_COUNT] = {
    "P1 MOVE UP", "P1 MOVE DOWN", "P1 MOVE LEFT", "P1 MOVE RIGHT",
    "P1 FIRE UP", "P1 FIRE DOWN", "P1 FIRE LEFT", "P1 FIRE RIGHT",
    "P2 MOVE UP", "P2 MOVE DOWN", "P2 MOVE LEFT", "P2 MOVE RIGHT",
    "P2 FIRE UP", "P2 FIRE DOWN", "P2 FIRE LEFT", "P2 FIRE RIGHT",
    "COIN 1", "COIN 2", "START 1", "START 2"};
const int kDefaultKeys[ACTION_COUNT] = {'W', 'S', 'A', 'D', VK_UP, VK_DOWN, VK_LEFT, VK_RIGHT,
                                        'I', 'K', 'J', 'L', VK_NUMPAD8, VK_NUMPAD5, VK_NUMPAD4, VK_NUMPAD6,
                                        '5', '6', '1', '2'};
int g_keys[ACTION_COUNT];
bool g_keyboard_blocked = false;
static_assert(ACTION_COUNT == stv::host::PadBindings::Count);
stv::host::PadBindings g_pad_bindings;
stv::host::PadRouter g_pad_router;
stv::host::ConfirmStartRouter g_confirm_start;
int g_deadzone = 12000;
bool g_pad_controls = false, g_pad_capture = false;
int g_pad_player = 0, g_pad_selection = 0;
int pad_action_for(int player, int selection) {
    return selection < 8 ? player * 8 + selection
         : selection == 8 ? COIN1 + player : START1 + player;
}
int pad_action() { return pad_action_for(g_pad_player, g_pad_selection); }
void handle_menu_key(HWND wnd, WPARAM wp);
void save_keys();

// Controller-operated PC pages, adapted from TMNT-port's console menu.
bool g_swap_pads = false;      // XInput pad 1 drives player 2 and pad 2 drives player 1
bool g_menu = false;
stv::host::ArcadeMenuFont g_menu_font;
bool g_menu_font_ready = false;
bool g_mode_menu = false;
float g_menu_scene_scale = 1.0f;    // upper bound of the booth scene resolution (GPU-timed below it)
int g_mode_selection = 1; // Start
// Quick Join: browse the public directory and take the lowest-ping open seat.
struct QuickJoin {
    bool active = false;
    ULONGLONG started = 0, first_open = 0;
    int attempts = 0;
    std::vector<std::uint64_t> tried;   // room ids already attempted this run
} g_quick_join;
bool g_title_submenu = false;
bool g_online_room = false, g_epic_room = false, g_close_room_requested = false;
enum class PasswordPrompt { None, Host, Join };
PasswordPrompt g_password_prompt{};
std::string g_room_password, g_password_draft;
size_t g_password_cursor = 0;
uint64_t g_password_room = 0;
stv::net::LobbyAddress g_password_address{};
#if STV_HAS_EOS
stv::net::EpicRooms g_epic;
#endif
std::optional<bool> g_guest_room_profile;
bool g_room_scores_open = false;
bool g_host_solo = false, g_start_solo = false, g_record_local = false;
std::vector<u16> g_room_boot_cmos;
std::optional<bool> g_host_mode;
bool g_host_booting = false, g_start_together = false;
// Controls of the current local run from power-on, attached to leaderboard scores
// so anyone with the ROM can re-simulate and confirm them (see replay_proof.hpp).
stv::host::ReplayProof g_proof;
std::vector<stv::net::PlayerInput> g_script1, g_script2;   // STV_HOST_INPUTS scenario (frames from power-on)
struct RoomInputs { u32 p1, p2; u16 frames; std::optional<u16> local_switches; };
u32 g_room_frames = 0;
std::vector<RoomInputs> g_room_history;
void record_room_frame(u32 p1, u32 p2, std::optional<u16> local_switches = {}) {
    ++g_room_frames;
    if (!g_room_history.empty()) {
        auto& last = g_room_history.back();
        if (last.p1 == p1 && last.p2 == p2 && last.local_switches == local_switches && last.frames < 65535) { ++last.frames; return; }
    }
    g_room_history.push_back({p1, p2, 1, local_switches});
}
// Local play samples switches before running the coupled frame. Keep that
// original edge when reconstructing an already-running solo or couch game.
void record_local_frame() {
    if (!g_record_local && !g_proof.valid()) return;
    const u16 controls = ~g_m.ports[0], switches = ~g_m.ports[1];
    const u32 p1 = (u32(g_m.move_inputs[0]) << 16) | g_m.aim_inputs[0] | (controls & 255) |
        ((switches & 1) ? 0x100 : 0) | ((switches & 4) ? 0x200 : 0);
    const u32 p2 = (u32(g_m.move_inputs[1]) << 16) | g_m.aim_inputs[1] | (controls >> 8) |
        ((switches & 2) ? 0x100 : 0) | ((switches & 32) ? 0x200 : 0);
    if (g_script1.empty()) g_proof.add(p1,p2,g_m.ports[1]);   // scripted runs record at the vblank instead
    if (g_record_local) record_room_frame(p1,p2,g_m.ports[1]);
}

std::string g_room_guest;
std::string g_room_notice;
ULONGLONG g_room_notice_until = 0;
int g_launch_mode = -1;
std::wstring g_requested_data_dir;
bool g_portable = false;   // --portable: keep every file under the data folder
bool g_recomp_launcher = false;
bool g_launcher_big_picture = false;
bool g_launcher_playstation = false;
bool g_transient_fullscreen = false;
// Retail TITLPAGE selects TITLE (FFEA56D0). Let the background renderer and
// colour cycler settle for 320 native frames before exposing the intro image.
// Merely seeing an attract background would stop on CHAMPS, the scoreboard.
bool startup_intro_ready(const stv::gsp::Machine& m, unsigned& title_frames) {
    if (game_scene_state(m)==0x30 && scene_background(m)==0xffea56d0u)
        return ++title_frames >= 320;
    title_frames=0;
    return false;
}

int g_remap = -1;              // action being assigned, -1 when not remapping
int g_test_frames = 0;         // frames left holding the operator test switch

bool key(int vk) { return !g_keyboard_blocked && (GetAsyncKeyState(vk) & 0x8000) && GetForegroundWindow() == g_wnd; }
void sync_menu_input() {
    static bool previous_menu = false;
    if (previous_menu != g_menu) {
        g_keyboard_blocked = true;
        g_confirm_start.reset();
        previous_menu = g_menu;
        frontend_event(g_menu ? "menu_open" : "menu_closed");
    }
    if (g_menu && !g_pc_menu.is_open()) g_pc_menu.open(g_started);
    if (!g_menu && g_pc_menu.is_open()) g_pc_menu.close();
    g_pad_router.set_overlay(g_menu || g_connecting);
}

// 8-way stick with a dead zone; returns bits up/down/left/right.
u16 stick_bits(SHORT x, SHORT y) {
    if (s64(x)*x + s64(y)*y <= s64(g_deadzone)*g_deadzone) return 0;
    const int ax = std::abs(int(x)), ay = std::abs(int(y));
    // Nearest of eight equal sectors. tan(22.5 degrees) separates an axis
    // from its adjacent diagonal. Throw outside the dead zone is digital.
    constexpr double boundary = 0.414213562373095;
    const u16 horizontal = x < 0 ? 4 : 8;
    const u16 vertical = y < 0 ? 2 : 1;
    if (ax < ay * boundary) return vertical;
    if (ay < ax * boundary) return horizontal;
    return horizontal | vertical;
}

u16 arcade_contacts(u16 bits) {
    // Opposed keys or overlapping device bindings cannot close both
    // contacts on the same axis of one cabinet stick.
    if ((bits & 3) == 3) bits &= ~3;
    if ((bits & 12) == 12) bits &= ~12;
    return bits;
}

// XInput user index with hotplug: an absent index is polled again only every 60
// calls (XInputGetState on an empty index is slow). Notices come from the slot map.
bool pad_state(DWORD slot, XINPUT_STATE& s) {
    static int retry[XUSER_MAX_COUNT] = {};
    static bool connected[XUSER_MAX_COUNT] = {};
    if (!g_xinput || slot >= XUSER_MAX_COUNT) return false;
    if (!connected[slot] && retry[slot] > 0) { --retry[slot]; return false; }
    const bool ok = g_xinput(slot, &s) == ERROR_SUCCESS;
    connected[slot] = ok;
    if (!ok) retry[slot] = 60;
    return ok;
}

enum class StartContext { Other, Attract, Continue };
StartContext start_context(int player);

// Keyboard and pads as Y-unit IN0/IN1 bits (active high).
void read_controls(u16& in0, u16& in1, std::array<u32,2>* angles=nullptr) {
    in0 = 0, in1 = 0;
    if (g_menu || g_paused) return;
    if (g_keyboard_blocked && GetForegroundWindow() == g_wnd) {
        bool held = (GetAsyncKeyState(VK_F2) & 0x8000) || (GetAsyncKeyState('9') & 0x8000);
        for (int i = 0; i < ACTION_COUNT; ++i) held = held || (GetAsyncKeyState(g_keys[i]) & 0x8000);
        if (!held) g_keyboard_blocked = false;
    }
    for (int p = 0; p < 2; ++p) {
        u16 mv = 0, fr = 0;
        const int* k = &g_keys[p * 8];
        for (int b = 0; b < 4; ++b) {
            if (key(k[b])) mv |= u16(1 << b);
            if (key(k[4 + b])) fr |= u16(1 << b);
        }
        auto s = g_pad_router.game(g_swap_pads ? 1 - p : p);
        // A stick whose directions are bound to actions gives up its built-in
        // analog role (left moves, right fires) and acts only through the bindings.
        if (g_pad_bindings.uses(p, stv::host::PadLeftStick)) { s.move = 0; s.motion = 0; }
        if (g_pad_bindings.uses(p, stv::host::PadRightStick)) { s.fire = 0; s.aim = 0; }
        if (s.connected) {
            mv |= s.move;
            fr |= s.fire;
            for (int b = 0; b < 4; ++b) {
                if (g_pad_bindings.held(p * 8 + b, s)) mv |= u16(1 << b);
                if (g_pad_bindings.held(p * 8 + 4 + b, s)) fr |= u16(1 << b);
            }
            if (g_pad_bindings.held(COIN1 + p, s)) in1 |= p ? 0x0002 : 0x0001;

        }
        if (g_enhanced && angles && s.motion) {
            // Supply both requested axes for the retail wall tests. The leg
            // animation chooses the nearest facing after blocked axes drop out.
            const int dx=static_cast<std::int8_t>(s.motion&255),dy=static_cast<std::int8_t>(s.motion>>8);
            mv=u16((dx<0 ? 4 : dx>0 ? 8 : 0) | (dy<0 ? 1 : dy>0 ? 2 : 0));
            (*angles)[p] = u32(s.motion)<<16;
        }
        if (g_enhanced && angles && s.aim) {
            fr = s.fire;
            (*angles)[p] |= u32(s.aim << 10);
        }
        // Host-only input policy. The translated game still owns credits and admission.
        if (!g_enhanced) { mv = arcade_contacts(mv); fr = arcade_contacts(fr); }
        const auto context = start_context(p);
        const bool start_key = key(g_keys[START1 + p]);
        const bool confirm = start_key || (s.connected && (s.buttons & stv::host::PadA));
        const bool attract_fire = context == StartContext::Attract && g_enhanced && fr != 0;
        const bool fresh_confirm = g_confirm_start.update(p, confirm || attract_fire, context != StartContext::Other);
        const bool mapped_start = start_key || g_pad_bindings.held(START1 + p, s);
        if (fresh_confirm || (context != StartContext::Continue && mapped_start))
            in1 |= p ? 0x0020 : 0x0004;
        in0 |= u16((mv | (fr << 4)) << (p * 8));
    }
    if (key(g_keys[COIN1])) in1 |= 0x0001;
    if (key(g_keys[COIN2])) in1 |= 0x0002;
    if (key(VK_F2) || g_test_frames > 0) in1 |= 0x0010;   // test switch (operator menus)
    if (g_test_frames > 0) --g_test_frames;
    if (key('9')) in1 |= 0x0040;          // service credit
}

// STV_HOST_INPUTS=FILE replays a recorded scenario (lockstep input format) instead of
// the controls, frame by frame from power-on (soak and gameplay automation).

// Scripted inputs are applied inside the vblank callback, at the same point as the
// lockstep harness; the scheduler only stops at the end of its timeslice.
void apply_script(u64 frame) {
    const bool in = frame < g_script1.size();
    const stv::net::PlayerInput p1 = in ? g_script1[frame] : 0, p2 = in ? g_script2[frame] : 0;
    g_proof.add(p1, p2, std::nullopt);
    stv::net::apply_inputs(g_m, p1, p2);
}

void sample_inputs() {
    if (!g_script1.empty()) return;
    u16 in0, in1;
    std::array<u32,2> angles{};
    read_controls(in0, in1, &angles);
    g_m.move_inputs = {u16(angles[0]>>16),u16(angles[1]>>16)};
    g_m.aim_inputs = g_enhanced ? std::array<u16,2>{u16(angles[0] | (in0 & 0xf0)), u16(angles[1] | ((in0 >> 8) & 0xf0))} : std::array<u16,2>{};
    g_m.ports[0] = u16(~in0);
    g_m.ports[1] = u16(~in1);
}

// Online co-op: this PC's player uses the player 1 controls (keys and pad 1).
stv::net::PlayerInput online_join_input(stv::net::PlayerInput input);
stv::net::PlayerInput local_player_input() {
    u16 in0, in1;
    std::array<u32,2> angles{};
    read_controls(in0, in1, &angles);
    auto input = stv::net::PlayerInput(angles[0] | (in0 & 0xff) | (in1 & 0x1 ? 0x100 : 0) | (in1 & 0x4 ? 0x200 : 0));
    input = online_join_input(input);
    return input;
}

// Capture only a completed arcade image. Repeated host redraws reuse this
// immutable RGB snapshot; they never run a CPU, sample inputs, or produce sound.
stv::host::EnhanceEffects g_enhance_effects;
stv::host::EnemyRemainsTracker g_enemy_remains;
stv::host::ResidentEffects g_resident_effects;
bool g_resident_ready = false;
bool g_resident_prepared = false;   // D3D11 device up (the live menu arena needs no game frame)

// ---- contestant outfits (display-time suit recolour) and room splits
stv::host::RoomSplits g_room_splits;
struct OutfitSprite { std::array<std::uint8_t, 24 * 40> idx{}; bool valid = false; };
std::array<OutfitSprite, 2> g_outfit_sprite;
int g_outfit_preview = -1;   // player whose outfit row is selected in the menu

// ---- button prompts: which device the menu hints show (button_prompts.hpp)
stv::host::prompts::Device g_prompt_last = stv::host::prompts::Device::Xbox;   // last device touched
void note_prompt_device(stv::host::prompts::Device d) {
    if (g_prompt_last == d) return;
    g_prompt_last = d;
    if (g_wnd && g_settings.prompt_style == 0) InvalidateRect(g_wnd, nullptr, FALSE);   // hints swap at once
}
void sync_prompts() {
    using D = stv::host::prompts::Device;
    const int s = g_settings.prompt_style;
    stv::host::prompts::active() = s == 1 ? D::Xbox : s == 2 ? D::PlayStation : s == 3 ? D::Keyboard : g_prompt_last;
}

// A player's character (characters.hpp) or, for the contestant, their outfit style.
int player_character(int p) {
    const int c = g_settings.character[std::size_t(p & 1)];
    return stv::host::character::valid(c) ? c : 0;
}
const std::vector<u32>& display_pens(const Machine& m) {
    namespace of = stv::host::outfit;
    namespace pc = stv::host::character;
    bool any = false;
    for (int p = 0; p < 2; ++p) any |= player_character(p) > 0 || of::valid(g_settings.outfit[std::size_t(p)]);
    if (!any) return m.pens;
    static std::vector<u32> pens;
    pens = m.pens;
    for (int p = 0; p < 2; ++p) {
        const int bank = of::player_bank(m.ram, p), c = player_character(p);
        if (c > 0) pc::apply_palette(pens, bank, c, p);
        else of::apply(pens, bank, g_settings.outfit[std::size_t(p)]);
    }
    return pens;
}
// Point the DMA at each player's character art (presentation only; see characters.hpp).
void apply_characters(Machine& m) {
    for (int p = 0; p < 2; ++p) {
        const int c = player_character(p);
        m.player_gfx[std::size_t(p)] = c > 0 ? stv::host::character::gfx(m, c) : nullptr;
        m.player_gfx_bank[std::size_t(p)] = m.player_gfx[std::size_t(p)] ? stv::host::outfit::player_bank(m.ram, p) : -1;
    }
}

// Keep the latest clean picture of each player's sprite (their own palette's
// pixels only) for the outfit preview in the options menu.
void save_outfit_sprites();   // defined below
void capture_outfit_sprite(const Machine& m) {
    namespace of = stv::host::outfit;
    // The clean presentation has the retail blob shadows removed; using the
    // shadowed frame left a black bar under the contestant's feet.
    const auto& src = !m.presentation_without_blobs.empty() ? m.presentation_without_blobs
                    : !m.presentation_frame.empty() ? m.presentation_frame : m.frame;
    const int cam_x = std::int16_t(m.ram[(0x01000280u - 0x01000000u) >> 4]), cam_y = std::int16_t(m.ram[(0x01000290u - 0x01000000u) >> 4]);
    for (int p = 0; p < 2; ++p) {
        const int bank = of::player_bank(m.ram, p);
        const auto pivot = stv::host::crosshair::torso_pivot(m.ram, p, cam_x, cam_y);
        if (bank < 0 || !pivot.valid) continue;
        OutfitSprite s;
        int hits = 0;
        for (int y = 0; y < 40; ++y)
            for (int x = 0; x < 24; ++x) {
                const int fx = pivot.x - 12 + x + VIS_MINX, fy = pivot.y - 14 + y + VIS_MINY;
                if (fx < 0 || fy < 0 || fx >= int(m.vram_w) || std::size_t(fy) * m.vram_w + std::size_t(fx) >= src.size()) continue;
                const unsigned pen = src[std::size_t(fy) * m.vram_w + std::size_t(fx)] & 0x0fffu;
                if ((pen & 0xfc0u) != unsigned(bank) || !(pen & 0x3fu)) continue;
                s.idx[std::size_t(y * 24 + x)] = std::uint8_t((pen & 0x3fu) + 1); ++hits;
            }
        if (hits >= 120 && hits <= 700) {   // a contestant, not a palette-bank block or a stray line
            s.valid = true;
            static std::array<bool, 2> saved{};
            const bool had_sprite = g_outfit_sprite[std::size_t(p)].valid;
            g_outfit_sprite[std::size_t(p)] = s;
            if (!had_sprite && !saved[std::size_t(p)]) { saved[std::size_t(p)] = true; save_outfit_sprites(); }   // keeps the preview for the next launch
        }
    }
}

// A 24x40 picture of the contestant in `outfit` over `bg` (0x00RRGGBB): the
// captured sprite in its retail palette with the suit recoloured, or the suit
// ramp as a swatch when no sprite has been seen yet.
void outfit_sprite_rgb(const Machine& m, int p, int outfit, std::uint32_t bg, std::vector<std::uint32_t>& out) {
    namespace of = stv::host::outfit;
    out.assign(24u * 40u, bg);
    std::array<std::uint32_t, 64> pal{};
    const std::uint32_t base = of::kNup[p & 1];
    for (int i = 0; i < 64; ++i) {
        const std::uint32_t a = base + 16u * std::uint32_t(i + 1);
        const std::uint16_t c = a >= 0xff800000u && ((a - 0xff800000u) >> 4) < m.prog.size() ? m.prog[(a - 0xff800000u) >> 4] : 0;
        auto ch5 = [](unsigned f) { return (f << 3) | (f >> 2); };
        pal[std::size_t(i)] = (ch5((c >> 10) & 31u) << 16) | (ch5((c >> 5) & 31u) << 8) | ch5(c & 31u);
    }
    if (of::valid(outfit)) of::apply(pal, 0, outfit);
    const OutfitSprite& s = g_outfit_sprite[std::size_t(p & 1)].valid ? g_outfit_sprite[std::size_t(p & 1)] : g_outfit_sprite[std::size_t(1 - (p & 1))];
    if (s.valid) {
        for (std::size_t i = 0; i < out.size(); ++i) if (s.idx[i]) out[i] = pal[s.idx[i] - 1u];
    } else {
        for (int k = 0; k < of::kSuitCount; ++k)
            for (int y = 4 + k * 5; y < 8 + k * 5; ++y) for (int x = 4; x < 20; ++x) out[std::size_t(y * 24 + x)] = pal[std::size_t(of::kSuitFirst + k)];
    }
}

std::filesystem::path outfit_sprite_path() { return std::filesystem::path(g_data_dir) / L"outfit-sprite.bin"; }
// "OSP2": a capture cache only, invalidated so older shadowed/garbage sprites
// are not shown until a clean one is captured.
constexpr std::uint32_t kOutfitSpriteMagic = 0x3250534fu;
void load_outfit_sprites() {
    if (g_data_dir.empty()) return;
    std::ifstream in(outfit_sprite_path(), std::ios::binary);
    std::uint32_t magic = 0;
    if (!in.read(reinterpret_cast<char*>(&magic), sizeof magic) || magic != kOutfitSpriteMagic) return;
    for (auto& s : g_outfit_sprite) {
        char v = 0;
        if (!in.get(v) || !in.read(reinterpret_cast<char*>(s.idx.data()), std::streamsize(s.idx.size()))) { s = {}; continue; }
        int n = 0;
        for (auto c : s.idx) n += c != 0;
        s.valid = v == 1 && n >= 120 && n <= 700;
    }
}
void save_outfit_sprites() {
    if (g_data_dir.empty()) return;
    std::ofstream o(outfit_sprite_path(), std::ios::binary | std::ios::trunc);
    o.write(reinterpret_cast<const char*>(&kOutfitSpriteMagic), sizeof kOutfitSpriteMagic);
    for (const auto& s : g_outfit_sprite) { o.put(s.valid ? 1 : 0); o.write(reinterpret_cast<const char*>(s.idx.data()), std::streamsize(s.idx.size())); }
}

// Outfit preview card: the contestant at 4x in the selected suit on a studio plate.
void outfit_preview_card(const Machine& m, int p, std::vector<std::uint32_t>& px, int& cw, int& ch) {
    namespace of = stv::host::outfit;
    constexpr int kScale = 4, kPad = 8;
    cw = 24 * kScale + kPad * 2; ch = 40 * kScale + kPad * 2;
    px.assign(std::size_t(cw) * ch, 0x1a0726u);
    for (int x = 0; x < cw; ++x) for (int t = 0; t < 2; ++t) { px[std::size_t(t * cw + x)] = 0xffd23au; px[std::size_t((ch - 1 - t) * cw + x)] = 0xffd23au; }
    for (int y = 0; y < ch; ++y) for (int t = 0; t < 2; ++t) { px[std::size_t(y * cw + t)] = 0xffd23au; px[std::size_t(y * cw + cw - 1 - t)] = 0xffd23au; }
    static std::vector<std::uint32_t> sprite;
    outfit_sprite_rgb(m, p, g_settings.outfit[std::size_t(p & 1)], 0x1a0726u, sprite);
    for (int y = 0; y < 40; ++y)
        for (int x = 0; x < 24; ++x)
            for (int j = 0; j < kScale; ++j) for (int i = 0; i < kScale; ++i)
                px[std::size_t((kPad + y * kScale + j) * cw + kPad + x * kScale + i)] = sprite[std::size_t(y * 24 + x)];
}
void build_software_frame(const Machine& m) {
    g_frame_width = stv::gsp::scene_view_width(m);
    g_pixels.resize(std::size_t(g_frame_width) * VIS_H);
    // The CPU fallback has no ray-traced shadows to replace the retail blob
    // shadows, so it always shows the untouched arcade frame.
    const auto& frame = m.frame;
    const auto& pens = display_pens(m);
    for (int y = 0; y < VIS_H; ++y) {
        const u16* src = &frame[std::size_t(y + VIS_MINY) * m.vram_w + VIS_MINX];
        u32* dst = &g_pixels[std::size_t(y) * g_frame_width];
        for (int x = 0; x < g_frame_width; ++x) dst[x] = pens[src[x] & 0x0fff];
    }
    stv::host::extend_title(g_pixels,g_frame_width,m.enhanced,
                           game_scene_state(m)==0x30 && scene_background(m)==0xffea56d0u);
}

// Menu backdrop from the live machine's last completed frame (547x256 RGB),
// empty when the game has not drawn a visible frame yet.
// Menu artwork comes only from the player's ROM: a private machine boots the
// retail program in the background (no sound board, no presentation) until the
// title page has faded in, and keeps that 410x256 frame. Nothing is shipped.
// Booth monitor feed atlas: kMenuFeedCols x kMenuFeedRows tiles of 547x256.
// After the captured frames come kMenuLeaderSlots tiles for the widescreen
// leaderboard's top ten, then kMenuPhraseSlots catch-phrase cards
// (resident_menu.hlsl FEED_ROWS, LEADER_SLOT0 and PHRASE_SLOT0 must match).
constexpr int kMenuFeedCols = 8, kMenuFeedRows = 8, kMenuFeedSlots = kMenuFeedCols * kMenuFeedRows;
constexpr int kMenuLeaderSlots = 10, kMenuPhraseSlots = 16;
constexpr int kMenuFrameSlots = kMenuFeedSlots - kMenuLeaderSlots - kMenuPhraseSlots;
constexpr int kMenuPhraseSlot0 = kMenuFrameSlots + kMenuLeaderSlots;
static_assert(kMenuFrameSlots == 38 && kMenuPhraseSlot0 == 48, "resident_menu.hlsl slot layout");
struct MenuTitle {
    std::mutex lock;
    std::vector<u32> pixels;          // 547x256, native page centred
    // Further distinct attract-mode frames (arena rooms, demo gameplay) for
    // the booth monitors; same 547x256 layout. Never shipped, never saved.
    std::vector<std::vector<u32>> extras;
    std::atomic<int> extra_count{0};
    std::atomic<bool> ready{false}, stop{false};
    std::atomic<HWND> notify_wnd{nullptr};
    std::thread worker;
    ~MenuTitle() { stop = true; if (worker.joinable()) worker.join(); }
} g_menu_title;

void capture_menu_title(std::filesystem::path rom) {
    g_menu_title.worker = std::thread([rom] {
        auto m = std::make_unique<Machine>();
        std::string error;
        if (!stv::gsp::load_imported_roms(*m, rom, error)) return;
        m->reset();
        u32 pc = m->reset_vector();
        bool frame_done = false;
        m->on_vblank = [&] { frame_done = true; m->run_until_cycle = m->c.cyc; m->recompute_next_event(); };
        for (unsigned frame = 0; frame < 4000 && !m->stop && !g_menu_title.stop; ++frame) {
            frame_done = false;
            m->run_until_cycle = ~0ull;
            m->recompute_next_event();
            while (!frame_done && !m->stop && !g_menu_title.stop) pc = stv::gsp::l8_run(*m, pc, m->c.cyc + 1000000);
            if (game_scene_state(*m) != 0x30 || scene_background(*m) != 0xffea56d0u) continue;
            std::vector<u32> page(std::size_t(VIS_W) * VIS_H);
            std::size_t lit = 0;
            for (int y = 0; y < VIS_H; ++y)
                for (int x = 0; x < VIS_W; ++x) {
                    const u32 c = m->pens[m->frame[std::size_t(y + VIS_MINY) * m->vram_w + VIS_MINX + x] & 0x0fff] & 0xffffffu;
                    page[std::size_t(y) * VIS_W + x] = c;
                    lit += c != 0;
                }
            if (lit < page.size() * 6 / 10) continue;   // wait until the fade-in completes
            int width = VIS_W;
            stv::host::extend_title(page, width, true);
            {
                std::lock_guard guard(g_menu_title.lock);
                g_menu_title.pixels = std::move(page);
            }
            g_menu_title.ready = true;
            if (HWND wnd = g_menu_title.notify_wnd.load(std::memory_order_acquire)) PostMessageW(wnd, WM_APP + 12, 0, 0);
            break;
        }
        if (!g_menu_title.ready) return;
        // Keep running the attract sequence at low priority and keep frames
        // that are well lit and differ from every kept frame. Once the attract
        // loop has given what it has, this private machine (never saved, no
        // sound board, no CMOS write-back) coins up two contestants and a bot
        // plays, so the booth monitors also carry live studio floor action.
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);
        std::vector<std::array<int, 48>> signatures;
        unsigned last_kept = 0;
        bool playing = false;
        unsigned join_frame[2]{}, bot_hold = 0;
        u32 bot[2]{};
        u32 bot_seed = 0x9e3779b9u;
        auto bot_rand = [&] { bot_seed ^= bot_seed << 13; bot_seed ^= bot_seed >> 17; bot_seed ^= bot_seed << 5; return bot_seed; };
        // MAME smashtv IN0 nibbles: up, down, left, right (move low, fire high)
        static constexpr u32 kDirs[9] = {0, 1, 2, 4, 8, 1 | 4, 1 | 8, 2 | 4, 2 | 8};
        for (unsigned frame = 0; frame < 120000 && !m->stop && !g_menu_title.stop &&
                                 g_menu_title.extra_count < kMenuFrameSlots - 1; ++frame) {
            if (!playing && (g_menu_title.extra_count >= 16 || frame >= 24000)) playing = true;
            if (playing) {
                if (bot_hold == 0) {
                    bot_hold = 25 + bot_rand() % 50;
                    for (auto& b : bot) b = kDirs[bot_rand() % 9] | (kDirs[1 + bot_rand() % 8] << 4);
                } else --bot_hold;
                stv::net::PlayerInput in[2]{};
                for (int p = 0; p < 2; ++p) {
                    if (stv::host::player_active(*m, p)) { join_frame[p] = 0; in[p] = bot[p]; continue; }
                    const auto pulse = stv::host::join_pulse(join_frame[p]++ % 120);
                    in[p] = (pulse.coin ? 0x100u : 0u) | (pulse.start ? 0x200u : 0u);
                }
                stv::net::apply_inputs(*m, in[0], in[1]);
            }
            frame_done = false;
            m->run_until_cycle = ~0ull;
            m->recompute_next_event();
            while (!frame_done && !m->stop && !g_menu_title.stop) pc = stv::gsp::l8_run(*m, pc, m->c.cyc + 1000000);
            if (frame - last_kept < (playing ? 90u : 150u) || frame % 10) continue;
            if (game_scene_state(*m) == 0x30 && scene_background(*m) == 0xffea56d0u) continue;
            std::vector<u32> page(std::size_t(VIS_W) * VIS_H);
            std::size_t lit = 0;
            for (int y = 0; y < VIS_H; ++y)
                for (int x = 0; x < VIS_W; ++x) {
                    const u32 c = m->pens[m->frame[std::size_t(y + VIS_MINY) * m->vram_w + VIS_MINX + x] & 0x0fff] & 0xffffffu;
                    page[std::size_t(y) * VIS_W + x] = c;
                    lit += c != 0;
                }
            if (lit < page.size() * 45 / 100) continue;
            std::array<int, 48> sig{};
            for (int i = 0; i < 48; ++i) {
                const u32 c = page[std::size_t((i / 8) * 40 + 20) * VIS_W + (i % 8) * 50 + 25];
                sig[std::size_t(i)] = int((c >> 16) & 255) + int((c >> 8) & 255) + int(c & 255);
            }
            bool distinct = true;
            for (const auto& old : signatures) {
                int diff = 0;
                for (int i = 0; i < 48; ++i) diff += std::abs(sig[std::size_t(i)] - old[std::size_t(i)]) > 60;
                if (diff < (playing ? 12 : 20)) { distinct = false; break; }
            }
            if (!distinct) continue;
            signatures.push_back(sig);
            last_kept = frame;
            int width = VIS_W;
            stv::host::extend_title(page, width, true);
            {
                std::lock_guard guard(g_menu_title.lock);
                g_menu_title.extras.push_back(std::move(page));
            }
            ++g_menu_title.extra_count;
        }
    });
}

// One booth-monitor card for the widescreen leaderboard: rank, initials and
// score in the ROM's RD15/RD7 fonts on black (the shader keys black out and
// draws its own backdrop, shadow and shine). 547x256, native 410 columns centred.
std::vector<u32> render_leader_card(int rank, const std::string& name, std::uint64_t score) {
    std::vector<u32> out(std::size_t(547) * 256, 0);
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = 547; bi.bmiHeader.biHeight = -256;
    bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32; bi.bmiHeader.biCompression = BI_RGB;
    HDC dc = CreateCompatibleDC(nullptr);
    void* bits = nullptr;
    HBITMAP bmp = dc ? CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0) : nullptr;
    if (!bmp || !bits) { if (bmp) DeleteObject(bmp); if (dc) DeleteDC(dc); return out; }
    HGDIOBJ old = SelectObject(dc, bmp);
    std::memset(bits, 0, out.size() * 4);
    SetStretchBltMode(dc, COLORONCOLOR);
    const COLORREF black = RGB(0, 0, 0);
    const COLORREF medal = rank == 1 ? RGB(255, 212, 78) : rank == 2 ? RGB(214, 224, 232) :
                           rank == 3 ? RGB(232, 150, 80) : RGB(106, 204, 221);
    std::string initials = name.empty() ? std::string("???") : name;
    for (char& c : initials) if (c >= 'a' && c <= 'z') c = char(c - 'a' + 'A');
    // Three centred bands inside the bulb border: rank, initials, score.
    // The score uses the large font too so it stays readable on a far monitor.
    g_menu_font.draw(dc, {68 + 110, 26, 478 - 110, 80}, "#" + std::to_string(rank), true, medal, black, DT_CENTER);
    g_menu_font.draw(dc, {68 + 40, 88, 478 - 40, 166}, initials, true, RGB(240, 244, 242), black, DT_CENTER);
    g_menu_font.draw(dc, {68 + 30, 176, 478 - 30, 226}, stv::host::leaderboard_score_text(score), true,
                     RGB(255, 212, 78), black, DT_CENTER);
    GdiFlush();
    std::memcpy(out.data(), bits, out.size() * 4);
    for (auto& px : out) px &= 0xffffffu;
    SelectObject(dc, old);
    DeleteObject(bmp);
    DeleteDC(dc);
    return out;
}

// The host's catch phrases for the booth monitors, one card each.
constexpr const char* kMenuPhrases[] = {
    "BIG MONEY!", "BIG PRIZES!", "I LOVE IT!", "I'D BUY THAT|FOR A DOLLAR!", "GOOD LUCK!",
    "YOU'LL|NEED IT!", "TOTAL|CARNAGE!", "BIG MONEY!|BIG PRIZES!|I LOVE IT!",
    "GOOD LUCK!|YOU'LL NEED IT!", "TOTAL CARNAGE!|I LOVE IT!", "BONUS|PRIZES!", "SMASH TV!",
};
static_assert(std::size(kMenuPhrases) <= std::size_t(kMenuPhraseSlots));

// One catch-phrase card in the ROM's RD15 font, a line per '|'. Same 547x256
// tile layout as the leader cards, but the shader paints the lettering itself:
// red carries the ink mask and green the vertical position inside each line
// (0 top, 255 bottom) for its chrome gradient.
std::vector<u32> render_phrase_card(const std::string& phrase) {
    std::vector<u32> out(std::size_t(547) * 256, 0);
    std::vector<std::string> lines;
    for (std::size_t at = 0;;) {
        const std::size_t nl = phrase.find('|', at);
        lines.push_back(phrase.substr(at, nl == std::string::npos ? std::string::npos : nl - at));
        if (nl == std::string::npos) break;
        at = nl + 1;
    }
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = 547; bi.bmiHeader.biHeight = -256;
    bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32; bi.bmiHeader.biCompression = BI_RGB;
    HDC dc = CreateCompatibleDC(nullptr);
    void* bits = nullptr;
    HBITMAP bmp = dc ? CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0) : nullptr;
    if (!bmp || !bits) { if (bmp) DeleteObject(bmp); if (dc) DeleteDC(dc); return out; }
    HGDIOBJ old = SelectObject(dc, bmp);
    std::memset(bits, 0, out.size() * 4);
    const int n = int(lines.size());
    const int band = std::min(72, 188 / std::max(n, 1)), top = 128 - band * n / 2;
    std::vector<RECT> rects;
    for (int i = 0; i < n; ++i) {
        rects.push_back({68 + 34, top + i * band + 4, 478 - 34, top + (i + 1) * band - 4});
        g_menu_font.draw(dc, rects.back(), lines[std::size_t(i)], true, RGB(255, 255, 255), RGB(0, 0, 0), DT_CENTER);
    }
    GdiFlush();
    std::memcpy(out.data(), bits, out.size() * 4);
    for (const RECT& r : rects) {
        int y0 = r.bottom, y1 = r.top - 1;
        for (int y = r.top; y < r.bottom; ++y)
            for (int x = r.left; x < r.right; ++x)
                if (out[std::size_t(y) * 547 + x] & 0xffffffu) { y0 = std::min(y0, y); y1 = std::max(y1, y); break; }
        for (int y = y0; y <= y1; ++y) {
            const u32 g = u32(255 * (y - y0) / std::max(y1 - y0, 1));
            for (int x = r.left; x < r.right; ++x) {
                u32& px = out[std::size_t(y) * 547 + x];
                px = (px & 0xffffffu) ? (0xff0000u | (g << 8)) : 0;
            }
        }
    }
    SelectObject(dc, old);
    DeleteObject(bmp);
    DeleteDC(dc);
    return out;
}

std::vector<u32> build_menu_backdrop(const Machine& m) {
    if (m.frame.size() < std::size_t(VIS_MINY + VIS_H) * m.vram_w || m.pens.size() != 0x1000) return {};
    int width = std::min(int(stv::gsp::scene_view_width(m)), 547);
    std::vector<u32> pixels(std::size_t(width) * VIS_H);
    bool drawn = false;
    for (int y = 0; y < VIS_H; ++y) {
        const u16* src = &m.frame[std::size_t(y + VIS_MINY) * m.vram_w + VIS_MINX];
        for (int x = 0; x < width; ++x) {
            const u32 c = m.pens[src[x] & 0x0fff] & 0xffffffu;
            pixels[std::size_t(y) * width + x] = c;
            drawn = drawn || c;
        }
    }
    if (!drawn) return {};
    if (width == VIS_W) stv::host::extend_title(pixels, width, true);
    if (width != 547) {           // a narrower native page: centre it
        std::vector<u32> wide(std::size_t(547) * VIS_H);
        const int x0 = (547 - width) / 2;
        for (int y = 0; y < VIS_H; ++y)
            std::copy_n(pixels.data() + std::size_t(y) * width, width, wide.data() + std::size_t(y) * 547 + x0);
        pixels.swap(wide);
    }
    return pixels;
}

// Each menu paint reused to copy (or rebuild) a 560 KB image. Keep one copy
// until the ROM title arrives or the live frame changes.
const std::vector<u32>& menu_backdrop(const Machine& m) {
    static std::vector<u32> cached;
    static u64 revision = ~0ull;
    static bool title = false;
    if (g_menu_title.ready) {
        if (!title) {
            std::lock_guard guard(g_menu_title.lock);
            cached = g_menu_title.pixels;
            title = true;
        }
        return cached;
    }
    if (revision != g_pixel_revision) {
        cached = build_menu_backdrop(m);
        revision = g_pixel_revision;
    }
    return cached;
}

stv::host::CameraMotion g_camera;
float g_camera_phase = 1.0f;
float g_prev_camera_trauma = 0.0f;
float g_prev_zoom_punch = 0.0f;
stv::host::FrameClock* g_sim_clock = nullptr;   // presentation phase source (set at startup)
void refresh_presentation_phase();
bool smooth_motion();

// Widescreen aim crosshair (docs/CROSSHAIR_SPEC.md): host presentation only,
// captured with the presented frame like g_frame_width.
stv::host::crosshair::Style g_crosshair_style = stv::host::crosshair::kDefaultStyle;
std::array<stv::host::crosshair::Tracker, 2> g_crosshair{};
std::array<stv::host::crosshair::Pivot, 2> g_crosshair_pivot{};   // torso of the presented game frame
std::array<std::array<float, 4>, 2> g_crosshair_motion{};         // torso presentation_motion {dx,dy,frames,age}

// Widescreen game show (docs/GAME_SHOW_SPEC.md): one keyed game-pixel canvas,
// drawn at game-frame rate in present_frame and blitted by dirty tiles in paint.
stv::host::show::EventLog g_show_log;
stv::host::show::GameShow g_show;
stv::host::show::Replay g_replay;          // corner monitor: fallback without the GPU presenter or online
stv::host::show::BigReplay g_big_replay;   // room-clear replay: game paused, centre window, enhanced frames
stv::host::show::Frame g_show_last_frame;  // redrawn on host time while the replay holds the show
double g_big_replay_ms = 0, g_big_show_acc = 0;
stv::host::AchievementToastQueue g_ach_toasts;   // unlock cards, one at a time, under the P1 pickup card
bool g_show_live = false;                         // arena play on screen (achievement cards wait otherwise)
bool g_ach_room_over = false;                     // room cleared (last kill / exit arrow): queued unlock cards may play
stv::host::show::Canvas g_show_canvas;
stv::host::MenuSfx g_menu_sfx;                    // menu navigation ticks (speaker copy only)
// Main menu idle: the HUD fades out after kMenuIdleMs without input so the
// booth scene shows clearly; the first key or button brings it straight back.
constexpr ULONGLONG kMenuIdleMs = 5000, kMenuFadeMs = 700;
ULONGLONG g_menu_input_tick = 0;
float menu_hud_alpha(ULONGLONG now) {
    if (!g_mode_menu || !g_menu_input_tick || now < g_menu_input_tick + kMenuIdleMs) return 1.f;
    return 1.f - std::min(1.f, float(now - g_menu_input_tick - kMenuIdleMs) / float(kMenuFadeMs));
}
stv::host::KillTick g_kill_tick;                  // enemy-death tick (speaker copy only)
stv::host::PickupChime g_pickup_chime;            // item pickup jingle (speaker copy only)
stv::host::LeaderboardToastQueue g_lb_toasts;     // global leaderboard cards (between rounds only)
stv::host::PickupChime g_lb_jingle;               // their fanfare (speaker copy only)
bool g_lb_window = true;                          // no round in progress: between rooms, game over, attract
HDC g_show_dc = nullptr;
HBITMAP g_show_bitmap = nullptr;
HGDIOBJ g_show_old_bitmap = nullptr;

void destroy_show_canvas() {
    if (g_show_dc) {
        if (g_show_old_bitmap) { SelectObject(g_show_dc, g_show_old_bitmap); g_show_old_bitmap = nullptr; }
        if (g_show_bitmap) { DeleteObject(g_show_bitmap); g_show_bitmap = nullptr; }
        DeleteDC(g_show_dc);
        g_show_dc = nullptr;
    }
    g_show_canvas.bind(nullptr, 0, 0);
}

bool show_canvas(int width, int height) {
    if (g_show_dc && g_show_canvas.w == width && g_show_canvas.h == height) return true;
    if (!g_show_dc) g_show_dc = CreateCompatibleDC(nullptr);
    if (!g_show_dc) return false;
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = width;
    bi.bmiHeader.biHeight = -height;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    void* bits = nullptr;
    HBITMAP bitmap = CreateDIBSection(g_show_dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!bitmap || !bits) { if (bitmap) DeleteObject(bitmap); g_show_canvas.bind(nullptr, 0, 0); return false; }
    HGDIOBJ prev = SelectObject(g_show_dc, bitmap);
    if (!g_show_old_bitmap) g_show_old_bitmap = prev;
    if (g_show_bitmap) DeleteObject(g_show_bitmap);
    g_show_bitmap = bitmap;
    g_show_canvas.bind(static_cast<std::uint32_t*>(bits), width, height);
    return true;
}

int mx_ = -1, my_ = -1;   // replay monitor position while it plays

stv::host::show::Options show_options() {
    return {g_settings.score_popups, g_settings.room_clear_show, g_settings.prize_bursts,
            g_settings.instant_replay, g_settings.reduce_flashing, g_settings.announcer, g_settings.item_names,
            {player_character(0), player_character(1)}};
}

// The paused room-clear replay needs the GPU presenter's frame ring; online
// play cannot pause, and scripted runs keep their fixed timing.
bool big_replay_path();   // defined after g_net
bool ym_async_allowed();  // defined after g_net
void start_replay_audio();
void replay_audio(double ms, bool audio);

// While the replay holds: confetti on host time (60 Hz) and the window labels.
void big_replay_tick(bool audio) {
    const double t = host_ms();
    const double dt = std::clamp(t - g_big_replay_ms, 0.0, 50.0);
    g_big_replay_ms = t;
    const double before = g_big_replay.cursor();
    g_big_replay.advance(dt, 1.0 / stv::host::FrameClock::kSeconds);
    if (g_big_replay.state() == stv::host::show::BigReplay::State::Playing && !g_replay_cued_play) {
        g_replay_cued_play = true; g_replay_sound.riser();
    }
    if (g_big_replay.in_slow() && !g_replay_cued_slow) {
        g_replay_cued_slow = true; g_replay_sound.drop();
    }
    g_big_replay.kills_between(before, g_big_replay.cursor(), [](float x, int fw) {
        g_replay_sound.zing(fw > 0 ? std::clamp(x / float(fw) * 2.f - 1.f, -1.f, 1.f) * .8f : 0.f);
    });
    replay_audio(dt, audio);
    g_big_show_acc = std::min(g_big_show_acc + dt, 200.0);
    while (g_big_show_acc >= 1000.0 / 60.0) { g_big_show_acc -= 1000.0 / 60.0; g_show.hold_tick(); }
    if (g_big_replay.finished()) g_show.hold(false);   // the stats banner runs once the window is gone
    if (!show_canvas(g_frame_width, VIS_H)) return;
    g_show_canvas.begin();
    g_show.render(g_show_canvas, g_show_last_frame, show_options());
    g_big_replay.render_labels(g_show_canvas, g_settings.reduce_flashing);
}

// Stable label anchor for a live player. The torso bounding-box centre moves
// whenever the animation cel changes size, so labels pinned to it bounce. The
// retail animation point (NDSP1.ASM GETANIXY/GANIOF: OXVAL/OYVAL + image
// IANIOFF, H/V-flip mirrored, IROM-or-above offsets read as 0) stays fixed to
// the body across cels. The label keeps its usual torso-centre placement
// through a per-player offset captured once while the player stays valid.
struct ShowAnchor { bool valid = false; int dx = 0, dy = 0; };
std::array<ShowAnchor, 2> g_show_anchor{};

bool torso_anim_point(const Machine& m, std::uint32_t torso, int& x, int& y) {
    auto word = [&](std::uint32_t a, bool& ok) -> std::uint32_t {
        if (a - 0x01000000u < 0x00100000u && ((a - 0x01000000u) >> 4) < m.ram.size()) return m.ram[(a - 0x01000000u) >> 4];
        if (a >= 0xFF800000u && ((a - 0xFF800000u) >> 4) < m.prog.size()) return m.prog[(a - 0xFF800000u) >> 4];
        ok = false; return 0;
    };
    bool ok = true;
    const std::uint32_t img = word(torso + 0x130, ok) | (word(torso + 0x140, ok) << 16);
    if (!ok || (img & 15)) return false;
    const std::uint32_t off = word(img + 0x20, ok) | (word(img + 0x30, ok) << 16);
    if (!ok) return false;
    int ax = std::int16_t(off & 0xffff), ay = std::int16_t(off >> 16);
    if (std::int32_t(off) >= 0x02000000) ax = ay = 0;   // GANIOF: CMPI IROM -> CLR
    const int w = int(word(torso + 0xf0, ok)), h = int(word(torso + 0x100, ok)), flags = int(word(torso + 0xb0, ok));
    if (flags & 0x10) ax = w - 1 - ax;   // B_FLIPH
    if (flags & 0x20) ay = h - 1 - ay;   // B_FLIPV
    x = int(std::int16_t(word(torso + 0x70, ok))) + ax;
    y = int(std::int16_t(word(torso + 0x90, ok))) + ay;
    return ok;
}

// torso_pivot moved onto the animation point (offset `a` captured on first sight).
stv::host::crosshair::Pivot stable_pivot(const Machine& m, int p, int cam_x, int cam_y, ShowAnchor& a) {
    auto pivot = stv::host::crosshair::torso_pivot(m.ram, p, cam_x, cam_y);
    int ax = 0, ay = 0;
    if (!pivot.valid || !torso_anim_point(m, pivot.torso, ax, ay)) { a.valid = false; return pivot; }
    ax -= cam_x; ay -= cam_y;
    if (!a.valid) a = {true, pivot.x - ax, pivot.y - ay};   // keep the torso-centre look
    pivot.x = ax + a.dx; pivot.y = ay + a.dy;
    return pivot;
}
std::array<ShowAnchor, 2> g_crosshair_anchor{};

void update_show(const Machine& m, const stv::host::EffectScene& scene, bool use_presentation_rows = true) {
    namespace sh = stv::host::show;
    namespace ch = stv::host::crosshair;
    static std::uint32_t replay_room = 0;
    {   // Leaderboard cards wait for a break: outside arena play, or once the exit arrow is up.
        sh::Frame room;
        sh::observe_ram(m.ram, room);
        g_lb_window = !(scene.in_arena && game_scene_state(m) == 0x10) || room.exit_open;
        // Unlock cards never play mid-round: they queue until the room is over.
        static std::uint32_t ach_room = 0; static bool ach_live = false;
        const bool live = scene.in_arena && game_scene_state(m) == 0x10;
        if (live && (!ach_live || room.room != ach_room)) {
            g_ach_room_over = false; ach_room = room.room;
            if (auto* card = g_ach_toasts.front()) card->age_ms = 0;   // an interrupted card replays in full
        }
        if (live && room.exit_open) g_ach_room_over = true;
        ach_live = live;
    }
    if (!show_canvas(g_frame_width, VIS_H)) return;
    g_show_canvas.begin();
    const sh::Options o = show_options();
    sh::Frame f;
    f.frame = m.frame_number; f.width = g_frame_width; f.height = VIS_H;
    if (!m.enhanced) {
        g_show.reset(); g_replay.reset(); g_show_log.reset(); g_big_replay.reset();
        g_resident_effects.replay_record(false, 0);
        g_show_live = true;
        return;
    }
    sh::observe_ram(m.ram, f);
    f.live = scene.in_arena && game_scene_state(m) == 0x10;
    for (int p = 0; p < 2; ++p) {
        const auto pivot = stable_pivot(m, p, f.camera_x, f.camera_y, g_show_anchor[std::size_t(p)]);
        f.player[p] = pivot.valid; f.px[p] = pivot.x; f.py[p] = pivot.y;
    }
    // Score panels: leftmost belongs to P1, rightmost to P2.
    for (const auto& part : scene.hud) {
        if (!part.scorePanel) continue;
        const sh::Box b{int(part.x), int(part.y), int(part.w), int(part.h), true};
        if (!f.panel[0].valid || b.x < f.panel[0].x) f.panel[0] = b;
        if (!f.panel[1].valid || b.x + b.w > f.panel[1].x + f.panel[1].w) f.panel[1] = b;
    }
    if (f.panel[0].valid && f.panel[1].valid && f.panel[0].x == f.panel[1].x) f.panel[1].valid = false;
    g_show_log.take(f);
    if (g_settings.kill_tick && f.live && !f.kills.empty()) {   // one quiet tick per enemy death
        unsigned order = 0;
        for (const auto& k : f.kills) {
            const float sx = k.x - float(f.camera_x);
            g_kill_tick.trigger(f.width > 0 ? sx / float(f.width) * 2.f - 1.f : 0.f, order++);
        }
    }
    {   // Widescreen scoring owner: chains, room-clear breakdown, par, money room, season.
        const auto& r = m.score_report;
        for (int p = 0; p < 2; ++p) {
            f.chain_frame[p] = r.chain_frame[p]; f.chain_kills[p] = r.chain_kills[p]; f.chain_bonus[p] = int(r.chain_bonus[p]);
            f.bonus_nodeath[p] = int(r.nodeath[p]); f.bonus_fast[p] = int(r.fast[p]); f.bonus_chain[p] = int(r.chain_room[p]);
        }
        f.report_frame = r.clear_frame;
        if (m.skill.room_start && m.frame_number >= m.skill.room_start) {
            f.par = int(1800 + std::uint64_t(m.skill.room_budget) * 12);
            f.elapsed = int(std::min<std::uint64_t>(m.frame_number - m.skill.room_start, 1u << 30));
        }
        f.money = stv::gsp::enhanced_money_room(m);
        f.season = int(stv::gsp::enhanced_season(m));
    }
    const bool cleared = g_show.step(f, o);
    if (cleared) g_ach_room_over = true;   // last kill: start the unlock cards
    if (cleared) {   // personal-best split for this room
        long long total = 0; int players = 0;
        for (int p = 0; p < 2; ++p) if (f.score[p] >= 0 && f.player[p]) { total += f.score[p]; ++players; }
        if (players) {
            const auto [delta, had] = g_room_splits.record(stv::host::RoomSplits::key(f.season, f.room, players > 1), total);
            g_show.set_split(delta, had);
        }
    }
    const bool room_changed = f.live && f.room != replay_room;
    if (f.live) replay_room = f.room;
    const bool big = big_replay_path();
    const bool replay_enabled = o.replay && !sh::replay_boss_room(f.room);
    if (big) {
        g_replay.step(f.frame, room_changed, false);
        g_resident_effects.replay_record(replay_enabled && f.live, f.frame);
        if (replay_enabled && (f.live || cleared)) g_big_replay.record(f);
        {   // Pin the room's best kill cluster into the presenter's clip ring.
            if (g_big_replay.take_clip_clear()) {
                g_resident_effects.replay_clip_clear();
                g_replay_sfx.unpin();
            }
            std::uint64_t pin_from = 0, pin_to = 0, first_kill = 0;
            if (g_big_replay.pin_wanted(pin_from, pin_to, first_kill) &&
                g_resident_effects.replay_newest() >= pin_to &&
                g_resident_effects.replay_pin(pin_from, pin_to, first_kill)) {
                g_replay_sfx.pin(pin_from, pin_to);   // the clip keeps its gunfire too
                g_big_replay.pin_done(pin_from);
            }
        }
        g_big_replay.set_money(f.money);
        // Room over: the replay opens at once with the confetti volley; the stats
        // banner and call-outs wait until it closes.
        if (cleared && replay_enabled && g_big_replay.start(f.frame, g_resident_effects.replay_oldest(),
                g_resident_effects.replay_newest(), f.width, f.height)) {
            g_show.hold(true); g_big_replay_ms = host_ms(); g_big_show_acc = 0;
            start_replay_audio();
        }
    } else {
        g_resident_effects.replay_record(false, 0);
        if (cleared && replay_enabled) g_replay.trigger(f.frame);
        g_replay.step(f.frame, room_changed, o.replay);
    }
    g_show.render(g_show_canvas, f, o);
    if (g_big_replay.active()) g_big_replay.render_labels(g_show_canvas, g_settings.reduce_flashing);
    if (!big && g_replay.playing()) {   // the monitor stays put while it is on screen
        if (mx_ < 0) { mx_ = (f.width - (g_replay.tw + 8)) / 2; my_ = f.height - (g_replay.th + 8) - 8; }   // bottom centre
        g_replay.render(g_show_canvas, mx_, my_, f.frame, g_settings.reduce_flashing);
    } else mx_ = -1;
    if (!big && replay_enabled && f.live && !g_replay.playing() && use_presentation_rows) {
        const int view = std::min(int(stv::gsp::scene_view_width(m)), g_frame_width);
        const auto& src = m.presentation_frame.empty() ? m.frame : m.presentation_frame;
        const std::size_t start = std::size_t(VIS_MINY) * m.vram_w + VIS_MINX;
        if (VIS_MINX + view <= int(m.vram_w) && start + std::size_t(VIS_H - 1) * m.vram_w + view <= src.size())
            g_replay.capture(f.frame, src.data() + start, int(m.vram_w), view, VIS_H, display_pens(m), g_show_canvas, &f);
    }
    g_show_last_frame = std::move(f);
    g_show_live = g_show_last_frame.live;
}

void update_crosshair(const Machine& m, const stv::host::EffectScene& scene) {
    namespace ch = stv::host::crosshair;
    static std::array<u64, 2> last_shot{};
    g_crosshair_pivot = {};
    g_crosshair_motion = {{{0.f, 0.f, 1.f, 0.f}, {0.f, 0.f, 1.f, 0.f}}};
    const bool live = m.enhanced && scene.in_arena && game_scene_state(m) == 0x10 &&
                      g_crosshair_style != ch::Style::Off;
    for (int p = 0; p < 2; ++p) {
        auto& t = g_crosshair[p];
        auto& anchor = g_crosshair_anchor[std::size_t(p)];
        if (!live) anchor.valid = false;
        const auto pivot = live ? stable_pivot(m, p, scene.camera_x, scene.camera_y, anchor) : ch::Pivot{};
        if (!pivot.valid) { t.reset(); continue; }
        g_crosshair_pivot[p] = pivot;
        if (!m.presentation_motion.empty() && pivot.torso >= object_pool_base) {
            const u32 at = pivot.torso - object_pool_base;
            if (at < object_slots * object_stride && at % object_stride == 0) {
                const std::size_t idx = std::size_t(at / object_stride) + 1;
                if (idx < m.presentation_motion.size()) g_crosshair_motion[p] = m.presentation_motion[idx];
            }
        }
        if (last_shot[p] > m.frame_number) last_shot[p] = 0;   // reset or rollback rewound time
        bool shot = false;
        u64 newest = last_shot[p];
        for (const auto& marker : m.muzzle_markers) {
            if (marker.torso != pivot.torso) continue;
            if (marker.frame > last_shot[p]) shot = true;
            newest = std::max<u64>(newest, marker.frame);
        }
        last_shot[p] = newest;
        double angle = 0;
        const u16 input = m.aim_inputs[p];
        const bool aiming = (input >> 10) && ch::aim_angle(input, angle);
        t.step(aiming, angle, shot);
    }   // placed and drawn per paint (paint_crosshair), not per game frame
}

void present_frame(const Machine& m, bool use_presentation_rows = true) {
    const int width = stv::gsp::scene_view_width(m);
    const bool wide = m.enhanced && width == VIS_W;
    const bool title = wide && game_scene_state(m)==0x30 && scene_background(m)==0xffea56d0u;
    g_frame_width = wide ? 547 : width;
    auto scene = stv::host::observe_effect_scene(m.ram, m.frame_number, g_frame_width, VIS_H,
                                                g_settings.enhance || g_settings.hardware_rt || g_settings.room_cinema);
    {
        // Pan with the camera the shown picture was drawn against; the RAM
        // camera runs two video frames ahead of the beam. Observe reads only
        // the frame, arena flag, width and camera, so swap the two camera values
        // in place instead of deep-copying the whole scene for this call.
        const int ram_x = scene.camera_x, ram_y = scene.camera_y;
        if (m.presentation_camera.valid) { scene.camera_x = m.presentation_camera.x; scene.camera_y = m.presentation_camera.y; }
        g_camera.observe(scene);
        scene.camera_x = ram_x; scene.camera_y = ram_y;
    }
    update_crosshair(m, scene);
    capture_outfit_sprite(m);
    update_show(m, scene, use_presentation_rows);
    for (auto& obj : scene.objects) {
        if (obj.kind != stv::host::EffectKind::Projectile && obj.kind != stv::host::EffectKind::EnemyShot) continue;
        float x = 0, y = 0;
        if (!stv::host::firing_point(m, obj, scene.camera_x, scene.camera_y, x, y)) continue;
        obj.raster_muzzle=m.spawn_anchor[(obj.slot-object_pool_base)/object_stride].raster_muzzle;
        obj.barrel = true;
        obj.muzzle_x = x;
        obj.muzzle_y = y;
    }
    scene.visible_muzzles=m.visible_muzzles;
    scene.remains=g_enemy_remains.take(scene.room);
    scene.impacts=g_enemy_remains.take_impacts(scene.room);
    {
        const auto& prev_dir = g_enhance_effects.packet().weaponFx.director;
        g_prev_camera_trauma = prev_dir.camera_trauma;
        g_prev_zoom_punch = prev_dir.zoom_punch;
    }
    g_enhance_effects.advance(scene, g_settings, g_audio_peaks.pulse());
    const auto start=std::size_t(VIS_MINY)*m.vram_w + VIS_MINX;
    const auto visible=std::span<const u16>((use_presentation_rows && !m.presentation_frame.empty())?m.presentation_frame:m.frame).subspan(start);
    auto without_blobs=use_presentation_rows?std::span<const u16>(m.presentation_without_blobs):std::span<const u16>{};
    if(!without_blobs.empty())without_blobs=without_blobs.subspan(start);
    if (g_wnd && g_resident_effects.device_lost()) {
        // TDR, driver update or adapter removal. Rebuild the GPU path instead
        // of leaving a frozen image until restart.
        const bool recovered = g_resident_effects.recover(g_settings.hardware_rt);
        g_toast = recovered ? "Graphics device reset; display restored." : "Graphics device lost; using software display.";
        g_toast_until = GetTickCount64() + 5000;
        frontend_event("gpu_device_reset", recovered ? 1 : 0, g_resident_effects.error());
    }
    // Display-rate motion: world sprites are re-placed between game frames.
    if (use_presentation_rows && smooth_motion() && !m.presentation_tag.empty() &&
        m.presentation_back.size() == m.presentation_tag.size())
        g_resident_effects.set_motion_layer(std::span<const u16>(m.presentation_tag).subspan(start),
                                            std::span<const u16>(m.presentation_back).subspan(start),
                                            std::span<const float>(m.presentation_motion.front().data(), m.presentation_motion.size() * 4));
    else
        g_resident_effects.set_motion_layer({}, {}, {});
    g_resident_ready = g_wnd && g_resident_effects.update_arcade(visible, m.vram_w, width, VIS_H, display_pens(m),
                                                                wide, title, g_enhance_effects.packet(), g_settings,
                                                                use_presentation_rows && !m.presentation_frame.empty(),without_blobs);
    if (!g_resident_ready) {
        build_software_frame(m);
        if (g_wnd) {
            std::string status = "GPU effects: " + g_resident_effects.error();
            if (status != g_menu_status) g_menu_status = std::move(status);
        }
    }
    ++g_pixel_revision;
    ++g_frame_captures;
    g_frame_ready = true;
}

bool present_current_frame() {
    if (!g_frame_ready || !IsWindowVisible(g_wnd) || IsIconic(g_wnd)) return false;
    // VSync first: its readiness check does not consume anything, while the
    // swap chain's waitable object below is consumed by a successful wait. A
    // consumed wait that is then refused by VSync is never matched by a
    // Present, so the object starves and only the 250 ms fallback presents.
    if (g_settings.sync_presentation() && !g_compositor_failed) {
        if (!g_dwm_flush || !g_compositor.start(g_dwm_flush) || g_compositor.errors()) {
            g_compositor_failed = true;
            // Keep the saved preference intact. Report a failed compositor
            // explicitly and continue simulation/output with unlocked rendering.
            g_toast = "VSync unavailable; rendering unlocked.";
            g_toast_until = GetTickCount64() + 5000;
        } else if (!g_compositor.ready()) {
            return false;
        }
    }
    // Display-paced: wait for the swap chain (bounded by the next game tick)
    // instead of polling Present(DO_NOT_WAIT). Variable refresh follows the
    // app's rate through the same object.
    if (g_resident_ready) {
        double remaining = 0.0;
        if (g_sim_clock) {
            LARGE_INTEGER q{};
            QueryPerformanceCounter(&q);
            remaining = g_sim_clock->remaining_seconds(u64(q.QuadPart));
        }
        const unsigned timeout = unsigned(std::clamp(remaining * 1000.0, 0.0, 20.0));
        if (!g_resident_effects.wait_present(timeout)) return false;
    }
    // Interpolate at the instant of this present; a wait above can be a display
    // frame long.
    if (smooth_motion()) refresh_presentation_phase();
    g_last_paint_ok = false;
    InvalidateRect(g_wnd, nullptr, FALSE);
    // WM_PAINT is synchronous here: count completed GDI draws, not invalidations
    // coalesced by the message queue. There is no software presentation cap.
    UpdateWindow(g_wnd);
    return g_last_paint_ok;
}

#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif
// The compositor can release presentation before the next simulation deadline.
// Neither it nor the message queue may block fixed-rate game/audio work.
void wait_seconds(HANDLE timer, double s, HANDLE compositor_ready = nullptr) {
    if (s < 0.0005) return;
    LARGE_INTEGER due;
    due.QuadPart = -LONGLONG(s * 1e7);   // relative, 100 ns units
    if (timer && SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE)) {
        const HANDLE handles[] = {timer, compositor_ready};
        MsgWaitForMultipleObjects(compositor_ready ? 2 : 1, handles, FALSE, INFINITE, QS_ALLINPUT);
    } else {
        MsgWaitForMultipleObjects(compositor_ready ? 1 : 0, &compositor_ready, FALSE, 1, QS_ALLINPUT);
    }
}

HANDLE presentation_wait_event() {
    if (g_settings.sync_presentation() && !g_compositor_failed) return g_compositor.pending_event();
    // Unlocked: display-paced presents are retried on the frame timer; the
    // swap chain's own waitable object is consumed by the present attempt.
    return nullptr;
}

// Refresh rate of the monitor showing the window, re-read at most once a second
// (moves between monitors and mode changes). Falls back to 60 Hz.
double display_refresh_hz(HWND wnd) {
    static double hz = 60.0;
    static ULONGLONG checked = 0;
    const ULONGLONG tick = GetTickCount64();
    if (checked && tick - checked < 1000) return hz;
    checked = tick;
    MONITORINFOEXW info{};
    info.cbSize = sizeof info;
    DEVMODEW mode{};
    mode.dmSize = sizeof mode;
    if (HMONITOR monitor = MonitorFromWindow(wnd, MONITOR_DEFAULTTONEAREST);
        monitor && GetMonitorInfoW(monitor, &info) && EnumDisplaySettingsW(info.szDevice, ENUM_CURRENT_SETTINGS, &mode) &&
        mode.dmDisplayFrequency > 1)
        hz = std::clamp(double(mode.dmDisplayFrequency), 30.0, 500.0);
    return hz;
}

// One video frame: the scheduler runs both programs until the next vblank begins;
// sound samples are produced as timeslices end.
void run_one_frame() {
    sync_variant_state();
    // The resident GPU path draws its own explosion animation (Fire on), so the
    // stock explosion disc is left out of the presented picture.
    g_m.hide_stock_blasts = g_enhanced && g_settings.enhance && g_settings.fire && g_resident_ready;
    apply_characters(g_m);
    g_frame_done = false;
    // YM synthesis runs on a worker unless an exact per-timeslice PCM audit or
    // online play needs the synchronous path (both read PCM per base).
    // Only when the host on_base (which defers its render to here) drove the
    // previous frame: tools and tests that install their own on_base stay synchronous.
    g_snd.set_ym_async(g_host_sound_base && ym_async_allowed());
    g_host_sound_base = false;
    if (!g_started) {
        g_started = true;
        g_sched->start(g_pc);
        g_sched->run();
    } else {
        g_sched->resume();
    }
    if (g_snd.ym_async()) {
        g_snd.ym_sync();
        if (g_sfx_tap.size() > (1u << 20)) g_sfx_tap.clear();
        g_mixer->set_sfx_tap(big_replay_path() && g_settings.instant_replay && g_m.enhanced ? &g_sfx_tap : nullptr);
        g_mixer->render_until(g_last_sound_base, g_pcm);
    }
}

// Speculative video prediction for offline run-ahead (1..3 frames).
// Fork at a completed coupled timeslice. Rebuild the callbacks after copying
// the machine so speculative sound, timers and vblank touch only this fork.
// The sound board must run with it: main-CPU state depends on the sound
// handshake (a main-CPU-only fork diverged from held-input replay).
const Machine& local_video_frame() {
    if (!g_settings.run_ahead || g_m.stop || !g_snd.fault.empty()) return g_m;
    static Machine future;
    static stv::snd::Board sound;
    // Program, native tables, graphics and sound ROMs (about 10 MB) are
    // immutable during play. Keep the fork's copy while their revision matches
    // instead of duplicating them for every displayed frame.
    struct Immutable {
        std::vector<u16> prog, data;
        std::vector<u8> gfx, u4, u19, u20;
        void take(Machine& m) {
            prog.swap(m.prog); data.swap(m.enhanced_data); gfx.swap(m.gfx);
            u4.swap(m.snd_u4); u19.swap(m.snd_u19); u20.swap(m.snd_u20);
        }
    };
    // Presentation-only rows that the predicted scanout rewrites in full:
    // render_line writes every displayed column of every displayed line before
    // motion_scan_finished. Holding them out of the copy keeps about 1.2 MB per
    // predicted frame out of the memcpy; the fork renders into sized scratch
    // rows instead of a copy of the live ones.
    struct DisplayRows {
        std::vector<u16> shown, clean, tag, back;
        void take(Machine& m) {
            shown.swap(m.presentation_frame);
            clean.swap(m.presentation_without_blobs);
            tag.swap(m.presentation_tag);
            back.swap(m.presentation_back);
        }
        void fit(std::size_t rows, std::size_t clean_rows) {
            if (shown.size() != rows) shown.assign(rows, 0);
            if (tag.size() != rows) tag.assign(rows, 0);
            if (back.size() != rows) back.assign(rows, 0);
            if (clean.size() != clean_rows) clean.assign(clean_rows, 0);
        }
    };
    static DisplayRows display;   // between calls: the rows of the last prediction
    display.take(future);         // empty on the first call or after a failed prediction
    const std::size_t shown_rows = g_m.presentation_frame.size();
    display.fit(shown_rows, g_m.presentation_without_blobs.empty() ? 0 : shown_rows);
    DisplayRows live_rows;
    live_rows.take(g_m);
    try {
        if (future.static_revision && future.static_revision == g_m.static_revision) {
            Immutable kept, live;
            kept.take(future);
            live.take(g_m);
            try {
                future = g_m;
            } catch (...) {
                live.take(g_m);
                future.static_revision = 0;
                throw;
            }
            live.take(g_m);
            kept.take(future);
        } else {
            future.static_revision = 0;   // a failed copy must not claim the new revision
            future = g_m;
        }
    } catch (...) {
        live_rows.take(g_m);
        throw;
    }
    live_rows.take(g_m);       // restore the live picture rows untouched
    display.take(future);      // the fork renders into the sized scratch rows
    future.replay = nullptr;
    future.skip_pixels = false;
    future.skip_presentation_pixels = false;   // the prediction renders its own rows
    future.on_boundary = {};
    future.on_dma_write = {};
    future.on_input_read = {};
    future.on_hcount_read = {};
    future.on_object = {};
    future.on_sound_probe = {};
    future.on_variant_pickup = {};   // speculative frames never notify
    sound.copy_prediction_state(g_snd);
    stv::game::CoScheduler scheduler(future, sound);
    scheduler.copy_prediction_timing(*g_sched);
    future.on_sound_write = [&](u32 addr, u16 value) {
        if (addr >= 0x01e00000 && addr < 0x01e00020) scheduler.main_sound_write(value);
    };
    future.on_vblank = [&] { scheduler.request_stop(); };
    scheduler.on_base = [](const stv::snd::Atto& time) { sound.ym_update(time); };
    sound.ym_output = false;   // predicted audio is discarded; YM state is re-copied each call
    for (int i = 0; i < g_settings.run_ahead; ++i) {
        // Only the last predicted frame is shown: earlier ones keep the frame
        // rows and motion bookkeeping (as a live tick under run-ahead does) and
        // the last one rewrites every displayed presentation row.
        future.skip_presentation_pixels = i + 1 < g_settings.run_ahead;
        scheduler.resume();
        if (future.stop || !sound.fault.empty()) {
            g_toast = "Run-ahead prediction failed. Showing arcade frame.";
            g_toast_until = GetTickCount64() + 3000;
            return g_m;
        }
    }
    return future;
}

// ---- Online co-op (PLAN P10) -------------------------------------------------
// Started from the command line (--host [port] | --join host[:port]) or STV_NET
// ("host:PORT" / "join:HOST:PORT"). The displayed machine is the rollback machine;
// g_m (with the sound board) plays confirmed frames only, so sound never has to be
// taken back. STV_NET_INPUTS drives this peer from a scripted input file and
// STV_NET_FRAMES ends the session after that many confirmed frames (automation).
struct NetPlay {
    std::string contestant;
    // Drop-in: a coin and START for this PC's player until it is in play.
    bool auto_join = false, joining = false, confirm_held = false;
    unsigned join_frame = 0;
    bool on = false, host = false;
    std::string peer;
    uint16_t port = 27015;
    std::unique_ptr<stv::net::Transport> udp;
    std::unique_ptr<Machine> mr;
    // A guest retains its own latest local image independently of host CMOS.
    std::optional<std::vector<u16>> local_cmos;
    std::unique_ptr<stv::net::FrameRunner> runner;
    std::unique_ptr<stv::net::RollbackSession> session;
    u32 played = 0;
    std::vector<stv::net::PlayerInput> script;
    u32 exit_after = 0;
    u32 last_hash = 0;
    bool ended = false;
    u32 resync_base = ~0u;           // diagnostic boundary of the predictive machine's completed resync
    u32 first_desync_frame = ~0u, first_resync_base = ~0u;
    bool checkpoint_audit = false;
    std::vector<std::pair<u32, u32>> periodic_hashes;
    std::vector<u32> checkpoint_resync_bases;
    stv::host::ConfirmedAudioAudit audio_audit;
    stv::host::NetFaultInjection fault_injection;
    struct AudioTraceRow {
        u32 frame;
        u64 io_accesses, io_hash, pcm_generated, pcm_hash, mixer_callbacks;
    };
    struct ResyncTraceRow { u32 base; bool loaded; std::string before, after; };
    bool trace_enabled = false, trace_invalid = false, resync_trace_truncated = false;
    u32 trace_first = 0, trace_end = 0;
    std::vector<AudioTraceRow> audio_trace;
    std::vector<ResyncTraceRow> resync_trace;
} g_net;

// Presentation phase at the instant of a present: 0 right after a game tick,
// 1 just before the next. Read from the live frame clock so a display-paced
// wait cannot leave a stale interpolation value.
void refresh_presentation_phase() {
    if (!g_sim_clock) return;
    const bool paused = g_paused || g_menu || g_connecting ||
        (g_net.on && g_net.session && g_net.session->paused_by_peer());
    if (paused) { g_camera_phase = 1.0f; return; }
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    g_camera_phase = float(std::clamp(
        1.0 - g_sim_clock->remaining_seconds(u64(now.QuadPart)) / stv::host::FrameClock::kSeconds, 0.0, 1.0));
}

// Every interactive mode presents at the display rate (unlocked, display sync
// and VSync alike), which is rarely the board's 54.7 Hz: camera, sprites and
// particles glide between game frames in all of them. Scripted captures keep
// the exact newest picture unless they ask for the unlocked frame rate.
bool smooth_motion() { return g_settings.unlocked_fps || !scripted_run(); }

bool ym_async_allowed() { return !g_net.audio_audit.enabled; }
// Staged inputs applied inside g_m.on_vblank so CoScheduler's coupled sound
// machine reads the exact same inputs at the exact same vblank cycle as
// FrameRunner (g_net.mr), before CoScheduler::start_slice() runs the VBLANK ISR.
bool g_vblank_inputs_pending = false;
stv::net::PlayerInput g_vblank_p1 = 0, g_vblank_p2 = 0;
bool big_replay_path() {
    static const bool replay_debug = std::getenv("STV_REPLAY_DEBUG") != nullptr;
    return g_resident_ready && !g_net.on && (!scripted_run() || replay_debug);
}

stv::net::PlayerInput online_join_input(stv::net::PlayerInput input) {
    if (!g_net.on || !g_net.mr) return input;
    {
        // Online drop-in, exactly like an arcade player walking up: a coin and
        // START for this PC's player. Automatic on joining, and on confirmation after
        // a game over. Retried until the game admits the player (a departing
        // player's continue countdown can briefly hold the slot).
        const int me = g_net.host ? 0 : 1;
        const bool active = stv::host::player_active(*g_net.mr, me);
        const bool confirm = (input & 0x200) != 0;
        if (active && g_net.joining) {
            frontend_event("player_joined", unsigned(me + 1), std::to_string(g_net.join_frame));
            g_toast = me ? "PLAYER 2 - YOU'RE IN" : "PLAYER 1 - YOU'RE IN"; g_toast_until = GetTickCount64() + 2500;
        }
        if (active) g_net.joining = g_net.auto_join = false;
        else if ((g_net.auto_join || (confirm && !g_net.confirm_held)) && !g_net.joining && !g_menu && !g_paused) {
            g_net.joining = true; g_net.join_frame = 0; g_net.auto_join = false;
            g_toast = me ? "JOINING AS PLAYER 2..." : "JOINING AS PLAYER 1..."; g_toast_until = GetTickCount64() + 15000;
        }
        g_net.confirm_held = confirm;
        if (g_net.joining && !active) {
            const auto pulse = stv::host::join_pulse(g_net.join_frame % 120);
            if (pulse.coin) input |= 0x100;
            if (pulse.start) input |= 0x200;
            if (++g_net.join_frame >= 120 * 15) g_net.joining = false;   // the game would not admit a player
        }
    }
    return input;
}

// Sample output and protocol ownership together without changing either owner.
// This is opt-in; normal launches allocate no history and write no audio log.
void observe_audio_output(bool force = false) {
    if (!g_audio_telemetry.enabled()) return;
    LARGE_INTEGER now{}, frequency{};
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&frequency);
    const u64 ticks = u64(now.QuadPart), hz = u64(frequency.QuadPart);
    const u64 microseconds = ticks / hz * 1000000 + (ticks % hz) * 1000000 / hz;
    stv::host::AudioTelemetry::Sample s;
    s.frame = g_m.frame_number;
    s.padding = g_audio.last_device_padding();
    s.pending = g_audio.pending_samples();
    s.buffer_frames = g_audio.buffer_frames();
    s.output_samples = g_audio.output_samples();
    s.underruns = g_audio.underruns();
    s.errors = g_audio.errors();
    s.recoveries = g_audio.recoveries();
    s.output_resets = g_audio.output_resyncs();
    s.source_drops = g_audio.dropped_source_samples();
    s.device_drops = g_audio.dropped_device_frames();
    s.available = g_audio.ok();
    s.startup_primes = g_audio.startup_primes();
    s.underrun_reprimes = g_audio.underrun_reprimes();
    s.priming_completions = g_audio.priming_completions();
    s.priming_wait_ms = g_audio.priming_wait_ms(GetTickCount64());
    s.priming_target = g_audio.priming_target_frames();
    s.priming = g_audio.priming();
    s.paused = g_paused || g_menu;
    s.online = g_net.on && bool(g_net.session);
    if (s.online) {
        s.frame = g_net.session->frame();
        s.confirmed = g_net.session->confirmed();
        s.played = g_net.played;
        s.paused = s.paused || g_net.session->paused_by_peer();
        s.resyncing = g_net.session->resyncing();
        s.network_resyncs = g_net.session->stats().resyncs;
        s.network_stalls = g_net.session->stats().stalls;
    }
    g_audio_telemetry.observe(microseconds, s, force);
}

void write_audio_recovery(FILE* f) {
    std::fprintf(f, "\"audio_endpoint_rate\":%u,\"audio_recovery_attempts\":%llu,"
                 "\"audio_recoveries\":%llu,\"audio_observed_unavailable_ms\":%llu,",
                 g_audio.endpoint_rate(), (unsigned long long)g_audio.recovery_attempts(),
                 (unsigned long long)g_audio.recoveries(),
                 (unsigned long long)g_audio.unavailable_ms(GetTickCount64()));
    std::fprintf(f, "\"audio_startup_primes\":%llu,\"audio_underrun_reprimes\":%llu,"
                 "\"audio_priming_completions\":%llu,\"audio_priming_wait_ms\":%llu,"
                 "\"audio_priming_active\":%s,\"audio_priming_target_frames\":%u,",
                 (unsigned long long)g_audio.startup_primes(), (unsigned long long)g_audio.underrun_reprimes(),
                 (unsigned long long)g_audio.priming_completions(),
                 (unsigned long long)g_audio.priming_wait_ms(GetTickCount64()),
                 g_audio.priming() ? "true" : "false", g_audio.priming_target_frames());
}

std::unique_ptr<stv::net::Lobby> g_lobby;
stv::net::LobbyUdp g_lobby_udp;
std::unique_ptr<stv::net::UdpTransport> g_lobby_game_socket;
std::optional<stv::net::LobbyHandoff> g_pending_handoff;
bool g_room_browser = false, g_room_view = false;
std::uint64_t g_selected_room = 0;
stv::net::LobbyAddress g_selected_room_address{};
int g_lobby_last_state = -1;
std::string g_lobby_last_rooms, g_lobby_last_members;

// Opt-in, bounded evidence for real window/menu/lobby tests. No game data or
// settings are changed by this journal. Ordinary player launches create no log.
const std::wstring& frontend_report_path() {
    static const std::wstring path = [] {
        wchar_t value[MAX_PATH]{};
        const DWORD length = GetEnvironmentVariableW(L"STV_FRONTEND_REPORT", value, MAX_PATH);
        return length && length < MAX_PATH ? std::wstring(value) : std::wstring{};
    }();
    return path;
}
void frontend_event(const char* event, std::uint64_t value, const std::string& detail) {
    const auto& path = frontend_report_path();
    static unsigned count = 0;
    if (path.empty() || count >= 4096) return;
    FILE* file = nullptr;
    if (_wfopen_s(&file, path.c_str(), L"a") != 0 || !file) return;
    std::string escaped;
    for (const unsigned char c : detail) {
        if (c == '\\' || c == '"') { escaped += '\\'; escaped += char(c); }
        else if (c == '\n') escaped += "\\n";
        else if (c == '\r') escaped += "\\r";
        else if (c >= 32) escaped += char(c);
    }
    std::fprintf(file, "{\"event\":\"%s\",\"pid\":%lu,\"time_ms\":%llu,\"value\":%llu,\"detail\":\"%s\"}\n",
                 event, GetCurrentProcessId(), (unsigned long long)GetTickCount64(),
                 (unsigned long long)value, escaped.c_str());
    std::fclose(file);
    ++count;
}

void connect_machine_callbacks() {
    g_m.enable_sprite_coverage();
    g_camera = {};
    g_enemy_remains={};
    g_audio_peaks.reset();
    g_enhance_effects.reset_room_cinema();
    // In online play this coupled machine executes confirmed inputs only.
    g_m.on_object=[](stv::gsp::ObjectEvent event,u32 node,u32 partner){
        if((g_settings.enhance && (g_settings.explosive_debris || g_settings.persistent_gore ||
            g_settings.destruction || g_settings.blood || g_settings.particles)) || g_settings.room_cinema)
            g_enemy_remains.observe(g_m.ram,event,node,g_m.c.cyc,g_m.gfx,g_m.pens,partner);
        if(!g_net.on) g_achievements.object(g_m,event,node,partner);
        if(g_m.enhanced) g_show_log.observe(g_m.ram,event,node,partner);
    };
    g_sched->on_base = [](const stv::snd::Atto& base) {
        const std::size_t first = g_pcm.size();
        g_snd.ym_update(base);
        g_last_sound_base = base;
        g_host_sound_base = true;
        // Worker-thread YM: render once per frame (run_one_frame) after one
        // sync. The mixer output is the same sample sequence either way.
        if (g_snd.ym_async()) return;
        if (g_sfx_tap.size() > (1u << 20)) g_sfx_tap.clear();
        g_mixer->set_sfx_tap(big_replay_path() && g_settings.instant_replay && g_m.enhanced ? &g_sfx_tap : nullptr);
        g_mixer->render_until(base, g_pcm);
        if (g_net.audio_audit.enabled) {
            const std::size_t count = g_pcm.size() - first;
            g_net.audio_audit.generated(base.sec, base.as, count ? g_pcm.data() + first : nullptr, count,
                                       g_net.session ? g_net.session->confirmed() : 0);
        }
    };
    g_m.on_vblank = [] {
        if (g_vblank_inputs_pending) {
            stv::net::apply_inputs(g_m, g_vblank_p1, g_vblank_p2);
            g_vblank_inputs_pending = false;
        }
        if (!g_script1.empty()) apply_script(g_m.frame_number);
        g_achievements.frame(g_m, g_net.on);
        for (auto& n : g_achievements.take_notices()) g_ach_toasts.push(std::move(n.title), std::move(n.description), n.points);
        g_frame_done = true;
        g_sched->request_stop();
    };
}

void configure_net_diagnostics() {
    wchar_t env[256];
    if (GetEnvironmentVariableW(L"STV_NET_FRAMES", env, 256)) g_net.exit_after = u32(_wtoi(env));
    if (GetEnvironmentVariableW(L"STV_NET_INPUTS", env, 256)) {
        std::string path;
        for (wchar_t* p = env; *p; ++p) path.push_back(char(*p));
        std::vector<stv::net::PlayerInput> p1, p2;
        if (stv::net::load_scripted_inputs(path, 1u << 22, p1, p2)) g_net.script = g_net.host ? p1 : p2;
    }
    wchar_t audit[8]{};
    const bool enabled = GetEnvironmentVariableW(L"STV_NET_AUDIO_AUDIT", audit, 8) == 1 && audit[0] == L'1';
    g_net.audio_audit.start(enabled, g_mixer->out_rate(), g_net.exit_after);
    wchar_t checkpoints[8]{};
    g_net.checkpoint_audit = g_net.exit_after &&
        GetEnvironmentVariableW(L"STV_NET_CHECKPOINT_AUDIT", checkpoints, 8) == 1 && checkpoints[0] == L'1';
    g_net.fault_injection.configure(0, stv::net::RollbackSession::kHashEvery);
    wchar_t trace[64]{}, extra{};
    const DWORD size = GetEnvironmentVariableW(L"STV_NET_AUDIO_TRACE", trace, 64);
    if (size) {
        unsigned first = 0, end = 0;
        g_net.trace_invalid = size >= 64 || std::swscanf(trace, L"%u,%u%c", &first, &end, &extra) != 2 ||
            !enabled || end <= first || end - first > 4096 || (g_net.exit_after && first >= g_net.exit_after);
        if (!g_net.trace_invalid) {
            g_net.trace_enabled = true; g_net.trace_first = first; g_net.trace_end = end;
            g_net.audio_trace.reserve(end - first);
        }
    }
}

bool parse_net_args() {
    std::wstring spec;
    wchar_t env[256];
    if (GetEnvironmentVariableW(L"STV_NET", env, 256)) spec = env;
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    for (int i = 1; argv && i < argc; ++i) {
        const std::wstring a = argv[i];
        if (a == L"--host") spec = L"host:" + std::wstring(i + 1 < argc && argv[i + 1][0] != L'-' ? argv[++i] : L"27015");
        if (a == L"--join" && i + 1 < argc) spec = L"join:" + std::wstring(argv[++i]);
    }
    if (argv) LocalFree(argv);
    if (spec.empty()) return false;
    std::string s;
    for (wchar_t c : spec) s.push_back(char(c));
    g_net.on = true;
    g_net.host = s.rfind("host", 0) == 0;
    std::string rest = s.substr(s.find(':') == std::string::npos ? s.size() : s.find(':') + 1);
    if (g_net.host) {
        if (!rest.empty()) g_net.port = uint16_t(std::atoi(rest.c_str()));
    } else {
        const std::size_t c = rest.rfind(':');
        g_net.peer = c == std::string::npos ? rest : rest.substr(0, c);
        if (c != std::string::npos) g_net.port = uint16_t(std::atoi(rest.c_str() + c + 1));
    }
    configure_net_diagnostics();
    return true;
}

std::string net_machine_observation() {
    u32 ram_hash = 2166136261u;
    for (u16 word : g_m.ram) ram_hash = (ram_hash ^ word) * 16777619u;
    const auto base = g_sched->base(), target = g_sched->target();
    char text[2048]{};
    std::snprintf(text, sizeof text,
        "{\"pc\":\"%08x\",\"cycles\":%llu,\"frame\":%llu,\"ram_hash\":\"%08x\","
        "\"external_timers\":%s,\"check_requested\":%s,\"next_event_cycle\":%llu,\"run_until_cycle\":%llu,"
        "\"scan_next_ps\":%llu,\"vblank_next_ps\":%llu,\"vblank_end_ps\":%llu,\"dma_done_ps\":%llu,"
        "\"scheduler_base_sec\":%lld,\"scheduler_base_as\":%lld,\"scheduler_target_sec\":%lld,\"scheduler_target_as\":%lld,"
        "\"sound_cycles\":%llu,\"sound_due\":%llu,\"audio_io_accesses\":%llu,\"audio_io_hash\":\"%016llx\","
        "\"pcm_generated\":%llu,\"pcm_hash\":\"%016llx\"}",
        g_sched->main_pc(), (unsigned long long)g_m.c.cyc, (unsigned long long)g_m.frame_number, ram_hash,
        g_m.external_timers ? "true" : "false", g_m.check_requested ? "true" : "false",
        (unsigned long long)g_m.next_event_cycle, (unsigned long long)g_m.run_until_cycle,
        (unsigned long long)g_m.scan_next_ps, (unsigned long long)g_m.vblank_next_ps,
        (unsigned long long)g_m.vblank_end_ps, (unsigned long long)g_m.dma_done_ps,
        (long long)base.sec, (long long)base.as, (long long)target.sec, (long long)target.as,
        (unsigned long long)g_snd.cpu.cyc, (unsigned long long)g_snd.cpu.due,
        (unsigned long long)g_net.audio_audit.io_accesses, (unsigned long long)g_net.audio_audit.io_hash,
        (unsigned long long)g_net.audio_audit.pcm_generated, (unsigned long long)g_net.audio_audit.pcm_hash);
    return text;
}

void net_trace_report(FILE* file) {
    std::fprintf(file, "{\"enabled\":%s,\"first_frame\":%u,\"end_frame_exclusive\":%u,"
                 "\"resync_trace_truncated\":%s,\"records\":[",
                 g_net.trace_enabled ? "true" : "false", g_net.trace_first, g_net.trace_end,
                 g_net.resync_trace_truncated ? "true" : "false");
    bool first = true;
    for (const auto& row : g_net.audio_trace) {
        std::fprintf(file, "%s{\"frame\":%u,\"io_accesses\":%llu,\"io_hash\":\"%016llx\","
                     "\"pcm_generated\":%llu,\"pcm_hash\":\"%016llx\",\"mixer_callbacks\":%llu}",
                     first ? "" : ",", row.frame, (unsigned long long)row.io_accesses,
                     (unsigned long long)row.io_hash, (unsigned long long)row.pcm_generated,
                     (unsigned long long)row.pcm_hash, (unsigned long long)row.mixer_callbacks);
        first = false;
    }
    std::fputs("],\"resyncs\":[", file); first = true;
    for (const auto& row : g_net.resync_trace) {
        std::fprintf(file, "%s{\"base\":%u,\"loaded\":%s,\"before\":%s,\"after\":%s}",
                     first ? "" : ",", row.base, row.loaded ? "true" : "false",
                     row.before.c_str(), row.after.c_str());
        first = false;
    }
    std::fputs("]}", file);
}

// The main-only rollback machine owns its own resync. Confirmed input history
// is immutable, so the independent coupled playback owner keeps its state/time.
void net_confirmed_resync_notice(u32 base) {
    if (g_net.checkpoint_audit) g_net.checkpoint_resync_bases.push_back(base);
    if (g_net.first_resync_base == ~0u) g_net.first_resync_base = base;
    g_net.resync_base = base;
}

void observe_confirmed_resync() {
    if (g_net.played != g_net.resync_base) return;
    if (g_net.trace_enabled) {
        const std::string before = net_machine_observation();
        if (g_net.resync_trace.size() < 8)
            g_net.resync_trace.push_back({g_net.resync_base, false, before, net_machine_observation()});
        else g_net.resync_trace_truncated = true;
    }
    g_net.resync_base = ~0u;
}

// The bus observer also receives video/CMOS control writes. Only the sound
// command port belongs to the board; use the same guard as the native recorder.
void connect_confirmed_sound() {
    g_m.on_sound_write = [](u32 address, u16 data) {
        if (address >= 0x01e00000u && address < 0x01e00020u) {
            g_sched->main_sound_write(data);
            if (g_voices.running()) {
                const u32 channel = g_m.c.a[5];   // SNDSND: A5 = logical sound channel
                g_voices.sound_write(stv::game::CoScheduler::main_time(g_m.c.cyc), channel <= 3 ? int(channel) : 0, data);
            }
        }
    };
    // SNDLD: which sounds the retail loader accepts, and which it discards.
    g_m.on_sound_probe = [](int probe) {
        if (!g_voices.running()) { g_probe_pending = false; return; }
        if (probe == 0) { g_probe_table = g_m.c.a[0]; g_probe_pending = true; return; }
        if (!g_probe_pending) return;
        g_probe_pending = false;
        const u32 table = g_probe_table;
        if (probe == 1) {
            g_voices.sound_accepted(int((g_m.rw(table) >> 8) & 3), table);
            return;
        }
        std::vector<u16> words;
        for (u32 i = 0; i < 64; ++i) {
            const u16 w = g_m.rw(table + i * 16);
            words.push_back(w);
            if (!w) break;
        }
        g_voices.sound_dropped(stv::game::CoScheduler::main_time(g_m.c.cyc), words, table);
    };
}

// Effects stem of one delivered frame into the replay ring: the stereo mix minus
// the music board when the extended voices play, otherwise the board's DAC+CVSD.
void record_replay_sfx(std::size_t frames) {
    const bool want = big_replay_path() && g_settings.instant_replay && g_m.enhanced;
    if (!want || !frames) { g_sfx_tap.clear(); if (!want) g_replay_sfx.reset(); return; }
    g_sfx_stereo.assign(frames * 2, 0.0f);
    if (g_voices.running() && g_music_stem.size() == frames * 2 && g_stereo.size() >= frames * 2) {
        for (std::size_t i = 0; i < frames * 2; ++i) g_sfx_stereo[i] = g_stereo[i] - g_music_stem[i];
    } else if (g_sfx_tap.size() >= frames) {
        const float* tap = g_sfx_tap.data() + (g_sfx_tap.size() - frames);
        for (std::size_t i = 0; i < frames; ++i) g_sfx_stereo[2 * i] = g_sfx_stereo[2 * i + 1] = tap[i];
    }
    g_sfx_tap.clear();
    g_replay_sfx.record(g_m.frame_number, g_sfx_stereo.data(), frames, g_audio.ok() ? g_audio.rate() : 48000);
}

// Hi-res rendering of this frame's retail-board sound into g_hifi_lr (stereo,
// the same frame count as g_pcm). False: play the retail mix this frame. A
// reset, snapshot, restart or new mixer moves the board; the renderer then
// realigns for the next frame and crossfades in.
bool render_hifi(std::size_t frames) {
    const bool want = g_settings.hires_audio && g_mixer && g_sched && g_snd.fault.empty() && !g_voices.running();
    if (!want) {
        if (g_hifi) { g_snd.set_hifi(nullptr); g_hifi.reset(); }
        return false;
    }
    if (g_hifi && g_snd.hifi_mixer() == g_hifi.get() && g_hifi->attached()) {
        g_hifi_lr.clear();
        if (g_hifi->render_to(*g_mixer, g_snd.ym_samples, g_hifi_lr) && g_hifi_lr.size() == frames * 2) return true;
    }
    g_snd.ym_sync();
    if (!g_hifi || g_hifi->out_rate() != g_mixer->out_rate()) g_hifi = std::make_unique<stv::snd::HiFiMixer>(g_mixer->out_rate());
    g_snd.set_hifi(g_hifi.get());
    g_hifi->attach(*g_mixer, g_snd.ym_samples);
    g_hifi_fade = 0.0f;
    return false;
}

// One confirmed frame of sound to the device. With every enhancement off this
// is exactly the retail mono path. Otherwise the extra sound boards and the
// output chain shape a stereo copy; g_pcm (audits, hashes) is never changed.
void deliver_audio(bool to_device) {
    if (g_settings.room_cinema) g_audio_peaks.observe(g_pcm);
    else g_audio_peaks.reset();
    const stv::host::AudioFxSettings want{g_settings.audio_hifi, g_settings.audio_wide, g_settings.reverb};
    const bool extended = g_settings.extended_sound && g_mixer && g_sched;
    if (extended && g_voices.running()) {
        // A reset, snapshot load or long pause moved the board: realign.
        const auto base = g_sched->base();
        const auto vb = g_voices.base();
        const bool behind = vb.sec + 1 < base.sec, ahead = base < vb;
        if (behind || ahead) g_voices.stop();
    }
    if (extended && !g_voices.running() && g_snd.fault.empty())
        ++g_voice_starts, g_voices.start(g_snd, *g_mixer, g_sched->base(), stv::snd::VoiceBank::kMaxEffectVoices);
    if (!extended && g_voices.running()) g_voices.stop();
    g_voices.set_hires(g_settings.hires_audio);
    const bool hires = render_hifi(g_pcm.size());
    static std::vector<float> retail_tail_before;
    if (hires) retail_tail_before.assign(g_hifi_retail_tail.begin(), g_hifi_retail_tail.end());
    else retail_tail_before.clear();
    if (g_hifi) {
        // Keep the retail samples the next frame's crossfade needs (the attach
        // frame included: the renderer's first output lines up with its tail).
        const std::size_t lag = std::size_t(g_hifi->latency());
        if (g_pcm.size() >= lag) {
            g_hifi_retail_tail.assign(g_pcm.end() - std::ptrdiff_t(lag), g_pcm.end());
        } else {
            const std::size_t need_old = lag - g_pcm.size();
            const std::size_t have = std::min(need_old, g_hifi_retail_tail.size());
            const std::size_t pad = need_old - have;
            static std::vector<float> scratch_tail;
            scratch_tail.resize(lag);
            std::fill_n(scratch_tail.begin(), pad, 0.0f);
            std::copy(g_hifi_retail_tail.end() - std::ptrdiff_t(have), g_hifi_retail_tail.end(), scratch_tail.begin() + std::ptrdiff_t(pad));
            std::copy(g_pcm.begin(), g_pcm.end(), scratch_tail.begin() + std::ptrdiff_t(need_old));
            g_hifi_retail_tail.swap(scratch_tail);
        }
    } else {
        g_hifi_retail_tail.clear();
    }
    if (!hires && !extended && !want.any() && !g_pickup_chime.active() && !g_lb_jingle.active() && !g_kill_tick.active() && !g_menu_sfx.active()) {
        record_replay_sfx(g_pcm.size());
        if (to_device) g_audio.push(g_pcm.data(), g_pcm.size());
        return;
    }
    if (!g_fx_configured || !(want.hifi == g_fx_applied.hifi && want.wide == g_fx_applied.wide && want.reverb == g_fx_applied.reverb)) {
        g_fx.configure(g_audio.ok() ? g_audio.rate() : 48000, want);
        g_fx_applied = want;
        g_fx_configured = true;
        g_hifi_limiter_rate = 0;           // the output chain restarts: so does its limiter
    }
    const std::size_t frames = g_pcm.size();
    if (g_voices.running()) {
        g_voices.tick(g_sched->base());
        g_voices.set_music_tap(big_replay_path() && g_settings.instant_replay && g_m.enhanced ? &g_music_stem : nullptr);
        g_voices.render(g_sched->base(), frames, g_stereo);
        if (!g_voices.fault().empty()) {           // never lose sound: fall back to the retail mix
            g_settings.extended_sound = false;
            g_toast = "Extended sound stopped: " + g_voices.fault();
            g_toast_until = GetTickCount64() + 5000;
        }
    }
    if (!g_voices.running()) {
        g_stereo.resize(frames * 2);
        if (hires) {
            // 200 ms crossfade from the retail mix after each alignment (the
            // retail mix keeps the DAC's DC offset; the hi-res mix removes it).
            // The hi-res stream runs latency() samples behind the retail mix: fade
            // against the retail mix delayed by the same amount (no comb filter).
            const float step = 1.0f / (0.2f * float(g_mixer->out_rate()));
            const std::size_t lag = retail_tail_before.size();
            for (std::size_t i = 0; i < frames; ++i) {
                const float f = g_hifi_fade;
                g_hifi_fade = std::min(1.0f, g_hifi_fade + step);
                const float retail = i < lag ? retail_tail_before[i] : g_pcm[i - lag];
                g_stereo[2 * i] = retail * (1.0f - f) + g_hifi_lr[2 * i] * f;
                g_stereo[2 * i + 1] = retail * (1.0f - f) + g_hifi_lr[2 * i + 1] * f;
            }
        } else {
            for (std::size_t i = 0; i < frames; ++i) g_stereo[2 * i] = g_stereo[2 * i + 1] = g_pcm[i];
        }
    }
    record_replay_sfx(frames);
    if (g_kill_tick.active()) g_kill_tick.mix(g_stereo.data(), frames, g_audio.ok() ? g_audio.rate() : 48000);
    if (g_pickup_chime.active()) g_pickup_chime.mix(g_stereo.data(), frames, g_audio.ok() ? g_audio.rate() : 48000);
    if (g_lb_jingle.active()) g_lb_jingle.mix(g_stereo.data(), frames, g_audio.ok() ? g_audio.rate() : 48000);
    if (g_menu_sfx.active()) g_menu_sfx.mix(g_stereo.data(), frames, g_audio.ok() ? g_audio.rate() : 48000);
    g_fx.process(g_stereo.data(), frames);
    const bool limit = hires || (g_settings.hires_audio && g_voices.running());
    if (limit) {
        const uint32_t rate = g_audio.ok() ? g_audio.rate() : 48000;
        if (g_hifi_limiter_rate != rate) { g_hifi_limiter.configure(rate); g_hifi_limiter_rate = rate; }
        // After any frame that bypassed it (realignment, toggle, extended-sound
        // restart) its delay line holds stale audio from the last limited frame:
        // start clean instead of replaying that tail into the stream.
        else if (!g_hifi_limiter_live) g_hifi_limiter.reset();
        g_hifi_limiter.process(g_stereo.data(), frames);
    }
    g_hifi_limiter_live = limit;
    if (to_device) g_audio.push_stereo(g_stereo.data(), frames);
}

void start_replay_audio() {
    g_replay_sound.begin();
    g_replay_cued_play = g_replay_cued_slow = false;
    g_replay_audio_acc = 0;
    g_replay_music_pcm.clear();
    g_replay_music.stop();
    if (g_mixer && g_sched && g_snd.fault.empty() && !(g_voices.running() && g_voices.music_muted()))
        (void)g_replay_music.start_clone(g_snd, *g_mixer, g_sched->base());
}

// The replay's own sound on host time while the game holds.
void replay_audio(double ms, bool audio) {
    if (!audio || !g_audio.ok() || !g_big_replay.active()) { g_replay_audio_acc = 0; return; }
    const std::uint32_t rate = g_audio.rate();
    g_replay_audio_acc += ms * double(rate) / 1000.0;
    const std::size_t frames = std::size_t(g_replay_audio_acc);
    if (!frames) return;
    g_replay_audio_acc -= double(frames);
    g_replay_mix.assign(frames * 2, 0.0f);
    if (g_replay_music.running()) {
        static std::vector<float> chunk;
        g_replay_music.render(std::int64_t(double(frames) / double(rate) * double(stv::snd::Atto::kPerSec)), chunk);
        g_replay_music_pcm.insert(g_replay_music_pcm.end(), chunk.begin(), chunk.end());
        const std::size_t n = std::min(frames, g_replay_music_pcm.size());
        for (std::size_t i = 0; i < frames; ++i) {
            const float v = i < n ? g_replay_music_pcm[i] : (n ? g_replay_music_pcm[n - 1] : 0.0f);
            g_replay_mix[2 * i] = g_replay_mix[2 * i + 1] = v;
        }
        g_replay_music_pcm.erase(g_replay_music_pcm.begin(), g_replay_music_pcm.begin() + std::ptrdiff_t(n));
        if (g_replay_music_pcm.size() > rate) g_replay_music_pcm.clear();
    }
    double pos = 0;
    const bool want_pin = g_big_replay.using_clip() && g_replay_sfx.pinned();
    const bool pinned = want_pin && g_replay_sfx.position_pinned(g_big_replay.cursor(), pos);
    const bool ok = pinned || g_replay_sfx.position(g_big_replay.cursor(), pos);
    g_replay_sound.render(g_replay_mix.data(), frames, rate, g_replay_sfx, ok, pos, pinned);
    if (g_fx_configured) g_fx.process(g_replay_mix.data(), frames);
    g_audio.push_stereo(g_replay_mix.data(), frames);
    g_audio.pump();
}

void write_net_checkpoints(FILE* file) {
    std::fprintf(file, "{\"schema\":\"smash.net.periodic-ram.v1\",\"enabled\":%s,"
                 "\"frames_requested\":%u,\"period\":%u,\"checkpoints\":[",
                 g_net.checkpoint_audit ? "true" : "false", g_net.exit_after,
                 unsigned(stv::net::RollbackSession::kHashEvery));
    bool first = true;
    for (const auto& item : g_net.periodic_hashes) {
        std::fprintf(file, "%s[%u,\"%08x\"]", first ? "" : ",", item.first, item.second);
        first = false;
    }
    std::fputs("],\"resync_bases\":[", file);
    first = true;
    for (const u32 base : g_net.checkpoint_resync_bases) {
        std::fprintf(file, "%s%u", first ? "" : ",", base);
        first = false;
    }
    std::fputs("]}", file);
}

void net_report(const char* why) {
    observe_audio_output(true);
    wchar_t path[MAX_PATH];
    GetTempPathW(MAX_PATH, path);
    FILE* f = nullptr;
    const std::wstring name = std::wstring(path) + (g_net.host ? L"smashtv_net_host.json" : L"smashtv_net_join.json");
    if (_wfopen_s(&f, name.c_str(), L"w") != 0 || !f) return;
    const auto& st = g_net.session->stats();
    std::fprintf(f,
                 "{\"role\": \"%s\", \"end\": \"%s\", \"confirmed\": %u, \"frame\": %u, \"played\": %u, \"last_hash\": \"%08x\", "
                 "\"rollbacks\": %llu, \"resimulated\": %llu, \"stalls\": %llu, \"desyncs\": %llu, \"hash_checks\": %llu, "
                 "\"resyncs\": %llu,",
                 g_net.host ? "host" : "join", why, g_net.session->confirmed(), g_net.session->frame(), g_net.played,
                 g_net.last_hash, (unsigned long long)st.rollbacks, (unsigned long long)st.resimulated,
                 (unsigned long long)st.stalls, (unsigned long long)st.desyncs, (unsigned long long)st.hashes_checked,
                 (unsigned long long)st.resyncs);
    std::fprintf(f, "\"time_sync_waits\":%llu,\"frame_advantage\":%d,", (unsigned long long)st.time_sync_waits,
                 g_net.session->frame_advantage());
    std::fprintf(f, "\"audio_underruns\":%llu,\"audio_output_resyncs\":%llu,"
                    "\"audio_dropped_source_samples\":%llu,\"audio_dropped_device_frames\":%llu,"
                    "\"audio_pending_limit_samples\":%u,\"audio_max_pending_samples\":%u,",
                 (unsigned long long)g_audio.underruns(),
                 (unsigned long long)g_audio.output_resyncs(),
                 (unsigned long long)g_audio.dropped_source_samples(),
                 (unsigned long long)g_audio.dropped_device_frames(),
                 g_audio.pending_limit_samples(), g_audio.maximum_pending_samples());
    write_audio_recovery(f);
    std::fputs("\"first_desync_frame\":", f);
    if (g_net.first_desync_frame == ~0u) std::fputs("null", f);
    else std::fprintf(f, "%u", g_net.first_desync_frame);
    std::fputs(",\"first_resync_base\":", f);
    if (g_net.first_resync_base == ~0u) std::fputs("null", f);
    else std::fprintf(f, "%u", g_net.first_resync_base);
    std::fputs(",", f);
    std::fprintf(f, "\"audio_endpoint_available\":%s,\"audio_device_errors\":%llu,"
                    "\"sound_fault\":%s,\"main_stopped\":%s,\"predictive_stopped\":%s,\"audio_audit\":",
                 g_audio.ok() ? "true" : "false", (unsigned long long)g_audio.errors(),
                 g_snd.fault.empty() ? "false" : "true", g_m.stop ? "true" : "false",
                 (g_net.mr && g_net.mr->stop) ? "true" : "false");
    g_net.audio_audit.write_json(f);
    std::fputs(",\"fault_injection\":", f);
    g_net.fault_injection.write_json(f);
    std::fputs(",\"periodic_checkpoints\":", f);
    write_net_checkpoints(f);
    std::fputs(",\"audio_trace\":", f);
    net_trace_report(f);
    std::fputs(",\"audio_output_timeline\":", f);
    g_audio_telemetry.write_json(f);
    std::fputs("}\n", f);
    std::fclose(f);
}

// ---- Drop-in join: exact coupled snapshot ---------------------------------
// The host sends its live game (main machine, sound board, scheduler, mixer)
// instead of the input history from power-on: joining takes about a second
// however long the room has been playing, and the host never re-simulates.
constexpr u16 kSnapshotTag[2] = {0x5453, 0x4e53};   // "STSN"
std::vector<u8> coupled_snapshot() {
    std::vector<u8> main, out;
    g_m.save_state(main, g_sched->main_pc(), false);
    const u64 size = main.size();
    out.insert(out.end(), reinterpret_cast<const u8*>(&size), reinterpret_cast<const u8*>(&size) + sizeof size);
    out.insert(out.end(), main.begin(), main.end());
    g_snd.save_state(out);
    g_sched->save_state(out);
    g_mixer->save_state(out);
    return out;
}
// Split the main-machine part (also the rollback machine's start) from the rest.
bool snapshot_main(const std::vector<u8>& snap, std::vector<u8>& main) {
    u64 size = 0;
    if (snap.size() < sizeof size) return false;
    std::memcpy(&size, snap.data(), sizeof size);
    if (size > snap.size() - sizeof size) return false;
    main.assign(snap.begin() + sizeof size, snap.begin() + std::ptrdiff_t(sizeof size + size));
    return true;
}
void reset_audio_presentation() {
    g_voices.stop();
    g_snd.set_hifi(nullptr);
    g_hifi.reset();
    g_hifi_retail_tail.clear();
    g_hifi_fade = 0.0f;
    g_hifi_limiter_live = false;
    g_hifi_limiter_rate = 0;
    g_fx_configured = false;
}

bool load_coupled_snapshot(const std::vector<u8>& snap) {
    g_proof.taint();   // a joined snapshot has no controls history from power-on
    std::vector<u8> main;
    if (!snapshot_main(snap, main)) return false;
    u32 pc = 0;
    if (!g_m.load_state(main, pc)) return false;
    const u8* p = snap.data() + sizeof(u64) + main.size();
    const u8* end = snap.data() + snap.size();
    if (!g_snd.load_state(p, end) || !g_sched->load_state(p, end) || !g_mixer->load_state(p, end) || p != end) return false;
    reset_audio_presentation();
    g_started = true;
    g_pcm.clear();
    return true;
}
void append_snapshot(std::vector<u16>& words, const std::vector<u8>& snap) {
    const u32 n = u32(snap.size());
    words.insert(words.end(), {kSnapshotTag[0], kSnapshotTag[1], u16(n), u16(n >> 16)});
    for (std::size_t i = 0; i < snap.size(); i += 2)
        words.push_back(u16(snap[i] | (i + 1 < snap.size() ? snap[i + 1] << 8 : 0)));
}
bool extract_snapshot(const std::vector<u16>& words, std::size_t at, std::vector<u8>& snap) {
    if (words.size() < at + 4 || words[at] != kSnapshotTag[0] || words[at + 1] != kSnapshotTag[1]) return false;
    const u32 n = u32(words[at + 2]) | (u32(words[at + 3]) << 16);
    if ((std::size_t(n) + 1) / 2 != words.size() - at - 4) return false;
    snap.resize(n);
    for (u32 i = 0; i < n; ++i) snap[i] = u8(words[at + 4 + i / 2] >> ((i & 1) * 8));
    return true;
}

// Connect, check compatibility, agree on the host's CMOS and set up both machines.
bool start_rollback_session();
bool net_connect(const std::filesystem::path& zip) {
    struct Connecting {
        Connecting() { g_connecting = true; g_cancel_connect = false; }
        ~Connecting() { g_connecting = false; g_status.clear(); g_paused = false; }
    } connecting;
    if (!g_net.host) g_net.local_cmos = g_m.cmos;
    const bool resume_host = g_net.host && g_host_solo;
    std::vector<u16> agreed_cmos = g_m.cmos;
    const auto cmos_words = agreed_cmos.size();
    std::vector<u8> join_snapshot;
    if (resume_host) {
        join_snapshot = coupled_snapshot();
        append_snapshot(agreed_cmos, join_snapshot);
    }
    std::string err;
    if (g_net.trace_invalid) {
        MessageBoxA(g_wnd, "Online audio trace needs an enabled audio audit and an interval of 1 to 4096 frames",
                    "Smash T.V.", MB_ICONERROR);
        return false;
    }
    if (g_net.audio_audit.enabled) {
        if (g_snd.on_access) {
            MessageBoxA(g_wnd, "Online audio audit cannot replace an existing sound I/O observer",
                        "Smash T.V.", MB_ICONERROR);
            return false;
        }
        g_snd.on_access = [](const stv::snd::Access& a) {
            g_net.audio_audit.access(a.kind, a.t.sec, a.t.as, a.addr, a.data, a.pc,
                                    g_net.session ? g_net.session->confirmed() : 0);
        };
    }
    if (!g_net.udp) {
        auto direct = std::make_unique<stv::net::UdpTransport>();
        if (!direct->bind(g_net.host ? g_net.port : 0, err) ||
            (!g_net.host && !direct->set_peer(g_net.peer, g_net.port, err))) {
            g_menu_status = "Connection failed: " + err;
            if (!g_lobby) MessageBoxA(g_wnd,g_menu_status.c_str(),"Smash T.V.",MB_ICONERROR);
            return false;
        }
        g_net.udp = std::move(direct);
    }
    stv::net::Handshake hs(g_net.host, stv::net::fingerprint(g_m), agreed_cmos, bool(g_lobby));
    LARGE_INTEGER freq, t0, now;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&t0);
    double transfer_start = -1;
    int transfer_done = -1;
    MSG msg;
    for (;;) {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) {
                PostQuitMessage(int(msg.wParam)); // the outer loop still owns application shutdown
                return false;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        service_lobby();
        poll_pad_controls();
        if (g_cancel_connect) return false;
        if (g_lobby && g_lobby->state() != stv::net::LobbyState::Handshaking &&
            g_lobby->state() != stv::net::LobbyState::Starting &&
            g_lobby->state() != stv::net::LobbyState::Playing) {
            g_menu_status = g_lobby->problem().empty() ? "The room closed during connection." : g_lobby->problem();
            return false;
        }
        const auto st = hs.step(*g_net.udp);
        QueryPerformanceCounter(&now);
        const double secs = double(now.QuadPart - t0.QuadPart) / double(freq.QuadPart);
        if (st == stv::net::Handshake::State::Ready) break;
        if (st == stv::net::Handshake::State::Failed) {
            g_menu_status = hs.error();
            if (!g_lobby) MessageBoxA(g_wnd,g_menu_status.c_str(),"Smash T.V.",MB_ICONERROR);
            return false;
        }
        if (st == stv::net::Handshake::State::Transferring && transfer_done != hs.chunks_done()) {
            transfer_done = hs.chunks_done(); transfer_start = secs;
        }
        if ((!g_net.host && secs > 30 && st == stv::net::Handshake::State::Waiting) || (g_lobby && transfer_start < 0 && secs > 45) ||
            (transfer_start >= 0 && secs - transfer_start > 45)) {
            g_menu_status = g_epic_room ? "The other player stopped responding. Try joining again." : "Connection timed out. Check the host address and UDP ports.";
            if (!g_lobby) MessageBoxA(g_wnd,g_menu_status.c_str(),"Smash T.V.",MB_ICONERROR);
            return false;
        }
        g_status = g_net.host ? "Hosting on UDP port " + std::to_string(g_net.port) + ", waiting for player 2" +
                                    (st == stv::net::Handshake::State::Transferring
                                         ? " (sending settings " + std::to_string(hs.chunks_done()) + "/" + std::to_string((agreed_cmos.size()+511)/512) + ")" : "")
                              : "Joining " + g_net.peer + ":" + std::to_string(g_net.port) +
                                    (st == stv::net::Handshake::State::Transferring
                                         ? " (receiving settings " + std::to_string(hs.chunks_done()) + "/" + std::to_string((agreed_cmos.size()+511)/512) + ")" : "...");
        if (g_epic_room) {
            g_status = "Connecting to " + g_net.contestant;
            if (st==stv::net::Handshake::State::Transferring)
                g_status = std::string(g_net.host ? "Sending" : "Receiving") + " game history  " +
                    std::to_string(hs.chunks_done()) + " / " + std::to_string((agreed_cmos.size()+511)/512);
        }
        g_paused = true;   // paint shows g_status
        g_status += "  {B} CANCEL";
        InvalidateRect(g_wnd, nullptr, FALSE);
        Sleep(15);
    }
    g_paused = false;
    g_status.clear();
    // the rollback machine: same program image, same (host's) CMOS
    g_net.mr = std::make_unique<Machine>();
    if (!stv::gsp::load_imported_roms(*g_net.mr, zip, err)) return false;
    if (g_enhanced) {
        g_net.mr->enhanced = true;
        g_net.mr->set_wide(1024, 137);
        if (!stv::gsp::apply_enhanced(*g_net.mr, 137)) {
            err = "Enhanced profile table does not match the L8 data";
            MessageBoxA(g_wnd, err.c_str(), "Smash T.V.", MB_ICONERROR);
            return false;
        }
    }
    g_net.runner = std::make_unique<stv::net::FrameRunner>(*g_net.mr);
    g_net.runner->start();
    sync_variant_state();
    // Drop-in: start both machines from the host's live game.
    if (agreed_cmos.size() > cmos_words) {
        std::vector<u8> snapshot, main;
        if (!extract_snapshot(agreed_cmos, cmos_words, snapshot) || !snapshot_main(snapshot, main) ||
            !g_net.runner->load(main, 0)) {
            g_menu_status = "The host's game could not be loaded.";
            return false;
        }
        g_net.mr->external_timers = false;   // the rollback machine runs main-only
        g_net.mr->check_requested = false;
        g_net.mr->recompute_next_event();
        sync_variant_state();
        if (!g_net.host && !load_coupled_snapshot(snapshot)) {
            g_menu_status = "The host's game could not be loaded.";
            return false;
        }
        frontend_event("room_game_ready", 0, std::string(g_enhanced ? "wide/" : "arcade/") + "snapshot");
        g_net.runner->begin_session();
        g_net.auto_join = true;
        return start_rollback_session();
    }
    if ((agreed_cmos.size() - cmos_words) % 7) return false;
    u64 history_frames = 0;
    for (std::size_t i = cmos_words + 4; i < agreed_cmos.size(); i += 7) {
        if (!agreed_cmos[i] || agreed_cmos[i+1] > 1) return false;
        history_frames += agreed_cmos[i];
    }
    if (history_frames > 8000000) return false;
    std::vector<u16> boot_cmos(agreed_cmos.begin(), agreed_cmos.begin() + cmos_words);
    g_net.mr->cmos = boot_cmos;
    if (g_lobby && g_net.host && !resume_host) {
        g_room_boot_cmos = boot_cmos;
        g_room_history.clear(); g_room_frames = 0;
    }
    if (!resume_host) g_m.cmos = boot_cmos;
    for (std::size_t i = cmos_words; i < agreed_cmos.size(); i += 7) {
        const u32 p1 = agreed_cmos[i] | (u32(agreed_cmos[i+1]) << 16);
        const u32 p2 = agreed_cmos[i+2] | (u32(agreed_cmos[i+3]) << 16);
        for (unsigned repeat = 0; repeat < agreed_cmos[i+4]; ++repeat) {
            const bool before = agreed_cmos[i+5] != 0;
            if (before) {
                stv::net::apply_inputs(*g_net.mr,p1,p2);
                g_net.mr->ports[1] = agreed_cmos[i+6];
                if (!resume_host) {
                    stv::net::apply_inputs(g_m,p1,p2);
                    g_m.ports[1] = agreed_cmos[i+6];
                }
            }
            g_net.runner->step(p1,p2);
            if (before) g_net.mr->ports[1] = agreed_cmos[i+6];
            if (!resume_host) {
                if (!before) { g_vblank_p1 = p1; g_vblank_p2 = p2; g_vblank_inputs_pending = true; }
                run_one_frame();
                g_vblank_inputs_pending = false;
                g_pcm.clear();
            }
            if (g_net.runner->frame() % 64 == 0) {
                g_status = "Joining game - catching up " + std::to_string(g_net.runner->frame()) + " / " + std::to_string(history_frames);
                InvalidateRect(g_wnd,nullptr,FALSE);
                service_lobby();
                while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                    if (msg.message == WM_QUIT) { PostQuitMessage(int(msg.wParam)); return false; }
                    TranslateMessage(&msg); DispatchMessageW(&msg);
                }
                if (g_cancel_connect || g_lobby->state() == stv::net::LobbyState::Idle) return false;
            }
        }
    }
    g_status.clear();
    if (g_lobby) {
        u32 coupled_hash = 2166136261u;
        for (auto word : g_m.ram) coupled_hash = (coupled_hash ^ word) * 16777619u;
        frontend_event("room_game_ready", history_frames,
            std::string(g_enhanced ? "wide/" : "arcade/") + std::to_string(coupled_hash));
    }
    g_net.runner->begin_session();
    g_net.auto_join = !g_net.host;
    return start_rollback_session();
}

bool start_rollback_session() {
    g_net.session = std::make_unique<stv::net::RollbackSession>(*g_net.runner, *g_net.udp, g_net.host ? 1 : 2);
    g_net.session->on_confirmed = [](u32 f, u32 h) {
        if (!g_net.exit_after || f + 1 == g_net.exit_after) g_net.last_hash = h;
        if (g_net.checkpoint_audit && f < g_net.exit_after && f % stv::net::RollbackSession::kHashEvery == 0)
            g_net.periodic_hashes.emplace_back(f, h);
    };
    g_net.session->on_desync = [](u32 f, u32, u32) {
        if (g_net.first_desync_frame == ~0u) g_net.first_desync_frame = f;
        g_status = "Online game: the two machines differed at frame " + std::to_string(f) + "; resynchronising from the host";
        InvalidateRect(g_wnd, nullptr, FALSE);
    };
    // RollbackSession has already restored the predicted/displayed FrameRunner.
    // Its main-only snapshot cannot restore the coupled confirmed-audio owner.
    g_net.session->on_resync = [](u32 base, const std::vector<u8>&) {
        net_confirmed_resync_notice(base);
    };
    // Automation mutates one bit at the first exchanged-hash frame >= F.
    // Every replay repeats it from the restored before-frame state; subsequent
    // frames and all activity after/during resync are left alone.
    wchar_t fault[32]{};
    const DWORD fault_size = GetEnvironmentVariableW(L"STV_NET_FAULT", fault, 32);
    if (!g_net.host && fault_size) {
        wchar_t* end = nullptr;
        const bool digits = fault_size < 32 && fault[0] >= L'1' && fault[0] <= L'9';
        const unsigned long from = digits ? std::wcstoul(fault, &end, 10) : 0;
        if (!from || !end || *end ||
            !g_net.fault_injection.configure(u32(from), stv::net::RollbackSession::kHashEvery) ||
            (g_net.exit_after && g_net.fault_injection.effective_frame >= g_net.exit_after)) {
            MessageBoxA(g_wnd, "Online fault test needs a positive frame whose exchanged hash is inside the run",
                        "Smash T.V.", MB_ICONERROR);
            return false;
        }
        g_net.session->after_step = [](u32 f) {
            g_net.fault_injection.after_step(f, g_net.session->stats().resyncs, g_net.session->resyncing(),
                                            g_net.mr->ram[0x7ff0], [] { return g_net.runner->ram_hash(); });
        };
    }
    // Commit only after every handshake/setup check succeeded. Partial or
    // cancelled transfers leave the coupled owner's CMOS unchanged.
    g_host_solo = g_record_local = false;
    g_audio.set_online_mode(!g_net.audio_audit.enabled);
    if (g_audio.ok()) (void)g_audio.discard_pending();
    return true;
}

// One shared pause boundary owns the output discard. A peer can resume inside
// the first of several owed protocol ticks, before the outer loop observes it.
// Consume that boundary before resumed PCM, including if output is unavailable.
template<class Discard>
void sync_audio_pause(bool paused, bool& was_paused, Discard&& discard) {
    if (paused) { was_paused = true; return; }
    if (!was_paused) return;
    was_paused = false;
    discard();
}
void sync_audio_pause(bool paused, bool& was_paused) {
    sync_audio_pause(paused, was_paused, [] {
        if (g_audio.ok()) (void)g_audio.discard_pending();
    });
}

// One frame of online play: advance the rollback machine with this PC's input,
// exchange inputs, then play every newly confirmed frame on the sound machine.
void net_tick(bool audio, bool& output_was_paused) {
    if (g_net.ended) return;
    auto& s = *g_net.session;
    s.set_paused(g_paused || g_menu);   // a pause on either PC holds both
    const u32 f = s.frame();
    const stv::net::PlayerInput local = !g_net.script.empty() ? (f < g_net.script.size() ? g_net.script[f] : 0)
                                                              : local_player_input();
    if (s.tick(local)) ++g_simulation_steps;
    const bool paused = g_paused || g_menu || s.paused_by_peer();
    sync_audio_pause(paused, output_was_paused);
    observe_confirmed_resync();
    while (g_net.played < s.confirmed()) {
        observe_confirmed_resync();
        stv::net::PlayerInput p1, p2;
        s.confirmed_inputs(g_net.played, p1, p2);
        const u32 playing = g_net.played;
        if (g_net.audio_audit.enabled) g_net.audio_audit.begin_frame(playing, s.confirmed(), g_pcm.size());
        // Apply confirmed inputs inside g_m.on_vblank at the exact vblank cycle
        // before CoScheduler::start_slice() executes the post-vblank ISR,
        // matching FrameRunner (g_net.mr) so audio never diverges from video.
        g_vblank_p1 = p1; g_vblank_p2 = p2; g_vblank_inputs_pending = true;
        run_one_frame();                       // to vblank 'played'
        g_vblank_inputs_pending = false;
        if (g_lobby && g_net.host) record_room_frame(p1,p2);
        ++g_net.played;
        const bool accepted = audio && g_audio.ok();
        deliver_audio(accepted);
        if (accepted) {
            // Drain each confirmed block before another can fill the bounded
            // software queue. The sound owner still advances only once here.
            if (!paused) g_audio.pump();
        }
        if (g_net.audio_audit.enabled) {
            g_net.audio_audit.output(g_pcm.data(), g_pcm.size(), audio, accepted, s.confirmed());
            g_net.audio_audit.end_frame(playing, g_frame_done, !g_m.stop && g_snd.fault.empty());
        }
        if (g_net.trace_enabled && playing >= g_net.trace_first && playing < g_net.trace_end) {
            const auto& a = g_net.audio_audit;
            g_net.audio_trace.push_back({playing, a.io_accesses, a.io_hash, a.pcm_generated, a.pcm_hash, a.mixer_callbacks});
        }
        g_pcm.clear();
        observe_audio_output();
        if (!g_net.audio_audit.good()) break;
    }
    if (!g_net.audio_audit.good()) {
        net_report("audio_audit_failure");
        g_net.ended = true;
        PostQuitMessage(4);
        return;
    }
    if (s.pumps() - s.last_receive_tick() > 5 * 55) {
        g_status = "Online game: no data from the other player for 5 seconds; waiting for the connection to come back";
        InvalidateRect(g_wnd, nullptr, FALSE);
    } else if (s.paused_by_peer()) {
        g_status = "Online game: paused by the other player";
        InvalidateRect(g_wnd, nullptr, FALSE);
    } else if (!g_net.ended && g_status.rfind("Online game: ", 0) == 0 && g_status.find("stopped") == std::string::npos) {
        g_status.clear();
        InvalidateRect(g_wnd, nullptr, FALSE);
    }
    if (g_net.exit_after && s.confirmed() >= g_net.exit_after) {
        net_report("frames");
        g_net.ended = true;
        PostQuitMessage(0);
    }
}

// the enhanced profile keeps its own CMOS (high scores and audits differ from the original game)
std::wstring cmos_path() { return g_data_dir + (g_enhanced ? L"\\cmos-l8-16x9.bin" : L"\\cmos-l8.bin"); }
std::wstring profile_path() { return g_data_dir + L"\\profile.cfg"; }
bool load_profile() {
    if (g_launch_mode >= 0) return g_launch_mode == 1;
    wchar_t buf[32];
    if (GetEnvironmentVariableW(L"STV_PROFILE", buf, 32)) return std::wcscmp(buf, L"enhanced") == 0;
    FILE* f = nullptr;
    if (_wfopen_s(&f, profile_path().c_str(), L"r") != 0 || !f) return true;
    char line[64] = "";
    const bool enh = std::fgets(line, sizeof line, f) && std::strncmp(line, "enhanced", 8) == 0;
    std::fclose(f);
    return enh;
}

bool g_settings_first_run = false;   // no saved preferences: ULTRA defaults
std::filesystem::path preferences_path() { return std::filesystem::path(g_data_dir) / L"pc-settings.cfg"; }
void load_preferences() {
    std::string error;
    const auto loaded = stv::host::load_pc_settings(preferences_path(), g_settings, error);
    if (loaded == stv::host::SettingsLoad::Invalid) g_menu_status = error + "; using defaults.";
    g_settings_first_run = loaded != stv::host::SettingsLoad::Loaded;
    // A saved character id from another build may not exist here: fall back to the
    // contestant so the select screen, STYLE row and cycling all agree with the art.
    for (auto& c : g_settings.character) if (!stv::host::character::valid(c)) c = 0;
    g_scale_mode = static_cast<stv::host::ScaleMode>(g_settings.scaling);
    g_swap_pads = g_settings.swap_pads;
    g_audio.set_volume(g_settings.volume);
    g_audio.set_muted(g_settings.muted);
}
void save_preferences() {
    if (g_data_dir.empty() || scripted_run()) return;
    g_settings.scaling = int(g_scale_mode);
    if (!g_transient_fullscreen) g_settings.fullscreen = g_fullscreen;
    g_settings.swap_pads = g_swap_pads;
    std::string error;
    if (!stv::host::save_pc_settings(preferences_path(), g_settings, error)) g_menu_status = error;
}

stv::host::PcMenuContext menu_context() {
    stv::host::PcMenuContext context;
    context.online = g_net.on;
    context.public_host = g_epic_room && g_lobby && g_lobby->hosting();
    context.title_options = g_title_submenu;
#if !defined(STV_PLAYER_RELEASE) || !STV_PLAYER_RELEASE
    context.development_profile_chooser = false;
#endif
    context.gpu_effects = g_settings.filter >= 4;
    context.combat_feedback = g_settings.combat_feedback != 0;
    context.reduce_shake = g_settings.reduce_shake;
    context.reduce_flashing = g_settings.reduce_flashing;
    context.reduce_motion = g_settings.reduce_motion;
    context.set_available(stv::host::PcMenuItem::Vsync, g_dwm_flush != nullptr || g_settings.unlocked_fps);
    context.set_available(stv::host::PcMenuItem::WindowScale, !g_fullscreen);
    // DXR traces actor shadows itself and the renderer disables the 2.5D contact pass.
    context.set_available(stv::host::PcMenuItem::ContactShadows, !g_settings.hardware_rt);
    context.set_available(stv::host::PcMenuItem::RtBounce, g_settings.hardware_rt);
    context.set_available(stv::host::PcMenuItem::VolumetricLight, g_settings.hardware_rt);
    const bool in_room = g_lobby && g_lobby->state() != stv::net::LobbyState::Idle &&
                         g_lobby->state() != stv::net::LobbyState::Searching;
    if (context.public_host) {
        using I=stv::host::PcMenuItem;
        for (auto item : {I::Connections,I::PublicHost,I::PublicBrowser}) context.set_available(item,false);
    }
    context.set_available(stv::host::PcMenuItem::VariantNotify, g_enhanced);   // variants exist only in Widescreen
    for (auto item : {stv::host::PcMenuItem::ScorePopups, stv::host::PcMenuItem::Announcer, stv::host::PcMenuItem::ItemNames,
                      stv::host::PcMenuItem::RoomClearShow,
                      stv::host::PcMenuItem::PrizeBursts, stv::host::PcMenuItem::InstantReplay})
        context.set_available(item, g_enhanced);   // the game show is Widescreen only
    context.set_available(stv::host::PcMenuItem::HostMode, !in_room && !g_net.on);
    context.set_available(stv::host::PcMenuItem::PlayerName, !in_room && !g_net.on);
    return context;
}

void resize_pc_window() {
    if (!g_wnd || g_fullscreen) return;
    RECT work{0, 0, 1280, 960};
    MONITORINFO monitor{sizeof(monitor)};
    if (GetMonitorInfoW(MonitorFromWindow(g_wnd, MONITOR_DEFAULTTONEAREST), &monitor)) work = monitor.rcWork;
    const int max_w = std::max(320L, work.right - work.left - 32);
    const int max_h = std::max(240L, work.bottom - work.top - 64);
    const int requested_w = g_settings.window_scale ? vis_w() * g_settings.window_scale : max_w * 85 / 100;
    const int requested_h = g_settings.window_scale ? VIS_H * g_settings.window_scale * 6 / 5 : max_h * 85 / 100;
    RECT area{0, 0, std::min(max_w, std::max(640, requested_w)), std::min(max_h, std::max(480, requested_h))};
    AdjustWindowRect(&area, DWORD(GetWindowLongW(g_wnd, GWL_STYLE)), FALSE);
    SetWindowPos(g_wnd, nullptr, 0, 0, area.right - area.left, area.bottom - area.top,
                 SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    InvalidateRect(g_wnd, nullptr, FALSE);
}
// Direct connections use the same in-process startup and recovery as LAN rooms.
std::wstring g_join_addr;          // address being typed for "join"; empty when not typing
bool g_join_edit = false;
std::wstring net_cfg_path() { return g_data_dir + L"\\net.cfg"; }
std::wstring last_join_addr() {
    FILE* f = nullptr;
    if (_wfopen_s(&f, net_cfg_path().c_str(), L"r") != 0 || !f) return L"";
    char line[264] = "";
    std::fgets(line, sizeof line, f);
    std::fclose(f);
    std::wstring w;
    for (char* p = line; *p && *p != '\n' && *p != '\r'; ++p) w.push_back(wchar_t(*p));
    return w;
}
bool valid_join_address(const std::wstring& address) {
    const auto colon = address.find(L':');
    const auto host = address.substr(0, colon);
    if (host.empty() || host.size() > 253 || host.find_first_not_of(
            L"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-") != std::wstring::npos) return false;
    if (colon == std::wstring::npos) return true;
    const auto port = address.substr(colon + 1);
    return !port.empty() && port.size() <= 5 && port.find_first_not_of(L"0123456789") == std::wstring::npos &&
           std::stoul(port) > 0 && std::stoul(port) <= 65535;
}
void paste_join_address(HWND wnd) {
    if (!OpenClipboard(wnd)) return;
    HANDLE data = GetClipboardData(CF_UNICODETEXT);
    if (data) {
        const auto* value = static_cast<const wchar_t*>(GlobalLock(data));
        if (value) {
            const auto count = wcsnlen_s(value, std::min<size_t>(GlobalSize(data) / sizeof(wchar_t), 300));
            std::wstring address(value, count);
            const auto first = address.find_first_not_of(L" \t\r\n");
            if (first != std::wstring::npos) {
                address = address.substr(first, address.find_last_not_of(L" \t\r\n") - first + 1);
                if (count < 300 && valid_join_address(address)) {
                    g_join_addr = address;
                    g_menu_status.clear();
                } else g_menu_status = "Paste a hostname or IPv4 address with an optional port (1-65535).";
            }
            GlobalUnlock(data);
        }
    }
    CloseClipboard();
}
bool create_lobby(bool host, bool online, bool epic = false);
void close_lobby();
void start_join() {
    if (!valid_join_address(g_join_addr)) {
        g_menu_status = "Enter a hostname or IPv4 address with an optional port (1-65535).";
        return;
    }
    FILE* f = nullptr;
    if (_wfopen_s(&f, net_cfg_path().c_str(), L"w") == 0 && f) {
        for (wchar_t c : g_join_addr) std::fputc(char(c), f);
        std::fputc('\n', f);
        std::fclose(f);
    }
    std::string endpoint;
    for (wchar_t c : g_join_addr) endpoint.push_back(static_cast<char>(c));
    if (!create_lobby(false, true)) return;
    const auto colon = endpoint.find(':');
    const auto port = colon == std::string::npos ? 27016 : std::stoul(endpoint.substr(colon + 1));
    std::string error;
    if (!g_lobby_udp.target(endpoint.substr(0, colon), uint16_t(port), error) || !g_lobby->search(GetTickCount64())) {
        close_lobby(); g_menu_status = error; return;
    }
    g_room_browser = true;
    g_join_edit = false;
}

// A scripted replay (STV_HOST_INPUTS, or STV_NET_INPUTS online) starts from power-on
// CMOS like the lockstep harness and leaves the player's saved CMOS alone.
bool scripted_run() {
    // Read each time: a size query allocates nothing, and the host tests switch
    // the scripted state inside one process (a cached answer let a scripted run
    // write preferences and CMOS).
    return GetEnvironmentVariableW(L"STV_HOST_INPUTS", nullptr, 0) != 0 ||
           GetEnvironmentVariableW(L"STV_NET_INPUTS", nullptr, 0) != 0;
}

// Weapon variants are part of the Widescreen rules (ruleset 4): every
// Widescreen machine, local, netplay (peers share one build) and the replay
// verifier (stv::net::run_replay), plays them at the balanced rate; Arcade never
// has them. They are not optional, so Widescreen scores and proofs stay valid.
void sync_variant_state() {
    const bool allowed = g_enhanced && g_m.enhanced;
    const std::uint8_t mode = allowed ? stv::gsp::kWidescreenVariantMode : std::uint8_t(0);
    if (g_m.variant_mode != mode) g_m.variant_mode = mode;
    if (g_net.mr) g_net.mr->variant_mode = g_net.mr->enhanced ? stv::gsp::kWidescreenVariantMode : std::uint8_t(0);
    if (allowed) {
        if (!g_m.on_variant_pickup)
            g_m.on_variant_pickup = [](int player, std::uint16_t variant) {
                // The top pickup card is retired: the effect plate under the player names it.
                // The fanfare grows with the item's tier (retail, Normal .. Ultra).
                g_show.item_pickup(player, variant);
                g_pickup_chime.trigger(stv::gsp::pickup_tier(variant));
                if (!g_net.on) g_achievements.pickup(g_m, player, variant);
            };
    } else if (g_m.on_variant_pickup) {
        g_m.on_variant_pickup = {};
    }
}

void load_cmos() {
    if (scripted_run()) return;
    FILE* f = nullptr;
    if (_wfopen_s(&f, cmos_path().c_str(), L"rb") != 0 || !f) return;
    std::vector<u16> tmp(g_m.cmos.size());
    if (std::fread(tmp.data(), 2, tmp.size(), f) == tmp.size()) g_m.cmos = tmp;
    std::fclose(f);
}

// Retail ALL_TAB uses eleven eight-byte records in CMOS bank 2. Keep each
// PC's shared-session leaderboard separate from its operator settings.
using RoomScore = std::array<unsigned char,8>;
bool valid_room_score(const RoomScore& row) {
    unsigned sum = 0;
    for (auto byte : row) sum += byte;
    if ((sum & 255) != 255) return false;
    for (int i=0; i<4; ++i) if ((row[i] >> 4)>9 || (row[i]&15)>9) return false;
    return row[0] || row[1] || row[2] || row[3];
}
std::wstring room_score_path() {
    return g_data_dir + (g_enhanced ? L"\\room-scores-wide.bin" : L"\\room-scores-arcade.bin");
}
std::vector<RoomScore> room_scores() {
    std::vector<RoomScore> rows;
    FILE* file = nullptr;
    if (!_wfopen_s(&file,room_score_path().c_str(),L"rb") && file) {
        RoomScore row{};
        while (rows.size()<11 && std::fread(row.data(),1,row.size(),file)==row.size()) {
            if (!valid_room_score(row)) break;
            rows.push_back(row);
        }
        std::fclose(file);
    }
    return rows;
}
void retain_room_scores() {
    if (scripted_run() || !g_net.session || !g_lobby || g_m.cmos.size()<0x2000+88) return;
    const auto saved = room_scores();
    auto rows = saved;
    for (int i=0; i<11; ++i) {
        RoomScore row{};
        for (int j=0; j<8; ++j) row[j]=u8(g_m.cmos[0x2000+i*8+j]);
        if (valid_room_score(row) && std::find(rows.begin(),rows.end(),row)==rows.end()) rows.push_back(row);
    }
    std::stable_sort(rows.begin(),rows.end(),[](const RoomScore& a,const RoomScore& b) {
        return std::lexicographical_compare(b.begin(),b.begin()+4,a.begin(),a.begin()+4);
    });
    if (rows.size()>11) rows.resize(11);
    if (rows==saved) return;
    const auto path=room_score_path(), temp=path+L".tmp";
    FILE* file=nullptr;
    if (_wfopen_s(&file,temp.c_str(),L"wb") || !file) return;
    const bool written=std::fwrite(rows.data(),sizeof(RoomScore),rows.size(),file)==rows.size();
    if (std::fclose(file)==0 && written) MoveFileExW(temp.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH);
}
// Global online leaderboards. Scores come only from entries the retail game
// itself writes to its high-score tables during local play; the network
// client only fetches while the leaderboard screen is open.
stv::host::GlobalLeaderboardScreen g_global_lb;
rl::lb::Client g_lb_client;
std::array<stv::host::ArcadeScoreWatch,2> g_lb_watch;
std::uint64_t g_lb_revision = 0;
ULONGLONG g_lb_repaint_at = 0;
std::int64_t lb_now() { return std::int64_t(std::time(nullptr)); }
// STV_LEADERBOARD_TEST=1 lets a scripted replay (fresh power-on CMOS, never
// saved) exercise the real capture/upload path; point it at a test server.
bool g_lb_scripted_test = false;
void start_leaderboard(bool automated) {
    g_lb_scripted_test = GetEnvironmentVariableW(L"STV_LEADERBOARD_TEST", nullptr, 0) != 0 &&
                         GetEnvironmentVariableW(L"STV_LEADERBOARD_URL", nullptr, 0) != 0;
    if ((automated && !g_lb_scripted_test) || GetEnvironmentVariableW(L"STV_LEADERBOARD_OFF", nullptr, 0) != 0) return;
    rl::lb::Config config;
    wchar_t env[512]{};
    if (GetEnvironmentVariableW(L"STV_LEADERBOARD_URL", env, DWORD(std::size(env))) && env[0]) config.url = env;
    if (config.url.empty()) {
        FILE* file = nullptr;
        if (!_wfopen_s(&file, (g_data_dir + L"\\leaderboard-url.txt").c_str(), L"rb") && file) {
            char text[512]{};
            const auto n = std::fread(text, 1, sizeof text - 1, file);
            std::fclose(file);
            for (std::size_t i = 0; i < n && text[i] > ' '; ++i) config.url.push_back(wchar_t(text[i]));
        }
    }
    if (config.url.empty()) config.url = STV_LEADERBOARD_URL;
    config.game = "smashtv";
    config.version = stv::host::kLeaderboardClientVersion;
    config.data_dir = g_data_dir + L"\\leaderboard";
    if (g_portable) config.identity_dir = config.data_dir;   // not the shared AppData id
    if (!g_lb_client.start(config)) write_player_log("Global leaderboard client could not start.");
}
void leaderboard_after_frame() {
    if (!g_lb_client.started() || g_net.on || (scripted_run() && !g_lb_scripted_test) || g_m.frame_number % 30) return;
    const int board = g_enhanced ? 1 : 0;
    const auto fresh = g_lb_watch[board].update(g_m.cmos);
    if (fresh.empty()) return;
    // Ranked scores need the retail factory operator adjustments (difficulty,
    // lives, pricing...). A changed setting keeps the local table entry but is
    // not submitted, and the player is told why.
    const auto changed = stv::host::non_default_adjustments(g_m.cmos);
    if (!changed.empty()) {
        const auto list = stv::host::adjustment_list(changed);
        write_player_log("Leaderboard: score not submitted; operator settings differ from factory defaults: " + list);
        g_toast = "SCORE NOT RANKED: NON-DEFAULT " + list;
        g_toast_until = GetTickCount64() + 8000;
        return;
    }
    // Attach the run's controls from power-on (empty when the run is not provable
    // or too long); the server stores it so the score can be verified by replay.
    const auto proof = g_proof.encode(stv::host::kMaxReplayBytes);
    if (proof.empty()) write_player_log("Leaderboard: this run cannot be attached as a replay proof.");
    for (const auto& score : fresh)
        g_lb_client.submit(stv::host::kLeaderboardBoards[board], score.name, score.score, proof);
}
void service_leaderboard() {
    if (!g_lb_client.started()) return;
    for (const auto& result : g_lb_client.take_submitted()) {
        if (!result.fresh || result.rank <= 0) continue;
        write_player_log("Leaderboard: " + result.name + " " + std::to_string(result.score) + " ranked #" +
                         std::to_string(result.rank) + " on " + result.board);
        g_lb_toasts.push(result.name, result.score, result.rank, result.board == stv::host::kLeaderboardBoards[1]);
    }
    if (!g_global_lb.is_open()) return;
    g_global_lb.sync(g_lb_client, lb_now());
    const auto revision = g_lb_client.revision();
    const auto now = GetTickCount64();
    if (revision != g_lb_revision || now >= g_lb_repaint_at) {
        g_lb_revision = revision;
        g_lb_repaint_at = now + 1000;   // keeps "UPDATED 12S AGO" current
        if (g_wnd) InvalidateRect(g_wnd, nullptr, FALSE);
    }
}

void save_cmos() {
    if (scripted_run()) return;
    const std::vector<u16>* local = &g_m.cmos;
    if (g_net.on && !g_net.host) {
        if (!g_net.local_cmos) return; // never persist an unowned/host image
        local = &*g_net.local_cmos;
    }
    const std::wstring tmp = cmos_path() + L".tmp";
    FILE* f = nullptr;
    if (_wfopen_s(&f, tmp.c_str(), L"wb") != 0 || !f) return;
    bool ok = std::fwrite(local->data(), 2, local->size(), f) == local->size();
    // Buffered data reaches the disk at close: a failed close (disk full) must
    // not replace the previous complete image with a truncated one.
    ok = std::fclose(f) == 0 && ok;
    if (ok) MoveFileExW(tmp.c_str(), cmos_path().c_str(), MOVEFILE_REPLACE_EXISTING);
}

std::wstring keys_path() { return g_data_dir + L"\\keys.cfg"; }

void load_keys() {
    for (int i = 0; i < ACTION_COUNT; ++i) g_keys[i] = kDefaultKeys[i];
    g_pad_bindings.reset();
    g_deadzone = 12000;
    g_crosshair_style = stv::host::crosshair::kDefaultStyle;
    FILE* f = nullptr;
    if (_wfopen_s(&f, keys_path().c_str(), L"r") != 0 || !f) return;
    char line[128];
    while (std::fgets(line, sizeof line, f)) {
        int i = 0, vk = 0;
        if (sscanf_s(line, "%d %d", &i, &vk) == 2 && i >= 0 && i < ACTION_COUNT && vk > 0 && vk < 256) g_keys[i] = vk;
        unsigned button = 0;
        if (sscanf_s(line, "pad %d %u", &i, &button) == 2) g_pad_bindings.assign(i, button);
        int dz = 0;
        if (sscanf_s(line, "deadzone %d", &dz) == 1 && dz >= 4000 && dz <= 24000) g_deadzone = dz;
        int style = 0;
        if (sscanf_s(line, "crosshair %d", &style) == 1 && style >= 0 && style < stv::host::crosshair::kStyleCount)
            g_crosshair_style = stv::host::crosshair::Style(style);
    }
    std::fclose(f);
}

void save_keys() {
    const std::wstring tmp = keys_path() + L".tmp";
    FILE* f = nullptr;
    if (_wfopen_s(&f, tmp.c_str(), L"w") != 0 || !f) return;
    for (int i = 0; i < ACTION_COUNT; ++i) std::fprintf(f, "%d %d  # %s\n", i, g_keys[i], kActionNames[i]);
    for (int i = 0; i < ACTION_COUNT; ++i) std::fprintf(f, "pad %d %u\n", i, g_pad_bindings.buttons[i]);
    std::fprintf(f, "deadzone %d\n", g_deadzone);
    std::fprintf(f, "crosshair %d\n", int(g_crosshair_style));
    const bool ok = std::fclose(f) == 0;
    if (ok) MoveFileExW(tmp.c_str(), keys_path().c_str(), MOVEFILE_REPLACE_EXISTING);
}

std::string key_name(int vk) {
    char name[64] = "?";
    UINT sc = MapVirtualKeyW(UINT(vk), MAPVK_VK_TO_VSC);
    switch (vk) {   // extended keys need the extended bit for their names
    case VK_UP: case VK_DOWN: case VK_LEFT: case VK_RIGHT: case VK_INSERT: case VK_DELETE:
    case VK_HOME: case VK_END: case VK_PRIOR: case VK_NEXT: sc |= 0x100; break;
    default: break;
    }
    if (!GetKeyNameTextA(LONG(sc << 16), name, int(sizeof name))) std::snprintf(name, sizeof name, "key %d", vk);
    return name;
}

void toggle_fullscreen(bool persist = true) {
    if (persist) g_transient_fullscreen = false;
    const DWORD style = DWORD(GetWindowLongW(g_wnd, GWL_STYLE));
    if (!g_fullscreen) {
        MONITORINFO mi{sizeof(mi)};
        if (GetWindowPlacement(g_wnd, &g_place) && GetMonitorInfoW(MonitorFromWindow(g_wnd, MONITOR_DEFAULTTOPRIMARY), &mi)) {
            SetWindowLongW(g_wnd, GWL_STYLE, LONG(style & ~WS_OVERLAPPEDWINDOW));
            SetWindowPos(g_wnd, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right - mi.rcMonitor.left,
                         mi.rcMonitor.bottom - mi.rcMonitor.top, SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
            g_fullscreen = true;
        }
    } else {
        SetWindowLongW(g_wnd, GWL_STYLE, LONG(style | WS_OVERLAPPEDWINDOW));
        SetWindowPlacement(g_wnd, &g_place);
        SetWindowPos(g_wnd, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
        g_fullscreen = false;
    }
    if (persist) save_preferences();
}

const char* pad_button_name(std::uint32_t b) {
    if (g_launcher_playstation) {
        switch (b) {
        case stv::host::PadA: return "Cross";
        case stv::host::PadB: return "Circle";
        case stv::host::PadX: return "Square";
        case stv::host::PadY: return "Triangle";
        default: break;
        }
    }
    switch (b) {
    case 0: return "unassigned";
    case stv::host::PadUp: return "D-pad up";
    case stv::host::PadDown: return "D-pad down";
    case stv::host::PadLeft: return "D-pad left";
    case stv::host::PadRight: return "D-pad right";
    case stv::host::PadStart: return "Start";
    case stv::host::PadBack: return "Back";
    case stv::host::PadA: return "A";
    case stv::host::PadB: return "B";
    case stv::host::PadX: return "X";
    case stv::host::PadY: return "Y";
    case stv::host::PadLT: return g_launcher_playstation ? "L2" : "left trigger";
    case stv::host::PadRT: return g_launcher_playstation ? "R2" : "right trigger";
    case stv::host::PadLB: return g_launcher_playstation ? "L1" : "left bumper";
    case stv::host::PadL3: return g_launcher_playstation ? "L3" : "left stick click";
    case stv::host::PadR3: return g_launcher_playstation ? "R3" : "right stick click";
    case stv::host::PadLSUp: return "left stick up";
    case stv::host::PadLSDown: return "left stick down";
    case stv::host::PadLSLeft: return "left stick left";
    case stv::host::PadLSRight: return "left stick right";
    case stv::host::PadRSUp: return "right stick up";
    case stv::host::PadRSDown: return "right stick down";
    case stv::host::PadRSLeft: return "right stick left";
    case stv::host::PadRSRight: return "right stick right";
    default: return "invalid";
    }
}

// Explicit user restart or lobby start builds the same fresh coupled owners as
// process startup. No main-only snapshot is ever installed in the audio owner.
bool reset_coupled_game(bool keep_cmos) {
    auto fresh = std::make_unique<Machine>();
    std::string error;
    if (!stv::gsp::load_imported_roms(*fresh, g_rom_path, error)) {
        g_menu_status = "Restart failed: " + error; return false;
    }
    if (g_enhanced) {
        fresh->enhanced = true;
        fresh->set_wide(1024, 137);
        if (!stv::gsp::apply_enhanced(*fresh, 137)) {
            g_menu_status = "Restart failed: enhanced L8 tables do not match."; return false;
        }
    }
    fresh->reset();
    if (keep_cmos) fresh->cmos = g_m.cmos;
    g_sched.reset();
    reset_audio_presentation();
    g_vblank_inputs_pending = false;
    g_audio.set_online_mode(false);
    g_snd.host = nullptr;
    g_m = std::move(*fresh);
    if (!keep_cmos) load_cmos();
    g_pc = g_m.reset_vector();
    g_mixer = std::make_unique<stv::snd::Mixer>(g_audio.rate());
    // Board's YM interface retains a reference to its owner, so reconstruct in
    // place rather than move an interface bound to another Board object.
    std::destroy_at(&g_snd);
    std::construct_at(&g_snd);
    if (!g_snd.load_roms(g_m.snd_u4, g_m.snd_u19, g_m.snd_u20, error)) {
        g_menu_status = "Restart failed: " + error; return false;
    }
    g_snd.mixer = g_mixer.get();
    g_snd.power_on();
    g_sched = std::make_unique<stv::game::CoScheduler>(g_m, g_snd);
    connect_confirmed_sound();
    connect_machine_callbacks();
    g_pcm.clear();
    const bool had_audio_device = g_audio.ok();
    if (!g_audio.discard_pending() && had_audio_device) {
        g_menu_status = std::string("Audio reset failed at ") + g_audio.error_stage() +
                        "; retrying audio output while gameplay continues.";
        frontend_event("audio_reset_failed", g_audio.error_code(), g_audio.error_stage());
    }
    g_started = false;
    g_frame_done = false;
    g_paused = false;
    g_test_frames = 0;
    ++g_machine_resets;
    g_preboot_frames = 0;
    g_status.clear();
    g_frame_width = stv::gsp::scene_view_width(g_m);
    g_pixels.assign(std::size_t(g_frame_width) * VIS_H, 0);
    ++g_pixel_revision;
    g_frame_ready = false;
    // The opaque title must still present through an existing flip swap chain.
    // Its next gameplay frame replaces the old GPU texture on first update.
    if (!g_mode_menu) g_resident_ready = false;
    g_keyboard_blocked = true;
    g_pad_router.suppress_until_neutral();
    g_proof.begin(g_enhanced, g_m.cmos);   // a fresh machine starts a new provable run
    g_variant_toasts.clear();
    return true;
}

bool select_profile(bool enhanced) {
    if (g_enhanced == enhanced) return true;
    save_cmos();
    g_enhanced = enhanced;
    if (!reset_coupled_game(false)) {
        g_enhanced = !enhanced;
        return false;
    }
    g_record_local = g_host_solo = false;
    g_room_history.clear(); g_room_frames = 0; g_room_boot_cmos.clear();
    g_paused = g_menu;
    return true;
}

// TMNT/arcade-lan-inspired room UI around the existing rollback transport.
void close_lobby() {
    if (g_lobby) {
        g_lobby->leave(GetTickCount64());
        std::string ignored;
#if STV_HAS_EOS
        if (g_epic_room) { g_epic.tick(g_lobby.get(), GetTickCount64()); g_epic.close(); }
        else
#endif
        g_lobby_udp.poll(*g_lobby, GetTickCount64(), ignored);
    }
    g_host_booting = g_start_together = false;
    g_epic_room = false; g_room_password.clear();
    g_lobby_udp.close();
    g_lobby.reset();
    g_lobby_game_socket.reset();
    g_pending_handoff.reset();
    g_room_browser = g_room_view = false;
    g_quick_join = {};
    g_selected_room = 0;
    g_guest_room_profile.reset();
    g_lobby_last_state = -1;
    g_lobby_last_rooms.clear();
    g_lobby_last_members.clear();
    g_room_guest.clear(); g_room_notice.clear(); g_room_notice_until = 0;
}

bool create_lobby(bool host, bool online, bool epic) {
    if (g_net.on) return false;
    close_lobby();
    g_online_room = online; g_epic_room = epic;
    const auto fingerprint = stv::net::fingerprint(g_m);
    stv::net::LobbyConfig config;
    GUID id{};
    if (SUCCEEDED(CoCreateGuid(&id))) std::memcpy(&config.node_id, &id, sizeof(config.node_id));
    if (!config.node_id) config.node_id = (std::uint64_t(GetCurrentProcessId()) << 32) ^ GetTickCount64() ^ 1u;
    config.name = g_settings.player_name; config.internet = epic;
    config.identity = {fingerprint.build, fingerprint.program, fingerprint.profile, fingerprint.vram_width, fingerprint.visible_extra};
    g_lobby = std::make_unique<stv::net::Lobby>(config);
    std::string error;
    if (epic) {
#if STV_HAS_EOS
        if (g_epic.open(std::filesystem::path(exe_dir()) / L"eos-client.ini",config.name,host,error)) {
            g_menu_status.clear(); return true;
        }
#else
        error = "This build does not include the Epic Online Services SDK.";
#endif
        close_lobby(); g_menu_status = error; return false;
    }
    g_lobby_game_socket = std::make_unique<stv::net::UdpTransport>();
    if (!g_lobby_game_socket->bind(host ? 27015 : 0, error) || !g_lobby_udp.open(config.discovery_port, error, online && host)) {
        g_menu_status = "LAN room: " + error;
        close_lobby();
        return false;
    }
    g_menu_status.clear();
    frontend_event("lobby_open", host ? 1 : 0, g_settings.player_name);
    return true;
}

void start_lobby_host(bool online, bool epic) {
    const auto password = g_room_password;
    const bool enhanced = g_host_mode.value_or(g_enhanced);
    g_host_mode.reset();
    if (enhanced != g_enhanced && !select_profile(enhanced)) return;
    if (!create_lobby(true, online, epic)) return;
    if (epic) { g_room_password = password; g_lobby->set_password(password); }
    if (!g_lobby->host(epic ? 1 : g_lobby_game_socket->local_port(), GetTickCount64())) {
        g_menu_status = g_lobby->problem(); close_lobby(); return;
    }
    if (g_record_local) {
        g_host_solo = true; g_record_local = false;
    }
    g_room_view = true;
    service_lobby();
}
void start_lobby_search(bool epic) {
    if (!create_lobby(false,epic,epic)) return;
    if (!g_lobby->search(GetTickCount64())) {
        g_menu_status = g_lobby->problem(); close_lobby(); return;
    }
    g_room_browser = true;
    service_lobby();
}

void service_lobby() {
#if STV_HAS_EOS
    g_epic.tick(g_epic_room ? g_lobby.get() : nullptr,GetTickCount64());
#endif
    if (!g_lobby) return;
    std::string error;
    const auto now = GetTickCount64();
    if (!g_epic_room && !g_lobby_udp.poll(*g_lobby, now, error)) {
        g_menu_status = "LAN room: " + error;
        if (g_connecting) g_cancel_connect = true;
    }
    if (auto handoff = g_lobby->take_handoff()) {
        frontend_event("lobby_handoff", handoff->host ? 1 : 0,
                       stv::net::Lobby::ip_text(handoff->peer_ip) + ":" +
                       std::to_string(handoff->peer_game_port) + "/" + handoff->peer_name);
        g_pending_handoff = std::move(handoff);
    }
    if (g_lobby_last_state != int(g_lobby->state())) {
        g_lobby_last_state = int(g_lobby->state());
        frontend_event("lobby_state", unsigned(g_lobby_last_state));
    }
    const bool report = !frontend_report_path().empty();
    if (g_room_browser && g_password_prompt==PasswordPrompt::None && !selected_room() && !g_lobby->rooms().empty())
        select_room(g_lobby->rooms().front());
    service_quick_join(now);
    if (!g_lobby) return;
    if (report) {
        std::string rooms, members;
        for (const auto& room : g_lobby->rooms()) rooms += room.name + "/" + std::to_string(room.players) + ";";
        const auto roster = g_lobby->members();
        for (const auto& member : roster) members += member.name + ";";
        if (rooms != g_lobby_last_rooms) {
            g_lobby_last_rooms = rooms;
            frontend_event("lobby_rooms", g_lobby->rooms().size(), rooms);
        }
        if (members != g_lobby_last_members) {
            g_lobby_last_members = members;
            frontend_event("lobby_members", roster.size(), members);
        }
    }
    if (g_lobby->hosting()) {
        const auto& guest = g_lobby->peer_name();
        if (guest != g_room_guest) {
            g_room_notice = guest.empty() ? g_room_guest + " LEFT THE ROOM" : guest + " JOINED THE SHOW!";
            g_room_guest = guest;
            g_room_notice_until = now + 6000;
        }
    }
#if STV_HAS_EOS
    if (g_epic_room && g_epic.published() && g_room_view && g_lobby->state()==stv::net::LobbyState::Hosting) {
        g_start_solo = true; g_toast = "Public room open. Player 2 can join."; g_toast_until=now+4000;
    }
#endif
    if (g_host_solo && !g_host_booting && !g_net.on && g_lobby->can_start() && !g_room_view && !g_pending_handoff && g_lobby->state() == stv::net::LobbyState::Hosting) {
        // Drop-in: a player who picks this room walks straight into the running
        // game, like an arcade player inserting a coin. No host prompt.
        g_start_together = false; g_lobby->start(now);
    }
    if (g_net.session && g_lobby->state() == stv::net::LobbyState::Idle) g_disconnect_requested = true;
    if (!g_lobby->problem().empty()) {
        g_menu_status = g_lobby->problem();
        if (g_epic_room && g_room_view && !g_net.on && !g_connecting && g_lobby->state()==stv::net::LobbyState::Idle) {
            g_lobby->search(now); g_room_view=false; g_room_browser=true;
        }
    }
    static ULONGLONG previous_paint = 0;
    if ((g_room_browser || g_room_view) && now - previous_paint >= 100) {
        previous_paint = now;
        InvalidateRect(g_wnd, nullptr, FALSE);
    }
}

// Main-menu online board. Counting runs only while the title menu is up and no
// room is open; any failure (no network, no service config) shows OFF AIR.
stv::net::OnlineCensus online_census() {
#if STV_HAS_EOS
    return g_epic.census();
#else
    return {};
#endif
}
void service_census() {
#if STV_HAS_EOS
    static bool watching = false;
    const bool want = g_mode_menu && !g_net.on && !g_lobby && !scripted_run();
    if (want && !watching) {
        const auto fp = stv::net::fingerprint(g_m);
        std::string error;
        g_epic.watch(std::filesystem::path(exe_dir()) / L"eos-client.ini", g_settings.player_name,
                     {fp.build, fp.program, fp.profile, fp.vram_width, fp.visible_extra}, error);
        watching = true;
    } else if (!want && watching) {
        g_epic.unwatch(); watching = false;
    }
#endif
}

// Lit only when the census sees a public game with a seat this build can take.
bool quick_join_ready() {
    const auto census = online_census();
    return census.state == stv::net::OnlineCensus::State::Live && census.open > 0 &&
           !g_net.on && !g_lobby && !g_connecting && !scripted_run();
}
void start_quick_join() {
    if (!quick_join_ready()) {
        g_toast = "No open online games right now."; g_toast_until = GetTickCount64() + 3000; return;
    }
    // Same route as Multiplayer > Browse public games, so Back lands somewhere sane.
    g_mode_menu = false; g_title_submenu = true; g_host_mode.reset();
    g_pc_menu.open(false);
    g_pc_menu.enter(stv::host::PcMenuPage::Multiplayer);
    g_pc_menu.rows(menu_context());
    service_census();   // release the census session before the room session opens
    frontend_event("quick_join", 1);
    start_lobby_search(true);
    if (g_lobby) { g_quick_join = {}; g_quick_join.active = true; g_quick_join.started = GetTickCount64(); }
}
bool quick_join_candidate(const stv::net::LobbyRoom& room) {
    return room.compatible && !room.busy && !room.locked && room.players < 2 && room.identity.profile <= 1 &&
           std::find(g_quick_join.tried.begin(), g_quick_join.tried.end(), room.room_id) == g_quick_join.tried.end();
}
// Called from service_lobby while the browser is up: once the open rooms have a
// ping (or a short grace runs out) join the fastest one. Falls back to the normal
// browser after 8 s with nothing open or 3 failed attempts.
void service_quick_join(ULONGLONG now) {
    static bool busy = false;
    if (busy || !g_quick_join.active || !g_lobby || !g_room_browser || g_password_prompt != PasswordPrompt::None) return;
    if (g_net.on || g_pending_handoff) { g_quick_join = {}; return; }
    const stv::net::LobbyRoom* best = nullptr;
    bool unmeasured = false;
    for (const auto& room : g_lobby->rooms()) {
        if (!quick_join_candidate(room)) continue;
        if (room.ping_ms < 0) { unmeasured = true; if (!best) best = &room; continue; }
        if (!best || best->ping_ms < 0 || room.ping_ms < best->ping_ms) best = &room;
    }
    if (!best || g_quick_join.attempts >= 3) {
        if (!best && now - g_quick_join.started < 8000 && g_quick_join.attempts < 3) return;
        g_quick_join.active = false;
        g_menu_status = g_quick_join.attempts ? "QUICK JOIN FAILED - PICK A GAME OR HOST ONE"
                                              : "NO OPEN GAMES FOUND - PICK ONE OR HOST";
        return;
    }
    if (!g_quick_join.first_open) g_quick_join.first_open = now;
    // Wait briefly for pings so "fastest" is measured, but never stall the join.
    const ULONGLONG grace = best->ping_ms >= 0 ? 1200 : 3000;
    if (unmeasured && now - g_quick_join.first_open < grace) return;
    g_quick_join.tried.push_back(best->room_id);
    ++g_quick_join.attempts;
    g_quick_join.started = now; g_quick_join.first_open = 0;
    const auto chosen = *best;   // joining can replace the browser cache
    frontend_event("quick_join_pick", unsigned(std::max(chosen.ping_ms, 0)), chosen.name);
    select_room(chosen);
    busy = true;
    handle_lobby_key(VK_RETURN);
    busy = false;
}

const stv::net::LobbyRoom* selected_room() {
    if (!g_lobby) return nullptr;
    for (const auto& room : g_lobby->rooms())
        if (room.room_id == g_selected_room && room.address == g_selected_room_address) return &room;
    return nullptr;
}
void select_room(const stv::net::LobbyRoom& room) {
    g_selected_room = room.room_id;
    g_selected_room_address = room.address;
}

bool lobby_menu_lines(std::vector<std::string>& lines) {
    if (!g_lobby || (!g_room_browser && !g_room_view)) return false;
    if (g_epic_room && g_room_browser) {
        lines.push_back("PUBLIC GAMES   /   LOWEST PING FIRST");
        lines.push_back("-- HOST         SEATS   ACCESS         PING --");
        const auto& rooms = g_lobby->rooms();
        if (!selected_room() && !rooms.empty()) select_room(rooms.front());
        const auto* selected = selected_room();
        size_t index = selected ? size_t(selected - rooms.data()) : 0;
        size_t first = index / 6 * 6;
        for (size_t i=first; i<std::min(rooms.size(),first+6); ++i) {
            const auto& r=rooms[i];
            std::string state = !r.compatible ? "Version mismatch" : r.players==2 ? "Full" : r.busy ? "Starting" : r.locked ? "Password" : "Open";
            char row[96]{};
            const auto ping=r.ping_ms<0 ? "Measuring" : std::to_string(r.ping_ms)+" ms";
            std::snprintf(row,sizeof(row),"%s%-10s   %u/2     %-16s %s",i==index ? "> " : "  ",
                          r.name.c_str(),r.players,state.c_str(),ping.c_str());
            lines.push_back(row);
        }
        if (rooms.empty()) lines.push_back("Open seats appear here as hosts come online.");
        if (selected) lines.push_back(std::string(stv::host::game_mode_label(selected->identity.profile != 0)) + "    " +
            std::to_string(index+1) + " of " + std::to_string(rooms.size()) + " games");
        lines.push_back("{UD} CHOOSE   {A} JOIN   {B} BACK");
    } else if (g_room_browser) {
        lines.push_back(std::string(g_online_room ? "ONLINE ROOM" : "LAN ROOMS") + "  /  " + g_settings.player_name);
        lines.push_back("{UD} CHOOSE   {A} JOIN   {B} BACK");
        lines.push_back("");
        const auto& rooms = g_lobby->rooms();
        if (!g_selected_room && !rooms.empty()) select_room(rooms.front());
        for (const auto& room : rooms) {
            const bool selected = room.room_id == g_selected_room && room.address == g_selected_room_address;
            const std::string availability = !room.compatible ? "different build/profile" : room.busy ? "playing" :
                                             room.players >= 2 ? "full" : "ready";
            lines.push_back(std::string(selected ? "> " : "  ") + room.name + "  " + std::to_string(room.players) + "/2  " + availability + (room.identity.profile ? "  16:9" : "  4:3"));
            lines.push_back("    " + stv::net::Lobby::ip_text(room.address.ip) + ":" + std::to_string(room.game_port));
        }
        if (rooms.empty()) lines.push_back(g_online_room ? "Looking for the host..." : "Searching the local network...");
        if (g_selected_room && !selected_room()) lines.push_back("Selected room expired; choose another room.");
        lines.push_back("");
        lines.push_back(g_online_room ? "Host forwards UDP 27015 and 27016." : "Choose a room to use the host's game version.");
    } else {
        const auto state = g_lobby->state();
        lines.push_back(std::string(g_online_room ? "ONLINE" : "LAN") + "  /  CONTESTANT ROOM");
        lines.push_back(stv::host::game_mode_label(g_guest_room_profile.value_or(g_enhanced)));
        if (GetTickCount64() < g_room_notice_until) lines.push_back("[ " + g_room_notice + " ]");
        if (g_epic_room && g_lobby->hosting()) lines.push_back(g_room_password.empty() ? "Public game  /  Open seat" : "Public game  /  Password required");
        else if (g_online_room && g_lobby->hosting()) lines.push_back("Share your IP. Forward UDP 27015 and 27016.");
        lines.push_back("");
        for (const auto& member : g_lobby->members())
            lines.push_back(std::string(member.host ? "P1  " : "P2  ") + member.name + (member.own ? "  (you)" : ""));
        lines.push_back("");
        if (state == stv::net::LobbyState::Joining) lines.push_back("Requesting a place in the room...");
        else if (state == stv::net::LobbyState::Starting || state == stv::net::LobbyState::Handshaking)
            lines.push_back("Connecting both contestants...");
        else if (g_epic_room && g_lobby->hosting()) lines.push_back("Play begins when the room is published.");
        else if (g_lobby->hosting())
            lines.push_back(g_lobby->can_start()
                ? (g_host_solo ? "> Admit player 2 and resume  {A}" : "> Start together  {A}")
                : (g_host_solo ? "> Resume game  {A}" : "> Start solo  {A} - room stays open"));
        else if (state == stv::net::LobbyState::Joined) lines.push_back("Waiting for the host...");
        lines.push_back("{B} LEAVE ROOM");
    }
#if STV_HAS_EOS
    if (g_epic_room && !g_epic.status().empty()) lines.push_back(g_epic.status());
#endif
    return true;
}

// The server browser as a board: real columns, lowest ping first (Lobby sorts).
bool room_board(stv::host::RoomBoard& b) {
    if (!g_lobby || !g_room_browser) return false;
    const auto& rooms = g_lobby->rooms();
    if (!selected_room() && !rooms.empty()) select_room(rooms.front());
    const auto* selected = selected_room();
    const size_t index = selected ? size_t(selected - rooms.data()) : 0, first = index / 6 * 6;
    b.title = g_epic_room ? "PUBLIC SHOWS" : g_online_room ? "DIRECT CONNECT" : "LAN SHOWS";
    for (size_t i = first; i < std::min(rooms.size(), first + 6); ++i) {
        const auto& r = rooms[i];
        stv::host::RoomBoardRow row;
        row.host = r.name; row.ping = r.ping_ms; row.lan = !g_epic_room; row.selected = selected && i == index;
        row.joinable = r.compatible && !r.busy && r.players < 2;
        row.seats = !r.compatible ? "UPDATE" : r.players >= 2 ? "FULL" : r.busy ? "BUSY" : r.locked ? "LOCKED" : "1/2";
        b.rows.push_back(std::move(row));
    }
    b.total = int(rooms.size());
    if (g_epic_room) {
        std::string status;
#if STV_HAS_EOS
        status = g_epic.status();
#endif
        if (status.empty() || status.rfind("Searching", 0) == 0 || status.rfind("Connecting", 0) == 0) b.empty = "TUNING IN TO THE NETWORK...";
        else if (status.rfind("No public", 0) == 0) b.empty = "NO SHOWS ON AIR - HOST ONE!";
        else b.empty = "NO SIGNAL - CHECK CONNECTION OR PLAY LAN";
    } else b.empty = g_online_room ? "CALLING THE HOST..." : "SEARCHING THE LOCAL NETWORK...";
    if (selected) b.detail = std::string(stv::host::game_mode_label(selected->identity.profile != 0)) +
                             "   " + std::to_string(index + 1) + " OF " + std::to_string(rooms.size());
    else b.detail = g_online_room ? "HOST FORWARDS UDP 27015 AND 27016" : g_epic_room ? "LOWEST PING FIRST" : "";
    b.status = g_selected_room && !selected ? "THAT SHOW ENDED - PICK ANOTHER" : g_menu_status;
    b.controls = "{UD} CHOOSE   {A} JOIN   {B} BACK";
    return true;
}

bool handle_lobby_key(WPARAM key) {
    if (!g_lobby || (!g_room_browser && !g_room_view)) return false;
    if (key == VK_ESCAPE) {
        if (g_host_solo && !g_net.on) { g_record_local = true; g_host_solo = false; }
        close_lobby(); g_menu_status.clear(); return true;
    }
    if (g_room_browser) {
        const auto& rooms = g_lobby->rooms();
        if (!rooms.empty() && (key == VK_UP || key == VK_DOWN)) {
            std::size_t index = rooms.size();
            for (std::size_t i = 0; i < rooms.size(); ++i)
                if (rooms[i].room_id == g_selected_room && rooms[i].address == g_selected_room_address) index = i;
            if (index == rooms.size()) index = key == VK_UP ? rooms.size() - 1 : 0;
            else index = (index + rooms.size() + (key == VK_UP ? -1 : 1)) % rooms.size();
            select_room(rooms[index]); g_menu_status.clear();
        } else if (key == VK_RETURN) {
            if (const auto* room = selected_room()) {
                if (g_epic_room && room->locked && room->compatible && !room->busy && room->players<2 && g_room_password.empty()) {
                    g_password_prompt=PasswordPrompt::Join; g_password_draft.clear(); g_password_cursor=0;
                    g_password_room=room->room_id; g_password_address=room->address; return true;
                }
                g_lobby->set_password(g_epic_room ? g_room_password : "");
                g_room_password.clear();
                const auto selected = *room; // joining can replace the browser cache
                if (!selected.busy && selected.players < 2 && selected.compatible &&
                    selected.identity.profile <= 1 && bool(selected.identity.profile) != g_enhanced) {
                    // Check the host's profile against our ROM without disturbing
                    // the current game while the guest is only waiting in a room.
                    auto candidate = std::make_unique<Machine>();
                    std::string error;
                    if (!stv::gsp::load_imported_roms(*candidate,g_rom_path,error)) {
                        g_menu_status = error; return true;
                    }
                    if (selected.identity.profile) {
                        candidate->enhanced = true;
                        candidate->set_wide(1024,137);
                        if (!stv::gsp::apply_enhanced(*candidate,137)) {
                            g_menu_status = "Cannot load the host's widescreen profile."; return true;
                        }
                    }
                    const auto fp = stv::net::fingerprint(*candidate);
                    frontend_event("room_profile_selected", selected.identity.profile);
                    g_lobby->set_search_identity({fp.build, fp.program, fp.profile, fp.vram_width, fp.visible_extra});
                }
                if (g_lobby->join(selected, g_epic_room ? 1 : g_lobby_game_socket->local_port(), GetTickCount64())) {
                    g_guest_room_profile = selected.identity.profile != 0;
                    g_room_browser = false; g_room_view = true; g_menu_status.clear(); service_lobby();
                } else g_menu_status = g_lobby->problem();
            } else g_menu_status = "Choose an available room.";
        }
    } else if (key == VK_RETURN && g_lobby->hosting() && !g_epic_room) {
        if (!g_host_solo || (!g_lobby->can_start() && g_lobby->members().size() == 1)) {
            g_start_together = g_lobby->can_start();
            g_start_solo = true; return true;
        }
        if (!g_lobby->start(GetTickCount64())) g_menu_status = g_lobby->problem();
        else { g_menu_status.clear(); service_lobby(); }
    }
    return true;
}

bool service_frontend_requests() {
    if (g_start_solo) {
        g_start_solo = false;
        if (!g_host_solo) {
            if (!reset_coupled_game()) return true;
            g_host_booting = true;
            g_room_boot_cmos = g_m.cmos; g_room_history.clear(); g_room_frames = 0;
        }
        g_host_solo = true;
        g_room_view = g_title_submenu = g_menu = g_paused = false;
        frontend_event("room_solo", g_room_frames);
        sync_menu_input();
        return true;
    }
    if (g_restart_requested || g_disconnect_requested) {
        const bool closing_public = g_close_room_requested && g_epic_room && (g_host_solo || g_net.host);
        g_close_room_requested = false;
        const bool continue_host = !closing_public && g_disconnect_requested && g_net.host && g_lobby && !g_mode_menu;
        const bool depart_guest = g_disconnect_requested && !g_net.host;
        const auto departed = g_net.contestant;
        const bool was_online_room = g_online_room, was_epic_room = g_epic_room;
        const auto password = g_room_password;
        retain_room_scores();
        const bool restore_guest_cmos = g_net.on && !g_net.host;
        g_restart_requested = g_disconnect_requested = false;
        if (restore_guest_cmos) {
            if (!g_net.local_cmos || g_net.local_cmos->size() != g_m.cmos.size()) {
                g_menu_status = "Cannot restore the local CMOS image: guest ownership is missing.";
                g_menu = g_paused = true;
                sync_menu_input();
                InvalidateRect(g_wnd, nullptr, FALSE);
                return true;
            }
            g_m.cmos = *g_net.local_cmos;
        }
        save_cmos();
        if (g_net.on && g_net.session && !g_net.ended) net_report("left");
        close_lobby();
        g_net = NetPlay{};
        g_audio.set_online_mode(false);
        if (closing_public && !g_mode_menu) {
            g_host_solo=false; g_record_local=true; g_snd.on_access={};
            g_menu=g_paused=false; g_toast="Public room closed"; g_toast_until=GetTickCount64()+4000;
            sync_menu_input(); return true;
        }
        if (continue_host) {
            // The departed contestant's character dies, as if hit on their last life.
            if (stv::host::drop_player(g_m, 1)) frontend_event("player_dropped", 2, departed);
            g_host_solo = true;
            g_room_password = password;
            start_lobby_host(was_online_room,was_epic_room);
            g_room_view = g_menu = g_paused = false;
            g_snd.on_access = {};
            frontend_event("room_continues", g_room_frames);
            g_toast = departed + " LEFT THE SHOW"; g_toast_until = GetTickCount64()+5000;
            sync_menu_input();
            return true;
        }
        g_record_local = g_host_solo = false; g_room_history.clear(); g_room_frames = 0; g_room_boot_cmos.clear();
        if (depart_guest) g_mode_menu = true;
        const bool reset = reset_coupled_game();
        g_menu = g_paused = g_mode_menu || !reset;
        sync_menu_input();
        InvalidateRect(g_wnd, nullptr, FALSE);
        return true;
    }
    if (!g_pending_handoff || g_net.on) return false;
    const auto handoff = *g_pending_handoff;
    g_pending_handoff.reset();
    g_room_browser = g_room_view = false;
    g_menu = false;
    sync_menu_input();
    g_net = NetPlay{};
    std::string error;
    const bool learn_port = g_online_room && handoff.host && g_lobby_game_socket;
    if (learn_port) g_lobby_game_socket->expect_ip(handoff.peer_ip);
#if STV_HAS_EOS
    if (g_epic_room) g_net.udp = g_epic.transport(handoff);
#endif
    const bool have_peer = bool(g_net.udp) || learn_port || (g_lobby_game_socket && g_lobby_game_socket->set_peer(
        stv::net::Lobby::ip_text(handoff.peer_ip), handoff.peer_game_port, error));
    const bool resume_host = g_host_solo && handoff.host;
    const bool change_profile = !handoff.host && g_guest_room_profile && *g_guest_room_profile != g_enhanced;
    const bool ready = have_peer && (resume_host ||
        (change_profile ? select_profile(*g_guest_room_profile) : reset_coupled_game()));
    if (!ready) {
        if (!error.empty()) g_menu_status = "LAN start: " + error;
        close_lobby();
        g_menu = true; g_paused = true; sync_menu_input();
        return true;
    }
    if (!resume_host) g_record_local = g_host_solo = false;
    g_net.on = true;
    g_net.contestant = handoff.peer_name;
    g_net.host = handoff.host;
    g_net.peer = stv::net::Lobby::ip_text(handoff.peer_ip);
    g_net.port = handoff.host ? handoff.local_game_port : handoff.peer_game_port;
    if (!g_epic_room) g_net.udp = std::move(g_lobby_game_socket);
    configure_net_diagnostics();
    if (net_connect(g_rom_path)) {
        g_title_submenu = false;
        {
            if (g_lobby && g_lobby->established(handoff.session_token, GetTickCount64()))
                frontend_event("lobby_established", handoff.session_token, handoff.peer_name);
            else frontend_event("lobby_error", 0, "Game handshake completed without a live room handoff");
        }
        g_toast = "Online with " + handoff.peer_name + ": you are player " + (g_net.host ? "1" : "2");
        if (!g_audio.ok()) g_toast += ". Audio output unavailable.";
        g_toast_until = GetTickCount64() + 5000;
        if (g_audio.ok()) g_menu_status.clear();
    } else {
        const bool restore_public = g_epic_room;
        const auto restore_password = g_room_password;
        if (g_menu_status.empty()) g_menu_status = g_cancel_connect ? "Connection cancelled." : "Could not start the online game.";
        close_lobby();
        if (!g_net.host && g_net.local_cmos) g_m.cmos = *g_net.local_cmos;
        g_net = NetPlay{};
        if (resume_host && restore_public) {
            g_room_password = restore_password;
            start_lobby_host(true,true);
            g_room_view=g_paused=g_menu=false;
            g_toast="Guest connection lost. Your game continues."; g_toast_until=GetTickCount64()+5000;
            sync_menu_input(); return true;
        }
        if (!g_host_solo) (void)reset_coupled_game();
        g_menu = true; g_paused = true; sync_menu_input();
    }
    InvalidateRect(g_wnd, nullptr, FALSE);
    return true;
}

StartContext start_context(int player) {
    const Machine& owner=g_net.on && g_net.mr ? *g_net.mr : g_m;
    if (g_net.on && player == 0) player = g_net.host ? 0 : 1;
    const auto scene=game_scene_state(owner);
    const auto lives=owner.ram[((player ? 0x01086520u : 0x01086360u)-0x01000000u)>>4];
    if (scene == 0x30 && !g_net.on) return StartContext::Attract;
    if ((scene == 0x10 || scene == 0x18 || scene == 0x50) && lives == 0) return StartContext::Continue;
    return StartContext::Other;
}

// Pickup card possession (host presentation): 1 while `player` still holds the item
// a card names, 0 once it is gone, -1 when possession is not observable (fixed hold).
// Weapons: the torso process WPN_TYP (PDATA+152; 1 spray, 2 pod, 3 lobber, 4 rockets).
int pickup_held(int player, std::uint16_t id) {
    namespace g = stv::gsp;
    using V = g::Variant;
    if (!g_m.enhanced || player < 0 || player > 1) return -1;
    if (game_scene_state(g_m) != 0x10) return 0;   // left the arena (death, game over, attract)
    const auto& pl = g_m.variants.player[std::size_t(player)];
    constexpr u32 kPlyrPrcs = 0x010de2b0, kWpnTyp = 0x198, kLegPrc = 0x2c0, kShoeCnt = 0x180;
    const u32 torso = g::rlong(g_m, kPlyrPrcs + u32(player) * 32);
    auto proc_ok = [](u32 p) {   // retail process pool (variants.cpp kProcPool/kProcStride)
        const u32 off = p - 0x01086790u;
        return off < 240u * 0x5a0u && off % 0x5a0u == 0;
    };
    auto weapon = [&](unsigned type) { return proc_ok(torso) && g::rfield(g_m, torso + kWpnTyp, 16) == type ? 1 : 0; };
    if (id >= g::kBasePickupToast) {
        switch (g::BasePickup(id - g::kBasePickupToast)) {
        case g::BasePickup::Spread: return weapon(1);
        case g::BasePickup::Pods: return weapon(2);
        case g::BasePickup::Lobber: return weapon(3);
        case g::BasePickup::Rockets: return weapon(4);
        case g::BasePickup::SpeedShoes: {
            if (!proc_ok(torso)) return 0;
            const u32 legs = g::rlong(g_m, torso + kLegPrc);
            return proc_ok(legs) && g::rfield(g_m, legs + kShoeCnt, 16) != 0 ? 1 : 0;
        }
        default: return -1;
        }
    }
    if (V(id) == V::Clone) return pl.clone || pl.extra_pending ? 1 : 0;
    if (V(id) == V::LastStand) return pl.last_stand ? 1 : 0;
    using Fm = g::VariantFamily;
    switch (g::variant_family(V(id))) {
    case Fm::Spread: case Fm::Shotgun: return weapon(1);
    case Fm::Pod: return weapon(2);
    case Fm::Lobber: return weapon(3);
    case Fm::Rocket: return weapon(4);
    case Fm::Rifle: return pl.gun == id ? 1 : 0;
    case Fm::Shield: return pl.ring == id ? 1 : 0;
    case Fm::Boots: return pl.shoe == id ? 1 : 0;
    case Fm::Helper: return pl.aura[std::size_t(g::AuraSlot::Helper)].var == id ? 1 : 0;
    case Fm::ExtraMan: return pl.last_stand || pl.aura[std::size_t(g::AuraSlot::Extra)].var == id || pl.clone ? 1 : 0;
    default: return -1;   // blades, smart bombs: no observable end
    }
}

// Options menu: draw the chosen crosshair (P1 and P2 colours). A wide box (the options-board
// detail card) centres the pair in it; a single row places it at the row's right edge.
void draw_crosshair_preview(HDC dc, const std::string& line, RECT row) {
    namespace ch = stv::host::crosshair;
    if (line.find("AIM CROSSHAIR") == std::string::npos || g_crosshair_style == ch::Style::Off) return;
    static std::vector<ch::Pixel> px;
    const int h = row.bottom - row.top, w = row.right - row.left;
    const bool card = h * 2 > w / 3;   // tall box: detail card
    const int unit = card ? std::max(1, std::min(h / 16, w / 36)) : std::max(1, (h - 2) / 13);
    for (int p = 0; p < 2; ++p) {
        px.clear();
        ch::rasterise(g_crosshair_style, p, 0, 0, false, false, px);
        const int cx = card ? row.left + w / 2 - unit / 2 + unit * (p ? 9 : -9)
                            : row.right - unit * (8 + 16 * (1 - p));
        const int cy = card ? row.top + std::min(h / 2, unit * 10) - unit / 2 : row.top + h / 2 - unit / 2;
        HBRUSH dc_brush = static_cast<HBRUSH>(GetStockObject(DC_BRUSH));
        for (const auto& q : px) {
            const COLORREF c = RGB((q.rgb >> 16) & 255, (q.rgb >> 8) & 255, q.rgb & 255);
            SetDCBrushColor(dc, c);
            const RECT r{cx + q.x * unit, cy + q.y * unit, cx + (q.x + 1) * unit, cy + (q.y + 1) * unit};
            FillRect(dc, &r, dc_brush);
        }
    }
}

std::string menu_value(stv::host::PcMenuItem item) {
    using I = stv::host::PcMenuItem;
    switch (item) {
    case I::Glow: case I::Sharpen: case I::Curvature:
    case I::Atmosphere: case I::SpriteRim: case I::ContactShadows: case I::WetMaterials:
    case I::HeatDistortion: case I::EmissiveSpill: case I::CinematicGrade: case I::RtBounce: case I::VolumetricLight: {
        const char* levels[]={"off","low","medium","high"};
        if(item==I::VolumetricLight) return levels[g_settings.vol_light];
        if(item==I::RtBounce) return levels[g_settings.rt_bounce];
        if(item==I::Glow) return levels[g_settings.glow];
        if(item==I::Sharpen) return levels[g_settings.sharpen];
        if(item==I::Curvature) return levels[g_settings.curvature];
        if(item==I::Atmosphere) return levels[g_settings.atmosphere];
        if(item==I::SpriteRim) return levels[g_settings.sprite_rim];
        if(item==I::ContactShadows) return levels[g_settings.contact_shadows];
        if(item==I::WetMaterials) return levels[g_settings.wet_materials];
        if(item==I::HeatDistortion) return levels[g_settings.heat_distortion];
        if(item==I::EmissiveSpill) return levels[g_settings.emissive_spill];
        return levels[g_settings.cinematic_grade];
    }
    case I::EnhanceAll: return g_settings.enhance ? "on" : "off";
    case I::RoomCinema: return stv::host::room_cinema_quality_name(unsigned(g_settings.room_cinema));
    case I::Particles: return g_settings.particles ? "on" : "off";
    case I::Blood: return g_settings.blood ? "on" : "off";
    case I::Debris: return g_settings.debris ? "on" : "off";
    case I::Smoke: return g_settings.smoke ? "on" : "off";
    case I::Fire: return g_settings.fire ? "on" : "off";
    case I::Shockwaves: return g_settings.shockwaves ? "on" : "off";
    case I::PersistentGore: return g_settings.persistent_gore ? "on" : "off";
    case I::Destruction: return g_settings.destruction ? "on" : "off";
    case I::WeaponImpacts: return g_settings.weapon_impacts ? "on" : "off";
    case I::FluidSmoke: return g_settings.fluid_smoke ? "on" : "off";
    case I::HardwareRT: return g_settings.hardware_rt ? (g_resident_effects.dxr_error().empty() ? "on" : "unavailable") : "off";
    case I::VisualPreset: {
        const int p = stv::host::detect_visual_preset(g_settings);
        return p < 0 ? "custom" : stv::host::kVisualPresetNames[p];
    }
    case I::ExplosiveDebris: return g_settings.explosive_debris ? "on" : "off";
    case I::MuzzleFlash: return g_settings.muzzle_flash ? "on" : "off";
    case I::Brass: return g_settings.brass ? "on" : "off";
    case I::Voxels: return g_settings.voxels ? "on" : "off";
    case I::CombatFeedback: case I::CameraShake: case I::ZoomPunch:
    case I::HitFlash: case I::EdgeEffects: case I::WeaponSignatures: {
        const char* levels[]={"off","low","medium","high"};
        const int value=item==I::CombatFeedback?g_settings.combat_feedback:
            item==I::CameraShake?g_settings.camera_shake:
            item==I::ZoomPunch?g_settings.zoom_punch:
            item==I::HitFlash?g_settings.hit_flash:
            item==I::EdgeEffects?g_settings.edge_effects:
            g_settings.weapon_signatures;
        return levels[value];
    }
    case I::ReduceShake: return g_settings.reduce_shake ? "on" : "off";
    case I::ReduceFlashing: return g_settings.reduce_flashing ? "on" : "off";
    case I::ReduceMotion: return g_settings.reduce_motion ? "on" : "off";
    case I::WindowScale: return g_settings.window_scale ? std::to_string(g_settings.window_scale) + "x" : "automatic";
    case I::Fullscreen: return g_fullscreen ? "on" : "off";
    case I::FullscreenMode: return g_settings.exclusive_fullscreen ? "EXCLUSIVE" : "BORDERLESS";
    case I::Scaling: return scale_name();
    case I::PixelFilter: return stv::host::video_filter_name(static_cast<stv::host::VideoFilterMode>(g_settings.filter));
    case I::RunAhead: return g_settings.run_ahead ? std::to_string(g_settings.run_ahead) + (g_settings.run_ahead == 1 ? " frame" : " frames") : "Off";
    case I::FrameRate: return g_settings.unlocked_fps ? "UNLOCKED" : "display sync";
    case I::Vsync: if (g_settings.unlocked_fps) return g_settings.vsync ? "on (display refresh)" : "off (tearing)";
                   return g_settings.vsync ? "on (desktop sync)" : "off";
    case I::ShowFps: return g_settings.show_fps ? "on" : "off";
    case I::VariantNotify: return g_settings.variant_notify ? "on" : "off";
    case I::UpdateCheck: return g_settings.update_check ? "on" : "off";
    case I::ScorePopups: return g_settings.score_popups ? "on" : "off";
    case I::Announcer: {
        static constexpr const char* names[4] = {"off", "rarely", "normal", "frequent"};
        return names[std::clamp(g_settings.announcer, 0, 3)];
    }
    case I::RoomClearShow: return g_settings.room_clear_show ? "on" : "off";
    case I::ItemNames: return g_settings.item_names ? "on" : "off";
    case I::OutfitP1: case I::OutfitP2: {
        const int p = item == I::OutfitP2;
        return stv::host::outfit::kOutfits[std::size_t(std::clamp(g_settings.outfit[std::size_t(p)], 0, int(stv::host::outfit::kOutfits.size()) - 1))].name;
    }
    case I::PrizeBursts: return g_settings.prize_bursts ? "on" : "off";
    case I::InstantReplay: return g_settings.instant_replay ? "on" : "off";
    case I::HostMode: return stv::host::game_mode_label(g_host_mode.value_or(g_enhanced));
    case I::PlayfieldProfile: return g_enhanced ? "16:9 enhanced" : "reference";
    case I::MasterVolume: return std::to_string(g_settings.volume) + "%";
    case I::Mute: return g_settings.muted ? "on" : "off";
    case I::SoundChannels: return g_settings.extended_sound ? "Extended" : "Arcade";
    case I::Reverb: return g_settings.reverb == 2 ? "Arena" : g_settings.reverb == 1 ? "Studio" : "Off";
    case I::StereoWidth: return g_settings.audio_wide ? "Wide" : "Mono";
    case I::HiFiAudio: return g_settings.audio_hifi ? "on" : "off";
    case I::HiResAudio: return g_settings.hires_audio ? "on" : "off";
    case I::KillTick: return g_settings.kill_tick ? "on" : "off";
    case I::SwapPads: return g_swap_pads ? "pad 1 -> P2, pad 2 -> P1" : "pad 1 -> P1, pad 2 -> P2";
    case I::ButtonPrompts: return stv::host::prompts::style_name(g_settings.prompt_style);
    case I::StickDeadzone: return std::to_string((g_deadzone * 100 + 16383) / 32767) + "%";
    case I::Crosshair: return stv::host::crosshair::style_name(g_crosshair_style);
    case I::PlayerName: return g_settings.player_name;
    default: return "";
    }
}

const char* menu_help(stv::host::PcMenuItem item) {
    using I = stv::host::PcMenuItem;
    switch (item) {
    case I::Resume: return "RETURN TO THE SHOW";
    case I::LocalCoop: return "TWO CONTESTANTS / ONE SHARED ARENA";
    case I::RoomScores: return "HIGH SCORES FROM SHARED GAMES ON THIS PC";
    case I::PublicBrowser: return "CHOOSE A GAME / FASTEST CONNECTIONS FIRST";
    case I::PublicHost: return "PLAY SOLO UNTIL PLAYER TWO DROPS IN";
    case I::Connections: return "LOCAL NETWORK AND DIRECT IP PLAY";
    case I::DirectJoin: return "CONNECT TO A HOST BY IPV4 ADDRESS OR NAME";
    case I::DirectHost: return "OPEN AN ONLINE ROOM FOR A FRIEND";
    case I::FindRooms: return "FIND HOSTS ON YOUR LOCAL NETWORK";
    case I::HostGame: return "OPEN A ROOM ON YOUR LOCAL NETWORK";
    case I::Multiplayer: return "HOST OR JOIN ONLINE AND LAN GAMES";
    case I::Options: return "VIDEO / ENHANCE / AUDIO / CONTROLS";
    case I::Video: return "PICTURE / FULLSCREEN / PERFORMANCE";
    case I::Enhance: return "COSMETIC EFFECTS / ORIGINAL GAMEPLAY";
    case I::EnhanceAll: return "MASTER SWITCH / INDIVIDUAL CHOICES ARE PRESERVED";
    case I::Fire: return "FOUR EXPLOSION PATTERNS / REQUIRES ENHANCE ON";
    case I::Shockwaves: return "EXPANDING PRESSURE RING / LOCAL HEAT DISTORTION";
    case I::PersistentGore: return "BLOOD POOLS, WALL RUNS AND BLOODY BOOT PRINTS";
    case I::Destruction: return "FLESH, PLATING AND DISCHARGING ORB CORES";
    case I::WeaponImpacts: return "BALLISTIC, GRENADE AND ENERGY IMPACTS";
    case I::FluidSmoke: return "LIT SMOKE ROLLS AROUND WALLS AND RESPONDS TO SHOTS";
    case I::HardwareRT: return "DXR 1.1 / ROOM MOODS, LIVE LIGHTS AND SPRITE SHADOWS";
    case I::RtBounce: return "RADIANCE CASCADES / LIGHT BOUNCES OFF FLOORS, WALLS AND BLASTS";
    case I::VolumetricLight: return "RAY-TRACED BEAMS IN HAZE AND SMOKE / ACTORS CUT SHADOW SHAFTS";
    case I::Atmosphere: return "SUBTLE ROOM HAZE / LIGHT CONES / DRIFTING DUST";
    case I::SpriteRim: return "PIXEL-EDGE RIM LIGHT / ORIGINAL SPRITE ART PRESERVED";
    case I::ContactShadows: return "CHEAP 2.5D GROUND CONTACT / HUD EXCLUDED";
    case I::WetMaterials: return "BLOOD / OIL SHEENS / RIPPLES AT SMOKE EDGES";
    case I::HeatDistortion: return "SHORT LOCAL WARP AROUND FIRE / NO FULL-SCREEN REFRACTION";
    case I::EmissiveSpill: return "DIRECTIONAL COLOR LEAK FROM BRIGHT SPRITES AND LAMPS";
    case I::CinematicGrade: return "SUBTLE PER-ROOM LUT-LIKE COLOR GRADE / HUD UNCHANGED";
    case I::RoomCinema: return "OFF / LOW / MEDIUM / HIGH / BOSS + AUDIO ROOM PRESENTATION";
    case I::ExplosiveDebris: return "BLASTS THROW FLESH AND STEEL / PERSISTENT GORE KEEPS THE MARKS";
    case I::MuzzleFlash: return "DIRECTIONAL FLASH AT WEAPON DISCHARGE";
    case I::Brass: return "SPINNING CASINGS BOUNCE AND SETTLE";
    case I::Voxels: return "3D CUBE FRAGMENTS / COSMETIC PHYSICS";
    case I::CombatFeedback: return "MASTER LEVEL / PRESENTATION ONLY / LOW SAVES GPU WORK";
    case I::CameraShake: return "CAMERA SHAKE ON BOSS PART BREAKS AND PLAYER DEATHS";
    case I::ZoomPunch: return "BRIEF ZOOM ON BOSS PART BREAKS AND PLAYER DEATHS";
    case I::HitFlash: return "CONTROLLED IMPACT FLASH / REDUCED BY ACCESSIBILITY OPTION";
    case I::EdgeEffects: return "VIGNETTE + CHROMATIC EDGE SPLIT / COSMETIC POST ONLY";
    case I::WeaponSignatures: return "SIX WEAPON FAMILIES / MUZZLE, WAKE, IMPACT, RICOCHET";
    case I::ReduceShake: return "SUPPRESSES IMPACT CAMERA SHAKE";
    case I::ReduceFlashing: return "SUPPRESSES HIT FLASH AND EDGE PULSES";
    case I::ReduceMotion: return "SUPPRESSES IMPACT ZOOM PUNCH";
    case I::Blood: return "BLOOD DROPLETS / COSMETIC GRAVITY AND SPLATS";
    case I::Audio: return "VOLUME / SOUND CHANNELS / REVERB / STEREO / HI-FI";
    case I::SoundChannels: return g_settings.extended_sound ? "EXTRA SOUND BOARDS / SPEECH NO LONGER CUTS GUNFIRE"
                                                            : "ONE BOARD, ORIGINAL PRIORITIES / SOUNDS CAN CUT EACH OTHER";
    case I::Reverb: return "ROOM ECHO / STUDIO: THE TV SET / ARENA: A BIG HALL";
    case I::StereoWidth: return "STEREO SPREAD / SUMS CLEANLY TO MONO";
    case I::HiFiAudio: return "SMOOTHS 8-BIT HASH / CABINET BASS / CLIP-FREE LIMITER";
    case I::HiResAudio: return "CHIP-EXACT HI-RES FM / ALIAS-FREE SAMPLES / STEREO";
    case I::KillTick: return "A SOFT TICK FOR EVERY ENEMY KILL (WIDESCREEN)";
    case I::Controls: return "REMAP KEYS AND PADS / TUNE YOUR STICKS";
    case I::VariantNotify: return "PICKUP TOAST NAMES THE VARIANT / PRESENTATION ONLY";
    case I::UpdateCheck: return "MAIN MENU SHOWS A NOTICE WHEN A NEW VERSION IS OUT";
    case I::ScorePopups: return "KILL STREAK METER";
    case I::Announcer: return "ULTRA KILL! HE'S ON FIRE! / HOW OFTEN THE SHOW SHOUTS";
    case I::RoomClearShow: return "MARQUEE BANNER, ROOM STATS AND CONFETTI CANNONS";
    case I::ItemNames: return "NAMES EVERY WEAPON, POWER-UP AND PRIZE YOU PICK UP";
    case I::VisualPreset: return "{LR} LOW, MEDIUM, HIGH OR ULTRA (EVERYTHING ON, MAXED)";
    case I::OutfitP1: case I::OutfitP2: return "{LR} CHANGE SUIT";
    case I::Character: return "PICK EACH PLAYER'S CONTESTANT AND STYLE";
    case I::PrizeBursts: return "CASH AND SPARKLES BURST FROM COLLECTED PRIZES";
    case I::InstantReplay: return "REPLAYS THE ROOM'S BIGGEST KILL BURST IN SLOW MOTION";
    case I::HostMode: return g_host_mode.value_or(g_enhanced) != g_enhanced && g_record_local
        ? "HOSTING THIS MODE STARTS A NEW GAME" : "{LR} CHOOSE THE MODE GUESTS WILL PLAY";
    case I::MainMenu: return "CHOOSE ORIGINAL ARCADE OR CUSTOM WIDESCREEN / ENDS THIS GAME";
    case I::RestartGame: return "ENDS THIS GAME / CONFIRMATION REQUIRED";
    case I::OperatorMenu: case I::SoundTest: return "OPENS THE ORIGINAL ARCADE OPERATOR MENU";
    case I::Quit: return "LEAVE THE SHOW / CONFIRMATION REQUIRED";
    case I::RunAhead: return "PREDICT LOCAL VIDEO / HIGHER VALUES USE MORE CPU";
    case I::FrameRate: return "UNLOCKED: BORDERLESS FULLSCREEN, NO FPS CAP / GAME SPEED STAYS EXACT";
    case I::Vsync: return "DISPLAY SYNC ONLY / GAME SPEED STAYS EXACT";
    case I::PixelFilter: return "GUEST: ARCADE / ROYALE: FINE MASK / LOTTES: FAST";
    case I::Glow: return "BRIGHT-PIXEL LIGHT SPILL / NOT OBJECT LIGHTING";
    case I::Sharpen: return "CONTRAST-ADAPTIVE DETAIL / ZERO CHANGES NO PIXELS";
    case I::Curvature: return "OPTIONAL TUBE SHAPE / OFF KEEPS STRAIGHT EDGES";
    case I::Scaling: return "CHOOSE HOW THE PICTURE FITS YOUR SCREEN";
    case I::FullscreenMode: return "BORDERLESS KEEPS ALT-TAB INSTANT / EXCLUSIVE CAN RAISE THE DISPLAY RATE";
    case I::StickDeadzone: return "RAISE TO STOP DRIFT / LOWER FOR SENSITIVITY";
    case I::Crosshair: return "WIDESCREEN RIGHT STICK AIM / CIRCLES EACH PLAYER";
    case I::ResetControls: return "RESTORE KEYBOARD AND CONTROLLER DEFAULTS";
    case I::ButtonPrompts: return "AUTO SHOWS THE KEYBOARD OR PAD YOU LAST USED (XBOX UNTIL A PAD IS KNOWN)";
    default: return "{LR} ADJUSTS / SETTINGS SAVE AUTOMATICALLY";
    }
}

// Reuse the menu surface while navigating. Only the final blit reaches
// the window, after the background, highlight and lettering are complete.
class MenuPaintSurface {
    HDC memory_ = nullptr;
    HBITMAP bitmap_ = nullptr;
    HGDIOBJ original_ = nullptr;
    int width_ = 0, height_ = 0;
public:
    ~MenuPaintSurface() {
        if (original_) SelectObject(memory_, original_);
        if (bitmap_) DeleteObject(bitmap_);
        if (memory_) DeleteDC(memory_);
    }
    HDC acquire(HDC window, int width, int height) {
        if (!memory_) memory_ = CreateCompatibleDC(window);
        if (!memory_) return nullptr;
        if (bitmap_ && width_ == width && height_ == height) return memory_;
        HBITMAP next = CreateCompatibleBitmap(window, width, height);
        if (!next) return nullptr;
        HGDIOBJ prior = SelectObject(memory_, next);
        if (!prior || prior == HGDI_ERROR) { DeleteObject(next); return nullptr; }
        if (bitmap_) DeleteObject(bitmap_);
        else original_ = prior;
        bitmap_ = next;
        width_ = width;
        height_ = height;
        return memory_;
    }
};

bool crosshair_angle(int p, const stv::host::crosshair::Tracker& tracker, double& angle) {
    // Online, the local controls always come from the first logical pad.
    const int local = g_net.host ? 0 : 1;
    if ((g_net.on && (p != local || !g_net.script.empty())) || !g_script1.empty()) {
        angle = tracker.angle;
        return tracker.aiming;
    }
    const int controls = g_net.on ? 0 : p;
    if (g_pad_bindings.uses(controls, stv::host::PadRightStick)) return false;
    const auto s = g_pad_router.game(g_swap_pads ? 1 - controls : controls);
    // Virtual stick buttons use the configured radial deadzone without firing hysteresis.
    if (!(s.buttons & stv::host::PadRightStick) || !s.aim) return false;
    return stv::host::crosshair::aim_angle(u16((s.aim << 10) | (s.fire << 4)), angle);
}

// The PC menu page as a game-show board (options_board_win.hpp): same rows, values and help as
// the line menu, with an icon per submenu/command, sections on the pause page and a breadcrumb.
stv::host::BoardIcon menu_icon(stv::host::PcMenuItem item) {
    using I = stv::host::PcMenuItem;
    using B = stv::host::BoardIcon;
    switch (item) {
    case I::Options: return B::Gear;          case I::Video: return B::Monitor;      case I::Audio: return B::Speaker;
    case I::Controls: return B::Pad;          case I::Game: return B::Joystick;      case I::Enhance: return B::Spark;
    case I::Multiplayer: case I::LocalCoop: return B::People;                        case I::Character: return B::Head;
    case I::Resume: return B::Play;           case I::MainMenu: return B::House;     case I::Quit: return B::Door;
    case I::RestartGame: return B::Restart;   case I::OperatorMenu: case I::SoundTest: return B::Wrench;
    case I::Connections: case I::HostGame: case I::DirectHost: case I::FindRooms: case I::DirectJoin:
    case I::PublicHost: case I::PublicBrowser: return B::Antenna;
    case I::UpdateCheck: return B::Download;  case I::RoomScores: return B::Trophy;  case I::Back: return B::Back;
    case I::KeyboardBindings: case I::PadBindings: case I::ButtonPrompts: return B::Pad;
    default: return B::None;
    }
}
bool build_board_view(stv::host::BoardView& v) {
    using I = stv::host::PcMenuItem;
    using P = stv::host::PcMenuPage;
    using K = stv::host::BoardRow::Kind;
    const P page = g_pc_menu.page();
    v = {};
    v.title = g_pc_menu.title();
    v.crumb = page == P::Main ? "" : page == P::Options ? (g_pc_menu.in_game() ? "PAUSE" : "MAIN MENU") : "OPTIONS";
    static constexpr stv::host::BoardIcon kPageIcon[] = {
        stv::host::BoardIcon::Play, stv::host::BoardIcon::Monitor, stv::host::BoardIcon::Speaker, stv::host::BoardIcon::Pad,
        stv::host::BoardIcon::People, stv::host::BoardIcon::Spark, stv::host::BoardIcon::Gear, stv::host::BoardIcon::Antenna,
        stv::host::BoardIcon::Joystick};
    v.icon = kPageIcon[std::min<std::size_t>(std::size_t(page), std::size(kPageIcon) - 1)];
    for (const auto& row : g_pc_menu.rows(menu_context())) {
        if (page == P::Main) {
            auto section = [&](const char* s) { stv::host::BoardRow r; r.label = s; r.kind = K::Section; v.rows.push_back(r); };
            if (row.item == I::Resume) section("BACK TO THE SHOW");
            if (row.item == I::Video) section("MAKE IT YOURS");
            if (row.item == I::RestartGame || (!g_started && row.item == I::OperatorMenu)) section("ARCADE & SESSION");
        }
        stv::host::BoardRow r;
        r.label = row.label;
        r.enabled = row.enabled;
        r.selected = row.selected;
        r.reason = row.unavailable_reason;
        r.kind = row.kind == stv::host::PcMenuRowKind::Submenu ? K::Submenu : row.kind == stv::host::PcMenuRowKind::Adjustment ? K::Adjust
               : row.kind == stv::host::PcMenuRowKind::Back ? K::Back : K::Command;
        r.value = menu_value(row.item);
        r.icon = menu_icon(row.item);
        r.tag = r.label;
        for (char& c : r.tag) if (c >= 'a' && c <= 'z') c = char(c - 'a' + 'A');
        v.rows.push_back(std::move(r));
    }
    v.help = menu_help(g_pc_menu.selected_item());
    v.footer = page == P::Main ? "{UD} MOVE   {A} SELECT   {B} BACK TO THE SHOW" : "{UD} MOVE   {LR} CHANGE   {A} SELECT   {B} BACK";
    return !v.rows.empty();
}

void paint(HWND wnd) {
    sync_prompts();
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(wnd, &ps);
    RECT rc;
    GetClientRect(wnd, &rc);
    const int cw = rc.right, ch = rc.bottom;
    if (cw <= 0 || ch <= 0) { EndPaint(wnd, &ps); return; }
    // Choose scale from the full enhanced canvas. A native scene keeps exactly
    // that pixel scale, crops to 410 source columns, and is centered as a unit.
    // The odd 137-column extension must not become a rounded 68-column shift.
    const stv::host::Scale sc = stv::host::compute_scale(cw, ch, vis_w(), VIS_H, !g_enhanced && g_scale_mode == stv::host::ScaleMode::IntegerFill
            ? stv::host::ScaleMode::IntegerExact : g_scale_mode);
    int w = int((std::int64_t(sc.w) * g_frame_width) / vis_w()), h = sc.h;
    int x0 = (cw - w) / 2, y0 = (ch - h) / 2;
    const auto& director=g_enhance_effects.packet().weaponFx.director;
    static constexpr float levels[]{0.f,.45f,.72f,1.f};
    const float overall=g_settings.enhance&&g_settings.combat_feedback
        ?levels[std::clamp(g_settings.combat_feedback,0,3)]:0.f;
    const float phase = smooth_motion() &&
                        !g_menu && !g_paused && !g_connecting ? g_camera_phase : 1.0f;
    const float raw_trauma = g_prev_camera_trauma + (director.camera_trauma - g_prev_camera_trauma) * phase;
    float trauma=overall*levels[std::clamp(g_settings.camera_shake,0,3)]*raw_trauma;
    if(g_settings.reduce_shake || g_settings.reduce_motion || g_menu || g_paused || g_connecting || g_big_replay.active())trauma=0;
    const float frame=float(g_enhance_effects.packet().frame)-(1.0f-phase);
    const float traumaX=std::sin(frame*2.399f)*trauma*3.2f;
    const float traumaY=std::cos(frame*1.713f)*trauma*2.4f;
    const float raw_zoom = g_prev_zoom_punch + (director.zoom_punch - g_prev_zoom_punch) * phase;
    const float zoom=overall*levels[std::clamp(g_settings.zoom_punch,0,3)]*raw_zoom*
        (g_settings.reduce_motion||g_menu||g_paused||g_connecting||g_big_replay.active()?0.f:1.f);
    const int baseW=w,baseH=h;
    if(zoom>0){
        const int zoomW=std::max(w,int(w*(1.f+zoom))),zoomH=std::max(h,int(h*(1.f+zoom)));
        x0-=(zoomW-w)/2;y0-=(zoomH-h)/2;w=zoomW;h=zoomH;
    }
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = g_frame_width;
    bi.bmiHeader.biHeight = -VIS_H;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    // A paused player may only receive this one WM_PAINT until the next input.
    const bool one_shot = !g_net.on && (g_menu || g_paused || g_m.stop || g_connecting);
    // Pickup toasts run on host time; the PC menu freezes and hides them.
    {
        const double tick=host_ms();
        const double dt=g_variant_toast_last>0?std::clamp(tick-g_variant_toast_last,0.0,50.0):0.0;
        g_variant_toast_last=tick;
        g_variant_toasts.advance(g_menu?0.0:dt,pickup_held);
        g_ach_toasts.advance(g_menu||!g_show_live||!g_ach_room_over?0.0:dt);
        if(g_lb_toasts.advance(g_menu||g_connecting?0.0:dt,g_lb_window)) g_lb_jingle.trigger(5);
        // Debug: STV_VARIANT_TOAST_DEMO=1 keeps two sample toasts on screen (screenshots).
        static const bool demo=GetEnvironmentVariableW(L"STV_VARIANT_TOAST_DEMO",nullptr,0)!=0;
        if(demo&&!g_menu&&!g_variant_toasts.active()){
            g_variant_toasts.push(0,std::uint8_t(stv::gsp::Variant::ShrapnelSpread));
            g_variant_toasts.push(1,std::uint8_t(stv::gsp::Variant::TwinSeekers));
        }
    }
    // Rebuild the crosshair every paint from the current aim and presented torso pivot.
    namespace chx = stv::host::crosshair;
    static std::array<std::vector<chx::Pixel>, 2> cross_px;
    std::array<double, 2> cross_dx{}, cross_dy{};
    bool cross_any = false;
    for (int p = 0; p < 2; ++p) {
        cross_px[p].clear();
        const auto& t = g_crosshair[p];
        const auto& pv = g_crosshair_pivot[p];
        if (!pv.valid || g_menu || g_connecting || !g_frame_ready) continue;
        double angle = 0;
        if (!crosshair_angle(p, t, angle)) continue;
        const auto& mv = g_crosshair_motion[p];
        const float sprite_lag = (smooth_motion() && !g_menu && !g_paused && !g_connecting)
                                     ? std::clamp(1.0f - (mv[3] + phase) / std::max(mv[2], 1.0f), 0.0f, 1.0f)
                                     : 0.0f;
        const double kick = t.prev_kick + (t.kick - t.prev_kick) * double(phase);
        const auto o = chx::orbit(angle, chx::kRadius + kick);
        const double fx = double(pv.x) - double(mv[0]) * double(sprite_lag) + o.x;
        const double fy = double(pv.y) - double(mv[1]) * double(sprite_lag) + o.y;
        const int ix = int(std::floor(fx)), iy = int(std::floor(fy));
        cross_dx[p] = fx - ix; cross_dy[p] = fy - iy;
        chx::rasterise(g_crosshair_style, p, ix, iy, false, t.flash > 0, cross_px[p]);
        cross_any |= !cross_px[p].empty();
    }
    const bool toast_visible=g_variant_toasts.active()&&!g_menu&&!g_connecting;
    const bool ach_visible=g_ach_toasts.active()&&g_show_live&&g_ach_room_over&&!g_menu&&!g_connecting;
    const bool lb_visible=g_lb_toasts.visible()&&g_lb_window&&!g_menu&&!g_connecting;
    const bool show_visible=g_show_dc&&g_show_canvas.any()&&!g_menu&&!g_connecting&&g_frame_ready;
    const bool crosshair_visible=show_visible||cross_any;
    bool overlay=g_menu||g_paused||g_m.stop||g_connecting||!g_status.empty()||(!g_toast.empty()&&GetTickCount64()<g_toast_until)||g_settings.show_fps||toast_visible||ach_visible||lb_visible||crosshair_visible;
    // Exclusive fullscreen avoids the desktop compositor copy and can raise the
    // display rate on high-refresh / variable-refresh monitors; borderless keeps
    // Alt-Tab instant. Applies only while the fullscreen window is focused.
    const bool want_exclusive = g_settings.exclusive_fullscreen && g_fullscreen &&
        GetForegroundWindow()==wnd && !IsIconic(wnd);
    if(g_resident_ready)g_resident_effects.set_exclusive_fullscreen(want_exclusive);
    // Main menu: the presenter draws the live procedural arena behind the menu.
    // Title menu and the Options/Multiplayer pages opened from it share the booth.
    const bool menu_scene=(g_resident_ready||g_resident_prepared)&&(g_mode_menu||g_title_submenu)&&!g_connecting;
    static LARGE_INTEGER scene_start{};
    LARGE_INTEGER qpc{},qpf{};QueryPerformanceCounter(&qpc);QueryPerformanceFrequency(&qpf);
    if(!menu_scene||!scene_start.QuadPart)scene_start=qpc;
    // Monitor feed atlas: title, attract and bot-play frames, then the
    // widescreen leaderboard's top ten as cards in the game's own font.
    static int feed_uploaded=-1;
    static std::vector<std::vector<u32>> leader_cards;
    static std::string leader_signature;
    static bool leaders_changed=false;   // leader or phrase cards need uploading
    static std::vector<std::vector<u32>> phrase_cards;
    if(menu_scene&&g_menu_font_ready&&phrase_cards.empty()){
        for(const char* phrase:kMenuPhrases)phrase_cards.push_back(render_phrase_card(phrase));
        leaders_changed=true;
    }
    static ULONGLONG leader_poll=0;
    // Only the live, current board is shown: offline, an error, an empty board
    // or a cached page older than ten minutes drops the cards and the monitors
    // fall back to the standard images until a fresh fetch succeeds.
    if(menu_scene&&GetTickCount64()>=leader_poll){
        leader_poll=GetTickCount64()+2000;
        const char* board=stv::host::kLeaderboardBoards[1];
        rl::lb::Page page;
        std::int64_t fetched=0;
        const bool usable=g_menu_font_ready&&g_lb_client.started()&&g_lb_client.configured();
        if(usable)g_lb_client.request(board,"all",0);   // the client throttles repeats
        const bool live=usable&&!g_lb_client.offline()&&g_lb_client.last_error().empty()&&
                        g_lb_client.page(board,"all",0,page,&fetched)&&!page.rows.empty()&&
                        lb_now()-fetched<=600;
        {
            std::string signature;
            if(live)
                for(std::size_t i=0;i<page.rows.size()&&i<std::size_t(kMenuLeaderSlots);++i)
                    signature+=page.rows[i].name+''+std::to_string(page.rows[i].score)+'';
            if(signature!=leader_signature){
                leader_signature=signature;
                leader_cards.clear();
                for(std::size_t i=0;live&&i<page.rows.size()&&i<std::size_t(kMenuLeaderSlots);++i)
                    leader_cards.push_back(render_leader_card(page.rows[i].rank>0?page.rows[i].rank:int(i+1),
                                                              page.rows[i].name,page.rows[i].score));
                leaders_changed=true;
            }
        }
    }
    const bool frames_new=g_menu_title.ready&&feed_uploaded<g_menu_title.extra_count;
    if(menu_scene&&(frames_new||leaders_changed)){
        std::lock_guard guard(g_menu_title.lock);
        static std::vector<u32> atlas(std::size_t(547*kMenuFeedCols)*256*kMenuFeedRows);
        std::vector<const std::vector<u32>*> pages;
        if(g_menu_title.ready&&g_menu_title.pixels.size()==std::size_t(547)*256){
            pages.push_back(&g_menu_title.pixels);
            for(const auto& e:g_menu_title.extras)if(e.size()==g_menu_title.pixels.size()&&pages.size()<std::size_t(kMenuFrameSlots))pages.push_back(&e);
        }
        const int frames=int(pages.size());
        pages.resize(std::size_t(kMenuFrameSlots),nullptr);
        for(const auto& card:leader_cards)pages.push_back(&card);
        pages.resize(std::size_t(kMenuPhraseSlot0),nullptr);
        for(const auto& card:phrase_cards)pages.push_back(&card);
        for(std::size_t i=0;i<pages.size();++i)
            if(pages[i]&&pages[i]->size()==std::size_t(547)*256)
                for(int y=0;y<256;++y)
                    std::copy_n(pages[i]->data()+std::size_t(y)*547,547,
                                atlas.data()+(std::size_t((i/kMenuFeedCols)*256+y))*547*kMenuFeedCols+(i%kMenuFeedCols)*547);
        if(g_resident_effects.set_menu_image(atlas.data(),547*kMenuFeedCols,256*kMenuFeedRows,frames,int(leader_cards.size()),int(phrase_cards.size()))){
            if(g_menu_title.ready)feed_uploaded=int(g_menu_title.extras.size());
            leaders_changed=false;
        }
    }
    static bool magazine_folder_set=false;
    if(!magazine_folder_set){magazine_folder_set=true;g_resident_effects.set_menu_magazine_folder(g_data_dir.c_str());}
    if(g_resident_ready||g_resident_prepared)g_resident_effects.set_menu_scene(menu_scene,
        float(std::fmod(double(qpc.QuadPart-scene_start.QuadPart)/double(qpf.QuadPart)+4.0,3600.0)),
        g_menu_scene_scale,g_settings.reduce_motion||g_settings.reduce_flashing);
    // Boot: the first main menu fades up from black instead of popping on.
    static LARGE_INTEGER boot_fade_start{};
    if(menu_scene&&!boot_fade_start.QuadPart)boot_fade_start=qpc;
    if(g_resident_ready||g_resident_prepared){
        double f=boot_fade_start.QuadPart?double(qpc.QuadPart-boot_fade_start.QuadPart)/double(qpf.QuadPart)/2.0:1.0;
        f=std::clamp(f,0.0,1.0);g_resident_effects.set_fade(float(f*f*(3-2*f)));
        // Main-menu idle: the idle clock starts when the main menu appears.
        static bool was_main_menu=false;
        const ULONGLONG tick=GetTickCount64();
        if(g_mode_menu&&!was_main_menu)g_menu_input_tick=tick;
        was_main_menu=g_mode_menu;
        // Only the top main menu fades; pages opened from it stay solid and hold the idle clock.
        if(g_char_select.is_open()||g_ach_browser.is_open()||g_compendium.is_open()||g_global_lb.is_open()||
           g_confirm!=ConfirmAction::None||!g_menu_status.empty())g_menu_input_tick=tick;
        const float hud=menu_hud_alpha(tick);
        g_resident_effects.set_overlay_alpha(hud*hud*(3-2*hud));
    }
    if(g_big_replay.active()&&g_resident_ready&&!menu_scene){
        // Window in client pixels, mapped like the show canvas (same pan) so its labels line up.
        const auto v=g_big_replay.view();
        const int fw=std::max(1,g_frame_width);
        const float px=g_camera.offset(g_camera.dx,phase)+traumaX,py=g_camera.offset(g_camera.dy,phase)+traumaY;
        stv::host::ResidentEffects::ReplayView rv;
        rv.on=true;rv.a=v.a;rv.b=v.b;rv.mix=v.mix;rv.u0=v.u0;rv.v0=v.v0;rv.u1=v.u1;rv.v1=v.v1;
        rv.x=x0+int(std::floor((v.win.x-px)*w/fw));rv.y=y0+int(std::floor((v.win.y-py)*h/VIS_H));
        rv.w=v.win.w*w/fw;rv.h=v.win.h*h/VIS_H;
        rv.open=v.open;rv.dim=1;rv.slow=v.slow;rv.seconds=float(v.ms/1000.0);rv.calm=g_settings.reduce_flashing;
        rv.clip=v.clip;rv.flash=v.flash;rv.chroma=v.chroma;
        g_resident_effects.replay_view(rv);
    }else g_resident_effects.replay_view({});
    // Paused, menus and lobbies show the newest picture exactly (-1 = no glide).
    g_resident_effects.set_motion_lag(smooth_motion() && !g_menu && !g_paused && !g_connecting ? 1.f-phase : -1.f);
    bool direct=(g_resident_ready||menu_scene)&&g_resident_effects.draw(wnd,cw,ch,x0,y0,w,h,g_settings,overlay,one_shot,
        g_camera.offset(g_camera.dx,phase)+traumaX,g_camera.offset(g_camera.dy,phase)+traumaY,baseW,baseH);
    static MenuPaintSurface menu_surface;
    const HDC window_dc = dc;
    HDC buffered = nullptr;
    if (!direct && (g_menu || (g_connecting && g_lobby))) {
        buffered = menu_surface.acquire(window_dc,cw,ch);
        if (buffered) dc = buffered;
    }
    bool drew_image=direct;
    if(direct&&overlay)dc=static_cast<HDC>(g_resident_effects.overlay_dc());
    if(!direct){
        HBRUSH black = HBRUSH(GetStockObject(BLACK_BRUSH));
        RECT bars[4] = {{0, 0, cw, y0}, {0, y0 + h, cw, ch}, {0, y0, x0, y0 + h}, {x0 + w, y0, cw, y0 + h}};
        for (auto& b : bars) FillRect(dc, &b, black);
        SetStretchBltMode(dc, COLORONCOLOR);
        if(g_resident_ready){
            g_menu_status="GPU presentation: "+g_resident_effects.error();
            build_software_frame(g_net.on && g_net.mr ? *g_net.mr : g_m);
        }
        if(g_pixels.size()<std::size_t(g_frame_width)*VIS_H)g_pixels.resize(std::size_t(g_frame_width)*VIS_H);
        // Explicit device-error fallback displays only the untouched arcade image.
        int result=StretchDIBits(dc,x0,y0,w,h,0,0,g_frame_width,VIS_H,g_pixels.data(),&bi,DIB_RGB_COLORS,SRCCOPY);
        drew_image=result!=0&&result!=int(GDI_ERROR);
    }
    g_present.destination = {x0, y0, x0 + w, y0 + h};
    g_present.client_width = cw; g_present.client_height = ch;
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(255, 255, 255));
    if (g_menu || (g_connecting && g_lobby)) {
        RECT menu_background{0,0,cw,ch};
        const bool live_scene=direct&&menu_scene;
        // The presenter clears last frame's overlay area to the transparent
        // key itself; a full-screen fill would re-upload the whole client.
        if(!live_scene){
            SetDCBrushColor(dc,RGB(0,0,0));
            FillRect(dc,&menu_background,static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
        }
        if (g_mode_menu && !live_scene) {
            BITMAPINFO art = bi;
            art.bmiHeader.biWidth = 547; art.bmiHeader.biHeight = -256;
            // The release ships no game artwork. Menus show the frame the
            // player's own ROM last drew in the main-menu artwork pane. Every
            // menu otherwise keeps a plain black background.
            const auto& backdrop = menu_backdrop(g_net.on && g_net.mr ? *g_net.mr : g_m);
            if (!backdrop.empty() && g_mode_menu && g_menu_font_ready) {
                const auto layout=stv::host::arcade_title_layout(cw,ch);
                SetDCBrushColor(dc,RGB(84,159,158));
                FillRect(dc,&layout.artwork_pane,static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
                RECT inner=layout.artwork_pane;
                const int rim=std::max(1,std::min(3,ch/240));
                InflateRect(&inner,-rim,-rim);
                SetDCBrushColor(dc,RGB(4,18,22));
                FillRect(dc,&inner,static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
                StretchDIBits(dc,layout.artwork.left,layout.artwork.top,
                              layout.artwork.right-layout.artwork.left,
                              layout.artwork.bottom-layout.artwork.top,
                              68,0,410,256,backdrop.data(),&art,DIB_RGB_COLORS,SRCCOPY);
            }
        }
        std::vector<std::string> lines;
        g_outfit_preview = -1;
        bool browser_lines = false;
        static stv::host::BoardView board_view;   // the options pages as a game-show board
        bool board_ready = false;
        int footer_lines = 0;
        if (g_connecting) {
            lines={"SMASH T.V.", "[ CONNECTING CONTESTANTS ]", g_status, "{B} CANCEL"};
        } else if (g_confirm != ConfirmAction::None) {
            const bool close_room = g_confirm == ConfirmAction::Disconnect && g_epic_room && (g_host_solo || g_net.host);
            const char* action = g_confirm == ConfirmAction::Quit ? "Quit to desktop" :
                g_confirm == ConfirmAction::MainMenu ? "Return to main menu" :
                g_confirm == ConfirmAction::Restart ? "Restart game" :
                close_room ? "Close public room" : "Leave online game";
            lines.push_back(std::string(action) + "?");
            lines.push_back(close_room ? "You will continue playing solo." :
                g_mode_menu ? "Smash T.V. will close." : "The current game will end.");
            lines.push_back("");
            lines.push_back(g_confirm_yes ? "  Cancel" : "> Cancel");
            lines.push_back(std::string(g_confirm_yes ? "> " : "  ") + action);
            lines.push_back("{UD} CHOOSE   {A} SELECT   {B} BACK");
        } else if (g_mode_menu) {
            lines = {"SMASH T.V.", "[ MAIN MENU ]", ""};
            const std::string rows[] = {std::string("GAME  - < ") + stv::host::game_mode_label(g_enhanced) + " >",
                                        "START", "CHARACTER", "MULTIPLAYER", quick_join_ready() ? "QUICK JOIN" : "QUICK JOIN (NO OPEN GAMES)",
                                        "OPTIONS", "GLOBAL LEADERBOARDS", "ACHIEVEMENTS", "COMPENDIUM", "EXIT"};
            for (int i = 0; i <= stv::host::kMainMenuRows; ++i) lines.push_back(std::string(i == g_mode_selection ? "> " : "  ") + rows[i]);
            lines.push_back("");
            lines.push_back("{UD} MOVE   {A} SELECT");
        } else if (g_room_scores_open) {
            lines.push_back(g_enhanced ? "ROOM HIGH SCORES  /  WIDESCREEN" : "ROOM HIGH SCORES  /  ARCADE");
            for (const auto& row : room_scores()) {
                char text[64]{};
                std::snprintf(text,sizeof text,"%02X%02X%02X%02X     %c%c%c",row[0],row[1],row[2],row[3],
                    row[4]>=32 && row[4]<127 ? row[4] : ' ', row[5]>=32 && row[5]<127 ? row[5] : ' ',
                    row[6]>=32 && row[6]<127 ? row[6] : ' ');
                lines.push_back(text);
            }
            if (lines.size()==1) lines.push_back("No shared scores recorded yet.");
            lines.push_back("{B} BACK");
        } else if (g_pad_controls) {
            lines.push_back("PAD CONTROLS - PLAYER " + std::to_string(g_pad_player + 1));
            lines.push_back(g_pad_capture ? "PRESS THIS PLAYER'S BUTTON   {RB} CLEAR   {START:ESC} CANCEL"
                                         : "{UD} ACTION   {LR} PLAYER   {A} BIND   {B} BACK   {X:BKSP} DEFAULTS");
            lines.push_back("Left stick moves, right stick fires; binding a stick direction replaces");
            lines.push_back("that stick's analog role. A duplicate binding swaps actions.");
            lines.push_back("");
            for (int i = 0; i < 10; ++i) {
                const int action = pad_action_for(g_pad_player, i);
                lines.push_back(std::string(i == g_pad_selection ? "> " : "  ") + kActionNames[action] + ": " +
                                pad_button_name(g_pad_bindings.buttons[action]));
            }
            if (!g_toast.empty() && GetTickCount64() < g_toast_until) lines.push_back(g_toast);
        } else if (g_remap >= 0) {
            lines.push_back("CONTROLS  (Esc keeps the current key, Backspace restores defaults)");
            lines.push_back("");
            for (int i = 0; i < ACTION_COUNT; ++i)
                lines.push_back(std::string(i == g_remap ? "> " : "  ") + kActionNames[i] + ":  " + key_name(g_keys[i]) +
                                (i == g_remap ? "   <- press a key" : ""));
        } else if (g_name_edit) {
            lines.push_back("PLAYER NAME");
            lines.push_back(g_name_draft + (g_name_draft.size() < 10 ? "_" : ""));
            lines.push_back(std::string(g_name_cursor, ' ') + "^");
            lines.push_back("Type a name, or use the controller:");
            lines.push_back("{LR} POSITION   {UD} CHANGE LETTER");
            lines.push_back("{A} SAVE   {B} CANCEL   {X:BKSP} DELETE");
        } else if (g_password_prompt != PasswordPrompt::None) {
            lines.push_back(g_password_prompt==PasswordPrompt::Host ? "HOST PUBLIC GAME" : "LOCKED GAME");
            lines.push_back(g_password_prompt==PasswordPrompt::Host ? "Optional password (leave blank for open play)" : "Enter the room password");
            std::string masked(g_password_draft.size(), '*');
            if (g_password_cursor<masked.size()) masked.replace(g_password_cursor,1,"["+g_password_draft.substr(g_password_cursor,1)+"]");
            else masked += "_";
            lines.push_back("> " + masked);
            lines.push_back("TYPE, OR {UD} LETTER   {LR} POSITION");
            lines.push_back("{A} CONTINUE   {B} BACK");
        } else if (g_join_edit) {
            lines.push_back("JOIN BY ADDRESS");
            std::string address;
            for (wchar_t c : g_join_addr) address.push_back(char(c));
            lines.push_back(address + "_");
            lines.push_back("Type host[:port] or paste with Ctrl+V. Enter joins.");
            lines.push_back("Same network? Use Join LAN game.");
        } else if (!(browser_lines = lobby_menu_lines(lines))) {
            lines.push_back("SMASH T.V.");
            lines.push_back(std::string("[ ") + g_pc_menu.title() + " ]");
            for (const auto& row : g_pc_menu.rows(menu_context())) {
                using I = stv::host::PcMenuItem;
                if (g_pc_menu.page() == stv::host::PcMenuPage::Main) {
                    if (row.item == I::Resume) lines.push_back("-- BACK TO THE SHOW --");
                    if (row.item == I::Video) lines.push_back("-- MAKE IT YOURS --");
                    if (row.item == I::RestartGame || (!g_started && row.item == I::OperatorMenu))
                        lines.push_back("-- ARCADE & SESSION --");
                }
                std::string label = std::string(row.selected ? "> " : "  ") + row.label;
                const auto value = menu_value(row.item);
                if (!row.enabled) label += std::string(" - ") + row.unavailable_reason;
                else if (!value.empty()) label += " - " + value;
                else if (row.kind == stv::host::PcMenuRowKind::Submenu) label += " - >>";
                lines.push_back(label);
            }
            if (g_pc_menu.selected_item() == stv::host::PcMenuItem::OutfitP1) g_outfit_preview = 0;
            if (g_pc_menu.selected_item() == stv::host::PcMenuItem::OutfitP2) g_outfit_preview = 1;
            lines.push_back(menu_help(g_pc_menu.selected_item()));
            lines.push_back("{UD} MOVE   {LR} CHANGE   {A} SELECT");
            lines.push_back("{B} BACK");
            footer_lines = 3;
            board_ready = build_board_view(board_view);
        }
        if (!g_menu_status.empty()) {
            lines.push_back("");
            lines.push_back(g_menu_status);
            if (footer_lines) footer_lines += 2;
        }
        if (g_char_select.is_open() && g_confirm == ConfirmAction::None) {
            g_char_select.draw(dc, cw, ch, g_menu_font_ready ? &g_menu_font : nullptr, g_net.on && g_net.mr ? *g_net.mr : g_m,
                               g_settings.character, g_settings.outfit, GetTickCount64());
        } else if (g_ach_browser.is_open() && g_confirm == ConfirmAction::None) {
            g_ach_browser.draw(dc, cw, ch, g_menu_font_ready ? &g_menu_font : nullptr, g_achievements.profile(), GetTickCount64());
        } else if (g_compendium.is_open() && g_confirm == ConfirmAction::None) {
            g_compendium.draw(dc, cw, ch, g_menu_font_ready ? &g_menu_font : nullptr, g_achievements.profile(), GetTickCount64());
        } else if (g_global_lb.is_open() && g_confirm == ConfirmAction::None) {
            g_global_lb.draw(dc, cw, ch, g_menu_font_ready ? &g_menu_font : nullptr, g_lb_client, lb_now());
        } else if(g_mode_menu && g_confirm == ConfirmAction::None && g_menu_status.empty()) {
            const auto layout=stv::host::arcade_title_layout(cw,ch);
            if(g_menu_font_ready&&live_scene)
            {
                stv::host::arcade_scene_controls(dc,cw,ch,g_menu_font,g_mode_selection,g_enhanced,GetTickCount64(),quick_join_ready());
                stv::host::arcade_online_badge(dc,cw,ch,g_menu_font,online_census(),GetTickCount64());
            }
            else if(g_menu_font_ready)
                stv::host::arcade_title_controls(dc,cw,ch,g_menu_font,g_mode_selection,g_enhanced,GetTickCount64(),quick_join_ready());
            else
                stv::host::draw_pc_menu(dc,cw,ch,std::move(lines),nullptr,&layout.controls);
            if(g_menu_font_ready&&g_settings.update_check&&g_update_check.available()) {
                // Banner sitting directly above the main menu card, same width,
                // shown only after a newer release was found.
                const RECT menu=live_scene?stv::host::arcade_scene_panel(cw,ch):layout.controls;
                const int bh=std::max(16,ch/26),gap=std::max(4,ch/120),unit=std::max(1,bh/14);
                const int top=std::max(0,int(menu.top)-gap-bh);
                const COLORREF paper=RGB(127,26,28),gold=RGB(255,212,78);
                auto fill=[&](int l,int t,int r,int b,COLORREF c){
                    RECT r_{l,t,r,b};SetDCBrushColor(dc,c);FillRect(dc,&r_,static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
                };
                fill(menu.left,top,menu.right,top+bh,paper);
                fill(menu.left,top,menu.right,top+unit,gold);
                fill(menu.left,top+bh-unit,menu.right,top+bh,gold);
                RECT box{menu.left+bh/4,top+bh/5,menu.right-bh/4,top+bh-bh/5};
                g_menu_font.draw(dc,box,"UPDATE AVAILABLE",true,gold,paper,DT_CENTER);
            }
        } else {
            stv::host::RoomBoard board;
            if (browser_lines && g_menu_font_ready && g_confirm == ConfirmAction::None && room_board(board))
                stv::host::draw_room_board(dc,cw,ch,g_menu_font,board,GetTickCount64());
            else if (board_ready && g_menu_font_ready && g_confirm == ConfirmAction::None) {
                board_view.status = g_menu_status;
                stv::host::draw_options_board(dc,cw,ch,g_menu_font,board_view,GetTickCount64(),draw_crosshair_preview);
            }
            else stv::host::draw_pc_menu(dc,cw,ch,std::move(lines),g_menu_font_ready?&g_menu_font:nullptr,
                                         nullptr,footer_lines,draw_crosshair_preview);
        }
    } else if (g_paused || g_m.stop || !g_status.empty()) {
        static std::string paused;
        paused = stv::host::prompts::plain(!g_status.empty() ? g_status : "PAUSED (P)   {START} PAUSE MENU");
        const char* msg = paused.c_str();
        TextOutA(dc, 8, 8, msg, int(std::strlen(msg)));
    } else if (!g_toast.empty() && GetTickCount64() < g_toast_until) {
        const int banner_h=std::clamp(ch/14,20,54);
        RECT banner{cw/12,ch/20,cw-cw/12,ch/20+banner_h};
        SetDCBrushColor(dc,RGB(127,26,28));
        FillRect(dc,&banner,static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
        InflateRect(&banner,-6,-banner_h/5);
        if(g_menu_font_ready) g_menu_font.draw(dc,banner,g_toast,false,RGB(255,212,78),RGB(127,26,28),DT_CENTER);
        else TextOutA(dc,banner.left,banner.top,g_toast.c_str(),int(g_toast.size()));
    }
    if (crosshair_visible) {
        // Game pixels mapped exactly like the image: same destination rect and,
        // on the GPU path, the same source-pixel camera pan the presenter used.
        const float pan_x = direct ? g_camera.offset(g_camera.dx, phase) + traumaX : 0.f;
        const float pan_y = direct ? g_camera.offset(g_camera.dy, phase) + traumaY : 0.f;
        // Crosshair and game show share one keyed canvas; blit only dirty tile runs.
        const auto& cv = g_show_canvas;
        const int fw = std::max(1, g_frame_width);
        auto map_x = [&](double fx) { return x0 + int(std::floor((fx - pan_x) * w / fw)); };
        auto map_y = [&](double fy) { return y0 + int(std::floor((fy - pan_y) * h / VIS_H)); };
        SetStretchBltMode(dc, COLORONCOLOR);
        if (show_visible) for (int ty = 0; ty < cv.th; ++ty)
            for (int tx = 0; tx < cv.tw; ++tx) {
                if (!cv.dirty[std::size_t(ty) * cv.tw + tx]) continue;
                int end = tx;
                while (end + 1 < cv.tw && cv.dirty[std::size_t(ty) * cv.tw + end + 1]) ++end;
                const int sx = tx * cv.kTile, sy = ty * cv.kTile;
                const int sw = std::min(cv.w, (end + 1) * cv.kTile) - sx, sh = std::min(cv.h, sy + cv.kTile) - sy;
                const int dl = map_x(sx), dr = map_x(sx + sw), dt = map_y(sy), db = map_y(sy + sh);
                if (dr > dl && db > dt)
                    GdiTransparentBlt(dc, dl, dt, dr - dl, db - dt, g_show_dc, sx, sy, sw, sh, RGB(255, 0, 255));
                tx = end;
            }
        for (int p = 0; p < 2; ++p)
            for (const auto& px : cross_px[p]) {
                const double fx = px.x + cross_dx[p], fy = px.y + cross_dy[p];
                const RECT r{map_x(fx), map_y(fy), map_x(fx + 1), map_y(fy + 1)};
                SetDCBrushColor(dc, RGB((px.rgb >> 16) & 255, (px.rgb >> 8) & 255, px.rgb & 255));
                FillRect(dc, &r, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
            }
    }
    // Toast cards fade in and out in place: the dissolve keys away a fraction of the
    // pixels, and the keyed blit leaves those showing whatever is underneath (the GPU
    // overlay discards the key colour; the software path keeps the game image).
    auto blit_card = [&](int cx, int cy, std::vector<std::uint32_t>& px, int cw2, int ch2, float shown) {
        if (cw2 <= 0 || ch2 <= 0 || shown <= 0.f) return;
        stv::host::toast_dissolve(px, cw2, ch2, shown, cx, cy);
        static HDC mem = CreateCompatibleDC(nullptr);
        static HBITMAP bmp = nullptr;
        static void* bits = nullptr;
        static int bw = 0, bh = 0;
        static HGDIOBJ first_bmp = nullptr;
        if (cw2 > bw || ch2 > bh) {
            if (bmp) { SelectObject(mem, first_bmp); DeleteObject(bmp); bmp = nullptr; }
            bw = std::max(bw, cw2); bh = std::max(bh, ch2);
            BITMAPINFO bi2{};
            bi2.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            bi2.bmiHeader.biWidth = bw; bi2.bmiHeader.biHeight = -bh;
            bi2.bmiHeader.biPlanes = 1; bi2.bmiHeader.biBitCount = 32;
            bmp = CreateDIBSection(mem, &bi2, DIB_RGB_COLORS, &bits, nullptr, 0);
            if (!bmp) { bw = bh = 0; return; }
            const HGDIOBJ prev = SelectObject(mem, bmp);
            if (!first_bmp) first_bmp = prev;
        }
        GdiFlush();
        for (int row = 0; row < ch2; ++row)
            std::memcpy(static_cast<std::uint32_t*>(bits) + std::size_t(row) * std::size_t(bw),
                        px.data() + std::size_t(row) * std::size_t(cw2), std::size_t(cw2) * 4);
        GdiTransparentBlt(dc, cx, cy, cw2, ch2, mem, 0, 0, cw2, ch2, RGB(255, 0, 255));
    };
    if (g_outfit_preview >= 0) {   // outfit row selected: show the contestant in that suit
        static std::vector<std::uint32_t> card;
        int cw2 = 0, ch2 = 0;
        outfit_preview_card(g_net.on && g_net.mr ? *g_net.mr : g_m, g_outfit_preview, card, cw2, ch2);
        RECT client{};
        GetClientRect(g_wnd, &client);
        blit_card(client.right - cw2 - client.right / 20, (client.bottom - ch2) / 2, card, cw2, ch2, 1.f);
    }
    if (toast_visible) {
        // Beside each player's lives box: P1 just right of it, P2 just left of it,
        // top-aligned with the box and never overlapping it. Integer-scaled
        // pixel font, nearest sampling; keyed glass only on the GPU overlay.
        const bool keyed = direct;
        const int unit = stv::host::toast_unit(w, h);
        const bool wide_hud = g_frame_width > VIS_W;
        static std::vector<std::uint32_t> card;
        for (const auto& view : g_variant_toasts.views()) {
            const int player = view.toast->player;
            const auto room = stv::host::toast_place(player, wide_hud, g_frame_width, VIS_H, x0, y0, w, h, unit, 0);
            const auto layout = stv::host::toast_layout(*view.toast, unit, room.max_width);
            stv::host::render_toast(*view.toast, layout, keyed, card);
            const auto at = stv::host::toast_place(player, wide_hud, g_frame_width, VIS_H, x0, y0, w, h,
                                                   layout.unit, layout.width);
            const int step = layout.height + layout.gap;
            const int cx = at.x;
            const int cy = at.y + int(view.slot * float(step) + 0.5f);
            blit_card(cx, cy, card, layout.width, layout.height, view.shown);
        }
    }
    if (ach_visible) {
        // In the P1 top-wall slot the retired pickup card used, above the score
        // panel: never over the arena.
        auto* card = g_ach_toasts.front();
        const bool keyed = direct;
        const int unit = stv::host::toast_unit(w, h);
        const bool wide_hud = g_frame_width > VIS_W;
        const auto room = stv::host::toast_place(0, wide_hud, g_frame_width, VIS_H, x0, y0, w, h, unit, 0);
        int overflow = 0;
        const auto layout = stv::host::achievement_layout(*card, unit, room.max_width, overflow);
        const double cps = stv::host::AchievementToastQueue::kTickCharsPerSecond * 8.0 * layout.blurb_scale / 1000.0;   // px per ms
        card->need_ms = overflow / cps;
        const double t = card->age_ms - stv::host::AchievementToastQueue::kOpenMs - stv::host::AchievementToastQueue::kTickDelayMs;
        const int scroll = int(std::clamp(t * cps, 0.0, double(overflow)));
        static std::vector<std::uint32_t> pixels;
        stv::host::render_achievement(*card, layout, keyed, scroll, pixels);
        const int cx = room.x, cy = room.y;   // the retired pickup card's slot
        blit_card(cx, cy, pixels, layout.width, layout.height, stv::host::AchievementToastQueue::shown(*card));
    }
    if (lb_visible) {
        // Top wall, P2 side (the P1 side holds pickup/achievement cards): above the
        // score panel, never over the arena, and only between rounds.
        const auto& card = *g_lb_toasts.front();
        const int unit = stv::host::toast_unit(w, h);
        const bool wide_hud = g_frame_width > VIS_W;
        const auto room = stv::host::toast_place(1, wide_hud, g_frame_width, VIS_H, x0, y0, w, h, unit, 0);
        const auto layout = stv::host::leaderboard_layout(card, unit, room.max_width);
        static std::vector<std::uint32_t> pixels;
        stv::host::render_leaderboard(card, layout, direct, pixels);
        const auto at = stv::host::toast_place(1, wide_hud, g_frame_width, VIS_H, x0, y0, w, h, layout.unit, layout.width);
        blit_card(at.x, at.y, pixels, layout.width, layout.height, stv::host::LeaderboardToastQueue::shown(card));
    }
    if (g_settings.show_fps && !g_menu) {
        char text[96];
        std::snprintf(text, sizeof(text), "Render %.1f FPS  |  Game %.2f Hz",
                      (g_paused || g_connecting) ? 0.0 : g_display_fps,
                      (g_paused || g_connecting) ? 0.0 : g_simulation_hz);
        SetBkMode(dc, OPAQUE);
        SetBkColor(dc, RGB(0, 0, 0));
        SetTextColor(dc, RGB(255, 224, 80));
        SIZE extent{};
        GetTextExtentPoint32A(dc, text, int(std::strlen(text)), &extent);
        TextOutA(dc, std::max(8, cw - int(extent.cx) - 8), 8, text, int(std::strlen(text)));
    }
    if (buffered) drew_image = BitBlt(window_dc,0,0,cw,ch,buffered,0,0,SRCCOPY) != FALSE;
    const bool flushed = direct ? g_resident_effects.present() : GdiFlush() != FALSE;
    EndPaint(wnd, &ps);
    g_last_paint_ok = drew_image && flushed;
    if (g_frame_ready && !g_menu && !g_paused && !g_connecting && IsWindowVisible(wnd) && !IsIconic(wnd)) {
        if (g_last_paint_ok) {
            g_present.record();
            // Only the wait runs elsewhere. The completed GDI draw and every
            // game/audio action retain their original single-thread ownership.
            if (g_settings.sync_presentation() && !g_compositor_failed) (void)g_compositor.request();
        } else {
            if(!direct || !g_resident_effects.error().empty())++g_present.failures;
        }
    }
}

void handle_menu_key(HWND wnd, WPARAM wp) {
    {
        const ULONGLONG now = GetTickCount64();
        const bool hidden = menu_hud_alpha(now) < 1.f;
        g_menu_input_tick = now;
        if (hidden) { InvalidateRect(wnd, nullptr, FALSE); return; }   // the first press only wakes the menu
        using S = stv::host::MenuSound;
        switch (wp) {
        case VK_UP: case VK_DOWN: g_menu_sfx.trigger(S::Move); break;
        case VK_LEFT: case VK_RIGHT: g_menu_sfx.trigger(S::Adjust); break;
        case VK_RETURN: g_menu_sfx.trigger(S::Select); break;
        case VK_ESCAPE: g_menu_sfx.trigger(S::Back); break;
        default: break;
        }
    }
    if (g_menu && g_confirm != ConfirmAction::None) {
        if (wp == VK_UP || wp == VK_LEFT) g_confirm_yes = false;
        if (wp == VK_DOWN || wp == VK_RIGHT) g_confirm_yes = true;
        if (wp == VK_ESCAPE || wp == VK_RETURN) {
            const ConfirmAction selected = g_confirm;
            g_confirm = ConfirmAction::None;
            if (wp == VK_RETURN && g_confirm_yes) {
                if (selected == ConfirmAction::Quit) PostMessageW(wnd, WM_CLOSE, 0, 0);
                if (selected == ConfirmAction::MainMenu) {
                    g_restart_requested = true; g_mode_menu = true; g_title_submenu = false;
                    g_mode_selection = 1; g_pc_menu.close();
                }
                if (selected == ConfirmAction::Restart) g_restart_requested = true;
                if (selected == ConfirmAction::Disconnect) { g_close_room_requested=true; g_disconnect_requested=true; }
            }
        }
        InvalidateRect(wnd, nullptr, FALSE);
        return;
    }
    if (g_char_select.is_open()) {
        using S = stv::host::MenuSound;
        if (wp == 'Q' || wp == 'E' || wp == VK_TAB) g_menu_sfx.trigger(S::Move);
        else if (wp == VK_PRIOR || wp == VK_NEXT || wp == 'R' || wp == 'Y' || wp == VK_HOME || wp == VK_END) g_menu_sfx.trigger(S::Adjust);
        else if (wp == 'X' || wp == 'D') g_menu_sfx.trigger(S::Select);
        if (g_char_select.key(wp, g_settings.character, g_settings.outfit, GetTickCount64())) save_preferences();
        InvalidateRect(wnd, nullptr, FALSE);
        return;
    }
    if (g_ach_browser.is_open()) {
        g_ach_browser.key(wp);
        InvalidateRect(wnd, nullptr, FALSE);
        return;
    }
    if (g_compendium.is_open()) {
        g_compendium.key(wp);
        if (g_compendium.is_open()) g_achievements.mark_viewed(g_compendium.selected());   // the cursor clears NEW
        InvalidateRect(wnd, nullptr, FALSE);
        return;
    }
    if (g_global_lb.is_open()) {
        stv::host::LeaderboardInput input{};
        if (stv::host::leaderboard_key(wp, input)) {
            g_global_lb.input(input);
            g_global_lb.sync(g_lb_client, lb_now());
        }
        InvalidateRect(wnd, nullptr, FALSE);
        return;
    }
    if (g_mode_menu) {
        constexpr int rows = stv::host::kMainMenuRows + 1;
        if (wp == VK_UP || wp == VK_DOWN) {
            g_mode_selection = (g_mode_selection + (wp == VK_UP ? rows - 1 : 1)) % rows;
            if (g_mode_selection == stv::host::kQuickJoinRow && !quick_join_ready())   // greyed rows are skipped
                g_mode_selection = (g_mode_selection + (wp == VK_UP ? rows - 1 : 1)) % rows;
        }
        if (g_mode_selection == 0 && (wp == VK_LEFT || wp == VK_RIGHT || wp == VK_RETURN)) {
            if (select_profile(!g_enhanced)) {
                FILE* saved = nullptr;
                if (!_wfopen_s(&saved, profile_path().c_str(), L"w") && saved) {
                    std::fputs(g_enhanced ? "enhanced" : "reference", saved); std::fclose(saved);
                }
            }
        } else if (wp == VK_RETURN && g_mode_selection == stv::host::kRowExit) {
            g_confirm = ConfirmAction::Quit; g_confirm_yes = false;
        } else if (wp == VK_RETURN && g_mode_selection == stv::host::kRowCompendium) {
            g_compendium.open(g_achievements.profile());
            g_achievements.mark_viewed(g_compendium.selected());
        } else if (wp == VK_RETURN && g_mode_selection == stv::host::kRowAchievements) {
            g_ach_browser.open();
        } else if (wp == VK_RETURN && g_mode_selection == stv::host::kRowCharacter) {
            g_char_select.open();
        } else if (wp == VK_RETURN && g_mode_selection == stv::host::kQuickJoinRow) {
            start_quick_join();
        } else if (wp == VK_RETURN && g_mode_selection == stv::host::kRowLeaderboards) {
            g_global_lb.open(g_enhanced ? 1 : 0);
            g_global_lb.sync(g_lb_client, lb_now());
        }
        else if (wp == VK_RETURN && g_mode_selection == stv::host::kRowStart) {
            g_record_local = true;
            if (!g_preboot_frames) {   // otherwise kept from power-on by the menu pre-boot
                g_room_boot_cmos = g_m.cmos;
                g_room_history.clear(); g_room_frames = 0;
            }
            frontend_event("title_start", g_enhanced);
            g_mode_menu = g_menu = g_paused = false;
            sync_menu_input();
        } else if (wp == VK_RETURN && (g_mode_selection == stv::host::kRowMultiplayer || g_mode_selection == stv::host::kRowOptions)) {
            g_mode_menu = false;
            g_title_submenu = true;
            g_host_mode.reset();
            g_pc_menu.open(false);
            g_pc_menu.enter(g_mode_selection == stv::host::kRowMultiplayer ? stv::host::PcMenuPage::Multiplayer : stv::host::PcMenuPage::Options);
            g_pc_menu.rows(menu_context());
        }
        InvalidateRect(wnd, nullptr, FALSE);
        return;
    }
    if (g_menu && g_room_scores_open) {
        if (wp == VK_ESCAPE || wp == VK_RETURN) g_room_scores_open = false;
        InvalidateRect(wnd,nullptr,FALSE);
        return;
    }
    if (g_menu && g_name_edit) {
        const std::string alphabet = " ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-";
        if (wp == VK_ESCAPE) g_name_edit = false;
        else if (wp == VK_RETURN) {
            g_settings.player_name = stv::host::pc_player_name(g_name_draft);
            if (g_lobby) g_lobby->set_name(g_settings.player_name);
            g_name_edit = false;
            save_preferences();
        } else if (wp == VK_LEFT && g_name_cursor) --g_name_cursor;
        else if (wp == VK_RIGHT) g_name_cursor = std::min<std::size_t>(9, std::min(g_name_cursor + 1, g_name_draft.size()));
        else if (wp == VK_BACK) {
            if (g_name_cursor) { --g_name_cursor; g_name_draft.erase(g_name_cursor, 1); }
            else if (!g_name_draft.empty()) g_name_draft.erase(0, 1);
        } else if (wp == VK_UP || wp == VK_DOWN) {
            g_name_cursor = std::min<std::size_t>(9, g_name_cursor);
            if (g_name_draft.size() <= g_name_cursor) g_name_draft.resize(g_name_cursor + 1, ' ');
            const auto index = alphabet.find(g_name_draft[g_name_cursor]);
            const int before = index == std::string::npos ? 0 : int(index);
            const int after = (before + (wp == VK_UP ? 1 : -1) + int(alphabet.size())) % int(alphabet.size());
            g_name_draft[g_name_cursor] = alphabet[std::size_t(after)];
        }
        InvalidateRect(wnd, nullptr, FALSE);
        return;
    }
    if (g_menu && g_password_prompt!=PasswordPrompt::None) {
        auto prompt=g_password_prompt;
        if (wp==VK_ESCAPE) g_password_prompt=PasswordPrompt::None;
        else if (wp==VK_BACK && g_password_cursor) {
            --g_password_cursor;
            g_password_draft.erase(g_password_cursor,1);
        } else if (wp==VK_LEFT && g_password_cursor) --g_password_cursor;
        else if (wp==VK_RIGHT) g_password_cursor=std::min(g_password_cursor+1,g_password_draft.size());
        else if ((wp==VK_UP || wp==VK_DOWN) && g_password_cursor<32) {
            const std::string alphabet="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789";
            if (g_password_cursor==g_password_draft.size()) g_password_draft += wp==VK_UP ? 'A' : '9';
            else {
                size_t pos=alphabet.find(g_password_draft[g_password_cursor]);
                if (pos==std::string::npos) pos=0;
                g_password_draft[g_password_cursor]=alphabet[(pos+alphabet.size()+(wp==VK_UP ? 1 : -1))%alphabet.size()];
            }
        }
        else if (wp==VK_RETURN && (prompt==PasswordPrompt::Host || !g_password_draft.empty())) {
            g_password_prompt=PasswordPrompt::None;
            g_room_password=g_password_draft;
            if (prompt==PasswordPrompt::Host) start_lobby_host(true,true);
            else if (selected_room() && selected_room()->room_id==g_password_room && selected_room()->address==g_password_address)
                handle_lobby_key(VK_RETURN);
            else { g_room_password.clear(); g_menu_status="That room closed. Choose another game."; }
        }
        if (g_password_prompt==PasswordPrompt::None) g_password_draft.clear();
        InvalidateRect(wnd,nullptr,FALSE); return;
    }
    if (g_menu && handle_lobby_key(wp)) {
        InvalidateRect(wnd, nullptr, FALSE);
        return;
    }
    if (g_menu && g_pad_controls) {
        if (wp == VK_ESCAPE) {
            if (g_pad_capture) g_pad_capture = false;
            else g_pad_controls = false;
            g_pad_router.suppress_until_neutral();
        } else if (!g_pad_capture) {
            if (wp == VK_UP) g_pad_selection = (g_pad_selection + 9) % 10;
            else if (wp == VK_DOWN) g_pad_selection = (g_pad_selection + 1) % 10;
            else if (wp == VK_LEFT || wp == VK_RIGHT) g_pad_player = 1 - g_pad_player;
            else if (wp == VK_RETURN) {
                g_pad_capture = true;
                g_pad_router.suppress_until_neutral();
            } else if (wp == VK_DELETE) {
                g_pad_bindings.assign(pad_action(), 0); save_keys();
            } else if (wp == VK_BACK) {
                g_pad_bindings.reset(); save_keys();
                g_pad_router.suppress_until_neutral();
            }
        }
        InvalidateRect(wnd, nullptr, FALSE);
        return;
    }
        if (g_menu && g_join_edit) {   // typing the host address for "join"
            if (wp == VK_ESCAPE) g_join_edit = false;
            else if (wp == 'V' && (GetKeyState(VK_CONTROL) & 0x8000)) paste_join_address(wnd);
            else if (wp == VK_RETURN && !g_join_addr.empty()) start_join();
            else if (wp == VK_RETURN) g_menu_status = "Enter a host address, or return and choose Find rooms.";
            else if (wp == VK_BACK && !g_join_addr.empty()) g_join_addr.pop_back();
            InvalidateRect(wnd, nullptr, FALSE);
            return;
        }
        if (g_menu && g_remap >= 0) {
            if (wp == VK_BACK) {
                for (int i = 0; i < ACTION_COUNT; ++i) g_keys[i] = kDefaultKeys[i];
                g_remap = -1;
            } else {
                if (wp != VK_ESCAPE) g_keys[g_remap] = int(wp);
                if (++g_remap >= ACTION_COUNT) g_remap = -1;
            }
            if (g_remap < 0) save_keys();
            InvalidateRect(wnd, nullptr, FALSE);
            return;
        }
        if (g_menu) {
            stv::host::PcMenuAction action;
            switch (wp) {
            case VK_UP: action = stv::host::PcMenuAction::Up; break;
            case VK_DOWN: action = stv::host::PcMenuAction::Down; break;
            case VK_LEFT: action = stv::host::PcMenuAction::Left; break;
            case VK_RIGHT: action = stv::host::PcMenuAction::Right; break;
            case VK_RETURN: action = stv::host::PcMenuAction::Accept; break;
            case VK_ESCAPE: action = stv::host::PcMenuAction::Back; break;
            default: return;
            }
            sync_menu_input();
            const auto event = g_pc_menu.handle(action, menu_context());
            if (event.item == stv::host::PcMenuItem::Multiplayer) g_host_mode.reset();
            frontend_event("menu_selection", unsigned(g_pc_menu.selected_item()), g_pc_menu.title());
            if (event.item != stv::host::PcMenuItem::None) frontend_event("menu_action", unsigned(event.item));
            if (g_title_submenu && g_pc_menu.page() == stv::host::PcMenuPage::Main) {
                g_title_submenu = false; g_mode_menu = g_menu = g_paused = true;
                return;
            }
            g_menu = g_pc_menu.is_open();
            using I = stv::host::PcMenuItem;
            bool save = event.delta != 0;
            switch (event.item) {
            case I::Resume: g_paused = false; break;
            case I::LocalCoop:
                g_title_submenu = false; g_paused = false;
                g_toast = g_enhanced ? "Player 2: add a credit, then press A or Arcade Start to join"
                                     : "Player 2: add a credit, then press Arcade Start to join";
                g_toast_until = GetTickCount64() + 5000;
                break;
            case I::MainMenu: g_confirm = ConfirmAction::MainMenu; break;
            case I::Character: g_char_select.open(); break;
            case I::RestartGame: g_confirm = ConfirmAction::Restart; break;
            case I::Quit: g_confirm = ConfirmAction::Quit; break;
            case I::Disconnect: g_confirm = ConfirmAction::Disconnect; break;
            case I::KeyboardBindings: g_remap = 0; break;
            case I::PadBindings: g_pad_controls = true; g_pad_capture = false; break;
            case I::ResetControls:
                std::copy(std::begin(kDefaultKeys), std::end(kDefaultKeys), g_keys);
                g_pad_bindings.reset(); g_deadzone = 12000; g_swap_pads = false;
                g_crosshair_style = stv::host::crosshair::kDefaultStyle;
                save_keys(); save = true; g_pad_router.suppress_until_neutral(); break;
            case I::SwapPads: g_swap_pads = !g_swap_pads; break;
            case I::ButtonPrompts: g_settings.prompt_style = (g_settings.prompt_style + (event.delta ? event.delta : 1) + 4) % 4; break;
            case I::StickDeadzone:
                g_deadzone = std::clamp(g_deadzone + event.delta * 4000, 4000, 24000); save_keys(); break;
            case I::Crosshair: {
                constexpr int n = stv::host::crosshair::kStyleCount;
                g_crosshair_style = stv::host::crosshair::Style((int(g_crosshair_style) + event.delta % n + n) % n);
                save_keys(); break;
            }
            case I::WindowScale:
                g_settings.window_scale = (g_settings.window_scale + event.delta + 7) % 7; resize_pc_window(); break;
            case I::Scaling:
                g_scale_mode = static_cast<stv::host::ScaleMode>((int(g_scale_mode) + event.delta + 3) % 3); break;
            case I::Fullscreen: toggle_fullscreen(); break;
            case I::FullscreenMode: g_settings.exclusive_fullscreen = !g_settings.exclusive_fullscreen; break;
            case I::PixelFilter: g_settings.filter = (g_settings.filter + event.delta + 8) % 8; g_menu_status.clear(); break;
            case I::Glow: g_settings.glow = (g_settings.glow + event.delta + 4) % 4; break;
            case I::Sharpen: g_settings.sharpen = (g_settings.sharpen + event.delta + 4) % 4; break;
            case I::Curvature: g_settings.curvature = (g_settings.curvature + event.delta + 4) % 4; break;
            case I::VisualPreset: {
                const int cur = stv::host::detect_visual_preset(g_settings), d = event.delta ? event.delta : 1;
                stv::host::apply_visual_preset(g_settings, cur < 0 ? (d < 0 ? 3 : 0) : (cur + d + 4) % 4);
                if (g_settings.hardware_rt && !g_resident_effects.prepare_dxr()) {
                    g_settings.hardware_rt = false;
                    g_menu_status = "Hardware ray tracing: " + g_resident_effects.dxr_error();
                }
                save = true; break;
            }
            case I::EnableAllEffects:
                stv::host::enable_all_visual_effects(g_settings);
                save = true; break;
            case I::EnhanceAll: g_settings.enhance = !g_settings.enhance; break;
            case I::Particles: g_settings.particles = !g_settings.particles; break;
            case I::Blood: g_settings.blood = !g_settings.blood; break;
            case I::Debris: g_settings.debris = !g_settings.debris; break;
            case I::Smoke: g_settings.smoke = !g_settings.smoke; break;
            case I::Fire: g_settings.fire = !g_settings.fire; break;
            case I::Shockwaves: g_settings.shockwaves = !g_settings.shockwaves; break;
            case I::PersistentGore: g_settings.persistent_gore = !g_settings.persistent_gore; break;
            case I::Destruction: g_settings.destruction = !g_settings.destruction; break;
            case I::WeaponImpacts: g_settings.weapon_impacts = !g_settings.weapon_impacts; break;
            case I::FluidSmoke: g_settings.fluid_smoke = !g_settings.fluid_smoke; break;
            case I::HardwareRT:
                if(g_settings.hardware_rt)g_settings.hardware_rt=false;
                else if(g_resident_effects.prepare_dxr())g_settings.hardware_rt=true;
                else g_menu_status="Hardware ray tracing: "+g_resident_effects.dxr_error();
                break;
            case I::ExplosiveDebris: g_settings.explosive_debris = !g_settings.explosive_debris; break;
            case I::MuzzleFlash: g_settings.muzzle_flash = !g_settings.muzzle_flash; break;
            case I::Brass: g_settings.brass = !g_settings.brass; break;
            case I::Voxels: g_settings.voxels = !g_settings.voxels; break;
            case I::Atmosphere: g_settings.atmosphere = (g_settings.atmosphere + event.delta + 4) % 4; break;
            case I::SpriteRim: g_settings.sprite_rim = (g_settings.sprite_rim + event.delta + 4) % 4; break;
            case I::RtBounce: g_settings.rt_bounce = (g_settings.rt_bounce + event.delta + 4) % 4; break;
            case I::VolumetricLight: g_settings.vol_light = (g_settings.vol_light + event.delta + 4) % 4; break;
            case I::ContactShadows: g_settings.contact_shadows = (g_settings.contact_shadows + event.delta + 4) % 4; break;
            case I::WetMaterials: g_settings.wet_materials = (g_settings.wet_materials + event.delta + 4) % 4; break;
            case I::HeatDistortion: g_settings.heat_distortion = (g_settings.heat_distortion + event.delta + 4) % 4; break;
            case I::EmissiveSpill: g_settings.emissive_spill = (g_settings.emissive_spill + event.delta + 4) % 4; break;
            case I::CinematicGrade: g_settings.cinematic_grade = (g_settings.cinematic_grade + event.delta + 4) % 4; break;
            case I::RoomCinema:
                g_settings.room_cinema = (g_settings.room_cinema + event.delta + 4) % 4;
                if (!g_settings.room_cinema) g_audio_peaks.reset();
                break;
            case I::CombatFeedback: g_settings.combat_feedback=(g_settings.combat_feedback+event.delta+4)%4;break;
            case I::CameraShake: g_settings.camera_shake=(g_settings.camera_shake+event.delta+4)%4;break;
            case I::ZoomPunch: g_settings.zoom_punch=(g_settings.zoom_punch+event.delta+4)%4;break;
            case I::HitFlash: g_settings.hit_flash=(g_settings.hit_flash+event.delta+4)%4;break;
            case I::EdgeEffects: g_settings.edge_effects=(g_settings.edge_effects+event.delta+4)%4;break;
            case I::WeaponSignatures: g_settings.weapon_signatures=(g_settings.weapon_signatures+event.delta+4)%4;break;
            case I::ReduceShake: g_settings.reduce_shake=!g_settings.reduce_shake;break;
            case I::ReduceFlashing: g_settings.reduce_flashing=!g_settings.reduce_flashing;break;
            case I::ReduceMotion: g_settings.reduce_motion=!g_settings.reduce_motion;break;
            case I::RunAhead: g_settings.run_ahead = (g_settings.run_ahead + event.delta + 4) % 4; break;
            case I::FrameRate: g_settings.unlocked_fps = !g_settings.unlocked_fps; break;
            case I::Vsync: g_settings.vsync = !g_settings.vsync; break;
            case I::ShowFps: g_settings.show_fps = !g_settings.show_fps; break;
            case I::VariantNotify: g_settings.variant_notify = !g_settings.variant_notify; break;
            case I::UpdateCheck: g_settings.update_check = !g_settings.update_check;
                if (g_settings.update_check && !scripted_run()) g_update_check.start(); break;
            case I::ScorePopups: g_settings.score_popups = !g_settings.score_popups; break;
            case I::Announcer: g_settings.announcer = (g_settings.announcer + (event.delta ? event.delta : 1) + 4) % 4; break;
            case I::RoomClearShow: g_settings.room_clear_show = !g_settings.room_clear_show; break;
            case I::ItemNames: g_settings.item_names = !g_settings.item_names; break;
            case I::OutfitP1: case I::OutfitP2: {
                auto& o = g_settings.outfit[std::size_t(event.item == I::OutfitP2)];
                o = stv::host::outfit::cycle(o, event.delta ? event.delta : 1);
                break;
            }
            case I::PrizeBursts: g_settings.prize_bursts = !g_settings.prize_bursts; break;
            case I::InstantReplay: g_settings.instant_replay = !g_settings.instant_replay; break;
            case I::MasterVolume:
                g_settings.volume = std::clamp(g_settings.volume + event.delta * 5, 0, 100);
                g_audio.set_volume(g_settings.volume); break;
            case I::Mute: g_settings.muted = !g_settings.muted; g_audio.set_muted(g_settings.muted); break;
            case I::SoundChannels: g_settings.extended_sound = !g_settings.extended_sound; break;
            case I::Reverb: g_settings.reverb = (g_settings.reverb + event.delta + 3) % 3; break;
            case I::StereoWidth: g_settings.audio_wide = !g_settings.audio_wide; break;
            case I::HiFiAudio: g_settings.audio_hifi = !g_settings.audio_hifi; break;
            case I::HiResAudio: g_settings.hires_audio = !g_settings.hires_audio; break;
            case I::KillTick: g_settings.kill_tick = !g_settings.kill_tick; if (!g_settings.kill_tick) g_kill_tick.stop(); break;
            case I::PlayerName:
                g_name_edit = true; g_name_draft = g_settings.player_name; g_name_cursor = 0; break;
            case I::HostMode: g_host_mode = !g_host_mode.value_or(g_enhanced); save = false; break;
            case I::PublicBrowser: start_lobby_search(true); break;
            case I::PublicHost: g_password_prompt=PasswordPrompt::Host; g_password_draft.clear(); g_password_cursor=0; break;
            case I::HostGame: start_lobby_host(); break;
            case I::RoomScores: retain_room_scores(); g_room_scores_open = true; g_menu = true; break;
            case I::DirectHost: start_lobby_host(true); break;
            case I::FindRooms: start_lobby_search(); break;
            case I::DirectJoin: g_join_edit = true; g_join_addr = last_join_addr(); break;
            case I::OperatorMenu: case I::SoundTest:
                g_test_frames = 30; g_title_submenu = false; g_menu = false; g_paused = false; break;
#if !defined(STV_PLAYER_RELEASE) || !STV_PLAYER_RELEASE
            case I::PlayfieldProfile: select_profile(!g_enhanced); break;
#endif
            default: break;
            }
            if (((event.item >= I::EnhanceAll && event.item <= I::ExplosiveDebris) ||
                 event.item==I::RoomCinema || event.item==I::HardwareRT || event.item==I::RtBounce || event.item==I::VolumetricLight ||
                 (event.item >= I::Atmosphere && event.item <= I::CinematicGrade) ||
                 (event.item>=I::CombatFeedback && event.item<=I::ReduceMotion)) &&
                g_frame_ready && g_resident_ready) {
                g_resident_ready = g_resident_effects.recompose(g_enhance_effects.packet(), g_settings);
                if (!g_resident_ready) build_software_frame(g_net.on && g_net.mr ? *g_net.mr : g_m);
                ++g_pixel_revision;
            }
            if (g_confirm != ConfirmAction::None) {
                g_confirm_yes = false; g_menu = true;
            }
            // Any action that closes the PC menu leaves the pre-game title flow;
            // a stale flag would later play menu music in the in-game options.
            if (!g_menu) g_title_submenu = false;
            if (save) save_preferences();
            sync_menu_input();
            InvalidateRect(wnd, nullptr, FALSE);
            return;
        }
}

void poll_pad_controls() {
    // 4 ms on the precise clock (GetTickCount64 made the old 8 ms gate ~15.6 ms),
    // so the render-rate crosshair follows the stick above 60 fps.
    // The tick gate is kept as well (the pad tests drive a mocked tick clock).
    static double previous = 0;
    static ULONGLONG previous_tick = 0;
    const double poll_ms = host_ms();
    const auto now = GetTickCount64();
    if (poll_ms - previous < 4.0 && now - previous_tick < 8) return;
    previous = poll_ms;
    previous_tick = now;
    sync_menu_input();
    stv::host::PadEvent event = stv::host::PadEvent::None;
    int event_slot = 0;   // pad that produced the menu event
    static std::array<bool,2> was_connected{};
    std::array<bool,2> now_connected{};
    std::array<std::string,2> pad_names;
    bool sdl_active = false;
#ifdef STV_SDL_PADS
    if (g_sdl_pads && g_sdl_pads->ready()) {
        sdl_active = true;
        g_sdl_pads->refresh();
        for (const auto& n : g_sdl_pads->take_notices()) {
            if (n.kind == stv::host::PadNotice::Kind::Connected) pad_names[n.slot] = n.name;
            if (n.kind == stv::host::PadNotice::Kind::BatteryLow) {
                g_toast = "PAD " + std::to_string(n.slot + 1) + " BATTERY LOW";
                g_toast_until = GetTickCount64() + 5000;
            }
        }
    }
#endif
    // XInput fallback reads all four user indices once per poll and maps the first
    // two connected ones to the pad slots.
    static stv::host::PadSlotMap xinput_map;
    std::array<XINPUT_STATE,XUSER_MAX_COUNT> xstates{};
    if (!sdl_active) {
        unsigned mask = 0;
        for (DWORD i = 0; i < XUSER_MAX_COUNT; ++i) if (pad_state(i, xstates[i])) mask |= 1u << i;
        xinput_map.update(mask);
    }
    for (int slot = 0; slot < 2; ++slot) {
        static std::array<bool,2> firing{};
        XINPUT_STATE x{};
        stv::host::PadSnapshot state{};
#ifdef STV_SDL_PADS
        if (g_sdl_pads && g_sdl_pads->ready()) {
            const auto sample = g_sdl_pads->read(slot);
            state = sample.state;
            x.Gamepad.sThumbLX = SHORT(sample.lx);
            x.Gamepad.sThumbLY = SHORT(std::clamp(sample.ly, -32768, 32767));
            x.Gamepad.sThumbRX = SHORT(sample.rx);
            x.Gamepad.sThumbRY = SHORT(std::clamp(sample.ry, -32768, 32767));
        } else
#endif
        if (!sdl_active && xinput_map.physical(slot) >= 0) {
            state.connected = true;
            x = xstates[xinput_map.physical(slot)];
        }
        if (!sdl_active && state.connected) {
            state.buttons = x.Gamepad.wButtons;
            if (x.Gamepad.bLeftTrigger > XINPUT_GAMEPAD_TRIGGER_THRESHOLD) state.buttons |= stv::host::PadLT;
            if (x.Gamepad.bRightTrigger > XINPUT_GAMEPAD_TRIGGER_THRESHOLD) state.buttons |= stv::host::PadRT;
        }
        if (state.connected) {
            // Stick directions are also bindable buttons (PC menu > Controller bindings).
            state.buttons |= stv::host::stick_buttons(x.Gamepad.sThumbLX, x.Gamepad.sThumbLY, g_deadzone, false)
                           | stv::host::stick_buttons(x.Gamepad.sThumbRX, x.Gamepad.sThumbRY, g_deadzone, true);
        }
        if (state.connected && !g_enhanced) {
            state.move = std::uint8_t(stick_bits(x.Gamepad.sThumbLX, x.Gamepad.sThumbLY));
            state.fire = std::uint8_t(stick_bits(x.Gamepad.sThumbRX, x.Gamepad.sThumbRY));
        }
        if (state.connected && g_enhanced) {
            const double lx=x.Gamepad.sThumbLX, ly=-double(x.Gamepad.sThumbLY);
            const double radius=std::hypot(lx,ly);
            state.move=0;
            if (radius>g_deadzone) {
                const double strength=std::min(1.0,(radius-g_deadzone)/(32767.0-g_deadzone));
                // Keep the direction true on screen with non-square arcade pixels.
                const double nx=lx/stv::host::kPixelAspect;
                const double scale=strength*127/std::hypot(nx,ly);
                const int mx=int(std::lround(nx*scale)), my=int(std::lround(ly*scale));
                state.motion=u16(u8(mx))|(u16(u8(my))<<8);
                if(state.motion) {
                    constexpr u8 directions[]={1,9,8,10,2,6,4,5};
                    const int sector=int(std::lround(std::atan2(nx,-ly)*4/3.14159265358979323846));
                    state.move=directions[(sector+8)%8];
                }
            }
            const double sx=x.Gamepad.sThumbRX, sy=x.Gamepad.sThumbRY;
            const double threshold=g_deadzone * (firing[slot] ? 0.82 : 1.0);
            state.fire=0;
            if (sx*sx + sy*sy > threshold*threshold) {
                // Clockwise from up, corrected for the arcade pixel aspect.
                const double angle=std::atan2(sx/stv::host::kPixelAspect,sy);
                const double sectors=angle*(4.0/3.14159265358979323846);
                const int sector=int(std::floor(sectors+0.5));
                constexpr int bits[]={1,9,8,10,2,6,4,5};
                state.fire=std::uint8_t(bits[(sector+8)%8]);
                state.aim=std::uint8_t(32+std::lround((sectors-sector)*62));
            }
        }
        firing[slot]=state.aim!=0;
        now_connected[slot]=state.connected;
        // Pad touched: its family's prompts. Only a change of pad state counts, so a
        // held button or resting stick cannot fight keyboard input every frame.
        static std::array<std::uint64_t, 4> prompt_pad_seen{};
        const std::uint64_t pad_now = state.connected ? ((std::uint64_t(state.buttons) << 16) | (std::uint64_t(state.move) << 8) | state.fire) : 0;
        const bool pad_edge = pad_now != 0 && pad_now != prompt_pad_seen[std::size_t(slot) & 3];
        prompt_pad_seen[std::size_t(slot) & 3] = pad_now;
        if (pad_edge) {
            bool ps = false;
#ifdef STV_SDL_PADS
            ps = sdl_active && g_sdl_pads->playstation(slot);
#endif
            note_prompt_device(ps ? stv::host::prompts::Device::PlayStation : stv::host::prompts::Device::Xbox);
        }
        const auto next = g_pad_router.update(slot, state, GetForegroundWindow() == g_wnd, now);
        if (event == stv::host::PadEvent::None || next == stv::host::PadEvent::Open) { event = next; event_slot = slot; }
    }
    // Hotplug notices by player. A pad lost while its player is in a local game
    // pauses into the PC menu, so the run is not lost to an empty battery.
    for (int slot = 0; slot < 2; ++slot) {
        if (now_connected[slot] == was_connected[slot]) continue;
        was_connected[slot] = now_connected[slot];
        const int player = g_swap_pads ? 1 - slot : slot;
        std::string text = "PLAYER " + std::to_string(player + 1) + " PAD " + (now_connected[slot] ? "CONNECTED" : "DISCONNECTED");
        if (now_connected[slot] && !pad_names[slot].empty()) text += ": " + pad_names[slot];
        if (!now_connected[slot] && !g_menu && !g_paused && !g_net.on && !scripted_run() &&
            stv::host::player_active(g_m, player)) {
            g_menu = true;
            sync_menu_input();
            text += " - PAUSED";
            InvalidateRect(g_wnd, nullptr, FALSE);
        }
        if (text.size() > 60) text.resize(60);
        g_toast = text;
        g_toast_until = GetTickCount64() + 4000;
    }
    // A on either pad skips the room-clear replay.
    if (g_big_replay.active() && !g_menu) {
        bool skip = event == stv::host::PadEvent::Confirm;
        for (int slot = 0; slot < 2; ++slot) skip |= (g_pad_router.fresh(slot) & stv::host::PadA) != 0;
        if (skip) g_big_replay.skip();
    }
    // START (or the legacy stick chord) backs out of a child or toggles pause.
    if (g_connecting) {
        if (event == stv::host::PadEvent::Open || event == stv::host::PadEvent::Back) g_cancel_connect = true;
        return;
    }
    if (event == stv::host::PadEvent::Open) {
        if (g_menu && g_remap >= 0) { g_remap = -1; save_keys(); }
        else if (g_menu) handle_menu_key(g_wnd, VK_ESCAPE);
        else g_menu = true;
        sync_menu_input();
        g_pad_router.suppress_until_neutral();
        InvalidateRect(g_wnd, nullptr, FALSE);
        return;
    }
    // Pad navigation must not manufacture keyboard bindings in the key-capture page.
    if (g_menu && g_remap >= 0) {
        if (event == stv::host::PadEvent::Back) {
            g_remap = -1; save_keys();
            InvalidateRect(g_wnd, nullptr, FALSE);
        }
        return;
    }
    if (g_menu && g_pad_controls && g_pad_capture) {
        const auto fresh = g_pad_router.fresh(g_swap_pads ? 1 - g_pad_player : g_pad_player);
        if (fresh & stv::host::PadClear) {
            g_pad_bindings.assign(pad_action(), 0);
        } else {
            const auto button = fresh & stv::host::PadAssignable;
            if (!button || !stv::host::PadBindings::valid(button)) return;
            const int swapped = g_pad_bindings.assign(pad_action(), button);
            if (swapped >= 0) {
                g_toast = "Swapped duplicate binding with " + std::string(kActionNames[swapped]);
                g_toast_until = now + 3000;
            }
        }
        g_pad_capture = false;
        save_keys();
        g_pad_router.suppress_until_neutral();
        InvalidateRect(g_wnd, nullptr, FALSE);
        return;
    }
    if (!g_menu) return;
    if (g_global_lb.is_open()) {
        // Shoulders/triggers/Y are not menu events; read them as fresh presses.
        for (int slot = 0; slot < 2; ++slot) {
            stv::host::LeaderboardInput inputs[5];
            const int count = stv::host::leaderboard_pad(g_pad_router.fresh(slot), inputs);
            for (int i = 0; i < count && g_global_lb.is_open(); ++i) g_global_lb.input(inputs[i]);
            if (count) InvalidateRect(g_wnd, nullptr, FALSE);
        }
        if (event == stv::host::PadEvent::Reset) {
            g_global_lb.input(stv::host::LeaderboardInput::Refresh);
            InvalidateRect(g_wnd, nullptr, FALSE);
        }
    }
    if (g_char_select.is_open()) {
        // Shoulders, triggers and X are not menu events; read them as fresh presses from either pad.
        // With two pads connected each drives its own player's cursor (SF2 style); a lone pad
        // edits whichever player LB/RB selected.
        const bool two_pads = now_connected[0] && now_connected[1];
        auto own = [&](int slot) { if (two_pads) g_char_select.focus(g_swap_pads ? 1 - slot : slot); };
        for (int slot = 0; slot < 2 && g_char_select.is_open(); ++slot) {
            const auto fresh = g_pad_router.fresh(slot);
            if (fresh & (stv::host::PadLT | stv::host::PadRT | stv::host::PadY)) own(slot);
            if (fresh & stv::host::PadY) handle_menu_key(g_wnd, 'R');
            if (fresh & stv::host::PadLB) handle_menu_key(g_wnd, 'Q');
            if (fresh & stv::host::PadRB) handle_menu_key(g_wnd, 'E');
            if (fresh & stv::host::PadLT) handle_menu_key(g_wnd, VK_PRIOR);
            if (fresh & stv::host::PadRT) handle_menu_key(g_wnd, VK_NEXT);
            if (fresh & stv::host::PadX) handle_menu_key(g_wnd, 'X');
        }
        if (event == stv::host::PadEvent::Reset) event = stv::host::PadEvent::None;   // X is DONE here
        if (event != stv::host::PadEvent::None && event != stv::host::PadEvent::Back && g_char_select.is_open()) own(event_slot);
    }
    switch (event) {
    case stv::host::PadEvent::Up: handle_menu_key(g_wnd, VK_UP); break;
    case stv::host::PadEvent::Down: handle_menu_key(g_wnd, VK_DOWN); break;
    case stv::host::PadEvent::Left: handle_menu_key(g_wnd, VK_LEFT); break;
    case stv::host::PadEvent::Right: handle_menu_key(g_wnd, VK_RIGHT); break;
    case stv::host::PadEvent::Confirm: handle_menu_key(g_wnd, VK_RETURN); break;
    case stv::host::PadEvent::Back: handle_menu_key(g_wnd, VK_ESCAPE); break;
    case stv::host::PadEvent::Reset: if (g_pad_controls || g_name_edit || g_password_prompt!=PasswordPrompt::None) handle_menu_key(g_wnd, VK_BACK); break;
    default: break;
    }
    sync_menu_input();
}

// Losing the foreground (Alt+Tab, another window, minimize) never pauses or
// otherwise changes the game; it keeps running. Only input is protected: keys
// and pad buttons held while away are ignored until released after returning,
// and the window repaints on return so no stale frame is left on screen. The
// main loop re-checks every iteration, so a missed message cannot skip this.
bool g_window_inactive = false;
bool window_inactive() {
    return g_wnd && (GetForegroundWindow() != g_wnd || IsIconic(g_wnd) || !IsWindowVisible(g_wnd));
}
void drop_held_input() {
    g_keyboard_blocked = true;
    g_pad_router.suppress_until_neutral();
}
void window_left() {
    if (g_window_inactive) return;
    g_window_inactive = true;
    drop_held_input();
}
void window_reactivated() {
    if (!g_window_inactive) return;
    g_window_inactive = false;
    drop_held_input();
    if (g_wnd) InvalidateRect(g_wnd, nullptr, FALSE);
}
void service_window_focus() {
    if (window_inactive()) window_left();
    else window_reactivated();
}

LRESULT CALLBACK wndproc(HWND wnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_SETCURSOR:
        if (reinterpret_cast<HWND>(wp) == wnd && LOWORD(lp) == HTCLIENT) {
            SetCursor(nullptr);
            return TRUE;
        }
        break;
    case WM_APP + 12: InvalidateRect(wnd, nullptr, FALSE); return 0;
    case WM_PAINT: paint(wnd); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_KILLFOCUS:
        window_left();
        return 0;
    case WM_SETFOCUS:
        if (!window_inactive()) window_reactivated();
        break;
    case WM_ACTIVATE:
        if (LOWORD(wp) == WA_INACTIVE) window_left();
        else if (!window_inactive()) window_reactivated();
        break;
    case WM_ACTIVATEAPP:
        if (!wp) window_left();
        break;
    case WM_SYSCOMMAND:
        // A bare Alt tap would open the system menu's modal loop and freeze the game loop.
        if ((wp & 0xfff0) == SC_KEYMENU && lp == 0) return 0;
        break;
    case WM_SYSKEYDOWN:
        if (wp == VK_RETURN) { if (!(lp & (LPARAM(1) << 30))) toggle_fullscreen(); return 0; }
        break;
    case WM_CHAR:
        if (g_menu && g_password_prompt!=PasswordPrompt::None) {
            if (wp>=32 && wp<=126 && g_password_draft.size()<32)
                g_password_draft.insert(g_password_cursor++,1,char(wp));
            InvalidateRect(wnd,nullptr,FALSE); return 0;
        }
        if (g_menu && g_name_edit && g_name_cursor < 10 &&
            ((wp >= '0' && wp <= '9') || (wp >= 'a' && wp <= 'z') || (wp >= 'A' && wp <= 'Z') ||
             wp == ' ' || wp == '.' || wp == '-')) {
            char c = char(wp);
            if (c >= 'a' && c <= 'z') c = char(c - 'a' + 'A');
            if (g_name_cursor == g_name_draft.size()) g_name_draft.push_back(c);
            else g_name_draft[g_name_cursor] = c;
            g_name_cursor = std::min<std::size_t>(10, g_name_cursor + 1);
            InvalidateRect(wnd, nullptr, FALSE);
            return 0;
        }
        if (g_menu && g_join_edit && g_join_addr.size() < 259 &&
            ((wp >= '0' && wp <= '9') || (wp >= 'a' && wp <= 'z') || (wp >= 'A' && wp <= 'Z') || wp == '.' || wp == ':' || wp == '-')) {
            g_join_addr.push_back(wchar_t(wp));
            InvalidateRect(wnd, nullptr, FALSE);
        }
        return 0;
    case WM_KEYDOWN:
        // New presses only (not auto-repeat), and not bare modifiers such as Alt-Tab.
        if (!(lp & (LPARAM(1) << 30)) && wp != VK_SHIFT && wp != VK_CONTROL && wp != VK_MENU &&
            wp != VK_LWIN && wp != VK_RWIN)
            note_prompt_device(stv::host::prompts::Device::Keyboard);
        if (g_connecting) {
            if (wp == VK_ESCAPE) g_cancel_connect = true;
            return 0;
        }
        if (g_mode_menu) {
            if ((lp & (LPARAM(1) << 30)) && (wp == VK_RETURN || wp == VK_ESCAPE)) return 0;
            handle_menu_key(wnd, wp); return 0;
        }
        if (g_big_replay.active() && !g_menu && (wp == VK_RETURN || wp == VK_SPACE || wp == VK_ESCAPE)) {
            if (!(lp & (LPARAM(1) << 30))) g_big_replay.skip();
            return 0;
        }
        if ((lp & (LPARAM(1) << 30)) && (wp == 'P' || wp == VK_F9 || wp == VK_F11 || wp == VK_F1 || wp == VK_ESCAPE)) return 0;
        if (wp == VK_F1 || (wp == VK_ESCAPE && !g_menu)) {
            if (g_menu && g_remap >= 0) { g_remap = -1; save_keys(); }
            else if (g_menu) handle_menu_key(wnd, VK_ESCAPE);
            else g_menu = true;
            sync_menu_input(); InvalidateRect(wnd, nullptr, FALSE); return 0;
        }
        if (g_menu) {
            if ((lp & (LPARAM(1) << 30)) && (wp == VK_RETURN || wp == VK_ESCAPE || wp == VK_BACK)) return 0;
            handle_menu_key(wnd, wp);
            sync_menu_input();
            return 0;
        }
        if (wp == VK_F11) { toggle_fullscreen(); return 0; }
        if (wp == 'P') { g_paused = !g_paused; InvalidateRect(wnd, nullptr, FALSE); return 0; }
        if (wp == VK_F9) { cycle_scale(); save_preferences(); InvalidateRect(wnd, nullptr, FALSE); return 0; }
        break;
    case WM_CLOSE:
        write_player_log("Session closed normally.");
        retain_room_scores();
        g_lb_client.stop();   // queued scores stay on disk for the next launch
        close_lobby();
        save_preferences(); save_cmos(); DestroyWindow(wnd); return 0;
    case WM_DESTROY: g_menu_title.notify_wnd.store(nullptr, std::memory_order_release); PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(wnd, msg, wp, lp);
}

std::wstring exe_dir() {
    wchar_t path[MAX_PATH];
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    std::wstring s(path);
    return s.substr(0, s.find_last_of(L"\\/"));
}

// The narrow-path loaders use the ANSI code page. A lossy conversion once
// caused a failed import to delete the user's copy. Try lossless conversion,
// then the 8.3 short path, before falling back to best effort.
std::string narrow(const std::wstring& w) {
    const auto convert = [](const std::wstring& text, bool& lossy) {
        std::string s;
        BOOL replaced = FALSE;
        const int n = text.empty() ? 0 : WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS, text.data(), int(text.size()),
                                                             nullptr, 0, nullptr, &replaced);
        if (n > 0) {
            s.resize(std::size_t(n));
            WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS, text.data(), int(text.size()), s.data(), n, nullptr, &replaced);
        }
        lossy = replaced != FALSE || (n <= 0 && !text.empty());
        return s;
    };
    bool lossy = false;
    std::string s = convert(w, lossy);
    if (!lossy) return s;
    wchar_t brief[MAX_PATH];
    const DWORD n = GetShortPathNameW(w.c_str(), brief, MAX_PATH);
    if (n && n < MAX_PATH) {
        bool short_lossy = false;
        std::string t = convert(std::wstring(brief, n), short_lossy);
        if (!short_lossy) return t;
    }
    return s;
}

void parse_launcher_args() {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    for (int i = 1; argv && i < argc; ++i) {
        const std::wstring arg(argv[i]);
        if (arg == L"--classic") g_launch_mode = 0;
        else if (arg == L"--widescreen") g_launch_mode = 1;
        else if (arg.rfind(L"--data=", 0) == 0) g_requested_data_dir = arg.substr(7);
        else if (arg == L"--data" && i + 1 < argc) g_requested_data_dir = argv[++i];
        else if (arg == L"--portable") g_portable = true;
    }
    if (argv) LocalFree(argv);

    wchar_t value[32768]{};
    if (!GetEnvironmentVariableW(L"RECOMPLAUNCHER", value, DWORD(std::size(value)))) g_recomp_launcher = false;
    else g_recomp_launcher = value[0] == L'1' && value[1] == L'\0';
    if (!g_recomp_launcher) return;
    if (g_requested_data_dir.empty() &&
        GetEnvironmentVariableW(L"RECOMPLAUNCHER_DATA", value, DWORD(std::size(value))) &&
        value[0]) {
        g_requested_data_dir = value;
    }
    if (GetEnvironmentVariableW(L"RECOMPLAUNCHER_MODE", value, DWORD(std::size(value))) &&
        std::wcscmp(value, L"bigpicture") == 0) {
        g_launcher_big_picture = true;
    }
    if (GetEnvironmentVariableW(L"RECOMPLAUNCHER_PAD", value, DWORD(std::size(value))) &&
        std::wcscmp(value, L"playstation") == 0) {
        g_launcher_playstation = true;
    }
}

void write_player_log(std::string_view text) {
    if (g_data_dir.empty()) return;
    const auto directory = std::filesystem::path(g_data_dir) / L"logs";
    std::error_code ec;
    std::filesystem::create_directories(directory, ec);
    if (ec) return;
    FILE* file = nullptr;
    const auto path = (directory / L"SmashTV.log").wstring();
    if (_wfopen_s(&file, path.c_str(), L"a") != 0 || !file) return;
    SYSTEMTIME now{};
    GetLocalTime(&now);
    std::fprintf(file, "%04u-%02u-%02u %02u:%02u:%02u  %.*s\n",
                 now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond,
                 int(text.size()), text.data());
    std::fclose(file);
}

// Milliseconds since process start, for the startup stage lines in SmashTV.log.
void log_startup_stage(const char* stage) {
    FILETIME created{}, exited{}, kernel{}, user{}, now{};
    GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user);
    GetSystemTimePreciseAsFileTime(&now);
    const auto ticks = [](const FILETIME& t) { return (u64(t.dwHighDateTime) << 32) | t.dwLowDateTime; };
    char line[128];
    std::snprintf(line, sizeof line, "Startup: %s at %llu ms.", stage,
                  (unsigned long long)((ticks(now) - ticks(created)) / 10000));
    write_player_log(line);
}

bool find_roms(std::filesystem::path& cache) {
    if (!g_requested_data_dir.empty()) {
        g_data_dir = g_requested_data_dir;
    } else {
        wchar_t app[32768];
        const DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", app, DWORD(std::size(app)));
        g_data_dir = n && n < std::size(app) ? std::wstring(app) + L"\\SmashTV" : exe_dir();
    }
    std::error_code ec;
    std::filesystem::create_directories(g_data_dir, ec);
    if (ec) {
        MessageBoxW(nullptr, L"Could not create the SmashTV data folder.", L"Smash T.V. setup", MB_ICONERROR);
        return false;
    }
    const auto log = std::filesystem::path(g_data_dir) / L"logs" / L"SmashTV.log";
    const auto log2 = std::filesystem::path(g_data_dir) / L"logs" / L"SmashTV.previous.log";
    const auto log3 = std::filesystem::path(g_data_dir) / L"logs" / L"SmashTV.older.log";
    MoveFileExW(log2.c_str(), log3.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
    MoveFileExW(log.c_str(), log2.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
    DeleteFileW(log.c_str());
    write_player_log(g_recomp_launcher ? "Launcher session starting." : "Standalone session starting.");
    cache = std::filesystem::path(g_data_dir) /
            (g_recomp_launcher ? std::filesystem::path(L"cache") / L"retail-l8.dat"
                                : std::filesystem::path(L"retail-l8.dat"));
    std::filesystem::create_directories(cache.parent_path(), ec);
    if (ec) {
        write_player_log("The data cache folder could not be created.");
        return false;
    }
    std::string error;
    if (stv::gsp::load_imported_roms(g_m, cache, error)) {
        write_player_log("Private retail L8 cache loaded.");
        return true;
    }

    wchar_t selected[32768]{};
    const DWORD selected_length = GetEnvironmentVariableW(L"STV_HOST_ROM_ZIP", selected, DWORD(std::size(selected)));
    std::filesystem::path source;
    if (selected_length && selected_length < std::size(selected)) source = selected;
    while (true) {
        if (source.empty()) {
            wchar_t file[32768]{};
            OPENFILENAMEW ofn{sizeof(ofn)};
            ofn.lpstrFilter = L"Smash T.V. ROM archives (*.zip)\0*.zip\0";
            ofn.lpstrFile = file;
            ofn.nMaxFile = DWORD(std::size(file));
            ofn.lpstrTitle = L"Smash T.V. setup | Select ROM ZIP (split, merged or non-merged)";
            ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_EXPLORER;
            if (!GetOpenFileNameW(&ofn)) return false;
            source = file;
        }
        wchar_t temp[MAX_PATH]{};
        if (!GetTempFileNameW(g_data_dir.c_str(), L"stv", 0, temp)) {
            write_player_log("The temporary import file could not be created.");
            MessageBoxW(nullptr, L"Could not create a file in the SmashTV data folder.", L"Smash T.V. setup", MB_ICONERROR);
            return false;
        }
        if (stv::gsp::import_rom_set(source, temp, error) && stv::gsp::load_imported_roms(g_m, temp, error)) {
            if (MoveFileExW(temp, cache.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
                write_player_log("Private retail L8 ROM import completed.");
                return true;
            }
            error = "Could not finish saving the imported data in the SmashTV data folder.";
        }
        DeleteFileW(temp);
        write_player_log("ROM import failed: " + error);
        if (MessageBoxA(nullptr, error.c_str(), "Smash T.V. setup", MB_ICONWARNING | MB_RETRYCANCEL) != IDRETRY)
            return false;
        source.clear();
    }
}
} // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int show) {
    // per-monitor DPI aware: Windows must not bitmap-stretch the window (4K integer scaling)
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    parse_launcher_args();
    std::filesystem::path zip;
    if (!find_roms(zip)) return 1;
    std::string err;
    g_rom_path = zip;
    capture_menu_title(g_rom_path);
    g_menu_font_ready = g_menu_font.bind(g_m,[](u32 addr){return stv::gsp::rlong(g_m,addr);});
    g_enhanced = load_profile();
    if (g_enhanced) {
        g_m.enhanced = true;
        g_m.set_wide(1024, 137);
        if (!stv::gsp::apply_enhanced(g_m, 137)) {
            MessageBoxA(nullptr, "Enhanced profile table does not match the L8 data", "Smash T.V.", MB_ICONERROR);
            return 2;
        }
    }
    g_m.reset();
    load_cmos();
    load_keys();
    g_pc = g_m.reset_vector();
    g_proof.begin(g_enhanced, g_m.cmos);
    log_startup_stage("ROM data and profile ready");
    if (!g_snd.load_roms(g_m.snd_u4, g_m.snd_u19, g_m.snd_u20, err)) {
        MessageBoxA(nullptr, ("The sound ROMs could not be imported:\n" + err).c_str(), "Smash T.V.", MB_ICONERROR);
        return 2;
    }
    // Create the D3D11 device and resident shaders (about 0.2 s) on a worker
    // while the audio device, scheduler, pads and online services start; nothing
    // touches the presenter until the join below, before the window exists and
    // before the game clock starts.
    g_enhance_effects.use_gpu_simulation(true);
    auto gpu_preparation = std::async(std::launch::async, [] { return g_resident_effects.prepare(); });
    bool audio = g_audio.open();
    log_startup_stage("audio opened");
    load_preferences();
    if (g_settings.update_check && !scripted_run()) g_update_check.start();
    const bool audio_initial_device = audio;
    g_mixer = std::make_unique<stv::snd::Mixer>(g_audio.rate());
    wchar_t audio_timeline[8]{};
    g_audio_telemetry.start(GetEnvironmentVariableW(L"STV_AUDIO_TELEMETRY", audio_timeline, 8) == 1 &&
                            audio_timeline[0] == L'1');
    g_snd.mixer = g_mixer.get();
    g_snd.power_on();
    g_sched = std::make_unique<stv::game::CoScheduler>(g_m, g_snd);
    connect_confirmed_sound();
    connect_machine_callbacks();
#ifdef STV_SDL_PADS
    SDL_SetMainReady();
    g_sdl_pads = std::make_unique<stv::host::SdlPads>();
    if (g_sdl_pads->ready()) {
        SDL_SetGamepadEventsEnabled(false);
        SDL_SetJoystickEventsEnabled(false);
    }
#endif
    if (!g_data_dir.empty()) g_room_splits.load(std::filesystem::path(g_data_dir) / L"room_splits.txt");
    load_outfit_sprites();
    g_achievements.start(scripted_run() || GetEnvironmentVariableW(L"STV_HOST_FRAMES", nullptr, 0) != 0,
                         g_data_dir.empty() ? std::filesystem::path{} : std::filesystem::path(g_data_dir) / L"achievements.txt");
    start_leaderboard(scripted_run() || GetEnvironmentVariableW(L"STV_HOST_FRAMES", nullptr, 0) != 0);
    log_startup_stage("input and online services started");
    g_resident_prepared = gpu_preparation.get();
    if (!g_resident_prepared) g_menu_status = "GPU effects: " + g_resident_effects.error();
    log_startup_stage("GPU effects prepared");
    // Interactive launches overlap DXR setup (D3D12 device and pipeline, up to
    // 0.6 s on a cold driver cache) with the window and power-on boot; scripted
    // and smoke runs keep the synchronous order their fixtures expect.
    const bool dxr_async = !scripted_run() && !GetEnvironmentVariableW(L"STV_HOST_FRAMES", nullptr, 0);
    if(g_settings.hardware_rt && !(dxr_async ? g_resident_effects.prepare_dxr_async() : g_resident_effects.prepare_dxr())) {
        // First run (ULTRA default) on a GPU without DXR: quietly fall back.
        if (g_settings_first_run) g_settings.hardware_rt = false;
        else g_menu_status="Hardware ray tracing: "+g_resident_effects.dxr_error();
    }
    log_startup_stage("ray tracing prepared");
    if (HMODULE x = LoadLibraryExW(L"xinput1_4.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32))
        g_xinput = reinterpret_cast<XInputGetStateFn>(reinterpret_cast<void*>(GetProcAddress(x, "XInputGetState")));

    if (HMODULE dwm = LoadLibraryExW(L"dwmapi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32))
        g_dwm_flush = reinterpret_cast<DwmFlushFn>(reinterpret_cast<void*>(GetProcAddress(dwm, "DwmFlush")));

    WNDCLASSW wc{};
    wc.lpfnWndProc = wndproc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(IDI_SMASHTV));
    wc.lpszClassName = L"SmashTVNative";
    RegisterClassW(&wc);
    // initial client area: the integer "fill" size for 85% of the primary work area
    // (physical pixels, the process is DPI aware), so 4K starts at 5x6 rather than tiny
    RECT work{0, 0, 1280, 960};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    const stv::host::Scale start = stv::host::compute_scale((work.right - work.left) * 85 / 100,
                                                            (work.bottom - work.top) * 85 / 100, vis_w(), VIS_H,
                                                            stv::host::ScaleMode::IntegerFill);
    RECT r{0, 0, std::max(start.w, 640), std::max(start.h, 480)};
    AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
    g_wnd = CreateWindowW(wc.lpszClassName, L"Smash T.V.", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                          r.right - r.left, r.bottom - r.top, nullptr, nullptr, inst, nullptr);
    g_menu_title.notify_wnd.store(g_wnd, std::memory_order_release);
    const bool launch_online = parse_net_args();
    if (!scripted_run() && !launch_online && g_launch_mode < 0) {
        g_mode_menu = g_menu = g_paused = true;
    }
    // Automated runs (scripted replays, smoke frames) present unthrottled; the
    // interactive player is paced by the display's frame-latency object, which
    // a variable-refresh display follows automatically. Must precede the first
    // window paint, which creates the swap chain. STV_PRESENT_PACING=1 measures
    // the paced path in a smoke run.
    g_resident_effects.set_present_pacing(
        GetEnvironmentVariableW(L"STV_PRESENT_PACING", nullptr, 0) != 0 ||
        (!scripted_run() && GetEnvironmentVariableW(L"STV_HOST_FRAMES", nullptr, 0) == 0));
    ShowWindow(g_wnd, show);
    if (g_settings.window_scale) resize_pc_window();
    if (g_launcher_big_picture && !g_settings.fullscreen) g_transient_fullscreen = true;
    if (g_settings.fullscreen || g_launcher_big_picture) toggle_fullscreen(false);
    if (launch_online && !net_connect(zip)) return 3;
    log_startup_stage("window shown");

    LARGE_INTEGER freq{}, now{};
    QueryPerformanceFrequency(&freq);
    stv::host::FrameClock simulation_clock;
    g_sim_clock = &simulation_clock;
    if (!simulation_clock.configure(u64(freq.QuadPart))) {
        MessageBoxA(g_wnd, "The performance-counter frequency is unsupported", "Smash T.V.", MB_ICONERROR);
        return 4;
    }
    static_assert(PS_PER_FRAME == stv::host::FrameClock::kRateDenominator * PS_PER_PIXEL);
    u64 frames_since_save = 0, clock_rebases = 0, clock_suspensions = 0;
    // Offline host suspensions longer than this are not replayed as fast-forward.
    constexpr u64 kSuspensionSeconds = 1;
    double simulation_max_late_ms = 0;
    bool clock_paused = false, output_was_paused = false, previous_net_mode = g_net.on;
    g_present = {};
    g_simulation_steps = 0;
    // Output failures never rebase or retime the game. The same exact QPC
    // deadlines apply with or without an endpoint; raw mixer samples are kept
    // on the original board clock and only the device sink matches clock drift.
    auto audio_status = [&] {
        const bool was_available = audio;
        audio = g_audio.ok();
        if (audio == was_available) return;
        g_toast = audio ? "Audio output restored." : "Audio output unavailable; reconnecting.";
        g_toast_until = GetTickCount64() + 5000;
        frontend_event(audio ? "audio_output_restored" : "audio_output_lost",
                       g_audio.errors(), g_audio.error_stage());
    };
    if (!audio) {
        g_toast = "Audio output unavailable; reconnecting.";
        g_toast_until = GetTickCount64() + 5000;
    }
    // Smoke test: STV_HOST_FRAMES=N runs N frames, writes timing/audio statistics to
    // %TEMP%\smashtv_host.json and exits.
    u64 smoke_frames = 0, frames_run = 0, samples_made = 0;
    u64 raw_pcm_hash = stv::host::ConfirmedAudioAudit::kOffset;
    {
        wchar_t buf[32];
        if (GetEnvironmentVariableW(L"STV_HOST_FRAMES", buf, 32)) smoke_frames = _wtoi64(buf);
        wchar_t path[MAX_PATH];
        if (GetEnvironmentVariableW(L"STV_HOST_INPUTS", path, MAX_PATH) &&
            !stv::net::load_scripted_inputs(narrow(path), smoke_frames ? u32(smoke_frames) : 1u << 21, g_script1, g_script2)) {
            MessageBoxA(nullptr, "STV_HOST_INPUTS: cannot read the input file", "Smash T.V.", MB_ICONERROR);
            return 1;
        }
    }
    // Player start: the original power-on tests, memory check and CMOS notice still
    // execute, in full and in order, but unseen and unpaced with released controls;
    // the first presented frame is the retail TITLPAGE intro image (ATSTRT has stored
    // GAMSTATE 30h and TITLE has rendered for 320 frames, also past the
    // "FAILURE IN CMOS RAM / DEFAULT ADJUSTMENTS RESTORED" notice of a first run:
    // default-adjustments screen). Nothing is patched or skipped in the program; RAM/CMOS/sound state is
    // exactly the power-on result. Scripted, smoke and online runs keep the visible
    // paced boot; STV_BOOT=full restores it for a normal launch.
    wchar_t boot_mode[8]{};
    const bool boot_skip_allowed = !smoke_frames && !scripted_run() &&
        !(GetEnvironmentVariableW(L"STV_BOOT", boot_mode, 8) == 4 && std::wcscmp(boot_mode, L"full") == 0);
    bool boot_skip = boot_skip_allowed && !g_net.on;
    u32 boot_skip_frames = 0;
    unsigned intro_title_frames = 0;
    LARGE_INTEGER boot_skip_started{};
    bool boot_last_unseen = false;
    u64 seen_resets = g_machine_resets;
    constexpr u32 kBootSkipLimit = 4000;   // about 73 s of arcade time: then show whatever is there
    // ROM/window/lobby setup and scripted-input parsing can outlast the initial
    // device silence. Prime once at the actual game-clock epoch, never by
    // running simulation early to refill an empty output queue.
    (void)g_audio.service(GetTickCount64());
    audio_status();
    if (audio) { (void)g_audio.discard_pending(); audio_status(); }
    LARGE_INTEGER start_time{};
    QueryPerformanceCounter(&start_time);
    simulation_clock.reset(u64(start_time.QuadPart));
    auto finish_report = [&](bool timeout = false) {
        if (smoke_frames && (frames_run >= smoke_frames || timeout)) {
            LARGE_INTEGER t;
            QueryPerformanceCounter(&t);
            wchar_t path[MAX_PATH];
            GetTempPathW(MAX_PATH, path);
            FILE* f = nullptr;
            std::wstring report = std::wstring(path) + L"smashtv_host.json";
            wchar_t custom[MAX_PATH];
            if (GetEnvironmentVariableW(L"STV_HOST_REPORT", custom, MAX_PATH)) report = custom;   // automation: another file
            const u32 audio_queued = g_audio.queued();
            audio_status();
            observe_audio_output(true);
            if (_wfopen_s(&f, report.c_str(), L"w") == 0 && f) {
                std::fprintf(f,
                             "{\"frames\": %llu, \"seconds\": %.3f, \"audio_device\": %s, \"audio_rate\": %u, "
                             "\"samples\": %llu, \"main_faults\": %zu, \"sound_fault\": \"%s\", \"frame_number\": %llu, "
                             "\"queued\": %u, \"timed_out\": %s, \"first_fault\": \"%s\", \"first_fault_addr\": \"%08x\", ",
                             (unsigned long long)frames_run, double(t.QuadPart - start_time.QuadPart) / double(freq.QuadPart),
                             audio ? "true" : "false", g_audio.rate(), (unsigned long long)samples_made, g_m.faults.size(),
                             g_snd.fault.c_str(), (unsigned long long)g_m.frame_number, audio_queued,
                             timeout ? "true" : "false", g_m.faults.empty() ? "" : g_m.faults.front().what.c_str(),
                             g_m.faults.empty() ? 0u : unsigned(g_m.faults.front().addr));
                // Retain the bounded access observations so a later gameplay
                // access can be distinguished from the existing POST boundary.
                // This reports the recorded list; the machine caps it at 256.
                std::fputs("\"main_fault_details\": [", f);
                const std::size_t fault_count = std::min(g_m.faults.size(), std::size_t(256));
                for (std::size_t i = 0; i < fault_count; ++i) {
                    const auto& fault = g_m.faults[i];
                    std::fprintf(f, "%s{\"what\":\"", i ? "," : "");
                    for (unsigned char ch : fault.what) {
                        if (ch < 0x20) std::fprintf(f, "\\u%04x", unsigned(ch));
                        else {
                            if (ch == '"' || ch == '\\') std::fputc('\\', f);
                            std::fputc(ch, f);
                        }
                    }
                    std::fprintf(f, "\",\"address\":\"%08x\",\"cycle\":%llu}",
                                 unsigned(fault.addr), (unsigned long long)fault.cycle);
                }
                std::fputs("], \"main_fault_record_limit\": 256, ", f);
                std::fprintf(f, "\"audio_initial_device\": %s, \"audio_errors\": %u, \"audio_error_stage\": \"%s\", \"audio_error_code\": \"%08x\", ",
                             audio_initial_device ? "true" : "false", g_audio.errors(), g_audio.error_stage(),
                             unsigned(g_audio.error_code()));
                write_audio_recovery(f);
                // game position (CIRCUIT, WAVE, P1 lives) to check a replayed scenario against lockstep
                std::fprintf(f, "\"profile\": \"%s\", \"visible_width\": %d, \"visible_height\": %d, ",
                             g_enhanced ? "enhanced_l8_16_9" : "reference_l8", vis_w(), VIS_H);
                std::fprintf(f, "\"audio_underruns\": %llu, \"audio_min_queued_ms\": %.1f, ",
                             (unsigned long long)g_audio.underruns(),
                             g_audio.min_padding() == UINT32_MAX ? -1.0 : 1000.0 * g_audio.min_padding() / g_audio.rate());
                {   // Test hook: dump the replay proof of this scripted run for the verifier.
                    wchar_t proof_path[MAX_PATH];
                    if (GetEnvironmentVariableW(L"STV_HOST_REPLAY_OUT", proof_path, MAX_PATH)) {
                        const auto proof = g_proof.encode(std::size_t(1) << 30);
                        FILE* pf = nullptr;
                        if (!proof.empty() && !_wfopen_s(&pf, proof_path, L"wb") && pf) {
                            std::fwrite(proof.data(), 1, proof.size(), pf);
                            std::fclose(pf);
                        }
                        std::fprintf(f, "\"replay_proof_bytes\": %zu, \"replay_proof_frames\": %llu, ",
                                     proof.size(), (unsigned long long)g_proof.frames());
                    }
                }
                u64 ram_hash = stv::host::ConfirmedAudioAudit::kOffset;
                u64 frame_hash = stv::host::ConfirmedAudioAudit::kOffset;
                for (u16 word : g_m.ram) stv::host::ConfirmedAudioAudit::hash_word(ram_hash, word, 2);
                for (u16 word : g_m.frame) stv::host::ConfirmedAudioAudit::hash_word(frame_hash, word, 2);
                std::fprintf(f, "\"observation_hash_algorithm\": \"fnv1a64_little_endian\", "
                             "\"raw_pcm_hash\": \"%016llx\", \"final_ram_hash\": \"%016llx\", "
                             "\"final_framebuffer_hash\": \"%016llx\", \"main_cycles\": %llu, \"sound_cycles\": %llu, "
                             "\"mixer_ym_samples\": %llu, ",
                             (unsigned long long)raw_pcm_hash, (unsigned long long)ram_hash,
                             (unsigned long long)frame_hash, (unsigned long long)g_m.c.cyc,
                             (unsigned long long)g_snd.cpu.cyc, (unsigned long long)g_mixer->ym_generated());
                const double elapsed = double(t.QuadPart - start_time.QuadPart) / double(freq.QuadPart);
                std::fprintf(f, "\"presentation_schema\": 2, \"presentation_mode\": \"%s\", "
                             "\"presentation_frames\": %llu, \"presentation_failures\": %llu, \"frame_captures\": %llu, "
                             "\"presentation_fps\": %.3f, \"presentation_window_visible\": %s, "
                             "\"content_width\": %d, \"content_height\": %d, \"content_rect\": [%ld, %ld, %ld, %ld], "
                             "\"presentation_client_width\": %d, \"presentation_client_height\": %d, "
                             "\"simulation_hz\": %.9f, \"simulation_rate_numerator\": %llu, \"simulation_rate_denominator\": %llu, "
                             "\"simulation_seconds\": %.9f, \"simulation_clock_rebases\": %llu, \"simulation_clock_suspensions\": %llu, \"simulation_max_late_ms\": %.3f, "
                             "\"audio_output_samples\": %llu, \"audio_output_ratio\": %.9f, ",
                             g_settings.sync_presentation() ? (g_compositor_failed ? "uncapped_compositor_error" : "compositor_synced") : g_settings.vsync ? "unlocked_vsync" : "uncapped",
                             (unsigned long long)g_present.count, (unsigned long long)g_present.failures,
                             (unsigned long long)g_frame_captures, elapsed > 0 ? double(g_present.count) / elapsed : 0.0,
                             IsWindowVisible(g_wnd) && !IsIconic(g_wnd) ? "true" : "false",
                             g_frame_width, VIS_H, g_present.destination.left, g_present.destination.top,
                             g_present.destination.right, g_present.destination.bottom,
                             g_present.client_width, g_present.client_height,
                             elapsed > 0 ? double(frames_run) / elapsed : 0.0,
                             (unsigned long long)stv::host::FrameClock::kRateNumerator,
                             (unsigned long long)stv::host::FrameClock::kRateDenominator,
                             double(frames_run) * stv::host::FrameClock::kSeconds,
                             (unsigned long long)clock_rebases, (unsigned long long)clock_suspensions, simulation_max_late_ms,
                             (unsigned long long)g_audio.output_samples(), g_audio.output_ratio());
                std::fprintf(f, "\"audio_output_resyncs\": %llu, \"audio_dropped_source_samples\": %llu, \"audio_dropped_device_frames\": %llu, "
                             "\"audio_pending_limit_samples\": %u, \"audio_max_pending_samples\": %u, ",
                             (unsigned long long)g_audio.output_resyncs(),
                             (unsigned long long)g_audio.dropped_source_samples(),
                             (unsigned long long)g_audio.dropped_device_frames(),
                             g_audio.pending_limit_samples(), g_audio.maximum_pending_samples());
                std::fprintf(f, "\"present_still_drawing\": %llu, \"present_tearing\": %s, ", (unsigned long long)g_resident_effects.present_retries(), g_resident_effects.present_tearing() ? "true" : "false");
                std::fprintf(f, "\"gpu_timing\": %s, \"exclusive_fullscreen\": %s, \"foreground\": %s, ", g_resident_effects.gpu_timing_json().c_str(), g_resident_effects.exclusive_json().c_str(), GetForegroundWindow() == g_wnd ? "true" : "false");
                std::fprintf(f, "\"present_path\": %s, ", g_resident_effects.present_path_json().c_str());
                std::fprintf(f, "\"compositor_waits\": %llu, \"compositor_wait_errors\": %llu, \"compositor_wait_max_ms\": %.3f, ",
                             (unsigned long long)g_compositor.completed(), (unsigned long long)g_compositor.errors(),
                             g_compositor.maximum_ms());
                std::fprintf(f, "\"circuit\": %u, \"wave\": %u, \"p1_lives\": %u, \"present_max_ms\": %.2f, \"present_ms_hist\": [",
                             g_m.rw(0x010EB610u), g_m.rw(0x010EB630u), g_m.rw(0x01086360u), g_present.maximum_ms);
                for (std::size_t i = 0; i < g_present.histogram.size(); ++i)
                    std::fprintf(f, "%s%llu", i ? ", " : "", (unsigned long long)g_present.histogram[i]);
                std::fputs("], \"host_stage_timing\": {", f);
                g_time_sim.write(f, "simulation", true);
                g_time_scene.write(f, "scene_and_effects", true);
                g_time_present.write(f, "presentation", false);
                std::fputs("},\"audio_output_timeline\":", f);
                g_audio_telemetry.write_json(f);
                std::fputs("}\n", f);
                std::fclose(f);
            }
            PostQuitMessage(0);
        }
    };
    // Unlocked active presentation has no timer wait. This timer handles paused,
    // hidden/clipped windows and deadlines during the optional compositor wait.
    HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    if (!timer) timer = CreateWaitableTimerW(nullptr, TRUE, nullptr);
    u64 menu_music_last_qpc = 0;
    bool menu_music_failed = false;
    std::vector<float> menu_music_pcm;
    std::vector<float> menu_sfx_pcm;
    // Runs unseen power-on frames for at most budget_ms; returns true when the
    // boot has reached its first shown frame. preboot: the main menu is up.
    auto run_boot_frames = [&](int budget_ms, bool preboot) {
        LARGE_INTEGER slice{}, at{};
        QueryPerformanceCounter(&slice);
        if (!boot_skip_frames) boot_skip_started = slice;
        bool finished = false;
        for (;;) {
            const u16 scene = game_scene_state(g_m);
            finished = startup_intro_ready(g_m,intro_title_frames) || scene == 0x10 || scene == 0x18 || scene == 0x50 ||
                       boot_skip_frames >= kBootSkipLimit || g_m.stop || !g_snd.fault.empty();
            if (finished) break;
            g_m.ports[0] = g_m.ports[1] = 0xffff;   // all controls released (active low)
            if (g_host_solo || g_net.on) g_proof.taint();
            if (g_host_solo) record_room_frame(0,0,u16(0xffff));
            else if (preboot) {
                // Pre-boot under the menu: keep the room history from power-on,
                // exactly as a boot started by Start would record it.
                if (!g_preboot_frames) { g_room_boot_cmos = g_m.cmos; g_room_history.clear(); g_room_frames = 0; }
                g_record_local = true;
                record_local_frame();
                g_record_local = false;
                ++g_preboot_frames;
            }
            else record_local_frame();
            // Unseen frames skip only the pixel writes (render_line keeps
            // autoerase and markers). The intro exit is predictable, so its
            // final frames are drawn in full; an early exit presents the next frame.
            g_m.skip_pixels = intro_title_frames + 2 < 320 && boot_skip_frames + 2 < kBootSkipLimit;
            boot_last_unseen = g_m.skip_pixels;
            run_one_frame();
            g_m.skip_pixels = false;
            g_pcm.clear();                          // power-on sound is generated, not played
            if (g_frame_done) { ++boot_skip_frames; ++g_simulation_steps; }
            QueryPerformanceCounter(&at);
            if ((at.QuadPart - slice.QuadPart) * 1000 >= freq.QuadPart * budget_ms) break;   // keep the window responsive
        }
        return finished;
    };
    // Once the boot finished under the menu, Start shows its last frame.
    bool boot_pending_present = false;
    auto finish_boot = [&](bool preboot) {
        boot_skip = false;
        g_host_booting = false;
        { char where[40]; std::snprintf(where, sizeof where, "state %02x background %08x", unsigned(game_scene_state(g_m)), unsigned(scene_background(g_m))); frontend_event("boot_skipped", boot_skip_frames, where); }
        LARGE_INTEGER at{};
        QueryPerformanceCounter(&at);
        // The RAM/framebuffer hashes let a log compare boots taken on different paths.
        u64 ram_hash = stv::host::ConfirmedAudioAudit::kOffset, frame_hash = ram_hash;
        for (u16 word : g_m.ram) stv::host::ConfirmedAudioAudit::hash_word(ram_hash, word, 2);
        for (u16 word : g_m.frame) stv::host::ConfirmedAudioAudit::hash_word(frame_hash, word, 2);
        char line[224];
        std::snprintf(line, sizeof line, "Power-on boot: %u frames in %llu ms%s; ram %016llx, frame %016llx%s.", boot_skip_frames,
                      (unsigned long long)((at.QuadPart - boot_skip_started.QuadPart) * 1000 / freq.QuadPart),
                      preboot ? " (behind the main menu)" : "", (unsigned long long)ram_hash,
                      (unsigned long long)frame_hash, boot_last_unseen ? " (last frame unseen)" : "");
        write_player_log(line);
        if (!preboot) log_startup_stage("first frame");
    };
    MSG msg;
    for (;;) {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) {
                g_menu_title.stop = true;
                if (g_menu_title.worker.joinable()) g_menu_title.worker.join();
                g_menu_music.stop();
                close_lobby();
#if STV_HAS_EOS
                g_epic.finish();
#endif
                destroy_show_canvas();
                if (timer) CloseHandle(timer);
                g_compositor.shutdown();
                return int(msg.wParam);
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        service_window_focus();
        poll_pad_controls();
        service_lobby();
        service_census();
        service_leaderboard();
        const bool frontend_reset = service_frontend_requests();
        QueryPerformanceCounter(&now);
        if (frontend_reset || previous_net_mode != g_net.on) {
            audio = g_audio.ok();
            simulation_clock.reset(u64(now.QuadPart));
            ++clock_rebases;
            clock_paused = output_was_paused = false;
            previous_net_mode = g_net.on;
            // An explicit offline restart begins a new power-on; online starts stay paced.
            if (frontend_reset && (!g_host_solo || g_host_booting) && !g_net.on && !g_started) { boot_skip = boot_skip_allowed; boot_skip_frames = 0; intro_title_frames = 0; }
            else boot_skip = false;
            if (!boot_skip) g_host_booting = false;
        }
        if (g_machine_resets != seen_resets) {
            // A profile switch in the main menu restarts the machine outside the
            // frontend request path: the next power-on boot starts over.
            seen_resets = g_machine_resets;
            if (!frontend_reset && !g_started && !g_net.on) {
                boot_skip = boot_skip_allowed; boot_skip_frames = 0; intro_title_frames = 0; boot_pending_present = false;
            }
        }
        (void)g_audio.service(GetTickCount64());
        audio_status();
        if (audio) { (void)g_audio.queued(); audio_status(); }
        observe_audio_output();
        QueryPerformanceCounter(&now); // a device reopen may take time; keep the existing deadline
        if (smoke_frames && double(now.QuadPart - start_time.QuadPart) / double(freq.QuadPart) >
                            30.0 + double(smoke_frames) / 50.0) {
            finish_report(true);
            continue;
        }
        const bool want_menu_music =
            (g_mode_menu || g_title_submenu) && !g_net.on && !g_m.stop && g_snd.fault.empty() && !smoke_frames && !scripted_run();
        if (!want_menu_music) {
            menu_music_failed = false;
            if (g_menu_music.running()) {
                g_menu_music.stop();
                if (audio) { (void)g_audio.discard_pending(); audio_status(); }
            }
        }
        if (g_net.on) {
            // The protocol ticks at exactly the arcade rate even while a shared
            // pause holds simulation. Extra presents never call advance/pump.
            if (clock_paused) { simulation_clock.reset(u64(now.QuadPart)); clock_paused = false; ++clock_rebases; }
            bool paused = g_paused || g_menu || g_net.session->paused_by_peer();
            sync_audio_pause(paused, output_was_paused);
            audio_status();
            bool ran = false;
            int budget = 4;
            // The DMA reads the character art while simulating, as offline (run_one_frame).
            if (g_net.mr) apply_characters(*g_net.mr);
            while (budget-- > 0 && simulation_clock.due(u64(now.QuadPart)) && !g_net.ended) {
                net_tick(audio, output_was_paused);
                simulation_clock.consume();
                ran = true;
                QueryPerformanceCounter(&now);
            }
#if STV_HAS_EOS
            if (ran && g_epic_room) g_epic.flush();   // inputs leave now, not on the next loop
#endif
            // The peer's pause state may have changed in any owed tick. Use
            // that current state for output and waiting, not the batch's entry.
            paused = g_paused || g_menu || g_net.session->paused_by_peer();
            sync_audio_pause(paused, output_was_paused);
            audio_status();
            if (audio && !paused) { g_audio.pump(); audio_status(); }
            observe_audio_output();
            if (ran && g_net.mr) { apply_characters(*g_net.mr); present_frame(*g_net.mr); }
            QueryPerformanceCounter(&now);
            if (!g_net.ended && !simulation_clock.due(u64(now.QuadPart))) {
                g_camera_phase = paused ? 1.0f : float(std::clamp(1.0 - simulation_clock.remaining_seconds(u64(now.QuadPart)) / simulation_clock.kSeconds, 0.0, 1.0));
                const bool presented = present_current_frame();
                if (!presented || paused) {
                    const HANDLE ready = presentation_wait_event();
                    const double remaining = simulation_clock.remaining_seconds(u64(now.QuadPart));
                    wait_seconds(timer, ready && !g_settings.sync_presentation() ? remaining
                                     : std::min(g_settings.sync_presentation()?0.008:0.001, remaining), ready);
                }
            }
            continue;
        }
        if (g_big_replay.active() && !g_paused && !g_menu && !g_m.stop && g_snd.fault.empty()) {
            // Room-clear replay: the game holds (like a pause, so the clock and
            // audio rebase on resume) and the window plays on host time.
            clock_paused = output_was_paused = true;
            big_replay_tick(audio);
            if (audio) audio_status();
            static u64 last_paint = 0;
            const double hz = display_refresh_hz(g_wnd);
            const u64 period = std::max<u64>(1, u64(double(freq.QuadPart) / hz));
            QueryPerformanceCounter(&now);
            if (u64(now.QuadPart) - last_paint >= period - period / 16) {
                last_paint = u64(now.QuadPart);
                InvalidateRect(g_wnd, nullptr, FALSE);
                UpdateWindow(g_wnd);
            }
            QueryPerformanceCounter(&now);
            const u64 since = u64(now.QuadPart) - last_paint;
            wait_seconds(timer, since >= period ? 0.0 : std::min(0.004, double(period - since) / double(freq.QuadPart)));
            continue;
        }
        if (g_paused || g_menu || g_m.stop || !g_snd.fault.empty()) {
            // Explicit pause stops wall-clock accumulation. A CPU/render stall
            // does not enter this path and its owed simulation steps are kept.
            clock_paused = output_was_paused = true;
            g_display_fps = g_simulation_hz = 0;
            if (want_menu_music && audio) {
                if (!g_menu_music.running() && !menu_music_failed) {
                    if (g_menu_music.start(g_m.snd_u4, g_m.snd_u19, g_m.snd_u20, g_audio.rate())) {
                        (void)g_audio.discard_pending();
                        audio_status();
                        QueryPerformanceCounter(&now);
                        menu_music_last_qpc = u64(now.QuadPart);
                    } else {
                        menu_music_failed = true;
                    }
                }
                if (g_menu_music.running()) {
                    const u64 elapsed = u64(now.QuadPart) - menu_music_last_qpc;
                    menu_music_last_qpc = u64(now.QuadPart);
                    const u64 clamped = std::min(elapsed, std::max<u64>(1, u64(freq.QuadPart) / 20));
                    const int64_t delta_as = static_cast<int64_t>(
                        (double(clamped) / double(freq.QuadPart)) * double(stv::snd::Atto::kPerSec));
                    g_menu_music.render(delta_as, menu_music_pcm);
                    if (g_menu_sfx.active()) g_menu_sfx.mix_mono(menu_music_pcm.data(), menu_music_pcm.size(), g_audio.rate() ? g_audio.rate() : 48000);
                    if (!menu_music_pcm.empty()) {
                        g_audio.push(menu_music_pcm.data(), menu_music_pcm.size());
                        g_audio.pump();
                        audio_status();
                    }
                }
            } else if (g_menu_music.running()) {
                menu_music_last_qpc = u64(now.QuadPart);
            }
            // Menu sounds in a silent pause (in-game options, no menu tune).
            static u64 sfx_last_qpc = 0;
            if (audio && g_menu_sfx.active() && !g_menu_music.running()) {
                if (!sfx_last_qpc) sfx_last_qpc = u64(now.QuadPart);
                const u64 elapsed = std::min<u64>(u64(now.QuadPart) - sfx_last_qpc, std::max<u64>(1, u64(freq.QuadPart) / 20));
                sfx_last_qpc = u64(now.QuadPart);
                const uint32_t rate = g_audio.rate() ? g_audio.rate() : 48000;
                const std::size_t frames = std::size_t(double(elapsed) / double(freq.QuadPart) * rate);
                if (frames) {
                    menu_sfx_pcm.assign(frames * 2, 0.0f);
                    g_menu_sfx.mix(menu_sfx_pcm.data(), frames, rate);
                    g_audio.push_stereo(menu_sfx_pcm.data(), frames);
                    g_audio.pump();
                    audio_status();
                }
            } else sfx_last_qpc = u64(now.QuadPart);
            // The unseen power-on boot is deterministic (controls released), so run
            // it behind the top-level main menu in small slices; Start then shows
            // the title immediately instead of waiting for the boot.
            if (boot_skip && boot_skip_allowed && g_mode_menu && !g_title_submenu && !g_net.on && !g_host_solo &&
                !g_connecting && !g_m.stop && g_snd.fault.empty()) {
                if (run_boot_frames(3, true)) { finish_boot(true); boot_pending_present = true; }
                QueryPerformanceCounter(&now);
            }
            // Animate the live main-menu booth at the display refresh rate (it is
            // time-based); the presenter sizes it from measured GPU time.
            const bool booth = (g_mode_menu || g_title_submenu) && g_resident_prepared && IsWindowVisible(g_wnd) && !IsIconic(g_wnd);
            double booth_wait = 0.008;
            if (booth) {
                static u64 last_scene = 0;
                const double hz = display_refresh_hz(g_wnd);
                const u64 period = u64(double(freq.QuadPart) / hz);
                g_resident_effects.set_menu_budget(float(std::clamp(550.0 / hz, 2.5, 6.0)));
                if (u64(now.QuadPart) - last_scene >= period - period / 16) {
                    last_scene = u64(now.QuadPart);
                    InvalidateRect(g_wnd, nullptr, FALSE);
                    UpdateWindow(g_wnd);
                }
                QueryPerformanceCounter(&now);
                const u64 since = u64(now.QuadPart) - last_scene;
                booth_wait = since >= period ? 0.0 : std::min(0.004, double(period - since) / double(freq.QuadPart));
            }
            wait_seconds(timer, booth ? booth_wait : ((g_mode_menu || g_title_submenu) && g_resident_prepared ? 0.004 : 0.008));
            continue;
        }
        if (clock_paused) {
            simulation_clock.reset(u64(now.QuadPart));
            ++clock_rebases;
            clock_paused = false;
        }
        if (output_was_paused) {
            if (audio) { (void)g_audio.discard_pending(); audio_status(); }
            output_was_paused = false;
        }
        if (boot_skip || boot_pending_present) {
            if (boot_skip) {
                if (!run_boot_frames(30, false)) continue;
                finish_boot(false);
            } else {
                log_startup_stage("first frame (pre-booted)");
                write_player_log("present path: " + g_resident_effects.present_path_json());
            }
            boot_pending_present = false;
            if (audio) { (void)g_audio.discard_pending(); audio_status(); }
            if (g_frame_done && !boot_last_unseen) present_frame(g_m);
            QueryPerformanceCounter(&now);
            simulation_clock.reset(u64(now.QuadPart));   // pacing starts at the first shown frame
            ++clock_rebases;
            output_was_paused = false;
        }
        // Offline only: an online peer must catch up to remain inside the rollback window.
        if (const u64 owed_since = simulation_clock.deadline();
            simulation_clock.drop_suspension(u64(now.QuadPart), u64(freq.QuadPart) * kSuspensionSeconds)) {
            const u64 late_ms = (u64(now.QuadPart) - owed_since) * 1000 / u64(freq.QuadPart);
            ++clock_rebases;
            ++clock_suspensions;
            frontend_event("clock_suspension_dropped", late_ms);
            if (audio) { (void)g_audio.discard_pending(); audio_status(); }
        }
        bool ran = false;
        int budget = 4; // responsiveness bound only; owed steps within kSuspensionSeconds are kept
        // A run-ahead prediction renders and presents the displayed frame, so the
        // live tick only needs the frame rows (snapshots/fallback) and the motion
        // history. The flag is cleared outside the loop so boot, menus and
        // network paths always render complete presentation rows.
        const bool live_skip_rows = g_settings.run_ahead != 0;
        bool live_rows_skipped = false;
        while (budget-- > 0 && simulation_clock.due(u64(now.QuadPart))) {
            simulation_max_late_ms = std::max(simulation_max_late_ms,
                1000.0 * double(u64(now.QuadPart) - simulation_clock.deadline()) / double(freq.QuadPart));
            LARGE_INTEGER sim_start{}, sim_end{};
            QueryPerformanceCounter(&sim_start);
            g_m.skip_presentation_pixels = live_skip_rows;
            live_rows_skipped |= live_skip_rows;
            if (g_host_solo || g_net.on) g_proof.taint();   // room play is not a plain local run
            if (g_host_solo) {
                const u32 p1 = local_player_input();
                g_vblank_p1 = p1; g_vblank_p2 = 0; g_vblank_inputs_pending = true;
                run_one_frame();
                g_vblank_inputs_pending = false;
                record_room_frame(p1,0);
            } else {
                sample_inputs();
                record_local_frame();
                run_one_frame();
            }
            g_m.skip_presentation_pixels = false;
            QueryPerformanceCounter(&sim_end);
            if (smoke_frames) g_time_sim.add(sim_start, sim_end, u64(freq.QuadPart));
            if (g_frame_done) { ++frames_run; ++g_simulation_steps; }
            if (g_frame_done && !g_host_solo) leaderboard_after_frame();
            samples_made += g_pcm.size();
            if (smoke_frames) {
                // Hash original board PCM before gain, drift matching, queuing
                // or device conversion. Different mixer rates must not compare.
                for (float sample : g_pcm) {
                    u32 bits{};
                    std::memcpy(&bits, &sample, sizeof(bits));
                    stv::host::ConfirmedAudioAudit::hash_word(raw_pcm_hash, bits, 4);
                }
            }
            deliver_audio(audio);
            if (audio) {
                g_audio.pump();
                audio_status();
            }
            g_pcm.clear();
            simulation_clock.consume();
            ran = true;
            if (++frames_since_save >= 55 * 60) { save_cmos(); frames_since_save = 0; }
            QueryPerformanceCounter(&now);
            if (g_m.stop || !g_snd.fault.empty() || (smoke_frames && frames_run >= smoke_frames)) break;
        }
        if (audio) { g_audio.pump(); audio_status(); }
        observe_audio_output();
        if (g_m.stop) {
            g_status = "Stopped: " + (g_m.faults.empty() ? std::string("fault") : g_m.faults.back().what);
            InvalidateRect(g_wnd, nullptr, FALSE);
        }
        if (ran) {
            LARGE_INTEGER scene_start{}, scene_end{};
            QueryPerformanceCounter(&scene_start);
            const Machine& shown = local_video_frame();
            // A failed prediction falls back to the live machine, whose
            // presentation rows were skipped this tick: show its frame rows.
            present_frame(shown, &shown != &g_m || !live_rows_skipped);
            QueryPerformanceCounter(&scene_end);
            if (smoke_frames) g_time_scene.add(scene_start, scene_end, u64(freq.QuadPart));
        }
        QueryPerformanceCounter(&now);
        if (!simulation_clock.due(u64(now.QuadPart)) || (smoke_frames && frames_run >= smoke_frames)) {
            g_camera_phase = float(std::clamp(1.0 - simulation_clock.remaining_seconds(u64(now.QuadPart)) / simulation_clock.kSeconds, 0.0, 1.0));
            LARGE_INTEGER paint_start{}, paint_end{};
            QueryPerformanceCounter(&paint_start);
            const bool presented = present_current_frame();
            QueryPerformanceCounter(&paint_end);
            if (smoke_frames && presented) g_time_present.add(paint_start, paint_end, u64(freq.QuadPart));
            if (smoke_frames && frames_run >= smoke_frames) { finish_report(); continue; }
            if (!presented) {
                const HANDLE ready = presentation_wait_event();
                const double remaining = simulation_clock.remaining_seconds(u64(now.QuadPart));
                wait_seconds(timer, ready && !g_settings.sync_presentation() ? remaining
                                 : std::min(g_settings.sync_presentation()?0.008:0.001, remaining), ready);
            }
        }
        // No unlocked presentation cap or simulation-rate nudge. Under load we
        // catch up owed game steps before another redraw. Optional VSync waits
        // on its worker; simulation/audio never wait for the compositor.
    }
}
