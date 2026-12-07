#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace stv::host {
// XInput button values; triggers use otherwise unused upper bits.
inline constexpr std::uint32_t PadUp=1, PadDown=2, PadLeft=4, PadRight=8,
    PadStart=0x10, PadBack=0x20, PadL3=0x40, PadR3=0x80, PadLB=0x100, PadRB=0x200, PadClear=PadRB,
    PadA=0x1000, PadB=0x2000, PadX=0x4000, PadY=0x8000,
    PadLT=0x10000, PadRT=0x20000,
    // Virtual buttons: an analog stick pushed past the dead zone in one direction.
    PadLSUp=0x40000, PadLSDown=0x80000, PadLSLeft=0x100000, PadLSRight=0x200000,
    PadRSUp=0x400000, PadRSDown=0x800000, PadRSLeft=0x1000000, PadRSRight=0x2000000;
inline constexpr std::uint32_t PadLeftStick=0x3c0000, PadRightStick=0x3c00000;
// Everything a player can bind. START opens the PC menu and RB clears a binding.
inline constexpr std::uint32_t PadAssignable=0x3fff1ef;
// Stick directions as virtual buttons; x right and y up positive, either stick.
// Eight equal sectors outside the dead zone: a diagonal closes two directions,
// a push near an axis closes exactly one (so binding capture sees one button).
inline std::uint32_t stick_buttons(int x, int y, int deadzone, bool right) {
    const long long ax = x < 0 ? -(long long)x : x, ay = y < 0 ? -(long long)y : y;
    if (ax*ax + ay*ay <= (long long)deadzone*deadzone) return 0;
    const std::uint32_t base = right ? PadRSUp : PadLSUp;
    std::uint32_t bits = 0;
    // tan(22.5 degrees) ~= 0.4142 = 4142/10000
    if (ay*10000 > ax*4142) bits |= y > 0 ? base : base << 1;
    if (ax*10000 > ay*4142) bits |= x < 0 ? base << 2 : base << 3;
    return bits;
}
// Opposed keys or overlapping device bindings cannot close both
// contacts on the same axis of one cabinet stick.
inline std::uint16_t arcade_contacts(std::uint16_t bits) {
    if ((bits & 3) == 3) bits &= std::uint16_t(~3);
    if ((bits & 12) == 12) bits &= std::uint16_t(~12);
    return bits;
}
// 8-way digital stick with circular dead zone; returns bits up/down/left/right (1/2/4/8).
inline std::uint16_t stick_bits(int x, int y, int deadzone) {
    const long long lx = x, ly = y, dz = deadzone;
    if (lx * lx + ly * ly <= dz * dz) return 0;
    const int ax = x < 0 ? -x : x, ay = y < 0 ? -y : y;
    // Nearest of eight equal sectors. tan(22.5 degrees) separates an axis
    // from its adjacent diagonal. Throw outside the dead zone is digital.
    constexpr double boundary = 0.414213562373095;
    const std::uint16_t horizontal = x < 0 ? 4 : 8;
    const std::uint16_t vertical = y < 0 ? 2 : 1;
    if (ax < ay * boundary) return vertical;
    if (ay < ax * boundary) return horizontal;
    return horizontal | vertical;
}
struct PadSnapshot {
    bool connected=false;
    std::uint32_t buttons=0;
    std::uint8_t move=0, fire=0;
    std::uint8_t aim=0; // sub-sector angle in the high six network input bits
    std::uint16_t motion=0;
    bool neutral() const { return buttons==0 && move==0 && fire==0; }
};
// Shared twin-stick analog/digital conversion for both Windows and Linux hosts.
// x right positive, y up positive. Updates state.buttons (virtual stick buttons),
// state.move, state.fire, state.motion, state.aim, and firing hysteresis.
inline void apply_analog_sticks(PadSnapshot& state, int lx_raw, int ly_raw, int rx_raw, int ry_raw,
                                int deadzone, bool enhanced, bool& firing, double pixel_aspect = 5.0 / 6.0) {
    if (!state.connected) {
        firing = false;
        return;
    }
    const int clx = std::clamp(lx_raw, -32768, 32767);
    const int cly = std::clamp(ly_raw, -32768, 32767);
    const int crx = std::clamp(rx_raw, -32768, 32767);
    const int cry = std::clamp(ry_raw, -32768, 32767);
    state.buttons |= stick_buttons(clx, cly, deadzone, false)
                   | stick_buttons(crx, cry, deadzone, true);
    if (!enhanced) {
        state.move = std::uint8_t(stick_bits(clx, cly, deadzone));
        state.fire = std::uint8_t(stick_bits(crx, cry, deadzone));
        state.motion = 0;
        state.aim = 0;
        firing = false;
        return;
    }
    const double lx = double(clx), ly = -double(cly);
    const double radius = std::hypot(lx, ly);
    state.move = 0;
    state.motion = 0;
    if (radius > deadzone) {
        const double strength = std::min(1.0, (radius - deadzone) / (32767.0 - deadzone));
        // Keep the direction true on screen with non-square arcade pixels.
        const double nx = lx / pixel_aspect;
        const double scale = strength * 127.0 / std::hypot(nx, ly);
        const int mx = int(std::lround(nx * scale)), my = int(std::lround(ly * scale));
        state.motion = std::uint16_t(std::uint8_t(mx)) | (std::uint16_t(std::uint8_t(my)) << 8);
        if (state.motion) {
            constexpr std::uint8_t directions[] = {1, 9, 8, 10, 2, 6, 4, 5};
            const int sector = int(std::lround(std::atan2(nx, -ly) * 4.0 / 3.14159265358979323846));
            state.move = directions[(sector + 8) % 8];
        }
    }
    const double sx = double(crx), sy = double(cry);
    const double threshold = deadzone * (firing ? 0.82 : 1.0);
    state.fire = 0;
    state.aim = 0;
    if (sx * sx + sy * sy > threshold * threshold) {
        // Clockwise from up, corrected for the arcade pixel aspect.
        const double angle = std::atan2(sx / pixel_aspect, sy);
        const double sectors = angle * (4.0 / 3.14159265358979323846);
        const int sector = int(std::floor(sectors + 0.5));
        constexpr int bits[] = {1, 9, 8, 10, 2, 6, 4, 5};
        state.fire = std::uint8_t(bits[(sector + 8) % 8]);
        state.aim = std::uint8_t(32 + std::lround((sectors - sector) * 62.0));
    }
    firing = state.aim != 0;
}
// A held confirm input must not become an automatic continue on a life/state
// transition. Arm only on a fresh press while start/join/continue is eligible.
class ConfirmStartRouter {
    std::array<bool,2> held_{}, armed_{};
public:
    void reset() {held_.fill(false);armed_.fill(false);}
    bool update(int player,bool confirm,bool eligible) {
        if(confirm&&!held_[player])armed_[player]=eligible;
        if(!confirm || !eligible)armed_[player]=false;
        held_[player]=confirm;
        return confirm&&armed_[player]&&eligible;
    }
};
// XInput fallback: the first two connected user indices (of four) drive the two
// pad slots, so a pad Windows puts on index 3 or 4 (another device or a virtual
// pad holding 1) still plays. An assignment is kept while its pad stays
// connected, so unplugging P1 never moves P2's pad to P1.
class PadSlotMap {
    std::array<int,2> owner_{-1,-1};
public:
    // connected: bit i set when XInput user index i reports a pad.
    void update(unsigned connected) {
        for(auto& o:owner_) if(o>=0 && !((connected>>o)&1)) o=-1;
        for(int i=0;i<4;++i) {
            if(!((connected>>i)&1) || owner_[0]==i || owner_[1]==i) continue;
            if(owner_[0]<0) owner_[0]=i; else if(owner_[1]<0) owner_[1]=i;
        }
    }
    int physical(int slot) const { return owner_[slot]; }
};
enum class PadEvent { None, Open, Up, Down, Left, Right, Confirm, Back, Reset };

