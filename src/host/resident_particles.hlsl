// Fine particle simulation. World motion is in native screen pixels/second,
// with positive z above the floor. Simulate once per game step. Splatting
// at a presentation phase never writes simulation state or the feedback grid.
struct Grain {
    float3 pos; float life;
    float3 vel; uint bits; // family:3, style:3, accent/celebration, newborn, lifetime:8, seed or RGB565:16
};
struct Burst {
    float2 pos, aim;
    float power; uint first, count, tag;
    uint groupStart, seed; float spread, height;
};
cbuffer FineParams : register(b0) {
    uint2 size; uint capacity, burstCount;
    float clockTime, dt, lag, massScale;
    float4 deck; // left, top, right, bottom (in output coordinates)
    float2 shift; uint families, impulseCount;
    float4 ambience;
    uint solidCount, flags, frameSeed, lightCount;
    float4 impulses[32]; // x, y, radius, outward impulse
    float4 solids[32];
    float4 lights[12];   // x, y, inverse radius squared, power
    float4 colours[12];
};
static const uint SPARK=0, BLOOD=1, CHIP=2, SMOKE=3, DUST=4, LIQUID=5, FOIL=6;
static const uint NEWBORN=128u, CELEBRATE=64u;
RWStructuredBuffer<Grain> bank : register(u0);
StructuredBuffer<Burst> bursts : register(t0);
Texture2D<float4> smokeFlow : register(t1);
Texture2D<float2> ripple : register(t2);
Texture2D<float4> wind : register(t3);
Texture2D<uint> redMass : register(t4);
Texture2D<uint> wetMass : register(t5);
Texture2D<uint> cloudMass : register(t6);
Texture2D<uint> radiantMass : register(t7);
Texture2D<uint> fragments : register(t8);
StructuredBuffer<uint> splatListRead : register(t9);
RWTexture2D<float4> windWrite : register(u1);
RWTexture2D<uint> redWrite : register(u2);
RWTexture2D<uint> wetWrite : register(u3);
RWTexture2D<uint> cloudWrite : register(u4);
RWTexture2D<uint> radiantWrite : register(u5);
RWTexture2D<uint> fragmentsWrite : register(u6);
RWTexture2D<unorm float4> colourWrite : register(u7);
RWStructuredBuffer<uint> splatList : register(u7);
RWBuffer<uint> splatArgsWrite : register(u0);
SamplerState bilinear : register(s0);

uint scramble(uint v) {
    v ^= v >> 16; v *= 0x7feb352du; v ^= v >> 15; v *= 0x846ca68bu;
    return v ^ (v >> 16);
}
float nextRandom(inout uint seed) {
    seed = seed*1664525u + 1013904223u;
    return (seed >> 8) * (1./16777216.);
}
float2 perpendicular(float2 v) { return float2(-v.y,v.x); }
float remaining(Grain p) { return saturate(p.life*48./float((p.bits>>8)&255u)); }

