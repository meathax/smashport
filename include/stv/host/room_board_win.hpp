// Server browser board: one row per show, HOST / SEATS / PING columns drawn in
// the ROM lettering with real column positions (the proportional font cannot
// line up padded text). Rows arrive already sorted lowest ping first.
#pragma once
#include <windows.h>
#include "arcade_menu_win.hpp"
#include <algorithm>
#include <string>
#include <vector>

namespace stv::host {
struct RoomBoardRow {
    std::string host, seats;   // seats: "1/2" when joinable, else FULL / LOCKED / UPDATE / BUSY
    int ping = -1;             // milliseconds; -1 still measuring
    bool selected = false, joinable = false, lan = false;
};
struct RoomBoard {
    std::string title, empty, detail, status, controls;
    std::vector<RoomBoardRow> rows;   // the visible page only
    int total = 0;
};
inline COLORREF room_ping_color(int ping) {
    return ping < 0 ? RGB(84,159,158) : ping < 80 ? RGB(110,220,120) : ping < 150 ? RGB(255,212,78) : RGB(235,90,80);
}
inline void draw_room_board(HDC dc,int cw,int ch,const ArcadeMenuFont& font,const RoomBoard& b,unsigned long long ms) {
    auto fill=[&](int l,int t,int r,int bt,COLORREF c) {
        RECT box{l,t,r,bt};SetDCBrushColor(dc,c);FillRect(dc,&box,static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    };
    const COLORREF steel=RGB(84,159,158), red=RGB(127,26,28), gold=RGB(255,212,78), navy=RGB(9,21,30);
    const COLORREF white=RGB(221,235,233), sel=RGB(127,26,28);
    const int row=std::max(12,(ch-24)/13), unit=std::max(1,row/24);
    const int w=std::clamp(row*16,std::min(300,cw-24),std::max(1,cw-24));
    const int visible=6, h=row*(std::clamp(int(b.rows.size()),3,visible)+4)+row/2;
    const int x=(cw-w)/2, y=std::max(12,(ch-h)/2);
    fill(x,y,x+w,y+h,navy);
    fill(x,y,x+w,y+unit*2,steel);fill(x,y+h-unit*2,x+w,y+h,steel);
    fill(x,y,x+unit*2,y+h,steel);fill(x+w-unit*2,y,x+w,y+h,steel);
    const int pad=row/2, head=row*11/10;
    board_marquee(fill,x,y,w,head,unit*2,ms);
    font.draw(dc,{x+pad,y+head/4,x+w-pad,y+head*3/4},b.title,true,gold,red,DT_CENTER);
    // columns: host | seats | ping
    const int c_host=x+pad*2, c_seat=x+w*58/100, c_seat_r=x+w*74/100, c_ping=x+w*78/100, c_right=x+w-pad;
    const int labels=y+head+unit*3, lab_h=row*45/100;
    font.draw(dc,{c_host,labels,c_seat,labels+lab_h},"HOST",false,steel,navy);
    font.draw(dc,{c_seat,labels,c_seat_r,labels+lab_h},"SEATS",false,steel,navy,DT_CENTER);
    font.draw(dc,{c_ping,labels,c_right,labels+lab_h},"PING",false,steel,navy,DT_RIGHT);
    const int list=labels+lab_h+unit*3;
    if(b.rows.empty()) {
        static const char* dots[]={"",".","..","..."};
        const bool waiting=b.empty.size()>3 && b.empty.compare(b.empty.size()-3,3,"...")==0;
        std::string text=waiting?b.empty.substr(0,b.empty.size()-3)+dots[(ms/350)%4]:b.empty;
        font.draw(dc,{x+pad,list+row*2,x+w-pad,list+row*2+row*55/100},text,false,white,navy,DT_CENTER);
    }
    for(size_t i=0;i<b.rows.size() && i<size_t(visible);++i) {
        const auto& r=b.rows[i];
        const int t=list+int(i)*row, bt=t+row-unit*2;
        const COLORREF paper=r.selected?sel:RGB(18,34,46);
        fill(x+pad,t,x+w-pad,bt,paper);
        if(r.selected){fill(x+pad,t,x+w-pad,t+unit,gold);fill(x+pad,bt-unit,x+w-pad,bt,gold);fill(x+pad,t,x+pad+unit*4,bt,gold);}
        const int th=t+row/5, tb=bt-row/5;
        font.draw(dc,{c_host,th,c_seat-pad/2,tb},r.host,true,r.selected?gold:r.joinable?white:steel,paper);
        font.draw(dc,{c_seat,th+row/12,c_seat_r,tb-row/12},r.seats,false,r.joinable?white:steel,paper,DT_CENTER);
        // signal bars then the number, coloured by quality
        const COLORREF pc=r.lan?RGB(110,220,120):room_ping_color(r.ping);
        const int bars=r.lan?3:r.ping<0?0:r.ping<80?3:r.ping<150?2:1;
        const int bw=std::max(2,row/9), bx=c_ping, base=tb;
        for(int k=0;k<3;++k){
            const int bh=(tb-th)*(k+1)/3;
            fill(bx+k*(bw+unit),base-bh,bx+k*(bw+unit)+bw,base,k<bars?pc:RGB(40,52,60));
        }
        std::string ping=r.lan?"LAN":r.ping<0?std::string("--"):std::to_string(std::min(r.ping,999))+" MS";
        font.draw(dc,{bx+3*(bw+unit)+unit*2,th+row/12,c_right,tb-row/12},ping,false,pc,paper,DT_RIGHT);
    }
    const int foot=y+h-row*2;
    fill(x+pad,foot-unit*2,x+w-pad,foot-unit,RGB(40,52,60));
    const std::string& line=!b.status.empty()?b.status:b.detail;
    font.draw(dc,{x+pad,foot+row/8,x+w-pad,foot+row*11/20},line,false,!b.status.empty()?gold:steel,navy,DT_CENTER);
    fill(x+2*unit,foot+row,x+w-2*unit,y+h-2*unit,RGB(4,8,12));
    fill(x+2*unit,foot+row,x+w-2*unit,foot+row+unit,gold);
    font.draw(dc,{x+pad,foot+row*12/10,x+w-pad,foot+row*17/10},b.controls,false,white,RGB(4,8,12),DT_CENTER);
}
}
