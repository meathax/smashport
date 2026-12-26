// Full-resolution effects of the enhanced picture (fx_layers.hpp): filmed blasts and fire, lit pieces of meat and steel,
// blood in flight, sparks, flashes and the room's stain film. Everything reads the particle pool that the native passes
// simulate (resident_effects.hlsl); nothing here moves a particle. Colours are linear and premultiplied: colour adds,
// alpha covers. Lengths are page pixels; heights and radii are measured down the page and widened by fxAspect across it.
#include "resident_effects.hlsl"
#include "fx_common.hlsli"
Texture2DArray<float2> filmFire:register(t40);Texture2DArray<float4> filmSides:register(t41);Texture2DArray<float2> filmMotion:register(t42);
Texture2D<float2> bloodEdge:register(t43);Texture2D<float2> bloodShape:register(t44);
Texture2D<float4> gibColour:register(t45);Texture2D<float2> gibNormal:register(t46);
Texture2DArray<float2> groundFilm:register(t47);Texture2DArray<float2> groundMove:register(t48);
StructuredBuffer<FxDecal> decalList:register(t49);
Texture2D<float2> freshFilm:register(t50);
SamplerState cardSampler:register(s1);
static const float2 corner[6]={float2(-1,-1),float2(1,-1),float2(-1,1),float2(-1,1),float2(1,-1),float2(1,1)};
static const float3 KeyLight=float3(-.46,-.58,.673);   // from the upper left, like the cast shadows

struct Card {
 float4 p:SV_Position;
 float2 q:TEXCOORD0;                      // place on the card, -1..1, y down
 nointerpolation uint type:TEXCOORD1;
 nointerpolation float4 a:TEXCOORD2;
 nointerpolation float4 b:TEXCOORD3;
 nointerpolation float4 c:TEXCOORD4;
 nointerpolation float3 light:TEXCOORD5;  // room light where it is
 nointerpolation float3 glow:TEXCOORD6;   // light of nearby blasts and fires
 nointerpolation float2 from:TEXCOORD7;   // the way to them
 nointerpolation float2 foot:TEXCOORD8;   // the floor below it
};
static const uint CardGib=1,CardDrop=2,CardSheet=3,CardMist=4,CardSpark=5,CardMuzzle=6,CardHit=7,CardStar=8,CardPuff=9,
                  CardBlast=10,CardGround=11,CardCase=12,CardShade=13,CardLick=14,CardDust=15;

uint blastHue(uint style){return style==6?1:(style==2 || style==7)?2:0;}
float4 onPage(float2 xy){return float4(xy.x/float(width)*2-1,1-xy.y/float(height)*2,0,1);}

// Alpha of a sheet mark from its coded edge distance; texels: how many sheet pixels one drawn pixel covers.
float edgeAlpha(float coded,float texels){return saturate((coded-.5)*2*SplatEdgePixels/clamp(texels,1,2*SplatEdgePixels)+.5);}

// ---- walls ------------------------------------------------------------------------------------------------------------
// The side walls lean outward on the page as they rise and end in a ledge; the front wall shows only its ledge.
static const float WallHigh=38,WallLean=.47,Open=1e4;
bool sideDoor(float2 foot,bool right){
 float row=foot.y-floorRect.y;
 return (uint(gates.z)&(right?2u:1u))!=0 && row>58 && row<130;
}
// What holds back gas that stands on foot and is seen on row y: left and right columns, last row. deep: how far the
// cloud bulges towards the viewer, where it leans on the wall higher up and hides more of it.
float3 gasLimits(float2 foot,float y,float deep){
 if(floorRect.z<=0)return float3(-Open,Open,Open);
 float up=max(foot.y+deep-y,0),ledge=max(foot.y-y-WallHigh,0);
 float face=WallLean*min(up,WallHigh)+ledge*2.2;
 // No cloud meets a wall in a straight line.
 if(deep>0)face+=(noise(float2(y*.17,foot.y))*.65+noise(float2(y*.46,foot.x))*.35-.55)*7*smoothstep(0,9,up);
 float3 l=float3(floorRect.x-face,floorRect.x+floorRect.z+face,floorRect.y+floorRect.w+(deep>0?5:0));
 // Something that burns on or behind a wall is not held by it.
 if(foot.x<floorRect.x-6)l.x=-Open;
 if(foot.x>floorRect.x+floorRect.z+6)l.y=Open;
 if(foot.y>l.z)l.z=Open;
 return l;
}
// 1 where gas standing on foot can be, 0 behind a wall. met: walls this gas has already met (1 side, 2 front).
float gasClip(float2 xy,float2 foot,float deep,uint met){
 float3 l=gasLimits(foot,xy.y,deep);
 if(met&1u)l.xy=float2(-Open,Open);
 if(met&2u)l.z=Open;
 float row=xy.y-floorRect.y;
 bool passage=row>62 && row<124;                                   // through an open side door, between its jambs
 float left=passage && sideDoor(foot,false)?Open:xy.x-l.x,right=passage && sideDoor(foot,true)?Open:l.y-xy.x;
 return saturate(min(left,right)*(deep>0?.55:1.3)+.5)*saturate((l.z-xy.y)*(deep>0?.4:1.3)+.5);
}
// Which film a blast is seen on. Beside a wall it is one of a blast that went off beside a wall (film_wall_blasts.py), set
// so that the filmed wall lies on the drawn one.
struct BlastPlace { uint film;bool mirror;uint met;float2 ground; };
static const float FilmDepth=.5736;                                // sine of the film camera's pitch: a radius of floor, down the page
BlastPlace blastPlace(float2 foot,float R,uint variant){
 BlastPlace p;p.film=variant%3u;p.mirror=variant>=3u;p.met=0;p.ground=foot+float2(0,.22*R);
 if(floorRect.z<=0)return p;
 float unit=R*fxAspect,row=foot.y+.14*R,last=floorRect.y+floorRect.w-2;
 float left=(foot.x-floorRect.x)/unit,right=(floorRect.x+floorRect.z-foot.x)/unit;
 float rear=(row-floorRect.y)/(R*FilmDepth),front=(last-row)/(R*FilmDepth);
 if(min(left,right)<-.3 || rear<-.2 || front<-.5)return p;           // on a wall or in a doorway, not in front of it
 bool east=right<left;
 float side=sideDoor(foot,east)?Open:min(left,right);
 if((uint(gates.z)&4u) && foot.x>=gates.x && foot.x<gates.y)rear=Open;
 uint film=p.film;
 if(side<.66 && rear<.95)film=FilmCornerRear;
 else if(side<.70 && front<.90)film=FilmCornerFront;
 else if(front<1.0 && front<side)film=FilmFront;
 else if(side<1.22 && side<rear*.95)film=side<.385?FilmSideA:side<.75?FilmSideB:FilmSideC;
 else if(rear<1.28)film=rear<.675?FilmRearA:FilmRearB;
 else return p;
 float3 wall=filmWalls[film-3u];
 p.film=film;p.ground=float2(foot.x,row);
 if(wall.x>0){p.mirror=east;p.met|=1u;p.ground.x=east?floorRect.x+floorRect.z-wall.x*unit:floorRect.x+wall.x*unit;}
 if(wall.y>0)p.ground.y=floorRect.y+wall.y*R*FilmDepth;
 if(wall.z>0){p.met|=2u;p.ground.y=last-wall.z*R*FilmDepth;}
 return p;
}

