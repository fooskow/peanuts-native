// SPDX-License-Identifier: GPL-3.0-or-later
// Linux test of the Windswept module: the player's own game.win (path in argv[1], never part of
// the repository) and a fake game memory laid out the way the runner keeps its globals (ws_live.h).
// Writes the three pages as PNG files into argv[2] (a work folder outside the repository).
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>
#include <zlib.h>

#include "dsmod_module_abi.h"
#include "dsmod_module_extensions.h"

namespace {
std::vector<uint8_t> g_win;
// Fake memory: one flat buffer at a fixed fake address.
constexpr uint64_t kBase = 0x100000000ull;  // "main"
std::vector<uint8_t> g_mem(64u << 20);
uint64_t g_bump = kBase + 0x2400000;
std::map<std::string, std::string> g_pub;
std::vector<std::string> g_logs;

uint8_t* At(uint64_t a) { return &g_mem[a - kBase]; }
uint64_t Alloc(size_t n) { uint64_t a = g_bump; g_bump += (n + 15) & ~size_t(15); return a; }
void W64(uint64_t a, uint64_t v) { std::memcpy(At(a), &v, 8); }
void W32(uint64_t a, uint32_t v) { std::memcpy(At(a), &v, 4); }
void RVnum(uint64_t a, double d) { std::memcpy(At(a), &d, 8); W32(a + 8, 0); W32(a + 12, 0); }
uint64_t Array(int n) {   // returns the array object; items follow
    uint64_t arr = Alloc(0x40), items = Alloc(16 * n);
    W64(arr + 8, items); W32(arr + 0x24, n);
    return arr;
}
void RVarr(uint64_t a, uint64_t arr) { W64(a, arr); W32(a + 8, 0); W32(a + 12, 2); }

EdenDsmodBool ReadMem(void*, uint64_t a, void* out, size_t n) {
    if (a < kBase || a + n > kBase + g_mem.size()) return EDEN_DSMOD_FALSE;
    std::memcpy(out, At(a), n); return EDEN_DSMOD_TRUE;
}
size_t ReadRomfs(void*, const char* path, uint64_t off, void* out, size_t n) {
    if (std::strcmp(path, "game.win") != 0) return 0;
    if (!out) return g_win.size();
    if (off >= g_win.size()) return 0;
    n = std::min<size_t>(n, g_win.size() - off);
    std::memcpy(out, &g_win[off], n); return n;
}
void PubText(void*, const char* k, const char* v) { g_pub[k] = v; }
void PubI64(void*, const char* k, int64_t v) { g_pub[k] = std::to_string(v); }
void LogFn(void*, uint32_t, const char* m) { g_logs.push_back(m); std::printf("LOG %s\n", m); }

void Png(const std::string& fn, int w, int h, const uint8_t* px) {
    std::vector<uint8_t> raw; raw.reserve(size_t(w) * h * 4 + h);
    for (int y = 0; y < h; y++) { raw.push_back(0); raw.insert(raw.end(), px + size_t(y) * w * 4, px + size_t(y + 1) * w * 4); }
    uLongf zl = compressBound(raw.size()); std::vector<uint8_t> z(zl);
    compress2(z.data(), &zl, raw.data(), raw.size(), 6); z.resize(zl);
    FILE* f = std::fopen(fn.c_str(), "wb");
    auto chunk = [&](const char* t, const std::vector<uint8_t>& d) {
        uint8_t l[4] = {uint8_t(d.size() >> 24), uint8_t(d.size() >> 16), uint8_t(d.size() >> 8), uint8_t(d.size())};
        std::fwrite(l, 1, 4, f); std::fwrite(t, 1, 4, f); if (!d.empty()) std::fwrite(d.data(), 1, d.size(), f);
        uLong c = crc32(0, (const Bytef*)t, 4); if (!d.empty()) c = crc32(c, d.data(), d.size());
        uint8_t cc[4] = {uint8_t(c >> 24), uint8_t(c >> 16), uint8_t(c >> 8), uint8_t(c)}; std::fwrite(cc, 1, 4, f);
    };
    std::fwrite("\x89PNG\r\n\x1a\n", 1, 8, f);
    std::vector<uint8_t> ih = {uint8_t(w >> 24), uint8_t(w >> 16), uint8_t(w >> 8), uint8_t(w), uint8_t(h >> 24), uint8_t(h >> 16), uint8_t(h >> 8), uint8_t(h), 8, 6, 0, 0, 0};
    chunk("IHDR", ih); chunk("IDAT", z); chunk("IEND", {});
    std::fclose(f);
}
std::string g_out;
void Sink(void* r, uint32_t w, uint32_t h, const uint8_t* px, size_t) { Png(*(std::string*)r, (int)w, (int)h, px); }
} // namespace

