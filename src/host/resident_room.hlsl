// Full-resolution arena floor (room_layer.hpp): small passes ahead of the final picture.
//  roomGuidePS    page size: the bare drawing, which way its lines run, and its lamps
//  roomWearPS     layer size: age, dirt and gunfire; only when the camera or the room has changed
//  roomSurfacePS  layer size: paint, relief and finish; only when the drawing has changed as well
//  roomLightPS    page size: the light that falls on the room, read from the lit page against the drawing
cbuffer Room:register(b0){
 float2 roomPage,roomLayer;   // sizes in pixels
 float4 roomNow,roomThen;     // floor of this room and of the one being left (width 0: none), page pixels
 float2 roomWorld;            // page to world
 uint roomMargin,roomThemes;  // Classic's side margin; theme of this room, theme of the other << 8
 float2 roomWear,roomWearThen;// where on the endless sheet of wear each room lies
 uint roomLinearPage;float roomOn;uint roomGlides,roomUnused;
};
Texture2D<uint> pageIndex:register(t0);      // the page shown: 4096 where a figure covers the room
Texture2D<uint> bareIndex:register(t1);      // the page without its moving figures
Texture2D<uint> pens:register(t2);
Texture2D<float4> roomArt:register(t3);
Texture2D<float4> roomGuide:register(t4);
Texture2D<uint> pageLit:register(t5);
Texture2D<float4> pageHdr:register(t6);
Texture2D<float4> wearA:register(t7);Texture2D<float4> wearB:register(t8);Texture2D<float4> wearC:register(t9);
// Smooth motion: what the figures' own pixels hide of the lit page, and which pixels those are.
Texture2D<uint> figureTag:register(t10);Texture2D<uint> behindLit:register(t11);Texture2D<float4> behindHdr:register(t12);
SamplerState roomSampler:register(s0);
int2 inRoom(int2 p){return clamp(p,0,int2(roomPage)-1);}
float3 roomDrawn(int2 p){
 p=inRoom(p);p.x-=int(roomMargin);
 uint w,h;bareIndex.GetDimensions(w,h);
 if(p.x<0 || p.x>=int(w) || p.y>=int(h))return 0;
 uint c=pens[uint2(bareIndex[p]&4095u,0)];
 return float3((c>>16)&255,(c>>8)&255,c&255)/255.;
}
// The front wall (Machine::front_wall_ink) stands before the floor.
bool roomWall(int2 p){
 p-=int2(roomMargin,0);uint w,h;bareIndex.GetDimensions(w,h);
 return p.x>=0 && p.x<int(w) && p.y>=0 && p.y<int(h) && (bareIndex[p]&0x9000u)==0x8000u;
}
// A neighbour's paint. The wall is no line drawn on the floor beside it.
float3 roomBeside(int2 p,int2 o){return roomDrawn(!roomWall(p) && roomWall(p+o)?p:p+o);}
#include "room_surface.hlsli"
RoomKind roomKindAt(float2 at){
 // The same borders as the page shader's: a room keeps its look while the camera leaves it.
 bool then=roomThen.z>0 && all(at>=roomThen.xy-float2(30,44)) && all(at<roomThen.xy+roomThen.zw+float2(30,15));
 float4 f=then?roomThen:roomNow;RoomKind k;
 k.local=at-f.xy;
 k.deck=all(k.local>=0) && all(k.local<f.zw)?1:0;
 k.beyond=all(k.local>=-float2(24,45)) && all(k.local<f.zw+float2(24,8))?0:1;
 // Two pixels past the edge as well: the finished floor is read between its pixels.
 k.away=all(k.local>=-2) && all(k.local<f.zw+2)?0:1;
 k.theme=(then?roomThemes>>8:roomThemes)&255u;
 k.plates=(roomThemes>>(then?17:16))&1u?1:0;
 k.shift=then?roomWearThen:roomWear;
 return k;
}
struct RoomFull{float4 p:SV_Position;};
RoomFull roomVS(uint i:SV_VertexID){RoomFull v;v.p=float4(float2((i<<1)&2,i&2)*float2(2,-2)+float2(-1,1),0,1);return v;}
struct RoomGuideOut{float4 art:SV_Target0;float4 lines:SV_Target1;float4 lamp:SV_Target2;};
RoomGuideOut roomGuidePS(RoomFull v){
 int2 p=int2(v.p.xy);RoomGuideOut o;
 float3 a=roomDrawn(p);
 int2 q=p-int2(roomMargin,0);uint w,h;pageIndex.GetDimensions(w,h);
 bool page=q.x>=0 && q.x<int(w) && q.y<int(h);
 o.art=float4(a,page && ((bareIndex[q]&4096u) || roomWall(p))?1:page && (pageIndex[q]&4096u)?.5:0);
 o.lines=roomLines(p);
 o.lamp=float4(roomLinear(a)*roomLamp(a,roomKindAt(v.p.xy)),0);
 return o;
}
struct RoomWearOut{float4 a:SV_Target0;float4 b:SV_Target1;float4 c:SV_Target2;};
RoomWearOut roomWearPS(RoomFull v){
 float2 at=v.p.xy/roomLayer*roomPage;
 RoomAge g=roomAge(at+roomWorld,roomKindAt(at));
 RoomWearOut o;o.a=float4(g.grime,g.fine,g.cut,g.grain);o.b=float4(g.worn,g.rust,g.old,g.hole);o.c=float4(g.rim,g.tread,g.seam,g.tone);
 return o;
}
struct RoomSurfOut{float4 base:SV_Target0;float2 finish:SV_Target1;};
RoomSurfOut roomSurfacePS(RoomFull v){
 float2 at=v.p.xy/roomLayer*roomPage;int3 here=int3(v.p.xy,0);
 float4 a=wearA.Load(here),b=wearB.Load(here),c=wearC.Load(here);
 RoomAge g;g.grime=a.x;g.fine=a.y;g.cut=a.z;g.grain=a.w;g.worn=b.x;g.rust=b.y;g.old=b.z;g.hole=b.w;g.rim=c.x;g.tread=c.y;g.seam=c.z;g.tone=c.w;
 RoomSurf s=roomSurface(at,roomKindAt(at),g);
 RoomSurfOut o;o.base=float4(s.colour,s.height);o.finish=float2(s.gloss,s.lamp);
 return o;
}
float3 litAt(int2 p,bool behind){
 if(roomLinearPage)return max((behind?behindHdr.Load(int3(p,0)):pageHdr.Load(int3(p,0))).rgb,0);
 uint c=behind?behindLit.Load(int3(p,0)):pageLit.Load(int3(p,0));
 return roomLinear(float3((c>>16)&255,(c>>8)&255,c&255)/255.);
}
// The ratio leans on overall brightness as well: a channel that the paint hardly has says little about the light.
float3 roomRatio(float3 lit,float3 art){return (lit+roomLuma(lit)*.35+.0015)/(art+roomLuma(art)*.35+.0015);}
// Lit page over drawing, averaged over the neighbours that agree with one another: numbers, sparks and marks drawn on the
// page are not light, and must not smear into it. Multiplied by how much of the room was in sight (alpha).
float4 roomLightPS(RoomFull v):SV_Target{
 int2 p=int2(v.p.xy);
 float3 lit=0,art=0;float seen=0;float3 l[25],a[25];float w[25];
 [unroll]for(int n=0;n<25;++n){
  int2 o=int2(n%5-2,n/5-2),q=inRoom(p+o);float4 t=roomArt.Load(int3(q,0));
  bool behind=roomGlides && figureTag.Load(int3(q,0))!=0;
  w[n]=t.a>.75 || (t.a>.25 && !behind)?0:exp(-dot(float2(o),float2(o))*.42);
  l[n]=litAt(q,behind);a[n]=roomLinear(t.rgb);
  lit+=l[n]*w[n];art+=a[n]*w[n];seen+=w[n];
 }
 if(seen<.01)return 0;                                          // deep inside a figure: nothing of the room to go by
 lit/=seen;art/=seen;float3 first=roomRatio(lit,art);lit=art=0;float sure=0;
 [unroll]for(int m=0;m<25;++m){
  float3 off=abs(sqrt(l[m])-sqrt(a[m]*first));
  float k=w[m]/(1+dot(off,off)*900);
  lit+=l[m]*k;art+=a[m]*k;sure+=k;
 }
 seen=saturate(seen*2);
 return float4(min(roomRatio(lit/sure,art/sure),60)*seen,seen);
}
