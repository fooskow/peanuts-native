// PEANUTS (fork): vka_vin_bytes.c (vertex attributes off their alignment fetched as bytes, guest Vulkan) on the desktop.
//   t_vin_bytes                                   a built-in vertex module with a vec3 input, its rewrite checked for shape
//   t_vin_bytes <in.spv> <out.spv> <loc>:<vkformat>[:<chunk loc>,...] ...   rewrites a module (CI: glslang's output, then spirv-val on <out.spv>)
#include "../../gfx/vk_android/vka_vin_bytes.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails;
#define CHECK(c, ...) do { if (c) printf("ok   "); else { printf("FAIL "); fails++; } printf(__VA_ARGS__); printf("\n"); } while (0)

static int conv_of(const char *arg, vka_vin_conv *c, uint32_t next_loc) {
    unsigned loc, fmt; memset(c, 0, sizeof *c);
    if (sscanf(arg, "%u:%u", &loc, &fmt) != 2 || !vka_vin_format(fmt, &c->comp_bytes, &c->comps, &c->kind)) return 0;
    c->location = loc; c->chunks = (uint8_t)((c->comp_bytes * c->comps + 3) / 4);
    for (int j = 0; j < c->chunks; j++) c->chunk_loc[j] = next_loc + (uint32_t)j;
    return 1;
}

int main(int argc, char **argv) {
    char err[256] = "";
    if (argc >= 4) {
        FILE *f = fopen(argv[1], "rb"); if (!f) { perror(argv[1]); return 2; }
        fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
        uint32_t *w = malloc((size_t)n); if (fread(w, 1, (size_t)n, f) != (size_t)n) return 2; fclose(f);
        vka_vin_conv cv[16]; int nc = 0, used[16]; uint32_t next = 16;
        for (int i = 3; i < argc && nc < 16; i++) { if (!conv_of(argv[i], &cv[nc], next)) { printf("bad conversion %s\n", argv[i]); return 2; } next += cv[nc].chunks; nc++; }
        size_t on = 0; uint32_t *o = vka_vin_bytes_rewrite(w, (size_t)n / 4, cv, nc, used, &on, err, sizeof err);
        if (!o) { printf("FAIL %s: %s\n", argv[1], err); return 1; }
        f = fopen(argv[2], "wb"); fwrite(o, 4, on, f); fclose(f);
        printf("ok   %s: %zu -> %zu words, %d of %d conversions read\n", argv[1], (size_t)n / 4, on, used[0] + (nc > 1 ? used[1] : 0), nc);
        return 0;
    }
    // A vertex module: in vec3 pos (location 1); gl_Position = vec4(pos, 1)
    enum { S = 0 };
    const uint32_t m[] = {
        0x07230203, 0x00010300, 0, 20, 0,
        2u << 16 | 17, 1,                                     // OpCapability Shader
        3u << 16 | 14, 0, 1,                                  // OpMemoryModel Logical GLSL450
        7u << 16 | 15, 0, 1, 0x6e69616d, 0, 2, 3,             // OpEntryPoint Vertex %1 "main" %2 %3
        4u << 16 | 71, 2, 30, 1,                              // OpDecorate %2 Location 1
        4u << 16 | 71, 3, 11, 0,                              // OpDecorate %3 BuiltIn Position
        2u << 16 | 19, 4,                                     // %4 void
        3u << 16 | 33, 5, 4,                                  // %5 fn
        3u << 16 | 22, 6, 32,                                 // %6 float
        4u << 16 | 23, 7, 6, 3,                               // %7 vec3
        4u << 16 | 23, 8, 6, 4,                               // %8 vec4
        4u << 16 | 32, 9, 1, 7,                               // %9 ptr Input vec3
        4u << 16 | 32, 10, 3, 8,                              // %10 ptr Output vec4
        4u << 16 | 59, 9, 2, 1,                               // %2 Input
        4u << 16 | 59, 10, 3, 3,                              // %3 Output
        4u << 16 | 43, 6, 11, 0x3f800000,                     // %11 1.0
        5u << 16 | 54, 4, 1, 0, 5,                            // %1 function
        2u << 16 | 248, 12,                                   // label
        4u << 16 | 61, 7, 13, 2,                              // %13 = load %2
        5u << 16 | 81, 6, 14, 13, 0, 5u << 16 | 81, 6, 15, 13, 1, 5u << 16 | 81, 6, 16, 13, 2,
        7u << 16 | 80, 8, 17, 14, 15, 16, 11,                 // vec4
        3u << 16 | 62, 3, 17,                                 // store
        1u << 16 | 253, 1u << 16 | 56,                        // return, function end
    };
    (void)S;
    vka_vin_conv c; int used[1];
    CHECK(conv_of("1:87", &c, 5) && c.comp_bytes == 2 && c.comps == 3 && c.kind == VIN_SSCALED && c.chunks == 2, "R16G16B16_SSCALED: 2 bytes x 3, 2 chunks");
    size_t on = 0; uint32_t *o = vka_vin_bytes_rewrite(m, sizeof m / 4, &c, 1, used, &on, err, sizeof err);
    CHECK(o && used[0], "rewritten (%s)", o ? "" : err);
    if (o) {
        int priv = 0, inputs = 0, locs = 0, stores = 0, ep_len = 0;
        for (size_t i = 5; i < on;) {
            uint32_t op = o[i] & 0xffff, len = o[i] >> 16;
            if (!len || i + len > on) { CHECK(0, "bad instruction at %zu", i); break; }
            if (op == 59 && o[i + 3] == 6 && o[i + 2] == 2) priv++;
            if (op == 59 && o[i + 3] == 1) inputs++;
            if (op == 71 && o[i + 2] == 30) locs++;
            if (op == 62 && o[i + 1] == 2) stores++;
            if (op == 15) ep_len = (int)len;
            i += len;
        }
        CHECK(priv == 1, "the input became Private");
        CHECK(inputs == 2 && locs == 2, "two byte inputs with locations (%d, %d)", inputs, locs);
        CHECK(stores == 1, "the entry point fills it");
        CHECK(ep_len == 7 - 1 + 2, "the interface: the output and the two byte inputs (length %d)", ep_len);
        CHECK(o[3] > 20, "the bound grew (%u)", o[3]);
        free(o);
    }
    vka_vin_conv u; uint8_t cb, n, k;
    CHECK(vka_vin_format(106, &cb, &n, &k) && cb == 4 && n == 3 && k == VIN_SFLOAT, "R32G32B32_SFLOAT");
    CHECK(!vka_vin_format(41, &cb, &n, &k), "R8G8B8A8 needs no help");
    CHECK(conv_of("0:87", &u, 5), "a conversion of a location the module does not read");
    CHECK(!vka_vin_bytes_rewrite(m, sizeof m / 4, &u, 1, used, &on, err, sizeof err) && !used[0], "is left out (%s)", err);
    printf(fails ? "== %d failed ==\n" : "== all passed ==\n", fails);
    return fails != 0;
}
