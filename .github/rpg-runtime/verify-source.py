#!/usr/bin/env python3
"""Validate the fixed KiriKiri fork baseline and bookmark bridge."""

from __future__ import annotations

import json
from pathlib import Path


ROOT = Path(__file__).resolve().parents[2]
BASELINE = "13dda190f8370d02b6cf59286a088529b355658c"


def require(path: str, markers: tuple[str, ...]) -> None:
    text = (ROOT / path).read_text(encoding="utf-8")
    if any(marker not in text for marker in markers):
        raise SystemExit(f"RPG_RUNTIME_SOURCE_CONTRACT_INVALID:{path}")


def main() -> int:
    manifest = json.loads((ROOT / "retrom-fork.json").read_text(encoding="utf-8"))
    expected = {
        "schemaVersion": 1,
        "forkRepository": "https://github.com/retrom-project/kirikiroid2-web",
        "defaultBranch": "retrom/g13dda190f837",
        "upstreamMirrorBranch": "web",
        "upstreams": [
            {
                "role": "engine",
                "repository": "https://github.com/fenghengzhi/kirikiroid2-web",
                "refType": "COMMIT",
                "ref": BASELINE,
                "commit": BASELINE,
            }
        ],
        "releaseTagPattern": (
            r"^retrom-core-g13dda190f837-r[1-9][0-9]*"
            r"(-rc\.[1-9][0-9]*)?$"
        ),
        "adapterAbi": "kirikiri-content-io-v1",
        "releaseAssets": [
            "index.js", "index.wasm", "vlfs.js", "assets.zip", "LICENSE",
            "rpg-runtime-release.json",
        ],
    }
    if manifest != expected:
        raise SystemExit("RPG_RUNTIME_FORK_MANIFEST_INVALID")
    require("CMakeLists.txt", (
        "_krkr2_host_text_hook_abi",
        "_krkr2_host_text_hook_reload",
        "_krkr2_host_load_bookmark_is_ready",
        "_krkr2_host_cancel_bookmark_load",
        "_krkr2_host_observe_game_saves",
        "_krkr2_host_flush_game_saves",
        "_krkr2_host_finalize_native_exit", "_krkr2_host_request_exit",
        "_krkr2_host_bookmark_is_ready", "_krkr2_host_save_bookmark",
        "_krkr2_host_load_bookmark", "_krkr2_host_load_bookmark_state",
    ))
    require("cpp/core/environ/CMakeLists.txt", (
        "web/HostBookmarkBridge.cpp",
        "web/HostTextHook.cpp",
    ))
    require("cpp/core/environ/web/HostTextHook.h", (
        "!by_id_.empty()",
        "std::string *error = nullptr",
        "std::string_view script_path = {}",
        "TVPWebEnsureTextHookLoaded",
        "krkr2_host_text_hook_reload",
    ))
    require("cpp/core/environ/web/HostTextHook.cpp", (
        "IsValidUtf8",
        "RTXTTHK1 has invalid magic",
        "RTXTTHK1 unsupported version",
        "is invalid UTF-8",
        "[object ArrayBuffer]",
        "krkr2_host_text_hook_reload",
        "krkr2_web_text_hook_report_fatal",
        "TVPThrowExceptionMessage",
        "RewriteKagTagBody",
        "BuildScriptPathCandidates",
        "TVPGetPlacedPath",
    ))
    require("cpp/core/base/SysInitIntf.cpp", ("TVPWebEnsureTextHookLoaded",))
    require("platforms/web/main.cpp", ("krkr2_host_text_hook_reload",))
    require("cpp/core/visual/FontScCoverage.h", (
        "kScCoreProbe",
        "kScExtendedProbe",
        "FT_SFNT_OS2",
        "ulCodePageRange1",
        "classifyCjkRegion",
        "probeSimplifiedChinese",
    ))
    require("cpp/core/visual/FontImpl.cpp", (
        "TVPRegisterFontFace",
        "TVPRegisteredFontSimplifiedChineseScore",
        "probeSimplifiedChinese",
    ))
    require("cpp/core/visual/FontSystem.cpp", (
        "TVPRegisteredFontSimplifiedChineseScore",
    ))
    require("platforms/web/jspi_jsc_mainloop_fix.js", ("krkr2StopMainLoop",))
    require("cpp/core/environ/web/HostBookmarkBridge.cpp", (
        "krkr2_host_load_bookmark_is_ready",
        "krkr2_host_cancel_bookmark_load",
        "krkr2_host_observe_game_saves", "onGameSave", "onGameSaveImage",
        "krkr2_host_flush_game_saves", "saveSystemVariables",
        "krkr2_host_finalize_native_exit", "krkr2_host_request_exit", "onNativeExitRequested",
        "krkr2_host_bookmark_is_ready", "krkr2_host_save_bookmark",
        "krkr2_host_load_bookmark", "krkr2_host_load_bookmark_state",
        "findKagMethod", "kagReachedSavePoint", "scheduleKagLoad",
    ))
    require("vcpkg/ports/libgdiplus/portfile.cmake", (
        "vcpkg_cmake_config_fixup(CONFIG_PATH share/libgdiplus)",
    ))
    require("vcpkg/triplets/wasm32-emscripten.cmake", (
        'VCPKG_MAKE_BUILD_TRIPLET "--host=wasm32-unknown-emscripten"',
    ))
    require("platforms/web/vlfs.js", (
        "content-io-v1", "registerContent(path, handle, reader)",
        "e1f59c8e5e6c1175444a09c0e8c8c4095a3be6d6c3d836a1c594e4f67f026e21",
    ))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