int main(int argc, char** argv) {
    if (argc < 3) { std::fprintf(stderr, "usage: host_test <game.win> <out dir>\n"); return 2; }
    FILE* f = std::fopen(argv[1], "rb"); if (!f) return 2;
    std::fseek(f, 0, SEEK_END); g_win.resize(std::ftell(f)); std::fseek(f, 0, SEEK_SET);
    if (std::fread(g_win.data(), 1, g_win.size(), f) != g_win.size()) return 2; std::fclose(f);
    g_out = argv[2];

    // YYVAR records {name*, id} at the offsets the module checks.
    struct { uint64_t off; const char* name; int id; } vars[] = {
        {0x195A690, "stageNumber", 100001}, {0x19530B0, "HUD_StageNumber", 100002}, {0x1957980, "player_Character", 100003},
        {0x1957DF0, "player_TeamOrder", 100004}, {0x194D8C0, "array_CometShards", 100005}, {0x194D940, "array_MoonCoins", 100006},
        {0x194D8A0, "array_CloudCoins", 100007}, {0x194D8B0, "array_CometCoins", 100008}, {0x194F410, "collected_SunCoin", 100009},
        {0x194F270, "coins", 100010}, {0x1954950, "isOverworldRoom", 100011}, {0x1954880, "isInBonusStage", 100012},
        {0x1957890, "player", 100013}, {0x1954710, "isDuck", 100014}, {0x1954BC0, "isTurtle", 100015}, {0x194D890, "array_Characters", 100016},
        {0x194F230, "coinNumber", 100017}, {0x1954650, "isCompanion", 100018}, {0x1952BF0, "hasControl", 100019}, {0x194F3D0, "collected", 100020},
    };
    // The global instance and its variable map (64 slots).
    const uint64_t global = Alloc(0x100), map = Alloc(0x20), elements = Alloc(16 * 64);
    W64(kBase + 0x2186EA8, global); W64(global + 0x48, map);
    W32(map, 64); W32(map + 4, 12); W32(map + 8, 63); W64(map + 0x10, elements);
    std::map<int, uint64_t> rv;
    for (auto& v : vars) {
        uint64_t name = Alloc(64); std::strcpy((char*)At(name), v.name);
        W64(kBase + v.off, name); W32(kBase + v.off + 8, (uint32_t)v.id);
        const uint32_t hash = uint32_t(v.id + 1) & 0x7FFFFFFF; uint32_t idx = hash & 63;
        while (*(uint32_t*)At(elements + idx * 16 + 12)) idx = (idx + 1) & 63;
        uint64_t r = Alloc(16); rv[v.id] = r;
        W64(elements + idx * 16, r); W32(elements + idx * 16 + 8, (uint32_t)v.id); W32(elements + idx * 16 + 12, hash);
        RVnum(r, 0);
    }
    // Stage collections: 64 rows, stage s in row s - 1 (collectible_Save and the map's GUI index them
    // by stageNumber - 1); shards and moon as nested arrays, cloud and comet flat; 2 is collected.
    uint64_t sh = Array(64), mo = Array(64), cl = Array(64), co = Array(64);
    for (int r = 0; r < 64; r++) {
        const int s = r + 1;
        uint64_t a = Array(5), b = Array(3);
        for (int k = 0; k < 5; k++) RVnum(*(uint64_t*)At(a + 8) + 16 * k, (s % 3 == 0) || k < (s % 5) ? 2.0 : 0.0);
        for (int k = 0; k < 3; k++) RVnum(*(uint64_t*)At(b + 8) + 16 * k, k < (s % 3) ? 2.0 : 0.0);
        RVarr(*(uint64_t*)At(sh + 8) + 16 * r, a); RVarr(*(uint64_t*)At(mo + 8) + 16 * r, b);
        RVnum(*(uint64_t*)At(cl + 8) + 16 * r, 2.0 * (s % 2)); RVnum(*(uint64_t*)At(co + 8) + 16 * r, (s % 4) != 1 ? 2.0 : 0.0);
    }
    RVarr(rv[100005], sh); RVarr(rv[100006], mo); RVarr(rv[100007], cl); RVarr(rv[100008], co);
    {
        uint64_t arr = Array(2);
        const char* names[2] = {"Duck", "Turtle"};   // the team order says Marbles: the instances must win
        for (int k = 0; k < 2; k++) {
            uint64_t txt = Alloc(16), ref = Alloc(16); std::strcpy((char*)At(txt), names[k]); W64(ref, txt);
            uint64_t e = *(uint64_t*)At(arr + 8) + 16 * k; W64(e, ref); W32(e + 8, 0); W32(e + 12, 1);
        }
        RVarr(rv[100016], arr);
    }
    RVnum(rv[100003], 0);   // the global says Marbles; the controlled instance (by its id) is Checkers
    // Instances: an id map of 64 buckets; each instance has its variable map, object index and flags.
    const uint64_t buckets = Alloc(16 * 64);
    W64(kBase + 0x216BA58, buckets); W32(kBase + 0x216BA58 + 8, 63);
    // the runtime has written the package's HUD patches: all but the last site hold a nop
    for (uint32_t at : {0xB7EF50u, 0xB7EFB4u, 0xB7F160u, 0xB7F39Cu, 0xB7F634u, 0xB7F694u, 0xB7F8A8u, 0xB7F8F8u, 0xB7F9A4u,
                        0xB7FAD8u, 0xB7FB58u, 0xB7FCF4u, 0xB7FD40u, 0xB80034u, 0xB80094u, 0xB802A8u})
        W32(kBase + at, 0xD503201Fu);
    W32(kBase + 0xB802F8, 0x97D9BB3Bu);
    auto make = [&](int id, int object, std::vector<std::pair<int, double>> vars) {
        const uint64_t inst = Alloc(0x100), imap = Alloc(0x20), iel = Alloc(16 * 16), node = Alloc(0x20);
        W64(inst + 0x48, imap); W32(imap, 16); W32(imap + 8, 15); W64(imap + 0x10, iel);
        W32(inst + 0xB8, 0); W32(inst + 0xC0, (uint32_t)object);
        for (auto& [vid, val] : vars) {
            uint64_t r = Alloc(16); RVnum(r, val);
            uint32_t h = uint32_t(vid + 1) & 0x7FFFFFFF, i = h & 15; while (*(uint32_t*)At(iel + i * 16 + 12)) i = (i + 1) & 15;
            W64(iel + i * 16, r); W32(iel + i * 16 + 8, (uint32_t)vid); W32(iel + i * 16 + 12, h);
        }
        const uint64_t slot = buckets + uint64_t(id & 63) * 16;
        W64(node + 8, *(uint64_t*)At(slot)); W32(node + 0x10, (uint32_t)id); W64(node + 0x18, inst); W64(slot, node);
        return inst;
    };
    auto unlink = [&](int id) {   // the instance is destroyed: out of the id map
        const uint64_t slot = buckets + uint64_t(id & 63) * 16;
        uint64_t prev = 0, n = *(uint64_t*)At(slot);
        while (n) {
            if (*(int32_t*)At(n + 0x10) == id) { uint64_t nx = *(uint64_t*)At(n + 8); if (prev) W64(prev + 8, nx); else W64(slot, nx); return; }
            prev = n; n = *(uint64_t*)At(n + 8);
        }
    };
    // oPlayer1 (Marbles) is the companion, oPlayer2 (Checkers) leads
    make(100500, 697, {{100018, 1}, {100014, 1}, {100015, 0}});
    make(100501, 698, {{100018, 0}, {100014, 0}, {100015, 1}});
    // stage 2's letters C, O, M (coinNumber 1..3), alive and not collected before; its row says 0x3
    for (int k = 1; k <= 3; k++) make(100600 + k, 266, {{100017, double(k)}, {100020, 0}});

    EdenDsmodHostApi host{};
    host.abi_version = EDEN_DSMOD_MODULE_ABI_VERSION; host.struct_size = sizeof host; host.abi_hash = EDEN_DSMOD_MODULE_ABI_HASH;
    host.main_base = kBase; host.main_size = 0x2470000;
    host.read_memory = ReadMem; host.read_romfs = ReadRomfs; host.publish_text = PubText; host.publish_i64 = PubI64; host.log = LogFn;

    const EdenDsmodModuleApi* m = eden_dsmod_get_module(EDEN_DSMOD_MODULE_ABI_VERSION, EDEN_DSMOD_MODULE_ABI_HASH);
    const EdenDsmodModuleExtensions* x = eden_dsmod_get_extensions(EDEN_DSMOD_EXT_VERSION, EDEN_DSMOD_EXT_HASH);
    if (!m || !x || !m->supports_build("B0A854D40EBE23AA2E1D1B6C")) { std::puts("FAIL: module table"); return 1; }
    void* inst = m->create(&host, "{}");
    int fails = 0;
    auto page = [&](const char* name, int room) {
        W32(kBase + 0x2187250, (uint32_t)room);
        for (int t = 0; t < 31; t++) m->sample(inst, &host);
        std::string key = g_pub["ws.page"];
        std::printf("%s: %s\n", name, key.c_str());
        std::string fn = g_out + "/" + name + ".png";
        if (!x->load_image(inst, &host, key.c_str(), &fn, Sink)) { std::printf("FAIL: %s did not render\n", name); fails++; }
        if (g_pub["ws.hero_on"] == "1") {
            std::string hk = g_pub["ws.hero"], hf = g_out + "/" + name + "_hero.png";
            if (!x->load_image(inst, &host, hk.c_str(), &hf, Sink)) { std::printf("FAIL: %s hero %s\n", name, hk.c_str()); fails++; }
        }
    };
    // First the stand-by page: it makes the worker load game.win.
    W32(kBase + 0x2187250, 1);
    m->sample(inst, &host);
    std::string boot = g_out + "/boot.png";
    if (!x->load_image(inst, &host, g_pub["ws.page"].c_str(), &boot, Sink)) { std::puts("FAIL: boot page"); fails++; }
    // Rooms by index of name.
    auto room_of = [&](const char* n) {
        // ROOM chunk name list, read the same way the module does (through the game data)
        for (size_t p = 8; p + 8 < g_win.size();) {
            uint32_t sz; std::memcpy(&sz, &g_win[p + 4], 4);
            if (!std::memcmp(&g_win[p], "ROOM", 4)) {
                uint32_t cnt; std::memcpy(&cnt, &g_win[p + 8], 4);
                for (uint32_t i = 0; i < cnt; i++) {
                    uint32_t a, s; std::memcpy(&a, &g_win[p + 12 + 4 * i], 4); std::memcpy(&s, &g_win[a], 4);
                    if (!std::strcmp((const char*)&g_win[s], n)) return (int)i;
                }
            }
            p += 8 + sz;
        }
        return -1;
    };
    page("standby", room_of("sTitle"));
    page("stage_s2", room_of("s2"));
    unlink(100603);   // the M is picked up
    page("stage_s2_picked", room_of("s2"));
    if (g_pub["ws.page"].find("p:2:1:1:2:1:1:") == std::string::npos || g_pub["ws.page"].find(";2.7.") == std::string::npos) { std::printf("FAIL: Checkers and the M picked up do not show\n"); fails++; }
    // the end of stage 2: the game moves stageNumber on before the room changes (1.0.5 then read row 5 for stage 2)
    RVnum(rv[100001], 5);
    page("stage_s2_end", room_of("s2"));
    RVnum(rv[100002], 2);
    page("map_w1", room_of("w1"));
    if (g_pub["ws.page"].find(";2.3.3.0.1;") == std::string::npos) { std::printf("FAIL: stage 2 on the map does not read its own row\n"); fails++; }
    // stage 3 is row 2: its E set to 1 (not the 2 collectible_Save writes) is not collected, as on the game's map
    {
        const uint64_t row2 = *(uint64_t*)At(*(uint64_t*)At(sh + 8) + 16 * 2);
        RVnum(*(uint64_t*)At(row2 + 8) + 16 * 3, 1.0);
        page("map_w1_s3", room_of("w1"));
        if (g_pub["ws.page"].find(";3.17.0.1.1;") == std::string::npos) { std::printf("FAIL: stage 3 does not read row 2 the way the game's map does\n"); fails++; }
    }
    RVnum(rv[100001], 14);
    page("stage_s14b1", room_of("s14b1"));
    RVnum(rv[100002], 13);
    page("map_w2", room_of("w2"));
    m->destroy(inst);
    std::printf("%s (%d failures)\n", fails ? "FAILED" : "OK", fails);
    return fails ? 1 : 0;
}
