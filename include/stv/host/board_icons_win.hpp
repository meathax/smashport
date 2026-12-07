#pragma once
// Pixel icons for the menus (original port art): drawn as integer-scaled 9x9 grids.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <cstdint>

namespace stv::host {

// 9x9 pixel icons: '#' ink, '+' highlight, '.' clear.
enum class BoardIcon : std::uint8_t { None, Gear, Monitor, Speaker, Pad, Joystick, Spark, People, Head, Play,
                                      House, Door, Restart, Wrench, Antenna, Download, Trophy, Star, Book, Back, Skull, Beast, Encyclopedia, Companions, Toxic };
inline const char* const* board_icon_rows(BoardIcon i) {
    static const char* kGear[9] = {"...#.#...", "..#####..", ".##+.+##.", "##+...+##", ".#+.#.+#.", "##+...+##", ".##+.+##.", "..#####..", "...#.#..."};
    static const char* kMonitor[9] = {"#########", "#+++++++#", "#+.....+#", "#+.....+#", "#+.....+#", "#+++++++#", "#########", "...###...", ".#######."};
    static const char* kSpeaker[9] = {"....#....", "...##..#.", "..#+#...#", "###+#.#.#", "#++++.#.#", "###+#.#.#", "..#+#...#", "...##..#.", "....#...."};
    static const char* kPad[9] = {".........", ".#######.", "##+###+##", "#+++#.#.#", "##+###.##", "#########", "###...###", "##.....##", "........."};
    static const char* kJoystick[9] = {"...###...", "...#+#...", "...###...", "....#....", "....#....", "....#....", ".#######.", "#+++++++#", "#########"};
    static const char* kSpark[9] = {"....#....", "....#....", ".#..+..#.", "..#+++#..", "##+++++##", "..#+++#..", ".#..+..#.", "....#....", "....#...."};
    static const char* kPeople[9] = {".##...##.", "#++#.#++#", "#++#.#++#", ".##...##.", ".........", "####.####", "#++#.#++#", "#++#.#++#", "####.####"};
    static const char* kHead[9] = {"..#####..", ".#+++++#.", ".#+#+#+#.", ".#+++++#.", ".#++#++#.", "..#####..", "...#+#...", ".#######.", "#+++++++#"};
    static const char* kPlay[9] = {"##.......", "#+##.....", "#+++##...", "#+++++##.", "#++++++##", "#+++++##.", "#+++##...", "#+##.....", "##......."};
    static const char* kHouse[9] = {"....#....", "...#+#...", "..#+++#..", ".#+++++#.", "#########", ".#+++++#.", ".#+##++#.", ".#+##++#.", ".#######."};
    static const char* kDoor[9] = {".#######.", ".#+++++#.", ".#+++++#.", ".#+++++#.", ".#+++#+#.", ".#+++++#.", ".#+++++#.", ".#+++++#.", "#########"};
    static const char* kRestart[9] = {"..####.#.", ".#....##.", "#....###.", "#........", "#.......#", "#.......#", ".#.....#.", "..#####..", "........."};
    static const char* kWrench[9] = {".##......", "#..#.....", "#...#....", ".##++#...", "....#+#..", ".....#+#.", "......#+#", ".......##", "........."};
    static const char* kAntenna[9] = {"#.......#", ".#..#..#.", "..#.#.#..", "...###...", "....#....", "....#....", "...#+#...", "..#+++#..", ".#######."};
    static const char* kDownload[9] = {"...###...", "...#+#...", "...#+#...", ".###+###.", "..#+++#..", "...#+#...", "....#....", "#.......#", "#########"};
    static const char* kTrophy[9] = {"#########", "##+++++##", "#.#+++#.#", "..#+++#..", "...#+#...", "....#....", "...###...", "..#+++#..", "..#####.."};
    static const char* kStar[9] = {"....#....", "...#+#...", "####+####", ".#+++++#.", "..#+++#..", ".#+#.#+#.", ".##...##.", "#.......#", "........."};
    static const char* kBook[9] = {"#########", "#+++#+++#", "#+..#+..#", "#+++#+++#", "#+..#+..#", "#+++#+++#", "#+..#+..#", "#+++#+++#", "#########"};
    // Horned, fanged beast head (legacy).
    static const char* kBeast[9] = {"#.......#", "#+.....+#", ".#+###+#.", ".#+++++#.", "#+.+++.+#", "#+++++++#", ".#+.+.+#.", "..#+.+#..", "...###..."};
    // Magnifying glass over intel lens: the Encyclopedia.
    static const char* kEncyclopedia[9] = {"..####...", ".#++++#..", "#+.##.+#.", "#+.++.##.", "#+.##.+#.", ".#++++#..", "..####+#.", "......#+#", ".......##"};
    static const char* kSkull[9] = {"..#####..", ".#+++++#.", "#+++++++#", "#+..+..+#", "#+..+..+#", "#+++.+++#", ".#++++#..", "..#+#+#..", "..#.#.#.."};
    static const char* kBack[9] = {"...#.....", "..##.....", ".#+######", "#+++++++#", ".#+######", "..##.....", "...#.....", ".........", "........."};
    // Twin visor helmets / AI squad icon
    static const char* kCompanions[9] = {".###.###.", "#+++#+++#", "#+#+#+#+#", "#+++#+++#", ".###.###.", "..##.##..", ".#######.", "##+++++##", "#########"};
    // Radioactive / toxic waste trefoil hazard icon (Insane Mode)
    static const char* kToxic[9] = {".##...##.", "#++#.#++#", ".#++#++#.", "...#+#...", "..##+##..", "...#+#...", "..#+++#..", "..#+++#..", "...###..."};
    switch (i) {
    case BoardIcon::Gear: return kGear; case BoardIcon::Monitor: return kMonitor; case BoardIcon::Speaker: return kSpeaker;
    case BoardIcon::Pad: return kPad; case BoardIcon::Joystick: return kJoystick; case BoardIcon::Spark: return kSpark;
    case BoardIcon::People: return kPeople; case BoardIcon::Head: return kHead; case BoardIcon::Play: return kPlay;
    case BoardIcon::House: return kHouse; case BoardIcon::Door: return kDoor; case BoardIcon::Restart: return kRestart;
    case BoardIcon::Wrench: return kWrench; case BoardIcon::Antenna: return kAntenna; case BoardIcon::Download: return kDownload;
    case BoardIcon::Trophy: return kTrophy; case BoardIcon::Star: return kStar; case BoardIcon::Book: return kBook;
    case BoardIcon::Back: return kBack; case BoardIcon::Skull: return kSkull; case BoardIcon::Beast: return kBeast;
    case BoardIcon::Encyclopedia: return kEncyclopedia; case BoardIcon::Companions: return kCompanions; case BoardIcon::Toxic: return kToxic; default: return nullptr;
    }
}
inline void draw_board_icon(HDC dc, BoardIcon icon, int x, int y, int size, COLORREF ink, COLORREF hi) {
    const auto* rows = board_icon_rows(icon);
    if (!rows || size < 9) return;
    const int k = size / 9;
    for (int r = 0; r < 9; ++r)
        for (int c = 0; c < 9; ++c) {
            const char p = rows[r][c];
            if (p == '.') continue;
            RECT b{x + c * k, y + r * k, x + c * k + k, y + r * k + k};
            SetDCBrushColor(dc, p == '#' ? ink : hi);
            FillRect(dc, &b, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
        }
}

}  // namespace stv::host
