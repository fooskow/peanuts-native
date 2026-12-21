// PEANUTS (fork): descriptor arrays indexed per vertex or per pixel, decorated NonUniform. See vka_nonuniform.h.
// Plain C, no Vulkan or Android: dm/host/tests/t_nonuniform.c runs it on the desktop and spirv-val checks what it writes.
#include "vka_nonuniform.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    OpUndef = 1, OpExtension = 10, OpCapability = 17, OpTypeImage = 25, OpTypeSampler = 26, OpTypeSampledImage = 27, OpTypeArray = 28,
    OpTypeRuntimeArray = 29, OpTypeStruct = 30, OpTypePointer = 32, OpConstantTrue = 41, OpConstantNull = 46, OpSpecConstantOp = 52, OpFunction = 54,
    OpVariable = 59, OpLoad = 61, OpAccessChain = 65, OpInBoundsAccessChain = 66, OpDecorate = 71, OpGroupMemberDecorate = 75, OpCopyObject = 83,
    OpSampledImage = 86, OpImage = 100, OpDecorateId = 332, OpDecorateString = 5632, OpMemberDecorateString = 5633,
};
enum { SCUniformConstant = 0, SCUniform = 2, SCStorageBuffer = 12, DecBufferBlock = 3, DecNonUniform = 5300 };
enum { CapShaderNonUniform = 5301, CapUBO = 5306, CapSampled = 5307, CapSSBO = 5308, CapStorageImage = 5309, CapUniformTexel = 5311, CapStorageTexel = 5312 };
enum { K_UTEXEL = 16, K_STEXEL = 32 };   // (besides VKA_NU_*: texel buffer arrays, their own capabilities)

typedef struct { uint32_t *w; size_t n, cap; int bad; } vec_t;
static void put(vec_t *v, uint32_t x) {
    if (v->bad) return;
    if (v->n == v->cap) { size_t c = v->cap ? 2 * v->cap : 4096; uint32_t *p = realloc(v->w, c * 4); if (!p) { v->bad = 1; return; } v->w = p; v->cap = c; }
    v->w[v->n++] = x;
}
static int is_annot(uint32_t op) { return (op >= OpDecorate && op <= OpGroupMemberDecorate) || op == OpDecorateId || op == OpDecorateString || op == OpMemberDecorateString; }
static int is_decl(uint32_t op) { return (op >= 19 && op <= 39) || (op >= 41 && op <= 52) || op == OpVariable || op == OpUndef; }

