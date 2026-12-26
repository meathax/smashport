// Native Y-unit platform services (PLAN D5). Behaviour mirrors MAME 0.289
// midyunit_v.cpp / midyunit_m.cpp / tms34010.cpp / screen.cpp for lockstep;
// divergences from MAME are marked "MAME:" where MAME's own behaviour is kept.
#include "stv/gsp/machine.hpp"
#include "stv/gsp/stock_pictures.hpp"
#include "stv/gsp/variant_emblems.hpp"
#include <cstdlib>
#include "sprite_shadows.hpp"
#include "stv/gsp/ops.hpp"
#include "stv/gsp/scene.hpp"
#include "stv/zip.hpp"
#include "stv/gsp/rom_import.hpp"
#include <atomic>
#include <memory>
#include <cwctype>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#if defined(__SSE2__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)
#define STV_HAS_SSE2 1
#include <emmintrin.h>
#else
#define STV_HAS_SSE2 0
#endif

namespace stv::gsp {

namespace {
constexpr u32 PROG_BASE = 0xFF800000u;

u32 pen_rgb(u16 w) {
    auto p5 = [](u32 v) { v &= 31; return (v << 3) | (v >> 2); };
    return (p5(w >> 10) << 16) | (p5(w >> 5) << 8) | p5(w);
}
} // namespace

void Machine::fault(const char* what, u32 addr) {
    if (faults.size() < 256 || std::strncmp(what, "untranslated", 12) == 0 || std::strncmp(what, "no translated", 13) == 0)
        faults.push_back({what, addr, c.cyc});
    if (std::strncmp(what, "untranslated", 12) == 0 || std::strncmp(what, "no translated", 13) == 0 ||
        std::strncmp(what, "entry is not", 12) == 0)
        stop = true;
}

void Machine::note_big_field_quirk(u32 a, int) {
    ++big_field_quirks;
    fault("MAME WFIELDMAC_BIG high-part write reproduced", a);
}

// ---------------------------------------------------------------- ROM import
namespace {
constexpr struct { const char* name; u32 size, crc; } expect[] = {
        {"la8_smash_tv_game_rom_u105.u105", 0x20000, 0x48cd793f}, {"la8_smash_tv_game_rom_u89.u89", 0x20000, 0x8e7fe463},
        {"la1_smash_tv_game_rom_u111.u111", 0x20000, 0x72f0ba84}, {"la1_smash_tv_game_rom_u112.u112", 0x20000, 0x436f0283},
        {"la1_smash_tv_game_rom_u113.u113", 0x20000, 0x4a4b8110}, {"la1_smash_tv_game_rom_u95.u95", 0x20000, 0xe864a44b},
        {"la1_smash_tv_game_rom_u96.u96", 0x20000, 0x15555ea7}, {"la1_smash_tv_game_rom_u97.u97", 0x20000, 0xccac9d9e},
        {"la1_smash_tv_game_rom_u106.u106", 0x20000, 0x5c718361}, {"la1_smash_tv_game_rom_u107.u107", 0x20000, 0x0fba1e36},
        {"la1_smash_tv_game_rom_u108.u108", 0x20000, 0xcb0a092f}, {"sl2_smash_tv_sound_rom_u4.u4", 0x10000, 0x29d3f6c8},
        {"sl2_smash_tv_sound_rom_u19.u19", 0x10000, 0xac5a402a}, {"sl2_smash_tv_sound_rom_u20.u20", 0x10000, 0x875c66d9}};

using Chips = std::array<std::vector<u8>, std::size(expect)>;
bool complete(const Chips& chips) {
    return std::all_of(chips.begin(), chips.end(), [](const auto& chip) { return !chip.empty(); });
}

bool collect(const std::filesystem::path& path, Chips& chips, std::string& error, bool* clone = nullptr) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    const auto length = in.tellg();
    if (length < 0 || length > std::streamoff(max_archive_size)) {
        error = "Cannot read this ROM ZIP or it exceeds the size limit.";
        return false;
    }
    std::vector<u8> bytes(static_cast<size_t>(length));
    in.seekg(0);
    if (!in.read(reinterpret_cast<char*>(bytes.data()), length)) { error = "Cannot read ZIP."; return false; }
    auto zip = std::make_unique<ZipArchive>();
    if (auto status = zip->open({bytes.data(), bytes.size()}); !status) { error = status.message; return false; }
    // L3 through L6 split clones may contain only their two alternate program
    // chips. Recognize those even in a renamed ZIP so we can find the L8 parent.
    if (clone) {
        constexpr std::array<u32, 8> clone_programs{0x33b626c3, 0x5f6fbc25, 0xa50ccb71, 0xef0b0279,
                                                    0x81f564b9, 0xe5017d25, 0xf1666017, 0x908aca5d};
        for (unsigned i = 0; i < zip->count; ++i) {
            const auto& entry = zip->entries[i];
            if (entry.size == 0x20000 && std::find(clone_programs.begin(), clone_programs.end(), entry.crc) != clone_programs.end()) {
                std::vector<u8> data(entry.size);
                if (zip->extract(i, {data.data(), data.size()})) { *clone = true; break; }
            }
        }
    }
    std::string problems;
    for (size_t k = 0; k < chips.size(); ++k) {
        if (!chips[k].empty()) continue;
        const auto& chip = expect[k];
        char problem[192];
        std::snprintf(problem, sizeof problem, "missing: %s", chip.name);
        for (unsigned i = 0; i < zip->count; ++i) {
            const auto& entry = zip->entries[i];
            if (entry.size == chip.size && entry.crc == chip.crc) {
                std::vector<u8> data(chip.size);
                if (zip->extract(i, {data.data(), data.size()})) { chips[k] = std::move(data); break; }
                std::snprintf(problem, sizeof problem, "damaged: %s", chip.name);
            } else if (!std::strcmp(entry.name, chip.name)) {
                if (entry.size != chip.size)
                    std::snprintf(problem, sizeof problem, "wrong size: %s (%u bytes, expected %u)", chip.name, entry.size, chip.size);
                else std::snprintf(problem, sizeof problem, "wrong CRC: %s", chip.name);
            }
        }
        if (chips[k].empty()) problems += std::string(problem) + "\n";
    }
    error = problems.empty() ? "" : "Missing or damaged Smash T.V. L8 data:\n" + problems;
    return true;
}

void install(Machine& m, Chips& chips) {
    m.enhanced_data.clear();
    m.prog.assign(0x100000 / 2, 0);                 // maindata region, zero filled
    for (usize i = 0; i < 0x20000; ++i) m.prog[0xC0000 / 2 + i] = u16(chips[0][i] | (chips[1][i] << 8));
    // MAME init_gfxrom(6): three 2-bit planes (3 chips of 128 KB per plane) unpacked 4 pixels at a time
    // directly into m.gfx without allocating an 8 MB intermediate region buffer.
    m.gfx.assign(0x800000, 0);
    for (int k = 0; k < 3; ++k) {
        const u8* const p0 = chips[2 + k].data();
        const u8* const p1 = chips[5 + k].data();
        const u8* const p2 = chips[8 + k].data();
        u8* const dst = m.gfx.data() + usize(k) * 0x80000u;
        for (usize b = 0; b < 0x20000u; ++b) {
            const u8 b0 = p0[b], b1 = p1[b], b2 = p2[b];
            dst[b * 4 + 0] = u8((b0 & 3u) | ((b1 & 3u) << 2) | ((b2 & 3u) << 4));
            dst[b * 4 + 1] = u8(((b0 >> 2) & 3u) | (((b1 >> 2) & 3u) << 2) | (((b2 >> 2) & 3u) << 4));
            dst[b * 4 + 2] = u8(((b0 >> 4) & 3u) | (((b1 >> 4) & 3u) << 2) | (((b2 >> 4) & 3u) << 4));
            dst[b * 4 + 3] = u8(((b0 >> 6) & 3u) | (((b1 >> 6) & 3u) << 2) | (((b2 >> 6) & 3u) << 4));
        }
    }
    m.snd_u4 = std::move(chips[11]);
    m.snd_u19 = std::move(chips[12]);
    m.snd_u20 = std::move(chips[13]);
    m.static_data_replaced();
    if(!m.sprite_coverage.empty())m.enable_sprite_coverage();
}
}

void Machine::object_inserted(u32 node) {
    const u32 offset = node - object_pool_base;
    if (offset >= object_slots * object_stride || offset % object_stride) return;
    if(!drawn_history.empty())drawn_history[offset / object_stride].fill({});   // a new occupant: no motion from the old one
    // MPROC keeps the address a process was woken at in PWAKE (+0xe0) until it sleeps. ADPCS1 never sleeps.
    const u32 process = c.a[13];
    machine_gore[offset / object_stride] = process >= 0x01000000u && process < 0x010ffd00u && !(process & 15u) &&
                                          rlong(*this, process + 0xe0) == machine_gore_process;
    // Retail GANIOF/GETANIXY: ANI offset from the image header, reflected by flips.
    const u32 image = rlong(*this, node + 0x130), size = rlong(*this, node + 0xf0);
    u32 off = image ? rlong(*this, image + 0x20) : 0;
    if (s32(off) >= 0x02000000) off = 0;
    int x = s16(off), y = s16(off >> 16);
    const u16 flags = rw(node + 0xb0);
    if (flags & 0x10) x = int(size & 0xffff) - 1 - x;
    if (flags & 0x20) y = int(size >> 16) - 1 - y;
    auto& a = spawn_anchor[offset / object_stride];
    a.x = s16((s32(rlong(*this, node + 0x60)) >> 16) + x);
    a.y = s16((s32(rlong(*this, node + 0x80)) >> 16) + y);
    a.valid = true;
    a.raster_muzzle=!sprite_coverage.empty() && track_player_muzzle(node);
}

void Machine::static_data_replaced() {
    static std::atomic<u64> next{0};
    static_revision = ++next;
    retail_shadow_pixels.reset();
    aimed_shot_pixels.reset();
}

bool Machine::load_roms(const std::string& path, std::string& error) {
    Chips chips;
    if (!collect(path, chips, error) || !complete(chips)) return false;
    install(*this, chips);
    return true;
}

bool import_rom_set(const std::filesystem::path& selected, const std::filesystem::path& temporary,
                    std::string& error) {
    Chips chips;
    bool clone = false;
    if (!collect(selected, chips, error, &clone)) return false;
    auto family_zip = [](const std::filesystem::path& path) {
        auto name = path.filename().wstring();
        std::transform(name.begin(), name.end(), name.begin(), [](wchar_t c) { return wchar_t(std::towlower(c)); });
        return name.starts_with(L"smashtv") && name.ends_with(L".zip");
    };
    if (!complete(chips) && (clone || family_zip(selected) ||
        std::any_of(chips.begin(), chips.end(), [](const auto& chip) { return !chip.empty(); }))) {
        std::error_code ec;
        for (std::filesystem::directory_iterator it(selected.parent_path(), ec), end; !ec && it != end; it.increment(ec)) {
            const auto& path = it->path();
            if (family_zip(path) && path != selected) {
                std::string sibling_error;
                if (collect(path, chips, sibling_error)) error = sibling_error;
                if (complete(chips)) break;
            }
        }
    }
    if (!complete(chips)) {
        error += "For a split set, keep the Smash T.V. parent (smashtv.zip) beside the selected ZIP.";
        return false;
    }
    std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
    for (const auto& chip : chips) out.write(reinterpret_cast<const char*>(chip.data()), chip.size());
    out.close();
    if (!out) { error = "Cannot save imported game data."; return false; }
    error.clear();
    return true;
}

bool load_imported_roms(Machine& m, const std::filesystem::path& path, std::string& error) {
    Chips chips;
    std::ifstream in(path, std::ios::binary);
    for (size_t i = 0; i < chips.size(); ++i) {
        auto& data = chips[i];
        data.resize(expect[i].size);
        if (!in.read(reinterpret_cast<char*>(data.data()), data.size()) ||
            crc32({data.data(), data.size()}) != expect[i].crc) {
            error = "Saved game data is incomplete or damaged.";
            return false;
        }
    }
    if (in.peek() != std::char_traits<char>::eof()) { error = "Unexpected data in saved ROM import."; return false; }
    install(m, chips);
    return true;
}

// ---------------------------------------------------------------- reset
u32 Machine::reset_vector() const {
    const u32 w = (0xFFFFFFE0u - PROG_BASE) >> 4;
    return (prog[w] | (u32(prog[w + 1]) << 16)) & 0xFFFFFFF0u;
}

void Machine::reset() {
    crowd = false;
    if(!sprite_coverage.empty())enable_sprite_coverage();
    move_inputs.fill(0);
    aim_inputs.fill(0);
    shot_aim.fill(0); death_mirror.fill(0);
    shot_muzzles.fill(0);
    variants = VariantState{};
    turrets = TurretState{};
    turrets_install_palettes(*this);
    companions_reset(*this, true);
    companions_install_fx_palette(*this);
    xplayers = ExtraPlayerState{};
    skill = EnhancedScore{};
    combat_wave = CombatWaveState{};
    score_report = EnhancedReport{};
    ++palette_epoch;
    c = Cpu{};
    c.st = 0x10;
    io.fill(0);
    dma.fill(0);
    std::fill(ram.begin(), ram.end(), 0);
    std::fill(vram.begin(), vram.end(), 0);
    if(!vram_tag.empty()){ std::fill(vram_tag.begin(),vram_tag.end(),u16(0)); std::fill(vram_back.begin(),vram_back.end(),u16(0)); clear_motion_layer(); }
    if(!vram_depth.empty()){
        std::fill_n(vram_depth.data(),vram_depth.size(),kDepthBackground);
        std::fill_n(presentation_depth.data(),presentation_depth.size(),kDepthBackground);
        std::fill_n(display_queue_depth.data(),display_queue_depth.size(),kDepthBackground);
    }
    cmos_page = 0;
    videobank_select = false;
    autoerase_enable = false;
    convsp = convdp = pixelshift = 0;
    gfxcycles = 0;
    check_requested = false;
    vblank_start_ps = 0;
    vblank_next_ps = PS_PER_FRAME;
    scan_next_ps = 0;           // tms34010 device_start: scantimer->adjust(zero), vcount param 0
    scan_param = 0;
    dma_done_ps = ~0ull;
    vblank_end_ps = ~0ull;     // first armed at the first vblank begin
    frame_number = 0;
    frame_vis_extra = 0;
    stop = false;
    refresh_scene_cache();
    rebuild_ram_watch();
    recompute_next_event();
}

// ---------------------------------------------------------------- screen timing (MAME screen.cpp)
// Signed arithmetic with C truncation, as MAME's attoseconds_t math: an event
// may already have moved vblank_start slightly past the CPU's local time.
int Machine::vpos_at(u64 ps) const {
    s64 delta = s64(ps) - s64(vblank_start_ps) + s64(PS_PER_PIXEL / 2);
    int v = int(delta / s64(PS_PER_LINE));
    return ((VIS_MAXY + 1 + v) % SCREEN_H + SCREEN_H) % SCREEN_H;
}
int Machine::hpos_at(u64 ps) const {
    s64 delta = s64(ps) - s64(vblank_start_ps) + s64(PS_PER_PIXEL / 2);
    s64 v = delta / s64(PS_PER_LINE);
    delta -= v * s64(PS_PER_LINE);
    return int(delta / s64(PS_PER_PIXEL));
}
u64 Machine::time_until_pos(u64 now, int vpos, int hpos) const {
    vpos += SCREEN_H - (VIS_MAXY + 1);
    vpos %= SCREEN_H;
    s64 target = s64(vpos) * s64(PS_PER_LINE) + s64(hpos) * s64(PS_PER_PIXEL);
    const s64 cur = s64(now) - s64(vblank_start_ps);
    if (target <= cur + s64(PS_PER_PIXEL / 2)) target += s64(PS_PER_FRAME);
    while (target <= cur) target += s64(PS_PER_FRAME);
    return u64(target - cur);
}

