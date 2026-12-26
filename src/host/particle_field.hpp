#pragma once
// Presentation-only D3D11 particle field. The CPU translates observed effect
// events into bounded ranges. All individual trajectories live on the GPU.
#include "stv/host/gpu_resident.hpp"
#include "particle_bytecode.hpp"
#include "particle_styles.hpp"
#include <d3d11.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <vector>

namespace stv::host {
class ParticleField {
    template<typename T> using Ptr = Microsoft::WRL::ComPtr<T>;
    enum Family : unsigned { Spark, Blood, Chip, Smoke, Dust, Liquid, Foil, Families };
    static constexpr unsigned limits[Families]{150000,150000,100000,250000,100000,200000,50000};
    static constexpr unsigned maxBursts = unsigned(kEffectSpawnCapacity)*6+unsigned(kParticleCueCapacity)*2+16;
    enum Pass { Emit, Wind, Step, Mist, Splat, Resolve, Count, Passes };
    static_assert(std::size(particle_shader::compute)==Passes);
    struct Four { float x,y,z,w; };
    struct Params {
        unsigned width,height,capacity,burstCount;
        float clock,dt,lag,massScale;
        Four deck;
        float shiftX,shiftY;
        unsigned families,impulseCount;
        Four ambience;
        unsigned solidCount,flags,frameSeed,lightCount;
        Four impulses[32],solids[32],lights[12],colours[12];
    } params{};
    struct Burst {
        float x,y,dx,dy;
        float power;
        unsigned first,count,tag,groupStart,seed;
        float spread,height;
    };
    static_assert(sizeof(Params)==16*(6+32+32+12+12) && sizeof(Burst)==48);
    struct Layer {
        Ptr<ID3D11ShaderResourceView> srv;
        Ptr<ID3D11UnorderedAccessView> uav;
    };
    struct Range { unsigned base{},capacity{},cursor{},written{}; };
    std::array<Range,Families> ranges{};
    std::array<Ptr<ID3D11ComputeShader>,Passes> shaders{};
    Ptr<ID3D11Buffer> constants,bank,commands,counts,readback,splatList,splatArgs;
    Ptr<ID3D11UnorderedAccessView> particles,counterView,splatListUav,splatArgsUav;
    Ptr<ID3D11ShaderResourceView> commandView,splatListSrv;
    Layer wind,red,wet,cloud,radiance,spray,glint,fragments,detail,mist;
    std::vector<Burst> bursts;
    unsigned groups{},room{},mode{};
    bool ready{},active{},exiting{},bossDeath{};
    float lagRendered=-1.f,secondsLeft{},maxLifetime{};
    static void require(HRESULT result,const char* message){
        if(FAILED(result))throw std::runtime_error(message);
    }
    static void buffer(ID3D11Device* device, unsigned n, unsigned stride, unsigned bind, Ptr<ID3D11Buffer>& dst){
        D3D11_BUFFER_DESC d{};
        d.ByteWidth=n*stride; d.BindFlags=bind;
        if(bind!=D3D11_BIND_CONSTANT_BUFFER){
            d.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
            d.StructureByteStride=stride;
        }
        require(device->CreateBuffer(&d,nullptr,dst.ReleaseAndGetAddressOf()),"Particle buffer");
    }
    static void clear(ID3D11DeviceContext* ctx,ID3D11UnorderedAccessView* dst){
        constexpr UINT zero[4]{};
        ctx->ClearUnorderedAccessViewUint(dst,zero);
    }
    void allocate(ID3D11Device* device,unsigned w,unsigned h,unsigned capacity){
        if(ready && params.width==w && params.height==h && params.capacity==capacity)return;
        ready=active=false;
        if(!constants){
            for(unsigned i=0;i<Passes;++i){
                const auto& code=particle_shader::compute[i];
                require(device->CreateComputeShader(code.data,code.size,nullptr,shaders[i].ReleaseAndGetAddressOf()),code.name);
            }
            bursts.reserve(maxBursts);
            buffer(device,maxBursts,sizeof(Burst),D3D11_BIND_SHADER_RESOURCE,commands);
            require(device->CreateShaderResourceView(commands.Get(),nullptr,commandView.ReleaseAndGetAddressOf()),"Particle command view");
            D3D11_BUFFER_DESC cb{};
            cb.ByteWidth=sizeof(Params);cb.Usage=D3D11_USAGE_DYNAMIC;cb.BindFlags=D3D11_BIND_CONSTANT_BUFFER;cb.CPUAccessFlags=D3D11_CPU_ACCESS_WRITE;
            require(device->CreateBuffer(&cb,nullptr,constants.ReleaseAndGetAddressOf()),"Particle constants");
            D3D11_BUFFER_DESC ad{};
            ad.ByteWidth=12;ad.Usage=D3D11_USAGE_DEFAULT;ad.BindFlags=D3D11_BIND_UNORDERED_ACCESS;ad.MiscFlags=D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS;
            require(device->CreateBuffer(&ad,nullptr,splatArgs.ReleaseAndGetAddressOf()),"Particle splat indirect args");
            D3D11_UNORDERED_ACCESS_VIEW_DESC au{};
            au.Format=DXGI_FORMAT_R32_UINT;au.ViewDimension=D3D11_UAV_DIMENSION_BUFFER;au.Buffer.NumElements=3;
            require(device->CreateUnorderedAccessView(splatArgs.Get(),&au,splatArgsUav.ReleaseAndGetAddressOf()),"Particle splat args UAV");
        }
        // No CPU mirror or initial upload of the 32 MB pool. First step
        // clears it with a single UAV clear. Allocate only at the chosen tier.
        particles.Reset();splatListSrv.Reset();splatListUav.Reset();
        buffer(device,capacity,32,D3D11_BIND_UNORDERED_ACCESS,bank);
        require(device->CreateUnorderedAccessView(bank.Get(),nullptr,particles.ReleaseAndGetAddressOf()),"Particle pool view");
        buffer(device,capacity+1,4,D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS,splatList);
        require(device->CreateShaderResourceView(splatList.Get(),nullptr,splatListSrv.ReleaseAndGetAddressOf()),"Particle splat list SRV");
        require(device->CreateUnorderedAccessView(splatList.Get(),nullptr,splatListUav.ReleaseAndGetAddressOf()),"Particle splat list UAV");
        auto layer=[&](Layer& dst,DXGI_FORMAT format,unsigned scale=1){
            dst={};
            D3D11_TEXTURE2D_DESC d{};
            d.Width=w*scale; d.Height=h*scale; d.Format=format;
            d.MipLevels=d.ArraySize=d.SampleDesc.Count=1;
            d.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS;
            Ptr<ID3D11Texture2D> tex;
            require(device->CreateTexture2D(&d,nullptr,&tex),"Particle render layer");
            require(device->CreateShaderResourceView(tex.Get(),nullptr,&dst.srv),"Particle texture SRV");
            require(device->CreateUnorderedAccessView(tex.Get(),nullptr,&dst.uav),"Particle texture UAV");
        };
        layer(wind,DXGI_FORMAT_R16G16B16A16_FLOAT);
        for(auto* dst:{&red,&wet,&cloud,&radiance,&spray,&glint})layer(*dst,DXGI_FORMAT_R32_UINT);
        layer(fragments,DXGI_FORMAT_R32_UINT,3);
        layer(detail,DXGI_FORMAT_R8G8B8A8_UNORM,3);
        layer(mist,DXGI_FORMAT_R8G8B8A8_UNORM);
        params={}; params.width=w; params.height=h; params.capacity=capacity;
        unsigned base=0;
        for(unsigned i=0;i<Families;++i){
            unsigned span=limits[i]/(1000000/capacity);
            ranges[i]={base,span,0,0};
            base+=span;
        }
        ready=true;
    }

