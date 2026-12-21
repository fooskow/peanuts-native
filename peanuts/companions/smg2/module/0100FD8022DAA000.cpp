// SPDX-License-Identifier: GPL-3.0-or-later
// Super Mario Galaxy 2 (0100FD8022DAA000, update 1.4.0) dual-screen companion: the Comet Observatory's chart on the second screen, and a trackpad
// for the Star Pointer.
//
// In a galaxy: its name and the mission being played, a chart of its Power Stars (gold where the save holds it, the mission being played ringed), the
// missions found so far by name, and the counters (lives, Star Bits, Power Stars). Elsewhere (Starship Mario, the world maps, the file select): every
// galaxy's stars, the unfinished ones first. Behind it, space.
//
// The middle of the screen is a trackpad for the Star Pointer, which is the touch screen in handheld mode: a finger there moves the pointer from where
// it was (relative, as a laptop's trackpad) or points where the area says (direct), and the game sees a finger on its screen while it is down. The
// host does the input (dm/peanuts/peanuts.c, the "__pn_tp_*" values): this module only says where the area is and how it maps. The button at the top
// right turns it Trackpad -> Direct -> Off.
//
// Live values: smg_live.h (every address is commented with the code it was read from). Names, mission titles and fonts: the player's own RomFS
// (LocalizeData/<language>/...), read on the asset worker the first time a page is drawn. Nothing of the game is in this source or in the package.
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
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
#include "smg_live.h"

namespace {

using namespace smg;

constexpr uint64_t kTitleId = 0x0100FD8022DAA000ull;
constexpr const char* kBuild = "4C4513D976582B4A";   // main of update 1.4.0 (v393216)
constexpr int kW = 1240, kH = 1080;
// the trackpad: 16:9, as the game's screen (1100 x 619), between the header and the counters
constexpr int kTpX = 70, kTpY = 262, kTpW = 1100, kTpH = 619;
constexpr int kModeX = 968, kModeY = 18, kModeW = 252, kModeH = 58;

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
        {"pad_off", "Puntatore dallo schermo inferiore: spento", "Lower-screen pointer: off"},
        {"unknown", "???", "???"},
        {"stars", "Stelle", "Stars"},
        {"galaxies", "Galassie", "Galaxies"},
        {"done", "Completate", "Complete"},
    };
    for (const auto& w : words) if (!std::strcmp(w.k, key)) return it ? w.it : w.en;
    return key;
}

// ---- assets, loaded once on the asset worker ----
struct Assets {
    std::mutex mu;
    bool tried = false, ok = false;
    Lang lang{};
    Font menu, message;
    std::map<std::string, std::u16string> galaxy_name, galaxy_short, scenario_name;
    std::vector<uint8_t> space;   // the backdrop, drawn once
};

Bytes ReadRomfs(const EdenDsmodHostApi* host, const std::string& path) {
    if (!host->read_romfs) return {};
    const size_t size = host->read_romfs(host->userdata, path.c_str(), 0, nullptr, 0);
    if (!size || size > (96u << 20)) return {};
    Bytes b(size);
    size_t got = 0;
    while (got < size) {
        const size_t r = host->read_romfs(host->userdata, path.c_str(), got, b.data() + got, std::min<size_t>(size - got, 32u << 20));
        if (!r) break;
        got += r;
    }
    if (got != size) return {};
    return b;
}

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

bool LoadAssets(Assets& a, const EdenDsmodHostApi* host) {
    if (a.tried) return a.ok;
    a.tried = true;
    a.lang = PickLang();
    const std::string base = std::string("LocalizeData/") + a.lang.dir + "/";
    {
        const Bytes arc = Yaz0(ReadRomfs(host, base + "LayoutData/Font.arc"));
        auto files = Rarc(arc, {"MenuFont64.brfnt", "MessageFont26.brfnt"});
        a.menu.Load(std::move(files["MenuFont64.brfnt"]));
        a.message.Load(std::move(files["MessageFont26.brfnt"]));
    }
    {
        const Bytes arc = Yaz0(ReadRomfs(host, base + "MessageData/SystemMessage.arc"));
        auto files = Rarc(arc, {"GalaxyName.msbt", "GalaxyNameShort.msbt", "ScenarioName.msbt"});
        a.galaxy_name = Msbt(files["GalaxyName.msbt"]);
        a.galaxy_short = Msbt(files["GalaxyNameShort.msbt"]);
        a.scenario_name = Msbt(files["ScenarioName.msbt"]);
    }
    Backdrop(a);
    Log(*host, EDEN_DSMOD_LOG_INFO, "assets (%s): menu font %d (format %d), message font %d (format %d), %zu galaxy names, %zu short, %zu mission names",
        a.lang.dir, a.menu.ok(), a.menu.format(), a.message.ok(), a.message.format(), a.galaxy_name.size(), a.galaxy_short.size(), a.scenario_name.size());
    a.ok = true;   // a missing font or text still draws a page (the shapes and the counters)
    return true;
}

