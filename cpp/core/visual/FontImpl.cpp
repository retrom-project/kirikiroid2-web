#ifdef __EMSCRIPTEN__
#include <sys/stat.h>
#endif
#include "FontImpl.h"
#include <ft2build.h>
#include FT_TRUETYPE_IDS_H
#include FT_SFNT_NAMES_H
#include FT_FREETYPE_H
#include "StorageIntf.h"
#include "DebugIntf.h"
#include "MsgIntf.h"
#include <map>
#include <cmath>
#include "Application.h"
#include "Platform.h"
#include "ConfigManager/IndividualConfigManager.h"
#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#include <cocos/platform/CCFileUtils.h>
#include "StorageImpl.h"
#include "BinaryStream.h"
#ifdef __EMSCRIPTEN__
#include "FontFileCandidates.h"
#include "FontNameCandidates.h"
#include "FontScCoverage.h"
#include <memory>
#endif

tTJSHashTable<ttstr, TVPFontNamePathInfo, tTVPttstrHash> TVPFontNames;
static ttstr TVPDefaultFontName;
const ttstr &TVPGetDefaultFontName() { return TVPDefaultFontName; }
void TVPGetAllFontList(std::vector<ttstr> &list) {
#ifdef __EMSCRIPTEN__
    for(auto it = TVPFontNames.GetFirst(); !it.IsNull(); ++it) {
        list.push_back(it.GetKey());
    }
#else
    auto itend = TVPFontNames.GetLast();
    for(auto it = TVPFontNames.GetFirst(); it != itend; ++it) {
        list.push_back(it.GetKey());
    }
#endif
}

static FT_Library TVPFontLibrary;

const FT_Library TVPGetFontLibrary() {

    if(!TVPFontLibrary) {
        FT_Error error = FT_Init_FreeType(&TVPFontLibrary);
        if(error)
            TVPThrowExceptionMessage(
                (ttstr(TJS_W("Initialize FreeType failed, error = ")) +
                 TJSIntegerToString((tjs_int)error))
                    .c_str());
        TVPInitFontNames();
    }
    return TVPFontLibrary;
}

void TVPReleaseFontLibrary() {
    if(TVPFontLibrary) {
        FT_Done_FreeType(TVPFontLibrary);
    }
}
//---------------------------------------------------------------------------
#ifdef __EMSCRIPTEN__
static void TVPRegisterFontFace(const ttstr &fontname,
                                const TVPFontNamePathInfo &info) {
    // Within a single TTC/OTC collection sharing a family name (e.g. pan-CJK
    // JP/SC/TC/KR collections), retain the higher-scoring Simplified Chinese
    // face regardless of face-index order.
    if(TVPFontNamePathInfo *existing = TVPFontNames.Find(fontname)) {
        if(existing->Path == info.Path &&
           existing->ScCoverageScore > info.ScCoverageScore) {
            return;
        }
    }
    TVPFontNames.Add(fontname, info);
}
#endif

