/*

        TVP2 ( T Visual Presenter 2 )  A script authoring tool
        Copyright (C) 2000-2009 W.Dee <dee@kikyou.info> and
   contributors

        See details of license at "license.txt"


*/
/******************************************************************************/
/**
 * テンプレートベースのGL
 * @note		従来の TVP GL を置き換える
 *****************************************************************************/

#define TVPPS_USE_OVERLAY_TABLE

#include <math.h>
#include <string.h>
#if defined(__wasm_simd128__)
#include <wasm_simd128.h>
#endif

#include "tjsTypes.h"
#include "tvpgl.h"

#include "tjsTypes.h"
#include "tvpgl.h"
// #include "tvpgl_ia32_intf.h"
#include "tvpgl_mathutil.h"

extern "C" {
extern unsigned char TVPDivTable[256 * 256];
extern unsigned char TVPOpacityOnOpacityTable[256 * 256];
extern unsigned char TVPNegativeMulTable[256 * 256];
extern unsigned char TVPOpacityOnOpacityTable65[65 * 256];
extern unsigned char TVPNegativeMulTable65[65 * 256];
extern unsigned char TVPDitherTable_5_6[8][4][2][256];
extern unsigned char TVPDitherTable_676[3][4][4][256];
extern unsigned char TVP252DitherPalette[3][256];
extern tjs_uint32 TVPRecipTable256[256];
extern tjs_uint16 TVPRecipTable256_16[256];
};

#include "blend_functor_c.h"

unsigned char ps_soft_light_table::TABLE[256][256];
unsigned char ps_color_dodge_table::TABLE[256][256];
unsigned char ps_color_burn_table::TABLE[256][256];
#ifdef TVPPS_USE_OVERLAY_TABLE
unsigned char ps_overlay_table::TABLE[256][256];
#endif
// 変換する
template <typename functor>
static inline void convert_func_c(tjs_uint32 *dest, tjs_int len) {
    functor func;
    for(int i = 0; i < len; i++) {
        dest[i] = func(dest[i]);
    }
}
template <typename functor>
static inline void convert_func_c(tjs_uint32 *dest, tjs_int len,
                                  const functor &func) {
    for(int i = 0; i < len; i++) {
        dest[i] = func(dest[i]);
    }
}

// ブレンドしつつコピー
template <typename functor>
static inline void copy_func_c(tjs_uint32 *__restrict dest,
                               const tjs_uint32 *__restrict src, tjs_int len) {
    functor func;
    for(int i = 0; i < len; i++) {
        dest[i] = func(dest[i], src[i]);
    }
}
template <typename functor>
static inline void blend_func_c(tjs_uint32 *__restrict dest,
                                const tjs_uint32 *__restrict src, tjs_int len,
                                const functor &func) {
    for(int i = 0; i < len; i++) {
        dest[i] = func(dest[i], src[i]);
    }
}
// 8bit版
template <typename functor>
static inline void blend_func_c(tjs_uint8 *__restrict dest,
                                const tjs_uint8 *__restrict src, tjs_int len,
                                const functor &func) {
    for(int i = 0; i < len; i++) {
        dest[i] = func(dest[i], src[i]);
    }
}
// src と dest が重複している可能性のあるもの
template <typename functor>
static inline void overlap_blend_func_c(tjs_uint32 *dest, const tjs_uint32 *src,
                                        tjs_int len, const functor &func) {
    const tjs_uint32 *src_end = src + len;
    if(dest > src && dest < src_end) {
        // backward オーバーラップするので後ろからコピー
        len--;
        while(len >= 0) {
            dest[len] = func(dest[len], src[len]);
            len--;
        }
    } else {
        // forward
        blend_func_c<functor>(dest, src, len, func);
    }
}
template <typename functor>
static void overlap_copy_func_c(tjs_uint32 *dest, const tjs_uint32 *src,
                                tjs_int len) {
    functor func;
    overlap_blend_func_c<functor>(dest, src, len, func);
}
// dest = src1 * src2 となっているもの
template <typename functor>
static inline void sd_blend_func_c(tjs_uint32 *__restrict dest,
                                   const tjs_uint32 *__restrict src1,
                                   const tjs_uint32 *__restrict src2,
                                   tjs_int len, const functor &func) {
    for(int i = 0; i < len; i++) {
        dest[i] = func(src1[i], src2[i]);
    }
}
// 主に文字描画時にアルファ値と色を使って描画を行う
template <typename functor>
static inline void apply_color_map_o_func_c(tjs_uint32 *__restrict dest,
                                            const tjs_uint8 *__restrict src,
                                            tjs_int len, tjs_uint32 color,
                                            tjs_int opa) {
    functor func(color, opa);
    for(int i = 0; i < len; i++) {
        dest[i] = func(dest[i], src[i]);
    }
}
template <typename functor>
static inline void apply_color_map_func_c(tjs_uint32 *__restrict dest,
                                          const tjs_uint8 *__restrict src,
                                          tjs_int len, tjs_uint32 color) {
    functor func(color);
    for(int i = 0; i < len; i++) {
        dest[i] = func(dest[i], src[i]);
    }
}

template <typename functor>
static inline void alpha_convert_func_c(tjs_uint32 *__restrict dest,
                                        const tjs_uint8 *__restrict src,
                                        tjs_int len) {
    functor func;
    for(int i = 0; i < len; i++) {
        dest[i] = func(dest[i], src[i]);
    }
}
template <typename functor>
static inline void alpha_convert_func_c(tjs_uint32 *__restrict dest,
                                        const tjs_uint8 *__restrict src,
                                        tjs_int len, const functor &func) {
    for(int i = 0; i < len; i++) {
        dest[i] = func(dest[i], src[i]);
    }
}

#define DEFINE_CONVERT_FUNCTION(FUNC)                                          \
    static void TVP_##FUNC(tjs_uint32 *dest, tjs_int len) {                    \
        convert_func_c<FUNC##_functor>(dest, len);                             \
    }
#define DEFINE_CONVERT_BLEND_FUNCTION(FUNC)                                    \
    static void TVP_##FUNC(tjs_uint32 *dest, tjs_int len, tjs_int opa) {       \
        FUNC##_functor func(opa);                                              \
        convert_func_c<FUNC##_functor>(dest, len, func);                       \
    }
#define DEFINE_ALPHA_COPY_FUNCTION(FUNC)                                       \
    static void TVP_##FUNC(tjs_uint32 *dest, const tjs_uint8 *src,             \
                           tjs_int len) {                                      \
        alpha_convert_func_c<FUNC##_functor>(dest, src, len);                  \
    }
#define DEFINE_ALPHA_BLEND_FUNCTION(FUNC)                                      \
    static void TVP_##FUNC(tjs_uint32 *dest, const tjs_uint8 *src,             \
                           tjs_int len, tjs_int opa) {                         \
        FUNC##_functor func(opa);                                              \
        alpha_convert_func_c(dest, src, len, func);                            \
    }

#define DEFINE_BLEND_FUNCTION_VARIATION(FUNC)                                  \
    static void TVP_##FUNC(tjs_uint32 *dest, const tjs_uint32 *src,            \
                           tjs_int len) {                                      \
        copy_func_c<FUNC##_functor>(dest, src, len);                           \
    }                                                                          \
    static void TVP_##FUNC##_HDA(tjs_uint32 *dest, const tjs_uint32 *src,      \
                                 tjs_int len) {                                \
        copy_func_c<FUNC##_HDA_functor>(dest, src, len);                       \
    }                                                                          \
    static void TVP_##FUNC##_o(tjs_uint32 *dest, const tjs_uint32 *src,        \
                               tjs_int len, tjs_int opa) {                     \
        FUNC##_o_functor func(opa);                                            \
        blend_func_c(dest, src, len, func);                                    \
    }                                                                          \
    static void TVP_##FUNC##_HDA_o(tjs_uint32 *dest, const tjs_uint32 *src,    \
                                   tjs_int len, tjs_int opa) {                 \
        FUNC##_HDA_o_functor func(opa);                                        \
        blend_func_c(dest, src, len, func);                                    \
    }                                                                          \
    static void TVP_##FUNC##_d(tjs_uint32 *dest, const tjs_uint32 *src,        \
                               tjs_int len) {                                  \
        copy_func_c<FUNC##_d_functor>(dest, src, len);                         \
    }                                                                          \
    static void TVP_##FUNC##_a(tjs_uint32 *dest, const tjs_uint32 *src,        \
                               tjs_int len) {                                  \
        copy_func_c<FUNC##_a_functor>(dest, src, len);                         \
    }                                                                          \
    static void TVP_##FUNC##_do(tjs_uint32 *dest, const tjs_uint32 *src,       \
                                tjs_int len, tjs_int opa) {                    \
        FUNC##_do_functor func(opa);                                           \
        blend_func_c(dest, src, len, func);                                    \
    }                                                                          \
    static void TVP_##FUNC##_ao(tjs_uint32 *dest, const tjs_uint32 *src,       \
                                tjs_int len, tjs_int opa) {                    \
        FUNC##_ao_functor func(opa);                                           \
        blend_func_c(dest, src, len, func);                                    \
    }

#define DEFINE_BLEND_FUNCTION_MIN_VARIATION(FUNC)                              \
    static void TVP_##FUNC(tjs_uint32 *dest, const tjs_uint32 *src,            \
                           tjs_int len) {                                      \
        copy_func_c<FUNC##_functor>(dest, src, len);                           \
    }                                                                          \
    static void TVP_##FUNC##_HDA(tjs_uint32 *dest, const tjs_uint32 *src,      \
                                 tjs_int len) {                                \
        copy_func_c<FUNC##_HDA_functor>(dest, src, len);                       \
    }                                                                          \
    static void TVP_##FUNC##_o(tjs_uint32 *dest, const tjs_uint32 *src,        \
                               tjs_int len, tjs_int opa) {                     \
        FUNC##_o_functor func(opa);                                            \
        blend_func_c(dest, src, len, func);                                    \
    }                                                                          \
    static void TVP_##FUNC##_HDA_o(tjs_uint32 *dest, const tjs_uint32 *src,    \
                                   tjs_int len, tjs_int opa) {                 \
        FUNC##_HDA_o_functor func(opa);                                        \
        blend_func_c(dest, src, len, func);                                    \
    }

#define DEFINE_SD_BLEND_FUNCTION(FUNC)                                         \
    static void TVP_##FUNC##_SD(tjs_uint32 *dest, const tjs_uint32 *src1,      \
                                const tjs_uint32 *src2, tjs_int len,           \
                                tjs_int opa) {                                 \
        FUNC##_functor func(opa);                                              \
        sd_blend_func_c(dest, src1, src2, len, func);                          \
    }
#define DEFINE_OVERLAP_COPY(FUNC)                                              \
    static void TVP_##FUNC(tjs_uint32 *dest, const tjs_uint32 *src,            \
                           tjs_int len) {                                      \
        overlap_copy_func_c<FUNC##_functor>(dest, src, len);                   \
    }
#define DEFINE_COPY_FUNCTION(FUNC)                                             \
    static void TVP_##FUNC(tjs_uint32 *dest, const tjs_uint32 *src,            \
                           tjs_int len) {                                      \
        copy_func_c<FUNC##_functor>(dest, src, len);                           \
    }
#define DEFINE_BLEND_FUNCTION(FUNC)                                            \
    static void TVP_##FUNC(tjs_uint32 *dest, const tjs_uint32 *src,            \
                           tjs_int len, tjs_int opa) {                         \
        FUNC##_functor func(opa);                                              \
        blend_func_c(dest, src, len, func);                                    \
    }
#define DEFINE_BLEND8_FUNCTION(FUNC)                                           \
    static void TVP_##FUNC(tjs_uint8 *dest, const tjs_uint8 *src, tjs_int len, \
                           tjs_int opa) {                                      \
        FUNC##_functor func(opa);                                              \
        blend_func_c(dest, src, len, func);                                    \
    }
// 以下2つはダミー
struct premulalpha_blend_d_functor {
    inline tjs_uint32 operator()(tjs_uint32 d, tjs_uint32 s) const { return 0; }
};
struct premulalpha_blend_do_functor {
    inline premulalpha_blend_do_functor(tjs_int opa) {}
    inline tjs_uint32 operator()(tjs_uint32 d, tjs_uint32 s) const { return 0; }
};
// 以下の2つは実装されない
// TVPAdditiveAlphaBlend_d_c
// TVPAdditiveAlphaBlend_do_c

#define DEFINE_COLOR_COPY(FUNC)                                                \
    static void TVP_##FUNC(tjs_uint32 *dest, tjs_int len, tjs_uint32 value) {  \
        FUNC##_functor func(value);                                            \
        const_color_copy(dest, len, func);                                     \
    }

#define DEFINE_COLOR_BLEND(FUNC)                                               \
    static void TVP_##FUNC(tjs_uint32 *dest, tjs_int len, tjs_uint32 value,    \
                           tjs_int opa) {                                      \
        FUNC##_functor func(opa, value);                                       \
        const_color_copy(dest, len, func);                                     \
    }

#define DEFINE_APPLY_FUNCTION_VARIATION(FUNC)                                  \
    static void TVP_##FUNC(tjs_uint32 *dest, const tjs_uint8 *src,             \
                           tjs_int len, tjs_uint32 color) {                    \
        apply_color_map_func_c<FUNC##_functor>(dest, src, len, color);         \
    }                                                                          \
    static void TVP_##FUNC##_HDA(tjs_uint32 *dest, const tjs_uint8 *src,       \
                                 tjs_int len, tjs_uint32 color) {              \
        apply_color_map_func_c<FUNC##_HDA_functor>(dest, src, len, color);     \
    }                                                                          \
    static void TVP_##FUNC##_o(tjs_uint32 *dest, const tjs_uint8 *src,         \
                               tjs_int len, tjs_uint32 color, tjs_int opa) {   \
        apply_color_map_o_func_c<FUNC##_o_functor>(dest, src, len, color,      \
                                                   opa);                       \
    }                                                                          \
    static void TVP_##FUNC##_HDA_o(tjs_uint32 *dest, const tjs_uint8 *src,     \
                                   tjs_int len, tjs_uint32 color,              \
                                   tjs_int opa) {                              \
        apply_color_map_o_func_c<FUNC##_HDA_o_functor>(dest, src, len, color,  \
                                                       opa);                   \
    }                                                                          \
    static void TVP_##FUNC##_d(tjs_uint32 *dest, const tjs_uint8 *src,         \
                               tjs_int len, tjs_uint32 color) {                \
        apply_color_map_func_c<FUNC##_d_functor>(dest, src, len, color);       \
    }                                                                          \
    static void TVP_##FUNC##_a(tjs_uint32 *dest, const tjs_uint8 *src,         \
                               tjs_int len, tjs_uint32 color) {                \
        apply_color_map_func_c<FUNC##_a_functor>(dest, src, len, color);       \
    }                                                                          \
    static void TVP_##FUNC##_do(tjs_uint32 *dest, const tjs_uint8 *src,        \
                                tjs_int len, tjs_uint32 color, tjs_int opa) {  \
        apply_color_map_o_func_c<FUNC##_do_functor>(dest, src, len, color,     \
                                                    opa);                      \
    }                                                                          \
    static void TVP_##FUNC##_ao(tjs_uint32 *dest, const tjs_uint8 *src,        \
                                tjs_int len, tjs_uint32 color, tjs_int opa) {  \
        apply_color_map_o_func_c<FUNC##_ao_functor>(dest, src, len, color,     \
                                                    opa);                      \
    }

