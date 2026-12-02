#pragma once
#include <windows.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <vector>
#include "stv/net/lobby.hpp"
#include "stv/host/button_prompts.hpp"
#include "stv/host/board_icons_win.hpp"

namespace stv::host {

// L8 RD7FONT and RD15FONT, in TEXT.ASM ASCII order. Decode from the player's
// imported graphics using the same padded sprite stride as the arcade DMA.
class ArcadeMenuFont {
    struct Glyph {
        int width = 0, height = 0;
        std::vector<unsigned char> mask;
    };
    std::array<std::array<Glyph,93>,2> banks_{};
public:
    template<class Machine, class ReadLong>
    bool bind(Machine& machine, ReadLong read_long) {
        const unsigned tables[] = {0xffe64630u, 0xffe651d0u};
        for (int bank=0; bank<2; ++bank) {
            for (unsigned i=0; i<93; ++i) {
                auto& glyph = banks_[bank][i];
                const auto descriptor = read_long(tables[bank] + 32*i);
                if (descriptor < 0xffe00000u || descriptor > 0xffffff80u) return false;
                glyph.width = machine.rw(descriptor);
                glyph.height = machine.rw(descriptor+16);
                if (glyph.width>32 || glyph.height>32) return false;
                const auto source = read_long(descriptor+64);
                if (source<0x02000000u) return false;
                const auto offset = (source-0x02000000u)>>3;
                const int stride = (glyph.width+3)&~3;
                if (offset+stride*glyph.height>machine.gfx.size()) return false;
                glyph.mask.resize(glyph.width*glyph.height);
                for (int y=0; y<glyph.height; ++y)
                    for (int x=0; x<glyph.width; ++x)
                        glyph.mask[y*glyph.width+x]=machine.gfx[offset+y*stride+x]!=0;
            }
        }
        return true;
    }
    void draw(HDC dc, RECT rect, std::string text, bool large, COLORREF ink, COLORREF paper,
              UINT align=DT_LEFT) const {
        if(text.empty() || rect.right<=rect.left || rect.bottom<=rect.top) return;
        const auto& bank=banks_[large];
        // {A}, {B:ESC}, {UD} ... become button / key glyphs for the active device (button_prompts.hpp).
        struct Piece { char c=0; prompts::Icon icon; };
        std::vector<Piece> pieces;
        const int icon_h=large?16:9;   // the text height: prompts never shrink a line
        for(std::size_t i=0;i<text.size();) {
            prompts::Token t; std::size_t end=0;
            if(text[i]=='{' && prompts::parse(text,i,t,end)) {
                Piece p; p.icon=prompts::icon(t,prompts::active(),icon_h);
                if(p.icon.w) pieces.push_back(std::move(p));
                i=end; continue;
            }
            char c=text[i++];
            if(c>='a' && c<='z') c=char(c-'a'+'A');
            if(c<32 || c>125) c='?';
            pieces.push_back({c,{}});
        }
        int width=0, text_h=large?16:9, height=0;
        for(const auto& p:pieces) {
            if(p.icon.w) { width+=p.icon.w+1; height=std::max(height,p.icon.h); continue; }
            width+=p.c==' '?5:bank[p.c-33].width+1;
            if(p.c!=' ') text_h=std::max(text_h,bank[p.c-33].height);
        }
        if(!width) return;
        height=std::max(height,text_h);
        const int base=(height-text_h)/2;   // text baseline band, centred on any taller glyph
        auto dib=[](COLORREF c){return (unsigned(GetRValue(c))<<16)|(unsigned(GetGValue(c))<<8)|GetBValue(c);};
        std::vector<unsigned> pixels(width*height,dib(paper));
        int cursor=0;
        for(const auto& p:pieces) {
            if(p.icon.w) {
                const int top=(height-p.icon.h)/2;
                for(int y=0;y<p.icon.h;++y) for(int x=0;x<p.icon.w;++x)
                    if(p.icon.at(x,y)!=prompts::kNone) pixels[(top+y)*width+cursor+x]=p.icon.at(x,y);
                cursor+=p.icon.w+1;
                continue;
            }
            const char c=p.c;
            if(c==' ') {cursor+=5;continue;}
            const auto& g=bank[c-33];
            // Glyphs sit on the baseline; the short hyphen is centred instead, so it does not read as '_'.
            // ...and the apostrophe and quote hang from the cap line, so PLAYER'S does not read PLAYER,S.
            const int top=base+(c=='-'?(text_h-g.height)/2:(c=='\''||c=='"')?0:text_h-g.height);
            for(int y=0;y<g.height;++y) for(int x=0;x<g.width;++x)
                if(g.mask[y*g.width+x]) pixels[(top+y)*width+cursor+x]=dib(ink);
            cursor+=g.width+1;
        }
        const double scale=std::min(double(rect.right-rect.left)/width,double(rect.bottom-rect.top)/height);
        const int w=std::max(1,int(width*scale)), h=std::max(1,int(height*scale));
        const int x=align==DT_CENTER?(rect.left+rect.right-w)/2:align==DT_RIGHT?rect.right-w:rect.left;
        BITMAPINFO bi{};
        bi.bmiHeader.biSize=sizeof(BITMAPINFOHEADER); bi.bmiHeader.biWidth=width; bi.bmiHeader.biHeight=-height;
        bi.bmiHeader.biPlanes=1;bi.bmiHeader.biBitCount=32;
        SetStretchBltMode(dc,COLORONCOLOR);
        StretchDIBits(dc,x,(rect.top+rect.bottom-h)/2,w,h,0,0,width,height,pixels.data(),&bi,DIB_RGB_COLORS,SRCCOPY);
    }
};

inline const char* game_mode_label(bool enhanced) {
    return enhanced ? "CUSTOM WIDESCREEN 16:9" : "ORIGINAL ARCADE 4:3";
}

struct ArcadeTitleLayout {
    RECT artwork_pane{};
    RECT artwork{};
    RECT controls{};
};

inline RECT aspect_fit_rect(RECT bounds, int source_width, int source_height) {
    const int width = std::max(0, int(bounds.right - bounds.left));
    const int height = std::max(0, int(bounds.bottom - bounds.top));
    if (source_width <= 0 || source_height <= 0 || width == 0 || height == 0) return {};
    const int fitted_width = std::min(width, int(std::int64_t(height) * source_width / source_height));
    const int fitted_height = std::min(height, int(std::int64_t(width) * source_height / source_width));
    return {bounds.left + (width - fitted_width) / 2,
            bounds.top + (height - fitted_height) / 2,
            bounds.left + (width + fitted_width) / 2,
            bounds.top + (height + fitted_height) / 2};
}

inline ArcadeTitleLayout arcade_title_layout(int client_width, int client_height) {
    ArcadeTitleLayout layout;
    const int margin = std::max(8, client_width / 40);
    const int gutter = std::max(12, client_width / 50);
    const int controls_left = client_width * 48 / 100;
    const int controls_width = std::max(1, client_width - margin - controls_left);
    const int pane_height = std::max(1, std::min(client_height * 78 / 100, controls_width * 9 / 8));
    const int pane_top = (client_height - pane_height) / 2;
    const int artwork_right = std::max(margin, controls_left - gutter);
    layout.controls = {controls_left, pane_top, controls_left + controls_width, pane_top + pane_height};
    layout.artwork_pane = {margin, pane_top, artwork_right, pane_top + pane_height};
    RECT artwork_bounds = layout.artwork_pane;
    const int padding = std::max(4, std::min(12, pane_height / 40));
    InflateRect(&artwork_bounds, -padding, -padding);
    layout.artwork = aspect_fit_rect(artwork_bounds, 410, 256);
    return layout;
}

// Main-menu entries: label, icon and the one-line pitch shown for the selected entry.
struct MainMenuEntry { const char* label; BoardIcon icon; const char* pitch; };
// Selection 0 is the game-mode card; rows 1..kMainMenuRows are the entries below.
// QUICK JOIN is greyed and skipped while no joinable public game is detected.
inline constexpr int kMainMenuRows = 9;
inline constexpr int kRowStart = 1, kRowCharacter = 2, kRowMultiplayer = 3, kQuickJoinRow = 4, kRowOptions = 5,
                     kRowLeaderboards = 6, kRowAchievements = 7, kRowCompendium = 8, kRowExit = 9;
inline constexpr MainMenuEntry kMainMenu[kMainMenuRows] = {
    {"START", BoardIcon::Play, "STEP INTO THE ARENA"},
    {"CHARACTER", BoardIcon::Head, "PICK YOUR CONTESTANT AND STYLE"},
    {"MULTIPLAYER", BoardIcon::People, "ONLINE ROOMS, LAN AND LOCAL CO-OP"},
    {"QUICK JOIN", BoardIcon::Antenna, "JOIN THE FASTEST OPEN GAME NOW"},
    {"OPTIONS", BoardIcon::Gear, "GAME, VIDEO, AUDIO AND CONTROLS"},
    {"GLOBAL LEADERBOARDS", BoardIcon::Trophy, "WORLD RANKINGS FOR BOTH MODES"},
    {"ACHIEVEMENTS", BoardIcon::Star, "YOUR HALL OF FAME"},
    {"COMPENDIUM", BoardIcon::Book, "EVERY PRIZE ON THE WALL"},
    {"EXIT", BoardIcon::Door, "LEAVE THE STUDIO"}};

// Shared body of both main-menu styles, drawn into the panel (x, y, w, h). paper is the panel
// face (dark board, or the translucent glass key over the live arena).
inline void main_menu_body(HDC dc, const ArcadeMenuFont& font, int x, int y, int w, int h, int selection, bool enhanced,
                           unsigned long long ms, COLORREF paper, const char* title, bool pitch_line,
                           bool quick_join = false) {
    auto fill = [&](int l, int t, int r, int b, COLORREF c) {
        RECT box{l, t, r, b}; SetDCBrushColor(dc, c); FillRect(dc, &box, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    };
    const COLORREF steel = RGB(84, 159, 158), red = RGB(127, 26, 28), hot = RGB(170, 36, 34), gold = RGB(255, 212, 78);
    const COLORREF white = RGB(221, 235, 233), ink = RGB(4, 8, 12), cyan = RGB(106, 204, 221);
    const COLORREF bulb_on = RGB(255, 250, 220), bulb_off = RGB(200, 110, 30);
    const int unit = std::max(1, h / 200);
    fill(x, y, x + w, y + h, paper);
    fill(x, y, x + w, y + unit, steel); fill(x, y + h - unit, x + w, y + h, steel);
    fill(x, y, x + unit, y + h, steel); fill(x + w - unit, y, x + w, y + h, steel);
    // Marquee header with chasing bulbs.
    const int pad = w / 16, head = h * 13 / 100;
    fill(x + unit, y + unit, x + w - unit, y + head, red);
    fill(x + unit, y + head, x + w - unit, y + head + unit, gold);
    const int bulb = std::max(2, head / 11), step = bulb * 3, chase = int(ms / 110);
    for (int i = 0, bx = x + 2 * unit + bulb; bx < x + w - 2 * unit - bulb; ++i, bx += step) {
        fill(bx, y + unit + bulb / 2, bx + bulb, y + unit + bulb / 2 + bulb, (i + chase) % 3 == 0 ? bulb_on : bulb_off);
        fill(bx, y + head - bulb - bulb / 2, bx + bulb, y + head - bulb / 2, (i + chase + 1) % 3 == 0 ? bulb_on : bulb_off);
    }
    font.draw(dc, {x + pad, y + head * 3 / 10, x + w - pad, y + head * 7 / 10}, title, true, gold, red, DT_CENTER);
    const bool blink = (ms / 450) & 1;
    // Game mode selector: a card with the monitor icon and the mode between arrows.
    const int top = y + head + h * 3 / 100, mode_h = h * 15 / 100;
    const bool mode_on = selection == 0;
    const COLORREF mpaper = mode_on ? (blink ? hot : red) : paper;
    if (mode_on) { fill(x + unit, top, x + w - unit, top + mode_h, mpaper); fill(x + unit, top, x + 4 * unit, top + mode_h, gold); }
    const int msz = std::max(9, (mode_h * 6 / 10) / 9 * 9);
    draw_board_icon(dc, BoardIcon::Monitor, x + pad, top + (mode_h - msz) / 2, msz, mode_on ? gold : steel, mode_on ? RGB(255, 240, 180) : cyan);
    const int ml = x + pad + msz + pad / 2;
    font.draw(dc, {ml, top + unit * 2, x + w - pad, top + mode_h * 2 / 5}, "GAME MODE", false, mode_on ? RGB(255, 190, 170) : steel, mpaper);
    font.draw(dc, {ml, top + mode_h / 2, x + w - pad, top + mode_h - unit * 2},
              std::string("< ") + game_mode_label(enhanced) + " >", true, gold, mpaper);
    // Actions: icon + label plates.
    const int foot = h * 8 / 100, pitch = pitch_line ? h * 6 / 100 : 0;
    const int first = top + mode_h + h * 2 / 100, avail = y + h - foot - pitch - unit * 2 - first;
    const int row = avail / kMainMenuRows;
    const int isz = std::max(9, (row * 6 / 10) / 9 * 9);
    const COLORREF dim = RGB(70, 84, 88);
    for (int i = 0; i < kMainMenuRows; ++i) {
        const int t = first + i * row;
        const bool live = i + 1 != kQuickJoinRow || quick_join;
        const bool on = selection == i + 1;
        const COLORREF plate = on ? (blink ? hot : red) : paper;
        if (on) {
            fill(x + unit, t, x + w - unit, t + row - unit, plate);
            fill(x + unit, t, x + 4 * unit, t + row - unit, gold);
        }
        draw_board_icon(dc, kMainMenu[i].icon, x + pad, t + (row - unit - isz) / 2, isz, on ? gold : live ? steel : dim,
                        on ? RGB(255, 240, 180) : live ? cyan : dim);
        font.draw(dc, {x + pad + isz + pad / 2, t + row / 5, x + w - pad, t + row * 4 / 5}, kMainMenu[i].label, true,
                  on ? gold : live ? white : dim, plate);
        if (on) {   // chevron at the right edge
            const int cx = x + w - pad, cy = t + (row - unit) / 2, a = std::max(3, row / 6);
            for (int k = 0; k < a; ++k) { fill(cx - a + k, cy - a + k, cx - a + k + unit, cy - a + k + unit, gold); fill(cx - a + k, cy + a - k, cx - a + k + unit, cy + a - k + unit, gold); }
        }
    }
    if (pitch_line)
        font.draw(dc, {x + pad, y + h - foot - pitch, x + w - pad, y + h - foot - unit}, selection == 0 ? "ORIGINAL ARCADE OR CUSTOM WIDESCREEN"
                  : selection == kQuickJoinRow && !quick_join ? "NO OPEN ONLINE GAMES RIGHT NOW"
                  : kMainMenu[std::clamp(selection - 1, 0, kMainMenuRows - 1)].pitch, false, cyan, paper, DT_CENTER);
    fill(x + unit, y + h - foot, x + w - unit, y + h - unit, ink);
    fill(x + unit, y + h - foot, x + w - unit, y + h - foot + unit, gold);
    font.draw(dc, {x + pad, y + h - foot + foot / 5, x + w - pad, y + h - foot / 5}, selection == 0 ? "{LR} CHANGE MODE   {UD} MOVE" : "{UD} MOVE   {A} SELECT",
              false, white, ink, DT_CENTER);
}

inline void arcade_title_controls(HDC dc,int cw,int ch,const ArcadeMenuFont& font,int selection,bool enhanced,unsigned long long ms=0,
                                  bool quick_join=false) {
    const auto layout=arcade_title_layout(cw,ch);
    const int x=layout.controls.left,w=layout.controls.right-layout.controls.left;
    const int h=layout.controls.bottom-layout.controls.top,y=layout.controls.top;
    const int unit=std::max(1,h/130);
    RECT shadow{x+3*unit,y+3*unit,x+w+3*unit,y+h+3*unit};
    SetDCBrushColor(dc,RGB(4,8,12));FillRect(dc,&shadow,static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    main_menu_body(dc,font,x,y,w,h,selection,enhanced,ms,RGB(9,21,30),"MAIN MENU",true,quick_join);
}

// GPU live-arena main menu. RGB(255,0,255) is a transparent overlay key and
// RGB(255,0,128) a translucent dark glass key (resident_display.hlsl overlayPS).
constexpr COLORREF kOverlayClear=RGB(255,0,255), kOverlayGlass=RGB(255,0,128);
inline RECT arcade_scene_panel(int cw,int ch) {
    // A compact card in the bottom-left corner: the booth behind it is the show.
    // Sized from the client height so the ROM lettering stays readable (about
    // 1.2x the native 16-pixel font at 1080 lines) while covering little of it.
    const int margin=std::max(10,ch/36);
    const int h=std::clamp(ch*32/100,std::min(190,ch-2*margin),std::max(1,ch-2*margin));
    const int w=std::clamp(h*95/100,std::min(200,cw-2*margin),std::max(1,cw-2*margin));
    return {margin,ch-margin-h,margin+w,ch-margin};
}
inline void arcade_scene_controls(HDC dc,int cw,int ch,const ArcadeMenuFont& font,int selection,bool enhanced,
                                  unsigned long long ms,bool quick_join=false) {
    const RECT panel=arcade_scene_panel(cw,ch);
    const int x=panel.left,y=panel.top,w=panel.right-panel.left,h=panel.bottom-panel.top;
    const int unit=std::max(1,h/240);
    auto fill=[&](int l,int t,int r,int b,COLORREF c) {
        RECT box{l,t,r,b};SetDCBrushColor(dc,c);FillRect(dc,&box,static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    };
    const COLORREF red=RGB(127,26,28), gold=RGB(255,212,78), glass=kOverlayGlass;
    main_menu_body(dc,font,x,y,w,h,selection,enhanced,ms,glass,"SMASH T.V.",false,quick_join);
    // broadcast bug: blinking ON AIR light, top right
    const int bh=std::max(14,ch/22),bw=bh*4,bx=cw-std::max(12,cw/28)-bw,by=ch*8/100;
    fill(bx,by,bx+bw,by+bh,red);
    if((ms/600)%2==0)fill(bx+bh/4,by+bh/3,bx+bh/4+bh/3,by+bh/3+bh/3,RGB(255,236,200));
    font.draw(dc,{bx+bh*3/4,by+bh/5,bx+bw-bh/5,by+bh*4/5},"ON AIR",true,gold,red,DT_CENTER);
    font.draw(dc,{bx-bw/2,by+bh+unit*3,bx+bw,by+bh+bh*3/5},"ARENA CAM 1",false,RGB(221,235,233),glass,DT_RIGHT);
}
// Online "now showing" board under the ON AIR bug: live shows, open seats and a
// call to join. Small and right-aligned so the booth stays the picture. Off
// (no online service in this build) draws nothing; offline is one quiet card.
inline void arcade_online_badge(HDC dc,int cw,int ch,const ArcadeMenuFont& font,const net::OnlineCensus& census,
                                unsigned long long ms) {
    using S=net::OnlineCensus::State;
    if(census.state==S::Off) return;
    auto fill=[&](int l,int t,int r,int b,COLORREF c) {
        RECT box{l,t,r,b};SetDCBrushColor(dc,c);FillRect(dc,&box,static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    };
    const COLORREF steel=RGB(84,159,158), red=RGB(127,26,28), gold=RGB(255,212,78), glass=kOverlayGlass;
    const COLORREF white=RGB(221,235,233), dim=RGB(60,92,92);
    const int bh=std::max(14,ch/22),bw=bh*4,right=cw-std::max(12,cw/28),by=ch*8/100;
    const int w=bh*5, x=right-w, y=by+bh*2, unit=std::max(1,bh/14);
    const bool live=census.state==S::Live, offline=census.state==S::Offline;
    const int head=bh*7/10, h=live?bh*27/10:bh*17/10;
    (void)bw;
    fill(x,y,x+w,y+h,glass);
    const COLORREF edge=offline?dim:steel, band=offline?dim:red;
    fill(x,y,x+w,y+unit,edge);fill(x,y+h-unit,x+w,y+h,edge);fill(x,y,x+unit,y+h,edge);fill(x+w-unit,y,x+w,y+h,edge);
    fill(x+unit,y+unit,x+w-unit,y+head,band);
    if(!offline) fill(x+unit,y+head,x+w-unit,y+head+unit,gold);
    const int pad=bh/4, dot=head/3;
    // the signal lamp: blinks while live, steady grey when the feed is down
    const bool lamp=offline?true:(ms/500)%2==0;
    if(lamp) fill(x+pad,y+(head-dot)/2,x+pad+dot,y+(head+dot)/2,offline?RGB(150,150,150):RGB(255,236,200));
    font.draw(dc,{x+pad+dot*2,y+head/5,x+w-pad,y+head*4/5},offline?"ONLINE  OFF AIR":"ONLINE NOW",false,
              offline?white:gold,band);
    const int body=y+head+unit*2;
    if(offline) {
        font.draw(dc,{x+pad,body+bh/8,x+w-pad,body+bh*9/20},"NO SIGNAL FROM THE NETWORK",false,white,glass);
        font.draw(dc,{x+pad,body+bh*11/20,x+w-pad,body+bh*17/20},"LAN SHOWS STILL WORK",false,steel,glass);
        return;
    }
    if(!live) {
        static const char* tune[]={"TUNING IN","TUNING IN.","TUNING IN..","TUNING IN..."};
        font.draw(dc,{x+pad,body+bh/5,x+w-pad,body+bh*3/4},tune[(ms/350)%4],true,white,glass);
        return;
    }
    auto count=[](int n){return n>99?std::string("99+"):std::to_string(std::max(0,n));};
    const int half=(w-2*pad)/2, num_h=bh*9/10;
    const bool seats=census.open>0, pulse=(ms/450)%2==0;
    font.draw(dc,{x+pad,body,x+pad+half,body+num_h},count(census.games),true,white,glass,DT_CENTER);
    font.draw(dc,{x+pad+half,body,x+w-pad,body+num_h},count(census.open),true,seats&&pulse?gold:white,glass,DT_CENTER);
    font.draw(dc,{x+pad,body+num_h,x+pad+half,body+num_h+bh*2/5},census.games==1?"LIVE SHOW":"LIVE SHOWS",false,steel,glass,DT_CENTER);
    font.draw(dc,{x+pad+half,body+num_h,x+w-pad,body+num_h+bh*2/5},census.open==1?"OPEN SEAT":"OPEN SEATS",false,steel,glass,DT_CENTER);
    const int msg=y+h-bh*13/20;
    const char* call=seats?"JOIN THE FUN!  MULTIPLAYER":census.games?"ALL SEATS TAKEN - HOST A SHOW!":"BE THE FIRST - HOST A SHOW!";
    if(seats) fill(x+unit,msg-unit,x+w-unit,y+h-unit,red);
    font.draw(dc,{x+pad,msg+bh/10,x+w-pad,y+h-bh/6},call,false,seats?(pulse?gold:white):white,seats?red:glass,DT_CENTER);
}
}
