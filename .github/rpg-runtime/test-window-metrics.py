#!/usr/bin/env python3
"""Exercise windowEx cursor/metrics/hit-test helpers without the full renderer."""

import os
from pathlib import Path
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
source = (ROOT / "cpp/plugins/windowEx.cpp").read_text()
source = re.sub(r"//[^\n]*|/\*[\s\S]*?\*/", "", source)
assert "TVPMainWindow->GetCursorPos(" in source, \
    "System.getCursorPos must query TVPMainWindow->GetCursorPos"
assert "WindowExWeb::hitTestClient(" in source, \
    "Window.ncHitTest must evaluate WindowExWeb::hitTestClient"
assert "WindowExWeb::kSystemMetrics" in source, \
    "System.getSystemMetrics must populate standard Win32 metrics"
assert "WindowExWeb::resolveSystemMetric(" in source, \
    "System.getSystemMetrics must resolve and return metric values"
scratch_root = ROOT / "out/window-metrics-validation"
scratch_root.mkdir(parents=True, exist_ok=True)
with tempfile.TemporaryDirectory(dir=scratch_root) as directory:
    executable = Path(directory) / "metrics-test"
    subprocess.run([
        os.environ.get("CXX", "c++"), "-std=c++17", "-Wall", "-Wextra", "-Werror",
        "-I", str(ROOT), str(ROOT / "tests/web/web_window_metrics.test.cpp"),
        "-o", str(executable),
    ], check=True)
    subprocess.run([str(executable)], check=True)
print("Web windowEx cursor/metrics/hit-test tests passed")