static void TVP_remove_const_opacity(tjs_uint32 *dest, tjs_int len,
                                     tjs_int opa) {
    if(len <= 0)
        return;
    tjs_int i = 0;
#if defined(__wasm_simd128__)
    const int16_t strength = static_cast<int16_t>(255 - opa);
    const v128_t vStr = wasm_i16x8_splat(strength);
    const v128_t vAlphaMask =
        wasm_i32x4_splat(static_cast<int32_t>(0xff000000u));
    for(; i + 4 <= len; i += 4) {
        const v128_t dVec = wasm_v128_load(dest + i);
        const v128_t lo =
            wasm_u16x8_shr(wasm_i16x8_mul(wasm_u16x8_extend_low_u8x16(dVec),
                                          vStr),
                           8);
        const v128_t hi =
            wasm_u16x8_shr(wasm_i16x8_mul(wasm_u16x8_extend_high_u8x16(dVec),
                                          vStr),
                           8);
        const v128_t aU8 = wasm_u8x16_narrow_i16x8(lo, hi);
        wasm_v128_store(dest + i, wasm_v128_bitselect(aU8, dVec, vAlphaMask));
    }
#endif
    remove_const_opacity_functor func(opa);
    for(; i < len; ++i) {
        dest[i] = func(dest[i]);
    }
}
DEFINE_ALPHA_COPY_FUNCTION(remove_opacity);
DEFINE_ALPHA_COPY_FUNCTION(remove_opacity65);
DEFINE_ALPHA_BLEND_FUNCTION(remove_opacity_o);
DEFINE_ALPHA_BLEND_FUNCTION(remove_opacity65_o);

static void TVP_color_copy(tjs_uint32 *dest, const tjs_uint32 *src,
                           tjs_int len) {
    if(len <= 0)
        return;
#if defined(__wasm_simd128__)
    if(!(dest > src && dest < src + len)) {
        const v128_t vAlphaMask =
            wasm_i32x4_splat(static_cast<int32_t>(0xff000000u));
        tjs_int i = 0;
        for(; i + 4 <= len; i += 4) {
            const v128_t d = wasm_v128_load(dest + i);
            const v128_t s = wasm_v128_load(src + i);
            wasm_v128_store(dest + i, wasm_v128_bitselect(d, s, vAlphaMask));
        }
        color_copy_functor func;
        for(; i < len; ++i)
            dest[i] = func(dest[i], src[i]);
        return;
    }
#endif
    overlap_copy_func_c<color_copy_functor>(dest, src, len);
}

static void TVP_alpha_copy(tjs_uint32 *dest, const tjs_uint32 *src,
                           tjs_int len) {
    if(len <= 0)
        return;
#if defined(__wasm_simd128__)
    if(!(dest > src && dest < src + len)) {
        const v128_t vAlphaMask =
            wasm_i32x4_splat(static_cast<int32_t>(0xff000000u));
        tjs_int i = 0;
        for(; i + 4 <= len; i += 4) {
            const v128_t d = wasm_v128_load(dest + i);
            const v128_t s = wasm_v128_load(src + i);
            wasm_v128_store(dest + i, wasm_v128_bitselect(s, d, vAlphaMask));
        }
        alpha_copy_functor func;
        for(; i < len; ++i)
            dest[i] = func(dest[i], src[i]);
        return;
    }
#endif
    overlap_copy_func_c<alpha_copy_functor>(dest, src, len);
}

static void TVP_color_opaque(tjs_uint32 *dest, const tjs_uint32 *src,
                             tjs_int len) {
    if(len <= 0)
        return;
    tjs_int i = 0;
#if defined(__wasm_simd128__)
    const v128_t vAlphaMask =
        wasm_i32x4_splat(static_cast<int32_t>(0xff000000u));
    for(; i + 16 <= len; i += 16) {
        wasm_v128_store(dest + i,
                        wasm_v128_or(wasm_v128_load(src + i), vAlphaMask));
        wasm_v128_store(dest + i + 4,
                        wasm_v128_or(wasm_v128_load(src + i + 4), vAlphaMask));
        wasm_v128_store(dest + i + 8,
                        wasm_v128_or(wasm_v128_load(src + i + 8), vAlphaMask));
        wasm_v128_store(dest + i + 12,
                        wasm_v128_or(wasm_v128_load(src + i + 12), vAlphaMask));
    }
    for(; i + 4 <= len; i += 4) {
        wasm_v128_store(dest + i,
                        wasm_v128_or(wasm_v128_load(src + i), vAlphaMask));
    }
#endif
    for(; i < len; ++i) {
        dest[i] = 0xff000000u | src[i];
    }
}

static void TVP_const_alpha_blend(tjs_uint32 *dest, const tjs_uint32 *src,
                                  tjs_int len, tjs_int opa) {
    if(len <= 0)
        return;
    tjs_int i = 0;
#if defined(__wasm_simd128__)
    const v128_t v0x00ff = wasm_i16x8_splat(0x00ff);
    const v128_t vRgbMask = wasm_i32x4_splat(0x00ffffff);
    const int16_t a16 = static_cast<int16_t>(opa);
    const v128_t vOpa = wasm_i16x8_make(a16, a16, a16, 0, a16, a16, a16, 0);
    for(; i + 4 <= len; i += 4) {
        const v128_t dVec = wasm_v128_load(dest + i);
        const v128_t sVec = wasm_v128_load(src + i);
        const v128_t dLo = wasm_u16x8_extend_low_u8x16(dVec);
        const v128_t sLo = wasm_u16x8_extend_low_u8x16(sVec);
        const v128_t resLo = wasm_v128_and(
            wasm_i16x8_add(
                dLo,
                wasm_u16x8_shr(
                    wasm_i16x8_sub(wasm_i16x8_mul(sLo, vOpa),
                                   wasm_i16x8_mul(dLo, vOpa)),
                    8)),
            v0x00ff);
        const v128_t dHi = wasm_u16x8_extend_high_u8x16(dVec);
        const v128_t sHi = wasm_u16x8_extend_high_u8x16(sVec);
        const v128_t resHi = wasm_v128_and(
            wasm_i16x8_add(
                dHi,
                wasm_u16x8_shr(
                    wasm_i16x8_sub(wasm_i16x8_mul(sHi, vOpa),
                                   wasm_i16x8_mul(dHi, vOpa)),
                    8)),
            v0x00ff);
        wasm_v128_store(
            dest + i,
            wasm_v128_and(wasm_u8x16_narrow_i16x8(resLo, resHi), vRgbMask));
    }
#endif
    const_alpha_blend_functor func(opa);
    for(; i < len; ++i) {
        dest[i] = func(dest[i], src[i]);
    }
}

static void TVP_const_alpha_blend_hda(tjs_uint32 *dest, const tjs_uint32 *src,
                                      tjs_int len, tjs_int opa) {
    if(len <= 0)
        return;
    tjs_int i = 0;
#if defined(__wasm_simd128__)
    const v128_t v0x00ff = wasm_i16x8_splat(0x00ff);
    const int16_t a16 = static_cast<int16_t>(opa);
    const v128_t vOpa = wasm_i16x8_make(a16, a16, a16, 0, a16, a16, a16, 0);
    for(; i + 4 <= len; i += 4) {
        const v128_t dVec = wasm_v128_load(dest + i);
        const v128_t sVec = wasm_v128_load(src + i);
        const v128_t dLo = wasm_u16x8_extend_low_u8x16(dVec);
        const v128_t sLo = wasm_u16x8_extend_low_u8x16(sVec);
        const v128_t resLo = wasm_v128_and(
            wasm_i16x8_add(
                dLo,
                wasm_u16x8_shr(
                    wasm_i16x8_sub(wasm_i16x8_mul(sLo, vOpa),
                                   wasm_i16x8_mul(dLo, vOpa)),
                    8)),
            v0x00ff);
        const v128_t dHi = wasm_u16x8_extend_high_u8x16(dVec);
        const v128_t sHi = wasm_u16x8_extend_high_u8x16(sVec);
        const v128_t resHi = wasm_v128_and(
            wasm_i16x8_add(
                dHi,
                wasm_u16x8_shr(
                    wasm_i16x8_sub(wasm_i16x8_mul(sHi, vOpa),
                                   wasm_i16x8_mul(dHi, vOpa)),
                    8)),
            v0x00ff);
        wasm_v128_store(dest + i, wasm_u8x16_narrow_i16x8(resLo, resHi));
    }
#endif
    const_alpha_blend_hda_functor func(opa);
    for(; i < len; ++i) {
        dest[i] = func(dest[i], src[i]);
    }
}

static void TVP_const_alpha_blend_d(tjs_uint32 *dest, const tjs_uint32 *src,
                                    tjs_int len, tjs_int opa) {
    if(len <= 0)
        return;
    tjs_int i = 0;
#if defined(__wasm_simd128__)
    const v128_t v0x00ff = wasm_i16x8_splat(0x00ff);
    const tjs_uint32 opaBase = static_cast<tjs_uint32>(opa) << 8;
    for(; i + 4 <= len; i += 4) {
        const tjs_uint32 addr0 = opaBase + (dest[i] >> 24);
        const tjs_uint32 addr1 = opaBase + (dest[i + 1] >> 24);
        const tjs_uint32 addr2 = opaBase + (dest[i + 2] >> 24);
        const tjs_uint32 addr3 = opaBase + (dest[i + 3] >> 24);
        const uint16_t a0 = TVPOpacityOnOpacityTable[addr0];
        const uint16_t a1 = TVPOpacityOnOpacityTable[addr1];
        const uint16_t a2 = TVPOpacityOnOpacityTable[addr2];
        const uint16_t a3 = TVPOpacityOnOpacityTable[addr3];
        const uint16_t da0 = TVPNegativeMulTable[addr0];
        const uint16_t da1 = TVPNegativeMulTable[addr1];
        const uint16_t da2 = TVPNegativeMulTable[addr2];
        const uint16_t da3 = TVPNegativeMulTable[addr3];
        const v128_t dVec = wasm_v128_load(dest + i);
        const v128_t sVec = wasm_v128_load(src + i);

        const v128_t dLo = wasm_u16x8_extend_low_u8x16(dVec);
        const v128_t sLo = wasm_u16x8_extend_low_u8x16(sVec);
        const v128_t aLo = wasm_i16x8_make(a0, a0, a0, 0, a1, a1, a1, 0);
        v128_t resLo = wasm_v128_and(
            wasm_i16x8_add(
                dLo,
                wasm_u16x8_shr(
                    wasm_i16x8_sub(wasm_i16x8_mul(sLo, aLo),
                                   wasm_i16x8_mul(dLo, aLo)),
                    8)),
            v0x00ff);
        resLo = wasm_i16x8_replace_lane(resLo, 3, da0);
        resLo = wasm_i16x8_replace_lane(resLo, 7, da1);

        const v128_t dHi = wasm_u16x8_extend_high_u8x16(dVec);
        const v128_t sHi = wasm_u16x8_extend_high_u8x16(sVec);
        const v128_t aHi = wasm_i16x8_make(a2, a2, a2, 0, a3, a3, a3, 0);
        v128_t resHi = wasm_v128_and(
            wasm_i16x8_add(
                dHi,
                wasm_u16x8_shr(
                    wasm_i16x8_sub(wasm_i16x8_mul(sHi, aHi),
                                   wasm_i16x8_mul(dHi, aHi)),
                    8)),
            v0x00ff);
        resHi = wasm_i16x8_replace_lane(resHi, 3, da2);
        resHi = wasm_i16x8_replace_lane(resHi, 7, da3);

        wasm_v128_store(dest + i, wasm_u8x16_narrow_i16x8(resLo, resHi));
    }
#endif
    const_alpha_blend_d_functor func(opa);
    for(; i < len; ++i) {
        dest[i] = func(dest[i], src[i]);
    }
}

static void TVP_const_alpha_blend_a(tjs_uint32 *dest, const tjs_uint32 *src,
                                    tjs_int len, tjs_int opa) {
    if(len <= 0)
        return;
    tjs_int i = 0;
#if defined(__wasm_simd128__)
    const int16_t sa16 = static_cast<int16_t>(opa & 0xff);
    const int16_t inv16 = static_cast<int16_t>(sa16 ^ 0xff);
    const v128_t vInv =
        wasm_i16x8_make(inv16, inv16, inv16, 0, inv16, inv16, inv16, 0);
    const v128_t vSa = wasm_i16x8_splat(sa16);
    const v128_t vRgbMask = wasm_i32x4_splat(0x00ffffff);
    const v128_t vAlphaMask =
        wasm_i32x4_splat(static_cast<int32_t>(0xff000000u));
    for(; i + 4 <= len; i += 4) {
        const v128_t dVec = wasm_v128_load(dest + i);
        const v128_t sVec = wasm_v128_load(src + i);
        const v128_t dLo = wasm_u16x8_extend_low_u8x16(dVec);
        const v128_t rLo = wasm_u16x8_shr(wasm_i16x8_mul(dLo, vInv), 8);
        const v128_t sumLo = wasm_i16x8_sub(
            wasm_i16x8_add(dLo, vSa),
            wasm_u16x8_shr(wasm_i16x8_mul(dLo, vSa), 8));
        const v128_t daLo = wasm_i16x8_sub(sumLo, wasm_u16x8_shr(sumLo, 8));

        const v128_t dHi = wasm_u16x8_extend_high_u8x16(dVec);
        const v128_t rHi = wasm_u16x8_shr(wasm_i16x8_mul(dHi, vInv), 8);
        const v128_t sumHi = wasm_i16x8_sub(
            wasm_i16x8_add(dHi, vSa),
            wasm_u16x8_shr(wasm_i16x8_mul(dHi, vSa), 8));
        const v128_t daHi = wasm_i16x8_sub(sumHi, wasm_u16x8_shr(sumHi, 8));

        const v128_t rgb = wasm_u8x16_add_sat(
            wasm_u8x16_narrow_i16x8(rLo, rHi), wasm_v128_and(sVec, vRgbMask));
        const v128_t daU8 = wasm_u8x16_narrow_i16x8(daLo, daHi);
        wasm_v128_store(dest + i, wasm_v128_bitselect(daU8, rgb, vAlphaMask));
    }
#endif
    const_alpha_blend_a_functor func(opa);
    for(; i < len; ++i) {
        dest[i] = func(dest[i], src[i]);
    }
}

