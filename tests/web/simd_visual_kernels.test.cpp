#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

#if defined(__wasm_simd128__)
#include <wasm_simd128.h>
#endif

#include "SimdResizeRGBA.h"

// Minimal types/tables matching tvpgl.cpp and blend_function.cpp so production
// kernels extracted into production_kernels.inc compile identically under both
// host C++ and em++ -msimd128.
using tjs_int = int32_t;
using tjs_int32 = int32_t;
using tjs_uint = uint32_t;
using tjs_uint8 = uint8_t;
using tjs_uint16 = uint16_t;
using tjs_uint32 = uint32_t;
using tjs_uintptr_t = uintptr_t;

#define TVP_GL_FUNC_DECL(rettype, funcname, arg) rettype funcname arg
#define TVP_GL_FUNC_STATIC_DECL(rettype, funcname, arg) static rettype funcname arg
#define TVP_REVRGB(v) (((v) & 0xFF00FF00u) | (((v) >> 16) & 0xFFu) | (((v) & 0xFFu) << 16))

extern "C" {
unsigned char TVPOpacityOnOpacityTable[256 * 256];
unsigned char TVPNegativeMulTable[256 * 256];
unsigned char TVPOpacityOnOpacityTable65[65 * 256];
unsigned char TVPNegativeMulTable65[65 * 256];
tjs_uint32 TVPRecipTable256[256];
unsigned char TVPDivTable[256 * 256];
}

#define TVPPS_USE_OVERLAY_TABLE
#include "blend_functor_c.h"

unsigned char ps_soft_light_table::TABLE[256][256];
unsigned char ps_color_dodge_table::TABLE[256][256];
unsigned char ps_color_burn_table::TABLE[256][256];
unsigned char ps_overlay_table::TABLE[256][256];

// Inline scalar primitives from tvpgl.h needed by extracted tvpgl.cpp functions.
static inline tjs_uint32 TVPSaturatedAdd(tjs_uint32 a, tjs_uint32 b) {
    tjs_uint32 tmp = ((a & b) + (((a ^ b) >> 1) & 0x7f7f7f7f)) & 0x80808080;
    tmp = (tmp << 1) - (tmp >> 7);
    return (a + b - tmp) | tmp;
}
static inline tjs_uint32 TVPAddAlphaBlend_n_a(tjs_uint32 dest, tjs_uint32 src) {
    tjs_uint32 sopa = (~src) >> 24;
    return TVPSaturatedAdd((((dest & 0xff00ff) * sopa >> 8) & 0xff00ff) +
                               (((dest & 0xff00) * sopa >> 8) & 0xff00),
                           src);
}
static inline tjs_uint32 TVPAddAlphaBlend_HDA_n_a(tjs_uint32 dest, tjs_uint32 src) {
    return (dest & 0xff000000) + (TVPAddAlphaBlend_n_a(dest, src) & 0xffffff);
}
static inline tjs_uint32 TVPAddAlphaBlend_n_a_o(tjs_uint32 dest, tjs_uint32 src, tjs_int opa) {
    src = (((src & 0xff00ff) * opa >> 8) & 0xff00ff) +
        (((src >> 8) & 0xff00ff) * opa & 0xff00ff00);
    return TVPAddAlphaBlend_n_a(dest, src);
}
static inline tjs_uint32 TVPAddAlphaBlend_HDA_n_a_o(tjs_uint32 dest, tjs_uint32 src, tjs_int opa) {
    return (dest & 0xff000000) + (TVPAddAlphaBlend_n_a_o(dest, src, opa) & 0xffffff);
}
static inline tjs_uint32 TVPAddAlphaBlend_a_a(tjs_uint32 dest, tjs_uint32 src) {
    tjs_uint32 dopa = dest >> 24;
    tjs_uint32 sopa = src >> 24;
    dopa = dopa + sopa - (dopa * sopa >> 8);
    dopa -= (dopa >> 8);
    sopa ^= 0xff;
    src &= 0xffffff;
    return (dopa << 24) +
        TVPSaturatedAdd((((dest & 0xff00ff) * sopa >> 8) & 0xff00ff) +
                            (((dest & 0xff00) * sopa >> 8) & 0xff00),
                        src);
}
static inline tjs_uint32 TVPAddAlphaBlend_a_a_o(tjs_uint32 dest, tjs_uint32 src, tjs_int opa) {
    src = (((src & 0xff00ff) * opa >> 8) & 0xff00ff) +
        (((src >> 8) & 0xff00ff) * opa & 0xff00ff00);
    return TVPAddAlphaBlend_a_a(dest, src);
}
static inline tjs_uint32 TVPMulColor(tjs_uint32 color, tjs_uint32 fac) {
    return (((((color & 0x00ff00) * fac) & 0x00ff0000) +
             (((color & 0xff00ff) * fac) & 0xff00ff00)) >>
            8);
}
static inline tjs_uint32 TVPAlphaToAdditiveAlpha(tjs_uint32 a) {
    return TVPMulColor(a, a >> 24) + (a & 0xff000000);
}
static inline tjs_uint32 TVPAddAlphaBlend_a_d(tjs_uint32 dest, tjs_uint32 src) {
    return TVPAddAlphaBlend_a_a(dest, TVPAlphaToAdditiveAlpha(src));
}
static inline tjs_uint32 TVPAddAlphaBlend_a_d_o(tjs_uint32 dest, tjs_uint32 src, tjs_int opa) {
    src = (src & 0xffffff) + ((((src >> 24) * opa) >> 8) << 24);
    return TVPAddAlphaBlend_a_d(dest, src);
}
static inline tjs_uint32 TVPBlendARGB(tjs_uint32 b, tjs_uint32 a, tjs_int ratio) {
    tjs_uint32 b2 = b & 0x00ff00ff;
    tjs_uint32 t = (b2 + (((a & 0x00ff00ff) - b2) * ratio >> 8)) & 0x00ff00ff;
    b2 = (b & 0xff00ff00) >> 8;
    return t +
        (((b2 + ((((a & 0xff00ff00) >> 8) - b2) * ratio >> 8)) << 8) &
         0xff00ff00);
}

static void initTables() {
    for(int a = 0; a < 256; ++a) {
        for(int b = 0; b < 256; ++b) {
            int ci;
            if(a) {
                float at = a / 255.0f;
                float bt = b / 255.0f;
                float c = bt / at;
                c /= (1.0f - bt + c);
                ci = static_cast<int>(c * 255);
                if(ci >= 256)
                    ci = 255;
            } else {
                ci = 255;
            }
            const int addr = b * 256 + a;
            TVPOpacityOnOpacityTable[addr] = static_cast<unsigned char>(ci);
            TVPNegativeMulTable[addr] = static_cast<unsigned char>(
                255 - (255 - a) * (255 - b) / 255);
        }
    }
    for(int a = 0; a < 256; ++a) {
        for(int b = 0; b < 65; ++b) {
            int ci;
            if(a) {
                float at = a / 255.0f;
                float bt = b / 64.0f;
                float c = bt / at;
                c /= (1.0f - bt + c);
                ci = static_cast<int>(c * 255);
                if(ci >= 256)
                    ci = 255;
            } else {
                ci = 255;
            }
            const int addr = b * 256 + a;
            TVPOpacityOnOpacityTable65[addr] = static_cast<unsigned char>(ci);
            int bb = b * 4;
            if(bb > 255)
                bb = 255;
            TVPNegativeMulTable65[addr] = static_cast<unsigned char>(
                255 - (255 - a) * (255 - bb) / 255);
        }
    }
    for(int b = 0; b < 256; ++b) {
        TVPDivTable[(0 << 8) + b] = 0;
        for(int a = 1; a < 256; ++a) {
            int tmp = b * 255 / a;
            if(tmp > 255)
                tmp = 255;
            TVPDivTable[(a << 8) + b] = static_cast<unsigned char>(tmp);
        }
    }
    TVPRecipTable256[0] = 65536;
    for(int i = 1; i < 256; ++i)
        TVPRecipTable256[i] = 65536 / i;
}

