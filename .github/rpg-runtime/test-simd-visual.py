#!/usr/bin/env python3
"""Verify production SIMD128/scalar visual kernels (Resize, Resample, tvpgl, blend_function)."""
import os
from pathlib import Path
import shutil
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


def find_emxx() -> str | None:
    if emxx := shutil.which("em++"):
        return emxx
    candidates = []
    if emsdk := os.environ.get("EMSDK"):
        candidates.append(Path(emsdk) / "upstream/emscripten/em++")
    if tc := os.environ.get("KIRIKIRI_RUNTIME_TOOLCHAIN_ROOT"):
        candidates.append(Path(tc) / "emsdk-6.0.9/upstream/emscripten/em++")
    # Walk up looking for tools/kirikiroid2-runtime-linux-x64
    for parent in ROOT.parents:
        candidates.append(
            parent / "tools/kirikiroid2-runtime-linux-x64/emsdk-6.0.9/upstream/emscripten/em++"
        )
    for cand in candidates:
        if cand.is_file() and os.access(cand, os.X_OK):
            return str(cand)
    return None


tvpgl_src = (ROOT / "cpp/core/visual/tvpgl.cpp").read_text()
blend_src = (ROOT / "cpp/core/visual/gl/blend_function.cpp").read_text()
resample_src = (ROOT / "cpp/core/visual/gl/ResampleImage.cpp").read_text()

tvpgl_simd_helpers = "\n".join([
    "#if defined(__wasm_simd128__)",
    extract_c_function(tvpgl_src, "static inline v128_t TVPSimdAddAlphaBlend4_n_a("),
    extract_c_function(tvpgl_src, "static inline v128_t TVPSimdAddAlphaBlend4_a_a("),
    "#endif",
])

