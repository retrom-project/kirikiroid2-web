#!/usr/bin/env python3
"""Exercise JPEG header sniffing used by TVPLoadGraphicRouter/TVPLoadHeaderRouter."""
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
with tempfile.TemporaryDirectory(prefix="kirikiri-image-header-sniff-") as directory:
    executable = Path(directory) / "image-header-sniff-test"
    subprocess.run([
        os.environ.get("CXX", "c++"), "-std=c++17", "-Wall", "-Wextra", "-Werror",
        "-I", str(ROOT), str(ROOT / "tests/web/image_header_sniff.test.cpp"),
        "-o", str(executable),
    ], check=True)
    subprocess.run([str(executable)], check=True)
print("Image header sniff tests passed")
