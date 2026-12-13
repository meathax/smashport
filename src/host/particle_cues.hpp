#pragma once
#include "stv/host/enhance.hpp"
#include "stv/gsp/variants.hpp"
#include <algorithm>
#include <cmath>

namespace stv::host {
// Extract appearance from observed events. This never changes the original
// spawn list, the order of its entries or the cosmetic random stream.
class ParticleCues {
    using K=ParticleCueKind;
    using E=EffectElement;
    EffectPacket& out;
    const PcSettings& s;
    const bool active;
    unsigned background{};
    void add(ParticleCue cue,bool ambient=false){
        if(!active || out.particleCues.size()>=kParticleCueCapacity)return;
        if(ambient && (s.reduce_motion || background++>=96))return;
        out.particleCues.push_back(cue);
    }
    static uint32_t weaponTint(uint16_t weapon){
        WeaponFamily family{};
        return projectile_weapon_family(weapon,family)?weapon_fx_signatures[size_t(family)].color:0xffb970u;
    }
public:
    ParticleCues(EffectPacket& packet,const PcSettings& opt,bool gpu)
        :out(packet),s(opt),active(gpu && opt.enhance && opt.particle_budget>0 && opt.particles && packet.in_arena){}
    void pickups(const EffectScene& scene){
        if(!active)return;
        for(const auto& b:scene.pickup_bursts){
            if(b.emit_light && !s.prize_bursts)continue;
            const bool base=b.item>=gsp::kBasePickupToast && b.item<gsp::kBasePickupToast+unsigned(gsp::BasePickup::Count);
            const auto tier=!b.emit_light && b.item?uint8_t(gsp::pickup_tier(b.item)):b.tier;
            add({b.emit_light?K::Collect:K::Deploy,b.x,b.y-3,0,0,
                 base?gsp::pickup_toast_info(b.item).tint:b.color,b.item,tier,b.element});
        }
    }
    void environment(const EffectScene& scene,const EffectScene& old){
        if(!active)return;
        pickups(scene);
        for(auto a:scene.particleAnchors){
            if(a.kind==K::Offer && !s.prize_bursts)continue;
            if(a.kind==K::Launch && (!s.muzzle_flash || !s.weapon_signatures))continue;
            if(a.kind==K::Ability && gsp::variant_family(gsp::Variant(a.item))==gsp::VariantFamily::Boots){
                unsigned player=a.owner;
                if(player>=2 || !old.players[player].visible)continue;
                a.dx=old.players[player].x-scene.players[player].x;
                a.dy=old.players[player].y-scene.players[player].y;
                if(std::hypot(a.dx,a.dy)<.35f)continue;
            }
            add(a,a.kind!=K::Launch);
        }
        if(s.weapon_impacts)for(const auto& hit:scene.impacts){
            if(!hit.variant && !hit.companion && !hit.weapon)continue;
            add({K::Impact,hit.x-scene.camera_x,hit.y-scene.camera_y,-hit.dx,-hit.dy,
                 hit.color?hit.color:weaponTint(hit.weapon),hit.variant,hit.variant_tier,hit.element});
        }
        if(s.weapon_signatures)for(const auto& beam:scene.turret_beams){
            if(beam.kind>=3)continue; // sight only
            const float dx=beam.x1-beam.x0,dy=beam.y1-beam.y0;
            if(dx*dx+dy*dy<1.f)continue;
            add({beam.kind==2?K::Solar:beam.kind==1?K::Arc:K::Beam,beam.x0,beam.y0,
                 dx,dy,beam.color,0,beam.tier,beam.element},true);
            if(s.weapon_impacts && (out.frame&1)==0)
                add({K::Impact,beam.x1,beam.y1,-dx,-dy,beam.color,0,beam.tier,beam.element});
        }
        if(scene.freeze_timer && !scene.targets.empty() && (!old.freeze_timer || out.frame%4==0)){
            // Rotate through targets so a long freeze reaches the entire room.
            size_t n=scene.targets.size();
            for(size_t i=0;i<std::min<size_t>(n,8);++i){
                const auto& t=scene.targets[(out.frame/4*8+i)%n];
                add({K::Frost,t.x+t.w*.5f,t.y+t.h*.5f,(t.w+t.h)*.29f,0,0x92efff,0,2,E::Cryo},true);
            }
        }
        const auto& g=scene.geometry;
        const auto& f=g.floor;
        if(s.atmosphere && f.w>0){
            unsigned opened=g.openGates&~old.geometry.openGates;
            if(opened&1u)add({K::Gate,f.x+1,f.y+f.h*.5f,1,0,0xffcb78,0,1,E::Kinetic},true);
            if(opened&2u)add({K::Gate,f.x+f.w-1,f.y+f.h*.5f,-1,0,0xffcb78,0,1,E::Kinetic},true);
            if(g.doorLeft>0 && old.geometry.doorLeft>0 && g.doorLeft<old.geometry.doorLeft)
                add({K::Gate,(g.gateLeft+g.gateRight)*.5f,f.y+1,0,1,0x94caff,0,1,E::Kinetic},true);
        }
        if(s.room_clear_show && scene.studio.exit && (!old.studio.exit || out.frame%10==0))
            add({K::Exit,scene.studio.doorX,scene.studio.doorY,0,0,0xffd045,0,3,E::Gold},true);
        if(s.room_cinema && out.cinema.activeBoss && out.cinema.bossIntro>0 && out.frame%5==0)
            add({K::Boss,out.cinema.bossX,out.cinema.bossY,0,0,0xff702d,0,3,E::Heavy},true);
    }
    void contact(const EffectObject& obj,K kind,float x,float y,float dx,float dy){
        if(!active || !s.weapon_impacts)return;
        // The impact observer and disappearing projectile can describe the
        // same contact. Preserve distinct hits from a spread or shotgun.
        for(const auto& a:out.particleCues)
            if(a.kind==kind && a.item==obj.variant && std::abs(a.x-x)<3 && std::abs(a.y-y)<3)return;
        add({kind,x,y,dx,dy,obj.color?obj.color:weaponTint(obj.weapon),obj.variant,obj.variant_tier,obj.element});
    }
    void object(const EffectObject& obj,const EffectObject* old,bool launched){
        if(!active)return;
        const auto phase=out.frame+(obj.slot>>4);
        auto cue=[&](K kind,float x,float y,float dx,float dy,bool ambient=false){
            add({kind,x,y,dx,dy,obj.color?obj.color:weaponTint(obj.weapon),
                 obj.variant,obj.variant_tier,obj.element},ambient);
        };
        if(obj.child_kind==2 || obj.child_kind==3){
            if(s.fire && (!old || phase%4==0))cue(K::Patch,obj.x,obj.y,0,0,true);
            return;
        }
        if(obj.kind==EffectKind::Explosion){
            if(!old && s.fire && (obj.variant || obj.companion || obj.color))
                cue(K::Blast,obj.x,obj.y,0,0);
            return;
        }
        if(obj.kind==EffectKind::Flame && s.fire && (!old || phase%3==0))
            add({K::Patch,obj.x,obj.y,0,0,0xff6216,0,2,E::Fire},true);
        if(obj.kind==EffectKind::Shrapnel && s.explosive_debris && !old)
            add({K::Fracture,obj.x,obj.y,obj.vx,obj.vy,0xffaa57,0,2,E::Heavy});
        if(obj.kind!=EffectKind::Projectile || !s.weapon_signatures)return;
        float dx=obj.vx,dy=obj.vy;
        if(old && std::hypot(dx,dy)<.1f){dx=obj.x-old->x;dy=obj.y-old->y;}
        float speed=std::hypot(dx,dy);
        if(speed<.1f)return;
        dx/=speed;dy/=speed;
        if(launched && s.muzzle_flash && (obj.variant || obj.companion))
            cue(K::Launch,obj.barrel?obj.muzzle_x:obj.x,obj.barrel?obj.muzzle_y:obj.y,dx,dy);
        if(!old)return;
        if(old->vx*dx+old->vy*dy<-.35f*std::hypot(old->vx,old->vy)){
            contact(obj,K::Bounce,obj.x,obj.y,dx,dy);
        }else if(obj.variant || obj.companion || obj.weapon==0x4204 || obj.weapon==0x4205 || obj.weapon==0x4206){
            cue(K::Flight,obj.x-dx*3,obj.y-dy*3,-dx,-dy,true);
        }
    }
    void wreck(float x,float y,float age){
        if(active && s.fire && age<.65f && out.frame%7==0)
            add({K::Wreck,x,y-2,0,0,0xff7424,0,1,E::Fire},true);
    }
};
} // namespace stv::host
