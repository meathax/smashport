#pragma once

#include "stv/gsp/companions.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace stv::host::markers {

// Anchor is the standing player's displayed foot, in native picture pixels.
// The tag belongs to the torso on that same scanout. Zero uses the integer point.
struct Foot {
    int x{}, y{};
    unsigned tag{};
    bool visible{};
    int bank{-1};  // Live contestant palette, in pen units.
};
// Players 1 and 2, then the companion bodies: the four AI companions and players 3 and 4.
inline constexpr int fighters=2+gsp::kCompanionSlots;
using Feet = std::array<Foot, fighters>;

// The pixel rim's colours: the lit top edge, the inner and outer band, and the dark corners. Eight hues that stay apart from
// each other; a companion's is that of its name tag (gsp::companion_slot_color).
struct RimInk { unsigned top,inner,outer,corner; };
inline constexpr std::array<RimInk, fighters> rim_inks{{
    {0xe2efff,0x4a9cff,0x0a48ff,0x08132a},   // player 1: blue
    {0xffece4,0xff6a50,0xf01414,0x2a0808},   // player 2: red
    {0xe0ffff,0x38f0ff,0x00aec8,0x04222a},   // companion 1: cyan
    {0xe8ffe0,0x7dff5c,0x18c030,0x06260c},   // companion 2: lime
    {0xfffcd0,0xffe238,0xd8a000,0x2a2004},   // companion 3: gold
    {0xffe4fa,0xff6cec,0xd018b0,0x2a0826},   // companion 4: magenta
    {0xfff0d8,0xff9c28,0xe85c00,0x2a1404},   // player 3: orange
    {0xf0e4ff,0xb884ff,0x7a28f0,0x18082a},   // player 4: violet
}};

// Each tile uses a 2x grid, matching the sampling in resident_display.hlsl.
// The middle is open so the floor, shadows and both boots stay visible.
inline constexpr int width=56, height=28, stride=width*2, rows=height*3;
inline constexpr int originX=width/4, originY=5;
using Atlas=std::array<std::uint32_t, stride*rows>;

inline const Atlas& atlas() {
    static const Atlas pixels=[]{
        Atlas dst{};
        for(int p=0;p<2;++p) {
            // From the blue and red contestant suits. A dark edge keeps
            // the accent readable on bright fires and polished flooring.
            const unsigned deep=p?0x931f37:0x0757b6;
            const unsigned mid=p?0xff5049:0x19baff;
            const unsigned light=p?0xffac84:0x95f4ff;
            const unsigned white=p?0xffede0:0xeaffff;
            auto put=[&](int row,int x,int y,unsigned color,unsigned alpha){
                auto scale=[&](unsigned v){return ((v&255u)*alpha+127u)/255u;};
                dst[(row*height+y)*stride+p*width+x]=(alpha<<24)|(scale(color>>16)<<16)|
                    (scale(color>>8)<<8)|scale(color);
            };
            for(int y=0;y<height;++y)for(int x=0;x<width;++x) {
                const int u=x<28?27-x:x-28;
                // Split ring. The centre of the front arc carries one or two
                // pale notches, so colour isn't the only distinction.
                const float dx=float(u)+.5f, dy=float(y)-9.5f;
                const float r=std::sqrt(dx*dx/484.f+dy*dy/46.f);
                const float d=std::abs(r-1.f)/(std::sqrt(dx*dx/(484.f*484.f)+dy*dy/(46.f*46.f))+.0001f);
                if((dy>0 || u>10) && !(u>=13 && u<=15 && dy>0)){
                    if(d<2.25f)put(0,x,y,0x040c1b,dy>0?199:132);
                    if(d<1.14f)put(0,x,y,dy<0?mid:r<1?light:mid,dy<0?149:236);
                    if(d<.85f && u>=21)put(0,x,y,white,235);
                }
                if(y>=15 && y<=19 && u<=6){
                    const bool notch=p?(u==2 || u==3):u<=1;
                    if(notch)put(0,x,y,y==19?deep:white,249);
                }
                // Stepped upward chevron with two short, swept wing tips.
                const int v=y-11;
                if(u<=10 && v>=u*2/3 && v<=u*2/3+6)put(1,x,y,0x050c19,220);
                if(u<=8 && v>=(u*2/3)+1 && v<=(u*2/3)+5)
                    put(1,x,y,v==u*2/3+1?light:v==u*2/3+5?deep:mid,249);
                if(u<=1 && v>=1 && v<=3)put(1,x,y,white,255);
                if(u>=11 && u<=19 && v>=5 && v<=9 && u+v<=26)
                    put(1,x,y,0x060d18,207);
                if(u>=12 && u<=18 && v>=6 && v<=8 && u+v<=24)
                    put(1,x,y,v==6?light:mid,229);
                // Compact scoreboard tab, with a hand-pixelled 5x7 legend.
                const int ty=y-12;
                if(ty>=0 && ty<=12 && u<=14-std::max(0,std::abs(ty-6)-3)){
                    put(2,x,y,0x050b18,220);
                    if(ty==11 && u<=9)put(2,x,y,mid,255);
                    if(u>=10 && u<=13 && ty>=3 && ty<=9 && u+std::abs(ty-6)<=13)
                        put(2,x,y,u==10?light:mid,249);
                    static constexpr unsigned glyph[3][7]={
                        {30,17,17,30,16,16,16}, {4,12,4,4,4,4,14}, {14,17,1,2,4,8,31}};
                    if(ty>=2 && ty<=8){
                        int col=(x-19)*2/3;
                        if(x>=19 && col<12 && (col<5 || col>=7) &&
                           (glyph[col<5?0:1+p][ty-2]&(16u>>(col%7))))
                            put(2,x,y,col<5?light:white,255);
                    }
                }
            }
        }
        return dst;
    }();
    return pixels;
}