static int TVPInternalEnumFonts(
    FT_Byte *pBuf, int buflen, const ttstr &FontPath,
    const std::function<tTJSBinaryStream *(TVPFontNamePathInfo *)> &getter,
    bool isInternalFallback = false) {
#ifndef __EMSCRIPTEN__
    (void)isInternalFallback;
#endif
    unsigned int faceCount = 0;
    FT_Face fontface;
    FT_Error error =
        FT_New_Memory_Face(TVPGetFontLibrary(), pBuf, buflen, 0, &fontface);
    if(error) {
        TVPAddLog(ttstr(TJS_W("Load Font \"") + FontPath + "\" failed (" +
                        TJSIntegerToString((int)error) + ")"));
        return faceCount;
    }
    int nFaceNum = fontface->num_faces;
    for(int i = 0; i < nFaceNum; ++i) {
        if(i > 0) {
            if(FT_New_Memory_Face(TVPGetFontLibrary(), pBuf, buflen, i,
                                  &fontface)) {
                continue;
            }
        }
        if(FT_IS_SCALABLE(fontface)) {
#ifdef __EMSCRIPTEN__
            const FontScCoverage::ScCoverageResult scProbe =
                FontScCoverage::probeSimplifiedChinese(fontface);
            const bool coversSC = scProbe.eligible;
            const int scScore = scProbe.score;
#endif
            FT_UInt namecount = FT_Get_Sfnt_Name_Count(fontface);
            int addCount = 0;
            for(FT_UInt j = 0; j < namecount; ++j) {
                FT_SfntName name;
                if(FT_Get_Sfnt_Name(fontface, j, &name)) {
                    continue;
                }
#ifdef __EMSCRIPTEN__
                // Windows GDI exposes weight-qualified faces (e.g. "Noto Sans
                // CJK SC Bold") via Microsoft platform Name ID 1/4 in English
                // US (0x0409), while FreeType's family_name uses Name ID 16
                // ("Noto Sans CJK SC"). Register both so System.addFont /
                // Font.addFont resolves multi-weight bundled fonts accurately.
                if(name.name_id != TT_NAME_ID_FONT_FAMILY &&
                   name.name_id != TT_NAME_ID_FULL_NAME) {
                    continue;
                }
#else
                if(name.name_id != TT_NAME_ID_FONT_FAMILY) {
                    continue;
                }
#endif
                if(name.platform_id != TT_PLATFORM_MICROSOFT) {
                    continue;
                }
                switch(name.language_id) { // for CJK names
#ifdef __EMSCRIPTEN__
                    case TT_MS_LANGID_ENGLISH_UNITED_STATES:
#endif
                    case TT_MS_LANGID_JAPANESE_JAPAN:
                    case TT_MS_LANGID_CHINESE_GENERAL:
                    case TT_MS_LANGID_CHINESE_TAIWAN:
                    case TT_MS_LANGID_CHINESE_PRC:
                    case TT_MS_LANGID_CHINESE_HONG_KONG:
                    case TT_MS_LANGID_CHINESE_SINGAPORE:
                    case TT_MS_LANGID_KOREAN_EXTENDED_WANSUNG_KOREA:
                    case TT_MS_LANGID_KOREAN_JOHAB_KOREA:
                        break;
                    default:
                        continue;
                }
                ttstr fontname;
                if(name.encoding_id == TT_MS_ID_UNICODE_CS) {
                    std::vector<tjs_char> tmp;
                    int namelen = name.string_len / 2;
                    tmp.resize(namelen + 1);
                    for(int k = 0; k < namelen; ++k) {
                        tmp[k] = (name.string[k * 2] << 8) |
                            (name.string[k * 2 + 1]);
                    }
                    fontname = &tmp.front();
                } else {
                    continue;
                }
                TVPFontNamePathInfo info;
                info.Path = FontPath;
#ifdef __EMSCRIPTEN__
                info.Index = i;
                info.CoversSimplifiedChinese = coversSC;
                info.ScCoverageScore = scScore;
                info.IsInternalFallback = isInternalFallback;
                info.Getter = getter;
                TVPRegisterFontFace(fontname, info);
#else
                info.Index = j;
                info.Getter = getter;
                TVPFontNames.Add(fontname, info);
#endif
                addCount = 1;
            }
            /*if (!addCount)*/ {
                ttstr fontname((tjs_nchar *)fontface->family_name);
                TVPFontNamePathInfo info;
                info.Path = FontPath;
                info.Index = i;
#ifdef __EMSCRIPTEN__
                info.CoversSimplifiedChinese = coversSC;
                info.ScCoverageScore = scScore;
                info.IsInternalFallback = isInternalFallback;
                info.Getter = getter;
                TVPRegisterFontFace(fontname, info);
#else
                info.Getter = getter;
                TVPFontNames.Add(fontname, info);
#endif
            }
            ++faceCount;
        }

        FT_Done_Face(fontface);
    }
    return faceCount;
}

