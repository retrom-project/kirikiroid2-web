#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_SFNT_NAMES_H
#include FT_TRUETYPE_IDS_H

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include "font_system_fixture.h"
#include "cpp/core/visual/FontNameCandidates.h"
#include "cpp/core/visual/FontScCoverage.h"

namespace {

void require(bool cond, const char *msg) {
    if(!cond) throw std::runtime_error(msg);
}

void pushU16(std::vector<std::uint8_t> &buf, std::uint16_t v) {
    buf.push_back(static_cast<std::uint8_t>((v >> 8) & 0xFF));
    buf.push_back(static_cast<std::uint8_t>(v & 0xFF));
}

void pushI16(std::vector<std::uint8_t> &buf, std::int16_t v) {
    pushU16(buf, static_cast<std::uint16_t>(v));
}

void pushU32(std::vector<std::uint8_t> &buf, std::uint32_t v) {
    buf.push_back(static_cast<std::uint8_t>((v >> 24) & 0xFF));
    buf.push_back(static_cast<std::uint8_t>((v >> 16) & 0xFF));
    buf.push_back(static_cast<std::uint8_t>((v >> 8) & 0xFF));
    buf.push_back(static_cast<std::uint8_t>(v & 0xFF));
}

void writeU32At(std::vector<std::uint8_t> &buf, std::size_t off, std::uint32_t v) {
    buf[off + 0] = static_cast<std::uint8_t>((v >> 24) & 0xFF);
    buf[off + 1] = static_cast<std::uint8_t>((v >> 16) & 0xFF);
    buf[off + 2] = static_cast<std::uint8_t>((v >> 8) & 0xFF);
    buf[off + 3] = static_cast<std::uint8_t>(v & 0xFF);
}

std::uint32_t sfntChecksum(const std::vector<std::uint8_t> &data) {
    std::uint32_t sum = 0;
    const std::size_t padded = (data.size() + 3u) & ~std::size_t(3u);
    for(std::size_t i = 0; i < padded; i += 4) {
        std::uint32_t word = 0;
        for(std::size_t j = 0; j < 4; ++j) {
            const std::uint8_t b = (i + j < data.size()) ? data[i + j] : 0u;
            word = (word << 8) | b;
        }
        sum += word;
    }
    return sum;
}

std::vector<std::uint8_t> buildSyntheticTtf(const std::string &familyName,
                                            std::vector<std::uint16_t> cps,
                                            std::uint32_t codePageRange1 = 0x00040001u) {
    std::sort(cps.begin(), cps.end());
    cps.erase(std::unique(cps.begin(), cps.end()), cps.end());
    cps.erase(std::remove_if(cps.begin(), cps.end(),
                             [](std::uint16_t cp) { return cp == 0 || cp == 0xFFFF; }),
              cps.end());
    const std::uint16_t numGlyphs = static_cast<std::uint16_t>(1 + cps.size());

    // Build simple 4-point box glyphs for every glyph ID (space is empty).
    std::vector<std::uint8_t> glyf;
    std::vector<std::uint32_t> locaOffsets;
    locaOffsets.reserve(numGlyphs + 1);
    std::vector<std::uint8_t> hmtx;
    auto appendGlyph = [&](bool empty, std::int16_t xMax, std::uint16_t adv, std::int16_t lsb) {
        locaOffsets.push_back(static_cast<std::uint32_t>(glyf.size()));
        pushU16(hmtx, adv);
        pushI16(hmtx, lsb);
        if(empty) return;
        const std::int16_t xMin = 50, yMin = 0, yMax = 750;
        pushI16(glyf, 1); // numberOfContours
        pushI16(glyf, xMin);
        pushI16(glyf, yMin);
        pushI16(glyf, xMax);
        pushI16(glyf, yMax);
        pushU16(glyf, 3); // endPtsOfContours[0]
        pushU16(glyf, 0); // instructionLength
        for(int k = 0; k < 4; ++k) glyf.push_back(0x01); // on-curve, 16-bit deltas
        pushI16(glyf, xMin);
        pushI16(glyf, static_cast<std::int16_t>(xMax - xMin));
        pushI16(glyf, 0);
        pushI16(glyf, static_cast<std::int16_t>(-(xMax - xMin)));
        pushI16(glyf, yMin);
        pushI16(glyf, 0);
        pushI16(glyf, static_cast<std::int16_t>(yMax - yMin));
        pushI16(glyf, 0);
        while(glyf.size() % 4 != 0) glyf.push_back(0);
    };
    appendGlyph(false, 450, 500, 50); // glyph 0: .notdef
    for(std::uint16_t cp : cps) {
        if(cp == 0x20) {
            appendGlyph(true, 0, 300, 0);
        } else if(cp <= 0x7E) {
            appendGlyph(false, 510, 550, 40);
        } else {
            appendGlyph(false, 950, 1000, 50);
        }
    }
    locaOffsets.push_back(static_cast<std::uint32_t>(glyf.size()));
    if(glyf.empty()) glyf.resize(4, 0);

    std::vector<std::uint8_t> loca;
    for(std::uint32_t off : locaOffsets) pushU32(loca, off);

    // Build format 4 cmap (Platform 3, Encoding 1).
    struct Seg {
        std::uint16_t start, end;
        std::int16_t delta;
    };
    std::vector<Seg> segs;
    for(std::size_t i = 0; i < cps.size();) {
        const std::uint16_t start = cps[i];
        const std::uint16_t firstGid = static_cast<std::uint16_t>(i + 1);
        std::size_t j = i + 1;
        while(j < cps.size() && cps[j] == static_cast<std::uint16_t>(cps[j - 1] + 1)) ++j;
        const std::uint16_t end = cps[j - 1];
        const std::int16_t delta = static_cast<std::int16_t>((firstGid - start) & 0xFFFF);
        segs.push_back({start, end, delta});
        i = j;
    }
    segs.push_back({0xFFFF, 0xFFFF, 1});
    const std::uint16_t segCount = static_cast<std::uint16_t>(segs.size());
    std::uint16_t maxPow2 = 1, entrySelector = 0;
    while(maxPow2 * 2 <= segCount) { maxPow2 *= 2; ++entrySelector; }
    const std::uint16_t searchRange = static_cast<std::uint16_t>(maxPow2 * 2);
    const std::uint16_t segCountX2 = static_cast<std::uint16_t>(segCount * 2);
    const std::uint16_t rangeShift = static_cast<std::uint16_t>(segCountX2 - searchRange);
    const std::uint16_t subLen = static_cast<std::uint16_t>(16 + 8 * segCount);

    std::vector<std::uint8_t> cmap;
    pushU16(cmap, 0); // version
    pushU16(cmap, 1); // numTables
    pushU16(cmap, 3); // platformID = Windows
    pushU16(cmap, 1); // encodingID = Unicode BMP
    pushU32(cmap, 12); // offset
    pushU16(cmap, 4); // format 4
    pushU16(cmap, subLen);
    pushU16(cmap, 0); // language
    pushU16(cmap, segCountX2);
    pushU16(cmap, searchRange);
    pushU16(cmap, entrySelector);
    pushU16(cmap, rangeShift);
    for(const auto &s : segs) pushU16(cmap, s.end);
    pushU16(cmap, 0); // reservedPad
    for(const auto &s : segs) pushU16(cmap, s.start);
    for(const auto &s : segs) pushI16(cmap, s.delta);
    for(std::size_t k = 0; k < segs.size(); ++k) pushU16(cmap, 0);

    // Build name table (Platform 3, Encoding 1, Lang 0x0409, Name IDs 1,2,4,6).
    auto encodeUtf16Be = [](const std::string &s) {
        std::vector<std::uint8_t> out;
        for(unsigned char ch : s) {
            out.push_back(0);
            out.push_back(ch);
        }
        return out;
    };
    const std::pair<std::uint16_t, std::string> nameEntries[] = {
        {1, familyName}, {2, "Regular"}, {4, familyName}, {6, familyName},
    };
    std::vector<std::uint8_t> nameTable;
    std::vector<std::uint8_t> strStorage;
    pushU16(nameTable, 0);
    pushU16(nameTable, 4);
    pushU16(nameTable, static_cast<std::uint16_t>(6 + 4 * 12));
    for(const auto &e : nameEntries) {
        const auto bytes = encodeUtf16Be(e.second);
        pushU16(nameTable, 3); // Windows
        pushU16(nameTable, 1); // Unicode BMP
        pushU16(nameTable, 0x0409); // en-US
        pushU16(nameTable, e.first);
        pushU16(nameTable, static_cast<std::uint16_t>(bytes.size()));
        pushU16(nameTable, static_cast<std::uint16_t>(strStorage.size()));
        strStorage.insert(strStorage.end(), bytes.begin(), bytes.end());
    }
    nameTable.insert(nameTable.end(), strStorage.begin(), strStorage.end());

    // Build head (54B), hhea (36B), maxp (32B), OS/2 (86B), post (32B).
    std::vector<std::uint8_t> head;
    pushU32(head, 0x00010000);
    pushU32(head, 0x00010000);
    pushU32(head, 0); // checkSumAdjustment
    pushU32(head, 0x5F0F3CF5);
    pushU16(head, 0x0003);
    pushU16(head, 1000); // unitsPerEm
    for(int k = 0; k < 4; ++k) pushU32(head, 0); // created, modified
    pushI16(head, 0); pushI16(head, -200); pushI16(head, 1000); pushI16(head, 800);
    pushU16(head, 0); // macStyle
    pushU16(head, 8); // lowestRecPPEM
    pushI16(head, 2); // fontDirectionHint
    pushI16(head, 1); // indexToLocFormat = long
    pushI16(head, 0); // glyphDataFormat

    std::vector<std::uint8_t> hhea;
    pushU32(hhea, 0x00010000);
    pushI16(hhea, 800); pushI16(hhea, -200); pushI16(hhea, 0);
    pushU16(hhea, 1000);
    pushI16(hhea, 0); pushI16(hhea, 0); pushI16(hhea, 950);
    pushI16(hhea, 1); pushI16(hhea, 0); pushI16(hhea, 0);
    for(int k = 0; k < 4; ++k) pushI16(hhea, 0);
    pushI16(hhea, 0);
    pushU16(hhea, numGlyphs);

    std::vector<std::uint8_t> maxp;
    pushU32(maxp, 0x00010000);
    pushU16(maxp, numGlyphs);
    pushU16(maxp, 4); pushU16(maxp, 1); pushU16(maxp, 0); pushU16(maxp, 0);
    pushU16(maxp, 2);
    for(int k = 0; k < 8; ++k) pushU16(maxp, 0);

    std::vector<std::uint8_t> os2;
    pushU16(os2, 1); // version 1
    pushI16(os2, 1000);
    pushU16(os2, 400); pushU16(os2, 5); pushU16(os2, 0);
    pushI16(os2, 650); pushI16(os2, 600); pushI16(os2, 0); pushI16(os2, 75);
    pushI16(os2, 650); pushI16(os2, 600); pushI16(os2, 0); pushI16(os2, 350);
    pushI16(os2, 50); pushI16(os2, 300); pushI16(os2, 0);
    for(int k = 0; k < 10; ++k) os2.push_back(0);
    pushU32(os2, 0); pushU32(os2, 1u << 27); pushU32(os2, 0); pushU32(os2, 0);
    os2.push_back('R'); os2.push_back('T'); os2.push_back('R'); os2.push_back('M');
    pushU16(os2, 0x0040);
    pushU16(os2, cps.empty() ? 0x20 : cps.front());
    pushU16(os2, cps.empty() ? 0x20 : cps.back());
    pushI16(os2, 800); pushI16(os2, -200); pushI16(os2, 0);
    pushU16(os2, 800); pushU16(os2, 200);
    pushU32(os2, codePageRange1); pushU32(os2, 0);

    std::vector<std::uint8_t> post;
    pushU32(post, 0x00030000);
    for(int k = 0; k < 7; ++k) pushU32(post, 0);

    std::map<std::string, std::vector<std::uint8_t>> tables;
    tables["OS/2"] = std::move(os2);
    tables["cmap"] = std::move(cmap);
    tables["glyf"] = std::move(glyf);
    tables["head"] = std::move(head);
    tables["hhea"] = std::move(hhea);
    tables["hmtx"] = std::move(hmtx);
    tables["loca"] = std::move(loca);
    tables["maxp"] = std::move(maxp);
    tables["name"] = std::move(nameTable);
    tables["post"] = std::move(post);

    const std::uint16_t numTables = static_cast<std::uint16_t>(tables.size());
    std::uint16_t tPow = 1, tSel = 0;
    while(tPow * 2 <= numTables) { tPow *= 2; ++tSel; }
    std::vector<std::uint8_t> out;
    pushU32(out, 0x00010000);
    pushU16(out, numTables);
    pushU16(out, static_cast<std::uint16_t>(tPow * 16));
    pushU16(out, tSel);
    pushU16(out, static_cast<std::uint16_t>(numTables * 16 - tPow * 16));

    std::uint32_t dataOffset = static_cast<std::uint32_t>(12 + 16 * numTables);
    std::size_t headOffset = 0;
    for(const auto &kv : tables) {
        for(int k = 0; k < 4; ++k) out.push_back(static_cast<std::uint8_t>(kv.first[k]));
        pushU32(out, sfntChecksum(kv.second));
        pushU32(out, dataOffset);
        pushU32(out, static_cast<std::uint32_t>(kv.second.size()));
        if(kv.first == "head") headOffset = dataOffset;
        dataOffset += static_cast<std::uint32_t>((kv.second.size() + 3u) & ~std::size_t(3u));
    }
    for(const auto &kv : tables) {
        out.insert(out.end(), kv.second.begin(), kv.second.end());
        while(out.size() % 4 != 0) out.push_back(0);
    }
    const std::uint32_t adjust = 0xB1B0AFBAu - sfntChecksum(out);
    writeU32At(out, headOffset + 8, adjust);
    return out;
}

std::vector<std::uint8_t> buildSyntheticTtc(
    const std::vector<std::vector<std::uint8_t>> &fonts) {
    std::vector<std::uint8_t> out;
    out.push_back('t'); out.push_back('t'); out.push_back('c'); out.push_back('f');
    pushU32(out, 0x00010000);
    pushU32(out, static_cast<std::uint32_t>(fonts.size()));
    std::uint32_t cursor = static_cast<std::uint32_t>(12 + 4 * fonts.size());
    std::vector<std::uint32_t> bases;
    for(const auto &f : fonts) {
        bases.push_back(cursor);
        pushU32(out, cursor);
        cursor += static_cast<std::uint32_t>((f.size() + 3u) & ~std::size_t(3u));
    }
    for(std::size_t fi = 0; fi < fonts.size(); ++fi) {
        std::vector<std::uint8_t> copy = fonts[fi];
        const std::uint16_t numTables = static_cast<std::uint16_t>(
            (copy[4] << 8) | copy[5]);
        for(std::uint16_t t = 0; t < numTables; ++t) {
            const std::size_t rec = 12 + t * 16;
            const std::uint32_t oldOff =
                (static_cast<std::uint32_t>(copy[rec + 8]) << 24) |
                (static_cast<std::uint32_t>(copy[rec + 9]) << 16) |
                (static_cast<std::uint32_t>(copy[rec + 10]) << 8) |
                static_cast<std::uint32_t>(copy[rec + 11]);
            writeU32At(copy, rec + 8, oldOff + bases[fi]);
        }
        out.insert(out.end(), copy.begin(), copy.end());
        while(out.size() % 4 != 0) out.push_back(0);
    }
    return out;
}

std::vector<std::uint8_t> readBinaryFile(const std::string &path) {
    std::ifstream in(path, std::ios::binary);
    require(in.good(), "failed to read real font file");
    return std::vector<std::uint8_t>(std::istreambuf_iterator<char>(in), {});
}

std::vector<std::uint16_t> decodeUtf8ToBmp(const char *utf8) {
    std::vector<std::uint16_t> out;
    const auto *p = reinterpret_cast<const std::uint8_t *>(utf8);
    while(*p) {
        std::uint32_t cp = 0;
        if((*p & 0x80u) == 0) {
            cp = *p++;
        } else if((*p & 0xE0u) == 0xC0u) {
            cp = ((*p & 0x1Fu) << 6) | (p[1] & 0x3Fu);
            p += 2;
        } else if((*p & 0xF0u) == 0xE0u) {
            cp = ((*p & 0x0Fu) << 12) | ((p[1] & 0x3Fu) << 6) | (p[2] & 0x3Fu);
            p += 3;
        } else {
            throw std::runtime_error("unexpected non-BMP char in test string");
        }
        out.push_back(static_cast<std::uint16_t>(cp));
    }
    return out;
}

} // namespace

