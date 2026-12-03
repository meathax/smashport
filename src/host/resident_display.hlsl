Texture2D<uint> image:register(t0);Texture2D<float4> overlay:register(t1);Texture2D<float4> filteredImage:register(t2);
Texture2D<uint> arcadePixels:register(t3);Texture2D<uint> protectionMap:register(t4);
SamplerState linearSampler:register(s0);
// Uncapped smooth motion (gpu_resident.cpp): the composed page without world
// sprites, their per-pixel object tags, nearby moving tags and object motion.
Texture2D<uint> backImage:register(t6);Texture2D<uint> motionTag:register(t7);
Texture2D<uint4> motionNear:register(t8);StructuredBuffer<float4> motionVector:register(t9);
// motion.x: 1 - phase of this video frame; motion.y: 1 when the motion
// layer describes this picture.
cbuffer Display:register(b1){float sw,sh,dw,dh;uint mode;float glow,sharpen,curvature;float2 pan,motion;
 float hitFlash,vignette,chromatic,padding2;uint sourceMode;float3 padding3;};
struct V{float4 p:SV_Position;float2 uv:TEXCOORD0;};
V vs(uint i:SV_VertexID){V v;v.uv=float2((i<<1)&2,i&2);v.p=float4(v.uv*float2(2,-2)+float2(-1,1),0,1);return v;}
float3 unpack(uint c){return float3((c>>16)&255,(c>>8)&255,c&255)/255.;}
float3 pixelOf(Texture2D<uint> layer,int2 xy){return unpack(layer.Load(int3(clamp(xy,int2(0,0),int2(sw-1,sh-1)),0)));}
float3 sampleLayer(Texture2D<uint> layer,float2 uv){
 float2 xy=uv*float2(sw,sh)-.5;
 if(mode==0||mode==4||mode>=5)return pixelOf(layer,int2(floor(xy+.5)));
 if(mode==2||mode==3){float2 scale=max(1,floor(float2(dw/sw,dh/sh)));float2 q=uv*float2(sw,sh)*scale-.5;float2 base=floor(q),f=frac(q);
  int2 a=int2(floor(base/scale)),b=int2(floor((base+1)/scale));return lerp(lerp(pixelOf(layer,a),pixelOf(layer,int2(b.x,a.y)),f.x),lerp(pixelOf(layer,int2(a.x,b.y)),pixelOf(layer,b),f.x),f.y);}
 int2 p=int2(floor(xy));float2 f=frac(xy);
 return lerp(lerp(pixelOf(layer,p),pixelOf(layer,p+int2(1,0)),f.x),lerp(pixelOf(layer,p+int2(0,1)),pixelOf(layer,p+1),f.x),f.y);
}
// Tag-aware sprite sample: in bilinear/sharp-bilinear modes, clamp neighbour taps
// to pixels belonging to the same moving sprite so old background never bleeds in.
float3 spriteTap(int2 p,uint tag,int2 fallback){
 int2 c=clamp(p,int2(0,0),int2(sw-1,sh-1));
 return pixelOf(image,motionTag.Load(int3(c,0))==tag?c:fallback);
}
float3 sampleSpriteLayer(float2 uv,uint tag,int2 fallback){
 if(mode==0||mode==4||mode>=5)return pixelOf(image,fallback);
 if(mode==2||mode==3){float2 scale=max(1,floor(float2(dw/sw,dh/sh)));float2 q=uv*float2(sw,sh)*scale-.5;float2 base=floor(q),f=frac(q);
  int2 a=int2(floor(base/scale)),b=int2(floor((base+1)/scale));
  return lerp(lerp(spriteTap(a,tag,fallback),spriteTap(int2(b.x,a.y),tag,fallback),f.x),
              lerp(spriteTap(int2(a.x,b.y),tag,fallback),spriteTap(b,tag,fallback),f.x),f.y);}
 float2 xy=uv*float2(sw,sh)-.5;int2 p=int2(floor(xy));float2 f=frac(xy);
 return lerp(lerp(spriteTap(p,tag,fallback),spriteTap(p+int2(1,0),tag,fallback),f.x),
             lerp(spriteTap(p+int2(0,1),tag,fallback),spriteTap(p+1,tag,fallback),f.x),f.y);
}
// Each moving world sprite glides from its previous picture to this one over
// the video frames a picture lasts ({dx,dy,frames,age}): it still lags by
// step * (1 - (age + phase) / frames). A nearby candidate whose tag is found
// at the lagged source position wins; pixels a sprite has since left show
// the page without sprites.
float3 sampleMoving(float2 uv){
 if(motion.y<.5)return sampleLayer(image,uv);
 float2 xy=uv*float2(sw,sh);
 int2 p=clamp(int2(floor(xy)),int2(0,0),int2(sw-1,sh-1));
 uint4 k=motionNear.Load(int3(p,0));
 uint c[8]={k.x&65535,k.x>>16,k.y&65535,k.y>>16,k.z&65535,k.z>>16,k.w&65535,k.w>>16};
 [unroll]for(int i=0;i<8;i++){
  if(c[i]==0)break;
  float4 v=motionVector[c[i]];
  float2 s=xy+v.xy*saturate(1-(v.w+1-motion.x)/max(v.z,1));
  int2 q=int2(floor(s));
  if(all(q>=0) && all(q<int2(sw,sh)) && motionTag.Load(int3(q,0))==c[i])return sampleSpriteLayer(s/float2(sw,sh),c[i],q);
 }
 if(motionTag.Load(int3(p,0))!=0)return sampleLayer(backImage,uv);
 return sampleLayer(image,uv);
}
float3 sampleStill(float2 uv){
 if(mode==9)return filteredImage.Load(int3(clamp(int2(uv*float2(sw,sh)),int2(0,0),int2(sw-1,sh-1)),0)).rgb;
 if(mode==8)return filteredImage.SampleLevel(linearSampler,uv,0).rgb;
 return sampleLayer(image,uv);
}
float3 sampleImage(float2 uv){
 if(mode>=8)return sampleStill(uv);
 return sampleMoving(uv);
}
bool protectedPixel(float2 uv){
 int2 p=clamp(int2(uv*float2(sw,sh)),int2(0,0),int2(sw-1,sh-1));
 if((protectionMap.Load(int3(p,0))&8)!=0)return true;
 if(sourceMode==0)return false;
 if(sourceMode==2){p.x-=68;if(p.x<0||p.x>=410)return false;}
 return (arcadePixels.Load(int3(p,0))&4096)!=0;
}
// Output-resolution blast fire. The composite tags flame pixels with a heat
// byte; here the flame is rebuilt from smooth (bilinear) colour and heat with
// sub-pixel, rising turbulence, so explosions boil at display resolution
// instead of showing 4x4 source blocks. padding2 is the effect clock (frames;
// negative = off). Untagged pixels, so players, enemies and HUD, are untouched.
float dHash(float2 p){return frac(sin(dot(p,float2(127.1,311.7)))*43758.5453);}
float dNoise(float2 p){float2 i=floor(p),f=frac(p);f=f*f*(3-2*f);
 return lerp(lerp(dHash(i),dHash(i+float2(1,0)),f.x),lerp(dHash(i+float2(0,1)),dHash(i+1),f.x),f.y);}
