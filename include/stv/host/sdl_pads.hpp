#pragma once

#include "stv/host/pad.hpp"
#include <SDL3/SDL.h>
#include <algorithm>
#include <string>
#include <utility>
#include <vector>

namespace stv::host {
struct AnalogPad {
    PadSnapshot state;
    int lx{}, ly{}, rx{}, ry{};
};

// Hotplug and power events for the host's notice line, in the order they happened.
struct PadNotice {
    enum class Kind { Connected, Disconnected, BatteryLow } kind;
    int slot = 0;
    std::string name;
};

// Hold devices by instance ID so disconnecting P1 does not renumber P2.
// Devices SDL recognises as gamepads (XInput, Xbox, PlayStation, Switch and
// every controller in SDL's mapping database) use the standard gamepad layout.
// Any other stick-type controller (generic DirectInput/HID pads with no mapping)
// is opened as a raw joystick with a conventional layout, so it still moves,
// fires and navigates, and every input stays rebindable. An optional
// gamecontrollerdb.txt beside the executable adds community mappings.
class SdlPads {
public:
    SdlPads() : ready_(init()) {
        if (!ready_) return;
        if (const char* base = SDL_GetBasePath()) {
            const std::string db = std::string(base) + "gamecontrollerdb.txt";
            if (SDL_GetPathInfo(db.c_str(), nullptr)) SDL_AddGamepadMappingsFromFile(db.c_str());
        }
    }
    ~SdlPads() {
        for (auto& device : devices_) close(device);
        if (ready_) SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
    }
    SdlPads(const SdlPads&) = delete;
    SdlPads& operator=(const SdlPads&) = delete;
    bool ready() const { return ready_; }

    // The caller's own event loop saw a controller arrive.
    void rescan() { enumerated_once_ = false; }

    void refresh() {
        if (!ready_) return;
        SDL_PumpEvents();
        SDL_UpdateJoysticks();
        SDL_UpdateGamepads();
        bool need_enum = !enumerated_once_;
        SDL_Event ev;
        // Only controller events: on Linux this queue also carries the window's keys and close request.
        while (SDL_PeepEvents(&ev, 1, SDL_GETEVENT, SDL_EVENT_JOYSTICK_AXIS_MOTION,
                              SDL_EVENT_GAMEPAD_STEAM_HANDLE_UPDATED) > 0) {
            if (ev.type == SDL_EVENT_JOYSTICK_ADDED || ev.type == SDL_EVENT_GAMEPAD_ADDED)
                need_enum = true;
        }
        const Uint64 now_ms = SDL_GetTicks();
        for (int n = 0; n < kSlots; ++n) {
            auto& device = devices_[n];
            const bool alive = device.pad ? SDL_GamepadConnected(device.pad)
                             : device.joystick ? SDL_JoystickConnected(device.joystick) : true;
            if (!alive) { notices_.push_back({PadNotice::Kind::Disconnected, n, device.name}); close(device); }
        }
        check_battery(now_ms);
        if (full()) return;
        if (!need_enum && now_ms - last_enum_ms_ < 1500u) return;
        enumerated_once_ = true;
        last_enum_ms_ = now_ms;
        int count = 0;
        auto* ids = SDL_GetJoysticks(&count);
        for (int i = 0; ids && i < count; ++i) {
            if (open_id(ids[i])) continue;
            // Wheels, pedals and sensors are probed once, not reopened on every poll.
            if (std::find(rejected_.begin(), rejected_.end(), ids[i]) != rejected_.end()) continue;
            // SDL can carry a gamepad mapping for a wheel or flight stick; those never take a pad slot.
            const auto type = SDL_GetJoystickTypeForID(ids[i]);
            if (type == SDL_JOYSTICK_TYPE_WHEEL || type == SDL_JOYSTICK_TYPE_FLIGHT_STICK ||
                type == SDL_JOYSTICK_TYPE_THROTTLE) { rejected_.push_back(ids[i]); continue; }
            const int n = free_slot();
            auto& slot = devices_[n];
            if (SDL_IsGamepad(ids[i])) {
                if ((slot.pad = SDL_OpenGamepad(ids[i]))) {
                    slot.id = ids[i];
                    // Lights the matching player LED on Xbox, PlayStation and Switch pads.
                    SDL_SetGamepadPlayerIndex(slot.pad, n);
                    const char* name = SDL_GetGamepadName(slot.pad);
                    slot.name = name ? name : "";
                }
            } else if (auto* joystick = SDL_OpenJoystick(ids[i])) {
                if (generic_pad(joystick)) {
                    slot.joystick = joystick; slot.id = ids[i];
                    SDL_SetJoystickPlayerIndex(joystick, n);
                    const char* name = SDL_GetJoystickName(joystick);
                    slot.name = name ? name : "";
                } else { SDL_CloseJoystick(joystick); rejected_.push_back(ids[i]); }
            }
            if (slot.id) notices_.push_back({PadNotice::Kind::Connected, n, slot.name});
            if (full()) break;
        }
        SDL_free(ids);
    }

