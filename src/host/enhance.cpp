#include "stv/host/enhance.hpp"
#include "stv/gsp/stock_pictures.hpp"
#include "stv/host/gpu_effects.hpp"
#include "particle_cues.hpp"
#include "stv/gsp/scene.hpp"
#include <algorithm>
#include <cmath>
namespace stv::host {
namespace {
// L8 image descriptors: symbols_l8.json unique relocation-masked matches;
// source HULKS BLOOD/BLDOTS and BOOM2 animation tables. No death inference.
EffectKind classify(uint32_t image, uint16_t oid) {
    if ((image >= 0xfffa9160u && image <= 0xfffa9860u && (image-0xfffa9160u)%0x80u==0))
        return EffectKind::Blood;
    if (gsp::Machine::is_stock_blast_image(image))
        return EffectKind::Explosion;
    // First fragments created by HULKS.ADDPCS2 and ADPCS4 (orb death).
    if(!oid && (image==0xfffa8d60u || image==0xfffd2dd0u || image==0xfffd1650u))return EffectKind::FleshBreak;
    if(!oid && (image==0xfffb5ca0u || image==0xfffb44a0u || image==0xfffd30d0u))return EffectKind::MetalBreak;
    // COBRA.ASM FLAME/FLAME2 (FLM1..FLM12A, neutral until CLSENMY|TYPCOB|SUBCOBFLM) and the
    // wall man's TANK.ASM ABALL fireball (WBUL6..WBUL9, TYPCBALL/TYPCBL2), symbols_l8.json.
    if(gsp::pictures::flame(image) && (oid==0 || oid==0x8a40))return EffectKind::Flame;
    if(image>=0xfffbd620u && image<=0xfffbd820u && (image-0xfffbd620u)%0x80u==0 && (oid==0x9500 || oid==0x9600))return EffectKind::Flame;
    // FATMAN.ASM SHRAPNL pieces (MTL1 onward, OID TYPCBALL).
    if(image>=0xfffb75a0u && image<=0xfffb79a0u && (image-0xfffb75a0u)%0x80u==0 && oid==0x9500)return EffectKind::Shrapnel;
    if (oid==0x8500 || (oid==0x9500 && image==0xfffb92a0u)) return EffectKind::EnemyShot;
    if (oid >= 0x4201 && oid <= 0x4206) return EffectKind::Projectile;
    return EffectKind::None;
}
// L8 ROBO.EQU body types. Chasers, wall men and tank bases can be neutral.
// Cobra flames, cannon shells, mines, lasers, prizes and scenery have no body.
bool enemy_body(uint16_t oid) {
    if(oid==0x0800 || oid==0x0b00 || oid==0x0e00)return true;
    if((oid&0xe000)!=0x8000)return false;
    switch((oid>>8)&31){
    case 10:return (oid&255)<0x40;
    case 3: case 4: case 6: case 8: case 9: case 11: case 14:
    case 16: case 17: case 18: case 24: case 25:return true;
    default:return false;
    }
}
unsigned body_flags(uint16_t oid){
    const unsigned sub=oid&255;
    switch((oid>>8)&31){
    case 3: case 4: case 5: case 8: case 9: case 11: case 14: case 17:
    case 21: case 22: case 23: case 26:return MachinePart;
    case 10: // Cobra's segmented shell, and the bleeding head/neck assembly (COBRA.ASM).
        return BossPart|(sub==0x30?0u:MachinePart);
    case 24: // MUTOID.ONLIST: tank halves 1/2, torso 3/4, arms 5/6, head 7, helper 8.
        return BossPart|((sub>=3 && sub<=7)?0u:MachinePart);
    case 25: // RBINIT / SKINIT: robot face panels, glass and photon emitters.
        return BossPart|MachinePart;
    default:return 0;
    }
}
}
void EnemyRemainsTracker::observe(std::span<const uint16_t> ram,gsp::ObjectEvent event,uint32_t node,uint64_t cycle,
                                 std::span<const uint8_t> gfx,std::span<const uint32_t> pens,uint32_t partner){
    const auto offset=node-gsp::object_pool_base;
    if(offset>=gsp::object_slots*gsp::object_stride || offset%gsp::object_stride || ram.size()!=65536)return;
    auto& slot=slots_[offset/gsp::object_stride];
    if(event==gsp::ObjectEvent::Insert)slot={true,false,{}};
    auto word=[&](uint32_t a){return ram[(a-0x01000000u)>>4];};
    const uint32_t room=uint32_t(word(0x010eb610))<<16 | word(0x010eb630);
    if(!gsp::live_arena_state(word(0x010865a0),uint32_t(word(0x010dd4e0))|uint32_t(word(0x010dd4f0))<<16) ||
       word(0x010865a0)==0x18){slot={};return;}
    if(slot.contactExpires && cycle>slot.contactExpires){
        slot.blasted=false;slot.blastDx=slot.blastDy=0;slot.contactExpires=0;
    }
    auto centre=[&](uint32_t obj,unsigned pos,unsigned size){
        return float(int16_t(word(obj+pos)))+.5f*word(obj+size);
    };
    if(event==gsp::ObjectEvent::MachineWound){
        const auto oid=word(node+0x150);
        const bool eye=oid==0x9904 || oid==0x9905;
        if(!eye && oid!=0x9805 && oid!=0x9806)return;
        const float w=word(node+0xf0),h=word(node+0x100);
        if(w<1 || h<1 || w>160 || h>160)return;
        const bool left=oid==0x9805 || oid==0x9904;
        float x=centre(node,0x70,0xf0)+(eye?0.f:(left?.32f:-.32f)*w);
        float y=float(int16_t(word(node+0x90)))+h*(eye?.5f:.28f);
        const unsigned pal=word(node+0x110);
        impacts_.push_back({x,y,left?-1.f:1.f,.24f,oid,BrokenJoint,room,(pal&0xf00)|((pal>>8)&0xc0)});
        return;
    }
    if(event==gsp::ObjectEvent::SmartBombStart){
        const auto player=word(node+0x150);
        if(player==0x4101 || player==0x4102)
            smartBombs_[player-0x4101]={centre(node,0x70,0xf0),centre(node,0x90,0x100),room,true};
        return;
    }
    if(event==gsp::ObjectEvent::SmartBombVictim){
        slot.blasted=true;
        slot.contactExpires=0;
        slot.blastDx=slot.blastDy=0;
        // SBOMB carries the scoring player's P1DATA/P2DATA in A9.
        if(partner==0x01086220 || partner==0x010863e0){
            const auto& src=smartBombs_[partner==0x010863e0];
            if(src.valid && src.room==room){
                slot.blastDx=centre(node,0x70,0xf0)-src.x;
                slot.blastDy=centre(node,0x90,0x100)-src.y;
            }
        }
        return;
    }
    if(event==gsp::ObjectEvent::Blast){slot.blasted=true;slot.contactExpires=0;return;}
    if(event==gsp::ObjectEvent::Contact){
        auto other=partner-gsp::object_pool_base;
        if(!slot.inserted || other>=gsp::object_slots*gsp::object_stride || other%gsp::object_stride)return;
        const auto weapon=word(partner+0x150);
        if((weapon>=0x4201 && weapon<=0x4206) || weapon==0x9500 || weapon==0x9600 || weapon==0x4103 || weapon==0x4104){
            slot.blasted=weapon==0x4204 || weapon==0x4206 || weapon==0x9600;
            // An accepted hit can leave a boss alive. Only carry it into a
            // contemporaneous death/retag, unless the retail blast hook confirms it.
            slot.contactExpires=slot.blasted?cycle+185000:0;
            slot.blastDx=slot.blasted?centre(node,0x70,0xf0)-centre(partner,0x70,0xf0):0;
            slot.blastDy=slot.blasted?centre(node,0x90,0x100)-centre(partner,0x90,0x100):0;
        }
        if(weapon>=0x4201 && weapon<=0x4206){
            const auto oid=word(node+0x150);
            if(enemy_body(oid)){
                auto longword=[&](uint32_t a){return uint32_t(word(a))|(uint32_t(word(a+16))<<16);};
                const float x=float(int16_t(word(node+0x70))),y=float(int16_t(word(node+0x90)));
                const float w=float(word(node+0xf0)),h=float(word(node+0x100));
                const float sx=float(int16_t(word(partner+0x70))),sy=float(int16_t(word(partner+0x90)));
                const float px=std::clamp(sx,x,x+w-1),py=std::clamp(sy,y,y+h-1);
                unsigned material=body_flags(oid);
                // A fleshy boss component can also carry armor or a weapon.
                // Require skin-coloured ink at the impact before adding blood.
                if((material&BossPart) && !(material&MachinePart) && !gfx.empty() && pens.size()==4096){
                    const unsigned flags=word(node+0xb0),pal=word(node+0x110);
                    uint32_t sag=longword(node+0xd0);
                    if(flags&16)sag-=uint32_t(w-1)*8;
                    const int64_t first=(sag>=0x02000000u?sag-0x02000000u:sag)>>3;
                    const int pitch=(int16_t(word(node+0xc0))+((flags&16)?-int(w):int(w))+3)&~3;
                    const unsigned bank=(pal&0xf00)|((pal>>8)&0xc0);
                    bool skin=false;
                    for(int j=-1;j<=1;++j)for(int i=-1;i<=1;++i){
                        int tx=int(px-x)+i,ty=int(py-y)+j;
                        if(tx<0 || ty<0 || tx>=int(w) || ty>=int(h))continue;
                        if(flags&16)tx=int(w)-1-tx;
                        const int64_t at=first+int64_t(pitch)*ty+tx;
                        if(at<0 || uint64_t(at)>=gfx.size() || !gfx[size_t(at)])continue;
                        const auto rgb=pens[bank|(gfx[size_t(at)]&63)];
                        const unsigned r=(rgb>>16)&255,g=(rgb>>8)&255,b=rgb&255;
                        skin|=r>g+15 && g>=40 && b>=20 && g*100>=r*35 && b*100>=r*20 && b*100>=g*60;
                    }
                    if(!skin)material|=MachinePart;
                }
                impacts_.push_back({px,py,
                    float(int32_t(longword(partner+0x20)))/65536.f,
                    float(int32_t(longword(partner+0x40)))/65536.f,oid,material,room,0,weapon});
            }
        }
        return;
    }
    if(!slot.inserted && event==gsp::ObjectEvent::Retag)return;
    const auto oid=word(node+0x150), w=word(node+0xf0), h=word(node+0x100);
    if(event==gsp::ObjectEvent::Retag && slot.blasted && enemy_body(oid) && !enemy_body(uint16_t(partner)))
        slot.contactExpires=0; // retain the killing hit through the death animation
    if(enemy_body(oid) && w && h && w<=512 && h<=512){
        const float x=float(int16_t(word(node+0x70)))+w*.5f;
        const float y=float(int16_t(word(node+0x90)))+h*.85f;
        const auto flagsForPart=body_flags(oid);
        slot.body={x,y,std::clamp(std::sqrt(float(w)*h)/18.f,.75f,2.8f),oid,
                   uint32_t(cycle)^(node*2654435761u),room};
        slot.body.flags=flagsForPart;
        // NDSP1.GSAGOF prepares a flip-adjusted bit address and DMA row offset.
        // Sample the actor's actual upper and lower sprite colours while its palette is live.
        const auto flags=word(node+0xb0),pal=word(node+0x110);
        uint32_t sag=word(node+0xd0)|(uint32_t(word(node+0xe0))<<16);
        const bool flipped=(flags&0x10)!=0;
        if(flipped)sag-=(w-1)*8;
        const int64_t first=(sag>=0x02000000u?sag-0x02000000u:sag)>>3;
        const int pitch=(int16_t(word(node+0xc0))+(flipped?-int(w):int(w))+3)&~3;
        const unsigned bank=(pal&0xf00)|((pal>>8)&0xc0);
        if(!gfx.empty() && pens.size()==4096){
            for(unsigned half=0;half<2;++half){
                std::array<unsigned,64> weight{};
                unsigned best=0;
                for(int j=0;j<5;++j)for(int i=0;i<7;++i){
                    const int64_t address=first+int64_t(pitch)*((int(half)*10+2*j+1)*h/20)+(2*i+1)*w/14;
                    if(address<0 || uint64_t(address)>=gfx.size())continue;
                    unsigned pen=gfx[size_t(address)]&63;
                    if(!pen)continue;
                    auto rgb=pens[bank|pen];
                    unsigned light=std::max({(rgb>>16)&255,(rgb>>8)&255,rgb&255});
                    weight[pen]+=light>50?4:1;
                    if(weight[pen]>weight[best])best=pen;
                }
                if(best)(half?slot.body.lower:slot.body.upper)=pens[bank|best];
            }
        }
    }
    if(event==gsp::ObjectEvent::Retire){
        const uint32_t image=word(node+0x130)|(uint32_t(word(node+0x140))<<16);
        if(slot.blasted || classify(image,oid)==EffectKind::Explosion)slot.body.flags|=BlastDeath;
        slot.body.blastDx=slot.blastDx;slot.body.blastDy=slot.blastDy;
        if(slot.body.oid && slot.body.room==room)retired_.push_back(slot.body);
        slot={};
    }
}
std::vector<EnemyRemains> EnemyRemainsTracker::take(uint32_t room){
    std::vector<EnemyRemains> result;
    result.swap(retired_);
    std::erase_if(result,[&](const EnemyRemains& body){return body.room!=room;});
    return result;
}
void PlayerCorpseTracker::observe(std::span<const uint16_t> ram,uint32_t room,const PlayerCorpseArt& art){
    if(ram.size()!=65536 || art.gfx.empty() || art.pens.size()!=4096)return;
    if(room!=room_){room_=room;stamped_.clear();}
    auto word=[&](uint32_t a){return ram[(a-0x01000000u)/16];};
    auto longword=[&](uint32_t a){return uint32_t(word(a))|(uint32_t(word(a+16))<<16);};
    constexpr uint32_t base=0x010003a0u,stride=0x1f0u;
    unsigned guard=0;
    for(uint32_t node=longword(0x01000040u);node && guard<420;node=longword(node),++guard){
        if(node<base || (node-base)%stride || (node-base)/stride>=420 || !(word(node+0xb0)&0x8000))return;
        if(longword(node+0x130)!=player_corpse_image)continue;
        const int w=word(node+0xf0),h=word(node+0x100);
        if(w<1 || h<1 || w>64 || h>64)continue;
        const int x=int16_t(word(node+0x70)),y=int16_t(word(node+0x90));
        // The frame stays up for several ticks at one spot: one body per fall.
        if(std::any_of(stamped_.begin(),stamped_.end(),[&](const auto& at){return at[0]==x && at[1]==y;}))continue;
        // Same addressing as the DMA (NDSP1.GSAGOF flip-adjusted bit address, 4-pixel rows).
        const auto flags=word(node+0xb0),pal=word(node+0x110);
        const bool flipped=(flags&0x10)!=0;
        uint32_t sag=longword(node+0xd0);
        if(flipped)sag-=uint32_t(w-1)*8;
        const int64_t first=(sag>=0x02000000u?sag-0x02000000u:sag)>>3;
        const int pitch=(int16_t(word(node+0xc0))+(flipped?-w:w)+3)&~3;
        const unsigned bank=(pal&0xf00)|((pal>>8)&0xc0);
        auto src=art.gfx;
        for(int p=0;p<2;++p)
            if(art.player_bank[size_t(p)]>=0 && bank==unsigned(art.player_bank[size_t(p)]) && !art.player_gfx[size_t(p)].empty()){
                src=art.player_gfx[size_t(p)];
            }
        PlayerCorpse corpse{x,y,w,h,room,std::vector<uint32_t>(size_t(w)*size_t(h))};
        bool any=false;
        for(int ty=0;ty<h;++ty)for(int tx=0;tx<w;++tx){
            const int64_t at=first+int64_t(pitch)*ty+(flipped?w-1-tx:tx);
            if(at<0 || uint64_t(at)>=src.size())continue;
            const unsigned pen=src[size_t(at)]&63;
            if(!pen)continue;
            // The dithered drop shadow belongs to the standing pose; a body on the floor has none.
            if(uint64_t(at)<art.shadow.size() && art.shadow[size_t(at)]==2)continue;
            corpse.pixels[size_t(ty)*size_t(w)+size_t(tx)]=0xff000000u|(art.pens[bank|pen]&0xffffffu);
            any=true;
        }
        stamped_.push_back({x,y});
        if(any)pending_.push_back(std::move(corpse));
    }
}
std::vector<PlayerCorpse> PlayerCorpseTracker::take(uint32_t room){
    std::vector<PlayerCorpse> result;result.swap(pending_);
    std::erase_if(result,[&](const PlayerCorpse& body){return body.room!=room;});
    return result;
}
std::vector<EnemyImpact> EnemyRemainsTracker::take_impacts(uint32_t room){
    std::vector<EnemyImpact> result;result.swap(impacts_);
    std::erase_if(result,[&](const auto& hit){return hit.room!=room;});return result;
}
EffectScene observe_effect_scene(std::span<const uint16_t> ram, uint64_t frame, int width, int height, bool observe_objects,
                                 bool override_camera, int camera_x, int camera_y) {
    EffectScene s; s.frame=frame; s.width=width; s.height=height;
    if (ram.size()!=65536 || width<32 || width>1024 || height<32 || height>512) return s;
    auto word=[&](uint32_t a) { return ram[(a-0x01000000u)/16]; };
    auto longword=[&](uint32_t a) { return uint32_t(word(a)) | uint32_t(word(a+16))<<16; };
    const auto gameState=word(0x010865a0u);
    s.roomIntro=gameState==0x18;
    // Game over (50h) keeps the live room and its actors on screen.
    if (!gsp::live_arena_state(gameState,longword(0x010dd4e0u))) return s;
    s.room=uint32_t(word(0x010eb610u))<<16 | word(0x010eb630u);
    s.camera_x=override_camera?camera_x:int16_t(word(0x01000280u));
    s.camera_y=override_camera?camera_y:int16_t(word(0x01000290u));
    s.in_arena=true;
    if(!observe_objects)return s;
    auto byte=[&](uint32_t a){return (word(a)>>(a&8))&255;};
    for(unsigned player=0;player<s.players.size();++player){
        const auto proc=longword(0x010de2b0+player*32);
        if((proc&15) || proc<0x01000000 || proc>0x010ffde0 ||
           word(proc+0x20)!=247+player || byte(proc+0x1d8)!=player+1)continue;
        // ROBO.KILL_PLYR sets the unaligned 16-bit DEAD field on the torso process.
        s.players[player].process=proc;
        s.players[player].dead=(byte(proc+0x208) | byte(proc+0x210))!=0;
    }
    auto& geo=s.geometry;
    // WAVES.DO_BND stores four signed 16.16 limits in the active torso process.
    for(unsigned owner=0;owner<2;owner++){
        auto proc=longword(0x010de2b0+owner*32);
        if((proc&15) || proc<0x01000000 || proc>0x010ffd00 || byte(proc+0x1d8)!=owner+1)continue;
        auto bound=[&](unsigned off){return float(int32_t(longword(proc+off)))/65536.f;};
        geo.left=bound(0x280)-s.camera_x;geo.right=bound(0x2a0)-s.camera_x;
        geo.top=bound(0x240)-s.camera_y;geo.bottom=bound(0x260)-s.camera_y;
        if(geo.right>geo.left+32 && geo.bottom>geo.top+32)break;
        geo={};
    }
    // L8 SHOTS.YESWALL and DRINF. Left, right and top gates each own one byte.
    geo.openGates=(byte(0x010ee9b8)!=0) | ((byte(0x010ee9c0)!=0)<<1) | ((byte(0x010ee9c8)!=0)<<2);
    float margin=byte(0x010f2da8)?45.f:0.f;
    geo.gateLeft=(width==547?237.f:165.f)-margin;geo.gateRight=geo.gateLeft+72+2*margin;
    auto origin=longword(0x010ee080); // WAVES.SET_WAVE / WAVEYX
    float ox=int16_t(origin)-s.camera_x,oy=int16_t(origin>>16)-s.camera_y;
    // The normal room envelope stays fixed through death, respawn and temporary
    // power-up movement limits. Keep deposits below the rear wall and above the front lip.
    const float left=width==547?33.f:29.f,right=width==547?513.f:372.f;
    // The front wall starts on row 245 of every room but one, whose floor runs out of the picture.
    geo.floor={ox+left,oy+46,right-left,s.room==0x20007?207.f:199.f};
    // NDSP1.BAKLST (OFIXED, after OBJLST/OFREE/ENDOFREE) links the live
    // ADDBLOCK room tiles. Recessed art is identified by its L8 image header,
    // so masks follow the tiles through room scrolls and mirrored copies.
    {
        struct RecessTile { uint32_t image; uint16_t w,h,x,y,rw,rh; };
        // Sub-rectangles in unflipped image coordinates, authored from the
        // 48-room widescreen audit.
        static constexpr RecessTile tiles[]={
            // Railed stair alcoves and the window bay (circuit 2). Circuit-1 stairwells
            // are walkways and keep their gore.
            {0xff00f880u,124,69,0,0,124,69},{0xff01d980u,96,43,0,0,95,43},{0xff01d9c0u,96,43,0,4,95,39},{0xff01de40u,12,85,0,0,12,81},
            {0xff01f5a0u,124,69,0,0,124,69},{0xff01ff60u,124,69,0,0,124,69},{0xff00f7c0u,132,8,8,0,124,8},
            {0xff01f4e0u,132,8,8,0,124,8},{0xff01ffa0u,132,8,9,0,123,8}};
        constexpr uint32_t base=0x010003a0u,stride=0x1f0u;
        std::array<bool,420> visited{};
        // High-priority bay tiles are inserted on OBJLST; ADDBLOCK still stores
        // their BAKBITS pointer in OPLINK, which separates them from sprites.
        for(const uint32_t head:{0x010000a0u,0x01000040u})
        for(uint32_t tile=longword(head);tile;tile=longword(tile)){
            if(tile<base || (tile-base)%stride || (tile-base)/stride>=visited.size() || visited[(tile-base)/stride])break;
            visited[(tile-base)/stride]=true;
            if(longword(tile+0x160)-0x010dadd0u>=10000u)continue;
            const uint32_t image=longword(tile+0x130);
            const unsigned w=word(tile+0xf0),h=word(tile+0x100),flags=word(tile+0xb0);
            for(const auto& r:tiles){
                if(r.image!=image || r.w!=w || r.h!=h)continue;
                // OFLAGS bits 4/5 are the DMA horizontal/vertical flips set by ADDBLOCK.
                const float rx=float(int16_t(word(tile+0x70))-s.camera_x)+float((flags&0x10)?w-r.x-r.rw:r.x);
                const float ry=float(int16_t(word(tile+0x90))-s.camera_y)+float((flags&0x20)?h-r.y-r.rh:r.y);
                if(rx<width && ry<height && rx+r.rw>0 && ry+r.rh>0 && geo.recesses.size()<32)
                    geo.recesses.push_back({rx,ry,float(r.rw),float(r.rh)});
            }
        }
    }
    // The rear door's leaves are OBJLST images (OFLAGS 0x0800), 25 lines tall,
    // anchored to the jambs; the animation swaps in narrower images as they retract.
    if(!margin){
        unsigned guard=0;
        for(uint32_t leaf=longword(0x01000040u);leaf && guard<420;leaf=longword(leaf),++guard){
            if(leaf<0x010003a0u || (leaf-0x010003a0u)%0x1f0u)break;
            if(!(word(leaf+0xb0)&0x0800))continue;
            const int w=word(leaf+0xf0),h=word(leaf+0x100);
            const float x=float(int16_t(word(leaf+0x70))-s.camera_x),y=float(int16_t(word(leaf+0x90))-s.camera_y);
            if(h<20 || h>30 || w<1 || w>40 || y<oy+8 || y>oy+22)continue;
            if(x>=geo.gateLeft-8 && x<=geo.gateLeft+4)geo.doorLeft=w;
            else if(x+w>=geo.gateRight-4 && x+w<=geo.gateRight+8)geo.doorRight=w;
        }
    }
    // The leaves move as a pair. Another flagged image at a jamb (something coming
    // through) can only read wider than the leaf, so the narrower reading is the door.
    if(geo.doorLeft>0 && geo.doorRight>0)geo.doorLeft=geo.doorRight=std::min(geo.doorLeft,geo.doorRight);
    else geo.doorLeft=geo.doorRight=std::max(geo.doorLeft,geo.doorRight);
    s.studio.mountX=ox+width*.5f-40;s.studio.mountY=oy+31;
    s.studio.aimX=ox+width*.5f;s.studio.aimY=oy+128;
    s.studio.boss=s.room==10 || s.room==0x10007 || s.room==0x20007 || s.room==0x20015;
    std::array<bool,420> seen{};
    auto node=longword(0x01000040u);
    float prizeX=0,prizeY=0;bool prize=false;
    float playerFeet[2]{-10000,-10000};
    struct Plate { float x,y,h; int bank; bool shortPlate; };
    std::vector<Plate> plates;   // the wall plates behind the players' lives and scores
    while(node) {
        constexpr uint32_t base=0x010003a0u, stride=0x1f0u;
        if(node<base || (node-base)%stride || (node-base)/stride>=seen.size()) return s;
        auto index=(node-base)/stride;
        if(seen[index] || !(word(node+0xb0)&0x8000)) return s;
        seen[index]=true;
        auto image=longword(node+0x130); auto kind=classify(image,word(node+0x150));
        auto weapon=word(node+0x150);
        const auto process=longword(node+0x160);
        const bool bulletProcess=process>=0x01086790 && (process-0x01086790)%0x5a0==0 &&
            (process-0x01086790)/0x5a0<240 && word(process+0x20)==286;
        // A thrown grenade has no type at first, and neither has any shot once it has met a wall or gone off: only its
        // picture tells it apart. Taken for a grenade, a bullet burst like a shell on the side walls.
        const bool grenade=!weapon && bulletProcess && longword(process+0xc0)==node &&
            gsp::pictures::grenade(image);
        if(grenade){kind=EffectKind::Projectile;weapon=0x4204;}
        if(!weapon && gsp::pictures::wall_flash(image))
            s.flashes.push_back({node,float(int16_t(word(node+0x70))-s.camera_x)+float(word(node+0xf0))*.5f,
                                 float(int16_t(word(node+0x90))-s.camera_y)+float(word(node+0x100))*.5f,gsp::pictures::side_wall_flash(image)});
        if(kind!=EffectKind::None) {
            // NDSP1 DCLIP subtracts packed WORLDTL; object coordinates are signed.
            float x=float(int16_t(word(node+0x70))-s.camera_x);
            float y=float(int16_t(word(node+0x90))-s.camera_y);
            const float ow=float(word(node+0xf0)),oh=float(word(node+0x100));
            // Retail explosion objects anchor at their top-left corner; centre on the
            // sprite so wall-edge blasts are never clipped out and fireballs align.
            if(kind==EffectKind::Explosion && ow>0 && ow<=160 && oh>0 && oh<=160){
                x+=ow*.5f;y+=oh*.5f;
            }
            const float minY=kind==EffectKind::Explosion?16.f:24.f;
            if(x>=0 && x<width && y>=minY && y<height-4) {
                EffectObject object{node,image,kind,x,y,float(int32_t(longword(node+0x20)))/65536.f,float(int32_t(longword(node+0x40)))/65536.f,weapon};
                if(grenade){
                    constexpr int dx[]={0,0,1,1,1,0,-1,-1,-1},dy[]={0,-1,-1,0,1,1,1,0,-1};
                    const unsigned dir=word(process+0x100);
                    if(dir<=8){object.vx=float(dx[dir]);object.vy=float(dy[dir]);}
                }
                object.w=ow;object.h=oh;
                s.objects.push_back(object);
            }
        }
        // DISP OSIZE supplies a 2D footprint. Proxy height is an artistic choice.
        unsigned type=(word(node+0x150)>>8)&0x3f;
        bool actor=type==1||type==3||type==4||type==6||type==8||type==9||type==10||
                   type==13||type==14||type==16||type==17||type==18||
                   type==21||type==24||type==25;
        float w=float(word(node+0xf0)),h=float(word(node+0x100));
        float x=float(int16_t(word(node+0x70))-s.camera_x),y=float(int16_t(word(node+0x90))-s.camera_y);
        if(actor && s.blockers.size()<64 && w>=2 && w<=96 && h>=2 && h<=96 && x>-96 && x<width && y>0 && y<height) {
            float top=std::clamp(h*.7f,3.f,32.f);
            s.blockers.push_back({{x+w*.2f,y+h-w*.25f,0},{x+w*.8f,y+h,top},0,false});
        }
        // ROBO.EQU OID class/type; material is presentation-only.
        auto oid=word(node+0x150);
        unsigned player=oid==0x4101?1:oid==0x4102?2:0;
        if(player && w>0 && h>0 && w<=160 && h<=160){
            auto& pose=s.players[player-1];
            if(pose.process && longword(node+0x160)==pose.process){
                pose.visible=true;pose.x=x+w*.5f;pose.y=y+h;pose.height=h*.55f;
            }
        }
        // ROBO.EQU TYPTEXT includes life digits, timers, score and message windows.
        // The two portrait/lives backplates are foreground arena art (OID 6).
        if(type==0x1a && w>0 && h>0 && x+w>0 && x<width && y+h>0 && y<height)
            geo.solids.push_back({x,y,w,h});
        // One plate in circuit 1; from circuit 2 on its top rows are a separate piece of wall.
        // While the rooms scroll by, a plate travels with the room it hangs in.
        const bool shortPlate=h==43 && (y==13 || s.roomIntro);
        bool lifePanel=oid==6 && w==52 && ((h==56 && (y==0 || s.roomIntro)) || shortPlate);
        if(type==12 && x>=0 && x<width && y>30 && y<height-12){prize=true;prizeX=x+w*.5f;prizeY=y+h*.5f;}
        if(oid==1){ // ROBO.SUBARW, the retail exit arrow
            s.studio.exit=true;s.studio.doorX=x+w*.5f;s.studio.doorY=y+h*.5f;
        }
        if(player==1 || (player==2 && playerFeet[0]<0)){s.studio.aimX=x+w*.5f;s.studio.aimY=y+h;}
        bool ui=(oid&0x1f00)==0x0700 || oid==1 || lifePanel;
        const bool tvMonitor=oid==0x070f || oid==0x0710; // TVMNTR map and announcer parts
        const bool overhead=oid==2 || oid==3; // SCROLL_WAVE changes SUBUP to SUBUP2 while moving it
        // SCORE.ASM assigns these subtypes to score, lives, join text and the panels' countdowns. SUBTIME (0x0707) is
        // not one of them: it is the big digit in the CONTINUE window (WAVES.ASM).
        const bool scoreText=oid==0x0702 || oid==0x0703 || oid==0x0704 ||
                             (oid>=0x070b && oid<=0x070e);
        const bool inScoreCorner=!tvMonitor && oid!=1 && y+h<=82 && (x<148 || x+w>width-148);
        const bool announced=!oid && y<60 && (gsp::pictures::prize(image) || gsp::pictures::prize_name(image));
        const auto hudPal=word(node+0x110);
        const int hudBank=(hudPal&0xf00)|((hudPal>>8)&0xc0);
        // Retail L8 SHAD / SHAD2 use pen 1 and share MUTT with the tank.
        // The image owner matters: the OID and palette alone include wreckage.
        // GSAGOF rounds OSIZEX up to a four-pixel DMA row (13 -> 16, 59 -> 60).
        if(oid==4 && ((image==0xfffe0120u && w==16 && h==71) ||
                      (image==0xfffe01a0u && w==60 && h==6)))
            s.tankShadows.push_back({int(x),int(y),int(w),int(h),uint16_t(hudBank|1)});
        if(lifePanel){
            plates.push_back({x,y,h,hudBank,shortPlate});
        }else if((scoreText || announced || overhead || (ui && (tvMonitor || y+h<=56 || oid==1))) &&
                 w>0 && h>0 && x<width && x+w>0 && y<height && y+h>0){
            s.hud.push_back({{x,y,w,h},hudBank,false,scoreText || inScoreCorner});
        }
        // Only physical objects occlude light. Neutral animation frames include
        // blood, muzzle sprites and explosions, whose bounds are not bodies.
        bool physical=actor || type==11 || type==12 || type==23 || type==26;
        if(physical && !ui && oid!=6 && w>0 && h>0 && w<=160 && h<=160 && x+w>0 && x<width && y+h>25 && y<height){
            unsigned pal=word(node+0x110);
            float bank=float((pal&0xf00)|((pal>>8)&0xc0));
            const unsigned material=body_flags(oid);
            // TYPICON (powerups, cash, keys, prizes) and TYPMINE lie on the floor:
            // 6 = flat polished icon, 7 = flat matte mine. Lighting decodes them
            // to a floor card instead of an upright billboard.
            const unsigned response=type==26 ? 4 : player ? 1 : type==12 ? 6 : type==23 ? 7 : type==13 ? 3 :
                                    type==21 ? 2 :
                                    (material&MachinePart) ? 2 : (material&BossPart) ? 5 : 1;
            s.casters.push_back({x,y,w,h,y+h,bank,float(player),float(response)});
            if(type==12)s.icons.push_back({node,x+w*.5f,y+h*.5f,std::max(w,h)*.5f});
            if(player)playerFeet[player-1]=std::max(playerFeet[player-1],y+h);
        }
        if (((oid&0xc000)==0x8000 || enemy_body(oid)) && w>=2 && w<=160 && h>=2 && h<=160)
            {
                const unsigned palette=word(node+0x110);
                s.targets.push_back({node,x,y,w,h,(body_flags(oid)&MachinePart)!=0,oid,int((palette&0xf00)|((palette>>8)&0xc0))});
                if (body_flags(oid)&BossPart) {
                    ++s.studio.bossParts;
                    s.studio.bossX += x+w*.5f;
                    s.studio.bossY += y+h*.5f;
                }
            }
        node=longword(node);
    }
    for(const auto& plate:plates){
        // A room hangs its two plates a fixed distance apart, so either one names its side
        // wherever the scroll has carried the room.
        const float reach=float(width-73);
        const auto partner=[&](float x){
            return std::any_of(plates.begin(),plates.end(),[&](const Plate& p){return p.y==plate.y && std::abs(p.x-x)<=8;});};
        const bool left=partner(plate.x+reach) || (!partner(plate.x-reach) && plate.x+26<width*.5f);
        // The 52x56 backplate is drawn over the room wall: its outer five
        // columns on the screen edge and six top rows are rim wall art that
        // must light like the neighbouring wall. Mark the inset and the score
        // bezel as room surfaces so they receive light and airborne effects.
        const float rim=plate.shortPlate?0.f:6.f,fall=plate.y-(plate.shortPlate?13.f:0.f);
        for(const HudRect& r:{HudRect{left?plate.x+5:plate.x,plate.y+rim,47,plate.h-rim},
                              HudRect{left?plate.x+25:plate.x-77,46+fall,106,33}})
            if(r.x<width && r.x+r.w>0 && r.y<height && r.y+r.h>0)s.hud.push_back({r,plate.bank,true,true});
    }
    if (s.studio.bossParts) {
        s.studio.bossX /= float(s.studio.bossParts);
        s.studio.bossY /= float(s.studio.bossParts);
    }
    if(s.studio.exit){s.studio.aimX=prize?prizeX:s.studio.doorX;s.studio.aimY=prize?prizeY:s.studio.doorY;}
    for(auto& caster:s.casters)if(caster.player)caster.foot=playerFeet[int(caster.player)-1];
    s.valid=true; return s;
}
size_t EnhanceEffects::voxel_count() const { return size_t(std::count_if(particles_.begin(),particles_.end(),[](const auto& p){return p.kind==Kind::Voxel;})); }
void EnhanceEffects::reset_weapon_fx() { packet_.weaponFx={}; }
void EnhanceEffects::reset() {
    bossSmokeDeath_=false;blastStart_={};blastSeen_={};blastStyle_={};blastNext_={};blastLeft_={};blastPuff_={};bossHits_={};bossHitNext_=0;fireGroups_={};fireNext_=0;blastLights_={};blastLightNext_=0;wrecks_={};wreckNext_=0;
    packet_.remains.clear();packet_.spawns.clear();packet_.particleCues.clear();packet_.reset=true;packet_.dt=0;
    packet_.boxes.clear();packet_.casters.clear();packet_.hud.clear();packet_.lamps={};packet_.cinema={};
    reset_weapon_fx();++packet_.serial;particles_.clear();contacts_.clear();
    gpu_error_.clear();previous_={};primed_=false;weaponFxObjectContinuity_=false;
    random_=0x51a7b10du;
}
// Ground fire burn time in seconds; resident_effects.hlsl computes the same
// value from the spawn seed (b.w = -seed) so CPU lights and GPU flames agree.
static float ground_fire_seconds(float seed,float energy){
    const float f=seed*7.31f-std::floor(seed*7.31f);
    return (2.3f+f*1.8f)*(.84f+.24f*std::max(energy,.3f))*.40f;
}
// Procedural fireball lifetime in seconds; matches resident_effects.hlsl (kind 4, b.w > 0).
static float blast_lifetime_seconds(unsigned style,float energy){
    const float base=style==1?1.08f:style==4?.78f:style==2?.86f:style==3?.82f:style==6?.94f:style==7?.82f:.94f;
    return base*(.85f+.22f*std::max(energy,.22f));
}
static unsigned element_blast_style(EffectElement e,uint8_t tier,float r){
    switch(e){
    case EffectElement::Fire: return tier>=3?(r<.5f?1u:5u):(r<.5f?1u:0u);
    case EffectElement::Cryo: return 7u;
    case EffectElement::Electric: return 2u;
    case EffectElement::Acid: return 6u;
    case EffectElement::Gold: return 3u;
    case EffectElement::Plasma: return 2u;
    case EffectElement::Heavy: return tier>=3?1u:0u;
    case EffectElement::Kinetic: return r<.5f?3u:0u;
    default: return 0u;
    }
}
static float element_ring_style(EffectElement e,uint8_t tier,unsigned blast_style){
    if(e==EffectElement::Acid || blast_style==6)return 4.f;
    if(e==EffectElement::Cryo || blast_style==7)return 5.f;
    if(e==EffectElement::Gold || (tier>=4 && (e==EffectElement::Fire || e==EffectElement::Heavy || e==EffectElement::Kinetic)))return 6.f;
    if(e==EffectElement::Electric || e==EffectElement::Plasma || blast_style==2)return 1.f;
    if(blast_style==1 || e==EffectElement::Heavy)return 3.f;
    return blast_style==0?2.f:0.f;
}
static unsigned element_muzzle_code(EffectElement e,bool shotgun){
    if(e==EffectElement::Acid)return 4u;
    if(e==EffectElement::Cryo)return 5u;
    if(e==EffectElement::Gold)return 3u;
    if(e==EffectElement::Electric)return 2u;
    if(e==EffectElement::Plasma)return 6u;
    if(shotgun)return 7u;
    return 0u;
}
static std::array<float,3> rgb_from_hex(uint32_t hex){
    return {float((hex>>16)&255u)/255.f, float((hex>>8)&255u)/255.f, float(hex&255u)/255.f};
}
float EnhanceEffects::random() { random_^=random_<<13; random_^=random_>>17; random_^=random_<<5; return float(random_&65535)/65535.f; }
bool EnhanceEffects::enabled(Kind k,const PcSettings& s) const {
    switch(k) { case Kind::Spark:return s.particles; case Kind::Blood:return s.blood;
    case Kind::Debris:return s.debris; case Kind::Smoke:return false; /* smoke plumes removed */ case Kind::Fire:return s.fire; case Kind::Voxel:return s.voxels; } return false;
}
void EnhanceEffects::emit(Kind kind,float x,float y,int count,bool inert) {
    if(kind==Kind::Blood) count *= 2;
    if(resident_) {if(packet_.spawns.size()<kEffectSpawnCapacity)packet_.spawns.push_back({x,y,float(kind),float(count),0,0,float(inert)});return;}
    if(kind==Kind::Voxel) count=std::min(count,64-int(std::count_if(particles_.begin(),particles_.end(),[](const auto& p){return p.kind==Kind::Voxel;})));
    for(int i=0;i<count && particles_.size()<Capacity;++i) {
        float a=random()*6.2831853f, speed=12+random()*48;
        Particle p{kind,x,y,2,std::cos(a)*speed,std::sin(a)*speed,25+random()*60,0,0,1,0};
        switch(kind) {
        case Kind::Spark:p.z=0;p.life=.12f+random()*.18f;p.size=.28f;p.color=0xffd78a;break;
        case Kind::Blood:p.life=4+random()*3;p.color=0xc01722;p.size=.3f+random()*.35f;break;
        case Kind::Voxel:p.life=4+random()*3;p.color=random()>.5f?0x8e1020:0xd33542;p.size=.28f+random()*.42f;break;
        case Kind::Debris:p.life=3+random()*3;p.color=random()>.5f?0xa30e20:0xe04751;p.size=.3f+random()*.45f;break;
        case Kind::Smoke:p.life=2.8f+random()*1.8f;p.color=0x77716b;p.size=3+random()*2;p.vx*=.28f;p.vy*=.28f;p.vz=7;break;
        case Kind::Fire:p.life=(1.3f+random()*1.3f)*.40f;p.color=0xff7620;p.size=.9f+random()*1.0f;p.vx*=.12f;p.vy*=.12f;p.vz=14;break;
        }
        if(inert)p.color=random()>.5f?0x6b655c:0x393b40;
        p.total=p.life;particles_.push_back(p);
    }
}
void EnhanceEffects::advance_weapon_fx(const EffectScene& scene,float dt,const PcSettings& settings) {
    auto& fx=packet_.weaponFx;
    auto& director=fx.director;
    const float elapsed=std::clamp(dt,0.f,.25f);
    director.camera_trauma=std::max(0.f,director.camera_trauma-elapsed*1.15f);
    director.zoom_punch=std::max(0.f,director.zoom_punch-elapsed*.12f);
    director.hit_flash=std::clamp(director.hit_flash*std::exp(-elapsed*11.f),0.f,1.f);
    director.vignette=std::clamp(director.vignette*std::exp(-elapsed*3.2f),0.f,1.f);
    director.chromatic_split=std::clamp(director.chromatic_split*std::exp(-elapsed*5.f),0.f,1.f);
    director.tier=director.camera_trauma>=.62f?ImpactTier::Large:
        director.camera_trauma>=.27f?ImpactTier::Medium:
        director.camera_trauma>0?ImpactTier::Small:ImpactTier::None;
    if(!settings.combat_feedback){
        reset_weapon_fx();
        return;
    }
    (void)scene;
}
void EnhanceEffects::queue_weapon_fx(WeaponFxKind kind,WeaponFamily family,
                                     float x,float y,float dx,float dy,float strength,uint32_t color) {
    auto& fx=packet_.weaponFx;
    const WeaponFxEvent event{x,y,dx,dy,std::clamp(strength,0.f,2.f),family,kind,color};
    if(fx.event_count<fx.events.size()){fx.events[fx.event_count++]=event;return;}
    if(kind==WeaponFxKind::Wake)return;
    for(unsigned i=0;i<fx.event_count;++i){
        if(fx.events[i].kind!=WeaponFxKind::Wake)continue;
        fx.events[i]=event;
        return;
    }
}
bool EnhanceEffects::has_weapon_fx(WeaponFxKind kind,WeaponFamily family,float x,float y) const {
    const auto& fx=packet_.weaponFx;
    for(size_t i=0;i<fx.event_count;++i){
        const auto& event=fx.events[i];
        if(event.kind==kind && event.family==family &&
           std::abs(event.x-x)<=2.f && std::abs(event.y-y)<=2.f)return true;
    }
    return false;
}
void EnhanceEffects::impact(ImpactTier tier, bool camera_motion, bool whole_picture) {
    auto& director=packet_.weaponFx.director;
    float trauma=.18f,zoom=.003f,flash=.16f,vignette=.10f,split=.08f;
    if(tier==ImpactTier::Medium){trauma=.45f;zoom=.007f;flash=.34f;vignette=.22f;split=.26f;}
    if(tier==ImpactTier::Large){trauma=.82f;zoom=.014f;flash=.72f;vignette=.44f;split=.62f;}
    // Every blast and kill comes through here. Only what also moves the camera (a player's death, a boss losing a part,
    // an Ultra pickup) and a boss's death may light the whole picture up; the rest stays where it happens.
    if(!camera_motion && !whole_picture){flash*=.45f;vignette*=.45f;split*=.45f;}
    if(camera_motion){
        director.camera_trauma=std::max(director.camera_trauma,trauma);
        director.zoom_punch=std::max(director.zoom_punch,zoom);
    }
    director.hit_flash=std::max(director.hit_flash,flash);
    director.vignette=std::max(director.vignette,vignette);
    director.chromatic_split=std::max(director.chromatic_split,split);
    director.tier=static_cast<uint8_t>(tier)>static_cast<uint8_t>(director.tier)?tier:director.tier;
}
void EnhanceEffects::advance(const EffectScene& scene,const PcSettings& settings,float audioPulse) {
    packet_.playerFeet=scene.playerFeet;
    packet_.remains=scene.remains;
    packet_.corpses=scene.corpses;
    packet_.in_arena=scene.in_arena || scene.valid;
    packet_.roomIntro=scene.roomIntro;packet_.room=scene.room;packet_.frame=scene.frame;
    packet_.camera_x=scene.camera_x;packet_.camera_y=scene.camera_y;
    // Room age is cinema timing, independent of the effect simulation: it must
    // keep counting when Enhancements is off (reset() runs every frame then).
    // It starts with the room (including its intro: the boss-intro cue fades
    // over the first 42 frames). A backward frame is a new power-on.
    if(!roomClock_ || scene.room!=roomClockRoom_ || scene.frame<roomClockFrame_){
        roomStart_=scene.frame;stepDistance_.fill(0);nextFoot_.fill(0);
    }
    roomClock_=true;roomClockRoom_=scene.room;roomClockFrame_=scene.frame;
    packet_.roomAge=scene.frame-roomStart_;packet_.studio=scene.studio;
    packet_.foreground=scene.targets;
    packet_.lightSources.clear();
    for(const auto& obj:scene.objects)
        if((obj.kind==EffectKind::Projectile || obj.kind==EffectKind::EnemyShot) &&
           obj.w>0 && obj.h>0 && obj.w<=64 && obj.h<=64)
            packet_.lightSources.push_back({obj.x,obj.y,obj.w,obj.h});
    packet_.tankShadows=scene.tankShadows;
    packet_.lamps=scene.lamps;packet_.hud=scene.hud;packet_.geometry=scene.geometry;
    packet_.cinema=roomCinema_.observe({
        scene.frame,scene.room,unsigned(std::min<std::uint64_t>(packet_.roomAge,1000000)),
        scene.studio.bossParts,scene.studio.bossX,scene.studio.bossY,
        scene.in_arena,scene.roomIntro,scene.studio.boss,
        std::any_of(scene.remains.begin(),scene.remains.end(),[](const auto& body){return (body.flags&BossPart)!=0;})
    },unsigned(std::max(settings.room_cinema,0)),audioPulse);
    const auto cinema=packet_.cinema;
    if((settings.hardware_rt || settings.persistent_gore || settings.fluid_smoke ||
        settings.weapon_impacts || settings.contact_shadows || settings.sprite_rim) && scene.valid)
        packet_.casters=scene.casters;
    else
        packet_.casters.clear();
    packet_.dxrLights.clear();
    const bool emitDynamicLights=settings.hardware_rt || (settings.enhance && resident_);
    auto addDynamicLight=[&](const RoomLamp& lamp){
        if(lamp.power<=.04f)return;
        if(packet_.dxrLights.size()<MaxGameplayLights){packet_.dxrLights.push_back(lamp);return;}
        const auto weakest=std::min_element(packet_.dxrLights.begin(),packet_.dxrLights.end(),
            [](const auto& a,const auto& b){return a.power*a.radius<b.power*b.radius;});
        if(weakest!=packet_.dxrLights.end() && lamp.power*lamp.radius>weakest->power*weakest->radius)*weakest=lamp;
    };
    auto blastLightColor=[](unsigned style,float t1,float t2)->std::array<float,3>{
        std::array<float,3> hot,mid,ember;
        switch(style){
        case 1: // thermobaric / fuel-air: deep furnace amber-orange
            hot={1.f,.78f,.36f}; mid={1.f,.35f,.05f}; ember={.88f,.12f,.01f}; break;
        case 2: // plasma: electric ice-white -> cyan -> ultraviolet
            hot={.74f,.94f,1.f}; mid={.16f,.72f,1.f}; ember={.42f,.14f,.96f}; break;
        case 3: // thermite: blinding white-gold -> molten gold -> hot copper
            hot={1.f,.96f,.78f}; mid={1.f,.62f,.16f}; ember={.95f,.28f,.05f}; break;
        case 4: // the hottest of them: white cooling through gold to a hard orange, as its filmed fire does
            hot={1.f,.97f,.88f}; mid={1.f,.60f,.18f}; ember={.94f,.22f,.03f}; break;
        case 5: // toroidal: hot amber-white -> fiery orange-red -> deep crimson
            hot={1.f,.82f,.46f}; mid={1.f,.38f,.07f}; ember={.90f,.14f,.03f}; break;
        case 6: // toxic acid: sizzling pale lime -> neon acid green -> deep emerald
            hot={.84f,1.f,.64f}; mid={.30f,.96f,.16f}; ember={.08f,.52f,.06f}; break;
        case 7: // arctic cryo: blinding snow-white -> glacier cyan -> deep arctic blue
            hot={.90f,.98f,1.f}; mid={.32f,.88f,1.f}; ember={.10f,.38f,.92f}; break;
        default: // high explosive: golden-white -> rich fire orange -> crimson ember
            hot={1.f,.90f,.62f}; mid={1.f,.44f,.08f}; ember={.92f,.16f,.02f}; break;
        }
        return {hot[0]+(mid[0]-hot[0])*t1+(ember[0]-mid[0])*t2,
                hot[1]+(mid[1]-hot[1])*t1+(ember[1]-mid[1])*t2,
                hot[2]+(mid[2]-hot[2])*t1+(ember[2]-mid[2])*t2};
    };
    if(emitDynamicLights){
        // Boss-room hostile shots carry encounter-colored spill. This is a room
        // treatment, not a claim that every hostile shot belongs to the boss.
        const bool bossRoom=scene.room==10 || scene.room==0x10007 ||
            scene.room==0x20007 || scene.room==0x20015;
        const auto tint=boss_attack_tint(scene.room);
        const float clock=float(scene.frame%4096);
        for(const auto& obj:scene.objects){
            const bool blast=obj.kind==EffectKind::Explosion;
            // Projectiles never emit light; only blasts do.
            if(!blast)continue;
            // With the procedural fire on, the fireball's own tracked light (below) replaces this one.
            if(settings.fire && resident_)continue;
            // Smooth, frame-deterministic breathing; no accumulated light energy
            // or render-rate-dependent flashes on stationary laser objects.
            const float flick=.88f+.12f*std::sin(clock*.42f+float(obj.slot%31));
            // Explosion light follows the fireball: a short yellow-white flash
            // cooling through orange to ember red, dimming as it ages.
            auto& blastStart=blastStart_;auto& blastSeen=blastSeen_;
            float age=0;
            if(blast){
                const std::size_t k=blast_key(obj.slot);
                if(blastSeen[k]==0 || scene.frame<blastSeen[k] || scene.frame-blastSeen[k]>2)
                    blastStart[k]=scene.frame;
                blastSeen[k]=scene.frame;
                age=float(std::min<std::uint64_t>(scene.frame-blastStart[k],60));
            }
            const float t1=std::min(age/8.f,1.f),t2=std::clamp((age-8.f)/22.f,0.f,1.f);
            const unsigned style=blastStyle_[blast_key(obj.slot)];
            const auto fire=blastLightColor(style,t1,t2);
            const auto color=bossRoom&&!blast?tint:fire;
            const float decay=1.f-.62f*std::min(age/36.f,1.f);
            addDynamicLight({obj.x,obj.y,blast?28.f:14.f,blast?115.f:56.f,
                color[0],color[1],color[2],(blast?.406f*decay:.24f)*flick});
        }
        // Procedural fireballs: a controlled detonation flash, the rolling fireball cooling
        // through its style's physical temperature ramp, rising as it billows so cast
        // shadows dynamically sweep across the arena floor, walls and actors.
        for(const auto& b:blastLights_){
            if(b.frames<=0 || b.room!=scene.room || scene.frame<b.start)continue;
            const float f=float(scene.frame-b.start);
            if(f>=b.frames)continue;
            const float a=f/b.frames,t1=std::min(f/5.f,1.f),t2=std::clamp((a-.14f)/.52f,0.f,1.f);
            const auto c=blastLightColor(b.style,t1,t2);
            const float growRate=b.style==4?12.f:b.style==2?9.f:b.style==1?3.5f:7.f;
            const float grow=1.f-std::exp(-a*growRate);
            const float baseRadius=((b.style==1 || b.style==4)?106.f:92.f)*kBlastSize;
            const float radius=baseRadius*(.58f+.42f*grow)*(.68f+.32f*(1.f-a));
            const float height=24.f+18.f*a;
            const float flick=.88f+.07f*std::sin(clock*.85f+b.x*.3f)+.05f*std::sin(clock*1.93f+b.y*.4f);
            const float flash=f<4.f?(1.f-f/4.f)*(1.f-f/4.f):0.f;
            const float power=(.68f*std::pow(1.f-a,1.75f)+flash*.46f)*.70f*std::clamp(b.energy,.45f,1.35f)*flick;
            RoomLamp lamp{b.x-float(scene.camera_x),b.y-float(scene.camera_y),height,radius,c[0],c[1],c[2],power};
            lamp.blast=true;addDynamicLight(lamp);
        }
        // Burning ground fires light the floor, walls and nearby actors with a subtle
        // flickering firelight and flame sway so cast shadows dance without washing out the room.
        for(const auto& g:fireGroups_){
            if(g.frames<=0 || g.room!=scene.room || scene.frame<g.start)continue;
            const float age=float(scene.frame-g.start)/g.frames;
            if(age>=1.f)continue;
            const float quench=std::clamp((age-.5f)/.43f,0.f,1.f);
            const float out=std::clamp((age-.76f)/.19f,0.f,1.f);   // matches groundFire's smoothstep(.76,.95)
            const float burn=std::min(age*45.f,1.f)*(1.f-quench*.72f)*(1.f-out*out*(3.f-2.f*out));
            const float flick=.78f+.12f*std::sin(clock*.37f+g.x)+.10f*std::sin(clock*1.13f+g.y)+
                              .06f*std::sin(clock*2.41f+g.x*.5f-g.y*.3f);
            const float swayX=1.6f*std::sin(clock*.63f+g.y*.2f);
            const float swayY=1.0f*std::cos(clock*.79f+g.x*.2f);
            const float height=13.f+4.5f*flick;
            const bool ionised=g.style==2;
            const bool acid=g.style==6;
            const bool cryo=g.style==7;
            const float r=acid?.30f:cryo?.34f:ionised?.20f:1.f;
            const float gr=acid?.96f:cryo?.88f:ionised?.74f:std::clamp(.40f+.18f*(1.f-quench)*flick,.22f,.68f);
            const float bl=acid?.16f:cryo?1.f:ionised?1.f:.07f;
            RoomLamp lamp{g.x-float(scene.camera_x)+swayX,g.y-float(scene.camera_y)+swayY,
                          height,84.f*(.88f+.12f*flick),r,gr,bl,.38f*burn*flick};
            lamp.fire=true;addDynamicLight(lamp);
        }
        // Custom true-colored lights (variant floor hazards, companion flashes, etc.).
        for(const auto& cl:scene.custom_lights)
            addDynamicLight({cl.x,cl.y,cl.z,cl.radius,cl.r,cl.g,cl.b,cl.power});
        // Turrets and their beams emit no dynamic light so turret chassis stay clearly visible.
        // Pickup collection flash light (tier-scaled colored accent at the player).
        for(const auto& pb:scene.pickup_bursts){
            if(!pb.emit_light)continue;
            const auto col=pb.color?rgb_from_hex(pb.color):std::array<float,3>{1.f,.88f,.42f};
            const float rad=pb.tier>=4?76.f:pb.tier==3?62.f:pb.tier==2?50.f:38.f;
            const float pwr=pb.tier>=4?.34f:pb.tier==3?.25f:pb.tier==2?.18f:.12f;
            addDynamicLight({pb.x,pb.y,22.f,rad,col[0],col[1],col[2],pwr});
        }
        // Smouldering wrecks glow softly with flickering ember light while they burn down.
        for(const auto& w:wrecks_){
            if(w.frames<=0 || w.room!=scene.room || scene.frame<w.start)continue;
            const float age=float(scene.frame-w.start)/w.frames;
            if(age>=.7f)continue;
            const float flick=.74f+.16f*std::sin(clock*.41f+w.x)+.10f*std::sin(clock*1.7f+w.y);
            addDynamicLight({w.x-float(scene.camera_x),w.y-float(scene.camera_y)-3.f,10.f,48.f,
                             1.f,.32f,.06f,.18f*(1.f-age/.7f)*flick});
        }
        {
            // Keep overlapping gameplay blasts/effects tasteful without blowing out the arena.
            float power=0;
            for(const auto& lamp:packet_.dxrLights)if(lamp.cosOuter<=-1.f)power+=lamp.power;
            const float cap=bossRoom?2.2f:2.8f;
            const float exposure=std::min(1.f,cap/std::max(power,.001f));
            for(auto& lamp:packet_.dxrLights)if(lamp.cosOuter<=-1.f)lamp.power*=exposure;
        }
    }
    packet_.spawns.clear();packet_.particleCues.clear();packet_.dt=0;packet_.reset=false;++packet_.serial;
    packet_.weaponFx.event_count=0;
    packet_.boxes=scene.blockers;
    if(!settings.enhance || !scene.valid || scene.roomIntro) {
        reset();
        packet_.cinema=cinema;
        if((settings.hardware_rt || settings.contact_shadows || settings.sprite_rim) && scene.valid)
            packet_.casters=scene.casters;
        packet_.hud=scene.hud;
        if(settings.enhance && scene.in_arena)packet_.remains=scene.remains;
        return;
    }
    std::array<EffectSpawn,2> deaths{};
    unsigned deathCount=0;
    if(primed_ && scene.room==previous_.room && scene.frame>previous_.frame &&
       scene.frame-previous_.frame<=8 && (settings.blood || settings.persistent_gore)){
        for(unsigned player=0;player<scene.players.size();++player){
            const auto& now=scene.players[player];const auto& old=previous_.players[player];
            if(!now.process || now.process!=old.process || old.dead || !now.dead)continue;
            // Prefer the last living torso. The death animation can already have removed it.
            if(!old.visible && !now.visible)continue;
            const auto& pose=old.visible?old:now;
            float x=pose.x+(old.visible?previous_.camera_x-scene.camera_x:0);
            float y=pose.y+(old.visible?previous_.camera_y-scene.camera_y:0);
            deaths[deathCount++]={x,y,float(ArenaEffect::PlayerBurst),256,pose.height,float(player)};
        }
    }
    auto emitDeaths=[&]{
        if(deathCount && settings.combat_feedback)impact(ImpactTier::Large,true);
        if(resident_ && settings.destruction)for(const auto& hit:scene.impacts){
            if(!(hit.flags&BrokenJoint) || packet_.spawns.size()>=kEffectSpawnCapacity-6)continue;
            const bool eye=hit.oid==0x9904 || hit.oid==0x9905;
            packet_.spawns.push_back({hit.x-scene.camera_x,hit.y-scene.camera_y,
                float(ArenaEffect::MachineWound),1,hit.dx,hit.dy,float(eye),float(hit.paletteBank)});
        }
        if(settings.explosive_debris && resident_)std::erase_if(packet_.remains,[&](const EnemyRemains& body){
            const float x=body.x-scene.camera_x,y=body.y-scene.camera_y;
            if(!(body.flags&BlastDeath) || packet_.spawns.size()>=kEffectSpawnCapacity-2 ||
               x<0 || x>=scene.width || y<24 || y>=scene.height)return false;
            const float distance=std::hypot(body.blastDx,body.blastDy);
            const float force=.40f+.60f/(1.f+distance/52.f);
            const float inv=distance>2.f?1.f/distance:0.f;
            const bool metal=body.flags&MachinePart;
            packet_.spawns.push_back({x,y,float(ArenaEffect::EnemyBlast),
                std::round((metal?24.f:44.f)*force*std::clamp(body.scale,.85f,1.6f)),
                body.blastDx*inv,body.blastDy*inv,float(metal),force});
            if(metal)return true; // the moving pieces own their deposits as they land
            return false; // organic blast deaths also keep their (blast-sized) floor stamp
        });
        for(unsigned i=0;i<deathCount;++i){
            const auto& burst=deaths[i];
            if(resident_)packet_.spawns.push_back(burst);
            else if(settings.blood)emit(Kind::Blood,burst.x,burst.y-burst.radius,128);
        }
    };
    const bool same_room_step=primed_ && scene.frame>=previous_.frame && scene.frame-previous_.frame<=8 &&
        scene.room==previous_.room && scene.width==previous_.width && scene.height==previous_.height;
    const int camDx=previous_.camera_x-scene.camera_x, camDy=previous_.camera_y-scene.camera_y;
    // Retail SHAKER jitters WORLDTLX/Y by a few pixels during explosions, smart bombs,
    // grenades and bosses. Keep live explosions and particles intact across small shakes
    // instead of resetting the GPU pool and dropping new blasts.
    const bool camera_shake=same_room_step && (camDx!=0 || camDy!=0) &&
        std::abs(camDx)<=24 && std::abs(camDy)<=24;
    if(!same_room_step || (!camera_shake && (camDx!=0 || camDy!=0))) {
        const bool continuous_room=same_room_step && scene.frame>previous_.frame;
        const float elapsed=continuous_room?float(scene.frame-previous_.frame)*.01827925f:0;
        WeaponFxPacket retainedFx{};
        if(continuous_room)retainedFx=packet_.weaponFx;
        reset();packet_.cinema=cinema;packet_.hud=scene.hud;packet_.lamps=scene.lamps;
        if(continuous_room)packet_.weaponFx=retainedFx;
        if(settings.hardware_rt || settings.persistent_gore || settings.fluid_smoke ||
           settings.weapon_impacts || settings.contact_shadows || settings.sprite_rim)
            packet_.casters=scene.casters;
        previous_=scene;
        // Retain scene identity, not emitter continuity: an explosion already
        // visible when scrolling stops must still seed its cosmetic burst.
        previous_.objects.clear();packet_.remains=scene.remains;primed_=true;
        advance_weapon_fx(scene,elapsed,settings);emitDeaths();
        ParticleCues(packet_,settings,resident_).pickups(scene);
        return;
    }
    if(camera_shake){
        for(auto& o:previous_.objects){o.x+=float(camDx);o.y+=float(camDy);}
        for(auto& t:previous_.targets){t.x+=float(camDx);t.y+=float(camDy);}
        for(auto& c:previous_.casters){c.x+=float(camDx);c.y+=float(camDy);c.foot+=float(camDy);}
        for(auto& p:previous_.players){p.x+=float(camDx);p.y+=float(camDy);}
    }
    // Repaints and pauses never advance cosmetic time; disabled categories vanish immediately.
    std::erase_if(particles_,[&](const Particle& p){return !enabled(p.kind,settings);});
    if(scene.frame==previous_.frame) return;
    emitDeaths();
    const float dt=float(scene.frame-previous_.frame)*.01827925f; // 506*289 / 8 MHz
    packet_.dt=dt;
    advance_weapon_fx(scene,dt,settings);
    ParticleCues fine(packet_,settings,resident_);
    fine.environment(scene,previous_);
    for(auto& p:particles_) {
        p.life-=dt; p.x+=p.vx*dt;p.y+=p.vy*dt;p.z+=p.vz*dt;
        if(p.kind==Kind::Smoke) {p.size+=dt*1.5f;p.vx*=std::exp(-dt*2);p.vy*=std::exp(-dt*2);}
        else if(p.kind==Kind::Fire) {p.size+=dt*.4f;p.vx+=std::sin(p.life*17+p.y)*dt*5;}
        else {p.vz-=180*dt; if(p.z<0) {p.z=0;p.vz=-p.vz*.28f;p.vx*=.6f;p.vy*=.6f;
            if(p.kind==Kind::Blood || std::abs(p.vz)<3) {p.vz=0;p.vx=0;p.vy=0;}}}
        if(p.x<4 || p.x>scene.width-5) {p.x=std::clamp(p.x,4.f,float(scene.width-5));p.vx*=-.45f;}
        if(p.y<25 || p.y>scene.height-5) {p.y=std::clamp(p.y,25.f,float(scene.height-5));p.vy*=-.45f;}
    }
    std::erase_if(particles_,[](const Particle& p){return p.life<=0;});
    auto spawn_arena = [&](ArenaEffect kind,float x,float y,float dx=0,float dy=0) {
        if(resident_ && packet_.spawns.size()<kEffectSpawnCapacity)
            packet_.spawns.push_back({x,y,float(kind),1,dx,dy});
    };
    auto command=[&](unsigned kind,float x,float y,float count,float dx,float dy,float variant,float size){
        if(resident_ && packet_.spawns.size()<kEffectSpawnCapacity)packet_.spawns.push_back({x,y,float(kind),count,dx,dy,variant,size});
    };
    // Explosion/shot smoke plumes removed (user request 2026-11-29).
    auto smokePuff=[](float,float,float,float,float,unsigned){};   // enemy-shot trail call sites stay no-ops
    // Unified explosion spawner: handles primary blasts, secondary pops and explosive
    // projectile impacts with consistent fireball sizing, lighting, sparks and embers.
    // Half the burning pieces, embers and floor fires a blast used to leave (user, 2026-12-26). The odd one falls by chance.
    auto fewer=[&](float n){return std::floor(n*kBlastEmbers+random());};
    auto spawnBlast=[&](float x,float y,unsigned style,unsigned variant,float energy,float sparkMul,float emberMul,bool isProjectile,bool isSecondary){
        if(settings.fire && resident_){
            command(4,x,y,1,float(style),energy,float(variant),1.f+random());
            const float life=blast_lifetime_seconds(style,energy);
            blastLights_[blastLightNext_++%blastLights_.size()]={x+float(scene.camera_x),y+float(scene.camera_y),scene.frame,life*60.f,energy,uint8_t(style),scene.room};
            if(emitDynamicLights){
                const auto c=blastLightColor(style,0.f,0.f);
                const float r=(isProjectile?104.f:isSecondary?96.f:(style==1 || style==4)?160.f:142.f)*.70f*kBlastSize;
                const float pwr=(isProjectile?1.05f:isSecondary?.95f:1.45f)*.70f*std::clamp(energy,.45f,1.40f);
                addDynamicLight({x,y,24.f,r,c[0],c[1],c[2],pwr});
            }
        }
        if(settings.particles && resident_){
            const float thrown=energy*kBlastSize;   // how far the pieces fly; their number follows the energy
            if(isProjectile){
                // Crisp projectile detonation: bright spark burst, burning fragments,
                // fine bouncing flecks and buoyant embers (no floor fires or igniter coals).
                command(0,x,y,std::round(16.f*energy+7.f+random()*6.f),float(style),thrown,0,1);
                if(random()<.60f*kBlastEmbers)command(0,x,y,1,float(style),thrown,2,1);
                command(0,x,y,std::round(10.f+random()*10.f),float(style),thrown,8,1);
                if(const float n=fewer((4.f+random()*3.f)*.40f);n>0)command(0,x,y-2,n,float(style),.78f*kBlastSize,1,1);
            }else if(isSecondary){
                command(0,x,y,14,float(style),thrown,0,1);
                if(random()<.22f*kBlastEmbers)command(0,x,y,1,float(style),thrown,2,1);
                command(0,x,y,std::round(6.f+random()*8.f),float(style),thrown*(.85f+.55f*random()),8,1);
                if(const float n=fewer((2.5f+random()*2.f)*.40f);n>0)command(0,x,y-2,n,float(style),.75f*kBlastSize,1,1);
                if(random()<.068f*kBlastEmbers)command(0,x,y,1,float(style),(.95f+random()*.35f)*kBlastSize,7,settings.fire?1.5f:1.f);
            }else{
                // White-hot ballistic sparks, arcing burning fragments, glowing igniter coals and fine flecks.
                command(0,x,y,std::round(((style==1?24.f:style==3?42.f:32.f)*energy+random()*10.f)*1.35f*sparkMul),float(style),thrown,0,1);
                const float frags=fewer((3.5f+energy*2.4f+random()*2.2f)*.25f*emberMul);
                if(frags>0)command(0,x,y,frags,float(style),thrown,2,1);
                const float roll=random();
                const float embers=fewer((roll*roll*5.5f*energy*emberMul+1.f+(random()<.65f?1.f:0.f)+(variant==2||variant==4?1.f:0.f))*.20f);
                if(embers>0)command(0,x,y,embers,float(style),thrown*(.82f+.38f*random()),7,settings.fire?1.5f:1.f);
                command(0,x,y,std::round((18.f+random()*random()*36.f*energy)*sparkMul),float(style),thrown*(.75f+.55f*random()),8,1);
                const float floatEmbers=fewer((7.f+random()*6.f)*.40f*emberMul);
                if(floatEmbers>0)command(0,x,y-2,floatEmbers,float(style),thrown*(.82f+.30f*random()),1,1);
            }
        }
    };
    // Every shot that hits a boss leaves a retail explosion object: Mutoid Man turns the bullet into one (EXP_BULL),
    // the cobras (COBEXP) and Scarface (BULEXP) make one where it was. Under rapid fire those must stay small or
    // nobody sees the boss. The blasts that take a boss apart come from their own places and keep their size.
    if(scene.studio.boss)for(const auto& hit:scene.impacts)
        if((hit.flags&BossPart) && !(hit.flags&BrokenJoint))bossHits_[bossHitNext_++%bossHits_.size()]={hit.x,hit.y,scene.frame,scene.room};
    auto bossPuff=[&](const EffectObject& o){
        if(!scene.studio.boss || o.kind!=EffectKind::Explosion)return false;
        if(gsp::pictures::shot_puff(o.image))return true;
        constexpr float reach=20;
        const float wx=o.x+float(scene.camera_x),wy=o.y+float(scene.camera_y);
        for(const auto& h:bossHits_)
            if(h.frame && h.room==scene.room && scene.frame>=h.frame && scene.frame-h.frame<=3 &&
               std::abs(h.x-wx)<reach && std::abs(h.y-wy)<reach)return true;
        // With run-ahead the picture is ahead of the confirmed hits: a shot that was just there and is gone will do.
        // Slots are used again at once, so a new shot in the same slot is told by its place.
        return std::any_of(previous_.objects.begin(),previous_.objects.end(),[&](const EffectObject& p){
            return p.kind==EffectKind::Projectile && std::abs(p.x+p.vx-o.x)<reach && std::abs(p.y+p.vy-o.y)<reach &&
                std::none_of(scene.objects.begin(),scene.objects.end(),[&](const EffectObject& n){return n.slot==p.slot && n.kind==p.kind &&
                        std::abs(n.x-p.x-p.vx)<8 && std::abs(n.y-p.y-p.vy)<8;});});
    };
    // Explosive player shells (grenade 0x4204, rocket 0x4206) burst where they hit: a
    // compact procedural fireball with sparks and embers. Deduplicated per contact point
    // and against retail Explosion objects at the same spot on the same frame.
    // Projectile hits leave no floor fires or fire-starting coals (user, 2026-12-05).
    std::array<std::array<float,2>,8> shellBlasts{};unsigned shellBlastCount=0;
    auto shellBlast=[&](float x,float y,float power,EffectElement elem=EffectElement::Default,uint8_t tier=0,bool isCompanion=false){
        if(!resident_)return;
        for(unsigned i=0;i<shellBlastCount;++i)
            if(std::abs(shellBlasts[i][0]-x)<18 && std::abs(shellBlasts[i][1]-y)<18)return;
        for(const auto& o:scene.objects)
            if(o.kind==EffectKind::Explosion && std::abs(o.x-x)<18 && std::abs(o.y-y)<18 && !bossPuff(o))return;
        if(shellBlastCount>=shellBlasts.size())return;
        shellBlasts[shellBlastCount++]={x,y};
        static constexpr unsigned warm[3]={0,3,5};
        const unsigned style=elem!=EffectElement::Default
            ? element_blast_style(elem,tier,random())
            : warm[std::min(2u,unsigned(random()*3.f))];
        const float tierMul=isCompanion?.56f:(tier>=4?1.24f:tier==3?1.12f:1.f);
        const float energy=power*tierMul*(.62f+random()*.16f);
        spawnBlast(x,y,style,0u,energy,1.f,1.f,true,false);
        if(!isCompanion && tier>=3 && settings.shockwaves)
            spawn_arena(ArenaEffect::Shockwave,x,y,energy*.52f*.70f*kBlastSize,element_ring_style(elem,tier,style));
    };
    auto aimArg=[](float vx,float vy){
        float turn=std::atan2(vy,vx)/6.2831853f;
        if(turn<0.f)turn+=1.f;
        return 2.f+turn;
    };
    if(cinema.death && !bossSmokeDeath_ && settings.combat_feedback)impact(ImpactTier::Large,false,true);
    bossSmokeDeath_=cinema.death;
    for(const auto& hit:scene.impacts){
        if(hit.flags&BrokenJoint){
            if(settings.combat_feedback)impact(ImpactTier::Large,true);
            continue;
        }
        const float x=hit.x-scene.camera_x,y=hit.y-scene.camera_y;
        const bool metal=hit.flags&MachinePart,boss=hit.flags&BossPart;
        const bool heavyWpn=hit.weapon==0x4204||hit.weapon==0x4206,energyWpn=hit.weapon==0x4205,spreadWpn=hit.weapon==0x4203;
        WeaponFamily family{};
        if(settings.combat_feedback && settings.weapon_signatures && projectile_weapon_family(hit.weapon,family) &&
           !has_weapon_fx(WeaponFxKind::Impact,family,x,y))
            queue_weapon_fx(WeaponFxKind::Impact,family,x,y,hit.dx,hit.dy,
                            (metal?1.15f:1.f)*(hit.companion?.55f:(hit.variant_tier>=3?1.18f:1.f)),hit.color);
        if(settings.combat_feedback && (!hit.companion || boss))
            impact(heavyWpn||hit.variant_tier>=4?ImpactTier::Medium:ImpactTier::Small);
        // A boss takes hundreds of hits: each one is no larger than on anybody else, and rockets burst smaller.
        const bool chunk=!boss || random()<.25f;
        if(heavyWpn)shellBlast(x,y,boss?.65f:1.f,hit.element,hit.variant_tier,hit.companion);
        if((hit.variant || hit.companion) && resident_ && settings.particles &&
           (hit.element==EffectElement::Cryo || hit.element==EffectElement::Acid ||
            hit.element==EffectElement::Electric || hit.element==EffectElement::Fire || hit.element==EffectElement::Gold)){
            const float eStyle=float(element_blast_style(hit.element,hit.variant_tier,random()));
            const float back=std::hypot(hit.dx,hit.dy)>.05f?aimArg(-hit.dx,-hit.dy):1.f;
            command(0,x,y,hit.companion?2:(hit.variant_tier>=3?7:4),eStyle,hit.companion?.30f:.42f,0,back);
            if(!hit.companion && (hit.element==EffectElement::Gold || hit.element==EffectElement::Cryo))
                command(0,x,y,1,eStyle,.48f,5,1);
            if(!hit.companion && hit.element==EffectElement::Electric && settings.weapon_impacts)
                command(15,x,y,1,hit.dx,hit.dy,1,1);
        }
        if(metal){
            if(settings.particles){
                emit(Kind::Spark,x,y,7);
                if(resident_){
                    const float style=hit.element!=EffectElement::Default
                        ? float(element_blast_style(hit.element,hit.variant_tier,random()))
                        : (energyWpn?2.f:spreadWpn?3.f:0.f);
                    const float back=std::hypot(hit.dx,hit.dy)>.05f?aimArg(-hit.dx,-hit.dy):1.f;
                    command(0,x,y,heavyWpn?9:5,style,.38f,0,back);
                    command(0,x,y,4,style,.32f,8,back);
                    if(settings.weapon_impacts)command(0,x,y,1,style,.36f,5,1);
                }
            }
            if(settings.destruction && chunk)command(13,x,y,2,hit.dx,hit.dy,1,0);
            if(settings.blood)command(1,x,y,16,hit.dx,hit.dy,1,0); // oil/grease spray
        }else{
            if(settings.blood)command(1,x,y,heavyWpn?34:spreadWpn?26:22,hit.dx,hit.dy,0,0);
            if(settings.persistent_gore)command(11,x,y,1,hit.dx,hit.dy,0,heavyWpn?3:2.5f);
            if(settings.destruction && resident_ && chunk && (heavyWpn || spreadWpn || boss))
                command(13,x,y,heavyWpn?2:1,hit.dx,hit.dy,0,0);
        }
    }
    for(const auto& body:scene.remains){
        float x=body.x-scene.camera_x,y=body.y-scene.camera_y;
        if(x<0 || x>=scene.width || y<24 || y>=scene.height)continue;
        bool metal=body.flags&MachinePart,boss=body.flags&BossPart,blast=body.flags&BlastDeath;
        if(metal && resident_){
            // Material death burst: hot sparks, a few burning shards and a puff of
            // dark smoke; the wreck then smoulders where it fell.
            if(settings.particles){
                command(0,x,y-4,std::round((boss?30.f:14.f)+random()*6.f),0,boss?.8f:.55f,0,1);
                if(boss || random()<.40f)command(0,x,y-4,1,0,.45f,2,1);
            }
            if(settings.smoke || settings.fluid_smoke)command(0,x,y-5,boss?4:2,0,.7f,3,1);
            if(settings.fire || settings.smoke){
                wrecks_[wreckNext_++%wrecks_.size()]={body.x,body.y,scene.frame,(blast?240.f:168.f)*(.8f+.4f*random()),scene.room};
            }
        }else if(resident_ && settings.blood && !blast){
            // Flesh: a short wet spray puffing up from the body.
            command(1,x,y-6,boss?28:14,0,-2.f,0,0);
        }
        if(blast && settings.particles && resident_){
            // Whatever a blast kills joins the blast: flecks spit off the body, a
            // burning chunk or two arcs out on a flame tail. No fire-starting coals
            // (user, 2026-12-05). Every roll differs per body.
            const float heat=(boss?1.1f:.6f)+random()*.5f;
            command(0,x,y-4,std::round(3.f+random()*random()*(boss?22.f:12.f)),0,heat,8,1);
            if(random()<(metal?.15f:.10f))command(0,x,y-5,1.f,0,heat,2,1);
        }
        if(blast && settings.explosive_debris && resident_){
            // Organic blast deaths add a controlled spray along the blast push.
            if(!metal && settings.blood){
                const float len=std::hypot(body.blastDx,body.blastDy),k=len>2.f?6.f/len:0.f;
                command(1,x,y-4,boss?56:36,body.blastDx*k,body.blastDy*k,0,0);
            }
            continue;
        }
        if(!metal && resident_ && settings.explosive_debris && settings.persistent_gore && packet_.spawns.size()<kEffectSpawnCapacity-6){
            // Organic kills burst along the killing shot with a restrained exit-wound spray.
            float dx=0,dy=0,best=28.f*28.f;
            for(const auto& hit:scene.impacts){
                const float hx=hit.x-scene.camera_x-x,hy=hit.y-scene.camera_y-y,d2=hx*hx+hy*hy,len=std::hypot(hit.dx,hit.dy);
                if(d2<best && len>.01f){best=d2;dx=hit.dx/len;dy=hit.dy/len;}
            }
            const float scale=std::clamp(body.scale,.85f,1.6f);
            packet_.spawns.push_back({x,y-3,float(ArenaEffect::EnemyBlast),std::round((boss?36.f:18.f)*scale),dx,dy,0,.62f});
            if(settings.blood)command(1,x,y-4,boss?52:32,dx*6.5f,dy*6.5f,0,0);
            command(11,x,y,1,dx,dy,0,boss?5:3);
        }
        if(metal){
            if(settings.particles)emit(Kind::Spark,x,y-4,boss?64:blast?40:18);
            if(settings.blood)command(1,x,y-4,boss?64:blast?32:12,0,0,1,0);
        }else if(settings.blood)emit(Kind::Blood,x,y-4,boss?96:blast?36:12);
        if(settings.destruction)command(13,x,y-4,boss?22:blast?12:4,0,0,metal?1:0,0);
    }
    if(settings.persistent_gore){
        // Sample each moving contact along its path, even on skipped host frames.
        auto trace=[&](unsigned lane,float x,float y,float dx,float dy){
            const float distance=std::hypot(dx,dy);
            if(distance<.1f || distance>20)return;
            const bool tread=lane>=2;
            const float spacing=tread?3.f:5.f;
            auto& travel=stepDistance_[lane];
            for(float t=spacing-travel;t<=distance;t+=spacing){
                float side=tread?0.f:((++nextFoot_[lane]&1)?1.5f:-1.5f);
                command(11,x+((t-distance)*dx-side*dy)/distance,
                        y+((t-distance)*dy+side*dx)/distance,1,
                        dx/distance,dy/distance,2,float(lane+1));
            }
            travel=std::fmod(travel+distance,spacing);
        };
        for(unsigned player=1;player<=2;player++){
            auto foot=[&](const EffectScene& sc)->const ShadowCaster*{
                for(auto& c:sc.casters)if(c.player==player && c.y+c.h==c.foot)return &c;
                return nullptr;
            };
            auto now=foot(scene),old=foot(previous_);if(!now||!old)continue;
            float x=now->x+now->w*.5f;
            trace(player-1,x,now->foot,x-(old->x+old->w*.5f),now->foot-old->foot);
        }
        for(const auto& tank:scene.targets){
            if(tank.oid!=0x9801 && tank.oid!=0x9802)continue;
            const auto prior=std::find_if(previous_.targets.begin(),previous_.targets.end(),
                [&](const auto& old){return old.slot==tank.slot && old.oid==tank.oid;});
            if(prior==previous_.targets.end())continue;
            float x=tank.x+tank.w*.5f,y=tank.y+tank.h-1;
            trace(2+tank.oid-0x9801,x,y,x-(prior->x+prior->w*.5f),y-(prior->y+prior->h-1));
        }
    }
    for(const auto& flash:scene.visible_muzzles){
        // Player brass leaves the gun on the displayed firing cel, a few pixels
        // behind the scanned tip. One casing per volley, like the flash.
        if(settings.brass && flash.weapon>=0x4201 && flash.weapon<=0x4206)
            command(unsigned(ArenaEffect::Brass),float(flash.x)-flash.dx*3.f,float(flash.y)-flash.dy*3.f,1,
                    flash.dx,flash.dy,float(flash.weapon-0x4201u),0);
        if(!settings.muzzle_flash)continue;
        if(emitDynamicLights){
            // Brief directional muzzle flash light: projects a forward cone along
            // the firing direction (~25% dimmer than the previous omni flash) so it
            // lights crowds and walls ahead without washing behind the player.
            const bool energy=flash.weapon==0x4205;
            const bool heavy=flash.weapon==0x4204 || flash.weapon==0x4206;
            const float mr=energy?.24f:1.f;
            const float mg=energy?.86f:heavy?.54f:.74f;
            const float mb=energy?1.f:heavy?.14f:.28f;
            const float dir2d=std::hypot(flash.dx,flash.dy);
            if(dir2d>1e-4f){
                const float fx=flash.dx/dir2d, fy=flash.dy/dir2d, fz=-.22f;
                const float inv=1.f/std::sqrt(fx*fx+fy*fy+fz*fz);
                addDynamicLight({float(flash.x)+fx*3.f,float(flash.y)+fy*3.f,
                    16.f,112.f,mr,mg,mb,1.16f,fx*inv,fy*inv,fz*inv,.54f,.88f});
            }else{
                addDynamicLight({float(flash.x),float(flash.y),
                    16.f,108.f,mr,mg,mb,1.16f});
            }
        }
        if(resident_ && packet_.spawns.size()<kEffectSpawnCapacity){
            const float wispCount=(flash.weapon==0x4204 || flash.weapon==0x4206)?4.f:3.f;
            packet_.spawns.push_back({float(flash.x),float(flash.y),float(ArenaEffect::Muzzle),wispCount,flash.dx,flash.dy,1,
                                      flash.weapon>=0x4201 && flash.weapon<=0x4206 ? float(flash.weapon-0x4200u) : 0.f});
        }
        WeaponFamily family{};
        if(settings.combat_feedback && settings.weapon_signatures && projectile_weapon_family(flash.weapon,family))
            queue_weapon_fx(WeaponFxKind::Muzzle,family,float(flash.x),float(flash.y),flash.dx,flash.dy,1);
    }
    size_t emitters=0;
    unsigned smokeTrails=0;
    for(const auto& obj:scene.objects) {
        if(++emitters>96 && obj.kind!=EffectKind::Projectile && obj.kind!=EffectKind::Explosion) continue;
        const auto prior=std::find_if(previous_.objects.begin(),previous_.objects.end(),[&](const auto& old){
            return old.slot==obj.slot && old.kind==obj.kind && old.weapon==obj.weapon && std::abs(old.x-obj.x)<32 && std::abs(old.y-obj.y)<32;});
        bool newly_visible=prior==previous_.objects.end();
        bool launched=newly_visible || (prior->vx==0 && prior->vy==0 && (obj.vx!=0 || obj.vy!=0));
        if(obj.kind==EffectKind::Explosion){
            auto& puff=blastPuff_[blast_key(obj.slot)];
            if(newly_visible)puff=bossPuff(obj);
            if(puff){
                if(!newly_visible)continue;
                blastLeft_[blast_key(obj.slot)]=0;
                // The hit itself (above) already throws sparks and oil or blood. The puffs that cover Mutoid Man's
                // arm before it comes off have no hit: now and then one of them is a small flame.
                const unsigned style=random()<.5f?0u:3u;
                if(settings.particles && !resident_)emit(Kind::Spark,obj.x,obj.y,3);
                if(settings.particles)command(0,obj.x,obj.y,3,float(style),.34f,8,1);
                if(settings.fire){
                    command(0,obj.x,obj.y,1,float(style),.42f,5,1);
                    if(random()<.2f)command(0,obj.x,obj.y,1,float(style),.40f,4,1);
                }
                continue;
            }
        }
        fine.object(obj,newly_visible?nullptr:&*prior,launched);
        // Variant floor hazards (VariantChild::Patch=2 napalm/acid/frost pools, VariantChild::Trail=3 afterburner):
        // ignite real procedural groundFire + flickering true-colored floor light + rising elemental sparks!
        if(resident_ && (obj.child_kind==2 || obj.child_kind==3)){
            const unsigned pStyle=obj.element==EffectElement::Acid?6u:
                                  obj.element==EffectElement::Cryo?7u:
                                  obj.element==EffectElement::Electric?2u:1u;
            const float energy=obj.companion?.44f:(obj.child_kind==2?.78f:.52f);
            if((newly_visible || ((scene.frame+obj.slot)%270u)==0u) && settings.fire){
                const float seed=1.f+random();
                command(4,obj.x,obj.y+2.f,1,float(pStyle),energy,0.f,-seed);
                const float dur=ground_fire_seconds(seed,energy);
                fireGroups_[fireNext_++%fireGroups_.size()]={obj.x+float(scene.camera_x),obj.y+2.f+float(scene.camera_y),scene.frame,dur*60.f,uint8_t(pStyle),scene.room};
            }
            if(settings.particles && ((scene.frame+obj.slot)%15u)==0u){
                command(0,obj.x+(random()-.5f)*6.f,obj.y,1,float(pStyle),.45f,1,1);
                if(obj.element==EffectElement::Acid || obj.element==EffectElement::Cryo)
                    command(0,obj.x+(random()-.5f)*5.f,obj.y-1.f,1,float(pStyle),.36f,5,1);
            }
            continue;
        }
        // Brass ejects from the gun for every shot, including the standard 0x4201
        // whose retail sprite owns the rest of its flight. Start a few pixels behind
        // the measured firing tip (the ejection port), not at the bullet sprite.
        if(newly_visible && settings.brass && !obj.raster_muzzle &&
           (obj.kind==EffectKind::Projectile || obj.kind==EffectKind::EnemyShot)) {
            const unsigned casing=obj.kind==EffectKind::EnemyShot ? (obj.weapon==0x8500 ? 6u : 7u) :
                obj.shotgun ? 3u :
                (obj.weapon>=0x4201 && obj.weapon<=0x4206 ? obj.weapon-0x4201u : 0u);
            const float speed=std::hypot(obj.vx,obj.vy);
            float ex=obj.barrel?obj.muzzle_x:obj.x-obj.vx, ey=obj.barrel?obj.muzzle_y:obj.y-obj.vy;
            if(speed>.1f){ex-=obj.vx/speed*3.f;ey-=obj.vy/speed*3.f;}
            command(unsigned(ArenaEffect::Brass),ex,ey,1,obj.vx,obj.vy,float(casing),0);
        }
        // Rocket exhaust and grenade fuse: each shot trails its own motor or fuse.
        if(resident_ && obj.kind==EffectKind::Projectile && !newly_visible && (obj.weapon==0x4206 || obj.weapon==0x4204)){
            const float speed=std::hypot(obj.vx,obj.vy);
            if(speed>.1f){
                const float ux=obj.vx/speed,uy=obj.vy/speed,nx=obj.x-ux*5.f,ny=obj.y-uy*5.f;
                float back=std::atan2(-uy,-ux);if(back<0)back+=6.2831853f;
                const float aim=2.f+back/6.2831853f;   // kind-0 puff aimed back along the flight
                const float rStyle=obj.element!=EffectElement::Default?float(element_blast_style(obj.element,obj.variant_tier,random())):0.f;
                if(obj.weapon==0x4206){
                    if(settings.fire && (scene.frame%5u)==0u)command(0,nx,ny,1,rStyle,.46f,4,aim);
                    if((settings.smoke || settings.fluid_smoke) && (scene.frame&1))command(0,nx-ux*3.f,ny-uy*3.f,1,rStyle,.45f,3,aim);
                    if(settings.particles && (scene.frame&1))command(0,nx,ny,1,rStyle,.38f,0,1);
                }else if(settings.particles && (scene.frame%10u)==0u)command(0,nx,ny,1,rStyle,.34f,1,1);
            }
        }
        // Cobra flame stream and wall-man fireballs burn as procedural fire over the retail art.
        if(resident_ && obj.kind==EffectKind::Flame && settings.fire){
            // Flames emitted near non-score HUD (banners/TV monitor) stay clear of it;
            // score panels allow flames and effects to rise across them.
            const bool nearHud=std::any_of(scene.hud.begin(),scene.hud.end(),[&](const HudPart& h){
                return !h.scorePanel && obj.x>h.x-8 && obj.x<h.x+h.w+8 && obj.y>h.y-14 && obj.y<h.y+h.h+8;});
            if(nearHud)continue;
            if(obj.companion){
                if(((scene.frame+obj.slot)%10u)==0u)command(0,obj.x+(random()-.5f)*std::min(obj.w,8.f),obj.y+(random()-.5f)*std::min(obj.h,6.f),1,0,.42f,4,1);
                continue;
            }
            if(((scene.frame+obj.slot)%10u)==0u)command(0,obj.x+(random()-.5f)*std::min(obj.w,16.f),obj.y+(random()-.5f)*std::min(obj.h,12.f),1,0,.75f,4,1);
            if(settings.particles && random()<.044f)command(0,obj.x,obj.y,1,0,.4f,1,1);
            if((settings.smoke || settings.fluid_smoke) && random()<.12f)command(0,obj.x,obj.y-4,1,0,.5f,3,1);
            continue;
        }
        if(resident_ && obj.kind==EffectKind::Shrapnel){
            // Each fragment trails sparks and a thin smoke line.
            if(settings.particles && !newly_visible && (scene.frame&1))command(0,obj.x,obj.y,1,3,.4f,0,1);
            if((settings.smoke || settings.fluid_smoke) && !newly_visible && random()<.35f)command(0,obj.x,obj.y,1,0,.4f,3,1);
            continue;
        }
        if(obj.kind==EffectKind::Projectile && obj.weapon!=0x4206){
            const float speed=std::hypot(obj.vx,obj.vy);
            if(!obj.raster_muzzle && launched && settings.muzzle_flash && speed>.1f){
                const unsigned mCode=obj.variant?element_muzzle_code(obj.element,obj.shotgun):0u;
                const float mx=obj.barrel?obj.muzzle_x:obj.x-obj.vx, my=obj.barrel?obj.muzzle_y:obj.y-obj.vy;
                const float wispCount=(obj.shotgun || obj.weapon==0x4204)?4.f:3.f;
                command(unsigned(ArenaEffect::Muzzle),mx,my,wispCount,obj.vx/speed,obj.vy/speed,0,
                        float((obj.weapon-0x4200u)+mCode*8u));
                // Pump-action shotguns kick a hot forward blast cone of sparks on trigger pull!
                if(obj.shotgun && resident_ && settings.particles){
                    const float sStyle=obj.element!=EffectElement::Default?float(element_blast_style(obj.element,obj.variant_tier,random())):0.f;
                    command(0,mx,my,obj.variant_tier>=3?6:4,sStyle,obj.variant_tier>=3?.52f:.38f,0,aimArg(obj.vx,obj.vy));
                    if(settings.combat_feedback)impact(obj.variant_tier>=4?ImpactTier::Medium:ImpactTier::Small);
                }
            }
            if(obj.weapon==0x4201 && !obj.variant)continue; // plain retail gun keeps exact baseline flight
        }
        if(!newly_visible && scene.studio.boss && obj.kind==EffectKind::EnemyShot &&
           scene.frame/10!=previous_.frame/10 && smokeTrails<2){
            const float speed=std::hypot(obj.vx,obj.vy);
            if(speed>.1f){
                smokePuff(obj.x-obj.vx,obj.y-obj.vy,-obj.vx/speed*.2f,-obj.vy/speed*.2f,.35f,1);
                ++smokeTrails;
            }
        }
        WeaponFamily family{};
        if(settings.combat_feedback && settings.weapon_signatures &&
           obj.kind==EffectKind::Projectile && projectile_weapon_family(obj.weapon,family)){
            const float speed=std::hypot(obj.vx,obj.vy);
            if(!obj.raster_muzzle && weaponFxObjectContinuity_ && launched && speed>.1f){
                const float x=obj.barrel?obj.muzzle_x:obj.x-obj.vx;
                const float y=obj.barrel?obj.muzzle_y:obj.y-obj.vy;
                queue_weapon_fx(WeaponFxKind::Muzzle,family,x,y,obj.vx/speed,obj.vy/speed,
                                obj.shotgun?1.45f:obj.variant_tier>=3?1.25f:1.f,obj.color);
            }
            if(!newly_visible && speed>.1f){
                const float oldSpeed=std::hypot(prior->vx,prior->vy);
                bool bounced=false;
                if(oldSpeed>.1f){
                    const float dot=(obj.vx*prior->vx+obj.vy*prior->vy)/(speed*oldSpeed);
                    if(dot<-.35f){
                        bounced=true;
                        queue_weapon_fx(WeaponFxKind::Ricochet,family,obj.x,obj.y,obj.vx/speed,obj.vy/speed,
                                        obj.variant?1.25f:1.f,obj.color);
                        if(obj.variant && resident_ && settings.particles){
                            const float rStyle=obj.element!=EffectElement::Default?float(element_blast_style(obj.element,obj.variant_tier,random())):2.f;
                            command(0,obj.x,obj.y,5,rStyle,.44f,0,aimArg(obj.vx,obj.vy));
                            command(0,obj.x,obj.y,1,rStyle,.42f,5,1);
                        }
                        if(settings.combat_feedback)impact(ImpactTier::Small);
                    }
                }
                // Variant projectiles leave a crisp custom-tinted flight wake & elemental flight flecks!
                if(!bounced && obj.variant && ((scene.frame+obj.slot)&1u)==0u){
                    queue_weapon_fx(WeaponFxKind::Wake,family,obj.x,obj.y,obj.vx/speed,obj.vy/speed,
                                    obj.variant_tier>=4?1.35f:obj.variant_tier==3?1.15f:.92f,obj.color);
                }
            }
        }
        // Subtle elemental flight sparks on special variant/turret shots (Fire/Cryo/Electric/Acid/Gold/Tier 3-4).
        if(resident_ && obj.kind==EffectKind::Projectile && obj.variant && !newly_visible && settings.particles &&
           ((scene.frame+obj.slot)%3u)==0u &&
           (obj.variant_tier>=3 || obj.element==EffectElement::Fire || obj.element==EffectElement::Cryo ||
            obj.element==EffectElement::Electric || obj.element==EffectElement::Acid || obj.element==EffectElement::Gold)){
            const float fStyle=obj.element!=EffectElement::Default?float(element_blast_style(obj.element,obj.variant_tier,random())):3.f;
            command(0,obj.x,obj.y,1,fStyle,.34f,obj.element==EffectElement::Gold||obj.element==EffectElement::Cryo?5.f:8.f,1.f);
        }
        if(launched && (settings.muzzle_flash || settings.weapon_impacts || settings.fluid_smoke) && (obj.kind==EffectKind::EnemyShot ||
           (obj.kind==EffectKind::Projectile && obj.weapon!=0x4204 && obj.weapon!=0x4206))){
            float dx=obj.vx,dy=obj.vy;
            float x=obj.barrel ? obj.muzzle_x : obj.x-dx, y=obj.barrel ? obj.muzzle_y : obj.y-dy;
            // The orb creates a stationary one-pixel HLINE/VLINE and grows it
            // outward. Find its emitter to distinguish left/right or up/down.
            if(dx==0 && dy==0 && obj.weapon==0x8500 &&
               (obj.image==0xfffb55a0u || obj.image==0xfffb5620u)){
                float nearest=32*32;
                for(const auto& t:scene.targets){
                    if((t.oid&0x1f00)!=0x0400)continue;
                    float ox=x-(t.x+t.w*.5f),oy=y-(t.y+t.h*.5f);
                    float dist=ox*ox+oy*oy;
                    if(dist>=nearest)continue;
                    nearest=dist;
                    dx=obj.image==0xfffb55a0u?ox:0;
                    dy=obj.image==0xfffb5620u?oy:0;
                }
            }
            float speed=std::hypot(dx,dy);
            if(speed>.1f){
                if(settings.muzzle_flash && obj.kind==EffectKind::EnemyShot)command(unsigned(ArenaEffect::Muzzle),x,y,2,dx/speed,dy/speed,0,0);
                if(settings.fluid_smoke){
                    if(scene.studio.boss && obj.kind==EffectKind::EnemyShot)
                        smokePuff(x,y,dx/speed,dy/speed,.55f,2);
                    else{
                        // muzzle smoke cores removed
                    }
                }
                bool energy=obj.kind==EffectKind::EnemyShot || obj.weapon==0x4205;
                if(settings.weapon_impacts || settings.fluid_smoke)command(15,x,y,1,dx/speed,dy/speed,energy?1.f:0.f,0);
            }
        }
        if(newly_visible && (obj.kind==EffectKind::FleshBreak || obj.kind==EffectKind::MetalBreak)){
            // A neutral fragment image alone cannot assign flesh to a boss component.
            // Typed contact/retirement above owns all additional boss tissue.
            if(scene.studio.boss && obj.kind==EffectKind::FleshBreak)continue;
            bool metal=obj.kind==EffectKind::MetalBreak;
            if(settings.fluid_smoke && !settings.destruction)command(15,obj.x,obj.y,1,obj.vx,obj.vy,4,0);
            if(settings.destruction && scene.studio.boss && settings.shockwaves)spawn_arena(ArenaEffect::Shockwave,obj.x,obj.y);
            if(settings.destruction)command(13,obj.x,obj.y,metal?6:8,obj.vx,obj.vy,metal?1:0,0);
            if(settings.persistent_gore)command(11,obj.x,obj.y,1,obj.vx,obj.vy,metal?1:0,metal?5:9);
        }
        // Player bullets already have their retail sprite, including at analog bearings.
        if(obj.kind==EffectKind::Projectile) {
            if(newly_visible && settings.particles) emit(Kind::Spark,obj.x,obj.y,1);
        } else if(obj.kind==EffectKind::Blood && !scene.studio.boss) {
            if(newly_visible && settings.persistent_gore)command(11,obj.x,obj.y,1,obj.vx,obj.vy,0,4);
            if(newly_visible && settings.blood) emit(Kind::Blood,obj.x,obj.y,24);
            if(newly_visible && settings.debris) emit(Kind::Debris,obj.x,obj.y,5);
        } else if(obj.kind==EffectKind::Explosion) {
            const bool cmpBlast=obj.companion;
            if(newly_visible && settings.combat_feedback && !cmpBlast)impact(ImpactTier::Large);
            // The pressure ring and scorch belong to Weapon impacts.
            if(newly_visible && settings.weapon_impacts && !cmpBlast)command(15,obj.x,obj.y,1,0,0,2,0);
            // Every blast rolls its own style and yield, so successive explosions differ:
            // 0 high explosive, 1 thermobaric, 2 plasma, 3 thermite, 4 annihilation, 5 toroidal.
            if(newly_visible){
                // Mostly warm fireballs on retail blasts; variant/turret/companion blasts match their exact element & tier!
                static constexpr unsigned warm[4]={0,1,3,5};
                const unsigned style=((obj.variant || cmpBlast) && obj.element!=EffectElement::Default)
                    ? element_blast_style(obj.element,obj.variant_tier,random())
                    : (random()<.1f?(random()<.5f?2u:4u):warm[std::min(3u,unsigned(random()*4.f))]);
                const float tierScale=obj.variant_tier>=4?1.24f:obj.variant_tier==3?1.12f:obj.variant_tier==1?.95f:1.f;
                const float energy=cmpBlast
                    ? (.42f+random()*.12f)
                    : ((scene.studio.boss?1.24f:1.08f)*tierScale*(.88f+random()*.32f));
                const float sparkMul=cmpBlast?.55f:((.78f+random()*.95f)*(obj.variant_tier>=3?1.20f:1.f));
                const float emberMul=cmpBlast?.50f:(.72f+random()*.95f);
                blastStyle_[blast_key(obj.slot)]=uint8_t(style);
                // Shape variant 0..4: classic, mushroom, ground burst, chain cluster, fuel-air.
                const unsigned variant=cmpBlast?0u:((obj.variant_tier>=4 && random()<.5f)?4u:std::min(4u,unsigned(random()*5.f)));
                spawnBlast(obj.x,obj.y,style,variant,energy,sparkMul,emberMul,cmpBlast,false);
                if(!cmpBlast && resident_ && settings.particles && (obj.element==EffectElement::Gold || obj.variant_tier>=4)){
                    command(0,obj.x,obj.y-2.f,obj.variant_tier>=4?5:3,float(style),.9f,5,1);
                }
                // Ground fires (b.w<0): 0-1 burning floor patches near the blast (skipped for companion blasts).
                if(!cmpBlast && settings.fire && resident_){
                    const unsigned patches=random()<(variant==4?1.f:.66f)*kBlastEmbers?1u:0u;
                    float longest=0;
                    for(unsigned i=0;i<patches;++i){
                        const float a=(float(i)/float(patches)+random()*.32f)*6.2831853f;
                        const float reach=(5.5f+random()*(variant==2?12.5f:10.f))*kBlastSize;
                        const float seed=1.f+random();
                        longest=std::max(longest,ground_fire_seconds(seed,energy));
                        command(4,obj.x+std::cos(a)*reach,obj.y+4.f+std::sin(a)*reach*.58f,1,float(style),energy,float(variant)+8.f,-seed);   // +8: sized with the blast
                    }
                    if(patches>0)fireGroups_[fireNext_++%fireGroups_.size()]={obj.x+float(scene.camera_x),obj.y+4.f+float(scene.camera_y),scene.frame,longest*60.f,uint8_t(style),scene.room};
                }
                // Chained secondary detonations boil outward from the primary fireball (skipped for companion blasts).
                blastNext_[blast_key(obj.slot)]=scene.frame+2+unsigned(random()*4.f);
                blastLeft_[blast_key(obj.slot)]=cmpBlast?0u:uint8_t((scene.studio.boss?3:2)+unsigned(random()*2.f)+(variant==3||obj.variant_tier>=4?1:0));
                // Pressure front: radius follows yield; element/style picks ion, acid, frost, gold, dust or condensation ring.
                const float ring=(obj.variant && obj.element!=EffectElement::Default)
                    ? element_ring_style(obj.element,obj.variant_tier,style)
                    : (style==2?1.f:style==1?3.f:style==0||style==4?2.f:0.f);
                if(!cmpBlast && settings.shockwaves)spawn_arena(ArenaEffect::Shockwave,obj.x,obj.y,
                    energy*(style==1?1.10f:style==4?1.18f:style==3?.72f:.92f)*.70f*kBlastSize,ring);
            }
            else if(auto& left=blastLeft_[blast_key(obj.slot)];left && settings.fire && resident_ && scene.frame>=blastNext_[blast_key(obj.slot)]){
                // Off-centre rolling secondary fireball with its own sparks & embers.
                --left;blastNext_[blast_key(obj.slot)]=scene.frame+3+unsigned(random()*4.f);
                const float a=random()*6.2831853f,reach=(6.3f+random()*8.4f)*kBlastSize;
                const float sx=obj.x+std::cos(a)*reach,sy=obj.y+std::sin(a)*reach*.72f;
                const unsigned uStyle=blastStyle_[blast_key(obj.slot)];
                const float energy=(scene.studio.boss?.68f:.58f)+random()*.16f;
                spawnBlast(sx,sy,uStyle,0u,energy,1.f,1.f,false,true);
            }
            if(newly_visible && settings.voxels) emit(Kind::Voxel,obj.x,obj.y,cmpBlast?3:8,true);
            if(newly_visible && settings.debris) emit(Kind::Debris,obj.x,obj.y,cmpBlast?2:6,true);
            if(newly_visible && settings.particles) emit(Kind::Spark,obj.x,obj.y,cmpBlast?5:12);
            // Stable per-object patterns share the existing Fire/Smoke controls.
            // Cosmetic origins only: never replace the retail explosion/damage.
            const unsigned variant=((obj.slot>>4)^unsigned(obj.x*17)^unsigned(obj.y*31))&3u;
            // Legacy flame puffs only on the CPU fallback; the GPU blast renderer owns the fire.
            if(settings.fire && !resident_) {
                switch(variant) {
                case 0: // ragged three-lobe fireball
                    emit(Kind::Fire,obj.x-3,obj.y+1,1);emit(Kind::Fire,obj.x+3,obj.y,1);emit(Kind::Fire,obj.x,obj.y-3,1);break;
                case 1: // rising narrow plume
                    emit(Kind::Fire,obj.x-1,obj.y,1);emit(Kind::Fire,obj.x+1,obj.y-4,1);emit(Kind::Fire,obj.x,obj.y-8,1);break;
                case 2: // lateral blast fan
                    emit(Kind::Fire,obj.x-7,obj.y+1,1);emit(Kind::Fire,obj.x,obj.y-2,1);emit(Kind::Fire,obj.x+7,obj.y+1,1);break;
                default: // staggered diagonal burst
                    emit(Kind::Fire,obj.x-5,obj.y-5,1);emit(Kind::Fire,obj.x,obj.y,1);emit(Kind::Fire,obj.x+5,obj.y+4,1);break;
                }
            }
            // Explosion smoke replaced by fire embers/sparks (user request 2026-11-29):
            // slow buoyant flecks that twinkle and cool (resident shader kind 0, b.z=1).
            if(newly_visible && (settings.fire || settings.smoke)) {
                if(resident_)command(0,obj.x,obj.y-2,std::max(1.f,fewer(cmpBlast?1.2f+random()*.8f:(float(8+(variant&3u)*2)+random()*6.f)*.56f)),float(blastStyle_[blast_key(obj.slot)]),(cmpBlast?.65f:1.0f)*kBlastSize,1,1);
                else emit(Kind::Spark,obj.x,obj.y-2,cmpBlast?1:3);
            }

        }
    }
    // Swept sprite-contact cosmetics, not arcade damage/death evidence. A segment
    // entering a target emits once; continuing overlap does not become a trail.
    std::vector<uint64_t> contacts;
    for(const auto& old:previous_.objects) if(old.kind==EffectKind::Projectile) {
        auto now=std::find_if(scene.objects.begin(),scene.objects.end(),[&](const auto& o){return o.slot==old.slot&&o.kind==old.kind;});
        float dx=now==scene.objects.end()?0:now->x-old.x,dy=now==scene.objects.end()?0:now->y-old.y;
        if(std::abs(dx)>32||std::abs(dy)>32)continue;
        bool hit=false;
        for(const auto& target:previous_.targets) {
            RayBox bounds{{target.x-2,target.y-2,-1},{target.x+target.w+2,target.y+target.h+2,1}};
            auto inside=[&](float x,float y){return x>=bounds.lo.x&&x<=bounds.hi.x&&y>=bounds.lo.y&&y<=bounds.hi.y;};
            RayHit contact;
            bool entered=!inside(old.x,old.y)&&intersect_box(bounds,{old.x,old.y,0},{dx,dy,0},0,1,contact);
            const uint64_t key=(uint64_t(old.slot)<<32)|target.slot;
            if(now!=scene.objects.end() && inside(now->x,now->y))contacts.push_back(key);
            if(!entered && !(now==scene.objects.end()&&inside(old.x,old.y)))continue;
            if(std::find(contacts_.begin(),contacts_.end(),key)!=contacts_.end()){hit=true;break;}
            float x=old.x+dx*(entered?contact.t:0),y=old.y+dy*(entered?contact.t:0);
            WeaponFamily family{};
            if(settings.combat_feedback && settings.weapon_signatures && projectile_weapon_family(old.weapon,family) &&
               !has_weapon_fx(WeaponFxKind::Impact,family,x,y))
                queue_weapon_fx(WeaponFxKind::Impact,family,x,y,old.vx,old.vy,(target.metal?1.2f:1.f)*(old.companion?.55f:(old.variant_tier>=3?1.15f:1.f)),old.color);
            if(settings.combat_feedback && !old.companion)impact(target.metal?ImpactTier::Medium:ImpactTier::Small);
            // Half of Mutoid Man is steel: only the typed hit above, which reads the picture under the shot, may draw blood there.
            const bool flesh=!target.metal && !(body_flags(target.oid)&BossPart);
            if(settings.persistent_gore && (flesh || target.metal))command(11,x,y,1,old.vx,old.vy,target.metal?1:0,target.metal?3:6);
            if(!old.companion && (settings.weapon_impacts || settings.fluid_smoke))command(15,x,y,1,old.vx,old.vy,
                old.weapon==0x4204?2:(old.weapon==0x4205 || old.element==EffectElement::Electric || old.element==EffectElement::Cryo)?1:3,1);
            fine.contact(old,ParticleCueKind::Impact,x,y,-old.vx,-old.vy);
            if(old.weapon==0x4204||old.weapon==0x4206)shellBlast(x,y,1.f,old.element,old.variant_tier,old.companion);
            if(target.metal) {
                if(settings.particles)emit(Kind::Spark,x,y,old.companion?3:5);
                if(settings.particles && resident_){
                    const float style=old.element!=EffectElement::Default
                        ? float(element_blast_style(old.element,old.variant_tier,random()))
                        : (old.weapon==0x4205?2.f:old.weapon==0x4203?3.f:0.f);
                    const float back=std::hypot(old.vx,old.vy)>.05f?aimArg(-old.vx,-old.vy):1.f;
                    command(0,x,y,old.companion?3:(old.weapon==0x4204||old.weapon==0x4206?9:5),style,old.companion?.28f:.38f,0,back);
                    command(0,x,y,old.companion?2:4,style,old.companion?.24f:.3f,8,back);
                    if(!old.companion && settings.weapon_impacts)command(0,x,y,1,style,.34f,5,1);
                }
                if(settings.blood && scene.impacts.empty())command(1,x,y,18,old.vx,old.vy,1,0);
            } else if(flesh) {
                if(settings.blood && scene.impacts.empty()){
                    if(resident_)command(1,x,y,34,old.vx,old.vy,0,0);
                    else emit(Kind::Blood,x,y,18);
                }
                if(settings.debris)emit(Kind::Debris,x,y,4);
                if(settings.voxels)emit(Kind::Voxel,x,y,2);
            }
            hit=true;break;
        }
        if(hit || now!=scene.objects.end())continue;
        float x=old.x,y=old.y;
        const auto& floor=scene.geometry.floor;
        const float leftWall=floor.x,rightWall=floor.x+floor.w,front=floor.y+floor.h;
        // Side walls slope outward from the floor edge to the outer bezel (~20 px in 16:9,
        // ~18 px in 4:3). Project side-wall impacts onto the middle of the wall face
        // rather than the floor skirting at the base of the wall.
        const float wallMid=floor.w>400.f?11.f:9.f;
        const float leftFace=std::max(5.f,leftWall-wallMid);
        const float rightFace=std::min(float(scene.width)-6.f,rightWall+wallMid);
        const float frontFace=front+2.5f;                             // the front wall shows eight rows
        const unsigned openGates=scene.geometry.openGates;
        bool frontContact=false,leftContact=false,rightContact=false;
        if(floor.w>0 && floor.h>0){
            if(old.vy>0 && old.y+old.vy*1.5f>=front){
                const float contactX=old.x+(front-old.y)*(old.vx/old.vy);
                if(contactX>=leftWall && contactX<rightWall){
                    x=contactX;
                    y=frontFace;
                    frontContact=true;
                }
            }
            if(!frontContact && (old.x<leftWall || (old.vx<0 && old.x+old.vx<=leftWall))){
                const float contactY=old.vx<0 ? std::clamp(old.y+(leftFace-old.x)*(old.vy/old.vx),33.f,front) : old.y;
                if(contactY>=33.f && contactY<=front &&
                   !((openGates&1u) && contactY>=111.f && contactY<169.f)){
                    x=leftFace;
                    y=contactY;
                    leftContact=true;
                }
            }
            if(!frontContact && !leftContact && (old.x>rightWall || (old.vx>0 && old.x+old.vx>=rightWall))){
                const float contactY=old.vx>0 ? std::clamp(old.y+(rightFace-old.x)*(old.vy/old.vx),33.f,front) : old.y;
                if(contactY>=33.f && contactY<=front &&
                   !((openGates&2u) && contactY>=111.f && contactY<169.f)){
                    x=rightFace;
                    y=contactY;
                    rightContact=true;
                }
            }
        }
        if(frontContact || leftContact || rightContact || old.y<33 ||
           (floor.w<=0 && (old.x<12 || old.x>scene.width-13)) ||
           (floor.h<=0 && old.y>scene.height-13)) {
            WeaponFamily family{};
            if(settings.combat_feedback && settings.weapon_signatures && projectile_weapon_family(old.weapon,family)){
                const float speed=std::hypot(old.vx,old.vy);
                if(speed>.1f)
                    queue_weapon_fx(WeaponFxKind::Ricochet,family,x,y,old.vx/speed,old.vy/speed,old.companion?.45f:.8f,old.color);
            }
            if(settings.combat_feedback && !old.companion)impact(ImpactTier::Small);
            if(settings.particles)emit(Kind::Spark,x,y,old.companion?2:4);
            if(resident_ && (settings.weapon_impacts || settings.particles)){
                // Wall hits chip the surface: physically reflected ricochet sparks, fine
                // bouncing flecks, a crisp chip glint, and a subtle dust puff off the wall.
                const bool heavy=old.weapon==0x4204 || old.weapon==0x4206,energy=old.weapon==0x4205;
                float rx=old.vx,ry=old.vy;
                if(frontContact || (floor.h<=0 && old.y>scene.height-13))ry=-std::abs(ry)-1.5f;
                else if(old.y<33)ry=std::abs(ry)+1.5f;
                else if(leftContact || (floor.w<=0 && old.x<12))rx=std::abs(rx)+1.5f;
                else if(rightContact || (floor.w<=0 && old.x>scene.width-13))rx=-std::abs(rx)-1.5f;
                fine.contact(old,ParticleCueKind::Bounce,x,y,rx,ry);
                const float bounce=aimArg(rx,ry);
                const float style=old.element!=EffectElement::Default
                    ? float(element_blast_style(old.element,old.variant_tier,random()))
                    : (energy?2.f:0.f);
                if(settings.particles){
                    command(0,x,y,old.companion?3:(heavy?10:energy?7:5),style,old.companion?.26f:(heavy?.52f:.36f),0,bounce);
                    command(0,x,y,old.companion?2:(heavy?8:5),style,old.companion?.24f:(heavy?.45f:.32f),8,bounce);
                }
                if(!old.companion && settings.weapon_impacts){
                    command(0,x,y,1,style,heavy?.5f:.32f,5,1);
                    if(energy || old.element==EffectElement::Electric || old.element==EffectElement::Cryo)
                        command(15,x,y,1,rx,ry,1,1);
                }
                if(!old.companion)command(0,x,y,heavy?3:2,0,.42f,6,bounce);
                if(heavy && !old.companion && settings.fire && random()<.40f)command(0,x,y,1,style,.6f,4,bounce);
                if(heavy)shellBlast(x,y,.9f,old.element,old.variant_tier,old.companion);
            }
        }
    }
    contacts_=std::move(contacts);
    // The arcade's flash on a wall is not shown (Machine::hide_stock_blasts). The players' shots are answered above;
    // here the shells of tanks, wall guns and bosses burst on it.
    if(resident_)for(const auto& flash:scene.flashes){
        const auto same=[&](const auto& o){return o.slot==flash.slot;};
        if(std::any_of(previous_.flashes.begin(),previous_.flashes.end(),same))continue;
        if(!settings.weapon_impacts && !settings.particles){                    // a plain glint in its place
            if(settings.fire)command(0,flash.x,flash.y,1,0,.40f,5,1);
            continue;
        }
        if(std::any_of(previous_.objects.begin(),previous_.objects.end(),[&](const EffectObject& o){return same(o) && o.kind==EffectKind::Projectile;}))continue;
        const float dx=!flash.side?0.f:flash.x<scene.width*.5f?1.f:-1.f,dy=flash.side?0.f:flash.y<scene.height*.5f?1.f:-1.f;
        const float bounce=aimArg(dx,dy);
        if(settings.particles){
            command(0,flash.x,flash.y,9,0,.50f,0,bounce);
            command(0,flash.x,flash.y,7,0,.42f,8,bounce);
        }
        if(settings.weapon_impacts){
            command(0,flash.x,flash.y,1,0,.46f,5,1);
            command(15,flash.x,flash.y,1,dx,dy,0,1);
        }
        command(0,flash.x,flash.y,3,0,.42f,6,bounce);
    }
    if(resident_){
        // Mr. Shrapnel's GOODNEWS releases five SHRAPNL pieces at once: a fragmentation
        // ring of white-hot sparks and burning shards from their common origin.
        float fx=0,fy=0;unsigned fresh=0;
        for(const auto& obj:scene.objects){
            if(obj.kind!=EffectKind::Shrapnel)continue;
            const bool seen=std::any_of(previous_.objects.begin(),previous_.objects.end(),
                [&](const auto& o){return o.slot==obj.slot && o.kind==EffectKind::Shrapnel;});
            if(!seen){fx+=obj.x;fy+=obj.y;++fresh;}
        }
        if(fresh>=3){
            fx/=float(fresh);fy/=float(fresh);
            if(settings.particles){
                // FAT_EXP already brings its own fireball: keep the ring itself lean.
                command(0,fx,fy,std::round(20.f+random()*6.f),0,.85f,0,1);
                if(random()<.80f)command(0,fx,fy,1,0,.8f,2,1);
                command(0,fx,fy,1,0,.6f,1,1);
            }
            if(settings.combat_feedback)impact(ImpactTier::Large);
        }
        // Pickups: an occasional glint on the polished icon; collecting one releases
        // a burst of gold sparkle where it lay.
        if(settings.particles){
            for(const auto& c:scene.casters){
                if(c.material!=6.f || c.w<=0)continue;
                const unsigned h=unsigned(c.x*7.f+c.y*13.f)%53u;
                if((scene.frame+h)/53u!=(previous_.frame+h)/53u)
                    command(0,c.x+c.w*(.2f+.6f*random()),c.y+c.h*(.15f+.45f*random()),1,0,.6f,5,1);
            }
            for(const auto& c:previous_.casters){
                if(c.material!=6.f || c.w<=0)continue;
                const float cx=c.x+c.w*.5f,cy=c.y+c.h*.5f;
                const bool still=std::any_of(scene.casters.begin(),scene.casters.end(),[&](const auto& n){
                    return n.material==6.f && std::abs(n.x+n.w*.5f-cx)<8 && std::abs(n.y+n.h*.5f-cy)<8;});
                if(still)continue;
                const bool taken=std::any_of(previous_.casters.begin(),previous_.casters.end(),[&](const auto& p){
                    return p.player>0 && std::abs(p.x+p.w*.5f-cx)<p.w*.5f+c.w*.5f+6 && std::abs(p.foot-(c.y+c.h))<22;});
                if(!taken)continue;
                command(0,cx,cy,3,0,.8f,5,1);
                command(0,cx,cy,2,0,.5f,1,1);
                command(0,cx,cy,8,3,.4f,0,1);
            }
        }
        // Variant & Turret pickup celebration shows (tier-scaled elemental fountains, star glints & shockwaves!).
        for(const auto& pb:scene.pickup_bursts){
            const unsigned pStyle=pb.element!=EffectElement::Default?element_blast_style(pb.element,pb.tier,random()):3u;
            const float ring=element_ring_style(pb.element,pb.tier,pStyle);
            if(settings.particles){
                const int glints=pb.tier>=4?8:pb.tier==3?5:pb.tier==2?3:2;
                const int sparks=pb.tier>=4?24:pb.tier==3?16:pb.tier==2?10:6;
                const int embers=pb.tier>=4?3:pb.tier==3?2:1;
                command(0,pb.x,pb.y-4.f,float(glints),float(pStyle),pb.tier>=3?.95f:.72f,5,1);
                command(0,pb.x,pb.y-4.f,float(sparks),float(pStyle),pb.tier>=4?.82f:.58f,0,1);
                command(0,pb.x,pb.y-2.f,float(embers),float(pStyle),pb.tier>=3?.68f:.48f,1,1);
                if(pb.tier>=4)command(0,pb.x,pb.y-4.f,2,3.f,.76f,2,1); // Ultra golden comets!
            }
            if(settings.shockwaves && pb.tier>=3){
                spawn_arena(ArenaEffect::Shockwave,pb.x,pb.y,pb.tier>=4?.88f:.58f,ring);
                if(pb.tier>=4)spawn_arena(ArenaEffect::Shockwave,pb.x,pb.y,.52f,6.f);
            }
            if(settings.combat_feedback && pb.tier>=2)
                impact(pb.tier>=3?ImpactTier::Medium:ImpactTier::Small,pb.tier>=4);
        }
        // Live turret beams: endpoint impact sparks, ion flashes & Tier 4 shockwave rings!
        for(const auto& bm:scene.turret_beams){
            if(bm.kind==3)continue;
            const unsigned bStyle=bm.element!=EffectElement::Default?element_blast_style(bm.element,bm.tier,random()):2u;
            const float dx=bm.x1-bm.x0,dy=bm.y1-bm.y0;
            const float len=std::hypot(dx,dy);
            const float back=len>1.f?aimArg(-dx,-dy):1.f;
            if(settings.particles && ((scene.frame+unsigned(bm.x1))&1u)==0u){
                command(0,bm.x1,bm.y1,bm.tier>=4?6:3,float(bStyle),bm.tier>=4?.58f:.42f,0,back);
                command(0,bm.x1,bm.y1,1,float(bStyle),.52f,5,1);
            }
            if(settings.weapon_impacts && ((scene.frame+unsigned(bm.y1))&1u)==0u){
                command(15,bm.x1,bm.y1,1,dx,dy,bm.kind==2?0.f:1.f,1);
            }
            if(settings.shockwaves && bm.tier>=4 && ((scene.frame+unsigned(bm.x0))%5u)==0u){
                spawn_arena(ArenaEffect::Shockwave,bm.x1,bm.y1,.48f,element_ring_style(bm.element,bm.tier,bStyle));
            }
        }
        // Cryo / Freeze-Quake stun shimmer: crystalline cyan-white frost sparkles around frozen arena targets!
        if(scene.freeze_timer>0 && settings.particles && (scene.frame%3u)==0u && !scene.targets.empty()){
            const size_t n=scene.targets.size();
            const size_t count=std::min<size_t>(n,6u);
            const size_t base=size_t(scene.frame)%n;
            for(size_t k=0;k<count;++k){
                const auto& tgt=scene.targets[(base+k*7u)%n];
                const float fx=tgt.x+tgt.w*(.2f+.6f*random()),fy=tgt.y+tgt.h*(.15f+.55f*random());
                command(0,fx,fy,1,7.f,.56f,5,1); // crisp ice crystal 4-point star glint
                command(0,fx,fy,2,7.f,.32f,8,1); // fine frost flakes
            }
        }
        // Gates and the rear door kick up dust as they open and close.
        {
            const auto& g=scene.geometry;const auto& old=previous_.geometry;const auto& f=g.floor;
            if(f.w>0){
                const unsigned rising=g.openGates&~old.openGates;
                if(rising&1u)command(0,f.x+8,f.y+f.h*.5f,8,0,1.f,6,1);
                if(rising&2u)command(0,f.x+f.w-8,f.y+f.h*.5f,8,0,1.f,6,1);
                if(g.doorLeft>0 && old.doorLeft>0 && g.doorLeft!=old.doorLeft)
                    command(0,g.gateLeft+random()*(g.gateRight-g.gateLeft),f.y+1,2,0,.8f,6,1);
            }
        }
        // Wrecks smoulder: thinning smoke, a few lazy embers and early flame licks.
        for(const auto& w:wrecks_){
            if(w.frames<=0 || w.room!=scene.room || scene.frame<w.start)continue;
            const float age=float(scene.frame-w.start)/w.frames;
            if(age>=1.f)continue;
            const float x=w.x-scene.camera_x,y=w.y-scene.camera_y;
            if(x<0 || x>=scene.width || y<24 || y>=scene.height)continue;
            fine.wreck(x,y,age);
            const float jitter=(random()-.5f)*8.f;
            if((settings.smoke || settings.fluid_smoke) && random()<.3f*(1.f-age))command(0,x+jitter,y-4,1,0,.55f,3,1);
            if(settings.particles && random()<.010f*kBlastEmbers*(1.f-age))command(0,x+jitter,y-3,1,0,.3f,1,1);
            if(settings.fire && age<.3f && random()<.024f)command(0,x+jitter,y-3,1,0,.35f,4,1);
        }
    }
    // Append wakes after combat events so crowded rooms prioritize fresh shots.
    if(settings.muzzle_flash || settings.fluid_smoke){
        for(const auto& target:scene.targets){
            auto old=std::find_if(previous_.targets.begin(),previous_.targets.end(),
                [&](const EffectTarget& t){return t.slot==target.slot;});
            if(old==previous_.targets.end())continue;
            float dx=target.x-old->x,dy=target.y-old->y;
            if(dx*dx+dy*dy>.04f && dx*dx+dy*dy<144.f)
                command(17,target.x+target.w*.5f,target.y+target.h*.7f,1,dx,dy,0,0);
        }
        for(const auto& c:scene.casters)if(c.player && c.foot==c.y+c.h){
            for(const auto& last:previous_.casters)if(last.player==c.player && last.foot==last.y+last.h){
                float dx=c.x-last.x,dy=c.foot-last.foot;
                if(dx*dx+dy*dy>.04f && dx*dx+dy*dy<144.f)command(17,c.x+c.w*.5f,c.foot-6,1,dx,dy,0,0);
                break;
            }
        }
    }
    previous_=scene;
    weaponFxObjectContinuity_=true;
}
void EnhanceEffects::compose(std::span<uint32_t> pixels,int width,int height,const PcSettings& s) const {
    if(!s.enhance || !primed_ || width!=previous_.width || height!=previous_.height || pixels.size()!=size_t(width)*height) return;
    std::vector<GpuParticle> draw;
    for(const auto& p:particles_) if(enabled(p.kind,s)) {
        const float fadeTime=(p.kind==Kind::Smoke || p.kind==Kind::Fire)?.8f:.4f;
        draw.push_back({p.x,p.y-p.z,p.size,float(p.kind),float((p.color>>16)&255)/255.f,
            float((p.color>>8)&255)/255.f,float(p.color&255)/255.f,std::min(1.f,p.life/fadeTime),p.life/p.total,p.z,p.y,0});
    }
    render_gpu_effects(pixels,width,height,draw,{}, {},false,gpu_error_);
}
}
