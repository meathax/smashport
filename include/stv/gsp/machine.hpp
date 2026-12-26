#pragma once
// Native Y-unit platform services for translated L8 code (PLAN D3/D5/D6).
// Memory map, DMA blitter, palette, CMOS, control latch, input ports, sound
// latch and the TMS34010 I/O registers are native C++. Timing follows the MAME
// 0.289 midyunit/tms34010/screen model in integer picoseconds so interrupt
// points and HCOUNT reads can be compared with reference recordings.
#include "stv/gsp/core.hpp"
#include "stv/gsp/object_lifecycle.hpp"
#include "stv/gsp/variant_state.hpp"
#include "stv/gsp/turrets.hpp"
#include "stv/gsp/companions.hpp"
#include "stv/gsp/extra_players.hpp"
#include "stv/gsp/difficulty.hpp"
#include <array>
#include <functional>
#include <memory>
#include <string>
#include <type_traits>
#include <vector>

namespace stv::gsp {

// Native enhancement data has its own virtual address range. It is never
// substituted for physical program-ROM reads (including the original ROM test).
// Keeping the sign bit preserves the original table-pointer N/Z behavior.
constexpr u32 ENHANCED_DATA_BASE = 0xFF000000u;
constexpr u32 ENHANCED_DATA_END = 0xFF800000u;
constexpr u32 enhanced_data_address(u32 original) { return original - 0x00800000u; }

constexpr u64 PS_PER_CYCLE = 200000;           // TMS34010: 40 MHz / 8
constexpr u64 PS_PER_PIXEL = 125000;           // screen clock 8 MHz
constexpr int SCREEN_W = 506, SCREEN_H = 289;  // MAME set_raw(8MHz, 506, 90, 500, 289, 20, 276)
constexpr int VIS_MINX = 90, VIS_MAXX = 499, VIS_MINY = 20, VIS_MAXY = 275;
constexpr u64 PS_PER_LINE = PS_PER_PIXEL * SCREEN_W;
constexpr u64 PS_PER_FRAME = PS_PER_LINE * SCREEN_H;
constexpr u64 PS_VBLANK_PERIOD = PS_PER_LINE * (SCREEN_H - (VIS_MAXY - VIS_MINY + 1));

enum IoReg { HESYNC, HEBLNK, HSBLNK, HTOTAL, VESYNC, VEBLNK, VSBLNK, VTOTAL, DPYCTL, DPYSTRT, DPYINT, CONTROL,
             HSTDATA, HSTADRL, HSTADRH, HSTCTLL, HSTCTLH, INTENB, INTPEND, CONVSP, CONVDP, PSIZE, PMASK,
             DPYTAP = 27, HCOUNT_R = 28, VCOUNT_R = 29, DPYADR = 30, REFCNT = 31 };
enum : u16 { INT_X1 = 0x0002, INT_X2 = 0x0004, INT_HI = 0x0200, INT_DI = 0x0400, INT_WV = 0x0800 };
enum { DMA_COMMAND, DMA_ROWBYTES, DMA_OFFSETLO, DMA_OFFSETHI, DMA_XSTART, DMA_YSTART, DMA_WIDTH, DMA_HEIGHT,
       DMA_PALETTE, DMA_COLOR };

struct Fault {
    std::string what;
    u32 addr{};
    u64 cycle{};
};

// Differential-mode hooks: recorded reference values replace native sources.
struct Replay {
    virtual ~Replay() = default;
    virtual bool hcount(u16& v) = 0;
    virtual bool input(u32 bitaddr, u16& v) = 0;
};

struct Machine {
    Machine() { rebuild_ram_watch(); }
    Cpu c;
    // memories
    std::vector<u16> ram = std::vector<u16>(0x20000 / 2);       // 0x01000000
    std::vector<u16> palette = std::vector<u16>(0x4000 / 2);    // 0x01800000
    std::vector<u32> pens = std::vector<u32>(0x1000);           // RGB888 of palette & 0x0fff
    std::vector<u16> cmos = std::vector<u16>(0x4000);           // 4 pages of 0x1000 words
    std::vector<u16> vram = std::vector<u16>(0x80000 / 2);      // local_videoram
    std::vector<u8> gfx;                                        // decoded 6bpp gfx, base 0x02000000
    std::vector<u16> prog;                                      // immutable imported ROM: 0xFF800000..
    std::vector<u16> enhanced_data;                             // native tables: 0xFF000000..0xFF7FFFFF
    std::vector<u8> snd_u4, snd_u19, snd_u20;                   // sound board ROMs (PLAN P6)
    // Identifies the contents of prog, enhanced_data, gfx and the sound ROMs.
    // Every replacement takes a new process-unique value; copies share it, so
    // a host fork can keep its own copy of this immutable data. Zero: unknown.
    // Not machine state: snapshots neither carry nor compare it.
    u64 static_revision{};
    void static_data_replaced();
    // Presentation only (not machine state): the retail spawn anchor of each
    // foreground object slot at INSOBJ, OXVAL/OYVAL plus its animation anchor,
    // in world pixels. Muzzle effects start from the real firing point.
    struct SpawnAnchor { s16 x{}, y{}; bool valid{}, raster_muzzle{}; };
    std::array<SpawnAnchor, 420> spawn_anchor{};
    // Follow the firing cel through its clipped DMA record and the actual display page.
    struct MuzzleMarker {
        u32 torso{}, texel{}; u64 frame{},cycle{}; bool flipped{}; VisibleMuzzle flash{};
        int page_x{}, page_y{-1};
    };
    std::vector<MuzzleMarker> muzzle_markers;
    std::vector<VisibleMuzzle> visible_muzzles;
    struct QueuedActor { u32 node{}; u64 cycle{}; };
    std::vector<QueuedActor> display_queue_torso;
    bool track_player_muzzle(u32 node);
    void object_inserted(u32 node);
    // Presentation only: objects made by HULKS.ADPCS1, the human death pieces that TANK.TSO_EXP2
    // also throws out of tank turrets and wall gunners. The enhanced picture shows those as machines.
    static constexpr u32 machine_gore_process=0xffe4b000u;
    std::array<u8, 420> machine_gore{};
    bool is_machine_gore(u32 node) const {
        const u32 at=node-object_pool_base;
        return at<object_slots*object_stride && at%object_stride==0 && machine_gore[at/object_stride];
    }
    std::vector<u16> frame = std::vector<u16>(512 * SCREEN_H);  // pen indices per displayed line (vram_w wide)
    // Video line width. reference_l8: 512 (the Y-unit VRAM). enhanced_l8_16_9: a wider
    // line so DMA can draw past column 511, and vis_extra more displayed columns (PLAN D7).
    // Presentation-only coverage follows DMA writes and beam scanout. The game
    // and snapshots continue to see the original VRAM words and pen indices.
    // Shifted into the high nibble of the presentation index at scanout.
    // Bit 0 is sprite ink. Bit 2 identifies world ink that a same-palette
    // HUD object must never claim. Bit 1 marks a shadow on the floor or
    // a force field on a sprite (the ring shares the contestant's palette).
    static constexpr u8 overlay_ink=1, world_ink=5;
    static constexpr u8 shield_ink=world_ink|2;
    static constexpr u8 gore_ink=world_ink|8; // a world sprite that is one of the arcade's own bodies coming apart
    static constexpr u8 front_wall_ink=8;     // room art, not a sprite: the wall and ledge between the player and the floor
    std::vector<u8> sprite_coverage, display_queue_coverage;
    std::vector<u16> presentation_frame;
    std::shared_ptr<const std::vector<u8>> retail_shadow_pixels;
    // Widescreen aimed shots: every rotated 24x24 bullet cel (992 directions), built once from the
    // retail art by the same arithmetic draw_aimed_sprite used per pixel. Shared by machine copies.
    std::shared_ptr<const std::vector<u8>> aimed_shot_pixels;
    void build_aimed_shot_pixels();
    // Indexed color and coverage before a blob pixel overwrote the display page.
    std::vector<u16> shadow_underlay, presentation_without_blobs;
    // Presentation only (uncapped smooth motion; never seen by the game):
    // vram_tag holds 1 + the object slot of the world sprite that last drew
    // each VRAM pixel (0 = background art), vram_back the page without those
    // sprites. Scanout copies both beside presentation_frame. The Y-unit has
    // one VRAM page drawn ahead of the beam (autoerase clears shown lines), so
    // motion follows draws, not pages: each object's first blit of a game
    // frame records where its image actually landed (the unclipped DMA start
    // plus the camera when its record was queued, i.e. world pixels; animation
    // anchors are included). The beam races the blitter, so scanout notes
    // which draw each object's pixels actually came from. When the picture is
    // complete, presentation_motion[1 + slot] is {dx, dy, frames, age}: the
    // object's step from its previous picture to the one just shown (pixels),
    // how many video frames each of its pictures lasts (2+ under slowdown,
    // when the game updates objects less often than the beam), and video
    // frames this picture had already been shown before. The display glides
    // from the previous picture to this one over `frames`.
    // The step is the mean velocity over up to 4 recent pictures times
    // `frames`: cels of different widths are re-centred by the game, so one
    // step can flicker by a pixel or two while the image stays put.
    // A zero step means not drawn, stale, a new occupant or a teleport.
    std::vector<u16> vram_tag, vram_back, presentation_tag, presentation_back;
    // Presentation-only per-pixel sprite depth (packed (OZPOS, world_foot_y), never serialized)
    // so turrets and companions Y-sort with players, enemies, and shots.
    static constexpr s32 kDepthBackground = (-2147483647 - 1);
    static constexpr s32 kDepthHud = 2147483647;
    static constexpr s32 kDepthFrontWall = kDepthHud - 2; // hides every body; beams and flashes still cross it
    static constexpr s32 pack_sprite_depth(int z, int world_y) noexcept {
        const int cz = z < -16383 ? -16383 : (z > 16383 ? 16383 : z);
        const int cy = world_y + 32768 < 0 ? 0 : (world_y + 32768 > 65535 ? 65535 : world_y + 32768);
        return (cz << 16) | cy;
    }
    std::vector<s32> display_queue_depth, vram_depth, presentation_depth;
    // Host presentation only: when set, the stock explosion disc is left out of
    // the presented picture (the floor beneath it is shown) because the host
    // draws its own explosion. VRAM, the machine frame and game state are unchanged.
    bool hide_stock_blasts = false;
    static constexpr u16 blast_tag_bit = 0x8000u; // set in vram_tag pixels drawn by a stock explosion image
    static constexpr bool is_stock_blast_image(u32 image) noexcept {
        // Retail L8 explosion image ranges (0x80 stride):
        // EXPb1..EXPb9 (BOOM2/3/4/MEDEXP), KBM1..KBM7 (BOOMN/BOOMN2),
        // CLD5..CLD11 + BC1/BC4 + MRM1..MRM4 (ZOOM4).
        return (image >= 0xfffbf1a0u && image <= 0xfffbf5a0u && (image - 0xfffbf1a0u) % 0x80u == 0) ||
               (image >= 0xfffbd2a0u && image <= 0xfffbd5a0u && (image - 0xfffbd2a0u) % 0x80u == 0) ||
               (image >= 0xfffc3ca0u && image <= 0xfffc42a0u && (image - 0xfffc3ca0u) % 0x80u == 0);
    }
    static constexpr bool is_stock_gore_image(u32 image) noexcept {
        // Retail L8 death images (0x80 stride): bodies torn apart, the pieces, limbs and splashes of
        // HULKS.ADDPCS2/ADPCS4, and the blood drops and rings of HULKS BLOOD/BLDOTS.
        return (image >= 0xfffd13d0u && image <= 0xfffd3050u && (image - 0xfffd13d0u) % 0x80u == 0) ||
               (image >= 0xfffa8d60u && image <= 0xfffa9860u && (image - 0xfffa8d60u) % 0x80u == 0);
    }
    std::vector<u8> display_queue_blast; // queued display record: 1 a stock explosion image, 2 a stock gore image
    // x/y: 16.16 world position (or the camera, in queued_positions);
    // cx/cy: the camera the record was queued against; draw_order: monotonic DMA order.
    struct SlotPosition { s32 x{}, y{}; u64 frame{}; bool valid{}; s16 cx{}, cy{}; u64 draw_order{}; s32 depth{kDepthBackground}; };
    static constexpr int motion_history = 6;
    std::vector<std::array<SlotPosition, motion_history>> drawn_history;   // per slot, [0] newest
    std::vector<u64> scanned_draw;      // queue frame of the draw scanned this picture (0 = none)
    std::vector<u64> shown_draw, shown_since;   // last picture's draw and when it first appeared
    // Per-slot sub-pixel continuous displayed position tracker (presentation only, never serialized).
    struct SlotDisplayState {
        double target_x{}, target_y{};
        double end_x{}, end_y{};
        float step_x{}, step_y{}, frames{1.f}, err_x{}, err_y{};
        u64 draw_frame{};
        bool valid{};
    };
    std::vector<SlotDisplayState> slot_display;
    u64 motion_draw_seq{};
    float motion_max_draw_order{1.f};
    // The camera the picture just scanned was drawn against (preferring the
    // scanned VRAM page's own background-tile pass over sprite fallback so
    // camera latency never switches when moving sprites appear or disappear).
    struct PictureCamera { int x{}, y{}; u64 frame{}; bool valid{}; } presentation_camera;
    // Camera of the background-tile pass last blitted to each VRAM page (0: rows 0..255, 1: rows 256..511).
    std::array<PictureCamera, 2> vram_page_camera{};
    PictureCamera scanned_page_camera{};
    int scanned_vram_page{-1};
    // Camera at each DCLIPL pass (newest first): the picture camera when no
    // background-tile pass or gliding sprite was shown.
    std::array<PictureCamera, 8> queue_cameras{};
    // The camera (WORLDTLX/Y) and frame when DCLIPL queued each display
    // record: the record's screen position was built against that camera.
    std::vector<SlotPosition> queued_positions;
    int dma_start_x{}, dma_start_y{};   // unclipped DMA XSTART/YSTART of the blit in flight
    // Heap-held (allocated with sprite coverage): machines are often copied on the stack.
    // Entries: 0 = background, 1..object_slots = retail objects,
    // static_foreground_tag = stationary custom overlays (vanish FX/beams),
    // then companions, companion lobs and one stationary tag per turret.
    static constexpr u16 static_foreground_tag = u16(object_slots + 1);
    static constexpr u16 companion_tag_base = u16(object_slots + 2);
    static constexpr u16 companion_lob_tag_base = u16(companion_tag_base + kCompanionSlots);
    static constexpr u16 turret_tag_base = u16(companion_lob_tag_base + CompanionState::kMaxLobs);
    static constexpr std::size_t motion_tag_count = std::size_t(turret_tag_base) + TurretState::kMaxTurrets;
    std::vector<std::array<float, 4>> presentation_motion;       // {step_x, step_y, frames, age}
    // w is the positive sprite depth for moving actors, negated for stationary turret occluders.
    std::vector<std::array<float, 4>> presentation_motion_ext;   // {err_x, err_y, draw_order, depth}
    std::vector<s32> presentation_motion_depth;                  // packed sprite depth per tag (0..object_slots)
    // Presentation-only sub-pixel history for AI companions and their arcing lobs (never serialized).
    struct CompanionMotionHist {
        double disp_x{}, disp_y{};
        s32 prev_x_q8{}, prev_y_q8{};
        u64 last_frame{};
        bool valid{};
    };
    std::array<CompanionMotionHist, kCompanionSlots> companion_motion_hist{};
    std::array<CompanionMotionHist, CompanionState::kMaxLobs> companion_lob_motion_hist{};
    u16 dma_object_tag{};
    s32 dma_object_depth{kDepthBackground};
    void motion_scan_finished();
    void clear_motion_layer();
    void enable_sprite_coverage();
    u32 vram_w{512};
    u32 vis_extra{0};
    u32 frame_vis_extra{0};   // scene width latched at the first visible scanline
    void set_wide(u32 line_width, u32 extra_columns);
    std::size_t vidx(std::size_t linear) const { return vram_w == 512 ? linear : (linear >> 9) * vram_w + (linear & 511); }
    // Enhanced host input and immutable launch bearings by retail process pool slot.
    void analog_walk_facing();
    void analog_velocity();
    // UPDATE_PLYRXY TSTDN: no vertical walk while still in a side doorway.
    void side_doorway_lock();
    bool in_side_doorway(u32 proc, u32 x);
    // MUTOID.GETY: redirect an action that would press the tank into a wall.
    void mutoid_wall_action();
    std::array<u16,2> move_inputs{};
    std::array<u16,2> aim_inputs{};
    std::array<u16,240> shot_aim{};
    std::array<u32,240> shot_muzzles{}; // 1 selects the independent helper emitter; preserves the enhanced snapshot layout
    void latch_shot_aim();
    void bind_shot_compass();
    void queue_aimed_sprite();
    // Per-death mirror of the player death animation and body: 0 alive, 1 retail
    // facing, 2 mirrored. Saved because draw commands enter hashed RAM.
    std::array<u8,2> death_mirror{};
    void mirror_player_death(u32 obj);
    static constexpr u32 aim_graphics_base = 0x02000000; // byte offset in virtual DMA graphics
    void draw_aimed_sprite(u32 offset, int width, int height, int x, int y, int stride, u16 palette);
    void aim_launch(bool direct);
    void aim_grenade_step(bool vertical);
    // devices
    std::array<u16, 32> io{};
    std::array<u16, 16> dma{};
    u32 cmos_page{};
    bool videobank_select{};
    bool autoerase_enable{};
    std::array<u16, 6> ports{0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff};
    u32 convsp{}, convdp{}, pixelshift{};
    int gfxcycles{};           // remaining cycles of an interrupted FILL/PIXBLT (ST P flag)
    // screen/timers (picoseconds)
    u64 vblank_start_ps{};
    u64 scan_next_ps{};
    int scan_param{};
    u64 dma_done_ps{~0ull};
    u64 vblank_next_ps{};
    u64 vblank_end_ps{~0ull};
    u64 next_event_cycle{};
    // The earliest of the four scheduler timers. Two-level std::min rather than std::min({...}):
    // MSVC's STL sends the initializer-list form to an out-of-line vectorized min-element routine,
    // a measurable cost at every scheduling boundary; the value is the same.
    u64 next_timer_ps() const noexcept {
        const u64 a = scan_next_ps < dma_done_ps ? scan_next_ps : dma_done_ps;
        const u64 b = vblank_next_ps < vblank_end_ps ? vblank_next_ps : vblank_end_ps;
        return a < b ? a : b;
    }
    u64 frame_number{};        // MAME screen frame_number(): increments at vblank end
    bool stop{};               // set by fatal faults
    bool enhanced{};           // enhanced_l8_16_9 profile: patch points take their enhanced values (PLAN D7)
    // Cached RAM-derived scene flags (refreshed on GAMSTATE/BAKMODS/reset/load_state/update_crowd).
    static constexpr u8 kSceneLive = 1u;
    static constexpr u8 kSceneCombat = 2u;
    static constexpr u8 kSceneEnhanced = 4u;
    static constexpr u8 kSceneEnhancedCombat = 8u;
    static constexpr u8 kSceneCrowd = 16u;
    u8 scene_flags{};
    void refresh_scene_cache();
    bool bonus_skip_enabled{}; // Widescreen-only player-initiated skip of end-of-circuit bonus results (off in Classic / reference_l8)
    // diagnostics / recording hooks
    std::vector<Fault> faults;
    u64 big_field_quirks{};
    Replay* replay{};
    std::function<void(u32, u16)> on_dma_write, on_sound_write, on_input_read;
    std::function<void()> on_boundary;   // called once at the next instruction boundary, then cleared
    std::function<void(u64)> on_timer_fired;   // a main-side timer (scanline, vblank, DMA) fired; its time in ps
    std::function<void(u64)> on_timer_armed;   // the DMA completion timer was armed for this time (ps)
    std::function<void(u64)> on_sync;          // a synchronize() at this time (ps) from main CPU context
    u64 run_until_cycle{~0ull};          // l8_run stops at the first instruction boundary at or after this
    std::function<void(u16)> on_hcount_read;
    std::function<void(ObjectEvent,u32,u32)> on_object; // subject and optional contact partner
    std::function<void()> on_vblank;       // MAME Lua frame_done point (vblank begin)
    // Weapon/power-up variants (include/stv/gsp/variants.hpp). Host sets the
    // mode from the options menu; 0 (Off) leaves retail pickups untouched and is
    // forced when !enhanced. on_variant_pickup is presentation only (pickup
    // notification): player 0/1, Variant id. It must not alter machine state.
    std::uint8_t variant_mode{};
    // Widescreen timing latch enters at 44 enemies and exits below 28. Saved across rollback.
    bool crowd{};
    void update_crowd();
    // Development/test only (never persisted, never set by the player build): every rolled
    // weapon pickup becomes this variant's pickup type and carries this variant (0 = off).
    std::uint16_t force_variant{};
    std::function<void(int, std::uint16_t)> on_variant_pickup;   // Variant id or kBasePickupToast + BasePickup
    // Gameplay owner (src/gsp/variants.cpp). Machine state, serialized by
    // save_state when variants are on or the state is not empty.
    VariantState variants;
    // Widescreen-only deployable animated turrets (25 types, src/gsp/turrets.cpp).
    // Serialized as optional trailer "TUR1" when non-empty.
    TurretState turrets;
    // Widescreen-only local AI Companions (up to 4 smart squadmates, src/gsp/companions.cpp).
    // Serialized as optional trailer "CMP1" when non-empty. Strictly excluded online/Classic.
    CompanionState companions;
    // Widescreen-only human players 3 and 4 (src/gsp/extra_players.cpp): controls, credits,
    // lives and score of the fighters on body slots 4-5. Trailer "XPL1" when non-empty.
    ExtraPlayerState xplayers;
    // Development trials only (tools/lockstep/balance_trial.cpp): players 3/4 joined as usual but
    // steered by the AI companion logic, to measure team balance. Never set by the player; not saved.
    bool xplayers_autopilot{};
    // Widescreen difficulty (include/stv/gsp/difficulty.hpp): 0 NORMAL, 1 HARD, 2 INSANE. Set by the
    // player's game setup, a room's host or a replay proof; never read by Classic 4:3.
    u8 difficulty{0};
    // Widescreen scoring owner (src/gsp/enhanced.cpp): continues taken this
    // game, kill chains and the current room's clear-bonus baseline. Machine
    // state, saved byte-for-byte as an optional trailer only when not empty.
    struct EnhancedScore {
        std::array<std::uint8_t, 2> continues{};
        std::array<std::uint16_t, 2> chain{};      // kills in the current chain
        std::array<std::uint8_t, 2> room_lives{};  // PLIVES + 1 at wave start; 0 = not in the room
        std::uint32_t room_budget{};               // ordinary enemies released this room
        // Bits 0-3 eligible rooms seen this floor, 6 money room active,
        // 7 money room already triggered this floor, 8-15 floor marker
        // (season*3 + circuit + 1), 16-19 season (0 = first run),
        // 20 encore start pending, 21-25 last eligible wave of this floor
        // (0 = none), 26-29 money-room target rank (0 = unrolled, 2-10).
        std::uint32_t meta{};
        std::uint64_t room_start{};                // frame_number at wave start; 0 = no open room
        std::array<std::uint64_t, 2> last_kill{};  // frame_number of the last chained kill
        bool empty() const {
            return !continues[0] && !continues[1] && !chain[0] && !chain[1] && !room_lives[0] && !room_lives[1] &&
                   !room_budget && !meta && !room_start && !last_kill[0] && !last_kill[1];
        }
    };
    static_assert(sizeof(EnhancedScore) == 40 && std::is_trivially_copyable_v<EnhancedScore>);
    EnhancedScore skill;
    // Widescreen combat wave director (src/gsp/enhanced.cpp): tracks combat
    // Spinning Razor (CHASER) spawns and mega-swarm surges per room.
    // Serialized as optional trailer "CWV1" only when non-empty.
    struct CombatWaveState {
        std::uint8_t chasers_spawned{};
        std::uint8_t chasers_budget{};
        std::uint8_t chasers_max_active{};
        std::uint8_t swarm_bonus_done{};
        std::uint16_t chaser_cd{};
        std::uint16_t chaser_interval{};
        std::uint32_t swarm_rng{};
        bool empty() const {
            return !chasers_spawned && !chasers_budget && !chasers_max_active &&
                   !swarm_bonus_done && !chaser_cd && !chaser_interval && !swarm_rng;
        }
    };
    static_assert(sizeof(CombatWaveState) == 12 && std::is_trivially_copyable_v<CombatWaveState>);
    CombatWaveState combat_wave;
    // Presentation report of the scoring owner for the host show (never saved,
    // never read by the game): the last paid chain and room-clear breakdown.
    struct EnhancedReport {
        std::array<std::uint64_t, 2> chain_frame{};
        std::array<std::uint16_t, 2> chain_kills{};
        std::array<std::uint32_t, 2> chain_bonus{}, nodeath{}, fast{}, chain_room{};
        std::uint64_t clear_frame{}, season_frame{};
    };
    EnhancedReport score_report;
    // P3/P4 shots and pickups need the same dispatch hooks. With the classic
    // arsenal, variant_roll still returns None. Keep ticking outstanding shots
    // after the last extra life is lost, until this game ends.
    bool variants_active() const { return enhanced && (variant_mode || xplayers.any_joined); }
    // Retail hook point (tools/gsp2cpp/emit.py). Returns 0 to continue with the
    // retail instruction, otherwise the PC to continue from.
    u32 variant_hook(u32 pc);
    void variant_object_inserted(u32 node);
    bool variant_state_empty() const;
    u32 variant_spawn(u32 prev, u16 pid, u32 wake, u32 a8, u32 a9, u32 a10, u32 a11);
    // DMA recolour of variant-owned objects: 0, or 0xRRGGBB (bit 24 = icon flash).
    u32 variant_draw_tint(u32 node) const;
    u16 variant_pen(u16 vram_word, u32 tint);
    // 16:9: retail enemy sprites are cut at the floor's side edges (page x), so a crowd queuing in a
    // side gate comes out from behind the wall instead of standing on the wall art. The edges are
    // taken once a frame from the first whole world sprite drawn (Machine::enemy_floor_dma).
    int enemy_floor_x0{}, enemy_floor_x1{};
    // The rear (top) gate's open gap between its two retracting leaves and the leaves' top, in world
    // coordinates, and the world -> page x offset; an enemy whose feet are still in that doorway is cut to it.
    int enemy_gate_x0{}, enemy_gate_x1{}, enemy_gate_top{}, enemy_floor_top{}, enemy_cal{};
    bool enemy_gate{};
    // Side gates (WAVES KEEP_LFT_GATE/KEEP_RGT_GATE leaf objects): the leaf's floor-side edge in page x and
    // its world y span. An enemy inside that span is cut at the leaf, so it walks out through the doorway.
    int enemy_side_x[2]{}, enemy_side_y0[2]{}, enemy_side_y1[2]{};
    bool enemy_side[2]{}, enemy_side_open[2]{};
    int enemy_side_out[2]{};
    u64 enemy_floor_frame{~0ull};
    void enemy_floor_dma(u32 node, u16 command, int xpos, int width, int height);
    u32 dma_tint{};             // transient: tint of the DMA record being drawn
    // Contestant character art (host characters.hpp), presentation only: a full copy of
    // gfx carrying player p's character frames, read by every DMA blit drawn in that
    // player's palette bank (pen & 0xfc0). Null/-1 = retail art. Never serialized.
    std::array<std::shared_ptr<const std::vector<u8>>, 2> player_gfx{};
    std::array<int, 2> player_gfx_bank{-1, -1};
    // AI companion skin graphics (presentation cache, never serialized; companion_pal_bank).
    std::array<std::shared_ptr<const std::vector<u8>>, kCompanionSlots> companion_gfx{};   // slots 4/5: players 3/4
    // Variant pickup emblem (variant_emblems.hpp) for the DMA record being drawn: rows, or null.
    // Pens are resolved from the record's own palette bank; the frame keeps its retail pens. Only
    // effects scale with variant_grade(): 1 slow glint; 2 adds stripe pulse and sparks; 3 (very rare)
    // adds gold pulse, chaser lights, corner twinkle and a spark shower. Flipped icons mirror the emblem.
    // Returns 0 (not a variant icon), 1 (variant icon without an emblem draw) or 2 (emblem armed).
    int variant_emblem_begin(u32 node, u16 command, int width, int height, int dx, u32 off, s32 rowbytes, u16 pal);
    const char* const* dma_emblem{};
    // Last drawn 19x19 pickup icon per foreground object slot (VRAM words, 0 = transparent) and the
    // icon of the pickup being collected, for the notification card. Presentation only.
    int variant_icon_slot(u32 node);
    bool pickup_icon_for_slot(int k);
    std::vector<u16> icon_capture;
    std::vector<u8> icon_capture_ok;
    int dma_capture_slot{-1};
    std::array<u32, 19 * 19> pickup_icon{};   // 0xFFRRGGBB opaque, 0 transparent
    // Missed-pickup vanish (presentation only, never serialized; frame-count driven so replays draw
    // the same): when the retail icon process deletes an uncollected icon (SEND_ICON HH / prize HHZ
    // DELOBJ) its last floor image switches off like a TV set, pops and bursts into sparks, drawn
    // over the displayed lines at the icon's display-page position.
    struct VanishFx {
        int page_x{}, page_y{}; u64 start{}; u8 grade{};
        u16 white{}, gold{}, hot{}, red{};
        std::array<u16, 19 * 19> pen{};   // 0x8000 | frame pen, 0 = transparent
    };
    struct VanishPixel { s16 x, y; u16 pen; };
    static constexpr u32 kVanishFrames = 40;
    std::vector<VanishFx> vanish_fx;
    std::vector<VanishPixel> vanish_now;   // this frame's pixels, display-page coordinates
    std::array<u64, 8> vanish_row_mask{};  // 512-bit row presence mask for vanish_now
    std::vector<int> icon_page_x, icon_page_y;   // last drawn page position per icon slot
    void variant_icon_vanished(u32 node);
    void vanish_build_frame();
    // Test entry: pixels the vanish effects draw this frame (rebuilt from frame_number).
    const std::vector<VanishPixel>& test_vanish_frame() { vanish_build_frame(); return vanish_now; }
    bool pickup_icon_valid{};
    // Test entry to the DMA blitter with a crafted record (tests/test_variants.cpp emblem checks).
    void test_dma_draw(u16 command, int width, int height, int xpos, int ypos, s32 rowbytes, u32 offset, u16 pal, u16 color) {
        dma_draw(command, width, height, xpos, ypos, rowbytes, offset, pal, color);
    }
    u16 dma_emblem_back{};
    std::array<u16, 32> dma_emblem_pen{};
    int dma_emblem_grade{};   // variant_grade() of the armed emblem, 0 = none
    std::array<u16, 64> dma_glow_bright{};   // pen -> nearest brighter pen of the same bank
    std::array<bool, 64> dma_glow_red{};   // pen is a stripe red (any pen of that colour)
    u16 dma_glow_hot{}, dma_glow_gold{}, dma_glow_peach{}, dma_glow_white{}, dma_glow_tint{};   // tint: the variant's own colour
    u64 emblem_cache_epoch{};
    u16 emblem_cache_pal{};
    bool emblem_cache_glow{};
    u32 emblem_cache_tint{};
    u64 palette_epoch{1};       // bumps on palette writes; invalidates the pen cache
    struct PenCacheEntry { u64 epoch{}; u32 key{}, tint{}; u16 value{}; };
    std::vector<PenCacheEntry> variant_pen_cache;
    // SOUNDS.ASM SNDLD observation (0 passed SOUNDSUP with A0 = table, 1 accepted,
    // 2 exit). Host presentation only: the extended sound channels.
    std::function<void(int)> on_sound_probe;