// ---- the page's state: what one image shows ----
struct GalaxyRow { std::string name; int owned = 0, total = 0; std::vector<uint8_t> flags; };
struct Page {
    int kind = 0;          // 0 waiting, 1 in a galaxy, 2 elsewhere (the chart of all galaxies)
    std::string stage;
    int scenario = 0, mode = 0, host_tp = 0;
    std::vector<GalaxyRow> rows;
    bool operator==(const Page& o) const {
        if (kind != o.kind || stage != o.stage || scenario != o.scenario || mode != o.mode || host_tp != o.host_tp || rows.size() != o.rows.size()) return false;
        for (size_t i = 0; i < rows.size(); i++) if (rows[i].name != o.rows[i].name || rows[i].flags != o.rows[i].flags) return false;
        return true;
    }
};
// the counters: an image of their own, so a Star Bit picked up redraws 1120 x 150 pixels and not the page
struct Counters {
    int lives = 0, star_bits = 0, stars = 0;
    bool operator==(const Counters& o) const { return lives == o.lives && star_bits == o.star_bits && stars == o.stars; }
};
constexpr int kCountX = 60, kCountY = 908, kCountW = 1120, kCountH = 150;

std::u16string Name(Assets& a, const std::map<std::string, std::u16string>& m, const std::string& key, const std::string& fallback) {
    const auto it = m.find(key);
    if (it != m.end() && !it->second.empty()) return it->second;
    return U16s(fallback);
}

// procedural icons in the game's colours (no picture of the game is drawn: its own icons are not decoded)
void IconStar(Canvas& c, float cx, float cy, float r, bool owned, bool ring = false) {
    if (ring) { c.Glow(cx, cy, r * 1.9f, Hex(0x70ffe680)); c.Ring(cx, cy, r * 1.35f, 3.f, Hex(0xffffffff)); }
    if (owned) {
        c.Star(cx + 2, cy + 3, r, Hex(0x80000010));
        c.Star(cx, cy, r, Hex(0xff8a5a00));
        c.Star(cx, cy, r * 0.86f, Hex(0xffffc928));
        c.Star(cx - r * 0.08f, cy - r * 0.1f, r * 0.55f, Hex(0xfffff2a0));
    } else {
        c.Star(cx, cy, r, Hex(0x90c8d4ff));
        c.Star(cx, cy, r * 0.8f, Hex(0xff0c1640));
        c.Star(cx, cy, r * 0.8f, Hex(0x40c8d4ff));
    }
}
void IconStarBit(Canvas& c, float cx, float cy, float r) {
    c.Glow(cx, cy, r * 1.8f, Hex(0x5080ffd0));
    c.Shape(cx - r, cy - r, cx + r, cy + r, Hex(0xff40d8c8), [=](float x, float y) { return std::fabs(x - cx) / r + std::fabs(y - cy) / r <= 1; });
    c.Shape(cx - r, cy - r, cx + r, cy + r, Hex(0xffb0fff0), [=](float x, float y) { return std::fabs(x - cx + r * .18f) / (r * .55f) + std::fabs(y - cy + r * .18f) / (r * .55f) <= 1; });
}
void IconLife(Canvas& c, Font& menu, float cx, float cy, float r) {
    c.Circle(cx + 2, cy + 3, r, Hex(0x80000010));
    c.Circle(cx, cy, r, Hex(0xffd8201a));
    c.Circle(cx, cy - r * .12f, r * .55f, Hex(0xffffffff));
    if (menu.ok()) c.TextFit(menu, u"M", cx, cy + r * .2f, r * .011f * 1.15f, r, Hex(0xffd8201a), true);
}

void Counter(Canvas& c, Assets& a, float x, float y, int value, int kind) {
    // kind 0 lives, 1 Star Bits, 2 Power Stars
    if (kind == 0) IconLife(c, a.menu, x + 30, y, 26);
    else if (kind == 1) IconStarBit(c, x + 30, y, 24);
    else IconStar(c, x + 30, y, 27, true);
    char buf[16]; std::snprintf(buf, sizeof buf, a.menu.Has(0xd7) ? "\xc3\x97%d" : "x%d", value);   // ×N, as the game's HUD writes it
    if (a.menu.ok()) c.Text(a.menu, U16s(buf), x + 66, y + 22, 0.56f, Hex(0xffffffff));
}

