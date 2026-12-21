// SPDX-License-Identifier: GPL-3.0-or-later
// The game's own file formats, as the Switch release stores them (everything little-endian there): Yaz0, RARC ("CRAR"), MSBT and BRFNT.
// Read from the player's own RomFS at run time; nothing of the game is in this source or in the package.
#pragma once
#include <cstdint>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace smg {

using Bytes = std::vector<uint8_t>;

inline uint16_t U16(const uint8_t* p) { return uint16_t(p[0] | p[1] << 8); }
inline uint32_t U32(const uint8_t* p) { return uint32_t(p[0] | p[1] << 8 | p[2] << 16 | uint32_t(p[3]) << 24); }
inline uint32_t B32(const uint8_t* p) { return uint32_t(p[0]) << 24 | p[1] << 16 | p[2] << 8 | p[3]; }

// Yaz0: the header's size is big-endian on every platform. Returns the input unchanged when it is not Yaz0
inline Bytes Yaz0(const Bytes& in) {
    if (in.size() < 16 || std::memcmp(in.data(), "Yaz0", 4) != 0) return in;
    const size_t n = B32(&in[4]);
    if (n > (256u << 20)) return {};
    Bytes out; out.reserve(n);
    size_t i = 16;
    while (out.size() < n && i < in.size()) {
        const uint8_t code = in[i++];
        for (int b = 0; b < 8 && out.size() < n; b++) {
            if (code & (0x80 >> b)) { if (i >= in.size()) return {}; out.push_back(in[i++]); continue; }
            if (i + 1 >= in.size()) return {};
            const uint8_t b1 = in[i], b2 = in[i + 1]; i += 2;
            const size_t dist = (size_t(b1 & 15) << 8 | b2) + 1;
            size_t cnt = b1 >> 4;
            if (cnt == 0) { if (i >= in.size()) return {}; cnt = size_t(in[i++]) + 0x12; } else cnt += 2;
            if (dist > out.size()) return {};
            for (size_t k = 0; k < cnt && out.size() < n; k++) out.push_back(out[out.size() - dist]);
        }
    }
    return out.size() == n ? out : Bytes{};
}

// RARC, little-endian on the Switch ("CRAR"): name -> file bytes (paths below the root, "/" separated). `want` (when not empty) keeps only those names
inline std::map<std::string, Bytes> Rarc(const Bytes& d, const std::vector<std::string>& want = {}) {
    std::map<std::string, Bytes> files;
    if (d.size() < 0x40 || std::memcmp(d.data(), "CRAR", 4) != 0) return files;
    const uint32_t data_off = U32(&d[12]) + 0x20;
    const uint8_t* info = &d[0x20];
    const uint32_t nnodes = U32(info), node_off = U32(info + 4) + 0x20, nents = U32(info + 8), ent_off = U32(info + 12) + 0x20, str_off = U32(info + 20) + 0x20;
    const auto str = [&](uint32_t o) -> std::string {
        const size_t a = size_t(str_off) + o; if (a >= d.size()) return {};
        const uint8_t* e = static_cast<const uint8_t*>(std::memchr(&d[a], 0, d.size() - a)); if (!e) return {};
        return std::string(reinterpret_cast<const char*>(&d[a]), size_t(e - &d[a]));
    };
    std::vector<int> stack{0}; std::vector<std::string> paths{""}; int guard = 0;
    while (!stack.empty() && guard++ < 4096) {
        const int ni = stack.back(); stack.pop_back(); const std::string path = paths.back(); paths.pop_back();
        if (uint32_t(ni) >= nnodes || size_t(node_off) + size_t(ni) * 16 + 16 > d.size()) continue;
        const uint8_t* nd = &d[node_off + size_t(ni) * 16];
        const uint32_t cnt = U16(nd + 10), first = U32(nd + 12);
        for (uint32_t e = first; e < first + cnt && e < nents; e++) {
            if (size_t(ent_off) + size_t(e) * 20 + 20 > d.size()) break;
            const uint8_t* en = &d[ent_off + size_t(e) * 20];
            const uint32_t tn = U32(en + 4), a = U32(en + 8), b = U32(en + 12);
            const std::string name = str(tn & 0xffffff);
            if (name.empty() || name == "." || name == "..") continue;
            if ((tn >> 24) & 2) { stack.push_back(int(a)); paths.push_back(path + name + "/"); continue; }
            const std::string full = path + name;
            if (!want.empty()) { bool ok = false; for (const auto& w : want) ok |= (w == full || w == name); if (!ok) continue; }
            if (size_t(data_off) + a + b <= d.size()) files[full] = Bytes(d.begin() + data_off + a, d.begin() + data_off + a + b);
        }
    }
    return files;
}

