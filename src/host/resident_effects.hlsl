
struct Particle { float4 shape; float4 color; float4 phase; };
// Particle pool: 0..959 general (sparks, smoke, gore), 960..1023 group 1, 1024..1055
// blast lights, 1056..1183 brass, 1184..1695 player bursts, 1696..3743 fire bank
// (fireballs, ground fires, flames and igniter embers) so sparks can never evict a
// burning fire, 3744..5791 blood and flesh of the full-resolution layers, which no blast can
// cut off in mid-air (never binned). Per-tile bins (TileWords uints): region masks at 0/33/55/56, slot
// words at 1/34/57/89, sprite-effect overlays at 54. gpu_resident.cpp matches.
static const uint PoolSlots=5792,TileWords=121,FireBase=1696,FireCapacity=2048,GoreBase=3744,GoreCapacity=2048;
uint binMaskWord(uint r){return r==0?0:r==1?33:r==2?55:56;}
uint binSlotWords(uint r){return r==0?1:r==1?34:r==2?57:89;}
uint binSlotBase(uint r){return r==0?0:r==1?1056:r==2?1696:2720;}
cbuffer Params : register(b0) {
 uint width,height,casterCount,fixtureCount;
 uint tracing,tileWidth,sourceMode,pixelCoverage;
 float dt; uint resetPool,mask,spawnCount; float4 spawnData[1024];
 int2 floorOrigin, cameraShift;float brassDt;uint clearBrass,foregroundCount,hudCount;
 float4 foreground[96];float4 fixtures[20];float4 casters[840];float4 hud[420];float4 bounds,gates,solids[420];uint tick,flowCount;uint visualLevels,roomMood;float4 vent,flowEvents[64];float4 floorRect;int4 hudBanks[105];
 float4 cinemaFloor,cinemaGrade,cinemaBoss,cinemaDeath;float cinemaPulse;uint cinemaQuality,cinemaMood,cinemaPad;
 float4 oldFloor,oldGrade,oldBoss,oldDeath;float oldPulse;uint oldQuality,oldMood,oldPad;
 // particleLag: seconds a re-composite between game frames draws moving
 // particles behind their simulated position (uncapped smooth motion).
 uint floorPan;float particleLag;uint fullResFx,floorPanPadding; // fullResFx: fx_layers.hpp draws gore, fire, sparks and brass
 float4 recesses[32];uint recessCount;uint doorLeft,doorRight,doorPadding;
 // Between game frames: where each caster's sprite is drawn relative to its
 // newest position (pixels), so its contact shadow glides with it.
 float4 casterLag[420];
 float4 fixtureDir[10];
 float4 fixtureInner[3];
 float4 studioAim; // player or exit prize xy, room clear (1 current room, 2 the room scrolling away), accessibility flags
};
cbuffer CombatParams : register(b2) { uint combatCount,combatTileWidth,combatTileCapacity,combatPadding; };
cbuffer SubframeParams : register(b3) { float subParticleLag; uint backPass; uint2 subPad; };
cbuffer GiLevelParams : register(b4) { uint giCascadeLevel; uint3 giCascadeLevelPad; };
// Room light of the native-grid picture (lightPools): the authored lamp rig as GpuLight
// rows, current room first, then the room scrolling away. gpu_resident.cpp matches.
cbuffer PoolParams : register(b5) {
 uint poolLamps,poolAllLamps;float poolAmount,poolPad;
 float4 poolAmbient[2],poolScale[2],poolBalance[2];
 float4 poolLamp[320];
};
Texture2D<float4> roomPools : register(t29);
RWTexture2D<float4> poolOut : register(u0);
struct CombatGlyph { float x,y,dx,dy,strength;uint kind,family,color; };
StructuredBuffer<CombatGlyph> combatGlyphs : register(t16);
StructuredBuffer<uint> combatTileGlyphs : register(t17);
Texture2D<uint> motionTags : register(t22);
Texture2D<uint> restingBrass : register(t8);
Texture2D<uint> restingBodies : register(t14);
Texture2D<uint> source : register(t0);
StructuredBuffer<uint> tiles : register(t2);
struct State {float4 pos;float4 vel;float4 color;float4 misc;};
#include "fx_tables.hlsli"
// Where a particle is drawn: between game frames, airborne particles that the
// integrator moves by their velocity are drawn where they were particleLag
// seconds ago, so they glide at the display rate. Kinds with their own
// motion data, resting pieces and every game-frame composite are unchanged.
float3 drawnPosition(State s){
 uint k=(uint)s.misc.x;
 if(subParticleLag<=0 || s.pos.z<0 || k==6 || k==7 || (k==10 && s.color.z<.5) || k==15 || k==18 || k==19 || k==20)return s.pos.xyz;
 float3 p=s.pos.xyz-s.vel.xyz*subParticleLag;
 p.z=max(p.z,0);
 return p;
}
StructuredBuffer<State> states : register(t3);
StructuredBuffer<float4> lights : register(t4);
RWTexture2D<float4> lighting : register(u0);
RWTexture2D<float4> outputHdr : register(u0);
RWTexture2D<uint> outputImage : register(u1);
RWTexture2D<float4> filmLight : register(u2); // what the stain film is lit by (rgb) and how much of it shows (a)
Texture2D<float4> dxrLight : register(t15);
Texture2D<float4> dxrDenoised : register(t25);
Texture2D<float4> dxrSpecDenoised : register(t26);
Texture2D<float4> surfaceMap : register(t27);
Texture2D<float2> rippleField : register(t28);
Texture2D<uint> shadows : register(t9);
RWTexture2D<uint> shadowBits : register(u7);
Texture2D<uint> arcade : register(t5);

// Shape in native pixels, indexed by projectile family in both flight and floor passes.
// Muzzle size per player weapon family + 1 (0 = hostile), matching weapon_fx_signatures.
static const float muzzleScale[7]={1.,1.,1.18,.92,1.42,.82,1.10};
// x = half length of the straight wall, y = radius (a capsule ~2-4 px long, ~1 px wide).
static const float2 caseShape[8]={
 float2(.85,.48),float2(.95,.50),float2(1.0,.52),float2(1.25,.74),
 float2(1.15,.58),float2(.95,.56),float2(.60,.50),float2(1.0,.55)
};
static const float3 caseTint[8]={
 float3(.96,.69,.22),float3(.82,.53,.24),float3(.83,.68,.44),float3(.52,.57,.30),
 float3(.69,.72,.74),float3(.67,.42,.25),float3(.46,.68,.74),float3(.66,.48,.40)
};
uint visualLevel(uint index) { return (visualLevels >> (index * 2)) & 3; }
float casingCoverage(float2 delta,float2 axis,uint family){
 float2 shape=caseShape[family];
 float d=length(delta-axis*clamp(dot(delta,axis),-shape.x,shape.x));
 return saturate((shape.y-d)*1.6+.5); // solid core, one anti-aliased edge pixel
}
// Lit cylinder: a moving specular band as the case turns about its own axis,
// a darker open mouth and a rim groove at the primer end.
float casingShade(float2 delta,float2 axis,uint family,float roll){
 float2 shape=caseShape[family];
 float t=dot(delta,axis)/(shape.x+shape.y);
 float s=clamp(dot(delta,float2(-axis.y,axis.x))/max(shape.y,.01),-1.,1.);
 float band=.55*sin(roll);
 float diffuse=.58+.42*sqrt(saturate(1-s*s))*(.75+.25*cos(roll));
 float spec=pow(saturate(1-abs(s-band)*1.35),5)*(.55+.45*cos(roll*.5));
 float shade=diffuse+spec*.75;
 if(t<-.62)shade*=.55;       // open mouth
 else if(t>.70)shade*=.80;   // extractor rim
 return shade;
}
// Room art that stands before the floor: the front wall and its ledge (Machine::front_wall_ink).
bool frontWallAt(int2 p){
 if(!pixelCoverage||sourceMode==3)return false;
 int2 q=p-int2(sourceMode==2?68:0,0);
 int nativeWidth=sourceMode==2?int(width)-137:int(width);
 if(q.x<0||q.x>=nativeWidth||q.y<0||q.y>=int(height))return false;
 return (arcade.Load(int3(q,0))&0x9000u)==0x8000u;
}
bool spritePixel(int2 p,int4 rect,uint bank){
 if(any(p<rect.xy)||any(p>=rect.xy+rect.zw)||any(p<0)||p.x>=int(width)||p.y>=int(height))return false;
 if(sourceMode==0)return true; // flat RGB fixture has no indexed sprite data
 uint pen=arcade.Load(int3(p,0));
 // A HUD palette can also occur in the floor beneath its expanded rectangle.
 // Only displayed sprite pixels belong to that overlay; otherwise the exit
 // arrow protects a dark rectangular strip from lighting across Mutoid's room.
 if(pixelCoverage && !(pen&4096))return false;
 return (pen&4032)==bank && (pen&63)!=0;
}
// HUD rectangles use the same arena-to-output transform as the sprites.
[numthreads(8,8,1)] void markHud(uint3 group:SV_GroupID,uint3 lane:SV_GroupThreadID){
 int4 sprite=int4(hud[group.x]);int4 r=sprite;int shift=sourceMode==2?68:0;r.x+=shift;
 int bank=hudBanks[group.x/4][group.x%4];
 bool backdrop=bank<=-2;
 if(backdrop)bank=-bank-2;
 bool scorePanel=bank>=4096;
 if(scorePanel)bank-=4096;
 // Indexed frames must identify actual HUD ink. A wildcard rectangle can
 // cross a foreground boss and switch its lighting off along a straight edge.
 // Unknown ownership grants no protection; RGB-only fixtures retain bounds.
 if(bank<0 && sourceMode!=0)return;
 // The displayed page trails the live object list during the five-pixel slide.
 // Search the neighbouring positions, then keep only the visible sprite pens.
 if(bank>=0 && sourceMode!=0 && !backdrop){sprite.xy-=16;sprite.zw+=32;r.xy=sprite.xy+int2(shift,0);r.zw=sprite.zw;}
 int2 end=min(r.xy+r.zw,int2(width,height));
 for(int y=max(0,r.y)+lane.y;y<end.y;y+=8)
  for(int x=max(0,r.x)+lane.x;x<end.x;x+=8)
   // Retail monitor/score backplates are background DMA, not sprite coverage.
   // Match only background art or the panel's own visible ink so an actor
   // crossing the rectangle keeps its normal compositing.
   {
    int2 p=int2(x-shift,y);
    uint pen=pixelCoverage ? arcade.Load(int3(p,0)) : 0;
    if(pen&0x4000)continue; // displayed world sprite, even inside a same-palette exit arrow
    if(bank<0 || (scorePanel && backdrop) || (backdrop && !(pen&4096)) || spritePixel(p,sprite,bank))
     InterlockedOr(shadowBits[int2(x,y)],scorePanel?32:8);
   }
}
// One bit per transient light; the visible room fixtures have separate bits.
Texture2D<uint> dynamicShadows : register(t10);
Texture2D<uint> receiverMap : register(t11);
Texture2D<uint> backArcade : register(t7);
RWTexture2D<uint> writeMask : register(u0);

