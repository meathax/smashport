// enhanced_l8_16_9 data patch layer (PLAN D7, P9). Applied to the imported L8
// native data image when the enhanced profile is selected; imported program ROM
// remains immutable. Explicit compiled gameplay table roots select this image.
//
// The game's world is one map per circuit: GAMEMODS -> per-circuit module lists
// ([module ptr][X][Y], 0xFFFFFFFF-terminated) of shared room templates, rooms
// 472 px apart; the camera origin per wave comes from CRCTTAB, the movement walls
// from BNDTBL (offsets from the camera). To widen every arena by kWiden columns:
//   - each 391-px arena template gets a relocated block table: blocks right of the
//     centre features move right by kWiden and the plain floor strip there is tiled
//     into the gap (original blocks only, no new art);
//   - module X positions and camera X origins move by kWiden per room column;
//   - the camera is centred on the wider arena and the right wall moves out.
// Addresses are L8 (resolved from the translated code's source references).
#include <cstdlib>
#include "stv/gsp/scene.hpp"
#include "stv/gsp/ops.hpp"
#include "stv/gsp/sprite_ink.hpp"
#include "stv/gsp/muzzle_cels.hpp"
#include "stv/gsp/det_math.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iterator>
#include <map>
#include <set>
#include <string_view>
#include <vector>