// Allow room below the boots for motion. Match resident_display.hlsl.
inline constexpr int rimBelow=10;

// Quantize once for identical software and GPU opacity (40% = 102/255).
inline int rim_alpha(int percent){
    return (std::clamp(percent,0,100)*255+50)/100;
}

inline void draw_software(std::uint32_t* rgb,int w,int h,const std::uint16_t* coverage,int pitch,
                          const Feet& feet,int style,int intensity){
    if(style==4 && rgb && coverage){
        const int alpha=rim_alpha(intensity);
        if(!alpha)return;
        // Match pixelRim in resident_display.hlsl. Pen 1 includes the
        // checkerboard shadow. Exclude force-field ink even in the player's bank.
        for(int p=0;p<fighters;++p){
            const auto& f=feet[p];
            if(!f.visible || f.bank<0)continue;
            for(int y=std::max(25,f.y-60);y<std::min(h,f.y+rimBelow);++y)
            for(int x=std::max(0,f.x-32);x<std::min(w,f.x+32);++x){
                if(coverage[y*pitch+x]&0xd000)continue;
                int best=9;
                bool top=false;
                for(int j=-2;j<=2;++j)for(int i=-2;i<=2;++i){
                    if(x+i<0 || x+i>=w || y+j<25 || y+j>=h)continue;
                    const auto pen=coverage[(y+j)*pitch+x+i];
                    if((pen&0x3fc0)!=(0x1000|f.bank) || (pen&63)<=1)continue;
                    best=std::min(best,i*i+j*j);
                    if(!i && j==1)top=true;
                }
                if(best>8)continue;
                const auto& ink=rim_inks[p];
                const unsigned rim=top?ink.top:best<=2?ink.inner:best<=5?ink.outer:ink.corner;
                auto& c=rgb[y*w+x];
                const int cover=top || best<=2?std::min(255,(alpha*3+1)/2):alpha;   // the inner band is stronger
                auto blend=[&](int shift){
                    return (cover*((rim>>shift)&255u)+(255-cover)*((c>>shift)&255u)+127)/255;
                };
                c=(blend(16)<<16)|(blend(8)<<8)|blend(0);
            }
        }
        return;
    }
    if(style<1 || style>3 || !rgb)return;
    const auto& pixels=atlas();
    for(int p=0;p<2;++p){
        auto foot=feet[p];
        if(!foot.visible)continue;
        for(int y=0;y<height/2;++y)for(int x=0;x<width/2;++x){
            const int sx=foot.x+x-originX,sy=foot.y+y-originY;
            if(sx<0 || sy<0 || sx>=w || sy>=h || (coverage && (coverage[sy*pitch+sx]&0xd000)))continue;
            const auto i=((style-1)*height+2*y)*stride+p*width+2*x;
            auto average=[&](int shift){
                unsigned sum=0;
                for(auto j:{i,i+1,i+stride,i+stride+1})sum+=(pixels[j]>>shift)&255u;
                return (sum+2)/4;
            };
            const auto a=average(24);
            if(!a)continue;
            auto& dst=rgb[sy*w+sx];
            auto channel=[&](int shift){return average(shift)+(((dst>>shift)&255u)*(255-a)+127)/255;};
            dst=(channel(16)<<16)|(channel(8)<<8)|channel(0);
        }
    }
}
} // namespace stv::host::markers