void Header(Canvas& c, Assets& a, const std::u16string& title, const std::u16string& sub, bool star) {
    if (a.menu.ok()) c.TextFit(a.menu, title, kW / 2.f - 80, 96, 0.78f, 880, Hex(0xffffffff), true);
    if (!sub.empty() && a.message.ok()) {
        const float tw = Canvas::TextWidth(a.message, sub, 0.62f), x = kW / 2.f - 80 - (std::min(tw, 820.f) + (star ? 50 : 0)) / 2;
        if (star) IconStar(c, x + 18, 150, 17, true);
        c.TextFit(a.message, sub, x + (star ? 48 : 0), 166, 0.62f, 820, Hex(0xffeef2ff), false, 3);
    }
}

void ModeButton(Canvas& c, Assets& a, int mode) {
    const Rgba fill = mode == 2 ? Hex(0xc0283a60) : Hex(0xe0142a5a), line = mode == 2 ? Hex(0x806a7ca0) : Hex(0xff7bbfff);
    c.RoundRect(kModeX, kModeY, kModeW, kModeH, 28, fill);
    c.RoundFrame(kModeX, kModeY, kModeW, kModeH, 28, 3, line);
    const char* w = mode == 0 ? "trackpad" : mode == 1 ? "direct" : "off";
    // a small pointer mark: the Star Pointer's ring
    c.Ring(kModeX + 34, kModeY + kModeH / 2.f, 13, 4, mode == 2 ? Hex(0xff8090b0) : Hex(0xffffd94a));
    c.Circle(kModeX + 34, kModeY + kModeH / 2.f, 4, mode == 2 ? Hex(0xff8090b0) : Hex(0xffffd94a));
    if (a.message.ok()) c.TextFit(a.message, U16s(Word(a.lang.code, w)), kModeX + 60, kModeY + 42, 0.5f, kModeW - 74, Hex(0xffffffff), false, 2);
}

void Pad(Canvas& c, Assets& a, const Page& p) {
    if (p.mode == 2 || !p.host_tp) return;
    c.RoundRect(kTpX, kTpY, kTpW, kTpH, 26, Hex(0x260a1840));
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
        IconStar(c, kW / 2.f, 360, 46, true);
        return std::move(c.px);
    }
    ModeButton(c, a, p.mode);
    Pad(c, a, p);
    if (p.kind == 1) {
        const std::u16string g = Name(a, a.galaxy_name, "GalaxyName_" + p.stage, p.stage);
        std::u16string mission;
        if (p.scenario > 0) mission = Name(a, a.scenario_name, "ScenarioName_" + p.stage + std::to_string(p.scenario), "");
        Header(c, a, g, mission, !mission.empty());
        // the galaxy's chart: one star per mission, gold where the save holds it, the one being played ringed
        const GalaxyRow* row = nullptr;
        for (const auto& r : p.rows) if (r.name == p.stage) row = &r;
        if (row && !row->flags.empty()) {
            const int n = int(row->flags.size()); const float step = std::min(70.f, 1000.f / n), x0 = kW / 2.f - step * (n - 1) / 2;
            for (int i = 0; i < n; i++) IconStar(c, x0 + step * i, 222, 22, row->flags[i] & 1, i + 1 == p.scenario);
            // the missions found so far, by name (the others as the game shows them, ???), inside the pad's area, dimmed
            const float lh = std::min(78.f, (kTpH - 110.f) / n);
            for (int i = 0; i < n; i++) {
                const float y = kTpY + 64 + lh * i;
                const bool owned = row->flags[i] & 1, cur = i + 1 == p.scenario;
                IconStar(c, kTpX + 70, y - 12, 18, owned, false);
                std::u16string t = owned || cur ? Name(a, a.scenario_name, "ScenarioName_" + p.stage + std::to_string(i + 1), Word(a.lang.code, "unknown"))
                                                : U16s(Word(a.lang.code, "unknown"));
                if (a.message.ok()) c.TextFit(a.message, t, kTpX + 110, y, 0.55f, kTpW - 170, cur ? Hex(0xffffe680) : owned ? Hex(0xe0ffffff) : Hex(0x80c8d4ff), false, 2);
            }
        }
    } else {
        Header(c, a, Name(a, a.galaxy_name, "GalaxyName_" + p.stage, Word(a.lang.code, "galaxies")), {}, false);
        // every galaxy with stars: the unfinished first, then the finished, in the game's own order
        std::vector<const GalaxyRow*> open, done;
        for (const auto& r : p.rows) { if (!r.total || !r.owned) continue; (r.owned >= r.total ? done : open).push_back(&r); }
        std::vector<const GalaxyRow*> list = open; list.insert(list.end(), done.begin(), done.end());
        const int cols = 2, rows = 9; const float cw = kTpW / 2.f - 20, rh = (kTpH - 60.f) / rows;
        for (size_t i = 0; i < list.size() && i < size_t(cols * rows); i++) {
            const float x = kTpX + 30 + (i / rows) * (cw + 10), y = kTpY + 52 + (i % rows) * rh;
            const auto* r = list[i]; const bool fin = r->owned >= r->total;
            std::u16string nm = Name(a, a.galaxy_short, "GalaxyNameShort_" + r->name, "");
            if (nm.empty()) nm = Name(a, a.galaxy_name, "GalaxyName_" + r->name, r->name);
            IconStar(c, x + 16, y - 12, 15, fin);
            if (a.message.ok()) c.TextFit(a.message, nm, x + 44, y, 0.48f, cw - 150, fin ? Hex(0xb0ffffff) : Hex(0xffffffff), false, 2);
            char buf[16]; std::snprintf(buf, sizeof buf, "%d/%d", r->owned, r->total);
            if (a.menu.ok()) c.TextFit(a.menu, U16s(buf), x + cw - 60, y + 4, 0.36f, 110, fin ? Hex(0xffffd94a) : Hex(0xffffffff), true);
        }
    }
    c.RoundRect(kCountX, kCountY, kCountW, kCountH, 34, Hex(0x700a1236));   // the counters' plate (their image draws over it)
    return std::move(c.px);
}

