// SPDX-License-Identifier: GPL-3.0-or-later
// Windswept (0100B3202490A000, update 1.0.2) dual-screen companion: a collectibles hub.
//
// In a stage: which C-O-M-E-T letters, Moon Coins (one per bonus room), Cloud Coin and Comet Coin
// the stage holds, collected or still missing, with the world's other stages below. On the world
// map: the same for the stage under the cursor and the world at a glance. Elsewhere: the whole
// collection. The leader of the moment is shown with the game's own portrait.
//
// Live values come from the game's GameMaker globals (ws_live.h); pictures and fonts from the
// player's own romfs:/game.win (ws_gm.h). The module publishes one text, "ws.page", a module:
// image key that carries the whole state; load_image draws that page on the asset worker.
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
    ws::Font title, menu;
    std::vector<ws::StageTotals> totals;
    std::vector<std::string> rooms;
};

struct Instance {
    EdenDsmodHostApi host{};
    ws::Live live;
    std::shared_ptr<Assets> assets = std::make_shared<Assets>();
    // Snapshot of the static tables for the tick thread (filled once the worker has them).
    std::mutex tables_mu;
    std::vector<ws::StageTotals> totals;
    std::vector<std::string> rooms;
    std::atomic<bool> tables_ready{false};
    uint64_t ticks = 0;
    std::string last_key, last_log;
    bool logged_shapes = false, logged_ids = false;
    int last_room = -2, last_char = -99;
};

void Log(const EdenDsmodHostApi& h, uint32_t level, const char* fmt, ...) {
    if (!h.log) return;
    char buf[1024];
    va_list ap; va_start(ap, fmt); std::vsnprintf(buf, sizeof buf, fmt, ap); va_end(ap);
    std::string m = std::string("[windswept] ") + buf;
    h.log(h.userdata, level, m.c_str());
}

// ---- State <-> key -------------------------------------------------------------------------

struct PageState {
    int mode = 0;         // 0 stand-by, 1 stage, 2 world map
    int world = 0, stage = 0, ch = 0, ready = 0;
    std::vector<std::pair<int, StageLive>> stages;  // the world's stages
    int tot[5] = {0, 0, 0, 0, 0};   // collected: letters, moon, cloud, comet, sun
    int max[5] = {0, 0, 0, 0, 1};   // in the game
};

std::string Encode(const PageState& s) {
    char b[96];
    std::snprintf(b, sizeof b, "module:ws:p:1:%d:%d:%d:%d:%d:", s.mode, s.world, s.stage, s.ch, s.ready);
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
    if (std::strncmp(p, "module:ws:p:1:", 14) != 0) return false;
    p += 14;
    if (std::sscanf(p, "%d:%d:%d:%d:%d:", &s.mode, &s.world, &s.stage, &s.ch, &s.ready) != 5) return false;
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
    "sBackground_2_Cloudscape1", "sGUI_SoulLink_Duck", "sGUI_SoulLink_Turtle", "sDuck_Idle", "sTurtle_Idle",
    "sCometShard1", "sCometShard2", "sCometShard3", "sCometShard4", "sCometShard5",
    "sGUI_Icon_MoonCoin", "sGUI_Stencil_MoonCoin", "sGUI_Icon_CloudCoin", "sGUI_Stencil_CloudCoin",
    "sGUI_Icon_CometCoin", "sGUI_Stencil_CometCoin", "sGUI_Icon_SunCoin", "sGUI_Stencil_SunCoin",
    "sGUI_Icon_CometLetters", "sGUI_Stencil_CometLetters",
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
    // The comet letters' HUD icon has a frame per letter state; keep the first five frames.
    for (int k = 0; k < 5; k++) {
        ws::Image im;
        if (a.gm.Sprite("sGUI_Icon_CometLetters", k, im)) a.img["letter" + std::to_string(k)] = std::move(im);
    }
    const bool fonts = a.gm.LoadFont("fTitleCard", a.title) && a.gm.LoadFont("fMenu", a.menu);
    a.totals = a.gm.StageTable();
    a.rooms = a.gm.Rooms();
    a.gm.Trim();   // the decoded texture pages (tens of MB) are not needed any more
    a.ok = fonts;
    Log(*host, EDEN_DSMOD_LOG_INFO, "game.win: %zu rooms, %zu pictures (%d missing), fonts %s", a.rooms.size(), a.img.size(), missing, fonts ? "ok" : "MISSING");
    return a.ok;
}

// ---- Drawing --------------------------------------------------------------------------------