    std::vector<PadNotice> take_notices() { return std::exchange(notices_, {}); }
    bool connected(int slot) const { return devices_[slot].id != 0; }
    // A PlayStation pad (PS3/PS4/PS5): menus show its button symbols in automatic prompt mode.
    bool playstation(int slot) const {
        auto* pad = devices_[slot].pad;
        if (!pad) return false;
        const auto type = SDL_GetGamepadType(pad);
        return type == SDL_GAMEPAD_TYPE_PS3 || type == SDL_GAMEPAD_TYPE_PS4 || type == SDL_GAMEPAD_TYPE_PS5;
    }

    AnalogPad read(int slot) const {
        const auto& device = devices_[slot];
        if (device.pad) return read_gamepad(device.pad);
        if (device.joystick) return read_joystick(device.joystick);
        return {};
    }

    // A raw joystick qualifies as a pad when it has two sticks' worth of axes or
    // a hat plus a stick, and enough buttons to confirm/back/fire.
    static bool generic_pad(SDL_Joystick* joystick) {
        const int axes = SDL_GetNumJoystickAxes(joystick), hats = SDL_GetNumJoystickHats(joystick);
        const int buttons = SDL_GetNumJoystickButtons(joystick);
        const auto type = SDL_GetJoystickType(joystick);
        if (type == SDL_JOYSTICK_TYPE_WHEEL || type == SDL_JOYSTICK_TYPE_FLIGHT_STICK ||
            type == SDL_JOYSTICK_TYPE_THROTTLE) return false;
        return buttons >= 4 && (axes >= 2 || hats >= 1);
    }

private:
    static bool init() {
        // The host owns focus gating; SDL has no window of its own here.
        SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
        return SDL_InitSubSystem(SDL_INIT_GAMEPAD);
    }
    struct Device {
        SDL_JoystickID id = 0;
        SDL_Gamepad* pad = nullptr;
        SDL_Joystick* joystick = nullptr;
        std::string name;
        bool battery_warned = false;
    };
    // A wireless pad at or below 15% charge is reported once per connection;
    // throttled to ~20 s using elapsed time.
    void check_battery(Uint64 now_ms) {
        if (now_ms - last_battery_ms_ < 20000u) return;
        last_battery_ms_ = now_ms;
        for (int n = 0; n < kSlots; ++n) {
            auto& device = devices_[n];
            SDL_Joystick* joystick = device.pad ? SDL_GetGamepadJoystick(device.pad) : device.joystick;
            if (!joystick || device.battery_warned) continue;
            int percent = -1;
            if (SDL_GetJoystickPowerInfo(joystick, &percent) == SDL_POWERSTATE_ON_BATTERY && percent >= 0 && percent <= 15) {
                device.battery_warned = true;
                notices_.push_back({PadNotice::Kind::BatteryLow, n, device.name});
            }
        }
    }
    static void close(Device& device) {
        if (device.pad) SDL_CloseGamepad(device.pad);
        if (device.joystick) SDL_CloseJoystick(device.joystick);
        device = {};
    }