// Native grid: each figure's own drawn silhouette laid on the floor, away from the key
// light the art is painted under (upper left), densest at the boots. Levels 1..8 are
// stored as a bit ladder in bits 8..15 so overlapping figures keep the darkest one.
static const float2 ShadowSlope=float2(.44,.30);
void markShade(int2 q,float level){
 uint n=uint(clamp(round(level),0.,8.));
 if(n && q.x>=0 && q.x<int(width) && q.y>=25 && q.y<int(height) && !frontWallAt(q))InterlockedOr(shadowBits[q],((1u<<n)-1u)<<8);
}
bool castsAt(int2 p,int4 r,int shift){
 if(any(p<r.xy) || any(p>=r.xy+r.zw) || any(p<0) || p.x+shift>=int(width) || p.y>=int(height))return false;
 if(sourceMode==0)return true;
 return (arcade.Load(int3(p,0))&4096)!=0 && !(shadowBits[p+int2(shift,0)]&40u);
}
void castShadow(uint index,uint3 lane,int shift){
 float4 box=casters[index*2],about=casters[index*2+1];
 int4 r=int4(box);
 float2 lag=casterLag[index].xy;
 int2 to=int2(shift,0);
 if(about.w>=6){
  // Flat floor items: a small drop shadow under the drawn icon.
  for(int y=lane.y;y<r.w;y+=8)for(int x=lane.x;x<r.z;x+=8)
   if(castsAt(r.xy+int2(x,y),r,shift))markShade(r.xy+int2(x,y)+to+int2(round(lag+float2(2,2))),6);
  return;
 }
 // The drawn page trails the object list by a pixel or two: widen the box a little and
 // hinge just above the boots, so the shadow always starts under the figure.
 int4 scan=int4(r.x-3,r.y-3,r.z+6,r.w+6);
 float hinge=about.x-1.5,top=hinge-scan.y,low=max(hinge-(scan.y+scan.w),0.);
 int y0=int(floor(low*ShadowSlope.y)),rows=min(int(ceil(top*ShadowSlope.y)),40);
 int cols=scan.z+int(ceil(top*ShadowSlope.x));
 for(int y=y0+int(lane.y);y<rows;y+=8){
  float h=(y+.5)/ShadowSlope.y,fade=8*(1-.55*saturate(h/max(top,1.)));
  for(int x=lane.x;x<cols;x+=8){
   int2 p=int2(floor(float2(scan.x+x+.5-h*ShadowSlope.x,hinge-h)));
   float hits=0;
   [unroll]for(int k=-1;k<=1;++k)hits+=castsAt(p+int2(0,k),scan,shift)?1./3.:0;
   if(hits>0)markShade(int2(round(float2(scan.x+x,hinge+y)+lag))+to,hits*fade);
  }
 }
 // Soft contact under the boots; upper body pieces hinge on another piece's feet.
 if(about.x-(box.y+box.w)>3)return;
 float2 radius=float2(clamp(box.z*.36,4.,30.),clamp(box.w*.06+1.8,2.5,7.));
 int2 reach=int2(ceil(radius));
 for(int cy=lane.y;cy<=reach.y*2;cy+=8)for(int cx=lane.x;cx<=reach.x*2;cx+=8){
  float2 d=(float2(cx,cy)-reach)/radius;
  float near=1-dot(d,d);
  if(near>0)markShade(int2(round(float2(box.x+box.z*.5+cx-reach.x+1,about.x-1+cy-reach.y)+lag))+to,near*9);
 }
}
[numthreads(8,8,1)] void markReceiver(uint3 group:SV_GroupID,uint3 lane:SV_GroupThreadID){
 int4 r=int4(casters[group.x*2]);
 int bank=int(casters[group.x*2+1].y);
 float foot=casters[group.x*2+1].x;
 uint playerId=uint(round(casters[group.x*2+1].z));
 int shift=sourceMode==2?68:0;
 // Human player sprites can trail their live object rect by 2-3 px while sprinting;
 // expand the scan rect slightly while staying exact palette-bank & sprite-coverage gated.
 int4 scan=playerId?int4(r.xy-4,r.zw+8):r;
 for(int y=lane.y;y<scan.w;y+=8)for(int x=lane.x;x<scan.z;x+=8){
  int2 p=scan.xy+int2(x,y),q=p+int2(shift,0);
  if(q.y<25 || q.x<0 || q.x>=int(width) || q.y>=int(height))continue;
  if(spritePixel(p,scan,bank) && !(shadowBits[q]&8)){
   if(all(p>=r.xy) && all(p<r.xy+r.zw))InterlockedMax(writeMask[q],group.x+1);
   if(playerId!=0u){
    // Exclude retail checkerboard drop-shadow dots (pen 1 with <=1 4-connected sprite neighbors).
    uint penIdx=sourceMode!=0?(arcade.Load(int3(p,0))&63u):2u;
    bool isShadowDot=false;
    if(penIdx==1u){
     uint n4=(spritePixel(p+int2(-1,0),scan,bank)?1u:0u)+(spritePixel(p+int2(1,0),scan,bank)?1u:0u)+
             (spritePixel(p+int2(0,-1),scan,bank)?1u:0u)+(spritePixel(p+int2(0,1),scan,bank)?1u:0u);
     isShadowDot=n4<=1u;
    }
    if(!isShadowDot){
     if(playerId==1u)InterlockedOr(shadowBits[q],64u);
     else if(playerId==2u)InterlockedOr(shadowBits[q],128u);
    }
   }
  }
 }
 uint level=visualLevel(2);
 if(level && (mask&(1u<<30))){castShadow(group.x,lane,shift);return;}
 if(level){
  // Floor items (material 6 icon, 7 mine) lie flat: a thin occlusion ring
  // centred under the item, not an ellipse hanging off its bottom edge.
  bool flat=casters[group.x*2+1].w>=6;
  int grow=1+int(level)/2;
  int radius=flat?max(2,r.z/2+grow):max(4,int(r.z*(.09+.025*level)));
  int depth=flat?max(1,r.w/2+grow):max(1,2+int(level));
  float centre=flat?r.y+r.w*.5+.5:foot;
  for(int y=lane.y;y<depth*2+1;y+=8)
   for(int x=lane.x;x<radius*2+1;x+=8){
    float2 delta=float2(x-radius,y-depth);
    if(dot(delta/float2(radius,depth),delta/float2(radius,depth))>1)continue;
    int2 q=int2(round(r.x+r.z*.5+delta.x+shift+casterLag[group.x].x),round(centre+delta.y+casterLag[group.x].y));
    if(q.x>=0&&q.x<int(width)&&q.y>=25&&q.y<int(height))InterlockedOr(shadowBits[q],16);
   }
 }
}
Texture2D<uint> stains : register(t12);
Texture2D<float4> smokeField : register(t13);
SamplerState smokeSampler : register(s0);
uint originalPixel(uint2 pos);
float lum(uint c){return dot(float3((c>>16)&255,(c>>8)&255,c&255),float3(.25,.55,.20))/255.;}
float wetness(uint mark){return mark?saturate(1-float(((tick&1048575)-(mark>>12))&1048575)/520.):0.;}
float stainAge(uint mark){return float(((tick&1048575)-(mark>>12))&1048575);}
// Boots still lift pigment from a pool that has only skinned over (about 25 s).
float tacky(uint mark){return mark?saturate(1-stainAge(mark)/1400.):0.;}
bool bloodType(uint type){return type==0 || type==2 || type==3;}
float hash(float2 p) { return frac(sin(dot(p,float2(127.1,311.7)))*43758.5453); }
float noise(float2 p) {
 float2 i=floor(p),f=frac(p);f=f*f*(3-2*f);
 return lerp(lerp(hash(i),hash(i+float2(1,0)),f.x),lerp(hash(i+float2(0,1)),hash(i+1),f.x),f.y);
}
static const float BlastSize=.60;   // kBlastSize in enhance.hpp
// Explosion styles: 0 high explosive, 1 thermobaric, 2 plasma, 3 thermite,
// 4 annihilation, 5 toroidal, 6 toxic acid, 7 arctic cryo. Colour comes from temperature/element.
float3 blackbody(float t){
 t=saturate(t);
 // Deep crimson ember -> rich fiery orange -> molten gold -> searing lemon-white core (blue only at true white-hot peak).
 return float3(saturate(t*2.95),pow(saturate(t*2.18-.36),1.32),pow(saturate(t*2.90-1.92),1.45));
}
float3 explosionRamp(uint style,float t){
 if(style==2 || style==4){
  // Ionised gas: violet recombination fringe, cyan shell, white core.
  float3 c=lerp(float3(.30,.08,.65),float3(.25,.75,1),saturate(t*2));
  return lerp(c,float3(1,1,1),saturate(t*2-1))*saturate(t*3);
 }
 if(style==6){
  // Toxic acid / bio-venom: deep emerald fringe, neon radioactive lime shell, hot pale-green core.
  float3 c=lerp(float3(.08,.36,.04),float3(.34,.96,.18),saturate(t*2));
  return lerp(c,float3(.94,1.,.76),saturate(t*2-1))*saturate(t*3);
 }
 if(style==7){
  // Arctic cryo / frost: deep glacier sapphire fringe, crisp ice-cyan shell, blinding snow-white core.
  float3 c=lerp(float3(.06,.26,.70),float3(.36,.90,1.),saturate(t*2));
  return lerp(c,float3(.96,.99,1.),saturate(t*2-1))*saturate(t*3);
 }
 float3 c=blackbody(t);
 return style==3?lerp(c,float3(1,1,.92)*saturate(t*2),.08):c; // slightly whiter thermite
}
float fbm3(float2 q){return noise(q)*.5+noise(q*2.03+17.1)*.3+noise(q*4.1+41.7)*.2;}
// Blast fire tag for the display pass (top byte of outputImage): how hot this
// pixel's flame is, so the output-resolution pass can re-render it finely.
static float blastHeat=0;
// 1 without ray tracing; lower when DXR lights already light the floor around
// blasts and fires (their in-shader floor glow would otherwise double it).
static float fxFloorLight=1;
// One procedural fireball. extent bounds the drawn area; age runs 0..1.
float3 fireball(float3 rgb,float2 delta,float extent,float age,uint style,float seed,float energy,bool sprite,float3 tint){
 float R=extent/2.4;                               // extent also covers the retail flame ball's growth
 float grow=style==1?3.5:style==4?14:style==2?10:style==3?9:7;
 float r=R*(.25+.75*(1-exp(-age*grow)));          // drag-limited expansion
 float2 q=delta/max(r,.5);
 q.y+=age*(style==1?.5:.35);                       // buoyant rise of the hot gas
 float d=length(q);
 if(d>1.75 && !sprite)return rgb;
 float2 dir=q/max(d,.001);
 // Flame tongues: a few ragged jets punch out of the ball early, then fall back.
 float tongue=noise(dir*2.6+seed*5.3+age*1.2);
 tongue=tongue*tongue*tongue*saturate(1-age*1.5)*((style==2 || style==4)?.5:1);
 float flashLen=style==4?.1:style==2?.075:.045;
 float flash=saturate(1-age/flashLen);flash*=flash;
 float3 flashC=(style==2 || style==4)?float3(.8,.9,1):float3(1,.97,.9);
 // The detonation flash is a ragged star, not a flat disk.
 float rays=noise(dir*5.5+seed*9.1);rays*=rays;rays*=rays;
 float flashDisk=saturate(1.6-d*.9)*flash*(.75+rays*1.5);
 // Rolling turbulence: domain-warped noise advected outward with age.
 float2 polar=q*2.2+seed*13.7;
 float warp=noise(polar*1.3-age*1.5);
 float billow=fbm3(polar+warp*1.4-q*age*2.5);
 float shell=d*(1-tongue*.55)-(billow-.5)*(style==1?.75:.55);
 float density=smoothstep(1.02,.62,shell);
 if(style==5)density*=lerp(1,smoothstep(.18,.55,d+(billow-.5)*.3),saturate(age*3));
 if(style==4)density*=lerp(1,smoothstep(.35,.75,d),saturate(age*4));
 // Hot core cooling from the outside in (radiation and mixing with air).
 float cool=style==1?1.1:style==2?2.2:style==3?1.8:style==4?3.:1.5;
 float T=saturate(1.15-shell*.9)*exp(-age*cool*2)*(.85+.3*billow)*energy;
 float fade=1-smoothstep(.62,1,age);
 // Fade every term to zero inside the binned footprint (extent+1 pixels) so
 // the buoyant, billow-distorted ball never reaches a 16-pixel tile edge.
 float window=smoothstep(extent,extent*.7,length(delta));
 float3 base=rgb;
 if(sprite){
  // Re-grade the retail flame pixels to the same blackbody temperatures.
  float lum=dot(rgb,float3(.299,.587,.114));
  bool fiery=(rgb.r>.4 && rgb.r>=rgb.g && rgb.g>=rgb.b*.85 && rgb.r-rgb.b>.2) || lum>.88;
  if(!fiery)return rgb+flashC*flashDisk*window*.6;
  blastHeat=max(blastHeat,window*saturate(.2+.8*lum)*(1-age*.5));
  float boil=fbm3(delta*.3+seed*3.1+float2(age*.7,age*2.4));
  float Ts=saturate(lum*exp(-age*cool*.7)*(.55+.8*boil)*min(energy,1.15));
  base=lerp(rgb,explosionRamp(style,Ts*.92)*1.18+float3(.06,.045,.04)*(1-Ts),.8); // keep the core textured, never flat white
  float crack=saturate(1-abs(fbm3(delta*.45-seed*2.3-float2(0,age*3.))-.5)*9);
  base+=explosionRamp(style,.8)*crack*crack*saturate(Ts*2.2)*saturate(1.1-Ts)*(1-age)*.6;
  base*=1-saturate((.3-lum)*3.5)*saturate(age*1.6)*(1-boil)*.6;  // soot curls at the cooling rim
 }
 float3 emission=explosionRamp(style,T)*density*(1.5+energy*.4);
 if(style==2 || style==4)emission+=float3(.35,.55,1)*saturate(1-abs(d-1.15-age*.6)*6)*(1-age)*.6;
 float2 cell=floor(q*7+seed*31);
 emission+=explosionRamp(style,1)*step(.93,hash(cell+floor(age*18)))*density*saturate(T*3)*(1-age)*.9;
 // Incandescent filaments: bright cracks where fresh fuel rolls through the cooling shell.
 float vein=saturate(1-abs(fbm3(polar*1.6-q*age*3.+7.3)-.5)*7);
 emission+=explosionRamp(style,saturate(T+.3))*vein*vein*density*saturate(T*2.5)*.7;
 // Short soft bloom on the floor around the ball; gone within a few frames.
 emission+=explosionRamp(style,.62)*exp(-d*d*.9)*exp(-age*6)*energy*.3;
 if(!sprite)emission+=explosionRamp(style,.5)*exp(-d*d*.35)*(1-age)*(1-age)*energy*.16;
 emission*=fade*window;
 if(!sprite)blastHeat=max(blastHeat,saturate(density*fade*window*(.35+T)*1.4));
 return lerp(rgb,base,window)+emission/(1+emission*.35)+flashC*flashDisk*window*2.2;
}
// Real-explosion renderer. The retail explosion is a filled disc; while a blast
// lives, that sprite's own pixels (identified by its motion tag, never by
// colour) show the sprite-free floor, and the blast is drawn as seven
// billowing lobes that expand, rise, cool from flame to lit smoke and thin
// out. foreign = another object's sprite pixel (players, enemies): those only
// receive the detonation flash, so the fire never hides who is where.
float lobeHash(float n){return frac(sin(n)*43758.5453);}
// variant (shape, rolled per blast): 0 classic fireball, 1 mushroom column,
// 2 ground burst, 3 chain cluster, 4 fuel-air (huge core, long flash, fire ring).
float3 srgbToLinear(float3 c);
float3 explosion(float3 rgb,float2 delta,float extent,float age,uint style,uint variant,float seed,float energy,bool foreign,float3 tint,float2 roomLightDir,bool linearHdr){
 float dist=length(delta);
 float window=smoothstep(extent,extent*.68,dist);
 if(window<=0)return rgb;
 // Preserve the original bin and outer cutoff. A contracting luminous shell
 // opens sight lines early, even when secondary detonations overlap.
 float clearOut=smoothstep(.34,.84,age);
 float R=extent*(.465-.072*clearOut);
 float2 local=delta/max(R,1.);
 float2 wind=float2(-local.y,local.x);
 float front=1-exp(-age*8.);
 float roll=(noise(local*1.3+seed*9.+float2(0,age*1.4))-.5)*front;
 delta+=R*(wind*roll*.32+float2(0,.25*age*age));
 // No two blasts alike: each is stretched along its own random axis and its
 // outline is torn by a seeded domain warp before any lobe is placed.
 float s1=lobeHash(seed*4.37),s2=lobeHash(seed*8.71),s3=lobeHash(seed*1.93);
 float sa=6.2831853*s1;float2 ax=float2(cos(sa),sin(sa));
 delta+=ax*dot(delta,ax)*(s2-.5)*.30;
 delta+=(float2(noise(delta*.26+seed*3.1),noise(delta*.26+seed*7.3+9.))-.5)*R*.18;
 dist=length(delta);
 float2 dir=delta/max(dist,.001);
 // Stage 1: Searing incandescent detonation core + jagged starburst spikes + snapping shock collar
 // in the first ~6-9 frames, before the rolling cauliflower fireball swallows it!
 float flashLen=(style==4?.145:style==2?.125:.115)*(variant==4?1.22:1.);
 float flash=saturate(1-age/flashLen);flash=pow(flash,1.45);
 float3 flashC=style==6?float3(.86,1.,.66):style==7?float3(.88,.99,1.):(style==2 || style==4)?float3(.84,.94,1.):float3(1.,.96,.80);
 float3 coreRimC=style==6?float3(.36,1.,.18):style==7?float3(.34,.88,1.):(style==2 || style==4)?float3(.26,.70,1.):float3(1.,.56,.10);
 if(linearHdr){flashC=srgbToLinear(flashC);coreRimC=srgbToLinear(coreRimC);}
 float rays1=noise(dir*7.5+seed*9.1);rays1*=rays1*rays1;
 float rays2=noise(dir*15.0-seed*5.7);rays2*=rays2*rays2*rays2;
 float coreExpand=.52+.56*smoothstep(0.,flashLen,age);
 float core=saturate(1.22-dist/(R*coreExpand)*(variant==4?.88:1.05));core=pow(core,1.55);
 float starReach=saturate(1.58-dist/(R*coreExpand))*(rays1*.80+rays2*1.35);
 float shockR=R*(.22+1.26*(1-exp(-age*18.)));
 float shockWave=exp(-pow((dist-shockR)/max(R*.11,.75),2.))*saturate(1-age*5.4);
 float flashDisk=(core*1.65+starReach*1.05+shockWave*.70)*flash*window;
 // Stage 2: Big, rolling multi-lobe cauliflower fireball erupting outward from the core.
 float grow=1-exp(-age*(style==4?12.5:style==2?9.8:style==7?10.5:style==6?8.4:style==1?4.8:7.4)*(variant==4?1.18:1.));
 float swell=.18+.82*grow;
 float cool=(style==1?.76:style==2?1.32:style==3?1.12:style==4?1.56:style==6?.96:style==7?1.24:1.02)*(.85+.34*s3);
 float D=0,T=0,shade=.5;
 // Keep one copy of the noisy lobe integrator in the shader.
 [loop]for(int i=0;i<7;i++){
  float h1=lobeHash(seed*7.13+i*1.71),h2=lobeHash(seed*3.71+i*5.13),h3=lobeHash(seed*9.37+i*2.29);
  float ang=6.2831853*(h1*.35+i/7.);
  float la=age;   // this lobe's own age (cluster lobes ignite late)
  float2 c;float r;
  if(variant==1){ // mushroom: narrow stem rising into a wide cap
   float k=i/6.;
   c=float2(cos(ang),sin(ang)*.76)*R*(.26+.38*h2)*(.25+.75*grow)-float2(0,R*.42*k*(.20+.80*grow)+age*R*(.18+.22*k));
   r=R*(.45+.24*k+.18*h3)*swell*(1+age*.26);
  }else if(variant==2){ // ground burst: wide and flat, hugging the floor
   c=float2(cos(ang)*1.08,sin(ang)*.62)*R*(.30+.46*h2)*(.25+.75*grow)-float2(0,age*R*.11);
   r=R*(.45+.28*h3)*swell*(1+age*.28);
  }else if(variant==3){ // chain cluster: three blasts igniting one after another
   uint g=uint(i)%3u;float delay=g*.065;
   la=saturate((age-delay)/(1-delay));
   float ga=6.2831853*(lobeHash(seed*2.9)+g/3.);
   float lg=1-exp(-la*7.8);
   c=float2(cos(ga),sin(ga)*.78)*R*(g==0?0.:.42)+float2(cos(ang),sin(ang))*R*.26*h2*lg-float2(0,la*R*.22);
   r=age<delay?0.:R*(.46+.24*h3)*(.20+.80*lg)*(1+la*.24);
  }else if(variant==4){ // fuel-air: one huge core ringed by burning gas
   c=i==0?float2(0,-age*R*.18):float2(cos(ang),sin(ang)*.76)*R*(.46+.22*h2)*(.28+.72*grow)-float2(0,age*R*(.12+.18*h3));
   r=(i==0?R*.86:R*(.40+.24*h3))*swell*(1+age*.24);
  }else if(variant==5){ // directional blast: a fan of fire thrown along one bearing
   float fa=6.2831853*lobeHash(seed*6.1);float2 fd=float2(cos(fa),sin(fa)*.70);float k=i/6.;
   c=fd*R*(.14+.60*k)*(.24+.76*grow)+float2(cos(ang),sin(ang)*.76)*R*.20*h2-float2(0,age*R*(.12+.18*h3));
   r=R*(.56-.20*k+.18*h3)*swell*(1+age*.26);
  }else{ // classic fireball
   c=float2(cos(ang),sin(ang)*.80)*R*(.30+.46*h2)*(.25+.75*grow)-float2(0,age*R*(.12+.24*h3));
   r=R*(.46+.30*h3)*swell*(1+age*.26);
   if(i==0){c=float2(0,-age*R*.22);r=R*.82*(.22+.78*grow)*(1+age*.24);}
  }
  if(r<.3)continue;
  // Curl the fuel around each expanding lobe. Adjacent rolls turn in
  // opposite directions. The outside cools faster than the dense centre.
  float2 l=(delta-c)/r;
  float rr=dot(l,l);
  if(rr>2.25)continue;
  float swirl=((i&1)?1.:-1.)*(.8+.9*h2)*la*saturate(1.-rr*.74);
  l+=float2(-l.y,l.x)*swirl;
  l.y+=la*(.17+.29*h1)*saturate(1.-rr);
  float b=fbm3(l*1.75+float2(seed*7.1+i*3.3,age*1.6));
  float dl=length(l)+(b-.5)*.72+(noise(l*5.4+seed*11.+i*2.7-float2(0,age*2.3))-.5)*.22;
  float dens=smoothstep(1.06,.34,dl);
  float2 lobeKey=normalize(lerp(float2(.42,.58),-roomLightDir,saturate(length(roomLightDir)*2.8)));
  if(dens>D)shade=saturate(.55-dot(l,lobeKey)*.58+(b-.5)*.48);
  D=max(D,dens);
  // Steep radial temperature gradient inside each lobe: white-gold heart, deep fiery orange shell, dark soot rim!
  float lobeTemp=pow(saturate(1.24-dl*.98),1.25);
  T=max(T,dens*lobeTemp*(i==0?1.08:.80+.24*h2)*exp(-la*cool*1.16));
 }
 float billow=fbm3(delta/max(R,1)*2.35+seed*13.7-float2(0,age*2.1));
 // Keep the inner heart blazing white-gold early, then carve deep turbulent orange-crimson billows & soot crevices!
 float coreBoost=exp(-dist*dist/(R*R*.68))*saturate(1-age*3.2)*.42;
 float pocket=smoothstep(.28+.34*age,.72+.16*age,fbm3(delta/max(R,1)*1.65+seed*5.3-float2(0,age*2.6)));
 T=saturate((T*(.68+.62*billow)+coreBoost*D)*lerp(1.,pocket,saturate(age*1.90-.14)*.72)*saturate(.66+energy*.38));
 // Advect a torn combustion front with the expanding gas. Only the
 // thin edges of fuel pockets burn white. Voids expose the cooler interior.
 float2 gas=local/(.56+.72*front)+float2(seed*11.,age*1.8);
 gas+=float2(roll,noise(gas*1.9+3.2)-.5)*.36;
 float fuel=fbm3(gas*4.35);
 float lace=1-smoothstep(.018,.093,abs(fuel-.51));
 float folds=smoothstep(.29,.65,fuel);
 float mature=smoothstep(.035,.21,age);
 float voids=mature*(1-folds);
 T=saturate(T*(1.-.53*voids)+.14*lace*D*mature*(1-age));
 D*=1.-.29*voids;
 float fade=1-smoothstep(.49,.93,age);
 // Rising fireballs drag a compact soot stem behind them; ground bursts and clusters do not.
 if(variant<2){
  float wob=(fbm3(float2(delta.y*.12+seed*3.1,age*2.))-.5)*R*.32;
  float stem=smoothstep(R*.30,R*.09,abs(delta.x-wob))*smoothstep(R*.42,R*.12,delta.y)*smoothstep(-R*(.22+age*.34),-R*(.08+age*.22),delta.y);
  D=max(D,stem*saturate(age*3.5-.35)*.48);
 }
 // Compact smoke column rising off the burn as it cools, dissipating cleanly.
 if(variant!=2){
  float py=-delta.y/max(R,1);
  float wx=(fbm3(float2(py*.8+seed*5.1,age*1.6))-.5)*R*.26*saturate(py*.6);
  float top=.18+age*.34;
  float pl=smoothstep(R*(.13+.08*saturate(py)),R*.03,abs(delta.x-wx))*smoothstep(-.10,.20,py)*smoothstep(top,top*.55,py);
  D=max(D,pl*saturate(age*3.-.9)*.18);
 }
 // Sculpted dark-charcoal billowing smoke cuffs frame the fiery core without blanketing the arena.
 float fine=fbm3(delta/max(R,1)*5.2+seed*2.7-float2(0,age*3.2));
 float erode=saturate((billow*.7+fine*.3+.24-smoothstep(.36,.94,age)*1.22)*2.4);
 float sootRim=saturate(1.15-T*1.65);
 float soot=D*saturate(age*4.2-.10)*erode*sootRim*((style==2 || style==4 || style==7)?.26:style==6?.32:style==3?.48:.66)*(.86+.24*s2)*window*(foreign?.38:1.);
 shade*=.8+.4*fine;
 float3 smokeBase=lerp(lerp(float3(.065,.058,.054),float3(.032,.028,.028),s1),variant==2?float3(.20,.16,.13):lerp(float3(.15,.13,.12),float3(.21,.17,.14),s3),fbm3(delta*.2+seed*3.-float2(0,age*1.5)));
 if(linearHdr)smokeBase=srgbToLinear(smokeBase);
 float3 smokeEmber=explosionRamp(style,.52);
 if(linearHdr)smokeEmber=srgbToLinear(smokeEmber);
 float3 smokeC=smokeBase*lerp(float3(1,1,1),tint,.68)+smokeEmber*saturate(T*2.4)*saturate(T*2.4)*.38;
 float rimLit=smoothstep(.60,.96,shade)*saturate(1.-T*2.2)*D;
 smokeC+=tint*rimLit*(linearHdr?.09:.15);
 float3 underGlow=explosionRamp(style,.46);
 if(linearHdr)underGlow=srgbToLinear(underGlow);
 smokeC+=underGlow*saturate(.45+delta.y/max(R,1)*.7)*(1-smoothstep(.18,.74,age))*.25;
 smokeC*=.45+.83*shade;
 smokeC+=underGlow*lace*D*(1.-age)*.12;
 soot*=1.-clearOut*.72;
 rgb=lerp(rgb,smokeC,saturate(soot));
 // Low dust skirt pushed out along the floor by the blast.
 float2 sk=(delta-float2(0,R*.46))/float2(1,.38);
 float skirtR=R*(.46+.62*grow);
 float skirt=smoothstep(R*.28,0,abs(length(sk)-skirtR))*saturate(1.1-length(sk)/(skirtR+R*.20))*(1-smoothstep(.10,.48,age))*saturate(age*12);
 skirt*=smoothstep(.38,.78,fbm3(sk/max(R,1)*2.4+seed*4.7))*(variant==2?.22:.13)*window*(foreign?.22:1.);
 float3 dustC=linearHdr?srgbToLinear(float3(.42,.36,.29)):float3(.42,.36,.29);
 rgb=lerp(rgb,dustC*tint,skirt);
 // Vivid fiery emission in proper working color space (true linear HDR when dxrOn, sRGB otherwise).
 float hotMask=smoothstep(.04,.22,T);
 float3 rampMain=explosionRamp(style,saturate(T*1.12));
 float3 rampVein=explosionRamp(style,saturate(T*1.18+.26));
 float3 rampCore=explosionRamp(style,.96);
 float3 rampMid=explosionRamp(style,.62);
 float3 rampLow=explosionRamp(style,.46);
 if(linearHdr){
  rampMain=srgbToLinear(rampMain);
  rampVein=srgbToLinear(rampVein);
  rampCore=srgbToLinear(rampCore);
  rampMid=srgbToLinear(rampMid);
  rampLow=srgbToLinear(rampLow);
 }
 float hdrGain=linearHdr?2.10:1.42;
 float3 em=rampMain*D*hdrGain*(1.12+energy*.28)*hotMask;
 // Incandescent magma/plasma veins rolling across the billowing lobes.
 float2 polar=delta/max(R,1)*2.2+seed*13.7;
 float vein=saturate(1-abs(fbm3(polar*1.65-delta/max(R,1)*age*3.+7.3)-.5)*6.4);
 em+=rampVein*vein*vein*D*saturate(T*2.3)*hdrGain*.52;
 // Sparkling hot ember flecks inside the burning cloud.
 float2 cell=floor(delta/max(R,1)*6.5+seed*31);
 em+=rampCore*step(.988,hash(cell+floor(age*18)))*D*saturate(T*2.5)*pow(1-age,2.2)*hdrGain*.54;
 // Subtle, crisp elemental shock-corona rings (plasma/ion, toxic acid, cryo frost).
 float coronaFade=(1-age)*(1-age);
 if(style==2 || style==4){float3 c=linearHdr?srgbToLinear(float3(.35,.68,1.)):float3(.35,.68,1.);em+=c*saturate(1-abs(dist/R-1.04-age*.52)*5.4)*coronaFade*hdrGain*.17;}
 if(style==6){float3 c=linearHdr?srgbToLinear(float3(.32,1.,.20)):float3(.32,1.,.20);em+=c*saturate(1-abs(dist/R-1.02-age*.48)*5.4)*coronaFade*hdrGain*.15;}
 if(style==7){float3 c=linearHdr?srgbToLinear(float3(.52,.94,1.)):float3(.52,.94,1.);em+=c*saturate(1-abs(dist/R-1.04-age*.55)*5.4)*coronaFade*hdrGain*.18;}
 em+=rampMid*exp(-dist*dist/(R*R)*1.45)*exp(-age*10.5)*energy*.16*fxFloorLight;
 em+=rampCore*pow(saturate(T*1.35),1.8)*exp(-age*5.8)*D*(linearHdr?1.05:.40);
 em+=rampLow*exp(-dist*dist/(R*R)*.38)*(1-age)*(1-age)*energy*.12*(1-D)*fxFloorLight;
 // Ejecta: incandescent fire streamers bursting out of the detonation.
 float st=noise(dir*11.0+seed*17.);st*=st;st*=st*st;
 float reachS=R*(.40+1.58*(1-exp(-age*9.2)));
 em+=rampCore*st*smoothstep(reachS,reachS*.34,dist)*smoothstep(reachS*.10,reachS*.46,dist)*exp(-age*5.8)*hdrGain*.92*energy;
 // Bright filaments surround dark pockets instead of filling the
 // entire footprint with additive yellow when several blasts coincide.
 em=em*(1.-.40*voids)+rampVein*(lace*D*hotMask*mature*.34*hdrGain);
 em*=fade*window;
 // Warm blackbody cross-feed prevents PBR neutral tonemapper from turning high-HDR red-orange salmon-pink!
 if(linearHdr && style!=2 && style!=4 && style!=6 && style!=7){
  em.g+=max(em.r-.85,0.)*.36;
  em.b+=max(em.g-1.15,0.)*.22;
 }
 float emPeak=max(em.r,max(em.g,em.b));
 em/=1.+emPeak*(linearHdr?.28:.48);
 const float blastIntensity=.70;
 em*=blastIntensity;
 float corePopFade=saturate(1-age*3.2);
 // Keep blastHeat off the frame-1 starburst spikes so hiresFire doesn't blur the sharp detonation core!
 if(!foreign)blastHeat=max(blastHeat,saturate(D*fade*window*(.26+T*1.25)*smoothstep(.035,.13,age))*.85);
 float cover=saturate(T*3.0)*D*fade*window;
 float foreignCover=lerp(.055,.18,corePopFade);
 float foreignEm=lerp(.15,.33,corePopFade);
 float3 coreFlash=(flashC*core*(linearHdr?2.20:1.10)+coreRimC*(starReach*1.05+shockWave*.85)*(linearHdr?1.50:.80))*flash*window*blastIntensity;
 return rgb*(1-cover*(foreign?foreignCover:.86))+em*(foreign?foreignEm:1.)+coreFlash*(foreign?.20:.84);
}
// Ground fire left burning around a blast. It sits in the world: a glowing
// fuel bed on the floor, the floor texture lit by the flames (not paint added
// on top), tall swaying tongues with translucent tips, a smoke plume rising
// off them, and a scorch that stays when it flames out.
// delta is from the patch base; extent covers flames and smoke.
float3 groundFire(float3 rgb,float2 delta,float extent,float age,uint style,uint variant,float seed,float t,bool linearHdr){
 float E=extent/1.45;
 float rx=E*(variant==2?.52:.43),H=E*(variant==1?1.26:1.16);
 // Life: catch in a blink, burn steadily, then flame out over the last ~40%:
 // tongues shorten, thin and sputter column by column until only embers glow.
 float ignite=saturate(age*45);
 float quench=smoothstep(.52,.94,age);
 float burn=ignite*(1-quench*.68)*(1-smoothstep(.78,.96,age));   // tongues sink away, no cut-off
 float glow=ignite*(1-smoothstep(.82,1.,age))*(1+quench*.85);
 float flick=.78+.22*noise(float2(t*9,seed*31))*(.7+.3*noise(float2(t*23,seed*7)));
 float2 e2=delta/float2(rx,rx*.44);
 float e=length(e2);
 // Scorch and contact shadow under the fuel.
 float scorch=saturate(1.22-e)*saturate(age*2.5)*(1-smoothstep(.84,1.,age));
 rgb*=1-.58*scorch*(.6+.4*noise(delta*.7+seed*9));
 // Firelight on the floor: multiplies the floor's own texture, wide and soft.
 float2 lp=(delta+float2(0,H*.25))/float2(rx*2.7,rx*1.30);
 float pool=exp(-dot(lp,lp)*1.5)*burn*(1-quench*.45)*flick*fxFloorLight;
 pool*=smoothstep(extent,extent*.48,length(delta*float2(1,1.25)));
 float3 fireLight=style==6?float3(.42,.92,.22):style==7?float3(.52,.90,1.):(style==2 || style==4)?float3(.55,.75,1):float3(1.,.68,.32);
 if(linearHdr)fireLight=srgbToLinear(fireLight);
 rgb+=rgb*fireLight*pool*(linearHdr?2.1:1.6)+fireLight*pool*(linearHdr?.055:.035);
 // Fuel bed: burning debris and coals glowing on the floor under the flames.
 float cell=noise(delta*.92+seed*17);
 float bedMask=saturate(1.08-e)*smoothstep(.22,.58,noise(delta*.52+seed*5));
 float bed=bedMask*burn*(.55+.45*noise(float2(cell*30,t*2.2)));
 float ember=smoothstep(.52,.78,cell)*saturate(1.08-e)*glow*(.55+.45*noise(float2(t*4,cell*40)));
 // Flames: vertically stretched noise rising and swaying, narrowing with height.
 float col=noise(float2(delta.x*.38+seed*7,t*3.3));
 float h=saturate(-delta.y/max(H*(.38+.62*burn)*(.38+.95*col*col+.16),.5));
 float sway=sin(t*2.2+seed*9+h*2.6)*h*h*rx*.20;
 float u=(delta.x-sway)/rx;
 float base=delta.y>0?saturate(1.12-e):1;
 float n=fbm3(float2((delta.x-sway)*.68+seed*13,(delta.y+t*32)*.085));
 float n2=noise(float2((delta.x-sway)*1.25-seed*5,(delta.y+t*48)*.26));
 float D=(n*.86+n2*.34)*1.38-h*1.02-u*u*(.56+1.05*h)-.08;
 float sputter=step(quench*.8,noise(float2(delta.x*.35+seed*11,t*5.5)));
 D=(D-quench*.3)*lerp(1.,sputter,quench);
 D*=base*step(-1.18,-abs(u))*burn;
 float T=saturate(D*3.6);   // crisp tongue edges
 // Bright golden-white root, rich fiery orange body, deep crimson tips.
 float temp=saturate(T*(1.08-h*.72)*flick*(1-quench*.32));
 float3 fc=explosionRamp(style,.28+.58*temp);
 float3 bedC=explosionRamp(style,.42+.16*flick);
 float3 embC=explosionRamp(style,.48);
 float3 smkC=float3(.065,.055,.050);
 if(linearHdr){
  fc=srgbToLinear(fc)*1.75;
  bedC=srgbToLinear(bedC)*1.55;
  embC=srgbToLinear(embC)*1.70;
  smkC=srgbToLinear(smkC);
 }
 float a=saturate(T*2.6)*(1-smoothstep(.58,1.,h)*.42);
 // Smoke plume: thin, dark, drifting up off the tongue tips.
 float sh=-delta.y/max(E,1);
 float plume=smoothstep(.72,1.02,sh)*smoothstep(1.42,1.12,sh);
 float drift=(delta.x-sin(t*.8+seed*4+sh*3)*rx*.35*sh)/(rx*(.45+.5*sh));
 float smoke=plume*saturate(1-drift*drift)*smoothstep(.35,.7,fbm3(float2(delta.x*.3+seed*3,(delta.y+t*14)*.18)));
 smoke*=max(burn,quench*(1-age)*2.5)*(.20+.18*quench);
 rgb=lerp(rgb,smkC,smoke);
 // Fuel bed and embers, then the flames themselves (opaque cores, luminous tips).
 rgb+=bedC*bed*.65+embC*ember*1.05;
 rgb=lerp(rgb,fc,a*.86)+fc*a*(linearHdr?.22:.12);
 blastHeat=max(blastHeat,saturate(a*(.26+temp)*.68+(bed*.5+ember)*.32));
 return rgb;
}
float3 roomTint(uint mood) {
 switch(mood&255){
  case 1:return float3(.94,.55,.88); case 2:return float3(.55,.70,1);
  case 3:return float3(.45,1,.62); case 4:return float3(1,.82,.52);
  case 5:return float3(1,.55,.24); case 6:return float3(1,.78,.45);
  case 7:return float3(.72,.62,1); case 8:return float3(.45,.92,.75);
  case 9:return float3(1,.48,.28); case 10:return float3(.96,.45,.70);
  case 11:return float3(.64,.78,1); default:return float3(.66,.78,1);
 }
}
// Sprite ink anywhere on the page. Shading that compares neighbouring pixels needs this one: the HUD strip's
// limit in spriteAtOutput is no edge of the drawing, and would light a line across whatever crosses it.
bool spriteInkAt(int2 p) {
 if(!pixelCoverage||sourceMode==3)return false;
 int2 q=p-int2(sourceMode==2?68:0,0);
 int nativeWidth=sourceMode==2?int(width)-137:int(width);
 if(q.x<0||q.x>=nativeWidth||q.y<0||q.y>=int(height))return false;
 return (arcade.Load(int3(q,0))&4096)!=0;
}
bool spriteAtOutput(uint2 p) {
 if(!pixelCoverage||sourceMode==3)return false;
 int2 q=int2(p)-int2(sourceMode==2?68:0,0);
 int nativeWidth=sourceMode==2?int(width)-137:int(width);
 if(q.x<0||q.x>=nativeWidth||q.y<25||q.y>=int(height))return false;
 return (arcade.Load(int3(q,0))&4096)!=0;
}
float3 decoded(uint c) {
 return float3((c>>16)&255,(c>>8)&255,c&255)/255.;
}
// Modes: uploaded RGB, indexed arcade frame, indexed centre with wings.
// Native 4:3 pages keep the original image centred with black sides
// (title_background.hpp). No artwork is shipped or synthesised.
Texture2D<uint> palette : register(t6);
// The arcade's own death frames beside filmed gore: the same drawing, soaked in the same blood.
// Cloth and skin colours sink to dark red, bone and steel keep some of their pale.
uint soakedPixel(uint c){
 float3 rgb=float3((c>>16)&255,(c>>8)&255,c&255)/255.;
 float y=dot(rgb,float3(.33,.50,.17)),peak=max(rgb.r,max(rgb.g,rgb.b)),low=min(rgb.r,min(rgb.g,rgb.b));
 float grey=peak>0?1-(peak-low)/peak:0;
 float3 blood=lerp(float3(.13,.010,.012),float3(.60,.085,.060),smoothstep(.02,.72,y));
 float3 pale=rgb*float3(.80,.62,.54);
 float3 soaked=lerp(lerp(blood,rgb,.14),pale,smoothstep(.55,.90,grey)*.75);
 uint3 o=(uint3)(saturate(soaked)*255+.5);
 return (o.x<<16)|(o.y<<8)|o.z;
}
uint originalPixel(uint2 pos) {
 if(sourceMode==0)return source[pos];
 if(sourceMode==2) {
  if(pos.x<68 || pos.x>=478)return 0;
  pos.x-=68;
 }
 uint index=arcade[pos];
 uint color=palette[uint2(index&4095,0)];
 if(fullResFx && pixelCoverage && sourceMode!=3 && (index&0x9000)==0x9000)return soakedPixel(color);
 // The indexed upload resolves identified tank-shadow stipple to floor
 // coverage. Half-opacity black matches the checkerboard's average coverage.
 // Bit 13 on a sprite is force-field ink, not a floor shadow.
 return pixelCoverage && (index&0x3000)==0x2000 && !(mask&(1u<<21)) ? (color&0xfefefe)>>1 : color;
}
// ---- Test Graphics (Golden Axe native-grid pixel-art pipeline helpers) ----
float3 testGfxDecode(uint c){return float3((c>>16)&255,(c>>8)&255,c&255)/255.0;}
bool testGfxIsSprite(int2 p){
 if(p.x<0 || p.x>=int(width) || p.y<0 || p.y>=int(height))return false;
 int2 np=p-int2(sourceMode==2?68:0,0);
 if(sourceMode==2 && (np.x<0 || np.x>=410))return false;
 return pixelCoverage && sourceMode!=3 && ((arcade.Load(int3(np,0))&4096u)!=0);
}
// Returns outward 4-connected silhouette normal (0,0 if interior pixel).
float2 testGfxSilhouetteNormal(int2 p){
 float2 n=float2(
  (testGfxIsSprite(p+int2(-1,0))?0.0:-1.0)+(testGfxIsSprite(p+int2(1,0))?0.0:1.0),
  (testGfxIsSprite(p+int2(0,-1))?0.0:-1.0)+(testGfxIsSprite(p+int2(0,1))?0.0:1.0)
 );
 return n;
}
float3 testGfxBackFloor(int2 p){
 uint bw=0,bh=0;
 backArcade.GetDimensions(bw,bh);
 if(bw>0 && bh>0 && sourceMode!=0){
  int2 np=p-int2(sourceMode==2?68:0,0);
  if(np.x>=0 && np.x<int(bw) && np.y>=0 && np.y<int(bh)){
   uint idx=backArcade.Load(int3(np,0));
   if((idx&4096u)==0)return testGfxDecode(palette[uint2(idx&4095u,0)]);
  }
 }
 float3 sum=0;float w=0;
 [unroll]for(int dy=-1;dy<=1;++dy)[unroll]for(int dx=-1;dx<=1;++dx){
  if(dx==0 && dy==0)continue;
  int2 q=clamp(p+int2(dx,dy),int2(0,0),int2(int(width)-1,int(height)-1));
  if(!testGfxIsSprite(q)){sum+=testGfxDecode(originalPixel(uint2(q)));w+=1.0;}
 }
 return w>0.5?sum/w:float3(0.08,0.08,0.09);
}
// Arena floor/wall AO + depth gradient (Golden Axe TerrainShading analog).
float testGfxTerrainAo(float2 fp,float4 rf){
 if(rf.z<=0 || rf.w<=0)return 0.0;
 if(fp.x<rf.x-10.0 || fp.x>rf.x+rf.z+10.0 || fp.y<rf.y-12.0 || fp.y>rf.y+rf.w+4.0)return 0.0;
 float dTop=max(0.0,fp.y-rf.y);
 float dLeft=max(0.0,fp.x-rf.x);
 float dRight=max(0.0,(rf.x+rf.z)-fp.x);
 float dBot=max(0.0,(rf.y+rf.w)-fp.y);
 float depthGrad=saturate(1.0-dTop/max(rf.w,1.0))*0.10;
 float backWall=saturate(1.0-dTop/18.0); backWall*=backWall*0.30;
 float sideWall=saturate(1.0-min(dLeft,dRight)/14.0); sideWall*=sideWall*0.24;
 float corner=backWall*sideWall*2.6; // deepen inner wall corners
 float frontLip=saturate(1.0-dBot/8.0); frontLip*=frontLip*0.12;
 float inside=step(rf.x,fp.x)*step(fp.x,rf.x+rf.z)*step(rf.y,fp.y)*step(fp.y,rf.y+rf.w);
 float wallBase=(fp.y<rf.y)?saturate(1.0-(rf.y-fp.y)/10.0)*0.16:0.0;
 return saturate(inside*(depthGrad+max(backWall,max(sideWall,frontLip))+corner)+wallBase);
}
// Room lamps and floor shading for the native-grid picture, evaluated once per game
// frame at half size. The upper half holds the floor, the lower half walls and margins,
// so a smoothed read never mixes the two across the skirting. The rig's average is matched
// to the art (room_exposure): the result is a multiplier around 1, never added light.
float3 poolLight(float3 P,float3 N,uint first,uint limit){
 float3 sum=0;
 for(uint k=first;k<limit;k++){
  float4 at=poolLamp[k*4],col=poolLamp[k*4+1],dir=poolLamp[k*4+2];
  float3 d=at.xyz-P;float d2=dot(d,d);
  if(d2>=at.w*at.w)continue;
  float dist=max(sqrt(d2),.25),x=dist/at.w,x2=x*x,win=1-x2*x2;
  d/=dist;
  float att=col.w*win*win/(1+5*x2);
  if(dir.w>-1)att*=smoothstep(dir.w,poolLamp[k*4+3].x,-dot(d,dir.xyz));
  sum+=col.rgb*att*saturate((dot(N,d)+.12)/1.12);
 }
 return sum;
}
[numthreads(8,8,1)] void lightPools(uint3 id:SV_DispatchThreadID){
 uint w,h;poolOut.GetDimensions(w,h);
 if(id.x>=w || id.y>=h)return;
 uint layer=h/2;bool walls=id.y>=layer;
 float2 pixel=(float2(id.x,walls?id.y-layer:id.y)+.5)*2;
 uint old=oldFloor.z>0 && all(pixel>=oldFloor.xy-float2(30,44)) && all(pixel<oldFloor.xy+oldFloor.zw+float2(30,15));
 float4 room=old?oldFloor:cinemaFloor;
 poolOut[id.xy]=1;
 // Only what the picture can read of each layer, plus the smoothing margin.
 bool nearFloor=all(pixel>=room.xy-3) && all(pixel<room.xy+room.zw+3);
 bool deepFloor=all(pixel>=room.xy+3) && all(pixel<room.xy+room.zw-3);
 if(room.z<=0 || (walls?deepFloor:!nearFloor))return;
 float3 P=float3(pixel,0),N=float3(0,0,1);
 float ambientShare=1,lit=1.5,scale=poolScale[old].x;
 if(walls){
  bool span=pixel.x>=room.x-30 && pixel.x<=room.x+room.z+30;
  lit=1;ambientShare=.62;scale=poolScale[old].z;
  if(span && pixel.y<room.y+3 && pixel.y>=room.y-60){
   P=float3(pixel.x,room.y+.6,clamp(room.y-pixel.y,0.,44.));N=float3(0,1,0);
   ambientShare=.64;scale=poolScale[old].y;
  }else if(span && pixel.y>=room.y+room.w-3)P=float3(pixel.x,pixel.y+14,14.4);
 }
 float3 E=(poolAmbient[old].rgb*ambientShare+poolLight(P,N,old?poolLamps:0,old?poolAllLamps:poolLamps)*lit)*poolBalance[old].rgb*scale;
 float y=max(dot(E,float3(.2126,.7152,.0722)),1e-3);
 // Pools and dark corners read clearly; the picture as a whole keeps its exposure.
 float gain=clamp(1+(y-1.08)*poolAmount,.58,1.95);
 float3 hue=lerp(float3(1,1,1),E/y,poolScale[old].w*.62);
 poolOut[id.xy]=float4(hue*gain*(1-testGfxTerrainAo(pixel,room)),1);
}
float3 testGfxRoomLight(float2 pixel,float4 room){
 if(room.z<=0)return 1;
 uint w,h;roomPools.GetDimensions(w,h);
 if(!w)return 1;
 bool onFloor=all(pixel>=room.xy) && all(pixel<room.xy+room.zw);
 float layer=h/2;
 float2 at=float2(pixel.x*.5,clamp(pixel.y*.5,.5,layer-.5)+(onFloor?0:layer));
 return roomPools.SampleLevel(smokeSampler,at/float2(w,h),0).rgb;
}
// Room light on an upright figure: the floor light where it stands, brightness only.
float testGfxActorLight(float2 pixel,float4 room){
 if(room.z<=0)return 1;
 float3 e=testGfxRoomLight(clamp(pixel,room.xy+1,room.xy+room.zw-1),room);
 return lerp(1,dot(e,float3(.2126,.7152,.0722)),.34);
}
// Light multiplies the art, so black stays black and a colour keeps its hue. Dark paint
// brightens in proportion; the brightest channel only approaches 1 and never clips.
float3 testGfxRelight(float3 base,float3 light){
 float g=max(light.r,max(light.g,light.b)),p=max(base.r,max(base.g,base.b));
 if(p<=1e-3 || g<=1e-3)return base*light;
 float q=g<=1?p*g:1-pow(1-min(p,1.),g);
 return base*(light/g)*(q/p);
}
// Screen-style tint for the player rim and the HUD halo only.
float3 testGfxLift(float3 baseCol, float3 lightCol, float strength){
 return baseCol+(1.0-baseCol)*saturate(lightCol)*saturate(strength);
}
// How much of a blast's light a floor pixel misses behind the figures standing between them. The ray climbs from the
// floor to the fire; a figure stops it where its picture is that high above its own feet.
float blastShade(float2 pixel,float3 from){
 float2 way=from.xy-pixel;float len=length(way);
 if(len<3 || !casterCount)return 0;
 float reach=min(1,46/len),dark=0;
 [loop]for(int k=0;k<18;++k){
  float s=(k+.6)/18.*reach,up=from.z*s;
  if(up>26)break;
  float2 at=pixel+way*s;
  uint who=receiverMap.Load(int3(int2(floor(float2(at.x,at.y-up))),0));
  if(!who || who>casterCount)continue;
  float gap=abs(casters[(who-1)*2+1].x-1-at.y);                     // from the ray to the line the figure stands on
  dark=max(dark,saturate(1.6-gap*.42)*(1-.45*s/reach));
 }
 return dark;
}
// Blasts, fires and muzzle flashes: a foreshortened pool on the floor with a real falloff,
// the direction to the strongest of them and the heat for the shimmer.
// A spot on a wall, as it stands in the room: how far (page pixels, depth and height drawn out to true length) the light
// is from it, and how squarely it falls there. Ledges lie above the fire and the dark outside the set takes none.
float wallLight(float2 pixel,float3 from,out float3 way){
 float up=floorRect.y-pixel.y,left=floorRect.x-pixel.x,right=pixel.x-(floorRect.x+floorRect.z);
 float outward=max(left,right),front=pixel.y-(floorRect.y+floorRect.w);
 way=0;
 if(outward>24 || front>11 || up>45)return 0;
 if(front>=0){way=float3(from.x-pixel.x,(floorRect.y+floorRect.w-from.y)*1.5,14);return front>3?.30:.6;}
 bool side=outward*2.5>up;
 float rise=side?min(outward/.47,38):min(up,38);
 way=side?float3(max(left>right?from.x-floorRect.x:floorRect.x+floorRect.z-from.x,0),(from.y-pixel.y-.3*rise)*1.5,(from.z-rise)*1.2)
         :float3(from.x-pixel.x,max(from.y-floorRect.y,0)*1.5,(from.z-rise)*1.2);
 float square=(side?way.x:way.y)/max(length(way),1);
 return (side?outward>18:up>38)?.22:.45+.75*square;
}
void testGfxGatherLight(float2 pixel,out float3 light,out float2 lightDir,out float heatAmt,bool shaded=false){
 light=0;lightDir=0;heatAmt=0;
 bool onWall=fullResFx && floorRect.z>0 && (any(pixel<floorRect.xy) || any(pixel>=floorRect.xy+floorRect.zw));
 [loop]for(uint i=0;i<fixtureCount && i<10u;++i){
  float4 posR=fixtures[i*2],colP=fixtures[i*2+1];
  float2 toLight=posR.xy-pixel;
  float2 d=toLight*float2(1,1.5)/max(posR.w*.60,16.);
  float x2=dot(d,d),square=1;
  [branch]if(onWall){
   float3 way;square=wallLight(pixel,posR.xyz,way);
   way/=max(posR.w*.60,16.);x2=dot(way,way);
  }
  if(x2>=1 || square<=0)continue;
  // A blast (its light stands 24 and higher) carries right across the room on a long thin tail.
  bool burst=fullResFx && posR.z>=24;
  float win=(1-x2)*(1-x2)*(burst?1:fullResFx?1-.6*x2:1),s=colP.w*win*square/(1+(burst?7.5:fullResFx?1.9:3.2)*x2);
  [branch]if(shaded && burst && s>.03)s*=1-.90*blastShade(pixel,posR.xyz);
  light+=colP.rgb*s;
  lightDir+=toLight/max(length(toLight),1.)*s;
  heatAmt=max(heatAmt,saturate(colP.w*.55)*win);
 }
 // Several blasts at once stay one bright pool, not a white-out.
 float peak=max(light.r,max(light.g,light.b));
 light/=1+(fullResFx?.40:.45)*peak;
 float dLen=length(lightDir);
 if(dLen>1e-4)lightDir/=dLen;
}
// Cast shadow over a 3x3 tent of the marked levels (markReceiver, bits 8..15).
float testGfxShadow(int2 p){
 float sum=0;
 [unroll]for(int dy=-1;dy<=1;++dy)[unroll]for(int dx=-1;dx<=1;++dx)
  sum+=countbits((shadows[p+int2(dx,dy)]>>8)&255u)*float((2-abs(dx))*(2-abs(dy)));
 return sum*(1./128.);
}
// Golden Axe DrawFireballHeatHaze: 1-pixel horizontal refraction wave near hot blasts/fires.
float3 testGfxHeatHaze(int2 p, float3 rgb, float heatAmt){
 if(heatAmt<0.12)return rgb;
 float t=float(tick%65536u)*0.36;
 float wave=sin(float(p.y)*0.57+t)*0.62+0.30*sin(float(p.x)*0.26+float(p.y)*0.29+t*1.6);
 float weight=saturate(abs(wave)*heatAmt*0.65);
 if(weight<0.02)return rgb;
 int2 nb=int2(clamp(p.x+(wave>=0.0?1:-1),0,int(width)-1),p.y);
 if(testGfxIsSprite(nb))return rgb;
 float3 nbCol=testGfxDecode(originalPixel(uint2(nb)));
 return lerp(rgb,nbCol,weight);
}
// Color-matched HUD drop-shadow + soft 3px Gaussian halo (adapts to P1 cyan, P2 gold, red alerts).
void testGfxHudHalo(int2 p, inout float3 rgb){
 if(!hudCount)return;
 int shift=sourceMode==2?68:0;
 bool nearHud=false;
 for(uint hi=0;hi<hudCount;++hi){
  int4 r=int4(hud[hi]);
  int x0=r.x+shift-19, y0=r.y-19, x1=r.x+shift+r.z+19, y1=r.y+r.w+19;
  if(p.x>=x0 && p.x<=x1 && p.y>=y0 && p.y<=y1){nearHud=true;break;}
 }
 if(!nearHud)return;
 float bestGlow=0.0;
 float nearDrop=0.0;
 float3 bestCol=0;
 [unroll]for(int dy=-3;dy<=3;++dy)[unroll]for(int dx=-3;dx<=3;++dx){
  if(dx==0 && dy==0)continue;
  int2 q=clamp(p+int2(dx,dy),int2(0,0),int2(int(width)-1,int(height)-1));
  if((shadows[q]&8u)!=0){
   float d2=float(dx*dx+dy*dy);
   if(d2<=2.0)nearDrop=max(nearDrop,d2<=1.0?0.42:0.22);
   float g=exp(-d2/5.0);
   if(g>bestGlow){
    bestGlow=g;
    bestCol=testGfxDecode(originalPixel(uint2(q)));
   }
  }
 }
 if(nearDrop>0.0)rgb*=1.0-nearDrop;
 if(bestGlow>0.02){
  float cMax=max(bestCol.r,max(bestCol.g,bestCol.b));
  if(cMax>0.12)rgb=testGfxLift(rgb,bestCol,bestGlow*0.24);
 }
}
// Human-player-only pixel query: 1 = P1, 2 = P2, 0 = enemies, companions, floor or background pass.
uint testGfxHumanPlayer(int2 p){
 if(p.x<0 || p.y<25 || p.x>=int(width) || p.y>=int(height))return 0u;
 uint bits=shadows[p]&192u;
 if(bits==0u)return 0u;
 if(!testGfxIsSprite(p))return 0u;
 return (bits&64u)?1u:2u;
}
// Studio hero rim palette: P1 electric ice-cyan, P2 solar amber-gold, warming toward white at top edges.
float3 testGfxPlayerRimColor(uint pid, float topBias){
 float3 base=(pid==1u)?float3(0.36,0.88,1.00):float3(1.00,0.80,0.28);
 float3 key =(pid==1u)?float3(0.88,0.98,1.00):float3(1.00,0.96,0.80);
 return lerp(base,key,saturate(topBias));
}
// Hero light rig (human players only). A real rim light lands on the sprite's own silhouette
// pixels: an overhead studio back-key that leans toward the arena centre, plus whichever blast or
// muzzle flash burns beside the player. Distance to the silhouette over a 5x5 mask gives a 2px
// falloff. The light hugs the border from the inside: the sprite's dark ink contour is never lit
// (a lit outline reads as a halo bleeding off the figure), the coloured pixels just behind it carry
// the full edge strength, and nothing outside the silhouette is brightened.
// Player silhouette with small occluders closed. A gib, shot or enemy pixel crossing the body
// (player pixels within 2px on opposite sides) is not open space: it must not raise a rim on
// the pixels around it, or the figure looks punched full of holes in a gore storm.
bool testGfxHeroSolid(int2 q,uint pid){
 if(testGfxHumanPlayer(q)==pid)return true;
 if(!testGfxIsSprite(q))return false;
 bool l=testGfxHumanPlayer(q+int2(-1,0))==pid || testGfxHumanPlayer(q+int2(-2,0))==pid;
 bool r=testGfxHumanPlayer(q+int2(1,0))==pid || testGfxHumanPlayer(q+int2(2,0))==pid;
 bool u=testGfxHumanPlayer(q+int2(0,-1))==pid || testGfxHumanPlayer(q+int2(0,-2))==pid;
 bool d=testGfxHumanPlayer(q+int2(0,1))==pid || testGfxHumanPlayer(q+int2(0,2))==pid;
 return (l && r) || (u && d);
}
void testGfxHeroRim(int2 p,uint pid,inout float3 rgb,float3 fx,float2 fxDir){
 // Beside a blast the body stays darker than the floor it stands on, so the player is never lost in the light.
 rgb=testGfxRelight(rgb,1+fx*(fullResFx?.16:.45));
 float2 n=0;float minD=9.;
 [loop]for(int dy=-2;dy<=2;++dy)[loop]for(int dx=-2;dx<=2;++dx){
  if((dx==0 && dy==0) || testGfxHeroSolid(p+int2(dx,dy),pid))continue;
  float2 o=float2(dx,dy);float l=length(o);
  n+=o/(l*l*l);minD=min(minD,l);
 }
 if(minD>2.9)return;   // interior: flat blast fill only
 float luma=dot(rgb,float3(.299,.587,.114));
 if(luma<=.14)return;   // ink contour and dark detail stay dark
 float nl=length(n);float2 nh=nl>1e-3?n/nl:float2(0,-1);
 // A one-pixel ink outline between this pixel and open space does not push the rim inward.
 if(minD>1.1){
  int2 q=p+int2(round(nh));
  if(testGfxHumanPlayer(q)==pid && dot(testGfxDecode(originalPixel(uint2(q))),float3(.299,.587,.114))<=.14)minD=max(1.,minD-1.);
 }
 float depthW=exp(-(minD-1.)*1.7);
 float lean=floorRect.z>0?clamp((floorRect.x+floorRect.z*.5-(p.x+.5))/(floorRect.z*.5),-1.,1.)*.55:0.;
 float fk=saturate(dot(nh,normalize(float2(lean,-1.)))*.6+.4);fk*=fk;
 float fd=dot(fxDir,fxDir)>.25?saturate(dot(nh,fxDir)*.7+.3):0.;
 // Enemies pressing close raise the rig, so the edge holds up inside a crowd.
 static const int2 ring[8]={int2(6,0),int2(-6,0),int2(0,6),int2(0,-6),int2(4,4),int2(-4,4),int2(4,-4),int2(-4,-4)};
 float crowd=0;
 [unroll]for(int i=0;i<8;++i){int2 q=p+ring[i];if(testGfxIsSprite(q) && testGfxHumanPlayer(q)!=pid)crowd+=.125;}
 float gain=1.+.45*crowd;
 // Capped so a bright costume pixel on the lit side keeps its hue instead of clipping to white.
 rgb=testGfxLift(rgb,testGfxPlayerRimColor(pid,fk),min((.18+.56*fk)*depthW*gain,.62));
 rgb=testGfxRelight(rgb,1+fx*1.1*fd*depthW);
}
// Deposits belong on drawn walls and floors. Holes the boss tears in a wall,
// pits and the black outside the set are near-black in the ROM image: a 9-tap
// neighbourhood of the original frame fades blood out there. Arena floors
// average well above this band; only void and dark seams fall inside it.
float drawnSurface(uint2 pos){
 uint total=0;
 [unroll]for(int dy=-3;dy<=3;dy+=3)[unroll]for(int dx=-3;dx<=3;dx+=3){
  int2 q=clamp(int2(pos)+int2(dx,dy),int2(0,0),int2(width-1,height-1));
  uint c=originalPixel(uint2(q));
  total+=max(max((c>>16)&255,(c>>8)&255),c&255);
 }
 // The pixel itself must be drawn too, so the soft edge never spills into a hole.
 uint c=originalPixel(pos);
 float own=smoothstep(6.,18.,float(max(max((c>>16)&255,(c>>8)&255),c&255)));
 return min(own,smoothstep(18.,32.,float(total)/9.));
}
// Use the same outlined tissue silhouette in flight and when stamping its landing.
float tissueFace(float2 delta,float angle,float size,float tissue){
 float2 axis=float2(cos(angle),sin(angle));
 float2 uv=float2(dot(delta,axis),dot(delta,float2(-axis.y,axis.x)))/size;
 uv.y=uv.y*(1.25+tissue*1.8)+sin(uv.x*4.+tissue*6.)*.48*tissue;
 if(uv.x*uv.x+uv.y*uv.y>1)return -1;
 return saturate(.55-uv.y*.56+uv.x*.14);
}
float3 fleshColor(float face){
 return lerp(float3(.08,.006,.011),float3(.40,.048,.044),face*face);
}
// About one torn piece in seven is a bloodied bone shard rather than meat.
bool boneShard(float tissue){return frac(tissue*7.31+.137)<.14;}
float3 boneColor(float face){return lerp(float3(.32,.21,.16),float3(.88,.79,.66),saturate(face*1.15));}
float goreCov(int2 c){
 uint m=stains.Load(int3(c,0)),t=(m>>8)&15;
 return (bloodType(t) || (t>=5 && t<=12))?(m&255)/255.:0;
}
// Blood is a thin absorptive film with its own height field: pools are thick and
// dark in the middle, translucent at the edge, glossy while wet, and oxidise from
// arterial red to brown-maroon with a darker dried rim. Only computed where a
// deposit exists (4 extra loads).
float3 shadeGore(float3 rgb,int2 cell,uint type,float coverage,float age,float wet){
 float l=goreCov(cell-int2(1,0)),r=goreCov(cell+int2(1,0)),u=goreCov(cell-int2(0,1)),d=goreCov(cell+int2(0,1));
 float around=(l+r+u+d)*.25;
 float thick=saturate(coverage*(.32+.9*around))*(type==2?.55:1.);
 float edge=saturate(coverage-min(min(l,r),min(u,d)));
 if(visualLevels&(1u<<14)){
  // Capillary fill between adjacent wet samples. Dried flecks flatten
  // into the floor instead of retaining a sharp reflective meniscus.
  float fill=smoothstep(.28,.85,around)*wet;
  coverage=lerp(coverage,max(coverage,around),fill*.65);
  thick=lerp(thick,around,fill*.55);
  edge*=wet;
 }
 float fresh=pow(saturate(1-age/2600.),1.85);
 float cure=smoothstep(650.,6400.,age);
 float3 thinC=lerp(float3(.40,.014,.017),float3(.20,.034,.024),cure);
 float3 thickC=lerp(float3(.16,.003,.007),float3(.08,.014,.012),cure);
 float3 blood=lerp(thinC,thickC,thick);
 if(type>=5 && type<=12){blood=fleshColor(float((type-5)%4)/3.)*(.82+.22*fresh);thick=max(thick,.75);}
 if(type==3){thick=min(thick,.3);blood=lerp(thinC,thickC,.5);}
 float base=dot(rgb,float3(.3,.55,.15));
 // The surface shows through thin blood stained dark red; it never lifts the pigment.
 float3 col=lerp(rgb*float3(.68,.16,.16),blood*(.82+.36*base),saturate(.48+thick*.78));
 col*=1-.44*edge*cure;
 float2 grain=float2(noise(float2(cell)*.71),noise(float2(cell)*.71+17.3))-.5;
 float3 n=normalize(float3((l-r)*2.4+grain.x*.38,(u-d)*2.4+grain.y*.38,1));
 float facing=saturate(dot(n,normalize(float3(-.38,-.52,1.75))));
 float gloss=((visualLevels&(1u<<14))?wet:(.3+.7*wet))*(.32+.68*fresh)*saturate(thick*1.85);
 // Broad wet sheen plus a subtle highlight where the meniscus faces the light.
 col+=float3(.40,.035,.038)*pow(facing,6)*gloss*.36+float3(.92,.76,.74)*pow(facing,56)*gloss*.92;
 return lerp(rgb,col,saturate(coverage*(type==2?.86:.98)));
}
// Mirror-polished steel reflects a fake arena: dark warm floor below a near-black
// horizon line, cool blue-grey ceiling above, and one narrow specular hotspot.
// Mostly dark with hard bright streaks, so small pieces read as chrome, not paint.
float3 chromeColor(float face,float spin){
 float e=saturate(face+.13*sin(spin));
 float3 below=lerp(float3(.04,.036,.036),float3(.22,.19,.16),smoothstep(0.,.44,e));
 float3 above=lerp(float3(.20,.25,.32),float3(.50,.58,.68),smoothstep(.52,.92,e));
 float3 c=(e<.47?below:above)*(.12+.88*smoothstep(0.,.07,abs(e-.47)));
 return c+float3(.88,.92,1)*pow(saturate(1-abs(e-.78)*8),2);
}
// Engine oil: glossy near-black with a thin-film rainbow sheen while wet.
float3 oilColor(float2 p,float wet){
 float film=noise(p*.11)*1.6+noise(p*.37)*.35+wet*.6;
 float3 rainbow=.5+.5*cos(6.2831853*(film+float3(0,.33,.67)));
 float glint=smoothstep(.82,.97,noise(p*.3+3.1))*wet;
 return float3(.016,.015,.019)+rainbow*(.025+.075*wet)+glint*float3(.30,.32,.36);
}
// Anything a machine or a blast throws: blue-black oil, and steel from cold to warm grey. Blood and meat are far redder than green.
bool oilDrop(float3 c){return c.r<=c.g*2;}
bool inFloorRect(float2 xy){
 return !(floorRect.z>0 && (any(xy<floorRect.xy)||any(xy>=floorRect.xy+floorRect.zw)));
}
// Railed stair alcoves and window bays are drawn below or above the
// arena floor (enhance.cpp BAKLST tiles). Distance in native pixels from the
// nearest recess; zero inside one.
float recessGap(float2 xy){
 float gap=1e4;
 for(uint i=0;i<recessCount;i++){
  float4 r=recesses[i];float2 l=xy+.5-r.xy;
  gap=min(gap,length(max(max(-l,l-r.zw),0)));
 }
 return gap;
}
// Deposits thin out over the last few pixels of floor before the lip, with an
// irregular edge so the boundary never reads as a ruled line.
float recessFade(float2 xy){
 float gap=recessCount?recessGap(xy):1e4;
 return gap>=4.5?1.:smoothstep(0,3.2,gap*(.65+.7*noise(xy*.31+7.7)));
}
bool floorPixel(float2 xy){
 return inFloorRect(xy) && (!recessCount || recessGap(xy)>.75);
}
// The sill of a door: the strip of its opening next to the floor. room is the floor the opening belongs to.
bool doorSill(float2 xy,float4 room){
 float2 q=xy-room.xy;
 if(room.z<=0 || any(q<-10) || q.x>=room.z+10)return false;
 return (q.y<4 && abs(q.x-room.z*.5)<37) || ((q.x<4 || q.x>=room.z-4) && q.y>=65 && q.y<122);
}
// The floor's blood laps over the foot of the rear and side walls (floorSpill in resident_fx.hlsl) as one sheet. What lies
// there takes the light of the floor beside it, easing into the wall's own light higher up. Returns the floor's share.
float wallFoot(float2 xy,float4 room,out float2 foot){
 foot=xy;
 if(room.z<=0 || xy.y>=room.y+room.w)return 0;
 float over=max(room.y-xy.y,max(room.x-xy.x,xy.x-(room.x+room.z)));
 if(over<=0 || over>=22)return 0;
 foot=clamp(xy,room.xy+.5,room.xy+room.zw-.5);
 return 1-smoothstep(9,22,over);
}
// Only contact drips, attached tissue and bullet wall gouges can mark raised surfaces.
bool wallStain(uint type){return type==3 || (type>=9 && type<=12) || type==14 || type==15;}
// Height in native pixels up the rear wall face; the side walls are seen
// foreshortened, so one pixel outward counts as 2.5 of height. <=0 on the floor.
float wallRise(float2 xy,out bool side){
 side=false;
 if(floorRect.z<=0 || xy.y>=floorRect.y+floorRect.w)return 0; // nothing climbs the front wall
 float up=floorRect.y-xy.y;
 float outward=max(floorRect.x-xy.x,xy.x-(floorRect.x+floorRect.z-1))*2.5;
 side=outward>up;
 return max(up,outward);
}
// The rear door's two leaves retract into the wall. doorLeft/doorRight carry each
// leaf's visible width + 1 from the display list (0 = not tracked). Film on a leaf
// belongs to the leaf: a wall pixel maps to the cell that leaf pixel occupies when
// the door is shut, so marks ride the door and nothing is drawn across the open
// doorway. Returns false inside the opening.
bool doorCell(inout int2 cell){
 if(!doorLeft || !doorRight || floorRect.z<=0)return true;
 int top=int(floorRect.y)-31,l=int(gates.x)-2,r=int(gates.y)+2;
 if(cell.y<top || cell.y>=top+25 || cell.x<l || cell.x>=r)return true;
 int wl=int(doorLeft)-1,wr=int(doorRight)-1;
 if(cell.x<l+wl){cell.x+=40-wl;return true;}
 if(cell.x>=r-wr){cell.x-=40-wr;return true;}
 return false;
}
// Side-door bays keep their own art: film thins out over a few uneven pixels
// either side of the opening and never crosses it.
float sideDoorFade(float2 xy){
 float local=xy.y-floorRect.y;
 float gap=max(65-local,local-122);
 return smoothstep(0,4,gap*(.6+.8*noise(xy*.37+2.9)));
}
// How much wall film survives at this height. Spray thins out the higher it
// lands: solid at the skirting, then streaks and separate specks, each column
// dying out at its own height so heavy rooms never build a ruled upper edge.
float wallReach(float rise,bool side,int2 cell){
 if(rise<=0)return 1;
 float2 c=side?float2(cell.yx):float2(cell);
 float streak=noise(c*float2(.83,.17)+3.1),blot=noise(c*.29+41.7),fine=noise(c*1.9+11.3);
 float reach=8+22*streak*streak+7*blot;
 float body=1-smoothstep(reach*.12,reach,rise);
 // Even a soaked wall stays mottled: runs are heavier than the film between them.
 float mottle=.5+.5*smoothstep(.2,.8,noise(c*float2(.61,.27)+19.4)*.6+streak*.4);
 return smoothstep(fine*.7,fine*.7+.3,body*1.3)*lerp(mottle,1.,body*body*.5);
}
// Pools standing against a wall climb its skirting by a few uneven pixels, so
// floor blood and wall film meet without a seam. Returns the floor mark it rose from.
float wallSoak(int2 pix,float rise,bool side,out uint source){
 source=0;
 float steps=side?rise/2.5:rise;
 if(steps<1 || steps>(side?5:7))return 0;
 int2 lo=int2(floorRect.xy),hi=int2(floorRect.xy+floorRect.zw)-1;
 int2 foot=clamp(pix,lo,hi),deep=clamp(foot+int2(sign(float2(foot-pix)))*2,lo,hi);
 if(!floorPixel(foot))return 0;
 float pool=max(goreCov(foot+floorOrigin),goreCov(deep+floorOrigin)*.85);
 if(pool<.3)return 0;
 source=stains.Load(int3(foot+floorOrigin,0));
 float along=side?float(pix.y+floorOrigin.y):float(pix.x+floorOrigin.x);
 // Each column rises to its own height and breaks into specks at the top.
 float climb=(1.3+7.*noise(float2(along*.31,9.1)))*(.45+.9*noise(float2(along*1.37,2.7)))*smoothstep(.3,.85,pool)*(side?.7:1.);
 float level=pool*pow(saturate(1-(steps-1)/max(climb,.01)),1.4);
 float fine=noise(float2(pix+floorOrigin)*1.9+5.3);
 return level*smoothstep(fine*.45,fine*.45+.3,level);
}
float floorCoverage(float2 xy){
 float2 local=xy+.5-floorRect.xy;
 // Only the front edge feathers: against the rear and side walls blood runs
 // right up to the skirting and carries on up the wall.
 float distance=floorRect.w-local.y;
 float rim=floorRect.z>0?smoothstep(0,2.5,distance*(.7+.65*noise(local*.24))):1.;
 return rim*recessFade(xy);
}
float2 placeOnFloor(float2 xy,float radius){
 return floorRect.z>0?clamp(xy,floorRect.xy,floorRect.xy+floorRect.zw-1):xy;
}
float3 lightShoulder(float3 c){float3 over=max(c-.82,0);return min(c,.82)+.18*(1-exp(-over/.18));}
float3 roomCinema(float3 rgb,uint2 pos,bool hudPixel,bool departing){
 uint quality=departing?oldQuality:cinemaQuality;
 if(!quality || !(mask&(1u<<29)) || hudPixel)return rgb;
 float pulse=departing?oldPulse:cinemaPulse;
 float4 floor=departing?oldFloor:cinemaFloor;
 float3 grade=departing?oldGrade.rgb:cinemaGrade.rgb;
 float4 boss=departing?oldBoss:cinemaBoss;
 float4 death=departing?oldDeath:cinemaDeath;
 rgb*=grade*(1+pulse*(.012+.008*quality));
 float2 speakerRadius=float2(max(20.,floor.z*.12),42.+quality*8.);
 float2 left=floor.xy+floor.zw*float2(.17,.04);
 float2 right=floor.xy+floor.zw*float2(.83,.04);
 float2 dl=(float2(pos)+.5-left)/speakerRadius;
 float2 dr=(float2(pos)+.5-right)/speakerRadius;
 float leftGlow=pulse*saturate(1-dot(dl,dl));
 float rightGlow=quality>=3?pulse*saturate(1-dot(dr,dr))*0.86:0;
 if(quality>=2)rgb+=grade*(leftGlow+rightGlow)*(.075+.018*quality);
 float2 bossDelta=(float2(pos)+.5-boss.xy)/max(1.,96.+boss.w*44.);
 float bossGlow=boss.z*saturate(1-dot(bossDelta,bossDelta));
 rgb+=grade*bossGlow*(.035+.012*quality);
 if(death.z>0){
  float radius=max(1.,death.w);
  float distance=length(float2(pos)+.5-death.xy);
  float ring=1-saturate(abs(distance-radius)/max(5.,4.+quality*2.));
  float flash=saturate(1-distance/(radius+58.))*.35;
  rgb+=lerp(grade,float3(1,.84,.62),.56)*(ring*.24+flash)*death.z;
 }
 return rgb;
}
float segmentCoverage(float2 p,float2 a,float2 b,float width){
 float2 d=b-a,t=p-a;
 float distance=length(t-d*saturate(dot(t,d)/max(dot(d,d),.0001)));
 return saturate(width+.5-distance);
}
void applyCombatGlyphs(inout float3 rgb,float2 p){
 if(combatCount==0)return;
 uint tile=(uint(p.y)/16)*combatTileWidth+uint(p.x)/16;
 [loop]for(uint slot=0;slot<combatTileCapacity;++slot){
  uint index=combatTileGlyphs[tile*combatTileCapacity+slot];
  if(index==0xffffffff)break;
  CombatGlyph glyph=combatGlyphs[index];
  float2 origin=float2(glyph.x,glyph.y);
  float3 tint=float3((glyph.color>>16)&255,(glyph.color>>8)&255,glyph.color&255)/255.;
  float coverage=0;
  if(glyph.kind==4){
   float2 end=origin+float2(glyph.dx,glyph.dy);
   if(any(p<min(origin,end)-2)||any(p>max(origin,end)+2))continue;
   coverage=segmentCoverage(p,origin,end,.45+.10*glyph.family)*glyph.strength;
  }else{
   float2 delta=p-origin;
   if(any(abs(delta)>9))continue;
   float2 direction=normalize(float2(glyph.dx,glyph.dy)+.0001);
   float2 axis=direction,side=float2(-axis.y,axis.x);
   float reach=3.5+glyph.family*.45;
   float along=dot(delta,axis),across=dot(delta,side);
   if(glyph.kind==0){
    coverage=(along>=0 && along<=reach)?saturate(1.25-abs(across)*1.8)*(.25+.75*(1-along/reach)):0;
   }else if(glyph.kind==1){
    float back=saturate((-along)/reach);
    coverage=(along<=0 && along>=-reach)?saturate(.9-abs(across)*2.2)*back:0;
   }else if(glyph.kind==2){
    float radius=2+glyph.family*.35,radial=length(delta);
    coverage=saturate(1.1-abs(radial-radius)*1.6)+saturate(1.15-abs(across)*2)*saturate(1.3-abs(along))*.45;
   }else{
    float reflected=dot(delta,float2(-axis.y,axis.x));
    float left=abs(reflected-.55*dot(delta,axis)),right=abs(reflected+.55*dot(delta,axis));
    coverage=(dot(delta,axis)>0 && dot(delta,axis)<reach)?saturate(1.1-min(left,right)*1.8):0;
   }
   coverage*=glyph.strength;
  }
  rgb=lerp(rgb,tint,saturate(coverage*.58));
  rgb+=tint*saturate(coverage)*.12;
 }
}
// Ray-traced bounce light (phase 1): world-locked 2D radiance cascades over the
// light-map plane. giScene writes an emitter field (identified blast pixels only;
// translucent so light never piles up) and a bounce field
// (art albedo times the DXR direct irradiance, plus lit actors). giCascade marches
// each cascade's ray interval top-down and merges the parent cascade; level 0 is
// read here as indirect irradiance. Probe grids are anchored to world multiples of
// their spacing so cascade structure does not crawl during camera pans.
cbuffer GiParams : register(b1) {
 uint giLevel,giLevels,giEnabled;float giEmitHeight;
 float giGain,giEmit,giFlatten,giFalloff;
 float giOcclude,giSpriteBounce,giBounceScale,giFogGain;
 int2 giCamera; float giPadA; uint giPadB;
 // Light-emitting sprite boxes (x0,y0,x1,y1): the explosion lights already
 // submitted to DXR, then giPadB non-emitting projectile boxes.
 uint giEmitterCount,giFogOn; float giFogHaze,giFogSmoke;
 float4 giEmitters[64];
 // Light colour (rgb) and strength (a) of the first 24 emitters (DXR lights).
 float4 giEmitterColor[24];
};
bool giEmitterAt(uint2 p){
 float2 q=float2(p)+.5;
 for(uint i=0;i<giEmitterCount;++i)
  if(all(q>=giEmitters[i].xy) && all(q<giEmitters[i].zw))return true;
 return false;
}
// Analytic emission of the light emitters: a soft disc in the light's colour,
// strongest at its centre. Several overlapping fires add (capped).
float4 giEmitterGlow(uint2 p){
 float2 q=float2(p)+.5;float4 e=0;
 for(uint i=0;i<min(giEmitterCount,24u);++i){
  float4 b=giEmitters[i];
  if(any(q<b.xy) || any(q>=b.zw))continue;
  float2 c=(b.xy+b.zw)*.5,r=(b.zw-b.xy)*.5;
  float d=saturate(1-length((q-c)/r));d*=d;
  float3 col=giEmitterColor[i].rgb;
  e+=float4(col*col*giEmit*2.8*d*giEmitterColor[i].a,d*.65*saturate(giEmitterColor[i].a*2));
 }
 return float4(e.rgb,min(e.a,.9));
}
// Projectile boxes (giPadB of them, after the emitters) never emit light.
bool giProjectileAt(uint2 p){
 float2 q=float2(p)+.5;
 for(uint i=giEmitterCount;i<min(giEmitterCount+giPadB,64u);++i)
  if(all(q>=giEmitters[i].xy) && all(q<giEmitters[i].zw))return true;
 return false;
}
Texture2D<float4> giCascadeRead : register(t18);
Texture2D<float2> giLuma : register(t19);
Texture2D<float4> giEmitField : register(t20);
Texture2D<float4> giBounceField : register(t21);
uint2 giProbes(uint level){
 uint s=1u<<level;
 return uint2((width+s-1)/s+1,(height+s-1)/s+1);
}
// Bounce light is energy the direct map already carries: the art's tone match
// (room_exposure) holds when the indirect share is folded back into the total.
static const float GiShare=.2;
float giKeep(float share){return giEnabled?1/(1+GiShare*share*giGain):1;}
// Directional L1 Radiance Cascades GI: preserves both total bounce irradiance
// and the dominant incoming bounce direction from Cascade 0's four angular sectors.
void giIrradianceDir(uint2 p,out float3 avg,out float2 domDir){
 avg=0;domDir=0;
 if(!giEnabled)return;
 uint2 probes=giProbes(0);
 float3 q0=giCascadeRead.Load(int3(uint2(0,0)*probes+p,0)).rgb; // +x, +y
 float3 q1=giCascadeRead.Load(int3(uint2(1,0)*probes+p,0)).rgb; // -x, +y
 float3 q2=giCascadeRead.Load(int3(uint2(0,1)*probes+p,0)).rgb; // -x, -y
 float3 q3=giCascadeRead.Load(int3(uint2(1,1)*probes+p,0)).rgb; // +x, -y
 avg=(q0+q1+q2+q3)*(.25*giGain);
 const float3 lw=float3(.2126,.7152,.0722);
 float l0=dot(q0,lw),l1=dot(q1,lw),l2=dot(q2,lw),l3=dot(q3,lw);
 float sumL=l0+l1+l2+l3;
 if(sumL>1e-3){
  float2 v=float2(l0-l1-l2+l3,l0+l1-l2-l3)*.70710678;
  domDir=v/max(sumL,.05);
 }
}
float3 giIrradiance(uint2 p){
 float3 avg;float2 unused;
 giIrradianceDir(p,avg,unused);
 return avg;
}
// Painted-in shading: compare local (16 px) and regional (64 px) background
// luminance and pull the art part-way back towards its regional level, so DXR and
// bounce light are not applied on top of light already painted into the artwork.
float giAlbedoScale(uint2 p){
 if(!giEnabled || giFlatten<=0)return 1;
 float2 uv=(float2(p)+.5)/float2(width,height);
 float2 local=giLuma.SampleLevel(smokeSampler,uv,4.);
 float2 region=giLuma.SampleLevel(smokeSampler,uv,6.);
 if(local.y<.25 || region.y<.25)return 1;
 float l=local.x/local.y,r=region.x/region.y;
 return clamp(pow(max(r,.03)/max(l,.03),giFlatten),.85,1.18);
}
float3 srgbToLinear(float3 c){c=max(c,0);return lerp(c/12.92,pow((c+.055)/1.055,2.4),step(.04045,c));}
float3 linearToSrgb(float3 c){c=max(c,0);return lerp(c*12.92,1.055*pow(c,1./2.4)-.055,step(.0031308,c));}
// Highlight-only Khronos PBR Neutral tone mapper: zero black-toe crush on dark
// arcade pixels while smoothly rolling off HDR blasts and highlights to white.
float3 pbrNeutralTonemap(float3 color){
 const float startCompression=0.78,desaturation=0.15;
 color=max(color,0);
 float peak=max(color.r,max(color.g,color.b));
 if(peak<startCompression)return color;
 const float d=1.0-startCompression;
 float newPeak=1.0-d*d/(peak+d-startCompression);
 color*=newPeak/peak;
 float g=1.0-1.0/(desaturation*(peak-newPeak)+1.0);
 return lerp(color,newPeak.xxx,g);
}
bool dxrHiRes(){return width<=560 && height<=256;}
// Full native-resolution ray-traced in-scatter (dxr_lighting.hlsl inscatter),
// stored at (1152, 512) in hiRes mode or half-res at (560, 0) in fallback.
float3 giVolumetric(uint2 p){
 if(dxrHiRes()){
  // Gentle 3x3 cross tent to smooth residual temporal blue noise at native res.
  float3 c=dxrLight.Load(int3(int2(1152,512)+int2(p),0)).rgb*.5;
  c+=dxrLight.Load(int3(int2(1152,512)+clamp(int2(p)+int2(-1,0),int2(0,0),int2(width-1,height-1)),0)).rgb*.125;
  c+=dxrLight.Load(int3(int2(1152,512)+clamp(int2(p)+int2(1,0),int2(0,0),int2(width-1,height-1)),0)).rgb*.125;
  c+=dxrLight.Load(int3(int2(1152,512)+clamp(int2(p)+int2(0,-1),int2(0,0),int2(width-1,height-1)),0)).rgb*.125;
  c+=dxrLight.Load(int3(int2(1152,512)+clamp(int2(p)+int2(0,1),int2(0,0),int2(width-1,height-1)),0)).rgb*.125;
  return c;
 }
 uint2 halfSize=uint2((width+1)/2,(height+1)/2);
 float2 q=(float2(p)+.5)*.5-.5;
 int2 b=int2(floor(q));float2 f=q-float2(b);
 float3 s=0;
 [unroll]for(uint j=0;j<4;++j){
  int2 o=int2(j&1,j>>1);
  int2 c=clamp(b+o,int2(0,0),int2(halfSize)-1);
  s+=dxrLight.Load(int3(int2(560,0)+c,0)).rgb*((o.x?f.x:1-f.x)*(o.y?f.y:1-f.y));
 }
 return s;
}
float3 sampleGroundLight(uint2 p,bool frontWall,float4 roomFloor){
 if(dxrHiRes()){
  int2 base=int2(p)*2;
  int minY=frontWall?int(ceil((roomFloor.y+roomFloor.w-.5)*2.)):0;
  int2 hi=int2(width*2-1,height*2-1);
  float3 s=0;
  [unroll]for(int dy=0;dy<2;++dy)[unroll]for(int dx=0;dx<2;++dx){
   int2 q=clamp(base+int2(dx,dy),int2(0,minY),hi);
   s+=dxrDenoised.Load(int3(q,0)).rgb;
  }
  return s*.25;
 }
 return dxrDenoised.Load(int3(clamp(int2(p),int2(0,0),int2(width-1,height-1)),0)).rgb;
}
float3 sampleGroundSpec(uint2 p,bool frontWall,float4 roomFloor){
 if(dxrHiRes()){
  int2 base=int2(p)*2;
  int minY=frontWall?int(ceil((roomFloor.y+roomFloor.w-.5)*2.)):0;
  int2 hi=int2(width*2-1,height*2-1);
  float3 s=0;
  [unroll]for(int dy=0;dy<2;++dy)[unroll]for(int dx=0;dx<2;++dx){
   int2 q=clamp(base+int2(dx,dy),int2(0,minY),hi);
   s+=dxrSpecDenoised.Load(int3(q,0)).rgb;
  }
  return s*.25;
 }
 return dxrSpecDenoised.Load(int3(clamp(int2(p),int2(0,0),int2(width-1,height-1)),0)).rgb;
}
float2 sampleLightGrad(uint2 p){
 int2 pL=clamp(int2(p)-int2(1,0),int2(0,0),int2(width-1,height-1));
 int2 pR=clamp(int2(p)+int2(1,0),int2(0,0),int2(width-1,height-1));
 int2 pU=clamp(int2(p)-int2(0,1),int2(0,0),int2(width-1,height-1));
 int2 pD=clamp(int2(p)+int2(0,1),int2(0,0),int2(width-1,height-1));
 uint scale=dxrHiRes()?2u:1u;
 const float3 lw=float3(.2126,.7152,.0722);
 float lL=dot(dxrDenoised.Load(int3(pL*int(scale),0)).rgb,lw);
 float lR=dot(dxrDenoised.Load(int3(pR*int(scale),0)).rgb,lw);
 float lU=dot(dxrDenoised.Load(int3(pU*int(scale),0)).rgb,lw);
 float lD=dot(dxrDenoised.Load(int3(pD*int(scale),0)).rgb,lw);
 return float2(lR-lL,lD-lU);
}
float3 giGround(float3 rgb,uint2 p,float3 groundLight,float3 groundSpec,float specBase,float specScale,
                float3 giAvg,float2 giDir,inout float2 cachedLightGrad,inout bool hasLightGrad){
 float3 linAlbedo=srgbToLinear(rgb)*giAlbedoScale(p);
 float4 surf=surfaceMap.Load(int3(p,0));
 float2 mn=surf.xy;
 float rough=surf.z;
 // Directional micro-relief from local light-field gradient so floor grates,
 // tile seams, blast craters, ripples and rivets catch 3D shading toward active lights.
 float3 gL=groundLight;
 if(dot(mn,mn)>1e-4){
  if(!hasLightGrad){cachedLightGrad=sampleLightGrad(p);hasLightGrad=true;}
  float relief=clamp(dot(mn,cachedLightGrad)*2.8,-0.24,0.32);
  gL*=1.0+relief;
 }
 // Directional Radiance Cascades GI: bounce light bump-maps floor micro-normals too!
 float giRelief=dot(mn,mn)>1e-4 ? (1.0+clamp(dot(mn,giDir)*0.82,-0.24,0.48)) : 1.0;
 // Wetness & roughness-coupled specular: glossy crimson sheen on wet blood/oil without blowing out to white.
 float wetBoost=lerp(1.25,0.35,saturate(rough));
 float microGlint=1.0+saturate(mn.x*0.38-mn.y*0.58)*lerp(0.55,0.16,saturate(rough));
 float3 specCol=groundSpec*(specBase+specScale*linAlbedo)*wetBoost*microGlint;
 return linAlbedo*(gL+giAvg*giRelief)*giKeep(1)+specCol;
}
// Non-DXR dynamic colored lighting from fire, explosions, flames and muzzle flashes.
// Evaluates 3D floor/wall/sprite normals, grazing rim backlight on sprites, and
// 2D shadow occlusion against arena solids so firelight interacts with the world
// even when hardware ray tracing is off.
void evalDynamicFixtures(uint2 pid,float2 pixel,bool visibleSprite,float4 roomFloor,
                         out float3 dynDiff,out float3 dynSpec){
 dynDiff=0;dynSpec=0;
 uint count=min(fixtureCount,6u);
 if(count==0)return;
 float3 P=float3(pixel,0),N=float3(0,0,1);
 bool isWall=false;
 if(visibleSprite){
  P=float3(pixel.x,pixel.y+18.,18.);
  float2 grad=0;
  [unroll]for(int dy=-2;dy<=2;++dy){
   [unroll]for(int dx=-2;dx<=2;++dx){
    if(dx==0 && dy==0)continue;
    int2 q=int2(pid)+int2(dx,dy);
    bool inside=q.x>=0 && q.y>=0 && q.x<int(width) && q.y<int(height) && spriteInkAt(q);
    if(!inside){float2 d=float2(dx,dy);grad+=d/dot(d,d);}
   }
  }
  N=normalize(float3(grad.x*.36,.66+grad.y*.22,.64-grad.y*.14));
 }else if(roomFloor.z>0 && roomFloor.w>0){
  bool spanX=pixel.x>=roomFloor.x-30. && pixel.x<=roomFloor.x+roomFloor.z+30.;
  if(spanX && pixel.y<roomFloor.y && pixel.y>=roomFloor.y-44.){
   P=float3(pixel.x,roomFloor.y+.6,roomFloor.y-pixel.y);
   N=float3(0,1,0);isWall=true;
  }else if(pixel.y>=roomFloor.y && pixel.y<roomFloor.y+roomFloor.w){
   if(pixel.x<roomFloor.x && pixel.x>=roomFloor.x-30.){
    P=float3(pixel.x,pixel.y,min(roomFloor.x-pixel.x,30.)*.65);
    N=normalize(float3(.70,0,.71));isWall=true;
   }else if(pixel.x>=roomFloor.x+roomFloor.z && pixel.x<roomFloor.x+roomFloor.z+30.){
    P=float3(pixel.x,pixel.y,min(pixel.x-(roomFloor.x+roomFloor.z),30.)*.65);
    N=normalize(float3(-.70,0,.71));isWall=true;
   }
  }
 }
 const float3 viewDir=float3(0,.70710678,.70710678);
 uint solidCount=min((uint)gates.w,32u);
 float solidShift=sourceMode==2?68.:0.;
 for(uint i=0;i<count;++i){
  float4 p0=fixtures[i*2],c0=fixtures[i*2+1];
  if(c0.w<=.01 || p0.w<=1.)continue;
  float3 delta=p0.xyz-P;
  float dist=max(length(delta),.25);
  float x=dist/p0.w;
  if(x>=1.)continue;
  float x2=x*x,win=saturate(1.-x2*x2);
  float att=c0.w*win*win/(1.+x2*4.2);
  float3 dir=delta/dist;
  float4 d0=fixtureDir[i];
  if(d0.w>-1.){
   float cosInner=fixtureInner[i/4][i%4];
   att*=smoothstep(d0.w,cosInner,dot(-dir,d0.xyz));
   if(att<=0.)continue;
  }
  float wrap=saturate((dot(N,dir)+(visibleSprite?.28:.14))/(visibleSprite?1.28:1.14));
  float vis=1.;
  if(!visibleSprite && solidCount>0){
   float2 seg=p0.xy-pixel;
   float2 inv=1./float2(abs(seg.x)<1e-4?1e-4:seg.x,abs(seg.y)<1e-4?1e-4:seg.y);
   for(uint s=0;s<solidCount;++s){
    float4 b=solids[s];
    float2 lo=b.xy+float2(solidShift,0),hi=lo+b.zw;
    if(all(pixel>=lo) && all(pixel<=hi))continue;
    float2 t0=(lo-pixel)*inv,t1=(hi-pixel)*inv;
    float tn=max(min(t0.x,t1.x),min(t0.y,t1.y));
    float tf=min(max(t0.x,t1.x),max(t0.y,t1.y));
    if(tf>max(tn,.04) && tn<.96){vis*=.28;break;}
   }
  }
  float3 H=normalize(dir+viewDir);
  float spec=pow(saturate(dot(N,H)),visibleSprite?18.:24.)*(visibleSprite?.35:.28)*saturate(dot(N,dir));
  float rim=0.;
  if(visibleSprite){
   float fresnel=pow(1.-saturate(dot(N,viewDir)),2.);
   float back=saturate(.75-dot(N,dir)*.60)*saturate(dot(-dir,viewDir)+.75);
   rim=fresnel*back*.85;
  }
  float gain=(isWall?1.15:1.)*vis;
  dynDiff+=c0.rgb*(att*wrap*gain);
  dynSpec+=c0.rgb*(att*(spec+rim)*gain);
 }
 float peak=max(dynDiff.r,max(dynDiff.g,dynDiff.b));
 if(peak>2.)dynDiff*=(2.+(peak-2.)/(1.+(peak-2.)*.6))/peak;
}
// Ultra+ works on the native pixel grid. The material proxy follows the
// displayed cel, including palette swaps, without a second atlas of ROM art.
float3 studioAccent(uint mood){
 switch(mood&255u){
 case 7:return float3(1,.49,.13);
 case 8:return float3(1,.075,.17);
 case 9:return float3(.23,1,.39);
 case 10:return float3(.79,.28,1);
 default:return roomTint(mood)*float3(.55,.92,1);
 }
}
float celHeight(int2 q,uint bank){
 if(!spriteInkAt(q))return 0;
 uint pen=arcade.Load(int3(q-int2(sourceMode==2?68:0,0),0));
 if((pen&4032)!=bank)return 0;
 return .38+.62*dot(decoded(originalPixel(uint2(q))),float3(.28,.57,.15));
}
float3 studioCel(float3 lit,float3 albedo,int2 q,uint ink,float3 accent,float2 key){
 uint bank=ink&4032;
 float2 slope=float2(celHeight(q-int2(1,0),bank)-celHeight(q+int2(1,0),bank),
                     celHeight(q-int2(0,1),bank)-celHeight(q+int2(0,1),bank));
 float3 N=normalize(float3(slope*1.7,1));
 float peak=max(albedo.r,max(albedo.g,albedo.b));
 float chroma=peak-min(albedo.r,min(albedo.g,albedo.b));
 float metal=(1-smoothstep(.055,.23,chroma))*smoothstep(.12,.48,peak);
 float skin=smoothstep(.05,.28,albedo.r-albedo.b)*smoothstep(.12,.42,albedo.g);
 float3 L=normalize(float3(key,1));
 float3 H=normalize(L+float3(0,0,1));
 float glint=pow(saturate(dot(N,H)),lerp(12.,52.,metal));
 float facing=dot(N.xy,L.xy);
 float3 edge=lerp(accent,float3(1,.64,.38),skin);
 return lit*(1+facing*.32)+edge*(max(0.,facing)*.16+glint*(.025+.34*metal))*smoothstep(.04,.35,peak);
}
// All dimensions are in room-local pixels so a scroll cannot move the
// machining, recessed joints or light strips relative to the doors.
float3 studioDeck(float3 rgb,int2 pos,float2 xy,float2 span,uint mood,float pulse,float4 boss,float4 death){
 float2 uv=xy/span;
 float2 inset=min(xy,span-xy);
 float border=min(inset.x,inset.y);
 float2 panel=frac(xy/float2(48,32))*float2(48,32);
 float2 edge=min(panel,float2(48,32)-panel);
 float seam=min(edge.x,edge.y);
 float3 tint=studioAccent(mood);
 bool steady=(uint(studioAim.w)&1)!=0;
 bool gentle=(uint(studioAim.w)&2)!=0;
 float t=steady?0.:float(tick)*.016;
 if(gentle)pulse=0;
 float brushed=hash(float2(floor(xy.x/8),floor(xy.y)))-.5;
 float plate=hash(floor(xy/float2(48,32)))-.5;
 float bevel=seam<1?-.32:seam<2?(panel.x<2||panel.y<2?.18:-.12):0;
 float stud=all(abs(edge-3.5)<.51)?-.32:0;
 float material=1-smoothstep(.04,.16,max(rgb.r,max(rgb.g,rgb.b))-min(rgb.r,min(rgb.g,rgb.b)));
 rgb*=1+material*(bevel+stud+.095*plate+.048*brushed);
 rgb*=.68+.32*smoothstep(0,13,border);
 float along=inset.x<inset.y?xy.y:xy.x;
 float chase=frac(along/96.-t*.68);
 float strip=(border>=2 && border<3 && frac(along/12)<.76)?1.:0.;
 float spill=exp2(-border*.32);
 // An impact at the strip or its feed can knock out a whole 12px section.
 if(border<12 && (mask&32768)){
  int2 alongDir=inset.x<inset.y?int2(0,1):int2(1,0);
  int2 feed=pos+floorOrigin+alongDir*(6-int(floor(along))%12);
  uint damage=stains.Load(int3(feed,0));
  uint kind=(damage>>8)&15;
  if(kind==4 || kind==15){
   float shortOut=gentle?0.:saturate(1-stainAge(damage)/75.);
   strip*=.04+shortOut*smoothstep(.5,.85,sin(t*23+along));
   spill*=.14;
   rgb+=float3(.18,.32,.46)*shortOut*saturate(1-length(float2(pos+floorOrigin-feed))*.32);
  }
 }
 // Vented inserts sit in alternating corner plates. Their rotor is seen
 // through the slots only, with a one-pixel lip and a dark recessed bed.
 if(inset.x>12 && inset.x<34 && inset.y>12 && inset.y<26 && material>.6){
  float2 v=inset-float2(23,19);
  float rim=max(abs(v.x)/10,abs(v.y)/6);
  float blade=sin(t*1.8),c=cos(t*1.8);
  float2 rotor=float2(v.x*c-v.y*blade,v.y*c+v.x*blade);
  if(rim<1 && int(inset.x)%3!=0){
   float vane=saturate(1-min(abs(rotor.x),abs(rotor.y))*.7);
   rgb=rgb*(.29+.31*vane)+tint*.035*vane;
  }else if(rim<1.16)rgb*=v.y<0?1.24:.79;
 }
 float3 lamp=lerp(tint,float3(1,.74,.25),((mood&255)==10)?chase:0.);
 rgb+=lamp*(strip*(fullResFx?.16:.54)+spill*.115)*(.62+.38*smoothstep(.52,1,chase)+.18*pulse);
 // Paired moving spots with a soft penumbra.
 float2 centre=float2(.27+.16*sin(t*.57),.46+.23*sin(t*.83));
 float2 a=(uv-centre)*float2(5.5,3.2),b=(uv-1+centre)*float2(5.5,3.2);
 float r=min(dot(a,a),dot(b,b));
 float spot=1-smoothstep(.24,1.25,r);
 rgb+=tint*spot*(.035+.18*rgb);
 if(!gentle && (boss.z>0 || death.z>0)){
   float d=length(xy-span*.5);
   float sweep=saturate(1-abs(frac(d/84.-t*.85)-.5)*13);
   rgb+=lamp*(sweep*.085*saturate(boss.z)+spill*.30*death.z);
 }
 return rgb;
}
// Use the same observed contestant, prize and exit coordinates as the studio
// rig. Falling foil is drawn behind gameplay ink, once per native pixel.
float3 studioShow(float3 rgb,float2 p,float4 deck,uint mood){
 float2 d=(p-studioAim.xy)/float2(48,27);
 float pool=saturate(1-dot(d,d));
 float3 accent=studioAccent(mood);
 bool cleared=studioAim.z>0;
 float3 lamp=cleared?float3(1,.76,.31):accent;
 rgb+=lamp*pool*pool*(.054+.32*rgb);
 if(!cleared || (uint(studioAim.w)&1)!=0)return rgb;
 float t=tick*.016;
 float2 q=p-deck.xy;
 float lane=floor(q.x/14);
 float seed=hash(float2(lane,17));
 q.y-=t*(23+seed*23)+seed*81;
 float2 cell=float2(lane,floor(q.y/52));
 float h=hash(cell);
 float2 local=q-cell*float2(14,52)-float2(7+4*sin(t*2.8+h*32),5+42*h);
 if(abs(local.x)<.54+abs(sin(t*4+h*25)) && abs(local.y)<.85)
  rgb=lerp(rgb,h<.33?float3(.98,.35,.56):h<.67?float3(.36,.94,1):float3(1,.82,.25),.82);
 return rgb;
}
// Room lamps, blast light, cast shadows and the HUD drop shadow on a floor or wall pixel.
// Share of the room's light left to the stain film under the figures' cast shadows; they fill in beside a blast.
float3 filmShadow(int2 p,float3 fx){
 return 1-testGfxShadow(p)*(.34+.12*visualLevel(2))*float3(1,.98,.92)*saturate(1-max(fx.r,max(fx.g,fx.b))*.45);
}
float3 testGfxGround(int2 p,float3 rgb,float4 room,float3 fx){
 float2 pixel=float2(p)+.5;
 float3 light=testGfxRoomLight(pixel,room);
 uint level=visualLevel(2);
 if(level && casterCount && room.z>0 && all(pixel>=room.xy) && all(pixel<room.xy+room.zw)){
  float shade=testGfxShadow(p)*(.34+.12*level);
  // Shadows keep a trace of the cool ambient light and fill in beside a blast.
  light*=1-shade*float3(1,.98,.92)*saturate(1-max(fx.r,max(fx.g,fx.b))*.45);
 }
 rgb=testGfxRelight(rgb,light+fx*1.5)+fx*(fullResFx?.10:.035);
 testGfxHudHalo(p,rgb);
 return rgb;
}
[numthreads(8,8,1)] void composite(uint3 id:SV_DispatchThreadID) {
 if(id.x>=width||id.y>=height)return;
 if(backPass && motionTags.Load(int3(id.xy,0))==0u)return;
 uint original=originalPixel(id.xy);
 if(sourceMode==2 && (id.x<68 || id.x>=478)) {
  outputImage[id.xy]=original;
  outputHdr[id.xy]=float4(srgbToLinear(decoded(original)),0);
  return;
 }
 int2 nativePixel=int2(id.xy)-int2(sourceMode==2?68:0,0);
 uint ink=pixelCoverage && sourceMode!=3?arcade.Load(int3(nativePixel,0)):0;
 bool visibleSprite=(ink&4096)!=0,wallInk=(ink&0x9000)==0x8000;
 uint hudBits=hudCount?shadows[id.xy]:0;
 bool studio=(visualLevels&(1u<<14))!=0;
 bool protectedHud=(hudBits&8)!=0;
 bool scorePanel=(hudBits&32)!=0 && !protectedHud;
 // Hardware ray-traced room light (dxr_lighting.hlsl): HDR irradiance multiplies
 // the art; specular adds. Bright unmatched sprite pixels stay emissive.
 bool dxrOn=(mask&(1u<<21)) && !protectedHud;
 bool testGfx=(mask&(1u<<30))!=0;
 fxFloorLight=(mask&(1u<<21))?.15:1.;
 float2 pixel=float2(id.xy)+.5;
 bool departing=oldFloor.z>0 && all(pixel>=oldFloor.xy-float2(30,44)) &&
                all(pixel<oldFloor.xy+oldFloor.zw+float2(30,15));
 float4 roomFloor=departing?oldFloor:cinemaFloor;
 bool frontWall=roomFloor.z>0 && pixel.x>=roomFloor.x-30 && pixel.x<roomFloor.x+roomFloor.z+30 &&
                pixel.y>=roomFloor.y+roomFloor.w && pixel.y<roomFloor.y+roomFloor.w+11 || wallInk;
 float3 groundLight=1,groundSpec=0;
 bool hasGroundLight=false;
 float3 spriteHdr=0;
 bool hasSpriteHdr=false;
 float3 cachedGiAvg=0;float2 cachedGiDir=0;bool hasGi=false;
 float2 cachedLightGrad=0;bool hasLightGrad=false;
 uint spriteBaseX=dxrHiRes()?1152u:1024u;
 uint spriteSpecY=dxrHiRes()?256u:512u;
 if(dxrOn){
  if(!visibleSprite){
   groundLight=sampleGroundLight(id.xy,frontWall,roomFloor);
   hasGroundLight=true;
   groundSpec=sampleGroundSpec(id.xy,frontWall,roomFloor);
  }else{
   float4 body=dxrLight.Load(int3(id.xy+uint2(spriteBaseX,0),0));
   uint tag=uint(round(body.a*255));
   uint palBank=(ink&4032u)>>6u;
   bool isTurret=(palBank==50u || palBank==51u || palBank==54u || palBank==58u);
   float3 inkColor=srgbToLinear(float3((original>>16)&255,(original>>8)&255,original&255)/255.);
   float3 lit;
   if(tag && (tag&127)==1+palBank){
    // Edge-aware tent: average only receivers of this same sprite.
    float3 shine=0;float weight=0;float3 bodySum=0;
    [unroll]for(int by=-1;by<=1;++by)[unroll]for(int bx=-1;bx<=1;++bx){
     int2 at=clamp(int2(id.xy)+int2(bx,by),int2(0,0),int2(width-1,height-1));
     float4 n=dxrLight.Load(int3(at+int2(spriteBaseX,0),0));
     if(uint(round(n.a*255))!=tag)continue;
     float w=(2-abs(bx))*(2-abs(by))/16.;
     bodySum+=n.rgb*w;weight+=w;
     shine+=dxrLight.Load(int3(at+int2(spriteBaseX,spriteSpecY),0)).rgb*w;
    }
    body.rgb=bodySum/max(weight,1e-4);shine/=max(weight,1e-4);
    giIrradianceDir(id.xy,cachedGiAvg,cachedGiDir);hasGi=true;
    if(isTurret){
     // Turrets emit zero light/bloom: keep chassis and accents crisp strictly below the HDR bloom knee.
     lit=min(inkColor*min(body.rgb+cachedGiAvg*giSpriteBounce*.25,float3(1.,1.,1.))*giKeep(giSpriteBounce),float3(.86,.86,.86));
    }else{
     // Directional GI wrap on sprites: nearby fires & neon tint the facing silhouette edge!
     float2 sEdge=float2((spriteInkAt(int2(id.xy)-int2(1,0))?0.:-1.)+(spriteInkAt(int2(id.xy)+int2(1,0))?0.:1.),
                         (spriteInkAt(int2(id.xy)-int2(0,1))?0.:-1.)+(spriteInkAt(int2(id.xy)+int2(0,1))?0.:1.));
     float giWrap=1.0+clamp(dot(sEdge,cachedGiDir)*0.55,-0.16,0.48);
     lit=inkColor*(body.rgb+cachedGiAvg*giWrap*giSpriteBounce)*giKeep(giSpriteBounce)+shine*((tag&128)?.68:.28);
    }
   }else{
    groundLight=sampleGroundLight(id.xy,frontWall,roomFloor);
    hasGroundLight=true;
    float k=giProjectileAt(id.xy)?1:.55*(1-smoothstep(.55,.95,max(inkColor.r,max(inkColor.g,inkColor.b))));
    lit=inkColor*lerp(float3(1,1,1),min(groundLight,1.35),k);
    if(isTurret)lit=min(lit,float3(.86,.86,.86));
   }
   if(studio && !isTurret && tag && (tag&127)==1+palBank){
    cachedLightGrad=sampleLightGrad(id.xy);hasLightGrad=true;
    float2 key=clamp(cachedLightGrad*2.,-1.,1.)+float2(-.58,-.74);
    lit=studioCel(lit,linearToSrgb(inkColor),int2(id.xy),ink,studioAccent(departing?oldMood:roomMood),key);
   }
   spriteHdr=lit;
   hasSpriteHdr=true;
   uint3 c8=(uint3)(saturate(linearToSrgb(pbrNeutralTonemap(lit)))*255+.5);
   original=(c8.x<<16)|(c8.y<<8)|c8.z;
  }
 }
 float3 nonDxrDiff=0,nonDxrSpec=0;
 bool hasNonDxrDyn=!dxrOn && !testGfx && !protectedHud && fixtureCount>0;
 if(hasNonDxrDyn){
  evalDynamicFixtures(id.xy,pixel,visibleSprite,roomFloor,nonDxrDiff,nonDxrSpec);
  if(visibleSprite && !scorePanel && any(nonDxrDiff+nonDxrSpec>1e-4)){
   float3 lin=srgbToLinear(float3((original>>16)&255,(original>>8)&255,original&255)/255.);
   float3 lit=lin*(1.+nonDxrDiff)+nonDxrSpec*.35;
   uint3 c8=(uint3)(saturate(linearToSrgb(pbrNeutralTonemap(lit)))*255+.5);
   original=(c8.x<<16)|(c8.y<<8)|c8.z;
  }
 }
 // Native grid: ground light is applied after stains, debris and brass (testGfxGround
 // below), so everything lying on the floor shares the same pools and shadows.
 float3 fxLight=0;float2 fxLightDir=0;
 bool nativeGround=false;
 if(testGfx && !protectedHud && !scorePanel){
  float3 baseRgb=testGfxDecode(original);
  float heatAmt;
  testGfxGatherLight(pixel,fxLight,fxLightDir,heatAmt,!visibleSprite && roomFloor.z>0 && all(pixel>=roomFloor.xy) && all(pixel<roomFloor.xy+roomFloor.zw));
  if(visibleSprite){
   uint selfPlayerPid=((visibleSprite && visualLevel(1)>0u) && casterCount>0u)?testGfxHumanPlayer(int2(id.xy)):0u;
   baseRgb*=testGfxActorLight(pixel,roomFloor);
   if(selfPlayerPid!=0u){
    testGfxHeroRim(int2(id.xy),selfPlayerPid,baseRgb,fxLight,fxLightDir);
   }else{
    // Williams-aware silhouette outline softening + directional 1px pixel-grid light wrap.
    float2 silN=testGfxSilhouetteNormal(int2(id.xy));
    float body=.55,edge=.9;
    [branch]if(fullResFx && any(fxLight>.01)){
     // The side towards the fire takes the light and the far side stays dark.
     edge=1.5;body=.62;
     uint who=casterCount?receiverMap[id.xy]:0;
     if(who && who<=casterCount){
      float4 box=casters[(who-1)*2];
      float2 n=(pixel-float2(box.x+box.z*.5+(sourceMode==2?68:0),box.y+box.w*.5))/max(box.zw*.5,2);
      body=lerp(.22,1.30,smoothstep(-.75,.80,dot(n,fxLightDir)));
     }
    }
    float luma=dot(baseRgb,float3(0.299,0.587,0.114));
    if(dot(silN,silN)>0.25){
     if(luma<=0.14){
      float3 bg=testGfxRelight(testGfxBackFloor(int2(id.xy)),testGfxRoomLight(pixel,roomFloor)+fxLight*1.5);
      // Pure black outer edge -> 48% translucent black; dark charcoal -> smooth floor melt.
      float3 softOutline=lerp(bg*(1.0-125.0/255.0),bg*0.58+baseRgb*0.42,smoothstep(0.03,0.08,luma));
      baseRgb=lerp(softOutline,baseRgb,smoothstep(0.03,0.14,luma));
     }else baseRgb=testGfxRelight(baseRgb,1+fxLight*(body+edge*saturate(dot(normalize(silN),fxLightDir))));
    }else baseRgb=testGfxRelight(baseRgb,1+fxLight*body);
   }
   // Write back to original (no early return) so sparks/fireballs still composite in front of sprites!
   uint3 s8=(uint3)(saturate(baseRgb)*255.0+0.5);
   original=(s8.x<<16)|(s8.y<<8)|s8.z;
  }else{
   nativeGround=true;
   uint3 t8=(uint3)(saturate(testGfxHeatHaze(int2(id.xy),baseRgb,heatAmt))*255.0+0.5);
   original=(t8.x<<16)|(t8.y<<8)|t8.z;
  }
 }
 if(testGfx && scorePanel){
  // The panel keeps its own colours but a blast beside it lights it like the floor around it.
  float heatAmt;
  testGfxGatherLight(pixel,fxLight,fxLightDir,heatAmt);
  if(any(fxLight>.004)){
   uint3 l8=(uint3)(saturate(testGfxRelight(testGfxDecode(original),1+fxLight*1.5))*255.0+0.5);
   original=(l8.x<<16)|(l8.y<<8)|l8.z;
  }
 }
 float3 cinemaRgb=float3((original>>16)&255,(original>>8)&255,original&255)/255.;
 uint pixelMood=departing?oldMood:roomMood;
 if(studio && !protectedHud && !scorePanel && roomFloor.z>0 && roomFloor.w>0){
  float2 xy=pixel-roomFloor.xy;
  if(!visibleSprite && !wallInk && all(xy>=0) && all(xy<roomFloor.zw))
   cinemaRgb=studioDeck(cinemaRgb,int2(id.xy),xy,roomFloor.zw,pixelMood,departing?oldPulse:cinemaPulse,departing?oldBoss:cinemaBoss,departing?oldDeath:cinemaDeath);
  // The clear show belongs to the cleared room, also while it scrolls away.
  if(departing==(studioAim.z>1.5) && !visibleSprite && !wallInk && all(xy>=0) && all(xy<roomFloor.zw) && (departing?oldQuality:cinemaQuality))
   cinemaRgb=studioShow(cinemaRgb,pixel,roomFloor,pixelMood);
  if(!dxrOn && visibleSprite && casterCount && receiverMap[id.xy])
   cinemaRgb=studioCel(cinemaRgb,cinemaRgb,int2(id.xy),ink,studioAccent(pixelMood),float2(-.58,-.74));
 }
 if(!testGfx){
  cinemaRgb=roomCinema(cinemaRgb,id.xy,protectedHud || (studio && scorePanel) || (visibleSprite && !scorePanel),departing);
  uint3 cinema8=(uint3)(saturate(cinemaRgb)*255+.5);
  original=(cinema8.x<<16)|(cinema8.y<<8)|cinema8.z;
 }
 if(fullResFx){
  float3 light=1;float show=protectedHud || scorePanel?0:1;
  float2 foot;float floorShare=wallFoot(pixel,roomFloor,foot);
  if(testGfx){
   light=testGfxRoomLight(pixel,roomFloor);
   if(nativeGround && visualLevel(2) && casterCount && roomFloor.z>0 && all(pixel>=roomFloor.xy) && all(pixel<roomFloor.xy+roomFloor.zw))
    light*=filmShadow(int2(id.xy),fxLight);
   light+=fxLight*1.5;
   [branch]if(floorShare>0 && show>0){
    float3 blast;float2 blastDir;float blastHeat;
    testGfxGatherLight(foot,blast,blastDir,blastHeat,true);
    float3 below=testGfxRoomLight(foot,roomFloor);
    if(visualLevel(2) && casterCount)below*=filmShadow(int2(foot),blast);
    light=lerp(light,below+blast*1.5,floorShare);
   }
  }else if(dxrOn){
   light=hasGroundLight?groundLight:sampleGroundLight(id.xy,frontWall,roomFloor);
   if(floorShare>0)light=lerp(light,sampleGroundLight(uint2(foot),false,roomFloor),floorShare);
  }else{
   light+=nonDxrDiff;
   [branch]if(floorShare>0 && hasNonDxrDyn){
    float3 footDiff,footSpec;
    evalDynamicFixtures(uint2(foot),foot,false,roomFloor,footDiff,footSpec);
    light=lerp(light,1+footDiff,floorShare);
   }
  }
  if(show>0 && !visibleSprite){
   // The dark of an open doorway is no void where the floor runs into it.
   show=doorSill(pixel,roomFloor)?1:drawnSurface(id.xy);
   // Most of what lies under a fallen player stays under him.
   if((mask&2048) && (restingBodies.Load(int3(int2(id.xy)+floorOrigin,0))>>24)==1)show*=.35;
  }
  filmLight[id.xy]=float4(light,show);
 }
 uint tile=(id.y/16)*tileWidth+id.x/16;
 uint overlays=tiles[tile*TileWords+54];
 bool spriteEffect=((overlays&1) && (mask&(1u<<20))) || (!fullResFx && (((overlays&2) && (mask&1024)) || ((overlays&4) && (mask&16))));
 bool protectedSprite=visibleSprite && !scorePanel && !spriteEffect;
 bool combatProtected=protectedHud || (visibleSprite && !scorePanel);
 if(protectedSprite || protectedHud || mask==0 ||
    id.x<4||id.x>=width-4||id.y<4||id.y>=height-4){
  if(dxrOn && !visibleSprite){
   if(!hasGi){giIrradianceDir(id.xy,cachedGiAvg,cachedGiDir);hasGi=true;}
   float3 litHdr=giGround(float3((original>>16)&255,(original>>8)&255,original&255)/255.,id.xy,groundLight,groundSpec,.42,0,cachedGiAvg,cachedGiDir,cachedLightGrad,hasLightGrad);
   if(!combatProtected){
    float3 sdr=linearToSrgb(pbrNeutralTonemap(litHdr));
    applyCombatGlyphs(sdr,float2(id.xy)+.5);
    litHdr=srgbToLinear(sdr);
   }
   outputHdr[id.xy]=float4(litHdr,0);
   uint3 c8=(uint3)(saturate(linearToSrgb(pbrNeutralTonemap(litHdr)))*255+.5);
   outputImage[id.xy]=(c8.x<<16)|(c8.y<<8)|c8.z;return;
  }
  float3 direct=float3((original>>16)&255,(original>>8)&255,original&255)/255.;
  if(hasNonDxrDyn && (!visibleSprite || scorePanel) && any(nonDxrDiff+nonDxrSpec>1e-4)){
   float3 lin=srgbToLinear(direct)*(1.+nonDxrDiff)+nonDxrSpec*.30;
   direct=linearToSrgb(pbrNeutralTonemap(lin));
  }
  if(nativeGround)direct=testGfxGround(int2(id.xy),direct,roomFloor,fxLight);
  if(!combatProtected)applyCombatGlyphs(direct,float2(id.xy)+.5);
  float3 hdrOut=hasSpriteHdr?spriteHdr:srgbToLinear(direct);
  if(visibleSprite){uint pb=(ink&4032u)>>6u;if(pb==50u || pb==51u || pb==54u || pb==58u)hdrOut=min(hdrOut,float3(.86,.86,.86));}
  outputHdr[id.xy]=float4(hdrOut,0);
  uint3 outDirect=(uint3)(saturate(direct)*255+.5);
  outputImage[id.xy]=(outDirect.x<<16)|(outDirect.y<<8)|outDirect.z;return;
 }
 if(dxrOn && !hasGroundLight){
  groundLight=sampleGroundLight(id.xy,frontWall,roomFloor);
 }
 if(dxrOn && !hasGi){
  giIrradianceDir(id.xy,cachedGiAvg,cachedGiDir);hasGi=true;
 }
 float3 sceneTint=dxrOn?min((groundLight+cachedGiAvg)*giKeep(1),2.6):
                  hasNonDxrDyn?min(1.+nonDxrDiff,2.4):1;
 float3 rgb=float3((original>>16)&255,(original>>8)&255,original&255)/255.;
 uint owner=casterCount?receiverMap[id.xy]:0;
 bool ground=!owner;
 if(pixelCoverage)ground=!visibleSprite && !wallInk;
 else if(owner)ground=casters[(owner-1)*2+1].w==4;
 float surface=-1; // computed once, only where a deposit exists
 float wetDeposit=0;
 if((mask&2048) && ground && !scorePanel){
  // Fallen player (stampCorpse): the floor under the later blood and debris.
  // Clipped to the floor: retail draws the front wall over a body that falls into it.
  uint body=restingBodies.Load(int3(int2(id.xy)+floorOrigin,0));
  bool covered=false; // without pixel coverage, foreground art boxes stand in (as for brass)
  for(uint i=0;!pixelCoverage && i<foregroundCount && !covered;i++){
   float4 box=foreground[i];
   covered=all(id.xy>=box.xy)&&all(id.xy<box.zw);
  }
  if((body>>24)==1 && !covered && floorPixel(id.xy))rgb=roomCinema(float3((body>>16)&255,(body>>8)&255,body&255)/255.,id.xy,false,departing);
 }
 uint contactLevel=visualLevel(2), materialLevel=visualLevel(3);
 // 2D background-pixel sprite rim halo removed: DXR/dynamic lights already shade
 // sprites directly, and adding a bright border to adjacent background pixels
 // produced light-blue outlines around characters on studio backdrops.
 if(!frontWall && !visibleSprite && !scorePanel && !testGfx && contactLevel && (shadows[id.xy]&16))
  rgb*=1-(.035+.025*contactLevel);
 if((mask&(2048|32768)) && ground && !scorePanel && !fullResFx){
  int2 wallCell=int2(id.xy);bool doorway=!doorCell(wallCell);
  uint mark=doorway?0:stains.Load(int3(wallCell+floorOrigin,0));
  bool sideWall;float rise=(mask&2048)?wallRise(float2(id.xy),sideWall):0;
  float soak=0;
  if(rise>0 && !doorway && wallCell.x==int(id.x) && (!mark || ((mark>>8)&15)==14)){
   uint source;soak=wallSoak(int2(id.xy),rise,sideWall,source);
   if(soak<.04)soak=0;
   else if(!mark)mark=(source&~4095u)|(14u<<8)|1u;
  }
  if(mark && (((mark>>8)&15)==4 || ((mark>>8)&15)==15 ? (mask&32768) : (mask&2048)) &&
     (wallStain((mark>>8)&15) || floorPixel(id.xy))){
   uint type=(mark>>8)&15;float coverage=(mark&255)/255.;float wet=wetness(mark);
   float age=stainAge(mark);
   if(type!=3 && type!=4 && type<9)coverage*=floorCoverage(id.xy);
   else coverage*=recessFade(id.xy);
   if(type==3)coverage*=saturate(age*.07-(1-coverage));
   surface=drawnSurface(id.xy);coverage*=surface;
   // Preserve fresh spray. Dry pigment settles into joints, exposing the
   // underlying deck and reducing contrast in heavily travelled areas.
   if(studio && type!=4 && type!=15){
    float2 joint=abs(frac((pixel-roomFloor.xy)/float2(48,32)+.5)-.5)*float2(48,32);
    float groove=1-smoothstep(.5,2,min(joint.x,joint.y));
    coverage*=lerp(1.,.19+.26*groove,smoothstep(65.,560.,age));
   }
   wetDeposit=max(wetDeposit,wet*coverage);
   if(type==15){
    // Persistent chipped bullet pockmark / floor & wall impact gouge.
    float rimEdge=saturate(1.-abs(coverage-.48)*3.8);
    float3 pit=lerp(float3(.04,.04,.045),float3(.48,.50,.54),rimEdge*.55);
    if(studio){
     float hot=1-smoothstep(0.,42.,age);
     rgb+=float3(1,.39,.085)*hot*rimEdge*.48;
    }
    rgb=lerp(rgb,pit*(.65+dot(rgb,float3(.3,.55,.15))),coverage*.86);
   }else if(type==14){
    // Wall film: absorptive, so the wall's panels and rivets stay readable.
    // Fresh spray is glossy arterial red; it oxidises brown over ~2 minutes and
    // the run grows downward as lower (fainter) cells are revealed.
    float reveal=saturate(age*.05-(1-coverage)*1.6);
    float c=max(coverage*reveal*wallReach(rise,sideWall,wallCell+floorOrigin),soak*surface*recessFade(id.xy));
    if(sideWall)c*=sideDoorFade(float2(id.xy));
    float fresh=pow(saturate(1-age/2400.),2.),cure=smoothstep(600.,6000.,age);
    float3 film=lerp(float3(.44,.024,.026),float3(.26,.058,.042),cure);
    float wallLuma=dot(rgb,float3(.3,.55,.15));
    // Absorption, not a tint: even a thin layer on a pale panel is dark red, never pink.
    float3 stained=rgb*pow(film,saturate(c*1.15)*1.25)*(1-.25*c*cure)*(1-.4*c*wallLuma);
    // Thick film has body: it takes the floor pools' pigment, so the heavy
    // base of the wall matches the blood it rises from; thin spray stays a stain.
    float3 pigment=lerp(lerp(float3(.36,.016,.019),float3(.21,.040,.028),cure),
                        lerp(float3(.19,.004,.009),float3(.10,.018,.014),cure),c*.55);
    stained=lerp(stained,pigment*(1.05+.6*wallLuma),saturate(c*c*.6));
    stained+=float3(.18,.014,.016)*c*fresh*(1-dot(rgb,float3(.3,.55,.15)));   // shows on dark panels too
    float glint=goreCov(wallCell+floorOrigin-int2(0,1))<.05 && c>.5?1:0; // wet top edge of each mark
    stained+=float3(.9,.75,.7)*glint*fresh*wet*.35;
    rgb=lerp(rgb,stained,saturate(c*1.2));
   }else if(bloodType(type) || (type>=5 && type<=12)){
    rgb=shadeGore(rgb,int2(id.xy)+floorOrigin,type,coverage,age,wet);
   }else if(type==4){
    // Persistent normal-mapped blast crater: charred pit, jagged radiating fracture
    // cracks, raised shattered rim catching room light, and dying embers.
    float2 cell=float2(int2(id.xy)+floorOrigin);
    float dry=smoothstep(300.,2400.,age);
    float grain=noise(cell*.45)*.6+noise(cell*1.3)*.4;
    float ridge=1.-abs(noise(cell*.68)*2.-1.);
    float crack=smoothstep(.82,.96,ridge)*saturate(coverage*1.6);
    float cov=coverage*lerp(1.,saturate(.55+grain*.70),dry*.55);
    float3 soot=lerp(float3(.035,.028,.026),float3(.095,.080,.068),dry*grain);
    float lip=saturate(1.-abs(coverage-.42)*4.2)*(1.-crack);
    rgb=lerp(rgb,soot*(.65+dot(rgb,float3(.4,.45,.15))),cov*lerp(.92,.82,dry));
    rgb*=1.-crack*.48;
    rgb+=float3(.14,.13,.12)*lip*dry*.35;
    float rim=saturate(1-abs(coverage-.35)*6)*pow(saturate(1-age/240.),2.)*fxFloorLight;
    rgb+=float3(.95,.36,.07)*rim*(.6+.4*noise(cell*.8+age*.05))*.50;
   }else{
    float3 pigment=type==4?float3(.048,.034,.030):oilColor(float2(int2(id.xy)+floorOrigin),wet);
    rgb=lerp(rgb,pigment*(.7+dot(rgb,float3(.4,.45,.15))),coverage*.91);
   }
  }
 }
 if((mask&2048) && ground && !scorePanel && !fullResFx){
  int2 bodyCell=int2(id.xy)+floorOrigin;
  uint piece=restingBodies.Load(int3(bodyCell,0));
  if((piece>>24)>1){ // alpha 1 is a fallen player, drawn under the stains above
   if(surface<0)surface=drawnSurface(id.xy);
   // Settled fragments: the packed coverage is honoured (sustained boss fire
   // must not become an opaque chrome sheet) and brightness stays capped. Each
   // chunk is bevelled against the upper-left light so it reads as a solid piece.
   float3 debris=float3((piece>>16)&255,(piece>>8)&255,piece&255)/255.;
   debris*=min(1.,.54/max(.001,max(debris.r,max(debris.g,debris.b))));
   bool lit=(restingBodies.Load(int3(bodyCell-int2(1,1),0))>>24)<=1;
   bool shaded=(restingBodies.Load(int3(bodyCell+int2(1,1),0))>>24)<=1;
   float wetGlint=debris.r>debris.g*1.6 && lit ? .5 : .18;
   debris=debris*(lit?1.16:1)*(shaded?.58:1)+float3(1,.8,.75)*(lit && !shaded?wetGlint*.22:0);
   float opacity=float(piece>>24)/255.;
   if(studio)opacity*=.46;
   rgb=lerp(rgb,debris,opacity*floorCoverage(id.xy)*surface);
  }else if(floorPixel(id.xy) && (restingBodies.Load(int3(bodyCell-int2(1,1),0))>>24)>1){
   rgb*=studio?.84:.62; // soft contact shadow down-right of each chunk
  }
 }
 if(materialLevel && wetDeposit>0){
  float smoke=0;
  if(mask&1024)smoke=smoothstep(.015,.3,smokeField.SampleLevel(smokeSampler,(float2(id.xy)+.5)/(ceil(float2(width,height)*.5)*2.),0).z);
  float2 world=float2(id.xy)+float2(cameraShift);
  float ripple=pow(saturate(.5+.5*sin(length(world-floorRect.xy)*(.72+materialLevel*.16)-tick*.08)),8);
  float sheen=saturate(noise(world*.18+tick*.004)-.52)*1.8;
  rgb+=roomTint(pixelMood)*(.018+.012*materialLevel)*(ripple*.65+sheen)*wetDeposit*(.45+smoke*.55);
 }
 uint spillLevel=visualLevel(5);
 if(spillLevel && !visibleSprite && !(studio && scorePanel)) {
  uint roomCode=pixelMood>>8;
  float angle=float(roomCode%7)*.68+1.05;
  float2 direction=float2(cos(angle),sin(angle));
  float radius=2+spillLevel*2;
  float2 base=float2(id.xy)+.5;
  int2 p1=int2(clamp(base-direction*radius,float2(4,25),float2(width-5,height-5)));
  int2 p2=int2(clamp(base-float2(-direction.y,direction.x)*radius*.6,float2(4,25),float2(width-5,height-5)));
  float3 c1=(shadows[p1]&8)?0:decoded(originalPixel(uint2(p1)));
  float3 c2=(shadows[p2]&8)?0:decoded(originalPixel(uint2(p2)));
  float3 spill=max(c1-.68,0)*.7+max(c2-.68,0)*.3;
  rgb+=spill*(.07+.025*spillLevel)*(1+.35*saturate(noise(base*.11)));
 }
 if(!visibleSprite && !wallInk && !scorePanel && (mask&512) && !fullResFx){
  uint mark=restingBrass.Load(int3(int2(id.xy)+floorOrigin,0));
  if(mark!=0){
   bool covered=false;
   for(uint i=0;!pixelCoverage && i<foregroundCount && !covered;i++){
    float4 box=foreground[i];
    covered=all(id.xy>=box.xy)&&all(id.xy<box.zw);
   }
   if(!covered){
    float shade=((mark>>3)&255)/160.;
    float3 brass=caseTint[mark&7]*min(shade,1.)+float3(1,.93,.74)*max(0,shade-1)*.6;
    rgb=lerp(rgb,brass*sceneTint,(mark>>11)/255.);
   }
  }
 }
 if(nativeGround)rgb=testGfxGround(int2(id.xy),rgb,roomFloor,fxLight);
 float3 smokeScatter=0;float smokeOpacity=0;float3 smokeFlash=0;
 if((!visibleSprite || scorePanel) && (mask&(1024|65536))){
  float4 fog=smokeField.SampleLevel(smokeSampler,(float2(id.xy)+.5)/(ceil(float2(width,height)*.5)*2.),0);
  if(fog.z>.014){
   // Advected curl-warped wispy filaments: crisp curling tendrils that break up cleanly at edges.
   float2 pos=(float2(id.xy)-fog.xy*.24)*.145+float2(float(tick)*.006,-float(tick)*.005);
   float2 curl=float2(noise(pos*.72),noise(pos*.72+5.7))-.5;
   float wisp1=noise(pos+2.4*curl);
   float wisp2=noise(pos*2.35-1.6*curl+3.1);
   float filament=smoothstep(.16,.88,wisp1*.66+wisp2*.34);
   float edge=smoothstep(.014,.20,fog.z*(.48+.95*filament));
   float rawAlpha=(1.-exp(-fog.z*(.28+.88*filament)))*edge;
   smokeOpacity=min(.28,rawAlpha*.34)*(owner?.48:1.)*(fullResFx?.5:1.); // the filmed smoke lies over it
   // Cool slate-silver cordite in shadow, luminous pearl-gray on lit crests.
   float3 tone=lerp(float3(.26,.28,.33),float3(.78,.80,.82),filament);
   smokeScatter=tone;
   // Brief warm muzzle-flash self-illumination inside fresh barrel smoke.
   smokeFlash=float3(1.,.64,.28)*fog.w*(.36+.34*filament)*saturate(rawAlpha*1.8);
  }
 }
 if(dxrOn && !visibleSprite){
  rgb=giGround(rgb,id.xy,groundLight,groundSpec,.28,.5,cachedGiAvg,cachedGiDir,cachedLightGrad,hasLightGrad);
  if(smokeOpacity>0){
   float3 litSmoke=srgbToLinear(smokeScatter)*(float3(.22,.23,.26)+groundLight*.95+cachedGiAvg*.55);
   rgb=lerp(rgb,litSmoke,smokeOpacity)+srgbToLinear(smokeFlash)*.85;
  }
 }
 else if(dxrOn && hasSpriteHdr)rgb=spriteHdr;
 else if(hasNonDxrDyn && (!visibleSprite || scorePanel) && any(nonDxrDiff+nonDxrSpec>1e-4)){
  float3 lin=srgbToLinear(rgb)*(1.+nonDxrDiff)+nonDxrSpec*(.25+.35*wetDeposit);
  rgb=linearToSrgb(pbrNeutralTonemap(lin));
  if(smokeOpacity>0)rgb=lerp(rgb,smokeScatter*sceneTint,smokeOpacity)+smokeFlash*.75;
 }
 else if(smokeOpacity>0){
  rgb=lerp(rgb,smokeScatter*sceneTint,smokeOpacity)+smokeFlash*.75;
 }
 // In dxrOn mode, rgb is now linear HDR. Particle/fire/volumetric additions
 // below stay in linear HDR so blasts, sparks and shafts drive HDR bloom.
 if(dxrOn && !hasLightGrad){cachedLightGrad=sampleLightGrad(id.xy);hasLightGrad=true;}
 float2 localLightGrad=dxrOn?cachedLightGrad:float2(-0.35,-0.45);
 float2 shadowProj=dxrOn?clamp(float2(.20,.14)-localLightGrad*.55,float2(-.35,-.20),float2(.45,.32)):float2(.22,.14);
 bool particleShadows=(dxrOn || visualLevel(2)>0) && ground && !visibleSprite && !scorePanel && floorPixel(id.xy);
 uint tileBase=tile*TileWords;
 // Regions still to visit: main, brass/bursts (when enabled), the two fire banks.
 uint pending=1u|((mask&(512|262144))?2u:0u)|12u;
 // At full resolution only leaking joints and the studio's dense smoke are still drawn here.
 if(fullResFx)pending=(overlays&1) || (mask&(8|65536))?1u:0u;
 uint groups=0, slots=0, group=0,slotBase=0,slotWords=0;
 // Visit occupied slots in original pool order for deterministic blending.
 [loop] while(true) {
  if(slots==0){
   while(groups==0 && pending!=0){
    uint region=firstbitlow(pending);pending&=pending-1;
    groups=tiles[tileBase+binMaskWord(region)];slotBase=binSlotBase(region);slotWords=tileBase+binSlotWords(region);
   }
   if(groups==0)break;
   group=firstbitlow(groups);
   groups&=groups-1;
   slots=tiles[slotWords+group];
   if(slots==0)continue;
  }
  uint slot=slotBase+group*32+firstbitlow(slots);
  slots&=slots-1;
  State state=states[slot];
  if(state.pos.w<=0)continue;
  state.pos.xyz=drawnPosition(state);
  Particle p;p.shape=float4(state.pos.x,state.pos.y-state.pos.z,state.color.w,state.misc.x);
  uint kind=(uint)state.misc.x;
  if(fullResFx && kind!=20 && kind!=3 && kind!=16)continue;
  // Floor/wall stains stay beneath the score panel (ground && !scorePanel), while
  // airborne explosions, smoke, sparks and effects draw on top of it.
  bool blastBall=kind==4 && state.misc.w>0;
  // Pickup glints sit on the polished cash/prize icon itself, so they draw over sprites.
  if(wallInk && (kind==1 || kind==2 || kind==5 || kind==9 || kind==13 || kind==18 || kind==19))continue; // behind the front wall
  bool pickupGlint=kind==0 && state.misc.y>.5 && uint(state.color.x+.5)==6;
  if(visibleSprite && kind!=10 && !blastBall && !pickupGlint &&(kind==20 ? (ink&0xfc0)!=uint(state.misc.w) : !scorePanel))continue;
  float fadeTime=(kind==3 || kind==4 || kind==16)?.8:.4;
  p.color=float4(state.color.rgb,saturate(state.pos.w/fadeTime));p.phase=float4(state.pos.w/state.vel.w,state.pos.z,state.pos.y,0);
  float2 delta=float2(id.xy)+.5-p.shape.xy;
  float size=p.shape.z;
  // Projected 3D floor shadow beneath airborne gibs, steel shrapnel & tumbling brass.
  [branch]if(particleShadows && state.pos.z>0.6 && (kind==9 || kind==13 || kind==18 || kind==19)){
   float2 shCenter=state.pos.xy+shadowProj*state.pos.z;
   float2 sd=float2(id.xy)+.5-shCenter;
   float shR=max(size*(kind==9?.75:.92)+state.pos.z*.03,.9);
   float shCov=saturate((shR-length(sd*float2(1.,1.35)))*1.2+.35);
   if(shCov>0.01){
    float shFade=exp(-state.pos.z*.032)*saturate(state.pos.w*4.)*(kind==9?.28:.40);
    rgb*=1.-shCov*shFade;
   }
  }
  uint heatLevel=visualLevel(4);
  float heatRange=kind==4?size+1+heatLevel*1.5:kind==1?size*2.6+1:size+1;
  if(any(abs(delta)>heatRange))continue;
  float alpha=p.color.a;float3 color=p.color.rgb;
  // Airborne pieces project above the floor, including in front of wall faces.
  if(kind==18 || (kind==19 && state.misc.y<1.5)){
   if(kind==18 && !(mask&2))continue;
   const float landedFade=state.pos.z<-.005?saturate(state.pos.w/.14):1;
   if(state.misc.y>.5){
    float face=tissueFace(delta,state.misc.w,size,state.misc.z);
    if(face>=0)rgb=lerp(rgb,(boneShard(state.misc.z)?boneColor(face):fleshColor(face))*sceneTint,landedFade);
   }else{
    float2 axis=normalize(float2(state.vel.x,state.vel.y-state.vel.z)+.0001);
    float2 uv=float2(dot(delta,axis),dot(delta,float2(-axis.y,axis.x)));
    float coverage=saturate(1.3-length(uv/float2(size,max(.75,size*.42))));
    if(oilDrop(color))color+=float3(.30,.33,.38)*saturate(1.6-length(uv/size+float2(.2,.45))*2.2);
    rgb=lerp(rgb,color*sceneTint,coverage*landedFade);
   }
   continue;
  }
  if(kind==20){
   float age=1-p.phase.x;
   float along=delta.x*state.misc.y;
   if(state.misc.z>.5){
    // One short blue-white discharge between the exposed eye contacts.
    float u=(along+6)/14;
    float kink=2.7*(1-abs(2*u-1))*sin(15*u+1);
    if(u>=0 && u<=1)rgb=lerp(rgb,float3(.64,.89,1),saturate(1.45-abs(delta.y-kink))*p.phase.x);
   }else{
    float reach=21*(1-age)+2;
    float drop=.24*along+.012*along*along+age*along*.35;
    float stripe=saturate(1.35-abs(delta.y-drop));
    float pulse=age<.43?1:step(.45,frac(along*.22-age*8));
    float3 oil=oilColor(float2(along*3,delta.y*3+tick*.05),1)+float3(.20,.22,.25)*step(.82,frac(along*.31-age*5));
    if(along>=0 && along<=reach)rgb=lerp(rgb,oil,stripe*pulse*(.95-.4*age));
   }
   continue;
  }
  if(kind==16){
   float2 uv=delta/max(.1,size);
   float curl=noise(uv*2+state.misc.y+p.phase.x)*.9;
   float detail=noise(uv*3+curl+state.misc.y);
   float body=saturate((1-length(uv)+.38*(detail-.5))*2.3);
   float3 ash=lerp(float3(.22,.21,.22),float3(.81,.78,.74),detail);
   rgb=lerp(rgb,ash*sceneTint,body*p.color.a*.29*(owner?.55:1));continue;
  }
  if(kind==13 || kind==19){
   float2 axis=float2(cos(state.misc.w),sin(state.misc.w));
   float2 uv=float2(dot(delta,axis),dot(delta,float2(-axis.y,axis.x)))/max(size,.1);
   bool metal=state.misc.y>.5;
   if(!metal){
    float tissue=state.misc.z;
    uv.y=uv.y*(1.+2.1*tissue)+sin(uv.x*3.+tissue*5.)*.43*tissue;
    uv.x*=.87+.27*tissue;
   }
   if(abs(uv.x)+abs(uv.y)*(metal?1.5:1.08)>1.05 || uv.x+uv.y<-.83)continue;
   float face=saturate(.48-uv.y*.65+uv.x*.21);
   float3 c=metal?chromeColor(face,state.misc.w*2.3):
                  lerp(float3(.08,.003,.009),lerp(float3(.42,.022,.028),float3(.50,.11,.09),state.misc.z),face);
   if(!metal && boneShard(state.misc.z))c=boneColor(face);
   if(metal && p.phase.x>.72){
    float arc=abs(uv.y-.28*sin(uv.x*8+floor(tick*.4)));
    if(arc<.15 && abs(uv.x)<.6)c=float3(.26,.68,.76);
   }
   rgb=lerp(rgb,c*sceneTint,state.pos.z<-.005?saturate(state.pos.w/.14):p.color.a);continue;
  }
  if(kind==15){
   float age=1-p.phase.x;float variant=state.misc.w,fade=p.phase.x;if(variant==4)continue;
   float2 axis=state.misc.yz,perp=float2(-axis.y,axis.x);
   float t=dot(delta,axis),v=abs(dot(delta,perp));
   if(variant==2){
    float radial=length(delta*float2(1,1.45));
    float front=saturate(1-abs(radial-(3+age*11))*.6);
    // Broken skirt of floor dust riding the blast wave, tinted by the room light.
    float dust=front*fade*smoothstep(.3,.8,noise(delta*.3+state.misc.z*7));rgb=lerp(rgb,float3(.55,.45,.34)*sceneTint,dust*.26);
   }else if(variant==1){
    // Ionised laser/energy impact: tight white-cyan core + crackling forked micro-arc.
    float core=saturate(1-length(delta)/max(2.2*fade,.25));core*=core;
    float arc=abs(dot(delta,perp)-sin(floor(t*.65)+state.misc.z*7+tick*.6)*1.45*age);
    float branch=t>=0 && t<11*fade && arc<1.15 ? (1-arc*.75)*saturate(1-t/(11*fade)) : 0;
    float cross=saturate(1-abs(t)*1.2)*saturate(1-v/max(4.5*fade,.3));
    rgb+=(float3(.82,.97,1)*core*1.15+float3(.2,.78,1)*(branch*.95+cross*.45))*fade;
   }else{
    // Kinetic bullet/armor hit: sharp directional hot core + short grazing flare.
    float core=saturate(1-length(delta)/max(2.0*fade,.25));core*=core;
    float streak=(t>=-1.5 && t<7.5*fade) ? saturate(1-v/max(.45,1.25-abs(t)*.15))*saturate(1-max(t,0)/(7.5*fade)) : 0;
    float cross=saturate(1-abs(t)*1.3)*saturate(1-v/max(3.8*fade,.3));
    rgb+=(float3(1,.96,.82)*core*1.05+float3(1,.66,.22)*(streak*.85+cross*.42))*fade;
   }
   continue;
  }
  if(kind==7) {
   // Blast wave as air, not paint: a thin compressed shell refracts the floor
   // outward, a shallow rarefaction behind it pulls it back. No coloured ring;
   // only a faint lit edge and a style hint (dust, vapour, ion) ride on it.
   float2 radial=delta*float2(1,1.35);
   float dist=length(radial);
   float rf=max(size-1.4,1.);
   float s=dist-rf;
   uint ring=uint(state.misc.z);
   float strength=pow(p.phase.x,1.5)*saturate(.55+.45*state.misc.y);
   float compress=exp(-s*s*.4);
   float trough=s<0?exp(-(s+3.2)*(s+3.2)*.12):0;
   float disp=(compress*1.7-trough*.7)*strength;
   // Brief warm ground flash under the burst, gone within the first third of the wave.
   float bloom=saturate(1-dist/max(size,1))*p.phase.x*p.phase.x*p.phase.x;
   float3 ringBloom=ring==1?float3(.06,.12,.24):ring==4?float3(.08,.26,.06):ring==5?float3(.10,.26,.34):ring==6?float3(.30,.22,.05):float3(.24,.12,.04);
   rgb+=ringBloom*bloom*.15;
   if(abs(disp)>.02){
    float2 dir=radial/max(dist,.1);dir.y/=1.35;
    float2 at=clamp(float2(id.xy)+.5-dir*disp,float2(4.5,25.5),float2(width-5.5,height-5.5))-.5;
    int2 i0=int2(floor(at));float2 f=at-i0;
    float3 t00=decoded(originalPixel(uint2(i0))),t10=decoded(originalPixel(uint2(i0+int2(1,0))));
    float3 t01=decoded(originalPixel(uint2(i0+int2(0,1)))),t11=decoded(originalPixel(uint2(i0+1)));
    float3 behind=lerp(lerp(t00,t10,f.x),lerp(t01,t11,f.x),f.y)*sceneTint;
    // Only the texture shift is applied, so flash and fire light already on this pixel survive.
    float3 here=decoded(originalPixel(id.xy))*sceneTint;
    rgb=max(rgb+(behind-here)*saturate(abs(disp))*.85,0);
    // Compressed air reads a touch brighter, the thinned wake a touch darker.
    // Shadowgraph doublet: light caustic on the shell, soft shadow just inside it.
    float shadow=exp(-(s+1.8)*(s+1.8)*.45);
    rgb*=1+compress*strength*.07-shadow*strength*.09-trough*strength*.04;
    rgb+=float3(1,.96,.88)*compress*compress*strength*.012;
    float n=noise(radial*.35+size*.3);
    if(ring==3)rgb=lerp(rgb,float3(.46,.38,.27)*sceneTint,compress*strength*.16*n);  // dust skimmed off the floor
    if(ring==2)rgb=lerp(rgb,float3(.82,.84,.86),compress*strength*.04*n);           // faint condensation
    if(ring==1)rgb+=float3(.08,.16,.32)*compress*strength*.16;                     // ion glow
    if(ring==4)rgb+=float3(.14,.42,.10)*compress*strength*.18;                     // toxic acid wave
    if(ring==5)rgb+=float3(.24,.60,.78)*compress*strength*.20;                     // arctic frost ring
    if(ring==6)rgb+=float3(.58,.44,.12)*compress*strength*.19;                     // gold / ultra shockwave
   }
   continue;
  }
  if(kind==10){
   if(!(mask&1024))continue;
   if(state.color.z>.5){
    // Living curling gun-barrel smoke wisp: advected by the fluid field,
    // shaped as an elongated curl-warped filament with brief flash scatter.
    if(visibleSprite && !scorePanel)continue;
    float age=1.-p.phase.x;
    uint elem=(uint)state.color.x;
    uint fam=(uint)state.color.y;
    float2 v=float2(state.vel.x,state.vel.y-state.vel.z);
    float sp=length(v);
    float2 axis=sp>2.?v/sp:state.misc.yz;
    float2 perp=float2(-axis.y,axis.x);
    float along=dot(delta,axis),across=dot(delta,perp);
    float bend=sin(along*.45+state.misc.w+age*5.5)*(.55+.65*age);
    float2 q=float2(along/max(size*1.28,.5),(across-bend)/max(size*.76,.5));
    float d2=dot(q,q);
    if(d2>1.9)continue;
    float n=fbm3(delta*.34+float2(state.misc.w,-age*2.8));
    float wisp=exp(-d2*2.05)*saturate(1.38-sqrt(d2))*(.35+.85*n);
    float env=saturate(age*9.)*pow(saturate(1.-age),1.55);
    float opacity=min(.24,wisp*env*(fam==0?.24:.32));
    if(opacity<=.004)continue;
    float3 baseCol=lerp(float3(.32,.34,.38),float3(.76,.78,.80),n);
    float3 flashCol=(fam==5||elem==2||elem==5)?float3(.42,.88,1.):elem==4?float3(.48,.96,.28):elem==6?float3(.86,.46,1.):elem==3?float3(1.,.86,.34):float3(1.,.66,.28);
    float flash=saturate(1.-age*6.)*wisp;
    if(dxrOn){
     float3 lit=srgbToLinear(baseCol)*(float3(.24,.25,.28)+groundLight*.95+cachedGiAvg*.5);
     rgb=lerp(rgb,lit,opacity)+srgbToLinear(flashCol)*flash*.38;
    }else{
     rgb=lerp(rgb,baseCol*sceneTint,opacity)+flashCol*flash*.34;
    }
    continue;
   }
   // Origin is the centre of the first empty pixel past the scanned barrel tip.
   // A white-hot core, a ragged forward plume, two short side prongs and a
   // warm glow; the shape is re-rolled per shot so held fire flickers.
   float2 axis=state.misc.yz,normal=float2(-axis.y,axis.x);
   float along=dot(delta,axis)+.5,side=dot(delta,normal);
   uint family=(uint)state.color.y;
   uint elem=(uint)state.color.x;
   float energy=(family==5 || elem==2)?1.:0.;
   float life=saturate(p.phase.x*2.2);
   float reach=size*(.45+.55*p.phase.x);
   uint seed=asuint(state.misc.w);
   float cut=frac(sin(floor(along)*12.9898+state.misc.w*78.233)*43758.5453);
   float spread=(family==1 || elem==7)?1.65:1.;
   float width=(.22+1.30*pow(saturate(1-along/reach),.9))*spread*(.80+.40*cut);
   float plume=along>=-.1 && along<=reach ? saturate((width-abs(side))*1.4+.5) : 0;
   float prongAngle=.72+.24*frac(state.misc.w*3.7);
   float prong=0;
   for(int k=-1;k<=1;k+=2){
    float2 dir=axis*cos(prongAngle)+normal*(sin(prongAngle)*k);
    float a=dot(delta,dir),o=abs(dot(delta,float2(-dir.y,dir.x)));
    float len=reach*(.40+.16*frac(state.misc.w*(k>0?5.3:9.1)));
    if(a>0 && a<len)prong=max(prong,saturate((.80*(1-a/len)-o)*1.8+.5));
   }
   float r=length(delta-axis*.8);
   float core=along>=0?saturate((1.1-r)*1.3):0; // never paints back over the barrel
   float heat=saturate(max(core,plume*(1-saturate(along/reach))*.9));
   float shape=saturate(max(max(plume,prong),core));
   float3 hot=lerp(float3(1,.97,.86),float3(.86,.98,1),energy);
   float3 mid=lerp(float3(1,.78,.26),float3(.45,.92,1),energy);
   float3 tip=lerp(float3(.98,.34,.06),float3(.20,.52,1),energy);
   float3 glowCol=lerp(float3(1,.52,.16),float3(.3,.62,1),energy);
   if(elem==4){hot=float3(.92,1.,.78);mid=float3(.46,1.,.22);tip=float3(.14,.68,.08);glowCol=float3(.32,.96,.18);}
   else if(elem==5){hot=float3(.94,.99,1.);mid=float3(.48,.92,1.);tip=float3(.12,.52,.98);glowCol=float3(.38,.86,1.);}
   else if(elem==3){hot=float3(1.,.99,.86);mid=float3(1.,.86,.30);tip=float3(.96,.56,.06);glowCol=float3(1.,.78,.20);}
   else if(elem==6){hot=float3(1.,.90,1.);mid=float3(.88,.42,1.);tip=float3(.54,.12,.92);glowCol=float3(.78,.32,1.);}
   float3 flame=lerp(tip,lerp(mid,hot,saturate(heat*1.6-.6)),saturate(heat*2));
   // Forward-only glow: nothing is painted behind the first empty pixel.
   float glow=along>=0?saturate(1-length(float2(along/reach,side/(reach*.45))))*.32:0;
   rgb=lerp(rgb,flame,shape*life)+glowCol*glow*glow*life;
   continue;
  }
  if(kind==9) {
   if(!(mask&512))continue;
   float2 axis=float2(cos(state.misc.w),sin(state.misc.w));
   uint family=(uint)state.color.x;
   float coverage=casingCoverage(delta,axis,family);
   if(coverage<=0)continue;
   float shade=casingShade(delta,axis,family,state.color.y);
   float3 brass=caseTint[family]*shade+float3(1,.93,.74)*saturate(shade-1)*.6;
   rgb=lerp(rgb,brass*sceneTint,coverage*p.color.a);
   continue;
  }
  if(kind==0 && state.misc.y>.5 && state.color.x>3.5 && state.color.x<7.5){
   uint sub=uint(state.color.x+.5);   // 4 smoke, 5 flame tongue, 6 glint, 7 dust
   float age=1-p.phase.x;
   uint style=uint(state.misc.y)-1;
   if(sub==6){
    // Glint: a four-point star that blooms and fades on a polished edge.
    float s=sin(saturate(age)*3.14159),len=size*s+.01;
    float2 a=abs(delta);
    float star=(saturate(1-a.y*1.1)*saturate(1-a.x/len)+saturate(1-a.x*1.1)*saturate(1-a.y/len))*s;
    float core=saturate(1.2-length(delta)*.75)*s;
    float3 gc=lerp(float3(1,.96,.84),explosionRamp(style,.85),.3);
    if(dxrOn)gc=srgbToLinear(gc)*2.0;
    rgb+=gc*(star*.85+core*.55);
    continue;
   }
   float r=max(size,.5);
   float n=fbm3(delta*.4+float2(slot*1.7,-age*3.));
   float d=length(delta/r);
   float dens=exp(-d*d*2.4)*saturate(1.35-d)*(.4+.8*n);   // soft, wispy edge: never a flat disc
   if(dens<=0)continue;
   if(sub==5){
    // Flame tongue: incandescent, cooling to deep orange as it lifts and thins.
    float heat=saturate(1-age*1.2)*state.misc.z;
    float3 fc=explosionRamp(style,.25+.75*heat*dens);
    if(dxrOn)fc=srgbToLinear(fc)*2.1;
    rgb+=fc*dens*pow(saturate(1-age),1.2)*1.25;
    blastHeat=max(blastHeat,saturate(dens*heat*.55));
    continue;
   }
   float fade=pow(saturate(1-age),1.3)*saturate(age*10);
   float3 smoke=(sub==7?float3(.36,.32,.26):float3(.25,.24,.23))*sceneTint;
   if(dxrOn)smoke=srgbToLinear(smoke);
   rgb=lerp(rgb,smoke,saturate(dens*fade*(sub==7?.55:.42)));
   if(sub==4){
    float heat=state.misc.z*saturate(1-age*3.5);
    float3 hc=explosionRamp(style,.35+.5*heat);
    if(dxrOn)hc=srgbToLinear(hc)*1.8;
    rgb+=hc*dens*heat*.85;
   }
   continue;
  }
  if(kind==0 && state.misc.y>.5){
   // Blast spark: motion-blurred streak cooling white -> golden-orange -> crimson ember as it flies.
   float2 v=float2(state.vel.x,state.vel.y-state.vel.z);
   // color.x: 1 spark, 2 ember, 3 burning fragment (comet).
   //          8 igniter ember (glowing coal, short flame tail), 9 tiny spark (fine fleck).
   bool ember=state.color.x>1.5 && state.color.x<2.5,comet=state.color.x>2.5 && state.color.x<7.5;
   bool igniter=state.color.x>7.5 && state.color.x<8.5,tiny=state.color.x>8.5;
   // Short shutter streaks keep fast streakers distinct from projectiles.
   float2 tail=-v*(comet?.067:igniter?.035:tiny?.016:.031);
   tail*=min(1.,(comet?8.:tiny?2.5:5.)/max(.001,length(tail)));
   float h=saturate(dot(delta,tail)/max(dot(tail,tail),.01));
   float off=length(delta-tail*h);
   float sparkW=lerp(.84,.28,h);
   float cov=tiny?saturate(.92-off*2.1)*(1-h*.70):igniter?saturate(1.28-off*1.18)*(1-h*.72):
             comet?saturate(1.75-off*.86)*(1-h*.76):saturate((sparkW-off)*1.85)*(1-h*.56);
   float halo=tiny?0:ember?saturate(1-length(delta)*.58)*.16:saturate(1-length(delta)*(comet?.22:igniter?.32:.48));
   if(!ember && !tiny)halo*=halo*(comet?.52:igniter?.32:.20);
   if(cov+halo<=0)continue;
   uint style=uint(state.misc.y)-1;
   float heat=p.phase.x*state.misc.z;
   float flick=.81+.19*sin(float(tick)*.64+float(slot)*2.39);
   if(comet)flick*=.80+.20*cos(float(tick)*.85+state.misc.z*21.);
   if(ember){flick=.42+.58*hash(float2(slot,tick>>2));heat=.28+.64*heat;}
   else if(igniter){flick=.75+.25*hash(float2(slot,tick>>1));heat=.44+.54*heat;}   // stays hot until it lands
   else if(!comet && heat<.32)flick*=.45+1.55*step(.52,hash(float2(slot,tick>>1))); // dying sparks crackle
   float spkGain=dxrOn?1.50:.80;
   if(comet){
    // White-hot molten head, licking orange-crimson flame tail that cools along its length.
    float lick=.62+.38*noise(float2(h*5-tick*.35,slot));
    float3 headC=explosionRamp(style,saturate(.92-h*.60)*(.48+.52*heat));
    float3 haloC=explosionRamp(style,.56);
    if(dxrOn){headC=srgbToLinear(headC);haloC=srgbToLinear(haloC);}
    rgb+=(headC*cov*lick*(.80+heat)+haloC*halo*heat)*spkGain;
    continue;
   }
   float spkTemp=ember?(.26+.54*heat):saturate((.44+.56*heat)*(1.05-h*.48));
   float3 spkC=explosionRamp(style,spkTemp);
   if(dxrOn)spkC=srgbToLinear(spkC);
   rgb+=spkC*(cov*flick*(.68+heat)+halo*heat)*spkGain;
   continue;
  }
  if(kind==0) { // one native pixel, no streak or halo
   if(any(int2(id.xy)!=int2(floor(p.shape.xy))))continue;
   rgb+=color*alpha;continue;
  }
  if(kind==3 && (mask&65536))continue; // dense smoke is composed from the flow field
  if(blastBall){
   if(heatLevel && !visibleSprite){
    float heat=saturate(1-length(delta)/max(size,.1))*p.phase.x;
    float2 warp=float2(sin((delta.y+tick*.7)*.9),cos((delta.x-tick*.5)*.85))*heatLevel*heat*.6;
    uint displaced=originalPixel(uint2(clamp(float2(id.xy)+warp,float2(4,25),float2(width-5,height-5))));
    rgb=lerp(rgb,decoded(displaced)*sceneTint,heat*(.1+.06*heatLevel));
   }
   // The stock disc is not presented (Machine::hide_stock_blasts); any sprite
   // pixel here belongs to someone else and only receives the flash.
   rgb=explosion(rgb,delta,size,1-p.phase.x,uint(state.misc.y),uint(state.color.x),state.misc.z,state.misc.w,visibleSprite,sceneTint,localLightGrad,dxrOn);
   continue;
  }
  if(kind==4 && state.misc.w<-.5){
   rgb=groundFire(rgb,delta,size,1-p.phase.x,uint(state.misc.y),uint(state.color.x),state.misc.z,(tick%65536u)*.0167,dxrOn);
   continue;
  }
  if(kind==3||kind==4) {
   if(kind==4 && heatLevel) {
    float heat=saturate(1-length(delta)/max(heatRange,.1))*p.phase.x;
    float2 warp=float2(sin((delta.y+tick*.7)*.9),cos((delta.x-tick*.5)*.85))*heatLevel*heat*.42;
    uint displaced=originalPixel(uint2(clamp(float2(id.xy)+warp,float2(4,25),float2(width-5,height-5))));
    rgb=lerp(rgb,decoded(displaced)*sceneTint,heat*(.08+.055*heatLevel));
   }
   float2 q=delta/size;
   if(kind==4)q.x*=1.45;
   float fall=saturate(1-dot(q,q));
   float turbulence=noise(q*3+float2(p.phase.x*7,p.phase.x*11));
   if(kind==3) {alpha*=.5*fall*fall*(.45+.4*turbulence);}
   else {
    alpha*=fall*fall*(.5+.5*turbulence)*saturate(p.phase.x*3);
    color=lerp(float3(.65,.045,.008),float3(1,.48,.035),p.phase.x);
    color=lerp(color,float3(1,.9,.50),fall*fall*p.phase.x);
   }
  } else {
   // Small asymmetric flesh flecks. Analytic coverage preserves subpixel pieces.
   float2 q=delta/float2(size,kind==5?size*.65:size);
   if(kind==1 && !oilDrop(color)){
    // Airborne blood: tapered arterial teardrop/ribbon along projected velocity with wet head glint.
    float2 v=float2(state.vel.x,state.vel.y-state.vel.z);float speed=length(v);
    float2 axis=speed>1?v/speed:float2(1,0);
    float stretch=1+min(speed,185.)/36.;
    float along=dot(delta,axis),across=dot(delta,float2(-axis.y,axis.x));
    float taper=lerp(1.,.42,saturate(-along/max(size*stretch*1.5,.2)));
    q=float2((along+size*(stretch-1)*.75)/(size*stretch),across/max(size*taper,.22));
    float head=saturate(1-length(delta-axis*size*.25)/max(size*.9,.45));
    color=lerp(color,float3(.52,.045,.048),saturate(along/max(size,.3)-.05)*.34)+float3(.70,.38,.36)*head*head*.18;
   }
   float shape=length(q)+.12*sin(q.x*5+p.phase.y);
   alpha*=saturate((1-shape)*max(size,.7)+.5);
   if(kind==2||kind==5)color*=.65+.45*saturate(.5-delta.y/(size*2));
   if(kind==1 && oilDrop(color))color+=float3(.30,.33,.38)*saturate(1-length(q+float2(.3,.4))*2.4);
  }
  if(kind==4)rgb+=(dxrOn?srgbToLinear(color)*2.0:color)*alpha;else rgb=lerp(rgb,(dxrOn?srgbToLinear(color):color)*sceneTint,saturate(alpha));
 }
 // Room-wide haze veil and airborne dust motes were removed.
 // An overlay tile only selects particles to visit. Outside their actual
 // silhouettes, a sprite must match the protected-sprite fast path exactly.
 uint gradeLevel=testGfx?0:visualLevel(6);
 if(gradeLevel && !combatProtected && !(studio && scorePanel)) {
  float3 tint=roomTint(pixelMood);
  float roomSeed=hash(float2(pixelMood>>8,pixelMood&255))*2-1;
  float strength=(.022+.018*gradeLevel);
  float3 graded=saturate((rgb-.5)*(1.015+roomSeed*.025*gradeLevel)+.5);
  graded*=lerp(float3(1,1,1),float3(tint.r*.5+.75,tint.g*.5+.75,tint.b*.5+.75),.32);
  graded+=float3(roomSeed*.007,-roomSeed*.004,roomSeed*.002)*gradeLevel;
  graded=saturate(pow(saturate(graded),float3(1+.008*gradeLevel-roomSeed*.006,
                                             1+.004*gradeLevel+roomSeed*.003,
                                             1-.003*gradeLevel-roomSeed*.004)));
  rgb=lerp(rgb,graded,strength*3.25);
 }
 if(dxrOn && giFogOn){
  // Focused volumetric spotlight & blast shafts in air plus live smoke plumes.
  float plume=(mask&65536)?smokeField.SampleLevel(smokeSampler,(float2(id.xy)+.5)/(ceil(float2(width,height)/4)*4),0).z:0;
  float smoke=1-exp(-plume*4.5);
  // The filmed smoke is lit where it is drawn. The simulated plume behind it stays a trace, or every
  // searchlight that crosses one shows up as a pale disc on the floor.
  float density=giFogHaze+giFogSmoke*smoke*(fullResFx?.05:1);
  float3 scatter=giVolumetric(id.xy)*density*giFogGain;
  // Preserve contrast in unlit dark pockets while keeping stacked blast scatter from washing out the arena.
  float lum=dot(rgb,float3(.2126,.7152,.0722));
  scatter*=lerp(.55,1.0,smoothstep(0,1,saturate(lum*2.5+smoke+dot(scatter,float3(.3,.6,.1))*2.0)));
  scatter/=1.+dot(scatter,float3(.3,.6,.1))*1.5;
  rgb=rgb*exp(-density*.11)+scatter;
 }
 if(!combatProtected)applyCombatGlyphs(rgb,float2(id.xy)+.5);
 uint heat=blastHeat>.02?1+uint(saturate(blastHeat)*254):0;
 if(dxrOn){
  // Output linear HDR (with blastHeat in alpha) for multi-mip bloom & display tonemap,
  // plus tonemapped 8-bit sRGB in outputImage for native readback compatibility.
  outputHdr[id.xy]=float4(max(rgb,0),blastHeat);
  float3 sdr=linearToSrgb(pbrNeutralTonemap(max(rgb,0)));
  uint3 c=(uint3)(saturate(sdr)*255+.5);
  outputImage[id.xy]=(c.x<<16)|(c.y<<8)|c.z|(heat<<24);
 }else{
  outputHdr[id.xy]=float4(srgbToLinear(saturate(rgb)),blastHeat);
  uint3 c=(uint3)(saturate(rgb)*255+.5);
  outputImage[id.xy]=(c.x<<16)|(c.y<<8)|c.z|(heat<<24);
 }
}