// A spark with bit 6 set carries its own colour and material. Burst-only
// shape bits are available for lifetime after emission. See ParticleStyle.
bool accentSpark(uint bits){return (bits&71u)==64u;}
float3 itemColour(uint bits){
    uint c=bits>>16;
    return float3((c>>11)/31.,((c>>5)&63u)/63.,(c&31u)/31.);
}
void launchAccent(Burst b,uint i,float a,float speed,float rise,float flight,
                  out float2 initial,out float3 velocity,out float life){
    uint form=(b.tag>>8)&15u;
    float petals=float((b.tag>>12)&15u);
    float turn=6.2831853, phase=clockTime*3.5;
    bool major=b.spread>=10. && b.power>.7 && form!=7 && form!=8 && form!=9;
    // A second, counter-rotating set of pinpricks breaks up the outline of
    // powerful pickups. Use a subset of the same budget.
    if(major && b.power>=1.0 && (i%5u)==0u){
        form=form==5 || form==6?12:5;
        phase=-phase*.74;
    }
    float tooth=float(i%uint(petals));
    float angle=(tooth+(a-.5)*.25)*turn/petals+phase;
    float2 radial=float2(cos(angle),sin(angle));
    float2 tangent=perpendicular(radial);
    float2 axis=b.aim,side=perpendicular(axis);
    float2 ring=float2(cos(a*turn),sin(a*turn));
    initial=b.pos+ring*(rise*1.25);
    velocity=0;
    life=.28+flight*.36;
    if(form==0){ // lobbed crown with alternating high and low arcs
        initial+=radial*b.spread*.45;
        velocity=float3(radial*(37.+speed*56.),65.+rise*55.);
    }else if(form==1){ // two entwined streams
        float phi=speed*5.+phase+(i&1u)*3.14159;
        initial+=float2(cos(phi)*b.spread,-speed*6.);
        velocity=float3(-sin(phi)*64.,cos(phi)*12.,46.+speed*82.);
    }else if(form==2 || form==3){ // broad fan or narrow jet
        float width=form==2?1.08:.21;
        float phi=(a-.5)*2.*width;
        float2 ray=axis*cos(phi)+side*sin(phi);
        velocity=float3(ray*(49.+speed*speed*137.),rise*41.);
        life=.15+flight*(b.spread>5?.42:.17);
    }else if(form==4){ // narrow exhaust, aimed back along the path
        initial+=axis*speed*4.+side*(a-.5)*b.spread;
        velocity=float3(axis*(16.+rise*85.)+side*(a-.5)*32.,5.+speed*23.);
        life=.095+flight*.14;
    }else if(form==5){ // shield ring
        initial+=ring*b.spread*float2(1.,.88);
        velocity=float3(ring*(15.+speed*59.)+perpendicular(ring)*18.,rise*43.);
        life=b.power<.5?.16+flight*.14:life;
    }else if(form==6){ // tangential teeth on a spinning wheel
        initial+=radial*b.spread;
        velocity=float3(tangent*(30.+speed*90.)+radial*32.,rise*28.);
        life=b.power<.5?.12+flight*.16:life;
    }else if(form<=9){ // rail, electric arc and solar column
        float offset=(rise-.5)*(form==9?5.:1.6);
        if(form==8)offset+=sin(speed*43.+phase*5.)*sin(speed*13.)*3.;
        initial=b.pos+axis*(speed*b.spread)+side*offset;
        velocity=float3(side*(a-.5)*(form==9?86.:37.)+axis*12.,rise*23.);
        life=.08+flight*.11;
    }else if(form==10){ // hot coals, frost and bubbling pools
        initial+=ring*b.spread*speed;
        velocity=float3(ring*14.,rise*58.+21.);
        life=.24+flight*.24;
    }else if(form==11){ // ascending curtain
        initial+=float2((a-.5)*b.spread*2.,speed*5.);
        velocity=float3((a-.5)*48.,-speed*26.,31.+rise*105.);
    }else if(form==12){ // starburst
        velocity=float3(radial*(49.+speed*141.),rise*51.);
    }else if(form==13){ // travelling perimeter glints
        float phi=phase*2.1+(i&1u)*3.14159+a*(major?2.21:.98);
        float2 n=float2(cos(phi),sin(phi));
        initial+=n*b.spread*float2(1.,.84);
        velocity=float3(perpendicular(n)*42.+n*14.,rise*23.);
        life=.15+flight*(b.power<.5?.14:.39);
    }else if(form==14){ // corkscrew back toward the core
        initial+=ring*b.spread;
        velocity=float3(perpendicular(ring)*(47.+rise*65.)-ring*34.,24.+speed*67.);
    }else{
        velocity=float3(ring*(38.+speed*speed*156.),rise*81.);
    }
    velocity*=b.power;
}