    u64 now_ps() const { return c.cyc * PS_PER_CYCLE; }
    // Work RAM and program ROM reads are the translated code's hot path and
    // have no side effects: decode them inline, everything else out of line.
    STV_FORCEINLINE u16 rw(u32 bitaddr) {
        if (bitaddr - 0x01000000u < 0x00100000u) return ram[(bitaddr - 0x01000000u) >> 4];
        if (bitaddr >= 0xFF800000u) return prog[(bitaddr - 0xFF800000u) >> 4];
        return rw_slow(bitaddr);
    }
    // Word-aligned 32-bit read fast path (same word order as rw(a) | (rw(a+16) << 16)).
    STV_FORCEINLINE u32 rd32(u32 bitaddr) {
        if constexpr (std::endian::native == std::endian::little) {
            const u32 ro = bitaddr - 0x01000000u;
            if (ro < 0x000ffff0u) {
                u32 v;
                std::memcpy(&v, &ram[ro >> 4], sizeof v);
                return v;
            }
            const u32 po = bitaddr - 0xFF800000u;
            if (po < 0x007ffff0u) {
                u32 v;
                std::memcpy(&v, &prog[po >> 4], sizeof v);
                return v;
            }
        }
        return u32(rw(bitaddr)) | (u32(rw(bitaddr + 16u)) << 16);
    }
    u16 rw_slow(u32 bitaddr);
    // Host-owned, never saved: render_line keeps every side effect (muzzle
    // markers, autoerase) but skips writing displayed pixels. Only for frames
    // that are never shown (the unseen power-on boot).
    bool skip_pixels = false;
    // Host-owned, never saved: render_line keeps every side effect (muzzle
    // markers, autoerase, motion history) but skips the presentation rows
    // (presentation_frame / without_blobs / tag / back). Used for a live tick
    // whose picture is replaced by the run-ahead prediction, which renders the
    // displayed rows itself. `frame` is still written, so snapshots and the
    // software fallback stay identical.
    bool skip_presentation_pixels = false;
    // Host-owned, never saved: on intermediate run-ahead frames whose `frame`
    // rows are never shown or snapshotted, skip writing `frame` as well while
    // keeping motion-history scanout intact.
    bool skip_frame_pixels = false;
    // 8 KB watch bitset covering all 65,536 words of 0x01000000..0x010fffff.
    // Bits are set for scene-cache words (GAMSTATE, BAKMODS lo/hi), object OID words,
    // and display-queue head words so normal RAM writes bypass modulo checks.
    static constexpr u32 kDisplayQueueBase = 0x01033160u;  // DCLIPL display queue start (static_assert in machine.cpp)
    static constexpr u32 kObservedRamEnd = 0x01074b60u;   // display queue end (static_assert in machine.cpp)
    std::array<u64, 1024> ram_watch{};
    void rebuild_ram_watch() {
        ram_watch.fill(0);
        auto watch = [&](u32 addr) {
            const u32 w = (addr - 0x01000000u) >> 4;
            ram_watch[w >> 6] |= 1ull << (w & 63u);
        };
        watch(0x010865a0u); // L8_GAME_STATE
        watch(0x010dd4e0u); // L8_BACKGROUND_MODULES lo
        watch(0x010dd4f0u); // L8_BACKGROUND_MODULES hi
        for (u32 k = 0; k < object_slots; ++k)
            watch(object_pool_base + k * object_stride + 0x150u);
        for (u32 k = 0; k < 4u * object_slots; ++k)
            watch(kDisplayQueueBase + k * 0xa0u);
    }
    STV_FORCEINLINE void ww(u32 bitaddr, u16 v) {
        const u32 ro = bitaddr - 0x01000000u;
        if (ro < 0x00100000u) {
            const u32 w = ro >> 4;
            if (!((ram_watch[w >> 6] >> (w & 63u)) & 1ull)) {
                ram[w] = v;
                return;
            }
        }
        ww_slow(bitaddr, v);
    }
    // Word-aligned 32-bit write fast path (preserves every RAM observer on both words).
    STV_FORCEINLINE void wr32(u32 bitaddr, u32 v) {
        if constexpr (std::endian::native == std::endian::little) {
            static_assert(object_stride > 0x150u);
            const u32 ro = bitaddr - 0x01000000u;
            if (ro < 0x000ffff0u) {
                const u32 w = ro >> 4;
                const u32 w1 = w + 1u;
                if (!(((ram_watch[w >> 6] >> (w & 63u)) | (ram_watch[w1 >> 6] >> (w1 & 63u))) & 1ull)) {
                    std::memcpy(&ram[w], &v, sizeof v);
                    return;
                }
            }
        }
        ww(bitaddr, u16(v));
        ww(bitaddr + 16u, u16(v >> 16));
    }
    void ww_slow(u32 bitaddr, u16 v);
    void note_big_field_quirk(u32 a, int size);
    void fault(const char* what, u32 addr);

