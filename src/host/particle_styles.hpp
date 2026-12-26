#pragma once
#include "stv/host/enhance.hpp"
#include "stv/gsp/variants.hpp"
#include <algorithm>
#include <cmath>

namespace stv::host {
// The tag on a Spark reuses the foil-only celebration flag. The emitter
// replaces shape and lobe count with lifetime once the grain is in flight.
// Its high 16 bits keep the item's RGB565 through every subsequent frame.
struct ParticleStyle {
    enum Form : unsigned { Crown, Helix, Fan, Jet, Wake, Halo, Saw, Beam, Arc, Solar,
                           Pool, Rise, Star, Orbit, Vortex, Scatter };
    Form form=Crown;
    unsigned count{},lobes=6;
    float power=1,spread=2,height=3,dx{},dy{};
    unsigned tint{},element{};
    unsigned tag()const{
        const unsigned rgb=((tint>>8)&0xf800u)|((tint>>5)&0x07e0u)|((tint>>3)&31u);
        return (rgb<<16)|(lobes<<12)|(unsigned(form)<<8)|64u|(element<<3);
    }
    static ParticleStyle forEvent(const ParticleCue& a){
        using K=ParticleCueKind;
        using F=gsp::VariantFamily;
        const auto id=gsp::Variant(a.item);
        const auto family=gsp::variant_family(id);
        const auto& r=gsp::variant_recipe(id);
        const unsigned tier=std::clamp<unsigned>(a.tier,1,4);
        ParticleStyle st;
        st.tint=a.tint?a.tint:0xffb74du;
        st.element=(unsigned(a.element!=EffectElement::Default?a.element:EffectElement::Kinetic)-1u)&7u;
        // A tight shot fan, a ring of saw teeth, split rockets and repeated
        // bursts should remain recognisable even with the same tint.
        unsigned pattern=r.saws+r.extra+r.count+r.impact.frags+r.kill.frags+r.muzzle.frags+
                         r.impact.blasts+r.emit.blasts+r.bounce+r.pattern+unsigned(std::abs(int(r.orbit)));
        st.lobes=3+(pattern+tier+unsigned(family))%9;
        float len=std::hypot(a.dx,a.dy);
        if(len>.01f){st.dx=a.dx/len;st.dy=a.dy/len;}
        auto shape=[&](Form form,unsigned count,float power,float spread,float height){
            st.form=form;st.count=count;st.power=power;st.spread=spread;st.height=height;
        };
        const float energy=.76f+.096f*tier;
        switch(a.kind){
        case K::Collect:{
            Form form=Crown;
            switch(family){
            case F::Rifle:   form=r.bounce || id==gsp::Variant::RicochetRounds?Scatter:r.curve?Helix:Star;break;
            case F::Spread:  form=r.curve?Vortex:Fan;st.dx=0;st.dy=-1;break;
            case F::Rocket:  form=r.home?Helix:r.impact.blasts>1?Star:Rise;break;
            case F::Pod:     form=r.impact.frags?Scatter:Vortex;break;
            case F::Lobber:  form=r.impact.blasts>1?Star:Crown;break;
            case F::Boots:   form=Helix;break;
            case F::Shield:  form=r.reflect?Vortex:Halo;break;
            case F::Saws:    form=Saw;st.lobes=r.saws?std::clamp<unsigned>(r.saws,2,12):st.lobes;break;
            case F::Helper:  form=r.emit.blasts?Crown:Orbit;break;
            case F::ExtraMan:form=r.clone?Helix:r.rescue?Halo:Rise;break;
            case F::Smart:   form=r.bombs>1?Vortex:Star;st.lobes=8+r.bombs%6;break;
            case F::Shotgun: form=r.muzzle.blasts?Star:Scatter;break;
            case F::Turret:  form=Saw;st.lobes=4+(a.item%5);break;
            case F::Count:   form=Crown;break;
            }
            // Stable variation from the item's pattern, without rerolling on
            // every visit. Tier controls the energy, not the blast footprint.
            shape(form,1280+tier*580,energy,10+1.25f*tier,5);
            break;
        }
        case K::Offer: shape(Orbit,38+16*tier,.33f,std::clamp(a.dx,6.f,18.f),1);break;
        case K::Ability:
            if(family==F::Boots)shape(Wake,54+18*tier,.6f,3,1);
            else if(family==F::Shield)shape(Halo,116+18*tier,.23f,14,2);
            else if(family==F::Saws)shape(Saw,100+12*tier,.33f,17,2);
            else if(family==F::ExtraMan)shape(Rise,72,.4f,9,3);
            else shape(Orbit,94,.4f,14,2);
            break;
        case K::Deploy:shape(Vortex,1540,.78f,14,2);break;
        case K::Turret:shape(Orbit,114,.29f,11,2);break;
        case K::Launch:{
            const bool fan=family==F::Spread || family==F::Shotgun || r.fan>30;
            shape(fan?Fan:Jet,(fan?370:190)+tier*68,energy*.8f,2,3);
            break;
        }
        case K::Flight:shape(Wake,34+11*tier,energy*.58f,(r.curve || r.home)?2.6f:1.4f,2);break;
        case K::Bounce:shape(Fan,330+72*tier,energy*.83f,1.5f,3);break;
        case K::Impact:shape(len>.1f?Fan:Scatter,340+105*tier,energy*.79f,2,3);break;
        case K::Blast:shape(r.impact.blasts>1?Vortex:Star,1450+610*tier,energy*1.34f*kBlastSize,6*kBlastSize,4);break;
        case K::Patch:shape(Pool,74+16*tier,.52f,7,1);break;
        case K::Beam:case K::Arc:case K::Solar:
            shape(a.kind==K::Arc?Arc:a.kind==K::Solar?Solar:Beam,
                  56+unsigned(std::min(len,260.f)*.86f),.48f,len,2);break;
        case K::Frost:shape(Halo,126,.16f,std::clamp(a.dx,5.f,15.f),2);break;
        case K::Fracture:shape(Scatter,510,.87f,2,3);break;
        case K::Wreck:shape(Pool,78,.4f,5,1);break;
        case K::Gate:shape(Fan,235,.66f,3,1);break;
        case K::Exit:shape(Rise,182,.52f,13,2);break;
        case K::Boss:shape(Vortex,790,.88f,22,5);break;
        }
        return st;
    }
};
} // namespace stv::host
