#!/usr/bin/env python3
"""Verify software ConstAlphaBlend HDA wiring and opaque DrawSprite blend sync."""
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]


def extract_c_function(source: str, marker: str) -> str:
    start = source.find(marker)
    if start < 0:
        raise RuntimeError(f"Could not find marker: {marker}")
    brace_start = source.find("{", start)
    if brace_start < 0:
        raise RuntimeError(f"Could not find opening brace for: {marker}")
    depth = 0
    i = brace_start
    while i < len(source):
        ch = source[i]
        if ch == "{":
            depth += 1
        elif ch == "}":
            depth -= 1
            if depth == 0:
                return source[start : i + 1]
        i += 1
    raise RuntimeError(f"Unterminated function body for: {marker}")


tvpgl_src = (ROOT / "cpp/core/visual/tvpgl.cpp").read_text()
rm_src = (ROOT / "cpp/core/visual/RenderManager.cpp").read_text()
main_scene_src = (ROOT / "cpp/core/environ/cocos2d/MainScene.cpp").read_text()

# 1. Software RenderManager must register ConstAlphaBlend with TVPConstAlphaBlend_HDA
#    so opaque DrawBuffer / HDA destinations never lose their 0xFF alpha channel.
assert "tTVPRenderMethod_BltWithOpa<59, TVPConstAlphaBlend_HDA>" in rm_src, (
    "RenderManager.cpp must bind ConstAlphaBlend to TVPConstAlphaBlend_HDA"
)
assert "tTVPRenderMethod_BltWithOpa<59, TVPConstAlphaBlend>" not in rm_src, (
    "RenderManager.cpp must not bind ConstAlphaBlend to non-HDA TVPConstAlphaBlend"
)

# 2. Primary window DrawSprite must sync GL blend state before TrianglesCommand
#    because Cocos2d-x Renderer::visitRenderQueue() calls glEnable(GL_BLEND)
#    before GLOBALZ_ZERO without updating ccGLStateCache.
assert "class TVPWindowDrawSprite : public cocos2d::Sprite" in main_scene_src
assert "cocos2d::GL::blendResetToCache();" in main_scene_src
assert "DrawSprite = TVPWindowDrawSprite::create();" in main_scene_src

# 3. Compile and run production TVPConstAlphaBlend_HDA_c verification.
body = extract_c_function(
    tvpgl_src, "TVP_GL_FUNC_DECL(void, TVPConstAlphaBlend_HDA_c,"
)
with tempfile.TemporaryDirectory(prefix="kirikiri-const-alpha-hda-") as directory:
    scratch = Path(directory)
    (scratch / "production_const_alpha_blend.inc").write_text(body)
    exe = scratch / "const-alpha-blend-hda-test"
    subprocess.run(
        [
            os.environ.get("CXX", "c++"),
            "-std=c++17",
            "-Wall",
            "-Wextra",
            "-Wno-implicit-fallthrough",
            "-Werror",
            "-I",
            str(scratch),
            str(ROOT / "tests/web/const_alpha_blend_hda.test.cpp"),
            "-o",
            str(exe),
        ],
        check=True,
    )
    subprocess.run([str(exe)], check=True)
