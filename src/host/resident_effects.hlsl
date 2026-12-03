
struct Particle { float4 shape; float4 color; float4 phase; };
cbuffer Params : register(b0) {
 uint width,height,casterCount,fixtureCount;
 uint tracing,tileWidth,sourceMode,pixelCoverage;
 float dt; uint resetPool,mask,spawnCount; float4 spawnData[512];
 int2 floorOrigin, cameraShift;float brassDt;uint clearBrass,foregroundCount,hudCount;
 float4 foreground[96];float4 fixtures[12];float4 casters[840];float4 hud[420];float4 bounds,gates,solids[420];uint tick,flowCount;uint visualLevels,roomMood;float4 vent,flowEvents[64];float4 floorRect;int4 hudBanks[105];
 float4 cinemaFloor,cinemaGrade,cinemaBoss,cinemaDeath;float cinemaPulse;uint cinemaQuality,cinemaMood,cinemaPad;
 float4 oldFloor,oldGrade,oldBoss,oldDeath;float oldPulse;uint oldQuality,oldMood,oldPad;
 // particleLag: seconds a re-composite between game frames draws moving
 // particles behind their simulated position (uncapped smooth motion).
 uint floorPan;float particleLag;uint2 floorPanPadding;
 float4 recesses[32];uint recessCount;uint doorLeft,doorRight,doorPadding;
 // Between game frames: where each caster's sprite is drawn relative to its
 // newest position (pixels), so its contact shadow glides with it.
 float4 casterLag[420];
};
cbuffer CombatParams : register(b2) { uint combatCount,combatTileWidth,combatTileCapacity,combatPadding; };
struct CombatGlyph { float x,y,dx,dy,strength;uint kind,family,color; };
StructuredBuffer<CombatGlyph> combatGlyphs : register(t16);
StructuredBuffer<uint> combatTileGlyphs : register(t17);
Texture2D<uint> restingBrass : register(t8);
Texture2D<uint> restingBodies : register(t14);
Texture2D<uint> source : register(t0);
StructuredBuffer<uint> tiles : register(t2);
struct State {float4 pos;float4 vel;float4 color;float4 misc;};
// Where a particle is drawn: between game frames, airborne particles that the
// integrator moves by their velocity are drawn where they were particleLag
// seconds ago, so they glide at the display rate. Kinds with their own
// motion data, resting pieces and every game-frame composite are unchanged.
float3 drawnPosition(State s){
 uint k=(uint)s.misc.x;
 if(particleLag<=0 || s.pos.z<0 || k==6 || k==7 || k==10 || k==15 || k==18 || k==19 || k==20)return s.pos.xyz;
 float3 p=s.pos.xyz-s.vel.xyz*particleLag;
 p.z=max(p.z,0);
 return p;
}
StructuredBuffer<State> states : register(t3);
StructuredBuffer<float4> lights : register(t4);
RWTexture2D<float4> lighting : register(u0);
RWTexture2D<uint> outputImage : register(u1);
Texture2D<float4> dxrLight : register(t15);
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
    if(bank<0 || (backdrop && !(pen&4096)) || spritePixel(p,sprite,bank))
     InterlockedOr(shadowBits[int2(x,y)],scorePanel?32:8);
   }
}
// One bit per transient light; the visible room fixtures have separate bits.
Texture2D<uint> dynamicShadows : register(t10);
Texture2D<uint> receiverMap : register(t11);
RWTexture2D<uint> writeMask : register(u0);

