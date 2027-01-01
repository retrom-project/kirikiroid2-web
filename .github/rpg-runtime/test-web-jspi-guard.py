#!/usr/bin/env python3
"""Unit and wiring tests for Web JSPI input isolation and clock compensation."""

from __future__ import annotations

import os
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def check_source_wiring() -> None:
    checks = {
        "cpp/core/environ/web/Platform.cpp": (
            "WebJspiGuard.h",
            "krkr2_web_jspi_suspend_begin",
            "krkr2_web_jspi_suspend_end",
            "krkr2_web_filter_input_event",
            "krkr2_web_consume_cancelled_finger_up",
            "krkr2_web_consume_cancelled_mouse_up",
            "krkr2_web_set_mouse_up_cancelled",
            "krkr2_web_is_mouse_up_cancelled",
            "TVPGetRealTickCount",
            "TVPGetRealRoughTickCount32",
            "TVPWebLastRawRaf",
            "TVPWebJspiClock.accumulatedMs()",
        ),
        "cpp/core/environ/cocos2d/MainScene.cpp": (
            "web/WebJspiGuard.h",
            "krkr2_web_is_mouse_up_cancelled",
            "const bool hadMouseDown = _touchMoved;",
        ),
        "cpp/core/environ/web/VirtualLazyFS.cpp": (
            "WebJspiGuard.h",
            "TVPWebJspiSuspendScope suspendScope;",
        ),
        "cpp/core/sound/win32/WaveImpl.cpp": (
            "web/WebJspiGuard.h",
            "TVPWaveClockTickCount",
            "TVPWaveClockRoughTick32",
            "TVPWebJspiSuspendScope suspendScope;",
        ),
        "cpp/core/movie/ffmpeg/TimeUtils.cpp": (
            "TVPGetRealRoughTickCount32",
        ),
        "cpp/core/movie/ffmpeg/Timer.h": (
            "TVPGetRealRoughTickCount32",
        ),
        "cpp/core/utils/win32/TimerImpl.cpp": (
            "krkr2_web_is_jspi_suspended",
        ),
        "platforms/web/pthread_jspi.c": (
            "krkr2_web_jspi_suspend_begin",
            "krkr2_web_jspi_suspend_end",
            "leave_jspi_guard",
            "jspi_guarded",
        ),
        "vcpkg/ports/cocos2dx/patch/cocos2d-x/cocos/platform/emscripten/CCGLViewImpl-emscripten.cpp": (
            "SDL_SetEventFilter(sdlJspiEventFilter",
            "SDL_TOUCH_MOUSEID",
            "krkr2_web_filter_input_event",
            "krkr2_web_consume_cancelled_finger_up",
            "krkr2_web_consume_cancelled_mouse_up",
            "krkr2_web_set_mouse_up_cancelled",
            "handleTouchesCancel",
        ),
    }
    for rel_path, markers in checks.items():
        text = (ROOT / rel_path).read_text(encoding="utf-8")
        for marker in markers:
            if marker not in text:
                raise SystemExit(f"WEB_JSPI_GUARD_WIRING_MISSING:{rel_path}:{marker}")