static void TVP_const_alpha_blend_SD(tjs_uint32 *dest, const tjs_uint32 *src1,
                                     const tjs_uint32 *src2, tjs_int len,
                                     tjs_int opa) {
    if(len <= 0)
        return;
    tjs_int i = 0;
#if defined(__wasm_simd128__)
    const v128_t v0x00ff = wasm_i16x8_splat(0x00ff);
    const v128_t vRgbMask = wasm_i32x4_splat(0x00ffffff);
    const int16_t a16 = static_cast<int16_t>(opa);
    const v128_t vOpa = wasm_i16x8_make(a16, a16, a16, 0, a16, a16, a16, 0);
    for(; i + 4 <= len; i += 4) {
        const v128_t dVec = wasm_v128_load(src1 + i);
        const v128_t sVec = wasm_v128_load(src2 + i);
        const v128_t dLo = wasm_u16x8_extend_low_u8x16(dVec);
        const v128_t sLo = wasm_u16x8_extend_low_u8x16(sVec);
        const v128_t resLo = wasm_v128_and(
            wasm_i16x8_add(
                dLo,
                wasm_u16x8_shr(
                    wasm_i16x8_sub(wasm_i16x8_mul(sLo, vOpa),
                                   wasm_i16x8_mul(dLo, vOpa)),
                    8)),
            v0x00ff);
        const v128_t dHi = wasm_u16x8_extend_high_u8x16(dVec);
        const v128_t sHi = wasm_u16x8_extend_high_u8x16(sVec);
        const v128_t resHi = wasm_v128_and(
            wasm_i16x8_add(
                dHi,
                wasm_u16x8_shr(
                    wasm_i16x8_sub(wasm_i16x8_mul(sHi, vOpa),
                                   wasm_i16x8_mul(dHi, vOpa)),
                    8)),
            v0x00ff);
        wasm_v128_store(
            dest + i,
            wasm_v128_and(wasm_u8x16_narrow_i16x8(resLo, resHi), vRgbMask));
    }
#endif
    const_alpha_blend_functor func(opa);
    for(; i < len; ++i) {
        dest[i] = func(src1[i], src2[i]);
    }
}

static void TVP_sd_const_alpha_blend_a_SD(tjs_uint32 *dest,
                                          const tjs_uint32 *src1,
                                          const tjs_uint32 *src2, tjs_int len,
                                          tjs_int opa) {
    if(len <= 0)
        return;
    tjs_int i = 0;
#if defined(__wasm_simd128__)
    const v128_t v0x00ff = wasm_i16x8_splat(0x00ff);
    const v128_t vOpa = wasm_i16x8_splat(static_cast<int16_t>(opa));
    for(; i + 4 <= len; i += 4) {
        const v128_t dVec = wasm_v128_load(src1 + i);
        const v128_t sVec = wasm_v128_load(src2 + i);
        const v128_t dLo = wasm_u16x8_extend_low_u8x16(dVec);
        const v128_t sLo = wasm_u16x8_extend_low_u8x16(sVec);
        const v128_t resLo = wasm_v128_and(
            wasm_i16x8_add(
                dLo,
                wasm_u16x8_shr(
                    wasm_i16x8_sub(wasm_i16x8_mul(sLo, vOpa),
                                   wasm_i16x8_mul(dLo, vOpa)),
                    8)),
            v0x00ff);
        const v128_t dHi = wasm_u16x8_extend_high_u8x16(dVec);
        const v128_t sHi = wasm_u16x8_extend_high_u8x16(sVec);
        const v128_t resHi = wasm_v128_and(
            wasm_i16x8_add(
                dHi,
                wasm_u16x8_shr(
                    wasm_i16x8_sub(wasm_i16x8_mul(sHi, vOpa),
                                   wasm_i16x8_mul(dHi, vOpa)),
                    8)),
            v0x00ff);
        wasm_v128_store(dest + i, wasm_u8x16_narrow_i16x8(resLo, resHi));
    }
#endif
    sd_const_alpha_blend_a_functor func(opa);
    for(; i < len; ++i) {
        dest[i] = func(src1[i], src2[i]);
    }
}
static void TVP_sd_const_alpha_blend_d_SD(tjs_uint32 *dest,
                                          const tjs_uint32 *src1,
                                          const tjs_uint32 *src2, tjs_int len,
                                          tjs_int opa) {
    if(len <= 0)
        return;
    tjs_int i = 0;
#if defined(__wasm_simd128__)
    const v128_t v0x00ff = wasm_i16x8_splat(0x00ff);
    const tjs_uint32 opaAdj = static_cast<tjs_uint32>(opa > 127 ? opa + 1 : opa);
    const tjs_uint32 iopaAdj =
        static_cast<tjs_uint32>(opa > 127 ? 255 - opa : 256 - opa);
    const int16_t o16 = static_cast<int16_t>(opaAdj);
    for(; i + 4 <= len; i += 4) {
        const tjs_uint32 a1_0 = src1[i] >> 24, a2_0 = src2[i] >> 24;
        const tjs_uint32 a1_1 = src1[i + 1] >> 24, a2_1 = src2[i + 1] >> 24;
        const tjs_uint32 a1_2 = src1[i + 2] >> 24, a2_2 = src2[i + 2] >> 24;
        const tjs_uint32 a1_3 = src1[i + 3] >> 24, a2_3 = src2[i + 3] >> 24;
        const uint16_t al0 = TVPOpacityOnOpacityTable
            [((a2_0 * opaAdj) & 0xff00u) + ((a1_0 * iopaAdj) >> 8)];
        const uint16_t al1 = TVPOpacityOnOpacityTable
            [((a2_1 * opaAdj) & 0xff00u) + ((a1_1 * iopaAdj) >> 8)];
        const uint16_t al2 = TVPOpacityOnOpacityTable
            [((a2_2 * opaAdj) & 0xff00u) + ((a1_2 * iopaAdj) >> 8)];
        const uint16_t al3 = TVPOpacityOnOpacityTable
            [((a2_3 * opaAdj) & 0xff00u) + ((a1_3 * iopaAdj) >> 8)];
        const v128_t dVec = wasm_v128_load(src1 + i);
        const v128_t sVec = wasm_v128_load(src2 + i);

        const v128_t dLo = wasm_u16x8_extend_low_u8x16(dVec);
        const v128_t sLo = wasm_u16x8_extend_low_u8x16(sVec);
        const v128_t aLo = wasm_i16x8_make(al0, al0, al0, o16, al1, al1, al1, o16);
        const v128_t resLo = wasm_v128_and(
            wasm_i16x8_add(
                dLo,
                wasm_u16x8_shr(
                    wasm_i16x8_sub(wasm_i16x8_mul(sLo, aLo),
                                   wasm_i16x8_mul(dLo, aLo)),
                    8)),
            v0x00ff);

        const v128_t dHi = wasm_u16x8_extend_high_u8x16(dVec);
        const v128_t sHi = wasm_u16x8_extend_high_u8x16(sVec);
        const v128_t aHi = wasm_i16x8_make(al2, al2, al2, o16, al3, al3, al3, o16);
        const v128_t resHi = wasm_v128_and(
            wasm_i16x8_add(
                dHi,
                wasm_u16x8_shr(
                    wasm_i16x8_sub(wasm_i16x8_mul(sHi, aHi),
                                   wasm_i16x8_mul(dHi, aHi)),
                    8)),
            v0x00ff);

        wasm_v128_store(dest + i, wasm_u8x16_narrow_i16x8(resLo, resHi));
    }
#endif
    sd_const_alpha_blend_d_functor func(opa);
    for(; i < len; ++i) {
        dest[i] = func(src1[i], src2[i]);
    }
}

template <int tshift, bool HDA>
static inline void apply_color_map_simd_loop(tjs_uint32 *__restrict dest,
                                             const tjs_uint8 *__restrict src,
                                             tjs_int len, tjs_uint32 color,
                                             tjs_int opa, bool useOpa) {
    if(len <= 0)
        return;
    tjs_int i = 0;
#if defined(__wasm_simd128__)
    const v128_t v0x00ff = wasm_i16x8_splat(0x00ff);
    const v128_t vRgbMask = wasm_i32x4_splat(0x00ffffff);
    const v128_t cVec = wasm_i32x4_splat(static_cast<int32_t>(color));
    const v128_t cLo = wasm_u16x8_extend_low_u8x16(cVec);
    const v128_t cHi = wasm_u16x8_extend_high_u8x16(cVec);
    for(; i + 4 <= len; i += 4) {
        uint16_t a0 = src[i];
        uint16_t a1 = src[i + 1];
        uint16_t a2 = src[i + 2];
        uint16_t a3 = src[i + 3];
        if(HDA && (a0 | a1 | a2 | a3) == 0) {
            continue;
        }
        if(useOpa) {
            a0 = static_cast<uint16_t>((a0 * opa) >> 8);
            a1 = static_cast<uint16_t>((a1 * opa) >> 8);
            a2 = static_cast<uint16_t>((a2 * opa) >> 8);
            a3 = static_cast<uint16_t>((a3 * opa) >> 8);
        }
        const v128_t dVec = wasm_v128_load(dest + i);
        const v128_t dLo = wasm_u16x8_extend_low_u8x16(dVec);
        const v128_t aLo = wasm_i16x8_make(a0, a0, a0, 0, a1, a1, a1, 0);
        const v128_t resLo = wasm_v128_and(
            wasm_i16x8_add(
                dLo,
                wasm_u16x8_shr(
                    wasm_i16x8_sub(wasm_i16x8_mul(cLo, aLo),
                                   wasm_i16x8_mul(dLo, aLo)),
                    tshift)),
            v0x00ff);
        const v128_t dHi = wasm_u16x8_extend_high_u8x16(dVec);
        const v128_t aHi = wasm_i16x8_make(a2, a2, a2, 0, a3, a3, a3, 0);
        const v128_t resHi = wasm_v128_and(
            wasm_i16x8_add(
                dHi,
                wasm_u16x8_shr(
                    wasm_i16x8_sub(wasm_i16x8_mul(cHi, aHi),
                                   wasm_i16x8_mul(dHi, aHi)),
                    tshift)),
            v0x00ff);
        v128_t packed = wasm_u8x16_narrow_i16x8(resLo, resHi);
        if(!HDA) {
            packed = wasm_v128_and(packed, vRgbMask);
        }
        wasm_v128_store(dest + i, packed);
    }
#endif
    const tjs_uint32 c1 = color & 0xff00ffu;
    const tjs_uint32 c2 = color & 0x00ff00u;
    for(; i < len; ++i) {
        tjs_uint32 s =
            useOpa ? static_cast<tjs_uint8>((src[i] * opa) >> 8) : src[i];
        tjs_uint32 d = dest[i];
        tjs_uint32 d1 = d & 0xff00ffu;
        d1 = (d1 + (((c1 - d1) * s) >> tshift)) & 0xff00ffu;
        tjs_uint32 d2 = d & 0x00ff00u;
        tjs_uint32 out = d1 | ((d2 + (((c2 - d2) * s) >> tshift)) & 0x00ff00u);
        if(HDA) {
            out |= (d & 0xff000000u);
        }
        dest[i] = out;
    }
}

template <bool is65>
static inline void apply_color_map_d_simd_loop(tjs_uint32 *__restrict dest,
                                               const tjs_uint8 *__restrict src,
                                               tjs_int len, tjs_uint32 color,
                                               tjs_int opa, bool useOpa) {
    if(len <= 0)
        return;
    const unsigned char *oppTab =
        is65 ? TVPOpacityOnOpacityTable65 : TVPOpacityOnOpacityTable;
    const unsigned char *negTab =
        is65 ? TVPNegativeMulTable65 : TVPNegativeMulTable;
    tjs_int i = 0;
#if defined(__wasm_simd128__)
    const v128_t v0x00ff = wasm_i16x8_splat(0x00ff);
    const v128_t cVec = wasm_i32x4_splat(static_cast<int32_t>(color));
    const v128_t cLo = wasm_u16x8_extend_low_u8x16(cVec);
    const v128_t cHi = wasm_u16x8_extend_high_u8x16(cVec);
    for(; i + 4 <= len; i += 4) {
        tjs_uint32 s0 = src[i];
        tjs_uint32 s1 = src[i + 1];
        tjs_uint32 s2 = src[i + 2];
        tjs_uint32 s3 = src[i + 3];
        if(useOpa) {
            s0 = (s0 * opa) >> 8;
            s1 = (s1 * opa) >> 8;
            s2 = (s2 * opa) >> 8;
            s3 = (s3 * opa) >> 8;
        }
        const v128_t dVec = wasm_v128_load(dest + i);
        if((s0 | s1 | s2 | s3) == 0) {
            const v128_t dAlphas = wasm_i8x16_shuffle(
                dVec, dVec, 3, 7, 11, 15, 3, 7, 11, 15, 3, 7, 11, 15, 3, 7, 11,
                15);
            // When s == 0 and da > 0, oppTab[da] == 0 and negTab[da] == da.
            if(wasm_i8x16_all_true(dAlphas)) {
                continue;
            }
        }
        const tjs_uint32 addr0 = (s0 << 8) + (dest[i] >> 24);
        const tjs_uint32 addr1 = (s1 << 8) + (dest[i + 1] >> 24);
        const tjs_uint32 addr2 = (s2 << 8) + (dest[i + 2] >> 24);
        const tjs_uint32 addr3 = (s3 << 8) + (dest[i + 3] >> 24);
        const uint16_t a0 = oppTab[addr0];
        const uint16_t a1 = oppTab[addr1];
        const uint16_t a2 = oppTab[addr2];
        const uint16_t a3 = oppTab[addr3];
        const uint16_t da0 = negTab[addr0];
        const uint16_t da1 = negTab[addr1];
        const uint16_t da2 = negTab[addr2];
        const uint16_t da3 = negTab[addr3];

        const v128_t dLo = wasm_u16x8_extend_low_u8x16(dVec);
        const v128_t aLo = wasm_i16x8_make(a0, a0, a0, 0, a1, a1, a1, 0);
        v128_t resLo = wasm_v128_and(
            wasm_i16x8_add(
                dLo,
                wasm_u16x8_shr(
                    wasm_i16x8_sub(wasm_i16x8_mul(cLo, aLo),
                                   wasm_i16x8_mul(dLo, aLo)),
                    8)),
            v0x00ff);
        resLo = wasm_i16x8_replace_lane(resLo, 3, da0);
        resLo = wasm_i16x8_replace_lane(resLo, 7, da1);

        const v128_t dHi = wasm_u16x8_extend_high_u8x16(dVec);
        const v128_t aHi = wasm_i16x8_make(a2, a2, a2, 0, a3, a3, a3, 0);
        v128_t resHi = wasm_v128_and(
            wasm_i16x8_add(
                dHi,
                wasm_u16x8_shr(
                    wasm_i16x8_sub(wasm_i16x8_mul(cHi, aHi),
                                   wasm_i16x8_mul(dHi, aHi)),
                    8)),
            v0x00ff);
        resHi = wasm_i16x8_replace_lane(resHi, 3, da2);
        resHi = wasm_i16x8_replace_lane(resHi, 7, da3);

        wasm_v128_store(dest + i, wasm_u8x16_narrow_i16x8(resLo, resHi));
    }
#endif
    const tjs_uint32 c1 = color & 0xff00ffu;
    const tjs_uint32 c2 = color & 0x00ff00u;
    for(; i < len; ++i) {
        const tjs_uint32 s =
            useOpa ? static_cast<tjs_uint8>((src[i] * opa) >> 8) : src[i];
        const tjs_uint32 d = dest[i];
        const tjs_uint32 addr = (s << 8) + (d >> 24);
        const tjs_uint32 destalpha = static_cast<tjs_uint32>(negTab[addr]) << 24;
        const tjs_uint32 sopa = oppTab[addr];
        tjs_uint32 d1 = d & 0xff00ffu;
        d1 = (d1 + (((c1 - d1) * sopa) >> 8)) & 0xff00ffu;
        const tjs_uint32 d2 = d & 0x00ff00u;
        dest[i] = d1 + ((d2 + (((c2 - d2) * sopa) >> 8)) & 0x00ff00u) + destalpha;
    }
}