uint32_t *vka_spv_nonuniform(const uint32_t *w, size_t nw, size_t *out_nw, int *sites, int *kinds, char *err, size_t errn) {
#define FAIL(...) do { snprintf(err, errn, __VA_ARGS__); goto fail; } while (0)
    vec_t o = {0};
    uint32_t *ptr_sc = NULL, *ptr_ty = NULL, *elem = NULL; uint16_t *top = NULL; uint8_t *kind = NULL, *mark = NULL, *nu = NULL, *isconst = NULL, *bufblock = NULL;
    *sites = 0; *kinds = 0; err[0] = 0;
    if (nw < 5 || w[0] != 0x07230203) { snprintf(err, errn, "not SPIR-V"); return NULL; }
    const uint32_t version = w[1], bound = w[3];
    if (!bound || bound > (1u << 24)) { snprintf(err, errn, "id bound %u", bound); return NULL; }
    ptr_sc = calloc(bound, 4); ptr_ty = calloc(bound, 4); elem = calloc(bound, 4); top = calloc(bound, 2);
    kind = calloc(bound, 1); mark = calloc(bound, 1); nu = calloc(bound, 1); isconst = calloc(bound, 1); bufblock = calloc(bound, 1);
    if (!ptr_sc || !ptr_ty || !elem || !top || !kind || !mark || !nu || !isconst || !bufblock) FAIL("out of memory");
    // ---- the declarations: types, constants, the descriptor arrays' variables (kind: the array's VKA_NU_* / K_*)
    size_t caps_end = 0, exts_end = 0, annot_at = 0, first_fn = nw;
    int has_ext = 0, has_cap[8] = {0};
    static const uint32_t capv[7] = {CapShaderNonUniform, CapUBO, CapSampled, CapSSBO, CapStorageImage, CapUniformTexel, CapStorageTexel};
    for (size_t i = 5; i < nw;) {
        uint32_t op = w[i] & 0xffff, len = w[i] >> 16; const uint32_t *a = w + i + 1;
        if (!len || i + len > nw) FAIL("bad instruction at word %zu", i);
        if (!caps_end && op != OpCapability) caps_end = i;
        if (!exts_end && op != OpCapability && op != OpExtension) exts_end = i;
        if (!annot_at && (is_annot(op) || is_decl(op) || op == OpFunction)) annot_at = i;
        if (op == OpFunction) { first_fn = i; break; }
        if (op == OpCapability && len >= 2) { for (int c = 0; c < 7; c++) if (a[0] == capv[c]) has_cap[c] = 1; }
        else if (op == OpExtension && len >= 8 && !memcmp(a, "SPV_EXT_descriptor_indexing", 28)) has_ext = 1;
        else if (op == OpDecorate && len >= 3 && a[0] < bound) { if (a[1] == DecNonUniform) nu[a[0]] = 1; else if (a[1] == DecBufferBlock) bufblock[a[0]] = 1; }
        if (len >= 2 && op >= 19 && op <= 39 && a[0] < bound) top[a[0]] = (uint16_t)op;
        if ((op == OpTypeArray || op == OpTypeRuntimeArray) && len >= 3 && a[0] < bound) elem[a[0]] = a[1];
        else if (op == OpTypeImage && len >= 8 && a[0] < bound) elem[a[0]] = a[2] == 5 /* Buffer */ ? (a[6] == 2 ? K_STEXEL : K_UTEXEL) : (a[6] == 2 ? VKA_NU_STORAGE_IMAGE : VKA_NU_SAMPLED);
        else if (op == OpTypePointer && len >= 4 && a[0] < bound) { ptr_sc[a[0]] = a[1]; ptr_ty[a[0]] = a[2]; }
        if (((op >= OpConstantTrue && op <= OpSpecConstantOp) || op == OpUndef) && len >= 3 && a[1] < bound) isconst[a[1]] = 1;
        if (op == OpVariable && len >= 4 && a[0] < bound && a[1] < bound) {
            uint32_t sc = a[2], t = ptr_ty[a[0]];
            if (t < bound && (top[t] == OpTypeArray || top[t] == OpTypeRuntimeArray)) {
                uint32_t e = elem[t];
                for (int d = 0; d < 4 && e < bound && (top[e] == OpTypeArray || top[e] == OpTypeRuntimeArray); d++) e = elem[e];   // arrays of arrays
                if (e < bound) {
                    uint8_t k = 0;
                    if (sc == SCUniform && top[e] == OpTypeStruct) k = bufblock[e] ? VKA_NU_SSBO : VKA_NU_UBO;
                    else if (sc == SCStorageBuffer && top[e] == OpTypeStruct) k = VKA_NU_SSBO;
                    else if (sc == SCUniformConstant && top[e] == OpTypeImage) k = (uint8_t)elem[e];
                    else if (sc == SCUniformConstant && (top[e] == OpTypeSampledImage || top[e] == OpTypeSampler)) k = VKA_NU_SAMPLED;
                    kind[a[1]] = k;
                }
            }
        }
        i += len;
    }
    if (first_fn == nw) { snprintf(err, errn, "no function"); goto none; }
    // ---- the functions: chains into a descriptor array at a non-constant index, and what comes of them (to a fixed point: a loop's back edge can
    // use an id defined further down)
    int found = 0, k_all = 0;
    for (int pass = 0, changed = 1; changed && pass < 6; pass++) {
        changed = 0;
        for (size_t i = first_fn; i < nw;) {
            uint32_t op = w[i] & 0xffff, len = w[i] >> 16; const uint32_t *a = w + i + 1;
            if (!len || i + len > nw) FAIL("bad instruction at word %zu", i);
            uint32_t res = 0, from = 0;
            if ((op == OpAccessChain || op == OpInBoundsAccessChain) && len >= 4 && a[1] < bound && a[2] < bound) {
                res = a[1];
                if (kind[a[2]] && len >= 5 && a[3] < bound && !isconst[a[3]]) {
                    if (!mark[res]) { mark[res] = kind[a[2]]; changed = 1; if (!nu[res]) found++; k_all |= kind[a[2]]; if (!mark[a[3]]) mark[a[3]] = kind[a[2]]; }
                } else from = a[2];
            } else if ((op == OpLoad || op == OpCopyObject || op == OpImage) && len >= 4 && a[1] < bound && a[2] < bound) { res = a[1]; from = a[2]; }
            else if (op == OpSampledImage && len >= 5 && a[1] < bound && a[2] < bound && a[3] < bound) { res = a[1]; from = mark[a[2]] ? a[2] : a[3]; }
            if (res && from && mark[from] && !mark[res]) { mark[res] = mark[from]; changed = 1; }
            i += len;
        }
    }
    if (!found) goto none;
    // ---- the copy: the capabilities, the extension below SPIR-V 1.5, a NonUniform decoration on every marked id
    int need[7] = {1, !!(k_all & VKA_NU_UBO), !!(k_all & VKA_NU_SAMPLED), !!(k_all & VKA_NU_SSBO), !!(k_all & VKA_NU_STORAGE_IMAGE), !!(k_all & K_UTEXEL), !!(k_all & K_STEXEL)};
    put(&o, w[0]); put(&o, w[1]); put(&o, w[2]); put(&o, w[3]); put(&o, w[4]);
    for (size_t i = 5; i < nw;) {
        uint32_t len = w[i] >> 16;
        if (i == caps_end) for (int c = 0; c < 7; c++) if (need[c] && !has_cap[c]) { put(&o, 2u << 16 | OpCapability); put(&o, capv[c]); }
        if (i == exts_end && !has_ext && version < 0x10500) { uint32_t x[7]; memcpy(x, "SPV_EXT_descriptor_indexing", 28); put(&o, 8u << 16 | OpExtension); for (int k = 0; k < 7; k++) put(&o, x[k]); }
        if (i == annot_at) for (uint32_t id = 1; id < bound; id++) if (mark[id] && !nu[id]) { put(&o, 3u << 16 | OpDecorate); put(&o, id); put(&o, DecNonUniform); }
        for (size_t k = 0; k < len; k++) put(&o, w[i + k]);
        i += len;
    }
    if (o.bad) FAIL("out of memory");
    *sites = found; *kinds = k_all & (VKA_NU_UBO | VKA_NU_SSBO | VKA_NU_SAMPLED | VKA_NU_STORAGE_IMAGE);
    if (k_all & (K_UTEXEL | K_STEXEL)) *kinds |= VKA_NU_SAMPLED;   // (reported with the images)
    *out_nw = o.n;
    free(ptr_sc); free(ptr_ty); free(elem); free(top); free(kind); free(mark); free(nu); free(isconst); free(bufblock);
    return o.w;
fail:
none:
    free(ptr_sc); free(ptr_ty); free(elem); free(top); free(kind); free(mark); free(nu); free(isconst); free(bufblock); free(o.w);
    return NULL;
#undef FAIL
}