// ---------------------------------------------------------------- scheduling
// An event at time T is serviced at the first instruction boundary whose cycle
// count reaches floor(T / cycle): MAME runs the CPU for floor(delta/period)
// cycles toward the next timer, then fires it before the next slice starts.
void Machine::recompute_next_event() {
    if (external_timers) {
        next_event_cycle = check_requested ? 0 : run_until_cycle;
        return;
    }
    u64 t = next_timer_ps();
    next_event_cycle = std::min(t / PS_PER_CYCLE, run_until_cycle);
}

namespace {
// L8 NDSP1: BOTQ0/1 and TOPQ0/1, 420 five-longword records per queue.
constexpr u32 display_queue_base=0x01033160, display_record_bits=0xa0;
constexpr u32 display_records=4*420;
static_assert(Machine::kObservedRamEnd == display_queue_base + display_records * display_record_bits);
static_assert(Machine::kDisplayQueueBase == display_queue_base);
static_assert(object_pool_base + object_slots * object_stride <= display_queue_base);
constexpr u16 has_shadow_underlay=0x8000;

// Scanline and blitter loops name non-overlapping buffers through this, so the compiler may vectorise them.
#if defined(_MSC_VER)
#define STV_RESTRICT __restrict
#else
#define STV_RESTRICT __restrict__
#endif

u16 display_pen(u16 pixel) {
    return u16(((pixel & 0xc000) >> 8) | (pixel & 0x0f3f));
}

inline void zero_u16(u16* dst, usize n) {
    if (n) std::memset(dst, 0, n * sizeof(u16));
}

inline void fill_s32(s32* dst, usize n, s32 v) {
#if STV_HAS_SSE2
    const __m128i vv = _mm_set1_epi32(v);
    usize i = 0;
    for (; i + 8 <= n; i += 8) {
        _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + i), vv);
        _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + i + 4), vv);
    }
    for (; i + 4 <= n; i += 4)
        _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + i), vv);
    for (; i < n; ++i) dst[i] = v;
#else
    std::fill_n(dst, n, v);
#endif
}

#if STV_HAS_SSE2
inline __m128i sse2_display_pen(__m128i v) {
    const __m128i hi = _mm_srli_epi16(_mm_and_si128(v, _mm_set1_epi16(short(0xc000u))), 8);
    const __m128i lo = _mm_and_si128(v, _mm_set1_epi16(0x0f3f));
    return _mm_or_si128(hi, lo);
}
#endif

}
static_assert(L8_GAME_STATE == 0x010865a0u && L8_BACKGROUND_MODULES == 0x010dd4e0u);

void Machine::refresh_scene_cache() {
    const u16 state = game_scene_state(*this);
    const u32 bg = scene_background(*this);
    const bool not_fixed = !fixed_page_background(bg);
    const bool live = (state == 0x10u || state == 0x18u || state == 0x50u) && not_fixed;
    const bool combat = (state == 0x10u) && not_fixed;
    u8 flags = 0;
    if (live) flags |= kSceneLive;
    if (combat) flags |= kSceneCombat;
    if (enhanced && live) flags |= kSceneEnhanced;
    if (enhanced && combat) flags |= kSceneEnhancedCombat;
    if (crowd && enhanced && live) flags |= kSceneCrowd;
    scene_flags = flags;
}

void Machine::enable_sprite_coverage() {
    if(!retail_shadow_pixels && !gfx.empty())
        retail_shadow_pixels=std::make_shared<const std::vector<u8>>(sprite_shadows::build(prog,gfx));
    sprite_coverage.resize(vram.size());
    std::memset(sprite_coverage.data(), 0, sprite_coverage.size());
    muzzle_markers.clear();visible_muzzles.clear();vanish_fx.clear();vanish_now.clear();vanish_row_mask.fill(0);
    display_queue_torso.assign(display_records,{});
    display_queue_coverage.resize(display_records);
    std::memset(display_queue_coverage.data(), 0, display_queue_coverage.size());
    display_queue_blast.resize(display_records);
    std::memset(display_queue_blast.data(), 0, display_queue_blast.size());
    display_queue_depth.resize(display_records);
    fill_s32(display_queue_depth.data(), display_queue_depth.size(), kDepthBackground);
    presentation_frame=frame;
    shadow_underlay.resize(vram.size());
    zero_u16(shadow_underlay.data(), shadow_underlay.size());
    presentation_without_blobs=frame;
    vram_tag.resize(vram.size());
    zero_u16(vram_tag.data(), vram_tag.size());
    vram_back=vram;
    vram_depth.resize(vram.size());
    fill_s32(vram_depth.data(), vram_depth.size(), kDepthBackground);
    presentation_tag.resize(frame.size());
    zero_u16(presentation_tag.data(), presentation_tag.size());
    presentation_back=frame;
    presentation_depth.resize(frame.size());
    fill_s32(presentation_depth.data(), presentation_depth.size(), kDepthBackground);
    clear_motion_layer();
    rebuild_ram_watch();
}

void Machine::clear_motion_layer() {
    queued_positions.assign(display_records,{});
    drawn_history.assign(object_slots,{});
    scanned_draw.assign(object_slots,0); shown_draw.assign(object_slots,0); shown_since.assign(object_slots,0);
    slot_display.assign(object_slots,{});
    motion_draw_seq=0; motion_max_draw_order=1.f;
    vram_page_camera.fill({}); scanned_page_camera={}; scanned_vram_page=-1;
    queue_cameras.fill({}); presentation_camera={};
    presentation_motion.assign(motion_tag_count,{0.f,0.f,1.f,0.f});
    presentation_motion_ext.assign(motion_tag_count,{0.f,0.f,0.f,0.f});
    presentation_motion_depth.assign(motion_tag_count,kDepthBackground);
    companion_motion_hist.fill({});
    companion_lob_motion_hist.fill({});
    dma_object_tag=0;
    dma_object_depth=kDepthBackground;
}

// The picture is complete: report, for each object scanned in it, the continuous
// sub-pixel step and rasterization error from its previous displayed position
// to the draw the beam actually showed, plus its exact DMA painter's order.
void Machine::motion_scan_finished() {
    presentation_camera.valid=false;
    PictureCamera sprite_camera{};
    u64 min_order=~0ull;
    u64 max_order=0;
    for(usize slot=0;slot<object_slots;++slot){
        const u64 stamp=scanned_draw[slot];
        if(!stamp)continue;
        const auto& h=drawn_history[slot];
        usize k=0;
        while(k<motion_history && h[k].valid && h[k].frame!=stamp)++k;
        if(k<motion_history && h[k].valid && h[k].draw_order){
            if(h[k].draw_order<min_order)min_order=h[k].draw_order;
            if(h[k].draw_order>max_order)max_order=h[k].draw_order;
        }
    }
    if(min_order==~0ull)min_order=0;
    motion_max_draw_order=max_order>=min_order ? float(max_order-min_order+1ull) : 1.f;
    for(usize slot=0;slot<object_slots;++slot){
        std::array<float,4> motion{0.f,0.f,1.f,0.f};
        std::array<float,4> ext{0.f,0.f,0.f,0.f};
        const u64 stamp=scanned_draw[slot];
        scanned_draw[slot]=0;
        if(!stamp){
            shown_draw[slot]=0;
            slot_display[slot]={};
            presentation_motion[slot+1]=motion;
            presentation_motion_ext[slot+1]=ext;
            presentation_motion_depth[slot+1]=kDepthBackground;
            continue;
        }
        const bool is_new_draw=(stamp!=shown_draw[slot]);
        if(is_new_draw){ shown_draw[slot]=stamp; shown_since[slot]=frame_number; }
        const auto& h=drawn_history[slot];
        usize k=0;
        while(k<motion_history && h[k].valid && h[k].frame!=stamp)++k;
        const u64 age=frame_number-shown_since[slot];
        if(k<motion_history && h[k].valid){
            // Fallback camera from the oldest scanned world sprite if no background
            // page pass was recorded for this screen.
            if(!sprite_camera.valid || h[k].frame<sprite_camera.frame)
                sprite_camera={h[k].cx,h[k].cy,h[k].frame,true};
            const float order=h[k].draw_order>=min_order ? float(h[k].draw_order-min_order+1ull) : 1.f;
            ext[2]=order;
            const double rx=double(h[k].x>>16);
            const double ry=double(h[k].y>>16);
            const float raw_ex=float(u32(h[k].x)&0xffffu)/65536.f-0.5f;
            const float raw_ey=float(u32(h[k].y)&0xffffu)/65536.f-0.5f;
            auto& disp=slot_display[slot];
            if(is_new_draw){
                const SlotDisplayState prev=disp;
                if(k+1<motion_history && h[k+1].valid && h[k+1].frame<h[k].frame && h[k].frame-h[k+1].frame<=3){
                    const double raw_dx=double(h[k].x-h[k+1].x)/65536.0;
                    const double raw_dy=double(h[k].y-h[k+1].y)/65536.0;
                    const bool moved=(h[k].x!=h[k+1].x || h[k].y!=h[k+1].y);
                    if(moved && std::abs(raw_dx)<=16.0 && std::abs(raw_dy)<=16.0){
                        const float frames=float(h[k].frame-h[k+1].frame);
                        const double tx=rx+double(raw_ex);
                        const double ty=ry+double(raw_ey);
                        double start_x=double(h[k+1].x>>16);
                        double start_y=double(h[k+1].y>>16);
                        if(prev.valid && prev.draw_frame==h[k+1].frame){
                            start_x=prev.end_x; start_y=prev.end_y;
                        }
                        float sx=float(tx-start_x);
                        float sy=float(ty-start_y);
                        if(std::abs(sx)>16.f || std::abs(sy)>16.f){
                            sx=float(raw_dx); sy=float(raw_dy);
                        }
                        motion={sx,sy,frames,0.f};
                        ext[0]=raw_ex; ext[1]=raw_ey;
                        disp={tx,ty,tx,ty,sx,sy,frames,raw_ex,raw_ey,h[k].frame,true};
                    } else if(!moved){
                        // One-frame settle onto the integer raster position when an object stops.
                        float sx=0.f, sy=0.f;
                        if(prev.valid && prev.draw_frame==h[k+1].frame &&
                           std::abs(rx-prev.end_x)<=2.0 && std::abs(ry-prev.end_y)<=2.0){
                            sx=float(rx-prev.end_x);
                            sy=float(ry-prev.end_y);
                        }
                        motion={sx,sy,1.f,0.f};
                        ext[0]=0.f; ext[1]=0.f;
                        disp={rx,ry,rx,ry,sx,sy,1.f,0.f,0.f,h[k].frame,true};
                    } else {
                        // A respawn, room change or slot reuse (> 16 px step) is a jump, not motion.
                        disp={rx,ry,rx,ry,0.f,0.f,1.f,0.f,0.f,h[k].frame,true};
                    }
                } else {
                    disp={rx,ry,rx,ry,0.f,0.f,1.f,0.f,0.f,h[k].frame,true};
                }
            } else if(age<=4 && disp.valid && disp.draw_frame==stamp){
                motion={disp.step_x,disp.step_y,disp.frames,float(age)};
                ext[0]=disp.err_x; ext[1]=disp.err_y;
            } else {
                disp.valid=false;
            }
            if(disp.valid){
                const float rem_end=std::clamp(1.f-(motion[3]+1.f)/std::max(motion[2],1.f),0.f,1.f);
                disp.end_x=disp.target_x-double(motion[0])*double(rem_end);
                disp.end_y=disp.target_y-double(motion[1])*double(rem_end);
            }
        } else {
            slot_display[slot]={};
        }
        if(k<motion_history && h[k].valid) ext[3]=float(std::max<s32>(0,h[k].depth));
        presentation_motion[slot+1]=motion;
        presentation_motion_ext[slot+1]=ext;
        presentation_motion_depth[slot+1]=(k<motion_history && h[k].valid) ? h[k].depth : kDepthBackground;
    }
    presentation_motion[static_foreground_tag]={0.f,0.f,1.f,0.f};
    presentation_motion_ext[static_foreground_tag]={0.f,0.f,motion_max_draw_order+0.5f,0.f};
    // Clear companion, lob and turret slots before the overlay passes.
    for(usize i=companion_tag_base;i<motion_tag_count;++i){
        presentation_motion[i]={0.f,0.f,1.f,0.f};
        presentation_motion_ext[i]={0.f,0.f,0.f,0.f};
    }
    if(scanned_page_camera.valid){
        presentation_camera=scanned_page_camera;
    } else if(sprite_camera.valid){
        presentation_camera=sprite_camera;
    } else {
        // No background pass or gliding sprite in this picture: the pass queued two frames ago.
        for(const auto& c:queue_cameras)
            if(c.valid && c.frame+2<=frame_number){presentation_camera=c;break;}
    }
}

void Machine::set_wide(u32 line_width, u32 extra_columns) {
    vram_w = line_width;
    vis_extra = extra_columns;
    frame_vis_extra = 0;
    vram.assign(usize(512) * vram_w, 0);
    frame.assign(usize(vram_w) * SCREEN_H, 0);
    if(!sprite_coverage.empty())enable_sprite_coverage();
}

// Fire the timer expiring at `t` (the earliest pending one).
void Machine::fire_timer(u64 t) {
    if (on_timer_fired) on_timer_fired(t);
    // equal-time timers fire in arming order: vblank (armed a frame earlier)
    // before the scanline timer, as in MAME's timer list
    if (t == vblank_next_ps) {
        vblank_start_ps = vblank_next_ps;
        vblank_next_ps += PS_PER_FRAME;
        vblank_end_ps = vblank_start_ps + PS_VBLANK_PERIOD;
        if (on_vblank) on_vblank();
    } else if (t == vblank_end_ps) {
        vblank_end_ps = ~0ull;
        ++frame_number;
        update_crowd();
    } else if (t == scan_next_ps) {
        const int v = scan_param;
        const u64 at = scan_next_ps;
        scanline_callback(v);
        int nv = v + 1;
        if (nv > int(io[VTOTAL])) nv = 0;
        scan_param = nv;
        scan_next_ps = at + time_until_pos(at, nv, 0);
    } else {
        dma_done_ps = ~0ull;
        dma[DMA_COMMAND] &= ~0x8000;
        io[INTPEND] |= INT_X1;     // set_input_line(0, ASSERT_LINE)
    }
}

// Machine scheduler (stv::game::CoScheduler): the slice ended at `ps`; MAME fires
// every timer due by then before the main CPU executes again. l8_run's entry
// (execute_run) then performs the slice-start interrupt check.
void Machine::fire_timers_through(u64 ps) {
    for (;;) {
        const u64 t = next_timer_ps();
        if (t > ps) break;
        fire_timer(t);
    }
    recompute_next_event();
}

u32 Machine::boundary(u32 next) {
    if (on_boundary) {
        auto hook = std::move(on_boundary);
        on_boundary = nullptr;
        hook();
    }
    if (external_timers) {
        const bool check = check_requested;
        check_requested = false;
        recompute_next_event();
        return check ? check_interrupt(next) : next;
    }
    check_requested = false;
    for (;;) {
        const u64 t = next_timer_ps();
        if (t / PS_PER_CYCLE > c.cyc) break;
        fire_timer(t);
    }
    recompute_next_event();
    return check_interrupt(next);
}

