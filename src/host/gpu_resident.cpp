#include "stv/host/gpu_resident.hpp"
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
#include <string>
#include <vector>
#include "resident_bytecode.hpp"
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
struct Params{uint32_t width,height,casterCount,fixtureCount,tracing,tileWidth,sourceMode,pad;float dt;uint32_t reset,mask,spawns;EffectSpawn commands[256];
 int floorX,floorY,panX,panY;float brassDt;unsigned clearBrass,foregroundCount,hudCount;
 F4 foreground[96]; RoomLamp fixtures[6]; ShadowCaster casters[420];HudRect hud[420];F4 bounds,gates;HudRect solids[420];unsigned tick,flowCount,visualLevels,roomMood;F4 vent,flowEvents[64];HudRect floorRect;int hudBanks[420];
 CinemaParams cinema,previousCinema;unsigned floorPan;float particleLag;unsigned padding[2];HudRect recesses[32];unsigned recessCount,recessPad[3];F4 casterLag[420];};
struct Display{float sw,sh,dw,dh;uint32_t mode;float glow,sharpen,curvature,dx,dy,pad[2];float hitFlash,vignette,chromatic,padding2;uint32_t sourceMode,pad3[3];};
struct CombatGlyphGpu {float x,y,dx,dy,strength;uint32_t kind,family,color;};
struct CombatParamsGpu {uint32_t count,tileWidth,tileCapacity,padding;};
// Must match cbuffer GiParams in resident_effects.hlsl.
struct GiParamsGpu {uint32_t level,levels,enabled;float emitHeight;float gain,emit,flatten,falloff;
 float occlude,spriteBounce,bounceScale,fogGain;int32_t cameraX,cameraY;float padA;uint32_t padB;
 uint32_t emitterCount,fogOn;float fogHaze,fogSmoke;F4 emitters[64];};
