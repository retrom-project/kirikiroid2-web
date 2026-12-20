
#ifndef __FREE_TYPE_FONT_RASTERIZER_H__
#define __FREE_TYPE_FONT_RASTERIZER_H__

#include "tjsCommHead.h"
#include "CharacterData.h"
#include "FontRasterizer.h"
#include <memory>
#include <vector>

class FreeTypeFontRasterizer : public FontRasterizer {
    struct CachedFace {
        ttstr Name;
        tjs_uint32 KeyOptions;
        std::unique_ptr<class tFreeTypeFace> Face;
    };
    static constexpr size_t MaxCachedFaces = 16;

    tjs_int RefCount;
    class tFreeTypeFace *Face; //!< Active cached Face (non-owning)
    std::vector<CachedFace> FaceCache;
    class tFreeTypeFace *FaceFallback = nullptr;
    class tTVPNativeBaseBitmap *LastBitmap;
    tTVPFont CurrentFont;
    void ApplyFallbackFace();
    void ClearFaceCache();

public:
    FreeTypeFontRasterizer();
    ~FreeTypeFontRasterizer() override;
    void AddRef() override;
    void Release() override;
    void ApplyFont(class tTVPNativeBaseBitmap *bmp, bool force) override;
    void ApplyFont(const struct tTVPFont &font) override;
    void GetTextExtent(tjs_char ch, tjs_int &w, tjs_int &h) override;
    tjs_int GetAscentHeight() override;
    tTVPCharacterData *GetBitmap(const tTVPFontAndCharacterData &font,
                                 tjs_int aofsx, tjs_int aofsy) override;
    void GetGlyphDrawRect(const ttstr &text, struct tTVPRect &area) override;
};

#endif // __FREE_TYPE_FONT_RASTERIZER_H__
