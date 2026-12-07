// SPDX-License-Identifier: GPL-3.0-or-later
// Reads what the companion draws with out of the player's own Windswept data file (romfs:/game.win,
// GameMaker 2024 format): sprite frames on their texture pages ("2zoq": bzip2 + GameMaker QOI),
// the game's bitmap fonts, room names and how many of each collectible a stage's rooms place.
// Nothing read here is shipped with the companion. Not thread-safe: one owner calls it.
#pragma once
#include <cstdint>
#include <cstring>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "ws_bz2.h"

namespace ws {

struct Image {
    int w = 0, h = 0;
    std::vector<uint8_t> px;  // RGBA8, straight alpha
    bool ok() const { return w > 0 && h > 0 && px.size() == size_t(w) * h * 4; }
};

struct Glyph {
    int x = 0, y = 0, w = 0, h = 0, shift = 0, offset = 0;
};

struct Font {
    int line_h = 0, ascender = 0;
    std::map<uint32_t, Glyph> glyphs;
    Image page;  // the font's region of its texture page, cropped
    bool ok() const { return page.ok() && !glyphs.empty(); }
};

// The menu font's M and W are 6 px wide with a 1 px right stem (the left one is 2 px): beside the
// font's 2 px stems they read as a broken letter on the companion's screen ("COMET" looked glitched
// to the owner). They are redrawn 7 px wide with two 2 px stems, in the font's own letter colour, in
// a strip added under the font's page; every other glyph stays the game's.
inline void SymmetricMW(Font& f) {
    auto m = f.glyphs.find('M'), w = f.glyphs.find('W');
    if (!f.ok() || m == f.glyphs.end() || w == f.glyphs.end()) return;
    const Glyph base = m->second;
    if (base.w != 6 || base.h < 8) return;   // another font: leave it alone
    uint8_t ink[4] = {255, 255, 255, 255};
    for (int j = 0, done = 0; j < base.h && !done; j++)
        for (int i = 0; i < base.w; i++) {
            const int sx = base.x + i, sy = base.y + j;
            if (sx < 0 || sy < 0 || sx >= f.page.w || sy >= f.page.h) continue;
            const uint8_t* p = &f.page.px[(size_t(sy) * f.page.w + sx) * 4];
            if (p[3] >= 128 && p[0] + p[1] + p[2] > 3 * 96) { std::memcpy(ink, p, 4); done = 1; break; }
        }
    static const char* const kM[7] = {"##...##", "###.###", "#######", "##.#.##", "##...##", "##...##", "##...##"};
    static const char* const kW[7] = {"##...##", "##...##", "##...##", "##.#.##", "#######", "###.###", "##...##"};
    const int top = f.page.h, gh = base.h;
    if (f.page.w < 14) return;
    f.page.px.resize(size_t(f.page.w) * (top + gh) * 4, 0);
    f.page.h = top + gh;
    auto put = [&](const char* const* rows, int x0, Glyph& g) {
        for (int j = 0; j < 7; j++)
            for (int i = 0; i < 7; i++)
                if (rows[j][i] == '#') std::memcpy(&f.page.px[(size_t(top + 1 + j) * f.page.w + x0 + i) * 4], ink, 4);
        g.x = x0; g.y = top; g.w = 7; g.h = gh; g.shift = base.shift + 1;
    };
    put(kM, 0, m->second);
    put(kW, 7, w->second);
}

// Per stage: what its rooms (sN, sNbK, sNx) place.
struct StageTotals {
    int shards = 0, moon = 0, cloud = 0, comet = 0, record = 0;
    bool exists = false;
};

class GameData {
public:
    using ReadFn = std::function<size_t(uint64_t off, void* out, size_t n)>;

    // Reads the whole file once (it is ~17 MB) and indexes its chunks.
    bool Open(size_t size, const ReadFn& read) {
        if (size < 16 || size > (256u << 20)) return false;
        d_.resize(size);
        if (read(0, d_.data(), size) != size) { d_.clear(); return false; }
        if (std::memcmp(d_.data(), "FORM", 4) != 0) { d_.clear(); return false; }
        for (size_t p = 8; p + 8 <= d_.size();) {
            uint32_t sz = U32(p + 4);
            if (p + 8 + size_t(sz) > d_.size()) break;
            chunks_[std::string((const char*)&d_[p], 4)] = {p + 8, sz};
            p += 8 + size_t(sz);
        }
        if (!chunks_.count("SPRT") || !chunks_.count("TXTR") || !chunks_.count("ROOM") || !chunks_.count("OBJT")) {
            d_.clear(); return false;
        }
        Index("SPRT", sprites_);
        Index("OBJT", objects_);
        Index("FONT", fonts_);
        rooms_.clear();
        for (uint32_t a : List("ROOM")) rooms_.push_back(Str(U32(a)));
        return true;
    }
    bool ok() const { return !d_.empty(); }
    const std::vector<std::string>& Rooms() const { return rooms_; }
    // An object's index (its place in OBJT, the runner's object_index), -1 when there is none.
    int ObjectIndex(const std::string& name) const {
        auto l = List("OBJT");
        for (size_t i = 0; i < l.size(); i++) if (Str(U32(l[i])) == name) return (int)i;
        return -1;
    }