template <int tshift>
static inline void apply_color_map_a_simd_loop(tjs_uint32 *__restrict dest,
                                               const tjs_uint8 *__restrict src,
                                               tjs_int len, tjs_uint32 color,
                                               tjs_int opa, bool useOpa) {
    if(len <= 0)
        return;
    tjs_int i = 0;
#if defined(__wasm_simd128__)
    const v128_t vRgbMask = wasm_i32x4_splat(0x00ffffff);
    const v128_t vAlphaMask =
        wasm_i32x4_splat(static_cast<int32_t>(0xff000000u));
    const v128_t cVec =
        wasm_i32x4_splat(static_cast<int32_t>(color & 0x00ffffffu));
    const v128_t cLo = wasm_u16x8_extend_low_u8x16(cVec);
    const v128_t cHi = wasm_u16x8_extend_high_u8x16(cVec);
    for(; i + 4 <= len; i += 4) {
        uint16_t s0 = src[i];
        uint16_t s1 = src[i + 1];
        uint16_t s2 = src[i + 2];
        uint16_t s3 = src[i + 3];
        if(useOpa) {
            s0 = static_cast<uint16_t>((s0 * opa) >> 8);
            s1 = static_cast<uint16_t>((s1 * opa) >> 8);
            s2 = static_cast<uint16_t>((s2 * opa) >> 8);
            s3 = static_cast<uint16_t>((s3 * opa) >> 8);
        }
        uint16_t sa0 = static_cast<uint16_t>(s0 << (8 - tshift));
        sa0 = static_cast<uint16_t>(sa0 - (sa0 >> 8));
        uint16_t sa1 = static_cast<uint16_t>(s1 << (8 - tshift));
        sa1 = static_cast<uint16_t>(sa1 - (sa1 >> 8));
        uint16_t sa2 = static_cast<uint16_t>(s2 << (8 - tshift));
        sa2 = static_cast<uint16_t>(sa2 - (sa2 >> 8));
        uint16_t sa3 = static_cast<uint16_t>(s3 << (8 - tshift));
        sa3 = static_cast<uint16_t>(sa3 - (sa3 >> 8));
        const uint16_t inv0 = static_cast<uint16_t>(sa0 ^ 0xffu);
        const uint16_t inv1 = static_cast<uint16_t>(sa1 ^ 0xffu);
        const uint16_t inv2 = static_cast<uint16_t>(sa2 ^ 0xffu);
        const uint16_t inv3 = static_cast<uint16_t>(sa3 ^ 0xffu);

        const v128_t dVec = wasm_v128_load(dest + i);
        const v128_t dLo = wasm_u16x8_extend_low_u8x16(dVec);
        const v128_t sLo = wasm_i16x8_make(s0, s0, s0, 0, s1, s1, s1, 0);
        const v128_t invLo = wasm_i16x8_make(inv0, inv0, inv0, 0, inv1, inv1, inv1, 0);
        const v128_t saLo = wasm_i16x8_make(0, 0, 0, sa0, 0, 0, 0, sa1);
        const v128_t cScaledLo = wasm_u16x8_shr(wasm_i16x8_mul(cLo, sLo), tshift);
        const v128_t dScaledLo = wasm_u16x8_shr(wasm_i16x8_mul(dLo, invLo), 8);
        const v128_t sumLo = wasm_i16x8_sub(
            wasm_i16x8_add(dLo, saLo),
            wasm_u16x8_shr(wasm_i16x8_mul(dLo, saLo), 8));
        const v128_t daLo = wasm_i16x8_sub(sumLo, wasm_u16x8_shr(sumLo, 8));

        const v128_t dHi = wasm_u16x8_extend_high_u8x16(dVec);
        const v128_t sHi = wasm_i16x8_make(s2, s2, s2, 0, s3, s3, s3, 0);
        const v128_t invHi = wasm_i16x8_make(inv2, inv2, inv2, 0, inv3, inv3, inv3, 0);
        const v128_t saHi = wasm_i16x8_make(0, 0, 0, sa2, 0, 0, 0, sa3);
        const v128_t cScaledHi = wasm_u16x8_shr(wasm_i16x8_mul(cHi, sHi), tshift);
        const v128_t dScaledHi = wasm_u16x8_shr(wasm_i16x8_mul(dHi, invHi), 8);
        const v128_t sumHi = wasm_i16x8_sub(
            wasm_i16x8_add(dHi, saHi),
            wasm_u16x8_shr(wasm_i16x8_mul(dHi, saHi), 8));
        const v128_t daHi = wasm_i16x8_sub(sumHi, wasm_u16x8_shr(sumHi, 8));

        const v128_t rgb = wasm_u8x16_add_sat(
            wasm_v128_and(wasm_u8x16_narrow_i16x8(dScaledLo, dScaledHi),
                          vRgbMask),
            wasm_v128_and(wasm_u8x16_narrow_i16x8(cScaledLo, cScaledHi),
                          vRgbMask));
        const v128_t daU8 = wasm_u8x16_narrow_i16x8(daLo, daHi);
        wasm_v128_store(dest + i, wasm_v128_bitselect(daU8, rgb, vAlphaMask));
    }
#endif
    apply_color_map_xx_a_functor<tshift> func(color);
    for(; i < len; ++i) {
        const tjs_uint8 s =
            useOpa ? static_cast<tjs_uint8>((src[i] * opa) >> 8) : src[i];
        dest[i] = func(dest[i], s);
    }
}

static void TVP_apply_color_map65(tjs_uint32 *dest, const tjs_uint8 *src,
                                  tjs_int len, tjs_uint32 color) {
    apply_color_map_simd_loop<6, false>(dest, src, len, color, 255, false);
}
static void TVP_apply_color_map65_HDA(tjs_uint32 *dest, const tjs_uint8 *src,
                                      tjs_int len, tjs_uint32 color) {
    apply_color_map_simd_loop<6, true>(dest, src, len, color, 255, false);
}
static void TVP_apply_color_map65_o(tjs_uint32 *dest, const tjs_uint8 *src,
                                    tjs_int len, tjs_uint32 color,
                                    tjs_int opa) {
    apply_color_map_simd_loop<6, false>(dest, src, len, color, opa, true);
}
static void TVP_apply_color_map65_HDA_o(tjs_uint32 *dest, const tjs_uint8 *src,
                                        tjs_int len, tjs_uint32 color,
                                        tjs_int opa) {
    apply_color_map_simd_loop<6, true>(dest, src, len, color, opa, true);
}
static void TVP_apply_color_map65_d(tjs_uint32 *dest, const tjs_uint8 *src,
                                    tjs_int len, tjs_uint32 color) {
    apply_color_map_d_simd_loop<true>(dest, src, len, color, 255, false);
}
static void TVP_apply_color_map65_a(tjs_uint32 *dest, const tjs_uint8 *src,
                                    tjs_int len, tjs_uint32 color) {
    apply_color_map_a_simd_loop<6>(dest, src, len, color, 255, false);
}
static void TVP_apply_color_map65_do(tjs_uint32 *dest, const tjs_uint8 *src,
                                     tjs_int len, tjs_uint32 color,
                                     tjs_int opa) {
    apply_color_map_d_simd_loop<true>(dest, src, len, color, opa, true);
}
static void TVP_apply_color_map65_ao(tjs_uint32 *dest, const tjs_uint8 *src,
                                     tjs_int len, tjs_uint32 color,
                                     tjs_int opa) {
    apply_color_map_a_simd_loop<6>(dest, src, len, color, opa, true);
}

static void TVP_apply_color_map(tjs_uint32 *dest, const tjs_uint8 *src,
                                tjs_int len, tjs_uint32 color) {
    apply_color_map_simd_loop<8, false>(dest, src, len, color, 255, false);
}
static void TVP_apply_color_map_HDA(tjs_uint32 *dest, const tjs_uint8 *src,
                                    tjs_int len, tjs_uint32 color) {
    apply_color_map_simd_loop<8, true>(dest, src, len, color, 255, false);
}
static void TVP_apply_color_map_o(tjs_uint32 *dest, const tjs_uint8 *src,
                                  tjs_int len, tjs_uint32 color, tjs_int opa) {
    apply_color_map_simd_loop<8, false>(dest, src, len, color, opa, true);
}
static void TVP_apply_color_map_HDA_o(tjs_uint32 *dest, const tjs_uint8 *src,
                                      tjs_int len, tjs_uint32 color,
                                      tjs_int opa) {
    apply_color_map_simd_loop<8, true>(dest, src, len, color, opa, true);
}
static void TVP_apply_color_map_d(tjs_uint32 *dest, const tjs_uint8 *src,
                                  tjs_int len, tjs_uint32 color) {
    apply_color_map_d_simd_loop<false>(dest, src, len, color, 255, false);
}
static void TVP_apply_color_map_a(tjs_uint32 *dest, const tjs_uint8 *src,
                                  tjs_int len, tjs_uint32 color) {
    apply_color_map_a_simd_loop<8>(dest, src, len, color, 255, false);
}
static void TVP_apply_color_map_do(tjs_uint32 *dest, const tjs_uint8 *src,
                                   tjs_int len, tjs_uint32 color, tjs_int opa) {
    apply_color_map_d_simd_loop<false>(dest, src, len, color, opa, true);
}
static void TVP_apply_color_map_ao(tjs_uint32 *dest, const tjs_uint8 *src,
                                   tjs_int len, tjs_uint32 color, tjs_int opa) {
    apply_color_map_a_simd_loop<8>(dest, src, len, color, opa, true);
}

DEFINE_BLEND8_FUNCTION(ch_blur_mul_copy65);
DEFINE_BLEND8_FUNCTION(ch_blur_mul_copy);
DEFINE_BLEND8_FUNCTION(ch_blur_add_mul_copy65);
DEFINE_BLEND8_FUNCTION(ch_blur_add_mul_copy);

static void TVP_fill_argb(tjs_uint32 *dest, tjs_int len, tjs_uint32 value) {
    if(len <= 0)
        return;
    if(value == 0) {
        memset(dest, 0, static_cast<size_t>(len) * sizeof(tjs_uint32));
        return;
    }
    tjs_int i = 0;
#if defined(__wasm_simd128__)
    const v128_t v = wasm_i32x4_splat(static_cast<int32_t>(value));
    for(; i + 16 <= len; i += 16) {
        wasm_v128_store(dest + i, v);
        wasm_v128_store(dest + i + 4, v);
        wasm_v128_store(dest + i + 8, v);
        wasm_v128_store(dest + i + 12, v);
    }
    for(; i + 4 <= len; i += 4) {
        wasm_v128_store(dest + i, v);
    }
#endif
    for(; i < len; ++i) {
        dest[i] = value;
    }
}

static void TVP_const_color_copy(tjs_uint32 *dest, tjs_int len,
                                 tjs_uint32 value) {
    if(len <= 0)
        return;
    const tjs_uint32 rgb = value & 0x00ffffffu;
    tjs_int i = 0;
#if defined(__wasm_simd128__)
    const v128_t vAlphaMask =
        wasm_i32x4_splat(static_cast<int32_t>(0xff000000u));
    const v128_t vRgb = wasm_i32x4_splat(static_cast<int32_t>(rgb));
    for(; i + 4 <= len; i += 4) {
        const v128_t d = wasm_v128_load(dest + i);
        wasm_v128_store(dest + i, wasm_v128_bitselect(d, vRgb, vAlphaMask));
    }
#endif
    for(; i < len; ++i) {
        dest[i] = (dest[i] & 0xff000000u) + rgb;
    }
}

static void TVP_const_alpha_copy(tjs_uint32 *dest, tjs_int len,
                                 tjs_uint32 value) {
    if(len <= 0)
        return;
    const tjs_uint32 alpha = value << 24;
    tjs_int i = 0;
#if defined(__wasm_simd128__)
    const v128_t vAlphaMask =
        wasm_i32x4_splat(static_cast<int32_t>(0xff000000u));
    const v128_t vAlpha = wasm_i32x4_splat(static_cast<int32_t>(alpha));
    for(; i + 4 <= len; i += 4) {
        const v128_t d = wasm_v128_load(dest + i);
        wasm_v128_store(dest + i, wasm_v128_bitselect(vAlpha, d, vAlphaMask));
    }
#endif
    for(; i < len; ++i) {
        dest[i] = (dest[i] & 0x00ffffffu) + alpha;
    }
}