const ws::Rgba kInk = ws::Hex(0xFF2B1D3A), kCream = ws::Hex(0xF4FFF6DE), kLight = ws::Hex(0xFFFFFFFF),
               kGold = ws::Hex(0xFFE7A21E), kWhite = ws::Hex(0xFFFFFFFF), kGhost = ws::Hex(0x502B1D3A),
               kDim = ws::Hex(0xFF8A7B98), kSkyTop = ws::Hex(0xFF3E8FD8), kSkyLow = ws::Hex(0xFFAEE1F5),
               kTile = ws::Hex(0xFFFFFFFF), kTileDone = ws::Hex(0xFFD9F5C4), kTileSel = ws::Hex(0xFFFFD86B);

void Background(ws::Canvas& c, Assets& a) {
    c.Gradient(kSkyTop, kSkyLow);
    auto it = a.img.find("sBackground_2_Cloudscape1");
    if (it != a.img.end() && it->second.ok()) c.Draw(it->second, (c.w - it->second.w) / 2, c.h - it->second.h + 20);
}

const ws::Image* Img(Assets& a, const std::string& n) {
    auto it = a.img.find(n);
    return it != a.img.end() && it->second.ok() ? &it->second : nullptr;
}

// Small text: the game's menu font in one colour. Headings: its title-card font, outlined.
int Small(ws::Canvas& c, Assets& a, const std::string& s, int x, int y, ws::Rgba col) { return c.Solid(a.menu, s, x, y, col); }
int SmallW(ws::Canvas& c, Assets& a, const std::string& s) { return c.TextW(a.menu, s); }
void SmallC(ws::Canvas& c, Assets& a, const std::string& s, int cx, int y, ws::Rgba col) { Small(c, a, s, cx - SmallW(c, a, s) / 2, y, col); }
void SmallR(ws::Canvas& c, Assets& a, const std::string& s, int rx, int y, ws::Rgba col) { Small(c, a, s, rx - SmallW(c, a, s), y, col); }
void HeadC(ws::Canvas& c, Assets& a, const std::string& s, int cx, int y) { c.Big(a.menu, s, cx - c.TextW(a.menu, s), y, 2, kWhite, kInk); }

// A collectible: the game's colour sprite when collected, its outline stencil (or a faded
// silhouette) when it is still missing.
void Icon(ws::Canvas& c, Assets& a, const std::string& on, const std::string& off, bool got, int x, int y, int scale = 1) {
    if (got) { if (auto* i = Img(a, on)) c.Draw(*i, x, y, scale); return; }
    if (!off.empty()) { if (auto* i = Img(a, off)) { c.Draw(*i, x, y, scale); return; } }
    if (auto* i = Img(a, on)) c.Silhouette(*i, x, y, scale, kGhost);
}

int Bits(uint32_t v) { int n = 0; while (v) { n += v & 1; v >>= 1; } return n; }

const StageLive* Find(const PageState& s, int stage) {
    for (auto& st : s.stages) if (st.first == stage) return &st.second;
    return nullptr;
}

void Portrait(ws::Canvas& c, Assets& a, int ch, int x, int y, int w, int h) {
    c.Panel(x, y, w, h, kCream, kInk, kLight);
    const char* pic = ch == 1 ? "sGUI_SoulLink_Turtle" : "sGUI_SoulLink_Duck";
    if (auto* i = Img(a, pic)) c.Draw(*i, x + (w - i->w) / 2, y + 8);
    SmallC(c, a, "LEADER", x + w / 2, y + 62, kDim);
    SmallC(c, a, ch == 1 ? "CHECKERS" : "MARBLES", x + w / 2, y + 75, kInk);
}