static inline tjs_uint32 refAlphaBlendPixel(tjs_uint32 d, tjs_uint32 s) {
    const tjs_uint32 sopa = s >> 24;
    const tjs_uint32 d1 = d & 0xff00ffu;
    const tjs_uint32 outRB =
        (d1 + (((s & 0xff00ffu) - d1) * sopa >> 8)) & 0xff00ffu;
    const tjs_uint32 dg = d & 0xff00u;
    const tjs_uint32 sg = s & 0xff00u;
    const tjs_uint32 outG = (dg + ((sg - dg) * sopa >> 8)) & 0xff00u;
    return outRB | outG | (d & 0xff000000u);
}

static inline tjs_uint32 refAlphaBlendDPixel(tjs_uint32 d, tjs_uint32 s) {
    const tjs_uint32 addr = ((s >> 16) & 0xff00u) + (d >> 24);
    const tjs_uint32 sopa = TVPOpacityOnOpacityTable[addr];
    const tjs_uint32 d1 = d & 0xff00ffu;
    const tjs_uint32 outRB =
        (d1 + (((s & 0xff00ffu) - d1) * sopa >> 8)) & 0xff00ffu;
    const tjs_uint32 dg = d & 0xff00u;
    const tjs_uint32 sg = s & 0xff00u;
    const tjs_uint32 outG = (dg + ((sg - dg) * sopa >> 8)) & 0xff00u;
    return outRB | outG | (static_cast<tjs_uint32>(TVPNegativeMulTable[addr]) << 24);
}

static inline tjs_uint32 refAlphaBlendDOPixel(tjs_uint32 d, tjs_uint32 s, tjs_int opa) {
    const tjs_uint32 addr = (((s >> 24) * static_cast<tjs_uint32>(opa)) & 0xff00u) + (d >> 24);
    const tjs_uint32 sopa = TVPOpacityOnOpacityTable[addr];
    const tjs_uint32 d1 = d & 0xff00ffu;
    const tjs_uint32 outRB =
        (d1 + (((s & 0xff00ffu) - d1) * sopa >> 8)) & 0xff00ffu;
    const tjs_uint32 dg = d & 0xff00u;
    const tjs_uint32 sg = s & 0xff00u;
    const tjs_uint32 outG = (dg + ((sg - dg) * sopa >> 8)) & 0xff00u;
    return outRB | outG | (static_cast<tjs_uint32>(TVPNegativeMulTable[addr]) << 24);
}

static inline tjs_uint32 refAlphaBlendOPixel(tjs_uint32 d, tjs_uint32 s, tjs_int opa) {
    const tjs_uint32 sopa = ((s >> 24) * static_cast<tjs_uint32>(opa)) >> 8;
    const tjs_uint32 d1 = d & 0xff00ffu;
    const tjs_uint32 outRB =
        (d1 + (((s & 0xff00ffu) - d1) * sopa >> 8)) & 0xff00ffu;
    const tjs_uint32 dg = d & 0xff00u;
    const tjs_uint32 sg = s & 0xff00u;
    return outRB + ((dg + ((sg - dg) * sopa >> 8)) & 0xff00u);
}

static inline tjs_uint32 refAlphaBlendHDAOPixel(tjs_uint32 d, tjs_uint32 s, tjs_int opa) {
    return refAlphaBlendOPixel(d, s, opa) | (d & 0xff000000u);
}

static inline tjs_uint32 refAlphaColorMatPixel(tjs_uint32 s, tjs_uint32 color) {
    const tjs_uint32 sopa = s >> 24;
    const tjs_uint32 d1 = color & 0xff00ffu;
    const tjs_uint32 outRB =
        (d1 + (((s & 0xff00ffu) - d1) * sopa >> 8)) & 0xff00ffu;
    const tjs_uint32 dg = color & 0xff00u;
    const tjs_uint32 sg = s & 0xff00u;
    return outRB + ((dg + ((sg - dg) * sopa >> 8)) & 0xff00u) + 0xff000000u;
}

// Helpers expected by the extracted tvpgl.cpp functions.
static void TVPAlphaBlend_HDA_c(tjs_uint32 *dest, const tjs_uint32 *src, tjs_int len) {
    for(tjs_int i = 0; i < len; ++i)
        dest[i] = refAlphaBlendPixel(dest[i], src[i]);
}

static void TVPAlphaBlend_d_c(tjs_uint32 *dest, const tjs_uint32 *src, tjs_int len) {
    for(tjs_int i = 0; i < len; ++i)
        dest[i] = refAlphaBlendDPixel(dest[i], src[i]);
}

#include "production_kernels.inc"

static uint32_t xorshift32(uint32_t &state) {
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return state;
}

static void refBlend0xA85BB8(tjs_uint32 *dest, const tjs_uint32 *src, tjs_int len) {
    if(len <= 0)
        return;
    tjs_int prefix = (reinterpret_cast<tjs_uintptr_t>(dest) & 4) ? 1 : 0;
    if(prefix > len)
        prefix = len;
    for(tjs_int i = 0; i < prefix; ++i)
        dest[i] = refAlphaBlendPixel(dest[i], src[i]);
    dest += prefix;
    src += prefix;
    len -= prefix;
    while(len >= 8) {
        bool allOpaque = true, allTrans = true;
        for(int i = 0; i < 8; ++i) {
            const uint32_t a = src[i] >> 24;
            allOpaque = allOpaque && (a == 0xff);
            allTrans = allTrans && (a == 0);
        }
        if(allOpaque) {
            for(int i = 0; i < 8; ++i)
                dest[i] = src[i];
        } else if(!allTrans) {
            for(int i = 0; i < 8; ++i)
                dest[i] = TVPAlphaBlendHDAMixedBlockFormulaLike_0xA85BB8(dest[i], src[i]);
        }
        dest += 8;
        src += 8;
        len -= 8;
    }
    for(tjs_int i = 0; i < len; ++i)
        dest[i] = refAlphaBlendPixel(dest[i], src[i]);
}

static void refBlendD0xA862C8(tjs_uint32 *dest, const tjs_uint32 *src, tjs_int len) {
    if(len <= 0)
        return;
    tjs_int prefix = (reinterpret_cast<tjs_uintptr_t>(dest) & 4) ? 1 : 0;
    if(prefix > len)
        prefix = len;
    for(tjs_int i = 0; i < prefix; ++i)
        dest[i] = refAlphaBlendDPixel(dest[i], src[i]);
    dest += prefix;
    src += prefix;
    len -= prefix;
    while(len >= 8) {
        bool allOpaque = true, allTrans = true;
        for(int i = 0; i < 8; ++i) {
            const uint32_t a = src[i] >> 24;
            allOpaque = allOpaque && (a == 0xff);
            allTrans = allTrans && (a == 0);
        }
        if(allOpaque) {
            for(int i = 0; i < 8; ++i)
                dest[i] = src[i];
        } else if(!allTrans) {
            for(int i = 0; i < 8; ++i)
                dest[i] = TVPAlphaBlendDFormulaLike_0xA862C8(dest[i], src[i]);
        }
        dest += 8;
        src += 8;
        len -= 8;
    }
    for(tjs_int i = 0; i < len; ++i)
        dest[i] = refAlphaBlendDPixel(dest[i], src[i]);
}

static void refBlendDO(tjs_uint32 *dest, const tjs_uint32 *src, tjs_int len, tjs_int opa) {
    for(tjs_int i = 0; i < len; ++i)
        dest[i] = refAlphaBlendDOPixel(dest[i], src[i], opa);
}