static_assert(sizeof(GiParamsGpu)==80+64*16);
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
 std::array<ComPtr<ID3D11ComputeShader>,13> cs;
 // Uncapped smooth motion: the page composed without world sprites, object
 // tags at output resolution, nearby moving tags and per-object motion.
 ComPtr<ID3D11Texture2D> backIndices,outputBack,motionTagTex,motionNearTex[2];ComPtr<ID3D11Buffer> motionBuffer;
 ComPtr<ID3D11ShaderResourceView> backSRV,outputBackSRV,motionTagSRV,motionNearSRV[2],motionSRV;
 ComPtr<ID3D11UnorderedAccessView> outputBackUAV,motionNearUAV[2],motionBufferUAV;
 int motionW{},motionH{},backW{},backH{};std::vector<uint16_t> motionTagRows;
 std::span<const uint16_t> pendingTags,pendingBack;std::span<const float> pendingMotion;
 bool motionValid{};float motionLag{};unsigned fxTick{};
 // CPU copies for re-placing sprite-attached effects between game frames.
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
 ComPtr<ID3D11Buffer> giConstants;int giW{},giH{};ComPtr<ID3D11ShaderResourceView> lastGi[2];
 ComPtr<ID3D11VertexShader> vs;ComPtr<ID3D11PixelShader> ps,overlayPS;
 // Main-menu live arena (resident_menu.hlsl): HDR scene at an adaptive
 // internal size, upscaled with bloom/tonemap; GDI menu glass blends over it.
 ComPtr<ID3D11PixelShader> menuScenePS,menuBlitPS,menuGlowPS,replayPS;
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
 std::array<MenuTimer,4> menuTimers;int menuTimerSlot{};float menuAuto{1},menuBudget{6};ComPtr<ID3D11Buffer> menuConstants;ComPtr<ID3D11BlendState> overlayBlend,fadeBlend;float fadeLevel{1};ComPtr<ID3D11Buffer> overlayConstants;float overlayAlpha{1};
 ComPtr<ID3D11Texture2D> menuHdr;ComPtr<ID3D11RenderTargetView> menuRTV;ComPtr<ID3D11ShaderResourceView> menuSRV;int menuW{},menuH{};
 bool menuScene{};float menuTime{},menuScale{1},menuCalm{};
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
 bool supportsTearing{},useTearing{},retryPresent{},lastOverlay{},oneShot{};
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
 uint64_t postFrame=~uint64_t(0);int postGlow=-1,postSharpen=-1;float postLag=-1.f;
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
 PFN_libra_error_free errorFree{};
 struct Prepared {libra_d3d11_filter_chain_t chain{};ComPtr<ID3D11CommandList> commands;int mode{};std::string error;};
 libra_d3d11_filter_chain_t chain{};int requested{},active{};std::future<Prepared> preparing;
 ~Impl(){leaveExclusive();closeLatency();if(preparing.valid()){auto p=preparing.get();if(p.chain)chainFree(&p.chain);}if(chain)chainFree(&chain);destroyUI();}
 // librashader_d3d11.dll stays loaded for the process: its worker threads can
 // still be running library code after the chain is freed, and FreeLibrary
 // then makes them execute unmapped memory (an intermittent crash under load).
 void destroyUI(){if(uiDC){SelectObject(uiDC,uiOld);DeleteObject(uiBitmap);DeleteDC(uiDC);uiDC=nullptr;}uiDirty={};uiContent=false;}
 template<class T>void load(T& fn,const char* symbol){fn=reinterpret_cast<T>(GetProcAddress(library,symbol));if(!fn)throw std::runtime_error(std::string("Missing shader runtime entry: ")+symbol);}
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
  check(device->CreateVertexShader(resident_shader::vs,sizeof(resident_shader::vs),nullptr,&vs),"vs");
  check(device->CreatePixelShader(resident_shader::ps,sizeof(resident_shader::ps),nullptr,&ps),"ps");
  check(device->CreatePixelShader(resident_shader::overlayPS,sizeof(resident_shader::overlayPS),nullptr,&overlayPS),"overlayPS");
  check(device->CreatePixelShader(resident_shader::menuScenePS,sizeof(resident_shader::menuScenePS),nullptr,&menuScenePS),"menuScenePS");
  check(device->CreatePixelShader(resident_shader::menuBlitPS,sizeof(resident_shader::menuBlitPS),nullptr,&menuBlitPS),"menuBlitPS");
  check(device->CreatePixelShader(resident_shader::menuGlowPS,sizeof(resident_shader::menuGlowPS),nullptr,&menuGlowPS),"menuGlowPS");
  check(device->CreatePixelShader(resident_shader::replayPS,sizeof(resident_shader::replayPS),nullptr,&replayPS),"replayPS");
  {D3D11_BUFFER_DESC rb{};rb.ByteWidth=96;rb.BindFlags=D3D11_BIND_CONSTANT_BUFFER;check(device->CreateBuffer(&rb,nullptr,&replayConstants),"replay params");}
  texture(16,1,DXGI_FORMAT_R16G16B16A16_FLOAT,D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE,menuGlow);
  check(device->CreateRenderTargetView(menuGlow.Get(),nullptr,&menuGlowRTV),"menu glow RTV");
  check(device->CreateShaderResourceView(menuGlow.Get(),nullptr,&menuGlowSRV),"menu glow SRV");
  {D3D11_BUFFER_DESC mb{};mb.ByteWidth=48;mb.BindFlags=D3D11_BIND_CONSTANT_BUFFER;check(device->CreateBuffer(&mb,nullptr,&menuConstants),"menu params");
   D3D11_BLEND_DESC bd{};auto& t=bd.RenderTarget[0];t.BlendEnable=TRUE;t.SrcBlend=D3D11_BLEND_SRC_ALPHA;t.DestBlend=D3D11_BLEND_INV_SRC_ALPHA;t.BlendOp=D3D11_BLEND_OP_ADD;
   t.SrcBlendAlpha=D3D11_BLEND_ONE;t.DestBlendAlpha=D3D11_BLEND_ZERO;t.BlendOpAlpha=D3D11_BLEND_OP_ADD;t.RenderTargetWriteMask=D3D11_COLOR_WRITE_ENABLE_ALL;
   check(device->CreateBlendState(&bd,&overlayBlend),"overlay blend");
   {D3D11_BUFFER_DESC ob{};ob.ByteWidth=16;ob.BindFlags=D3D11_BIND_CONSTANT_BUFFER;check(device->CreateBuffer(&ob,nullptr,&overlayConstants),"overlay fade");}
   t.SrcBlend=t.SrcBlendAlpha=D3D11_BLEND_ZERO;t.DestBlend=t.DestBlendAlpha=D3D11_BLEND_BLEND_FACTOR;
   check(device->CreateBlendState(&bd,&fadeBlend),"fade blend");}
  D3D11_BUFFER_DESC b{};b.ByteWidth=sizeof(Params);b.BindFlags=D3D11_BIND_CONSTANT_BUFFER;check(device->CreateBuffer(&b,nullptr,&constants),"params");b.ByteWidth=sizeof(Display);check(device->CreateBuffer(&b,nullptr,&displayConstants),"display params");b.ByteWidth=sizeof(CombatParamsGpu);check(device->CreateBuffer(&b,nullptr,&combatConstants),"combat params");
  structured(1696,64,pool,poolSRV,poolUAV);structured(65,16,lights,lightSRV,lightUAV);
  {ComPtr<ID3D11UnorderedAccessView> unused;
   structured(kCombatGlyphCapacity,sizeof(CombatGlyphGpu),combatGlyphs,combatGlyphSRV,unused);
   structured(kCombatTileMax*kCombatTileCapacity,4,combatTiles,combatTileSRV,unused);
  }
  b.ByteWidth=sizeof(EffectSpawn)*256;check(device->CreateBuffer(&b,nullptr,&bodyConstants),"enemy body batch");
  ComPtr<ID3D11ShaderResourceView> unused;structured(9,4,cursors,unused,cursorUAV);
  D3D11_RASTERIZER_DESC rd{};rd.FillMode=D3D11_FILL_SOLID;rd.CullMode=D3D11_CULL_NONE;rd.DepthClipEnable=TRUE;check(device->CreateRasterizerState(&rd,&raster),"raster");D3D11_SAMPLER_DESC sd{};sd.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;sd.AddressU=sd.AddressV=sd.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;sd.MaxLOD=D3D11_FLOAT32_MAX;check(device->CreateSamplerState(&sd,&sampler),"linear sampler");initialized=true;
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
 ID3D11ShaderResourceView* runGi(const PcSettings& s,const EffectPacket& packet,int w,int h,int offset){
  static constexpr float gain[]{0.f,.45f,.75f,1.f},emit[]{0.f,.7f,.98f,1.26f},flatten[]{0.f,.25f,.4f,.5f};
  static constexpr float haze[]{0.f,0.f,0.f,0.f} /* no ambient veil: only live smoke scatters */,smoke[]{0.f,.12f,.18f,.26f};
  const int level=std::clamp(s.rt_bounce,0,3),fog=std::clamp(s.vol_light,0,3);
  if(!giConstants){D3D11_BUFFER_DESC b{};b.ByteWidth=sizeof(GiParamsGpu);b.BindFlags=D3D11_BIND_CONSTANT_BUFFER;check(device->CreateBuffer(&b,nullptr,&giConstants),"GI params");}
  GiParamsGpu g{};g.levels=kGiLevels;g.enabled=level>0;g.gain=gain[level];g.emit=emit[level];g.flatten=flatten[level];
  g.falloff=18.f;g.occlude=.12f;g.spriteBounce=.5f;g.bounceScale=.2f;g.emitHeight=14.f;
  g.fogOn=fog>0 && w<=560;g.fogHaze=haze[fog];g.fogSmoke=smoke[fog];g.fogGain=1.f;
  g.cameraX=packet.camera_x;g.cameraY=packet.camera_y;
  // Emitters come from identified game objects, not from colour: shading on
  // actor sprites must not turn grunts or chrome highlights into lamps.
  auto addEmitter=[&](float x0,float y0,float x1,float y1){
   if(g.emitterCount<std::size(g.emitters) && x1>x0 && y1>y0)g.emitters[g.emitterCount++]={x0+offset,y0,x1+offset,y1};
  };
  for(const auto& blast:packet.dxrLights){
   const float r=std::clamp(blast.radius*.25f,8.f,32.f);
   addEmitter(blast.x-r,blast.y-r,blast.x+r,blast.y+r);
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
   ctx->UpdateSubresource(giConstants.Get(),0,nullptr,&g,0,0);ctx->CSSetConstantBuffers(1,1,&cb);
   return nullptr;
  }
  ensureGi(w,h);
  // giScene needs the luminance chain for nothing yet; flatten is applied in the composite.
  g.level=0;ctx->UpdateSubresource(giConstants.Get(),0,nullptr,&g,0,0);ctx->CSSetConstantBuffers(1,1,&cb);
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
   g.level=uint32_t(l);ctx->UpdateSubresource(giConstants.Get(),0,nullptr,&g,0,0);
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
 void unbind(){ID3D11ShaderResourceView* s[16]{};ID3D11UnorderedAccessView* u[8]{};ctx->CSSetShaderResources(0,16,s);ctx->CSSetUnorderedAccessViews(0,8,u,nullptr);ctx->PSSetShaderResources(0,10,s);ctx->OMSetRenderTargets(0,nullptr,nullptr);}
 void texture(int w,int h,DXGI_FORMAT format,unsigned bind,ComPtr<ID3D11Texture2D>& tex){D3D11_TEXTURE2D_DESC d{};d.Width=w;d.Height=h;d.MipLevels=d.ArraySize=1;d.Format=format;d.SampleDesc.Count=1;d.BindFlags=bind;check(device->CreateTexture2D(&d,nullptr,tex.ReleaseAndGetAddressOf()),"texture");}
 void resizeSource(int w,int h){if(w==sw&&h==sh)return;unbind();flowActive=false;for(int i=0;i<2;i++){flowSRV[i].Reset();flowUAV[i].Reset();}
  texture(w,h,DXGI_FORMAT_R32_UINT,D3D11_BIND_SHADER_RESOURCE,input);check(device->CreateShaderResourceView(input.Get(),nullptr,inputSRV.ReleaseAndGetAddressOf()),"input SRV");
  texture(w,h,DXGI_FORMAT_R32_UINT,D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS,output);check(device->CreateShaderResourceView(output.Get(),nullptr,outputSRV.ReleaseAndGetAddressOf()),"output SRV");check(device->CreateUnorderedAccessView(output.Get(),nullptr,outputUAV.ReleaseAndGetAddressOf()),"output UAV");
  auto maskTexture=[&](auto& srv,auto& uav){
   ComPtr<ID3D11Texture2D> tex;
   texture(w,h,DXGI_FORMAT_R32_UINT,D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS,tex);
   check(device->CreateShaderResourceView(tex.Get(),nullptr,srv.ReleaseAndGetAddressOf()),"shadow SRV");
   check(device->CreateUnorderedAccessView(tex.Get(),nullptr,uav.ReleaseAndGetAddressOf()),"shadow UAV");
  };
  maskTexture(shadowSRV,shadowUAV);maskTexture(receiverSRV,receiverUAV);
  texture(w,h,DXGI_FORMAT_R8G8B8A8_UNORM,D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_RENDER_TARGET,postInput);check(device->CreateShaderResourceView(postInput.Get(),nullptr,postSRV.ReleaseAndGetAddressOf()),"post SRV");check(device->CreateRenderTargetView(postInput.Get(),nullptr,postRTV.ReleaseAndGetAddressOf()),"post RTV");
  structured(((w+15)/16)*((h+15)/16)*55,4,tiles,tileSRV,tileUAV);sw=w;sh=h;serial=~uint64_t(0);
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
   createSource(sw,sh,DXGI_FORMAT_R16_UINT,motionTagTex,motionTagSRV);
   for(int i=0;i<2;i++){
    texture(sw,sh,DXGI_FORMAT_R32G32B32A32_UINT,D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_UNORDERED_ACCESS,motionNearTex[i]);
    check(device->CreateShaderResourceView(motionNearTex[i].Get(),nullptr,motionNearSRV[i].ReleaseAndGetAddressOf()),"motion near SRV");
    check(device->CreateUnorderedAccessView(motionNearTex[i].Get(),nullptr,motionNearUAV[i].ReleaseAndGetAddressOf()),"motion near UAV");
   }
   motionW=sw;motionH=sh;
  }
  if(backW!=indexW || backH!=indexH){createSource(indexW,indexH,DXGI_FORMAT_R16_UINT,backIndices,backSRV);backW=indexW;backH=indexH;}
  if(!motionBuffer)structured(gsp::object_slots+1,16,motionBuffer,motionSRV,motionBufferUAV);
 }
 // Uploads the motion layer for this page (sourceMode 2 centres the page at +68).
 void uploadMotion(int stride,int w,int h){
  motionValid=false;
  const auto clear=[&]{pendingTags={};pendingBack={};pendingMotion={};};
  const size_t need=size_t(h-1)*stride+w;
  if(pendingTags.size()<need || pendingBack.size()<need || pendingMotion.size()<size_t(gsp::object_slots+1)*4){clear();return;}
  ensureMotion(w,h);
  const int shift=sourceMode==2?68:0;
  const int copy_h=std::min(h,sh), copy_w=std::min(w,std::max(0,sw-shift));
  if(motionTagRows.size()!=size_t(sw)*sh)motionTagRows.assign(size_t(sw)*sh,0);
  else if(shift>0 || copy_w<sw || copy_h<sh)std::fill(motionTagRows.begin(),motionTagRows.end(),uint16_t(0));
  for(int y=0;y<copy_h;++y)std::memcpy(motionTagRows.data()+size_t(y)*sw+shift,pendingTags.data()+size_t(y)*stride,size_t(copy_w)*sizeof(uint16_t));
  ctx->UpdateSubresource(motionTagTex.Get(),0,nullptr,motionTagRows.data(),sw*2,0);
  ctx->UpdateSubresource(backIndices.Get(),0,nullptr,pendingBack.data(),stride*2,0);
  ctx->UpdateSubresource(motionBuffer.Get(),0,nullptr,pendingMotion.data(),0,0);
  motionCpu.assign(pendingMotion.begin(),pendingMotion.begin()+ptrdiff_t(gsp::object_slots+1)*4);
  motionValid=true;
  pendingTags={};pendingBack={};pendingMotion={};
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
   // Bit coverage followed by packed displayed palette owners (four bytes per
   // word). A neighbouring sprite must not borrow another object's silhouette.
   const int shift=padded?68:0;coverageBits.assign(size_t(h)*(32+256),0);
   const auto source=hasShadowlessFrame?withoutBlobs:pixels;
   const int coverageStride=hasShadowlessFrame?stride:sourceStride;
   for(int y=0;y<h;++y){const uint16_t* row=source.data()+size_t(y)*coverageStride;uint32_t* bits=coverageBits.data()+size_t(y)*32;
    uint32_t* owners=coverageBits.data()+size_t(h)*32+size_t(y)*256;
    for(int x=0;x<w;++x)if(row[x]&4096){const int at=x+shift;if(at<1024){
     bits[at>>5]|=1u<<(at&31);owners[at>>2]|=(1u+((row[x]&4032u)>>6))<<((at&3)*8);
    }}}
  }
  ctx->UpdateSubresource(palette.Get(),0,nullptr,pens.data(),4096*4,0);
  uploadMotion(stride,w,h);
  compose(packet,s);
 }
 void update(std::span<const uint32_t> pixels,int w,int h,const EffectPacket& packet,const PcSettings& s){
  if(w<32||h<32||w>1024||h>512||pixels.size()!=size_t(w)*h)throw std::runtime_error("Invalid resident source size");init();resizeSource(w,h);unbind();
  pixelCoverage=false;sourceMode=0;coverageValid=false;hasShadowlessFrame=false;motionValid=false;
  ctx->UpdateSubresource(input.Get(),0,nullptr,pixels.data(),w*4,0);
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
  if(!same){floorTexture.Reset();floorSRV.Reset();floorUAV.Reset();stainTexture.Reset();stainSRV.Reset();stainUAV.Reset();}
  if(!same){bodyTexture.Reset();bodySRV.Reset();bodyUAV.Reset();pendingBodies.clear();}
  if(same){p.panX=cameraX-x;p.panY=cameraY-y;p.brassDt=float(std::min<uint64_t>(packet.frame-floorFrame,8))*.01827925f;}
  if(packet.in_arena && ((p.mask&(512u|2048u|32768u))||floorTexture)){
   const int margin=(p.mask&2048)?144:0;
   if(!floorTexture || x-margin<floorLeft || y-margin<floorTop || x+sw+margin>floorRight || y+sh+margin>floorBottom){
    // Grow in chunks during a pan; keep the old marks at their world positions.
    int left=x-margin,top=y-margin,right=x+sw+margin,bottom=y+sh+margin;
    if(floorTexture){
     left=std::min(floorLeft,left<floorLeft?left-64:left);top=std::min(floorTop,top<floorTop?top-64:top);
     right=std::max(floorRight,right>floorRight?right+64:right);
     bottom=std::max(floorBottom,bottom>floorBottom?bottom+64:bottom);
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
   batch[count++]={b.x-floorLeft,b.y-floorTop,b.scale,b.oid,b.seed,b.upper,b.lower,b.flags};
   if(count==batch.size())flush();return true;
  });
  if(count)flush();
  layer=nullptr;ctx->CSSetUnorderedAccessViews(0,1,&layer,nullptr);
 }
 void compose(const EffectPacket& packet,const PcSettings& s){
  if(!output)throw std::runtime_error("No captured frame");
  if(gpuTiming)gpuCompose.start(device.Get(),ctx.Get());passes.begin(device.Get(),ctx.Get());
  const int w=sw,h=sh;
  bool fresh=serial!=packet.serial;Params p{};p.width=w;p.height=h;p.sourceMode=sourceMode;p.pad=pixelCoverage;p.tileWidth=(w+15)/16;
  p.dt=fresh?packet.dt:0;p.reset=fresh&&packet.reset;p.mask=s.enhance?((s.particles?1:0)|(s.blood?2:0)|(s.debris?4:0)|(s.smoke?8:0)|(s.fire?16:0)|(s.voxels?32:0)|arena_effect_mask(s)|environment_effect_mask(s))&~(8u|65536u):0; // smoke particles and fluid smoke field removed
  p.visualLevels=s.enhance?environment_levels(s):0;
  p.roomMood=unsigned(room_theme(packet.room))|((packet.room&0xffffu)<<8);
  const int lightOffset=sourceMode==2?68:0;
  LightingFrame lighting;
  if(packet.in_arena && packet.geometry.floor.w>0 && packet.geometry.floor.h>0) {
   lighting=roomLighting.build(packet,w,lightOffset);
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
   if(p.cinema.quality || p.previousCinema.quality)p.mask|=RoomCinemaEffectMask;
   p.roomMood=p.cinema.mood;
  } else if(!packet.in_arena) {
   roomLighting.reset();
  }
  ID3D11ShaderResourceView* dxr=nullptr;
  composed.valid=false;
  if(dxrHeld){hardware.consumed();dxrHeld=false;}   // the previous frame's map may now be rewritten
  // Every arena room, its entry pan and room-to-room scrolls (room_lighting.cpp).
  if(s.hardware_rt && lighting.floor[2]>0 &&
     hardware.prepare(device.Get(),ctx.Get(),false)){
      static constexpr unsigned fogSteps[]{0,4,6,8};
      lighting.volumetricSteps=fogSteps[std::clamp(s.vol_light,0,3)];
      dxr=hardware.render(packet,std::move(lighting),w,h,lightOffset,
                          coverageValid?std::span<const uint32_t>(coverageBits):std::span<const uint32_t>());
      if(dxr)p.mask|=HardwareRayTracingEffectMask;
  }
  if(s.hardware_rt){
   p.mask&=~(1u<<24);
   p.visualLevels&=~(3u<<4);
  }
  usesShadowlessFrame=s.hardware_rt && hasShadowlessFrame;
  auto* arcadeIndices=usesShadowlessFrame?shadowlessSRV.Get():indicesSRV.Get();
  p.spawns=fresh&&s.enhance?unsigned(std::min(packet.spawns.size(),size_t(256))):0;
  std::copy_n(packet.spawns.begin(),p.spawns,p.commands);
  if(sourceMode==2)for(unsigned i=0;i<p.spawns;++i)
   if(p.commands[i].kind==10)p.commands[i].x+=68; // centered native aperture
  p.tick=unsigned(packet.frame);fxTick=unsigned(packet.frame);
  if(packet.in_arena && packet.studio.mountY!=0)p.vent={packet.studio.mountX-sw*.5f+66+(sourceMode==2?68.f:0.f),packet.studio.mountY+155,1,0};
  if(p.mask&(2048|32768|65536|(1u<<24))){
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
  if(p.mask&65536)for(unsigned i=0;i<p.spawns && p.flowCount<32;i++){
   auto c=p.commands[i];unsigned kind=unsigned(c.kind);
   if(kind!=15 && kind!=3 && kind!=13 && kind!=17)continue;
   p.flowEvents[2*p.flowCount]={c.x+(sourceMode==2?68.f:0.f),c.y,c.radius,c.power};
   p.flowEvents[2*p.flowCount+1]={float(kind),c.pad0,c.pad1,0};++p.flowCount;
  }
  prepareBrass(packet,p);
  ctx->UpdateSubresource(constants.Get(),0,nullptr,&p,0,0);auto cb=constants.Get();ctx->CSSetConstantBuffers(0,1,&cb);
  if(fresh)prevDirector=director;
  director=packet.weaponFx.director;
  std::array<CombatGlyphGpu,kCombatGlyphCapacity> glyphs{};
  CombatParamsGpu combat{0,unsigned((w+15)/16),kCombatTileCapacity,0};
  const unsigned combatTileCount=unsigned((h+15)/16)*combat.tileWidth;
  const auto addGlyph=[&](float x,float y,float dx,float dy,float strength,uint32_t kind,uint32_t family){
   if(combat.count>=glyphs.size())return;
   const auto index=combat.count;
   glyphs[combat.count++]={x,y,dx,dy,strength,kind,family,weapon_fx_signatures[family].color};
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
             uint32_t(event.kind),family);
   }
  }
  if(combat.count){
   ctx->UpdateSubresource(combatGlyphs.Get(),0,nullptr,glyphs.data(),0,0);
   D3D11_BOX range{0,0,0,combatTileCount*kCombatTileCapacity*4,1,1};
   ctx->UpdateSubresource(combatTiles.Get(),0,&range,combatTileIndices.data(),0,0);
  }
  ctx->UpdateSubresource(combatConstants.Get(),0,nullptr,&combat,0,0);
  heldGlyphs=glyphs;heldCombat=combat;heldCombatTiles=combatTileCount;glyphsShifted=false;
  passes.mark(ctx.Get(),1);
  ID3D11UnorderedAccessView* u[]={bodyUAV.Get(),nullptr,poolUAV.Get(),tileUAV.Get(),lightUAV.Get(),cursorUAV.Get(),floorUAV.Get(),stainUAV.Get()};ctx->CSSetUnorderedAccessViews(0,8,u,nullptr);
  if((p.mask&2048) && packet.in_arena){stampBodies(packet,fresh);auto debris=bodyUAV.Get();ctx->CSSetUnorderedAccessViews(0,1,&debris,nullptr);}
  if(flowActive && (p.mask&65536) && packet.in_arena && !p.reset && !p.clearBrass){
   auto flow=flowSRV[flowRead].Get();auto linear=sampler.Get();
   ctx->CSSetShaderResources(13,1,&flow);ctx->CSSetSamplers(0,1,&linear);
  }
  passes.mark(ctx.Get(),2);ctx->CSSetShader(cs[0].Get(),nullptr,0);ctx->Dispatch(27,1,1);ctx->CSSetShader(cs[1].Get(),nullptr,0);ctx->Dispatch(1,1,1);
  // Particles and stains of every spawn command in parallel (one group each).
  if(p.spawns){ctx->CSSetShader(cs[10].Get(),nullptr,0);ctx->Dispatch(p.spawns,8,1);}
  passes.mark(ctx.Get(),3);constexpr UINT emptyTiles[4]{};
  ctx->ClearUnorderedAccessViewUint(tileUAV.Get(),emptyTiles);
  // Run the update pass once more after the last category is switched off, so the
  // pool is emptied (every kind is then disabled) instead of keeping stale particles
  // that would reappear and finish their life when a category is turned back on.
  const unsigned particleMask=(p.mask|lastParticleMask)&((1u<<21)-1);
  composed.binGroups=particleMask?((particleMask&(1u<<18))?26u:(particleMask&512u)?18u:16u):0u;
  if(particleMask){
   ctx->CSSetShader(cs[2].Get(),nullptr,0);ctx->Dispatch(composed.binGroups,1,1);
  }
  if(fresh)lastParticleMask=p.mask&((1u<<21)-1);passes.mark(ctx.Get(),4);
  unbind();
  if((p.mask&65536) && packet.in_arena){
   if(!flowSRV[0])for(int i=0;i<2;i++){
    ComPtr<ID3D11Texture2D> tex;texture((w+3)/4,(h+3)/4,DXGI_FORMAT_R16G16B16A16_FLOAT,D3D11_BIND_UNORDERED_ACCESS|D3D11_BIND_SHADER_RESOURCE,tex);
    check(device->CreateShaderResourceView(tex.Get(),nullptr,&flowSRV[i]),"smoke SRV");check(device->CreateUnorderedAccessView(tex.Get(),nullptr,&flowUAV[i]),"smoke UAV");
   }
   if(!flowActive || p.reset || p.clearBrass){constexpr float zero[4]{};ctx->ClearUnorderedAccessViewFloat(flowUAV[flowRead].Get(),zero);}
   if(fresh && (p.dt>0 || p.flowCount || (p.floorPan && (p.panX || p.panY)))){
    auto src=flowSRV[flowRead].Get();auto dst=flowUAV[flowRead^1].Get();auto linear=sampler.Get();
    ctx->CSSetSamplers(0,1,&linear);ctx->CSSetShaderResources(13,1,&src);ctx->CSSetUnorderedAccessViews(0,1,&dst,nullptr);
    ctx->CSSetShader(cs[6].Get(),nullptr,0);ctx->Dispatch((w+31)/32,(h+31)/32,1);unbind();flowRead^=1;
   }
   flowActive=true;
  }else flowActive=false;
  passes.mark(ctx.Get(),5);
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
  ID3D11ShaderResourceView* srvs[]={inputSRV.Get(),nullptr,tileSRV.Get(),poolSRV.Get(),lightSRV.Get(),arcadeIndices,paletteSRV.Get(),nullptr,floorSRV.Get(),shadowSRV.Get(),nullptr,receiverSRV.Get(),stainSRV.Get(),flowActive?flowSRV[flowRead].Get():nullptr};auto linear=sampler.Get();ctx->CSSetSamplers(0,1,&linear);ctx->CSSetShaderResources(0,14,srvs);
  auto combatSrv=combatGlyphSRV.Get();ctx->CSSetShaderResources(16,1,&combatSrv);
  auto combatTileSrv=combatTileSRV.Get();ctx->CSSetShaderResources(17,1,&combatTileSrv);
  auto combatBuffer=combatConstants.Get();ctx->CSSetConstantBuffers(2,1,&combatBuffer);
  passes.mark(ctx.Get(),6);if(dxr)hardware.acquire();passes.mark(ctx.Get(),7);
  ctx->CSSetShaderResources(15,1,&dxr);
  if(dxr)runGi(s,packet,w,h,sourceMode==2?68:0);
  else{ID3D11Buffer* noGi=nullptr;ctx->CSSetConstantBuffers(1,1,&noGi);}
  passes.mark(ctx.Get(),8);auto bodies=bodySRV.Get();ctx->CSSetShaderResources(14,1,&bodies);
  std::fill(std::begin(u),std::end(u),nullptr);u[1]=outputUAV.Get();ctx->CSSetUnorderedAccessViews(0,6,u,nullptr);ctx->CSSetShaderResources(0,14,srvs);ctx->CSSetShader(cs[3].Get(),nullptr,0);ctx->Dispatch((w+7)/8,(h+7)/8,1);
  if(motionValid){
   // The same lit composite of the page without world sprites: what a moving
   // sprite uncovers between game frames. It writes only its own output.
   auto back=outputBackUAV.Get();ctx->CSSetUnorderedAccessViews(1,1,&back,nullptr);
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
  
  passes.mark(ctx.Get(),9);passes.end(ctx.Get());if(gpuTiming)gpuCompose.stop(ctx.Get());
  if(dxr)dxrHeld=true;   // released at the next game-frame compose (see above)
  for(size_t i=0;i<composed.srvs.size();++i)composed.srvs[i]=srvs[i];
  composed.bodies=bodySRV;composed.dxr=dxr;composed.gi=dxr && lastGi[0];
  composed.giCascade=composed.gi?lastGi[0]:nullptr;composed.giLuma=composed.gi?lastGi[1]:nullptr;
  composed.frameDt=fresh?packet.dt:0.f;composed.lag=0;
  *composedParams=p;composed.valid=true;
  serial=packet.serial;++frame;
 }
 // Display offset (pixels) of the moving world sprite that covers most of an
 // output-pixel box: where it is drawn `lag` of a video frame before its
 // newest picture (same glide as the display pass).
 bool spriteLag(int x0,int y0,int x1,int y1,float lag,float& ox,float& oy){
  ox=oy=0;
  if(!motionValid || motionTagRows.size()!=size_t(sw)*sh || motionCpu.size()<size_t(gsp::object_slots+1)*4)return false;
  x0=std::max(x0,0);y0=std::max(y0,0);x1=std::min(x1,sw-1);y1=std::min(y1,sh-1);
  uint16_t tags[4]{};unsigned hits[4]{};
  for(int y=y0;y<=y1;y+=2)for(int x=x0;x<=x1;x+=2){
   const uint16_t t=motionTagRows[size_t(y)*sw+x];if(!t)continue;
   for(int i=0;i<4;++i)if(tags[i]==t || !tags[i]){tags[i]=t;++hits[i];break;}
  }
  int best=0;for(int i=1;i<4;++i)if(hits[i]>hits[best])best=i;
  if(!hits[best] || tags[best]>gsp::object_slots)return false;
  const float* v=&motionCpu[size_t(tags[best])*4];
  const float f=std::clamp(1.f-(v[3]+1.f-lag)/std::max(v[2],1.f),0.f,1.f);
  ox=-v[0]*f;oy=-v[1]*f;
  return ox!=0 || oy!=0;
 }
 // Between game frames: re-bin and re-composite so moving particles are drawn
 // where they were `lag` of a game frame ago (resident simulation unchanged),
 // and contact shadows and weapon muzzle/wake glyphs stay with their gliding sprite.
 void particlePass(float lag){
  if(!composed.valid || std::abs(lag-composed.lag)<.004f)return;
  auto& p=*composedParams;
  const bool particles=composed.binGroups && composed.frameDt>0;
  const int w=sw,h=sh;
  bool shadows=false,glyphs=false;
  std::array<CombatGlyphGpu,kCombatGlyphCapacity> moved;
  if(motionValid){
   const int shift=sourceMode==2?68:0;
   for(unsigned i=0;i<p.casterCount;++i){
    const auto& c=p.casters[i];float ox,oy;
    spriteLag(int(c.x)+shift,int(c.y),int(c.x+c.w)+shift-1,int(c.y+c.h)-1,lag,ox,oy);
    if(ox!=p.casterLag[i].x || oy!=p.casterLag[i].y)shadows=true;
    p.casterLag[i]={ox,oy,0,0};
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
  p.particleLag=lag*composed.frameDt;
  unbind();
  ctx->UpdateSubresource(constants.Get(),0,nullptr,&p,0,0);auto cb=constants.Get();ctx->CSSetConstantBuffers(0,1,&cb);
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
   ctx->UpdateSubresource(combatGlyphs.Get(),0,nullptr,moved.data(),0,0);
   D3D11_BOX range{0,0,0,heldCombatTiles*kCombatTileCapacity*4,1,1};
   ctx->UpdateSubresource(combatTiles.Get(),0,&range,combatTileIndices.data(),0,0);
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
  auto linear=sampler.Get();ctx->CSSetSamplers(0,1,&linear);ctx->CSSetShaderResources(0,14,srvs);
  auto combatSrv=combatGlyphSRV.Get();ctx->CSSetShaderResources(16,1,&combatSrv);
  auto combatTileSrv=combatTileSRV.Get();ctx->CSSetShaderResources(17,1,&combatTileSrv);
  auto combatBuffer=combatConstants.Get();ctx->CSSetConstantBuffers(2,1,&combatBuffer);
  ctx->CSSetShaderResources(15,1,&composed.dxr);
  if(composed.gi){auto gcb=giConstants.Get();ctx->CSSetConstantBuffers(1,1,&gcb);ID3D11ShaderResourceView* gi[]{composed.giCascade.Get(),composed.giLuma.Get()};ctx->CSSetShaderResources(18,2,gi);}
  else if(composed.dxr){auto gcb=giConstants.Get();ctx->CSSetConstantBuffers(1,1,&gcb);}   // volumetric constants only
  else{ID3D11Buffer* noGi=nullptr;ctx->CSSetConstantBuffers(1,1,&noGi);}
  auto bodies=composed.bodies.Get();ctx->CSSetShaderResources(14,1,&bodies);
  ID3D11UnorderedAccessView* u[6]{};u[1]=outputUAV.Get();ctx->CSSetUnorderedAccessViews(0,6,u,nullptr);
  ctx->CSSetShader(cs[3].Get(),nullptr,0);ctx->Dispatch((w+7)/8,(h+7)/8,1);
  if(motionValid){
   auto back=outputBackUAV.Get();ctx->CSSetUnorderedAccessViews(1,1,&back,nullptr);
   auto backIndex=backSRV.Get();ctx->CSSetShaderResources(5,1,&backIndex);
   ctx->Dispatch((w+7)/8,(h+7)/8,1);
  }
  unbind();
  {ID3D11ShaderResourceView* none[4]{};ctx->CSSetShaderResources(18,4,none);ID3D11ShaderResourceView* noDxr=nullptr;ctx->CSSetShaderResources(15,1,&noDxr);}
  p.particleLag=0;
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
           bool combatPresentation=true,bool allowMotion=true){
  unbind();ctx->OMSetRenderTargets(1,&rtv,nullptr);D3D11_VIEWPORT v{float(x),float(y),float(w),float(h),0,1};ctx->RSSetViewports(1,&v);ctx->RSSetState(raster.Get());
  const float overall=s.enhance?effect_level(s.combat_feedback):0;
  const float phase=motionLag>=0?std::clamp(1.f-motionLag,0.f,1.f):1.f;
  const auto mix=[&](float a,float b){return a+(b-a)*phase;};
  Display d{float(sw),float(sh),float(w),float(h),unsigned(s.filter),float(s.glow),float(s.sharpen),float(s.curvature),dx,dy};
  d.hitFlash=!combatPresentation||s.reduce_flashing?0:mix(prevDirector.hit_flash,director.hit_flash)*overall*effect_level(s.hit_flash);
  d.vignette=!combatPresentation||s.reduce_flashing?0:mix(prevDirector.vignette,director.vignette)*overall*effect_level(s.edge_effects);
  d.chromatic=!combatPresentation||s.reduce_flashing?0:mix(prevDirector.chromatic_split,director.chromatic_split)*overall*effect_level(s.edge_effects);
  d.sourceMode=sourceMode;
  d.padding2=s.enhance?float(fxTick%65536u)+phase:-1.f; // blast fire clock for hiresFire
  const bool moving=motionValid && s.filter<8 && allowMotion && motionLag>=0;
  d.pad[0]=moving?motionLag:0.f;d.pad[1]=moving?1.f:0.f;
  ctx->UpdateSubresource(displayConstants.Get(),0,nullptr,&d,0,0);auto cb=displayConstants.Get();ctx->PSSetConstantBuffers(1,1,&cb);
  auto srv=outputSRV.Get();ctx->PSSetShaderResources(0,1,&srv);auto filtered=s.filter==9?postSRV.Get():filteredSRV.Get();ctx->PSSetShaderResources(2,1,&filtered); // mode 9 (Modern clean) shows the post pass; 8 shows the CRT chain
  ID3D11ShaderResourceView* protectedSources[]={usesShadowlessFrame?shadowlessSRV.Get():indicesSRV.Get(),shadowSRV.Get()};
  ctx->PSSetShaderResources(3,2,protectedSources);
  ID3D11ShaderResourceView* motionInputs[]={moving?outputBackSRV.Get():nullptr,moving?motionTagSRV.Get():nullptr,
                                            moving?motionNearSRV[1].Get():nullptr,moving?motionSRV.Get():nullptr};
  ctx->PSSetShaderResources(6,4,motionInputs);
  auto sam=sampler.Get();ctx->PSSetSamplers(0,1,&sam);ctx->VSSetShader(vs.Get(),nullptr,0);ctx->PSSetShader(ps.Get(),nullptr,0);ctx->IASetInputLayout(nullptr);ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);ctx->OMSetBlendState(nullptr,nullptr,~0u);ctx->OMSetDepthStencilState(nullptr,0);ctx->Draw(3,0);unbind();
 }
 void ensurePreset(int mode){
  if(mode<5){requested=mode;return;}
  if(!library){wchar_t path[32768];GetModuleFileNameW(nullptr,path,32768);auto dll=std::filesystem::path(path).parent_path()/L"librashader_d3d11.dll";library=LoadLibraryW(dll.c_str());if(!library)throw std::runtime_error("librashader_d3d11.dll unavailable");
   load(presetCreate,"libra_preset_create");load(presetFree,"libra_preset_free");load(chainCreate,"libra_d3d11_filter_chain_create_deferred");load(chainFree,"libra_d3d11_filter_chain_free");load(chainFrame,"libra_d3d11_filter_chain_frame");load(errorFree,"libra_error_free");}
  if(preparing.valid()&&preparing.wait_for(std::chrono::seconds(0))==std::future_status::ready){auto p=preparing.get();if(!p.error.empty()){failedPreset=p.mode;throw std::runtime_error(p.error);}if(chain)chainFree(&chain);ctx->ExecuteCommandList(p.commands.Get(),FALSE);chain=p.chain;active=p.mode;}
  // A missing or broken preset is not recompiled every frame; the Modern
  // GPU path stays in use until another picture mode is chosen.
  if(active==mode||preparing.valid()||failedPreset==mode)return;
  failedPreset=-1;
  requested=mode;
  preparing=std::async(std::launch::async,[this,mode]{Prepared out;out.mode=mode;libra_shader_preset_t preset{};
   try{wchar_t exe[32768];GetModuleFileNameW(nullptr,exe,32768);const char* names[]={"crt-guest-advanced.slangp","crt-royale.slangp","crt-lottes.slangp"};auto path=std::filesystem::path(exe).parent_path()/"shaders"/"crt"/names[mode-5];auto utf=path.u8string();
    auto error=presetCreate(reinterpret_cast<const char*>(utf.c_str()),&preset);if(error){errorFree(&error);throw std::runtime_error("CRT preset parse failed");}
    ComPtr<ID3D11DeviceContext> deferred;check(device->CreateDeferredContext(0,&deferred),"preset deferred context");
    filter_chain_d3d11_opt_t options{};options.version=0;error=chainCreate(&preset,device.Get(),deferred.Get(),&options,&out.chain);if(error){errorFree(&error);throw std::runtime_error("D3D11 CRT compilation failed");}
    check(deferred->FinishCommandList(FALSE,&out.commands),"preset commands");
   }catch(const std::exception& e){out.error=e.what();if(preset)presetFree(&preset);if(out.chain)chainFree(&out.chain);}
   return out;});
 }
 void draw(HWND hwnd,int width,int height,int x,int y,int w,int h,const PcSettings& s,bool ui,bool one_shot,float dx,float dy,int baseW=0,int baseH=0){
  if(!device||(!output&&!menuScene)||width<1||height<1||width>16384||height>16384||uint64_t(width)*height>16777216||w<=0||h<=0)throw std::runtime_error("Invalid resident destination");
  // A nonblocking Present can leave the finished image queued in the back
  // buffer. Retry that image without adding another fullscreen draw ahead of it.
  oneShot=one_shot;
  if(!oneShot && retryPresent && hwnd==window && width==cw && height==ch && ui==lastOverlay)return;
  retryPresent=false;lastOverlay=ui;
  if(gpuTiming)gpuDisplay.start(device.Get(),ctx.Get());
  resizeTarget(hwnd,width,height);applyExclusive(hwnd,width,height);float black[4]={0,0,0,1};ctx->ClearRenderTargetView(target.Get(),black);ensurePreset(s.filter);
  syncMotion=s.vsync;
  if(!menuScene && motionLag>=0)particlePass(motionLag);
  // Exclusive fullscreen tears natively; ALLOW_TEARING is invalid there.
  useTearing=supportsTearing&&!s.vsync&&!inExclusive;
  if(menuScene)drawMenuScene(width,height);
  else{
  const bool crtActive=s.filter>=5&&active==s.filter&&chain;
  const bool needPost=crtActive || (s.filter>=4 && motionLag<0);
  const bool motionChanged=motionLag>=0 && (motionValid || composed.binGroups) && std::abs(motionLag-postLag)>=.004f;
  if(needPost && (postFrame!=frame||postGlow!=s.glow||postSharpen!=s.sharpen||motionChanged)){
   PcSettings pre=s;pre.filter=4;pre.curvature=0;
   quad(postRTV.Get(),0,0,sw,sh,pre,0,0,false,motionLag>=0);
   postFrame=frame;postGlow=s.glow;postSharpen=s.sharpen;postLag=motionLag;++postSerial;
  }
  if(crtActive){
   // Zoom punch scales the final quad only. Keep the CRT chain at the
   // unzoomed size so its targets are not rebuilt on every impact.
   const int fwW=baseW>0?baseW:w,fwH=baseH>0?baseH:h;
   if(fw!=fwW||fh!=fwH){unbind();texture(fwW,fwH,DXGI_FORMAT_R8G8B8A8_UNORM,D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE,filteredTexture);check(device->CreateRenderTargetView(filteredTexture.Get(),nullptr,filteredRTV.ReleaseAndGetAddressOf()),"filtered RTV");check(device->CreateShaderResourceView(filteredTexture.Get(),nullptr,filteredSRV.ReleaseAndGetAddressOf()),"filtered SRV");fw=fwW;fh=fwH;chainPost=~uint64_t(0);}
   if(chainPost!=postSerial||chainMode!=s.filter||chainHandle!=static_cast<void*>(chain)){
   libra_viewport_t viewport{0,0,unsigned(fw),unsigned(fh)};frame_d3d11_opt_t options{};options.version=0;options.frame_direction=1;options.total_subframes=options.current_subframe=1;auto e=chainFrame(&chain,ctx.Get(),size_t(frame),postSRV.Get(),filteredRTV.Get(),&viewport,nullptr,&options);if(e){errorFree(&e);throw std::runtime_error("D3D11 CRT frame failed");}
   chainPost=postSerial;chainMode=s.filter;chainHandle=static_cast<void*>(chain);}
   PcSettings final=s;final.filter=8;final.glow=final.sharpen=0;quad(target.Get(),x,y,w,h,final,dx,dy,true,false);}
  else if(s.filter>=4 && motionLag<0){PcSettings final=s;final.filter=9;quad(target.Get(),x,y,w,h,final,dx,dy,true,false);}
  else if(s.filter>=4){PcSettings final=s;final.filter=4;quad(target.Get(),x,y,w,h,final,dx,dy,true,true);}
  else quad(target.Get(),x,y,w,h,s,dx,dy,true,true);
  if(replayRecord&&replayTag!=replayLast)replayCapture(s);
  if(replayView.on&&replaySRV)drawReplay(width,height);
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
 // Keeps this composed frame in the replay ring. 16-bit slices when the device
 // renders B5G6R5 (240 x ~0.8 MB), else smaller RGBA8 ones; a failed allocation
 // just turns the replay off.
 void replayCapture(const PcSettings& s){
  if(replayFailed||!output||sw<=0||sh<=0)return;
  if(!replayRing||replaySW!=sw||replaySH!=sh){
   replayRing.Reset();replaySRV.Reset();replayRTV.clear();
   clipTex.Reset();clipSRV.Reset();clipTags.clear();clipReady=false;
   UINT support=0;const UINT need=D3D11_FORMAT_SUPPORT_TEXTURE2D|D3D11_FORMAT_SUPPORT_RENDER_TARGET|D3D11_FORMAT_SUPPORT_SHADER_SAMPLE;
   const bool compact=SUCCEEDED(device->CheckFormatSupport(DXGI_FORMAT_B5G6R5_UNORM,&support))&&(support&need)==need;
   replayH=std::min(sh,compact?432:324);replayW=std::max(1,int(std::lround(double(replayH)*sw/sh)));
   D3D11_TEXTURE2D_DESC d{};d.Width=UINT(replayW);d.Height=UINT(replayH);d.MipLevels=1;d.ArraySize=kReplaySlots;
   d.Format=compact?DXGI_FORMAT_B5G6R5_UNORM:DXGI_FORMAT_R8G8B8A8_UNORM;d.SampleDesc.Count=1;d.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;
   if(FAILED(device->CreateTexture2D(&d,nullptr,&replayRing))||FAILED(device->CreateShaderResourceView(replayRing.Get(),nullptr,&replaySRV))){
    replayRing.Reset();replaySRV.Reset();replayFailed=true;return;}
   replayRTV.resize(kReplaySlots);
   for(UINT i=0;i<kReplaySlots;++i){D3D11_RENDER_TARGET_VIEW_DESC r{};r.Format=d.Format;r.ViewDimension=D3D11_RTV_DIMENSION_TEXTURE2DARRAY;
    r.Texture2DArray.FirstArraySlice=i;r.Texture2DArray.ArraySize=1;
    if(FAILED(device->CreateRenderTargetView(replayRing.Get(),&r,&replayRTV[i]))){replayRing.Reset();replaySRV.Reset();replayRTV.clear();replayFailed=true;return;}}
   replayTags.assign(kReplaySlots,~uint64_t(0));replayHead=0;replaySW=sw;replaySH=sh;
  }
  PcSettings cap=s;cap.filter=1;cap.curvature=0;cap.glow=cap.sharpen=0;
  quad(replayRTV[replayHead].Get(),0,0,replayW,replayH,cap,0,0,false,false);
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
                     r.flash,r.chroma,0.f,0.f};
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
   const float want=std::clamp(menuAuto*std::sqrt(menuBudget/std::max(ms,.1f)),.4f,1.f);
   menuAuto+=(want-menuAuto)*(want<menuAuto?.35f:.08f);
  }
  const float limit=std::min(1.f,1440.f/float(height))*std::min(menuScale,menuAuto);
  const int iw=std::max(64,int(width*limit)),ih=std::max(36,int(height*limit));
  if(iw!=menuW||ih!=menuH){unbind();ID3D11ShaderResourceView* none=nullptr;ctx->PSSetShaderResources(5,1,&none);
   texture(iw,ih,DXGI_FORMAT_R16G16B16A16_FLOAT,D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE,menuHdr);
   check(device->CreateRenderTargetView(menuHdr.Get(),nullptr,menuRTV.ReleaseAndGetAddressOf()),"menu RTV");
   check(device->CreateShaderResourceView(menuHdr.Get(),nullptr,menuSRV.ReleaseAndGetAddressOf()),"menu SRV");menuW=iw;menuH=ih;}
  const float params[12]{menuTime,float(iw),float(ih),menuCalm,float(width),float(height),menuFeedSRV?float(menuFeedSlots):0.f,menuFeedSRV?float(menuLeaders):0.f,menuFeedSRV?float(menuPhrases):0.f,menuMagSRV?1.f:0.f,menuForcedChannel(),0};
  ctx->UpdateSubresource(menuConstants.Get(),0,nullptr,params,0,0);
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
  menuMagTried=true;menuMagSRV.Reset();menuMag.Reset();
  wchar_t exe[MAX_PATH]{};const DWORD en=GetModuleFileNameW(nullptr,exe,MAX_PATH);
  const std::wstring exeDir=en&&en<MAX_PATH?std::filesystem::path(exe).parent_path().wstring():std::wstring();
  const HRESULT co=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
  struct CoScope{bool on;~CoScope(){if(on)CoUninitialize();}} scope{SUCCEEDED(co)};
  ComPtr<IWICImagingFactory> wic;
  if(FAILED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&wic))))return;
  for(const std::wstring& dir:{g_menuMagDir,exeDir})for(const wchar_t* name:{L"menu-magazine.png",L"menu-magazine.jpg",L"menu-magazine.jpeg"}){
   if(dir.empty())continue;
   const std::wstring path=dir+L"\\"+name;
   ComPtr<IWICBitmapDecoder> dec;ComPtr<IWICBitmapFrameDecode> frame;
   if(FAILED(wic->CreateDecoderFromFilename(path.c_str(),nullptr,GENERIC_READ,WICDecodeMetadataCacheOnDemand,&dec))||FAILED(dec->GetFrame(0,&frame)))continue;
   UINT w{},h{};if(FAILED(frame->GetSize(&w,&h))||!w||!h)continue;
   ComPtr<IWICBitmapSource> src=frame;
   if(h>1024||w>1024){const double k=1024.0/std::max(w,h);const UINT sw=std::max(1u,UINT(w*k)),sh=std::max(1u,UINT(h*k));
    ComPtr<IWICBitmapScaler> scaler;
    if(FAILED(wic->CreateBitmapScaler(&scaler))||FAILED(scaler->Initialize(frame.Get(),sw,sh,WICBitmapInterpolationModeFant)))continue;
    src=scaler;w=sw;h=sh;}
   ComPtr<IWICFormatConverter> conv;std::vector<uint8_t> px(size_t(w)*h*4);
   if(FAILED(wic->CreateFormatConverter(&conv))||FAILED(conv->Initialize(src.Get(),GUID_WICPixelFormat32bppBGRA,WICBitmapDitherTypeNone,nullptr,0,WICBitmapPaletteTypeCustom))||
      FAILED(conv->CopyPixels(nullptr,w*4,UINT(px.size()),px.data())))continue;
   D3D11_TEXTURE2D_DESC d{};d.Width=w;d.Height=h;d.MipLevels=0;d.ArraySize=1;d.Format=DXGI_FORMAT_B8G8R8A8_UNORM;d.SampleDesc.Count=1;
   d.BindFlags=D3D11_BIND_SHADER_RESOURCE|D3D11_BIND_RENDER_TARGET;d.MiscFlags=D3D11_RESOURCE_MISC_GENERATE_MIPS;
   if(FAILED(device->CreateTexture2D(&d,nullptr,menuMag.ReleaseAndGetAddressOf()))||
      FAILED(device->CreateShaderResourceView(menuMag.Get(),nullptr,menuMagSRV.ReleaseAndGetAddressOf()))){menuMag.Reset();menuMagSRV.Reset();return;}
   ctx->UpdateSubresource(menuMag.Get(),0,nullptr,px.data(),w*4,0);ctx->GenerateMips(menuMagSRV.Get());
   return;
  }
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
  auto hr=swap->Present((syncMotion||inExclusive) && !oneShot ? 1 : 0,(oneShot ? 0u : DXGI_PRESENT_DO_NOT_WAIT)|(useTearing?DXGI_PRESENT_ALLOW_TEARING:0));retryPresent=hr==DXGI_ERROR_WAS_STILL_DRAWING;if(retryPresent)++presentRetries;if(retryPresent||hr==DXGI_STATUS_OCCLUDED)return false;check(hr,"Present");settleLatency();return true;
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
bool ResidentEffects::prepare(){STV_RESIDENT_TRY(impl_->init())}
void ResidentEffects::set_motion_layer(std::span<const uint16_t> tags,std::span<const uint16_t> background,std::span<const float> motion){
 impl_->pendingTags=tags;impl_->pendingBack=background;impl_->pendingMotion=motion;}