// Sorted half-open ranges form one dispatch, even for a room full of emitters.
// Each lane owns one slot. No ring entry can be written twice in one step.
groupshared uint batchIndex;
[numthreads(128,1,1)]
void emitFine(uint group:SV_GroupID, uint lane:SV_GroupIndex) {
    if(lane==0) {
        uint lo=0,hi=burstCount;
        while(lo+1<hi) {
            uint mid=(lo+hi)>>1;
            if(bursts[mid].groupStart<=group)lo=mid;else hi=mid;
        }
        batchIndex=lo;
    }
    GroupMemoryBarrierWithGroupSync();
    Burst b=bursts[batchIndex];
    uint i=(group-b.groupStart)*128+lane;
    if(i>=b.count || b.first+i>=capacity)return;
    uint seed=scramble(i^b.seed);
    uint family=b.tag&7;
    float a=nextRandom(seed), speed=nextRandom(seed), rise=nextRandom(seed);
    float angle=a*6.2831853;
    // A few correlated jets per impact, with independent variation inside
    // each jet. Tangent scatter prevents a regular radial spoke pattern.
    if(family==SPARK || family==CHIP || family==BLOOD) {
        float jet=(float(scramble((i%13)^b.seed)>>8)/16777216.)*6.2831853;
        angle=lerp(angle,jet+(a-.5)*.24,(i&3u)!=0 ? 1. : 0.);
    }
    float2 ray=float2(cos(angle),sin(angle));
    float2 v=ray+b.aim;
    float2 initial=b.pos+ray*(nextRandom(seed)*b.spread);
    float h=b.height+nextRandom(seed)*2.;
    float flight=nextRandom(seed), life=1;
    float3 velocity=0;
    bool accent=accentSpark(b.tag);
    if(accent){
        launchAccent(b,i,a,speed,rise,flight,initial,velocity,life);
    }else if(family==SPARK) {
        velocity=float3(v*(42+speed*speed*288),12+rise*122)*b.power;
        life=.26+flight*.81;
    } else if(family==BLOOD) {
        velocity=float3(v*(8+speed*speed*87),8+rise*68)*b.power;
        life=.62+flight*1.05;
    } else if(family==CHIP) {
        velocity=float3(v*(17+speed*126),32+rise*118)*b.power;
        life=1.08+flight*1.46;
    } else if(family==SMOKE) {
        velocity=float3(v*(7+speed*64),5+rise*38)*b.power;
        life=.62+flight*1.36;
    } else if(family==DUST) {
        velocity=float3(v*(10+speed*96),6+rise*49)*b.power;
        life=.62+flight*1.63;
    } else if(family==LIQUID) {
        velocity=float3(v*(14+speed*66),6+rise*38)*b.power;
        life=1.38+flight*2.4;
    } else if(b.tag&CELEBRATE) {
        // Falling foil, staggered along the height of the studio.
        initial=lerp(deck.xy,deck.zw,float2(a,speed));
        h=initial.y-deck.y+rise*85;
        velocity=float3(ray*18,-20-flight*22);
        life=2.65+flight*2.5;
    } else {
        velocity=float3(v*(26+speed*78),16+rise*76)*b.power;
        life=.55+flight*1.19;
    }
    // Impacts can originate on the wall beyond the playable deck. Deflect
    // the cone back into the arena while preserving the point of emission.
    float2 inward=sign(clamp(b.pos,deck.xy+1.,deck.zw-1.)-b.pos);
    if(any(inward) && (accent || !(b.tag&CELEBRATE))){
        float2 rebound=abs(velocity.xy)*.78+length(velocity.xy)*(.17+.44*rise);
        velocity.xy=lerp(velocity.xy,inward*rebound,abs(inward));
        h+=min(18.,length(clamp(initial,deck.xy,deck.zw)-initial)*.64);
    }
    Grain p;
    p.pos=float3(initial+float2(0,h),h);
    p.vel=velocity;
    uint ticks=uint(round(life*48));
    p.life=ticks/48.;
    p.bits=(b.tag&255u)|NEWBORN|(ticks<<8)|((accent?b.tag:seed)&0xffff0000u);
    bank[b.first+i]=p;
}