extracted = "\n\n".join([
    tvpgl_simd_helpers,
    extract_c_function(tvpgl_src, "static inline tjs_uint32 TVPAlphaBlendHDAMixedBlockFormulaLike_0xA85BB8("),
    extract_c_function(tvpgl_src, "TVP_GL_FUNC_DECL(void, TVPAlphaBlend_0xA85BB8_c,"),
    extract_c_function(tvpgl_src, "TVP_GL_FUNC_DECL(void, TVPAlphaBlend_o_c,"),
    extract_c_function(tvpgl_src, "TVP_GL_FUNC_DECL(void, TVPAlphaBlend_HDA_o_c,"),
    extract_c_function(tvpgl_src, "static inline tjs_uint32 TVPAlphaBlendDFormulaLike_0xA862C8("),
    extract_c_function(tvpgl_src, "TVP_GL_FUNC_DECL(void, TVPAlphaBlend_d_0xA862C8_c,"),
    extract_c_function(tvpgl_src, "TVP_GL_FUNC_DECL(void, TVPAlphaBlend_a_c,"),
    extract_c_function(tvpgl_src, "TVP_GL_FUNC_DECL(void, TVPAlphaBlend_do_c,"),
    extract_c_function(tvpgl_src, "TVP_GL_FUNC_DECL(void, TVPAlphaBlend_ao_c,"),
    extract_c_function(tvpgl_src, "TVP_GL_FUNC_DECL(void, TVPAlphaColorMat_c,"),
    extract_c_function(tvpgl_src, "TVP_GL_FUNC_DECL(void, TVPAdditiveAlphaBlend_c,"),
    extract_c_function(tvpgl_src, "TVP_GL_FUNC_DECL(void, TVPAdditiveAlphaBlend_HDA_c,"),
    extract_c_function(tvpgl_src, "TVP_GL_FUNC_DECL(void, TVPAdditiveAlphaBlend_o_c,"),
    extract_c_function(tvpgl_src, "TVP_GL_FUNC_DECL(void, TVPAdditiveAlphaBlend_HDA_o_c,"),
    extract_c_function(tvpgl_src, "TVP_GL_FUNC_DECL(void, TVPAdditiveAlphaBlend_a_c,"),
    extract_c_function(tvpgl_src, "TVP_GL_FUNC_DECL(void, TVPAdditiveAlphaBlend_ao_c,"),
    extract_c_function(tvpgl_src, "TVP_GL_FUNC_DECL(void, TVPConvertAlphaToAdditiveAlpha_c,"),
    extract_c_function(tvpgl_src, "TVP_GL_FUNC_DECL(void, TVPUnivTransBlend_c,"),
    extract_c_function(tvpgl_src, "TVP_GL_FUNC_DECL(void, TVPUnivTransBlend_d_c,"),
    extract_c_function(tvpgl_src, "TVP_GL_FUNC_DECL(void, TVPUnivTransBlend_a_c,"),
    extract_c_function(tvpgl_src, "TVP_GL_FUNC_DECL(void, TVPReverseRGB_c,"),
    extract_c_function(blend_src, "template <typename functor>\nstatic inline void blend_func_c(tjs_uint32 *__restrict dest,"),
    extract_c_function(blend_src, "template <typename functor>\nstatic inline void overlap_blend_func_c("),
    extract_c_function(blend_src, "template <typename functor>\nstatic void overlap_copy_func_c("),
    extract_c_function(blend_src, "static void TVP_remove_const_opacity("),
    extract_c_function(blend_src, "static void TVP_color_copy("),
    extract_c_function(blend_src, "static void TVP_alpha_copy("),
    extract_c_function(blend_src, "static void TVP_color_opaque("),
    extract_c_function(blend_src, "static void TVP_const_alpha_blend("),
    extract_c_function(blend_src, "static void TVP_const_alpha_blend_hda("),
    extract_c_function(blend_src, "static void TVP_const_alpha_blend_d("),
    extract_c_function(blend_src, "static void TVP_const_alpha_blend_a("),
    extract_c_function(blend_src, "static void TVP_const_alpha_blend_SD("),
    extract_c_function(blend_src, "static void TVP_sd_const_alpha_blend_a_SD("),
    extract_c_function(blend_src, "static void TVP_sd_const_alpha_blend_d_SD("),
    extract_c_function(blend_src, "template <int tshift, bool HDA>\nstatic inline void apply_color_map_simd_loop("),
    extract_c_function(blend_src, "template <bool is65>\nstatic inline void apply_color_map_d_simd_loop("),
    extract_c_function(blend_src, "template <int tshift>\nstatic inline void apply_color_map_a_simd_loop("),
    extract_c_function(blend_src, "static void TVP_apply_color_map65("),
    extract_c_function(blend_src, "static void TVP_apply_color_map65_HDA("),
    extract_c_function(blend_src, "static void TVP_apply_color_map65_o("),
    extract_c_function(blend_src, "static void TVP_apply_color_map65_HDA_o("),
    extract_c_function(blend_src, "static void TVP_apply_color_map65_d("),
    extract_c_function(blend_src, "static void TVP_apply_color_map65_a("),
    extract_c_function(blend_src, "static void TVP_apply_color_map65_do("),
    extract_c_function(blend_src, "static void TVP_apply_color_map65_ao("),
    extract_c_function(blend_src, "static void TVP_apply_color_map("),
    extract_c_function(blend_src, "static void TVP_apply_color_map_HDA("),
    extract_c_function(blend_src, "static void TVP_apply_color_map_o("),
    extract_c_function(blend_src, "static void TVP_apply_color_map_HDA_o("),
    extract_c_function(blend_src, "static void TVP_apply_color_map_d("),
    extract_c_function(blend_src, "static void TVP_apply_color_map_a("),
    extract_c_function(blend_src, "static void TVP_apply_color_map_do("),
    extract_c_function(blend_src, "static void TVP_apply_color_map_ao("),
    extract_c_function(blend_src, "static void TVP_fill_argb("),
    extract_c_function(blend_src, "static void TVP_const_color_copy("),
    extract_c_function(blend_src, "static void TVP_const_alpha_copy("),
    extract_c_function(blend_src, "static void TVP_const_alpha_fill_blend("),
    extract_c_function(blend_src, "static void TVP_const_alpha_fill_blend_d("),
    extract_c_function(blend_src, "static void TVP_const_alpha_fill_blend_a("),
    extract_c_function(blend_src, "static void TVP_add_blend("),
    extract_c_function(blend_src, "static void TVP_add_blend_HDA("),
    extract_c_function(blend_src, "static void TVP_add_blend_o("),
    extract_c_function(blend_src, "static void TVP_add_blend_HDA_o("),
    extract_c_function(blend_src, "static void TVP_sub_blend("),
    extract_c_function(blend_src, "static void TVP_sub_blend_HDA("),
    extract_c_function(blend_src, "static void TVP_sub_blend_o("),
    extract_c_function(blend_src, "static void TVP_sub_blend_HDA_o("),
    extract_c_function(blend_src, "static void TVP_mul_blend("),
    extract_c_function(blend_src, "static void TVP_mul_blend_HDA("),
    extract_c_function(blend_src, "static void TVP_mul_blend_o("),
    extract_c_function(blend_src, "static void TVP_mul_blend_HDA_o("),
    extract_c_function(blend_src, "static void TVP_darken_blend("),
    extract_c_function(blend_src, "static void TVP_darken_blend_HDA("),
    extract_c_function(blend_src, "static void TVP_darken_blend_o("),
    extract_c_function(blend_src, "static void TVP_darken_blend_HDA_o("),
    extract_c_function(blend_src, "static void TVP_lighten_blend("),
    extract_c_function(blend_src, "static void TVP_lighten_blend_HDA("),
    extract_c_function(blend_src, "static void TVP_lighten_blend_o("),
    extract_c_function(blend_src, "static void TVP_lighten_blend_HDA_o("),
    extract_c_function(blend_src, "static void TVP_screen_blend("),
    extract_c_function(blend_src, "static void TVP_screen_blend_HDA("),
    extract_c_function(blend_src, "static void TVP_screen_blend_o("),
    extract_c_function(blend_src, "static void TVP_screen_blend_HDA_o("),
    extract_c_function(blend_src, "template <bool HDA, bool useOpa>\nstatic inline void ps_alpha_blend_simd_loop("),
    extract_c_function(blend_src, "static void TVP_ps_alpha_blend("),
    extract_c_function(blend_src, "static void TVP_ps_alpha_blend_HDA("),
    extract_c_function(blend_src, "static void TVP_ps_alpha_blend_o("),
    extract_c_function(blend_src, "static void TVP_ps_alpha_blend_HDA_o("),
    extract_c_function(blend_src, "static void TVP_do_gray_scale("),
])
resample_extracted = "\n\n".join([
    extract_c_function(resample_src, "inline void samplingVertical("),
    extract_c_function(resample_src, "inline void samplingHorizontal("),
])