static void TVP_const_alpha_fill_blend(tjs_uint32 *dest, tjs_int len,
                                       tjs_uint32 value, tjs_int opa) {
    if(len <= 0)
        return;
    tjs_int i = 0;
#if defined(__wasm_simd128__)
    const int16_t inv = static_cast<int16_t>(255 - opa);
    const v128_t vInv = wasm_i16x8_make(inv, inv, inv, 256, inv, inv, inv, 256);
    const uint16_t cb = static_cast<uint16_t>((value & 0xffu) * opa);
    const uint16_t cg = static_cast<uint16_t>(((value >> 8) & 0xffu) * opa);
    const uint16_t cr = static_cast<uint16_t>(((value >> 16) & 0xffu) * opa);
    const v128_t vCol = wasm_u16x8_make(cb, cg, cr, 0, cb, cg, cr, 0);
    for(; i + 4 <= len; i += 4) {
        const v128_t dVec = wasm_v128_load(dest + i);
        const v128_t dLo = wasm_u16x8_extend_low_u8x16(dVec);
        const v128_t rLo =
            wasm_u16x8_shr(wasm_i16x8_add(wasm_i16x8_mul(dLo, vInv), vCol), 8);
        const v128_t dHi = wasm_u16x8_extend_high_u8x16(dVec);
        const v128_t rHi =
            wasm_u16x8_shr(wasm_i16x8_add(wasm_i16x8_mul(dHi, vInv), vCol), 8);
        wasm_v128_store(dest + i, wasm_u8x16_narrow_i16x8(rLo, rHi));
    }
#endif
    const_alpha_fill_blend_functor func(opa, value);
    for(; i < len; ++i) {
        dest[i] = func(dest[i]);
    }
}
static void TVP_const_alpha_fill_blend_d(tjs_uint32 *dest, tjs_int len,
                                         tjs_uint32 value, tjs_int opa) {
    if(len <= 0)
        return;
    tjs_int i = 0;
#if defined(__wasm_simd128__)
    const v128_t v0x00ff = wasm_i16x8_splat(0x00ff);
    const v128_t cVec = wasm_i32x4_splat(static_cast<int32_t>(value));
    const v128_t cLo = wasm_u16x8_extend_low_u8x16(cVec);
    const v128_t cHi = wasm_u16x8_extend_high_u8x16(cVec);
    const tjs_uint32 opaBase = static_cast<tjs_uint32>(opa) << 8;
    const tjs_uint32 invOpa = static_cast<tjs_uint32>(255 - opa);
    for(; i + 4 <= len; i += 4) {
        const tjs_uint32 d0a = dest[i] >> 24;
        const tjs_uint32 d1a = dest[i + 1] >> 24;
        const tjs_uint32 d2a = dest[i + 2] >> 24;
        const tjs_uint32 d3a = dest[i + 3] >> 24;
        const uint16_t a0 = TVPOpacityOnOpacityTable[opaBase + d0a];
        const uint16_t a1 = TVPOpacityOnOpacityTable[opaBase + d1a];
        const uint16_t a2 = TVPOpacityOnOpacityTable[opaBase + d2a];
        const uint16_t a3 = TVPOpacityOnOpacityTable[opaBase + d3a];
        const uint16_t da0 =
            static_cast<uint16_t>(255u - (((255u - d0a) * invOpa) >> 8));
        const uint16_t da1 =
            static_cast<uint16_t>(255u - (((255u - d1a) * invOpa) >> 8));
        const uint16_t da2 =
            static_cast<uint16_t>(255u - (((255u - d2a) * invOpa) >> 8));
        const uint16_t da3 =
            static_cast<uint16_t>(255u - (((255u - d3a) * invOpa) >> 8));

        const v128_t dVec = wasm_v128_load(dest + i);
        const v128_t dLo = wasm_u16x8_extend_low_u8x16(dVec);
        const v128_t aLo = wasm_i16x8_make(a0, a0, a0, 0, a1, a1, a1, 0);
        v128_t resLo = wasm_v128_and(
            wasm_i16x8_add(
                dLo,
                wasm_u16x8_shr(
                    wasm_i16x8_sub(wasm_i16x8_mul(cLo, aLo),
                                   wasm_i16x8_mul(dLo, aLo)),
                    8)),
            v0x00ff);
        resLo = wasm_i16x8_replace_lane(resLo, 3, da0);
        resLo = wasm_i16x8_replace_lane(resLo, 7, da1);

        const v128_t dHi = wasm_u16x8_extend_high_u8x16(dVec);
        const v128_t aHi = wasm_i16x8_make(a2, a2, a2, 0, a3, a3, a3, 0);
        v128_t resHi = wasm_v128_and(
            wasm_i16x8_add(
                dHi,
                wasm_u16x8_shr(
                    wasm_i16x8_sub(wasm_i16x8_mul(cHi, aHi),
                                   wasm_i16x8_mul(dHi, aHi)),
                    8)),
            v0x00ff);
        resHi = wasm_i16x8_replace_lane(resHi, 3, da2);
        resHi = wasm_i16x8_replace_lane(resHi, 7, da3);

        wasm_v128_store(dest + i, wasm_u8x16_narrow_i16x8(resLo, resHi));
    }
#endif
    const_alpha_fill_blend_d_functor func(opa, static_cast<tjs_int32>(value));
    for(; i < len; ++i) {
        dest[i] = func(dest[i]);
    }
}

static void TVP_const_alpha_fill_blend_a(tjs_uint32 *dest, tjs_int len,
                                         tjs_uint32 value, tjs_int opa) {
    if(len <= 0)
        return;
    tjs_int i = 0;
#if defined(__wasm_simd128__)
    const tjs_uint32 premulCol =
        (((((value & 0x00ff00u) * opa) & 0x00ff0000u) +
          (((value & 0xff00ffu) * opa) & 0xff00ff00u)) >>
         8) &
        0x00ffffffu;
    const v128_t vCol = wasm_i32x4_splat(static_cast<int32_t>(premulCol));
    const int16_t sa16 = static_cast<int16_t>(opa);
    const int16_t inv16 = static_cast<int16_t>(opa ^ 0xff);
    const v128_t vInv =
        wasm_i16x8_make(inv16, inv16, inv16, 0, inv16, inv16, inv16, 0);
    const v128_t vSa = wasm_i16x8_splat(sa16);
    const v128_t vAlphaMask =
        wasm_i32x4_splat(static_cast<int32_t>(0xff000000u));
    for(; i + 4 <= len; i += 4) {
        const v128_t dVec = wasm_v128_load(dest + i);
        const v128_t dLo = wasm_u16x8_extend_low_u8x16(dVec);
        const v128_t rLo = wasm_u16x8_shr(wasm_i16x8_mul(dLo, vInv), 8);
        const v128_t sumLo = wasm_i16x8_sub(
            wasm_i16x8_add(dLo, vSa),
            wasm_u16x8_shr(wasm_i16x8_mul(dLo, vSa), 8));
        const v128_t daLo = wasm_i16x8_sub(sumLo, wasm_u16x8_shr(sumLo, 8));

        const v128_t dHi = wasm_u16x8_extend_high_u8x16(dVec);
        const v128_t rHi = wasm_u16x8_shr(wasm_i16x8_mul(dHi, vInv), 8);
        const v128_t sumHi = wasm_i16x8_sub(
            wasm_i16x8_add(dHi, vSa),
            wasm_u16x8_shr(wasm_i16x8_mul(dHi, vSa), 8));
        const v128_t daHi = wasm_i16x8_sub(sumHi, wasm_u16x8_shr(sumHi, 8));

        const v128_t rgb =
            wasm_u8x16_add_sat(wasm_u8x16_narrow_i16x8(rLo, rHi), vCol);
        const v128_t daU8 = wasm_u8x16_narrow_i16x8(daLo, daHi);
        wasm_v128_store(dest + i, wasm_v128_bitselect(daU8, rgb, vAlphaMask));
    }
#endif
    const_alpha_fill_blend_a_functor func(opa, static_cast<tjs_int32>(value));
    for(; i < len; ++i) {
        dest[i] = func(dest[i]);
    }
}

DEFINE_BLEND_FUNCTION_VARIATION(alpha_blend);
DEFINE_BLEND_FUNCTION_VARIATION(premulalpha_blend)

#define DEFINE_BLEND_FUNCTION_O_VARIATION(FUNC)                                \
    static void TVP_##FUNC##_o(tjs_uint32 *dest, const tjs_uint32 *src,        \
                               tjs_int len, tjs_int opa) {                     \
        FUNC##_o_functor func(opa);                                            \
        blend_func_c(dest, src, len, func);                                    \
    }                                                                          \
    static void TVP_##FUNC##_HDA_o(tjs_uint32 *dest, const tjs_uint32 *src,    \
                                   tjs_int len, tjs_int opa) {                 \
        FUNC##_HDA_o_functor func(opa);                                        \
        blend_func_c(dest, src, len, func);                                    \
    }

static void TVP_add_blend(tjs_uint32 *dest, const tjs_uint32 *src,
                          tjs_int len) {
    if(len <= 0)
        return;
    tjs_int i = 0;
#if defined(__wasm_simd128__)
    for(; i + 4 <= len; i += 4) {
        wasm_v128_store(
            dest + i,
            wasm_u8x16_add_sat(wasm_v128_load(dest + i),
                               wasm_v128_load(src + i)));
    }
#endif
    add_blend_functor func;
    for(; i < len; ++i)
        dest[i] = func(dest[i], src[i]);
}
static void TVP_add_blend_HDA(tjs_uint32 *dest, const tjs_uint32 *src,
                              tjs_int len) {
    if(len <= 0)
        return;
    tjs_int i = 0;
#if defined(__wasm_simd128__)
    const v128_t vAlphaMask =
        wasm_i32x4_splat(static_cast<int32_t>(0xff000000u));
    for(; i + 4 <= len; i += 4) {
        const v128_t d = wasm_v128_load(dest + i);
        const v128_t r = wasm_u8x16_add_sat(d, wasm_v128_load(src + i));
        wasm_v128_store(dest + i, wasm_v128_bitselect(d, r, vAlphaMask));
    }
#endif
    add_blend_HDA_functor func;
    for(; i < len; ++i)
        dest[i] = func(dest[i], src[i]);
}
static void TVP_add_blend_o(tjs_uint32 *dest, const tjs_uint32 *src,
                            tjs_int len, tjs_int opa) {
    if(len <= 0)
        return;
    tjs_int i = 0;
#if defined(__wasm_simd128__)
    const int16_t a16 = static_cast<int16_t>(opa);
    const v128_t vOpa = wasm_i16x8_make(a16, a16, a16, 0, a16, a16, a16, 0);
    for(; i + 4 <= len; i += 4) {
        const v128_t d = wasm_v128_load(dest + i);
        const v128_t s = wasm_v128_load(src + i);
        const v128_t sLo = wasm_u16x8_shr(
            wasm_i16x8_mul(wasm_u16x8_extend_low_u8x16(s), vOpa), 8);
        const v128_t sHi = wasm_u16x8_shr(
            wasm_i16x8_mul(wasm_u16x8_extend_high_u8x16(s), vOpa), 8);
        wasm_v128_store(dest + i,
                        wasm_u8x16_add_sat(d, wasm_u8x16_narrow_i16x8(sLo, sHi)));
    }
#endif
    add_blend_o_functor func(opa);
    for(; i < len; ++i)
        dest[i] = func(dest[i], src[i]);
}
static void TVP_add_blend_HDA_o(tjs_uint32 *dest, const tjs_uint32 *src,
                                tjs_int len, tjs_int opa) {
    // add_blend_o leaves alpha lane of scaled src == 0, so dest alpha is
    // already preserved bit-exactly.
    TVP_add_blend_o(dest, src, len, opa);
}

static void TVP_sub_blend(tjs_uint32 *dest, const tjs_uint32 *src,
                          tjs_int len) {
    if(len <= 0)
        return;
    tjs_int i = 0;
#if defined(__wasm_simd128__)
    for(; i + 4 <= len; i += 4) {
        const v128_t d = wasm_v128_load(dest + i);
        const v128_t s = wasm_v128_load(src + i);
        wasm_v128_store(dest + i, wasm_u8x16_sub_sat(d, wasm_v128_not(s)));
    }
#endif
    sub_blend_functor func;
    for(; i < len; ++i)
        dest[i] = func(dest[i], src[i]);
}
static void TVP_sub_blend_HDA(tjs_uint32 *dest, const tjs_uint32 *src,
                              tjs_int len) {
    if(len <= 0)
        return;
    tjs_int i = 0;
#if defined(__wasm_simd128__)
    const v128_t vAlphaMask =
        wasm_i32x4_splat(static_cast<int32_t>(0xff000000u));
    for(; i + 4 <= len; i += 4) {
        const v128_t d = wasm_v128_load(dest + i);
        const v128_t r =
            wasm_u8x16_sub_sat(d, wasm_v128_not(wasm_v128_load(src + i)));
        wasm_v128_store(dest + i, wasm_v128_bitselect(d, r, vAlphaMask));
    }
#endif
    sub_blend_HDA_functor func;
    for(; i < len; ++i)
        dest[i] = func(dest[i], src[i]);
}
static void TVP_sub_blend_o(tjs_uint32 *dest, const tjs_uint32 *src,
                            tjs_int len, tjs_int opa) {
    if(len <= 0)
        return;
    tjs_int i = 0;
#if defined(__wasm_simd128__)
    const int16_t a16 = static_cast<int16_t>(opa);
    const v128_t vOpa = wasm_i16x8_make(a16, a16, a16, 0, a16, a16, a16, 0);
    for(; i + 4 <= len; i += 4) {
        const v128_t d = wasm_v128_load(dest + i);
        const v128_t ns = wasm_v128_not(wasm_v128_load(src + i));
        const v128_t sLo = wasm_u16x8_shr(
            wasm_i16x8_mul(wasm_u16x8_extend_low_u8x16(ns), vOpa), 8);
        const v128_t sHi = wasm_u16x8_shr(
            wasm_i16x8_mul(wasm_u16x8_extend_high_u8x16(ns), vOpa), 8);
        wasm_v128_store(dest + i,
                        wasm_u8x16_sub_sat(d, wasm_u8x16_narrow_i16x8(sLo, sHi)));
    }
#endif
    sub_blend_o_functor func(opa);
    for(; i < len; ++i)
        dest[i] = func(dest[i], src[i]);
}
static void TVP_sub_blend_HDA_o(tjs_uint32 *dest, const tjs_uint32 *src,
                                tjs_int len, tjs_int opa) {
    // sub_blend_o subtracts 0 from alpha lane, preserving dest alpha bit-exactly.
    TVP_sub_blend_o(dest, src, len, opa);
}