RWStructuredBuffer<State> pool : register(u2);
RWStructuredBuffer<uint> bins : register(u3);
RWStructuredBuffer<float4> selectedLights : register(u4);
RWStructuredBuffer<uint> cursors : register(u5);
uint rng(inout uint v){v^=v<<13;v^=v>>17;v^=v<<5;return v;}
float random(inout uint v){return (rng(v)&65535)/65535.;}
RWTexture2D<uint> brassFloor : register(u6);
// ---- Marks of the full-resolution stain film (fx_layers.hpp, resident_fx.hlsl) ----
// The native floor layers keep the record the simulation reads (boot soak) and the look without the effects file. The
// same events each append one filmed mark here. With nothing bound an append does nothing.
struct FxDecal {float2 pos,axis,size;uint cell,kind;float amount,grow;float2 spare;};
static const uint FxBlood=0,FxOil=1,FxWall=2,FxSoot=3,FxSolid=4,FxCase=5,FxPock=6,FxScorch=7;
AppendStructuredBuffer<FxDecal> fxDecals : register(u1);
uint fxHash(uint x){x^=x>>16;x*=0x7feb352du;x^=x>>15;x*=0x846ca68bu;x^=x>>16;return x;}
float fxRand(uint x){return float(fxHash(x)&0xffffffu)/16777216.;}
void fxMark(uint kind,uint cell,float2 pos,float2 axis,float2 size,float amount,float grow,float2 spare){
 if(!fullResFx)return;
 FxDecal d;d.pos=pos;d.axis=axis;d.size=size;d.cell=cell;d.kind=kind;d.amount=amount;d.grow=grow;d.spare=spare;
 fxDecals.Append(d);
}
// One sheet mark: reach is half its length in page pixels, broad widens it against its true proportions,
// grow the seconds it takes to run out (0 lands finished).
void fxSplat(uint first,uint count,float2 pos,float2 axis,float reach,float broad,bool oil,float amount,float grow,uint seed){
 fxMark(oil?FxOil:FxBlood,first+fxHash(seed)%count,pos,axis,float2(reach,broad),amount,oil?0:grow,0);
}
float2 fxTurn(uint seed){float a=fxRand(seed)*6.2831853;return float2(cos(a),sin(a));}
// Which filmed piece a flying or resting chunk is, how far it has turned, and half the size of its card.
struct FxPiece {uint cell;float angle,span;};
FxPiece fxPiece(State s,float lag){
 FxPiece o;uint kind=uint(s.misc.x);
 bool steel=(kind==19 && s.misc.y>1.5) || (kind==13 && s.misc.y>.5);
 float pick=frac(s.misc.z*97.31+.17);
 uint piece=steel?GibOrganic+uint(pick*GibSteel):boneShard(s.misc.z)?GibOrganic-GibBones+uint(pick*GibBones):uint(pick*(GibOrganic-GibBones));
 float spin=s.misc.w-lag*(4+8*s.misc.z);
 o.cell=piece*GibTurns+uint(frac(spin*.13+pick)*GibTurns);
 o.angle=spin*.55;
 o.span=(steel?.85+s.color.w*.80:.80+s.color.w*.72)*gibScale[piece];
 return o;
}

