// SPDX-License-Identifier: GPL-3.0-or-later
// What the companion reads of the running game: Super Mario Galaxy 2 1.4.0 (main build 4C4513D976582B4A7A766401A8EA6DBF). The game is compiled for
// the Switch's own CPU (NERD's Hagi stands in only for the Wii's GPU, DSP and disc), so its objects are native little-endian C++ objects, reached from
// one global. Every offset below was read from main's code, and its head names the code it came from (offsets from main's start):
//
//   main+0x98a85178  SingletonHolder<GameSystem>::sInstance        (main+0x821d0: made and stored there; main+0xb75f0 reads it)
//   GameSystem+0x48  the scene controller                           (main+0xb75f0 getCurrentStageName: [GameSystem+0x48] + 0x40)
//     +0x40          the current stage's name, char[0x40]           (main+0xb75f0)
//     +0x80 / +0x84  scenario number / selected scenario (-1: none) (main+0xb7540: the selected one unless -1, then +0x80; main+0x9727c: +0x80 > 0 = decided)
//   GameSystem+0x18  the game data holder's owner                   (main+0x822e0: made by main+0x94e74, stored at +0x18)
//     +0x10          the game data's container (0x78 bytes)          (main+0x94ec0: main+0xa81b8 makes it, stored at +0x10)
//       +0x18        the current user's game data (0x20 bytes)      (main+0xa8268: main+0xb15dc; +0x28 is a second one, main+0xa827c; the save handler
//                                                                    main+0xa9384 takes +0x18, so +0x18 is the one saved: the current one)
//         +0x00      the user file (0x48 bytes)                     (main+0xb1604: main+0x88f90, stored at +0)
//           +0x10    GameDataPlayerStatus                           (main+0x88ff8: main+0xac49c, stored at +0x10)
//             +0x10 u8  mPlayerLeft (lives)   +0x12 u16 mStockedStarPieceNum (Star Bits)   +0x14 u16 mStockedCoinNum   (its serializer, main+0xac6a0)
//           +0x18    GameDataAllGalaxyStorage                       (main+0x88fbc: main+0xab710, stored at +0x18)
//             +0x08  GameDataSomeGalaxyStorage* [ ]   +0x18 s32 count (at most 0x60)    (main+0xab710)
//   GameSystem+0x48 +0x148 +0x20  the scene's SceneObjHolder (main+0x182eb0 -> main+0x971fc: [[sc+0x148]+0x20]); its objects by id, 8 bytes each
//                                  (main+0x182e1c: ldr x0, [x0, w1, sxtw #3])
//     [0x15]         MarioHolder ("マリオ保持", made at main+0x1af970; main+0x1af9f0 asks the holder for object 0x15)
//       +0x20        the MarioActor (main+0x1af9d8 sets it, main+0x1af9e0 returns it: MarioAccess::getPlayerActor, main+0x1ad58c)
//         +0x1c      its position, 3 floats (main+0xe5f94, the player position getter: actor + 0x1c, or, riding (u8 +0x1460), the ride's at +0x1448 -> +0x30)
//               each +0x00 const char* galaxy name, +0x08 u8 mScenarioNum, +0x09 u8 mGalaxyState, +0x0a u8 mFlag,
//                    +0x10 the scenarios, 0x10 bytes each: +0x08 u8 mFlag, bit 0 the Power Star; +0x18 s32 their count   (main+0xab320, main+0xab420)
#pragma once
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "dsmod_module_abi.h"