// Production-seam fixture: exercises real FreeType + FontScCoverage +
// FontImpl registration/caching + FontSystem::GetBeingFont +
// FreeTypeFontRasterizer::ApplyFallbackFace + TVPGetPrerenderedMappedFont.
struct tTJSBinaryStream {};
struct TVPFontNamePathInfo {
    ttstr Path;
    std::function<tTJSBinaryStream *(TVPFontNamePathInfo *)> Getter;
    int Index{};
    bool CoversSimplifiedChinese = false;
    int ScCoverageScore = 0;
    bool IsInternalFallback = false;
    std::shared_ptr<std::vector<std::uint8_t>> Bytes;
};

struct RegisteredFontMap {
    std::map<ttstr, TVPFontNamePathInfo> entries;
    void Add(const ttstr &k, const TVPFontNamePathInfo &v) { entries[k] = v; }
    TVPFontNamePathInfo *Find(const ttstr &k) {
        auto it = entries.find(k);
        return it == entries.end() ? nullptr : &it->second;
    }
    struct Iterator {
        std::map<ttstr, TVPFontNamePathInfo>::iterator it, end;
        bool IsNull() const { return it == end; }
        const ttstr &GetKey() const { return it->first; }
        Iterator &operator++() { ++it; return *this; }
    };
    Iterator GetFirst() { return {entries.begin(), entries.end()}; }
};

