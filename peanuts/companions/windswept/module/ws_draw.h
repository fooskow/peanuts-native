// SPDX-License-Identifier: GPL-3.0-or-later
// A small pixel-art canvas: the hub is drawn at the game's own pixel size and scaled up whole,
// so the game's sprites and fonts stay sharp.
#pragma once
#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

#include "ws_gm.h"

namespace ws {

struct Rgba { uint8_t r, g, b, a; };
inline Rgba Hex(uint32_t argb) { return {uint8_t(argb >> 16), uint8_t(argb >> 8), uint8_t(argb), uint8_t(argb >> 24)}; }

class Canvas {
public:
    int w, h;
    std::vector<uint8_t> px;
    Canvas(int w_, int h_) : w(w_), h(h_), px(size_t(w_) * h_ * 4, 0) {}

    void Blend(int x, int y, Rgba c) {
        if (x < 0 || y < 0 || x >= w || y >= h || c.a == 0) return;
        uint8_t* d = &px[(size_t(y) * w + x) * 4];
        if (c.a == 255) { d[0] = c.r; d[1] = c.g; d[2] = c.b; d[3] = 255; return; }
        const int a = c.a, ia = 255 - a;
        d[0] = uint8_t((c.r * a + d[0] * ia) / 255); d[1] = uint8_t((c.g * a + d[1] * ia) / 255);
        d[2] = uint8_t((c.b * a + d[2] * ia) / 255); d[3] = uint8_t(std::min(255, a + d[3] * ia / 255));
    }
    void Fill(int x, int y, int ww, int hh, Rgba c) {
        for (int j = std::max(0, y); j < std::min(h, y + hh); j++)
            for (int i = std::max(0, x); i < std::min(w, x + ww); i++) Blend(i, j, c);
    }
    // A pixel-art panel: 1 px outline, rounded by one pixel, a fill and a 1 px light top edge.
    void Panel(int x, int y, int ww, int hh, Rgba fill, Rgba line, Rgba light) {
        Fill(x + 1, y, ww - 2, 1, line); Fill(x + 1, y + hh - 1, ww - 2, 1, line);
        Fill(x, y + 1, 1, hh - 2, line); Fill(x + ww - 1, y + 1, 1, hh - 2, line);
        Fill(x + 1, y + 1, ww - 2, hh - 2, fill);
        Fill(x + 2, y + 1, ww - 4, 1, light);
    }
    // Draws an image at (x, y), optionally scaled by an integer, tinted (multiplied) and faded.
    void Draw(const Image& im, int x, int y, int scale = 1, Rgba tint = {255, 255, 255, 255}, bool flip = false) {
        if (!im.ok()) return;
        for (int j = 0; j < im.h; j++)
            for (int i = 0; i < im.w; i++) {
                const int si = flip ? im.w - 1 - i : i;
                const uint8_t* s = &im.px[(size_t(j) * im.w + si) * 4];
                if (!s[3]) continue;
                Rgba c{uint8_t(s[0] * tint.r / 255), uint8_t(s[1] * tint.g / 255), uint8_t(s[2] * tint.b / 255), uint8_t(s[3] * tint.a / 255)};
                for (int dy = 0; dy < scale; dy++)
                    for (int dx = 0; dx < scale; dx++) Blend(x + i * scale + dx, y + j * scale + dy, c);
            }
    }
    // Part of an image (sx, sy, sw, sh) at (x, y).
    void DrawPart(const Image& im, int sx, int sy, int sw, int sh, int x, int y, Rgba tint = {255, 255, 255, 255}) {
        if (!im.ok()) return;
        for (int j = 0; j < sh; j++)
            for (int i = 0; i < sw; i++) {
                const int u = sx + i, v = sy + j;
                if (u < 0 || v < 0 || u >= im.w || v >= im.h) continue;
                const uint8_t* s = &im.px[(size_t(v) * im.w + u) * 4];
                if (!s[3]) continue;
                Blend(x + i, y + j, {uint8_t(s[0] * tint.r / 255), uint8_t(s[1] * tint.g / 255), uint8_t(s[2] * tint.b / 255), uint8_t(s[3] * tint.a / 255)});
            }
    }
    // A pill: a rounded bar, 2 px corners.
    void Pill(int x, int y, int ww, int hh, Rgba fill, Rgba line) {
        Fill(x + 2, y, ww - 4, 1, line); Fill(x + 2, y + hh - 1, ww - 4, 1, line);
        Fill(x, y + 2, 1, hh - 4, line); Fill(x + ww - 1, y + 2, 1, hh - 4, line);
        Blend(x + 1, y + 1, line); Blend(x + ww - 2, y + 1, line); Blend(x + 1, y + hh - 2, line); Blend(x + ww - 2, y + hh - 2, line);
        Fill(x + 2, y + 1, ww - 4, hh - 2, fill); Fill(x + 1, y + 2, 1, hh - 4, fill); Fill(x + ww - 2, y + 2, 1, hh - 4, fill);
    }
    // A sprite as a flat silhouette (a missing collectible): every opaque pixel in one colour.
    void Silhouette(const Image& im, int x, int y, int scale, Rgba c) {
        if (!im.ok()) return;
        for (int j = 0; j < im.h; j++)
            for (int i = 0; i < im.w; i++) {
                const uint8_t* s = &im.px[(size_t(j) * im.w + i) * 4];
                if (s[3] < 128) continue;
                for (int dy = 0; dy < scale; dy++)
                    for (int dx = 0; dx < scale; dx++) Blend(x + i * scale + dx, y + j * scale + dy, c);
            }
    }
    // Text in one of the game's bitmap fonts, coloured; returns the width.
    int Text(const Font& f, const std::string& s, int x, int y, Rgba c, bool measure_only = false) {
        int pen = x;
        for (unsigned char ch : s) {
            auto it = f.glyphs.find(ch);
            if (it == f.glyphs.end()) { pen += f.line_h / 2; continue; }
            const Glyph& g = it->second;
            if (!measure_only)
                for (int j = 0; j < g.h; j++)
                    for (int i = 0; i < g.w; i++) {
                        const int sx = g.x + i, sy = g.y + j;
                        if (sx < 0 || sy < 0 || sx >= f.page.w || sy >= f.page.h) continue;
                        const uint8_t* p = &f.page.px[(size_t(sy) * f.page.w + sx) * 4];
                        if (!p[3]) continue;
                        Blend(pen + g.offset + i, y + j, {uint8_t(p[0] * c.r / 255), uint8_t(p[1] * c.g / 255), uint8_t(p[2] * c.b / 255), uint8_t(p[3] * c.a / 255)});
                    }
            pen += g.shift;
        }
        return pen - x;
    }
    int TextW(const Font& f, const std::string& s) { return Text(f, s, 0, 0, {0, 0, 0, 0}, true); }
    // Text in one flat colour: every glyph pixel that is mostly opaque (k: a whole-pixel scale).
    int Solid(const Font& f, const std::string& s, int x, int y, Rgba c, int k = 1) {
        int pen = x;
        for (unsigned char ch : s) {
            auto it = f.glyphs.find(ch);
            if (it == f.glyphs.end()) { pen += f.line_h / 2; continue; }
            const Glyph& g = it->second;
            for (int j = 0; j < g.h; j++)
                for (int i = 0; i < g.w; i++) {
                    const int sx = g.x + i, sy = g.y + j;
                    if (sx < 0 || sy < 0 || sx >= f.page.w || sy >= f.page.h) continue;
                    const uint8_t* p = &f.page.px[(size_t(sy) * f.page.w + sx) * 4];
                    if (p[3] >= 128 && (p[0] + p[1] + p[2]) > 3 * 96)
                        for (int dy = 0; dy < k; dy++)
                            for (int dx = 0; dx < k; dx++) Blend(pen + (g.offset + i) * k + dx, y + j * k + dy, c);
                }
            pen += g.shift * k;
        }
        return pen - x;
    }
    // A big heading: the font at scale k in one colour, with a 1 px outline and a drop shadow.
    void Big(const Font& f, const std::string& s, int x, int y, int k, Rgba fill, Rgba outline) {
        for (int dy = -1; dy <= 2; dy++)
            for (int dx = -1; dx <= 1; dx++)
                if (dx || dy) Solid(f, s, x + dx, y + dy, outline, k);
        Solid(f, s, x, y, fill, k);
    }
    // A heading the way the game's title cards draw it: the font's own colours over a 1 px outline.
    void Heading(const Font& f, const std::string& s, int x, int y, Rgba outline) {
        for (int dy = -1; dy <= 1; dy++)
            for (int dx = -1; dx <= 1; dx++)
                if (dx || dy) Silhouetted(f, s, x + dx, y + dy, outline);
        Text(f, s, x, y, {255, 255, 255, 255});
    }
    void Silhouetted(const Font& f, const std::string& s, int x, int y, Rgba c) {
        int pen = x;
        for (unsigned char ch : s) {
            auto it = f.glyphs.find(ch);
            if (it == f.glyphs.end()) { pen += f.line_h / 2; continue; }
            const Glyph& g = it->second;
            for (int j = 0; j < g.h; j++)
                for (int i = 0; i < g.w; i++) {
                    const int sx = g.x + i, sy = g.y + j;
                    if (sx < 0 || sy < 0 || sx >= f.page.w || sy >= f.page.h) continue;
                    if (f.page.px[(size_t(sy) * f.page.w + sx) * 4 + 3] >= 128) Blend(pen + g.offset + i, y + j, c);
                }
            pen += g.shift;
        }
    }
    void Gradient(Rgba top, Rgba bottom) {
        for (int y = 0; y < h; y++) {
            const int t = h > 1 ? y * 255 / (h - 1) : 0;
            Rgba c{uint8_t((top.r * (255 - t) + bottom.r * t) / 255), uint8_t((top.g * (255 - t) + bottom.g * t) / 255),
                   uint8_t((top.b * (255 - t) + bottom.b * t) / 255), 255};
            Fill(0, y, w, 1, c);
        }
    }
    void TextShadow(const Font& f, const std::string& s, int x, int y, Rgba c, Rgba shadow) {
        Text(f, s, x + 1, y + 1, shadow); Text(f, s, x, y, c);
    }
    // Nearest-neighbour upscale into a w*k x h*k RGBA buffer (opaque unless keep_alpha).
    std::vector<uint8_t> Scaled(int k, bool keep_alpha = false) const {
        std::vector<uint8_t> out(size_t(w) * k * h * k * 4);
        for (int y = 0; y < h * k; y++) {
            const uint8_t* srow = &px[size_t(y / k) * w * 4];
            uint8_t* d = &out[size_t(y) * w * k * 4];
            for (int x = 0; x < w * k; x++) { const uint8_t* s = srow + (x / k) * 4; d[0] = s[0]; d[1] = s[1]; d[2] = s[2]; d[3] = keep_alpha ? s[3] : 255; d += 4; }
        }
        return out;
    }
};

} // namespace ws
