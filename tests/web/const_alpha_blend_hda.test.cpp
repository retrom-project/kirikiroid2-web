#include <cassert>
#include <cstdint>
#include <cstdio>
#include <vector>

using tjs_uint32 = uint32_t;
using tjs_int = int32_t;

#define TVP_GL_FUNC_DECL(ret, name, args) static ret name args

#include "production_const_alpha_blend.inc"

int main() {
    const std::vector<tjs_int> opacities = {0, 1, 64, 127, 128, 200, 254, 255};
    for(tjs_int len = 1; len <= 33; ++len) {
        for(tjs_int opa : opacities) {
            std::vector<tjs_uint32> dest(static_cast<size_t>(len));
            std::vector<tjs_uint32> src(static_cast<size_t>(len));
            std::vector<tjs_uint32> origAlpha(static_cast<size_t>(len));
            for(tjs_int i = 0; i < len; ++i) {
                const uint32_t da = (i % 3 == 0) ? 0xffu : ((i % 3 == 1) ? 0x80u : 0x00u);
                const uint32_t sa = (i & 1) ? 0x00u : 0x7fu;
                dest[static_cast<size_t>(i)] =
                    (da << 24) | ((uint32_t(i * 7) & 0xffu) << 16) |
                    ((uint32_t(i * 11) & 0xffu) << 8) | (uint32_t(i * 13) & 0xffu);
                src[static_cast<size_t>(i)] =
                    (sa << 24) | ((uint32_t(255 - i * 5) & 0xffu) << 16) |
                    ((uint32_t(255 - i * 3) & 0xffu) << 8) | (uint32_t(255 - i) & 0xffu);
                origAlpha[static_cast<size_t>(i)] = da << 24;
            }
            std::vector<tjs_uint32> expected = dest;
            TVPConstAlphaBlend_HDA_c(dest.data(), src.data(), len, opa);
            for(tjs_int i = 0; i < len; ++i) {
                const tjs_uint32 d = expected[static_cast<size_t>(i)];
                const tjs_uint32 s = src[static_cast<size_t>(i)];
                tjs_uint32 rb = d & 0x00ff00ffu;
                rb = (rb + ((((s & 0x00ff00ffu) - rb) * opa) >> 8)) & 0x00ff00ffu;
                const tjs_uint32 g =
                    ((d & 0x0000ff00u) +
                     ((((s & 0x0000ff00u) - (d & 0x0000ff00u)) * opa) >> 8)) &
                    0x0000ff00u;
                const tjs_uint32 want = origAlpha[static_cast<size_t>(i)] | rb | g;
                assert(dest[static_cast<size_t>(i)] == want);
                assert((dest[static_cast<size_t>(i)] & 0xff000000u) ==
                       origAlpha[static_cast<size_t>(i)]);
            }
        }
    }
    std::printf("const_alpha_blend_hda.test.cpp: all assertions passed\n");
    return 0;
}