static void testAlphaBlends() {
    uint32_t rng = 0x12345678u;
    const int lengths[] = {0, 1, 2, 3, 4, 5, 7, 8, 9, 15, 16, 17, 31, 32, 33, 257};
    const int opas[] = {0, 1, 127, 128, 254, 255};
    for(int alignOff = 0; alignOff < 2; ++alignOff) {
        for(int len : lengths) {
            for(int mode = 0; mode < 6; ++mode) {
                std::vector<tjs_uint32> src(static_cast<size_t>(len) + 4, 0xA5A5A5A5u);
                std::vector<tjs_uint32> dstInit(static_cast<size_t>(len) + 4, 0x5A5A5A5Au);
                for(int i = 0; i < len; ++i) {
                    uint32_t s = xorshift32(rng);
                    uint32_t d = xorshift32(rng);
                    if(mode == 0) {
                        s &= 0x00ffffffu;
                    } else if(mode == 1) {
                        s |= 0xff000000u;
                    } else if(mode == 2) {
                        d |= 0xff000000u;
                    } else if(mode == 3) {
                        d &= 0x00ffffffu;
                    } else if(mode == 4) {
                        d &= 0x00ffffffu;
                        if(i % 3 == 0) s &= 0x00ffffffu;
                        else if(i % 3 == 1) s |= 0xff000000u;
                    } else if(mode == 5 && (i % 4 == 0)) {
                        s = (i % 8 == 0) ? 0xFFFFFFFFu : 0x00000000u;
                        d = (i % 8 == 0) ? 0x00000000u : 0xFFFFFFFFu;
                    }
                    src[i + alignOff] = s;
                    dstInit[i + alignOff] = d;
                }

                // 1) TVPAlphaBlend_0xA85BB8_c
                {
                    auto a = dstInit, r = dstInit;
                    TVPAlphaBlend_0xA85BB8_c(a.data() + alignOff, src.data() + alignOff, len);
                    refBlend0xA85BB8(r.data() + alignOff, src.data() + alignOff, len);
                    assert(a == r);
                }

                // 2) TVPAlphaBlend_d_0xA862C8_c
                {
                    auto a = dstInit, r = dstInit;
                    TVPAlphaBlend_d_0xA862C8_c(a.data() + alignOff, src.data() + alignOff, len);
                    refBlendD0xA862C8(r.data() + alignOff, src.data() + alignOff, len);
                    assert(a == r);
                }

                // 3) TVPAlphaBlend_a_c
                {
                    auto a = dstInit, r = dstInit;
                    TVPAlphaBlend_a_c(a.data() + alignOff, src.data() + alignOff, len);
                    for(int i = 0; i < len; ++i)
                        r[i + alignOff] = TVPAddAlphaBlend_a_d(r[i + alignOff], src[i + alignOff]);
                    assert(a == r);
                }

                // 4) TVPAlphaColorMat_c
                {
                    const uint32_t col = xorshift32(rng);
                    auto a = dstInit, r = dstInit;
                    TVPAlphaColorMat_c(a.data() + alignOff, col, len);
                    for(int i = 0; i < len; ++i)
                        r[i + alignOff] = refAlphaColorMatPixel(r[i + alignOff], col);
                    assert(a == r);
                }

                // 5) TVPAdditiveAlphaBlend_c / _HDA_c / _a_c
                {
                    auto a = dstInit, r = dstInit;
                    TVPAdditiveAlphaBlend_c(a.data() + alignOff, src.data() + alignOff, len);
                    for(int i = 0; i < len; ++i)
                        r[i + alignOff] = TVPAddAlphaBlend_n_a(r[i + alignOff], src[i + alignOff]);
                    assert(a == r);

                    a = dstInit; r = dstInit;
                    TVPAdditiveAlphaBlend_HDA_c(a.data() + alignOff, src.data() + alignOff, len);
                    for(int i = 0; i < len; ++i)
                        r[i + alignOff] = TVPAddAlphaBlend_HDA_n_a(r[i + alignOff], src[i + alignOff]);
                    assert(a == r);

                    a = dstInit; r = dstInit;
                    TVPAdditiveAlphaBlend_a_c(a.data() + alignOff, src.data() + alignOff, len);
                    for(int i = 0; i < len; ++i)
                        r[i + alignOff] = TVPAddAlphaBlend_a_a(r[i + alignOff], src[i + alignOff]);
                    assert(a == r);
                }

                // 6) TVPConvertAlphaToAdditiveAlpha_c
                {
                    auto a = src, r = src;
                    TVPConvertAlphaToAdditiveAlpha_c(a.data() + alignOff, len);
                    for(int i = 0; i < len; ++i)
                        r[i + alignOff] = TVPAlphaToAdditiveAlpha(r[i + alignOff]);
                    assert(a == r);
                }

                // 7) Opacity-parameterized tvpgl.cpp kernels
                for(int opa : opas) {
                    auto a = dstInit, r = dstInit;
                    TVPAlphaBlend_do_c(a.data() + alignOff, src.data() + alignOff, len, opa);
                    refBlendDO(r.data() + alignOff, src.data() + alignOff, len, opa);
                    assert(a == r);

                    a = dstInit; r = dstInit;
                    TVPAlphaBlend_o_c(a.data() + alignOff, src.data() + alignOff, len, opa);
                    for(int i = 0; i < len; ++i)
                        r[i + alignOff] = refAlphaBlendOPixel(r[i + alignOff], src[i + alignOff], opa);
                    assert(a == r);

                    a = dstInit; r = dstInit;
                    TVPAlphaBlend_HDA_o_c(a.data() + alignOff, src.data() + alignOff, len, opa);
                    for(int i = 0; i < len; ++i)
                        r[i + alignOff] = refAlphaBlendHDAOPixel(r[i + alignOff], src[i + alignOff], opa);
                    assert(a == r);

                    a = dstInit; r = dstInit;
                    TVPAlphaBlend_ao_c(a.data() + alignOff, src.data() + alignOff, len, opa);
                    for(int i = 0; i < len; ++i)
                        r[i + alignOff] = TVPAddAlphaBlend_a_d_o(r[i + alignOff], src[i + alignOff], opa);
                    assert(a == r);

                    a = dstInit; r = dstInit;
                    TVPAdditiveAlphaBlend_o_c(a.data() + alignOff, src.data() + alignOff, len, opa);
                    for(int i = 0; i < len; ++i)
                        r[i + alignOff] = TVPAddAlphaBlend_n_a_o(r[i + alignOff], src[i + alignOff], opa);
                    assert(a == r);

                    a = dstInit; r = dstInit;
                    TVPAdditiveAlphaBlend_HDA_o_c(a.data() + alignOff, src.data() + alignOff, len, opa);
                    for(int i = 0; i < len; ++i)
                        r[i + alignOff] = TVPAddAlphaBlend_HDA_n_a_o(r[i + alignOff], src[i + alignOff], opa);
                    assert(a == r);

                    a = dstInit; r = dstInit;
                    TVPAdditiveAlphaBlend_ao_c(a.data() + alignOff, src.data() + alignOff, len, opa);
                    for(int i = 0; i < len; ++i)
                        r[i + alignOff] = TVPAddAlphaBlend_a_a_o(r[i + alignOff], src[i + alignOff], opa);
                    assert(a == r);
                }
            }
        }
    }

    // Exhaustive 256 x 256 (sa, da) sweep for TVPAlphaBlend_d_0xA862C8_c and TVPAdditiveAlphaBlend_a_c
    std::vector<tjs_uint32> srcAll(256 * 256);
    std::vector<tjs_uint32> dstAll(256 * 256);
    for(uint32_t sa = 0; sa < 256; ++sa) {
        for(uint32_t da = 0; da < 256; ++da) {
            const size_t idx = sa * 256u + da;
            srcAll[idx] = (sa << 24) | ((xorshift32(rng)) & 0x00ffffffu);
            dstAll[idx] = (da << 24) | ((xorshift32(rng)) & 0x00ffffffu);
        }
    }
    auto dstAllRef = dstAll;
    TVPAlphaBlend_d_0xA862C8_c(dstAll.data(), srcAll.data(), static_cast<tjs_int>(srcAll.size()));
    refBlendD0xA862C8(dstAllRef.data(), srcAll.data(), static_cast<tjs_int>(srcAll.size()));
    assert(dstAll == dstAllRef);

    auto addA = dstAll;
    auto addARef = dstAll;
    TVPAdditiveAlphaBlend_a_c(addA.data(), srcAll.data(), static_cast<tjs_int>(srcAll.size()));
    for(size_t i = 0; i < srcAll.size(); ++i)
        addARef[i] = TVPAddAlphaBlend_a_a(addARef[i], srcAll[i]);
    assert(addA == addARef);
}