// ---- which card a particle is, and where -------------------------------------------------------------------------------
Card fxVS(uint vid:SV_VertexID,uint iid:SV_InstanceID){
 Card o=(Card)0;o.p=float4(2,2,2,1);
 uint slot=fxFirst+iid;
 State s=states[slot];
 if(s.pos.w<=0)return o;
 uint kind=uint(s.misc.x);
 float2 q=corner[vid];o.q=q;
 float3 at=s.pos.xyz;
 bool still=kind==7 || kind==15 || kind==20 || kind==6 || kind==17 || (kind==10 && s.color.z<.5) || (kind==4 && s.misc.w<-.5);
 if(!still && at.z>=0){at-=s.vel.xyz*fxLag;at.z=max(at.z,0);}
 float left=saturate((s.pos.w+(at.z>=0?fxLag:0))/max(s.vel.w,1e-3)),age=1-left;   // for kinds with a clock
 float2 screen=float2(at.x,at.y-at.z);
 float2 flight=float2(s.vel.x/fxAspect,s.vel.y-s.vel.z);           // as drawn
 float speed=length(flight);
 float2 along=speed>1?flight/speed:float2(1,0);
 uint id=fxHash(slot*7919u+asuint(s.vel.w)+asuint(s.misc.z));      // fixed for the particle's life
 o.foot=at.xy;
 float2 axis=float2(1,0),size=0,centre=screen;
 bool high=at.z>7;
 uint want=1;                                                       // 0 shade, 1 under the figures, 2 over them
 bool tissue=((kind==18 || kind==19) && s.misc.y>.5) || kind==13;
 bool metal=(kind==19 && s.misc.y>1.5) || (kind==13 && s.misc.y>.5);
 if(fxPass==0){
  // Soft shade under everything that flies.
  if(!(tissue || kind==9 || ((kind==1 || kind==18 || kind==19) && s.color.w>1.3)) || at.z<.4)return o;
  float r=(kind==9?1.3:tissue?s.color.w*1.05:s.color.w*.5)+at.z*.035;
  centre=at.xy+ShadowSlope*at.z;size=float2(r,r*.62);
  o.type=CardShade;o.a.x=(kind==9?.42:.50)*exp(-at.z*.030)*(tissue?1:.6);
  if(!floorPixel(at.xy))return o;
 }else if(tissue || (kind==19 && s.misc.y>.5)){
  FxPiece piece=fxPiece(s,at.z>=0?fxLag:0);
  o.type=CardGib;axis=float2(cos(piece.angle),sin(piece.angle));size=piece.span.xx;
  o.a=float4(float(piece.cell%GibColumns),float(piece.cell/GibColumns),metal?1:0,at.z<-.005?saturate(s.pos.w/.14):1);
  o.b.xy=axis;want=high?2:1;
 }else if(kind==1 || kind==2 || kind==5 || kind==18 || kind==19){
  bool oil=oilDrop(s.color.rgb);
  // Seconds since it left the wound, read off its spin (the clock of these kinds only starts on the floor).
  float turnRate=4+8*s.misc.z;
  float lived=kind>=18?frac((s.misc.w-atan2(s.vel.y,s.vel.x))/6.2831853+8)*6.2831853/turnRate:mask&2048?s.misc.w/turnRate:s.vel.w-s.pos.w;
  lived=max(0,lived-fxLag);
  float r=kind==2 || kind==5?.34+s.color.w*.5:.20+s.color.w*.34;
  float roll=fxRand(id);
  want=at.z>4?2:1;
  bool timed=kind<18 || s.misc.z<.35;                               // its spin tells the age only while it turns slowly
  if(kind>=18)roll=frac(roll*.36+(s.misc.z<.35?0:.4));                // so the slow third carries the sheets of all
  if(!oil && timed && at.z>.5 && roll<.085 && lived<.24){
   // Torn sheets and strings of blood, thrown out of the wound and pulled apart in the air.
   uint cell=roll<.05?SplatGush+(id>>8)%SplatGushCount:SplatSpatter+(id>>8)%SplatSpatterCount;
   float reach=(4.5+speed*.052)*(.55+1.1*pow(saturate(lived/.24),.6))*(.8+.35*s.color.w)*(.55+.95*fxRand(id^91u));
   float skew=(fxRand(id^53u)-.5)*1.3;along=float2(along.x*cos(skew)-along.y*sin(skew),along.x*sin(skew)+along.y*cos(skew));
   o.type=CardSheet;axis=along;size=float2(reach,reach*lerp(.45,.95,fxRand(id^37u)));
   centre+=float2(along.x,along.y)*reach*.35;
   o.a=float4(splatRect[cell]);o.b=float4(lived/.24,fxRand(id^77u),along);want=2;
  }else if(!oil && timed && at.z>.5 && roll>.085 && roll<.145 && lived<.26){
   o.type=CardMist;float grow=pow(saturate(lived/.26),.55);
   size=(2.6+7.5*grow).xx;axis=float2(1,0);o.a=float4(lived/.26,fxRand(id^31u)*40,0,0);want=2;
  }else{
   // Most of the spray is round drops; some is pulled into short tails and a few hang on as long, beaded strings.
   float strand=fxRand(id^19u);
   float reach=clamp(speed*.0125,0,5.5)*(kind==2 || kind==5?.4:strand<.46?.10:strand<.86?.44:1.25);
   if(strand<.12)r*=1.45;
   if(at.z<.05 && speed<2)r*=1.05;
   float stringy=saturate((reach/(r*1.25)-1.6)*.6);
   o.type=CardDrop;axis=along;size=float2(reach+r*1.25,r*1.25*(1+.8*stringy));
   centre-=along*reach*.55*float2(fxAspect,1);
   o.a=float4(reach/(r*1.25)+1,oil?1:0,kind==2 || kind==5?1:0,fxRand(id^5u));o.b.x=stringy;
  }
 }else if(kind==9){
  if(!(mask&512))return o;
  uint family=uint(s.color.x)&7u;
  float2 shape=caseShape[family]*.98;
  float angle=s.misc.w-s.misc.z*fxLag;
  // Seen end over end it shortens: the turn about the third axis is read off its roll.
  float lean=at.z>.05?.42+.58*abs(cos(s.color.y*.37+fxRand(id)*6.2831853)):1;
  axis=float2(cos(angle),sin(angle));size=float2((shape.x+shape.y)*lean,shape.y);
  o.type=CardCase;o.a=float4(float(family),s.color.y,size.x/size.y,1);o.b.xy=axis;want=high?2:1;
 }else if(kind==4 && s.misc.w>0){
  uint style=uint(s.misc.y);
  float R=s.color.w*.56,t=.008+age*(style==1?1.12:.98);
  BlastPlace place=blastPlace(at.xy,R,uint(s.color.x));
  uint k=0;[loop]while(k<34 && blastTime[k+1]<=t)k++;
  float4 A=blastFrame[place.film*36+k],B=blastFrame[place.film*36+k+1];
  float f=saturate((t-blastTime[k])/max(blastTime[k+1]-blastTime[k],1e-4));
  float4 reach=float4(min(A.xy-A.z,B.xy-B.z),max(A.xy+A.z,B.xy+B.z));
  float2 mid=(reach.xy+reach.zw)*.5,wide=(reach.zw-reach.xy)*.5;
  if(place.mirror)mid.x=-mid.x;
  size=wide*R;
  centre=place.ground+float2(mid.x*fxAspect,-mid.y)*R;
  o.type=CardBlast;o.a=float4(A.xyz,A.w);o.b=float4(B.xyz,f);
  o.c=float4(mid,wide);
  o.from=float2(float(style)+(place.mirror?16:0),R);
  o.foot=place.ground;
  want=2;
  o.light=float3(age,float(k),float(place.film));o.glow=float3(s.misc.z,float(place.met),0);
 }else if(kind==4 && s.misc.w<-.5){
  float unit=s.color.w*.66,grow=smoothstep(0,.12,age),die=smoothstep(0,.22,left);
  unit*=lerp(.35,1,grow)*lerp(.55,1,die);
  size=GroundFilm.yy*unit;centre=float2(at.x,at.y-(GroundFilm.x-.10)*unit);
  float phase=frac(s.misc.z*.618)*32+fxTime/GroundFilm.z;
  o.type=CardGround;o.a=float4(phase,float(uint(s.misc.z*7)&1u),float(blastHue(uint(s.misc.y))),lerp(.4,1,die)*grow);
  o.b=float4(unit,frac(s.misc.z*3.7),0,0);want=1;
 }else if(kind==4){
  o.type=CardLick;size=float2(1.0,1.6)*s.color.w*1.3;centre.y-=size.y*.5;axis=float2(1,0);
  o.a=float4(saturate(left*1.5),slot*1.37,0,0);want=high?2:1;
 }else if(kind==0 && s.misc.y>.5){
  uint sub=uint(s.color.x+.5),style=uint(s.misc.y)-1,hue=blastHue(style);
  float heat=left*s.misc.z;
  if(sub==4 || sub==7){
   float r=max(s.color.w,.5)*1.55;
   o.type=CardPuff;size=r.xx;o.a=float4(age,slot*1.7,sub==7?1:0,s.misc.z);o.b.x=float(hue);want=1;
  }else if(sub==5){
   o.type=CardLick;size=float2(1.0,1.55)*max(s.color.w,.6)*1.5;centre.y-=size.y*.35;
   o.a=float4(saturate(1-age*1.1)*s.misc.z,slot*1.37,float(hue),0);want=2;
  }else if(sub==6){
   o.type=CardStar;size=(s.color.w*1.5).xx;o.a=float4(sin(saturate(age)*3.14159),float(style),float(slot),0);want=2;
  }else{
   bool ember=sub==2,comet=sub==3,coal=sub==8,tiny=sub==9;
   if(tiny && (id&1u))return o;                                      // half of the finest flecks: enough
   float shutter=comet?.030:ember?.012:.019;
   float reach=min(speed*shutter*.5,comet?6:tiny?3.2:7);
   float r=comet?.62:coal?.52:ember?.27:tiny?.17:.24+.10*fxRand(id^3u);
   r*=lerp(.6,1,saturate(heat*1.6));
   float wink=ember?.35+.65*hash(float2(slot,floor(fxTime*13))):coal?.75+.25*hash(float2(slot,floor(fxTime*24))):.8+.2*sin(fxTime*70+slot);
   float seen=max(r,.42);                                            // never thinner than the layer can hold: fainter instead
   o.type=CardSpark;axis=along;size=float2(reach+seen,seen);centre-=along*reach*float2(fxAspect,1);
   float warm=ember?.30+.55*heat:coal?.38+.65*heat:.16+1.35*pow(saturate(heat),1.2);
   o.a=float4(fxRamp(warm,hue)*(wink*(r/seen)*(comet?5.5:ember?2.6:coal?3.6:5.2)*smoothstep(0,.10,left)),reach/seen);
   o.b.x=comet?1:0;want=2;
  }
 }else if(kind==0){
  o.type=CardSpark;size=.42.xx;o.a=float4(float3(1,.62,.24)*2.2*left,0);want=2;
 }else if(kind==10){
  if(!(mask&1024))return o;
  uint elem=uint(s.color.x);
  if(s.color.z>.5){
   float r=max(s.color.w,.6)*1.7;
   o.type=CardPuff;size=r.xx;o.a=float4(age,slot*1.7+s.misc.w,2,1);want=1;
  }else{
   uint family=uint(s.color.y);
   float reach=s.color.w*(1.20+.35*frac(s.misc.w*5.7));
   axis=normalize(float2(s.misc.y/fxAspect,s.misc.z)+1e-5);
   size=float2(reach*.72,reach*.62);
   centre=s.pos.xy+axis*reach*.50*float2(fxAspect,1);
   uint hue=elem==4?1:(elem==5 || elem==6 || elem==2 || family==5)?2:0;
   o.foot.y+=8;                                                        // the gun is held up there
   o.type=CardMuzzle;o.a=float4(left,s.misc.w,float(hue),family==1 || elem==7?1.5:1);want=2;
  }
 }else if(kind==15){
  float variant=s.misc.w;
  if(variant==4)return o;
  axis=normalize(float2(s.misc.y/fxAspect,s.misc.z)+1e-5);
  if(variant==2){
   o.type=CardDust;axis=float2(1,0);size=float2(16,10.5)*(.45+.75*pow(age,.5));o.a=float4(age,s.misc.y*9+s.pos.x,0,0);want=1;
  }else{
   o.type=CardHit;size=(variant==1?7.5:6.5).xx;
   o.a=float4(age,variant==1?1:0,frac(s.pos.x*.713+s.pos.y*.377)*50,0);want=2;
  }
 }else return o;
 if(want!=fxPass || o.type==0)return o;
 float2 way=axis*q.x*size.x+float2(-axis.y,axis.x)*q.y*size.y;
 o.p=onPage(centre+way*float2(fxAspect,1));
 if(o.type!=CardBlast && o.type!=CardSpark && o.type!=CardMuzzle && o.type!=CardHit && o.type!=CardStar && o.type!=CardShade){
  float4 room=oldFloor.z>0 && all(at.xy>=oldFloor.xy-float2(30,44)) && all(at.xy<oldFloor.xy+oldFloor.zw+float2(30,15))?oldFloor:cinemaFloor;
  float heatAmt;
  o.light=testGfxRoomLight(at.xy,room);
  testGfxGatherLight(screen,o.glow,o.from,heatAmt);
 }
 return o;
}

