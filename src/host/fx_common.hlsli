// Shared by the full-resolution effects (resident_fx.hlsl) and the final picture (resident_display.hlsl).
// fx_layers.hpp fills the constants. Lengths are native pixels of the drawn page unless noted.
cbuffer FxFrame : register(b9) {
 float2 fxLayer;   // size of the airborne layers, pixels
 float2 fxFilm;    // size of the room's stain film, pixels
 float2 fxAnchor;  // page pixel under the film's first pixel
 float fxScale;    // layer and film pixels per page pixel
 float fxClock;    // seconds since the film was cleared
 float fxAspect;   // a page pixel is drawn this much taller than wide
 float fxLag;      // seconds the drawn moment lies behind the simulation
 uint fxPass,fxFirst;
 uint fxFlags;     // 1 layers on, 2 film holds something, 4 airborne layers hold something, 8 reduced flashing, 16 reduced motion
 float fxTime;     // running clock for fire and smoke, seconds
 float2 fxPad;
};
static const float FxStampSpan=1024; // seconds a film time of 1 stands for
// Brightness of burning gas (0 .. 1.9) to colour. hue: 0 petrol, 1 acid, 2 cold.
float3 fxRamp(float x,uint hue){
 static const float at[8]={0,.08,.22,.42,.65,.90,1.25,1.70};
 static const float3 petrol[8]={float3(0,0,0),float3(.10,.012,.002),float3(.42,.060,.008),float3(.86,.230,.025),float3(1,.480,.075),float3(1,.720,.230),float3(1,.900,.560),float3(1,.965,.800)};
 static const float3 acid[8]={float3(0,0,0),float3(.010,.050,.004),float3(.040,.230,.018),float3(.130,.520,.045),float3(.330,.800,.100),float3(.620,.970,.260),float3(.840,1,.560),float3(.950,1,.820)};
 static const float3 cold[8]={float3(0,0,0),float3(.006,.020,.080),float3(.020,.090,.340),float3(.060,.280,.760),float3(.190,.560,1),float3(.450,.800,1),float3(.740,.930,1),float3(.920,.985,1)};
 float3 c=0;
 [unroll]for(int i=1;i<8;++i){
  float t=saturate((x-at[i-1])/(at[i]-at[i-1]));
  c+=(hue==0?petrol[i]-petrol[i-1]:hue==1?acid[i]-acid[i-1]:cold[i]-cold[i-1])*t;
 }
 return c;
}