    static AnalogPad read_gamepad(SDL_Gamepad* pad) {
        AnalogPad sample;
        sample.state.connected = true;
        constexpr std::pair<SDL_GamepadButton, std::uint32_t> buttons[] = {
            {SDL_GAMEPAD_BUTTON_DPAD_UP, PadUp}, {SDL_GAMEPAD_BUTTON_DPAD_DOWN, PadDown},
            {SDL_GAMEPAD_BUTTON_DPAD_LEFT, PadLeft}, {SDL_GAMEPAD_BUTTON_DPAD_RIGHT, PadRight},
            {SDL_GAMEPAD_BUTTON_SOUTH, PadA}, {SDL_GAMEPAD_BUTTON_EAST, PadB},
            {SDL_GAMEPAD_BUTTON_WEST, PadX}, {SDL_GAMEPAD_BUTTON_NORTH, PadY},
            {SDL_GAMEPAD_BUTTON_START, PadStart}, {SDL_GAMEPAD_BUTTON_BACK, PadBack},
            {SDL_GAMEPAD_BUTTON_LEFT_STICK, PadL3}, {SDL_GAMEPAD_BUTTON_RIGHT_STICK, PadR3},
            {SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, PadLB}, {SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, PadRB},
        };
        for (const auto& [button, bit] : buttons)
            if (SDL_GetGamepadButton(pad, button)) sample.state.buttons |= bit;
        if (SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFT_TRIGGER) > 3855) sample.state.buttons |= PadLT;
        if (SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) > 3855) sample.state.buttons |= PadRT;
        sample.lx = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTX);
        sample.ly = std::clamp(-int(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTY)), -32768, 32767);
        sample.rx = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHTX);
        sample.ry = std::clamp(-int(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHTY)), -32768, 32767);
        return sample;
    }

    // Unmapped HID pad. Axes follow the HID usage order X, Y, Z, Rx, Ry, Rz:
    // four-axis pads put the right stick on Z/Rz (2, 3); five or more axes are
    // Xbox-style with the right stick on Rx/Ry (3, 4). Twelve or more buttons
    // use the common USB pad order (8 select, 9 start, 10/11 stick clicks),
    // otherwise the DirectInput Xbox order (6 back, 7 start, 8/9 stick clicks).
    static AnalogPad read_joystick(SDL_Joystick* joystick) {
        AnalogPad sample;
        sample.state.connected = true;
        const int axes = SDL_GetNumJoystickAxes(joystick);
        const int count = SDL_GetNumJoystickButtons(joystick);
        const auto axis = [&](int index) { return index < axes ? int(SDL_GetJoystickAxis(joystick, index)) : 0; };
        sample.lx = axis(0);
        sample.ly = std::clamp(-axis(1), -32768, 32767);
        const int right = axes >= 5 ? 3 : 2;
        if (axes >= 4) { sample.rx = axis(right); sample.ry = std::clamp(-axis(right + 1), -32768, 32767); }
        constexpr std::uint32_t xbox[] = {PadA, PadB, PadX, PadY, PadLB, PadRB, PadBack, PadStart, PadL3, PadR3};
        constexpr std::uint32_t usb[] = {PadA, PadB, PadX, PadY, PadLB, PadRB, PadLT, PadRT,
                                         PadBack, PadStart, PadL3, PadR3};
        const auto* layout = count >= 12 ? usb : xbox;
        const int mapped = count >= 12 ? 12 : 10;
        for (int i = 0; i < mapped && i < count; ++i)
            if (SDL_GetJoystickButton(joystick, i)) sample.state.buttons |= layout[i];
        if (SDL_GetNumJoystickHats(joystick) > 0) {
            const auto hat = SDL_GetJoystickHat(joystick, 0);
            if (hat & SDL_HAT_UP) sample.state.buttons |= PadUp;
            if (hat & SDL_HAT_DOWN) sample.state.buttons |= PadDown;
            if (hat & SDL_HAT_LEFT) sample.state.buttons |= PadLeft;
            if (hat & SDL_HAT_RIGHT) sample.state.buttons |= PadRight;
        }
        return sample;
    }

    bool ready_;
    // Pads 1-2 play P1/P2; pads 3-4 play the Widescreen players 3/4 (src/gsp/extra_players.cpp).
    static constexpr int kSlots = 4;
    std::array<Device, kSlots> devices_{};
    bool full() const { for (const auto& d : devices_) if (!d.id) return false; return true; }
    bool open_id(SDL_JoystickID id) const { for (const auto& d : devices_) if (d.id == id) return true; return false; }
    int free_slot() const { for (int n = 0; n < kSlots; ++n) if (!devices_[n].id) return n; return kSlots - 1; }
    std::vector<SDL_JoystickID> rejected_;
    std::vector<PadNotice> notices_;
    bool enumerated_once_ = false;
    Uint64 last_enum_ms_ = 0;
    Uint64 last_battery_ms_ = 0;
};
} // namespace stv::host