    // Ring allocation is disjoint within a step, including a wrap. Replacing
    // the oldest slot of one family cannot evict another family's particles.
    void emit(Family type,unsigned amount,float x,float y,float power,unsigned style,
              float dx=0,float dy=0,float spread=2.f,float height=3.f,bool celebration=false,unsigned accent=0){
        if(!(params.families&(1u<<type)))return;
        auto& ring=ranges[type];
        unsigned left=std::min(ring.capacity-ring.written,unsigned(amount/params.massScale));
        // Upper bounds include the lifetime quantisation in emitFine.
        constexpr float lifetimes[]{1.09f,1.70f,2.56f,2.0f,2.28f,3.81f,1.77f};
        if(left)maxLifetime=std::max(maxLifetime,celebration?5.17f:lifetimes[type]);
        while(left && bursts.size()<maxBursts){
            unsigned n=std::min(left,ring.capacity-ring.cursor);
            unsigned seed=params.frameSeed*0x9e3779b9u+unsigned(bursts.size()+1)*0x85ebca6bu;
            unsigned tag=accent?accent:(unsigned(type)|((style&7u)<<3)|(celebration?64u:0u));
            bursts.push_back({x,y,dx,dy,power,ring.base+ring.cursor,n,tag,groups,seed,spread,height});
            groups+=(n+127)/128;
            ring.cursor=(ring.cursor+n)%ring.capacity;
            ring.written+=n; left-=n;
        }
    }
    void accents(const EffectPacket& packet,const PcSettings& s,float offset){
        if(!s.particles || packet.particleCues.empty())return;
        using K=ParticleCueKind;
        // Reserve most of the spark ring for the original sources. Active
        // events take priority over passive trails even in a packed room.
        unsigned available=36000;
        for(int pass=0;pass<2;++pass){
            for(const auto& a:packet.particleCues){
                bool ambient=a.kind==K::Flight || a.kind==K::Offer || a.kind==K::Ability ||
                             a.kind==K::Turret || a.kind==K::Wreck || a.kind==K::Patch;
                if(ambient!=(pass==1))continue;
                const auto style=ParticleStyle::forEvent(a);
                unsigned amount=std::min(available,style.count);
                emit(Spark,amount,a.x+offset,a.y,style.power,0,style.dx,style.dy,
                     style.spread,style.height,false,style.tag());
                available-=amount;
                if(!available)return;
            }
        }
    }
    void sources(const EffectPacket& packet,const PcSettings& s,float offset) {
        accents(packet,s,offset);
        auto impulse=[&](float x,float y,float radius,float power) {
            if(params.impulseCount<std::size(params.impulses))
                params.impulses[params.impulseCount++]={x,y,radius,power};
        };
        if((packet.studio.exit && !exiting) || (packet.cinema.death && !bossDeath)){
            if(s.room_clear_show && !s.reduce_motion)
                emit(Foil,50000,0,0,1,5,0,0,0,0,true);
        }
        exiting=packet.studio.exit;
        bossDeath=packet.cinema.death;
        // Reserve pressure impulses for detonations before admitting body
        // wakes. Commands use the unpadded coordinates of the arcade page.
        const auto n=std::min(packet.spawns.size(),kEffectSpawnCapacity);
        for(size_t i=0;i<n;++i){
            const auto& c=packet.spawns[i];
            float x=c.x+offset,y=c.y;
            if(c.kind==4 && c.pad1>0 && s.fire){
                float e=std::clamp(c.power,.25f,1.45f);
                unsigned style=unsigned(c.radius)&7;
                impulse(x,y,(32+16*e)*kBlastSize,110*e);
                // Pieces fly less far and are fewer, or the smaller cloud would be a solid one.
                e*=kBlastSize;
                // Give the leading edge a different silhouette for each blast
                // shape. Carve it out of the original shower's budget.
                static constexpr unsigned colours[]{0xff9c36,0xff591b,0x50dcff,0xffcf56,
                                                     0xffb648,0xffde61,0x80ff45,0xabefff};
                static constexpr unsigned materials[]{0,0,2,4,0,0,3,1};
                static constexpr ParticleStyle::Form fronts[]{ParticleStyle::Star,ParticleStyle::Crown,
                    ParticleStyle::Halo,ParticleStyle::Vortex,ParticleStyle::Scatter};
                ParticleStyle front;
                front.tint=colours[style];front.element=materials[style];
                front.form=fronts[std::min(unsigned(std::max(0.f,c.pad0)),4u)];
                front.lobes=6+(params.frameSeed+unsigned(i))%6;
                const auto total=unsigned(19800*e),leading=unsigned(1460*e);
                emit(Spark,leading,x,y,e,0,0,0,7,4,false,front.tag());
                emit(Spark,total-leading,x,y,e,style);
                emit(Smoke,unsigned(32500*e),x,y,e,style,0,0,8);
                emit(Chip,unsigned(9800*e),x,y,e,style);
                emit(Dust,unsigned(13200*e),x,y,e,style,0,0,14,0);
                emit(Foil,unsigned(4700*e),x,y,e,style);
            }else if(c.kind==7 && s.shockwaves){
                impulse(x,y,42,65);
            }
        }
        for(size_t i=0;i<n;++i){
            const auto& c=packet.spawns[i];
            const float x=c.x+offset,y=c.y;
            const float inv=1.f/std::max(1.f,std::hypot(c.radius,c.power));
            const float dx=c.radius*inv,dy=c.power*inv;
            switch(unsigned(c.kind)){
            case 0: // directed ricochet, pickup fountain or vent dust
                if(c.pad1>=2 && c.pad0==0 && s.weapon_impacts){
                    float a=(c.pad1-2)*6.2831853f;
                    emit(Spark,950,x,y,.68f,unsigned(c.radius),std::cos(a),std::sin(a));
                }else if(c.pad0==5 && s.prize_bursts && c.count>=2){
                    emit(Foil,1800,x,y,.69f,unsigned(c.radius));
                }else if(c.pad0==3 && s.smoke && c.count>=2){
                    emit(Smoke,1560,x,y,.65f,0,0,0,4);
                }else if(c.pad0==6 && s.atmosphere){
                    emit(Dust,1700,x,y,.76f,0,0,0,6);
                }
                break;
            case 1: // blood spray
                emit(c.pad0==1?Liquid:Blood,2400,x,y,.80f,0,dx,dy);
                break;
            case 9: // brass glints just behind the barrel
                if(s.brass && !s.reduce_motion)
                    emit(Spark,48,x,y,.31f,5,-dy,dx,1,2);
                break;
            case 10: // muzzle jet
                if(s.muzzle_flash){
                    emit(Spark,340,x,y,.54f,(unsigned(c.pad1)&7u)==5?2:0,dx*1.6f,dy*1.6f,.9f,4);
                    emit(Smoke,680,x,y,.52f,0,dx*1.4f,dy*1.4f);
                }
                break;
            case 11: // floor splat or machine oil
                if(c.pad0==0)emit(Blood,4300,x,y,.86f,0,dx,dy);
                else if(c.pad0==1)emit(Liquid,6400,x,y,.76f,0,dx,dy);
                break;
            case 13: // breaking body or mechanism
            case 18: // contestant burst
            case 19: // explosion-driven remains
            case 20: { // broken joint
                const bool metal=c.kind==20 || (c.kind!=18 && c.pad0!=0);
                // PlayerBurst encodes pose height and player index in the
                // position normally occupied by a travel direction.
                const float vx=c.kind==18?0.f:dx,vy=c.kind==18?0.f:dy;
                const float cy=c.kind==18?y-.5f*c.radius:y;
                if(metal)emit(Liquid,14000,x,cy,1.f,2,vx,vy);
                else emit(Blood,c.kind==18?36000:9000,x,cy,1.f,0,vx,vy);
                emit(Chip,metal?6400:2300,x,cy,.8f,metal?2:1,vx,vy);
                emit(Dust,2500,x,cy,.74f,0,vx,vy);
                if(metal)emit(Spark,5200,x,y,.88f,3,dx,dy);
                break;
            }
            case 15: // material impact, including hot chips of steel
                if(s.weapon_impacts && c.pad0<2){
                    emit(Spark,1500,x,y,.74f,c.pad0==1?2:0,dx,dy);
                    emit(Chip,700,x,y,.59f,0,dx,dy);
                    emit(Dust,550,x,y,.57f,0,dx,dy);
                }
                break;
            case 17: // actor wake
                impulse(x,y,13,std::min(35.f,12.f/inv));
                break;
            }
        }
    }
    void lighting(const EffectPacket& packet,float offset){
        for(const auto& light:packet.dxrLights){
            if(params.lightCount>=std::size(params.lights))break;
            unsigned i=params.lightCount++;
            params.lights[i]={light.x+offset,light.y,1.f/std::max(1.f,light.radius*light.radius),std::min(light.power,1.8f)};
            params.colours[i]={light.r,light.g,light.b,0};
        }
    }