/**
 *  only support little word!!!
 * @param FontPath font path str
 * @return load failed return 0, otherwise > 0
 */
int TVPEnumFontsProc(const ttstr &FontPath) {
    if(!TVPIsExistentStorageNoSearch(FontPath)) {
        return 0;
    }

    tTJSBinaryStream *Stream = TVPCreateStream(FontPath, TJS_BS_READ);
    if(!Stream) {
        return 0;
    }
    int bufflen = Stream->GetSize();
#ifdef __EMSCRIPTEN__
    auto buf = std::make_shared<std::vector<FT_Byte>>(bufflen);
    Stream->ReadBuffer(buf->data(), bufflen);
    delete Stream;
    return TVPInternalEnumFonts(
        buf->data(), bufflen, FontPath,
        [buf](TVPFontNamePathInfo *) -> tTJSBinaryStream * {
            return new tTVPMemoryStream(
                buf->data(), static_cast<tjs_uint>(buf->size()));
        });
#else
    std::vector<FT_Byte> buf;
    buf.resize(bufflen);
    Stream->ReadBuffer(&buf.front(), bufflen);
    delete Stream;
    return TVPInternalEnumFonts(&buf.front(), bufflen, FontPath, nullptr);
#endif
}

tTJSBinaryStream *TVPCreateFontStream(const ttstr &fontname) {
    TVPFontNamePathInfo *info = TVPFindFont(fontname);
    if(!info) {
        info = TVPFontNames.Find(TVPDefaultFontName);
        if(!info)
            return nullptr;
    }
    if(info->Getter) {
        return info->Getter(info);
    }
    return TVPCreateBinaryStreamForRead(info->Path, TJS_W(""));
}

