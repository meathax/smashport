#pragma once
// Widescreen-only players 3 and 4 (src/gsp/extra_players.cpp, docs/FOUR_PLAYER.md).
//
// The retail game owns players 1 and 2. Players 3 and 4 are human-driven fighters on the
// companion runtime (src/gsp/companions.cpp): P3 drives body slot 4, P4 slot 5 (after the four AI
// companion slots, so a full companion roster stays in the game), with the
// same retail sprites, doorway entries, deaths and character signature weapons. This owner adds
// what makes them players: their controls, credits (the retail coin/credit CMOS and its
// start/continue prices), lives, score, extra lives and the top-wall score/lives text.
//
// All of it is deterministic machine state, saved as the optional snapshot trailer "XPL1" only
// when not empty, so a game nobody joins as P3/P4 keeps its previous snapshots, hashes and
// replays byte for byte. Classic 4:3 (reference_l8) never runs it.
#include "stv/gsp/core.hpp"
#include "stv/gsp/companions.hpp"

#include <type_traits>

namespace stv::gsp {

struct Machine;

inline constexpr int kExtraPlayers = 2;            // P3, P4
inline constexpr int kExtraPlayerFirstSlot = kMaxCompanions;   // body slot driven by P3 (P4 = the next)
inline constexpr int extra_player_slot(int index) { return kExtraPlayerFirstSlot + index; }

// Controls of one player for one frame, the net::PlayerInput layout: stick bits 0-3
// (up/down/left/right), fire bits 4-7, coin bit 8, start bit 9, fine aim bits 10-15, analog
// movement x/y in bits 16-23/24-31. While start is held by a player who is not in the game,
// bits 16-23 carry the character and 24-27 the style the player joins with.
inline constexpr u32 kXpStart = 0x200u, kXpCoin = 0x100u;
inline constexpr u32 xp_join_input(u32 controls, int character, int style) {
    return (controls & 0xffffu) | (u32(character & 0xff) << 16) | (u32(style & 0x0f) << 24);
}

struct ExtraPlayer {
    u8 joined{};        // in the game: in play, dying or waiting to respawn
    u8 lives{};         // lives left, the one in play included
    u8 char_id{};       // characters.hpp index (0..99) of the fighter
    u8 outfit{};        // outfits.hpp style when char_id == 0
    u8 continues{};     // buy-ins after the first this game
    u8 played{};        // joined at least once this game (the next START is a continue)
    u16 notice{};       // frames left of the GAME OVER notice
    u32 score{};        // points (binary)
    u32 next_life{};    // score that awards the next extra life
    u32 input{};        // this frame's controls
    u32 prev_input{};   // last frame's controls (edges)
    u32 kills{};        // enemies credited this game
    u8 room_lives{};    // 1 + lives when this room began (0 = not in the game then): no-death bonus
    u8 life_flash{};    // frames left of the extra-life flash on the HUD
    u16 bonus_show{};   // frames left of the room-bonus line on the HUD
    u32 bonus{};        // the last room bonus (points)
    u16 rapid{};        // frames left of rapid fire (a weapon pickup)
    u16 shield{};       // frames left of the force field
    u16 shoes{};        // frames left of the speed shoes
    u16 msg_show{};     // frames left of the pickup / chain message on the HUD
    u32 msg_value{};    // its points, when it has any
    u32 last_kill{};    // low 32 bits of frame_number at the last credited kill (chain window)
    u16 chain{};        // kills in the running chain
    u8 msg{};           // ExtraMessage
    u8 reserved{};
    // Snapshot carrier for the body (companions.actors[slot]): filled only while a snapshot is
    // written or read (src/gsp/state.cpp), zero in the running machine.
    CompanionActor body{};
    CompanionSlotConfig body_config{};   // its slot config, exactly (snapshot carrier with body)
};

// HUD message of a player 3/4 pickup or settled chain.
enum class ExtraMessage : u8 { None, RapidFire, ForceField, SpeedShoes, SmartBomb, ExtraLife, Cash, Prize, Key, Chain, Count };
inline constexpr u16 kXpRapidFrames = 540;   // about ten seconds, like a retail weapon held down
inline constexpr u16 kXpShieldFrames = 300;  // RINGTIME
inline constexpr u16 kXpShoeFrames = 300;    // SHOEON

struct ExtraKillMark {
    u16 obj{};          // 1 + object slot of an enemy a P3/P4 round hit
    u8 player{};        // 0 = P3, 1 = P4
    u8 pad{};
    u32 frame{};        // low 32 bits of frame_number at the hit
};

struct ExtraPlayerState {
    static constexpr int kMarks = 64;   // hits awaiting their award: a blast can strike dozens within 8 frames
    ExtraPlayer p[kExtraPlayers]{};
    ExtraKillMark marks[kMarks]{};
    u8 game{};          // a retail game is in progress (intro seen since attract)
    u8 next_mark{};
    u8 any_joined{};    // someone played P3/P4 since this game began (the run is not a 1-2P run)
    u8 bomb_by{};       // 1 + player whose smart bomb is going off (its victims are theirs)
    u32 bomb_frame{};   // low 32 bits of frame_number when it was taken
    u8 team_start{};    // frames left of the START pulse that buys P1/P2 back in
    u8 team_seat{};     // whose START it is: 0 P1, 1 P2
    u8 reserved[2]{};
    bool empty() const {
        if (game || any_joined) return false;
        for (const auto& x : p)
            if (x.joined || x.score || x.input || x.prev_input || x.notice || x.played || x.bonus_show || x.life_flash ||
                x.body.state || x.body_config.enabled) return false;
        for (const auto& k : marks) if (k.obj) return false;
        return true;
    }
    int joined_count() const { return int(p[0].joined != 0) + int(p[1].joined != 0); }
};
static_assert(std::is_trivially_copyable_v<ExtraPlayerState>);

// Machine side (called from the scanout hooks and the variant / kill-award owners).
void extra_players_apply_input(Machine& m, u32 p3, u32 p4);   // at the vblank with P1/P2's ports
void extra_players_tick(Machine& m);                         // once a frame, before companions_tick
void extra_players_render(Machine& m);                       // once a frame, after companions_render
// A P3/P4 round (companion slot) hit enemy object `obj`: the kill award that follows is theirs.
void extra_players_note_hit(Machine& m, int companion_slot, u32 obj);
// The kill award for enemy object a8 (BCD, already scaled): true when it belongs to P3/P4 and
// was paid to them, so the retail SCRADD2 must add nothing.
bool extra_players_take_award(Machine& m, u32 a8, u32 paid_bcd);
// Dispatcher tick (no retail process is mid-run): players 3/4 pick up the floor items they touch.
void extra_players_collect(Machine& m);
// SETUP_DIR (HULKS.ASM:880, grunts and hulks), before GETXY: A0 is the hunted player's position (Y:X).
// Retail deals each enemy one of P1/P2; players 3/4 take an equal share of the enemies.
void extra_players_seek(Machine& m);
// SBOMB victim: the bomb's kill belongs to the player 3/4 who took it.
void extra_players_bomb_victim(Machine& m, u32 obj);
// Retail SCRADD2 pays double only while STATUS holds both retail players. A team made with
// players 3/4 gets the same co-op pay: the factor the award owner must apply itself.
u32 extra_players_team_factor(const Machine& m, bool retail_player);
// Room start / room clear (enhanced_wave_start / enhanced_room_clear): players 3/4 in the room
// from its start earn the same no-death and fast-clear bonuses as P1/P2 (points, already scaled).
void extra_players_room_start(Machine& m);
void extra_players_room_clear(Machine& m, u32 nodeath_points, u32 fast_points);
// The human driving companion slot `slot` lost a life. Returns true while lives remain.
bool extra_players_lose_life(Machine& m, int companion_slot);
// Player 3 + index's PC left an online game: the fighter leaves play. False when not in it.
bool extra_players_drop(Machine& m, int index);
// Companion slot `slot` is driven by a human (P3/P4) this frame.
bool extra_player_slot_human(const Machine& m, int companion_slot);
// Humans in the game for balance: P1/P2 by retail STATUS plus joined P3/P4 (1-4).
int extra_players_humans(const Machine& m, u16 status);
// Native pixels from the visible frame's edge (P3 left, P4 right) that player 3/4's top-wall
// text covers this frame, 0 when none: host overlays beside the lives boxes keep clear of it.
int extra_players_hud_extent(const Machine& m, int extra_index);
// Credits shown for a START prompt, or -1 in free play.
int extra_players_credits(const Machine& m);

}  // namespace stv::gsp