    static void detach(ID3D11DeviceContext* ctx){
        ID3D11ShaderResourceView* srvs[10]{};
        ID3D11UnorderedAccessView* uavs[8]{};
        ctx->CSSetShaderResources(0,10,srvs);
        ctx->CSSetUnorderedAccessViews(0,8,uavs,nullptr);
    }
    void bind(ID3D11DeviceContext* ctx){
        D3D11_MAPPED_SUBRESOURCE m{};
        if(SUCCEEDED(ctx->Map(constants.Get(),0,D3D11_MAP_WRITE_DISCARD,0,&m))){
            std::memcpy(m.pData,&params,sizeof(params));
            ctx->Unmap(constants.Get(),0);
        }
        auto* cb=constants.Get();
        ctx->CSSetConstantBuffers(0,1,&cb);
    }
    void dispatch(ID3D11DeviceContext* ctx,Pass pass,unsigned x,unsigned y=1){
        ctx->CSSetShader(shaders[pass].Get(),nullptr,0);
        ctx->Dispatch(x,y,1);
        detach(ctx);
    }
    void grid(ID3D11DeviceContext* ctx,Pass pass,unsigned scale=1){
        dispatch(ctx,pass,(params.width*scale+7)/8,(params.height*scale+7)/8);
    }
    static unsigned enabled(const PcSettings& s){
        return (s.particles?1u<<Spark:0u) | (s.blood?1u<<Blood:0u) |
               (s.debris && s.explosive_debris?1u<<Chip:0u) | (s.smoke?1u<<Smoke:0u) |
               (s.atmosphere?1u<<Dust:0u) | (s.wet_materials?1u<<Liquid:0u) |
               (s.particles && !s.reduce_motion?1u<<Foil:0u);
    }

public:
    bool visible()const{return active && secondsLeft>0;}
    ID3D11ShaderResourceView* detailView()const{return detail.srv.Get();}
    ID3D11ShaderResourceView* mistView()const{return mist.srv.Get();}

