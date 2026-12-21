// PEANUTS (fork): vertex attributes a guest places off their components' alignment, fetched as bytes. See vka_vin_bytes.h.
// Plain C, no Vulkan or Android: dm/host/tests/t_vin_bytes.c runs it on the desktop and spirv-val checks what it writes.
#include "vka_vin_bytes.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    OpName = 5, OpLine = 8, OpExtInstImport = 11, OpExtInst = 12, OpMemoryModel = 14, OpEntryPoint = 15, OpTypeBool = 20, OpTypeInt = 21,
    OpTypeFloat = 22, OpTypeVector = 23, OpTypePointer = 32, OpConstant = 43, OpFunction = 54, OpVariable = 59, OpLoad = 61, OpStore = 62,
    OpDecorate = 71, OpMemberDecorate = 72, OpCompositeConstruct = 80, OpCompositeExtract = 81, OpConvertSToF = 111, OpConvertUToF = 112,
    OpBitcast = 124, OpFMul = 133, OpSelect = 169, OpFOrdLessThan = 184, OpShiftRightArithmetic = 195, OpShiftLeftLogical = 196,
    OpBitwiseOr = 197, OpLabel = 248, OpAccessChain = 65, OpInBoundsAccessChain = 66, OpNoLine = 317, OpDecorateId = 332, OpDecorateString = 5632,
};
enum { SCInput = 1, SCPrivate = 6, DecLocation = 30, DecComponent = 31, GLSLFMax = 40, GLSLUnpackHalf2x16 = 62 };

int vka_vin_format(uint32_t f, uint8_t *cb, uint8_t *n, uint8_t *kind) {
    static const uint8_t k16[7] = {VIN_UNORM, VIN_SNORM, VIN_USCALED, VIN_SSCALED, VIN_UINT, VIN_SINT, VIN_SFLOAT};
    static const uint8_t k32[3] = {VIN_UINT, VIN_SINT, VIN_SFLOAT};
    if (f >= 70 && f <= 97) { *cb = 2; *n = (uint8_t)((f - 70) / 7 + 1); *kind = k16[(f - 70) % 7]; return 1; }   // R16 .. R16G16B16A16
    if (f >= 98 && f <= 109) { *cb = 4; *n = (uint8_t)((f - 98) / 3 + 1); *kind = k32[(f - 98) % 3]; return 1; }  // R32 .. R32G32B32A32
    return 0;
}

typedef struct { uint32_t *w; size_t n, cap; int bad; } vec_t;
static void put(vec_t *v, uint32_t x) {
    if (v->bad) return;
    if (v->n == v->cap) { size_t c = v->cap ? 2 * v->cap : 4096; uint32_t *p = realloc(v->w, c * 4); if (!p) { v->bad = 1; return; } v->w = p; v->cap = c; }
    v->w[v->n++] = x;
}
static void ins(vec_t *v, uint32_t op, int n, const uint32_t *a) { put(v, (uint32_t)(n + 1) << 16 | op); for (int i = 0; i < n; i++) put(v, a[i]); }
#define INS(v, op, ...) do { const uint32_t a_[] = {__VA_ARGS__}; ins((v), (op), (int)(sizeof a_ / 4), a_); } while (0)

static int is_decl(uint32_t op) {   // the types / constants / global variables section's instructions
    return (op >= 19 && op <= 39) || (op >= 41 && op <= 52) || op == OpVariable || op == 1 /* OpUndef */ || op == 4472 /* OpTypeRayQuery... */;
}
static int str_words(const uint32_t *w, size_t at, size_t end) {   // words a literal string takes from w[at]
    for (size_t i = at; i < end; i++) { uint32_t x = w[i]; if (!(x & 0xff) || !(x & 0xff00) || !(x & 0xff0000) || !(x & 0xff000000)) return (int)(i - at + 1); }
    return -1;
}