void ResidentEffects::set_motion_lag(float lag){impl_->motionLag=lag<0?-1.f:std::min(lag,1.f);}
bool ResidentEffects::update(std::span<const uint32_t> p,int w,int h,const EffectPacket& packet,const PcSettings& s){STV_RESIDENT_TRY(impl_->update(p,w,h,packet,s))}
bool ResidentEffects::update_arcade(std::span<const uint16_t> pixels,int stride,int w,int h,std::span<const uint32_t> pens,
                                    bool wide,bool title,const EffectPacket& packet,const PcSettings& s,bool coverage,
                                    std::span<const uint16_t> withoutBlobs){
 STV_RESIDENT_TRY(impl_->updateArcade(pixels,stride,w,h,pens,wide,title,packet,s,coverage,withoutBlobs))
}
bool ResidentEffects::recompose(const EffectPacket& packet,const PcSettings& s){STV_RESIDENT_TRY(impl_->compose(packet,s))}
bool ResidentEffects::draw(void* window,int cw,int ch,int x,int y,int w,int h,const PcSettings& s,bool overlay,bool one_shot,float dx,float dy,int base_w,int base_h){STV_RESIDENT_TRY(impl_->draw((HWND)window,cw,ch,x,y,w,h,s,overlay,one_shot,dx,dy,base_w,base_h))}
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
  next->errorFree=impl_->errorFree;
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
void ResidentEffects::set_menu_scene(bool on,float seconds,float scale,bool calm){impl_->menuScene=on;impl_->menuTime=seconds;impl_->menuScale=std::clamp(scale,.2f,1.f);impl_->menuCalm=calm?1.f:0.f;}
std::string ResidentEffects::pass_timing_json() const{if(!impl_||!impl_->passes.frames)return "{}";const auto& p=impl_->passes;static const char* names[]{"","setup","bodies","spawn","particles","flow","shadow","dxr_wait","gi","composite"};std::string o="{";char t[160];for(int i=1;i<10;++i){std::snprintf(t,sizeof t,"%s\"%s\": [%.3f, %.3f, %.3f]",i>1?", ":"",names[i],p.sum[size_t(i)]/double(p.frames),p.peak[size_t(i)],p.last[size_t(i)]);o+=t;}double l=0,m=0,x=0;if(impl_->hardware.trace_ms(l,m,x)){std::snprintf(t,sizeof t,", \"dxr_trace\": [%.3f, %.3f, %.3f]",m,x,l);o+=t;}return o+"}";}
std::string ResidentEffects::gpu_timing_json() const{if(!impl_)return "{}";char t[256];auto& c=impl_->gpuCompose;auto& d=impl_->gpuDisplay;std::snprintf(t,sizeof t,"{\"compose\": {\"count\": %llu, \"mean_ms\": %.4f, \"max_ms\": %.4f}, \"display\": {\"count\": %llu, \"mean_ms\": %.4f, \"max_ms\": %.4f}}",(unsigned long long)c.count,c.count?c.sumMs/double(c.count):0.0,c.maxMs,(unsigned long long)d.count,d.count?d.sumMs/double(d.count):0.0,d.maxMs);return t;}
void ResidentEffects::set_exclusive_fullscreen(bool on){if(!impl_)return;impl_->wantExclusive=on;if(!on)impl_->exclusiveFailed=false;
 // A swap chain that carries the frame-latency waitable flag cannot enter
 // exclusive fullscreen, so recreate it when the requested mode changes.
 const bool wantLatency=impl_->presentPacing&&!on;
 if(impl_->swap&&impl_->chainLatency!=wantLatency)impl_->releaseChain();}
