// SPDX-License-Identifier: GPL-3.0-or-later
// The game's textures, read from the player's own RomFS at run time: GX texels (TPL in the layouts, BTI in the models; the Switch release stores both
// headers little-endian) and the release's high-resolution replacements (data/texture_replace/*.hix + *.har: an index of 64-bit keys to PNG files packed in
// the .har). Nothing of the game is in this source or in the package.
#pragma once
#include <zlib.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstdint>
#include <cstring>
#include <vector>

#include "smg_fmt.h"

namespace smg {

struct Image {
    int w = 0, h = 0;
    std::vector<uint8_t> px;   // RGBA8, straight alpha
    bool ok() const { return w > 0 && h > 0 && px.size() == size_t(w) * h * 4; }
    const uint8_t* at(int x, int y) const { return &px[(size_t(y) * w + x) * 4]; }
};

// ---- GX texels ----------------------------------------------------------------------------------
// GX formats: 0 I4, 1 I8, 2 IA4, 3 IA8, 4 RGB565, 5 RGB5A3, 6 RGBA8, 14 CMPR. The Switch release keeps the Wii's tiling and the texels' bit layout, with
// each 16-bit texel stored little-endian (`le16`, which is what this release does: checked against every layout icon of the stationed archive, whose
// big-endian reading is noise).
inline size_t GxSize(int fmt, int w, int h) {
    auto r = [](int v, int a) { return (v + a - 1) / a * a; };
    switch (fmt) {
    case 0: return size_t(r(w, 8)) * r(h, 8) / 2;
    case 1: case 2: return size_t(r(w, 8)) * r(h, 4);
    case 3: case 4: case 5: return size_t(r(w, 4)) * r(h, 4) * 2;
    case 6: return size_t(r(w, 4)) * r(h, 4) * 4;
    case 14: return size_t(r(w, 8)) * r(h, 8) / 2;
    default: return 0;
    }
}

inline Image GxDecode(const uint8_t* d, size_t n, int fmt, int w, int h, bool le16 = true) {
    Image im;
    if (w <= 0 || h <= 0 || w > 4096 || h > 4096 || GxSize(fmt, w, h) == 0 || GxSize(fmt, w, h) > n) return im;
    im.w = w; im.h = h; im.px.assign(size_t(w) * h * 4, 0);
    auto put = [&](int x, int y, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
        if (x >= w || y >= h) return;
        uint8_t* p = &im.px[(size_t(y) * w + x) * 4]; p[0] = r; p[1] = g; p[2] = b; p[3] = a;
    };
    auto u16 = [&](const uint8_t* p) -> uint16_t { return le16 ? uint16_t(p[0] | p[1] << 8) : uint16_t(p[0] << 8 | p[1]); };
    auto c565 = [](uint16_t v, uint8_t* o) { o[0] = uint8_t((v >> 11 & 31) * 255 / 31); o[1] = uint8_t((v >> 5 & 63) * 255 / 63); o[2] = uint8_t((v & 31) * 255 / 31); };
    size_t o = 0;
    switch (fmt) {
    case 0:
        for (int by = 0; by < h; by += 8) for (int bx = 0; bx < w; bx += 8) for (int y = 0; y < 8; y++) for (int x = 0; x < 8; x += 2) {
            const uint8_t v = d[o++]; const uint8_t a = uint8_t((v >> 4) * 17), b = uint8_t((v & 15) * 17);
            put(bx + x, by + y, a, a, a, a); put(bx + x + 1, by + y, b, b, b, b);
        }
        break;
    case 1:
        for (int by = 0; by < h; by += 4) for (int bx = 0; bx < w; bx += 8) for (int y = 0; y < 4; y++) for (int x = 0; x < 8; x++) {
            const uint8_t v = d[o++]; put(bx + x, by + y, v, v, v, v);
        }
        break;
    case 2:
        for (int by = 0; by < h; by += 4) for (int bx = 0; bx < w; bx += 8) for (int y = 0; y < 4; y++) for (int x = 0; x < 8; x++) {
            const uint8_t v = d[o++]; const uint8_t i = uint8_t((v & 15) * 17); put(bx + x, by + y, i, i, i, uint8_t((v >> 4) * 17));
        }
        break;
    case 3:
        for (int by = 0; by < h; by += 4) for (int bx = 0; bx < w; bx += 4) for (int y = 0; y < 4; y++) for (int x = 0; x < 4; x++) {
            const uint16_t v = u16(d + o); o += 2; const uint8_t i = uint8_t(v & 255); put(bx + x, by + y, i, i, i, uint8_t(v >> 8));
        }
        break;
    case 4:
        for (int by = 0; by < h; by += 4) for (int bx = 0; bx < w; bx += 4) for (int y = 0; y < 4; y++) for (int x = 0; x < 4; x++) {
            uint8_t c[3]; c565(u16(d + o), c); o += 2; put(bx + x, by + y, c[0], c[1], c[2], 255);
        }
        break;
    case 5:
        for (int by = 0; by < h; by += 4) for (int bx = 0; bx < w; bx += 4) for (int y = 0; y < 4; y++) for (int x = 0; x < 4; x++) {
            const uint16_t v = u16(d + o); o += 2;
            if (v & 0x8000) put(bx + x, by + y, uint8_t((v >> 10 & 31) * 255 / 31), uint8_t((v >> 5 & 31) * 255 / 31), uint8_t((v & 31) * 255 / 31), 255);
            else put(bx + x, by + y, uint8_t((v >> 8 & 15) * 17), uint8_t((v >> 4 & 15) * 17), uint8_t((v & 15) * 17), uint8_t((v >> 12 & 7) * 255 / 7));
        }
        break;
    case 6:
        for (int by = 0; by < h; by += 4) for (int bx = 0; bx < w; bx += 4) {
            const uint8_t* ar = d + o; const uint8_t* gb = d + o + 32; o += 64;
            for (int i = 0; i < 16; i++) {
                const uint16_t a_r = u16(ar + i * 2), g_b = u16(gb + i * 2);
                put(bx + i % 4, by + i / 4, uint8_t(a_r & 255), uint8_t(g_b >> 8), uint8_t(g_b & 255), uint8_t(a_r >> 8));
            }
        }
        break;
    case 14:
        for (int by = 0; by < h; by += 8) for (int bx = 0; bx < w; bx += 8) for (int sb = 0; sb < 4; sb++) {
            const uint8_t* s = d + o; o += 8;
            const uint16_t c0 = u16(s), c1 = u16(s + 2);
            uint8_t pal[4][4]; c565(c0, pal[0]); c565(c1, pal[1]); pal[0][3] = pal[1][3] = 255;
            for (int k = 0; k < 3; k++) {
                if (c0 > c1) { pal[2][k] = uint8_t((2 * pal[0][k] + pal[1][k]) / 3); pal[3][k] = uint8_t((pal[0][k] + 2 * pal[1][k]) / 3); }
                else { pal[2][k] = uint8_t((pal[0][k] + pal[1][k]) / 2); pal[3][k] = 0; }
            }
            pal[2][3] = 255; pal[3][3] = c0 > c1 ? 255 : 0;
            const int ox = bx + (sb & 1) * 4, oy = by + (sb >> 1) * 4;
            for (int y = 0; y < 4; y++) {
                const uint8_t row = s[4 + y];   // the 2-bit indices, a byte a row, leftmost texel in the top bits (as on the Wii)
                for (int x = 0; x < 4; x++) { const uint8_t* c = pal[row >> (6 - 2 * x) & 3]; put(ox + x, oy + y, c[0], c[1], c[2], c[3]); }
            }
        }
        break;
    }
    return im;
}

// TPL (a layout's texture): header, image table, image header (u16 height, u16 width, u32 format, u32 data offset), all little-endian here
inline Image Tpl(const Bytes& v, bool le16 = true) {
    if (v.size() < 0x20 || U32(&v[0]) != 0x0020AF30u) return {};
    const uint32_t table = U32(&v[8]); if (size_t(table) + 8 > v.size()) return {};
    const uint32_t ih = U32(&v[table]); if (size_t(ih) + 12 > v.size()) return {};
    const int h = U16(&v[ih]), w = U16(&v[ih + 2]); const int fmt = int(U32(&v[ih + 4])); const uint32_t off = U32(&v[ih + 8]);
    if (off >= v.size()) return {};
    return GxDecode(&v[off], v.size() - off, fmt, w, h, le16);
}

// The raw texel bytes of a TPL (what the release's replacement keys are taken over), for a lookup by content
inline std::pair<const uint8_t*, size_t> TplData(const Bytes& v) {
    if (v.size() < 0x20 || U32(&v[0]) != 0x0020AF30u) return {nullptr, 0};
    const uint32_t table = U32(&v[8]); if (size_t(table) + 8 > v.size()) return {nullptr, 0};
    const uint32_t ih = U32(&v[table]); if (size_t(ih) + 12 > v.size()) return {nullptr, 0};
    const uint32_t off = U32(&v[ih + 8]); if (off >= v.size()) return {nullptr, 0};
    return {&v[off], v.size() - off};
}

// ---- PNG (the release's replacements) -----------------------------------------------------------
inline Image Png(const uint8_t* d, size_t n) {
    Image im;
    static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', 13, 10, 26, 10};
    if (n < 33 || std::memcmp(d, sig, 8) != 0) return im;
    int w = 0, h = 0, depth = 0, ctype = 0, inter = 0;
    std::vector<uint8_t> z;
    size_t o = 8;
    while (o + 12 <= n) {
        const uint32_t len = B32(d + o); const uint8_t* t = d + o + 4; const uint8_t* body = d + o + 8;
        if (o + 12 + size_t(len) > n) return im;
        if (!std::memcmp(t, "IHDR", 4) && len >= 13) { w = int(B32(body)); h = int(B32(body + 4)); depth = body[8]; ctype = body[9]; inter = body[12]; }
        else if (!std::memcmp(t, "IDAT", 4)) z.insert(z.end(), body, body + len);
        else if (!std::memcmp(t, "IEND", 4)) break;
        o += 12 + len;
    }
    const int ch = ctype == 6 ? 4 : ctype == 2 ? 3 : ctype == 4 ? 2 : ctype == 0 ? 1 : 0;
    if (w <= 0 || h <= 0 || w > 4096 || h > 4096 || depth != 8 || !ch || inter) return im;
    const size_t stride = size_t(w) * ch;
    std::vector<uint8_t> raw((stride + 1) * h);
    uLongf out = uLongf(raw.size());
    if (uncompress(raw.data(), &out, z.data(), uLong(z.size())) != Z_OK || out != raw.size()) return im;
    std::vector<uint8_t> cur(stride), prev(stride, 0);
    im.w = w; im.h = h; im.px.resize(size_t(w) * h * 4);
    for (int y = 0; y < h; y++) {
        const uint8_t f = raw[y * (stride + 1)]; const uint8_t* s = &raw[y * (stride + 1) + 1];
        for (size_t i = 0; i < stride; i++) {
            const int a = i >= size_t(ch) ? cur[i - ch] : 0, b = prev[i], c = i >= size_t(ch) ? prev[i - ch] : 0;
            int p = s[i];
            switch (f) {
            case 1: p += a; break;
            case 2: p += b; break;
            case 3: p += (a + b) / 2; break;
            case 4: { const int pa = std::abs(b - c), pb = std::abs(a - c), pc = std::abs(a + b - 2 * c); p += pa <= pb && pa <= pc ? a : pb <= pc ? b : c; break; }
            default: break;
            }
            cur[i] = uint8_t(p);
        }
        uint8_t* q = &im.px[size_t(y) * w * 4];
        for (int x = 0; x < w; x++) {
            const uint8_t* c = &cur[size_t(x) * ch];
            if (ch >= 3) { q[0] = c[0]; q[1] = c[1]; q[2] = c[2]; q[3] = ch == 4 ? c[3] : 255; }
            else { q[0] = q[1] = q[2] = c[0]; q[3] = ch == 2 ? c[1] : 255; }
            q += 4;
        }
        std::swap(cur, prev);
    }
    return im;
}

// ---- The release's replacement index (.hix): "HIDX", u32 count, then 17-byte entries: u64 key, u8 mip level, u32 offset, u32 size (into the .har) --------
struct HixEntry { uint64_t key; uint8_t level; uint32_t offset, size; };
inline std::vector<HixEntry> Hix(const Bytes& d) {
    std::vector<HixEntry> out;
    if (d.size() < 8 || std::memcmp(d.data(), "HIDX", 4) != 0) return out;
    const uint32_t n = U32(&d[4]);
    for (uint32_t i = 0; i < n && 8 + size_t(i) * 17 + 17 <= d.size(); i++) {
        const uint8_t* e = &d[8 + size_t(i) * 17];
        HixEntry h; h.key = uint64_t(U32(e)) | uint64_t(U32(e + 4)) << 32; h.level = e[8]; h.offset = U32(e + 9); h.size = U32(e + 13);
        out.push_back(h);
    }
    return out;
}

// ---- Scaling -------------------------------------------------------------------------------------
// Area-averaged (premultiplied) downscale / bilinear upscale to w x h: icons are drawn at their page size once, when the assets load
inline Image Resize(const Image& s, int w, int h) {
    Image d; if (!s.ok() || w <= 0 || h <= 0) return d;
    d.w = w; d.h = h; d.px.assign(size_t(w) * h * 4, 0);
    const float sx = float(s.w) / w, sy = float(s.h) / h;
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
        float acc[4] = {0, 0, 0, 0}, wsum = 0;
        if (sx > 1 || sy > 1) {
            const int x0 = int(x * sx), x1 = std::max(x0 + 1, int((x + 1) * sx)), y0 = int(y * sy), y1 = std::max(y0 + 1, int((y + 1) * sy));
            for (int yy = y0; yy < y1 && yy < s.h; yy++) for (int xx = x0; xx < x1 && xx < s.w; xx++) {
                const uint8_t* p = s.at(xx, yy); const float a = p[3] / 255.f;
                acc[0] += p[0] * a; acc[1] += p[1] * a; acc[2] += p[2] * a; acc[3] += p[3]; wsum += 1;
            }
        } else {
            const float fx = (x + 0.5f) * sx - 0.5f, fy = (y + 0.5f) * sy - 0.5f;
            const int ix = int(std::floor(fx)), iy = int(std::floor(fy)); const float ax = fx - ix, ay = fy - iy;
            for (int k = 0; k < 4; k++) {
                const int xx = std::clamp(ix + (k & 1), 0, s.w - 1), yy = std::clamp(iy + (k >> 1), 0, s.h - 1);
                const float wt = ((k & 1) ? ax : 1 - ax) * ((k >> 1) ? ay : 1 - ay);
                const uint8_t* p = s.at(xx, yy); const float a = p[3] / 255.f;
                acc[0] += p[0] * a * wt; acc[1] += p[1] * a * wt; acc[2] += p[2] * a * wt; acc[3] += p[3] * wt; wsum += wt;
            }
        }
        if (wsum <= 0) continue;
        uint8_t* q = &d.px[(size_t(y) * w + x) * 4];
        const float a = acc[3] / wsum;
        q[3] = uint8_t(std::clamp(a + 0.5f, 0.f, 255.f));
        for (int k = 0; k < 3; k++) q[k] = a > 0.5f ? uint8_t(std::clamp(acc[k] / wsum / (a / 255.f) + 0.5f, 0.f, 255.f)) : 0;
    }
    return d;
}

}  // namespace smg