void StageCard(ws::Canvas& c, Assets& a, const PageState& s, int stage, int x, int y, int w, int h) {
    c.Panel(x, y, w, h, kCream, kInk, kLight);
    const ws::StageTotals t = stage > 0 && stage < (int)a.totals.size() ? a.totals[stage] : ws::StageTotals{};
    const StageLive* l = Find(s, stage);
    const StageLive live = l ? *l : StageLive{};
    char buf[48];
    std::snprintf(buf, sizeof buf, "STAGE %d", stage);
    Small(c, a, buf, x + 7, y + 5, kInk);
    if (t.shards == 0 && t.moon == 0 && t.comet == 0) {   // a boss: its reward is the Cloud Coin
        if (t.cloud) {
            SmallC(c, a, "BOSS", x + w / 2, y + 30, kDim);
            Icon(c, a, "sGUI_Icon_CloudCoin", "sGUI_Stencil_CloudCoin", live.cloud != 0, x + w / 2 - 16, y + 44, 2);
        } else {
            SmallC(c, a, "NOTHING TO COLLECT", x + w / 2, y + h / 2 - 4, kDim);
        }
        return;
    }
    const int got = Bits(live.shards & 31);
    Small(c, a, "COMET LETTERS", x + 7, y + 20, kDim);
    std::snprintf(buf, sizeof buf, "%d/5", got);
    SmallR(c, a, buf, x + w - 7, y + 20, got == 5 ? kGold : kInk);
    for (int k = 0; k < 5; k++)
        Icon(c, a, "sCometShard" + std::to_string(k + 1), "", (live.shards >> k) & 1, x + 1 + k * 30, y + 26);
    // The bonus row: a Moon Coin per bonus room, then the Cloud and Comet Coins.
    const int ry = y + 62;
    int cx = x + 7;
    if (t.moon) {
        Small(c, a, "MOON", cx, ry, kDim);
        for (int k = 0; k < t.moon; k++) Icon(c, a, "sGUI_Icon_MoonCoin", "sGUI_Stencil_MoonCoin", (live.moon >> k) & 1, cx - 4 + k * 14, ry + 9);
        cx += std::max(36, t.moon * 14 + 6);
    }
    if (t.cloud) {
        Small(c, a, "CLOUD", cx, ry, kDim);
        Icon(c, a, "sGUI_Icon_CloudCoin", "sGUI_Stencil_CloudCoin", live.cloud != 0, cx - 1, ry + 9);
        cx += 40;
    }
    if (t.comet) {
        Small(c, a, "COMET", cx, ry, kDim);
        Icon(c, a, "sGUI_Icon_CometCoin", "sGUI_Stencil_CometCoin", live.comet != 0, cx - 1, ry + 9);
    }
}

void WorldStrip(ws::Canvas& c, Assets& a, const PageState& s, int x, int y, int w, int h) {
    c.Panel(x, y, w, h, kCream, kInk, kLight);
    char buf[48];
    std::snprintf(buf, sizeof buf, "WORLD %d", s.world);
    Small(c, a, buf, x + 7, y + 4, kDim);
    if (s.world <= 0 || s.world >= (int)kWorlds.size()) return;
    // The world's own totals, right-aligned on the title line.
    int wg = 0, wa = 0;
    const auto& list = kWorlds[s.world];
    for (int st : list) {
        const ws::StageTotals t = st < (int)a.totals.size() ? a.totals[st] : ws::StageTotals{};
        const StageLive* l = Find(s, st); const StageLive v = l ? *l : StageLive{};
        wg += std::min(Bits(v.shards & 31), t.shards) + std::min(Bits(v.moon), t.moon) + (t.cloud ? v.cloud : 0) + (t.comet ? v.comet : 0);
        wa += t.shards + t.moon + t.cloud + t.comet;
    }
    std::snprintf(buf, sizeof buf, "%d/%d", wg, wa);
    SmallR(c, a, buf, x + w - 7, y + 4, wa && wg >= wa ? kGold : kInk);
    const int n = (int)list.size(); if (!n) return;
    const int tw = std::min(28, (w - 8) / n), tx0 = x + (w - tw * n) / 2;
    for (int i = 0; i < n; i++) {
        const int st = list[i], tx = tx0 + i * tw, ty = y + 16;
        const ws::StageTotals t = st < (int)a.totals.size() ? a.totals[st] : ws::StageTotals{};
        const StageLive* l = Find(s, st);
        const StageLive v = l ? *l : StageLive{};
        const int got = std::min(Bits(v.shards & 31), t.shards) + std::min(Bits(v.moon), t.moon) + (t.cloud ? v.cloud : 0) + (t.comet ? v.comet : 0);
        const int all = t.shards + t.moon + t.cloud + t.comet;
        const bool sel = st == s.stage, done = all > 0 && got >= all;
        c.Panel(tx + 1, ty, tw - 2, h - 21, sel ? kTileSel : (done ? kTileDone : kTile), kInk, kLight);
        std::snprintf(buf, sizeof buf, "%d", st);
        SmallC(c, a, buf, tx + tw / 2, ty + 3, kInk);
        if (all == 0) continue;
        // one dot per item: gold collected, faint missing (letters, moons, cloud, comet)
        const int per_row = std::max(1, (tw - 6) / 4);
        int col = 0, dy = ty + 16;
        const int dx = tx + (tw - per_row * 4 + 1) / 2;
        auto dot = [&](bool g) {
            c.Fill(dx + col * 4, dy, 3, 3, g ? kGold : ws::Hex(0x402B1D3A));
            if (++col == per_row) { col = 0; dy += 4; }
        };
        for (int k = 0; k < t.shards; k++) dot((v.shards >> k) & 1);
        for (int k = 0; k < t.moon; k++) dot((v.moon >> k) & 1);
        if (t.cloud) dot(v.cloud != 0);
        if (t.comet) dot(v.comet != 0);
        if (done) SmallC(c, a, "100%", tx + tw / 2, ty + h - 34, kInk);
    }
}

