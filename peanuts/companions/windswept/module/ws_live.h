// SPDX-License-Identifier: GPL-3.0-or-later
// Reads Windswept's live state out of the running game: its GameMaker (YYC) global variables.
//
// How the runner keeps them (main of build B0A854D40EBE23AA, read from its code):
//   - g_pGlobal, the global instance, is a pointer at main+0x2186EA8 (GOT slot main+0x191BC40,
//     the scope every global access loads: gml_Script_collectible_Save, gml_Script_stage_Name).
//   - A YYC variable reference is a record {const char* name; int32 id} (YYVAR); the runner fills
//     id in at start-up. The module checks each record's name before it trusts its id.
//   - The instance's variables are a hash map at +0x48 (the runner's lookup, main+0x10CBB80):
//     {int32 size; int32 used; int32 mask; int32 grow; Element* elements}, an Element is
//     {RValue* value; int32 key; uint32 hash} with hash = (id + 1) & 0x7FFFFFFF, linear probing.
//     Its yyvars array (+0x08) is used instead when it is set (main+0x10CCFE4).
//   - An RValue is {8-byte value; uint32 flags; uint32 kind}; kind 0 real, 2 array, 7 int32,
//     10 int64, 13 bool. An array is {...; RValue* items at +0x08; int32 length at +0x24}
//     (array_length, main+0x1044070; array element store, main+0xF835C0).
//   - The current room index is an int32 at main+0x2187250 (the builtin "room" getter,
//     main+0x11E59E0).
//   - An instance by its id (id > 99999): the runner's id map at main+0x216BA58 is
//     {Bucket* buckets; uint32 mask}, a bucket's first 8 bytes are a chain of nodes
//     {...; Node* next at +0x08; int32 id at +0x10; CInstance* at +0x18} (the instance
//     iterator's set-up, main+0x10FAC24). An instance keeps its variables as the global does.
//   - A reference RValue (kind 15) holds the id in its low 32 bits; a kind 6 one a pointer.
//   - A string RValue (kind 1) points to {const char* text; ...}.
//   - An instance's object index is an int32 at +0xC0 (the builtin "object_index" getter,
//     main+0x11E9220), its flags an uint32 at +0xB8 (instance_exists skips 0x100003 there).
#pragma once
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "dsmod_module_abi.h"

namespace ws {

struct LiveOffsets {
    uint64_t global_ptr = 0x2186EA8;
    uint64_t room_index = 0x2187250;
    uint64_t id_map = 0x216BA58;
};

class Live {
public:
    enum Var {
        kStageNumber, kHudStageNumber, kPlayerCharacter, kPlayerTeamOrder,
        kArrShards, kArrMoon, kArrCloud, kArrComet, kSunCoin, kCoins, kIsOverworld, kInBonus,
        kPlayer, kIsDuck, kIsTurtle, kArrCharacters,
        kCoinNumber, kIsCompanion, kHasControl, kCollected,
        kCStage, kCShards, kCMoon, kCCloud, kCComet, kCSun,
        kVarCount
    };

    void SetHost(const EdenDsmodHostApi* host) { h_ = host; base_ = host ? host->main_base : 0; }
    void Reset(const EdenDsmodHostApi* host) {
        h_ = host; base_ = host ? host->main_base : 0; ids_ok_ = false;
        for (auto& i : ids_) i = -1;
    }

