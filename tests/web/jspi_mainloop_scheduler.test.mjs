import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import vm from "node:vm";
import {fileURLToPath} from "node:url";

const testDir = path.dirname(fileURLToPath(import.meta.url));
const libraryPath = path.resolve(
    testDir, "../../platforms/web/jspi_jsc_mainloop_fix.js");
const source = fs.readFileSync(libraryPath, "utf8");

let library;
let tickImplementation;
let scheduledFrames = 0;
let handledError = null;
const mainLoop = {
  func: null,
  scheduler: null,
  pause() {
    this.scheduler = null;
  },
};
let bookmarkCancels = 0;
const module = {
  _krkr2_host_cancel_bookmark_load() { ++bookmarkCancels; },
};

const context = vm.createContext({
  addToLibrary(value) {
    library = value;
  },
  MainLoop: mainLoop,
  Module: module,
  setMainLoop(iterFunc) {
    mainLoop.func = iterFunc;
    mainLoop.scheduler = () => {
      ++scheduledFrames;
    };
    // Match Emscripten: setMainLoop schedules the first RAF immediately.
    mainLoop.scheduler();
  },
  handleException(error) {
    handledError = error;
  },
  wasmTable: {
    get() {
      return () => {};
    },
  },
  krkr2JspiContext: {
    promising() {
      return (...args) => tickImplementation(...args);
    },
  },
  URLSearchParams,
  performance: {now: () => 0},
  location: {search: "?fps=60"},
  requestAnimationFrame() {},
  Promise,
  Map,
  Number,
  Object,
  document: {},
});

vm.runInContext(source, context, {filename: libraryPath});
assert.ok(library, "Emscripten user library was not registered");

let resolveFirst;
tickImplementation = () => new Promise((resolve) => {
  resolveFirst = resolve;
});
library.emscripten_set_main_loop_arg(1, 0, 0, false);

assert.equal(scheduledFrames, 1, "setMainLoop must schedule the first RAF");
const firstTick = mainLoop.func();
assert.ok(firstTick instanceof Promise);
mainLoop.scheduler();
mainLoop.scheduler();
assert.equal(
    scheduledFrames, 1,
    "a pending JSPI tick must not schedule overlapping RAF callbacks");

resolveFirst();
await firstTick;
await Promise.resolve();
assert.equal(
    scheduledFrames, 2,
    "the next RAF must be scheduled after the original tick resolves");

let replacementSchedules = 0;
mainLoop.scheduler = () => {
  ++replacementSchedules;
};

let resolveSecond;
tickImplementation = () => new Promise((resolve) => {
  resolveSecond = resolve;
});
context.__tvpRafT = 17;
const secondTick = mainLoop.func();
mainLoop.scheduler();
assert.equal(
    replacementSchedules, 0,
    "a timing-mode scheduler replacement must remain behind the Promise gate");

resolveSecond();
await secondTick;
await Promise.resolve();
assert.equal(
    replacementSchedules, 1,
    "the latest timing-mode scheduler must run after tick completion");

let rejectThird;
tickImplementation = () => new Promise((_resolve, reject) => {
  rejectThird = reject;
});
context.__tvpRafT = 34;
const thirdTick = mainLoop.func();
mainLoop.scheduler();
const expectedError = new Error("tick failed");
rejectThird(expectedError);
await assert.rejects(thirdTick, /tick failed/);
await Promise.resolve();
assert.equal(handledError, expectedError);
assert.equal(
    replacementSchedules, 1,
    "a rejected tick must not schedule another frame");

console.log("JSPI main-loop Promise scheduler tests passed");