void Totals(ws::Canvas& c, Assets& a, const PageState& s, int x, int y, int w, int h) {
    c.Panel(x, y, w, h, kCream, kInk, kLight);
    const char* names[5] = {"COMET LETTERS", "MOON COINS", "CLOUD COINS", "COMET COINS", "SUN COIN"};
    const char* icons[5] = {"sGUI_Icon_CometLetters", "sGUI_Icon_MoonCoin", "sGUI_Icon_CloudCoin", "sGUI_Icon_CometCoin", "sGUI_Icon_SunCoin"};
    for (int i = 0; i < 5; i++) {
        const int ry = y + 8 + i * 17;
        if (auto* im = Img(a, icons[i])) c.Draw(*im, x + 6, ry - 3);
        Small(c, a, names[i], x + 26, ry, kInk);
        char buf[24]; std::snprintf(buf, sizeof buf, "%d/%d", s.tot[i], s.max[i]);
        SmallR(c, a, buf, x + w - 8, ry, s.tot[i] >= s.max[i] && s.max[i] > 0 ? kGold : kInk);
    }
}

std::vector<uint8_t> Render(Assets& a, const PageState& s) {
    ws::Canvas c(kLogicalW, kLogicalH);
    Background(c, a);
    char buf[48];
    if (s.mode == 1 || s.mode == 2) {
        std::snprintf(buf, sizeof buf, s.mode == 1 ? "WORLD %d" : "WORLD %d MAP", s.world);
        HeadC(c, a, s.world ? buf : (s.mode == 2 ? "MAP" : "STAGE"), kLogicalW / 2, 6);
        Portrait(c, a, s.ch, 6, 32, 70, 90);
        if (s.stage > 0) StageCard(c, a, s, s.stage, 82, 32, 160, 90);
        else { c.Panel(82, 32, 160, 90, kCream, kInk, kLight); SmallC(c, a, "CHOOSE A STAGE", 162, 72, kDim); }
        WorldStrip(c, a, s, 6, 128, 236, 82);
    } else {
        HeadC(c, a, "COLLECTION", kLogicalW / 2, 6);
        Totals(c, a, s, 34, 34, 180, 92);
        if (auto* d = Img(a, "sDuck_Idle")) c.Draw(*d, 28, 120, 2);
        if (auto* t = Img(a, "sTurtle_Idle")) c.Draw(*t, 132, 120, 2, {255, 255, 255, 255}, true);
        if (!s.ready) SmallC(c, a, "WAITING FOR THE GAME", kLogicalW / 2, 204, kInk);
    }
    return c.Scaled(kScale);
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
        Log(*host, EDEN_DSMOD_LOG_INFO, "module 1.0.0 for build %s, main at %#llx", kBuild, (unsigned long long)host->main_base);
        return in;
    } catch (...) { return nullptr; }
}

void Destroy(void* p) { delete static_cast<Instance*>(p); }

