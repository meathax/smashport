#pragma once
// Edge-triggered host input router for skipping the end-of-circuit bonus results
// screen (WAVES.ASM CTP / enhanced_bonus_results_skip). Platform-neutral so it
// can be tested directly alongside the native engine.
//
// Policy:
// - While on the bonus results screen, suppress held START/PadA for already-active
//   players so holding a button across the boss-room exit never accidentally skips.
// - Wait kSettleFrames (~10 frames) after entering CTP so the results screen and
//   button prompt settle before accepting a skip press.
// - A fresh press (pad A / mapped START / keyboard ENTER, SPACE, or active player's
//   START key) emits a short pulse on the active player's retail START bit
//   (IN1 bit 2 = 0x0004 for P1, IN1 bit 5 = 0x0020 for P2; online mode always
//   emits 0x0004 for the local PC's active player so local_player_input() maps it
//   onto PlayerInput bit 0x200).
// - Inactive players (e.g. P2 pressing START2 to join mid-bonus-screen) are never
//   suppressed and never trigger a skip.
#include <array>
#include <cstdint>

namespace stv::host {

class BonusSkipRouter {
public:
    static constexpr unsigned kSettleFrames = 10;
    static constexpr unsigned kPulseFrames = 6;

    struct Result {
        std::uint16_t in1_mask = 0;   // START bit(s) to OR into active-high in1
        bool just_triggered = false;  // true on the single frame a skip begins (for host SFX)
    };

    void reset() {
        was_on_ = false;
        age_ = 0;
        pulse_left_ = 0;
        pulse_mask_ = 0;
        suppress_until_release_ = false;
        prev_held_ = {false, false};
        prev_universal_ = false;
        clear_pending_keys();
    }

    void clear_pending_keys() {
        key_universal_ = false;
        key_player_ = {false, false};
    }

    // Call when leaving a pause/PC menu so confirming "RESUME" with A/ENTER never
    // immediately skips the bonus screen on the frame the menu closes.
    void suppress_until_release() {
        clear_pending_keys();
        suppress_until_release_ = true;
    }

    // Latch a non-repeat WM_KEYDOWN press while on the bonus results screen.
    // player: 0 = START1, 1 = START2, -1 = universal confirm (ENTER / SPACE).
    void note_key_press(int player) {
        if (player == 0) key_player_[0] = true;
        else if (player == 1) key_player_[1] = true;
        else key_universal_ = true;
    }

    // Advance one game tick.
    // - on_bonus: stv::gsp::in_bonus_results_screen(owner)
    // - status: retail STATUS word (bit 0 = P1 active, bit 1 = P2 active)
    // - online: true during online rollback play (slot 0 controls host=P1 / guest=P2)
    // - host: true if this peer is P1 in online play
    // - slot_held: {slot0_confirm_or_start_held, slot1_confirm_or_start_held}
    // - universal_held: ENTER or SPACE currently held
    Result step(bool on_bonus, std::uint16_t status, bool online, bool host,
                std::array<bool, 2> slot_held, bool universal_held) {
        Result out;
        if (!on_bonus) {
            was_on_ = false;
            age_ = 0;
            pulse_left_ = 0;
            pulse_mask_ = 0;
            suppress_until_release_ = false;
            prev_held_ = slot_held;
            prev_universal_ = universal_held;
            clear_pending_keys();
            return out;
        }

        const bool first_frame = !was_on_;
        was_on_ = true;
        if (age_ < 1000000u) ++age_;

        const bool p1_active = (status & 1u) != 0;
        const bool p2_active = (status & 2u) != 0;
        const bool any_active = online ? (host ? p1_active : p2_active) : (p1_active || p2_active);

        if (first_frame) {
            // Require release of anything already held on entry, and ignore stale latches.
            prev_held_ = slot_held;
            prev_universal_ = universal_held;
            clear_pending_keys();
            return out;
        }

        if (suppress_until_release_) {
            const bool still_held = (online ? slot_held[0] : (slot_held[0] || slot_held[1])) || universal_held;
            prev_held_ = slot_held;
            prev_universal_ = universal_held;
            clear_pending_keys();
            if (!still_held) suppress_until_release_ = false;
            return out;
        }

        const bool fresh_slot0 = slot_held[0] && !prev_held_[0];
        const bool fresh_slot1 = slot_held[1] && !prev_held_[1];
        const bool fresh_uni = (universal_held && !prev_universal_) || key_universal_;
        const bool fresh_k0 = key_player_[0];
        const bool fresh_k1 = key_player_[1];
        prev_held_ = slot_held;
        prev_universal_ = universal_held;
        clear_pending_keys();

        if (pulse_left_ > 0) {
            out.in1_mask = pulse_mask_;
            --pulse_left_;
            return out;
        }

        if (!any_active || age_ < kSettleFrames) return out;

        std::uint16_t mask = 0;
        if (online) {
            // Online local_player_input() maps in1 bit 0x0004 -> PlayerInput bit 0x200
            // for this PC's logical player (host = P1, guest = P2).
            if (fresh_slot0 || fresh_k0 || fresh_uni) mask = 0x0004u;
        } else {
            if (p1_active && (fresh_slot0 || fresh_k0 || fresh_uni)) mask |= 0x0004u;
            else if (p2_active && (fresh_slot1 || fresh_k1 || fresh_uni)) mask |= 0x0020u;
        }

        if (mask != 0) {
            pulse_mask_ = mask;
            pulse_left_ = kPulseFrames - 1;
            out.in1_mask = mask;
            out.just_triggered = true;
        }
        return out;
    }

private:
    bool was_on_ = false;
    unsigned age_ = 0;
    unsigned pulse_left_ = 0;
    std::uint16_t pulse_mask_ = 0;
    bool suppress_until_release_ = false;
    std::array<bool, 2> prev_held_{false, false};
    bool prev_universal_ = false;
    bool key_universal_ = false;
    std::array<bool, 2> key_player_{false, false};
};

} // namespace stv::host