float dFbm(float2 p){float a=.5,s=0;[unroll]for(int i=0;i<4;i++){s+=a*dNoise(p);p=p*2.07+float2(17.1,9.3);a*=.48;}return s/.92;}
float3 hiresFire(float3 rgb,float2 uv,bool sprite){
 float2 xy=uv*float2(sw,sh);int2 c=int2(floor(xy));
 // Heat-weighted flame colour and a dilated heat field from the 3x3 source
 // neighbourhood, so the flame edge is soft and licks past the block outline.
 float H=0,wsum=0;float3 col=0;bool own=false;
 [unroll]for(int j=-1;j<=1;j++)[unroll]for(int i=-1;i<=1;i++){
  int2 q=clamp(c+int2(i,j),int2(0,0),int2(sw-1,sh-1));uint t=image.Load(int3(q,0));
  float h=float(t>>24)/255.;if(h==0)continue;
  own=own||(i==0&&j==0);
  float w=saturate(1-length(xy-(float2(q)+.5))/1.75);w=w*w*(3-2*w);
  H=max(H,h*w);col+=unpack(t)*h*w;wsum+=h*w;
 }
 if(wsum<=0)return rgb;
 // Untagged sprite pixels stay exact, except the blast's own dark ember rim.
 float l0=dot(rgb,float3(.299,.587,.114));
 if(sprite && !own && !(l0<.22 && rgb.r>=rgb.g && rgb.r+.02>=rgb.b))return rgb;
 col/=wsum;
 float time=padding2;
 float2 q=xy*.75;
 // Domain-warped, rising flow: big rolling lobes with flame tongues inside.
 float2 warp=float2(dFbm(q*.45+float2(0,time*.04)),dFbm(q*.45+float2(5.2,1.3+time*.035)))-.5;
 float n=smoothstep(.2,.85,dFbm(q+warp*1.8+float2(0,time*.12)));
 float ridge=1-abs(2*dFbm(q*1.7+warp*2.5+float2(0,time*.21))-1);ridge*=ridge;ridge*=ridge;
 float alpha=smoothstep(.1,.45,H+(n-.5)*.35);
 float lum=dot(col,float3(.299,.587,.114));
 float hot=saturate(lum*2.2-1.1);
 float3 fire=col*(1+(n-.5)*lerp(.45,.95,saturate(lum*2.5))*(1-hot*.7)); // smoke keeps soft texture, flame boils
 fire=lerp(fire,col*float3(1,.72,.38),saturate(.55-n)*hot*.8);          // cooler wisps in the white core go orange, never grey
 fire+=normalize(col+.001)*ridge*H*(.45+lum)*.8*saturate(lum*3-.35); // flame tongues only in flame, not in smoke
 fire=lerp(fire,float3(1,.97,.9)*max(lum,.85),saturate((n-.8)*3.5)*H*saturate(lum*1.6-.4)); // white-hot pockets
 fire*=1-(1-H)*saturate(.55-n)*.8*saturate(1.4-lum*1.8);     // sooty edge where it cools (never inside the flash)
 return lerp(rgb,fire,alpha);
}
float4 ps(V v):SV_Target{
 float2 baseUv=v.uv;if(mode>=4&&curvature>0){float2 p=baseUv*2-1;p*=1+curvature*.04*dot(p,p);baseUv=p*.5+.5;if(any(baseUv<0)||any(baseUv>1))return float4(0,0,0,1);}
 float2 uv=saturate(baseUv+pan/float2(sw,sh));
 // The HUD is screen-fixed: its rows are marked 8 (widgets) / 32 (score panel)
 // in the protection map, so pin those pixels to the unshifted sample and let
 // only the world pan.
 int2 hp=clamp(int2(baseUv*float2(sw,sh)),int2(0,0),int2(sw-1,sh-1));
 bool hud=(protectionMap.Load(int3(hp,0))&40)!=0;
 float2 suv=hud?baseUv:uv;
 // Protect the pixel actually displayed here, after the tube warp.
 bool protect=protectedPixel(suv);
 float3 rgb=sampleImage(suv);
 if(!hud && padding2>=0 && mode!=8)rgb=hiresFire(rgb,suv,protect);
 if(!protect && chromatic>0){
  float edge=smoothstep(.26,.70,length(v.uv-.5));
  float shift=chromatic*1.45*edge/max(sw,1);
  rgb.r=sampleImage(saturate(suv+float2(shift,0))).r;
  rgb.b=sampleImage(saturate(suv-float2(shift,0))).b;
 }
 if(mode>=4&&mode<=7){
  float3 neighbors=(sampleImage(suv+float2(1/sw,0))+sampleImage(suv-float2(1/sw,0))+sampleImage(suv+float2(0,1/sh))+sampleImage(suv-float2(0,1/sh)))*.25;
  rgb=saturate(rgb+(rgb-neighbors)*sharpen*.2);
  if(glow>0){float3 bloom=0;[loop]for(int y=-2;y<=2;y++)[loop]for(int x=-2;x<=2;x++){float3 c=sampleImage(suv+float2(x/sw,y/sh));bloom+=max(0,c-.55);}rgb+=bloom*glow*.018;}
 }
 // Scanlines follow source lines; fade them when there are too few output rows
 // per line to resolve the profile. The phosphor triplet widens with resolution.
 if(mode==3){float depth=.45*saturate((dh/sh-1.5)/1.5);float scan=1-depth*(1-sin(3.14159265*frac(uv.y*sh)));int phosphor=int(v.p.x/max(1.,round(dh/1080.)))%3;rgb*=scan*float3(phosphor==0?1:.8,phosphor==1?1:.8,phosphor==2?1:.8);}
 float edgeDistance=min(min(v.uv.x,v.uv.y),min(1-v.uv.x,1-v.uv.y));
 if(!protect){
  rgb*=1-vignette*.42*(1-smoothstep(0,.24,edgeDistance));
  rgb=lerp(rgb,float3(1,.96,.82),hitFlash*.22);
 }
 return float4(saturate(rgb),1);
}
// Whole-overlay opacity (main-menu idle fade); 1 = as drawn.
cbuffer OverlayFade:register(b4){float overlayAlpha;float3 overlayPad;};
float4 overlayPS(V v):SV_Target {float3 c=overlay.Load(int3(int2(v.p.xy),0)).rgb;if(all(abs(c-float3(1,0,1))<.001))discard;if(all(abs(c-float3(1,0,128./255.))<.002))return float4(.012,.02,.035,.64*overlayAlpha);return float4(c,overlayAlpha);}
// ---- Room-clear replay window: a hard sci-fi tape deck over the paused game.
// Clean picture (no VCR tracking/scanline/chroma effects): tube bow, grade,
// grain and a faint holo grid in a glowing bezel.
Texture2DArray<float4> replayFrames:register(t5);
cbuffer Replay:register(b5){float4 rRect;float4 rCrop;float rA,rB,rMix,rOpen;float rTime,rDim,rSlow,rCalm;float4 rSize;float4 rFx;};
float rHash(float2 p){return frac(sin(dot(p,float2(12.9898,78.233)))*43758.5453);}
float3 rTap(float2 uv){
 uv=lerp(rCrop.xy,rCrop.zw,saturate(uv));
 float3 a=replayFrames.SampleLevel(linearSampler,float3(uv,rA),0).rgb,b=replayFrames.SampleLevel(linearSampler,float3(uv,rB),0).rgb;
 return lerp(a,b,rMix);
}
float4 replayPS(V v):SV_Target{
 float2 p=v.p.xy;float o=saturate(rOpen),calm=rCalm,t=rTime;
 // Power-on: a bright line spreads across, then opens to the picture (reverse on close).
 float ex=1-pow(1-saturate(o*2.2),3),ey=saturate(o*1.6-.35);ey=ey*ey*(3-2*ey);
 float2 c=rRect.xy+rRect.zw*.5,hs=rRect.zw*.5*float2(ex,max(ey,1.5/max(rRect.w,1)));
 float2 d=p-c,outside=abs(d)-hs;float edge=max(outside.x,outside.y);
 float back=rDim*smoothstep(0,.5,o)*.72;
 float border=max(2.,rRect.z*.004);
 if(edge>border+22)return float4(.004,.010,.018,back);
 if(edge>0){
  if(edge<=border){
   float3 frame=float3(.045,.06,.075)+float3(.22,.8,1)*step(edge,1.2)*(.55+.25*sin(t*2.1)*(1-calm));
   float2 ad=abs(d);frame+=float3(.3,.9,1)*((ad.x>hs.x-20&&ad.y>hs.y-20)?.55:0); // corner brackets
   return float4(frame,max(.96*smoothstep(0,.25,o),back));
  }
  float g=exp(-(edge-border)/7.)*.4*o;float a=saturate(back+g);
  return float4(lerp(float3(.004,.010,.018),float3(.2,.78,1),g/max(a,1e-4)),a);
 }
 float2 uv=d/max(hs*2,1)+.5,cc=uv*2-1;
 uv=.5+cc*(1-.022*dot(cc,cc))*.5;                                   // gentle tube bow
 float3 col=rTap(uv);
 float fx=1-.8*rCalm;
 if(rFx.y>.001){                                                     // kill punch: split the channels
  float3 cr=rTap(uv+float2(rFx.y*.0028*fx,0)),cb=rTap(uv-float2(rFx.y*.0028*fx,0));
  col=float3(cr.r,col.g,cb.b);
 }
 col=lerp(col,col*float3(.9,1.03,1.1),.4)+float3(0,.010,.026);      // cold future grade
 col+=(rHash(p+frac(t*7.31)*317.)-.5)*.04;                          // grain
 float2 gr=frac((p-rRect.xy)/26.);col+=float3(.1,.4,.5)*(step(gr.x,.035)+step(gr.y,.035))*.014;
 col*=1-.32*pow(saturate(length(cc)*.72),2.5);                      // vignette
 col=lerp(col,float3(.95,1,1),saturate(rFx.x)*.55*fx);              // hard-cut / kill flash
 col=lerp(col,float3(.82,1,1),saturate((1-o*1.7)*1.3)*(1-.75*calm)); // power flash
 return float4(saturate(col),1);
}
