// SPDX-License-Identifier: GPL-3.0-or-later
// J3D models (.bdl / .bmd), as the Switch release stores them: every section and table little-endian (the section tags read reversed, "1FNI" for INF1), the
// GX display lists and the texels as on the Wii (big-endian). Read from the player's own RomFS at run time, into a flat triangle mesh for the second
// screen's map: positions in model space (the joints' rest pose applied), normals, one UV set, vertex colour, and per batch the material's first texture.
// Nothing of the game is in this source or in the package.
#pragma once
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "smg_fmt.h"
#include "smg_tex.h"

#ifndef SMG_J3D_LE16
#define SMG_J3D_LE16 false   // the texels stay big-endian (checked on the planets: a little-endian reading is noise)
#endif

namespace smg {

struct Vtx { float x, y, z, nx, ny, nz, u, v; uint8_t r, g, b, a; };
struct Batch { uint32_t first = 0, count = 0; int texture = -1; bool alpha_test = false, cull_back = true, translucent = false; };
struct Mesh {
    std::vector<Vtx> v;
    std::vector<uint32_t> idx;            // triangles
    std::vector<Batch> batches;
    std::vector<Image> textures;          // decoded, power-of-two sizes as stored
    std::vector<uint8_t> wrap;            // per texture: wrapS | wrapT << 2 (0 clamp, 1 repeat, 2 mirror)
    float min[3] = {1e30f, 1e30f, 1e30f}, max[3] = {-1e30f, -1e30f, -1e30f};
    bool ok() const { return !idx.empty(); }
};

namespace j3d {

struct M34 { float m[12]; };
inline M34 Identity() { M34 r{}; r.m[0] = r.m[5] = r.m[10] = 1; return r; }
inline M34 Mul(const M34& a, const M34& b) {
    M34 r{};
    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 3; j++) r.m[i * 4 + j] = a.m[i * 4] * b.m[j] + a.m[i * 4 + 1] * b.m[4 + j] + a.m[i * 4 + 2] * b.m[8 + j];
        r.m[i * 4 + 3] = a.m[i * 4] * b.m[3] + a.m[i * 4 + 1] * b.m[7] + a.m[i * 4 + 2] * b.m[11] + a.m[i * 4 + 3];
    }
    return r;
}
// the inverse of an affine 3x4 matrix
inline M34 Inverse(const M34& a) {
    const float* m = a.m;
    const float det = m[0] * (m[5] * m[10] - m[6] * m[9]) - m[1] * (m[4] * m[10] - m[6] * m[8]) + m[2] * (m[4] * m[9] - m[5] * m[8]);
    M34 r = Identity();
    if (std::fabs(det) < 1e-12f) return r;
    const float id = 1.f / det;
    r.m[0] = (m[5] * m[10] - m[6] * m[9]) * id; r.m[1] = (m[2] * m[9] - m[1] * m[10]) * id; r.m[2] = (m[1] * m[6] - m[2] * m[5]) * id;
    r.m[4] = (m[6] * m[8] - m[4] * m[10]) * id; r.m[5] = (m[0] * m[10] - m[2] * m[8]) * id; r.m[6] = (m[2] * m[4] - m[0] * m[6]) * id;
    r.m[8] = (m[4] * m[9] - m[5] * m[8]) * id; r.m[9] = (m[1] * m[8] - m[0] * m[9]) * id; r.m[10] = (m[0] * m[5] - m[1] * m[4]) * id;
    for (int i = 0; i < 3; i++) r.m[i * 4 + 3] = -(r.m[i * 4] * m[3] + r.m[i * 4 + 1] * m[7] + r.m[i * 4 + 2] * m[11]);
    return r;
}
// Scale, then rotate X, Y, Z (degrees), then translate: J3D's joint transform and Galaxy's placement transform (MR::makeMtxTRS)
inline M34 Srt(const float s[3], const float r_deg[3], const float t[3]) {
    const float k = 3.14159265f / 180.f;
    const float cx = std::cos(r_deg[0] * k), sx = std::sin(r_deg[0] * k), cy = std::cos(r_deg[1] * k), sy = std::sin(r_deg[1] * k), cz = std::cos(r_deg[2] * k), sz = std::sin(r_deg[2] * k);
    // R = Rz * Ry * Rx
    const float R[9] = {cy * cz, sx * sy * cz - cx * sz, cx * sy * cz + sx * sz,
                        cy * sz, sx * sy * sz + cx * cz, cx * sy * sz - sx * cz,
                        -sy, sx * cy, cx * cy};
    M34 m{};
    for (int i = 0; i < 3; i++) { for (int j = 0; j < 3; j++) m.m[i * 4 + j] = R[i * 3 + j] * s[j]; m.m[i * 4 + 3] = t[i]; }
    return m;
}

