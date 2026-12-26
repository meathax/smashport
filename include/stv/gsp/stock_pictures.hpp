#pragma once
// Retail L8 pictures (symbols_l8.json, 0x80 apart) that the enhanced player draws itself, next to
// Machine::is_stock_blast_image and Machine::is_stock_gore_image.
#include <cstdint>

namespace stv::gsp::pictures {
constexpr bool within(uint32_t image,uint32_t first,uint32_t last){
    return image>=first && image<=last && (image-first)%0x80u==0;
}
// BULLDINGUP, BULLDINGSIDE, BULLDINGUP2, BULLDINGSIDE2: the flash where a shot meets a wall.
constexpr bool wall_flash(uint32_t image){return within(image,0xfffbe820u,0xfffbe9a0u);}
constexpr bool side_wall_flash(uint32_t image){return wall_flash(image) && ((image-0xfffbe820u)/0x80u&1u);}
// YPC1..9, YP1..10 and YTRS1..10, OPC1..9: the shells of machines blown apart.
constexpr bool wreck(uint32_t image){return within(image,0xfffb44a0u,0xfffb52a0u) || within(image,0xfffb5ca0u,0xfffb60a0u);}
// KBM1..7: the small puff of a shot that hits Mutoid Man, and those that cover an arm before it comes off.
constexpr bool shot_puff(uint32_t image){return within(image,0xfffbd2a0u,0xfffbd5a0u);}
// SNKDTH1..5: a snake coming apart.
constexpr bool torn_snake(uint32_t image){return within(image,0xfffc15a0u,0xfffc17a0u);}
// FLM1..12A: the flames of the cobras.
constexpr bool flame(uint32_t image){return within(image,0xfffbbca0u,0xfffbc220u);}
// LTSK1..8, LTSK0: the lightning about a cobra's skull.
constexpr bool lightning(uint32_t image){return within(image,0xfffbc2a0u,0xfffbc6a0u);}
// A prize just won (VCR2..MT) and its name (TTSTR..TMEAT), shown on the winner's score panel by objects without a type.
constexpr bool prize(uint32_t image){return within(image,0xfffb7c20u,0xfffb83a0u);}
constexpr bool prize_name(uint32_t image){return within(image,0xfffbcba0u,0xfffbcfa0u);}
// GRND1..13: a thrown grenade turning in the air.
constexpr bool grenade(uint32_t image){return within(image,0xfffbf620u,0xfffbfc20u);}
// Shots by object type: the players' (0x4201..0x4206), lasers, and the shells of tanks, wall guns and bosses.
constexpr bool shot(uint16_t oid){return (oid>=0x4201 && oid<=0x4206) || oid==0x8500 || oid==0x9500 || oid==0x9600;}
} // namespace stv::gsp::pictures