static void TVP_mul_blend(tjs_uint32 *dest, const tjs_uint32 *src,
                          tjs_int len) {
    if(len <= 0)
        return;
    tjs_int i = 0;
#if defined(__wasm_simd128__)
    const v128_t vRgbMask = wasm_i32x4_splat(0x00ffffff);
    for(; i + 4 <= len; i += 4) {
        const v128_t d = wasm_v128_load(dest + i);
        const v128_t s = wasm_v128_load(src + i);
        const v128_t rLo = wasm_u16x8_shr(
            wasm_i16x8_mul(wasm_u16x8_extend_low_u8x16(d),
                           wasm_u16x8_extend_low_u8x16(s)),
            8);
        const v128_t rHi = wasm_u16x8_shr(
            wasm_i16x8_mul(wasm_u16x8_extend_high_u8x16(d),
                           wasm_u16x8_extend_high_u8x16(s)),
            8);
        wasm_v128_store(
            dest + i,
            wasm_v128_and(wasm_u8x16_narrow_i16x8(rLo, rHi), vRgbMask));
    }
#endif
    mul_blend_functor func;
    for(; i < len; ++i)
        dest[i] = func(dest[i], src[i]);
}
static void TVP_mul_blend_HDA(tjs_uint32 *dest, const tjs_uint32 *src,
                              tjs_int len) {
    if(len <= 0)
        return;
    tjs_int i = 0;
#if defined(__wasm_simd128__)
    const v128_t vAlphaMask =
        wasm_i32x4_splat(static_cast<int32_t>(0xff000000u));
    for(; i + 4 <= len; i += 4) {
        const v128_t d = wasm_v128_load(dest + i);
        const v128_t s = wasm_v128_load(src + i);
        const v128_t rLo = wasm_u16x8_shr(
            wasm_i16x8_mul(wasm_u16x8_extend_low_u8x16(d),
                           wasm_u16x8_extend_low_u8x16(s)),
            8);
        const v128_t rHi = wasm_u16x8_shr(
            wasm_i16x8_mul(wasm_u16x8_extend_high_u8x16(d),
                           wasm_u16x8_extend_high_u8x16(s)),
            8);
        const v128_t r = wasm_u8x16_narrow_i16x8(rLo, rHi);
        wasm_v128_store(dest + i, wasm_v128_bitselect(d, r, vAlphaMask));
    }
#endif
    mul_blend_HDA_functor func;
    for(; i < len; ++i)
        dest[i] = func(dest[i], src[i]);
}
static void TVP_mul_blend_o(tjs_uint32 *dest, const tjs_uint32 *src,
                            tjs_int len, tjs_int opa) {
    if(len <= 0)
        return;
    tjs_int i = 0;
#if defined(__wasm_simd128__)
    const int16_t a16 = static_cast<int16_t>(opa);
    const v128_t vOpa = wasm_i16x8_make(a16, a16, a16, 0, a16, a16, a16, 0);
    const v128_t v255 = wasm_i16x8_splat(255);
    const v128_t vRgbMask = wasm_i32x4_splat(0x00ffffff);
    for(; i + 4 <= len; i += 4) {
        const v128_t d = wasm_v128_load(dest + i);
        const v128_t ns = wasm_v128_not(wasm_v128_load(src + i));
        const v128_t sfLo = wasm_i16x8_sub(
            v255, wasm_u16x8_shr(
                      wasm_i16x8_mul(wasm_u16x8_extend_low_u8x16(ns), vOpa), 8));
        const v128_t sfHi = wasm_i16x8_sub(
            v255, wasm_u16x8_shr(
                      wasm_i16x8_mul(wasm_u16x8_extend_high_u8x16(ns), vOpa), 8));
        const v128_t rLo =
            wasm_u16x8_shr(wasm_i16x8_mul(wasm_u16x8_extend_low_u8x16(d), sfLo),
                           8);
        const v128_t rHi =
            wasm_u16x8_shr(wasm_i16x8_mul(wasm_u16x8_extend_high_u8x16(d), sfHi),
                           8);
        wasm_v128_store(
            dest + i,
            wasm_v128_and(wasm_u8x16_narrow_i16x8(rLo, rHi), vRgbMask));
    }
#endif
    mul_blend_o_functor func(opa);
    for(; i < len; ++i)
        dest[i] = func(dest[i], src[i]);
}
static void TVP_mul_blend_HDA_o(tjs_uint32 *dest, const tjs_uint32 *src,
                                tjs_int len, tjs_int opa) {
    if(len <= 0)
        return;
    tjs_int i = 0;
#if defined(__wasm_simd128__)
    const int16_t a16 = static_cast<int16_t>(opa);
    const v128_t vOpa = wasm_i16x8_make(a16, a16, a16, 0, a16, a16, a16, 0);
    const v128_t v255 = wasm_i16x8_splat(255);
    const v128_t vAlphaMask =
        wasm_i32x4_splat(static_cast<int32_t>(0xff000000u));
    for(; i + 4 <= len; i += 4) {
        const v128_t d = wasm_v128_load(dest + i);
        const v128_t ns = wasm_v128_not(wasm_v128_load(src + i));
        const v128_t sfLo = wasm_i16x8_sub(
            v255, wasm_u16x8_shr(
                      wasm_i16x8_mul(wasm_u16x8_extend_low_u8x16(ns), vOpa), 8));
        const v128_t sfHi = wasm_i16x8_sub(
            v255, wasm_u16x8_shr(
                      wasm_i16x8_mul(wasm_u16x8_extend_high_u8x16(ns), vOpa), 8));
        const v128_t rLo =
            wasm_u16x8_shr(wasm_i16x8_mul(wasm_u16x8_extend_low_u8x16(d), sfLo),
                           8);
        const v128_t rHi =
            wasm_u16x8_shr(wasm_i16x8_mul(wasm_u16x8_extend_high_u8x16(d), sfHi),
                           8);
        const v128_t r = wasm_u8x16_narrow_i16x8(rLo, rHi);
        wasm_v128_store(dest + i, wasm_v128_bitselect(d, r, vAlphaMask));
    }
#endif
    mul_blend_HDA_o_functor func(opa);
    for(; i < len; ++i)
        dest[i] = func(dest[i], src[i]);
}

DEFINE_BLEND_FUNCTION_MIN_VARIATION(color_dodge_blend);

static void TVP_darken_blend(tjs_uint32 *dest, const tjs_uint32 *src,
                             tjs_int len) {
    if(len <= 0)
        return;
    tjs_int i = 0;
#if defined(__wasm_simd128__)
    for(; i + 4 <= len; i += 4) {
        wasm_v128_store(
            dest + i,
            wasm_u8x16_min(wasm_v128_load(dest + i), wasm_v128_load(src + i)));
    }
#endif
    darken_blend_functor func;
    for(; i < len; ++i)
        dest[i] = func(dest[i], src[i]);
}
static void TVP_darken_blend_HDA(tjs_uint32 *dest, const tjs_uint32 *src,
                                 tjs_int len) {
    if(len <= 0)
        return;
    tjs_int i = 0;
#if defined(__wasm_simd128__)
    const v128_t vAlphaMask =
        wasm_i32x4_splat(static_cast<int32_t>(0xff000000u));
    for(; i + 4 <= len; i += 4) {
        const v128_t d = wasm_v128_load(dest + i);
        const v128_t r = wasm_u8x16_min(d, wasm_v128_load(src + i));
        wasm_v128_store(dest + i, wasm_v128_bitselect(d, r, vAlphaMask));
    }
#endif
    darken_blend_HDA_functor func;
    for(; i < len; ++i)
        dest[i] = func(dest[i], src[i]);
}
static void TVP_darken_blend_o(tjs_uint32 *dest, const tjs_uint32 *src,
                               tjs_int len, tjs_int opa) {
    if(len <= 0)
        return;
    tjs_int i = 0;
#if defined(__wasm_simd128__)
    const v128_t v0x00ff = wasm_i16x8_splat(0x00ff);
    const v128_t vRgbMask = wasm_i32x4_splat(0x00ffffff);
    const int16_t a16 = static_cast<int16_t>(opa);
    const v128_t vOpa = wasm_i16x8_make(a16, a16, a16, 0, a16, a16, a16, 0);
    for(; i + 4 <= len; i += 4) {
        const v128_t dVec = wasm_v128_load(dest + i);
        const v128_t mVec = wasm_u8x16_min(dVec, wasm_v128_load(src + i));
        const v128_t dLo = wasm_u16x8_extend_low_u8x16(dVec);
        const v128_t mLo = wasm_u16x8_extend_low_u8x16(mVec);
        const v128_t resLo = wasm_v128_and(
            wasm_i16x8_add(
                dLo,
                wasm_u16x8_shr(
                    wasm_i16x8_sub(wasm_i16x8_mul(mLo, vOpa),
                                   wasm_i16x8_mul(dLo, vOpa)),
                    8)),
            v0x00ff);
        const v128_t dHi = wasm_u16x8_extend_high_u8x16(dVec);
        const v128_t mHi = wasm_u16x8_extend_high_u8x16(mVec);
        const v128_t resHi = wasm_v128_and(
            wasm_i16x8_add(
                dHi,
                wasm_u16x8_shr(
                    wasm_i16x8_sub(wasm_i16x8_mul(mHi, vOpa),
                                   wasm_i16x8_mul(dHi, vOpa)),
                    8)),
            v0x00ff);
        wasm_v128_store(
            dest + i,
            wasm_v128_and(wasm_u8x16_narrow_i16x8(resLo, resHi), vRgbMask));
    }
#endif
    darken_blend_o_functor func(opa);
    for(; i < len; ++i)
        dest[i] = func(dest[i], src[i]);
}
static void TVP_darken_blend_HDA_o(tjs_uint32 *dest, const tjs_uint32 *src,
                                   tjs_int len, tjs_int opa) {
    if(len <= 0)
        return;
    tjs_int i = 0;
#if defined(__wasm_simd128__)
    const v128_t v0x00ff = wasm_i16x8_splat(0x00ff);
    const int16_t a16 = static_cast<int16_t>(opa);
    const v128_t vOpa = wasm_i16x8_make(a16, a16, a16, 0, a16, a16, a16, 0);
    for(; i + 4 <= len; i += 4) {
        const v128_t dVec = wasm_v128_load(dest + i);
        const v128_t mVec = wasm_u8x16_min(dVec, wasm_v128_load(src + i));
        const v128_t dLo = wasm_u16x8_extend_low_u8x16(dVec);
        const v128_t mLo = wasm_u16x8_extend_low_u8x16(mVec);
        const v128_t resLo = wasm_v128_and(
            wasm_i16x8_add(
                dLo,
                wasm_u16x8_shr(
                    wasm_i16x8_sub(wasm_i16x8_mul(mLo, vOpa),
                                   wasm_i16x8_mul(dLo, vOpa)),
                    8)),
            v0x00ff);
        const v128_t dHi = wasm_u16x8_extend_high_u8x16(dVec);
        const v128_t mHi = wasm_u16x8_extend_high_u8x16(mVec);
        const v128_t resHi = wasm_v128_and(
            wasm_i16x8_add(
                dHi,
                wasm_u16x8_shr(
                    wasm_i16x8_sub(wasm_i16x8_mul(mHi, vOpa),
                                   wasm_i16x8_mul(dHi, vOpa)),
                    8)),
            v0x00ff);
        wasm_v128_store(dest + i, wasm_u8x16_narrow_i16x8(resLo, resHi));
    }
#endif
    darken_blend_HDA_o_functor func(opa);
    for(; i < len; ++i)
        dest[i] = func(dest[i], src[i]);
}

static void TVP_lighten_blend(tjs_uint32 *dest, const tjs_uint32 *src,
                              tjs_int len) {
    if(len <= 0)
        return;
    tjs_int i = 0;
#if defined(__wasm_simd128__)
    for(; i + 4 <= len; i += 4) {
        wasm_v128_store(
            dest + i,
            wasm_u8x16_max(wasm_v128_load(dest + i), wasm_v128_load(src + i)));
    }
#endif
    lighten_blend_functor func;
    for(; i < len; ++i)
        dest[i] = func(dest[i], src[i]);
}
static void TVP_lighten_blend_HDA(tjs_uint32 *dest, const tjs_uint32 *src,
                                  tjs_int len) {
    if(len <= 0)
        return;
    tjs_int i = 0;
#if defined(__wasm_simd128__)
    const v128_t vAlphaMask =
        wasm_i32x4_splat(static_cast<int32_t>(0xff000000u));
    for(; i + 4 <= len; i += 4) {
        const v128_t d = wasm_v128_load(dest + i);
        const v128_t r = wasm_u8x16_max(d, wasm_v128_load(src + i));
        wasm_v128_store(dest + i, wasm_v128_bitselect(d, r, vAlphaMask));
    }
#endif
    lighten_blend_HDA_functor func;
    for(; i < len; ++i)
        dest[i] = func(dest[i], src[i]);
}
static void TVP_lighten_blend_o(tjs_uint32 *dest, const tjs_uint32 *src,
                                tjs_int len, tjs_int opa) {
    if(len <= 0)
        return;
    tjs_int i = 0;
#if defined(__wasm_simd128__)
    const v128_t v0x00ff = wasm_i16x8_splat(0x00ff);
    const v128_t vRgbMask = wasm_i32x4_splat(0x00ffffff);
    const int16_t a16 = static_cast<int16_t>(opa);
    const v128_t vOpa = wasm_i16x8_make(a16, a16, a16, 0, a16, a16, a16, 0);
    for(; i + 4 <= len; i += 4) {
        const v128_t dVec = wasm_v128_load(dest + i);
        const v128_t mVec = wasm_u8x16_max(dVec, wasm_v128_load(src + i));
        const v128_t dLo = wasm_u16x8_extend_low_u8x16(dVec);
        const v128_t mLo = wasm_u16x8_extend_low_u8x16(mVec);
        const v128_t resLo = wasm_v128_and(
            wasm_i16x8_add(
                dLo,
                wasm_u16x8_shr(
                    wasm_i16x8_sub(wasm_i16x8_mul(mLo, vOpa),
                                   wasm_i16x8_mul(dLo, vOpa)),
                    8)),
            v0x00ff);
        const v128_t dHi = wasm_u16x8_extend_high_u8x16(dVec);
        const v128_t mHi = wasm_u16x8_extend_high_u8x16(mVec);
        const v128_t resHi = wasm_v128_and(
            wasm_i16x8_add(
                dHi,
                wasm_u16x8_shr(
                    wasm_i16x8_sub(wasm_i16x8_mul(mHi, vOpa),
                                   wasm_i16x8_mul(dHi, vOpa)),
                    8)),
            v0x00ff);
        wasm_v128_store(
            dest + i,
            wasm_v128_and(wasm_u8x16_narrow_i16x8(resLo, resHi), vRgbMask));
    }
#endif
    lighten_blend_o_functor func(opa);
    for(; i < len; ++i)
        dest[i] = func(dest[i], src[i]);
}
static void TVP_lighten_blend_HDA_o(tjs_uint32 *dest, const tjs_uint32 *src,
                                    tjs_int len, tjs_int opa) {
    if(len <= 0)
        return;
    tjs_int i = 0;
#if defined(__wasm_simd128__)
    const v128_t v0x00ff = wasm_i16x8_splat(0x00ff);
    const int16_t a16 = static_cast<int16_t>(opa);
    const v128_t vOpa = wasm_i16x8_make(a16, a16, a16, 0, a16, a16, a16, 0);
    for(; i + 4 <= len; i += 4) {
        const v128_t dVec = wasm_v128_load(dest + i);
        const v128_t mVec = wasm_u8x16_max(dVec, wasm_v128_load(src + i));
        const v128_t dLo = wasm_u16x8_extend_low_u8x16(dVec);
        const v128_t mLo = wasm_u16x8_extend_low_u8x16(mVec);
        const v128_t resLo = wasm_v128_and(
            wasm_i16x8_add(
                dLo,
                wasm_u16x8_shr(
                    wasm_i16x8_sub(wasm_i16x8_mul(mLo, vOpa),
                                   wasm_i16x8_mul(dLo, vOpa)),
                    8)),
            v0x00ff);
        const v128_t dHi = wasm_u16x8_extend_high_u8x16(dVec);
        const v128_t mHi = wasm_u16x8_extend_high_u8x16(mVec);
        const v128_t resHi = wasm_v128_and(
            wasm_i16x8_add(
                dHi,
                wasm_u16x8_shr(
                    wasm_i16x8_sub(wasm_i16x8_mul(mHi, vOpa),
                                   wasm_i16x8_mul(dHi, vOpa)),
                    8)),
            v0x00ff);
        wasm_v128_store(dest + i, wasm_u8x16_narrow_i16x8(resLo, resHi));
    }
#endif
    lighten_blend_HDA_o_functor func(opa);
    for(; i < len; ++i)
        dest[i] = func(dest[i], src[i]);
}

