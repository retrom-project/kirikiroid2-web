#!/usr/bin/env python3
"""Verify real-FreeType SC coverage probing, font_priority preservation/fallback, and .tft bypass."""
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]


def function(source: str, signature: str) -> str:
    start = source.index(signature)
    opening = source.index("{", start)
    depth, end = 1, opening + 1
    while depth:
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    return source[start:end]


font_impl = (ROOT / "cpp/core/visual/FontImpl.cpp").read_text(encoding="utf-8")
layer_bitmap = (ROOT / "cpp/core/visual/impl/LayerBitmapImpl.cpp").read_text(encoding="utf-8")
rasterizer = (ROOT / "cpp/core/visual/FreeTypeFontRasterizer.cpp").read_text(encoding="utf-8")

# Static contract checks for production fallback and TTC face-index wiring.
for marker in (
    "TVPWebTextHookFontPriority()",
    "TVPLoadWebCjkFallbackFont()",
):
    if marker not in rasterizer:
        raise SystemExit(f"MISSING_RASTERIZER_FALLBACK_CONTRACT:{marker}")

scratch_root = ROOT / "out/font-validation"
scratch_root.mkdir(parents=True, exist_ok=True)
with tempfile.TemporaryDirectory(dir=scratch_root) as directory:
    scratch = Path(directory)
    (scratch / "tjsCommHead.h").write_text('#include "tests/web/font_system_fixture.h"\n', encoding="utf-8")
    (scratch / "tjsHashSearch.h").touch()
    (scratch / "MsgIntf.h").touch()
    (scratch / "ConfigManager").mkdir()
    (scratch / "ConfigManager/IndividualConfigManager.h").touch()
    (scratch / "production-font-impl-sc.h").write_text(
        function(font_impl, "static void TVPRegisterFontFace(")
        + "\n"
        + function(font_impl, "int TVPRegisteredFontSimplifiedChineseScore(")
        + "\n"
        + function(font_impl, "bool TVPRegisteredFontCoversSimplifiedChinese(")
        + "\n"
        + function(font_impl, "ttstr TVPFindRegisteredSongtiFont(")
        + "\n",
        encoding="utf-8",
    )
    (scratch / "production-prerendered-seam.h").write_text(
        "struct tTVPPrerenderedFont { int RefCount = 1; void AddRef() { ++RefCount; } void Release() { --RefCount; } };\n"
        "struct tTVPPrerenderedFontMap { tTVPFont Font; tTVPPrerenderedFont *Object; };\n"
        "static std::vector<tTVPPrerenderedFontMap> TVPPrerenderedFontMapVector;\n"
        + function(layer_bitmap, "static tTVPPrerenderedFont *TVPGetPrerenderedMappedFont(")
        + "\n",
        encoding="utf-8",
    )
    apply_fallback = function(
        rasterizer, "void FreeTypeFontRasterizer::ApplyFallbackFace("
    ).replace("FreeTypeFontRasterizer::", "", 1)
    (scratch / "production-rasterizer-fallback-seam.h").write_text(
        "class tFreeTypeFace {\n"
        "public:\n"
        "    ttstr FontName;\n"
        "    int Height = 0;\n"
        "    tjs_uint32 Options = 0;\n"
        "    tFreeTypeFace(const ttstr &name, tjs_uint32 opts) : FontName(name), Options(opts) {}\n"
        "    const ttstr &GetFontName() const { return FontName; }\n"
        "    void SetHeight(int h) { Height = h; }\n"
        "    void SetOption(tjs_uint32 o) { Options |= o; }\n"
        "    void ClearOption(tjs_uint32 o) { Options &= ~o; }\n"
        "};\n"
        "class FreeTypeFontRasterizerFallbackHarness {\n"
        "public:\n"
        "    tFreeTypeFace *Face = nullptr;\n"
        "    tFreeTypeFace *FaceFallback = nullptr;\n"
        "    tTVPFont CurrentFont{};\n"
        "    ~FreeTypeFontRasterizerFallbackHarness() { delete FaceFallback; }\n"
        + apply_fallback
        + "\n};\n",
        encoding="utf-8",
    )

    pkg_flags = shlex.split(subprocess.check_output(
        ["pkg-config", "--cflags", "--libs", "freetype2"], text=True))
    executable = scratch / "font-sc-coverage-test"
    subprocess.run([
        os.environ.get("CXX", "c++"), "-std=c++17", "-Wall", "-Wextra", "-Werror",
        "-D__EMSCRIPTEN__",
        "-I", str(scratch), "-I", str(ROOT),
        "-I", str(ROOT / "tests/web"),
        "-isystem", str(ROOT / "cpp/core/utils"),
        str(ROOT / "tests/web/font_sc_coverage.test.cpp"),
        "-o", str(executable), *pkg_flags,
    ], check=True)
    dejavu = "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf"
    subprocess.run([
        str(executable),
        str(ROOT / "ui/cocos-studio/NotoSansSC-Regular.otf"),
        str(ROOT / "ui/cocos-studio/DroidSansFallback.ttf"),
        dejavu if Path(dejavu).exists() else "",
    ], check=True)