static FT_Library gFT = nullptr;
static RegisteredFontMap TVPFontNames;
static ttstr gDefaultFontName;
static bool gFontPriority = false;
static int gProbeCount = 0;
static std::vector<std::uint8_t> gNotoBytes;
static bool gNotoLoaded = false;

const ttstr &TVPGetDefaultFontName() { return gDefaultFontName; }
void TVPGetAllFontList(std::vector<ttstr> &list) {
    for(auto &kv : TVPFontNames.entries) list.push_back(kv.first);
}
bool TVPWebTextHookFontPriority() { return gFontPriority; }

TVPFontNamePathInfo *TVPFindFont(const ttstr &fontname) {
    TVPFontNamePathInfo *info = nullptr;
    if(!fontname.IsEmpty() && fontname.c_str()[0] == TJS_W('@')) {
        info = TVPFontNames.Find(ttstr(fontname.c_str() + 1));
    }
    if(!info) info = TVPFontNames.Find(fontname);
    return info;
}

bool TVPHasRegisteredFont(const ttstr &name) {
    return TVPFindFont(name) != nullptr;
}

#include "production-font-impl-sc.h"

static int registerFontBytes(const std::vector<std::uint8_t> &bytes,
                             const ttstr &path,
                             bool isInternalFallback = false) {
    auto shared = std::make_shared<std::vector<std::uint8_t>>(bytes);
    FT_Face face = nullptr;
    if(FT_New_Memory_Face(gFT, shared->data(), static_cast<FT_Long>(shared->size()), 0, &face)) {
        return 0;
    }
    int nFaces = static_cast<int>(face->num_faces);
    int added = 0;
    for(int i = 0; i < nFaces; ++i) {
        if(i > 0) {
            if(FT_New_Memory_Face(gFT, shared->data(), static_cast<FT_Long>(shared->size()), i, &face)) {
                continue;
            }
        }
        if(FT_IS_SCALABLE(face)) {
            ++gProbeCount;
            const FontScCoverage::ScCoverageResult scProbe =
                FontScCoverage::probeSimplifiedChinese(face);
            const bool coversSC = scProbe.eligible;
            const int scScore = scProbe.score;
            const FT_UInt nameCount = FT_Get_Sfnt_Name_Count(face);
            for(FT_UInt j = 0; j < nameCount; ++j) {
                FT_SfntName name{};
                if(FT_Get_Sfnt_Name(face, j, &name)) continue;
                if(name.name_id != TT_NAME_ID_FONT_FAMILY &&
                   name.name_id != TT_NAME_ID_FULL_NAME) continue;
                if(name.platform_id != TT_PLATFORM_MICROSOFT) continue;
                if(name.encoding_id != TT_MS_ID_UNICODE_CS) continue;
                std::u16string u16;
                const int len = name.string_len / 2;
                u16.resize(len);
                for(int k = 0; k < len; ++k) {
                    u16[k] = static_cast<char16_t>((name.string[k * 2] << 8) | name.string[k * 2 + 1]);
                }
                TVPFontNamePathInfo info;
                info.Path = path;
                info.Index = i;
                info.CoversSimplifiedChinese = coversSC;
                info.ScCoverageScore = scScore;
                info.IsInternalFallback = isInternalFallback;
                info.Bytes = shared;
                TVPRegisterFontFace(ttstr(u16), info);
            }
            if(face->family_name) {
                TVPFontNamePathInfo info;
                info.Path = path;
                info.Index = i;
                info.CoversSimplifiedChinese = coversSC;
                info.ScCoverageScore = scScore;
                info.IsInternalFallback = isInternalFallback;
                info.Bytes = shared;
                TVPRegisterFontFace(ttstr(face->family_name), info);
            }
            ++added;
        }
        FT_Done_Face(face);
    }
    return added;
}

