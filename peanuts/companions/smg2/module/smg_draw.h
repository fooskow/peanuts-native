// SPDX-License-Identifier: GPL-3.0-or-later
// The companion's canvas: RGBA8, straight alpha. Shapes are anti-aliased by 4x4 supersampling of their own coverage; text is the game's
// bitmap fonts (smg_fmt.h), scaled with bilinear filtering. Everything is drawn once per change of state, never per frame.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#include "smg_fmt.h"

namespace smg {

struct Rgba { uint8_t r, g, b, a; };
inline Rgba Hex(uint32_t argb) { return {uint8_t(argb >> 16), uint8_t(argb >> 8), uint8_t(argb), uint8_t(argb >> 24)}; }
inline Rgba Mix(Rgba a, Rgba b, float t) {
    t = std::clamp(t, 0.f, 1.f);
    return {uint8_t(a.r + (b.r - a.r) * t), uint8_t(a.g + (b.g - a.g) * t), uint8_t(a.b + (b.b - a.b) * t), uint8_t(a.a + (b.a - a.a) * t)};
}

class Canvas {
public:
    int w, h;
    std::vector<uint8_t> px;
    Canvas(int w_, int h_) : w(w_), h(h_), px(size_t(w_) * h_ * 4, 0) {}

    void Blend(int x, int y, Rgba c, float cover = 1.f) {
        if (x < 0 || y < 0 || x >= w || y >= h) return;
        const int a = int(c.a * std::clamp(cover, 0.f, 1.f) + .5f);
        if (a <= 0) return;
        uint8_t* d = &px[(size_t(y) * w + x) * 4];
        if (a >= 255) { d[0] = c.r; d[1] = c.g; d[2] = c.b; d[3] = 255; return; }
        const int da = d[3], oa = a + da * (255 - a) / 255;
        if (oa <= 0) return;
        d[0] = uint8_t((c.r * a + d[0] * da * (255 - a) / 255) / oa);
        d[1] = uint8_t((c.g * a + d[1] * da * (255 - a) / 255) / oa);
        d[2] = uint8_t((c.b * a + d[2] * da * (255 - a) / 255) / oa);
        d[3] = uint8_t(oa);
    }
    void Fill(int x, int y, int ww, int hh, Rgba c) {
        for (int j = std::max(0, y); j < std::min(h, y + hh); j++)
            for (int i = std::max(0, x); i < std::min(w, x + ww); i++) Blend(i, j, c);
    }
    // a shape given by its inside test, anti-aliased (4x4 samples a pixel) over its bounding box
    // `convex`: a pixel whose four corners agree is wholly in or out (true of circles, rings and rounded boxes at these sizes): only the edge's pixels are sampled
    template <class Inside> void Shape(float x0, float y0, float x1, float y1, Rgba c, Inside inside, bool convex = false) {
        const int ix0 = std::max(0, int(std::floor(x0))), iy0 = std::max(0, int(std::floor(y0)));
        const int ix1 = std::min(w - 1, int(std::ceil(x1))), iy1 = std::min(h - 1, int(std::ceil(y1)));
        for (int y = iy0; y <= iy1; y++)
            for (int x = ix0; x <= ix1; x++) {
                if (convex) {
                    const int k = inside(float(x), float(y)) + inside(x + 1.f, float(y)) + inside(float(x), y + 1.f) + inside(x + 1.f, y + 1.f);
                    if (k == 4) { Blend(x, y, c); continue; }
                    if (k == 0) continue;
                }
                int n = 0;
                for (int sy = 0; sy < 4; sy++) for (int sx = 0; sx < 4; sx++) n += inside(x + (sx + .5f) / 4, y + (sy + .5f) / 4);
                if (n) Blend(x, y, c, n / 16.f);
            }
    }
    void Circle(float cx, float cy, float r, Rgba c) {
        Shape(cx - r, cy - r, cx + r, cy + r, c, [=](float x, float y) { return (x - cx) * (x - cx) + (y - cy) * (y - cy) <= r * r; }, r > 3);
    }
    void Ring(float cx, float cy, float r, float t, Rgba c) {
        const float ri = r - t;
        Shape(cx - r, cy - r, cx + r, cy + r, c, [=](float x, float y) { const float d = (x - cx) * (x - cx) + (y - cy) * (y - cy); return d <= r * r && d >= ri * ri; }, t >= 1.5f);
    }
    void RoundRect(float x, float y, float ww, float hh, float r, Rgba c) {
        Shape(x, y, x + ww, y + hh, c, [=](float px_, float py_) {
            const float qx = std::max(std::max(x + r - px_, px_ - (x + ww - r)), 0.f), qy = std::max(std::max(y + r - py_, py_ - (y + hh - r)), 0.f);
            return px_ >= x && py_ >= y && px_ <= x + ww && py_ <= y + hh && qx * qx + qy * qy <= r * r;
        }, true);
    }
    void RoundFrame(float x, float y, float ww, float hh, float r, float t, Rgba c) {
        Shape(x, y, x + ww, y + hh, c, [=](float px_, float py_) {
            const auto in = [&](float ox, float oy, float ow, float oh, float rr) {
                const float qx = std::max(std::max(ox + rr - px_, px_ - (ox + ow - rr)), 0.f), qy = std::max(std::max(oy + rr - py_, py_ - (oy + oh - rr)), 0.f);
                return px_ >= ox && py_ >= oy && px_ <= ox + ow && py_ <= oy + oh && qx * qx + qy * qy <= rr * rr;
            };
            return in(x, y, ww, hh, r) && !in(x + t, y + t, ww - 2 * t, hh - 2 * t, std::max(0.f, r - t));
        }, t >= 1.5f);
    }
    // a five-pointed star (the Power Star's outline), point up; inner radius ri
    static bool InStar(float x, float y, float cx, float cy, float r, float ri) {
        float px_[10], py_[10];
        for (int k = 0; k < 10; k++) {
            const float a = -1.5707963f + k * 0.62831853f, rr = k % 2 ? ri : r;
            px_[k] = cx + std::cos(a) * rr; py_[k] = cy + std::sin(a) * rr;
        }
        bool in = false;
        for (int i = 0, j = 9; i < 10; j = i++)
            if (((py_[i] > y) != (py_[j] > y)) && (x < (px_[j] - px_[i]) * (y - py_[i]) / (py_[j] - py_[i]) + px_[i])) in = !in;
        return in;
    }
    void Star(float cx, float cy, float r, Rgba c, float inner = 0.48f) {
        Shape(cx - r, cy - r, cx + r, cy + r, c, [=](float x, float y) { return InStar(x, y, cx, cy, r, r * inner); });
    }
    // a vertical gradient over the whole canvas
    void Gradient(Rgba top, Rgba bottom) {
        for (int y = 0; y < h; y++) { const Rgba c = Mix(top, bottom, float(y) / float(h - 1)); for (int x = 0; x < w; x++) { uint8_t* d = &px[(size_t(y) * w + x) * 4]; d[0] = c.r; d[1] = c.g; d[2] = c.b; d[3] = 255; } }
    }
    // a soft glow: a radial falloff added over what is there
    void Glow(float cx, float cy, float r, Rgba c) {
        const int x0 = std::max(0, int(cx - r)), x1 = std::min(w - 1, int(cx + r)), y0 = std::max(0, int(cy - r)), y1 = std::min(h - 1, int(cy + r));
        for (int y = y0; y <= y1; y++) for (int x = x0; x <= x1; x++) {
            const float d = std::sqrt((x - cx) * (x - cx) + (y - cy) * (y - cy)) / r;
            if (d < 1) Blend(x, y, c, (1 - d) * (1 - d));
        }
    }

