#pragma once
#include "tjs.h"
#include "tjsHashSearch.h"
#include <functional>
#include <freetype/freetype.h>

const FT_Library TVPGetFontLibrary();

void TVPInitFontNames();
int TVPEnumFontsProc(const ttstr &FontPath);
const ttstr &TVPGetDefaultFontName();
tTJSBinaryStream *TVPCreateFontStream(const ttstr &fontname);
struct TVPFontNamePathInfo {
    ttstr Path;
    std::function<tTJSBinaryStream *(TVPFontNamePathInfo *)> Getter;
    int Index{};
#ifdef __EMSCRIPTEN__
    bool CoversSimplifiedChinese = false;
    int ScCoverageScore = 0;
    bool IsInternalFallback = false;
#endif
};
TVPFontNamePathInfo *TVPFindFont(const ttstr &name);
#ifdef __EMSCRIPTEN__
int TVPRegisteredFontSimplifiedChineseScore(const ttstr &name);
bool TVPRegisteredFontCoversSimplifiedChinese(const ttstr &name);
#endif

//---------------------------------------------------------------------------
// font enumeration and existence check
//---------------------------------------------------------------------------
class tTVPttstrHash {
public:
    static tjs_uint32 Make(const ttstr &val);
};
extern tTJSHashTable<ttstr, TVPFontNamePathInfo, tTVPttstrHash> TVPFontNames;