ttstr TVPLoadWebCjkFallbackFont() {
    const ttstr family(TJS_W("Noto Sans SC"));
    if(TVPHasRegisteredFont(family)) return family;
    if(gNotoLoaded) return {};
    gNotoLoaded = true;
    if(!gNotoBytes.empty()) {
        registerFontBytes(gNotoBytes, ttstr(TJS_W("NotoSansSC-Regular.otf")), false);
    }
    return TVPHasRegisteredFont(family) ? family : ttstr();
}

#include "cpp/core/visual/FontSystem.cpp"
#include "production-prerendered-seam.h"
#include "production-rasterizer-fallback-seam.h"

struct OpenFaceHandle {
    FT_Face face = nullptr;
    std::shared_ptr<std::vector<std::uint8_t>> bytes;
    ttstr name;
    ~OpenFaceHandle() {
        if(face) FT_Done_Face(face);
    }
};

static std::unique_ptr<OpenFaceHandle> openRegisteredFace(const ttstr &requested) {
    TVPFontNamePathInfo *info = TVPFindFont(requested);
    require(info != nullptr && info->Bytes != nullptr, "registered font face not found");
    auto handle = std::make_unique<OpenFaceHandle>();
    handle->bytes = info->Bytes;
    handle->name = requested;
    require(FT_New_Memory_Face(gFT, info->Bytes->data(),
                               static_cast<FT_Long>(info->Bytes->size()),
                               info->Index, &handle->face) == 0,
            "FT_New_Memory_Face failed for registered font");
    require(FT_Set_Pixel_Sizes(handle->face, 0, 24) == 0, "FT_Set_Pixel_Sizes failed");
    return handle;
}

static bool resolveGlyphWithFallback(FT_Face primary, FT_Face fallback, std::uint32_t cp,
                                     bool &usedFallback) {
    usedFallback = false;
    FT_UInt gid = FT_Get_Char_Index(primary, static_cast<FT_ULong>(cp));
    if(gid != 0) {
        return FT_Load_Glyph(primary, gid, FT_LOAD_DEFAULT) == 0;
    }
    if(fallback) {
        gid = FT_Get_Char_Index(fallback, static_cast<FT_ULong>(cp));
        if(gid != 0) {
            usedFallback = true;
            return FT_Load_Glyph(fallback, gid, FT_LOAD_DEFAULT) == 0;
        }
    }
    return false;
}

