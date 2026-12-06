import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import vm from "node:vm";

const repoRoot = path.resolve(import.meta.dirname, "../..");
const sourcePath = path.join(repoRoot, "platforms/web/webgl_state_cache.js");
const rawSource = fs.readFileSync(sourcePath, "utf8");

function instantiateLibrary() {
  const heap8 = new Int8Array(64);
  const fallbackCalls = [];
  let libraryObj = null;

  // Replace Emscripten JS-library preprocess macros with runnable JS equivalents.
  const runnable = rawSource
    .replace(
      /\{\{\{\s*makeSetValue\('p',\s*'0',\s*'val \? 1 : 0',\s*'i8'\)\s*\}\}\}/g,
      "HEAP8[p] = val ? 1 : 0"
    )
    .replace(/\{\{\{\s*cDefs\.EM_FUNC_SIG_PARAM_B\s*\}\}\}/g, "2");

  const sandbox = {
    HEAP8: heap8,
    GLctx: null,
    emscriptenWebGLGet(name, p, type) {
      fallbackCalls.push({ name, p, type });
    },
    addToLibrary(obj) {
      libraryObj = obj;
    },
  };
  vm.runInNewContext(runnable, sandbox, { filename: sourcePath });
  assert.ok(libraryObj, "addToLibrary must register hooks");
  assert.equal(libraryObj.glDepthMask, "emscripten_glDepthMask");
  assert.equal(libraryObj.glGetBooleanv, "emscripten_glGetBooleanv");
  assert.deepEqual(Array.from(libraryObj.emscripten_glGetBooleanv__deps), [
    "$emscriptenWebGLGet",
    "$krkr2TrackDepthMaskContext",
  ]);
  // Expose the $ helper inside the sandbox just as Emscripten's library linker does.
  sandbox.krkr2TrackDepthMaskContext = libraryObj.$krkr2TrackDepthMaskContext;
  const resolved = {
    glDepthMask: libraryObj.emscripten_glDepthMask,
    glGetBooleanv: libraryObj.emscripten_glGetBooleanv,
    emscripten_glDepthMask: libraryObj.emscripten_glDepthMask,
    emscripten_glGetBooleanv: libraryObj.emscripten_glGetBooleanv,
  };
  return { sandbox, lib: resolved, heap8, fallbackCalls };
}

function createFakeCtx(initialDepthMask = true) {
  let depthMaskVal = initialDepthMask;
  const calls = { depthMask: [], getParameter: [] };
  const listeners = new Map();
  const canvas = {
    addEventListener(type, fn) {
      const list = listeners.get(type) ?? [];
      list.push(fn);
      listeners.set(type, list);
    },
    dispatchEvent(type) {
      for (const fn of listeners.get(type) ?? []) fn();
    },
  };
  const ctx = {
    canvas,
    depthMask(v) {
      calls.depthMask.push(v);
      depthMaskVal = Boolean(v);
    },
    getParameter(pname) {
      calls.getParameter.push(pname);
      if (pname === 0x0b72) return depthMaskVal;
      return null;
    },
  };
  return {
    ctx,
    calls,
    simulateContextRestore() {
      // WebGL restores GL_DEPTH_WRITEMASK to default true on context restore.
      depthMaskVal = true;
      canvas.dispatchEvent("webglcontextrestored");
    },
  };
}

// Test 1: First glGetBooleanv(0x0B72) populates cache once, subsequent reads avoid IPC.
{
  const { sandbox, lib, heap8, fallbackCalls } = instantiateLibrary();
  const { ctx, calls } = createFakeCtx(true);
  sandbox.GLctx = ctx;

  lib.glGetBooleanv(0x0b72, 4);
  assert.equal(heap8[4], 1);
  assert.deepEqual(calls.getParameter, [0x0b72]);

  lib.glGetBooleanv(0x0b72, 5);
  lib.emscripten_glGetBooleanv(0x0b72, 6);
  assert.equal(heap8[5], 1);
  assert.equal(heap8[6], 1);
  assert.equal(calls.getParameter.length, 1, "subsequent reads must hit shadow cache");
  assert.equal(fallbackCalls.length, 0);
}