// Resolve at ground coordinates. Sprite height only affects drawing and floor bounces.
void collideArena(inout State p,float2 old){
 float4 b=bounds;bool live=b.z>b.x && b.w>b.y;
 if(uint(p.misc.x)==0 && floorRect.z>0 && floorRect.w>0){
  b=float4(floorRect.x,floorRect.y,floorRect.x+floorRect.z,floorRect.y+floorRect.w);
  live=true;
 }
 if(!live)b=float4(4,25,width-5,height-5);
 uint open=live?(uint)gates.z:0;
 bool side=p.pos.y>=111 && p.pos.y<169;
 if(old.x>=b.x && p.pos.x<b.x && !(side&&(open&1))){p.pos.x=b.x;p.vel.x=abs(p.vel.x)*.45;}
 if(old.x<=b.z && p.pos.x>b.z && !(side&&(open&2))){p.pos.x=b.z;p.vel.x=-abs(p.vel.x)*.45;}
 if(old.y>=b.y && p.pos.y<b.y && !((open&4)&&p.pos.x>=gates.x&&p.pos.x<gates.y)){p.pos.y=b.y;p.vel.y=abs(p.vel.y)*.45;}
 if(old.y<=b.w && p.pos.y>b.w){p.pos.y=b.w;p.vel.y=-abs(p.vel.y)*.45;}
 for(uint i=0;i<(uint)gates.w;i++){
  float4 box=solids[i];float2 lo=box.xy-.5,hi=box.xy+box.zw+.5;
  float2 delta=p.pos.xy-old;
  float2 inv=1/float2(abs(delta.x)<.00001?.00001:delta.x,abs(delta.y)<.00001?.00001:delta.y);
  float2 t0=(lo-old)*inv,t1=(hi-old)*inv;
  float2 nearT=min(t0,t1),farT=max(t0,t1);
  float t=max(nearT.x,nearT.y);
  if(t>=0 && t<=1 && t<=min(farT.x,farT.y)){
   p.pos.xy=old+delta*max(0,t-.001);
   if(nearT.x>nearT.y)p.vel.x*=-.45;else p.vel.y*=-.45;
  }
 }
}
// misc.w in-plane angle, misc.z in-plane spin (rad/s), color.y roll about the
// case's own axis, color.z roll rate. Airborne tumble, bouncing tinkle, then a
// short roll across its axis before it settles.
float2 caseAxis(State p){return float2(cos(p.misc.w),sin(p.misc.w));}
bool stepBrass(inout State p,float step){
 p.misc.w+=step*p.misc.z;
 p.color.y+=step*p.color.z;
 float2 before=p.pos.xy;
 p.pos.xyz+=p.vel.xyz*step;
 collideArena(p,before);
 if(p.pos.z>0){p.vel.z-=320*step;return false;}
 p.pos.z=0;
 if(p.vel.z<-14){
  uint seed=asuint(p.pos.x*131.7+p.pos.y)^asuint(p.misc.w);
  p.vel.z=-p.vel.z*(.30+.12*random(seed));
  p.vel.xy=p.vel.xy*.58+float2(random(seed)-.5,random(seed)-.5)*12;
  p.misc.z=(random(seed)-.5)*42;          // a hit on the rim flips it end over end
  p.color.z=(random(seed)-.5)*60;
  return false;
 }
 p.vel.z=0;
 float2 axis=caseAxis(p),across=float2(-axis.y,axis.x);
 float roll=dot(p.vel.xy,across)*exp(-step*6.5),slide=dot(p.vel.xy,axis)*exp(-step*16);
 p.vel.xy=across*roll+axis*slide;
 p.misc.z*=exp(-step*9);
 p.misc.z+=roll*.06;                       // the bottleneck makes it roll in an arc
 p.color.z=roll/max(caseShape[(uint)p.color.x].y,.3);
 return dot(p.vel.xy,p.vel.xy)<1.7 && abs(p.misc.z)<1.5;
}

