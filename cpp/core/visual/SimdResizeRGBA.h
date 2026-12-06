#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

#if defined(__wasm_simd128__)
#include <wasm_simd128.h>
#endif

// Separable bilinear (INTER_LINEAR) and nearest-neighbor RGBA8888 image
// resizers accelerated with WebAssembly SIMD128. Used in place of OpenCV's
// scalar HResizeNoVec/VResizeNoVec fallback on wasm32.
namespace tvp_simd {

struct LinearResizeScratch {
    int cachedSw = 0;
    int cachedDw = 0;
    std::vector<int> x0;
    std::vector<int> x1;
    std::vector<uint16_t> wx1;
#if defined(__wasm_simd128__)
    std::vector<v128_t> wxVec;
#endif
    std::vector<uint8_t> row0;
    std::vector<uint8_t> row1;

    void prepareX(int sw, int dw) {
        if(cachedSw == sw && cachedDw == dw)
            return;
        cachedSw = sw;
        cachedDw = dw;
        x0.resize(static_cast<size_t>(dw));
        x1.resize(static_cast<size_t>(dw));
        wx1.resize(static_cast<size_t>(dw));
        const double scale = static_cast<double>(sw) / static_cast<double>(dw);
        for(int dx = 0; dx < dw; ++dx) {
            const double sxf = (dx + 0.5) * scale - 0.5;
            int ix = static_cast<int>(std::floor(sxf));
            double frac = sxf - ix;
            if(ix < 0) {
                ix = 0;
                frac = 0.0;
            } else if(ix >= sw - 1) {
                ix = sw - 1;
                frac = 0.0;
            }
            x0[static_cast<size_t>(dx)] = ix * 4;
            x1[static_cast<size_t>(dx)] = (ix + 1 < sw ? ix + 1 : ix) * 4;
            wx1[static_cast<size_t>(dx)] =
                static_cast<uint16_t>(std::lrint(frac * 128.0));
        }
#if defined(__wasm_simd128__)
        const size_t pairs = static_cast<size_t>(dw / 2);
        wxVec.resize(pairs);
        for(size_t p = 0; p < pairs; ++p) {
            const uint16_t w0 = wx1[p * 2];
            const uint16_t w1 = wx1[p * 2 + 1];
            wxVec[p] = wasm_i16x8_make(w0, w0, w0, w0, w1, w1, w1, w1);
        }
#endif
    }

