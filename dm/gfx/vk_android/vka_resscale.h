// PEANUTS: new file. Resolution scale (DM_RES_SCALE, vka_resscale.inc "Resolution scale"): the arithmetic, free of Vulkan so the unit test
// (dm/host/tests/t_android_resscale.c) can check it. The factor is kept in quarters (2 = 0.5x, 3 = 0.75x, 4 = 1x: off, 5 = 1.25x, 6 = 1.5x, 8 = 2x), so every size and
// rectangle is integer arithmetic and the same on every device. A scaled image is the texture's size times the factor, rounded down, at least 1 a side; a rectangle the
// game names in the texture's pixels (a scissor, a clear, a copy region, the present's crop) becomes the image's pixels by rounding both of its edges down, so two
// rectangles that touch still touch and neither a gap nor a doubled row appears between them, and a rectangle that covers the texture covers the image exactly
#ifndef VKA_RESSCALE_H
#define VKA_RESSCALE_H
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

enum { VKRS_ONE = 4 };   // the factor's unit: quarters
// DM_RES_SCALE's value as quarters: one of the factors offered, else 1x (an unknown value changes nothing rather than guessing)
static inline uint32_t vkrs_parse(const char *s) {
    if (!s || !*s) return VKRS_ONE;
    char *e = NULL; double v = strtod(s, &e);
    if (e == s || !(v > 0.0 && v < 16.0)) return VKRS_ONE;
    uint32_t q = (uint32_t)(v * 4.0 + 0.5); double d = v * 4.0 - q;
    return d > -0.01 && d < 0.01 && (q == 2 || q == 3 || q == 5 || q == 6 || q == 8) ? q : VKRS_ONE;   // (1.4 is not 1.5)
}
// An image side of a texture side v: rounded down, at least 1
static inline uint32_t vkrs_dim(uint32_t v, uint32_t q) { uint64_t r = (uint64_t)v * q >> 2; return r ? (uint32_t)r : 1; }
// An edge at texture pixel v as the image's pixel: rounded down (toward minus infinity, for the negative origins a scissor may have)
static inline int64_t vkrs_px(int64_t v, uint32_t q) { int64_t p = v * (int64_t)q; return p >= 0 ? p >> 2 : -((-p + 3) >> 2); }
// The span [*x0, *x1) of texture pixels as image pixels: both edges rounded down; a span that was not empty keeps at least one pixel (0.5x of a 1-pixel scissor)
static inline void vkrs_span(int64_t *x0, int64_t *x1, uint32_t q) {
    int64_t a = vkrs_px(*x0, q), b = vkrs_px(*x1, q);
    if (*x1 > *x0 && b <= a) b = a + 1;
    *x0 = a; *x1 = b;
}
// The same for an offset and a size inside a texture side of `side` pixels (a copy or clear region): the result lies inside the image's side (vkrs_dim), so a region
// valid for the texture is valid for the image. 0 = nothing of it is inside. The region is cut to the texture before it is scaled: one that starts past the last
// pixel has nothing inside (it was answered with the image's last pixel), and one that starts before pixel 0 keeps what it covers (below 1x its span rounded to nothing)
static inline int vkrs_region(int32_t *off, int32_t *len, uint32_t side, uint32_t q) {
    int64_t a = *off, b = (int64_t)*off + *len, lim = vkrs_dim(side, q);
    if (*len <= 0) return 0;
    if (a < 0) a = 0;
    if (b > (int64_t)side) b = side;
    if (b <= a) return 0;
    vkrs_span(&a, &b, q);
    if (b > lim) b = lim;
    if (a >= lim) { a = lim - 1; b = lim; }   // (the forced single pixel of a span at the texture's last pixel)
    *off = (int32_t)a; *len = (int32_t)(b - a);
    return 1;
}
// The bytes a scaled image takes for one that takes `bytes` at 1x (an estimate before it is made: the memory limit's question)
static inline uint64_t vkrs_bytes(uint64_t bytes, uint32_t q) { return bytes * q * q / 16; }

// Format kinds (vka.h vka_fmt.kind: 0 float / unorm / snorm, 1 uint, 2 sint, 3 depth, 4 stencil, 5 depth-stencil). Colour of any kind can be scaled when the device
// can blit the format: integer colour too, as G-buffers keep material or normal data in integer targets beside the depth of the same pass (Trails in the Sky 1st
// Chapter: R8G8B8A8_UINT and R16G16B16A16_UINT at 1600x900), and a pass is scaled only when all its targets are. A shader reads an integer texture by texel fetch,
// which the translator's scale code covers like any plain 2D fetch (render_scale[1 + i]). A change of scale blits linearly only a float / normalized colour format
// with linear filtering; integer values (and depth) are never blended, so they are blitted nearest
static inline int vkrs_colour_kind(int kind) { return kind >= 0 && kind <= 2; }
static inline int vkrs_blit_linear(int kind, int filter_linear) { return kind == 0 && filter_linear; }

