// Front-view contestant sprites for the global leaderboard rows (GDI). Each playable
// character (characters.hpp) is drawn once from the player's own ROM, exactly as the
// character-select podium draws it (shooting stance, machine gun, facing the camera),
// cropped and kept in a keyed memory bitmap; rows then stretch it with nearest sampling.
// Nothing here is shipped art: the pixels come from the imported ROM at run time.
#pragma once
#include <windows.h>
#include "stv/gsp/machine.hpp"
#include "stv/host/characters.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <vector>

namespace stv::host {

class LeaderboardSprites {
public:
    LeaderboardSprites() = default;
    LeaderboardSprites(const LeaderboardSprites&) = delete;
    LeaderboardSprites& operator=(const LeaderboardSprites&) = delete;
    ~LeaderboardSprites() { clear(); }

    void clear() {
        for (auto& s : sprites_) {
            if (s.dc) { SelectObject(s.dc, s.old); DeleteDC(s.dc); }
            if (s.bmp) DeleteObject(s.bmp);
            s = {};
        }
        built_revision_ = ~0ull;
    }

    // Draws character c fitted (aspect kept, bottom-aligned) into box. Builds the sprite
    // set on first use and again only when the machine's ROM image changes.
    void draw(HDC dc, const gsp::Machine& m, int c, RECT box) {
        if (!character::valid(c) || m.gfx.empty()) return;
        if (built_revision_ != m.static_revision || built_size_ != m.gfx.size()) build(m);
        const Sprite& s = sprites_[std::size_t(c)];
        if (!s.dc || s.w <= 0 || s.h <= 0) return;
        const int bw = box.right - box.left, bh = box.bottom - box.top;
        if (bw <= 0 || bh <= 0) return;
        // Integer scale when the box allows it (crisp pixels), else the largest fit.
        int dw = bw, dh = bw * s.h / s.w;
        if (dh > bh) { dh = bh; dw = bh * s.w / s.h; }
        const int k = std::min(bw / s.w, bh / s.h);
        if (k >= 1) { dw = s.w * k; dh = s.h * k; }
        const int dx = box.left + (bw - dw) / 2, dy = box.bottom - dh;
        const int mode = SetStretchBltMode(dc, COLORONCOLOR);
        GdiTransparentBlt(dc, dx, dy, dw, dh, s.dc, 0, 0, s.w, s.h, kKey);
        SetStretchBltMode(dc, mode);
    }

private:
    static constexpr COLORREF kKey = RGB(255, 0, 255);
    struct Sprite { HDC dc = nullptr; HBITMAP bmp = nullptr; HGDIOBJ old = nullptr; int w = 0, h = 0; };

    void build(const gsp::Machine& m) {
        clear();
        built_revision_ = m.static_revision;
        built_size_ = m.gfx.size();
        namespace chr = character;
        constexpr int W = 64, H = 80, kDir = 6;   // stored direction 6 faces the camera
        const int legs = chr::find_frame(1, kDir, 0) >= 0 ? chr::find_frame(1, kDir, 0) : chr::find_frame(0, kDir, 0);
        const int torso = chr::find_frame(2, kDir, 0);
        if (legs < 0 || torso < 0) return;
        const int X = W / 2, Y = H - 4 - chr::foot_row(m, kDir);
        constexpr std::uint32_t kClear = 0xff00ffu;   // canvas key (0x00RRGGBB)
        for (int c = 0; c < chr::kCount; ++c) {
            std::vector<std::uint32_t> canvas(std::size_t(W) * H, kClear);
            const auto pal = chr::palette(m, 0, c, 0);
            chr::draw_frame(m, c, pal, legs, canvas, W, H, X, Y, 1, false, false);
            chr::draw_frame(m, c, pal, torso, canvas, W, H, X, Y, 1, false);
            int l = W, t = H, r = -1, b = -1;
            for (int y = 0; y < H; ++y)
                for (int x = 0; x < W; ++x) {
                    auto& px = canvas[std::size_t(y) * W + std::size_t(x)];
                    if (px == kClear) continue;
                    if ((px & 0xffffffu) == kClear) px ^= 1u;   // a real magenta pixel must not key out
                    l = std::min(l, x); r = std::max(r, x); t = std::min(t, y); b = std::max(b, y);
                }
            if (r < l || b < t) continue;
            Sprite& s = sprites_[std::size_t(c)];
            s.w = r - l + 1;
            s.h = b - t + 1;
            BITMAPINFO bi{};
            bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            bi.bmiHeader.biWidth = s.w;
            bi.bmiHeader.biHeight = -s.h;
            bi.bmiHeader.biPlanes = 1;
            bi.bmiHeader.biBitCount = 32;
            void* bits = nullptr;
            s.dc = CreateCompatibleDC(nullptr);
            s.bmp = s.dc ? CreateDIBSection(s.dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0) : nullptr;
            if (!s.dc || !s.bmp || !bits) {
                if (s.dc) DeleteDC(s.dc);
                if (s.bmp) DeleteObject(s.bmp);
                s = {};
                continue;
            }
            s.old = SelectObject(s.dc, s.bmp);
            auto* out = static_cast<std::uint32_t*>(bits);
            for (int y = 0; y < s.h; ++y)
                for (int x = 0; x < s.w; ++x)
                    out[std::size_t(y) * std::size_t(s.w) + std::size_t(x)] = canvas[std::size_t(t + y) * W + std::size_t(l + x)];
            GdiFlush();
        }
    }

    std::array<Sprite, character::kCount> sprites_{};
    std::uint64_t built_revision_ = ~0ull;
    std::size_t built_size_ = 0;
};

}  // namespace stv::host