std::vector<uint8_t> RenderCounters(Assets& a, const Counters& k) {
    Canvas c(kCountW, kCountH);
    Counter(c, a, 60, 77, k.lives, 0);
    Counter(c, a, 430, 77, k.star_bits, 1);
    Counter(c, a, 800, 77, k.stars, 2);
    return std::move(c.px);
}

// ---- the instance ----
struct Instance {
    EdenDsmodHostApi host{};
    std::shared_ptr<Assets> assets = std::make_shared<Assets>();
    std::mutex pages_mu;
    std::map<int, Page> pages;   // version -> page, the last few (load_image draws them on the asset worker)
    std::map<int, Counters> counters;
    Page last;
    Counters last_counters;
    int version = 0, counters_version = 0, ticks = 0, mode = 0, galaxies_at = -1000;
    std::vector<Galaxy> galaxies;
    std::string logged_stage;
    int64_t published_rect = -1, published_mode = -1;
    bool told = false;
};

EdenDsmodBool SupportsBuild(const char* build) {
    return build && strncasecmp(build, kBuild, 16) == 0 ? EDEN_DSMOD_TRUE : EDEN_DSMOD_FALSE;
}

void* Create(const EdenDsmodHostApi* host, const char*) {
    try {
        auto* in = new Instance();
        in->host = *host;
        Log(*host, EDEN_DSMOD_LOG_INFO, "Super Mario Galaxy 2 companion 1.0 for main %s, main at %#llx", kBuild, (unsigned long long)host->main_base);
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

void Sample(void* p, const EdenDsmodHostApi* host) {
    auto* in = static_cast<Instance*>(p);
    try {
        in->ticks++;
        if (in->ticks % 15 != 1) return;   // 4 times a second: the chart changes when a star is got, the counters with the HUD
        const Reader r(host);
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
            Log(*host, EDEN_DSMOD_LOG_INFO, "stage '%s' scenario %d; data %d, lives %d, Star Bits %d, coins %d, %zu galaxies, %d of %d stars; trackpad host %d",
                l.stage.c_str(), l.scenario, l.data, l.lives, l.star_bits, l.coins, in->galaxies.size(), k.stars, total, pg.host_tp);
            in->logged_stage = l.stage;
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
    } catch (...) {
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

EdenDsmodBool LoadImage(void* p, const EdenDsmodHostApi* host, const char* key, void* receiver, EdenDsmodImageSink sink) {
    auto* in = static_cast<Instance*>(p);
    try {
        int v = 0; char kind = 0;
        if (std::sscanf(key, "module:sm2:%c:%d", &kind, &v) != 2 || (kind != 'p' && kind != 'c')) return EDEN_DSMOD_FALSE;
        Page pg; Counters k;
        {
            std::lock_guard<std::mutex> g(in->pages_mu);
            if (kind == 'p') { const auto it = in->pages.find(v); if (it == in->pages.end()) return EDEN_DSMOD_FALSE; pg = it->second; }
            else { const auto it = in->counters.find(v); if (it == in->counters.end()) return EDEN_DSMOD_FALSE; k = it->second; }
        }
        std::shared_ptr<Assets> a = in->assets;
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
