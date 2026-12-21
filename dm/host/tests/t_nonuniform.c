// PEANUTS (fork): vka_nonuniform.c (descriptor arrays read at a per-invocation index decorated NonUniform, guest Vulkan) on the desktop.
//   t_nonuniform                       a built-in vertex module reading an array of 4 uniform buffers at an input's index, its rewrite checked
//   t_nonuniform <in.spv> <out.spv> <n>   rewrites a module and wants at least n chains decorated (CI: glslang's output, then spirv-val on <out.spv>)
#include "../../gfx/vk_android/vka_nonuniform.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails;
#define CHECK(c, ...) do { if (c) printf("ok   "); else { printf("FAIL "); fails++; } printf(__VA_ARGS__); printf("\n"); } while (0)

static int count(const uint32_t *w, size_t n, uint32_t op, int arg, uint32_t val) {   // instructions op whose word arg is val (arg 0: any)
    int k = 0;
    for (size_t i = 5; i < n;) { uint32_t o = w[i] & 0xffff, len = w[i] >> 16; if (!len) break; if (o == op && (!arg || (arg < (int)len && w[i + arg] == val))) k++; i += len; }
    return k;
}

int main(int argc, char **argv) {
    char err[256] = "";
    int sites = 0, kinds = 0; size_t on = 0;
    if (argc >= 4) {
        FILE *f = fopen(argv[1], "rb"); if (!f) { perror(argv[1]); return 2; }
        fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
        uint32_t *w = malloc((size_t)n); if (fread(w, 1, (size_t)n, f) != (size_t)n) return 2; fclose(f);
        uint32_t *o = vka_spv_nonuniform(w, (size_t)n / 4, &on, &sites, &kinds, err, sizeof err);
        int want = atoi(argv[3]);
        if (!o) { if (want == 0 && !err[0]) { printf("ok   %s: nothing to decorate\n", argv[1]); return 0; } printf("FAIL %s: %s\n", argv[1], err[0] ? err : "nothing decorated"); return 1; }
        f = fopen(argv[2], "wb"); fwrite(o, 4, on, f); fclose(f);
        printf("%s %s: %zu -> %zu words, %d chain(s) decorated (want at least %d), kinds %#x, %d NonUniform decorations\n", sites >= want ? "ok  " : "FAIL", argv[1], (size_t)n / 4, on, sites, want, kinds,
               count(o, on, 71, 2, 5300));
        return sites >= want ? 0 : 1;
    }
    // layout(set=0, binding=0) uniform B { vec4 r[64]; } blk[4]; layout(location=0) in uint idx;
    // void main() { gl_Position = blk[idx >> 6].r[idx & 63u]; } -- written as one chain blk[i].r[j] with i, j from the input
    enum { tVoid = 1, tFn, tF, tV4, tU, tArr64, tS, c4, tArr4, pArr4U, vBlk, pInU, vIdx, pOutV4, vPos, fMain, lab, ld, c6, c63, i0, i1, ch, val, c64, cS0, pUV4, bnd };
    const uint32_t m[] = {
        0x07230203, 0x00010000, 0, bnd, 0,
        2u << 16 | 17, 1,                                           // OpCapability Shader
        3u << 16 | 14, 0, 1,                                        // OpMemoryModel Logical GLSL450
        7u << 16 | 15, 0, fMain, 0x6e69616d, 0, vIdx, vPos,         // OpEntryPoint Vertex %main "main" %idx %pos
        4u << 16 | 71, tArr64, 6, 16,                               // OpDecorate %arr64 ArrayStride 16
        5u << 16 | 72, tS, 0, 35, 0,                                // OpMemberDecorate %S 0 Offset 0
        3u << 16 | 71, tS, 2,                                       // OpDecorate %S Block
        4u << 16 | 71, vBlk, 34, 0, 4u << 16 | 71, vBlk, 33, 0,     // DescriptorSet 0, Binding 0
        4u << 16 | 71, vIdx, 30, 0, 4u << 16 | 71, vPos, 11, 0,     // %idx Location 0, %pos BuiltIn Position
        2u << 16 | 19, tVoid, 3u << 16 | 33, tFn, tVoid,
        3u << 16 | 22, tF, 32, 4u << 16 | 23, tV4, tF, 4, 4u << 16 | 21, tU, 32, 0,
        4u << 16 | 43, tU, c64, 64, 4u << 16 | 28, tArr64, tV4, c64,
        3u << 16 | 30, tS, tArr64,
        4u << 16 | 43, tU, c4, 4, 4u << 16 | 28, tArr4, tS, c4,
        4u << 16 | 32, pArr4U, 2, tArr4, 4u << 16 | 59, pArr4U, vBlk, 2,
        4u << 16 | 32, pInU, 1, tU, 4u << 16 | 59, pInU, vIdx, 1,
        4u << 16 | 32, pOutV4, 3, tV4, 4u << 16 | 59, pOutV4, vPos, 3,
        4u << 16 | 43, tU, c6, 6, 4u << 16 | 43, tU, c63, 63, 4u << 16 | 43, tU, cS0, 0,
        4u << 16 | 32, pUV4, 2, tV4,
        5u << 16 | 54, tVoid, fMain, 0, tFn, 2u << 16 | 248, lab,
        4u << 16 | 61, tU, ld, vIdx,                                // %ld = OpLoad %idx
        5u << 16 | 194, tU, i0, ld, c6,                             // %i0 = OpShiftRightLogical %ld 6
        5u << 16 | 199, tU, i1, ld, c63,                            // %i1 = OpBitwiseAnd %ld 63
        7u << 16 | 65, pUV4, ch, vBlk, i0, cS0, i1,                 // %ch = OpAccessChain %blk %i0 0 %i1
        4u << 16 | 61, tV4, val, ch,                                // %val = OpLoad %ch
        3u << 16 | 62, vPos, val,                                   // OpStore %pos %val
        1u << 16 | 253, 1u << 16 | 56,                              // OpReturn, OpFunctionEnd
    };
    uint32_t *o = vka_spv_nonuniform(m, sizeof m / 4, &on, &sites, &kinds, err, sizeof err);
    CHECK(o != NULL, "built-in module rewritten (%s)", err);
    if (o) {
        CHECK(sites == 1 && kinds == VKA_NU_UBO, "one chain into an array of uniform buffers (sites %d, kinds %#x)", sites, kinds);
        CHECK(count(o, on, 17, 1, 5301) == 1 && count(o, on, 17, 1, 5306) == 1, "capabilities ShaderNonUniform and UniformBufferArrayNonUniformIndexing");
        CHECK(count(o, on, 10, 0, 0) == 1, "SPV_EXT_descriptor_indexing (SPIR-V 1.0)");
        CHECK(count(o, on, 71, 1, ch) == 1 && count(o, on, 71, 1, val) == 1 && count(o, on, 71, 1, i0) == 1 && count(o, on, 71, 2, 5300) == 3,
              "NonUniform on the chain, its load and the array index (%d decorations)", count(o, on, 71, 2, 5300));
        CHECK(o[3] == m[3], "id bound unchanged");
        // decorated once only: a second pass finds nothing left
        int s2 = 0, k2 = 0; size_t n2 = 0; char e2[64] = "";
        uint32_t *o2 = vka_spv_nonuniform(o, on, &n2, &s2, &k2, e2, sizeof e2);
        CHECK(!o2 && !e2[0], "a decorated module is left as it is");
        free(o2); free(o);
    }
    // a constant index: nothing to do
    uint32_t mc[sizeof m / 4]; memcpy(mc, m, sizeof m);
    for (size_t i = 0; i < sizeof m / 4; i++) if (mc[i] == (7u << 16 | 65) && mc[i + 4] == i0) { mc[i + 4] = c6; break; }
    o = vka_spv_nonuniform(mc, sizeof mc / 4, &on, &sites, &kinds, err, sizeof err);
    CHECK(!o && !err[0], "a constant array index is left alone");
    free(o);
    printf(fails ? "%d FAILED\n" : "all passed\n", fails);
    return fails != 0;
}