bool ResidentEffects::exclusive_fullscreen() const{return impl_&&impl_->inExclusive;}
std::string ResidentEffects::exclusive_json() const{if(!impl_)return "{}";char t[200];std::snprintf(t,sizeof t,"{\"wanted\": %s, \"active\": %s, \"requests\": %llu, \"entries\": %llu, \"error\": \"%08lx\"}",impl_->wantExclusive?"true":"false",impl_->inExclusive?"true":"false",(unsigned long long)impl_->exclusiveRequests,(unsigned long long)impl_->exclusiveEntries,(unsigned long)impl_->exclusiveError);return t;}
uint64_t ResidentEffects::present_retries() const{return impl_?impl_->presentRetries:0;}
bool ResidentEffects::present_tearing() const{return impl_&&impl_->useTearing;}
bool ResidentEffects::present_ready() const{return !impl_||!impl_->presentPacing||impl_->presentReady();}
bool ResidentEffects::wait_present(unsigned timeout_ms){
    if(!impl_||!impl_->presentPacing||!impl_->frameLatency)return true;
    if(impl_->latencyCredit)return true;
    const ULONGLONG start=GetTickCount64();
    for(;;){
        const ULONGLONG spent=GetTickCount64()-start;
        if(WaitForSingleObject(impl_->frameLatency,spent<timeout_ms?DWORD(timeout_ms-spent):0)!=WAIT_OBJECT_0)break;
        if(impl_->latencyDebt){--impl_->latencyDebt;continue;}
        impl_->latencyCredit=true;return true;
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
bool ResidentEffects::finish(){STV_RESIDENT_TRY(impl_->finish())}
bool ResidentEffects::capture(std::vector<uint32_t>& p,bool display){STV_RESIDENT_TRY(impl_->capture(p,display))}
const std::string& ResidentEffects::error()const{return impl_->failure;}std::string ResidentEffects::adapter()const{return impl_->name;}uint64_t ResidentEffects::readback_bytes()const{return impl_->reads;}
}
#endif
