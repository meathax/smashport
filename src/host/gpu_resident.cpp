#include "stv/host/gpu_resident.hpp"
#include "stv/host/aim_crosshair.hpp"
#include "stv/host/video_filter.hpp"
#include "stv/gsp/object_lifecycle.hpp"
#ifdef _WIN32
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <wincodec.h>
#define LIBRA_RUNTIME_D3D11
#include "librashader.h"
#include <filesystem>
#include <future>
#include <chrono>
#include <thread>
#include <stdexcept>
#include <cstring>
#include <array>
#include <bit>
#include <string>
#include <vector>
#include <initializer_list>
#include "resident_bytecode.hpp"
#include "particle_field.hpp"
#include "fx_layers.hpp"
#include "room_layer.hpp"
#include "dxr_lighting.hpp"
#include "title_background.hpp"
using Microsoft::WRL::ComPtr;
namespace stv::host {
namespace {
constexpr unsigned kCombatGlyphCapacity = 336;
constexpr unsigned kCombatTileCapacity = 32;
constexpr unsigned kCombatTileMax = ((1024+15)/16)*((512+15)/16);
float effect_level(int level){
 static constexpr float levels[]{0.f,.45f,.72f,1.f};
 return levels[std::clamp(level,0,3)];
}
void check(HRESULT h,const char* message){if(FAILED(h))throw std::runtime_error(std::string(message)+": "+std::to_string(uint32_t(h)));}
struct F4{float x,y,z,w;};
struct CinemaParams{F4 floor,grade,boss,death;float pulse;unsigned quality,mood,pad;};
struct Params{uint32_t width,height,casterCount,fixtureCount,tracing,tileWidth,sourceMode,pad;float dt;uint32_t reset,mask,spawns;EffectSpawn commands[stv::host::kEffectSpawnCapacity];
 int floorX,floorY,panX,panY;float brassDt;unsigned clearBrass,foregroundCount,hudCount;
 F4 foreground[96]; F4 fixtures[20]; ShadowCaster casters[420];HudRect hud[420];F4 bounds,gates;HudRect solids[420];unsigned tick,flowCount,visualLevels,roomMood;F4 vent,flowEvents[64];HudRect floorRect;int hudBanks[420];
 CinemaParams cinema,previousCinema;unsigned floorPan;float particleLag;unsigned fullResFx,padding;HudRect recesses[32];unsigned recessCount,recessPad[3];F4 casterLag[420];
 F4 fixtureDir[10]; float fixtureInner[12]; F4 studioAim;};
struct Display{float sw,sh,dw,dh;uint32_t mode;float glow,sharpen,curvature,dx,dy,pad[2];float hitFlash,vignette,chromatic,padding2;uint32_t sourceMode;float hdrOn,bloomStrength,hiResDxr;float zoom,volSmoothScale,padD1,padD2;F4 heroRect[2];F4 heroLight;};
static_assert(sizeof(Display)==144);
struct DisplayFxGpu{uint32_t waveCount,beamCount;float anamorphicStrength,eyeExposure;F4 waves[8];F4 beamStart[16];F4 beamColor[16];F4 postOptics,postTemporal,postBroadcast,postMood,footMarker[markers::fighters],rimShift[markers::fighters];uint32_t rimInk[markers::fighters][4];};
static_assert(sizeof(DisplayFxGpu)==16+8*16+16*16+16*16+4*16+markers::fighters*3*16);
struct ActiveWave{float x,y,age,maxAge,yield;};
struct ShowOverlayGpu{F4 showRect;F4 crossRect[2];float showPan[2],showSourceSize[2];float showZoom,showPad[3];};
static_assert(sizeof(ShowOverlayGpu)==80);
struct CombatGlyphGpu {float x,y,dx,dy,strength;uint32_t kind,family,color;};
struct CombatParamsGpu {uint32_t count,tileWidth,tileCapacity,padding;};
struct SubframeParamsGpu {float particleLag;uint32_t backPass;uint32_t pad[2];};
static_assert(sizeof(SubframeParamsGpu)==16);
// Must match cbuffer GiParams in resident_effects.hlsl.
struct GiParamsGpu {uint32_t level,levels,enabled;float emitHeight;float gain,emit,flatten,falloff;
 float occlude,spriteBounce,bounceScale,fogGain;int32_t cameraX,cameraY;float padA;uint32_t padB;
 uint32_t emitterCount,fogOn;float fogHaze,fogSmoke;F4 emitters[64];F4 emitterColor[24];};
static_assert(sizeof(GiParamsGpu)==80+64*16+24*16);
// Must match cbuffer PoolParams in resident_effects.hlsl (native-grid room light).
struct PoolParamsGpu {uint32_t lamps,allLamps;float amount,pad;F4 ambient[2],scale[2],balance[2];GpuLight lights[RoomLightRig::MaxLights];};
static_assert(sizeof(PoolParamsGpu)==16+6*16+320*16);
static_assert(sizeof(Params)<=65536,"Params must fit one D3D11 constant buffer");
// Must match PoolSlots/TileWords in resident_effects.hlsl (fire bank 1696..3743, gore bank 3744..5791, never binned).
constexpr unsigned kPoolSlots=5792,kBinnedSlots=3744,kTileWords=121,kCursorWords=11;
constexpr uint32_t kGiLevels=6; // 1365 px ray reach covers the 547 px light map
}

// Benchmark-only GPU interval timer (D3D11 timestamps). Results are read back
// non-blocking, several frames later, so it never stalls the pipeline.
struct GpuInterval{
 struct Slot{ComPtr<ID3D11Query> disjoint,begin,end;bool pending{};};
 std::array<Slot,8> slots{};unsigned next{};int open{-1};double sumMs{},maxMs{};uint64_t count{};
 void start(ID3D11Device* device,ID3D11DeviceContext* c){
  if(open>=0)return;Slot& slot=slots[next];collect(c,slot,true);
  if(!slot.disjoint){D3D11_QUERY_DESC d{D3D11_QUERY_TIMESTAMP_DISJOINT,0};D3D11_QUERY_DESC t{D3D11_QUERY_TIMESTAMP,0};
   if(FAILED(device->CreateQuery(&d,&slot.disjoint))||FAILED(device->CreateQuery(&t,&slot.begin))||FAILED(device->CreateQuery(&t,&slot.end))){slot={};return;}}
  c->Begin(slot.disjoint.Get());c->End(slot.begin.Get());open=int(next);next=(next+1)%slots.size();
 }
 void stop(ID3D11DeviceContext* c){if(open<0)return;Slot& slot=slots[size_t(open)];c->End(slot.end.Get());c->End(slot.disjoint.Get());slot.pending=true;open=-1;}
 void collect(ID3D11DeviceContext* c,Slot& slot,bool wait){
  if(!slot.pending)return;D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj{};UINT64 a{},b{};
  for(int tries=0;;++tries){if(c->GetData(slot.disjoint.Get(),&dj,sizeof dj,0)==S_OK&&c->GetData(slot.begin.Get(),&a,sizeof a,0)==S_OK&&c->GetData(slot.end.Get(),&b,sizeof b,0)==S_OK)break;if(!wait||tries>2000){slot.pending=false;return;}SwitchToThread();}
  slot.pending=false;if(dj.Disjoint||!dj.Frequency||b<a)return;const double ms=1000.0*double(b-a)/double(dj.Frequency);sumMs+=ms;maxMs=std::max(maxMs,ms);++count;
 }
};
// Development pass probe (STV_PASS_TIMING): timestamps between compose passes,
// read back immediately. Off in the player unless the variable is set.
struct PassProbe{
 static constexpr int N=12;ComPtr<ID3D11Query> dj;std::array<ComPtr<ID3D11Query>,N> ts;int used{};bool on=GetEnvironmentVariableW(L"STV_PASS_TIMING",nullptr,0)>0;
 std::array<double,N> sum{},peak{},last{};uint64_t frames{};
 void begin(ID3D11Device* d,ID3D11DeviceContext* c){if(!on)return;if(!dj){D3D11_QUERY_DESC q{D3D11_QUERY_TIMESTAMP_DISJOINT,0},t{D3D11_QUERY_TIMESTAMP,0};d->CreateQuery(&q,&dj);for(auto& x:ts)d->CreateQuery(&t,&x);}c->Begin(dj.Get());used=0;mark(c,0);}
 void mark(ID3D11DeviceContext* c,int i){if(!on||!dj||i>=N)return;c->End(ts[size_t(i)].Get());used=std::max(used,i+1);}
 void end(ID3D11DeviceContext* c){if(!on||!dj)return;c->End(dj.Get());D3D11_QUERY_DATA_TIMESTAMP_DISJOINT q{};HRESULT hr=S_FALSE;while((hr=c->GetData(dj.Get(),&q,sizeof q,0))==S_FALSE)SwitchToThread();if(FAILED(hr)||q.Disjoint||!q.Frequency)return;
  std::array<UINT64,N> v{};for(int i=0;i<used;++i){while((hr=c->GetData(ts[size_t(i)].Get(),&v[size_t(i)],sizeof(UINT64),0))==S_FALSE)SwitchToThread();if(FAILED(hr))return;}
  for(int i=1;i<used;++i){const double ms=v[size_t(i)]>=v[size_t(i-1)]?1000.0*double(v[size_t(i)]-v[size_t(i-1)])/double(q.Frequency):0;last[size_t(i)]=ms;sum[size_t(i)]+=ms;peak[size_t(i)]=std::max(peak[size_t(i)],ms);}++frames;}
};
// Data folder searched for the optional desk-magazine cover (set by the player).
static std::wstring g_menuMagDir;
struct ResidentEffects::Impl {
 ComPtr<ID3D11Device> device;ComPtr<ID3D11DeviceContext> ctx;
 DxrLighting hardware;
 RoomLightRig roomLighting;
 ParticleField fine;
 // Gore, fire, sparks and brass at display resolution, with the light the composite gives the room's stain film.
 FxLayers fullFx;double fxSeconds{};float nativeSecondsLeft{};
 RoomLayer roomSurfaces;std::span<const uint16_t> pendingRoom;
 ComPtr<ID3D11ShaderResourceView> filmLightSRV;ComPtr<ID3D11UnorderedAccessView> filmLightUAV;
 std::array<ComPtr<ID3D11ComputeShader>,18> cs;
 // Uncapped smooth motion: the page composed without world sprites, object
 // tags at output resolution, nearby moving tags and per-object motion.
 ComPtr<ID3D11Texture2D> backIndices,outputBack,outputBackHdr,motionTagTex,motionNearTex[2];ComPtr<ID3D11Buffer> motionBuffer;
 ComPtr<ID3D11ShaderResourceView> backSRV,outputBackSRV,outputBackHdrSRV,motionTagSRV,motionNearSRV[2],motionSRV;
 ComPtr<ID3D11UnorderedAccessView> outputBackUAV,outputBackHdrUAV,motionNearUAV[2];
 int motionW{},motionH{},backW{},backH{},motionTagShift{-1},motionTagCopyW{},motionTagCopyH{},motionTagsUp{-1};
 std::array<std::vector<uint16_t>,2> motionTagRows;   // for the page as drawn and the one without shadow blobs; motionTagsUp is the one on the GPU
 std::span<const uint16_t> pendingTags,pendingBack;std::span<const float> pendingMotion,pendingMotionExt;
 bool motionValid{};float motionLag{};unsigned fxTick{};
 markers::Feet playerFeet{};
 ComPtr<ID3D11ShaderResourceView> markerSRV;
 F4 heroRects[2]{};F4 heroLight{};   // player search rects and key-light lean for the display-resolution rim spill
 // CPU copies for re-placing sprite-attached effects between game frames (8 floats/tag: step4 + ext4).
 std::vector<float> motionCpu;std::array<CombatGlyphGpu,kCombatGlyphCapacity> heldGlyphs{};CombatParamsGpu heldCombat{};
 unsigned heldCombatTiles{};bool glyphsShifted{};
 // The last game-frame composite's inputs, kept so draw() can re-run particle
 // binning and the composite between game frames (particles at display rate).
 struct ComposeInputs {
  std::array<ComPtr<ID3D11ShaderResourceView>,14> srvs;ComPtr<ID3D11ShaderResourceView> bodies,giCascade,giLuma;
  ID3D11ShaderResourceView* dxr{};bool gi{},valid{};unsigned binGroups{};float frameDt{},lag{};
 } composed;
 std::unique_ptr<Params> composedParams=std::make_unique<Params>();
 bool dxrHeld{};
 // Radiance cascade bounce light: emitter/bounce/luminance fields (mipped) and a
 // ping-pong pair of cascade textures (radiance_cascades in resident_effects.hlsl).
 ComPtr<ID3D11Texture2D> giEmitTex,giBounceTex,giLumaTex,giCascadeTex[2];
 ComPtr<ID3D11ShaderResourceView> giEmitSRV,giBounceSRV,giLumaSRV,giCascadeSRV[2];
 ComPtr<ID3D11UnorderedAccessView> giEmitUAV,giBounceUAV,giLumaUAV,giCascadeUAV[2];
 // Procedural surface micro-normals/roughness, 2x edge-aware A-Trous denoiser,
 // linear HDR output, 4-mip Dual-Kawase HDR bloom pyramid, anamorphic lens streaks,
 // and half-res 2D wave-equation liquid ripple simulation.
 ComPtr<ID3D11Texture2D> surfaceTex,dxrDenoiseTex[2],dxrSpecDenoiseTex,outputHdr,bloomTex[4],anamorphicTex,rippleTex[2];
 ComPtr<ID3D11ShaderResourceView> surfaceSRV,dxrDenoiseSRV[2],dxrSpecDenoiseSRV,outputHdrSRV,bloomSRV[4],anamorphicSRV,rippleSRV[2];
 ComPtr<ID3D11UnorderedAccessView> surfaceUAV,dxrDenoiseUAV[2],dxrSpecDenoiseUAV,outputHdrUAV,rippleUAV[2];
 ComPtr<ID3D11RenderTargetView> bloomRTV[4],anamorphicRTV;
 int denoiseW{},denoiseH{},bloomW[4]{},bloomH[4]{},anamorphicW{},anamorphicH{},rippleW{},rippleH{};
 unsigned rippleRead{};bool rippleActive{};
 bool composedHdr{};uint64_t hdrSerial{},bloomSerial{~uint64_t(0)};
 ComPtr<ID3D11Buffer> giConstants,subframeConstants,bloomConstants,showOverlayConstants,displayFxConstants;
 std::array<ComPtr<ID3D11Buffer>,kGiLevels> giLevelCB;
 int giW{},giH{};ComPtr<ID3D11ShaderResourceView> lastGi[2];
 // Native-grid room light (lightPools): half size, floor layer above wall layer.
 ComPtr<ID3D11Texture2D> poolTex;ComPtr<ID3D11ShaderResourceView> poolLightSRV;ComPtr<ID3D11UnorderedAccessView> poolLightUAV;
 ComPtr<ID3D11Buffer> poolConstants;int poolW{},poolH{};bool poolsReady{};
 std::array<uint16_t,420> casterTags{};   // motion tag under each shadow caster, found once per game frame
 float fireLiveUntil{},poolSecondsLeft{};
 ComPtr<ID3D11VertexShader> vs;ComPtr<ID3D11PixelShader> ps,bloomDownPS,bloomUpPS,anamorphicPS,overlayPS,showOverlayPS;
 std::vector<ActiveWave> activeWaves;float eyeExposure{1.f};
 uint32_t currentRoomTheme{};float postClock{},empPulse{},radialPulse{},lastPostDt{1.f/60.f};
 std::array<F4,16> displayBeamStart{},displayBeamColor{};uint32_t displayBeamCount{};
 ComPtr<ID3D11Texture2D> showTex,crossTex;
 ComPtr<ID3D11ShaderResourceView> showSRV,crossSRV;
 int showTexW{},showTexH{};uint64_t showUploadedSerial{~uint64_t(0)};
 bool showActive{};std::vector<uint32_t> showStaging;int showPendingW{},showPendingH{};uint64_t showPendingSerial{};
 std::array<ResidentEffects::CrosshairGpu,2> crosshairs{};
 uint32_t crossUploadedKey{~uint32_t(0)};
 ComPtr<ID3D11BlendState> addBlend;
 // Main-menu live arena (resident_menu.hlsl): HDR scene at an adaptive
 // internal size, upscaled with bloom/tonemap; GDI menu glass blends over it.
 ComPtr<ID3D11PixelShader> menuScenePS,menuBlitPS,menuGlowPS,menuPosterPS,replayPS;
 // Room-clear replay ring: composed frames (before picture filters), one slice per game frame.
 ComPtr<ID3D11Texture2D> replayRing;ComPtr<ID3D11ShaderResourceView> replaySRV;std::vector<ComPtr<ID3D11RenderTargetView>> replayRTV;
 std::vector<uint64_t> replayTags;unsigned replayHead{};int replayW{},replayH{},replaySW{},replaySH{};bool replayFailed{};
 bool replayRecord{};uint64_t replayTag{},replayLast=~uint64_t(0);ResidentEffects::ReplayView replayView{};ComPtr<ID3D11Buffer> replayConstants;
 // Pinned best-moment clip: a bounded copy of the ring slices around the room's
 // best kill cluster, taken while those frames are still present.
 ComPtr<ID3D11Texture2D> clipTex;ComPtr<ID3D11ShaderResourceView> clipSRV;std::vector<uint64_t> clipTags;bool clipReady{},replaySourceLogged{};
 ComPtr<ID3D11Texture2D> menuGlow;ComPtr<ID3D11RenderTargetView> menuGlowRTV;ComPtr<ID3D11ShaderResourceView> menuGlowSRV;
 // GPU time of the scene pass steers its internal resolution (CPU-side
 // paint time includes the GDI overlay and says nothing about the GPU).
 struct MenuTimer{ComPtr<ID3D11Query> dj,a,b;bool pending{};};
 std::array<MenuTimer,4> menuTimers;int menuTimerSlot{};float menuAuto{.25f},menuBudget{6};int menuUntimed{};ComPtr<ID3D11Buffer> menuConstants;ComPtr<ID3D11BlendState> overlayBlend,fadeBlend;float fadeLevel{1};ComPtr<ID3D11Buffer> overlayConstants;float overlayAlpha{1};
 ComPtr<ID3D11Texture2D> menuHdr;ComPtr<ID3D11RenderTargetView> menuRTV;ComPtr<ID3D11ShaderResourceView> menuSRV;int menuW{},menuH{};
 bool menuScene{},menuStatic{};float menuTime{},menuScale{1},menuCalm{};
 ComPtr<ID3D11Texture2D> menuPoster;ComPtr<ID3D11ShaderResourceView> menuPosterSRV;bool menuPosterTried{};float menuPosterAspect{16.f/9.f}; // static main-menu poster (3D booth off)
 ComPtr<ID3D11Texture2D> menuMag;ComPtr<ID3D11ShaderResourceView> menuMagSRV;bool menuMagTried{}; // desk magazine cover from the data folder
 int menuFeedSlots{},menuLeaders{},menuPhrases{};ComPtr<ID3D11Texture2D> menuFeed;ComPtr<ID3D11ShaderResourceView> menuFeedSRV; // ROM title frame on the monitors
 ComPtr<ID3D11Buffer> constants,displayConstants,combatConstants,pool,tiles,lights,cursors,combatGlyphs,combatTiles;
 ComPtr<ID3D11ShaderResourceView> poolSRV,tileSRV,lightSRV,inputSRV,outputSRV,illumSRV,overlaySRV,combatGlyphSRV,combatTileSRV;
 ComPtr<ID3D11UnorderedAccessView> poolUAV,tileUAV,lightUAV,cursorUAV,outputUAV,illumUAV;
 ComPtr<ID3D11Texture2D> indices,palette;
 ComPtr<ID3D11ShaderResourceView> shadowSRV,dynamicShadowSRV,receiverSRV;
 ComPtr<ID3D11UnorderedAccessView> shadowUAV,dynamicShadowUAV,receiverUAV;
 ComPtr<ID3D11ShaderResourceView> indicesSRV,paletteSRV;
 int indexWidth{},indexHeight{};
 // Sprite pixels for ray-traced billboard silhouettes, one bit per light-map pixel.
 std::vector<uint32_t> coverageBits;bool coverageValid{};
 ComPtr<ID3D11Texture2D> shadowlessIndices;
 ComPtr<ID3D11ShaderResourceView> shadowlessSRV;
 bool hasShadowlessFrame{}, usesShadowlessFrame{};
 std::vector<uint16_t> softenedIndices;
 // Room-space coverage survives transient particle resets and presentation resizes.
 ComPtr<ID3D11Texture2D> floorTexture,stainTexture;
 ComPtr<ID3D11Texture2D> bodyTexture;
 ComPtr<ID3D11ShaderResourceView> bodySRV;
 ComPtr<ID3D11UnorderedAccessView> bodyUAV;
 ComPtr<ID3D11Buffer> bodyConstants;
 std::vector<EnemyRemains> pendingBodies;
 ComPtr<ID3D11Buffer> corpseConstants;
 std::vector<PlayerCorpse> pendingCorpses;
 ComPtr<ID3D11ShaderResourceView> stainSRV,flowSRV[2];
 ComPtr<ID3D11UnorderedAccessView> stainUAV,flowUAV[2];
 unsigned flowRead{};bool flowActive{};unsigned lastParticleMask{}; // categories live in the pool last frame
 ComPtr<ID3D11ShaderResourceView> floorSRV;
 ComPtr<ID3D11UnorderedAccessView> floorUAV;
 int floorLeft{},floorTop{},floorRight{},floorBottom{},cameraX{},cameraY{};
 HudRect worldFloor{};
 uint32_t floorRoom{};uint64_t floorFrame{};bool inArena{};
 bool syncMotion{};
 unsigned sourceMode{};bool pixelCoverage{};
 ComPtr<ID3D11Texture2D> input,output,illum,screen,overlayTexture,postInput;
 ComPtr<ID3D11ShaderResourceView> postSRV;
 ComPtr<ID3D11RenderTargetView> target,postRTV;
 ComPtr<ID3D11RasterizerState> raster;ComPtr<ID3D11SamplerState> sampler;
 ComPtr<ID3D11Texture2D> filteredTexture;ComPtr<ID3D11RenderTargetView> filteredRTV;ComPtr<ID3D11ShaderResourceView> filteredSRV;int fw{},fh{};
 ComPtr<IDXGISwapChain1> swap;
 ComPtr<IDXGISwapChain2> swap2;
 bool supportsTearing{},useTearing{},retryPresent{},lastOverlay{},oneShot{},lastOccluded{};
 uint64_t presentRetries{};
 // Display-paced presentation: the swap chain owns a waitable object that is
 // signaled when a queued frame is retired (including variable refresh, where
 // the display follows the app's rate). The host waits on it instead of
 // polling Present(DO_NOT_WAIT).
 HANDLE frameLatency{};
 bool chainLatency{};    // current swap chain was created with the waitable flag
 mutable uint64_t pacedOut{};
 bool presentPacing{};   // opt-in: interactive play waits for the display
 ULONGLONG lastPresentAttempt{};
 // Frame-latency accounting: each Present must consume exactly one release of
 // the waitable object. A paint that presents without a prior wait (menus,
 // toasts, message-pump WM_PAINT) takes a slot if one is free, else it is
 // owed, and the next paced wait repays it before another frame is queued.
 // Without this the object's count grows and frames are presented in pairs
 // (0 ms then two refreshes), which shows as judder on a VSync display.
 bool latencyCredit{};unsigned latencyDebt{};
 void settleLatency(){
  if(!presentPacing||!frameLatency||oneShot)return;
  if(latencyCredit){latencyCredit=false;return;}
  if(WaitForSingleObject(frameLatency,0)!=WAIT_OBJECT_0&&latencyDebt<2)++latencyDebt;
 }
 // A swap chain cannot enter exclusive fullscreen once it carries the
 // frame-latency waitable flag, so the chain is recreated when the mode changes.
 void closeLatency(){if(frameLatency){CloseHandle(frameLatency);frameLatency=nullptr;}latencyCredit=false;latencyDebt=0;}
 void releaseChain(){leaveExclusive();swap.Reset();swap2.Reset();closeLatency();chainLatency=false;target.Reset();screen.Reset();window=nullptr;cw=ch=0;}
 // The display retires a frame at its own rate. An occluded/background window
 // may never retire one, so a slow fallback keeps presenting instead of
 // freezing until the window is visible again. The object is consumed by the
 // wait, so the host checks it exactly once per present attempt.
 bool presentReady() const {
  if(!frameLatency)return true;
  if(WaitForSingleObject(frameLatency,0)==WAIT_OBJECT_0)return true;
  ++pacedOut;
  return lastPresentAttempt && GetTickCount64()-lastPresentAttempt>250;
 }
 // Unlocked frame rate stays in the borderless window; the flip swap chain
 // tears instead of entering DXGI exclusive fullscreen.
 bool wantExclusive{},inExclusive{},exclusiveFailed{};long exclusiveError{};uint64_t exclusiveRequests{},exclusiveEntries{};
 void leaveExclusive(){if(swap&&inExclusive)swap->SetFullscreenState(FALSE,nullptr);inExclusive=false;}
 void applyExclusive(HWND hwnd,int w,int h){
  if(!swap||!hwnd)return;
  const bool want=wantExclusive&&!exclusiveFailed;
  BOOL fs=FALSE;swap->GetFullscreenState(&fs,nullptr);inExclusive=fs!=FALSE;
  if(inExclusive==want)return;
  if(want)++exclusiveRequests;
  if(const HRESULT hr=swap->SetFullscreenState(want?TRUE:FALSE,nullptr);FAILED(hr)){if(want){exclusiveFailed=true;exclusiveError=long(hr);}return;}
  if(want)++exclusiveEntries;
  inExclusive=want;cw=ch=0;resizeTarget(hwnd,w,h); // DXGI asks for ResizeBuffers after every transition
 }
 PassProbe passes;GpuInterval gpuCompose,gpuDisplay;bool gpuTiming=GetEnvironmentVariableW(L"STV_HOST_FRAMES",nullptr,0)>0;
 uint64_t postFrame=~uint64_t(0);int postGlow=-1,postSharpen=-1,postMarker=-1,postRim=-1;float postLag=-1.f;
 // The CRT chain input (postSRV) changes only with the source frame (or with
 // sub-frame motion when uncapped FPS is active).
 uint64_t chainPost=~uint64_t(0),postSerial=0;int chainMode=-1;void* chainHandle=nullptr;
 ImpactDirectorState director{},prevDirector{};
 std::array<uint32_t,kCombatTileMax*kCombatTileCapacity> combatTileIndices{};
 int sw{},sh{},cw{},ch{};HWND window{};uint64_t serial=~uint64_t(0),reads{},frame{};
 bool initialized{},overlayPending{};std::string failure,name;
 HDC uiDC{};HBITMAP uiBitmap{};HGDIOBJ uiOld{};void* uiPixels{};
 // Overlay pixels written by GDI on the previous overlay frame. Only that
 // area is cleared, and only it plus this frame's GDI bounds are uploaded.
 RECT uiDirty{};bool uiContent{};int failedPreset{-1};int chainW{},chainH{};
 HMODULE library{};
 PFN_libra_preset_create presetCreate{};PFN_libra_preset_free presetFree{};
 PFN_libra_d3d11_filter_chain_create_deferred chainCreate{};
 PFN_libra_d3d11_filter_chain_free chainFree{};PFN_libra_d3d11_filter_chain_frame chainFrame{};
 int shownFilter{},shownPath{};uint64_t chainFrames{}; // diagnostic: what the last game picture actually used
 PFN_libra_error_free errorFree{};PFN_libra_error_write errorWrite{};PFN_libra_error_free_string errorFreeString{};
 // librashader's own message (missing file, failing pass, compiler output) reaches the player log.
 std::string libraFailure(const char* what,libra_error_t& e){std::string m=what;char* text=nullptr;if(errorWrite&&errorWrite(e,&text)==0&&text){m+=": ";m+=text;errorFreeString(&text);}errorFree(&e);if(m.size()>600)m.resize(600);return m;}
 struct Prepared {libra_d3d11_filter_chain_t chain{};ComPtr<ID3D11CommandList> commands;int mode{};std::string error;};
 libra_d3d11_filter_chain_t chain{};int requested{},active{};std::future<Prepared> preparing;
 ~Impl(){leaveExclusive();closeLatency();if(preparing.valid()){auto p=preparing.get();if(p.chain)chainFree(&p.chain);}if(chain)chainFree(&chain);destroyUI();}
 // librashader_d3d11.dll stays loaded for the process: its worker threads can
 // still be running library code after the chain is freed, and FreeLibrary
 // then makes them execute unmapped memory (an intermittent crash under load).
 void destroyUI(){if(uiDC){SelectObject(uiDC,uiOld);DeleteObject(uiBitmap);DeleteDC(uiDC);uiDC=nullptr;}uiDirty={};uiContent=false;}
 template<class T>void load(T& fn,const char* symbol){fn=reinterpret_cast<T>(GetProcAddress(library,symbol));if(!fn)throw std::runtime_error(std::string("Missing shader runtime entry: ")+symbol);}
 template<typename T>
 void updateDynamic(ID3D11Buffer* buf,const T* data,size_t bytes){
  D3D11_MAPPED_SUBRESOURCE m{};
  if(SUCCEEDED(ctx->Map(buf,0,D3D11_MAP_WRITE_DISCARD,0,&m))){
   std::memcpy(m.pData,data,bytes);
   ctx->Unmap(buf,0);
  }
 }
 template<typename T>
 void updateDynamic(ID3D11Buffer* buf,const T& value){updateDynamic(buf,&value,sizeof(T));}
 void dynamicCB(unsigned byteWidth,ComPtr<ID3D11Buffer>& dst,const char* what){
  D3D11_BUFFER_DESC d{};d.ByteWidth=byteWidth;d.Usage=D3D11_USAGE_DYNAMIC;d.BindFlags=D3D11_BIND_CONSTANT_BUFFER;d.CPUAccessFlags=D3D11_CPU_ACCESS_WRITE;
  check(device->CreateBuffer(&d,nullptr,dst.ReleaseAndGetAddressOf()),what);
 }
 void dynamicStructured(unsigned n,unsigned stride,ComPtr<ID3D11Buffer>& buffer,ComPtr<ID3D11ShaderResourceView>& srv,const char* what){
  D3D11_BUFFER_DESC d{};d.ByteWidth=n*stride;d.Usage=D3D11_USAGE_DYNAMIC;d.BindFlags=D3D11_BIND_SHADER_RESOURCE;d.CPUAccessFlags=D3D11_CPU_ACCESS_WRITE;
  d.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;d.StructureByteStride=stride;
  check(device->CreateBuffer(&d,nullptr,buffer.ReleaseAndGetAddressOf()),what);
  check(device->CreateShaderResourceView(buffer.Get(),nullptr,srv.ReleaseAndGetAddressOf()),what);
 }
 void init(){
  if(initialized)return;if(device)throw std::runtime_error("GPU initialization failed; restart required");
  // Hybrid laptops list the integrated GPU first. Ask DXGI for the
  // high-performance adapter so ray tracing and CRT chains use the dGPU.
  ComPtr<IDXGIAdapter1> preferred;
  {ComPtr<IDXGIFactory6> factory;if(SUCCEEDED(CreateDXGIFactory2(0,IID_PPV_ARGS(&factory))))
    factory->EnumAdapterByGpuPreference(0,DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE,IID_PPV_ARGS(&preferred));}
  D3D_FEATURE_LEVEL level;
  HRESULT created=preferred?D3D11CreateDevice(preferred.Get(),D3D_DRIVER_TYPE_UNKNOWN,nullptr,0,nullptr,0,D3D11_SDK_VERSION,&device,&level,&ctx):E_FAIL;
  if(FAILED(created)){device.Reset();ctx.Reset();created=D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,0,nullptr,0,D3D11_SDK_VERSION,&device,&level,&ctx);}
  check(created,"Hardware D3D11");
  if(level<D3D_FEATURE_LEVEL_11_0)throw std::runtime_error("Feature level 11 required");
  ComPtr<IDXGIDevice> dx;device.As(&dx);ComPtr<IDXGIAdapter> ad;dx->GetAdapter(&ad);DXGI_ADAPTER_DESC desc{};ad->GetDesc(&desc);char text[256];WideCharToMultiByte(CP_UTF8,0,desc.Description,-1,text,sizeof(text),nullptr,nullptr);name=text;
  static_assert(std::size(resident_shader::compute) == std::tuple_size_v<decltype(cs)>);
  for(size_t i=0;i<cs.size();++i){
   const auto& shader=resident_shader::compute[i];
   check(device->CreateComputeShader(shader.data,shader.size,nullptr,&cs[i]),shader.name);
  }
  // Drivers finish compiling a compute shader on its first dispatch (10-15 ms
  // each). Run every pass once now with nothing bound (zero constants, no-op
  // writes) so the first arena frame, kill and blast do not hitch.
  for(auto& shader:cs){ctx->CSSetShader(shader.Get(),nullptr,0);ctx->Dispatch(1,1,1);}
  ctx->CSSetShader(nullptr,nullptr,0);
  {
   D3D11_TEXTURE2D_DESC atlasDesc{};
   atlasDesc.Width=markers::stride;atlasDesc.Height=markers::rows;
   atlasDesc.MipLevels=atlasDesc.ArraySize=atlasDesc.SampleDesc.Count=1;
   atlasDesc.Format=DXGI_FORMAT_B8G8R8A8_UNORM;atlasDesc.Usage=D3D11_USAGE_IMMUTABLE;
   atlasDesc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
   D3D11_SUBRESOURCE_DATA initial{markers::atlas().data(),markers::stride*4,0};
   ComPtr<ID3D11Texture2D> atlas;
   check(device->CreateTexture2D(&atlasDesc,&initial,&atlas),"player marker atlas");
   check(device->CreateShaderResourceView(atlas.Get(),nullptr,&markerSRV),"player marker view");
  }
  check(device->CreateVertexShader(resident_shader::vs,sizeof(resident_shader::vs),nullptr,&vs),"vs");
  check(device->CreatePixelShader(resident_shader::ps,sizeof(resident_shader::ps),nullptr,&ps),"ps");
  check(device->CreatePixelShader(resident_shader::bloomDownPS,sizeof(resident_shader::bloomDownPS),nullptr,&bloomDownPS),"bloomDownPS");
  check(device->CreatePixelShader(resident_shader::bloomUpPS,sizeof(resident_shader::bloomUpPS),nullptr,&bloomUpPS),"bloomUpPS");
  check(device->CreatePixelShader(resident_shader::anamorphicPS,sizeof(resident_shader::anamorphicPS),nullptr,&anamorphicPS),"anamorphicPS");
  check(device->CreatePixelShader(resident_shader::overlayPS,sizeof(resident_shader::overlayPS),nullptr,&overlayPS),"overlayPS");
  check(device->CreatePixelShader(resident_shader::showOverlayPS,sizeof(resident_shader::showOverlayPS),nullptr,&showOverlayPS),"showOverlayPS");
  dynamicCB(sizeof(ShowOverlayGpu),showOverlayConstants,"show overlay params");
  dynamicCB(sizeof(DisplayFxGpu),displayFxConstants,"display fx params");
  dynamicCB(16,bloomConstants,"bloom params");
  {D3D11_BLEND_DESC ab{};auto& rt=ab.RenderTarget[0];rt.BlendEnable=TRUE;rt.SrcBlend=D3D11_BLEND_ONE;rt.DestBlend=D3D11_BLEND_ONE;rt.BlendOp=D3D11_BLEND_OP_ADD;
   rt.SrcBlendAlpha=D3D11_BLEND_ONE;rt.DestBlendAlpha=D3D11_BLEND_ZERO;rt.BlendOpAlpha=D3D11_BLEND_OP_ADD;rt.RenderTargetWriteMask=D3D11_COLOR_WRITE_ENABLE_ALL;
   check(device->CreateBlendState(&ab,&addBlend),"bloom add blend");}
  check(device->CreatePixelShader(resident_shader::menuScenePS,sizeof(resident_shader::menuScenePS),nullptr,&menuScenePS),"menuScenePS");
  check(device->CreatePixelShader(resident_shader::menuBlitPS,sizeof(resident_shader::menuBlitPS),nullptr,&menuBlitPS),"menuBlitPS");
  check(device->CreatePixelShader(resident_shader::menuGlowPS,sizeof(resident_shader::menuGlowPS),nullptr,&menuGlowPS),"menuGlowPS");
  check(device->CreatePixelShader(resident_shader::menuPosterPS,sizeof(resident_shader::menuPosterPS),nullptr,&menuPosterPS),"menuPosterPS");
  check(device->CreatePixelShader(resident_shader::replayPS,sizeof(resident_shader::replayPS),nullptr,&replayPS),"replayPS");
  {D3D11_BUFFER_DESC rb{};rb.ByteWidth=96;rb.BindFlags=D3D11_BIND_CONSTANT_BUFFER;check(device->CreateBuffer(&rb,nullptr,&replayConstants),"replay params");}
  texture(16,1,DXGI_FORMAT_R16G16B16A16_FLOAT,D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE,menuGlow);
  check(device->CreateRenderTargetView(menuGlow.Get(),nullptr,&menuGlowRTV),"menu glow RTV");
  check(device->CreateShaderResourceView(menuGlow.Get(),nullptr,&menuGlowSRV),"menu glow SRV");
  dynamicCB(48,menuConstants,"menu params");
  {D3D11_BLEND_DESC bd{};auto& t=bd.RenderTarget[0];t.BlendEnable=TRUE;t.SrcBlend=D3D11_BLEND_SRC_ALPHA;t.DestBlend=D3D11_BLEND_INV_SRC_ALPHA;t.BlendOp=D3D11_BLEND_OP_ADD;
   t.SrcBlendAlpha=D3D11_BLEND_ONE;t.DestBlendAlpha=D3D11_BLEND_ZERO;t.BlendOpAlpha=D3D11_BLEND_OP_ADD;t.RenderTargetWriteMask=D3D11_COLOR_WRITE_ENABLE_ALL;
   check(device->CreateBlendState(&bd,&overlayBlend),"overlay blend");
   {D3D11_BUFFER_DESC ob{};ob.ByteWidth=16;ob.BindFlags=D3D11_BIND_CONSTANT_BUFFER;check(device->CreateBuffer(&ob,nullptr,&overlayConstants),"overlay fade");}
   t.SrcBlend=t.SrcBlendAlpha=D3D11_BLEND_ZERO;t.DestBlend=t.DestBlendAlpha=D3D11_BLEND_BLEND_FACTOR;
   check(device->CreateBlendState(&bd,&fadeBlend),"fade blend");}
  dynamicCB(sizeof(Params),constants,"params");
  dynamicCB(sizeof(SubframeParamsGpu),subframeConstants,"subframe params");
  dynamicCB(sizeof(GiParamsGpu),giConstants,"GI params");
  for(uint32_t l=0;l<kGiLevels;++l){
   uint32_t initLevel[4]{l,0,0,0};
   D3D11_BUFFER_DESC lb{};lb.ByteWidth=16;lb.Usage=D3D11_USAGE_IMMUTABLE;lb.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
   D3D11_SUBRESOURCE_DATA initData{initLevel,0,0};
   check(device->CreateBuffer(&lb,&initData,&giLevelCB[size_t(l)]),"GI level CB");
  }
  dynamicCB(sizeof(Display),displayConstants,"display params");
  dynamicCB(sizeof(CombatParamsGpu),combatConstants,"combat params");
  structured(kPoolSlots,64,pool,poolSRV,poolUAV);structured(65,16,lights,lightSRV,lightUAV);
  dynamicStructured(kCombatGlyphCapacity,sizeof(CombatGlyphGpu),combatGlyphs,combatGlyphSRV,"combat glyphs");
  dynamicStructured(kCombatTileMax*kCombatTileCapacity,4,combatTiles,combatTileSRV,"combat tiles");
  D3D11_BUFFER_DESC b{};b.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
  b.ByteWidth=sizeof(EffectSpawn)*256;check(device->CreateBuffer(&b,nullptr,&bodyConstants),"enemy body batch");
  b.ByteWidth=sizeof(CorpseBatch);check(device->CreateBuffer(&b,nullptr,&corpseConstants),"player corpse");
  ComPtr<ID3D11ShaderResourceView> unused;structured(kCursorWords,4,cursors,unused,cursorUAV);
  D3D11_RASTERIZER_DESC rd{};rd.FillMode=D3D11_FILL_SOLID;rd.CullMode=D3D11_CULL_NONE;rd.DepthClipEnable=TRUE;check(device->CreateRasterizerState(&rd,&raster),"raster");D3D11_SAMPLER_DESC sd{};sd.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;sd.AddressU=sd.AddressV=sd.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;sd.MaxLOD=D3D11_FLOAT32_MAX;check(device->CreateSamplerState(&sd,&sampler),"linear sampler");fullFx.start(device.Get());roomSurfaces.start(device.Get());initialized=true;
 }
 void ensureGi(int w,int h){
  if(giW==w && giH==h && giEmitTex)return;
  auto mipped=[&](DXGI_FORMAT f,ComPtr<ID3D11Texture2D>& tex,ComPtr<ID3D11ShaderResourceView>& srv,ComPtr<ID3D11UnorderedAccessView>& uav){
   D3D11_TEXTURE2D_DESC d{};d.Width=w;d.Height=h;d.MipLevels=0;d.ArraySize=1;d.Format=f;d.SampleDesc.Count=1;
   d.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS|D3D11_BIND_RENDER_TARGET;
   d.MiscFlags=D3D11_RESOURCE_MISC_GENERATE_MIPS;
   check(device->CreateTexture2D(&d,nullptr,tex.ReleaseAndGetAddressOf()),"GI field");
   check(device->CreateShaderResourceView(tex.Get(),nullptr,srv.ReleaseAndGetAddressOf()),"GI field SRV");
   D3D11_UNORDERED_ACCESS_VIEW_DESC u{};u.Format=f;u.ViewDimension=D3D11_UAV_DIMENSION_TEXTURE2D;
   check(device->CreateUnorderedAccessView(tex.Get(),&u,uav.ReleaseAndGetAddressOf()),"GI field UAV");
  };
  mipped(DXGI_FORMAT_R16G16B16A16_FLOAT,giEmitTex,giEmitSRV,giEmitUAV);
  mipped(DXGI_FORMAT_R16G16B16A16_FLOAT,giBounceTex,giBounceSRV,giBounceUAV);
  mipped(DXGI_FORMAT_R16G16_FLOAT,giLumaTex,giLumaSRV,giLumaUAV);
  int cascadeW=0,cascadeH=0;
  for(uint32_t l=0;l<kGiLevels;++l){
   const int s=1<<l,side=2<<l;
   cascadeW=std::max(cascadeW,((w+s-1)/s+1)*side);cascadeH=std::max(cascadeH,((h+s-1)/s+1)*side);
  }
  for(int i=0;i<2;++i){
   texture(cascadeW,cascadeH,DXGI_FORMAT_R16G16B16A16_FLOAT,D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS,giCascadeTex[i]);
   check(device->CreateShaderResourceView(giCascadeTex[i].Get(),nullptr,giCascadeSRV[i].ReleaseAndGetAddressOf()),"GI cascade SRV");
   check(device->CreateUnorderedAccessView(giCascadeTex[i].Get(),nullptr,giCascadeUAV[i].ReleaseAndGetAddressOf()),"GI cascade UAV");
  }
  giW=w;giH=h;
 }
 // Runs after the DXR map is acquired and the composite inputs are bound.
 // Returns the cascade-0 view the composite reads as indirect irradiance.
 ID3D11ShaderResourceView* runGi(const PcSettings& s,const EffectPacket& packet,int w,int h,int offset,bool filmedFire){
  static constexpr float gain[]{0.f,.45f,.75f,1.f},emit[]{0.f,.7f,.98f,1.26f},flatten[]{0.f,.25f,.4f,.5f};
  static constexpr float haze[]{0.f,.012f,.020f,.028f} /* spotlight & blast shafts: seen in the beam, the room behind stays black */,smoke[]{0.f,.12f,.18f,.26f};
  const int level=std::clamp(s.rt_bounce,0,3),fog=std::clamp(s.vol_light,0,3);
  if(!giConstants)dynamicCB(sizeof(GiParamsGpu),giConstants,"GI params");
  GiParamsGpu g{};g.levels=kGiLevels;g.enabled=level>0;g.gain=gain[level];g.emit=emit[level];g.flatten=flatten[level];
  g.falloff=18.f;g.occlude=.12f;g.spriteBounce=.5f;g.bounceScale=.2f;g.emitHeight=14.f;
  g.fogOn=fog>0 && w<=560;g.fogHaze=haze[fog];g.fogSmoke=smoke[fog];g.fogGain=1.f;
  g.cameraX=packet.camera_x;g.cameraY=packet.camera_y;
  // Emitters come from identified game objects, not from colour: shading on
  // actor sprites must not turn grunts or chrome highlights into lamps.
  auto addEmitter=[&](float x0,float y0,float x1,float y1){
   if(g.emitterCount<std::size(g.emitters) && x1>x0 && y1>y0)g.emitters[g.emitterCount++]={x0+offset,y0,x1+offset,y1};
  };
  // Blast and ground-fire lights radiate from their own colour and power: the
  // procedural fire replaces the stock sprite, so there are no emitter pixels to read.
  // Filmed fire is not on the page at all. There a bright pixel inside its box is a figure, which would glow
  // by itself: a boss flashing white in its own blasts became a white veil. Its direct light does the work.
  for(const auto& blast:packet.dxrLights){
   const bool spot=blast.cosOuter>-1.f;
   if(filmedFire && !spot)continue;
   const float r=spot?std::clamp(blast.radius*.16f,6.f,18.f):std::clamp(blast.radius*.25f,8.f,32.f);
   const float cx=spot?blast.x+blast.dx*r*1.25f:blast.x;
   const float cy=spot?blast.y+blast.dy*r*1.25f:blast.y;
   const uint32_t i=g.emitterCount;
   addEmitter(cx-r,cy-r,cx+r,cy+r);
   if(i<std::size(g.emitterColor) && g.emitterCount>i)
    g.emitterColor[i]={blast.r,blast.g,blast.b,std::clamp(blast.power*(spot?.42f:.38f)/1.5f,0.f,spot?1.4f:.8f)};
  }
  // Projectile boxes follow the emitters (padB of them): they suppress the
  // bright-sprite emission fallback so shots never light the arena.
  for(const auto& shot:packet.lightSources)
   if(g.emitterCount+g.padB<std::size(g.emitters) && shot.w>0 && shot.h>0)
    g.emitters[g.emitterCount+g.padB++]={shot.x-1+offset,shot.y-1,shot.x+shot.w+1+offset,shot.y+shot.h+1};
  auto cb=giConstants.Get();
  ID3D11ShaderResourceView* none[4]{};
  ID3D11UnorderedAccessView* noUav[3]{};
  ctx->CSSetShaderResources(18,4,none);
  lastGi[0]=lastGi[1]=nullptr;
  if(!level){ // volumetric only: the composite reads the fog constants
   updateDynamic(giConstants.Get(),g);ctx->CSSetConstantBuffers(1,1,&cb);
   return nullptr;
  }
  ensureGi(w,h);
  // giScene needs the luminance chain for nothing yet; flatten is applied in the composite.
  g.level=0;updateDynamic(giConstants.Get(),g);ctx->CSSetConstantBuffers(1,1,&cb);
  ID3D11UnorderedAccessView* fields[]{giEmitUAV.Get(),giBounceUAV.Get(),giLumaUAV.Get()};
  ctx->CSSetUnorderedAccessViews(0,3,fields,nullptr);
  ctx->CSSetShader(cs[8].Get(),nullptr,0);ctx->Dispatch((w+7)/8,(h+7)/8,1);
  ctx->CSSetUnorderedAccessViews(0,3,noUav,nullptr);
  ctx->GenerateMips(giEmitSRV.Get());ctx->GenerateMips(giBounceSRV.Get());ctx->GenerateMips(giLumaSRV.Get());
  ID3D11ShaderResourceView* fieldViews[]{giEmitSRV.Get(),giBounceSRV.Get()};
  ctx->CSSetShaderResources(20,2,fieldViews);
  ctx->CSSetShader(cs[9].Get(),nullptr,0);
  int written=-1;
  for(int l=int(kGiLevels)-1;l>=0;--l){
   const int target=written<0?0:written^1;
   auto lcb=giLevelCB[size_t(l)].Get();ctx->CSSetConstantBuffers(4,1,&lcb);
   ctx->CSSetShaderResources(18,1,none);
   auto out=giCascadeUAV[target].Get();ctx->CSSetUnorderedAccessViews(0,1,&out,nullptr);
   auto read=written<0?nullptr:giCascadeSRV[written].Get();ctx->CSSetShaderResources(18,1,&read);
   const int sp=1<<l,side=2<<l;
   ctx->Dispatch((((w+sp-1)/sp+1)*side+7)/8,(((h+sp-1)/sp+1)*side+7)/8,1);
   ctx->CSSetUnorderedAccessViews(0,1,noUav,nullptr);
   written=target;
  }
  ctx->CSSetShaderResources(20,2,none);
  // The composite reads level 0 and the luminance chain with level-0 constants.
  ID3D11ShaderResourceView* result[]{giCascadeSRV[written].Get(),giLumaSRV.Get()};
  ctx->CSSetShaderResources(18,2,result);
  lastGi[0]=result[0];lastGi[1]=result[1];
  return result[0];
 }
 void structured(unsigned n,unsigned stride,ComPtr<ID3D11Buffer>& buffer,ComPtr<ID3D11ShaderResourceView>& srv,ComPtr<ID3D11UnorderedAccessView>& uav){
  D3D11_BUFFER_DESC d{};d.ByteWidth=n*stride;d.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS;d.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;d.StructureByteStride=stride;
  std::vector<uint8_t> zero(d.ByteWidth);D3D11_SUBRESOURCE_DATA data{zero.data(),0,0};check(device->CreateBuffer(&d,&data,buffer.ReleaseAndGetAddressOf()),"structured buffer");check(device->CreateShaderResourceView(buffer.Get(),nullptr,srv.ReleaseAndGetAddressOf()),"structured SRV");check(device->CreateUnorderedAccessView(buffer.Get(),nullptr,uav.ReleaseAndGetAddressOf()),"structured UAV");
 }
 void ensureDenoise(int w,int h){
  const bool hi=w<=560 && h<=256;
  const int dw=hi?w*2:w,dh=hi?h*2:h;
  if(denoiseW==dw && denoiseH==dh && dxrDenoiseTex[0])return;
  for(int i=0;i<2;++i){
   texture(dw,dh,DXGI_FORMAT_R16G16B16A16_FLOAT,D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS,dxrDenoiseTex[i]);
   check(device->CreateShaderResourceView(dxrDenoiseTex[i].Get(),nullptr,dxrDenoiseSRV[i].ReleaseAndGetAddressOf()),"dxr denoise SRV");
   check(device->CreateUnorderedAccessView(dxrDenoiseTex[i].Get(),nullptr,dxrDenoiseUAV[i].ReleaseAndGetAddressOf()),"dxr denoise UAV");
  }
  texture(dw,dh,DXGI_FORMAT_R16G16B16A16_FLOAT,D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS,dxrSpecDenoiseTex);
  check(device->CreateShaderResourceView(dxrSpecDenoiseTex.Get(),nullptr,dxrSpecDenoiseSRV.ReleaseAndGetAddressOf()),"dxr spec denoise SRV");
  check(device->CreateUnorderedAccessView(dxrSpecDenoiseTex.Get(),nullptr,dxrSpecDenoiseUAV.ReleaseAndGetAddressOf()),"dxr spec denoise UAV");
  denoiseW=dw;denoiseH=dh;
 }
 void runSurfaceAndDenoise(int w,int h){
  ensureDenoise(w,h);
  if(!giConstants)dynamicCB(sizeof(GiParamsGpu),giConstants,"GI params");
  ID3D11UnorderedAccessView* noneUav=nullptr;
  ID3D11ShaderResourceView* noneSrv[3]{};
  ctx->CSSetShaderResources(25,3,noneSrv);
  // 1) Procedural surface micro-normals, wetness-coupled PBR roughness & edge class.
  auto sUav=surfaceUAV.Get();ctx->CSSetUnorderedAccessViews(0,1,&sUav,nullptr);
  ctx->CSSetShader(cs[14].Get(),nullptr,0);ctx->Dispatch((w+7)/8,(h+7)/8,1);
  ctx->CSSetUnorderedAccessViews(0,1,&noneUav,nullptr);
  // 2) Edge-aware A-Trous wavelet denoiser on 2x ground irradiance (2 passes) and specular (1 pass).
  auto sSrv=surfaceSRV.Get();ctx->CSSetShaderResources(27,1,&sSrv);
  auto cb=giConstants.Get();ctx->CSSetConstantBuffers(1,1,&cb);
  ctx->CSSetShader(cs[15].Get(),nullptr,0);
  const UINT gx=(UINT(denoiseW)+7)/8,gy=(UINT(denoiseH)+7)/8;
  GiParamsGpu g{};
  // Irradiance pass 1: raw dxrLight -> dxrDenoise[0], stride 1
  g.level=1;g.padA=0.f;g.padB=1;updateDynamic(giConstants.Get(),g);
  auto u0=dxrDenoiseUAV[0].Get();ctx->CSSetUnorderedAccessViews(0,1,&u0,nullptr);
  ctx->Dispatch(gx,gy,1);ctx->CSSetUnorderedAccessViews(0,1,&noneUav,nullptr);
  // Irradiance pass 2: dxrDenoise[0] -> dxrDenoise[1], stride 2
  g.level=2;g.padA=0.f;g.padB=0;updateDynamic(giConstants.Get(),g);
  auto r0=dxrDenoiseSRV[0].Get();ctx->CSSetShaderResources(25,1,&r0);
  auto u1=dxrDenoiseUAV[1].Get();ctx->CSSetUnorderedAccessViews(0,1,&u1,nullptr);
  ctx->Dispatch(gx,gy,1);ctx->CSSetUnorderedAccessViews(0,1,&noneUav,nullptr);
  ctx->CSSetShaderResources(25,1,noneSrv);
  // Specular pass: raw dxrLight[y+512] -> dxrSpecDenoise, stride 1
  g.level=1;g.padA=512.f;g.padB=1;updateDynamic(giConstants.Get(),g);
  auto us=dxrSpecDenoiseUAV.Get();ctx->CSSetUnorderedAccessViews(0,1,&us,nullptr);
  ctx->Dispatch(gx,gy,1);ctx->CSSetUnorderedAccessViews(0,1,&noneUav,nullptr);
  // Bind denoised outputs for giScene & composite.
  ID3D11ShaderResourceView* bound[]{dxrDenoiseSRV[1].Get(),dxrSpecDenoiseSRV.Get(),surfaceSRV.Get()};
  ctx->CSSetShaderResources(25,3,bound);
 }
 void runBloom(const PcSettings& s){
  if(!outputHdrSRV || !bloomRTV[0])return;
  unbind();
  ctx->RSSetState(raster.Get());
  ctx->VSSetShader(vs.Get(),nullptr,0);
  ctx->IASetInputLayout(nullptr);ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
  ctx->OMSetDepthStencilState(nullptr,0);
  auto sam=sampler.Get();ctx->PSSetSamplers(0,1,&sam);
  auto cb=bloomConstants.Get();ctx->PSSetConstantBuffers(6,1,&cb);
  // Downsample pyramid: outputHdr -> mip0 (Karis + soft-knee threshold) -> mip1 -> mip2 -> mip3
  ctx->OMSetBlendState(nullptr,nullptr,~0u);
  ctx->PSSetShader(bloomDownPS.Get(),nullptr,0);
  ID3D11ShaderResourceView* src=outputHdrSRV.Get();
  int srcW=sw,srcH=sh;
  for(int i=0;i<4;++i){
   auto rtv=bloomRTV[i].Get();ctx->OMSetRenderTargets(1,&rtv,nullptr);
   D3D11_VIEWPORT vp{0,0,float(bloomW[i]),float(bloomH[i]),0,1};ctx->RSSetViewports(1,&vp);
   const float bp[4]{1.f/float(srcW),1.f/float(srcH),i==0?1.22f:0.f,0.32f};
   updateDynamic(bloomConstants.Get(),bp,sizeof(bp));
   ctx->PSSetShaderResources(12,1,&src);
   ctx->Draw(3,0);
   ID3D11ShaderResourceView* none=nullptr;ctx->PSSetShaderResources(12,1,&none);
   src=bloomSRV[i].Get();srcW=bloomW[i];srcH=bloomH[i];
  }
  // Additive 9-tap tent upsample: mip3 -> mip2 -> mip1 -> mip0
  ctx->OMSetBlendState(addBlend.Get(),nullptr,~0u);
  ctx->PSSetShader(bloomUpPS.Get(),nullptr,0);
  for(int i=3;i>0;--i){
   auto rtv=bloomRTV[i-1].Get();ctx->OMSetRenderTargets(1,&rtv,nullptr);
   D3D11_VIEWPORT vp{0,0,float(bloomW[i-1]),float(bloomH[i-1]),0,1};ctx->RSSetViewports(1,&vp);
   const float bp[4]{1.f/float(bloomW[i]),1.f/float(bloomH[i]),0.f,0.f};
   updateDynamic(bloomConstants.Get(),bp,sizeof(bp));
   auto upSrc=bloomSRV[i].Get();ctx->PSSetShaderResources(12,1,&upSrc);
   ctx->Draw(3,0);
   ID3D11ShaderResourceView* none=nullptr;ctx->PSSetShaderResources(12,1,&none);
  }
  ctx->OMSetBlendState(nullptr,nullptr,~0u);
  // 1990s broadcast anamorphic horizontal streak flare from the finished bloom mip0.
  if(anamorphicRTV && bloomSRV[0]){
   auto rtv=anamorphicRTV.Get();ctx->OMSetRenderTargets(1,&rtv,nullptr);
   D3D11_VIEWPORT vp{0,0,float(anamorphicW),float(anamorphicH),0,1};ctx->RSSetViewports(1,&vp);
   const float bp[4]{1.f/float(bloomW[0]),1.f/float(bloomH[0]),0.f,0.f};
   updateDynamic(bloomConstants.Get(),bp,sizeof(bp));
   auto src0=bloomSRV[0].Get();ctx->PSSetShaderResources(12,1,&src0);
   ctx->PSSetShader(anamorphicPS.Get(),nullptr,0);
   ctx->Draw(3,0);
   ID3D11ShaderResourceView* none=nullptr;ctx->PSSetShaderResources(12,1,&none);
  }
  unbind();
 }
 void unbind(){ID3D11ShaderResourceView* s[30]{};ID3D11UnorderedAccessView* u[8]{};ctx->CSSetShaderResources(0,16,s);ctx->CSSetShaderResources(25,4,s);ctx->CSSetUnorderedAccessViews(0,8,u,nullptr);ctx->PSSetShaderResources(0,30,s);ctx->OMSetRenderTargets(0,nullptr,nullptr);}
 void texture(int w,int h,DXGI_FORMAT format,unsigned bind,ComPtr<ID3D11Texture2D>& tex){D3D11_TEXTURE2D_DESC d{};d.Width=w;d.Height=h;d.MipLevels=d.ArraySize=1;d.Format=format;d.SampleDesc.Count=1;d.BindFlags=bind;check(device->CreateTexture2D(&d,nullptr,tex.ReleaseAndGetAddressOf()),"texture");}
 void resizeSource(int w,int h){if(w==sw&&h==sh)return;unbind();flowActive=false;rippleActive=false;for(int i=0;i<2;i++){flowSRV[i].Reset();flowUAV[i].Reset();}
  texture(w,h,DXGI_FORMAT_R32_UINT,D3D11_BIND_SHADER_RESOURCE,input);check(device->CreateShaderResourceView(input.Get(),nullptr,inputSRV.ReleaseAndGetAddressOf()),"input SRV");
  texture(w,h,DXGI_FORMAT_R32_UINT,D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS,output);check(device->CreateShaderResourceView(output.Get(),nullptr,outputSRV.ReleaseAndGetAddressOf()),"output SRV");check(device->CreateUnorderedAccessView(output.Get(),nullptr,outputUAV.ReleaseAndGetAddressOf()),"output UAV");
  texture(w,h,DXGI_FORMAT_R16G16B16A16_FLOAT,D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS,outputHdr);check(device->CreateShaderResourceView(outputHdr.Get(),nullptr,outputHdrSRV.ReleaseAndGetAddressOf()),"output HDR SRV");check(device->CreateUnorderedAccessView(outputHdr.Get(),nullptr,outputHdrUAV.ReleaseAndGetAddressOf()),"output HDR UAV");
  texture(w,h,DXGI_FORMAT_R16G16B16A16_FLOAT,D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS,surfaceTex);check(device->CreateShaderResourceView(surfaceTex.Get(),nullptr,surfaceSRV.ReleaseAndGetAddressOf()),"surface SRV");check(device->CreateUnorderedAccessView(surfaceTex.Get(),nullptr,surfaceUAV.ReleaseAndGetAddressOf()),"surface UAV");
  {ComPtr<ID3D11Texture2D> tex;texture(w,h,DXGI_FORMAT_R16G16B16A16_FLOAT,D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS,tex);
   check(device->CreateShaderResourceView(tex.Get(),nullptr,filmLightSRV.ReleaseAndGetAddressOf()),"film light SRV");
   check(device->CreateUnorderedAccessView(tex.Get(),nullptr,filmLightUAV.ReleaseAndGetAddressOf()),"film light UAV");}
  rippleW=std::max(1,(w+1)/2);rippleH=std::max(1,(h+1)/2);rippleRead=0;
  for(int i=0;i<2;++i){
   texture(rippleW,rippleH,DXGI_FORMAT_R16G16_FLOAT,D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS,rippleTex[i]);
   check(device->CreateShaderResourceView(rippleTex[i].Get(),nullptr,rippleSRV[i].ReleaseAndGetAddressOf()),"ripple SRV");
   check(device->CreateUnorderedAccessView(rippleTex[i].Get(),nullptr,rippleUAV[i].ReleaseAndGetAddressOf()),"ripple UAV");
   constexpr float zero[4]{};ctx->ClearUnorderedAccessViewFloat(rippleUAV[i].Get(),zero);
  }
  int bw=w,bh=h;
  for(int i=0;i<4;++i){
   bw=std::max(1,(bw+1)/2);bh=std::max(1,(bh+1)/2);bloomW[i]=bw;bloomH[i]=bh;
   texture(bw,bh,DXGI_FORMAT_R16G16B16A16_FLOAT,D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_RENDER_TARGET,bloomTex[i]);
   check(device->CreateShaderResourceView(bloomTex[i].Get(),nullptr,bloomSRV[i].ReleaseAndGetAddressOf()),"bloom SRV");
   check(device->CreateRenderTargetView(bloomTex[i].Get(),nullptr,bloomRTV[i].ReleaseAndGetAddressOf()),"bloom RTV");
  }
  anamorphicW=bloomW[0];anamorphicH=bloomH[1];
  texture(anamorphicW,anamorphicH,DXGI_FORMAT_R16G16B16A16_FLOAT,D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_RENDER_TARGET,anamorphicTex);
  check(device->CreateShaderResourceView(anamorphicTex.Get(),nullptr,anamorphicSRV.ReleaseAndGetAddressOf()),"anamorphic SRV");
  check(device->CreateRenderTargetView(anamorphicTex.Get(),nullptr,anamorphicRTV.ReleaseAndGetAddressOf()),"anamorphic RTV");
  bloomSerial=~uint64_t(0);
  auto maskTexture=[&](auto& srv,auto& uav){
   ComPtr<ID3D11Texture2D> tex;
   texture(w,h,DXGI_FORMAT_R32_UINT,D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS,tex);
   check(device->CreateShaderResourceView(tex.Get(),nullptr,srv.ReleaseAndGetAddressOf()),"shadow SRV");
   check(device->CreateUnorderedAccessView(tex.Get(),nullptr,uav.ReleaseAndGetAddressOf()),"shadow UAV");
  };
  maskTexture(shadowSRV,shadowUAV);maskTexture(receiverSRV,receiverUAV);
  // 16-bit float pre-CRT handoff eliminates 8-bit shadow/volumetric banding before librashader presets.
  texture(w,h,DXGI_FORMAT_R16G16B16A16_FLOAT,D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_RENDER_TARGET,postInput);check(device->CreateShaderResourceView(postInput.Get(),nullptr,postSRV.ReleaseAndGetAddressOf()),"post SRV");check(device->CreateRenderTargetView(postInput.Get(),nullptr,postRTV.ReleaseAndGetAddressOf()),"post RTV");
  structured(((w+15)/16)*((h+15)/16)*kTileWords,4,tiles,tileSRV,tileUAV);sw=w;sh=h;serial=~uint64_t(0);
 }
 void createSource(int w,int h,DXGI_FORMAT format,ComPtr<ID3D11Texture2D>& tex,ComPtr<ID3D11ShaderResourceView>& view){
  texture(w,h,format,D3D11_BIND_SHADER_RESOURCE,tex);
  check(device->CreateShaderResourceView(tex.Get(),nullptr,view.ReleaseAndGetAddressOf()),"arcade source SRV");
 }
 std::span<const uint16_t> softenTankShadows(std::span<const uint16_t> pixels,int stride,int w,int h,
                                            std::span<const TankShadow> shadows){
  softenedIndices.resize(size_t(w)*h);
  for(int y=0;y<h;++y)
   std::copy_n(pixels.data()+size_t(y)*stride,w,softenedIndices.data()+size_t(y)*w);
  for(const auto& shadow:shadows){
   const int left=std::max(shadow.x,0),right=std::min(shadow.x+shadow.w,w);
   const int top=std::max(shadow.y,25),bottom=std::min(shadow.y+shadow.h,h);
   const uint16_t ink=0x1000|shadow.pen;
   // Compare the visible pen and sprite bit independently of HUD ownership.
   const auto at=[&](int x,int y){return uint16_t(pixels[size_t(y)*stride+x]&0x1fff);};
   for(int y=top;y<bottom;++y)for(int x=left;x<right;++x){
    const uint16_t center=at(x,y);
    if((center&0x1000) && center!=ink)continue;
    if((pixels[size_t(y)*stride+x]&0x9000)==0x8000)continue;            // the front wall
    unsigned dots=0,ground=0;
    uint16_t floorPen=0;
    // Read only the displayed frame, including when smoke or a blast obscures
    // part of the shadow. Never borrow an adjacent foreground sprite's pen.
    for(const auto& [dx,dy]:std::array<std::pair<int,int>,4>{{{-1,0},{1,0},{0,-1},{0,1}}}){
     const int nx=x+dx,ny=y+dy;
     if(nx<left || nx>=right || ny<top || ny>=bottom)continue;
     const auto neighbor=at(nx,ny);
     if(neighbor==ink)++dots;
     if(!(neighbor&0x1000)){
      if(!ground)floorPen=neighbor&0x0fff;
      ++ground;
     }
    }
    if(center==ink && ground>=2 && dots==0){
     bool diagonalDot=false;
     for(int ny=y-1;ny<=y+1;ny+=2)for(int nx=x-1;nx<=x+1;nx+=2)
      if(nx>=left && nx<right && ny>=top && ny<bottom && at(nx,ny)==ink)diagonalDot=true;
     if(diagonalDot)softenedIndices[size_t(y)*w+x]=0x2000|floorPen;
    }else if(!(center&0x1000) && dots>=2)
     softenedIndices[size_t(y)*w+x]=0x2000|center;
   }
  }
  return softenedIndices;
 }
 void ensureMotion(int indexW,int indexH){
  if(motionW!=sw || motionH!=sh){
   unbind();
   texture(sw,sh,DXGI_FORMAT_R32_UINT,D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS,outputBack);
   check(device->CreateShaderResourceView(outputBack.Get(),nullptr,outputBackSRV.ReleaseAndGetAddressOf()),"motion back SRV");
   check(device->CreateUnorderedAccessView(outputBack.Get(),nullptr,outputBackUAV.ReleaseAndGetAddressOf()),"motion back UAV");
   texture(sw,sh,DXGI_FORMAT_R16G16B16A16_FLOAT,D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS,outputBackHdr);
   check(device->CreateShaderResourceView(outputBackHdr.Get(),nullptr,outputBackHdrSRV.ReleaseAndGetAddressOf()),"motion back HDR SRV");
   check(device->CreateUnorderedAccessView(outputBackHdr.Get(),nullptr,outputBackHdrUAV.ReleaseAndGetAddressOf()),"motion back HDR UAV");
   createSource(sw,sh,DXGI_FORMAT_R16_UINT,motionTagTex,motionTagSRV);
   for(int i=0;i<2;i++){
    texture(sw,sh,DXGI_FORMAT_R32G32B32A32_UINT,D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS,motionNearTex[i]);
    check(device->CreateShaderResourceView(motionNearTex[i].Get(),nullptr,motionNearSRV[i].ReleaseAndGetAddressOf()),"motion near SRV");
    check(device->CreateUnorderedAccessView(motionNearTex[i].Get(),nullptr,motionNearUAV[i].ReleaseAndGetAddressOf()),"motion near UAV");
   }
   motionW=sw;motionH=sh;
  }
  if(backW!=indexW || backH!=indexH){createSource(indexW,indexH,DXGI_FORMAT_R16_UINT,backIndices,backSRV);backW=indexW;backH=indexH;}
  if(!motionBuffer)dynamicStructured(ResidentEffects::kMotionTagCapacity*2,16,motionBuffer,motionSRV,"motion buffer");
 }
 // Uploads the motion layer for this page (sourceMode 2 centres the page at +68).
 // page: as the arcade drew it; plain: the same with its tank shadows softened; bare: without its shadow blobs.
 void uploadMotion(int stride,int w,int h,std::span<const uint16_t> page,std::span<const uint16_t> plain,int plainStride,std::span<const uint16_t> bare){
  motionValid=false;
  const auto clear=[&]{pendingTags={};pendingBack={};pendingMotion={};pendingMotionExt={};};
  const size_t need=size_t(h-1)*stride+w;
  if(pendingTags.size()<need || pendingBack.size()<need || pendingMotion.size()<size_t(gsp::object_slots+1)*4){clear();return;}
  ensureMotion(w,h);
  const int shift=sourceMode==2?68:0;
  const int copy_h=std::min(h,sh), copy_w=std::min(w,std::max(0,sw-shift));
  if(motionTagRows[0].size()!=size_t(sw)*sh || motionTagShift!=shift || motionTagCopyW!=copy_w || motionTagCopyH!=copy_h){
   for(auto& rows:motionTagRows)rows.assign(size_t(sw)*sh,0);
   motionTagShift=shift;motionTagCopyW=copy_w;motionTagCopyH=copy_h;
  }
  // Where a page leaves out a figure's stippled shadow it shows floor, which does not glide with the figure.
  for(int k=0;k<2;++k){
   const auto now=k?bare:plain;const int nowStride=k?stride:plainStride;
   if(now.empty())continue;
   for(int y=0;y<copy_h;++y){
    const uint16_t *was=page.data()+size_t(y)*stride,*is=now.data()+size_t(y)*nowStride,*tag=pendingTags.data()+size_t(y)*stride;
    uint16_t* out=motionTagRows[k].data()+size_t(y)*sw+shift;
    for(int x=0;x<copy_w;++x)out[x]=was[x]!=is[x] && !(is[x]&0x1000) ? uint16_t(0) : tag[x];
   }
  }
  motionTagsUp=-1;
  ctx->UpdateSubresource(backIndices.Get(),0,nullptr,pendingBack.data(),stride*2,0);
  const size_t totalEntries=ResidentEffects::kMotionTagCapacity;
  motionCpu.assign(totalEntries*8,0.f);
  const size_t nTags=std::min(totalEntries,pendingMotion.size()/4);
  const size_t nExt=std::min(totalEntries,pendingMotionExt.size()/4);
  for(size_t i=0;i<nTags;++i){
   float* dst=&motionCpu[i*8];
   std::memcpy(dst,&pendingMotion[i*4],4*sizeof(float));
   if(i<nExt){
    std::memcpy(dst+4,&pendingMotionExt[i*4],4*sizeof(float));
   }else{
    dst[4]=0.f;dst[5]=0.f;dst[6]=float(i);dst[7]=0.f;
   }
  }
  for(size_t i=nTags;i<totalEntries;++i){
   float* dst=&motionCpu[i*8];
   dst[2]=1.f;
  }
  // Ensure the stationary foreground tag (object_slots + 1) always has zero motion vector {0,0,1,0}.
  const size_t staticOff=size_t(gsp::object_slots+1)*8;
  motionCpu[staticOff+0]=0.f;motionCpu[staticOff+1]=0.f;motionCpu[staticOff+2]=1.f;motionCpu[staticOff+3]=0.f;
  motionCpu[staticOff+4]=0.f;motionCpu[staticOff+5]=0.f;
  updateDynamic(motionBuffer.Get(),motionCpu.data(),motionCpu.size()*sizeof(float));
  motionValid=true;
  clear();
 }
 void updateArcade(std::span<const uint16_t> pixels,int stride,int w,int h,std::span<const uint32_t> pens,
                   bool wide,bool title,const EffectPacket& packet,const PcSettings& s,bool coverage,
                   std::span<const uint16_t> withoutBlobs){
  if(w<32||w>1024||h<32||h>512||stride<w||pixels.size()<size_t(h-1)*stride+w||pens.size()!=4096||
     (!withoutBlobs.empty() && withoutBlobs.size()<size_t(h-1)*stride+w))
   throw std::runtime_error("Invalid indexed arcade frame");
  const bool padded=wide&&w==410&&h==256;
  init();resizeSource(padded?547:w,h);unbind();
  // Native pages, the title included, keep the live ROM image; wings are
  // derived from it in the shader (title_background.hpp). No artwork ships.
  (void)title;
  pixelCoverage=coverage;sourceMode=padded?2:1;
  if(w!=indexWidth||h!=indexHeight){
   createSource(w,h,DXGI_FORMAT_R16_UINT,indices,indicesSRV);
   shadowlessIndices.Reset();shadowlessSRV.Reset();
   indexWidth=w;indexHeight=h;
  }
  const auto page=pixels;
  hasShadowlessFrame=!withoutBlobs.empty();
  if(hasShadowlessFrame && !shadowlessSRV)
   createSource(w,h,DXGI_FORMAT_R16_UINT,shadowlessIndices,shadowlessSRV);
  if(!paletteSRV)createSource(4096,1,DXGI_FORMAT_R32_UINT,palette,paletteSRV);
  const bool tankShadows=coverage && !packet.tankShadows.empty();
  const bool soften=tankShadows && (s.enhance || s.hardware_rt || s.room_cinema);
  if(soften){
   pixels=softenTankShadows(pixels,stride,w,h,packet.tankShadows);
  }
  const int sourceStride=soften?w:stride;
  ctx->UpdateSubresource(indices.Get(),0,nullptr,pixels.data(),sourceStride*2,0);
  if(hasShadowlessFrame)
   ctx->UpdateSubresource(shadowlessIndices.Get(),0,nullptr,withoutBlobs.data(),stride*2,0);
  coverageValid=coverage && (s.hardware_rt || hasShadowlessFrame);
  if(coverageValid){
   // Bit coverage, packed displayed palette owners (4 bytes/word), and packed
   // RGB565 displayed sprite colors (2 pixels/word) for 2.5D PBR relief & metallic
   // shading in DXR without an extra D3D11/D3D12 sync barrier.
   const int shift=padded?68:0;coverageBits.assign(size_t(h)*(32+256+256),0);
   const auto source=hasShadowlessFrame?withoutBlobs:pixels;
   const int coverageStride=hasShadowlessFrame?stride:sourceStride;
   for(int y=0;y<h;++y){const uint16_t* row=source.data()+size_t(y)*coverageStride;uint32_t* bits=coverageBits.data()+size_t(y)*32;
    uint32_t* owners=coverageBits.data()+size_t(h)*32+size_t(y)*256;
    uint32_t* colors=coverageBits.data()+size_t(h)*(32+256)+size_t(y)*256;
    for(int x=0;x<w;++x)if(row[x]&4096){const int at=x+shift;if(at<1024){
     bits[at>>5]|=1u<<(at&31);owners[at>>2]|=(1u+((row[x]&4032u)>>6))<<((at&3)*8);
     const uint32_t rgb=pens[row[x]&4095u];
     const uint32_t rgb565=(((rgb>>19)&31u)<<11)|(((rgb>>10)&63u)<<5)|((rgb>>3)&31u);
     colors[at>>1]|=rgb565<<((at&1)*16);
    }}}
  }
  ctx->UpdateSubresource(palette.Get(),0,nullptr,pens.data(),4096*4,0);
  uploadMotion(stride,w,h,page,pixels,sourceStride,withoutBlobs);
  roomSurfaces.page(device.Get(),ctx.Get(),s.enhance && s.room_cinema?pendingRoom:std::span<const uint16_t>{},stride,w,h,pens);pendingRoom={};
  compose(packet,s);
 }
 void update(std::span<const uint32_t> pixels,int w,int h,const EffectPacket& packet,const PcSettings& s){
  if(w<32||h<32||w>1024||h>512||pixels.size()!=size_t(w)*h)throw std::runtime_error("Invalid resident source size");init();resizeSource(w,h);unbind();
  pixelCoverage=false;sourceMode=0;coverageValid=false;hasShadowlessFrame=false;motionValid=false;
  ctx->UpdateSubresource(input.Get(),0,nullptr,pixels.data(),w*4,0);
  roomSurfaces.page(device.Get(),ctx.Get(),{},0,0,0,{});pendingRoom={};
  compose(packet,s);
 }
 void prepareBrass(const EffectPacket& packet,Params& p){
  const int x=packet.camera_x,y=packet.camera_y;
  const auto& floor=packet.geometry.floor;
  // WAVE can change before SET_WAVE moves the camera or updates WAVEYX.
  const bool oldOrigin=floor.w>0 && floor.x+x==worldFloor.x && floor.y+y==worldFloor.y;
  const bool continuous=inArena && packet.in_arena && packet.frame>=floorFrame;
  const int aperture=sourceMode==2 ? sw-137 : sw;
  const bool outgoingVisible=worldFloor.w>0 &&
      worldFloor.x+worldFloor.w+30>x && worldFloor.x-30<x+aperture &&
      worldFloor.y+worldFloor.h+15>y && worldFloor.y-44<y+sh;
  const bool departing=packet.roomIntro || floorRoom!=packet.room;
  p.floorPan=continuous && departing && outgoingVisible && (packet.roomIntro || floor.w>0);
  const bool same=continuous && (p.floorPan || oldOrigin || !departing);
  if(p.floorPan){
   p.floorRect=worldFloor;p.floorRect.x-=x;p.floorRect.y-=y;
  }else if(floor.w>0){
   worldFloor=floor;worldFloor.x+=x;worldFloor.y+=y;
  }else if(!same){
   worldFloor={};
  }
  p.clearBrass=!same;
  // Intro resets clear gameplay transients. Keep the visible outgoing effect
  // pools and atlas until the camera has carried the room out of the aperture.
  p.reset=(inArena && !same) || (p.reset && !p.floorPan);
  if(!same){
   pendingBodies.clear();pendingCorpses.clear();
   const int curW=floorRight-floorLeft, curH=floorBottom-floorTop;
   const int needMargin=(p.mask&2048)?144:0;
   // Reuse already-allocated room-decal textures across room transitions (just clear on GPU)
   // instead of destroying and reallocating three large R32_UINT textures mid-pan.
   if(floorTexture && curW>=sw+needMargin*2 && curH>=sh+needMargin*2 && curW<=2048 && curH<=1024){
    constexpr UINT zero[4]{};
    ctx->ClearUnorderedAccessViewUint(floorUAV.Get(),zero);
    ctx->ClearUnorderedAccessViewUint(stainUAV.Get(),zero);
    ctx->ClearUnorderedAccessViewUint(bodyUAV.Get(),zero);
    floorLeft=x-(curW-sw)/2;floorTop=y-(curH-sh)/2;
    floorRight=floorLeft+curW;floorBottom=floorTop+curH;
   }else{
    floorTexture.Reset();floorSRV.Reset();floorUAV.Reset();
    stainTexture.Reset();stainSRV.Reset();stainUAV.Reset();
    bodyTexture.Reset();bodySRV.Reset();bodyUAV.Reset();
   }
  }
  if(same){p.panX=cameraX-x;p.panY=cameraY-y;p.brassDt=float(std::min<uint64_t>(packet.frame-floorFrame,8))*.01827925f;}
  if(packet.in_arena && ((p.mask&(512u|2048u|32768u))||floorTexture)){
   const int margin=(p.mask&2048)?144:0;
   if(!floorTexture || x-margin<floorLeft || y-margin<floorTop || x+sw+margin>floorRight || y+sh+margin>floorBottom){
    // Grow by a full room stride during a pan so floor/stain/body textures
    // reallocate at most once per room transition instead of every 64 pixels.
    int left=x-margin,top=y-margin,right=x+sw+margin,bottom=y+sh+margin;
    if(floorTexture){
     left=std::min(floorLeft,left<floorLeft?left-576:left);top=std::min(floorTop,top<floorTop?top-320:top);
     right=std::max(floorRight,right>floorRight?right+576:right);
     bottom=std::max(floorBottom,bottom>floorBottom?bottom+320:bottom);
    }
    auto growLayer=[&](auto& old,auto& srv,auto& uav){
     ComPtr<ID3D11Texture2D> next;
     texture(right-left,bottom-top,DXGI_FORMAT_R32_UINT,D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS,next);
     check(device->CreateUnorderedAccessView(next.Get(),nullptr,uav.ReleaseAndGetAddressOf()),"room decal UAV");
     check(device->CreateShaderResourceView(next.Get(),nullptr,srv.ReleaseAndGetAddressOf()),"room decal SRV");
     constexpr UINT zero[4]{};ctx->ClearUnorderedAccessViewUint(uav.Get(),zero);
     if(old)ctx->CopySubresourceRegion(next.Get(),0,floorLeft-left,floorTop-top,0,old.Get(),0,nullptr);
     old=next;
    };
    growLayer(floorTexture,floorSRV,floorUAV);growLayer(stainTexture,stainSRV,stainUAV);
    growLayer(bodyTexture,bodySRV,bodyUAV);
    floorLeft=left;floorTop=top;floorRight=right;floorBottom=bottom;
   }
   p.floorX=x-floorLeft;p.floorY=y-floorTop;
   if(p.mask&512u){
    p.foregroundCount=unsigned(std::min(packet.foreground.size(),std::size(p.foreground)));
    for(unsigned i=0;i<p.foregroundCount;i++){
     const auto& obj=packet.foreground[i];p.foreground[i]={obj.x,obj.y,obj.x+obj.w,obj.y+obj.h};
    }
   }
  }
  inArena=packet.in_arena;
  if(!p.floorPan && (!same || !oldOrigin))floorRoom=packet.room;floorFrame=packet.frame;cameraX=x;cameraY=y;
 }
 void stampBodies(const EffectPacket& packet,bool fresh){
  if(fresh)pendingBodies.insert(pendingBodies.end(),packet.remains.begin(),packet.remains.end());
  if(pendingBodies.empty())return;
  struct BodyStamp {float x,y,scale;unsigned oid,seed,upper,lower,flags;};
  std::array<BodyStamp,256> batch{};unsigned count=0;
  auto cb=bodyConstants.Get();auto layer=bodyUAV.Get();
  ctx->CSSetConstantBuffers(2,1,&cb);ctx->CSSetUnorderedAccessViews(0,1,&layer,nullptr);
  ctx->CSSetShader(cs[7].Get(),nullptr,0);
  auto flush=[&](){ctx->UpdateSubresource(bodyConstants.Get(),0,nullptr,batch.data(),0,0);ctx->Dispatch(count,3,1);count=0;};
  std::erase_if(pendingBodies,[&](const EnemyRemains& b){
   // Offscreen kills wait for their patch of floor to enter the atlas.
   if(b.x-72<floorLeft || b.x+72>=floorRight || b.y-72<floorTop || b.y+72>=floorBottom)return false;
   batch[count++]={b.x-floorLeft,b.y-floorTop,b.scale,b.oid,b.seed,std::bit_cast<unsigned>(b.blastDx),std::bit_cast<unsigned>(b.blastDy),b.flags};
   if(count==batch.size())flush();return true;
  });
  if(count)flush();
  layer=nullptr;ctx->CSSetUnorderedAccessViews(0,1,&layer,nullptr);
 }
 // A fallen player stays on the floor for the rest of the room (resident_effects
 // stampCorpse): over the gore already there, under everything that lands later.
 struct CorpseBatch {int rect[4];uint32_t pixels[4096];};
 void stampCorpses(const EffectPacket& packet,bool fresh){
  if(fresh)pendingCorpses.insert(pendingCorpses.end(),packet.corpses.begin(),packet.corpses.end());
  if(pendingCorpses.empty())return;
  auto cb=corpseConstants.Get();auto layer=bodyUAV.Get();
  ctx->CSSetConstantBuffers(2,1,&cb);ctx->CSSetUnorderedAccessViews(0,1,&layer,nullptr);
  ctx->CSSetShader(cs[13].Get(),nullptr,0);
  static CorpseBatch batch{};
  std::erase_if(pendingCorpses,[&](const PlayerCorpse& c){
   if(c.w<1 || c.h<1 || size_t(c.w)*size_t(c.h)>std::size(batch.pixels) || c.pixels.size()!=size_t(c.w)*size_t(c.h))return true;
   // An offscreen fall waits for its patch of floor to enter the atlas.
   if(c.x<floorLeft || c.y<floorTop || c.x+c.w>floorRight || c.y+c.h>floorBottom)return false;
   batch.rect[0]=c.x-floorLeft;batch.rect[1]=c.y-floorTop;batch.rect[2]=c.w;batch.rect[3]=c.h;
   std::copy(c.pixels.begin(),c.pixels.end(),batch.pixels);
   ctx->UpdateSubresource(corpseConstants.Get(),0,nullptr,&batch,0,0);
   ctx->Dispatch(UINT(c.w+7)/8,UINT(c.h+7)/8,1);
   return true;
  });
  layer=nullptr;ctx->CSSetUnorderedAccessViews(0,1,&layer,nullptr);
 }
 void compose(const EffectPacket& packet,const PcSettings& s){
  if(!output)throw std::runtime_error("No captured frame");
  if(gpuTiming)gpuCompose.start(device.Get(),ctx.Get());passes.begin(device.Get(),ctx.Get());
  const int w=sw,h=sh;
  bool fresh=serial!=packet.serial;Params p{};p.width=w;p.height=h;p.sourceMode=sourceMode;p.pad=pixelCoverage;p.tileWidth=(w+15)/16;
  const bool testGfx=s.native_grid();
  // With enhancements off the picture is the arcade's own: no lamps, shading or shadows.
  const bool nativeLight=testGfx && s.enhance;
  p.fullResFx=s.enhance && packet.in_arena && !native_effects_only && fullFx.ready();
  p.dt=fresh?packet.dt:0;p.reset=fresh&&packet.reset;p.mask=s.enhance?((s.particles?1:0)|(s.blood?2:0)|(s.debris?4:0)|(s.smoke?8:0)|(s.fire?16:0)|(s.voxels?32:0)|arena_effect_mask(s)|environment_effect_mask(s))&~(s.ultra_plus?0u:(8u|65536u)):0;
  p.visualLevels=s.enhance?environment_levels(s):0;
  if(s.enhance && s.ultra_plus && packet.in_arena) p.visualLevels|=1u<<14;
  if(testGfx)p.mask&=~(HardwareRayTracingEffectMask|RoomCinemaEffectMask);
  if(nativeLight)p.mask|=TestGraphicsEffectMask;
  p.roomMood=unsigned(room_theme(packet.room))|((packet.room&0xffffu)<<8);
  const int lightOffset=sourceMode==2?68:0;
  if(s.ultra_plus && s.enhance && packet.in_arena){
   p.studioAim={packet.studio.aimX+lightOffset,packet.studio.aimY,
                packet.studio.exit?1.f:0.f,float((s.reduce_motion?1:0)|(s.reduce_flashing?2:0))};
  }
  LightingFrame lighting;
  if(packet.in_arena && packet.geometry.floor.w>0 && packet.geometry.floor.h>0) {
   lighting=roomLighting.build(packet,w,lightOffset);
   // The exit arrow outlives its room: through the scroll it still belongs to the
   // room being left, and to no visible room once that one is off screen.
   if(p.studioAim.z>0){
    if(lighting.previousVisible)p.studioAim.z=2;
    else if(packet.roomIntro && !lighting.holdingOrigin)p.studioAim.z=0;
   }
   auto cinemaParams=[](const RoomLightingLook& look,const std::array<float,4>& floor) {
    const auto& cue=look.cinema;
    const auto quality=std::min(cue.quality,RoomCinemaQualityHigh);
    const auto tint=room_cinema_tint(look.room);
    const float strength=float(quality)*(.025f+.06f*std::max({cue.bossIntro,cue.bossPower,cue.deathPower}));
    return CinemaParams{{floor[0],floor[1],floor[2],floor[3]},
      {1.f+(tint[0]-1.f)*strength,1.f+(tint[1]-1.f)*strength,1.f+(tint[2]-1.f)*strength,strength},
      {cue.bossX,cue.bossY,cue.bossIntro+cue.bossPower,cue.bossPhase},
      {cue.deathX,cue.deathY,cue.deathPower,cue.deathRadius},cue.audioPulse,quality,
      unsigned(room_theme(look.room))|((look.room&0xffffu)<<8),0};
   };
   p.cinema=cinemaParams(lighting.look,lighting.floor);
   if(lighting.previousVisible)p.previousCinema=cinemaParams(lighting.previousLook,lighting.previousFloor);
   if(!testGfx && (p.cinema.quality || p.previousCinema.quality))p.mask|=RoomCinemaEffectMask;
   p.roomMood=p.cinema.mood;
  } else if(!packet.in_arena) {
   roomLighting.reset();
  }
  RoomLayer::Room surfaces;
  if(s.enhance && lighting.floor[2]>0){
   surfaces.on=1;surfaces.now=lighting.floor;if(lighting.previousVisible)surfaces.then=lighting.previousFloor;
   surfaces.world[0]=float(packet.camera_x-lightOffset);surfaces.world[1]=float(packet.camera_y);
   surfaces.margin=unsigned(lightOffset);
   // The first circuit's bare decks are laid with steel plates; the later ones have tiles, mud or stone of their own.
   const auto plates=[](unsigned mood){const unsigned room=mood>>8;return room>0 && room<24?1u:0u;};
   surfaces.themes=(p.cinema.mood&0xffu)|((p.previousCinema.mood&0xffu)<<8)|plates(p.cinema.mood)<<16|plates(p.previousCinema.mood)<<17;
   const auto wear=[](unsigned mood,float(&to)[2]){const unsigned room=mood>>8;to[0]=float(room*397u%1024u);to[1]=float(room*211u%1024u);};
   wear(p.cinema.mood,surfaces.wear);wear(p.previousCinema.mood,surfaces.wearThen);
  }
  roomSurfaces.place(surfaces,s.room_cinema);
  playerFeet=packet.playerFeet;
  heroRects[0]=heroRects[1]={};heroLight={};
  if(testGfx && s.enhance && s.sprite_rim && packet.in_arena){
   for(const auto& c:packet.casters){
    const int pid=int(c.player);
    if(pid<1 || pid>2)continue;
    auto& r=heroRects[pid-1];
    const F4 box{c.x+float(lightOffset)-6,c.y-6,c.x+c.w+float(lightOffset)+6,c.y+c.h+6};
    r=r.z>r.x?F4{std::min(r.x,box.x),std::min(r.y,box.y),std::max(r.z,box.z),std::max(r.w,box.w)}:box;
   }
   heroLight={1.f,packet.geometry.floor.x+packet.geometry.floor.w*.5f,packet.geometry.floor.w*.5f,0.f};
  }
  ID3D11ShaderResourceView* dxr=nullptr;
  composed.valid=false;
  if(dxrHeld){hardware.consumed();dxrHeld=false;}   // the previous frame's map may now be rewritten
  // Every arena room, its entry pan and room-to-room scrolls (room_lighting.cpp).
  if(!testGfx && s.hardware_rt && lighting.floor[2]>0 &&
     hardware.prepare(device.Get(),ctx.Get(),false)){
      static constexpr unsigned fogSteps[]{0,4,6,8};
      lighting.volumetricSteps=fogSteps[std::clamp(s.vol_light,0,3)];
      // Reduced flashing keeps the fire and drops the flash.
      if(s.reduce_flashing)for(auto& light:lighting.lights)if(unsigned(light.pattern)&64u)light.intensity*=.15f;
      dxr=hardware.render(packet,std::move(lighting),w,h,lightOffset,
                          coverageValid?std::span<const uint32_t>(coverageBits):std::span<const uint32_t>());
      if(dxr)p.mask|=HardwareRayTracingEffectMask;
  }
  if(!testGfx && s.hardware_rt && (dxr || !s.ultra_plus)){
   p.mask&=~(1u<<24);
   p.visualLevels&=~(3u<<4);
  }
  // The arcade's stippled shadows give way to ray-traced ones, or on the native grid to
  // the soft cast shadows of the Contact shadows option.
  usesShadowlessFrame=hasShadowlessFrame && (testGfx ? nativeLight && s.contact_shadows>0 && packet.in_arena && !packet.casters.empty()
                                                     : s.hardware_rt && (!s.ultra_plus || dxr));
  auto* arcadeIndices=usesShadowlessFrame?shadowlessSRV.Get():indicesSRV.Get();
  if(motionValid && motionTagsUp!=int(usesShadowlessFrame)){
   motionTagsUp=int(usesShadowlessFrame);
   ctx->UpdateSubresource(motionTagTex.Get(),0,nullptr,motionTagRows[motionTagsUp].data(),sw*2,0);
  }
  p.spawns=fresh&&s.enhance?unsigned(std::min(packet.spawns.size(),stv::host::kEffectSpawnCapacity)):0;
  std::copy_n(packet.spawns.begin(),p.spawns,p.commands);
  if(sourceMode==2)for(unsigned i=0;i<p.spawns;++i)
   if(p.commands[i].kind==10)p.commands[i].x+=68; // centered native aperture
  p.tick=unsigned(packet.frame);fxTick=unsigned(packet.frame);
  if(packet.in_arena && packet.studio.mountY!=0)p.vent={packet.studio.mountX-sw*.5f+66+(sourceMode==2?68.f:0.f),packet.studio.mountY+155,1,0};
  if(p.mask&(2048|32768|65536|(1u<<23)|(1u<<24))){
   p.casterCount=unsigned(std::min(packet.casters.size(),std::size(p.casters)));
   std::copy_n(packet.casters.begin(),p.casterCount,p.casters);
  }
  if(p.mask){
   p.hudCount=unsigned(std::min(packet.hud.size(),std::size(p.hud)));
   for(unsigned i=0;i<p.hudCount;++i){
    p.hud[i]=packet.hud[i];
    const auto& hud=packet.hud[i];
    const int bank=hud.paletteBank+(hud.scorePanel && hud.paletteBank>=0 ? 4096 : 0);
    p.hudBanks[i]=hud.backdrop && bank>=0 ? -2-bank : bank;
   }
  }
  const auto& geo=packet.geometry;
  p.floorRect=geo.floor;
  p.recessCount=unsigned(std::min(geo.recesses.size(),std::size(p.recesses)));
  std::copy_n(geo.recesses.begin(),p.recessCount,p.recesses);
  p.recessPad[0]=unsigned(geo.doorLeft+1);p.recessPad[1]=unsigned(geo.doorRight+1);
  p.bounds={geo.left,geo.top,geo.right,geo.bottom};
  p.gates={geo.gateLeft,geo.gateRight,float(geo.openGates),float(std::min(geo.solids.size(),std::size(p.solids)))};
  std::copy_n(geo.solids.begin(),unsigned(p.gates.w),p.solids);
  // Transient gameplay lights; the native-grid room lamps have their own pass (runPools).
  if(!dxr && s.enhance && packet.in_arena && geo.floor.w>0){
   if(!packet.dxrLights.empty()){
    std::array<RoomLamp,stv::host::MaxGameplayLights> sorted{};
    const size_t n=std::min(packet.dxrLights.size(),sorted.size());
    std::copy_n(packet.dxrLights.begin(),n,sorted.begin());
    std::stable_sort(sorted.begin(),sorted.begin()+n,
                     [](const RoomLamp& a,const RoomLamp& b){return a.power*a.radius>b.power*b.radius;});
    p.fixtureCount=unsigned(std::min<size_t>(n,p.fullResFx?std::size(p.fixtureDir):6));
    for(unsigned i=0;i<p.fixtureCount;++i){
     const auto& l=sorted[i];
     // Beside the filmed fire a blast throws real light: far across the floor and up the figures,
     // and for its first instants over half the room.
     const float flash=s.reduce_flashing?0.f:std::clamp((l.power-.40f)*2.2f,0.f,1.f);
     const float reach=!p.fullResFx?1.f:l.blast?3.1f+.9f*flash:l.fire?1.25f:1.f;
     const float gain=!p.fullResFx?1.f:l.blast?(s.reduce_flashing?2.6f:8.5f):l.fire?2.4f:.80f;
     // A muzzle flash burns in front of the gun.
     const float ahead=p.fullResFx && l.cosOuter>-1.f?12.f:0.f;
     p.fixtures[i*2]={l.x+float(lightOffset)+l.dx*ahead,l.y+l.dy*ahead,l.height,l.radius*reach};
     // Firelight on real surfaces is a softer orange than the flame that throws it.
     const auto soft=[&](float c){return p.fullResFx && (l.blast || l.fire)?.45f*c+.55f*std::sqrt(std::max(c,0.f)):c;};
     p.fixtures[i*2+1]={soft(l.r),soft(l.g),soft(l.b),l.power*gain};
     p.fixtureDir[i]={l.dx,l.dy,l.dz,l.cosOuter};
     p.fixtureInner[i]=l.cosInner;
    }
   }
  }
  if(p.mask&(1024u|65536u)){
   const float flowShift=sourceMode==2?68.f:0.f;
   auto pushFlow=[&](const EffectSpawn& c,unsigned kind){
    if(p.flowCount>=32)return;
    p.flowEvents[2*p.flowCount]={c.x+flowShift,c.y,c.radius,c.power};
    p.flowEvents[2*p.flowCount+1]={float(kind),c.pad0,c.pad1,0};++p.flowCount;
   };
   // Prioritize muzzle jets and blast pressure waves over actor wakes.
   for(unsigned i=0;i<p.spawns && p.flowCount<32;i++){
    const auto& c=p.commands[i];const unsigned kind=unsigned(c.kind);
    if(kind==10 || kind==7 || (kind==15 && c.pad0==2.f) ||
       ((p.mask&65536u) && kind==4 && c.pad1>0))pushFlow(c,kind);
   }
   for(unsigned i=0;i<p.spawns && p.flowCount<32;i++){
    const auto& c=p.commands[i];const unsigned kind=unsigned(c.kind);
    if(kind==17)pushFlow(c,kind);
   }
  }
  prepareBrass(packet,p);
  const float live=p.floorPan?p.brassDt:p.dt;   // the room scrolling away keeps its own clock
  if(p.fullResFx)fullFx.place(device.Get(),ctx.Get(),int(worldFloor.x),int(worldFloor.y),int(worldFloor.w),int(worldFloor.h),cameraX,cameraY,p.clearBrass,live);
  else fullFx.forget();
  fxSeconds=double(packet.frame)*.01827925;
  if(fresh){
   if(p.reset || p.clearBrass || !packet.in_arena){activeWaves.clear();eyeExposure=1.f;empPulse=0.f;radialPulse=0.f;}
   else{
    for(auto& wv:activeWaves){wv.x+=float(p.panX);wv.y+=float(p.panY);wv.age+=live;}
    std::erase_if(activeWaves,[](const ActiveWave& wv){return wv.age>=wv.maxAge;});
   }
   currentRoomTheme=p.roomMood&0xffu;
   const float stepDt=std::clamp(p.dt>0.f?p.dt:1.f/60.f,0.004f,0.05f);
   lastPostDt=stepDt;
   postClock+=stepDt;
   if(postClock>10000.f)postClock-=10000.f;
   float peakWave=0.f;
   if(s.enhance && s.shockwaves && (p.mask&(1u<<7))){
    for(unsigned i=0;i<p.spawns;++i){
     const auto& c=p.commands[i];
     if(unsigned(c.kind)!=7u)continue;
     const float yld=c.radius>0.f?c.radius:1.f;
     if(activeWaves.size()>=8)activeWaves.erase(activeWaves.begin());
     activeWaves.push_back({c.x,c.y,0.f,0.32f*std::sqrt(yld),yld});
     peakWave=std::max(peakWave,yld);
    }
   }
   const float hitImpulse=packet.weaponFx.director.hit_flash;
   const float empTrig=std::clamp((hitImpulse-0.62f)*1.4f+(peakWave>1.55f?0.35f:0.f),0.f,0.85f);
   const float radTrig=std::clamp((peakWave>1.45f?0.42f*std::min(peakWave-0.9f,1.0f):0.f)+std::max(0.f,hitImpulse-0.55f)*0.75f,0.f,0.85f);
   empPulse=std::max(empPulse*std::exp(-stepDt*22.f),empTrig);
   radialPulse=std::max(radialPulse*std::exp(-stepDt*18.f),radTrig);
   if(!s.enhance || !dxr || s.reduce_flashing){eyeExposure=1.f;}
   else{
    float blastPower=packet.weaponFx.director.hit_flash*1.4f;
    for(const auto& l:packet.dxrLights)if(l.cosOuter<=-1.f)blastPower+=l.power;
    const float targetExp=std::clamp(1.03f-0.018f*std::min(blastPower,6.f),0.93f,1.04f);
    eyeExposure+=(targetExp-eyeExposure)*std::min(1.f,std::max(p.dt,0.016f)*6.5f);
   }
   if(p.reset || !packet.in_arena)fireLiveUntil=0.f;
   if((p.reset && p.clearBrass) || !packet.in_arena)poolSecondsLeft=0.f;
   if(!p.floorPan){
    fireLiveUntil=std::max(0.f,fireLiveUntil-p.dt);
    poolSecondsLeft=std::max(0.f,poolSecondsLeft-p.dt);
    nativeSecondsLeft=std::max(0.f,nativeSecondsLeft-p.dt);
   }
   for(unsigned i=0;i<p.spawns;++i){
    const auto& c=p.commands[i];
    const unsigned k=unsigned(c.kind);
    if(k>=32u || !(p.mask&(1u<<k)))continue;
    if(k==4u){
     const float life=c.pad1>0.f?std::max(1.5f,1.15f*(0.85f+0.25f*std::max(c.power,0.22f))):
                      c.pad1<0.f?std::max(1.8f,1.7f*(0.84f+0.24f*std::max(c.power,0.3f))):1.1f;
     if(c.pad1!=0.f)fireLiveUntil=std::max(fireLiveUntil,life+0.1f);
     poolSecondsLeft=std::max(poolSecondsLeft,life+0.1f);
    }else if(k==0u && c.pad1>0.f){
     float life=1.2f;
     if(c.pad0>7.5f)life=1.8f;
     else if(c.pad0>6.5f){life=5.8f;fireLiveUntil=std::max(fireLiveUntil,5.8f);}
     else if(c.pad0>3.5f && c.pad0<4.5f){life=0.3f;fireLiveUntil=std::max(fireLiveUntil,0.3f);}
     else if(c.pad0>2.5f)life=1.1f;
     else if(c.pad0>1.5f)life=1.6f;
     else if(c.pad0>0.5f)life=3.3f;
     poolSecondsLeft=std::max(poolSecondsLeft,life+0.1f);
    }else if(k!=6u && k!=11u && !(k==15u && c.pad0>=5.f)){
     float life=1.0f;
     switch(k){
      case 0: life=0.35f; break;
      case 1: life=7.1f; break;
      case 2: life=6.1f; break;
      case 3: life=4.7f; break;
      case 5: life=7.1f; break;
      case 7: life=0.35f*std::sqrt(std::max(c.radius,1.f)); break;
      case 9: life=3.6f; break;
      case 10: life=1.2f; break;
      case 13: life=7.0f; break;
      case 15: life=0.3f; break;
      case 16: life=3.2f; break;
      case 18: case 19: life=3.0f; break;
      case 20: life=0.8f; break;
      default: life=2.0f; break;
     }
     poolSecondsLeft=std::max(poolSecondsLeft,life+0.1f);
     // Leaking joints and the studio's smoke are drawn by the composite even with the full-resolution layers.
     if(k==3u || k==16u || k==20u)nativeSecondsLeft=std::max(nativeSecondsLeft,life+0.1f);
    }
   }
  }
  updateDynamic(constants.Get(),p);auto cb=constants.Get();ctx->CSSetConstantBuffers(0,1,&cb);
  SubframeParamsGpu sub{0.f,0u,{0,0}};updateDynamic(subframeConstants.Get(),sub);auto scb=subframeConstants.Get();ctx->CSSetConstantBuffers(3,1,&scb);
  if(fresh)prevDirector=director;
  director=packet.weaponFx.director;
  std::array<CombatGlyphGpu,kCombatGlyphCapacity> glyphs{};
  CombatParamsGpu combat{0,unsigned((w+15)/16),kCombatTileCapacity,0};
  const unsigned combatTileCount=unsigned((h+15)/16)*combat.tileWidth;
  const auto addGlyph=[&](float x,float y,float dx,float dy,float strength,uint32_t kind,uint32_t family,uint32_t color){
   if(combat.count>=glyphs.size())return;
   const auto index=combat.count;
   glyphs[combat.count++]={x,y,dx,dy,strength,kind,family,color?color:weapon_fx_signatures[family].color};
   const float minX=std::max(0.f,std::min(x,kind==4?x+dx:x)-10.f);
   const float minY=std::max(0.f,std::min(y,kind==4?y+dy:y)-10.f);
   const float maxX=std::min(float(w-1),std::max(x,kind==4?x+dx:x)+10.f);
   const float maxY=std::min(float(h-1),std::max(y,kind==4?y+dy:y)+10.f);
   if(minX>maxX||minY>maxY)return;
   const unsigned left=unsigned(minX)/16,right=unsigned(maxX)/16;
   const unsigned top=unsigned(minY)/16,bottom=unsigned(maxY)/16;
   for(unsigned ty=top;ty<=bottom;++ty)for(unsigned tx=left;tx<=right;++tx){
    const auto tile=(ty*combat.tileWidth+tx)*kCombatTileCapacity;
    for(unsigned slot=0;slot<kCombatTileCapacity;++slot){
     if(combatTileIndices[tile+slot]!=~uint32_t(0))continue;
     combatTileIndices[tile+slot]=index;
     break;
    }
   }
  };
  const float combatLevel=s.enhance?effect_level(s.combat_feedback):0.f;
  const float signatureLevel=combatLevel*effect_level(s.weapon_signatures);
  if(signatureLevel>0 && packet.weaponFx.event_count>0){
   std::fill_n(combatTileIndices.begin(),combatTileCount*kCombatTileCapacity,~uint32_t(0));
   for(unsigned i=0;i<packet.weaponFx.event_count;++i){
    const auto& event=packet.weaponFx.events[i];
    const auto family=std::min<unsigned>(uint8_t(event.family),5);
    const auto& signature=weapon_fx_signatures[family];
    const float kindScale=event.kind==WeaponFxKind::Muzzle?signature.muzzle:
                          event.kind==WeaponFxKind::Wake?signature.wake:
                          event.kind==WeaponFxKind::Impact?signature.impact:signature.ricochet;
    addGlyph(event.x+(event.kind==WeaponFxKind::Muzzle?lightOffset:0),event.y,event.dx,event.dy,event.strength*kindScale*signatureLevel,
             uint32_t(event.kind),family,event.color);
   }
  }
  if(combat.count){
   updateDynamic(combatGlyphs.Get(),glyphs.data(),sizeof(glyphs));
   updateDynamic(combatTiles.Get(),combatTileIndices.data(),size_t(combatTileCount)*kCombatTileCapacity*4);
  }
  updateDynamic(combatConstants.Get(),combat);
  heldGlyphs=glyphs;heldCombat=combat;heldCombatTiles=combatTileCount;glyphsShifted=false;
  // Extract crisp 4K vector beams/streaks for high-energy weapons, lasers, ricochets & muzzle lances.
  displayBeamCount=0;
  if(s.enhance && dxr && combat.count>0){
   auto pushBeam=[&](float x0,float y0,float x1,float y1,uint32_t rgb,float strength,float halfW){
    if(displayBeamCount>=16 || strength<=0.04f)return;
    const float r=float((rgb>>16)&255)/255.f,g=float((rgb>>8)&255)/255.f,b=float(rgb&255)/255.f;
    const float sGain=std::clamp(strength*1.15f,0.18f,2.1f);
    displayBeamStart[displayBeamCount]={x0,y0,x1,y1};
    displayBeamColor[displayBeamCount]={r*r*sGain,g*g*sGain,b*b*sGain,halfW};
    ++displayBeamCount;
   };
   for(unsigned i=0;i<combat.count && displayBeamCount<16;++i){
    const auto& g=glyphs[i];
    if(g.kind==4){
     pushBeam(g.x,g.y,g.x+g.dx,g.y+g.dy,g.color,g.strength,0.42f+0.09f*float(g.family));
    }else if(g.kind==1 && g.family>=2){
     const float len=std::hypot(g.dx,g.dy);
     if(len>1e-3f){
      const float reach=4.5f+float(g.family)*1.1f;
      pushBeam(g.x,g.y,g.x-(g.dx/len)*reach,g.y-(g.dy/len)*reach,g.color,g.strength*0.85f,0.34f+0.07f*float(g.family));
     }
    }else if(g.kind==3){
     const float len=std::hypot(g.dx,g.dy);
     if(len>1e-3f){
      const float reach=4.2f+float(g.family)*0.6f;
      pushBeam(g.x,g.y,g.x+(g.dx/len)*reach,g.y+(g.dy/len)*reach,g.color,g.strength*0.90f,0.28f);
     }
    }else if(g.kind==0 && g.family>=3){
     const float len=std::hypot(g.dx,g.dy);
     if(len>1e-3f){
      const float reach=4.0f+float(g.family)*0.85f;
      pushBeam(g.x,g.y,g.x+(g.dx/len)*reach,g.y+(g.dy/len)*reach,g.color,g.strength*0.82f,0.36f+0.06f*float(g.family));
     }
    }
   }
  }
  passes.mark(ctx.Get(),1);
  ID3D11UnorderedAccessView* u[]={bodyUAV.Get(),nullptr,poolUAV.Get(),tileUAV.Get(),lightUAV.Get(),cursorUAV.Get(),floorUAV.Get(),stainUAV.Get()};
  const bool falling=fresh && (!pendingBodies.empty() || !packet.remains.empty());
  if(p.fullResFx)u[1]=fullFx.marks();
  constexpr UINT keep=~0u,counts[8]{keep,0,keep,keep,keep,keep,keep,keep};ctx->CSSetUnorderedAccessViews(0,8,u,counts);
  if((p.mask&2048) && packet.in_arena){stampBodies(packet,fresh);stampCorpses(packet,fresh);auto debris=bodyUAV.Get();ctx->CSSetUnorderedAccessViews(0,1,&debris,nullptr);}
  if(flowActive && (p.mask&1024u) && packet.in_arena && !p.reset && !p.clearBrass){
   auto flow=flowSRV[flowRead].Get();auto linear=sampler.Get();
   ctx->CSSetShaderResources(13,1,&flow);ctx->CSSetSamplers(0,1,&linear);
  }
  passes.mark(ctx.Get(),2);ctx->CSSetShader(cs[0].Get(),nullptr,0);ctx->Dispatch((kPoolSlots+63)/64,1,1);ctx->CSSetShader(cs[1].Get(),nullptr,0);ctx->Dispatch(1,1,1);
  // Particles and stains of every spawn command in parallel (one group each).
  if(p.spawns){ctx->CSSetShader(cs[10].Get(),nullptr,0);ctx->Dispatch(p.spawns,8,1);}
  passes.mark(ctx.Get(),3);constexpr UINT emptyTiles[4]{};
  ctx->ClearUnorderedAccessViewUint(tileUAV.Get(),emptyTiles);
  // Run the update pass once more after the last category is switched off, so the
  // pool is emptied (every kind is then disabled) instead of keeping stale particles
  // that would reappear and finish their life when a category is turned back on.
  const unsigned particleMask=(p.mask|lastParticleMask)&((1u<<21)-1);
  // Bin every pool slot except the 32 blast lights, so the fire bank is always drawn.
  composed.binGroups=(particleMask && poolSecondsLeft>0.f)?(kBinnedSlots-32+63)/64:0u;
  if(composed.binGroups){
   ctx->CSSetShader(cs[2].Get(),nullptr,0);ctx->Dispatch(composed.binGroups,1,1);
  }
  if(fresh)lastParticleMask=p.mask&((1u<<21)-1);passes.mark(ctx.Get(),4);
  unbind();
  if(p.fullResFx && fresh)fullFx.stamp(ctx.Get(),constants.Get(),falling || p.spawns || poolSecondsLeft>0.f);
  if((p.mask&(1024u|65536u)) && packet.in_arena){
   const int flowW=(w+1)/2,flowH=(h+1)/2;
   if(!flowSRV[0])for(int i=0;i<2;i++){
    ComPtr<ID3D11Texture2D> tex;texture(flowW,flowH,DXGI_FORMAT_R16G16B16A16_FLOAT,D3D11_BIND_UNORDERED_ACCESS|D3D11_BIND_SHADER_RESOURCE,tex);
    check(device->CreateShaderResourceView(tex.Get(),nullptr,&flowSRV[i]),"smoke SRV");check(device->CreateUnorderedAccessView(tex.Get(),nullptr,&flowUAV[i]),"smoke UAV");
   }
   if(!flowActive || p.reset || p.clearBrass){constexpr float zero[4]{};ctx->ClearUnorderedAccessViewFloat(flowUAV[flowRead].Get(),zero);}
   if(fresh && (p.dt>0 || p.flowCount || (p.floorPan && (p.panX || p.panY)))){
    auto src=flowSRV[flowRead].Get();auto dst=flowUAV[flowRead^1].Get();auto linear=sampler.Get();
    ctx->CSSetSamplers(0,1,&linear);ctx->CSSetShaderResources(13,1,&src);ctx->CSSetUnorderedAccessViews(0,1,&dst,nullptr);
    ctx->CSSetShader(cs[6].Get(),nullptr,0);ctx->Dispatch((flowW+7)/8,(flowH+7)/8,1);unbind();flowRead^=1;
   }
   flowActive=true;
  }else flowActive=false;
  // Real-time 2D liquid wave-equation ripple step (half-res) for wet blood, oil & toxic pools.
  if(packet.in_arena && (p.mask&(2048u|32768u|HardwareRayTracingEffectMask)) && rippleSRV[0]){
   if(!rippleActive || p.reset || p.clearBrass){
    constexpr float zero[4]{};
    ctx->ClearUnorderedAccessViewFloat(rippleUAV[rippleRead].Get(),zero);
   }
   if(fresh && (p.dt>0 || p.spawns>0 || (p.floorPan && (p.panX || p.panY)))){
    auto src=rippleSRV[rippleRead].Get();auto dst=rippleUAV[rippleRead^1].Get();auto linear=sampler.Get();
    ctx->CSSetSamplers(0,1,&linear);ctx->CSSetShaderResources(28,1,&src);ctx->CSSetUnorderedAccessViews(0,1,&dst,nullptr);
    ctx->CSSetShader(cs[16].Get(),nullptr,0);ctx->Dispatch((rippleW+7)/8,(rippleH+7)/8,1);
    unbind();rippleRead^=1;
   }
   rippleActive=true;
  }else rippleActive=false;
  passes.mark(ctx.Get(),5);
  fine.step(device.Get(),ctx.Get(),packet,s,w,h,sourceMode,fresh,p.reset || p.clearBrass,p.floorPan,
            p.panX,p.panY,p.floorRect,flowActive?flowSRV[flowRead].Get():nullptr,
            rippleActive?rippleSRV[rippleRead].Get():nullptr,sampler.Get());
  if(fine.visible()){
   auto originalCB=constants.Get();ctx->CSSetConstantBuffers(0,1,&originalCB);
  }
  passes.mark(ctx.Get(),6);
  // The display pass also reads this mask on frames with no HUD or casters.
  constexpr UINT zeroMask[4]{};
  ctx->ClearUnorderedAccessViewUint(shadowUAV.Get(),zeroMask);
  if(p.casterCount || p.hudCount){
    auto targetMask=shadowUAV.Get();ctx->CSSetUnorderedAccessViews(7,1,&targetMask,nullptr);
    ID3D11ShaderResourceView* casterInputs[]={lightSRV.Get(),arcadeIndices};
    ctx->CSSetShaderResources(4,2,casterInputs);
    if(p.hudCount){ctx->CSSetShader(cs[4].Get(),nullptr,0);ctx->Dispatch(p.hudCount,1,1);}
    if(p.casterCount){
     ctx->ClearUnorderedAccessViewUint(receiverUAV.Get(),zeroMask);
     auto write=receiverUAV.Get();ctx->CSSetUnorderedAccessViews(0,1,&write,nullptr);
     ctx->CSSetShader(cs[5].Get(),nullptr,0);ctx->Dispatch(p.casterCount,1,1);

    }
    unbind();
  }
  ID3D11ShaderResourceView* srvs[]={inputSRV.Get(),nullptr,tileSRV.Get(),poolSRV.Get(),lightSRV.Get(),arcadeIndices,paletteSRV.Get(),motionValid?backSRV.Get():nullptr,floorSRV.Get(),shadowSRV.Get(),nullptr,receiverSRV.Get(),stainSRV.Get(),flowActive?flowSRV[flowRead].Get():nullptr};auto linear=sampler.Get();ctx->CSSetSamplers(0,1,&linear);ctx->CSSetShaderResources(0,14,srvs);
  auto combatSrv=combatGlyphSRV.Get();ctx->CSSetShaderResources(16,1,&combatSrv);
  auto combatTileSrv=combatTileSRV.Get();ctx->CSSetShaderResources(17,1,&combatTileSrv);
  auto combatBuffer=combatConstants.Get();ctx->CSSetConstantBuffers(2,1,&combatBuffer);
  passes.mark(ctx.Get(),7);if(dxr)hardware.acquire();passes.mark(ctx.Get(),8);
  ctx->CSSetShaderResources(15,1,&dxr);
  auto ripSrv=rippleActive?rippleSRV[rippleRead].Get():nullptr;
  ctx->CSSetShaderResources(28,1,&ripSrv);
  if(dxr){runSurfaceAndDenoise(w,h);runGi(s,packet,w,h,sourceMode==2?68:0,p.fullResFx);}
  else{ID3D11Buffer* noGi=nullptr;ctx->CSSetConstantBuffers(1,1,&noGi);}
  passes.mark(ctx.Get(),9);auto bodies=bodySRV.Get();ctx->CSSetShaderResources(14,1,&bodies);
  if(nativeLight)runPools(lighting,w,h);else poolsReady=false;
  std::fill(std::begin(u),std::end(u),nullptr);u[0]=outputHdrUAV.Get();u[1]=outputUAV.Get();u[2]=p.fullResFx?filmLightUAV.Get():nullptr;ctx->CSSetUnorderedAccessViews(0,6,u,nullptr);
  bindPools();ctx->CSSetShaderResources(0,14,srvs);ctx->CSSetShader(cs[3].Get(),nullptr,0);ctx->Dispatch((w+7)/8,(h+7)/8,1);
  if(motionValid){
   // Copy foreground composite first, then re-composite only pixels covered by
   // a world sprite (motionTags != 0) to skip 85-95% of redundant background work.
   ID3D11UnorderedAccessView* noOut[2]{};ctx->CSSetUnorderedAccessViews(0,2,noOut,nullptr);
   ctx->CopyResource(outputBack.Get(),output.Get());
   ctx->CopyResource(outputBackHdr.Get(),outputHdr.Get());
   SubframeParamsGpu subBack{0.f,1u,{0,0}};updateDynamic(subframeConstants.Get(),subBack);
   auto tagSrv=motionTagSRV.Get();ctx->CSSetShaderResources(22,1,&tagSrv);
   ID3D11UnorderedAccessView* backUavs[]{outputBackHdrUAV.Get(),outputBackUAV.Get()};
   ctx->CSSetUnorderedAccessViews(0,2,backUavs,nullptr);
   auto backIndex=backSRV.Get();ctx->CSSetShaderResources(5,1,&backIndex);
   ctx->Dispatch((w+7)/8,(h+7)/8,1);
   unbind();
   ID3D11ShaderResourceView* tagInputs[]={motionTagSRV.Get(),nullptr,motionSRV.Get()};
   ctx->CSSetShaderResources(22,3,tagInputs);
   auto rows=motionNearUAV[0].Get();ctx->CSSetUnorderedAccessViews(0,1,&rows,nullptr);
   ctx->CSSetShader(cs[11].Get(),nullptr,0);ctx->Dispatch((w+7)/8,(h+7)/8,1);
   ID3D11UnorderedAccessView* none=nullptr;ctx->CSSetUnorderedAccessViews(0,1,&none,nullptr);
   auto rowView=motionNearSRV[0].Get();ctx->CSSetShaderResources(23,1,&rowView);
   auto nearUav=motionNearUAV[1].Get();ctx->CSSetUnorderedAccessViews(0,1,&nearUav,nullptr);
   ctx->CSSetShader(cs[12].Get(),nullptr,0);ctx->Dispatch((w+7)/8,(h+7)/8,1);
   ID3D11ShaderResourceView* noTags[3]{};ctx->CSSetShaderResources(22,3,noTags);
  }
  unbind();
  {ID3D11ShaderResourceView* noGi[4]{};ctx->CSSetShaderResources(18,4,noGi);}
  
  passes.mark(ctx.Get(),10);passes.end(ctx.Get());if(gpuTiming)gpuCompose.stop(ctx.Get());
  if(dxr)dxrHeld=true;   // released at the next game-frame compose (see above)
  composedHdr=dxr!=nullptr;++hdrSerial;
  for(size_t i=0;i<composed.srvs.size();++i)composed.srvs[i]=srvs[i];
  composed.bodies=bodySRV;composed.dxr=dxr;composed.gi=dxr && lastGi[0];
  composed.giCascade=composed.gi?lastGi[0]:nullptr;composed.giLuma=composed.gi?lastGi[1]:nullptr;
  composed.frameDt=fresh?packet.dt:0.f;composed.lag=0;
  tagCasters(p);
  *composedParams=p;composed.valid=true;
  serial=packet.serial;++frame;
 }
 // Room lamps of the native-grid picture as a multiplier around 1 (shader lightPools).
 void runPools(const LightingFrame& f,int w,int h){
  const int tw=(w+1)/2,th=((h+1)/2)*2;
  if(poolW!=tw || poolH!=th){
   ID3D11ShaderResourceView* none=nullptr;ctx->CSSetShaderResources(29,1,&none);
   texture(tw,th,DXGI_FORMAT_R16G16B16A16_FLOAT,D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS,poolTex);
   check(device->CreateShaderResourceView(poolTex.Get(),nullptr,poolLightSRV.ReleaseAndGetAddressOf()),"room light SRV");
   check(device->CreateUnorderedAccessView(poolTex.Get(),nullptr,poolLightUAV.ReleaseAndGetAddressOf()),"room light UAV");
   poolW=tw;poolH=th;
  }
  if(!poolConstants)dynamicCB(sizeof(PoolParamsGpu),poolConstants,"room light constants");
  PoolParamsGpu g{};
  const auto four=[](const std::array<float,4>& v){return F4{v[0],v[1],v[2],v[3]};};
  g.ambient[0]={f.mood.ambient[0],f.mood.ambient[1],f.mood.ambient[2],0};
  g.ambient[1]={f.previousMood.ambient[0],f.previousMood.ambient[1],f.previousMood.ambient[2],0};
  g.scale[0]=four(f.exposure.scale);g.scale[1]=four(f.previousExposure.scale);
  g.balance[0]=four(f.exposure.balance);g.balance[1]=four(f.previousExposure.balance);
  g.amount=.80f;
  // The authored lamps lead each room's block; blasts and show cues follow and stay out.
  const size_t outgoing=f.lights.size()-std::min<size_t>(f.previousRoomLights,f.lights.size());
  g.lamps=uint32_t(std::min({size_t(f.rigLights),outgoing,RoomLightRig::MaxRoomLights}));
  std::copy_n(f.lights.begin(),g.lamps,g.lights);
  const size_t old=std::min({size_t(f.previousRigLights),f.lights.size()-outgoing,RoomLightRig::MaxRoomLights});
  std::copy_n(f.lights.begin()+std::ptrdiff_t(outgoing),old,g.lights+g.lamps);
  g.allLamps=g.lamps+uint32_t(old);
  updateDynamic(poolConstants.Get(),g);
  unbind();
  ID3D11ShaderResourceView* none=nullptr;ctx->CSSetShaderResources(29,1,&none);
  auto cb=poolConstants.Get();ctx->CSSetConstantBuffers(5,1,&cb);
  auto out=poolLightUAV.Get();ctx->CSSetUnorderedAccessViews(0,1,&out,nullptr);
  ctx->CSSetShader(cs[17].Get(),nullptr,0);ctx->Dispatch((tw+7)/8,(th+7)/8,1);
  unbind();poolsReady=true;
 }
 void bindPools(){auto view=poolsReady?poolLightSRV.Get():nullptr;ctx->CSSetShaderResources(29,1,&view);}
 // Which moving sprite stands in each caster's box. Between game frames only the offset
 // of that sprite is needed, so the pixels are searched once per game frame.
 void tagCasters(const Params& p){
  casterTags.fill(0);
  if(!motionValid || !(p.visualLevels&(3u<<4)))return;
  const int shift=sourceMode==2?68:0;
  for(unsigned i=0;i<p.casterCount && i<casterTags.size();++i){
   const auto& c=p.casters[i];
   casterTags[i]=spriteTag(int(c.x)+shift,int(c.y),int(c.x+c.w)+shift-1,int(c.y+c.h)-1);
  }
 }
 // Display offset (pixels) of the moving world sprite that covers most of an
 // output-pixel box: where it is drawn `lag` of a video frame before its
 // newest picture (same glide as the display pass).
 bool spriteLag(int x0,int y0,int x1,int y1,float lag,float& ox,float& oy){
  return tagLag(spriteTag(x0,y0,x1,y1),lag,ox,oy);
 }
 uint16_t spriteTag(int x0,int y0,int x1,int y1) const {
  const auto& rows=motionTagRows[motionTagsUp>0?1:0];
  if(!motionValid || rows.size()!=size_t(sw)*sh || motionCpu.size()<ResidentEffects::kMotionTagCapacity*8)return 0;
  x0=std::max(x0,0);y0=std::max(y0,0);x1=std::min(x1,sw-1);y1=std::min(y1,sh-1);
  uint16_t tags[4]{};unsigned hits[4]{};
  for(int y=y0;y<=y1;y+=2)for(int x=x0;x<=x1;x+=2){
   const uint16_t t=rows[size_t(y)*sw+x];if(!t)continue;
   for(int i=0;i<4;++i)if(tags[i]==t || !tags[i]){tags[i]=t;++hits[i];break;}
  }
  int best=0;for(int i=1;i<4;++i)if(hits[i]>hits[best])best=i;
  return hits[best] && tags[best]<ResidentEffects::kMotionTagCapacity?tags[best]:uint16_t(0);
 }
 bool tagLag(uint16_t tag,float lag,float& ox,float& oy) const {
  ox=oy=0;
  if(!tag || motionCpu.size()<ResidentEffects::kMotionTagCapacity*8)return false;
  const float* v=&motionCpu[size_t(tag)*8];
  const float* e=v+4;
  const float f=std::clamp(1.f-(v[3]+1.f-lag)/std::max(v[2],1.f),0.f,1.f);
  ox=e[0]-v[0]*f;oy=e[1]-v[1]*f;
  return ox!=0 || oy!=0;
 }
 // Between game frames: re-bin and re-composite so moving particles are drawn
 // where they were `lag` of a game frame ago (resident simulation unchanged),
 // and contact shadows and weapon muzzle/wake glyphs stay with their gliding sprite.
 void particlePass(float lag){
  if(!composed.valid || std::abs(lag-composed.lag)<.004f)return;
  auto& p=*composedParams;
  // The composite draws few particles itself once the full-resolution layers are on.
  const bool particles=composed.binGroups && composed.frameDt>0 && (!p.fullResFx || nativeSecondsLeft>0);
  const int w=sw,h=sh;
  bool shadows=false,glyphs=false;
  std::array<CombatGlyphGpu,kCombatGlyphCapacity> moved;
  if(motionValid){
   // Skip re-marking when 2D contact shadows are disabled (always off under Hardware
   // Ray Tracing outside the native grid).
   if((p.visualLevels & (3u<<4))!=0){
    for(unsigned i=0;i<p.casterCount && i<casterTags.size();++i){
     float ox,oy;
     tagLag(casterTags[i],lag,ox,oy);
     if(ox!=p.casterLag[i].x || oy!=p.casterLag[i].y)shadows=true;
     p.casterLag[i]={ox,oy,0,0};
    }
   }
   if(heldCombat.count){
    moved=heldGlyphs;bool any=false;
    for(unsigned i=0;i<heldCombat.count;++i){
     auto& g=moved[i];if(g.kind>1)continue;   // muzzle and wake ride their sprite; impacts stay put
     float ox,oy;
     if(spriteLag(int(g.x)-8,int(g.y)-8,int(g.x)+8,int(g.y)+8,lag,ox,oy)){g.x+=ox;g.y+=oy;any=true;}
    }
    glyphs=any || glyphsShifted;glyphsShifted=any;
   }
  }
  if(!particles && !shadows && !glyphs)return;
  composed.lag=lag;
  const float subLag=lag*composed.frameDt;
  unbind();
  if(shadows)updateDynamic(constants.Get(),p);
  auto cb=constants.Get();ctx->CSSetConstantBuffers(0,1,&cb);
  SubframeParamsGpu sub{subLag,0u,{0,0}};updateDynamic(subframeConstants.Get(),sub);
  auto scb=subframeConstants.Get();ctx->CSSetConstantBuffers(3,1,&scb);
  if(glyphs){
   std::fill_n(combatTileIndices.begin(),heldCombatTiles*kCombatTileCapacity,~uint32_t(0));
   for(unsigned index=0;index<heldCombat.count;++index){
    const auto& g=moved[index];const bool seg=g.kind==4;
    const float minX=std::max(0.f,std::min(g.x,seg?g.x+g.dx:g.x)-10.f),minY=std::max(0.f,std::min(g.y,seg?g.y+g.dy:g.y)-10.f);
    const float maxX=std::min(float(w-1),std::max(g.x,seg?g.x+g.dx:g.x)+10.f),maxY=std::min(float(h-1),std::max(g.y,seg?g.y+g.dy:g.y)+10.f);
    if(minX>maxX || minY>maxY)continue;
    for(unsigned ty=unsigned(minY)/16;ty<=unsigned(maxY)/16;++ty)for(unsigned tx=unsigned(minX)/16;tx<=unsigned(maxX)/16;++tx){
     const auto tile=(ty*heldCombat.tileWidth+tx)*kCombatTileCapacity;
     for(unsigned slot=0;slot<kCombatTileCapacity;++slot){
      if(combatTileIndices[tile+slot]!=~uint32_t(0))continue;
      combatTileIndices[tile+slot]=index;break;
     }
    }
   }
   updateDynamic(combatGlyphs.Get(),moved.data(),sizeof(moved));
   updateDynamic(combatTiles.Get(),combatTileIndices.data(),size_t(heldCombatTiles)*kCombatTileCapacity*4);
  }
  if(particles){
   constexpr UINT emptyTiles[4]{};ctx->ClearUnorderedAccessViewUint(tileUAV.Get(),emptyTiles);
   ID3D11UnorderedAccessView* binUavs[]={nullptr,nullptr,poolUAV.Get(),tileUAV.Get()};ctx->CSSetUnorderedAccessViews(0,4,binUavs,nullptr);
   ctx->CSSetShader(cs[2].Get(),nullptr,0);ctx->Dispatch(composed.binGroups,1,1);
   unbind();
  }
  if(shadows){
   // Same marking as the game-frame compose, with the contact shadows re-placed.
   constexpr UINT zeroMask[4]{};
   ctx->ClearUnorderedAccessViewUint(shadowUAV.Get(),zeroMask);
   auto targetMask=shadowUAV.Get();ctx->CSSetUnorderedAccessViews(7,1,&targetMask,nullptr);
   ID3D11ShaderResourceView* casterInputs[]={composed.srvs[4].Get(),composed.srvs[5].Get()};
   ctx->CSSetShaderResources(4,2,casterInputs);
   if(p.hudCount){ctx->CSSetShader(cs[4].Get(),nullptr,0);ctx->Dispatch(p.hudCount,1,1);}
   ctx->ClearUnorderedAccessViewUint(receiverUAV.Get(),zeroMask);
   auto write=receiverUAV.Get();ctx->CSSetUnorderedAccessViews(0,1,&write,nullptr);
   ctx->CSSetShader(cs[5].Get(),nullptr,0);ctx->Dispatch(p.casterCount,1,1);
  }
  unbind();
  ID3D11ShaderResourceView* srvs[14];for(size_t i=0;i<14;++i)srvs[i]=composed.srvs[i].Get();
  bindPools();
  auto linear=sampler.Get();ctx->CSSetSamplers(0,1,&linear);ctx->CSSetShaderResources(0,14,srvs);
  auto combatSrv=combatGlyphSRV.Get();ctx->CSSetShaderResources(16,1,&combatSrv);
  auto combatTileSrv=combatTileSRV.Get();ctx->CSSetShaderResources(17,1,&combatTileSrv);
  auto combatBuffer=combatConstants.Get();ctx->CSSetConstantBuffers(2,1,&combatBuffer);
  ctx->CSSetShaderResources(15,1,&composed.dxr);
  if(composed.dxr){ID3D11ShaderResourceView* den[]{dxrDenoiseSRV[1].Get(),dxrSpecDenoiseSRV.Get(),surfaceSRV.Get()};ctx->CSSetShaderResources(25,3,den);}
  if(composed.gi){auto gcb=giConstants.Get();ctx->CSSetConstantBuffers(1,1,&gcb);ID3D11ShaderResourceView* gi[]{composed.giCascade.Get(),composed.giLuma.Get()};ctx->CSSetShaderResources(18,2,gi);}
  else if(composed.dxr){auto gcb=giConstants.Get();ctx->CSSetConstantBuffers(1,1,&gcb);}   // volumetric constants only
  else{ID3D11Buffer* noGi=nullptr;ctx->CSSetConstantBuffers(1,1,&noGi);}
  auto bodies=composed.bodies.Get();ctx->CSSetShaderResources(14,1,&bodies);
  ID3D11UnorderedAccessView* u[6]{};u[0]=outputHdrUAV.Get();u[1]=outputUAV.Get();u[2]=p.fullResFx?filmLightUAV.Get():nullptr;ctx->CSSetUnorderedAccessViews(0,6,u,nullptr);
  ctx->CSSetShader(cs[3].Get(),nullptr,0);ctx->Dispatch((w+7)/8,(h+7)/8,1);
  if(motionValid){
   ID3D11UnorderedAccessView* noOut[2]{};ctx->CSSetUnorderedAccessViews(0,2,noOut,nullptr);
   ctx->CopyResource(outputBack.Get(),output.Get());
   ctx->CopyResource(outputBackHdr.Get(),outputHdr.Get());
   SubframeParamsGpu subBack{subLag,1u,{0,0}};updateDynamic(subframeConstants.Get(),subBack);
   auto tagSrv=motionTagSRV.Get();ctx->CSSetShaderResources(22,1,&tagSrv);
   ID3D11UnorderedAccessView* backUavs[]{outputBackHdrUAV.Get(),outputBackUAV.Get()};
   ctx->CSSetUnorderedAccessViews(0,2,backUavs,nullptr);
   auto backIndex=backSRV.Get();ctx->CSSetShaderResources(5,1,&backIndex);
   ctx->Dispatch((w+7)/8,(h+7)/8,1);
   ID3D11ShaderResourceView* noTag=nullptr;ctx->CSSetShaderResources(22,1,&noTag);
  }
  unbind();
  {ID3D11ShaderResourceView* none[4]{};ctx->CSSetShaderResources(18,4,none);ID3D11ShaderResourceView* noDxr=nullptr;ctx->CSSetShaderResources(15,1,&noDxr);}
  ++hdrSerial;
 }
 void resizeTarget(HWND hwnd,int w,int h){if(cw==w&&ch==h&&window==hwnd&&target)return;unbind();target.Reset();screen.Reset();destroyUI();
  if(window!=hwnd){leaveExclusive();swap.Reset();swap2.Reset();closeLatency();chainLatency=false;window=hwnd;}
  if(hwnd){
   if(!swap){ComPtr<IDXGIDevice> dx;device.As(&dx);ComPtr<IDXGIAdapter> ad;dx->GetAdapter(&ad);ComPtr<IDXGIFactory2> factory;check(ad->GetParent(IID_PPV_ARGS(&factory)),"DXGI factory");
    ComPtr<IDXGIFactory5> modernFactory;BOOL tearing=FALSE;
    supportsTearing=SUCCEEDED(factory.As(&modernFactory)) && SUCCEEDED(modernFactory->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING,&tearing,sizeof(tearing))) && tearing;
    DXGI_SWAP_CHAIN_DESC1 d{};d.Flags=(supportsTearing?DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING:0)|(presentPacing&&!wantExclusive?DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT:0);d.Width=w;d.Height=h;d.Format=DXGI_FORMAT_B8G8R8A8_UNORM;d.SampleDesc.Count=1;d.BufferUsage=DXGI_USAGE_RENDER_TARGET_OUTPUT;d.BufferCount=3;d.SwapEffect=DXGI_SWAP_EFFECT_FLIP_DISCARD;check(factory->CreateSwapChainForHwnd(device.Get(),hwnd,&d,nullptr,nullptr,&swap),"flip swap chain");factory->MakeWindowAssociation(hwnd,DXGI_MWA_NO_ALT_ENTER);chainLatency=presentPacing&&!wantExclusive;if(chainLatency&&SUCCEEDED(swap.As(&swap2))){swap2->SetMaximumFrameLatency(1);frameLatency=swap2->GetFrameLatencyWaitableObject();}
    ComPtr<IDXGIDevice1> dx1;device.As(&dx1);dx1->SetMaximumFrameLatency(1);
   }else check(swap->ResizeBuffers(3,w,h,DXGI_FORMAT_B8G8R8A8_UNORM,(supportsTearing?DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING:0)|(chainLatency?DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT:0)),"swap resize");
   check(swap->GetBuffer(0,IID_PPV_ARGS(&screen)),"back buffer");
  }else texture(w,h,DXGI_FORMAT_B8G8R8A8_UNORM,D3D11_BIND_RENDER_TARGET,screen);
  check(device->CreateRenderTargetView(screen.Get(),nullptr,&target),"back buffer RTV");cw=w;ch=h;
 }
 void quad(ID3D11RenderTargetView* rtv,int x,int y,int w,int h,const PcSettings& s,float dx=0,float dy=0,
           bool combatPresentation=true,bool allowMotion=true,float zoom=0.f,bool panActive=false){
  const bool testGfx=s.native_grid();
  // Internal modes 8 and 9 copy the finished CRT/Modern image. The prepass
  // has already applied the room grade, grain, dither and fire to that image.
  const bool prefiltered=s.filter>=8;
  const bool useHdr=!testGfx && composedHdr && !prefiltered;
  if(useHdr && bloomSerial!=hdrSerial){
   runBloom(s);
   bloomSerial=hdrSerial;
  }
  unbind();ctx->OMSetRenderTargets(1,&rtv,nullptr);D3D11_VIEWPORT v{float(x),float(y),float(w),float(h),0,1};ctx->RSSetViewports(1,&v);ctx->RSSetState(raster.Get());
  const float overall=s.enhance?effect_level(s.combat_feedback):0;
  const float phase=motionLag>=0?std::clamp(1.f-motionLag,0.f,1.f):1.f;
  const auto mix=[&](float a,float b){return a+(b-a)*phase;};
  // The picture filter always applies: native-grid graphics once forced mode 0
  // here, which silently discarded every filter and the whole CRT shader chain.
  Display d{float(sw),float(sh),float(w),float(h),unsigned(s.filter),testGfx?0.f:float(s.glow),testGfx?0.f:float(s.sharpen),0.f,dx,dy};
  d.hitFlash=!combatPresentation||s.reduce_flashing?0:mix(prevDirector.hit_flash,director.hit_flash)*overall*effect_level(s.hit_flash);
  d.vignette=!combatPresentation||s.reduce_flashing?0:mix(prevDirector.vignette,director.vignette)*overall*effect_level(s.edge_effects);
  d.chromatic=!combatPresentation||s.reduce_flashing?0:mix(prevDirector.chromatic_split,director.chromatic_split)*overall*effect_level(s.edge_effects);
  d.sourceMode=sourceMode;
  d.hdrOn=useHdr?1.f:0.f;
  d.bloomStrength=useHdr?(.14f+float(s.glow)*.07f):0.f;
  d.hiResDxr=(useHdr && sw<=560 && sh<=256 && dxrDenoiseSRV[1])?1.f:0.f;
  const bool fireLive=fireLiveUntil>0.f;
  const bool fullRes=composedParams->fullResFx && s.filter<8;
  d.padding2=(!prefiltered && !testGfx && s.enhance && s.fire && fireLive && !fullRes)?float(fxTick%65536u)+phase:-1.f; // blast fire clock for hiresFire
  d.zoom=std::max(zoom,0.f);
  static constexpr float volHaze[]{0.f,.012f,.020f,.028f};
  d.volSmoothScale=(useHdr && d.hiResDxr>.5f && s.vol_light>0)?volHaze[std::clamp(s.vol_light,0,3)]:0.f;
  d.padD1=testGfx?1.f:0.f;
  if(testGfx && combatPresentation){d.heroRect[0]=heroRects[0];d.heroRect[1]=heroRects[1];d.heroLight=heroLight;}
  d.padD2=(panActive || (dx*dx+dy*dy)>1e-5f)?1.f:0.f;
  const bool moving=motionValid && s.filter<8 && allowMotion && motionLag>=0;
  d.pad[0]=moving?motionLag:0.f;d.pad[1]=moving?1.f:0.f;
  updateDynamic(displayConstants.Get(),d);auto cb=displayConstants.Get();ctx->PSSetConstantBuffers(1,1,&cb);
  DisplayFxGpu fx{};
  if(s.player_marker>0 && s.player_marker<=4 && s.filter<8){
   for(int p=0;p<(s.player_marker==4?markers::fighters:2);++p){
    const auto& foot=playerFeet[p];
    if(!foot.visible)continue;
    float mx=float(foot.x-markers::originX+(sourceMode==2?68:0));
    float my=float(foot.y-markers::originY);
    if(moving && foot.tag && foot.tag<ResidentEffects::kMotionTagCapacity){
     // Forward transform matching the inverse sprite lookup in sampleMoving.
     const auto* m=motionCpu.data()+size_t(foot.tag)*8;
     float rem=std::clamp(1.f-(m[3]+1.f-motionLag)/std::max(1.f,m[2]),0.f,1.f);
     mx+=m[4]-m[0]*rem;my+=m[5]-m[1]*rem;
    }
    if(s.player_marker==4){
     if(foot.bank<0 || !s.pixel_rim_intensity)continue;
     const float x=float(foot.x+(sourceMode==2?68:0)),y=float(foot.y);
     fx.footMarker[p]={x,y,4.f,float(foot.bank)};
     const auto& ink=markers::rim_inks[p];
     fx.rimInk[p][0]=ink.top;fx.rimInk[p][1]=ink.inner;fx.rimInk[p][2]=ink.outer;fx.rimInk[p][3]=ink.corner;
     fx.rimShift[p]={mx+markers::originX-x,my+markers::originY-y,markers::rim_alpha(s.pixel_rim_intensity)/255.f,0.f};
    }else fx.footMarker[p]={mx,my,float(s.player_marker),1.f};
   }
   auto* atlas=markerSRV.Get();
   ctx->PSSetShaderResources(23,1,&atlas);
  }
  fx.anamorphicStrength=(useHdr && s.enhance && !s.reduce_flashing)?(.10f+float(s.glow)*.05f):0.f;
  fx.eyeExposure=(useHdr && s.enhance && !s.reduce_flashing)?eyeExposure:1.f;
  if((useHdr || fullRes) && !s.reduce_motion && s.enhance && s.shockwaves && !activeWaves.empty()){
   for(const auto& wv:activeWaves){
    if(fx.waveCount>=8)break;
    const float t=std::clamp(wv.age/std::max(wv.maxAge,1e-3f),0.f,1.f);
    const float rad=4.f+t*34.f*wv.yield;
    const float amp=(1.f-t)*(1.f-t)*std::min(1.f,t*7.f+0.25f);
    fx.waves[fx.waveCount++]={wv.x,wv.y,rad,amp};
   }
  }
  if(useHdr && s.enhance && displayBeamCount>0){
   fx.beamCount=displayBeamCount;
   std::copy_n(displayBeamStart.begin(),displayBeamCount,fx.beamStart);
   std::copy_n(displayBeamColor.begin(),displayBeamCount,fx.beamColor);
  }
  if(s.enhance && !testGfx){
   const auto lvl=[](int v){return float(std::clamp(v,0,3))/3.f;};
   fx.postOptics={
    (s.shockwaves && s.post_prismatic_waves && !s.reduce_flashing)?1.f:0.f,
    (s.fire && !s.reduce_motion && fireLive)?lvl(s.post_heat_haze):0.f,
    0.f, // set below when the GPU particle layers are ready
    0.f  // unused (studio lens optics removed)
   };
   fx.postTemporal={
    0.f, // unused (phosphor comet trails removed)
    0.f, // unused (per-sprite shutter blur removed)
    (combatPresentation && !s.reduce_motion && !s.reduce_flashing)?lvl(s.post_radial_blur):0.f,
    (combatPresentation && !s.reduce_motion && !s.reduce_flashing)?radialPulse:0.f
   };
   fx.postBroadcast={
    (combatPresentation && !s.reduce_flashing)?lvl(s.post_broadcast_glitch):0.f,
    useHdr?lvl(s.post_halation_grain):0.f,
    prefiltered?0.f:lvl(s.post_halation_grain),
    prefiltered?0.f:lvl(s.post_room_grade)
   };
   fx.postMood={
    float(currentRoomTheme),
    postClock,
    prefiltered?0.f:1.f,
    (combatPresentation && !s.reduce_flashing)?empPulse:0.f
   };
  }else if(testGfx && !prefiltered){
   fx.postMood={float(currentRoomTheme),postClock,1.f,0.f};
  }
  if(fine.visible() && s.enhance && s.particle_budget && s.filter<8){
   fx.postOptics.z=s.reduce_motion?.46f:1.f;
   ID3D11ShaderResourceView* layers[]{fine.detailView(),fine.mistView()};
   ctx->PSSetShaderResources(21,2,layers);
  }
  if(fullRes)fullFx.bind(ctx.Get(),filmLightSRV.Get());else FxLayers::unbind(ctx.Get());
  roomSurfaces.bind(ctx.Get(),s.filter<8 && w>=int(sw)*3/2);
  updateDynamic(displayFxConstants.Get(),fx);auto fcb=displayFxConstants.Get();ctx->PSSetConstantBuffers(8,1,&fcb);
  auto srv=outputSRV.Get();ctx->PSSetShaderResources(0,1,&srv);auto filtered=s.filter==9?postSRV.Get():filteredSRV.Get();ctx->PSSetShaderResources(2,1,&filtered); // mode 9 (Modern clean) shows the post pass; 8 shows the CRT chain
  ID3D11ShaderResourceView* protectedSources[]={usesShadowlessFrame?shadowlessSRV.Get():indicesSRV.Get(),shadowSRV.Get()};
  ctx->PSSetShaderResources(3,2,protectedSources);
  ID3D11ShaderResourceView* motionInputs[]={moving?outputBackSRV.Get():nullptr,moving?motionTagSRV.Get():nullptr,
                                            moving?motionNearSRV[1].Get():nullptr,moving?motionSRV.Get():nullptr};
  ctx->PSSetShaderResources(6,4,motionInputs);
  ID3D11ShaderResourceView* hdrInputs[]={useHdr?outputHdrSRV.Get():nullptr,
                                         (useHdr && moving)?outputBackHdrSRV.Get():nullptr,
                                         useHdr?bloomSRV[0].Get():nullptr,
                                         (useHdr && d.hiResDxr>.5f)?dxrDenoiseSRV[1].Get():nullptr};
  ctx->PSSetShaderResources(10,4,hdrInputs);
  ID3D11ShaderResourceView* displayFxInputs[]={(useHdr && d.hiResDxr>.5f)?dxrSpecDenoiseSRV.Get():nullptr,
                                               useHdr?surfaceSRV.Get():nullptr,
                                               useHdr?anamorphicSRV.Get():nullptr,
                                               useHdr?bloomSRV[3].Get():nullptr,
                                               (useHdr && d.hiResDxr>.5f)?composed.dxr:nullptr};
  ctx->PSSetShaderResources(16,5,displayFxInputs);
  auto sam=sampler.Get();ctx->PSSetSamplers(0,1,&sam);ctx->VSSetShader(vs.Get(),nullptr,0);ctx->PSSetShader(ps.Get(),nullptr,0);ctx->IASetInputLayout(nullptr);ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);ctx->OMSetBlendState(nullptr,nullptr,~0u);ctx->OMSetDepthStencilState(nullptr,0);ctx->Draw(3,0);unbind();
 }
 void ensurePreset(int mode){
  if(mode<5){requested=mode;return;}
  if(failedPreset==mode&&!preparing.valid())return;
  if(!library){wchar_t path[32768];GetModuleFileNameW(nullptr,path,32768);auto dll=std::filesystem::path(path).parent_path()/L"librashader_d3d11.dll";library=LoadLibraryW(dll.c_str());if(!library){failedPreset=mode;throw std::runtime_error("librashader_d3d11.dll unavailable");}
   load(presetCreate,"libra_preset_create");load(presetFree,"libra_preset_free");load(chainCreate,"libra_d3d11_filter_chain_create_deferred");load(chainFree,"libra_d3d11_filter_chain_free");load(chainFrame,"libra_d3d11_filter_chain_frame");load(errorFree,"libra_error_free");load(errorWrite,"libra_error_write");load(errorFreeString,"libra_error_free_string");}
  if(preparing.valid()&&preparing.wait_for(std::chrono::seconds(0))==std::future_status::ready){auto p=preparing.get();if(!p.error.empty()){failedPreset=p.mode;throw std::runtime_error(p.error);}if(chain)chainFree(&chain);ctx->ExecuteCommandList(p.commands.Get(),FALSE);chain=p.chain;active=p.mode;}
  // A missing or broken preset is not recompiled every frame; the Modern
  // GPU path stays in use until another picture mode is chosen.
  if(active==mode||preparing.valid()||failedPreset==mode)return;
  failedPreset=-1;
  requested=mode;
  preparing=std::async(std::launch::async,[this,mode]{Prepared out;out.mode=mode;libra_shader_preset_t preset{};
   try{wchar_t exe[32768];GetModuleFileNameW(nullptr,exe,32768);if(mode>=kVideoFilterCount)throw std::runtime_error("Unknown CRT shader");auto path=std::filesystem::path(exe).parent_path()/"shaders"/"smash"/kCrtShaderPresets[mode-kFirstCrtShaderFilter].file;auto utf=path.u8string();
    auto error=presetCreate(reinterpret_cast<const char*>(utf.c_str()),&preset);if(error)throw std::runtime_error(libraFailure("CRT preset parse failed",error));
    ComPtr<ID3D11DeviceContext> deferred;check(device->CreateDeferredContext(0,&deferred),"preset deferred context");
    filter_chain_d3d11_opt_t options{};options.version=0;error=chainCreate(&preset,device.Get(),deferred.Get(),&options,&out.chain);if(error)throw std::runtime_error(libraFailure("D3D11 CRT compilation failed",error));
    check(deferred->FinishCommandList(FALSE,&out.commands),"preset commands");
   }catch(const std::exception& e){out.error=e.what();if(preset)presetFree(&preset);if(out.chain)chainFree(&out.chain);}
   return out;});
 }
 void drawShowOverlay(int x,int y,int w,int h,float dx,float dy,float zoom){
  const bool hasCross=crosshairs[0].active || crosshairs[1].active;
  if(!showActive && !hasCross)return;
  if(showActive && showPendingW>0 && showPendingH>0 && !showStaging.empty()){
   if(!showTex || showTexW!=showPendingW || showTexH!=showPendingH){
    texture(showPendingW,showPendingH,DXGI_FORMAT_B8G8R8A8_UNORM,D3D11_BIND_SHADER_RESOURCE,showTex);
    check(device->CreateShaderResourceView(showTex.Get(),nullptr,showSRV.ReleaseAndGetAddressOf()),"show overlay SRV");
    showTexW=showPendingW;showTexH=showPendingH;showUploadedSerial=~uint64_t(0);
   }
   if(showUploadedSerial!=showPendingSerial){
    ctx->UpdateSubresource(showTex.Get(),0,nullptr,showStaging.data(),UINT(showTexW*4),0);
    showUploadedSerial=showPendingSerial;
   }
  }
  ShowOverlayGpu g{};
  g.showPan[0]=dx;g.showPan[1]=dy;
  g.showSourceSize[0]=float(sw);g.showSourceSize[1]=float(sh);
  g.showZoom=std::max(zoom,0.f);
  if(showActive && showSRV){
   const float ox=(showTexW<sw)?float((sw-showTexW)/2):0.f;
   g.showRect={ox,0.f,float(showTexW),float(showTexH)};
  }
  if(hasCross){
   const uint32_t key=(crosshairs[0].active?(1u|(uint32_t(crosshairs[0].style)<<1)|(uint32_t(crosshairs[0].flash)<<5)):0u)|
                      ((crosshairs[1].active?(1u|(uint32_t(crosshairs[1].style)<<1)|(uint32_t(crosshairs[1].flash)<<5)):0u)<<8);
   if(!crossTex){
    texture(32,16,DXGI_FORMAT_B8G8R8A8_UNORM,D3D11_BIND_SHADER_RESOURCE,crossTex);
    check(device->CreateShaderResourceView(crossTex.Get(),nullptr,crossSRV.ReleaseAndGetAddressOf()),"crosshair SRV");
    crossUploadedKey=~uint32_t(0);
   }
   if(crossUploadedKey!=key){
    std::array<uint32_t,32*16> tex{};
    std::vector<crosshair::Pixel> tmp;
    for(int p=0;p<2;++p){
     if(!crosshairs[p].active)continue;
     const auto st=crosshair::Style(crosshairs[p].style);
     const auto bm=crosshair::bitmap(st);
     if(!bm.rows)continue;
     tmp.clear();
     crosshair::rasterise(st,p,bm.w/2+1,bm.h/2+1,false,crosshairs[p].flash,tmp);
     for(const auto& px:tmp){
      if(px.x>=0 && px.x<16 && px.y>=0 && px.y<16)
       tex[size_t(px.y)*32+size_t(p*16+px.x)]=0xff000000u|(px.rgb&0x00ffffffu);
     }
    }
    ctx->UpdateSubresource(crossTex.Get(),0,nullptr,tex.data(),32*4,0);
    crossUploadedKey=key;
   }
   for(int p=0;p<2;++p){
    if(!crosshairs[p].active)continue;
    const auto bm=crosshair::bitmap(crosshair::Style(crosshairs[p].style));
    if(!bm.rows)continue;
    g.crossRect[p]={crosshairs[p].cx-float(bm.w/2+1),crosshairs[p].cy-float(bm.h/2+1),float(bm.w+2),float(bm.h+2)};
   }
  }
  updateDynamic(showOverlayConstants.Get(),g);
  unbind();
  auto rtv=target.Get();ctx->OMSetRenderTargets(1,&rtv,nullptr);
  D3D11_VIEWPORT vp{float(x),float(y),float(w),float(h),0,1};ctx->RSSetViewports(1,&vp);
  ctx->RSSetState(raster.Get());
  auto cb=showOverlayConstants.Get();ctx->PSSetConstantBuffers(7,1,&cb);
  ID3D11ShaderResourceView* srvs[2]{showActive?showSRV.Get():nullptr,hasCross?crossSRV.Get():nullptr};
  ctx->PSSetShaderResources(14,2,srvs);
  ctx->VSSetShader(vs.Get(),nullptr,0);ctx->PSSetShader(showOverlayPS.Get(),nullptr,0);
  ctx->IASetInputLayout(nullptr);ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
  ctx->OMSetBlendState(overlayBlend.Get(),nullptr,~0u);ctx->OMSetDepthStencilState(nullptr,0);
  ctx->Draw(3,0);
  ctx->OMSetBlendState(nullptr,nullptr,~0u);
  unbind();
 }
 void draw(HWND hwnd,int width,int height,int x,int y,int w,int h,const PcSettings& s,bool ui,bool one_shot,float dx,float dy,int baseW=0,int baseH=0,float zoom=0.f,bool panActive=false){
  if(!device||(!output&&!menuScene)||width<1||height<1||width>16384||height>16384||uint64_t(width)*height>16777216||w<=0||h<=0)throw std::runtime_error("Invalid resident destination");
  // A nonblocking Present can leave the finished image queued in the back
  // buffer. Retry that image without adding another fullscreen draw ahead of it.
  oneShot=one_shot;
  if(!oneShot && retryPresent && hwnd==window && width==cw && height==ch && ui==lastOverlay)return;
  retryPresent=false;lastOverlay=ui;
  if(gpuTiming)gpuDisplay.start(device.Get(),ctx.Get());
  resizeTarget(hwnd,width,height);applyExclusive(hwnd,width,height);
  if(!menuScene && (x!=0 || y!=0 || w!=width || h!=height)){float black[4]={0,0,0,1};ctx->ClearRenderTargetView(target.Get(),black);}
  ensurePreset(s.filter);
  syncMotion=s.vsync;
  if(!menuScene && motionLag>=0)particlePass(motionLag);
  if(!menuScene && s.enhance && s.particle_budget)fine.render(ctx.Get(),motionLag);
  if(!menuScene && composed.valid && composedParams->fullResFx){
   fullFx.render(device.Get(),ctx.Get(),constants.Get(),poolSRV.Get(),poolsReady?poolLightSRV.Get():nullptr,
                 usesShadowlessFrame?shadowlessSRV.Get():indicesSRV.Get(),sw,sh,baseW>0?baseW:w,baseH>0?baseH:h,
                 composed.binGroups>0,std::max(motionLag,0.f)*composed.frameDt,frame,fxSeconds,s.reduce_flashing,s.reduce_motion);
  }
  // Exclusive fullscreen tears natively; ALLOW_TEARING is invalid there.
  useTearing=supportsTearing&&!s.vsync&&!inExclusive;
  if(menuScene&&menuStatic)drawMenuPoster(width,height);
  else if(menuScene)drawMenuScene(width,height);
  else{
  const bool crtActive=s.filter>=5&&active==s.filter&&chain;
  // The CRT shaders start from the arcade's own pixels.
  if(crtActive || !composed.valid || !roomSurfaces.wanted())roomSurfaces.hide();
  else{
   const bool gliding=motionValid && motionLag>=0 && s.filter<8;
   roomSurfaces.render(device.Get(),ctx.Get(),usesShadowlessFrame?shadowlessSRV.Get():indicesSRV.Get(),paletteSRV.Get(),
                       outputSRV.Get(),composedHdr?outputHdrSRV.Get():nullptr,gliding?motionTagSRV.Get():nullptr,gliding?outputBackSRV.Get():nullptr,
                       gliding && composedHdr?outputBackHdrSRV.Get():nullptr,sw,sh,baseW>0?baseW:w,baseH>0?baseH:h);
  }
  shownFilter=s.filter;shownPath=crtActive?1:s.filter>=4?2:0;
  // Modern's glow and sharpening run once at page size, unless something finer than the page is to be shown.
  const bool pageOnly=!composedHdr && motionLag<0 && !(composed.valid && composedParams->fullResFx) && !roomSurfaces.active();
  const bool needPost=crtActive || (s.filter>=4 && pageOnly);
  const bool motionChanged=motionLag>=0 && (motionValid || composed.binGroups) && std::abs(motionLag-postLag)>=.004f;
  if(needPost && (postFrame!=frame||postGlow!=s.glow||postSharpen!=s.sharpen||postMarker!=s.player_marker||postRim!=s.pixel_rim_intensity||motionChanged)){
   PcSettings pre=s;pre.filter=4;
   quad(postRTV.Get(),0,0,sw,sh,pre,0,0,false,motionLag>=0,0.f);
   postFrame=frame;postGlow=s.glow;postSharpen=s.sharpen;postMarker=s.player_marker;postRim=s.pixel_rim_intensity;postLag=motionLag;++postSerial;
  }
  if(crtActive){
   // Zoom punch scales the final quad only. Keep the CRT chain at the
   // unzoomed size so its targets are not rebuilt on every impact.
   const int fwW=baseW>0?baseW:w,fwH=baseH>0?baseH:h;
   if(fw!=fwW||fh!=fwH){unbind();texture(fwW,fwH,DXGI_FORMAT_R8G8B8A8_UNORM,D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE,filteredTexture);check(device->CreateRenderTargetView(filteredTexture.Get(),nullptr,filteredRTV.ReleaseAndGetAddressOf()),"filtered RTV");check(device->CreateShaderResourceView(filteredTexture.Get(),nullptr,filteredSRV.ReleaseAndGetAddressOf()),"filtered SRV");fw=fwW;fh=fwH;chainPost=~uint64_t(0);}
   if(chainPost!=postSerial||chainMode!=s.filter||chainHandle!=static_cast<void*>(chain)){
   libra_viewport_t viewport{0,0,unsigned(fw),unsigned(fh)};frame_d3d11_opt_t options{};options.version=0;options.frame_direction=1;options.total_subframes=options.current_subframe=1;auto e=chainFrame(&chain,ctx.Get(),size_t(frame),postSRV.Get(),filteredRTV.Get(),&viewport,nullptr,&options);if(e){failedPreset=s.filter;active=-1;throw std::runtime_error(libraFailure("D3D11 CRT frame failed",e));}
   chainPost=postSerial;chainMode=s.filter;chainHandle=static_cast<void*>(chain);++chainFrames;}
   PcSettings final=s;final.filter=8;final.glow=final.sharpen=0;quad(target.Get(),x,y,w,h,final,dx,dy,true,false,zoom,panActive);}
  else if(s.filter>=4 && pageOnly){PcSettings final=s;final.filter=9;quad(target.Get(),x,y,w,h,final,dx,dy,true,false,zoom,panActive);}
  else if(s.filter>=4){PcSettings final=s;final.filter=4;quad(target.Get(),x,y,w,h,final,dx,dy,true,motionLag>=0,zoom,panActive);}
  else quad(target.Get(),x,y,w,h,s,dx,dy,true,true,zoom,panActive);
  if(replayRecord&&replayTag!=replayLast)replayCapture(s);
  if(replayView.on&&replaySRV)drawReplay(width,height);
  drawShowOverlay(x,y,w,h,dx,dy,zoom);
  }
  overlayPending=ui;
  if(ui){if(!uiDC){BITMAPINFO info{};info.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);info.bmiHeader.biWidth=cw;info.bmiHeader.biHeight=-ch;info.bmiHeader.biPlanes=1;info.bmiHeader.biBitCount=32;uiDC=CreateCompatibleDC(nullptr);uiBitmap=CreateDIBSection(uiDC,&info,DIB_RGB_COLORS,&uiPixels,nullptr,0);if(!uiDC||!uiBitmap)throw std::runtime_error("Menu upload bitmap");uiOld=SelectObject(uiDC,uiBitmap);texture(cw,ch,DXGI_FORMAT_B8G8R8A8_UNORM,D3D11_BIND_SHADER_RESOURCE,overlayTexture);check(device->CreateShaderResourceView(overlayTexture.Get(),nullptr,overlaySRV.ReleaseAndGetAddressOf()),"overlay SRV");
    std::fill_n(static_cast<uint32_t*>(uiPixels),size_t(cw)*ch,0x00ff00ff);uiDirty={0,0,cw,ch};}
   else if(uiDirty.right>uiDirty.left){
    auto* rows=static_cast<uint32_t*>(uiPixels);
    for(int row=std::max(0L,uiDirty.top);row<std::min<LONG>(ch,uiDirty.bottom);++row)
     std::fill(rows+size_t(row)*cw+std::max(0L,uiDirty.left),rows+size_t(row)*cw+std::min<LONG>(cw,uiDirty.right),0x00ff00ffu);
   }
   GdiFlush();SetBoundsRect(uiDC,nullptr,DCB_RESET|DCB_ENABLE);}
 }
 // Keeps this composed frame in the replay ring with full effects enabled
 // (HDR bloom, glow, sharpen, hires fire, DXR lighting, particles and combat
 // presentation). Prefers full-color RGBA8 to avoid banding on zoomed bloom;
 // falls back to B5G6R5 if VRAM is tight.
 void replayCapture(const PcSettings& s){
  if(replayFailed||!output||sw<=0||sh<=0)return;
  if(!replayRing||replaySW!=sw||replaySH!=sh){
   replayRing.Reset();replaySRV.Reset();replayRTV.clear();
   clipTex.Reset();clipSRV.Reset();clipTags.clear();clipReady=false;
   replayH=std::min(sh,432);replayW=std::max(1,int(std::lround(double(replayH)*sw/sh)));
   D3D11_TEXTURE2D_DESC d{};d.Width=UINT(replayW);d.Height=UINT(replayH);d.MipLevels=1;d.ArraySize=kReplaySlots;
   d.Format=DXGI_FORMAT_R8G8B8A8_UNORM;d.SampleDesc.Count=1;d.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;
   if(FAILED(device->CreateTexture2D(&d,nullptr,&replayRing))){
    UINT support=0;const UINT need=D3D11_FORMAT_SUPPORT_TEXTURE2D|D3D11_FORMAT_SUPPORT_RENDER_TARGET|D3D11_FORMAT_SUPPORT_SHADER_SAMPLE;
    if(SUCCEEDED(device->CheckFormatSupport(DXGI_FORMAT_B5G6R5_UNORM,&support))&&(support&need)==need){
     d.Format=DXGI_FORMAT_B5G6R5_UNORM;
     if(FAILED(device->CreateTexture2D(&d,nullptr,&replayRing))){replayFailed=true;return;}
    }else{replayFailed=true;return;}
   }
   if(FAILED(device->CreateShaderResourceView(replayRing.Get(),nullptr,&replaySRV))){
    replayRing.Reset();replaySRV.Reset();replayFailed=true;return;}
   replayRTV.resize(kReplaySlots);
   for(UINT i=0;i<kReplaySlots;++i){D3D11_RENDER_TARGET_VIEW_DESC r{};r.Format=d.Format;r.ViewDimension=D3D11_RTV_DIMENSION_TEXTURE2DARRAY;
    r.Texture2DArray.FirstArraySlice=i;r.Texture2DArray.ArraySize=1;
    if(FAILED(device->CreateRenderTargetView(replayRing.Get(),&r,&replayRTV[i]))){replayRing.Reset();replaySRV.Reset();replayRTV.clear();replayFailed=true;return;}}
   replayTags.assign(kReplaySlots,~uint64_t(0));replayHead=0;replaySW=sw;replaySH=sh;
  }
  PcSettings cap=s;cap.filter=s.filter>=4?4:s.filter;
  quad(replayRTV[replayHead].Get(),0,0,replayW,replayH,cap,0,0,true,false);
  replayTags[replayHead]=replayTag;replayHead=(replayHead+1)%kReplaySlots;replayLast=replayTag;
 }
 // Newest kept slice at or before `tag` (the oldest when all are later).
 int replaySlot(uint64_t tag) const{
  int best=-1,first=-1;uint64_t bt=0,ft=~uint64_t(0);
  for(int i=0;i<int(replayTags.size());++i){const uint64_t t=replayTags[size_t(i)];if(t==~uint64_t(0))continue;
   if(t<=tag&&(best<0||t>bt)){best=i;bt=t;}if(t<ft){ft=t;first=i;}}
  return best>=0?best:first;
 }
 uint64_t replayOldest() const{uint64_t o=~uint64_t(0);for(auto t:replayTags)if(t!=~uint64_t(0))o=std::min(o,t);return o==~uint64_t(0)?0:o;}
 uint64_t replayNewest() const{uint64_t o=0;for(auto t:replayTags)if(t!=~uint64_t(0))o=std::max(o,t);return o;}
 // Newest pinned slice at or before `tag`; -1 when the clip does not reach it.
 int clipSlot(uint64_t tag) const{
  int best=-1;uint64_t bt=0;
  for(int i=0;i<int(clipTags.size());++i){const uint64_t t=clipTags[size_t(i)];if(t==~uint64_t(0)||t>tag)continue;
   if(best<0||t>bt){best=i;bt=t;}}
  return best;
 }
 // Copy the ring slices tagged [from,to] into the pinned clip texture.
 bool pinReplay(uint64_t& from,uint64_t to,uint64_t firstKill){
  if(replayFailed||!replayRing||replayW<=0||replayH<=0)return false;
  if(!clipTex){
   D3D11_TEXTURE2D_DESC d{};replayRing->GetDesc(&d);d.ArraySize=ResidentEffects::kReplaySlots;
   d.BindFlags=D3D11_BIND_SHADER_RESOURCE;
   if(FAILED(device->CreateTexture2D(&d,nullptr,&clipTex))||
      FAILED(device->CreateShaderResourceView(clipTex.Get(),nullptr,&clipSRV))){
    clipTex.Reset();clipSRV.Reset();return false;}
   clipTags.assign(ResidentEffects::kReplaySlots,~uint64_t(0));
  }
  std::vector<std::pair<uint64_t,int>> sel;
  for(int i=0;i<int(replayTags.size());++i){const uint64_t t=replayTags[size_t(i)];
   if(t!=~uint64_t(0)&&t>=from&&t<=to)sel.emplace_back(t,i);}
  std::sort(sel.begin(),sel.end());
  if(sel.empty()||sel.front().first>firstKill||sel.back().first<firstKill)return false;
  from=sel.front().first;
  if(sel.size()>clipTags.size())sel.resize(clipTags.size());
  std::fill(clipTags.begin(),clipTags.end(),~uint64_t(0));
  for(std::size_t j=0;j<sel.size();++j){
   ctx->CopySubresourceRegion(clipTex.Get(),UINT(j),0,0,0,replayRing.Get(),UINT(sel[j].second),nullptr);
   clipTags[j]=sel[j].first;
  }
  clipReady=true;
  if(GetEnvironmentVariableW(L"STV_REPLAY_DEBUG",nullptr,0))
   std::fprintf(stderr,"GPU pin from=%llu to=%llu slices=%zu clipReady=%d\n",
                (unsigned long long)from,(unsigned long long)to,sel.size(),int(clipReady));
  return clipReady;
 }
 void clearClip(){std::fill(clipTags.begin(),clipTags.end(),~uint64_t(0));clipReady=false;}
 void drawReplay(int width,int height){
  const auto& r=replayView;
  if(!r.on)replaySourceLogged=false;
  const bool useClip=r.clip;
  int a=-1,b=-1;
  if(useClip){if(!clipReady)return;a=clipSlot(r.a);b=clipSlot(r.b);}
  else{a=replaySlot(r.a);b=replaySlot(r.b);}
  if(a<0||b<0)return;
  if(GetEnvironmentVariableW(L"STV_REPLAY_DEBUG",nullptr,0)&&!replaySourceLogged){
   replaySourceLogged=true;
   std::fprintf(stderr,"GPU drawReplay a=%llu b=%llu clipView=%d clipReady=%d useClip=%d\n",
                (unsigned long long)r.a,(unsigned long long)r.b,int(r.clip),int(clipReady),int(useClip));
  }
  const float c[24]{float(r.x),float(r.y),float(r.w),float(r.h),r.u0,r.v0,r.u1,r.v1,float(a),float(b),r.mix,r.open,
                    r.seconds,r.dim,r.slow,r.calm?1.f:0.f,float(replayW),float(replayH),float(width),float(height),
                     r.flash,r.chroma,r.burst,r.pulse};
  ctx->UpdateSubresource(replayConstants.Get(),0,nullptr,c,0,0);
  unbind();auto rtv=target.Get();ctx->OMSetRenderTargets(1,&rtv,nullptr);D3D11_VIEWPORT v{0,0,float(width),float(height),0,1};ctx->RSSetViewports(1,&v);
  ctx->RSSetState(raster.Get());auto cb=replayConstants.Get();ctx->PSSetConstantBuffers(5,1,&cb);auto srv=useClip?clipSRV.Get():replaySRV.Get();ctx->PSSetShaderResources(5,1,&srv);
  auto sam=sampler.Get();ctx->PSSetSamplers(0,1,&sam);ctx->VSSetShader(vs.Get(),nullptr,0);ctx->PSSetShader(replayPS.Get(),nullptr,0);
  ctx->IASetInputLayout(nullptr);ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);ctx->OMSetBlendState(overlayBlend.Get(),nullptr,~0u);
  ctx->Draw(3,0);ctx->OMSetBlendState(nullptr,nullptr,~0u);ID3D11ShaderResourceView* none=nullptr;ctx->PSSetShaderResources(5,1,&none);unbind();
 }
 // Development review aid: STV_MENU_CHANNEL=N shows channel N on every booth
 // monitor (resident_menu.hlsl channelOf); unset in normal play.
 static float menuForcedChannel(){static const float v=[]{const char* e=std::getenv("STV_MENU_CHANNEL");return e&&*e?float(std::atoi(e)+1):0.f;}();return v;}
 // Low-end main menu: the 3D booth is off, so one textured pass shows the
 // static poster (cover-fitted) instead of the procedural scene.
 void drawMenuPoster(int width,int height){
  if(!menuPosterTried){menuPosterTried=true;UINT pw{},ph{};
   if(loadImage({L"menu-poster.jpg",L"menu-poster.png",L"menu-poster.jpeg"},2048,menuPoster,menuPosterSRV,pw,ph))menuPosterAspect=float(pw)/float(ph);}
  const float params[12]{menuTime,float(width),float(height),menuCalm,float(width),float(height),menuPosterSRV?1.f:0.f,0,0,0,menuPosterAspect,0};
  updateDynamic(menuConstants.Get(),params,sizeof(params));
  auto cb=menuConstants.Get();ctx->PSSetConstantBuffers(3,1,&cb);
  auto sam=sampler.Get();ctx->PSSetSamplers(0,1,&sam);
  ctx->VSSetShader(vs.Get(),nullptr,0);ctx->IASetInputLayout(nullptr);ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
  ctx->RSSetState(raster.Get());ctx->OMSetBlendState(nullptr,nullptr,~0u);ctx->OMSetDepthStencilState(nullptr,0);
  auto rtv=target.Get();ctx->OMSetRenderTargets(1,&rtv,nullptr);D3D11_VIEWPORT v{0,0,float(width),float(height),0,1};ctx->RSSetViewports(1,&v);
  auto srv=menuPosterSRV.Get();ctx->PSSetShaderResources(5,1,&srv);ctx->PSSetShader(menuPosterPS.Get(),nullptr,0);ctx->Draw(3,0);
  ID3D11ShaderResourceView* none=nullptr;ctx->PSSetShaderResources(5,1,&none);unbind();
 }
 void drawMenuScene(int width,int height){
  if(!menuMagTried)loadMenuMagazine();
  // Read finished timings without stalling; aim the scene at ~6 ms of GPU.
  for(auto& slot:menuTimers){
   if(!slot.pending)continue;
   D3D11_QUERY_DATA_TIMESTAMP_DISJOINT dj{};UINT64 a{},b{};
   if(ctx->GetData(slot.dj.Get(),&dj,sizeof dj,D3D11_ASYNC_GETDATA_DONOTFLUSH)!=S_OK)continue;
   slot.pending=false;
   if(dj.Disjoint||!dj.Frequency||ctx->GetData(slot.a.Get(),&a,sizeof a,D3D11_ASYNC_GETDATA_DONOTFLUSH)!=S_OK||
      ctx->GetData(slot.b.Get(),&b,sizeof b,D3D11_ASYNC_GETDATA_DONOTFLUSH)!=S_OK||b<=a)continue;
   const float ms=float(double(b-a)*1000.0/double(dj.Frequency));
   const float want=std::clamp(menuAuto*std::sqrt(menuBudget/std::max(ms,.1f)),.25f,1.f);
   menuAuto+=(want-menuAuto)*(want<menuAuto?.35f:.08f);menuUntimed=0;
  }
  // The scene starts at a quarter of the output and grows from measured GPU
  // time: a first frame at full resolution could exceed the 2 s driver
  // watchdog on a slow GPU (device removed, black menu). Drivers that never
  // report timestamps grow slowly instead of staying small.
  if(++menuUntimed>30)menuAuto=std::min(1.f,menuAuto*1.03f);
  const float limit=std::min(1.f,1440.f/float(height))*std::min(menuScale,menuAuto);
  const int iw=std::max(64,int(width*limit)),ih=std::max(36,int(height*limit));
  if(iw!=menuW||ih!=menuH){unbind();ID3D11ShaderResourceView* none=nullptr;ctx->PSSetShaderResources(5,1,&none);
   texture(iw,ih,DXGI_FORMAT_R16G16B16A16_FLOAT,D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE,menuHdr);
   check(device->CreateRenderTargetView(menuHdr.Get(),nullptr,menuRTV.ReleaseAndGetAddressOf()),"menu RTV");
   check(device->CreateShaderResourceView(menuHdr.Get(),nullptr,menuSRV.ReleaseAndGetAddressOf()),"menu SRV");menuW=iw;menuH=ih;}
  const float params[12]{menuTime,float(iw),float(ih),menuCalm,float(width),float(height),menuFeedSRV?float(menuFeedSlots):0.f,menuFeedSRV?float(menuLeaders):0.f,menuFeedSRV?float(menuPhrases):0.f,menuMagSRV?1.f:0.f,menuForcedChannel(),0};
  updateDynamic(menuConstants.Get(),params,sizeof(params));
  auto cb=menuConstants.Get();ctx->PSSetConstantBuffers(3,1,&cb);
  auto sam=sampler.Get();ctx->PSSetSamplers(0,1,&sam);
  ctx->VSSetShader(vs.Get(),nullptr,0);ctx->IASetInputLayout(nullptr);ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
  ctx->RSSetState(raster.Get());ctx->OMSetBlendState(nullptr,nullptr,~0u);ctx->OMSetDepthStencilState(nullptr,0);
  auto rtv=menuRTV.Get();ctx->OMSetRenderTargets(1,&rtv,nullptr);D3D11_VIEWPORT v{0,0,float(iw),float(ih),0,1};ctx->RSSetViewports(1,&v);
  {auto glowRTV=menuGlowRTV.Get();ctx->OMSetRenderTargets(1,&glowRTV,nullptr);D3D11_VIEWPORT gv{0,0,16,1,0,1};ctx->RSSetViewports(1,&gv);
   auto f=menuFeedSRV.Get();ctx->PSSetShaderResources(6,1,&f);ctx->PSSetShader(menuGlowPS.Get(),nullptr,0);ctx->Draw(3,0);}
  ctx->OMSetRenderTargets(1,&rtv,nullptr);ctx->RSSetViewports(1,&v);
  {auto g=menuGlowSRV.Get();ctx->PSSetShaderResources(7,1,&g);auto m=menuMagSRV.Get();ctx->PSSetShaderResources(8,1,&m);}
  MenuTimer* timer=&menuTimers[size_t(menuTimerSlot)];
  if(timer->pending)timer=nullptr;
  else{if(!timer->dj){D3D11_QUERY_DESC d{D3D11_QUERY_TIMESTAMP_DISJOINT,0},t{D3D11_QUERY_TIMESTAMP,0};
    check(device->CreateQuery(&d,&timer->dj),"menu timer");check(device->CreateQuery(&t,&timer->a),"menu timer");check(device->CreateQuery(&t,&timer->b),"menu timer");}
   ctx->Begin(timer->dj.Get());ctx->End(timer->a.Get());}
  ctx->PSSetShader(menuScenePS.Get(),nullptr,0);ctx->Draw(3,0);
  if(timer){ctx->End(timer->b.Get());ctx->End(timer->dj.Get());timer->pending=true;menuTimerSlot=(menuTimerSlot+1)%int(menuTimers.size());}
  rtv=target.Get();ctx->OMSetRenderTargets(1,&rtv,nullptr);v={0,0,float(width),float(height),0,1};ctx->RSSetViewports(1,&v);
  auto srv=menuSRV.Get();ctx->PSSetShaderResources(5,1,&srv);ctx->PSSetShader(menuBlitPS.Get(),nullptr,0);ctx->Draw(3,0);
  ID3D11ShaderResourceView* none[4]{};ctx->PSSetShaderResources(5,4,none);unbind();
 }
 // Optional desk-magazine cover: the player's own menu-magazine.png/.jpg in its
 // data folder or beside the executable (the private ready staging), decoded with WIC at most once per device. Nothing is shipped;
 // without the file the booth shows a plain procedural booklet.
 void loadMenuMagazine(){
  menuMagTried=true;UINT w{},h{};
  loadImage({L"menu-magazine.png",L"menu-magazine.jpg",L"menu-magazine.jpeg"},1024,menuMag,menuMagSRV,w,h);
 }
 // Decodes the first readable image named in the player's data folder or beside
 // the executable with WIC (scaled to at most maxDim), into a mipmapped texture.
 bool loadImage(std::initializer_list<const wchar_t*> names,UINT maxDim,ComPtr<ID3D11Texture2D>& tex,ComPtr<ID3D11ShaderResourceView>& view,UINT& w,UINT& h){
  tex.Reset();view.Reset();
  wchar_t exe[MAX_PATH]{};const DWORD en=GetModuleFileNameW(nullptr,exe,MAX_PATH);
  const std::wstring exeDir=en&&en<MAX_PATH?std::filesystem::path(exe).parent_path().wstring():std::wstring();
  const HRESULT co=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
  struct CoScope{bool on;~CoScope(){if(on)CoUninitialize();}} scope{SUCCEEDED(co)};
  ComPtr<IWICImagingFactory> wic;
  if(FAILED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&wic))))return false;
  for(const std::wstring& dir:{g_menuMagDir,exeDir})for(const wchar_t* name:names){
   if(dir.empty())continue;
   const std::wstring path=dir+L"\\"+name;
   ComPtr<IWICBitmapDecoder> dec;ComPtr<IWICBitmapFrameDecode> frame;
   if(FAILED(wic->CreateDecoderFromFilename(path.c_str(),nullptr,GENERIC_READ,WICDecodeMetadataCacheOnDemand,&dec))||FAILED(dec->GetFrame(0,&frame)))continue;
   w=h=0;if(FAILED(frame->GetSize(&w,&h))||!w||!h)continue;
   ComPtr<IWICBitmapSource> src=frame;
   if(h>maxDim||w>maxDim){const double k=double(maxDim)/std::max(w,h);const UINT sw=std::max(1u,UINT(w*k)),sh=std::max(1u,UINT(h*k));
    ComPtr<IWICBitmapScaler> scaler;
    if(FAILED(wic->CreateBitmapScaler(&scaler))||FAILED(scaler->Initialize(frame.Get(),sw,sh,WICBitmapInterpolationModeFant)))continue;
    src=scaler;w=sw;h=sh;}
   ComPtr<IWICFormatConverter> conv;std::vector<uint8_t> px(size_t(w)*h*4);
   if(FAILED(wic->CreateFormatConverter(&conv))||FAILED(conv->Initialize(src.Get(),GUID_WICPixelFormat32bppBGRA,WICBitmapDitherTypeNone,nullptr,0,WICBitmapPaletteTypeCustom))||
      FAILED(conv->CopyPixels(nullptr,w*4,UINT(px.size()),px.data())))continue;
   D3D11_TEXTURE2D_DESC d{};d.Width=w;d.Height=h;d.MipLevels=0;d.ArraySize=1;d.Format=DXGI_FORMAT_B8G8R8A8_UNORM;d.SampleDesc.Count=1;
   d.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_RENDER_TARGET;d.MiscFlags=D3D11_RESOURCE_MISC_GENERATE_MIPS;
   if(FAILED(device->CreateTexture2D(&d,nullptr,tex.ReleaseAndGetAddressOf()))||
      FAILED(device->CreateShaderResourceView(tex.Get(),nullptr,view.ReleaseAndGetAddressOf()))){tex.Reset();view.Reset();return false;}
   ctx->UpdateSubresource(tex.Get(),0,nullptr,px.data(),w*4,0);ctx->GenerateMips(view.Get());
   return true;
  }
  return false;
 }
 void setMenuImage(const uint32_t* px,int w,int h){
  D3D11_TEXTURE2D_DESC d{};d.Width=w;d.Height=h;d.MipLevels=d.ArraySize=1;d.Format=DXGI_FORMAT_B8G8R8A8_UNORM;d.SampleDesc.Count=1;d.BindFlags=D3D11_BIND_SHADER_RESOURCE;
  D3D11_SUBRESOURCE_DATA init{px,UINT(w*4),0};check(device->CreateTexture2D(&d,&init,menuFeed.ReleaseAndGetAddressOf()),"menu feed");
  check(device->CreateShaderResourceView(menuFeed.Get(),nullptr,menuFeedSRV.ReleaseAndGetAddressOf()),"menu feed SRV");
 }
 bool present(){
  if(overlayPending){GdiFlush();
   RECT drawn{};const bool painted=GetBoundsRect(uiDC,&drawn,DCB_RESET)!=0 && drawn.right>drawn.left && drawn.bottom>drawn.top;
   if(painted){drawn.left=std::max(0L,drawn.left-1);drawn.top=std::max(0L,drawn.top-1);drawn.right=std::min<LONG>(cw,drawn.right+1);drawn.bottom=std::min<LONG>(ch,drawn.bottom+1);}
   RECT upload=uiDirty;
   if(painted){if(upload.right<=upload.left)upload=drawn;else UnionRect(&upload,&upload,&drawn);}
   if(upload.right>upload.left && upload.bottom>upload.top){
    D3D11_BOX box{UINT(upload.left),UINT(upload.top),0,UINT(upload.right),UINT(upload.bottom),1};
    ctx->UpdateSubresource(overlayTexture.Get(),0,&box,static_cast<const uint32_t*>(uiPixels)+size_t(upload.top)*cw+upload.left,cw*4,0);
   }
   uiDirty=painted?drawn:RECT{};uiContent=painted;}
  if(overlayPending && uiContent && overlayAlpha>.002f){const float fade[4]{overlayAlpha,0,0,0};ctx->UpdateSubresource(overlayConstants.Get(),0,nullptr,fade,0,0);auto ocb=overlayConstants.Get();ctx->PSSetConstantBuffers(4,1,&ocb);auto rtv=target.Get();ctx->OMSetRenderTargets(1,&rtv,nullptr);D3D11_VIEWPORT v{0,0,float(cw),float(ch),0,1};ctx->RSSetViewports(1,&v);ctx->RSSetState(raster.Get());auto srv=overlaySRV.Get();ctx->PSSetShaderResources(1,1,&srv);ctx->VSSetShader(vs.Get(),nullptr,0);ctx->PSSetShader(overlayPS.Get(),nullptr,0);ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);ctx->IASetInputLayout(nullptr);ctx->OMSetBlendState(overlayBlend.Get(),nullptr,~0u);ctx->Draw(3,0);ctx->OMSetBlendState(nullptr,nullptr,~0u);unbind();overlayPending=false;}
  overlayPending=false;
  if(fadeLevel<.999f){auto rtv=target.Get();ctx->OMSetRenderTargets(1,&rtv,nullptr);D3D11_VIEWPORT v{0,0,float(cw),float(ch),0,1};ctx->RSSetViewports(1,&v);ctx->RSSetState(raster.Get());ctx->VSSetShader(vs.Get(),nullptr,0);ctx->PSSetShader(overlayPS.Get(),nullptr,0);ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);ctx->IASetInputLayout(nullptr);
   const float f[4]{fadeLevel,fadeLevel,fadeLevel,fadeLevel};ctx->OMSetBlendState(fadeBlend.Get(),f,~0u);ctx->Draw(3,0);ctx->OMSetBlendState(nullptr,nullptr,~0u);unbind();}
  if(gpuTiming)gpuDisplay.stop(ctx.Get());
  if(!swap)return true;
  lastPresentAttempt=GetTickCount64();
  const UINT syncInterval=(syncMotion||inExclusive) && !oneShot ? 1u : 0u;
  // When frame-latency pacing already waited on the swap chain's waitable object,
  // do not pass DO_NOT_WAIT on a synchronized Present: a few microseconds of trailing
  // GPU work would otherwise trigger spurious WAS_STILL_DRAWING retries and phase slip.
  const UINT doNotWait=(!oneShot && !useTearing && !(presentPacing && frameLatency && syncInterval>0)) ? DXGI_PRESENT_DO_NOT_WAIT : 0u;
  const UINT flags=doNotWait|(useTearing?DXGI_PRESENT_ALLOW_TEARING:0u);
  auto hr=swap->Present(syncInterval,flags);
  retryPresent=hr==DXGI_ERROR_WAS_STILL_DRAWING;
  lastOccluded=hr==DXGI_STATUS_OCCLUDED;
  if(retryPresent)++presentRetries;
  if(retryPresent||lastOccluded)return false;
  check(hr,"Present");settleLatency();return true;
 }
 void finish(){D3D11_QUERY_DESC d{D3D11_QUERY_EVENT,0};ComPtr<ID3D11Query> q;check(device->CreateQuery(&d,&q),"completion query");ctx->End(q.Get());ctx->Flush();auto start=GetTickCount64();for(;;){auto hr=ctx->GetData(q.Get(),nullptr,0,0);check(hr,"completion");if(hr==S_OK)break;if(GetTickCount64()-start>10000)throw std::runtime_error("GPU completion timeout");SwitchToThread();}}
 void capture(std::vector<uint32_t>& pixels,bool display){auto source=display?screen.Get():output.Get();if(!source)throw std::runtime_error("No image to capture");D3D11_TEXTURE2D_DESC d{};source->GetDesc(&d);d.Usage=D3D11_USAGE_STAGING;d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;d.BindFlags=0;ComPtr<ID3D11Texture2D> readback;check(device->CreateTexture2D(&d,nullptr,&readback),"diagnostic readback");ctx->CopyResource(readback.Get(),source);D3D11_MAPPED_SUBRESOURCE mapped{};check(ctx->Map(readback.Get(),0,D3D11_MAP_READ,0,&mapped),"diagnostic capture");pixels.resize(size_t(d.Width)*d.Height);for(UINT y=0;y<d.Height;y++)memcpy(pixels.data()+size_t(y)*d.Width,(char*)mapped.pData+size_t(y)*mapped.RowPitch,size_t(d.Width)*4);ctx->Unmap(readback.Get(),0);if(!display)for(auto& px:pixels)px&=0xffffffu; /* top byte: blast heat tag */reads+=pixels.size()*4;}
};
ResidentEffects::ResidentEffects():impl_(std::make_unique<Impl>()){}ResidentEffects::~ResidentEffects()=default;
#define STV_RESIDENT_TRY(expression) try{impl_->failure.clear();expression;return true;}catch(const std::exception& e){impl_->failure=e.what();return false;}
const std::string& ResidentEffects::dxr_error() const{return impl_->hardware.error().empty()?impl_->failure:impl_->hardware.error();}
const LightingFrame* ResidentEffects::dxr_frame() const{return impl_->hardware.last_frame();}
bool ResidentEffects::prepare_dxr(){return prepare() && impl_->hardware.prepare(impl_->device.Get(),impl_->ctx.Get());}
bool ResidentEffects::prepare_dxr_async(){if(!prepare())return false;impl_->hardware.prepare_async(impl_->device.Get(),impl_->ctx.Get());return true;}
bool ResidentEffects::full_resolution_effects()const{return impl_ && !native_effects_only && impl_->fullFx.ready();}
bool ResidentEffects::prepare(){STV_RESIDENT_TRY(impl_->init())}
void ResidentEffects::set_room_page(std::span<const uint16_t> bare){impl_->pendingRoom=bare;}
void ResidentEffects::set_motion_layer(std::span<const uint16_t> tags,std::span<const uint16_t> background,std::span<const float> motion,std::span<const float> motion_ext){
 impl_->pendingTags=tags;impl_->pendingBack=background;impl_->pendingMotion=motion;impl_->pendingMotionExt=motion_ext;}