uint32_t *vka_vin_bytes_rewrite(const uint32_t *w, size_t nw, const vka_vin_conv *conv, int nconv, int *used, size_t *out_nw, char *err, size_t errn) {
#define FAIL(...) do { snprintf(err, errn, __VA_ARGS__); goto fail; } while (0)
    vec_t o = {0};
    uint32_t *loc = NULL, *ptr_sc = NULL, *ptr_ty = NULL, *ty_op = NULL, *ty_a = NULL, *ty_b = NULL, *var_conv = NULL;
    if (nw < 5 || w[0] != 0x07230203) { snprintf(err, errn, "not SPIR-V"); return NULL; }
    if (nconv < 1 || nconv > 16) { snprintf(err, errn, "%d conversions", nconv); return NULL; }
    const uint32_t version = w[1], bound = w[3];
    if (!(loc = malloc(bound * 4)) || !(ptr_sc = calloc(bound, 4)) || !(ptr_ty = calloc(bound, 4)) || !(ty_op = calloc(bound, 4)) || !(ty_a = calloc(bound, 4))
        || !(ty_b = calloc(bound, 4)) || !(var_conv = calloc(bound, 4))) FAIL("out of memory");
    memset(loc, 0xff, bound * 4);
    // ---- pass 1: what the module has
    uint32_t glsl = 0, t_bool = 0, t_u32 = 0, t_i32 = 0, t_f32 = 0, t_v2f = 0, t_uv2 = 0, t_uv4 = 0;
    size_t first_fn = nw, first_decl = nw, memory_model = nw;
    uint32_t entry_fn[8]; int nentry = 0;
    for (size_t i = 5; i < nw;) {
        uint32_t op = w[i] & 0xffff, len = w[i] >> 16;
        if (!len || i + len > nw) FAIL("bad instruction at word %zu", i);
        const uint32_t *a = w + i + 1;
        if (op == OpExtInstImport && len >= 3 && !strcmp((const char *)(a + 1), "GLSL.std.450")) glsl = a[0];
        else if (op == OpMemoryModel && memory_model == nw) memory_model = i;
        else if (op == OpEntryPoint && len >= 4 && a[0] == 0 /* Vertex */ && nentry < 8) entry_fn[nentry++] = a[1];
        else if (op == OpDecorate && len >= 4 && a[1] == DecLocation && a[0] < bound) loc[a[0]] = a[2];
        if (is_decl(op) && first_decl == nw && i < first_fn) first_decl = i;
        if (op == OpTypeBool && len >= 2 && a[0] < bound) { ty_op[a[0]] = op; if (!t_bool) t_bool = a[0]; }
        else if (op == OpTypeInt && len >= 4 && a[0] < bound) { ty_op[a[0]] = op; ty_a[a[0]] = a[1]; ty_b[a[0]] = a[2]; if (a[1] == 32) { if (a[2]) { if (!t_i32) t_i32 = a[0]; } else if (!t_u32) t_u32 = a[0]; } }
        else if (op == OpTypeFloat && len >= 3 && a[0] < bound) { ty_op[a[0]] = op; ty_a[a[0]] = a[1]; if (a[1] == 32 && !t_f32) t_f32 = a[0]; }
        else if (op == OpTypeVector && len >= 4 && a[0] < bound) {
            ty_op[a[0]] = op; ty_a[a[0]] = a[1]; ty_b[a[0]] = a[2];
            if (a[1] == t_u32 && t_u32 && a[2] == 2 && !t_uv2) t_uv2 = a[0];
            if (a[1] == t_u32 && t_u32 && a[2] == 4 && !t_uv4) t_uv4 = a[0];
            if (a[1] == t_f32 && t_f32 && a[2] == 2 && !t_v2f) t_v2f = a[0];
        }
        else if (op == OpTypePointer && len >= 4 && a[0] < bound) { ptr_sc[a[0]] = a[1]; ptr_ty[a[0]] = a[2]; }
        else if (op == OpFunction && first_fn == nw) first_fn = i;
        i += len;
    }
    if (!nentry) FAIL("no vertex entry point");
    if (memory_model == nw || first_decl == nw || first_fn == nw) FAIL("module layout not understood");
    // the conversions' variables: an Input variable at the conversion's location, of a 32-bit scalar or vector type
    struct { uint32_t var, ty, comp_ty, n, ct, priv_ptr, chunk_var[4], chunk_ty[4]; } cv[16];
    int nuse = 0;
    memset(cv, 0, sizeof cv);
    for (int c = 0; c < nconv; c++) used[c] = 0;
    for (size_t i = 5; i < first_fn;) {
        uint32_t op = w[i] & 0xffff, len = w[i] >> 16; const uint32_t *a = w + i + 1;
        if (op == OpVariable && len >= 4 && a[2] == SCInput && a[1] < bound && a[0] < bound && ptr_sc[a[0]] == SCInput) {
            uint32_t l = loc[a[1]];
            for (int c = 0; c < nconv; c++) if (conv[c].location == l && !used[c]) {
                uint32_t t = ptr_ty[a[0]], ct = t, n = 1;
                if (t < bound && ty_op[t] == OpTypeVector) { ct = ty_a[t]; n = ty_b[t]; }
                if (ct >= bound || n < 1 || n > 4 || !((ty_op[ct] == OpTypeFloat && ty_a[ct] == 32) || (ty_op[ct] == OpTypeInt && ty_a[ct] == 32)))
                    FAIL("input at location %u is not a 32-bit scalar or vector", l);
                int k = nuse++;
                cv[k].var = a[1]; cv[k].ty = t; cv[k].comp_ty = ct; cv[k].n = n;
                cv[k].ct = ty_op[ct] == OpTypeFloat ? 0 : ty_b[ct] ? 1 : 2;   // 0 float, 1 int, 2 uint
                var_conv[a[1]] = (uint32_t)c + 1;
                used[c] = 1;
            }
        }
        i += len;
    }
    if (!nuse) { snprintf(err, errn, "no conversion's location is read"); goto none; }
    // ---- new ids
    uint32_t nb = bound;
    // access chains into a converted variable (a component of it) point to Private now: their result types too. chain_of[id]: 1 for a chain's result
    // into a converted variable; ac_ty[k] the original result pointer types and ac_new[k] their Private twins
    uint32_t ac_ty[32], ac_new[32], ac_elem[32]; int nac = 0;
    for (size_t i = first_fn; i < nw;) {
        uint32_t op = w[i] & 0xffff, len = w[i] >> 16; const uint32_t *a = w + i + 1;
        if ((op == OpAccessChain || op == OpInBoundsAccessChain) && len >= 4 && a[2] < bound && var_conv[a[2]] && a[1] < bound && a[0] < bound) {
            var_conv[a[1]] = var_conv[a[2]] | 0x80000000u;   // a chain's result: its uses follow the variable's
            int k = 0; while (k < nac && ac_ty[k] != a[0]) k++;
            if (k == nac) { if (nac == 32) FAIL("too many access chain types"); ac_ty[nac] = a[0]; ac_elem[nac] = ptr_ty[a[0]]; ac_new[nac] = nb++; nac++; }
        }
        i += len;
    }
    uint32_t mk_bool = 0, mk_u32 = 0, mk_i32 = 0, mk_f32 = 0, mk_v2f = 0, mk_uv2 = 0, mk_uv4 = 0, mk_glsl = 0;
    if (!t_bool) t_bool = mk_bool = nb++;
    if (!t_u32) t_u32 = mk_u32 = nb++;
    if (!t_i32) t_i32 = mk_i32 = nb++;
    if (!t_f32) t_f32 = mk_f32 = nb++;
    int need_half = 0, need_uv2 = 0, need_uv4 = 0, need_u1 = 0;
    for (int k = 0; k < nuse; k++) {
        const vka_vin_conv *c = &conv[var_conv[cv[k].var] - 1];
        if (c->kind == VIN_SFLOAT && c->comp_bytes == 2) need_half = 1;
        int bytes = c->comp_bytes * c->comps;
        for (int j = 0; j < c->chunks; j++) { int b = bytes - 4 * j; if (b >= 4 || b == 3) need_uv4 = 1; else if (b == 2) need_uv2 = 1; else need_u1 = 1; }
    }
    (void)need_u1;
    if (need_half) { if (!t_v2f) t_v2f = mk_v2f = nb++; if (!glsl) glsl = mk_glsl = nb++; }
    if (need_uv2 && !t_uv2) t_uv2 = mk_uv2 = nb++;
    if (need_uv4 && !t_uv4) t_uv4 = mk_uv4 = nb++;
    uint32_t p_in_u1 = nb++, p_in_uv2 = nb++, p_in_uv4 = nb++;   // emitted whether used or not (an unused pointer type is fine)
    uint32_t c_u8 = nb++, c_u16 = nb++, c_u24 = nb++, c_u0 = nb++, c_u1 = nb++, c_i0 = nb++, c_i1 = nb++;
    uint32_t c_f0 = nb++, c_f1 = nb++, c_fm1 = nb++, c_un16 = nb++, c_sn16 = nb++;
    // a private pointer type per converted variable, emitted just before it (pointer types need not be unique, and one of the module's own might
    // be declared after the variable)
    for (int k = 0; k < nuse; k++) cv[k].priv_ptr = nb++;
    for (int k = 0; k < nuse; k++) {
        const vka_vin_conv *c = &conv[var_conv[cv[k].var] - 1];
        int bytes = c->comp_bytes * c->comps;
        for (int j = 0; j < c->chunks; j++) {
            int b = bytes - 4 * j;
            cv[k].chunk_var[j] = nb++;
            cv[k].chunk_ty[j] = b >= 3 ? t_uv4 : b == 2 ? t_uv2 : t_u32;
        }
    }
    // ---- pass 2: copy
    put(&o, w[0]); put(&o, w[1]); put(&o, w[2]); put(&o, 0); put(&o, w[4]);
    int in_entry = 0, entry_state = 0;   // 1: in an entry function before its first label; 2: after the label, among its variables
    for (size_t i = 5; i < nw;) {
        uint32_t op = w[i] & 0xffff, len = w[i] >> 16; const uint32_t *a = w + i + 1;
        if (i == memory_model && mk_glsl) { put(&o, (uint32_t)(2 + 4) << 16 | OpExtInstImport); put(&o, mk_glsl); const char s[16] = "GLSL.std.450"; uint32_t sw[4]; memcpy(sw, s, 16); for (int k = 0; k < 4; k++) put(&o, sw[k]); }
        if (i == first_decl) for (int k = 0; k < nuse; k++) {
            const vka_vin_conv *c = &conv[var_conv[cv[k].var] - 1];
            for (int j = 0; j < c->chunks; j++) INS(&o, OpDecorate, cv[k].chunk_var[j], DecLocation, c->chunk_loc[j]);
        }
        if (i == first_fn) {   // the new types, constants and inputs
            if (mk_bool) INS(&o, OpTypeBool, mk_bool);
            if (mk_u32) INS(&o, OpTypeInt, mk_u32, 32, 0);
            if (mk_i32) INS(&o, OpTypeInt, mk_i32, 32, 1);
            if (mk_f32) INS(&o, OpTypeFloat, mk_f32, 32);
            if (mk_v2f) INS(&o, OpTypeVector, mk_v2f, t_f32, 2);
            if (mk_uv2) INS(&o, OpTypeVector, mk_uv2, t_u32, 2);
            if (mk_uv4) INS(&o, OpTypeVector, mk_uv4, t_u32, 4);
            for (int k = 0; k < nac; k++) INS(&o, OpTypePointer, ac_new[k], SCPrivate, ac_elem[k]);
            INS(&o, OpTypePointer, p_in_u1, SCInput, t_u32);
            if (t_uv2) INS(&o, OpTypePointer, p_in_uv2, SCInput, t_uv2);
            if (t_uv4) INS(&o, OpTypePointer, p_in_uv4, SCInput, t_uv4);
            INS(&o, OpConstant, t_u32, c_u8, 8); INS(&o, OpConstant, t_u32, c_u16, 16); INS(&o, OpConstant, t_u32, c_u24, 24);
            INS(&o, OpConstant, t_u32, c_u0, 0); INS(&o, OpConstant, t_u32, c_u1, 1); INS(&o, OpConstant, t_i32, c_i0, 0); INS(&o, OpConstant, t_i32, c_i1, 1);
            const float fv[5] = {0.f, 1.f, -1.f, 1.f / 65535.f, 1.f / 32767.f}; uint32_t fu[5]; memcpy(fu, fv, sizeof fu);
            INS(&o, OpConstant, t_f32, c_f0, fu[0]); INS(&o, OpConstant, t_f32, c_f1, fu[1]); INS(&o, OpConstant, t_f32, c_fm1, fu[2]);
            INS(&o, OpConstant, t_f32, c_un16, fu[3]); INS(&o, OpConstant, t_f32, c_sn16, fu[4]);
            for (int k = 0; k < nuse; k++) {
                const vka_vin_conv *c = &conv[var_conv[cv[k].var] - 1];
                for (int j = 0; j < c->chunks; j++) {
                    uint32_t pt = cv[k].chunk_ty[j] == t_uv4 ? p_in_uv4 : cv[k].chunk_ty[j] == t_uv2 ? p_in_uv2 : p_in_u1;
                    INS(&o, OpVariable, pt, cv[k].chunk_var[j], SCInput);
                }
            }
        }
        // a converted variable's decorations go (Location, Component); its debug name stays
        if ((op == OpDecorate || op == OpDecorateId || op == OpDecorateString) && len >= 2 && a[0] < bound && var_conv[a[0]]) { i += len; continue; }
        if (op == OpEntryPoint && len >= 4 && a[0] == 0) {
            int sl = str_words(w, i + 3, i + len); if (sl < 0) FAIL("entry point name not understood");
            size_t at = o.n; put(&o, 0);
            for (uint32_t k = 1; k < 3 + (uint32_t)sl; k++) put(&o, w[i + k]);
            for (uint32_t k = 3 + (uint32_t)sl; k < len; k++) { uint32_t id = w[i + k]; if (id < bound && var_conv[id] && version < 0x10400) continue; put(&o, id); }
            for (int k = 0; k < nuse; k++) { const vka_vin_conv *c = &conv[var_conv[cv[k].var] - 1]; for (int j = 0; j < c->chunks; j++) put(&o, cv[k].chunk_var[j]); }
            if (!o.bad) o.w[at] = (uint32_t)(o.n - at) << 16 | OpEntryPoint;
            i += len; continue;
        }
        if (op == OpVariable && len >= 4 && i < first_fn && a[1] < bound && var_conv[a[1]]) {
            for (int k = 0; k < nuse; k++) if (cv[k].var == a[1]) {
                INS(&o, OpTypePointer, cv[k].priv_ptr, SCPrivate, cv[k].ty);
                INS(&o, OpVariable, cv[k].priv_ptr, a[1], SCPrivate);
            }
            i += len; continue;
        }
        // the entry function: the conversions go after its first block's variables
        if (op == OpFunction && len >= 5) { in_entry = 0; for (int e = 0; e < nentry; e++) if (a[1] == entry_fn[e]) in_entry = 1; entry_state = in_entry ? 1 : 0; }
        if (entry_state == 2 && op != OpVariable && op != OpLine && op != OpNoLine) {
            entry_state = 0;
            for (int k = 0; k < nuse; k++) {
                const vka_vin_conv *c = &conv[var_conv[cv[k].var] - 1];
                uint32_t chunk[4], byte_id[16] = {0};
                for (int j = 0; j < c->chunks; j++) { chunk[j] = nb++; INS(&o, OpLoad, cv[k].chunk_ty[j], chunk[j], cv[k].chunk_var[j]); }
                uint32_t val[4] = {0, 0, 0, 0};
                for (uint32_t ci = 0; ci < cv[k].n; ci++) {
                    if (ci >= c->comps) {   // a component the format lacks: 0, or 1 for the fourth
                        val[ci] = cv[k].ct == 0 ? (ci == 3 ? c_f1 : c_f0) : cv[k].ct == 1 ? (ci == 3 ? c_i1 : c_i0) : (ci == 3 ? c_u1 : c_u0);
                        continue;
                    }
                    uint32_t u = 0;
                    for (int b = 0; b < c->comp_bytes; b++) {
                        int j = (int)ci * c->comp_bytes + b, ch = j / 4;
                        if (!byte_id[j]) {
                            if (cv[k].chunk_ty[ch] == t_u32) byte_id[j] = chunk[ch];
                            else { byte_id[j] = nb++; INS(&o, OpCompositeExtract, t_u32, byte_id[j], chunk[ch], (uint32_t)(j % 4)); }
                        }
                        if (!b) { u = byte_id[j]; continue; }
                        uint32_t sh = nb++, orr = nb++;
                        INS(&o, OpShiftLeftLogical, t_u32, sh, byte_id[j], b == 1 ? c_u8 : b == 2 ? c_u16 : c_u24);
                        INS(&o, OpBitwiseOr, t_u32, orr, u, sh);
                        u = orr;
                    }
                    uint32_t s = 0;   // the signed value, for SNORM / SSCALED / SINT
                    if (c->kind == VIN_SNORM || c->kind == VIN_SSCALED || c->kind == VIN_SINT) {
                        if (c->comp_bytes == 2) { uint32_t t = nb++, bi = nb++; s = nb++; INS(&o, OpShiftLeftLogical, t_u32, t, u, c_u16); INS(&o, OpBitcast, t_i32, bi, t); INS(&o, OpShiftRightArithmetic, t_i32, s, bi, c_u16); }
                        else { s = nb++; INS(&o, OpBitcast, t_i32, s, u); }
                    }
                    uint32_t r = nb++;
                    switch (c->kind) {
                    case VIN_UNORM: { uint32_t f = nb++; INS(&o, OpConvertUToF, t_f32, f, u); INS(&o, OpFMul, t_f32, r, f, c->comp_bytes == 2 ? c_un16 : c_f1); break; }
                    case VIN_SNORM: { uint32_t f = nb++, m = nb++, lt = nb++; INS(&o, OpConvertSToF, t_f32, f, s); INS(&o, OpFMul, t_f32, m, f, c->comp_bytes == 2 ? c_sn16 : c_f1);
                                      INS(&o, OpFOrdLessThan, t_bool, lt, m, c_fm1); INS(&o, OpSelect, t_f32, r, lt, c_fm1, m); break; }
                    case VIN_USCALED: INS(&o, OpConvertUToF, t_f32, r, u); break;
                    case VIN_SSCALED: INS(&o, OpConvertSToF, t_f32, r, s); break;
                    case VIN_UINT: r = u; break;
                    case VIN_SINT: r = s; break;
                    default:   // SFLOAT
                        if (c->comp_bytes == 4) INS(&o, OpBitcast, t_f32, r, u);
                        else { uint32_t v2 = nb++; INS(&o, OpExtInst, t_v2f, v2, glsl, GLSLUnpackHalf2x16, u); INS(&o, OpCompositeExtract, t_f32, r, v2, 0); }
                        break;
                    }
                    // the input's own component type: a float from a float format, an integer reinterpreted as the input's signedness
                    int rt = (c->kind == VIN_UINT) ? 2 : (c->kind == VIN_SINT) ? 1 : 0;
                    if (rt != (int)cv[k].ct) { uint32_t x = nb++; INS(&o, OpBitcast, cv[k].comp_ty, x, r); r = x; }
                    else if (cv[k].comp_ty != (rt == 0 ? t_f32 : rt == 1 ? t_i32 : t_u32)) { uint32_t x = nb++; INS(&o, OpBitcast, cv[k].comp_ty, x, r); r = x; }
                    val[ci] = r;
                }
                uint32_t res = val[0];
                if (cv[k].n > 1) {
                    res = nb++;
                    uint32_t arr[6] = {cv[k].ty, res, val[0], val[1], val[2], val[3]};
                    ins(&o, OpCompositeConstruct, 2 + (int)cv[k].n, arr);
                }
                INS(&o, OpStore, cv[k].var, res);
            }
        }
        if ((op == OpAccessChain || op == OpInBoundsAccessChain) && len >= 4 && i >= first_fn && a[1] < bound && (var_conv[a[1]] & 0x80000000u)) {
            uint32_t rt = a[0]; for (int k = 0; k < nac; k++) if (ac_ty[k] == a[0]) rt = ac_new[k];
            put(&o, w[i]); put(&o, rt); for (size_t k = 2; k < len; k++) put(&o, w[i + k]);
            i += len; continue;
        }
        if (entry_state == 1 && op == OpLabel) { for (size_t k = 0; k < len; k++) put(&o, w[i + k]); entry_state = 2; i += len; continue; }
        for (size_t k = 0; k < len; k++) put(&o, w[i + k]);
        i += len;
    }
    if (o.bad) FAIL("out of memory");
    o.w[3] = nb;
    free(loc); free(ptr_sc); free(ptr_ty); free(ty_op); free(ty_a); free(ty_b); free(var_conv);
    *out_nw = o.n;
    return o.w;
fail:
none:
    free(loc); free(ptr_sc); free(ptr_ty); free(ty_op); free(ty_a); free(ty_b); free(var_conv); free(o.w);
    return NULL;
#undef FAIL
}