class PadBindings {
public:
    static constexpr int Count=20;
    std::array<std::uint32_t,Count> buttons{};
    PadBindings() { reset(); }
    static int player(int action) { return action<16 ? action/8 : action&1; }
    static bool valid(std::uint32_t button) {
        return (button&~PadAssignable)==0 && (button==0 || (button&(button-1))==0);
    }
    void reset() {
        buttons.fill(0);
        for(int p=0;p<2;++p) {
            for(int b=0;b<4;++b) buttons[p*8+b]=std::uint32_t(1)<<b;
            buttons[16+p]=PadBack;
            buttons[18+p]=PadA; // arcade confirm; physical START belongs to the host
        }
    }
    // Swap a conflicting binding within the same logical player, preserving access.
    // -2: invalid; -1: no conflict; otherwise the swapped action index.
    int assign(int action, std::uint32_t button) {
        if(action<0 || action>=Count || !valid(button)) return -2;
        int conflict=-1;
        if(button) for(int i=0;i<Count;++i)
            if(i!=action && player(i)==player(action) && buttons[i]==button) {
                conflict=i; break;
            }
        if(conflict>=0) buttons[conflict]=buttons[action];
        buttons[action]=button;
        return conflict;
    }
    // True when any of this player's actions is bound to one of the given buttons.
    bool uses(int player_index, std::uint32_t mask) const {
        for(int i=0;i<Count;++i) if(player(i)==player_index && (buttons[i]&mask)) return true;
        return false;
    }
    bool held(int action, const PadSnapshot& state) const {
        return state.connected && buttons[action]!=0 && (state.buttons&buttons[action])!=0;
    }
};

