// SPDX-License-Identifier: GPL-3.0-or-later
// A test of the companion on Linux, against the player's own RomFS files (kept outside the repository) and a made-up copy of the game's objects:
//   g++ -std=c++17 -O2 -I module -I ../../../dm/peanuts/rt/mods module/host_test.cpp -o host_test && ./host_test <romfs dir>
// It checks the reader of smg_live.h on a memory image laid out as smg_live.h says, the files of smg_fmt.h (counts and sizes, no text printed),
// draws every kind of page and times it. Nothing of the game is written anywhere.
#include <chrono>
#include <cstdio>
#include <fstream>
#include <map>
#include <string>

#include "0100FD8022DAA000.cpp"

static std::string g_root;
static std::map<uint64_t, std::vector<uint8_t>> g_mem;   // made-up memory: page base -> bytes
static uint64_t g_main = 0x7000000000ull;

static bool ReadMem(void*, uint64_t a, void* out, size_t n) {
    for (const auto& [base, bytes] : g_mem)
        if (a >= base && a + n <= base + bytes.size()) { std::memcpy(out, &bytes[a - base], n); return true; }
    return false;
}
static size_t ReadRomfs(void*, const char* path, uint64_t off, void* out, size_t n) {
    std::ifstream f(g_root + "/" + path, std::ios::binary);
    if (!f) return 0;
    f.seekg(0, std::ios::end); const size_t size = size_t(f.tellg());
    if (!out) return size;
    if (off >= size) return 0;
    f.seekg(std::streamoff(off)); const size_t m = std::min(n, size - size_t(off));
    f.read(static_cast<char*>(out), std::streamsize(m)); return m;
}
static void LogFn(void*, uint32_t, const char* m) { std::printf("  log: %s\n", m); }
static std::map<std::string, std::string> g_text; static std::map<std::string, int64_t> g_int;
static void PubText(void*, const char* n, const char* v) { g_text[n] = v; }
static void PubI64(void*, const char* n, int64_t v) { g_int[n] = v; }
static int64_t GetI64(void*, const char* n, int64_t fb) { return std::string(n) == "__pn_tp_host" ? 1 : fb; }

template <class T> void Put(uint64_t a, T v) { for (auto& [base, b] : g_mem) if (a >= base && a + sizeof v <= base + b.size()) { std::memcpy(&b[a - base], &v, sizeof v); return; } std::abort(); }
static void PutStr(uint64_t a, const char* s) { for (size_t i = 0; i <= std::strlen(s); i++) Put<char>(a + i, s[i]); }

static int fails = 0;
#define CHECK(c, ...) do { if (!(c)) { fails++; std::printf("✗ " __VA_ARGS__); std::printf("\n"); } else { std::printf("✓ " __VA_ARGS__); std::printf("\n"); } } while (0)

