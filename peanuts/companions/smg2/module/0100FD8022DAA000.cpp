// SPDX-License-Identifier: GPL-3.0-or-later
// Super Mario Galaxy 2 (0100FD8022DAA000, update 1.4.0) dual-screen companion: the planet you are on in 3D, the Power Stars, the counters, and a
// trackpad for the Star Pointer, drawn with the game's own pictures and fonts.
//
// In a galaxy: its name and the mission being played; a chart of its Power Stars (the game's star icon, gold where the save holds it, the mission
// being played ringed); the planet Mario is on, in 3D from the game's own models and textures: a planet walked all the way round is seen from above
// Mario and turns under him as he walks; a planet walked on one side only is seen from straight above it, still, with Mario's marker moving over it.
// Elsewhere (Starship Mario, the world maps, the file select): every galaxy's stars, the unfinished ones first. At the bottom, the counters (lives,
// Star Bits, Power Stars) with the HUD's own icons and digits.
//
// The map's area is also a trackpad for the Star Pointer, which is the touch screen in handheld mode: a finger there moves the pointer from where it was
// (relative, as a laptop's trackpad) or points where the area says (direct), and the game sees a finger on its screen while it is down. The host does
// the input (dm/peanuts/peanuts.c, the "__pn_tp_*" values): this module only says where the area is and how it maps. The button at the top right
// turns it Trackpad -> Direct -> Off.
//
// Power: the page is drawn when what it shows changes, the counters when a count changes; the map only while the view moves (Mario walking round a
// planet), at most 7.5 frames a second, and a still map costs nothing. A one-sided planet is drawn once and only Mario's marker is redrawn over it.
//
// Live values: smg_live.h (every address is commented with the code it was read from). Everything drawn of the game comes from the player's own RomFS:
// fonts and names (LocalizeData/<language>/...), the HUD's icons (StationedData/GDDR3.zst, the stationed archive, and the release's high-resolution
// replacements of them in data/texture_replace), the planets (StageData, ObjectData). Nothing of the game is in this source or in the package.
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <list>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <strings.h>
#include <vector>

#include "dsmod_module_abi.h"
#include "dsmod_module_extensions.h"
#include "smg_draw.h"
#include "smg_fmt.h"
#include "smg_j3d.h"
#include "smg_live.h"
#include "smg_raster.h"
#include "smg_tex.h"
#include "smg_world.h"

extern "C" {   // dm/third_party/zstd/zstddeclib.c, linked in (the stationed archive is a zstd frame)
size_t ZSTD_decompress(void* dst, size_t cap, const void* src, size_t size);
unsigned long long ZSTD_getFrameContentSize(const void* src, size_t size);
unsigned ZSTD_isError(size_t code);
}