u32 Machine::check_interrupt(u32 next) {
    if (io[HSTCTLH] & 0x0100) {
        io[HSTCTLH] &= ~0x0100;
        if (!(io[HSTCTLH] & 0x0200)) { push(*this, c, next); push(*this, c, c.st); }
        c.st = 0x10;
        c.cyc += 16;
        return rlong(*this, 0xFFFFFEE0u) & 0xFFFFFFF0u;
    }
    const u16 irq = io[INTPEND] & io[INTENB];
    if (!(c.st & ST_IE) || !irq) return next;
    u32 vector = 0;
    if (irq & INT_HI) vector = 0xFFFFFEC0u;
    else if (irq & INT_DI) vector = 0xFFFFFEA0u;
    else if (irq & INT_WV) vector = 0xFFFFFE80u;
    else if (irq & INT_X1) vector = 0xFFFFFFC0u;
    else if (irq & INT_X2) vector = 0xFFFFFFA0u;
    if (!vector) return next;
    push(*this, c, next);
    push(*this, c, c.st);
    c.st = 0x10;                 // RESET_ST (its own check_interrupt sees IE clear)
    c.cyc += 16;
    return rlong(*this, vector) & 0xFFFFFFF0u;
}

// ---------------------------------------------------------------- TMS34010 scanline callback
void Machine::scanline_callback(int vcount) {
    const bool enabled = io[DPYCTL] & 0x8000;
    const bool master = io[DPYCTL] & 0x2000;
    const int vsblnk = io[VSBLNK], veblnk = io[VEBLNK];
    int vtotal = io[VTOTAL];
    if (!master) {
        vtotal = std::min(SCREEN_H - 1, vtotal);
        vcount = vpos_at(scan_next_ps);
    }
    io[VCOUNT_R] = u16(vcount);
    if (enabled && vcount == io[DPYINT]) io[INTPEND] |= INT_DI;
    if (vcount == vsblnk) io[DPYADR] = io[DPYSTRT];
    if (vcount == vtotal && master) {
        const int htotal = io[HTOTAL];
        if (htotal > 0 && vtotal > 0) {
            const int width = (htotal + 1) * 2, height = vtotal + 1;
            const int minx = io[HEBLNK] * 2, maxx = io[HSBLNK] * 2 - 1, miny = veblnk, maxy = vsblnk - 1;
            if (minx < maxx && maxx <= width && miny < maxy && maxy <= height &&
                (width != SCREEN_W || height != SCREEN_H || miny != VIS_MINY || maxy != VIS_MAXY))
                fault("screen reconfiguration requested by the game (not modelled)", u32(width << 16 | height));
        }
    }
    if (vcount >= VIS_MINY && vcount <= VIS_MAXY) render_line(vcount);
    if (vcount >= veblnk && vcount < vsblnk) {
        u16 dpyadr = io[DPYADR];
        if ((dpyadr & 3) == 0) dpyadr = u16(((dpyadr & 0xfffc) - (io[DPYCTL] & 0x03fc)) | (io[DPYSTRT] & 0x0003));
        else dpyadr = u16((dpyadr & 0xfffc) | ((dpyadr - 1) & 3));
        io[DPYADR] = dpyadr;
    }
}

// midyunit scanline_update: draw the line, then autoerase the previous row.
void Machine::render_line(int scanline) {
    if (scanline == VIS_MINY) frame_vis_extra = enhanced_scene(*this) ? vis_extra : 0;
    if(scanline==VIS_MINY){
        visible_muzzles.clear();
        std::erase_if(muzzle_markers,[&](const auto& marker){return marker.frame+8<frame_number;});
        vanish_build_frame();
        if (enhanced && skill.room_start &&
            (rw(L8_GAME_STATE) != 0x0010u || rw(0x010eb7f0u) != 0u)) {
            ++skill.room_start;
        }
        turrets_tick(*this);
        extra_players_tick(*this);
        companions_tick(*this);
    }
    const bool enabled = io[DPYCTL] & 0x8000;
    u16* dest = &frame[usize(scanline) * vram_w];
    u16* shown=presentation_frame.empty()?nullptr:presentation_frame.data()+usize(scanline)*vram_w;
    u16* clean=shown?presentation_without_blobs.data()+usize(scanline)*vram_w:nullptr;
    u16* tagged=shown?presentation_tag.data()+usize(scanline)*vram_w:nullptr;
    u16* behind=shown?presentation_back.data()+usize(scanline)*vram_w:nullptr;
    s32* depth_out=(shown && !presentation_depth.empty())?presentation_depth.data()+usize(scanline)*vram_w:nullptr;
    // A live tick whose picture is replaced by the run-ahead prediction needs
    // only the frame rows (snapshots) and the motion bookkeeping.
    const bool write_shown = shown && !skip_presentation_pixels;
    if (!enabled) {
        if (scanline == VIS_MINY) { scanned_page_camera = {}; scanned_vram_page = -1; }
        if (skip_pixels) return;
        zero_u16(dest, vram_w);
        if(write_shown){zero_u16(shown,vram_w);zero_u16(clean,vram_w);zero_u16(tagged,vram_w);zero_u16(behind,vram_w);if(depth_out)fill_s32(depth_out,vram_w,kDepthBackground);}
        return;
    }
    u16 dpyadr = io[DPYADR];
    if (!(io[DPYCTL] & 0x0400)) dpyadr ^= 0xfffc;
    const int rowaddr = dpyadr >> 4;
    if (scanline == VIS_MINY) {
        scanned_vram_page = (rowaddr >> 8) & 1;
        scanned_page_camera = vram_page_camera[usize(scanned_vram_page)];
    }
    // the start column wraps within the 512-pixel Y-unit line; a wide line then continues past it
    int coladdr = ((((dpyadr & 0x007c) << 4) | (io[DPYTAP] & 0x3fff)) << 1) & 0x1ff;
    const int coladdr0 = coladdr;
    const u16* src = &vram[usize(rowaddr & 0x1ff) * vram_w];
    const int heblnk = io[HEBLNK] * 2, hsblnk = io[HSBLNK] * 2 + int(frame_vis_extra);
    const int wmask = (frame_vis_extra ? int(vram_w) : 512) - 1;
    if(!muzzle_markers.empty()){
        std::erase_if(muzzle_markers,[&](const MuzzleMarker& marker){
            if(marker.page_y!=(rowaddr&511))return false;
            auto flash=marker.flash;
            const int screen_x=heblnk+((marker.page_x-coladdr)&wmask);
            if(screen_x>=heblnk && screen_x<hsblnk){
                flash.x=screen_x-VIS_MINX;flash.y=scanline-VIS_MINY;
                visible_muzzles.push_back(flash);
            }
            return true;
        });
    }
    if (skip_pixels) {
        autoerase_line(rowaddr - 1);
        if (scanline == VIS_MAXY) autoerase_line(rowaddr);
        return;
    }
    // Clear only the columns outside the displayed span; the loop below writes
    // every column inside it (same contents as a full-line clear first).
    const int first = std::clamp(heblnk, 0, int(vram_w));
    const int last = std::clamp(hsblnk, first, int(vram_w));
    const bool write_frame = write_shown || !skip_frame_pixels;
    if (write_frame) {
        zero_u16(dest, usize(first));
        zero_u16(dest + last, vram_w - usize(last));
    }
    if(write_shown){
        const usize tail = vram_w - usize(last);
        zero_u16(shown, usize(first)); zero_u16(shown + last, tail);
        zero_u16(clean, usize(first)); zero_u16(clean + last, tail);
        zero_u16(tagged, usize(first)); zero_u16(tagged + last, tail);
        zero_u16(behind, usize(first)); zero_u16(behind + last, tail);
        if(depth_out){ fill_s32(depth_out, usize(first), kDepthBackground); fill_s32(depth_out + last, tail, kDepthBackground); }
    }
    const usize row_base=usize(rowaddr&511)*vram_w;
    // The displayed columns as wrap-free runs: `column` advances by one per pixel and wraps at
    // the page width, so each run is plain contiguous memory in every per-column buffer. None
    // of these buffers is resized during a scanline and none overlaps another (STV_RESTRICT),
    // which lets the passes below compile to straight vector loops.
    const int line_end=std::min(hsblnk, int(vram_w));
    const auto for_runs=[&](auto&& run){
        int column=coladdr0 & wmask;
        for(int x=heblnk;x<line_end;){
            const int n=std::min(line_end-x, wmask+1-column);
            run(usize(x), usize(column), usize(n));
            x+=n; column=0;
        }
    };
    // Motion bookkeeping: every world-sprite tag on the scanned line records the frame its
    // object was last drawn. The stored value does not change within a line, so one store per
    // run of equal tags is the same as one per pixel; four clear tags are skipped at a time.
    u64* const scanned=scanned_draw.empty() ? nullptr : scanned_draw.data();
    const auto* const history=drawn_history.data();
    const auto note_tags=[&](const u16* tags, usize n, u16 strip){
        u16 last_tag=0;
        usize i=0;
#if STV_HAS_SSE2
        const __m128i kZero = _mm_setzero_si128();
        while(i+8<=n){
            const __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(tags+i));
            if(_mm_movemask_epi8(_mm_cmpeq_epi8(v, kZero)) == 0xffff){ i+=8; continue; }
            for(usize k=0;k<8;++k){
                const u16 tag=u16(tags[i+k] & ~strip);
                if(tag && tag!=last_tag){ last_tag=tag; scanned[tag-1]=history[tag-1][0].frame; }
            }
            i+=8;
        }
#endif
        while(i<n){
            if(i+4<=n){
                u64 four; std::memcpy(&four,tags+i,sizeof four);
                if(!four){ i+=4; continue; }
            }
            const u16 tag=u16(tags[i] & ~strip);
            if(tag && tag!=last_tag){ last_tag=tag; scanned[tag-1]=history[tag-1][0].frame; }
            ++i;
        }
    };
    if (write_shown) {
        const bool hide_blasts=hide_stock_blasts;
        for_runs([&](usize x, usize column, usize n){
            const u16* STV_RESTRICT const in=src+column;
            const u8* STV_RESTRICT const cov=sprite_coverage.data()+row_base+column;
            const u16* STV_RESTRICT const under=shadow_underlay.data()+row_base+column;
            const u16* STV_RESTRICT const tag_in=vram_tag.data()+row_base+column;
            const u16* STV_RESTRICT const back_in=vram_back.data()+row_base+column;
            u16* STV_RESTRICT const out=dest+x;
            u16* STV_RESTRICT const show=shown+x;
            u16* STV_RESTRICT const cl=clean+x;
            u16* STV_RESTRICT const tg=tagged+x;
            u16* STV_RESTRICT const bh=behind+x;
            u16 any=0;
            usize i=0;
#if STV_HAS_SSE2
            static_assert(has_shadow_underlay == 0x8000u);
            const __m128i kZero = _mm_setzero_si128();
            const __m128i kPenHi = _mm_set1_epi16(short(0xc000u));
            const __m128i kPenLo = _mm_set1_epi16(0x0f3f);
            const __m128i kNotUnder = _mm_set1_epi16(short(~has_shadow_underlay));
            const __m128i kNotBlast = _mm_set1_epi16(short(~blast_tag_bit));
            __m128i v_any = _mm_setzero_si128();
            for(; i + 8 <= n; i += 8){
                const __m128i v_in = _mm_loadu_si128(reinterpret_cast<const __m128i*>(in + i));
                const __m128i v_pen = _mm_or_si128(_mm_srli_epi16(_mm_and_si128(v_in, kPenHi), 8),
                                                   _mm_and_si128(v_in, kPenLo));
                _mm_storeu_si128(reinterpret_cast<__m128i*>(out + i), v_pen);

                const __m128i v_cov8 = _mm_loadl_epi64(reinterpret_cast<const __m128i*>(cov + i));
                const __m128i v_cov16 = _mm_unpacklo_epi8(v_cov8, kZero);
                const __m128i v_show = _mm_or_si128(v_pen, _mm_slli_epi16(v_cov16, 12));
                _mm_storeu_si128(reinterpret_cast<__m128i*>(show + i), v_show);

                const __m128i v_u = _mm_loadu_si128(reinterpret_cast<const __m128i*>(under + i));
                const __m128i v_has_u = _mm_srai_epi16(v_u, 15);
                const __m128i v_u_clean = _mm_and_si128(v_u, kNotUnder);
                const __m128i v_cl = _mm_or_si128(_mm_and_si128(v_has_u, v_u_clean),
                                                  _mm_andnot_si128(v_has_u, v_show));
                _mm_storeu_si128(reinterpret_cast<__m128i*>(cl + i), v_cl);

                const __m128i v_raw = _mm_loadu_si128(reinterpret_cast<const __m128i*>(tag_in + i));
                v_any = _mm_or_si128(v_any, v_raw);
                const __m128i v_tag = _mm_and_si128(v_raw, kNotBlast);
                _mm_storeu_si128(reinterpret_cast<__m128i*>(tg + i), v_tag);

                const __m128i v_is_zero = _mm_cmpeq_epi16(v_tag, kZero);
                const __m128i v_back = _mm_loadu_si128(reinterpret_cast<const __m128i*>(back_in + i));
                const __m128i v_bpen = _mm_or_si128(_mm_srli_epi16(_mm_and_si128(v_back, kPenHi), 8),
                                                    _mm_and_si128(v_back, kPenLo));
                const __m128i v_bh = _mm_or_si128(_mm_and_si128(v_is_zero, v_show),
                                                  _mm_andnot_si128(v_is_zero, v_bpen));
                _mm_storeu_si128(reinterpret_cast<__m128i*>(bh + i), v_bh);
            }
            {
                __m128i t = _mm_or_si128(v_any, _mm_srli_si128(v_any, 8));
                t = _mm_or_si128(t, _mm_srli_si128(t, 4));
                t = _mm_or_si128(t, _mm_srli_si128(t, 2));
                any = u16(_mm_cvtsi128_si32(t));
            }
#endif
            for(;i<n;++i){
                const u16 pen=display_pen(in[i]);
                out[i]=pen;
                const u16 sh=u16(pen | (u16(cov[i])<<12));
                show[i]=sh;
                const u16 u=under[i];
                cl[i]=(u&has_shadow_underlay) ? u16(u&~has_shadow_underlay) : sh;
                const u16 raw_tag=tag_in[i];
                any=u16(any|raw_tag);
                const u16 tag=u16(raw_tag & ~blast_tag_bit);
                tg[i]=tag;
                // Background art keeps its own coverage; under a world sprite it is floor.
                bh[i]=tag ? display_pen(back_in[i]) : sh;
            }
            if(depth_out) std::memcpy(depth_out+x, vram_depth.data()+row_base+column, n*sizeof(s32));
            if(hide_blasts && (any & blast_tag_bit)){
                // Stock explosion disc: present the floor captured beneath it.
                for(usize j=0;j<n;++j){
                    if(!(tag_in[j] & blast_tag_bit))continue;
                    const u16 floor=display_pen(back_in[j]);
                    show[j]=cl[j]=bh[j]=floor; tg[j]=0;
                    if(depth_out)depth_out[x+j]=kDepthBackground;
                }
            }
            if(any) note_tags(tg, n, 0);
        });
    } else if (shown) {
        // Predicted picture replaces this tick: keep the motion-history
        // bookkeeping the next scanout depends on (and frame rows if needed).
        for_runs([&](usize x, usize column, usize n){
            if (write_frame) {
                const u16* STV_RESTRICT const in=src+column;
                u16* STV_RESTRICT const out=dest+x;
                usize i=0;
#if STV_HAS_SSE2
                for(;i+8<=n;i+=8)
                    _mm_storeu_si128(reinterpret_cast<__m128i*>(out+i),
                                     sse2_display_pen(_mm_loadu_si128(reinterpret_cast<const __m128i*>(in+i))));
#endif
                for(;i<n;++i) out[i]=display_pen(in[i]);
            }
            note_tags(vram_tag.data()+row_base+column, n, blast_tag_bit);
        });
    } else if (write_frame) {
        for_runs([&](usize x, usize column, usize n){
            const u16* STV_RESTRICT const in=src+column;
            u16* STV_RESTRICT const out=dest+x;
            usize i=0;
#if STV_HAS_SSE2
            for(;i+8<=n;i+=8)
                _mm_storeu_si128(reinterpret_cast<__m128i*>(out+i),
                                 sse2_display_pen(_mm_loadu_si128(reinterpret_cast<const __m128i*>(in+i))));
#endif
            for(;i<n;++i) out[i]=display_pen(in[i]);
        });
    }
    if (write_frame && !vanish_now.empty()) {
        const int vy = rowaddr & 511;
        if ((vanish_row_mask[usize(vy >> 6)] >> (vy & 63)) & 1ull) {
            for(const auto& p:vanish_now){   // missed-pickup vanish, over the composed line
                if(p.y!=vy)continue;
                const int x=heblnk+((int(p.x)-coladdr0)&wmask);
                if(x<heblnk || x>=hsblnk || x>=int(vram_w))continue;
                if(write_shown && (shown[x]>>12)==overlay_ink)continue;
                dest[x]=p.pen;
                if(write_shown){
                    const u16 pv=u16(p.pen|(u16(world_ink)<<12));
                    shown[x]=clean[x]=behind[x]=pv;
                    tagged[x]=static_foreground_tag;
                }
            }
        }
    }
    autoerase_line(rowaddr - 1);
    // MAME also schedules a final-line autoerase after the last visible line;
    // it is applied here immediately because nothing observes VRAM in between.
    if (scanline == VIS_MAXY) autoerase_line(rowaddr);
    if (scanline == VIS_MAXY && autoerase_enable && scanned_vram_page >= 0)
        vram_page_camera[usize(scanned_vram_page)].valid = false;
    if (scanline == VIS_MAXY && shown) motion_scan_finished();
    if (scanline == VIS_MAXY) turrets_render(*this);
    if (scanline == VIS_MAXY) companions_render(*this);
    if (scanline == VIS_MAXY) extra_players_render(*this);
}