void ResidentEffects::set_show_layer(std::span<const uint32_t> pixels,int width,int height,uint64_t serial){
 if(!impl_)return;
 if(width<=0||height<=0||pixels.size()<size_t(width)*size_t(height)){impl_->showActive=false;return;}
 impl_->showActive=true;
 if(impl_->showPendingSerial!=serial || impl_->showPendingW!=width || impl_->showPendingH!=height){
  impl_->showStaging.assign(pixels.begin(),pixels.begin()+ptrdiff_t(size_t(width)*size_t(height)));
  impl_->showPendingW=width;impl_->showPendingH=height;impl_->showPendingSerial=serial;
 }
}
void ResidentEffects::set_crosshairs(const CrosshairGpu (&ch)[2]){
 if(!impl_)return;
 impl_->crosshairs[0]=ch[0];impl_->crosshairs[1]=ch[1];
}
void ResidentEffects::set_motion_lag(float lag){impl_->motionLag=lag<0?-1.f:std::min(lag,1.f);}
bool ResidentEffects::update(std::span<const uint32_t> p,int w,int h,const EffectPacket& packet,const PcSettings& s){STV_RESIDENT_TRY(impl_->update(p,w,h,packet,s))}
bool ResidentEffects::update_arcade(std::span<const uint16_t> pixels,int stride,int w,int h,std::span<const uint32_t> pens,
                                    bool wide,bool title,const EffectPacket& packet,const PcSettings& s,bool coverage,
                                    std::span<const uint16_t> withoutBlobs){
 STV_RESIDENT_TRY(impl_->updateArcade(pixels,stride,w,h,pens,wide,title,packet,s,coverage,withoutBlobs))
}
bool ResidentEffects::recompose(const EffectPacket& packet,const PcSettings& s){STV_RESIDENT_TRY(impl_->compose(packet,s))}
bool ResidentEffects::draw(void* window,int cw,int ch,int x,int y,int w,int h,const PcSettings& s,bool overlay,bool one_shot,float dx,float dy,int base_w,int base_h,float zoom,bool pan_active){STV_RESIDENT_TRY(impl_->draw((HWND)window,cw,ch,x,y,w,h,s,overlay,one_shot,dx,dy,base_w,base_h,zoom,pan_active))}
void ResidentEffects::flush(){if(impl_&&impl_->ctx)impl_->ctx->Flush();}
bool ResidentEffects::device_lost() const{return impl_->device && impl_->device->GetDeviceRemovedReason()!=S_OK;}
bool ResidentEffects::recover(bool dxr){
 // TDR, driver update or adapter removal: rebuild every device object while
 // preserving host presentation configuration and loaded librashader handles.
 auto next=std::make_unique<Impl>();
 if(impl_){
  next->wantExclusive=impl_->wantExclusive;
  next->presentPacing=impl_->presentPacing;
  next->fadeLevel=impl_->fadeLevel;
  next->overlayAlpha=impl_->overlayAlpha;
  next->menuBudget=impl_->menuBudget;
 next->menuAuto=impl_->menuAuto;
  next->menuScene=impl_->menuScene;
  next->menuStatic=impl_->menuStatic;
  next->menuTime=impl_->menuTime;
  next->menuScale=impl_->menuScale;
  next->menuCalm=impl_->menuCalm;
  next->replayRecord=impl_->replayRecord;
  next->replayTag=impl_->replayTag;
  next->library=impl_->library;
  next->presetCreate=impl_->presetCreate;
  next->presetFree=impl_->presetFree;
  next->chainCreate=impl_->chainCreate;
  next->chainFree=impl_->chainFree;
  next->chainFrame=impl_->chainFrame;
  next->errorFree=impl_->errorFree;next->errorWrite=impl_->errorWrite;next->errorFreeString=impl_->errorFreeString;
 }
 impl_=std::move(next);
 return dxr?prepare_dxr():prepare();
}
void* ResidentEffects::overlay_dc(){return impl_->uiDC;}
void ResidentEffects::set_menu_magazine_folder(const wchar_t* dir){g_menuMagDir=dir?dir:L"";if(impl_)impl_->menuMagTried=false;}
bool ResidentEffects::set_menu_image(const uint32_t* pixels,int w,int h,int slots,int leaders,int phrases){if(!impl_->device||!pixels||w<1||h<1||slots<0||leaders<0||phrases<0)return false;impl_->menuFeedSlots=slots;impl_->menuLeaders=leaders;impl_->menuPhrases=phrases;if(slots<1&&leaders<1&&phrases<1)return true;STV_RESIDENT_TRY(impl_->setMenuImage(pixels,w,h))}
void ResidentEffects::set_fade(float level){impl_->fadeLevel=std::clamp(level,0.f,1.f);}
void ResidentEffects::set_overlay_alpha(float alpha){if(impl_)impl_->overlayAlpha=std::clamp(alpha,0.f,1.f);}
void ResidentEffects::set_menu_budget(float ms){impl_->menuBudget=std::clamp(ms,1.f,16.f);}
void ResidentEffects::set_menu_scene(bool on,float seconds,float scale,bool calm,bool static_poster){impl_->menuScene=on;impl_->menuStatic=static_poster;impl_->menuTime=seconds;impl_->menuScale=std::clamp(scale,.2f,1.f);impl_->menuCalm=calm?1.f:0.f;}
std::string ResidentEffects::pass_timing_json() const{if(!impl_||!impl_->passes.frames)return "{}";const auto& p=impl_->passes;static const char* names[]{"","setup","bodies","spawn","particles","flow","fine_sim","shadow","dxr_wait","gi","composite"};std::string o="{";char t[160];for(int i=1;i<11;++i){std::snprintf(t,sizeof t,"%s\"%s\": [%.3f, %.3f, %.3f]",i>1?", ":"",names[i],p.sum[size_t(i)]/double(p.frames),p.peak[size_t(i)],p.last[size_t(i)]);o+=t;}double l=0,m=0,x=0;if(impl_->hardware.trace_ms(l,m,x)){std::snprintf(t,sizeof t,", \"dxr_trace\": [%.3f, %.3f, %.3f]",m,x,l);o+=t;}return o+"}";}
std::string ResidentEffects::gpu_timing_json() const{if(!impl_)return "{}";char t[256];auto& c=impl_->gpuCompose;auto& d=impl_->gpuDisplay;std::snprintf(t,sizeof t,"{\"compose\": {\"count\": %llu, \"mean_ms\": %.4f, \"max_ms\": %.4f}, \"display\": {\"count\": %llu, \"mean_ms\": %.4f, \"max_ms\": %.4f}}",(unsigned long long)c.count,c.count?c.sumMs/double(c.count):0.0,c.maxMs,(unsigned long long)d.count,d.count?d.sumMs/double(d.count):0.0,d.maxMs);return t;}
void ResidentEffects::set_exclusive_fullscreen(bool on){if(!impl_)return;impl_->wantExclusive=on;if(!on)impl_->exclusiveFailed=false;
 // A swap chain that carries the frame-latency waitable flag cannot enter
 // exclusive fullscreen, so recreate it when the requested mode changes.
 const bool wantLatency=impl_->presentPacing&&!on;
 if(impl_->swap&&impl_->chainLatency!=wantLatency)impl_->releaseChain();}