    // Frame k of a sprite, on a canvas of the sprite's own size (its origin is not applied).
    bool Sprite(const std::string& name, int frame, Image& out, int* origin_x = nullptr, int* origin_y = nullptr) {
        auto it = sprites_.find(name);
        if (it == sprites_.end()) return false;
        const uint32_t a = it->second;
        const int w = (int)U32(a + 4), h = (int)U32(a + 8);
        if (origin_x) *origin_x = (int)I32(a + 0x30);
        if (origin_y) *origin_y = (int)I32(a + 0x34);
        size_t p = a + 0x38;
        if (I32(p) == -1) {  // GMS2 sprite: version, type, speed, speed type, [sequence], [nine-slice]
            uint32_t ver = U32(p + 4), type = U32(p + 8);
            if (type != 0) return false;  // only plain bitmap sprites
            p += 20;
            if (ver >= 2) p += 4;
            if (ver >= 3) p += 4;
        }
        const uint32_t n = U32(p);
        if (n == 0 || n > 4096) return false;
        frame = ((frame % (int)n) + (int)n) % (int)n;
        return Page(U32(p + 4 + 4 * frame), w, h, out);
    }
    int SpriteFrames(const std::string& name) {
        auto it = sprites_.find(name);
        if (it == sprites_.end()) return 0;
        size_t p = it->second + 0x38;
        if (I32(p) == -1) { uint32_t ver = U32(p + 4); p += 20; if (ver >= 2) p += 4; if (ver >= 3) p += 4; }
        return (int)U32(p);
    }

    bool LoadFont(const std::string& name, Font& f) {
        auto it = fonts_.find(name);
        if (it == fonts_.end()) return false;
        const uint32_t a = it->second;
        // name, display name, em size, bold, italic, range start/charset/aa, range end, texture
        // entry, scale x, scale y, ascender offset, ascender, sdf spread, line height, glyphs
        const uint32_t tp = U32(a + 28);
        f.ascender = (int)I32(a + 44);
        f.line_h = (int)I32(a + 52);
        const uint32_t n = U32(a + 56);
        if (n == 0 || n > 4096) return false;
        int bw = 0, bh = 0, sx = 0, sy = 0, tw = 0, th = 0; uint16_t ti = 0;
        if (!Tpag(tp, sx, sy, tw, th, bw, bh, ti)) return false;
        Image* page = Texture(ti);
        if (!page) return false;
        f.page.w = tw; f.page.h = th; f.page.px.assign(size_t(tw) * th * 4, 0);
        for (int y = 0; y < th; y++)
            for (int x = 0; x < tw; x++) {
                int px = sx + x, py = sy + y;
                if (px < 0 || py < 0 || px >= page->w || py >= page->h) continue;
                std::memcpy(&f.page.px[(size_t(y) * tw + x) * 4], &page->px[(size_t(py) * page->w + px) * 4], 4);
            }
        for (uint32_t k = 0; k < n; k++) {
            uint32_t g = U32(a + 60 + 4 * k);
            if (g + 16 > d_.size()) return false;
            Glyph gl;
            uint32_t ch = U16(g);
            gl.x = U16(g + 2); gl.y = U16(g + 4); gl.w = U16(g + 6); gl.h = U16(g + 8);
            gl.shift = (int16_t)U16(g + 10); gl.offset = (int16_t)U16(g + 12);
            f.glyphs[ch] = gl;
        }
        return f.ok();
    }

