#include "production-font-cell.h"
#include <iostream>

static void require(bool condition, const char *message) {
    if(!condition) throw std::runtime_error(message);
}

#ifdef __EMSCRIPTEN__
static std::uint64_t nonzero(const tTVPCharacterData &data) {
    std::uint64_t count = 0;
    for(unsigned y = 0; y < data.BlackBoxY; ++y)
        for(unsigned x = 0; x < data.BlackBoxX; ++x)
            count += data.GetData()[y * data.Pitch + x] != 0;
    return count;
}

static std::uint64_t pixels(const tTVPCharacterData &data) {
    std::uint64_t checksum = 14695981039346656037ull;
    for(unsigned y = 0; y < data.BlackBoxY; ++y)
        for(unsigned x = 0; x < data.BlackBoxX; ++x)
            checksum = (checksum ^ data.GetData()[y * data.Pitch + x]) * 1099511628211ull;
    return checksum;
}

static std::uint64_t excluded(tTVPNativeBaseBitmap &scratch,
                              tTVPCharacterData &data, int x, int y) {
    tTVPDrawTextData draw{{0, 0, scratch.width, scratch.height}};
    tTVPRect destination;
    scratch.copiedNonzero = 0;
    scratch.InternalDrawText(&data, x, y, 0, &draw, destination);
    const auto total = nonzero(data);
    require(scratch.copiedNonzero <= total, "clip copied nonexistent alpha samples");
    return total - scratch.copiedNonzero;
}
#endif

static FT_Face open(FT_Library library, const char *path) {
    FT_Face face = nullptr;
    require(!FT_New_Face(library, path, 0, &face), "bundled static font did not open");
    require(!FT_HAS_MULTIPLE_MASTERS(face), "cell regression requires a fixed static face");
    return face;
}

#ifdef __EMSCRIPTEN__
static void checkMeasuredScratch(FT_Library library, const char *path) {
    FT_Face face = open(library, path);
    tFreeTypeFace driver(face);
    driver.SetHeight(24);
    FreeTypeFontRasterizer raster(driver);
    currentRasterizer = &raster;
    tTVPNativeBaseBitmap bitmap(raster, 24);
    tTJSNI_Font standalone;
    standalone.Font.Height = -24;
    tTJSNI_Font attached;
    attached.Layer = &bitmap;
    attached.Font.Height = -24;
    unsigned measurementFailures = 0;
    unsigned centeringFailures = 0;
    // Public font clients use CJK, punctuation and Latin, independently of any game.
    for(tjs_char ch : std::u16string(u"中文全学，。！？Agpy \u3000")) {
        const char16_t text[] = {ch, 0};
        auto original = std::unique_ptr<tTVPCharacterData>(driver.GetGlyphFromCharcode(ch));
        require(original != nullptr, "generic test glyph is absent from static face");
        const auto originalPixels = pixels(*original);
        const int baseline = driver.GetAscent();
        const auto originalAdvance = original->Metrics.CellIncX;
        bitmap.CachedText.Clear();
        int width = 0, extentHeight = 0;
        raster.GetTextExtent(ch, width, extentHeight);
        const int bitmapHeight = bitmap.GetTextHeight(text);
        const int attachedHeight = attached.GetTextHeight(text);
        const int standaloneHeight = standalone.GetTextHeight(text);
        // Canonical KiriKiri / Kirikiroid2 contract: Font.getTextHeight returns
        // abs(Font.Height), matching all four native reference binaries.
        measurementFailures += bitmapHeight != 24 ||
            attachedHeight != 24 || standaloneHeight != 24;
        require(width == originalAdvance && bitmap.GetTextWidth(text) == width,
                "height measurement changed the actual glyph advance");
        if(ch >= 0x4e00 && ch <= 0x9fff) {
            // Standard KAG3 NameLayer valign=0 centering inside a 32px frame:
            // y = (frameHeight - font.getTextHeight(text)) / 2
            constexpr int frameHeight = 32;
            const int drawY = (frameHeight - bitmapHeight) / 2;
            tTVPNativeBaseBitmap frame(raster, 24);
            frame.width = width + 8;
            frame.height = frameHeight;
            const auto lost = excluded(frame, *original, 4, drawY);
            const int inkTop = drawY + original->OriginY;
            const int inkBottom = inkTop + static_cast<int>(original->BlackBoxY);
            const int topMargin = inkTop;
            const int bottomMargin = frameHeight - inkBottom;
            std::cout << "static char=" << std::hex << unsigned(ch) << std::dec
                      << " requested=24 baseline=" << baseline
                      << " height=" << bitmapHeight << '/' << standaloneHeight
                      << " drawY=" << drawY << " inkY=" << inkTop << '/' << inkBottom
                      << " margins=" << topMargin << '/' << bottomMargin
                      << " excludedNonzero=" << lost << std::endl;
            centeringFailures += (lost != 0) || (topMargin < 2) || (bottomMargin < 2);
        }
        require(bitmap.Font.Height == -24 && standalone.Font.Height == -24 &&
                    face->size->metrics.y_ppem == 24 && driver.GetAscent() == baseline,
                "measurement rescaled nominal font size or changed the shared baseline");
        auto after = std::unique_ptr<tTVPCharacterData>(driver.GetGlyphFromCharcode(ch));
        require(after && pixels(*after) == originalPixels &&
                    after->Metrics.CellIncX == originalAdvance,
                "measurement changed rasterized glyph pixels or advance");
    }
    bitmap.CachedText.Clear();
    require(bitmap.GetTextHeight(u"中文Ag") == 24 &&
                standalone.GetTextHeight(u"中文Ag") == 24,
            "multi-character measurement did not preserve nominal font height");
    standalone.Font.Height = 24;
    require(standalone.GetTextHeight(u"中文Ag") == 24 && standalone.Font.Height == 24,
            "positive nominal font height changed the measured height or caller's font state");
    FT_Done_Face(face);
    require(!centeringFailures, "vertically centered CJK glyph touched or clipped the frame edge");
    require(!measurementFailures, "public font measurement departed from nominal abs(Font.Height)");
}

