#pragma once
// Widescreen-only deployable Turrets (25 types, Variant ids 301..325, VariantFamily::Turret).
// 100% deterministic POD state (serialized in save_state/load_state with optional trailer "TUR1"),
// zero retail ROM art, never active in Classic 4:3 (reference_l8) or attract mode.
#include "stv/gsp/core.hpp"
#include <cstdint>

namespace stv::gsp {

struct Machine;

// First Turret variant ID (Variant ids 301..325 => local turret type 0..24)
inline constexpr u16 kFirstTurretVariant = 301;
inline constexpr u16 kTurretTypeCount = 25;

// Palette bank assignments inside Machine::pens (4096 entries = 64 banks of 64 pens).
// Retail Williams Y-unit PALRAM (32 palettes) maps to banks with (bank & 3) in {0, 1}.
// Banks with (bank & 3) in {2, 3} are guaranteed retail-free; we use {50, 51, 54, 58}
// (disjoint from companion banks 42, 43, 46, 47, FX 59, and P3/P4 62, 63) for the 4 turret palette banks.
inline constexpr u16 kTurretPalBanks[4] = {50u, 51u, 54u, 58u};
inline constexpr u16 turret_pal_bank(u8 bank_idx) { return kTurretPalBanks[bank_idx & 3u]; }

struct TurretBeam {
    u8 active{};
    u8 kind{};         // 0=rail/laser, 1=lightning arc, 2=solar beam, 3=sniper sight
    u8 bank{};         // palette bank offset 0..4
    u8 accent_slot{};  // accent slot 0..7
    u8 life{};
    u8 max_life{};
    u8 width{};        // 1..3 px
    u8 pad{};
    s16 x0{}, y0{};    // screen-relative local coordinates (added to VIS_MINX / VIS_MINY)
    s16 x1{}, y1{};
};

struct TurretFx {
    u8 active{};
    u8 kind{};         // 0=deploy, 1=muzzle, 2=boom
    u8 bank{};
    u8 accent_slot{};
    u8 tick{};
    u8 max_ticks{};
    u8 pad[2]{};
    s16 x{}, y{};      // local arena coordinates
};

struct TurretActor {
    u8 active{};
    u8 type{};         // 0..24 (variant - kFirstTurretVariant)
    u8 owner{};        // 0=P1, 1=P2
    u8 tier{};         // 1..4
    u16 variant{};     // Variant id (301..325)
    u16 life{};        // frames remaining (room safety cap)
    u16 max_life{};
    u16 ammo{};        // volleys/rounds remaining (decrements only on fire)
    u16 max_ammo{};
    u16 fire_cd{};     // frames until next shot
    u16 anim_tick{};   // continuous animation counter (gears, coils, rotors, rings)
    u16 angle_deg{};   // current head angle in degrees 0..359 (0=East, 90=South)
    u16 target_deg{};  // desired angle toward target
    u8 recoil{};       // >0 during firing recoil animation (frames)
    u8 deploy_tick{};  // >0 during initial pop-up deploy animation
    u16 phase{};       // shots fired counter (deterministic hash/oscillation)
    u16 reserved{};    // the alignment gap, initialized: snapshots are compared byte for byte
    s32 wx{}, wy{};    // world pixel coordinates (same coordinate space as OXPOS/OYPOS)
};

struct TurretState {
    static constexpr int kMaxTurrets = 8;
    static constexpr int kMaxBeams = 16;
    static constexpr int kMaxFx = 24;

    u16 active_circuit{0xffff};
    u16 active_wave{0xffff};
    u32 rng_state{0x54555254u};
    u32 last_sfx_frame{0};

    TurretActor turrets[kMaxTurrets]{};
    TurretBeam beams[kMaxBeams]{};
    TurretFx fx[kMaxFx]{};

    bool empty() const {
        for (const auto& t : turrets) if (t.active) return false;
        for (const auto& b : beams) if (b.active) return false;
        for (const auto& f : fx) if (f.active) return false;
        return true;
    }
};

struct TurretVisualInfo {
    u8 pal_bank{};
    u8 accent_slot{};
    u8 base_kind{};
    u8 head_kind{};
    u32 accent_rgb{};
};

void turrets_reset(Machine& m);
void turrets_install_palettes(Machine& m);
void turrets_deploy(Machine& m, int player, u16 variant_id, s32 world_x, s32 world_y);
void turrets_tick(Machine& m);
void turrets_render(Machine& m);
bool turrets_has_active(const Machine& m, u16 variant_id);
TurretVisualInfo turret_visual_info(u8 type);

} // namespace stv::gsp
