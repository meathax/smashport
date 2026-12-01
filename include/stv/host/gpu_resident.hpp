#pragma once
#include "stv/host/enhance.hpp"
#include "stv/host/room_lighting.hpp"
#include <memory>
#include <string>
#include <span>
namespace stv::host {
class ResidentEffects {
public:
 ResidentEffects();~ResidentEffects();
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
 // index 0 unused).
 // Empty spans turn the layer off.
 void set_motion_layer(std::span<const uint16_t> tags,std::span<const uint16_t> background,
                       std::span<const float> motion);
 // 1 - phase of the current video frame (0 = its newest picture is due);
 // negative shows the newest picture exactly (paused, menus).
 void set_motion_lag(float lag);
 // base_w/base_h: the unzoomed destination size (zoom punch); 0 uses w/h.
 bool draw(void* window,int cw,int ch,int x,int y,int w,int h,const PcSettings&,bool overlay=false,bool one_shot=false,float camera_dx=0,float camera_dy=0,int base_w=0,int base_h=0);
 bool device_lost() const;
 bool recover(bool dxr);
 void* overlay_dc();
 // Main menu: draw the live procedural arena instead of the game image.
 // scale is the adaptive internal resolution fraction (of <=1080 lines).
 void set_menu_scene(bool on,float seconds,float scale,bool calm);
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
  float flash=0,chroma=0;};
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
 // Unlocked frame rate: request DXGI exclusive fullscreen (applied on the next draw).
 void set_exclusive_fullscreen(bool on);
 bool exclusive_fullscreen() const;
 std::string exclusive_json() const; // diagnostic: exclusive fullscreen requests/entries/last error
 uint64_t present_retries() const; // nonblocking Presents refused as still drawing (benchmark diagnostic)
 bool present_tearing() const;
 // Frame-latency waitable object: false while the display still owns every
 // queued frame, so the host waits instead of drawing or presenting.
 bool present_ready() const;
 void* present_wait_handle() const;   // null when the swap chain has no waitable object
 bool wait_present(unsigned timeout_ms); // blocking display wait (pacing); true when a frame can be shown
 void set_present_pacing(bool on);    // interactive play; automation presents unthrottled
 std::string present_path_json() const; // tearing / flip / waitable pacing diagnostics
 std::string pass_timing_json() const; // STV_PASS_TIMING only: per-pass compose GPU ms [mean, max, last]
 std::string gpu_timing_json() const; // benchmark runs only: GPU ms of compose and display work      // last Present used DXGI_PRESENT_ALLOW_TEARING
private:struct Impl;std::unique_ptr<Impl> impl_;
};
}