namespace stv::gsp {

namespace {
#include "enhanced_stage_balance.inc"

constexpr u32 kGameMods = 0xFFE72650u;   // GAMEMODS: .long CIRCUIT1,CIRCUIT2,CIRCUIT3
constexpr u32 kCrctTab = 0xFFE8C7F0u;    // CRCTTAB: .long CRCT1YX,CRCT2YX,CRCT3YX
constexpr u32 kBndTbl = 0xFFE8B8D0u;     // BNDTBL: .long NORMBND,POW2BND,POW1BND
constexpr u32 kInitialFormations = 0xFFE417C0u; // HULKS CTBL1: eleven typed data pointers
constexpr u32 kFreeBase = 0xFF801000u;   // unused maindata space for relocated tables
constexpr int kPitch = 472;              // room pitch in world pixels
constexpr int kArenaW = 391;             // arena template width (390..392 in practice)
constexpr int kRackupW = 393;            // bonus rack-up screen template width
constexpr u32 kVerticalPassage = 0xFFF6C690u; // shared by all three circuits

struct Rom {
    std::vector<u16>& data;
    u16& w(u32 a) { return data[(a - 0xFF800000u) >> 4]; }
    u32 l(u32 a) { return u32(w(a)) | (u32(w(a + 16)) << 16); }
    void sl(u32 a, u32 v) { w(a) = u16(v); w(a + 16) = u16(v >> 16); }
};

int column(int x, int x0) { return int(std::lround(double(x - x0) / kPitch)); }

// Geometric remap of a screen-relative X (offset from WORLDTL; the reference arena
// spans 5..395): points follow the floor they lie on. Template x < 149 stays with
// the left wall, 149..241 moves with the centre (+widen/2), 242.. moves with the
// right wall (+widen); everything also moves by the camera centring shift.
int arena_x(int x, int widen) {
    const int m = x - 5, shift = (410 + widen - (kArenaW + widen)) / 2 - 5;
    return x + (m < 149 ? 0 : m < 242 ? widen / 2 : widen) + shift;
}

// The widened studio exposes 68/69 new columns of side wall between the corner and
// the TV frame. Rather than stretching one wall column across them, dress the bay as
// more of the same set: the steel rail and red/blue stripes run on, over a bulb-lit
// show poster (the host's "big money, big prizes") between two steel pilasters. Every
// value is an index into the wall block's own palette (FFFA2F90).
constexpr int kStudioBayH = 106, kPosterW = 34, kPosterH = 41;
// '.' background, k black, W white, Y/O yellow/orange, R/r red, B/c green, u/d blue.
// The game cycles pens 58-60 (Y pulses with the bulbs) and 61-63 (left out: they change hue).
constexpr std::array<std::string_view, kPosterH> kPosterMoney{{
    "..................................",
    ".....WWWWWWk..WWWWWWk..WWWWWWk....",
    ".....WWkkkkWWkkkWWkkkWWkkkkkkk....",
    ".....WWWWWWkkk..WWk..WWk.WWWWk....",
    ".....YYkkkkYYk..YYk..YYk.kkYYk....",
    ".....YYk...YYk..YYk..YYk...YYk....",
    ".....YYYYYYkkkYYYYYYkkkYYYYYYk....",
    ".....kkkkkkk..kkkkkkk..kkkkkkk....",
    "..................................",
    "................RR................",
    "...............RRRR.......RRR.....",
    ".......RR.....RROORR...RRRRRR.....",
    ".......RRRRRRRROOOORRRRROOOR......",
    ".......ROOOOOOOOYYOOOOOOOOOR......",
    ".......ROOOOOOOkkkYOOOOYOORR......",
    ".......ROOOYYkkkBkkkYYYYOOR.......",
    "......RROOOYkBBBBBBBkYYYOORR......",
    "..RRRROOOOOkBBBkBkBBBkYYOOORRR....",
    "RRROOOOOOYYkBBkkBkkkkkYYOOOOORRR..",
    "RRROOOYYYYYkBBBkBkkkYYYYYYYOOORR..",
    "..RROOOYYYYYkBBBBBBkkYYYYYOOORR...",
    "...RRROOOYYYYkkcBcBBBkYYYOOORR....",
    ".....RROOOYkkkkkckkcccYYYOORR.....",
    ".....RROOYYkcckkckkcckYYYOOOR.....",
    "....RROOOYYkccckckcckYYYYYOORR....",
    "....RROOOOOOkcccccckYYYYYYYOORR...",
    "...RRROOOOOOYkkkckkkYOOOOOOOOORR..",
    "...RRRRRRRROOYYkkkYYYOORRRRRRRRR..",
    ".........RROOYYOOOOOOOORR.........",
    "..........ROOOOORROOOORR..........",
    "..........ROOOORRRRROORR..........",
    "..........ROORRR...RRRR...........",
    "..........RRRR.......RR...........",
    "....Wk..WkRWWk.Wk.WkWWWWkWk..Wk...",
    "....WWkWWkWkkWkWWkWkWkkkkkWkWkk...",
    "....WkWkWkWk.WkWkWWkWWWk..kWkk....",
    "....YkkkYkYk.YkYkkYkYkkk...Yk.....",
    "....Yk..YkYk.YkYk.YkYk.....Yk.....",
    "....Yk..YkkYYkkYk.YkYYYYk..Yk.....",
    "....kk..kk.kkk.kk.kkkkkkk..kk.....",
    "..................................",
}};
constexpr std::array<std::string_view, kPosterH> kPosterPrizes{{
    "..................................",
    ".....WWWWWWk..WWWWWWk..WWWWWWk....",
    ".....WWkkkkWWkkkWWkkkWWkkkkkkk....",
    ".....WWWWWWkkk..WWk..WWk.WWWWk....",
    ".....YYkkkkYYk..YYk..YYk.kkYYk....",
    ".....YYk...YYk..YYk..YYk...YYk....",
    ".....YYYYYYkkkYYYYYYkkkYYYYYYk....",
    ".....kkkkkkk..kkkkkkk..kkkkkkk....",
    "..................................",
    "................RR................",
    "...............RRRR.......RRR.....",
    ".......RR.....RROORR...RRRRRR.....",
    ".......RRRRRRRROOOORRRRROOOR......",
    ".......ROOOOkkkOYYkkkOOOOOOR......",
    ".......ROOOkRRRkYkRRRkOYOORR......",
    ".......ROOkRkrRkRkRrkRkYOOR.......",
    "......RROOOkrrRRRRRrrkYYOORR......",
    "..RRRROOOkkkkkkRRrkkkkkkOOORRR....",
    "RRROOOOOOkuuuuuRRruuuuukOOOOORRR..",
    "RRROOOYYYkuuuuuRRruuuuukYYYOOORR..",
    "..RROOOYYkkkkkkRRrkkkkkkYYOOORR...",
    "...RRROOOYkuuuuRRrudddkYYOOORR....",
    ".....RROOOkuuuuRRrudddkYYOORR.....",
    ".....RROOYkuuuuRRrudddkYYOOOR.....",
    "....RROOOYkuuuuRRrudddkYYYOORR....",
    "....RROOOOkuuuuRRrudddkYYYYOORR...",
    "...RRROOOOkuuuuRRrudddkOOOOOOORR..",
    "...RRRRRRRkkkkkkkkkkkkkRRRRRRRRR..",
    ".........RROOYYOOOOOOOORR.........",
    "..........ROOOOORROOOORR..........",
    "..........ROOOORRRRROORR..........",
    "..........ROORRR...RRRR...........",
    "..........RRRR.......RR...........",
    "...WWWk.WWWkRWWWkWWWWkWWWWk.WWWk..",
    "...WkkWkWkkWkkWkkkkkWkWkkkkWkkkk..",
    "...Wk.WkWk.Wk.Wk...WkkWWWk.kWWk...",
    "...YYYkkYYYkk.Yk..Ykk.Ykkk..kkYk..",
    "...Ykkk.YkYk..Yk.Ykk..Yk......Yk..",
    "...Yk...YkkYkYYYkYYYYkYYYYkYYYkk..",
    "...kk...kk.kkkkkkkkkkkkkkkkkkkk...",
    "..................................",
}};
constexpr u8 poster_pen(char c) {
    switch (c) {
    case 'k': return 1;
    case 'W': return 36;
    case 'Y': return 58;
    case 'O': return 30;
    case 'R': return 22;
    case 'r': return 19;
    case 'B': return 45;
    case 'c': return 44;
    case 'u': return 13;
    case 'd': return 7;
    default: return 0;
    }
}
std::vector<u8> studio_bay(int width, const std::array<u8, kStudioBayH>& wall,
                           const std::array<std::string_view, kPosterH>& poster, bool mirrored) {
    constexpr int pilaster = 10, top = 52, bottom = 102, stripes_end = 48;
    const int x0 = pilaster + 2, x1 = width - pilaster - 3;
    std::vector<u8> out(std::size_t(width) * kStudioBayH);
    auto at = [&](int x, int y) -> u8& { return out[std::size_t(y) * std::size_t(width) + std::size_t(x)]; };
    // Vertical shade ramp with the 2x2 checker the original walls use. num/den is 0..1.
    auto shade = [](const auto& ramp, int num, int den, int x, int y) -> u8 {
        const int last = int(ramp.size()) - 1, t = num * last, i = t / den;
        constexpr int threshold[2][2] = {{1, 5}, {7, 3}};   // eighths
        return ramp[std::size_t(std::min(last, i + ((t % den) * 8 > threshold[y & 1][x & 1] * den ? 1 : 0)))];
    };
    constexpr std::array<u8, 6> steel{31, 29, 28, 27, 24, 23};
    constexpr std::array<u8, 5> blue{9, 7, 8, 5, 4};
    constexpr std::array<u8, pilaster> column{27, 29, 31, 34, 34, 32, 29, 27, 23, 14};
    constexpr std::array<u8, 5> frame{22, 21, 21, 21, 18};
    constexpr std::array<u8, 9> collar{16, 24, 28, 31, 31, 28, 24, 16, 14};
    for (int y = 0; y < kStudioBayH; ++y) for (int x = 0; x < width; ++x) {
        const int edge = std::min(x, width - 1 - x);
        const int centre = std::abs(2 * x - (width - 1));
        u8 v = y < stripes_end ? wall[std::size_t(y)] : shade(steel, y - stripes_end, kStudioBayH - stripes_end, x, y);
        if (y >= 4 && y <= 12 && ((edge >= 9 && edge <= 12) || centre <= 4)) {
            v = collar[std::size_t(y - 4)];
        } else if (y >= 15 && y <= 28) {
            const bool rivet = edge == 3 || edge == 8 || edge == 15 || edge == 20 || edge == 25 || edge == 30;
            if (edge == 11) v = 16;
            else if (edge == 12) v = 34;
            else if (rivet && (y == 17 || y == 26)) v = 36;
            else if (rivet && (y == 18 || y == 27)) v = 16;
        }
        if (y > stripes_end && edge < pilaster) {
            v = column[std::size_t(edge)];
            if (y == 49) v = 36;
            else if (y == 50 || y >= 104) v = 23;
            else if (y == 103) v = 24;
            else if ((y == 56 || y == 97) && (edge == 3 || edge == 4)) v = 16;
            else if (y >= 62 && y <= 91 && edge >= 3 && edge <= 5)
                v = y == 62 || y == 91 ? u8(17) : edge == 3 ? u8(21) : edge == 4 ? u8(22) : u8(19);
        } else if (x >= x0 && x <= x1 && y >= top && y <= bottom) {
            const int d = std::min({x - x0, x1 - x, y - top, bottom - y});
            if (d < 5) v = frame[std::size_t(d)];
            else if (y == top + 5 || x == x0 + 5) v = 4;       // shadow of the raised frame
            else v = shade(blue, y - top - 5, bottom - top - 9, x, y);
        } else if (x >= x0 - 1 && x <= x1 + 1 && y >= top - 1 && y <= bottom + 2) {
            v = 3;
        }
        at(x, y) = v;
    }
    // Bulbs, 2x2, spaced evenly clockwise round the frame in the trim's three tones.
    const int w = x1 - x0 - 3, h = bottom - top - 3, nx = (w + 3) / 6, ny = (h + 3) / 6;
    int bulb = 0;
    auto light = [&](int x, int y) {
        const u8 v = u8(58 + bulb++ % 3);
        at(x, y) = at(x + 1, y) = at(x, y + 1) = at(x + 1, y + 1) = v;
    };
    for (int k = 0; k < nx; ++k) light(x0 + 1 + k * w / nx, top + 1);
    for (int k = 0; k < ny; ++k) light(x1 - 2, top + 1 + k * h / ny);
    for (int k = 0; k < nx; ++k) light(x1 - 2 - k * w / nx, bottom - 2);
    for (int k = 0; k < ny; ++k) light(x0 + 1, bottom - 2 - k * h / ny);
    // The right bay mirrors the left, but its poster must still read left to right.
    if (mirrored) for (int y = 0; y < kStudioBayH; ++y)
        std::reverse(out.begin() + std::ptrdiff_t(y) * width, out.begin() + std::ptrdiff_t(y + 1) * width);
    const int px = (width - kPosterW) / 2, py = top + 5;
    for (int y = 0; y < kPosterH; ++y) for (int x = 0; x < kPosterW; ++x)
        if (const u8 v = poster_pen(poster[std::size_t(y)][std::size_t(x)])) at(px + x, py + y) = v;
    return out;
}

// Screen-relative X tables consumed by gameplay code (source table, L8 address from
// the consuming MOVI). Each is checked against its reference values first; a
// mismatch is a named fault and the table is left alone.
enum class Field { FixHi, XyLo, Word };   // 16.16 X in the high word / [Y,X] X low word / .WORD X
struct XTable {
    const char* src;
    u32 addr;
    Field f;
    std::vector<int> ref;
};
const std::vector<XTable>& x_tables() {
    static const std::vector<XTable> t = {
        {"CHASER.ASM:58 SX", 0xFFEC0710u, Field::FixHi, STV_ROM_X_FFEC0710},
        {"FATMAN.ASM:869 SX", 0xFFEEEA10u, Field::FixHi, STV_ROM_X_FFEEEA10},
        {"GAL.ASM:813 SX", 0xFFF364A0u, Field::FixHi, STV_ROM_X_FFF364A0},
        {"LZRORB.ASM:478 SX", 0xFFF171A0u, Field::FixHi, STV_ROM_X_FFF171A0},
        {"ROBOTS.ASM:389 GXL", 0xFFF2CE10u, Field::FixHi, STV_ROM_X_FFF2CE10},
        {"ROBOTS.ASM:390 GXR", 0xFFF2CE90u, Field::FixHi, STV_ROM_X_FFF2CE90},
        {"ROBOTS.ASM:1057 SX", 0xFFF313E0u, Field::FixHi, STV_ROM_X_FFF313E0},
        {"HULKS.ASM:1104 SX", 0xFFE40AB0u, Field::FixHi, STV_ROM_X_FFE40AB0},
        // GHULK entry FFE3BEB0 is selected by the accepted CREATE at FFE3B520.
        // Its source-matched prefix consumes four signed 16.16 values per door.
        {"HULKS.ASM:228 GXL (GHULK)", 0xFFE3BBD0u, Field::FixHi, STV_ROM_X_FFE3BBD0},
        {"HULKS.ASM:229 GXR (GHULK)", 0xFFE3BC50u, Field::FixHi, STV_ROM_X_FFE3BC50},
        // OPENCLS mouth/statue overlays (FACL1/FACL2/FACR1/FACR2, 208-bit
        // records ending at GXL). Their ADJSTWTL screen X must follow the
        // carved wall faces (left wall, right wall +widen) like GXL/GXR.
        {"SNAKE.ASM:245 FACL1", 0xFFF46010u, Field::FixHi, {0x68}},
        {"SNAKE.ASM:249 FACL2", 0xFFF460E0u, Field::FixHi, {0x5F}},
        {"SNAKE.ASM:253 FACR1", 0xFFF461B0u, Field::FixHi, {0x128}},
        {"SNAKE.ASM:257 FACR2", 0xFFF46280u, Field::FixHi, {0x131}},
        {"SNAKE.ASM:263 GXL", 0xFFF46350u, Field::FixHi, STV_ROM_X_FFF46350},
        {"SNAKE.ASM:264 GXR", 0xFFF463B0u, Field::FixHi, STV_ROM_X_FFF463B0},
        {"TANK.ASM:651 SX", 0xFFEE02C0u, Field::FixHi, STV_ROM_X_FFEE02C0},
        {"FATMAN.ASM:604 CRNRYX", 0xFFEEC900u, Field::XyLo, STV_ROM_X_FFEEC900},
        {"TANK.ASM:778 UPLFT", 0xFFEE0D00u, Field::XyLo, STV_ROM_X_FFEE0D00},
        {"TANK.ASM:779 DNRGT", 0xFFEE0D80u, Field::XyLo, STV_ROM_X_FFEE0D80},
        {"ICONS.ASM:288 PX", 0xFFED7320u, Field::Word, STV_ROM_X_FFED7320},
        {"ICONS.ASM:289 PX2", 0xFFED7360u, Field::Word, STV_ROM_X_FFED7360},
        {"ENDWAVE.ASM:869 EXX (EXIT sign per door)", 0xFFEC8930u, Field::FixHi, STV_ROM_X_FFEC8930},
        // RED_CARPETX packs two X bounds (right low/left high), not [Y,X].
        // FROMDR indexes five longs; its separate RED_CARPETY table is unchanged.
        // Patch each 16-bit word after verifying the complete retail table.
        {"HULKS.ASM:3156 RED_CARPETX", 0xFFE4CFC0u, Field::Word, STV_ROM_X_FFE4CFC0},
    };
    return t;
}
constexpr u32 kCircTbl = 0xFFEC30B0u;    // ENDWAVE CIRCTBL: per-circuit exit-arrow X/Y lists
constexpr u32 kCirc2Tbl = 0xFFECCE80u;   // ENDWAVE CIRC2TBL: per-wave exit ("magic") boxes
constexpr int kCircuitWaves[3] = {11, 22, 22};   // records per table (circuit 1 wave 11 exits to the bonus; circuits 2 and 3 share 22)
constexpr u32 kMsgX = 0xFFE2CCA0u;       // SCORE MSGX: P1 coin/start message X (P2 adds 0EBH)
}  // namespace

namespace {
int firing_slot(u32 process) {
    constexpr u32 pool=0x01086790, stride=0x5a0;
    const u32 offset=process-pool;
    return offset < 240*stride && offset%stride==0 ? int(offset/stride) : -1;
}

struct Bearing {
    double x,y,cos_delta,sin_delta;
};

int aim_sector(u16 shot) {
    constexpr int sector_by_bits[]={0,0,4,0,6,7,5,0,2,1,3,0,0,0,0,0};
    return sector_by_bits[(shot>>4)&15];
}

constexpr double eighth=3.14159265358979323846/4;
Bearing bearing(u16 shot) {
    const int sector=aim_sector(shot);
    const double angle=(sector+(int(shot>>10)-32)/62.0)*eighth;
    const double delta=angle-((shot&15)-1)*eighth;
    return {det::sin(angle),-det::cos(angle),det::cos(delta),det::sin(delta)};
}
}

namespace {
// Virtual DMA pages are reserved for angled projectiles.
constexpr int tile=48, fine_steps=63, base_poses=5*8*fine_steps;
struct Point { int x,y; };

Point sprite_pivot(Machine& m,u32 image,int stride,int height,u16 flags) {
    const u32 offset=rlong(m,image+0x20);
    int x=s16(offset),y=s16(offset>>16);
    if (s32(offset)>=0x02000000) x=y=0; // retail GANIOF fallback
    if (flags&0x10) x=stride-1-x;
    if (flags&0x20) y=height-1-y;
    return {x,y+38}; // waist relative to the shared retail animation origin
}

Point object_pivot(Machine& m,u32 obj) {
    return sprite_pivot(m,rlong(m,obj+0x130),m.rw(obj+0xf0),m.rw(obj+0x100),m.rw(obj+0xb0));
}

}

void Machine::mutoid_wall_action() {
    // GET_ST has chosen the next action in A0 and A8 is the tank half whose Y
    // the retail MDN/MUP handlers test against WORLDTLY+[40,170]. Retail picks
    // down/up/lunge without looking at that wall, so the tank can be sent into
    // it for a frame or two (or a whole timer when a jerk clears its velocity).
    // Turn such a choice around while it is still inside the legal interval.
    if(!enhanced_scene(*this) || game_scene_state(*this)!=0x10)return;
    const u32 tank=c.a[8];
    const u32 offset=tank-object_pool_base;
    if(offset>=object_slots*object_stride || offset%object_stride)return;
    const u16 oid=rw(tank+0x150);
    if(oid!=0x9801 && oid!=0x9802)return;
    const s64 y=s64(s32(rlong(*this,tank+0x80)))-s64(s32(rlong(*this,0x01000260u)));
    constexpr s64 top=40ll<<16, bottom=170ll<<16, margin=8ll<<16;
    switch(c.a[0]){
    case 1: case 13: if(y>=bottom-margin)c.a[0]=2;break;   // down / lunge down
    case 2: case 12: if(y<=top+margin)c.a[0]=1;break;      // up / lunge up
    default:break;
    }
}

void Machine::analog_walk_facing() {
    const unsigned direction=c.a[3];
    if((!move_inputs[0] && !move_inputs[1]) || game_scene_state(*this)!=0x10 ||
       (direction!=5 && direction!=6 && direction!=8 && direction!=9))return;
    const u32 proc=c.a[7];
    if(firing_slot(proc)<0)return;
    const unsigned n=rb(*this,proc+0x1d8)-1u;
    if(n>=2 || !move_inputs[n] || rlong(*this,0x010de2b0+n*32)!=proc)return;
    const int dx=static_cast<std::int8_t>(move_inputs[n]&255);
    const int dy=static_cast<std::int8_t>(move_inputs[n]>>8);
    if(std::abs(dx)*1000 < std::abs(dy)*414)c.a[3]=dy<0 ? 1 : 2;
    if(std::abs(dy)*1000 < std::abs(dx)*414)c.a[3]=dx<0 ? 7 : 4;
}

// A death respawn or join (DRAW_PLYR_TORSO A9=1/2, ROBO.ASM:1844/1861 and
// 2371/2376) places the player behind a side door, outside LFTBND/RGTBND.
// SCRIPTPLAY walks him in by writing PRYTE/PLEFT to P1CTRL/P2CTRL, but
// JOY_UPDATE rewrites the same word from the live stick every tick, and
// UPDATE_PLYRXY tests up/down only against UPBND/DNBND. Holding down at
// respawn therefore walks the player down the door column inside the wall.
// Treat a player more than one walk step beyond a side bound as still in the
// doorway: only lateral motion is allowed until he reaches the floor. The
// margin exceeds the largest wall overshoot (3-tick walk cel x 1.94 px/tick),
// so a player sliding along the wall keeps full vertical movement. ININTRO
// scripted transitions (GAMSTATE 0x18) keep the retail path.
bool Machine::in_side_doorway(u32 proc, u32 x) {
    if(!enhanced_scene(*this) || game_scene_state(*this)!=0x10)return false;
    constexpr s64 margin=8ll<<16;
    const s64 px=s32(x);
    return px < s64(s32(rlong(*this,proc+0x280)))-margin ||
           px > s64(s32(rlong(*this,proc+0x2a0)))+margin;
}

void Machine::side_doorway_lock() {
    // A7 = torso process (bounds), A4 = legs OXVAL, A2 = masked stick copy.
    if(in_side_doorway(c.a[7],c.a[4]))c.a[2]&=~3u;
}

void Machine::analog_velocity() {
    if ((!move_inputs[0] && !move_inputs[1]) || game_scene_state(*this)!=0x10)return;
    const u32 proc=rlong(*this,c.a[13]+0x160); // legs' TSO_PRC
    if(firing_slot(proc)<0)return;
    const unsigned n=rb(*this,proc+0x1d8)-1u;
    if(n>=2 || !move_inputs[n] || rlong(*this,0x010de2b0+n*32)!=proc)return;
    const u32 ytable=c.a[2]-c.a[6]; // selected by retail shoe timer
    const int dx=static_cast<std::int8_t>(move_inputs[n]&255);
    const int dy=static_cast<std::int8_t>(move_inputs[n]>>8);
    const auto component=[&](int axis,u32 speed,u32 pos,u32 low,u32 high) {
        const s32 coord=s32(rlong(*this,c.a[8]+pos));
        const s32 delta=s32(s64(axis)*speed/127);
        if(delta>0)return std::clamp<s64>(s64(s32(rlong(*this,proc+high)))-coord,0,delta);
        return std::clamp<s64>(s64(s32(rlong(*this,proc+low)))-coord,delta,0);
    };
    c.a[0]=u32(component(dx,rlong(*this,ytable-0x140+4*32),0x60,0x280,0x2a0));
    c.a[1]=u32(component(dy,rlong(*this,ytable+2*32),0x80,0x240,0x260));
    if(in_side_doorway(proc,rlong(*this,c.a[8]+0x60)))c.a[1]=0;
}

// Retail always plays the player death (ROBO TSPN/DIELST/TSHK) facing one way,
// so every body lands facing left. Each death takes a coin flip here and, when
// it lands, the torso and legs are mirrored about their animation point for the
// whole DEAD period: the animation and the body it leaves. Draw command only;
// the object, its flags and the simulation are untouched.
void Machine::mirror_player_death(u32 obj) {
    for(unsigned p=0;p<2;++p){
        const u32 proc=rlong(*this,0x010de2b0+p*32);
        if((proc&15) || proc<0x01000000 || proc>0x010ffd00)continue;
        if(rlong(*this,obj+0x160)!=proc && rlong(*this,proc+0x300)!=obj)continue; // torso OPLINK / LEG2_PTR
        // DEAD is an unaligned 16-bit field at PDATA+264.
        if(!((rw(proc+0x200)>>8) | (rw(proc+0x210)&255))){ death_mirror[p]=0; return; }
        if(!death_mirror[p]){
            u32 h=u32(frame_number)*0x9E3779B1u ^ rlong(*this,obj+0x60)*0x85EBCA6Bu ^
                  rlong(*this,obj+0x80)*0xC2B2AE35u ^ p;
            h^=h>>15; h*=0x2C1B3C6Du; h^=h>>13;
            death_mirror[p]=u8(1+((h>>16)&1));
        }
        if(death_mirror[p]!=2)return;
        const int stride=rw(obj+0xf0);
        const auto pivot=sprite_pivot(*this,rlong(*this,obj+0x130),stride,rw(obj+0x100),u16(c.a[12]));
        c.a[10]=(c.a[10]&0xffff0000u)|u16(s16(c.a[10])+2*pivot.x-(stride-1));
        c.a[12]^=0x10u; // M_FLIPH
        return;
    }
}

void Machine::queue_aimed_sprite() {
    const u32 obj=c.a[0];
    if(obj<0x010003a0 || obj>=0x010003a0+420*0x1f0 || (obj-0x010003a0)%0x1f0)return;
    mirror_player_death(obj);
    const unsigned oid=rw(obj+0x150);
    if(oid==0x4201 || oid==0x4205) {
        const int slot=firing_slot(rlong(*this,obj+0x160));
        if(slot<0)return;
        if(!(shot_aim[slot]>>10)){
            // Some diagonal rifle cels have a transparent animation anchor.
            // Keep the simulation anchor and translate only the draw command.
            if(oid==0x4201 && (c.a[12]&15)==2){
                const auto pivot=object_pivot(*this,obj);
                const int x=s16(rw(obj+0x70))+pivot.x;
                const int y=s16(rw(obj+0x90))+pivot.y-38;
                int inkX=x,inkY=y;
                if(nearest_sprite_ink(*this,obj,inkX,inkY))
                    c.a[10]=u16(s16(c.a[10])+x-inkX)|(u32(u16(s16(c.a[10]>>16)+y-inkY))<<16);
            }
            return;
        }
        const auto vx=s32(rlong(*this,obj+0x20)), vy=s32(rlong(*this,obj+0x40));
        if((vx==0 && vy==0) || (c.a[12]&15)!=2)return;
        const auto pivot=object_pivot(*this,obj);
        constexpr int directions=8*62, size=24;
        const int step=(int(std::lround(det::atan2(double(vy),double(vx))*62/eighth))+directions)%directions;
        const int key=(oid==0x4205 ? directions : 0)+step;
        const int x=s16(c.a[10])+pivot.x-size/2, y=s16(c.a[10]>>16)+pivot.y-38-size/2;
        c.a[10]=u16(x)|(u32(u16(y))<<16);
        c.a[9]=size|(size<<16);
        c.a[11]=0x02000000u+8*(aim_graphics_base+base_poses*tile*tile+key*size*size);
        c.a[12]&=0xffcf;
        return;
    }
}

// Every aimed-shot cel, rotated exactly as draw_aimed_sprite's per-pixel path rotates it (same
// expressions, so the same bits). 2 x 496 directions x 24 x 24 pens; about ten milliseconds once.
void Machine::build_aimed_shot_pixels() {
    constexpr int size=24, directions=8*62;
    std::vector<u8> table(std::size_t(2)*directions*size*size,0);
    for(unsigned key=0;key<2u*directions;++key){
        const u32 img=key<directions ? 0xfffbe520 : 0xfffbe6a0;
        const double angle=(int(key%directions)-directions/2)*eighth/62;
        const auto anchor=rlong(*this,img+32);
        const auto pixels=(rlong(*this,img+64)-0x02000000u)>>3;
        const int artWidth=rw(img), artHeight=rw(img+16), artStride=(artWidth+3)&~3;
        const Point pivot{s16(anchor),s16(anchor>>16)};
        const auto sample=[&](int x,int y)->u8 {
            if(x<0 || x>=artWidth || y<0 || y>=artHeight)return 0;
            const auto index=std::size_t(pixels)+y*artStride+x;
            return index<gfx.size() ? gfx[index] : 0;
        };
        const double cosA=det::cos(angle), sinA=det::sin(angle);
        u8* const cel=table.data()+std::size_t(key)*size*size;
        for(int v=0;v<size;++v)for(int u=0;u<size;++u){
            const int dx=u-size/2, dy=v-size/2;
            cel[v*size+u]=sample(pivot.x+int(std::lround(dx*cosA+dy*sinA)),
                                 pivot.y+int(std::lround(dy*cosA-dx*sinA)));
        }
    }
    aimed_shot_pixels=std::make_shared<const std::vector<u8>>(std::move(table));
}

void Machine::draw_aimed_sprite(u32 offset,int width,int height,int x,int y,int stride,u16 palette_bank) {
    u32 relative=offset-aim_graphics_base;
    constexpr int size=24, directions=8*62;
    constexpr u32 first_bullet=base_poses*tile*tile, bullet_bytes=2*directions*size*size;
    if(relative<first_bullet || relative>=first_bullet+bullet_bytes)return;
    relative-=first_bullet;
    const unsigned key=relative/(size*size);
    const u32 img=key<directions ? 0xfffbe520 : 0xfffbe6a0;
    const double angle=(int(key%directions)-directions/2)*eighth/62;
    const auto anchor=rlong(*this,img+32);
    const auto pixels=(rlong(*this,img+64)-0x02000000u)>>3;
    const int artWidth=rw(img), artHeight=rw(img+16), artStride=(artWidth+3)&~3;
    const Point pivot{s16(anchor),s16(anchor>>16)};
    if(stride!=size)return;
    const int start=relative%(size*size);
    const auto sample=[&](int x,int y)->u8 {
        if(x<0 || x>=artWidth || y<0 || y>=artHeight)return 0;
        const auto index=std::size_t(pixels)+y*artStride+x;
        return index<gfx.size() ? gfx[index] : 0;
    };
    // A whole or row-clipped cel inside its 24x24 box: the rotated pixels come from the table
    // (same values as the per-pixel rotation below), and a tinted shot searches the palette once
    // per colour instead of once per pixel.
    if(start%size+width<=size && start/size+height<=size && width>0 && height>0){
        if(!aimed_shot_pixels)build_aimed_shot_pixels();
        const u8* const cel=aimed_shot_pixels->data()+std::size_t(key)*size*size+std::size_t(start);
        const u32 tint=dma_tint;
        const u16 tag=dma_object_tag;
        const s32 depth=dma_object_depth;
        const bool coverage=!sprite_coverage.empty(), tags=!vram_tag.empty(), depths=!vram_depth.empty();
        u8 tint_seen[256]; u16 tint_pen[256];
        if(tint)std::memset(tint_seen,0,sizeof tint_seen);
        for(int row=0;row<height;++row){
            const u8* const pens=cel+std::size_t(row)*size;
            const auto line=std::size_t(y+row)*vram_w+x;
            for(int col=0;col<width;++col){
                const u8 pen=pens[col];
                if(!pen)continue;
                const auto cell=line+col;
                u16 w=u16(palette_bank|pen);
                if(tint){
                    if(!tint_seen[pen]){ tint_seen[pen]=1; tint_pen[pen]=variant_pen(w,tint); }
                    w=tint_pen[pen];
                }
                vram[cell]=w;
                if(coverage){ sprite_coverage[cell]=world_ink; shadow_underlay[cell]=0; }
                if(tags){ vram_tag[cell]=tag; if(!tag)vram_back[cell]=w; }
                if(depths)vram_depth[cell]=depth;
            }
        }
        return;
    }
    // det::cos/det::sin are pure; one evaluation per sprite gives the same
    // bits as the former four evaluations per pixel.
    const double cosA=det::cos(angle), sinA=det::sin(angle);
    for(int row=0;row<height;++row)for(int col=0;col<width;++col) {
        const int dx=start%size+col-size/2, dy=start/size+row-size/2;
        const u8 pen=sample(pivot.x+int(std::lround(dx*cosA+dy*sinA)),
                            pivot.y+int(std::lround(dy*cosA-dx*sinA)));
        if(pen){
            const auto cell=std::size_t(y+row)*vram_w+x+col;
            vram[cell]=dma_tint ? variant_pen(u16(palette_bank|pen),dma_tint) : u16(palette_bank|pen);
            if(!sprite_coverage.empty()){
                sprite_coverage[cell]=world_ink;
                shadow_underlay[cell]=0;
            }
            if(!vram_tag.empty()){ vram_tag[cell]=dma_object_tag; if(!dma_object_tag)vram_back[cell]=vram[cell]; }
            if(!vram_depth.empty()) vram_depth[cell]=dma_object_depth;
        }
    }
}

void Machine::latch_shot_aim() {
    const int slot=firing_slot(c.a[0]);
    if (slot<0) return;
    const unsigned owner=c.a[11]&255;
    const u16 input=owner>=1 && owner<=2 ? aim_inputs[owner-1] : 0;
    // Helpers keep their independent emitter. The low compass nibble is filled at wake.
    const u32 wake=c.a[7];
    const bool helper=wake==0xffe370c0 || wake==0xffe36cd0 || wake==0xffe362e0 || wake==0xffe34610;
    shot_muzzles[slot]=helper ? 1u : 0u; // independent satellite emitter
    shot_aim[slot]=game_scene_state(*this)==0x10 && (input>>10) ? u16(input | (helper ? 0x200 : 0)) : 0;
}

void Machine::bind_shot_compass() {
    const int slot=firing_slot(c.a[13]);
    if (slot>=0 && shot_aim[slot]) {
        const unsigned compass=c.a[0];
        shot_aim[slot]=compass>=1 && compass<=8 ? u16((shot_aim[slot]&0xfff0)|compass) : 0;
    }
}

namespace {
void place_player_shot(Machine& m) {
    auto& cpu=m.c;
    const unsigned owner=rb(m,cpu.a[13]+0x138);
    const unsigned direction=m.rw(cpu.a[13]+0x100);
    const unsigned weapon=cpu.a[5]==0 ? 3u : cpu.a[5]-0x4201u;
    if(owner<1 || owner>2 || direction<1 || direction>8 || weapon>=5)return;

    const u32 torso=rlong(m,0x010dd780+(owner-1)*32);
    const u32 offset=torso-object_pool_base;
    if(offset>=object_slots*object_stride || offset%object_stride || m.rw(torso+0x150)!=0x4100+owner)return;
    const int w=m.rw(torso+0xf0),h=m.rw(torso+0x100);
    if(w<1 || h<1 || w>64 || h>64)return;
    // Measured on the unmirrored retail firing cels, from up through left to down.
    constexpr Point tips[5][5]={
        {{6,0},{0,0},{0,4},{0,17},{6,21}},
        {{13,0},{0,0},{0,6},{0,17},{4,24}},
        {{6,0},{3,4},{0,6},{1,12},{1,12}},
        {{12,0},{11,0},{0,1},{0,2},{2,11}},
        {{14,0},{5,0},{0,2},{0,14},{1,12}}
    };
    const int sector=int(direction)-1;
    Point tip=tips[weapon][std::min(sector,8-sector)];
    if(m.rw(torso+0xb0)&16)tip.x=w-1-tip.x;
    const int ox=s16(m.rw(torso+0x70)),oy=s16(m.rw(torso+0x90));
    tip.x+=ox;tip.y+=oy;
    if(!nearest_sprite_ink(m,torso,tip.x,tip.y))return;
    cpu.a[0]=u32(tip.x)<<16;
    cpu.a[1]=u32(tip.y)<<16;
    // WPN4 pops its saved X to construct the grenade ground shadow.
    if(weapon==3)wlong(m,cpu.sp,cpu.a[0]);
}
} // namespace

bool Machine::track_player_muzzle(u32 node) {
    const u16 oid=rw(node+0x150);
    if((oid<0x4201 || oid>0x4205) && !(oid==0 && rw(node+0xa0)==253))return false;
    const u32 proc=rlong(*this,node+0x160);
    const int slot=firing_slot(proc);
    if(slot<0 || rw(proc+0x20)!=286 || shot_muzzles[slot]==1)return false;
    const unsigned direction=rw(proc+0x100), weapon=oid?oid-0x4201:3;
    const unsigned owner=rb(*this,proc+0x138);
    if(owner<1 || owner>2 || direction<1 || direction>8)return false;
    const u32 torso=rlong(*this,0x010dd780+(owner-1)*32);
    if(torso-object_pool_base>=object_slots*object_stride || rw(torso+0x150)!=0x4100+owner)return false;
    const u32 image=rlong(*this,torso+0x130);
    const auto* cel=muzzle_cel(image);
    if(!cel)return false;
    const int width=rw(image);
    const auto texel=((rlong(*this,image+64)-0x02000000u)>>3)+cel->y*((width+3)&~3)+cel->x;
    // A spread volley has one barrel. Its flash follows the aim, independent of pellet scatter.
    for(const auto& marker:muzzle_markers)
        if(marker.frame==frame_number && marker.torso==torso && marker.texel==texel)return true;
    // The retail compass runs clockwise from up.
    const double angle=(direction-1)*eighth;
    const auto fine=shot_aim[slot];
    const auto aim=fine>>10?bearing(fine):Bearing{det::sin(angle),-det::cos(angle),0,0};
    muzzle_markers.push_back({torso,texel,frame_number,c.cyc,bool(rw(torso+0xb0)&16),{0,0,float(aim.x),float(aim.y),weapon+0x4201}});
    return true;
}

void Machine::aim_launch(bool direct) {
    const int slot=firing_slot(c.a[13]);
    if (slot<0) return;
    if (shot_muzzles[slot]!=1) place_player_shot(*this);
    if (!shot_aim[slot]) return;
    const auto b=bearing(shot_aim[slot]);
    const double vx=s32(c.a[6]), vy=s32(c.a[7]);
    if (direct) {
        // Use the cardinal shot speed at every angle.
        const double speed=c.a[5]==0x4205 ? 0x40000 : 0x72000;
        c.a[6]=u32(std::lround(speed*b.x));
        c.a[7]=u32(std::lround(speed*b.y));
    } else {
        // Rotate the actual weapon vector, including spray or random pod spread.
        c.a[6]=u32(std::lround(vx*b.cos_delta-vy*b.sin_delta));
        c.a[7]=u32(std::lround(vx*b.sin_delta+vy*b.cos_delta));
    }
}

void Machine::aim_grenade_step(bool vertical) {
    const int slot=firing_slot(c.a[13]);
    if (slot<0 || !shot_aim[slot]) return;
    // A10 has just advanced past the current shadow byte. Its X/Y pair
    // describes ground travel; the grenade's difference includes toss height.
    const u32 pair=c.a[10]-(vertical ? 16 : 8);
    const double x=s32(sext(rb(*this,pair),8)), y=s32(sext(rb(*this,pair+8),8));
    const auto b=bearing(shot_aim[slot]);
    const auto rotated=std::lround(vertical ? x*b.sin_delta+y*b.cos_delta : x*b.cos_delta-y*b.sin_delta);
    c.a[0]+=u32(rotated)-c.a[2];
    c.a[2]=u32(rotated);
}

bool apply_enhanced(Machine& m, int widen) {
    if (!m.enhanced_data.empty()) {
        m.fault("native enhancement data already prepared", ENHANCED_DATA_BASE);
        m.stop = true;
        return false;
    }
    if (m.prog.size() != 0x100000 / 2 || m.gfx.size() != 0x800000 || widen <= 0 || widen > 512) {
        m.fault("invalid native enhancement data configuration", ENHANCED_DATA_BASE);
        m.stop = true;
        return false;
    }
    // Build transactionally: rejected source tables cannot publish a partial
    // enhancement, and neither success nor failure modifies imported ROM bytes.
    std::vector<u16> working = m.prog;
    std::vector<u8> working_gfx = m.gfx;
    Rom r{working};
    u32 free = kFreeBase;
    std::map<u32, u32> relocated;   // template module -> new module record

    auto relocate_module = [&](u32 mod) -> u32 {
        if (auto it = relocated.find(mod); it != relocated.end()) return it->second;
        const int xs = r.w(mod), ys = r.w(mod + 16), n = r.w(mod + 32);
        const bool passage = mod == kVerticalPassage;
        if (!passage && (xs < kArenaW - 1 || xs > kArenaW + 1)) {
            relocated[mod] = mod;
            return mod;
        }
        const u32 blk = r.l(mod + 48), hdrs = r.l(mod + 80);
        constexpr u32 studio = 0xFFF6C840u;
        constexpr u32 metal = 0xFFF5C7E0u;
        const bool known_headers = hdrs == metal || hdrs == 0xFFF62AB0u ||
            hdrs == 0xFFF70370u || hdrs == 0xFFF82400u ||
            hdrs == 0xFFF8C050u || hdrs == 0xFFF94DC0u;
        if (!known_headers || n <= 0 || n > 256 || widen <= 0 || widen > 256 ||
            (passage && (xs != 400 || ys != 102 || n != 27 || hdrs != 0xFFF62AB0u))) {
            m.fault("enhanced background is not a bound L8 template", mod);
            m.stop = true;
            return 0;
        }
        const int wl = widen / 2, wr = widen - wl;
        struct B {
            u16 f, x, y, h;              // original map flags, position and header index
            int w, ht;
            u32 image;
        };
        std::vector<B> original, out;
        std::vector<std::array<int,4>> upper_floor_gaps; // x,y,width,height
        original.reserve(std::size_t(n));
        for (int k = 0; k < n; ++k) {
            const u32 a = blk + u32(k) * 64;
            const u16 h = r.w(a + 48);
            const u32 ha = hdrs + u32(h & 0x0fff) * 32;
            B b{r.w(a), r.w(a + 16), r.w(a + 32), h,
                int(r.w(ha)), int(r.w(ha + 16)), r.l(ha + 32)};
            const std::size_t stride = std::size_t((b.w + 3) & ~3);
            if (b.w <= 0 || b.w > 250 || b.ht <= 0 || b.ht > 512 ||
                b.image < 0x02000000u || (b.image & 7u) ||
                std::size_t((b.image - 0x02000000u) >> 3) + stride * std::size_t(b.ht) > 0x800000u) {
                m.fault("enhanced background image is not a bound L8 block", ha);
                m.stop = true;
                return 0;
            }
            original.push_back(b);
        }
        // The original stage/arena headers include complete TV, podium and HUD
        // assemblies. They are never filler tiles. Keep each unique block once;
        // grow only the certified wall/floor/trim runs below. All pixels in an
        // extension come from that original run, with the palette unchanged.
        auto pixel = [&](const B& b, int x, int y) -> u8 {
            if (b.f & 0x10) x = b.w - 1 - x;
            const std::size_t off = (b.image - 0x02000000u) >> 3;
            return working_gfx[off + std::size_t(y) * std::size_t((b.w + 3) & ~3) + std::size_t(x)];
        };
        auto materialize = [&](B b, int width, int height, const auto& source_pixel) {
            // BAKGND's visibility search assumes WIDEST_BLOCK=250. Split long
            // trim/floor runs into at most 240-pixel pieces, retaining priority.
            for (int left = 0; left < width; left += 240) {
                const int bw = std::min(240, width - left);
                const int stride = (bw + 3) & ~3;
                const std::size_t off = working_gfx.size();
                working_gfx.resize(off + std::size_t(stride) * std::size_t(height), 0);
                for (int y = 0; y < height; ++y)
                    for (int x = 0; x < bw; ++x)
                        working_gfx[off + std::size_t(y) * std::size_t(stride) + std::size_t(x)] =
                            source_pixel(left + x, y);
                B piece = b;
                piece.f = u16(piece.f & ~0x10u); // horizontal flip is baked into the copied rows
                piece.x = u16(int(b.x) + left);
                piece.w = bw;
                piece.ht = height;
                piece.image = 0x02000000u + u32(off * 8);
                out.push_back(piece);
            }
        };
        const auto front_strip = [](const B& b) { return b.w >= 150 && b.ht <= 17 && b.y >= 238; };
        auto extend = [&](const B& b, int extra, int insert, int from, int length, int x) {
            B dest = b;
            dest.x = u16(x);
            materialize(dest, b.w + extra, b.ht, [&](int dx, int y) {
                const int sx = dx < insert ? dx : dx < insert + extra ?
                    from + (dx - insert) % length : dx - extra;
                // The two mirrored front strips draw after the actors. Their inner
                // 48 columns have a raised sill over the bottom entrance. Leave
                // the floor clear up to the wall face without changing DMA size.
                if (front_strip(b) && b.y + y < 245 && (b.x < 100 ? b.w - 1 - sx : sx) < 48)
                    return u8(0);
                return pixel(b, sx, y);
            });
        };
        auto move = [&](B b, int dx) {
            b.x = u16(int(b.x) + dx);
            out.push_back(b);
        };
        for (const B& b : original) {
            const int x = b.x, y = b.y, bw = b.w, bh = b.ht;
            if (passage) {
                // Keep the camera crew, walkway, gate and inner panels together.
                // Grow only the two outside panels, without adding scroll objects.
                if (x != 0 && x != 344) {
                    move(b, wl);
                    continue;
                }
                const bool left = x == 0;
                if (b.h != 0x56 || bw != 56 || bh != 39 || y != 1 ||
                    b.f != (left ? 0x4052 : 0x4042)) {
                    m.fault("enhanced passage wall identity mismatch", mod);
                    m.stop = true;
                    return 0;
                }
                // The mirrored 56px panels overlap by two transparent columns.
                // Repeat whole 54px bays. Absorb the remainder in plain metal
                // (columns 20..33 from the outside), keeping each lamp intact.
                const int extra = left ? wl : wr, width = bw + extra;
                const int tail = extra % 54;
                B dest = b;
                if (!left) dest.x = u16(x + wl);
                materialize(dest, width, bh, [&](int dx, int yy) {
                    int col = left ? dx : width - 1 - dx;
                    if (col >= 34 + tail) col = 2 + (col - tail - 2) % 54;
                    else if (col >= 34) col = 33 - (33 + tail - col) % 14;
                    return pixel(b, left ? col : bw - 1 - col, yy);
                });
                continue;
            }
            if (mod == studio) {
                // One rigid centre set keeps the podiums, cameras, door and
                // scripted walking lane in the same relative coordinate space.
                if (b.h == 0x000e) {
                    const bool left = x < 196;
                    if (bh != kStudioBayH) {
                        m.fault("enhanced studio wall identity mismatch", mod);
                        m.stop = true;
                        return 0;
                    }
                    std::array<u8, kStudioBayH> wall;
                    for (int yy = 0; yy < bh; ++yy) wall[std::size_t(yy)] = pixel(b, left ? 19 : bw - 20, yy);
                    const int extra = left ? wl : wr, insert = left ? 20 : bw - 20;
                    const auto bay = studio_bay(extra, wall, left ? kPosterMoney : kPosterPrizes, !left);
                    B dest = b;
                    dest.x = u16(left ? x : x + wl);
                    materialize(dest, bw + extra, bh, [&](int dx, int yy) -> u8 {
                        if (dx < insert) return pixel(b, dx, yy);
                        if (dx >= insert + extra) return pixel(b, dx - extra, yy);
                        return bay[std::size_t(yy * extra + dx - insert)];
                    });
                } else if (b.h == 0x0006) {
                    // The spectator banks are already mirrored repeating art.
                    // Overlap complete banks so transparent silhouettes join;
                    // clipping a bank at a column creates a visible vertical tear.
                    move(b, wl);
                    move(b, x < 100 ? 0 : widen);
                } else if (b.h == 0x0000 || b.h == 0x0002 || b.h == 0x000a ||
                           b.h == 0x000c || b.h == 0x0010 || b.h == 0x0012) {
                    move(b, x < 196 ? 0 : widen); // exterior walls and carpet end caps
                } else {
                    move(b, wl);
                }
                continue;
            }
            int shift = x < 132 ? 0 : x < 242 ? wl : widen;
            if (bw == 112 && bh == 33 && (y == 45 || y == 46))
                shift = x < 196 ? 0 : widen; // complete score bezels
            if (hdrs == 0xfff8c050u && b.h == 0x0082u && bw == 100 && bh == 67 && x >= 196)
                shift = widen; // Cobra's right head hole follows the right head (+widen)
            if (front_strip(b)) {
                const bool left = x < 100;
                extend(b, left ? wl : wr, left ? 120 : bw - 120,
                       left ? 88 : bw - 120, 32, left ? x : x + wl);
            } else if ((hdrs == 0xfff82400u || hdrs == 0xfff8c050u) &&
                       y == 0 && bw == 40 && bh == 46 && (x == 52 || x == 299)) {
                // Jungle/temple side walls: repeat the complete masonry/foliage
                // texture, not a four-column slice through a carved face.
                const bool left = x == 52;
                // Carved faces stay over their wall-side snake spawn heads
                // (arena_x: left +0, right +widen), so the masonry moves rigidly
                // and the faces carry the inserted masonry run instead.
                const bool faces = std::any_of(original.begin(), original.end(), [](const B& o) {
                    return o.y == 0 && (o.w == 68 || o.w == 72) && o.ht >= 46 && o.ht <= 54 &&
                           ((o.x >= 89 && o.x <= 90) || (o.x >= 230 && o.x <= 235)); });
                if (faces) move(b, left ? 0 : widen);
                else extend(b, left ? wl : wr, left ? 36 : 4, 4, 32, left ? x : x + wl);
            } else if ((hdrs == 0xfff82400u || hdrs == 0xfff8c050u) &&
                       y == 0 && (bw == 68 || bw == 72) && bh >= 46 && bh <= 54 &&
                       ((x >= 89 && x <= 90) || (x >= 230 && x <= 235))) {
                // Faces match the snake spawn heads (left wall +0, right wall
                // +widen); the gap toward the centre doorway is filled with the
                // room's own masonry run (columns 4..35 of its 40x46 wall block).
                const bool left = x < 196;
                const auto wall = std::find_if(original.begin(), original.end(), [&](const B& o) {
                    return o.y == 0 && o.w == 40 && o.ht == 46 && o.x == (left ? 52 : 299); });
                // The face images carry fully transparent columns on their
                // doorway side (hidden under the gate blocks at 4:3). Run the
                // masonry under them, or the backdrop shows as a vertical bar.
                int pad = 0;
                for (; pad < bw / 4; ++pad) {
                    const int col = left ? bw - 1 - pad : pad;
                    bool empty = true;
                    // Wall-body rows only: the foot rows carry floor shadow.
                    for (int yy = 8; yy < 32 && empty; ++yy) empty = pixel(b, col, yy) == 0;
                    if (!empty) break;
                }
                const int gap = (left ? wl : wr) + pad, gx = left ? x + bw - pad : x + wl;
                if (wall != original.end()) {
                    B dest = *wall;
                    dest.x = u16(gx);
                    const B src = *wall;
                    const int phase = left ? 32 - pad % 32 : 0;
                    materialize(dest, gap, src.ht, [&](int dx, int yy) { return pixel(src, 4 + (dx + phase) % 32, yy); });
                }
                move(b, left ? 0 : widen);
            } else if ((hdrs == 0xfff82400u || hdrs == 0xfff8c050u) &&
                       y == 0 && bw == 104 && bh == 49 && (x == 52 || x == 235)) {
                // Pillared temple variant contains its plain masonry and unique
                // pillar in one header. Insert only in its outer masonry run.
                const bool left = x == 52;
                extend(b, left ? wl : wr, left ? 32 : 72, left ? 0 : 72, 32,
                       left ? x : x + wl);
            } else if (hdrs == 0xfff70370u && bw == 96 && bh == 34 &&
                       (b.h == 0x00bcu || b.h == 0x00beu)) {
                // Cyber arena bridges retain the middle medallion and their end
                // caps. Extend only the repeating grate/flat deck between them.
                const bool left = x < 196, flip = (b.f & 0x10u) != 0;
                const bool grate = b.h == 0x00beu;
                const int cut = flip ? 32 : 64;
                const int from = grate ? (flip ? 16 : 64) : (flip ? 64 : 8);
                extend(b, left ? wl : wr, cut, from, grate ? 16 : 24,
                       left ? x : x + wl);
            } else if (y == 0 && bh >= 46 && bh <= 54 && x >= 50 && x < 154 && x + bw >= 154) {
                extend(b, wl, bw - 4, bw - 8, 4, x); // wall between left HUD and centre gate
            } else if (y == 0 && bh >= 46 && bh <= 54 && x >= 225 && x <= 240) {
                extend(b, wr, 4, 4, 4, x + wl); // corresponding right wall
            } else if (hdrs == metal && bw == 108 && bh == 17) {
                const bool left = x < 196;
                extend(b, left ? wl : wr, left ? 64 : 44, left ? 56 : 44, 8, left ? x : x + wl);
            } else if (hdrs != metal && bw == 64 && bh == 37 && (y == 41 || y == 42)) {
                // These headers include the central door's steps and their
                // shadow, not a repeatable horizontal floor strip. Preserve
                // them whole and fill only the newly exposed side gap using
                // the room's actual floor tile below the original wall art.
                const bool left = x < 180;
                move(b, wl);
                upper_floor_gaps.push_back({left ? x : x+wl+bw, y, left ? wl : wr, bh});
            } else if (hdrs != metal && bw == 100 && bh == 34 && x < 100) {
                extend(b, wl, 96, 64, 32, x);
            } else if (hdrs != metal && bw == 100 && bh == 34 && x >= 235 && x < 250) {
                extend(b, wr, 4, 4, 32, x + wl);
            } else if (hdrs != metal && bw == 48 && bh == 34 && (y == 78 || y == 79)) {
                if (x < 100) extend(b, wl, 44, 12, 32, x);
                else if (x >= 260 && x < 275) extend(b, wr, 4, 4, 32, x + wl);
                else move(b, wl);
            } else {
                move(b, shift);
            }
        }
        if (mod == studio) {
            auto tile = [&](std::size_t index, int x, int y, int width) {
                const B& src = original[index];
                for (int off = 0; off < width; off += src.w) {
                    B dest = src;
                    dest.x = u16(x + off);
                    dest.y = u16(y);
                    const int bw = std::min(src.w, width - off);
                    materialize(dest, bw, src.ht, [&](int xx, int yy) { return pixel(src, xx, yy); });
                }
            };
            // Bound by TVSETBMOD: plain ceiling trim, carpet run, then floor.
            // No TV/column/podium/camera header is eligible for this filling.
            if (original[10].h != 0x0008 || original[20].h != 0x0016 || original[8].h != 0x0004) {
                m.fault("enhanced studio strip identity mismatch", mod);
                m.stop = true;
                return 0;
            }
            tile(10, 2, 0, wl);       tile(10, 391 + wl, 0, wr);
            // The carpet's bulbs sit six columns apart but its block is 20 wide, so plain
            // tiling doubles a bulb at every seam. Space them evenly instead between the
            // last original bulb before the gap and the first one after it.
            auto carpet = [&](int x, int width, int before, int after) {
                const B& src = original[20];
                const int cells = (after - before + 3) / 6;
                for (int off = 0; off < width; off += src.w) {
                    B dest = src;
                    dest.x = u16(x + off);
                    dest.y = 116;
                    materialize(dest, std::min(src.w, width - off), src.ht, [&](int xx, int yy) {
                        const int rel = x + off + xx - before;
                        int cell = rel * cells / (after - before);
                        while ((cell + 1) * (after - before) / cells <= rel) ++cell;
                        const int in = rel - cell * (after - before) / cells;
                        return pixel(src, 1 + 6 * (cell % 3) + std::min(in, 5), yy);
                    });
                }
            };
            carpet(54, wl, 48, 55 + wl);
            carpet(338 + wl, wr, 334 + wl, 342 + widen);
            tile(8, 1, 173, wl);      tile(8, 392 + wl, 173, wr);
        } else if (!passage && hdrs != metal) {
            // The bottom trim can reuse the floor image with another palette
            // (FFF81EF0 has grey trim and blue interior). Bind an interior row,
            // not whichever block happens to be first in the X-sorted table.
            auto it = original.end();
            for (auto candidate=original.begin(); candidate!=original.end(); ++candidate)
                if (candidate->w==100 && candidate->ht==34 && !(candidate->f&0x30u) &&
                    (it==original.end() || std::abs(int(candidate->y)+17-ys/2)<
                                           std::abs(int(it->y)+17-ys/2)))
                    it=candidate;
            if (it == original.end()) {
                m.fault("enhanced arena floor identity mismatch", mod);
                m.stop = true;
                return 0;
            }
            const B src = *it;
            auto modulo = [](int v, int divisor) { const int x = v % divisor; return x < 0 ? x + divisor : x; };
            auto tile_floor = [&](int x, int y, int width, int height) {
                B floor = src;
                floor.x = u16(x);
                floor.y = u16(y);
                floor.f = u16((src.f & 0x00cfu) | (63u << 8)); // below original floor/wall/props
                materialize(floor, width, height, [&](int dx, int dy) {
                    return pixel(src, modulo(dx+x-int(src.x),96), modulo(dy+y-int(src.y),34));
                });
            };
            tile_floor(24,79,xs+widen-48,ys-79);
            for (const auto& gap : upper_floor_gaps)
                tile_floor(gap[0],gap[1],gap[2],gap[3]);
        }
        std::stable_sort(out.begin(), out.end(), [](const B& p, const B& q) { return p.x < q.x; });
        if (out.size() >= 2048 || free + u32(out.size()) * 128 + 160 >= 0xFFE00000u ||
            working_gfx.size() > 0x1000000u) {
            m.fault("enhanced background storage limit", mod);
            m.stop = true;
            return 0;
        }
        const u32 nh = free;
        free += u32(out.size()) * 64;
        const u32 nb = free;
        free += u32(out.size()) * 64;
        for (std::size_t i = 0; i < out.size(); ++i) {
            const B& b = out[i];
            const u32 ha = nh + u32(i) * 64, ba = nb + u32(i) * 64;
            r.w(ha) = u16(b.w); r.w(ha + 16) = u16(b.ht); r.sl(ha + 32, b.image);
            r.w(ba) = b.f; r.w(ba + 16) = b.x; r.w(ba + 32) = b.y;
            r.w(ba + 48) = u16((b.h & 0xf000u) | u16(i * 2));
        }
        const u32 nm = free;
        r.w(nm) = u16(xs + widen); r.w(nm + 16) = u16(ys); r.w(nm + 32) = u16(out.size());
        r.sl(nm + 48, nb); r.sl(nm + 80, nh); r.sl(nm + 112, r.l(mod + 112));
        free += 160;
        relocated[mod] = nm;
        return nm;
    };

    // module lists: templates relocated, X spaced by the widened pitch
    std::vector<std::vector<std::pair<int, int>>> rooms(3);   // reference room positions per circuit
    for (int c = 0; c < 3; ++c) {
        u32 e = r.l(kGameMods + u32(c) * 32);
        for (int k = 0; k < 200 && r.l(e) != 0xFFFFFFFFu; ++k, e += 64) {
            const u32 mod = r.l(e);
            const u16 raw = r.w(e + 32);
            const int mw = r.w(mod);
            if (raw != 0x8000 && raw != 0x8001) {
                const int x = int(int16_t(raw));
                if (mw >= kArenaW - 1 && mw <= kArenaW + 1) rooms[std::size_t(c)].push_back({x, int(int16_t(r.w(e + 48)))});
                // Only the 393x259 bonus rack-up screens retain a centred 4:3 origin.
                const bool centred = mw == kRackupW;
                r.w(e + 32) = u16(x + widen * column(x, 477) + (centred ? widen / 2 : 0));
            }
            const u32 relocated_mod = relocate_module(mod);
            if (!relocated_mod) return false;
            r.sl(e, relocated_mod);
        }
    }
    // camera origins per wave ([Y,X] longs): same spacing, centred on the wider arena.
    // Tables hold 12/20/24 entries; 0 marks an unused wave. An entry with no room there
    // is the bonus screen's text base (a column to the right of the boss room, whose
    // rack-up screen is centred under the boss room): it follows the boss room column.
    constexpr int kCrctEntries[3] = {12, 20, 24};
    const int shift = 5 - (410 + widen - (kArenaW + widen)) / 2;
    for (int c = 0; c < 3; ++c) {
        const u32 t = r.l(kCrctTab + u32(c) * 32);
        for (int k = 1; k < kCrctEntries[c]; ++k) {
            const u32 a = t + u32(k) * 32;
            const u32 v = r.l(a);
            const int x = int(v & 0xffff), y = int(v >> 16);
            if (v == 0) continue;
            bool room = false;
            for (const auto& [rx, ry] : rooms[std::size_t(c)]) room = room || (std::abs(rx - 5 - x) <= 8 && std::abs(ry - y) <= 8);
            // reference: camera = module X - 5 (arena at screen 5..395 of 410);
            // enhanced: arena centred in the 410+widen view
            const int nx = room ? x + widen * column(x, kPitch) + shift : x + widen * column(x - kPitch, kPitch) + widen / 2;
            r.sl(a, (v & 0xffff0000u) | u32(u16(nx)));
        }
    }
    // STOPME tests a packed [left,right) interval below the pit lip.
    // The left pit stays on the left wall and the right pit moves with the
    // right wall, including in the two-pit room with its bottom exit.
    constexpr u32 pit_limits = 0xffe7c550u;
    constexpr u32 retail_limits[] = STV_ROM_retail_limits;
    for (unsigned i = 0; i < 3; ++i) {
        const u32 address = pit_limits + i * 32;
        const u32 bounds = r.l(address);
        if (bounds != retail_limits[i]) {
            m.fault("pit limits differ from L8 reference", address);
            m.stop = true;
            return false;
        }
        const int left = int(bounds >> 16) - shift;
        const int right = int(bounds & 0xffffu) + widen - shift;
        r.sl(address, (u32(u16(left)) << 16) | u16(right));
    }

    // movement walls (offsets from the camera, value in the high word): the camera
    // moved left by the centring shift, and the right wall moves out by widen as well
    const u32 normal_bounds = r.l(kBndTbl);
    r.sl(normal_bounds + 64, r.l(normal_bounds + 64) + (u32(-shift) << 16));
    r.sl(normal_bounds + 96, r.l(normal_bounds + 96) + (u32(widen - shift) << 16));
    // RINGS, POW1 and POW2 select inset rectangles while equipment is active.
    // Keep the player's floor available through those equipment transitions.
    r.sl(kBndTbl + 32, normal_bounds);
    r.sl(kBndTbl + 64, normal_bounds);

    // spawn, door and range tables (screen-relative X)
    // Pre-placed formations bypass the random placement path. Validate entire
    // packed records, including Y, before remapping their X with the floor.
    constexpr u32 formation_ptrs[] = STV_ROM_formation_ptrs;
    constexpr u32 formations[3][16] = STV_ROM_formations;
    auto reject_initial = [&](u32 address) {
        m.fault("initial placement table does not match L8 reference", address);
        m.stop = true;
        return false;
    };
    for (u32 i=0; i<11; ++i)
        if (r.l(kInitialFormations+i*32)!=formation_ptrs[i]) return reject_initial(kInitialFormations+i*32);
    for (u32 table=0; table<3; ++table)
        for (u32 i=0; i<16; ++i) {
            const u32 address=0xffe4d100u+table*0x200+i*32;
            const u32 value=formations[table][i];
            if (r.l(address)!=value) return reject_initial(address);
            r.sl(address,(value&0xffff0000u)|u16(arena_x(int(value&0xffff),widen)));
        }
    for (u32 i=0; i<2; ++i) {
        const u32 address=0xfff1ab80u+i*32;
        const int x=i==0?117:285;
        if (r.l(address)!=(u32(x)<<16)) return reject_initial(address);
        r.sl(address,u32(arena_x(x,widen))<<16);
    }
    auto get = [&](u32 a, Field f) -> int {
        return f == Field::FixHi ? int(int16_t(r.w(a + 16))) : int(int16_t(r.w(a)));
    };
    auto put = [&](u32 a, Field f, int x) { r.w(f == Field::FixHi ? a + 16 : a) = u16(x); };
    for (const XTable& t : x_tables()) {
        const u32 stride = t.f == Field::Word ? 16 : 32;
        bool ok = true;
        for (std::size_t k = 0; k < t.ref.size(); ++k) ok = ok && get(t.addr + u32(k) * stride, t.f) == t.ref[k];
        if (!ok) {
            m.fault("enhanced table does not match L8 reference", t.addr);
            m.stop = true;
            return false;
        }
        for (std::size_t k = 0; k < t.ref.size(); ++k) put(t.addr + u32(k) * stride, t.f, arena_x(t.ref[k], widen));
    }
    // The studio is an intact central set with new side wings. Its actors,
    // title overlay and crowd share that same translation. Validate complete
    // retail records before changing typed coordinates in the native data copy.
    constexpr u16 logo_smash[] = STV_ROM_logo_smash;
    constexpr u16 logo_tv[] = STV_ROM_logo_tv;
    constexpr u16 hands_x[] = STV_ROM_hands_x;
    constexpr u16 walk_p1[] = STV_ROM_walk_p1;
    constexpr u16 walk_p2[] = STV_ROM_walk_p2;
    constexpr u16 walk_left[] = STV_ROM_walk_left;
    constexpr u16 walk_right[] = STV_ROM_walk_right;
    constexpr u32 movement_scripts[] = STV_ROM_movement_scripts;
    for (std::size_t i=0; i<std::size(movement_scripts); ++i)
        if (r.l(0xffea3df0u+u32(i)*32) != movement_scripts[i]) {
            m.fault("movement script table does not match L8 reference",0xffea3df0u+u32(i)*32);
            m.stop=true;
            return false;
        }
    auto verify_words = [&](u32 address, const auto& expected) {
        for (std::size_t i=0; i<std::size(expected); ++i)
            if (r.w(address+u32(i)*16) != expected[i]) {
                m.fault("studio data does not match L8 reference",address+u32(i)*16);
                m.stop=true;
                return false;
            }
        return true;
    };
    if (!verify_words(0xffe97900u,logo_smash) || !verify_words(0xffe979d0u,logo_tv) ||
        !verify_words(0xffe70aa0u,hands_x) || !verify_words(0xffea44f0u,walk_p1) ||
        !verify_words(0xffea4600u,walk_p2) ||
        !verify_words(0xffea5450u,walk_left) || !verify_words(0xffea4d60u,walk_right)) return false;
    // SMASHON uses absolute world coordinates (no ADJSTWTL). PUTBGND moves
    // the studio camera left by widen, so its centred overlay shifts by -ceil(widen/2).
    r.w(0xffe97910u)=u16(192-(widen-widen/2));
    r.w(0xffe979e0u)=u16(192-(widen-widen/2));
    for (std::size_t i=0; i<std::size(hands_x); ++i)
        r.w(0xffe70aa0u+u32(i)*16)=u16(hands_x[i]+widen/2);
    // HNORMVEL is 0x16000 = 11/8 pixels per original game tick. The studio
    // start moves left by ceil(widen/2) in world coordinates, while the first
    // arena's centre moves right by floor(widen/2): travel grows by all widen
    // pixels. Extend only the final straight leg; keep every turn, Y coordinate
    // and velocity original. INIT_GAME's matching camera wait is source-bound
    // in enhanced_patchpoints.json, leaving other wave transitions unchanged.
    const int corridor_ticks=(widen*8+10)/11;
    r.w(0xffea45c0u)=u16(330+corridor_ticks);
    r.w(0xffea46d0u)=u16(330+corridor_ticks);

    // A lateral doorway already follows the widened room edge. Its destination
    // is half an added room width farther inside the next arena. Round that
    // distance to the nearest unchanged 11/8-pixel movement tick (50 for137px).
    // The longer native camera scroll supplies the corresponding entry time;
    // top/bottom scripts and all scripted velocities remain original.
    // At the player's 137-column extension the last movement update and the
    // script's neutral command can share a dispatcher scan. In the recorded
    // first-room exit, 50 extra sleeps yield only 66 extra pixels of travel.
    // One further sleep yields 70.125, closer to the 68.5-pixel target.
    const int lateral_ticks=(widen*4+5)/11 + (widen==137 ? 1 : 0);
    r.w(0xffea5460u)=u16(223+lateral_ticks);
    r.w(0xffea4d70u)=u16(223+lateral_ticks);

    // exit arrows: per circuit, zero-terminated X lists per wave (16.16), ended by an
    // empty list; the Y lists follow and are unchanged
    for (int c = 0; c < 3; ++c) {
        u32 a = r.l(kCircTbl + u32(c) * 32);
        for (int wave = 0; wave < 64 && r.l(a) != 0; ++wave) {
            for (; r.l(a) != 0; a += 32) put(a, Field::FixHi, arena_x(get(a, Field::FixHi), widen));
            a += 32;
        }
    }
    // exit boxes: per wave 4 rows x 3 [Y,X] longs (upper-left row, lower-right row,
    // destination, from-door); only the corner rows hold X, and 0 means no box
    std::set<u32> boxes_done;
    for (int c = 0; c < 3; ++c) {
        const u32 base = r.l(kCirc2Tbl + u32(c) * 32);
        for (int wave = 0; wave < kCircuitWaves[c]; ++wave)
            for (int k = 0; k < 6; ++k) {
                const u32 a = base + u32(wave) * 384 + u32(k) * 32;
                // circuits 2 and 3 share one table in L8: patch each record once
                if (r.l(a) != 0 && boxes_done.insert(a).second) put(a, Field::XyLo, arena_x(get(a, Field::XyLo), widen));
            }
    }
    // HUD coin/start messages: P1 base X moves with the left HUD (+shift); the P2
    // offset (0EBH, patch point msg_p2_offset) grows by widen
    for (int k = 0; k < 8; ++k) r.w(kMsgX + u32(k) * 16) = u16(r.w(kMsgX + u32(k) * 16) - shift);
    // Relocate only typed data-pointer slots. Numeric coordinates, sentinel
    // values, graphics addresses and compiled callback PCs are never rewritten.
    // The emitter redirects the named root consumers; all original ROM accesses,
    // including diagnostics invoked during live gameplay, still see real bytes.
    std::set<u32> pointer_slots;
    for (u32 i=0; i<11; ++i) pointer_slots.insert(kInitialFormations+i*32);
    // GMOVTAB is a table of input scripts, not compiled callback addresses.
    // REG selects TVMOV/TVMOV2 directly when FROMDR is zero. Only the two
    // horizontal room-entry scripts require the native longer interior walk.
    pointer_slots.insert(0xffea3df0u + 32); // LFTDOOR
    pointer_slots.insert(0xffea3df0u + 64); // RGTDOOR
    for (int c = 0; c < 3; ++c) {
        u32 e = r.l(kGameMods + u32(c) * 32);
        for (int k = 0; k < 200 && r.l(e) != 0xFFFFFFFFu; ++k, e += 64)
            pointer_slots.insert(e);
        for (const u32 root : {kGameMods, kCrctTab, kBndTbl, kCircTbl, kCirc2Tbl, 0xffe13790u})
            pointer_slots.insert(root + u32(c) * 32);
    }
    for (const auto& [original, replacement] : relocated) {
        if (original == replacement) continue;
        pointer_slots.insert(replacement + 48);    // block list
        pointer_slots.insert(replacement + 80);    // image dimensions
        pointer_slots.insert(replacement + 112);   // palettes
    }
    for (const u32 slot : pointer_slots) {
        const u32 pointer = r.l(slot);
        if (pointer < 0xFF800000u) {
            m.fault("native enhancement pointer is not L8 data", slot);
            m.stop = true;
            return false;
        }
        r.sl(slot, enhanced_data_address(pointer));
    }
    // SCORE GETCNT indexes the DIP-selected shot table on refill and meter
    // depletion. Faster Widescreen fire (6 ticks vs 8) drains a segment sooner;
    // spray, grenade and non-stop shots rise 50% (about 1.13x retail time per
    // segment) and bubble (fire cadence unchanged) 25%, rounded to nearest
    // (29 November 2026; was 2x / 1.6x). Entry zero is the default gun.
    for (u32 base : {0xffe28b50u, 0xffe28bd0u}) {
        constexpr unsigned num[5]={1,3,5,3,3}, den[5]={1,2,4,2,2};
        for (unsigned mode=1; mode<=4; ++mode) {
            auto& charges=r.w(base+16*mode);
            charges=u16((charges*num[mode]+den[mode]/2u)/den[mode]);
        }
    }
    // Widescreen fire cadence. TORSO_2 (ROBO.ASM:2034) fires once per pass of
    // LISTWHAT -> weapon list -> direction list -> FRANIM script and returns to
    // TORSO_1 without sleeping, so the script length is the shot period. The
    // root is redirected only in live enhanced scenes; relocate this table
    // tree into the enhanced copy and shorten the copied scripts there.
    {
        constexpr u32 kListWhat=0xffe212e0u;
        const auto in_rom=[](u32 a){return a>=0xffe00000u && !(a&15u);};
        std::set<u32> slots, scripts;
        for (u32 w=0; w<5; ++w) {
            const u32 weapon_slot=kListWhat+w*32, weapon=r.l(weapon_slot);
            slots.insert(weapon_slot);
            if (!in_rom(weapon)) { m.fault("widescreen shoot weapon list mismatch",weapon_slot); m.stop=true; return false; }
            for (u32 d=0; d<10; ++d) {
                const u32 list_slot=weapon+d*32, list=r.l(list_slot);
                slots.insert(list_slot);
                if (!in_rom(list)) { m.fault("widescreen shoot direction list mismatch",list_slot); m.stop=true; return false; }
                for (u32 k=0; k<10; ++k) {
                    const u32 script_slot=list+k*32, script=r.l(script_slot);
                    if (!in_rom(script)) { m.fault("widescreen shoot script mismatch",script_slot); m.stop=true; return false; }
                    slots.insert(script_slot); scripts.insert(script);
                }
            }
        }
        for (const u32 script : scripts) {
            // Frames: image long, duration word (+flip word under FLIPBITS).
            u32 duration[4]{}; unsigned frames=0;
            for (u32 a=script; frames<4 && r.l(a)!=0; ++frames) {
                duration[frames]=a+32;
                a+=(r.w(a+32)&0x4000u)?64u:48u;
            }
            const auto ticks=[&](unsigned f){return unsigned(r.w(duration[f])&0xffu);};
            unsigned shortened[2]{};
            if (frames==2 && ticks(0)==4 && ticks(1)==4) { shortened[0]=3; shortened[1]=3; }  // 8 -> 6 ticks
            else if (frames==1 && ticks(0)==9) shortened[0]=7;                                 // non-stop 9 -> 7
            else if (frames==1 && ticks(0)==2) continue;                                       // bubble stays 2
            else { m.fault("widescreen shoot script cadence mismatch",script); m.stop=true; return false; }
            for (unsigned f=0; f<frames; ++f) r.w(duration[f])=u16((r.w(duration[f])&0xff00u)|shortened[f]);
        }
        for (const u32 slot : slots) r.sl(slot, enhanced_data_address(r.l(slot)));
    }
    // Widescreen pickup rotation. SEND_ICON (ICONS.ASM:79) rolls 0..20 into a
    // per-room byte table; entry zero (and any zero) is an empty roll. Boss
    // tables are the only retail ones carrying GRENX. Every other room gives
    // one slot (29 November 2026; was two) to the grenade gun: from shoes while more than one remains,
    // otherwise from the most numerous of blades, helper, ring and smart bomb.
    // Short retail tables overlap their successor, so only a table's own
    // non-zero entries are edited and each table is visited once.
    {
        constexpr u32 kIconTyp[3]={0xffed8f00u,0xffed9060u,0xffed92e0u};
        constexpr u32 kRooms[3]={11,20,23};
        enum : unsigned {Blade=1,Helper=2,Grenade=6,Ring=8,Shoes=10,Smart=11};
        const auto get=[&](u32 a){return unsigned((r.w(a&~15u)>>(a&8u))&0xffu);};
        const auto put=[&](u32 a,unsigned v){auto& word=r.w(a&~15u);word=u16((word&~(0xffu<<(a&8u)))|(v<<(a&8u)));};
        std::set<u32> tables;
        for (u32 c=0; c<3; ++c) for (u32 k=1; k<kRooms[c]; ++k) {
            const u32 slot=kIconTyp[c]+k*32, table=r.l(slot);
            if (table<0xffed9000u || table>=0xffedc000u || (table&7u)) { m.fault("widescreen pickup table mismatch",slot); m.stop=true; return false; }
            tables.insert(table);
            r.sl(slot, enhanced_data_address(table));
        }
        for (const u32 table : tables) {
            unsigned count[12]{}; bool boss=false;
            for (u32 i=1; i<=20; ++i) {
                const unsigned type=get(table+8*i);
                if (type>11) { m.fault("widescreen pickup type mismatch",table); m.stop=true; return false; }
                ++count[type]; boss=boss||type==Grenade;
            }
            if (boss) continue;
            for (unsigned n=0; n<1; ++n) {
                unsigned donor=Shoes;
                if (count[Shoes]<=1) {
                    donor=0;
                    for (const unsigned type : {Blade,Helper,Ring,Smart})
                        if (count[type]>count[donor] || !donor) donor=type;
                    if (count[donor]<=1) { m.fault("widescreen pickup table has no donor",table); m.stop=true; return false; }
                }
                for (u32 i=20; i>=1; --i) if (get(table+8*i)==donor) { put(table+8*i,Grenade); break; }
                --count[donor];
            }
        }
    }
    // The retail MOVB/ADJMAX path observes signed bytes. Keep the widened cap
    // below the sign bit after the 6-point difficulty modifier; 248 became
    // negative after SETMAX and prevented later spawns. The fixed L8 process and
    // object stores remain the practical 240/420-object bounds.
    const std::pair<u32,std::vector<u8>> population[] = {
        {0xffe13018u, STV_ROM_POP_ffe13018}, // RMAX2
        {0xffe12e98u, STV_ROM_POP_ffe12e98}, // OMAX
        {0xffe13178u, STV_ROM_POP_ffe13178}, // GMAX2
        {0xffe132c8u, STV_ROM_POP_ffe132c8}, // HMAX2
        {0xffe12f58u, STV_ROM_POP_ffe12f58}, // RMAX
        {0xffe130d8u, STV_ROM_POP_ffe130d8}, // GMAX
        {0xffe12d80u, STV_ROM_POP_ffe12d80}, // HMAX
        {0xffe12e40u, STV_ROM_POP_ffe12e40}, // FMAX
    };
    for (const auto& [base, values] : population) {
        const bool squad=base==0xffe13178u || base==0xffe130d8u;
        const bool opening_grunt=base==0xffe12d80u, late_grunt=base==0xffe132c8u;
        const bool orb=base==0xffe12e98u;
        for (u32 i=0; i<values.size(); ++i) {
            const u32 address=base+i*8, aligned=address&~15u;
            const unsigned shift=(address&8u);
            const u8 original=u8(r.w(aligned)>>shift);
            if (original!=values[i]) {
                m.fault("widescreen population table mismatch",address);
                m.stop=true; return false;
            }
            // Ruleset 19 admission caps (tools/balance/widescreen_balance_model.py):
            // pushed to the signed-byte ceiling (<=120 before +6 operator GRUNTMOD) for
            // wall-to-wall crowds against the 325-item + 25-turret arsenal, made pool-safe
            // by native Robot CIRCL/CIRCL2 folding (2 -> 1 proc/robot) and SPWN_SNK caps.
            // C3 robots 400% (max 120), C2 robots 380% (max 118), C3 grunts 360% (max 120),
            // C1 grunts 320% (max 116), Galaga squads 360% (max 104), orbs 260% (max 68),
            // C1 Mr. Shrapnel 250% (max 28). Ruleset 34 fills a part of these limits per
            // difficulty and team (enhanced_wave_start).
            const bool rmax3 = base == 0xffe13018u;
            const bool rmax2 = base == 0xffe12f58u;
            const unsigned scaled = rmax3 ? (4u * original) :
                                    rmax2 ? ((19u * original + 2u) / 5u) :
                                    (late_grunt || squad) ? ((18u * original + 2u) / 5u) :
                                    opening_grunt ? ((16u * original + 2u) / 5u) :
                                    orb ? ((13u * original + 2u) / 5u) :
                                    ((5u * original + 1u) / 2u);
            const unsigned cap = (rmax3 || late_grunt) ? 120u :
                                 rmax2 ? 118u :
                                 opening_grunt ? 116u :
                                 squad ? 104u :
                                 orb ? 68u : 28u;
            const u8 count=original<=2?original:u8(std::min(cap,scaled));
            r.w(aligned)=u16((r.w(aligned)&~(0xffu<<shift))|(u16(count)<<shift));
        }
    }
    // Bonus foreground prize piles are screen-relative, unlike the text's
    // WAVEYX owner. Shift both player columns with the 393px rack-up module.
    constexpr u8 prize_x[] = STV_ROM_prize_x;
    for (unsigned i=0;i<std::size(prize_x);++i) {
        const u32 a=0xffe85200u+i*8, aligned=a&~15u;
        const unsigned bit=a&8u;
        if (u8(r.w(aligned)>>bit)!=prize_x[i]) {
            m.fault("widescreen bonus prize table mismatch",a);m.stop=true;return false;
        }
        const u16 x=u16(prize_x[i]+widen/2-shift);
        r.w(aligned)=u16((r.w(aligned)&~(0xffu<<bit))|(x<<bit));
    }
    // Every playable stage has an explicit reviewed population policy. Check
    // all six retail fields before modifying only ordinary spawn budgets.
    for (const auto& row : stage_population) {
        for (unsigned field=0; field<6; ++field) {
            if (r.w(row.address+field*16)!=row.original[field]) {
                m.fault("widescreen stage population mismatch",row.address+field*16);
                m.stop=true; return false;
            }
        }
        // Budget, release sleep (3-tick units, retail minimum 1) and the
        // wave-start on-screen count come from the reviewed stage table
        // (tools/balance/widescreen_balance_model.py). Release keeps each
        // boosted row's spawn tail near 115% of retail after the widened
        // gangs, capped at 135%; mines keep budget == on-screen count.
        r.w(row.address+16)=row.budget;
        r.w(row.address+48)=row.release;
        r.w(row.address+64)=row.onscreen;
        r.w(row.address+80)=row.delay;
    }
    // Widescreen movement: 30% faster, preserving directions and shoe advantage.
    {
        constexpr s32 expected[] = STV_ROM_expected_FFE1F8A0;
        for (u32 i=0; i<10; ++i) {
            const u32 address=0xffe1f8a0u+i*32;
            if (r.l(address)!=u32(expected[i])) {
                m.fault("widescreen player velocity table mismatch",address);
                m.stop=true; return false;
            }
            r.sl(address,u32(s32(s64(expected[i])*13/10)));
        }
    }
    {
        constexpr s32 expected[] = STV_ROM_expected_FFE1F9E0;
        for (u32 i=0; i<10; ++i) {
            const u32 address=0xffe1f9e0u+i*32;
            if (r.l(address)!=u32(expected[i])) {
                m.fault("widescreen player velocity table mismatch",address);
                m.stop=true; return false;
            }
            r.sl(address,u32(s32(s64(expected[i])*13/10)));
        }
    }
    {
        constexpr s32 expected[] = STV_ROM_expected_FFE1FB20;
        for (u32 i=0; i<10; ++i) {
            const u32 address=0xffe1fb20u+i*32;
            if (r.l(address)!=u32(expected[i])) {
                m.fault("widescreen player velocity table mismatch",address);
                m.stop=true; return false;
            }
            r.sl(address,u32(s32(s64(expected[i])*13/10)));
        }
    }
    {
        constexpr s32 expected[] = STV_ROM_expected_FFE1FC60;
        for (u32 i=0; i<10; ++i) {
            const u32 address=0xffe1fc60u+i*32;
            if (r.l(address)!=u32(expected[i])) {
                m.fault("widescreen player velocity table mismatch",address);
                m.stop=true; return false;
            }
            r.sl(address,u32(s32(s64(expected[i])*13/10)));
        }
    }
    m.enhanced_data = std::move(working);
    m.gfx = std::move(working_gfx);
    m.aimed_shot_pixels.reset();   // rebuilt from the new art on the first aimed shot
    m.static_data_replaced();
    return true;
}

static bool enhanced_actor_owner(const Machine& m,u32 parent,u32 image,u16 pid) {
    // Bind both live lists, the actor kind, saved image and reverse owner link.
    // This scoped check does not close arbitrary same-slot/same-object reuse.
    constexpr u32 process_first=0x01086790u, process_stride=0x5a0u;
    constexpr u32 object_first=0x010003a0u, object_stride=0x1f0u;
    auto process=[](u32 p){return p>=process_first && p<process_first+240*process_stride &&
                                  (p-process_first)%process_stride==0;};
    auto object=[](u32 p){return p>=object_first && p<object_first+420*object_stride &&
                                 (p-object_first)%object_stride==0;};
    auto word=[&](u32 p){return m.ram[(p-0x01000000u)>>4];};
    auto value=[&](u32 p){return u32(word(p)) | (u32(word(p+16))<<16);};
    if(!process(parent) || !object(image) || word(parent+0x20)!=pid ||
       value(parent+0xc0)!=image || value(image+0x160)!=parent)return false;
    bool parent_active=false;
    for(u32 p=value(0x01000000u),n=0;p && n<240;++n){
        if(!process(p))return false;
        if(p==parent){parent_active=true;break;}
        p=value(p);
    }
    if(!parent_active)return false;
    for(u32 p=value(0x01000040u),n=0;p && n<420;++n){
        if(!object(p))return false;
        if(p==image)return true;
        p=value(p);
    }
    return false;
}

bool enhanced_tank_reaction_parent(const Machine& m) {
    return enhanced_actor_owner(m,m.c.a[9],m.c.a[8],239);
}

bool enhanced_mutoid_lineup_parent(const Machine& m) {
    // SHAKEME/LINEBLY/L2UP/EYES read thirteen part pointers (TNKL..MHEAD) from
    // MUTPTR's PDATA. During the retail death sequence that process slot is
    // released and reused by explosion processes, so PID and saved A8 no longer
    // name the Mutoid while the PDATA part pointers survive. Bind the parts
    // themselves: TNKL must be the live 9801 tank half still linked to this
    // slot, and every part pointer must be an object block. A slot reused by an
    // actor that overwrote PDATA (blade PID 267: TNKL 00000103, TRSL 01000000)
    // is still rejected, so GANISAG never writes outside the object pool.
    constexpr u32 object_first=0x010003a0u, object_stride=0x1f0u;
    auto object=[](u32 p){return p>=object_first && p<object_first+420*object_stride &&
                                 (p-object_first)%object_stride==0;};
    auto value=[&](u32 p){const u32 i=(p-0x01000000u)>>4;return u32(m.ram[i]) | (u32(m.ram[i+1])<<16);};
    const u32 parent=m.c.a[13];
    if(parent<0x01086790u || parent>=0x010dad90u || (parent-0x01086790u)%0x5a0u)return false;
    for(u32 part=0;part<13;++part)if(!object(value(parent+0x100u+part*32u)))return false;
    const u32 tank=value(parent+0x100u);
    if(m.ram[(tank+0x150u-0x01000000u)>>4]!=0x9801 || value(tank+0x160u)!=parent)return false;
    for(u32 p=value(0x01000040u),n=0;p && n<420;++n){
        if(!object(p))return false;
        if(p==tank)return true;
        p=value(p);
    }
    return false;
}

u32 bcd_sub_clamped(u32 score, u32 amount) {
    if (score <= amount) return 0;  // 8-digit BCD orders like its integer value
    u32 out = 0, borrow = 0;
    for (int d = 0; d < 32; d += 4) {
        int digit = int((score >> d) & 0xfu) - int((amount >> d) & 0xfu) - int(borrow);
        borrow = digit < 0;
        if (borrow) digit += 10;
        out |= u32(digit) << d;
    }
    return out;
}

u32 bcd_to_u32(u32 bcd) {
    u32 v = 0;
    for (int d = 28; d >= 0; d -= 4) v = v * 10 + std::min((bcd >> d) & 0xfu, 9u);
    return v;
}

u32 u32_to_bcd(u32 value) {
    u32 out = 0;
    for (int d = 0; d < 32 && value; d += 4, value /= 10) out |= (value % 10) << d;
    return out;
}

u32 bcd_half(u32 bcd) { return u32_to_bcd(bcd_to_u32(bcd) / 2); }

u32 bcd_add_clamped(u32 a, u32 b) { return u32_to_bcd(std::min<u32>(bcd_to_u32(a) + bcd_to_u32(b), 99999999u)); }

u32 enhanced_continue_penalty_amount(u32 score_bcd, unsigned nth, u8 difficulty) {
    const DifficultyTuning& d = difficulty_tuning(difficulty);   // NORMAL: 15/25/35%, 100,000..1,500,000
    const u32 pct = d.continue_pct[nth <= 1 ? 0 : nth == 2 ? 1 : 2];
    const u64 cut = u64(bcd_to_u32(score_bcd)) * pct / 100 / 10000 * 10000;
    return u32_to_bcd(std::clamp<u32>(u32(cut), d.continue_min, d.continue_max));
}

void enhanced_continue_penalty(Machine& m, u32 player_data) {
    const u32 i = (player_data + 0x40u - 0x01000000u) >> 4;
    const u32 score = u32(m.ram[i]) | (u32(m.ram[i + 1]) << 16);
    const std::size_t p = player_data == 0x010863e0u;
    auto& taken = m.skill.continues[p];
    if (!score) {   // fresh join: retail cleared the score, and the last game's chain is not this one's
        taken = 0; m.skill.chain[p] = 0; m.skill.last_kill[p] = 0;
        return;
    }
    if (taken < 255) ++taken;
    const u32 next = bcd_sub_clamped(score, enhanced_continue_penalty_amount(score, taken, m.difficulty));
    m.ram[i] = u16(next);
    m.ram[i + 1] = u16(next >> 16);
}

bool enhanced_kill_points_halved(Machine& m) {
    return m.enhanced && enhanced_scene(m) && rb(m, 0x010de430u) == 0;   // BOSSON clear
}

namespace {
constexpr u32 kP1Data = 0x01086220u, kP2Data = 0x010863e0u, kStatus = 0x010ee600u;
// How many of a kind may be on the floor (SETMAX, ROBO.ASM:556), and how many are.
constexpr u32 kMaxHulk = 0x010de560u, kMaxRobot = 0x010f4570u, kMaxOrb = 0x010f3170u, kMaxFlyer = 0x010f45b0u;
constexpr u32 kMaxTank = 0x010eeac8u, kMaxShrapnel = 0x010eeb18u;
constexpr u32 kHulkCount = 0x010de5d8u, kRobotCount = 0x010f4550u;
constexpr u32 kWaveRam = 0x010ddef0u, kCircuitWord = 0x010eb610u;
constexpr u32 kPScore = 0x40u, kPLives = 0x140u;
constexpr u64 kChainWindow = 90;
u32 player_data_of(int p) { return p ? kP2Data : kP1Data; }

// ---- Team scale --------------------------------------------------------------------
// One model for every team: 1-4 humans with 0-4 AI companions, in every difficulty. The numbers
// are in include/stv/gsp/difficulty.hpp, measured room by room with a bot that plays through the
// controls (tools/lockstep/room_trial.cpp, docs/WIDESCREEN_BALANCE.md). Teams reach different
// rooms in a whole run, so only the same rooms may be compared.
//   crowd    enemies on the floor at once: what makes a room dangerous.
//   enemies  how many a room holds: what makes it long, since guns fire at a fixed rate.
//   inflow   how fast they arrive, percent: gang and mega-swarm sizes, release cadence, opening grace.
struct TeamScale {
    bool coop = false;
    u8 difficulty = 0;
    u32 bots = 0, extra = 0, inflow = 100;   // extra: humans past two (Widescreen players 3/4)
    u32 humans = 1;
    u32 crowd(u32 pct) const {   // floor limits
        const u32 d = std::min<u32>(difficulty, 2u);
        return pct * kHumanCrowdPct[d][std::min(humans, 4u) - 1u] / 100u * companion_share(kCompanionCrowdPct[d][bots], humans) / 100u;
    }
    u32 with_bots(u32 v) const { return extra_human_enemies(companion_enemies(v, bots, humans), extra); }   // enemy counts
    u32 armour(u32 v) const { return companion_armour(companion_armour(v, bots), extra); }                     // hits to kill
    u32 award(u32 v) const { return companion_award(v, bots, humans) * kExtraHumanAwardPct[extra] / 100u; }   // points a kill pays
};
TeamScale team_scale(Machine& m) {
    TeamScale t;
    const u16 status = m.rw(kStatus);
    const u32 humans = u32(extra_players_humans(m, status));   // 1-4; retail STATUS alone without players 3/4
    t.difficulty = m.difficulty;
    t.humans = std::max(humans, 1u);
    t.coop = humans >= 2u;
    t.extra = humans > 2u ? humans - 2u : 0u;
    t.bots = u32(std::clamp(m.companions.active_count_for_players(status), 0, kMaxCompanions));
    t.inflow = difficulty_tuning(m.difficulty).inflow + (t.coop ? u32(kCoopInflow) : 0u) + kCompanionInflow[t.bots] / t.humans +
               kExtraHumanInflow[m.difficulty < kDifficultyCount ? m.difficulty : 0][t.extra];
    return t;
}
// A skill bonus (room clear, chain) in points: scaled by the difficulty and by the share of a
// room's score a team with AI companions keeps, rounded down to 10. NORMAL without companions: unchanged.
u32 scaled_bonus(Machine& m, u32 points) {
    const TeamScale team = team_scale(m);
    const u64 v = u64(points) * difficulty_tuning(m.difficulty).bonus_pct / 100u * companion_share(kCompanionScorePct[team.bots], team.humans) / 100u;
    return u32(v / 10u * 10u);
}
// Score extra lives. Retail awards one each time the score passes PNEXTREP (player data + 0x120)
// and moves it up 1,500,000. HARD keeps one of every two of those steps and INSANE one of every
// four: a threshold off the difficulty's grid (multiples of life_steps x 1,500,000 counted from
// zero) moves up to the next one on it. NORMAL: unchanged.
constexpr u32 kPNextRep = 0x120u, kLifeStep = 1500000u;
u32 extra_life_grid(const Machine& m, u32 nextrep_bcd) {
    const u32 steps = difficulty_tuning(m.difficulty).life_steps;
    const u32 next = bcd_to_u32(nextrep_bcd);
    if (steps <= 1u || !next) return nextrep_bcd;
    const u32 over = (next / kLifeStep) % steps;
    return over ? u32_to_bcd(std::min<u32>(next + (steps - over) * kLifeStep, 99999999u)) : nextrep_bcd;
}
void hold_extra_life_step(Machine& m, u32 pdata) {
    const u32 i = (pdata + kPNextRep - 0x01000000u) >> 4;
    const u32 now = u32(m.ram[i]) | (u32(m.ram[i + 1]) << 16);
    const u32 held = extra_life_grid(m, now);
    if (held != now) { m.ram[i] = u16(held); m.ram[i + 1] = u16(held >> 16); }
}
void add_score(Machine& m, int p, u32 bcd) {
    if (!bcd) return;
    const u32 i = (player_data_of(p) + kPScore - 0x01000000u) >> 4;
    const u32 next = bcd_add_clamped(u32(m.ram[i]) | (u32(m.ram[i + 1]) << 16), bcd);
    m.ram[i] = u16(next); m.ram[i + 1] = u16(next >> 16);
}
void settle_chain(Machine& m, int p) {
    auto& k = m.skill;
    const std::size_t i = std::size_t(p);
    const u32 bonus = u32_to_bcd(scaled_bonus(m, bcd_to_u32(enhanced_chain_bonus(k.chain[i]))));
    if (bonus) {
        add_score(m, p, bonus);
        auto& r = m.score_report;
        r.chain_frame[i] = m.frame_number ? m.frame_number : 1;
        r.chain_kills[i] = k.chain[i];
        r.chain_bonus[i] = bcd_to_u32(bonus);
        r.chain_room[i] += r.chain_bonus[i];
    }
    k.chain[i] = 0;
}
constexpr u32 kWaveWord = 0x010eb630u;
constexpr u32 kRandLong = 0x01085220u;           // UTIL.ASM:RAND retail PRNG state
constexpr u32 kMoneyActive = 1u << 6, kMoneyDone = 1u << 7, kEncorePending = 1u << 20;
constexpr u32 kMoneySeenMask = 0x0fu;            // bits 0-3: eligible rooms visited this floor
constexpr u32 kMoneyLastWaveMask = 0x1fu << 21;  // bits 21-25: last eligible wave (0 = none)
constexpr u32 kMoneyTargetShift = 26u;
constexpr u32 kMoneyTargetMask = 0x0fu << kMoneyTargetShift; // bits 26-29: target rank (2..10, 0 = unrolled)
constexpr u32 kMoneyFloorMask = kMoneySeenMask | kMoneyActive | kMoneyDone | 0xff00u | kMoneyLastWaveMask | kMoneyTargetMask;
bool boss_room(u32 c, u32 w) { return (c == 0 && w == 10) || (c == 1 && w == 7) || (c == 2 && (w == 7 || w == 21)); }
bool prize_room(u32 c, u32 w) { return (c == 0 && w == 5) || (c > 0 && (w == 12 || w == 14)); }   // ROBO.ASM O_ITEMS rooms
// Final eligible combat room before the stage's final boss on every legal route:
// C1 wave 9 (before wave 10), C2 wave 6 (before wave 7), C3 wave 20 (before wave 21).
bool stage_last_eligible_room(u32 c, u32 w) { return (c == 0 && w == 9) || (c == 1 && w == 6) || (c == 2 && w == 20); }
// Maximum eligible-room rank reachable in each stage (non-first ranks are 2..max):
// C1 has 5-6 eligible rooms per path, C2 has 7-8, C3 has 9-10.
u32 money_max_rank(u32 circuit) { return circuit == 0 ? 6u : circuit == 1 ? 8u : 10u; }
// Per-floor money-room rank, rolled when entering the first non-first eligible
// room (seen == 2) so Room 1's live frame, CPU cycles, retail RAND, swarm RNG,
// chosen exit wave and both live scores feed a full SplitMix64 hash. Replays
// and online lockstep stay 100% deterministic while every run lands
// unpredictably across all non-first eligible rooms of the stage (2..max_rank).
u32 money_target(Machine& m, u32 circuit, u32 season, u32 wave) {
    auto score = [&](u32 data) {
        const u32 a = data + kPScore;
        return u64(bcd_to_u32(rlong(m, a)));
    };
    auto mix = [](u64 z) {
        z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
        z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
        return z ^ (z >> 31);
    };
    u64 x = mix(m.frame_number + 0x9e3779b97f4a7c15ull);
    x ^= mix(m.c.cyc + 0x517cc1b727220a95ull);
    x ^= mix((u64(rlong(m, kRandLong)) << 32) | u64(m.combat_wave.swarm_rng));
    x ^= mix((u64(circuit + 1) << 40) | (u64(season + 1) << 24) | (u64(wave) << 8) |
             u64(m.skill.continues[0] ^ (m.skill.continues[1] << 4)));
    x ^= mix((score(kP1Data) << 32) ^ score(kP2Data));
    x = mix(x);
    const u32 span = money_max_rank(circuit) - 1u;  // C1: 5 (2..6), C2: 7 (2..8), C3: 9 (2..10)
    return 2u + u32(((x >> 32) * u64(span)) >> 32);
}
}  // namespace

u32 enhanced_skill_bonus(Machine& m, u32 points) { return scaled_bonus(m, points); }
u32 enhanced_chain_bonus(unsigned kills) {
    return kills < 10 ? 0 : u32_to_bcd(std::min(25000u, 200u * (kills - 9)));
}

u32 enhanced_kill_award(Machine& m, u32 amount_bcd, u32 player_data, u32 enemy_object) {
    if (!m.enhanced || !enhanced_scene(m)) return amount_bcd;
    // A player 3/4 shot marked this enemy: the award (scaled as below) is theirs and the
    // retail SCRADD2 that follows adds nothing to P1/P2.
    if (enemy_object && m.xplayers.joined_count()) {
        u32 paid = amount_bcd;
        if (!rb(m, 0x010de430u)) {
            const TeamScale team = team_scale(m);
            u32 v = bcd_to_u32(amount_bcd) * difficulty_tuning(m.difficulty).award_pct[team.coop ? 1 : 0] / 100u;
            v = team.award(v);
            paid = u32_to_bcd(enhanced_money_room(m) ? v * 2 : v);
        }
        paid = u32_to_bcd(bcd_to_u32(paid) * extra_players_team_factor(m, false));   // SCRADD2's co-op doubling
        if (extra_players_take_award(m, enemy_object, paid)) return 0;
    }
    if (player_data == kP1Data || player_data == kP2Data) {
        const std::size_t p = player_data == kP2Data;
        auto& k = m.skill;
        if (k.chain[p] && m.frame_number - k.last_kill[p] > kChainWindow) settle_chain(m, int(p));
        if (k.chain[p] < 0xffff) ++k.chain[p];
        k.last_kill[p] = m.frame_number;
        hold_extra_life_step(m, player_data);   // before SCRADD compares the score with PNEXTREP
    }
    // SCRADD2 doubles for STATUS 3 only; a team of one retail player and players 3/4 is co-op too.
    const u32 co = extra_players_team_factor(m, true);
    if (rb(m, 0x010de430u)) return co == 1u ? amount_bcd : u32_to_bcd(bcd_to_u32(amount_bcd) * co);   // boss active: retail award
    const u32 v = bcd_to_u32(amount_bcd) * co;
    // A room holds more enemies than in Classic, so each pays a share of the retail points: the
    // difficulty's (award_pct; retail SCRADD2 doubles kills in co-op), spread over the enemies a
    // team brings, and with AI companions only kCompanionScorePct of the room's score.
    const TeamScale team = team_scale(m);
    u32 paid = v * difficulty_tuning(m.difficulty).award_pct[team.coop ? 1 : 0] / 100u;
    paid = team.award(paid);
    return u32_to_bcd(enhanced_money_room(m) ? paid * 2 : paid);
}

unsigned enhanced_season(const Machine& m) { return (m.skill.meta >> 16) & 15u; }
// BTOF (WAVES.ASM:3576) runs on every scroll frame and moves each on-screen room tile
// with Z >= ZID from BAKLST to OBJLST (PUTOBJ: OID CLSNEUT|TYPNEUT|SUBNEW, Z + 128).
// DISP_DEL walks only BAKLST, so those tiles stay allocated after they scroll away,
// still owning their BAKBITS bit. The 16:9 view transfers more tiles per frame and a
// long passage exhausts the 420-object pool: ADDBLOCK's GETOBJ then fails for the next
// room's trim, and the later class purge frees tiles without clearing their bits, so
// DISP_ADD never adds those blocks again (gaps in the top wall and door lintels).
// At BTOF entry, before its BGND_UD1, release the plain transferred tiles that are off
// screen exactly as DISP_DEL would (bit cleared, object to OFREE). Tiles PUTOBJ keeps a
// pointer to (faces 244/245; gates, meters, gals and MC carry other Z) are never freed.
void enhanced_release_offscreen_tiles(Machine& m) {
    constexpr u32 kObjLst = 0x01000040u, kFree = 0x01000060u, kWorld = 0x01000280u;
    constexpr u32 kBits = 0x010dadd0u, kBitCount = 10000u;
    constexpr int kMargin = 64, kViewW = 0x218, kViewH = 256;
    auto rl = [&](u32 a) { return u32(m.rw(a)) | (u32(m.rw(a + 16)) << 16); };
    auto wl = [&](u32 a, u32 v) { m.ww(a, u16(v)); m.ww(a + 16, u16(v >> 16)); };
    const int wx = int(s16(m.rw(kWorld))), wy = int(s16(m.rw(kWorld + 16)));
    const int x0 = wx - kMargin, x1 = wx + kViewW + kMargin, y0 = wy - kMargin, y1 = wy + kViewH + kMargin;
    // Only while the pool runs low: an early release makes the block scanner add the tile again,
    // and that extra work lagged rightward room scrolls by five ticks (entrance landing drift).
    constexpr u32 kLowWater = 96;
    u32 spare = 0;
    for (u32 f = rl(kFree); f && spare < kLowWater; f = rl(f)) ++spare;
    if (spare >= kLowWater) return;
    u32 prev = kObjLst;
    for (u32 n = 0; n <= object_slots; ++n) {
        const u32 t = rl(prev);
        if (!t) return;
        const u32 d = t - object_pool_base;
        if (d >= object_slots * object_stride || d % object_stride) return;   // not a pool list: leave it alone
        const u32 link = rl(t + 0x160);   // OPLINK: ADDBLOCK's BAKBITS pointer
        const u16 z = m.rw(t + 0xa0);
        if (link - kBits < kBitCount && m.rw(t + 0x150) == 0x0006u && z >= 228 && z != 244 && z != 245) {
            const int x = int(s16(m.rw(t + 0x70))), y = int(s16(m.rw(t + 0x90)));
            const int w = int(m.rw(t + 0xf0)), h = int(m.rw(t + 0x100));
            if (x > x1 || y > y1 || x + w < x0 || y + h < y0) {
                wl(prev, rl(t));                       // unlink from OBJLST
                const u32 bit = link + 7u;             // the sign bit ADDBLOCK's MOVB sets
                m.ww(bit & ~15u, u16(m.rw(bit & ~15u) & ~(1u << (bit & 15u))));
                wl(t, rl(kFree)); wl(kFree, t);        // onto the free stack, as DISP_DEL
                continue;
            }
        }
        prev = t;
    }
}
// Collected cash, keys, extra lives, floor items and prizes no longer fly to the
// player's TV monitor (the pickup's cash animation is the feedback). Score, lives
// and KOFFC2's KILL of the floor-item process have already run at these sites.
u32 enhanced_skip_reward_flight(Machine& m, u32 pc) {
    switch (pc) {
    case 0xffe2d580u: return 0xffe2d6b0u;   // KOFFC  -> DNSLPC: DELOBJ, DIE
    case 0xffe2d780u: return 0xffe2d8b0u;   // KOFFC2 -> NSLPC:  DELOBJ, DIE
    case 0xffe2e040u:                       // KOFF SLP: arrive now, keep the monitor gift display
        m.ww(m.c.a[8] + 0x90u, u16(m.c.a[11]));   // OYPOS = arrival line (A11)
        return 0xffe2e090u;                 // SLP2
    }
    return 0;
}

// WAVES.ASM CTP (L8 FFE7DFC0: MOVB @CANT2,A0): player-initiated skip of the
// end-of-circuit bonus results rack-up. Widescreen-only: gated by m.enhanced &&
// m.bonus_skip_enabled so Classic 4:3 / reference_l8 retains exact retail behavior.
// When an active player presses their START bit
// (P1 IN1 bit 2 / P2 IN1 bit 5, ignored by retail P1START/P2START once active),
// settle every unpaid prize and cash bonus identically to RACKUP/ADDIT/SCRADD3
// (including extra lives), cleanly retire bonus processes, prize icons and any
// still-running boss-exit SCRIPTPLAY scripts, silence BONS1 via ONESND(YAMOFF),
// and return into the retail CTP exit (FFE7E000 -> 40-frame fadeout -> F0
// studio podium -> walkout -> Wave 1).
u32 enhanced_bonus_results_skip(Machine& m) {
    if (!m.enhanced || !m.bonus_skip_enabled) return 0;
    if (game_scene_state(m) != 0x18u) return 0;
    if (rb(m, 0x010eb608u) == 0) return 0; // CANT2
    const u16 status = m.rw(0x010ee600u);  // STATUS (bit 0 = P1, bit 1 = P2)
    if ((status & 3u) == 0) return 0;
    const u16 pressed = u16(~m.ports[1]);  // active-low retail IN1
    const bool p1_skip = (status & 1u) != 0 && (pressed & 0x0004u) != 0;
    const bool p2_skip = (status & 2u) != 0 && (pressed & 0x0020u) != 0;
    if (!p1_skip && !p2_skip) return 0;

    constexpr u32 kActive = 0x01000000u, kFree = 0x01000020u;
    constexpr u32 kObjLst = 0x01000040u, kOFree = 0x01000060u;
    constexpr u32 kProcBase = 0x01086790u, kProcStride = 0x5a0u, kProcSlots = 240u;
    constexpr u32 kP1Ctrl = 0x010865b0u, kP2Ctrl = 0x010865c0u;
    constexpr u32 kP1Bon = 0x010eb4e0u, kP2Bon = 0x010eb500u;
    constexpr u32 kP1Pz1 = 0x010ee550u, kP2Pz1 = 0x010ee578u;
    constexpr u32 kPlyrObjs = 0x010dd780u;
    constexpr u32 kRackupInitPc = 0xffe81570u, kRackupSleepPc = 0xffe819c0u;
    constexpr u32 kPeed1Wake = 0xffe84460u, kPeed2Wake = 0xffe84710u;
    constexpr u32 kArmFranimRet = 0xffe84880u;
    constexpr u32 kCant2 = 0x010eb608u, kSoundSup = 0x010865f0u;
    constexpr u32 kYamOff = 0xffe61db0u, kOneSnd = 0xffe609e0u, kCtpExit = 0xffe7e000u;

    auto valid_proc = [&](u32 p) {
        if (p < kProcBase) return false;
        const u32 off = p - kProcBase;
        return off < kProcSlots * kProcStride && (off % kProcStride) == 0;
    };
    auto valid_obj = [&](u32 o) {
        if (o < object_pool_base) return false;
        const u32 off = o - object_pool_base;
        return off < object_slots * object_stride && (off % object_stride) == 0;
    };

    // Pass 1: inspect RACKUP processes so settlement matches retail even if skipped
    // before RACKUP wakes from SLEEP 120 or if a 2nd player joined mid-screen.
    bool has_rackup[2]{false, false};
    bool bon_uninitialized[2]{false, false};
    int unrun_rackup_init = 0;
    for (u32 p = rlong(m, kActive), guard = 0; p && guard < kProcSlots; ++guard, p = rlong(m, p)) {
        if (!valid_proc(p)) break;
        if (m.rw(p + 0x20u) != 0x010du) continue; // BON1PID
        const u32 pa9 = rlong(m, p + 0xa0u);
        const u32 wake = rlong(m, p + 0xe0u);
        if (pa9 == kP1Bon || pa9 == kP2Bon) {
            const int idx = (pa9 == kP2Bon) ? 1 : 0;
            has_rackup[idx] = true;
            if (wake == kRackupInitPc) {
                ++unrun_rackup_init;
                bon_uninitialized[idx] = true;
            } else if (wake == kRackupSleepPc) {
                bon_uninitialized[idx] = true;
            }
        }
    }
    if (unrun_rackup_init > 0) {
        constexpr u32 kAddAddrs[8] = {
            0x010ee550u, 0x010ee558u, 0x010ee560u,
            0x010ee578u, 0x010ee580u, 0x010ee588u,
            0x010ee568u, 0x010ee590u,
        };
        for (int n = 0; n < unrun_rackup_init; ++n)
            for (u32 addr : kAddAddrs)
                wb(m, addr, u32(u8(rb(m, addr) + 10u)));
    }

    // Settle all remaining unpaid prizes & cash for every player owned by RACKUP.
    for (int idx = 0; idx < 2; ++idx) {
        if (!has_rackup[idx]) continue;
        const u32 base = idx ? kP2Pz1 : kP1Pz1;
        const u32 bon_addr = idx ? kP2Bon : kP1Bon;
        const u32 pdata = idx ? kP2Data : kP1Data;
        const u32 pz1 = rb(m, base + 0x00u) & 0xffu;
        const u32 pz2 = rb(m, base + 0x08u) & 0xffu;
        const u32 pz3 = rb(m, base + 0x10u) & 0xffu;
        // P1CSH (0x010ee568) is byte-aligned (bit offset 8), so read via unaligned 16-bit field.
        const u32 csh = rfield(m, base + 0x18u, 16) & 0x3ffu;
        const u32 total_earned = pz1 * 2000u + pz2 * 2500u + pz3 * 2500u + csh * 900u;
        const u32 paid = bon_uninitialized[idx] ? 0u : rlong(m, bon_addr);
        const u32 remaining = total_earned > paid ? (total_earned - paid) : 0u;
        wlong(m, bon_addr, total_earned);
        if (remaining > 0) {
            const u32 score_addr = pdata + kPScore;
            const u32 old_bcd = rlong(m, score_addr);
            const u32 new_bcd = bcd_add_clamped(old_bcd, u32_to_bcd(remaining));
            wlong(m, score_addr, new_bcd);
            u32 nextrep = rlong(m, pdata + 0x120u);
            for (int guard = 0; guard < 16 && nextrep && new_bcd >= nextrep; ++guard) {
                const u16 lives = m.rw(pdata + kPLives);
                m.ww(pdata + kPLives, u16(lives + 1u));
                const u32 stepped = extra_life_grid(m, bcd_add_clamped(nextrep, 0x01500000u));
                wlong(m, pdata + 0x120u, stepped);
                if (stepped == nextrep) break;
                nextrep = stepped;
            }
        }
    }

    // Pass 2: unlink bonus processes and any active boss-exit SCRIPTPLAY scripts.
    // Never unlink c.a[13] (the CTP process currently executing).
    std::array<u32, 8> extra_del_objs{};
    std::size_t extra_del_count = 0;
    bool killed_scriptplay = false;
    u32 prev = kActive;
    for (u32 guard = 0; guard < kProcSlots; ++guard) {
        const u32 p = rlong(m, prev);
        if (!p || !valid_proc(p)) break;
        const u32 next = rlong(m, p);
        bool kill = false;
        if (p != m.c.a[13]) {
            const u16 pid = m.rw(p + 0x20u);
            const u32 wake = rlong(m, p + 0xe0u);
            if (pid == 0x010du || pid == 0x010cu || pid == 0x010bu || pid == 0x00f9u) {
                kill = true;
            } else if (pid == 0x0000u) {
                if (wake >= 0xffe83900u && wake <= 0xffe84960u) {
                    kill = true;
                    if ((wake == kPeed1Wake || wake == kPeed2Wake) && extra_del_count < extra_del_objs.size()) {
                        const u32 hobj = rlong(m, p + 0xa0u); // PA9 = HEDS1 object
                        if (valid_obj(hobj)) extra_del_objs[extra_del_count++] = hobj;
                    }
                } else if (wake >= 0xffe9e860u && wake <= 0xffe9f3a0u) {
                    const u32 pa8 = rlong(m, p + 0xc0u);
                    if (pa8 == kP1Ctrl || pa8 == kP2Ctrl) {
                        kill = true;
                        killed_scriptplay = true;
                    }
                } else {
                    const u32 psptr = rlong(m, p + 0x40u);
                    if (psptr >= p + 0x100u && psptr <= p + kProcStride && ((psptr - p) & 0x1fu) == 0) {
                        for (u32 sp = psptr; sp + 0x20u <= p + kProcStride; sp += 0x20u) {
                            if (rlong(m, sp) == kArmFranimRet) { kill = true; break; }
                        }
                    }
                }
            }
        }
        if (kill) {
            wlong(m, prev, next);
            wlong(m, p, rlong(m, kFree));
            wlong(m, kFree, p);
            continue;
        }
        prev = p;
    }

    if (killed_scriptplay) {
        m.ww(kP1Ctrl, 0);
        m.ww(kP2Ctrl, 0);
        for (u32 idx = 0; idx < 2; ++idx) {
            const u32 torso = rlong(m, kPlyrObjs + idx * 0x20u);
            if (!valid_obj(torso)) continue;
            wlong(m, torso + 0x20u, 0); // OXVEL
            wlong(m, torso + 0x40u, 0); // OYVEL
            const u32 pproc = rlong(m, torso + 0x160u);
            if (valid_proc(pproc)) {
                const u32 legs = rlong(m, pproc + 0x120u);
                if (valid_obj(legs)) {
                    wlong(m, legs + 0x20u, 0);
                    wlong(m, legs + 0x40u, 0);
                }
            }
        }
    }

    // Pass 3: unlink DRWPIC prize icons (OID 0x0a/0x0b) and PEED1/PEED2 HEDS1
    // objects that RACKUP/PEED would have removed before clearing CANT2.
    auto want_del_obj = [&](u32 o) {
        const u16 oid = m.rw(o + 0x150u);
        if (oid == 0x000au || oid == 0x000bu) return true;
        for (std::size_t i = 0; i < extra_del_count; ++i)
            if (extra_del_objs[i] == o) return true;
        return false;
    };
    u32 oprev = kObjLst;
    for (u32 guard = 0; guard < object_slots; ++guard) {
        const u32 o = rlong(m, oprev);
        if (!o || !valid_obj(o)) break;
        const u32 next = rlong(m, o);
        if (want_del_obj(o)) {
            if (m.on_object) m.on_object(ObjectEvent::Retire, o, 0);
            wlong(m, oprev, next);
            m.ww(o + 0xb0u, u16(m.rw(o + 0xb0u) & ~0x8000u)); // clear M_INUSE
            wlong(m, o, rlong(m, kOFree));
            wlong(m, kOFree, o);
            continue;
        }
        oprev = o;
    }

    wb(m, kCant2, 0);
    m.ww(kSoundSup, 0);
    push(m, m.c, kCtpExit);
    m.c.a[0] = kYamOff;
    return kOneSnd;
}

bool enhanced_money_room(const Machine& m) {
    if (!m.enhanced || !(m.skill.meta & kMoneyActive)) return false;
    auto ram_w = [&](u32 a) -> u16 { return m.ram[(a - 0x01000000u) >> 4]; };
    auto ram_b = [&](u32 a) -> u8 { return u8((ram_w(a & ~15u) >> (a & 8u)) & 0xffu); };
    const u32 circuit = std::min<u32>(ram_w(kCircuitWord), 2u), wave = ram_w(kWaveWord);
    if (wave <= 1 || boss_room(circuit, wave) || prize_room(circuit, wave) ||
        (circuit == 2 && wave == 22) || ram_b(0x010de430u) != 0)
        return false;
    return true;
}

void enhanced_encore(Machine& m) {
    if (!m.enhanced) return;
    auto& meta = m.skill.meta;
    const u32 season = std::min(enhanced_season(m) + 1, 9u);
    meta = (meta & ~(0xfu << 16)) | (season << 16) | kEncorePending;
    m.ww(kCircuitWord, 0);
    m.score_report.season_frame = m.frame_number ? m.frame_number : 1;
}

void enhanced_wave_start(Machine& m) {
    if (!m.enhanced || !enhanced_scene(m)) return;
    const bool coop = extra_players_humans(m, m.rw(kStatus)) >= 2;   // two humans, players 3/4 included
    auto& meta = m.skill.meta;
    const u32 circuit = std::min<u32>(m.rw(kCircuitWord), 2u), wave = m.rw(kWaveWord);
    if (circuit == 0 && wave == 1) {   // a new game, or the first room of an encore season
        if (!(meta & kEncorePending)) meta &= ~(0xfu << 16);
        meta &= ~kEncorePending;
        // A new game reuses floor marker 1. Clear all floor-scoped money state
        // so the first floor is re-rolled like every other floor.
        meta &= ~kMoneyFloorMask;
    }
    const u32 season = enhanced_season(m);
    // One DOUBLE MONEY room per stage: any non-first eligible room (never room 1,
    // never a boss, prize or secret room). The target rank is rolled when entering
    // the first non-first eligible room (after Room 1) so live Room 1 play seeds it;
    // on shorter prize-room routes, the stage's final eligible room guarantees it
    // still fires if the rolled rank wasn't reached yet.
    const u32 marker = season * 3 + circuit + 1;
    if (((meta >> 8) & 0xffu) != marker) {
        meta = (meta & ~kMoneyFloorMask) | (marker << 8);
    }
    meta &= ~kMoneyActive;
    if (!boss_room(circuit, wave) && !prize_room(circuit, wave) && !(circuit == 2 && wave == 22)) {
        const u32 last = (meta & kMoneyLastWaveMask) >> 21;
        u32 target = (meta & kMoneyTargetMask) >> kMoneyTargetShift;
        if (wave == last) {
            // A death/continue reloads the same room: it keeps its rank, and a
            // money room stays a money room when it is replayed (never room 1).
            const u32 seen = meta & kMoneySeenMask;
            if (wave > 1 && seen >= 2 && target != 0 && seen == target) meta |= kMoneyActive;
        } else {
            const u32 seen = std::min<u32>((meta & kMoneySeenMask) + 1, 15u);
            meta = (meta & ~kMoneySeenMask) | seen;
            meta = (meta & ~kMoneyLastWaveMask) | (std::min<u32>(wave, 0x1fu) << 21);
            if (wave > 1 && seen >= 2) {
                if (target == 0) {
                    target = money_target(m, circuit, season, wave);
                    meta = (meta & ~kMoneyTargetMask) | ((target << kMoneyTargetShift) & kMoneyTargetMask);
                }
                if (!(meta & kMoneyDone) && (seen == target || stage_last_eligible_room(circuit, wave))) {
                    if (seen != target) {
                        meta = (meta & ~kMoneyTargetMask) | ((seen << kMoneyTargetShift) & kMoneyTargetMask);
                    }
                    meta |= kMoneyActive | kMoneyDone;
                }
            }
        }
    }
    m.score_report.chain_room = {};
    const TeamScale team = team_scale(m);
    const u32 bots = team.bots;
    const DifficultyTuning& tune = difficulty_tuning(m.difficulty);
    const bool insane = m.difficulty == kDifficultyInsane;
    // Specialist hits and tank fire from the operator's CMOS difficulty (never compounding), then
    // the limits on the floor.
    {
        u32 diff = 3u;
        if (m.cmos.size() >= 0x1400u + 16u * 4u) {
            u32 lives_adj = 0u, diff_adj = 0u;
            for (int i = 0; i < 4; ++i) {
                lives_adj = (lives_adj << 8) | (m.cmos[0x1400u + 15u * 4u + u32(i)] & 0xffu);
                diff_adj  = (diff_adj  << 8) | (m.cmos[0x1400u + 13u * 4u + u32(i)] & 0xffu);
            }
            if (lives_adj > 0u && lives_adj <= 10u && diff_adj <= 10u) diff = diff_adj;
        }
        static constexpr u16 kHitFat[11]   = {1, 3, 6, 8, 9, 10, 12, 15, 18, 20, 20};
        static constexpr u16 kHitTnk[11]   = {3, 6, 12, 17, 20, 25, 30, 35, 45, 50, 50};
        static constexpr s16 kTankDiff[11] = {-3, -2, -1, -1, 0, 0, 1, 2, 3, 4, 4};
        static constexpr s16 kTankDly2[11] = {12, 11, 10, 9, 8, 8, 7, 6, 5, 4, 4};
        u32 fat_hp = u32(kHitFat[diff]) * (circuit == 0u ? 150u : circuit == 1u ? 175u : 200u) / 100u;
        u32 tnk_hp = u32(kHitTnk[diff]) * (circuit == 0u ? 145u : circuit == 1u ? 165u : 190u) / 100u;
        if (coop)   { fat_hp = fat_hp * 5u / 4u; tnk_hp = tnk_hp * 5u / 4u; }
        if (season) { fat_hp = fat_hp * (5u + season) / 5u; tnk_hp = tnk_hp * (5u + season) / 5u; }
        // The difficulty's armour, then +7.5% per AI companion and per human past two.
        fat_hp = (fat_hp * tune.hp_pct + 50u) / 100u; tnk_hp = (tnk_hp * tune.hp_pct + 50u) / 100u;
        fat_hp = team.armour(fat_hp); tnk_hp = team.armour(tnk_hp);
        m.ww(0x010de360u, u16(std::clamp<u32>(fat_hp, 1u, insane ? 48u : 42u)));  // FATHITS
        m.ww(0x010de350u, u16(std::clamp<u32>(tnk_hp, 3u, insane ? 80u : 75u)));  // TNKHITS
        const int td1 = std::clamp<int>(int(kTankDiff[diff]) + int(tune.tank_burst[circuit]) + int(season),
                                        insane ? 2 : -2, 10);
        const int td2 = std::clamp<int>(int(kTankDly2[diff]) - int(tune.tank_fast[circuit]) - (season ? 1 : 0), 4, 12);
        m.ww(0x010de320u, u16(s16(td1))); // TANKDIFF (added to tank burst shots)
        m.ww(0x010de330u, u16(s16(td2))); // TANKDIFF2 (frames between tank cannonballs)
        if (!boss_room(circuit, wave) && !(circuit == 2u && wave == 22u)) {
            // Limits on the floor. SETMAX has just stored the stage's own, which the static tables widen
            // to 104-120 at once (what INSANE needs); each difficulty and team fills part of that.
            const auto limit = [&](u32 address, u32 pct, u32 floor) {
                const u32 max = rb(m, address);
                if (max > 2u && max < 128u) wb(m, address, u8(std::clamp<u32>((max * pct + 50u) / 100u, std::min(floor, max), 120u)));
            };
            const u32 crowd = team.crowd(tune.crowd_pct[circuit]);
            limit(kMaxHulk, crowd, 12u);
            limit(kMaxRobot, crowd * tune.robot_pct / 100u, 10u);
            limit(kMaxOrb, crowd, 8u);
            limit(kMaxFlyer, crowd, 8u);
            wb(m, kMaxTank, u8(std::min<u32>(rb(m, kMaxTank) + tune.tanks[circuit] + (coop ? 1u : 0u) + (season ? 1u : 0u), 8u)));
            if (circuit == 0u) limit(kMaxShrapnel, crowd * 5u / 4u, 3u);
            else wb(m, kMaxShrapnel, u8(std::min<u32>(rb(m, kMaxShrapnel) + tune.shrapnel + (coop ? 2u : 0u) + season + bots / 2u, 24u)));
        }
    }
    u32 budget = 0;
    // Counts: the difficulty's share of the stage tables, x1.60 (specialists x1.35) for two humans,
    // +25% per encore season, then the companions' and players 3/4's shares. ROBOTS.ASM:929 and
    // SNAKE.ASM:392 are widened to 0x7fff in Widescreen, so counts pass 1023 cleanly.
    const auto team_count = [&](u32 v, bool specialist) {
        const u32 num = coop ? (specialist ? u32(kCoopSpecialistPct) : u32(kCoopEnemyPct)) : 100u;
        return team.with_bots(v * num / 100u * (4u + season) / 4u);
    };
    const auto ordinary_type = [](u16 type) { return type == 6 || type == 10 || type == 2 || type == 16; };   // grunts, robots, orbs, snakes
    u32 crowd_total = 0, keep_pct = 1000u;   // per mille
    const auto ordinary_count = [&](u16 type, u32 n) {
        if (type == 10) n = n * tune.robot_pct / 100u;
        return team_count(scaled_count(n, difficulty_budget_pct(m.difficulty, circuit, wave, season)), false);
    };
    for (u32 r = 0; r < 8 && m.rw(kWaveRam + r * 96); ++r)
        if (const u16 type = m.rw(kWaveRam + r * 96); ordinary_type(type)) crowd_total += ordinary_count(type, m.rw(kWaveRam + r * 96 + 16));
    if (const u32 full = team_count(tune.soft_cap, false); crowd_total > full) keep_pct = 500u + 500u * full / crowd_total;
    for (u32 r = 0; r < 8; ++r) {
        const u32 rec = kWaveRam + r * 96;
        const u16 type = m.rw(rec);
        if (!type) break;
        const bool ordinary = ordinary_type(type);
        const bool squad = type == 12 || type == 13 || type == 14;                 // Galaga flyers, spiders, saucers
        const bool specialist = type == 3 || type == 4;                            // tanks, Mr. Shrapnel
        if (!ordinary && !squad && !specialist) continue;
        u32 n = m.rw(rec + 16);
        n = ordinary ? scaled_count(ordinary_count(type, n) * keep_pct, 10u) / 100u : team_count(scaled_count(n, tune.special_pct), specialist);
        n = std::clamp<u32>(n, m.rw(rec + 16) ? 1u : 0u, 0x7fffu);
        m.ww(rec + 16, u16(n));
        if (team.inflow != 100u) {
            // A bigger team or a harder difficulty is fed faster (shorter release cycle); NORMAL solo slower.
            const u32 rate = m.rw(rec + 48);
            const u32 min_rate = (type == 16u) ? 5u : 2u;
            if (rate > min_rate) {
                const u32 faster = std::max<u32>(min_rate, rate * 100u / team.inflow);
                m.ww(rec + 48, u16(faster));
                const u32 cntr = m.rw(rec + 80);
                if (cntr > faster) m.ww(rec + 80, u16(faster));
            }
        }
        // Weighted room budget for the par timer: grunts/robots/snakes 1, orbs 2,
        // Galaga squads 2, Mr. Shrapnel 8, tanks 15.
        budget += (type == 2 || squad) ? n * 2u : type == 4 ? n * 8u : type == 3 ? n * 15u : n;
    }
    // Configure per-room combat Spinning Razor (CHASER) director and swarm PRNG.
    // Retail ENDWAVE.ASM:1056 sets @SCRL (0x010ee7e0) = 1 when scrolling out of a
    // room and only clears it after the NEXT room clears (ENDWAVE.ASM:722). Clear it
    // here at wave start so combat Spinning Razors (CHASER.ASM:225) are never frozen
    // in their spawn doorway on Room 2+.
    wb(m, 0x010ee7e0u, 0u);
    m.combat_wave = {};
    m.combat_wave.swarm_rng = u32((m.frame_number ^ (circuit * 0x9e3779b9u) ^ (wave * 0x85ebca6bu) ^ (season * 0xc2b2ae35u)) | 1u);
    if (!boss_room(circuit, wave) && !(circuit == 2 && wave == 22) && !prize_room(circuit, wave)) {
        // Crafted per-room Spinning Razor roster across Circuits 1-3 (Ruleset 19):
        // - Skips warm-up (C1 W1-W2), short specialist showcases (C1 W4 Fatmen, C2 W1 Orbs),
        //   post-Scarface breather (C2 W8), prize rooms, bosses, and Pleasure Dome.
        // - Ramps earlier and harder across C1-C3 to flush corner campers against 325 weapons!
        // - Timings are in OVERLORD RLSE ticks (3 frames = 50ms each).
        struct RazorRoomPlan { u8 budget, max_active; u16 first_cd, interval; };
        auto plan_for = [](u32 c, u32 w) -> RazorRoomPlan {
            if (c == 0) {
                switch (w) {
                case 3:  return {2, 1, 130, 200}; // First sustained pressure (Razor debut)
                case 6:  return {2, 1, 115, 185}; // Mid-circuit ambush
                case 7:  return {3, 2, 120, 175}; // First twin-razor marathon
                case 8:  return {3, 2, 115, 165}; // Tank + twin razor squeeze
                case 9:  return {4, 2, 105, 150}; // Pre-Mutoid climax gauntlet
                default: return {};
                }
            }
            if (c == 1) {
                switch (w) {
                case 2:  return {2, 1, 120, 180};
                case 3:  return {2, 1, 125, 180};
                case 4:  return {3, 2, 115, 170};
                case 5:  return {3, 2, 110, 165};
                case 6:  return {3, 2, 110, 165}; // Orb/Tank flusher
                case 9:  return {4, 2, 105, 155};
                case 11: return {4, 2, 105, 155};
                case 13: return {4, 2, 100, 150};
                case 15: return {3, 2, 105, 160}; // Orb/Tank pressure cooker
                case 16: return {5, 3, 95,  145};
                case 17: return {5, 3, 95,  140}; // Pure robot marathon
                case 18: return {6, 3, 90,  135}; // Circuit 2 finale
                default: return {};
                }
            }
            switch (w) {
            case 1:  return {2, 1, 115, 175}; // Stalker in tank gauntlet
            case 2:  return {4, 2, 100, 150};
            case 3:  return {5, 3, 95,  140};
            case 4:  return {5, 3, 95,  140};
            case 5:  return {4, 2, 100, 145};
            case 6:  return {6, 3, 90,  135}; // Pre-Cobra showdown
            case 8:  return {4, 2, 110, 150}; // Post-Cobra resurgence
            case 9:  return {6, 3, 90,  135};
            case 11: return {3, 2, 105, 155}; // Tight tank arena
            case 13: return {5, 3, 90,  140};
            case 15: return {6, 3, 85,  130};
            case 16: return {5, 3, 90,  135};
            case 17: return {7, 4, 85,  125};
            case 18: return {7, 4, 80,  125};
            case 19: return {5, 3, 90,  135}; // Orb/Tank/Fatman crossfire
            case 20: return {8, 4, 75,  120}; // Final gauntlet before Mutoid
            default: return {};
            }
        };
        const RazorRoomPlan p = plan_for(circuit, wave);
        u8 ch_budget = p.budget, ch_max = p.max_active;
        u16 ch_first = p.first_cd, ch_interval = p.interval;
        if (ch_budget > 0) {
            if (coop) {
                ch_budget = u8(std::min<unsigned>(ch_budget + (ch_budget >= 3 ? 2u : 1u), 12u));
                ch_max = u8(std::min<unsigned>(ch_max + 1u, 5u));
                ch_interval = u16(std::max<u32>(55u, u32(ch_interval) * 7u / 8u));
            }
            if (season) {
                ch_budget = u8(std::min<unsigned>(ch_budget + season, 12u));
                ch_first = u16(std::max<u32>(50u, ch_first > season * 8u ? ch_first - season * 8u : 50u));
            }
            ch_budget = u8(std::clamp<u32>((u32(ch_budget) * tune.razor_pct + 50u) / 100u, 1u, 24u));
            ch_max = u8(std::min<u32>(u32(ch_max) + tune.razor_more, insane ? 8u : 5u));
            ch_first = u16(std::max<u32>(20u, u32(ch_first) * tune.razor_wait_pct / 100u));
            ch_interval = u16(std::max<u32>(25u, u32(ch_interval) * tune.razor_wait_pct / 100u));
            if (team.extra) {   // players 3/4: +1 razor each, one more at once with both, a little sooner
                ch_budget = u8(std::min<u32>(u32(ch_budget) + team.extra, 28u));
                ch_max = u8(std::min<u32>(u32(ch_max) + team.extra / 2u, insane ? 8u : 6u));
                ch_first = u16(std::max<u32>(30u, u32(ch_first) * 10u / (10u + team.extra)));
                ch_interval = u16(std::max<u32>(40u, u32(ch_interval) * 10u / (10u + team.extra)));
            }
            if (bots) {   // +1 razor per two companions, a little sooner
                ch_budget = u8(std::min<u32>(u32(ch_budget) + (bots + 1u) / 2u, 28u));
                ch_max = u8(std::min<u32>(u32(ch_max) + bots / 2u, insane ? 8u : 6u));
                ch_first = u16(std::max<u32>(30u, u32(ch_first) * 12u / (12u + bots)));
                ch_interval = u16(std::max<u32>(40u, u32(ch_interval) * 12u / (12u + bots)));
            }
            m.combat_wave.chasers_budget = ch_budget;
            m.combat_wave.chasers_max_active = ch_max;
            m.combat_wave.chaser_cd = ch_first;        // RLSE ticks (3 frames each)
            m.combat_wave.chaser_interval = ch_interval;
            budget += u32(ch_budget) * 10u;            // fair par weight per Spinning Razor
        }
    }
    auto& k = m.skill;
    k.room_budget = budget;
    k.room_start = m.frame_number ? m.frame_number : 1;
    for (int p = 0; p < 2; ++p) {
        const u16 lives = m.rw(player_data_of(p) + kPLives);
        k.room_lives[std::size_t(p)] = u8(lives ? std::min<u16>(lives, 254) + 1 : 0);
    }
    extra_players_room_start(m);
}

void enhanced_room_clear(Machine& m) {
    auto& k = m.skill;
    if (!m.enhanced || !k.room_start) return;
    const bool coop = extra_players_humans(m, m.rw(kStatus)) >= 2;   // two humans, players 3/4 included
    const u64 elapsed = m.frame_number - k.room_start;
    const u64 par = coop ? (750 + u64(k.room_budget) * 5 / 2) : (900 + u64(k.room_budget) * 4);
    const u32 circuit = std::min<u32>(m.rw(kCircuitWord), 2u) + 1;
    auto& r = m.score_report;
    for (int p = 0; p < 2; ++p) {
        const std::size_t i = std::size_t(p);
        settle_chain(m, p);
        r.nodeath[i] = r.fast[i] = 0;
        const unsigned start = k.room_lives[i];
        const u16 lives = m.rw(player_data_of(p) + kPLives);
        if (!start || !lives) continue;
        if (std::min<u16>(lives, 254) + 1u >= start) r.nodeath[i] = 15000 * circuit;
        if (elapsed * 4 <= par * 3) r.fast[i] = 25000 * circuit;
        else if (elapsed <= par) r.fast[i] = 12500 * circuit;
        r.nodeath[i] = scaled_bonus(m, r.nodeath[i]);   // difficulty x1 / x1.5 / x2.5, companion share
        r.fast[i] = scaled_bonus(m, r.fast[i]);
        add_score(m, p, u32_to_bcd(r.nodeath[i] + r.fast[i]));
    }
    {   // players 3/4: the same bonuses, by the same rules
        const u32 fast = elapsed * 4 <= par * 3 ? 25000 * circuit : elapsed <= par ? 12500 * circuit : 0;
        extra_players_room_clear(m, scaled_bonus(m, 15000 * circuit), scaled_bonus(m, fast));
    }
    r.clear_frame = m.frame_number ? m.frame_number : 1;
    k.room_start = 0; k.room_lives = {};
    k.meta &= ~kMoneyActive;
    // Combat razors are already cleared before DRW_ARW (gated by ENDWAVE GO1);
    // mark budget exhausted so no new combat razors spawn during exit.
    m.combat_wave.chasers_spawned = m.combat_wave.chasers_budget;
}

// Widescreen fair contact for KILL_PLYR (COLL2.ASM SHORT_PLYR / SHORT2).
// Retail intersects the killer's whole OSIZE rectangle with inclusive edges.
// OSIZEX is the image width rounded up to four (ISIZEX is the drawn width) and
// many cels end in dithered shadow rows, so a kill lands through 3-4 pixels of
// transparent padding. Here the killer keeps only its drawn rectangle, inset
// by max(1,size/8) per side (PIXSCAN killers were already pixel-tested by
// ColLists and are not inset); the player keeps the retail per-type Y band
// and a centred X band (retail trims only the left four columns, so its box
// moved with facing). All reads use the same fields and extension as retail.
namespace {
struct ContactSpan { s32 lo, hi; };  // half-open
ContactSpan contact_visible_x(Machine& m, u32 obj, s32 x, s32 w) {
    const u32 img = u32(m.rw(obj + 0x130u)) | (u32(m.rw(obj + 0x140u)) << 16);
    s32 drawn = img ? s32(m.rw(img)) : w;           // ISIZEX
    if (drawn <= 0 || drawn > w) drawn = w;
    // FLIPH draws from x+w-1 leftwards, moving the alignment pad to the left.
    return (m.rw(obj + 0xb0u) & 0x10u) ? ContactSpan{x + w - drawn, x + w} : ContactSpan{x, x + drawn};
}
ContactSpan contact_inset(ContactSpan s, s32 k) {
    const s32 size = s.hi - s.lo;
    k = size > 2 ? std::min(k, (size - 2) / 2) : 0;  // keep at least two pixels
    return {s.lo + k, s.hi - k};
}
}  // namespace

bool enhanced_contact_hit(Machine& m, int kind) {
    const u32 player = m.c.a[8], killer = m.c.a[0];
    auto field = [&](u32 obj, u32 off) { return s32(rf(m, obj + off, 0)); };
    const s32 py = field(player, 0x90u), ph = field(player, 0x100u);
    s32 top, bottom;  // retail inclusive band rows
    if (kind == 1) { top = py; bottom = py + ph - 5; }
    else {
        const u16 oid = m.rw(killer + 0x150u);
        if (oid == 0x8400u) { top = py - 2; bottom = top + ph - 8; }        // CLSENMY|TYPORB
        else if (oid == 0x1700u) { top = py + 15; bottom = top + ph - 21; } // CLSNEUT|TYPMINE
        else { top = py + 3; bottom = top + ph - 13; }
    }
    const ContactSpan band_y{std::min(top, bottom), std::max(top, bottom) + 1};
    const ContactSpan player_x = contact_visible_x(m, player, field(player, 0x70u), field(player, 0xf0u));
    const ContactSpan band_x = contact_inset(player_x, (player_x.hi - player_x.lo) / 4);

    const s32 ey = field(killer, 0x90u), eh = field(killer, 0x100u);
    ContactSpan enemy_x = contact_visible_x(m, killer, field(killer, 0x70u), field(killer, 0xf0u));
    ContactSpan enemy_y{ey, ey + eh};
    if (!(m.rw(killer + 0xb0u) & 0x400u)) {  // M_PIXSCAN
        enemy_x = contact_inset(enemy_x, std::max<s32>(1, (enemy_x.hi - enemy_x.lo) / 8));
        enemy_y = contact_inset(enemy_y, std::max<s32>(1, eh / 8));
    }
    return enemy_x.lo < band_x.hi && band_x.lo < enemy_x.hi &&
           enemy_y.lo < band_y.hi && band_y.lo < enemy_y.hi;
}

// ============================================================================
// Widescreen Mega-Swarm Escalation & Killable Combat Spinning Razors (CHASER)
// ============================================================================
namespace {
constexpr u32 kProcFirst = 0x01086790u, kProcStride = 0x5a0u, kProcSlots = 240u;
constexpr u32 kObjFirst  = 0x010003a0u, kObjStride  = 0x1f0u, kObjSlots  = 420u;
constexpr u32 kPFree = 0x01000020u, kOFree = 0x01000060u, kActive = 0x01000000u;
constexpr u32 kPlyrObjs = 0x010dd780u, kPlyrPrcs = 0x010de2b0u;
constexpr u32 kTram1 = 0x010ee7a0u, kScrl = 0x010ee7e0u, kTram2 = 0x010ee7e8u;
constexpr u32 kGateLeft = 0x010ee9b8u, kGateRight = 0x010ee9c0u, kGateTop = 0x010ee9c8u;
constexpr u32 kGateKeepLeft = 0x010dd810u, kGateKeepRight = 0x010dd830u, kGateKeepTop = 0x010dd850u;
constexpr u32 kBDir = 0x010de480u, kShkOn = 0x010eea48u;
constexpr u32 kHaltWord = 0x010eb7f0u, kWorldTL = 0x01000280u;
constexpr u16 kChsrPid = 0x00e5u, kKchasPid = 0x0110u, kBulPid = 0x011eu, kOidChaser = 0x0b00u;
constexpr u32 kStrtChsrPc = 0xffec1340u, kKchs1Pc = 0xffec0f90u, kFlashmePc = 0xffee1fd0u;
constexpr u32 kWpn3Pc = 0xffe36370u, kShakeCallPc = 0xfff06540u;
constexpr u32 kHitChsrKc2Pc = 0xffec0e90u, kHitChsrRetPc = 0xffec0c70u;
constexpr u32 kCombatDoorTag = 0x525a0000u;
// Unused PDATA offsets inside CHASER process (stack top is at +0x5a0):
constexpr u32 kChsrCdelayOff = 0x108u, kChsrDlyOff = 0x110u, kChsrGdieOff = 0x130u;
constexpr u32 kChsrHpOff = 0x140u, kChsrFlagOff = 0x150u, kChsrHitFrameOff = 0x158u;
constexpr u32 kChsrMaxHpOff = 0x160u, kChsrKnockFrameOff = 0x170u, kChsrFlashFrameOff = 0x178u;
constexpr u32 kChsrAgeTicksOff = 0x180u, kChsrTingFrameOff = 0x188u;
// kChsrFlagOff bit masks:
constexpr u8 kChsrFlagCombat  = 0x01u;
constexpr u8 kChsrFlagHpInit  = 0x02u;
constexpr u8 kChsrFlagScored  = 0x04u;
constexpr u8 kChsrFlagInArena = 0x08u;

bool valid_proc(u32 p) {
    return p >= kProcFirst && p < kProcFirst + kProcSlots * kProcStride && (p - kProcFirst) % kProcStride == 0;
}
bool valid_obj(u32 o) {
    return o >= kObjFirst && o < kObjFirst + kObjSlots * kObjStride && (o - kObjFirst) % kObjStride == 0;
}
int proc_slot_index(u32 p) {
    return valid_proc(p) ? int((p - kProcFirst) / kProcStride) : -1;
}
u32 isqrt32(u64 n) {
    u64 r = 0, b = 1ull << 62;
    while (b > n) b >>= 2;
    while (b) {
        if (n >= r + b) { n -= r + b; r = (r >> 1) + b; } else r >>= 1;
        b >>= 2;
    }
    return u32(r);
}
u32 count_free_list(Machine& m, u32 head_addr, u32 limit) {
    u32 n = 0;
    for (u32 p = rlong(m, head_addr); p && n < limit; p = rlong(m, p)) ++n;
    return n;
}
void flash_chaser_white(Machine& m, u32 obj, u32 proc, bool force = false) {
    if (!valid_obj(obj) || !valid_proc(proc)) return;
    const u8 now = u8(m.frame_number & 0xffu);
    if (!force && u8(now - rb(m, proc + kChsrFlashFrameOff)) < 3u) return;
    if (count_free_list(m, kPFree, 32u) < 24u) return;
    wb(m, proc + kChsrFlashFrameOff, now);
    const u32 prev = valid_proc(m.c.a[13]) ? m.c.a[13] : kActive;
    // Retail Williams FLASHME (TANK.ASM:957): solid bright white for 2 ticks,
    // identical to shooting Tanks and Mr. Shrapnel.
    m.variant_spawn(prev, 0, kFlashmePc, obj, 0x18180000u, 0, 0);
}
void spawn_razor_mine_blast(Machine& m, s32 rx, s32 ry, unsigned player) {
    // Spawns a genuine 1-tick retail WPN3 (SUBSPEW2 SMLEXP) mine blast at (rx, ry).
    // Works identically whether Weapon Variants are ON or OFF (H_POD_DOME consumes
    // VariantChild::Blast whenever m.enhanced is true) so collateral kills use
    // 100% authentic retail COLL2 rules, gore, explosions and scoring.
    if (!m.enhanced || count_free_list(m, kPFree, 48u) < 32u) return;
    const u32 torso = rlong(m, kPlyrObjs + u32(player & 1u) * 32u);
    const u32 a8 = valid_obj(torso) ? torso : object_pool_base;
    if (m.rw(kBDir) == 0u || m.rw(kBDir) > 9u) m.ww(kBDir, 1u);
    const u32 proc = m.variant_spawn(kActive, kBulPid, kWpn3Pc, a8, 0, 0, u32((player & 1u) + 1u));
    const int k = proc_slot_index(proc);
    if (k < 0) return;
    auto& vs = m.variants;
    vs.proc_var[k] = 0u;
    vs.proc_kind[k] = u8(VariantChild::Blast);
    vs.proc_owner[k] = u8((player & 1u) + 1u);
    vs.proc_flags[k] = 1u; // kVarSecondary: never triggers secondary chains
    vs.proc_pad[k] = 0u;
    vs.proc_aux[k] = 1u;   // AGE = 1 -> immediate SUBSPEW2 mine detonation
    vs.proc_x[k] = s16(rx);
    vs.proc_y[k] = s16(ry);
    vs.proc_vx[k] = 0;
    vs.proc_vy[k] = 0;
    m.shot_aim[std::size_t(k)] = 0u;
}
void trigger_razor_shake(Machine& m, u32 ticks) {
    if (!m.enhanced || rb(m, kShkOn) != 0u) return;
    if (count_free_list(m, kPFree, 32u) < 28u) return;
    m.variant_spawn(kActive, 0, kShakeCallPc, 0, 0, ticks, 0);
}
u32 next_swarm_rng(Machine& m) {
    u32 x = m.combat_wave.swarm_rng;
    if (!x) x = u32((m.frame_number ^ 0x9e3779b9u) | 1u);
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    m.combat_wave.swarm_rng = x ? x : 1u;
    return m.combat_wave.swarm_rng;
}
u32 find_wave_record(Machine& m, u16 type) {
    for (u32 r = 0; r < 8; ++r) {
        const u32 rec = kWaveRam + r * 96u;
        const u16 t = m.rw(rec);
        if (!t) break;
        if (t == type) return rec;
    }
    return 0;
}
u32 wave_remaining_enemies(Machine& m) {
    u32 total = 0;
    for (u32 r = 0; r < 8; ++r) {
        const u32 rec = kWaveRam + r * 96u;
        const u16 t = m.rw(rec);
        if (!t) break;
        if (t != 7u) total += m.rw(rec + 16u); // exclude floor mines
    }
    return total;
}
u16 chaser_max_hp(Machine& m, bool combat) {
    if (!combat) return 28u;
    const u32 circuit = std::min<u32>(m.rw(kCircuitWord), 2u);
    const u32 season = enhanced_season(m);
    const bool coop = extra_players_humans(m, m.rw(kStatus)) >= 2;   // two humans, players 3/4 included
    const u32 bots = u32(std::clamp(m.companions.active_count_for_players(m.rw(kStatus)), 0, kMaxCompanions));
    u32 hp = (circuit == 0u ? 16u : circuit == 1u ? 22u : 28u) + season * 3u;
    hp = std::min<u32>(hp, 38u);
    if (coop) hp = std::min<u32>((hp * 5u + 2u) / 4u, 46u);                        // +25% co-op
    hp = std::min<u32>((hp * difficulty_tuning(m.difficulty).razor_hp_pct + 50u) / 100u, 52u);   // 80 / 88 / 96%
    if (bots) hp = std::min<u32>(companion_armour(hp, bots), 60u);                 // +7.5% per AI companion
    const u32 humans = u32(extra_players_humans(m, m.rw(kStatus)));
    if (humans > 2u) hp = std::min<u32>(companion_armour(hp, humans - 2u), 64u);   // +7.5% per player 3/4
    return u16(hp);
}
struct FloorBounds { s32 x0, y0, x1, y1; };
FloorBounds arena_floor_bounds(Machine& m) {
    const s32 tlx = s16(m.rw(kWorldTL));
    const s32 tly = s16(m.rw(kWorldTL + 16u));
    FloorBounds b{tlx + 44, tly + 46, tlx + (enhanced_scene(m) ? 488 : 352), tly + 214};
    for (int i = 0; i < 2; ++i) {
        const u32 pp = rlong(m, kPlyrPrcs + u32(i) * 32u);
        if (!valid_proc(pp)) continue;
        const s32 l0 = s16(rlong(m, pp + 0x280u) >> 16) + 8;
        const s32 l1 = s16(rlong(m, pp + 0x2a0u) >> 16) + 8;
        const s32 u0 = s16(rlong(m, pp + 0x240u) >> 16) + 18;
        const s32 u1 = s16(rlong(m, pp + 0x260u) >> 16) + 18;
        if (l1 - l0 >= 120 && l1 - l0 < 600) { b.x0 = l0; b.x1 = l1; }
        if (u1 - u0 >= 80 && u1 - u0 < 300)  { b.y0 = u0; b.y1 = u1; }
        break;
    }
    return b;
}
bool player_is_targetable(Machine& m, int idx, u32& out_obj, bool& out_invuln) {
    out_obj = 0;
    out_invuln = false;
    const u32 obj = rlong(m, kPlyrObjs + u32(idx) * 32u);
    if (!valid_obj(obj) || !(m.rw(obj + 0xb0u) & 0x8000u)) return false;
    const u32 proc = rlong(m, kPlyrPrcs + u32(idx) * 32u);
    if (valid_proc(proc)) {
        // Retail DEAD / death animation flags (matches companions.cpp:428)
        const bool dead = ((m.rw(proc + 0x200u) >> 8) | (m.rw(proc + 0x210u) & 0xffu)) != 0u;
        if (dead) return false;
        if (m.in_side_doorway(proc, rlong(m, obj + 0x60u))) return false;
        // Player spawn invulnerability / flashing timer (PCNT/DELYDET) or active Ring
        if (m.rw(proc + 0x160u) != 0u) out_invuln = true;
    }
    out_obj = obj;
    return true;
}
void sync_chaser_targets(Machine& m) {
    u32 p1 = rlong(m, kPlyrObjs);
    u32 p2 = rlong(m, kPlyrObjs + 32u);
    if (!valid_obj(p1) || !(m.rw(p1 + 0xb0u) & 0x8000u)) p1 = 0;
    if (!valid_obj(p2) || !(m.rw(p2 + 0xb0u) & 0x8000u)) p2 = 0;
    if (!p1 && !p2) {
        wlong(m, kTram1, 0u);
        wlong(m, kTram2, 0u);
        return;
    }
    wlong(m, kTram1, p1 ? p1 : p2);
    wlong(m, kTram2, p2 ? p2 : p1);
}
unsigned count_active_chasers(Machine& m) {
    unsigned n = 0;
    for (u32 p = rlong(m, kActive), guard = 0; valid_proc(p) && guard < kProcSlots; p = rlong(m, p), ++guard) {
        if (m.rw(p + 0x20u) == kChsrPid && !rb(m, p + kChsrGdieOff)) ++n;
    }
    return n;
}
u32 pick_safe_chaser_door(Machine& m) {
    // Door world coords: 1=left, 2=right, 3=top, 4=bottom
    const FloorBounds fb = arena_floor_bounds(m);
    const s32 mid_x = (fb.x0 + fb.x1) / 2;
    const s32 mid_y = (fb.y0 + fb.y1) / 2;
    const s32 dx[4] = { fb.x0 - 20, fb.x1 + 20, mid_x, mid_x };
    const s32 dy[4] = { mid_y, mid_y, fb.y0 - 20, fb.y1 + 20 };
    // Never pick a gate that is currently closing (KP_LS/KP_RS/KP_TS == 1, retail HULKS.ASM:142)
    // or whose gate object is absent in this room.
    const bool closing[4] = {
        rb(m, kGateLeft) == 1u || !valid_obj(rlong(m, kGateKeepLeft)),
        rb(m, kGateRight) == 1u || !valid_obj(rlong(m, kGateKeepRight)),
        rb(m, kGateTop) == 1u || !valid_obj(rlong(m, kGateKeepTop)),
        false
    };
    s32 px[8]{}, py[8]{};
    int pr2[8]{}; // per-entity exclusion radius squared (88px players, players 3/4 included; 60px companions)
    int pn = 0;
    for (int i = 0; i < 2; ++i) {
        const u32 po = rlong(m, kPlyrObjs + u32(i) * 32u);
        if (!valid_obj(po)) continue;
        px[pn] = s16(m.rw(po + 0x70u)) + s16(m.rw(po + 0xf0u)) / 2;
        py[pn] = s16(m.rw(po + 0x90u)) + s16(m.rw(po + 0x100u)) / 2;
        pr2[pn] = 88 * 88;
        ++pn;
    }
    for (int i = 0; i < kCompanionSlots && pn < 8; ++i) {
        const auto& a = m.companions.actors[std::size_t(i)];
        if (!m.companions.config[std::size_t(i)].enabled || a.state != u8(CompanionPhase::Active)) continue;
        px[pn] = a.wx_q8 >> 8;
        py[pn] = a.wy_q8 >> 8;
        pr2[pn] = i >= kMaxCompanions ? 88 * 88 : 60 * 60;
        ++pn;
    }
    const u32 last_door = (m.combat_wave.swarm_bonus_done >> 4) & 7u;
    u32 fresh[4], fallback[4];
    int nf = 0, nb = 0;
    for (int d = 0; d < 4; ++d) {
        if (closing[d]) continue;
        bool safe = true;
        for (int i = 0; i < pn; ++i) {
            const s32 ex = dx[d] - px[i], ey = dy[d] - py[i];
            if (ex * ex + ey * ey < pr2[i]) { safe = false; break; }
        }
        if (!safe) continue;
        const u32 door = u32(d + 1);
        fallback[nb++] = door;
        if (door != last_door) fresh[nf++] = door;
    }
    u32 chosen = 4u;
    if (nf > 0) chosen = fresh[next_swarm_rng(m) % u32(nf)];
    else if (nb > 0) chosen = fallback[next_swarm_rng(m) % u32(nb)];
    else {
        // Every open door has someone nearby: pick the non-closing door farthest from players.
        s64 best_d2 = -1;
        for (int d = 0; d < 4; ++d) {
            if (closing[d]) continue;
            s64 min_d2 = 0x7fffffffLL;
            for (int i = 0; i < pn; ++i) {
                const s64 ex = dx[d] - px[i], ey = dy[d] - py[i];
                const s64 d2 = ex * ex + ey * ey;
                if (d2 < min_d2) min_d2 = d2;
            }
            if (min_d2 > best_d2) { best_d2 = min_d2; chosen = u32(d + 1); }
        }
    }
    m.combat_wave.swarm_bonus_done = u8((m.combat_wave.swarm_bonus_done & 0x0fu) | ((chosen & 7u) << 4));
    return chosen;
}
void award_chaser_kill_points(Machine& m, unsigned player, u32 obj) {
    if (player > 1u) return;
    const u32 pdata = player_data_of(int(player));
    // 3,500 pts base (ROBO.EQU: Orb=2500, Fatman=2750, Wallman=5500, Tank=7500).
    // Widescreen solo 30% -> 1,050 pts (2,100 in Double Money rooms) + extends kill chain!
    u32 award = enhanced_kill_award(m, 0x00003500u, pdata, obj);   // a player 3/4 hit on it takes the award
    if ((m.rw(kStatus) & 3u) == 3u) award = u32_to_bcd(bcd_to_u32(award) * 2u);   // P1+P2: as SCRADD2 doubles every other kill
    add_score(m, int(player), award);
}
unsigned nearest_player_to(Machine& m, s32 rx, s32 ry) {
    unsigned best = 0u;
    s64 best_d2 = 0x7fffffffffffffffLL;
    for (unsigned i = 0; i < 2u; ++i) {
        const u32 po = rlong(m, kPlyrObjs + i * 32u);
        if (!valid_obj(po)) continue;
        const s64 dx = (s16(m.rw(po + 0x70u)) + s16(m.rw(po + 0xf0u)) / 2) - rx;
        const s64 dy = (s16(m.rw(po + 0x90u)) + s16(m.rw(po + 0x100u)) / 2) - ry;
        const s64 d2 = dx * dx + dy * dy;
        if (d2 < best_d2) { best_d2 = d2; best = i; }
    }
    return best;
}
void ensure_chaser_hp_init(Machine& m, u32 proc, bool default_combat) {
    u8 flags = rb(m, proc + kChsrFlagOff);
    if (!(flags & kChsrFlagHpInit)) {
        const u16 max_hp = chaser_max_hp(m, default_combat);
        m.ww(proc + kChsrHpOff, max_hp);
        m.ww(proc + kChsrMaxHpOff, max_hp);
        flags |= kChsrFlagHpInit | (default_combat ? kChsrFlagCombat : 0u);
        wb(m, proc + kChsrFlagOff, flags);
    } else if (m.rw(proc + kChsrMaxHpOff) == 0u) {
        m.ww(proc + kChsrMaxHpOff, std::max<u16>(m.rw(proc + kChsrHpOff), 12u));
    }
}
bool chaser_is_enraged(Machine& m, u32 proc) {
    if (!(rb(m, proc + kChsrFlagOff) & kChsrFlagCombat)) return false;
    const u32 hp = m.rw(proc + kChsrHpOff);
    const u32 max_hp = m.rw(proc + kChsrMaxHpOff);
    return hp > 0u && max_hp > 0u && hp * 10u <= max_hp * 4u;
}
void check_chaser_blade_clash(Machine& m, u32 cobj) {
    if (!valid_obj(cobj) || m.rw(cobj + 0x150u) != kOidChaser || !(m.rw(cobj + 0xb0u) & 0x8000u)) return;
    const s32 rx = s16(m.rw(cobj + 0x70u)) + s16(m.rw(cobj + 0xf0u)) / 2;
    const s32 ry = s16(m.rw(cobj + 0x90u)) + s16(m.rw(cobj + 0x100u)) / 2;
    for (u32 b = 0; b < kObjSlots; ++b) {
        const u32 bobj = kObjFirst + b * kObjStride;
        const u16 boid = m.rw(bobj + 0x150u);
        if ((boid & 0x1f00u) != 0x0d00u || !(m.rw(bobj + 0xb0u) & 0x8000u)) continue;
        const s32 bx = s16(m.rw(bobj + 0x70u)) + s16(m.rw(bobj + 0xf0u)) / 2;
        const s32 by = s16(m.rw(bobj + 0x90u)) + s16(m.rw(bobj + 0x100u)) / 2;
        const s32 dx = rx - bx, dy = ry - by;
        if (dx * dx + dy * dy <= 25 * 25) {
            // Gently deflect the razor outward on blade clash so steel parries steel!
            if (dx || dy) {
                const s32 dist = std::max<s32>(1, s32(isqrt32(u64(s64(dx) * dx + s64(dy) * dy))));
                m.ww(cobj + 0x70u, u16(s16(m.rw(cobj + 0x70u)) + s16(dx * 5 / dist)));
                m.ww(cobj + 0x90u, u16(s16(m.rw(cobj + 0x90u)) + s16(dy * 5 / dist)));
            }
            const unsigned pl = (boid & 0x0002u) ? 1u : 0u;
            enhanced_chaser_damage_obj(m, cobj, 3, pl);
            break;
        }
    }
}
}  // namespace

void enhanced_swarm_boost(Machine& m, unsigned kind) {
    if (!m.enhanced || !enhanced_combat(m) || m.rw(kHaltWord) != 0u) return;
    const TeamScale team = team_scale(m);
    const u32 fp = count_free_list(m, kPFree, kProcSlots);
    const u32 fo = count_free_list(m, kOFree, kObjSlots);
    const u32 rec = find_wave_record(m, u16(kind));
    const u32 rem = rec ? m.rw(rec + 16u) : 0u;
    // Account for queued GHULK/GRBTA processes that have not run SETUP_HULK yet so
    // back-to-back swarms + pincers can never underflow WAVE_RAM+16 past 0 -> 0xFFFF.
    u32 queued = 0u;
    if (kind == 6u || kind == 10u) {
        const u32 qwake = (kind == 6u) ? 0xffe3beb0u : 0xfff2d1c0u;
        for (u32 p = rlong(m, kActive), g = 0; valid_proc(p) && g < kProcSlots; p = rlong(m, p), ++g) {
            if (rlong(m, p + 0xe0u) == qwake) ++queued;
        }
    }
    const u32 avail_rem = rem > queued + 4u ? (rem - queued - 4u) : 0u;
    // Ruleset 20, every ordinary gang (retail RANGRAND(B0, B1)):
    //  - a bigger team meets proportionally bigger gangs while both pools are comfortable;
    //  - no gang, solo included, takes the process pool under 20 free (26 HARD, 32 INSANE) or the
    //    object pool under 40 (Ruleset 19 reached 0-8 free processes in the trials).
    {
        u32 lo = m.c.b[0], hi = m.c.b[1];
        // A thin floor (132+ free processes: under ~70 enemies) refills faster for everyone,
        // so the crowd's low points rise without raising its pool-bound peaks.
        const u32 scale = team.inflow + ((fp >= 132u && fo >= 236u) ? 25u : 0u);
        if (scale != 100u && fp >= 76u && fo >= 124u && lo <= hi && hi <= 64u) {
            const u32 big = std::max<u32>(1u, (hi * scale + 50u) / 100u);
            if (scale < 100u || avail_rem >= big + 8u) { lo = std::min<u32>(std::max<u32>(1u, (lo * scale + 50u) / 100u), big); hi = big; }
        }
        // HARD and INSANE release gangs far more often, so they start throttling earlier: 26 and 32
        // free processes (trials: HARD solo frames under 12 free fell from 22-113 to 0-26 per 80,000;
        // INSANE solo still spends 0.3-1.1% of frames there, from a source that is not these gangs).
        // Leave room for the additional players' live rounds and their impact processes.
        const u32 keep = 20u + 6u * std::min<u32>(m.difficulty, 2u) + 8u * team.extra;
        const u32 room = std::max<u32>(2u, std::min<u32>(fp > keep ? fp - keep : 0u, fo > 40u ? (fo - 40u) / 2u : 0u));
        if (hi > room) { hi = room; lo = std::min(lo, hi); }
        // And none takes the floor more than a quarter past its limit.
        if (kind == 6u || kind == 10u) {
            const u32 max = rb(m, kind == 6u ? kMaxHulk : kMaxRobot), now = m.rw(kind == 6u ? kHulkCount : kRobotCount);
            const u32 left = std::max<u32>(6u, max * 5u / 4u > now ? max * 5u / 4u - now : 0u);
            if (hi > left) { hi = left; lo = std::min(lo, hi); }
        }
        if (lo != m.c.b[0] || hi != m.c.b[1]) { m.c.b[0] = lo; m.c.b[1] = hi; }
    }
    // Give players a crisp 3.5-second opening after entering a room before mega-swarms hit (sooner for a bigger team).
    const u32 grace = 210u * 100u / team.inflow;
    if (m.skill.room_start && m.frame_number < m.skill.room_start + grace) return;
    if (!rec) return;
    if (avail_rem < 28u) return;
    // Always preserve generous headroom in the 240-process / 420-object pools.
    if (fp < 56u || fo < 92u) return;
    const u32 roll = next_swarm_rng(m) % 100u;
    const u32 base_chance = (kind == 16u) ? 36u : (kind == 6u) ? 34u : 30u;
    const DifficultyTuning& tune = difficulty_tuning(m.difficulty);
    const u32 extra = team.inflow > 100u ? team.inflow - 100u : 0u;
    const u32 chance = tune.mega_chance ? tune.mega_chance : std::min<u32>(85u, base_chance + extra / 4u);
    if (roll >= chance) return;
    // Escalate RANGRAND(B0, B1) into a massive swarm wave (scaled by the team's inflow, strictly pool-capped)!
    u32 lo = 34u, hi = 52u;
    if (kind == 16u) { lo = 38u; hi = 58u; }       // Huge Snake Swarm!
    else if (kind == 10u) { lo = 32u; hi = 50u; }  // Huge Robot Swarm (1 proc/robot)!
    lo = (lo * team.inflow + 50u) / 100u;
    hi = (hi * team.inflow + 50u) / 100u;
    const u32 pool_cap = std::min<u32>(fp > 44u ? fp - 44u : 0u, fo > 76u ? (fo - 76u) / 2u : 0u);
    const u32 ceiling = tune.mega_ceiling ? tune.mega_ceiling : std::min<u32>(96u, 64u + extra / 2u);
    u32 max_safe = std::min<u32>({avail_rem, pool_cap, ceiling});
    if (kind == 6u || kind == 10u) {   // a mega-swarm may take the floor half as far again past its limit
        const u32 max = rb(m, kind == 6u ? kMaxHulk : kMaxRobot), now = m.rw(kind == 6u ? kHulkCount : kRobotCount);
        max_safe = std::min(max_safe, max * 3u / 2u > now ? max * 3u / 2u - now : 0u);
    }
    if (max_safe <= m.c.b[1]) return;
    lo = std::min<u32>(lo, max_safe);
    hi = std::min<u32>(hi, max_safe);
    if (lo > hi) lo = hi;
    m.c.b[0] = lo;
    m.c.b[1] = hi;

    // Multi-Door Pincer Flank Assault (Grunts & Robots): simultaneously open the opposite
    // non-closing doorway and spill a flank gang of 12-22 enemies from the other side of the room!
    if ((kind == 6u || kind == 10u) && fp >= 84u && fo >= 132u && avail_rem >= hi + 16u &&
        (next_swarm_rng(m) % 100u) < tune.pincer_chance) {
        static constexpr u32 kGateAddr[3]   = { kGateLeft, kGateRight, kGateTop };
        static constexpr u32 kGateKeep[3]   = { 0x010dd810u, 0x010dd830u, 0x010dd850u }; // KEEP_LFT/RGT/TOPL_GATE
        static constexpr u16 kGatePid[3]    = { 225u, 226u, 227u };                      // DRLPID/DRRPID/DRTOPID
        static constexpr u32 kGateOpenPc[3] = { 0xffed0720u, 0xffed0d90u, 0xffed1dd0u }; // OPENLSIDE/OPENRSIDE/OPENTOP
        const u32 main_door = m.c.a[8] & 3u;
        u32 flank = main_door ^ 1u; // Left<->Right or Top<->Bottom pincer!
        if (flank < 3u && (rb(m, kGateAddr[flank]) == 1u || !valid_obj(rlong(m, kGateKeep[flank])))) {
            flank = (main_door != 3u) ? 3u : 4u; // fall back to always-open Bottom door
        }
        if (flank <= 3u) {
            const u32 prev = valid_proc(m.c.a[13]) ? m.c.a[13] : kActive;
            bool door_ready = (flank == 3u);
            if (flank < 3u) {
                const u8 kp = rb(m, kGateAddr[flank]);
                if (kp > 1u) {
                    if (kp < 58u) wb(m, kGateAddr[flank], 58u);
                    door_ready = true;
                } else if (kp == 0u) {
                    bool proc_exists = false;
                    for (u32 p = rlong(m, kActive), g = 0; valid_proc(p) && g < kProcSlots; p = rlong(m, p), ++g) {
                        if (m.rw(p + 0x20u) == kGatePid[flank]) { proc_exists = true; break; }
                    }
                    if (!proc_exists && m.variant_spawn(prev, kGatePid[flank], kGateOpenPc[flank], 0, 0, 58u, 0)) {
                        door_ready = true;
                    }
                }
            }
            if (door_ready) {
                // Both gangs draw from the same pool. Reserve the main gang first.
                const u32 committed = team.extra ? hi : 0u;
                const u32 flank_headroom = std::min<u32>({avail_rem - hi,
                    fp > 60u + committed ? fp - 60u - committed : 0u,
                    fo > 100u + 2u * committed ? (fo - 100u) / 2u - committed : 0u});
                const u32 want = tune.pincer_lo + (next_swarm_rng(m) % tune.pincer_span);   // 8..14 / 10..18 / 14..25
                const u32 flank_n = std::min<u32>(want, flank_headroom);
                const u16 pid = (kind == 6u) ? 236u : 276u;                         // HULKPID / RBTAPID
                const u32 gang_pc = (kind == 6u) ? 0xffe3beb0u : 0xfff2d1c0u;       // GHULK / GRBTA
                for (u32 i = 0; i < flank_n; ++i) {
                    const u32 sp = m.variant_spawn(prev, pid, gang_pc, flank, 0, 0, 0);
                    if (!sp) break;
                    if (pid == 276u) wb(m, sp + 0x208u, 0u);
                }
            }
        }
    }
}

void enhanced_enemy_speed(Machine& m) {
    // At HULKS.ASM:745 DO_DIFF/DO_DIFF2 (0xffe3ecd0), immediately before A1 is stored to HSPD.
    // Shared by Grunts, Robots, Snakes, Tanks, and Fatmen. Closes the 130% Widescreen player
    // speed advantage so players must actively shoot and leverage powerups instead of kiting.
    if (s32(m.c.a[1]) <= 0) return;
    const u32 circuit = std::min<u32>(m.rw(kCircuitWord), 2u);
    const u32 season = enhanced_season(m);
    const u32 proc = m.c.a[13];
    const bool is_tank = valid_proc(proc) && m.rw(proc + 0x20u) == 239u; // TNKPID
    // Ruleset 30 by difficulty: NORMAL +8/11/14% (cap 1.65 / 1.74 px/f), HARD +10/13/16%
    // (1.68 / 1.77), INSANE +13/16/19% (1.72 / 1.82); tanks about half of that. The player walks 1.78.
    const DifficultyTuning& tune = difficulty_tuning(m.difficulty);
    const u32 boost = is_tank ? (tune.tank_speed_pct[circuit] + std::min<u32>(season * 2u, 8u))
                              : (tune.speed_pct[circuit] + std::min<u32>(season * 3u, 8u));
    const u32 cap = tune.speed_cap[(circuit < 2u && season == 0u) ? 0 : 1];
    const u32 scaled = u32(u64(m.c.a[1]) * boost / 100u);
    m.c.a[1] = std::min<u32>(scaled, cap);
}

void enhanced_tank_shot_velocity(Machine& m) {
    // CBALL (TANK.ASM:1563) just copied tank motion into A6/A7. Discard both
    // components so only the retail XVL/YVL lookup sets speed and direction.
    // A boosted tank backing away can otherwise cancel its own shot.
    m.c.a[6] = 0;
    m.c.a[7] = 0;
}

bool enhanced_snake_spawn_blocked(Machine& m) {
    // At SNAKE.ASM:157 SPWN_SNK entry (0xfff456b0): enforce a pool-safe active-snake cap
    // (retail SMAX was unused, so high unlocked snake waves could otherwise starve NPROC=240).
    const bool insane = m.difficulty == kDifficultyInsane;
    if (count_free_list(m, kPFree, 64u) < (insane ? 44u : 56u) ||
        count_free_list(m, kOFree, 96u) < (insane ? 72u : 88u)) return true;
    const bool coop = extra_players_humans(m, m.rw(kStatus)) >= 2;   // two humans, players 3/4 included
    const u32 season = enhanced_season(m);
    const u32 bots = u32(std::clamp(m.companions.active_count_for_players(m.rw(kStatus)), 0, kMaxCompanions));
    const u32 extra = u32(std::max(0, extra_players_humans(m, m.rw(kStatus)) - 2));   // players 3/4
    const u32 most = insane ? 136u : std::min<u32>(104u, 72u + (m.difficulty == kDifficultyHard ? 8u : 0u) + (coop ? 12u : 0u) + season * 8u + bots * 6u + extra * 6u);
    const u32 cap = std::max<u32>(12u, std::min<u32>(136u, most * team_scale(m).crowd(difficulty_tuning(m.difficulty).crowd_pct[2]) / 100u));
    u32 active = 0u;
    for (u32 p = rlong(m, kActive), guard = 0; valid_proc(p) && guard < kProcSlots; p = rlong(m, p), ++guard) {
        if (m.rw(p + 0x20u) == 284u) { // SNKPID
            if (++active >= cap) return true;
        }
    }
    return false;
}

void enhanced_robot_fold_circl(Machine& m, unsigned period) {
    // Fold ROBOTS.ASM CIRCL (period 3) / CIRCL2 (period 2) child process into the parent
    // robot process's unused PDATA bytes (0x208 = period, 0x210 = countdown), leaving
    // CIRCPTR (0x220) zero so KILL_RBT/KILL_R1 cleanly skip KILL. Cuts Robot proc cost 2 -> 1!
    const u32 p = m.c.a[13];
    if (!valid_proc(p)) return;
    if (valid_obj(m.c.a[8])) wlong(m, p + 0xc0u, m.c.a[8]);
    wlong(m, p + 0x220u, 0u);          // CIRCPTR = 0
    wb(m, p + 0x208u, u8(period));     // folded wobble period (2 or 3)
    wb(m, p + 0x210u, u8(period));     // initial countdown matching retail SLEEP 2/3
}

void enhanced_robot_wobble_tick(Machine& m) {
    // Runs once per PRCDSP dispatch pass (0xffe0a440) in Widescreen combat. Reproduces
    // retail ROBOTS.ASM CIRCL/CIRCL2 bit-exact ADX2/ADY2 (0xfff2fb30 / 0xfff2fe30) wobble
    // without allocating 100+ extra TMS34010 child processes.
    if (m.rw(kHaltWord) != 0u) return;
    // Safety net for retail WAVES.ASM DO_BND (3139): if BNDTYP < PRVBND across a room
    // transition (e.g. Blades -> Ring powerup), DO_BND skips SETBND and leaves the player
    // with the previous room's bounds (locking movement to a single direction). Re-apply
    // the current room's BNDTBL entry whenever a live player's bounds fall outside WORLDTL.
    if (m.enhanced && !m.enhanced_data.empty() && enhanced_scene(m) &&
        m.rw(L8_GAME_STATE) == 0x0010u && rb(m, 0x010eb600u) == 0u) {
        const s32 tlx = s16(m.rw(kWorldTL));
        const s32 tly = s16(m.rw(kWorldTL + 16u));
        for (int p = 0; p < 2; ++p) {
            const u32 pp = rlong(m, kPlyrPrcs + u32(p) * 32u);
            if (!valid_proc(pp)) continue;
            const s32 lft = s32(rlong(m, pp + 0x280u)) >> 16;
            const s32 rgt = s32(rlong(m, pp + 0x2a0u)) >> 16;
            const s32 up  = s32(rlong(m, pp + 0x240u)) >> 16;
            const s32 dn  = s32(rlong(m, pp + 0x260u)) >> 16;
            if (rgt < tlx + 200 || lft > tlx + 340 || dn < tly + 100 || up > tly + 150) {
                const u32 bndtyp = std::min<u32>(rb(m, pp + 0x230u), 2u);
                const u32 bnd_ptr = rlong(m, enhanced_data_address(kBndTbl) + bndtyp * 32u);
                if (bnd_ptr >= ENHANCED_DATA_BASE && bnd_ptr + 128u <= ENHANCED_DATA_END) {
                    const u32 tl = rlong(m, kWorldTL);
                    const u32 wy = tl & 0xffff0000u;
                    const u32 wx = (tl & 0xffffu) << 16;
                    wb(m, pp + 0x238u, u8(bndtyp)); // PRVBND = BNDTYP
                    wlong(m, pp + 0x240u, wy + rlong(m, bnd_ptr + 0u));
                    wlong(m, pp + 0x260u, wy + rlong(m, bnd_ptr + 32u));
                    wlong(m, pp + 0x280u, wx + rlong(m, bnd_ptr + 64u));
                    wlong(m, pp + 0x2a0u, wx + rlong(m, bnd_ptr + 96u));
                }
            }
        }
    }
    constexpr u32 kAdx2 = 0xfff2fb30u, kAdy2 = 0xfff2fe30u;
    for (u32 p = rlong(m, kActive), guard = 0; valid_proc(p) && guard < kProcSlots; p = rlong(m, p), ++guard) {
        if (m.rw(p + 0x20u) != 276u) continue; // RBTAPID
        const u8 period = rb(m, p + 0x208u);
        if (period != 2u && period != 3u) continue;
        const u32 obj = rlong(m, p + 0xc0u);   // PA8
        if (!valid_obj(obj) || !(m.rw(obj + 0xb0u) & 0x8000u) || rlong(m, obj + 0x160u) != p) continue;
        const u8 cd = rb(m, p + 0x210u);
        if (cd > 1u) {
            wb(m, p + 0x210u, u8(cd - 1u));
            continue;
        }
        wb(m, p + 0x210u, period);
        u8 idx = u8(rb(m, p + 0x218u) + 1u);   // CNTRXY
        if (idx >= 24u) idx = 0u;
        wb(m, p + 0x218u, idx);
        const u32 dx = rlong(m, kAdx2 + u32(idx) * 32u);
        const u32 dy = rlong(m, kAdy2 + u32(idx) * 32u);
        wlong(m, obj + 0x60u, rlong(m, obj + 0x60u) + dx); // OXVAL
        wlong(m, obj + 0x80u, rlong(m, obj + 0x80u) + dy); // OYVAL
    }
}

void enhanced_chaser_rlse_tick(Machine& m) {
    if (!m.enhanced || !enhanced_combat(m)) return;
    if (m.rw(kHaltWord) != 0) return;

    // One pickup is on the floor at a time, so a bigger team is offered the next one sooner:
    // SEND_ICON (ICONS.ASM) sleeping between two of them has its wait cut to the team's share.
    if (const int humans = extra_players_humans(m, m.rw(kStatus)); humans >= 2) {
        constexpr u16 kIconPid = 232u; constexpr u32 kNextPickup = 0xffed7010u, kWait = 0x91u;
        const u16 wait = u16(kWait * kTeamPickupWaitPct[std::min(humans, 4) - 1] / 100u);
        for (u32 p = rlong(m, kActive), guard = 0; valid_proc(p) && guard < kProcSlots; p = rlong(m, p), ++guard)
            if (m.rw(p + 0x20u) == kIconPid && rlong(m, p + 0xe0u) == kNextPickup && m.rw(p + 0x30u) > wait) m.ww(p + 0x30u, wait);
    }

    // ROBO.ASM RLSE decrements each live record's timer before spawning.
    // Single spawns (and the last <16 hulks, which bypass the gang roll) can otherwise
    // keep the process pool empty, and then no gun fires: a trial room stood still that way.
    // Retry due combat records on the next pass, without spending their budget.
    const u32 reserve = m.xplayers.joined_count() ? 44u : 28u + 4u * team_scale(m).bots;
    if (count_free_list(m, kPFree, reserve) < reserve) {
        for (u32 r = 0; r < 8; ++r) {
            const u32 rec = kWaveRam + r * 96u;
            const u16 type = m.rw(rec);
            if (!type) break;
            if (type != 7 && m.rw(rec + 16u) && m.rw(rec + 80u) == 1)
                m.ww(rec + 80u, 2);
        }
    }

    // 1. Keep TRAM1/TRAM2 pointed at live player objects while any chaser exists.
    //    (Spinning Blade clash runs in enhanced_chaser_tick so it keeps working even
    //    after OVERLORD RLSE finishes and ENDWAVE GO1 waits for the last razor.)
    const unsigned active_chasers = count_active_chasers(m);
    if (active_chasers > 0) {
        sync_chaser_targets(m);
    }

    // 2. Multi-phase BONUS SWARM SURGES (Grunts/Robots, Snakes/Orbs, and Climax Last-Stand).
    if (m.skill.room_start && m.frame_number > m.skill.room_start + 270u) {
        const u32 fp = count_free_list(m, kPFree, kProcSlots);
        const u32 fo = count_free_list(m, kOFree, kObjSlots);
        if (fp >= 68u && fo >= 112u) {
            const u32 circuit = std::min<u32>(m.rw(kCircuitWord), 2u);
            const u32 pct = difficulty_tuning(m.difficulty).enemies_pct[circuit];   // surges grow with the difficulty's budget
            // Phase A (bit 0): Mid-room Grunt (6) or Robot (10) surge!
            if (!(m.combat_wave.swarm_bonus_done & 1u)) {
                const u32 rec = find_wave_record(m, 6u) ? find_wave_record(m, 6u) : find_wave_record(m, 10u);
                if (rec) {
                    const u32 rem = m.rw(rec + 16u);
                    if (rem >= 40u && rem <= 1200u * pct / 100u && (next_swarm_rng(m) % 35u) == 0u) {
                        const u32 extra = (60u + circuit * 20u + (next_swarm_rng(m) % 26u)) * pct / 100u;
                        m.ww(rec + 16u, u16(std::min<u32>(rem + extra, 0x7fffu)));
                        m.ww(rec + 80u, 1u); // immediate release next tick!
                        m.combat_wave.swarm_bonus_done |= 1u;
                    }
                }
            }
            // Phase B (bit 1): Mid-room Snake (16) or Orb (2) surge!
            if (!(m.combat_wave.swarm_bonus_done & 2u)) {
                if (const u32 srec = find_wave_record(m, 16u)) {
                    const u32 rem = m.rw(srec + 16u);
                    if (rem >= 30u && rem <= 1400u * pct / 100u && (next_swarm_rng(m) % 32u) == 0u) {
                        const u32 extra = (70u + (next_swarm_rng(m) % 46u)) * pct / 100u;
                        m.ww(srec + 16u, u16(std::min<u32>(rem + extra, 0x7fffu)));
                        m.ww(srec + 80u, 1u);
                        m.combat_wave.swarm_bonus_done |= 2u;
                    }
                } else if (const u32 orec = find_wave_record(m, 2u)) {
                    const u32 rem = m.rw(orec + 16u);
                    if (rem >= 20u && rem <= 260u * pct / 100u && (next_swarm_rng(m) % 32u) == 0u) {
                        const u32 extra = (20u + (next_swarm_rng(m) % 17u)) * pct / 100u;
                        m.ww(orec + 16u, u16(std::min<u32>(rem + extra, 0x7fffu)));
                        m.ww(orec + 80u, 1u);
                        m.combat_wave.swarm_bonus_done |= 2u;
                    }
                }
            }
            // Phase C (bit 2): Climax Last-Stand Surge + kick any delayed Tank/Fatman!
            if (!(m.combat_wave.swarm_bonus_done & 4u) && m.frame_number > m.skill.room_start + 720u) {
                const u32 rec = find_wave_record(m, 6u) ? find_wave_record(m, 6u) :
                                find_wave_record(m, 10u) ? find_wave_record(m, 10u) : find_wave_record(m, 16u);
                if (rec) {
                    const u32 rem = m.rw(rec + 16u);
                    if (rem >= 25u && rem <= 240u && (next_swarm_rng(m) % 28u) == 0u) {
                        const u32 extra = (50u + circuit * 15u + (next_swarm_rng(m) % 21u)) * pct / 100u;
                        m.ww(rec + 16u, u16(std::min<u32>(rem + extra, 0x7fffu)));
                        m.ww(rec + 80u, 1u);
                        for (u16 stype : {u16(3u), u16(4u)}) {
                            if (const u32 srec = find_wave_record(m, stype)) {
                                if (m.rw(srec + 16u) > 0u && m.rw(srec + 80u) > 20u) m.ww(srec + 80u, 10u);
                            }
                        }
                        m.combat_wave.swarm_bonus_done |= 4u;
                    }
                }
            }
        }
    }

    // 3. Combat Spinning Razor (CHASER) wave spawner with adaptive pacing & wave-tail cutoff.
    auto& cw = m.combat_wave;
    if (cw.chasers_budget == 0 || cw.chasers_spawned >= cw.chasers_budget) return;
    const u32 rem_wave = wave_remaining_enemies(m);
    // Avoid spawning a stray late razor right as the final handful of grunts die,
    // while still letting short rooms spawn their first razor if remaining > 0.
    if (rem_wave == 0u || (cw.chasers_spawned > 0u && rem_wave <= 4u)) return;
    if (cw.chaser_cd > 1u) {
        // Adaptive cadence: when the arena has 0 active razors and cooldown is still long
        // (player killed the last razor briskly), tick down at 2x until ~3s remain.
        const u16 step = (active_chasers == 0u && cw.chasers_spawned > 0u && cw.chaser_cd > 60u) ? 2u : 1u;
        cw.chaser_cd = (cw.chaser_cd > step) ? u16(cw.chaser_cd - step) : 1u;
        return;
    }
    if (active_chasers >= cw.chasers_max_active) { cw.chaser_cd = 15u; return; }
    if (count_free_list(m, kPFree, kProcSlots) < 36u || count_free_list(m, kOFree, kObjSlots) < 64u) {
        cw.chaser_cd = 20u;
        return;
    }
    u32 p1_obj = 0, p2_obj = 0;
    bool p1_inv = false, p2_inv = false;
    const bool p1_live = player_is_targetable(m, 0, p1_obj, p1_inv) || valid_obj(rlong(m, kPlyrObjs));
    const bool p2_live = player_is_targetable(m, 1, p2_obj, p2_inv) || valid_obj(rlong(m, kPlyrObjs + 32u));
    if (!p1_live && !p2_live) { cw.chaser_cd = 15u; return; }
    u32 target_a9 = 0u;
    if (p1_live && p2_live) target_a9 = ((cw.chasers_spawned & 1u) != 0u) ? 32u : 0u;
    else if (p2_live) target_a9 = 32u;
    const u32 door = pick_safe_chaser_door(m);
    const u32 prev = valid_proc(m.c.a[13]) ? m.c.a[13] : kActive;
    if (m.variant_spawn(prev, 0, kStrtChsrPc, 0, target_a9, kCombatDoorTag | door, 0)) {
        ++cw.chasers_spawned;
        cw.chaser_cd = cw.chaser_interval ? cw.chaser_interval : 180u;
    } else {
        cw.chaser_cd = 20u;
    }
}

void enhanced_chaser_door_override(Machine& m) {
    if ((m.c.a[10] & 0xffff0000u) == kCombatDoorTag) {
        if (valid_proc(m.c.a[13])) wb(m, m.c.a[13] + kChsrFlagOff, kChsrFlagCombat);
        const u32 door = m.c.a[10] & 0xfu;
        if (door >= 1u && door <= 4u) m.c.a[0] = door;
    }
}

void enhanced_chaser_init_hp(Machine& m) {
    const u32 chaser_proc = m.c.a[0];
    if (!valid_proc(chaser_proc)) return;
    const bool combat = valid_proc(m.c.a[13]) && ((rb(m, m.c.a[13] + kChsrFlagOff) & kChsrFlagCombat) != 0u);
    if (combat) wb(m, kScrl, 0u); // guarantee @SCRL is clear so CHASER.ASM:225 never freezes in doorway
    const u16 max_hp = chaser_max_hp(m, combat);
    m.ww(chaser_proc + kChsrHpOff, max_hp);
    m.ww(chaser_proc + kChsrMaxHpOff, max_hp);
    wb(m, chaser_proc + kChsrFlagOff, u8(kChsrFlagHpInit | (combat ? kChsrFlagCombat : 0u)));
    wb(m, chaser_proc + kChsrHitFrameOff, 0u);
    wb(m, chaser_proc + kChsrKnockFrameOff, 0u);
    wb(m, chaser_proc + kChsrFlashFrameOff, 0u);
    wb(m, chaser_proc + kChsrAgeTicksOff, 0u);
    wb(m, chaser_proc + kChsrTingFrameOff, 0u);
}

u32 enhanced_chaser_hit(Machine& m) {
    // At CHASER.ASM:75 (0xffec0c10): A8 = chaser obj, A0 = chaser proc, A10 = bullet proc.
    // Retail just stored A10 into *proc(DLY). Return:
    //   0             -> continue retail TING sound + RETS
    //   0xffec0c70u   -> skip redundant TING sound (already rang within 3 frames) -> RETS
    //   0xffec0e90u   -> jump to KC2 CREATE 0, KCHS1 -> EXP1 + BLOW mine explosion!
    const u32 proc = m.c.a[0];
    if (!valid_proc(proc)) return 0u;
    if (rb(m, proc + kChsrGdieOff) != 0u) return kHitChsrRetPc;
    ensure_chaser_hp_init(m, proc, false);

    // Exact retail ROBO.EQU bullet subtypes (0x4201..0x4206):
    //   0x01 SUBLZR   (rifle)        -> 1 dmg
    //   0x02 SUBSPRY  (3-way spray)  -> 1 dmg per pellet
    //   0x03 SUBSPEW  (green bubble) -> 1 dmg (fires every 2 ticks!)
    //   0x04 SUBGRND  (grenade)      -> 5 dmg (3-frame dedup)
    //   0x05 SUBNOSTP (pierce/patch) -> 2 dmg (4-frame throttle: bullet does not die on hit)
    //   0x06 SUBSPEW2 (blast/SMLEXP) -> 4 dmg (4-frame throttle: explosion spans several frames)
    int dmg = 1;
    unsigned player = 0u;
    const u8 now = u8(m.frame_number & 0xffu);
    bool heavy_knock = false;
    if (valid_proc(m.c.a[10])) {
        const u8 mp = rb(m, m.c.a[10] + 0x138u); // MYPLYR: 1=P1, 2=P2
        if (mp == 2u) player = 1u;
        const u32 bobj = rlong(m, m.c.a[10] + 0x0c0u);
        if (valid_obj(bobj)) {
            const u16 sub = m.rw(bobj + 0x150u) & 0x00ffu;
            const u8 since = u8(now - rb(m, proc + kChsrHitFrameOff));
            if (sub == 0x04u) {          // SUBGRND grenade
                if (since < 3u) { wlong(m, proc + kChsrDlyOff, 0u); return kHitChsrRetPc; }
                wb(m, proc + kChsrHitFrameOff, now);
                dmg = 5;
                heavy_knock = true;
            } else if (sub == 0x05u) {   // SUBNOSTP non-stopping laser / burning floor patch
                if (since < 4u) { wlong(m, proc + kChsrDlyOff, 0u); return kHitChsrRetPc; }
                wb(m, proc + kChsrHitFrameOff, now);
                dmg = 2;
            } else if (sub == 0x06u) {   // SUBSPEW2 pod/variant blast
                if (since < 4u) { wlong(m, proc + kChsrDlyOff, 0u); return kHitChsrRetPc; }
                wb(m, proc + kChsrHitFrameOff, now);
                dmg = 4;
                heavy_knock = true;
            }
        }
    }

    // Prevent rapid spray/companion fire from infinitely juggling a razor backwards,
    // skip knockback while emerging from its spawn doorway (so bullets cannot push it
    // back behind a closing gate), and guard BLTDIR <= 8 before retail CHSX/CHSY lookup.
    const u8 cflags = rb(m, proc + kChsrFlagOff);
    const bool in_arena = (cflags & kChsrFlagInArena) != 0u;
    const bool valid_bltdir = valid_proc(m.c.a[10]) && m.rw(m.c.a[10] + 0x100u) <= 8u;
    const u8 knock_gap = chaser_is_enraged(m, proc) ? 7u : 5u;
    if (!in_arena || !valid_bltdir || (!heavy_knock && u8(now - rb(m, proc + kChsrKnockFrameOff)) < knock_gap)) {
        wlong(m, proc + kChsrDlyOff, 0u);
    } else {
        wb(m, proc + kChsrKnockFrameOff, now);
    }

    const u16 hp = m.rw(proc + kChsrHpOff);
    if (hp > u16(dmg)) {
        m.ww(proc + kChsrHpOff, u16(hp - u16(dmg)));
        flash_chaser_white(m, m.c.a[8], proc);
        // Throttle metallic TING SFX to avoid flooding the Williams sound queue under spray/companions.
        if (u8(now - rb(m, proc + kChsrTingFrameOff)) < 3u) return kHitChsrRetPc;
        wb(m, proc + kChsrTingFrameOff, now);
        return 0u;
    }

    m.ww(proc + kChsrHpOff, 0u);
    wb(m, proc + kChsrGdieOff, 1u);
    wb(m, proc + kChsrFlagOff, u8(rb(m, proc + kChsrFlagOff) | kChsrFlagScored));
    award_chaser_kill_points(m, player, m.c.a[8]);
    return kHitChsrKc2Pc; // redirects to KC2 -> CREATE 0, KCHS1 -> EXP1 + mine blast + BLOW BOOM3
}

void enhanced_chaser_tick(Machine& m) {
    // At CHASER.ASM:253 LPO (0xffec1bf0): A8 = chaser obj, A13 = chaser proc, A11 = TRAM1/TRAM2.
    // Runs every 3 frames right after bullet knockback (CHSX/CHSY) and right before CDELAY/PLTLINE.
    const u32 obj = m.c.a[8];
    const u32 proc = m.c.a[13];
    if (!valid_obj(obj) || !valid_proc(proc)) return;
    if (rb(m, proc + kChsrGdieOff) != 0u) return;

    u8 age = rb(m, proc + kChsrAgeTicksOff);
    if (age < 255u) { ++age; wb(m, proc + kChsrAgeTicksOff, age); }

    // 0. Player Spinning Blades (CHAINSAW, OID 0x0dxx) clash/parry against this razor.
    //    Runs here (every 3 frames) so blades keep working even after RLSE ends in ENDWAVE GO1.
    check_chaser_blade_clash(m, obj);
    if (rb(m, proc + kChsrGdieOff) != 0u) return;

    // 1. Arena wall bounds clamping: once a razor enters the playable floor (or after 45 ticks = 2.25s
    //    failsafe), strictly clamp OXPOS/OYPOS inside the walls so sustained gunfire knockback can
    //    NEVER push a combat razor off-screen and softlock ENDWAVE GO1!
    const FloorBounds fb = arena_floor_bounds(m);
    const s32 w = std::max<s32>(16, s16(m.rw(obj + 0xf0u)));
    const s32 h = std::max<s32>(16, s16(m.rw(obj + 0x100u)));
    const s32 min_x = fb.x0 - 4;
    const s32 max_x = std::max<s32>(min_x, fb.x1 - w + 4);
    const s32 min_y = fb.y0 - 6;
    const s32 max_y = std::max<s32>(min_y, fb.y1 - h + 4);
    const s32 x = s16(m.rw(obj + 0x70u));
    const s32 y = s16(m.rw(obj + 0x90u));
    u8 flags = rb(m, proc + kChsrFlagOff);
    if (x >= min_x && x <= max_x && y >= min_y && y <= max_y) {
        if (!(flags & kChsrFlagInArena)) {
            flags |= kChsrFlagInArena;
            wb(m, proc + kChsrFlagOff, flags);
        }
    } else if ((flags & kChsrFlagInArena) || age >= 45u) {
        const s32 cx = std::clamp(x, min_x, max_x);
        const s32 cy = std::clamp(y, min_y, max_y);
        if (cx != x) wlong(m, obj + 0x60u, u32(cx) << 16);
        if (cy != y) wlong(m, obj + 0x80u, u32(cy) << 16);
        if (!(flags & kChsrFlagInArena)) {
            flags |= kChsrFlagInArena;
            wb(m, proc + kChsrFlagOff, flags);
        }
    } else {
        // Still emerging from its spawn doorway: never allow knockback to push it off-world.
        const s32 cx = std::clamp(x, min_x - 56, max_x + 56);
        const s32 cy = std::clamp(y, min_y - 44, max_y + 44);
        if (cx != x) wlong(m, obj + 0x60u, u32(cx) << 16);
        if (cy != y) wlong(m, obj + 0x80u, u32(cy) << 16);
    }

    // 2. Enraged visual tell (< 40% HP): subtle bright metallic glint every 6 ticks (18 frames)
    //    so players immediately read that the razor is critical and about to detonate!
    if (chaser_is_enraged(m, proc) && (age % 6u) == 0u) {
        flash_chaser_white(m, obj, proc, true);
    }

    // 3. Smart target selection right before CDELAY triggers PLTLINE ((CDELAY & 7) == 1).
    if ((rb(m, proc + kChsrCdelayOff) & 7u) == 1u) {
        sync_chaser_targets(m);
        u32 p1 = 0, p2 = 0;
        bool inv1 = false, inv2 = false;
        const bool ok1 = player_is_targetable(m, 0, p1, inv1);
        const bool ok2 = player_is_targetable(m, 1, p2, inv2);
        if ((flags & kChsrFlagCombat) && (ok1 || ok2)) {
            const s32 rx = x + w / 2, ry = y + h / 2;
            auto score_target = [&](u32 po, bool inv) -> s64 {
                const s64 dx = (s16(m.rw(po + 0x70u)) + s16(m.rw(po + 0xf0u)) / 2) - rx;
                const s64 dy = (s16(m.rw(po + 0x90u)) + s16(m.rw(po + 0x100u)) / 2) - ry;
                s64 d = s64(isqrt32(u64(dx * dx + dy * dy)));
                // Deprioritize freshly respawned flashing players when another target is available.
                if (inv) d += 180;
                return d;
            };
            if (ok1 && ok2) {
                m.c.a[11] = (score_target(p1, inv1) <= score_target(p2, inv2)) ? kTram1 : kTram2;
            } else {
                m.c.a[11] = ok1 ? kTram1 : kTram2;
            }
        }
        // Guard retail LPTP2 infinite loop if both TRAM1 and TRAM2 are temporarily null (both dead).
        if (!valid_obj(rlong(m, m.c.a[11]))) {
            wb(m, proc + kChsrCdelayOff, 2u); // skip PLTLINE this tick
            wlong(m, obj + 0x20u, 0u);
            wlong(m, obj + 0x40u, 0u);
        }
    }
}

void enhanced_chaser_tune_vel(Machine& m) {
    // At CHASER.ASM:268 (0xffec1d50), immediately after CALLR PLTLINE returns (A5=vx, A6=vy).
    // A8 = chaser obj, A0 = target player obj, A13 = chaser proc.
    const u32 obj = m.c.a[8];
    const u32 target = m.c.a[0];
    const u32 proc = m.c.a[13];
    if (!valid_obj(obj) || !valid_obj(target) || !valid_proc(proc)) return;

    const bool combat = (rb(m, proc + kChsrFlagOff) & kChsrFlagCombat) != 0u;
    const bool enraged = chaser_is_enraged(m, proc);

    // Center-to-center Euclidean pursuit (eliminates retail Manhattan diagonal slowdown and DIVS/0).
    const s32 rx = s16(m.rw(obj + 0x70u)) + s16(m.rw(obj + 0xf0u)) / 2;
    const s32 ry = s16(m.rw(obj + 0x90u)) + s16(m.rw(obj + 0x100u)) / 2;
    const s32 tx = s16(m.rw(target + 0x70u)) + s16(m.rw(target + 0xf0u)) / 2;
    const s32 ty = s16(m.rw(target + 0x90u)) + s16(m.rw(target + 0x100u)) / 2;
    const s32 dx = tx - rx;
    const s32 dy = ty - ry;
    const u32 dist = isqrt32(u64(s64(dx) * dx + s64(dy) * dy));

    // Speed in 16.16 fixed point (65536 = 1.0 px/frame; Widescreen player walk ~1.79 px/f):
    //   End-of-wave chaser: 1.56 px/f (102236)
    //   Combat C1/C2/C3:    1.50 / 1.64 / 1.78 px/f (+0.06/Encore, cap 1.96)
    //   Enraged (<40% HP):  +18% surge (C1 1.77, C2 1.94, C3 2.10, cap 2.20 px/f)
    s32 speed = 102236;
    if (combat) {
        const u32 circuit = std::min<u32>(m.rw(kCircuitWord), 2u);
        const u32 season = enhanced_season(m);
        const s32 pct = s32(difficulty_tuning(m.difficulty).razor_speed_pct);   // 95 / 97 / 100%
        speed = ((circuit == 0u ? 98304 : circuit == 1u ? 107479 : 116654) + s32(season) * 3932) * pct / 100;
        if (speed > 128450 * pct / 100) speed = 128450 * pct / 100;
        if (enraged) speed = std::min<s32>(speed * 118 / 100, 144179 * pct / 100);
        // Tighter tracking cadence than retail's 21 frames: 18 frames normal, 12 frames enraged!
        wb(m, proc + kChsrCdelayOff, enraged ? 4u : 6u);
    }

    if (dist > 0u) {
        m.c.a[5] = u32(s32(s64(dx) * speed / s64(dist)));
        m.c.a[6] = u32(s32(s64(dy) * speed / s64(dist)));
    } else {
        m.c.a[5] = 0u;
        m.c.a[6] = 0u;
    }
}

bool enhanced_chaser_blocks_clear(Machine& m) {
    if (!m.enhanced) return false;
    for (u32 slot = 0; slot < kObjSlots; ++slot) {
        const u32 obj = kObjFirst + slot * kObjStride;
        if (m.rw(obj + 0x150u) != kOidChaser || !(m.rw(obj + 0xb0u) & 0x8000u)) continue;
        const u32 proc = rlong(m, obj + 0x160u);
        if (!valid_proc(proc)) continue;
        if ((rb(m, proc + kChsrFlagOff) & kChsrFlagCombat) != 0u && rb(m, proc + kChsrGdieOff) == 0u) return true;
    }
    // Also guard the 1-frame window while a combat STRT_CHSR process is queued before spawning CHASER.
    for (u32 p = rlong(m, kActive), guard = 0; valid_proc(p) && guard < kProcSlots; p = rlong(m, p), ++guard) {
        if (rlong(m, p + 0xe0u) == kStrtChsrPc && (rlong(m, p + 0x80u) & 0xffff0000u) == kCombatDoorTag) return true;
    }
    return false;
}

bool enhanced_chaser_skip_again(Machine& m) {
    // Unified explosion handler at CHASER.ASM:111 (0xffec1040) inside KCHS1:
    // A8 = exploding chaser obj, A13 = KCHS1 (PROCID 0) or KCHS (PROCID 0x0110 KCHAS after player death).
    const u32 obj = m.c.a[8];
    if (!valid_obj(obj)) return false;
    const u32 proc = rlong(m, obj + 0x160u);
    const u8 flags = valid_proc(proc) ? rb(m, proc + kChsrFlagOff) : 0u;
    const bool combat = (flags & kChsrFlagCombat) != 0u;
    const bool killed_by_player_death = valid_proc(m.c.a[13]) && m.rw(m.c.a[13] + 0x20u) == kKchasPid;

    const s32 rx = s16(m.rw(obj + 0x70u)) + s16(m.rw(obj + 0xf0u)) / 2;
    const s32 ry = s16(m.rw(obj + 0x90u)) + s16(m.rw(obj + 0x100u)) / 2;
    const unsigned pl = nearest_player_to(m, rx, ry);

    if (!killed_by_player_death) {
        // Award points if destroyed via Player Force-Field Ring (KC2) where HIT_CHSR didn't run.
        if (!(flags & kChsrFlagScored)) {
            if (valid_proc(proc)) wb(m, proc + kChsrFlagOff, u8(flags | kChsrFlagScored));
            award_chaser_kill_points(m, pl, obj);
        }
        // Subtle 8-tick mine detonation thump + genuine retail WPN3 collateral blast (works in all modes!).
        trigger_razor_shake(m, 8u);
        spawn_razor_mine_blast(m, rx, ry, pl);
        // Chain-detonate nearby Spinning Razors within 66 px!
        for (u32 slot = 0; slot < kObjSlots; ++slot) {
            const u32 other = kObjFirst + slot * kObjStride;
            if (other == obj || m.rw(other + 0x150u) != kOidChaser || !(m.rw(other + 0xb0u) & 0x8000u)) continue;
            const s32 ox = s16(m.rw(other + 0x70u)) + s16(m.rw(other + 0xf0u)) / 2;
            const s32 oy = s16(m.rw(other + 0x90u)) + s16(m.rw(other + 0x100u)) / 2;
            const s32 ddx = ox - rx, ddy = oy - ry;
            if (ddx * ddx + ddy * ddy <= 66 * 66) {
                enhanced_chaser_damage_obj(m, other, 12, pl);
            }
        }
    }
    return combat;
}

bool enhanced_chaser_damage_obj(Machine& m, u32 obj, int dmg, unsigned player) {
    if (!m.enhanced || !valid_obj(obj) || m.rw(obj + 0x150u) != kOidChaser) return false;
    if (!(m.rw(obj + 0xb0u) & 0x8000u)) return false;
    const u32 proc = rlong(m, obj + 0x160u);
    if (!valid_proc(proc) || rb(m, proc + kChsrGdieOff) != 0u) return false;
    ensure_chaser_hp_init(m, proc, false);
    const u16 hp = m.rw(proc + kChsrHpOff);
    if (hp > u16(dmg)) {
        m.ww(proc + kChsrHpOff, u16(hp - u16(dmg)));
        flash_chaser_white(m, obj, proc);
        return false;
    }
    m.ww(proc + kChsrHpOff, 0u);
    wb(m, proc + kChsrGdieOff, 1u);
    wb(m, proc + kChsrFlagOff, u8(rb(m, proc + kChsrFlagOff) | kChsrFlagScored));
    award_chaser_kill_points(m, player, obj);
    const u32 prev = valid_proc(m.c.a[13]) ? m.c.a[13] : kActive;
    m.variant_spawn(prev, 0, kKchs1Pc, obj, 0, 0, 0);
    return true;
}

void enhanced_chaser_smart_bomb(Machine& m, unsigned player) {
    if (!m.enhanced) return;
    for (u32 slot = 0; slot < kObjSlots; ++slot) {
        const u32 obj = kObjFirst + slot * kObjStride;
        if (m.rw(obj + 0x150u) != kOidChaser) continue;
        extra_players_bomb_victim(m, obj);
        enhanced_chaser_damage_obj(m, obj, 999, player);
    }
}

}  // namespace stv::gsp