// MSBT (little-endian): label -> text (UTF-16 code units; the message's control tags taken out)
inline std::map<std::string, std::u16string> Msbt(const Bytes& d) {
    std::map<std::string, std::u16string> out;
    if (d.size() < 0x20 || std::memcmp(d.data(), "MsgStdBn", 8) != 0 || d[8] != 0xff || d[9] != 0xfe) return out;
    std::map<uint32_t, std::string> labels; const uint8_t* txt = nullptr; size_t txt_size = 0;
    size_t o = 0x20;
    while (o + 16 <= d.size()) {
        const uint8_t* s = &d[o]; const uint32_t sz = U32(s + 4); const uint8_t* body = s + 16;
        if (o + 16 + sz > d.size()) break;
        if ((!std::memcmp(s, "LBL1", 4) || !std::memcmp(s, "1LBL", 4)) && sz >= 4) {   // the Switch release stores the section names reversed (a 32-bit swap)
            const uint32_t buckets = U32(body);
            for (uint32_t b = 0; b < buckets && 4 + b * 8 + 8 <= sz; b++) {
                uint32_t n = U32(body + 4 + b * 8), off = U32(body + 8 + b * 8);
                while (n-- && off < sz) {
                    const uint8_t len = body[off];
                    if (off + 1 + len + 4 > sz) break;
                    labels[U32(body + off + 1 + len)] = std::string(reinterpret_cast<const char*>(body + off + 1), len);
                    off += 1 + len + 4;
                }
            }
        } else if (!std::memcmp(s, "TXT2", 4) || !std::memcmp(s, "2TXT", 4)) { txt = body; txt_size = sz; }
        o += 16 + ((sz + 15) & ~size_t(15));
    }
    if (!txt || txt_size < 4) return out;
    const uint32_t count = U32(txt);
    for (const auto& [idx, label] : labels) {
        if (idx >= count || 4 + size_t(idx) * 4 + 4 > txt_size) continue;
        size_t p = U32(txt + 4 + idx * 4);
        const size_t end = idx + 1 < count ? U32(txt + 4 + (idx + 1) * 4) : txt_size;
        std::u16string t;
        while (p + 1 < end && p + 1 < txt_size) {
            const char16_t c = char16_t(U16(txt + p)); p += 2;
            if (c == 0) break;
            if (c == 0x0e) {   // a tag: group, type, parameter bytes
                if (p + 6 > txt_size) break;
                const uint16_t psize = U16(txt + p + 4); p += 6 + psize; continue;
            }
            if (c == 0x0f) { p += 4; continue; }   // a closing tag
            t.push_back(c);
        }
        out[label] = std::move(t);
    }
    return out;
}

// BRFNT (little-endian, "TNFR"): the game's bitmap fonts. Sheets are GX textures as on the Wii (tiled): I4 (format 0), IA4 (2), RGB5A3 (5); a glyph's
// cell is (cell width + 1) x (cell height + 1) on its sheet. Coverage (0..255) and, for IA4, the intensity (white fill, dark outline)
struct Glyph { int16_t left = 0; uint8_t width = 0, advance = 0; int sheet = -1, cx = 0, cy = 0; };
class Font {
public:
    bool ok() const { return !raw_.empty() && cell_w_ > 0; }
    int cell_w() const { return cell_w_; }
    int cell_h() const { return cell_h_; }
    int baseline() const { return baseline_; }
    int line_feed() const { return line_feed_; }
    int format() const { return fmt_; }