static void testBlendFunctionKernels() {
    uint32_t rng = 0x55AA33CCu;
    const int lengths[] = {0, 1, 2, 3, 4, 5, 7, 8, 9, 15, 16, 17, 31, 32, 33, 129};
    const int opas[] = {0, 1, 64, 127, 128, 254, 255};
    tjs_uint32 univTable[256];
    for(int i = 0; i < 256; ++i)
        univTable[i] = static_cast<tjs_uint32>((i * 255) / 255);

    for(int alignOff = 0; alignOff < 2; ++alignOff) {
        for(int len : lengths) {
            std::vector<tjs_uint32> s1(static_cast<size_t>(len) + 4, 0x11223344u);
            std::vector<tjs_uint32> s2(static_cast<size_t>(len) + 4, 0x55667788u);
            std::vector<tjs_uint8> rule(static_cast<size_t>(len) + 4, 0xAAu);
            std::vector<tjs_uint8> glyph65(static_cast<size_t>(len) + 4, 0x00u);
            std::vector<tjs_uint8> glyph256(static_cast<size_t>(len) + 4, 0x00u);
            for(int i = 0; i < len; ++i) {
                s1[i + alignOff] = (i % 7 == 0) ? 0x00000000u : (i % 7 == 1) ? 0xFFFFFFFFu : xorshift32(rng);
                s2[i + alignOff] = (i % 7 == 2) ? 0x00000000u : (i % 7 == 3) ? 0xFFFFFFFFu : xorshift32(rng);
                rule[i + alignOff] = static_cast<tjs_uint8>(xorshift32(rng) & 0xffu);
                // Include runs of 0s to test HDA zero-skip paths.
                if((i / 4) % 3 == 0) {
                    glyph65[i + alignOff] = 0;
                    glyph256[i + alignOff] = 0;
                } else {
                    glyph65[i + alignOff] = static_cast<tjs_uint8>(xorshift32(rng) % 65u);
                    glyph256[i + alignOff] = static_cast<tjs_uint8>(xorshift32(rng) & 0xffu);
                }
            }

            // TVPReverseRGB_c (separate + in-place)
            {
                std::vector<tjs_uint32> a(s1.size(), 0xCAFEBABEu), r = a;
                TVPReverseRGB_c(a.data() + alignOff, s1.data() + alignOff, len);
                for(int i = 0; i < len; ++i)
                    r[i + alignOff] = TVP_REVRGB(s1[i + alignOff]);
                assert(a == r);

                auto ipA = s1, ipR = s1;
                TVPReverseRGB_c(ipA.data() + alignOff, ipA.data() + alignOff, len);
                for(int i = 0; i < len; ++i)
                    ipR[i + alignOff] = TVP_REVRGB(ipR[i + alignOff]);
                assert(ipA == ipR);
            }

            // TVPUnivTransBlend_c, TVPUnivTransBlend_d_c, TVPUnivTransBlend_a_c
            {
                std::vector<tjs_uint32> a(s1.size(), 0xDEADBEEFu), r = a;
                TVPUnivTransBlend_c(a.data() + alignOff, s1.data() + alignOff, s2.data() + alignOff,
                                    rule.data() + alignOff, univTable, len);
                for(int i = 0; i < len; ++i) {
                    const tjs_uint32 opa = univTable[rule[i + alignOff]];
                    const_alpha_blend_functor f(static_cast<tjs_int32>(opa));
                    r[i + alignOff] = f(s1[i + alignOff], s2[i + alignOff]);
                }
                assert(a == r);

                a.assign(s1.size(), 0xDEADBEEFu); r = a;
                TVPUnivTransBlend_d_c(a.data() + alignOff, s1.data() + alignOff, s2.data() + alignOff,
                                      rule.data() + alignOff, univTable, len);
                for(int i = 0; i < len; ++i) {
                    const tjs_uint32 opa = univTable[rule[i + alignOff]];
                    const tjs_uint32 p1 = s1[i + alignOff];
                    const tjs_uint32 p2 = s2[i + alignOff];
                    const tjs_uint32 a1 = p1 >> 24, a2 = p2 >> 24;
                    const tjs_uint32 addr = ((a2 * opa) & 0xff00u) + ((a1 * (256u - opa)) >> 8);
                    const tjs_uint32 alpha = TVPOpacityOnOpacityTable[addr];
                    tjs_uint32 rb = p1 & 0xff00ffu;
                    rb = (rb + ((((p2 & 0xff00ffu) - rb) * alpha) >> 8)) & 0xff00ffu;
                    const tjs_uint32 g1 = p1 & 0xff00u, g2 = p2 & 0xff00u;
                    const tjs_uint32 outA = (a1 + (((a2 - a1) * opa) >> 8)) << 24;
                    r[i + alignOff] = rb | outA | ((g1 + (((g2 - g1) * alpha) >> 8)) & 0xff00u);
                }
                assert(a == r);

                a.assign(s1.size(), 0xDEADBEEFu); r = a;
                TVPUnivTransBlend_a_c(a.data() + alignOff, s1.data() + alignOff, s2.data() + alignOff,
                                      rule.data() + alignOff, univTable, len);
                for(int i = 0; i < len; ++i) {
                    const tjs_int opa = static_cast<tjs_int>(univTable[rule[i + alignOff]]);
                    r[i + alignOff] = TVPBlendARGB(s1[i + alignOff], s2[i + alignOff], opa);
                }
                assert(a == r);
            }

            // TVP_do_gray_scale
            {
                auto a = s1, r = s1;
                TVP_do_gray_scale(a.data() + alignOff, len);
                do_gray_scale_functor gf;
                for(int i = 0; i < len; ++i) r[i + alignOff] = gf(r[i + alignOff]);
                assert(a == r);
            }

            // TVP_color_copy, TVP_alpha_copy, TVP_color_opaque (plus overlap checks!)
            {
                auto a = s1, r = s1;
                TVP_color_copy(a.data() + alignOff, s2.data() + alignOff, len);
                color_copy_functor cf;
                for(int i = 0; i < len; ++i) r[i + alignOff] = cf(r[i + alignOff], s2[i + alignOff]);
                assert(a == r);

                a = s1; r = s1;
                TVP_alpha_copy(a.data() + alignOff, s2.data() + alignOff, len);
                alpha_copy_functor af;
                for(int i = 0; i < len; ++i) r[i + alignOff] = af(r[i + alignOff], s2[i + alignOff]);
                assert(a == r);

                a = s1; r = s1;
                TVP_color_opaque(a.data() + alignOff, s2.data() + alignOff, len);
                color_opaque_functor of;
                for(int i = 0; i < len; ++i) r[i + alignOff] = of(r[i + alignOff], s2[i + alignOff]);
                assert(a == r);

                // Overlapping backward copy (dest = src + 1)
                if(len >= 4) {
                    auto ovA = s1, ovR = s1;
                    TVP_color_copy(ovA.data() + 1, ovA.data(), len - 1);
                    overlap_copy_func_c<color_copy_functor>(ovR.data() + 1, ovR.data(), len - 1);
                    assert(ovA == ovR);

                    ovA = s1; ovR = s1;
                    TVP_alpha_copy(ovA.data() + 1, ovA.data(), len - 1);
                    overlap_copy_func_c<alpha_copy_functor>(ovR.data() + 1, ovR.data(), len - 1);
                    assert(ovA == ovR);
                }
            }

            // TVP_const_color_copy & TVP_const_alpha_copy
            {
                const uint32_t col = xorshift32(rng);
                auto a = s1, r = s1;
                TVP_const_color_copy(a.data() + alignOff, len, col);
                const_color_copy_functor f(col);
                for(int i = 0; i < len; ++i) r[i + alignOff] = f(r[i + alignOff]);
                assert(a == r);

                const uint32_t al = xorshift32(rng) & 0xffu;
                a = s1; r = s1;
                TVP_const_alpha_copy(a.data() + alignOff, len, al);
                const_alpha_copy_functor af(al);
                for(int i = 0; i < len; ++i) r[i + alignOff] = af(r[i + alignOff]);
                assert(a == r);
            }

            // Arithmetic / Photoshop-like core blend modes + HDA
            {
                auto checkPair = [&](void (*fn)(tjs_uint32 *, const tjs_uint32 *, tjs_int), auto functor) {
                    auto a = s1, r = s1;
                    fn(a.data() + alignOff, s2.data() + alignOff, len);
                    for(int i = 0; i < len; ++i) r[i + alignOff] = functor(r[i + alignOff], s2[i + alignOff]);
                    assert(a == r);
                };
                checkPair(TVP_add_blend, add_blend_functor());
                checkPair(TVP_add_blend_HDA, add_blend_HDA_functor());
                checkPair(TVP_sub_blend, sub_blend_functor());
                checkPair(TVP_sub_blend_HDA, sub_blend_HDA_functor());
                checkPair(TVP_mul_blend, mul_blend_functor());
                checkPair(TVP_mul_blend_HDA, mul_blend_HDA_functor());
                checkPair(TVP_darken_blend, darken_blend_functor());
                checkPair(TVP_darken_blend_HDA, darken_blend_HDA_functor());
                checkPair(TVP_lighten_blend, lighten_blend_functor());
                checkPair(TVP_lighten_blend_HDA, lighten_blend_HDA_functor());
                checkPair(TVP_screen_blend, screen_blend_functor());
                checkPair(TVP_screen_blend_HDA, screen_blend_HDA_functor());
                checkPair(TVP_ps_alpha_blend, ps_alpha_blend_functor());
                checkPair(TVP_ps_alpha_blend_HDA, ps_alpha_blend_HDA_functor());
            }

            // Opacity-parameterized const_alpha_blend*, fill_blend, blend_*_o, ps_alpha_blend_*_o, remove_const_opacity, and apply_color_map*
            const uint32_t col = xorshift32(rng);
            for(int opa : opas) {
                // TVP_remove_const_opacity
                {
                    auto a = s1, r = s1;
                    TVP_remove_const_opacity(a.data() + alignOff, len, opa);
                    remove_const_opacity_functor rf(opa);
                    for(int i = 0; i < len; ++i) r[i + alignOff] = rf(r[i + alignOff]);
                    assert(a == r);
                }

                auto checkOpa = [&](void (*fn)(tjs_uint32 *, const tjs_uint32 *, tjs_int, tjs_int), auto functor) {
                    auto a = s1, r = s1;
                    fn(a.data() + alignOff, s2.data() + alignOff, len, opa);
                    for(int i = 0; i < len; ++i) r[i + alignOff] = functor(r[i + alignOff], s2[i + alignOff]);
                    assert(a == r);
                };
                checkOpa(TVP_const_alpha_blend, const_alpha_blend_functor(opa));
                checkOpa(TVP_const_alpha_blend_hda, const_alpha_blend_hda_functor(opa));
                checkOpa(TVP_const_alpha_blend_d, const_alpha_blend_d_functor(opa));
                checkOpa(TVP_const_alpha_blend_a, const_alpha_blend_a_functor(opa));
                checkOpa(TVP_add_blend_o, add_blend_o_functor(opa));
                checkOpa(TVP_add_blend_HDA_o, add_blend_HDA_o_functor(opa));
                checkOpa(TVP_sub_blend_o, sub_blend_o_functor(opa));
                checkOpa(TVP_sub_blend_HDA_o, sub_blend_HDA_o_functor(opa));
                checkOpa(TVP_mul_blend_o, mul_blend_o_functor(opa));
                checkOpa(TVP_mul_blend_HDA_o, mul_blend_HDA_o_functor(opa));
                checkOpa(TVP_darken_blend_o, darken_blend_o_functor(opa));
                checkOpa(TVP_darken_blend_HDA_o, darken_blend_HDA_o_functor(opa));
                checkOpa(TVP_lighten_blend_o, lighten_blend_o_functor(opa));
                checkOpa(TVP_lighten_blend_HDA_o, lighten_blend_HDA_o_functor(opa));
                checkOpa(TVP_screen_blend_o, screen_blend_o_functor(opa));
                checkOpa(TVP_screen_blend_HDA_o, screen_blend_HDA_o_functor(opa));
                checkOpa(TVP_ps_alpha_blend_o, ps_alpha_blend_o_functor(opa));
                checkOpa(TVP_ps_alpha_blend_HDA_o, ps_alpha_blend_HDA_o_functor(opa));

                // SD variants
                {
                    std::vector<tjs_uint32> a(s1.size(), 0xBEEFCAFEu), r = a;
                    TVP_const_alpha_blend_SD(a.data() + alignOff, s1.data() + alignOff, s2.data() + alignOff, len, opa);
                    const_alpha_blend_functor f(opa);
                    for(int i = 0; i < len; ++i) r[i + alignOff] = f(s1[i + alignOff], s2[i + alignOff]);
                    assert(a == r);

                    a.assign(s1.size(), 0xBEEFCAFEu); r = a;
                    TVP_sd_const_alpha_blend_a_SD(a.data() + alignOff, s1.data() + alignOff, s2.data() + alignOff, len, opa);
                    sd_const_alpha_blend_a_functor fa(opa);
                    for(int i = 0; i < len; ++i) r[i + alignOff] = fa(s1[i + alignOff], s2[i + alignOff]);
                    assert(a == r);

                    a.assign(s1.size(), 0xBEEFCAFEu); r = a;
                    TVP_sd_const_alpha_blend_d_SD(a.data() + alignOff, s1.data() + alignOff, s2.data() + alignOff, len, opa);
                    sd_const_alpha_blend_d_functor fd(opa);
                    for(int i = 0; i < len; ++i) r[i + alignOff] = fd(s1[i + alignOff], s2[i + alignOff]);
                    assert(a == r);
                }

                // const_alpha_fill_blend, _d, _a
                {
                    auto a = s1, r = s1;
                    TVP_const_alpha_fill_blend(a.data() + alignOff, len, col, opa);
                    const_alpha_fill_blend_functor f(opa, static_cast<tjs_int32>(col));
                    for(int i = 0; i < len; ++i) r[i + alignOff] = f(r[i + alignOff]);
                    assert(a == r);

                    a = s1; r = s1;
                    TVP_const_alpha_fill_blend_d(a.data() + alignOff, len, col, opa);
                    const_alpha_fill_blend_d_functor fd(opa, static_cast<tjs_int32>(col));
                    for(int i = 0; i < len; ++i) r[i + alignOff] = fd(r[i + alignOff]);
                    assert(a == r);

                    a = s1; r = s1;
                    TVP_const_alpha_fill_blend_a(a.data() + alignOff, len, col, opa);
                    const_alpha_fill_blend_a_functor fa(opa, static_cast<tjs_int32>(col));
                    for(int i = 0; i < len; ++i) r[i + alignOff] = fa(r[i + alignOff]);
                    assert(a == r);
                }

                // apply_color_map65* and apply_color_map* (all 16 variants)
                {
                    auto a = s1, r = s1;
                    TVP_apply_color_map65(a.data() + alignOff, glyph65.data() + alignOff, len, col);
                    apply_color_map65_functor f65(col);
                    for(int i = 0; i < len; ++i) r[i + alignOff] = f65(r[i + alignOff], glyph65[i + alignOff]);
                    assert(a == r);

                    a = s1; r = s1;
                    TVP_apply_color_map65_HDA(a.data() + alignOff, glyph65.data() + alignOff, len, col);
                    apply_color_map65_HDA_functor f65h(col);
                    for(int i = 0; i < len; ++i) r[i + alignOff] = f65h(r[i + alignOff], glyph65[i + alignOff]);
                    assert(a == r);

                    a = s1; r = s1;
                    TVP_apply_color_map65_o(a.data() + alignOff, glyph65.data() + alignOff, len, col, opa);
                    apply_color_map65_o_functor f65o(col, opa);
                    for(int i = 0; i < len; ++i) r[i + alignOff] = f65o(r[i + alignOff], glyph65[i + alignOff]);
                    assert(a == r);

                    a = s1; r = s1;
                    TVP_apply_color_map65_HDA_o(a.data() + alignOff, glyph65.data() + alignOff, len, col, opa);
                    apply_color_map65_HDA_o_functor f65ho(col, opa);
                    for(int i = 0; i < len; ++i) r[i + alignOff] = f65ho(r[i + alignOff], glyph65[i + alignOff]);
                    assert(a == r);

                    a = s1; r = s1;
                    TVP_apply_color_map65_d(a.data() + alignOff, glyph65.data() + alignOff, len, col);
                    apply_color_map65_d_functor f65d(col);
                    for(int i = 0; i < len; ++i) r[i + alignOff] = f65d(r[i + alignOff], glyph65[i + alignOff]);
                    assert(a == r);

                    a = s1; r = s1;
                    TVP_apply_color_map65_a(a.data() + alignOff, glyph65.data() + alignOff, len, col);
                    apply_color_map65_a_functor f65a(col);
                    for(int i = 0; i < len; ++i) r[i + alignOff] = f65a(r[i + alignOff], glyph65[i + alignOff]);
                    assert(a == r);

                    a = s1; r = s1;
                    TVP_apply_color_map65_do(a.data() + alignOff, glyph65.data() + alignOff, len, col, opa);
                    apply_color_map65_do_functor f65do(col, opa);
                    for(int i = 0; i < len; ++i) r[i + alignOff] = f65do(r[i + alignOff], glyph65[i + alignOff]);
                    assert(a == r);

                    a = s1; r = s1;
                    TVP_apply_color_map65_ao(a.data() + alignOff, glyph65.data() + alignOff, len, col, opa);
                    apply_color_map65_ao_functor f65ao(col, opa);
                    for(int i = 0; i < len; ++i) r[i + alignOff] = f65ao(r[i + alignOff], glyph65[i + alignOff]);
                    assert(a == r);

                    a = s1; r = s1;
                    TVP_apply_color_map(a.data() + alignOff, glyph256.data() + alignOff, len, col);
                    apply_color_map_functor f256(col);
                    for(int i = 0; i < len; ++i) r[i + alignOff] = f256(r[i + alignOff], glyph256[i + alignOff]);
                    assert(a == r);

                    a = s1; r = s1;
                    TVP_apply_color_map_HDA(a.data() + alignOff, glyph256.data() + alignOff, len, col);
                    apply_color_map_HDA_functor f256h(col);
                    for(int i = 0; i < len; ++i) r[i + alignOff] = f256h(r[i + alignOff], glyph256[i + alignOff]);
                    assert(a == r);

                    a = s1; r = s1;
                    TVP_apply_color_map_o(a.data() + alignOff, glyph256.data() + alignOff, len, col, opa);
                    apply_color_map_o_functor f256o(col, opa);
                    for(int i = 0; i < len; ++i) r[i + alignOff] = f256o(r[i + alignOff], glyph256[i + alignOff]);
                    assert(a == r);

                    a = s1; r = s1;
                    TVP_apply_color_map_HDA_o(a.data() + alignOff, glyph256.data() + alignOff, len, col, opa);
                    apply_color_map_HDA_o_functor f256ho(col, opa);
                    for(int i = 0; i < len; ++i) r[i + alignOff] = f256ho(r[i + alignOff], glyph256[i + alignOff]);
                    assert(a == r);

                    a = s1; r = s1;
                    TVP_apply_color_map_d(a.data() + alignOff, glyph256.data() + alignOff, len, col);
                    apply_color_map_d_functor f256d(col);
                    for(int i = 0; i < len; ++i) r[i + alignOff] = f256d(r[i + alignOff], glyph256[i + alignOff]);
                    assert(a == r);

                    a = s1; r = s1;
                    TVP_apply_color_map_a(a.data() + alignOff, glyph256.data() + alignOff, len, col);
                    apply_color_map_a_functor f256a(col);
                    for(int i = 0; i < len; ++i) r[i + alignOff] = f256a(r[i + alignOff], glyph256[i + alignOff]);
                    assert(a == r);

                    a = s1; r = s1;
                    TVP_apply_color_map_do(a.data() + alignOff, glyph256.data() + alignOff, len, col, opa);
                    apply_color_map_do_functor f256do(col, opa);
                    for(int i = 0; i < len; ++i) r[i + alignOff] = f256do(r[i + alignOff], glyph256[i + alignOff]);
                    assert(a == r);

                    a = s1; r = s1;
                    TVP_apply_color_map_ao(a.data() + alignOff, glyph256.data() + alignOff, len, col, opa);
                    apply_color_map_ao_functor f256ao(col, opa);
                    for(int i = 0; i < len; ++i) r[i + alignOff] = f256ao(r[i + alignOff], glyph256[i + alignOff]);
                    assert(a == r);
                }
            }
        }
    }

    // Explicit extreme-boundary sweep for apply_color_map65 (max glyph alpha 64)
    // and const_alpha_fill_blend (255*255 uint16 range).
    {
        const tjs_uint32 extremes[] = {0x00000000u, 0xFFFFFFFFu, 0xFF00FF00u, 0x00FF00FFu,
                                       0x80808080u, 0x7F7F7F7Fu, 0xFF010203u, 0x01FEFD00u};
        const tjs_uint8 g65[] = {0, 1, 32, 63, 64, 64, 0, 64};
        for(tjs_uint32 col : extremes) {
            std::vector<tjs_uint32> a(extremes, extremes + 8), r = a;
            TVP_apply_color_map65(a.data(), g65, 8, col);
            apply_color_map65_functor f(col);
            for(int i = 0; i < 8; ++i) r[i] = f(r[i], g65[i]);
            assert(a == r);

            a.assign(extremes, extremes + 8); r = a;
            TVP_apply_color_map65_HDA(a.data(), g65, 8, col);
            apply_color_map65_HDA_functor fh(col);
            for(int i = 0; i < 8; ++i) r[i] = fh(r[i], g65[i]);
            assert(a == r);

            for(int opa : {0, 1, 128, 254, 255}) {
                a.assign(extremes, extremes + 8); r = a;
                TVP_const_alpha_fill_blend(a.data(), 8, col, opa);
                const_alpha_fill_blend_functor ff(opa, static_cast<tjs_int32>(col));
                for(int i = 0; i < 8; ++i) r[i] = ff(r[i]);
                assert(a == r);

                a.assign(extremes, extremes + 8); r = a;
                TVP_const_alpha_fill_blend_d(a.data(), 8, col, opa);
                const_alpha_fill_blend_d_functor ffd(opa, static_cast<tjs_int32>(col));
                for(int i = 0; i < 8; ++i) r[i] = ffd(r[i]);
                assert(a == r);

                a.assign(extremes, extremes + 8); r = a;
                TVP_const_alpha_fill_blend_a(a.data(), 8, col, opa);
                const_alpha_fill_blend_a_functor ffa(opa, static_cast<tjs_int32>(col));
                for(int i = 0; i < 8; ++i) r[i] = ffa(r[i]);
                assert(a == r);
            }
        }

        // Explicit zero-run test for apply_color_map{65,}_d with mixed da==0 and da>0
        const tjs_uint8 zeroRun[8] = {0, 0, 0, 0, 0, 0, 0, 0};
        const tjs_uint32 daMix[8] = {
            0x01112233u, 0xFF445566u, 0x80778899u, 0x02AABBCCu, // all da > 0 (fast-skip)
            0x01112233u, 0x00445566u, 0x80778899u, 0xFF000000u, // lane 1 has da == 0 (must NOT skip!)
        };
        for(tjs_uint32 col : extremes) {
            std::vector<tjs_uint32> a(daMix, daMix + 8), r = a;
            TVP_apply_color_map65_d(a.data(), zeroRun, 8, col);
            apply_color_map65_d_functor f65d(col);
            for(int i = 0; i < 8; ++i) r[i] = f65d(r[i], zeroRun[i]);
            assert(a == r);

            a.assign(daMix, daMix + 8); r = a;
            TVP_apply_color_map_d(a.data(), zeroRun, 8, col);
            apply_color_map_d_functor f256d(col);
            for(int i = 0; i < 8; ++i) r[i] = f256d(r[i], zeroRun[i]);
            assert(a == r);

            a.assign(daMix, daMix + 8); r = a;
            TVP_apply_color_map65_a(a.data(), zeroRun, 8, col);
            apply_color_map65_a_functor f65a(col);
            for(int i = 0; i < 8; ++i) r[i] = f65a(r[i], zeroRun[i]);
            assert(a == r);

            a.assign(daMix, daMix + 8); r = a;
            TVP_apply_color_map_a(a.data(), zeroRun, 8, col);
            apply_color_map_a_functor f256a(col);
            for(int i = 0; i < 8; ++i) r[i] = f256a(r[i], zeroRun[i]);
            assert(a == r);
        }

        // Exhaustive 256 x 256 alpha/opacity sweep for new alpha-bearing kernels
        std::vector<tjs_uint32> dSweep(256), sSweep(256);
        std::vector<tjs_uint8> rSweep(256);
        for(uint32_t i = 0; i < 256; ++i) {
            dSweep[i] = (i << 24) | (xorshift32(rng) & 0x00ffffffu);
            sSweep[i] = ((255u - i) << 24) | (xorshift32(rng) & 0x00ffffffu);
            rSweep[i] = static_cast<tjs_uint8>(i);
        }
        for(int opa = 0; opa < 256; ++opa) {
            auto a = dSweep, r = dSweep;
            TVP_remove_const_opacity(a.data(), 256, opa);
            remove_const_opacity_functor rf(opa);
            for(int i = 0; i < 256; ++i) r[i] = rf(r[i]);
            assert(a == r);

            std::vector<tjs_uint32> sdA(256), sdR(256);
            TVP_sd_const_alpha_blend_d_SD(sdA.data(), dSweep.data(), sSweep.data(), 256, opa);
            sd_const_alpha_blend_d_functor fsd(opa);
            for(int i = 0; i < 256; ++i) sdR[i] = fsd(dSweep[i], sSweep[i]);
            assert(sdA == sdR);

            a = dSweep; r = dSweep;
            TVP_const_alpha_fill_blend_d(a.data(), 256, 0xF1E2D3C4u, opa);
            const_alpha_fill_blend_d_functor ffd(opa, static_cast<tjs_int32>(0xF1E2D3C4u));
            for(int i = 0; i < 256; ++i) r[i] = ffd(r[i]);
            assert(a == r);

            a = dSweep; r = dSweep;
            TVP_const_alpha_fill_blend_a(a.data(), 256, 0xF1E2D3C4u, opa);
            const_alpha_fill_blend_a_functor ffa(opa, static_cast<tjs_int32>(0xF1E2D3C4u));
            for(int i = 0; i < 256; ++i) r[i] = ffa(r[i]);
            assert(a == r);
        }
    }
}