// Native grid pressure and wake field. The previous step's liquid mass
// supplies a repulsive pressure gradient. Smoke velocity and ground ripples
// come from the existing half-resolution fluid passes.
float pressure(int2 p) {
    float m=float(wetMass.Load(int3(p,0)) + redMass.Load(int3(p,0)))*massScale;
    return m/(480.+m);
}
[numthreads(8,8,1)]
void buildWind(uint3 id:SV_DispatchThreadID) {
    if(id.x==0 && id.y==0)splatList[0]=0u;
    if(any(id.xy>=size))return;
    float2 p=id.xy+.5;
    int2 cell=int2(id.xy)-int2(shift);
    float2 uv=p/float2(size);
    float3 flow=smokeFlow.SampleLevel(bilinear,uv,0).xyz;
    float2 air=clamp(flow.xy,-80.,80.)*.28;
    float2 eddy=p*.085+clockTime*float2(.78,-.87);
    air+=float2(sin(eddy.y),-cos(eddy.x))*5.;
    float lift=clamp(flow.z*15.,0.,24.);
    [loop]for(uint j=0;j<impulseCount;++j) {
        float4 q=impulses[j];
        float2 d=p-q.xy;
        float d2=dot(d,d);
        float fall=saturate(1.-d2/(q.z*q.z));
        float kick=q.w*fall*fall;
        air+=d*rsqrt(4.+d2)*kick;
        lift+=kick*.27;
    }
    float2 pressureForce=float2(pressure(cell-int2(1,0))-pressure(cell+int2(1,0)),
                               pressure(cell-int2(0,1))-pressure(cell+int2(0,1)));
    float wave=ripple.SampleLevel(bilinear,uv,0).y;
    float4 field=float4(clamp(air,-154.,154.),pressureForce*54.+wave*12.);
    // A blocked cell reverses horizontal motion. Height is handled by stepFine.
    [loop]for(uint i=0;i<solidCount;++i) {
        float4 rect=solids[i];
        if(all(p>=rect.xy) && all(p<rect.zw)){field.z=-1024.;break;}
    }
    // Velocity is in xy, floor pressure in zw. Vertical buoyancy follows
    // the strength of the horizontal eddies and impulses.
    field.y-=min(18.,lift)*.35;
    windWrite[id.xy]=field;
}