// ---- looks ------------------------------------------------------------------------------------------------------------
float3 litBy(Card i,float3 n,float wrap){
 return i.light*(saturate(dot(n,KeyLight))*.80+.26)+i.glow*(1.5*saturate((dot(n,normalize(float3(i.from,.55)))+wrap)/(1+wrap)));
}
// The sheets hold washed meat; out of the body it is soaked: the pale parts take the blood first.
float3 rawMeat(float3 c){
 float pale=dot(c,float3(.3,.5,.2));
 float3 soaked=float3(.30,.018,.015)*(.35+1.9*pale);
 return lerp(soaked,c*float3(.92,.42,.36),.40);
}
// Machine parts come out of the fire scorched: soot over all of it, bare metal only where it broke.
float3 burntSteel(float3 c){
 float y=dot(c,float3(.3,.5,.2));
 return lerp(float3(.058,.053,.050)*(.35+2.1*y),c,.12+.42*smoothstep(.10,.75,y))*.72;
}
float4 gibLook(Card i,float2 fw){
 float lod=max(0,log2(max(fw.x,fw.y)*40));
 float2 cell=(i.q*.5+.5)*(78./80.)+(1./80.);
 float2 uv=(i.a.xy+cell)/float2(GibColumns,GibRows);
 float4 t=gibColour.SampleLevel(cardSampler,uv,lod);
 if(t.a<.02)discard;
 float2 nxy=gibNormal.SampleLevel(cardSampler,uv,lod)*2-1;
 float3 n=float3(nxy.x*i.b.x-nxy.y*i.b.y,nxy.x*i.b.y+nxy.y*i.b.x,sqrt(saturate(1-dot(nxy,nxy))));
 bool metal=i.a.z>.5;
 float3 base=metal?burntSteel(t.rgb):rawMeat(t.rgb);
 float3 h=normalize(KeyLight+float3(0,0,1));
 float shine=pow(saturate(dot(n,h)),metal?42:30)*(metal?.85:.40);
 float3 c=base*litBy(i,n,.25)+shine*(i.light*.62+i.glow*.8)*(metal?base*1.5+.12:float3(1,.80,.76));
 float a=t.a*i.a.w;
 return float4(c*a,a);
}
float4 dropLook(Card i,float2 fw){
 // A capsule that tapers towards its tail; the head leads.
 float reach=i.a.x;
 float x=i.q.x*reach,along=saturate(i.q.x*.5+.5),taper=lerp(.30,1,along);
 float past=x>0?max(x-(reach-1),0):max(-x-(reach-1),0);
 // A pulled string wavers and gathers into beads where it is about to part.
 float seed=i.a.w*83,loose=i.b.x*saturate(1.25-along*1.1);
 taper*=lerp(1,.22+1.25*noise(float2(x*.80-seed,seed*1.7)),loose);
 float w=(i.q.y*(1+.8*i.b.x)+(noise(float2(x*.42+seed,seed))-.5)*1.5*loose)/max(taper,.08),d2=w*w+past*past;
 float a=saturate((1-sqrt(d2))/(fw.y*(1+.8*i.b.x)*1.3/max(taper,.25)+.02));
 if(a<=0)discard;
 float up=sqrt(saturate(1-d2));
 float3 n=normalize(float3(float2(0,1)*w+float2(1,0)*past,up+.12));
 bool oil=i.a.y>.5,flesh=i.a.z>.5;
 float3 deep=oil?float3(.010,.009,.012):flesh?float3(.20,.022,.018):float3(.150,.0040,.0036);
 float3 thin=oil?float3(.030,.028,.035):flesh?float3(.34,.05,.04):float3(.43,.013,.010);
 float3 c=lerp(thin,deep,up*.85)*litBy(i,n,.5);
 float glint=pow(saturate(dot(n,normalize(KeyLight+float3(0,0,1)))),36);
 c+=glint*(i.light*.55+i.glow)*(oil?float3(.6,.65,.75):float3(1,.62,.56));
 return float4(c*a,a);
}
float2 splatUv(float4 rect,float2 q){return rect.xy+clamp(q*.5+.5,.004,.996)*rect.zw;}
float4 sheetLook(Card i,float2 fw){
 float2 uv=splatUv(i.a,i.q);
 float texels=i.a.z*1024*max(fw.x,fw.y),lod=max(0,log2(texels));
 float2 e=bloodEdge.SampleLevel(cardSampler,uv,lod);
 float thick=bloodShape.SampleLevel(cardSampler,uv,max(0,lod-1)).x;
 float age=i.b.x;
 // Holes open from the thin parts as it stretches.
 float tear=age*age*.50+(noise(i.q*5+i.b.y*50)-.5)*.25*age;
 float a=edgeAlpha(e.x-tear*.5,texels)*smoothstep(1,.55,age);
 if(a<=.01)discard;
 float3 c=lerp(float3(.40,.012,.010),float3(.135,.0038,.0034),saturate(thick*1.5+.1));
 float2 g=float2(bloodShape.SampleLevel(cardSampler,uv+float2(.004,0),max(0,lod-1)).x,bloodShape.SampleLevel(cardSampler,uv+float2(0,.004),max(0,lod-1)).x)-thick;
 g=(float2(i.b.z,i.b.w)*g.x+float2(-i.b.w,i.b.z)*g.y)*4;
 float3 n=normalize(float3(-g,1));
 c=c*litBy(i,n,.4);
 c+=pow(saturate(dot(n,normalize(KeyLight+float3(0,0,1)))),40)*.30*thick*(i.light+i.glow)*float3(1,.66,.6);
 a*=.94;
 return float4(c*a,a);
}
float4 mistLook(Card i){
 float r2=dot(i.q,i.q);if(r2>=1)discard;
 float n=fbm3(i.q*2.6+i.a.y);
 float d=saturate(exp(-r2*2.4)*(.25+1.25*n)-.16);
 float a=saturate(d*1.5)*pow(1-i.a.x,1.4)*.62;
 if(a<.004)discard;
 float3 c=float3(.34,.012,.011)*(i.light*.9+i.glow*1.2);
 return float4(c*a,a);
}
float4 sparkLook(Card i){
 float reach=i.a.w,past=max(abs(i.q.x)*(reach+1)-reach,0),d2=i.q.y*i.q.y+past*past;
 if(d2>=1)discard;
 float body=(1-d2)*(1-d2),head=saturate(i.q.x*.5+.5);
 float3 c=i.a.rgb*(body*lerp(.10,1,head*head));
 if(i.b.x>.5)c*=.6+.7*noise(float2(i.q.x*4-fxTime*30,i.q.y*2+i.a.w));
 return float4(c,0);
}
float4 muzzleLook(Card i){
 // x runs forward from the muzzle, y across. No two shots burn alike.
 float seed=i.a.y,life=i.a.x;
 float4 h=frac(sin(seed*float4(12.99,78.23,37.72,51.13)+float4(.7,1.9,3.1,4.3))*43758.5453);
 float x=i.q.x*.5+.36,y=i.q.y;
 y+=(noise(float2(x*3.4-seed*7,seed*3))-.5)*.42*saturate(x);
 float r=length(float2(x,y*.86));
 float ang=atan2(y*.86,x);
 // Gouts of burning gas: a long one ahead and torn ones to the sides, each its own length and way.
 float n=noise(float2(ang*3.1+seed,r*5-seed*3)),n2=noise(float2(ang*8.3-seed,r*11+seed));
 float ahead=exp(-pow(ang/((.24+.12*h.x)*i.a.w),2));
 float side=exp(-pow((ang-.55-.75*h.y)/.19,2))*(.10+.34*h.z)+exp(-pow((ang+.55+.75*h.z)/.19,2))*(.10+.34*h.y);
 float reach=(ahead*(.50+.28*h.w+.30*n)+side*(.70+.60*n2)*(1+.25*(i.a.w-1))+.17)*(.55+.45*life);
 float body=saturate(1-r/max(reach,.05));
 float e=body*(1.0+.9*n)+1.35*exp(-r*r*58)+.16*exp(-r*r*11);
 e=max(e-.09-.10*n2,0)*saturate(life*2.4);
 if(e<.004)discard;
 float gain=fxFlags&8u?1.5:3.4;
 return float4(fxRamp(e*1.35,uint(i.a.z))*gain,saturate(e)*.25);
}
float4 hitLook(Card i){
 float age=i.a.x,fade=1-age;float2 q=i.q;float r=length(q);
 if(r>=1)discard;
 bool energy=i.a.y>.5;
 float ang=atan2(q.y,q.x);
 // Rays bunch around the way the shot glances off (+x).
 float cellAngle=ang*2.3+i.a.z,n=noise(float2(cellAngle*2.1,i.a.z)),fine=pow(saturate(noise(float2(cellAngle*5.7,i.a.z+9))*1.5-.45),2);
 float bias=.35+.65*pow(saturate(cos(ang)*.5+.5),1.6);
 float len=(.30+.75*n)*bias*(.45+.75*sqrt(age));
 float ray=fine*saturate(1-r/max(len,.02))*step(age*.55*len,r+.06);
 float core=exp(-r*r*(energy?38:52)/max(fade,.15));
 float e=(ray*1.9+core*1.7)*fade;
 if(e<.004)discard;
 float gain=fxFlags&8u?1.6:3.2;
 return float4(fxRamp(e,energy?2:0)*gain,0);
}
// A crackle of current: ragged arcs that jump to new paths many times a second.
float4 starLook(Card i){
 float s=i.a.x,r=length(i.q);
 if(r>=1)discard;
 float seed=frac(i.a.z*.137)*31,beat=seed+(fxFlags&24u?0:floor(fxTime*26));
 float e=exp(-r*r*46)*1.3*s;
 [unroll]for(int k=0;k<4;++k){
  float turn=6.2831853*hash(float2(beat*1.7,k*5.3+seed)),len=(.35+.6*hash(float2(k*9.1+seed,beat)))*s;
  float2 way=float2(cos(turn),sin(turn));
  float along=dot(i.q,way),across=dot(i.q,float2(-way.y,way.x));
  float bend=(noise(float2(along*6+beat*3.7,k*11+seed))-.5)*.42*saturate(along*4)+(noise(float2(along*19-beat*5.1,k*7+seed))-.5)*.14;
  float off=(across-bend)*24;
  e+=step(0,along)*saturate((len-along)*7)*exp(-off*off)*(1.2-along);
 }
 if(e<.004)discard;
 return float4(lerp(srgbToLinear(explosionRamp(uint(i.a.y),.85)),float3(1,.97,.93),saturate(e-.25))*e*2.2,0);
}
float4 puffLook(Card i){
 float r2=dot(i.q,i.q);if(r2>=1)discard;
 float age=i.a.x;uint sort=uint(i.a.z);      // 0 hot smoke, 1 dust, 2 gun smoke
 float2 w=i.q*1.5+float2(i.a.y,-age*1.6);
 float2 bend=float2(noise(w*1.3),noise(w*1.3+7.7))-.5;
 float n=fbm3(w*1.9+bend*1.5);
 float body=saturate((1-r2)*1.25-n*lerp(.95,1.45,age));
 float a=saturate(body*1.7)*pow(saturate(1-age),1.25)*saturate(age*12)*(sort==1?.40:sort==2?.20:.38);
 float heat=sort==0?saturate(1-age*3.6)*i.a.w:0;
 if(max(a,heat*body)<.004)discard;
 float3 n3=normalize(float3(i.q+bend*.9,.75));
 float3 c=(sort==1?float3(.19,.155,.11):sort==2?float3(.42,.43,.46):float3(.060,.056,.054))*(litBy(i,n3,.6)+.08);
 return float4(c*a+fxRamp(body*heat*1.2,uint(i.b.x))*1.5,a);
}
float4 lickLook(Card i){
 float heat=i.a.x;
 float2 w=float2(i.q.x*1.4,i.q.y*.9)+float2(i.a.y,fxTime*5.5+i.a.y*3);
 float n=.62*noise(w*1.8)+.38*noise(w*4.4+7.7);
 float narrow=lerp(.45,1,saturate(i.q.y*.5+.5));
 float2 q=float2(i.q.x/narrow+(n-.5)*.5*(1-i.q.y),i.q.y);
 float body=saturate((1-dot(q,q))*1.3-n*lerp(1.25,.62,heat));
 float a=saturate(body*2.2)*saturate(heat*3);
 if(a<.004)discard;
 return float4(fxRamp(body*1.6*heat+.32*body,uint(i.a.z))*1.9,a*.35);
}
float4 dustLook(Card i){
 float r=length(i.q),ang=atan2(i.q.y,i.q.x),age=i.a.x;
 float n=noise(float2(ang*2.6+i.a.y,r*3))*.6+noise(float2(ang*7.3-i.a.y,r*8))*.4;
 float x=(r-.62-(n-.5)*.42)/.26;
 float a=(x>0?saturate(1-x):exp(-x*x*.9))*smoothstep(.18,.75,n)*pow(1-age,1.2)*.42;
 if(a<.004 || r>=1)discard;
 return float4(float3(.21,.17,.125)*(i.light+i.glow*1.4)*a,a);
}
float4 shadeLook(Card i){
 float r2=dot(i.q,i.q);if(r2>=1)discard;
 float a=i.a.x*(1-r2)*(1-r2*.35);
 return float4(0,0,0,a);
}
// Spent brass: a lit cylinder with a dark open mouth and a rim at the primer end.
float4 caseColour(float2 q,float ratio,uint family,float roll,float2 axis,float3 light,float3 glow,float edge){
 float x=q.x*ratio,cap=max(abs(x)-(ratio-1),0),d=sqrt(q.y*q.y+cap*cap*.35);
 float a=saturate((1-d)/edge);
 float3 metal=srgbToLinear(caseTint[family])*float3(.62,.55,.48);
 float2 across=float2(-axis.y,axis.x);
 float3 n=float3(across*q.y,sqrt(saturate(1-q.y*q.y)));
 float t=q.x;
 float bottle=t>.05 && t<.30?.82:1;                                 // the shoulder of the neck
 float dif=saturate(dot(n,KeyLight))*.9+.20;
 float band=pow(saturate(1-abs(q.y+.32+.10*sin(roll))*2.6),4);
 float under=pow(saturate(1-abs(q.y-.72)*4),2)*.35;                  // light off the floor
 float3 c=metal*(dif*bottle)*(light+glow*1.3)+(band*1.05+under)*(metal*.7+.3)*(light*.95+glow);
 c*=t<-.80?.18:t<-.70?1.25:t>.86?.62:t>.80?1.2:1;
 return float4(c*a,a);
}
float4 caseLook(Card i,float2 fw){
 float edge=fw.y*1.2+.02;
 float4 c=caseColour(i.q,i.a.z,uint(i.a.x),i.a.y,i.b.xy,i.light,i.glow,edge);
 if(c.a<=0)discard;
 return c;
}
// ---- filmed fire ------------------------------------------------------------------------------------------------------
float3 sheetAt(float2 p,float cell,float2 grid,float slice,float margin){
 float2 u=clamp(float2(p.x*.5+.5,.5-p.y*.5),margin,1-margin);
 return float3((float2(fmod(cell,grid.x),floor(cell/grid.x))+u)/grid,slice);
}
float within(float2 p){return max(abs(p.x),abs(p.y))<1?1:0;}
float3 blastSmoke(uint style){return style==6?float3(.052,.070,.030):style==7?float3(.150,.175,.200):style==2?float3(.055,.060,.085):float3(.058,.050,.044);}
float4 blastLook(Card i,float2 fw){
 uint style=uint(i.from.x)&15u;bool mirror=i.from.x>15.5;
 float age=i.light.x,cell=i.light.y,slice=i.light.z,f=i.b.w;
 float2 page=i.p.xy*float2(width,height)/fxLayer;
 float solid=gasClip(page,i.foot,min(lerp(i.a.z,i.b.z,f),1.2)*.6*i.from.y,uint(i.glow.y));
 if(solid<=0)discard;
 float2 w=float2(i.c.x+i.q.x*i.c.z,i.c.y-i.q.y*i.c.w);               // fireball radii from the ground point, y up
 if(mirror)w.x=-w.x;
 float2 qa=(w-i.a.xy)/i.a.z,qb=(w-i.b.xy)/i.b.z;
 const float2 grid=6;
 float2 mv=(filmMotion.SampleLevel(cardSampler,sheetAt(qa,cell,grid,slice,.01),0)*2-1)*i.a.w;
 float2 pa=qa-mv*f,pb=qb+mv*((1-f)*i.a.z/i.b.z);
 // Finer than the film: the picture is pulled about by a noise that travels with the gas, and lanes of soot run through it.
 float seed=i.glow.x*37;
 float2 na=(w-mv*(f*i.a.z))*4.6+seed,nb=(w+mv*((1-f)*i.a.z))*4.6+seed;
 float2 ga=float2(noise(na*2.1),noise(na*2.1+19.7)),gb=float2(noise(nb*2.1),noise(nb*2.1+19.7));
 float2 pull=(lerp(ga,gb,f)-.5)*.045;
 // As it cools the cloud frays: a slower noise bends its outline, and it goes in shreds instead of fading as one.
 float shred=1,frayed=smoothstep(.28,.75,age);
 [branch]if(frayed>0){
  float2 sa=float2(noise(na*.9+3.1),noise(na*.9+27.3)),sb=float2(noise(nb*.9+3.1),noise(nb*.9+27.3));
  pull+=(lerp(sa,sb,f)-.5)*.13*frayed;
  shred=saturate((lerp(noise(na*1.9+sa),noise(nb*1.9+sb),f)*.6+.4-smoothstep(.56,1,age))*3.2);
 }
 float r1=lerp(abs(2*noise(na*1.15+ga*.6)-1),abs(2*noise(nb*1.15+gb*.6)-1),f);
 float r2=lerp(abs(2*noise(na*2.9+ga*1.1+7.7)-1),abs(2*noise(nb*2.9+gb*1.1+7.7)-1),f);
 float lanes=.62*smoothstep(0,.42,r1)+.38*smoothstep(0,.5,r2);
 pa+=pull/i.a.z;pb+=pull/i.b.z;
 float lod=max(0,log2(max(fw.x*i.c.z,fw.y*i.c.w)/i.a.z*128));
 float ia=within(pa),ib=within(pb);
 float2 fa=filmFire.SampleLevel(cardSampler,sheetAt(pa,cell,grid,slice,.008),lod)*ia;
 float2 fb=filmFire.SampleLevel(cardSampler,sheetAt(pb,cell+1,grid,slice,.008),lod)*ib;
 float a=lerp(fa.x,fb.x,f);
 float e=lerp(exp2(5*fa.y)-1,exp2(5*fb.y)-1,f)/16;
 if(max(a,e)<.004)discard;
 // It dies down before the edge of the picture in lobes of its own instead of being cut off there.
 float brim=min(min(page.x,float(width)-page.x),page.y);
 float rim=saturate((brim-.5)/(5+11*noise(page*.13+seed)));
 a*=rim*(2-rim);e=max(e*rim-.10*(1-rim),0);
 float outer=smoothstep(.10,.80,length(lerp(pa,pb,f)));
 e*=lerp(.30,1.30,lanes);a=saturate(a-(1-lanes)*1.1*a*(1-a));
 float hot=style==3?1.75:style==4 || style==1?1.6:1.42;
 e=max(e*hot*lerp(1,.66,outer)*lerp(1.25,.80,smoothstep(0,.5,age))-.05*(.7+.6*outer)-.10*smoothstep(.35,.9,age),0);
 float4 lit=lerp(filmSides.SampleLevel(cardSampler,sheetAt(pa,cell,grid,slice,.01),max(lod-1,0)),
                 filmSides.SampleLevel(cardSampler,sheetAt(pb,cell+1,grid,slice,.01),max(lod-1,0)),f);
 if(mirror)lit.xy=lit.yx;
 uint hue=blastHue(style);
 // What the fire throws on the soot around it.
 float inner=lerp(filmFire.SampleLevel(cardSampler,sheetAt(pa,cell,grid,slice,.05),lod+4).y*ia,filmFire.SampleLevel(cardSampler,sheetAt(pb,cell+1,grid,slice,.05),lod+4).y*ib,f);
 float3 L=.55*lit.z+.42*lit.x+.18*lit.w+.10;
 L+=fxRamp((exp2(5*inner)-1)/16*hot,hue)*1.5;
 a*=shred;                                                            // the smoke is gone when the light is: no lingering haze
 float3 fire=fxRamp(e,hue);
 float bright=max(fire.r,max(fire.g,fire.b));
 float3 c=blastSmoke(style)*L*(a*(1-.8*saturate(bright)));
 return float4(c+fire*(2.05+.8*saturate(1-age*7)),a*(style==2 || style==4?.75:.96))*solid;
}
float4 groundLook(Card i,float2 fw){
 float2 p=float2(i.q.x*(i.b.y>.5?-1:1),-i.q.y);
 float phase=i.a.x,cell=fmod(floor(phase),32),next=fmod(cell+1,32),f=frac(phase),slice=i.a.y;
 const float2 grid=float2(8,4);
 float2 mv=(groundMove.SampleLevel(cardSampler,sheetAt(p,cell,grid,slice,.02),0)*2-1)*groundMotion[uint(slice)];
 float2 pa=p-mv*f,pb=p+mv*(1-f);
 float lod=max(0,log2(max(fw.x,fw.y)*80));
 float2 fa=groundFilm.SampleLevel(cardSampler,sheetAt(pa,cell,grid,slice,.012),lod)*within(pa);
 float2 fb=groundFilm.SampleLevel(cardSampler,sheetAt(pb,next,grid,slice,.012),lod)*within(pb);
 float a=lerp(fa.x,fb.x,f),e=lerp(exp2(5*fa.y)-1,exp2(5*fb.y)-1,f)/16;
 float2 w=p*3.1+float2(i.b.y*30,-fxTime*2.4);
 float lanes=smoothstep(0,.45,abs(2*noise(w+noise(w*2.1))-1));
 e=max(e*lerp(.72,1.18,lanes)*i.a.w*1.75-.035,0);
 float3 fire=fxRamp(e,uint(i.a.z));
 float bright=max(fire.r,max(fire.g,fire.b));
 a*=i.a.w*smoothstep(1,.45,p.y)*.55;                                  // smoke thins out above the flames
 if(max(a,bright)<.004)discard;
 return float4(float3(.050,.045,.042)*(i.light*.8+float3(.5,.18,.05))*(a*(1-.8*saturate(bright)))+fire*2.0,a);
}
float4 fxPS(Card i):SV_Target{
 float4 c=0;float2 fw=fwidth(i.q);
 // The front wall stands before whatever lies, falls or drifts on the floor. Sparks, flashes and fire burst over it.
 [branch]if(i.type<=CardMist || i.type==CardCase || i.type==CardShade || i.type==CardDust){
  if(frontWallAt(int2(i.p.xy*float2(width,height)/fxLayer)))discard;
 }
 [branch]switch(i.type){
  case CardGib:c=gibLook(i,fw);break;
  case CardDrop:c=dropLook(i,fw);break;
  case CardSheet:c=sheetLook(i,fw);break;
  case CardMist:c=mistLook(i);break;
  case CardSpark:c=sparkLook(i);break;
  case CardMuzzle:c=muzzleLook(i);break;
  case CardHit:c=hitLook(i);break;
  case CardStar:c=starLook(i);break;
  case CardPuff:c=puffLook(i);break;
  case CardBlast:c=blastLook(i,fw);break;
  case CardGround:c=groundLook(i,fw);break;
  case CardCase:c=caseLook(i,fw);break;
  case CardShade:c=shadeLook(i);break;
  case CardLick:c=lickLook(i);break;
  case CardDust:c=dustLook(i);break;
 }
 [branch]if(i.type==CardPuff || i.type==CardGround || i.type==CardLick || i.type==CardMuzzle || i.type==CardMist || i.type==CardDust){
  float2 page=i.p.xy*float2(width,height)/fxLayer;
  // A ring of dust creeps along the floor, and only a little way up the rear wall.
  c*=i.type==CardDust?gasClip(page,float2(i.foot.x,page.y),0,0)*smoothstep(-9,1,page.y-floorRect.y):gasClip(page,i.foot,i.type==CardPuff?4:0,0);
 }
 return c;
}

