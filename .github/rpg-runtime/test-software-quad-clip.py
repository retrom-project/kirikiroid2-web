#!/usr/bin/env python3
"""Compile and run production software quad clipping/parallelogram helpers."""
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
source = (ROOT / "cpp/core/visual/RenderManager.cpp").read_text()

start = source.index("static bool isDoubleEqual(")
end = source.index("static iTVPTexture2D *(*_createStaticTexture2D)", start)
helpers = source[start:end]

with tempfile.TemporaryDirectory(prefix="kirikiri-quad-clip-") as directory:
    scratch = Path(directory)
    (scratch / "production-quad-helpers.h").write_text(helpers)
    executable = scratch / "software-quad-clip-test"
    subprocess.run([
        os.environ.get("CXX", "c++"), "-std=c++17", "-Wall", "-Wextra",
        "-Werror", "-I", str(scratch),
        str(ROOT / "tests/web/software_quad_clip.test.cpp"),
        "-o", str(executable),
    ], check=True)
    subprocess.run([str(executable)], check=True)