//---------------------------------------------------------------------------
#ifdef __ANDROID__
extern std::vector<ttstr> Android_GetExternalStoragePath();
extern ttstr Android_GetInternalStoragePath();
extern ttstr Android_GetApkStoragePath();
#endif
void TVPInitFontNames() {
    static bool TVPFontNamesInit = false;
    // enumlate all fonts
    if(TVPFontNamesInit)
        return;
    TVPFontNamesInit = true;
#ifdef __ANDROID__
    std::vector<ttstr> pathlist = Android_GetExternalStoragePath();
#endif
    do {
        ttstr userFont =
            IndividualConfigManager::GetInstance()->GetValue<std::string>(
                "default_font", "");
        if(!userFont.IsEmpty() && TVPEnumFontsProc(userFont))
            break;

        if(TVPEnumFontsProc(TVPGetAppPath() + "default.ttf"))
            break;
        if(TVPEnumFontsProc(TVPGetAppPath() + "default.ttc"))
            break;
        if(TVPEnumFontsProc(TVPGetAppPath() + "default.otf"))
            break;
        if(TVPEnumFontsProc(TVPGetAppPath() + "default.otc"))
            break;
#if defined(__ANDROID__)
        int fontCount = 0;
        for(const ttstr &path : pathlist) {
            fontCount += TVPEnumFontsProc(path + "/default.ttf");
            if(fontCount)
                break;
        }
        if(fontCount)
            break;

        if(TVPEnumFontsProc(Android_GetInternalStoragePath() + "/default.ttf"))
            break;
#elif defined(WIN32)
        if(TVPEnumFontsProc(TJS_W("file://./c/Windows/Fonts/msyh.ttf")))
            break;
        if(TVPEnumFontsProc(TJS_W("file://./c/Windows/Fonts/simhei.ttf")))
            break;
#endif

        { // from internal storage
            // libkrkr2.so TVPInitFontNames (sub_7E43E8 @0x7E43E8) 第 8 步：
            // FileUtils::getInstance()->getDataFromFile("DroidSansFallback.ttf")
            // 从 APK 内置资源加载后 TVPInternalEnumFonts 枚举。Web port 同样从
            // index.data 内置资源读 DroidSansFallback.ttf，与二进制字面对齐。
            // (原版步骤 9-11 的 /system/fonts 兜底无浏览器对应物，属平台边界，从略)
            static cocos2d::Data sInternalFallbackFontData;
            if(sInternalFallbackFontData.isNull()) {
                sInternalFallbackFontData =
                    cocos2d::FileUtils::getInstance()->getDataFromFile(
                        "DroidSansFallback.ttf");
            }
            if(sInternalFallbackFontData.isNull()) {
                spdlog::critical("can't found internal font file!");
                exit(-1);
            }
            if(TVPInternalEnumFonts(
                   sInternalFallbackFontData.getBytes(),
                   sInternalFallbackFontData.getSize(),
                   "DroidSansFallback.ttf",
                   [](TVPFontNamePathInfo *) -> tTJSBinaryStream * {
                       return new tTVPMemoryStream(
                           sInternalFallbackFontData.getBytes(),
                           static_cast<tjs_uint>(
                               sInternalFallbackFontData.getSize()));
                   },
                   true))
                break;
        }
    } while(false);
    if(TVPFontNames.GetCount() > 0) {
        // set default fontface name
        TVPDefaultFontName = TVPFontNames.GetLast().GetKey();
    }

#ifdef __EMSCRIPTEN__
    // VN_REPAIR_FONT_DISCOVERY_BEGIN
    // The browser has no OS font installer. Register explicitly supplied loose
    // font files in the project root and its fonts directory. Never traverse
    // XP3 resources, subdirectories, or arbitrary large non-font files.
    {
        FontFileCandidates::Budget budget;
        const auto application = TVPGetAppPath();
        for(const auto &directory : {application, application + TJS_W("fonts/")}) {
            ttstr nativeDirectory = directory;
            TVPGetLocalName(nativeDirectory);
            std::size_t entries = 0;
            TVPGetLocalFileListAt(nativeDirectory,
                [&](const ttstr &, tTVPLocalFileInfo *info) {
                    if(entries++ >= FontFileCandidates::Budget::DirectoryEntries ||
                       (info->Mode & S_IFMT) != S_IFREG) return;
                    const ttstr name(info->NativeName);
                    if(!FontFileCandidates::filename({name.c_str(), static_cast<std::size_t>(name.length())}) ||
                       !budget.take(info->Size)) return;
                    const auto path = directory + name;
                    try {
                        std::unique_ptr<tTJSBinaryStream> stream(TVPCreateStream(path, TJS_BS_READ));
                        unsigned char signature[4];
                        if(!stream || stream->Read(signature, sizeof(signature)) != sizeof(signature) ||
                           !FontFileCandidates::header(signature)) return;
                        stream.reset();
                        TVPEnumFontsProc(path);
                    } catch(...) {
                        TVPAddLog(ttstr(TJS_W("Could not register optional loose font: ")) + path);
                    }
                });
        }
    }
    // VN_REPAIR_FONT_DISCOVERY_END
#else
    // check exePath + "/fonts/*.ttf"
    {
        std::vector<ttstr> list;
        auto lister = [&](const ttstr &name, tTVPLocalFileInfo *s) {
            if(s->Mode & (S_IFREG | S_IFDIR)) {
                list.emplace_back(name);
            }
        };
#ifdef __ANDROID__
        TVPGetLocalFileListAt(Android_GetInternalStoragePath() + "/fonts",
                              lister);
        for(const ttstr &path : pathlist) {
            TVPGetLocalFileListAt(path + "/fonts", lister);
        }
#endif
        TVPGetLocalFileListAt(TVPGetAppPath() + "/fonts", lister);
        auto itend = list.end();
        for(auto it = list.begin(); it != itend; ++it) {
            TVPEnumFontsProc(*it);
        }
    }
#endif

    if(TVPDefaultFontName.IsEmpty()) {
        TVPShowSimpleMessageBox(
            ("Could not found any font.\nPlease ensure that at "
             "least \"default.ttf\" exists"),
            "Exception Occured");
    }
}
//---------------------------------------------------------------------------
TVPFontNamePathInfo *TVPFindFont(const ttstr &fontname) {
    // check existence of font
    TVPInitFontNames();

    TVPFontNamePathInfo *info = nullptr;
    if(!fontname.IsEmpty() && fontname[0] == TJS_W('@')) { // vertical version
        info = TVPFontNames.Find(fontname.c_str() + 1);
    }
    if(!info) {
        info = TVPFontNames.Find(fontname);
    }
    return info;
}