void settleBrass(State p){
 if(recessCount && recessGap(p.pos.xy)<=0)return; // the case drops out of sight
 int2 base=int2(floor(p.pos.xy))+floorOrigin;
 uint family=(uint)p.color.x;
 float2 axis=caseAxis(p);
 float2 laid=float2(caseShape[family&7].x+caseShape[family&7].y,caseShape[family&7].y)*.94;
 fxMark(FxCase,family&7,p.pos.xy,axis,laid*float2(1.25,2.2),1,0,float2(laid.x/laid.y,p.color.y));
 uint w,h;brassFloor.GetDimensions(w,h);
 for(int y=-3;y<=3;y++)for(int x=-3;x<=3;x++){
  int2 cell=base+int2(x,y);
  if(any(cell<0)||any(cell>=int2(w,h)))continue;
  float2 delta=float2(cell-floorOrigin)+.5-p.pos.xy;
  float coverage=casingCoverage(delta,axis,family);
  uint opacity=uint(round(coverage*255));
  uint shade=uint(round(saturate(casingShade(delta,axis,family,p.color.y)/1.6)*255));
  // A faint contact shadow just below the case grounds it on the floor.
  float contact=casingCoverage(delta-float2(.35,.8),axis,family)*.38;
  if(uint(round(contact*255))>opacity){opacity=uint(round(contact*255));shade=14;}
  if(opacity)InterlockedMax(brassFloor[cell],(opacity<<11)|(shade<<3)|family);
 }
}
void storeStain(int2 xy,uint type,float opacity);
void settlePlayerGore(State p);
// Wall film lands in door-leaf space where it strikes a leaf; the open doorway takes none.
void storeWall(int2 at,float opacity){if(doorCell(at))storeStain(at,14,opacity);}
bool stickToWall(State p,float2 old){
 if(!(mask&2048) || floorRect.z<=0 || !inFloorRect(old) || inFloorRect(p.pos.xy))return false;
 uint kind=uint(p.misc.x);
 if((kind==19 && p.misc.y>1.5) || (kind==13 && p.misc.y>.5) || ((kind==1 || kind==2 || kind==5 || kind==19) && oilDrop(p.color.rgb)))return false;
 float2 travel=p.pos.xy-old;
 float2 limit=clamp(p.pos.xy,floorRect.xy,floorRect.xy+floorRect.zw-.001);
 bool side=p.pos.x!=limit.x && abs(travel.x)>1e-5;
 float denom=side?travel.x:(abs(travel.y)>1e-5?travel.y:1e-5);
 float t=(side?(limit.x-old.x):(limit.y-old.y))/denom;
 float2 hit=old+travel*saturate(t);
 float localY=hit.y-floorRect.y+46;
 uint open=uint(gates.z);
 if(side && localY>=111 && localY<169 && (open&(travel.x<0?1:2)))return false;
 if(!side && travel.y<0 && (open&4) && hit.x>=gates.x && hit.x<gates.y)return false;
 float height=min(max(1,p.pos.z),16);
 uint seed=asuint(p.misc.w)^asuint(p.pos.x)^tick;
 // A drop bursting on the wall throws part of itself higher than it struck.
 float loft=random(seed);
 float rise=min(max(1,p.pos.z)*(1+1.7*loft*loft),40);
 // Wall art stays untouched: a wall hit splashes back onto the floor along the
 // wall's base, so every deposit stays strictly inside the floor and the
 // floor/wall boundary keeps a crisp edge.
 float2 inward=side?float2(-sign(travel.x),0):float2(0,-sign(travel.y));
 float2 base=placeOnFloor(hit,0)+inward*.5;
 float2 along=side?float2(0,1):float2(1,0);
 for(int drop=0;drop<4;drop++){
  float2 start=base+along*(random(seed)-.5)*(drop?8:2);
  int run=1+int(random(seed)*(drop?2:min(height*.3,4.)));
  for(int dy=0;dy<run;dy++){
   int2 cell=int2(start+inward*dy);
   if(floorPixel(cell))storeStain(cell,3,.8-.45*dy/run);
  }
 }
 // Spray that reaches the rear or a side wall marks the wall face where the
 // drop actually struck: screen height = its flight height above the floor.
 // Type 14 is a translucent film multiplied into the wall art; each splat
 // carries a run that is revealed downward over time (gravity).
 bool tissueHit=kind==13 || ((kind==18 || kind==19) && p.misc.y>.5) || kind==2 || kind==5;
 if(side || travel.y<0){
  float2 spot=side?float2(hit.x+sign(travel.x)*min(1.+rise*.4,15.),hit.y-rise*.3)
                  :float2(hit.x,floorRect.y-rise);
  float lean=side?0:clamp(travel.x/max(1.,abs(travel.y)),-1.5,1.5);
  if(fullResFx){
   uint ws=fxHash(asuint(p.misc.w)^asuint(p.color.w)*31u^tick*0x9e3779b9u);
   float roll=fxRand(ws),scale=clamp(p.color.w,.6,3.2);
   if(tissueHit){
    // Meat bursts on the wall: a fan thrown upwards, and runs down from it.
    float2 thrown=normalize(float2(lean*.8+(fxRand(ws^1u)-.5)*1.3,-1));
    fxMark(FxWall,SplatSpatter+ws%SplatSpatterCount,spot,thrown,float2(4+scale*1.5,1),1,0,float2(side,0));
    fxMark(FxWall,SplatDrip+ws%SplatDripCount,spot,thrown,float2(1.6+scale*.9,1.1),1,0,float2(side,0));
    fxMark(FxWall,SplatRun+(ws>>4)%SplatRunCount,spot,float2(0,1),float2(min(4+scale*1.7,rise*.52+1),1.1),.95,2.6,float2(side,0));
   }else if(roll<.45){
    float2 flown=normalize(float2(lean,-.75+1.1*fxRand(ws^2u)));
    fxMark(FxWall,(roll<.20?SplatCast+ws%5:SplatDrip+ws%SplatDripCount),spot,flown,float2(.9+scale*1.15,1),.95,0,float2(side,0));
    if(roll<.17)fxMark(FxWall,SplatRun+(ws>>4)%SplatRunCount,spot,float2(0,1),float2(min(1.6+scale*2.3*fxRand(ws^3u),rise*.52+.5),.9),.85,2.6,float2(side,0));
   }
  }
  // Finer marks the higher the spray lands; slamming meat chunks paint a heavy wall smear.
  float drop=clamp(p.color.w*(tissueHit?1.35:1.),.6,2.8)*lerp(1.,.58,saturate(rise/36.));
  for(int k=0;k<6;k++){
   // An elongated impact mark leaning along the drop's travel, plus satellite specks.
   float2 at=spot+(k?float2(random(seed)-.5,random(seed)-.5)*float2(4.5+drop*3.2,3.5):0);
   float r=k?.55+random(seed)*.65:drop*.95;
   for(int dy=-2;dy<=2;dy++)for(int dx=-2;dx<=2;dx++){
    float2 q=float2(dx-lean*dy*.5,dy*.8)/max(r,.5);
    float c=saturate(1.28-length(q));
    if(c>0)storeWall(int2(at)+int2(dx,dy),c*(k?.62:(tissueHit?.95:.88)));
   }
  }
  // Heavier hits run: decreasing opacity down the wall reveals the run over time.
  int run=int(drop*(tissueHit?4.5:3.8)+random(seed)*7);
  float2 head=spot+float2(random(seed)-.5,0);
  for(int dy=1;dy<=run;dy++){
   float2 at=head+float2(sin(dy*.7+head.x)*.35,dy);
   if(!side && at.y>=floorRect.y-1)break;          // stops at the floor edge
   storeWall(int2(at),.88-.62*dy/max(run,1));
  }
 }
 // Meat does not stick to the wall: after smearing it, it drops at the wall's base.
 if(tissueHit){
  State fallen=p;fallen.pos.xy=placeOnFloor(old+travel*saturate(t),1);fallen.vel.xy*=-.2;
  settlePlayerGore(fallen);
 }
 return true;
}
void collideFloor(inout State p,float2 old){
 if(floorRect.z<=0){collideArena(p,old);return;}
 float2 clamped=placeOnFloor(p.pos.xy,0);
 if(clamped.x!=p.pos.x)p.vel.x*=-.35;
 if(clamped.y!=p.pos.y)p.vel.y*=-.35;
 p.pos.xy=clamped;
}
RWTexture2D<uint> bodyWrite : register(u0);
// Every landed blood drop (kinds 1, 2 and 5) leaves a mark that lasts the
// whole room; gibs, meat and steel chunks (13, 18, 19) stay on the floor one
// time in four (the rest fade out in 0.14 s where they come to rest).
bool keepsFloorMark(State p,uint id){
 uint kind=(uint)p.misc.x;
 // By pool slot: bursts fill consecutive slots, so every burst keeps exactly
 // its share, and the slots rotate so the kept pieces fall anywhere.
 if(kind==1 || kind==2 || kind==5)return true;
 if(kind==13 || kind==18 || kind==19)return id%2u==1;
 return true;
}
void settlePlayerGore(State p){
 uint kind=(uint)p.misc.x;
 bool tissue=(kind==18 || kind==19)?p.misc.y>.5:kind==13;
 bool metal=(kind==13 && p.misc.y>.5) || (kind==19 && p.misc.y>1.5);
 float size=clamp(p.color.w,.6,3.4);
 uint w,h;bodyWrite.GetDimensions(w,h);
 bool oil=oilDrop(p.color.rgb);
 // A droplet striking at speed lands as an elongated spined splat pointing along
 // its travel, with satellite droplets flung ahead of it.
 float speed=length(p.vel.xy);
 // Spray leaves the wound as a cone, not a parallel sheet: jitter each splat's axis.
 float heading=(speed>.5?atan2(p.vel.y,p.vel.x):0)+(frac(p.misc.w*13.7+p.color.w*5.1)-.5)*1.05;
 float2 axis=float2(cos(heading),sin(heading));
 float stretch=1+saturate(speed/95.)*1.45;
 float2 satellite=axis*size*(1.45+stretch*.85);
 float2 sat2=axis*size*(2.3+stretch*1.05)+float2(-axis.y,axis.x)*size*(frac(p.misc.z*19.3)-.5)*1.4;
 bool bone=tissue && !metal && boneShard(p.misc.z);
 if(fullResFx && floorPixel(p.pos.xy)){
  uint fs=fxHash(asuint(p.misc.w)^asuint(p.pos.x)*31u^asuint(p.color.w));
  if(tissue){
   FxPiece piece=fxPiece(p,0);
   // Torn meat bleeds out where it comes to rest.
   if(!metal && !bone)fxSplat(SplatPool,SplatPoolCount,p.pos.xy+float2(0,.6),fxTurn(fs),piece.span*(.75+.5*fxRand(fs^3u)),1,false,.95,5,fs);
   // A wrecked machine sheds far more parts than a body: the smallest are not worth a place on the floor.
   if(!metal || fxRand(fs^11u)<.58)fxMark(FxSolid,piece.cell,p.pos.xy,float2(cos(piece.angle),sin(piece.angle)),piece.span.xx*(metal?.86:1),1,0,float2(metal,0));
  }else if(fxRand(fs)<.34){
   // Slow drops land round, fast ones as long thin streaks (the cast cells run from short to long).
   float drawn=saturate((speed-28)/110),r=.55+size*(.55+.75*fxRand(fs^9u));
   if(drawn>.05)fxSplat(SplatCast+uint(drawn*7),1,p.pos.xy,axis,r*(1.1+1.5*drawn),1,oil,.95,0,fs);
   else fxSplat(SplatDrip,SplatDripCount,p.pos.xy,axis,r,1,oil,.95,0,fs);
  }
 }
 for(int y=-4;y<=4;y++)for(int x=-4;x<=4;x++){
  int2 cell=int2(floor(p.pos.xy))+int2(x,y);
  if(!floorPixel(cell)||any(cell+floorOrigin<0)||any(cell+floorOrigin>=int2(w,h)))continue;
  float2 delta=float2(cell)+.5-p.pos.xy;
  if(tissue || kind==2 || kind==5){
   float face=tissueFace(delta,p.misc.w,size,p.misc.z);
   if(face<0){
    // Torn meat sits in its own wet pool.
    if(tissue && !metal && !bone)storeStain(cell,0,saturate(1.3-length(delta)/(size*2.))*.92);
    continue;
   }
   float3 color=metal?chromeColor(face,p.misc.w*2.3):p.color.rgb;
   if(tissue && !metal)color=bone?boneColor(face):fleshColor(face);
   uint3 rgb=(uint3)round(saturate(color)*255);
   InterlockedMax(bodyWrite[cell+floorOrigin],((metal?170u:228u)<<24)|(rgb.r<<16)|(rgb.g<<8)|rgb.b);
  }else{
   float2 uv=float2(dot(delta,axis)/stretch,dot(delta,float2(-axis.y,axis.x)));
   float ang=atan2(uv.y,uv.x);
   float spine=1+.16*sin(ang*5+p.misc.w*11)+.1*sin(ang*9-p.misc.z*17);
   float splat=saturate(1.35-length(uv*float2(.85,1.25))/(size*spine));
   if(!oil && size>.8){
    splat=max(splat,saturate(1.2-length(delta-satellite)/(size*.48))*.85);
    if(speed>55)splat=max(splat,saturate(1.15-length(delta-sat2)/(size*.34))*.72);
   }
   storeStain(cell,oil?1:0,splat);
  }
 }
}
[numthreads(64,1,1)] void integrate(uint id:SV_DispatchThreadID) {
 if(id>=PoolSlots)return;
 State p=pool[id];uint kind=(uint)p.misc.x;
 if((kind==18 || kind==19 || ((mask&2048) && (kind==1 || kind==2 || kind==5 || kind==13))) && p.pos.w>0){
  if(clearBrass || !(mask&(1u<<kind))){p.pos.w=0;pool[id]=p;return;}
  p.pos.xy+=cameraShift;
  // A landed piece that leaves no floor mark fades out where it rests. A camera
  // move ends the fade at once: live particles are not pixel-locked to the
  // floor atlas, and settled floor content must pan exactly.
  if(p.pos.z<-.005){p.pos.w=any(cameraShift!=0)?0.:max(0.,p.pos.w-brassDt);pool[id]=p;return;}
  float remaining=brassDt;
  while(remaining>.00001){
   float step=min(remaining,.01827925);
   float2 old=p.pos.xy;
   p.pos.xyz+=p.vel.xyz*step;
   if(stickToWall(p,old)){p.pos.w=0;break;}
   collideFloor(p,old);
   p.vel.z-=230*step;
   if(fullResFx && kind!=13 && !(kind>=18 && p.misc.y>.5)){
    // Air stops the fine spray short and lets the heavy drops fly on: a burst strings out behind its leaders.
    float fine=fxRand(id^0x3c6ef372u);
    p.vel.xy*=exp(-step*(.25+7.5*fine*fine));
   }
   p.misc.w+=step*(4+8*p.misc.z);
   // Heavy meat and debris tumble, bounce and slide; steel rings off the floor.
   bool chunk=((kind==19 || kind==18) && p.misc.y>.5) || kind==13;
   bool steel=(kind==19 && p.misc.y>1.5) || (kind==13 && p.misc.y>.5);
   bool bleeds=chunk && !steel && !boneShard(p.misc.z);
   if(bleeds && (mask&2048) && p.pos.z>1){
    // Torn pieces shed an arterial cast-off blood trail beneath their flight.
    uint drip=asuint(p.misc.w*977.)^id*0x9e3779b9u^tick;
    if(random(drip)<.24){
     int2 dcell=int2(p.pos.xy+float2(random(drip)-.5,random(drip)-.5)*1.8);
     storeStain(dcell,0,.48+.45*random(drip));
     if(p.color.w>2.2)storeStain(dcell+int2(sign(p.vel.x),0),0,.35);
    }
    uint fs=fxHash(asuint(p.misc.w*613.)^id*0x2545f491u^tick);
    if(fullResFx && fxRand(fs)<.075){
     float v=length(p.vel.xy);
     fxSplat(v>45?SplatCast+fs%4:SplatDrip,v>45?1:SplatDripCount,p.pos.xy,p.vel.xy/max(v,.01),1+p.color.w*.42,1,false,.9,0,fs);
    }
   }
   if(p.pos.z<=0){
    if(chunk){
     float hitVz=p.vel.z;
     p.pos.z=0;
     p.vel.z=p.vel.z< -24 ? -p.vel.z*(steel?.37:.20) : 0;
     p.vel.xy*=exp(-step*(steel?4.7:6.8));
     if((mask&2048) && bleeds){
      if(fullResFx){
       float v=length(p.vel.xy);float2 way=v>1?p.vel.xy/v:fxTurn(id^tick);uint fs=fxHash(id*0x2545f491u^tick*31u);
       if(hitVz<-30)fxSplat(SplatSpatter,SplatSpatterCount,p.pos.xy,way,2.2+p.color.w*1.35,1,false,.95,0,fs);
       // Meat that stops bouncing slides on and drags a smear behind it.
       else if(hitVz<-4.5 && v>16)fxSplat(SplatSmear,SplatSmearCount,p.pos.xy,way,v/6.8/1.9+1.2,1.5,false,.9,.45,fs);
      }
      // Wet impact splash on hard bounce, then a thick skid smear along its slide.
      float2 across=normalize(float2(-p.vel.y,p.vel.x)+.0001);
      int2 baseCell=int2(p.pos.xy);
      storeStain(baseCell,0,.88);
      if(p.color.w>1.8)storeStain(int2(p.pos.xy+across),0,.68);
      if(hitVz<-30){
       storeStain(baseCell+int2(1,0),0,.65);storeStain(baseCell+int2(-1,0),0,.65);
       storeStain(baseCell+int2(0,1),0,.6);storeStain(baseCell+int2(0,-1),0,.6);
      }
     }
     if(dot(p.vel.xy,p.vel.xy)>18 || p.vel.z>1){
      remaining-=step;continue;
     }
    }
    if((mask&2048) && keepsFloorMark(p,id)){p.pos.xy=placeOnFloor(p.pos.xy,p.color.w+1);settlePlayerGore(p);}
    else if((mask&2048) && chunk){p.pos.z=-.01;p.vel.xyz=0;p.pos.w=.14;break;}
    p.pos.w=0;break;
   }
   remaining-=step;
  }
  pool[id]=p;return;
 }
 if(kind==9 && p.pos.w>0){
  if(clearBrass){p.pos.w=0;pool[id]=p;return;}
  p.pos.xy+=cameraShift;
  float remaining=brassDt;
  while(remaining>.00001){
   float step=min(remaining,.01827925);
   if(stepBrass(p,step)){settleBrass(p);p.pos.w=0;break;}
   remaining-=step;
  }
  pool[id]=p;return;
 }
 if(resetPool || !(mask&(1<<kind))){p.pos.w=0;pool[id]=p;return;}
 if(floorPan && p.pos.w>0){
  // The room is left behind while the camera moves on: what burns or flies there ends in its own time,
  // clear of the walls and gates of the next room.
  p.pos.xy+=cameraShift;
  p.pos.w=max(0.,p.pos.w-brassDt);
  if(kind==7)p.color.w=4+28*max(p.misc.y,.01)*pow(saturate(1-p.pos.w/p.vel.w),.4);
  bool hangs=kind==6 || kind==7 || kind==15 || kind==20 || (kind==10 && p.color.z<.5) || (kind==4 && p.misc.w<-.5) ||
             (kind==0 && p.color.x>5.5 && p.color.x<6.5);
  if(!hangs){
   bool puff=kind!=0 || (p.color.x>3.5 && p.color.x<7.5);
   p.pos.xyz+=p.vel.xyz*brassDt;p.vel.xy*=exp(-brassDt*(puff?3.:.8));
   if(!puff)p.vel.z-=180*brassDt;
   if(p.pos.z<0){p.pos.z=0;p.vel.xyz=0;}
  }
  pool[id]=p;return;
 }
 if(p.pos.w<=0||dt==0)return;
 p.pos.xy+=cameraShift;
 p.pos.w-=dt;
 // Sedov-Taylor blast front: radius grows as t^(2/5), fast then stalling.
 if(kind==7)p.color.w=4+28*max(p.misc.y,.01)*pow(saturate(1-p.pos.w/p.vel.w),.4);
 if(kind==13 && p.pos.z>.1)p.misc.w+=dt*(6+p.color.w*2);
 if(kind==20){
  if(p.misc.z<.5 && (mask&2048)){
   float age=saturate(1-p.pos.w/p.vel.w);
   float reach=21*(1-age)+2;
   float2 end=p.pos.xy+float2(p.misc.y*reach,.24*reach+.012*reach*reach+age*reach*.35);
   // One leaking stream in four leaves its oil on the floor (floor gore and
   // oil per enemy about a quarter of 1.0.x); every stream still sprays.
   uint streamMark=id*0x9e3779b9u;streamMark^=streamMark>>15;streamMark*=0x2c1b3c6du;streamMark^=streamMark>>12;
   if((streamMark&3)==0 && (age<.43 || frac(age*8)>.45)){
    storeStain(int2(end),13,.85);
    if(fxRand(id^tick*0x9e3779b9u)<.35 && floorPixel(end))fxSplat(SplatDrip,SplatDripCount,end,float2(p.misc.y,.2),1.1+fxRand(id*31u^tick)*1.2,1,true,.9,0,id^tick);
    storeStain(int2(end)+int2(0,1),13,.47);
   }
  }
  pool[id]=p;return;
 }
 if(kind==6||kind==7||(kind==10 && p.color.z<.5)||kind==15||(kind==4 && p.misc.w<-.5)){pool[id]=p;return;} // ground fires stay put
 float2 before=p.pos.xy;
 p.pos.xyz+=p.vel.xyz*dt;
 if(kind==10){
  // Curling gun-barrel smoke wisp: couples into the live fluid velocity field,
  // rises on gentle thermal buoyancy, curls softly and expands as it thins.
  float2 screen=p.pos.xy-float2(0,p.pos.z);
  float2 uv=screen/(ceil(float2(width,height)*.5)*2.);
  float2 air=smokeField.SampleLevel(smokeSampler,uv,0).xy;
  p.vel.xy=lerp(air*.85,p.vel.xy,exp(-dt*4.2));
  p.vel.xy+=float2(sin(p.pos.w*7.5+p.misc.w),cos(p.pos.w*6.2-p.misc.w))*dt*9.;
  p.vel.z=p.vel.z*exp(-dt*1.8)+5.5*dt;
  p.color.w=min(p.color.w+dt*4.8,5.8);
  collideArena(p,before);pool[id]=p;return;
 }
 if(kind==16){
  float2 screen=p.pos.xy-float2(0,p.pos.z);
  float2 uv=screen/(ceil(float2(width,height)/4)*4);
  float2 air=smokeField.SampleLevel(smokeSampler,uv,0).xy;
  p.vel.xy=lerp(air,p.vel.xy,exp(-dt*2.2));
  p.color.w+=dt*5;
 }
 else if(kind==3){p.color.w+=dt*1.5;p.vel.xy*=exp(-dt*2);}
 else if(kind==4){if(p.misc.w>0)p.vel.xy*=exp(-dt*3);else{p.color.w+=dt*.4;p.vel.x+=sin(p.pos.w*17+p.pos.y)*dt*5;}}
 else {
  bool hotSpark=kind==0 && p.misc.y>.5;
  if(hotSpark && p.color.x>7.5 && p.color.x<8.5){
   // Igniter ember: tumbles through the air, bounces, then lies glowing. One that
   // may ignite turns into a small ground fire where it stops (floor only).
   p.vel.xy*=exp(-dt*.7);p.vel.z-=180*dt;
   p.vel.x+=sin(p.pos.w*13+p.misc.z*29)*dt*9;
   if(p.pos.z<0){
    p.pos.z=0;p.vel.z=-p.vel.z*.34;p.vel.xy*=.55;
    if(p.vel.z<14){
     p.vel.xyz=0;
     if(p.color.y>.5 && floorPixel(p.pos.xy)){
      // Burn time is squared-random: reduced by 60% so fires flame out quickly.
      float r1=frac(p.misc.z*53.7+id*.6180339),r2=frac(p.misc.z*91.3+id*.3819660);
      float life=(2.4+r1*r1*3.2)*.40,style=p.misc.y-1;
      p.pos.w=life;p.vel=float4(0,0,0,life);
      p.color=float4(0,1,1,(8.5+r2*6.5)*1.45*BlastSize);
      p.misc=float4(4,style,1+r1+r2,-1);
      pool[id]=p;return;
     }
     p.color.y=0;p.pos.w=min(p.pos.w,.3+.5*p.misc.z);   // a dud glows out where it lies
    }
   }
   collideArena(p,before);pool[id]=p;return;
  }
  if(hotSpark && p.color.x>3.5 && p.color.x<7.5){
   // Puffs rise on their own heat and spread under drag; glints hang still.
   uint sub=uint(p.color.x+.5);   // 4 smoke, 5 flame, 6 glint, 7 dust
   if(sub==6){p.vel.xyz=0;pool[id]=p;return;}
   p.vel.xy*=exp(-dt*(sub==5?2.4:3.));
   p.vel.z=p.vel.z*exp(-dt*1.5)+(sub==7?.5:sub==5?10:4)*dt;
   p.vel.x+=sin(p.pos.w*9+p.misc.z*41)*dt*(sub==5?14:6);
   p.color.w=min(p.color.w+dt*(sub==5?1.6:sub==7?3.8:2.6),6.5);
   if(p.pos.z<0){p.pos.z=0;p.vel.z=0;}
   collideArena(p,before);pool[id]=p;return;
  }
  if(hotSpark && p.color.x>1.5 && p.color.x<2.5){
   // Ember: buoyant in the blast's hot air, heavy drag, lazy side-to-side flutter.
   p.vel.xy*=exp(-dt*1.4);p.vel.z=p.vel.z*exp(-dt*1.1)-14*dt;
   p.vel.x+=sin(p.pos.w*11+p.misc.z*37)*dt*22;
   if(p.pos.z<0){p.pos.z=0;p.vel.xyz=0;}
   collideArena(p,before);pool[id]=p;return;
  }
  bool tinySpark=hotSpark && p.color.x>8.5;   // light flecks: livelier bounce, skitter further
  if(hotSpark){
   // Quadratic drag trims the fastest chips. Dense fragments retain
   // momentum, lighter sparks lose more heat and speed on each rebound.
   float massDrag=tinySpark?.013:p.color.x>2.5?.004:.008;
   p.vel.xyz/=1.+dt*massDrag*length(p.vel.xyz);
   p.vel.xy*=exp(-dt*(tinySpark?.96:.57));
   if(p.pos.z<0 && p.vel.z<-12.)p.misc.z*=tinySpark?.67:.81;
  } // air drag; heavy burning fragments carry further
  p.vel.z-=180*dt;if(p.pos.z<0){p.pos.z=0;p.vel.z=-p.vel.z*(tinySpark?.58:hotSpark?.45:.28);p.vel.xy*=tinySpark?.8:hotSpark?.7:.6;
  if(kind==1||abs(p.vel.z)<3)p.vel.xyz=0;}}
 collideArena(p,before);
 pool[id]=p;
}
RWTexture2D<uint> stainWrite : register(u7);
void storeStain(int2 xy,uint type,float opacity){
 int2 cell=xy+floorOrigin;uint w,h;stainWrite.GetDimensions(w,h);
 if(!wallStain(type) && !floorPixel(xy))return;
 if(recessCount && recessGap(float2(xy))<=0)return; // drops fall into the alcove or bay
 if(opacity<.07 || any(cell<0)||any(cell>=int2(w,h)))return;
 // Deposits accumulate. A newer, fainter mark (a speck, a boot print) used to
 // replace the packed coverage of an older thick pool and visibly erase it.
 uint add=uint(saturate(opacity)*255),now=tick&1048575;
 uint prior=stainWrite[cell];
 [allow_uav_condition] for(uint attempt=0;attempt<4;attempt++){
  uint next=(now<<12)|(type<<8)|add;
  if(prior){
   uint oldType=(prior>>8)&15,oldCov=prior&255;
   if(type==2 && oldType!=2 && oldCov>=add)return; // a print never thins a pool
   uint cov=min(255u,oldCov+add-(oldCov*add)/255u);
   uint keep=add*2>=oldCov?type:oldType;
   uint stamp=add*3>=oldCov?now:(prior>>12);
   next=(stamp<<12)|(keep<<8)|cov;
   if(next==prior)return;
  }
  uint seen;InterlockedCompareExchange(stainWrite[cell],prior,next,seen);
  if(seen==prior)return;
  prior=seen;
 }
}
// A fallen player's body (retail PDTH14), decoded on the CPU from the drawn
// object. Its pixels go into the resting-body layer with alpha 1, a marker the
// composite draws under the stains; gore, gibs and brass already on that patch
// of floor are covered, anything that lands later goes on top of it.
cbuffer CorpseBatch : register(b2){int4 corpseRect;uint4 corpsePixels[1024];};
[numthreads(8,8,1)] void stampCorpse(uint3 id:SV_DispatchThreadID){
 if(id.x>=uint(max(corpseRect.z,0)) || id.y>=uint(max(corpseRect.w,0)))return;
 uint i=id.y*uint(corpseRect.z)+id.x,c=corpsePixels[i>>2][i&3];
 if(!(c>>24))return;
 int2 cell=corpseRect.xy+int2(id.xy);uint w,h;bodyWrite.GetDimensions(w,h);
 if(any(cell<0)||any(cell>=int2(w,h)))return;
 bodyWrite[cell]=(1u<<24)|(c&0xffffffu);
 stainWrite[cell]=0;
 brassFloor[cell]=0;
}
struct BodyStamp {float2 pos;float scale;uint oid;uint seed,upper,lower,flags;};
cbuffer BodyBatch : register(b2){BodyStamp bodies[256];};
// All deposits are small blood, tissue and metal fragments.
[numthreads(32,1,1)] void stampBodies(uint3 group:SV_GroupID,uint part:SV_GroupIndex){
 BodyStamp b=bodies[group.x];
 uint family=(b.oid>>8)&31,component=b.oid&255;
 bool metal=(b.flags&1)!=0,boss=(b.flags&2)!=0,blast=(b.flags&4)!=0;
 if(group.y)return; // one stamp row per body (bosses had three)
 uint seed=(b.seed|1)^(0x9e3779b9*(part+1))^(group.y*0x45d9f3b);
 float angle=random(seed)*6.2831853;
 float2 dir=float2(cos(angle),sin(angle));
 if(part==0 && fullResFx){
  float2 at=placeOnFloor(b.pos-floorOrigin,3);uint fs=fxHash(b.seed*31u+7u);
  float big=clamp(b.scale,.8,1.5)*(boss?1.55:1);
  float2 push=asfloat(uint2(b.upper,b.lower));float thrown=length(push);
  push=thrown>1?push/thrown:fxTurn(fs^9u);
  fxSplat(SplatPool,SplatPoolCount,at,fxTurn(fs),(metal?6.5:blast?10.5:9)*big*(.8+.45*fxRand(fs^1u)),1,metal,metal?.9:1,9,fs^2u);
  if(blast){
   // Blown apart: a long gout the way it was thrown and shorter ones round about.
   fxSplat(SplatGush,SplatGushCount,at-push*2,push,(metal?9:14)*big*(.85+.3*fxRand(fs^3u)),1,metal,.95,.4,fs^4u);
   for(uint arm=0;arm<3;arm++){
    float2 way=fxTurn(fs^(arm*977u+11u));
    fxSplat(SplatSpatter,SplatSpatterCount,at+way*2,way,(6+6*fxRand(fs^(arm*131u+5u)))*big,1,metal,.9,0,fs^(arm*57u+23u));
   }
  }
 }
 float spread=(blast?34:18)*(boss?1.25:1);
 float2 center=placeOnFloor(b.pos-floorOrigin+dir*random(seed)*spread,4)+floorOrigin;
 float size=(part<12?.8+random(seed)*1.5:1.2+random(seed)*2)*(boss?1.2:1);
 if(part>=12){
  // Two pool lobes and four spatter marks per kill; explosive deaths keep
  // all four lobes and all sixteen spatter marks.
  if(!blast && part!=12 && part!=13 && (part<16 || part>19))return;
  bool pool=part<16 && !metal;
  if(blast && !pool)size*=1.35;
  if(pool){
   center=placeOnFloor(b.pos-floorOrigin+dir*random(seed)*(boss?9:5),4)+floorOrigin;
   size=(boss?4.4:blast?4.2:3.4)+random(seed)*1.8;
  }
  int reach=pool?8:5;
  float2 lobe=float2(.8,1.2)*(pool?float2(.9,1.):1);
  for(int y=-reach;y<=reach;y++)for(int x=-reach;x<=reach;x++){
   int2 cell=int2(center)+int2(x,y);
   float wobble=pool?.22*noise(float2(x,y)*.6+angle*3):0;
   if(floorPixel(cell-floorOrigin))storeStain(cell-floorOrigin,metal?1:0,
      saturate((1.3+wobble)-length(float2(x,y)*lobe)/size)*(pool?.95:.8));
  }
  return;
 }
 // Ordinary organic kills stamp three resting chunks (flesh, bone, flesh);
 // explosive deaths stamp six. Machines and bosses keep a quarter of twelve.
 if(!metal && !boss && (blast?part%2!=0:(part!=0 && part!=4 && part!=8)))return;
 if((metal || boss) && part%4!=0)return;
 uint w,h;bodyWrite.GetDimensions(w,h);
 for(int y=-4;y<=4;y++)for(int x=-4;x<=4;x++){
  int2 cell=int2(center)+int2(x,y);
  if(any(cell<0)||any(cell>=int2(w,h))||!floorPixel(cell-floorOrigin))continue;
  float2 d=float2(x,y),uv=float2(dot(d,dir),dot(d,float2(-dir.y,dir.x)))/size;
  if(abs(uv.x)+abs(uv.y)*1.45>1.15)continue;
  float face=saturate(.52-uv.y*.4);
  float3 color=metal?chromeColor(face,angle):
                    lerp(float3(.13,.012,.022),float3(.62,.15,.13),face);
  if(boss && metal){
   if(family==24 && component<=2){
    color=lerp(float3(.055,.06,.065),float3(.29,.31,.29),face);
    if(frac(uv.x*3.5)>.58)color*=.45; // torn tread links
   }else if(family==25){
    color=component<2?lerp(float3(.08,.18,.22),float3(.44,.68,.69),face):
                        lerp(float3(.12,.13,.16),float3(.63,.65,.61),face);
    if(part%3==0 && abs(uv.y+.25*sin(uv.x*6))>.28)continue; // wires
   }else if(family==10)color=lerp(float3(.12,.15,.08),float3(.46,.43,.26),face);
  }else if(boss){
   if(family==10 && part%4==0)color=lerp(float3(.48,.39,.22),float3(.79,.72,.52),face);
   else if(family==24)color=lerp(float3(.17,.026,.045),float3(.64,.23,.23),face);
  }
  if(!metal && !boss && part==4)color=boneColor(face);
  color*=.72+.28*noise(d*.9+angle);
  uint3 rgb=(uint3)round(saturate(color)*255);
  InterlockedMax(bodyWrite[cell],((metal?170u:220u)<<24)|(rgb.r<<16)|(rgb.g<<8)|rgb.b);
 }
}
// Bloody tracks: serial (each lane's boot load carries from step to step).
void stampTrack(float2 pos,float4 b){
 uint type=uint(b.z);float2 axis=b.xy/max(.01,length(b.xy));
  // Bloody tracks. Stepping in fresh blood, flesh smears or gore chunks loads
  // the sole; each later step prints a fading boot (or tread) until it is dry.
  uint lane=4+uint(b.w);if(lane<5 || lane>8)return;
  bool tread=lane>=7;
  const uint full=tread?16u:24u;
  int2 cell=int2(pos)+floorOrigin;uint w,h;stainWrite.GetDimensions(w,h);
  uint bw,bh;bodyWrite.GetDimensions(bw,bh);
  float2 across=float2(-axis.y,axis.x);
  const int reach=tread?4:2;
  float soak=0;
  for(int along=-1;along<=1;along++)for(int offset=-reach;offset<=reach;offset++){
   int2 sampleCell=cell+int2(round(across*offset+axis*(along*1.5)));
   if(any(sampleCell<0)||any(sampleCell>=int2(w,h)))continue;
   uint mark=stainWrite[sampleCell],kind=(mark>>8)&15;
   // Fresh pools and flesh/tissue smears, never the tracks themselves.
   if((kind==0 || (kind>=5 && kind<=12)) && (mark&255)>32)
    soak=max(soak,(mark&255)/255.*saturate(tacky(mark)*1.6));
   if(all(sampleCell<int2(bw,bh))){
    uint piece=bodyWrite[sampleCell];
    uint r=(piece>>16)&255,g=(piece>>8)&255;
    if(piece && r>g+24)soak=max(soak,.85);       // red gore, not steel
   }
  }
  uint remaining=cursors[lane];
  if(soak>.2){
   cursors[lane]=max(remaining,uint(round(full*saturate(.45+soak*.7))));
   return; // the step itself lands in the mess
  }
  if(!remaining)return;
  float load=float(remaining)/float(full);
  float ink=pow(load,.75);
  if(tread)fxMark(FxBlood,SplatSmear+remaining%SplatSmearCount,pos,across,float2(4.4,.55),.7*ink,0,0);
  else fxMark(FxBlood,SplatPrint+remaining%SplatPrintCount,pos,axis,float2(3.3,1),.25+.7*ink,0,0);
  for(int y=-5;y<=5;y++)for(int x=-5;x<=5;x++){
   float2 uv=float2(x,y);float t=dot(uv,axis),v=abs(dot(uv,across));
   bool covered;
   if(tread)covered=v<4.1 && abs(t-.25*v)<.8;
   else{
    bool toe=t>=.2 && t<3.1 && v<1.55-max(0.,t-2.2)*.6;   // rounded toe
    bool heel=t<=-1.2 && t>-2.9 && v<1.3;
    covered=toe||heel;
   }
   if(!covered)continue;
   // Drying tracks break up: fewer, lighter cells towards the end of the trail.
   float grain=hash(float2(cell)+uv+float2(lane*17,remaining*3));
   if(!all(uv==0) && grain>.22+.78*ink)continue;
   storeStain(int2(pos)+int2(x,y),2,.3+.68*ink);
  }
  cursors[lane]=remaining-1;return;
}
uint mixSeed(uint x){x^=x>>16;x*=0x7feb352du;x^=x>>15;x*=0x846ca68bu;x^=x>>16;return x|1;}
// Splat drops per stain (main pool plus directional satellites) and the main pool scale.
static const uint SplatDrops=9;
static const float SplatMain=.85;
// One splat stamped by a 64-thread group: every lane derives the same drop
// shapes from the stain seed and stripes over the cells of each drop.
void stampSplat(float2 pos,float4 b,uint seed,uint lane){
 uint type=uint(b.z);float2 axis=b.xy/max(.01,length(b.xy));
 if(length(axis)<.1){float a=random(seed)*6.283;axis=float2(cos(a),sin(a));}
 float2 perp=float2(-axis.y,axis.x);
 for(uint drop=0;drop<SplatDrops;drop++){
  uint ds=mixSeed(seed^(drop*0x9e3779b9u));
  float scatter=random(ds),along=drop?scatter*scatter*b.w*4.2:0;
  float2 center=pos+axis*along+perp*(random(ds)-.5)*(.5+along*.62);
  float radius=drop?.85+random(ds)*1.85:b.w*.76*SplatMain;
  float stretch=drop?(1.+scatter*.85):1.15;
  int reach=min(9,int(ceil(radius*stretch*1.25))),side=2*reach+1;
  for(uint c=lane;c<uint(side*side);c+=64){
   int x=int(c%uint(side))-reach,y=int(c/uint(side))-reach;
   float2 d=(float2(int2(center)+int2(x,y))+.5-center);
   float2 uv=float2(dot(d,axis)/stretch,dot(d,perp))/max(.5,radius);
   float ang=atan2(uv.y,uv.x);
   float spine=1.+.20*sin(ang*5.+float(ds&255u))+.12*sin(ang*9.-float((ds>>8)&255u));
   float edge=saturate((1.0-length(uv*float2(.88,1.12))/spine)*3.6);
   uint cs=mixSeed(ds^(c*0x27d4eb2du));
   storeStain(int2(center)+int2(x,y),type,edge*(.72+.26*random(cs)));
  }
 }
}
// Particle-pool group of a pooled spawn kind (kind 6 lights and the kind 18
// burst slots are handled separately).
// Pool cursor per spawn group: 0 general, 1, 2 lights, 4 brass, 9 fire bank, 10 gore bank.
// Fire (kind 4) and igniter embers (kind 0, b.z 7) burn in the fire bank.
uint spawnGroup(uint kind,float4 b){return fullResFx && (kind==1 || kind==2 || kind==19)?10:kind==9?4:kind==6?2:kind==5?1:(kind==4 || (kind==0 && b.z>6.5 && b.z<7.5))?9:0;}
bool pooledSpawn(uint kind,float4 a,float4 b){
 if(!(mask&(1u<<kind)))return false;
 if(kind==15 && b.z>=5)return false;
 return kind!=6 && kind!=11 && kind!=18;
}
// A body bursts in a few ragged jets, not in an even ring: bends a launch angle towards the nearest jet.
float burstJet(float angle,uint seed){
 float jets=4+float(seed%4u);
 return angle+sin(angle*jets+fxRand(seed^0x51ed270bu)*6.2831853)*.86/jets;
}
void emitParticle(uint kind,float4 a,float4 b,uint i,uint slot,inout uint seed){
   if(kind==9){
    State old=pool[slot];
    if(old.pos.w>0 && old.misc.x==9){
     // At saturation preserve the shell at its ballistic landing point.
     for(uint step=0;step<128;step++)if(stepBrass(old,.01827925))break;
     settleBrass(old);
    }
   }
   State oldPiece=pool[slot];uint oldKind=(uint)oldPiece.misc.x;
   if((mask&2048) && oldPiece.pos.w>0 && (oldKind==1 || oldKind==2 || oldKind==5 || oldKind==13 || oldKind==19)){
    float flight=(oldPiece.vel.z+sqrt(oldPiece.vel.z*oldPiece.vel.z+460*max(0,oldPiece.pos.z)))/230.;
    float2 old=oldPiece.pos.xy;
    oldPiece.pos.xy+=oldPiece.vel.xy*flight;
    if(oldKind!=19 || !stickToWall(oldPiece,old)){
     oldPiece.pos.xy=placeOnFloor(oldPiece.pos.xy,4);
     if(keepsFloorMark(oldPiece,slot))settlePlayerGore(oldPiece);
    }
   }
   State p=(State)0;p.pos=float4(a.xy,2,1);p.misc.x=kind;
   if(kind==6){
    p.pos.z=10;p.pos.w=.1;p.color.w=b.x;p.misc.w=b.y;p.misc.y=b.z;p.misc.z=b.w;
   }else if(kind==16){
    // Dense hot core at the barrel or blast; the Eulerian field carries its wake.
    float angle=random(seed)*6.283,blast=b.z;
    float2 radial=float2(cos(angle),sin(angle));
    p.pos.xy+=radial*(blast?5:1.4)*random(seed);
    p.vel.xyz=float3(b.xy*(32+random(seed)*32)+radial*(blast?32:9),6+random(seed)*8);
    p.pos.w=(blast?2.4:1.04)+random(seed)*.70;
    p.color.w=(blast?8:3)+random(seed)*(blast?7:2.6);
    p.misc.y=angle;
   }else if(kind==20){
    p.pos.z=0;p.misc.y=b.x;p.misc.z=b.z;p.misc.w=b.w;
    p.pos.w=b.z>.5?.105:.70;p.color.w=b.z>.5?9:25;
   }else if(kind==19){
    // Heavy meat/bone chunks lead a high-velocity fan of arterial droplets or steel splinters.
    // A centred detonation uses the same distribution around the full circle.
    bool steel=b.z>.5,heavy=i%5==0,oil=steel && !heavy && i%3==1;
    float jitter=random(seed),angle=6.2831853*random(seed);
    if(dot(b.xy,b.xy)>.5 && i%5!=0)
     angle=atan2(b.y,b.x)+(jitter-.5)*(heavy?1.45:2.1);
    if(fullResFx && !steel && !heavy)angle=burstJet(angle,fxHash(asuint(a.x)^asuint(a.y)*31u));
    float2 dir=float2(cos(angle),sin(angle));
    float speed=(heavy?52:95)+(heavy?85:118)*random(seed);
    if(fullResFx && !steel && !heavy)speed*=.45+1.0*fxRand(seed^0x2f0b4c47u);
    p.pos.xy=placeOnFloor(a.xy,0);p.pos.z=5+random(seed)*8;
    p.vel.xyz=float3(dir*speed*b.w,(26+random(seed)*72)*(.55+.45*b.w));
    p.misc.y=oil?0:steel?2:heavy?1:0;p.misc.z=random(seed);p.misc.w=angle;
    p.color.rgb=lerp(float3(.19,.005,.011),float3(.48,.024,.028),random(seed));
    if(oil)p.color.rgb=float3(.028,.026,.034); // engine oil flung with the steel
    p.color.w=heavy?2.6+random(seed)*2.3:1.05+random(seed)*1.45;
   }else if(kind==13){
    float angle=random(seed)*6.283;float speed=16+random(seed)*31;
    p.vel=float4(float2(cos(angle),sin(angle))*speed+b.xy*2,30+random(seed)*37,0);
    p.misc.z=random(seed);p.misc.y=b.z;p.misc.w=angle;p.pos.w=4.8+random(seed)*2;p.color.w=1.8+random(seed)*2.1;
   }else if(kind==15){
    p.pos.z=0;p.misc.yz=b.xy/max(.01,length(b.xy));p.misc.w=b.z;p.color.w=b.z==2?15:11;p.pos.w=b.z==2?.24:.095;
   }else if(kind==10){
    // b.w low 3 bits = player weapon family + 1 (0 = hostile); upper bits = elemental muzzle style (0 = default).
    uint raw=uint(max(b.w,0.));
    uint fam=min(raw&7u,6u);
    uint elem=raw>>3;
    float2 axis=dot(b.xy,b.xy)>.0001?normalize(b.xy):float2(1,0);
    if(i==0){
     p.pos.xy=floor(a.xy)+.5;p.pos.z=0;p.pos.w=b.z==1?.001:.042;
     p.color=float4(float(elem),fam?fam-1:0,0,(5.5+random(seed)*2.5)*muzzleScale[fam]*(elem==7?1.32:1.));
     p.misc.yz=axis;p.misc.w=random(seed)*97.;
    }else{
     // Delicate curling barrel smoke wisp launched strictly forward of the muzzle tip.
     float2 perp=float2(-axis.y,axis.x);
     float sc=muzzleScale[fam]*(elem==7?1.25:1.);
     float sideSign=(i&1)?1.:-1.;
     p.pos.xy=floor(a.xy)+.5+axis*(1.6+random(seed)*2.4)+perp*((random(seed)-.5)*1.4);
     p.pos.z=1.5+random(seed)*1.5;
     p.pos.w=(fam==0?.48:.58)+random(seed)*(fam==0?.34:.46);
     float fwd=(22.+random(seed)*26.)*sc;
     float curlPush=sideSign*(6.+random(seed)*10.)*sc;
     p.vel.xyz=float3(axis*fwd+perp*curlPush,5.+random(seed)*6.5);
     p.color=float4(float(elem),float(fam),1.,(1.6+random(seed)*.95)*clamp(sc,.8,1.25));
     p.misc.yz=axis;p.misc.w=random(seed)*6.2831853;
    }
   }else if(kind==7){
    // b.x yield scale (0 = standard), b.y ring style.
    float yield=b.x>0?b.x:1;
    p.pos.z=0;p.pos.w=.32*sqrt(yield);p.color.w=4;p.misc.y=yield;p.misc.z=b.y;
   }else if(kind==4 && b.w>0){
    // Blast fireball: b=(style,energy,variant,seed). color.w is its full drawn extent.
    float energy=max(b.y,.22);
    uint style=uint(b.x);
    p.pos.z=3;p.vel=float4(0,0,style==1?5.2:4.0,0);
    p.pos.w=(style==1?1.08:style==4?.78:style==2?.86:style==3?.82:style==6?.94:style==7?.82:.94)*(.85+.22*energy);
    p.color=float4(clamp(b.z,0.,5.),1,1,BlastSize*min(45.,(style==1?55.:style==3?47.:52.)*.70*pow(energy,.58)*(.92+.20*random(seed))));
    p.misc.y=style;p.misc.z=b.w+random(seed);p.misc.w=energy;
   }else if(kind==4 && b.w<0){
    // Ground fire: b=(style,energy,variant,-seed), variant+8 when a blast lit it. Fixed on the floor; misc.w=-1 marks it.
    float energy=max(b.y,.3);
    p.pos.z=0;p.vel=0;
    // Fires burn on the floor, never on a wall face.
    if(floorRect.z>0)p.pos.xy=clamp(p.pos.xy,floorRect.xy+float2(5,7),floorRect.xy+floorRect.zw-float2(5,3));
    p.pos.w=(2.3+frac(-b.w*7.31)*1.8)*(.84+.24*energy)*.40;   // matches enhance.cpp ground_fire_seconds
    // color.w covers the flames plus the smoke rising off them (groundFire uses extent/1.45).
    p.color=float4(clamp(b.z>7.5?b.z-8:b.z,0.,4.),1,1,(b.z>7.5?BlastSize:1.)*min(32.,(10.5+random(seed)*6.5)*(.80+.28*energy)*1.45));
    p.misc.y=uint(b.x);p.misc.z=-b.w+random(seed);p.misc.w=-1;
   }else if(kind==0 && b.w>0){
    // Blast / ricochet spark: fast incandescent fragment thrown up and out.
    // b.w >= 2 aims sparks into a reflected impact cone around (b.w - 2) * 2pi.
    bool aimed=b.w>=2 && (b.z<.5 || b.z>7.5);
    float angle=aimed?(b.w-2)*6.2831853+(random(seed)-.5)*1.75:random(seed)*6.2831853,energy=max(b.y,.3);
    // One spark in four is a fast streaker that outruns the rest.
    float speed=(62+random(seed)*165)*energy*(b.x==2 || b.x==4?1.3:1)*(i%4==0?1.55:1);
    p.vel=float4(cos(angle)*speed,sin(angle)*speed*.8,24+random(seed)*92*energy,0);
    p.pos.z=3+random(seed)*4;p.pos.w=(aimed?.24:.40)+random(seed)*(aimed?.44:.76);
    p.color=float4(1,1,1,8);p.misc.y=1+b.x;p.misc.z=.65+.35*random(seed);
    if(b.z>7.5){
     // Tiny spark (b.z=8): a fine hot fleck. Speeds are squared-random, so most
     // dribble out close to the impact and a few shoot far; lives vary as widely.
     float r=random(seed),sp=(22+r*r*225)*energy;
     p.vel=float4(cos(angle)*sp,sin(angle)*sp*.8,18+random(seed)*128*energy,0);
     p.pos.xy+=float2(random(seed)-.5,random(seed)-.5)*(aimed?2.5:5.5);
     p.pos.z=2+random(seed)*6;r=random(seed);p.pos.w=(aimed?.24:.34)+r*random(seed)*(aimed?.78:1.38);
     p.color=float4(9,1,1,5.5);p.misc.z=.55+.45*random(seed);
    }else if(b.z>6.5){
     // Igniter ember (b.z=7): a glowing coal lobbed out on a high arc. It bounces,
     // skitters to rest, and (b.w>1.25, about two in three) sets a small fire there.
     float r=random(seed),toss=(32+r*random(seed)*132)*energy;
     p.vel=float4(cos(angle)*toss,sin(angle)*toss*.8,48+random(seed)*90,0);
     p.pos.z=3+random(seed)*5;p.pos.w=2.0+random(seed)*1.5;
     p.color=float4(8,(b.w>1.25 && random(seed)<.72)?1:0,1,7.5);p.misc.z=.78+.22*random(seed);
    }else if(b.z>2.5){
     // Puffs and glints: b.z 3 smoke, 4 flame tongue, 5 glint, 6 dust. color.x=b.z+1
     // tags them for update/draw; color.w is the growing radius. b.w>=2 aims the
     // puff along angle (b.w-2)*2pi (exhaust blown back from a rocket nozzle).
     uint sub=uint(b.z+.5);
     float aim=b.w>=2?(b.w-2)*6.2831853:angle,push=b.w>=2?(16+random(seed)*14)*energy:2+random(seed)*7;
     p.vel=float4(cos(aim)*push+(random(seed)-.5)*6,sin(aim)*push*.8+(random(seed)-.5)*5,
                  sub==4?16+random(seed)*14:sub==3?5+random(seed)*8:sub==6?1+random(seed)*4:0,0);
     p.pos.xy+=float2(random(seed)-.5,random(seed)-.5)*(sub==5?3:4);
     p.pos.z=sub==6?1:sub==5?3+random(seed)*3:2+random(seed)*2;
     p.pos.w=sub==5?.3+random(seed)*.25:sub==4?(.26+random(seed)*.20)*.40:sub==6?.60+random(seed)*.45:.42+random(seed)*.36;
     p.color=float4(b.z+1,1,1,(sub==5?4.5:sub==4?1.9:1.5)*(.7+.5*energy)+random(seed)*.5);
     p.misc.z=.6+.4*random(seed);
    }else if(b.z>1.5){
     // Burning fragment (b.z=2): a heavier chunk on a high arc trailing flame.
     float toss=(58+random(seed)*82)*energy;
     p.vel=float4(cos(angle)*toss,sin(angle)*toss*.8,62+random(seed)*68,0);
     p.pos.w=.82+random(seed)*.68;p.color=float4(3,1,1,12.5);p.misc.z=.82+.18*random(seed);
    }else if(b.z>.5){
     // Fire ember (b.z=1): slow glowing fleck lofted by the blast heat, drifting
     // and twinkling as it cools. color.x=2 marks it for update and draw.
     float lift=(15+random(seed)*54)*energy;
     p.vel=float4(cos(angle)*lift,sin(angle)*lift*.8,34+random(seed)*64,0);
     p.pos.z=4+random(seed)*6;p.pos.w=1.35+random(seed)*1.85;
     p.color=float4(2,1,1,3.5);p.misc.z=.78+.22*random(seed);
    }
   }else{
    float angle=random(seed)*6.2831853,speed=12+random(seed)*48;
    p.vel=float4(cos(angle)*speed+b.x*12,sin(angle)*speed+b.y*12,25+random(seed)*60,0);
    if(kind==0){p.pos.z=0;p.pos.w=.12+random(seed)*.18;p.color=float4(1,.843,.541,.28);}
    if(kind==1){
     // Directional arterial spray: mostly forward exit-wound cone + subtle back-spatter,
     // mixing fine mist with heavy drops that land as elongated spined splats.
     bool heavy=random(seed)<.38;
     float dirLen=length(b.xy);
     if(dirLen>.05){
      float baseAng=atan2(b.y,b.x)+(random(seed)<.15?3.14159:0.);
      float spread=(heavy?.75:1.15)*(random(seed)-.5);
      float sp=(heavy?34+random(seed)*82:22+random(seed)*115)*clamp(dirLen*.22,.7,1.45);
      p.vel=float4(cos(baseAng+spread)*sp,sin(baseAng+spread)*sp*.85,18+random(seed)*(heavy?56:44),0);
     }
     p.pos.w=4+random(seed)*3;
     p.color=float4(lerp(float3(.18,.004,.009),float3(.46,.020,.025),random(seed)),
                    heavy?1.10+random(seed)*1.15:.44+random(seed)*.45);
    }
    if(kind==2){p.pos.w=3+random(seed)*3;p.color=float4(lerp(float3(.34,.018,.032),float3(.48,.045,.055),step(.5,random(seed))),.3+random(seed)*.45);}
    if(kind==3){p.pos.w=2.8+random(seed)*1.8;p.color=float4(.467,.443,.42,3+random(seed)*2);p.vel.xy*=.28;p.vel.z=7;}
    if(kind==4){p.pos.w=(1.3+random(seed)*1.3)*.40;p.color=float4(1,.46,.125,.9+random(seed)*1.0);p.vel.xy*=.12;p.vel.z=14;}
    if(kind==9){p.pos.w=1;p.color.x=b.z;p.color.w=2.5;
     // Ejected from the right-hand port: mostly sideways, a little back, up in an arc.
     float fa=random(seed)*6.2831853;
     float2 fwd=dot(b.xy,b.xy)>.0001?normalize(b.xy):float2(cos(fa),sin(fa)); // atan2(0,0) would be NaN
     float2 side=float2(-fwd.y,fwd.x);
     float lift=8;                         // gun height above the floor beneath it
     p.pos.y+=lift;p.pos.z=lift;
     p.vel.xy=side*(19+random(seed)*12)-fwd*(3+random(seed)*7)+float2(random(seed)-.5,random(seed)-.5)*7;
     p.vel.z=48+random(seed)*30;
     if(b.z==3 || b.z==4)p.vel.xyz*=.8;  // heavy shells
     float axisAngle=atan2(fwd.y,fwd.x)+(random(seed)-.5)*.7; // leaves the port along the barrel
     p.misc.w=axisAngle;
     p.misc.z=(16+random(seed)*16)*(random(seed)<.5?-1:1);
     p.color.y=random(seed)*6.283;p.color.z=(random(seed)-.5)*70;}
    if(kind==5){p.pos.w=4+random(seed)*3;p.color=float4(lerp(float3(.30,.018,.032),float3(.46,.040,.052),step(.5,random(seed))),.28+random(seed)*.42);}
    if(kind==1 && b.z>.5)p.color.rgb=float3(.028,.026,.034); // oil/grease spray from machines (flag 1)
    if((kind==2 || kind==5) && b.z!=0)p.color.rgb=lerp(float3(.18,.19,.21),float3(.48,.45,.40),random(seed));
   }
   // A shot near the back wall starts above the walkable floor in screen space.
   // Keep its apparent height while ensuring solid debris lands on the floor.
   if((kind<=5 || kind==9) && bounds.z>bounds.x){
    uint open=(uint)gates.z;
    // Sparks and blast fireballs start at the visible wall contact. Torso movement stops short of the walls.
    if(kind!=0 && !(kind==4 && b.w>0)){
     if(!(p.pos.y>=111 && p.pos.y<169 && (open&1)))p.pos.x=max(bounds.x,p.pos.x);
     if(!(p.pos.y>=111 && p.pos.y<169 && (open&2)))p.pos.x=min(bounds.z,p.pos.x);
     p.pos.y=min(p.pos.y,bounds.w);
    }
    if(!((open&4) && p.pos.x>=gates.x && p.pos.x<gates.y)){
     float lift=max(0,bounds.y-p.pos.y);p.pos.y+=lift;p.pos.z+=lift;
    }
   }
   p.vel.w=p.pos.w;pool[slot]=p;
}
// Serial part of the spawn pass: resets, the lane state of bloody tracks, the
// explosion-light refresh (kind 6) and the pool cursors. The particles and
// stains themselves are written in parallel by emitSpawns.
[numthreads(1,1,1)] void spawn(uint id:SV_DispatchThreadID) {
 if(clearBrass)cursors[4]=0;
 if(clearBrass || resetPool || !(mask&2048)){for(uint lane=5;lane<=8;lane++)cursors[lane]=0;}
 if(resetPool){cursors[0]=0;cursors[1]=0;cursors[2]=0;cursors[3]=0x51a7b10d;cursors[9]=0;cursors[10]=0;}
 uint seed=cursors[3];if(!seed)seed=0x51a7b10d;
 uint totals[11]={0,0,0,0,0,0,0,0,0,0,0};
 for(uint e=0;e<spawnCount;e++) {
  float4 a=spawnData[e*2],b=spawnData[e*2+1];uint kind=(uint)a.z;if(!(mask&(1<<kind)))continue;
  if(kind==11 && uint(b.z)==2){stampTrack(a.xy,b);continue;}
  if(pooledSpawn(kind,a,b)){totals[spawnGroup(kind,b)]+=(uint)a.w;continue;}
  if(kind!=6)continue;
  for(uint i=0;i<(uint)a.w;i++) {
   uint base=1024,capacity=32,slot=base+cursors[2]%capacity;
   bool refresh=false;
   if(b.z!=0){
    // The observer sees the same explosion on consecutive arcade frames.
    // Refresh its one emitter rather than stacking copies in the light pool.
    for(uint j=base;j<base+capacity;j++){
     State prior=pool[j];
     if(prior.pos.w>0 && prior.misc.y==b.z){slot=j;refresh=true;break;}
    }
   }
   if(!refresh)cursors[2]++;
   emitParticle(kind,a,b,i,slot,seed);
  }
 }
 // emitSpawns places this frame's particles just behind the advanced cursors.
 cursors[0]+=totals[0];cursors[1]+=totals[1];cursors[4]+=totals[4];cursors[9]+=totals[9];cursors[10]+=totals[10];
 cursors[3]=mixSeed(rng(seed)^tick);
}
// The filmed marks of one command: hits, torn bodies, scorched floor, bullet pocks, a player's death.
void fxCommandMarks(uint kind,float4 a,float4 b,uint seed){
 float reach=length(b.xy);float2 way=reach>.05?b.xy/reach:fxTurn(seed^1u);
 float r=fxRand(seed^2u);
 if(kind==11 && uint(b.z)==2)return;   // a step or a tread: stampTrack prints it, and only from a wet sole
 if(kind==11 && (mask&2048)){
  // Blood leaves the wound at chest height and lands behind the body.
  float2 at=placeOnFloor(a.xy+float2(0,5)+way*2.5,1);
  bool oil=uint(b.z)==1;
  if(floorPixel(at))fxSplat(SplatSpatter,SplatSpatterCount,at,way,clamp(1.5+b.w*1.05,3.2,10.)*(.7+.6*r),.95,oil,oil?.85:.95,0,seed^3u);
 }else if(kind==19 && (mask&2048)){
  bool oil=b.z>.5;float2 at=placeOnFloor(a.xy+float2(0,4),1);
  float big=clamp(a.w/18.,.7,1.9);
  if(floorPixel(at))fxSplat(oil?SplatSpatter:SplatGush,oil?SplatSpatterCount:SplatGushCount,at,way,(oil?7:10.5)*big*(.8+.4*r),1,oil,oil?.85:1,.39,seed^4u);
 }else if(kind==18 && (mask&2048)){
  float2 at=placeOnFloor(a.xy,2);
  fxSplat(SplatPool,SplatPoolCount,at,way,16,1,false,1,7,seed^5u);
  for(uint i=0;i<6;i++){
   float t=(i+fxRand(seed^(i*71u+3u))*.7)*1.0472;float2 out1=float2(cos(t),sin(t));
   bool gush=i%2==0;
   fxSplat(gush?SplatGush:SplatSpatter,gush?SplatGushCount:SplatSpatterCount,at+out1*3,out1,(gush?14:10)*(.8+.4*fxRand(seed^(i*37u+9u))),1,false,1,gush?.39:0,seed^(i*113u+17u));
  }
 }else if(kind==15 && (mask&32768) && b.z==2){
  fxMark(FxSoot,0,a.xy+float2(0,2),fxTurn(seed^6u),(BlastSize*(15+7*r)).xx,.72+.2*r,0,float2(fxRand(seed^7u),0));
  // Beside a wall the fire blackens that too.
  float3 gap=float3(a.x-floorRect.x,floorRect.x+floorRect.z-a.x,a.y-floorRect.y);
  if(floorRect.z>0 && min(gap.x,min(gap.y,gap.z))<24*BlastSize)fxMark(FxScorch,0,a.xy,float2(1,0),52,.62+.2*r,BlastSize*(27+8*r),float2(fxRand(seed^9u),0));
 }
 else if(kind==15 && (mask&32768) && b.z<1.5)fxMark(FxPock,0,a.xy,float2(1,0),(1+.5*r).xx,.95,0,float2(fxRand(seed^8u),0));
}
// Parallel part: group (e, 0) writes command e's particles, groups (e, 1..7)
// its blood stains (hit splats, billow scorch and the seven blast jets).
[numthreads(64,1,1)] void emitSpawns(uint3 g:SV_GroupID,uint lane:SV_GroupIndex){
 uint e=g.x;if(e>=spawnCount)return;
 float4 a=spawnData[e*2],b=spawnData[e*2+1];uint kind=(uint)a.z;if(!(mask&(1u<<kind)))return;
 uint cmdSeed=mixSeed(cursors[3]^(e*0x9e3779b9u));
 if(g.y){
  uint jet=g.y-1;
  if(fullResFx && jet==0 && lane==0)fxCommandMarks(kind,a,b,cmdSeed);
  if(kind==11 && uint(b.z)!=2 && jet==0)stampSplat(a.xy,b,cmdSeed,lane);
  else if(kind==15 && b.z==2 && jet==0)stampSplat(a.xy,float4(0,0,4,5.6*BlastSize),cmdSeed,lane);
  else if(kind==15 && b.z<1.5 && (mask&32768) && jet==0 && lane<9){
   // Chipped bullet pockmark / floor & wall impact gouge (type 15).
   int gx=int(lane%3u)-1,gy=int(lane/3u)-1;
   float cov=saturate(1.1-length(float2(gx,gy))*.72)*(.75+.25*random(cmdSeed));
   int2 at=int2(a.xy)+int2(gx,gy);
   if(floorPixel(at))storeStain(at,15,cov);
   else if(doorCell(at))storeStain(at,15,cov*.85);
  }
  else if(kind==18 && (mask&2048) && jet<7){
   uint rs=cmdSeed;float rotation=random(rs)*6.2831853;
   float angle=rotation+jet*.8976;
   float2 dir=float2(cos(angle),sin(angle));
   uint js=mixSeed(cmdSeed^(jet*0x85ebca6bu));
   stampSplat(a.xy+dir*5,float4(dir,0,8+random(js)*4),js,lane);
  }
  return;
 }
 if(kind==18){
  // Each player owns a full burst. Gunfire and simultaneous deaths cannot evict it.
  uint rs=cmdSeed;float rotation=random(rs)*6.2831853;
  for(uint n=lane;n<(uint)a.w;n+=64){
   uint seed=mixSeed(cmdSeed^(n*0x27d4eb2du));
    bool tissue=n<32;
    float angle=rotation+(n%11)*.5712+(random(seed)-.5)*.58;
    if(fullResFx && !tissue)angle=burstJet(angle,cmdSeed);
    float2 dir=float2(cos(angle),sin(angle));
    float speed=18+random(seed)*(tissue?69:112);
    if(fullResFx && !tissue)speed*=.55+.95*fxRand(seed^0x2f0b4c47u);
    State piece=(State)0;
    piece.pos=float4(a.xy+dir*(random(seed)*4),max(5,b.x),1);
    piece.vel=float4(dir*speed,28+random(seed)*(tissue?88:108),1);
    piece.misc=float4(18,tissue?1:0,random(seed),angle);
    piece.color=float4(lerp(float3(.22,.005,.014),float3(.54,.028,.036),random(seed)),
                       tissue?2.6+random(seed)*3.2:1.0+random(seed)*1.4);
    pool[1184+uint(b.y)*256+n]=piece;
  }
  return;
 }
 if(!pooledSpawn(kind,a,b))return;
 uint group=spawnGroup(kind,b);
 uint base=group==10?GoreBase:group==9?FireBase:group==4?1056:group==1?960:0,capacity=group==10?GoreCapacity:group==9?FireCapacity:group==4?128:group==1?64:960;
 uint before=0,total=0;
 for(uint k=0;k<spawnCount;k++){
  float4 ka=spawnData[k*2],kb=spawnData[k*2+1];uint kk=(uint)ka.z;
  if(!pooledSpawn(kk,ka,kb) || spawnGroup(kk,kb)!=group)continue;
  if(k<e)before+=(uint)ka.w;
  total+=(uint)ka.w;
 }
 uint first=cursors[group]-total+before;
 for(uint i=lane;i<(uint)a.w;i+=64){
  uint seed=mixSeed(cmdSeed^(i*0x27d4eb2du));
  emitParticle(kind,a,b,i,base+(first+i)%capacity,seed);
 }
}
[numthreads(64,1,1)] void binParticles(uint index:SV_DispatchThreadID) {
 uint slot=index>=1024?index+32:index;   // lights (1024..1055) are not binned
 if(slot>=GoreBase)return;
 uint region=slot<1024?0:slot<FireBase?1:slot<2720?2:3;
 State p=pool[slot];
 if(fullResFx && p.misc.x!=20 && p.misc.x!=3 && p.misc.x!=16)return;   // drawn by the full-resolution layers
 if(p.pos.w>0){
  p.pos.xyz=drawnPosition(p);
  float2 centre=float2(p.pos.x,p.pos.y-p.pos.z);
  float radius=p.misc.x==1?p.color.w*2.6+1:(p.misc.x==4?p.color.w+1+visualLevel(4)*1.5:p.color.w+1);
  float2 bMin=centre-radius,bMax=centre+radius;
  if(p.pos.z>0.6 && (p.misc.x==9 || p.misc.x==13 || p.misc.x==18 || p.misc.x==19)){
   float shR=p.color.w+p.pos.z*.04+1.5;
   float2 shLo=p.pos.xy-float2(shR+p.pos.z*.35,shR+p.pos.z*.20);
   float2 shHi=p.pos.xy+float2(shR+p.pos.z*.45,shR+p.pos.z*.35);
   bMin=min(bMin,shLo);bMax=max(bMax,shHi);
  }
  int2 lo=max(int2(0,0),int2(ceil(bMin/16.))-1);
  int2 hi=min(int2(tileWidth,(height+15)/16)-1,int2(floor(bMax/16.)));
  uint group=(slot-binSlotBase(region))/32;
  for(int y=lo.y;y<=hi.y;y++)for(int x=lo.x;x<=hi.x;x++){
   uint tileBase=(y*tileWidth+x)*TileWords;
   if(p.misc.x==20)InterlockedOr(bins[tileBase+54],1u);
   if(p.misc.x==10 && p.color.z<.5)InterlockedOr(bins[tileBase+54],2u);
   if(p.misc.x==4 && p.misc.w>0)InterlockedOr(bins[tileBase+54],4u);
   InterlockedOr(bins[tileBase+binMaskWord(region)],1u<<group);
   InterlockedOr(bins[tileBase+binSlotWords(region)+group],1u<<(slot%32));
  }
 }
}


