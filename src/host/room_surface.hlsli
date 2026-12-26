// What a room's surfaces are made of. The arcade's own drawing decides every shape and every coat of paint; age, dirt and
// gunfire are added on top in room coordinates. No artwork ships: all of this is worked out from the player's own ROM.
// The including file declares roomArt (the drawing, sRGB values, alpha .5 under a figure, 1 where a thing on the floor is part
// of the drawing itself), roomGuide, roomSampler and roomPage (page size), and roomDrawn(), the bare drawing before any of this.
struct RoomSurf{float3 colour;float height;float gloss;float lamp;};
// deck: 1 on the floor, 0 on walls and ledges; beyond: 1 past the walls' outer edge; away: 1 where no floor is near, so no surface is made;
// local: position on the floor, plates: 1 where the floor is laid with steel plates; shift: this room's own wear.
struct RoomKind{float deck,beyond,away,plates;uint theme;float2 local,shift;};
static const uint RoomStage=4,RoomJungle=5,RoomTemple=6,RoomCobra=9,RoomDome=11;

float3 roomLinear(float3 c){return lerp(c/12.92,pow((c+.055)/1.055,2.4),step(.04045,c));}
float roomLuma(float3 c){return dot(c,float3(.30,.55,.15));}
float roomHash(float2 p){float3 q=frac(float3(p.xyx)*.1031);q+=dot(q,q.yzx+33.33);return frac((q.x+q.y)*q.z);}
float2 roomHash2(float2 p){float3 q=frac(float3(p.xyx)*float3(.1031,.1030,.0973));q+=dot(q,q.yzx+33.33);return frac((q.xx+q.yz)*q.zy);}
float roomNoise(float2 p){
 float2 i=floor(p),f=p-i;f=f*f*(3-2*f);
 return lerp(lerp(roomHash(i),roomHash(i+float2(1,0)),f.x),lerp(roomHash(i+float2(0,1)),roomHash(i+1),f.x),f.y);
}
float roomClouds(float2 p,int octaves){
 float sum=0,share=.5,total=0;
 [loop]for(int i=0;i<octaves;++i){sum+=share*roomNoise(p);total+=share;share*=.55;p=mul(p,float2x2(1.62,1.21,-1.21,1.62));}
 return sum/total;
}
// Which way the drawing's lines run around a pixel (a smoothed structure tensor), and how much is drawn there at all.
float4 roomLines(int2 p){
 float y[7][7];
 [unroll]for(int j=0;j<7;++j)[unroll]for(int i=0;i<7;++i)y[j][i]=roomLuma(roomBeside(p,int2(i-3,j-3)));
 static const float k[5]={1,3,4,3,1};
 float3 t=0;float busy=0;
 [unroll]for(int b=0;b<5;++b)[unroll]for(int a=0;a<5;++a){
  int i=a+1,j=b+1;
  float2 d=float2((y[j-1][i+1]+2*y[j][i+1]+y[j+1][i+1])-(y[j-1][i-1]+2*y[j][i-1]+y[j+1][i-1]),
                  (y[j+1][i-1]+2*y[j+1][i]+y[j+1][i+1])-(y[j-1][i-1]+2*y[j-1][i]+y[j-1][i+1]))*.125;
  t+=float3(d.x*d.x,d.y*d.y,d.x*d.y)*(k[a]*k[b]);
  busy=max(busy,abs(y[j][i]-y[3][3])*(max(abs(a-2),abs(b-2))==2?.8:1));
 }
 [unroll]for(int n=0;n<8;++n){int2 o=int2(n<4?(n&1?-5:5):0,n>=4?(n&1?-4:4):0);busy=max(busy,abs(roomLuma(roomBeside(p,o))-y[3][3])*.7);}
 return float4(t/144.,busy);
}
// Tubes, lamps and screens drawn into the walls shine by themselves.
float roomLamp(float3 a,RoomKind kind){
 float top=max(a.r,max(a.g,a.b)),sat=top-min(a.r,min(a.g,a.b));
 bool dull=kind.theme==RoomJungle || kind.theme==RoomTemple || kind.theme==RoomCobra;
 [flatten]if(kind.beyond>.5 || (kind.deck>.5 && kind.theme==RoomDome))return 0;                   // the dome's floor is all bright paint
 return smoothstep(.55,.75,sat/max(top,.01))*(kind.deck>.5?smoothstep(.62,.80,sat)*smoothstep(.74,.90,top):
        dull?smoothstep(.62,.80,sat)*smoothstep(.80,.95,top):smoothstep(.42,.62,sat)*smoothstep(.45,.72,top));
}
// The drawing enlarged by a kernel that lies along the edge it crosses: smooth lines, no steps and no halo.
float3 roomEnlarge(float2 at,out float3 wide){
 float2 g=at-.5;int2 b=int2(floor(g));float2 f=g-b;
 float3 t=roomGuide.SampleLevel(roomSampler,at/roomPage,0).xyz;
 float sum=t.x+t.y,split=sqrt(max((t.x-t.y)*(t.x-t.y)+4*t.z*t.z,0));
 float edge=split/max(sum,1e-6)*saturate(sum*1800);
 float2 across=float2(t.x-t.y+split,2*t.z);
 across=split<1e-7?float2(1,0):normalize(across+(across.x<1e-7?float2(0,1e-4):0));
 float sa=lerp(.46,.30,edge),sl=lerp(.46,.85,edge);
 float3 c=0,low=9,high=-9;float w=0,ww=0;wide=0;
 [loop]for(int j=-1;j<=2;++j)[loop]for(int i=-1;i<=2;++i){
  float2 d=float2(i,j)-f;float u=dot(d,across),v=dot(d,float2(-across.y,across.x));
  float4 p=roomArt.Load(int3(clamp(b+int2(i,j),0,int2(roomPage)-1),0));
  float open=p.a>.75?1e-4:1;                                    // things on the floor must not colour it
  float k=exp(-.5*(u*u/(sa*sa)+v*v/(sl*sl)))*open,slow=exp(-dot(d,d)*.42)*open;
  c+=p.rgb*k;w+=k;wide+=p.rgb*slow;ww+=slow;
  if(all(abs(d)<1.)){low=min(low,p.rgb);high=max(high,p.rgb);}
 }
 c/=w;wide/=ww;
 return clamp(c+(c-wide)*.60*edge,min(low,c),max(high,c));       // steeper, but never past the paint on either side
}
// Short straight scratches scattered over cells.
float roomScratch(float2 p,float cell,float keep,float width){
 float2 i=floor(p/cell);float best=0;
 [loop]for(int y=-1;y<=1;++y)[loop]for(int x=-1;x<=1;++x){
  float2 k=i+float2(x,y);float2 h=roomHash2(k+17.3);float2 r=roomHash2(k*1.7+3.1);
  if(roomHash(k+91.7)<=keep){
   float a=(r.x-.5)*2.2+(r.x>.75?1.4:0);float2 d;sincos(a,d.y,d.x);
   float2 q=p-(k+h)*cell;float along=dot(q,d),len=cell*(.25+.7*r.y);
   float off=abs(dot(q,float2(-d.y,d.x))-along*along/cell*.10*(r.x-.5));
   best=max(best,saturate(1-off/width)*saturate(1-abs(along)/len)*(.4+.6*r.y));
  }
 }
 return best;
}
// Old gunfire: x the hole, y its raised rim.
float2 roomPocks(float2 p,float cell,float keep){
 float2 i=floor(p/cell),o=0;
 [loop]for(int y=-1;y<=1;++y)[loop]for(int x=-1;x<=1;++x){
  float2 k=i+float2(x,y);
  if(roomHash(k*1.31+9.)<=keep){
   float2 q=p-(k+roomHash2(k+71.7))*cell;float size=.20+.42*roomHash(k+33.1)*roomHash(k+5.9);
   float d=length(q)/size+.55*(roomNoise(q*2.6/size*.5+k*7.)-.5);
   o=max(o,float2(saturate((1-d)*2.6),saturate(1-abs(d-1.3)*2.4)));
  }
 }
 return o;
}
// Everything that depends on the place alone, not on the drawing: worked out once a room and kept (0..1 each).
struct RoomAge{float grime,fine,cut,grain,worn,rust,old,hole,rim,tread,seam,tone;};
RoomAge roomAge(float2 room,RoomKind kind){
 RoomAge g=(RoomAge)0;g.tone=.5;
 [branch]if(kind.away>.5)return g;
 bool grown=kind.theme==RoomJungle,stone=kind.theme==RoomTemple || kind.theme==RoomCobra;
 float2 m=room*float2(1,1.2)+kind.shift;                         // square pixels
 float cloud=roomClouds(m*.026+3.7,4);
 g.fine=roomClouds(m*.23+11.,3);
 // The floor's edge is where nobody sweeps.
 float2 inner=min(kind.local,float2(480,199)-kind.local);
 float edge=exp(-max(min(inner.x,inner.y),0)*.11);
 [branch]if(grown || stone){
  // Leaves, mud and cut stone: grain and moss, nothing of the machine shop.
  g.grain=roomNoise(m*2.3)*.55+roomNoise(m*5.1)*.45;
  g.grime=saturate(smoothstep(.40,.78,cloud*.7+g.fine*.4)*.8+edge*.6);
  if(stone){
   float2 hit=roomPocks(m,7.,smoothstep(.54,.70,roomClouds(m*.055+83.,2))*.26);g.hole=hit.x;g.rim=hit.y;
   g.cut=roomScratch(m+9.1,19.,.30,.30);
   g.worn=smoothstep(.48,.66,roomClouds(m*.09+57.,3));
  }
  return g;
 }
 bool clean=kind.theme==RoomStage || kind.theme==RoomDome;       // the broadcast sets are looked after
 // Dirt: broad soft clouds and everything that collects along the walls.
 g.grime=smoothstep(.40,.86,cloud*.80+g.fine*.25)*.62;
 g.grime=saturate(g.grime+edge*(.35+.5*g.fine))*(clean?.55:1);
 // More scratches in the lanes people take; rolled steel; gunfire in clusters.
 float lane=smoothstep(.35,.7,roomClouds(m*.021+31.,3));
 g.cut=max(roomScratch(m,9.,.50*lane+.12,.24),roomScratch(m+41.7,23.,.45,.22)*.9);
 float2 along=m;float laid=kind.plates;
 if(laid>.5){
  // Steel plates, ten across and five deep, each rolled its own way, bolted down along the seams.
  // The front row runs on to the wall and is four pixels deeper.
  float2 size=float2(48,39),cell=min(floor(kind.local/size),float2(9,4)),q=kind.local-cell*size;
  if(cell.y>3.5)size.y=43;
  float2 far=min(q,size-q)*float2(1,1.2);
  g.tone=roomHash(cell+kind.shift.x*.37);if(roomHash(cell+5.3)>.5)along=m.yx;
  g.seam=saturate(1-abs(min(far.x,far.y)-.15)/.42);
  float2 bolt=float2(far.x-2.6,frac(q.y*1.2/9.36+.5)*9.36-4.68),head=float2(far.y-2.6,frac(q.x/9.6+.5)*9.6-4.8);
  float d=min(length(bolt)+step(far.y,2.)*9,length(head)+step(far.x,2.)*9);
  g.rim=max(g.rim,saturate((.92-d)*2.6)*.85);
 }
 g.grain=roomNoise(along*float2(1.1,7.5))*.6+roomNoise(along*float2(2.3,15.))*.4;
 g.worn=smoothstep(.28,.60,roomClouds(m*.33+19.,3));
 float2 hit=roomPocks(m,4.6,.13*smoothstep(.53,.68,roomClouds(m*.060+83.,2)));g.hole=hit.x;g.rim=max(g.rim,hit.y);
 g.rust=smoothstep(.56,.78,roomClouds(m*.085+57.,4))*(clean?.35:1);
 // Old blood: brown and soaked in.
 g.old=smoothstep(.66,.78,roomClouds(m*.062+140.,4)*.86+g.fine*.14)*smoothstep(.30,.62,roomClouds(m*.9+3.,2))*(clean?.5:1);
 // Chequer plate, on some of the plates only.
 float2 u=m/2.7,cell=floor(u),q=u-cell-.5;float turn=frac((cell.x+cell.y)*.5)>.25?1:-1;
 q=float2(q.x+q.y*turn,q.y-q.x*turn)*.7071;
 g.tread=laid<.5 || frac(g.tone*7.3)>.45?saturate(1.25-dot(q*q,float2(9.,70.))):0;
 return g;
}
RoomSurf roomSurface(float2 at,RoomKind kind,RoomAge g){
 RoomSurf s=(RoomSurf)0;float3 wide;
 float3 a=roomEnlarge(at,wide);float y=roomLuma(a);
 float3 lin=roomLinear(a);float bright=roomLuma(lin);
 [branch]if(kind.away>.5){s.colour=lin;s.height=y;s.gloss=0;s.lamp=0;return s;}
 // What is painted, against the ridges and grooves drawn into it.
 float ridge=y-roomLuma(wide),joint=saturate(-ridge*7);
 float sat=max(a.r,max(a.g,a.b))-min(a.r,min(a.g,a.b));
 float lamp=roomLamp(a,kind);s.lamp=lamp;
 [branch]if(kind.theme==RoomJungle || kind.theme==RoomTemple || kind.theme==RoomCobra){
  bool stone=kind.theme!=RoomJungle;
  float3 c=lin*(1+(g.grain-.5)*(stone?.34:.26))*(1+(g.fine-.5)*.30)*lerp(1,stone?.60:.70,g.grime*.8);
  c*=1-joint*(stone?.45:.25);
  c=lerp(c,bright*float3(.62,.80,.30)+float3(.002,.004,.001),joint*g.worn*.55);
  c*=(1-g.hole*.65)*(1-g.cut*.55);c+=g.rim*bright*.30;
  s.colour=max(lerp(c,lin,lamp),0);
  s.height=y*(stone?1.1:.9)+((g.grain-.5)*(stone?.055:.040)-g.hole*.14-g.cut*.10)*(1-lamp);
  s.gloss=stone?.10+.16*(1-g.grime):.10;
  return s;
 }
 // Raised edges are rubbed to bare metal, grease settles in the joints, rust follows it.
 float worn=saturate(ridge*7)*g.worn;
 float plain=1-smoothstep(.015,.05,roomGuide.SampleLevel(roomSampler,at/roomPage,0).w);
 float tread=g.tread*plain*(1-.6*g.grime),seam=g.seam*plain,bolt=kind.plates*plain;
 float rim=g.rim*lerp(1,plain,kind.plates);
 float3 bare=float3(.96,.98,1.04)*(bright*1.25+.035);
 float vivid=smoothstep(.12,.34,sat);                             // coloured paint keeps its colour
 float3 c=lerp(lerp(lin,bright.xxx,.22*(1-vivid)),bare,saturate(worn*.85+g.cut*lerp(.30,.16,vivid)));
 c*=(1+(g.grain-.5)*.24)*(1+(g.tone-.5)*.22*bolt)*lerp(1,.50,g.grime*.85)*(1-joint*.35)*(1+tread*.10);
 float rust=saturate(g.rust*saturate(joint*1.5+seam*.7-.10+g.grime*.25)*(1-saturate(sat*1.6)));
 c=lerp(c,float3(.150,.056,.020)*(.12+y*1.8)*(.6+.8*g.fine),rust*.70);
 c=lerp(c,float3(.026,.0085,.0065)*(.55+y*1.6),g.old*.50);      // never bright enough to pass for fresh blood
 c+=g.cut*(.008+.10*bright)*(1-vivid*.6);
 c*=(1-g.hole*.80)*(1-seam*.78);c+=rim*(.012+.20*bright)*(1-g.grime*.5);
 s.colour=max(lerp(c,lin,lamp),0);
 s.height=y+(g.grain*.028-g.cut*.05-g.hole*.15+rim*.050+tread*.055-seam*.13)*(1-lamp);
 s.gloss=lerp(.60,.16,g.grime)*(.7+.6*g.grain)*(1-rust)*(1-g.old*.5)*(1-seam*.7);
 return s;
}