    // an image (RGBA, straight alpha) into the box x, y, ww x hh, bilinear (area-averaged when shrinking: pre-size big ones with Resize); `alpha`
    // scales its opacity, `gray` takes its colour out (a star not yet got), `tint` multiplies it
    template <class Img> void Picture(const Img& im, float x, float y, float ww, float hh, float alpha = 1.f, bool gray = false, Rgba tint = {255, 255, 255, 255}) {
        if (im.w <= 0 || im.h <= 0 || ww <= 0 || hh <= 0) return;
        const int x0 = std::max(0, int(std::floor(x))), y0 = std::max(0, int(std::floor(y))), x1 = std::min(w, int(std::ceil(x + ww))), y1 = std::min(h, int(std::ceil(y + hh)));
        const float sx = im.w / ww, sy = im.h / hh;
        for (int py = y0; py < y1; py++) for (int px_ = x0; px_ < x1; px_++) {
            const float u = (px_ + .5f - x) * sx - .5f, v = (py + .5f - y) * sy - .5f;
            const int u0 = int(std::floor(u)), v0 = int(std::floor(v)); const float fu = u - u0, fv = v - v0;
            float acc[4] = {0, 0, 0, 0}, cov = 0;
            for (int k = 0; k < 4; k++) {
                const int uu = std::clamp(u0 + (k & 1), 0, im.w - 1), vv = std::clamp(v0 + (k >> 1), 0, im.h - 1);
                const float wt = ((k & 1) ? fu : 1 - fu) * ((k >> 1) ? fv : 1 - fv);
                const uint8_t* t = &im.px[(size_t(vv) * im.w + uu) * 4]; const float a = t[3] / 255.f * wt;
                acc[0] += t[0] * a; acc[1] += t[1] * a; acc[2] += t[2] * a; cov += a;
            }
            const float ex = (px_ + .5f < x || px_ + .5f > x + ww || py + .5f < y || py + .5f > y + hh) ? 0.5f : 1.f;   // the box's edge pixels at half
            if (cov <= 0.002f) continue;
            float r = acc[0] / cov, g = acc[1] / cov, b = acc[2] / cov;
            if (gray) { const float l = 0.3f * r + 0.59f * g + 0.11f * b; r = g = b = l; }
            Blend(px_, py, {uint8_t(r * tint.r / 255.f), uint8_t(g * tint.g / 255.f), uint8_t(b * tint.b / 255.f), uint8_t(255 * alpha * tint.a / 255.f)}, cov * ex);
        }
    }