// Missed-pickup vanish frames (see Machine::VanishFx). Age a counts frames from the delete:
//  0-5   the icon squashes toward its centre line like a TV switching off (scanline flare from 3);
//  6-9   a white line shrinks to a dot;
//  10-13 the dot pops into a white/gold star;
//  10-39 sparks fly out under light gravity, white -> gold -> orange -> red, with short trails.
// Grade (variant_grade) scales it: retail/1 ten sparks, 2 fourteen with plus heads, 3 twenty plus
// a gold twinkle ring.
void Machine::vanish_build_frame() {
    vanish_now.clear();
    vanish_row_mask.fill(0);
    std::erase_if(vanish_fx,[&](const VanishFx& fx){ return frame_number<fx.start || frame_number-fx.start>=kVanishFrames; });
    static constexpr int dir16x[16]={0,38,71,92,100,92,71,38,0,-38,-71,-92,-100,-92,-71,-38};
    static constexpr int dir16y[16]={-100,-92,-71,-38,0,38,71,92,100,92,71,38,0,-38,-71,-92};
    for(const auto& fx:vanish_fx){
        const int a=int(frame_number-fx.start);
        const auto put=[&](int x,int y,u16 pen){
            const int py=(fx.page_y+y)&511;
            vanish_now.push_back({s16((fx.page_x+x)&0x7fff),s16(py),pen});
            vanish_row_mask[usize(py>>6)]|=(1ull<<(py&63));
        };
        constexpr int c=9, n=19;
        if(a<6){
            const int s=6-a;   // 6..1 sixths of the full height
            for(int oy=0;oy<n;++oy){
                const int rel=oy-c;
                if(std::abs(rel)*6>9*s+3)continue;
                const int sy=c+rel*6/s;
                if(sy<0 || sy>=n)continue;
                for(int x=0;x<n;++x){
                    const u16 p=fx.pen[std::size_t(sy*n+x)];
                    if(!p)continue;
                    put(x,oy,a>=3 && (oy&1)==(a&1) ? fx.white : u16(p&0x0fff));
                }
            }
        }else if(a<10){
            const int w=9-(a-6)*3;
            for(int x=c-w;x<=c+w;++x) put(x,c,std::abs(x-c)>=w-1 && w>0 ? fx.gold : fx.white);
            if(a==6) for(int x=c-3;x<=c+3;++x){ put(x,c-1,fx.gold); put(x,c+1,fx.gold); }
        }
        if(a>=10 && a<14){
            const int r=a-9;
            put(c,c,fx.white);
            for(int i=1;i<=r;++i){
                const u16 arm=i==r ? fx.gold : fx.white;
                put(c+i,c,arm); put(c-i,c,arm); put(c,c+i,arm); put(c,c-i,arm);
            }
            if(a==10){ put(c-1,c-1,fx.white); put(c+1,c-1,fx.white); put(c-1,c+1,fx.white); put(c+1,c+1,fx.white); }
        }
        if(a>=10){
            const int t=a-10;
            const int sparks=fx.grade>=4 ? 30 : fx.grade>=3 ? 20 : fx.grade==2 ? 14 : 10;
            const auto hash=[&](int i){ return u32(fx.start*2654435761u)^(u32(i+1)*0x9e3779b9u); };
            const auto at=[&](int i,int tt,int& x,int& y){
                const u32 h=hash(i);
                const int d=int((u32(i)*16u/u32(sparks)+(h>>28))&15u), sp=55+int((h>>8)%60u);
                x=c+dir16x[d]*sp*tt/6000;
                y=c+dir16y[d]*sp*tt/6000+tt*tt/45;
            };
            for(int i=0;i<sparks;++i){
                const int life=18+int((hash(i)>>16)%12u);
                if(t>life)continue;
                int x,y; at(i,t,x,y);
                const u16 head=t<5 ? fx.white : t<11 ? fx.gold : t<life-5 ? fx.hot : fx.red;
                if(t>0 && t<14){ int px,py; at(i,t-1,px,py); if(px!=x || py!=y) put(px,py,t<6 ? fx.gold : fx.hot); }
                if(t>life-4 && ((t+i)&1))continue;   // dying sparks flicker out
                put(x,y,head);
                if(fx.grade>=2 && t<4){ put(x+1,y,fx.gold); put(x-1,y,fx.gold); put(x,y+1,fx.gold); put(x,y-1,fx.gold); }
            }
            if(fx.grade>=3 && t<12){
                const int r=4+t*3/2;
                for(int d=0;d<16;d+=2) if(((t>>1)+d/2)&1) put(c+dir16x[d]*r/100,c+dir16y[d]*r/100,fx.gold);
            }
            if(fx.grade>=4 && t<18){   // Ultra: a second, faster ring of hot and white rays
                const int r=6+t*5/2;
                for(int d=0;d<16;++d) if((t+d)&1) put(c+dir16x[d]*r/100,c+dir16y[d]*r/100,(d&2) ? fx.hot : fx.white);
            }
        }
    }
}

void Machine::autoerase_line(int scanline) {
    if (autoerase_enable && scanline >= 0 && scanline < 510) {
        if(!skip_pixels && !sprite_coverage.empty()){
            std::memset(sprite_coverage.data()+usize(scanline)*vram_w,0,vram_w);
            zero_u16(shadow_underlay.data()+usize(scanline)*vram_w,vram_w);
            zero_u16(vram_tag.data()+usize(scanline)*vram_w,vram_w);
            if(!vram_depth.empty())fill_s32(vram_depth.data()+usize(scanline)*vram_w,vram_w,kDepthBackground);
        }
        const u16* src = &vram[usize(vram_w) * usize(510 + (scanline & 1))];
        u16* dest = &vram[usize(vram_w) * usize(scanline)];
        if (enhanced_scene(*this) && vram_w > 512) {
            // MYOINIT (retail FFE069C0/FFE069F0) fills 511 columns on
            // rows 510/511. Column 511 and the added backing tail have
            // no initialized erase color. Extend the last valid word
            // for live widescreen without changing CPU/DMA timing or
            // the original template rows; native scenes keep their copy.
            std::copy_n(src, 511, dest);
            std::fill(dest + 511, dest + vram_w, src[510]);
        } else {
            std::copy_n(src, vram_w, dest);
        }
        if(!skip_pixels && !vram_back.empty())std::copy_n(dest, vram_w, vram_back.data()+usize(scanline)*vram_w);
    }
}

// ---------------------------------------------------------------- DMA (midyunit_v.cpp dma_w)
void Machine::dma_write(u32 idx, u16 v) {
    if (idx >= 16) return;
    dma[idx] = v;
    if (on_dma_write) on_dma_write(idx, v);
    if (idx != DMA_COMMAND) return;
    const u16 command = dma[DMA_COMMAND];
    io[INTPEND] &= ~INT_X1;           // set_input_line(0, CLEAR_LINE): a synchronized line change,
    if (on_sync) on_sync(now_ps());   // whose timer at the current time can abort the main timeslice
    if (!(command & 0x8000)) return;
    s32 rowbytes = s16(dma[DMA_ROWBYTES]);
    int xpos = s16(dma[DMA_XSTART]);
    int ypos = s16(dma[DMA_YSTART]);
    dma_start_x = xpos; dma_start_y = ypos;
    int width = dma[DMA_WIDTH];
    int height = dma[DMA_HEIGHT];
    const u16 pal = u16(dma[DMA_PALETTE] << 8);
    const u16 color = dma[DMA_COLOR] & 0xff;
    u32 gfxoffset = dma[DMA_OFFSETLO] | (u32(dma[DMA_OFFSETHI]) << 16);
    if (command & 0x10) {
        gfxoffset -= u32((width - 1) * 8);
        rowbytes = (rowbytes - width + 3) & ~3;
        xpos += width - 1;
    } else {
        rowbytes = (rowbytes + width + 3) & ~3;
    }
    // MAME: the clipping code adjusts a stale offset that is then overwritten,
    // so clipped blits start from the unclipped source position. Kept for lockstep.
    if (ypos < 0) { height -= -ypos; ypos = 0; }
    if (ypos + height > 512) height = 512 - ypos;
    // Native-width scenes retain the original DMA clip and completion time,
    // even though enhanced mode reserves wider backing rows for live play.
    const int line_width = enhanced_scene(*this) ? int(vram_w) : 512;
    if (!(command & 0x10)) {
        if (xpos < 0) { width -= -xpos; xpos = 0; }
        if (xpos + width > line_width) width = line_width - xpos;
    } else {
        if (xpos >= line_width) { width -= xpos - (line_width - 1); xpos = line_width - 1; }
        if (xpos - width < 0) width = xpos;
    }
    if (gfxoffset < 0x02000000u) gfxoffset += 0x02000000u;
    dma_draw(command, width, height, xpos, ypos, rowbytes, gfxoffset - 0x02000000u, pal, color);
    // 41 ns per pixel. In a crowded Widescreen room (>=44 live enemies) the blitter runs at
    // 1.025 ns/pixel (40x) so 120-150 enemies + full 16:9 floor tiles stay locked at 60 Hz.
    dma_done_ps = now_ps() + u64(enhanced_crowd(*this) ? 1025 : 41000) * u64(std::max(width, 0)) * u64(std::max(height, 0));
    recompute_next_event();
    if (on_timer_armed) on_timer_armed(dma_done_ps);
}