static void TVP_screen_blend(tjs_uint32 *dest, const tjs_uint32 *src,
                             tjs_int len) {
    if(len <= 0)
        return;
    tjs_int i = 0;
#if defined(__wasm_simd128__)
    const v128_t vAlphaMask =
        wasm_i32x4_splat(static_cast<int32_t>(0xff000000u));
    for(; i + 4 <= len; i += 4) {
        const v128_t nd = wasm_v128_not(wasm_v128_load(dest + i));
        const v128_t ns = wasm_v128_not(wasm_v128_load(src + i));
        const v128_t rLo = wasm_u16x8_shr(
            wasm_i16x8_mul(wasm_u16x8_extend_low_u8x16(nd),
                           wasm_u16x8_extend_low_u8x16(ns)),
            8);
        const v128_t rHi = wasm_u16x8_shr(
            wasm_i16x8_mul(wasm_u16x8_extend_high_u8x16(nd),
                           wasm_u16x8_extend_high_u8x16(ns)),
            8);
        wasm_v128_store(
            dest + i,
            wasm_v128_or(wasm_v128_not(wasm_u8x16_narrow_i16x8(rLo, rHi)),
                         vAlphaMask));
    }
#endif
    screen_blend_functor func;
    for(; i < len; ++i)
        dest[i] = func(dest[i], src[i]);
}
static void TVP_screen_blend_HDA(tjs_uint32 *dest, const tjs_uint32 *src,
                                 tjs_int len) {
    if(len <= 0)
        return;
    tjs_int i = 0;
#if defined(__wasm_simd128__)
    const v128_t vAlphaMask =
        wasm_i32x4_splat(static_cast<int32_t>(0xff000000u));
    for(; i + 4 <= len; i += 4) {
        const v128_t d = wasm_v128_load(dest + i);
        const v128_t nd = wasm_v128_not(d);
        const v128_t ns = wasm_v128_not(wasm_v128_load(src + i));
        const v128_t rLo = wasm_u16x8_shr(
            wasm_i16x8_mul(wasm_u16x8_extend_low_u8x16(nd),
                           wasm_u16x8_extend_low_u8x16(ns)),
            8);
        const v128_t rHi = wasm_u16x8_shr(
            wasm_i16x8_mul(wasm_u16x8_extend_high_u8x16(nd),
                           wasm_u16x8_extend_high_u8x16(ns)),
            8);
        const v128_t r = wasm_v128_not(wasm_u8x16_narrow_i16x8(rLo, rHi));
        wasm_v128_store(dest + i, wasm_v128_bitselect(d, r, vAlphaMask));
    }
#endif
    screen_blend_HDA_functor func;
    for(; i < len; ++i)
        dest[i] = func(dest[i], src[i]);
}
static void TVP_screen_blend_o(tjs_uint32 *dest, const tjs_uint32 *src,
                               tjs_int len, tjs_int opa) {
    if(len <= 0)
        return;
    tjs_int i = 0;
#if defined(__wasm_simd128__)
    // Preserves upstream screen_blend_func's exact un-inverted return value.
    const int16_t a16 = static_cast<int16_t>(opa);
    const v128_t vOpa = wasm_i16x8_make(a16, a16, a16, 0, a16, a16, a16, 0);
    const v128_t v255 = wasm_i16x8_splat(255);
    const v128_t vRgbMask = wasm_i32x4_splat(0x00ffffff);
    for(; i + 4 <= len; i += 4) {
        const v128_t nd = wasm_v128_not(wasm_v128_load(dest + i));
        const v128_t s = wasm_v128_load(src + i);
        const v128_t nsLo = wasm_i16x8_sub(
            v255, wasm_u16x8_shr(
                      wasm_i16x8_mul(wasm_u16x8_extend_low_u8x16(s), vOpa), 8));
        const v128_t nsHi = wasm_i16x8_sub(
            v255, wasm_u16x8_shr(
                      wasm_i16x8_mul(wasm_u16x8_extend_high_u8x16(s), vOpa), 8));
        const v128_t rLo = wasm_u16x8_shr(
            wasm_i16x8_mul(wasm_u16x8_extend_low_u8x16(nd), nsLo), 8);
        const v128_t rHi = wasm_u16x8_shr(
            wasm_i16x8_mul(wasm_u16x8_extend_high_u8x16(nd), nsHi), 8);
        wasm_v128_store(
            dest + i,
            wasm_v128_and(wasm_u8x16_narrow_i16x8(rLo, rHi), vRgbMask));
    }
#endif
    screen_blend_o_functor func(opa);
    for(; i < len; ++i)
        dest[i] = func(dest[i], src[i]);
}
static void TVP_screen_blend_HDA_o(tjs_uint32 *dest, const tjs_uint32 *src,
                                   tjs_int len, tjs_int opa) {
    if(len <= 0)
        return;
    tjs_int i = 0;
#if defined(__wasm_simd128__)
    const int16_t a16 = static_cast<int16_t>(opa);
    const v128_t vOpa = wasm_i16x8_make(a16, a16, a16, 0, a16, a16, a16, 0);
    const v128_t v255 = wasm_i16x8_splat(255);
    const v128_t vAlphaMask =
        wasm_i32x4_splat(static_cast<int32_t>(0xff000000u));
    for(; i + 4 <= len; i += 4) {
        const v128_t d = wasm_v128_load(dest + i);
        const v128_t nd = wasm_v128_not(d);
        const v128_t s = wasm_v128_load(src + i);
        const v128_t nsLo = wasm_i16x8_sub(
            v255, wasm_u16x8_shr(
                      wasm_i16x8_mul(wasm_u16x8_extend_low_u8x16(s), vOpa), 8));
        const v128_t nsHi = wasm_i16x8_sub(
            v255, wasm_u16x8_shr(
                      wasm_i16x8_mul(wasm_u16x8_extend_high_u8x16(s), vOpa), 8));
        const v128_t rLo = wasm_u16x8_shr(
            wasm_i16x8_mul(wasm_u16x8_extend_low_u8x16(nd), nsLo), 8);
        const v128_t rHi = wasm_u16x8_shr(
            wasm_i16x8_mul(wasm_u16x8_extend_high_u8x16(nd), nsHi), 8);
        const v128_t r = wasm_v128_not(wasm_u8x16_narrow_i16x8(rLo, rHi));
        wasm_v128_store(dest + i, wasm_v128_bitselect(d, r, vAlphaMask));
    }
#endif
    screen_blend_HDA_o_functor func(opa);
    for(; i < len; ++i)
        dest[i] = func(dest[i], src[i]);
}

template <bool HDA, bool useOpa>
static inline void ps_alpha_blend_simd_loop(tjs_uint32 *__restrict dest,
                                            const tjs_uint32 *__restrict src,
                                            tjs_int len, tjs_int opa) {
    if(len <= 0)
        return;
    tjs_int i = 0;
#if defined(__wasm_simd128__)
    const v128_t vzero = wasm_i16x8_splat(0);
    const v128_t v0x00ff = wasm_i16x8_splat(0x00ff);
    const v128_t vRgbMask = wasm_i32x4_splat(0x00ffffff);
    const v128_t vOpa = wasm_i16x8_splat(static_cast<int16_t>(opa));
    for(; i + 4 <= len; i += 4) {
        const v128_t sVec = wasm_v128_load(src + i);
        const v128_t dVec = wasm_v128_load(dest + i);
        const v128_t sLo = wasm_u16x8_extend_low_u8x16(sVec);
        const v128_t dLo = wasm_u16x8_extend_low_u8x16(dVec);
        v128_t aLo = wasm_i16x8_shuffle(sLo, vzero, 3, 3, 3, 8, 7, 7, 7, 8);
        if(useOpa) {
            aLo = wasm_u16x8_shr(wasm_i16x8_mul(aLo, vOpa), 8);
        }
        const v128_t resLo = wasm_v128_and(
            wasm_i16x8_add(
                dLo,
                wasm_u16x8_shr(
                    wasm_i16x8_sub(wasm_i16x8_mul(sLo, aLo),
                                   wasm_i16x8_mul(dLo, aLo)),
                    8)),
            v0x00ff);

        const v128_t sHi = wasm_u16x8_extend_high_u8x16(sVec);
        const v128_t dHi = wasm_u16x8_extend_high_u8x16(dVec);
        v128_t aHi = wasm_i16x8_shuffle(sHi, vzero, 3, 3, 3, 8, 7, 7, 7, 8);
        if(useOpa) {
            aHi = wasm_u16x8_shr(wasm_i16x8_mul(aHi, vOpa), 8);
        }
        const v128_t resHi = wasm_v128_and(
            wasm_i16x8_add(
                dHi,
                wasm_u16x8_shr(
                    wasm_i16x8_sub(wasm_i16x8_mul(sHi, aHi),
                                   wasm_i16x8_mul(dHi, aHi)),
                    8)),
            v0x00ff);

        v128_t packed = wasm_u8x16_narrow_i16x8(resLo, resHi);
        if(!HDA) {
            packed = wasm_v128_and(packed, vRgbMask);
        }
        wasm_v128_store(dest + i, packed);
    }
#endif
    ps_alpha_blend_func base;
    for(; i < len; ++i) {
        const tjs_uint32 d = dest[i];
        const tjs_uint32 s = src[i];
        const tjs_uint32 a =
            useOpa ? (((s >> 24) * opa) >> 8) : (s >> 24);
        const tjs_uint32 out = base(d, s, a);
        dest[i] = HDA ? ((out & 0x00ffffffu) | (d & 0xff000000u)) : out;
    }
}
static void TVP_ps_alpha_blend(tjs_uint32 *dest, const tjs_uint32 *src,
                               tjs_int len) {
    ps_alpha_blend_simd_loop<false, false>(dest, src, len, 255);
}
static void TVP_ps_alpha_blend_HDA(tjs_uint32 *dest, const tjs_uint32 *src,
                                   tjs_int len) {
    ps_alpha_blend_simd_loop<true, false>(dest, src, len, 255);
}
static void TVP_ps_alpha_blend_o(tjs_uint32 *dest, const tjs_uint32 *src,
                                 tjs_int len, tjs_int opa) {
    ps_alpha_blend_simd_loop<false, true>(dest, src, len, opa);
}
static void TVP_ps_alpha_blend_HDA_o(tjs_uint32 *dest, const tjs_uint32 *src,
                                     tjs_int len, tjs_int opa) {
    ps_alpha_blend_simd_loop<true, true>(dest, src, len, opa);
}
DEFINE_BLEND_FUNCTION_MIN_VARIATION(ps_add_blend);
DEFINE_BLEND_FUNCTION_MIN_VARIATION(ps_sub_blend);
DEFINE_BLEND_FUNCTION_MIN_VARIATION(ps_mul_blend);
DEFINE_BLEND_FUNCTION_MIN_VARIATION(ps_screen_blend);
DEFINE_BLEND_FUNCTION_MIN_VARIATION(ps_soft_light_blend);
DEFINE_BLEND_FUNCTION_MIN_VARIATION(ps_color_dodge_blend);
DEFINE_BLEND_FUNCTION_MIN_VARIATION(ps_color_burn_blend);
DEFINE_BLEND_FUNCTION_MIN_VARIATION(ps_overlay_blend);
DEFINE_BLEND_FUNCTION_MIN_VARIATION(ps_hard_light_blend);
DEFINE_BLEND_FUNCTION_MIN_VARIATION(ps_color_dodge5_blend);
DEFINE_BLEND_FUNCTION_MIN_VARIATION(ps_lighten_blend);
DEFINE_BLEND_FUNCTION_MIN_VARIATION(ps_darken_blend);
DEFINE_BLEND_FUNCTION_MIN_VARIATION(ps_diff_blend);
DEFINE_BLEND_FUNCTION_MIN_VARIATION(ps_diff5_blend);
DEFINE_BLEND_FUNCTION_MIN_VARIATION(ps_exclusion_blend);

static void TVP_make_alpha_from_key(tjs_uint32 *dest, tjs_int len,
                                    tjs_uint32 key) {
    make_alpha_from_key_functor func(key);
    convert_func_c(dest, len, func);
}
static void TVP_alpha_color_mat(tjs_uint32 *dest, tjs_uint32 color,
                                tjs_int len) {
    alpha_color_mat_functor func(color);
    convert_func_c(dest, len, func);
}
DEFINE_CONVERT_FUNCTION(convet_premulalpha_to_alpha);
DEFINE_CONVERT_FUNCTION(convet_alpha_to_premulalpha);
DEFINE_ALPHA_COPY_FUNCTION(bind_mask_to_main);
static void TVP_do_gray_scale(tjs_uint32 *dest, tjs_int len) {
    if(len <= 0)
        return;
    tjs_int i = 0;
#if defined(__wasm_simd128__)
    const v128_t vW = wasm_i16x8_make(19, 183, 54, 0, 19, 183, 54, 0);
    const v128_t vAlphaMask =
        wasm_i32x4_splat(static_cast<int32_t>(0xff000000u));
    for(; i + 4 <= len; i += 4) {
        const v128_t dVec = wasm_v128_load(dest + i);
        const v128_t pLo =
            wasm_i16x8_mul(wasm_u16x8_extend_low_u8x16(dVec), vW);
        const v128_t s1Lo = wasm_i16x8_add(
            pLo, wasm_i16x8_shuffle(pLo, pLo, 1, 2, 0, 3, 5, 6, 4, 7));
        const v128_t s2Lo = wasm_i16x8_add(
            s1Lo, wasm_i16x8_shuffle(pLo, pLo, 2, 0, 1, 3, 6, 4, 5, 7));
        const v128_t yLo = wasm_u16x8_shr(
            wasm_i16x8_shuffle(s2Lo, s2Lo, 0, 0, 0, 3, 4, 4, 4, 7), 8);

        const v128_t pHi =
            wasm_i16x8_mul(wasm_u16x8_extend_high_u8x16(dVec), vW);
        const v128_t s1Hi = wasm_i16x8_add(
            pHi, wasm_i16x8_shuffle(pHi, pHi, 1, 2, 0, 3, 5, 6, 4, 7));
        const v128_t s2Hi = wasm_i16x8_add(
            s1Hi, wasm_i16x8_shuffle(pHi, pHi, 2, 0, 1, 3, 6, 4, 5, 7));
        const v128_t yHi = wasm_u16x8_shr(
            wasm_i16x8_shuffle(s2Hi, s2Hi, 0, 0, 0, 3, 4, 4, 4, 7), 8);

        const v128_t gray = wasm_u8x16_narrow_i16x8(yLo, yHi);
        wasm_v128_store(dest + i, wasm_v128_bitselect(dVec, gray, vAlphaMask));
    }
#endif
    do_gray_scale_functor func;
    for(; i < len; ++i) {
        dest[i] = func(dest[i]);
    }
}