bool ResidentEffects::exclusive_fullscreen() const{return impl_&&impl_->inExclusive;}
std::string ResidentEffects::picture_filter_json() const{if(!impl_)return "{}";char t[200];std::snprintf(t,sizeof t,"{\"selected\": %d, \"shader_active\": %d, \"shader_failed\": %d, \"compiling\": %s, \"shown\": \"%s\", \"shader_frames\": %llu}",impl_->shownFilter,impl_->active,impl_->failedPreset,impl_->preparing.valid()?"true":"false",impl_->shownPath==1?"crt_shader":impl_->shownPath==2?"modern":"plain",(unsigned long long)impl_->chainFrames);return t;}
std::string ResidentEffects::exclusive_json() const{if(!impl_)return "{}";char t[200];std::snprintf(t,sizeof t,"{\"wanted\": %s, \"active\": %s, \"requests\": %llu, \"entries\": %llu, \"error\": \"%08lx\"}",impl_->wantExclusive?"true":"false",impl_->inExclusive?"true":"false",(unsigned long long)impl_->exclusiveRequests,(unsigned long long)impl_->exclusiveEntries,(unsigned long)impl_->exclusiveError);return t;}
uint64_t ResidentEffects::present_retries() const{return impl_?impl_->presentRetries:0;}
bool ResidentEffects::present_tearing() const{return impl_&&impl_->useTearing;}
bool ResidentEffects::last_present_occluded() const{return impl_&&impl_->lastOccluded;}
bool ResidentEffects::frame_statistics(uint64_t& sync_refresh_count,uint64_t& sync_qpc_time) const{
 if(!impl_||!impl_->swap)return false;
 DXGI_FRAME_STATISTICS stats{};
 if(FAILED(impl_->swap->GetFrameStatistics(&stats))||stats.SyncQPCTime.QuadPart<=0)return false;
 sync_refresh_count=uint64_t(stats.SyncRefreshCount);
 sync_qpc_time=uint64_t(stats.SyncQPCTime.QuadPart);
 return true;
}
bool ResidentEffects::present_ready() const{return !impl_||!impl_->presentPacing||impl_->presentReady();}
bool ResidentEffects::wait_present(unsigned timeout_ms){
    return wait_present_until(nullptr, double(timeout_ms) * 0.001);
}
bool ResidentEffects::wait_present_until(void* high_res_timer, double timeout_seconds){
    if(!impl_||!impl_->presentPacing||!impl_->frameLatency)return true;
    if(impl_->latencyCredit)return true;
    // Fast non-blocking drain of any ready waitable token (and debt repayment).
    while(WaitForSingleObject(impl_->frameLatency,0)==WAIT_OBJECT_0){
        if(impl_->latencyDebt){--impl_->latencyDebt;continue;}
        impl_->latencyCredit=true;return true;
    }
    const double clamped=std::clamp(timeout_seconds,0.0,0.025);
    if(clamped>0.0){
        LARGE_INTEGER freq{},start{},now{};
        QueryPerformanceFrequency(&freq);
        QueryPerformanceCounter(&start);
        const uint64_t limit=uint64_t(clamped*double(freq.QuadPart));
        HANDLE timer=static_cast<HANDLE>(high_res_timer);
        for(;;){
            QueryPerformanceCounter(&now);
            const uint64_t elapsed=uint64_t(now.QuadPart-start.QuadPart);
            if(elapsed>=limit)break;
            const double rem=double(limit-elapsed)/double(freq.QuadPart);
            DWORD waited=WAIT_TIMEOUT;
            if(timer && rem>=0.00065){
                LARGE_INTEGER due{};
                due.QuadPart=-LONGLONG((rem-0.00045)*1e7);
                if(SetWaitableTimer(timer,&due,0,nullptr,nullptr,FALSE)){
                    const HANDLE handles[]={impl_->frameLatency,timer};
                    waited=MsgWaitForMultipleObjects(2,handles,FALSE,INFINITE,QS_ALLINPUT);
                }else{
                    waited=WaitForSingleObject(impl_->frameLatency,DWORD(std::ceil(rem*1000.0)));
                }
            }else if(!timer && rem>=0.0005){
                waited=WaitForSingleObject(impl_->frameLatency,DWORD(std::ceil(rem*1000.0)));
            }else{
                // Sub-250 us final approach: poll without yielding for a full OS tick.
                waited=WaitForSingleObject(impl_->frameLatency,0);
                if(waited!=WAIT_OBJECT_0){
                    YieldProcessor();
                    continue;
                }
            }
            if(waited==WAIT_OBJECT_0){
                if(impl_->latencyDebt){--impl_->latencyDebt;continue;}
                impl_->latencyCredit=true;return true;
            }
            break; // timer expired or window input arrived
        }
    }
    // Occluded/background windows may never retire a frame; keep the game
    // presenting at a slow rate instead of freezing until it is visible again.
    return impl_->lastPresentAttempt && GetTickCount64()-impl_->lastPresentAttempt>250;
}
void* ResidentEffects::present_wait_handle() const{return impl_&&impl_->presentPacing?impl_->frameLatency:nullptr;}
void ResidentEffects::set_present_pacing(bool on){if(!impl_)return;impl_->presentPacing=on;const bool wantLatency=on&&!impl_->wantExclusive;if(impl_->swap&&impl_->chainLatency!=wantLatency)impl_->releaseChain();}
std::string ResidentEffects::present_path_json() const{if(!impl_)return "{}";char t[220];std::snprintf(t,sizeof t,"{\"flip\": true, \"tearing\": %s, \"frame_latency_waitable\": %s, \"paced_out\": %llu, \"exclusive\": %s}",impl_->useTearing?"true":"false",impl_->frameLatency?"true":"false",(unsigned long long)impl_->pacedOut,impl_->inExclusive?"true":"false");return t;}
bool ResidentEffects::present(){try{impl_->failure.clear();return impl_->present();}catch(const std::exception& e){impl_->failure=e.what();return false;}}
void ResidentEffects::replay_record(bool on,uint64_t tag){if(!impl_)return;impl_->replayRecord=on;impl_->replayTag=tag;}
uint64_t ResidentEffects::replay_oldest() const{return impl_?impl_->replayOldest():0;}
uint64_t ResidentEffects::replay_newest() const{return impl_?impl_->replayNewest():0;}
bool ResidentEffects::replay_pin(uint64_t& from,uint64_t to,uint64_t first_kill){return impl_&&impl_->pinReplay(from,to,first_kill);}
void ResidentEffects::replay_clip_clear(){if(impl_)impl_->clearClip();}
void ResidentEffects::replay_view(const ReplayView& v){if(impl_)impl_->replayView=v;}
void ResidentEffects::replay_clear(){if(!impl_)return;std::fill(impl_->replayTags.begin(),impl_->replayTags.end(),~uint64_t(0));impl_->replayLast=~uint64_t(0);impl_->replayView={};impl_->clearClip();}
bool ResidentEffects::filter_ready(int mode)const{return mode<5||impl_->active==mode;}
bool ResidentEffects::particle_census(ParticleCensus& result){
 STV_RESIDENT_TRY(impl_->fine.census(impl_->device.Get(),impl_->ctx.Get(),result,impl_->reads))
}
bool ResidentEffects::finish(){STV_RESIDENT_TRY(impl_->finish())}
bool ResidentEffects::capture(std::vector<uint32_t>& p,bool display){STV_RESIDENT_TRY(impl_->capture(p,display))}
const std::string& ResidentEffects::error()const{return impl_->failure;}std::string ResidentEffects::adapter()const{return impl_->name;}uint64_t ResidentEffects::readback_bytes()const{return impl_->reads;}
}
#endif