// ---- the room's stain film --------------------------------------------------------------------------------------------
// Marks are stamped once. Film 0: resting pieces, lit from the upper left, over-blended. Film 1: blood, oil and soot by
// thickness, and when they fell. Film 2: blood still on its way, by thickness and arrival; fxSettlePS moves it to film 1.
struct Mark {
 float4 p:SV_Position;
 float2 u:TEXCOORD0;                      // 0..1 in the cell
 nointerpolation uint kind:TEXCOORD1;
 nointerpolation float4 a:TEXCOORD2;      // rectangle in the sheet, or the piece or family
 nointerpolation float4 b:TEXCOORD3;      // amount, grow, spare
 nointerpolation float3 c:TEXCOORD4;      // axis, sheet pixels per film pixel
};
Mark fxMarkVS(uint vid:SV_VertexID,uint iid:SV_InstanceID){
 Mark o=(Mark)0;
 FxDecal d=decalList[iid];
 float2 u=corner[vid]*.5+.5;o.u=u;o.kind=d.kind;
 o.b=float4(d.amount,d.grow,d.spare);
 float2 origin=.5,size=d.size,squash=float2(fxAspect,1);
 float texels=1;
 if(d.kind<=FxWall){
  o.a=splatRect[d.cell];origin=splatMeta[d.cell].xy;
  size.y=size.x*o.a.w/o.a.z*d.size.y;
  texels=o.a.z*2048/max(2*size.x*fxScale,1e-3);
  if(d.kind!=FxWall)squash.y=.66;                                    // the floor is seen at a slant
  else if(d.spare.x>.5)squash.x*=.4;                                 // and the side walls nearly edge-on
 }else if(d.kind==FxSolid){
  o.a=float4(float(d.cell%GibColumns),float(d.cell/GibColumns),0,0);
  texels=80/max(2*size.x*fxScale,1e-3);
 }else{
  o.a.x=float(d.cell);
  if(d.kind==FxSoot)squash.y=.66;
  if(d.kind==FxScorch){o.a.yz=d.pos;squash=1;}
 }
 o.c=float3(d.axis,texels);
 float2 w=(u-origin)*2*size;
 float2 way=d.axis*w.x+float2(-d.axis.y,d.axis.x)*w.y;
 float2 film=(d.pos-fxAnchor+way*squash)*fxScale;
 o.p=float4(film.x/fxFilm.x*2-1,1-film.y/fxFilm.y*2,0,1);
 return o;
}
// Where the floor's gore ends at the rear and side walls and at their doors: 1 on the floor, thinning out along an
// uneven line that laps a few pixels up the skirting, the shut door or into the open doorway, and falls short of it
// here and there. Fixed to the room, so every mark ends on the same line. The front wall hides what lies behind it.
float floorSpill(float2 xy){
 if(floorRect.z<=0)return 1;
 float2 q=xy-floorRect.xy;
 if(q.y>=floorRect.w)return 0;
 float rear=-q.y,side=max(-q.x,q.x-floorRect.z),over=max(rear,side);
 if(over<=-3)return 1;
 if(over>9.8)return 0;
 bool up=rear>side;
 float along=up?q.x:q.y+(q.x<0?311.:719.);
 float reach=9.4*(noise(float2(along*.16,3.7))*.6+noise(float2(along*.47,8.3))*.4)-2.1;
 reach+=(noise(q*1.15+29.3)-.5)*2.6;
 return smoothstep(0.,1.1,reach-over);
}
struct Films {float4 solid:SV_Target0;float4 fluid:SV_Target1;float2 fresh:SV_Target2;};
Films fxMarkPS(Mark i){
 Films o=(Films)0;
 float2 xy=i.p.xy/fxScale+fxAnchor;
 float now=saturate(fxClock/FxStampSpan),keep=1;
 bool doors=xy.x>=gates.x-3 && xy.x<gates.y+3 && xy.y<floorRect.y && xy.y>=floorRect.y-32;
 if(i.kind==FxWall){
  bool side;float rise=wallRise(xy,side);
  if(rise<=0 || doors)discard;                                       // the doors move
  if(side)keep=sideDoorFade(xy);
  keep*=smoothstep(46,30,rise);
 }else if(i.kind==FxScorch){
  // Soot of a blast on the walls beside it, by the true distance from the fire to each spot of wall.
  bool side;float rise=wallRise(xy,side);
  if(rise<=0 || (!side && xy.x>=gates.x-3 && xy.x<gates.y+3))discard;  // the doors move, and their frame would tell
  float2 to=i.a.yz-xy;
  float3 way=side?float3(i.a.y<floorRect.x+floorRect.z*.5?i.a.y-floorRect.x:floorRect.x+floorRect.z-i.a.y,(to.y-rise*.3)*1.4,rise-13)
                 :float3(to.x/fxAspect,(i.a.z-floorRect.y)*1.4,rise-13);
  float r=length(way)/i.b.y;
  float2 along=side?float2(xy.y,rise):float2(xy.x,rise);
  float streak=noise(float2(along.x*.55,along.y*.09)+i.b.z*61)*.6+noise(along*.31+i.b.z*37)*.4;
  float t=smoothstep(1.05,.15,r+(streak-.5)*.75)*i.b.x*smoothstep(39,27,rise)*(side?sideDoorFade(xy):1);
  if(t<.01)discard;
  o.fluid=float4(0,0,t,0);                                          // soot has no age, and must not freshen the blood under it
  return o;
 }else if(i.kind<=FxSoot){
  keep=floorSpill(xy);
  if(keep<=0)discard;
  keep*=recessFade(xy)*smoothstep(0,1,floorRect.y+floorRect.w-xy.y);
 }else if((doors && xy.y<floorRect.y-7) ||                          // whole pieces lie against the sill of the rear door
          (recessCount && recessGap(xy)<=.5) ||
          (floorRect.z>0 && (xy.x<floorRect.x-24 || xy.x>floorRect.x+floorRect.z+24 || xy.y>floorRect.y+floorRect.w+7)))discard;  // nothing marks the void
 if(i.kind<=FxWall){
  float2 uv=i.a.xy+clamp(i.u,.004,.996)*i.a.zw;
  float lod=max(0,log2(i.c.z));
  float2 e=bloodEdge.SampleLevel(cardSampler,uv,lod);
  float2 s=bloodShape.SampleLevel(cardSampler,uv,max(0,lod-1));
  float t=edgeAlpha(e.x,i.c.z)*keep*saturate((.34+.66*s.x)*lerp(.82,1.12,e.y))*i.b.x;
  if(t<.012)discard;
  if(i.kind==FxOil)o.fluid=float4(0,t,0,now);
  else if(i.b.y>0)o.fresh=float2(t,saturate(now+s.y*i.b.y/FxStampSpan));
  else o.fluid=float4(t,0,0,saturate(now-(1-smoothstep(.06,.25,t))*12/FxStampSpan));   // a faint droplet does not freshen a whole pool
  return o;
 }
 float2 q=i.u*2-1;
 if(i.kind==FxSoot){
  float r=length(q),ang=atan2(q.y,q.x),seed=i.b.z*61;
  float streak=noise(float2(ang*4.7+seed,r*1.6))*.6+noise(float2(ang*12.1-seed,r*3.1))*.4;
  float spot=noise(q*4.3+seed)*.6+noise(q*10.1+seed)*.4;
  float t=saturate(1.18-r*(1.05+.55*(1-streak))-.35*spot*r);
  t=smoothstep(0,.85,t)*keep*i.b.x*saturate((1-r)*5);
  if(t<.01)discard;
  o.fluid=float4(0,0,t,0);                                          // soot has no age, and must not freshen the blood under it
  return o;
 }
 if(i.kind==FxSolid){
  float lod=max(0,log2(i.c.z));
  float2 uv=(i.a.xy+i.u*(78./80.)+1./80.)/float2(GibColumns,GibRows);
  float4 c=gibColour.SampleLevel(cardSampler,uv,lod);
  float2 nxy=gibNormal.SampleLevel(cardSampler,uv,lod)*2-1;
  float3 n=float3(nxy.x*i.c.x-nxy.y*i.c.y,nxy.x*i.c.y+nxy.y*i.c.x,sqrt(saturate(1-dot(nxy,nxy))));
  bool metal=i.b.z>.5;
  float lit=saturate(dot(n,KeyLight))*.80+.24;
  float shine=pow(saturate(dot(n,normalize(KeyLight+float3(0,0,1)))),metal?42:60)*(metal?.17:.20);
  float3 base=metal?burntSteel(c.rgb):rawMeat(c.rgb)*.92;
  float a=saturate(c.a*1.15);
  // Its own shade on the floor, down and to the right.
  float2 fall=float2(.055*i.c.x+.075*i.c.y,.075*i.c.x-.055*i.c.y);
  float2 su=clamp(i.u-fall,.01,.99);
  float below=gibColour.SampleLevel(cardSampler,(i.a.xy+su*(78./80.)+1./80.)/float2(GibColumns,GibRows),lod+1.5).a;
  o.solid=float4((base*lit+shine*(metal?1:float3(1,.72,.68)))*a,saturate(a+(1-a)*below*.42));
  if(o.solid.a<.01)discard;
  return o;
 }
 if(i.kind==FxCase){
  float ratio=max(i.b.z,1);
  float2 at=q*float2(1.25,2.2);                                      // room for the shade beside it
  float edge=2.2*2/max(fxScale*1.2,1);
  float4 c=abs(at.x)<1?caseColour(at,ratio,uint(i.a.x),i.b.w,i.c.xy,1,0,edge):0;
  float2 fall=at-float2((i.c.x*.55+i.c.y*.8)/ratio,i.c.x*.8-i.c.y*.55);
  float cap=max(abs(fall.x*ratio)-(ratio-1),0),d=sqrt(fall.y*fall.y+cap*cap*.35);
  // Dull at rest: a bright case on the floor reads as a shot.
  o.solid=float4(saturate(c.rgb)*.50,saturate(c.a+(1-c.a)*saturate(1.35-d)*.5));
  if(o.solid.a<.01)discard;
  return o;
 }
 // A chipped bullet mark: a dark pit, kept with the soot so that it outlasts the litter.
 float r=length(q),ang=atan2(q.y,q.x);
 float jag=.62+.30*noise(float2(ang*2.2+i.b.z*40,3))+.10*noise(float2(ang*6+i.b.z*90,7));
 float pit=saturate((jag*.62-r)*5);
 if(pit<.01)discard;
 o.fluid=float4(0,0,pit*.9*i.b.x,0);
 return o;
}
float4 fxFullVS(uint i:SV_VertexID):SV_Position{float2 u=float2((i<<1)&2,i&2);return float4(u*float2(2,-2)+float2(-1,1),0,1);}
Films fxSettlePS(float4 p:SV_Position){
 float2 f=freshFilm.Load(int3(p.xy,0));
 Films o=(Films)0;
 if(f.x>0 && f.y<=saturate(fxClock/FxStampSpan))o.fluid=float4(f.x,0,0,f.y);
 else o.fresh=f;
 return o;
}