struct Reader {
    const Bytes& d;
    explicit Reader(const Bytes& b) : d(b) {}
    bool in(size_t o, size_t n) const { return o + n <= d.size(); }
    uint8_t u8(size_t o) const { return in(o, 1) ? d[o] : 0; }
    uint16_t u16(size_t o) const { return in(o, 2) ? U16(&d[o]) : 0; }
    int16_t s16(size_t o) const { return int16_t(u16(o)); }
    uint32_t u32(size_t o) const { return in(o, 4) ? U32(&d[o]) : 0; }
    float f32(size_t o) const { uint32_t v = u32(o); float f; std::memcpy(&f, &v, 4); return f; }
    uint16_t b16(size_t o) const { return in(o, 2) ? uint16_t(d[o] << 8 | d[o + 1]) : 0; }
};

}  // namespace j3d

// Builds the mesh of a .bdl / .bmd. `max_tex` caps a texture's side (larger ones are box-filtered down) to keep the map's memory small; 0 builds the
// geometry only (no texture decoded: for the model's bounds)
inline Mesh LoadJ3d(const Bytes& d, int max_tex = 256) {
    using namespace j3d;
    Mesh mesh;
    Reader R(d);
    if (d.size() < 0x20 || std::memcmp(d.data(), "2D3J", 4) != 0) return mesh;
    const uint32_t nsec = R.u32(0x0c);
    size_t inf = 0, vtx = 0, evp = 0, drw = 0, jnt = 0, shp = 0, mat = 0, tex = 0;
    size_t p = 0x20;
    for (uint32_t i = 0; i < nsec && R.in(p, 8); i++) {
        const char* t = reinterpret_cast<const char*>(&d[p]);
        const uint32_t sz = R.u32(p + 4);
        if (!std::memcmp(t, "1FNI", 4)) inf = p; else if (!std::memcmp(t, "1XTV", 4)) vtx = p; else if (!std::memcmp(t, "1PVE", 4)) evp = p;
        else if (!std::memcmp(t, "1WRD", 4)) drw = p; else if (!std::memcmp(t, "1TNJ", 4)) jnt = p; else if (!std::memcmp(t, "1PHS", 4)) shp = p;
        else if (!std::memcmp(t, "3TAM", 4) || !std::memcmp(t, "2TAM", 4)) mat = p; else if (!std::memcmp(t, "1XET", 4)) tex = p;
        if (sz < 8) break;
        p += sz;
    }
    if (!inf || !vtx || !drw || !jnt || !shp) return mesh;

    // ---- VTX1: the attribute arrays ------------------------------------------------------------
    struct Arr { size_t off = 0, end = 0; uint32_t cnt = 0, type = 0; uint8_t shift = 0; };
    Arr arr[32];
    {
        const size_t fmt = vtx + R.u32(vtx + 8);
        size_t offs[13]; for (int i = 0; i < 13; i++) offs[i] = R.u32(vtx + 0x0c + i * 4);
        const uint32_t sec_end = R.u32(vtx + 4);
        auto slot = [](uint32_t attr) { return attr == 9 ? 0 : attr == 10 ? 1 : attr == 25 ? 2 : attr == 11 ? 3 : attr == 12 ? 4 : attr >= 13 && attr <= 20 ? int(attr - 13 + 5) : -1; };
        for (int k = 0; k < 32 && R.in(fmt + k * 16, 16); k++) {
            const uint32_t attr = R.u32(fmt + k * 16); if (attr == 0xff) break;
            const int s = slot(attr); if (s < 0 || !offs[s]) continue;
            Arr a; a.off = vtx + offs[s]; a.cnt = R.u32(fmt + k * 16 + 4); a.type = R.u32(fmt + k * 16 + 8); a.shift = R.u8(fmt + k * 16 + 12);
            uint32_t next = sec_end; for (int i = 0; i < 13; i++) if (offs[i] > offs[s] && offs[i] < next) next = uint32_t(offs[i]);
            a.end = vtx + next; arr[attr] = a;
        }
    }
    // the value of component c of element i of an attribute array
    auto comp_size = [](uint32_t type) { return type == 0 || type == 1 ? 1 : type == 2 || type == 3 ? 2 : 4; };
    auto read_comp = [&](const Arr& a, uint32_t i, int c, int ncomp) -> float {
        const int cs = comp_size(a.type); const size_t o = a.off + (size_t(i) * ncomp + c) * cs;
        if (o + cs > a.end) return 0;
        const float sc = 1.f / float(1 << a.shift);
        switch (a.type) {
        case 0: return R.u8(o) * sc; case 1: return int8_t(R.u8(o)) * sc;
        case 2: return R.u16(o) * sc; case 3: return R.s16(o) * sc; default: return R.f32(o);
        }
    };

    // ---- JNT1 + INF1: each joint's rest matrix (parent * own SRT) -------------------------------
    const uint32_t njoints = R.u16(jnt + 8);
    const size_t jent = jnt + R.u32(jnt + 0x0c);
    std::vector<M34> local(njoints), world(njoints, Identity());
    for (uint32_t j = 0; j < njoints; j++) {
        const size_t e = jent + size_t(j) * 0x40;
        const float s[3] = {R.f32(e + 4), R.f32(e + 8), R.f32(e + 12)};
        const float r[3] = {R.s16(e + 16) * 180.f / 32768.f, R.s16(e + 18) * 180.f / 32768.f, R.s16(e + 20) * 180.f / 32768.f};
        const float t[3] = {R.f32(e + 24), R.f32(e + 28), R.f32(e + 32)};
        local[j] = Srt(s, r, t);
    }
    // material of each shape, in hierarchy order
    std::vector<int> shape_mat(R.u16(shp + 8), 0);
    {
        size_t h = inf + R.u32(inf + 0x14);
        std::vector<int> jstack; int last_joint = -1, cur_mat = 0;
        std::vector<int> stack_kind;   // what each "open" opened
        int last_kind = 0;
        for (int guard = 0; guard < 65536 && R.in(h, 4); guard++, h += 4) {
            const uint16_t type = R.u16(h), index = R.u16(h + 2);
            if (type == 0) break;
            if (type == 1) { stack_kind.push_back(last_kind); if (last_kind == 0x10) jstack.push_back(last_joint); continue; }
            if (type == 2) { if (!stack_kind.empty()) { if (stack_kind.back() == 0x10 && !jstack.empty()) jstack.pop_back(); stack_kind.pop_back(); } continue; }
            last_kind = type;
            if (type == 0x10 && index < njoints) {
                world[index] = jstack.empty() ? local[index] : Mul(world[jstack.back()], local[index]);
                last_joint = index;
            } else if (type == 0x11) cur_mat = index;
            else if (type == 0x12 && index < shape_mat.size()) shape_mat[index] = cur_mat;
        }
    }
    // ---- DRW1 / EVP1: a draw matrix's joint (an envelope: its heaviest joint) --------------------
    std::vector<int> drw_joint;
    {
        const uint32_t n = R.u16(drw + 8); const size_t wt = drw + R.u32(drw + 0x0c), di = drw + R.u32(drw + 0x10);
        std::vector<int> env_joint;
        if (evp) {
            const uint32_t ne = R.u16(evp + 8);
            const size_t cnts = evp + R.u32(evp + 0x0c), ids = evp + R.u32(evp + 0x10), wts = evp + R.u32(evp + 0x14);
            size_t k = 0;
            for (uint32_t e = 0; e < ne; e++) {
                const int c = R.u8(cnts + e); int best = 0; float bw = -1;
                for (int i = 0; i < c; i++, k++) { const float w = R.f32(wts + k * 4); if (w > bw) { bw = w; best = R.u16(ids + k * 2); } }
                env_joint.push_back(best);
            }
        }
        for (uint32_t i = 0; i < n; i++) {
            const uint16_t idx = R.u16(di + i * 2);
            drw_joint.push_back(R.u8(wt + i) ? (idx < env_joint.size() ? env_joint[idx] : 0) : idx);
        }
    }

    // ---- MAT3: each material's first texture, alpha test, cull and blend -------------------------
    struct MatInfo { int tex = -1; bool alpha_test = false, cull_back = true, translucent = false; int uv = 0; };
    std::vector<MatInfo> mats;
    if (mat) {
        const uint32_t n = R.u16(mat + 8);
        const size_t ent = mat + R.u32(mat + 0x0c), remap = mat + R.u32(mat + 0x10);
        const size_t cull = mat + R.u32(mat + 0x1c), texgen = mat + R.u32(mat + 0x38), textab = mat + R.u32(mat + 0x48);
        const size_t order = mat + R.u32(mat + 0x4c), atest = mat + R.u32(mat + 0x6c), blend = mat + R.u32(mat + 0x70);
        for (uint32_t i = 0; i < n; i++) {
            const size_t e = ent + size_t(R.u16(remap + i * 2)) * 0x14c;
            MatInfo m;
            // the first TEV stage that samples a texture (stage 0 is often a colour-only stage)
            int map = -1;
            for (int k = 0; k < 16 && map < 0; k++) {
                const uint16_t ord = R.u16(e + 0xbc + k * 2); if (ord == 0xffff) continue;
                const int mp = R.u8(order + ord * 4 + 1); if (mp == 0xff) continue;
                map = mp;
                const int tc = R.u8(order + ord * 4);
                if (tc != 0xff) { const uint16_t tg = R.u16(e + 0x28 + tc * 2); if (tg != 0xffff) { const int src = R.u8(texgen + tg * 4 + 1); m.uv = src >= 4 && src <= 11 ? src - 4 : 0; } }
            }
            if (map >= 0 && map < 8) { const uint16_t ti = R.u16(e + 0x84 + map * 2); if (ti != 0xffff) m.tex = R.u16(textab + ti * 2); }
            const uint16_t at = R.u16(e + 0x146);
            if (at != 0xffff) { const int c0 = R.u8(atest + at * 8); m.alpha_test = c0 != 7; }
            const uint8_t ci = R.u8(e + 1); if (ci != 0xff) m.cull_back = R.u32(cull + ci * 4) == 2;
            const uint16_t bi = R.u16(e + 0x148); if (bi != 0xffff) m.translucent = R.u8(blend + bi * 4) == 1 && R.u8(blend + bi * 4 + 2) != 0 && R.u8(e) != 1;
            mats.push_back(m);
        }
    }
    // ---- TEX1 ----------------------------------------------------------------------------------
    if (tex && max_tex > 0) {
        const uint32_t n = R.u16(tex + 8); const size_t hdr = tex + R.u32(tex + 0x0c);
        for (uint32_t i = 0; i < n; i++) {
            const size_t h = hdr + i * 0x20;
            const int fmt = R.u8(h), w = R.u16(h + 2), hh = R.u16(h + 4);
            const size_t data = h + R.u32(h + 0x1c);
            Image im;
            if (R.in(data, 1)) im = GxDecode(&d[data], d.size() - data, fmt, w, hh, SMG_J3D_LE16);
            if (!im.ok()) { im.w = im.h = 1; im.px = {200, 200, 200, 255}; }
            while (im.w > max_tex || im.h > max_tex) im = Resize(im, std::max(1, im.w / 2), std::max(1, im.h / 2));
            mesh.textures.push_back(std::move(im));
            mesh.wrap.push_back(uint8_t(std::min<int>(R.u8(h + 6), 2) | std::min<int>(R.u8(h + 7), 2) << 2));
        }
    }

    // ---- SHP1: the display lists ------------------------------------------------------------------
    const uint32_t nshapes = R.u16(shp + 8);
    const size_t sinit = shp + R.u32(shp + 0x0c), sremap = shp + R.u32(shp + 0x10), sdecl = shp + R.u32(shp + 0x18);
    const size_t smtx = shp + R.u32(shp + 0x1c), sdl = shp + R.u32(shp + 0x20), smi = shp + R.u32(shp + 0x24), sdi = shp + R.u32(shp + 0x28);
    for (uint32_t si = 0; si < nshapes; si++) {
        const size_t s = sinit + size_t(R.u16(sremap + si * 2)) * 0x28;
        const uint16_t groups = R.u16(s + 2), decl = R.u16(s + 4), first_mtx = R.u16(s + 6), first_draw = R.u16(s + 8);
        struct Attr { uint32_t attr, type; };
        std::vector<Attr> attrs;
        for (size_t a = sdecl + decl; R.in(a, 8) && attrs.size() < 26; a += 8) { const uint32_t at = R.u32(a); if (at == 0xff) break; attrs.push_back({at, R.u32(a + 4)}); }
        const MatInfo mi = si < shape_mat.size() && size_t(shape_mat[si]) < mats.size() ? mats[shape_mat[si]] : MatInfo{};
        Batch batch; batch.first = uint32_t(mesh.idx.size()); batch.texture = mi.tex < int(mesh.textures.size()) ? mi.tex : -1;
        batch.alpha_test = mi.alpha_test; batch.cull_back = mi.cull_back; batch.translucent = mi.translucent;
        std::vector<int> slots(10, 0);   // PNMTXIDX / 3 -> joint, kept across groups (0xffff keeps the previous)
        for (uint32_t g = 0; g < groups; g++) {
            const size_t mi_e = smi + (size_t(first_mtx) + g) * 8;
            const uint16_t use = R.u16(mi_e), cnt = R.u16(mi_e + 2); const uint32_t firstm = R.u32(mi_e + 4);
            for (uint32_t k = 0; k < cnt && k < 10; k++) {
                const uint16_t dr = R.u16(smtx + (size_t(firstm) + k) * 2);
                if (dr != 0xffff && dr < drw_joint.size()) slots[k] = drw_joint[dr];
            }
            if (cnt == 0 && use != 0xffff && use < drw_joint.size()) slots[0] = drw_joint[use];
            const size_t di_e = sdi + (size_t(first_draw) + g) * 8;
            const uint32_t dsize = R.u32(di_e), dstart = R.u32(di_e + 4);
            size_t q = sdl + dstart; const size_t qend = q + dsize;
            while (q < qend && R.in(q, 3)) {
                const uint8_t op = R.u8(q);
                if (op == 0) { q++; continue; }
                const int prim = op & 0xf8; if (prim != 0x80 && prim != 0x90 && prim != 0x98 && prim != 0xa0) break;
                const uint16_t n = R.b16(q + 1); q += 3;
                std::vector<uint32_t> fan; fan.reserve(n);
                for (uint16_t vi = 0; vi < n; vi++) {
                    Vtx v{}; v.r = v.g = v.b = v.a = 255; int joint = slots[0];
                    uint32_t ipos = 0, inrm = 0, iclr = 0, itex = 0; bool hn = false, hc = false, ht = false;
                    for (const auto& a : attrs) {
                        uint32_t val = 0;
                        if (a.type == 1) val = R.u8(q++);
                        else if (a.type == 2) val = R.u8(q++);
                        else if (a.type == 3) { val = R.b16(q); q += 2; }
                        else continue;
                        if (a.attr == 0) joint = slots[std::min<uint32_t>(val / 3, 9)];
                        else if (a.attr == 9) ipos = val;
                        else if (a.attr == 10) { inrm = val; hn = true; }
                        else if (a.attr == 11) { iclr = val; hc = true; }
                        else if (a.attr == 13u + uint32_t(mi.uv)) { itex = val; ht = true; }
                    }
                    const Arr& P = arr[9];
                    float x = read_comp(P, ipos, 0, 3), y = read_comp(P, ipos, 1, 3), z = read_comp(P, ipos, 2, 3);
                    const M34& M = world[size_t(joint) < world.size() ? joint : 0];
                    v.x = M.m[0] * x + M.m[1] * y + M.m[2] * z + M.m[3]; v.y = M.m[4] * x + M.m[5] * y + M.m[6] * z + M.m[7]; v.z = M.m[8] * x + M.m[9] * y + M.m[10] * z + M.m[11];
                    if (hn) {
                        const Arr& N = arr[10]; x = read_comp(N, inrm, 0, 3); y = read_comp(N, inrm, 1, 3); z = read_comp(N, inrm, 2, 3);
                        float nx = M.m[0] * x + M.m[1] * y + M.m[2] * z, ny = M.m[4] * x + M.m[5] * y + M.m[6] * z, nz = M.m[8] * x + M.m[9] * y + M.m[10] * z;
                        const float l = std::sqrt(nx * nx + ny * ny + nz * nz); if (l > 1e-6f) { nx /= l; ny /= l; nz /= l; }
                        v.nx = nx; v.ny = ny; v.nz = nz;
                    }
                    if (hc) {
                        const Arr& C = arr[11]; const size_t o = C.off;
                        switch (C.type) {
                        case 5: case 2: { const size_t e = o + size_t(iclr) * 4; if (e + 4 <= C.end) { v.r = R.u8(e); v.g = R.u8(e + 1); v.b = R.u8(e + 2); v.a = C.type == 5 ? R.u8(e + 3) : 255; } break; }
                        case 1: { const size_t e = o + size_t(iclr) * 3; if (e + 3 <= C.end) { v.r = R.u8(e); v.g = R.u8(e + 1); v.b = R.u8(e + 2); } break; }
                        default: break;
                        }
                    }
                    if (ht) { const Arr& T = arr[13 + mi.uv]; v.u = read_comp(T, itex, 0, 2); v.v = read_comp(T, itex, 1, 2); }
                    for (int k = 0; k < 3; k++) { const float c = k == 0 ? v.x : k == 1 ? v.y : v.z; mesh.min[k] = std::min(mesh.min[k], c); mesh.max[k] = std::max(mesh.max[k], c); }
                    fan.push_back(uint32_t(mesh.v.size())); mesh.v.push_back(v);
                }
                // GX winds clockwise; the map wants counter-clockwise fronts
                auto tri = [&](uint32_t a, uint32_t b, uint32_t c) { mesh.idx.push_back(a); mesh.idx.push_back(c); mesh.idx.push_back(b); };
                if (prim == 0x90) for (uint16_t k = 0; k + 2 < n; k += 3) tri(fan[k], fan[k + 1], fan[k + 2]);
                else if (prim == 0x98) for (uint16_t k = 0; k + 2 < n; k++) { if (k & 1) tri(fan[k + 1], fan[k], fan[k + 2]); else tri(fan[k], fan[k + 1], fan[k + 2]); }
                else if (prim == 0xa0) for (uint16_t k = 1; k + 1 < n; k++) tri(fan[0], fan[k], fan[k + 1]);
                else if (prim == 0x80) for (uint16_t k = 0; k + 3 < n; k += 4) { tri(fan[k], fan[k + 1], fan[k + 2]); tri(fan[k], fan[k + 2], fan[k + 3]); }
            }
        }
        batch.count = uint32_t(mesh.idx.size()) - batch.first;
        if (batch.count) mesh.batches.push_back(batch);
    }
    return mesh;
}

}  // namespace smg