namespace smg {

constexpr uint64_t kGameSystem = 0x98a85178;

struct Galaxy { std::string name; uint8_t state = 0, flag = 0; std::vector<uint8_t> scenario_flags; };
struct Live {
    bool system = false;        // GameSystem is there
    bool data = false;          // the user's game data is there (a file is loaded)
    std::string stage;          // the current stage ("" outside one)
    int scenario = 0;           // the scenario being played (0 none)
    int lives = 0, star_bits = 0, coins = 0;
    bool player = false;        // the player's position is there (in a galaxy, once the scene is up)
    float pos[3] = {0, 0, 0};
    std::vector<Galaxy> galaxies;
};

class Reader {
public:
    explicit Reader(const EdenDsmodHostApi* h) : h_(h) {}
    template <class T> bool Get(uint64_t a, T& v) const { return a >= 0x1000 && h_->read_memory(h_->userdata, a, &v, sizeof v); }
    uint64_t Ptr(uint64_t a) const { uint64_t v = 0; return Get(a, v) && (v & 7) == 0 && v >= 0x1000 && v < (1ull << 48) ? v : 0; }   // an object's address (8-aligned)
    uint64_t CPtr(uint64_t a) const { uint64_t v = 0; return Get(a, v) && v >= 0x1000 && v < (1ull << 48) ? v : 0; }                 // a string's address (any alignment)
    std::string Str(uint64_t a, size_t max) const {
        std::string s; char buf[64];
        while (s.size() < max && a) {
            const size_t n = std::min(sizeof buf, max - s.size());
            if (!h_->read_memory(h_->userdata, a, buf, n)) { // near the end of a mapping: byte by byte
                char c; if (!h_->read_memory(h_->userdata, a, &c, 1) || !c) break; s.push_back(c); a++; continue;
            }
            for (size_t i = 0; i < n; i++) { if (!buf[i]) return Printable(s) ? s : std::string{}; s.push_back(buf[i]); }
            a += n;
        }
        return Printable(s) ? s : std::string{};
    }
    static bool Printable(const std::string& s) { for (char c : s) if (uint8_t(c) < 0x20 || uint8_t(c) > 0x7e) return false; return true; }

    Live Read(bool galaxies) const {
        Live l;
        const uint64_t gs = Ptr(h_->main_base + kGameSystem);
        if (!gs) return l;
        l.system = true;
        if (const uint64_t sc = Ptr(gs + 0x48)) {
            l.stage = Str(sc + 0x40, 0x3f);
            int32_t cur = 0, sel = -1; Get(sc + 0x80, cur); Get(sc + 0x84, sel);
            l.scenario = sel != -1 ? sel : cur;
            if (l.scenario < 0 || l.scenario > 32) l.scenario = 0;
            ReadPlayer(sc, l);
        }
        const uint64_t owner = Ptr(gs + 0x18), box = owner ? Ptr(owner + 0x10) : 0, user = box ? Ptr(box + 0x18) : 0, file = user ? Ptr(user) : 0;
        if (!file) return l;
        const uint64_t ps = Ptr(file + 0x10), ags = Ptr(file + 0x18);
        if (ps) {
            uint8_t lives = 0; uint16_t bits = 0, coins = 0;
            if (Get(ps + 0x10, lives) && Get(ps + 0x12, bits) && Get(ps + 0x14, coins)) {
                l.data = true; l.lives = lives; l.star_bits = bits; l.coins = coins;
            }
        }
        if (galaxies && ags) {
            const uint64_t arr = Ptr(ags + 8); int32_t n = 0;
            if (arr && Get(ags + 0x18, n) && n > 0 && n <= 0x60) {
                for (int i = 0; i < n; i++) {
                    const uint64_t g = Ptr(arr + 8ull * i); if (!g) continue;
                    Galaxy gx; gx.name = Str(CPtr(g), 0x3f);
                    if (gx.name.empty()) continue;
                    Get(g + 9, gx.state); Get(g + 10, gx.flag);
                    const uint64_t sa = Ptr(g + 0x10); int32_t sn = 0;
                    if (sa && Get(g + 0x18, sn) && sn > 0 && sn <= 32)
                        for (int k = 0; k < sn; k++) { uint8_t f = 0; Get(sa + 0x10ull * k + 8, f); gx.scenario_flags.push_back(f); }
                    l.galaxies.push_back(std::move(gx));
                }
            }
        }
        return l;
    }

    // the player's position (the ride's, as the game's own getter, when one is set)
    void ReadPlayer(uint64_t sc, Live& l) const {
        const uint64_t scene = Ptr(sc + 0x148), holder = scene ? Ptr(scene + 0x20) : 0, mh = holder ? Ptr(holder + 0x15 * 8) : 0, actor = mh ? Ptr(mh + 0x20) : 0;
        if (!actor) return;
        uint64_t at = actor;
        uint8_t riding = 0;   // main+0x1ad7c4: the byte at +0x1460
        if (Get(actor + 0x1460, riding) && riding) if (const uint64_t ride = Ptr(actor + 0x1448)) if (const uint64_t r = Ptr(ride + 0x30)) at = r;
        float p[3];
        if (!Get(at + 0x1c, p)) return;
        for (float v : p) if (!(std::fabs(v) < 1e7f)) return;   // not a position (NaN, or far beyond any galaxy)
        std::memcpy(l.pos, p, sizeof p); l.player = true;
    }

private:
    const EdenDsmodHostApi* h_;
};

} // namespace smg
