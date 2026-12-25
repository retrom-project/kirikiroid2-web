#ifndef TVP_FONT_SC_COVERAGE_H
#define TVP_FONT_SC_COVERAGE_H

#include <cstdint>
#include <ft2build.h>
#include FT_FREETYPE_H

namespace FontScCoverage {

static constexpr std::uint32_t kScCoverageProbe[] = {
    0x8FD9, /* 这 */ 0x4EEC, /* 们 */ 0x8BF4, /* 说 */ 0x6CA1, /* 没 */
    0x5BF9, /* 对 */ 0x8BA9, /* 让 */ 0x8FD8, /* 还 */ 0x8FDB, /* 进 */
    0x7ED9, /* 给 */ 0x8FC7, /* 过 */ 0x4F1A, /* 会 */ 0x6765, /* 来 */
    0x7740, /* 着 */ 0x91CC, /* 里 */ 0x4E48, /* 么 */ 0x4E3A, /* 为 */
    0x79CD, /* 种 */ 0x6837, /* 样 */ 0x70B9, /* 点 */ 0x5934, /* 头 */
    0x9CB7, /* 鲷 */ 0x908B, /* 邋 */ 0x9062, /* 遢 */ 0x9AA4, /* 骤 */
};

// Probes whether a scalable FreeType face natively covers Simplified Chinese
// across the canonical 24-codepoint probe set.
inline bool faceCoversSimplifiedChinese(FT_Face face) {
    if(!face || !FT_IS_SCALABLE(face)) return false;
    if(!face->charmap || face->charmap->encoding != FT_ENCODING_UNICODE) {
        if(FT_Select_Charmap(face, FT_ENCODING_UNICODE) != 0) {
            return false;
        }
    }
    for(const std::uint32_t cp : kScCoverageProbe) {
        if(FT_Get_Char_Index(face, static_cast<FT_ULong>(cp)) == 0) {
            return false;
        }
    }
    return true;
}

} // namespace FontScCoverage

#endif // TVP_FONT_SC_COVERAGE_H