void Machine::dma_draw(u16 command, int width, int height, int xpos, int ypos, s32 rowbytes, u32 offset,
                       u16 pal, u16 colorlo) {
    // DMAINT loads B14 past the five-longword record before launching it.
    const u32 record=c.b[14]-display_record_bits-display_queue_base;
    const bool valid_rec=record<display_records*display_record_bits && record%display_record_bits==0;
    const u32 rec_idx=valid_rec ? record/display_record_bits : 0u;
    dma_tint=0;
    dma_emblem=nullptr;
    dma_capture_slot=-1;
    if(valid_rec && variants_active()){
        const u32 node=variants.queue_node[rec_idx];
        if(emblem_icon_box(width,height) && (command & 0x0f)==0x02 && !(command & 0x10))
            dma_capture_slot=variant_icon_slot(node);
        dma_tint=variant_draw_tint(node);
        if(dma_tint && !(enhanced && (offset >> 3) >= aim_graphics_base && (command & 0x3f) == 2) &&
           variant_emblem_begin(node,command,width,height,(command & 0x10) ? -1 : 1,offset >> 3,rowbytes,pal)==1)
            dma_tint=0;   // a variant icon never takes the solid recolour; its emblem identifies it
    }
    const u8 queued_ink=valid_rec && !display_queue_coverage.empty() ? display_queue_coverage[rec_idx] : 0;
    const bool world_sprite=queued_ink==world_ink || queued_ink==shield_ink;
    if(world_sprite && enhanced && variants_active() && enemy_floor_frame!=frame_number)
        if(const u32 node=display_queue_torso[rec_idx].node)enemy_floor_dma(node,command,xpos,width,height);
    dma_object_tag=0;
    dma_object_depth=(valid_rec && !display_queue_depth.empty()) ? display_queue_depth[rec_idx] : kDepthBackground;
    const bool queued_blast=valid_rec && rec_idx<display_queue_blast.size() && display_queue_blast[rec_idx]==1;
    if(world_sprite && !vram_tag.empty()){
        const u32 node=display_queue_torso[rec_idx].node,at=node-object_pool_base;
        if(node && at<object_slots*object_stride && at%object_stride==0){
            const usize slot=at/object_stride;
            auto& history=drawn_history[slot];
            const auto& queued=queued_positions[rec_idx];
            const u64 draw_ord=++motion_draw_seq;
            if(queued.valid && (!history[0].valid || history[0].frame!=queued.frame)){
                for(int i=motion_history-1;i>0;--i)history[usize(i)]=history[usize(i-1)];
                history[0]=queued;
            }
            if(history[0].valid)history[0].draw_order=draw_ord;
            // An object that did not move this step stays in the sprite-free
            // page, so a sprite gliding over it uncovers it, not bare floor.
            // Keep it tagged for one settle frame right after stopping so its
            // centered sub-pixel offset settles cleanly onto integer VRAM pixels.
            const bool same01=history[0].valid && history[1].valid &&
                              history[0].x==history[1].x && history[0].y==history[1].y;
            const bool was_moving=history[2].valid &&
                                  (history[1].x!=history[2].x || history[1].y!=history[2].y);
            const bool need_settle=same01 && was_moving &&
                                   (((u32(history[0].x)&0xffffu)!=0x8000u) ||
                                    ((u32(history[0].y)&0xffffu)!=0x8000u));
            const bool still=same01 && !need_settle;
            dma_object_tag=u16(slot+1);
            // Explosion frames (EXPb1..9, KBM1..7, ZOOM4) and wall flashes keep their tag and
            // per-pixel blast_tag_bit so hide_stock_blasts replaces them with
            // the sprite-free floor even if the slot is later reused on the
            // other VRAM page.
            const u32 image=rlong(*this,node+0x130);
            const bool blast=queued_blast || is_stock_blast_image(image) || pictures::wall_flash(image);
            // Bodies coming apart, wreckage and shots always leave the sprite-free page: the room's floor is made from it.
            const bool redrawn=rec_idx<display_queue_blast.size() && display_queue_blast[rec_idx]>=2;
            if(still && !blast && !redrawn)dma_object_tag=0;
            if(blast)dma_object_tag=u16(dma_object_tag | blast_tag_bit);
        }
    } else if(valid_rec && !queued_positions.empty() && !display_queue_coverage.empty() &&
              display_queue_coverage[rec_idx]==0 && queued_positions[rec_idx].valid){
        const auto& q=queued_positions[rec_idx];
        const int page=(ypos>>8)&1;
        auto& pc=vram_page_camera[usize(page)];
        if(!pc.valid || q.frame>=pc.frame)
            pc={q.cx,q.cy,q.frame,true};
    }
    if(queued_blast && !vram_tag.empty() && !(dma_object_tag & blast_tag_bit)){
        dma_object_tag=u16(dma_object_tag | blast_tag_bit);
    }
    if (enhanced && (offset >> 3) >= aim_graphics_base && (command & 0x3f) == 2) {
        draw_aimed_sprite(offset >> 3, width, height, xpos, ypos, rowbytes, pal);
        dma_tint=0;
        return;
    }
    const u8 foreground=queued_ink==world_ink && rec_idx<display_queue_blast.size() && display_queue_blast[rec_idx]==2 ? gore_ink : queued_ink;
    const int dx = (command & 0x10) ? -1 : 1;
    const u16 color = pal | colorlo;
    u32 off = offset >> 3;
    command &= 0x0f;
    const int txmask=(enhanced_scene(*this) ? int(vram_w) : 512)-1;
    if(valid_rec && !muzzle_markers.empty()){
        const auto torso=display_queue_torso[rec_idx];
        for(auto& marker:muzzle_markers){
            if(marker.torso!=torso.node || marker.cycle>torso.cycle || marker.flipped!=(dx<0) || marker.page_y>=0)continue;
            for(int row=0;row<height;++row){
                const u32 column=marker.texel-(off+u32(row*rowbytes));
                if(column>=u32(width))continue;
                marker.page_x=(xpos+int(column)*dx)&txmask;
                marker.page_y=(ypos+row)&511;
                break;
            }
        }
    }
    const bool track_pres = !skip_pixels;
    const auto* atlas=(track_pres && !sprite_coverage.empty())?retail_shadow_pixels.get():nullptr;
    // Hot loop: MSVC has no type-based alias analysis, so every pixel store
    // would reload these members and vector pointers. None of them changes
    // during a draw (variant_pen only touches its own cache): keep them local.
    const u8* const atlas_px=atlas ? atlas->data() : nullptr;
    const usize atlas_size=atlas ? atlas->size() : 0;
    const std::vector<u8>* source=&gfx;   // a player's character art replaces retail in its bank
    const int dma_bank=int(display_pen(pal) & 0x0fc0u);
    for(int p=0;p<2;++p)
        if(player_gfx[usize(p)] && player_gfx_bank[usize(p)]>=0 && dma_bank==player_gfx_bank[usize(p)])
            source=player_gfx[usize(p)].get();
    const u8* const gfx_px=source->data();
    const usize gfx_size=source->size();
    const usize vw=vram_w;
    u16* const vram_px=vram.data();
    u8* const cov_px=(track_pres && !sprite_coverage.empty()) ? sprite_coverage.data() : nullptr;
    u16* const under_px=cov_px ? shadow_underlay.data() : nullptr;
    u16* const tag_px=(track_pres && !vram_tag.empty()) ? vram_tag.data() : nullptr;
    u16* const back_px=tag_px ? vram_back.data() : nullptr;
    s32* const depth_px=(track_pres && !vram_depth.empty()) ? vram_depth.data() : nullptr;
    const u32 tint=dma_tint;
    const u16 object_tag=dma_object_tag;
    const s32 object_depth=dma_object_depth;
    const u16 solid_color=(tint && (command==0x08 || command==0x0a || command>=0x0c)) ? variant_pen(color,tint) : color;
    // 16:9: an enemy (OID class 0x8000) queuing in a side gate is cut at the floor's side edge, so it
    // comes out from behind the wall instead of being drawn over the wall art.
    // ADDBLOCK stores a BAKBITS pointer in OPLINK and leaves the previous occupant's OID intact;
    // never clip a background room tile that reused a freed enemy slot.
    int clip_x0=0,clip_x1=int(vw)-1,clip_row0=0;
    if(valid_rec && enhanced && variants_active() && enemy_floor_frame+1>=frame_number && variants.queue_node[rec_idx]){
        const u32 node=variants.queue_node[rec_idx];
        const u32 link=rlong(*this,node+0x160u);
        if((link-0x010dadd0u)>=10000u && (rw(node+0x150)&0xc000u)==0x8000u){
        clip_x0=enemy_floor_x0; clip_x1=enemy_floor_x1;
        // Still in the rear doorway (feet above the floor): only the gap between the leaves shows, below
        // their top, so it comes out from behind the door instead of over the frame, leaves and lintel.
        const int oyw=s16(rw(node+0x90)),ohw=int(rw(node+0x100));
        // In a side doorway's span: an open door lets it walk in from outside, over the leaf; a shut one
        // cuts at the leaf's inner face.
        for(int side=0;side<2;++side)
            if(enemy_side[side] && oyw>=enemy_side_y0[side]-8 && oyw+ohw<=enemy_side_y1[side]+8){
                const int cut=enemy_side_open[side]?enemy_side_out[side]:enemy_side_x[side];
                if(side)clip_x1=std::min(int(vw)-1,std::max(clip_x1,cut));
                else clip_x0=std::max(0,std::min(clip_x0,cut));
            }
        if(enemy_gate && oyw+ohw<=enemy_floor_top+4){
            clip_x0=std::max(clip_x0,enemy_gate_x0+enemy_cal);clip_x1=std::min(clip_x1,enemy_gate_x1-1+enemy_cal);
            clip_row0=enemy_gate_top-(oyw+ohw-height);
        }
        }
    }
    u8 tint_seen[256]; u16 tint_pen[256];   // variant_pen per colour index of this draw (tinted draws only)
    if (tint) std::memset(tint_seen, 0, sizeof tint_seen);
    const auto shadow_pixel=[&](u32 at){
        return atlas_px && at<atlas_size && atlas_px[at]==sprite_shadows::Shadow;
    };
    for (int y = 0; y < height; ++y) {
        int tx = xpos;
        const int ty = (ypos + y) & 0x1ff;
        u32 o = off;
        off += u32(rowbytes);
        if (y < clip_row0) continue;
        const usize row=usize(ty)*vw;
        u16* const dest = vram_px + row;
        if (o >= 0x06000000u && command < 0x0c) continue;
        auto px = [&](u32 k) -> u8 { return k < gfx_size ? gfx_px[k] : 0; };

        auto put = [&](u16 v, bool blob=false, bool raw=false) {
            const auto x=tx & txmask;
            if(x<clip_x0 || x>clip_x1)return;
            const usize cell=row+usize(x);
            if(cov_px){
                u16& under=under_px[cell];
                if(!blob)under=0;
                else if(!under){
                    const bool over_hidden_blast=hide_stock_blasts && tag_px && (tag_px[cell]&blast_tag_bit);
                    under=has_shadow_underlay|(over_hidden_blast?display_pen(back_px[cell]):u16(display_pen(dest[x])|(u16(cov_px[cell])<<12)));
                }
                cov_px[cell]=foreground;
            }
            const u16 w=tint && !raw ? variant_pen(v,tint) : v;
            dest[x]=w;
            if(tag_px){
                tag_px[cell]=object_tag;
                if(!object_tag)back_px[cell]=w;
            }
            if(depth_px && !blob) depth_px[cell]=object_depth;
        };  // MAME indexes dest[tx] unchecked; x is clipped above
        switch (command) {
        case 0x00: break;
        case 0x01: for (int x = 0; x < width; ++x, tx += dx) if (px(o++) == 0) put(pal); break;
        case 0x02:
            if(dma_emblem){   // variant pickup: original emblem over the retail frame
                // Effects scale with variant_grade (frame count only, so replays draw identically):
                //  1: a one-pixel diagonal glint every 3.5 s;
                //  2: glint every 2.5 s, red stripes pulse hot (16-frame steps), two drifting sparks;
                //  3: glint every 2 s, stripes pulse hot/gold, chaser lights run round the frame,
                //     a gold star twinkles on the top-right bezel and six sparks drift up.
                static constexpr u8 pulse[8]={0,0,1,2,2,1,0,0};
                const int grade=dma_emblem_grade;
                const u32 f=u32(frame_number);
                const int stripe=grade>=4 ? pulse[(f>>2)&7] : grade>=3 ? pulse[(f>>3)&7] : grade==2 ? (pulse[(f>>4)&7] ? 1 : 0) : 0;
                const u32 period=grade>=4 ? 60u : grade>=3 ? 120u : grade==2 ? 150u : 210u, phase=grade>=3 ? 0u : 60u;
                const u32 fp=(f+period-phase%period)%period;
                const int band=grade>0 && fp<34u ? int(fp)-6 : -100;
                const bool star=grade>=4 ? f%30u<24u : grade>=3 && f%90u<20u, star_big=star && (grade>=4 ? (f>>3)&1u : f%90u>=6u && f%90u<14u);
                for(int x=0;x<width;++x,tx+=dx,++o){
                    u16 w=0;
                    bool shadow=false;
                    const bool inner=unsigned(y-kEmblemY)<unsigned(kEmblemH) && unsigned(x-kEmblemX)<unsigned(kEmblemW);
                    if(inner){   // source column x lands mirrored on screen when flipped: keep the emblem readable
                        const int ex=dx<0 ? kEmblemW-1-(x-kEmblemX) : x-kEmblemX;
                        const int key=emblem_key_index(dma_emblem[y-kEmblemY][ex]);
                        w=key<0 ? dma_emblem_back : dma_emblem_pen[std::size_t(key)];
                    }else if(const u8 p=px(o)){ w=u16(pal|p); shadow=shadow_pixel(o); }
                    if(dma_capture_slot>=0 && x<kEmblemIcon) icon_capture[(std::size_t(dma_capture_slot)*kEmblemIcon+std::size_t(y))*kEmblemIcon+std::size_t(x)]=w;
                    if(grade>0){
                        const int last=emblem_frame_last(width);   // the framed face, not its drop shadow
                        const int sx=dx<0 ? last-x : x;   // screen-space column within the face
                        if(w && !inner && stripe && dma_glow_red[w&63]) w=stripe==1 ? dma_glow_hot : dma_glow_gold;
                        if(grade>=3 && w && !inner && sx>=0 && sx<=last && y<=last){   // chaser lights on the outer two-pixel ring
                            const int n=last+1;
                            int t=-1;
                            if(y<=1) t=sx; else if(sx>=last-1) t=n+y; else if(y>=last-1) t=2*n+(last-sx); else if(sx<=1) t=3*n+(last-y);
                            if(grade>=4){   // Ultra: a racing double chaser in gold and hot orange, and a frame-wide strobe
                                if(t>=0 && (u32(t)+f)%6u<2u) w=((f>>2)&1u) ? dma_glow_hot : dma_glow_gold;
                                else if(((f>>2)&3u)==0u) w=dma_glow_bright[w&63];
                            }else if(t>=0 && (u32(t)+f/2u)%12u<2u) w=dma_glow_gold;
                        }
                        if(w && sx+y==band) w=dma_glow_bright[w&63];   // one-pixel glint streak
                        const int cx=sx-(last-2), cy=y-1;
                        if(star && ((cx==0 && std::abs(cy)<=1) || (cy==0 && std::abs(cx)<=1) ||
                                    (star_big && ((cx==0 && cy==2) || (cy==0 && std::abs(cx)==2)))))
                            w=(cx==0 && cy==0) ? dma_glow_peach : dma_glow_gold;
                    }
                    if(w)put(w,shadow,true);
                }
                break;
            }
            if (!cov_px && !tint && !tag_px && dma_capture_slot < 0 && clip_x0 == 0 && clip_x1 == int(vw) - 1) {
                if (width > 0 && u64(o) + u64(width) <= gfx_size) {
                    const u8* const src_row = gfx_px + o;
                    if (dx == 1 && xpos >= 0 && xpos + width <= txmask + 1) {
                        u16* const d = dest + xpos;
                        int x = 0;
#if STV_HAS_SSE2
                        const __m128i v_zero = _mm_setzero_si128();
                        const __m128i v_pal = _mm_set1_epi16(short(pal));
                        for (; x + 8 <= width; x += 8) {
                            const __m128i p8 = _mm_loadl_epi64(reinterpret_cast<const __m128i*>(src_row + x));
                            const __m128i v_z8 = _mm_cmpeq_epi8(p8, v_zero);
                            const int zmask = _mm_movemask_epi8(v_z8) & 0xff;
                            if (zmask == 0xff) continue;
                            const __m128i v_w = _mm_or_si128(v_pal, _mm_unpacklo_epi8(p8, v_zero));
                            if (zmask == 0) {
                                _mm_storeu_si128(reinterpret_cast<__m128i*>(d + x), v_w);
                            } else {
                                const __m128i v_z16 = _mm_unpacklo_epi8(v_z8, v_z8);
                                const __m128i old = _mm_loadu_si128(reinterpret_cast<const __m128i*>(d + x));
                                _mm_storeu_si128(reinterpret_cast<__m128i*>(d + x),
                                                 _mm_or_si128(_mm_and_si128(old, v_z16), _mm_andnot_si128(v_z16, v_w)));
                            }
                        }
#endif
                        for (; x < width; ++x)
                            if (const u8 p = src_row[x]) d[x] = u16(pal | p);
                    } else {
                        for (int x = 0; x < width; ++x, tx += dx)
                            if (const u8 p = src_row[x]) dest[tx & txmask] = u16(pal | p);
                    }
                } else {
                    for (int x = 0; x < width; ++x, tx += dx, ++o)
                        if (const u8 p = px(o)) dest[tx & txmask] = u16(pal | p);
                }
                break;
            }
            if (dma_capture_slot < 0 && width > 0) {
                // The common world sprite (enemies, players, companions, shots): the row neither wraps
                // the page nor leaves the art, so every buffer is addressed directly. Each drawn pixel
                // gets exactly the stores of put(pal|p, shadow) below; clipped columns are skipped
                // as put skips them.
                const int lo = dx > 0 ? xpos : xpos - (width - 1);
                if (lo >= 0 && lo + width - 1 <= txmask && u64(o) + u64(width) <= gfx_size) {
                    int i0 = 0, i1 = width;   // source columns inside the side clip
                    if (dx > 0) { i0 = std::max(0, clip_x0 - xpos); i1 = std::min(width, clip_x1 - xpos + 1); }
                    else { i0 = std::max(0, xpos - clip_x1); i1 = std::min(width, xpos - clip_x0 + 1); }
                    const u8* STV_RESTRICT const src_row = gfx_px + o;
                    const u8* const shadow_row = atlas_px && u64(o) + u64(width) <= atlas_size ? atlas_px + o : nullptr;
                    const bool hide_blasts = hide_stock_blasts;
                    int i = i0;
#if STV_HAS_SSE2
                    if (cov_px && tag_px && depth_px && (!atlas_px || shadow_row != nullptr || o >= atlas_size)) {
                        const __m128i v_zero = _mm_setzero_si128();
                        const __m128i v_pal = _mm_set1_epi16(short(pal));
                        const __m128i v_fg = _mm_set1_epi8(char(foreground));
                        const __m128i v_tag = _mm_set1_epi16(short(object_tag));
                        const __m128i v_depth = _mm_set1_epi32(object_depth);
                        const __m128i v_sh = _mm_set1_epi8(char(sprite_shadows::Shadow));
                        for (; i + 8 <= i1; i += 8) {
                            const __m128i p8 = _mm_loadl_epi64(reinterpret_cast<const __m128i*>(src_row + i));
                            const __m128i v_z8_raw = _mm_cmpeq_epi8(p8, v_zero);
                            const int zmask = _mm_movemask_epi8(v_z8_raw) & 0xff;
                            if (zmask == 0xff) continue;
                            int smask = 0;
                            if (shadow_row) {
                                const __m128i s8 = _mm_loadl_epi64(reinterpret_cast<const __m128i*>(shadow_row + i));
                                smask = (_mm_movemask_epi8(_mm_cmpeq_epi8(s8, v_sh)) & 0xff) & ~zmask;
                            }
                            if (smask == 0) {
                                const int x_lo = dx > 0 ? (xpos + i) : (xpos - i - 7);
                                const usize cell_lo = row + usize(x_lo);
                                __m128i v_w;
                                if (!tint) {
                                    v_w = _mm_or_si128(v_pal, _mm_unpacklo_epi8(p8, v_zero));
                                } else {
                                    alignas(16) u16 tw[8];
                                    for (int k = 0; k < 8; ++k) {
                                        const u8 p = src_row[i + k];
                                        if (p) {
                                            if (!tint_seen[p]) { tint_seen[p] = 1; tint_pen[p] = variant_pen(u16(pal | p), tint); }
                                            tw[k] = tint_pen[p];
                                        } else {
                                            tw[k] = 0;
                                        }
                                    }
                                    v_w = _mm_load_si128(reinterpret_cast<const __m128i*>(tw));
                                }
                                if (dx < 0) {
                                    v_w = _mm_shufflelo_epi16(v_w, _MM_SHUFFLE(0, 1, 2, 3));
                                    v_w = _mm_shufflehi_epi16(v_w, _MM_SHUFFLE(0, 1, 2, 3));
                                    v_w = _mm_shuffle_epi32(v_w, _MM_SHUFFLE(1, 0, 3, 2));
                                }
                                if (zmask == 0) {
                                    _mm_storeu_si128(reinterpret_cast<__m128i*>(dest + x_lo), v_w);
                                    _mm_storel_epi64(reinterpret_cast<__m128i*>(cov_px + cell_lo), v_fg);
                                    _mm_storeu_si128(reinterpret_cast<__m128i*>(under_px + cell_lo), v_zero);
                                    _mm_storeu_si128(reinterpret_cast<__m128i*>(tag_px + cell_lo), v_tag);
                                    if (!object_tag) _mm_storeu_si128(reinterpret_cast<__m128i*>(back_px + cell_lo), v_w);
                                    _mm_storeu_si128(reinterpret_cast<__m128i*>(depth_px + cell_lo), v_depth);
                                    _mm_storeu_si128(reinterpret_cast<__m128i*>(depth_px + cell_lo + 4), v_depth);
                                } else {
                                    __m128i v_z16 = _mm_unpacklo_epi8(v_z8_raw, v_z8_raw);
                                    __m128i v_z8 = v_z8_raw;
                                    if (dx < 0) {
                                        v_z16 = _mm_shufflelo_epi16(v_z16, _MM_SHUFFLE(0, 1, 2, 3));
                                        v_z16 = _mm_shufflehi_epi16(v_z16, _MM_SHUFFLE(0, 1, 2, 3));
                                        v_z16 = _mm_shuffle_epi32(v_z16, _MM_SHUFFLE(1, 0, 3, 2));
                                        v_z8 = _mm_packs_epi16(v_z16, v_zero);
                                    }
                                    auto blend16 = [&](u16* ptr, __m128i val) {
                                        const __m128i old = _mm_loadu_si128(reinterpret_cast<const __m128i*>(ptr));
                                        _mm_storeu_si128(reinterpret_cast<__m128i*>(ptr),
                                                         _mm_or_si128(_mm_and_si128(old, v_z16), _mm_andnot_si128(v_z16, val)));
                                    };
                                    blend16(dest + x_lo, v_w);
                                    {
                                        const __m128i old_c = _mm_loadl_epi64(reinterpret_cast<const __m128i*>(cov_px + cell_lo));
                                        _mm_storel_epi64(reinterpret_cast<__m128i*>(cov_px + cell_lo),
                                                         _mm_or_si128(_mm_and_si128(old_c, v_z8), _mm_andnot_si128(v_z8, v_fg)));
                                    }
                                    {
                                        const __m128i old_u = _mm_loadu_si128(reinterpret_cast<const __m128i*>(under_px + cell_lo));
                                        _mm_storeu_si128(reinterpret_cast<__m128i*>(under_px + cell_lo), _mm_and_si128(old_u, v_z16));
                                    }
                                    blend16(tag_px + cell_lo, v_tag);
                                    if (!object_tag) blend16(back_px + cell_lo, v_w);
                                    {
                                        const __m128i v_z32_lo = _mm_unpacklo_epi16(v_z16, v_z16);
                                        const __m128i v_z32_hi = _mm_unpackhi_epi16(v_z16, v_z16);
                                        const __m128i old_d0 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(depth_px + cell_lo));
                                        const __m128i old_d1 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(depth_px + cell_lo + 4));
                                        _mm_storeu_si128(reinterpret_cast<__m128i*>(depth_px + cell_lo),
                                                         _mm_or_si128(_mm_and_si128(old_d0, v_z32_lo), _mm_andnot_si128(v_z32_lo, v_depth)));
                                        _mm_storeu_si128(reinterpret_cast<__m128i*>(depth_px + cell_lo + 4),
                                                         _mm_or_si128(_mm_and_si128(old_d1, v_z32_hi), _mm_andnot_si128(v_z32_hi, v_depth)));
                                    }
                                }
                                continue;
                            }
                            for (int k = i; k < i + 8; ++k) {
                                const u8 p = src_row[k];
                                if (!p) continue;
                                const int x = xpos + k * dx;
                                const usize cell = row + usize(x);
                                u16 w = u16(pal | p);
                                if (tint) {
                                    if (!tint_seen[p]) { tint_seen[p] = 1; tint_pen[p] = variant_pen(w, tint); }
                                    w = tint_pen[p];
                                }
                                const bool blob = shadow_row[k] == sprite_shadows::Shadow;
                                u16& under = under_px[cell];
                                if (!blob) under = 0;
                                else if (!under) {
                                    const bool over_hidden_blast = hide_blasts && (tag_px[cell] & blast_tag_bit);
                                    under = has_shadow_underlay | (over_hidden_blast ? display_pen(back_px[cell]) : u16(display_pen(dest[x]) | (u16(cov_px[cell]) << 12)));
                                }
                                cov_px[cell] = foreground;
                                dest[x] = w;
                                tag_px[cell] = object_tag;
                                if (!object_tag) back_px[cell] = w;
                                if (!blob) depth_px[cell] = object_depth;
                            }
                        }
                    }
#endif
                    for (; i < i1; ++i) {
                        const u8 p = src_row[i];
                        if (!p) continue;
                        const int x = xpos + i * dx;
                        const usize cell = row + usize(x);
                        const u16 v = u16(pal | p);
                        const bool blob = shadow_row ? shadow_row[i] == sprite_shadows::Shadow : shadow_pixel(o + u32(i));
                        if (cov_px) {
                            u16& under = under_px[cell];
                            if (!blob) under = 0;
                            else if (!under) {
                                const bool over_hidden_blast = hide_blasts && tag_px && (tag_px[cell] & blast_tag_bit);
                                under = has_shadow_underlay | (over_hidden_blast ? display_pen(back_px[cell]) : u16(display_pen(dest[x]) | (u16(cov_px[cell]) << 12)));
                            }
                            cov_px[cell] = foreground;
                        }
                        u16 w = v;
                        if (tint) {   // one palette search per colour of this draw, not per pixel
                            if (!tint_seen[p]) { tint_seen[p] = 1; tint_pen[p] = variant_pen(v, tint); }
                            w = tint_pen[p];
                        }
                        dest[x] = w;
                        if (tag_px) {
                            tag_px[cell] = object_tag;
                            if (!object_tag) back_px[cell] = w;
                        }
                        if (depth_px && !blob) depth_px[cell] = object_depth;
                    }
                    break;
                }
            }
            for(int x=0;x<width;++x,tx+=dx,++o){
                const u8 p=px(o);
                if(dma_capture_slot>=0 && x<kEmblemIcon) icon_capture[(std::size_t(dma_capture_slot)*kEmblemIcon+std::size_t(y))*kEmblemIcon+std::size_t(x)]=p ? u16(pal|p) : 0;
                if(p)put(u16(pal|p),shadow_pixel(o));
            }
            break;
        case 0x03: for (int x = 0; x < width; ++x, tx += dx,++o) put(u16(pal | px(o)),shadow_pixel(o)); break;
        case 0x04: case 0x05: for (int x = 0; x < width; ++x, tx += dx) if (px(o++) == 0) put(color); break;
        case 0x06: case 0x07: for (int x = 0; x < width; ++x, tx += dx,++o) { u8 p = px(o); put(p == 0 ? color : u16(pal | p),shadow_pixel(o)); } break;
        case 0x08: case 0x0a:
            if (width > 0) {
                const int lo = dx > 0 ? xpos : xpos - (width - 1);
                if (lo >= 0 && lo + width - 1 <= txmask && u64(o) + u64(width) <= gfx_size) {
                    int i0 = 0, i1 = width;
                    if (dx > 0) { i0 = std::max(0, clip_x0 - xpos); i1 = std::min(width, clip_x1 - xpos + 1); }
                    else { i0 = std::max(0, xpos - clip_x1); i1 = std::min(width, xpos - clip_x0 + 1); }
                    const u8* STV_RESTRICT const src_row = gfx_px + o;
                    const u8* const shadow_row = atlas_px && u64(o) + u64(width) <= atlas_size ? atlas_px + o : nullptr;
                    const bool hide_blasts = hide_stock_blasts;
                    int i = i0;
#if STV_HAS_SSE2
                    if (!cov_px && !tag_px && !depth_px) {
                        const __m128i v_zero = _mm_setzero_si128();
                        const __m128i v_w = _mm_set1_epi16(short(solid_color));
                        for (; i + 8 <= i1; i += 8) {
                            const __m128i p8 = _mm_loadl_epi64(reinterpret_cast<const __m128i*>(src_row + i));
                            const __m128i v_z8_raw = _mm_cmpeq_epi8(p8, v_zero);
                            const int zmask = _mm_movemask_epi8(v_z8_raw) & 0xff;
                            if (zmask == 0xff) continue;
                            const int x_lo = dx > 0 ? (xpos + i) : (xpos - i - 7);
                            if (zmask == 0) {
                                _mm_storeu_si128(reinterpret_cast<__m128i*>(dest + x_lo), v_w);
                            } else {
                                __m128i v_z16 = _mm_unpacklo_epi8(v_z8_raw, v_z8_raw);
                                if (dx < 0) {
                                    v_z16 = _mm_shufflelo_epi16(v_z16, _MM_SHUFFLE(0, 1, 2, 3));
                                    v_z16 = _mm_shufflehi_epi16(v_z16, _MM_SHUFFLE(0, 1, 2, 3));
                                    v_z16 = _mm_shuffle_epi32(v_z16, _MM_SHUFFLE(1, 0, 3, 2));
                                }
                                const __m128i old = _mm_loadu_si128(reinterpret_cast<const __m128i*>(dest + x_lo));
                                _mm_storeu_si128(reinterpret_cast<__m128i*>(dest + x_lo),
                                                 _mm_or_si128(_mm_and_si128(old, v_z16), _mm_andnot_si128(v_z16, v_w)));
                            }
                        }
                    } else if (cov_px && tag_px && depth_px && (!atlas_px || shadow_row != nullptr || o >= atlas_size)) {
                        const __m128i v_zero = _mm_setzero_si128();
                        const __m128i v_w = _mm_set1_epi16(short(solid_color));
                        const __m128i v_fg = _mm_set1_epi8(char(foreground));
                        const __m128i v_tag = _mm_set1_epi16(short(object_tag));
                        const __m128i v_depth = _mm_set1_epi32(object_depth);
                        const __m128i v_sh = _mm_set1_epi8(char(sprite_shadows::Shadow));
                        for (; i + 8 <= i1; i += 8) {
                            const __m128i p8 = _mm_loadl_epi64(reinterpret_cast<const __m128i*>(src_row + i));
                            const __m128i v_z8_raw = _mm_cmpeq_epi8(p8, v_zero);
                            const int zmask = _mm_movemask_epi8(v_z8_raw) & 0xff;
                            if (zmask == 0xff) continue;
                            int smask = 0;
                            if (shadow_row) {
                                const __m128i s8 = _mm_loadl_epi64(reinterpret_cast<const __m128i*>(shadow_row + i));
                                smask = (_mm_movemask_epi8(_mm_cmpeq_epi8(s8, v_sh)) & 0xff) & ~zmask;
                            }
                            if (smask == 0) {
                                const int x_lo = dx > 0 ? (xpos + i) : (xpos - i - 7);
                                const usize cell_lo = row + usize(x_lo);
                                if (zmask == 0) {
                                    _mm_storeu_si128(reinterpret_cast<__m128i*>(dest + x_lo), v_w);
                                    _mm_storel_epi64(reinterpret_cast<__m128i*>(cov_px + cell_lo), v_fg);
                                    _mm_storeu_si128(reinterpret_cast<__m128i*>(under_px + cell_lo), v_zero);
                                    _mm_storeu_si128(reinterpret_cast<__m128i*>(tag_px + cell_lo), v_tag);
                                    if (!object_tag) _mm_storeu_si128(reinterpret_cast<__m128i*>(back_px + cell_lo), v_w);
                                    _mm_storeu_si128(reinterpret_cast<__m128i*>(depth_px + cell_lo), v_depth);
                                    _mm_storeu_si128(reinterpret_cast<__m128i*>(depth_px + cell_lo + 4), v_depth);
                                } else {
                                    __m128i v_z16 = _mm_unpacklo_epi8(v_z8_raw, v_z8_raw);
                                    __m128i v_z8 = v_z8_raw;
                                    if (dx < 0) {
                                        v_z16 = _mm_shufflelo_epi16(v_z16, _MM_SHUFFLE(0, 1, 2, 3));
                                        v_z16 = _mm_shufflehi_epi16(v_z16, _MM_SHUFFLE(0, 1, 2, 3));
                                        v_z16 = _mm_shuffle_epi32(v_z16, _MM_SHUFFLE(1, 0, 3, 2));
                                        v_z8 = _mm_packs_epi16(v_z16, v_zero);
                                    }
                                    auto blend16 = [&](u16* ptr, __m128i val) {
                                        const __m128i old = _mm_loadu_si128(reinterpret_cast<const __m128i*>(ptr));
                                        _mm_storeu_si128(reinterpret_cast<__m128i*>(ptr),
                                                         _mm_or_si128(_mm_and_si128(old, v_z16), _mm_andnot_si128(v_z16, val)));
                                    };
                                    blend16(dest + x_lo, v_w);
                                    {
                                        const __m128i old_c = _mm_loadl_epi64(reinterpret_cast<const __m128i*>(cov_px + cell_lo));
                                        _mm_storel_epi64(reinterpret_cast<__m128i*>(cov_px + cell_lo),
                                                         _mm_or_si128(_mm_and_si128(old_c, v_z8), _mm_andnot_si128(v_z8, v_fg)));
                                    }
                                    {
                                        const __m128i old_u = _mm_loadu_si128(reinterpret_cast<const __m128i*>(under_px + cell_lo));
                                        _mm_storeu_si128(reinterpret_cast<__m128i*>(under_px + cell_lo), _mm_and_si128(old_u, v_z16));
                                    }
                                    blend16(tag_px + cell_lo, v_tag);
                                    if (!object_tag) blend16(back_px + cell_lo, v_w);
                                    {
                                        const __m128i v_z32_lo = _mm_unpacklo_epi16(v_z16, v_z16);
                                        const __m128i v_z32_hi = _mm_unpackhi_epi16(v_z16, v_z16);
                                        const __m128i old_d0 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(depth_px + cell_lo));
                                        const __m128i old_d1 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(depth_px + cell_lo + 4));
                                        _mm_storeu_si128(reinterpret_cast<__m128i*>(depth_px + cell_lo),
                                                         _mm_or_si128(_mm_and_si128(old_d0, v_z32_lo), _mm_andnot_si128(v_z32_lo, v_depth)));
                                        _mm_storeu_si128(reinterpret_cast<__m128i*>(depth_px + cell_lo + 4),
                                                         _mm_or_si128(_mm_and_si128(old_d1, v_z32_hi), _mm_andnot_si128(v_z32_hi, v_depth)));
                                    }
                                }
                                continue;
                            }
                            for (int k = i; k < i + 8; ++k) {
                                if (!src_row[k]) continue;
                                const int x = xpos + k * dx;
                                const usize cell = row + usize(x);
                                const bool blob = shadow_row[k] == sprite_shadows::Shadow;
                                u16& under = under_px[cell];
                                if (!blob) under = 0;
                                else if (!under) {
                                    const bool over_hidden_blast = hide_blasts && (tag_px[cell] & blast_tag_bit);
                                    under = has_shadow_underlay | (over_hidden_blast ? display_pen(back_px[cell]) : u16(display_pen(dest[x]) | (u16(cov_px[cell]) << 12)));
                                }
                                cov_px[cell] = foreground;
                                dest[x] = solid_color;
                                tag_px[cell] = object_tag;
                                if (!object_tag) back_px[cell] = solid_color;
                                if (!blob) depth_px[cell] = object_depth;
                            }
                        }
                    }
#endif
                    for (; i < i1; ++i) {
                        if (!src_row[i]) continue;
                        const int x = xpos + i * dx;
                        const usize cell = row + usize(x);
                        const bool blob = shadow_row ? shadow_row[i] == sprite_shadows::Shadow : shadow_pixel(o + u32(i));
                        if (cov_px) {
                            u16& under = under_px[cell];
                            if (!blob) under = 0;
                            else if (!under) {
                                const bool over_hidden_blast = hide_blasts && tag_px && (tag_px[cell] & blast_tag_bit);
                                under = has_shadow_underlay | (over_hidden_blast ? display_pen(back_px[cell]) : u16(display_pen(dest[x]) | (u16(cov_px[cell]) << 12)));
                            }
                            cov_px[cell] = foreground;
                        }
                        dest[x] = solid_color;
                        if (tag_px) {
                            tag_px[cell] = object_tag;
                            if (!object_tag) back_px[cell] = solid_color;
                        }
                        if (depth_px && !blob) depth_px[cell] = object_depth;
                    }
                    break;
                }
            }
            for (int x = 0; x < width; ++x, tx += dx, ++o) { u8 p = px(o); if (p) put(solid_color, shadow_pixel(o), true); }
            break;
        case 0x09: case 0x0b: for (int x = 0; x < width; ++x, tx += dx,++o) { u8 p = px(o); put(p != 0 ? color : u16(pal | p),shadow_pixel(o)); } break;
        default:
            if (width > 0) {
                const int lo = dx > 0 ? xpos : xpos - (width - 1);
                if (lo >= 0 && lo + width - 1 <= txmask) {
                    const int x0 = std::max(lo, clip_x0);
                    const int x1 = std::min(lo + width - 1, clip_x1);
                    if (x0 <= x1) {
                        const usize n = usize(x1 - x0 + 1);
                        const usize cell0 = row + usize(x0);
#if STV_HAS_SSE2
                        const __m128i v_w = _mm_set1_epi16(short(solid_color));
                        usize k = 0;
                        for (; k + 8 <= n; k += 8) _mm_storeu_si128(reinterpret_cast<__m128i*>(dest + x0 + k), v_w);
                        for (; k < n; ++k) dest[x0 + k] = solid_color;
#else
                        std::fill_n(dest + x0, n, solid_color);
#endif
                        if (cov_px) {
                            std::memset(cov_px + cell0, foreground, n);
                            zero_u16(under_px + cell0, n);
                        }
                        if (tag_px) {
                            if (!object_tag) {
                                zero_u16(tag_px + cell0, n);
                                std::memcpy(back_px + cell0, dest + x0, n * sizeof(u16));
                            } else {
#if STV_HAS_SSE2
                                const __m128i v_tag = _mm_set1_epi16(short(object_tag));
                                usize k2 = 0;
                                for (; k2 + 8 <= n; k2 += 8) _mm_storeu_si128(reinterpret_cast<__m128i*>(tag_px + cell0 + k2), v_tag);
                                for (; k2 < n; ++k2) tag_px[cell0 + k2] = object_tag;
#else
                                std::fill_n(tag_px + cell0, n, object_tag);
#endif
                            }
                        }
                        if (depth_px) fill_s32(depth_px + cell0, n, object_depth);
                    }
                    break;
                }
            }
            for (int x = 0; x < width; ++x, tx += dx) put(solid_color, false, true);
            break;
        }
    }
    if(command==0x02 && dma_emblem && dma_emblem_grade>=1){
        // Floor show by tier, from the frame count alone (every build and replay draws the same
        // frames). Each tier keeps everything below it and adds more, so a better prize looks
        // more spectacular from across the arena:
        //  1 Normal:   a slow sparkle rising off the item;
        //  2 Strong:   a breathing halo round the box, four embers floating up, one orbiting spark;
        //  3 Powerful: a spark fountain bursting off the item, two comets with long trails orbiting,
        //              lock-on brackets;
        //  4 Ultra:    a rotating starburst of light rays, a big fountain, three counter-rotating
        //              comets, racing brackets, a thick pillar of light and a floor shockwave.
        const u32 f=u32(frame_number);
        const int grade=dma_emblem_grade;
        const int left=dx<0 ? xpos-(width-1) : xpos;
        const auto mote=[&](int mx,int my,u16 v){
            const int x=left+mx, yy=ypos+my;
            if(x<0 || x>txmask || yy<0 || yy>0x1ff)return;
            const auto cell=usize(yy)*vram_w+usize(x);
            if(track_pres && !sprite_coverage.empty() && sprite_coverage[cell]==overlay_ink)return;
            if(track_pres && !sprite_coverage.empty()){ shadow_underlay[cell]=0; sprite_coverage[cell]=foreground; }
            vram[cell]=v;
            if(track_pres && !vram_tag.empty()){ vram_tag[cell]=dma_object_tag; if(!dma_object_tag)vram_back[cell]=v; }
            if(track_pres && !vram_depth.empty()) vram_depth[cell]=object_depth;
        };
        // Effects frame the 16x16 face of a retail 20x19 icon box, not its drop shadow.
        const int face=emblem_frame_last(width)+1, fx0=dx<0 ? width-face : 0, fx1=fx0+face-1, fy1=face-1;
        const auto inside=[&](int mx,int my){ return mx>=fx0 && mx<=fx1 && my>=0 && my<=fy1; };
        const auto glow=[&](int mx,int my,u16 v){ if(!inside(mx,my)) mote(mx,my,v); };   // never over the item
        static constexpr int kCos32[32]={100,98,92,83,71,56,38,20,0,-20,-38,-56,-71,-83,-92,-98,
                                         -100,-98,-92,-83,-71,-56,-38,-20,0,20,38,56,71,83,92,98};
        const auto ring=[&](int i,int rx,int ry,int ccx,int ccy,u16 v){
            glow(ccx+kCos32[i&31]*rx/100,ccy+kCos32[(i+24)&31]*ry/100,v);
        };
        const int ccx=fx0+face/2, ccy=face/2;
        // Ultra: eight light rays rotating slowly behind the box, dashes running outward.
        if(grade>=4){
            for(int k=0;k<8;++k){
                const int a=k*4+int(f/6u);
                for(int r=12;r<=24;++r){
                    if(((u32(r)+f/2u)%4u)==0u)continue;
                    const u16 v=r<16 ? dma_glow_white : (k&1) ? dma_glow_tint : dma_glow_gold;
                    glow(ccx+kCos32[a&31]*r/100,ccy+kCos32[(a+24)&31]*r/100,v);
                }
            }
        }
        // Strong+: a halo hugging the box that breathes out and back.
        if(grade>=2){
            static constexpr u8 breathe[8]={0,1,2,2,1,0,0,0};
            const int d=1+int(breathe[(f>>2)&7]);
            const u16 v=((f>>3)&1u) ? dma_glow_tint : dma_glow_gold;
            for(int x=fx0-d;x<=fx1+d;++x){ if(((x+int(f/2u))&1)==0){ glow(x,-d,v); glow(x,fy1+d,v);} }
            for(int y=-d;y<=fy1+d;++y){ if(((y+int(f/2u))&1)==0){ glow(fx0-d,y,v); glow(fx1+d,y,v);} }
        }
        // Rising sparkles (all tiers): 1 / 4 / 6 / 10 of them, staggered 56-frame lives, a dot,
        // then a plus, then a fading dot, drifting up from the box.
        {
            const u32 motes=grade>=4 ? 10u : grade>=3 ? 6u : grade>=2 ? 4u : 1u;
            const u32 life_len=grade>=2 ? 56u : 90u, stagger=life_len/motes;
            for(u32 i=0;i<motes;++i){
                const u32 age=(f+i*stagger)%life_len, life=(f+i*stagger)/life_len;
                if(grade==1 && age>=48u)continue;
                const u32 hsh=(life*6u+i+1u)*2654435761u;
                const int sx=fx0-3+int(hsh%u32(face+6)), sy=face/2-int(age/2u)-2;
                const bool plus=age>=12u && age<30u;
                const u16 core=age<12u ? dma_glow_white : age<30u ? dma_glow_gold : dma_glow_hot;
                glow(sx,sy,core);
                if(plus){ glow(sx-1,sy,dma_glow_gold); glow(sx+1,sy,dma_glow_gold); glow(sx,sy-1,dma_glow_gold); glow(sx,sy+1,dma_glow_gold); }
            }
        }
        // Powerful+: a spark fountain. Each spark is launched from the box top on its own
        // 40-frame cycle, flies out and up, arcs down under gravity and cools white -> gold ->
        // orange -> red, with a one-pixel trail.
        if(grade>=3){
            const u32 sparks=grade>=4 ? 16u : 8u;
            for(u32 i=0;i<sparks;++i){
                const u32 cyc=40u, t=(f+i*cyc/sparks)%cyc, n=(f+i*cyc/sparks)/cyc;
                const u32 hsh=(n*31u+i*7u+1u)*2654435761u;
                const int vx=int((hsh>>8)%9u)-4, vy=-(int((hsh>>13)%3u)+(grade>=4 ? 4 : 3));
                const int x0=ccx+int((hsh>>18)%5u)-2, y0=0;
                const auto pos=[&](int tt,int& px,int& py){ px=x0+vx*tt/4; py=y0+vy*tt/2+tt*tt/16; };
                int px,py,qx,qy; pos(int(t),px,py); pos(int(t)>1 ? int(t)-2 : 0,qx,qy);
                const u16 v=t<6u ? dma_glow_white : t<16u ? dma_glow_gold : t<28u ? dma_glow_hot : dma_glow_tint;
                if(t>0u && (t<34u || (f&1u))){ glow(qx,qy,dma_glow_hot); glow(px,py,v); }
            }
        }
        // Orbiters: Strong one slow spark, Powerful two comets, Ultra three counter-rotating comets.
        {
            const int orbiters=grade>=4 ? 3 : grade>=3 ? 2 : grade>=2 ? 1 : 0, trail=grade>=3 ? 5 : 0;
            const int orx=grade>=4 ? 16 : 14, ory=grade>=4 ? 14 : 13;
            const int pos=grade>=4 ? int(f) : grade>=3 ? int(f*2u/3u) : int(f/3u);
            for(int j=0;j<orbiters;++j){
                const int sgn=(grade>=4 && (j&1)) ? -1 : 1;
                const int head=sgn*pos+j*32/std::max(1,orbiters);
                for(int t=trail;t>=0;--t){
                    const u16 v=t==0 ? (((f>>2)+u32(j))&1u ? dma_glow_white : dma_glow_tint) : t<=2 ? dma_glow_gold : dma_glow_hot;
                    if(t>=4 && (f&1u))continue;
                    ring(head-sgn*t,orx,ory,ccx,ccy,v);
                }
            }
        }
        // Lock-on brackets: Powerful breathes in gold, Ultra races hot/gold.
        if(grade>=3){
            static constexpr u8 breathe[8]={0,0,1,2,2,1,0,0};
            const int d=4+(grade>=4 ? int(breathe[(f>>1)&7]) : int(breathe[(f>>2)&7]));
            const u16 v=grade>=4 ? (((f>>3)&1u) ? dma_glow_hot : dma_glow_gold) : dma_glow_gold;
            const int x0=fx0-d, y0=-d, x1=fx1+d, y1=fy1+d;
            for(int k=0;k<4;++k){
                glow(x0+k,y0,v); glow(x0,y0+k,v); glow(x1-k,y0,v); glow(x1,y0+k,v);
                glow(x0+k,y1,v); glow(x0,y1-k,v); glow(x1-k,y1,v); glow(x1,y1-k,v);
            }
        }
        if(grade>=4){
            // Pillar of light: three columns of rising dashes, white core, gold and the item's colour.
            for(int y=-2;y>=-34;--y){
                const u32 up=u32(-y);
                if(up>=30u-((f>>3)&3u))continue;
                if((up+f)%5u<3u) glow(ccx,y,up<10u ? dma_glow_white : dma_glow_gold);
                if((up+f+2u)%6u<2u){ glow(ccx-1,y,dma_glow_tint); glow(ccx+1,y,dma_glow_tint); }
                if((up*7u+f)%13u==0u){ glow(ccx-2,y,dma_glow_gold); }
                if((up*5u+f+3u)%11u==0u){ glow(ccx+2,y,dma_glow_gold); }
            }
            // Floor shockwave: a flat ring grows out from under the icon every 48 frames.
            const u32 a=f%48u;
            if(a<26u){
                const int rx=10+int(a), ry=3+int(a)/3;
                const u16 v=a<8u ? dma_glow_white : a<16u ? dma_glow_gold : dma_glow_hot;
                for(int i=0;i<32;++i) if(a<18u || ((i+int(f))&1)) ring(i,rx,ry,ccx,fy1,v);
            }
        }
    }
    dma_tint=0;
    dma_object_tag=0;
    dma_object_depth=kDepthBackground;
    if(dma_capture_slot>=0){
        icon_capture_ok[std::size_t(dma_capture_slot)]=1;
        icon_page_x[std::size_t(dma_capture_slot)]=xpos;
        icon_page_y[std::size_t(dma_capture_slot)]=ypos;
    }
    dma_capture_slot=-1;
}