    // Resolves the YYVAR ids (once they are filled in by the runner). True when all are known.
    bool ResolveIds() {
        if (ids_ok_) return true;
        static const struct { uint64_t off; const char* name; } kVars[kVarCount] = {
            {0x195A690, "stageNumber"},      {0x19530B0, "HUD_StageNumber"},
            {0x1957980, "player_Character"}, {0x1957DF0, "player_TeamOrder"},
            {0x194D8C0, "array_CometShards"}, {0x194D940, "array_MoonCoins"},
            {0x194D8A0, "array_CloudCoins"},  {0x194D8B0, "array_CometCoins"},
            {0x194F410, "collected_SunCoin"}, {0x194F270, "coins"},
            {0x1954950, "isOverworldRoom"},   {0x1954880, "isInBonusStage"},
            {0x1957890, "player"},            {0x1954710, "isDuck"},
            {0x1954BC0, "isTurtle"},          {0x194D890, "array_Characters"},
            {0x194F230, "coinNumber"},        {0x1954650, "isCompanion"},
            {0x1952BF0, "hasControl"},        {0x194F3D0, "collected"},
            {0x1950050, "cStage"},            {0x1950030, "cShards"},
            {0x194F0D0, "cMoon"},             {0x194EB60, "cCloud"},
            {0x194EB70, "cComet"},            {0x1950060, "cSun"},
        };
        bool all = true;
        for (int i = 0; i < kVarCount; i++) {
            if (ids_[i] >= 0) continue;
            uint64_t name_ptr = 0; int32_t id = -1;
            if (!Read(base_ + kVars[i].off, &name_ptr, 8) || !Read(base_ + kVars[i].off + 8, &id, 4)) { all = false; continue; }
            char buf[40] = {0};
            const size_t n = std::strlen(kVars[i].name) + 1;
            if (!Read(name_ptr, buf, n) || std::memcmp(buf, kVars[i].name, n) != 0) { bad_name_ = true; all = false; continue; }
            if (id < 0) { all = false; continue; }
            ids_[i] = id;
        }
        ids_ok_ = all;
        return all;
    }
    bool BadName() const { return bad_name_; }
    // Each step of reading array_CometShards, for the log: where the read stops.
    std::string Trace() {
        char b[512]; std::string t;
        uint64_t name_ptr = 0; int32_t id = -1;
        const uint64_t rec = base_ + 0x194D8C0;
        const bool r1 = Read(rec, &name_ptr, 8), r2 = Read(rec + 8, &id, 4);
        char nm[24] = {0}; const bool r3 = name_ptr && Read(name_ptr, nm, 18);
        std::snprintf(b, sizeof b, "record %s name@%#llx %s '%.18s' id %d; ", (r1 && r2) ? "read" : "UNREADABLE", (unsigned long long)name_ptr, r3 ? "read" : "unreadable", nm, id);
        t += b;
        uint64_t g = 0; const bool r4 = Read(base_ + off_.global_ptr, &g, 8);
        uint64_t map = 0, yy = 0; int32_t kind7c = -1;
        if (g) { Read(g + 0x48, &map, 8); Read(g + 0x08, &yy, 8); Read(g + 0x7c, &kind7c, 4); }
        std::snprintf(b, sizeof b, "global %s %#llx (map %#llx, yyvars %#llx, kind %d); ", r4 ? "ptr" : "UNREADABLE", (unsigned long long)g, (unsigned long long)map, (unsigned long long)yy, kind7c);
        t += b;
        if (map) {
            struct { int32_t size, used, mask, grow; uint64_t elements; } m{};
            Read(map, &m, sizeof m);
            std::snprintf(b, sizeof b, "map size %d used %d mask %d elements %#llx; ", m.size, m.used, m.mask, (unsigned long long)m.elements);
            t += b;
        }
        if (id >= 0 && g) {
            const uint64_t v = InstanceVar(g, id);
            RV r; const bool ok = Value(v, r);
            std::snprintf(b, sizeof b, "var %#llx %s kind %u raw %#llx", (unsigned long long)v, ok ? "read" : "unreadable", r.kind, (unsigned long long)r.raw);
            t += b;
        }
        int32_t room = -1; Read(base_ + off_.room_index, &room, 4);
        std::snprintf(b, sizeof b, "; room %d", room);
        return t + b;
    }
    int Id(Var v) const { return ids_[v]; }

    int Room() {
        int32_t r = -1;
        if (!Read(base_ + off_.room_index, &r, 4)) return -1;
        return r;
    }

    // The RValue address of a global variable, 0 when there is none (yet).
    uint64_t GlobalVar(Var v) {
        if (ids_[v] < 0) return 0;
        uint64_t g = 0;
        if (!Read(base_ + off_.global_ptr, &g, 8) || !g) return 0;
        return InstanceVar(g, ids_[v]);
    }

    uint64_t InstanceVar(uint64_t inst, int32_t id) {
        uint64_t map = 0, yyvars = 0;
        Read(inst + 0x48, &map, 8);
        if (map) {
            struct { int32_t size, used, mask, grow; uint64_t elements; } m;
            if (!Read(map, &m, sizeof m) || !m.elements || m.mask <= 0 || m.size <= 0 || m.size > (1 << 24)) return 0;
            const uint32_t hash = uint32_t(id + 1) & 0x7FFFFFFFu;
            uint32_t idx = hash & uint32_t(m.mask);
            for (int probe = 0; probe < m.size; probe++) {
                struct { uint64_t value; int32_t key; uint32_t hash; } e;
                if (!Read(m.elements + uint64_t(idx) * 16, &e, 16)) return 0;
                if (e.hash == 0) return 0;
                if (e.hash == hash) return e.value;
                idx = (idx + 1) & uint32_t(m.mask);
            }
            return 0;
        }
        if (Read(inst + 0x08, &yyvars, 8) && yyvars) return yyvars + uint64_t(id) * 16;
        return 0;
    }