// Test 2: glDepthMask / emscripten_glDepthMask update shared cache and deduplicate redundant calls.
{
  const { sandbox, lib, heap8 } = instantiateLibrary();
  const { ctx, calls } = createFakeCtx(true);
  sandbox.GLctx = ctx;

  lib.glDepthMask(0);
  lib.emscripten_glDepthMask(0);
  lib.glDepthMask(false);
  assert.deepEqual(calls.depthMask, [false], "redundant false depthMask must be skipped");

  lib.glGetBooleanv(0x0b72, 8);
  assert.equal(heap8[8], 0);
  assert.equal(calls.getParameter.length, 0, "glDepthMask primes cache without getParameter");

  lib.emscripten_glDepthMask(1);
  lib.glDepthMask(2);
  assert.deepEqual(calls.depthMask, [false, true], "truthy values normalize to true and dedup");

  lib.glGetBooleanv(0x0b72, 9);
  assert.equal(heap8[9], 1);
}

// Test 3: Non-0x0B72 queries, null pointer, and missing GLctx fall back safely.
{
  const { sandbox, lib, fallbackCalls } = instantiateLibrary();
  const { ctx, calls } = createFakeCtx(true);
  sandbox.GLctx = ctx;

  lib.glGetBooleanv(0x0b71, 12); // GL_DEPTH_TEST
  lib.glGetBooleanv(0x0b72, 0);  // null out pointer
  assert.equal(calls.getParameter.length, 0);
  assert.deepEqual(fallbackCalls, [
    { name: 0x0b71, p: 12, type: 2 },
    { name: 0x0b72, p: 0, type: 2 },
  ]);

  sandbox.GLctx = null;
  lib.glDepthMask(1); // must not throw
  lib.glGetBooleanv(0x0b72, 16);
  assert.equal(fallbackCalls.length, 3);
  assert.deepEqual(fallbackCalls[2], { name: 0x0b72, p: 16, type: 2 });
}

// Test 4: Independent shadow state across context switches.
{
  const { sandbox, lib, heap8 } = instantiateLibrary();
  const a = createFakeCtx(true);
  const b = createFakeCtx(false);

  sandbox.GLctx = a.ctx;
  lib.glDepthMask(0);
  assert.deepEqual(a.calls.depthMask, [false]);

  sandbox.GLctx = b.ctx;
  lib.glGetBooleanv(0x0b72, 20);
  assert.equal(heap8[20], 0);
  assert.deepEqual(b.calls.getParameter, [0x0b72]);

  lib.glDepthMask(1);
  assert.deepEqual(b.calls.depthMask, [true]);

  sandbox.GLctx = a.ctx;
  lib.glGetBooleanv(0x0b72, 21);
  assert.equal(heap8[21], 0, "context A shadow state must remain independent of context B");
}

// Test 5: webglcontextrestored invalidates cached depthMask so restored default true is observed.
{
  const { sandbox, lib, heap8 } = instantiateLibrary();
  const { ctx, calls, simulateContextRestore } = createFakeCtx(true);
  sandbox.GLctx = ctx;

  lib.glDepthMask(0);
  assert.deepEqual(calls.depthMask, [false]);
  lib.glGetBooleanv(0x0b72, 24);
  assert.equal(heap8[24], 0);

  simulateContextRestore();
  // Next read must query restored GLctx state (true), and subsequent depthMask(0) must NOT be skipped.
  lib.glGetBooleanv(0x0b72, 25);
  assert.equal(heap8[25], 1);
  assert.deepEqual(calls.getParameter, [0x0b72]);

  lib.glDepthMask(0);
  assert.deepEqual(calls.depthMask, [false, false]);
}

console.log("webgl_state_cache.test.mjs: all assertions passed");