int main(int argc, char **argv) {
    try {
        require(argc >= 3, "expected NotoSansSC-Regular.otf and DroidSansFallback.ttf paths");
        require(FT_Init_FreeType(&gFT) == 0, "FT_Init_FreeType failed");

        gNotoBytes = readBinaryFile(argv[1]);
        const auto droidBytes = readBinaryFile(argv[2]);

        // 1. Register internal fallback DroidSansFallback.ttf (excluded from game-bundled SC).
        require(registerFontBytes(droidBytes, ttstr(TJS_W("DroidSansFallback.ttf")), true) > 0,
                "failed to register internal DroidSansFallback");
        gDefaultFontName = ttstr(TJS_W("Droid Sans Fallback"));

        // 2. Build synthetic fonts exercising Tier 1 core, Tier 2 extended,
        //    OpenType OS/2 + SFNT name region checks, and TTC selection:
        const char *anomalyStrings[] = {
            "鲷鱼烧",
            "邋遢",
            "【Retrom外置简中】ONScripter-Yuri",
            "『你从以前起就有一位未婚妻。』",
            "「…欢迎光临星象馆」",
        };
        std::vector<std::uint16_t> fullScCps;
        for(std::uint32_t cp : FontScCoverage::kScCoverageProbe) {
            fullScCps.push_back(static_cast<std::uint16_t>(cp));
        }
        for(const char *s : anomalyStrings) {
            auto decoded = decodeUtf8ToBmp(s);
            fullScCps.insert(fullScCps.end(), decoded.begin(), decoded.end());
        }
        const auto fullScTtf = buildSyntheticTtf("GameFullSC", fullScCps, 0x00040001u);

        // Tier 1 complete (20/20) + 1/4 Tier 2 (骤), missing rare 鲷/邋/遢:
        // accepted with per-glyph fallback to Noto Sans SC (score 101).
        std::vector<std::uint16_t> subsetScCps;
        for(std::uint32_t cp : FontScCoverage::kScCoreProbe) {
            subsetScCps.push_back(static_cast<std::uint16_t>(cp));
        }
        subsetScCps.push_back(0x9AA4); // 骤
        for(std::uint16_t cp : decodeUtf8ToBmp("鱼烧【Retrom外置简中】ONScripter-Yuri『你从以前起就有一位未婚妻。』「…欢迎光临星象馆」")) {
            subsetScCps.push_back(cp);
        }
        const auto subsetScTtf = buildSyntheticTtf("GameSubsetSC", subsetScCps, 0x00040001u);

        // Tier 1 complete (20/20) + 3/4 Tier 2 (missing only 骤): score 103.
        std::vector<std::uint16_t> missingRareCps;
        for(std::size_t i = 0; i < 23; ++i) {
            missingRareCps.push_back(static_cast<std::uint16_t>(FontScCoverage::kScCoverageProbe[i]));
        }
        const auto missingRareTtf = buildSyntheticTtf("GameMissingOneRareSC", missingRareCps, 0x00040001u);

        // Missing a Tier 1 core character (这 U+8FD9) while having all 4 Tier 2 chars: REJECTED.
        std::vector<std::uint16_t> missingCoreCps;
        for(std::size_t i = 1; i < 24; ++i) {
            missingCoreCps.push_back(static_cast<std::uint16_t>(FontScCoverage::kScCoverageProbe[i]));
        }
        const auto missingCoreTtf = buildSyntheticTtf("GameMissingCoreSC", missingCoreCps, 0x00040001u);

        // JP-only glyphs (fails both region & Tier 1).
        std::vector<std::uint16_t> jpOnlyCps;
        for(std::uint16_t cp = 0x20; cp <= 0x7E; ++cp) jpOnlyCps.push_back(cp);
        for(std::uint16_t cp : decodeUtf8ToBmp("日本語テストひらがなカタカナ未婚妻")) {
            jpOnlyCps.push_back(cp);
        }
        const auto jpOnlyTtf = buildSyntheticTtf("GameJPOnly", jpOnlyCps, 0x00020001u);

        // Pan-CJK JP font covering ALL 24 probe chars:
        // (1) Neutral family name + OS/2 JP bit 17 without SC bit 18 -> REJECTED!
        const auto panCjkJpOs2Ttf = buildSyntheticTtf("PanCjkUnlabeled", fullScCps, 0x00020001u);
        // (2) Explicit JP name marker ("Source Han Sans JP") even with BOTH JP+SC OS/2 bits -> REJECTED!
        const auto panCjkJpNameTtf = buildSyntheticTtf("Source Han Sans JP", fullScCps, 0x00060001u);
        // (3) TC (bit 20) & KR (bit 19) pan-CJK fonts covering all 24 chars -> REJECTED!
        const auto panCjkTcTtf = buildSyntheticTtf("PanCjkTCFace", fullScCps, 0x00100001u);
        const auto panCjkKrTtf = buildSyntheticTtf("PanCjkKRFace", fullScCps, 0x00080001u);

        // Region-neutral fonts (no CJK codepage bits, neutral name including
        // "Script" to verify no "sc" substring false positive): accepted with
        // neutral scores (14 for full Tier 2, 12 for 2/4 Tier 2).
        const auto neutralFullTtf = buildSyntheticTtf("MyScriptFont", fullScCps, 0x00000001u);
        std::vector<std::uint16_t> neutralPartCps;
        for(std::uint32_t cp : FontScCoverage::kScCoreProbe) {
            neutralPartCps.push_back(static_cast<std::uint16_t>(cp));
        }
        neutralPartCps.push_back(0x9CB7); // 鲷
        neutralPartCps.push_back(0x9AA4); // 骤
        const auto neutralPartTtf = buildSyntheticTtf("NeutralPartial", neutralPartCps, 0x00000001u);

        // TTCs:
        // (a) Distinct family names where face 0 is pan-CJK JP covering all 24 chars and face 1 is SC.
        const auto dualTtc = buildSyntheticTtc({
            buildSyntheticTtf("DualTTC JP", fullScCps, 0x00020001u),
            buildSyntheticTtf("DualTTC SC", fullScCps, 0x00040001u),
        });
        // (b) Shared family name [JP pan-CJK, SC] -> selects SC face (index 1).
        const auto sharedJpFirstTtc = buildSyntheticTtc({
            buildSyntheticTtf("SharedCJK", fullScCps, 0x00020001u),
            buildSyntheticTtf("SharedCJK", fullScCps, 0x00040001u),
        });
        // (c) Shared family name [SC, JP pan-CJK] -> retains SC face (index 0).
        const auto sharedScFirstTtc = buildSyntheticTtc({
            buildSyntheticTtf("SharedCJKRev", fullScCps, 0x00040001u),
            buildSyntheticTtf("SharedCJKRev", fullScCps, 0x00020001u),
        });

        require(registerFontBytes(fullScTtf, ttstr(TJS_W("fonts/GameFullSC.ttf"))) > 0, "GameFullSC reg failed");
        require(registerFontBytes(subsetScTtf, ttstr(TJS_W("fonts/GameSubsetSC.ttf"))) > 0, "GameSubsetSC reg failed");
        require(registerFontBytes(missingRareTtf, ttstr(TJS_W("fonts/GameMissingOneRareSC.ttf"))) > 0, "GameMissingOneRareSC reg failed");
        require(registerFontBytes(missingCoreTtf, ttstr(TJS_W("fonts/GameMissingCoreSC.ttf"))) > 0, "GameMissingCoreSC reg failed");
        require(registerFontBytes(jpOnlyTtf, ttstr(TJS_W("fonts/GameJPOnly.ttf"))) > 0, "GameJPOnly reg failed");
        require(registerFontBytes(panCjkJpOs2Ttf, ttstr(TJS_W("fonts/PanCjkUnlabeled.ttf"))) > 0, "PanCjkUnlabeled reg failed");
        require(registerFontBytes(panCjkJpNameTtf, ttstr(TJS_W("fonts/SourceHanSansJP.ttf"))) > 0, "SourceHanSansJP reg failed");
        require(registerFontBytes(panCjkTcTtf, ttstr(TJS_W("fonts/PanCjkTCFace.ttf"))) > 0, "PanCjkTCFace reg failed");
        require(registerFontBytes(panCjkKrTtf, ttstr(TJS_W("fonts/PanCjkKRFace.ttf"))) > 0, "PanCjkKRFace reg failed");
        require(registerFontBytes(neutralFullTtf, ttstr(TJS_W("fonts/MyScriptFont.ttf"))) > 0, "MyScriptFont reg failed");
        require(registerFontBytes(neutralPartTtf, ttstr(TJS_W("fonts/NeutralPartial.ttf"))) > 0, "NeutralPartial reg failed");
        require(registerFontBytes(dualTtc, ttstr(TJS_W("fonts/DualTTC.ttc"))) == 2, "DualTTC reg failed");
        require(registerFontBytes(sharedJpFirstTtc, ttstr(TJS_W("fonts/SharedJpFirst.ttc"))) == 2, "SharedJpFirst reg failed");
        require(registerFontBytes(sharedScFirstTtc, ttstr(TJS_W("fonts/SharedScFirst.ttc"))) == 2, "SharedScFirst reg failed");

        // Direct FreeType coverage checks on real NotoSansSC and optional DejaVuSans.
        {
            FT_Face notoFace = nullptr;
            require(FT_New_Memory_Face(gFT, gNotoBytes.data(), static_cast<FT_Long>(gNotoBytes.size()), 0, &notoFace) == 0,
                    "NotoSansSC open failed");
            const auto notoProbe = FontScCoverage::probeSimplifiedChinese(notoFace);
            require(notoProbe.eligible &&
                    notoProbe.region == FontScCoverage::CjkRegion::SimplifiedChinese &&
                    notoProbe.core_hits == 20 && notoProbe.extended_hits == 4 &&
                    notoProbe.score == 104,
                    "real NotoSansSC-Regular.otf failed SC region + full coverage probe");
            FT_Done_Face(notoFace);
        }
        if(argc >= 4 && *argv[3] && std::filesystem::exists(argv[3])) {
            const auto latinBytes = readBinaryFile(argv[3]);
            FT_Face latinFace = nullptr;
            require(FT_New_Memory_Face(gFT, latinBytes.data(), static_cast<FT_Long>(latinBytes.size()), 0, &latinFace) == 0,
                    "DejaVuSans open failed");
            require(!FontScCoverage::faceCoversSimplifiedChinese(latinFace),
                    "Latin-only DejaVuSans unexpectedly passed SC coverage probe");
            FT_Done_Face(latinFace);
        }

        // Verify cached coverage decisions & exact ranking scores (no extra probes).
        const int probesAfterRegistration = gProbeCount;
        require(TVPRegisteredFontSimplifiedChineseScore(ttstr(TJS_W("GameFullSC"))) == 104,
                "GameFullSC should score 104 (SC + 4/4 Tier 2)");
        require(TVPRegisteredFontSimplifiedChineseScore(ttstr(TJS_W("GameMissingOneRareSC"))) == 103,
                "GameMissingOneRareSC should score 103 (SC + 3/4 Tier 2)");
        require(TVPRegisteredFontSimplifiedChineseScore(ttstr(TJS_W("GameSubsetSC"))) == 101,
                "GameSubsetSC should score 101 (SC + 1/4 Tier 2)");
        require(TVPRegisteredFontSimplifiedChineseScore(ttstr(TJS_W("MyScriptFont"))) == 14,
                "MyScriptFont should score 14 (Neutral + 4/4 Tier 2, no 'sc' false positive)");
        require(TVPRegisteredFontSimplifiedChineseScore(ttstr(TJS_W("NeutralPartial"))) == 12,
                "NeutralPartial should score 12 (Neutral + 2/4 Tier 2)");
        require(!TVPRegisteredFontCoversSimplifiedChinese(ttstr(TJS_W("GameMissingCoreSC"))),
                "GameMissingCoreSC missing Tier 1 core char '这' must be rejected");
        require(!TVPRegisteredFontCoversSimplifiedChinese(ttstr(TJS_W("GameJPOnly"))),
                "GameJPOnly must be rejected");
        require(!TVPRegisteredFontCoversSimplifiedChinese(ttstr(TJS_W("PanCjkUnlabeled"))),
                "JP OS/2 pan-CJK font covering all 24 chars must be rejected as SC primary");
        require(!TVPRegisteredFontCoversSimplifiedChinese(ttstr(TJS_W("Source Han Sans JP"))),
                "JP-named pan-CJK font covering all 24 chars must be rejected even with SC OS/2 bit");
        require(!TVPRegisteredFontCoversSimplifiedChinese(ttstr(TJS_W("PanCjkTCFace"))),
                "TC OS/2 pan-CJK font covering all 24 chars must be rejected as SC primary");
        require(!TVPRegisteredFontCoversSimplifiedChinese(ttstr(TJS_W("PanCjkKRFace"))),
                "KR OS/2 pan-CJK font covering all 24 chars must be rejected as SC primary");
        require(!TVPRegisteredFontCoversSimplifiedChinese(ttstr(TJS_W("DualTTC JP"))),
                "DualTTC face 0 (pan-CJK JP) must be rejected");
        require(TVPRegisteredFontSimplifiedChineseScore(ttstr(TJS_W("DualTTC SC"))) == 104,
                "DualTTC face 1 (SC) must score 104");
        require(TVPFindFont(ttstr(TJS_W("SharedCJK")))->Index == 1 &&
                TVPRegisteredFontSimplifiedChineseScore(ttstr(TJS_W("SharedCJK"))) == 104,
                "SharedCJK TTC [JP, SC] must select SC face 1");
        require(TVPFindFont(ttstr(TJS_W("SharedCJKRev")))->Index == 0 &&
                TVPRegisteredFontSimplifiedChineseScore(ttstr(TJS_W("SharedCJKRev"))) == 104,
                "SharedCJKRev TTC [SC, JP] must retain SC face 0");
        require(!TVPRegisteredFontCoversSimplifiedChinese(ttstr(TJS_W("Droid Sans Fallback"))),
                "internal DroidSansFallback must not be treated as game-bundled SC");
        require(gProbeCount == probesAfterRegistration, "SC coverage probe was not cached per face");

        FontSystem fonts;

        // (a) Under font_priority=true, SC-eligible game fonts are preserved and
        //     ranked: SC+full > SC+partial > Neutral+full > Neutral+partial.
        gFontPriority = true;
        require(fonts.GetBeingFont(ttstr(TJS_W("GameFullSC"))) == ttstr(TJS_W("GameFullSC")),
                "full-SC game font was not preserved under font_priority=true");
        require(fonts.GetBeingFont(ttstr(TJS_W("@GameFullSC"))) == ttstr(TJS_W("@GameFullSC")),
                "vertical full-SC game font was not preserved under font_priority=true");
        require(fonts.GetBeingFont(ttstr(TJS_W("DualTTC SC"))) == ttstr(TJS_W("DualTTC SC")),
                "TTC full-SC face was not preserved under font_priority=true");
        require(fonts.GetBeingFont(ttstr(TJS_W("GameSubsetSC"))) == ttstr(TJS_W("GameSubsetSC")),
                "SC font missing only rare Tier 2 chars (鲷/邋/遢) must be preserved with per-glyph fallback");
        require(fonts.GetBeingFont(ttstr(TJS_W("GameMissingOneRareSC"))) == ttstr(TJS_W("GameMissingOneRareSC")),
                "SC font missing only rare Tier 2 char (骤) must be preserved with per-glyph fallback");
        require(fonts.GetBeingFont(ttstr(TJS_W("GameSubsetSC,GameFullSC"))) == ttstr(TJS_W("GameFullSC")),
                "candidate list did not prefer SC+full (104) over SC+partial (101)");
        require(fonts.GetBeingFont(ttstr(TJS_W("GameSubsetSC,GameMissingOneRareSC"))) == ttstr(TJS_W("GameMissingOneRareSC")),
                "candidate list did not prefer higher Tier 2 hit count (103 > 101)");
        require(fonts.GetBeingFont(ttstr(TJS_W("MyScriptFont,GameSubsetSC"))) == ttstr(TJS_W("GameSubsetSC")),
                "candidate list did not prefer SC-region partial (101) over Neutral full (14)");
        require(fonts.GetBeingFont(ttstr(TJS_W("NeutralPartial,MyScriptFont"))) == ttstr(TJS_W("MyScriptFont")),
                "candidate list did not prefer Neutral full (14) over Neutral partial (12)");
        require(fonts.GetBeingFont(ttstr(TJS_W("Source Han Sans JP,PanCjkUnlabeled,GameSubsetSC"))) == ttstr(TJS_W("GameSubsetSC")),
                "candidate list did not skip JP pan-CJK faces in favor of SC face");

        // (b) Missing Tier 1 core char -> rejected -> Noto Sans SC.
        require(fonts.GetBeingFont(ttstr(TJS_W("GameMissingCoreSC"))) == ttstr(TJS_W("Noto Sans SC")),
                "font missing Tier 1 core char was not switched to Noto Sans SC");

        // (c) JP/KR/TC pan-CJK fonts, JP-only font, TTC JP face, Windows alias, internal fallback -> Noto Sans SC.
        require(fonts.GetBeingFont(ttstr(TJS_W("GameJPOnly"))) == ttstr(TJS_W("Noto Sans SC")),
                "JP-only font was not switched to Noto Sans SC");
        require(fonts.GetBeingFont(ttstr(TJS_W("PanCjkUnlabeled"))) == ttstr(TJS_W("Noto Sans SC")),
                "JP OS/2 pan-CJK font was not switched to Noto Sans SC");
        require(fonts.GetBeingFont(ttstr(TJS_W("Source Han Sans JP"))) == ttstr(TJS_W("Noto Sans SC")),
                "Source Han Sans JP pan-CJK font was not switched to Noto Sans SC");
        require(fonts.GetBeingFont(ttstr(TJS_W("PanCjkTCFace"))) == ttstr(TJS_W("Noto Sans SC")),
                "TC pan-CJK font was not switched to Noto Sans SC");
        require(fonts.GetBeingFont(ttstr(TJS_W("PanCjkKRFace"))) == ttstr(TJS_W("Noto Sans SC")),
                "KR pan-CJK font was not switched to Noto Sans SC");
        require(fonts.GetBeingFont(ttstr(TJS_W("DualTTC JP"))) == ttstr(TJS_W("Noto Sans SC")),
                "TTC JP face was not switched to Noto Sans SC");
        require(fonts.GetBeingFont(ttstr(TJS_W("ＭＳ ゴシック"))) == ttstr(TJS_W("Noto Sans SC")),
                "Windows alias was not switched to Noto Sans SC");
        require(fonts.GetBeingFont(ttstr(TJS_W(",ＭＳ ゴシック"))) == ttstr(TJS_W("Noto Sans SC")),
                "forced Windows alias was not switched to Noto Sans SC");
        require(fonts.GetBeingFont(ttstr(TJS_W("Droid Sans Fallback"))) == ttstr(TJS_W("Noto Sans SC")),
                "internal DroidSansFallback was not switched to Noto Sans SC");

        // (d) Pre-rendered bitmap fonts (.tft) MUST NEVER be used when font_priority=true.
        tTVPPrerenderedFont fakePrerendered;
        tTVPFont mappedFont{24, 0, 0, ttstr(TJS_W("GameFullSC"))};
        TVPPrerenderedFontMapVector.push_back({mappedFont, &fakePrerendered});
        gFontPriority = true;
        require(TVPGetPrerenderedMappedFont(mappedFont) == nullptr,
                "pre-rendered .tft font was not bypassed under font_priority=true");
        gFontPriority = false;
        tTVPPrerenderedFont *restored = TVPGetPrerenderedMappedFont(mappedFont);
        require(restored == &fakePrerendered,
                "pre-rendered .tft font stopped working when font_priority=false");
        restored->Release();
        TVPPrerenderedFontMapVector.clear();

        // (e) Under font_priority=true, verify preserved SC fonts + per-glyph Noto Sans SC
        //     fallback render all anomaly strings without tofu!
        gFontPriority = true;
        auto gameFullFace = openRegisteredFace(fonts.GetBeingFont(ttstr(TJS_W("GameFullSC"))));
        auto notoFace = openRegisteredFace(TVPLoadWebCjkFallbackFont());
        auto preservedSubset = openRegisteredFace(fonts.GetBeingFont(ttstr(TJS_W("GameSubsetSC"))));
        auto switchedFromCoreMiss = openRegisteredFace(fonts.GetBeingFont(ttstr(TJS_W("GameMissingCoreSC"))));
        auto switchedFromJpPan = openRegisteredFace(fonts.GetBeingFont(ttstr(TJS_W("Source Han Sans JP"))));
        auto ttcScFace = openRegisteredFace(fonts.GetBeingFont(ttstr(TJS_W("SharedCJK"))));
        require(preservedSubset->name == ttstr(TJS_W("GameSubsetSC")), "tier-2 partial SC font was not preserved");
        require(switchedFromCoreMiss->name == ttstr(TJS_W("Noto Sans SC")), "core-missing switch face mismatch");
        require(switchedFromJpPan->name == ttstr(TJS_W("Noto Sans SC")), "JP pan-CJK switch face mismatch");
        require(ttcScFace->face->face_index == 1, "SharedCJK TTC face index 1 was not opened");

        for(const char *s : anomalyStrings) {
            for(std::uint16_t cp : decodeUtf8ToBmp(s)) {
                bool usedFb = false;
                require(resolveGlyphWithFallback(gameFullFace->face, notoFace->face, cp, usedFb) && !usedFb,
                        "full-SC game font failed to resolve anomaly glyph natively");
                require(resolveGlyphWithFallback(preservedSubset->face, notoFace->face, cp, usedFb),
                        "preserved Tier-2-partial SC font + Noto Sans SC fallback failed to resolve anomaly glyph");
                require(resolveGlyphWithFallback(switchedFromCoreMiss->face, nullptr, cp, usedFb),
                        "switched Noto Sans SC (from missing core) failed to resolve anomaly glyph");
                require(resolveGlyphWithFallback(switchedFromJpPan->face, nullptr, cp, usedFb),
                        "switched Noto Sans SC (from JP pan-CJK) failed to resolve anomaly glyph");
                require(resolveGlyphWithFallback(ttcScFace->face, notoFace->face, cp, usedFb) && !usedFb,
                        "TTC SC face failed to resolve anomaly glyph");
            }
        }
        // Verify rare Tier 2 glyphs missing from GameSubsetSC (鲷 U+9CB7) actually use Noto Sans SC fallback!
        {
            bool usedFb = false;
            require(resolveGlyphWithFallback(preservedSubset->face, notoFace->face, 0x9CB7u, usedFb) && usedFb,
                    "rare glyph missing from Tier-2-partial SC font did not fall back to Noto Sans SC");
        }
        // Rare glyph omitted from GameFullSC (U+9F99 '龙') falls back cleanly to Noto Sans SC!
        {
            bool usedFb = false;
            require(resolveGlyphWithFallback(gameFullFace->face, notoFace->face, 0x9F99u, usedFb) && usedFb,
                    "rare glyph missing from full-SC game font did not fall back to Noto Sans SC");
        }

        // Verify production FreeTypeFontRasterizer::ApplyFallbackFace() selects
        // Noto Sans SC when font_priority=true, drops redundant fallback when
        // primary is already Noto Sans SC / @Noto Sans SC, and uses default when
        // font_priority=false.
        {
            FreeTypeFontRasterizerFallbackHarness harness;
            harness.CurrentFont.Height = -24;
            harness.CurrentFont.Flags = 0;

            tFreeTypeFace gameFace(ttstr(TJS_W("GameFullSC")), 0);
            tFreeTypeFace vNotoFace(ttstr(TJS_W("@Noto Sans SC")), 0);
            harness.Face = &gameFace;

            gFontPriority = false;
            harness.ApplyFallbackFace();
            require(harness.FaceFallback != nullptr &&
                        harness.FaceFallback->GetFontName() == ttstr(TJS_W("Droid Sans Fallback")),
                    "ApplyFallbackFace did not use default font when font_priority=false");

            gFontPriority = true;
            harness.ApplyFallbackFace();
            require(harness.FaceFallback != nullptr &&
                        harness.FaceFallback->GetFontName() == ttstr(TJS_W("Noto Sans SC")),
                    "ApplyFallbackFace did not switch fallback to Noto Sans SC under font_priority=true");

            harness.Face = &vNotoFace;
            harness.ApplyFallbackFace();
            require(harness.FaceFallback == nullptr,
                    "ApplyFallbackFace kept redundant Noto Sans SC fallback for @Noto Sans SC primary");
        }

        // Verify normal behavior is preserved when font_priority=false.
        gFontPriority = false;
        require(fonts.GetBeingFont(ttstr(TJS_W("GameMissingCoreSC"))) == ttstr(TJS_W("GameMissingCoreSC")),
                "core-missing font was not preserved when font_priority=false");
        require(fonts.GetBeingFont(ttstr(TJS_W("Source Han Sans JP"))) == ttstr(TJS_W("Source Han Sans JP")),
                "JP pan-CJK font was not preserved when font_priority=false");

        gameFullFace.reset();
        notoFace.reset();
        preservedSubset.reset();
        switchedFromCoreMiss.reset();
        switchedFromJpPan.reset();
        ttcScFace.reset();
        FT_Done_FreeType(gFT);
        std::cout << "Web SC font coverage probe, caching, prerendered bypass, and fallback tests passed\n";
        return 0;
    } catch(const std::exception &error) {
        std::cerr << "font_sc_coverage test failed: " << error.what() << '\n';
        return 1;
    }
}