// The host must be able to stop scheduling synchronously, then cancel content
// reads while awaiting the suspended tick before removing Module/VLFS.
for (const rejectTick of [false, true]) {
  let settleTick;
  tickImplementation = () => new Promise((resolve, reject) => {
    settleTick = () => rejectTick ? reject(new Error("content aborted")) : resolve();
  });
  context.__tvpRafT += 17;
  const pendingTick = mainLoop.func();
  mainLoop.scheduler = () => { ++scheduledFrames; };
  mainLoop.scheduler();
  const framesAtStop = scheduledFrames;
  let stopped = false;
  const cancelsAtStop = bookmarkCancels;
  const stopping = module.krkr2StopMainLoop().then(() => { stopped = true; });
  assert.equal(mainLoop.scheduler, null, "stop must pause before returning");
  await Promise.resolve();
  assert.equal(stopped, false, "stop must retain a suspended JSPI tick");
  assert.equal(bookmarkCancels, cancelsAtStop,
      "observer cancellation must not reenter the suspended TJS stack");
  settleTick();
  await pendingTick.catch(() => {});
  await stopping;
  assert.equal(stopped, true, "both successful and rejected reads must drain");
  assert.equal(bookmarkCancels, cancelsAtStop + 1,
      "observer cancellation must run after either drain outcome");
  assert.equal(scheduledFrames, framesAtStop, "stop must not schedule another frame");
}
await module.krkr2StopMainLoop();
console.log("JSPI host stop/drain tests passed");

// Content and dialog cancellation are expected only after this host began stopping.
// Ordinary failures and cancellations already delivered while running remain
// failures, including when exit follows immediately afterward.
for (const code of ["CONTENT_IO_ABORTED", "KIRIKIRI_DIALOG_ABORTED"])
for (const order of ["running", "stop-before-abort", "abort-before-stop", "stop-before-error"]) {
  let rejectTick;
  const tick = new Promise((_resolve, reject) => { rejectTick = reject; });
  const errors = [];
  const loop = {func: null, scheduler: null, pause() { this.scheduler = null; }};
  const instance = {_krkr2_host_cancel_bookmark_load() {}};
  let api;
  const sandbox = vm.createContext({
    addToLibrary(value) { api = value; },
    MainLoop: loop, Module: instance,
    setMainLoop(fn) { loop.func = fn; loop.scheduler = () => {}; },
    handleException(error) { errors.push(error); },
    wasmTable: {get() { return () => {}; }},
    krkr2JspiContext: {promising() { return () => tick; }},
    URLSearchParams, performance: {now: () => 0}, location: {search: ""},
    requestAnimationFrame() {}, Promise, Map, Number, Object, document: {},
  });
  vm.runInContext(source, sandbox);
  api.emscripten_set_main_loop_arg(1, 0, 0, false);
  loop.func();
  loop.scheduler();
  const error = order === "stop-before-error" ? new Error("real read failure") :
      Object.assign(new Error(code), {code});
  let stopping;
  if (order.startsWith("stop-before")) stopping = instance.krkr2StopMainLoop();
  rejectTick(error);
  await tick.catch(() => {});
  await Promise.resolve();
  if (order === "abort-before-stop") stopping = instance.krkr2StopMainLoop();
  if (stopping) await stopping;
  assert.deepEqual(errors, order === "stop-before-abort" ? [] : [error], order);
}
console.log("JSPI cancellation ownership tests passed");

// Execute the actual EM_JS body used by the native bookmark boundary.
const bookmarkSource = fs.readFileSync(path.resolve(testDir,
    "../../cpp/core/environ/web/HostBookmarkBridge.cpp"), "utf8");
const idleBody = bookmarkSource.match(/EM_JS\(int, krkr2_host_main_loop_is_idle, \(\), \{([\s\S]*?)\n\}\);/);
assert.ok(idleBody, "native idle boundary must be present");
const idleQuery = "(function() {" + idleBody[1] + "})()";
for (const [name, state, expected] of [
  ["unregistered", undefined, 0],
  ["initializing", {pending: Promise.resolve(), stopping: false}, 0],
  ["idle", {pending: null, stopping: false}, 1],
  ["stopping", {pending: null, stopping: true}, 0],
]) {
  assert.equal(vm.runInNewContext(idleQuery,
      {__krkr2MainLoopPromiseState: state}), expected, name);
}
console.log("Native bookmark idle boundary tests passed");

