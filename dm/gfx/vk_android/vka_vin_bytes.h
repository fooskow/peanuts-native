// PEANUTS (fork): vertex attributes a guest places off their components' alignment, fetched as bytes (guest Vulkan, Android). vka_vin_bytes.c.
//
// Vulkan wants a vertex attribute's offset and its binding's stride to be multiples of the attribute's component size (ANGLE's componentAlignmentMask;
// NVIDIA's Switch driver reads them anyway). Super Mario Galaxy 2's Wii layer (Hagi) builds GX vertices as the Wii laid them out, a 1-byte matrix index
// in front, so on Adreno its characters' positions read garbage: long spikes from every character to the edge of the screen. Such an attribute is fetched
// instead as byte attributes (R8G8B8A8_UINT / R8G8_UINT / R8_UINT, which any alignment allows) at free locations, and the vertex module puts the value
// back together from the bytes, little-endian, and converts it as the original format would (UNORM, SNORM, USCALED, SSCALED, UINT, SINT, SFLOAT).
#pragma once
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum { VIN_UNORM, VIN_SNORM, VIN_USCALED, VIN_SSCALED, VIN_UINT, VIN_SINT, VIN_SFLOAT };

typedef struct {
    uint32_t location;      // the shader input the attribute fed
    uint8_t comp_bytes;     // 2 or 4
    uint8_t comps;          // 1..4
    uint8_t kind;           // VIN_*
    uint8_t chunks;         // byte attributes: ceil(comp_bytes * comps / 4)
    uint32_t chunk_loc[4];  // their locations; chunk k holds bytes 4k .. 4k+3 (the last one fewer: uvec2 for 2 bytes, uint for 1, uvec4 otherwise)
} vka_vin_conv;

// A Vulkan format's components as vka_vin_conv wants them; 0 for a format this does not handle (8-bit components need no help, packed formats are left)
int vka_vin_format(uint32_t vk_format, uint8_t *comp_bytes, uint8_t *comps, uint8_t *kind);

// Rewrites a vertex module: each conversion's Input variable becomes a Private one that the entry point fills from the byte inputs before anything else.
// A conversion whose location the module does not read is left out (its *used is 0). NULL with err on a module this cannot change.
uint32_t *vka_vin_bytes_rewrite(const uint32_t *w, size_t nw, const vka_vin_conv *conv, int nconv, int *used, size_t *out_nw, char *err, size_t errn);

#ifdef __cplusplus
}
#endif