// Step reuses the wind and splat UAV slots. Airborne droplets never
// contribute to the liquid pressure on the deck.
RWTexture2D<uint> sprayWrite : register(u1);
RWTexture2D<uint> glintWrite : register(u6);
groupshared uint gsSplatCount;
groupshared uint gsSplatBase;
[numthreads(128,1,1)]
void stepFine(uint index:SV_DispatchThreadID, uint lane:SV_GroupIndex) {
    if(lane==0)gsSplatCount=0u;
    GroupMemoryBarrierWithGroupSync();
    bool eligible=false;
    uint localOff=0u;
    if(index<capacity) {
        Grain p=bank[index];
        if(p.life>0) {
            uint k=p.bits&7;
            bool born=(p.bits&NEWBORN)!=0;
            p.bits&=~NEWBORN;
            bool accent=accentSpark(p.bits);
            uint material=(p.bits>>3)&7;
            float rnd=(accent?scramble(index^p.bits)>>16:p.bits>>16)/65536.;
            float elapsed=born?min(.014,dt)*rnd:dt;
            p.life-=elapsed;
            if(p.life<=0 || (families&(1u<<k))==0){
                p.life=0;bank[index]=p;
            }else{
                if(!born)p.pos.xy+=shift;
                float2 prev=p.pos.xy;
                float2 uv=(p.pos.xy-float2(0,p.pos.z))/float2(size);
                bool gas=k==SMOKE || k==DUST;
                bool liquid=k==LIQUID || k==BLOOD;
                bool foil=k==FOIL;
                float4 field=wind.SampleLevel(bilinear,saturate(uv),0);
                float2 air=field.xy;
                float kick=max(0.,length(air)-16.);
                float t=clockTime+rnd*37.;
                // Semi-implicit motion with bounded substeps for missed presentations.
                uint steps=clamp((uint)ceil(elapsed*45.),1u,8u);
                float h=elapsed/float(steps);
                [loop]for(uint n=0;n<steps;n++){
                    if(gas || foil){
                        float drag=foil?2.4:k==SMOKE?3.1:2.2;
                        float swirl=sin(t*6.+p.pos.z*.16);
                        float2 drift=air+float2(swirl,cos(t*5.))*float2(foil?24.:9.,6.);
                        p.vel.xy=lerp(p.vel.xy,drift,saturate(h*drag));
                        float buoyancy=k==SMOKE?19.:foil?-51.:-4.;
                        p.vel.z=lerp(p.vel.z,buoyancy+kick*.42+swirl*7.,saturate(h*(foil?1.35:2.)));
                    }else{
                        float drag=k==SPARK?.010:k==CHIP?.004:.007;
                        p.vel/=1.+drag*length(p.vel)*h;
                        if(accent){
                            // Fire floats, frost tumbles, arcs kick sideways and viscous
                            // droplets fall hard. Material order matches EffectElement-1.
                            float gravity=material==0?38.:material==1?116.:material==3?316.:material==7?254.:164.;
                            p.vel.z-=h*gravity;
                            if(material==0)p.vel.xy+=h*(air*.62+float2(28.*sin(t*11.),0));
                            if(material==2 || material==5){
                                float bend=material==2?sin(t*71.)*13.:sin(t*8.)*5.;
                                p.vel.xy+=perpendicular(p.vel.xy)*h*bend;
                            }
                        }else p.vel.z-=h*(k==SPARK?222.:k==CHIP?242.:275.);
                        if(liquid && p.pos.z<.55){
                            float2 slope=wind.Load(int3(int2(p.pos.xy),0)).zw;
                            if(slope.x>-100.)p.vel.xy+=slope*h*4.2;
                            p.vel.xy*=1./(1.+h*(k==BLOOD?17.:10.));
                        }
                        if(!born && kick>0.){
                            p.vel.xy+=air*h*(liquid?4.6:2.5);
                            p.vel.z+=kick*h*(liquid?3.4:1.6);
                        }
                    }
                    p.pos+=p.vel*h;
                    if(p.pos.z<0.){
                        p.pos.z=0.;
                        float restitution=k==CHIP?.52:k==SPARK?.4:liquid?.10:0.;
                        p.vel.z=abs(p.vel.z)>9.?abs(p.vel.z)*restitution:0.;
                        p.vel.xy*=liquid?.85:gas?.94:.75;
                    }
                    // Airborne debris can fly over the bevel. Only reflect motion into
                    // a wall, never motion away from it as the particle falls.
                    float ledge=min(24.,p.pos.z*1.6);
                    float2 lo=deck.xy-ledge,hi=deck.zw+ledge;
                    if((p.pos.x<lo.x && p.vel.x<0) || (p.pos.x>hi.x && p.vel.x>0))p.vel.x*=(-.46);
                    if((p.pos.y<lo.y && p.vel.y<0) || (p.pos.y>hi.y && p.vel.y>0))p.vel.y*=(-.46);
                    p.pos.xy=clamp(p.pos.xy,lo,hi);
                }
                if(p.pos.z<5 && wind.Load(int3(int2(p.pos.xy),0)).z<-100.){
                    p.pos.xy=prev;p.vel.xy*=-.46;
                }
                bank[index]=p;
                if(k!=SMOKE){
                    uint sseed=scramble(index^(p.bits>>16));
                    float chance=accent?.093:k==SPARK?.033:k==CHIP?.021:k==DUST?.009:
                                 k==BLOOD?.020:k==LIQUID?.009:(p.bits&CELEBRATE)?.016:.023;
                    if(float(sseed&65535u)<=chance*65536.*massScale){
                        eligible=true;
                        InterlockedAdd(gsSplatCount,1u,localOff);
                    }
                }
                float2 screen=p.pos.xy-float2(0,p.pos.z);
                if(!any(screen<0.) && !any(screen>=float2(size))){
                    uint2 at=uint2(screen);
                    float fade=saturate(p.life*3.3);
                    if(liquid && p.pos.z<.6){
                        if(k==BLOOD)InterlockedAdd(redWrite[at],uint(fade*64.));
                        else InterlockedAdd(wetWrite[at],uint(fade*64.));
                    }else if(gas)InterlockedAdd(cloudWrite[at],uint(fade*(k==SMOKE?38.:8.)));
                    else if(accent)InterlockedAdd(glintWrite[at],uint(remaining(p)*fade*24.));
                    else if(k==SPARK)InterlockedAdd(radiantWrite[at],uint(remaining(p)*fade*38.));
                    else if(k==BLOOD)InterlockedAdd(sprayWrite[at],uint(fade*26.));
                    else{
                        float shine=k==FOIL?18.:k==LIQUID?22.:6.;
                        InterlockedAdd(glintWrite[at],uint(fade*shine*(.3+1.4*rnd)));
                    }
                }
            }
        }
    }
    GroupMemoryBarrierWithGroupSync();
    if(lane==0 && gsSplatCount>0u)InterlockedAdd(splatList[0],gsSplatCount,gsSplatBase);
    GroupMemoryBarrierWithGroupSync();
    if(eligible){
        uint dst=gsSplatBase+localOff;
        if(dst<capacity)splatList[1u+dst]=index;
    }
}