static void testFillArgb() {
    const int lengths[] = {-1, 0, 1, 2, 3, 4, 7, 8, 15, 16, 17, 31, 32, 33, 100};
    const uint32_t values[] = {0u, 0xDEADBEEFu, 0xFF010203u};
    constexpr uint32_t kCanary = 0xCAFEBABEu;
    for(int len : lengths) {
        for(uint32_t val : values) {
            const int allocLen = std::max(0, len);
            std::vector<tjs_uint32> buf(static_cast<size_t>(allocLen) + 4, kCanary);
            TVP_fill_argb(buf.data() + 2, len, val);
            assert(buf[0] == kCanary && buf[1] == kCanary);
            assert(buf[allocLen + 2] == kCanary && buf[allocLen + 3] == kCanary);
            for(int i = 0; i < allocLen; ++i)
                assert(buf[i + 2] == val);
        }
    }
}

static void testSimdResize() {
    uint32_t rng = 0x87654321u;
    struct Case { int sw, sh, dw, dh, sPad, dPad; };
    const Case cases[] = {
        {1, 1, 1, 1, 0, 0},
        {1, 1, 7, 9, 12, 16},
        {7, 9, 1, 1, 8, 4},
        {3, 5, 11, 13, 0, 0},
        {17, 19, 5, 7, 20, 12},
        {16, 16, 16, 16, 4, 8},
        {64, 48, 128, 96, 16, 32},
        {128, 96, 64, 48, 8, 16},
        {1280, 720, 1920, 1080, 0, 0},
        {1920, 1080, 1280, 720, 0, 0},
    };
    constexpr uint8_t kPadCanary = 0xA7;
    for(const auto &c : cases) {
        const int spitch = c.sw * 4 + c.sPad;
        const int dpitch = c.dw * 4 + c.dPad;
        std::vector<uint8_t> src(static_cast<size_t>(spitch) * c.sh, kPadCanary);
        for(int y = 0; y < c.sh; ++y) {
            for(int x = 0; x < c.sw * 4; ++x)
                src[y * spitch + x] = static_cast<uint8_t>(xorshift32(rng) & 0xffu);
        }

        std::vector<uint8_t> dstNear(static_cast<size_t>(dpitch) * c.dh, kPadCanary);
        tvp_simd::ResizeNearestRGBA(src.data(), spitch, c.sw, c.sh, dstNear.data(), dpitch, c.dw, c.dh);
        const double sxScale = static_cast<double>(c.sw) / static_cast<double>(c.dw);
        const double syScale = static_cast<double>(c.sh) / static_cast<double>(c.dh);
        for(int y = 0; y < c.dh; ++y) {
            int sy = static_cast<int>(std::floor(y * syScale));
            sy = std::max(0, std::min(c.sh - 1, sy));
            for(int x = 0; x < c.dw; ++x) {
                int sx = static_cast<int>(std::floor(x * sxScale));
                sx = std::max(0, std::min(c.sw - 1, sx));
                assert(std::memcmp(&dstNear[y * dpitch + x * 4], &src[sy * spitch + sx * 4], 4) == 0);
            }
            for(int p = c.dw * 4; p < dpitch; ++p)
                assert(dstNear[y * dpitch + p] == kPadCanary);
        }

        std::vector<uint8_t> dstLin(static_cast<size_t>(dpitch) * c.dh, kPadCanary);
        tvp_simd::ResizeLinearRGBA(src.data(), spitch, c.sw, c.sh, dstLin.data(), dpitch, c.dw, c.dh);
        const int maxAllowedDiff = (c.sw == c.dw && c.sh == c.dh) ? 0 : 2;
        const int yStep = (c.dh > 200) ? 17 : 1;
        const int xStep = (c.dw > 200) ? 19 : 1;
        for(int y = 0; y < c.dh; y += yStep) {
            double fy = (y + 0.5) * syScale - 0.5;
            int y0 = static_cast<int>(std::floor(fy));
            double wy = fy - y0;
            if(y0 < 0) { y0 = 0; wy = 0.0; }
            int y1 = y0 + 1;
            if(y0 >= c.sh - 1) { y0 = c.sh - 1; y1 = c.sh - 1; wy = 0.0; }
            for(int x = 0; x < c.dw; x += xStep) {
                double fx = (x + 0.5) * sxScale - 0.5;
                int x0 = static_cast<int>(std::floor(fx));
                double wx = fx - x0;
                if(x0 < 0) { x0 = 0; wx = 0.0; }
                int x1 = x0 + 1;
                if(x0 >= c.sw - 1) { x0 = c.sw - 1; x1 = c.sw - 1; wx = 0.0; }
                for(int ch = 0; ch < 4; ++ch) {
                    const double p00 = src[y0 * spitch + x0 * 4 + ch];
                    const double p10 = src[y0 * spitch + x1 * 4 + ch];
                    const double p01 = src[y1 * spitch + x0 * 4 + ch];
                    const double p11 = src[y1 * spitch + x1 * 4 + ch];
                    const double top = p00 * (1.0 - wx) + p10 * wx;
                    const double bot = p01 * (1.0 - wx) + p11 * wx;
                    const int expected = static_cast<int>(std::lround(top * (1.0 - wy) + bot * wy));
                    const int got = dstLin[y * dpitch + x * 4 + ch];
                    assert(std::abs(got - expected) <= maxAllowedDiff);
                }
            }
            for(int p = c.dw * 4; p < dpitch; ++p)
                assert(dstLin[y * dpitch + p] == kPadCanary);
        }

        if(c.dw <= 200) {
            std::vector<uint8_t> solid(static_cast<size_t>(spitch) * c.sh, 0);
            const uint8_t color[4] = {0x12, 0x80, 0xFE, 0xFF};
            for(int y = 0; y < c.sh; ++y)
                for(int x = 0; x < c.sw; ++x)
                    std::memcpy(&solid[y * spitch + x * 4], color, 4);
            std::vector<uint8_t> solidOut(static_cast<size_t>(dpitch) * c.dh, kPadCanary);
            tvp_simd::ResizeLinearRGBA(solid.data(), spitch, c.sw, c.sh, solidOut.data(), dpitch, c.dw, c.dh);
            for(int y = 0; y < c.dh; ++y)
                for(int x = 0; x < c.dw; ++x)
                    assert(std::memcmp(&solidOut[y * dpitch + x * 4], color, 4) == 0);
        }
    }
}