class PadRouter {
    struct Slot {
        PadSnapshot state{};
        bool blocked=true;
        std::uint32_t fresh=0;
        std::uint8_t navigation=0;
        std::uint64_t repeat_at=0;
    };
    std::array<Slot,2> slots_{};
    bool focused_=false, overlay_=false;
public:
    void suppress_until_neutral() { for(auto& s:slots_) s.blocked=true; }
    void set_overlay(bool open) {
        if(open!=overlay_) { overlay_=open; suppress_until_neutral(); }
    }
    std::uint32_t fresh(int slot) const { return slots_[slot].fresh; }
    PadSnapshot game(int slot) const {
        const auto& s=slots_[slot];
        return focused_ && !overlay_ && !s.blocked ? s.state : PadSnapshot{};
    }
    PadEvent update(int slot, PadSnapshot now, bool focused, std::uint64_t millis) {
        auto& s=slots_[slot];
        const auto prior=s.state;
        s.state=now; s.fresh=0;
        focused_=focused;
        if(!focused || !now.connected || !prior.connected) s.blocked=true;
        if(s.blocked) {
            s.navigation=0; s.repeat_at=0;
            if(focused && now.connected && now.neutral()) s.blocked=false;
            return PadEvent::None;
        }
        s.fresh=now.buttons&~prior.buttons;
        if(s.fresh&PadStart) return PadEvent::Open;
        constexpr auto chord=PadL3|PadR3;
        if((now.buttons&chord)==chord && (prior.buttons&chord)!=chord) return PadEvent::Open;
        if(!overlay_) return PadEvent::None;
        if(s.fresh&PadA) return PadEvent::Confirm;
        if(s.fresh&PadB) return PadEvent::Back;
        if(s.fresh&PadX) return PadEvent::Reset;
        const auto nav=std::uint8_t((now.buttons&15)|now.move);
        // Opposing directions cancel; held navigation repeats without repeating activation.
        const auto dir=std::uint8_t((nav&3)==3 ? nav&12 : (nav&3) ? nav&3 : (nav&12)==12 ? 0 : nav&12);
        bool trigger=false;
        if(dir!=s.navigation) { s.navigation=dir; s.repeat_at=millis+350; trigger=dir!=0; }
        else if(dir && millis>=s.repeat_at) { s.repeat_at=millis+120; trigger=true; }
        if(!trigger) return PadEvent::None;
        return dir==1 ? PadEvent::Up : dir==2 ? PadEvent::Down : dir==4 ? PadEvent::Left : dir==8 ? PadEvent::Right : PadEvent::None;
    }
};
} // namespace stv::host