    // ---- text in the game's fonts ----
    // width in canvas pixels of `s` at `scale`
    static float TextWidth(Font& f, const std::u16string& s, float scale) {
        float wsum = 0; for (char16_t c : s) wsum += f.Get(c).advance; return wsum * scale;
    }
    // draws `s` with its baseline at y, starting at x. IA4 fonts keep their own intensity (white fill, dark outline) tinted by `c`; I4 fonts take `c`
    float Text(Font& f, const std::u16string& s, float x, float y, float scale, Rgba c, float shadow = 0) {
        if (!f.ok()) return x;
        if (shadow > 0) Text(f, s, x + shadow, y + shadow, scale, {0, 0, 16, uint8_t(c.a * 0.55f)}, 0);
        for (char16_t ch : s) {
            const Glyph g = f.Get(ch);
            if (g.sheet >= 0 && g.width) Glyph1(f, g, x + g.left * scale, y - f.baseline() * scale, scale, c);
            x += g.advance * scale;
        }
        return x;
    }
    // text fitted: centred on cx (or left at x when !center), scaled down to fit max_w
    float TextFit(Font& f, const std::u16string& s, float x, float y, float scale, float max_w, Rgba c, bool center, float shadow = 0) {
        float tw = TextWidth(f, s, scale);
        if (tw > max_w && tw > 0) { scale *= max_w / tw; tw = max_w; }
        return Text(f, s, center ? x - tw / 2 : x, y, scale, c, shadow);
    }

private:
    void Glyph1(Font& f, const Glyph& g, float ox, float oy, float scale, Rgba c) {
        const int gw = g.width, gh = f.cell_h();
        const int dx0 = int(std::floor(ox)), dy0 = int(std::floor(oy)), dx1 = int(std::ceil(ox + gw * scale)), dy1 = int(std::ceil(oy + gh * scale));
        const bool ia = f.format() == 2, col = f.color();
        for (int y = std::max(0, dy0); y < std::min(h, dy1); y++)
            for (int x = std::max(0, dx0); x < std::min(w, dx1); x++) {
                // area-weighted sample of the glyph cell under this pixel (2x2 bilinear taps)
                float acc_a = 0, acc_i = 0, acc_c[3] = {0, 0, 0};
                for (int sy = 0; sy < 2; sy++) for (int sx = 0; sx < 2; sx++) {
                    const float u = ((x + (sx + .5f) / 2) - ox) / scale - .5f, v = ((y + (sy + .5f) / 2) - oy) / scale - .5f;
                    const int u0 = int(std::floor(u)), v0 = int(std::floor(v)); const float fu = u - u0, fv = v - v0;
                    float a = 0, in = 0, cc[3] = {0, 0, 0};
                    for (int k = 0; k < 4; k++) {
                        const int uu = u0 + (k & 1), vv = v0 + (k >> 1);
                        const float wgt = ((k & 1) ? fu : 1 - fu) * ((k >> 1) ? fv : 1 - fv);
                        if (uu < 0 || vv < 0 || uu >= gw || vv >= gh) continue;
                        const int tx = g.cx + uu, ty = g.cy + vv;
                        if (tx >= f.sheet_w() || ty >= f.sheet_h()) continue;
                        const float ta = f.Alpha(g.sheet, tx, ty) / 255.f;
                        a += ta * wgt; in += ta * wgt * (f.Inten(g.sheet, tx, ty) / 255.f);
                        if (col) { const uint8_t* rgb = f.Rgb(g.sheet, tx, ty); for (int k2 = 0; k2 < 3; k2++) cc[k2] += ta * wgt * rgb[k2]; }
                    }
                    acc_a += a; acc_i += in; for (int k2 = 0; k2 < 3; k2++) acc_c[k2] += cc[k2];
                }
                acc_a /= 4; acc_i /= 4;
                if (acc_a <= 0.004f) continue;
                if (col) {   // a colour font: its own colours, tinted by c
                    const float k4 = 1.f / (acc_a * 4);
                    Blend(x, y, {uint8_t(std::min(255.f, acc_c[0] * k4 * c.r / 255.f)), uint8_t(std::min(255.f, acc_c[1] * k4 * c.g / 255.f)), uint8_t(std::min(255.f, acc_c[2] * k4 * c.b / 255.f)), c.a}, acc_a);
                    continue;
                }
                const float inten = ia && acc_a > 0 ? acc_i / acc_a : 1.f;
                Blend(x, y, {uint8_t(c.r * inten), uint8_t(c.g * inten), uint8_t(c.b * inten), c.a}, acc_a);
            }
    }
};

} // namespace smg
