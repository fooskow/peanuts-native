// SPDX-License-Identifier: GPL-3.0-or-later
// The map's renderer: a small CPU rasterizer for one planet's mesh (smg_j3d.h). Perspective-correct texturing from a mip chain chosen per triangle
// (bilinear within it), Gouraud lighting from one light, vertex colours, alpha-tested cut-outs, translucent batches blended last, a depth buffer.
// Drawn only when the camera moves (the module asks for a frame at most every 100 ms while it does), at about 0.8 of the panel's size.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <vector>

#include "smg_j3d.h"
#include "smg_tex.h"

namespace smg {

struct V3 { float x = 0, y = 0, z = 0; };
inline V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline V3 operator*(V3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
inline float Dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline V3 Cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
inline float Len(V3 a) { return std::sqrt(Dot(a, a)); }
inline V3 Norm(V3 a, V3 fallback = {0, 1, 0}) { const float l = Len(a); return l > 1e-6f ? a * (1.f / l) : fallback; }

struct Camera {
    V3 eye, fwd{0, 0, -1}, up{0, 1, 0}, right{1, 0, 0};
    float tan_half = 0.4f;   // tan(vertical fov / 2)
    // looking from eye at target, with up as near to `up_hint` as the view allows
    static Camera Look(V3 eye, V3 target, V3 up_hint, float fov_deg) {
        Camera c; c.eye = eye; c.fwd = Norm(target - eye, {0, 0, -1});
        c.right = Norm(Cross(c.fwd, up_hint), Norm(Cross(c.fwd, V3{0, 0, 1}), {1, 0, 0}));
        c.up = Cross(c.right, c.fwd);
        c.tan_half = std::tan(fov_deg * 3.14159265f / 360.f);
        return c;
    }
};

// A mesh made ready to draw: its textures' mip chains
struct DrawMesh {
    Mesh mesh;
    std::vector<std::vector<Image>> mips;   // per texture: level 0 (as decoded), 1, 2, ... down to 1 x 1
    j3d::M34 world{};
    void Prepare() {
        mips.clear();
        for (const Image& t : mesh.textures) {
            std::vector<Image> chain{t};
            while (chain.back().w > 1 || chain.back().h > 1) chain.push_back(Resize(chain.back(), std::max(1, chain.back().w / 2), std::max(1, chain.back().h / 2)));
            mips.push_back(std::move(chain));
        }
    }
};

struct Frame {
    int w = 0, h = 0;
    std::vector<uint8_t> px;    // RGBA, straight alpha; untouched pixels stay transparent
    std::vector<float> depth;   // view-space z of what is drawn (1e30: nothing)
    Frame(int w_, int h_) : w(w_), h(h_), px(size_t(w_) * h_ * 4, 0), depth(size_t(w_) * h_, 1e30f) {}
};

namespace raster_detail {
struct SV { float sx, sy, iz, uoz, voz, r, g, b, a; };   // screen x/y, 1/z, u/z, v/z, lit colour (linear 0..1, premultiplied by nothing)
inline float Wrap(float t, int mode) {
    if (mode == 1) return t - std::floor(t);
    if (mode == 2) { const float f = t - 2 * std::floor(t * 0.5f); return f > 1 ? 2 - f : f; }
    return std::clamp(t, 0.f, 1.f);
}
inline void Sample(const Image& im, float u, float v, int wrap, float out[4]) {
    const float x = Wrap(u, wrap & 3) * im.w - 0.5f, y = Wrap(v, wrap >> 2) * im.h - 0.5f;
    const int x0 = int(std::floor(x)), y0 = int(std::floor(y)); const float fx = x - x0, fy = y - y0;
    auto fetch = [&](int xx, int yy) {
        if ((wrap & 3) == 0) xx = std::clamp(xx, 0, im.w - 1); else xx = ((xx % im.w) + im.w) % im.w;
        if ((wrap >> 2) == 0) yy = std::clamp(yy, 0, im.h - 1); else yy = ((yy % im.h) + im.h) % im.h;
        return &im.px[(size_t(yy) * im.w + xx) * 4];
    };
    const uint8_t *a = fetch(x0, y0), *b = fetch(x0 + 1, y0), *c = fetch(x0, y0 + 1), *d = fetch(x0 + 1, y0 + 1);
    for (int k = 0; k < 4; k++) out[k] = ((a[k] * (1 - fx) + b[k] * fx) * (1 - fy) + (c[k] * (1 - fx) + d[k] * fx) * fy) * (1.f / 255.f);
}
}  // namespace raster_detail

// Draws a mesh. `light` points toward the light (world space); `ambient` lifts the unlit side.
inline void Draw(Frame& f, const DrawMesh& dm, const Camera& cam, V3 light, float ambient = 0.5f) {
    using namespace raster_detail;
    const Mesh& m = dm.mesh;
    const float half_w = f.w * 0.5f, half_h = f.h * 0.5f, focal = half_h / cam.tan_half;
    const float near_z = 1.f;
    std::vector<SV> sv(m.v.size());
    std::vector<uint8_t> ok(m.v.size());
    const j3d::M34& W = dm.world;
    // normals: the world matrix's rotation (scale is uniform or close to it on placed planets)
    for (size_t i = 0; i < m.v.size(); i++) {
        const Vtx& v = m.v[i];
        const V3 p{W.m[0] * v.x + W.m[1] * v.y + W.m[2] * v.z + W.m[3], W.m[4] * v.x + W.m[5] * v.y + W.m[6] * v.z + W.m[7], W.m[8] * v.x + W.m[9] * v.y + W.m[10] * v.z + W.m[11]};
        const V3 n = Norm({W.m[0] * v.nx + W.m[1] * v.ny + W.m[2] * v.nz, W.m[4] * v.nx + W.m[5] * v.ny + W.m[6] * v.nz, W.m[8] * v.nx + W.m[9] * v.ny + W.m[10] * v.nz});
        const V3 d = p - cam.eye;
        const float z = Dot(d, cam.fwd);
        if (z < near_z) { ok[i] = 0; continue; }
        ok[i] = 1;
        const float iz = 1.f / z;
        SV& s = sv[i];
        s.sx = half_w + Dot(d, cam.right) * focal * iz; s.sy = half_h - Dot(d, cam.up) * focal * iz;
        s.iz = iz; s.uoz = v.u * iz; s.voz = v.v * iz;
        const float lit = ambient + (1 - ambient) * std::max(0.f, Dot(n, light));
        s.r = v.r / 255.f * lit; s.g = v.g / 255.f * lit; s.b = v.b / 255.f * lit; s.a = v.a / 255.f;
    }
    for (int pass = 0; pass < 2; pass++)
    for (const Batch& b : m.batches) {
        if (b.translucent != (pass == 1)) continue;
        const std::vector<Image>* chain = b.texture >= 0 && size_t(b.texture) < dm.mips.size() ? &dm.mips[b.texture] : nullptr;
        const int wrap = b.texture >= 0 && size_t(b.texture) < m.wrap.size() ? m.wrap[b.texture] : 5;
        for (uint32_t t = b.first; t + 2 < b.first + b.count; t += 3) {
            const uint32_t i0 = m.idx[t], i1 = m.idx[t + 1], i2 = m.idx[t + 2];
            if (!ok[i0] || !ok[i1] || !ok[i2]) continue;
            const SV &a = sv[i0], &c1 = sv[i1], &c2 = sv[i2];
            const float area = (c1.sx - a.sx) * (c2.sy - a.sy) - (c2.sx - a.sx) * (c1.sy - a.sy);
            if (std::fabs(area) < 1e-3f) continue;
            if (b.cull_back && area > 0) continue;   // counter-clockwise fronts, with y down on screen: a front face has a negative area
            const int x0 = std::max(0, int(std::floor(std::min({a.sx, c1.sx, c2.sx})))), x1 = std::min(f.w - 1, int(std::ceil(std::max({a.sx, c1.sx, c2.sx}))));
            const int y0 = std::max(0, int(std::floor(std::min({a.sy, c1.sy, c2.sy})))), y1 = std::min(f.h - 1, int(std::ceil(std::max({a.sy, c1.sy, c2.sy}))));
            if (x0 > x1 || y0 > y1) continue;
            // the mip level: texels per pixel over the triangle
            const Image* tex = nullptr;
            if (chain && !chain->empty()) {
                const Image& base = (*chain)[0];
                const float u0 = a.uoz / a.iz, v0 = a.voz / a.iz, u1 = c1.uoz / c1.iz, v1 = c1.voz / c1.iz, u2 = c2.uoz / c2.iz, v2 = c2.voz / c2.iz;
                const float tarea = std::fabs((u1 - u0) * (v2 - v0) - (u2 - u0) * (v1 - v0)) * base.w * base.h;
                const float ratio = tarea / std::fabs(area);
                int lvl = ratio > 1 ? int(0.5f * std::log2(ratio)) : 0;
                lvl = std::clamp(lvl, 0, int(chain->size()) - 1);
                tex = &(*chain)[lvl];
            }
            const float inv = 1.f / area;
            for (int y = y0; y <= y1; y++) {
                const float py = y + 0.5f;
                for (int x = x0; x <= x1; x++) {
                    const float px = x + 0.5f;
                    float w0 = (c1.sx - px) * (c2.sy - py) - (c2.sx - px) * (c1.sy - py);
                    float w1 = (c2.sx - px) * (a.sy - py) - (a.sx - px) * (c2.sy - py);
                    float w2 = (a.sx - px) * (c1.sy - py) - (c1.sx - px) * (a.sy - py);
                    w0 *= inv; w1 *= inv; w2 *= inv;
                    if (w0 < 0 || w1 < 0 || w2 < 0) continue;
                    const float iz = w0 * a.iz + w1 * c1.iz + w2 * c2.iz;
                    const float z = 1.f / iz;
                    const size_t o = size_t(y) * f.w + x;
                    if (z >= f.depth[o]) continue;
                    float col[4] = {w0 * a.r + w1 * c1.r + w2 * c2.r, w0 * a.g + w1 * c1.g + w2 * c2.g, w0 * a.b + w1 * c1.b + w2 * c2.b, w0 * a.a + w1 * c1.a + w2 * c2.a};
                    if (tex) {
                        float t4[4];
                        Sample(*tex, (w0 * a.uoz + w1 * c1.uoz + w2 * c2.uoz) * z, (w0 * a.voz + w1 * c1.voz + w2 * c2.voz) * z, wrap, t4);
                        if (b.alpha_test && t4[3] < 0.5f) continue;
                        col[0] *= t4[0]; col[1] *= t4[1]; col[2] *= t4[2]; col[3] *= t4[3];
                    }
                    uint8_t* d = &f.px[o * 4];
                    if (pass == 1) {
                        const float al = std::clamp(col[3], 0.f, 1.f), da = d[3] / 255.f, oa = al + da * (1 - al);
                        if (oa <= 0) continue;
                        for (int k = 0; k < 3; k++) d[k] = uint8_t(std::clamp((col[k] * al + d[k] / 255.f * da * (1 - al)) / oa, 0.f, 1.f) * 255.f + 0.5f);
                        d[3] = uint8_t(oa * 255.f + 0.5f);
                    } else {
                        for (int k = 0; k < 3; k++) d[k] = uint8_t(std::clamp(col[k], 0.f, 1.f) * 255.f + 0.5f);
                        d[3] = 255;
                        f.depth[o] = z;
                    }
                }
            }
        }
    }
}

// where a world point lands on the frame (false: behind the camera); z: its view depth
inline bool Project(const Frame& f, const Camera& cam, V3 p, float& sx, float& sy, float& z) {
    const V3 d = p - cam.eye; z = Dot(d, cam.fwd);
    if (z < 1) return false;
    const float focal = f.h * 0.5f / cam.tan_half;
    sx = f.w * 0.5f + Dot(d, cam.right) * focal / z; sy = f.h * 0.5f - Dot(d, cam.up) * focal / z;
    return true;
}

}  // namespace smg
