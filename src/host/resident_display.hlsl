Texture2D<uint> image:register(t0);Texture2D<float4> overlay:register(t1);Texture2D<float4> filteredImage:register(t2);
Texture2D<uint> arcadePixels:register(t3);Texture2D<uint> protectionMap:register(t4);
SamplerState linearSampler:register(s0);
// Uncapped smooth motion (gpu_resident.cpp): the composed page without world
// sprites, their per-pixel object tags, nearby moving tags and object motion.
Texture2D<uint> backImage:register(t6);Texture2D<uint> motionTag:register(t7);
Texture2D<uint4> motionNear:register(t8);StructuredBuffer<float4> motionVector:register(t9);
// Linear HDR composite outputs, multi-mip Dual-Kawase bloom, and 2x denoised DXR light.
Texture2D<float4> hdrImage:register(t10);Texture2D<float4> hdrBackImage:register(t11);
Texture2D<float4> bloomTex:register(t12);Texture2D<float4> dxrHiLight:register(t13);
// Display-resolution PBR specular, surface micro-normals/roughness, anamorphic lens
// streaks, low-mip luminance for bounded eye adaptation, and DXR volumetric shafts.
Texture2D<float4> dxrHiSpec:register(t16);Texture2D<float4> displaySurface:register(t17);
Texture2D<float4> anamorphicTex:register(t18);Texture2D<float4> bloomLowTex:register(t19);
Texture2D<float4> dxrVolTex:register(t20);
// Premultiplied display-space layers keep bloom from expanding bright flecks.
Texture2D<float4> particleDetail:register(t21);
Texture2D<float4> particleMist:register(t22);
// Two player colours across, three marker styles down. Premultiplied BGRA.
Texture2D<float4> markerAtlas:register(t23);
// Full-resolution effects (fx_layers.hpp): airborne layers under and over the figures, and the room's stain film.
#include "fx_common.hlsli"
Texture2D<float4> fxUnder:register(t24);Texture2D<float4> fxOver:register(t25);
Texture2D<float4> filmSolids:register(t26);Texture2D<float4> filmFluids:register(t27);Texture2D<float2> filmFresh:register(t28);
Texture2D<float4> filmGround:register(t29);
Texture2D<float4> fxFire:register(t35);                       // fire and smoke over the figures
// Full-resolution arena floor (room_layer.hpp).
Texture2D<float4> roomBase:register(t30);Texture2D<float2> roomFinish:register(t31);Texture2D<float4> roomLight:register(t32);
Texture2D<float4> roomArt:register(t33);Texture2D<float4> roomLamps:register(t34);
cbuffer Room:register(b10){
 float2 roomPage,roomLayer;float4 roomNow,roomThen;float2 roomWorld;uint roomMargin,roomThemes;
 float2 roomWear,roomWearThen;uint roomLinearPage;float roomOn;uint roomGlides,roomUnused;
};
// motion.x: 1 - phase of this video frame; motion.y: 1 when the motion
// layer describes this picture.
cbuffer Display:register(b1){float sw,sh,dw,dh;uint mode;float glow,sharpen,curvature;float2 pan,motion;
 float hitFlash,vignette,chromatic,padding2;uint sourceMode;float hdrOn,bloomStrength,hiResDxr;
 float zoom,volSmoothScale,testGraphics,panActive;
 float4 heroRect[2];float4 heroLight;};   // hero rig: per-player search rect (x0,y0,x1,y1), (strength, floor centre x, floor half width)