// xy velocity in native pixels/second, z density, w temperature.
RWTexture2D<float4> smokeNext : register(u0);
bool smokeSolid(float2 p){
 // The centered arcade page keeps room geometry in native coordinates.
 float pageOffset=sourceMode==2?68:0;
 p.x-=pageOffset;
 if(sourceMode==2 && (p.x<0 || p.x>=410))return true;
 // Smoke drifts above floor fixtures. Ground collision boxes and temporary
 // player movement limits cannot carve holes in the visible floor.
 if(floorRect.z>0 && inFloorRect(p))return false;
 if(bounds.z<=bounds.x)return false;
 // Vents sit in the physical wall even when a boss narrows player movement.
 float ventX=vent.x-pageOffset;
 float roomWidth=sourceMode==2?410:width;
 float4 walls=vent.z?float4(ventX+1,vent.y-151,ventX+roomWidth-54,vent.y+57):bounds;
 uint open=uint(gates.z);bool side=p.y>=111 && p.y<169;
 if((p.x<walls.x && !(side&&(open&1))) || (p.x>walls.z && !(side&&(open&2))) ||
    (p.y<walls.y && !((open&4)&&p.x>=gates.x&&p.x<gates.y)) || p.y>walls.w)return true;
 for(uint i=0;i<uint(gates.w);i++){float4 r=solids[i];if(all(p>=r.xy)&&all(p<r.xy+r.zw))return true;}
 return false;
}
[numthreads(8,8,1)] void stepSmoke(uint3 id:SV_DispatchThreadID){
 uint w,h;smokeNext.GetDimensions(w,h);if(id.x>=w||id.y>=h)return;
 float2 p=(id.xy+.5)*2.,extent=float2(w,h)*2.;
 if(floorPan){
  float2 old=p-cameraShift;
  smokeNext[id.xy]=any(old<0)||any(old>=extent)?0:smokeField.SampleLevel(smokeSampler,old/extent,0);
  return;
 }
 if(smokeSolid(p)){smokeNext[id.xy]=0;return;}
 float2 old=p-cameraShift;
 float4 prev=smokeField.SampleLevel(smokeSampler,old/extent,0);
 float2 back=p-prev.xy*dt;if(smokeSolid(back))back=p;
 back-=cameraShift;
 float4 f=0;
 if(all(back>=0) && all(back<extent)){
  f=smokeField.SampleLevel(smokeSampler,back/extent,0);
  float4 L=smokeField.SampleLevel(smokeSampler,(back+float2(-2,0))/extent,0);
  float4 R=smokeField.SampleLevel(smokeSampler,(back+float2(2,0))/extent,0);
  float4 U=smokeField.SampleLevel(smokeSampler,(back+float2(0,-2))/extent,0);
  float4 D=smokeField.SampleLevel(smokeSampler,(back+float2(0,2))/extent,0);
  float4 sides=(L+R+U+D)*.25;
  // Light diffusion keeps wisps silky without blurring away sharp curls.
  f=lerp(f,sides,saturate(dt*1.8));
  // 2D vorticity confinement: preserves rolling eddies and curling muzzle tendrils.
  float4 UL=smokeField.SampleLevel(smokeSampler,(back+float2(-2,-2))/extent,0);
  float4 UR=smokeField.SampleLevel(smokeSampler,(back+float2(2,-2))/extent,0);
  float4 DL=smokeField.SampleLevel(smokeSampler,(back+float2(-2,2))/extent,0);
  float4 DR=smokeField.SampleLevel(smokeSampler,(back+float2(2,2))/extent,0);
  float wC=(R.y-L.y)-(D.x-U.x);
  float wR=(R.y-f.y)*2.-(DR.x-UR.x);
  float wL=(f.y-L.y)*2.-(DL.x-UL.x);
  float wD=(DR.y-DL.y)-(D.x-f.x)*2.;
  float wU=(UR.y-UL.y)-(f.x-U.x)*2.;
  float2 grad=float2(abs(wR)-abs(wL),abs(wD)-abs(wU));
  float gLen=length(grad);
  if(gLen>1e-3){
   float2 n=grad/gLen;
   float2 vort=clamp(float2(-n.y,n.x)*wC*.42,float2(-90,-90),float2(90,90));
   f.xy+=vort*dt*saturate(f.z*3.5);
  }
 }
 // Fast, clean dissipation so gun smoke feels alive and never clouds the arena.
 f.xy*=exp(-dt*1.35);
 f.zw*=exp(-dt*float2(1.45,9.5));
 float phase=tick*.024;
 f.xy+=dt*(float2(sin(p.y*.095+phase)*14.,cos(p.x*.088-phase)*10.)*saturate(f.z*2.5)+float2(0,-24.*f.w-6.*saturate(f.z)));
 for(uint j=0;j<flowCount;j++){
  float4 e=flowEvents[j*2],v=flowEvents[j*2+1];float2 delta=p-e.xy;
  if(v.x==4){
   // A blast leaves a rising hot core and a cooler rolling collar.
   delta/=BlastSize;
   float d2=dot(delta,delta);
   if(d2<900.){
    // Break the circular fog disk into two rising counter-rotating
    // eddies. A cooler gap between them clears the point of impact.
    float2 q=delta/float2(9.,7.);
    float plume=exp(-dot(q,q))*(.58+.42*noise(p*.23+e.xy));
    float side=delta.x<0?-1.:1.;
    float2 arm=delta-float2(6.*side,-3.);
    float swirl=exp(-dot(arm,arm)*.023);
    f.xy+=float2(-arm.y,arm.x)*side*swirl*5.5;
    float collar=swirl*(.4+.6*noise(p*.28));
    f.xy+=delta*(plume*5.)-float2(0,32.*plume);
    f.z=min(1.05,f.z+.22*plume+.31*collar);
    f.w=min(1.,f.w+plume*.53);
   }
   continue;
  }
  if(v.x==10){
   // Living gun muzzle jet: twin-vortex roll-up strictly forward of the barrel tip.
   float2 axis=dot(e.zw,e.zw)>.0001?normalize(e.zw):float2(1,0);
   float2 perp=float2(-axis.y,axis.x);
   float along=dot(delta,axis),side=dot(delta,perp);
   if(along<.5)continue;
   uint raw=uint(max(v.z,0.));
   uint fam=min(raw&7u,6u);
   uint elem=raw>>3;
   bool hostile=fam==0;
   float sc=muzzleScale[fam]*(elem==7?1.25:1.);
   if(along>14.*sc || abs(side)>9.*sc)continue;
   float jetW=exp(-pow((along-4.5*sc)/(4.2*sc),2.)-pow(side/(3.4*sc),2.))*smoothstep(.5,1.8,along);
   if(jetW<=.005)continue;
   float sideSign=side>=0?1.:-1.;
   float2 curlVel=perp*(sideSign*26.*saturate(abs(side)/(2.2*sc)))-axis*(12.*saturate(abs(side)/(3.5*sc)));
   f.xy+=(axis*72.+curlVel)*jetW*clamp(sc,.8,1.3);
   float densAdd=jetW*(hostile?.28:(fam==5||elem==2)?.34:.48)*clamp(sc,.75,1.30);
   // Soft saturation cap prevents repeated shots from piling into opaque fog.
   f.z+=densAdd*saturate(1.-f.z*.78);
   f.w=min(1.,f.w+jetW*(hostile?.45:.85));
   continue;
  }
  if(v.x==17){
   // Interactive player & enemy wakes: running through gun smoke swirls and parts it.
   float r2=dot(delta,delta);
   if(r2>=170.)continue;
   float wake=saturate(1.-r2/170.);wake*=wake;
   float sp=length(e.zw);
   float2 dir=sp>.01?e.zw/sp:float2(1,0);
   float2 perp=float2(-dir.y,dir.x);
   float sideSign=dot(delta,perp)>=0?1.:-1.;
   f.xy+=(e.zw*22.+perp*(sideSign*18.*saturate(sp*.6)))*wake*saturate(f.z*3.+.15);
   f.z*=1.-.14*wake;
   continue;
  }
  if(v.x==7 || (v.x==15 && v.y==2)){
   // Shockwaves & explosions blast existing gun smoke outward (zero smoke added).
   float r=v.x==7?38.:34.;
   float r2=dot(delta,delta);
   if(r2>=r*r)continue;
   float wgt=saturate(1.-r2/(r*r));wgt*=wgt;
   f.xy+=delta/max(1.,sqrt(r2))*wgt*135.;
   f.z*=1.-.25*wgt;
   continue;
  }
 }
 if(smokeSolid(p+float2(sign(f.x)*2.,0)))f.x*=-.45;
 if(smokeSolid(p+float2(0,sign(f.y)*2.)))f.y*=-.45;
 smokeNext[id.xy]=clamp(f,float4(-160,-160,0,0),float4(160,160,1.35,1.));
}