    void step(ID3D11Device* device,ID3D11DeviceContext* ctx,const EffectPacket& packet,const PcSettings& s,
              unsigned w,unsigned h,unsigned sourceMode,bool fresh,bool reset,bool pan,int moveX,int moveY,
              HudRect floor,ID3D11ShaderResourceView* flow,ID3D11ShaderResourceView* waves,ID3D11SamplerState* sampler){
        constexpr unsigned sizes[]{0,250000,500000,1000000};
        unsigned capacity=sizes[std::clamp(s.particle_budget,0,3)];
        const unsigned mask=enabled(s);
        if(!s.enhance || !capacity || !mask || !packet.in_arena || floor.w<=1 || floor.h<=1){
            active=false;
            if(!capacity && ready){
                // An explicit Off also gives the pool and its targets back.
                particles.Reset();bank.Reset();splatListSrv.Reset();splatListUav.Reset();splatList.Reset();
                for(auto* layer:{&wind,&red,&wet,&cloud,&radiance,&spray,&glint,&fragments,&detail,&mist})*layer={};
                ready=false;
            }
            return;
        }
        allocate(device,w,h,capacity);
        // Changes to individual toggles purge exactly the disabled families.
        // No emitter runs twice when menus or VRR recompose a game frame.
        bool clearAll=!active || (fresh && reset) || mode!=sourceMode || (room!=packet.room && !pan);
        if(!fresh && !clearAll && mask==params.families && params.flags==unsigned(s.reduce_flashing))return;
        if(clearAll){
            clear(ctx,particles.Get()); clear(ctx,red.uav.Get()); clear(ctx,wet.uav.Get());
            for(auto& r:ranges)r.cursor=0;
            secondsLeft=0;exiting=bossDeath=false;
        }
        active=true;mode=sourceMode;
        if(!pan || clearAll)room=packet.room;
        const float offset=sourceMode==2?68.f:0.f;
        const float elapsed=fresh?std::clamp(packet.dt,0.f,.15f):0.f;
        const auto tint=room_cinema_tint(packet.room);
        params={};
        params.width=w;params.height=h;params.capacity=capacity;
        params.massScale=float(1000000/capacity);params.families=mask;
        params.clock=float(packet.frame%1000000u)*.01827925f;
        params.frameSeed=unsigned(packet.frame)^packet.room*0x9e3779b9u;
        params.flags=unsigned(s.reduce_flashing);
        params.dt=elapsed;
        params.deck={floor.x+offset,floor.y,floor.x+offset+floor.w-1.f,floor.y+floor.h-1.f};
        params.ambience={tint[0]*.56f,tint[1]*.64f,tint[2]*.74f,1.f};
        if(fresh && !clearAll){params.shiftX=float(moveX);params.shiftY=float(moveY);}
        for(auto& r:ranges)r.written=0;
        groups=0;maxLifetime=0;bursts.clear();
        if(fresh && !pan && !packet.roomIntro)sources(packet,s,offset);
        lighting(packet,offset);
        for(const auto& r:packet.geometry.solids){
            if(params.solidCount>=std::size(params.solids))break;
            params.solids[params.solidCount++]={r.x+offset,r.y,r.x+offset+r.w,r.y+r.h};
        }
        // Sleep without a GPU query. Clear on the crossing step because an
        // unusually large dt can span the final deaths as well as the cutoff.
        bool wasLive=visible();
        secondsLeft=std::max(maxLifetime,secondsLeft-elapsed);
        lagRendered=-1.f;
        if(!visible()){
            if(wasLive){
                clear(ctx,particles.Get());clear(ctx,red.uav.Get());clear(ctx,wet.uav.Get());
            }
            return;
        }
        params.burstCount=unsigned(bursts.size());
        bind(ctx);
        if(groups){
            D3D11_BOX bytes{0,0,0,UINT(sizeof(Burst)*bursts.size()),1,1};
            ctx->UpdateSubresource(commands.Get(),0,&bytes,bursts.data(),0,0);
            auto* src=commandView.Get();auto* dst=particles.Get();
            ctx->CSSetShaderResources(0,1,&src);
            ctx->CSSetUnorderedAccessViews(0,1,&dst,nullptr);
            dispatch(ctx,Emit,groups);
        }
        ID3D11ShaderResourceView* inputs[]{flow,waves,nullptr,red.srv.Get(),wet.srv.Get()};
        ctx->CSSetShaderResources(1,5,inputs);
        ctx->CSSetSamplers(0,1,&sampler);
        auto* field=wind.uav.Get();ctx->CSSetUnorderedAccessViews(1,1,&field,nullptr);
        auto* listOut=splatListUav.Get();ctx->CSSetUnorderedAccessViews(7,1,&listOut,nullptr);
        grid(ctx,Wind);
        for(auto* layer:{&red,&wet,&cloud,&radiance,&spray,&glint})clear(ctx,layer->uav.Get());
        auto* air=wind.srv.Get();ctx->CSSetShaderResources(3,1,&air);
        ID3D11UnorderedAccessView* targets[]{particles.Get(),spray.uav.Get(),red.uav.Get(),wet.uav.Get(),
                                             cloud.uav.Get(),radiance.uav.Get(),glint.uav.Get(),splatListUav.Get()};
        ctx->CSSetUnorderedAccessViews(0,8,targets,nullptr);
        dispatch(ctx,Step,(capacity+127)/128);
        ID3D11ShaderResourceView* density[]{spray.srv.Get(),glint.srv.Get(),nullptr,
                                            red.srv.Get(),wet.srv.Get(),cloud.srv.Get(),radiance.srv.Get()};
        ctx->CSSetShaderResources(1,7,density);
        auto* listIn=splatListSrv.Get();ctx->CSSetShaderResources(9,1,&listIn);
        auto* argsOut=splatArgsUav.Get();ctx->CSSetUnorderedAccessViews(0,1,&argsOut,nullptr);
        auto* out=mist.uav.Get();ctx->CSSetUnorderedAccessViews(7,1,&out,nullptr);
        grid(ctx,Mist);
    }