cbuffer DisplayFx:register(b8){
 uint waveCount,beamCount;float anamorphicStrength,eyeExposure;
 float4 waves[8];       // xy = center (sw/sh px), z = radius (px), w = strength (0..1)
 float4 beamStart[16];  // xy = start (sw/sh px), zw = end (sw/sh px)
 float4 beamColor[16];  // rgb = linear color, a = half-width (px)
 // Next-gen SDR post-processing controls (0..1 normalized per toggle/level):
 // postOptics:    x = prismatic waves, y = 4K thermal heat-haze, z = GPU particle mix, w = reserved
 // postTemporal:  x/y = unused (reserved), z = blast radial blur, w = radial pulse (0..1)
 // postBroadcast: x = EMP broadcast glitch, y = filmic halation, z = broadcast grain, w = room broadcast grade
 // postMood:      x = MoodTheme index (0..11), y = post clock (seconds), z = blue-noise dither on, w = EMP pulse (0..1)
 float4 postOptics;
 float4 postTemporal;
 float4 postBroadcast;
 float4 postMood;
 // Players 1 and 2, then the six companion bodies (AI companions, players 3 and 4). Only the pixel rim uses more than two.
 float4 footMarker[8]; // xy = tile origin or foot, z = style, w = opacity or palette bank
 float4 rimShift[8]; // xy = subframe offset, z = rim opacity
 uint4 rimInk[8]; // colours of a rim: lit top, inner band, outer band, dark corner (player_markers.hpp)
};
struct V{float4 p:SV_Position;float2 uv:TEXCOORD0;};
V vs(uint i:SV_VertexID){V v;v.uv=float2((i<<1)&2,i&2);v.p=float4(v.uv*float2(2,-2)+float2(-1,1),0,1);return v;}
float3 unpack(uint c){return float3((c>>16)&255,(c>>8)&255,c&255)/255.;}
float3 linearToSrgb(float3 c){c=max(c,0);return lerp(c*12.92,1.055*pow(c,1./2.4)-.055,step(.0031308,c));}
float3 pbrNeutralTonemap(float3 color){
 const float startCompression=0.78,desaturation=0.11;
 color=max(color,0);
 float peak=max(color.r,max(color.g,color.b));
 if(peak<startCompression)return color;
 const float d=1.0-startCompression;
 float newPeak=1.0-d*d/(peak+d-startCompression);
 color*=newPeak/peak;
 float g=1.0-1.0/(desaturation*(peak-newPeak)+1.0);
 return lerp(color,newPeak.xxx,g);
}
float3 pixelOf(Texture2D<uint> layer,int2 xy){return unpack(layer.Load(int3(clamp(xy,int2(0,0),int2(sw-1,sh-1)),0)));}
float3 hdrPixelOf(Texture2D<float4> layer,int2 xy){return layer.Load(int3(clamp(xy,int2(0,0),int2(sw-1,sh-1)),0)).rgb;}
float2 sharpFilter(float2 uv,out int2 a,out int2 b){
 float2 tex=uv*float2(sw,sh);
 float2 fl=floor(tex+.5);
 float2 fr=tex-fl;
 float2 fw=float2(sw/max(dw,1.),sh/max(dh,1.))/max(1.+zoom,1.);
 float2 w=saturate(fr/max(fw,1e-4)+.5);
 a=int2(fl)-1;b=int2(fl);
 return w;
}
float3 sampleLayer(Texture2D<uint> layer,float2 uv){
 float2 xy=uv*float2(sw,sh)-.5;
 if(mode==0||mode==4||mode>=5){
  if(panActive>.5 && (dw>sw || dh>sh)){int2 a,b;float2 f=sharpFilter(uv,a,b);
   return lerp(lerp(pixelOf(layer,a),pixelOf(layer,int2(b.x,a.y)),f.x),lerp(pixelOf(layer,int2(a.x,b.y)),pixelOf(layer,b),f.x),f.y);}
  return pixelOf(layer,int2(floor(xy+.5)));
 }
 if(mode==2||mode==3){int2 a,b;float2 f=sharpFilter(uv,a,b);
  return lerp(lerp(pixelOf(layer,a),pixelOf(layer,int2(b.x,a.y)),f.x),lerp(pixelOf(layer,int2(a.x,b.y)),pixelOf(layer,b),f.x),f.y);}
 int2 p=int2(floor(xy));float2 f=frac(xy);
 return lerp(lerp(pixelOf(layer,p),pixelOf(layer,p+int2(1,0)),f.x),lerp(pixelOf(layer,p+int2(0,1)),pixelOf(layer,p+1),f.x),f.y);
}
float3 sampleHdrLayer(Texture2D<float4> layer,float2 uv){
 float2 xy=uv*float2(sw,sh)-.5;
 if(mode==0||mode==4||mode>=5){
  if(panActive>.5 && (dw>sw || dh>sh)){int2 a,b;float2 f=sharpFilter(uv,a,b);
   return lerp(lerp(hdrPixelOf(layer,a),hdrPixelOf(layer,int2(b.x,a.y)),f.x),lerp(hdrPixelOf(layer,int2(a.x,b.y)),hdrPixelOf(layer,b),f.x),f.y);}
  return hdrPixelOf(layer,int2(floor(xy+.5)));
 }
 if(mode==2||mode==3){int2 a,b;float2 f=sharpFilter(uv,a,b);
  return lerp(lerp(hdrPixelOf(layer,a),hdrPixelOf(layer,int2(b.x,a.y)),f.x),lerp(hdrPixelOf(layer,int2(a.x,b.y)),hdrPixelOf(layer,b),f.x),f.y);}
 int2 p=int2(floor(xy));float2 f=frac(xy);
 return lerp(lerp(hdrPixelOf(layer,p),hdrPixelOf(layer,p+int2(1,0)),f.x),lerp(hdrPixelOf(layer,p+int2(0,1)),hdrPixelOf(layer,p+1),f.x),f.y);
}
float3 spriteTap(int2 p,uint tag,int2 fallback){
 int2 c=clamp(p,int2(0,0),int2(sw-1,sh-1));
 return pixelOf(image,motionTag.Load(int3(c,0))==tag?c:fallback);
}
float3 hdrSpriteTap(int2 p,uint tag,int2 fallback){
 int2 c=clamp(p,int2(0,0),int2(sw-1,sh-1));
 return hdrPixelOf(hdrImage,motionTag.Load(int3(c,0))==tag?c:fallback);
}
float3 sampleSpriteLayer(float2 uv,uint tag,int2 fallback){
 if(mode==0||mode==4||mode>=5){
  if((panActive>.5 || any(abs(motionVector[tag*2].xy)>0)) && (dw>sw || dh>sh)){int2 a,b;float2 f=sharpFilter(uv,a,b);
   return lerp(lerp(spriteTap(a,tag,fallback),spriteTap(int2(b.x,a.y),tag,fallback),f.x),
               lerp(spriteTap(int2(a.x,b.y),tag,fallback),spriteTap(b,tag,fallback),f.x),f.y);}
  return pixelOf(image,fallback);
 }
 if(mode==2||mode==3){int2 a,b;float2 f=sharpFilter(uv,a,b);
  return lerp(lerp(spriteTap(a,tag,fallback),spriteTap(int2(b.x,a.y),tag,fallback),f.x),
              lerp(spriteTap(int2(a.x,b.y),tag,fallback),spriteTap(b,tag,fallback),f.x),f.y);}
 float2 xy=uv*float2(sw,sh)-.5;int2 p=int2(floor(xy));float2 f=frac(xy);
 return lerp(lerp(spriteTap(p,tag,fallback),spriteTap(p+int2(1,0),tag,fallback),f.x),
             lerp(spriteTap(p+int2(0,1),tag,fallback),spriteTap(p+1,tag,fallback),f.x),f.y);
}
float3 sampleHdrSpriteLayer(float2 uv,uint tag,int2 fallback){
 if(mode==0||mode==4||mode>=5){
  if((panActive>.5 || any(abs(motionVector[tag*2].xy)>0)) && (dw>sw || dh>sh)){int2 a,b;float2 f=sharpFilter(uv,a,b);
   return lerp(lerp(hdrSpriteTap(a,tag,fallback),hdrSpriteTap(int2(b.x,a.y),tag,fallback),f.x),
               lerp(hdrSpriteTap(int2(a.x,b.y),tag,fallback),hdrSpriteTap(b,tag,fallback),f.x),f.y);}
  return hdrPixelOf(hdrImage,fallback);
 }
 if(mode==2||mode==3){int2 a,b;float2 f=sharpFilter(uv,a,b);
  return lerp(lerp(hdrSpriteTap(a,tag,fallback),hdrSpriteTap(int2(b.x,a.y),tag,fallback),f.x),
              lerp(hdrSpriteTap(int2(a.x,b.y),tag,fallback),hdrSpriteTap(b,tag,fallback),f.x),f.y);}
 float2 xy=uv*float2(sw,sh)-.5;int2 p=int2(floor(xy));float2 f=frac(xy);
 return lerp(lerp(hdrSpriteTap(p,tag,fallback),hdrSpriteTap(p+int2(1,0),tag,fallback),f.x),
             lerp(hdrSpriteTap(p+int2(0,1),tag,fallback),hdrSpriteTap(p+1,tag,fallback),f.x),f.y);
}
bool protectedPixel(float2 uv);
bool frontWallAt(float2 uv);
// The first candidate owns this pixel. A stationary turret has negative w,
// so only sprites in front of its base can glide onto the pixel. Keep the
// usual draw order between those sprites, including the player's two halves.
// Pick the frontmost (highest draw_order) moving sprite covering `uv`,
// applying exact continuous sub-pixel displacement `s = xy - err + step * rem`.
// Sets `isSprite` to the displaced sprite mask so post/DXR passes stay locked to
// the gliding silhouette with zero edge shimmer.
float3 sampleMoving(float2 uv,out bool isSprite){
 if(motion.y<.5 || frontWallAt(uv)){isSprite=protectedPixel(uv);return sampleLayer(image,uv);}
 float2 xy=uv*float2(sw,sh);
 int2 p=clamp(int2(floor(xy)),int2(0,0),int2(sw-1,sh-1));
 if(sourceMode==2 && (p.x<68 || p.x>=478)){isSprite=false;return sampleLayer(image,uv);}
 int minX=sourceMode==2?68:0,maxX=sourceMode==2?478:int(sw);
 uint4 k=motionNear.Load(int3(p,0));
 if(k.x!=0u){
  uint c[8]={k.x&65535,k.x>>16,k.y&65535,k.y>>16,k.z&65535,k.z>>16,k.w&65535,k.w>>16};
  float bestOrder=-1.,turretDepth=0.;uint bestTag=0;float2 bestS=0;int2 bestQ=0;
  [unroll]for(int i=0;i<8;i++){
   uint tag=c[i];if(tag==0)break;
   float4 v=motionVector[tag*2];
   float4 e=motionVector[tag*2+1];
   if(i==0)turretDepth=-e.w;
   else if(turretDepth>0. && e.w<=turretDepth)continue;
   float rem=saturate(1.-(v.w+1.-motion.x)/max(v.z,1.));
   float2 s=xy-e.xy+v.xy*rem;
   int2 q=int2(floor(s));
   if(q.x>=minX && q.x<maxX && q.y>=0 && q.y<int(sh) && motionTag.Load(int3(q,0))==tag && e.z>=bestOrder){
    bestOrder=e.z;bestTag=tag;bestS=s;bestQ=q;
   }
  }
  if(bestTag!=0){
   isSprite=true;
   return sampleSpriteLayer(bestS/float2(sw,sh),bestTag,bestQ);
  }
 }
 if(motionTag.Load(int3(p,0))!=0){isSprite=false;return sampleLayer(backImage,uv);}
 isSprite=protectedPixel(uv);
 return sampleLayer(image,uv);
}
float3 sampleHdrMoving(float2 uv,out bool isSprite){
 if(motion.y<.5 || frontWallAt(uv)){isSprite=protectedPixel(uv);return sampleHdrLayer(hdrImage,uv);}
 float2 xy=uv*float2(sw,sh);
 int2 p=clamp(int2(floor(xy)),int2(0,0),int2(sw-1,sh-1));
 if(sourceMode==2 && (p.x<68 || p.x>=478)){isSprite=false;return sampleHdrLayer(hdrImage,uv);}
 int minX=sourceMode==2?68:0,maxX=sourceMode==2?478:int(sw);
 uint4 k=motionNear.Load(int3(p,0));
 if(k.x!=0u){
  uint c[8]={k.x&65535,k.x>>16,k.y&65535,k.y>>16,k.z&65535,k.z>>16,k.w&65535,k.w>>16};
  float bestOrder=-1.,turretDepth=0.;uint bestTag=0;float2 bestS=0;int2 bestQ=0;
  [unroll]for(int i=0;i<8;i++){
   uint tag=c[i];if(tag==0)break;
   float4 v=motionVector[tag*2];
   float4 e=motionVector[tag*2+1];
   if(i==0)turretDepth=-e.w;
   else if(turretDepth>0. && e.w<=turretDepth)continue;
   float rem=saturate(1.-(v.w+1.-motion.x)/max(v.z,1.));
   float2 s=xy-e.xy+v.xy*rem;
   int2 q=int2(floor(s));
   if(q.x>=minX && q.x<maxX && q.y>=0 && q.y<int(sh) && motionTag.Load(int3(q,0))==tag && e.z>=bestOrder){
    bestOrder=e.z;bestTag=tag;bestS=s;bestQ=q;
   }
  }
  if(bestTag!=0){
   isSprite=true;
   return sampleHdrSpriteLayer(bestS/float2(sw,sh),bestTag,bestQ);
  }
 }
 if(motionTag.Load(int3(p,0))!=0){isSprite=false;return sampleHdrLayer(hdrBackImage,uv);}
 isSprite=protectedPixel(uv);
 return sampleHdrLayer(hdrImage,uv);
}
float3 sampleStill(float2 uv){
 if(mode==9)return filteredImage.Load(int3(clamp(int2(uv*float2(sw,sh)),int2(0,0),int2(sw-1,sh-1)),0)).rgb;
 if(mode==8)return filteredImage.SampleLevel(linearSampler,uv,0).rgb;
 return sampleLayer(image,uv);
}
float3 sampleImage(float2 uv,out bool isSprite){
 if(mode>=8){isSprite=protectedPixel(uv);return sampleStill(uv);}
 return sampleMoving(uv,isSprite);
}
float3 sampleImageOnly(float2 uv){bool dummy;return sampleImage(uv,dummy);}
float3 sampleHdrMovingOnly(float2 uv){bool dummy;return sampleHdrMoving(uv,dummy);}
bool protectedPixel(float2 uv){
 int2 p=clamp(int2(uv*float2(sw,sh)),int2(0,0),int2(sw-1,sh-1));
 if((protectionMap.Load(int3(p,0))&8)!=0)return true;
 if(sourceMode==0)return false;
 if(sourceMode==2){p.x-=68;if(p.x<0||p.x>=410)return false;}
 return (arcadePixels.Load(int3(p,0))&4096)!=0;
}
// The front wall stands before the floor and everything on it (Machine::front_wall_ink).
bool frontWallAt(float2 uv){
 if(sourceMode==0 || sourceMode==3)return false;
 int2 p=clamp(int2(floor(uv*float2(sw,sh))),int2(0,0),int2(sw-1,sh-1));
 if(sourceMode==2){p.x-=68;if(p.x<0||p.x>=410)return false;}
 return (arcadePixels.Load(int3(p,0))&0x9000u)==0x8000u;
}
float dHash(float2 p){return frac(sin(dot(p,float2(127.1,311.7)))*43758.5453);}
float dNoise(float2 p){float2 i=floor(p),f=frac(p);f=f*f*(3-2*f);
 return lerp(lerp(dHash(i),dHash(i+float2(1,0)),f.x),lerp(dHash(i+float2(0,1)),dHash(i+1),f.x),f.y);}