int main(int argc, char** argv) {
    if (argc < 2) { std::printf("usage: host_test <romfs dir>\n"); return 2; }
    g_root = argv[1];
    // made-up objects, laid out as smg_live.h reads them
    g_mem[(g_main + smg::kGameSystem) & ~0xfffull] = std::vector<uint8_t>(0x1000, 0);   // the page of main's bss that holds the GameSystem pointer
    const uint64_t H = 0x5000000000ull; g_mem[H] = std::vector<uint8_t>(0x10000, 0);
    const uint64_t gs = H, sc = H + 0x200, owner = H + 0x400, box = H + 0x500, user = H + 0x600, file = H + 0x700, ps = H + 0x800, ags = H + 0x900,
                   arr = H + 0xa00, g1 = H + 0xc00, g2 = H + 0xd00, s1 = H + 0x1000, s2 = H + 0x1200, n1 = H + 0x2001, n2 = H + 0x2101;   // names unaligned on purpose
    Put<uint64_t>(g_main + smg::kGameSystem, gs);
    Put<uint64_t>(gs + 0x48, sc); PutStr(sc + 0x40, "IslandFleetGalaxy"); Put<int32_t>(sc + 0x80, 2); Put<int32_t>(sc + 0x84, -1);
    Put<uint64_t>(gs + 0x18, owner); Put<uint64_t>(owner + 0x10, box); Put<uint64_t>(box + 0x18, user); Put<uint64_t>(user, file);
    Put<uint64_t>(file + 0x10, ps); Put<uint8_t>(ps + 0x10, 7); Put<uint16_t>(ps + 0x12, 1234); Put<uint16_t>(ps + 0x14, 55);
    Put<uint64_t>(file + 0x18, ags); Put<uint64_t>(ags + 8, arr); Put<int32_t>(ags + 0x18, 2);
    Put<uint64_t>(arr, g1); Put<uint64_t>(arr + 8, g2);
    PutStr(n1, "IslandFleetGalaxy"); Put<uint64_t>(g1, n1); Put<uint64_t>(g1 + 0x10, s1); Put<int32_t>(g1 + 0x18, 3);
    Put<uint8_t>(s1 + 0x08, 1); Put<uint8_t>(s1 + 0x18, 0); Put<uint8_t>(s1 + 0x28, 3);
    PutStr(n2, "YosshiHomeGalaxy"); Put<uint64_t>(g2, n2); Put<uint64_t>(g2 + 0x10, s2); Put<int32_t>(g2 + 0x18, 2);
    Put<uint8_t>(s2 + 0x08, 1); Put<uint8_t>(s2 + 0x18, 1);

    EdenDsmodHostApi host{};
    host.main_base = g_main; host.read_memory = [](void* u, uint64_t a, void* o, size_t n) -> EdenDsmodBool { return ReadMem(u, a, o, n); };
    host.read_romfs = ReadRomfs; host.log = LogFn; host.publish_text = PubText; host.publish_i64 = PubI64; host.get_i64 = GetI64;

    const smg::Reader r(&host);
    const smg::Live l = r.Read(true);
    CHECK(l.system && l.data, "the chain reaches the player status");
    CHECK(l.stage == "IslandFleetGalaxy" && l.scenario == 2, "stage and scenario (selected -1: the current one)");
    CHECK(l.lives == 7 && l.star_bits == 1234 && l.coins == 55, "lives, Star Bits, coins");
    CHECK(l.galaxies.size() == 2 && l.galaxies[0].scenario_flags.size() == 3 && l.galaxies[1].name == "YosshiHomeGalaxy", "the galaxies (names at unaligned addresses)");
    CHECK(SupportsBuild("4C4513D976582B4A7A766401A8EA6DBF00000000") && !SupportsBuild("A071148FE679E76D"), "build: 1.4.0 yes, 1.0.0 no");

    void* in = Create(&host, "");
    for (int t = 0; t < 2; t++) Sample(in, &host);
    CHECK(g_text["sm2.page"] == "module:sm2:p:1" && g_text["sm2.counters"] == "module:sm2:c:1", "first sample publishes page 1 and counters 1");
    CHECK(g_int["__pn_tp_rect"] == (int64_t(kTpX) | int64_t(kTpY) << 16 | int64_t(kTpW) << 32 | int64_t(kTpH) << 48) && g_int["__pn_tp_mode"] == 0, "the trackpad's area and mode");
    OnAction(in, "mode", 0); OnAction(in, "mode", 0);
    for (int t = 0; t < 15; t++) Sample(in, &host);
    CHECK(g_int["__pn_tp_rect"] == 0, "Off removes the trackpad's area");
    OnAction(in, "mode", 0);
    for (int t = 0; t < 15; t++) Sample(in, &host);
    CHECK(g_int["__pn_tp_rect"] != 0 && g_int["__pn_tp_mode"] == 0, "back to Trackpad");

    // the files and the pages
    struct Sink { size_t n = 0; uint32_t w = 0, h = 0; size_t opaque = 0; } sink;
    const auto sinkfn = [](void* rcv, uint32_t w, uint32_t h, const uint8_t* px, size_t n) {
        auto* s = static_cast<Sink*>(rcv); s->n = n; s->w = w; s->h = h; s->opaque = 0;
        for (size_t i = 3; i < n; i += 4) s->opaque += px[i] > 0;
        if (const char* d = std::getenv("SM2_DUMP")) {   // raw RGBA of each image drawn, for a look at the layout without the game's fonts (an empty romfs dir)
            static int k; char path[512]; std::snprintf(path, sizeof path, "%s/%02d_%ux%u.rgba", d, k++, w, h);
            if (FILE* f = std::fopen(path, "wb")) { std::fwrite(px, 1, n, f); std::fclose(f); }
        }
    };
    const auto t0 = std::chrono::steady_clock::now();
    CHECK(LoadImage(in, &host, g_text["sm2.page"].c_str(), &sink, sinkfn) && sink.w == kW && sink.h == kH, "a galaxy page draws (%u x %u)", sink.w, sink.h);
    const auto t1 = std::chrono::steady_clock::now();
    auto* inst = static_cast<Instance*>(in);
    std::printf("  first page with the assets: %.0f ms\n", std::chrono::duration<double, std::milli>(t1 - t0).count());
    {
        auto& a = *inst->assets;
        CHECK(a.menu.ok() && a.menu.format() == 2, "the menu font (IA4)");
        CHECK(a.message.ok() && a.message.format() == 0, "the message font (I4)");
        CHECK(a.galaxy_name.count("GalaxyName_IslandFleetGalaxy") && a.scenario_name.count("ScenarioName_IslandFleetGalaxy1"), "galaxy and mission names (%zu, %zu)", a.galaxy_name.size(), a.scenario_name.size());
        const smg::Glyph g = a.menu.Get(u'A');
        CHECK(g.sheet >= 0 && g.width > 10 && g.advance > 10, "glyph A of the menu font: width %d advance %d", g.width, g.advance);
        // the glyph's ink lies inside its own cell, as the font's layout says
        int inside = 0;
        for (int y = 0; y < a.menu.cell_h(); y++) for (int x = 0; x < g.width; x++) inside += a.menu.Alpha(g.sheet, g.cx + x, g.cy + y) > 128;
        CHECK(inside > 200, "glyph A has ink in its cell (%d texels)", inside);
        const std::u16string& nm = a.galaxy_name["GalaxyName_IslandFleetGalaxy"];
        CHECK(!nm.empty() && nm.size() < 64, "the galaxy name has %zu characters", nm.size());
    }
    const auto t2 = std::chrono::steady_clock::now();
    CHECK(LoadImage(in, &host, g_text["sm2.page"].c_str(), &sink, sinkfn), "the same page again");
    const auto t3 = std::chrono::steady_clock::now();
    std::printf("  a page (assets loaded): %.0f ms\n", std::chrono::duration<double, std::milli>(t3 - t2).count());
    CHECK(LoadImage(in, &host, g_text["sm2.counters"].c_str(), &sink, sinkfn) && sink.w == kCountW && sink.opaque > 1000, "the counters draw (%zu opaque px)", sink.opaque);
    const auto t4 = std::chrono::steady_clock::now();
    std::printf("  counters: %.1f ms\n", std::chrono::duration<double, std::milli>(t4 - t3).count());
    // elsewhere: the ship (not a galaxy with stars), and the waiting page
    PutStr(sc + 0x40, "MarioFaceShipGalaxy");
    for (int t = 0; t < 15; t++) Sample(in, &host);
    CHECK(inst->last.kind == 2, "the ship is the chart of all galaxies");
    CHECK(LoadImage(in, &host, g_text["sm2.page"].c_str(), &sink, sinkfn), "the chart draws");
    Put<uint64_t>(g_main + smg::kGameSystem, 0);
    for (int t = 0; t < 15; t++) Sample(in, &host);
    CHECK(inst->last.kind == 0 && g_int["__pn_tp_rect"] == 0, "no game: the waiting page, no trackpad");
    CHECK(LoadImage(in, &host, g_text["sm2.page"].c_str(), &sink, sinkfn), "the waiting page draws");
    Destroy(in);
    std::printf("== %d failed ==\n", fails);
    return fails != 0;
}