[numthreads(8,8,1)] void markReceiver(uint3 group:SV_GroupID,uint3 lane:SV_GroupThreadID){
 int4 r=int4(casters[group.x*2]);
 int bank=int(casters[group.x*2+1].y);
 float foot=casters[group.x*2+1].x;
 int shift=sourceMode==2?68:0;
 for(int y=lane.y;y<r.w;y+=8)for(int x=lane.x;x<r.z;x+=8){
  int2 p=r.xy+int2(x,y),q=p+int2(shift,0);
  if(q.y<25 || q.x<0 || q.x>=int(width) || q.y>=int(height))continue;
  if(spritePixel(p,r,bank) && !(shadowBits[q]&8))InterlockedMax(writeMask[q],group.x+1);
 }
 uint level=visualLevel(2);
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
// Explosion styles: 0 high explosive, 1 thermobaric, 2 plasma, 3 thermite,
// 4 annihilation, 5 toroidal. Colour comes from temperature, not a palette ramp.
float3 blackbody(float t){
 t=saturate(t);
 return float3(saturate(t*2.6),pow(saturate(t*2.6-.8),1.3),pow(saturate(t*2.6-1.6),1.1));
}
float3 explosionRamp(uint style,float t){
 if(style==2 || style==4){
  // Ionised gas: violet recombination fringe, cyan shell, white core.
  float3 c=lerp(float3(.30,.08,.65),float3(.25,.75,1),saturate(t*2));
  return lerp(c,float3(1,1,1),saturate(t*2-1))*saturate(t*3);
 }
 float3 c=blackbody(t);
 return style==3?lerp(c,float3(1,1,.92)*saturate(t*2),.2):c; // slightly whiter thermite
}
float fbm3(float2 q){return noise(q)*.5+noise(q*2.03+17.1)*.3+noise(q*4.1+41.7)*.2;}
// Blast fire tag for the display pass (top byte of outputImage): how hot this
// pixel's flame is, so the output-resolution pass can re-render it finely.
static float blastHeat=0;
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
float3 explosion(float3 rgb,float2 delta,float extent,float age,uint style,uint variant,float seed,float energy,bool foreign,float3 tint){
 float dist=length(delta);
 float window=smoothstep(extent,extent*.6,dist);
 if(window<=0)return rgb;
 float R=extent*.44;
 float2 dir=delta/max(dist,.001);
 float flashLen=(style==4?.1:style==2?.075:.045)*(variant==4?1.5:1.);
 float flash=saturate(1-age/flashLen);flash*=flash;
 // Warm, compact detonation pop: a tight core and short ragged rays, not a screen wash.
 float3 flashC=(style==2 || style==4)?float3(.72,.85,1):float3(1,.88,.68);
 float rays=noise(dir*5.5+seed*9.1);rays*=rays;rays*=rays;
 float core=saturate(1.25-dist/R*(variant==4?.75:.95));core*=core;
 float flashDisk=(core+saturate(1.3-dist/R*.85)*rays*.7)*flash*window;
 if(foreign)return rgb+flashC*flashDisk*.3;
 float grow=1-exp(-age*(style==4?12.:style==2?9.:style==1?3.2:6.)*(variant==4?1.25:1.));
 float cool=style==1?1.1:style==2?2.2:style==3?1.8:style==4?3.:1.5;
 float D=0,T=0;
 [unroll]for(int i=0;i<7;i++){
  float h1=lobeHash(seed*7.13+i*1.71),h2=lobeHash(seed*3.71+i*5.13),h3=lobeHash(seed*9.37+i*2.29);
  float ang=6.2831853*(h1*.35+i/7.);
  float la=age;   // this lobe's own age (cluster lobes ignite late)
  float2 c;float r;
  if(variant==1){ // mushroom: narrow stem rising into a wide cap
   float k=i/6.;
   c=float2(cos(ang),sin(ang)*.8)*R*(.3+.5*h2)*(.35+.65*grow)-float2(0,R*.7*k*(.25+.75*grow)+age*R*(.45+.5*k));
   r=R*(.38+.3*k+.2*h3)*(.3+.7*grow)*(1+age*.75);
  }else if(variant==2){ // ground burst: wide and flat, hugging the floor
   c=float2(cos(ang)*1.3,sin(ang)*.65)*R*(.35+.6*h2)*(.35+.65*grow)-float2(0,age*R*.25);
   r=R*(.38+.35*h3)*(.3+.7*grow)*(1+age*.85);
  }else if(variant==3){ // chain cluster: three blasts igniting one after another
   uint g=uint(i)%3u;float delay=g*.07;
   la=saturate((age-delay)/(1-delay));
   float ga=6.2831853*(lobeHash(seed*2.9)+g/3.);
   float lg=1-exp(-la*7);
   c=float2(cos(ga),sin(ga)*.8)*R*(g==0?0.:.55)+float2(cos(ang),sin(ang))*R*.35*h2*lg-float2(0,la*R*.5);
   r=age<delay?0.:R*(.42+.3*h3)*(.3+.7*lg)*(1+la*.7);
  }else if(variant==4){ // fuel-air: one huge core ringed by burning gas
   c=i==0?float2(0,-age*R*.45):float2(cos(ang),sin(ang)*.8)*R*(.6+.3*h2)*(.4+.6*grow)-float2(0,age*R*(.3+.4*h3));
   r=(i==0?R*.9:R*(.36+.3*h3))*(.3+.7*grow)*(1+age*.6);
  }else{ // classic fireball
   c=float2(cos(ang),sin(ang)*.8)*R*(.35+.6*h2)*(.35+.65*grow)-float2(0,age*R*(.3+.6*h3));
   r=R*(.42+.4*h3)*(.3+.7*grow)*(1+age*.8);   // smoke keeps billowing out as it cools
   if(i==0){c=float2(0,-age*R*.55);r=R*.78*(.3+.7*grow)*(1+age*.6);}
  }
  if(r<.3)continue;
  float2 l=(delta-c)/r;
  float b=fbm3(l*1.7+float2(seed*7.1+i*3.3,age*1.4));
  float dl=length(l)+(b-.5)*.75;
  float dens=smoothstep(1.,.45,dl);
  D=max(D,dens);
  T=max(T,dens*saturate(1.15-dl)*(i==0?1.:.7+.3*h2)*exp(-la*cool*1.9));
 }
 float billow=fbm3(delta/max(R,1)*2.2+seed*13.7-float2(0,age*2.));
 // Burning pockets: the fire survives only in the turbulent cores as it cools.
 float pocket=smoothstep(.38+.3*age,.78+.15*age,fbm3(delta/max(R,1)*1.6+seed*5.3-float2(0,age*2.8))); // pockets shrink as it burns out
 T*=(.6+.8*billow)*lerp(1.,pocket,saturate(age*3.))*energy;
 float fade=1-smoothstep(.6,1,age);
 // Cooling gas becomes soot: dense, lit from inside while it still burns.
 float soot=D*saturate(age*3.2-.15)*fade*((style==2 || style==4)?.25:style==3?.6:.92)*window;
 float3 smokeC=lerp(float3(.07,.063,.06),variant==2?float3(.23,.19,.15):float3(.2,.18,.16),fbm3(delta*.2+seed*3.-float2(0,age*1.5))); // ground bursts kick up brown dust
 smokeC=smokeC*lerp(float3(1,1,1),tint,.6)+explosionRamp(style,.5)*saturate(T*3.)*saturate(T*3.)*.28;
 rgb=lerp(rgb,smokeC,saturate(soot));
 float3 em=explosionRamp(style,T)*D*(1.6+energy*.4);
 float2 polar=delta/max(R,1)*2.2+seed*13.7;
 float vein=saturate(1-abs(fbm3(polar*1.6-delta/max(R,1)*age*3.+7.3)-.5)*7);
 em+=explosionRamp(style,saturate(T+.3))*vein*vein*D*saturate(T*2.5)*.7;
 float2 cell=floor(delta/max(R,1)*7+seed*31);
 em+=explosionRamp(style,1)*step(.95,hash(cell+floor(age*18)))*D*saturate(T*3)*pow(1-age,3)*.8;
 if(style==2 || style==4)em+=float3(.35,.55,1)*saturate(1-abs(dist/R-1.6-age*1.2)*3)*(1-age)*.6;
 em+=explosionRamp(style,.6)*exp(-dist*dist/(R*R)*1.4)*exp(-age*14)*energy*.1;      // brief flash bloom on the floor
 em+=explosionRamp(style,.92)*saturate(T*1.6)*exp(-age*9)*D*.2;                      // the pop lives inside the fire: incandescent core
 em+=explosionRamp(style,.5)*exp(-dist*dist/(R*R)*.25)*(1-age)*(1-age)*energy*.14*(1-D); // floor lit by the burn
 em*=fade*window;
 blastHeat=max(blastHeat,saturate(D*fade*window*(.35+T)*1.4));
 // Compressed highlight: the hottest core stays yellow-white, never a flat white sheet.
 return rgb+em/(1+em*.6)+flashC*flashDisk*.55;
}
// Ground fire left burning around a blast: a floor patch with licking flame
// tongues in the blast's own palette, a lit floor pool, then glowing scorch.
// delta is from the patch base; extent covers the tallest tongue.
float3 groundFire(float3 rgb,float2 delta,float extent,float age,uint style,uint variant,float seed,float t){
 float rx=extent*(variant==2?.55:.46),H=extent*(variant==1?1.:.94);
 float ignite=saturate(age*9),dying=saturate((1-age)*1.9);
 float burn=ignite*dying;                                   // flames: catch fast, hold, die down
 float glow=ignite*saturate((1-age)*3.5);                   // embers outlive the flames
 float2 e2=delta/float2(rx,rx*.42);
 float e=length(e2);
 // Scorch and floor light under the patch.
 float scorch=saturate(1.15-e)*saturate(age*2.5);
 rgb*=1-.5*scorch*(.6+.4*noise(delta*.7+seed*9));
 float flick=.8+.2*noise(float2(t*9,seed*31));
 rgb+=explosionRamp(style,.5)*pow(saturate(1-e*.42),2)*burn*.3*flick;
 float cell=noise(delta*.95+seed*17+float2(0,t*.05));
 float ember=smoothstep(.58,.8,cell)*saturate(1.05-e)*glow*(.55+.45*noise(float2(t*4,cell*40)));
 // Flame field: noise scrolling upward, narrowing with height.
 // Each column licks to its own flickering height, so the edge reads as tongues.
 float col=noise(float2(delta.x*.42+seed*7,t*3.3));
 float h=saturate(-delta.y/max(H*(.35+.65*burn)*(.4+.75*col),.5));
 float u=delta.x/rx;
 float base=delta.y>0?saturate(1.1-e):1;                    // below the base line only inside the patch
 float n=fbm3(float2(delta.x*.5+seed*13,(delta.y+t*26)*.15));
 float n2=noise(float2(delta.x*.9-seed*5,(delta.y+t*42)*.4));
 float D=(n*.85+n2*.3)*1.3-h*1.-u*u*(.6+.9*h)-.08;
 D*=base*step(-1.15,-abs(u))*burn;
 float T=saturate(D*2.6);
 // Yellow at the root, orange body, red tips: never a white sheet.
 float temp=T*(1-h*.6)*(.85+.15*flick);
 float3 fc=explosionRamp(style,.3+.26*temp);
 float a=saturate(T*2.4);
 rgb=lerp(rgb,fc,a*.85)+fc*a*.12;
 // Thin smoke curling off the tongue tips.
 float wisp=saturate((n-.45)*3)*smoothstep(.55,1,h)*saturate(1-abs(u))*burn*(1-a);
 rgb=lerp(rgb,float3(.09,.08,.075),wisp*.3);
 rgb+=explosionRamp(style,.42)*ember*.9;
 blastHeat=max(blastHeat,saturate(a*(.25+temp)*.8+ember*.3));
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
uint originalPixel(uint2 pos) {
 if(sourceMode==0)return source[pos];
 if(sourceMode==2) {
  if(pos.x<68 || pos.x>=478)return 0;
  pos.x-=68;
 }
 uint index=arcade[pos];
 uint color=palette[uint2(index&4095,0)];
 // The indexed upload resolves identified tank-shadow stipple to floor
 // coverage. Half-opacity black matches the checkerboard's average coverage.
 return pixelCoverage && (index&8192)!=0 && !(mask&(1u<<21)) ? (color&0xfefefe)>>1 : color;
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
 return lerp(float3(.13,.012,.022),float3(.66,.17,.14),face*face);
}
// About one torn piece in twelve is a bloodied bone shard rather than meat.
bool boneShard(float tissue){return frac(tissue*7.31+.137)<.08;}
float3 boneColor(float face){return lerp(float3(.30,.21,.17),float3(.84,.75,.62),saturate(face*1.15));}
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
 float thick=saturate(coverage*(.3+.85*around))*(type==2?.55:1.);
 float edge=saturate(coverage-min(min(l,r),min(u,d)));
 float fresh=pow(saturate(1-age/2400.),2.);
 float cure=smoothstep(600.,6000.,age);
 float3 thinC=lerp(float3(.56,.032,.034),float3(.33,.07,.048),cure);
 float3 thickC=lerp(float3(.33,.006,.016),float3(.15,.032,.024),cure);
 float3 blood=lerp(thinC,thickC,thick);
 if(type>=5 && type<=12){blood=fleshColor(float((type-5)%4)/3.)*(.8+.2*fresh);thick=max(thick,.7);}
 if(type==3){thick=min(thick,.3);blood=lerp(thinC,thickC,.5);}
 float base=dot(rgb,float3(.3,.55,.15));
 // The surface shows through thin blood stained red; it never lifts the pigment.
 float3 col=lerp(rgb*float3(.86,.3,.28),blood*(.84+.34*base),saturate(.45+thick*.75));
 col*=1-.4*edge*cure;
 float2 grain=float2(noise(float2(cell)*.71),noise(float2(cell)*.71+17.3))-.5;
 float3 n=normalize(float3((l-r)*1.7+grain.x*.35,(u-d)*1.7+grain.y*.35,1));
 float facing=saturate(dot(n,normalize(float3(-.38,-.52,1.75))));
 float gloss=(.25+.75*wet)*(.3+.7*fresh)*saturate(thick*1.7);
 // Broad wet sheen plus a sharp highlight where the meniscus faces the light.
 col+=float3(.55,.10,.10)*pow(facing,6)*gloss*.35+float3(1,.82,.78)*pow(facing,48)*gloss*1.15;
 return lerp(rgb,col,saturate(coverage*(type==2?.84:.97)));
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
bool oilDrop(float3 c){return c.b>=c.r;} // droplets are dark blue-black, blood is red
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
// Only contact drips and attached tissue can mark raised surfaces.
bool wallStain(uint type){return type==3 || (type>=9 && type<=12) || type==14;}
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
 float rim=floorRect.z>0?smoothstep(0,9,distance*(.7+.65*noise(local*.24))):1.;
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
};
bool giEmitterAt(uint2 p){
 float2 q=float2(p)+.5;
 for(uint i=0;i<giEmitterCount;++i)
  if(all(q>=giEmitters[i].xy) && all(q<giEmitters[i].zw))return true;
 return false;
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
float3 giIrradiance(uint2 p){
 if(!giEnabled)return 0;
 uint2 probes=giProbes(0);
 float3 sum=0;
 [unroll]for(uint d=0;d<4;++d)
  sum+=giCascadeRead.Load(int3(uint2(d&1,d>>1)*probes+p,0)).rgb;
 return sum*(.25*giGain);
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
// Half-resolution ray-traced in-scatter (dxr_lighting.hlsl inscatter), stored
// right of the ground irradiance at x = 560, upsampled bilinearly.
float3 giVolumetric(uint2 p){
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
float3 giGround(float3 rgb,uint2 p,float3 groundLight,float3 groundSpec,float specBase,float specScale){
 float3 albedo=rgb*giAlbedoScale(p);
 return lightShoulder(albedo*(groundLight+giIrradiance(p))*giKeep(1)+groundSpec*(specBase+specScale*rgb));
}
[numthreads(8,8,1)] void composite(uint3 id:SV_DispatchThreadID) {
 if(id.x>=width||id.y>=height)return;
 uint original=originalPixel(id.xy);
 if(sourceMode==2 && (id.x<68 || id.x>=478)) {
  outputImage[id.xy]=original;
  return;
 }
 int2 nativePixel=int2(id.xy)-int2(sourceMode==2?68:0,0);
 uint ink=pixelCoverage && sourceMode!=3?arcade.Load(int3(nativePixel,0)):0;
 bool visibleSprite=(ink&4096)!=0;
 uint hudBits=hudCount?shadows[id.xy]:0;
 bool protectedHud=(hudBits&8)!=0;
 bool scorePanel=(hudBits&32)!=0 && !protectedHud;
 // Hardware ray-traced room light (dxr_lighting.hlsl): HDR irradiance multiplies
 // the art; specular adds. Bright unmatched sprite pixels stay emissive.
 bool dxrOn=(mask&(1u<<21)) && !protectedHud;
 float2 pixel=float2(id.xy)+.5;
 bool departing=oldFloor.z>0 && all(pixel>=oldFloor.xy-float2(30,44)) &&
                all(pixel<oldFloor.xy+oldFloor.zw+float2(30,15));
 float4 roomFloor=departing?oldFloor:cinemaFloor;
 bool frontWall=roomFloor.z>0 && pixel.x>=roomFloor.x-30 && pixel.x<roomFloor.x+roomFloor.z+30 &&
                pixel.y>=roomFloor.y+roomFloor.w && pixel.y<roomFloor.y+roomFloor.w+15;
 float3 groundLight=1,groundSpec=0;
 bool hasGroundLight=false;
 if(dxrOn){
  if(!visibleSprite){
   // 3x3 tent resolves the world-locked shadow and occlusion dither.
   groundLight=0;
   [unroll]for(int ty=-1;ty<=1;++ty)[unroll]for(int tx=-1;tx<=1;++tx){
    int2 at=clamp(int2(id.xy)+int2(tx,ty),int2(0,0),int2(width-1,height-1));
    if(frontWall)at.y=max(at.y,int(ceil(roomFloor.y+roomFloor.w-.5)));
    groundLight+=dxrLight.Load(int3(at,0)).rgb*((2-abs(tx))*(2-abs(ty))/16.);
   }
   hasGroundLight=true;
   // The specular row carries the same penumbra dither: resolve it with the
   // same tent so floor highlights do not sparkle.
   if(id.y<256){
    [unroll]for(int sy=-1;sy<=1;++sy)[unroll]for(int sx=-1;sx<=1;++sx){
     int2 at=clamp(int2(id.xy)+int2(sx,sy),int2(0,0),int2(width-1,min(height,256)-1));
     if(frontWall)at.y=max(at.y,int(ceil(roomFloor.y+roomFloor.w-.5)));
     groundSpec+=dxrLight.Load(int3(at+int2(0,256),0)).rgb*((2-abs(sx))*(2-abs(sy))/16.);
    }
   }
  }else{
   float4 body=dxrLight.Load(int3(id.xy+uint2(1024,0),0));
   uint tag=uint(round(body.a*255));
   float3 inkColor=float3((original>>16)&255,(original>>8)&255,original&255)/255.;
   float3 lit;
   if(tag && (tag&127)==1+((ink&4032)>>6)){
    // Edge-aware tent: average only receivers of this same sprite, so the
    // body light loses its shadow dither without bleeding across actors.
    float3 shine=0;float weight=0;float3 bodySum=0;
    [unroll]for(int by=-1;by<=1;++by)[unroll]for(int bx=-1;bx<=1;++bx){
     int2 at=clamp(int2(id.xy)+int2(bx,by),int2(0,0),int2(width-1,height-1));
     float4 n=dxrLight.Load(int3(at+int2(1024,0),0));
     if(uint(round(n.a*255))!=tag)continue;
     float w=(2-abs(bx))*(2-abs(by))/16.;
     bodySum+=n.rgb*w;weight+=w;
     if(at.y<256)shine+=dxrLight.Load(int3(at+int2(1024,256),0)).rgb*w;
    }
    body.rgb=bodySum/max(weight,1e-4);shine/=max(weight,1e-4);
    lit=inkColor*(body.rgb+giIrradiance(id.xy)*giSpriteBounce)*giKeep(giSpriteBounce)+shine*((tag&128)?.55:.16);
   }else{
    groundLight=0;
    [unroll]for(int ty=-1;ty<=1;++ty)[unroll]for(int tx=-1;tx<=1;++tx){
     int2 at=clamp(int2(id.xy)+int2(tx,ty),int2(0,0),int2(width-1,height-1));
     if(frontWall)at.y=max(at.y,int(ceil(roomFloor.y+roomFloor.w-.5)));
     groundLight+=dxrLight.Load(int3(at,0)).rgb*((2-abs(tx))*(2-abs(ty))/16.);
    }
    hasGroundLight=true;
    // Projectiles are not emissive (user, 2026-11-28): they take the room light
    // like any surface instead of keeping their bright pixels at full strength.
    float k=giProjectileAt(id.xy)?1:.55*(1-smoothstep(.55,.95,max(inkColor.r,max(inkColor.g,inkColor.b))));
    lit=inkColor*lerp(float3(1,1,1),min(groundLight,1),k);
   }
   uint3 c8=(uint3)(saturate(lightShoulder(lit))*255+.5);
   original=(c8.x<<16)|(c8.y<<8)|c8.z;
  }
 }
 float3 cinemaRgb=float3((original>>16)&255,(original>>8)&255,original&255)/255.;
 uint pixelMood=departing?oldMood:roomMood;
 cinemaRgb=roomCinema(cinemaRgb,id.xy,protectedHud || (visibleSprite && !scorePanel),departing);
 uint3 cinema8=(uint3)(saturate(cinemaRgb)*255+.5);
 original=(cinema8.x<<16)|(cinema8.y<<8)|cinema8.z;
 uint tile=(id.y/16)*tileWidth+id.x/16;
 uint overlays=tiles[tile*55+54];
 bool spriteEffect=((overlays&1) && (mask&(1u<<20))) || ((overlays&2) && (mask&1024)) || ((overlays&4) && (mask&16));
 bool protectedSprite=visibleSprite && !scorePanel && !spriteEffect;
 bool combatProtected=protectedHud || (visibleSprite && !scorePanel);
 if(protectedSprite || protectedHud || mask==0 ||
    id.x<4||id.x>=width-4||id.y<4||id.y>=height-4){
  if(dxrOn && !visibleSprite){
   float3 lit=giGround(float3((original>>16)&255,(original>>8)&255,original&255)/255.,id.xy,groundLight,groundSpec,.42,0);
   uint3 c8=(uint3)(saturate(lit)*255+.5);original=(c8.x<<16)|(c8.y<<8)|c8.z;
  }
  float3 direct=float3((original>>16)&255,(original>>8)&255,original&255)/255.;
  if(!combatProtected)applyCombatGlyphs(direct,float2(id.xy)+.5);
  uint3 outDirect=(uint3)(saturate(direct)*255+.5);
  outputImage[id.xy]=(outDirect.x<<16)|(outDirect.y<<8)|outDirect.z;return;
 }
 if(dxrOn && !hasGroundLight){
  groundLight=0;
  [unroll]for(int ty=-1;ty<=1;++ty)[unroll]for(int tx=-1;tx<=1;++tx){
   int2 at=clamp(int2(id.xy)+int2(tx,ty),int2(0,0),int2(width-1,height-1));
   if(frontWall)at.y=max(at.y,int(ceil(roomFloor.y+roomFloor.w-.5)));
   groundLight+=dxrLight.Load(int3(at,0)).rgb*((2-abs(tx))*(2-abs(ty))/16.);
  }
 }
 float3 sceneTint=dxrOn?min((groundLight+giIrradiance(id.xy))*giKeep(1),1.6):1;
 float3 rgb=float3((original>>16)&255,(original>>8)&255,original&255)/255.;
 uint owner=casterCount?receiverMap[id.xy]:0;
 bool ground=!owner;
 if(pixelCoverage)ground=!visibleSprite;
 else if(owner)ground=casters[(owner-1)*2+1].w==4;
 ground=ground && !scorePanel;
 float surface=-1; // computed once, only where a deposit exists
 float wetDeposit=0;
 uint rimLevel=visualLevel(1), contactLevel=visualLevel(2), materialLevel=visualLevel(3);
 if(!visibleSprite && rimLevel) {
  uint edge=(spriteAtOutput(id.xy-uint2(1,0))?1:0)+(spriteAtOutput(id.xy+uint2(1,0))?1:0)+
            (spriteAtOutput(id.xy-uint2(0,1))?1:0)+(spriteAtOutput(id.xy+uint2(0,1))?1:0);
  float3 color=lerp(float3(1,1,1),roomTint(pixelMood),.5);
  float3 lit=max(sceneTint,float3(.72,.72,.72));
  // Overhead room lights: the edge facing up the screen takes the strong rim,
  // the sides a weaker one, the underside none.
  float top=spriteAtOutput(id.xy-uint2(0,1))?0.:1.;
  float rimGain=(.012+.010*rimLevel)*(.45+1.9*top);
  rgb+=color*lit*edge*rimGain;
 }
 if(!frontWall && !visibleSprite && !scorePanel && contactLevel && (shadows[id.xy]&16))
  rgb*=1-(.035+.025*contactLevel);
 if((mask&(2048|32768)) && ground){
  int2 wallCell=int2(id.xy);bool doorway=!doorCell(wallCell);
  uint mark=doorway?0:stains.Load(int3(wallCell+floorOrigin,0));
  bool sideWall;float rise=(mask&2048)?wallRise(float2(id.xy),sideWall):0;
  float soak=0;
  if(rise>0 && !doorway && wallCell.x==int(id.x) && (!mark || ((mark>>8)&15)==14)){
   uint source;soak=wallSoak(int2(id.xy),rise,sideWall,source);
   if(soak<.04)soak=0;
   else if(!mark)mark=(source&~4095u)|(14u<<8)|1u;
  }
  if(mark && (((mark>>8)&15)==4 ? (mask&32768) : (mask&2048)) &&
     (wallStain((mark>>8)&15) || floorPixel(id.xy))){
   uint type=(mark>>8)&15;float coverage=(mark&255)/255.;float wet=wetness(mark);
   float age=stainAge(mark);
   if(type!=3 && type!=4 && type<9)coverage*=floorCoverage(id.xy);
   else coverage*=recessFade(id.xy);
   if(type==3)coverage*=saturate(age*.07-(1-coverage));
   surface=drawnSurface(id.xy);coverage*=surface;
   wetDeposit=max(wetDeposit,wet*coverage);
   if(type==14){
    // Wall film: absorptive, so the wall's panels and rivets stay readable.
    // Fresh spray is glossy arterial red; it oxidises brown over ~2 minutes and
    // the run grows downward as lower (fainter) cells are revealed.
    float reveal=saturate(age*.05-(1-coverage)*1.6);
    float c=max(coverage*reveal*wallReach(rise,sideWall,wallCell+floorOrigin),soak*surface*recessFade(id.xy));
    if(sideWall)c*=sideDoorFade(float2(id.xy));
    float fresh=pow(saturate(1-age/2400.),2.),cure=smoothstep(600.,6000.,age);
    float3 film=lerp(float3(.62,.05,.05),float3(.40,.10,.07),cure);
    float wallLuma=dot(rgb,float3(.3,.55,.15));
    // Absorption, not a tint: even a thin layer on a pale panel is red, never pink.
    float3 stained=rgb*pow(film,saturate(c*1.15)*1.25)*(1-.25*c*cure)*(1-.4*c*wallLuma);
    // Thick film has body: it takes the floor pools' pigment, so the heavy
    // base of the wall matches the blood it rises from; thin spray stays a stain.
    float3 pigment=lerp(lerp(float3(.56,.032,.034),float3(.33,.07,.048),cure),
                        lerp(float3(.33,.006,.016),float3(.15,.032,.024),cure),c*.55);
    stained=lerp(stained,pigment*(1.05+.6*wallLuma),saturate(c*c*.6));
    stained+=float3(.30,.03,.03)*c*fresh*(1-dot(rgb,float3(.3,.55,.15)));   // shows on dark panels too
    float glint=goreCov(wallCell+floorOrigin-int2(0,1))<.05 && c>.5?1:0; // wet top edge of each mark
    stained+=float3(.9,.75,.7)*glint*fresh*wet*.35;
    rgb=lerp(rgb,stained,saturate(c*1.2));
   }else if(bloodType(type) || (type>=5 && type<=12)){
    rgb=shadeGore(rgb,int2(id.xy)+floorOrigin,type,coverage,age,wet);
   }else{
    float3 pigment=type==4?float3(.048,.034,.030):oilColor(float2(int2(id.xy)+floorOrigin),wet);
    rgb=lerp(rgb,pigment*(.7+dot(rgb,float3(.4,.45,.15))),coverage*.91);
   }
  }
 }
 if((mask&2048) && ground){
  int2 bodyCell=int2(id.xy)+floorOrigin;
  uint piece=restingBodies.Load(int3(bodyCell,0));
  if(piece){
   if(surface<0)surface=drawnSurface(id.xy);
   // Settled fragments: the packed coverage is honoured (sustained boss fire
   // must not become an opaque chrome sheet) and brightness stays capped. Each
   // chunk is bevelled against the upper-left light so it reads as a solid piece.
   float3 debris=float3((piece>>16)&255,(piece>>8)&255,piece&255)/255.;
   debris*=min(1.,.54/max(.001,max(debris.r,max(debris.g,debris.b))));
   bool lit=restingBodies.Load(int3(bodyCell-int2(1,1),0))==0;
   bool shaded=restingBodies.Load(int3(bodyCell+int2(1,1),0))==0;
   float wetGlint=debris.r>debris.g*1.6 && lit ? .5 : .18;
   debris=debris*(lit?1.16:1)*(shaded?.58:1)+float3(1,.8,.75)*(lit && !shaded?wetGlint*.22:0);
   rgb=lerp(rgb,debris,(float(piece>>24)/255.)*floorCoverage(id.xy)*surface);
  }else if(floorPixel(id.xy) && restingBodies.Load(int3(bodyCell-int2(1,1),0))){
   rgb*=.62; // soft contact shadow down-right of each chunk
  }
 }
 if(materialLevel && wetDeposit>0){
  float smoke=0;
  if(mask&65536)smoke=smoothstep(.015,.3,smokeField.SampleLevel(smokeSampler,(float2(id.xy)+.5)/(ceil(float2(width,height)/4)*4),0).z);
  float2 world=float2(id.xy)+float2(cameraShift);
  float ripple=pow(saturate(.5+.5*sin(length(world-floorRect.xy)*(.72+materialLevel*.16)-tick*.08)),8);
  float sheen=saturate(noise(world*.18+tick*.004)-.52)*1.8;
  rgb+=roomTint(pixelMood)*(.018+.012*materialLevel)*(ripple*.65+sheen)*wetDeposit*(.45+smoke*.55);
 }
 uint spillLevel=visualLevel(5);
 if(spillLevel && !visibleSprite) {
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
 if(!visibleSprite && !scorePanel && (mask&512)){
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
 if((!visibleSprite || scorePanel) && (mask&65536)){
  float4 fog=smokeField.SampleLevel(smokeSampler,(float2(id.xy)+.5)/(ceil(float2(width,height)/4)*4),0);
  if(fog.z>.012){
   float2 pos=(float2(id.xy)-fog.xy*.22)*.095+float2(tick*.004,-tick*.003);
   // Fold coarse eddies into the density contour so the plume has rolling
   // edges, with finer breakup where the moving front thins into wisps.
   float2 curl=float2(noise(pos*.66),noise(pos*.66+5.7))-.5;
   float detail=noise(pos+2.3*curl)*.74+noise(pos*2.45+curl)*.26;
   // Integrate three billowing density slices through the flow field.
   float transmission=1;float3 vapor=0;
   [unroll]for(int layer=0;layer<3;layer++){
    float depth=layer*.5;
    float density=smoothstep(.12,.86,detail*.48+.52*noise(pos*(1.12+depth*.53)+curl+depth*4.6));
    float alpha=1-exp(-fog.z*(.12+.78*density));
    float3 tone=lerp(float3(.17,.18,.21),float3(.76,.77,.78),density*(1-depth*.28));
    vapor+=transmission*alpha*(tone+fog.w*float3(.07,.031,.015));transmission*=1-alpha;
   }
   float opacity=.5*min(.90,1-transmission)*(owner?.42:1.);
   float3 scatter=vapor/max(.001,1-transmission);
   rgb=lerp(rgb,scatter,opacity);
  }
 }
 if(dxrOn && !visibleSprite)rgb=giGround(rgb,id.xy,groundLight,groundSpec,.28,.5);
 uint base=tile*55;
 uint groups=tiles[base], slots=0, group=0,slotBase=0;
 uint brassGroups=(mask&(512|262144))?tiles[base+33]:0;
 // Visit occupied slots in original pool order for deterministic blending.
 while(groups!=0 || slots!=0 || brassGroups!=0) {
  if(slots==0){
   if(groups==0){groups=brassGroups;brassGroups=0;slotBase=1056;base+=33;}
   group=firstbitlow(groups);
   groups&=groups-1;
   slots=tiles[base+1+group];
  }
  uint slot=slotBase+group*32+firstbitlow(slots);
  slots&=slots-1;
  State state=states[slot];
  if(state.pos.w<=0)continue;
  state.pos.xyz=drawnPosition(state);
  Particle p;p.shape=float4(state.pos.x,state.pos.y-state.pos.z,state.color.w,state.misc.x);
  uint kind=(uint)state.misc.x;
  // The life/score HUD sits above all gore, spray and debris.
  if(scorePanel)continue;
  bool blastBall=kind==4 && state.misc.w>0;
  if(visibleSprite && kind!=10 && !blastBall && (kind==20 ? (ink&0xfc0)!=uint(state.misc.w) : !scorePanel))continue;
  float fadeTime=(kind==3 || kind==4 || kind==16)?.8:.4;
  p.color=float4(state.color.rgb,saturate(state.pos.w/fadeTime));p.phase=float4(state.pos.w/state.vel.w,state.pos.z,state.pos.y,0);
  float2 delta=float2(id.xy)+.5-p.shape.xy;
  float size=p.shape.z;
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
                  lerp(float3(.15,.005,.018),lerp(float3(.77,.06,.09),float3(.91,.42,.34),state.misc.z),face);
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
    float front=saturate(1-abs(radial-(4+age*19))*.55);
    // Broken skirt of floor dust riding the blast wave, tinted by the room light.
    float dust=front*fade*smoothstep(.3,.8,noise(delta*.3+state.misc.z*7));rgb=lerp(rgb,float3(.55,.45,.34)*sceneTint,dust*.3);
   }else if(variant==1){
    float arc=abs(dot(delta,perp)-sin(floor(t*.5)+state.misc.z)*1.25*age);
    if(t>=0 && t<12*fade && arc<1.25)rgb+=float3(.15,.72,1)*fade*(1-arc*.64);
   }else{
    if(t>=0 && t<6*fade && v<max(.65,1.6-t*.22))rgb+=float3(1,.61,.19)*fade;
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
   rgb+=(ring==1?float3(.06,.12,.24):float3(.24,.12,.04))*bloom*.35;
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
    if(ring==1)rgb+=float3(.08,.16,.32)*compress*strength*.25;                     // ion glow
   }
   continue;
  }
  if(kind==10){
   if(!(mask&1024))continue;
   // Origin is the centre of the first empty pixel past the scanned barrel tip.
   // A white-hot core, a ragged forward plume, two short side prongs and a
   // warm glow; the shape is re-rolled per shot so held fire flickers.
   float2 axis=state.misc.yz,normal=float2(-axis.y,axis.x);
   float along=dot(delta,axis)+.5,side=dot(delta,normal);
   uint family=(uint)state.color.y;
   float energy=family==5?1.:0.;
   float life=saturate(p.phase.x*2.2);
   float reach=size*(.45+.55*p.phase.x);
   uint seed=asuint(state.misc.w);
   float cut=frac(sin(floor(along)*12.9898+state.misc.w*78.233)*43758.5453);
   float spread=family==1?1.55:1.;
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
   float3 flame=lerp(tip,lerp(mid,hot,saturate(heat*1.6-.6)),saturate(heat*2));
   // Forward-only glow: nothing is painted behind the first empty pixel.
   float glow=along>=0?saturate(1-length(float2(along/reach,side/(reach*.45))))*.32:0;
   rgb=lerp(rgb,flame,shape*life)+lerp(float3(1,.52,.16),float3(.3,.62,1),energy)*glow*glow*life;
   continue;
  }
  if(kind==9) {
   if(!(mask&512))continue;
   float2 axis=state.misc.yz;
   uint family=(uint)state.color.x;
   float coverage=casingCoverage(delta,axis,family);
   if(coverage<=0)continue;
   float shade=casingShade(delta,axis,family,state.color.y);
   float3 brass=caseTint[family]*shade+float3(1,.93,.74)*saturate(shade-1)*.6;
   rgb=lerp(rgb,brass*sceneTint,coverage*p.color.a);
   continue;
  }
  if(kind==0 && state.misc.y>.5){
   // Blast spark: motion-blurred streak cooling white -> orange -> red as it flies.
   float2 v=float2(state.vel.x,state.vel.y-state.vel.z);
   // color.x: 1 spark, 2 ember, 3 burning fragment (comet).
   bool ember=state.color.x>1.5 && state.color.x<2.5,comet=state.color.x>2.5;
   float2 tail=-v*(comet?.085:.046);
   float h=saturate(dot(delta,tail)/max(dot(tail,tail),.01));
   float cov=saturate((comet?1.7:1.15)-length(delta-tail*h)*(comet?.85:1.35))*(1-h*(comet?.8:.65));
   float halo=ember?0:saturate(1-length(delta)*(comet?.24:.45));halo*=halo*(comet?.5:.2);
   if(cov+halo<=0)continue;
   uint style=uint(state.misc.y)-1;
   float heat=p.phase.x*state.misc.z;
   float flick=.7+.3*hash(float2(slot,tick));
   if(ember){flick=.35+.65*hash(float2(slot,tick>>2));heat=.25+.6*heat;}
   else if(!comet && heat<.3)flick*=.4+1.5*step(.55,hash(float2(slot,tick>>1))); // dying sparks crackle
   if(comet){
    // White-hot head, flame tail that licks and cools along its length.
    float lick=.6+.4*noise(float2(h*5-tick*.35,slot));
    rgb+=explosionRamp(style,saturate(.95-h*.6)*(.45+.55*heat))*cov*lick*(.7+heat)+explosionRamp(style,.6)*halo*heat;
    continue;
   }
   rgb+=explosionRamp(style,.35+.75*heat)*(cov*flick*(.5+heat)+halo*heat);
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
   rgb=explosion(rgb,delta,size,1-p.phase.x,uint(state.misc.y),uint(state.color.x),state.misc.z,state.misc.w,visibleSprite,sceneTint);
   continue;
  }
  if(kind==4 && state.misc.w<-.5){
   rgb=groundFire(rgb,delta,size,1-p.phase.x,uint(state.misc.y),uint(state.color.x),state.misc.z,(tick%65536u)*.0167);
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
    // Airborne blood: a streak along the projected screen velocity with a bright head.
    float2 v=float2(state.vel.x,state.vel.y-state.vel.z);float speed=length(v);
    float2 axis=speed>1?v/speed:float2(1,0);
    float stretch=1+min(speed,160.)/45.;
    float along=dot(delta,axis);
    q=float2((along+size*(stretch-1))/(size*stretch),dot(delta,float2(-axis.y,axis.x))/size);
    color=lerp(color,float3(1,.42,.40),saturate(along/size-.1)*.45);
   }
   float shape=length(q)+.12*sin(q.x*5+p.phase.y);
   alpha*=saturate((1-shape)*max(size,.7)+.5);
   if(kind==2||kind==5)color*=.65+.45*saturate(.5-delta.y/(size*2));
   if(kind==1 && oilDrop(color))color+=float3(.30,.33,.38)*saturate(1-length(q+float2(.3,.4))*2.4);
  }
  if(kind==4)rgb+=color*alpha;else rgb=lerp(rgb,color*sceneTint,saturate(alpha));
 }
 uint atmosphereLevel=visualLevel(0);
 // An overlay tile only selects particles to visit. Outside their actual
 // silhouettes, a sprite must match the protected-sprite fast path exactly.
 if(atmosphereLevel && !combatProtected) {
  // The room-wide haze veil was removed (it washed the whole arena milky);
  // only the sparse lit dust motes remain.
  float2 moteSpace=(float2(id.xy)-float2(float(tick)*.055,-float(tick)*.018))/float(11-atmosphereLevel);
  float2 cell=floor(moteSpace),local=frac(moteSpace)-float2(hash(cell+3.7),hash(cell+19.1))*.55-.225;
  float mote=smoothstep(.94,1,hash(cell+47.3))*(1-smoothstep(0,.11,length(local)));
  if(atmosphereLevel>1) {
   float2 c2=floor(moteSpace*.51+8.3),f2=frac(moteSpace*.51+8.3)-.5;
   mote=max(mote,smoothstep(.965,1,hash(c2+71.9))*(1-smoothstep(0,.13,length(f2))));
  }
  rgb+=roomTint(pixelMood)*mote*(.015+.01*atmosphereLevel);
 }
 uint gradeLevel=visualLevel(6);
 if(gradeLevel && !combatProtected) {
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
 if(dxrOn && giFogOn && !scorePanel){
  // Light scattered by thin room haze and by the live smoke field in front of
  // the scene; the same air slightly dims what lies behind it.
  float plume=(mask&65536)?smokeField.SampleLevel(smokeSampler,(float2(id.xy)+.5)/(ceil(float2(width,height)/4)*4),0).z:0;
  // Smoke thins out exponentially at its edges instead of a hard 3x clip.
  float smoke=1-exp(-plume*4.5);
  float density=giFogHaze+giFogSmoke*smoke;
  float3 scatter=giVolumetric(id.xy)*density*giFogGain;
  // Thin haze over dark painted floors reads as a milky veil, not as air: keep
  // the beams where they cross lit art and smoke, fade them over the darkest art.
  float lum=dot(rgb,float3(.2126,.7152,.0722));
  scatter*=lerp(.4,1,smoothstep(0,1,saturate(lum*3+smoke)));
  // Beer-Lambert extinction of what lies behind the air, and an exponential
  // shoulder so dense smoke in a hot beam glows and rolls off without clipping.
  rgb=rgb*exp(-density*.13)+(1-exp(-scatter*1.6))*.625;
 }
 if(!combatProtected)applyCombatGlyphs(rgb,float2(id.xy)+.5);
 uint3 c=(uint3)(saturate(rgb)*255+.5);
 uint heat=blastHeat>.02?1+uint(saturate(blastHeat)*254):0;
 outputImage[id.xy]=(c.x<<16)|(c.y<<8)|c.z|(heat<<24);
}

RWStructuredBuffer<State> pool : register(u2);
RWStructuredBuffer<uint> bins : register(u3);
RWStructuredBuffer<float4> selectedLights : register(u4);
RWStructuredBuffer<uint> cursors : register(u5);
uint rng(inout uint v){v^=v<<13;v^=v>>17;v^=v<<5;return v;}
float random(inout uint v){return (rng(v)&65535)/65535.;}
RWTexture2D<uint> brassFloor : register(u6);

// Resolve at ground coordinates. Sprite height only affects drawing and floor bounces.
void collideArena(inout State p,float2 old){
 float4 b=bounds;bool live=b.z>b.x && b.w>b.y;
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
bool stepBrass(inout State p,float step){
 p.misc.w+=step*p.misc.z;
 p.misc.yz=float2(cos(p.misc.w),sin(p.misc.w));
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
 float2 axis=p.misc.yz,across=float2(-axis.y,axis.x);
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
 uint w,h;brassFloor.GetDimensions(w,h);
 for(int y=-3;y<=3;y++)for(int x=-3;x<=3;x++){
  int2 cell=base+int2(x,y);
  if(any(cell<0)||any(cell>=int2(w,h)))continue;
  float2 delta=float2(cell-floorOrigin)+.5-p.pos.xy;
  float coverage=casingCoverage(delta,p.misc.yz,family);
  uint opacity=uint(round(coverage*255));
  uint shade=uint(round(saturate(casingShade(delta,p.misc.yz,family,p.color.y)/1.6)*255));
  // A faint contact shadow just below the case grounds it on the floor.
  float contact=casingCoverage(delta-float2(.35,.8),p.misc.yz,family)*.38;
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
 if(!tissueHit && (side || travel.y<0)){
  float2 spot=side?float2(hit.x+sign(travel.x)*min(1.+rise*.4,15.),hit.y-rise*.3)
                  :float2(hit.x,floorRect.y-rise);
  float lean=side?0:clamp(travel.x/max(1.,abs(travel.y)),-1.5,1.5);
  // Finer marks the higher the spray lands.
  float drop=clamp(p.color.w,.6,2.4)*lerp(1.,.55,saturate(rise/36.));
  for(int k=0;k<5;k++){
   // An elongated impact mark leaning along the drop's travel, plus satellite specks.
   float2 at=spot+(k?float2(random(seed)-.5,random(seed)-.5)*float2(4+drop*3,3):0);
   float r=k?.5+random(seed)*.6:drop*.9;
   for(int dy=-2;dy<=2;dy++)for(int dx=-2;dx<=2;dx++){
    float2 q=float2(dx-lean*dy*.5,dy*.8)/max(r,.5);
    float c=saturate(1.25-length(q));
    if(c>0)storeWall(int2(at)+int2(dx,dy),c*(k?.6:.85));
   }
  }
  // Heavier hits run: decreasing opacity down the wall reveals the run over time.
  int run=int(drop*3+random(seed)*6);
  float2 head=spot+float2(random(seed)-.5,0);
  for(int dy=1;dy<=run;dy++){
   float2 at=head+float2(sin(dy*.7+head.x)*.35,dy);
   if(!side && at.y>=floorRect.y-1)break;          // stops at the floor edge
   storeWall(int2(at),.82-.6*dy/max(run,1));
  }
 }
 // Meat does not stick to the wall: it drops at the wall's base.
 if(kind==13 || ((kind==18 || kind==19) && p.misc.y>.5) || kind==2 || kind==5){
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
 if(kind==13 || kind==18 || kind==19)return id%4u==3;
 return true;
}
void settlePlayerGore(State p){
 uint kind=(uint)p.misc.x;
 bool tissue=(kind==18 || kind==19)?p.misc.y>.5:kind==13;
 bool metal=(kind==13 && p.misc.y>.5) || (kind==19 && p.misc.y>1.5);
 float size=clamp(p.color.w,.6,3.2);
 uint w,h;bodyWrite.GetDimensions(w,h);
 bool oil=oilDrop(p.color.rgb);
 // A droplet striking at speed lands as an elongated splat pointing along its
 // travel, with a satellite drop flung ahead of it.
 float speed=length(p.vel.xy);
 // Spray leaves the wound as a cone, not a parallel sheet: jitter each splat's axis.
 float heading=(speed>.5?atan2(p.vel.y,p.vel.x):0)+(frac(p.misc.w*13.7+p.color.w*5.1)-.5)*1.3;
 float2 axis=float2(cos(heading),sin(heading));
 float stretch=1+saturate(speed/140.)*.85;
 float2 satellite=axis*size*(1.6+stretch);
 bool bone=tissue && !metal && boneShard(p.misc.z);
 for(int y=-4;y<=4;y++)for(int x=-4;x<=4;x++){
  int2 cell=int2(floor(p.pos.xy))+int2(x,y);
  if(!floorPixel(cell)||any(cell+floorOrigin<0)||any(cell+floorOrigin>=int2(w,h)))continue;
  float2 delta=float2(cell)+.5-p.pos.xy;
  if(tissue || kind==2 || kind==5){
   float face=tissueFace(delta,p.misc.w,size,p.misc.z);
   if(face<0){
    // Torn meat sits in its own small pool.
    if(tissue && !metal && !bone)storeStain(cell,0,saturate(1.25-length(delta)/(size*1.75))*.85);
    continue;
   }
   float3 color=metal?chromeColor(face,p.misc.w*2.3):p.color.rgb;
   if(tissue && !metal)color=bone?boneColor(face):fleshColor(face);
   uint3 rgb=(uint3)round(saturate(color)*255);
   InterlockedMax(bodyWrite[cell+floorOrigin],((metal?170u:220u)<<24)|(rgb.r<<16)|(rgb.g<<8)|rgb.b);
  }else{
   float2 uv=float2(dot(delta,axis)/stretch,dot(delta,float2(-axis.y,axis.x)));
   float splat=saturate(1.35-length(uv*float2(.85,1.25))/size);
   if(!oil && size>.9)splat=max(splat,saturate(1.2-length(delta-satellite)/(size*.45))*.8);
   storeStain(cell,oil?1:0,splat);
  }
 }
}
[numthreads(64,1,1)] void integrate(uint id:SV_DispatchThreadID) {
 if(id>=1696)return;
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
   p.misc.w+=step*(4+8*p.misc.z);
   // Heavy meat and debris tumble, bounce and slide; steel rings off the floor.
   bool chunk=((kind==19 || kind==18) && p.misc.y>.5) || kind==13;
   bool steel=(kind==19 && p.misc.y>1.5) || (kind==13 && p.misc.y>.5);
   bool bleeds=chunk && !steel && !boneShard(p.misc.z);
   if(bleeds && (mask&2048) && p.pos.z>1){
    // Torn pieces shed a dotted blood trail beneath their flight.
    uint drip=asuint(p.misc.w*977.)^id*0x9e3779b9u^tick;
    if(random(drip)<.12)storeStain(int2(p.pos.xy+float2(random(drip)-.5,random(drip)-.5)*1.6),0,.42+.4*random(drip));
   }
   if(p.pos.z<=0){
    if(chunk){
     p.pos.z=0;
     p.vel.z=p.vel.z< -24 ? -p.vel.z*(steel?.37:.16) : 0;
     p.vel.xy*=exp(-step*(steel?4.7:7.5));
     if((mask&2048) && bleeds){
      // Smear the width of the piece along its slide.
      float2 across=normalize(float2(-p.vel.y,p.vel.x)+.0001);
      storeStain(int2(p.pos.xy),0,.8);
      if(p.color.w>2)storeStain(int2(p.pos.xy+across),0,.6);
     }
     if(dot(p.vel.xy,p.vel.xy)>20 || p.vel.z>1){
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
  p.pos.xy+=cameraShift;
  pool[id]=p;return;
 }
 if(p.pos.w<=0||dt==0)return;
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
    storeStain(int2(end)+int2(0,1),13,.47);
   }
  }
  pool[id]=p;return;
 }
 if(kind==6||kind==7||kind==10||kind==15||(kind==4 && p.misc.w<-.5)){pool[id]=p;return;} // ground fires stay put
 float2 before=p.pos.xy;
 p.pos.xyz+=p.vel.xyz*dt;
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
  if(hotSpark && p.color.x>1.5 && p.color.x<2.5){
   // Ember: buoyant in the blast's hot air, heavy drag, lazy side-to-side flutter.
   p.vel.xy*=exp(-dt*1.4);p.vel.z=p.vel.z*exp(-dt*1.1)-14*dt;
   p.vel.x+=sin(p.pos.w*11+p.misc.z*37)*dt*22;
   if(p.pos.z<0){p.pos.z=0;p.vel.xyz=0;}
   collideArena(p,before);pool[id]=p;return;
  }
  if(hotSpark)p.vel.xy*=exp(-dt*(p.color.x>2.5?.6:1.6)); // air drag; heavy burning fragments carry further
  p.vel.z-=180*dt;if(p.pos.z<0){p.pos.z=0;p.vel.z=-p.vel.z*(hotSpark?.45:.28);p.vel.xy*=hotSpark?.7:.6;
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
// Splat drops per stain (main pool plus satellites) and the main pool scale.
// Five drops (1.0.x had twelve) and a three-quarter-size main pool.
static const uint SplatDrops=5;
static const float SplatPool=.75;
// One splat stamped by a 64-thread group: every lane derives the same drop
// shapes from the stain seed and stripes over the cells of each drop.
void stampSplat(float2 pos,float4 b,uint seed,uint lane){
 uint type=uint(b.z);float2 axis=b.xy/max(.01,length(b.xy));
 if(length(axis)<.1){float a=random(seed)*6.283;axis=float2(cos(a),sin(a));}
 float2 perp=float2(-axis.y,axis.x);
 for(uint drop=0;drop<SplatDrops;drop++){
  uint ds=mixSeed(seed^(drop*0x9e3779b9u));
  float scatter=random(ds),along=drop?scatter*scatter*b.w*3.4:0;
  float2 center=pos+axis*along+perp*(random(ds)-.5)*(.6+along*.70);
  float radius=drop?1+random(ds)*1.9:b.w*.73*SplatPool;
  int reach=min(8,int(ceil(radius*1.2))),side=2*reach+1;
  for(uint c=lane;c<uint(side*side);c+=64){
   int x=int(c%uint(side))-reach,y=int(c/uint(side))-reach;
   float2 uv=(float2(int2(center)+int2(x,y))+.5-center)/max(.5,radius);
   float edge=saturate((1.0-length(uv*float2(.85,1.14)))*3.5);
   uint cs=mixSeed(ds^(c*0x27d4eb2du));
   storeStain(int2(center)+int2(x,y),type,edge*(.68+.27*random(cs)));
  }
 }
}
// Particle-pool group of a pooled spawn kind (kind 6 lights and the kind 18
// burst slots are handled separately).
uint spawnGroup(uint kind){return kind==9?4:kind==6?2:kind==5?1:0;}
bool pooledSpawn(uint kind,float4 a,float4 b){
 if(!(mask&(1u<<kind)))return false;
 if(kind==15 && b.z>=5)return false;
 return kind!=6 && kind!=11 && kind!=18;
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
    // A few heavy pieces lead a fan of faster droplets or steel splinters.
    // A centred detonation uses the same distribution around the full circle.
    bool steel=b.z>.5,heavy=i%8==0,oil=steel && !heavy && i%3==1; // one heavy gib in eight, the rest blood spray / splinters
    float jitter=random(seed),angle=6.2831853*random(seed);
    if(dot(b.xy,b.xy)>.5 && i%8!=0)
     angle=atan2(b.y,b.x)+(jitter-.5)*(heavy?1.6:2.4);
    float2 dir=float2(cos(angle),sin(angle));
    float speed=(heavy?62:91)+(heavy?67:103)*random(seed);
    p.pos.xy=placeOnFloor(a.xy,0);p.pos.z=5+random(seed)*7;
    p.vel.xyz=float3(dir*speed*b.w,(27+random(seed)*64)*(.55+.45*b.w));
    p.misc.y=oil?0:steel?2:heavy?1:0;p.misc.z=random(seed);p.misc.w=angle;
    p.color.rgb=lerp(float3(.47,.016,.035),float3(.93,.11,.13),random(seed));
    if(oil)p.color.rgb=float3(.028,.026,.034); // engine oil flung with the steel
    p.color.w=heavy?2.8+random(seed)*2.1:1.+random(seed)*1.35;
   }else if(kind==13){
    float angle=random(seed)*6.283;float speed=16+random(seed)*31;
    p.vel=float4(float2(cos(angle),sin(angle))*speed+b.xy*2,30+random(seed)*37,0);
    p.misc.z=random(seed);p.misc.y=b.z;p.misc.w=angle;p.pos.w=4.8+random(seed)*2;p.color.w=1.8+random(seed)*2.1;
   }else if(kind==15){
    p.pos.z=0;p.misc.yz=b.xy/max(.01,length(b.xy));p.misc.w=b.z;p.color.w=b.z==2?26:13;p.pos.w=b.z==2?.31:.095;
   }else if(kind==10){
    // b.w carries the player weapon family + 1 (0 = hostile); scale follows its signature.
    uint fam=uint(clamp(b.w,0.,6.));
    p.pos.xy=floor(a.xy)+.5;p.pos.z=0;p.pos.w=b.z==1?.001:.042;
    p.color.w=(5.5+random(seed)*2.5)*muzzleScale[fam];p.color.y=fam?fam-1:0;
    p.misc.yz=dot(b.xy,b.xy)>.0001?normalize(b.xy):float2(1,0);p.misc.w=random(seed)*97.;
   }else if(kind==7){
    // b.x yield scale (0 = standard), b.y ring style.
    float yield=b.x>0?b.x:1;
    p.pos.z=0;p.pos.w=.32*sqrt(yield);p.color.w=4;p.misc.y=yield;p.misc.z=b.y;
   }else if(kind==4 && b.w>0){
    // Blast fireball: b=(style,energy,0,seed). color.w is its full drawn extent.
    float energy=max(b.y,.3);
    uint style=uint(b.x);
    p.pos.z=3;p.vel=float4(0,0,style==1?9:6,0);
    p.pos.w=(style==1?1.7:style==4?.95:style==2?1.1:style==3?1.:1.3)*(.85+.25*energy);
    p.color=float4(clamp(b.z,0.,4.),1,1,min(46.,(style==1?39:style==3?26:32)*energy*(.9+.2*random(seed)))); // host sprite-protection test allows 48
    p.misc.y=style;p.misc.z=b.w+random(seed);p.misc.w=energy;
   }else if(kind==4 && b.w<0){
    // Ground fire: b=(style,energy,variant,-seed). Fixed on the floor; misc.w=-1 marks it.
    float energy=max(b.y,.3);
    p.pos.z=0;p.vel=0;
    p.pos.w=(1.5+random(seed)*1.4)*(.8+.3*energy);
    p.color=float4(clamp(b.z,0.,4.),1,1,min(22.,(11+random(seed)*6)*(.8+.3*energy)));
    p.misc.y=uint(b.x);p.misc.z=-b.w+random(seed);p.misc.w=-1;
   }else if(kind==0 && b.w>0){
    // Blast spark: fast incandescent fragment thrown up and out.
    float angle=random(seed)*6.2831853,energy=max(b.y,.3);
    // One spark in five is a fast streaker that outruns the rest.
    float speed=(55+random(seed)*150)*energy*(b.x==2 || b.x==4?1.3:1)*(i%5==0?1.5:1);
    p.vel=float4(cos(angle)*speed,sin(angle)*speed*.8,20+random(seed)*85*energy,0);
    p.pos.z=3+random(seed)*4;p.pos.w=.35+random(seed)*.7;
    p.color=float4(1,1,1,7);p.misc.y=1+b.x;p.misc.z=.6+.4*random(seed);
    if(b.z>1.5){
     // Burning fragment (b.z=2): a heavier chunk on a high arc trailing flame.
     float toss=(50+random(seed)*70)*energy;
     p.vel=float4(cos(angle)*toss,sin(angle)*toss*.8,55+random(seed)*60,0);
     p.pos.w=.7+random(seed)*.6;p.color=float4(3,1,1,11);p.misc.z=.8+.2*random(seed);
    }else if(b.z>.5){
     // Fire ember (b.z=1): slow glowing fleck lofted by the blast heat, drifting
     // and twinkling as it cools. color.x=2 marks it for update and draw.
     float lift=(12+random(seed)*45)*energy;
     p.vel=float4(cos(angle)*lift,sin(angle)*lift*.8,30+random(seed)*55,0);
     p.pos.z=4+random(seed)*6;p.pos.w=1.1+random(seed)*1.6;
     p.color.x=2;p.misc.z=.75+.25*random(seed);
    }
   }else{
    float angle=random(seed)*6.2831853,speed=12+random(seed)*48;
    p.vel=float4(cos(angle)*speed+b.x*12,sin(angle)*speed+b.y*12,25+random(seed)*60,0);
    if(kind==0){p.pos.z=0;p.pos.w=.12+random(seed)*.18;p.color=float4(1,.843,.541,.28);}
    if(kind==1){
     // Mostly fine spray, with a share of heavy drops that land as real splats.
     bool heavy=random(seed)<.3;
     p.pos.w=4+random(seed)*3;
     p.color=float4(lerp(float3(.50,.012,.03),float3(.86,.07,.09),random(seed)),
                    heavy?1.05+random(seed)*1.05:.42+random(seed)*.4);
    }
    if(kind==2){p.pos.w=3+random(seed)*3;p.color=float4(lerp(float3(.64,.055,.125),float3(.88,.278,.318),step(.5,random(seed))),.3+random(seed)*.45);}
    if(kind==3){p.pos.w=2.8+random(seed)*1.8;p.color=float4(.467,.443,.42,3+random(seed)*2);p.vel.xy*=.28;p.vel.z=7;}
    if(kind==4){p.pos.w=1.3+random(seed)*1.3;p.color=float4(1,.46,.125,1.3+random(seed)*1.4);p.vel.xy*=.12;p.vel.z=14;}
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
     p.misc.yz=float2(cos(axisAngle),sin(axisAngle));p.misc.w=axisAngle;
     p.misc.z=(16+random(seed)*16)*(random(seed)<.5?-1:1);
     p.color.y=random(seed)*6.283;p.color.z=(random(seed)-.5)*70;}
    if(kind==5){p.pos.w=4+random(seed)*3;p.color=float4(lerp(float3(.557,.063,.125),float3(.827,.208,.259),step(.5,random(seed))),.28+random(seed)*.42);}
    if(kind==1 && b.z>.5)p.color.rgb=float3(.028,.026,.034); // oil/grease spray from machines (flag 1)
    if((kind==2 || kind==5) && b.z!=0)p.color.rgb=lerp(float3(.18,.19,.21),float3(.48,.45,.40),random(seed));
   }
   // A shot near the back wall starts above the walkable floor in screen space.
   // Keep its apparent height while ensuring solid debris lands on the floor.
   if((kind<=5 || kind==9) && bounds.z>bounds.x){
    uint open=(uint)gates.z;
    if(!(p.pos.y>=111 && p.pos.y<169 && (open&1)))p.pos.x=max(bounds.x,p.pos.x);
    if(!(p.pos.y>=111 && p.pos.y<169 && (open&2)))p.pos.x=min(bounds.z,p.pos.x);
    if(!((open&4) && p.pos.x>=gates.x && p.pos.x<gates.y)){
     float lift=max(0,bounds.y-p.pos.y);p.pos.y+=lift;p.pos.z+=lift;
    }
    // Sparks start at the visible contact. Torso movement stops short of the front lip.
    if(kind!=0)p.pos.y=min(p.pos.y,bounds.w);
   }
   p.vel.w=p.pos.w;pool[slot]=p;
}
// Serial part of the spawn pass: resets, the lane state of bloody tracks, the
// explosion-light refresh (kind 6) and the pool cursors. The particles and
// stains themselves are written in parallel by emitSpawns.
[numthreads(1,1,1)] void spawn(uint id:SV_DispatchThreadID) {
 if(clearBrass)cursors[4]=0;
 if(clearBrass || resetPool || !(mask&2048)){for(uint lane=5;lane<=8;lane++)cursors[lane]=0;}
 if(resetPool){cursors[0]=0;cursors[1]=0;cursors[2]=0;cursors[3]=0x51a7b10d;}
 uint seed=cursors[3];if(!seed)seed=0x51a7b10d;
 uint totals[5]={0,0,0,0,0};
 for(uint e=0;e<spawnCount;e++) {
  float4 a=spawnData[e*2],b=spawnData[e*2+1];uint kind=(uint)a.z;if(!(mask&(1<<kind)))continue;
  if(kind==11 && uint(b.z)==2){stampTrack(a.xy,b);continue;}
  if(pooledSpawn(kind,a,b)){totals[spawnGroup(kind)]+=(uint)a.w;continue;}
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
 cursors[0]+=totals[0];cursors[1]+=totals[1];cursors[4]+=totals[4];
 cursors[3]=mixSeed(rng(seed)^tick);
}
// Parallel part: group (e, 0) writes command e's particles, groups (e, 1..7)
// its blood stains (hit splats, billow scorch and the seven blast jets).
[numthreads(64,1,1)] void emitSpawns(uint3 g:SV_GroupID,uint lane:SV_GroupIndex){
 uint e=g.x;if(e>=spawnCount)return;
 float4 a=spawnData[e*2],b=spawnData[e*2+1];uint kind=(uint)a.z;if(!(mask&(1u<<kind)))return;
 uint cmdSeed=mixSeed(cursors[3]^(e*0x9e3779b9u));
 if(g.y){
  uint jet=g.y-1;
  if(kind==11 && uint(b.z)!=2 && jet==0)stampSplat(a.xy,b,cmdSeed,lane);
  else if(kind==15 && b.z==2 && jet==0)stampSplat(a.xy,float4(0,0,4,8),cmdSeed,lane);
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
    float2 dir=float2(cos(angle),sin(angle));
    float speed=18+random(seed)*(tissue?69:112);
    State piece=(State)0;
    piece.pos=float4(a.xy+dir*(random(seed)*4),max(5,b.x),1);
    piece.vel=float4(dir*speed,28+random(seed)*(tissue?88:108),1);
    piece.misc=float4(18,tissue?1:0,random(seed),angle);
    piece.color=float4(lerp(float3(.46,.007,.031),float3(1,.075,.095),random(seed)),
                       tissue?3.+random(seed)*4.:1.1+random(seed)*1.6);
    pool[1184+uint(b.y)*256+n]=piece;
  }
  return;
 }
 if(!pooledSpawn(kind,a,b))return;
 uint group=spawnGroup(kind);
 uint base=group==4?1056:group==1?960:0,capacity=group==4?128:group==1?64:960;
 uint before=0,total=0;
 for(uint k=0;k<spawnCount;k++){
  float4 ka=spawnData[k*2],kb=spawnData[k*2+1];uint kk=(uint)ka.z;
  if(!pooledSpawn(kk,ka,kb) || spawnGroup(kk)!=group)continue;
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
 bool brass=index>=1024;
 uint slot=brass?index+32:index;
 State p=pool[slot];
 if(p.pos.w>0){
  p.pos.xyz=drawnPosition(p);
  float2 centre=float2(p.pos.x,p.pos.y-p.pos.z);
  float radius=p.misc.x==1?p.color.w*2.6+1:(p.misc.x==4?p.color.w+1+visualLevel(4)*1.5:p.color.w+1);
  int2 lo=max(int2(0,0),int2(ceil((centre-radius)/16.))-1);
  int2 hi=min(int2(tileWidth,(height+15)/16)-1,int2(floor((centre+radius)/16.)));
  uint group=(brass?index-1024:index)/32;
  for(int y=lo.y;y<=hi.y;y++)for(int x=lo.x;x<=hi.x;x++){
   uint tileBase=(y*tileWidth+x)*55;
   uint base=tileBase+(brass?33:0);
   if(p.misc.x==20)InterlockedOr(bins[tileBase+54],1u);
   if(p.misc.x==10)InterlockedOr(bins[tileBase+54],2u);
   if(p.misc.x==4 && p.misc.w>0)InterlockedOr(bins[tileBase+54],4u);
   InterlockedOr(bins[base],1u<<group);
   InterlockedOr(bins[base+1+group],1u<<(slot%32));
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
 float2 p=(id.xy+.5)*4,extent=float2(w,h)*4;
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
 float4 f=smokeField.SampleLevel(smokeSampler,back/extent,0);
 float4 sides=(smokeField.SampleLevel(smokeSampler,(back+float2(4,0))/extent,0)+smokeField.SampleLevel(smokeSampler,(back-float2(4,0))/extent,0)
             +smokeField.SampleLevel(smokeSampler,(back+float2(0,4))/extent,0)+smokeField.SampleLevel(smokeSampler,(back-float2(0,4))/extent,0))*.25;
 if(any(back<0)||any(back>=extent)){f=0;sides=0;}
 f=lerp(f,sides,saturate(dt*5));f.xy*=exp(-dt*.7);f.zw*=exp(-dt*float2(.245,1.2));
 float phase=tick*.019;
 f.xy+=dt*(float2(sin(p.y*.081+phase)*12,cos(p.x*.074-phase)*9)*saturate(f.z*2)+float2(0,-30*f.w));
 if(vent.z){
  float2 jet=p-vent.xy-float2(6,0);
  float wgt=saturate(1-dot(jet*float2(.094,.14),jet*float2(.094,.14)));
  float pressure=.45+.55*saturate(sin(tick*.038)+.20);
  f.xy+=float2(105,-17)*wgt*dt*pressure;
  f.z+=2.7*wgt*dt*pressure;f.w+=1.1*wgt*dt;
 }
 for(uint j=0;j<flowCount;j++){
  float4 e=flowEvents[j*2],v=flowEvents[j*2+1];float2 delta=p-e.xy;
  if(v.x==17){
   float wake=saturate(1-dot(delta,delta)/155.);
   f.xy+=e.zw*7*wake*saturate(f.z*2); f.z*=1-.19*wake;
   continue;
  }
  // Encounter billows share the existing field and dispatch. Cool machinery
  // exhaust, slow toxic clouds, hot Cobra breath, and broad finale plumes.
  if(v.x==15 && v.y>=5){
   float strength=clamp(v.z,.25,1.8);
   float radius=(v.y==6?36:v.y==8?40:v.y==7?30:28)*sqrt(strength);
   float weight=saturate(1-dot(delta,delta)/(radius*radius));weight*=weight;
   float heat=v.y==7?1.1:v.y==6?.22:.65;
   f.xy+=(e.zw*35+delta/max(1,length(delta))*22+float2(0,-18))*weight;
   f.z+=weight*strength*(v.y==6?1.8:1.65);f.w+=weight*heat*strength;
   continue;
  }
  bool blast=v.x==15 && v.y==2;bool jet=v.x==15 && !blast && v.y!=4;
  if(blast)continue; // no expanding volumetric smoke cloud from explosions
  float2 axis=e.zw/max(.01,length(e.zw));float along=dot(delta,axis);
  if(jet)delta-=axis*clamp(along,0.,18.);
  float r=blast?32:jet?9:15;float weight=saturate(1-dot(delta,delta)/(r*r));weight*=weight;
  if(weight<=0)continue;
  if(jet){
   f.xy+=axis*weight*52;f.z*=1-.22*weight;
   f.z+=weight*1.25*saturate(1-abs(along-4)/16);f.w+=weight*.20;
  }else{
   f.xy+=delta/max(1,length(delta))*weight*(blast?93:13);
   f.z+=weight*(blast?2.1:.55);f.w+=weight*(blast?1.15:.32);
  }
 }
 if(smokeSolid(p+float2(sign(f.x)*4,0)))f.x*=-.32;
 if(smokeSolid(p+float2(0,sign(f.y)*4)))f.y*=-.32;
 smokeNext[id.xy]=clamp(f,float4(-135,-135,0,0),float4(135,135,2.3,2));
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
   float4 body=dxrLight.Load(int3(p+uint2(1024,0),0));
   uint tag=uint(round(body.a*255));
   uint ink=arcade.Load(int3(int2(p)-int2(sourceMode==2?68:0,0),0));
   float luminance=dot(c,float3(.3,.59,.11));
   if(giEmitterAt(p)){
    // A shot or blast: its visible pixels are the light source.
    float density=smoothstep(.35,.8,luminance)*.9;
    emit=float4(c*c*giEmit*6*density,density);
   }else if(giProjectileAt(p)){
    // Shots are not light sources; leave them transparent to bounce light.
   }else if(tag && (tag&127)==1+((ink&4032)>>6)){
    // A lit actor blocks light and re-radiates its own lit colour.
    bounce=c*body.rgb*giSpriteBounce;
    emit.a=giOcclude;
   }
   // Unmatched sprite pixels are not lamps (user, 2026-11-28): only identified
   // blasts emit, so unclassified rockets, shots and flashes never light the arena.
  }else{
   luma=float2(dot(c,float3(.3,.59,.11)),1);
   float3 direct=dxrLight.Load(int3(p,0)).rgb;
   bounce=c*direct*giBounceScale;
   // Saturated, near-white art (neon strips, lamps, toxic pools) glows on its own.
   float sat=(maxc-minc)/max(maxc,1e-3);
   float density=smoothstep(.8,.98,maxc)*smoothstep(.45,.85,sat)*.25;
   emit=float4(c*c*giEmit*.6*density,density);
  }
 }
 giEmitWrite[p]=emit;
 giBounceWrite[p]=float4(bounce,1);
 giLumaWrite[p]=luma;
}
RWTexture2D<float4> giCascadeWrite : register(u0);
float2 giCameraPhase(uint level){
 return float2(uint2(giCamera)&((1u<<level)-1));
}
[numthreads(8,8,1)] void giCascade(uint3 id:SV_DispatchThreadID){
 uint level=giLevel;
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
 float h2=giFalloff*giFalloff,norm=2./(3.14159265*giFalloff);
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
  rad+=T*bo*(stepLen*norm*h2/(h2+t*t));
  float a=1-exp(-em.a*stepLen);
  // Emitters hang giEmitHeight above the floor: the flatland gather (source
  // angle ~ size/t) times 2.83*h^2*max(t,.7h)/(h^2+t^2)^1.5 gives a raised point
  // source's floor irradiance, a bright pool that falls off like a real lamp.
  float he=giEmitHeight;
  float lift=2.83*he*he*max(t,.7*he)/pow(he*he+t*t,1.5);
  rad+=T*(em.a>1e-5?em.rgb/em.a:0)*a*lift;
  T*=1-a;
  if(T<.01){T=0;break;}
 }
 if(level+1<giLevels && T>0){
  uint up=level+1;
  uint2 pu=giProbes(up);
  uint sideU=2u<<up;
  float2 g=(origin+giCameraPhase(up))/(spacing*2)-.5;
  int2 b=int2(floor(g));float2 f=g-float2(b);
  float3 acc=0;
  [unroll]for(uint k=0;k<4;++k){
   uint dc=d*4+k;uint2 dd=uint2(dc%sideU,dc/sideU);
   [unroll]for(uint j=0;j<4;++j){
    int2 o=int2(j&1,j>>1);
    int2 q=clamp(b+o,int2(0,0),int2(pu)-1);
    float w=(o.x?f.x:1-f.x)*(o.y?f.y:1-f.y);
    acc+=giCascadeRead.Load(int3(int2(dd*pu)+q,0)).rgb*w;
   }
  }
  rad+=T*acc*.25;
 }
 giCascadeWrite[id.xy]=float4(rad,T);
}


// ---- Uncapped smooth motion: moving sprites near each output pixel.
// motionTags holds 1 + the object slot of the world sprite shown at each output
// pixel (0 = background art); motionVectors[tag] is that object's step from
// its previous picture {dx, dy, frames, age} (Machine::presentation_motion).
// The display pass re-places each
// sprite at its sub-frame position, so it needs the moving sprites that can
// reach a pixel: its own tag first, then the nearest moving ones (8 at most,
// within the 16-pixel step the machine allows).
Texture2D<uint> motionTags : register(t22);
Texture2D<uint4> motionRows : register(t23);
StructuredBuffer<float4> motionVectors : register(t24);
RWTexture2D<uint4> motionCandidates : register(u0);
static const int MotionReach=16;
void addMotionCandidate(inout uint c[8],uint t,bool own){
 if(t==0 || (!own && all(motionVectors[t].xy==0)))return;
 [unroll]for(int i=0;i<8;i++){if(c[i]==t)return;if(c[i]==0){c[i]=t;return;}}
}
void addDirectionalCandidate(inout uint c[8],uint t,float axisVel,float dist,float dir){
 // Only a sprite whose velocity reaches this pixel along this axis during lag in [0,1]
 // can ever cover it: dir = +1 for +d (needs vel > d - 1), dir = -1 for -d (needs vel < 1 - d).
 if(t==0 || axisVel*dir<=dist-1.)return;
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
  addDirectionalCandidate(c,a,motionVectors[a].y,dist,dir);
  uint b=k[i]>>16;if(b==0 || c[7]!=0)return;
  addDirectionalCandidate(c,b,motionVectors[b].y,dist,dir);
 }
}
uint4 packCandidates(uint c[8]){return uint4(c[0]|(c[1]<<16),c[2]|(c[3]<<16),c[4]|(c[5]<<16),c[6]|(c[7]<<16));}
[numthreads(8,8,1)] void dilateTagsH(uint3 id:SV_DispatchThreadID){
 if(id.x>=width || id.y>=height)return;
 uint c[8]={0,0,0,0,0,0,0,0};
 addMotionCandidate(c,motionTags[id.xy],true);
 for(int d=1;d<=MotionReach && c[7]==0;d++){
  int l=int(id.x)-d,r=int(id.x)+d;
  if(l>=0){uint tl=motionTags[uint2(l,id.y)];if(tl!=0)addDirectionalCandidate(c,tl,motionVectors[tl].x,float(d),-1.);}
  if(r<int(width)){uint tr=motionTags[uint2(r,id.y)];if(tr!=0)addDirectionalCandidate(c,tr,motionVectors[tr].x,float(d),1.);}
 }
 motionCandidates[id.xy]=packCandidates(c);
}
[numthreads(8,8,1)] void dilateTagsV(uint3 id:SV_DispatchThreadID){
 if(id.x>=width || id.y>=height)return;
 uint c[8]={0,0,0,0,0,0,0,0};
 addMotionCandidate(c,motionTags[id.xy],true);
 addPackedCandidates(c,motionRows[id.xy]);
 for(int d=1;d<=MotionReach && c[7]==0;d++){
  int u=int(id.y)-d,v=int(id.y)+d;
  if(u>=0)addPackedDirectionalV(c,motionRows[uint2(id.x,u)],float(d),-1.);
  if(v<int(height))addPackedDirectionalV(c,motionRows[uint2(id.x,v)],float(d),1.);
 }
 motionCandidates[id.xy]=packCandidates(c);
}
