#ifndef TVP_FONT_SC_COVERAGE_H
#define TVP_FONT_SC_COVERAGE_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_SFNT_NAMES_H
#include FT_TRUETYPE_IDS_H
#include FT_TRUETYPE_TABLES_H

namespace FontScCoverage {

// Tier 1: 20 high-frequency core Simplified Chinese characters.
// All 20 MUST be present in the face's Unicode cmap to qualify as an SC
// primary face under font_priority=true.
static constexpr std::uint32_t kScCoreProbe[] = {
    0x8FD9, /* 这 */ 0x4EEC, /* 们 */ 0x8BF4, /* 说 */ 0x6CA1, /* 没 */
    0x5BF9, /* 对 */ 0x8BA9, /* 让 */ 0x8FD8, /* 还 */ 0x8FDB, /* 进 */
    0x7ED9, /* 给 */ 0x8FC7, /* 过 */ 0x4F1A, /* 会 */ 0x6765, /* 来 */
    0x7740, /* 着 */ 0x91CC, /* 里 */ 0x4E48, /* 么 */ 0x4E3A, /* 为 */
    0x79CD, /* 种 */ 0x6837, /* 样 */ 0x70B9, /* 点 */ 0x5934, /* 头 */
};

// Tier 2: 4 extended/rare Simplified Chinese characters.
// Used for candidate scoring/ranking rather than an all-or-nothing cliff,
// because FreeTypeFontRasterizer::ApplyFallbackFace attaches Noto Sans SC
// for per-glyph fallback of missing rare characters.
static constexpr std::uint32_t kScExtendedProbe[] = {
    0x9CB7, /* 鲷 */ 0x908B, /* 邋 */ 0x9062, /* 遢 */ 0x9AA4, /* 骤 */
};

// Full 24-character canonical probe set (Tier 1 + Tier 2).
static constexpr std::uint32_t kScCoverageProbe[] = {
    0x8FD9, /* 这 */ 0x4EEC, /* 们 */ 0x8BF4, /* 说 */ 0x6CA1, /* 没 */
    0x5BF9, /* 对 */ 0x8BA9, /* 让 */ 0x8FD8, /* 还 */ 0x8FDB, /* 进 */
    0x7ED9, /* 给 */ 0x8FC7, /* 过 */ 0x4F1A, /* 会 */ 0x6765, /* 来 */
    0x7740, /* 着 */ 0x91CC, /* 里 */ 0x4E48, /* 么 */ 0x4E3A, /* 为 */
    0x79CD, /* 种 */ 0x6837, /* 样 */ 0x70B9, /* 点 */ 0x5934, /* 头 */
    0x9CB7, /* 鲷 */ 0x908B, /* 邋 */ 0x9062, /* 遢 */ 0x9AA4, /* 骤 */
};

// OpenType OS/2 ulCodePageRange1 CJK bits.
static constexpr std::uint32_t kCodePageBitJp = 1u << 17; // CP932 JIS/Japan
static constexpr std::uint32_t kCodePageBitSc = 1u << 18; // CP936 Simplified Chinese
static constexpr std::uint32_t kCodePageBitKr = 1u << 19; // CP949 Korean Wansung
static constexpr std::uint32_t kCodePageBitTc = 1u << 20; // CP950 Traditional Chinese

enum class CjkRegion : std::uint8_t {
    Neutral = 0,
    SimplifiedChinese = 1,
    NonSimplifiedCjk = 2,
};

struct ScCoverageResult {
    bool eligible = false;
    CjkRegion region = CjkRegion::Neutral;
    std::uint8_t core_hits = 0;
    std::uint8_t extended_hits = 0;
    // Ranking score:
    //   SC-region + full Tier 2 (4/4):    104
    //   SC-region + partial Tier 2 (0-3): 100..103
    //   Neutral   + full Tier 2 (4/4):    14
    //   Neutral   + partial Tier 2 (0-3): 10..13
    //   Ineligible:                       0
    int score = 0;
};

namespace detail {

inline bool isAsciiAlnum(char c) noexcept {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9');
}

inline char toAsciiLower(char c) noexcept {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

inline void scanAsciiNameMarkers(std::string_view raw, bool &hasSc,
                                 bool &hasNonSc) {
    if(raw.empty()) return;
    std::string lower;
    lower.reserve(raw.size());
    for(char c : raw) lower.push_back(toAsciiLower(c));

    static constexpr std::string_view kScPhrases[] = {
        "cjk sc",          "cjk cn",          "han sans sc",
        "han serif sc",    "han sans cn",     "han serif cn",
        "hansanssc",       "hanserifsc",      "hansanscn",
        "hanserifcn",      "notosanssc",      "notoserifsc",
        "notosanscjksc",   "notoserifcjksc",  "sourcehansanssc",
        "sourcehanserifsc","sourcehansanscn", "sourcehanserifcn",
        "simsun",          "simhei",          "microsoft yahei",
        "msyh",            "pingfang sc",     "pingfangsc",
        "fangsong",        "kaiti",           "heiti sc",
        "heitisc",         "songti sc",       "songtisc",
        "adobeheiti",      "adobesong",       "adobekaiti",
        "adobefangsong",   "gb2312",          "gb18030",
    };
    static constexpr std::string_view kNonScPhrases[] = {
        "cjk jp",          "han sans jp",     "han serif jp",
        "hansansjp",       "hanserifjp",      "notosansjp",
        "notoserifjp",     "notosanscjkjp",   "notoserifcjkjp",
        "sourcehansansjp", "sourcehanserifjp","ms gothic",
        "msgothic",        "ms pgothic",      "mspgothic",
        "ms ui gothic",    "ms mincho",       "msmincho",
        "ms pmincho",      "mspmincho",       "yu gothic",
        "yugothic",        "yu mincho",       "yumincho",
        "meiryo",          "hiragino",        "ipaex",
        "ipagothic",       "ipamincho",       "kozuka",
        "vl gothic",       "takao",           "biz udgothic",
        "biz udmincho",    "cjk kr",          "han sans kr",
        "han serif kr",    "hansanskr",       "hanserifkr",
        "notosanskr",      "notoserifkr",     "notosanscjkkr",
        "notoserifcjkkr",  "sourcehansanskr", "sourcehanserifkr",
        "malgun",          "gulim",           "dotum",
        "batang",          "gungsuh",         "nanum",
        "apple sd gothic", "cjk tc",          "cjk hk",
        "han sans tc",     "han serif tc",    "han sans tw",
        "han sans hk",     "hansanstc",       "hanseriftc",
        "hansanshk",       "hanserifhk",      "notosanstc",
        "notoseriftc",     "notosanshk",      "notoserifhk",
        "notosanscjktc",   "notosanscjkhk",   "sourcehansanstc",
        "sourcehanseriftc","sourcehansanshk", "sourcehanserifhk",
        "sourcehansanstw", "sourcehanseriftw","mingliu",
        "pmingliu",        "microsoft jhenghei","msjh",
        "dfkai",           "biaukai",         "pingfang tc",
        "pingfangtc",      "pingfang hk",     "pingfanghk",
        "big5",
    };

    for(std::string_view phrase : kScPhrases) {
        if(lower.find(phrase) != std::string::npos) {
            hasSc = true;
            break;
        }
    }
    for(std::string_view phrase : kNonScPhrases) {
        if(lower.find(phrase) != std::string::npos) {
            hasNonSc = true;
            break;
        }
    }

    // Token-level check avoids substring false positives (e.g. "script",
    // "screen", "misc", "desc").
    std::size_t i = 0;
    while(i < lower.size()) {
        while(i < lower.size() && !isAsciiAlnum(lower[i])) ++i;
        const std::size_t start = i;
        while(i < lower.size() && isAsciiAlnum(lower[i])) ++i;
        if(i == start) continue;
        const std::string_view tok(lower.data() + start, i - start);
        if(tok == "sc" || tok == "cn" || tok == "chs" || tok == "hans" ||
           tok == "gb" || tok == "gbk" || tok == "gb2312" || tok == "gb18030") {
            hasSc = true;
        } else if(tok == "jp" || tok == "jpn" || tok == "jis" || tok == "kr" ||
                  tok == "kor" || tok == "korean" || tok == "hangul" ||
                  tok == "tc" || tok == "tw" || tok == "hk" || tok == "cht" ||
                  tok == "hant" || tok == "big5") {
            hasNonSc = true;
        }
    }
}

inline void scanUtf16BeNameMarkers(const FT_Byte *bytes, std::size_t byteLen,
                                   bool &hasSc, bool &hasNonSc) {
    if(!bytes || byteLen < 2u) return;
    const std::size_t codeUnits = byteLen / 2u;
    std::u16string u16;
    u16.reserve(codeUnits);
    std::string ascii;
    ascii.reserve(codeUnits);
    for(std::size_t k = 0; k < codeUnits; ++k) {
        const char16_t ch = static_cast<char16_t>(
            (static_cast<std::uint16_t>(bytes[k * 2u]) << 8u) |
            static_cast<std::uint16_t>(bytes[k * 2u + 1u]));
        u16.push_back(ch);
        if(ch < 0x80u) {
            ascii.push_back(static_cast<char>(ch));
        } else if(ch >= 0xFF01u && ch <= 0xFF5Eu) {
            // Normalize full-width ASCII (e.g. "ＭＳ ゴシック") for matching.
            ascii.push_back(static_cast<char>(ch - 0xFEE0u));
        } else {
            ascii.push_back(' ');
        }
    }
    scanAsciiNameMarkers(ascii, hasSc, hasNonSc);

    static constexpr std::u16string_view kScU16[] = {
        u"\x7B80\x4F53",             // 简体
        u"\x5B8B\x4F53",             // 宋体
        u"\x9ED1\x4F53",             // 黑体
        u"\x5FAE\x8F6F\x96C5\x9ED1", // 微软雅黑
        u"\x601D\x6E90\x9ED1\x4F53", // 思源黑体
        u"\x601D\x6E90\x5B8B\x4F53", // 思源宋体
    };
    static constexpr std::u16string_view kNonScU16[] = {
        u"\x30B4\x30B7\x30C3\x30AF", // ゴシック
        u"\x660E\x671D",             // 明朝
        u"\x30E1\x30A4\x30EA\x30AA", // メイリオ
        u"\x30D2\x30E9\x30AE\x30CE", // ヒラギノ
        u"\x6E90\x30CE",             // 源ノ
        u"\x7E41\x9AD4",             // 繁體
        u"\x6B63\x9ED1",             // 正黑
        u"\x7D30\x660E\x9AD4",       // 細明體
    };
    for(std::u16string_view marker : kScU16) {
        if(u16.find(marker) != std::u16string::npos) {
            hasSc = true;
            break;
        }
    }
    for(std::u16string_view marker : kNonScU16) {
        if(u16.find(marker) != std::u16string::npos) {
            hasNonSc = true;
            break;
        }
    }
}

inline CjkRegion classifyCjkRegion(FT_Face face) {
    bool hasScName = false;
    bool hasNonScName = false;

    if(face->family_name) {
        scanAsciiNameMarkers(face->family_name, hasScName, hasNonScName);
    }
    if(face->style_name) {
        scanAsciiNameMarkers(face->style_name, hasScName, hasNonScName);
    }
    if(const char *psName = FT_Get_Postscript_Name(face)) {
        scanAsciiNameMarkers(psName, hasScName, hasNonScName);
    }

    const FT_UInt nameCount = FT_Get_Sfnt_Name_Count(face);
    for(FT_UInt j = 0; j < nameCount; ++j) {
        FT_SfntName sfnt{};
        if(FT_Get_Sfnt_Name(face, j, &sfnt) != 0) continue;
        if(sfnt.name_id != TT_NAME_ID_FONT_FAMILY &&
           sfnt.name_id != TT_NAME_ID_FONT_SUBFAMILY &&
           sfnt.name_id != TT_NAME_ID_FULL_NAME &&
           sfnt.name_id != TT_NAME_ID_PS_NAME &&
           sfnt.name_id != 16u) {
            continue;
        }
        if(sfnt.platform_id == TT_PLATFORM_MICROSOFT &&
           sfnt.encoding_id == TT_MS_ID_UNICODE_CS) {
            scanUtf16BeNameMarkers(sfnt.string, sfnt.string_len, hasScName,
                                   hasNonScName);
        } else if(sfnt.platform_id == TT_PLATFORM_MACINTOSH &&
                  sfnt.encoding_id == TT_MAC_ID_ROMAN) {
            scanAsciiNameMarkers(
                std::string_view(reinterpret_cast<const char *>(sfnt.string),
                                 sfnt.string_len),
                hasScName, hasNonScName);
        }
    }

    if(hasNonScName && !hasScName) {
        return CjkRegion::NonSimplifiedCjk;
    }
    if(hasScName && !hasNonScName) {
        return CjkRegion::SimplifiedChinese;
    }

    const auto *os2 =
        static_cast<const TT_OS2 *>(FT_Get_Sfnt_Table(face, FT_SFNT_OS2));
    if(os2 && os2->version != 0xFFFFu && os2->version >= 1u) {
        const std::uint32_t cp1 =
            static_cast<std::uint32_t>(os2->ulCodePageRange1);
        const bool hasScBit = (cp1 & kCodePageBitSc) != 0u;
        const bool hasNonScBit =
            (cp1 & (kCodePageBitJp | kCodePageBitKr | kCodePageBitTc)) != 0u;
        if(hasScBit) {
            return CjkRegion::SimplifiedChinese;
        }
        if(hasNonScBit) {
            return CjkRegion::NonSimplifiedCjk;
        }
    }
    return CjkRegion::Neutral;
}

} // namespace detail

// Probes a scalable FreeType face for Simplified Chinese primary eligibility
// and ranking score:
// 1. OpenType region check (SFNT name table + OS/2 ulCodePageRange1) rejects
//    faces explicitly tagged as non-SC CJK (JP/KR/TC), even when they happen
//    to cover all 24 probe codepoints (e.g. JP pan-CJK fonts).
// 2. Tier 1 core probe (20 high-frequency SC chars) MUST pass 20/20.
// 3. Tier 2 extended probe (4 rare SC chars) ranks candidates rather than
//    imposing an all-or-nothing cliff, since Noto Sans SC is attached as
//    per-glyph FaceFallback.
inline ScCoverageResult probeSimplifiedChinese(FT_Face face) {
    ScCoverageResult result{};
    if(!face || !FT_IS_SCALABLE(face)) return result;
    if(!face->charmap || face->charmap->encoding != FT_ENCODING_UNICODE) {
        if(FT_Select_Charmap(face, FT_ENCODING_UNICODE) != 0) {
            return result;
        }
    }

    result.region = detail::classifyCjkRegion(face);
    if(result.region == CjkRegion::NonSimplifiedCjk) {
        return result;
    }

    for(const std::uint32_t cp : kScCoreProbe) {
        if(FT_Get_Char_Index(face, static_cast<FT_ULong>(cp)) != 0) {
            ++result.core_hits;
        }
    }
    constexpr std::uint8_t kCoreCount = static_cast<std::uint8_t>(
        sizeof(kScCoreProbe) / sizeof(kScCoreProbe[0]));
    if(result.core_hits < kCoreCount) {
        return result;
    }

    for(const std::uint32_t cp : kScExtendedProbe) {
        if(FT_Get_Char_Index(face, static_cast<FT_ULong>(cp)) != 0) {
            ++result.extended_hits;
        }
    }

    result.eligible = true;
    const int regionBase =
        (result.region == CjkRegion::SimplifiedChinese) ? 100 : 10;
    result.score = regionBase + static_cast<int>(result.extended_hits);
    return result;
}

inline bool faceCoversSimplifiedChinese(FT_Face face) {
    return probeSimplifiedChinese(face).eligible;
}

} // namespace FontScCoverage

#endif // TVP_FONT_SC_COVERAGE_H