float dFbm(float2 p){float a=.5,s=0;[unroll]for(int i=0;i<4;i++){s+=a*dNoise(p);p=p*2.07+float2(17.1,9.3);a*=.48;}return s/.92;}
float3 hiresFire(float3 rgb,float2 uv,bool sprite,bool linearHdr){
 if(sprite)return rgb;
 float2 xy=uv*float2(sw,sh);int2 c=int2(floor(xy));
 int2 q0=clamp(c,int2(0,0),int2(sw-1,sh-1));
 float h0;float3 col0;
 if(linearHdr){
  float4 t0=hdrImage.Load(int3(q0,0));
  h0=t0.a;col0=t0.rgb;
 }else{
  uint t0=image.Load(int3(q0,0));
  h0=float(t0>>24)/255.;col0=unpack(t0);
 }
 if(h0<=0.004)return rgb;
 float w0=saturate(1-length(xy-(float2(q0)+.5))/1.75);w0=w0*w0*(3-2*w0);
 float hw0=h0*w0;
 float H=hw0,wsum=hw0;float3 col=col0*hw0;float2 heatSlope=0;
 [unroll]for(int j=-1;j<=1;j++)[unroll]for(int i=-1;i<=1;i++){
  if(i==0 && j==0)continue;
  int2 q=clamp(c+int2(i,j),int2(0,0),int2(sw-1,sh-1));
  float h;float3 tapCol;
  if(linearHdr){
   float4 t=hdrImage.Load(int3(q,0));
   h=t.a;tapCol=t.rgb;
  }else{
   uint t=image.Load(int3(q,0));
   h=float(t>>24)/255.;tapCol=unpack(t);
  }
  if(h<=0.004)continue;
  float w=saturate(1-length(xy-(float2(q)+.5))/1.75);w=w*w*(3-2*w);
  float hw=h*w;
  H=max(H,hw);col+=tapCol*hw;wsum+=hw;heatSlope+=float2(i,j)*hw;
 }
 if(wsum<=0)return rgb;
 col/=wsum;
 float time=padding2;
 // Follow the temperature gradient of the simulation instead of
 // scrolling a uniform detail texture up the screen.
 float2 q=xy*.75;
 float2 drift=float2(dFbm(xy*.19+float2(0,time*.035)),dFbm(xy*.19+float2(7,time*.047)))-.5;
 q+=drift*(.5+.8*H)+heatSlope/max(.25,wsum)*.62;
 float2 warp=float2(dFbm(q*.45+float2(0,time*.04)),dFbm(q*.45+float2(5.2,1.3+time*.035)))-.5;
 float n=smoothstep(.2,.85,dFbm(q+warp*1.8+float2(0,time*.12)));
 float ridge=1-abs(2*dFbm(q*1.7+warp*2.5+float2(0,time*.21))-1);ridge*=ridge;ridge*=ridge;
 float alpha=smoothstep(.08,.42,H+(n-.5)*.34)*smoothstep(.02,.20,H);
 float lum=dot(col,float3(.299,.587,.114));
 if(linearHdr){
  // Preserve rich saturated orange-gold HDR chroma while sculpting crisp 4K flame tongues & incandescent cores.
  float hot=saturate(lum*1.15-.60);
  float3 fire=col*(1.+(n-.50)*lerp(.62,1.08,saturate(lum*1.2))*(1.-hot*.36));
  fire*=lerp(float3(.76,.56,.42),float3(1,1,1),smoothstep(.21,.57,n));
  fire=lerp(fire,col*float3(1.04,.52,.16),saturate(.54-n)*hot*.78);
  fire+=col*float3(1.08,1.22,.82)*ridge*H*.38*saturate(lum*1.7-.25);
  float3 goldCore=lerp(col,float3(1.,.90,.58)*max(lum,1.25),.52);
  fire=lerp(fire,goldCore,saturate((n-.82)*3.8)*H*saturate(lum*1.1-.78));
  fire*=1.-(1.-H)*saturate(.54-n)*.78*saturate(1.25-lum*1.05);
  return lerp(rgb,fire,alpha);
 }
 float hot=saturate(lum*2.2-1.1);
 float3 fire=col*(1+(n-.5)*lerp(.45,.95,saturate(lum*2.5))*(1-hot*.7));
 fire=lerp(fire,col*float3(1,.72,.38),saturate(.55-n)*hot*.8);
 fire+=normalize(col+.001)*ridge*H*(.45+lum)*.8*saturate(lum*3-.35);
 fire=lerp(fire,float3(1,.97,.9)*max(lum,.85),saturate((n-.8)*3.5)*H*saturate(lum*1.6-.4));
 fire*=1-(1-H)*saturate(.55-n)*.8*saturate(1.4-lum*1.8);
 return lerp(rgb,fire,alpha);
}
float3 srgbToLinearDisp(float3 c){c=saturate(c);return lerp(c/12.92,pow((c+.055)/1.055,2.4),step(.04045,c));}
// Spatiotemporal Interleaved Gradient Noise (blue-noise spectrum) for banding-free SDR output.
float postBlueNoise(float2 pos,float frame){
 float2 q=floor(pos)+5.588238*frac(frame*0.61803398875);
 return frac(52.9829189*frac(0.06711056*q.x+0.00583715*q.y));
}
// Per-room 1990s broadcast split-tone color science driven by MoodTheme (0..11).
float3 applyRoomBroadcastGrade(float3 c,uint theme,float strength){
 float3 shTint=float3(0.95,0.98,1.06),hiTint=float3(1.05,1.01,0.95); // Steel (default TV studio)
 if(theme==1u){shTint=float3(0.92,0.98,1.10);hiTint=float3(1.10,0.95,1.06);}      // Neon
 else if(theme==2u){shTint=float3(0.88,0.94,1.12);hiTint=float3(1.00,1.04,1.08);} // Moonlit
 else if(theme==3u){shTint=float3(0.90,1.06,0.94);hiTint=float3(1.08,1.04,0.88);} // Toxic
 else if(theme==4u){shTint=float3(0.96,0.95,1.04);hiTint=float3(1.08,1.02,0.90);} // Stage
 else if(theme==5u){shTint=float3(0.88,1.04,0.98);hiTint=float3(1.08,1.02,0.90);} // Jungle
 else if(theme==6u){shTint=float3(0.94,0.92,1.02);hiTint=float3(1.10,0.98,0.86);} // Temple
 else if(theme==7u){shTint=float3(0.92,0.94,1.04);hiTint=float3(1.12,0.94,0.86);} // Mutoid
 else if(theme==8u){shTint=float3(0.90,0.96,1.06);hiTint=float3(1.10,0.96,0.90);} // Scarface
 else if(theme==9u){shTint=float3(0.92,1.04,0.96);hiTint=float3(1.08,0.98,0.88);} // Cobra
 else if(theme==10u){shTint=float3(0.94,0.94,1.08);hiTint=float3(1.10,1.00,0.92);}// Finale
 else if(theme==11u){shTint=float3(0.96,0.92,1.10);hiTint=float3(1.10,0.94,1.06);}// Dome
 float lum=dot(c,float3(0.2126,0.7152,0.0722));
 float3 graded=c*lerp(shTint,hiTint,smoothstep(0.12,0.82,lum));
 // Gentle broadcast contrast S-curve in midtones without crushing shadows or clipping highlights.
 float3 mid=lerp(graded,graded*graded*(3.0-2.0*saturate(graded)),0.08*strength);
 return lerp(c,mid,strength*0.45);
}
// 4K HDR-native Trinitron CRT pass (mode == 3): luminance-dependent electron beam
// scanlines, resolution-aware aperture grille triads with brightness compensation,
// and warm glass phosphor halation operating in linear HDR space before tonemapping.
float3 applyHdrCrt(float3 linRgb,float2 uv,float2 screenPos,bool protectedHud){
 float scaleY=dh/max(sh,1.0);
 float depth=0.52*saturate((scaleY-1.35)/1.65);
 float luma=dot(linRgb,float3(.2126,.7152,.0722));
 // Bright HDR highlights widen the vertical electron beam naturally like a real CRT.
 float phase=frac(uv.y*sh)-0.5;
 float beamSigma=lerp(0.28,0.52,saturate(luma*0.85));
 float beam=exp(-(phase*phase)/(2.0*beamSigma*beamSigma));
 float scan=lerp(1.0,lerp(1.0-depth,1.18,beam),saturate(depth*2.1));
 // Aperture grille RGB phosphor triad with energy-preserving gain.
 float pitch=max(1.0,round(dh/1080.0));
 uint phosphor=uint(floor(max(screenPos.x,0.0)/pitch))%3u;
 float grilleStrength=0.22*saturate((dw/max(sw,1.0)-1.5)/1.5);
 float3 grille=float3(phosphor==0u?1.16:1.0-grilleStrength,phosphor==1u?1.16:1.0-grilleStrength,phosphor==2u?1.16:1.0-grilleStrength);
 float3 outRgb=linRgb*scan*grille;
 // Subtle warm phosphor glass halation from the linear HDR bloom pyramid.
 if(!protectedHud && bloomStrength>0.001){
  float3 hal=bloomTex.SampleLevel(linearSampler,uv,0).rgb;
  outRgb+=hal*float3(1.18,0.70,0.38)*0.15;
 }
 return outRgb;
}
// Hero light rig, display half (compose half: resident_effects.hlsl testGfxHeroRim). The rim light
// itself lives only on the figure's own pixels. Outside the silhouette nothing is ever brightened:
// this pass only lays a soft separation shade (box distance to player-tagged native pixels,
// motion-displaced like the sprite) that cuts the figure out of bright blasts and crowds.
// Player tag bits (64 = P1, 128 = P2) of a native pixel, 0 off the figure.
uint heroTag(int2 q){
 if(q.x<0 || q.y<25 || q.x>=int(sw) || q.y>=int(sh) || sourceMode==3)return 0u;
 uint bits=protectionMap.Load(int3(q,0))&192u;
 if(bits==0u || (arcadePixels.Load(int3(q-int2(sourceMode==2?68:0,0),0))&4096u)==0u)return 0u;
 return bits;
}
float3 heroSpill(float3 rgb,float2 xy,bool onSprite){
 bool near=false;
 [unroll]for(int h=0;h<2;++h){float4 r=heroRect[h];near=near || (r.z>r.x && xy.x>=r.x && xy.x<r.z && xy.y>=r.y && xy.y<r.w);}
 if(!near)return rgb;
 int R=motion.y>.5?5:3;
 int2 c=int2(floor(xy));
 float best=64.;float2 bestV=0;uint bestPid=0u;
 [loop]for(int dy=-R;dy<=R;++dy)[loop]for(int dx=-R;dx<=R;++dx){
  int2 q=c+int2(dx,dy);
  uint bits=heroTag(q);
  if(bits==0u)continue;
  float2 centre=float2(q)+.5;
  if(motion.y>.5){
   uint tag=motionTag.Load(int3(q,0));
   if(tag!=0u){
    float4 mv=motionVector[tag*2],me=motionVector[tag*2+1];
    centre+=me.xy-mv.xy*saturate(1.-(mv.w+1.-motion.x)/max(mv.z,1.));
   }
  }
  float2 dv=xy-centre;float d=length(max(abs(dv)-.5,0.));
  if(d<best){best=d;bestV=dv;bestPid=(bits&64u)?1u:2u;}
 }
 if(bestPid==0u || best<=0. || best>=3.)return rgb;
 // A gib, shot or enemy pixel crossing the body (player pixels within 2px on opposite sides) is
 // not open space: leave it untouched instead of shading it into a hole.
 if(onSprite){
  bool l=(heroTag(c+int2(-1,0))|heroTag(c+int2(-2,0)))!=0u,r=(heroTag(c+int2(1,0))|heroTag(c+int2(2,0)))!=0u;
  bool u=(heroTag(c+int2(0,-1))|heroTag(c+int2(0,-2)))!=0u,d=(heroTag(c+int2(0,1))|heroTag(c+int2(0,2)))!=0u;
  if((l && r) || (u && d))return rgb;
 }
 float busy=smoothstep(.22,.70,dot(rgb,float3(.299,.587,.114)));
 return rgb*(1.-exp(-best*1.6)*(.08+.26*busy)*(onSprite?1.25:1.)*heroLight.x);
}
// Two bands outside the figure. Keep the white key on upward-facing
// steps. Skip checkerboard shadows and same-palette force fields (sprite bit plus bit 13).
// opacity: that of the outer bands; the one next to the figure is half as strong again, so that its colour carries.
float3 pixelRim(float3 rgb,int2 q,uint bank,uint4 ink,float opacity){
 int best=9;
 bool top=false;
 [loop]for(int y=-2;y<=2;++y)[loop]for(int x=-2;x<=2;++x){
  int2 at=q+int2(x,y);
  if(at.y<25)continue;
  uint pen=arcadePixels.Load(int3(at,0));
  if((pen&0x3fc0u)!=(4096u|bank) || (pen&63u)<=1u)continue;
  best=min(best,x*x+y*y);
  if(x==0 && y==1)top=true;
 }
 if(best>8)return rgb;
 if(top || best<=2)return lerp(rgb,unpack(top?ink.x:ink.y),min(1,opacity*1.5));
 return lerp(rgb,unpack(best<=5?ink.z:ink.w),opacity);
}
// Linear light added to a lit surface: faithful while it is dim, then it saturates towards the hot colour of flame.
float3 fxShoulder(float3 e){return e<.5?e:1-.5*exp(-(max(e,.5)-.5)*2);}
float3 fxOnto(float3 b,float4 c,float share){
 b*=1-c.a*share;
 return b+fxShoulder(c.rgb*share)*saturate(1-b);
}
// Thickness of blood (x), oil (y) and soot (z) at a film pixel; blood still on its way counts from its arrival on.
float3 fluidAt(float2 uv,float now,inout float fell){
 float4 f=filmFluids.SampleLevel(linearSampler,uv,0);
 float2 g=filmFresh.SampleLevel(linearSampler,uv,0);
 float here=g.x*saturate((now-g.y)*FxStampSpan*5);
 fell=max(fell,here>.05?g.y:f.a);
 return float3(1-(1-f.x)*(1-here),f.yz);
}
// Low, slow unevenness of a liquid's surface, so that a pool catches the lamps in patches instead of all at once.
float2 fxSwell(float2 p){
 float2 a=float2(sin(p.x*.31+p.y*.17+1.7*sin(p.y*.11)),sin(p.y*.37-p.x*.13+1.9*sin(p.x*.09+2.)));
 float2 b=float2(sin(p.x*.93-p.y*.41+a.y*1.3),sin(p.y*.87+p.x*.53+a.x*1.3));
 return a*.6+b*.4;
}
// Blood: dyes the floor where it is thin, hides it where it is deep. The surface levels itself, so only its rim is curved;
// while it is wet the lamps glance off it, and as it dries it turns brown and dull. No mirror images, no pale outlines.
float3 filmStains(float3 b,float2 at,float3 light,float show){
 float2 texel=1/fxFilm,uv=(at-fxAnchor)*fxScale*texel;
 float now=saturate((fxClock-fxLag)/FxStampSpan),fell=0,none=0;
 float wide=max(1.25,.5*fxScale*sw/dw);
 float3 mid=fluidAt(uv,now,fell);
 float3 l=fluidAt(uv-float2(texel.x*wide,0),now,none),r=fluidAt(uv+float2(texel.x*wide,0),now,none);
 float3 u=fluidAt(uv-float2(0,texel.y*wide),now,none),d=fluidAt(uv+float2(0,texel.y*wide),now,none);
 float3 t=mid*.4+(l+r+u+d)*.15;
 t*=show;
 // Red marks where the fight is now: fresh blood keeps its colour, old blood turns brown, dull and thin.
 float age=max(0,now-fell)*FxStampSpan,old=smoothstep(6,40,age);
 t.x*=1-.35*old;
 [branch]if(max(t.x,max(t.y,t.z))>.004){
  float dry=1-pow(1-saturate(age/40),2),wet=exp(-age/14);
  float4 h=1-exp(-4.2*float4(l.x+l.y,r.x+r.y,u.x+u.y,d.x+d.y));
  float2 rim=float2(h.y-h.x,h.w-h.z)/wide;
  float deep=saturate((t.x+t.y-.30)*2.2);
  float3 n=normalize(float3(-rim*1.15-fxSwell(at)*.15*deep,1));
  float3 key=float3(-.46,-.58,.673),mid2=normalize(key+float3(0,0,1));
  float relief=1+(dot(n,key)-key.z)*.42;
  float nh=saturate(dot(n,mid2));
  float sheen=pow(nh,26)*.16*wet;
  // The ceiling lamps stand nearly in the mirror angle of a level pool: its slow swell breaks them into small glints.
  float gleam=(pow(nh,220)*.45+pow(saturate(dot(n,normalize(float3(-.13,-.19,1)))),900)*deep*.55)*wet;
  // Soot first, then oil, then blood.
  b=lerp(b,b*.10+float3(.011,.009,.0075)*light,t.z*.93);
  b=b*exp(-t.y*float3(4.9,5.0,4.5))+float3(.0060,.0060,.0080)*light*saturate(t.y*2)*relief+(gleam*.62+sheen*.10)*float3(.48,.53,.65)*light*saturate(t.y*1.6);
  float depth=saturate(t.x*1.25);
  float3 body=lerp(lerp(float3(.205,.0036,.0032),float3(.055,.0011,.0012),smoothstep(0,.85,depth)),
                   lerp(float3(.036,.0115,.0090),float3(.020,.0070,.0055),smoothstep(0,.85,depth)),dry*.90);
  float hide=1-exp(-t.x*3.1);
  b=b*exp(-t.x*lerp(float3(1.8,7.8,8.2),float3(2.3,3.4,3.6),dry))+body*light*hide*relief;
  b+=(gleam*float3(.70,.46,.43)+sheen*float3(.42,.012,.010))*light*saturate(t.x*1.35-.10);
 }
 float4 lying=filmSolids.SampleLevel(linearSampler,uv,0)*show;
 lying.rgb*=lerp(float3(1,1,1),float3(.72,.30,.27),saturate(mid.x*.35*(1-.6*old)));
 return b*(1-lying.a)+lying.rgb*light;
}
float3 fullResFx(float3 c,float2 uv,bool sprite,bool panel,float heroShare){
 sprite=sprite && !panel;                                              // a panel's own digits are part of it
 float2 at=uv*float2(sw,sh);
 float lod=max(0,log2(fxLayer.x/dw));
 [branch]if((fxFlags&2u) && !sprite && !panel && !frontWallAt(uv)){
  float2 f=(at-fxAnchor)*fxScale;
  [branch]if(all(f>1) && all(f<fxFilm-1)){
   float4 g=filmGround.SampleLevel(linearSampler,uv,0);
   [branch]if(g.a>.01)c=filmStains(c,at,g.rgb,g.a);
  }
 }
 [branch]if(fxFlags&4u){
  [branch]if(!sprite)c=fxOnto(c,fxUnder.SampleLevel(linearSampler,uv,lod),1);
  // Fire keeps its full body on the floor and on the score panels let into it. Over a figure (enemy, shot, prize, player) it
  // thins, so nothing deadly hides in it. Only white-hot gas, told from orange by its weakest channel, still swallows an enemy: thinned,
  // it would turn to grey milk.
  float4 f=fxFire.SampleLevel(linearSampler,uv,lod);
  float2 part=1;float3 cast=1;                                        // cover, glow, and its colour
  if(sprite)part=heroShare<.5?float2(.24,.24):lerp(float2(.45,.28),float2(.88,.88),smoothstep(.35,.65,min(f.r,min(f.g,f.b))));
  // Yellow at a third of its strength is olive. Thinned fire lights the figure orange instead.
  if(sprite)cast=lerp(float3(1,1,1),float3(1.15,.55,.25),saturate((f.r-max(f.g,f.b))*6)*saturate((.88-part.y)*2));
  c*=1-f.a*part.x;
  c+=fxShoulder(f.rgb*part.y*cast)*saturate(1-c);
  float4 o=fxOver.SampleLevel(linearSampler,uv,lod);
  // The little that shows through white fire would shine through dark blood.
  c=fxOnto(c,o,!sprite?1:heroShare>.5?lerp(1,heroShare,saturate(dot(o.rgb,.7))):heroShare);
  // Light the lens and the air scatter round the hottest fire: a small halo, never a haze.
  float3 wide=(fxOver.SampleLevel(linearSampler,uv,3).rgb+fxFire.SampleLevel(linearSampler,uv,3).rgb)*.5
             +(fxOver.SampleLevel(linearSampler,uv,4.3).rgb+fxFire.SampleLevel(linearSampler,uv,4.3).rgb)*.5;
  c+=max(wide-.45,0)*(fxFlags&8u?.03:.07)*saturate(1-c);
 }
 return c;
}
float3 roomLinear(float3 c){return srgbToLinearDisp(c);}
#include "room_shade.hlsli"
// Beside a pixel, the place a gliding figure has in this picture shows what is behind it.
bool figureLeft(float2 uv){
 return motion.y>.5 && motionTag.Load(int3(clamp(int2(floor(uv*float2(sw,sh))),int2(0,0),int2(sw-1,sh-1)),0))!=0;
}
float3 besideHdr(float2 uv){
 if(figureLeft(uv))return sampleHdrLayer(hdrBackImage,uv);
 return sampleHdrLayer(hdrImage,uv);
}
float3 besideLayer(float2 uv){
 if(mode>=8)return sampleStill(uv);                                   // a picture filtered already
 if(figureLeft(uv))return sampleLayer(backImage,uv);
 return sampleLayer(image,uv);
}
float3 roomSeen(float2 uv,bool useHdr){
 float3 page;
 if(!useHdr)page=srgbToLinearDisp(besideLayer(uv));
 else if(figureLeft(uv))page=sampleHdrLayer(hdrBackImage,uv);
 else page=sampleHdrLayer(hdrImage,uv);
 page=roomPixel(uv*float2(sw,sh),page);
 return useHdr?page:linearToSrgb(page);
}
float4 ps(V v):SV_Target{
 float2 baseUv=v.uv;
 if(zoom>0.0)baseUv=(baseUv-.5)/(1.0+zoom)+.5;
 float2 uv=saturate(baseUv+pan/float2(sw,sh));
 int2 hp=clamp(int2(baseUv*float2(sw,sh)),int2(0,0),int2(sw-1,sh-1));
 bool protectedHud=(protectionMap.Load(int3(hp,0))&8)!=0;
 // Only screen-pinned HUD (bit 8) stays fixed; world-space score bezels (bit 32)
 // are bolted to the room walls and must pan in lockstep with the camera.
 float2 suv=protectedHud?baseUv:uv;
 int2 up=clamp(int2(suv*float2(sw,sh)),int2(0,0),int2(sw-1,sh-1));
 uint hudFlags=protectionMap.Load(int3(up,0));
 bool hud=protectedHud || ((hudFlags&32)!=0);
 bool useHdr=hdrOn>.5 && mode<8;
 // Display-resolution optical shockwave refraction: smooth 1080p/4K air-lens warp
 // instead of chunky native-resolution ring steps (HUD strictly exempt).
 float2 sampleUv=suv;
 float waveRim=0.0;
 float2 waveDispPx=0;
 [branch]if(waveCount>0 && !protectedHud && mode<8){
  float2 sp=suv*float2(sw,sh);
  float2 disp=0;
  [loop]for(uint wi=0;wi<waveCount && wi<8;++wi){
   float4 w=waves[wi];
   float2 d=sp-w.xy;
   float dist=length(d);
   float band=max(3.2,w.z*0.18);
   float diff=dist-w.z;
   float env=exp(-(diff*diff)/(band*band)*2.2)*w.w;
   if(env>0.002){
    float2 dir=dist>0.001?(d/dist):float2(1,0);
    disp+=dir*env*1.15;
    waveRim+=pow(saturate(1.0-abs(diff)/max(1.15,band*0.36)),2.4)*w.w;
   }
  }
  waveDispPx=disp;
  if(dot(disp,disp)>1e-5){
   float2 warped=saturate(suv+disp/float2(sw,sh));
   int2 wp=clamp(int2(warped*float2(sw,sh)),int2(0,0),int2(sw-1,sh-1));
   if((protectionMap.Load(int3(wp,0))&8)==0)sampleUv=warped;
  }
 }
 // 4K thermal heat-haze refraction driven by the fire heat mask (HUD strictly exempt).
 bool heatScanned=false;
 float maxHeatScanned=0.0;
 [branch]if(postOptics.y>0.001 && !protectedHud && mode<8){
  float2 sp=sampleUv*float2(sw,sh);
  int2 c0=clamp(int2(floor(sp)),int2(0,0),int2(sw-1,sh-1));
  float heat=0;
  [unroll]for(int j=-1;j<=1;++j)[unroll]for(int i=-1;i<=1;++i){
   int2 q=clamp(c0+int2(i,j),int2(0,0),int2(sw-1,sh-1));
   float h=useHdr?hdrImage.Load(int3(q,0)).a:float(image.Load(int3(q,0))>>24)/255.0;
   heat=max(heat,h);
  }
  heatScanned=true;
  maxHeatScanned=heat;
  if(heat>0.04){
   float t=postMood.y*3.6;
   float2 hq=sp*0.42+float2(0.0,t);
   float2 hOff=float2(dNoise(hq)-0.5,dNoise(hq+float2(7.3,4.1))-0.5)*2.0;
   float2 warped=saturate(sampleUv+hOff*(heat*postOptics.y*0.45)/float2(sw,sh));
   int2 wp=clamp(int2(warped*float2(sw,sh)),int2(0,0),int2(sw-1,sh-1));
   if((protectionMap.Load(int3(wp,0))&8)==0){sampleUv=warped;heatScanned=false;}
  }
 }
 // 1999 Live Broadcast EMP / boss-impact micro scanline sync tear (HUD strictly exempt).
 float empPulse=postBroadcast.x*postMood.w;
 [branch]if(empPulse>0.005 && !protectedHud && mode<8){
  float band=floor(v.uv.y*36.0);
  float jitter=dHash(float2(band,floor(postMood.y*28.0)))-0.5;
  float tearGate=step(0.90-empPulse*0.12,dHash(float2(band*1.7,floor(postMood.y*20.0)+9.1)));
  float2 warped=saturate(sampleUv+float2(jitter*tearGate*empPulse*0.0035,0.0));
  int2 wp=clamp(int2(warped*float2(sw,sh)),int2(0,0),int2(sw-1,sh-1));
  if((protectionMap.Load(int3(wp,0))&8)==0){sampleUv=warped;heatScanned=false;}
 }
 bool isSprite=false;
 float3 rgb=useHdr?sampleHdrMoving(sampleUv,isSprite):sampleImage(sampleUv,isSprite);
 bool protect=protectedHud || isSprite;
 bool floorHere=!hud && !isSprite && roomFloorAt(sampleUv*float2(sw,sh));
 bool surfaced=!protect && mode<8 && roomFine(sampleUv*float2(sw,sh)) && abs(sampleUv.x-.5)*roomPage.x<roomPage.x*.5-float(roomMargin);
 [branch]if(surfaced)rgb=useHdr?roomPixel(sampleUv*float2(sw,sh),rgb):linearToSrgb(roomPixel(sampleUv*float2(sw,sh),srgbToLinearDisp(rgb)));
 // Modern sharpens the arcade's own pixels. What is drawn finer than the page needs none, and must not get the page's grid.
 bool finer=surfaced || (fxFlags&6u);
 [branch]if(finer && !surfaced && !protectedHud && sharpen>0 && mode>=4 && mode<=7){
  float2 dx=float2(1/sw,0),dy=float2(0,1/sh);
  float3 around=useHdr?sampleHdrMovingOnly(sampleUv+dx)+sampleHdrMovingOnly(sampleUv-dx)+sampleHdrMovingOnly(sampleUv+dy)+sampleHdrMovingOnly(sampleUv-dy)
                      :sampleImageOnly(sampleUv+dx)+sampleImageOnly(sampleUv-dx)+sampleImageOnly(sampleUv+dy)+sampleImageOnly(sampleUv-dy);
  rgb=max(rgb+(rgb-around*.25)*sharpen*.2,0);
 }
 // Prismatic shockwave dispersion: subtle R/B split along shockwave normal (sprites & HUD exempt).
 [branch]if(postOptics.x>0.001 && !protect && dot(waveDispPx,waveDispPx)>0.02){
  float2 pShift=waveDispPx*(0.16*postOptics.x)/float2(sw,sh);
  if(surfaced){
   rgb.r=roomSeen(saturate(sampleUv+pShift),useHdr).r;
   rgb.b=roomSeen(saturate(sampleUv-pShift),useHdr).b;
  }else if(useHdr){
   rgb.r=besideHdr(saturate(sampleUv+pShift)).r;
   rgb.b=besideHdr(saturate(sampleUv-pShift)).b;
  }else{
   rgb.r=besideLayer(saturate(sampleUv+pShift)).r;
   rgb.b=besideLayer(saturate(sampleUv-pShift)).b;
  }
 }
 // Apply chromatic aberration on source samples before 4K shadows, glints, bloom & tonemap
 // so high-resolution optical effects keep full RGB channels with zero edge color loss.
 [branch]if(!protect && (chromatic>0 || empPulse>0.01)){
  float edge=smoothstep(.30,.72,length(v.uv-.5));
  float shift=(chromatic*1.15*edge+empPulse*0.65*edge)/max(sw,1);
  if(shift>1e-5){
   if(surfaced){
    rgb.r=roomSeen(saturate(sampleUv+float2(shift,0)),useHdr).r;
    rgb.b=roomSeen(saturate(sampleUv-float2(shift,0)),useHdr).b;
   }else if(useHdr){
    rgb.r=besideHdr(saturate(sampleUv+float2(shift,0))).r;
    rgb.b=besideHdr(saturate(sampleUv-float2(shift,0))).b;
   }else{
    rgb.r=besideLayer(saturate(sampleUv+float2(shift,0))).r;
    rgb.b=besideLayer(saturate(sampleUv-float2(shift,0))).b;
   }
  }
 }
 // Blast-centered peripheral radial zoom streak on massive explosions (sprites & HUD exempt).
 [branch]if(postTemporal.z>0.001 && postTemporal.w>0.005 && !protect && mode<8){
  float2 origin=(waveCount>0)?(waves[0].xy/float2(sw,sh)):float2(0.5,0.5);
  float2 toPx=sampleUv-origin;
  float rDist=length(toPx);
  float rAmt=postTemporal.z*postTemporal.w*smoothstep(0.28,0.65,rDist)*0.0065;
  if(rAmt>0.0002){
   float2 stepUv=(toPx/max(rDist,1e-4))*rAmt;
   float3 acc=rgb*0.78;
   if(surfaced){
    acc+=roomSeen(saturate(sampleUv-stepUv*0.45),useHdr)*0.11+roomSeen(saturate(sampleUv-stepUv*0.95),useHdr)*0.07+
         roomSeen(saturate(sampleUv-stepUv*1.50),useHdr)*0.04;
   }else if(useHdr){
    acc+=besideHdr(saturate(sampleUv-stepUv*0.45))*0.11;
    acc+=besideHdr(saturate(sampleUv-stepUv*0.95))*0.07;
    acc+=besideHdr(saturate(sampleUv-stepUv*1.50))*0.04;
   }else{
    acc+=besideLayer(saturate(sampleUv-stepUv*0.45))*0.11;
    acc+=besideLayer(saturate(sampleUv-stepUv*0.95))*0.07;
    acc+=besideLayer(saturate(sampleUv-stepUv*1.50))*0.04;
   }
   rgb=acc;
  }
 }
 // Decoupled 2x sub-pixel shadow, specular & 4K wet-liquid micro-glints on arena surfaces:
 // eliminates blocky native-resolution shadow/spec stair-stepping at 1080p/1440p/4K. Floor only: walls are flat pixels.
 [branch]if(useHdr && hiResDxr>.5 && floorHere && !surfaced){
  float3 hiL=dxrHiLight.SampleLevel(linearSampler,sampleUv,0).rgb;
  int2 cell=clamp(int2(floor(sampleUv*float2(sw,sh))),int2(0,0),int2(sw-1,sh-1));
  float2 cellUv=(float2(cell)+0.5)/float2(sw,sh);
  float3 cellMean=dxrHiLight.SampleLevel(linearSampler,cellUv,0).rgb;
  float3 ratio=clamp(hiL/max(cellMean,0.06),0.68,1.38);
  rgb*=ratio;
  // Sub-pixel 2x specular detail + organic 4K liquid meniscus & ripple-crest specular on wet pools.
  float4 surf=displaySurface.SampleLevel(linearSampler,sampleUv,0);
  float rough=surf.z;
  float3 hiS=dxrHiSpec.SampleLevel(linearSampler,sampleUv,0).rgb;
  float3 cellMeanS=dxrHiSpec.SampleLevel(linearSampler,cellUv,0).rgb;
  rgb=max(rgb+(hiS-cellMeanS)*lerp(1.25,0.20,saturate(rough)),0);
  float wetMask=smoothstep(0.24,0.08,rough)*step(surf.w,0.5);
  if(wetMask>0.01){
   float slopeMag=length(surf.xy);
   float rimCatch=smoothstep(0.28,0.78,slopeMag);
   float dirSpec=pow(saturate(dot(surf.xy/max(slopeMag,1e-4),float2(-0.48,-0.88))*0.5+0.5),4.0);
   float2 sp=sampleUv*float2(sw,sh);
   float micro=smoothstep(0.72,0.96,dNoise(sp*0.75+surf.xy*1.8+float2(0,max(padding2,0.0)*0.03)));
   // Only true directional specular highlights gleam on wet liquid (never diffuse ambient hiL,
   // which otherwise paints white chalk outlines around every red blood splatter).
   float3 glintLight=hiS*0.85;
   float3 glintTint=lerp(float3(1.0,1.0,1.0),normalize(max(rgb,0.01)),0.35);
   rgb+=glintLight*glintTint*(rimCatch*(0.10+0.22*dirSpec)+micro*rimCatch*0.14)*wetMask;
  }
 }
 // Silky display-resolution bilinear volumetric light-shaft smoothing (removes 256p
 // pixel blocks from spotlight cones, doorway god rays & blast mist without softening pixel art).
 if(useHdr && hiResDxr>.5 && volSmoothScale>0.001 && floorHere){
  uint vw,vh;dxrVolTex.GetDimensions(vw,vh);
  if(vw>=1152u+uint(sw) && vh>=512u+uint(sh)){
   int2 cell=clamp(int2(floor(sampleUv*float2(sw,sh))),int2(0,0),int2(sw-1,sh-1));
   float3 volCell=dxrVolTex.Load(int3(int2(1152,512)+cell,0)).rgb;
   float2 vUv=(float2(1152.0,512.0)+sampleUv*float2(sw,sh))/float2(vw,vh);
   float3 volSmooth=dxrVolTex.SampleLevel(linearSampler,vUv,0).rgb;
   rgb=max(rgb+clamp((volSmooth-volCell)*volSmoothScale*0.75,-0.10,0.14),0);
  }
 }
 // After the chromatic split above, which resamples R and B straight from the page.
 [branch]if(heroLight.x>0 && !protectedHud && !(hud && isSprite) && !useHdr)rgb=heroSpill(rgb,sampleUv*float2(sw,sh),isSprite);
 [branch]if((fxFlags&6u) && mode<8 && !protectedHud){
  // The player stays readable under blood and scrap too.
  float share=isSprite && (hudFlags&192u)?.24:.88;
  if(useHdr)rgb=fullResFx(max(rgb,0),sampleUv,isSprite,(hudFlags&32u)!=0,share);
  else rgb=linearToSrgb(fullResFx(srgbToLinearDisp(rgb),sampleUv,isSprite,(hudFlags&32u)!=0,share));
 }
 [branch]if(!protectedHud && padding2>=0 && mode!=8 && (!heatScanned || maxHeatScanned>0.004))rgb=hiresFire(rgb,sampleUv,protect && (hudFlags&32)==0,useHdr);
 // Display-resolution 4K analytic vector energy beams & hot impact streaks + shockfront rim.
 [branch]if(useHdr && !protectedHud){
  if(waveRim>0.005)rgb+=float3(1.0,0.92,0.78)*min(waveRim,1.2)*0.18;
  [branch]if(beamCount>0){
   float2 sp=suv*float2(sw,sh);
   [loop]for(uint bi=0;bi<beamCount && bi<16;++bi){
    float4 seg=beamStart[bi];
    float4 colW=beamColor[bi];
    float pad=colW.a*3.8+1.5;
    float2 bMin=min(seg.xy,seg.zw)-pad,bMax=max(seg.xy,seg.zw)+pad;
    if(any(sp<bMin) || any(sp>bMax))continue;
    float2 ab=seg.zw-seg.xy;
    float t=saturate(dot(sp-seg.xy,ab)/max(dot(ab,ab),1e-4));
    float d=length(sp-(seg.xy+ab*t));
    float endFade=0.55+0.45*smoothstep(0.0,0.20,t);
    float core=exp(-pow(d/max(colW.a*0.42,0.12),2.0))*endFade;
    float corona=exp(-d/max(colW.a*1.70,0.38))*endFade;
    rgb+=colW.rgb*corona*0.58+lerp(colW.rgb,float3(1.0,0.98,0.94),0.75)*core*1.05;
   }
  }
 }
 if(useHdr){
  // Bounded temporal eye adaptation: gently breathes with peak flash energy without crushing darks.
  if(!protectedHud && abs(eyeExposure-1.0)>0.0005)rgb*=eyeExposure;
  // Multi-mip Dual-Kawase optical bloom, anamorphic streaks, lens optics, phosphor trails & halation.
  if(!protectedHud){
   float3 lowBloom=bloomLowTex.SampleLevel(linearSampler,float2(0.5,0.5),0).rgb;
   float bloomClamp=1.0/(1.0+dot(lowBloom,float3(.2126,.7152,.0722))*0.38);
   float3 bloomTap=0;
   if(bloomStrength>0.001 || postBroadcast.y>0.001)
    bloomTap=bloomTex.SampleLevel(linearSampler,suv,0).rgb;
   if(bloomStrength>0.001)
    rgb+=bloomTap*bloomStrength*bloomClamp;
   if(anamorphicStrength>0.001)
    rgb+=anamorphicTex.SampleLevel(linearSampler,suv,0).rgb*anamorphicStrength*bloomClamp;
   // Warm red-orange filmic halation around high-contrast bright edges.
   if(postBroadcast.y>0.001){
    float3 wideTap=bloomLowTex.SampleLevel(linearSampler,suv,0).rgb;
    float3 hal=max(bloomTap-wideTap*0.55,0.0)*float3(1.40,0.42,0.12)+wideTap*float3(0.28,0.08,0.03);
    rgb+=hal*(postBroadcast.y*0.10*bloomClamp);
   }
  }
  if(mode==3)rgb=applyHdrCrt(rgb,uv,v.p.xy,protectedHud);
  rgb=linearToSrgb(pbrNeutralTonemap(max(rgb,0)));
 }
 [branch]if(mode>=4&&mode<=7){
  [branch]if(sharpen>0 && !finer){
   float3 neighbors=useHdr
    ?(linearToSrgb(pbrNeutralTonemap(max(sampleHdrMovingOnly(sampleUv+float2(1/sw,0)),0)))+
      linearToSrgb(pbrNeutralTonemap(max(sampleHdrMovingOnly(sampleUv-float2(1/sw,0)),0)))+
      linearToSrgb(pbrNeutralTonemap(max(sampleHdrMovingOnly(sampleUv+float2(0,1/sh)),0)))+
      linearToSrgb(pbrNeutralTonemap(max(sampleHdrMovingOnly(sampleUv-float2(0,1/sh)),0))))*.25
    :(sampleImageOnly(sampleUv+float2(1/sw,0))+sampleImageOnly(sampleUv-float2(1/sw,0))+
      sampleImageOnly(sampleUv+float2(0,1/sh))+sampleImageOnly(sampleUv-float2(0,1/sh)))*.25;
   rgb=saturate(rgb+(rgb-neighbors)*sharpen*.2);
  }
  if(glow>0 && !useHdr){float3 bloom=0;[loop]for(int y=-2;y<=2;y++)[loop]for(int x=-2;x<=2;x++){float3 c=sampleLayer(image,suv+float2(x/sw,y/sh));bloom+=max(0,c-.55);}rgb+=bloom*glow*.018;}
 }
 if(mode==3 && !useHdr){
  rgb=linearToSrgb(saturate(applyHdrCrt(srgbToLinearDisp(rgb),uv,v.p.xy,protectedHud)));
 }
 // Reuse the displaced silhouette mask during interpolated frames.
 // CRT and Modern prepasses already contain the particles.
 // World-space score panels (bit 32) sit behind airborne sparks/mist; only
 // screen-pinned HUD (bit 8) and foreground world sprites stay above them.
 [branch]if(postOptics.z>0 && mode<8 && !protectedHud && (!isSprite || (hudFlags&32u)!=0u)){
  bool sameUv=all(sampleUv==suv);
  int2 at=sameUv?up:clamp(int2(sampleUv*float2(sw,sh)),int2(0,0),int2(sw-1,sh-1));
  uint flags=sameUv?hudFlags:protectionMap.Load(int3(at,0));
  bool ok=(flags&8u)==0u;
  if(ok && (flags&32u)==0u && motion.y>=.5 && sourceMode!=0){
   int2 ap=at;
   if(sourceMode==2){ap.x-=68;if(ap.x>=0 && ap.x<410)ok=(arcadePixels.Load(int3(ap,0))&4096u)==0u;}
   else ok=(arcadePixels.Load(int3(ap,0))&4096u)==0u;
  }
  if(ok){
   float4 mist=particleMist.SampleLevel(linearSampler,sampleUv,0);
   float4 fleck=particleDetail.SampleLevel(linearSampler,sampleUv,0);
   // Only what glows is seen over the front wall.
   if(frontWallAt(sampleUv)){
    mist=0;fleck*=smoothstep(.55,.80,max(fleck.r,max(fleck.g,fleck.b))/max(fleck.a,.02));
   }
   // Bright shots and fire keep priority even on RGB-only pages.
   float fade=postOptics.z*(1.-smoothstep(.63,.96,max(rgb.r,max(rgb.g,rgb.b))));
   float3 base=rgb*(1.-mist.a)+mist.rgb;
   rgb=lerp(rgb,base*(1.-fleck.a)+fleck.rgb,fade);
  }
 }
 float edgeDistance=min(min(v.uv.x,v.uv.y),min(1-v.uv.x,1-v.uv.y));
 if(!protect){
  rgb*=1-vignette*.42*(1-smoothstep(0,.24,edgeDistance));
  // A hit flashes like an overexposed frame: what is lit jumps, black stays black.
  if(hitFlash>0)rgb=1-pow(1-saturate(rgb),1+hitFlash*float3(.75,.68,.50));
 }
 // Per-room 1990s broadcast color grade (HUD strictly exempt).
 if(!protectedHud && postBroadcast.w>0.001){
  rgb=applyRoomBroadcastGrade(saturate(rgb),uint(postMood.x+0.5),postBroadcast.w);
 }
 // EMP broadcast static burst (subtle, brief, HUD exempt).
 if(!protectedHud && empPulse>0.01){
  float rf=(postBlueNoise(v.p.xy,postMood.y*60.0)-0.5)*empPulse*0.05;
  float scanBar=0.5+0.5*sin(v.p.y*0.65+postMood.y*55.0);
  rgb+=rf*(0.55+0.45*scanBar);
 }
 // Luminance-masked analog broadcast grain + spatiotemporal blue-noise dithering.
 if(!protectedHud && postBroadcast.z>0.001){
  float lum=dot(rgb,float3(0.2126,0.7152,0.0722));
  float mask=smoothstep(0.02,0.18,lum)*(1.0-smoothstep(0.62,0.96,lum));
  float g=(postBlueNoise(v.p.xy*0.75,postMood.y*54.7)-0.5)*postBroadcast.z*0.020*mask;
  rgb+=g;
 }
 if(postMood.z>0.5){
  float dither=(postBlueNoise(v.p.xy,postMood.y*60.0)-0.5)/255.0;
  rgb+=dither;
 }
 // Draw on the floor after grading, under the displaced actor and projectile
 // silhouettes. CRT/Modern final quads already contain the prepass markers.
 // The score panels lie in the floor the players walk on, so the marks cross them too.
 [branch]if(mode<8 && !protectedHud && !isSprite && !frontWallAt(sampleUv)){
  [loop]for(int player=0;player<8;++player){
   float4 mark=footMarker[player];
   float2 local=(suv*float2(sw,sh)-mark.xy)*2.;
   [branch]if(mark.z==4){
    int2 q=int2(floor(sampleUv*float2(sw,sh)-rimShift[player].xy));
    float2 d=float2(q)-mark.xy;
    [branch]if(d.x>=-32 && d.x<32 && d.y>=-60 && d.y<10 && q.y>=25)   // rimBelow in player_markers.hpp
     rgb=pixelRim(rgb,q-int2(sourceMode==2?68:0,0),uint(mark.w),rimInk[player],rimShift[player].z);
   }else if(mark.z>0 && all(local>=0.) && all(local<float2(56,28))){
    float2 at=local+float2(player*56,(mark.z-1.)*28.);
    float4 ink=dw>=sw*2. && dh>=sh*2. ? markerAtlas.Load(int3(int2(at),0))
              : markerAtlas.SampleLevel(linearSampler,at/float2(112,84),0);
    rgb=rgb*(1.-ink.a*mark.w)+ink.rgb*mark.w;
   }
  }
 }
 return float4(saturate(rgb),1);
}
// ---- Multi-mip Dual-Kawase HDR Bloom (Jimenez 13-tap downsample + Karis + 9-tap tent upsample) ----
cbuffer BloomParams:register(b6){float2 bloomTexel;float bloomThresh,bloomKnee;};
float3 bloomPrefilter(float3 c){
 float br=max(c.r,max(c.g,c.b));
 float soft=clamp(br-bloomThresh+bloomKnee,0,2.*bloomKnee);
 soft=soft*soft/(4.*bloomKnee+1e-4);
 float contrib=max(soft,br-bloomThresh)/max(br,1e-4);
 return c*contrib;
}
float karisWeight(float3 c){return 1./(1.+dot(c,float3(.2126,.7152,.0722)));}
float4 bloomDownPS(V v):SV_Target{
 float2 uv=v.uv,d=bloomTexel;
 float3 a=bloomTex.SampleLevel(linearSampler,uv+float2(-2,-2)*d,0).rgb;
 float3 b=bloomTex.SampleLevel(linearSampler,uv+float2( 0,-2)*d,0).rgb;
 float3 c=bloomTex.SampleLevel(linearSampler,uv+float2( 2,-2)*d,0).rgb;
 float3 e=bloomTex.SampleLevel(linearSampler,uv+float2(-2, 0)*d,0).rgb;
 float3 f=bloomTex.SampleLevel(linearSampler,uv,0).rgb;
 float3 g=bloomTex.SampleLevel(linearSampler,uv+float2( 2, 0)*d,0).rgb;
 float3 h=bloomTex.SampleLevel(linearSampler,uv+float2(-2, 2)*d,0).rgb;
 float3 i=bloomTex.SampleLevel(linearSampler,uv+float2( 0, 2)*d,0).rgb;
 float3 j=bloomTex.SampleLevel(linearSampler,uv+float2( 2, 2)*d,0).rgb;
 float3 k=bloomTex.SampleLevel(linearSampler,uv+float2(-1,-1)*d,0).rgb;
 float3 l=bloomTex.SampleLevel(linearSampler,uv+float2( 1,-1)*d,0).rgb;
 float3 m=bloomTex.SampleLevel(linearSampler,uv+float2(-1, 1)*d,0).rgb;
 float3 n=bloomTex.SampleLevel(linearSampler,uv+float2( 1, 1)*d,0).rgb;
 if(bloomThresh>0){
  a=bloomPrefilter(a);b=bloomPrefilter(b);c=bloomPrefilter(c);
  e=bloomPrefilter(e);f=bloomPrefilter(f);g=bloomPrefilter(g);
  h=bloomPrefilter(h);i=bloomPrefilter(i);j=bloomPrefilter(j);
  k=bloomPrefilter(k);l=bloomPrefilter(l);m=bloomPrefilter(m);n=bloomPrefilter(n);
  // Karis average suppresses 1-pixel specular fireflies on the first downsample.
  float3 g0=(k+l+m+n)*.25,g1=(a+b+e+f)*.25,g2=(b+c+f+g)*.25,g3=(e+f+h+i)*.25,g4=(f+g+i+j)*.25;
  float w0=karisWeight(g0)*.5,w1=karisWeight(g1)*.125,w2=karisWeight(g2)*.125,w3=karisWeight(g3)*.125,w4=karisWeight(g4)*.125;
  return float4((g0*w0+g1*w1+g2*w2+g3*w3+g4*w4)/max(w0+w1+w2+w3+w4,1e-4),1);
 }
 float3 outC=(k+l+m+n)*.125+((a+c+h+j)*.03125+(b+e+g+i)*.0625+f*.125);
 return float4(outC,1);
}
float4 bloomUpPS(V v):SV_Target{
 float2 uv=v.uv,d=bloomTexel*1.25;
 float3 s=bloomTex.SampleLevel(linearSampler,uv+float2(-d.x,-d.y),0).rgb;
 s+=bloomTex.SampleLevel(linearSampler,uv+float2(0,-d.y),0).rgb*2.;
 s+=bloomTex.SampleLevel(linearSampler,uv+float2(d.x,-d.y),0).rgb;
 s+=bloomTex.SampleLevel(linearSampler,uv+float2(-d.x,0),0).rgb*2.;
 s+=bloomTex.SampleLevel(linearSampler,uv,0).rgb*4.;
 s+=bloomTex.SampleLevel(linearSampler,uv+float2(d.x,0),0).rgb*2.;
 s+=bloomTex.SampleLevel(linearSampler,uv+float2(-d.x,d.y),0).rgb;
 s+=bloomTex.SampleLevel(linearSampler,uv+float2(0,d.y),0).rgb*2.;
 s+=bloomTex.SampleLevel(linearSampler,uv+float2(d.x,d.y),0).rgb;
 return float4(s/16.,1);
}
// ---- 1990s Broadcast Anamorphic Horizontal Lens Streak Flare ----
// Samples bloom mip0 across a wide 15-tap horizontal exponential footprint, gating
// strictly on intense HDR peaks so blasts, plasma shots & chrome highlights throw
// cinematic broadcast streaks without washing out ordinary art or HUD.
float4 anamorphicPS(V v):SV_Target{
 float2 uv=v.uv;
 float dx=bloomTexel.x*2.45;
 float3 acc=0;
 float wSum=0;
 [unroll]for(int i=-7;i<=7;++i){
  float fi=float(i);
  float dist=abs(fi)/7.0;
  float w=exp(-dist*2.15);
  float3 tap=bloomTex.SampleLevel(linearSampler,uv+float2(fi*dx,0),0).rgb;
  float peak=max(tap.r,max(tap.g,tap.b));
  float keep=saturate((peak-0.45)/0.50);
  // Outer wings pick up subtle 1990s broadcast cobalt-cyan anamorphic coating tint.
  float3 coat=lerp(float3(1.0,1.0,1.0),float3(0.70,0.92,1.32),dist*0.55);
  acc+=tap*keep*coat*w;
  wSum+=w;
 }
 return float4(acc/max(wSum,1e-4)*1.55,1);
}
cbuffer OverlayFade:register(b4){float overlayAlpha;float3 overlayPad;};
float4 overlayPS(V v):SV_Target {float3 c=overlay.Load(int3(int2(v.p.xy),0)).rgb;if(all(abs(c-float3(1,0,1))<.001))discard;if(all(abs(c-float3(1,0,128./255.))<.002))return float4(.012,.02,.035,.64*overlayAlpha);return float4(c,overlayAlpha);}
// GPU-native game-show canvas + sub-pixel aim crosshairs (eliminates 4K GDI
// overlay clears/uploads during live gameplay and pans in exact float lockstep).
Texture2D<float4> showTex:register(t14);
Texture2D<float4> crossTex:register(t15);
cbuffer ShowOverlay:register(b7){
 float4 showRect;       // (originX, originY, width, height) in sw/sh space; z<=0 disables
 float4 crossRect[2];   // (x0, y0, w, h) in sw/sh space; z<=0 disables
 float2 showPan;
 float2 showSourceSize; // (sw, sh)
 float showZoom;
 float3 showPad;
};
float4 showOverlayPS(V v):SV_Target{
 float2 baseUv=v.uv;
 if(showZoom>0.0)baseUv=(baseUv-.5)/(1.0+showZoom)+.5;
 float2 xy=(baseUv+showPan/showSourceSize)*showSourceSize;
 float4 outCol=float4(0,0,0,0);
 if(showRect.z>0.0){
  float2 sp=xy-showRect.xy;
  if(all(sp>=0.0) && all(sp<showRect.zw)){
   float3 sc=showTex.Load(int3(int2(floor(sp)),0)).rgb;
   if(any(abs(sc-float3(1,0,1))>.002))outCol=float4(sc,1);
  }
 }
 [unroll]for(int p=0;p<2;p++){
  if(crossRect[p].z>0.0){
   float2 cp=xy-crossRect[p].xy;
   if(all(cp>=0.0) && all(cp<crossRect[p].zw)){
    float4 cc=crossTex.Load(int3(int(floor(cp.x))+p*16,int(floor(cp.y)),0));
    if(cc.a>.5)outCol=float4(cc.rgb,1);
   }
  }
 }
 if(outCol.a<.5)discard;
 return outCol;
}
Texture2DArray<float4> replayFrames:register(t5);
cbuffer Replay:register(b5){float4 rRect;float4 rCrop;float rA,rB,rMix,rOpen;float rTime,rDim,rSlow,rCalm;float4 rSize;float4 rFx;};
float rHash(float2 p){return frac(sin(dot(p,float2(12.9898,78.233)))*43758.5453);}
float2 rSharpUv(float2 uv){
 float2 tex=uv*rSize.xy;
 float2 fl=floor(tex+.5);
 float2 fr=tex-fl;
 float2 fw=max(fwidth(tex),1e-4);
 return (fl+clamp(fr/fw,-.5,.5))/rSize.xy;
}
float3 rTap(float2 uv){
 uv=rSharpUv(lerp(rCrop.xy,rCrop.zw,saturate(uv)));
 float3 a=replayFrames.SampleLevel(linearSampler,float3(uv,rA),0).rgb,b=replayFrames.SampleLevel(linearSampler,float3(uv,rB),0).rgb;
 return lerp(a,b,rMix);
}
float4 replayPS(V v):SV_Target{
 float2 p=v.p.xy;float o=saturate(rOpen),calm=rCalm,t=rTime;
 float ex=1-pow(1-saturate(o*2.4),3),ey=saturate(o*1.85-.28);ey=ey*ey*(3-2*ey);
 float2 c=rRect.xy+rRect.zw*.5,hs=rRect.zw*.5*float2(ex,max(ey,1.5/max(rRect.w,1)));
 float2 d=p-c,outside=abs(d)-hs;float edge=max(outside.x,outside.y);
 float back=rDim*smoothstep(0,.45,o)*.76;
 float border=max(2.5,rRect.z*.0045);
 float fx=1-.8*calm;
 float slow=saturate(rSlow),burst=saturate(rFx.z)*fx,pulse=saturate(rFx.w)*fx;
 // Bezel shifts from electric cyan to molten gold in slow-mo, pulsing warm on each kill.
 float3 accent=lerp(float3(.22,.86,1.),float3(1.,.74,.20),saturate(slow*.85+pulse*.55));
 if(edge>border+28)return float4(.004,.008,.016,back);
 if(edge>0){
  if(edge<=border){
   float sweep=.5+.5*sin((d.x+d.y)*.022-t*5.5);
   float3 frame=float3(.045,.055,.075)+accent*step(edge,1.6)*(.68+.28*sweep*(1-calm)+.35*pulse);
   float2 ad=abs(d);
   float corner=(ad.x>hs.x-24&&ad.y>hs.y-24)?1.:0.;
   frame+=lerp(accent,float3(1.,.96,.82),.45)*corner*(.55+.4*pulse);
   return float4(frame,max(.98*smoothstep(0,.22,o),back));
  }
  float g=exp(-(edge-border)/(8.+5.*pulse))*(.45+.32*slow+.35*pulse)*o;float a=saturate(back+g);
  return float4(lerp(float3(.004,.008,.016),accent,g/max(a,1e-4)),a);
 }
 float2 uv=d/max(hs*2,1)+.5,cc=uv*2-1;
 float r2=dot(cc,cc),rad=length(cc);
 uv=.5+cc*(1-.016*r2)*.5;
 float3 col=rTap(uv);
 // Crisp radial chromatic split on hard cut / zoom-in burst (outer edges only, zero shake).
 float ca=(rFx.y*.0032+burst*.0020*smoothstep(.25,1.0,rad))*fx;
 if(ca>.0002){
  float2 dir=rad>1e-3?(cc/rad)*ca:float2(ca,0);
  float3 cr=rTap(uv+dir),cb=rTap(uv-dir);
  col=float3(cr.r,col.g,cb.b);
 }
 // Vibrant broadcast slow-mo grade: keep fiery explosions and neon highlights popping.
 float lum=dot(col,float3(.299,.587,.114));
 col=lerp(lum.xxx,col,1.+.16*slow+.06*pulse);
 col=lerp(col,col*float3(.95,1.01,1.07),saturate(1.-lum*1.6)*.22);
 col=lerp(col,col*float3(1.06,1.02,.96),smoothstep(.45,.95,lum)*(.15+.12*slow));
 // Subtle radial speed-line energy on zoom-in and slow-mo entry.
 if(burst>.01){
  float ang=atan2(cc.y,cc.x);
  float ray=pow(saturate(.5+.5*sin(ang*34.+t*9.)),6.)*pow(saturate(.5+.5*sin(ang*19.-t*6.)),2.);
  float edgeMask=smoothstep(.48,1.08,rad);
  col+=lerp(float3(.45,.92,1.),float3(1.,.82,.42),slow)*ray*edgeMask*burst*.38;
 }
 // Subtle inner rim glow when kills land in slow-mo.
 if(pulse>.01){
  float rim=smoothstep(.62,1.05,max(abs(cc.x),abs(cc.y)));
  col+=float3(1.,.72,.22)*rim*pulse*.22;
 }
 // Glossy diagonal studio sheen as the monitor snaps open.
 if(o<.99){
  float sheen=exp(-pow((uv.x*.7+uv.y*.3-(o*1.4-.2))*8.,2.))*(1.-o)*fx;
  col+=float3(.75,.95,1.)*sheen*.45;
 }
 col+=(rHash(p+frac(t*7.31)*317.)-.5)*.022;
 col*=1-.26*pow(saturate(rad*.72),2.4);
 col=lerp(col,float3(.98,1,1),saturate(rFx.x)*.48*fx);
 col=lerp(col,float3(.85,.98,1),saturate((1-o*1.8)*1.2)*(1-.75*calm));
 return float4(saturate(col),1);
}