    void prepareRows(int dw) {
        const size_t bytes = static_cast<size_t>(dw) * 4u;
        if(row0.size() < bytes) {
            row0.resize(bytes);
            row1.resize(bytes);
        }
    }
};

inline void resizeHorizontalRowRGBA(const uint8_t *srow, uint8_t *hrow, int sw,
                                    int dw, const int *x0, const int *x1,
                                    const uint16_t *wx1
#if defined(__wasm_simd128__)
                                    ,
                                    const v128_t *wxVec
#endif
) {
    if(sw == dw) {
        std::memcpy(hrow, srow, static_cast<size_t>(dw) * 4u);
        return;
    }
    int dx = 0;
#if defined(__wasm_simd128__)
    const v128_t v64 = wasm_i16x8_splat(64);
    for(; dx + 4 <= dw; dx += 4) {
        const v128_t p0_a = wasm_u16x8_extend_low_u8x16(wasm_v128_load32_lane(
            srow + x0[dx + 1], wasm_v128_load32_zero(srow + x0[dx]), 1));
        const v128_t p1_a = wasm_u16x8_extend_low_u8x16(wasm_v128_load32_lane(
            srow + x1[dx + 1], wasm_v128_load32_zero(srow + x1[dx]), 1));
        const v128_t o_a = wasm_u16x8_shr(
            wasm_i16x8_add(
                wasm_i16x8_add(
                    wasm_i16x8_shl(p0_a, 7),
                    wasm_i16x8_mul(wasm_i16x8_sub(p1_a, p0_a), wxVec[dx >> 1])),
                v64),
            7);

        const v128_t p0_b = wasm_u16x8_extend_low_u8x16(wasm_v128_load32_lane(
            srow + x0[dx + 3], wasm_v128_load32_zero(srow + x0[dx + 2]), 1));
        const v128_t p1_b = wasm_u16x8_extend_low_u8x16(wasm_v128_load32_lane(
            srow + x1[dx + 3], wasm_v128_load32_zero(srow + x1[dx + 2]), 1));
        const v128_t o_b = wasm_u16x8_shr(
            wasm_i16x8_add(
                wasm_i16x8_add(wasm_i16x8_shl(p0_b, 7),
                               wasm_i16x8_mul(wasm_i16x8_sub(p1_b, p0_b),
                                              wxVec[(dx >> 1) + 1])),
                v64),
            7);

        wasm_v128_store(hrow + dx * 4, wasm_u8x16_narrow_i16x8(o_a, o_b));
    }
    for(; dx + 2 <= dw; dx += 2) {
        const v128_t p0_u8 = wasm_v128_load32_lane(
            srow + x0[dx + 1], wasm_v128_load32_zero(srow + x0[dx]), 1);
        const v128_t p1_u8 = wasm_v128_load32_lane(
            srow + x1[dx + 1], wasm_v128_load32_zero(srow + x1[dx]), 1);
        const v128_t p0 = wasm_u16x8_extend_low_u8x16(p0_u8);
        const v128_t p1 = wasm_u16x8_extend_low_u8x16(p1_u8);
        const v128_t vw = wxVec[dx >> 1];
        const v128_t interp = wasm_u16x8_shr(
            wasm_i16x8_add(
                wasm_i16x8_add(wasm_i16x8_shl(p0, 7),
                               wasm_i16x8_mul(wasm_i16x8_sub(p1, p0), vw)),
                v64),
            7);
        const v128_t packed = wasm_u8x16_narrow_i16x8(interp, interp);
        wasm_v128_store64_lane(hrow + dx * 4, packed, 0);
    }
#endif
    for(; dx < dw; ++dx) {
        const uint8_t *p0 = srow + x0[dx];
        const uint8_t *p1 = srow + x1[dx];
        const int w = static_cast<int>(wx1[dx]);
        uint8_t *out = hrow + dx * 4;
        out[0] = static_cast<uint8_t>(
            ((static_cast<int>(p0[0]) << 7) +
             (static_cast<int>(p1[0]) - static_cast<int>(p0[0])) * w + 64) >>
            7);
        out[1] = static_cast<uint8_t>(
            ((static_cast<int>(p0[1]) << 7) +
             (static_cast<int>(p1[1]) - static_cast<int>(p0[1])) * w + 64) >>
            7);
        out[2] = static_cast<uint8_t>(
            ((static_cast<int>(p0[2]) << 7) +
             (static_cast<int>(p1[2]) - static_cast<int>(p0[2])) * w + 64) >>
            7);
        out[3] = static_cast<uint8_t>(
            ((static_cast<int>(p0[3]) << 7) +
             (static_cast<int>(p1[3]) - static_cast<int>(p0[3])) * w + 64) >>
            7);
    }
}

inline void blendVerticalRowRGBA(const uint8_t *r0, const uint8_t *r1,
                                 uint8_t *dst, int bytes, int wy1) {
    if(wy1 == 0) {
        std::memcpy(dst, r0, static_cast<size_t>(bytes));
        return;
    }
    if(wy1 == 128) {
        std::memcpy(dst, r1, static_cast<size_t>(bytes));
        return;
    }
    int i = 0;
#if defined(__wasm_simd128__)
    const v128_t vw = wasm_i16x8_splat(static_cast<int16_t>(wy1));
    const v128_t v64 = wasm_i16x8_splat(64);
    for(; i + 16 <= bytes; i += 16) {
        const v128_t a = wasm_v128_load(r0 + i);
        const v128_t b = wasm_v128_load(r1 + i);
        const v128_t aLo = wasm_u16x8_extend_low_u8x16(a);
        const v128_t bLo = wasm_u16x8_extend_low_u8x16(b);
        const v128_t oLo = wasm_u16x8_shr(
            wasm_i16x8_add(
                wasm_i16x8_add(wasm_i16x8_shl(aLo, 7),
                               wasm_i16x8_mul(wasm_i16x8_sub(bLo, aLo), vw)),
                v64),
            7);
        const v128_t aHi = wasm_u16x8_extend_high_u8x16(a);
        const v128_t bHi = wasm_u16x8_extend_high_u8x16(b);
        const v128_t oHi = wasm_u16x8_shr(
            wasm_i16x8_add(
                wasm_i16x8_add(wasm_i16x8_shl(aHi, 7),
                               wasm_i16x8_mul(wasm_i16x8_sub(bHi, aHi), vw)),
                v64),
            7);
        wasm_v128_store(dst + i, wasm_u8x16_narrow_i16x8(oLo, oHi));
    }
#endif
    for(; i < bytes; ++i) {
        const int a = r0[i];
        const int b = r1[i];
        dst[i] = static_cast<uint8_t>(((a << 7) + (b - a) * wy1 + 64) >> 7);
    }
}

inline void ResizeLinearRGBA(const uint8_t *src, int spitch, int sw, int sh,
                             uint8_t *dst, int dpitch, int dw, int dh) {
    if(sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0)
        return;
    const int rowBytes = dw * 4;
    if(sw == dw && sh == dh) {
        for(int y = 0; y < dh; ++y) {
            std::memcpy(dst + static_cast<ptrdiff_t>(y) * dpitch,
                        src + static_cast<ptrdiff_t>(y) * spitch,
                        static_cast<size_t>(rowBytes));
        }
        return;
    }

    thread_local LinearResizeScratch scratch;
    scratch.prepareX(sw, dw);
    scratch.prepareRows(dw);

    const int *x0 = scratch.x0.data();
    const int *x1 = scratch.x1.data();
    const uint16_t *wx1 = scratch.wx1.data();
#if defined(__wasm_simd128__)
    const v128_t *wxVec = scratch.wxVec.data();
#endif
    uint8_t *buf0 = scratch.row0.data();
    uint8_t *buf1 = scratch.row1.data();
    int cachedY0 = -1;
    int cachedY1 = -1;

    const double yscale = static_cast<double>(sh) / static_cast<double>(dh);
    for(int dy = 0; dy < dh; ++dy) {
        const double syf = (dy + 0.5) * yscale - 0.5;
        int sy0 = static_cast<int>(std::floor(syf));
        double frac = syf - sy0;
        if(sy0 < 0) {
            sy0 = 0;
            frac = 0.0;
        } else if(sy0 >= sh - 1) {
            sy0 = sh - 1;
            frac = 0.0;
        }
        const int sy1 = (sy0 + 1 < sh) ? (sy0 + 1) : sy0;
        const int wy1 = static_cast<int>(std::lrint(frac * 128.0));

        if(sy0 == cachedY1 && sy0 != cachedY0) {
            std::swap(buf0, buf1);
            std::swap(cachedY0, cachedY1);
        }
        if(cachedY0 != sy0) {
            resizeHorizontalRowRGBA(src + static_cast<ptrdiff_t>(sy0) * spitch,
                                    buf0, sw, dw, x0, x1, wx1
#if defined(__wasm_simd128__)
                                    ,
                                    wxVec
#endif
            );
            cachedY0 = sy0;
        }
        uint8_t *drow = dst + static_cast<ptrdiff_t>(dy) * dpitch;
        if(wy1 == 0 || sy1 == sy0) {
            std::memcpy(drow, buf0, static_cast<size_t>(rowBytes));
        } else {
            if(cachedY1 != sy1) {
                resizeHorizontalRowRGBA(
                    src + static_cast<ptrdiff_t>(sy1) * spitch, buf1, sw, dw,
                    x0, x1, wx1
#if defined(__wasm_simd128__)
                    ,
                    wxVec
#endif
                );
                cachedY1 = sy1;
            }
            blendVerticalRowRGBA(buf0, buf1, drow, rowBytes, wy1);
        }
    }
}

inline void ResizeNearestRGBA(const uint8_t *src, int spitch, int sw, int sh,
                              uint8_t *dst, int dpitch, int dw, int dh) {
    if(sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0)
        return;
    thread_local std::vector<int> xMap;
    xMap.resize(static_cast<size_t>(dw));
    const double xscale = static_cast<double>(sw) / static_cast<double>(dw);
    for(int dx = 0; dx < dw; ++dx) {
        int sx = static_cast<int>(std::floor(dx * xscale));
        if(sx >= sw)
            sx = sw - 1;
        xMap[static_cast<size_t>(dx)] = sx;
    }
    const double yscale = static_cast<double>(sh) / static_cast<double>(dh);
    for(int dy = 0; dy < dh; ++dy) {
        int sy = static_cast<int>(std::floor(dy * yscale));
        if(sy >= sh)
            sy = sh - 1;
        const auto *srow = reinterpret_cast<const uint32_t *>(
            src + static_cast<ptrdiff_t>(sy) * spitch);
        auto *drow = reinterpret_cast<uint32_t *>(
            dst + static_cast<ptrdiff_t>(dy) * dpitch);
        for(int dx = 0; dx < dw; ++dx) {
            drow[dx] = srow[xMap[static_cast<size_t>(dx)]];
        }
    }
}

} // namespace tvp_simd