// Emscripten exposes pauseMainLoop to the host. Pausing must prevent the next
// frame immediately, but its completion must retain a currently suspended tick
// without setting the terminal stopping flag used by bookmark readiness.
{
  let finishTick;
  const tick = new Promise(resolve => { finishTick = resolve; });
  const loop = {func: null, scheduler: null, pause() { this.scheduler = null; }};
  const instance = {
    pauseMainLoop() { loop.pause(); },
    _krkr2_host_cancel_bookmark_load() { assert.fail("ordinary pause cannot cancel the load observer"); },
  };
  let api;
  const sandbox = vm.createContext({
    addToLibrary(value) { api = value; }, MainLoop: loop, Module: instance,
    setMainLoop(fn) { loop.func = fn; loop.scheduler = () => {}; },
    handleException(error) { throw error; },
    wasmTable: {get() { return () => {}; }},
    krkr2JspiContext: {promising() { return () => tick; }},
    URLSearchParams, performance: {now: () => 0}, location: {search: ""},
    requestAnimationFrame() {}, Promise, Map, Number, Object, document: {},
  });
  vm.runInContext(source, sandbox);
  api.emscripten_set_main_loop_arg(1, 0, 0, false);
  loop.func();
  loop.scheduler();
  let paused = false;
  const pausing = Promise.resolve(instance.pauseMainLoop()).then(() => { paused = true; });
  assert.equal(loop.scheduler, null, "pause stops scheduling synchronously");
  await Promise.resolve();
  assert.equal(paused, false, "pause cannot finish while the tick still owns a Wasm stack");
  assert.equal(sandbox.__krkr2MainLoopPromiseState.stopping, false,
      "ordinary pause must leave bookmark capture and later resume available");
  finishTick();
  await pausing;
  assert.equal(sandbox.__krkr2MainLoopPromiseState.pending, null);
  assert.equal(paused, true);
}
console.log("JSPI nonterminal pause/drain tests passed");

// A checkpoint export can own a suspended Wasm stack while the frame loop is
// already paused. Termination must not reenter TJS to cancel its load observer
// until that host operation has returned, including after reader cancellation.
for (const rejectOperation of [false, true]) {
  let finishOperation;
  const operation = new Promise((resolve, reject) => {
    finishOperation = () => rejectOperation ? reject(new Error("read cancelled")) : resolve();
  });
  let cancelled = 0;
  let api;
  const loop = {func: null, scheduler: null, pause() { this.scheduler = null; }};
  const instance = {_krkr2_host_cancel_bookmark_load() { ++cancelled; }};
  const sandbox = vm.createContext({
    addToLibrary(value) { api = value; }, MainLoop: loop, Module: instance,
    setMainLoop(fn) { loop.func = fn; loop.scheduler = () => {}; },
    handleException(error) { throw error; },
    wasmTable: {get() { return () => {}; }},
    krkr2JspiContext: {promising() { return () => Promise.resolve(); }},
    URLSearchParams, performance: {now: () => 0}, location: {search: ""},
    requestAnimationFrame() {}, Promise, Map, Number, Object, document: {},
  });
  vm.runInContext(source, sandbox);
  api.emscripten_set_main_loop_arg(1, 0, 0, false);
  let stopped = false;
  const stopping = instance.krkr2StopMainLoop(operation).then(() => { stopped = true; });
  assert.equal(loop.scheduler, null);
  assert.equal(sandbox.__krkr2MainLoopPromiseState.stopping, true);
  await Promise.resolve();
  await Promise.resolve();
  assert.equal(cancelled, 0, "stop must not reenter TJS during an active checkpoint export");
  assert.equal(stopped, false, "stop must retain the host operation's Wasm stack");
  finishOperation();
  await stopping;
  assert.equal(cancelled, 1, "cancel observer only after the host operation returns");
}
console.log("JSPI host checkpoint drain tests passed");