    bool load_roms(const std::string& zip_path, std::string& error);
    // snapshot at an instruction boundary (src/gsp/state.cpp); pc is the next instruction
    void save_state(std::vector<u8>& out, u32 pc, bool with_prog = true) const;
    bool load_state(const std::vector<u8>& in, u32& pc);
    void reset();
    u32 reset_vector() const;
    // Fire all timer events due at the current cycle count, then apply MAME's
    // slice-start interrupt check; returns the PC to continue with.
    u32 boundary(u32 next);
    u32 check_interrupt(u32 next);   // MAME check_interrupt(); returns vector or 'next'
    void force_boundary() { next_event_cycle = 0; check_requested = true; }
    // Machine-scheduler mode (stv::game::CoScheduler): timers are fired only at
    // timeslice ends through fire_timers_through(), and interrupts are checked at
    // l8_run entry (execute_run) or when an I/O write requests it, as in MAME.
    bool external_timers{};
    bool check_requested{};
    void recompute_next_event();
    void fire_timers_through(u64 ps);   // fire every main-side timer expiring at or before ps

private:
    void fire_timer(u64 t);
    u16 io_read(u32 idx);
    void io_write(u32 idx, u16 v);
    void dma_write(u32 idx, u16 v);
    void dma_draw(u16 command, int width, int height, int xpos, int ypos, s32 rowbytes, u32 offset, u16 pal, u16 color);
    void scanline_callback(int vcount);
    void render_line(int scanline);
    void autoerase_line(int scanline);
    int vpos_at(u64 ps) const;
    int hpos_at(u64 ps) const;
    u64 time_until_pos(u64 now, int vpos, int hpos) const;
};

// enhanced_l8_16_9 data patch layer (src/gsp/enhanced.cpp): widen every arena by `widen` columns.
// A false result is an import/configuration failure; callers must not reset/run it.
[[nodiscard]] bool apply_enhanced(Machine& m, int widen);

// Delayed callbacks retain numeric process/object addresses. Require current
// actor ownership before applying their enhanced-profile writes.
bool enhanced_tank_reaction_parent(const Machine& m);
bool enhanced_mutoid_lineup_parent(const Machine& m);

// Widescreen KILL_PLYR contact re-test (A8 player, A0 killer); kind 0 is
// SHORT_PLYR, 1 is SHORT2. True means the hit stands.
bool enhanced_contact_hit(Machine& m, int kind);

// Widescreen continue penalty on the player's 8-digit BCD PSCORE
// (player_data + 0x40), clamped at zero. The nth continue of a game costs
// 15% / 25% / 35% (third and later) of the current score, rounded down to
// 10,000, between ENHANCED_CONTINUE_PENALTY_BCD and 1,500,000 (one extra-life
// interval). A join arriving with
// score 0 (a fresh game) resets the count and pays nothing. PNEXTREP is not
// touched, so the deduction can never re-award an extra life.
constexpr u32 ENHANCED_CONTINUE_PENALTY_BCD = 0x00100000u; // 100,000 points minimum
u32 bcd_sub_clamped(u32 score, u32 amount);
u32 bcd_to_u32(u32 bcd);
u32 u32_to_bcd(u32 value);   // value < 100,000,000
u32 enhanced_continue_penalty_amount(u32 score_bcd, unsigned nth, u8 difficulty = 0);   // BCD
void enhanced_continue_penalty(Machine& m, u32 player_data);

// Widescreen kill points: ordinary (non-boss) arenas hold about 2.5x the
// retail enemies, so each SCRADD2 kill award (A1 BCD, A2 player data) pays
// two fifths (solo) or one third (co-op, STATUS 3, with 1.3x waves and the
// retail two-player doubling) of its value, rounded down, while no boss is active.
// Every kill also extends the player's chain. Prizes, keys, the circuit prize
// tally and extra-life thresholds remain retail.
u32 bcd_half(u32 bcd);
u32 bcd_add_clamped(u32 a, u32 b);
bool enhanced_kill_points_halved(Machine& m);
u32 enhanced_kill_award(Machine& m, u32 amount_bcd, u32 player_data, u32 enemy_object = 0);
// Chain bonus for a finished chain of `kills` (each kill within 90 frames of
// the previous one): 100 x (kills - 9) from ten kills, at most 5,000. BCD.
u32 enhanced_chain_bonus(unsigned kills);
// A skill bonus in points at the difficulty's and team's share (P1/P2's chains and players 3/4's).
u32 enhanced_skill_bonus(Machine& m, u32 points);
// ROBO GOTIT after the wave copy (ROBO.ASM:1250): co-op scales the ordinary
// grunt/robot/orb release counts by 1.3 (robots at most 1023) and the room
// baseline (start frame, lives, ordinary budget) is recorded.
void enhanced_wave_start(Machine& m);
// ENDWAVE DRW_ARW (ENDWAVE.ASM:127), once per cleared room: each player still
// in the room earns, times the circuit number, 5,000 for no lost life and
// 10,000 for clearing within 3/4 of par (5,000 within par), par being
// 30 s + 0.2 s per ordinary enemy; open chains are paid.
void enhanced_room_clear(Machine& m);
// Season 2+ (encore): WAVES circuit advance after INC CIRCUIT (CMPI 3,A0 at
// FFE7E910). Widescreen loops back to circuit 1 with score and lives kept
// instead of the congratulations/game-over path; each season adds 20% to the
// ordinary waves and stiffens boss armour. Call with A0 == 3.
void enhanced_encore(Machine& m);
unsigned enhanced_season(const Machine& m);
// SHOTS.ASM KOFFC/KOFFC2/KOFF: skip the reward flight to the TV monitor; returns the retail continuation or 0.
u32 enhanced_skip_reward_flight(Machine& m, u32 pc);
// WAVES.ASM CTP (L8 FFE7DFC0): skip the end-of-circuit bonus tally when an active player presses START.
// Gated by m.bonus_skip_enabled (false in reference_l8). Returns retail continuation PC (ONESND) or 0.
u32 enhanced_bonus_results_skip(Machine& m);
// WAVES.ASM BTOF entry: free plain transferred room tiles (OBJLST) that have scrolled off screen.
void enhanced_release_offscreen_tiles(Machine& m);
bool enhanced_money_room(const Machine& m);   // DOUBLE MONEY room: kill awards x2

// Widescreen mega-swarm escalation (HULKS/ROBOTS/SNAKE GANG RANGRAND hooks).
void enhanced_swarm_boost(Machine& m, unsigned kind);
// Widescreen Ruleset 19 enemy speed (DO_DIFF), active-snake pool guard (SPWN_SNK),
// and folded Robot CIRCL/CIRCL2 wobble (2 -> 1 proc/robot).
void enhanced_enemy_speed(Machine& m);
void enhanced_tank_shot_velocity(Machine& m);   // CBALL: no shot-cancelling tank velocity
bool enhanced_snake_spawn_blocked(Machine& m);
void enhanced_robot_fold_circl(Machine& m, unsigned period);
void enhanced_robot_wobble_tick(Machine& m);
// Widescreen killable combat Spinning Razor (CHASER.ASM) hooks & helpers.
void enhanced_chaser_rlse_tick(Machine& m);
void enhanced_chaser_door_override(Machine& m);
void enhanced_chaser_init_hp(Machine& m);
u32 enhanced_chaser_hit(Machine& m);
void enhanced_chaser_tick(Machine& m);
void enhanced_chaser_tune_vel(Machine& m);
bool enhanced_chaser_skip_again(Machine& m);
bool enhanced_chaser_blocks_clear(Machine& m);
bool enhanced_chaser_damage_obj(Machine& m, u32 obj, int dmg, unsigned player);
void enhanced_chaser_smart_bomb(Machine& m, unsigned player);

} // namespace stv::gsp