// All six density fields use sums, never last-writer wins. Convert to
// optical thickness once per cell, with a hard cap for stacked emitters.
float4 massAt(int2 p){
    return float4(redMass.Load(int3(p,0)),wetMass.Load(int3(p,0)),
                  cloudMass.Load(int3(p,0)),radiantMass.Load(int3(p,0)))*massScale;
}
Texture2D<uint> sprayMass : register(t1);
Texture2D<uint> glintMass : register(t2);
float2 suspended(int2 p){
    return float2(sprayMass.Load(int3(p,0)),glintMass.Load(int3(p,0)))*massScale;
}
[numthreads(8,8,1)]
void shadeMist(uint3 id:SV_DispatchThreadID) {
    if(id.x==0 && id.y==0){
        uint cnt=min(splatListRead[0],capacity);
        splatArgsWrite[0]=(cnt+127u)/128u;
        splatArgsWrite[1]=1u;
        splatArgsWrite[2]=1u;
    }
    if(any(id.xy>=size))return;
    int2 p=int2(id.xy);
    float4 c=massAt(p),l=massAt(p-int2(1,0)),r=massAt(p+int2(1,0));
    float4 u=massAt(p-int2(0,1)),d=massAt(p+int2(0,1));
    float4 m=c*.36+(l+r+u+d)*.16;
    float2 flecks=suspended(p)*.52+(suspended(p-int2(1,0))+suspended(p+int2(1,0))+
                                  suspended(p-int2(0,1))+suspended(p+int2(0,1)))*.12;
    if(!any(m) && !any(flecks)){colourWrite[p]=0;return;}
    float2 delta=(l.xy+u.xy)-(r.xy+d.xy);
    float3 scene=ambience.rgb;
    [loop]for(uint j=0;j<lightCount;++j) {
        float2 q=lights[j].xy-p;
        float a=saturate(1.-dot(q,q)*lights[j].z);
        scene+=colours[j].rgb*(a*a*lights[j].w);
    }
    float3 density=1.-exp2(-m.xyz*float3(.00135,.00094,.00050));
    float heat=1.-exp2(-m.w*.00165);
    float sheen=saturate((delta.x+delta.y)/560.);
    float3 wet=lerp(float3(.014,.014,.017),float3(.46,.012,.016),m.x/max(1.,m.x+m.y));
    float3 film=wet*min(scene+.46,1.25)+sheen*sheen*scene*.58;
    float a=min(.40,density.x*.44+density.y*.26);
    float3 rgb=film*a;
    float haze=density.z*.23;
    float3 scatter=float3(.31,.31,.33)*scene+float3(1.,.37,.08)*heat;
    rgb=rgb*(1.-haze)+scatter*haze;
    a+=haze*(1.-a);
    // Aggregate even subpixel droplets and fragments. A grazing highlight
    // changes from cool metal to copper as a wave of hot sparks passes.
    float2 veil=1.-exp2(-flecks*float2(.0023,.0029));
    float spray=veil.x*.155;
    rgb=lerp(rgb,float3(.46,.011,.015)*min(1.35,scene+.57),spray);
    a+=spray*(1.-a);
    float shine=veil.y*((flags&1)?.05:.115);
    rgb+=lerp(float3(.58,.60,.64)*scene,float3(1.,.46,.08),heat)*shine;
    a+=shine*.32;
    float glow=heat*((flags&1)?.08:.24);
    rgb+=float3(1.,.42,.078)*glow;
    colourWrite[p]=float4(rgb,a+glow*.30);
}