// A Wasm trap can leave native allocator locks held. Drain the original stack
// but never enter TJS or free native observers after that fatal boundary.
// Cover both a trap already reported to the host and one arriving during stop.
for (const mode of ["reported", "draining", "settled"]) {
  let finishTick;
  let finishOperation;
  const failure = new WebAssembly.RuntimeError("memory access out of bounds");
  const tick = new Promise((resolve, reject) => {
    finishTick = () => mode === "reported" ? resolve() : reject(failure);
  });
  const operation = new Promise(resolve => { finishOperation = resolve; });
  const errors = [];
  let cancelled = 0;
  let api;
  const loop = {func: null, scheduler: null, pause() { this.scheduler = null; }};
  const instance = {_krkr2_host_cancel_bookmark_load() { ++cancelled; }};
  const sandbox = vm.createContext({
    addToLibrary(value) { api = value; }, MainLoop: loop, Module: instance,
    setMainLoop(fn) { loop.func = fn; loop.scheduler = () => {}; },
    handleException(error) { errors.push(error); },
    wasmTable: {get() { return () => {}; }},
    krkr2JspiContext: {promising() { return () => tick; }},
    URLSearchParams, performance: {now: () => 0}, location: {search: ""},
    requestAnimationFrame() {}, Promise, Map, Number, Object, document: {}, WebAssembly,
  });
  vm.runInContext(source, sandbox);
  api.emscripten_set_main_loop_arg(1, 0, 0, false);
  loop.func(); loop.scheduler();
  if (mode === "settled") {
    finishTick(); await tick.catch(() => {}); await Promise.resolve();
    assert.equal(sandbox.__krkr2MainLoopPromiseState.pending, null);
  }
  let stopped = false;
  const stopping = instance.krkr2StopMainLoop(operation, mode === "reported")
      .then(() => { stopped = true; });
  assert.equal(loop.scheduler, null);
  if (mode !== "settled") finishTick();
  await tick.catch(() => {});
  await Promise.resolve();
  assert.equal(stopped, false, "retain a separate checkpoint's suspended stack");
  assert.equal(cancelled, 0, "fatal stop cannot release native objects");
  finishOperation(); await stopping;
  assert.equal(cancelled, 0, "a failed heap must be discarded with its worker context");
  assert.deepEqual(errors, mode === "reported" ? [] : [failure],
      "an unreported trap remains a scheduler failure");
}
console.log("JSPI fatal stop/drain tests passed");

// Frame-pacer tests: default 60 FPS, 60 Hz jitter passthrough (no drops),
// high-refresh rate limiting (120/144 Hz -> 60 FPS), explicit `?fps=` and
// `Module.targetFps` overrides, and display-rate transitions.
function runPacerSimulation({search = "", moduleTargetFps, intervals}) {
  let ticks = 0;
  let api;
  const loop = {func: null, scheduler: null, pause() { this.scheduler = null; }};
  const instance = {_krkr2_host_cancel_bookmark_load() {}};
  if (moduleTargetFps !== undefined) instance.targetFps = moduleTargetFps;
  const sandbox = vm.createContext({
    addToLibrary(value) { api = value; }, MainLoop: loop, Module: instance,
    setMainLoop(fn) { loop.func = fn; loop.scheduler = () => {}; },
    handleException(error) { throw error; },
    wasmTable: {get() { return () => {}; }},
    krkr2JspiContext: {promising() { return () => { ++ticks; }; }},
    URLSearchParams, performance: {now: () => 0}, location: {search},
    requestAnimationFrame() {}, Promise, Map, Number, Object, Math, document: {},
  });
  vm.runInContext(source, sandbox);
  api.emscripten_set_main_loop_arg(1, 0, 0, false);
  let t = 0;
  sandbox.__tvpRafT = t;
  loop.func(); // initial frame at t=0
  for (const dt of intervals) {
    t += dt;
    sandbox.__tvpRafT = t;
    loop.func();
  }
  return ticks;
}