with tempfile.TemporaryDirectory(prefix="kirikiri-simd-visual-") as directory:
    scratch = Path(directory)
    (scratch / "production_kernels.inc").write_text(extracted)
    (scratch / "resample_kernels.inc").write_text(resample_extracted)
    test_cpp = str(ROOT / "tests/web/simd_visual_kernels.test.cpp")
    visual_dir = str(ROOT / "cpp/core/visual")
    gl_dir = str(ROOT / "cpp/core/visual/gl")

    # 1. Host C++ test (scalar fallback paths)
    host_bin = scratch / "simd-visual-host"
    subprocess.run([
        os.environ.get("CXX", "c++"),
        "-std=c++17", "-O2", "-Wall", "-Wextra", "-Wno-implicit-fallthrough", "-Wno-unused-parameter", "-Wno-unused-variable", "-Werror",
        "-I", str(scratch), "-I", visual_dir, "-isystem", gl_dir,
        test_cpp, "-o", str(host_bin),
    ], check=True)
    subprocess.run([str(host_bin)], check=True)

    # 2. Real WebAssembly SIMD128 execution via em++ + node (when Emscripten is available)
    emxx = find_emxx()
    if emxx:
        wasm_js = scratch / "simd-visual-wasm.cjs"
        subprocess.run([
            emxx,
            "-std=c++17", "-O2", "-msimd128", "-Wall", "-Wextra", "-Wno-implicit-fallthrough", "-Wno-unused-parameter", "-Wno-unused-variable", "-Werror",
            "-sALLOW_MEMORY_GROWTH=1",
            "-sENVIRONMENT=node",
            "-I", str(scratch), "-I", visual_dir, "-isystem", gl_dir,
            test_cpp, "-o", str(wasm_js),
        ], check=True)
        res = subprocess.run(["node", str(wasm_js)], check=True, capture_output=True, text=True)
        print(res.stdout, end="")
        if "wasm_simd128" not in res.stdout:
            raise RuntimeError(f"Expected wasm_simd128 test output, got: {res.stdout!r}")
    else:
        print("em++ not found; skipped wasm_simd128 execution (host scalar passed)")
