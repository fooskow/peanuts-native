// SPDX-License-Identifier: GPL-3.0-or-later
// Windswept (0100B3202490A000, update 1.0.2) dual-screen companion: a collectibles hub.
//
// In a stage: which C-O-M-E-T letters, Moon Coins (one per bonus room), Cloud Coin and Comet Coin
// the stage holds, collected or still missing, with the world's other stages below. On the world
// map: the same for the stage under the cursor and the world at a glance. Elsewhere: the whole
// collection. The leader of the moment stands beside it, animated with the game's own sprite.
//
// Live values come from the game's GameMaker globals (ws_live.h); pictures and fonts from the
// player's own romfs:/game.win (ws_gm.h). The module publishes one text, "ws.page", a module:
// image key that carries the whole state; load_image draws that page on the asset worker.
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "dsmod_module_abi.h"
#include "dsmod_module_extensions.h"
#include "ws_draw.h"
#include "ws_gm.h"
#include "ws_live.h"

namespace {

constexpr uint64_t kTitleId = 0x0100B3202490A000ull;
constexpr const char* kBuild = "B0A854D40EBE23AA";
constexpr int kLogicalW = 248, kLogicalH = 216, kScale = 5;  // 1240 x 1080 on the panel

// The world map's stages, in the order of the map's markers (the w1..w8 rooms' creation code
// gives each marker its target room). A stage reached another way (a boss, a secret exit) is
// appended to the world it belongs to.
const std::vector<std::vector<int>> kWorlds = {
    {},
    {1, 2, 3, 5, 4, 6, 7, 8, 9, 61},
    {11, 12, 13, 14, 15, 16, 17, 18, 10, 19},
    {20, 21, 22, 23, 24, 25, 26},
    {27, 28, 29, 30, 32, 31, 33, 34, 35},
    {36, 37, 38, 39, 40, 41, 42},
    {44, 43},
    {45, 46, 47, 48, 49},
    {50, 51, 52, 53, 54, 55, 56, 57, 58, 59, 60, 62},
};
int WorldOf(int stage) {
    for (size_t w = 1; w < kWorlds.size(); w++)
        for (int s : kWorlds[w]) if (s == stage) return (int)w;
    return 0;
}

// One stage's collection, live.
struct StageLive {
    uint32_t shards = 0, moon = 0;
    int cloud = 0, comet = 0;
};

// Pictures and fonts, loaded once on the asset worker.
struct Assets {
    std::mutex mu;
    bool tried = false, ok = false;
    ws::GameData gm;
    std::map<std::string, ws::Image> img;
    std::map<std::string, std::vector<ws::Image>> anim;   // the leader's idle animations
    ws::Font menu;
    std::vector<ws::StageTotals> totals;
    std::vector<std::string> rooms;
    int obj[7] = {-1, -1, -1, -1, -1, -1, -1};   // oCometShard, oMoonCoin, oCloudCoin, oCometCoin, oPlayer1, oPlayer2, oGUI_Overworld
};

enum { kObjShard, kObjMoon, kObjCloud, kObjComet, kObjP1, kObjP2, kObjMapGui };

// A collectible instance seen alive in the room being played.
struct Seen { int obj = -1, number = -1; bool collected_before = false; };

struct Instance {
    EdenDsmodHostApi host{};
    ws::Live live;
    std::shared_ptr<Assets> assets = std::make_shared<Assets>();
    std::mutex tables_mu;
    std::vector<ws::StageTotals> totals;
    std::vector<std::string> rooms;
    std::atomic<bool> tables_ready{false};
    std::atomic<int> idle_frames[2] = {{40}, {35}};
    uint64_t ticks = 0;
    std::string last_key;
    int mode = 0, leader = 0;
    bool logged_shapes = false, logged_ids = false;
    int last_room = -2;
    std::string last_leader_log, last_row_log, last_trace, last_raw;
    int traces = 0;
    uint64_t reads = 0;
    int mismatch_logs = 0;
    int hud_patched = -1, hud_checks = 0;   // the main screen bar's nops seen (kHudSites)
    int obj[7] = {-1, -1, -1, -1, -1, -1, -1};
    std::string last_gui_log;
    // This visit of a stage: what was picked up and is not in the game's arrays yet (the game
    // writes them when the stage is finished: the owner's test of 1.0.4)
    int run_stage = 0, run_room = -1;
    std::map<uint64_t, Seen> alive;        // collectibles alive in the current room, by instance
    StageLive run;                         // picked up during this visit
    int shard_min = 99;                    // the lowest coinNumber seen: 0-based or 1-based letters
    std::string last_scan_log;
};

// To the host's log and to stderr: Peanuts Native sends the runtime's log to logcat only, while the
// app's own log file (the one a player can send) is the game's stderr.
void Log(const EdenDsmodHostApi& h, uint32_t level, const char* fmt, ...) {
    char buf[1024];
    va_list ap; va_start(ap, fmt); std::vsnprintf(buf, sizeof buf, fmt, ap); va_end(ap);
    std::string m = std::string("[windswept] ") + buf;
    if (h.log) h.log(h.userdata, level, m.c_str());
    std::fprintf(stderr, "%s\n", m.c_str());
}

// ---- State <-> key -------------------------------------------------------------------------

struct PageState {
    int mode = 0;         // 0 stand-by, 1 stage, 2 world map
    int world = 0, stage = 0, ch = 0, ready = 0, live_ok = 1;
    std::vector<std::pair<int, StageLive>> stages;  // the world's stages
    int tot[5] = {0, 0, 0, 0, 0};   // collected: letters, moon, cloud, comet, sun
    int max[5] = {0, 0, 0, 0, 1};   // in the game
};

std::string Encode(const PageState& s) {
    char b[96];
    std::snprintf(b, sizeof b, "module:ws:p:2:%d:%d:%d:%d:%d:", s.mode, s.world, s.stage, s.ch, s.ready + 2 * (1 - s.live_ok));
    std::string k = b;
    for (int i = 0; i < 5; i++) { std::snprintf(b, sizeof b, "%d/%d,", s.tot[i], s.max[i]); k += b; }
    k += ":";
    for (auto& st : s.stages) {
        std::snprintf(b, sizeof b, "%d.%x.%x.%d.%d;", st.first, st.second.shards, st.second.moon, st.second.cloud, st.second.comet);
        k += b;
    }
    return k;
}

bool Decode(const std::string& key, PageState& s) {
    const char* p = key.c_str();
    if (std::strncmp(p, "module:ws:p:2:", 14) != 0) return false;
    p += 14;
    if (std::sscanf(p, "%d:%d:%d:%d:%d:", &s.mode, &s.world, &s.stage, &s.ch, &s.ready) != 5) return false;
    s.live_ok = (s.ready & 2) ? 0 : 1; s.ready &= 1;
    for (int i = 0; i < 5 && p; i++) p = std::strchr(p, ':') ? std::strchr(p, ':') + 1 : nullptr;
    if (!p) return false;
    for (int i = 0; i < 5; i++) {
        if (std::sscanf(p, "%d/%d,", &s.tot[i], &s.max[i]) != 2) return false;
        p = std::strchr(p, ','); if (!p) return false; p++;
    }
    if (*p != ':') return false;
    p++;
    while (*p) {
        int n, cl, co; unsigned sh, mo;
        if (std::sscanf(p, "%d.%x.%x.%d.%d;", &n, &sh, &mo, &cl, &co) != 5) break;
        s.stages.push_back({n, StageLive{sh, mo, cl, co}});
        p = std::strchr(p, ';'); if (!p) break; p++;
    }
    return true;
}

// ---- Assets ---------------------------------------------------------------------------------

const char* kSprites[] = {
    "sBackground_2_Cloudscape1", "sScenery_CloudPlatform_1", "sDuck_Idle", "sTurtle_Idle",
    "sCometShard1", "sCometShard2", "sCometShard3", "sCometShard4", "sCometShard5",
    "sGUI_Icon_MoonCoin", "sGUI_Stencil_MoonCoin", "sGUI_Icon_CloudCoin", "sGUI_Stencil_CloudCoin",
    "sGUI_Icon_CometCoin", "sGUI_Stencil_CometCoin", "sGUI_Icon_SunCoin", "sGUI_Stencil_SunCoin",
    "sGUI_Icon_CometLetters", "sGUI_ConditionMet", "sMarker", "sMarker_Incomplete", "sMarker_Boss",
    "sOverworld_Duck", "sOverworld_Turtle",
    "sOverworld_W1_Rear", "sOverworld_W2_Rear", "sOverworld_W3_Rear", "sOverworld_W4_Rear",
    "sOverworld_W5_Rear", "sOverworld_W6_Rear", "sOverworld_W7_Rear", "sOverworld_W8_Rear",
};

bool LoadAssets(Assets& a, const EdenDsmodHostApi* host) {
    if (a.tried) return a.ok;
    a.tried = true;
    const size_t size = host->read_romfs ? host->read_romfs(host->userdata, "game.win", 0, nullptr, 0) : 0;
    if (!size) { Log(*host, EDEN_DSMOD_LOG_ERROR, "romfs:/game.win is not readable: no pictures"); return false; }
    auto rd = [host](uint64_t off, void* out, size_t n) -> size_t {
        size_t got = 0;
        while (got < n) {   // the host caps one read at 64 MiB
            size_t step = std::min<size_t>(n - got, 32u << 20);
            size_t r = host->read_romfs(host->userdata, "game.win", off + got, (uint8_t*)out + got, step);
            if (r == 0) break;
            got += r;
        }
        return got;
    };
    if (!a.gm.Open(size, rd)) { Log(*host, EDEN_DSMOD_LOG_ERROR, "game.win (%zu bytes) did not parse", size); return false; }
    int missing = 0;
    for (const char* s : kSprites) {
        ws::Image im;
        if (a.gm.Sprite(s, 0, im)) a.img[s] = std::move(im); else missing++;
    }
    for (const char* n : {"sDuck_Idle", "sTurtle_Idle"}) {
        const int frames = std::min(64, a.gm.SpriteFrames(n));
        for (int k = 0; k < frames; k++) { ws::Image im; if (a.gm.Sprite(n, k, im)) a.anim[n].push_back(std::move(im)); }
    }
    const bool font = a.gm.LoadFont("fMenu", a.menu);
    ws::SymmetricMW(a.menu);
    a.totals = a.gm.StageTable();
    a.rooms = a.gm.Rooms();
    const char* objs[7] = {"oCometShard", "oMoonCoin", "oCloudCoin", "oCometCoin", "oPlayer1", "oPlayer2", "oGUI_Overworld"};
    for (int i = 0; i < 7; i++) a.obj[i] = a.gm.ObjectIndex(objs[i]);
    a.gm.Trim();   // the decoded texture pages (tens of MB) are not needed any more
    a.ok = font;
    Log(*host, EDEN_DSMOD_LOG_INFO, "game.win: %zu rooms, %zu pictures (%d missing), idle frames %zu/%zu, font %s", a.rooms.size(), a.img.size(), missing,
        a.anim["sDuck_Idle"].size(), a.anim["sTurtle_Idle"].size(), font ? "ok" : "MISSING");
    return a.ok;
}

// ---- Drawing --------------------------------------------------------------------------------
// The page is drawn at the game's pixel size (248 x 216) and scaled x5, so every sprite and the
// game's menu font stay crisp. Colours come from the game's own UI (its dark plum outline, cream
// cards, gold for what is complete).

const ws::Rgba kInk = ws::Hex(0xFF2B1D3A), kCream = ws::Hex(0xF0FFF6DE), kLight = ws::Hex(0xFFFFFFFF),
               kGold = ws::Hex(0xFFF2B233), kGoldDark = ws::Hex(0xFFB8741A), kWhite = ws::Hex(0xFFFFFFFF),
               kGhost = ws::Hex(0x402B1D3A), kDim = ws::Hex(0xFF8A7B98), kSkyTop = ws::Hex(0xFF3E8FD8),
               kSkyLow = ws::Hex(0xFFAEE1F5), kSocket = ws::Hex(0x262B1D3A), kBar = ws::Hex(0x332B1D3A),
               kGreen = ws::Hex(0xFF5DBB63), kHeader = ws::Hex(0xE62B1D3A);

const ws::Image* Img(Assets& a, const std::string& n) {
    auto it = a.img.find(n);
    return it != a.img.end() && it->second.ok() ? &it->second : nullptr;
}

int TextW(ws::Canvas& c, Assets& a, const std::string& s) { return c.TextW(a.menu, s); }
void Txt(ws::Canvas& c, Assets& a, const std::string& s, int x, int y, ws::Rgba col) { c.Solid(a.menu, s, x, y, col); }
void TxtC(ws::Canvas& c, Assets& a, const std::string& s, int cx, int y, ws::Rgba col) { Txt(c, a, s, cx - TextW(c, a, s) / 2, y, col); }
void TxtR(ws::Canvas& c, Assets& a, const std::string& s, int rx, int y, ws::Rgba col) { Txt(c, a, s, rx - TextW(c, a, s), y, col); }
// White text with the game's dark outline, for text over pictures.
void Outlined(ws::Canvas& c, Assets& a, const std::string& s, int x, int y, int k = 1) { c.Big(a.menu, s, x, y, k, kWhite, kInk); }
void OutlinedC(ws::Canvas& c, Assets& a, const std::string& s, int cx, int y, int k = 1) { Outlined(c, a, s, cx - TextW(c, a, s) * k / 2, y, k); }

int Bits(uint32_t v) { int n = 0; while (v) { n += v & 1; v >>= 1; } return n; }

const StageLive* Find(const PageState& s, int stage) {
    for (auto& st : s.stages) if (st.first == stage) return &st.second;
    return nullptr;
}
ws::StageTotals TotalsOf(Assets& a, int stage) { return stage > 0 && stage < (int)a.totals.size() ? a.totals[stage] : ws::StageTotals{}; }
void Counts(const ws::StageTotals& t, const StageLive& v, int& got, int& all) {
    got = std::min(Bits(v.shards & 31), t.shards) + std::min(Bits(v.moon), t.moon) + (t.cloud ? v.cloud : 0) + (t.comet ? v.comet : 0);
    all = t.shards + t.moon + t.cloud + t.comet;
}

void Bar(ws::Canvas& c, int x, int y, int w, int got, int all) {
    c.Pill(x, y, w, 5, kBar, kInk);
    if (all > 0 && got > 0) {
        const int fw = std::max(3, (w - 2) * std::min(got, all) / all);
        c.Fill(x + 1, y + 1, fw, 3, got >= all ? kGold : kGreen);
        c.Fill(x + 1, y + 1, fw, 1, kLight);
    }
}

void Background(ws::Canvas& c, Assets& a, int world) {
    c.Gradient(kSkyTop, kSkyLow);
    const ws::Image* map = world > 0 ? Img(a, "sOverworld_W" + std::to_string(world) + "_Rear") : nullptr;
    if (map) {   // the world's own map, centred, under a plum veil so the cards read well
        c.DrawPart(*map, (map->w - c.w) / 2, std::max(0, (map->h - c.h) / 2), c.w, c.h, std::max(0, (c.w - map->w) / 2), std::max(0, (c.h - map->h) / 2));
        for (int y = 0; y < c.h; y++) c.Fill(0, y, c.w, 1, {0x2B, 0x1D, 0x3A, uint8_t(110 + 60 * y / c.h)});
    } else if (auto* bg = Img(a, "sBackground_2_Cloudscape1")) {
        c.Draw(*bg, (c.w - bg->w) / 2, c.h - bg->h + 20);
    }
}

void Header(ws::Canvas& c, Assets& a, const std::string& title, const std::string& left, const std::string& right) {
    c.Fill(0, 0, c.w, 25, kHeader);
    c.Fill(0, 25, c.w, 1, kGold);
    OutlinedC(c, a, title, c.w / 2, 3, 2);
    if (!left.empty()) Txt(c, a, left, 6, 8, kGold);
    if (!right.empty()) TxtR(c, a, right, c.w - 6, 8, kGold);
}

// A collectible in its socket: the game's colour icon when collected (with the game's own tick),
// the HUD's stencil, or a faint silhouette, when it is still out there.
void Socket(ws::Canvas& c, Assets& a, const std::string& on, const std::string& off, bool got, int x, int y, int size) {
    c.Pill(x, y, size, size, got ? ws::Hex(0x30F2B233) : kSocket, got ? kGoldDark : ws::Hex(0x802B1D3A));
    const ws::Image* i = Img(a, got ? on : (off.empty() ? on : off));
    if (!i) return;
    const int ix = x + (size - i->w) / 2, iy = y + (size - i->h) / 2;
    if (got || !off.empty()) c.Draw(*i, ix, iy);
    else c.Silhouette(*i, ix, iy, 1, kGhost);
    if (got) if (auto* tick = Img(a, "sGUI_ConditionMet")) c.Draw(*tick, x + size - tick->w + 2, y + size - tick->h + 2);
}

void HeroStage(ws::Canvas& c, Assets& a, int ch, int x, int y, int w) {
    // the leader stands on a cloud (the animated sprite is its own widget, over this page)
    if (auto* cloud = Img(a, "sScenery_CloudPlatform_1")) c.DrawPart(*cloud, (cloud->w - w) / 2, 8, w, 40, x, y + 68);
    const std::string name = ch == 1 ? "CHECKERS" : "MARBLES";
    const int tw = TextW(c, a, name) + 12;
    c.Pill(x + (w - tw) / 2, y + 91, tw, 15, kCream, kInk);
    TxtC(c, a, name, x + w / 2, y + 93, kInk);
    const int lw = TextW(c, a, "LEADER") + 10;
    c.Pill(x + (w - lw) / 2, y, lw, 14, kGold, kInk);
    TxtC(c, a, "LEADER", x + w / 2, y + 2, kInk);
}

void StageCard(ws::Canvas& c, Assets& a, const PageState& s, int stage, int x, int y, int w, int h) {
    c.Panel(x, y, w, h, kCream, kInk, kLight);
    const ws::StageTotals t = TotalsOf(a, stage);
    const StageLive* l = Find(s, stage);
    const StageLive v = l ? *l : StageLive{};
    int got, all; Counts(t, v, got, all);
    char buf[48];
    std::snprintf(buf, sizeof buf, "STAGE %d", stage);
    Txt(c, a, buf, x + 7, y + 5, kInk);
    if (all > 0) {
        std::snprintf(buf, sizeof buf, "%d/%d", got, all);
        TxtR(c, a, buf, x + w - 7, y + 5, got >= all ? kGoldDark : kInk);
        Bar(c, x + 7, y + 17, w - 14, got, all);
    }
    if (t.shards == 0 && t.moon == 0 && t.comet == 0) {
        if (t.cloud) {
            TxtC(c, a, "BOSS STAGE", x + w / 2, y + 30, kDim);
            Socket(c, a, "sGUI_Icon_CloudCoin", "sGUI_Stencil_CloudCoin", v.cloud != 0, x + w / 2 - 14, y + 44, 28);
        } else {
            TxtC(c, a, "NOTHING TO COLLECT", x + w / 2, y + h / 2, kDim);
        }
        return;
    }
    // C-O-M-E-T: the game's spinning shard, collected or as a faint silhouette
    const int sw = 28, sx0 = x + (w - sw * 5) / 2 - 2;
    for (int k = 0; k < 5; k++) {
        const bool g = (v.shards >> k) & 1;
        const ws::Image* sh = Img(a, "sCometShard" + std::to_string(k + 1));
        if (!sh) continue;
        if (g) c.Draw(*sh, sx0 + k * sw, y + 24);
        else c.Silhouette(*sh, sx0 + k * sw, y + 24, 1, kGhost);
    }
    // the bonus row: a socket per Moon Coin, then the Cloud and Comet Coins
    struct Group { const char* label; int n; std::string on, off; uint32_t bits; };
    std::vector<Group> gs;
    if (t.moon) gs.push_back({"MOON", t.moon, "sGUI_Icon_MoonCoin", "sGUI_Stencil_MoonCoin", v.moon});
    if (t.cloud) gs.push_back({"CLOUD", 1, "sGUI_Icon_CloudCoin", "sGUI_Stencil_CloudCoin", uint32_t(v.cloud)});
    if (t.comet) gs.push_back({"COMET", 1, "sGUI_Icon_CometCoin", "sGUI_Stencil_CometCoin", uint32_t(v.comet)});
    const int sock = 18, gap = 2, sep = 6;
    int total_w = 0;
    for (auto& g : gs) total_w += std::max(g.n * (sock + gap) - gap, TextW(c, a, g.label));
    total_w += sep * ((int)gs.size() - 1);
    int gx = x + (w - total_w) / 2;
    const int gy = y + 62;
    for (auto& g : gs) {
        const int gw = std::max(g.n * (sock + gap) - gap, TextW(c, a, g.label));
        TxtC(c, a, g.label, gx + gw / 2, gy, kDim);
        const int ix = gx + (gw - (g.n * (sock + gap) - gap)) / 2;
        for (int k = 0; k < g.n; k++) Socket(c, a, g.on, g.off, (g.bits >> k) & 1, ix + k * (sock + gap), gy + 11, sock);
        gx += gw + sep;
    }
}

void WorldPath(ws::Canvas& c, Assets& a, const PageState& s, int x, int y, int w, int h) {
    c.Panel(x, y, w, h, kCream, kInk, kLight);
    if (s.world <= 0 || s.world >= (int)kWorlds.size()) return;
    const auto& list = kWorlds[s.world];
    int wg = 0, wa = 0;
    for (int st : list) { const StageLive* l = Find(s, st); int g, al; Counts(TotalsOf(a, st), l ? *l : StageLive{}, g, al); wg += g; wa += al; }
    char buf[48];
    std::snprintf(buf, sizeof buf, "WORLD %d", s.world);
    const int lx = x + 7 + TextW(c, a, buf) + 6;
    Txt(c, a, buf, x + 7, y + 5, kInk);
    std::snprintf(buf, sizeof buf, "%d/%d", wg, wa);
    const int rx = x + w - 7 - TextW(c, a, buf) - 6;
    TxtR(c, a, buf, x + w - 7, y + 5, wa && wg >= wa ? kGoldDark : kInk);
    if (rx - lx > 12) Bar(c, lx, y + 7, rx - lx, wg, wa);
    const int n = (int)list.size(); if (!n) return;
    const int step = std::min(26, (w - 16) / std::max(1, n - 1)), x0 = x + (w - step * (n - 1)) / 2, my = y + 36;
    // the dotted path between the markers, as on the world map
    for (int i = 0; i + 1 < n; i++)
        for (int px = x0 + i * step + 8; px < x0 + (i + 1) * step - 7; px += 3) c.Fill(px, my, 2, 2, ws::Hex(0xA02B1D3A));
    for (int i = 0; i < n; i++) {
        const int st = list[i], cx = x0 + i * step;
        const ws::StageTotals t = TotalsOf(a, st);
        const StageLive* l = Find(s, st);
        int g, al; Counts(t, l ? *l : StageLive{}, g, al);
        const bool boss = t.shards == 0 && t.moon == 0 && t.comet == 0 && t.cloud;
        // a map marker: gold when the stage is complete, white while something is missing, red for a boss
        const ws::Rgba fill = boss ? ws::Hex(0xFFD8536A) : (al > 0 && g >= al ? kGold : kWhite);
        c.Pill(cx - 7, my - 5, 14, 10, fill, kInk);
        c.Fill(cx - 4, my - 4, 8, 1, kLight);
        if (st == s.stage) {
            c.Pill(cx - 9, my - 7, 18, 14, ws::Hex(0x00000000), kGoldDark);
            const char* who = s.ch == 1 ? "sOverworld_Turtle" : "sOverworld_Duck";
            if (auto* p = Img(a, who)) c.Draw(*p, cx - p->w / 2, my - p->h + 2);
        }
        std::snprintf(buf, sizeof buf, "%d", st);
        TxtC(c, a, buf, cx, my + 9, st == s.stage ? kGoldDark : kInk);
        if (al > 0) Bar(c, cx - 10, my + 23, 20, g, al);
    }
}

void Collection(ws::Canvas& c, Assets& a, const PageState& s, int x, int y, int w) {
    const char* names[5] = {"COMET LETTERS", "MOON COINS", "CLOUD COINS", "COMET COINS", "SUN COIN"};
    const char* icons[5] = {"sGUI_Icon_CometLetters", "sGUI_Icon_MoonCoin", "sGUI_Icon_CloudCoin", "sGUI_Icon_CometCoin", "sGUI_Icon_SunCoin"};
    const int row = 18;
    c.Panel(x, y, w, 5 * row + 10, kCream, kInk, kLight);
    int cmax = 0;
    for (int i = 0; i < 5; i++) { char b[24]; std::snprintf(b, sizeof b, "%d/%d", s.tot[i], s.max[i]); cmax = std::max(cmax, TextW(c, a, b)); }
    const int bx = x + 24 + TextW(c, a, "COMET LETTERS") + 6, bw = w - 6 - cmax - 6 - (bx - x);
    for (int i = 0; i < 5; i++) {
        const int ry = y + 6 + i * row;
        if (auto* im = Img(a, icons[i])) c.Draw(*im, x + 5, ry);
        Txt(c, a, names[i], x + 24, ry + 3, kInk);
        char buf[24]; std::snprintf(buf, sizeof buf, "%d/%d", s.tot[i], s.max[i]);
        TxtR(c, a, buf, x + w - 6, ry + 3, s.tot[i] >= s.max[i] && s.max[i] > 0 ? kGoldDark : kInk);
        if (bw > 12) Bar(c, bx, ry + 6, bw, s.tot[i], s.max[i]);
    }
}

std::vector<uint8_t> Render(Assets& a, const PageState& s) {
    ws::Canvas c(kLogicalW, kLogicalH);
    Background(c, a, (s.mode == 1 || s.mode == 2) ? s.world : 0);
    char buf[48];
    if (s.mode == 1 || s.mode == 2) {
        std::snprintf(buf, sizeof buf, "WORLD %d", s.world);
        Header(c, a, s.world ? buf : "WINDSWEPT", s.mode == 2 ? "MAP" : "STAGE", "");
        HeroStage(c, a, s.ch, 4, 31, 88);
        if (s.stage > 0) StageCard(c, a, s, s.stage, 96, 31, 148, 106);
        else { c.Panel(96, 31, 148, 106, kCream, kInk, kLight); TxtC(c, a, "CHOOSE A STAGE", 170, 80, kDim); }
        WorldPath(c, a, s, 4, 142, 240, 70);
    } else {
        Header(c, a, "COLLECTION", "", "");
        Collection(c, a, s, 20, 34, 208);
        if (auto* cloud = Img(a, "sScenery_CloudPlatform_1")) c.Draw(*cloud, (c.w - cloud->w) / 2, 158);
        if (auto* d = Img(a, "sDuck_Idle")) c.Draw(*d, 80, 153, 1);
        if (auto* t = Img(a, "sTurtle_Idle")) c.Draw(*t, 124, 153, 1, {255, 255, 255, 255}, true);
        if (!s.ready) OutlinedC(c, a, "WAITING FOR THE GAME", kLogicalW / 2, 200);
    }
    if (s.ready && !s.live_ok) {   // the game's values are not readable: say so instead of showing an empty collection
        const int tw = TextW(c, a, "NO LIVE DATA") + 10;
        c.Pill(c.w - tw - 4, c.h - 17, tw, 14, ws::Hex(0xFFD8536A), kInk);
        Txt(c, a, "NO LIVE DATA", c.w - tw + 1, c.h - 15, kWhite);
    }
    return c.Scaled(kScale);
}

// The leader, animated: its own small image over the page (module:ws:hero:<who>:<frame>).
// Its widget (manifest.json "ws.hero") covers logical (0, 32) to (88, 120) of the page: x20 y160, 440 x 440 on the panel.
constexpr int kHeroScale = 2, kHeroSize = 44;
std::vector<uint8_t> RenderHero(Assets& a, int who, int frame, int& w, int& h) {
    const auto& fr = a.anim[who == 1 ? "sTurtle_Idle" : "sDuck_Idle"];
    ws::Canvas c(kHeroSize * kHeroScale, kHeroSize * kHeroScale);
    if (!fr.empty()) c.Draw(fr[size_t(frame) % fr.size()], 0, 0, kHeroScale, {255, 255, 255, 255}, who == 1);
    w = c.w * kScale; h = c.h * kScale;
    return c.Scaled(kScale, true);
}

// ---- Module callbacks -----------------------------------------------------------------------

EdenDsmodBool SupportsBuild(const char* build) {
    return build && std::strncmp(build, kBuild, 16) == 0 ? EDEN_DSMOD_TRUE : EDEN_DSMOD_FALSE;
}

void* Create(const EdenDsmodHostApi* host, const char*) {
    try {
        auto* in = new Instance();
        in->host = *host;
        in->live.Reset(&in->host);
        Log(*host, EDEN_DSMOD_LOG_INFO, "module 1.2 for build %s, main at %#llx", kBuild, (unsigned long long)host->main_base);
        return in;
    } catch (...) { return nullptr; }
}

void Destroy(void* p) { delete static_cast<Instance*>(p); }

// The leader: the player instance that is not the companion (oPlayer1 / oPlayer2, their own
// isCompanion; gml_Script_tradeControl flips it on a swap), by its isDuck / isTurtle. Falls back
// to the team order (array_Characters[0]) and the global player_Character.
int Leader(Instance* in, std::string& why) {
    ws::Live& L = in->live;
    char b[240]; why.clear();
    int found = -1;
    if (in->obj[kObjP1] >= 0) {
        L.ForEachInstance([&](uint64_t inst, int object, int id) {
            if (object != in->obj[kObjP1] && object != in->obj[kObjP2]) return true;
            const double comp = L.InstanceNumber(inst, ws::Live::kIsCompanion), ctl = L.InstanceNumber(inst, ws::Live::kHasControl);
            const double d = L.InstanceNumber(inst, ws::Live::kIsDuck), t = L.InstanceNumber(inst, ws::Live::kIsTurtle);
            std::snprintf(b, sizeof b, "%soPlayer%d #%d isCompanion %g hasControl %g isDuck %g isTurtle %g", why.empty() ? "" : "; ", object == in->obj[kObjP1] ? 1 : 2, id, comp, ctl, d, t);
            why += b;
            const bool leads = !std::isnan(comp) ? comp < 0.5 : (!std::isnan(ctl) && ctl > 0.5);
            if (leads && found < 0) {
                if (!std::isnan(t) && t > 0.5) found = 1;
                else if (!std::isnan(d) && d > 0.5) found = 0;
            }
            return true;
        });
    }
    if (found >= 0) return found;
    auto ord = L.Items(L.GlobalVar(ws::Live::kArrCharacters), 8);
    const std::string first = ord.empty() ? std::string() : L.Text(ord[0]);
    std::snprintf(b, sizeof b, "%sarray_Characters[0] '%s'", why.empty() ? "no player instance; " : "; ", first.c_str());
    why += b;
    auto is = [](const std::string& s, const char* w) { std::string a; for (char c : s) a += (char)std::tolower((unsigned char)c); return a.find(w) != std::string::npos; };
    if (is(first, "turtle")) return 1;
    if (is(first, "duck")) return 0;
    const double g = L.Number(ws::Live::kPlayerCharacter);
    return !std::isnan(g) && g > 0.5 ? 1 : 0;
}

// The collectibles of the room being played: one alive a moment ago and gone now, in the same
// room, was picked up. The letters carry their coinNumber; a Moon Coin is its bonus room's (sNbK).
void ScanRoom(Instance* in, int room, int stage, int bonus) {
    ws::Live& L = in->live;
    if (stage != in->run_stage) { in->run_stage = stage; in->run = StageLive{}; in->alive.clear(); in->run_room = room; }
    if (room != in->run_room) { in->alive.clear(); in->run_room = room; }
    std::map<uint64_t, Seen> now;
    L.ForEachInstance([&](uint64_t inst, int object, int) {
        int kind = -1;
        for (int k = kObjShard; k <= kObjComet; k++) if (object >= 0 && object == in->obj[k]) kind = k;
        if (kind < 0) return true;
        Seen sn; sn.obj = kind;
        if (kind == kObjShard) {
            const double n = L.InstanceNumber(inst, ws::Live::kCoinNumber);
            if (!std::isnan(n)) { sn.number = (int)n; in->shard_min = std::min(in->shard_min, sn.number); }
        }
        const double c = L.InstanceNumber(inst, ws::Live::kCollected);
        sn.collected_before = !std::isnan(c) && c > 0.5;
        now[inst] = sn;
        return true;
    });
    // A pick-up takes one collectible at a time. Many gone at once is the room ending or starting
    // again (a death, a restart): nothing is marked then, and whatever is back in the room is not
    // picked up any more (the game puts back what this visit had not saved yet).
    int gone = 0, appeared = 0;
    for (auto& [inst, sn] : in->alive) if (!now.count(inst)) gone++;
    for (auto& [inst, sn] : now) if (!in->alive.count(inst)) appeared++;
    const bool reset = gone >= 2 && (now.empty() || appeared > 0);
    auto bit = [&](const Seen& sn, bool set) {
        uint32_t m = 0; int* flag = nullptr;
        switch (sn.obj) {
        case kObjShard: { const int idx = sn.number - (in->shard_min >= 1 ? 1 : 0); if (idx >= 0 && idx < 5) m = 1u << idx; break; }
        case kObjMoon: if (bonus > 0 && bonus <= 8) m = 1u << (bonus - 1); break;
        case kObjCloud: flag = &in->run.cloud; break;
        case kObjComet: flag = &in->run.comet; break;
        }
        uint32_t* bits = sn.obj == kObjShard ? &in->run.shards : (sn.obj == kObjMoon ? &in->run.moon : nullptr);
        if (bits) *bits = set ? (*bits | m) : (*bits & ~m);
        if (flag) *flag = set ? 1 : 0;
    };
    if (reset) {
        for (auto& [inst, sn] : now) if (!sn.collected_before) bit(sn, false);
    } else {
        for (auto& [inst, sn] : in->alive) if (!now.count(inst) && !sn.collected_before) bit(sn, true);
    }
    in->alive.swap(now);
}

// The main screen's stage bar without what the hub shows: the package's per-build data file
// (B0A854D40EBE23AA.json) has the runtime turn these bl into nops in gml_Object_oGUI_Overworld_Draw_64.
// The runtime logs its patches to logcat only, so the module reads the sites back and says in the
// app's log how many hold a nop.
constexpr uint32_t kHudSites[] = {0xB7EF50, 0xB7EFB4, 0xB7F160, 0xB7F39C, 0xB7F634, 0xB7F694, 0xB7F8A8, 0xB7F8F8, 0xB7F9A4,
                                  0xB7FAD8, 0xB7FB58, 0xB7FCF4, 0xB7FD40, 0xB80034, 0xB80094, 0xB802A8, 0xB802F8};
constexpr uint32_t kNop = 0xD503201F;
int HudPatched(const EdenDsmodHostApi* host, std::string& left) {
    int n = 0;
    for (uint32_t at : kHudSites) {
        uint32_t w = 0;
        if (!host->read_memory(host->userdata, host->main_base + at, &w, 4)) { left += " ?"; continue; }
        if (w == kNop) n++;
        else { char b[32]; std::snprintf(b, sizeof b, " +%#x=%08x", at, w); left += b; }
    }
    return n;
}

StageLive ReadStage(ws::Live& L, int row) {
    StageLive l; uint32_t b;
    if (L.StageBits(ws::Live::kArrShards, row, b)) l.shards = b & 31;
    if (L.StageBits(ws::Live::kArrMoon, row, b)) l.moon = b;
    if (L.StageBits(ws::Live::kArrCloud, row, b)) l.cloud = b ? 1 : 0;
    if (L.StageBits(ws::Live::kArrComet, row, b)) l.comet = b ? 1 : 0;
    return l;
}

void Sample(void* p, const EdenDsmodHostApi* host) {
    auto* in = static_cast<Instance*>(p);
    try {
        in->host = *host; in->live.SetHost(&in->host);
        in->ticks++;
        if (!in->tables_ready.load()) {
            std::lock_guard<std::mutex> g(in->assets->mu);
            if (in->assets->tried && in->assets->ok) {
                std::lock_guard<std::mutex> g2(in->tables_mu);
                in->totals = in->assets->totals; in->rooms = in->assets->rooms;
                for (int i = 0; i < 7; i++) in->obj[i] = in->assets->obj[i];
                in->idle_frames[0] = std::max<int>(1, (int)in->assets->anim["sDuck_Idle"].size());
                in->idle_frames[1] = std::max<int>(1, (int)in->assets->anim["sTurtle_Idle"].size());
                in->tables_ready = true;
            }
        }
        // the leader's animation, 12 frames a second
        const bool hero = in->mode == 1 || in->mode == 2;
        if (hero) {
            char hk[64];
            std::snprintf(hk, sizeof hk, "module:ws:hero:%d:%d", in->leader, int((in->ticks / 5) % in->idle_frames[in->leader]));
            host->publish_text(host->userdata, "ws.hero", hk);
        }
        host->publish_i64(host->userdata, "ws.hero_on", hero ? 1 : 0);
        if (in->ticks % 12 != 1 && !in->last_key.empty()) {   // the game itself is read 5 times a second (a pass walks every instance)
            host->publish_text(host->userdata, "ws.page", in->last_key.c_str());
            return;
        }
        PageState s;
        s.ready = in->tables_ready ? 1 : 0;
        ws::Live& L = in->live;
        L.ResolveIds();   // (an optional variable not found leaves the others working)
        const bool ids = L.Id(ws::Live::kArrShards) >= 0 && L.Id(ws::Live::kStageNumber) >= 0;
        if (!ids || !L.GlobalVar(ws::Live::kArrShards)) {
            const std::string tr = L.Trace();
            if (tr != in->last_trace && in->traces < 40) { Log(*host, EDEN_DSMOD_LOG_INFO, "read path: %s", tr.c_str()); in->last_trace = tr; in->traces++; }
        }
        s.live_ok = ids && L.GlobalVar(ws::Live::kArrShards) ? 1 : 0;
        if (ids && !in->logged_ids) {
            in->logged_ids = true;
            Log(*host, EDEN_DSMOD_LOG_INFO, "globals found: stageNumber #%d, array_CometShards #%d, player #%d", L.Id(ws::Live::kStageNumber), L.Id(ws::Live::kArrShards), L.Id(ws::Live::kPlayer));
        }
        if (L.BadName() && in->ticks < 30) Log(*host, EDEN_DSMOD_LOG_WARNING, "a variable record does not hold its name: another build of main?");
        const int room = L.Room();
        std::string rn;
        if (s.ready && room >= 0 && room < (int)in->rooms.size()) rn = in->rooms[room];
        int room_stage = 0;
        if (rn.size() > 1 && rn[0] == 's' && rn[1] >= '0' && rn[1] <= '9') room_stage = std::atoi(rn.c_str() + 1);
        std::string why = in->last_leader_log;
        if (++in->reads % 2 == 1) in->leader = Leader(in, why);   // the leader twice a second
        s.ch = in->leader;
        if (why != in->last_leader_log) {
            Log(*host, EDEN_DSMOD_LOG_INFO, "leader %s: %s", s.ch == 1 ? "Checkers" : "Marbles", why.c_str());
            in->last_leader_log = why;
        }
        const int game_stage = (int)L.Number(ws::Live::kStageNumber, 0);
        if (room_stage > 0) {
            s.mode = 1; s.stage = room_stage; s.world = WorldOf(room_stage);
            // The stage is its room's number (sN): stageNumber equals it while the stage is played, and the
            // game moves stageNumber on before the room changes at the end of a stage, so it is only logged.
            if (game_stage > 0 && game_stage != room_stage && in->mismatch_logs < 8) {
                in->mismatch_logs++;
                Log(*host, EDEN_DSMOD_LOG_INFO, "in %s stageNumber is %d (the stage read stays %d)", rn.c_str(), game_stage, room_stage);
            }
        } else if (rn.size() == 2 && rn[0] == 'w' && rn[1] >= '1' && rn[1] <= '8') {
            s.mode = 2; s.world = rn[1] - '0';
            const int sel = (int)L.Number(ws::Live::kHudStageNumber, 0);
            s.stage = WorldOf(sel) == s.world ? sel : 0;
        }
        in->mode = s.mode;
        if (in->hud_patched < (int)std::size(kHudSites) && in->hud_checks < 24 && in->reads % 25 == 1) {   // every 5 s for 2 minutes, until all are in
            in->hud_checks++;
            std::string left;
            const int n = HudPatched(host, left);
            if (n != in->hud_patched) {
                in->hud_patched = n;
                Log(*host, EDEN_DSMOD_LOG_INFO, "main screen's stage bar: %d of %zu collectible draws off%s%s", n, std::size(kHudSites),
                    left.empty() ? "" : "; still the game's:", left.c_str());
            }
        }
        int bonus = 0;
        if (room_stage > 0) { const size_t bpos = rn.find('b'); if (bpos != std::string::npos) bonus = std::atoi(rn.c_str() + bpos + 1); }
        if (s.mode == 1 && s.ready) ScanRoom(in, room, room_stage, bonus);
        else if (s.mode != 1) { in->run_stage = 0; in->run = StageLive{}; in->alive.clear(); }
        // Stage N's collectibles are in row N - 1 of every per-stage array: collectible_Save and the map's
        // GUI (oGUI_Overworld_Step_2) both index them by stageNumber - 1 (only array_StageClears goes
        // through convert_ToStageClearIndex). The owner's 1.0.7 log: stage 3 on the map, the game's GUI
        // says cloud collected and no Comet Coin, and row 2 holds exactly that (E missing, as on his top
        // screen); row 3, read until 1.0.7, was empty.
        auto row_of = [](int st) { return st - 1; };
        const int max_stage = s.ready ? (int)in->totals.size() : 0;
        for (int st = 1; st < max_stage; st++) {
            const ws::StageTotals& t = in->totals[st];
            if (!t.exists) continue;
            StageLive l = ReadStage(L, row_of(st));
            if (st == in->run_stage) { l.shards |= in->run.shards; l.moon |= in->run.moon; l.cloud |= in->run.cloud; l.comet |= in->run.comet; }
            if (t.shards) { s.tot[0] += std::min(Bits(l.shards & 31), 5); s.max[0] += 5; }
            if (t.moon) { s.tot[1] += std::min(Bits(l.moon), t.moon); s.max[1] += t.moon; }
            if (t.cloud) { s.tot[2] += l.cloud; s.max[2] += 1; }
            if (t.comet) { s.tot[3] += l.comet; s.max[3] += 1; }
            if (s.world > 0 && WorldOf(st) == s.world) s.stages.push_back({st, l});
        }
        s.tot[4] = L.Number(ws::Live::kSunCoin, 0) > 0.5 ? 1 : 0;
        if (ids && s.ready && !in->logged_shapes) {
            in->logged_shapes = true;
            std::string got;
            for (int st = 1; st < max_stage; st++) {
                const StageLive l = ReadStage(L, row_of(st));
                if (l.shards || l.moon || l.cloud || l.comet) { char b[48]; std::snprintf(b, sizeof b, " %d:%x/%x/%d/%d", st, l.shards, l.moon, l.cloud, l.comet); got += b; }
            }
            Log(*host, EDEN_DSMOD_LOG_INFO, "collected so far (stage:letters/moon/cloud/comet):%s", got.empty() ? " nothing" : got.c_str());
            for (int st = 1; st < 64; st++) {
                const int r = row_of(st);
                const std::string raw = L.RawRow(ws::Live::kArrShards, r) + " " + L.RawRow(ws::Live::kArrMoon, r) + " " + L.RawRow(ws::Live::kArrCloud, r) + " " + L.RawRow(ws::Live::kArrComet, r);
                if (raw.find(":1") != std::string::npos || raw.find(":2") != std::string::npos)
                    Log(*host, EDEN_DSMOD_LOG_INFO, "stage %d, row %d (room s%d places letters %d moon %d cloud %d comet %d): %s", st, r, st,
                        st < max_stage ? in->totals[st].shards : -1, st < max_stage ? in->totals[st].moon : -1, st < max_stage ? in->totals[st].cloud : -1, st < max_stage ? in->totals[st].comet : -1, raw.c_str());
            }
            for (auto v : {ws::Live::kArrShards, ws::Live::kArrMoon, ws::Live::kArrCloud, ws::Live::kArrComet, ws::Live::kArrCharacters})
                Log(*host, EDEN_DSMOD_LOG_INFO, "global #%d: %s", L.Id(v), L.Shape(v).c_str());
        }
        if (s.mode == 1) {   // the stage being played: its row, logged when it changes
            const int row = row_of(s.stage);
            const StageLive l = ReadStage(L, row);
            char b[160];
            std::snprintf(b, sizeof b, "stage %d (row %d, stageNumber %d): letters %#x, moon %#x, cloud %d, comet %d", s.stage, row, game_stage, l.shards, l.moon, l.cloud, l.comet);
            const std::string raw = L.RawRow(ws::Live::kArrShards, row) + " " + L.RawRow(ws::Live::kArrMoon, row) + " " + L.RawRow(ws::Live::kArrCloud, row) + " " + L.RawRow(ws::Live::kArrComet, row);
            if (raw != in->last_raw) { Log(*host, EDEN_DSMOD_LOG_INFO, "stage %d raw rows: %s", s.stage, raw.c_str()); in->last_raw = raw; }
            int ns = 0, nm = 0, nc = 0, nk = 0;
            for (auto& [i, sn] : in->alive) { (void)i; ns += sn.obj == kObjShard; nm += sn.obj == kObjMoon; nc += sn.obj == kObjCloud; nk += sn.obj == kObjComet; }
            char sb[200];
            std::snprintf(sb, sizeof sb, "room %s: alive letters %d moon %d cloud %d comet %d; picked up this visit: letters %#x moon %#x cloud %d comet %d (coinNumber min %d)",
                          rn.c_str(), ns, nm, nc, nk, in->run.shards, in->run.moon, in->run.cloud, in->run.comet, in->shard_min);
            if (sb != in->last_scan_log) { Log(*host, EDEN_DSMOD_LOG_INFO, "%s", sb); in->last_scan_log = sb; }
            if (b != in->last_row_log) { Log(*host, EDEN_DSMOD_LOG_INFO, "%s", b); in->last_row_log = b; }
        }
        if (s.mode == 2 && in->obj[kObjMapGui] >= 0) {
            std::string g;
            L.ForEachInstance([&](uint64_t inst, int object, int) {
                if (object != in->obj[kObjMapGui]) return true;
                char b[200];
                std::snprintf(b, sizeof b, "cStage %g cShards %g cMoon %g cCloud %g cComet %g cSun %g", L.InstanceNumber(inst, ws::Live::kCStage), L.InstanceNumber(inst, ws::Live::kCShards),
                              L.InstanceNumber(inst, ws::Live::kCMoon), L.InstanceNumber(inst, ws::Live::kCCloud), L.InstanceNumber(inst, ws::Live::kCComet), L.InstanceNumber(inst, ws::Live::kCSun));
                g = b; return false;
            });
            const StageLive* mine = nullptr;
            for (auto& st : s.stages) if (st.first == s.stage) mine = &st.second;
            char m[160];
            std::snprintf(m, sizeof m, "; the hub reads stage %d: letters %#x moon %#x cloud %d comet %d", s.stage, mine ? mine->shards : 0, mine ? mine->moon : 0, mine ? mine->cloud : 0, mine ? mine->comet : 0);
            g = "map GUI (HUD_StageNumber " + std::to_string((int)L.Number(ws::Live::kHudStageNumber, -1)) + ", stageNumber " + std::to_string(game_stage) + "): " + (g.empty() ? std::string("no oGUI_Overworld") : g) + m;
            if (g != in->last_gui_log) { Log(*host, EDEN_DSMOD_LOG_INFO, "%s", g.c_str()); in->last_gui_log = g; }
        }
        if (s.mode == 2 && s.stage > 0) {
            const int r = row_of(s.stage);
            const std::string raw = L.RawRow(ws::Live::kArrShards, r) + " " + L.RawRow(ws::Live::kArrMoon, r) + " " + L.RawRow(ws::Live::kArrCloud, r) + " " + L.RawRow(ws::Live::kArrComet, r);
            if (raw != in->last_raw) { Log(*host, EDEN_DSMOD_LOG_INFO, "map cursor on stage %d, row %d: %s", s.stage, r, raw.c_str()); in->last_raw = raw; }
        }
        if (room != in->last_room) {
            Log(*host, EDEN_DSMOD_LOG_INFO, "room %d (%s), stageNumber %d, HUD_StageNumber %g, page mode %d stage %d", room, rn.c_str(), game_stage,
                L.Number(ws::Live::kHudStageNumber, -1), s.mode, s.stage);
            in->last_room = room;
        }
        in->last_key = Encode(s);
        host->publish_text(host->userdata, "ws.page", in->last_key.c_str());
        host->publish_i64(host->userdata, "ws.ready", s.ready);
    } catch (...) {
    }
}

void Tick(void*, const EdenDsmodHostApi*) {}

void Configure(void*, const EdenDsmodHostExtensions*) {}
EdenDsmodBool OnAction(void*, const char*, int64_t) { return EDEN_DSMOD_FALSE; }

EdenDsmodBool LoadImage(void* p, const EdenDsmodHostApi* host, const char* key, void* receiver, EdenDsmodImageSink sink) {
    auto* in = static_cast<Instance*>(p);
    try {
        std::shared_ptr<Assets> a = in->assets;
        std::lock_guard<std::mutex> g(a->mu);
        if (!LoadAssets(*a, host)) return EDEN_DSMOD_FALSE;
        int who = 0, frame = 0;
        if (std::sscanf(key, "module:ws:hero:%d:%d", &who, &frame) == 2) {
            int w = 0, h = 0;
            std::vector<uint8_t> px = RenderHero(*a, who, frame, w, h);
            sink(receiver, (uint32_t)w, (uint32_t)h, px.data(), px.size());
            return EDEN_DSMOD_TRUE;
        }
        PageState s;
        if (!Decode(key, s)) return EDEN_DSMOD_FALSE;
        std::vector<uint8_t> px = Render(*a, s);
        sink(receiver, kLogicalW * kScale, kLogicalH * kScale, px.data(), px.size());
        return EDEN_DSMOD_TRUE;
    } catch (...) {
        return EDEN_DSMOD_FALSE;
    }
}

const EdenDsmodModuleApi kModule = {
    EDEN_DSMOD_MODULE_ABI_VERSION, sizeof(EdenDsmodModuleApi), 0, EDEN_DSMOD_MODULE_ABI_HASH,
    kTitleId, "Windswept collectibles hub",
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
