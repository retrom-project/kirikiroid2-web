#!/usr/bin/env python3
"""Static scan for Web SDL->Cocos->VK key coverage and active-window pointer guards."""

from __future__ import annotations

import os
import re
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
GLVIEW = ROOT / "vcpkg/ports/cocos2dx/patch/cocos2d-x/cocos/platform/emscripten/CCGLViewImpl-emscripten.cpp"
KEYCONV = ROOT / "cpp/core/environ/cocos2d/CCKeyCodeConv.cpp"
MAINSCENE = ROOT / "cpp/core/environ/cocos2d/MainScene.cpp"


def extract_emitted_cocos_keys() -> list[str]:
    text = GLVIEW.read_text(encoding="utf-8")
    keys = sorted(set(re.findall(r"EventKeyboard::KeyCode::(KEY_[A-Z0-9_]+)", text)))
    keys = [k for k in keys if k != "KEY_NONE"]
    if not keys:
        raise SystemExit("NO_WEB_COCOS_KEYS_FOUND")
    return keys


def verify_key_mapping_compiled(keys: list[str]) -> None:
    keyconv_src = KEYCONV.read_text(encoding="utf-8")
    # Build a self-contained host test compiling the production CCKeyCodeConv.cpp
    # under -D__EMSCRIPTEN__ with a minimal stub header for EventKeyboard::KeyCode.
    all_case_keys = sorted(set(keys) | set(re.findall(r"KeyCode::(KEY_[A-Z0-9_]+)", keyconv_src)))
    all_case_keys = sorted(set(all_case_keys) | {
        f"KEY_{c}" for c in list("0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ")
    } | {
        f"KEY_F{i}" for i in range(1, 13)
    } | {
        "KEY_PAUSE", "KEY_PRINT", "KEY_ESCAPE", "KEY_TAB", "KEY_RETURN",
        "KEY_INSERT", "KEY_HOME", "KEY_DELETE", "KEY_END", "KEY_SPACE",
    })
    enum_body = ",\n".join(f"        {k}" for k in all_case_keys)
    checks = "\n".join(
        f'    assert(TVPConvertKeyCodeToVKCode(cocos2d::EventKeyboard::KeyCode::{k}) != 0 && "{k}");'
        for k in keys
    )
    with tempfile.TemporaryDirectory(prefix="krkr2-web-key-map-") as tmpdir:
        tmp = Path(tmpdir)
        (tmp / "CCKeyCodeConv.h").write_text(
            f"""#pragma once
enum tTVPMouseButton {{ mbLeft, mbMiddle, mbRight }};
namespace cocos2d {{
class EventKeyboard {{
public:
    enum class KeyCode {{
        KEY_NONE,
{enum_body}
    }};
}};
}}
#include <string>
#include <unordered_map>
int TVPConvertMouseBtnToVKCode(tTVPMouseButton _mouseBtn);
int TVPConvertKeyCodeToVKCode(cocos2d::EventKeyboard::KeyCode keyCode);
int TVPConvertPadKeyCodeToVKCode(int keyCode);
const std::unordered_map<std::string, int> &TVPGetVKCodeNameMap();
""",
            encoding="utf-8",
        )
        (tmp / "driver.cpp").write_text(
            f"""#include "CCKeyCodeConv.h"
#include "vkdefine.h"
#include <cassert>

int main() {{
{checks}
    assert(TVPConvertKeyCodeToVKCode(cocos2d::EventKeyboard::KeyCode::KEY_ENTER) == VK_RETURN);
    assert(TVPConvertKeyCodeToVKCode(cocos2d::EventKeyboard::KeyCode::KEY_RETURN) == VK_RETURN);
    assert(TVPConvertKeyCodeToVKCode(cocos2d::EventKeyboard::KeyCode::KEY_KP_ENTER) == VK_RETURN);
    return 0;
}}
""",
            encoding="utf-8",
        )
        src_copy = tmp / "CCKeyCodeConv.cpp"
        src_copy.write_text(keyconv_src, encoding="utf-8")
        exe = tmp / "key-map-test"
        subprocess.run([
            os.environ.get("CXX", "c++"),
            "-std=c++17",
            "-Wall",
            "-Wextra",
            "-D__EMSCRIPTEN__",
            "-I", str(tmp),
            "-I", str(ROOT / "cpp/core/environ"),
            str(src_copy),
            str(tmp / "driver.cpp"),
            "-o", str(exe),
        ], check=True)
        subprocess.run([str(exe)], check=True)


def verify_mouse_active_window_guards() -> None:
    text = MAINSCENE.read_text(encoding="utf-8")
    for fn in ("onMouseDownEvent", "onMouseUpEvent", "onMouseMoveEvent", "onMouseScroll"):
        m = re.search(rf"void\s+{fn}\s*\([^)]*\)\s*\{{(?P<body>.*?)\n    \}}", text, re.S)
        if not m:
            raise SystemExit(f"MISSING_MOUSE_HANDLER:{fn}")
        body = m.group("body")
        if "_currentWindowLayer" not in body:
            raise SystemExit(f"UNBOUND_MOUSE_HANDLER:{fn}")
    if "resolveModalPresentationHost" not in text:
        raise SystemExit("MISSING_MODAL_PRESENTATION_HOST_RESOLVER")


def verify_web_navigation_and_wheel(keys: list[str]) -> None:
    required = {
        "KEY_ENTER", "KEY_KP_ENTER", "KEY_DELETE", "KEY_PG_UP", "KEY_PG_DOWN",
        "KEY_HOME", "KEY_END", "KEY_INSERT", "KEY_ESCAPE", "KEY_SPACE",
        "KEY_LEFT_ARROW", "KEY_RIGHT_ARROW", "KEY_UP_ARROW", "KEY_DOWN_ARROW",
        *(f"KEY_F{i}" for i in range(1, 13)),
    }
    missing = sorted(required - set(keys))
    if missing:
        raise SystemExit(f"MISSING_WEB_SDL_KEYS:{','.join(missing)}")
    glview_text = GLVIEW.read_text(encoding="utf-8")
    if "SDL_MOUSEWHEEL" not in glview_text or "MOUSE_SCROLL" not in glview_text:
        raise SystemExit("MISSING_WEB_MOUSE_WHEEL_DISPATCH")


def verify_web_sfnt_font_registration() -> None:
    font_impl = (ROOT / "cpp/core/visual/FontImpl.cpp").read_text(encoding="utf-8")
    for marker in (
        "TT_MS_LANGID_ENGLISH_UNITED_STATES",
        "TT_NAME_ID_FULL_NAME",
        "for(auto it = TVPFontNames.GetFirst(); !it.IsNull(); ++it)",
    ):
        if marker not in font_impl:
            raise SystemExit(f"MISSING_WEB_SFNT_FONT_CONTRACT:{marker}")


def main() -> int:
    keys = extract_emitted_cocos_keys()
    verify_web_navigation_and_wheel(keys)
    verify_key_mapping_compiled(keys)
    verify_mouse_active_window_guards()
    verify_web_sfnt_font_registration()
    print(f"Web key mapping ({len(keys)} keys), wheel dispatch, pointer guards, and SFNT font registration passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
