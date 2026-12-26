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
#include <share.h>
#include <commdlg.h>
#include <objbase.h>
#include <shellapi.h>
#include <xinput.h>
#include "stv/game/cosched.hpp"
#include "stv/gsp/ops.hpp"
#include "stv/gsp/scene.hpp"
#include "stv/gsp/turrets.hpp"
#include "stv/snd/board.hpp"
#include "stv/host/scale.hpp"
#include "stv/host/frame_clock.hpp"
#include "stv/host/present_clock.hpp"
#include "stv/host/vrr_pacer.hpp"
#include <timeapi.h>
#pragma comment(lib, "winmm.lib")
#include "stv/host/camera_motion.hpp"
#include "stv/host/audio_telemetry.hpp"
#include "stv/host/compositor_wait.hpp"
#include "stv/host/pad.hpp"
#include "stv/host/bonus_skip.hpp"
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
#include "stv/host/leaderboard_replay.hpp"
#include "stv/host/leaderboard_sprites.hpp"
#include "stv/host/run_kills.hpp"
#include "stv/host/operator_settings.hpp"
#include "stv/host/service_adjust.hpp"
#include "stv/host/variant_toast.hpp"
#include "stv/host/outfits.hpp"
#include "stv/host/characters.hpp"
#include "stv/host/character_select_win.hpp"
#include "stv/host/companions_select_win.hpp"
#include "stv/host/options_board_win.hpp"
#include "stv/host/room_splits.hpp"
#include "stv/host/update_check.hpp"
#include "stv/host/aim_crosshair.hpp"
#include "stv/host/pickup_chime.hpp"
#include "stv/host/kill_tick.hpp"
#include "stv/host/replay_audio.hpp"
#include "stv/host/achievements_browser_win.hpp"
#include "stv/host/compendium_win.hpp"
#include "stv/host/encyclopedia_win.hpp"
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
#include "stv/net/replay_run.hpp"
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
#include <condition_variable>
#include <mutex>
#include <thread>
#include <optional>
#include <string>
#include <vector>

using namespace stv::gsp;

namespace {
// Cached QueryPerformanceFrequency (constant for the lifetime of the OS boot).
u64 qpc_freq() {
    static const u64 f = [] { LARGE_INTEGER v{}; QueryPerformanceFrequency(&v); return u64(v.QuadPart); }();
    return f;
}
// Host wall clock in ms from QueryPerformanceCounter. GetTickCount64 advances in
// ~15.6 ms steps, which makes render-rate animation (toasts, pad polling) judder.
double host_ms() {
    static const double scale = 1000.0 / double(qpc_freq());
    LARGE_INTEGER n{}; QueryPerformanceCounter(&n);
    return double(n.QuadPart) * scale;
}

// Lightweight single-worker background I/O queue for non-critical disk writes
// (CMOS periodic saves, outfit sprite cache, and SmashTV.log) so disk flushes
// never stall the main game/render loop.
struct BackgroundIo {
    enum class Kind { Cmos, Binary, Log };
    struct Task {
        Kind kind;
        std::wstring path;
        std::wstring dir;
        std::vector<u8> bytes;
        std::string line;
    };
    std::mutex mu;
    std::condition_variable cv;
    std::condition_variable done_cv;
    std::deque<Task> queue;
    std::thread worker;
    bool stopping = false;
    bool busy = false;
    std::atomic<bool> cmos_failed{false};   // a queued CMOS image did not reach the disk
    std::wstring created_log_dir;

    ~BackgroundIo() { stop(); }

    void ensure_started_locked() {
        if (!worker.joinable() && !stopping) {
            worker = std::thread([this] { run(); });
        }
    }

    void enqueue_cmos(std::wstring path, const u16* data, std::size_t count) {
        std::vector<u8> bytes(count * sizeof(u16));
        if (count) std::memcpy(bytes.data(), data, bytes.size());
        std::lock_guard lock(mu);
        if (stopping) return;
        for (auto it = queue.rbegin(); it != queue.rend(); ++it) {
            if (it->kind == Kind::Cmos && it->path == path) {
                it->bytes = std::move(bytes);
                return;
            }
        }
        queue.push_back({Kind::Cmos, std::move(path), {}, std::move(bytes), {}});
        ensure_started_locked();
        cv.notify_one();
    }

    void enqueue_binary(std::wstring path, std::vector<u8> bytes) {
        std::lock_guard lock(mu);
        if (stopping) return;
        for (auto it = queue.rbegin(); it != queue.rend(); ++it) {
            if (it->kind == Kind::Binary && it->path == path) {
                it->bytes = std::move(bytes);
                return;
            }
        }
        queue.push_back({Kind::Binary, std::move(path), {}, std::move(bytes), {}});
        ensure_started_locked();
        cv.notify_one();
    }

    void enqueue_log(std::wstring dir, std::wstring path, std::string line) {
        std::lock_guard lock(mu);
        if (stopping) return;
        queue.push_back({Kind::Log, std::move(path), std::move(dir), {}, std::move(line)});
        ensure_started_locked();
        cv.notify_one();
    }

    void flush() {
        std::unique_lock lock(mu);
        done_cv.wait(lock, [&] { return queue.empty() && !busy; });
    }

    void stop() {
        {
            std::lock_guard lock(mu);
            stopping = true;
        }
        cv.notify_all();
        if (worker.joinable()) worker.join();
    }

    void run() {
        for (;;) {
            Task task;
            {
                std::unique_lock lock(mu);
                cv.wait(lock, [&] { return stopping || !queue.empty(); });
                if (queue.empty()) {
                    busy = false;
                    done_cv.notify_all();
                    return;
                }
                task = std::move(queue.front());
                queue.pop_front();
                busy = true;
            }
            if (task.kind == Kind::Cmos) {
                const std::wstring tmp = task.path + L".tmp";
                FILE* f = nullptr;
                if (_wfopen_s(&f, tmp.c_str(), L"wb") == 0 && f) {
                    bool ok = std::fwrite(task.bytes.data(), 1, task.bytes.size(), f) == task.bytes.size();
                    ok = std::fclose(f) == 0 && ok;
                    if (ok) ok = MoveFileExW(tmp.c_str(), task.path.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
                    if (!ok) { DeleteFileW(tmp.c_str()); cmos_failed = true; }
                } else cmos_failed = true;
            } else if (task.kind == Kind::Binary) {
                FILE* f = nullptr;
                if (_wfopen_s(&f, task.path.c_str(), L"wb") == 0 && f) {
                    (void)std::fwrite(task.bytes.data(), 1, task.bytes.size(), f);
                    std::fclose(f);
                }
            } else if (task.kind == Kind::Log) {
                if (created_log_dir != task.dir) {
                    std::error_code ec;
                    std::filesystem::create_directories(task.dir, ec);
                    if (ec) {
                        std::lock_guard lock(mu);
                        busy = false;
                        if (queue.empty()) done_cv.notify_all();
                        continue;
                    }
                    created_log_dir = task.dir;
                }
                FILE* f = nullptr;
                if (_wfopen_s(&f, task.path.c_str(), L"a") == 0 && f) {
                    (void)std::fwrite(task.line.data(), 1, task.line.size(), f);
                    std::fclose(f);
                }
            }
            {
                std::lock_guard lock(mu);
                busy = false;
                if (queue.empty()) done_cv.notify_all();
            }
        }
    }
} g_bg_io;

u64 cmos_hash(const std::vector<u16>& cmos) {
    u64 h = 14695981039346656037ull;
    for (u16 w : cmos) {
        h ^= u64(w & 0xffu);
        h *= 1099511628211ull;
        h ^= u64(w >> 8);
        h *= 1099511628211ull;
    }
    return h;
}
std::wstring g_last_saved_cmos_path;
u64 g_last_saved_cmos_hash = 0;
std::size_t g_last_saved_cmos_size = 0;
bool g_last_saved_cmos_valid = false;
int g_menu_frames_rendered = 0;
bool g_menu_feed_lost = false;   // the graphics device was rebuilt: upload the menu monitors' images again
constexpr int VIS_W = VIS_MAXX - VIS_MINX + 1;   // 410
constexpr int VIS_H = VIS_MAXY - VIS_MINY + 1;   // 256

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
    // Smoke report: presents that arrived later than one display refresh while
    // display-locked (seconds since the first present, gap, game ticks between).
    struct Late { float seconds, ms; u32 ticks; };
    std::vector<Late> late;
    double late_threshold_ms{};
    u64 first{}, last_steps{};
    RECT destination{};
    int client_width{}, client_height{};
    void record() {
        LARGE_INTEGER stamp{};
        QueryPerformanceCounter(&stamp);
        if (!frequency) frequency = qpc_freq();
        const auto now = u64(stamp.QuadPart);
        ++count;
        if (last) {
            const double ms = 1000.0 * double(now - last) / double(frequency);
            ++histogram[std::min<std::size_t>(std::size_t(ms), histogram.size() - 1)];
            maximum_ms = std::max(maximum_ms, ms);
            if (late_threshold_ms > 0.0 && ms > late_threshold_ms && late.size() < 128)
                late.push_back({float(double(now - first) / double(frequency)), float(ms), u32(g_simulation_steps - last_steps)});
        } else {
            first = now;
        }
        last_steps = g_simulation_steps;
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
// Smoke report: how evenly the shown game time advances from one present to
// the next. A perfectly paced display adds exactly one refresh period of game
// motion per shown frame; a held or uneven step is what reads as judder.
struct MotionStats {
    std::array<u64, 17> histogram{};   // |step - whole periods| in 0.25 ms bins
    double last{-1.0}, maximum_ms{};
    u64 steps{}, double_steps{}, tick_first{};
    void add(double shown_seconds, double period_seconds) {
        const double step = shown_seconds - last;
        if (last >= 0.0 && period_seconds > 0.0 && step >= 0.0 && step < 0.1) {
            const double n = std::max(1.0, std::round(step / period_seconds));
            const double ms = std::abs(step - n * period_seconds) * 1000.0;
            ++histogram[std::min<std::size_t>(std::size_t(ms * 4.0), histogram.size() - 1)];
            maximum_ms = std::max(maximum_ms, ms);
            ++steps;
            if (n > 1.0) ++double_steps;
        }
        last = shown_seconds;
    }
} g_motion;
double g_shown_seconds = 0.0, g_shown_period = 0.0;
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
StageTiming g_time_sim, g_time_scene, g_time_present, g_time_core, g_time_ymsync, g_time_mix, g_time_prep;
std::filesystem::path g_rom_path;
bool g_restart_requested = false, g_disconnect_requested = false;
bool g_connecting = false, g_cancel_connect = false, g_start_connect = false;
enum class ConfirmAction { None, Restart, MainMenu, Disconnect, Quit, Unranked };
ConfirmAction g_confirm = ConfirmAction::None;
bool g_confirm_yes = false;
// PLAY setup, one step at a time. Widescreen: difficulty, contestants, "bring AI companions?",
// then the companion page. Classic 4:3: contestants only (retail difficulty, no companions).
enum class SetupStep { None, Difficulty, Character, AskCompanions, Companions };
SetupStep g_setup = SetupStep::None;
int g_setup_choice = 0;        // the highlighted plate of the Difficulty / AskCompanions step
std::uint8_t g_difficulty = 0; // Widescreen difficulty of the local game (stv/gsp/difficulty.hpp); a room plays its host's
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
stv::host::EnemyEncyclopedia g_ency;          // main menu file on every enemy and boss
stv::host::CharacterSelect g_char_select;      // PLAY setup (and the pause menu): contestant and style per player
stv::host::CompanionsSelect g_companions_select; // PLAY setup: up to 4 Widescreen AI bodyguards, picked by player 1
stv::gsp::CompanionRunWatch g_companion_run;   // this game's difficulty and AI companions: the tag its leaderboard score carries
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
stv::host::BonusSkipRouter g_bonus_skip;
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
bool g_service_changed = false;
bool g_variants_disabled_run = false;
std::array<std::uint32_t, stv::host::kAdjustmentCount> g_boot_adjustments{};
bool g_boot_adjustments_valid = false;
void leaderboard_after_frame();
// Enemies killed per player this game (leaderboard rows) and the global leaderboard replay
// being played (leaderboard_replay.hpp). While a replay owns the machine nothing is recorded,
// saved, submitted or unlocked.
stv::host::RunKills g_run_kills;
std::array<std::uint32_t, 2> g_prev_run_kills{};
bool g_char_kills_dirty = false;
stv::host::ReplayPlayback g_lbr;
stv::host::LeaderboardSprites g_lb_sprites;
std::vector<stv::net::PlayerInput> g_script1, g_script2;   // STV_HOST_INPUTS scenario (frames from power-on)
struct RoomInputs { stv::net::PlayerInput p1, p2; u16 frames; std::optional<u16> local_switches; };
u32 g_room_frames = 0;
std::vector<RoomInputs> g_room_history;
void record_room_frame(stv::net::PlayerInput p1, stv::net::PlayerInput p2, std::optional<u16> local_switches = {}) {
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
    // Players 3/4 are not in the 1-2 player replay proof: a run they joined is not ranked.
    if (g_m.xplayers.any_joined && g_proof.valid()) g_proof.taint();
    if (!g_record_local && !g_proof.valid()) return;
    const u16 controls = ~g_m.ports[0], switches = ~g_m.ports[1];
    const u32 p1 = (u32(g_m.move_inputs[0]) << 16) | g_m.aim_inputs[0] | (controls & 255) |
        ((switches & 1) ? 0x100 : 0) | ((switches & 4) ? 0x200 : 0);
    const u32 p2 = (u32(g_m.move_inputs[1]) << 16) | g_m.aim_inputs[1] | (controls >> 8) |
        ((switches & 2) ? 0x100 : 0) | ((switches & 32) ? 0x200 : 0);
    if (g_script1.empty()) g_proof.add(p1,p2,g_m.ports[1]);   // scripted runs record at the vblank instead
    if (g_record_local)
        record_room_frame(stv::net::make_input(p1, g_m.xplayers.p[0].input),
                          stv::net::make_input(p2, g_m.xplayers.p[1].input), g_m.ports[1]);
}

std::string g_room_guest;   // the hosted room's guest names, ";"-terminated, for join/leave notices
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
        g_bonus_skip.suppress_until_release();
        previous_menu = g_menu;
        frontend_event(g_menu ? "menu_open" : "menu_closed");
    }
    if (g_menu && !g_pc_menu.is_open()) g_pc_menu.open(g_started);
    if (!g_menu && g_pc_menu.is_open()) g_pc_menu.close();
    g_pad_router.set_overlay(g_menu || g_connecting || g_lbr.active());
}

// 8-way stick with a dead zone; returns bits up/down/left/right.
u16 stick_bits(SHORT x, SHORT y) {
    return stv::host::stick_bits(x, y, g_deadzone);
}

u16 arcade_contacts(u16 bits) {
    return stv::host::arcade_contacts(bits);
}

// XInput user index with hotplug: an absent index is polled again on a
// staggered cadence (60, 68, 76, 84 polls) so 4 empty slots never fire in
// lockstep on the same frame while slots 0/1 still reconnect within 61/69 polls.
bool pad_state(DWORD slot, XINPUT_STATE& s) {
    static int retry[XUSER_MAX_COUNT] = {};
    static bool connected[XUSER_MAX_COUNT] = {};
    if (!g_xinput || slot >= XUSER_MAX_COUNT) return false;
    if (!connected[slot] && retry[slot] > 0) { --retry[slot]; return false; }
    const bool ok = g_xinput(slot, &s) == ERROR_SUCCESS;
    connected[slot] = ok;
    if (!ok) retry[slot] = 60 + 8 * int(slot);
    return ok;
}

enum class StartContext { Other, Attract, Continue };
StartContext start_context(int player);
struct BonusScreenContext { bool active = false; bool online = false; bool host = false; u16 status = 0; };
BonusScreenContext bonus_screen_context();
void trigger_bonus_skip_sfx();

// Keyboard and pads as Y-unit IN0/IN1 bits (active high).
void read_controls(u16& in0, u16& in1, std::array<u32,2>* angles=nullptr) {
    in0 = 0, in1 = 0;
    if (g_menu || g_paused) { g_bonus_skip.clear_pending_keys(); return; }
    const bool fg = GetForegroundWindow() == g_wnd;
    if (g_keyboard_blocked && fg) {
        bool held = (GetAsyncKeyState(VK_F2) & 0x8000) || (GetAsyncKeyState('9') & 0x8000);
        for (int i = 0; i < ACTION_COUNT; ++i) held = held || (GetAsyncKeyState(g_keys[i]) & 0x8000);
        if (!held) g_keyboard_blocked = false;
    }
    auto key_down = [&](int vk) { return fg && !g_keyboard_blocked && (GetAsyncKeyState(vk) & 0x8000) != 0; };
    const BonusScreenContext bonus = bonus_screen_context();
    std::array<bool, 2> bonus_slot_held{false, false};
    for (int p = 0; p < 2; ++p) {
        u16 mv = 0, fr = 0;
        const int* k = &g_keys[p * 8];
        for (int b = 0; b < 4; ++b) {
            if (key_down(k[b])) mv |= u16(1 << b);
            if (key_down(k[4 + b])) fr |= u16(1 << b);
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
        // Host-only input policy. Opposed keys/bindings cancel in both Classic and Widescreen.
        // The translated game still owns credits and admission.
        mv = arcade_contacts(mv);
        fr = arcade_contacts(fr);
        const auto context = start_context(p);
        const bool start_key = key_down(g_keys[START1 + p]);
        const bool confirm = start_key || (s.connected && (s.buttons & stv::host::PadA));
        const bool attract_fire = context == StartContext::Attract && g_enhanced && fr != 0;
        const bool fresh_confirm = g_confirm_start.update(p, confirm || attract_fire, context != StartContext::Other);
        const bool mapped_start = start_key || g_pad_bindings.held(START1 + p, s);
        const int logical = (bonus.online && p == 0) ? (bonus.host ? 0 : 1) : p;
        const bool active_on_bonus = bonus.active && ((bonus.status & (1u << logical)) != 0) && (!bonus.online || p == 0);
        if (active_on_bonus) {
            bonus_slot_held[std::size_t(p)] = confirm || mapped_start;
        } else if (fresh_confirm || (context != StartContext::Continue && mapped_start)) {
            in1 |= p ? 0x0020 : 0x0004;
        }
        in0 |= u16((mv | (fr << 4)) << (p * 8));
    }
    const auto skip_res = g_bonus_skip.step(bonus.active, bonus.status, bonus.online, bonus.host,
                                            bonus_slot_held, key_down(VK_RETURN) || key_down(VK_SPACE));
    if (skip_res.in1_mask) in1 |= skip_res.in1_mask;
    if (skip_res.just_triggered) trigger_bonus_skip_sfx();
    if (key_down(g_keys[COIN1])) in1 |= 0x0001;
    if (key_down(g_keys[COIN2])) in1 |= 0x0002;
    if (key_down(VK_F2) || g_test_frames > 0) in1 |= 0x0010;   // test switch (operator menus)
    if (g_test_frames > 0) --g_test_frames;
    if (key_down('9')) in1 |= 0x0040;          // service credit
}

// Widescreen players 3/4: pads 3/4 (keyboard stays with players 1/2), as one
// stv::gsp::ExtraPlayer::input word. BACK drops a coin into the shared credits, START or A
// joins (carrying the player's character and style from the settings) or continues.
// Online, each PC's second player plays as P3 (host) or P4 (guest) on pad 2, else pad 3.
const stv::gsp::Machine& player_machine();   // the online machine, else g_m (defined after g_net)
u32 extra_player_input(int k, int pad_slot = -1) {
    if (!g_enhanced || g_menu || g_paused || g_lbr.active()) return 0;
    auto s = g_pad_router.game(pad_slot >= 0 ? pad_slot : 2 + k);
    if (pad_slot >= 0 && !s.connected) s = g_pad_router.game(2);
    if (!s.connected) return 0;
    const stv::gsp::Machine& m = player_machine();
    u32 mv = u32(s.move) | (s.buttons & 15u);   // left stick or d-pad
    const u32 fr = s.fire;
    u32 v = 0;
    if (s.motion) {
        const int dx = static_cast<std::int8_t>(s.motion & 255), dy = static_cast<std::int8_t>(s.motion >> 8);
        mv = u32((dx < 0 ? 4 : dx > 0 ? 8 : 0) | (dy < 0 ? 1 : dy > 0 ? 2 : 0));
        v |= u32(s.motion) << 16;
    }
    if (s.aim) v |= u32(s.aim) << 10;
    v |= u32(arcade_contacts(u16(mv))) | (u32(arcade_contacts(u16(fr))) << 4);
    if (s.buttons & stv::host::PadBack) v |= stv::gsp::kXpCoin;
    if (s.buttons & (stv::host::PadStart | stv::host::PadA)) v |= stv::gsp::kXpStart;
    if ((v & stv::gsp::kXpStart) && !m.xplayers.p[k].joined)
    {
        // Online the second local player is this PC's "player 2" pick in the character select.
        const std::size_t pick = pad_slot >= 0 ? 1u : std::size_t(2 + k);
        v = stv::gsp::xp_join_input(v, g_settings.character[pick], g_settings.outfit[pick]);
    }
    return v;
}

// STV_HOST_INPUTS=FILE replays a recorded scenario (lockstep input format) instead of
// the controls, frame by frame from power-on (soak and gameplay automation).

// Scripted inputs are applied inside the vblank callback, at the same point as the
// lockstep harness; the scheduler only stops at the end of its timeslice.
void apply_script(u64 frame) {
    const bool in = frame < g_script1.size();
    const stv::net::PlayerInput p1 = in ? g_script1[frame] : 0, p2 = in ? g_script2[frame] : 0;
    g_proof.add(stv::net::primary_input(p1), stv::net::primary_input(p2), std::nullopt);
    stv::net::apply_inputs(g_m, p1, p2);
}

void sample_inputs() {
    if (!g_script1.empty()) return;
    u16 in0, in1;
    std::array<u32,2> angles{};
    read_controls(in0, in1, &angles);
    if (g_enhanced) {
        const u32 p3 = extra_player_input(0), p4 = extra_player_input(1);
        if (p3 & stv::gsp::kXpCoin) in1 |= 0x0001;   // coins share the retail coin 1/2 slots
        if (p4 & stv::gsp::kXpCoin) in1 |= 0x0002;
        stv::gsp::extra_players_apply_input(g_m, p3, p4);
    }
    g_m.move_inputs = {u16(angles[0]>>16),u16(angles[1]>>16)};
    g_m.aim_inputs = g_enhanced ? std::array<u16,2>{u16(angles[0] | (in0 & 0xf0)), u16(angles[1] | ((in0 >> 8) & 0xf0))} : std::array<u16,2>{};
    g_m.ports[0] = u16(~in0);
    g_m.ports[1] = u16(~in1);
}

// Online co-op: this PC's player uses the player 1 controls (keys and pad 1).
stv::net::PlayerInput online_join_input(stv::net::PlayerInput input);
u32 online_extra_input();
stv::net::PlayerInput local_player_input() {
    u16 in0, in1;
    std::array<u32,2> angles{};
    read_controls(in0, in1, &angles);
    auto input = stv::net::PlayerInput(angles[0] | (in0 & 0xff) | (in1 & 0x1 ? 0x100 : 0) | (in1 & 0x4 ? 0x200 : 0));
    input = online_join_input(input);
    // This PC's second player: P3 on the host, P4 on the guest (stv::net::extra_input).
    input |= stv::net::PlayerInput(online_extra_input()) << 32;
    return input;
}

// Capture only a completed arcade image. Repeated host redraws reuse this
// immutable RGB snapshot; they never run a CPU, sample inputs, or produce sound.
stv::host::EnhanceEffects g_enhance_effects;
stv::host::EnemyRemainsTracker g_enemy_remains;
stv::host::PlayerCorpseTracker g_player_corpses;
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
    const int c = g_lbr.active() ? g_lbr.character(p) : g_settings.character[std::size_t(p & 1)];
    return stv::host::character::valid(c) ? c : 0;
}
int player_outfit(int p) {
    return g_lbr.active() ? g_lbr.outfit(p) : g_settings.outfit[std::size_t(p & 1)];
}
const std::vector<u32>& display_pens(const Machine& m) {
    namespace of = stv::host::outfit;
    namespace pc = stv::host::character;
    bool any = false;
    for (int p = 0; p < 2; ++p) any |= player_character(p) > 0 || of::valid(player_outfit(p));
    if (!any) return m.pens;
    static std::vector<u32> pens;
    pens = m.pens;
    for (int p = 0; p < 2; ++p) {
        const int bank = of::player_bank(m.ram, p), c = player_character(p);
        if (c > 0) pc::apply_palette(pens, bank, c, p);
        else of::apply(pens, bank, player_outfit(p));
    }
    return pens;
}
// Point the DMA at each player's character art (presentation only; see characters.hpp).
void apply_characters(Machine& m) {
    struct State {
        const Machine* target = nullptr;
        u64 resets = ~0ull, rev = ~0ull;
        std::array<int, 2> ch{-1, -1}, outfit{-1, -1}, bank{-2, -2};
    };
    static State last;
    const std::array<int, 2> ch{player_character(0), player_character(1)};
    const std::array<int, 2> outfit{player_outfit(0), player_outfit(1)};
    const std::array<int, 2> bank{
        ch[0] > 0 ? stv::host::outfit::player_bank(m.ram, 0) : -1,
        ch[1] > 0 ? stv::host::outfit::player_bank(m.ram, 1) : -1,
    };
    if (last.target == &m && last.resets == g_machine_resets && last.rev == m.static_revision &&
        last.ch == ch && last.outfit == outfit && last.bank == bank &&
        m.player_gfx_bank[0] == bank[0] && m.player_gfx_bank[1] == bank[1])
        return;
    for (int p = 0; p < 2; ++p) {
        const int c = ch[std::size_t(p)];
        m.player_gfx[std::size_t(p)] = c > 0 ? stv::host::character::gfx(m, c) : nullptr;
        m.player_gfx_bank[std::size_t(p)] = m.player_gfx[std::size_t(p)] ? bank[std::size_t(p)] : -1;
    }
    last = {&m, g_machine_resets, m.static_revision, ch, outfit, bank};
}

// Who decides the AI companion roster of a Widescreen machine:
//   Settings - local play (solo, 2P co-op, host-solo): the PLAY setup's roster, live.
//   Machine  - online rooms (the host's roster, agreed at the handshake or carried by the
//              drop-in snapshot) and leaderboard replays (the proof's roster events).
//   None     - Classic 4:3 never has companions.
enum class CompanionOwner { None, Settings, Machine };
CompanionOwner companion_owner();
void apply_difficulty(Machine& m);

// The roster picked in the PLAY setup as machine slot configuration.
void settings_roster(stv::gsp::CompanionSlotConfig (&cfg)[stv::gsp::kMaxCompanions]) {
    for (int i = 0; i < stv::gsp::kMaxCompanions; ++i) cfg[i] = {};
    for (int i = 0; i < stv::gsp::kMaxMenuCompanions; ++i) {
        const auto& src = g_settings.companions[std::size_t(i)];
        if (!src.enabled) continue;
        cfg[i].enabled = 1;
        cfg[i].char_id = u8(std::clamp(src.character, 0, stv::host::character::kCount - 1));
        cfg[i].outfit  = u8(std::clamp(src.outfit, 0, 15));
    }
}

// Host art (sprites, palettes) for the machine's own roster. Presentation only:
// the companions' game logic never reads it, so peers and the verifier agree without it.
void install_companion_assets(Machine& m) {
    struct Cached {
        u64 rev = ~0ull;
        int p0_char = -1;
        std::array<stv::gsp::CompanionSlotConfig, stv::gsp::kCompanionSlots> cfg{};
        std::array<std::shared_ptr<const std::vector<u8>>, stv::gsp::kCompanionSlots> gfx{};
        std::array<std::array<u32, 64>, stv::gsp::kCompanionSlots> pal{};
        bool valid = false;
    };
    static Cached cache;
    const bool empty = !m.enhanced || m.companions.empty();
    if (empty) {
        for (auto& g : m.companion_gfx) g.reset();
        return;
    }
    if (m.pens.size() < 4096 || m.prog.empty() || m.gfx.empty()) return;
    const auto& cfg = m.companions.config;
    const int p0_char = player_character(0);
    bool same_cfg = cache.valid && cache.rev == m.static_revision && cache.p0_char == p0_char;
    if (same_cfg) {
        for (int i = 0; i < stv::gsp::kCompanionSlots; ++i) {
            const auto& a = cfg[i];
            const auto& b = cache.cfg[std::size_t(i)];
            if (a.enabled != b.enabled || a.char_id != b.char_id || a.outfit != b.outfit) { same_cfg = false; break; }
        }
    }
    if (!same_cfg) {
        cache.rev = m.static_revision;
        cache.p0_char = p0_char;
        for (int i = 0; i < stv::gsp::kCompanionSlots; ++i) {   // the AI roster and players 3/4
            cache.cfg[std::size_t(i)] = cfg[i];
            if (!cfg[i].enabled) {
                cache.gfx[std::size_t(i)].reset();
                continue;
            }
            const int cid = std::clamp(int(cfg[i].char_id), 0, stv::host::character::kCount - 1);
            cache.gfx[std::size_t(i)] = cid > 0 ? stv::host::character::gfx(m, cid) : nullptr;
            // Use classic P1 colors unless P1 human or an earlier companion already wears the same skin.
            int pal_variant = (cid == 0) ? (i & 1) : 0;
            if (cid > 0) {
                if (p0_char == cid) pal_variant = 1;
                for (int j = 0; j < i; ++j)
                    if (cfg[j].enabled && int(cfg[j].char_id) == cid) pal_variant = 1;
            }
            cache.pal[std::size_t(i)] = stv::host::character::palette(m, pal_variant, cid, int(cfg[i].outfit));
        }
        cache.valid = true;
    }
    const std::size_t fx_base = std::size_t(stv::gsp::kCompanionFxBank) * 64u;
    if (m.pens[fx_base + 1] != 0x080A10u || m.pens[fx_base + 3] != 0xFFFFFFu)
        stv::gsp::companions_install_fx_palette(m);
    bool pens_changed = false;
    for (int i = 0; i < stv::gsp::kCompanionSlots; ++i) {
        if (!cfg[i].enabled) {
            m.companion_gfx[std::size_t(i)].reset();
            continue;
        }
        const auto& want_gfx = cache.gfx[std::size_t(i)];
        if (m.companion_gfx[std::size_t(i)] != want_gfx) m.companion_gfx[std::size_t(i)] = want_gfx;
        const std::size_t base = std::size_t(stv::gsp::companion_pal_bank(i)) * 64u;
        const auto& pal = cache.pal[std::size_t(i)];
        if (std::memcmp(&m.pens[base], pal.data(), 64u * sizeof(u32)) != 0) {
            std::memcpy(&m.pens[base], pal.data(), 64u * sizeof(u32));
            pens_changed = true;
        }
    }
    if (pens_changed) ++m.palette_epoch;
}

// Keep the machine's roster current for its owner, then its art.
void apply_companions(Machine& m) {
    const CompanionOwner owner = companion_owner();
    if (owner != CompanionOwner::Machine) {
        stv::gsp::CompanionSlotConfig cfg[stv::gsp::kMaxCompanions]{};
        if (owner == CompanionOwner::Settings) settings_roster(cfg);
        stv::gsp::companions_apply_roster(m, cfg);
    }
    install_companion_assets(m);
}

// Keep the latest clean picture of each player's sprite (their own palette's
// pixels only) for the outfit preview in the options menu.
void save_outfit_sprites();   // defined below
void capture_outfit_sprite(const Machine& m) {
    if (g_lbr.active()) return;
    if (g_outfit_sprite[0].valid && g_outfit_sprite[1].valid) return;
    namespace of = stv::host::outfit;
    // The clean presentation has the retail blob shadows removed; using the
    // shadowed frame left a black bar under the contestant's feet.
    const auto& src = !m.presentation_without_blobs.empty() ? m.presentation_without_blobs
                    : !m.presentation_frame.empty() ? m.presentation_frame : m.frame;
    const int cam_x = std::int16_t(m.ram[(0x01000280u - 0x01000000u) >> 4]), cam_y = std::int16_t(m.ram[(0x01000290u - 0x01000000u) >> 4]);
    for (int p = 0; p < 2; ++p) {
        if (g_outfit_sprite[std::size_t(p)].valid) continue;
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
    std::vector<u8> bytes;
    bytes.reserve(sizeof kOutfitSpriteMagic + 2 * (1 + g_outfit_sprite[0].idx.size()));
    const auto* mp = reinterpret_cast<const u8*>(&kOutfitSpriteMagic);
    bytes.insert(bytes.end(), mp, mp + sizeof kOutfitSpriteMagic);
    for (const auto& s : g_outfit_sprite) {
        bytes.push_back(s.valid ? 1 : 0);
        bytes.insert(bytes.end(), s.idx.begin(), s.idx.end());
    }
    g_bg_io.enqueue_binary(outfit_sprite_path().wstring(), std::move(bytes));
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
void build_software_frame(const Machine& m, const std::vector<u32>* cached_pens = nullptr) {
    g_frame_width = stv::gsp::scene_view_width(m);
    g_pixels.resize(std::size_t(g_frame_width) * VIS_H);
    // The CPU fallback has no ray-traced shadows to replace the retail blob
    // shadows, so it always shows the untouched arcade frame.
    const auto& frame = m.frame;
    const auto& pens = cached_pens ? *cached_pens : display_pens(m);
    for (int y = 0; y < VIS_H; ++y) {
        const u16* src = &frame[std::size_t(y + VIS_MINY) * m.vram_w + VIS_MINX];
        u32* dst = &g_pixels[std::size_t(y) * g_frame_width];
        for (int x = 0; x < g_frame_width; ++x) dst[x] = pens[src[x] & 0x0fff];
    }
    const auto start=std::size_t(VIS_MINY)*m.vram_w+VIS_MINX;
    const auto* coverage=m.presentation_frame.empty()?nullptr:m.presentation_frame.data()+start;
    stv::host::markers::draw_software(g_pixels.data(),g_frame_width,VIS_H,coverage,int(m.vram_w),
                                      g_enhance_effects.packet().playerFeet,g_settings.player_marker,g_settings.pixel_rim_intensity);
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

void capture_menu_title(std::filesystem::path) {
    // Copy the already-imported retail L8 program/gfx directly before enhanced
    // patches touch g_m.prog, avoiding a second ROM file read + CRC + swizzle.
    if (g_m.prog.empty() || g_m.gfx.empty()) return;
    std::vector<u16> prog = g_m.prog;
    std::vector<u8> gfx = g_m.gfx;
    g_menu_title.worker = std::thread([prog = std::move(prog), gfx = std::move(gfx)]() mutable {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
        auto m = std::make_unique<Machine>();
        m->prog = std::move(prog);
        m->gfx = std::move(gfx);
        m->static_data_replaced();
        m->reset();
        u32 pc = m->reset_vector();
        bool frame_done = false;
        m->on_vblank = [&] { frame_done = true; m->run_until_cycle = m->c.cyc; m->recompute_next_event(); };
        m->skip_pixels = true;
        for (unsigned frame = 0; frame < 4000 && !m->stop && !g_menu_title.stop; ++frame) {
            frame_done = false;
            m->run_until_cycle = ~0ull;
            m->recompute_next_event();
            while (!frame_done && !m->stop && !g_menu_title.stop) pc = stv::gsp::l8_run(*m, pc, m->c.cyc + 1000000);
            if (game_scene_state(*m) != 0x30 || scene_background(*m) != 0xffea56d0u) continue;
            if (m->skip_pixels) { m->skip_pixels = false; continue; }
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
        m->skip_pixels = false;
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
stv::host::PresentClock g_present_clock;        // display-locked interpolation time
stv::host::VrrPacer g_vrr_pacer;                // hardware VRR integer-multiple precision pacer & detector
bool g_present_pacing_enabled = false;
bool g_present_raw = false;                     // STV_PRESENT_RAW=1: measure the unlocked host-counter phase
bool g_deferred_present_ready = false;          // VRR pre-rendered & flushed, awaiting exact flip QPC
void render_frame(HWND wnd, bool from_wm_paint, bool defer_present = false);
bool finish_deferred_present(HWND wnd);
// The display slot being drawn: its interpolation time is sampled once and
// kept across a game tick that has to run first.
bool g_slot_pending = false;
u64 g_slot_time = 0, g_slot_sampled = 0;
// Offline, game ticks are scheduled by display slots (schedule_ticks_after_present):
// a tick the next picture must show runs right after this present, up to
// g_tick_lead early; a tick the next picture must not show waits for that
// present, until g_tick_hold at the latest.
u64 g_tick_lead = 0, g_tick_hold = 0;
bool claim_presentation_slot();
void schedule_ticks_after_present();
bool smooth_motion();

// Widescreen aim crosshair (docs/CROSSHAIR_SPEC.md): host presentation only,
// captured with the presented frame like g_frame_width.
stv::host::crosshair::Style g_crosshair_style = stv::host::crosshair::kDefaultStyle;
std::array<stv::host::crosshair::Tracker, 2> g_crosshair{};
std::array<stv::host::crosshair::Pivot, 2> g_crosshair_pivot{};   // torso of the presented game frame
std::array<std::array<float, 4>, 2> g_crosshair_motion{};         // torso presentation_motion {step_x,step_y,frames,age}
std::array<std::array<float, 4>, 2> g_crosshair_motion_ext{};     // torso presentation_motion_ext {err_x,err_y,order,flags}
u64 g_show_canvas_serial = 0;
static_assert(stv::host::ResidentEffects::kMotionTagCapacity == stv::gsp::Machine::motion_tag_count);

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
unsigned g_bonus_screen_age = 0;                  // frames spent in bonus results CTP (for skip prompt)
void trigger_bonus_skip_sfx() { g_menu_sfx.trigger(stv::host::MenuSound::Select); }
// Last main-menu input (kept for the idle clock users).
ULONGLONG g_menu_input_tick = 0;
// Idle fade disabled by user request (2026-12-03): the main menu always stays fully visible.
float menu_hud_alpha(ULONGLONG) { return 1.f; }
stv::host::KillTick g_kill_tick;                  // enemy-death tick (speaker copy only)
stv::host::PickupChime g_pickup_chime;            // item pickup jingle (speaker copy only)
stv::host::LeaderboardToastQueue g_lb_toasts;     // global leaderboard broadcast chyrons (after replay / round end)
stv::host::PickupChime g_lb_jingle;               // their fanfare (speaker copy only)
bool g_lb_live = false;                           // active arena round in progress
bool g_lb_room_over = true;                       // current room ended (cleared or exit open)
bool lb_toast_open() {
    const bool replay_busy = g_big_replay.active() || g_replay.playing() || g_replay.armed();
    return (!g_lb_live || g_lb_room_over) && !replay_busy;
}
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
    if (g_big_replay.active() && !g_replay_cued_play) {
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
    ++g_show_canvas_serial;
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

// The standing torso's animation origin is 54 pixels above the floor, as
// in Machine's sprite-depth calculation. Use the draw actually on the screen
// when available. RAM may already describe a later step or a different cel.
static stv::host::markers::Feet player_feet(const Machine& m, const stv::host::EffectScene& scene,
                                            bool use_presentation_rows) {
    stv::host::markers::Feet feet{};
    if (!m.enhanced || !scene.in_arena || game_scene_state(m)!=0x10) return feet;
    // The sort plane is just below the boots. Centre the open arc on the
    // soles and leave a small gap for the chevron and number tab.
    constexpr int markerY=54-3;
    for (int p=0;p<2;++p) {
        const auto pivot=stv::host::crosshair::torso_pivot(m.ram,p,scene.camera_x,scene.camera_y);
        if (!pivot.valid) continue;
        const u32 offset=pivot.torso-object_pool_base;
        if (offset>=object_slots*object_stride || offset%object_stride) continue;
        const auto slot=offset/object_stride;
        int x=0,y=0;
        unsigned tag=0;
        if (use_presentation_rows && slot<m.shown_draw.size() && m.shown_draw[slot] &&
            slot<m.drawn_history.size()) {
            for (const auto& draw:m.drawn_history[slot]) {
                if (!draw.valid || draw.frame!=m.shown_draw[slot] || (draw.depth>>16)!=159) continue;
                // The queue adds the camera to records marked 0x0800.
                // Undo that adjustment before projecting the torso anchor.
                const auto flags=m.ram[(pivot.torso+0xb0u-0x01000000u)>>4];
                const int worldX=(draw.x>>16)-((flags&0x0800)?draw.cx:0);
                const int worldY=(draw.y>>16)-((flags&0x0800)?draw.cy:0);
                x=worldX-draw.cx;
                y=worldY-draw.cy+markerY;
                tag=unsigned(slot+1);
                break;
            }
        }
        // Stationary characters can be on the static page with no motion tag.
        if (!tag) {
            const auto z=m.ram[(pivot.torso+0xa0u-0x01000000u)>>4];
            if ((z!=158 && z!=159) || !torso_anim_point(m,pivot.torso,x,y)) continue;
            x-=scene.camera_x;
            y+=markerY-scene.camera_y;
        }
        if (x>=0 && x<scene.width && y>=24 && y<VIS_H) feet[p]={x,y,tag,true,stv::host::outfit::player_bank(m.ram,p)};
    }
    // AI companions and players 3/4 are drawn where the camera in RAM puts them (companions_render), each from its own
    // palette bank. The rim follows drawn pixels, so a blinking or door-clipped body needs no case of its own.
    const auto cam=[&](u32 at){ return int(s16(m.ram[(at-0x01000000u)>>4])); };
    for (int i=0;i<kCompanionSlots;++i) {
        const auto& a=m.companions.actors[i];
        const auto phase=CompanionPhase(a.state);
        if (!m.companions.config[i].enabled || (phase!=CompanionPhase::Entering && phase!=CompanionPhase::Active &&
                                                phase!=CompanionPhase::RoomClearExit)) continue;
        const int x=int(a.wx_q8>>8)-cam(0x01000280u), y=int(a.wy_q8>>8)-cam(0x01000290u);
        if (x>=0 && x<scene.width && y>=24 && y<VIS_H)
            feet[std::size_t(2+i)]={x,y,use_presentation_rows ? unsigned(Machine::companion_tag_base+i) : 0u,true,
                                    int(companion_pal_bank(i))<<6};
    }
    return feet;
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

void update_show(const Machine& m, const stv::host::EffectScene& scene, const std::vector<u32>& pens, bool use_presentation_rows = true) {
    namespace sh = stv::host::show;
    namespace ch = stv::host::crosshair;
    static std::uint32_t replay_room = 0;
    static sh::Frame f;
    f.live = false;
    f.frame = m.frame_number; f.width = g_frame_width; f.height = VIS_H;
    f.player = {}; f.px = {}; f.py = {}; f.panel = {};
    f.chain_frame = {}; f.chain_kills = {}; f.chain_bonus = {};
    f.report_frame = 0; f.bonus_nodeath = {}; f.bonus_fast = {}; f.bonus_chain = {};
    f.par = 0; f.elapsed = 0; f.money = false; f.season = 0;
    f.companion_count = 0;
    f.kills.clear(); f.prizes.clear(); f.spawns.clear();
    sh::observe_ram(m.ram, f);
    {   // Leaderboard and achievement cards wait until the screen ends (and for
        // leaderboard chyrons, until any slo-mo instant replay has finished).
        static std::uint32_t ach_room = 0; static bool ach_live = false;
        const bool live = scene.in_arena && game_scene_state(m) == 0x10;
        if (live && (!ach_live || f.room != ach_room)) {
            g_ach_room_over = false; g_lb_room_over = false; ach_room = f.room;
            if (auto* card = g_ach_toasts.front()) card->age_ms = 0;   // an interrupted card replays in full
        }
        if (live && f.exit_open) { g_ach_room_over = true; g_lb_room_over = true; }
        ach_live = live;
        g_lb_live = live;
    }
    if (!show_canvas(g_frame_width, VIS_H)) return;
    sync_prompts();
    const bool had_show = g_show_canvas.any();
    g_show_canvas.begin();
    const bool on_bonus = m.enhanced && m.bonus_skip_enabled && stv::gsp::in_bonus_results_screen(m) &&
                          !g_lbr.active() && !g_menu && !g_connecting;
    if (on_bonus) { if (g_bonus_screen_age < 1000000u) ++g_bonus_screen_age; }
    else g_bonus_screen_age = 0;
    const sh::Options o = show_options();
    if (!m.enhanced) {
        g_show.reset(); g_replay.reset(); g_show_log.reset(); g_big_replay.reset();
        g_resident_effects.replay_record(false, 0);
        g_show_live = true;
        if (had_show || g_show_canvas.any()) ++g_show_canvas_serial;
        return;
    }
    f.live = scene.in_arena && game_scene_state(m) == 0x10;
    // During a scroll the RAM camera leads the displayed room by two frames.
    if (scene.in_arena && scene.roomIntro) {
        f.camera_x = scene.camera_x;
        f.camera_y = scene.camera_y;
    }
    for (int p = 0; p < 2; ++p) {
        const auto pivot = stable_pivot(m, p, f.camera_x, f.camera_y, g_show_anchor[std::size_t(p)]);
        f.player[p] = pivot.valid; f.px[p] = pivot.x; f.py[p] = pivot.y;
    }
    if (!m.companions.empty()) {
        const auto& cs = m.companions;
        for (int i = 0; i < stv::gsp::kCompanionSlots && f.companion_count < int(f.companions.size()); ++i) {
            if (!cs.config[i].enabled) continue;
            const auto& a = cs.actors[i];
            const auto ph = stv::gsp::CompanionPhase(a.state);
            if (ph != stv::gsp::CompanionPhase::Active && ph != stv::gsp::CompanionPhase::RoomClearExit) continue;
            const int sx = int(a.wx_q8 >> 8) - f.camera_x;
            const int sy = int(a.wy_q8 >> 8) - f.camera_y;
            if (sx < 16 || sx > f.width - 16 || sy < 36 || sy > f.height - 8) continue;
            const int cid = stv::host::character::valid(int(cs.config[i].char_id)) ? int(cs.config[i].char_id) : 0;
            // Players 3/4 wear their tag in their colour and never speak AI quips.
            const bool human = i >= stv::gsp::kExtraPlayerFirstSlot;
            f.companions[std::size_t(f.companion_count++)] = {
                sx, sy, stv::gsp::companion_slot_color(i), human ? (i == stv::gsp::kExtraPlayerFirstSlot ? "P3" : "P4") : stv::host::character::name(cid),
                cid, i, !human
            };
        }
    }
    // Score panels: leftmost belongs to P1, rightmost to P2.
    for (const auto& part : scene.hud) {
        if (!part.scorePanel || (scene.roomIntro && part.backdrop)) continue;   // two rooms' plates glide by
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
    if (cleared) { g_ach_room_over = true; g_lb_room_over = true; }   // last kill: round over (replay holds lb chyron until done)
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
    const bool replay_enabled = o.replay && !sh::replay_excluded_room(f.room);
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
    if (on_bonus) {
        sh::render_bonus_skip_prompt(g_show_canvas, g_frame_width, VIS_H, g_bonus_screen_age,
                                     stv::host::prompts::active(), g_settings.reduce_flashing);
    }
    if (!big && g_replay.playing()) {   // the monitor stays put while it is on screen
        if (mx_ < 0) { mx_ = (f.width - (g_replay.tw + 8)) / 2; my_ = f.height - (g_replay.th + 8) - 8; }   // bottom centre
        g_replay.render(g_show_canvas, mx_, my_, f.frame, g_settings.reduce_flashing);
    } else mx_ = -1;
    if (!big && replay_enabled && f.live && !g_replay.playing() && use_presentation_rows) {
        const int view = std::min(int(stv::gsp::scene_view_width(m)), g_frame_width);
        const auto& src = m.presentation_frame.empty() ? m.frame : m.presentation_frame;
        const std::size_t start = std::size_t(VIS_MINY) * m.vram_w + VIS_MINX;
        if (VIS_MINX + view <= int(m.vram_w) && start + std::size_t(VIS_H - 1) * m.vram_w + view <= src.size())
            g_replay.capture(f.frame, src.data() + start, int(m.vram_w), view, VIS_H, pens, g_show_canvas, &f);
    }
    g_show_last_frame = f;
    g_show_live = g_show_last_frame.live;
    if (had_show || g_show_canvas.any()) ++g_show_canvas_serial;
}

void update_crosshair(const Machine& m, const stv::host::EffectScene& scene) {
    namespace ch = stv::host::crosshair;
    static std::array<u64, 2> last_shot{};
    g_crosshair_pivot = {};
    g_crosshair_motion = {{{0.f, 0.f, 1.f, 0.f}, {0.f, 0.f, 1.f, 0.f}}};
    g_crosshair_motion_ext = {{{0.f, 0.f, 0.f, 0.f}, {0.f, 0.f, 0.f, 0.f}}};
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
                if (idx < m.presentation_motion_ext.size()) g_crosshair_motion_ext[p] = m.presentation_motion_ext[idx];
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

struct VariantFxMeta {
    std::uint8_t tier{1};
    stv::host::EffectElement element{stv::host::EffectElement::Default};
    std::uint32_t color{0};
    bool shotgun{false};
};

static std::vector<stv::host::PickupBurst> g_pending_pickup_bursts;

void clear_show_overlays() {
    g_show.reset();
    g_show_log.reset();
    g_replay.reset();
    g_big_replay.reset();
    g_variant_toasts.clear();
    g_pending_pickup_bursts.clear();
    if (g_show_canvas.any()) {
        g_show_canvas.begin();
        ++g_show_canvas_serial;
    }
}

static VariantFxMeta make_variant_fx(std::uint16_t id) {
    using EE = stv::host::EffectElement;
    VariantFxMeta out{};
    if (id == 0 || id >= std::uint16_t(stv::gsp::Variant::Count)) return out;
    const auto v = stv::gsp::Variant(id);
    const auto& info = stv::gsp::variant_info(v);
    const auto& rec = stv::gsp::variant_recipe(v);
    out.tier = rec.tier ? rec.tier : 1;
    out.color = info.tint;
    out.shotgun = (stv::gsp::VariantFamily(rec.family) == stv::gsp::VariantFamily::Shotgun);
    if (id >= stv::gsp::kFirstTurretVariant && id < stv::gsp::kFirstTurretVariant + stv::gsp::kTurretTypeCount) {
        const auto tvis = stv::gsp::turret_visual_info(std::uint8_t(id - stv::gsp::kFirstTurretVariant));
        if (tvis.accent_rgb) out.color = tvis.accent_rgb & 0xffffffu;
    }
    const char* name = info.name ? info.name : "";
    auto has = [&](const char* needle) { return std::strstr(name, needle) != nullptr; };
    const bool has_acid = has("ACID") || has("VENOM") || has("TOXIC") || has("BIO");
    // A stun is a gameplay result, shared by lightning, ice and heavy blasts.
    // Avoid matching ICE in DICE, RAIL in TRAIL and ORB in ORBIT.
    const bool has_cryo = has("FREEZ") || has("FROST") || has("CRYO") || has("CHILL");
    const bool has_elec = has("TESLA") || has("LIGHTNING") || has("ELECTRIC") || has("SHOCK") ||
                          has("CIRCUIT") || has("RAILGUN") || has("RAIL-SNIPER") || has("LASER") ||
                          has("SPARK") || has("STATIC") || has("VOLT") || has("ZAP") ||
                          (has("BEAM") && !has("SOLAR"));
    const bool has_fire = !has_acid && (rec.burn || rec.kill.patch || rec.impact.patch || rec.emit.patch || rec.muzzle.patch ||
                          has(" FIRE ") || has("FIRE-") || has("FIREW") || has("FIRECRACKER") || has("FIRESTORM") ||
                          has("FLAME") || has("NAPALM") || has("LAVA") || has("INFERNO") ||
                          has("MOLTEN") || has("SOLAR") || has("BURN") || has("DRAGON") || has("FURNACE") || has("KILN"));
    const bool has_gold = rec.gold || rec.kill.cash || rec.impact.cash || rec.emit.cash ||
                          has("CASH") || has("GOLD") || has("JACKPOT") || has("COIN") || has("PRIZE") || has("VAULT");
    if (has_acid) out.element = EE::Acid;
    else if (has_cryo) out.element = EE::Cryo;
    else if (has_elec) out.element = EE::Electric;
    else if (has_gold) out.element = EE::Gold;
    else if (has_fire) out.element = EE::Fire;
    else if (has("STUN") || has("TIDAL") || has("STEAM")) out.element = EE::Plasma;
    else if (out.shotgun || stv::gsp::VariantFamily(rec.family) == stv::gsp::VariantFamily::Lobber ||
             stv::gsp::VariantFamily(rec.family) == stv::gsp::VariantFamily::Rocket ||
             stv::gsp::VariantFamily(rec.family) == stv::gsp::VariantFamily::Smart ||
             rec.kill.blasts >= 2 || rec.impact.blasts >= 2 || rec.emit.blasts >= 2)
        out.element = EE::Heavy;
    else {
        // Vibrant cyan/blue/purple/magenta tints read as Plasma; crisp warm/white/metal tints as Kinetic.
        const unsigned r = (out.color >> 16) & 255u, g = (out.color >> 8) & 255u, b = out.color & 255u;
        out.element = (b >= 190u && (r < 200u || g < 160u)) ? EE::Plasma : EE::Kinetic;
    }
    return out;
}

static VariantFxMeta classify_variant_fx(std::uint16_t id) {
    // One immutable presentation profile per catalogue entry. Resolve the
    // recipe and turret palette once, even for volleys with many children.
    static const auto profiles=[]{
        std::array<VariantFxMeta,stv::gsp::kVariantCount> result{};
        for (std::uint16_t i=1; i<result.size(); ++i) result[i]=make_variant_fx(i);
        return result;
    }();
    return id<profiles.size()?profiles[id]:VariantFxMeta{};
}

static void observe_particle_anchors(stv::host::EffectScene& scene, const stv::gsp::VariantState& state) {
    using Kind=stv::host::ParticleCueKind;
    using Family=stv::gsp::VariantFamily;
    auto anchor=[&](Kind kind, u16 id, float x, float y, float radius, u8 owner=0) {
        if (!id || id>=stv::gsp::kVariantCount) return;
        auto fx=classify_variant_fx(id);
        scene.particleAnchors.push_back({kind,x,y,radius,0,fx.color,id,fx.tier,fx.element,owner});
    };
    for (const auto& icon:scene.icons) {
        const u32 d=icon.node-object_pool_base;
        if (d%object_stride || d/object_stride>=state.icon.size()) continue;
        const u16 id=state.icon[d/object_stride];
        if (id && (scene.frame+d/object_stride)%5==0)
            anchor(Kind::Offer,id,icon.x,icon.y,icon.radius+2.f,0);
    }
    for (unsigned p=0;p<state.player.size();++p) {
        const auto& pose=scene.players[p];
        if (!pose.visible || pose.dead) continue;
        const auto& v=state.player[p];
        const auto tick=scene.frame+p;
        const float y=pose.y-pose.height;
        auto ability=[&](u16 id) {
            if (!id) return;
            const auto family=stv::gsp::variant_family(stv::gsp::Variant(id));
            if (family==Family::Boots) anchor(Kind::Ability,id,pose.x,pose.y-1,0,u8(p));
            else if (tick%3==0) anchor(Kind::Ability,id,pose.x,y,0,u8(p));
        };
        if (v.shoe) ability(v.shoe);
        if (v.ring_timer) ability(v.ring);
        if (v.blade && tick%3==0) {
            for (size_t i=0;i<state.proc_var.size();++i) {
                if (state.proc_var[i]==v.blade && state.proc_owner[i]==p+1 &&
                    (state.proc_kind[i]==0 || state.proc_kind[i]==u8(stv::gsp::VariantChild::Thrown))) {
                    ability(v.blade);
                    break;
                }
            }
        }
        for (const auto& a:v.aura) {
            if (a.var && a.var!=v.shoe && a.var!=v.ring && a.var!=v.blade && a.timer)
                ability(a.var);
        }
        if (v.clone_timer && v.clone && !v.aura[size_t(stv::gsp::AuraSlot::Extra)].var)
            ability(u16(stv::gsp::Variant::Clone));
        if (v.grace) ability(v.rescue_var?v.rescue_var:u16(stv::gsp::Variant::LastStand));
        if (v.gold_timer && !v.aura[size_t(stv::gsp::AuraSlot::Smart)].var) ability(v.smart_var);
    }
}

static VariantFxMeta classify_companion_fx(std::uint16_t id) {
    using EE = stv::host::EffectElement;
    VariantFxMeta out{};
    if (id < stv::gsp::kCompanionWeaponTagBase) return out;
    const unsigned idx = unsigned(id - stv::gsp::kCompanionWeaponTagBase);
    if (idx >= stv::gsp::kCompanionCharacterCount) return out;
    const auto& w = stv::gsp::companion_weapon(int(idx));
    out.tier = 1;
    out.color = w.tint;
    out.shotgun = (w.kind == stv::gsp::CompanionWeaponKind::Shotgun);
    if (w.burn || w.kind == stv::gsp::CompanionWeaponKind::Flame) {
        out.element = EE::Fire;
    } else if (w.kind == stv::gsp::CompanionWeaponKind::Beam) {
        out.element = EE::Electric;
    } else if (w.kind == stv::gsp::CompanionWeaponKind::Rocket ||
               w.kind == stv::gsp::CompanionWeaponKind::Lobber ||
               w.kind == stv::gsp::CompanionWeaponKind::Pod || out.shotgun) {
        out.element = EE::Heavy;
    } else {
        const unsigned r = (out.color >> 16) & 255u, g = (out.color >> 8) & 255u, b = out.color & 255u;
        if (g >= 200u && r < 140u && b < 140u) out.element = EE::Acid;
        else if (r >= 220u && g >= 180u && b < 110u) out.element = EE::Gold;
        else if (b >= 190u && (r < 180u || g < 150u)) out.element = EE::Plasma;
        else out.element = EE::Kinetic;
    }
    return out;
}

void present_frame(const Machine& m, bool use_presentation_rows = true) {
    const int width = stv::gsp::scene_view_width(m);
    const bool wide = m.enhanced && width == VIS_W;
    const bool title = wide && game_scene_state(m)==0x30 && scene_background(m)==0xffea56d0u;
    g_frame_width = wide ? 547 : width;
    // Observe scene geometry and pan with the camera the shown picture was drawn
    // against; the RAM camera runs two video frames ahead of the beam, which
    // otherwise shifts floor decals, room AO and lighting 6 px ahead during pans.
    auto scene = stv::host::observe_effect_scene(m.ram, m.frame_number, g_frame_width, VIS_H,
                                                g_settings.enhance || g_settings.hardware_rt || g_settings.room_cinema,
                                                m.presentation_camera.valid,
                                                m.presentation_camera.x, m.presentation_camera.y);
    g_camera.observe(scene);
    // Tank turrets and wall gunners die with the arcade's human pieces. They are machines: their wreck
    // (EnemyRemains) sheds oil and steel, so these add no blood.
    std::erase_if(scene.objects, [&](const stv::host::EffectObject& o) {
        return (o.kind == stv::host::EffectKind::Blood || o.kind == stv::host::EffectKind::FleshBreak) && m.is_machine_gore(o.slot);
    });
    scene.playerFeet=player_feet(m,scene,use_presentation_rows);
    update_crosshair(m, scene);
    const auto& pens = display_pens(m);
    capture_outfit_sprite(m);
    update_show(m, scene, pens, use_presentation_rows);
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
    if (scene.in_arena && g_settings.enhance && g_settings.persistent_gore) {
        stv::host::PlayerCorpseArt art;
        art.gfx = m.gfx;
        for (std::size_t p = 0; p < 2; ++p) {
            if (m.player_gfx[p]) art.player_gfx[p] = *m.player_gfx[p];
            art.player_bank[p] = m.player_gfx_bank[p];
        }
        art.pens = pens;
        if (m.retail_shadow_pixels) art.shadow = *m.retail_shadow_pixels;
        g_player_corpses.observe(m.ram, scene.room, art);
    } else if (!scene.in_arena) {
        g_player_corpses = {};   // a new game may fall on the same spot again
    }
    scene.corpses=g_player_corpses.take(scene.room);
    scene.impacts=g_enemy_remains.take_impacts(scene.room);
    if (!scene.in_arena) {
        g_pending_pickup_bursts.clear();
    } else if (!g_pending_pickup_bursts.empty()) {
        scene.pickup_bursts = std::move(g_pending_pickup_bursts);
        g_pending_pickup_bursts.clear();
    }
    // Annotate live variant projectiles, floor patches/trails, explosions & impacts with their
    // exact elemental style, tier and RGB tint (presentation only, never touches game state).
    if (scene.in_arena && m.variants_active()) {
        constexpr u32 kProcPool = 0x01086790u, kProcStride = 0x5a0u;
        auto proc_slot_of = [&](u32 obj_addr) -> int {
            if (obj_addr < object_pool_base || obj_addr >= object_pool_base + object_slots * object_stride) return -1;
            const u32 off_w = (obj_addr + 0x160u - 0x01000000u) >> 4;
            if (off_w + 1u >= m.ram.size()) return -1;
            const u32 link = u32(m.ram[off_w]) | (u32(m.ram[off_w + 1u]) << 16);
            const u32 d = link - kProcPool;
            return (d < 240u * kProcStride && d % kProcStride == 0u) ? int(d / kProcStride) : -1;
        };
        auto active_player_var_for = [&](u16 weapon_oid) -> u16 {
            for (int p = 0; p < 2; ++p) {
                const auto& vp = m.variants.player[std::size_t(p)];
                if (weapon_oid == 0x4201u && vp.gun) return vp.gun;
                if (vp.weapon) return vp.weapon;
            }
            return 0;
        };
        for (auto& obj : scene.objects) {
            const int ps = proc_slot_of(obj.slot);
            u16 var_id = 0;
            u8 ck = 0;
            bool is_cmp = false;
            if (ps >= 0) {
                var_id = m.variants.proc_var[std::size_t(ps)];
                ck = m.variants.proc_kind[std::size_t(ps)];
                is_cmp = ((m.variants.proc_flags[std::size_t(ps)] & stv::gsp::kVarCompanionFlag) != 0) ||
                         (var_id >= stv::gsp::kCompanionWeaponTagBase);
            }
            if (is_cmp) {
                obj.companion = true;
                const auto meta = classify_companion_fx(var_id);
                obj.variant_tier = meta.tier;
                obj.element = meta.element;
                obj.child_kind = ck;
                obj.color = meta.color;
                obj.shotgun = meta.shotgun;
                continue;
            }
            if (!var_id && obj.kind == stv::host::EffectKind::Explosion) {
                // Attribute stock/smart-bomb explosions to active smart bomb or nearby active turret/player variant.
                for (int p = 0; p < 2 && !var_id; ++p) {
                    const auto& vp = m.variants.player[std::size_t(p)];
                    if (vp.bomb_var) var_id = vp.bomb_var;
                    else if (vp.gold_timer && vp.smart_var) var_id = vp.smart_var;
                }
                if (!var_id && !m.turrets.empty()) {
                    const float tlx = m.ram.size() > 0x29u ? float(s16(m.ram[0x28u])) : 0.0f;
                    const float tly = m.ram.size() > 0x29u ? float(s16(m.ram[0x29u])) : 0.0f;
                    for (const auto& t : m.turrets.turrets) {
                        if (!t.active) continue;
                        if (std::abs((float(t.wx) - tlx) - obj.x) < 42.f && std::abs((float(t.wy) - tly) - obj.y) < 42.f) {
                            var_id = t.variant; break;
                        }
                    }
                }
            }
            if (var_id >= 1u && var_id < u16(stv::gsp::Variant::Count)) {
                const auto meta = classify_variant_fx(var_id);
                obj.variant = var_id;
                obj.variant_tier = meta.tier;
                obj.element = meta.element;
                obj.child_kind = ck;
                obj.color = meta.color;
                obj.shotgun = meta.shotgun;
            }
        }
        for (auto& imp : scene.impacts) {
            const float ix = imp.x - float(scene.camera_x), iy = imp.y - float(scene.camera_y);
            u16 best_v = 0;
            const stv::host::EffectObject* best_cmp = nullptr;
            float best_d2 = 34.f * 34.f;
            for (const auto& obj : scene.objects) {
                if (obj.kind != stv::host::EffectKind::Projectile || (!obj.variant && !obj.companion)) continue;
                const float dx = obj.x - ix, dy = obj.y - iy;
                const float d2 = dx * dx + dy * dy;
                if (d2 < best_d2) {
                    best_d2 = d2;
                    best_v = obj.variant;
                    best_cmp = obj.companion ? &obj : nullptr;
                }
            }
            if (best_cmp) {
                imp.companion = true;
                imp.variant_tier = best_cmp->variant_tier;
                imp.element = best_cmp->element;
                imp.color = best_cmp->color;
            } else {
                if (!best_v) best_v = active_player_var_for(imp.weapon);
                if (best_v >= 1u && best_v < u16(stv::gsp::Variant::Count)) {
                    const auto meta = classify_variant_fx(best_v);
                    imp.variant = best_v;
                    imp.variant_tier = meta.tier;
                    imp.element = meta.element;
                    imp.color = meta.color;
                }
            }
        }
        scene.freeze_timer = m.variants.stun_timer;
        if (g_settings.enhance && g_settings.particle_budget && g_settings.particles && !g_settings.reduce_motion)
            observe_particle_anchors(scene,m.variants);
    }
    // Feed Widescreen deployable Turrets into HDR/DXR shadows, true-colored lighting, beam FX & blasts!
    if (scene.in_arena && m.enhanced && !m.turrets.empty()) {
        const auto& ts = m.turrets;
        const float tlx = m.ram.size() > 0x29u ? float(s16(m.ram[0x28u])) : 0.0f;
        const float tly = m.ram.size() > 0x29u ? float(s16(m.ram[0x29u])) : 0.0f;
        auto pen_rgb = [&](u8 bank_idx, u8 accent_slot) -> u32 {
            const std::size_t idx = std::size_t(stv::gsp::turret_pal_bank(bank_idx)) * 64u + 16u + std::size_t(accent_slot) * 6u + 4u;
            return (idx < m.pens.size() && m.pens[idx]) ? (m.pens[idx] & 0xffffffu) : 0x80e8ffu;
        };
        auto rgb_f = [](u32 hex, float& r, float& g, float& b) {
            r = float((hex >> 16) & 255u) / 255.f;
            g = float((hex >> 8) & 255u) / 255.f;
            b = float(hex & 255u) / 255.f;
        };
        for (int i = 0; i < stv::gsp::TurretState::kMaxTurrets; ++i) {
            const auto& t = ts.turrets[i];
            if (!t.active) continue;
            const auto tvis = stv::gsp::turret_visual_info(t.type);
            const float sx = float(t.wx) - tlx;
            const float sy = float(t.wy) - tly - float(t.deploy_tick / 2);
            if (sx > -24.0f && sx < float(g_frame_width) + 24.0f && sy > 16.0f && sy < float(VIS_H) + 24.0f) {
                if (g_settings.enhance && g_settings.particle_budget && g_settings.particles) {
                    using Kind=stv::host::ParticleCueKind;
                    const auto fx=classify_variant_fx(t.variant);
                    const float angle=t.angle_deg*.01745329252f;
                    const float dx=std::cos(angle),dy=std::sin(angle)*.84f;
                    const float reach=t.tier==4?13.f:10.f;
                    if (t.recoil==8)
                        scene.particleAnchors.push_back({Kind::Launch,sx+dx*reach,sy+dy*reach-2,dx,dy,fx.color,t.variant,t.tier,fx.element});
                    if (!t.deploy_tick && (t.anim_tick%8)==0)
                        scene.particleAnchors.push_back({Kind::Turret,sx,sy,dx,dy,fx.color,t.variant,t.tier,fx.element});
                }
                const float bank = float(stv::gsp::turret_pal_bank(tvis.pal_bank) * 64u);
                const float hw = (t.tier == 4) ? 13.0f : 10.5f;
                const float hh = (t.tier == 4) ? 12.0f : 10.0f;
                const float foot = sy + ((t.tier == 4) ? 9.0f : 7.5f);
                scene.casters.push_back({sx - hw, sy - hh, hw * 2.0f, foot - (sy - hh), foot, bank, 0.0f, 2.0f});
            }
        }
        for (int i = 0; i < stv::gsp::TurretState::kMaxBeams; ++i) {
            const auto& b = ts.beams[i];
            if (!b.active) continue;
            const u32 bcol = pen_rgb(b.bank, b.accent_slot);
            const auto bel = (b.kind == 2) ? stv::host::EffectElement::Fire : stv::host::EffectElement::Electric;
            const u8 btier = (b.width >= 3) ? 4 : 3;
            scene.turret_beams.push_back({float(b.x0), float(b.y0), float(b.x1), float(b.y1), b.kind, b.width, btier, bel, bcol});
        }
        // Deployment and retirement can outlive the actor. The FX packet
        // still carries its palette pair, including on the retirement frame.
        auto turret_id=[](const stv::gsp::TurretFx& f)->u16 {
            u16 match=0;
            for (u8 n=0;n<stv::gsp::kTurretTypeCount;++n) {
                const auto v=stv::gsp::turret_visual_info(n);
                if (v.pal_bank!=f.bank || v.accent_slot!=f.accent_slot) continue;
                if (match) return 0; // ambiguous palettes retain the observed tint only
                match=u16(stv::gsp::kFirstTurretVariant+n);
            }
            return match;
        };
        for (int i = 0; i < stv::gsp::TurretState::kMaxFx; ++i) {
            const auto& f = ts.fx[i];
            if (!f.active) continue;
            const u32 fcol = pen_rgb(f.bank, f.accent_slot);
            float lr, lg, lb;
            rgb_f(fcol, lr, lg, lb);
            if (f.kind == 2) {
                stv::host::EffectObject eo{};
                eo.slot = 0xF4000000u + u32(i);
                eo.kind = stv::host::EffectKind::Explosion;
                eo.x = float(f.x);
                eo.y = float(f.y);
                eo.w = 36.0f; eo.h = 36.0f;
                eo.variant = turret_id(f);
                const auto meta=classify_variant_fx(eo.variant);
                eo.variant_tier = eo.variant?meta.tier:3;
                eo.element = meta.element;
                eo.color = fcol;
                scene.objects.push_back(eo);
                eo.slot = 0xF4100000u + u32(i);
                eo.kind = stv::host::EffectKind::MetalBreak;
                scene.objects.push_back(eo);
            } else if (f.kind == 0) {
                // Brief deploy spark ring on frame 0 (no dynamic light on turret placement).
                if (f.tick == 0) {
                    const auto del = (lg > lr * 1.25f && lg > lb * 1.25f) ? stv::host::EffectElement::Acid :
                                     (lb > lr * 1.2f) ? stv::host::EffectElement::Electric : stv::host::EffectElement::Gold;
                    scene.pickup_bursts.push_back({float(f.x), float(f.y), 1, del, fcol, false, turret_id(f)});
                }
            }
        }
    }
    // Feed Widescreen local AI Companions into HDR/DXR shadows, muzzle lighting & gore FX!
    if (scene.in_arena && m.enhanced && !m.companions.empty()) {
        const auto& cs = m.companions;
        const float clx = m.ram.size() > 0x29u ? float(s16(m.ram[0x28u])) : 0.0f;
        const float cly = m.ram.size() > 0x29u ? float(s16(m.ram[0x29u])) : 0.0f;
        for (int i = 0; i < stv::gsp::kCompanionSlots; ++i) {
            if (!cs.config[i].enabled) continue;
            const auto& a = cs.actors[i];
            const auto ph = stv::gsp::CompanionPhase(a.state);
            if (ph != stv::gsp::CompanionPhase::Entering && ph != stv::gsp::CompanionPhase::Active &&
                ph != stv::gsp::CompanionPhase::Dying && ph != stv::gsp::CompanionPhase::RoomClearExit)
                continue;
            const float sx = float(a.wx_q8 >> 8) - clx;
            const float sy = float(a.wy_q8 >> 8) - cly;
            // Only cast floor shadows while boots stand on the visible arena floor (never onto wall headers/lintels).
            if (ph != stv::gsp::CompanionPhase::Dying &&
                sx > 40.0f && sx < float(g_frame_width) - 40.0f && sy > 46.0f && sy < 220.0f) {
                const float bank = float(stv::gsp::companion_pal_bank(i) * 64);
                scene.casters.push_back({sx - 10.0f, sy - 38.0f, 20.0f, 38.0f, sy, bank, 0.0f, 1.0f});
            }
            if (a.muzzle_flash > 0) {
                const auto& wspec = stv::gsp::companion_weapon(cs.config[i].char_id);
                const bool heavy_fx = wspec.kind == stv::gsp::CompanionWeaponKind::Shotgun ||
                                      wspec.kind == stv::gsp::CompanionWeaponKind::Rocket ||
                                      wspec.kind == stv::gsp::CompanionWeaponKind::Beam ||
                                      wspec.kind == stv::gsp::CompanionWeaponKind::Flame;
                const float mr = float((wspec.tint >> 16) & 255u) / 255.0f;
                const float mg = float((wspec.tint >> 8) & 255u) / 255.0f;
                const float mb = float(wspec.tint & 255u) / 255.0f;
                const float mfade = float(a.muzzle_flash) / 3.0f;
                if (heavy_fx) {
                    scene.custom_lights.push_back({float(a.muzzle_lx), float(a.muzzle_ly), 14.0f,
                                                   36.0f, mr, mg, mb, 0.11f * mfade});
                }
                stv::host::EffectObject eo{};
                eo.slot = 0xF5000000u + u32(i);
                eo.kind = stv::host::EffectKind::Flame;
                eo.x = float(a.muzzle_lx);
                eo.y = float(a.muzzle_ly);
                eo.w = heavy_fx ? 16.0f : 11.0f;
                eo.h = eo.w;
                eo.companion = true;
                scene.objects.push_back(eo);
            }
            if (a.just_died) {
                stv::host::EffectObject eo{};
                eo.slot = 0xF5100000u + u32(i);
                eo.kind = stv::host::EffectKind::Blood;
                eo.x = sx;
                eo.y = sy - 14.0f;
                eo.w = 24.0f;
                eo.h = 24.0f;
                scene.objects.push_back(eo);
            }
        }
        for (int i = 0; i < stv::gsp::CompanionState::kMaxBeams; ++i) {
            const auto& b = cs.beams[i];
            if (!b.active || b.kind == 3) continue; // skip sightlines from heavy bloom
            const float br = float((b.rgb >> 16) & 255u) / 255.0f;
            const float bg = float((b.rgb >> 8) & 255u) / 255.0f;
            const float bb = float(b.rgb & 255u) / 255.0f;
            const float bfade = b.max_life ? float(b.life) / float(b.max_life) : 1.0f;
            scene.custom_lights.push_back({0.5f * float(b.x0 + b.x1), 0.5f * float(b.y0 + b.y1), 16.0f,
                                           (b.kind == 4) ? 38.0f : 30.0f, br, bg, bb, 0.10f * bfade});
            stv::host::EffectObject eo{};
            eo.slot = 0xF5200000u + u32(i);
            eo.kind = stv::host::EffectKind::Flame;
            eo.x = float(b.x1);
            eo.y = float(b.y1);
            eo.w = (b.kind == 4) ? 16.0f : 12.0f;
            eo.h = eo.w;
            eo.companion = true;
            scene.objects.push_back(eo);
            // Midpoint beam light illuminates the arena floor along the shaft
            eo.slot = 0xF5280000u + u32(i);
            eo.x = 0.5f * float(b.x0 + b.x1);
            eo.y = 0.5f * float(b.y0 + b.y1);
            eo.w = (b.kind == 4) ? 12.0f : 9.0f;
            eo.h = eo.w;
            scene.objects.push_back(eo);
        }
        for (int i = 0; i < stv::gsp::CompanionState::kMaxLobs; ++i) {
            const auto& l = cs.lobs[i];
            if (!l.active) continue;
            const float u = l.max_ticks ? float(l.tick) / float(l.max_ticks) : 0.0f;
            const float arc_h = (l.kind == 0) ? (104.0f * u * (1.0f - u)) : 6.0f;
            // Landing spawns a real companion VariantSpawnKind::Blast; keep the lob visual to a small in-flight glint.
            stv::host::EffectObject eo{};
            eo.slot = 0xF5300000u + u32(i);
            eo.kind = stv::host::EffectKind::Flame;
            eo.x = float(l.wx_q8 >> 8) - clx;
            eo.y = float(l.wy_q8 >> 8) - cly - arc_h;
            eo.w = 10.0f;
            eo.h = 10.0f;
            eo.companion = true;
            scene.objects.push_back(eo);
        }
    }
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
        g_menu_feed_lost = true;
        g_toast = recovered ? "Graphics device reset; display restored." : "Graphics device lost; using software display.";
        g_toast_until = GetTickCount64() + 5000;
        frontend_event("gpu_device_reset", recovered ? 1 : 0, g_resident_effects.error());
    }
    // Display-rate motion: world sprites (and AI companions/lobs) are re-placed
    // with continuous sub-pixel trajectories and exact DMA Z-order.
    if (use_presentation_rows && smooth_motion() && !m.presentation_tag.empty() &&
        m.presentation_back.size() == m.presentation_tag.size() && !m.presentation_motion.empty()) {
        std::span<const float> ext_span;
        if (m.presentation_motion_ext.size() == m.presentation_motion.size())
            ext_span = std::span<const float>(m.presentation_motion_ext.front().data(), m.presentation_motion_ext.size() * 4);
        g_resident_effects.set_motion_layer(std::span<const u16>(m.presentation_tag).subspan(start),
                                            std::span<const u16>(m.presentation_back).subspan(start),
                                            std::span<const float>(m.presentation_motion.front().data(), m.presentation_motion.size() * 4),
                                            ext_span);
    } else
        g_resident_effects.set_motion_layer({}, {}, {});
    g_resident_effects.set_room_page(use_presentation_rows && m.presentation_back.size() == m.presentation_frame.size() && !m.presentation_back.empty()
                                         ? std::span<const u16>(m.presentation_back).subspan(start) : std::span<const u16>{});
    g_resident_ready = g_wnd && g_resident_effects.update_arcade(visible, m.vram_w, width, VIS_H, pens,
                                                                wide, title, g_enhance_effects.packet(), g_settings,
                                                                use_presentation_rows && !m.presentation_frame.empty(),without_blobs);
    if (!g_resident_ready) {
        build_software_frame(m, &pens);
        if (g_wnd) {
            std::string status = "GPU effects: " + g_resident_effects.error();
            if (status != g_menu_status) g_menu_status = std::move(status);
        }
    }
    ++g_pixel_revision;
    ++g_frame_captures;
    g_frame_ready = true;
}

// Frame rate ARCADE: while the game runs, one picture per game frame (the
// board's exact 54.7 Hz, no in-between pictures); VSync then shows each one on
// the next display refresh. Paused, menu and replay screens keep repainting.
u64 g_presented_capture = ~u64(0);
bool arcade_frame_cap() {
    return !g_settings.unlocked_fps && !g_paused && !g_menu && !g_big_replay.active() && !scripted_run();
}
bool use_compositor_sync() {
    // D3D11 flip-model swap chains already pace via Present(1) and the
    // frame-latency waitable object. Running DwmFlush on top double-syncs and
    // breaks VRR (G-Sync / FreeSync); reserve DwmFlush for the GDI fallback.
    return !g_resident_ready && g_settings.sync_presentation() && !g_compositor_failed;
}
// Precision hybrid wait until `target_qpc`: sleeps cleanly on the high-res
// waitable timer until ~0.75 ms before the deadline, then spins with
// YieldProcessor() for sub-20-microsecond VRR flip precision.
void wait_until_qpc(HANDLE timer, u64 target_qpc, u64 freq) {
    if (!freq) return;
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    while (u64(now.QuadPart) < target_qpc) {
        const double rem = double(target_qpc - u64(now.QuadPart)) / double(freq);
        if (timer && rem > 0.00075) {
            LARGE_INTEGER due{};
            due.QuadPart = -LONGLONG((rem - 0.00055) * 1e7);
            if (SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE))
                WaitForSingleObject(timer, 20);
        } else if (!timer && rem > 0.002) {
            Sleep(1);
        } else {
            YieldProcessor();
        }
        QueryPerformanceCounter(&now);
    }
}

double display_refresh_hz(HWND wnd);
bool vrr_pacing_eligible();

double next_vrr_wake_seconds(u64 now) {
    if (!vrr_pacing_eligible() || !g_vrr_pacer.pacing_active()) return 1.0;
    u64 flip_qpc = 0; float phase = 1.f; double shown_s = 0.0, shown_p = 0.0;
    if (!g_vrr_pacer.next_subframe(now, g_sim_clock->deadline(), g_sim_clock->completed(),
                                   flip_qpc, phase, shown_s, shown_p))
        return 1.0;
    const u64 pre_ticks = u64(double(g_sim_clock->frequency()) * 0.0035);
    const u64 wake_qpc = flip_qpc > pre_ticks ? (flip_qpc - pre_ticks) : 0;
    return now < wake_qpc ? double(wake_qpc - now) / double(g_sim_clock->frequency()) : 0.0;
}

bool present_current_frame(HANDLE timer = nullptr) {
    if (!g_frame_ready || !IsWindowVisible(g_wnd) || IsIconic(g_wnd)) return false;
    // Check VRR precision pacing first (both ARCADE 54.71 Hz and UNLOCKED N*54.71 Hz).
    if (vrr_pacing_eligible()) {
        g_vrr_pacer.configure(display_refresh_hz(g_wnd), g_settings.unlocked_fps, g_sim_clock->frequency());
        LARGE_INTEGER q{};
        QueryPerformanceCounter(&q);
        g_vrr_pacer.poll(u64(q.QuadPart));
        if (g_vrr_pacer.pacing_active()) {
            const u64 now = u64(q.QuadPart);
            u64 flip_qpc = 0; float phase = 1.f; double shown_s = 0.0, shown_p = 0.0;
            if (!g_vrr_pacer.next_subframe(now, g_sim_clock->deadline(), g_sim_clock->completed(),
                                           flip_qpc, phase, shown_s, shown_p))
                return false;
            // Stay 100% message-responsive until ~3.5 ms before the target flip,
            // then pre-render + Flush early so GPU work finishes well ahead of Present.
            const u64 pre_ticks = u64(double(g_sim_clock->frequency()) * 0.0035);
            if (flip_qpc > now + pre_ticks) return false;
            const double rem = double(flip_qpc > now ? (flip_qpc - now) : 0) / double(g_sim_clock->frequency());
            if (!g_resident_effects.wait_present_until(timer, std::min(rem, 0.003))) {
                QueryPerformanceCounter(&q);
                if (u64(q.QuadPart) < flip_qpc) return false;
            }
            g_camera_phase = smooth_motion() ? phase : 1.0f;
            g_shown_seconds = shown_s;
            g_shown_period = shown_p;
            g_last_paint_ok = false;
            render_frame(g_wnd, false, /*defer_present=*/true);
            if (g_deferred_present_ready) {
                wait_until_qpc(timer, flip_qpc, g_sim_clock->frequency());
                finish_deferred_present(g_wnd);
            }
            if (g_resident_effects.last_present_occluded()) {
                g_vrr_pacer.commit_subframe(flip_qpc);
                return false;
            }
            if (g_last_paint_ok) {
                uint64_t sync_ref = 0, sync_qpc = 0;
                const bool has_stats = g_resident_effects.frame_statistics(sync_ref, sync_qpc);
                g_vrr_pacer.observe_flip(has_stats, sync_ref, sync_qpc);
                g_vrr_pacer.commit_subframe(flip_qpc);
                g_presented_capture = g_frame_captures;
                if (smooth_motion() && g_shown_period > 0.0) g_motion.add(g_shown_seconds, g_shown_period);
                if (g_vrr_pacer.status() == stv::host::VrrPacer::Status::FixedRefresh) {
                    g_present_clock.reset();
                    g_slot_pending = false;
                }
            }
            return g_last_paint_ok;
        }
    }
    if (arcade_frame_cap() && g_frame_captures == g_presented_capture) return false;
    // VSync first: its readiness check does not consume anything, while the
    // swap chain's waitable object below is consumed by a successful wait. A
    // consumed wait that is then refused by VSync is never matched by a
    // Present, so the object starves and only the 250 ms fallback presents.
    if (use_compositor_sync()) {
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
    // Display-paced: wait for the swap chain (bounded by the next game tick
    // using the high-resolution waitable timer) instead of polling
    // Present(DO_NOT_WAIT) or truncating to integer milliseconds.
    if (g_resident_ready) {
        double remaining = 0.0;
        if (g_sim_clock) {
            LARGE_INTEGER q{};
            QueryPerformanceCounter(&q);
            remaining = g_sim_clock->remaining_seconds(u64(q.QuadPart));
            if (g_tick_hold > u64(q.QuadPart))
                remaining = std::max(remaining, double(g_tick_hold - u64(q.QuadPart)) / double(g_sim_clock->frequency()));
        }
        if (!g_resident_effects.wait_present_until(timer, remaining)) return false;
    }
    // A game tick that came due during the wait runs before this picture is
    // drawn, so the picture never holds on the old step. The display slot
    // stays claimed for the present that follows the tick.
    // Interpolate at this display slot's time, not at the wait's entry.
    if (smooth_motion() && !claim_presentation_slot()) return false;
    g_last_paint_ok = false;
    if (g_resident_ready) {
        // Render directly without InvalidateRect/UpdateWindow/BeginPaint so
        // Windows 11 DWM never drops Hardware Independent Flip / MPO.
        render_frame(g_wnd, false, false);
    } else {
        InvalidateRect(g_wnd, nullptr, FALSE);
        // WM_PAINT is synchronous here: count completed GDI draws, not invalidations
        // coalesced by the message queue. There is no software presentation cap.
        UpdateWindow(g_wnd);
    }
    if (g_resident_ready && g_resident_effects.last_present_occluded()) {
        g_slot_pending = false;
        g_present_clock.reset();
        return false;
    }
    if (g_last_paint_ok) { g_slot_pending = false; schedule_ticks_after_present(); g_presented_capture = g_frame_captures; }
    if (g_last_paint_ok && smooth_motion() && g_shown_period > 0.0) g_motion.add(g_shown_seconds, g_shown_period);
    return g_last_paint_ok;
}

#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif
// The compositor can release presentation before the next simulation deadline.
// Neither it nor the message queue may block fixed-rate game/audio work.
void wait_seconds(HANDLE timer, double s, HANDLE compositor_ready = nullptr) {
    if (s < 0.00025) return;
    // Leave a 0.45 ms OS-scheduler margin when waiting on a timer without an
    // external compositor event so game ticks and VRR flips never wake late.
    const double sleep_s = (!compositor_ready && timer && s > 0.00065) ? (s - 0.00045) : s;
    if (!compositor_ready && timer && s <= 0.00065) {
        YieldProcessor();
        return;
    }
    LARGE_INTEGER due;
    due.QuadPart = -LONGLONG(sleep_s * 1e7);   // relative, 100 ns units
    if (timer && SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE)) {
        const HANDLE handles[] = {timer, compositor_ready};
        MsgWaitForMultipleObjects(compositor_ready ? 2 : 1, handles, FALSE, INFINITE, QS_ALLINPUT);
    } else {
        MsgWaitForMultipleObjects(compositor_ready ? 1 : 0, &compositor_ready, FALSE, 1, QS_ALLINPUT);
    }
}

HANDLE presentation_wait_event() {
    if (use_compositor_sync()) return g_compositor.pending_event();
    // D3D11 flip-model waits directly on the swap chain's waitable object in
    // present_current_frame() with the high-resolution timer.
    return nullptr;
}

// Exact rational refresh rate of the monitor showing the window via
// QueryDisplayConfig (distinguishing 59.94 vs 60.0, 119.88 vs 120.0, 143.998
// vs 144.0, etc.), cached until WM_DISPLAYCHANGE/WM_MOVE/WM_SIZE invalidates
// it. Falls back to EnumDisplaySettingsW, then 60 Hz.
bool g_refresh_dirty = true;
double display_refresh_hz(HWND wnd) {
    static double hz = 60.0;
    if (!g_refresh_dirty) return hz;
    g_refresh_dirty = false;
    MONITORINFOEXW info{};
    info.cbSize = sizeof info;
    HMONITOR monitor = MonitorFromWindow(wnd, MONITOR_DEFAULTTONEAREST);
    if (!monitor || !GetMonitorInfoW(monitor, &info)) return hz;
    UINT32 num_paths = 0, num_modes = 0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &num_paths, &num_modes) == ERROR_SUCCESS && num_paths > 0) {
        std::vector<DISPLAYCONFIG_PATH_INFO> paths(num_paths);
        std::vector<DISPLAYCONFIG_MODE_INFO> modes(num_modes);
        if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &num_paths, paths.data(), &num_modes, modes.data(), nullptr) == ERROR_SUCCESS) {
            for (UINT32 i = 0; i < num_paths; ++i) {
                DISPLAYCONFIG_SOURCE_DEVICE_NAME src_name{};
                src_name.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
                src_name.header.size = sizeof(src_name);
                src_name.header.adapterId = paths[i].sourceInfo.adapterId;
                src_name.header.id = paths[i].sourceInfo.id;
                if (DisplayConfigGetDeviceInfo(&src_name.header) == ERROR_SUCCESS &&
                    std::wcscmp(src_name.viewGdiDeviceName, info.szDevice) == 0) {
                    const auto& r = paths[i].targetInfo.refreshRate;
                    if (r.Denominator > 0 && r.Numerator > 0) {
                        const double exact = double(r.Numerator) / double(r.Denominator);
                        if (exact >= 30.0 && exact <= 1000.0) {
                            hz = exact;
                            return hz;
                        }
                    }
                }
            }
        }
    }
    DEVMODEW mode{};
    mode.dmSize = sizeof mode;
    if (EnumDisplaySettingsW(info.szDevice, ENUM_CURRENT_SETTINGS, &mode) && mode.dmDisplayFrequency > 1)
        hz = std::clamp(double(mode.dmDisplayFrequency), 30.0, 1000.0);
    return hz;
}

// One video frame: the scheduler runs both programs until the next vblank begins;
// sound samples are produced as timeslices end.
void run_one_frame() {
    const u64 rf_freq = qpc_freq();
    LARGE_INTEGER rf_0{}, rf_1{}, rf_2{}, rf_3{}, rf_4{};
    QueryPerformanceCounter(&rf_0);
    sync_variant_state();
    // The resident GPU path draws its own explosion animation (Fire on), so the
    // stock explosion disc is left out of the presented picture.
    g_m.hide_stock_blasts = g_settings.enhance && g_settings.fire && g_resident_ready;
    apply_characters(g_m);
    apply_companions(g_m);
    // Local play records the roster in force for this frame (before its controls) so the
    // run replays with the same companions; an online room records its roster once, at the start.
    apply_difficulty(g_m);
    if (companion_owner() == CompanionOwner::Settings)
        g_proof.setup(g_m.difficulty, stv::net::companion_roster_bytes(g_m));
    g_frame_done = false;
    // YM synthesis runs on a worker unless an exact per-timeslice PCM audit or
    // online play needs the synchronous path (both read PCM per base).
    // Only when the host on_base (which defers its render to here) drove the
    // previous frame: tools and tests that install their own on_base stay synchronous.
    g_snd.set_ym_async(!g_m.skip_pixels && g_snd.ym_output && g_host_sound_base && ym_async_allowed());
    g_host_sound_base = false;
    QueryPerformanceCounter(&rf_1);
    if (!g_started) {
        g_started = true;
        g_sched->start(g_pc);
        g_sched->run();
    } else {
        g_sched->resume();
    }
    QueryPerformanceCounter(&rf_2);
    rf_3 = rf_4 = rf_2;
    if (g_snd.ym_async()) {
        g_snd.ym_sync();
        QueryPerformanceCounter(&rf_3);
        if (g_sfx_tap.size() > (1u << 20)) g_sfx_tap.clear();
        g_mixer->set_sfx_tap(big_replay_path() && g_settings.instant_replay && g_m.enhanced ? &g_sfx_tap : nullptr);
        g_mixer->render_until(g_last_sound_base, g_pcm);
        QueryPerformanceCounter(&rf_4);
    }
    if (g_time_core.samples.capacity()) {   // smoke runs only (reserved at start)
        g_time_prep.add(rf_0, rf_1, rf_freq);
        g_time_core.add(rf_1, rf_2, rf_freq);
        g_time_ymsync.add(rf_2, rf_3, rf_freq);
        g_time_mix.add(rf_3, rf_4, rf_freq);
    }
}

// Speculative video prediction for offline run-ahead (1..3 frames).
// Fork at a completed coupled timeslice. Rebuild the callbacks after copying
// the machine so speculative sound, timers and vblank touch only this fork.
// The sound board must run with it: main-CPU state depends on the sound
// handshake (a main-CPU-only fork diverged from held-input replay).
const Machine& local_video_frame() {
    // A leaderboard replay shows the recorded frames themselves: no prediction from held controls.
    if (!g_settings.run_ahead || g_lbr.active() || g_m.stop || !g_snd.fault.empty()) return g_m;
    static Machine future;
    static stv::snd::Board sound;
    static std::unique_ptr<stv::game::CoScheduler> pred_sched;
    struct PredState {
        bool valid = false;
        int depth = 0;
        u64 base_frame = 0;
        u64 resets = 0;
        u64 static_rev = 0;
        bool enhanced = false;
        bool hide_blasts = false;
        bool without_blobs_empty = true;
        bool variants_enabled = false;
        std::array<u16, 6> ports{};
        std::array<u16, 2> move_inputs{};
        std::array<u16, 2> aim_inputs{};
        std::array<u32, 2> extra_inputs{};
        std::uint8_t variant_mode = 0;
        std::array<int, 4> character{};
        std::array<int, 4> outfit{};
        stv::host::CompanionsSelect::Slots companions{};
        std::uint8_t difficulty = 0;
    };
    static PredState pred;
    const bool can_step_incrementally =
        pred.valid && pred_sched && !g_host_solo &&
        pred.depth == g_settings.run_ahead &&
        g_m.frame_number == pred.base_frame + 1 &&
        g_machine_resets == pred.resets &&
        g_m.static_revision == pred.static_rev &&
        g_m.enhanced == pred.enhanced &&
        g_m.hide_stock_blasts == pred.hide_blasts &&
        g_m.presentation_without_blobs.empty() == pred.without_blobs_empty &&
        g_m.variants_active() == pred.variants_enabled &&
        g_m.ports == pred.ports &&
        g_m.move_inputs == pred.move_inputs &&
        g_m.aim_inputs == pred.aim_inputs &&
        g_m.xplayers.p[0].input == pred.extra_inputs[0] &&
        g_m.xplayers.p[1].input == pred.extra_inputs[1] &&
        g_m.variant_mode == pred.variant_mode &&
        g_settings.character == pred.character &&
        g_settings.outfit == pred.outfit &&
        g_settings.companions == pred.companions &&
        g_m.difficulty == pred.difficulty;
    if (can_step_incrementally) {
        // Inputs and configuration match the first predicted step already
        // simulated in `future`, so `future` is already at exact state
        // (base + depth). Advance by just 1 frame with zero Machine memcpy.
        apply_characters(future);
        install_companion_assets(future);
        future.skip_presentation_pixels = false;
        pred_sched->resume();
        if (future.stop || !sound.fault.empty()) {
            pred.valid = false;
            g_toast = "Run-ahead prediction failed. Showing arcade frame.";
            g_toast_until = GetTickCount64() + 3000;
            return g_m;
        }
        install_companion_assets(future);
        pred.base_frame = g_m.frame_number;
        return future;
    }
    pred.valid = false;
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
        std::vector<u16> frame, shown, clean, tag, back;
        std::vector<s32> depth;
        std::vector<stv::gsp::Fault> faults;
        void take(Machine& m) {
            frame.swap(m.frame);
            shown.swap(m.presentation_frame);
            clean.swap(m.presentation_without_blobs);
            tag.swap(m.presentation_tag);
            back.swap(m.presentation_back);
            depth.swap(m.presentation_depth);
            faults.swap(m.faults);
        }
        void fit(std::size_t frame_rows, std::size_t rows, std::size_t clean_rows, std::size_t depth_rows) {
            if (frame.size() != frame_rows) frame.assign(frame_rows, 0);
            if (shown.size() != rows) shown.assign(rows, 0);
            if (tag.size() != rows) tag.assign(rows, 0);
            if (back.size() != rows) back.assign(rows, 0);
            if (clean.size() != clean_rows) clean.assign(clean_rows, 0);
            if (depth.size() != depth_rows) depth.assign(depth_rows, stv::gsp::Machine::kDepthBackground);
            faults.clear();
        }
    };
    static DisplayRows display;   // between calls: the rows of the last prediction
    display.take(future);         // empty on the first call or after a failed prediction
    const std::size_t shown_rows = g_m.presentation_frame.size();
    display.fit(g_m.frame.size(), shown_rows, g_m.presentation_without_blobs.empty() ? 0 : shown_rows, g_m.presentation_depth.size());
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
    pred_sched = std::make_unique<stv::game::CoScheduler>(future, sound);
    pred_sched->copy_prediction_timing(*g_sched);
    future.on_sound_write = [](u32 addr, u16 value) {
        if (addr >= 0x01e00000 && addr < 0x01e00020) pred_sched->main_sound_write(value);
    };
    future.on_vblank = [] { pred_sched->request_stop(); };
    pred_sched->on_base = [](const stv::snd::Atto& time) { sound.ym_update(time); };
    sound.ym_output = false;   // predicted audio is discarded; YM state is re-copied each call
    for (int i = 0; i < g_settings.run_ahead; ++i) {
        // Only the last predicted frame is shown: earlier ones keep the frame
        // rows and motion bookkeeping (as a live tick under run-ahead does) and
        // the last one rewrites every displayed presentation row.
        apply_characters(future);
        install_companion_assets(future);
        future.skip_presentation_pixels = i + 1 < g_settings.run_ahead;
        pred_sched->resume();
        if (future.stop || !sound.fault.empty()) {
            pred.valid = false;
            g_toast = "Run-ahead prediction failed. Showing arcade frame.";
            g_toast_until = GetTickCount64() + 3000;
            return g_m;
        }
    }
    install_companion_assets(future);
    pred.valid = !g_host_solo;
    pred.depth = g_settings.run_ahead;
    pred.base_frame = g_m.frame_number;
    pred.resets = g_machine_resets;
    pred.static_rev = g_m.static_revision;
    pred.enhanced = g_m.enhanced;
    pred.hide_blasts = g_m.hide_stock_blasts;
    pred.without_blobs_empty = g_m.presentation_without_blobs.empty();
    pred.variants_enabled = g_m.variants_active();
    pred.ports = g_m.ports;
    pred.move_inputs = g_m.move_inputs;
    pred.aim_inputs = g_m.aim_inputs;
    pred.extra_inputs = {g_m.xplayers.p[0].input, g_m.xplayers.p[1].input};
    pred.variant_mode = g_m.variant_mode;
    pred.character = g_settings.character;
    pred.outfit = g_settings.outfit;
    pred.companions = g_settings.companions;
    pred.difficulty = g_m.difficulty;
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
    // Widescreen uses a star session with one seat per PC.
    // The host is player 1; guests take seats 2-4 in arrival order (docs/FOUR_PLAYER.md).
    int players = 2, seat = 1;
    u64 room_guest_id = 0;  // lobby identity for direct-IP and live handshakes
    std::string peer;
    uint16_t port = 27015;
    std::unique_ptr<stv::net::Transport> udp;
    std::unique_ptr<stv::net::UdpHub> hub;   // a star host's guests
    bool live = false, initial_catchup = false;
    u32 live_base = 0, live_epoch = 0;
    u64 live_cookie = 0;
    int capacity = 4;
    struct Arrival {
        u64 id = 0, membership = 0, cookie = 0, started = 0;
        std::unique_ptr<stv::net::Transport> epic;
        std::string name;
        std::vector<u16> image;
        std::unique_ptr<stv::net::Handshake> transfer;
        bool attached = false;
    };
    std::array<Arrival,3> arrivals{};
    unsigned vacated = 0;              // live host: released seats whose player is still in the game until the drop frame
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

// Presentation phase for the display slot just claimed: 0 right after a game
// tick, 1 just before the next. Returns false when a game tick belongs before
// this picture; the slot stays claimed and is drawn right after that tick.
bool claim_presentation_slot() {
    if (!g_sim_clock) return true;
    const bool paused = g_paused || g_menu || g_connecting ||
        (g_net.on && g_net.session && g_net.session->paused_by_peer());
    if (paused) {
        g_camera_phase = 1.0f; g_present_clock.reset(); g_shown_period = 0.0; g_slot_pending = false;
        g_present.late_threshold_ms = 0.0;
        return true;
    }
    LARGE_INTEGER stamp{};
    QueryPerformanceCounter(&stamp);
    const u64 now = u64(stamp.QuadPart);
    // Interpolate at the display's evenly spaced refresh, not at the instant
    // this thread woke: wake-up and a preceding game tick move the latter.
    const double frequency = double(g_sim_clock->frequency());
    const double nominal = frequency / display_refresh_hz(g_wnd);
    // DXGI tearing has no fixed refresh slots. Guessing a refresh here can
    // repeat a phase or run a game tick early when the GPU outruns the panel.
    if (g_present_raw || (g_resident_ready && g_resident_effects.present_tearing())) {
        g_present_clock.reset();
        g_slot_pending = false;
        g_slot_time = now;
    } else if (!g_slot_pending || now - g_slot_sampled > u64(nominal * 4.0)) {
        g_slot_time = g_present_clock.sample(now, nominal);
        g_slot_sampled = now;
        g_slot_pending = true;
    }
    if (!g_present_raw && g_sim_clock->due(g_slot_time)) {
        if (!g_sim_clock->due(now)) g_tick_lead = g_slot_time - now + 1;
        g_tick_hold = 0;
        ++g_motion.tick_first;
        return false;
    }
    g_camera_phase = float(std::clamp(
        1.0 - g_sim_clock->remaining_seconds(g_slot_time) / stv::host::FrameClock::kSeconds, 0.0, 1.0));
    g_shown_seconds = (double(g_sim_clock->completed()) + double(g_camera_phase)) * stv::host::FrameClock::kSeconds;
    g_shown_period = (g_present_clock.locked() ? g_present_clock.period() : nominal) / frequency;
    g_present.late_threshold_ms = g_present_clock.locked() ? g_shown_period * 1400.0 : 0.0;
    return true;
}

// A game tick costs a few milliseconds. Run at its host deadline it lands at
// any point of the refresh, sometimes between the display's wake-up and the
// present (a late or repeated picture), and "has it run" then disagrees with
// "does this picture show it" (a held or skipped motion step). Offline, each
// tick instead runs in the idle time right after the last picture that must
// not show it: at most one refresh (capped at 9 ms) before its deadline, with
// the average rate still fixed by the absolute deadlines. Online play keeps
// ticking at the host deadline.
void schedule_ticks_after_present() {
    g_tick_hold = 0;
    if (g_present_raw || !g_sim_clock || g_net.on || !smooth_motion() || !g_present_clock.locked() || g_shown_period <= 0.0) return;
    LARGE_INTEGER stamp{};
    QueryPerformanceCounter(&stamp);
    const u64 now = u64(stamp.QuadPart), frequency = g_sim_clock->frequency();
    const u64 next = g_slot_time + u64(g_present_clock.period());   // the next picture's time
    if (g_sim_clock->due(next)) {
        // Allow up to one full display refresh (capped below one game frame) so
        // 60 Hz displays have no dead zone where a tick collides with VBlank.
        const u64 max_lead = std::min(u64(g_present_clock.period()), frequency * 17 / 1000);
        if (next > now) g_tick_lead = std::min(next - now, max_lead);
    } else {
        g_tick_hold = next + frequency * 3 / 1000;   // a late wake-up is waited for, briefly
    }
}

// Frame rate UNLOCKED presents at the display rate (VSync on) or as fast as the
// GPU allows (VSync off), which is rarely the board's 54.7 Hz: camera, sprites
// and particles glide between game frames. ARCADE (and scripted captures) shows
// the exact newest game frame.
bool smooth_motion() { return g_settings.unlocked_fps; }

bool vrr_pacing_eligible() {
    return g_resident_ready && g_present_pacing_enabled && g_settings.vsync &&
           !g_net.on && !g_present_raw && !g_paused && !g_menu && !g_connecting &&
           !g_big_replay.active() && !scripted_run() && g_sim_clock != nullptr;
}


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

const stv::gsp::Machine& player_machine() { return g_net.on && g_net.mr ? *g_net.mr : g_m; }
int online_extra_seat() {
    if (!g_net.on || !g_enhanced) return -1;
    if (g_net.live && g_net.session) {
        const auto seats = g_net.session->live_layout();
        if (g_net.host) return seats & 16 ? (seats & 8 ? -1 : 1) : seats & 4 ? -1 : 0;
        return g_net.seat == 2 && !(seats & 24) ? 1 : -1;
    }
    if (g_net.players == 2) return g_net.host ? 0 : 1;
    return g_net.host && g_net.players == 3 ? 1 : -1;
}
u32 online_extra_input() {
    const int k = online_extra_seat();
    return k < 0 ? 0u : extra_player_input(k, g_swap_pads ? 0 : 1);
}

stv::net::PlayerInput online_join_input(stv::net::PlayerInput input) {
    if (!g_net.on || !g_net.mr) return input;
    {
        // Online drop-in, exactly like an arcade player walking up: a coin and
        // START for this PC's player. Automatic on joining, and on confirmation after
        // a game over. Retried until the game admits the player (a departing
        // player's continue countdown can briefly hold the slot).
        // Seats 3/4 of a star session are Widescreen players 3/4 (stv::gsp::ExtraPlayer):
        // the same coin/START words, START carrying this PC's character pick.
        const int me = g_net.seat - 1;
        // A predicted join can disappear on rollback when two seats spend
        // the same credit. Only the confirmed machine may end the retry.
        const bool active = stv::host::player_active(g_m, me);
        const bool confirm = (input & 0x200) != 0;
        const std::string who = "PLAYER " + std::to_string(me + 1);
        if (active && g_net.joining) {
            frontend_event("player_joined", unsigned(me + 1), std::to_string(g_net.join_frame));
            g_toast = who + " - YOU'RE IN"; g_toast_until = GetTickCount64() + 2500;
        }
        // On a cold boot the arcade program sets ATTRACT before it has
        // initialized pricing and lives. Starting then bypasses that setup.
        const auto scene = game_scene_state(g_m);
        const bool ready = scene == 0x10 || scene == 0x18 ||
                           (me < 2 && (scene == 0x50 || (scene == 0x30 && stv::host::service::ready(g_m.cmos))));
        if (active) g_net.joining = g_net.auto_join = false;
        else if (!g_net.joining && confirm && !g_net.confirm_held && !g_menu && !g_paused) g_net.auto_join = true;
        if (g_net.auto_join && ready && !g_menu && !g_paused) {
            g_net.joining = true; g_net.join_frame = 0; g_net.auto_join = false;
            g_toast = "JOINING AS " + who + "..."; g_toast_until = GetTickCount64() + 15000;
        }
        g_net.confirm_held = confirm;
        if (me < 2 && !ready) input &= ~stv::net::PlayerInput(0x300);
        if (g_net.joining && !active) {
            const auto pulse = stv::host::join_pulse(g_net.join_frame % 120);
            // P3/P4 must see a fresh START edge after the credit lands, even
            // when the player holds confirm through the entire retry.
            if (me >= 2) input &= ~stv::net::PlayerInput(stv::gsp::kXpStart);
            if (pulse.coin) input |= 0x100;
            if (pulse.start) input |= 0x200;
        }
        if (me >= 2 && !active && (input & 0x200))
            input = (input & ~stv::net::PlayerInput(0xffffffffu)) |
                    stv::gsp::xp_join_input(u32(input), g_settings.character[0], g_settings.outfit[0]);
    }
    return input;
}

// Sample output and protocol ownership together without changing either owner.
// This is opt-in; normal launches allocate no history and write no audio log.
void observe_audio_output(bool force = false) {
    if (!g_audio_telemetry.enabled()) return;
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    const u64 ticks = u64(now.QuadPart), hz = qpc_freq();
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
    // A test may be reading the previous event while this frame confirms.
    // Keep other writers out, but allow the live journal reader.
    FILE* file = _wfsopen(path.c_str(), L"a", _SH_DENYWR);
    if (!file) return;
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
    g_player_corpses={};
    g_audio_peaks.reset();
    g_enhance_effects.reset_room_cinema();
    clear_show_overlays();
    // In online play this coupled machine executes confirmed inputs only.
    g_m.on_object=[](stv::gsp::ObjectEvent event,u32 node,u32 partner){
        if (g_m.skip_pixels) return;
        if((g_settings.enhance && (g_settings.explosive_debris || g_settings.persistent_gore ||
            g_settings.destruction || g_settings.blood || g_settings.particles)) || g_settings.room_cinema)
            g_enemy_remains.observe(g_m.ram,event,node,g_m.c.cyc,g_m.gfx,g_m.pens,partner);
        if(!g_lbr.active()) {
            if(!g_net.on) g_achievements.object(g_m,event,node,partner);
            g_run_kills.object(g_m,event,node,partner);
        }
        if(g_m.enhanced) g_show_log.observe(g_m.ram,event,node,partner);
    };
    g_sched->on_base = [](const stv::snd::Atto& base) {
        const std::size_t first = g_pcm.size();
        g_snd.ym_update(base);
        g_last_sound_base = base;
        g_host_sound_base = true;
        if (g_m.skip_pixels && !g_snd.ym_output) {
            g_mixer->skip_until(base, g_snd.ym_samples);
            return;
        }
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
        if (!g_lbr.active() && !g_m.skip_pixels) {   // unseen boot / leaderboard replay never unlocks, counts or records anything
            g_achievements.frame(g_m, g_net.on);
            for (auto& n : g_achievements.take_notices()) g_ach_toasts.push(std::move(n.title), std::move(n.description), n.points);
            // This game's difficulty and the companions that fight in it: the tag its score carries (as the verifier judges it).
            g_companion_run.frame(g_m);
            if (g_run_kills.frame(g_m)) {
                g_proof.mark_game_start();
                g_proof.set_players({std::uint8_t(player_character(0)), std::uint8_t(player_character(1))},
                                    {std::uint8_t(std::clamp(player_outfit(0), 0, 255)), std::uint8_t(std::clamp(player_outfit(1), 0, 255))});
                g_prev_run_kills = {};
            }
            for (int p = 0; p < 2; ++p) {
                const std::uint32_t cur = g_run_kills.kills(p);
                // Online the other seat's kills are someone else's.
                if (cur > g_prev_run_kills[std::size_t(p)] && (!g_net.on || p == g_net.seat - 1)) {
                    g_settings.character_kills[stv::host::character::id(player_character(p))] +=
                        std::uint64_t(cur - g_prev_run_kills[std::size_t(p)]);
                    g_char_kills_dirty = true;
                }
                g_prev_run_kills[std::size_t(p)] = cur;
            }
            const auto sc = stv::gsp::game_scene_state(g_m);
            static bool in_save_scene = false;
            const bool save_scene = sc == 0x30 || sc == 0x40;
            // Leave failed saves pending without retrying disk I/O every frame.
            if (g_char_kills_dirty && save_scene && !in_save_scene) save_preferences();
            in_save_scene = save_scene;
        }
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
        if (a == L"--players" && i + 1 < argc) g_net.players = std::clamp(_wtoi(argv[++i]), 2, 4);
    }
    if (argv) LocalFree(argv);
    if (spec.empty()) return false;
    std::string s;
    for (wchar_t c : spec) s.push_back(char(c));
    g_net.on = true;
    g_net.host = s.rfind("host", 0) == 0;
    g_net.seat = g_net.host ? 1 : 2;
    if (!g_net.host) g_net.players = 2;   // a guest learns the session size from the host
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
    g_replay_sfx.record(g_m.frame_number, g_sfx_stereo.data(), frames, g_mixer->out_rate());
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
        g_fx.configure(g_mixer->out_rate(), want);   // the PCM's own rate, also while the device is away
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
    if (g_kill_tick.active()) g_kill_tick.mix(g_stereo.data(), frames, g_mixer->out_rate());
    if (g_pickup_chime.active()) g_pickup_chime.mix(g_stereo.data(), frames, g_mixer->out_rate());
    if (g_lb_jingle.active()) g_lb_jingle.mix(g_stereo.data(), frames, g_mixer->out_rate());
    if (g_menu_sfx.active()) g_menu_sfx.mix(g_stereo.data(), frames, g_mixer->out_rate());
    g_fx.process(g_stereo.data(), frames);
    const bool limit = hires || (g_settings.hires_audio && g_voices.running());
    if (limit) {
        const uint32_t rate = g_mixer->out_rate();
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
    // A star session's guests past player 2 report beside the pair's files (smashtv_net_join3.json).
    const std::wstring name = std::wstring(path) + (g_net.host ? L"smashtv_net_host.json"
                                                   : g_net.seat > 2 ? L"smashtv_net_join" + std::to_wstring(g_net.seat) + L".json"
                                                                    : L"smashtv_net_join.json");
    if (_wfopen_s(&f, name.c_str(), L"w") != 0 || !f) return;
    const auto& st = g_net.session->stats();
    std::fprintf(f,
                 "{\"role\": \"%s\", \"end\": \"%s\", \"confirmed\": %u, \"frame\": %u, \"played\": %u, \"last_hash\": \"%08x\", "
                 "\"rollbacks\": %llu, \"resimulated\": %llu, \"stalls\": %llu, \"desyncs\": %llu, \"hash_checks\": %llu, "
                 "\"resyncs\": %llu, \"players\": %d, \"seat\": %d,",
                 g_net.host ? "host" : "join", why, g_net.session->confirmed(), g_net.session->frame(), g_net.played,
                 g_net.last_hash, (unsigned long long)st.rollbacks, (unsigned long long)st.resimulated,
                 (unsigned long long)st.stalls, (unsigned long long)st.desyncs, (unsigned long long)st.hashes_checked,
                 (unsigned long long)st.resyncs, g_net.players, g_net.seat);
    for (int k = 0; k < 2; ++k) {
        const auto& x = g_m.xplayers.p[k];
        std::fprintf(f, "\"p%d_played\":%u,\"p%d_kills\":%u,", 3 + k, unsigned(x.played), 3 + k, unsigned(x.kills));
    }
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
    // Never accept full (flags != 0) snapshots here: they could replace ROMs or resize VRAM/frame
    // behind the host buffers (same rule as FrameRunner::load).
    if (!snapshot_main(snap, main) || main.size() < 13 || main[12] != 0) return false;
    u32 pc = 0;
    if (!g_m.load_state(main, pc)) return false;
    const u8* p = snap.data() + sizeof(u64) + main.size();
    const u8* end = snap.data() + snap.size();
    if (!g_snd.load_state(p, end) || !g_sched->load_state(p, end) || !g_mixer->load_state(p, end) || p != end) return false;
    reset_audio_presentation();
    apply_characters(g_m);
    install_companion_assets(g_m);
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

// A room started from power-on plays the host's game setup: its AI companions and its
// Widescreen difficulty. The host adds them to the agreed settings (tag, then
// enabled|character<<8 and outfit per slot, then the difficulty); both peers take them off
// again and give them to both of their machines before frame 0.
// A drop-in join needs none of this: the snapshot carries the live companions and difficulty.
constexpr u16 kRoomRosterTag[2] = {0x4d43, 0x5350};   // "CMPS"
constexpr std::size_t kRoomRosterWords = 2 + 2 * std::size_t(stv::gsp::kMaxMenuCompanions) + 1;
void append_room_roster(std::vector<u16>& words) {
    stv::gsp::CompanionSlotConfig cfg[stv::gsp::kMaxCompanions]{};
    if (g_enhanced) settings_roster(cfg);
    words.insert(words.end(), std::begin(kRoomRosterTag), std::end(kRoomRosterTag));
    for (int i = 0; i < stv::gsp::kMaxMenuCompanions; ++i) {
        const auto& c = cfg[i];
        words.push_back(u16((c.enabled ? 1u : 0u) | (u32(c.char_id) << 8)));
        words.push_back(c.enabled ? c.outfit : u16(0));
    }
    words.push_back(g_enhanced ? u16(std::clamp(g_settings.difficulty, 0, stv::gsp::kDifficultyCount - 1)) : u16(0));
}
bool take_room_roster(std::vector<u16>& words, std::size_t cmos_words,
                      stv::gsp::CompanionSlotConfig (&cfg)[stv::gsp::kMaxCompanions], std::uint8_t& difficulty) {
    if (words.size() != cmos_words + kRoomRosterWords || words[cmos_words] != kRoomRosterTag[0] ||
        words[cmos_words + 1] != kRoomRosterTag[1]) return false;
    for (int i = 0; i < stv::gsp::kMaxCompanions; ++i) cfg[i] = {};
    for (int i = 0; i < stv::gsp::kMaxMenuCompanions; ++i) {
        const u16 slot = words[cmos_words + 2 + std::size_t(i) * 2], outfit = words[cmos_words + 3 + std::size_t(i) * 2];
        if ((slot & 0xfe) || (slot >> 8) >= stv::host::character::kCount || outfit > 15 || (!(slot & 1) && (slot || outfit)))
            return false;
        cfg[i].enabled = u8(slot & 1);
        cfg[i].char_id = u8(slot >> 8);
        cfg[i].outfit = u8(outfit);
    }
    const u16 level = words[cmos_words + kRoomRosterWords - 1];
    if (level >= stv::gsp::kDifficultyCount) return false;
    difficulty = std::uint8_t(level);
    words.resize(cmos_words);
    return true;
}

// Connect, check compatibility, agree on the host's CMOS and set up both machines.
bool start_rollback_session();
bool net_connect(const std::filesystem::path& zip) {
    struct Connecting {
        Connecting() { g_connecting = true; g_cancel_connect = false; }
        ~Connecting() { g_connecting = false; g_status.clear(); g_paused = false; }
    } connecting;
    // Menu rooms bypass parse_net_args. The two-PC welcome has no seat
    // field, so establish the pair defaults here before any star override.
    g_net.seat = g_net.host ? 1 : 2;
    if (!g_net.host) g_net.local_cmos = g_m.cmos;
    const bool resume_host = g_net.host && g_host_solo;
    std::vector<u16> agreed_cmos = g_m.cmos;
    const auto cmos_words = agreed_cmos.size();
    std::vector<u8> join_snapshot;
    if (resume_host) {
        join_snapshot = coupled_snapshot();
        append_snapshot(agreed_cmos, join_snapshot);
    } else if (g_net.host) {
        append_room_roster(agreed_cmos);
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
    const bool star_host = g_net.host && g_net.players > 2;
    if (star_host && !g_enhanced) {
        g_menu_status = "Three or four PCs play Widescreen (a Widescreen room, or --host PORT --players 3 or 4).";
        if (!g_lobby) MessageBoxA(g_wnd,g_menu_status.c_str(),"Smash T.V.",MB_ICONERROR);
        return false;
    }
    MSG msg;
    auto pump_window = [&msg]() {   // false: the application is quitting
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) {
                PostQuitMessage(int(msg.wParam)); // the outer loop still owns application shutdown
                return false;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        return true;
    };
    if (star_host && g_epic_room) {
        // Public rooms already have a control route per Epic user. Bind each
        // gameplay link only after its own admission, without a UDP listener.
        g_net.live = true;
    } else if (star_host) {
        // Gather guests: each gets its seat at once ('Q' seat, PCs here, PCs wanted) and
        // waits; the game starts when every seat is taken or the host presses {A}.
        g_net.hub = std::make_unique<stv::net::UdpHub>();
        if (!g_net.hub->bind(g_net.port, err)) {
            g_menu_status = "Connection failed: " + err;
            if (!g_lobby) MessageBoxA(g_wnd,g_menu_status.c_str(),"Smash T.V.",MB_ICONERROR);
            return false;
        }
        g_net.capacity = g_net.players;
        g_net.hub->set_capacity(g_net.players - 1);
        g_start_connect = false;
        if (g_lobby) g_net.hub->reserve(std::vector<stv::net::UdpHub::Seat>(3));
        for (unsigned beat = 0; !g_lobby; ++beat) {
            if (!pump_window()) return false;
            poll_pad_controls();
            if (g_cancel_connect) return false;
            g_net.hub->pump();   // admits new guests (their polls only drain admitted ones)
            g_net.hub->expire_waiting(GetTickCount64(), stv::net::Lobby::kPeerExpiryMs);
            const int here = g_net.hub->guests();
            for (int i = 0; i < here; ++i) {
                auto& guest = g_net.hub->guest(i);
                (void)guest.poll();   // hellos wait for the start
                if (beat % 8 == 0) guest.send({u8('Q'), u8(i + 2), u8(here + 1), u8(g_net.players)});
            }
            if (here == g_net.players - 1 || (g_start_connect && here > 0)) break;
            g_start_connect = false;
            g_status = "Hosting a " + std::to_string(g_net.players) + "-PC game on UDP port " + std::to_string(g_net.port) +
                       ": " + std::to_string(here + 1) + " of " + std::to_string(g_net.players) + " PCs here" +
                       (here ? "  {A} START NOW" : "") + "  {B} CANCEL";
            g_paused = true;
            InvalidateRect(g_wnd, nullptr, FALSE);
            Sleep(15);
        }
        g_net.hub->close_admission();
        g_net.live = true;
        g_net.players = 4;
    } else if (!g_net.udp) {
        auto direct = std::make_unique<stv::net::UdpTransport>();
        if (!direct->bind(g_net.host ? g_net.port : 0, err) ||
            (!g_net.host && !direct->set_peer(g_net.peer, g_net.port, err))) {
            g_menu_status = "Connection failed: " + err;
            if (!g_lobby) MessageBoxA(g_wnd,g_menu_status.c_str(),"Smash T.V.",MB_ICONERROR);
            return false;
        }
        g_net.udp = std::move(direct);
    }
    // Sized transfer on every route (rooms and direct UDP): the agreed words carry more than the CMOS.
    stv::net::Handshake hs(g_net.host, stv::net::fingerprint(g_m), agreed_cmos, true);
    hs.set_guest_id(g_net.room_guest_id);
    // A star host transfers the same words to every guest; each welcome names the guest's seat.
    std::vector<std::unique_ptr<stv::net::Handshake>> guest_hs;
    if (g_net.hub && !g_lobby)
        for (int i = 0; i < g_net.hub->guests(); ++i) {
            guest_hs.push_back(std::make_unique<stv::net::Handshake>(true, stv::net::fingerprint(g_m), agreed_cmos, true));
            guest_hs.back()->set_seat(i + 2, g_net.players);
            auto& a = g_net.arrivals[std::size_t(i)];
            a.cookie = GetTickCount64() * 4 + u64(i+1);
            a.name = "Player " + std::to_string(i+2);
            guest_hs.back()->set_live(0, a.cookie, 0);
        }
    // A guest's view of the host's seat offers.
    struct SeatTap : stv::net::Transport {
        stv::net::Transport* t = nullptr;
        int seat = 0, here = 0, wanted = 0;
        ULONGLONG last_ms = 0;
        void send(const std::vector<u8>& d) override { t->send(d); }
        std::vector<std::vector<u8>> poll() override {
            auto in = t->poll();
            std::vector<std::vector<u8>> out;
            for (auto& d : in) {
                if (d.size() == 4 && d[0] == 'Q') {
                    if (d[3] >= 2 && d[3] <= 4 && d[1] >= 2 && d[1] <= d[3] && d[2] <= d[3])
                        seat = d[1], here = d[2], wanted = d[3], last_ms = GetTickCount64();
                    continue;
                }
                out.push_back(std::move(d));
            }
            return out;
        }
    } tap;
    tap.t = g_net.udp.get();
    std::string star_error;
    auto step_handshakes = [&]() {
        if (star_host && g_lobby) return stv::net::Handshake::State::Ready;
        if (!g_net.hub) return hs.step(g_net.host ? *g_net.udp : static_cast<stv::net::Transport&>(tap));
        bool all_ready = true, transferring = false;
        for (std::size_t i = 0; i < guest_hs.size(); ++i) {
            const auto st = guest_hs[i]->step(g_net.hub->guest(int(i)));
            if (st == stv::net::Handshake::State::Failed) {
                star_error = "Player " + std::to_string(i + 2) + ": " + guest_hs[i]->error();
                return st;
            }
            all_ready = all_ready && st == stv::net::Handshake::State::Ready;
            transferring = transferring || st == stv::net::Handshake::State::Transferring;
        }
        return all_ready ? stv::net::Handshake::State::Ready
             : transferring ? stv::net::Handshake::State::Transferring : stv::net::Handshake::State::Waiting;
    };
    auto chunks_done = [&]() {
        if (guest_hs.empty()) return hs.chunks_done();
        int least = guest_hs.front()->chunks_done();
        for (const auto& h : guest_hs) least = std::min(least, h->chunks_done());
        return least;
    };
    LARGE_INTEGER freq, t0, now;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&t0);
    double transfer_start = -1;
    int transfer_done = -1;
    for (;;) {
        if (!pump_window()) return false;
        service_lobby();
        poll_pad_controls();
        if (g_cancel_connect) return false;
        if (g_lobby && g_lobby->state() != stv::net::LobbyState::Handshaking &&
            g_lobby->state() != stv::net::LobbyState::Starting &&
            g_lobby->state() != stv::net::LobbyState::Playing) {
            g_menu_status = g_lobby->problem().empty() ? "The room closed during connection." : g_lobby->problem();
            return false;
        }
        const auto st = step_handshakes();
        QueryPerformanceCounter(&now);
        const double secs = double(now.QuadPart - t0.QuadPart) / double(freq.QuadPart);
        if (st == stv::net::Handshake::State::Ready) break;
        if (st == stv::net::Handshake::State::Failed) {
            g_menu_status = g_net.hub ? star_error : hs.error();
            if (!g_lobby) MessageBoxA(g_wnd,g_menu_status.c_str(),"Smash T.V.",MB_ICONERROR);
            return false;
        }
        if (st == stv::net::Handshake::State::Transferring && transfer_done != chunks_done()) {
            transfer_done = chunks_done(); transfer_start = secs;
        }
        // A guest with a seat waits for the host's start as long as the offers keep coming.
        const bool seat_waiting = tap.seat && GetTickCount64() - tap.last_ms < 10000;
        if ((!g_net.host && secs > 30 && st == stv::net::Handshake::State::Waiting && !seat_waiting) ||
            (g_net.hub && transfer_start < 0 && secs > 30) || (g_lobby && transfer_start < 0 && secs > 45) ||
            (transfer_start >= 0 && secs - transfer_start > 45)) {
            g_menu_status = g_epic_room ? "The other player stopped responding. Try joining again."
                          : g_net.hub ? "A guest stopped responding while the game started. Host again."
                          : "Connection timed out. Check the host address and UDP ports.";
            if (!g_lobby) MessageBoxA(g_wnd,g_menu_status.c_str(),"Smash T.V.",MB_ICONERROR);
            return false;
        }
        g_status = g_net.hub ? "Starting the " + std::to_string(g_net.players) + "-PC game" +
                                    (st == stv::net::Handshake::State::Transferring
                                         ? " (sending settings " + std::to_string(chunks_done()) + "/" + std::to_string((agreed_cmos.size()+511)/512) + ")" : "...")
                 : g_net.host ? "Hosting on UDP port " + std::to_string(g_net.port) + ", waiting for player 2" +
                                    (st == stv::net::Handshake::State::Transferring
                                         ? " (sending settings " + std::to_string(hs.chunks_done()) + "/" + std::to_string((agreed_cmos.size()+511)/512) + ")" : "")
                 : seat_waiting && st == stv::net::Handshake::State::Waiting
                     ? "Connected as player " + std::to_string(tap.seat) + " (" + std::to_string(tap.here) + " of " +
                           std::to_string(tap.wanted) + " PCs here) - waiting for the host to start"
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
    if (!g_net.host && hs.seat()) {   // a star session: the host's welcome named this PC's seat
        if (hs.players() > 2 && !g_enhanced) {
            g_menu_status = "Three or four PCs play Widescreen; this PC runs Classic.";
            MessageBoxA(g_wnd,g_menu_status.c_str(),"Smash T.V.",MB_ICONERROR);
            return false;
        }
        g_net.seat = hs.seat(), g_net.players = hs.players();
        g_net.live = hs.cookie() != 0;
        g_net.live_cookie = hs.cookie();
        g_net.live_base = hs.base();
        g_net.live_epoch = hs.epoch();
        if (g_lobby && g_net.exit_after) g_net.exit_after += g_net.live_base;
    }
    stv::gsp::CompanionSlotConfig room_roster[stv::gsp::kMaxCompanions]{};
    std::uint8_t room_difficulty = 0;
    if (!take_room_roster(agreed_cmos, cmos_words, room_roster, room_difficulty) && agreed_cmos.size() <= cmos_words + kRoomRosterWords) {
        g_menu_status = "The host's game settings could not be read.";
        return false;
    }
    // the rollback machine: same program image, same (host's) CMOS
    g_net.mr = std::make_unique<Machine>();
    g_net.mr->bonus_skip_enabled = g_enhanced;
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
    if (g_m.static_revision && g_m.enhanced == g_net.mr->enhanced &&
        g_m.prog == g_net.mr->prog && g_m.gfx == g_net.mr->gfx &&
        g_m.enhanced_data == g_net.mr->enhanced_data) {
        // Share the same static_revision so character::gfx/rom_frame and install_companion_assets
        // do not thrash their static caches between g_m and g_net.mr each online frame.
        g_net.mr->static_revision = g_m.static_revision;
    }
    g_net.runner = std::make_unique<stv::net::FrameRunner>(*g_net.mr);
    g_net.runner->before_step = [] {
        if (g_net.mr) {
            apply_characters(*g_net.mr);
            install_companion_assets(*g_net.mr);
        }
    };
    g_net.runner->start();
    sync_variant_state();
    // Drop-in: start both machines from the host's live game.
    if (agreed_cmos.size() > cmos_words) {
        std::vector<u8> snapshot, main;
        if (!extract_snapshot(agreed_cmos, cmos_words, snapshot) || !snapshot_main(snapshot, main) ||
            !g_net.runner->load(main, g_net.live_base)) {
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
        g_net.played = g_net.live_base;
        g_net.auto_join = !g_net.live || !g_net.host;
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
    if (!resume_host) {
        g_m.cmos = boot_cmos;
        g_proof.begin(g_enhanced, boot_cmos);
        g_service_changed = false;
        g_variants_disabled_run = false;
        g_boot_adjustments_valid = false;
        g_run_kills.reset();
        g_prev_run_kills = {};
        // Both machines of both peers start frame 0 with the room's roster; the proof names it.
        for (Machine* m : {&g_m, g_net.mr.get()}) {
            stv::gsp::companions_clear_config(*m);
            stv::gsp::companions_apply_roster(*m, room_roster);
            m->difficulty = room_difficulty;
        }
        g_difficulty = room_difficulty;
        g_companion_run = {};
        g_proof.setup(room_difficulty, stv::net::companion_roster_bytes(g_m));
        int room_companions = 0;
        for (const auto& c : room_roster) room_companions += c.enabled ? 1 : 0;
        if (room_companions || room_difficulty) {   // both players see what the room plays
            g_toast = std::string("THIS ROOM PLAYS ") + stv::gsp::difficulty_name(room_difficulty);
            if (room_companions) g_toast += " WITH " + std::to_string(room_companions) + (room_companions == 1 ? " AI COMPANION" : " AI COMPANIONS");
            g_toast_until = GetTickCount64() + 5000;
        }
    }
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
                g_proof.add(p1, p2, before ? std::optional<u16>(agreed_cmos[i+6]) : std::nullopt);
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
    std::vector<stv::net::Transport*> links;
    if (g_net.udp) links.push_back(g_net.udp.get());
    g_net.session = std::make_unique<stv::net::RollbackSession>(*g_net.runner, links, g_net.seat, g_net.players);
    if (g_net.live) {
        g_net.session->open_live(g_net.live_cookie, g_net.live_epoch);
        g_net.initial_catchup = !g_net.host && g_net.live_base != 0;
        if (g_net.host && !g_lobby) {
            for (int i = 0; i < g_net.hub->guests(); ++i) {
                auto& a = g_net.arrivals[std::size_t(i)];
                g_net.session->attach(i+2, g_net.hub->guest(i), 0, a.cookie);
                a.attached = true;
            }
            g_net.hub->allow_walkins(g_net.capacity-1);
        }
    }
    g_net.session->on_confirmed = [](u32 f, u32 h) {
        if (g_net.live && f % 30 == 0 && !frontend_report_path().empty())
            frontend_event("live_checkpoint", f, std::to_string(h));
        if (!g_net.exit_after || f + 1 == g_net.exit_after) g_net.last_hash = h;
        if (g_net.checkpoint_audit && f < g_net.exit_after && f % stv::net::RollbackSession::kHashEvery == 0)
            g_net.periodic_hashes.emplace_back(f, h);
    };
    g_net.session->on_desync = [](u32 f, u32, u32) {
        frontend_event("net_desync", f);
        if (g_net.first_desync_frame == ~0u) g_net.first_desync_frame = f;
        g_status = "Online game: players fell out of sync at frame " + std::to_string(f) + "; resynchronising from the host";
        InvalidateRect(g_wnd, nullptr, FALSE);
    };
    // RollbackSession has already restored the predicted/displayed FrameRunner.
    // Its main-only snapshot cannot restore the coupled confirmed-audio owner.
    g_net.session->on_resync = [](u32 base, const std::vector<u8>&) {
        g_proof.taint();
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

// Each transfer owns its immutable image. Only the arriving PC waits for it.
// Losing a transfer releases its reservation without touching any other link.
void service_live_seats() {
    auto* hub = g_net.hub.get();
    auto& session = *g_net.session;
    const auto now = GetTickCount64();
    const auto mask = session.live_layout();
    unsigned pads = 0;
    for (int k = 0; k < 2; ++k) {
        const unsigned bit = 4u << k;
        const bool playing = g_m.xplayers.p[k].joined || g_net.mr->xplayers.p[k].joined;
        // A departed guest's player leaves on the next played frame. While the host is paused
        // that frame waits, and the seat is not one of the host's own controllers meanwhile.
        if (!playing) g_net.vacated &= ~bit;
        if (!(mask & bit) && playing && !(g_net.vacated & bit)) pads |= bit;
    }
    session.reserve_pads(pads);
    if (g_lobby) g_lobby->reserve_pads(pads);
    else if (hub) hub->allow_walkins(g_net.capacity-1, pads);
    const auto guests = g_lobby ? g_lobby->live_guests() : std::vector<stv::net::LobbyHandoff::Guest>{};
    if (hub) hub->pump();
    const int slots = hub ? hub->guests() : int(g_net.arrivals.size());
    for (int i = 0; i < slots; ++i) {
        const int seat = i+2;
        auto& a = g_net.arrivals[std::size_t(i)];
        const auto match = std::find_if(guests.begin(), guests.end(), [=](const auto& g) { return int(g.seat) == seat; });
        const u64 id = match != guests.end() ? match->node_id : 0;
        auto release = [&]() {
            if (a.attached) {
                session.detach(seat);
                g_net.vacated |= 1u << (seat-1);
                frontend_event("player_dropped", unsigned(seat), a.name);
                g_toast = a.name + " LEFT THE SHOW"; g_toast_until = now + 3000;
            }
            a = {};
            if (hub) hub->replace(i);
        };
        if (g_lobby && (a.id != id || (id && a.membership != match->membership))) {
            release();
            if (id) {
                a.id = id; a.membership = match->membership; a.name = match->name; a.started = now;
                if (hub) hub->replace(i, {match->ip, g_online_room ? u16(0) : match->game_port, id});
            }
        }
#if STV_HAS_EOS
        // A returning user can claim a lower seat in the same tick that
        // releases their old route. Retry once that slot has been processed.
        if (!hub && id && !a.epic) a.epic = g_epic.transport(*g_lobby, *match);
#endif
        if (a.attached) {
            for (int j = 0; j < session.peer_count(); ++j) {
                if (session.peer_player(j) != seat) continue;
                // Silent for ten seconds, or holding every other PC in an unfinished repair.
                if (session.pumps() - session.peer_last_receive(j) < 550 && !session.repair_stalled(j)) continue;
                if (g_lobby) g_lobby->release(unsigned(seat));
                release();
                break;
            }
            continue;
        }
        if (a.started && now - a.started > 45000) {
            if (g_lobby) g_lobby->release(unsigned(seat));
            release();
            continue;
        }
        auto* link = hub && hub->admitted(i) ? &hub->guest(i) : a.epic.get();
        if (!link || session.resyncing() || !g_started) continue;
        if (!a.transfer) {
            if (!a.started) a.started = now;
            if (a.name.empty()) a.name = "Player " + std::to_string(seat);
            a.cookie = now * 4 + u64(i+1);
            a.image = g_m.cmos;
            append_snapshot(a.image, coupled_snapshot());
            a.transfer = std::make_unique<stv::net::Handshake>(true, stv::net::fingerprint(g_m), a.image, true);
            a.transfer->set_guest_id(a.id);
            a.transfer->set_seat(seat, 4);
            a.transfer->set_live(g_net.played, a.cookie, session.epoch());
            frontend_event("seat_transfer", g_net.played, a.name);
        }
        const auto state = a.transfer->step(*link);
        if (state == stv::net::Handshake::State::Failed || (pads & (2u << i)) ||
            a.transfer->epoch() != session.epoch()) {
            if (g_lobby) g_lobby->release(unsigned(seat));
            release();
        } else if (state == stv::net::Handshake::State::Ready) {
            const bool first = !session.peer_count();
            session.attach(seat, *link, a.transfer->base(), a.cookie);
            a.transfer.reset(); std::vector<u16>().swap(a.image);
            a.attached = true;
            frontend_event("seat_connected", g_net.played, a.name);
            g_toast = a.name + " JOINED AS PLAYER " + std::to_string(seat);
            g_toast_until = now + 3000;
            if (first && g_lobby && game_scene_state(g_m) == 0x30) g_net.auto_join = true;
        }
    }
}

// One frame of online play: advance the rollback machine with this PC's input,
// exchange inputs, then play every newly confirmed frame on the sound machine.
void net_tick(bool audio, bool& output_was_paused) {
    if (g_net.ended) return;
    auto& s = *g_net.session;
    if (g_net.live && g_net.host) service_live_seats();
    // A guest entering the disconnect menu must not pause the room.
    s.set_paused((g_paused || g_menu) && (!g_net.live || g_net.host));
    const bool catching = g_net.initial_catchup;
    const auto step = [&s] {
        // Only the frames before this player arrived are neutral. After a short hitch the
        // frames it catches up on still carry the controls being held.
        const u32 f = s.frame();
        const stv::net::PlayerInput local = g_net.initial_catchup ? 0
            : !g_net.script.empty() ? (f < g_net.script.size() ? g_net.script[f] : 0) : local_player_input();
        if (!s.tick(local)) return false;
        // Pauses, resyncs and stalls consume no inputs. Count only submitted
        // frames so they cannot swallow the coin, release or START edges.
        if (g_net.joining && !g_net.initial_catchup && ++g_net.join_frame >= 120 * 15) g_net.joining = false;
        return true;
    };
    for (int i = 0; i < 5 && s.catching_up(); ++i)
        if (!step()) break;
    if (catching && !s.catching_up()) {
        g_net.initial_catchup = false;
        frontend_event("seat_caught_up", s.frame(), std::to_string(g_net.seat));
    }
    if (step()) ++g_simulation_steps;
    const bool paused = g_paused || g_menu || s.paused_by_peer();
    sync_audio_pause(paused, output_was_paused);
    observe_confirmed_resync();
    while (g_net.played < s.confirmed()) {
        observe_confirmed_resync();
        stv::net::PlayerInput p1, p2;
        s.confirmed_inputs(g_net.played, p1, p2);
        const u32 playing = g_net.played;
        if (const unsigned drops = s.dropped(playing)) {
            for (int p = 1; p < 4; ++p) if (drops & (1u << p)) stv::host::drop_player(g_m, p);
            g_proof.taint();
        }
        if (g_net.audio_audit.enabled) g_net.audio_audit.begin_frame(playing, s.confirmed(), g_pcm.size());
        // Apply confirmed inputs inside g_m.on_vblank at the exact vblank cycle
        // before CoScheduler::start_slice() executes the post-vblank ISR,
        // matching FrameRunner (g_net.mr) so audio never diverges from video.
        if (g_m.xplayers.any_joined && g_proof.valid()) g_proof.taint();   // as record_local_frame
        g_proof.add(stv::net::primary_input(p1), stv::net::primary_input(p2), std::nullopt);
        g_vblank_p1 = p1; g_vblank_p2 = p2; g_vblank_inputs_pending = true;
        run_one_frame();                       // to vblank 'played'
        g_vblank_inputs_pending = false;
        if (g_lobby && g_net.host) record_room_frame(p1,p2);
        ++g_net.played;
        if (g_frame_done && !g_lbr.active()) leaderboard_after_frame();
        const bool accepted = audio && g_audio.ok() && !catching;
        if (!catching) deliver_audio(accepted);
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
    const auto silent_ticks = g_net.live && g_net.host ? 0 : s.pumps() - s.last_receive_tick();
    // Lobby keepalives travel on a separate port. A dead game route can
    // otherwise hold every seat forever even though discovery is healthy.
    if (!g_net.exit_after && s.confirmed() && silent_ticks >= stv::net::Lobby::kPlayingExpiryMs * 55 / 1000)
        g_disconnect_requested = true;
    if (silent_ticks > 5 * 55) {
        g_status = g_net.players > 2 ? "Online game: no data from a player's PC for 5 seconds; waiting for the connection to come back"
                                     : "Online game: no data from the other player for 5 seconds; waiting for the connection to come back";
        InvalidateRect(g_wnd, nullptr, FALSE);
    } else if (s.paused_by_peer()) {
        g_status = g_net.players > 2 ? "Online game: paused by another player" : "Online game: paused by the other player";
        InvalidateRect(g_wnd, nullptr, FALSE);
    } else if (!g_net.ended && g_status.rfind("Online game: ", 0) == 0 && g_status.find("stopped") == std::string::npos) {
        g_status.clear();
        InvalidateRect(g_wnd, nullptr, FALSE);
    }
    // A star host relays the others' inputs: scripted runs end once every guest has confirmed too.
    bool guests_done = true;
    if (g_net.live && g_net.host)
        for (int i = 0; i < s.peer_count(); ++i) guests_done = guests_done && s.peer_confirmed(i) >= g_net.exit_after;
    if (g_net.live && g_net.host && s.pumps() - s.last_receive_tick() > 3 * 55) guests_done = true;
    if (g_net.exit_after && s.confirmed() >= g_net.exit_after && guests_done) {
        if (!g_net.host) for (int i = 0; i < 3; ++i) s.pump();   // report the final confirmation to the host
        net_report("frames");
        g_net.ended = true;
        PostQuitMessage(0);
    }
}

// the enhanced profile keeps its own CMOS (high scores and audits differ from the original game)
std::wstring cmos_path() { return g_data_dir + (g_enhanced ? L"\\cmos-l8-16x9.bin" : L"\\cmos-l8.bin"); }
std::wstring profile_cmos_path(bool enhanced) { return g_data_dir + (enhanced ? L"\\cmos-l8-16x9.bin" : L"\\cmos-l8.bin"); }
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
    if (loaded == stv::host::SettingsLoad::Invalid) {
        g_menu_status = error + "; using defaults.";
        // The next save replaces the file: keep the unreadable one (lifetime kills, names) beside it.
        std::error_code ec;
        std::filesystem::copy_file(preferences_path(), std::filesystem::path(g_data_dir) / L"pc-settings.cfg.bad",
                                   std::filesystem::copy_options::overwrite_existing, ec);
    }
    g_settings_first_run = loaded != stv::host::SettingsLoad::Loaded;
    // A saved character id from another build may not exist here: fall back to the
    // contestant so the select screen, STYLE row and cycling all agree with the art.
    for (auto& c : g_settings.character) if (!stv::host::character::valid(c)) c = 0;
    for (auto& c : g_settings.companions) if (!stv::host::character::valid(c.character)) c.character = 0;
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
    else g_char_kills_dirty = false;
}

stv::host::PcMenuContext menu_context() {
    stv::host::PcMenuContext context;
    context.online = g_net.on;
    context.public_host = g_epic_room && g_lobby && g_lobby->hosting();
    context.title_options = g_title_submenu;
    context.service_ready = stv::host::service::ready(g_m.cmos);
#if !defined(STV_PLAYER_RELEASE) || !STV_PLAYER_RELEASE
    context.development_profile_chooser = false;
#endif
    context.gpu_effects = g_settings.filter >= 4 && !g_settings.native_grid();   // as ResidentEffects draws them
    context.combat_feedback = g_settings.combat_feedback != 0;
    context.reduce_shake = g_settings.reduce_shake;
    context.reduce_flashing = g_settings.reduce_flashing;
    context.reduce_motion = g_settings.reduce_motion;
    context.set_available(stv::host::PcMenuItem::Vsync, g_dwm_flush != nullptr || g_settings.unlocked_fps);
    context.set_available(stv::host::PcMenuItem::WindowScale, !g_fullscreen);
    // DXR traces actor shadows itself and the renderer disables the 2.5D contact pass.
    context.set_available(stv::host::PcMenuItem::ContactShadows, !g_settings.hardware_rt || g_settings.native_grid());
    context.set_available(stv::host::PcMenuItem::RtBounce, g_settings.hardware_rt);
    context.set_available(stv::host::PcMenuItem::VolumetricLight, g_settings.hardware_rt);
    const bool in_room = g_lobby && g_lobby->state() != stv::net::LobbyState::Idle &&
                         g_lobby->state() != stv::net::LobbyState::Searching;
    if (context.public_host) {
        using I=stv::host::PcMenuItem;
        for (auto item : {I::Connections,I::PublicHost,I::PublicBrowser}) context.set_available(item,false);
    }
    context.set_available(stv::host::PcMenuItem::WeaponVariants, g_enhanced || g_title_submenu);
    context.set_available(stv::host::PcMenuItem::VariantNotify, g_enhanced);   // variants exist only in Widescreen
    for (auto item : {stv::host::PcMenuItem::ScorePopups, stv::host::PcMenuItem::Announcer, stv::host::PcMenuItem::ItemNames,
                      stv::host::PcMenuItem::PlayerMarker, stv::host::PcMenuItem::RoomClearShow,
                      stv::host::PcMenuItem::PrizeBursts, stv::host::PcMenuItem::InstantReplay})
        context.set_available(item, g_enhanced);   // the game show is Widescreen only
    context.set_available(stv::host::PcMenuItem::PixelRimIntensity, g_enhanced && g_settings.player_marker == 4);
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

CompanionOwner companion_owner() {
    if (!g_enhanced || !g_m.enhanced) return CompanionOwner::None;
    return g_net.on || g_lbr.active() ? CompanionOwner::Machine : CompanionOwner::Settings;
}

// The Widescreen difficulty in force. Local play: the PLAY setup's choice. A room plays its
// host's (given to both machines at the start, or carried by a drop-in snapshot) and a
// leaderboard replay its recording's; Classic 4:3 has none.
void apply_difficulty(Machine& m) {
    if (g_lbr.active()) return;
    if (!g_enhanced || !m.enhanced) { m.difficulty = 0; return; }
    if (g_net.on) g_difficulty = m.difficulty;   // kept if the room later continues solo
    else m.difficulty = g_difficulty;
}

// Weapon variants are part of the ranked Widescreen rules (ruleset 4+): online
// netplay, leaderboard replay playback and scripted test runs always use
// kWidescreenVariantMode; offline local Widescreen follows the Options > Game
// toggle (default on; turning it off taints the run's replay proof / unranked).
void sync_variant_state() {
    const bool wide_live = g_enhanced && g_m.enhanced;
    const bool forced_on = g_net.on || g_lbr.active() || scripted_run();
    const bool allowed = wide_live && (forced_on || g_settings.weapon_variants);
    const std::uint8_t mode = allowed ? stv::gsp::kWidescreenVariantMode : std::uint8_t(0);
    if (wide_live && !forced_on && !g_settings.weapon_variants) {
        g_variants_disabled_run = true;
        g_proof.taint();
    }
    if (g_m.variant_mode != mode) {
        g_m.variant_mode = mode;
        if (!mode) {
            g_m.variants = {};
            stv::gsp::turrets_reset(g_m);
            g_variant_toasts.clear();
        }
    }
    if (g_net.mr) g_net.mr->variant_mode = g_net.mr->enhanced ? stv::gsp::kWidescreenVariantMode : std::uint8_t(0);
    if (allowed) {
        if (!g_m.on_variant_pickup)
            g_m.on_variant_pickup = [](int player, std::uint16_t variant) {
                if (g_m.skip_pixels) return;
                // The top pickup card is retired: the effect plate under the player names it.
                // The fanfare grows with the item's tier (retail, Normal .. Ultra).
                g_show.item_pickup(player, variant);
                g_pickup_chime.trigger(stv::gsp::pickup_tier(variant));
                if (!g_net.on && !g_lbr.active()) g_achievements.pickup(g_m, player, variant);
                if (g_pending_pickup_bursts.size() < 8u && g_m.ram.size() > 0x29u) {
                    const int cam_x = int(s16(g_m.ram[0x28u])), cam_y = int(s16(g_m.ram[0x29u]));
                    const auto pivot = stv::host::crosshair::torso_pivot(g_m.ram, player & 1, cam_x, cam_y);
                    if (pivot.valid) {
                        if (variant >= 1u && variant < std::uint16_t(stv::gsp::Variant::Count)) {
                            const auto meta = classify_variant_fx(variant);
                            g_pending_pickup_bursts.push_back({float(pivot.x), float(pivot.y), meta.tier, meta.element, meta.color, true, variant});
                        } else {
                            g_pending_pickup_bursts.push_back({float(pivot.x), float(pivot.y), 1, stv::host::EffectElement::Gold, 0xffd84au, true, variant});
                        }
                    }
                }
            };
    } else if (g_m.on_variant_pickup) {
        g_m.on_variant_pickup = {};
    }
}

void load_cmos() {
    if (scripted_run()) return;
    g_bg_io.flush();
    g_last_saved_cmos_valid = false;
    const std::wstring path = cmos_path();
    FILE* f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"rb") != 0 || !f) return;
    std::vector<u16> tmp(g_m.cmos.size());
    if (std::fread(tmp.data(), 2, tmp.size(), f) == tmp.size()) {
        g_m.cmos = tmp;
        g_last_saved_cmos_path = path;
        g_last_saved_cmos_hash = cmos_hash(g_m.cmos);
        g_last_saved_cmos_size = g_m.cmos.size();
        g_last_saved_cmos_valid = true;
    }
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
stv::host::GlobalLeaderboardFeed g_lb_feed;
rl::lb::Client g_lb_client;
std::array<stv::host::ArcadeScoreWatch,2> g_lb_watch;
std::uint64_t g_lb_revision = 0;
std::uint64_t g_lb_feed_revision = 0;
ULONGLONG g_lb_feed_poll_at = 0;
ULONGLONG g_lb_repaint_at = 0;
std::int64_t lb_now() { return std::int64_t(std::time(nullptr)); }
// STV_LEADERBOARD_TEST=1 lets a scripted replay (fresh power-on CMOS, never
// saved) exercise the real capture/upload path; point it at a test server.
bool g_lb_scripted_test = false;
void start_leaderboard(bool automated) {
    g_global_lb.sprite = [](HDC dc, int c, RECT box, bool) { g_lb_sprites.draw(dc, g_m, c, box); };
    g_global_lb.character_name = [](int c) -> const char* {
        return stv::host::character::valid(c) ? stv::host::character::name(c) : nullptr;
    };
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
    g_lb_feed.reset(lb_now());
    g_lb_feed_revision = 0;
    g_lb_feed_poll_at = 0;
    if (!g_lb_client.start(config)) write_player_log("Global leaderboard client could not start.");
}
// Options > Service changes the original operator adjustments exactly as the
// arcade's own service menu does (service_adjust.hpp), in the running machine
// and in the other profile's saved CMOS, so arcade and widescreen share them.
// A profile whose CMOS the game has not initialised yet (never booted or
// factory-cleared) receives the values once its boot has written defaults.
// Any change after power-on makes this run's scores unranked (g_service_changed).
struct ServicePending {
    std::array<std::uint32_t, stv::host::kAdjustmentCount> values{};
    std::array<std::uint8_t, 2> pending{};   // [arcade, widescreen]
};
std::wstring service_pending_path() { return g_data_dir + L"\\service-adjust.bin"; }
bool read_service_pending(ServicePending& p) {
    FILE* f = nullptr;
    if (_wfopen_s(&f, service_pending_path().c_str(), L"rb") != 0 || !f) return false;
    const bool ok = std::fread(&p, sizeof p, 1, f) == 1;
    std::fclose(f);
    return ok;
}
void write_service_pending(const ServicePending& p) {
    const std::wstring tmp = service_pending_path() + L".tmp";
    FILE* f = nullptr;
    if (_wfopen_s(&f, tmp.c_str(), L"wb") != 0 || !f) return;
    bool ok = std::fwrite(&p, sizeof p, 1, f) == 1;
    ok = std::fclose(f) == 0 && ok;
    if (ok) MoveFileExW(tmp.c_str(), service_pending_path().c_str(), MOVEFILE_REPLACE_EXISTING);
}
// Replays every Service row in menu order (pricing first, as LD_CTAB then the
// custom pricing rows) so the original side effects happen in the same order.
bool apply_service_values(std::vector<u16>& cmos, const std::array<std::uint32_t, stv::host::kAdjustmentCount>& values) {
    bool changed = false;
    for (const auto& a : stv::host::service::kAdjusts) changed |= stv::host::service::set(cmos, a, values[a.number]);
    return changed;
}
void service_changed_live() {
    g_service_changed = true;
    g_proof.taint();
    save_cmos();
}
// Shown once per entry into Options > Service, the first time a change leaves
// the settings away from the retail factory values (build_board_view re-arms it).
// Blocks menu navigation behind it until dismissed with A / B / Enter / Esc / Space.
bool g_service_warned = false;
bool g_service_warning_open = false;
void service_warn_if_unranked() {
    if (g_service_warned || stv::host::non_default_adjustments(g_m.cmos).empty()) return;
    g_service_warned = true;
    g_service_warning_open = true;
}
// Copies the running machine's Service values to the other profile's saved CMOS
// (or marks them pending until that profile has booted).
void service_store_and_propagate(bool factory);
void apply_service_adjust(stv::host::PcMenuItem item, int delta) {
    namespace sv = stv::host::service;
    const auto index = std::size_t(item) - std::size_t(stv::host::PcMenuItem::ServicePricing);
    if (index >= sv::kAdjusts.size() || g_net.on || !sv::ready(g_m.cmos)) return;
    if (!sv::step(g_m.cmos, sv::kAdjusts[index], delta ? delta : 1)) return;
    service_changed_live();
    service_warn_if_unranked();
    if (!scripted_run()) service_store_and_propagate(false);
}
// Options > Service "Restore factory settings": both profiles back to the retail
// factory adjustments. A run that already changed them stays unranked until the
// next power-on (its replay proof is tainted).
void apply_service_factory_reset() {
    namespace sv = stv::host::service;
    if (g_net.on || !sv::ready(g_m.cmos)) return;
    const bool changed = sv::factory_reset(g_m.cmos);
    if (changed) service_changed_live();
    if (!scripted_run()) service_store_and_propagate(true);
    g_service_warned = false;
    g_service_warning_open = false;
    g_menu_status = !changed && !g_service_changed ? "ALREADY AT FACTORY SETTINGS / SCORES ARE RANKED"
                  : "FACTORY SETTINGS RESTORED / SCORES RANK AGAIN AFTER RESTART GAME";
}
void service_store_and_propagate(bool factory) {
    namespace sv = stv::host::service;
    ServicePending p;
    read_service_pending(p);
    for (std::size_t i = 0; i < p.values.size(); ++i) p.values[i] = sv::get(g_m.cmos, std::uint8_t(i));
    p.pending[g_enhanced ? 1 : 0] = 0;
    const bool other_enhanced = !g_enhanced;
    const std::wstring other = profile_cmos_path(other_enhanced);
    std::vector<u16> image(g_m.cmos.size());
    FILE* f = nullptr;
    bool loaded = false;
    if (_wfopen_s(&f, other.c_str(), L"rb") == 0 && f) {
        loaded = std::fread(image.data(), 2, image.size(), f) == image.size();
        std::fclose(f);
    }
    if (loaded && sv::ready(image)) {
        if (factory ? sv::factory_reset(image) : apply_service_values(image, p.values)) {
            const std::wstring tmp = other + L".tmp";
            bool ok = _wfopen_s(&f, tmp.c_str(), L"wb") == 0 && f;
            if (ok) { ok = std::fwrite(image.data(), 2, image.size(), f) == image.size(); ok = std::fclose(f) == 0 && ok; }
            if (ok) MoveFileExW(tmp.c_str(), other.c_str(), MOVEFILE_REPLACE_EXISTING);
            p.pending[other_enhanced ? 1 : 0] = ok ? 0 : 1;
        } else {
            p.pending[other_enhanced ? 1 : 0] = 0;
        }
    } else {
        p.pending[other_enhanced ? 1 : 0] = 1;
    }
    write_service_pending(p);
}
// Delivers Service values to a profile that was not initialised when they changed,
// and detects live operator-adjustment changes made inside the retail F2 service menu.
void service_after_frame() {
    static u64 checked_reset = ~u64(0);
    if (g_net.on || g_lbr.active() || scripted_run() || !stv::host::service::ready(g_m.cmos)) return;
    if (checked_reset != g_machine_resets) {
        checked_reset = g_machine_resets;
        ServicePending p;
        if (read_service_pending(p) && p.pending[g_enhanced ? 1 : 0]) {
            if (apply_service_values(g_m.cmos, p.values)) service_changed_live();
            p.pending[g_enhanced ? 1 : 0] = 0;
            write_service_pending(p);
        }
    }
    if (!g_boot_adjustments_valid) {
        for (std::size_t i = 0; i < g_boot_adjustments.size(); ++i)
            g_boot_adjustments[i] = stv::host::service::get(g_m.cmos, std::uint8_t(i));
        g_boot_adjustments_valid = true;
        return;
    }
    if (!g_service_changed) {
        if (game_scene_state(g_m) != 0x40 && (g_m.frame_number % 60) != 0) return;
        for (std::size_t i = 0; i < stv::host::kAdjustmentCount; ++i) {
            if (!stv::host::kAdjustmentNames[i]) continue;
            if (stv::host::service::get(g_m.cmos, std::uint8_t(i)) != g_boot_adjustments[i]) {
                service_changed_live();
                break;
            }
        }
    }
}

void leaderboard_after_frame() {
    if (!g_lb_client.started() || g_lbr.active() || (scripted_run() && !g_lb_scripted_test) || g_m.frame_number % 30) return;
    if (g_net.on && !g_net.host) return;   // host owns the shared CMOS and unbroken power-on replay proof
    const auto fresh = g_lb_watch[g_enhanced ? 1 : 0].update(g_m.cmos);   // one retail table per profile
    if (fresh.empty()) return;
    // One board per profile. A Widescreen score carries its game's difficulty and AI companion
    // count (packed with the deaths); the replay verifier judges the same tag from the proof.
    const int board = stv::host::leaderboard_board_for(g_enhanced);
    // Ranked scores need the retail factory operator adjustments (difficulty,
    // lives, pricing...). A changed setting keeps the local table entry but is
    // not submitted, and the player is told why.
    if (g_service_changed) {
        write_player_log("Leaderboard: score not submitted; Service settings changed during this run.");
        g_toast = "SCORE NOT RANKED: SERVICE SETTINGS CHANGED THIS RUN";
        g_toast_until = GetTickCount64() + 8000;
        return;
    }
    if (g_enhanced && (g_variants_disabled_run || !g_settings.weapon_variants)) {
        write_player_log("Leaderboard: score not submitted; 325 powerups & weapons disabled during this run.");
        g_toast = "SCORE NOT RANKED: 325 POWERUPS & WEAPONS OFF";
        g_toast_until = GetTickCount64() + 8000;
        return;
    }
    if (g_enhanced && g_run_kills.extra_players()) {
        write_player_log("Leaderboard: score not submitted; players 3/4 joined this run.");
        g_toast = "SCORE NOT RANKED: PLAYERS 3/4 JOINED THIS RUN";
        g_toast_until = GetTickCount64() + 8000;
        return;
    }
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
    // The proof also names each player's character and outfit (shown by its playback).
    g_proof.set_players({std::uint8_t(player_character(0)), std::uint8_t(player_character(1))},
                        {std::uint8_t(std::clamp(player_outfit(0), 0, 255)), std::uint8_t(std::clamp(player_outfit(1), 0, 255))});
    const auto proof = g_proof.encode(stv::host::kMaxReplayBytes);
    if (proof.empty()) write_player_log("Leaderboard: this run cannot be attached as a replay proof.");
    for (const auto& score : fresh) {
        // The entry's player is the one whose last score it is; that player's kills, deaths and character.
        const auto stats = g_run_kills.stats_for_score(score.score);
        const int character = stats ? player_character(stats->player) : -1;
        const int kills = stats ? int(std::min<std::uint32_t>(stats->kills, 9'999'999u)) : -1;
        int deaths = stats ? int(std::min<std::uint32_t>(stats->deaths, 99'999u)) : -1;
        if (stats && g_enhanced) deaths = stv::host::leaderboard_pack_deaths(deaths, g_companion_run.difficulty, g_companion_run.count);
        g_lb_client.submit(stv::host::kLeaderboardBoards[board], score.name, score.score, proof, kills, character,
                           stv::host::adjustment_text(g_m.cmos), deaths);
    }
}
// ---------------------------------------------------------------- leaderboard replays
// REPLAY on a leaderboard row downloads that run's proof, then plays the whole recorded game on
// this player's own coupled machine: everything before the scored game (boot, attract, earlier
// games) is cued unseen behind the board, then the game plays at the arcade rate with its
// recorded controls. Only START works during playback (CONTINUE / WATCH AGAIN / EXIT REPLAY).
// The player's own CMOS is saved first and restored by a fresh power-on afterwards.
std::uint64_t g_lbr_wanted = 0;        // replay id being downloaded
int g_lbr_board = 0;                   // board the row was on (0 arcade, 1 widescreen, 2 companions)
rl::lb::Row g_lbr_row;
bool g_lbr_launch = false;             // cueing behind the board until the shown part
bool g_lbr_saved_enhanced = false;
ULONGLONG g_lbr_note_until = 0, g_lbr_repaint = 0;
// Coupled machine at the cue point (taken the first time the cue completes): WATCH AGAIN loads
// it instead of re-simulating everything from power-on, so a restart is instant however long
// the recording's lead-up (earlier games, attract) was. Local only, never part of a proof.
std::vector<u8> g_lbr_cue_snapshot;
struct ReplayBookmark {
    stv::host::ReplayPlayback::Cursor cursor;
    std::vector<u8> snapshot;
    bool chapter = false;              // taken where a room began (kept longer than rolling ones)
};
constexpr std::size_t kMaxReplayBookmarks = 24;
std::deque<ReplayBookmark> g_lbr_bookmarks;   // ascending by frame; valid for the whole replay (it is deterministic)
std::size_t g_lbr_chapters_marked = 0; // room chapters that already have a bookmark
u64 g_lbr_seek_from = 0;               // where the current seek started (progress display)
bool g_lbr_step_one = false;           // single-frame advance while paused
std::string g_lbr_flash;               // brief broadcast action badge ("4X", "-10S", "PAUSED")
ULONGLONG g_lbr_flash_until = 0;
double g_lbr_cue_ms = 0.0;             // wall time of the last power-on cue (automation report)
u64 g_lbr_restart_at = 0;              // automation: shown frames before a WATCH AGAIN

void replay_note(std::string text) {
    g_global_lb.replay_note = std::move(text);
    g_lbr_note_until = GetTickCount64() + 4500;
    if (g_wnd) InvalidateRect(g_wnd, nullptr, FALSE);
}

void replay_flash(std::string text) {
    g_lbr_flash = std::move(text);
    g_lbr_flash_until = GetTickCount64() + 1400;
    if (g_wnd) InvalidateRect(g_wnd, nullptr, FALSE);
}

void cancel_leaderboard_replay_download() {
    if (!g_lbr_wanted) return;
    g_lbr_wanted = 0;
    g_global_lb.replay_busy = 0;
    g_global_lb.replay_progress = -1.0;
    replay_note("REPLAY CANCELLED");
}

void request_leaderboard_replay(const rl::lb::Row& row) {
    if (g_lbr.active() || g_lbr_wanted) return;
    if (!row.replay_id) {
        if (g_global_lb.archived_replay(row.rank)) {
            replay_note("NEEDS " + stv::host::leaderboard_version_text(row.version));
            return;
        }
        replay_note(row.character < 0 ? "NO REPLAY - RUN FROM AN EARLIER VERSION" : "NO REPLAY STORED FOR THIS RUN");
        return;
    }
    if (g_net.on || g_host_solo) { replay_note("REPLAYS PLAY OFFLINE ONLY"); return; }
    g_lbr_row = row;
    g_lbr_board = g_global_lb.nav.board;
    g_lbr_wanted = row.replay_id;
    g_global_lb.replay_busy = row.replay_id;
    g_global_lb.replay_progress = -1.0;
    g_global_lb.replay_note.clear();
    g_lb_client.request_replay(row.replay_id);
}

// One recorded frame on the coupled machine, its controls applied where the original run
// sampled them (local play before the frame, scripted/vblank frames at the vblank). Returns
// false once the recording has ended.
bool replay_frame(bool unseen) {
    stv::host::ReplayProof::Segment s;
    if (!g_lbr.next(s)) return false;
    // The recorded difficulty and AI companion roster for this frame, given to the machine where the run did.
    stv::net::apply_setup(g_m, g_lbr.setup());
    g_m.skip_pixels = unseen;
    if (s.before) {
        stv::net::apply_inputs(g_m, s.p1, s.p2);
        g_m.ports[1] = s.switches;
        run_one_frame();
    } else {
        g_vblank_p1 = s.p1; g_vblank_p2 = s.p2; g_vblank_inputs_pending = true;
        run_one_frame();
        g_vblank_inputs_pending = false;
    }
    g_m.skip_pixels = false;
    if (unseen) g_pcm.clear();
    // Room chapters for the timeline and PREVIOUS / NEXT ROOM (WAVES circuit and wave words).
    if (stv::gsp::game_scene_state(g_m) == 0x10) g_lbr.note_room(int(g_m.rw(0x010eb610u)), int(g_m.rw(0x010eb630u)));
    return true;
}

// Power-on with the recorded boot CMOS and rules; the board stays up while the run cues.
bool restart_replay_machine() {
    g_lbr.rewind();
    g_lbr_cue_ms = 0.0;
    if (!reset_coupled_game(false)) return false;
    g_m.cmos = g_lbr.proof().boot_cmos;   // nothing has run yet: the boot reads this image
    g_proof.taint();
    g_run_kills.reset();
    g_prev_run_kills = {};
    return true;
}

// WATCH AGAIN from the cue-point snapshot; false leaves a power-on restart to the caller.
bool resume_replay_cue_point() {
    if (g_lbr_cue_snapshot.empty() || !g_lbr.has_cue_point()) return false;
    g_lbr.end_seek();
    if (!load_coupled_snapshot(g_lbr_cue_snapshot) || !g_lbr.seek_cue_point()) {
        g_lbr_cue_snapshot.clear();
        return false;
    }
    g_lbr_step_one = false;
    g_vblank_inputs_pending = false;
    g_frame_done = false;
    clear_show_overlays();
    g_run_kills.reset();
    g_prev_run_kills = {};
    (void)g_audio.discard_pending();
    return true;
}

// Snapshots for seeking: a rolling one every ~10 seconds and one where each room begins. They
// stay valid for the whole replay (it is deterministic), so a later rewind keeps the ones ahead.
void record_replay_bookmark() {
    if (!g_lbr.active() || g_lbr.cueing() || !g_started) return;
    const u64 f = g_lbr.frame();
    const bool chapter = g_lbr.chapters().size() > g_lbr_chapters_marked;
    if (chapter) g_lbr_chapters_marked = g_lbr.chapters().size();
    auto at = g_lbr_bookmarks.begin();
    while (at != g_lbr_bookmarks.end() && at->cursor.frame < f) ++at;
    if (at != g_lbr_bookmarks.end() && at->cursor.frame == f) { at->chapter |= chapter; return; }
    if (!chapter) {
        const u64 interval = stv::host::ReplayPlayback::kBookmarkInterval;
        const u64 before = at == g_lbr_bookmarks.begin() ? g_lbr.cue() : std::prev(at)->cursor.frame;
        if (f < before + interval || (at != g_lbr_bookmarks.end() && at->cursor.frame < f + interval / 2)) return;
    }
    ReplayBookmark bm;
    bm.cursor = g_lbr.cursor();
    bm.snapshot = coupled_snapshot();
    bm.chapter = chapter;
    if (bm.snapshot.empty()) return;
    g_lbr_bookmarks.insert(at, std::move(bm));
    while (g_lbr_bookmarks.size() > kMaxReplayBookmarks) {
        // Thin the oldest rolling bookmark well behind the playhead; room starts go last.
        auto drop = g_lbr_bookmarks.end();
        for (auto it = g_lbr_bookmarks.begin(); it != g_lbr_bookmarks.end(); ++it)
            if (!it->chapter && it->cursor.frame + 4 * stv::host::ReplayPlayback::kBookmarkInterval < f) { drop = it; break; }
        if (drop == g_lbr_bookmarks.end()) drop = g_lbr_bookmarks.begin();
        g_lbr_bookmarks.erase(drop);
    }
}

// Seek to an exact position (frames played): restore the nearest earlier snapshot (a bookmark
// or the cue point) unless playing on from here is shorter; the main loop then plays the gap
// unseen in small slices and shows the landing frame (service_replay_seek).
bool seek_replay_to(u64 target, const char* flash) {
    if (!g_lbr.active() || !g_lbr.frames()) return false;
    target = std::clamp<u64>(target, std::min<u64>(g_lbr.cue() + 1, g_lbr.frames()), g_lbr.frames());
    const u64 now_f = g_lbr.frame();
    if (target == now_f && !g_lbr.finished()) return false;
    const ReplayBookmark* best = nullptr;
    for (const auto& bm : g_lbr_bookmarks)
        if (bm.cursor.frame < target && (!best || bm.cursor.frame > best->cursor.frame)) best = &bm;
    const bool play_on = now_f < target && !g_lbr.finished() && (!best || best->cursor.frame <= now_f);
    if (!play_on) {
        bool restored = best && load_coupled_snapshot(best->snapshot) && g_lbr.seek_to(best->cursor);
        if (!restored)
            restored = !g_lbr_cue_snapshot.empty() && g_lbr.has_cue_point() && load_coupled_snapshot(g_lbr_cue_snapshot) &&
                       g_lbr.seek_cue_point();
        if (!restored) return false;
        g_lbr_step_one = false;
        g_vblank_inputs_pending = false;
        g_frame_done = false;
        clear_show_overlays();
        (void)g_audio.discard_pending();
    }
    // Nobody drains the hi-res renderer while the gap runs unheard; the next heard frame realigns it.
    if (g_hifi) { g_snd.set_hifi(nullptr); g_hifi.reset(); }
    g_lbr_seek_from = g_lbr.frame();
    g_lbr.seek(target);
    if (flash) replay_flash(flash);
    return true;
}

// One slice of a seek: unseen frames up to the landing frame, which is drawn.
void service_replay_seek(int budget_ms) {
    LARGE_INTEGER start{}, at{}, freq{};
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&start);
    while (g_lbr.seeking()) {
        const bool last = g_lbr.frame() + 1 >= g_lbr.seek_target();
        // A previously unseen chapter can be identified only after stepping.
        // Keep its pixels so a paused skip presents that exact frame.
        if (!replay_frame(!last && !g_lbr.finding_room())) {
            g_lbr.end_seek();
            g_lbr.finish();
            g_paused = true;
            break;
        }
        record_replay_bookmark();
        if (g_m.stop || !g_snd.fault.empty()) { g_lbr.end_seek(); break; }
        g_pcm.clear();
        if (g_lbr.frame() >= g_lbr.seek_target()) {
            const bool missing = g_lbr.finding_room() && !g_lbr.remaining() &&
                (g_lbr.chapters().empty() || g_lbr.chapters().back().frame != g_lbr.frame());
            g_lbr.end_seek();
            if (missing) { g_paused = true; replay_flash("NO MORE ROOMS"); }
            else if (!g_lbr.chapter_label().empty()) replay_flash(g_lbr.chapter_label());
            clear_show_overlays();
            if (g_frame_done) present_frame(g_m);
            g_pcm.clear();
            (void)g_audio.discard_pending();
            break;
        }
        QueryPerformanceCounter(&at);
        if ((at.QuadPart - start.QuadPart) * 1000 >= freq.QuadPart * budget_ms) break;
    }
    if (!g_lbr.seeking() || GetTickCount64() >= g_lbr_repaint) {
        g_lbr_repaint = GetTickCount64() + 33;
        if (g_wnd) InvalidateRect(g_wnd, nullptr, FALSE);
    }
}

// Exactly ten seconds back or ahead, one frame back, and room to room.
bool jump_replay_back() {
    const u64 now_f = g_lbr.frame(), step = stv::host::ReplayPlayback::kBookmarkInterval;
    return seek_replay_to(now_f > step ? now_f - step : 0, "-10S");
}
bool jump_replay_forward(u64 skip_frames) {
    if (g_lbr.finished() || g_lbr.remaining() <= 1) return false;
    return seek_replay_to(g_lbr.frame() + skip_frames, "+10S");
}
bool step_replay_back() {
    return g_lbr.frame() > g_lbr.cue() + 1 && seek_replay_to(g_lbr.frame() - 1, "FRAME -1");
}
bool replay_previous_room() { return seek_replay_to(g_lbr.previous_room_frame(), "PREVIOUS ROOM"); }
bool replay_next_room() {
    if (!g_lbr.active() || g_lbr.finished() || g_lbr.remaining() <= 1) return false;
    if (const u64 known = g_lbr.next_room_frame()) return seek_replay_to(known, "NEXT ROOM");
    g_lbr_step_one = false;
    g_lbr_seek_from = g_lbr.frame();   // not reached yet: play on unseen until the room changes
    g_lbr.seek_next_room();
    replay_flash("NEXT ROOM");
    return true;
}

void end_leaderboard_replay() {
    const bool was = g_lbr.active();
    g_lbr.stop();
    g_lbr_wanted = 0;
    g_lbr_cue_snapshot.clear();
    g_lbr_cue_snapshot.shrink_to_fit();
    g_lbr_bookmarks.clear();
    g_lbr_chapters_marked = 0;
    g_lbr_step_one = false;
    g_lbr_flash.clear();
    g_lbr_launch = false;
    g_global_lb.replay_busy = 0;
    g_global_lb.replay_progress = -1.0;
    if (!was) return;
    g_enhanced = g_lbr_saved_enhanced;
    g_paused = false;
    clear_show_overlays();
    if (!reset_coupled_game(false)) write_player_log("Replay: the player's machine could not be restored.");   // own CMOS from disk
    apply_characters(g_m);
    install_companion_assets(g_m);
    g_title_submenu = false;
    g_mode_menu = g_menu = g_paused = true;
    g_global_lb.reopen();
    g_global_lb.sync(g_lb_client, lb_now());
    sync_menu_input();
    g_pad_router.suppress_until_neutral();
    if (g_wnd) InvalidateRect(g_wnd, nullptr, FALSE);
}

void begin_leaderboard_replay(const std::vector<std::uint8_t>& bytes) {
    namespace h = stv::host;
    h::ReplayProof::Decoded d;
    if (!h::ReplayProof::decode(bytes.data(), bytes.size(), d)) {
        if (g_lbr_row.replay_id) g_lb_client.forget_replay(g_lbr_row.replay_id);   // the next try downloads it afresh
        replay_note("REPLAY DAMAGED - CANNOT PLAY");
        return;
    }
    if (!h::can_watch_replay(d, h::leaderboard_board_wide(g_lbr_board)) ||
        d.boot_cmos.size() != g_m.cmos.size()) {
        replay_note("REPLAY FROM ANOTHER VERSION - CANNOT PLAY");
        return;
    }
    if (g_net.on || g_host_solo || g_m.gfx.empty()) { replay_note("REPLAYS PLAY OFFLINE ONLY"); return; }
    save_cmos();                              // before the replay owns the machine (saves stop then)
    g_lbr_saved_enhanced = g_enhanced;
    h::ReplayPlayback::Info info;
    info.name = g_lbr_row.name;
    info.board = h::kLeaderboardBoards[g_lbr_board];
    info.score = g_lbr_row.score;
    info.id = g_lbr_row.replay_id;
    info.rank = g_lbr_row.rank;
    info.kills = g_lbr_row.kills;
    info.deaths = stv::host::leaderboard_run_tag(g_lbr_row.deaths, stv::host::leaderboard_board_wide(g_lbr_board)).deaths;
    info.character = g_lbr_row.character;
    info.verified = g_lbr_row.verified;
    const std::uint64_t frames = d.frames;
    g_lbr_cue_snapshot.clear();
    g_lbr_bookmarks.clear();
    g_lbr_chapters_marked = 0;
    g_lbr_step_one = false;
    g_lbr_flash.clear();
    g_enhanced = d.wide;
    g_lbr.start(std::move(d), std::move(info));
    if (!restart_replay_machine()) {
        end_leaderboard_replay();
        replay_note("REPLAY COULD NOT START");
        return;
    }
    g_lbr_launch = true;
    g_global_lb.replay_progress = 0.0;
    write_player_log("Replay: #" + std::to_string(g_lbr_row.rank) + " " + g_lbr_row.name + " " +
                     std::to_string(g_lbr_row.score) + " (" + std::to_string(frames) + " frames).");
}

// Download progress and errors for the requested replay (main-loop tick).
void service_leaderboard_replay() {
    if (!g_global_lb.replay_note.empty() && GetTickCount64() >= g_lbr_note_until) {
        g_global_lb.replay_note.clear();
        if (g_wnd) InvalidateRect(g_wnd, nullptr, FALSE);
    }
    if (!g_lbr_wanted) return;
    std::vector<std::uint8_t> bytes;
    switch (g_lb_client.replay(g_lbr_wanted, &bytes)) {
    case rl::lb::ReplayFetch::Ready:
        g_lbr_wanted = 0;
        begin_leaderboard_replay(bytes);
        if (!g_lbr.active()) { g_global_lb.replay_busy = 0; g_global_lb.replay_progress = -1.0; }
        break;
    case rl::lb::ReplayFetch::Failed:
    case rl::lb::ReplayFetch::None:
        g_lbr_wanted = 0;
        g_global_lb.replay_busy = 0;
        replay_note(g_lb_client.offline() ? "OFFLINE - REPLAY NOT AVAILABLE" : "REPLAY NOT AVAILABLE - TRY AGAIN");
        break;
    case rl::lb::ReplayFetch::Loading:
        if (GetTickCount64() >= g_lbr_repaint) {   // the button's sweeping light
            g_lbr_repaint = GetTickCount64() + 33;
            if (g_wnd) InvalidateRect(g_wnd, nullptr, FALSE);
        }
        break;
    }
}

// Runs cue frames unseen for at most budget_ms; true once the shown part is reached.
bool cue_leaderboard_replay(int budget_ms) {
    LARGE_INTEGER start{}, at{}, freq{};
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&start);
    while (g_lbr.cueing()) {
        if (!replay_frame(true)) break;
        if (g_m.stop || !g_snd.fault.empty()) return false;
        QueryPerformanceCounter(&at);
        if ((at.QuadPart - start.QuadPart) * 1000 >= freq.QuadPart * budget_ms) break;
    }
    QueryPerformanceCounter(&at);
    g_lbr_cue_ms += 1000.0 * double(at.QuadPart - start.QuadPart) / double(freq.QuadPart);
    // Bookmark the shown part once per replay (only after the scheduler has started).
    if (!g_lbr.cueing() && g_lbr.at_cue_point() && !g_lbr.has_cue_point() && g_started) {
        g_lbr_cue_snapshot = coupled_snapshot();
        g_lbr.mark_cue_point();
    }
    g_global_lb.replay_progress = g_lbr.cue_progress();
    if (GetTickCount64() >= g_lbr_repaint) {
        g_lbr_repaint = GetTickCount64() + 33;
        if (g_wnd) InvalidateRect(g_wnd, nullptr, FALSE);
    }
    return !g_lbr.cueing();
}

// The board closes and the recorded game plays.
void show_leaderboard_replay() {
    g_lbr_launch = false;
    g_global_lb.replay_busy = 0;
    g_global_lb.replay_progress = -1.0;
    g_global_lb.close();
    g_mode_menu = g_menu = g_paused = g_title_submenu = false;
    g_pc_menu.close();
    apply_characters(g_m);
    install_companion_assets(g_m);
    clear_show_overlays();
    sync_menu_input();
    g_pad_router.suppress_until_neutral();
    if (g_wnd) InvalidateRect(g_wnd, nullptr, FALSE);
}

// START menu actions and direct broadcast VCR controls during playback.
void replay_menu_adjust(int delta) {
    using C = stv::host::ReplayPlayback::Choice;
    switch (g_lbr.confirm()) {
    case C::Speed:
        g_lbr.step_speed(delta);
        break;
    case C::Inputs:
        g_lbr.toggle_inputs();
        break;
    case C::Hud:
        g_lbr.cycle_hud_mode();
        break;
    default: return;
    }
    if (g_wnd) InvalidateRect(g_wnd, nullptr, FALSE);
}

void replay_menu_choice() {
    using C = stv::host::ReplayPlayback::Choice;
    switch (g_lbr.confirm()) {
    case C::Continue: g_lbr.close_menu(); g_paused = false; break;
    case C::Speed: g_lbr.cycle_speed(); break;   // the menu stays open on the new speed
    case C::JumpBack:
        if (jump_replay_back()) { g_lbr.close_menu(); g_paused = false; }
        break;
    case C::JumpAhead:
        if (jump_replay_forward(stv::host::ReplayPlayback::kBookmarkInterval)) { g_lbr.close_menu(); g_paused = false; }
        break;
    case C::PrevRoom:
        if (replay_previous_room()) { g_lbr.close_menu(); g_paused = false; }
        break;
    case C::NextRoom:
        if (replay_next_room()) { g_lbr.close_menu(); g_paused = false; }
        break;
    case C::NextRank: {
        // The run one place higher on the same board and period (its row is index rank - 2).
        rl::lb::Row row;
        const int index = g_lbr.info().rank - 2;
        int playable = index;
        while (playable >= 0 && g_global_lb.row_at(g_lb_client, playable, row) && !row.replay_id) --playable;
        const bool have = playable >= 0 && row.replay_id != 0;
        end_leaderboard_replay();
        if (have) { g_global_lb.nav.selected = playable; g_global_lb.nav.clamp(); }
        if (have) request_leaderboard_replay(row);
        else replay_note("NO REPLAY FOR THE NEXT RANK UP");
        return;
    }
    case C::Inputs: g_lbr.toggle_inputs(); break;
    case C::Hud: g_lbr.cycle_hud_mode(); break;
    case C::Restart:
        if (resume_replay_cue_point()) { g_paused = false; replay_flash("WATCH AGAIN"); break; }   // instant: from the cue-point snapshot
        if (!restart_replay_machine()) { end_leaderboard_replay(); replay_note("REPLAY COULD NOT RESTART"); return; }
        // Cue again unseen (the last frame stays up): the board is not reopened for a restart.
        g_lbr_bookmarks.clear();
        g_lbr_chapters_marked = 0;
        g_lbr_launch = true;
        g_paused = false;
        break;
    case C::Exit: end_leaderboard_replay(); return;
    case C::None: break;
    }
    if (g_wnd) InvalidateRect(g_wnd, nullptr, FALSE);
}
void replay_toggle_pause() {
    if (!g_lbr.active() || g_lbr.finished() || g_lbr.menu_open()) return;
    g_paused = !g_paused;
    g_lbr_step_one = false;
    if (g_paused) (void)g_audio.discard_pending();
    replay_flash(g_paused ? "PAUSED" : "PLAY");
}
void replay_step_speed(int delta) {
    if (!g_lbr.active() || g_lbr.finished()) return;
    if (g_lbr.step_speed(delta)) {
        std::string tag = g_lbr.speed_tag();
        if (g_lbr.slow_motion()) tag += " SLOW-MO";
        replay_flash(std::move(tag));
    }
}
void replay_cycle_hud() {
    if (!g_lbr.active()) return;
    g_lbr.cycle_hud_mode();
    using H = stv::host::ReplayPlayback::HudMode;
    replay_flash(g_lbr.hud_mode() == H::Full ? "HUD FULL" : g_lbr.hud_mode() == H::Minimal ? "HUD MINIMAL" : "HUD HIDDEN");
}
void replay_toggle_inputs() {
    if (!g_lbr.active()) return;
    g_lbr.toggle_inputs();
    replay_flash(g_lbr.show_inputs() ? "INPUTS ON" : "INPUTS OFF");
}
void replay_start_pressed() {
    if (g_lbr.seeking()) {
        g_lbr.end_seek();
        g_paused = true;
        g_lbr_step_one = g_lbr.remaining() != 0;
        replay_flash("SEEK STOPPED");
        return;
    }
    if (g_lbr.menu_open()) { g_lbr.close_menu(); g_paused = g_lbr.menu_open(); }
    else { g_lbr.open_menu(); g_paused = true; (void)g_audio.discard_pending(); }
    if (g_wnd) InvalidateRect(g_wnd, nullptr, FALSE);
}
void replay_menu_move(int delta) {
    if (!g_lbr.menu_open()) return;
    g_lbr.move(delta);
    if (g_wnd) InvalidateRect(g_wnd, nullptr, FALSE);
}

// Broadcast VCR overlay: top status pill + progress/bookmarks, live twin-stick input display,
// action flash callout, bottom control strip, and the START menu card.
void draw_replay_overlay(HDC dc, int cw, int ch) {
    if (cw < 160 || ch < 120) return;
    const auto& info = g_lbr.info();
    using HudMode = stv::host::ReplayPlayback::HudMode;
    auto fill = [&](int l, int t, int r, int b, COLORREF c) {
        if (r <= l || b <= t) return;
        RECT box{l, t, r, b};
        SetDCBrushColor(dc, c);
        FillRect(dc, &box, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    };
    auto text = [&](RECT r, const std::string& line, bool large, COLORREF ink, COLORREF paper, UINT align) {
        if (line.empty() || r.right <= r.left || r.bottom <= r.top) return;
        if (g_menu_font_ready) { g_menu_font.draw(dc, r, line, large, ink, paper, align); return; }
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, ink);
        DrawTextA(dc, line.c_str(), int(line.size()), &r, align | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
    };
    const COLORREF red = RGB(127, 26, 28), gold = RGB(255, 212, 78), ink = RGB(4, 8, 12), white = RGB(236, 240, 232);
    const COLORREF hot = RGB(255, 64, 52), dark = RGB(9, 21, 30), steel = RGB(84, 159, 158), dim = RGB(150, 160, 166);
    const COLORREF cyan = RGB(106, 204, 221), green = RGB(96, 208, 128), amber = RGB(255, 178, 56);
    const COLORREF magenta = RGB(236, 112, 232), slate = RGB(18, 34, 46), silver = RGB(205, 214, 222);
    const COLORREF bronze = RGB(214, 140, 76);
    const ULONGLONG ms = GetTickCount64();
    const HudMode hud = g_lbr.hud_mode();
    const std::string elapsed = stv::host::ReplayPlayback::format_time(g_lbr.elapsed_frames());
    const std::string total = stv::host::ReplayPlayback::format_time(g_lbr.shown_frames());
    const COLORREF status_dot = g_paused ? amber : g_lbr.slow_motion() ? magenta : g_lbr.speed() > 1 ? cyan : hot;
    const int margin_x = std::max(8, cw / 60);
    int top_hud_bottom = std::max(8, ch / 60);
    int bottom_hud_top = ch;

    if (hud == HudMode::Minimal && !g_lbr.menu_open()) {
        const int bh = std::max(22, ch * 44 / 1000), u = std::max(2, bh / 14);
        const int track_h = std::max(3, bh / 8);
        const int bw = std::min(cw - margin_x * 2, std::max(220, cw * 34 / 100));
        const int x0 = cw - bw - margin_x, y0 = std::max(6, ch / 90);
        fill(x0 + u, y0 + u, x0 + bw + u, y0 + bh + track_h + u, ink);
        fill(x0, y0, x0 + bw, y0 + bh, dark);
        fill(x0, y0, x0 + bw, y0 + u, steel);
        const int dot = std::max(6, bh * 36 / 100);
        if (g_paused || ((ms / 500) & 1))
            fill(x0 + bh / 3, y0 + (bh - dot) / 2, x0 + bh / 3 + dot, y0 + (bh + dot) / 2, status_dot);
        std::string pill = std::string(g_paused ? "PAUSED" : "REPLAY") + " " + g_lbr.speed_tag() + "  " + elapsed + "/" + total;
        text({x0 + bh, y0 + bh / 6, x0 + bw - bh / 4, y0 + bh - bh / 6}, pill, false, gold, dark, DT_RIGHT);
        fill(x0, y0 + bh, x0 + bw, y0 + bh + track_h, ink);
        fill(x0, y0 + bh, x0 + int(bw * std::clamp(g_lbr.progress(), 0.0, 1.0)), y0 + bh + track_h, gold);
        top_hud_bottom = y0 + bh + track_h + u;
    } else if (hud == HudMode::Full) {
        const int bh = std::max(24, ch * 52 / 1000), u = std::max(2, bh / 16);
        const int track_h = std::max(4, bh / 7);
        const int bw = std::min(cw - margin_x * 2, std::max(320, cw * 84 / 100));
        const int x0 = (cw - bw) / 2, y0 = std::max(4, ch / 100);
        fill(x0 + u, y0 + u, x0 + bw + u, y0 + bh + track_h + u, ink);
        fill(x0, y0, x0 + bw, y0 + bh, red);
        fill(x0, y0, x0 + bw, y0 + u, gold);
        const int dot = std::max(6, bh * 36 / 100);
        if (g_paused) {   // twin pause bars
            const int pl = x0 + bh / 3, pt = y0 + (bh - dot) / 2, pw = std::max(2, dot / 3);
            fill(pl, pt, pl + pw, pt + dot, amber);
            fill(pl + pw * 2, pt, pl + pw * 3, pt + dot, amber);
        } else if (((ms / 450) & 1) || g_lbr.menu_open()) {
            fill(x0 + bh / 3, y0 + (bh - dot) / 2, x0 + bh / 3 + dot, y0 + (bh + dot) / 2, status_dot);
        }
        const COLORREF rank_ink = info.rank == 1 ? gold : info.rank == 2 ? silver : info.rank == 3 ? bronze : white;
        std::string line = (g_paused ? "PAUSED  #" : "REPLAY  #") + std::to_string(info.rank) + "  " + info.name + "  " +
                           stv::host::leaderboard_score_text(info.score);
        if (info.kills >= 0) line += "  " + stv::host::leaderboard_score_text(std::uint64_t(info.kills)) + "K";
        if (info.deaths >= 0) line += "  " + stv::host::leaderboard_score_text(std::uint64_t(info.deaths)) + "D";
        if (info.verified) line += "  [V]";
        if (g_lbr.proof().wide) line += std::string("  ") + stv::gsp::difficulty_name(g_lbr.difficulty());   // NORMAL too
        if (g_lbr.has_companions()) line += "  +AI";
        if (g_lbr.speed_index() != stv::host::ReplayPlayback::kNormalSpeed) line += std::string("  ") + g_lbr.speed_tag();
        const std::string room = g_lbr.chapter_label();
        const int split = x0 + bw * 60 / 100;
        text({x0 + bh, y0 + bh / 6, split - bh / 6, y0 + bh - bh / 6}, line, false, rank_ink, red, DT_LEFT);
        text({split + bh / 6, y0 + bh / 6, x0 + bw - bh / 3, y0 + bh - bh / 6},
             (room.empty() ? std::string() : room + "   ") + elapsed + " / " + total, false, white, red, DT_RIGHT);
        // Progress track with a mark where each room begins, and the playhead.
        const int pt = y0 + bh, pb = pt + track_h;
        fill(x0, pt, x0 + bw, pb, dark);
        const int filled = int(bw * std::clamp(g_lbr.progress(), 0.0, 1.0));
        fill(x0, pt, x0 + filled, pb, g_lbr.slow_motion() ? magenta : g_lbr.speed() > 1 ? cyan : gold);
        const u64 shown = g_lbr.shown_frames();
        if (shown > 0) {
            for (const auto& c : g_lbr.chapters()) {
                if (c.frame < g_lbr.cue()) continue;
                const int bx = x0 + int(double(bw) * double(c.frame - g_lbr.cue()) / double(shown));
                fill(bx, pt, std::min(x0 + bw, bx + std::max(2, u)), pb + u / 2, c.wave <= 1 ? white : steel);
            }
        }
        fill(std::max(x0, x0 + filled - u), pt, std::min(x0 + bw, x0 + filled + u), pb, white);
        top_hud_bottom = pb + u;

        // Bottom broadcast control strip (hidden while START menu is open).
        if (!g_lbr.menu_open()) {
            const int fh = std::max(22, ch * 42 / 1000);
            const int fw = std::min(cw - margin_x * 2, std::max(320, cw * 92 / 100));
            const int fx0 = (cw - fw) / 2, fy0 = ch - fh - std::max(4, ch / 120);
            fill(fx0 + u, fy0 + u, fx0 + fw + u, fy0 + fh + u, ink);
            fill(fx0, fy0, fx0 + fw, fy0 + fh, dark);
            fill(fx0, fy0, fx0 + fw, fy0 + u, steel);
            const std::string hint = g_lbr.seeking() ? "{START} STOP SEEK" : g_paused
                ? "{X:SPACE} RESUME   {LB:,}{RB:.} STEP -1F/+1F   {LR:PGUP/PGDN} ROOM   {LT:BKSP}{RT:TAB} -10S/+10S   {START} MENU"
                : "{LB:[}{RB:]} SPEED   {LR:PGUP/PGDN} ROOM   {LT:BKSP}{RT:TAB} -10S/+10S   {X:SPACE} PAUSE   0-9 SEEK   {START} MENU";
            text({fx0 + fh / 2, fy0 + fh / 6, fx0 + fw - fh / 2, fy0 + fh - fh / 6}, hint, false, silver, dark, DT_CENTER);
            bottom_hud_top = fy0;
        }
    }

    // Live twin-stick arcade input overlay (bottom-left, hidden when HUD is OFF).
    if (hud != HudMode::Hidden && g_lbr.show_inputs() && !g_lbr.menu_open()) {
        const auto& seg = g_lbr.last_input();
        const int players = g_lbr.p2_active_seen() ? 2 : 1;
        const int well = std::max(32, ch * 82 / 1000);
        const int u = std::max(2, well / 18);
        const int pad = std::max(6, well / 5);
        const int cap_h = std::max(14, well * 36 / 100);
        const int panel_w = well * 2 + pad * 3 + well / 2;
        const int panel_h = well + pad * 2 + cap_h;
        const int base_x = std::max(10, cw / 60);
        const int bottom_clear = (hud == HudMode::Full ? (ch - bottom_hud_top) : std::max(8, ch / 80)) + std::max(8, ch / 80);
        const int base_y = ch - bottom_clear - players * (panel_h + pad);
        for (int p = 0; p < players; ++p) {
            const u32 bits = p == 0 ? seg.p1 : seg.p2;
            const int px = base_x, py = base_y + p * (panel_h + pad);
            fill(px + u, py + u, px + panel_w + u, py + panel_h + u, ink);
            fill(px, py, px + panel_w, py + panel_h, dark);
            fill(px, py, px + panel_w, py + u, p == 0 ? cyan : gold);
            text({px + pad, py + u * 2, px + panel_w - pad, py + cap_h}, p == 0 ? "P1 INPUT" : "P2 INPUT",
                 false, p == 0 ? cyan : gold, dark, DT_LEFT);
            auto draw_stick = [&](int sx, int sy, int dx, int dy, COLORREF active_col) {
                fill(sx, sy, sx + well, sy + well, slate);
                fill(sx + well / 2 - u, sy + u, sx + well / 2 + u, sy + well - u, ink);
                fill(sx + u, sy + well / 2 - u, sx + well - u, sy + well / 2 + u, ink);
                const int knob = std::max(8, well * 38 / 100);
                const int travel = (well - knob) / 2 - u;
                const int kx = sx + (well - knob) / 2 + (dx * travel) / 127;
                const int ky = sy + (well - knob) / 2 + (dy * travel) / 127;
                const bool moved = dx != 0 || dy != 0;
                fill(kx, ky, kx + knob, ky + knob, moved ? active_col : dim);
            };
            // Decode move stick (analog bytes 16..31 if present, else digital bits 0..3: U/D/L/R).
            int mx = int(std::int8_t((bits >> 16) & 0xff)), my = int(std::int8_t((bits >> 24) & 0xff));
            if (mx == 0 && my == 0) {
                if (bits & 1u) my -= 127;
                if (bits & 2u) my += 127;
                if (bits & 4u) mx -= 127;
                if (bits & 8u) mx += 127;
            }
            int fx = 0, fy = 0;
            if (bits & 16u) fy -= 127;
            if (bits & 32u) fy += 127;
            if (bits & 64u) fx -= 127;
            if (bits & 128u) fx += 127;
            const int sy = py + cap_h + pad / 2;
            draw_stick(px + pad, sy, std::clamp(mx, -127, 127), std::clamp(my, -127, 127), p == 0 ? cyan : gold);
            draw_stick(px + pad * 2 + well, sy, fx, fy, hot);
            // START & COIN mini-LEDs
            const int lx = px + pad * 3 + well * 2, lw = std::max(8, well / 3);
            fill(lx, sy + well / 6, lx + lw, sy + well / 6 + lw, (bits & 0x200u) ? green : slate);
            fill(lx, sy + well * 2 / 3, lx + lw, sy + well * 2 / 3 + lw, (bits & 0x100u) ? gold : slate);
        }
    }

    // Brief broadcast action callout ("4X", "0.5X SLOW-MO", "-10S", "+10S", "PAUSED").
    const bool seeking = g_lbr.seeking();
    if ((seeking || (!g_lbr_flash.empty() && ms < g_lbr_flash_until)) && !g_lbr.menu_open()) {
        const int fh = std::max(28, ch * 64 / 1000), u = std::max(2, fh / 14);
        const int fw = std::min(cw - margin_x * 2, std::max(220, cw * 34 / 100));
        const int fx0 = (cw - fw) / 2, fy0 = top_hud_bottom + std::max(10, ch / 50);
        fill(fx0 + 2 * u, fy0 + 2 * u, fx0 + fw + 2 * u, fy0 + fh + 2 * u, ink);
        fill(fx0, fy0, fx0 + fw, fy0 + fh, dark);
        fill(fx0, fy0, fx0 + fw, fy0 + u, gold);
        fill(fx0, fy0 + fh - u, fx0 + fw, fy0 + fh, gold);
        text({fx0 + u * 4, fy0 + fh / 6, fx0 + fw - u * 4, fy0 + fh - fh / 6}, g_lbr_flash.empty() ? std::string("SEEKING") : g_lbr_flash,
             true, gold, dark, DT_CENTER);
        if (seeking)   // how far the seek has come
            fill(fx0, fy0 + fh - u, fx0 + int(fw * std::clamp(g_lbr.seek_progress(g_lbr_seek_from), 0.0, 1.0)), fy0 + fh, white);
    }

    if (!g_lbr.menu_open()) return;
    // START menu card (scales proportionally to viewport at any resolution).
    const int rows = g_lbr.menu_rows();
    const bool done = g_lbr.finished();
    const int avail_h = std::max(160, ch - top_hud_bottom - std::max(16, ch / 36));
    const int target_mh = done
        ? std::max(220, std::min(avail_h * 72 / 100, ch * 54 / 100))
        : std::max(240, std::min(avail_h * 90 / 100, ch * 78 / 100));
    const int rh = std::max(done ? 24 : 18, target_mh * 100 / (rows * 100 + (done ? 390 : 290)));
    const int head_h = rh * 125 / 100;
    const int foot_h = rh * 95 / 100;
    const int pad_v = std::max(4, rh / 3);
    const int summary_h = done ? rh : 0;
    const int mh = head_h + summary_h + rows * rh + foot_h + pad_v * 2;
    const int mw = std::min(cw - std::max(24, cw / 24), std::max(320, std::min(cw * 68 / 100, ch * 96 / 100)));
    const int mx = (cw - mw) / 2;
    const int my = top_hud_bottom + std::max(0, (ch - top_hud_bottom - mh) / 2);
    const int mu = std::max(2, rh / 16);
    const int pad_x = std::max(12, mw / 24);
    fill(mx + 3 * mu, my + 3 * mu, mx + mw + 3 * mu, my + mh + 3 * mu, ink);
    fill(mx, my, mx + mw, my + mh, steel);
    fill(mx + mu, my + mu, mx + mw - mu, my + mh - mu, dark);
    fill(mx + mu, my + mu, mx + mw - mu, my + head_h, red);
    fill(mx + mu, my + head_h, mx + mw - mu, my + head_h + mu, gold);
    text({mx + pad_x, my + head_h / 6, mx + mw - pad_x, my + head_h - head_h / 6}, done ? "REPLAY COMPLETE" : "REPLAY MENU",
         true, gold, red, DT_CENTER);
    int row_y0 = my + head_h + mu + pad_v;
    if (done) {
        std::string sum = "#" + std::to_string(info.rank) + " " + info.name + "  -  " +
                          stv::host::leaderboard_score_text(info.score) + "  -  " + total;
        text({mx + pad_x, row_y0 + rh / 8, mx + mw - pad_x, row_y0 + rh - rh / 4}, sum, false, cyan, dark, DT_CENTER);
        row_y0 += rh;
    }
    const int row_gap = std::max(2, rh / 9);
    for (int i = 0; i < rows; ++i) {
        const int t = row_y0 + i * rh, b = t + rh - row_gap;
        const bool on = i == g_lbr.menu_selected();
        const COLORREF plate = on ? (((ms / 450) & 1) ? RGB(170, 36, 34) : red) : dark;
        fill(mx + pad_x, t, mx + mw - pad_x, b, plate);
        if (on) { fill(mx + pad_x, t, mx + mw - pad_x, t + mu, gold); fill(mx + pad_x, b - mu, mx + mw - pad_x, b, gold); }
        text({mx + pad_x + rh / 3, t + rh / 8, mx + mw - pad_x - rh / 3, b - rh / 8}, g_lbr.menu_label(i), true, on ? gold : white, plate, DT_CENTER);
    }
    const int foot_y0 = my + mh - foot_h - mu;
    fill(mx + pad_x, foot_y0, mx + mw - pad_x, foot_y0 + std::max(1, mu / 2), slate);
    text({mx + pad_x, foot_y0 + foot_h / 5, mx + mw - pad_x, my + mh - mu - foot_h / 6}, "{UD} MOVE   {LR} ADJUST   {A} SELECT", false, silver, dark, DT_CENTER);
}

void service_leaderboard() {
    if (!g_lb_client.started()) return;
    for (const auto& result : g_lb_client.take_submitted()) {
        if (!result.fresh || result.rank <= 0) continue;
        int board = stv::host::kBoardArcade;
        for (int b = 0; b < stv::host::kLeaderboardBoardCount; ++b)
            if (result.board == stv::host::kLeaderboardBoards[b]) board = b;
        write_player_log("Leaderboard: " + result.name + " " + std::to_string(result.score) + " ranked #" +
                         std::to_string(result.rank) + " on " + result.board);
        g_lb_feed.note_local(board, result.name, result.score);
        g_lb_toasts.push(result.name, result.score, result.rank, board);
    }
    const auto now = GetTickCount64();
    if (g_lb_client.configured() && !scripted_run()) {
        // Light ETag-revalidated poll (client throttles to min_refresh_seconds)
        // so all players receive live global leaderboard notifications.
        if (now >= g_lb_feed_poll_at) {
            g_lb_feed_poll_at = now + 15000;
            for (const char* board : stv::host::kLeaderboardBoards) g_lb_client.request(board, "all", 0);
        }
        const auto feed_rev = g_lb_client.revision();
        if (feed_rev != g_lb_feed_revision) {
            g_lb_feed_revision = feed_rev;
            for (int b = 0; b < stv::host::kLeaderboardBoardCount; ++b) {
                rl::lb::Page page;
                if (!g_lb_client.page(stv::host::kLeaderboardBoards[b], "all", 0, page)) continue;
                for (const auto& entry : g_lb_feed.ingest(b, page)) {
                    write_player_log("Leaderboard feed: " + entry.name + " " + std::to_string(entry.score) +
                                     " ranked #" + std::to_string(entry.rank) + " on " + stv::host::kLeaderboardBoards[b]);
                    g_lb_toasts.push(entry.name, entry.score, entry.rank, entry.board);
                }
            }
        }
    }
    if (!g_global_lb.is_open()) return;
    g_global_lb.sync(g_lb_client, lb_now());
    const auto revision = g_lb_client.revision();
    if (revision != g_lb_revision || now >= g_lb_repaint_at) {
        g_lb_revision = revision;
        g_lb_repaint_at = now + 1000;   // keeps "UPDATED 12S AGO" current
        if (g_wnd) InvalidateRect(g_wnd, nullptr, FALSE);
    }
    service_leaderboard_replay();
}

void save_cmos_impl(bool async) {
    if (scripted_run() || g_lbr.active()) return;   // a replay's CMOS is someone else's run
    const std::vector<u16>* local = &g_m.cmos;
    if (g_net.on && !g_net.host) {
        if (!g_net.local_cmos) return; // never persist an unowned/host image
        local = &*g_net.local_cmos;
    }
    const std::wstring path = cmos_path();
    const u64 h = cmos_hash(*local);
    if (!async) g_bg_io.flush();       // a pending background write finishes (or fails) first
    if (g_bg_io.cmos_failed.exchange(false)) g_last_saved_cmos_valid = false;
    if (g_last_saved_cmos_valid && g_last_saved_cmos_path == path &&
        g_last_saved_cmos_size == local->size() && g_last_saved_cmos_hash == h)
        return;
    const auto saved = [&] {
        g_last_saved_cmos_path = path;
        g_last_saved_cmos_hash = h;
        g_last_saved_cmos_size = local->size();
        g_last_saved_cmos_valid = true;
    };
    if (async) {
        saved();                       // cmos_failed takes it back if the write does not land
        g_bg_io.enqueue_cmos(path, local->data(), local->size());
        return;
    }
    g_last_saved_cmos_valid = false;   // valid again only once this image is on disk
    const std::wstring tmp = path + L".tmp";
    FILE* f = nullptr;
    if (_wfopen_s(&f, tmp.c_str(), L"wb") != 0 || !f) return;
    bool ok = std::fwrite(local->data(), 2, local->size(), f) == local->size();
    ok = (std::fclose(f) == 0) && ok;
    if (!ok || !MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) { DeleteFileW(tmp.c_str()); return; }
    saved();
}

void save_cmos() { save_cmos_impl(false); }
void save_cmos_async() { save_cmos_impl(true); }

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
    case VK_HOME: case VK_END: case VK_PRIOR: case VK_NEXT:
    case VK_DIVIDE: case VK_NUMLOCK: case VK_RCONTROL: case VK_RMENU:
    case VK_LWIN: case VK_RWIN: case VK_APPS: sc |= 0x100; break;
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
    g_refresh_dirty = true;
    g_vrr_pacer.reset();
    if (persist) save_preferences();
}

const char* pad_button_name(std::uint32_t b) {
    const bool ps = g_launcher_playstation ||
                    stv::host::prompts::active() == stv::host::prompts::Device::PlayStation;
    if (ps) {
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
    case stv::host::PadLT: return ps ? "L2" : "left trigger";
    case stv::host::PadRT: return ps ? "R2" : "right trigger";
    case stv::host::PadLB: return ps ? "L1" : "left bumper";
    case stv::host::PadL3: return ps ? "L3" : "left stick click";
    case stv::host::PadR3: return ps ? "R3" : "right stick click";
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
    fresh->bonus_skip_enabled = g_enhanced;
    g_bonus_skip.reset();
    g_bonus_screen_age = 0;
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
    g_proof.begin(g_enhanced, g_m.cmos); g_service_changed = false; g_variants_disabled_run = false; g_boot_adjustments_valid = false;   // a fresh machine starts a new provable run
    g_companion_run = {};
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
    config.seats = host && g_enhanced ? 4 : 2;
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
    if (g_service_changed || (stv::host::service::ready(g_m.cmos) && !stv::host::non_default_adjustments(g_m.cmos).empty())) {
        g_toast = "Unranked room: Service settings differ from factory defaults.";
        g_toast_until = GetTickCount64() + 5000;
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
    static u64 lan_failing_since = 0;
#if STV_HAS_EOS
    g_epic.tick(g_epic_room ? g_lobby.get() : nullptr,GetTickCount64());
#endif
    if (!g_lobby) { lan_failing_since = 0; return; }
    std::string error;
    const auto now = GetTickCount64();
    // One failed send or a brief network change recovers on its own. Give up on a join
    // only when the socket has failed for three seconds in a row.
    if (g_epic_room || g_lobby_udp.poll(*g_lobby, now, error)) lan_failing_since = 0;
    else {
        if (!lan_failing_since) lan_failing_since = now;
        g_menu_status = "LAN room: " + error;
        if (g_connecting && now - lan_failing_since >= 3000) g_cancel_connect = true;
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
        std::string guests;
        for (const auto& member : g_lobby->members()) if (!member.host) guests += member.name + ";";
        if (guests != g_room_guest) {
            const auto names = [](const std::string& list) {
                std::vector<std::string> out;
                for (std::size_t at = 0, end; (end = list.find(';', at)) != std::string::npos; at = end + 1)
                    out.push_back(list.substr(at, end - at));
                return out;
            };
            const auto before = names(g_room_guest), after = names(guests);
            for (const auto& name : after)
                if (std::find(before.begin(), before.end(), name) == before.end()) g_room_notice = name + " JOINED THE SHOW!";
            for (const auto& name : before)
                if (std::find(after.begin(), after.end(), name) == after.end()) g_room_notice = name + " LEFT THE ROOM";
            g_room_guest = guests;
            g_room_notice_until = now + 6000;
        }
    }
#if STV_HAS_EOS
    if (g_epic_room && g_epic.published() && g_room_view && g_lobby->state()==stv::net::LobbyState::Hosting) {
        g_start_solo = true; g_toast = g_lobby->seats() == 4 ? "Public room open. Up to four players." :
            "Public room open. Player 2 can join."; g_toast_until=now+4000;
    }
#endif
    if (g_host_solo && !g_host_booting && !g_net.on && !g_room_view && !g_pending_handoff &&
        g_started && g_lobby->open_live(now)) {
        // Set up the host clock once, before any guest transfer. Guests
        // receive independent snapshots without re-entering net_connect here.
        stv::net::LobbyHandoff h;
        h.host = true; h.players = 4;
        h.local_game_port = g_epic_room ? 1 : g_lobby_game_socket->local_port();
        h.session_token = g_lobby->session_token();
        g_pending_handoff = h;
    }
    if (g_host_solo && !g_host_booting && !g_net.on && g_lobby->seats() == 2 &&
        g_lobby->can_start() && !g_room_view && !g_pending_handoff) g_lobby->start(now);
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
// Room automation for headless multi-process checks (STV_ROOM_SCRIPT): "host:N" opens a
// LAN room and starts once N PCs are in it; "solo:N" starts the host's game at once and
// lets guests drop in; "join" picks the first LAN room. Prefix with "direct-" to
// exercise the direct-IP menu route on loopback. The menus' own actions run it.
void service_room_script() {
    static int phase = 0;
    static unsigned wanted = 0;
    static bool solo = false;
    if (phase < 0) return;
    wchar_t spec[32]{};
    if (!phase) {
        const DWORD n = GetEnvironmentVariableW(L"STV_ROOM_SCRIPT", spec, 32);
        if (!n || n >= 32) { phase = -1; return; }
        static ULONGLONG since = 0;   // the title menu has settled (hidden windows render no frames)
        if (!(g_mode_menu || g_menu) || g_lobby || g_net.on) { since = 0; return; }
        if (!since) since = GetTickCount64();
        if (GetTickCount64() - since < 1500) return;
        const bool direct = std::wstring_view(spec).starts_with(L"direct-");
        const std::wstring s(spec + (direct ? 7 : 0));
        // As Multiplayer > LAN and direct connections does: leave the title screen first.
        g_mode_menu = false; g_title_submenu = true; g_host_mode.reset();
        if (s == L"join") {
            if (direct) { g_join_addr = L"127.0.0.1"; start_join(); }
            else start_lobby_search();
            phase = 2; return;
        }
        solo = s.rfind(L"solo:", 0) == 0;
        if (!solo && s.rfind(L"host:", 0) != 0) { phase = -1; return; }
        wanted = unsigned(std::clamp(_wtoi(s.c_str() + 5), 2, 4));
        start_lobby_host(direct);
        if (solo && g_lobby) handle_lobby_key(VK_RETURN);
        phase = solo ? -1 : 1;
        return;
    }
    if (!g_lobby) return;
    if (phase == 1 && g_room_view && g_lobby->can_start() && g_lobby->members().size() >= wanted) {
        handle_lobby_key(VK_RETURN); phase = -1;
    } else if (phase == 2 && g_room_browser && selected_room()) {
        handle_lobby_key(VK_RETURN); phase = -1;
    }
}

void service_census() {
#if STV_HAS_EOS
    static bool watching = false;
    const bool want = g_mode_menu && g_menu_frames_rendered >= 2 && !g_net.on && !g_lobby && !scripted_run();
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
    return room.compatible && !room.busy && !room.locked && room.players < room.seats && room.identity.profile <= 1 &&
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
            std::string state = !r.compatible ? "Version mismatch" : r.players>=r.seats ? "Full" : r.busy ? "Starting" : r.locked ? "Password" : "Open";
            char row[96]{};
            const auto ping=r.ping_ms<0 ? "Measuring" : std::to_string(r.ping_ms)+" ms";
            std::snprintf(row,sizeof(row),"%s%-10s   %u/%u     %-16s %s",i==index ? "> " : "  ",
                          r.name.c_str(),r.players,r.seats,state.c_str(),ping.c_str());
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
                                             room.players >= room.seats ? "full" : "ready";
            lines.push_back(std::string(selected ? "> " : "  ") + room.name + "  " + std::to_string(room.players) + "/" + std::to_string(room.seats) + "  " + availability + (room.identity.profile ? "  16:9" : "  4:3"));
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
            lines.push_back("P" + std::to_string(member.seat) + "  " + member.name + (member.own ? "  (you)" : ""));
        if (g_lobby->seats() > 2 && g_lobby->members().size() < g_lobby->seats())
            lines.push_back("Seats for " + std::to_string(g_lobby->seats() - g_lobby->members().size()) + " more PC" +
                            (g_lobby->seats() - g_lobby->members().size() == 1 ? "" : "s") + ".");
        lines.push_back("");
        if (state == stv::net::LobbyState::Joining) lines.push_back("Requesting a place in the room...");
        else if (state == stv::net::LobbyState::Starting || state == stv::net::LobbyState::Handshaking)
            lines.push_back(g_lobby->members().size() > 2 ? "Connecting the contestants..." : "Connecting both contestants...");
        else if (g_epic_room && g_lobby->hosting()) lines.push_back("Play begins when the room is published.");
        else if (g_lobby->hosting())
            lines.push_back(g_lobby->can_start()
                ? (g_host_solo ? (g_lobby->guests() > 1 ? "> Admit the new players and resume  {A}" : "> Admit player 2 and resume  {A}")
                               : "> Start together  {A}")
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
        row.joinable = r.compatible && !r.busy && r.players < r.seats;
        row.seats = !r.compatible ? "UPDATE" : r.players >= r.seats ? "FULL" : r.busy ? "BUSY" : r.locked ? "LOCKED" :
                    std::to_string(r.players) + "/" + std::to_string(r.seats);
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
                if (g_epic_room && room->locked && room->compatible && !room->busy && room->players<room->seats && g_room_password.empty()) {
                    g_password_prompt=PasswordPrompt::Join; g_password_draft.clear(); g_password_cursor=0;
                    g_password_room=room->room_id; g_password_address=room->address; return true;
                }
                g_lobby->set_password(g_epic_room ? g_room_password : "");
                g_room_password.clear();
                const auto selected = *room; // joining can replace the browser cache
                if (!selected.busy && selected.players < selected.seats && selected.compatible &&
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
        if (g_lobby->seats() == 4 || !g_host_solo || (!g_lobby->can_start() && g_lobby->members().size() == 1)) {
            g_start_together = g_lobby->can_start();
            g_start_solo = true; return true;
        }
        if (!g_lobby->start(GetTickCount64())) g_menu_status = g_lobby->problem();
        else { g_menu_status.clear(); service_lobby(); }
    }
    return true;
}

// Re-advertise the same live game after a departure or an aborted drop-in.
// The old transport must have released the game port before we bind again.
void reopen_solo_room(bool online, bool epic, const std::string& password, const std::string& notice) {
    g_host_solo = true;
    g_room_password = password;
    g_snd.on_access = {};
    start_lobby_host(online, epic);
    if (!g_lobby && !epic) {
        // The just-closed Winsock endpoint may briefly still own the port.
        Sleep(50);
        start_lobby_host(online, false);
    }
    if (!g_lobby) {
        // Keep normal local controls if the port or online service is unavailable.
        frontend_event("room_reopen_failed", g_room_frames, g_menu_status);
        g_host_solo = false;
        g_record_local = true;
        g_toast = "Room could not reopen. Continuing offline.";
    } else {
        frontend_event("room_continues", g_room_frames);
        g_toast = notice;
    }
    g_room_view = g_menu = g_paused = false;
    g_toast_until = GetTickCount64() + 5000;
    sync_menu_input();
}

bool service_frontend_requests() {
    if (g_start_solo) {
        g_start_solo = false;
        if (!g_host_solo) {
            // The room skips the PLAY setup, so it takes the saved difficulty here.
            g_difficulty = g_enhanced ? std::uint8_t(std::clamp(g_settings.difficulty, 0, stv::gsp::kDifficultyCount - 1)) : std::uint8_t(0);
            if (!reset_coupled_game()) return true;
            apply_difficulty(g_m);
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
        const bool continue_host = !closing_public && g_disconnect_requested && g_net.host && g_lobby && !g_net.live && !g_mode_menu;
        const bool direct_solo = g_disconnect_requested && g_net.host && (!g_lobby || g_net.live) && !g_mode_menu;
        const bool depart_guest = g_disconnect_requested && !g_net.host;
        const auto departed = g_net.contestant;
        const int departed_players = g_net.players;
        // Keep each seat's owner for the departure journal across the reset.
        // With three PCs the host's second pad owns P4. With two it owns P3.
        std::array<std::string, 3> seat_names{departed, g_settings.player_name,
                                             departed_players == 3 ? g_settings.player_name : departed};
        if (g_net.live && g_net.host)
            for (std::size_t i = 0; i < seat_names.size(); ++i) seat_names[i] = g_net.arrivals[i].name;
        const bool had_guests = g_net.on && g_net.host;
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
        g_status.clear();
        if (had_guests && (continue_host || direct_solo || (closing_public && !g_mode_menu))) {
            // Solo hosts only supply P1 controls. Release every other occupied seat,
            // including the second pads of a two-PC game, before accepting new guests.
            for (int p = 1; p < 4; ++p)
                if (stv::host::drop_player(g_m, p)) {
                    g_proof.taint();
                    frontend_event("player_dropped", unsigned(p + 1), seat_names[std::size_t(p - 1)]);
                }
        }
        if (direct_solo || (closing_public && !g_mode_menu)) {
            g_host_solo=false; g_record_local=true; g_snd.on_access={};
            g_menu=g_paused=false;
            g_toast=direct_solo ? "Connection closed. Continuing offline." : "Public room closed";
            g_toast_until=GetTickCount64()+4000;
            sync_menu_input(); return true;
        }
        if (continue_host) {
            reopen_solo_room(was_online_room, was_epic_room, password,
                departed_players > 2 ? "A CONTESTANT LEFT - YOUR SHOW GOES ON" : departed + " LEFT THE SHOW");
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
    // A guest can leave between START and READY, before a game handoff exists.
    if (g_host_solo && !g_net.on && g_lobby && g_lobby->state() == stv::net::LobbyState::Idle) {
        const bool online = g_online_room, epic = g_epic_room;
        const auto password = g_room_password;
        close_lobby();
        reopen_solo_room(online, epic, password, "Guest connection lost. Your game continues.");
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
    const bool star = handoff.host && g_lobby->live();
    const bool learn_port = g_online_room && handoff.host && g_lobby_game_socket && !star;
    if (g_lobby->seats() == 4 && !handoff.host)
        g_net.room_guest_id = handoff.local_id;
    else if (g_online_room && !g_epic_room && !star)
        g_net.room_guest_id = handoff.host ? handoff.guests.front().node_id : handoff.local_id;
    if (learn_port) g_lobby_game_socket->expect_ip(handoff.peer_ip, g_net.room_guest_id);
#if STV_HAS_EOS
    if (g_epic_room && !star) g_net.udp = g_epic.transport(handoff);
#endif
    const bool have_peer = star || bool(g_net.udp) || learn_port || (g_lobby_game_socket && g_lobby_game_socket->set_peer(
        stv::net::Lobby::ip_text(handoff.peer_ip), handoff.peer_game_port, error));
    const bool resume_host = g_host_solo && handoff.host;
    const bool change_profile = !handoff.host && g_guest_room_profile && *g_guest_room_profile != g_enhanced;
    const bool ready = have_peer && (resume_host ||
        (change_profile ? select_profile(*g_guest_room_profile) : reset_coupled_game()));
    if (!ready) {
        if (!error.empty()) g_menu_status = "LAN start: " + error;
        const bool online = g_online_room, epic = g_epic_room;
        const auto password = g_room_password;
        close_lobby();
        if (resume_host) {
            reopen_solo_room(online, epic, password, "Guest connection lost. Your game continues.");
            return true;
        }
        g_menu = true; g_paused = true; sync_menu_input();
        return true;
    }
    if (!resume_host) g_record_local = g_host_solo = false;
    g_net.on = true;
    g_net.contestant = handoff.peer_name;
    g_net.host = handoff.host;
    g_net.peer = stv::net::Lobby::ip_text(handoff.peer_ip);
    g_net.port = handoff.host ? handoff.local_game_port : handoff.peer_game_port;
    if (star) {
        g_net.players = int(handoff.players);
        g_lobby_game_socket.reset();   // frees the room's game port for the hub
    } else if (!g_epic_room) g_net.udp = std::move(g_lobby_game_socket);
    configure_net_diagnostics();
    if (net_connect(g_rom_path)) {
        g_title_submenu = false;
        {
            if (g_lobby && (g_lobby->live() || g_lobby->established(handoff.session_token, GetTickCount64())))
                frontend_event("lobby_established", handoff.session_token, handoff.peer_name);
            else frontend_event("lobby_error", 0, "Game handshake completed without a live room handoff");
        }
        g_toast = g_net.live ? (g_net.host ? "Room open. Players can join anytime." :
                     "Online: you are player " + std::to_string(g_net.seat)) : g_net.players > 2
            ? (g_net.host ? "Online with " + std::to_string(g_net.players - 1) + " contestants: you are player 1"
                          : "Online: you are player " + std::to_string(g_net.seat) + " of " + std::to_string(g_net.players))
            : "Online with " + handoff.peer_name + ": you are player " + (g_net.host ? "1" : "2");
        if (!g_audio.ok()) g_toast += ". Audio output unavailable.";
        g_toast_until = GetTickCount64() + 5000;
        if (g_audio.ok()) g_menu_status.clear();
    } else {
        const bool restore_public = g_epic_room, restore_online = g_online_room;
        const auto restore_password = g_room_password;
        if (g_menu_status.empty()) g_menu_status = g_cancel_connect ? "Connection cancelled." : "Could not start the online game.";
        close_lobby();
        if (!g_net.host && g_net.local_cmos) g_m.cmos = *g_net.local_cmos;
        g_net = NetPlay{};
        if (resume_host) {
            reopen_solo_room(restore_online, restore_public, restore_password, "Guest connection lost. Your game continues.");
            return true;
        }
        if (!g_host_solo) (void)reset_coupled_game();
        g_menu = true; g_paused = true; sync_menu_input();
    }
    InvalidateRect(g_wnd, nullptr, FALSE);
    return true;
}

StartContext start_context(int player) {
    const Machine& owner=g_net.on && g_net.mr ? *g_net.mr : g_m;
    if (g_net.on && player == 0) player = g_net.seat - 1;
    if (player > 1) return StartContext::Other;   // a star session's P3/P4 seat
    const auto scene=game_scene_state(owner);
    const auto lives=owner.ram[((player ? 0x01086520u : 0x01086360u)-0x01000000u)>>4];
    if (scene == 0x30 && !g_net.on) return StartContext::Attract;
    if ((scene == 0x10 || scene == 0x18 || scene == 0x50) && lives == 0) return StartContext::Continue;
    return StartContext::Other;
}

BonusScreenContext bonus_screen_context() {
    const Machine& owner = g_net.on && g_net.mr ? *g_net.mr : g_m;
    BonusScreenContext ctx;
    ctx.online = g_net.on && bool(g_net.mr);
    ctx.host = g_net.host;
    ctx.active = owner.enhanced && owner.bonus_skip_enabled && stv::gsp::in_bonus_results_screen(owner);
    ctx.status = owner.ram[(0x010ee600u - 0x01000000u) >> 4];
    return ctx;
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
    case Fm::Turret: return g::turrets_has_active(g_m, id) ? 1 : 0;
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
    case I::Glow: case I::Sharpen:
    case I::Atmosphere: case I::ContactShadows: case I::WetMaterials:
    case I::HeatDistortion: case I::EmissiveSpill: case I::CinematicGrade: case I::RtBounce: case I::VolumetricLight: {
        const char* levels[]={"off","low","medium","high"};
        if(item==I::VolumetricLight) return levels[g_settings.vol_light];
        if(item==I::RtBounce) return levels[g_settings.rt_bounce];
        if(item==I::Glow) return levels[g_settings.glow];
        if(item==I::Sharpen) return levels[g_settings.sharpen];
        if(item==I::Atmosphere) return levels[g_settings.atmosphere];
        if(item==I::ContactShadows) return levels[g_settings.contact_shadows];
        if(item==I::WetMaterials) return levels[g_settings.wet_materials];
        if(item==I::HeatDistortion) return levels[g_settings.heat_distortion];
        if(item==I::EmissiveSpill) return levels[g_settings.emissive_spill];
        return levels[g_settings.cinematic_grade];
    }
    case I::SpriteRim: return g_settings.sprite_rim ? "on" : "off";
    case I::EnhanceAll: return g_settings.enhance ? "on" : "off";
    case I::RoomCinema: return stv::host::room_cinema_quality_name(unsigned(g_settings.room_cinema));
    case I::Particles: return g_settings.particles ? "on" : "off";
    case I::ParticleBudget: {
        static constexpr const char* budget[] = {"off", "250,000", "500,000", "1,000,000"};
        return budget[g_settings.particle_budget];
    }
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
    case I::PostPrismaticWaves: return g_settings.post_prismatic_waves ? "on" : "off";
    case I::PostHeatHaze: case I::PostRadialBlur:
    case I::PostBroadcastGlitch: case I::PostHalationGrain: case I::PostRoomGrade: {
        const char* levels[]={"off","low","medium","high"};
        const int value =
            item==I::PostHeatHaze?g_settings.post_heat_haze:
            item==I::PostRadialBlur?g_settings.post_radial_blur:
            item==I::PostBroadcastGlitch?g_settings.post_broadcast_glitch:
            item==I::PostHalationGrain?g_settings.post_halation_grain:
            g_settings.post_room_grade;
        return levels[std::clamp(value, 0, 3)];
    }
    case I::ReduceShake: return g_settings.reduce_shake ? "on" : "off";
    case I::ReduceFlashing: return g_settings.reduce_flashing ? "on" : "off";
    case I::ReduceMotion: return g_settings.reduce_motion ? "on" : "off";
    case I::WindowScale: return g_settings.window_scale ? std::to_string(g_settings.window_scale) + "x" : "automatic";
    case I::Fullscreen: return g_fullscreen ? "on" : "off";
    case I::FullscreenMode: return g_settings.exclusive_fullscreen ? "EXCLUSIVE" : "BORDERLESS";
    case I::MenuBackground: return g_settings.menu_3d ? "3D STUDIO" : "POSTER";
    case I::Scaling: return scale_name();
    case I::PixelFilter: return stv::host::video_filter_name(static_cast<stv::host::VideoFilterMode>(g_settings.filter));
    case I::RunAhead: return g_settings.run_ahead ? std::to_string(g_settings.run_ahead) + (g_settings.run_ahead == 1 ? " frame" : " frames") : "Off";
    case I::FrameRate: return g_settings.unlocked_fps ? "UNLOCKED" : "ARCADE (54.7 FPS)";
    case I::Vsync: if (g_settings.unlocked_fps) return g_settings.vsync ? "on (display refresh)" : "off (tearing)";
                   return g_settings.vsync ? "on (display sync)" : "off";
    case I::ShowFps: return g_settings.show_fps ? "on" : "off";
    case I::WeaponVariants: return g_settings.weapon_variants ? "on" : "off";
    case I::VariantNotify: return g_settings.variant_notify ? "on" : "off";
    case I::UpdateCheck: return g_settings.update_check ? "on" : "off";
    case I::ScorePopups: return g_settings.score_popups ? "on" : "off";
    case I::Announcer: {
        static constexpr const char* names[4] = {"off", "rarely", "normal", "frequent"};
        return names[std::clamp(g_settings.announcer, 0, 3)];
    }
    case I::RoomClearShow: return g_settings.room_clear_show ? "on" : "off";
    case I::PixelRimIntensity: return std::to_string(g_settings.pixel_rim_intensity) + "%";
    case I::PlayerMarker: {
        static constexpr const char* names[] = {"off", "split ring", "chevron", "P1 / P2", "pixel rim"};
        return names[std::clamp(g_settings.player_marker, 0, 4)];
    }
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
    case I::ServiceFactoryReset:
        return (!g_service_changed && stv::host::non_default_adjustments(g_m.cmos).empty()) ? "RANKED" : "UNRANKED";
    default:
        if (item >= I::ServicePricing && item <= I::ServiceMaxCredits)
            return stv::host::service::value_text(g_m.cmos,
                stv::host::service::kAdjusts[std::size_t(item) - std::size_t(I::ServicePricing)]);
        return "";
    }
}

const char* menu_help(stv::host::PcMenuItem item) {
    using I = stv::host::PcMenuItem;
    switch (item) {
    case I::Resume: return "RETURN TO THE SHOW";
    case I::LocalCoop: return g_enhanced ? "UP TO 4 PLAYERS / PADS 3-4 JOIN UNRANKED" : "TWO CONTESTANTS / ONE SHARED ARENA";
    case I::RoomScores: return "HIGH SCORES FROM SHARED GAMES ON THIS PC";
    case I::PublicBrowser: return "CHOOSE A GAME / FASTEST CONNECTIONS FIRST";
    case I::PublicHost: return "PLAY SOLO UNTIL PLAYER TWO DROPS IN";
    case I::Connections: return "LOCAL NETWORK AND DIRECT IP PLAY";
    case I::DirectJoin: return "CONNECT TO A HOST BY IPV4 ADDRESS OR NAME";
    case I::DirectHost: return g_enhanced ? "DIRECT IP / UP TO 4 PCS" : "OPEN AN ONLINE ROOM FOR A FRIEND";
    case I::FindRooms: return "FIND HOSTS ON YOUR LOCAL NETWORK";
    case I::HostGame: return g_enhanced ? "HOST UP TO 4 PCS ON YOUR LOCAL NETWORK" : "OPEN A ROOM ON YOUR LOCAL NETWORK";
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
    case I::ParticleBudget: return "GPU PARTICLES FOR BLASTS, POWER-UPS, WEAPONS AND ARENAS";
    case I::HardwareRT: return "DXR 1.1 / ROOM MOODS, LIVE LIGHTS AND SPRITE SHADOWS";
    case I::RtBounce: return "RADIANCE CASCADES / LIGHT BOUNCES OFF FLOORS, WALLS AND BLASTS";
    case I::VolumetricLight: return "RAY-TRACED BEAMS IN HAZE AND SMOKE / ACTORS CUT SHADOW SHAFTS";
    case I::Atmosphere: return "SUBTLE ROOM HAZE / LIGHT CONES / DRIFTING DUST";
    case I::SpriteRim: return "HUMAN PLAYER-ONLY RIM LIGHTING / STAND OUT IN ARENA CHAOS";
    case I::ContactShadows: return "CHEAP 2.5D GROUND CONTACT / HUD EXCLUDED";
    case I::WetMaterials: return "BLOOD / OIL SHEENS / RIPPLES AT SMOKE EDGES";
    case I::HeatDistortion: return "SHORT LOCAL WARP AROUND FIRE / NO FULL-SCREEN REFRACTION";
    case I::EmissiveSpill: return "DIRECTIONAL COLOR LEAK FROM BRIGHT SPRITES AND LAMPS";
    case I::CinematicGrade: return "SUBTLE PER-ROOM LUT-LIKE COLOR GRADE / HUD UNCHANGED";
    case I::RoomCinema: return "WORN STEEL, LAMPS AND BOSS MOOD IN EVERY ROOM / OFF: ARCADE PIXELS";
    case I::PostPrismaticWaves: return "4K CHROMATIC R/B SPLIT ALONG BLAST SHOCKWAVE RINGS / HUD EXEMPT";
    case I::PostHeatHaze: return "4K RISING THERMAL REFRACTION OVER FIRE AND BURNING WRECKS";
    case I::PostRadialBlur: return "BRIEF BLAST-CENTERED RADIAL ZOOM STREAK ON HEAVY EXPLOSIONS";
    case I::PostBroadcastGlitch: return "BRIEF 1990S LIVE TV CAMERA SYNC TEAR AND RF STATIC ON BIG HITS";
    case I::PostHalationGrain: return "WARM RED-ORANGE FILMIC HALATION, ANALOG GRAIN AND BLUE-NOISE DITHER";
    case I::PostRoomGrade: return "PER-ARENA 1990S BROADCAST SPLIT-TONE COLOR GRADE / HUD EXEMPT";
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
    case I::WeaponVariants: return "WIDESCREEN 325 CUSTOM WEAPONS, POWER-UPS & TURRETS / OFF = CLASSIC ARSENAL (UNRANKED)";
    case I::VariantNotify: return "PICKUP TOAST NAMES THE VARIANT / PRESENTATION ONLY";
    case I::UpdateCheck: return "MAIN MENU SHOWS A NOTICE WHEN A NEW VERSION IS OUT";
    case I::ScorePopups: return "KILL STREAK METER";
    case I::Announcer: return "ULTRA KILL! HE'S ON FIRE! / HOW OFTEN THE SHOW SHOUTS";
    case I::RoomClearShow: return "MARQUEE BANNER, ROOM STATS AND CONFETTI CANNONS";
    case I::PixelRimIntensity: return "ADJUST THE BRIGHTNESS OF PLAYER AND COMPANION OUTLINES. DEFAULT 40%";
    case I::PlayerMarker: return "SHOW FOOT MARKERS OR A BRIGHT PIXEL RIM";
    case I::ItemNames: return "NAMES EVERY WEAPON, POWER-UP AND PRIZE YOU PICK UP";
    case I::VisualPreset: return "{LR} LOW / MEDIUM / HIGH / ULTRA / ULTRA+ STUDIO LIGHTING";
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
    case I::FrameRate: return "ARCADE: CAPPED AT THE BOARD'S EXACT 54.7 FPS, ONE PICTURE PER GAME FRAME / UNLOCKED: NO FPS CAP, SMOOTH IN-BETWEEN FRAMES / USE VSYNC FOR DISPLAY SYNC / GAME SPEED STAYS EXACT";
    case I::Vsync: return "ON: PICTURES WAIT FOR THE DISPLAY REFRESH (DISPLAY SYNC, NO TEARING) / OFF: SHOWN AT ONCE, MAY TEAR / GAME SPEED STAYS EXACT";
    case I::PixelFilter: return stv::host::video_filter_hint(static_cast<stv::host::VideoFilterMode>(g_settings.filter));
    case I::Glow: return "BRIGHT-PIXEL LIGHT SPILL / NOT OBJECT LIGHTING";
    case I::Sharpen: return "CONTRAST-ADAPTIVE DETAIL / ZERO CHANGES NO PIXELS";
    case I::Scaling: return "CHOOSE HOW THE PICTURE FITS YOUR SCREEN";
    case I::FullscreenMode: return "BORDERLESS KEEPS ALT-TAB INSTANT / EXCLUSIVE CAN RAISE THE DISPLAY RATE";
    case I::MenuBackground: return "POSTER SKIPS THE 3D STUDIO / FOR SLOWER PCS";
    case I::StickDeadzone: return "RAISE TO STOP DRIFT / LOWER FOR SENSITIVITY";
    case I::Crosshair: return "WIDESCREEN RIGHT STICK AIM / CIRCLES EACH PLAYER";
    case I::ResetControls: return "RESTORE KEYBOARD AND CONTROLLER DEFAULTS";
    case I::ButtonPrompts: return "AUTO SHOWS THE KEYBOARD OR PAD YOU LAST USED (XBOX UNTIL A PAD IS KNOWN)";
    case I::Service: return "THE ARCADE'S OPERATOR SETTINGS / ARCADE AND WIDESCREEN / NON-FACTORY SCORES ARE UNRANKED";
    case I::ServiceFactoryReset:
        return "{A} EVERY SETTING BACK TO THE RETAIL FACTORY VALUE / ARCADE AND WIDESCREEN / ONLY FACTORY SETTINGS COUNT ON THE GLOBAL LEADERBOARD";
    default:
        if (item >= I::ServicePricing && item <= I::ServiceMaxCredits) {
            static const auto kHelp = [] {
                std::array<std::string, stv::host::service::kAdjusts.size()> h;
                for (std::size_t i = 0; i < h.size(); ++i)
                    h[i] = std::string("{LR} ") + stv::host::service::kAdjusts[i].help +
                           " / ARCADE AND WIDESCREEN";
                return h;
            }();
            return kHelp[std::size_t(item) - std::size_t(I::ServicePricing)].c_str();
        }
        return "{LR} ADJUSTS / SETTINGS SAVE AUTOMATICALLY";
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
    const int local = g_net.seat - 1;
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
    case I::RestartGame: return B::Restart;   case I::OperatorMenu: case I::SoundTest: case I::Service: return B::Wrench;
    case I::ServiceFactoryReset: return B::Restart;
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
    v.crumb = page == P::Main ? "" : (page == P::Options || page == P::Multiplayer) ? (g_pc_menu.in_game() ? "PAUSE" : "MAIN MENU") : "OPTIONS";
    static constexpr stv::host::BoardIcon kPageIcon[] = {
        stv::host::BoardIcon::Play, stv::host::BoardIcon::Monitor, stv::host::BoardIcon::Speaker, stv::host::BoardIcon::Pad,
        stv::host::BoardIcon::People, stv::host::BoardIcon::Spark, stv::host::BoardIcon::Gear, stv::host::BoardIcon::Antenna,
        stv::host::BoardIcon::Joystick, stv::host::BoardIcon::Wrench};
    v.icon = kPageIcon[std::min<std::size_t>(std::size_t(page), std::size(kPageIcon) - 1)];
    static bool was_service = false;   // each entry into Service may warn once more
    if (page == P::Service && !was_service) { g_service_warned = false; g_service_warning_open = false; }
    if (page != P::Service) g_service_warning_open = false;
    was_service = page == P::Service;
    if (page == P::Service && g_service_warning_open)
        v.warning = "THESE SETTINGS DIFFER FROM THE FACTORY DEFAULTS./SCORES WILL NO LONGER COUNT ON THE GLOBAL LEADERBOARD./"
                    "USE RESTORE FACTORY SETTINGS TO RANK AGAIN.";
    for (const auto& row : g_pc_menu.rows(menu_context())) {

        if (page == P::Main) {
            auto section = [&](const char* s) { stv::host::BoardRow r; r.label = s; r.kind = K::Section; v.rows.push_back(r); };
            if (row.item == I::Resume) section("BACK TO THE SHOW");
            if (row.item == I::Video) section("MAKE IT YOURS");
            if (row.item == I::RestartGame || (!g_started && row.item == I::OperatorMenu)) section("ARCADE & SESSION");
        }
        if (page == P::Service) {   // the original service menu's own page names
            auto section = [&](const char* s) { stv::host::BoardRow r; r.label = s; r.kind = K::Section; v.rows.push_back(r); };
            if (row.item == I::ServicePricing) section("GAME ADJUSTMENT");
            if (row.item == I::ServiceChute1) section("CUSTOM PRICING");
            if (row.item == I::OperatorMenu) section("AUDITS, TESTS & UTILITIES");
        }
        stv::host::BoardRow r;
        r.label = row.label;
        r.enabled = row.enabled;
        r.selected = row.selected;
        r.reason = row.unavailable_reason;
        r.kind = row.kind == stv::host::PcMenuRowKind::Submenu ? K::Submenu : row.kind == stv::host::PcMenuRowKind::Adjustment ? K::Adjust
               : row.kind == stv::host::PcMenuRowKind::Back ? K::Back : K::Command;
        r.value = menu_value(row.item);
        if (row.item == I::PixelRimIntensity) r.slider_percent = g_settings.pixel_rim_intensity;
        r.icon = menu_icon(row.item);
        if (row.item == I::ServiceFactoryReset) { r.hero = true; r.good = r.value == "RANKED"; }
        r.tag = r.label;
        for (char& c : r.tag) if (c >= 'a' && c <= 'z') c = char(c - 'a' + 'A');
        v.rows.push_back(std::move(r));
    }
    v.help = menu_help(g_pc_menu.selected_item());
    v.footer = !v.warning.empty() ? "{A} / {B} CONTINUE"
             : page == P::Main ? "{UD} MOVE   {A} SELECT   {B} BACK TO THE SHOW" : "{UD} MOVE   {LR} CHANGE   {A} SELECT   {B} BACK";
    return !v.rows.empty();
}

bool finish_deferred_present(HWND wnd) {
    if (!g_deferred_present_ready) return false;
    g_deferred_present_ready = false;
    const bool flushed = g_resident_effects.present();
    g_last_paint_ok = flushed;
    if (g_frame_ready && !g_menu && !g_paused && !g_connecting && IsWindowVisible(wnd) && !IsIconic(wnd)) {
        if (g_last_paint_ok) {
            g_present.record();
        } else if (!g_resident_effects.error().empty()) {
            ++g_present.failures;
        }
    }
    return g_last_paint_ok;
}

void render_frame(HWND wnd, bool from_wm_paint, bool defer_present) {
    sync_prompts();
    g_deferred_present_ready = false;
    RECT rc;
    GetClientRect(wnd, &rc);
    const int cw = rc.right, ch = rc.bottom;
    if (cw <= 0 || ch <= 0) {
        if (from_wm_paint) ValidateRect(wnd, nullptr);
        return;
    }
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
        const bool lb_open = lb_toast_open();
        if(g_lb_toasts.advance(g_menu||g_connecting?0.0:dt,lb_open)) g_lb_jingle.trigger(5);
        // Debug: STV_VARIANT_TOAST_DEMO=1 keeps two sample toasts on screen (screenshots).
        static const bool demo=GetEnvironmentVariableW(L"STV_VARIANT_TOAST_DEMO",nullptr,0)!=0;
        if(demo&&!g_menu&&!g_variant_toasts.active()){
            g_variant_toasts.push(0,std::uint8_t(stv::gsp::Variant::ShrapnelSpread));
            g_variant_toasts.push(1,std::uint8_t(stv::gsp::Variant::TwinSeekers));
        }
    }
    // Rebuild the crosshair every paint from the current aim and presented torso pivot,
    // matching the exact continuous sub-pixel formula (err - step * lag) of the sprite layer.
    namespace chx = stv::host::crosshair;
    static std::array<std::vector<chx::Pixel>, 2> cross_px;
    std::array<double, 2> cross_dx{}, cross_dy{};
    stv::host::ResidentEffects::CrosshairGpu gpu_cross[2]{};
    bool cross_any = false;
    for (int p = 0; p < 2; ++p) {
        cross_px[p].clear();
        const auto& t = g_crosshair[p];
        const auto& pv = g_crosshair_pivot[p];
        if (!pv.valid || g_menu || g_connecting || !g_frame_ready) continue;
        double angle = 0;
        if (!crosshair_angle(p, t, angle)) continue;
        const auto& mv = g_crosshair_motion[p];
        const auto& me = g_crosshair_motion_ext[p];
        const float sprite_lag = (smooth_motion() && !g_menu && !g_paused && !g_connecting)
                                     ? std::clamp(1.0f - (mv[3] + phase) / std::max(mv[2], 1.0f), 0.0f, 1.0f)
                                     : 0.0f;
        const double kick = t.prev_kick + (t.kick - t.prev_kick) * double(phase);
        const auto o = chx::orbit(angle, chx::kRadius + kick);
        const double fx = double(pv.x) + double(me[0]) - double(mv[0]) * double(sprite_lag) + o.x;
        const double fy = double(pv.y) + double(me[1]) - double(mv[1]) * double(sprite_lag) + o.y;
        gpu_cross[p] = {float(fx), float(fy), uint8_t(g_crosshair_style), t.flash > 0, true};
        if (!g_resident_ready) {
            const int ix = int(std::floor(fx)), iy = int(std::floor(fy));
            cross_dx[p] = fx - ix; cross_dy[p] = fy - iy;
            chx::rasterise(g_crosshair_style, p, ix, iy, false, t.flash > 0, cross_px[p]);
            cross_any |= !cross_px[p].empty();
        } else {
            cross_any = true;
        }
    }
    const bool toast_visible=g_variant_toasts.active()&&!g_menu&&!g_connecting;
    const bool ach_visible=g_ach_toasts.active()&&g_show_live&&g_ach_room_over&&!g_menu&&!g_connecting;
    const bool lb_visible=g_lb_toasts.visible()&&lb_toast_open()&&!g_menu&&!g_connecting;
    const bool show_visible=g_show_dc&&g_show_canvas.any()&&!g_menu&&!g_connecting&&g_frame_ready;
    const bool crosshair_visible=show_visible||cross_any;
    // Main menu: the presenter draws the live procedural arena behind the menu.
    // Title menu and the Options/Multiplayer pages opened from it share the booth.
    const bool menu_scene=(g_resident_ready||g_resident_prepared)&&(g_mode_menu||g_title_submenu)&&!g_connecting;
    const bool want_direct = g_resident_ready || menu_scene;
    // On the D3D11 path, game-show canvas & aim crosshairs render natively on GPU
    // (showOverlayPS), keeping the 4K GDI overlay completely off during live play.
    bool overlay=g_menu||g_paused||g_m.stop||g_connecting||!g_status.empty()||(!g_toast.empty()&&GetTickCount64()<g_toast_until)||g_settings.show_fps||toast_visible||ach_visible||lb_visible||(!want_direct && crosshair_visible)||(g_lbr.active()&&!g_lbr_launch);
    // Exclusive fullscreen avoids the desktop compositor copy and can raise the
    // display rate on high-refresh / variable-refresh monitors; borderless keeps
    // Alt-Tab instant. Applies only while the fullscreen window is focused.
    const bool want_exclusive = g_settings.exclusive_fullscreen && g_fullscreen &&
        GetForegroundWindow()==wnd && !IsIconic(wnd);
    if(g_resident_ready)g_resident_effects.set_exclusive_fullscreen(want_exclusive);
    static LARGE_INTEGER scene_start{};
    LARGE_INTEGER qpc{}, qpf{}; QueryPerformanceCounter(&qpc); qpf.QuadPart = LONGLONG(qpc_freq());
    if (g_mode_menu || g_title_submenu) { if (g_menu_frames_rendered < 2) ++g_menu_frames_rendered; }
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
    // Use the same all-time Widescreen standings as the browser. Offline, an error, an empty board
    // or a cached page older than ten minutes drops the cards and the monitors
    // fall back to the standard images until a fresh fetch succeeds.
    if(menu_scene&&GetTickCount64()>=leader_poll){
        leader_poll=GetTickCount64()+2000;
        const bool usable=g_menu_font_ready&&g_lb_client.started()&&g_lb_client.configured();
        static const stv::host::WideStandings empty;
        const auto& page=usable?g_global_lb.menu_standings(g_lb_client,lb_now()):empty;
        const bool live=usable&&!g_lb_client.offline()&&g_lb_client.last_error().empty()&&
                        !page.rows.empty()&&lb_now()-page.fetched<=600;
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
    if(g_menu_feed_lost){g_menu_feed_lost=false;feed_uploaded=-1;leaders_changed=true;}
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
    // The live booth is the heaviest shader in the player. A GPU timeout (TDR)
    // or a failing draw there used to leave the menu black until restart: the
    // device-loss recovery only ran with game frames. Rebuild the device here
    // and show the static poster for the rest of the session instead.
    static bool booth_fault=false;
    static int booth_draw_failures=0;
    if(menu_scene&&g_resident_effects.device_lost()){
        const bool was_3d=g_settings.menu_3d&&!booth_fault;
        const bool recovered=g_resident_effects.recover(g_settings.hardware_rt);
        g_menu_feed_lost=true;
        if(was_3d){booth_fault=true;g_menu_status="3D studio turned off for this session: the graphics driver reset.";}
        write_player_log(std::string("menu: graphics device lost (3D studio ")+(was_3d?"on":"off")+"), recovery "+(recovered?"ok":"failed: "+g_resident_effects.error()));
        frontend_event("gpu_device_reset", recovered ? 1 : 0, g_resident_effects.error());
    }
    if(g_resident_ready||g_resident_prepared)g_resident_effects.set_menu_scene(menu_scene,
        float(std::fmod(double(qpc.QuadPart-scene_start.QuadPart)/double(qpf.QuadPart)+4.0,3600.0)),
        g_menu_scene_scale,g_settings.reduce_motion||g_settings.reduce_flashing,!g_settings.menu_3d||booth_fault);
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
        if(g_setup!=SetupStep::None||g_char_select.is_open()||g_companions_select.is_open()||g_ach_browser.is_open()||g_compendium.is_open()||g_ency.is_open()||g_global_lb.is_open()||
           g_confirm!=ConfirmAction::None||g_service_warning_open||!g_menu_status.empty())g_menu_input_tick=tick;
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
        rv.clip=v.clip;rv.flash=v.flash;rv.chroma=v.chroma;rv.burst=v.burst;rv.pulse=v.pulse;
        g_resident_effects.replay_view(rv);
    }else g_resident_effects.replay_view({});
    // Paused, menus and lobbies show the newest picture exactly (-1 = no glide).
    g_resident_effects.set_motion_lag(smooth_motion() && !g_menu && !g_paused && !g_connecting ? 1.f-phase : -1.f);
    if (want_direct) {
        if (show_visible && g_show_canvas.px && g_show_canvas.w > 0 && g_show_canvas.h > 0)
            g_resident_effects.set_show_layer(
                std::span<const uint32_t>(g_show_canvas.px, std::size_t(g_show_canvas.w) * std::size_t(g_show_canvas.h)),
                g_show_canvas.w, g_show_canvas.h, g_show_canvas_serial);
        else
            g_resident_effects.set_show_layer({}, 0, 0, 0);
        g_resident_effects.set_crosshairs(gpu_cross);
    }
    const bool pan_active = smooth_motion() && !g_menu && !g_paused && !g_connecting && g_camera.panning();
    bool direct = want_direct && g_resident_effects.draw(wnd,cw,ch,x0,y0,w,h,g_settings,overlay,one_shot,
        g_camera.offset(g_camera.dx,phase)+traumaX,g_camera.offset(g_camera.dy,phase)+traumaY,baseW,baseH,zoom,pan_active);
    if(menu_scene&&want_direct&&g_settings.menu_3d&&!booth_fault){
        // Three failed booth draws in a row (not a device loss): fall back to the poster.
        if(direct)booth_draw_failures=0;
        else if(++booth_draw_failures>=3){
            booth_fault=true;g_menu_status="3D studio turned off for this session: "+g_resident_effects.error();
            write_player_log("menu: 3D studio draw failed: "+g_resident_effects.error());
        }
    }
    // Validate the window without touching its GDI DC when D3D11 is active:
    // BeginPaint/EndPaint invalidates the DWM GDI redirection surface and
    // disqualifies Windows 11 Hardware Independent Flip / VRR!
    PAINTSTRUCT ps{};
    bool used_begin_paint = false;
    HDC window_dc = nullptr;
    HDC dc = nullptr;
    static MenuPaintSurface menu_surface;
    HDC buffered = nullptr;
    bool drew_image = direct;
    if (direct) {
        if (from_wm_paint) ValidateRect(wnd, nullptr);
        if (overlay) dc = static_cast<HDC>(g_resident_effects.overlay_dc());
    } else {
        // Software GDI fallback (GPU unavailable/lost): acquire window DC here only.
        if (from_wm_paint) { window_dc = BeginPaint(wnd, &ps); used_begin_paint = true; }
        else window_dc = GetDC(wnd);
        dc = window_dc;
        if (!dc) return;
        if (zoom > 0) {
            const int zoomW = std::max(w, int(w * (1.f + zoom))), zoomH = std::max(h, int(h * (1.f + zoom)));
            x0 -= (zoomW - w) / 2; y0 -= (zoomH - h) / 2; w = zoomW; h = zoomH;
        }
        if (g_menu || (g_connecting && g_lobby)) {
            buffered = menu_surface.acquire(window_dc,cw,ch);
            if (buffered) dc = buffered;
        }
        // Populate software crosshair pixels if GPU draw just failed mid-frame.
        if (cross_any && cross_px[0].empty() && cross_px[1].empty()) {
            for (int p = 0; p < 2; ++p) {
                if (!gpu_cross[p].active) continue;
                const int ix = int(std::floor(gpu_cross[p].cx)), iy = int(std::floor(gpu_cross[p].cy));
                cross_dx[p] = double(gpu_cross[p].cx) - ix; cross_dy[p] = double(gpu_cross[p].cy) - iy;
                chx::rasterise(chx::Style(gpu_cross[p].style), p, ix, iy, false, gpu_cross[p].flash, cross_px[p]);
            }
        }
        HBRUSH black = HBRUSH(GetStockObject(BLACK_BRUSH));
        RECT bars[4] = {{0, 0, cw, y0}, {0, y0 + h, cw, ch}, {0, y0, x0, y0 + h}, {x0 + w, y0, cw, y0 + h}};
        for (auto& b : bars) FillRect(dc, &b, black);
        SetStretchBltMode(dc, COLORONCOLOR);
        if(g_resident_ready){
            g_menu_status="GPU presentation: "+g_resident_effects.error();
            { static std::string logged; if(logged!=g_menu_status){ logged=g_menu_status; write_player_log(g_menu_status); } }
            build_software_frame(g_net.on && g_net.mr ? *g_net.mr : g_m);
        }
        if(g_pixels.size()<std::size_t(g_frame_width)*VIS_H)g_pixels.resize(std::size_t(g_frame_width)*VIS_H);
        // Explicit device-error fallback displays only the untouched arcade image.
        int result=StretchDIBits(dc,x0,y0,w,h,0,0,g_frame_width,VIS_H,g_pixels.data(),&bi,DIB_RGB_COLORS,SRCCOPY);
        drew_image=result!=0&&result!=int(GDI_ERROR);
    }
    g_present.destination = {x0, y0, x0 + w, y0 + h};
    g_present.client_width = cw; g_present.client_height = ch;
    g_outfit_preview = -1;
    if (dc) {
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
        stv::host::MenuDialog dialog;
        using D = stv::host::MenuDialog::Kind;
        const auto board_ms = g_settings.reduce_flashing ? 0ull : GetTickCount64();
        int footer_lines = 0;
        if (g_connecting) {
            lines={"SMASH T.V.", "[ CONNECTING CONTESTANTS ]", g_status, "{B} CANCEL"};
            dialog.title = "CONNECTING CONTESTANTS";
            dialog.add(D::Note, g_status.empty() ? "WAITING FOR THE OTHER PLAYER..." : g_status);
            dialog.footer = lines.back();
        } else if (g_confirm == ConfirmAction::Unranked) {   // START with non-factory Service settings
            const auto changed = stv::host::non_default_adjustments(g_m.cmos);
            lines.push_back("! UNRANKED GAME !");
            if (g_service_changed || !changed.empty()) {
                lines.push_back(changed.empty() ? "Service settings were changed since power-on."
                                                : "Service settings are not the factory defaults:");
                if (!changed.empty()) lines.push_back(stv::host::adjustment_list(changed));
                lines.push_back("Scores will not count on the global leaderboard.");
            }
            lines.push_back("");
            lines.push_back(g_confirm_yes ? "  Back" : "> Back");
            lines.push_back(g_confirm_yes ? "> OK - play unranked" : "  OK - play unranked");
            lines.push_back("{UD} CHOOSE   {A} SELECT   {B} BACK");
        } else if (g_confirm != ConfirmAction::None) {
            const bool close_room = g_confirm == ConfirmAction::Disconnect && g_epic_room && (g_host_solo || g_net.host);
            const char* action = g_confirm == ConfirmAction::Quit ? "Quit to desktop" :
                g_confirm == ConfirmAction::MainMenu ? "Return to main menu" :
                g_confirm == ConfirmAction::Restart ? "Restart game" :
                close_room ? "Close public room" : "Leave online game";
            lines.push_back(std::string(action) + "?");
            lines.push_back(g_net.live && !g_net.host ? "The other players will keep playing." :
                g_net.live && g_net.host && g_confirm == ConfirmAction::Disconnect ?
                    "Guests will disconnect. You will continue offline." :
                close_room ? "You will continue playing solo." :
                g_mode_menu ? "Smash T.V. will close." : "The current game will end.");
            lines.push_back("");
            lines.push_back(g_confirm_yes ? "  Cancel" : "> Cancel");
            lines.push_back(std::string(g_confirm_yes ? "> " : "  ") + action);
            lines.push_back("{UD} CHOOSE   {A} SELECT   {B} BACK");
        } else if (g_setup == SetupStep::Difficulty || g_setup == SetupStep::AskCompanions) {   // plain-text fallback of the setup panel
            const bool ask = g_setup == SetupStep::AskCompanions;
            lines.push_back(ask ? "BRING AI COMPANIONS?" : "CHOOSE YOUR DIFFICULTY");
            lines.push_back("");
            for (int i = 0; i < (ask ? 2 : 3); ++i)
                lines.push_back(std::string(i == g_setup_choice ? "> " : "  ") +
                                (ask ? stv::host::kCompanionChoices[i].label : stv::host::kDifficultyChoices[i].label));
            lines.push_back("{UD} CHOOSE   {A} SELECT   {B} BACK");
        } else if (g_mode_menu) {
            lines = {"SMASH T.V.", "[ MAIN MENU ]", ""};
            const std::string rows[] = {std::string("GAME  - < ") + stv::host::game_mode_label(g_enhanced) + " >",
                                        "PLAY", "MULTIPLAYER", quick_join_ready() ? "QUICK JOIN" : "QUICK JOIN (NO OPEN GAMES)",
                                        "OPTIONS", "GLOBAL LEADERBOARDS", "ACHIEVEMENTS", "COMPENDIUM", "ENCYCLOPEDIA", "EXIT"};
            for (int i = 0; i <= stv::host::kMainMenuRows; ++i) lines.push_back(std::string(i == g_mode_selection ? "> " : "  ") + rows[i]);
            lines.push_back("");
            lines.push_back("{UD} MOVE   {A} SELECT");
        } else if (g_room_scores_open) {
            lines.push_back(g_enhanced ? "ROOM HIGH SCORES  /  WIDESCREEN" : "ROOM HIGH SCORES  /  ARCADE");
            dialog.title = lines.front();
            for (const auto& row : room_scores()) {
                char text[64]{};
                std::snprintf(text,sizeof text,"%02X%02X%02X%02X     %c%c%c",row[0],row[1],row[2],row[3],
                    row[4]>=32 && row[4]<127 ? row[4] : ' ', row[5]>=32 && row[5]<127 ? row[5] : ' ',
                    row[6]>=32 && row[6]<127 ? row[6] : ' ');
                lines.push_back(text);
                dialog.add(D::Score, lines.back().substr(lines.back().size() - 3), lines.back().substr(0, 8));
            }
            if (lines.size()==1) lines.push_back("No shared scores recorded yet.");
            if (dialog.rows.empty()) dialog.add(D::Note, lines.back());
            lines.push_back("{B} BACK");
            dialog.footer = lines.back();
        } else if (g_pad_controls) {
            lines.push_back("PAD CONTROLS - PLAYER " + std::to_string(g_pad_player + 1));
            lines.push_back(g_pad_capture ? "PRESS THIS PLAYER'S BUTTON   {RB} CLEAR   {START:ESC} CANCEL"
                                         : "{UD} ACTION   {LR} PLAYER   {A} BIND   {B} BACK   {X:BKSP} DEFAULTS");
            lines.push_back("Left stick moves, right stick fires; binding a stick direction replaces");
            lines.push_back("that stick's analog role. A duplicate binding swaps actions.");
            lines.push_back("");
            board_view = {};
            board_view.title = lines.front();
            board_view.crumb = "CONTROLS";
            board_view.icon = stv::host::BoardIcon::Pad;
            board_view.help = g_pad_capture ? "PRESS A BUTTON ON THIS PLAYER'S PAD" :
                "LEFT STICK MOVES. RIGHT STICK FIRES. BINDING A DIRECTION REPLACES THAT STICK'S ANALOG ROLE. DUPLICATES SWAP.";
            board_view.footer = lines[1];
            board_ready = true;
            for (int i = 0; i < 10; ++i) {
                const int action = pad_action_for(g_pad_player, i);
                stv::host::BoardRow binding;
                binding.label = kActionNames[action];
                binding.selected = i == g_pad_selection;
                binding.value = binding.selected && g_pad_capture ? "PRESS BUTTON" : pad_button_name(g_pad_bindings.buttons[action]);
                board_view.rows.push_back(std::move(binding));
                lines.push_back(std::string(i == g_pad_selection ? "> " : "  ") + kActionNames[action] + ": " +
                                pad_button_name(g_pad_bindings.buttons[action]));
            }
            if (!g_toast.empty() && GetTickCount64() < g_toast_until) lines.push_back(g_toast);
        } else if (g_remap >= 0) {
            lines.push_back("CONTROLS  (Esc keeps the current key, Backspace restores defaults)");
            lines.push_back("");
            board_view = {};
            board_view.title = "KEYBOARD CONTROLS";
            board_view.crumb = "CONTROLS";
            board_view.icon = stv::host::BoardIcon::Joystick;
            board_view.help = "PRESS A KEY FOR THIS ACTION.  " + std::to_string(g_remap + 1) + " OF " + std::to_string(ACTION_COUNT);
            board_view.footer = "ESC  KEEP CURRENT KEY     BACKSPACE  RESTORE DEFAULTS";
            board_ready = true;
            for (int i = 0; i < ACTION_COUNT; ++i) {
                stv::host::BoardRow binding;
                binding.label = kActionNames[i];
                binding.value = key_name(g_keys[i]);
                binding.selected = i == g_remap;
                board_view.rows.push_back(std::move(binding));
                lines.push_back(std::string(i == g_remap ? "> " : "  ") + kActionNames[i] + ":  " + key_name(g_keys[i]) +
                                (i == g_remap ? "   <- press a key" : ""));
            }
        } else if (g_name_edit) {
            lines.push_back("PLAYER NAME");
            lines.push_back(g_name_draft + (g_name_draft.size() < 10 ? "_" : ""));
            lines.push_back(std::string(g_name_cursor, ' ') + "^");
            lines.push_back("Type a name, or use the controller:");
            lines.push_back("{LR} POSITION   {UD} CHANGE LETTER");
            lines.push_back("{A} SAVE   {B} CANCEL   {X:BKSP} DELETE");
            dialog.title = lines.front();
            auto name = lines[1];
            if (g_name_cursor < name.size()) name.replace(g_name_cursor, 1, "[" + name.substr(g_name_cursor, 1) + "]");
            dialog.add(D::Field, name);
            dialog.add(D::Note, "TYPE OR USE  {LR} POSITION   {UD} LETTER");
            dialog.footer = lines.back();
        } else if (g_password_prompt != PasswordPrompt::None) {
            lines.push_back(g_password_prompt==PasswordPrompt::Host ? "HOST PUBLIC GAME" : "LOCKED GAME");
            lines.push_back(g_password_prompt==PasswordPrompt::Host ? "Optional password (leave blank for open play)" : "Enter the room password");
            std::string masked(g_password_draft.size(), '*');
            if (g_password_cursor<masked.size()) masked.replace(g_password_cursor,1,"["+g_password_draft.substr(g_password_cursor,1)+"]");
            else masked += "_";
            lines.push_back("> " + masked);
            lines.push_back("TYPE, OR {UD} LETTER   {LR} POSITION");
            lines.push_back("{A} CONTINUE   {B} BACK");
            dialog.title = lines.front();
            dialog.add(D::Note, lines[1]);
            dialog.add(D::Field, masked);
            dialog.add(D::Note, lines[3]);
            dialog.footer = lines.back();
        } else if (g_join_edit) {
            lines.push_back("JOIN BY ADDRESS");
            std::string address;
            for (wchar_t c : g_join_addr) address.push_back(char(c));
            lines.push_back(address + "_");
            lines.push_back("Type host[:port] or paste with Ctrl+V. Enter joins.");
            lines.push_back("Same network? Use Join LAN game.");
            dialog.title = lines.front();
            dialog.add(D::Note, "HOSTNAME OR IP ADDRESS WITH OPTIONAL PORT");
            dialog.add(D::Field, address.size() > 36 ? "..." + address.substr(address.size() - 33) + "_" : lines[1]);
            dialog.add(D::Note, lines.back());
            dialog.footer = "CTRL+V  PASTE    ENTER  JOIN    ESC  BACK";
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
            if (dialog.rows.empty()) dialog.add(D::Note, lines.back());
            lines.push_back("{B} BACK");
            dialog.footer = lines.back();
            footer_lines = 3;
            board_ready = build_board_view(board_view);
        }
        if (g_confirm != ConfirmAction::None && !g_connecting) {
            dialog.title = lines.front();
            for (size_t i = 1; i + 3 < lines.size(); ++i)
                for (auto& part : stv::host::board_wrap(lines[i], 48)) dialog.add(D::Note, std::move(part));
            for (size_t i = lines.size() - 3; i + 1 < lines.size(); ++i)
                dialog.add(lines[i][0] == '>' ? D::Selected : D::Action, lines[i].substr(2));
            dialog.footer = lines.back();
        } else if (browser_lines && !g_room_browser) {
            dialog.title = lines.front();
            for (size_t i = 1; i < lines.size(); ++i) {
                const auto& line = lines[i];
                if (line.empty()) continue;
                if (line == "{B} LEAVE ROOM") dialog.footer = line;
                else if (line.starts_with("> ")) dialog.add(D::Selected, line.substr(2));
                else if (line.starts_with("P1  ") || line.starts_with("P2  ") ||
                         line.starts_with("P3  ") || line.starts_with("P4  "))
                    dialog.add(D::Member, line.substr(0,2), line.substr(4));
                else dialog.add(D::Note, line);
            }
        }
        if (!g_menu_status.empty()) {
            lines.push_back("");
            lines.push_back(g_menu_status);
            if (footer_lines) footer_lines += 2;
        }
        if (g_setup == SetupStep::Difficulty && g_confirm == ConfirmAction::None && g_menu_font_ready) {
            stv::host::arcade_setup_panel(dc, cw, ch, g_menu_font, "CHOOSE YOUR DIFFICULTY",
                                          "YOUR LEADERBOARD SCORE SHOWS THE DIFFICULTY YOU PLAYED",
                                          stv::host::kDifficultyChoices, 3, g_setup_choice, board_ms);
        } else if (g_setup == SetupStep::AskCompanions && g_confirm == ConfirmAction::None && g_menu_font_ready) {
            stv::host::arcade_setup_panel(dc, cw, ch, g_menu_font, "BRING AI COMPANIONS?", "PLAYER 1 PICKS THE BODYGUARDS",
                                          stv::host::kCompanionChoices, 2, g_setup_choice, board_ms);
        } else if (g_char_select.is_open() && g_confirm == ConfirmAction::None) {
            g_char_select.draw(dc, cw, ch, g_menu_font_ready ? &g_menu_font : nullptr, g_net.on && g_net.mr ? *g_net.mr : g_m,
                               g_settings.character, g_settings.outfit, GetTickCount64(), &g_settings.character_kills);
        } else if (g_companions_select.is_open() && g_confirm == ConfirmAction::None) {
            g_companions_select.draw(dc, cw, ch, g_menu_font_ready ? &g_menu_font : nullptr, g_net.on && g_net.mr ? *g_net.mr : g_m,
                                     g_settings.companions, g_settings.character, g_enhanced, GetTickCount64());
        } else if (g_ach_browser.is_open() && g_confirm == ConfirmAction::None) {
            g_ach_browser.draw(dc, cw, ch, g_menu_font_ready ? &g_menu_font : nullptr, g_achievements.profile(), GetTickCount64());
        } else if (g_compendium.is_open() && g_confirm == ConfirmAction::None) {
            g_compendium.draw(dc, cw, ch, g_menu_font_ready ? &g_menu_font : nullptr, g_achievements.profile(), GetTickCount64(),
                             g_m.gfx.empty() ? nullptr : (g_net.on && g_net.mr ? g_net.mr.get() : &g_m), g_settings.character[0], g_settings.outfit[0]);
        } else if (g_ency.is_open() && g_confirm == ConfirmAction::None) {
            g_ency.draw(dc, cw, ch, g_menu_font_ready ? &g_menu_font : nullptr, g_net.on && g_net.mr ? *g_net.mr : g_m, GetTickCount64());
        } else if (g_global_lb.is_open() && g_confirm == ConfirmAction::None) {
            g_global_lb.draw(dc, cw, ch, g_menu_font_ready ? &g_menu_font : nullptr, g_lb_client, lb_now());
        } else if(g_mode_menu && g_confirm == ConfirmAction::None && !g_connecting) {
            const auto layout=stv::host::arcade_title_layout(cw,ch);
            if(g_menu_font_ready&&live_scene)
            {
                stv::host::arcade_scene_controls(dc,cw,ch,g_menu_font,g_mode_selection,g_enhanced,GetTickCount64(),quick_join_ready());
                stv::host::arcade_online_badge(dc,cw,ch,g_menu_font,online_census(),GetTickCount64(),g_settings.reduce_flashing);
            }
            else if(g_menu_font_ready)
                stv::host::arcade_title_controls(dc,cw,ch,g_menu_font,g_mode_selection,g_enhanced,GetTickCount64(),quick_join_ready());
            else
                stv::host::draw_pc_menu(dc,cw,ch,std::move(lines),nullptr,&layout.controls);
            if(g_menu_font_ready&&(!g_menu_status.empty() || (g_settings.update_check&&g_update_check.available()))) {
                // Keep status and update notices above the main menu card.
                const RECT menu=live_scene?stv::host::arcade_scene_panel(cw,ch):layout.controls;
                // Scaled from the client height and kept inside the space above the
                // (now taller) card so it never clips off the top of the window.
                const int room=int(menu.top);
                const int gap=std::max(4,ch/90);
                const int bh=std::clamp(ch*55/1000,16,std::max(16,room-2*gap)),unit=std::max(1,bh/14);
                const int top=std::max(0,room-gap-bh);
                const COLORREF paper=RGB(127,26,28),gold=RGB(255,212,78);
                auto fill=[&](int l,int t,int r,int b,COLORREF c){
                    RECT r_{l,t,r,b};SetDCBrushColor(dc,c);FillRect(dc,&r_,static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
                };
                fill(menu.left,top,menu.right,top+bh,paper);
                fill(menu.left,top,menu.right,top+unit,gold);
                fill(menu.left,top+bh-unit,menu.right,top+bh,gold);
                RECT box{menu.left+bh/4,top+bh/5,menu.right-bh/4,top+bh-bh/5};
                g_menu_font.draw(dc,box,g_menu_status.empty() ? "UPDATE AVAILABLE" : g_menu_status,true,gold,paper,DT_CENTER);
            }
        } else {
            stv::host::RoomBoard board;
            if (!dialog.title.empty() && g_menu_font_ready) {
                dialog.status = g_menu_status;
                stv::host::draw_menu_dialog(dc,cw,ch,g_menu_font,dialog,board_ms);
            } else if (browser_lines && g_menu_font_ready && g_confirm == ConfirmAction::None && room_board(board))
                stv::host::draw_room_board(dc,cw,ch,g_menu_font,board,board_ms);
            else if (board_ready && g_menu_font_ready && g_confirm == ConfirmAction::None) {
                board_view.status = g_pad_controls && !g_toast.empty() && GetTickCount64() < g_toast_until
                                  ? g_toast : g_menu_status;
                stv::host::draw_options_board(dc,cw,ch,g_menu_font,board_view,board_ms,draw_crosshair_preview);
            }
            else stv::host::draw_pc_menu(dc,cw,ch,std::move(lines),g_menu_font_ready?&g_menu_font:nullptr,
                                         nullptr,footer_lines,draw_crosshair_preview);
        }
    } else if (!g_lbr.active() && (g_paused || g_m.stop || !g_status.empty())) {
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
    if (!direct && crosshair_visible) {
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
        const stv::gsp::Machine& hud_m = g_net.on && g_net.mr ? *g_net.mr : g_m;
        for (const auto& view : g_variant_toasts.views()) {
            const int player = view.toast->player;
            const int reserve = wide_hud ? stv::gsp::extra_players_hud_extent(hud_m, player & 1) : 0;
            const auto room = stv::host::toast_place(player, wide_hud, g_frame_width, VIS_H, x0, y0, w, h, unit, 0, reserve);
            const auto layout = stv::host::toast_layout(*view.toast, unit, room.max_width);
            stv::host::render_toast(*view.toast, layout, keyed, card);
            const auto at = stv::host::toast_place(player, wide_hud, g_frame_width, VIS_H, x0, y0, w, h,
                                                   layout.unit, layout.width, reserve);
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
        const int reserve = wide_hud ? stv::gsp::extra_players_hud_extent(g_net.on && g_net.mr ? *g_net.mr : g_m, 0) : 0;
        const auto room = stv::host::toast_place(0, wide_hud, g_frame_width, VIS_H, x0, y0, w, h, unit, 0, reserve);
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
        // Centered lower-third broadcast chyron: appears right after the slo-mo
        // replay ends (or as soon as the round ends if replay is disabled).
        const auto& card = *g_lb_toasts.front();
        const int unit = stv::host::toast_unit(w, h);
        const auto room = stv::host::leaderboard_place(x0, y0, w, h, unit, 0, 0, 1.f);
        const auto layout = stv::host::leaderboard_layout(card, unit, room.max_width);
        static std::vector<std::uint32_t> pixels;
        stv::host::render_leaderboard(card, layout, direct, pixels);
        const float shown = stv::host::LeaderboardToastQueue::shown(card);
        const auto at = stv::host::leaderboard_place(x0, y0, w, h, layout.unit, layout.width, layout.height, shown);
        blit_card(at.x, at.y, pixels, layout.width, layout.height, shown);
    }
    if (g_lbr.active() && !g_lbr_launch && !g_menu) draw_replay_overlay(dc, cw, ch);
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
    } // if (dc)
    if (direct && defer_present) {
        // Submit all GPU rendering work immediately so the GPU finishes well
        // ahead of our precision VRR flip timestamp.
        g_resident_effects.flush();
        g_deferred_present_ready = true;
        return;
    }
    if (buffered) drew_image = BitBlt(window_dc,0,0,cw,ch,buffered,0,0,SRCCOPY) != FALSE;
    const bool flushed = direct ? g_resident_effects.present() : GdiFlush() != FALSE;
    if (used_begin_paint) EndPaint(wnd, &ps);
    else if (window_dc) ReleaseDC(wnd, window_dc);
    g_last_paint_ok = drew_image && flushed;
    if (g_frame_ready && !g_menu && !g_paused && !g_connecting && IsWindowVisible(wnd) && !IsIconic(wnd)) {
        if (g_last_paint_ok) {
            g_present.record();
            // Only the wait runs elsewhere. The completed GDI draw and every
            // game/audio action retain their original single-thread ownership.
            if (use_compositor_sync()) (void)g_compositor.request();
        } else {
            if(!direct || !g_resident_effects.error().empty())++g_present.failures;
        }
    }
}

// Main menu START: leave the title flow and play.
void start_from_title() {
    g_record_local = true;
    if (!g_preboot_frames) {   // otherwise kept from power-on by the menu pre-boot
        g_room_boot_cmos = g_m.cmos;
        g_room_history.clear(); g_room_frames = 0;
    }
    if (g_enhanced && (g_char_select.player_joined(2) || g_char_select.player_joined(3))) {
        g_toast = "P3/P4: BACK for credit, A to join once P1 or P2 starts. Unranked.";
        g_toast_until = GetTickCount64() + 6500;
    }
    frontend_event("title_start", g_enhanced);
    g_mode_menu = g_menu = g_paused = false;
    sync_menu_input();
}
// PLAY setup. Each step leads to the next; Back returns to the step before it, and from the
// first step to the main menu. The contestant and companion pages close themselves, so
// setup_page_closed() carries the setup on from how they were left.
void setup_enter(SetupStep step) {
    g_setup = step;
    switch (step) {
    case SetupStep::Difficulty: g_setup_choice = std::clamp(g_settings.difficulty, 0, stv::gsp::kDifficultyCount - 1); break;
    case SetupStep::Character:
        if (g_char_kills_dirty) save_preferences();
        g_char_select.open(g_enhanced);
        break;
    case SetupStep::AskCompanions: g_setup_choice = g_settings.active_companion_count() > 0 ? 1 : 0; break;
    case SetupStep::Companions: g_companions_select.open(g_settings.companions); break;
    case SetupStep::None: break;
    }
}
void setup_begin() { setup_enter(g_enhanced ? SetupStep::Difficulty : SetupStep::Character); }
void setup_back() {
    switch (g_setup) {
    case SetupStep::Character: if (g_enhanced) { setup_enter(SetupStep::Difficulty); break; } [[fallthrough]];
    case SetupStep::Difficulty: case SetupStep::None: g_setup = SetupStep::None; break;
    case SetupStep::AskCompanions: setup_enter(SetupStep::Character); break;
    case SetupStep::Companions: setup_enter(SetupStep::Character); break;   // B: back to the contestants
    }
}
// The setup is complete: play (after the unranked notice when Service settings are not factory).
void setup_launch() {
    g_setup = SetupStep::None;
    g_difficulty = g_enhanced ? std::uint8_t(std::clamp(g_settings.difficulty, 0, stv::gsp::kDifficultyCount - 1)) : std::uint8_t(0);
    apply_difficulty(g_m);
    apply_companions(g_m);
    if (g_service_changed || (stv::host::service::ready(g_m.cmos) && !stv::host::non_default_adjustments(g_m.cmos).empty())) {
        g_confirm = ConfirmAction::Unranked; g_confirm_yes = false;
    } else {
        start_from_title();
    }
}
// The highlighted plate of the Difficulty / AskCompanions step was chosen.
void setup_accept() {
    if (g_setup == SetupStep::Difficulty) {
        g_settings.difficulty = std::clamp(g_setup_choice, 0, stv::gsp::kDifficultyCount - 1);
        save_preferences();
        setup_enter(SetupStep::Character);
    } else if (g_setup == SetupStep::AskCompanions) {
        if (g_setup_choice == 1) { setup_enter(SetupStep::Companions); return; }
        bool changed = false;   // going in alone: the roster keeps its characters, switched off
        for (auto& c : g_settings.companions) { changed |= c.enabled; c.enabled = false; }
        if (changed) save_preferences();
        setup_launch();
    }
}
void setup_page_closed() {
    if (g_setup == SetupStep::Character && !g_char_select.is_open()) {
        if (!g_char_select.accepted()) setup_back();
        else if (g_enhanced) setup_enter(SetupStep::AskCompanions);
        else setup_launch();
    } else if (g_setup == SetupStep::Companions && !g_companions_select.is_open()) {
        if (g_companions_select.accepted()) setup_launch(); else setup_back();
    }
}
void handle_menu_key(HWND wnd, WPARAM wp) {
    {
        const ULONGLONG now = GetTickCount64();
        const bool hidden = menu_hud_alpha(now) < 1.f;
        g_menu_input_tick = now;
        if (hidden) { InvalidateRect(wnd, nullptr, FALSE); return; }   // the first press only wakes the menu
        using S = stv::host::MenuSound;
        const bool wasd_nav = !g_name_edit && !g_join_edit && g_password_prompt == PasswordPrompt::None &&
                              g_remap < 0 && !g_char_select.is_open() && !g_companions_select.is_open() &&
                              !g_ency.is_open() && !g_global_lb.is_open() && !g_compendium.is_open() &&
                              !g_ach_browser.is_open();
        switch (wp) {
        case VK_UP: case VK_DOWN: if (!g_service_warning_open) g_menu_sfx.trigger(S::Move); break;
        case VK_LEFT: case VK_RIGHT: if (!g_service_warning_open) g_menu_sfx.trigger(S::Adjust); break;
        case VK_RETURN: g_menu_sfx.trigger(S::Select); break;
        case VK_ESCAPE: g_menu_sfx.trigger(S::Back); break;
        default:
            if (g_service_warning_open && (wp == VK_SPACE || wp == VK_BACK))
                g_menu_sfx.trigger(wp == VK_SPACE ? S::Select : S::Back);
            else if (wasd_nav && !g_service_warning_open) {
                if (wp == 'W' || wp == 'S') g_menu_sfx.trigger(S::Move);
                else if (wp == 'A' || wp == 'D') g_menu_sfx.trigger(S::Adjust);
                else if (wp == VK_SPACE) g_menu_sfx.trigger(S::Select);
            }
            break;
        }
    }
    if (g_menu && g_service_warning_open) {
        if (g_pc_menu.page() != stv::host::PcMenuPage::Service) {
            g_service_warning_open = false;
        } else {
            if (wp == VK_RETURN || wp == VK_ESCAPE || wp == VK_SPACE || wp == VK_BACK) {
                g_service_warning_open = false;
                g_pad_router.suppress_until_neutral();
            }
            InvalidateRect(wnd, nullptr, FALSE);
            return;
        }
    }
    if (g_menu && g_confirm != ConfirmAction::None) {
        if (wp == VK_UP || wp == VK_LEFT || wp == 'W' || wp == 'A') g_confirm_yes = false;
        if (wp == VK_DOWN || wp == VK_RIGHT || wp == 'S' || wp == 'D') g_confirm_yes = true;
        if (wp == VK_ESCAPE || wp == VK_RETURN || wp == VK_SPACE) {
            const ConfirmAction selected = g_confirm;
            g_confirm = ConfirmAction::None;
            if ((wp == VK_RETURN || wp == VK_SPACE) && g_confirm_yes) {
                if (selected == ConfirmAction::Quit) PostMessageW(wnd, WM_CLOSE, 0, 0);
                if (selected == ConfirmAction::MainMenu) {
                    g_restart_requested = true; g_mode_menu = true; g_title_submenu = false;
                    g_mode_selection = 1; g_pc_menu.close();
                }
                if (selected == ConfirmAction::Restart) g_restart_requested = true;
                if (selected == ConfirmAction::Unranked) { apply_companions(g_m); start_from_title(); }
                if (selected == ConfirmAction::Disconnect) { g_close_room_requested=true; g_disconnect_requested=true; }
            }
        }
        InvalidateRect(wnd, nullptr, FALSE);
        return;
    }
    if (g_setup == SetupStep::Difficulty || g_setup == SetupStep::AskCompanions) {
        const int plates = g_setup == SetupStep::Difficulty ? stv::gsp::kDifficultyCount : 2;
        if (wp == VK_UP || wp == 'W') g_setup_choice = (g_setup_choice + plates - 1) % plates;
        else if (wp == VK_DOWN || wp == 'S') g_setup_choice = (g_setup_choice + 1) % plates;
        else if (wp == VK_RETURN || wp == VK_SPACE) setup_accept();
        else if (wp == VK_ESCAPE || wp == VK_BACK) setup_back();
        InvalidateRect(wnd, nullptr, FALSE);
        return;
    }
    if (g_char_select.is_open()) {
        using A = stv::host::CharacterSelect::Action;
        using S = stv::host::MenuSound;
        auto dispatch = [&](int player, A act, S sfx) {
            g_menu_sfx.trigger(sfx);
            if (g_char_select.input(player, act, g_settings.character, g_settings.outfit, GetTickCount64())) {
                Machine& target = g_net.on && g_net.mr ? *g_net.mr : g_m;
                apply_characters(target);
                install_companion_assets(target);
                save_preferences();
            }
        };
        if (wp == VK_ESCAPE || wp == VK_BACK) dispatch(0, A::Back, S::Back);
        else if (wp == UINT(g_keys[P2_LEFT])  || wp == UINT(g_keys[P2_FLEFT]))  dispatch(1, A::Left, S::Move);
        else if (wp == UINT(g_keys[P2_RIGHT]) || wp == UINT(g_keys[P2_FRIGHT])) dispatch(1, A::Right, S::Move);
        else if (wp == UINT(g_keys[P2_UP])    || wp == UINT(g_keys[P2_FUP]))    dispatch(1, A::Up, S::Move);
        else if (wp == UINT(g_keys[P2_DOWN])  || wp == UINT(g_keys[P2_FDOWN]))  dispatch(1, A::Down, S::Move);
        else if (wp == UINT(g_keys[START2])   || wp == 'O' || wp == VK_NUMPAD0) dispatch(1, A::Confirm, S::Select);
        else if (wp == 'U' || wp == VK_NUMPAD7) dispatch(1, A::Random, S::Adjust);
        else if (wp == 'P' || wp == VK_NUMPAD9) dispatch(1, A::Style, S::Adjust);
        else if (wp == VK_LEFT)  dispatch(0, A::Left, S::Move);
        else if (wp == VK_RIGHT) dispatch(0, A::Right, S::Move);
        else if (wp == VK_UP)    dispatch(0, A::Up, S::Move);
        else if (wp == VK_DOWN)  dispatch(0, A::Down, S::Move);
        else if (wp == VK_HOME)  dispatch(0, A::Home, S::Adjust);
        else if (wp == VK_END)   dispatch(0, A::End, S::Adjust);
        else if (wp == 'R' || wp == 'Y') dispatch(0, A::Random, S::Adjust);
        else if (wp == 'S' || wp == 'F') dispatch(0, A::Style, S::Adjust);
        else if (wp == VK_RETURN || wp == VK_SPACE) dispatch(0, A::Confirm, S::Select);
        else if (wp == 'X' || wp == 'D') dispatch(0, A::Done, S::Select);
        setup_page_closed();
        InvalidateRect(wnd, nullptr, FALSE);
        return;
    }
    if (g_companions_select.is_open()) {
        using A = stv::host::CompanionsSelect::Action;
        using S = stv::host::MenuSound;
        auto dispatch = [&](A act, S sfx) {
            g_menu_sfx.trigger(sfx);
            if (g_companions_select.input(act, g_settings.companions, GetTickCount64())) {
                apply_companions(g_m);
                save_preferences();
            }
        };
        if (wp == VK_ESCAPE || wp == VK_BACK) dispatch(A::Back, S::Back);
        else if (wp == 'Q') dispatch(A::PrevSlot, S::Move);
        else if (wp == VK_TAB || wp == 'E') dispatch(A::SwitchSlot, S::Move);
        else if (wp == VK_SPACE) dispatch(A::Done, S::Select);
        else if (wp == VK_LEFT)  dispatch(A::Left, S::Move);
        else if (wp == VK_RIGHT) dispatch(A::Right, S::Move);
        else if (wp == VK_UP)    dispatch(A::Up, S::Move);
        else if (wp == VK_DOWN)  dispatch(A::Down, S::Move);
        else if (wp == VK_HOME)  dispatch(A::Home, S::Adjust);
        else if (wp == VK_END)   dispatch(A::End, S::Adjust);
        else if (wp == 'R' || wp == 'Y') dispatch(A::Random, S::Adjust);
        else if (wp == VK_RETURN) dispatch(A::Confirm, S::Select);
        else if (wp == 'X' || wp == VK_DELETE) dispatch(A::Remove, S::Adjust);
        setup_page_closed();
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
    if (g_ency.is_open()) {
        using S = stv::host::MenuSound;
        if (wp == VK_UP || wp == VK_DOWN || wp == 'Q' || wp == 'E' || wp == VK_PRIOR || wp == VK_NEXT || wp == VK_HOME || wp == VK_END) g_menu_sfx.trigger(S::Move);
        else if (wp == VK_LEFT || wp == VK_RIGHT || wp == VK_RETURN || wp == VK_SPACE) g_menu_sfx.trigger(S::Adjust);
        g_ency.key(wp, GetTickCount64());
        InvalidateRect(wnd, nullptr, FALSE);
        return;
    }
    if (g_global_lb.is_open()) {
        using L = stv::host::LeaderboardInput;
        using S = stv::host::MenuSound;
        L input{};
        if (g_lbr.active()) {   // cueing behind the board: only back cancels it
            if (wp == VK_ESCAPE || wp == VK_BACK) { g_menu_sfx.trigger(S::Back); end_leaderboard_replay(); }
            InvalidateRect(wnd, nullptr, FALSE);
            return;
        }
        if (g_lbr_wanted) {   // downloading a replay: back cancels it cleanly without closing the board
            if (wp == VK_ESCAPE || wp == VK_BACK) { g_menu_sfx.trigger(S::Back); cancel_leaderboard_replay_download(); }
            InvalidateRect(wnd, nullptr, FALSE);
            return;
        }
        if (stv::host::leaderboard_key(wp, input)) {
            const S sfx = (input == L::Back) ? S::Back
                : (input == L::Replay) ? S::Select
                : (input == L::Left || input == L::Right || input == L::PrevPeriod || input == L::NextPeriod ||
                   input == L::Arcade || input == L::Widescreen ||
                   input == L::Refresh) ? S::Adjust
                : S::Move;
            g_menu_sfx.trigger(sfx);
            g_global_lb.input(input);
            g_global_lb.sync(g_lb_client, lb_now());
            rl::lb::Row row;
            if (g_global_lb.take_replay_request(g_lb_client, row)) request_leaderboard_replay(row);
        }
        InvalidateRect(wnd, nullptr, FALSE);
        return;
    }
    if (g_mode_menu) {
        constexpr int rows = stv::host::kMainMenuRows + 1;
        const bool up = wp == VK_UP || wp == 'W';
        const bool down = wp == VK_DOWN || wp == 'S';
        const bool left = wp == VK_LEFT || wp == 'A';
        const bool right = wp == VK_RIGHT || wp == 'D';
        const bool accept = wp == VK_RETURN || wp == VK_SPACE;
        if (up || down) {
            g_mode_selection = (g_mode_selection + (up ? rows - 1 : 1)) % rows;
            if (g_mode_selection == stv::host::kQuickJoinRow && !quick_join_ready())   // greyed rows are skipped
                g_mode_selection = (g_mode_selection + (up ? rows - 1 : 1)) % rows;
        }
        if (g_mode_selection == 0 && (left || right || accept)) {
            if (select_profile(!g_enhanced)) {
                FILE* saved = nullptr;
                if (!_wfopen_s(&saved, profile_path().c_str(), L"w") && saved) {
                    std::fputs(g_enhanced ? "enhanced" : "reference", saved); std::fclose(saved);
                }
            }
        } else if (accept && g_mode_selection == stv::host::kRowExit) {
            g_confirm = ConfirmAction::Quit; g_confirm_yes = false;
        } else if (accept && g_mode_selection == stv::host::kRowCompendium) {
            g_compendium.open(g_achievements.profile());
            g_achievements.mark_viewed(g_compendium.selected());
        } else if (accept && g_mode_selection == stv::host::kRowEncyclopedia) {
            g_ency.open(GetTickCount64());
        } else if (accept && g_mode_selection == stv::host::kRowAchievements) {
            g_ach_browser.open();
        } else if (accept && g_mode_selection == stv::host::kQuickJoinRow) {
            start_quick_join();
        } else if (accept && g_mode_selection == stv::host::kRowLeaderboards) {
            g_global_lb.open(stv::host::leaderboard_board_for(g_enhanced));
            g_global_lb.sync(g_lb_client, lb_now());
        } else if (accept && g_mode_selection == stv::host::kRowStart) {
            setup_begin();   // difficulty, contestants, companions; then the game starts
        } else if (accept && (g_mode_selection == stv::host::kRowMultiplayer || g_mode_selection == stv::host::kRowOptions)) {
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
            if (wp == VK_UP || wp == 'W') g_pad_selection = (g_pad_selection + 9) % 10;
            else if (wp == VK_DOWN || wp == 'S') g_pad_selection = (g_pad_selection + 1) % 10;
            else if (wp == VK_LEFT || wp == VK_RIGHT || wp == 'A' || wp == 'D') g_pad_player = 1 - g_pad_player;
            else if (wp == VK_RETURN || wp == VK_SPACE) {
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
                // Keys the window or the cabinet switches own cannot also be a player's control.
                if (wp == 'P' || wp == '9' || wp == VK_F1 || wp == VK_F2 || wp == VK_F9 || wp == VK_F11 ||
                    wp == VK_LWIN || wp == VK_RWIN) return;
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
            case VK_UP: case 'W': action = stv::host::PcMenuAction::Up; break;
            case VK_DOWN: case 'S': action = stv::host::PcMenuAction::Down; break;
            case VK_LEFT: case 'A': action = stv::host::PcMenuAction::Left; break;
            case VK_RIGHT: case 'D': action = stv::host::PcMenuAction::Right; break;
            case VK_RETURN: case VK_SPACE: action = stv::host::PcMenuAction::Accept; break;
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
                g_toast = g_enhanced ? "P2-P4: BACK for credit, A to join. P3/P4 runs are unranked."
                                     : "Player 2: add a credit, then press Arcade Start to join";
                g_toast_until = GetTickCount64() + 5000;
                break;
            case I::MainMenu: g_confirm = ConfirmAction::MainMenu; break;
            case I::Character: if (g_char_kills_dirty) save_preferences(); g_char_select.open(g_enhanced); break;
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
            case I::MenuBackground: g_settings.menu_3d = !g_settings.menu_3d; break;
            case I::PixelFilter: g_settings.filter = (g_settings.filter + event.delta + stv::host::kVideoFilterCount) % stv::host::kVideoFilterCount; g_menu_status.clear(); break;
            case I::Glow: g_settings.glow = (g_settings.glow + event.delta + 4) % 4; break;
            case I::Sharpen: g_settings.sharpen = (g_settings.sharpen + event.delta + 4) % 4; break;
            case I::VisualPreset: {
                const int cur = stv::host::detect_visual_preset(g_settings), d = event.delta ? event.delta : 1;
                stv::host::apply_visual_preset(g_settings, cur < 0 ? (d < 0 ? 4 : 0) : (cur + d + 5) % 5);
                if (g_settings.hardware_rt && !g_resident_effects.prepare_dxr()) {
                    g_settings.hardware_rt = false;
                    g_menu_status = "Hardware ray tracing: " + g_resident_effects.dxr_error();
                }
                save = true; break;
            }
            case I::EnhanceAll: g_settings.enhance = !g_settings.enhance; break;
            case I::Particles: g_settings.particles = !g_settings.particles; break;
            case I::ParticleBudget: g_settings.particle_budget = (g_settings.particle_budget + event.delta + 4) % 4; break;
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
            case I::SpriteRim: g_settings.sprite_rim = g_settings.sprite_rim ? 0 : 3; break;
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
            case I::PostPrismaticWaves: g_settings.post_prismatic_waves = !g_settings.post_prismatic_waves; break;
            case I::PostHeatHaze: g_settings.post_heat_haze = (g_settings.post_heat_haze + event.delta + 4) % 4; break;
            case I::PostRadialBlur: g_settings.post_radial_blur = (g_settings.post_radial_blur + event.delta + 4) % 4; break;
            case I::PostBroadcastGlitch: g_settings.post_broadcast_glitch = (g_settings.post_broadcast_glitch + event.delta + 4) % 4; break;
            case I::PostHalationGrain: g_settings.post_halation_grain = (g_settings.post_halation_grain + event.delta + 4) % 4; break;
            case I::PostRoomGrade: g_settings.post_room_grade = (g_settings.post_room_grade + event.delta + 4) % 4; break;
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
            case I::WeaponVariants:
                g_settings.weapon_variants = !g_settings.weapon_variants;
                sync_variant_state();
                break;
            case I::VariantNotify: g_settings.variant_notify = !g_settings.variant_notify; break;
            case I::UpdateCheck: g_settings.update_check = !g_settings.update_check;
                if (g_settings.update_check && !scripted_run()) g_update_check.start(); break;
            case I::ScorePopups: g_settings.score_popups = !g_settings.score_popups; break;
            case I::Announcer: g_settings.announcer = (g_settings.announcer + (event.delta ? event.delta : 1) + 4) % 4; break;
            case I::RoomClearShow: g_settings.room_clear_show = !g_settings.room_clear_show; break;
            case I::PlayerMarker:
            case I::PixelRimIntensity:
                if (event.item == I::PixelRimIntensity)
                    g_settings.pixel_rim_intensity = std::clamp(g_settings.pixel_rim_intensity + event.delta * 5, 0, 100);
                else
                    g_settings.player_marker = (g_settings.player_marker + (event.delta ? event.delta : 1) + 5) % 5;
                ++g_pixel_revision;
                if (!g_resident_ready && g_frame_ready) build_software_frame(g_net.on && g_net.mr ? *g_net.mr : g_m);
                break;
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
            case I::ServicePricing: case I::ServiceCounter: case I::ServiceDifficulty: case I::ServiceLives:
            case I::ServiceAttractSound: case I::ServiceHighScoreReset: case I::ServiceViolence: case I::ServiceChute1:
            case I::ServiceChute2: case I::ServiceChute3: case I::ServiceChute4: case I::ServiceUnitsCredit:
            case I::ServiceUnitsBonus: case I::ServiceMinUnits: case I::ServiceStartCredits: case I::ServiceContinueCredits:
            case I::ServiceCoinPageHelp: case I::ServiceCreditFractions: case I::ServiceCoinsPerDollar:
            case I::ServiceFreePlay: case I::ServiceMaxCredits:
                apply_service_adjust(event.item, event.delta); save = false; break;
            case I::ServiceFactoryReset: apply_service_factory_reset(); save = false; break;
            case I::OperatorMenu: case I::SoundTest:
                g_test_frames = 30; g_title_submenu = false; g_menu = false; g_paused = false; break;
#if !defined(STV_PLAYER_RELEASE) || !STV_PLAYER_RELEASE
            case I::PlayfieldProfile: select_profile(!g_enhanced); break;
#endif
            default: break;
            }
            if (((event.item >= I::VisualPreset && event.item <= I::ExplosiveDebris) ||
                 event.item==I::RoomCinema || event.item==I::HardwareRT || event.item==I::RtBounce || event.item==I::VolumetricLight ||
                 (event.item >= I::Atmosphere && event.item <= I::CinematicGrade) ||
                 (event.item >= I::PostPrismaticWaves && event.item <= I::PostRoomGrade) ||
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
    // Pads 1-2: players 1-2 (and the PC menu); pads 3-4: the Widescreen players 3-4, game only.
    std::array<stv::host::PadEvent, 4> slot_events{stv::host::PadEvent::None, stv::host::PadEvent::None,
                                                   stv::host::PadEvent::None, stv::host::PadEvent::None};
    static std::array<bool,4> was_connected{};
    std::array<bool,4> now_connected{};
    std::array<std::string,4> pad_names;
    bool sdl_ready = false;
    bool sdl_active = false;
#ifdef STV_SDL_PADS
    if (g_sdl_pads && g_sdl_pads->ready()) {
        sdl_ready = true;
        g_sdl_pads->refresh();
        sdl_active = g_sdl_pads->connected(0) || g_sdl_pads->connected(1) || g_sdl_pads->connected(2) || g_sdl_pads->connected(3);
        for (const auto& n : g_sdl_pads->take_notices()) {
            if (n.kind == stv::host::PadNotice::Kind::Connected) pad_names[n.slot] = n.name;
            if (n.kind == stv::host::PadNotice::Kind::BatteryLow) {
                g_toast = "PAD " + std::to_string(n.slot + 1) + " BATTERY LOW";
                g_toast_until = GetTickCount64() + 5000;
            }
        }
    }
#endif
    // XInput fallback reads all four user indices whenever SDL3 is unavailable or
    // reports no connected pads, keeping assignments stable across disconnects.
    static stv::host::PadSlotMap xinput_map;
    std::array<XINPUT_STATE,XUSER_MAX_COUNT> xstates{};
    if (!sdl_active) {
        unsigned mask = 0;
        for (DWORD i = 0; i < XUSER_MAX_COUNT; ++i) if (pad_state(i, xstates[i])) mask |= 1u << i;
        xinput_map.update(mask);
    }
    for (int slot = 0; slot < 4; ++slot) {
        static std::array<bool,4> firing{};
        XINPUT_STATE x{};
        stv::host::PadSnapshot state{};
#ifdef STV_SDL_PADS
        if (sdl_active && g_sdl_pads && g_sdl_pads->ready()) {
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
        (void)sdl_ready;
        if (!sdl_active && state.connected) {
            state.buttons = x.Gamepad.wButtons;
            if (x.Gamepad.bLeftTrigger > XINPUT_GAMEPAD_TRIGGER_THRESHOLD) state.buttons |= stv::host::PadLT;
            if (x.Gamepad.bRightTrigger > XINPUT_GAMEPAD_TRIGGER_THRESHOLD) state.buttons |= stv::host::PadRT;
        }
        stv::host::apply_analog_sticks(state, x.Gamepad.sThumbLX, x.Gamepad.sThumbLY,
                                       x.Gamepad.sThumbRX, x.Gamepad.sThumbRY,
                                       g_deadzone, g_enhanced, firing[slot], stv::host::kPixelAspect);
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
        slot_events[std::size_t(slot)] = next;
        if (slot >= 2) continue;   // players 3/4: START joins the game, never the PC menu
        if (!g_menu && next == stv::host::PadEvent::Open && slot == (g_swap_pads ? 0 : 1) &&
            online_extra_seat() >= 0) continue;   // the second local pad owns an extra seat online
        if (event == stv::host::PadEvent::None || next == stv::host::PadEvent::Open) { event = next; }
    }
    // Hotplug notices by player. A pad lost while its player is in a local game
    // pauses into the PC menu, so the run is not lost to an empty battery.
    for (int slot = 0; slot < 4; ++slot) {
        if (now_connected[slot] == was_connected[slot]) continue;
        was_connected[slot] = now_connected[slot];
        const int player = slot >= 2 ? slot : g_swap_pads ? 1 - slot : slot;
        std::string text = "PLAYER " + std::to_string(player + 1) + " PAD " + (now_connected[slot] ? "CONNECTED" : "DISCONNECTED");
        if (now_connected[slot] && !pad_names[slot].empty()) text += ": " + pad_names[slot];
        write_player_log("Pad (" + std::string(sdl_active ? "SDL3" : "XInput") + "): " + text);
        if (!now_connected[slot] && !g_menu && !g_paused && !g_net.on && !scripted_run() && !g_lbr.active() &&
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
    // Leaderboard replay playback: START opens its menu; VCR hotkeys control speed/seek/pause/HUD.
    if (g_lbr.active() && !g_lbr_launch) {
        if (g_lbr.menu_open()) {
            if (event == stv::host::PadEvent::Up) replay_menu_move(-1);
            else if (event == stv::host::PadEvent::Down) replay_menu_move(1);
            else if (event == stv::host::PadEvent::Left) replay_menu_adjust(-1);
            else if (event == stv::host::PadEvent::Right) replay_menu_adjust(1);
            else if (event == stv::host::PadEvent::Confirm) { replay_menu_choice(); g_pad_router.suppress_until_neutral(); }
            else if (event == stv::host::PadEvent::Open || event == stv::host::PadEvent::Back) { replay_start_pressed(); g_pad_router.suppress_until_neutral(); }
        } else if (event == stv::host::PadEvent::Open) {
            replay_start_pressed();
            g_pad_router.suppress_until_neutral();
        } else {
            const std::uint32_t fresh = g_pad_router.fresh(0) | g_pad_router.fresh(1);
            if (fresh & stv::host::PadX) replay_toggle_pause();
            else if (event == stv::host::PadEvent::Left) { replay_previous_room(); g_pad_router.suppress_until_neutral(); }
            else if (event == stv::host::PadEvent::Right) { replay_next_room(); g_pad_router.suppress_until_neutral(); }
            else if (fresh & stv::host::PadRB) {
                if (g_paused) { g_lbr_step_one = true; replay_flash("FRAME +1"); }
                else replay_step_speed(1);
            } else if (fresh & stv::host::PadLB) {
                if (g_paused) step_replay_back();
                else replay_step_speed(-1);
            }
            else if (fresh & stv::host::PadLT) jump_replay_back();
            else if (fresh & stv::host::PadRT) jump_replay_forward(stv::host::ReplayPlayback::kBookmarkInterval);
            else if (fresh & stv::host::PadY) replay_cycle_hud();
            else if (fresh & stv::host::PadBack) replay_toggle_inputs();
        }
        return;
    }
    if (g_lbr.active() && !g_mode_menu) {   // a restart cueing unseen (the last frame stays up)
        if (event == stv::host::PadEvent::Back) end_leaderboard_replay();
        return;
    }
    // A on either pad skips the room-clear replay.
    if (g_big_replay.active() && !g_menu) {
        bool skip = event == stv::host::PadEvent::Confirm;
        for (int slot = 0; slot < 2; ++slot) skip |= (g_pad_router.fresh(slot) & stv::host::PadA) != 0;
        if (skip) g_big_replay.skip();
    }
    // A on an active player's pad skips the end-of-circuit bonus results screen.
    if (!g_menu && !g_paused && !g_connecting && !g_mode_menu && !g_big_replay.active()) {
        const auto bonus = bonus_screen_context();
        if (bonus.active) {
            for (int slot = 0; slot < 2; ++slot) {
                if ((g_pad_router.fresh(slot) & stv::host::PadA) == 0) continue;
                const int ctrl_slot = g_swap_pads ? 1 - slot : slot;
                if (!bonus.online || ctrl_slot == 0) g_bonus_skip.note_key_press(ctrl_slot);
            }
        }
    }
    // START (or the legacy stick chord) backs out of a child or toggles pause.
    if (g_connecting) {
        if (event == stv::host::PadEvent::Open || event == stv::host::PadEvent::Back) g_cancel_connect = true;
        if (event == stv::host::PadEvent::Confirm) g_start_connect = true;   // a star host starts with who is here
        return;
    }
    if (event == stv::host::PadEvent::Open) {
        if (g_menu && g_remap >= 0) { g_remap = -1; save_keys(); }
        else if (g_menu && g_companions_select.is_open()) handle_menu_key(g_wnd, VK_SPACE);   // START accepts the roster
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
    if (g_global_lb.is_open() && !g_lbr.active()) {   // not while a replay cues behind it
        using L = stv::host::LeaderboardInput;
        using S = stv::host::MenuSound;
        // Shoulders/triggers/Y are not menu events; read them as fresh presses.
        for (int slot = 0; slot < 2; ++slot) {
            L inputs[5];
            const int count = stv::host::leaderboard_pad(g_pad_router.fresh(slot), inputs);
            for (int i = 0; i < count && g_global_lb.is_open(); ++i) {
                g_menu_sfx.trigger((inputs[i] == L::PrevPeriod || inputs[i] == L::NextPeriod) ? S::Adjust : S::Move);
                g_global_lb.input(inputs[i]);
            }
            if (count) InvalidateRect(g_wnd, nullptr, FALSE);
        }
        if (event == stv::host::PadEvent::Reset) {
            g_menu_sfx.trigger(S::Adjust);
            g_global_lb.input(L::Refresh);
            InvalidateRect(g_wnd, nullptr, FALSE);
        }
    }
    if (g_char_select.is_open()) {
        using A = stv::host::CharacterSelect::Action;
        using S = stv::host::MenuSound;
        bool redraw = false;
        auto dispatch = [&](int player, A act, S sfx) {
            g_menu_sfx.trigger(sfx);
            if (g_char_select.input(player, act, g_settings.character, g_settings.outfit, GetTickCount64())) {
                Machine& target = g_net.on && g_net.mr ? *g_net.mr : g_m;
                apply_characters(target);
                install_companion_assets(target);
                save_preferences();
            }
            redraw = true;
        };
        for (int slot = 0; slot < (g_enhanced ? 4 : 2) && g_char_select.is_open(); ++slot) {
            const int player = slot >= 2 ? slot : g_swap_pads ? 1 - slot : slot;   // pads 3/4: players 3/4
            const auto fresh = g_pad_router.fresh(slot);
            if (fresh & stv::host::PadY) dispatch(player, A::Random, S::Adjust);
            if (fresh & stv::host::PadRB) dispatch(player, A::Style, S::Adjust);
            if (slot >= 2 && (fresh & stv::host::PadX)) continue;
            if (fresh & stv::host::PadX) dispatch(player, A::Done, S::Select);
            if (!g_char_select.is_open()) break;
            switch (slot_events[std::size_t(slot)]) {
            case stv::host::PadEvent::Up:      dispatch(player, A::Up, S::Move); break;
            case stv::host::PadEvent::Down:    dispatch(player, A::Down, S::Move); break;
            case stv::host::PadEvent::Left:    dispatch(player, A::Left, S::Move); break;
            case stv::host::PadEvent::Right:   dispatch(player, A::Right, S::Move); break;
            case stv::host::PadEvent::Confirm: dispatch(player, A::Confirm, S::Select); break;
            case stv::host::PadEvent::Back:    dispatch(player, A::Back, S::Back); break;
            default: break;
            }
        }
        setup_page_closed();
        if (redraw) InvalidateRect(g_wnd, nullptr, FALSE);
        sync_menu_input();
        return;
    }
    if (g_companions_select.is_open()) {
        using A = stv::host::CompanionsSelect::Action;
        using S = stv::host::MenuSound;
        bool redraw = false;
        auto dispatch = [&](A act, S sfx) {
            g_menu_sfx.trigger(sfx);
            if (g_companions_select.input(act, g_settings.companions, GetTickCount64())) {
                apply_companions(g_m);
                save_preferences();
            }
            redraw = true;
        };
        const int p1_slot = g_swap_pads ? 1 : 0;
        const auto fresh = g_pad_router.fresh(p1_slot);
        if (fresh & stv::host::PadLB) dispatch(A::PrevSlot, S::Move);
        if (fresh & stv::host::PadRB) dispatch(A::SwitchSlot, S::Move);
        if (fresh & stv::host::PadX) dispatch(A::Remove, S::Adjust);
        if (fresh & stv::host::PadY) dispatch(A::Random, S::Adjust);
        if (g_companions_select.is_open()) {
            switch (slot_events[std::size_t(p1_slot)]) {
            case stv::host::PadEvent::Up:      dispatch(A::Up, S::Move); break;
            case stv::host::PadEvent::Down:    dispatch(A::Down, S::Move); break;
            case stv::host::PadEvent::Left:    dispatch(A::Left, S::Move); break;
            case stv::host::PadEvent::Right:   dispatch(A::Right, S::Move); break;
            case stv::host::PadEvent::Confirm: dispatch(A::Confirm, S::Select); break;
            case stv::host::PadEvent::Back:    dispatch(A::Back, S::Back); break;
            default: break;
            }
        }
        setup_page_closed();
        if (redraw) InvalidateRect(g_wnd, nullptr, FALSE);
        sync_menu_input();
        return;
    }
    if (g_ency.is_open()) {   // shoulders jump between enemy classes
        for (int slot = 0; slot < 2 && g_ency.is_open(); ++slot) {
            const auto fresh = g_pad_router.fresh(slot);
            if (fresh & stv::host::PadLB) handle_menu_key(g_wnd, 'Q');
            if (fresh & stv::host::PadRB) handle_menu_key(g_wnd, 'E');
        }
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

// The key that opens a text field has already queued its own character: Space on a name row
// would type a space into the field it just opened.
void menu_key_down(HWND wnd, WPARAM wp) {
    const auto editing = [] { return g_password_prompt != PasswordPrompt::None || g_name_edit || g_join_edit; };
    const bool before = editing();
    handle_menu_key(wnd, wp);
    MSG typed;
    if (!before && editing()) while (PeekMessageW(&typed, wnd, WM_CHAR, WM_CHAR, PM_REMOVE)) {}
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
    case WM_PAINT: render_frame(wnd, true, false); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_DISPLAYCHANGE:
        // A borderless full-screen window keeps its old size when the desktop resolution changes.
        if (g_fullscreen) {
            MONITORINFO mi{sizeof(mi)};
            if (GetMonitorInfoW(MonitorFromWindow(wnd, MONITOR_DEFAULTTOPRIMARY), &mi))
                SetWindowPos(wnd, nullptr, mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right - mi.rcMonitor.left,
                             mi.rcMonitor.bottom - mi.rcMonitor.top, SWP_NOOWNERZORDER | SWP_NOZORDER | SWP_NOACTIVATE);
        }
        [[fallthrough]];
    case WM_MOVE:
    case WM_SIZE:
        g_refresh_dirty = true;
        g_vrr_pacer.reset();
        if (msg != WM_MOVE) InvalidateRect(wnd, nullptr, FALSE);   // nothing else repaints a paused game
        break;
    case WM_KILLFOCUS:
        window_left();
        return 0;
    case WM_SETFOCUS:
        if (!window_inactive()) window_reactivated();
        break;
    case WM_ACTIVATE:
        if (LOWORD(wp) == WA_INACTIVE) window_left();
        else {
            // Variable refresh follows the foreground window: probe the display again.
            g_vrr_pacer.reset();
            if (!window_inactive()) window_reactivated();
        }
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
            if (wp == VK_RETURN) g_start_connect = true;
            return 0;
        }
        if (g_lbr.active() && !g_lbr_launch) {
            // Playback: START (or Esc/F1) opens the replay menu; VCR hotkeys control speed/seek/pause/HUD.
            const bool repeat = (lp & (LPARAM(1) << 30)) != 0;
            // The default player start keys are 1 and 2. During playback the
            // full digit row belongs to the timeline. Esc/F1 always opens the menu.
            const bool digit = wp >= '0' && wp <= '9';
            const bool start = wp == VK_ESCAPE || wp == VK_F1 ||
                (!digit && (wp == UINT(g_keys[START1]) || wp == UINT(g_keys[START2])));
            if (g_lbr.menu_open()) {
                if (wp == VK_UP || wp == 'W' || wp == UINT(g_keys[P1_UP])) replay_menu_move(-1);
                else if (wp == VK_DOWN || wp == 'S' || wp == UINT(g_keys[P1_DOWN])) replay_menu_move(1);
                else if (wp == VK_LEFT || wp == 'A' || wp == UINT(g_keys[P1_LEFT])) replay_menu_adjust(-1);
                else if (wp == VK_RIGHT || wp == 'D' || wp == UINT(g_keys[P1_RIGHT])) replay_menu_adjust(1);
                else if (!repeat && (wp == VK_RETURN || wp == VK_SPACE)) replay_menu_choice();
                else if (!repeat && (start || wp == VK_BACK)) replay_start_pressed();
            } else if (repeat) {
                return 0;
            } else if (start) {
                replay_start_pressed();
            } else if (wp == VK_SPACE || wp == 'P') {
                replay_toggle_pause();
            } else if (wp == VK_OEM_PERIOD || (g_paused && wp == VK_RIGHT)) {
                if (g_paused) { g_lbr_step_one = true; replay_flash("FRAME +1"); }
            } else if (wp == VK_OEM_COMMA || (g_paused && wp == VK_LEFT)) {
                if (g_paused) step_replay_back();
            } else if (wp == VK_HOME || wp == VK_END || digit) {
                const unsigned percent = wp == VK_HOME ? 0 : wp == VK_END ? 100 : unsigned(wp - '0') * 10;
                seek_replay_to(g_lbr.timeline_frame(percent), "TIMELINE");
            } else if (wp == VK_PRIOR) {
                replay_previous_room();
            } else if (wp == VK_NEXT) {
                replay_next_room();
            } else if (wp == VK_OEM_4 || wp == VK_OEM_MINUS || (!g_paused && wp == VK_LEFT)) {
                replay_step_speed(-1);
            } else if (wp == VK_OEM_6 || wp == VK_OEM_PLUS || (!g_paused && wp == VK_RIGHT)) {
                replay_step_speed(1);
            } else if (wp == VK_BACK) {
                jump_replay_back();
            } else if (wp == VK_TAB) {
                jump_replay_forward(stv::host::ReplayPlayback::kBookmarkInterval);
            } else if (wp == 'H') {
                replay_cycle_hud();
            } else if (wp == 'I') {
                replay_toggle_inputs();
            } else if (wp == 'R') {
                if (resume_replay_cue_point()) { g_paused = false; replay_flash("WATCH AGAIN"); }
            } else if (wp == VK_F11) {
                toggle_fullscreen();
            }
            return 0;
        }
        if (g_lbr.active() && !g_mode_menu) {   // a restart cueing unseen (the last frame stays up)
            if (!(lp & (LPARAM(1) << 30)) && (wp == VK_ESCAPE || wp == VK_BACK)) end_leaderboard_replay();
            return 0;
        }
        if (g_mode_menu) {
            if ((lp & (LPARAM(1) << 30)) && (wp == VK_RETURN || wp == VK_ESCAPE || wp == VK_SPACE || wp == VK_BACK)) return 0;
            menu_key_down(wnd, wp); return 0;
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
            if (g_remap >= 0 && (lp & (LPARAM(1) << 30))) return 0;
            if ((lp & (LPARAM(1) << 30)) && (wp == VK_RETURN || wp == VK_ESCAPE || wp == VK_SPACE || wp == VK_BACK)) return 0;
            menu_key_down(wnd, wp);
            sync_menu_input();
            return 0;
        }
        if (!g_paused && !(lp & (LPARAM(1) << 30))) {
            const auto bonus = bonus_screen_context();
            if (bonus.active) {
                if (wp == VK_RETURN || wp == VK_SPACE) g_bonus_skip.note_key_press(-1);
                else if (wp == UINT(g_keys[START1])) g_bonus_skip.note_key_press(0);
                else if (wp == UINT(g_keys[START2])) g_bonus_skip.note_key_press(1);
            }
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
    case WM_ENDSESSION:
        // Windows is signing out or shutting down: no WM_CLOSE follows, and the process may end on return.
        if (wp) {
            write_player_log("Session closed by Windows.");
            retain_room_scores();
            save_preferences(); save_cmos();
            g_bg_io.flush();
        }
        return 0;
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
    SYSTEMTIME now{};
    GetLocalTime(&now);
    char prefix[32];
    const int n = std::snprintf(prefix, sizeof prefix, "%04u-%02u-%02u %02u:%02u:%02u  ",
                                now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond);
    std::string line;
    line.reserve(std::size_t(n > 0 ? n : 0) + text.size() + 1);
    if (n > 0) line.append(prefix, std::size_t(n));
    line.append(text.data(), text.size());
    line.push_back('\n');
    const auto dir = (std::filesystem::path(g_data_dir) / L"logs").wstring();
    const auto path = (std::filesystem::path(g_data_dir) / L"logs" / L"SmashTV.log").wstring();
    g_bg_io.enqueue_log(dir, path, std::move(line));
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
    g_m.bonus_skip_enabled = g_enhanced;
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
    g_proof.begin(g_enhanced, g_m.cmos); g_service_changed = false; g_variants_disabled_run = false; g_boot_adjustments_valid = false;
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
    // Headless room automation runs several copies beside a person at the PC: none
    // of them may read that person's controllers.
    const bool automation_pads_off = GetEnvironmentVariableW(L"STV_ROOM_SCRIPT", nullptr, 0) != 0;
#ifdef STV_SDL_PADS
    SDL_SetMainReady();
    if (!automation_pads_off) g_sdl_pads = std::make_unique<stv::host::SdlPads>();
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
    HMODULE x = automation_pads_off ? nullptr : LoadLibraryExW(L"xinput1_4.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!x && !automation_pads_off) x = LoadLibraryExW(L"xinput9_1_0.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (x) g_xinput = reinterpret_cast<XInputGetStateFn>(reinterpret_cast<void*>(GetProcAddress(x, "XInputGetState")));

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
    g_present_pacing_enabled =
        GetEnvironmentVariableW(L"STV_PRESENT_PACING", nullptr, 0) != 0 ||
        (!scripted_run() && GetEnvironmentVariableW(L"STV_HOST_FRAMES", nullptr, 0) == 0);
    g_resident_effects.set_present_pacing(g_present_pacing_enabled);
    {
        wchar_t vrr_env[16]{};
        if (GetEnvironmentVariableW(L"STV_VRR", vrr_env, DWORD(std::size(vrr_env)))) {
            if (_wcsicmp(vrr_env, L"on") == 0 || _wcsicmp(vrr_env, L"1") == 0)
                g_vrr_pacer.set_override(stv::host::VrrPacer::Override::ForceOn);
            else if (_wcsicmp(vrr_env, L"off") == 0 || _wcsicmp(vrr_env, L"0") == 0)
                g_vrr_pacer.set_override(stv::host::VrrPacer::Override::ForceOff);
        }
    }
    ShowWindow(g_wnd, show);
    if (!scripted_run() && GetEnvironmentVariableW(L"STV_HOST_FRAMES", nullptr, 0) == 0) {
        SetForegroundWindow(g_wnd);
        SetFocus(g_wnd);
    }
    if (g_settings.window_scale) resize_pc_window();
    if (g_launcher_big_picture && !g_settings.fullscreen) g_transient_fullscreen = true;
    if (g_settings.fullscreen || g_launcher_big_picture) toggle_fullscreen(false);
    if (launch_online && !net_connect(zip)) return 3;
    log_startup_stage("window shown");

    LARGE_INTEGER freq{}, now{};
    QueryPerformanceFrequency(&freq);
    // Millisecond waits + MMCSS "Games" scheduling priority so background OS
    // activity does not preempt the main loop and cause multi-refresh spikes.
    g_present_raw = GetEnvironmentVariableW(L"STV_PRESENT_RAW", nullptr, 0) != 0;
    struct SchedulingGuard {
        bool timer_period = false, raised_class = false;
        DWORD prior_class = 0;
        HMODULE avrt = nullptr;
        HANDLE mmcss = nullptr;
        using RevertFn = BOOL(WINAPI*)(HANDLE);
        RevertFn revert = nullptr;
        explicit SchedulingGuard(bool raw) {
            if (!raw) {
                timeBeginPeriod(1);
                timer_period = true;
                // A background batch job (a render, a build) at normal priority
                // must not take the core from the game, its sound workers or
                // the driver threads in the middle of a refresh: measured here
                // as 5-20 ms stalls with 12 busy cores. Above-normal is enough
                // to win those; it is not a real-time class.
                prior_class = GetPriorityClass(GetCurrentProcess());
                if (prior_class == NORMAL_PRIORITY_CLASS)
                    raised_class = SetPriorityClass(GetCurrentProcess(), ABOVE_NORMAL_PRIORITY_CLASS) != 0;
                // Never run the player in the efficiency (EcoQoS) class, also
                // when Windows considers the window occluded or in the background.
                PROCESS_POWER_THROTTLING_STATE throttle{};
                throttle.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
                throttle.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED;
                throttle.StateMask = 0;
                SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &throttle, sizeof throttle);
                avrt = LoadLibraryW(L"avrt.dll");
                if (avrt) {
                    using SetFn = HANDLE(WINAPI*)(LPCWSTR, LPDWORD);
                    using PrioFn = BOOL(WINAPI*)(HANDLE, int);
                    auto set_mm = reinterpret_cast<SetFn>(GetProcAddress(avrt, "AvSetMmThreadCharacteristicsW"));
                    auto set_prio = reinterpret_cast<PrioFn>(GetProcAddress(avrt, "AvSetMmThreadPriority"));
                    revert = reinterpret_cast<RevertFn>(GetProcAddress(avrt, "AvRevertMmThreadCharacteristics"));
                    if (set_mm) {
                        DWORD task_index = 0;
                        mmcss = set_mm(L"Games", &task_index);
                        if (mmcss && set_prio) set_prio(mmcss, 1); // AVRT_PRIORITY_HIGH
                    }
                }
            }
        }
        ~SchedulingGuard() {
            if (raised_class) SetPriorityClass(GetCurrentProcess(), prior_class);
            if (mmcss && revert) revert(mmcss);
            if (avrt) FreeLibrary(avrt);
            if (timer_period) timeEndPeriod(1);
        }
    } scheduling_guard(g_present_raw);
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
    if (GetEnvironmentVariableW(L"STV_HOST_FRAMES", nullptr, 0) != 0) g_time_core.samples.reserve(4096);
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
                        // Stamp the players' characters as a leaderboard submission does.
                        g_proof.set_players({std::uint8_t(player_character(0)), std::uint8_t(player_character(1))},
                                            {std::uint8_t(std::clamp(player_outfit(0), 0, 255)),
                                             std::uint8_t(std::clamp(player_outfit(1), 0, 255))});
                        const auto proof = g_proof.encode(std::size_t(1) << 30);
                        FILE* pf = nullptr;
                        if (!proof.empty() && !_wfopen_s(&pf, proof_path, L"wb") && pf) {
                            std::fwrite(proof.data(), 1, proof.size(), pf);
                            std::fclose(pf);
                        }
                        std::fprintf(f, "\"replay_proof_bytes\": %zu, \"replay_proof_frames\": %llu, ",
                                     proof.size(), (unsigned long long)g_proof.frames());
                    }
                    if (g_lbr.active())
                        std::fprintf(f, "\"replay_cue_frames\": %llu, \"replay_cue_ms\": %.1f, \"replay_cue_snapshot_bytes\": %zu, ",
                                     (unsigned long long)g_lbr.cue(), g_lbr_cue_ms, g_lbr_cue_snapshot.size());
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
                std::fprintf(f, "\"scheduling\": {\"mmcss\": %s, \"priority_class\": %lu, \"thread_priority\": %d}, ",
                             scheduling_guard.mmcss ? "true" : "false", (unsigned long)GetPriorityClass(GetCurrentProcess()),
                             GetThreadPriority(GetCurrentThread()));
                std::fputs("\"present_late_events\": [", f);
                for (std::size_t i = 0; i < g_present.late.size(); ++i)
                    std::fprintf(f, "%s[%.3f, %.2f, %u]", i ? ", " : "", g_present.late[i].seconds, g_present.late[i].ms, g_present.late[i].ticks);
                std::fputs("], ", f);
                std::fprintf(f, "\"gpu_timing\": %s, \"picture_filter\": %s, \"exclusive_fullscreen\": %s, \"foreground\": %s, ", g_resident_effects.gpu_timing_json().c_str(), g_resident_effects.picture_filter_json().c_str(), g_resident_effects.exclusive_json().c_str(), GetForegroundWindow() == g_wnd ? "true" : "false");
                // STV_PASS_TIMING runs only (development): per-pass compose GPU ms [mean, max, last].
                if (GetEnvironmentVariableW(L"STV_PASS_TIMING", nullptr, 0) != 0)
                    std::fprintf(f, "\"pass_timing\": %s, ", g_resident_effects.pass_timing_json().c_str());
                std::fprintf(f, "\"present_path\": %s, ", g_resident_effects.present_path_json().c_str());
                std::fprintf(f, "\"compositor_waits\": %llu, \"compositor_wait_errors\": %llu, \"compositor_wait_max_ms\": %.3f, ",
                             (unsigned long long)g_compositor.completed(), (unsigned long long)g_compositor.errors(),
                             g_compositor.maximum_ms());
                std::fprintf(f, "\"circuit\": %u, \"wave\": %u, \"p1_lives\": %u, \"present_max_ms\": %.2f, \"present_ms_hist\": [",
                             g_m.rw(0x010EB610u), g_m.rw(0x010EB630u), g_m.rw(0x01086360u), g_present.maximum_ms);
                for (std::size_t i = 0; i < g_present.histogram.size(); ++i)
                    std::fprintf(f, "%s%llu", i ? ", " : "", (unsigned long long)g_present.histogram[i]);
                std::fprintf(f, "], \"present_clock\": \"%s\", \"present_period_ms\": %.5f, \"present_missed_refreshes\": %llu, "
                             "\"vrr_status\": \"%s\", \"vrr_target_hz\": %.5f, \"vrr_subframes\": %d, \"vrr_hw_flips\": %llu, \"vrr_hw_mean_ms\": %.4f, \"vrr_hw_jitter_max_ms\": %.4f, \"vrr_probe_retries\": %d, "
                             "\"present_tick_first\": %llu, \"motion_steps\": %llu, \"motion_double_steps\": %llu, "
                             "\"motion_step_error_max_ms\": %.3f, \"motion_step_error_quarter_ms_hist\": [",
                             g_present_raw ? "raw" : (g_vrr_pacer.pacing_active() && vrr_pacing_eligible()) ? g_vrr_pacer.status_name() : g_present_clock.locked() ? "display_locked" : "free",
                             (g_vrr_pacer.pacing_active() && vrr_pacing_eligible()) ? (g_vrr_pacer.plan().target_period_s * 1000.0) : (1000.0 * g_present_clock.period() / double(freq.QuadPart)),
                             (unsigned long long)g_present_clock.missed(),
                             g_vrr_pacer.status_name(), g_vrr_pacer.plan().target_hz, g_vrr_pacer.plan().subframes,
                             (unsigned long long)g_vrr_pacer.hw_flips(), g_vrr_pacer.hw_mean_dt_ms(), g_vrr_pacer.hw_jitter_max_ms(), g_vrr_pacer.probe_retries(),
                             (unsigned long long)g_motion.tick_first,
                             (unsigned long long)g_motion.steps, (unsigned long long)g_motion.double_steps, g_motion.maximum_ms);
                for (std::size_t i = 0; i < g_motion.histogram.size(); ++i)
                    std::fprintf(f, "%s%llu", i ? ", " : "", (unsigned long long)g_motion.histogram[i]);
                std::fputs("], \"host_stage_timing\": {", f);
                g_time_sim.write(f, "simulation", true);
                g_time_scene.write(f, "scene_and_effects", true);
                g_time_prep.write(f, "sim_prepare", true);
                g_time_core.write(f, "sim_core", true);
                g_time_ymsync.write(f, "sim_ym_sync", true);
                g_time_mix.write(f, "sim_mix", true);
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
            if (g_net.on) g_proof.taint();
            if (g_host_solo) {
                g_proof.add(0, 0, u16(0xffff));
                record_room_frame(0, 0, u16(0xffff));
            }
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
            // Unseen frames skip pixel writes, FM audio synthesis, and presentation
            // observers. The intro exit is predictable, so its final 2 frames are
            // drawn and synthesized in full; clear presentation buffers once on transition.
            const bool was_skip = boot_last_unseen;
            g_m.skip_pixels = intro_title_frames + 2 < 320 && boot_skip_frames + 2 < kBootSkipLimit;
            boot_last_unseen = g_m.skip_pixels;
            if (was_skip && !g_m.skip_pixels) {
                std::fill(g_m.presentation_frame.begin(), g_m.presentation_frame.end(), u16(0));
                std::fill(g_m.presentation_without_blobs.begin(), g_m.presentation_without_blobs.end(), u16(0));
                std::fill(g_m.presentation_tag.begin(), g_m.presentation_tag.end(), u16(0));
                std::fill(g_m.presentation_back.begin(), g_m.presentation_back.end(), u16(0));
            }
            g_snd.ym_output = !g_m.skip_pixels;
            run_one_frame();
            g_snd.ym_output = true;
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
    {   // Test hook: STV_HOST_REPLAY_PLAY=FILE plays a recorded proof through the leaderboard replay
        // path (unseen cue, then shown frames). With STV_HOST_FRAMES the run stops exactly at the
        // recording's last frame, so its report compares with the recording run's report.
        wchar_t path[MAX_PATH];
        if (GetEnvironmentVariableW(L"STV_HOST_REPLAY_PLAY", path, MAX_PATH)) {
            std::vector<std::uint8_t> bytes;
            FILE* pf = nullptr;
            if (!_wfopen_s(&pf, path, L"rb") && pf) {
                std::uint8_t chunk[65536];
                std::size_t n;
                while ((n = std::fread(chunk, 1, sizeof chunk, pf)) > 0) bytes.insert(bytes.end(), chunk, chunk + n);
                std::fclose(pf);
            }
            g_lbr_board = g_enhanced ? 1 : 0;
            g_lbr_row = {};
            g_lbr_row.name = "TEST";
            begin_leaderboard_replay(bytes);
            if (!g_lbr.active()) {
                MessageBoxA(nullptr, ("STV_HOST_REPLAY_PLAY: " + g_global_lb.replay_note).c_str(), "Smash T.V.", MB_ICONERROR);
                return 1;
            }
            // STV_HOST_REPLAY_SPEED=1|2|4|8 plays faster; STV_HOST_REPLAY_RESTART_AT=N runs WATCH AGAIN
            // (from the cue-point snapshot) after N shown frames. Both still end on the last frame.
            wchar_t num[32];
            if (GetEnvironmentVariableW(L"STV_HOST_REPLAY_SPEED", num, 32))
                while (g_lbr.speed() < std::clamp(_wtoi(num), 1, 8)) g_lbr.cycle_speed();
            if (GetEnvironmentVariableW(L"STV_HOST_REPLAY_RESTART_AT", num, 32)) g_lbr_restart_at = u64(std::max(0LL, _wtoi64(num)));
            const u64 shown = g_lbr.frames() - g_lbr.cue(), k = u64(g_lbr.speed());
            if (smoke_frames) smoke_frames = (shown + k - 1) / k;
            if (g_lbr_restart_at >= smoke_frames) g_lbr_restart_at = 0;
        }
    }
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
                g_bg_io.stop();
                return int(msg.wParam);
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        service_window_focus();
        poll_pad_controls();
        service_room_script();
        service_lobby();
        service_census();
        service_leaderboard();
        const bool frontend_reset = service_frontend_requests();
        QueryPerformanceCounter(&now);
        if (frontend_reset || previous_net_mode != g_net.on) {
            audio = g_audio.ok();
            simulation_clock.reset(u64(now.QuadPart));
            g_vrr_pacer.reset(/*keep_verdict=*/true);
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
        if (audio && g_audio_telemetry.enabled()) { (void)g_audio.queued(); audio_status(); }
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
            // The room's AI companions (the host's roster) live in both machines; this is their art.
            if (g_net.mr) {
                apply_characters(*g_net.mr);
                install_companion_assets(*g_net.mr);
            }
            while (budget-- > 0 && simulation_clock.due(u64(now.QuadPart) + g_tick_lead) && !g_net.ended) {
                net_tick(audio, output_was_paused);
                simulation_clock.consume();
                g_tick_lead = 0;
                ran = true;
                QueryPerformanceCounter(&now);
            }
            g_tick_lead = 0;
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
            if (ran && ++frames_since_save >= 55 * 60) { save_cmos_async(); frames_since_save = 0; }
            if (ran && g_net.mr) {
                apply_characters(*g_net.mr);
                install_companion_assets(*g_net.mr);
                present_frame(*g_net.mr);
            }
            QueryPerformanceCounter(&now);
            if (!g_net.ended && !simulation_clock.due(u64(now.QuadPart))) {
                g_camera_phase = paused ? 1.0f : float(std::clamp(1.0 - simulation_clock.remaining_seconds(u64(now.QuadPart)) / simulation_clock.kSeconds, 0.0, 1.0));
                const bool presented = present_current_frame(timer);
                if ((!presented || paused) && !g_tick_lead) {
                    QueryPerformanceCounter(&now);   // a due game tick must not wait behind a stale deadline
                    const HANDLE ready = presentation_wait_event();
                    const double remaining = simulation_clock.remaining_seconds(u64(now.QuadPart));
                    wait_seconds(timer, ready && !g_settings.sync_presentation() ? remaining
                                     : std::min(g_settings.sync_presentation()?0.008:0.004, remaining), ready);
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
                if (g_resident_ready) render_frame(g_wnd, false, false);
                else { InvalidateRect(g_wnd, nullptr, FALSE); UpdateWindow(g_wnd); }
            }
            QueryPerformanceCounter(&now);
            const u64 since = u64(now.QuadPart) - last_paint;
            wait_seconds(timer, since >= period ? 0.0 : std::min(0.004, double(period - since) / double(freq.QuadPart)));
            continue;
        }
        // Seeking owns the simulation clock during playback as well as pause.
        // Otherwise a playing replay advances at normal speed instead of skipping.
        if (g_paused || g_menu || g_m.stop || !g_snd.fault.empty() || g_lbr.seeking()) {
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
            // A short sound alone cannot fill a drained device buffer: silence follows it until it plays.
            if (audio && !g_menu_music.running() &&
                (g_menu_sfx.active() || (g_audio.priming() && g_audio.pending_samples()))) {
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
            if (g_lbr.active() && g_lbr_launch && g_mode_menu) {
                boot_skip = false; boot_pending_present = false;
                if (cue_leaderboard_replay(10)) show_leaderboard_replay();
                else if (g_m.stop || !g_snd.fault.empty()) { end_leaderboard_replay(); replay_note("REPLAY STOPPED - MACHINE FAULT"); }
                continue;
            }
            if (g_lbr.active() && !g_lbr_launch && g_lbr.seeking()) {   // a seek in progress, paused or not
                service_replay_seek(12);
                continue;
            }
            if (g_lbr.active() && !g_lbr_launch && !g_lbr.menu_open() && g_lbr_step_one) {
                g_lbr_step_one = false;
                if (!replay_frame(false)) {
                    g_lbr.finish();
                    g_paused = true;
                    g_pad_router.suppress_until_neutral();
                } else {
                    record_replay_bookmark();
                    if (g_frame_done) present_frame(g_m);
                    g_pcm.clear();
                }
                if (g_wnd) InvalidateRect(g_wnd, nullptr, FALSE);
                continue;
            }
            if (boot_skip && boot_skip_allowed && g_mode_menu && !g_title_submenu && !g_net.on && !g_host_solo && !g_lbr.active() &&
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
                // The static poster needs no display-rate animation; 30 Hz keeps the menu fades smooth.
                const double hz = g_settings.menu_3d ? display_refresh_hz(g_wnd) : std::min(30.0, display_refresh_hz(g_wnd));
                const u64 period = u64(double(freq.QuadPart) / hz);
                g_resident_effects.set_menu_budget(float(std::clamp(550.0 / hz, 2.5, 6.0)));
                if (u64(now.QuadPart) - last_scene >= period - period / 16) {
                    last_scene = u64(now.QuadPart);
                    render_frame(g_wnd, false, false);
                }
                QueryPerformanceCounter(&now);
                const u64 since = u64(now.QuadPart) - last_scene;
                booth_wait = since >= period ? 0.0 : std::min(0.004, double(period - since) / double(freq.QuadPart));
            }
            wait_seconds(timer, booth ? booth_wait : ((g_mode_menu || g_title_submenu) && g_resident_prepared ? 0.004 : 0.008));
            continue;
        }
        if (g_lbr.active() && g_lbr_launch) {
            // WATCH AGAIN: cue the restarted run unseen (black screen), then play on.
            boot_skip = false; boot_pending_present = false;
            if (cue_leaderboard_replay(12)) { g_lbr_launch = false; clock_paused = true; }
            else if (g_m.stop || !g_snd.fault.empty()) { end_leaderboard_replay(); continue; }
            if (g_lbr_launch) continue;
        }
        if (clock_paused) {
            simulation_clock.reset(u64(now.QuadPart));
            g_vrr_pacer.reset(/*keep_verdict=*/true);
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
            g_vrr_pacer.reset();
            g_vrr_pacer.on_game_frame(simulation_clock.deadline());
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
        const bool live_skip_rows = g_settings.run_ahead != 0 && !g_lbr.active();
        bool live_rows_skipped = false;
        while (budget-- > 0 && u64(now.QuadPart) >= g_tick_hold && simulation_clock.due(u64(now.QuadPart) + g_tick_lead)) {
            g_tick_lead = 0;
            if (u64(now.QuadPart) > simulation_clock.deadline())
                simulation_max_late_ms = std::max(simulation_max_late_ms,
                    1000.0 * double(u64(now.QuadPart) - simulation_clock.deadline()) / double(freq.QuadPart));
            LARGE_INTEGER sim_start{}, sim_end{};
            QueryPerformanceCounter(&sim_start);
            g_m.skip_presentation_pixels = live_skip_rows;
            live_rows_skipped |= live_skip_rows;
            if (g_host_solo) {
                const u32 p1 = stv::net::primary_input(local_player_input());
                g_proof.add(p1, 0, std::nullopt);
                g_vblank_p1 = p1; g_vblank_p2 = 0; g_vblank_inputs_pending = true;
                run_one_frame();
                g_vblank_inputs_pending = false;
                record_room_frame(p1,0);
            } else if (g_lbr.active()) {
                // Leaderboard replay: the recorded controls, no local input or recording. Faster
                // speeds run the extra frames unseen and show (and sound) the last of each group;
                // 0.5X slow-motion advances one recorded frame every two arcade ticks.
                // The recording's last frame is always a shown one.
                if (g_lbr_restart_at && frames_run == g_lbr_restart_at) {   // automation: WATCH AGAIN mid-run
                    if (!resume_replay_cue_point()) { write_player_log("Replay: cue-point restart failed."); return 1; }
                    smoke_frames += g_lbr_restart_at;
                    g_lbr_restart_at = 0;
                }
                if (!g_lbr.should_advance_tick()) {
                    g_frame_done = false;
                    g_pcm.clear();
                } else {
                    u64 extra = std::min<u64>(u64(g_lbr.speed() - 1), g_lbr.remaining() ? g_lbr.remaining() - 1 : 0);
                    bool more = true;
                    while (extra-- > 0 && more) {
                        more = replay_frame(true);
                        if (more) record_replay_bookmark();
                    }
                    if (!more || !replay_frame(false)) {
                        g_lbr.finish();
                        g_paused = true;
                        g_pad_router.suppress_until_neutral();
                        InvalidateRect(g_wnd, nullptr, FALSE);
                        break;
                    }
                    record_replay_bookmark();
                }
            } else {
                sample_inputs();
                record_local_frame();
                run_one_frame();
            }
            g_m.skip_presentation_pixels = false;
            QueryPerformanceCounter(&sim_end);
            if (smoke_frames) g_time_sim.add(sim_start, sim_end, u64(freq.QuadPart));
            if (g_frame_done) { ++frames_run; ++g_simulation_steps; }
            if (g_frame_done && !g_lbr.active()) leaderboard_after_frame();
            if (g_frame_done && !g_lbr.active()) service_after_frame();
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
            if (++frames_since_save >= 55 * 60) { save_cmos_async(); frames_since_save = 0; }
            QueryPerformanceCounter(&now);
            if (g_m.stop || !g_snd.fault.empty() || (smoke_frames && frames_run >= smoke_frames)) break;
        }
        g_tick_lead = 0;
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
            g_vrr_pacer.on_game_frame(simulation_clock.deadline());
            QueryPerformanceCounter(&scene_end);
            if (smoke_frames) g_time_scene.add(scene_start, scene_end, u64(freq.QuadPart));
        }
        QueryPerformanceCounter(&now);
        if (!simulation_clock.due(u64(now.QuadPart)) || u64(now.QuadPart) < g_tick_hold || (smoke_frames && frames_run >= smoke_frames)) {
            g_camera_phase = float(std::clamp(1.0 - simulation_clock.remaining_seconds(u64(now.QuadPart)) / simulation_clock.kSeconds, 0.0, 1.0));
            LARGE_INTEGER paint_start{}, paint_end{};
            QueryPerformanceCounter(&paint_start);
            const bool presented = present_current_frame(timer);
            QueryPerformanceCounter(&paint_end);
            if (smoke_frames && presented) g_time_present.add(paint_start, paint_end, u64(freq.QuadPart));
            if (smoke_frames && frames_run >= smoke_frames) { finish_report(); continue; }
            if (!presented && !g_tick_lead) {
                QueryPerformanceCounter(&now);   // a due game tick must not wait behind a stale deadline
                const HANDLE ready = presentation_wait_event();
                const double remaining = simulation_clock.remaining_seconds(u64(now.QuadPart));
                const double vrr_rem = next_vrr_wake_seconds(u64(now.QuadPart));
                const double target_wait = std::min(remaining, vrr_rem);
                wait_seconds(timer, ready && !g_settings.sync_presentation() ? target_wait
                                 : std::min(g_vrr_pacer.pacing_active() ? target_wait : (g_settings.sync_presentation()?0.008:0.004), target_wait), ready);
            }
        }
        // No unlocked presentation cap or simulation-rate nudge. Under load we
        // catch up owed game steps before another redraw. Optional VSync waits
        // on its worker; simulation/audio never wait for the compositor.
    }
}