{
  // Default targetFps is 60, and 60 Hz with deterministic ±1.2 ms jitter
  // must pass through 1:1 without dropping a single frame.
  const jitter = [-1.2, 1.1, -0.7, 0.9, -0.4, 0.3, -1.0, 1.0];
  const intervals60 = Array.from({length: 600}, (_, i) => (1000 / 60) + jitter[i % jitter.length]);
  const ticks60 = runPacerSimulation({intervals: intervals60});
  assert.equal(ticks60, 601, "60 Hz with ±1.2 ms jitter must pass through 1:1 at 60 FPS");

  // 59.94 Hz and 60.03 Hz displays must pass through 1:1 without beat skips.
  const ticks5994 = runPacerSimulation({intervals: Array(600).fill(1000 / 59.94)});
  assert.equal(ticks5994, 601, "59.94 Hz must pass through 1:1");
  const ticks6003 = runPacerSimulation({intervals: Array(600).fill(1000 / 60.03)});
  assert.equal(ticks6003, 601, "60.03 Hz must pass through 1:1");

  // 120 Hz display targeting default 60 FPS must run every second vsync.
  const intervals120 = Array.from({length: 600}, (_, i) => (1000 / 120) + (i % 2 === 0 ? -0.4 : 0.4));
  const ticks120 = runPacerSimulation({intervals: intervals120});
  assert.ok(ticks120 >= 299 && ticks120 <= 302,
      `120 Hz -> 60 FPS expected ~301 ticks, got ${ticks120}`);

  // 144 Hz display targeting default 60 FPS over 720 vsyncs (5 s) -> ~300 ticks.
  const intervals144 = Array.from({length: 720}, (_, i) => (1000 / 144) + (i % 2 === 0 ? -0.3 : 0.3));
  const ticks144 = runPacerSimulation({intervals: intervals144});
  assert.ok(ticks144 >= 299 && ticks144 <= 302,
      `144 Hz -> 60 FPS expected ~301 ticks, got ${ticks144}`);

  // Explicit `?fps=30` on 60 Hz must limit to ~30 FPS, overriding Module.targetFps.
  const ticks30 = runPacerSimulation({
    search: "?fps=30",
    moduleTargetFps: 45,
    intervals: intervals60,
  });
  assert.ok(ticks30 >= 299 && ticks30 <= 302,
      `?fps=30 on 60 Hz expected ~301 ticks, got ${ticks30}`);

  // Module.targetFps applies when `?fps=` is absent or invalid.
  const ticksMod30 = runPacerSimulation({
    search: "?fps=invalid",
    moduleTargetFps: 30,
    intervals: intervals60,
  });
  assert.ok(ticksMod30 >= 299 && ticksMod30 <= 302,
      `Module.targetFps=30 expected ~301 ticks, got ${ticksMod30}`);

  // Switching from 120 Hz to 60 Hz display adapts back to 1:1 passthrough.
  const switched = [
    ...Array(60).fill(1000 / 120),
    ...Array(120).fill(1000 / 60),
  ];
  const ticksSwitched = runPacerSimulation({intervals: switched});
  assert.ok(ticksSwitched >= 145 && ticksSwitched <= 155,
      `120 Hz -> 60 Hz switch expected ~151 ticks, got ${ticksSwitched}`);

  // Deterministic pseudo-Gaussian browser vsync-grid noise (sigma = 1.5 ms on 60 Hz
  // and 0.6 ms on 144 Hz) must NOT drop frames on 60 Hz or lose phase on 144 Hz.
  let seed = 42;
  const randn = () => {
    let u = 0;
    for (let i = 0; i < 6; ++i) {
      seed = (seed * 1664525 + 1013904223) >>> 0;
      u += seed / 4294967296;
    }
    return (u - 3) * 1.414;
  };
  const gridIntervals = (hz, count, sigma) => {
    const out = [];
    let prev = 0;
    for (let i = 1; i <= count; ++i) {
      const cur = i * (1000 / hz) + randn() * sigma;
      out.push(Math.max(1, cur - prev));
      prev = cur;
    }
    return out;
  };
  const ticks60Grid = runPacerSimulation({intervals: gridIntervals(60, 3600, 1.5)});
  assert.equal(ticks60Grid, 3601,
      `60 Hz grid with sigma=1.5ms must pass through 1:1 without skips, got ${ticks60Grid}`);

  const ticks144Grid = runPacerSimulation({intervals: gridIntervals(144, 1440, 0.6)});
  assert.ok(ticks144Grid >= 597 && ticks144Grid <= 604,
      `144 Hz grid with sigma=0.6ms -> 60 FPS expected ~601 ticks, got ${ticks144Grid}`);

  // Switching from 60 Hz to 120 Hz adapts to 60 FPS pacing within a few frames.
  const switchedUp = [
    ...Array(60).fill(1000 / 60),
    ...Array(240).fill(1000 / 120),
  ];
  const ticksSwitchedUp = runPacerSimulation({intervals: switchedUp});
  assert.ok(ticksSwitchedUp >= 176 && ticksSwitchedUp <= 186,
      `60 Hz -> 120 Hz switch expected ~181 ticks, got ${ticksSwitchedUp}`);
}
console.log("JSPI frame-pacer tests passed");