// ---- Radiance cascade passes (see GiParams above) ----
RWTexture2D<float4> giEmitWrite : register(u0);
RWTexture2D<float4> giBounceWrite : register(u1);
RWTexture2D<float2> giLumaWrite : register(u2);
[numthreads(8,8,1)] void giScene(uint3 id:SV_DispatchThreadID){
 if(id.x>=width||id.y>=height)return;
 uint2 p=id.xy;
 float4 emit=0;float3 bounce=0;float2 luma=0;
 bool hud=p.y<25 || (shadows[p]&8)!=0;
 if(!hud){
  float3 c=decoded(originalPixel(p));
  float maxc=max(c.r,max(c.g,c.b)),minc=min(c.r,min(c.g,c.b));
  if(spriteAtOutput(p)){
   uint sx=dxrHiRes()?1152u:1024u;
   float4 body=dxrLight.Load(int3(p+uint2(sx,0),0));
   uint tag=uint(round(body.a*255));
   uint ink=arcade.Load(int3(int2(p)-int2(sourceMode==2?68:0,0),0));
   uint palBank=(ink&4032u)>>6u;
   bool isTurret=(palBank==50u || palBank==51u || palBank==54u || palBank==58u);
   float luminance=dot(c,float3(.3,.59,.11));
   if(isTurret){
    // Turrets never emit GI light; they only occlude.
    emit.a=giOcclude;
   }else if(giEmitterAt(p)){
    float density=smoothstep(.35,.8,luminance)*.9;
    emit=float4(c*c*giEmit*6*density,density);
   }else if(giProjectileAt(p)){
   }else if(tag && (tag&127)==1+palBank){
    bounce=srgbToLinear(c)*body.rgb*giSpriteBounce;
    emit.a=giOcclude;
   }
  }else{
   luma=float2(dot(c,float3(.3,.59,.11)),1);
   float3 direct=dxrHiRes()?dxrDenoised.Load(int3(p*2,0)).rgb:dxrDenoised.Load(int3(p,0)).rgb;
   bounce=srgbToLinear(c)*direct*giBounceScale;
   // Saturated, near-white art (neon strips, lamps, toxic pools) glows on its own.
   float sat=(maxc-minc)/max(maxc,1e-3);
   float density=smoothstep(.76,.96,maxc)*smoothstep(.42,.82,sat)*.36;
   // The Pleasure Dome's whole floor is a bright pure blue. It is paint: as a lamp it floods the room.
   if((roomMood&255u)==11u && all(float2(p)>=floorRect.xy) && all(float2(p)<floorRect.xy+floorRect.zw))density=0;
   emit=float4(c*c*giEmit*.88*density,density);
  }
 }
 // Blasts and ground fires are drawn procedurally (no emitter pixels in the
 // retail frame), so their lights emit from colour/power, sprite or floor alike.
 if(!hud){float4 glow=giEmitterGlow(p);if(glow.a>0)emit=float4(emit.rgb+glow.rgb,max(emit.a,glow.a));}
 giEmitWrite[p]=emit;
 giBounceWrite[p]=float4(bounce,1);
 giLumaWrite[p]=luma;
}
RWTexture2D<float4> giCascadeWrite : register(u0);
float2 giCameraPhase(uint level){
 return float2(uint2(giCamera)&((1u<<level)-1));
}
[numthreads(8,8,1)] void giCascade(uint3 id:SV_DispatchThreadID){
 uint level=giCascadeLevel;
 uint2 probes=giProbes(level);
 uint side=2u<<level;
 if(id.x>=probes.x*side||id.y>=probes.y*side)return;
 uint2 dir2=id.xy/probes,probe=id.xy-dir2*probes;
 uint dirs=side*side,d=dir2.y*side+dir2.x;
 float spacing=float(1u<<level);
 float2 origin=(float2(probe)+.5)*spacing-giCameraPhase(level);
 float angle=(float(d)+.5)/float(dirs)*6.2831853;
 float2 dir=float2(cos(angle),sin(angle));
 float t0=(float(1u<<(2*level))-1)/3.,t1=(float(1u<<(2*level+2))-1)/3.;
 float len=t1-t0;
 uint steps=uint(ceil(len/max(1.,spacing*.5)));
 float stepLen=len/float(steps);
 float mip=max(0.,float(level)-1.);
 float2 size=float2(width,height);
 float h2=giFalloff*giFalloff,bounceNum=stepLen*(2./(3.14159265*giFalloff))*h2;
 float he=giEmitHeight,he2=he*he;
 float3 rad=0;float T=1;
 for(uint i=0;i<steps;++i){
  float t=t0+(float(i)+.5)*stepLen;
  float2 pos=origin+dir*t;
  if(any(pos<0) || any(pos>=size)){T=0;break;}
  float2 uv=pos/size;
  float4 em=giEmitField.SampleLevel(smokeSampler,uv,mip);
  float3 bo=giBounceField.SampleLevel(smokeSampler,uv,mip).rgb;
  // Diffuse bounce: an integrable falloff (unit integral) so uniformly lit
  // surroundings return their own colour instead of growing with ray length.
  rad+=T*bo*(bounceNum/(h2+t*t));
  if(em.a>1e-5){
   float a=1.-exp(-em.a*stepLen);
   // Emitters hang giEmitHeight above the floor: the flatland gather (source
   // angle ~ size/t) times 2.83*h^2*max(t,.7h)/(h^2+t^2)^1.5 gives a raised point
   // source's floor irradiance, a bright pool that falls off like a real lamp.
   float u=he2+t*t;
   float lift=2.83*he2*max(t,.7*he)*(rsqrt(u)/u);
   rad+=T*(em.rgb/em.a)*(a*lift);
   T*=1.-a;
   if(T<.01){T=0;break;}
  }
 }
 if(level+1<giLevels && T>0){
  uint up=level+1;
  uint2 pu=giProbes(up);
  uint sideU=2u<<up;
  uint cw,ch;giCascadeRead.GetDimensions(cw,ch);
  float2 invC=1./float2(cw,ch);
  float2 g=(origin+giCameraPhase(up))/(spacing*2)-.5;
  float2 gc=clamp(g,float2(0,0),float2(pu)-1.)+.5;
  float3 acc=0;
  [unroll]for(uint k=0;k<4;++k){
   uint dc=d*4+k;uint2 dd=uint2(dc%sideU,dc/sideU);
   float2 uv=(float2(dd*pu)+gc)*invC;
   acc+=giCascadeRead.SampleLevel(smokeSampler,uv,0).rgb;
  }
  rad+=T*acc*.25;
 }
 giCascadeWrite[id.xy]=float4(rad,T);
}