void Sample(void* p, const EdenDsmodHostApi* host) {
    auto* in = static_cast<Instance*>(p);
    try {
        in->host = *host; in->live.SetHost(&in->host);
        in->ticks++;
        PageState s;
        // Static tables from the worker, once.
        if (!in->tables_ready.load()) {
            std::lock_guard<std::mutex> g(in->assets->mu);
            if (in->assets->tried && in->assets->ok) {
                std::lock_guard<std::mutex> g2(in->tables_mu);
                in->totals = in->assets->totals; in->rooms = in->assets->rooms;
                in->tables_ready = true;
            }
        }
        s.ready = in->tables_ready ? 1 : 0;
        if (in->ticks % 15 != 1 && !in->last_key.empty()) {   // read the game 4 times a second
            host->publish_text(host->userdata, "ws.page", in->last_key.c_str());
            host->publish_i64(host->userdata, "ws.ready", s.ready);
            return;
        }
        const bool ids = in->live.ResolveIds();
        if (ids && !in->logged_ids) {
            in->logged_ids = true;
            Log(*host, EDEN_DSMOD_LOG_INFO, "globals found: stageNumber #%d, array_CometShards #%d, player_Character #%d",
                in->live.Id(ws::Live::kStageNumber), in->live.Id(ws::Live::kArrShards), in->live.Id(ws::Live::kPlayerCharacter));
        }
        if (in->live.BadName() && in->ticks < 20) Log(*host, EDEN_DSMOD_LOG_WARNING, "a variable record does not hold its name: another build of main?");
        const int room = in->live.Room();
        std::string rn;
        if (s.ready && room >= 0 && room < (int)in->rooms.size()) rn = in->rooms[room];
        int room_stage = 0;
        if (rn.size() > 1 && rn[0] == 's' && rn[1] >= '0' && rn[1] <= '9') room_stage = std::atoi(rn.c_str() + 1);
        const int ch = (int)in->live.Number(ws::Live::kPlayerCharacter, 0);
        s.ch = ch == 1 ? 1 : 0;
        if (room_stage > 0) {
            s.mode = 1; s.stage = room_stage; s.world = WorldOf(room_stage);
        } else if (rn.size() == 2 && rn[0] == 'w' && rn[1] >= '1' && rn[1] <= '8') {
            s.mode = 2; s.world = rn[1] - '0';
            const int sel = (int)in->live.Number(ws::Live::kHudStageNumber, 0);
            s.stage = WorldOf(sel) == s.world ? sel : 0;
        }
        // Collected, per stage; the world's stages go into the key, every stage into the totals.
        const int max_stage = s.ready ? (int)in->totals.size() : 0;
        for (int st = 1; st < max_stage; st++) {
            const ws::StageTotals& t = in->totals[st];
            if (!t.exists) continue;
            StageLive l;
            uint32_t b;
            if (in->live.StageBits(ws::Live::kArrShards, st, b)) l.shards = b & 31;
            if (in->live.StageBits(ws::Live::kArrMoon, st, b)) l.moon = b;
            if (in->live.StageBits(ws::Live::kArrCloud, st, b)) l.cloud = b ? 1 : 0;
            if (in->live.StageBits(ws::Live::kArrComet, st, b)) l.comet = b ? 1 : 0;
            if (t.shards) { s.tot[0] += Bits(l.shards & 31); s.max[0] += 5; }
            if (t.moon) { s.tot[1] += std::min(Bits(l.moon), t.moon); s.max[1] += t.moon; }
            if (t.cloud) { s.tot[2] += l.cloud; s.max[2] += 1; }
            if (t.comet) { s.tot[3] += l.comet; s.max[3] += 1; }
            if (s.world > 0 && WorldOf(st) == s.world) s.stages.push_back({st, l});
        }
        s.tot[4] = in->live.Number(ws::Live::kSunCoin, 0) > 0.5 ? 1 : 0;
        if (ids && s.ready && !in->logged_shapes) {
            in->logged_shapes = true;
            Log(*host, EDEN_DSMOD_LOG_INFO, "array_CometShards %s", in->live.Shape(ws::Live::kArrShards).c_str());
            Log(*host, EDEN_DSMOD_LOG_INFO, "array_MoonCoins %s", in->live.Shape(ws::Live::kArrMoon).c_str());
            Log(*host, EDEN_DSMOD_LOG_INFO, "array_CloudCoins %s", in->live.Shape(ws::Live::kArrCloud).c_str());
            Log(*host, EDEN_DSMOD_LOG_INFO, "array_CometCoins %s", in->live.Shape(ws::Live::kArrComet).c_str());
        }
        if (room != in->last_room || ch != in->last_char) {
            Log(*host, EDEN_DSMOD_LOG_INFO, "room %d (%s), stageNumber %g, HUD_StageNumber %g, player_Character %d, page mode %d stage %d",
                room, rn.c_str(), in->live.Number(ws::Live::kStageNumber, -1), in->live.Number(ws::Live::kHudStageNumber, -1), ch, s.mode, s.stage);
            in->last_room = room; in->last_char = ch;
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
        PageState s;
        if (std::strcmp(key, "module:ws:boot") == 0) {
            s.ready = 0;
        } else if (!Decode(key, s)) {
            return EDEN_DSMOD_FALSE;
        }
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
