#!/usr/bin/env python3
"""Verify Web HostResourceOverlay resolution for file://, archive>, and RHx4 arc:// paths."""

import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
scratch = ROOT / "out/host-resource-overlay-validation"
scratch.mkdir(parents=True, exist_ok=True)
with tempfile.TemporaryDirectory(dir=scratch) as directory:
    tmp = Path(directory)
    stub_inc = tmp / "stubs"
    stub_inc.mkdir()
    for hdr in ("tjsCommHead.h", "tjsString.h", "StorageIntf.h", "SysInitIntf.h", "emscripten.h"):
        (stub_inc / hdr).write_text("// test stub\n", encoding="utf-8")
    executable = tmp / "host-resource-overlay-test"
    subprocess.run([
        os.environ.get("CXX", "c++"), "-std=c++17", "-Wall", "-Wextra", "-Werror",
        "-I", str(stub_inc), "-I", str(ROOT),
        str(ROOT / "tests/web/host_resource_overlay.test.cpp"),
        "-o", str(executable),
    ], check=True)
    subprocess.run([str(executable)], check=True)
print("Web HostResourceOverlay tests passed")