    void render(ID3D11DeviceContext* ctx,float lag){
        if(!visible())return;
        lag=std::clamp(lag,0.f,1.f);
        if(std::abs(lagRendered-lag)<.004f)return;
        lagRendered=lag;
        params.lag=lag*params.dt;
        bind(ctx);
        clear(ctx,fragments.uav.Get());
        auto* listIn=splatListSrv.Get();ctx->CSSetShaderResources(9,1,&listIn);
        auto* pool=particles.Get();auto* dst=fragments.uav.Get();
        ctx->CSSetUnorderedAccessViews(0,1,&pool,nullptr);
        ctx->CSSetUnorderedAccessViews(6,1,&dst,nullptr);
        ctx->CSSetShader(shaders[Splat].Get(),nullptr,0);
        ctx->DispatchIndirect(splatArgs.Get(),0);
        detach(ctx);
        auto* src=fragments.srv.Get();ctx->CSSetShaderResources(8,1,&src);
        auto* out=detail.uav.Get();ctx->CSSetUnorderedAccessViews(7,1,&out,nullptr);
        grid(ctx,Resolve,3);
    }

    void census(ID3D11Device* device,ID3D11DeviceContext* ctx,ResidentEffects::ParticleCensus& result,uint64_t& reads){
        result={};
        if(!active)return;
        result.capacity=params.capacity;
        constexpr UINT bytes=15*sizeof(unsigned);
        if(!readback){
            buffer(device,15,sizeof(unsigned),D3D11_BIND_UNORDERED_ACCESS,counts);
            require(device->CreateUnorderedAccessView(counts.Get(),nullptr,counterView.ReleaseAndGetAddressOf()),"Particle counters");
            D3D11_BUFFER_DESC d{};d.ByteWidth=bytes;d.Usage=D3D11_USAGE_STAGING;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
            require(device->CreateBuffer(&d,nullptr,&readback),"Particle counter staging");
        }
        bind(ctx);
        clear(ctx,counterView.Get());
        ID3D11UnorderedAccessView* target[]{particles.Get(),counterView.Get()};
        ctx->CSSetUnorderedAccessViews(0,2,target,nullptr);
        dispatch(ctx,Count,(params.capacity+127)/128);
        ctx->CopyResource(readback.Get(),counts.Get());
        D3D11_MAPPED_SUBRESOURCE mapped{};
        require(ctx->Map(readback.Get(),0,D3D11_MAP_READ,0,&mapped),"Particle census");
        const auto* ptr=static_cast<const unsigned*>(mapped.pData);
        std::copy_n(ptr,7,result.alive.begin());std::copy_n(ptr+7,7,result.moving.begin());result.invalid=ptr[14];
        ctx->Unmap(readback.Get(),0);
        reads+=bytes;
    }
};
} // namespace stv::host