namespace {

using namespace smg;

constexpr uint64_t kTitleId = 0x0100FD8022DAA000ull;
constexpr const char* kBuild = "4C4513D976582B4A";   // main of update 1.4.0 (v393216)
constexpr int kW = 1240, kH = 1080;
// the map / trackpad: 16:9, as the game's screen (1100 x 619), between the star chart and the counters
constexpr int kTpX = 70, kTpY = 262, kTpW = 1100, kTpH = 619;
constexpr int kModeX = 968, kModeY = 18, kModeW = 252, kModeH = 58;
constexpr int kCountX = 60, kCountY = 908, kCountW = 1120, kCountH = 150;
constexpr float kFov = 40.f;

void Log(const EdenDsmodHostApi& h, uint32_t level, const char* fmt, ...) {
    char buf[512]; va_list ap; va_start(ap, fmt); std::vsnprintf(buf, sizeof buf, fmt, ap); va_end(ap);
    if (h.log) h.log(h.userdata, level, buf);
}

// ---- the player's language: the game's text folder and the companion's own few words ----
struct Lang { const char* dir; const char* code; };
Lang PickLang() {
    const char* l = std::getenv("DM_LANG");
    const std::string s = l ? l : "";
    if (s.rfind("it", 0) == 0) return {"EuItalian", "it"};
    if (s.rfind("fr", 0) == 0) return {"EuFrench", "fr"};
    if (s.rfind("de", 0) == 0) return {"EuGerman", "de"};
    if (s.rfind("es", 0) == 0) return {"EuSpanish", "es"};
    if (s.rfind("nl", 0) == 0) return {"EuDutch", "nl"};
    if (s.rfind("ja", 0) == 0) return {"JpJapanese", "ja"};
    if (s.rfind("ko", 0) == 0) return {"KrKorean", "ko"};
    if (s == "zh-TW" || s == "zh-Hant") return {"AsTradChinese", "zh"};
    if (s.rfind("zh", 0) == 0) return {"CnSimpChinese", "zh"};
    if (s == "en-GB") return {"EuEnglish", "en"};
    return {"UsEnglish", "en"};
}
const char* Word(const char* code, const char* key) {
    const bool it = !std::strcmp(code, "it");
    struct W { const char* k; const char* it; const char* en; };
    static const W words[] = {
        {"wait", "In attesa della partita", "Waiting for the game"},
        {"trackpad", "Trackpad", "Trackpad"},
        {"direct", "Diretto", "Direct"},
        {"off", "Spento", "Off"},
        {"pad_rel", "Trascina per muovere il puntatore", "Drag to move the pointer"},
        {"pad_abs", "Tocca dove vuoi puntare", "Touch where to point"},
        {"unknown", "???", "???"},
        {"galaxies", "Galassie", "Galaxies"},
    };
    for (const auto& w : words) if (!std::strcmp(w.k, key)) return it ? w.it : w.en;
    return key;
}

Bytes ReadRomfs(const EdenDsmodHostApi* host, const std::string& path, uint64_t offset = 0, size_t size = 0) {
    if (!host->read_romfs) return {};
    if (!size) {
        const size_t total = host->read_romfs(host->userdata, path.c_str(), 0, nullptr, 0);
        if (!total || total > (96u << 20) || offset >= total) return {};
        size = total - size_t(offset);
    }
    Bytes b(size);
    size_t got = 0;
    while (got < size) {
        const size_t r = host->read_romfs(host->userdata, path.c_str(), offset + got, b.data() + got, std::min<size_t>(size - got, 32u << 20));
        if (!r) break;
        got += r;
    }
    if (got != size) return {};
    return b;
}

// ---- assets, loaded once on the asset worker ----
// The HUD's icons: the stationed archive's layout textures, and the release's high-resolution replacement of each (its key in MarioGalaxy.hix: found by
// matching every replacement against the layout textures of update 1.4.0; a key it lacks leaves the layout's own texture)
struct IconSpec { const char* arc; const char* tpl; uint64_t hd_key; };
constexpr IconSpec kStar = {"StarCounter.arc", "timg/imiconstar.tpl", 0x52a95d57332bb5b2ull};
constexpr IconSpec kBits = {"StarPieceCounter.arc", "timg/myiconstarpiece.tpl", 0x997efe24f8244da0ull};
constexpr IconSpec kMario = {"PlayerLeft.arc", "timg/mymarios.tpl", 0x4c33dde8bf18bac1ull};

struct Assets {
    std::mutex mu;
    bool tried = false, ok = false;
    Lang lang{};
    Font menu, message, number;
    std::map<std::string, std::u16string> galaxy_name, galaxy_short, scenario_name;
    std::map<std::string, bool> planets;   // the planet table: name -> has a low-detail model
    Image star, bits, mario;
    int hd = 0;
    std::vector<uint8_t> space;   // the backdrop, drawn once
};

void Backdrop(Assets& a) {
    Canvas c(kW, kH);
    c.Gradient(Hex(0xff040820), Hex(0xff0b1a46));
    c.Glow(300, 260, 560, Hex(0x553b1d6e));
    c.Glow(980, 760, 640, Hex(0x4a1e4b9a));
    c.Glow(640, 1080, 520, Hex(0x2c2a7bd0));
    uint32_t seed = 0x5eed1234u;
    const auto rnd = [&seed]() { seed = seed * 1664525u + 1013904223u; return (seed >> 8) / float(1u << 24); };
    for (int i = 0; i < 520; i++) {
        const float x = rnd() * kW, y = rnd() * kH, r = 0.5f + rnd() * rnd() * 1.8f, b = 0.25f + rnd() * 0.75f;
        c.Circle(x, y, r, {255, 255, uint8_t(225 + 30 * rnd()), uint8_t(255 * b)});
    }
    for (int i = 0; i < 9; i++) {   // a few bright stars with a cross of light
        const float x = rnd() * kW, y = rnd() * kH, s = 8 + rnd() * 10;
        c.Glow(x, y, s * 2.2f, Hex(0x60b8d4ff));
        c.Shape(x - s, y - 1.2f, x + s, y + 1.2f, Hex(0xb0ffffff), [=](float px, float py) { return std::fabs(py - y) < 0.9f * (1 - std::fabs(px - x) / s); });
        c.Shape(x - 1.2f, y - s, x + 1.2f, y + s, Hex(0xb0ffffff), [=](float px, float py) { return std::fabs(px - x) < 0.9f * (1 - std::fabs(py - y) / s); });
        c.Circle(x, y, 1.8f, Hex(0xffffffff));
    }
    a.space = std::move(c.px);
}

// The stationed archive (a zstd frame holding a RARC of RARCs)
std::map<std::string, Bytes> Stationed(const EdenDsmodHostApi* host) {
    const Bytes z = ReadRomfs(host, "StationedData/GDDR3.zst");
    if (z.empty()) return {};
    const unsigned long long n = ZSTD_getFrameContentSize(z.data(), z.size());
    if (n == 0 || n > (64ull << 20)) return {};
    Bytes raw(static_cast<size_t>(n));
    const size_t got = ZSTD_decompress(raw.data(), raw.size(), z.data(), z.size());
    if (ZSTD_isError(got) || got != raw.size()) return {};
    return Rarc(raw);
}

Image Icon(const EdenDsmodHostApi* host, const std::map<std::string, Bytes>& stationed, const std::vector<HixEntry>& hix, const IconSpec& spec, int& hd) {
    for (const HixEntry& e : hix) {
        if (e.key != spec.hd_key || e.level != 0) continue;
        const Bytes png = ReadRomfs(host, "data/texture_replace/MarioGalaxy.har", uint64_t(e.offset) + 12, e.size);   // the .har's entries start after its 12-byte header
        Image im = png.empty() ? Image{} : Png(png.data(), png.size());
        if (im.ok()) { hd++; return im; }
    }
    const auto it = stationed.find(spec.arc);
    if (it == stationed.end()) return {};
    auto files = Rarc(Yaz0(it->second), {spec.tpl});
    const auto t = files.find(spec.tpl);
    return t == files.end() ? Image{} : Tpl(t->second, false);
}

bool LoadAssets(Assets& a, const EdenDsmodHostApi* host) {
    if (a.tried) return a.ok;
    a.tried = true;
    a.lang = PickLang();
    const std::string base = std::string("LocalizeData/") + a.lang.dir + "/";
    {
        const Bytes arc = Yaz0(ReadRomfs(host, base + "LayoutData/Font.arc"));
        auto files = Rarc(arc, {"MenuFont64.brfnt", "MessageFont26.brfnt", "NumberFont.brfnt"});
        a.menu.Load(std::move(files["MenuFont64.brfnt"]));
        a.message.Load(std::move(files["MessageFont26.brfnt"]));
        a.number.Load(std::move(files["NumberFont.brfnt"]));
    }
    {
        const Bytes arc = Yaz0(ReadRomfs(host, base + "MessageData/SystemMessage.arc"));
        auto files = Rarc(arc, {"GalaxyName.msbt", "GalaxyNameShort.msbt", "ScenarioName.msbt"});
        a.galaxy_name = Msbt(files["GalaxyName.msbt"]);
        a.galaxy_short = Msbt(files["GalaxyNameShort.msbt"]);
        a.scenario_name = Msbt(files["ScenarioName.msbt"]);
    }
    {
        const auto stationed = Stationed(host);
        const auto hix = Hix(ReadRomfs(host, "data/texture_replace/MarioGalaxy.hix"));
        a.star = Icon(host, stationed, hix, kStar, a.hd);
        a.bits = Icon(host, stationed, hix, kBits, a.hd);
        a.mario = Icon(host, stationed, hix, kMario, a.hd);
        if (const auto it = stationed.find("PlanetMapDataTable.arc"); it != stationed.end()) {
            auto files = Rarc(Yaz0(it->second), {"PlanetMapDataTable.bcsv"});
            if (const auto t = files.find("PlanetMapDataTable.bcsv"); t != files.end()) {
                Bcsv b(t->second);
                for (uint32_t r = 0; r < b.rows(); r++) { const std::string n = b.Str(r, "PlanetName"); if (!n.empty()) a.planets[n] = b.Int(r, "LowFlag") != 0; }
            }
        }
        Log(*host, EDEN_DSMOD_LOG_INFO, "assets: stationed archive %zu files, %d of 3 icons in high resolution (star %dx%d, Star Bit %dx%d, Mario %dx%d), %zu planets",
            stationed.size(), a.hd, a.star.w, a.star.h, a.bits.w, a.bits.h, a.mario.w, a.mario.h, a.planets.size());
    }
    Backdrop(a);
    Log(*host, EDEN_DSMOD_LOG_INFO, "assets (%s): menu font %d (format %d), message font %d (format %d), number font %d (format %d), %zu galaxy names, %zu short, %zu mission names",
        a.lang.dir, a.menu.ok(), a.menu.format(), a.message.ok(), a.message.format(), a.number.ok(), a.number.format(), a.galaxy_name.size(), a.galaxy_short.size(), a.scenario_name.size());
    a.ok = true;   // a missing font, icon or text still draws a page
    return true;
}

// ---- the page's state: what one image shows ----
struct GalaxyRow { std::string name; int owned = 0, total = 0; std::vector<uint8_t> flags; };
struct Page {
    int kind = 0;          // 0 waiting, 1 in a galaxy, 2 elsewhere (the chart of all galaxies)
    std::string stage;
    int scenario = 0, mode = 0, host_tp = 0;
    bool map = false;      // the map is up (the mission list is drawn only without it)
    std::vector<GalaxyRow> rows;
    bool operator==(const Page& o) const {
        if (kind != o.kind || stage != o.stage || scenario != o.scenario || mode != o.mode || host_tp != o.host_tp || map != o.map || rows.size() != o.rows.size()) return false;
        for (size_t i = 0; i < rows.size(); i++) if (rows[i].name != o.rows[i].name || rows[i].flags != o.rows[i].flags) return false;
        return true;
    }
};
// the counters: an image of their own, so a Star Bit picked up redraws 1120 x 150 pixels and not the page
struct Counters {
    int lives = 0, star_bits = 0, stars = 0;
    bool operator==(const Counters& o) const { return lives == o.lives && star_bits == o.star_bits && stars == o.stars; }
};

std::u16string Name(const std::map<std::string, std::u16string>& m, const std::string& key, const std::string& fallback) {
    const auto it = m.find(key);
    if (it != m.end() && !it->second.empty()) return it->second;
    return U16s(fallback);
}

// a Power Star: the HUD's star icon (gold), dimmed and grey where the save lacks it; a procedural star without the icon
void IconStar(Canvas& c, Assets& a, float cx, float cy, float r, bool owned, bool ring = false) {
    if (ring) { c.Glow(cx, cy, r * 1.9f, Hex(0x70ffe680)); c.Ring(cx, cy, r * 1.35f, 3.f, Hex(0xffffffff)); }
    if (a.star.ok()) {
        const float h = r * 2.2f, w = h * a.star.w / a.star.h;
        c.Picture(a.star, cx - w / 2, cy - h / 2, w, h, owned ? 1.f : 0.45f, !owned, owned ? Rgba{255, 255, 255, 255} : Rgba{150, 175, 220, 255});
        return;
    }
    if (owned) { c.Star(cx, cy, r, Hex(0xff8a5a00)); c.Star(cx, cy, r * 0.86f, Hex(0xffffc928)); }
    else { c.Star(cx, cy, r, Hex(0x90c8d4ff)); c.Star(cx, cy, r * 0.8f, Hex(0xff0c1640)); }
}

// a counter: the icon, then ×N in the HUD's number font (its digits are pictures in the game's colours)
void Counter(Canvas& c, Assets& a, float x, float y, int value, const Image& icon) {
    if (icon.ok()) { const float h = 74, w = h * icon.w / icon.h; c.Picture(icon, x + 30 - w / 2, y - h / 2, w, h); }
    char buf[16]; std::snprintf(buf, sizeof buf, "%d", value);
    Font& f = a.number.ok() ? a.number : a.menu;
    float tx = x + 74;
    if (f.Has(0xd7)) tx = c.Text(f, u"\u00d7", tx, y + 26, 0.62f, Hex(0xffffffff));
    else if (a.menu.ok()) tx = c.Text(a.menu, u"\u00d7", tx, y + 22, 0.5f, Hex(0xffffffff));
    if (f.ok()) c.Text(f, U16s(buf), tx + 4, y + 26, 0.62f, Hex(0xffffffff));
}

void Header(Canvas& c, Assets& a, const std::u16string& title, const std::u16string& sub, bool star) {
    if (a.menu.ok()) c.TextFit(a.menu, title, kW / 2.f - 80, 96, 0.78f, 880, Hex(0xffffffff), true);
    if (!sub.empty() && a.message.ok()) {
        const float tw = Canvas::TextWidth(a.message, sub, 0.62f), x = kW / 2.f - 80 - (std::min(tw, 820.f) + (star ? 50 : 0)) / 2;
        if (star) IconStar(c, a, x + 18, 150, 17, true);
        c.TextFit(a.message, sub, x + (star ? 48 : 0), 166, 0.62f, 820, Hex(0xffeef2ff), false, 3);
    }
}

void ModeButton(Canvas& c, Assets& a, int mode) {
    const Rgba fill = mode == 2 ? Hex(0xc0283a60) : Hex(0xe0142a5a), line = mode == 2 ? Hex(0x806a7ca0) : Hex(0xff7bbfff);
    c.RoundRect(kModeX, kModeY, kModeW, kModeH, 28, fill);
    c.RoundFrame(kModeX, kModeY, kModeW, kModeH, 28, 3, line);
    const char* w = mode == 0 ? "trackpad" : mode == 1 ? "direct" : "off";
    c.Ring(kModeX + 34, kModeY + kModeH / 2.f, 13, 4, mode == 2 ? Hex(0xff8090b0) : Hex(0xffffd94a));   // the Star Pointer's ring
    c.Circle(kModeX + 34, kModeY + kModeH / 2.f, 4, mode == 2 ? Hex(0xff8090b0) : Hex(0xffffd94a));
    if (a.message.ok()) c.TextFit(a.message, U16s(Word(a.lang.code, w)), kModeX + 60, kModeY + 42, 0.5f, kModeW - 74, Hex(0xffffffff), false, 2);
}

void Pad(Canvas& c, Assets& a, const Page& p) {
    c.RoundRect(kTpX, kTpY, kTpW, kTpH, 26, Hex(0x260a1840));
    if (p.mode == 2 || !p.host_tp) return;
    c.RoundFrame(kTpX, kTpY, kTpW, kTpH, 26, 2.5f, Hex(0x587bbfff));
    for (int k = 0; k < 4; k++) {   // corner ticks
        const float x = k & 1 ? kTpX + kTpW - 30 : kTpX + 30, y = k & 2 ? kTpY + kTpH - 30 : kTpY + 30;
        c.Circle(x, y, 3, Hex(0x707bbfff));
    }
    if (a.message.ok())
        c.TextFit(a.message, U16s(Word(a.lang.code, p.mode == 0 ? "pad_rel" : "pad_abs")), kTpX + kTpW / 2.f, kTpY + kTpH - 22, 0.42f, kTpW - 80, Hex(0x90c8d4ff), true);
}

std::vector<uint8_t> Render(Assets& a, const Page& p) {
    Canvas c(kW, kH);
    if (a.space.size() == c.px.size()) c.px = a.space; else c.Gradient(Hex(0xff040820), Hex(0xff0b1a46));
    if (p.kind == 0) {
        if (a.menu.ok()) c.TextFit(a.menu, u"SUPER MARIO GALAXY 2", kW / 2.f, 470, 0.95f, 1100, Hex(0xffffffff), true);
        if (a.message.ok()) c.TextFit(a.message, U16s(Word(a.lang.code, "wait")), kW / 2.f, 560, 0.6f, 1000, Hex(0xffc8d4ff), true, 3);
        IconStar(c, a, kW / 2.f, 360, 50, true);
        return std::move(c.px);
    }
    ModeButton(c, a, p.mode);
    Pad(c, a, p);
    if (p.kind == 1) {
        const std::u16string g = Name(a.galaxy_name, "GalaxyName_" + p.stage, p.stage);
        std::u16string mission;
        if (p.scenario > 0) mission = Name(a.scenario_name, "ScenarioName_" + p.stage + std::to_string(p.scenario), "");
        Header(c, a, g, mission, !mission.empty());
        // the galaxy's chart: one star per mission, gold where the save holds it, the one being played ringed
        const GalaxyRow* row = nullptr;
        for (const auto& r : p.rows) if (r.name == p.stage) row = &r;
        if (row && !row->flags.empty()) {
            const int n = int(row->flags.size()); const float step = std::min(70.f, 1000.f / n), x0 = kW / 2.f - step * (n - 1) / 2;
            for (int i = 0; i < n; i++) IconStar(c, a, x0 + step * i, 222, 22, row->flags[i] & 1, i + 1 == p.scenario);
            if (!p.map) {   // no map (it is loading, or this galaxy has no planet the module knows): the missions found so far, by name
                const float lh = std::min(78.f, (kTpH - 110.f) / n);
                for (int i = 0; i < n; i++) {
                    const float y = kTpY + 64 + lh * i;
                    const bool owned = row->flags[i] & 1, cur = i + 1 == p.scenario;
                    IconStar(c, a, kTpX + 70, y - 12, 18, owned);
                    const std::u16string t = owned || cur ? Name(a.scenario_name, "ScenarioName_" + p.stage + std::to_string(i + 1), Word(a.lang.code, "unknown"))
                                                          : U16s(Word(a.lang.code, "unknown"));
                    if (a.message.ok()) c.TextFit(a.message, t, kTpX + 110, y, 0.55f, kTpW - 170, cur ? Hex(0xffffe680) : owned ? Hex(0xe0ffffff) : Hex(0x80c8d4ff), false, 2);
                }
            }
        }
    } else {
        Header(c, a, Name(a.galaxy_name, "GalaxyName_" + p.stage, Word(a.lang.code, "galaxies")), {}, false);
        // every galaxy with stars: the unfinished first, then the finished, in the game's own order
        std::vector<const GalaxyRow*> open, done;
        for (const auto& r : p.rows) { if (!r.total || !r.owned) continue; (r.owned >= r.total ? done : open).push_back(&r); }
        std::vector<const GalaxyRow*> list = open; list.insert(list.end(), done.begin(), done.end());
        const int cols = 2, rows = 9; const float cw = kTpW / 2.f - 20, rh = (kTpH - 60.f) / rows;
        for (size_t i = 0; i < list.size() && i < size_t(cols * rows); i++) {
            const float x = kTpX + 30 + (i / rows) * (cw + 10), y = kTpY + 52 + (i % rows) * rh;
            const auto* r = list[i]; const bool fin = r->owned >= r->total;
            std::u16string nm = Name(a.galaxy_short, "GalaxyNameShort_" + r->name, "");
            if (nm.empty()) nm = Name(a.galaxy_name, "GalaxyName_" + r->name, r->name);
            IconStar(c, a, x + 16, y - 12, 15, fin);
            if (a.message.ok()) c.TextFit(a.message, nm, x + 44, y, 0.48f, cw - 150, fin ? Hex(0xb0ffffff) : Hex(0xffffffff), false, 2);
            char buf[16]; std::snprintf(buf, sizeof buf, "%d/%d", r->owned, r->total);
            Font& f = a.number.ok() ? a.number : a.menu;
            if (f.ok()) c.TextFit(f, U16s(buf), x + cw - 60, y + 4, 0.36f, 110, fin ? Hex(0xffffd94a) : Hex(0xffffffff), true);
        }
    }
    c.RoundRect(kCountX, kCountY, kCountW, kCountH, 34, Hex(0x700a1236));   // the counters' plate (their image draws over it)
    return std::move(c.px);
}

std::vector<uint8_t> RenderCounters(Assets& a, const Counters& k) {
    Canvas c(kCountW, kCountH);
    Counter(c, a, 60, 77, k.lives, a.mario);
    Counter(c, a, 430, 77, k.star_bits, a.bits);
    Counter(c, a, 800, 77, k.stars, a.star);
    return std::move(c.px);
}

// ---- the map ----
// What the timing thread asks the asset worker to draw: the galaxy, the planet, the camera and Mario
struct View {
    int piece = -1;
    Camera cam;
    V3 mario; bool has_mario = false;
};
struct MapShared {
    std::mutex mu;
    std::string want;                        // "<galaxy>:<scenario>" the page is on ("" outside a galaxy)
    std::shared_ptr<const World> world;      // built by the worker for `world_key`
    std::string world_key;
    bool building = false;
    View view;                               // the latest, set by the timing thread
};

// The worker's side: the world being built, the planets' meshes (the last two), the last planet frame (a still camera redraws only the marker)
struct MapWorker {
    std::mutex mu;
    std::list<std::pair<std::string, std::shared_ptr<DrawMesh>>> meshes;
    std::unique_ptr<Frame> planet;           // the planet drawn without the marker
    std::string planet_of;                   // which piece / camera it was drawn for
    std::vector<uint8_t> glow;               // the glow behind the planet: the same for every frame of a piece (the camera keeps it centred, at one size)
    std::string glow_of;
};

std::shared_ptr<DrawMesh> MeshFor(MapWorker& mw, const EdenDsmodHostApi* host, const Piece& p) {
    for (auto it = mw.meshes.begin(); it != mw.meshes.end(); ++it)
        if (it->first == p.name) { auto m = it->second; mw.meshes.splice(mw.meshes.begin(), mw.meshes, it); return m; }
    auto dm = std::make_shared<DrawMesh>();
    if (p.low) {   // the low-detail model, when the planet table says there is one
        auto files = Rarc(Yaz0(ReadRomfs(host, "ObjectData/" + p.name + "Low.arc")), {p.name + "Low.bdl"});
        if (const auto it = files.find(p.name + "Low.bdl"); it != files.end()) dm->mesh = LoadJ3d(it->second, 128);
    }
    if (!dm->mesh.ok()) {
        auto files = Rarc(Yaz0(ReadRomfs(host, "ObjectData/" + p.name + ".arc")), {p.name + ".bdl"});
        if (const auto it = files.find(p.name + ".bdl"); it != files.end()) dm->mesh = LoadJ3d(it->second, 128);
    }
    dm->world = p.world;
    dm->Prepare();
    mw.meshes.emplace_front(p.name, dm);
    while (mw.meshes.size() > 2) mw.meshes.pop_back();
    return dm;
}

constexpr int kMapW = kTpW, kMapH = kTpH;

std::vector<uint8_t> RenderMap(Assets& a, MapWorker& mw, const EdenDsmodHostApi* host, const World& w, const View& v) {
    std::lock_guard<std::mutex> g(mw.mu);
    if (v.piece < 0 || size_t(v.piece) >= w.pieces.size()) return std::vector<uint8_t>(size_t(kMapW) * kMapH * 4, 0);
    const Piece& p = w.pieces[v.piece];
    char sig[256];
    std::snprintf(sig, sizeof sig, "%s %d %.3f %.3f %.3f %.4f %.4f %.4f %.4f %.4f %.4f", p.name.c_str(), v.piece, v.cam.eye.x, v.cam.eye.y, v.cam.eye.z,
                  v.cam.fwd.x, v.cam.fwd.y, v.cam.fwd.z, v.cam.up.x, v.cam.up.y, v.cam.up.z);
    if (!mw.planet || mw.planet_of != sig) {
        auto dm = MeshFor(mw, host, p);
        auto f = std::make_unique<Frame>(kMapW, kMapH);
        // a soft glow behind the planet, the colour of the Observatory's lights
        if (mw.glow_of != p.name) {
            Canvas glow(kMapW, kMapH);
            float sx, sy, z; const V3 c{p.c[0], p.c[1], p.c[2]};
            if (Project(*f, v.cam, c, sx, sy, z)) glow.Glow(sx, sy, p.r * (kMapH * 0.5f / v.cam.tan_half) / z * 1.25f, Hex(0x5a6aa8ff));
            mw.glow = std::move(glow.px); mw.glow_of = p.name;
        }
        f->px = mw.glow;
        const V3 light = Norm(v.cam.up * 0.55f - v.cam.right * 0.35f - v.cam.fwd * 0.75f);
        Draw(*f, *dm, v.cam, light, 0.52f);
        mw.planet = std::move(f); mw.planet_of = sig;
    }
    Canvas c(kMapW, kMapH);
    c.px = mw.planet->px;
    if (v.has_mario) {   // Mario's marker: the HUD's Mario, ringed; dimmed where the planet hides him
        float sx, sy, z;
        if (Project(*mw.planet, v.cam, v.mario, sx, sy, z)) {
            const int ix = std::clamp(int(sx), 0, kMapW - 1), iy = std::clamp(int(sy), 0, kMapH - 1);
            const bool hidden = mw.planet->depth[size_t(iy) * kMapW + ix] < z - p.r * 0.04f;
            const float s = 58, al = hidden ? 0.45f : 1.f;
            c.Glow(sx, sy, s * 0.95f, {255, 236, 140, uint8_t(150 * al)});
            c.Circle(sx + 2, sy + 4, s * 0.52f, {0, 0, 16, uint8_t(110 * al)});
            c.Circle(sx, sy, s * 0.52f, {255, 255, 255, uint8_t(255 * al)});
            if (a.mario.ok()) c.Picture(a.mario, sx - s * 0.46f, sy - s * 0.46f, s * 0.92f, s * 0.92f, al);
            else c.Circle(sx, sy, s * 0.42f, {216, 32, 26, uint8_t(255 * al)});
        }
    }
    return std::move(c.px);
}

// ---- the instance ----
struct Instance {
    EdenDsmodHostApi host{};
    std::shared_ptr<Assets> assets = std::make_shared<Assets>();
    std::shared_ptr<MapShared> map = std::make_shared<MapShared>();
    std::shared_ptr<MapWorker> worker = std::make_shared<MapWorker>();
    std::mutex pages_mu;
    std::map<int, Page> pages;   // version -> page, the last few (load_image draws them on the asset worker)
    std::map<int, Counters> counters;
    Page last;
    Counters last_counters;
    int version = 0, counters_version = 0, map_version = 0, ticks = 0, mode = 0, galaxies_at = -1000;
    std::vector<Galaxy> galaxies;
    std::string logged_stage;
    int64_t published_rect = -1, published_mode = -1;
    bool told = false;
    // the map's camera (timing thread)
    int piece = -1, map_published_at = -1000;
    V3 dir, up{0, 1, 0}, pub_dir, pub_mario;
    bool dir_set = false, map_on = false, pub_valid = false;
    int pub_piece = -1;
    std::string map_key_logged;
    Live live;
};

EdenDsmodBool SupportsBuild(const char* build) {
    return build && strncasecmp(build, kBuild, 16) == 0 ? EDEN_DSMOD_TRUE : EDEN_DSMOD_FALSE;
}

void* Create(const EdenDsmodHostApi* host, const char*) {
    try {
        auto* in = new Instance();
        in->host = *host;
        Log(*host, EDEN_DSMOD_LOG_INFO, "Super Mario Galaxy 2 companion 1.1 for main %s, main at %#llx", kBuild, (unsigned long long)host->main_base);
        return in;
    } catch (...) { return nullptr; }
}
void Destroy(void* p) { delete static_cast<Instance*>(p); }

void PublishPad(Instance* in, const EdenDsmodHostApi* host, bool force) {
    const int64_t rect = in->mode == 2 || in->last.kind == 0 ? 0
        : int64_t(kTpX) | int64_t(kTpY) << 16 | int64_t(kTpW) << 32 | int64_t(kTpH) << 48;
    if (force || rect != in->published_rect) { host->publish_i64(host->userdata, "__pn_tp_rect", rect); in->published_rect = rect; }
    if (force || in->mode != in->published_mode) {
        host->publish_i64(host->userdata, "__pn_tp_mode", in->mode == 1 ? 1 : 0);
        host->publish_i64(host->userdata, "__pn_tp_speed", 100);
        in->published_mode = in->mode;
    }
}

// The planet Mario is on: the one whose model's box he is in or nearest (the smaller box where he is in several: the more particular piece),
// held until another is clearly nearer
int PickPiece(const World& w, V3 m, int cur) {
    const float mw[3] = {m.x, m.y, m.z};
    auto score = [&](const Piece& p) { return BoxDistance(p, mw) + p.r * 0.02f; };   // the radius term: the smaller of two boxes he is inside
    int best = -1; float bs = 1e30f;
    for (size_t i = 0; i < w.pieces.size(); i++) if (w.pieces[i].bounded) { const float s = score(w.pieces[i]); if (s < bs) { bs = s; best = int(i); } }
    if (cur >= 0 && size_t(cur) < w.pieces.size() && best != cur && w.pieces[cur].bounded) {
        const float sc = score(w.pieces[cur]);
        if (sc - bs < 150.f) return cur;   // within 1.5 m of the current one's box: stay
    }
    return best;
}

// The camera for a planet: a round one from above Mario (dir: from the planet's centre toward him, smoothed), a one-sided one from straight above it
Camera CameraFor(const Piece& p, V3 dir, V3 up_hint) {
    const V3 c{p.c[0], p.c[1], p.c[2]};
    const float dist = p.r * 0.86f / std::sin(kFov * 3.14159265f / 360.f);
    return Camera::Look(c + dir * dist, c, up_hint, kFov);
}

void UpdateMap(Instance* in, const EdenDsmodHostApi* host, const Live& l, int kind) {
    MapShared& ms = *in->map;
    const std::string want = kind == 1 && !l.stage.empty() ? l.stage + ":" + std::to_string(l.scenario) : "";
    std::shared_ptr<const World> world;
    {
        std::lock_guard<std::mutex> g(ms.mu);
        ms.want = want;
        if (ms.world_key == want) world = ms.world;
    }
    const bool was_on = in->map_on;
    in->map_on = !want.empty();
    bool publish = in->map_on && (!was_on || !in->told);
    if (world && l.player) {
        const V3 m{l.pos[0], l.pos[1], l.pos[2]};
        const int piece = PickPiece(*world, m, in->piece);
        if (piece >= 0) {
            const Piece& p = world->pieces[piece];
            const V3 c{p.c[0], p.c[1], p.c[2]};
            V3 dir;
            if (p.round) dir = Norm(m - c, in->dir_set ? in->dir : V3{0, 1, 0});
            else { const V3 ax{p.axis[0], p.axis[1], p.axis[2]}; dir = Dot(m - c, ax) >= 0 ? ax : ax * -1.f; }
            const bool fresh = piece != in->piece || !in->dir_set;
            if (fresh) { in->dir = dir; in->up = Norm(Cross(Cross(dir, std::fabs(dir.y) < 0.9f ? V3{0, 1, 0} : V3{0, 0, -1}), dir)); }
            else if (p.round) in->dir = Norm(in->dir * 0.65f + dir * 0.35f, dir);
            else in->dir = dir;
            in->dir_set = true;
            in->up = Norm(in->up - in->dir * Dot(in->up, in->dir), Norm(Cross(in->dir, V3{1, 0, 0})));   // the screen's up, carried along as the view turns
            in->piece = piece;
            View v; v.piece = piece; v.cam = CameraFor(p, in->dir, in->up); v.mario = m; v.has_mario = true;
            {
                std::lock_guard<std::mutex> g(ms.mu);
                ms.view = v;
            }
            // a new frame when the view turned or Mario's marker moved enough to see, at most 7.5 a second
            const float turned = in->pub_valid ? std::acos(std::clamp(Dot(in->pub_dir, in->dir), -1.f, 1.f)) * 57.3f : 999.f;
            const float moved = in->pub_valid ? Len(m - in->pub_mario) / std::max(1.f, p.r) : 999.f;
            if ((piece != in->pub_piece || turned > 0.5f || moved > 0.008f) && in->ticks - in->map_published_at >= 8) publish = true;
            if (in->map_key_logged != p.name) {
                Log(*host, EDEN_DSMOD_LOG_INFO, "map: planet %s (%s, radius %.0f), Mario at %.0f %.0f %.0f", p.name.c_str(), p.round ? "round" : "one-sided", p.r, m.x, m.y, m.z);
                in->map_key_logged = p.name;
            }
        }
    }
    if (publish) {
        in->map_published_at = in->ticks; in->pub_dir = in->dir; in->pub_valid = in->dir_set; in->pub_piece = in->piece;
        if (l.player) in->pub_mario = {l.pos[0], l.pos[1], l.pos[2]};
        char key[64]; std::snprintf(key, sizeof key, "module:sm2:m:%d", ++in->map_version);
        host->publish_text(host->userdata, "sm2.map", key);
    }
    if (!in->map_on) { in->piece = -1; in->dir_set = false; in->pub_valid = false; in->pub_piece = -1; }
    host->publish_i64(host->userdata, "sm2.map_on", in->map_on);
}

// What the page binds, published again on every sample: the runtime clears its snapshot of published values each tick (mod_runtime.cpp), so a value
// published only on the ticks that do work is gone on the others, and its widgets with it: the page, the map and the counters blinked out 14 ticks in
// 15 (1.1.2 on the Thor). The keys stay the same, so no image is drawn again
void Republish(Instance* in, const EdenDsmodHostApi* host) {
    if (!in->told && !in->version) return;   // nothing drawn yet
    char key[64];
    std::snprintf(key, sizeof key, "module:sm2:p:%d", in->version);
    host->publish_text(host->userdata, "sm2.page", key);
    std::snprintf(key, sizeof key, "module:sm2:c:%d", in->counters_version);
    host->publish_text(host->userdata, "sm2.counters", key);
    host->publish_i64(host->userdata, "sm2.counters_on", in->last.kind != 0);
    if (in->map_version) {
        std::snprintf(key, sizeof key, "module:sm2:m:%d", in->map_version);
        host->publish_text(host->userdata, "sm2.map", key);
    }
    host->publish_i64(host->userdata, "sm2.map_on", in->map_on);
    host->publish_i64(host->userdata, "sm2.ready", 1);
}

void SampleWork(Instance* in, const EdenDsmodHostApi* host);
void Sample(void* p, const EdenDsmodHostApi* host) {
    auto* in = static_cast<Instance*>(p);
    try { SampleWork(in, host); } catch (...) {}
    try { Republish(in, host); } catch (...) {}
}
void SampleWork(Instance* in, const EdenDsmodHostApi* host) {
    {
        in->ticks++;
        // the map follows Mario 15 times a second while in a galaxy; the rest 4 times a second
        const bool full = in->ticks % 15 == 1, map_tick = in->ticks % 4 == 1 && in->last.kind == 1;
        if (!full && !map_tick) return;
        const Reader r(host);
        if (!full) {
            Live l = r.Read(false);
            if (l.stage == in->last.stage) UpdateMap(in, host, l, in->last.kind);
            return;
        }
        const bool want_galaxies = in->ticks - in->galaxies_at >= 120 || in->galaxies.empty();   // the galaxies' stars every 2 s
        Live l = r.Read(want_galaxies);
        if (want_galaxies) { in->galaxies = l.galaxies; in->galaxies_at = in->ticks; }
        Page pg; Counters k;
        pg.mode = in->mode;
        pg.host_tp = int(host->get_i64 ? host->get_i64(host->userdata, "__pn_tp_host", 0) : 0);
        int total = 0;
        if (l.system && l.data) {
            pg.stage = l.stage; pg.scenario = l.scenario; k.lives = l.lives; k.star_bits = l.star_bits;
            for (const auto& g : in->galaxies) {
                GalaxyRow row; row.name = g.name; row.flags = g.scenario_flags; row.total = int(g.scenario_flags.size());
                for (uint8_t f : g.scenario_flags) row.owned += f & 1;
                k.stars += row.owned; total += row.total;
                pg.rows.push_back(std::move(row));
            }
            bool galaxy = false;
            for (const auto& row : pg.rows) galaxy |= row.name == l.stage && row.total > 0;
            pg.kind = galaxy ? 1 : 2;
        }
        if (l.stage != in->logged_stage) {
            Log(*host, EDEN_DSMOD_LOG_INFO, "stage '%s' scenario %d; data %d, lives %d, Star Bits %d, coins %d, %zu galaxies, %d of %d stars; player %d at %.0f %.0f %.0f; trackpad host %d",
                l.stage.c_str(), l.scenario, l.data, l.lives, l.star_bits, l.coins, in->galaxies.size(), k.stars, total, l.player, l.pos[0], l.pos[1], l.pos[2], pg.host_tp);
            in->logged_stage = l.stage;
        }
        UpdateMap(in, host, l, pg.kind);
        {
            std::lock_guard<std::mutex> g(in->map->mu);
            pg.map = pg.kind == 1 && in->map->world && in->map->world_key == in->map->want && !in->map->world->pieces.empty();
        }
        const bool changed = !(pg == in->last) || !in->told, counters_changed = !(k == in->last_counters) || !in->told;
        in->last = pg; in->last_counters = k;
        PublishPad(in, host, !in->told || in->ticks % 240 == 1);
        {
            std::lock_guard<std::mutex> g(in->pages_mu);
            if (changed) { in->pages[++in->version] = pg; while (in->pages.size() > 4) in->pages.erase(in->pages.begin()); }
            if (counters_changed) { in->counters[++in->counters_version] = k; while (in->counters.size() > 4) in->counters.erase(in->counters.begin()); }
        }
        char key[64];
        std::snprintf(key, sizeof key, "module:sm2:p:%d", in->version);
        host->publish_text(host->userdata, "sm2.page", key);
        std::snprintf(key, sizeof key, "module:sm2:c:%d", in->counters_version);
        host->publish_text(host->userdata, "sm2.counters", key);
        host->publish_i64(host->userdata, "sm2.counters_on", pg.kind != 0);
        host->publish_i64(host->userdata, "sm2.ready", 1);
        in->told = true;
    }
}

void Tick(void*, const EdenDsmodHostApi*) {}
void Configure(void*, const EdenDsmodHostExtensions*) {}

EdenDsmodBool OnAction(void* p, const char* action, int64_t) {
    auto* in = static_cast<Instance*>(p);
    if (!action || std::strcmp(action, "mode") != 0) return EDEN_DSMOD_FALSE;
    in->mode = (in->mode + 1) % 3;
    in->told = false;   // the next sample draws the button and publishes the trackpad again
    return EDEN_DSMOD_TRUE;
}

// The world of the galaxy and mission the page is on, built on the asset worker (it reads every planet's model once for its bounds)
std::shared_ptr<const World> EnsureWorld(Instance* in, const EdenDsmodHostApi* host, Assets& a) {
    MapShared& ms = *in->map;
    std::string want;
    {
        std::lock_guard<std::mutex> g(ms.mu);
        if (ms.world_key == ms.want) return ms.world;
        if (ms.building) return nullptr;   // another worker is building it
        want = ms.want;
        if (!want.empty()) ms.building = true;
    }
    if (want.empty()) return nullptr;
    const size_t colon = want.rfind(':');
    const std::string galaxy = want.substr(0, colon); const int scenario = std::atoi(want.c_str() + colon + 1);
    const RomfsRead read = [host](const std::string& path) { return ReadRomfs(host, path); };
    auto w = std::make_shared<World>(LoadWorld(read, galaxy, scenario, a.planets));
    Measure(*w, read);
    int round = 0, bounded = 0; for (const auto& p : w->pieces) { round += p.round; bounded += p.bounded; }
    Log(*host, EDEN_DSMOD_LOG_INFO, "map: %s mission %d: %zu planets (%d measured, %d round), %zu gravities", galaxy.c_str(), scenario, w->pieces.size(), bounded, round, w->gravity.size());
    std::lock_guard<std::mutex> g(ms.mu);
    ms.world = w; ms.world_key = want; ms.building = false;
    in->told = false;   // the page learns the map is up (and drops its mission list)
    return w;
}

EdenDsmodBool LoadImage(void* p, const EdenDsmodHostApi* host, const char* key, void* receiver, EdenDsmodImageSink sink) {
    auto* in = static_cast<Instance*>(p);
    try {
        int v = 0; char kind = 0;
        if (std::sscanf(key, "module:sm2:%c:%d", &kind, &v) != 2 || (kind != 'p' && kind != 'c' && kind != 'm')) return EDEN_DSMOD_FALSE;
        std::shared_ptr<Assets> a = in->assets;
        if (kind == 'm') {
            {
                std::lock_guard<std::mutex> g(a->mu);
                LoadAssets(*a, host);
            }
            std::shared_ptr<const World> w = EnsureWorld(in, host, *a);
            View view;
            {
                std::lock_guard<std::mutex> g(in->map->mu);
                view = in->map->view;   // always the newest view, whichever frame was asked for
                if (!w || in->map->world_key != in->map->want) view.piece = -1;
            }
            std::vector<uint8_t> px = w ? RenderMap(*a, *in->worker, host, *w, view) : std::vector<uint8_t>(size_t(kMapW) * kMapH * 4, 0);
            sink(receiver, kMapW, kMapH, px.data(), px.size());
            return EDEN_DSMOD_TRUE;
        }
        Page pg; Counters k;
        {
            std::lock_guard<std::mutex> g(in->pages_mu);
            if (kind == 'p') { const auto it = in->pages.find(v); if (it == in->pages.end()) return EDEN_DSMOD_FALSE; pg = it->second; }
            else { const auto it = in->counters.find(v); if (it == in->counters.end()) return EDEN_DSMOD_FALSE; k = it->second; }
        }
        std::lock_guard<std::mutex> g(a->mu);
        LoadAssets(*a, host);
        if (kind == 'c') { std::vector<uint8_t> px = RenderCounters(*a, k); sink(receiver, kCountW, kCountH, px.data(), px.size()); return EDEN_DSMOD_TRUE; }
        std::vector<uint8_t> px = Render(*a, pg);
        sink(receiver, kW, kH, px.data(), px.size());
        return EDEN_DSMOD_TRUE;
    } catch (...) {
        return EDEN_DSMOD_FALSE;
    }
}

const EdenDsmodModuleApi kModule = {
    EDEN_DSMOD_MODULE_ABI_VERSION, sizeof(EdenDsmodModuleApi), 0, EDEN_DSMOD_MODULE_ABI_HASH,
    kTitleId, "Super Mario Galaxy 2 observatory",
    EDEN_DSMOD_CAP_ROMFS_READ | EDEN_DSMOD_CAP_EXTENSIONS,
    SupportsBuild, Create, Destroy, Sample, Tick,
};

const EdenDsmodModuleExtensions kExtensions = {
    EDEN_DSMOD_EXT_VERSION, sizeof(EdenDsmodModuleExtensions), EDEN_DSMOD_EXT_HASH,
    Configure, OnAction, LoadImage,
};

} // namespace

extern "C" {
__attribute__((visibility("default"))) const EdenDsmodModuleApi* eden_dsmod_get_module(uint32_t v, uint64_t h) {
    return v == EDEN_DSMOD_MODULE_ABI_VERSION && h == EDEN_DSMOD_MODULE_ABI_HASH ? &kModule : nullptr;
}
__attribute__((visibility("default"))) const EdenDsmodModuleExtensions* eden_dsmod_get_extensions(uint32_t v, uint64_t h) {
    return v == EDEN_DSMOD_EXT_VERSION && h == EDEN_DSMOD_EXT_HASH ? &kExtensions : nullptr;
}
}