struct tTVPRect {
    tjs_int left, top, right, bottom;
};

struct iTVPBaseBitmap {
    int width, height, pitchBytes;
    std::vector<uint8_t> storage;
    uint8_t *base;
    iTVPBaseBitmap(int w, int h, int pitch)
        : width(w), height(h), pitchBytes(pitch),
          storage(static_cast<size_t>(std::abs(pitch)) * h, 0) {
        base = (pitch >= 0) ? storage.data()
                            : storage.data() + static_cast<size_t>(h - 1) * std::abs(pitch);
    }
    const void *GetScanLine(int y) const {
        return base + static_cast<ptrdiff_t>(y) * pitchBytes;
    }
    int GetPitchBytes() const { return pitchBytes; }
};

struct ResampleParam {
    std::vector<int> start_;
    std::vector<int> length_;
    std::vector<float> weight_;
};

struct ResampleScalarRef {
    ResampleParam paramx_, paramy_;

    void samplingVertical(int y, tjs_uint32 *dstbits, int /*dstheight*/,
                          int srcwidth, const iTVPBaseBitmap *src,
                          const tTVPRect &srcrect, const float *&wstarty) {
        const int top = paramy_.start_[y];
        const int len = paramy_.length_[y];
        const int bottom = top + len;
        const float *weighty = wstarty;
        const tjs_uint32 *srctop =
            (const tjs_uint32 *)src->GetScanLine(top) + srcrect.left;
        tjs_int stride = src->GetPitchBytes() / (int)sizeof(tjs_uint32);
        for(int x = 0; x < srcwidth; x++) {
            weighty = wstarty;
            float color_element[4] = {0.0f, 0.0f, 0.0f, 0.0f};
            const tjs_uint32 *srcp = &srctop[x];
            for(int sy = top; sy < bottom; sy++) {
                const float weight = *weighty++;
                tjs_uint32 color = *srcp;
                color_element[0] += (color & 0xff) * weight;
                color_element[1] += ((color >> 8) & 0xff) * weight;
                color_element[2] += ((color >> 16) & 0xff) * weight;
                color_element[3] += ((color >> 24) & 0xff) * weight;
                srcp += stride;
            }
            tjs_uint32 color = (tjs_uint32)((color_element[0] > 255) ? 255 : (color_element[0] < 0) ? 0 : color_element[0]);
            color += (tjs_uint32)((color_element[1] > 255) ? 255 : (color_element[1] < 0) ? 0 : color_element[1]) << 8;
            color += (tjs_uint32)((color_element[2] > 255) ? 255 : (color_element[2] < 0) ? 0 : color_element[2]) << 16;
            color += (tjs_uint32)((color_element[3] > 255) ? 255 : (color_element[3] < 0) ? 0 : color_element[3]) << 24;
            *dstbits++ = color;
        }
        wstarty = weighty;
    }

