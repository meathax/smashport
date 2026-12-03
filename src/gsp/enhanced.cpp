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

void Machine::queue_aimed_sprite() {
    const u32 obj=c.a[0];
    if(obj<0x010003a0 || obj>=0x010003a0+420*0x1f0 || (obj-0x010003a0)%0x1f0)return;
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

    auto relocate_arena = [&](u32 mod) -> u32 {
        if (auto it = relocated.find(mod); it != relocated.end()) return it->second;
        const int xs = r.w(mod), ys = r.w(mod + 16), n = r.w(mod + 32);
        if (xs < kArenaW - 1 || xs > kArenaW + 1) {
            relocated[mod] = mod;
            return mod;
        }
        const u32 blk = r.l(mod + 48), hdrs = r.l(mod + 80);
        constexpr u32 studio = 0xFFF6C840u;
        constexpr u32 metal = 0xFFF5C7E0u;
        const bool known_headers = hdrs == metal || hdrs == 0xFFF62AB0u ||
            hdrs == 0xFFF70370u || hdrs == 0xFFF82400u ||
            hdrs == 0xFFF8C050u || hdrs == 0xFFF94DC0u;
        if (!known_headers || n <= 0 || n > 256 || widen <= 0 || widen > 256) {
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
        auto extend = [&](const B& b, int extra, int insert, int from, int length, int x) {
            B dest = b;
            dest.x = u16(x);
            materialize(dest, b.w + extra, b.ht, [&](int dx, int y) {
                const int sx = dx < insert ? dx : dx < insert + extra ?
                    from + (dx - insert) % length : dx - extra;
                return pixel(b, sx, y);
            });
        };
        auto move = [&](B b, int dx) {
            b.x = u16(int(b.x) + dx);
            out.push_back(b);
        };
        for (const B& b : original) {
            const int x = b.x, y = b.y, bw = b.w, bh = b.ht;
            if (mod == studio) {
                // One rigid centre set keeps the podiums, cameras, door and
                // scripted walking lane in the same relative coordinate space.
                if (b.h == 0x000e) {
                    const bool left = x < 196;
                    extend(b, left ? wl : wr, left ? 20 : bw - 20,
                           left ? 19 : bw - 20, 1, left ? x : x + wl);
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
            if (bw >= 150 && bh <= 17 && y >= 238) {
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
            tile(20, 54, 116, wl);    tile(20, 338 + wl, 116, wr);
            tile(8, 1, 173, wl);      tile(8, 392 + wl, 173, wr);
        } else if (hdrs != metal) {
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
            const int mw = r.w(mod), mh = r.w(mod + 16);
            if (raw != 0x8000 && raw != 0x8001) {
                const int x = int(int16_t(raw));
                if (mw >= kArenaW - 1 && mw <= kArenaW + 1) rooms[std::size_t(c)].push_back({x, int(int16_t(r.w(e + 48)))});
                // pieces kept at 4:3 width sit centred in their widened column: vertical
                // passages (400 wide, between rows of rooms, joining the top/bottom doors)
                // and the 393x259 bonus rack-up screens below the boss rooms
                const bool centred = (mw >= 395 && mw <= 405 && mh < 150) || mw == kRackupW;
                r.w(e + 32) = u16(x + widen * column(x, 477) + (centred ? widen / 2 : 0));
            }
            const u32 relocated_mod = relocate_arena(mod);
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
        const bool robot=base==0xffe13018u || base==0xffe12f58u;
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
            // Ruleset 14 admission caps (tools/balance/widescreen_balance_model.py):
            // high concurrent crowd caps sized for the 300-item arsenal while
            // staying safely below the 240-process pool (with variant reserve)
            // and signed-byte ceiling after +6 operator GRUNTMOD.
            // Robots 275% (max 88), Galaga squads 275% (max 80), circuit-3
            // grunts 260% (max 88), circuit-1 grunts 220% (max 84), orbs 180%
            // (max 50), circuit-1 Mr. Shrapnel 180% (max 20; C2/C3 MAXFAT=8).
            const unsigned scaled=robot||squad?(11u*original+2u)/4u:
                                  late_grunt?(13u*original+2u)/5u:
                                  opening_grunt?(11u*original+2u)/5u:
                                  (9u*original+2u)/5u;
            const unsigned cap=robot||late_grunt?88u:
                               opening_grunt?84u:
                               squad?80u:
                               orb?50u:20u;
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

u32 enhanced_continue_penalty_amount(u32 score_bcd, unsigned nth) {
    const u32 pct = nth <= 1 ? 15 : nth == 2 ? 25 : 35;
    const u64 cut = u64(bcd_to_u32(score_bcd)) * pct / 100 / 10000 * 10000;
    return u32_to_bcd(std::clamp<u32>(u32(cut), bcd_to_u32(ENHANCED_CONTINUE_PENALTY_BCD), 1500000u));
}

void enhanced_continue_penalty(Machine& m, u32 player_data) {
    const u32 i = (player_data + 0x40u - 0x01000000u) >> 4;
    const u32 score = u32(m.ram[i]) | (u32(m.ram[i + 1]) << 16);
    auto& taken = m.skill.continues[player_data == 0x010863e0u ? 1 : 0];
    if (!score) { taken = 0; return; }   // fresh join: retail cleared the score
    if (taken < 255) ++taken;
    const u32 next = bcd_sub_clamped(score, enhanced_continue_penalty_amount(score, taken));
    m.ram[i] = u16(next);
    m.ram[i + 1] = u16(next >> 16);
}

bool enhanced_kill_points_halved(Machine& m) {
    return m.enhanced && enhanced_scene(m) && rb(m, 0x010de430u) == 0;   // BOSSON clear
}

namespace {
constexpr u32 kP1Data = 0x01086220u, kP2Data = 0x010863e0u, kStatus = 0x010ee600u;
constexpr u32 kWaveRam = 0x010ddef0u, kCircuitWord = 0x010eb610u;
constexpr u32 kPScore = 0x40u, kPLives = 0x140u;
constexpr u64 kChainWindow = 90;
u32 player_data_of(int p) { return p ? kP2Data : kP1Data; }
void add_score(Machine& m, int p, u32 bcd) {
    if (!bcd) return;
    const u32 i = (player_data_of(p) + kPScore - 0x01000000u) >> 4;
    const u32 next = bcd_add_clamped(u32(m.ram[i]) | (u32(m.ram[i + 1]) << 16), bcd);
    m.ram[i] = u16(next); m.ram[i + 1] = u16(next >> 16);
}
void settle_chain(Machine& m, int p) {
    auto& k = m.skill;
    const std::size_t i = std::size_t(p);
    const u32 bonus = enhanced_chain_bonus(k.chain[i]);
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
constexpr u32 kMoneyActive = 1u << 6, kEncorePending = 1u << 20;
constexpr u32 kMoneySeenMask = 0x0fu;            // bits 0-3: eligible rooms visited this floor
constexpr u32 kMoneyTargetMask = 0x30u;          // bits 4-5: money-room rank (1-3)
constexpr u32 kMoneyLastWaveMask = 0x1fu << 21;  // bits 21-25: last eligible wave (0 = none)
constexpr u32 kMoneyTargets = 3;                 // 1st-3rd eligible room of the floor
bool boss_room(u32 c, u32 w) { return (c == 0 && w == 10) || (c == 1 && w == 7) || (c == 2 && (w == 7 || w == 21)); }
bool prize_room(u32 c, u32 w) { return (c == 0 && w == 5) || (c > 0 && (w == 12 || w == 14)); }   // ROBO.ASM O_ITEMS rooms
// Per-floor money-room rank. The floor's first-room frame, the floor, the
// season and both live scores seed a splitmix-style hash: replays re-run the
// same frames so the choice reproduces, while separate runs and later floors
// land in different rooms. A later floor's scores also make it differ when its
// entry frame happens to repeat.
u32 money_target(Machine& m, u32 circuit, u32 season) {
    auto score = [&](u32 data) {
        const u32 a = data + kPScore;
        return u64(bcd_to_u32(rlong(m, a)));
    };
    u64 x = m.frame_number * 0x9e3779b97f4a7c15ull;
    x ^= (u64(circuit) + 1) * 0xbf58476d1ce4e5b9ull;
    x ^= (u64(season) + 1) * 0x94d049bb133111ebull;
    x ^= score(kP1Data) * 0xd6e8feb86659fd93ull;
    x ^= score(kP2Data) * 0xa0761d6478bd642full;
    x ^= x >> 30; x *= 0xbf58476d1ce4e5b9ull;
    x ^= x >> 27; x *= 0x94d049bb133111ebull;
    x ^= x >> 31;
    return 1 + u32(x % kMoneyTargets);
}
}  // namespace

u32 enhanced_chain_bonus(unsigned kills) {
    return kills < 10 ? 0 : u32_to_bcd(std::min(25000u, 200u * (kills - 9)));
}

u32 enhanced_kill_award(Machine& m, u32 amount_bcd, u32 player_data) {
    if (!m.enhanced || !enhanced_scene(m)) return amount_bcd;
    if (player_data == kP1Data || player_data == kP2Data) {
        const std::size_t p = player_data == kP2Data;
        auto& k = m.skill;
        if (k.chain[p] && m.frame_number - k.last_kill[p] > kChainWindow) settle_chain(m, int(p));
        if (k.chain[p] < 0xffff) ++k.chain[p];
        k.last_kill[p] = m.frame_number;
    }
    if (rb(m, 0x010de430u)) return amount_bcd;   // boss active: retail award
    const u32 v = bcd_to_u32(amount_bcd);
    // Ruleset 14: 30% solo, 25% co-op (where retail SCRADD2 doubles kills) aligns
    // full-run score extra lives with retail Smash TV (~14.6 score 1UPs).
    const u32 paid = m.rw(kStatus) == 3 ? v / 4 : v * 3 / 10;
    return u32_to_bcd(enhanced_money_room(m) ? paid * 2 : paid);
}

unsigned enhanced_season(const Machine& m) { return (m.skill.meta >> 16) & 15u; }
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

bool enhanced_money_room(const Machine& m) { return m.enhanced && (m.skill.meta & kMoneyActive); }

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
    const bool coop = m.rw(kStatus) == 3;
    auto& meta = m.skill.meta;
    const u32 circuit = std::min<u32>(m.rw(kCircuitWord), 2u), wave = m.rw(kWaveWord);
    if (circuit == 0 && wave == 1) {   // a new game, or the first room of an encore season
        if (!(meta & kEncorePending)) meta &= ~(0xfu << 16);
        meta &= ~kEncorePending;
        // A new game reuses floor marker 1. Clear it (and the room count) so
        // the first floor is re-rolled like every other floor instead of
        // keeping the previous game's room.
        meta &= ~0xff00u;
        meta &= ~(kMoneySeenMask | kMoneyLastWaveMask);
    }
    const u32 season = enhanced_season(m);
    // One DOUBLE MONEY room per floor: a random 1st-3rd eligible room (never a
    // boss, prize or secret room), so every route meets it before the boss.
    const u32 marker = season * 3 + circuit + 1;
    if (((meta >> 8) & 0xffu) != marker) {
        const u32 target = money_target(m, circuit, season);
        meta = (meta & ~0xff7fu) | (marker << 8) | ((target << 4) & kMoneyTargetMask);
        meta &= ~kMoneyLastWaveMask;
    }
    meta &= ~kMoneyActive;
    if (!boss_room(circuit, wave) && !prize_room(circuit, wave) && !(circuit == 2 && wave == 22)) {
        const u32 last = (meta & kMoneyLastWaveMask) >> 21;
        if (wave == last) {
            // A death/continue reloads the same room: it keeps its rank, and a
            // money room stays a money room when it is replayed.
            if ((meta & kMoneySeenMask) == ((meta >> 4) & 3u)) meta |= kMoneyActive;
        } else {
            const u32 seen = std::min<u32>((meta & kMoneySeenMask) + 1, 15u);
            meta = (meta & ~kMoneySeenMask) | seen;
            meta = (meta & ~kMoneyLastWaveMask) | (std::min<u32>(wave, 0x1fu) << 21);
            if (seen == ((meta >> 4) & 3u)) meta |= kMoneyActive;
        }
    }
    m.score_report.chain_room = {};
    u32 budget = 0;
    for (u32 r = 0; r < 8; ++r) {
        const u32 rec = kWaveRam + r * 96;
        const u16 type = m.rw(rec);
        if (!type) break;
        const bool ordinary = type == 6 || type == 10 || type == 2;   // grunts, robots, orbs
        const bool specialist = type == 3 || type == 4;               // tanks, Mr. Shrapnel
        if (!ordinary && !specialist) continue;
        u32 n = m.rw(rec + 16);
        if (coop || season) {
            // Ruleset 14: co-op scales ordinary waves x1.45 and tanks/Shrapnel
            // x1.25; each encore season adds +20%. ROBOTS.ASM:929 is widened to
            // 0x7fff in Widescreen so robots scale cleanly past 1023.
            const u32 num = coop ? (ordinary ? 29u : 25u) : 20u;
            n = n * num / 20u * (10u + 2u * season) / 10u;
            n = std::min<u32>(n, 0x7fffu);
            m.ww(rec + 16, u16(n));
        }
        // Weighted room budget for the par timer: grunts/robots 1, orbs 2,
        // Mr. Shrapnel 8, tanks 15 (keeps specialist showcase rooms fair).
        budget += type == 2 ? n * 2u : type == 4 ? n * 8u : type == 3 ? n * 15u : n;
    }
    auto& k = m.skill;
    k.room_budget = budget;
    k.room_start = m.frame_number ? m.frame_number : 1;
    for (int p = 0; p < 2; ++p) {
        const u16 lives = m.rw(player_data_of(p) + kPLives);
        k.room_lives[std::size_t(p)] = u8(lives ? std::min<u16>(lives, 254) + 1 : 0);
    }
}

void enhanced_room_clear(Machine& m) {
    auto& k = m.skill;
    if (!m.enhanced || !k.room_start) return;
    const bool coop = m.rw(kStatus) == 3;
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
        add_score(m, p, u32_to_bcd(r.nodeath[i] + r.fast[i]));
    }
    r.clear_frame = m.frame_number ? m.frame_number : 1;
    k.room_start = 0; k.room_lives = {};
    k.meta &= ~kMoneyActive;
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

}  // namespace stv::gsp
