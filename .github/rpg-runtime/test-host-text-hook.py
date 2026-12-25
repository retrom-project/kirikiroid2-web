#!/usr/bin/env python3
"""Verify Web HostTextHook RTXTTHK1 decoding, KAG rewriting, and Emscripten bridge."""

import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
scratch = ROOT / "out/host-text-hook-validation"
scratch.mkdir(parents=True, exist_ok=True)
cxx = os.environ.get("CXX", "g++")

with tempfile.TemporaryDirectory(dir=scratch) as directory:
    tmp = Path(directory)

    # 1. Pure portable C++17 and C++20 native unit tests (no stubs).
    for std in ("c++17", "c++20"):
        exe = tmp / f"host-text-hook-{std}"
        subprocess.run([
            cxx, f"-std={std}", "-Wall", "-Wextra", "-Werror",
            "-I", str(ROOT),
            str(ROOT / "cpp/core/environ/web/HostTextHook.cpp"),
            str(ROOT / "tests/web/host_text_hook.test.cpp"),
            "-o", str(exe),
        ], check=True)
        subprocess.run([str(exe)], check=True)

    # 2. Emscripten bridge contract test with minimal stub headers.
    stub_inc = tmp / "stubs"
    stub_inc.mkdir()
    for hdr in ("tjsCommHead.h", "tjsString.h", "tjs.h", "MsgIntf.h", "StorageIntf.h", "SysInitIntf.h", "emscripten.h"):
        (stub_inc / hdr).write_text("// test stub\n", encoding="utf-8")
    bridge_exe = tmp / "host-text-hook-bridge"
    subprocess.run([
        cxx, "-std=c++17", "-Wall", "-Wextra", "-Werror",
        "-DKRKR2_TEST_EMSCRIPTEN_BRIDGE",
        "-I", str(stub_inc), "-I", str(ROOT),
        str(ROOT / "tests/web/host_text_hook.test.cpp"),
        "-o", str(bridge_exe),
    ], check=True)
    subprocess.run([str(bridge_exe)], check=True)

print("Web HostTextHook tests passed")