    struct RV { double num = NAN; uint64_t raw = 0; uint32_t kind = 0xffffff; };
    bool Value(uint64_t addr, RV& out) {
        if (!addr) return false;
        struct { uint64_t v; uint32_t flags, kind; } r;
        if (!Read(addr, &r, 16)) return false;
        out.raw = r.v; out.kind = r.kind & 0xffffff;
        double d; std::memcpy(&d, &r.v, 8);
        switch (out.kind) {
        case 0: case 13: out.num = d; break;
        case 1: {   // a string: "1" / "true" read as numbers, anything else NaN
            uint64_t ref = r.v, txt = 0; char b[16] = {0};
            if (ref && Read(ref, &txt, 8) && txt && Read(txt, b, 15)) {
                if (!std::strcmp(b, "true")) out.num = 1; else if (!std::strcmp(b, "false")) out.num = 0;
                else { char* e = nullptr; double v = std::strtod(b, &e); out.num = (e && e != b) ? v : NAN; }
            } else out.num = NAN;
            break;
        }
        case 7: out.num = (double)(int32_t)r.v; break;
        case 10: out.num = (double)(int64_t)r.v; break;
        default: out.num = NAN; break;
        }
        return true;
    }
    // The instance an RValue names (a pointer, a reference or an instance id), 0 when none.
    uint64_t InstanceOf(uint64_t rvalue_addr) {
        RV r; if (!Value(rvalue_addr, r)) return 0;
        if (r.kind == 6) return r.raw;
        int64_t id = -1;
        if (r.kind == 15) id = (int32_t)(uint32_t)r.raw;
        else if (!std::isnan(r.num)) id = (int64_t)r.num;
        if (id <= 99999 || id > 0x7FFFFFFF) return 0;
        struct { uint64_t buckets; uint32_t mask; } m;
        if (!Read(base_ + off_.id_map, &m, 12) || !m.buckets) return 0;
        uint64_t node = 0;
        if (!Read(m.buckets + uint64_t(uint32_t(id) & m.mask) * 16, &node, 8)) return 0;
        for (int hop = 0; node && hop < 64; hop++) {
            int32_t key = 0; uint64_t next = 0, inst = 0;
            if (!Read(node + 0x10, &key, 4)) return 0;
            if (key == (int32_t)id) { Read(node + 0x18, &inst, 8); return inst; }
            if (!Read(node + 0x08, &next, 8)) return 0;
            node = next;
        }
        return 0;
    }
    // Every instance the runner knows (its id map), with its object index; f returns false to stop.
    template <class F> void ForEachInstance(F f) {
        struct { uint64_t buckets; uint32_t mask; } m;
        if (!Read(base_ + off_.id_map, &m, 12) || !m.buckets || m.mask == 0 || m.mask > (1u << 20)) return;
        const size_t n = size_t(m.mask) + 1;
        std::vector<uint64_t> b(n * 2);
        if (!Read(m.buckets, b.data(), n * 16)) return;
        for (size_t i = 0; i < n; i++) {
            uint64_t node = b[i * 2];
            for (int hop = 0; node && hop < 64; hop++) {
                struct { uint64_t a, next; int32_t key, pad; uint64_t inst; } nd;
                if (!Read(node, &nd, sizeof nd)) break;
                if (nd.inst) {
                    struct { uint32_t flags, pad; int32_t object; } h;
                    if (Read(nd.inst + 0xB8, &h, sizeof h) && !(h.flags & 1u))
                        if (!f(nd.inst, h.object, nd.key)) return;
                }
                node = nd.next;
            }
        }
    }
    // A variable of an instance, as a number (NaN when absent).
    double InstanceNumber(uint64_t inst, Var v) {
        if (!inst || ids_[v] < 0) return NAN;
        RV r; if (!Value(InstanceVar(inst, ids_[v]), r)) return NAN;
        return r.num;
    }
    // The text of a string RValue ("" when it is not one).
    std::string Text(uint64_t addr) {
        RV r; if (!Value(addr, r) || r.kind != 1 || !r.raw) return {};
        uint64_t txt = 0; char b[64] = {0};
        if (!Read(r.raw, &txt, 8) || !txt) return {};
        for (size_t i = 0; i < sizeof b - 1; i++) { if (!Read(txt + i, &b[i], 1) || !b[i]) break; }
        return b;
    }
    // A row of a per-stage array as the game holds it: each element's kind and value, for the log.
    std::string RawRow(Var v, int stage) {
        auto rows = Items(GlobalVar(v));
        if (stage < 0 || stage >= (int)rows.size()) return "-";
        auto inner = Items(rows[stage], 32);
        std::string t; char b[48];
        if (inner.empty()) { RV e; Value(rows[stage], e); std::snprintf(b, sizeof b, "k%u:%g", e.kind, e.num); return b; }
        t = "[";
        for (size_t k = 0; k < inner.size(); k++) { RV e; Value(inner[k], e); std::snprintf(b, sizeof b, "%sk%u:%g", k ? " " : "", e.kind, e.num); t += b; }
        return t + "]";
    }
    uint32_t Kind(Var v) { RV r; return Value(GlobalVar(v), r) ? r.kind : 0xffffff; }
    double Number(Var v, double fallback = NAN) {
        RV r; if (!Value(GlobalVar(v), r) || std::isnan(r.num)) return fallback;
        return r.num;
    }
    // Elements of an array RValue: their RValue addresses (empty when it is not an array).
    std::vector<uint64_t> Items(uint64_t rvalue_addr, int max_len = 512) {
        std::vector<uint64_t> out;
        RV r; if (!Value(rvalue_addr, r) || r.kind != 2 || !r.raw) return out;
        uint64_t items = 0; int32_t len = 0;
        if (!Read(r.raw + 0x08, &items, 8) || !Read(r.raw + 0x24, &len, 4)) return out;
        if (!items || len <= 0 || len > max_len) return out;
        out.reserve(len);
        for (int i = 0; i < len; i++) out.push_back(items + uint64_t(i) * 16);
        return out;
    }
    // One row's flags in a per-stage array: a nested array gives a bit per element, a number gives
    // one bit. Collected is 2, the value collectible_Save writes and the only one the map's GUI counts
    // (it compares with 2). Returns the element count (0: no such row).
    int StageBits(Var v, int stage, uint32_t& bits) {
        bits = 0;
        auto rows = Items(GlobalVar(v));
        if (stage < 0 || stage >= (int)rows.size()) return 0;
        auto inner = Items(rows[stage], 32);
        if (!inner.empty()) {
            for (size_t k = 0; k < inner.size() && k < 32; k++) {
                RV e; if (Value(inner[k], e) && !std::isnan(e.num) && e.num > 1.5) bits |= 1u << k;
            }
            return (int)inner.size();
        }
        RV e; if (!Value(rows[stage], e)) return 0;
        if (!std::isnan(e.num) && e.num > 1.5) bits = 1;
        return 1;
    }
    // A short description of a global's shape for the log (first sample, and on change).
    std::string Shape(Var v) {
        uint64_t a = GlobalVar(v);
        RV r; if (!Value(a, r)) return "absent";
        if (r.kind != 2) return "kind " + std::to_string(r.kind) + " = " + (std::isnan(r.num) ? std::string("?") : std::to_string(r.num));
        auto rows = Items(a);
        std::string s = "array[" + std::to_string(rows.size()) + "]";
        for (size_t i = 0; i < rows.size() && i < 4; i++) {
            auto in = Items(rows[i], 64);
            RV e; Value(rows[i], e);
            s += in.empty() ? (" " + std::to_string(i) + ":k" + std::to_string(e.kind)) : (" " + std::to_string(i) + ":[" + std::to_string(in.size()) + "]");
        }
        return s;
    }

private:
    bool Read(uint64_t a, void* out, size_t n) {
        if (!h_ || !h_->read_memory || !a) return false;
        return h_->read_memory(h_->userdata, a, out, n) != 0;
    }
    const EdenDsmodHostApi* h_ = nullptr;
    uint64_t base_ = 0;
    LiveOffsets off_;
    int32_t ids_[kVarCount];
    bool ids_ok_ = false, bad_name_ = false;
};

} // namespace ws