// Shapes that are not scaled again: a texture of this size, format and flags was scaled and then used in a way a scaled image does not take (vka_resscale.inc
// rs_set_locked's reasons), so the next image of that shape is made at 1x and nothing changes scale back and forth. For the run; a full table denies nothing new
// (the images then keep changing when the use comes again, each change logged)
enum { VKRS_DENY_MAX = 256 };
typedef struct { uint32_t w, h, fmt, flags; uint8_t why; } vkrs_shape;
typedef struct { uint32_t n; vkrs_shape e[VKRS_DENY_MAX]; } vkrs_deny;
static inline int vkrs_deny_find(const vkrs_deny *t, uint32_t w, uint32_t h, uint32_t fmt, uint32_t flags) {
    for (uint32_t i = 0; i < t->n; i++) if (t->e[i].w == w && t->e[i].h == h && t->e[i].fmt == fmt && t->e[i].flags == flags) return (int)i;
    return -1;
}
static inline int vkrs_deny_add(vkrs_deny *t, uint32_t w, uint32_t h, uint32_t fmt, uint32_t flags, uint8_t why) {   // 1 = added, 0 = there already, -1 = full
    if (vkrs_deny_find(t, w, h, fmt, flags) >= 0) return 0;
    if (t->n == VKRS_DENY_MAX) return -1;
    t->e[t->n++] = (vkrs_shape){w, h, fmt, flags, why};
    return 1;
}

// What a translated module does with the resolution scale (the Ryujinx translator's own scale code, read from its support buffer: SupportBuffer.cs, member 5
// render_scale; InstEmitAttribute.cs, TexturePass.cs, HelperFunctionManager.cs): VKRS_SPV_RT: it divides gl_FragCoord by render_scale[0]; VKRS_SPV_TEX: it reads
// render_scale[1 + i] (the helpers of a fetch by integer coordinates from, or a size query of, a plain 2D texture); VKRS_SPV_PIXEL: it has a fetch, an image read or
// a size query of an image that is no buffer or 1D texture (with VKRS_SPV_TEX unset: none of them goes through a helper, which is how the translator leaves texture
// arrays, pool reads and other shapes). binding: the support buffer's binding in set 0 (UINT32_MAX: the module has none). 0 for words that are no module
enum { VKRS_SPV_RT = 1, VKRS_SPV_TEX = 2, VKRS_SPV_PIXEL = 4, VKRS_RENDER_SCALE_MEMBER = 5 };
static inline unsigned vkrs_spv_scan(const uint32_t *w, size_t nw, uint32_t binding) {
    if (nw < 5 || w[0] != 0x07230203u) return 0;
    uint32_t bound = w[3]; if (!bound || bound > (1u << 22)) return 0;
    typedef struct { uint32_t cv, bind; uint8_t isc, hasb, set1, dim1; } vkrs_id;   // a 32-bit constant's value; a variable's binding and set + 1; an image's Dim + 1 (types, pointers, values)
    vkrs_id *id = (vkrs_id *)calloc(bound, sizeof *id); if (!id) return 0;
    unsigned out = 0;
    #define VKRS_OK(x) ((x) < bound)
    for (size_t p = 5; p < nw;) {
        uint32_t op = w[p] & 0xffff, n = w[p] >> 16; const uint32_t *a = w + p + 1;
        if (!n || p + n > nw) break;
        switch (op) {
        case 71: if (n >= 4 && VKRS_OK(a[0])) { if (a[1] == 33) { id[a[0]].bind = a[2]; id[a[0]].hasb = 1; } else if (a[1] == 34) id[a[0]].set1 = (uint8_t)(a[2] < 254 ? a[2] + 1 : 255); } break;   // OpDecorate Binding / DescriptorSet
        case 43: if (n == 4 && VKRS_OK(a[1])) { id[a[1]].cv = a[2]; id[a[1]].isc = 1; } break;                                                                                                // OpConstant, 32 bits
        case 25: if (n >= 4 && VKRS_OK(a[0])) id[a[0]].dim1 = (uint8_t)(a[2] < 254 ? a[2] + 1 : 0); break;                                                                                   // OpTypeImage
        case 27: case 28: case 29: if (n >= 3 && VKRS_OK(a[0]) && VKRS_OK(a[1])) id[a[0]].dim1 = id[a[1]].dim1; break;                                                                        // OpTypeSampledImage, arrays of them
        case 32: if (n >= 4 && VKRS_OK(a[0]) && VKRS_OK(a[2])) id[a[0]].dim1 = id[a[2]].dim1; break;                                                                                          // OpTypePointer
        case 59: case 61: case 83: case 86: case 100: if (n >= 3 && VKRS_OK(a[0]) && VKRS_OK(a[1])) id[a[1]].dim1 = id[a[0]].dim1; break;                                                     // OpVariable, OpLoad, OpCopyObject, OpSampledImage, OpImage: their type's
        case 65: case 66:                                                                                                                                                                    // OpAccessChain, OpInBoundsAccessChain
            if (n >= 4 && VKRS_OK(a[0]) && VKRS_OK(a[1])) id[a[1]].dim1 = id[a[0]].dim1;
            if (n >= 5 && VKRS_OK(a[2]) && VKRS_OK(a[3]) && id[a[2]].hasb && id[a[2]].bind == binding && id[a[2]].set1 <= 1 && id[a[3]].isc && id[a[3]].cv == VKRS_RENDER_SCALE_MEMBER)
                out |= n >= 6 && VKRS_OK(a[4]) && id[a[4]].isc && id[a[4]].cv == 0 ? VKRS_SPV_RT : VKRS_SPV_TEX;
            break;
        case 95: case 98: case 103: case 104:                                                                                                                                                // OpImageFetch, OpImageRead, OpImageQuerySizeLod, OpImageQuerySize
            if (n >= 4 && VKRS_OK(a[2]) && id[a[2]].dim1 >= 2 && id[a[2]].dim1 <= 5) out |= VKRS_SPV_PIXEL;   // Dim 2D, 3D, Cube, Rect
            break;
        default: break;
        }
        p += n;
    }
    #undef VKRS_OK
    free(id);
    return out;
}