    void samplingHorizontal(tjs_uint32 *dstbits, const int offsetx,
                            const int dstwidth, const tjs_uint32 *srcbits) {
        const float *weightx = &paramx_.weight_[0];
        for(int x = 0; x < offsetx; x++)
            weightx += paramx_.length_[x];
        for(int x = offsetx; x < dstwidth; x++) {
            const int left = paramx_.start_[x];
            int right = left + paramx_.length_[x];
            float color_element[4] = {0.0f, 0.0f, 0.0f, 0.0f};
            for(int sx = left; sx < right; sx++) {
                const float weight = *weightx++;
                tjs_uint32 color = srcbits[sx];
                color_element[0] += (color & 0xff) * weight;
                color_element[1] += ((color >> 8) & 0xff) * weight;
                color_element[2] += ((color >> 16) & 0xff) * weight;
                color_element[3] += ((color >> 24) & 0xff) * weight;
            }
            tjs_uint32 color = (tjs_uint32)((color_element[0] > 255) ? 255 : (color_element[0] < 0) ? 0 : color_element[0]);
            color += (tjs_uint32)((color_element[1] > 255) ? 255 : (color_element[1] < 0) ? 0 : color_element[1]) << 8;
            color += (tjs_uint32)((color_element[2] > 255) ? 255 : (color_element[2] < 0) ? 0 : color_element[2]) << 16;
            color += (tjs_uint32)((color_element[3] > 255) ? 255 : (color_element[3] < 0) ? 0 : color_element[3]) << 24;
            *dstbits++ = color;
        }
    }
};