// ---------------------------------------------------------------- TMS34010 I/O registers
u16 Machine::io_read(u32 idx) {
    switch (idx) {
    case HCOUNT_R: {
        u16 v;
        if (replay && replay->hcount(v)) { if (on_hcount_read) on_hcount_read(v); return v; }
        int result = hpos_at(now_ps());
        const int total = io[HTOTAL] + 1;
        result = result * total / SCREEN_W;
        result += io[HEBLNK];
        if (result > total) result -= total;
        if (on_hcount_read) on_hcount_read(u16(result));
        return u16(result);
    }
    case REFCNT: return u16((c.cyc / 16) & 0xfffc);
    case INTPEND: {
        u16 r = io[INTPEND];
        // MAME: DI reported early when the display interrupt line is imminent
        if (io[VCOUNT_R] + 1 == io[DPYINT] && s64(scan_next_ps - now_ps()) < 600000) r |= INT_DI;
        return r;
    }
    default: return io[idx & 31];
    }
}

void Machine::io_write(u32 idx, u16 data) {
    idx &= 31;
    const u16 old = io[idx];
    io[idx] = data;
    switch (idx) {
    case PSIZE:
        switch (data) { case 2: pixelshift = 1; break; case 4: pixelshift = 2; break; case 8: pixelshift = 3; break;
                        case 0x10: pixelshift = 4; break; default: pixelshift = 0; }
        break;
    case HSTCTLH:
        if (data & 0x8000) fault("CPU self-halt via HSTCTLH (not modelled)", data);
        if (data & 0x0100) force_boundary();
        break;
    case HSTCTLL: {
        u16 nr = u16((old & 0xff8f) | (data & 0x0070));
        nr |= data & 0x0080;
        nr &= u16(data | ~0x0008);
        io[idx] = nr;
        break;
    }
    case CONVSP: convsp = 1u << (~data & 0x1f); break;
    case CONVDP: convdp = 1u << (~data & 0x1f); break;
    case INTENB: force_boundary(); break;                   // MAME calls check_interrupt()
    case INTPEND:
        io[INTPEND] = old;
        if (!(data & INT_WV)) io[INTPEND] &= ~INT_WV;
        if (!(data & INT_DI)) io[INTPEND] &= ~INT_DI;
        break;
    default: break;
    }
}

