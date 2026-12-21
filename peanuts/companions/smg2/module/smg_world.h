// SPDX-License-Identifier: GPL-3.0-or-later
// A galaxy's worlds for the second screen's map: which planets the mission being played places, where, and how each is walked (all the way round,
// or on one side). Read from the player's own RomFS at run time:
//   StageData/<galaxy>/<galaxy>Scenario.arc  ScenarioData.bcsv: per mission, a layer mask per zone (its column is the zone's name hash)
//   StageData/<zone>/<zone>Map.arc           jmp/Placement/<Common|LayerA..P>/{ObjInfo, StageObjInfo (the zones placed in it), PlanetObjInfo (gravity)}
//   the stationed archive's PlanetMapDataTable.bcsv: which placed objects are planets, and whether a planet has a low-detail model (<name>Low.arc)
// Placement: scale, then rotate X, Y, Z in degrees, then translate (j3d::Srt); a zone's objects are in the zone's own space. Nothing of the game is in
// this source or in the package.
#pragma once
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "smg_fmt.h"
#include "smg_j3d.h"

namespace smg {

// the hash the game keys BCSV columns with (and names zones by in ScenarioData)
inline uint32_t NameHash(const std::string& s) { uint32_t h = 0; for (char c : s) h = h * 31 + uint32_t(int32_t(int8_t(c))); return h; }

// BCSV (little-endian): rows of typed fields, a column found by its name's hash
class Bcsv {
public:
    explicit Bcsv(const Bytes& d) : d_(d) {
        if (d.size() < 16) return;
        n_ = U32(&d[0]); const uint32_t nf = U32(&d[4]); data_ = U32(&d[8]); size_ = U32(&d[12]);
        if (16 + size_t(nf) * 12 > d.size() || size_t(data_) + size_t(n_) * size_ > d.size()) { n_ = 0; return; }
        for (uint32_t i = 0; i < nf; i++) { const uint8_t* f = &d[16 + i * 12]; fields_[U32(f)] = {U32(f + 4), U16(f + 8), f[10], f[11]}; }
        str_ = data_ + n_ * size_;
    }
    uint32_t rows() const { return n_; }
    bool has(uint32_t hash) const { return fields_.count(hash) != 0; }
    int64_t Int(uint32_t row, const char* name, int64_t fallback = 0) const { return IntH(row, NameHash(name), fallback); }
    int64_t IntH(uint32_t row, uint32_t hash, int64_t fallback = 0) const {
        const auto it = fields_.find(hash); if (it == fields_.end() || row >= n_) return fallback;
        const F& f = it->second; const size_t p = data_ + size_t(row) * size_ + f.off;
        switch (f.type) {
        case 0: return p + 4 <= d_.size() ? int64_t(int32_t((U32(&d_[p]) & f.mask) >> f.shift)) : fallback;
        case 4: return p + 2 <= d_.size() ? int64_t((U16(&d_[p]) & f.mask) >> f.shift) : fallback;
        case 5: return p < d_.size() ? int64_t((d_[p] & f.mask) >> f.shift) : fallback;
        case 2: return int64_t(Float(row, hash));
        default: return fallback;
        }
    }
    float Flt(uint32_t row, const char* name, float fallback = 0) const { return Float(row, NameHash(name), fallback); }
    float Float(uint32_t row, uint32_t hash, float fallback = 0) const {
        const auto it = fields_.find(hash); if (it == fields_.end() || row >= n_ || it->second.type != 2) return fallback;
        const size_t p = data_ + size_t(row) * size_ + it->second.off; if (p + 4 > d_.size()) return fallback;
        uint32_t v = U32(&d_[p]); float x; std::memcpy(&x, &v, 4); return x;
    }
    std::string Str(uint32_t row, const char* name) const {
        const auto it = fields_.find(NameHash(name)); if (it == fields_.end() || row >= n_) return {};
        const size_t p = data_ + size_t(row) * size_ + it->second.off;
        if (it->second.type == 6) {
            if (p + 4 > d_.size()) return {};
            const size_t s = size_t(str_) + U32(&d_[p]); if (s >= d_.size()) return {};
            const void* e = std::memchr(&d_[s], 0, d_.size() - s); if (!e) return {};
            return std::string(reinterpret_cast<const char*>(&d_[s]), size_t(static_cast<const uint8_t*>(e) - &d_[s]));
        }
        if (it->second.type == 1 && p + 32 <= d_.size()) { std::string s(reinterpret_cast<const char*>(&d_[p]), 32); return s.substr(0, s.find('\0')); }
        return {};
    }

private:
    struct F { uint32_t mask; uint16_t off; uint8_t shift, type; };
    const Bytes& d_;
    uint32_t n_ = 0, data_ = 0, size_ = 0, str_ = 0;
    std::map<uint32_t, F> fields_;
};

struct Piece {
    std::string name;       // the planet's model (ObjectData/<name>.arc)
    bool low = false;       // a <name>Low.arc to draw instead
    j3d::M34 world{};       // model -> world
    j3d::M34 inv{};         // world -> model
    float mn[3] = {0, 0, 0}, mx[3] = {0, 0, 0};   // the model's bounds, model space
    float scale = 1;        // the placement's largest scale
    float c[3] = {0, 0, 0}, r = 0;   // bounding sphere, world
    float axis[3] = {0, 1, 0};       // a one-sided planet's up (its plane gravity's, or the model's thin axis)
    bool round = true;      // walked all the way round (orbit view) or on one side (top-down view)
    bool bounded = false;   // c / r known
    bool ground = false;    // not a planet of the table: a platform or map part of a galaxy without one (seen from above unless a gravity says round)
};
struct Gravity { std::string type; float pos[3]; float up[3]; };   // a placed gravity: its class, where, and its local +Y (a plane gravity pulls along -Y)
struct World {
    std::string galaxy;
    int scenario = 0;
    std::vector<Piece> pieces;
    std::vector<Gravity> gravity;
};

namespace world_detail {
inline void Apply(const j3d::M34& m, const float p[3], float o[3]) {
    o[0] = m.m[0] * p[0] + m.m[1] * p[1] + m.m[2] * p[2] + m.m[3];
    o[1] = m.m[4] * p[0] + m.m[5] * p[1] + m.m[6] * p[2] + m.m[7];
    o[2] = m.m[8] * p[0] + m.m[9] * p[1] + m.m[10] * p[2] + m.m[11];
}
}  // namespace world_detail

// How far a world point is from a piece's bounds (its model's box, in model space, times the placement's scale): 0 inside
inline float BoxDistance(const Piece& p, const float w[3]) {
    float l[3]; world_detail::Apply(p.inv, w, l);
    float d2 = 0;
    for (int k = 0; k < 3; k++) { const float e = l[k] < p.mn[k] ? p.mn[k] - l[k] : l[k] > p.mx[k] ? l[k] - p.mx[k] : 0; d2 += e * e; }
    return std::sqrt(d2) * p.scale;
}

using RomfsRead = std::function<Bytes(const std::string&)>;

// The planets the mission places in the galaxy, with their transforms; bounds and the way each is walked are filled by Measure (it reads the models)
inline World LoadWorld(const RomfsRead& read, const std::string& galaxy, int scenario, const std::map<std::string, bool>& planets /* name -> low model */) {
    using namespace world_detail;
    World w; w.galaxy = galaxy; w.scenario = scenario;
    // the mission's layer masks: ScenarioData's row for the mission, one column a zone (by the zone's name hash; the zones are ZoneList's rows)
    std::map<uint32_t, uint32_t> masks;   // zone name hash -> mask
    {
        const auto files = Rarc(Yaz0(read("StageData/" + galaxy + "/" + galaxy + "Scenario.arc")), {"ScenarioData.bcsv", "ZoneList.bcsv"});
        const auto sd = files.find("ScenarioData.bcsv"), zl = files.find("ZoneList.bcsv");
        if (sd != files.end() && zl != files.end()) {
            Bcsv b(sd->second), z(zl->second);
            for (uint32_t r = 0; r < b.rows(); r++) {
                if (b.Int(r, "ScenarioNo") != scenario) continue;
                for (uint32_t i = 0; i < z.rows(); i++) { const std::string zn = z.Str(i, "ZoneName"); if (!zn.empty() && b.has(NameHash(zn))) masks[NameHash(zn)] = uint32_t(b.IntH(r, NameHash(zn))); }
                break;
            }
        }
    }
    const auto layers_of = [&](const std::string& zone) {
        std::vector<std::string> l{"Common"};
        const auto it = masks.find(NameHash(zone)); const uint32_t m = it != masks.end() ? it->second : 0;
        for (int i = 0; i < 16; i++) if (m >> i & 1) l.push_back(std::string("Layer") + char('A' + i));
        return l;
    };
    struct Zone { std::string name; j3d::M34 mtx; };
    std::vector<std::pair<std::string, j3d::M34>> others;   // the other placed objects and map parts: the ground of a galaxy with no planet of the table
    std::vector<Zone> zones{{galaxy, j3d::Identity()}};
    std::vector<Gravity>& gravity = w.gravity;
    for (size_t zi = 0; zi < zones.size() && zi < 64; zi++) {
        const Zone z = zones[zi];
        const auto files = Rarc(Yaz0(read("StageData/" + z.name + "/" + z.name + "Map.arc")));
        for (const std::string& layer : layers_of(z.name)) {
            const std::string base = "jmp/Placement/" + layer + "/";
            const auto place = [&](const Bcsv& b, uint32_t r) {
                const float s[3] = {b.Flt(r, "scale_x", 1), b.Flt(r, "scale_y", 1), b.Flt(r, "scale_z", 1)};
                const float d[3] = {b.Flt(r, "dir_x"), b.Flt(r, "dir_y"), b.Flt(r, "dir_z")};
                const float t[3] = {b.Flt(r, "pos_x"), b.Flt(r, "pos_y"), b.Flt(r, "pos_z")};
                return j3d::Mul(z.mtx, j3d::Srt(s, d, t));
            };
            if (const auto it = files.find(base + "StageObjInfo"); it != files.end() && zi == 0) {   // zones are placed by the galaxy's own map
                Bcsv b(it->second);
                for (uint32_t r = 0; r < b.rows(); r++) {
                    const float one[3] = {1, 1, 1}; const float d[3] = {b.Flt(r, "dir_x"), b.Flt(r, "dir_y"), b.Flt(r, "dir_z")};
                    const float t[3] = {b.Flt(r, "pos_x"), b.Flt(r, "pos_y"), b.Flt(r, "pos_z")};
                    zones.push_back({b.Str(r, "name"), j3d::Mul(z.mtx, j3d::Srt(one, d, t))});
                }
            }
            for (const char* table : {"ObjInfo", "MapParts"}) {
                const std::string path = std::string(table) == "MapParts" ? "jmp/MapParts/" + layer + "/MapPartsInfo" : base + table;
                const auto it = files.find(path); if (it == files.end()) continue;
                Bcsv b(it->second);
                for (uint32_t r = 0; r < b.rows(); r++) {
                    const std::string n = b.Str(r, "name"); const auto pl = planets.find(n);
                    if (pl == planets.end()) { if (others.size() < 512) others.emplace_back(n, place(b, r)); continue; }
                    Piece p; p.name = n; p.low = pl->second; p.world = place(b, r);
                    w.pieces.push_back(p);
                }
            }
            if (const auto it = files.find(base + "PlanetObjInfo"); it != files.end()) {
                Bcsv b(it->second);
                for (uint32_t r = 0; r < b.rows(); r++) {
                    Gravity g; g.type = b.Str(r, "name");
                    const j3d::M34 m = place(b, r); g.pos[0] = m.m[3]; g.pos[1] = m.m[7]; g.pos[2] = m.m[11];
                    float l = std::sqrt(m.m[1] * m.m[1] + m.m[5] * m.m[5] + m.m[9] * m.m[9]); if (l < 1e-6f) l = 1;
                    g.up[0] = m.m[1] / l; g.up[1] = m.m[5] / l; g.up[2] = m.m[9] / l;   // the gravity's local +Y: a plane gravity pulls along -Y
                    gravity.push_back(g);
                }
            }
        }
    }
    // no planet of the table (a galaxy of platforms and map parts): its ground is what has collision and a model of its own
    if (w.pieces.empty()) {
        std::map<std::string, bool> ground;
        for (const auto& [n, m] : others) {
            auto g = ground.find(n);
            if (g == ground.end()) {
                if (ground.size() >= 64) continue;
                const auto files = Rarc(Yaz0(read("ObjectData/" + n + ".arc")), {n + ".bdl", n + ".kcl"});
                g = ground.emplace(n, files.count(n + ".bdl") && files.count(n + ".kcl")).first;
            }
            if (g->second) { Piece p; p.name = n; p.world = m; p.ground = true; w.pieces.push_back(p); }
        }
    }
    return w;
}

// Bounds of each piece (from its model) and how it is walked: a point / torus / cube / segment / cylinder / cone gravity at its heart makes it round;
// a plane / disk / parallel gravity at it makes it one-sided, seen from its gravity's up; with neither, its shape decides (a thin model is one-sided).
inline void Measure(World& w, const RomfsRead& read) {
    using namespace world_detail;
    const std::vector<Gravity>& gravity = w.gravity;
    for (Piece& p : w.pieces) {
        // the bounds of the model as drawn (its joints' rest pose applied), from its low-detail model where it has one (the same shape, fewer vertices)
        Mesh geo;
        if (p.low) { auto f = Rarc(Yaz0(read("ObjectData/" + p.name + "Low.arc")), {p.name + "Low.bdl"}); if (const auto it = f.find(p.name + "Low.bdl"); it != f.end()) geo = LoadJ3d(it->second, 0); }
        if (!geo.ok()) { auto f = Rarc(Yaz0(read("ObjectData/" + p.name + ".arc")), {p.name + ".bdl"}); if (const auto it = f.find(p.name + ".bdl"); it != f.end()) geo = LoadJ3d(it->second, 0); }
        if (!geo.ok()) continue;
        const float* mn = geo.min; const float* mx = geo.max;
        const float lc[3] = {(mn[0] + mx[0]) / 2, (mn[1] + mx[1]) / 2, (mn[2] + mx[2]) / 2};
        Apply(p.world, lc, p.c);
        float sc = 0; for (int k = 0; k < 3; k++) sc = std::max(sc, std::sqrt(p.world.m[k] * p.world.m[k] + p.world.m[4 + k] * p.world.m[4 + k] + p.world.m[8 + k] * p.world.m[8 + k]));
        const float ex[3] = {mx[0] - mn[0], mx[1] - mn[1], mx[2] - mn[2]};
        p.r = 0.5f * std::sqrt(ex[0] * ex[0] + ex[1] * ex[1] + ex[2] * ex[2]) * sc;
        p.bounded = p.r > 1;
        std::memcpy(p.mn, mn, sizeof p.mn); std::memcpy(p.mx, mx, sizeof p.mx); p.scale = sc; p.inv = j3d::Inverse(p.world);
        // the gravity at its heart
        const Gravity* best = nullptr; float bd = 1e30f;
        for (const Gravity& g : gravity) {
            const float dx = g.pos[0] - p.c[0], dy = g.pos[1] - p.c[1], dz = g.pos[2] - p.c[2], d = std::sqrt(dx * dx + dy * dy + dz * dz);
            if (d < p.r * 0.6f && d < bd) { bd = d; best = &g; }
        }
        const auto has = [&](const char* k) { return best && best->type.find(k) != std::string::npos; };
        if (has("Plane") || (has("Disk") && !has("Torus")) || has("Parallel")) {   // a disk pulls toward its plane: its axis is its local +Y as well
            p.round = false; std::memcpy(p.axis, best->up, sizeof p.axis);
        } else if (best) {
            p.round = true;
        } else if (p.ground) {   // a platform: from above, along its placement's up
            p.round = false;
            const float a[3] = {p.world.m[1], p.world.m[5], p.world.m[9]}; const float l = std::sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]);
            if (l > 1e-6f) for (int k = 0; k < 3; k++) p.axis[k] = a[k] / l;
        } else {
            // the model's thin axis decides
            int thin = 0; for (int k = 1; k < 3; k++) if (ex[k] < ex[thin]) thin = k;
            const float big = std::max(ex[0], std::max(ex[1], ex[2]));
            p.round = ex[thin] > 0.5f * big;
            const float a[3] = {p.world.m[thin], p.world.m[4 + thin], p.world.m[8 + thin]};
            const float l = std::sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]);
            if (l > 1e-6f) for (int k = 0; k < 3; k++) p.axis[k] = a[k] / l;
        }
    }
}

}  // namespace smg