static void checkExistingBody(FT_Library library, const char *path) {
    FT_Face face = open(library, path);
    tFreeTypeFace driver(face);
    driver.SetHeight(40);
    FreeTypeFontRasterizer raster(driver);
    for(tjs_char ch : std::u16string(u"中文，。Ag")) {
        auto glyph = std::unique_ptr<tTVPCharacterData>(driver.GetGlyphFromCharcode(ch));
        require(glyph != nullptr, "bundled CJK control glyph missing");
        tTVPNativeBaseBitmap scratch(raster, 40);
        scratch.width = 1288;
        scratch.height = 58;
        require(!excluded(scratch, *glyph, 4, 14), "existing body glyph clips after cell change");
        glyph->Blur(4096, 3);
        require(!excluded(scratch, *glyph, 4, 14), "existing body outline/descender clips after cell change");
    }
    FT_Done_Face(face);
    std::cout << "bundled 40px/y14/58 body and outline control passed\n";
}

static void checkStoredFontFallback(FT_Library library, const char *path) {
    FT_Face face = open(library, path);
    tFreeTypeFace driver(face);
    driver.SetHeight(44);
    FreeTypeFontRasterizer raster(driver);
    tTVPNativeBaseBitmap bitmap(raster, 44);
    PrerenderedFontFixture mapped;
    bitmap.PrerenderedFont = &mapped;
    require(bitmap.GetTextHeight(u"中") == 44 && bitmap.GetTextWidth(u"中") == 44,
            "stored font item lost its nominal measurement");
    require(bitmap.GetTextHeight(u"文") == 44,
            "missing stored item departed from nominal font height");
    require(bitmap.GetTextHeight(u"中文") == 44 && bitmap.GetTextWidth(u"中文") == 88,
            "mixed stored/native measurement failed to keep nominal height and advances");
    FT_Done_Face(face);
    std::cout << "stored item nominal height and real FreeType fallback passed\n";
}
#else
static void checkNativeUnchanged(FT_Library library, const char *path) {
    FT_Face face = open(library, path);
    tFreeTypeFace driver(face);
    driver.SetHeight(44);
    FreeTypeFontRasterizer raster(driver);
    currentRasterizer = &raster;
    tTVPNativeBaseBitmap bitmap(raster, 44);
    tTJSNI_Font standalone;
    standalone.Font.Height = -44;
    require(bitmap.GetTextHeight(u"中文Ag") == 44 &&
                standalone.GetTextHeight(u"中文Ag") == 44,
            "Web cell measurement changed the native nominal-height contract");
    require(driver.GetAscent() == face->ascender * 44 / face->units_per_EM,
            "Web ascent rounding changed the native baseline");
    FT_Done_Face(face);
    std::cout << "native font height and baseline control passed\n";
}
#endif

int main(int argc, char **argv) {
    try {
        require(argc == 3, "static and default font paths required");
        FT_Library library = nullptr;
        require(!FT_Init_FreeType(&library), "FreeType unavailable");
#ifdef __EMSCRIPTEN__
        checkExistingBody(library, argv[2]);
        checkMeasuredScratch(library, argv[1]);
        checkStoredFontFallback(library, argv[1]);
#else
        checkNativeUnchanged(library, argv[1]);
#endif
        FT_Done_FreeType(library);
        std::cout << "real font cell measurement and scratch clipping passed\n";
    } catch(const std::exception &error) {
        std::cerr << "font cell measurement regression: " << error.what() << '\n';
        return 1;
    }
}
