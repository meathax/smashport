#pragma once
#include "stv/host/enhance.hpp"
#include "stv/host/room_lighting.hpp"
#include <array>
#include <memory>
#include <string>
#include <span>
namespace stv::host {
class ResidentEffects {
public:
 ResidentEffects();~ResidentEffects();
 // Tests set this to check the native-page gore, fire and sparks: the look of a build without effects.fxpack.
 static inline bool native_effects_only=false;
 bool full_resolution_effects() const; // effects.fxpack has loaded and its layers are in use
 bool prepare();
 bool prepare_dxr();
 // Starts DXR setup on a worker; frames composed before it finishes use the
 // non-ray-traced lighting. prepare_dxr() waits for it.
 bool prepare_dxr_async();
 const std::string& dxr_error() const;
 const LightingFrame* dxr_frame() const; // last ray-traced rig, diagnostics only
 bool update(std::span<const uint32_t>,int,int,const EffectPacket&,const PcSettings&);
 bool update_arcade(std::span<const uint16_t> indices,int stride,int width,int height,
                    std::span<const uint32_t> pens,bool widescreen,bool title,
                    const EffectPacket&,const PcSettings&,bool pixelCoverage=false,
                    std::span<const uint16_t> withoutBlobs={});
 bool recompose(const EffectPacket&,const PcSettings&);
 // Uncapped smooth motion for the next update_arcade: per-pixel object tags
 // (1 + slot, 0 = background) and the page without world sprites, both laid
 // out like its indices, plus 4 floats of motion per tag (Machine::presentation_motion;
 // index 0 unused) and optional 4 floats of extended motion per tag
 // (Machine::presentation_motion_ext: {err_x, err_y, draw_order, depth}).
 // Empty spans turn the layer off.
 static constexpr size_t kMotionTagCapacity = 448;   // Machine::motion_tag_count (6 companion bodies: AI roster + players 3/4)
 void set_motion_layer(std::span<const uint16_t> tags,std::span<const uint16_t> background,
                       std::span<const float> motion,std::span<const float> motion_ext={});
 // The room without its moving figures (Machine::presentation_back) for the next update_arcade, laid out like its indices:
 // the drawing that the full-resolution floor is made from. Empty, or never given: the page's own pixels.
 void set_room_page(std::span<const uint16_t> bare);
 // GPU-native game-show canvas (547x256 or 410x256 colour-keyed B8G8R8A8, uploaded
 // only when `serial` changes) and sub-pixel aim crosshairs, composited directly
 // on the GPU without touching the 4K GDI overlay.
 struct CrosshairGpu {
  float cx{}, cy{};
  uint8_t style{};
  bool flash{};
  bool active{};
 };
 void set_show_layer(std::span<const uint32_t> pixels,int width,int height,uint64_t serial);
 void set_crosshairs(const CrosshairGpu (&crosshairs)[2]);
 // 1 - phase of the current video frame (0 = its newest picture is due);
 // negative shows the newest picture exactly (paused, menus).
 void set_motion_lag(float lag);
 // base_w/base_h: the unzoomed destination size (zoom punch); 0 uses w/h.
 // zoom: smooth sub-pixel shader zoom factor (0 = none), avoids integer viewport snapping.
 bool draw(void* window,int cw,int ch,int x,int y,int w,int h,const PcSettings&,bool overlay=false,bool one_shot=false,float camera_dx=0,float camera_dy=0,int base_w=0,int base_h=0,float zoom=0.f,bool pan_active=false);
 void flush(); // submit pending GPU draw work early before a precision VRR present deadline
 bool device_lost() const;
 bool recover(bool dxr);
 void* overlay_dc();
 // Main menu: draw the live procedural arena instead of the game image.
 // scale is the adaptive internal resolution fraction (of <=1080 lines).
 // static_poster: low-end mode, show the menu-poster image instead of the 3D booth.
 void set_menu_scene(bool on,float seconds,float scale,bool calm,bool static_poster=false);
 // Whole-frame brightness applied after the overlay (1 = unchanged, 0 = black).
 void set_fade(float level);
 // Opacity of the GDI overlay (menus, HUD text, toasts); 1 = as drawn.
 void set_overlay_alpha(float alpha);
 // GPU milliseconds the adaptive booth resolution aims for (follows the refresh rate).
 void set_menu_budget(float ms);
 // Frames the player's ROM drew (0x00RRGGBB): a 4x4 atlas of 547x256 tiles,
 // `slots` of them filled (title first). Shown on the booth monitors.
 // slots: ROM frames at the start of the atlas; leaders: top-ten cards in its last tiles.
 // Folder holding the player's optional menu-magazine.png/.jpg cover for the booth desk (never shipped).
 void set_menu_magazine_folder(const wchar_t* dir);
 bool set_menu_image(const uint32_t* pixels,int w,int h,int slots,int leaders=0,int phrases=0); // phrases: ROM-font catch-phrase cards after the leaders
 bool present();
 // Room-clear replay. The presenter keeps the last kReplaySlots composed game
 // frames (every enhancement, before picture filters), tagged by game frame.
 static constexpr unsigned kReplaySlots=240;
 struct ReplayView{bool on=false;uint64_t a=0,b=0;float mix=0,u0=0,v0=0,u1=1,v1=1;
  int x=0,y=0,w=0,h=0;float open=0,dim=0,slow=0,seconds=0;bool calm=false;bool clip=false;
  float flash=0,chroma=0,burst=0,pulse=0;};
 void replay_record(bool on,uint64_t tag); // keep the frame composed for `tag` on the next draw
 uint64_t replay_oldest() const;            // oldest kept tag (0 = none)
 uint64_t replay_newest() const;            // newest kept tag (0 = none)
 // Pin the best-moment clip: the presenter copies the ring slices tagged
 // [from,to] into a bounded clip texture so an older highlight can be replayed.
 bool replay_pin(uint64_t& from,uint64_t to,uint64_t first_kill);
 void replay_clip_clear();                  // drop the pinned clip (new room/option off)
 void replay_view(const ReplayView&);       // window drawn over the game on each draw
 void replay_clear();
 bool filter_ready(int mode) const;
 bool finish(); // diagnostic GPU-completion fence; never used by the player
 bool capture(std::vector<uint32_t>&,bool display=false); // diagnostic only, explicit pixel readback
 const std::string& error() const;
 std::string adapter() const;
 uint64_t readback_bytes() const;
 // Explicit GPU diagnostic. Also counts mobile particles, not just allocated slots.
 struct ParticleCensus {
  unsigned capacity{};
  std::array<unsigned,7> alive{}, moving{}; // sparks, blood, debris, smoke, dust, liquid, foil
  unsigned invalid{};
 };
 bool particle_census(ParticleCensus&);
 // Unlocked frame rate: request DXGI exclusive fullscreen (applied on the next draw).
 void set_exclusive_fullscreen(bool on);
 bool exclusive_fullscreen() const;
 std::string picture_filter_json() const; // diagnostic: selected picture mode, CRT shader state and what was shown
 std::string exclusive_json() const; // diagnostic: exclusive fullscreen requests/entries/last error
 uint64_t present_retries() const; // nonblocking Presents refused as still drawing (benchmark diagnostic)
 bool present_tearing() const;
 bool last_present_occluded() const; // last Present returned DXGI_STATUS_OCCLUDED
 // Hardware display flip timestamp from IDXGISwapChain::GetFrameStatistics (QPC ticks).
 bool frame_statistics(uint64_t& sync_refresh_count, uint64_t& sync_qpc_time) const;
 // Frame-latency waitable object: false while the display still owns every
 // queued frame, so the host waits instead of drawing or presenting.
 bool present_ready() const;
 void* present_wait_handle() const;   // null when the swap chain has no waitable object
 bool wait_present(unsigned timeout_ms); // blocking display wait (pacing); true when a frame can be shown
 bool wait_present_until(void* high_res_timer, double timeout_seconds); // sub-ms display wait bounded by timer & window input
 void set_present_pacing(bool on);    // interactive play; automation presents unthrottled
 std::string present_path_json() const; // tearing / flip / waitable pacing diagnostics
 std::string pass_timing_json() const; // STV_PASS_TIMING only: per-pass compose GPU ms [mean, max, last]
 std::string gpu_timing_json() const; // benchmark runs only: GPU ms of compose and display work      // last Present used DXGI_PRESENT_ALLOW_TEARING
private:struct Impl;std::unique_ptr<Impl> impl_;
};
}