    bool Load(Bytes raw) {
        raw_ = std::move(raw);
        if (raw_.size() < 0x40 || std::memcmp(raw_.data(), "TNFR", 4) != 0) { raw_.clear(); return false; }
        size_t o = 0x10;
        while (o + 8 <= raw_.size()) {
            const uint8_t* b = &raw_[o]; const uint32_t sz = U32(b + 4);
            if (sz < 8 || o + sz > raw_.size()) break;
            if (!std::memcmp(b, "FNIF", 4)) { line_feed_ = int8_t(b[9]); default_ = U16(b + 10); }
            else if (!std::memcmp(b, "PLGT", 4)) {
                cell_w_ = b[8]; cell_h_ = b[9]; baseline_ = int8_t(b[10]);
                sheet_size_ = U32(b + 12); sheets_ = U16(b + 16); fmt_ = U16(b + 18); row_ = U16(b + 20); line_ = U16(b + 22);
                sw_ = U16(b + 24); sh_ = U16(b + 26); img_ = U32(b + 28);
            } else if (!std::memcmp(b, "HDWC", 4)) {
                const uint16_t lo = U16(b + 8), hi = U16(b + 10);
                for (uint32_t i = lo; i <= hi && o + 16 + (i - lo) * 3 + 3 <= raw_.size(); i++) {
                    const uint8_t* w = b + 16 + (i - lo) * 3;
                    widths_[i] = {int8_t(w[0]), w[1], w[2]};
                }
            } else if (!std::memcmp(b, "PAMC", 4)) {
                const uint16_t lo = U16(b + 8), hi = U16(b + 10), method = U16(b + 12);
                const uint8_t* m = b + 20;
                if (method == 0) { const uint16_t first = U16(m); for (uint32_t c = lo; c <= hi; c++) map_[c] = uint16_t(first + (c - lo)); }
                else if (method == 1) { for (uint32_t c = lo; c <= hi; c++) { const uint16_t g = U16(m + (c - lo) * 2); if (g != 0xffff) map_[c] = g; } }
                else if (method == 2) { const uint16_t n = U16(m); for (uint32_t k = 0; k < n && 22 + 2 + k * 4 + 4 <= sz; k++) map_[U16(m + 2 + k * 4)] = U16(m + 4 + k * 4); }
            }
            o += sz;
        }
        decoded_.resize(sheets_);
        return ok();
    }
    bool Has(char16_t c) const { return map_.count(c) != 0; }
    // The glyph of a character (the font's default for one it lacks); its sheet decoded on first use
    Glyph Get(char16_t c) {
        auto it = map_.find(c); uint16_t idx = it != map_.end() ? it->second : default_;
        Glyph g; const auto w = widths_.find(idx);
        if (w != widths_.end()) { g.left = w->second.left; g.width = w->second.width; g.advance = w->second.advance; }
        const int per = row_ * line_; if (per <= 0) return g;
        g.sheet = idx / per; const int k = idx % per;
        g.cx = (k % row_) * (cell_w_ + 1); g.cy = (k / row_) * (cell_h_ + 1);
        if (g.sheet >= sheets_ || !Decode(g.sheet)) g.sheet = -1;
        return g;
    }
    // coverage and intensity of a texel of a decoded sheet; a colour font (RGB5A3) keeps its texels' colours
    bool color() const { return fmt_ == 5; }
    const uint8_t* Rgb(int sheet, int x, int y) const { const auto& s = decoded_[sheet]; return &s.rgb[(size_t(y) * sw_ + x) * 3]; }
    uint8_t Alpha(int sheet, int x, int y) const { const auto& s = decoded_[sheet]; return s.a[size_t(y) * sw_ + x]; }
    uint8_t Inten(int sheet, int x, int y) const { const auto& s = decoded_[sheet]; return s.i.empty() ? 255 : s.i[size_t(y) * sw_ + x]; }
    int sheet_w() const { return sw_; }
    int sheet_h() const { return sh_; }

private:
    struct Width { int8_t left; uint8_t width, advance; };
    struct Sheet { std::vector<uint8_t> a, i, rgb; bool done = false; };
    bool Decode(int s) {
        Sheet& out = decoded_[s];
        if (out.done) return !out.a.empty();
        out.done = true;
        const size_t at = size_t(img_) + size_t(s) * sheet_size_;
        if (at + sheet_size_ > raw_.size() || sw_ == 0 || sh_ == 0) return false;
        const uint8_t* src = &raw_[at];
        out.a.assign(size_t(sw_) * sh_, 0);
        if (fmt_ == 0) {   // I4: 8x8 blocks, 4 bits a texel, the high nibble first
            size_t i = 0;
            for (int by = 0; by < sh_; by += 8) for (int bx = 0; bx < sw_; bx += 8)
                for (int y = by; y < by + 8; y++) for (int x = bx; x < bx + 8; x += 2) {
                    if (i >= sheet_size_) return true;
                    const uint8_t v = src[i++];
                    out.a[size_t(y) * sw_ + x] = uint8_t((v >> 4) * 17); out.a[size_t(y) * sw_ + x + 1] = uint8_t((v & 15) * 17);
                }
            return true;
        }
        if (fmt_ == 2) {   // IA4: 8x4 blocks, alpha in the high nibble, intensity in the low
            out.i.assign(size_t(sw_) * sh_, 0);
            size_t i = 0;
            for (int by = 0; by < sh_; by += 4) for (int bx = 0; bx < sw_; bx += 8)
                for (int y = by; y < by + 4; y++) for (int x = bx; x < bx + 8; x++) {
                    if (i >= sheet_size_) return true;
                    const uint8_t v = src[i++];
                    out.a[size_t(y) * sw_ + x] = uint8_t((v >> 4) * 17); out.i[size_t(y) * sw_ + x] = uint8_t((v & 15) * 17);
                }
            return true;
        }
        if (fmt_ == 5) {   // RGB5A3: 4x4 blocks, each texel 16 bits big-endian (the Switch release keeps the Wii's texels)
            out.rgb.assign(size_t(sw_) * sh_ * 3, 0);
            size_t i = 0;
            for (int by = 0; by < sh_; by += 4) for (int bx = 0; bx < sw_; bx += 4)
                for (int y = by; y < by + 4; y++) for (int x = bx; x < bx + 4; x++) {
                    if (i + 1 >= sheet_size_) return true;
                    const uint16_t v = uint16_t(src[i] << 8 | src[i + 1]); i += 2;
                    uint8_t* c = &out.rgb[(size_t(y) * sw_ + x) * 3]; uint8_t& a = out.a[size_t(y) * sw_ + x];
                    if (v & 0x8000) { c[0] = uint8_t((v >> 10 & 31) * 255 / 31); c[1] = uint8_t((v >> 5 & 31) * 255 / 31); c[2] = uint8_t((v & 31) * 255 / 31); a = 255; }
                    else { c[0] = uint8_t((v >> 8 & 15) * 17); c[1] = uint8_t((v >> 4 & 15) * 17); c[2] = uint8_t((v & 15) * 17); a = uint8_t((v >> 12 & 7) * 255 / 7); }
                }
            return true;
        }
        out.a.clear();   // another format: this font is not used
        return false;
    }
    Bytes raw_;
    int cell_w_ = 0, cell_h_ = 0, baseline_ = 0, line_feed_ = 0, fmt_ = -1;
    uint32_t sheet_size_ = 0, img_ = 0; int sheets_ = 0, row_ = 0, line_ = 0, sw_ = 0, sh_ = 0;
    uint16_t default_ = 0;
    std::map<uint32_t, Width> widths_;
    std::map<uint32_t, uint16_t> map_;
    std::vector<Sheet> decoded_;
};

// UTF-8 to UTF-16 (the module's own strings)
inline std::u16string U16s(const std::string& s) {
    std::u16string o; size_t i = 0;
    while (i < s.size()) {
        uint32_t c = uint8_t(s[i]); int n = c < 0x80 ? 0 : c < 0xe0 ? 1 : c < 0xf0 ? 2 : 3;
        c &= n == 0 ? 0x7f : n == 1 ? 0x1f : n == 2 ? 0x0f : 0x07;
        for (int k = 0; k < n && i + 1 + k < s.size(); k++) c = c << 6 | (uint8_t(s[i + 1 + k]) & 0x3f);
        i += 1 + n; o.push_back(char16_t(c < 0x10000 ? c : 0xfffd));
    }
    return o;
}

} // namespace smg