// ---- Uncapped smooth motion: moving sprites near each output pixel.
// motionTags holds 1 + the object slot of the world sprite shown at each output
// pixel (0 = background art); motionVectors holds two float4s per tag:
//   [tag*2 + 0] = {step_x, step_y, frames, age}  (Machine::presentation_motion)
//   [tag*2 + 1] = {err_x,  err_y,  draw_order, depth} (Machine::presentation_motion_ext)
// The display pass re-places each sprite at its continuous sub-pixel position
// (s = xy - err + step * rem), so it needs the moving sprites that can reach
// a pixel: its own tag first, then the nearest moving ones (8 at most, within
// the 16-pixel step + 0.5-pixel sub-pixel overhang).
Texture2D<uint4> motionRows : register(t23);
StructuredBuffer<float4> motionVectors : register(t24);
RWTexture2D<uint4> motionCandidates : register(u0);
static const int MotionReach=17;
void addMotionCandidate(inout uint c[8],uint t,bool own){
 if(t==0)return;
 if(!own && all(motionVectors[t*2].xy==0) && all(motionVectors[t*2+1].xy==0))return;
 [unroll]for(int i=0;i<8;i++){if(c[i]==t)return;if(c[i]==0){c[i]=t;return;}}
}
void addDirectionalCandidate(inout uint c[8],uint t,float axisStep,float axisErr,float dist,float dir){
 // During rem in [0,1], s - xy = -err + step * rem. A source pixel at xy + dir*dist
 // can be sampled iff max(-err*dir, (step - err)*dir) > dist - 1.
 if(t==0 || max(-axisErr*dir,(axisStep-axisErr)*dir)<=dist-1.)return;
 [unroll]for(int i=0;i<8;i++){if(c[i]==t)return;if(c[i]==0){c[i]=t;return;}}
}
void addPackedCandidates(inout uint c[8],uint4 k){
 [unroll]for(int i=0;i<4;i++){
  uint a=k[i]&65535;if(a==0 || c[7]!=0)return;
  addMotionCandidate(c,a,false);
  uint b=k[i]>>16;if(b==0 || c[7]!=0)return;
  addMotionCandidate(c,b,false);
 }
}
void addPackedDirectionalV(inout uint c[8],uint4 k,float dist,float dir){
 [unroll]for(int i=0;i<4;i++){
  uint a=k[i]&65535;if(a==0 || c[7]!=0)return;
  addDirectionalCandidate(c,a,motionVectors[a*2].y,motionVectors[a*2+1].y,dist,dir);
  uint b=k[i]>>16;if(b==0 || c[7]!=0)return;
  addDirectionalCandidate(c,b,motionVectors[b*2].y,motionVectors[b*2+1].y,dist,dir);
 }
}
uint4 packCandidates(uint c[8]){return uint4(c[0]|(c[1]<<16),c[2]|(c[3]<<16),c[4]|(c[5]<<16),c[6]|(c[7]<<16));}
groupshared uint gsTagsH[8][8+MotionReach*2];
[numthreads(8,8,1)] void dilateTagsH(uint3 id:SV_DispatchThreadID,uint3 gtid:SV_GroupThreadID,uint3 gid:SV_GroupID){
 int baseX=int(gid.x)*8-MotionReach;
 int gy=int(id.y);
 if(gy<int(height)){
  for(int lx=int(gtid.x);lx<8+MotionReach*2;lx+=8){
   int sx=baseX+lx;
   gsTagsH[gtid.y][lx]=(sx>=0 && sx<int(width))?motionTags[uint2(sx,gy)]:0u;
  }
 }
 GroupMemoryBarrierWithGroupSync();
 if(id.x>=width || id.y>=height)return;
 int cx=int(gtid.x)+MotionReach;
 uint c[8]={0,0,0,0,0,0,0,0};
 addMotionCandidate(c,gsTagsH[gtid.y][cx],true);
 for(int d=1;d<=MotionReach && c[7]==0;d++){
  uint tl=gsTagsH[gtid.y][cx-d];
  if(tl!=0)addDirectionalCandidate(c,tl,motionVectors[tl*2].x,motionVectors[tl*2+1].x,float(d),-1.);
  uint tr=gsTagsH[gtid.y][cx+d];
  if(tr!=0)addDirectionalCandidate(c,tr,motionVectors[tr*2].x,motionVectors[tr*2+1].x,float(d),1.);
 }
 motionCandidates[id.xy]=packCandidates(c);
}
groupshared uint4 gsRowsV[8+MotionReach*2][8];
[numthreads(8,8,1)] void dilateTagsV(uint3 id:SV_DispatchThreadID,uint3 gtid:SV_GroupThreadID,uint3 gid:SV_GroupID){
 int baseY=int(gid.y)*8-MotionReach;
 int gx=int(id.x);
 if(gx<int(width)){
  for(int ly=int(gtid.y);ly<8+MotionReach*2;ly+=8){
   int sy=baseY+ly;
   gsRowsV[ly][gtid.x]=(sy>=0 && sy<int(height))?motionRows[uint2(gx,sy)]:uint4(0,0,0,0);
  }
 }
 GroupMemoryBarrierWithGroupSync();
 if(id.x>=width || id.y>=height)return;
 int cy=int(gtid.y)+MotionReach;
 uint c[8]={0,0,0,0,0,0,0,0};
 addMotionCandidate(c,motionTags[id.xy],true);
 uint4 centerK=gsRowsV[cy][gtid.x];
 if(centerK.x!=0u)addPackedCandidates(c,centerK);
 for(int d=1;d<=MotionReach && c[7]==0;d++){
  uint4 ku=gsRowsV[cy-d][gtid.x];
  if(ku.x!=0u)addPackedDirectionalV(c,ku,float(d),-1.);
  uint4 kv=gsRowsV[cy+d][gtid.x];
  if(kv.x!=0u)addPackedDirectionalV(c,kv,float(d),1.);
 }
 motionCandidates[id.xy]=packCandidates(c);
}


// ---- Procedural surface micro-normals, PBR roughness & edge-stopping guide ----
// Writes R16G16B16A16_FLOAT at native resolution:
//   xy = Scharr micro-normal tilt + wet blood/oil meniscus normal
//   z  = PBR roughness (0.08 wet blood/oil .. 0.34 polished tile .. 0.78 rough)
//   w  = surface class (0 floor, 1 rear wall, 2 margin/front lip, 3 sprite)
RWTexture2D<float4> surfaceWrite : register(u0);
float scorchCov(int2 c){
 uint m=stains.Load(int3(c,0));
 return (((m>>8)&15)==4)?(m&255)/255.:0.;
}
float gougeCov(int2 c){
 uint m=stains.Load(int3(c,0));
 return (((m>>8)&15)==15)?(m&255)/255.:0.;
}
float bgLumaAt(int2 p){
 int2 q=clamp(p,int2(0,0),int2(width-1,height-1));
 if(spriteAtOutput(uint2(q)))return -1;
 float3 c=decoded(originalPixel(uint2(q)));
 return dot(c,float3(.2126,.7152,.0722));
}
[numthreads(8,8,1)] void buildSurface(uint3 id:SV_DispatchThreadID){
 if(id.x>=width || id.y>=height)return;
 float2 px=float2(id.xy)+.5;
 bool departing=oldFloor.z>0 && all(px>=oldFloor.xy-float2(30,44)) &&
                all(px<oldFloor.xy+oldFloor.zw+float2(30,15));
 float4 f=departing?oldFloor:cinemaFloor;
 bool isSprite=spriteAtOutput(id.xy);
 bool spanX=f.z>0 && px.x>=f.x-30 && px.x<=f.x+f.z+30;
 bool isWall=spanX && px.y<f.y && px.y>=f.y-44;
 bool isFloor=f.z>0 && px.x>=f.x && px.x<f.x+f.z && px.y>=f.y && px.y<f.y+f.w;
 float cls=isSprite?3.:isWall?1.:isFloor?0.:2.;
 float2 mn=0;
 float rough=isWall?0.58:0.42;
 if(!isSprite){
  float c0=bgLumaAt(int2(id.xy));
  if(c0>=0){
   float s[9];
   int k=0;
   [unroll]for(int dy=-1;dy<=1;++dy)[unroll]for(int dx=-1;dx<=1;++dx){
    float v=bgLumaAt(int2(id.xy)+int2(dx,dy));
    s[k++]=v>=0?v:c0;
   }
   float gx=(3.*s[2]+10.*s[5]+3.*s[8])-(3.*s[0]+10.*s[3]+3.*s[6]);
   float gy=(3.*s[6]+10.*s[7]+3.*s[8])-(3.*s[0]+10.*s[1]+3.*s[2]);
   float edgeMag=saturate(length(float2(gx,gy))*0.5);
   rough=lerp(isWall?0.52:0.32,0.78,saturate(edgeMag*0.65+(1.-smoothstep(0.08,0.55,c0))*0.45));
  }
  if((mask&(2048|32768)) && (isFloor || isWall)){
   int2 cell=int2(id.xy)+floorOrigin;
   uint mark=fullResFx?0:stains.Load(int3(cell,0));   // the film at display resolution has its own wetness
   if(mark){
    uint type=(mark>>8)&15;
    float cov=(mark&255)/255.;
    float wet=wetness(mark);
    if(type==4 && isFloor){
     // 3D normal-mapped blast crater bowl + raised shattered rim + radiating cracks!
     float sl=scorchCov(cell-int2(1,0)),sr=scorchCov(cell+int2(1,0));
     float su=scorchCov(cell-int2(0,1)),sd=scorchCov(cell+int2(0,1));
     float2 bowl=float2(sr-sl,sd-su)*2.8;
     float2 fc=float2(cell);
     float cr0=abs(noise(fc*.68)*2.-1.),crR=abs(noise((fc+float2(1,0))*.68)*2.-1.),crD=abs(noise((fc+float2(0,1))*.68)*2.-1.);
     float2 crackN=float2(cr0-crR,cr0-crD)*3.2*saturate(cov*1.5);
     mn=clamp(mn+bowl+crackN,-0.92,0.92);
     float rimEdge=saturate(1.-abs(cov-.42)*4.2);
     rough=lerp(rough,lerp(0.86,0.38,rimEdge),cov*0.85);
    }else if(type==15){
     // Sharp chipped bullet pockmark / metallic gouge divot.
     float gl=gougeCov(cell-int2(1,0)),gr=gougeCov(cell+int2(1,0));
     float gu=gougeCov(cell-int2(0,1)),gd=gougeCov(cell+int2(0,1));
     mn=clamp(mn+float2(gr-gl,gd-gu)*1.4,-0.92,0.92);
     rough=lerp(rough,0.29,cov*0.85);
    }else if(isFloor){
     float wetRough=lerp(0.28,0.08,wet);
     rough=lerp(rough,wetRough,saturate(cov*1.25));
     float l=goreCov(cell-int2(1,0)),r=goreCov(cell+int2(1,0));
     float u=goreCov(cell-int2(0,1)),d=goreCov(cell+int2(0,1));
     mn=lerp(mn,clamp(float2(l-r,u-d)*1.8,-0.9,0.9),saturate(cov*wet));
     // Live 2D wave-equation liquid ripples on wet blood & oil puddles!
     if(wet>0.04){
      uint rw,rh;rippleField.GetDimensions(rw,rh);
      if(rw>1 && rh>1){
       float2 ruv=(float2(id.xy)+.5)/float2(width,height);
       float2 dUv=float2(1./float(rw),1./float(rh));
       float rL=rippleField.SampleLevel(smokeSampler,ruv-float2(dUv.x,0),0).x;
       float rR=rippleField.SampleLevel(smokeSampler,ruv+float2(dUv.x,0),0).x;
       float rU=rippleField.SampleLevel(smokeSampler,ruv-float2(0,dUv.y),0).x;
       float rD=rippleField.SampleLevel(smokeSampler,ruv+float2(0,dUv.y),0).x;
       mn=clamp(mn+float2(rL-rR,rU-rD)*2.4*saturate(cov*wet),-0.95,0.95);
      }
     }
    }
   }
  }
  // Toxic-room slime pools carry subtle low-roughness liquid ripples too (strictly green/wet pools).
  if(isFloor && (roomMood&255u)==3u){
   float3 bgC=decoded(originalPixel(id.xy));
   float slimeMask=smoothstep(0.06,0.18,bgC.g-max(bgC.r,bgC.b));
   if(slimeMask>0.05){
    uint rw,rh;rippleField.GetDimensions(rw,rh);
    if(rw>1 && rh>1){
     float2 ruv=(float2(id.xy)+.5)/float2(width,height);
     float2 dUv=float2(1./float(rw),1./float(rh));
     float rL=rippleField.SampleLevel(smokeSampler,ruv-float2(dUv.x,0),0).x;
     float rR=rippleField.SampleLevel(smokeSampler,ruv+float2(dUv.x,0),0).x;
     float rU=rippleField.SampleLevel(smokeSampler,ruv-float2(0,dUv.y),0).x;
     float rD=rippleField.SampleLevel(smokeSampler,ruv+float2(0,dUv.y),0).x;
     mn=clamp(mn+float2(rL-rR,rU-rD)*1.8*slimeMask,-0.95,0.95);
     rough=lerp(rough,0.14,slimeMask);
    }
   }
  }
 }
 surfaceWrite[id.xy]=float4(mn,rough,cls);
}

// ---- Real-time 2D liquid wave-equation ripple simulation (half-res) ----
// Channel .x = wave height, .y = wave velocity. World-locked during pans;
// perturbed by actor footsteps, boss treads, explosions, shockwaves & toxic drips.
RWTexture2D<float2> rippleWrite : register(u0);
[numthreads(8,8,1)] void stepRipples(uint3 id:SV_DispatchThreadID){
 uint rw,rh;rippleWrite.GetDimensions(rw,rh);
 if(id.x>=rw || id.y>=rh)return;
 if(resetPool || clearBrass){rippleWrite[id.xy]=0;return;}
 float2 p=(float2(id.xy)+.5)*2.0;
 float2 extent=float2(rw,rh)*2.0;
 float2 old=p-float2(cameraShift);
 if(floorPan){
  rippleWrite[id.xy]=(any(old<0) || any(old>=extent))?0:rippleField.SampleLevel(smokeSampler,old/extent,0);
  return;
 }
 if(any(old<0) || any(old>=extent)){rippleWrite[id.xy]=0;return;}
 float2 uv=old/extent,dUv=float2(1./float(rw),1./float(rh));
 float2 cur=rippleField.SampleLevel(smokeSampler,uv,0);
 float hL=rippleField.SampleLevel(smokeSampler,uv-float2(dUv.x,0),0).x;
 float hR=rippleField.SampleLevel(smokeSampler,uv+float2(dUv.x,0),0).x;
 float hU=rippleField.SampleLevel(smokeSampler,uv-float2(0,dUv.y),0).x;
 float hD=rippleField.SampleLevel(smokeSampler,uv+float2(0,dUv.y),0).x;
 float lap=(hL+hR+hU+hD)*.25-cur.x;
 float v=(cur.y+lap*.88)*.925;
 float h=clamp((cur.x+v)*.965,-1.,1.);
 // Actor footsteps & boss treads stir liquid pools under their feet.
 float shift=sourceMode==2?68.:0.;
 uint cMax=min(casterCount,40u);
 for(uint i=0;i<cMax;++i){
  float4 r=casters[i*2],meta=casters[i*2+1];
  float2 foot=float2(r.x+r.z*.5+shift,meta.x);
  float2 d=p-foot;
  float d2=dot(d,d);
  if(d2<42.){
   float ring=exp(-d2*.16)*sin(sqrt(d2)*1.1-float(tick)*.55);
   v+=ring*.14;
  }
 }
 // Explosions & shockwaves send dramatic concentric ripple waves across wet floors!
 uint sMax=min(spawnCount,48u);
 for(uint s=0;s<sMax;++s){
  float4 a=spawnData[s*2],b=spawnData[s*2+1];
  uint k=uint(a.z);
  if(k!=4 && k!=7 && k!=19 && !(k==15 && b.z==2))continue;
  float2 d=p-a.xy;
  float dist=length(d);
  if(dist<28.){
   float wave=exp(-dist*dist*.018)*cos(dist*.55);
   v+=wave*(k==7?.42:.26);
  }
 }
 // Subtle ambient condensation drips in Toxic Works rooms.
 if((roomMood&255u)==3u){
  uint bucket=tick/9u;
  float2 drop=floorRect.xy+float2(hash(float2(bucket,1.3)),hash(float2(bucket,7.9)))*floorRect.zw;
  float d2=dot(p-drop,p-drop);
  if(d2<24.)v+=exp(-d2*.22)*.22;
 }
 rippleWrite[id.xy]=float2(clamp(h,-1.,1.),clamp(v,-1.,1.));
}

// ---- Edge-aware A-Trous wavelet denoiser for 2x DXR ground light & specular ----
// Uses GiParams: giLevel = stride (1 or 2), giPadA = y-offset (0 irrad, 512 spec),
// giPadB = input is raw dxrLight (1) vs previous denoised buffer (0).
Texture2D<float4> denoiseIn : register(t25);
RWTexture2D<float4> denoiseOut : register(u0);
groupshared float4 gsDenoiseVal[12][12];
groupshared float gsDenoiseClass[12][12];
[numthreads(8,8,1)] void denoiseDxr(uint3 id:SV_DispatchThreadID,uint3 gtid:SV_GroupThreadID,uint3 gid:SV_GroupID){
 bool hi=dxrHiRes();
 uint2 dim=hi?uint2(width*2,height*2):uint2(width,height);
 int stride=clamp(int(giLevel),1,2);
 int yOff=giPadB?int(giPadA):0;
 uint lane=gtid.y*8u+gtid.x;
 int2 tileOrigin=int2(gid.xy)*8-int2(2,2);
 [unroll]for(uint passIdx=0u;passIdx<3u;++passIdx){
  uint idx=lane+passIdx*64u;
  if(idx<144u){
   int ly=int(idx/12u),lx=int(idx%12u);
   int2 q=clamp(tileOrigin+int2(lx,ly),int2(0,0),int2(dim)-1);
   gsDenoiseVal[ly][lx]=giPadB?dxrLight.Load(int3(q+int2(0,yOff),0)):denoiseIn.Load(int3(q,0));
   uint2 qn=hi?uint2(q)/2:uint2(q);
   gsDenoiseClass[ly][lx]=surfaceMap.Load(int3(min(qn,uint2(width-1,height-1)),0)).w;
  }
 }
 GroupMemoryBarrierWithGroupSync();
 if(id.x>=dim.x || id.y>=dim.y)return;
 int lx0=int(gtid.x)+2,ly0=int(gtid.y)+2;
 float4 cVal=gsDenoiseVal[ly0][lx0];
 float cClass=gsDenoiseClass[ly0][lx0];
 float cLum=dot(cVal.rgb,float3(.2126,.7152,.0722));
 float sigma=giPadA>1.?0.28:0.18;
 float invDenom=1./max(sigma*(0.25+cLum),0.04);
 float4 sum=cVal*0.25;
 float wSum=0.25;
 static const float kw[3]={0.25,0.5,0.25};
 [unroll]for(int dy=-1;dy<=1;++dy){
  [unroll]for(int dx=-1;dx<=1;++dx){
   if(dx==0 && dy==0)continue;
   int tx=lx0+dx*stride,ty=ly0+dy*stride;
   float qClass=gsDenoiseClass[ty][tx];
   float edgeW=(cClass<2.5 && qClass<2.5 && abs(cClass-qClass)>0.5)?0.0:1.0;
   float4 qVal=gsDenoiseVal[ty][tx];
   float qLum=dot(qVal.rgb,float3(.2126,.7152,.0722));
   float lumW=exp(-abs(qLum-cLum)*invDenom);
   float w=kw[dx+1]*kw[dy+1]*edgeW*lumW;
   sum+=qVal*w;
   wSum+=w;
  }
 }
 denoiseOut[id.xy]=sum/max(wSum,1e-4);
}