// Occlusion-independent order: a subpixel can carry at most one bright
// fleck. Opacity occupies the high byte so the most visible sample wins.
void fleck(int2 q,float3 colour,float alpha){
    if(any(q<0) || any(q>=int2(size)*3) || alpha<.012)return;
    uint4 a=uint4(saturate(float4(colour,alpha))*255.+.5);
    InterlockedMax(fragmentsWrite[q],(a.w<<24)|(a.x<<16)|(a.y<<8)|a.z);
}
float3 tintOf(uint style) {
    if(style==2)return float3(.19,.80,1.);
    if(style==4)return float3(1.,.55,.16);
    if(style==6)return float3(.46,1.,.12);
    if(style==7)return float3(.55,.96,1.);
    if(style==5)return float3(1.,.79,.16);
    return float3(1.,.36,.045);
}
[numthreads(128,1,1)]
void splatFine(uint tid:SV_DispatchThreadID) {
    uint count=min(splatListRead[0],capacity);
    if(tid>=count)return;
    uint index=splatListRead[1u+tid];
    if(index>=capacity)return;
    Grain p=bank[index];
    uint k=p.bits&7;
    if(p.life<=0 || k==SMOKE || !(families&(1u<<k)))return;
    uint seed=scramble(index^(p.bits>>16));
    // Eligibility was pre-filtered in stepFine with the identical chance test.
    bool accent=accentSpark(p.bits);
    float life=remaining(p);
    float rnd=(seed>>16)/65536.;
    float2 velocity=p.vel.xy-float2(0,p.vel.z);
    float2 xy=p.pos.xy-float2(0,p.pos.z)-velocity*min(lag,max(0.,float((p.bits>>8)&255)/48.-p.life));
    if(any(xy<=0.) || any(xy>=float2(size)))return;
    int2 q=int2(floor(xy*3.));
    float fade=saturate(p.life*(accent?11.:4.));
    float flightTime=float((p.bits>>8)&255)/48.-p.life;
    float rot=flightTime*(4.+rnd*12.)+index%29;
    float2 axis=float2(cos(rot),sin(rot));
    float sparkle=abs(axis.x);
    float3 tint=tintOf((p.bits>>3)&7u);
    float3 col;
    float strength;
    float speed=length(velocity);
    if(accent){
        tint=itemColour(p.bits);
        tint/=max(.56,max(tint.r,max(tint.g,tint.b)));
        uint material=(p.bits>>3)&7u;
        float2 dir=velocity/max(.01,speed);
        float glint=pow(sparkle,8.)*smoothstep(.68,.98,rnd);
        float3 edge=lerp(tint,float3(1.,.99,.92),saturate(.11*life+glint*.72));
        float intensity=fade*(.57+.4*life);
        int span=clamp(int(speed*(material==2?.071:.048)),1,9);
        if(material==1 || material==4)span=min(span,4);
        [loop]for(int j=0;j<span;++j){
            float a=1.-float(j)/span;
            float2 pt=dir*j;
            if(material==2)pt+=perpendicular(dir)*sin(j*1.7)*1.34;
            fleck(q-int2(round(pt)),lerp(tint*.64,edge,a),intensity*a);
        }
        if((material==1 || material==4 || material==5) && glint>.21){
            float fl=glint*intensity;
            fleck(q+int2(1,0),tint,fl);fleck(q-int2(1,0),tint,fl);
            fleck(q+int2(0,1),tint,fl);fleck(q-int2(0,1),tint,fl);
        }else if(material==3 || material==7){
            fleck(q+int2(0,1),tint*.79,intensity*.64);
        }
    }else if(k==SPARK || k==BLOOD || k==LIQUID){
        bool hot=k==SPARK;
        if(hot){
            float heat=life*life;
            float flare=smoothstep(.79,.99,rnd)*smoothstep(45.,185.,speed);
            col=lerp(tint*(.86+.48*life),float3(1.,.98,.76),heat*.84);
            strength=fade*(.32+.64*life)*(.68+.32*sparkle);
            if(flare>.05){
                // Very fast ejecta get a pinprick of white and a coloured corona.
                // The fringe stays within one native pixel of the trajectory.
                col=lerp(col,float3(1.,.99,.93),flare);
                float glow=flare*fade*.43;
                fleck(q+int2(1,0),tint,glow);fleck(q-int2(1,0),tint,glow);
                fleck(q+int2(0,1),tint,glow);fleck(q-int2(0,1),tint,glow);
            }
        }else{
            if(p.pos.z<.6)return;
            // Machines bleed black oil; it shows by the light it catches as it turns.
            col=k==BLOOD?lerp(float3(.30,.006,.010),float3(.80,.050,.030),rnd):
                        lerp(float3(.016,.016,.019),float3(.50,.50,.52),pow(sparkle,9.));
            strength=fade*(k==BLOOD?.72:.39);
        }
        int lengthPx=clamp(int(speed*(hot?.069:.030)),1,hot?15:5);
        float2 dir=velocity/max(.01,speed);
        [loop]for(int j=0;j<lengthPx;++j){
            float a=1.-float(j)/lengthPx;
            fleck(q-int2(round(dir*j)),hot?lerp(tint*.8,col,a):col*(.48+.52*a),strength*a);
        }
        if(hot && rnd>.86 && life>.54)fleck(q+int2(0,1),tint,strength*.45);
    }else if(k==CHIP || k==FOIL){
        bool show=k==FOIL && (p.bits&CELEBRATE)!=0;
        if(show){
            col=rnd<.25?float3(.14,.95,1.):rnd<.50?float3(1.,.21,.56):rnd<.76?float3(1.,.79,.16):float3(.55,.42,1.);
        }else if(k==FOIL)col=tint;
        else if(((p.bits>>3)&7u)==1u){
            // Dark torn material with occasional pale edges, distinct from steel.
            col=lerp(float3(.24,.012,.018),rnd>.89?float3(.98,.73,.43):float3(.84,.085,.04),sparkle);
        }else{
            float3 edge=((p.bits>>3)&7u)==2u?float3(.86,.87,.90):float3(1.,.48,.09);
            col=lerp(float3(.13,.13,.14),lerp(float3(.52,.54,.57),edge,life),sparkle);
        }
        strength=fade*(.28+.57*sparkle)*(show?1.:.78);
        if(k==CHIP)strength*=.35+.65*saturate(p.pos.z*.25);
        int span=show?3:k==CHIP?2:1;
        [loop]for(int j=-span;j<=span;++j) {
            int2 at=q+int2(round(axis*j));
            fleck(at,col,strength);
            if(sparkle>.58)fleck(at+int2(round(perpendicular(axis))),col*.56,strength*.76);
        }
        if(k==CHIP && p.pos.z>1.)fleck(int2(3.*(xy+p.pos.z*float2(.17,1.))),0,fade*.24);
    }else{
        fleck(q,ambience.rgb*1.45,fade*(.09+.22*sparkle));
    }
}
float4 unpackFleck(int2 p){
    uint c=fragments.Load(int3(p,0));
    float a=float(c>>24)/255.;
    return float4(float3((c>>16)&255,(c>>8)&255,c&255)*(a/255.),a);
}
[numthreads(8,8,1)]
void resolveFine(uint3 id:SV_DispatchThreadID) {
    if(any(id.xy>=size*3))return;
    int2 at=int2(id.xy);
    float4 c=unpackFleck(at);
    float4 n=unpackFleck(at+int2(1,0))+unpackFleck(at-int2(1,0))+
             unpackFleck(at+int2(0,1))+unpackFleck(at-int2(0,1));
    // Soft fringe in a one-third-native-pixel radius. Keep a crisp centre.
    colourWrite[at]=(c+n*.18)*((flags&1)?.53:.90);
}

// Explicit diagnostic only. Count actual live GPU records and those moving
// above a small threshold. The normal rendering path never maps this buffer.
RWStructuredBuffer<uint> counts : register(u1);
groupshared uint localCounts[15];
[numthreads(128,1,1)]
void countFine(uint i:SV_DispatchThreadID,uint lane:SV_GroupIndex){
    if(lane<15)localCounts[lane]=0;
    GroupMemoryBarrierWithGroupSync();
    if(i<capacity){
        Grain p=bank[i];
        if(!isfinite(p.life))InterlockedAdd(localCounts[14],1);
        else if(p.life>0){
            uint k=p.bits&7;
            if(k>=7 || !all(isfinite(p.pos)) || !all(isfinite(p.vel)))
                InterlockedAdd(localCounts[14],1);
            else{
                InterlockedAdd(localCounts[k],1);
                if(dot(p.vel,p.vel)>.01)InterlockedAdd(localCounts[k+7],1);
            }
        }
    }
    GroupMemoryBarrierWithGroupSync();
    if(lane<15){uint total=localCounts[lane];if(total)InterlockedAdd(counts[lane],total);}
}
