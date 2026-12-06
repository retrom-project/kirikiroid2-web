// WebKit/JSC JSPI 兼容补丁：覆盖 emscripten 内置 emscripten_set_main_loop_arg。
//
// 背景：glue 的 getWasmTableEntry 依赖「wasmTable.get(ptr) === instance.exports.f」
// 的函数对象身份比较（Asyncify.isAsyncExport）识别 JSPI_EXPORTS 导出，命中才包
// WebAssembly.promising。V8 满足该身份等价（Wasm JS-API 规范要求同一 wasm 函数
// 对应同一 JS 对象），但 JSC（实测 WebKit 26.4 / Safari 27 beta，2026-06）的
// table.get 返回与 export 不同一的函数对象，识别落空 → krkr2_main_loop_tick
// 未包 promising → 主循环 tick 内首次 JSPI 挂起读抛
// "SuspendError: Suspending() wrapper called outside of a promising() context"。
//
// 本项目 emscripten_set_main_loop_arg 的唯一注册者是 krkr2_main_loop_tick
//（JSPI_EXPORTS 中的主循环入口；元数据刷新直接通过导出调用，SDK 另行包装 main 与 pthread 入口，
// 见 CMakeLists.txt 与 vcpkg cocos2dx patch
// CCApplication-emscripten.cpp），故此处仍显式包 promising。与 SDK 的异步
// 导出一样登记入口，以便 Web futex 仅在合法挂起的调用链中让出事件循环。
addToLibrary({
  emscripten_set_main_loop_arg__deps: [
    '$setMainLoop', '$MainLoop', '$handleException', '$krkr2JspiContext'
  ],
  emscripten_set_main_loop_arg: (func, arg, fps, simulateInfiniteLoop) => {
    var wrappedTick = krkr2JspiContext.promising(wasmTable.get(func));
    // Emscripten's stock MainLoop.runIter intentionally discards the callback
    // return value and schedules the next RAF immediately. A JSPI export,
    // however, returns a Promise whenever its Wasm stack can suspend. Keep the
    // Promise beside the scheduler so the next frame is requested only after
    // the original tick has resumed and fully returned.
    var promiseState = MainLoop.__krkr2PromiseAwareSchedulerState;
    if (!promiseState) {
      promiseState = {
        pending: null,
        stopping: false,
        nativeFailed: false,
        waiting: null,
        target: null,
        wrapper: null,
      };
      MainLoop.__krkr2PromiseAwareSchedulerState = promiseState;
      globalThis.__krkr2MainLoopPromiseState = promiseState;
    }
    Module['pauseMainLoop'] = () => {
      MainLoop.pause();
      var pending = promiseState.pending;
      var drained = () => {
        if (promiseState.pending === pending) promiseState.pending = null;
      };
      return Promise.resolve(pending).then(drained, (error) => {
        drained();
        throw error;
      });
    };
    // Web host lifetime boundary: pause prevents another frame, but a tick
    // suspended in a content read still owns the Wasm stack and VLFS globals.
    // The host cancels its readers after this synchronous pause, then awaits
    // this drain before releasing those globals. Only the resulting content
    // or dialog cancellation is expected; unrelated failures remain scheduler errors.
    Module['krkr2StopMainLoop'] = (hostOperation, discardNativeState) => {
      promiseState.stopping = true;
      MainLoop.pause();
      var cancelBookmark = () => Module['_krkr2_host_cancel_bookmark_load']();
      // A host checkpoint export may suspend independently of the paused frame
      // loop. Neither observer detachment nor Module/VLFS disposal may reenter
      // that Wasm stack before the reader cancellation has unwound it.
      return Promise.allSettled([promiseState.pending, hostOperation]).then((results) => {
        // A trap unwinds Wasm without C++ destructors and can strand allocator
        // locks. Keep draining outstanding stacks, but discard this failed
        // instance with its workers instead of reentering its native heap.
        if (discardNativeState || promiseState.nativeFailed || results.some(
            (result) => result.status === 'rejected' &&
                result.reason instanceof WebAssembly.RuntimeError)) return;
        return cancelBookmark();
      });
    };
    // Browser-only frame-pump policy. Keep RAF as the sole scheduler, but use
    // its display-synchronised timestamp to limit how often the WASM main loop
    // runs. The target defaults to 60 FPS and can be overridden with
    // `Module.targetFps` or `?fps=<positive number>`; invalid values fall back
    // to 60. When the display refresh rate is already at or below the target
    // (e.g. 60 Hz display targeting 60 FPS), pass RAF callbacks through 1:1 to
    // avoid frame-skip beats from sub-millisecond RAF timestamp jitter.
    var targetFps = 60;
    var moduleFps = Number(Module['targetFps']);
    if (Number.isFinite(moduleFps) && moduleFps > 0) {
      targetFps = moduleFps;
    }
    try {
      var requestedFps = Number(
          new URLSearchParams(globalThis.location?.search || '').get('fps'));
      if (Number.isFinite(requestedFps) && requestedFps > 0) {
        targetFps = requestedFps;
      }
    } catch (e) {}
    var frameInterval = 1000 / targetFps;
    var lastRafTimestamp = -1;
    var accumulatedTime = 0;
    var smoothedRafInterval = -1;
    var fastRafStreak = 0;
    var slowRafStreak = 0;

    // TVPWebFrameTickUpdate consumes the same timestamp for its main-thread
    // clock phase lock. Install the wrapper before setMainLoop schedules its
    // first RAF so both the limiter and the engine observe the actual RAF
    // timestamp starting with the first callback.
    if (!globalThis.__tvpRafWrapped) {
      globalThis.__tvpRafWrapped = 1;
      globalThis.__tvpRafT = -1;
      var requestRaf = globalThis.requestAnimationFrame.bind(globalThis);
      globalThis.requestAnimationFrame = (callback) => requestRaf((timestamp) => {
        globalThis.__tvpRafT = timestamp;
        callback(timestamp);
      });
    }

    var runTick = () => {
      var promise = wrappedTick(arg);
      if (promise && typeof promise.then === 'function') {
        promiseState.pending = promise;
      }
      return promise;
    };

    var iterFunc = () => {
      var timestamp = globalThis.__tvpRafT;
      if (!(timestamp >= 0)) timestamp = performance.now();

      if (lastRafTimestamp < 0) {
        lastRafTimestamp = timestamp;
        return runTick();
      }

      var elapsed = timestamp - lastRafTimestamp;
      lastRafTimestamp = timestamp;
      if (!(elapsed >= 0) || elapsed > 1000) {
        // Do not replay frames accumulated while the tab was suspended.
        accumulatedTime = 0;
        return runTick();
      }

      if (elapsed >= 1 && elapsed <= 250) {
        if (smoothedRafInterval < 0) {
          smoothedRafInterval = elapsed;
          fastRafStreak = 0;
          slowRafStreak = 0;
        } else if (elapsed < smoothedRafInterval * 0.65) {
          // Sustained faster cadence (e.g. moved from 60 Hz to 120 Hz display,
          // or recovering after an initial slow startup frame).
          slowRafStreak = 0;
          if (++fastRafStreak >= 4) {
            smoothedRafInterval = elapsed;
            fastRafStreak = 0;
          }
        } else if (elapsed > smoothedRafInterval * 1.4) {
          // Sustained slower cadence (e.g. moved from 120 Hz to 60 Hz display).
          fastRafStreak = 0;
          if (++slowRafStreak >= 8) {
            smoothedRafInterval = elapsed;
            slowRafStreak = 0;
          }
        } else {
          // Symmetric EMA within normal jitter range avoids downward bias from
          // sub-frame RAF timestamp jitter on 60 Hz panels.
          smoothedRafInterval = smoothedRafInterval * 0.85 + elapsed * 0.15;
          fastRafStreak = 0;
          slowRafStreak = 0;
        }
      }

      // Pass through 1:1 when the display cadence is already at or slower than
      // targetFps (within 10% tolerance for 59.94/60.03 Hz panels and jitter).
      if (smoothedRafInterval >= frameInterval * 0.9) {
        accumulatedTime = 0;
        return runTick();
      }

      var step = smoothedRafInterval > 0 ? smoothedRafInterval : elapsed;
      var tolerance = Math.min(step * 0.5, frameInterval * 0.45);
      accumulatedTime += elapsed;
      if (accumulatedTime + tolerance < frameInterval) return;

      // Consume one due frame while preserving signed sub-frame phase error
      // (for non-divisor ratios such as 60 FPS on 144 Hz), but discard excess
      // whole-frame time accumulated during a stall so we never burst frames.
      accumulatedTime -= frameInterval;
      if (accumulatedTime > frameInterval) accumulatedTime = 0;
      return runTick();
    };
    setMainLoop(iterFunc, fps, simulateInfiniteLoop, arg);

    if (!promiseState.wrapper) {
      promiseState.target = MainLoop.scheduler;
      promiseState.wrapper = () => {
        var pending = promiseState.pending;
        if (!pending) {
          var target = promiseState.target;
          if (target) target();
          return;
        }
        if (promiseState.waiting === pending) return;

        promiseState.waiting = pending;
        Promise.resolve(pending).then(() => {
          if (promiseState.pending === pending) promiseState.pending = null;
          if (promiseState.waiting === pending) promiseState.waiting = null;
          // Use the current scheduler target: set_main_loop_timing, pause and
          // resume are allowed to replace it while the tick is suspended.
          if (MainLoop.func && MainLoop.scheduler) MainLoop.scheduler();
        }, (error) => {
          if (error instanceof WebAssembly.RuntimeError) promiseState.nativeFailed = true;
          if (promiseState.pending === pending) promiseState.pending = null;
          if (promiseState.waiting === pending) promiseState.waiting = null;
          if (!promiseState.stopping ||
              (error?.code !== 'CONTENT_IO_ABORTED' && error?.code !== 'KIRIKIRI_DIALOG_ABORTED')) {
            handleException(error);
          }
        });
      };

      // Preserve Emscripten's public scheduler slot while interposing on all
      // future assignments. In particular, emscripten_set_main_loop_timing()
      // can switch the underlying RAF/timeout function without bypassing the
      // Promise-aware gate.
      Object.defineProperty(MainLoop, 'scheduler', {
        configurable: true,
        enumerable: true,
        get: () => promiseState.target ? promiseState.wrapper : null,
        set: (scheduler) => {
          promiseState.target = scheduler;
        },
      });
    }
  },

  // Browser-only policy boundary.  Android's OpenAL/Oboe device starts
  // synchronously, while a browser is allowed to create its AudioContext only
  // in the suspended state. Emscripten's autoResumeAudioContext uses one-shot
  // listeners tied to the context that existed when it was called. Keep the
  // Android sound object/data flow unchanged, but retain a capture listener so
  // later contexts and a rejected first attempt can use the next real gesture.
  krkr2_install_web_audio_resume__deps: ['$AL'],
  krkr2_install_web_audio_resume: () => {
    if (globalThis.__krkr2WebAudioResumeInstalled) return;
    globalThis.__krkr2WebAudioResumeInstalled = true;

    var resumeCurrentOpenALContext = (event) => {
      if (!event.isTrusted) return;
      // A host pause suspends the device on purpose (alcDevicePauseSOFT);
      // only alcDeviceResumeSOFT may resume it.
      if (AL.paused) return;
      var audioContext = AL.currentCtx?.audioCtx;
      if (!audioContext || audioContext.state !== 'suspended') return;
      var promise = audioContext.resume();
      if (promise) promise.catch(() => {});
    };

    for (var event of
         ['pointerdown', 'mousedown', 'touchstart', 'keydown', 'click']) {
      document.addEventListener(event, resumeCurrentOpenALContext, {
        capture: true,
        passive: true,
      });
    }
  },
});