// ---------------------------------------------------------------- bus
u16 Machine::rw_slow(u32 a) {
    const u32 w = a >> 4;
    if (a >= 0x01000000u && a < 0x01100000u) return ram[(a - 0x01000000u) >> 4];
    if (a >= PROG_BASE) return prog[(a - PROG_BASE) >> 4];
    if (enhanced && a >= ENHANCED_DATA_BASE && a < ENHANCED_DATA_END) {
        const usize index = (a - ENHANCED_DATA_BASE) >> 4;
        if (index < enhanced_data.size()) return enhanced_data[index];
        fault("read from unprepared native enhancement data", a);
        stop = true;
        return 0;
    }
    if (a < 0x00200000u) {
        const usize off = vidx(usize(w) * 2);
        return videobank_select ? u16((vram[off] & 0x00ff) | (vram[off + 1] << 8))
                                : u16((vram[off] >> 8) | (vram[off + 1] & 0xff00));
    }
    if (a >= 0x01400000u && a < 0x01410000u) return cmos[((a - 0x01400000u) >> 4) + cmos_page];
    if (a >= 0x01800000u && a < 0x01820000u) return palette[(a - 0x01800000u) >> 4];
    if ((a & ~0x00080000u) >= 0x01a00000u && (a & ~0x00080000u) < 0x01a000a0u) return dma[((a & ~0x00080000u) - 0x01a00000u) >> 4];
    if (a >= 0x01c00000u && a < 0x01c00060u) {
        const u32 k = (a - 0x01c00000u) >> 4;
        u16 v = ports[k];
        if (replay) replay->input(a & ~0xfu, v);
        if (on_input_read) on_input_read(a & ~0xfu, v);
        return v;
    }
    if (a >= 0x01c00060u && a < 0x01c00080u) return 0;      // protection_r: no protection data for smashtv
    if (a >= 0x02000000u && a < 0x06000000u) {
        const usize off = usize((a - 0x02000000u) >> 4) * 2;
        return u16(gfx[off] | (gfx[off + 1] << 8));
    }
    if (a >= 0xC0000000u && a < 0xC0000200u) return io_read((a - 0xC0000000u) >> 4);
    fault("read from unmapped address", a);
    return 0;
}