// Which texture each scale entry of a module belongs to. The translator's helpers (HelperFunctionManager.cs: the texel fetch scale and the size query unscale) are
// functions with the texture's scale index as a parameter, reading render_scale[1 + index]; each fetch by pixel or size query of a plain 2D texture calls one with that
// index as a constant. Followed back: a fetch helper's result into the coordinate of an OpImageFetch / OpImageRead (directly or through an OpCompositeConstruct), a size
// helper's value from an OpCompositeExtract of an OpImageQuerySize(Lod), the image to its variable's binding in set 0. With the map the host fills each entry with its
// own texture's factor, so a draw may fetch from scaled and unscaled textures together (a lighting pass reading a scaled G-buffer beside a lookup texture: Trails in the
// Sky 1st Chapter); without it every entry gets one factor (vka_draw.c rs_fetch_fix). Returns the number of pairs written to out (0: no helper call), or -1 when the
// module's entries cannot all be told: a helper call whose index is no constant or whose texture is not found this way, a binding with two indices or an index with two
// bindings, more pairs than max. sup: the support buffer's binding in set 0.
// raw (may be NULL): the set 0 bindings the module fetches from or reads by pixel through no helper (an OpImageFetch / OpImageRead whose coordinate is not helper
// results), up to rawmax, their number in *nraw (-1: more than rawmax). A scaled image bound there would be read at the texture's own pixels (vka_draw.c rs_fetch_fix
// brings it back to 1x). A size query through no helper is not counted: it returns the scaled size, which is right for a shader that divides its own (unscaled)
// gl_FragCoord by it and samples, as long as its pass is scaled with the texture (Trails in the Sky 1st Chapter: its depth downsample and an edge pass; counting them
// sent the G-buffer back to 1x and the picture became a 1x scene drawn into 1.5x targets). Told even when the map is not (-1), unless the module is damaged
typedef struct { uint32_t binding, index; } vkrs_ix;
enum { VKRS_IX_MAX = 72 };   // render_scale[1 .. 72]
static inline int vkrs_spv_index_map_raw(const uint32_t *w, size_t nw, uint32_t sup, vkrs_ix *out, int max, uint32_t *raw, int rawmax, int *nraw) {
    if (nraw) *nraw = 0;
    if (nw < 5 || w[0] != 0x07230203u || max < 0) return -1;
    uint32_t bound = w[3]; if (!bound || bound > (1u << 22)) return -1;
    typedef struct { uint32_t def, cv, bind, pfn, coord_img; uint8_t isc, hasb, set1, pk, helper, hres, harg; } vkrs_d;   // hres / harg: a helper call's result / value   // def: the word of the instruction that makes the id (+1)
    vkrs_d *id = (vkrs_d *)calloc(bound, sizeof *id); if (!id) return -1;
    #define VKRS_OK(x) ((x) < bound)
    int n = 0, bad = 0, mapbad = 0; uint32_t cur = 0; uint8_t k = 0;   // bad: a damaged module; mapbad: the map cannot be told
    // Pass 1: constants, decorations, definitions, function parameters, and the helpers (a function whose access chain into render_scale takes 1 + one of its parameters)
    for (size_t p = 5; p < nw;) {
        uint32_t op = w[p] & 0xffff, c = w[p] >> 16; const uint32_t *a = w + p + 1;
        if (!c || p + c > nw) { bad = 1; break; }
        switch (op) {
        case 71: if (c >= 4 && VKRS_OK(a[0])) { if (a[1] == 33) { id[a[0]].bind = a[2]; id[a[0]].hasb = 1; } else if (a[1] == 34) id[a[0]].set1 = (uint8_t)(a[2] < 254 ? a[2] + 1 : 255); } break;
        case 43: if (c == 4 && VKRS_OK(a[1])) { id[a[1]].cv = a[2]; id[a[1]].isc = 1; } break;
        case 54: if (c >= 3 && VKRS_OK(a[1])) { cur = a[1]; k = 0; } break;                                                   // OpFunction
        case 55: if (c >= 3 && VKRS_OK(a[1])) { id[a[1]].pfn = cur; id[a[1]].pk = (uint8_t)(k < 254 ? ++k : 255); } break;  // OpFunctionParameter: its ordinal + 1
        case 56: cur = 0; break;
        case 65: case 66:
            if (c >= 6 && cur && VKRS_OK(a[2]) && VKRS_OK(a[3]) && VKRS_OK(a[4]) && id[a[2]].hasb && id[a[2]].bind == sup && id[a[2]].set1 <= 1 && id[a[3]].isc && id[a[3]].cv == VKRS_RENDER_SCALE_MEMBER
                && id[a[4]].def) {
                const uint32_t *x = w + id[a[4]].def;   // the index: OpIAdd of the constant 1 and a parameter of this function
                if ((x[0] & 0xffff) == 128 && (x[0] >> 16) == 5 && VKRS_OK(x[3]) && VKRS_OK(x[4])) {
                    uint32_t q = id[x[3]].isc && id[x[3]].cv == 1 ? x[4] : id[x[4]].isc && id[x[4]].cv == 1 ? x[3] : 0;
                    if (q && id[q].pfn == cur && id[q].pk && id[q].pk < 255) { if (id[cur].helper && id[cur].helper != id[q].pk) bad = 1; id[cur].helper = id[q].pk; }
                }
            }
            break;
        default: break;
        }
        switch (op) {   // (the ops whose result id is their second operand, of those followed here)
        case 43: case 54: case 55: case 57: case 59: case 61: case 65: case 66: case 80: case 81: case 83: case 86: case 95: case 98: case 100: case 103: case 104: case 128:
            if (c >= 3 && VKRS_OK(a[1])) id[a[1]].def = (uint32_t)p;
            break;
        default: break;
        }
        p += c;
    }
    // An image to its variable's binding + 1 (0: not a set 0 variable reached through loads, OpImage, OpSampledImage, OpCopyObject)
    #define VKRS_TRACE(img, res) do { uint32_t t_ = (img); (res) = 0; for (int s_ = 0; s_ < 8 && VKRS_OK(t_) && id[t_].def; s_++) { const uint32_t *y_ = w + id[t_].def; uint32_t o_ = y_[0] & 0xffff; \
        if (o_ == 59) { if (id[t_].hasb && id[t_].set1 <= 1 && id[t_].bind < UINT32_MAX) (res) = id[t_].bind + 1; break; } \
        if ((o_ == 61 || o_ == 100 || o_ == 86 || o_ == 83) && (y_[0] >> 16) >= 4) t_ = y_[3]; else break; } } while (0)
    // Pass 2: the coordinates of each fetch and image read, with the binding of its image
    for (size_t p = 5; p < nw && !bad;) {
        uint32_t op = w[p] & 0xffff, c = w[p] >> 16; const uint32_t *a = w + p + 1;
        if ((op == 95 || op == 98) && c >= 5 && VKRS_OK(a[3])) {
            uint32_t b; VKRS_TRACE(a[2], b);
            uint32_t cs[16], nc = 0; cs[nc++] = a[3];
            if (id[a[3]].def && (w[id[a[3]].def] & 0xffff) == 80) { const uint32_t *y = w + id[a[3]].def; for (uint32_t j = 3; j < (y[0] >> 16) && nc < 16; j++) cs[nc++] = y[j]; }   // OpCompositeConstruct
            for (uint32_t j = 0; j < nc; j++) if (VKRS_OK(cs[j])) { if (id[cs[j]].coord_img && id[cs[j]].coord_img != (b ? b : UINT32_MAX)) id[cs[j]].coord_img = UINT32_MAX; else id[cs[j]].coord_img = b ? b : UINT32_MAX; }
        }
        p += c;
    }
    // Pass 3: each helper call, its constant index, and the texture it is for
    for (size_t p = 5; p < nw && !bad;) {
        uint32_t op = w[p] & 0xffff, c = w[p] >> 16; const uint32_t *a = w + p + 1;
        if (op == 57 && c >= 4 && VKRS_OK(a[2]) && id[a[2]].helper) {
            uint32_t j = id[a[2]].helper - 1u;   // the index parameter
            if (!VKRS_OK(a[1])) { bad = 1; break; }   // (a result past the module's bound: a damaged module)
            id[a[1]].hres = 1; if (VKRS_OK(a[3])) id[a[3]].harg = 1;
            if (mapbad) { p += c; continue; }
            if (c < 4 + j + 1 || !VKRS_OK(a[3 + j]) || !id[a[3 + j]].isc || id[a[3 + j]].cv >= VKRS_IX_MAX) { mapbad = 1; p += c; continue; }
            uint32_t ix = id[a[3 + j]].cv, b = 0;
            if (id[a[1]].coord_img && id[a[1]].coord_img != UINT32_MAX) b = id[a[1]].coord_img;                      // a fetch helper: its result is a fetch's coordinate
            else if (!id[a[1]].coord_img && VKRS_OK(a[3]) && id[a[3]].def && (w[id[a[3]].def] & 0xffff) == 81) {     // a size helper: its value is a component of a size query
                const uint32_t *y = w + id[a[3]].def;
                if ((y[0] >> 16) >= 4 && VKRS_OK(y[3]) && id[y[3]].def) { const uint32_t *z = w + id[y[3]].def; uint32_t zo = z[0] & 0xffff; if ((zo == 103 || zo == 104) && (z[0] >> 16) >= 4) VKRS_TRACE(z[3], b); }
            }
            if (!b) { mapbad = 1; p += c; continue; }
            int seen = 0;
            for (int i = 0; i < n; i++) {
                if (out[i].binding == b - 1 && out[i].index == ix) { seen = 1; break; }
                if (out[i].binding == b - 1 || out[i].index == ix) { mapbad = 1; break; }
            }
            if (!mapbad && !seen) { if (n == max) mapbad = 1; else out[n++] = (vkrs_ix){b - 1, ix}; }
        }
        p += c;
    }
    // Pass 4: the fetches and image reads by pixel through no helper
    for (size_t p = 5; p < nw && !bad && raw && nraw && *nraw >= 0;) {
        uint32_t op = w[p] & 0xffff, c = w[p] >> 16; const uint32_t *a = w + p + 1; uint32_t img = 0;
        if ((op == 95 || op == 98) && c >= 5 && VKRS_OK(a[3])) {
            int cov = id[a[3]].hres;
            if (!cov && id[a[3]].def && (w[id[a[3]].def] & 0xffff) == 80) {   // a construct of helper results (and constants)
                const uint32_t *y = w + id[a[3]].def; int any = 0, all = 1;
                for (uint32_t j = 3; j < (y[0] >> 16); j++) { if (!VKRS_OK(y[j])) { all = 0; break; } if (id[y[j]].hres) any = 1; else if (!id[y[j]].isc) all = 0; }
                cov = any && all;
            }
            if (!cov) img = a[2];
        }
        if (img) {
            uint32_t b; VKRS_TRACE(img, b);
            int seen = 0; for (int i = 0; i < *nraw; i++) if (raw[i] == b - 1) seen = 1;
            if (b && !seen) { if (*nraw == rawmax) *nraw = -1; else raw[(*nraw)++] = b - 1; }
        }
        p += c;
    }
    if (bad && nraw) *nraw = 0;
    #undef VKRS_TRACE
    #undef VKRS_OK
    free(id);
    return bad || mapbad ? -1 : n;
}
static inline int vkrs_spv_index_map(const uint32_t *w, size_t nw, uint32_t sup, vkrs_ix *out, int max) { return vkrs_spv_index_map_raw(w, nw, sup, out, max, NULL, 0, NULL); }
#endif
