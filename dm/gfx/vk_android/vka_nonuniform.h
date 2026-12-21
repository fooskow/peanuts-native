// PEANUTS (fork): descriptor arrays indexed per vertex or per pixel, decorated NonUniform (guest Vulkan, Android). vka_nonuniform.c.
//
// A shader that picks an element of an array of descriptors (uniform buffers, storage buffers, images, samplers) with an index that can differ between the
// invocations of one draw must say so (the NonUniform decoration, GLSL's nonuniformEXT); without it the index has to be dynamically uniform. NVIDIA's
// Switch driver reads each invocation's own element anyway. Adreno (Turnip's ir3) takes the index as uniform: the whole wave reads the element of one of
// its lanes. Super Mario Galaxy 2's Wii layer (Hagi) reads the Wii's matrix memory as an array of 4 uniform buffers, picked by each vertex's own matrix
// index: on the Thor every skinned or batched model (Mario, the Toads, the Star Bits) had vertices transformed by another block's rows, long spikes out to
// the edge of the screen; the scenery, one matrix a draw, was clean. Every access chain into a descriptor array at a non-constant index is decorated
// NonUniform here, with what is derived from it (further chains, loads, sampled images), and the module gets the capabilities and extension for it.
#pragma once
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum { VKA_NU_UBO = 1, VKA_NU_SSBO = 2, VKA_NU_SAMPLED = 4, VKA_NU_STORAGE_IMAGE = 8 };

// The rewritten module (malloc'd, *out_nw words); *sites: the chains decorated, *kinds: VKA_NU_* of the arrays they index. NULL with err empty when the
// module indexes no descriptor array at a non-constant index (or all its chains already carry the decoration); NULL with the reason in err when the
// module is not understood
uint32_t *vka_spv_nonuniform(const uint32_t *w, size_t nw, size_t *out_nw, int *sites, int *kinds, char *err, size_t errn);

#ifdef __cplusplus
}
#endif