void Machine::ww_slow(u32 a, u16 v) {
    if (a >= 0x01000000u && a < 0x01100000u) {
        auto& dst=ram[(a-0x01000000u)>>4];
        if(on_object && a-object_pool_base<object_slots*object_stride &&
           (a-object_pool_base)%object_stride==0x150 && dst!=v)
            on_object(ObjectEvent::Retag,a-0x150,v);
        const u32 q=a-display_queue_base;
        if(q<display_records*display_record_bits && q%display_record_bits==0){
            const u32 q_idx=q/display_record_bits;
            if(variants_active()){
                // ADDBLOCK stores a BAKBITS pointer in OPLINK and leaves the previous
                // occupant's OID intact; never tag a room tile as an enemy or pickup.
                const u32 node=c.a[0];
                const bool pool_node=node-object_pool_base<object_slots*object_stride && (node-object_pool_base)%object_stride==0;
                const u32 link=pool_node ? (u32(ram[(node+0x160-0x01000000u)>>4]) | (u32(ram[(node+0x170-0x01000000u)>>4])<<16)) : 0u;
                const bool room_tile=pool_node && (link-0x010dadd0u)<10000u;
                variants.queue_node[q_idx]=room_tile ? 0u : node;   // DCLIPL: A0 is the queued object
            }
            if(!display_queue_coverage.empty()){
                // DCLIPL queues A0's clipped image. Its return address identifies
                // OBJLST versus BAKLST even when a transparent image uses bank zero.
                const u32 node=c.a[0], sp=c.sp-0x01000000;
                u8 coverage=0;
                u8 is_blast=0;
                if(node-object_pool_base<object_slots*object_stride && (node-object_pool_base)%object_stride==0 && sp<=0xfffe0){
                    const auto caller=u32(ram[sp>>4]) | (u32(ram[(sp>>4)+1])<<16);
                    const auto field=[&](u32 off){return ram[(node+off-0x01000000)>>4];};
                    const auto oid=field(0x150);
                    const u32 qimg=u32(field(0x130)) | (u32(field(0x140))<<16);
                    is_blast=is_stock_blast_image(qimg) || pictures::wall_flash(qimg) ? 1 :
                             is_stock_gore_image(qimg) && !oid && is_machine_gore(node) ? 1 :
                             is_stock_gore_image(qimg) || (!oid && pictures::torn_snake(qimg)) ? 2 :
                             pictures::shot(oid) || pictures::flame(qimg) || pictures::lightning(qimg) ||
                             (!oid && pictures::wreck(qimg)) ? 3 : 0;   // 3: see pictures
                    // ADDBLOCK stores the tile's BAKBITS pointer in OPLINK.
                    // GETOBJ clears OPLINK but leaves the previous occupant's OID.
                    const u32 link=u32(field(0x160)) | (u32(field(0x170))<<16);
                    const bool roomTile=link-0x010dadd0u<10000u;
                    const bool lives=oid==6 && field(0xf0)==52 && field(0x100)==56;
                    // A prize and its name are part of the panel that shows them, as its digits are.
                    const bool announced=!oid && (pictures::prize(qimg) || pictures::prize_name(qimg)) &&
                                         s16(field(0x90)-ram[(0x01000290u-0x01000000u)>>4])<60;
                    // 0x0707 (SUBTIME) is the digit in the CONTINUE window, drawn over the room like the words around it.
                    const bool scoreObj=lives || oid==0x0702 || oid==0x0703 || oid==0x0704 ||
                                        (oid>=0x070b && oid<=0x070e) || announced;
                    const bool front=!roomTile && !scoreObj && ((caller==0xffe01530 && oid!=6 && ((oid>>8)&63)!=26) ||
                          ((caller==0xffe01370 || caller==0xffe01530) && (oid==2 || oid==3 || (oid>>8)==7)));
                    if(front){
                        const bool overlay=oid==1 || oid==2 || oid==3 || (oid&0x1f00)==0x0700;
                        // SUBRNG1/2 keep their identity through scanout, including the blinking cel.
                        coverage=overlay ? overlay_ink : (oid==0x4103 || oid==0x4104) ? shield_ink : world_ink;
                    }
                    // The strips of the front wall: room tiles 8 to 15 rows high along the bottom of the room
                    // that is entered or shown. Its ledge stands in front of the floor's last rows.
                    if(roomTile && field(0x100)>=8 && field(0x100)<=16){
                        const s16 row=s16(field(0x90));
                        const auto low=[&](u16 top){const int y=s16(row-top);return y>=236 && y<=246;};
                        if(low(ram[(0x010ee090u-0x01000000u)>>4]) || low(ram[(0x01000290u-0x01000000u)>>4]))
                            coverage=front_wall_ink;
                    }
                }
                const bool sprite=coverage && coverage!=front_wall_ink;
                display_queue_torso[q_idx]={sprite?node:0,c.cyc};
                display_queue_coverage[q_idx]=coverage;
                if(q_idx<display_queue_blast.size())display_queue_blast[q_idx]=is_blast;
                s32 q_depth=coverage==overlay_ink ? kDepthHud : coverage==front_wall_ink ? kDepthFrontWall : kDepthBackground;
                if(!queued_positions.empty()){
                    auto& queued=queued_positions[q_idx];
                    queued={};
                    const s16 camx=s16(ram[(0x01000280u-0x01000000u)>>4]),camy=s16(ram[(0x01000290u-0x01000000u)>>4]);
                    if(coverage==world_ink || coverage==shield_ink){
                        // Exact 16.16 fixed-point world animation anchor (OXVAL/OYVAL + OANIOFF):
                        // sub-pixel smooth and immune to animation cel-width shifts.
                        const u32 oxval=u32(ram[(node+0x60-0x01000000u)>>4]) | (u32(ram[(node+0x70-0x01000000u)>>4])<<16);
                        const u32 oyval=u32(ram[(node+0x80-0x01000000u)>>4]) | (u32(ram[(node+0x90-0x01000000u)>>4])<<16);
                        const u32 img=u32(ram[(node+0x130-0x01000000u)>>4]) | (u32(ram[(node+0x140-0x01000000u)>>4])<<16);
                        const u16 w=ram[(node+0xf0-0x01000000u)>>4], h=ram[(node+0x100-0x01000000u)>>4];
                        const u16 flags=ram[(node+0xb0-0x01000000u)>>4];
                        const u16 oid=ram[(node+0x150-0x01000000u)>>4];
                        const int ozpos=int(s16(ram[(node+0xa0-0x01000000u)>>4]));
                        int ax=0, ay=0;
                        if(img && ((img>=PROG_BASE && ((img-PROG_BASE)>>4)+3<prog.size()) ||
                                   (enhanced && img>=ENHANCED_DATA_BASE && img<ENHANCED_DATA_END &&
                                    ((img-ENHANCED_DATA_BASE)>>4)+3<enhanced_data.size()) ||
                                   (img>=0x01000000u && img<0x010fffe0u))){
                            const u32 off=rlong(*this, img+0x20);
                            if(s32(off)<0x02000000){
                                ax=s16(off); ay=s16(off>>16);
                                if(flags&0x10)ax=int(w)-1-ax;
                                if(flags&0x20)ay=int(h)-1-ay;
                            }
                        }
                        const u32 wx=oxval+(u32(ax)<<16)+((flags&0x0800)?(u32(s32(camx))<<16):0u);
                        const u32 wy=oyval+(u32(ay)<<16)+((flags&0x0800)?(u32(s32(camy))<<16):0u);
                        if((oid==0x4101u || oid==0x4102u) && (ozpos==158 || ozpos==159)){
                            // Standing human player: legs (OZPOS=158) and torso (OZPOS=159) share one
                            // character plane (159) and exact foot Y (anchor_y + 54) for Y-sorting.
                            q_depth=pack_sprite_depth(159, (s32(wy)>>16) + 54);
                        } else {
                            const int oypos=int(s16(ram[(node+0x90-0x01000000u)>>4]));
                            const int foot_y=oypos + int(h) + ((flags&0x0800) ? int(camy) : 0);
                            q_depth=pack_sprite_depth(ozpos, foot_y);
                        }
                        queued={s32(wx),s32(wy),frame_number,true,camx,camy,0,q_depth};
                    } else if(coverage==0 && node-object_pool_base<object_slots*object_stride &&
                              (node-object_pool_base)%object_stride==0){
                        const u16 flags=ram[(node+0xb0-0x01000000u)>>4];
                        if(!(flags&0x0800)) queued={0,0,frame_number,true,camx,camy,0,kDepthBackground};
                    }
                    if(!queue_cameras[0].valid || queue_cameras[0].frame!=frame_number){
                        for(usize i=queue_cameras.size()-1;i>0;--i)queue_cameras[i]=queue_cameras[i-1];
                        queue_cameras[0]={camx,camy,frame_number,true};
                    }
                }
                if(q_idx<display_queue_depth.size())display_queue_depth[q_idx]=q_depth;
            }
        }
        dst=v;
        if (a == L8_GAME_STATE || a == L8_BACKGROUND_MODULES || a == L8_BACKGROUND_MODULES + 16u)
            refresh_scene_cache();
        return;
    }
    if (a < 0x00200000u) {
        const usize off = vidx(usize(a >> 4) * 2);
        if(!sprite_coverage.empty()){
            sprite_coverage[off]=sprite_coverage[off+1]=0;
            shadow_underlay[off]=shadow_underlay[off+1]=0;
        }
        if (videobank_select) {
            vram[off] = u16((v & 0x00ff) | (dma[DMA_PALETTE] << 8));
            vram[off + 1] = u16((v >> 8) | (dma[DMA_PALETTE] & 0xff00));
        } else {
            vram[off] = u16((vram[off] & 0x00ff) | (v << 8));
            vram[off + 1] = u16((vram[off + 1] & 0x00ff) | (v & 0xff00));
        }
        if(!vram_tag.empty()){
            vram_tag[off]=vram_tag[off+1]=0;
            vram_back[off]=vram[off];vram_back[off+1]=vram[off+1];
        }
        if(!vram_depth.empty()) vram_depth[off]=vram_depth[off+1]=kDepthBackground;
        return;
    }
    if (a >= 0x01400000u && a < 0x01410000u) { cmos[((a - 0x01400000u) >> 4) + cmos_page] = v; return; }
    if (a >= 0x01800000u && a < 0x01820000u) {
        const u32 k = (a - 0x01800000u) >> 4;
        palette[k] = v;
        // Only a pen that really changes colour invalidates the tint and emblem caches: the game
        // rewrites whole unchanged palettes, and every invalidation costs a nearest-colour search
        // of all 4096 pens for each tinted colour on screen.
        const u32 rgb = pen_rgb(v);
        if (pens[k & 0x0fff] != rgb) { pens[k & 0x0fff] = rgb; ++palette_epoch; }
        return;
    }
    if ((a & ~0x00080000u) >= 0x01a00000u && (a & ~0x00080000u) < 0x01a000a0u) {
        dma_write(((a & ~0x00080000u) - 0x01a00000u) >> 4, v);
        return;
    }
    if (a >= 0x01c00060u && a < 0x01c00080u) return;          // cmos_enable_w; no protection
    if (a >= 0x01e00000u && a < 0x01e00020u) {
        if (on_sound_write) on_sound_write(a, v);
        return;
    }
    if (a >= 0x01f00000u && a < 0x01f00020u) {                  // control_w (low byte)
        if (on_sound_write) on_sound_write(a, v);                // recorded with sound-board writes
        cmos_page = ((v >> 6) & 3) * 0x1000;
        videobank_select = (v >> 5) & 1;
        autoerase_enable = !((v >> 4) & 1);
        return;
    }
    if (a >= 0xC0000000u && a < 0xC0000200u) { io_write((a - 0xC0000000u) >> 4, v); return; }
    if (a >= PROG_BASE) { fault("write to program ROM", a); return; }
    fault("write to unmapped address", a);
}

// scene.hpp enhanced_crowd: live enemy objects (OID 0x8000-0x9fff) or enemy processes on ACTIVE.
// Counting enemy processes as well ensures OBJSCRN / death bursts that unlink enemy objects
// before their processes exit never drop out of crowd timing and starve the 60 Hz dispatch pass.
void Machine::update_crowd() {
    if (!enhanced) { crowd = false; refresh_scene_cache(); return; }
    const unsigned threshold = crowd ? 28u : 44u;
    unsigned n = 0;
    for (u32 k = 0; k < object_slots; ++k) {
        const u32 o = object_pool_base + k * object_stride;
        if ((rw(o + 0xb0) & 0x8000) && (rw(o + 0x150) & 0xe000) == 0x8000 && ++n >= threshold) { crowd = true; refresh_scene_cache(); return; }
    }
    constexpr u32 kProcBase = 0x01086790u, kProcStride = 0x5a0u, kProcSlots = 240u;
    unsigned pn = 0;
    u32 p = u32(rw(0x01000000u)) | (u32(rw(0x01000010u)) << 16);
    for (u32 g = 0; g < kProcSlots && p >= kProcBase && p < kProcBase + kProcSlots * kProcStride && (p - kProcBase) % kProcStride == 0; ++g) {
        const u16 pid = rw(p + 0x20u);
        if (pid == 236u || pid == 276u || pid == 284u || pid == 239u || pid == 246u || pid == 243u || pid == 229u) {
            if (++pn >= threshold) { crowd = true; refresh_scene_cache(); return; }
        }
        p = u32(rw(p)) | (u32(rw(p + 16u)) << 16);
    }
    crowd = false;
    refresh_scene_cache();
}

} // namespace stv::gsp
