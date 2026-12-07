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
    // Native pixel width of plain text (no prompt tokens) in the 9- or 16-high bank.
    int text_width(const char* text, bool large) const {
        int width=0;
        for(const char* p=text; p && *p; ++p) {
            char c=*p;
            if(c>='a' && c<='z') c=char(c-'a'+'A');
            if(c<32 || c>125) c='?';
            width+=c==' '?5:banks_[large][c-33].width+1;
        }
        return width;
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
inline constexpr int kMainMenuRows = 12;
inline constexpr int kRowStart = 1, kRowInsane = 2, kRowCharacter = 3, kRowCompanions = 4, kRowMultiplayer = 5,
                     kQuickJoinRow = 6, kRowOptions = 7, kRowLeaderboards = 8, kRowAchievements = 9,
                     kRowCompendium = 10, kRowEncyclopedia = 11, kRowExit = 12;
inline constexpr MainMenuEntry kMainMenu[kMainMenuRows] = {
    {"START", BoardIcon::Play, "STEP INTO THE ARENA"},
    {"INSANE MODE", BoardIcon::Toxic, "DANGER! 500% HORDES + 4 RANDOM COMPANIONS"},
    {"CHARACTER", BoardIcon::Head, "PICK YOUR CONTESTANT AND STYLE"},
    {"COMPANIONS", BoardIcon::Companions, "UP TO 2 AI BODYGUARDS (LOCAL WIDESCREEN)"},
    {"MULTIPLAYER", BoardIcon::People, "ONLINE ROOMS, LAN AND LOCAL CO-OP"},
    {"QUICK JOIN", BoardIcon::Antenna, "JOIN THE FASTEST OPEN GAME NOW"},
    {"OPTIONS", BoardIcon::Gear, "GAME, VIDEO, AUDIO AND CONTROLS"},
    {"LEADERBOARDS", BoardIcon::Trophy, "WORLD RANKINGS FOR BOTH MODES"},
    {"ACHIEVEMENTS", BoardIcon::Star, "YOUR HALL OF FAME"},
    {"COMPENDIUM", BoardIcon::Book, "EVERY PRIZE ON THE WALL"},
    {"ENCYCLOPEDIA", BoardIcon::Encyclopedia, "EVERY ENEMY AND BOSS ON FILE"},
    {"EXIT", BoardIcon::Door, "LEAVE THE STUDIO"}};

// Shared body of both main-menu styles, drawn into the panel (x, y, w, h). paper is the panel
// face (dark board, or the translucent glass key over the live arena).
inline void main_menu_body(HDC dc, const ArcadeMenuFont& font, int x, int y, int w, int h, int selection, bool enhanced,
                           unsigned long long ms, COLORREF paper, const char* title, bool pitch_line,
                           bool quick_join = false, int active_companions = 0) {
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
    // An empty title drops the marquee (the scene menu sits under the poster's own logo).
    const bool marquee = title && *title;
    const int pad = w / 16, head = marquee ? h * 13 / 100 : 0;
    if (marquee) {
        fill(x + unit, y + unit, x + w - unit, y + head, red);
        fill(x + unit, y + head, x + w - unit, y + head + unit, gold);
        const int bulb = std::max(2, head / 11), step = bulb * 3, chase = int(ms / 110);
        for (int i = 0, bx = x + 2 * unit + bulb; bx < x + w - 2 * unit - bulb; ++i, bx += step) {
            fill(bx, y + unit + bulb / 2, bx + bulb, y + unit + bulb / 2 + bulb, (i + chase) % 3 == 0 ? bulb_on : bulb_off);
            fill(bx, y + head - bulb - bulb / 2, bx + bulb, y + head - bulb / 2, (i + chase + 1) % 3 == 0 ? bulb_on : bulb_off);
        }
        font.draw(dc, {x + pad, y + head * 3 / 10, x + w - pad, y + head * 7 / 10}, title, true, gold, red, DT_CENTER);
    }
    const bool blink = (ms / 450) & 1;
    // Game mode selector: a small caption over a framed well that holds the
    // mode on two lines (kind over format) between a pair of chevrons.
    const int top = y + head + h * 3 / 100, cap_h = std::max(9, h * 3 / 100);
    const bool mode_on = selection == 0;
    const int csz = std::max(9, (cap_h * 12 / 10) / 9 * 9);
    draw_board_icon(dc, BoardIcon::Monitor, x + pad, top + (cap_h - csz) / 2, csz, mode_on ? gold : steel, mode_on ? RGB(255, 240, 180) : cyan);
    font.draw(dc, {x + pad + csz + pad / 2, top, x + w - pad, top + cap_h}, "GAME MODE", false, mode_on ? gold : cyan, paper);
    const int box_t = top + cap_h + h * 15 / 1000, box_h = h * 10 / 100, box_b = box_t + box_h;
    const int box_l = x + pad, box_r = x + w - pad;
    const COLORREF well = mode_on ? (blink ? hot : red) : RGB(9, 21, 30);
    fill(box_l, box_t, box_r, box_b, mode_on ? gold : steel);
    fill(box_l + unit, box_t + unit, box_r - unit, box_b - unit, well);
    {
        const int a = std::max(3, box_h / 6), cy = box_t + box_h / 2, dot = std::max(unit, 2);
        const COLORREF arrow = mode_on ? gold : steel;
        const int lx = box_l + unit + pad / 2, rx = box_r - unit - pad / 2;
        for (int k = 0; k < a; ++k) {
            fill(lx + a - k, cy - a + k, lx + a - k + dot, cy - a + k + dot, arrow); fill(lx + a - k, cy + a - k, lx + a - k + dot, cy + a - k + dot, arrow);
            fill(rx - a + k - dot, cy - a + k, rx - a + k, cy - a + k + dot, arrow); fill(rx - a + k - dot, cy + a - k, rx - a + k, cy + a - k + dot, arrow);
        }
        const std::string label = game_mode_label(enhanced);
        const auto cut = label.find(' ');
        const int tl = lx + a + dot + pad / 2, tr = rx - a - dot - pad / 2;
        font.draw(dc, {tl, box_t + box_h * 14 / 100, tr, box_t + box_h * 36 / 100}, label.substr(0, cut), false,
                  mode_on ? RGB(255, 190, 170) : cyan, well, DT_CENTER);
        font.draw(dc, {tl, box_t + box_h * 46 / 100, tr, box_t + box_h * 86 / 100},
                  cut == std::string::npos ? label : label.substr(cut + 1), true, gold, well, DT_CENTER);
    }
    const int rule = box_b + h * 2 / 100;
    fill(x + pad, rule, x + w - pad, rule + std::max(1, unit / 2), RGB(40, 74, 78));
    // Actions: icon + label plates.
    const int foot = h * 8 / 100, pitch = pitch_line ? h * 6 / 100 : 0;
    const int first = rule + h * 15 / 1000, avail = y + h - foot - pitch - unit * 2 - first;
    const int row = avail / kMainMenuRows;
    const int isz = std::max(9, (row * 6 / 10) / 9 * 9);
    const COLORREF dim = RGB(70, 84, 88);
    // Every label is drawn at one size: the longest one sets the scale, so no
    // row looks squeezed next to its neighbours.
    const int label_l = x + pad + isz + pad / 2, chev = std::max(3, row / 6);
    int label_max = 1;
    for (const auto& e : kMainMenu) label_max = std::max(label_max, font.text_width(e.label, true));
    const int lab_h = std::max(1, std::min(row * 52 / 100, (x + w - pad - 2 * chev - pad / 3 - label_l) * 16 / label_max));
    for (int i = 0; i < kMainMenuRows; ++i) {
        const int t = first + i * row;
        const bool live = i + 1 != kQuickJoinRow || quick_join;
        const bool on = selection == i + 1;
        const bool insane = i + 1 == kRowInsane;
        const COLORREF plate = on ? (blink ? hot : red) : paper;
        // A joinable online game turns QUICK JOIN into a live studio feed: a
        // glowing plate, flashing edge and an ON AIR pill so nobody misses it.
        const bool feed = i + 1 == kQuickJoinRow && quick_join;
        const bool lit = ((ms / 400) & 1) == 0;
        const COLORREF insane_plate = on
            ? (blink ? RGB(224, 20, 22) : RGB(178, 14, 18))
            : (lit ? RGB(142, 14, 18) : RGB(118, 12, 16));
        const COLORREF row_plate = insane ? insane_plate : (!on && feed ? RGB(70, 12, 14) : plate);
        if (insane) {
            // Whole selection box is RED — unmistakable danger highlight even when unselected.
            fill(x + unit, t, x + w - unit, t + row - unit, row_plate);
            const COLORREF rim = on ? (blink ? RGB(255, 232, 64) : RGB(255, 86, 60)) : RGB(228, 34, 34);
            fill(x + unit, t, x + w - unit, t + unit, rim);
            fill(x + unit, t + row - 2 * unit, x + w - unit, t + row - unit, rim);
            fill(x + unit, t, x + 4 * unit, t + row - unit, on ? RGB(255, 232, 64) : (lit ? RGB(255, 64, 48) : RGB(210, 24, 24)));
        } else if (on || feed) {
            fill(x + unit, t, x + w - unit, t + row - unit, row_plate);
            fill(x + unit, t, x + 4 * unit, t + row - unit, feed && !on && !lit ? RGB(228, 32, 30) : gold);
        }
        int label_right = x + w - pad;
        if (insane) {
            const int a = std::max(3, row / 6), ph = row * 56 / 100, pw = ph * 3;
            const int pr = x + w - pad - (on ? 2 * a + pad / 2 : 0), pl = pr - pw, pt = t + (row - unit - ph) / 2;
            const COLORREF pill = on && blink ? RGB(255, 220, 40) : RGB(78, 6, 10);
            const COLORREF brim = on || lit ? RGB(255, 228, 56) : RGB(230, 52, 44);
            fill(pl - unit, pt - unit, pr + unit, pt + ph + unit, brim);
            fill(pl, pt, pr, pt + ph, pill);
            font.draw(dc, {pl + ph / 5, pt + ph / 5, pr - ph / 5, pt + ph * 4 / 5}, "DANGER", false,
                      on && blink ? RGB(24, 4, 6) : RGB(255, 228, 72), pill, DT_CENTER);
            label_right = pl - pad / 2;
        } else if (feed) {
            const int a = std::max(3, row / 6), ph = row * 58 / 100, pw = ph * 3;
            const int pr = x + w - pad - (on ? 2 * a + pad / 2 : 0), pl = pr - pw, pt = t + (row - unit - ph) / 2;
            const COLORREF pill = lit ? RGB(228, 32, 30) : RGB(84, 14, 16);
            fill(pl - unit, pt - unit, pr + unit, pt + ph + unit, lit ? gold : RGB(120, 60, 30));
            fill(pl, pt, pr, pt + ph, pill);
            const int dot = std::max(2, ph / 4);
            fill(pl + ph / 4, pt + (ph - dot) / 2, pl + ph / 4 + dot, pt + (ph + dot) / 2, lit ? RGB(255, 246, 220) : RGB(130, 40, 40));
            font.draw(dc, {pl + ph / 4 + dot + ph / 5, pt + ph / 5, pr - ph / 5, pt + ph * 4 / 5}, "ON AIR", true,
                      lit ? RGB(255, 244, 220) : RGB(160, 70, 66), pill, DT_CENTER);
            label_right = pl - pad / 2;
        } else if (i + 1 == kRowCompanions && active_companions > 0) {
            const int a = std::max(3, row / 6), ph = row * 58 / 100, pw = ph * 3;
            const int pr = x + w - pad - (on ? 2 * a + pad / 2 : 0), pl = pr - pw, pt = t + (row - unit - ph) / 2;
            const COLORREF pill = enhanced ? RGB(22, 92, 54) : RGB(68, 56, 32);
            const COLORREF rim = enhanced ? RGB(92, 238, 136) : RGB(180, 150, 80);
            fill(pl - unit, pt - unit, pr + unit, pt + ph + unit, rim);
            fill(pl, pt, pr, pt + ph, pill);
            const std::string tag = enhanced ? (std::to_string(active_companions) + "/2 ON") : "16:9";
            font.draw(dc, {pl + ph / 5, pt + ph / 5, pr - ph / 5, pt + ph * 4 / 5}, tag, false,
                      enhanced ? RGB(230, 255, 236) : RGB(220, 200, 140), pill, DT_CENTER);
            label_right = pl - pad / 2;
        }
        const COLORREF icon_ink = insane ? RGB(176, 255, 44) : (on || feed ? gold : live ? steel : dim);
        const COLORREF icon_hi  = insane ? RGB(255, 248, 96) : (on || feed ? RGB(255, 240, 180) : live ? cyan : dim);
        const COLORREF text_ink = insane ? (on ? RGB(255, 246, 120) : RGB(255, 232, 224))
                                         : (on || feed ? gold : live ? white : dim);
        draw_board_icon(dc, kMainMenu[i].icon, x + pad, t + (row - unit - isz) / 2, isz, icon_ink, icon_hi);
        const int lt = t + (row - unit - lab_h) / 2;
        font.draw(dc, {label_l, lt, label_right, lt + lab_h}, kMainMenu[i].label, true, text_ink, row_plate);
        if (on) {   // chevron at the right edge
            const int cx = x + w - pad, cy = t + (row - unit) / 2, a = chev;
            for (int k = 0; k < a; ++k) { fill(cx - a + k, cy - a + k, cx - a + k + unit, cy - a + k + unit, gold); fill(cx - a + k, cy + a - k, cx - a + k + unit, cy + a - k + unit, gold); }
        }
    }
    if (pitch_line)
        font.draw(dc, {x + pad, y + h - foot - pitch, x + w - pad, y + h - foot - unit}, selection == 0 ? "ORIGINAL ARCADE OR CUSTOM WIDESCREEN"
                  : selection == kQuickJoinRow && !quick_join ? "NO OPEN ONLINE GAMES RIGHT NOW"
                  : kMainMenu[std::clamp(selection - 1, 0, kMainMenuRows - 1)].pitch, false, cyan, paper, DT_CENTER);
    fill(x + unit, y + h - foot, x + w - unit, y + h - unit, ink);
    fill(x + unit, y + h - foot, x + w - unit, y + h - foot + unit, gold);
    font.draw(dc, {x + pad, y + h - foot + foot * 3 / 10, x + w - pad, y + h - foot * 3 / 10}, selection == 0 ? "{LR} CHANGE MODE   {UD} MOVE" : "{UD} MOVE   {A} SELECT",
              false, white, ink, DT_CENTER);
}

inline void arcade_title_controls(HDC dc,int cw,int ch,const ArcadeMenuFont& font,int selection,bool enhanced,unsigned long long ms=0,
                                  bool quick_join=false,int active_companions=0) {
    const auto layout=arcade_title_layout(cw,ch);
    const int x=layout.controls.left,w=layout.controls.right-layout.controls.left;
    const int h=layout.controls.bottom-layout.controls.top,y=layout.controls.top;
    const int unit=std::max(1,h/130);
    RECT shadow{x+3*unit,y+3*unit,x+w+3*unit,y+h+3*unit};
    SetDCBrushColor(dc,RGB(4,8,12));FillRect(dc,&shadow,static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    main_menu_body(dc,font,x,y,w,h,selection,enhanced,ms,RGB(9,21,30),"MAIN MENU",true,quick_join,active_companions);
}

// GPU live-arena main menu. RGB(255,0,255) is a transparent overlay key and
// RGB(255,0,128) a translucent dark glass key (resident_display.hlsl overlayPS).
constexpr COLORREF kOverlayClear=RGB(255,0,255), kOverlayGlass=RGB(255,0,128);
inline RECT arcade_scene_panel(int cw,int ch) {
    // A column down the left side over the 16:9 poster's empty blue wall
    // (left ~27%): the arena, logo and host stay clear. Top to bottom it is
    // the ON AIR strip, the menu card, then the online box (arcade_online_badge)
    // in the space reserved under it. The top 7% stays free for the update
    // banner. Width is 46% of the client height, at most 26% of its width.
    const int margin=std::max(10,ch/36);
    const int w=std::clamp(std::min(ch*46/100,cw*26/100),std::min(200,cw-2*margin),std::max(1,cw-2*margin));
    const int top=ch*7/100, below=std::max(14,ch/22)*3+std::max(8,ch/60);
    const int h=std::max(std::min(240,ch-top-margin),ch-margin-below-top);
    return {margin,top,margin+w,top+h};
}
inline void arcade_scene_controls(HDC dc,int cw,int ch,const ArcadeMenuFont& font,int selection,bool enhanced,
                                  unsigned long long ms,bool quick_join=false,int active_companions=0) {
    const RECT panel=arcade_scene_panel(cw,ch);
    const int x=panel.left,y=panel.top,w=panel.right-panel.left,h=panel.bottom-panel.top;
    auto fill=[&](int l,int t,int r,int b,COLORREF c) {
        RECT box{l,t,r,b};SetDCBrushColor(dc,c);FillRect(dc,&box,static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    };
    const COLORREF steel=RGB(84,159,158), red=RGB(127,26,28), gold=RGB(255,212,78), glass=kOverlayGlass;
    // Broadcast strip capping the card: blinking ON AIR lamp left, camera tag right.
    const int strip=std::clamp(ch/24,14,std::max(14,h/6)), unit=std::max(1,(h-strip)/200), pad=w/16;
    fill(x,y,x+w,y+strip,steel);
    fill(x+unit,y+unit,x+w-unit,y+strip,red);
    const int dot=strip/3;
    if((ms/600)%2==0)fill(x+pad,y+(strip-dot)/2,x+pad+dot,y+(strip+dot)/2,RGB(255,236,200));
    font.draw(dc,{x+pad+dot*2,y+strip/4,x+w/2,y+strip*3/4},"ON AIR",true,gold,red,DT_LEFT);
    font.draw(dc,{x+w/2,y+strip*32/100,x+w-pad,y+strip*68/100},"ARENA CAM 1",false,RGB(255,236,200),red,DT_RIGHT);
    main_menu_body(dc,font,x,y+strip,w,h-strip,selection,enhanced,ms,glass,"",false,quick_join,active_companions);
    fill(x+unit,y+strip,x+w-unit,y+strip+unit,gold);
}
// Online "now showing" box, directly under the menu card at the same width
// (arcade_scene_panel reserves the space): games online, how many can be joined, and a loud call to QUICK JOIN
// whenever one can. A newly joinable game fires a short strobe (calm mode keeps
// it to the slow pulse). Off (no online service in this build) draws nothing.
// census.open counts joinable games (a lobby with a free seat for this build).
inline void arcade_online_badge(HDC dc,int cw,int ch,const ArcadeMenuFont& font,const net::OnlineCensus& census,
                                unsigned long long ms,bool calm=false) {
    using S=net::OnlineCensus::State;
    if(census.state==S::Off) return;
    auto fill=[&](int l,int t,int r,int b,COLORREF c) {
        RECT box{l,t,r,b};SetDCBrushColor(dc,c);FillRect(dc,&box,static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    };
    const COLORREF steel=RGB(84,159,158), red=RGB(127,26,28), hotred=RGB(228,32,30), gold=RGB(255,212,78), glass=kOverlayGlass;
    const COLORREF white=RGB(221,235,233), dim=RGB(60,92,92), cream=RGB(255,246,220);
    const bool live=census.state==S::Live, offline=census.state==S::Offline;
    const bool ready=live&&census.open>0;
    // Arrival strobe: a joinable game just appeared.
    static int last_open=0; static unsigned long long burst_until=0;
    if(live){ if(census.open>last_open) burst_until=ms+1800; last_open=census.open; }
    const bool burst=ready&&ms<burst_until&&!calm, strobe=burst&&((ms/90)&1);
    const bool pulse=(ms/450)%2==0;

    const RECT panel=arcade_scene_panel(cw,ch);
    const int bh=std::max(14,ch/22), gap=std::max(8,ch/60), unit=std::max(1,bh/14);
    const int w=int(panel.right-panel.left);
    const int h=live?bh*3:bh*3/2;
    const int x=int(panel.left), y=int(panel.bottom)+gap;
    const int head=bh*6/10, pad=bh/3;

    // frame: steel normally, gold when a game is ready, white strobe on arrival
    const COLORREF edge=offline?dim:strobe?cream:ready?(pulse?gold:hotred):steel;
    const int t2=ready?unit*2:unit;
    fill(x,y,x+w,y+h,glass);
    fill(x,y,x+w,y+t2,edge);fill(x,y+h-t2,x+w,y+h,edge);fill(x,y,x+t2,y+h,edge);fill(x+w-t2,y,x+w,y+h,edge);
    // header band with the signal lamp
    const COLORREF band=offline?dim:strobe?hotred:red;
    fill(x+t2,y+t2,x+w-t2,y+head,band);
    if(!offline) fill(x+t2,y+head,x+w-t2,y+head+unit,gold);
    const int dot=head/3;
    const bool lamp=offline||((ms/(ready?250:500))%2==0);
    if(lamp) fill(x+pad,y+(head-dot)/2,x+pad+dot,y+(head+dot)/2,offline?RGB(150,150,150):cream);
    const char* title=offline?"ONLINE  OFF AIR":burst?"NEW GAME ON AIR!":ready?"ONLINE NOW  -  GAME READY":"ONLINE NOW";
    font.draw(dc,{x+pad+dot*2,y+head/5,x+w-pad,y+head*4/5},title,false,offline?white:gold,band,DT_CENTER);
    const int body=y+head+unit*2;
    if(offline) {
        font.draw(dc,{x+pad,body+bh/8,x+w-pad,y+h-bh/8},"NO SIGNAL  -  LAN SHOWS STILL WORK",false,white,glass,DT_CENTER);
        return;
    }
    if(!live) {
        static const char* tune[]={"TUNING IN","TUNING IN.","TUNING IN..","TUNING IN..."};
        font.draw(dc,{x+pad,body+bh/8,x+w-pad,y+h-bh/8},tune[(ms/350)%4],false,white,glass,DT_CENTER);
        return;
    }
    // two stat cells: GAMES ONLINE | JOINABLE
    auto count=[](int n){return n>99?std::string("99+"):std::to_string(std::max(0,n));};
    const int num_h=ready?bh*8/10:bh*11/10, lab_h=ready?bh*3/10:bh*45/100, mid=x+w/2, cell=w/2-pad*2;
    fill(mid,body+unit*2,mid+unit,body+num_h+lab_h,ready?gold:dim);
    font.draw(dc,{x+pad,body+unit*2,x+pad+cell,body+num_h},count(census.games),true,census.games?white:dim,glass,DT_CENTER);
    font.draw(dc,{mid+pad,body+unit*2,mid+pad+cell,body+num_h},count(census.open),true,ready?(pulse||strobe?gold:cream):dim,glass,DT_CENTER);
    font.draw(dc,{x+pad,body+num_h+unit,x+pad+cell,body+num_h+lab_h},census.games==1?"GAME ONLINE":"GAMES ONLINE",false,steel,glass,DT_CENTER);
    font.draw(dc,{mid+pad,body+num_h+unit,mid+pad+cell,body+num_h+lab_h},"JOINABLE",false,ready?gold:steel,glass,DT_CENTER);
    const int msg=body+num_h+lab_h+unit*3;
    if(!ready) {
        font.draw(dc,{x+pad,msg,x+w-pad,y+h-unit*3},census.games?"ALL FULL - HOST YOUR OWN SHOW!":"BE THE FIRST - HOST A SHOW!",
                  false,steel,glass,DT_CENTER);
        return;
    }
    // call bar: flashing QUICK JOIN with marching chevrons
    const COLORREF bar=strobe?cream:pulse?hotred:red, ink=strobe?red:pulse?cream:gold;
    fill(x+t2,msg,x+w-t2,y+h-t2,bar);
    // marching chevrons drawn as shapes either side so the text never resizes
    const int bar_h=y+h-t2-msg, a=std::max(3,bar_h/5), cy=msg+bar_h/2, lane=a*5;
    const int phase=int((ms/140)%3);
    for(int side=0;side<2;++side) for(int n=0;n<3;++n) {
        const bool on=n<=phase; if(!on) continue;
        const int tip=side==0?x+pad+a+n*(a+a/2)+a:x+w-pad-a-n*(a+a/2)-a;   // left set points right, right set points left
        for(int k=0;k<a;++k) {
            const int px=side==0?tip-a+k:tip+a-k;
            fill(px,cy-a+k,px+unit*2,cy-a+k+unit*2,ink); fill(px,cy+a-k-unit*2,px+unit*2,cy+a-k,ink);
        }
    }
    font.draw(dc,{x+pad+lane,msg+bar_h/6,x+w-pad-lane,y+h-t2-bar_h/6},"QUICK JOIN - JUMP IN NOW!",true,ink,bar,DT_CENTER);
}

// High-intensity hazard warning screen shown when selecting INSANE MODE.
inline void arcade_insane_warning(HDC dc, int cw, int ch, const ArcadeMenuFont& font,
                                  bool proceed_selected, unsigned long long ms) {
    auto fill = [&](int l, int t, int r, int b, COLORREF c) {
        if (r <= l || b <= t) return;
        RECT box{l, t, r, b}; SetDCBrushColor(dc, c); FillRect(dc, &box, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    };
    auto mix_cr = [](COLORREF a, COLORREF b, int t256) -> COLORREF {
        const int r = int(GetRValue(a)) + (int(GetRValue(b)) - int(GetRValue(a))) * t256 / 256;
        const int g = int(GetGValue(a)) + (int(GetGValue(b)) - int(GetGValue(a))) * t256 / 256;
        const int bl = int(GetBValue(a)) + (int(GetBValue(b)) - int(GetBValue(a))) * t256 / 256;
        return RGB(r, g, bl);
    };
    const bool flash = ((ms / 240) & 1) == 0;
    const COLORREF bg_top = RGB(28, 5, 10), bg_bot = RGB(12, 2, 6);
    const COLORREF dark_red = RGB(126, 12, 18), hot_red = RGB(222, 22, 28);
    const COLORREF bright_red = RGB(255, 48, 40), gold = RGB(255, 222, 56), toxic = RGB(176, 255, 52);
    const COLORREF cream = RGB(255, 244, 222), white = RGB(240, 246, 246), ink = RGB(8, 2, 5);
    const COLORREF espresso = RGB(44, 14, 10), card_bg = RGB(14, 6, 12);
    const COLORREF safe_bg = RGB(18, 86, 48), safe_rim = RGB(96, 244, 144);

    const int w = std::clamp(cw * 78 / 100, std::min(480, cw - 16), std::max(1, cw - 16));
    const int h = std::clamp(ch * 78 / 100, std::min(350, ch - 16), std::max(1, ch - 16));
    const int x = (cw - w) / 2, y = (ch - h) / 2;
    const int unit = std::max(2, h / 140), pad = w / 22;

    // Heavy drop shadow + layered outer flashing danger frame + vertical gradient backdrop
    fill(x + 5 * unit, y + 5 * unit, x + w + 5 * unit, y + h + 5 * unit, RGB(4, 2, 3));
    fill(x, y, x + w, y + h, flash ? bright_red : gold);
    fill(x + unit, y + unit, x + w - unit, y + h - unit, espresso);
    const int il = x + 2 * unit, it = y + 2 * unit, ir = x + w - 2 * unit, ib = y + h - 2 * unit;
    for (int band = 0; band < 10; ++band) {
        const int bt = it + (ib - it) * band / 10, bb = it + (ib - it) * (band + 1) / 10;
        fill(il, bt, ir, bb, mix_cr(bg_top, bg_bot, band * 256 / 9));
    }

    // Animated scrolling hazard stripe bands (top & bottom inside the border)
    const int stripe_h = std::max(6, h * 3 / 100), stripe_w = std::max(14, w / 20);
    const int sy_top = it, sy_bot = ib - stripe_h;
    fill(il, sy_top, ir, sy_top + stripe_h, ink);
    fill(il, sy_bot, ir, sy_bot + stripe_h, ink);
    const int shift = int((ms / 70) % unsigned(stripe_w));
    for (int sx = il - stripe_w; sx < ir; sx += stripe_w) {
        const int l = std::max(il, sx + shift);
        const int r = std::min(ir, sx + shift + stripe_w / 2);
        if (r > l) {
            fill(l, sy_top, r, sy_top + stripe_h, gold);
            fill(l, sy_bot, r, sy_bot + stripe_h, gold);
        }
    }

    // Loud beveled red warning header with twin toxic waste icons
    const int head_t = sy_top + stripe_h + unit, head_h = h * 15 / 100, head_b = head_t + head_h;
    const COLORREF head_bg = flash ? hot_red : dark_red;
    fill(il, head_t, ir, head_b, head_bg);
    fill(il, head_t, ir, head_t + unit, mix_cr(head_bg, cream, 72));
    fill(il, head_b, ir, head_b + unit, gold);
    const int isz = std::max(18, ((head_h * 72 / 100) / 9) * 9);
    const int iy = head_t + (head_h - isz) / 2;
    draw_board_icon(dc, BoardIcon::Toxic, x + pad, iy, isz, toxic, gold);
    draw_board_icon(dc, BoardIcon::Toxic, x + w - pad - isz, iy, isz, toxic, gold);
    font.draw(dc, {x + pad + isz + pad / 2, head_t + head_h * 18 / 100, x + w - pad - isz - pad / 2, head_b - head_h * 18 / 100},
              "!!! EXTREME DANGER - INSANE MODE !!!", true, flash ? gold : cream, head_bg, DT_CENTER);

    // Warning copy block + recessed spec card
    const int body_t = head_b + h * 3 / 100;
    const int foot_h = h * 8 / 100, btn_area_h = h * 22 / 100;
    const int btn_t = sy_bot - foot_h - btn_area_h - unit * 3;
    const int card_h = std::max(32, h * 14 / 100);
    const int card_b = btn_t - h * 3 / 100, card_t = card_b - card_h;
    const int warn_h = std::max(1, card_t - body_t - h * 2 / 100);

    struct WarnLine { const char* text; bool large; COLORREF color; };
    const WarnLine wlines[] = {
        {"DO NOT PLAY THIS MODE! IT IS TOO DANGEROUS!", true, bright_red},
        {"BACK OUT NOW! DO NOT PROCEED!!!", true, flash ? gold : cream},
        {"YOU HAVE BEEN WARNED!! I'M SERIOUS!!", true, flash ? bright_red : gold},
        {"WEAR PROTECTION!! THE DEV IS NOT RESPONSIBLE", false, cream},
        {"FOR ANY MELTED COMPUTER COMPONENTS!!", false, cream}
    };
    constexpr int kLines = int(sizeof(wlines) / sizeof(wlines[0]));
    const int lh = warn_h / kLines;
    for (int i = 0; i < kLines; ++i) {
        const int lt = body_t + i * lh + lh / 10;
        const int lb = body_t + (i + 1) * lh - lh / 10;
        font.draw(dc, {x + pad, lt, x + w - pad, lb}, wlines[i].text, wlines[i].large, wlines[i].color, bg_top, DT_CENTER);
    }

    // Recessed dark-glass Insane Mode spec & leaderboard badge card
    {
        const int cl = x + pad * 3 / 2, cr = x + w - pad * 3 / 2;
        fill(cl + unit, card_t + unit, cr + unit, card_b + unit, ink);
        fill(cl, card_t, cr, card_b, toxic);
        fill(cl + unit, card_t + unit, cr - unit, card_b - unit, card_bg);
        fill(cl + unit, card_t + unit, cr - unit, card_t + 2 * unit, mix_cr(card_bg, toxic, 52));
        const int mid = (card_t + card_b) / 2;
        font.draw(dc, {cl + pad / 2, card_t + card_h * 14 / 100, cr - pad / 2, mid - unit},
                  "500% DIFFICULTY  +  500% GIANT HORDES  +  4 RANDOM COMPANIONS", false, toxic, card_bg, DT_CENTER);
        font.draw(dc, {cl + pad / 2, mid + unit, cr - pad / 2, card_b - card_h * 14 / 100},
                  "GLOBAL INSANE LEADERBOARD  -  COMPETE WORLDWIDE!", false, gold, card_bg, DT_CENTER);
    }

    // Two beveled choice plates: safe BACK OUT NOW (default) and dangerous PROCEED ANYWAY
    const int gap = std::max(5, btn_area_h / 9);
    const int bh = (btn_area_h - gap) / 2;
    const int bl = x + pad * 2, br = x + w - pad * 2;
    {
        const bool on = !proceed_selected;
        const COLORREF plate = on ? safe_bg : RGB(24, 34, 38);
        const COLORREF rim = on ? safe_rim : RGB(70, 96, 100);
        fill(bl + unit * 2, btn_t + unit * 2, br + unit * 2, btn_t + bh + unit * 2, ink);
        fill(bl, btn_t, br, btn_t + bh, rim);
        fill(bl + unit * 2, btn_t + unit * 2, br - unit * 2, btn_t + bh - unit * 2, plate);
        if (on) fill(bl + unit * 2, btn_t + unit * 2, br - unit * 2, btn_t + unit * 3, mix_cr(plate, safe_rim, 96));
        font.draw(dc, {bl + pad, btn_t + bh / 5, br - pad, btn_t + bh * 4 / 5},
                  on ? "> BACK OUT NOW (SAFE) <" : "BACK OUT NOW (SAFE)", true, on ? RGB(230, 255, 236) : white, plate, DT_CENTER);
    }
    {
        const int b2t = btn_t + bh + gap;
        const bool on = proceed_selected;
        const COLORREF plate = on ? (flash ? hot_red : dark_red) : RGB(84, 10, 14);
        const COLORREF rim = on ? (flash ? gold : bright_red) : RGB(190, 28, 30);
        fill(bl + unit * 2, b2t + unit * 2, br + unit * 2, b2t + bh + unit * 2, ink);
        fill(bl, b2t, br, b2t + bh, rim);
        fill(bl + unit * 2, b2t + unit * 2, br - unit * 2, b2t + bh - unit * 2, plate);
        if (on) fill(bl + unit * 2, b2t + unit * 2, br - unit * 2, b2t + unit * 3, mix_cr(plate, gold, 96));
        font.draw(dc, {bl + pad, b2t + bh / 5, br - pad, b2t + bh * 4 / 5},
                  on ? "> PROCEED ANYWAY - I ACCEPT THE RISK <" : "PROCEED ANYWAY - I ACCEPT THE RISK", true,
                  on ? (flash ? gold : cream) : RGB(255, 190, 184), plate, DT_CENTER);
    }

    // Footer bar
    const int ft = sy_bot - foot_h;
    fill(il, ft, ir, sy_bot, ink);
    fill(il, ft, ir, ft + unit, gold);
    font.draw(dc, {x + pad, ft + foot_h * 22 / 100, x + w - pad, sy_bot - foot_h * 22 / 100},
              "{UD} CHOOSE   {A} SELECT   {B} BACK OUT", false, white, ink, DT_CENTER);
}

// Escalated second-chance final warning modal shown after accepting the first INSANE MODE warning.
inline void arcade_insane_warning_final(HDC dc, int cw, int ch, const ArcadeMenuFont& font,
                                        bool proceed_selected, unsigned long long ms) {
    auto fill = [&](int l, int t, int r, int b, COLORREF c) {
        if (r <= l || b <= t) return;
        RECT box{l, t, r, b}; SetDCBrushColor(dc, c); FillRect(dc, &box, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    };
    auto mix_cr = [](COLORREF a, COLORREF b, int t256) -> COLORREF {
        const int r = int(GetRValue(a)) + (int(GetRValue(b)) - int(GetRValue(a))) * t256 / 256;
        const int g = int(GetGValue(a)) + (int(GetGValue(b)) - int(GetGValue(a))) * t256 / 256;
        const int bl = int(GetBValue(a)) + (int(GetBValue(b)) - int(GetBValue(a))) * t256 / 256;
        return RGB(r, g, bl);
    };
    const bool flash = ((ms / 160) & 1) == 0;
    const bool beacon = ((ms / 320) & 1) == 0;
    const COLORREF bg_top = RGB(36, 4, 8), bg_bot = RGB(10, 2, 4);
    const COLORREF dark_red = RGB(132, 10, 16), hot_red = RGB(232, 22, 26);
    const COLORREF bright_red = RGB(255, 42, 34), amber = RGB(255, 166, 28);
    const COLORREF gold = RGB(255, 226, 56), toxic = RGB(176, 255, 52);
    const COLORREF cream = RGB(255, 246, 224), white = RGB(240, 246, 246), ink = RGB(8, 2, 4);
    const COLORREF espresso = RGB(48, 10, 10), card_bg = RGB(18, 4, 8);
    const COLORREF safe_bg = RGB(18, 86, 48), safe_rim = RGB(96, 244, 144);

    const int w = std::clamp(cw * 74 / 100, std::min(460, cw - 16), std::max(1, cw - 16));
    const int h = std::clamp(ch * 74 / 100, std::min(330, ch - 16), std::max(1, ch - 16));
    const int x = (cw - w) / 2, y = (ch - h) / 2;
    const int unit = std::max(2, h / 135), pad = w / 22;

    // Deep drop shadow + double pulsing emergency containment frame
    fill(x + 6 * unit, y + 6 * unit, x + w + 6 * unit, y + h + 6 * unit, RGB(3, 1, 2));
    fill(x, y, x + w, y + h, flash ? bright_red : gold);
    fill(x + unit, y + unit, x + w - unit, y + h - unit, espresso);
    fill(x + 2 * unit, y + 2 * unit, x + w - 2 * unit, y + h - 2 * unit, flash ? amber : dark_red);
    const int il = x + 3 * unit, it = y + 3 * unit, ir = x + w - 3 * unit, ib = y + h - 3 * unit;

    // Alternating corner siren beacon blocks on the outer frame
    const int bsz = std::max(10, unit * 5);
    const COLORREF bc_a = beacon ? bright_red : gold;
    const COLORREF bc_b = beacon ? gold : bright_red;
    fill(x, y, x + bsz, y + bsz, bc_a);
    fill(x + w - bsz, y, x + w, y + bsz, bc_b);
    fill(x, y + h - bsz, x + bsz, y + h, bc_b);
    fill(x + w - bsz, y + h - bsz, x + w, y + h, bc_a);

    // Dark crimson gradient backdrop with subtle alert scan bands
    for (int band = 0; band < 12; ++band) {
        const int bt = it + (ib - it) * band / 12, bb = it + (ib - it) * (band + 1) / 12;
        COLORREF c = mix_cr(bg_top, bg_bot, band * 256 / 11);
        if ((band & 1) == 0) c = mix_cr(c, hot_red, flash ? 14 : 6);
        fill(il, bt, ir, bb, c);
    }

    // Counter-scrolling black & gold hazard stripes (top scrolls right, bottom scrolls left)
    const int stripe_h = std::max(7, h * 4 / 100), stripe_w = std::max(14, w / 18);
    const int sy_top = it, sy_bot = ib - stripe_h;
    fill(il, sy_top, ir, sy_top + stripe_h, ink);
    fill(il, sy_bot, ir, sy_bot + stripe_h, ink);
    const int shift_r = int((ms / 45) % unsigned(stripe_w));
    const int shift_l = stripe_w - 1 - shift_r;
    for (int sx = il - stripe_w; sx < ir; sx += stripe_w) {
        const int tl = std::max(il, sx + shift_r), tr = std::min(ir, sx + shift_r + stripe_w / 2);
        if (tr > tl) fill(tl, sy_top, tr, sy_top + stripe_h, gold);
        const int bl = std::max(il, sx + shift_l), br = std::min(ir, sx + shift_l + stripe_w / 2);
        if (br > bl) fill(bl, sy_bot, br, sy_bot + stripe_h, gold);
    }

    // Blazing red FINAL WARNING header banner with twin flashing skull icons
    const int head_t = sy_top + stripe_h + unit, head_h = h * 16 / 100, head_b = head_t + head_h;
    const COLORREF head_bg = flash ? hot_red : dark_red;
    fill(il, head_t, ir, head_b, head_bg);
    fill(il, head_t, ir, head_t + unit, mix_cr(head_bg, cream, 88));
    fill(il, head_b, ir, head_b + unit, gold);
    const int isz = std::max(18, ((head_h * 74 / 100) / 9) * 9);
    const int iy = head_t + (head_h - isz) / 2;
    draw_board_icon(dc, BoardIcon::Skull, x + pad, iy, isz, flash ? gold : cream, flash ? bright_red : amber);
    draw_board_icon(dc, BoardIcon::Skull, x + w - pad - isz, iy, isz, flash ? gold : cream, flash ? bright_red : amber);
    font.draw(dc, {x + pad + isz + pad / 2, head_t + head_h * 18 / 100, x + w - pad - isz - pad / 2, head_b - head_h * 18 / 100},
              "!!! FINAL WARNING - LAST CHANCE !!!", true, flash ? gold : cream, head_bg, DT_CENTER);

    // Main warning question + recessed red-alert callout card
    const int body_t = head_b + h * 4 / 100;
    const int foot_h = h * 8 / 100, btn_area_h = h * 25 / 100;
    const int btn_t = sy_bot - foot_h - btn_area_h - unit * 3;
    const int card_h = std::max(30, h * 13 / 100);
    const int card_b = btn_t - h * 4 / 100, card_t = card_b - card_h;
    const int warn_h = std::max(1, card_t - body_t - h * 3 / 100);

    // Two huge dramatic lines: "REALLY? ARE YOU SURE?" and "THERE'S TIME TO BACK OUT!!"
    const int l1_t = body_t + warn_h * 4 / 100, l1_b = body_t + warn_h * 48 / 100;
    const int l2_t = body_t + warn_h * 52 / 100, l2_b = body_t + warn_h * 96 / 100;
    font.draw(dc, {x + pad, l1_t, x + w - pad, l1_b},
              "REALLY? ARE YOU SURE?", true, flash ? gold : bright_red, bg_top, DT_CENTER);
    font.draw(dc, {x + pad, l2_t, x + w - pad, l2_b},
              "THERE'S TIME TO BACK OUT!!", true, flash ? cream : gold, bg_top, DT_CENTER);

    // Recessed alert callout strip with twin toxic hazard emblems
    {
        const int cl = x + pad * 3 / 2, cr = x + w - pad * 3 / 2;
        fill(cl + unit, card_t + unit, cr + unit, card_b + unit, ink);
        fill(cl, card_t, cr, card_b, flash ? bright_red : amber);
        fill(cl + unit, card_t + unit, cr - unit, card_b - unit, card_bg);
        fill(cl + unit, card_t + unit, cr - unit, card_t + 2 * unit, mix_cr(card_bg, bright_red, 72));
        const int cisz = std::max(9, ((card_h * 66 / 100) / 9) * 9);
        const int ciy = card_t + (card_h - cisz) / 2;
        draw_board_icon(dc, BoardIcon::Toxic, cl + pad / 2, ciy, cisz, toxic, gold);
        draw_board_icon(dc, BoardIcon::Toxic, cr - pad / 2 - cisz, ciy, cisz, toxic, gold);
        const int mid = (card_t + card_b) / 2;
        font.draw(dc, {cl + pad + cisz, card_t + card_h * 14 / 100, cr - pad - cisz, mid - unit},
                  "POINT OF NO RETURN  -  NO MERCY BEYOND THIS SCREEN", false, amber, card_bg, DT_CENTER);
        font.draw(dc, {cl + pad + cisz, mid + unit, cr - pad - cisz, card_b - card_h * 14 / 100},
                  "BACK OUT TO MAIN MENU, OR FACE THE 500% HORDES!", false, cream, card_bg, DT_CENTER);
    }

    // Two beveled choice plates: safe "NO.. I'M SCARED GO BACK" (default) and dangerous "OK - HURT ME!"
    const int gap = std::max(6, btn_area_h / 8);
    const int bh = (btn_area_h - gap) / 2;
    const int bl = x + pad * 2, br = x + w - pad * 2;
    const int bisz = std::max(9, ((bh * 56 / 100) / 9) * 9);
    {
        const bool on = !proceed_selected;
        const COLORREF plate = on ? safe_bg : RGB(22, 32, 36);
        const COLORREF rim = on ? safe_rim : RGB(70, 96, 100);
        fill(bl + unit * 2, btn_t + unit * 2, br + unit * 2, btn_t + bh + unit * 2, ink);
        fill(bl, btn_t, br, btn_t + bh, rim);
        fill(bl + unit * 2, btn_t + unit * 2, br - unit * 2, btn_t + bh - unit * 2, plate);
        if (on) {
            fill(bl + unit * 2, btn_t + unit * 2, br - unit * 2, btn_t + unit * 3, mix_cr(plate, safe_rim, 96));
            const int biy = btn_t + (bh - bisz) / 2;
            draw_board_icon(dc, BoardIcon::Back, bl + pad / 2, biy, bisz, safe_rim, RGB(230, 255, 236));
        }
        font.draw(dc, {bl + pad + bisz, btn_t + bh / 5, br - pad - bisz, btn_t + bh * 4 / 5},
                  on ? "> NO.. I'M SCARED GO BACK <" : "NO.. I'M SCARED GO BACK", true,
                  on ? RGB(230, 255, 236) : white, plate, DT_CENTER);
    }
    {
        const int b2t = btn_t + bh + gap;
        const bool on = proceed_selected;
        const COLORREF plate = on ? (flash ? hot_red : dark_red) : RGB(84, 10, 14);
        const COLORREF rim = on ? (flash ? gold : bright_red) : RGB(196, 28, 30);
        fill(bl + unit * 2, b2t + unit * 2, br + unit * 2, b2t + bh + unit * 2, ink);
        fill(bl, b2t, br, b2t + bh, rim);
        fill(bl + unit * 2, b2t + unit * 2, br - unit * 2, b2t + bh - unit * 2, plate);
        if (on) fill(bl + unit * 2, b2t + unit * 2, br - unit * 2, b2t + unit * 3, mix_cr(plate, gold, 110));
        const int biy = b2t + (bh - bisz) / 2;
        const COLORREF sk_ink = on ? (flash ? gold : cream) : RGB(180, 72, 72);
        const COLORREF sk_hi  = on ? (flash ? bright_red : amber) : RGB(120, 32, 32);
        draw_board_icon(dc, BoardIcon::Skull, bl + pad / 2, biy, bisz, sk_ink, sk_hi);
        draw_board_icon(dc, BoardIcon::Skull, br - pad / 2 - bisz, biy, bisz, sk_ink, sk_hi);
        font.draw(dc, {bl + pad + bisz, b2t + bh / 5, br - pad - bisz, b2t + bh * 4 / 5},
                  on ? "> OK - HURT ME! <" : "OK - HURT ME!", true,
                  on ? (flash ? gold : cream) : RGB(255, 190, 184), plate, DT_CENTER);
    }

    // Footer bar
    const int ft = sy_bot - foot_h;
    fill(il, ft, ir, sy_bot, ink);
    fill(il, ft, ir, ft + unit, flash ? bright_red : gold);
    font.draw(dc, {x + pad, ft + foot_h * 22 / 100, x + w - pad, sy_bot - foot_h * 22 / 100},
              "{UD} CHOOSE   {A} SELECT   {B} GO BACK", false, white, ink, DT_CENTER);
}
}