def run_cpp_unit_tests() -> None:
    driver = r"""
#include "WebJspiGuard.h"

#include <atomic>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <thread>

using tvp::web::WebJspiClockCompensator;
using tvp::web::WebJspiInputIsolator;
using EK = WebJspiInputIsolator::EventKind;

static bool approx(double a, double b, double eps = 1e-3) {
    return std::fabs(a - b) <= eps;
}

static void testClockCompensation() {
    WebJspiClockCompensator clock;
    int64_t rawUs = 1000000; // 1000 ms
    auto sample = [&]() { return rawUs; };

    assert(!clock.isSuspended());
    assert(approx(clock.compensatedNowMs(sample), 1000.0));

    // Normal advance before stall.
    rawUs = 1153000; // 1153 ms (+153 ms)
    assert(approx(clock.compensatedNowMs(sample), 1153.0));

    // Enter JSPI stall (like cold SE094 fetch during 1500ms crossfade).
    clock.beginSuspend(rawUs);
    assert(clock.isSuspended());

    // Wall clock advances 1542 ms while suspended; engine clock stays frozen.
    rawUs = 2695000;
    assert(approx(clock.compensatedNowMs(sample), 1153.0));

    // Nested suspend inside outer suspend must not double-count or resume early.
    clock.beginSuspend(rawUs);
    rawUs = 2800000;
    clock.endSuspend(rawUs);
    assert(clock.isSuspended());
    assert(approx(clock.compensatedNowMs(sample), 1153.0));

    // Resume outer suspend at +1542 ms + 105 ms = +1647 ms total stall.
    clock.endSuspend(rawUs);
    assert(!clock.isSuspended());
    assert(approx(clock.accumulatedMs(), 1647.0));
    assert(approx(clock.compensatedNowMs(sample), 1153.0));

    // First resumed frame 16 ms later advances smoothly by 16 ms, not 1663 ms.
    rawUs = 2816000;
    assert(approx(clock.compensatedNowMs(sample), 1169.0));

    // Second consecutive stall accumulates cleanly.
    clock.beginSuspend(rawUs);
    rawUs = 3816000; // +1000 ms stall
    assert(approx(clock.compensatedNowMs(sample), 1169.0));
    clock.endSuspend(rawUs);
    assert(approx(clock.accumulatedMs(), 2647.0));
    assert(approx(clock.compensatedNowMs(sample), 1169.0));

    // Guard against unmatched endSuspend.
    clock.endSuspend(rawUs);
    assert(!clock.isSuspended());
    assert(approx(clock.accumulatedMs(), 2647.0));

    // Explicit suspended_ flag handles rawNowUs == 0 cleanly without sentinel bug.
    WebJspiClockCompensator zeroClock;
    int64_t zeroRawUs = 0;
    auto zeroSample = [&]() { return zeroRawUs; };
    zeroClock.beginSuspend(0);
    assert(zeroClock.isSuspended());
    zeroRawUs = 500000; // +500 ms wall clock while suspended from t=0
    assert(approx(zeroClock.compensatedNowMs(zeroSample), 0.0));
    zeroClock.endSuspend(zeroRawUs);
    assert(!zeroClock.isSuspended());
    assert(approx(zeroClock.accumulatedMs(), 500.0));
    assert(approx(zeroClock.compensatedNowMs(zeroSample), 0.0));
}

static void testClockMultithreadMonotonicity() {
    WebJspiClockCompensator clock;
    std::atomic<int64_t> simRawUs{10000000};
    std::atomic<bool> done{false};
    std::atomic<bool> violated{false};

    std::thread reader([&]() {
        double last = 0.0;
        while(!done.load(std::memory_order_acquire)) {
            const double cur = clock.compensatedNowMs(
                [&]() { return simRawUs.load(std::memory_order_acquire); });
            if(cur + 1e-6 < last) {
                violated.store(true, std::memory_order_release);
                break;
            }
            last = cur;
        }
    });

    for(int i = 0; i < 2000; ++i) {
        const int64_t start = simRawUs.fetch_add(500, std::memory_order_acq_rel) + 500;
        clock.beginSuspend(start);
        const int64_t end = simRawUs.fetch_add(15000, std::memory_order_acq_rel) + 15000;
        clock.endSuspend(end);
        simRawUs.fetch_add(1000, std::memory_order_acq_rel);
    }
    done.store(true, std::memory_order_release);
    reader.join();
    assert(!violated.load());
    assert(approx(clock.accumulatedMs(), 2000.0 * 15.0, 0.1));
}

static void testInputIsolation() {
    WebJspiInputIsolator iso;

    // 1. Non-input events (SDL_WINDOWEVENT etc.) ALWAYS pass during suspension.
    assert(iso.filterEvent(EK::NonInput, 0, false));
    assert(iso.filterEvent(EK::NonInput, 0, true));

    // 2. Stale tap during JSPI suspension (A1/A2/A3): both down and up dropped.
    assert(!iso.filterEvent(EK::FingerDown, 0, true));
    assert(!iso.filterEvent(EK::FingerMotion, 0, true));
    assert(!iso.filterEvent(EK::FingerUp, 0, true));
    assert(!iso.consumeCancelledFingerUp(0));

    // 3. Stale tap straddling resume (down during stall, up after resume):
    //    orphan motion and up MUST be dropped so no phantom click fires.
    assert(!iso.filterEvent(EK::FingerDown, 0, true));
    assert(!iso.filterEvent(EK::FingerMotion, 0, false));
    assert(!iso.filterEvent(EK::FingerUp, 0, false));
    // Subsequent legitimate tap after resume works normally.
    assert(iso.filterEvent(EK::FingerDown, 0, false));
    assert(iso.filterEvent(EK::FingerMotion, 0, false));
    assert(iso.filterEvent(EK::FingerUp, 0, false));
    assert(!iso.consumeCancelledFingerUp(0));

    // 4. Pre-stall held finger released DURING stall, followed by reused
    //    fingerId=0 stale tap during stall, followed by legitimate post-stall tap.
    assert(iso.filterEvent(EK::FingerDown, 0, false)); // pressed before stall
    assert(iso.filterEvent(EK::FingerUp, 0, true));    // release allowed to clear touch
    assert(!iso.filterEvent(EK::FingerDown, 0, true)); // reused id=0 stale tap dropped
    assert(!iso.filterEvent(EK::FingerUp, 0, true));   // its release also dropped
    // FIFO cancel marker fires once for the pre-stall release, not the post-stall tap.
    assert(iso.consumeCancelledFingerUp(0));
    assert(!iso.consumeCancelledFingerUp(0));
    assert(iso.filterEvent(EK::FingerDown, 0, false));
    assert(iso.filterEvent(EK::FingerUp, 0, false));

    // 5. Mouse: stale click dropped; pre-stall held button release allowed WITH
    //    FIFO cancel marker (so button clears without firing phantom post-stall
    //    onClick); straddling stale click UP dropped; wheel/motion dropped while suspended.
    assert(!iso.filterEvent(EK::MouseMotion, 0, true));
    assert(!iso.filterEvent(EK::MouseWheel, 0, true));
    assert(!iso.filterEvent(EK::TextInput, 0, true));
    assert(!iso.filterEvent(EK::MouseDown, 1, true));
    assert(!iso.filterEvent(EK::MouseUp, 1, true));
    assert(!iso.consumeCancelledMouseUp(1));
    assert(iso.filterEvent(EK::MouseDown, 1, false));  // pressed before stall
    assert(iso.filterEvent(EK::MouseUp, 1, true));     // release allowed (no stuck drag)
    assert(!iso.filterEvent(EK::MouseDown, 1, true));  // second click during stall dropped
    assert(!iso.filterEvent(EK::MouseUp, 1, false));   // straddling UP dropped
    assert(iso.filterEvent(EK::MouseDown, 1, false));  // legitimate post-stall click
    assert(iso.filterEvent(EK::MouseUp, 1, false));
    // FIFO cancel marker fires once for the pre-stall release, not the post-stall click.
    assert(iso.consumeCancelledMouseUp(1));
    assert(!iso.consumeCancelledMouseUp(1));

    // 5b. Multi-finger (2 fingers) pressed before stall and released during stall.
    assert(iso.filterEvent(EK::FingerDown, 0, false));
    assert(iso.filterEvent(EK::FingerDown, 1, false));
    assert(iso.filterEvent(EK::FingerUp, 0, true));
    assert(iso.filterEvent(EK::FingerUp, 1, true));
    assert(iso.consumeCancelledFingerUp(0));
    assert(iso.consumeCancelledFingerUp(1));
    assert(!iso.consumeCancelledFingerUp(0));
    assert(!iso.consumeCancelledFingerUp(1));

    // 6. Keyboard: pre-stall held key suppresses repeats during stall, allows
    //    release during stall (no stuck key), and drops newly pressed keys.
    assert(iso.filterEvent(EK::KeyDown, 13, false));   // Enter pressed before stall
    assert(!iso.filterEvent(EK::KeyDown, 13, true));   // key repeat during stall dropped
    assert(!iso.filterEvent(EK::KeyDown, 32, true));   // new Space during stall dropped
    assert(!iso.filterEvent(EK::KeyUp, 32, true));     // Space up during stall dropped
    assert(iso.filterEvent(EK::KeyUp, 13, true));      // pre-stall Enter release allowed
    assert(!iso.filterEvent(EK::KeyDown, 13, true));   // new Enter during stall dropped
    assert(!iso.filterEvent(EK::KeyUp, 13, false));    // straddling Enter up dropped
    assert(iso.filterEvent(EK::KeyDown, 13, false));   // normal post-stall press works
    assert(iso.filterEvent(EK::KeyUp, 13, false));
}

int main() {
    testClockCompensation();
    testClockMultithreadMonotonicity();
    testInputIsolation();
    std::cout << "WebJspiGuard unit tests passed\n";
    return 0;
}
"""
    with tempfile.TemporaryDirectory(prefix="krkr2-web-jspi-guard-") as tmpdir:
        tmp = Path(tmpdir)
        src = tmp / "driver.cpp"
        exe = tmp / "jspi-guard-test"
        src.write_text(driver, encoding="utf-8")
        subprocess.run([
            os.environ.get("CXX", "c++"),
            "-std=c++17",
            "-O2",
            "-pthread",
            "-Wall",
            "-Wextra",
            "-Werror",
            "-I", str(ROOT / "cpp/core/environ/web"),
            str(src),
            "-o", str(exe),
        ], check=True)
        subprocess.run([str(exe)], check=True)


def main() -> int:
    check_source_wiring()
    run_cpp_unit_tests()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