#ifdef __EMSCRIPTEN__
bool TVPHasRegisteredFont(const ttstr &name) {
    return TVPFindFont(name) != nullptr;
}

int TVPRegisteredFontSimplifiedChineseScore(const ttstr &name) {
    TVPFontNamePathInfo *info = TVPFindFont(name);
    if(!info || info->IsInternalFallback || !info->CoversSimplifiedChinese) {
        return 0;
    }
    return info->ScCoverageScore;
}

bool TVPRegisteredFontCoversSimplifiedChinese(const ttstr &name) {
    return TVPRegisteredFontSimplifiedChineseScore(name) > 0;
}

ttstr TVPFindRegisteredSongtiFont(const ttstr &requested) {
    const auto view = [](const ttstr &name) {
        return std::u16string_view(name.c_str(), static_cast<std::size_t>(name.length()));
    };
    if(!FontNameCandidates::requestsSongti(view(requested))) return {};
    if(TVPHasRegisteredFont(requested)) return requested;
    for(const ttstr &name : {ttstr(TJS_W("宋体")), ttstr(TJS_W("SimSun"))})
        if(TVPHasRegisteredFont(name)) return name;

    // This registry can change after System.addFont. GetLast is a valid
    // element, so enumerate until the iterator is null, including that item.
    // Restrict normalization to this known family and keep selection stable
    // when several noncanonical spellings are registered.
    ttstr selected;
    for(auto it = TVPFontNames.GetFirst(); !it.IsNull(); ++it) {
        const ttstr &name = it.GetKey();
        if(FontNameCandidates::requestsSongti(view(name)) &&
           (selected.IsEmpty() || view(name) < view(selected)))
            selected = name;
    }
    return selected;
}

ttstr TVPLoadWebCjkFallbackFont() {
    const ttstr family(TJS_W("Noto Sans SC"));
    if(TVPHasRegisteredFont(family)) return family;
    static bool attempted = false;
    if(attempted) return {};
    attempted = true;
    // Load only when a known Windows family is unavailable. This is a Web
    // font substitution, not a claim of SimSun metric or appearance parity.
    // Registering it here also leaves the previously chosen default intact.
    static cocos2d::Data sWebCjkFallbackFontData;
    if(sWebCjkFallbackFontData.isNull()) {
        sWebCjkFallbackFontData =
            cocos2d::FileUtils::getInstance()->getDataFromFile(
                "NotoSansSC-Regular.otf");
    }
    if(!sWebCjkFallbackFontData.isNull()) {
        TVPInternalEnumFonts(
            sWebCjkFallbackFontData.getBytes(),
            sWebCjkFallbackFontData.getSize(),
            "NotoSansSC-Regular.otf",
            [](TVPFontNamePathInfo *) -> tTJSBinaryStream * {
                return new tTVPMemoryStream(
                    sWebCjkFallbackFontData.getBytes(),
                    static_cast<tjs_uint>(sWebCjkFallbackFontData.getSize()));
            });
    }
    return TVPHasRegisteredFont(family) ? family : ttstr();
}
#endif

tjs_uint32 tTVPttstrHash::Make(const ttstr &val) {
    const tjs_char *ptr = val.c_str();
    if(*ptr == 0)
        return 0;
    tjs_uint32 v = 0;
    while(*ptr) {
        v += *ptr;
        v += (v << 10);
        v ^= (v >> 6);
        ptr++;
    }
    v += (v << 3);
    v ^= (v >> 11);
    v += (v << 15);
    if(!v)
        v = (tjs_uint32)-1;
    return v;
}