    // What each stage's rooms place, by stage number (index = N of "sN").
    std::vector<StageTotals> StageTable() {
        std::vector<StageTotals> t(100);
        std::vector<std::string> obj;
        for (uint32_t a : List("OBJT")) obj.push_back(Str(U32(a)));
        auto rl = List("ROOM");
        for (size_t r = 0; r < rl.size(); r++) {
            const std::string& nm = rooms_[r];
            int stage = 0; size_t i = 1; bool bonus = false;
            if (nm.size() < 2 || nm[0] != 's' || nm[1] < '0' || nm[1] > '9') continue;
            while (i < nm.size() && nm[i] >= '0' && nm[i] <= '9') stage = stage * 10 + (nm[i++] - '0');
            if (i < nm.size() && nm[i] == 'b') bonus = true;
            if (stage <= 0 || stage >= (int)t.size()) continue;
            StageTotals& s = t[stage];
            s.exists = true;
            const uint32_t objp = U32(rl[r] + 48);
            const uint32_t n = U32(objp);
            bool moon_here = false;
            for (uint32_t k = 0; k < n && k < 100000; k++) {
                const uint32_t ip = U32(objp + 4 + 4 * k);
                const int32_t oi = I32(ip + 8);
                if (oi < 0 || oi >= (int)obj.size()) continue;
                const std::string& o = obj[oi];
                if (o == "oCometShard") s.shards++;
                else if (o == "oMoonCoin") moon_here = true;
                else if (o == "oCloudCoin") s.cloud = 1;
                else if (o == "oCometCoin") s.comet = 1;
                else if (o == "oRecord") s.record = 1;
                else if (o.find("GrabbyHand_CometShard") != std::string::npos) s.shards++;
                else if (o.find("GrabbyHand_CloudCoin") != std::string::npos) s.cloud = 1;
            }
            if (bonus && moon_here) s.moon++;
        }
        for (auto& s : t)
            if (s.shards > 0) s.shards = 5;  // C-O-M-E-T: a shard may also come from an event
        return t;
    }

private:
    std::vector<uint8_t> d_;
    std::map<std::string, std::pair<size_t, uint32_t>> chunks_;
    std::map<std::string, uint32_t> sprites_, objects_, fonts_;
    std::vector<std::string> rooms_;
    std::map<int, Image> pages_;  // decoded texture pages (dropped by Trim)

public:
    void Trim() { pages_.clear(); }

private:
    uint32_t U32(size_t o) const { if (o + 4 > d_.size()) return 0; uint32_t v; std::memcpy(&v, &d_[o], 4); return v; }
    int32_t I32(size_t o) const { return (int32_t)U32(o); }
    uint16_t U16(size_t o) const { if (o + 2 > d_.size()) return 0; uint16_t v; std::memcpy(&v, &d_[o], 2); return v; }
    std::string Str(uint32_t o) const {
        if (o == 0 || o >= d_.size()) return {};
        size_t e = o; while (e < d_.size() && d_[e]) e++;
        return std::string((const char*)&d_[o], e - o);
    }
    std::vector<uint32_t> List(const char* tag) const {
        std::vector<uint32_t> v;
        auto it = chunks_.find(tag);
        if (it == chunks_.end()) return v;
        uint32_t n = U32(it->second.first);
        for (uint32_t i = 0; i < n && i < 100000; i++) v.push_back(U32(it->second.first + 4 + 4 * i));
        return v;
    }
    void Index(const char* tag, std::map<std::string, uint32_t>& m) {
        for (uint32_t a : List(tag)) m[Str(U32(a))] = a;
    }
    bool Tpag(uint32_t t, int& sx, int& sy, int& sw, int& sh, int& bw, int& bh, uint16_t& ti) const {
        if (t + 22 > d_.size()) return false;
        sx = U16(t); sy = U16(t + 2); sw = U16(t + 4); sh = U16(t + 6);
        bw = U16(t + 16); bh = U16(t + 18); ti = U16(t + 20);
        return true;
    }
    bool Page(uint32_t t, int w, int h, Image& out) {
        if (t + 22 > d_.size()) return false;
        const int sx = U16(t), sy = U16(t + 2), sw = U16(t + 4), sh = U16(t + 6);
        const int tx = U16(t + 8), ty = U16(t + 10);
        const uint16_t ti = U16(t + 20);
        Image* page = Texture(ti);
        if (!page) return false;
        out.w = w; out.h = h; out.px.assign(size_t(w) * h * 4, 0);
        for (int y = 0; y < sh; y++)
            for (int x = 0; x < sw; x++) {
                const int px = sx + x, py = sy + y, dx = tx + x, dy = ty + y;
                if (px >= page->w || py >= page->h || dx >= w || dy >= h) continue;
                std::memcpy(&out.px[(size_t(dy) * w + dx) * 4], &page->px[(size_t(py) * page->w + px) * 4], 4);
            }
        return true;
    }
    Image* Texture(int i) {
        auto c = pages_.find(i);
        if (c != pages_.end()) return &c->second;
        auto tl = List("TXTR");
        if (i < 0 || i >= (int)tl.size()) return nullptr;
        const uint32_t e = tl[i];
        // scaled, generated mips, size of the blob, width, height, index in group, data offset
        const uint32_t len = U32(e + 8), off = U32(e + 24);
        if (off == 0 || size_t(off) + len > d_.size() || len < 12) return nullptr;
        const uint8_t* b = &d_[off];
        std::vector<uint8_t> qoi;
        if (std::memcmp(b, "2zoq", 4) == 0) {
            if (!Bz2::Decode(b + 12, len - 12, qoi)) return nullptr;
            b = qoi.data();
            if (!DecodeQoi(qoi.data(), qoi.size(), pages_[i])) { pages_.erase(i); return nullptr; }
        } else if (std::memcmp(b, "fioq", 4) == 0) {
            if (!DecodeQoi(b, len, pages_[i])) { pages_.erase(i); return nullptr; }
        } else {
            return nullptr;  // (PNG pages do not occur in this game)
        }
        return &pages_[i];
    }
    // GameMaker's QOI variant ("fioq"): its own op codes, colour index hashed by r^g^b^a.
    static bool DecodeQoi(const uint8_t* d, size_t n, Image& img) {
        if (n < 12 || std::memcmp(d, "fioq", 4) != 0) return false;
        const int w = d[4] | (d[5] << 8), h = d[6] | (d[7] << 8);
        uint32_t ln; std::memcpy(&ln, d + 8, 4);
        if (w <= 0 || h <= 0 || w > 8192 || h > 8192) return false;
        const size_t end = std::min<size_t>(n, 12 + size_t(ln));
        img.w = w; img.h = h; img.px.assign(size_t(w) * h * 4, 0);
        uint8_t idx[256] = {0};
        int r = 0, g = 0, b = 0, a = 255; uint32_t run = 0; size_t p = 12;
        uint8_t* o = img.px.data();
        for (size_t i = 0; i < size_t(w) * h; i++, o += 4) {
            if (run > 0) run--;
            else if (p < end) {
                const int b1 = d[p++];
                if ((b1 & 0xc0) == 0x00) {
                    const int k = (b1 & 0x3f) << 2; r = idx[k]; g = idx[k + 1]; b = idx[k + 2]; a = idx[k + 3];
                } else if ((b1 & 0xe0) == 0x40) {
                    run = b1 & 0x1f;
                } else if ((b1 & 0xe0) == 0x60) {
                    if (p >= end) return false;
                    run = ((uint32_t(b1 & 0x1f) << 8) | d[p++]) + 32;
                } else if ((b1 & 0xc0) == 0x80) {
                    r = (r + ((b1 >> 4) & 3) - 2) & 255; g = (g + ((b1 >> 2) & 3) - 2) & 255; b = (b + (b1 & 3) - 2) & 255;
                } else if ((b1 & 0xe0) == 0xc0) {
                    if (p >= end) return false;
                    const int m = (b1 << 8) | d[p++];
                    r = (r + ((m >> 8) & 31) - 16) & 255; g = (g + ((m >> 4) & 15) - 8) & 255; b = (b + (m & 15) - 8) & 255;
                } else if ((b1 & 0xf0) == 0xe0) {
                    if (p + 1 >= end) return false;
                    const int m = (b1 << 16) | (d[p] << 8) | d[p + 1]; p += 2;
                    r = (r + ((m >> 15) & 31) - 16) & 255; g = (g + ((m >> 10) & 31) - 16) & 255;
                    b = (b + ((m >> 5) & 31) - 16) & 255; a = (a + (m & 31) - 16) & 255;
                } else {
                    if (b1 & 8) { if (p >= end) return false; r = d[p++]; }
                    if (b1 & 4) { if (p >= end) return false; g = d[p++]; }
                    if (b1 & 2) { if (p >= end) return false; b = d[p++]; }
                    if (b1 & 1) { if (p >= end) return false; a = d[p++]; }
                }
                const int k = ((r ^ g ^ b ^ a) & 63) << 2;
                idx[k] = (uint8_t)r; idx[k + 1] = (uint8_t)g; idx[k + 2] = (uint8_t)b; idx[k + 3] = (uint8_t)a;
            }
            o[0] = (uint8_t)r; o[1] = (uint8_t)g; o[2] = (uint8_t)b; o[3] = (uint8_t)a;
        }
        return true;
    }
};

} // namespace ws