struct ResampleProdUnderTest {
    ResampleParam paramx_, paramy_;
#include "resample_kernels.inc"
};

static void testResampleImage() {
    uint32_t rng = 0x13579BDFu;
    const std::vector<std::vector<float>> weightSets = {
        {1.0f},
        {0.25f, 0.75f},
        {0.2f, 0.5f, 0.3f},
        {-0.2f, 0.6f, 0.8f, -0.2f},
        {-0.1f, 0.25f, 0.5f, 0.25f, 0.1f},
        {-0.35f, 0.1f, 0.9f, 0.7f, -0.2f, -0.15f},
        {-0.1f, 0.05f, 0.2f, 0.4f, 0.3f, 0.1f, 0.05f},
        {-0.08f, 0.04f, 0.12f, 0.42f, 0.42f, 0.12f, 0.04f, -0.08f},
        {-0.05f, 0.02f, 0.08f, 0.2f, 0.5f, 0.2f, 0.08f, 0.02f, -0.05f},
        {-1.5f, 2.8f, -0.5f, 0.2f},
        {0.0f, 0.0f},
    };
    const int widths[] = {0, 1, 2, 3, 4, 5, 7, 8, 9, 15, 16, 17, 63, 64, 65};
    for(int pitchSign : {1, -1}) {
        for(int w : widths) {
            const int srch = 16;
            const int fullW = std::max(w + 5, 12);
            const int pitch = pitchSign * (fullW * 4 + 8);
            iTVPBaseBitmap bmp(fullW, srch, pitch);
            for(int y = 0; y < srch; ++y) {
                auto *row = const_cast<uint32_t *>(reinterpret_cast<const uint32_t *>(bmp.GetScanLine(y)));
                for(int x = 0; x < fullW; ++x) {
                    uint32_t v = xorshift32(rng);
                    if(x % 5 == 0) v = 0xFFFFFFFFu;
                    else if(x % 5 == 1) v = 0x00000000u;
                    row[x] = v;
                }
            }
            for(const auto &ws : weightSets) {
                const int tapLen = static_cast<int>(ws.size());
                tTVPRect srcrect{3, 0, 3 + w, srch};
                ResampleScalarRef ref;
                ResampleProdUnderTest prod;
                ref.paramy_.start_ = prod.paramy_.start_ = {2};
                ref.paramy_.length_ = prod.paramy_.length_ = {tapLen};
                ref.paramy_.weight_ = prod.paramy_.weight_ = ws;

                std::vector<tjs_uint32> outRef(static_cast<size_t>(w) + 4, 0xCAFEBABEu);
                std::vector<tjs_uint32> outProd(static_cast<size_t>(w) + 4, 0xCAFEBABEu);
                const float *wRef = ref.paramy_.weight_.data();
                const float *wProd = prod.paramy_.weight_.data();
                ref.samplingVertical(0, outRef.data() + 2, 1, w, &bmp, srcrect, wRef);
                prod.samplingVertical(0, outProd.data() + 2, 1, w, &bmp, srcrect, wProd);
                assert(wRef - ref.paramy_.weight_.data() == wProd - prod.paramy_.weight_.data());
                assert(outRef == outProd);

                if(w >= tapLen) {
                    const int dstw = 19;
                    ref.paramx_.start_.clear();
                    ref.paramx_.length_.clear();
                    ref.paramx_.weight_.clear();
                    for(int dx = 0; dx < dstw; ++dx) {
                        ref.paramx_.start_.push_back(dx % std::max(1, w - tapLen + 1));
                        ref.paramx_.length_.push_back(tapLen);
                        for(float f : ws) ref.paramx_.weight_.push_back(f);
                    }
                    prod.paramx_ = ref.paramx_;
                    for(int off : {0, 3}) {
                        std::vector<tjs_uint32> hRef(dstw - off + 4, 0xDEADBEEFu);
                        std::vector<tjs_uint32> hProd(dstw - off + 4, 0xDEADBEEFu);
                        ref.samplingHorizontal(hRef.data() + 2, off, dstw, outRef.data() + 2);
                        prod.samplingHorizontal(hProd.data() + 2, off, dstw, outProd.data() + 2);
                        assert(hRef == hProd);
                    }
                }
            }
        }
    }
}

int main() {
    initTables();
    testAlphaBlends();
    testBlendFunctionKernels();
    testFillArgb();
    testSimdResize();
    testResampleImage();
#if defined(__wasm_simd128__)
    std::printf("simd_visual_kernels.test.cpp (wasm_simd128): all assertions passed\n");
#else
    std::printf("simd_visual_kernels.test.cpp (scalar host): all assertions passed\n");
#endif
    return 0;
}