/* simple blur for character data */
/* shuld be more optimized */
template <typename functor>
static inline void ch_blur_copy_func(tjs_uint8 *dest, tjs_int destpitch,
                                     tjs_int destwidth, tjs_int destheight,
                                     const tjs_uint8 *src, tjs_int srcpitch,
                                     tjs_int srcwidth, tjs_int srcheight,
                                     tjs_int blurwidth, tjs_int blurlevel) {
    /* clear destination */
    memset(dest, 0, destpitch * destheight);

    /* compute filter level */
    tjs_int lvsum = 0;
    for(tjs_int y = -blurwidth; y <= blurwidth; y++) {
        for(tjs_int x = -blurwidth; x <= blurwidth; x++) {
            tjs_int len = fast_int_hypot(x, y);
            if(len <= blurwidth)
                lvsum += (blurwidth - len + 1);
        }
    }

    if(lvsum)
        lvsum = (1 << 18) / lvsum;
    else
        lvsum = (1 << 18);

    /* apply */
    for(tjs_int y = -blurwidth; y <= blurwidth; y++) {
        for(tjs_int x = -blurwidth; x <= blurwidth; x++) {
            tjs_int len = fast_int_hypot(x, y);
            if(len <= blurwidth) {
                len = blurwidth - len + 1;
                len *= lvsum;
                len *= blurlevel;
                len >>= 8;
                functor func(len);
                for(tjs_int sy = 0; sy < srcheight; sy++) {
                    blend_func_c(dest + (y + sy + blurwidth) * destpitch + x +
                                     blurwidth,
                                 src + sy * srcpitch, srcwidth, func);
                }
            }
        }
    }
}
void TVP_ch_blur_copy65(tjs_uint8 *dest, tjs_int destpitch, tjs_int destwidth,
                        tjs_int destheight, const tjs_uint8 *src,
                        tjs_int srcpitch, tjs_int srcwidth, tjs_int srcheight,
                        tjs_int blurwidth, tjs_int blurlevel) {
    ch_blur_copy_func<ch_blur_add_mul_copy65_functor>(
        dest, destpitch, destwidth, destheight, src, srcpitch, srcwidth,
        srcheight, blurwidth, blurlevel);
}
void TVP_ch_blur_copy(tjs_uint8 *dest, tjs_int destpitch, tjs_int destwidth,
                      tjs_int destheight, const tjs_uint8 *src,
                      tjs_int srcpitch, tjs_int srcwidth, tjs_int srcheight,
                      tjs_int blurwidth, tjs_int blurlevel) {
    ch_blur_copy_func<ch_blur_add_mul_copy_functor>(
        dest, destpitch, destwidth, destheight, src, srcpitch, srcwidth,
        srcheight, blurwidth, blurlevel);
}
void TVP_reverse32(tjs_uint32 *pixels, tjs_int len) {
    tjs_uint32 *pixels2 = pixels + len - 1;
    len /= 2;
    tjs_uint32 *limit = pixels + len;
    while(pixels < limit) {
        tjs_uint32 tmp = *pixels;
        *pixels = *pixels2;
        *pixels2 = tmp;
        pixels2--;
        pixels++;
    }
}
void TVP_reverse8(tjs_uint8 *pixels, tjs_int len) {
    tjs_uint8 *pixels2 = pixels + len - 1;
    len /= 2;
    tjs_uint8 *limit = pixels + len;
    while(pixels < limit) {
        tjs_uint8 tmp = *pixels;
        *pixels = *pixels2;
        *pixels2 = tmp;
        pixels2--;
        pixels++;
    }
}
void TVP_swap_line32(tjs_uint32 *line1, tjs_uint32 *line2, tjs_int len) {
    for(tjs_int i = 0; i < len; i++) {
        tjs_uint32 tmp = line1[i];
        line1[i] = line2[i];
        line2[i] = tmp;
    }
}
void TVP_swap_line8(tjs_uint8 *line1, tjs_uint8 *line2, tjs_int len) {
#define swap_tmp_buf_size 256
    tjs_uint8 swap_tmp_buf[swap_tmp_buf_size];
    while(len) {
        tjs_int le = len < swap_tmp_buf_size ? len : swap_tmp_buf_size;
        for(tjs_int i = 0; i < le / 4; i++) {
        }
        memcpy(swap_tmp_buf, line1, le);
        memcpy(line1, line2, le);
        memcpy(line2, swap_tmp_buf, le);
        line1 += le;
        line2 += le;
        len -= le;
    }
#undef swap_tmp_buf_size
}
/* --------------------------------------------------------------------
  Table initialize function
--------------------------------------------------------------------
*/
static void TVPPsInitTable() {
    int s, d;
    for(s = 0; s < 256; s++) {
        for(d = 0; d < 256; d++) {
            ps_soft_light_table::TABLE[s][d] = (s >= 128)
                ? (((unsigned char)(pow(d / 255.0, 128.0 / s) * 255.0)))
                : (((unsigned char)(pow(d / 255.0, (1.0 - s / 255.0) / 0.5) *
                                    255.0)));
            ps_color_dodge_table::TABLE[s][d] =
                ((255 - s) <= d) ? (0xff) : ((d * 255) / (255 - s));
            ps_color_burn_table::TABLE[s][d] =
                (s <= (255 - d)) ? (0x00) : (255 - ((255 - d) * 255) / s);
#ifdef TVPPS_USE_OVERLAY_TABLE
            ps_overlay_table::TABLE[s][d] = (d < 128)
                ? ((s * d * 2) / 255)
                : (((s + d) * 2) - ((s * d * 2) / 255) - 255);
#endif
        }
    }
}

#define SET_BLEND_FUNCTIONS(DEST_FUNC, FUNC)                                   \
    TVP##DEST_FUNC = TVP_##FUNC;                                               \
    TVP##DEST_FUNC##_HDA = TVP_##FUNC##_HDA;                                   \
    TVP##DEST_FUNC##_o = TVP_##FUNC##_o;                                       \
    TVP##DEST_FUNC##_HDA_o = TVP_##FUNC##_HDA_o;                               \
    TVP##DEST_FUNC##_d = TVP_##FUNC##_d;                                       \
    TVP##DEST_FUNC##_a = TVP_##FUNC##_a;                                       \
    TVP##DEST_FUNC##_do = TVP_##FUNC##_do;                                     \
    TVP##DEST_FUNC##_ao = TVP_##FUNC##_ao;

#define SET_BLEND_MID_FUNCTIONS(DEST_FUNC, FUNC)                               \
    TVP##DEST_FUNC = TVP_##FUNC;                                               \
    TVP##DEST_FUNC##_HDA = TVP_##FUNC##_HDA;                                   \
    TVP##DEST_FUNC##_o = TVP_##FUNC##_o;                                       \
    TVP##DEST_FUNC##_HDA_o = TVP_##FUNC##_HDA_o;                               \
    TVP##DEST_FUNC##_d = TVP_##FUNC##_d;                                       \
    TVP##DEST_FUNC##_do = TVP_##FUNC##_do;

#define SET_BLEND_MIN_FUNCTIONS(DEST_FUNC, FUNC)                               \
    TVP##DEST_FUNC = TVP_##FUNC;                                               \
    TVP##DEST_FUNC##_HDA = TVP_##FUNC##_HDA;                                   \
    TVP##DEST_FUNC##_o = TVP_##FUNC##_o;                                       \
    TVP##DEST_FUNC##_HDA_o = TVP_##FUNC##_HDA_o;

// dummy
static void (*TVPAdditiveAlphaBlend_d)(tjs_uint32 *, const tjs_uint32 *,
                                       tjs_int);
static void (*TVPAdditiveAlphaBlend_do)(tjs_uint32 *, const tjs_uint32 *,
                                        tjs_int, tjs_int);

extern void TVP_ch_blur_add_mul_copy65_sse2_c(tjs_uint8 *dest,
                                              const tjs_uint8 *src, tjs_int len,
                                              tjs_int opa);
extern void TVP_ch_blur_add_mul_copy_sse2_c(tjs_uint8 *dest,
                                            const tjs_uint8 *src, tjs_int len,
                                            tjs_int opa);
extern void TVP_ch_blur_mul_copy65_sse2_c(tjs_uint8 *dest, const tjs_uint8 *src,
                                          tjs_int len, tjs_int opa);
extern void TVP_ch_blur_mul_copy_sse2_c(tjs_uint8 *dest, const tjs_uint8 *src,
                                        tjs_int len, tjs_int opa);
/**
 * GL初期化。関数ポインタを設定する
 */
void TVPGL_C_Init() {

    // 各種ブレンドを関数オブジェクト化することでアフィン変換や拡縮に展開しやすくする
    SET_BLEND_FUNCTIONS(AlphaBlend, alpha_blend);
    SET_BLEND_FUNCTIONS(AdditiveAlphaBlend, premulalpha_blend);
    SET_BLEND_MIN_FUNCTIONS(AddBlend, add_blend);
    SET_BLEND_MIN_FUNCTIONS(SubBlend, sub_blend);
    SET_BLEND_MIN_FUNCTIONS(MulBlend, mul_blend);
    SET_BLEND_MIN_FUNCTIONS(ColorDodgeBlend, color_dodge_blend);
    SET_BLEND_MIN_FUNCTIONS(DarkenBlend, darken_blend);
    SET_BLEND_MIN_FUNCTIONS(LightenBlend, lighten_blend);
    SET_BLEND_MIN_FUNCTIONS(ScreenBlend, screen_blend);

    SET_BLEND_MIN_FUNCTIONS(PsAlphaBlend, ps_alpha_blend);
    SET_BLEND_MIN_FUNCTIONS(PsAddBlend, ps_add_blend);
    SET_BLEND_MIN_FUNCTIONS(PsSubBlend, ps_sub_blend);
    SET_BLEND_MIN_FUNCTIONS(PsMulBlend, ps_mul_blend);
    SET_BLEND_MIN_FUNCTIONS(PsScreenBlend, ps_screen_blend);
    SET_BLEND_MIN_FUNCTIONS(PsSoftLightBlend, ps_soft_light_blend);
    SET_BLEND_MIN_FUNCTIONS(PsColorDodgeBlend, ps_color_dodge_blend);
    SET_BLEND_MIN_FUNCTIONS(PsColorBurnBlend, ps_color_burn_blend);
    SET_BLEND_MIN_FUNCTIONS(PsOverlayBlend, ps_overlay_blend);
    SET_BLEND_MIN_FUNCTIONS(PsHardLightBlend, ps_hard_light_blend);
    SET_BLEND_MIN_FUNCTIONS(PsColorDodge5Blend, ps_color_dodge5_blend);
    SET_BLEND_MIN_FUNCTIONS(PsLightenBlend, ps_lighten_blend);
    SET_BLEND_MIN_FUNCTIONS(PsDarkenBlend, ps_darken_blend);
    SET_BLEND_MIN_FUNCTIONS(PsDiffBlend, ps_diff_blend);
    SET_BLEND_MIN_FUNCTIONS(PsDiff5Blend, ps_diff5_blend);
    SET_BLEND_MIN_FUNCTIONS(PsExclusionBlend, ps_exclusion_blend);

    TVPConstAlphaBlend = TVP_const_alpha_blend;
    TVPConstAlphaBlend_HDA = TVP_const_alpha_blend_hda;
    TVPConstAlphaBlend_d = TVP_const_alpha_blend_d;
    TVPConstAlphaBlend_a = TVP_const_alpha_blend_a;

    TVPConstAlphaBlend_SD = TVP_const_alpha_blend_SD;
    TVPConstAlphaBlend_SD_a = TVP_sd_const_alpha_blend_a_SD;
    TVPConstAlphaBlend_SD_d = TVP_sd_const_alpha_blend_d_SD;

    TVPCopyColor = TVP_color_copy;
    TVPCopyMask = TVP_alpha_copy;
    TVPCopyOpaqueImage = TVP_color_opaque;

    TVPFillARGB = TVP_fill_argb;
    TVPFillARGB_NC = TVP_fill_argb;
    TVPFillColor = TVP_const_color_copy;
    TVPFillMask = TVP_const_alpha_copy;

    TVPConstColorAlphaBlend = TVP_const_alpha_fill_blend;
    TVPConstColorAlphaBlend_d = TVP_const_alpha_fill_blend_d;
    TVPConstColorAlphaBlend_a = TVP_const_alpha_fill_blend_a;

    TVPApplyColorMap65 = TVP_apply_color_map65;
    TVPApplyColorMap65_HDA = TVP_apply_color_map65_HDA;
    TVPApplyColorMap65_o = TVP_apply_color_map65_o;
    TVPApplyColorMap65_HDA_o = TVP_apply_color_map65_HDA_o;
    TVPApplyColorMap65_d = TVP_apply_color_map65_d;
    TVPApplyColorMap65_a = TVP_apply_color_map65_a;
    TVPApplyColorMap65_do = TVP_apply_color_map65_do;
    TVPApplyColorMap65_ao = TVP_apply_color_map65_ao;

    TVPApplyColorMap = TVP_apply_color_map;
    TVPApplyColorMap_HDA = TVP_apply_color_map_HDA;
    TVPApplyColorMap_o = TVP_apply_color_map_o;
    TVPApplyColorMap_HDA_o = TVP_apply_color_map_HDA_o;
    TVPApplyColorMap_d = TVP_apply_color_map_d;
    TVPApplyColorMap_a = TVP_apply_color_map_a;
    TVPApplyColorMap_do = TVP_apply_color_map_do;
    TVPApplyColorMap_ao = TVP_apply_color_map_ao;

    TVPRemoveConstOpacity = TVP_remove_const_opacity;
    TVPRemoveOpacity = TVP_remove_opacity;
    TVPRemoveOpacity_o = TVP_remove_opacity_o;
    TVPRemoveOpacity65 = TVP_remove_opacity65;
    TVPRemoveOpacity65_o = TVP_remove_opacity65_o;

    TVPMakeAlphaFromKey = TVP_make_alpha_from_key;
    TVPAlphaColorMat = TVP_alpha_color_mat;
    TVPConvertAdditiveAlphaToAlpha = TVP_convet_premulalpha_to_alpha;
    TVPConvertAlphaToAdditiveAlpha = TVP_convet_alpha_to_premulalpha;
    TVPBindMaskToMain = TVP_bind_mask_to_main;

    TVPSwapLine8 = TVP_swap_line8;
    TVPSwapLine32 = TVP_swap_line32;
    TVPReverse8 = TVP_reverse8;
    TVPReverse32 = TVP_reverse32;
    TVPDoGrayScale = TVP_do_gray_scale;
    TVPChBlurMulCopy65 = TVP_ch_blur_mul_copy65;
    TVPChBlurAddMulCopy65 = TVP_ch_blur_add_mul_copy65;
    TVPChBlurCopy65 = TVP_ch_blur_copy65;
    TVPChBlurMulCopy = TVP_ch_blur_mul_copy;
    TVPChBlurAddMulCopy = TVP_ch_blur_add_mul_copy;
    TVPChBlurCopy = TVP_ch_blur_copy;

    TVPPsInitTable();
}
