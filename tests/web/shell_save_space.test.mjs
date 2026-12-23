import assert from 'node:assert/strict';
import { readFile } from 'node:fs/promises';
import vm from 'node:vm';

const html = await readFile(new URL('../../platforms/web/shell.html', import.meta.url), 'utf8');

function extractBlock(source, marker, endMarker) {
  const start = source.indexOf(marker);
  assert.ok(start >= 0, `Missing marker: ${marker}`);
  const end = source.indexOf(endMarker, start);
  assert.ok(end > start, `Missing endMarker: ${endMarker}`);
  return source.slice(start, end + endMarker.length);
}

// Extract production helper functions directly from shell.html so regressions in
// shell.html fail immediately without duplicating logic.
const isSaveStoragePathSrc = extractBlock(html, 'function isSaveStoragePath(path)', '\n        }');
const archiveResourceKeySrc = extractBlock(html, 'function archiveResourceKey(url)', '\n        }');
const deriveSpaceSrc = extractBlock(html, 'function deriveUrlSaveSpaceId(resourceUrl, entryFile)', '\n        }');
const autoSelectSrc = extractBlock(html, 'async function autoSelectSpace(resourceUrl, entryFile)', '\n        }');
const isFSReadySrc = extractBlock(html, 'function isFSReady()', '\n        }');
const waitForFSSrc = extractBlock(html, 'function waitForFS()', '\n        }');
const ensureDirSrc = extractBlock(html, 'function ensureDir(path)', '\n        }');
const writeFileToFSSrc = extractBlock(html, 'function writeFileToFS(fullPath, data)', '\n        }');
const idbRestoreSavesSrc = extractBlock(html, 'async function idbRestoreSaves()', '\n        }');
const preRunSrc = extractBlock(html, 'preRun: [function()', '\n            }],');
const startGameSrc = extractBlock(html, 'function startGame()', '\n        }');

// 1. Static guard: URL-param autoSelectSpace must NOT skip IndexedDB when hasFileSystemAPI is true.
assert.ok(!autoSelectSrc.includes('hasFileSystemAPI'), 'autoSelectSpace must not bail out on hasFileSystemAPI');

// 2. Static guard: preRun must gate removeRunDependency('user-file') on userFileDepReady, not gameFileReady.
assert.ok(html.includes('var userFileDepReady = false;'), 'Missing userFileDepReady flag');
assert.ok(html.includes('if (userFileDepReady) {\n                    Module.removeRunDependency(\'user-file\');'),
  'preRun must wait for userFileDepReady (after idbRestoreSaves) before removing user-file dependency');
assert.ok(html.includes('idbDeleteFile(path)'), 'VLFS.onUnlink must delete removed save files from IndexedDB');

// 2b. Static scan: shell.html must never invoke raw FS.mkdir(...) outside ensureDir(), preventing
//     ErrnoError(EEXIST) races when idbRestoreSaves creates /savedata before Module.preRun executes.
const mkdirCalls = [...html.matchAll(/\bFS\.mkdir\s*\(/g)].length;
assert.equal(mkdirCalls, 1, `Expected FS.mkdir only inside ensureDir(), found ${mkdirCalls} occurrence(s)`);
assert.ok(ensureDirSrc.includes('FS.mkdir('), 'ensureDir() must own the single FS.mkdir call');
assert.ok(preRunSrc.includes("ensureDir('/savedata')"), 'preRun must use idempotent ensureDir(\'/savedata\')');
assert.ok(isFSReadySrc.includes('FS.root'), 'isFSReady() must check FS.root before touching MEMFS');

// 3. Execute extracted production functions in a sandboxed VM.
function makeHarness({ search = '', lastSpace = null, idbShouldFail = false } = {}) {
  const storage = new Map();
  if (lastSpace !== null) storage.set('krkr2-last-space', lastSpace);
  const openedSpaces = [];
  const registeredSpaces = [];
  const warnings = [];
  const logs = [];
  const Module = {};
  const ctx = {
    URL,
    URLSearchParams,
    Math,
    document: { baseURI: 'http://127.0.0.1:8080/' },
    urlParams: new URLSearchParams(search),
    localStorage: {
      getItem: (k) => (storage.has(k) ? storage.get(k) : null),
      setItem: (k, v) => storage.set(k, String(v)),
    },
    Module,
    hasFileSystemAPI: true,
    idbOpen: async (id) => {
      if (idbShouldFail) throw new Error('IDB blocked');
      openedSpaces.push(id);
      return {};
    },
    idbRegisterSpace: (id) => registeredSpaces.push(id),
    console: {
      log: (...a) => logs.push(a.join(' ')),
      warn: (...a) => warnings.push(a.join(' ')),
    },
  };
  vm.runInNewContext(
    `${isSaveStoragePathSrc}\n${archiveResourceKeySrc}\n${deriveSpaceSrc}\n${autoSelectSrc}`,
    ctx,
  );
  return { ctx, storage, openedSpaces, registeredSpaces, warnings, logs, Module };
}

// 3a. Save path matching (including case-insensitive and localized save dirs like savedata_CN).
{
  const { ctx } = makeHarness();
  for (const p of [
    '/savedata/datasc.ksd',
    '/save/GlobalPreference.xml',
    '/SaveData/data0.bmp',
    '/game/savedata_CN/datasc.ksd',
    '/game/SAVE_DATA/slot1.ksd',
  ]) {
    assert.equal(ctx.isSaveStoragePath(p), true, `Expected save path: ${p}`);
  }
  for (const p of [
    '/data.xp3',
    '/Data/system/save.tjs',
    '/Data/scenario/first.ks',
    '/krkr2.log',
  ]) {
    assert.equal(ctx.isSaveStoragePath(p), false, `Expected non-save path: ${p}`);
  }
}

// 3b. Fresh profile with ?game=/game.zip on Chromium (hasFileSystemAPI === true)
//     must deterministically select & open a per-URL space without touching krkr2-last-space.
{
  const h1 = makeHarness({ search: '?game=/game.zip' });
  await h1.ctx.autoSelectSpace('/game.zip', '');
  assert.ok(h1.Module._saveSpaceId && h1.Module._saveSpaceId.startsWith('url-game.zip-'));
  assert.deepEqual(h1.openedSpaces, [h1.Module._saveSpaceId]);
  assert.deepEqual(h1.registeredSpaces, [h1.Module._saveSpaceId]);
  assert.equal(h1.storage.get('krkr2-last-space'), undefined, 'Auto-derived URL space must not clobber krkr2-last-space');

  // Reload same URL -> identical space ID
  const h2 = makeHarness({ search: '?game=/game.zip' });
  await h2.ctx.autoSelectSpace('/game.zip', '');
  assert.equal(h2.Module._saveSpaceId, h1.Module._saveSpaceId);

  // Different URL -> isolated space ID
  const h3 = makeHarness({ search: '?xp3=/data.xp3' });
  await h3.ctx.autoSelectSpace('/data.xp3', '');
  assert.notEqual(h3.Module._saveSpaceId, h1.Module._saveSpaceId);
}

// 3c. Pre-seeded krkr2-last-space is honored even when hasFileSystemAPI === true.
{
  const h = makeHarness({ search: '?game=/game.zip', lastSpace: 'seeded-space' });
  await h.ctx.autoSelectSpace('/game.zip', '');
  assert.equal(h.Module._saveSpaceId, 'seeded-space');
  assert.deepEqual(h.openedSpaces, ['seeded-space']);
}

// 3d. Explicit ?space= overrides both krkr2-last-space and URL derivation.
{
  const h = makeHarness({ search: '?game=/game.zip&space=custom-slot', lastSpace: 'seeded-space' });
  await h.ctx.autoSelectSpace('/game.zip', '');
  assert.equal(h.Module._saveSpaceId, 'custom-slot');
  assert.deepEqual(h.openedSpaces, ['custom-slot']);
}

// 3e. IDB open failure warns clearly and leaves _saveSpaceId null instead of throwing.
{
  const h = makeHarness({ search: '?game=/game.zip', idbShouldFail: true });
  await h.ctx.autoSelectSpace('/game.zip', '');
  assert.equal(h.Module._saveSpaceId, null);
  assert.ok(h.warnings.some((w) => w.includes('will not persist')));
}

// 4. Startup race regression (issue #48): idbRestoreSaves() creating /savedata before
//    Module.preRun runs (e.g., slow wasm instantiation under CPU/SwiftShader contention)
//    must NOT throw ErrnoError(EEXIST) or stall at "Restoring saves...".
function makeStartupHarness({ savedFiles = [], fsRootReady = true } = {}) {
  const dirs = new Set(['/']);
  const files = new Map();
  const overlayFiles = new Map();
  const deps = new Set();
  const removedDeps = [];
  const logs = [];
  const warnings = [];
  class ErrnoError extends Error {
    constructor(errno) {
      super(`FS error ${errno}`);
      this.name = 'ErrnoError';
      this.errno = errno;
    }
  }
  const FS = {
    root: fsRootReady ? {} : null,
    analyzePath(p) {
      return { exists: dirs.has(p) || files.has(p) };
    },
    mkdir(p) {
      if (!this.root) throw new ErrnoError(44);
      if (dirs.has(p) || files.has(p)) throw new ErrnoError(20); // EEXIST
      dirs.add(p);
    },
    writeFile(p, data) {
      if (!this.root) throw new ErrnoError(44);
      const dir = p.slice(0, p.lastIndexOf('/')) || '/';
      if (!dirs.has(dir)) throw new ErrnoError(44); // ENOENT
      files.set(p, new Uint8Array(data));
    },
  };
  const Module = {
    _saveSpaceId: 'url-true-remembrance',
    addRunDependency(id) { deps.add(id); },
    removeRunDependency(id) { deps.delete(id); removedDeps.push(id); },
  };
  const statusElement = { textContent: '' };
  const ctx = {
    Uint8Array,
    setInterval,
    clearInterval,
    Promise,
    FS,
    Module,
    VLFS: {
      registerOverlayFile(p, data) { overlayFiles.set(p, data); },
    },
    filePicker: { classList: { remove() {} } },
    loadingOverlay: { classList: { remove() {}, add() {} } },
    statusElement,
    progressFill: { style: { width: '' } },
    gameFileReady: false,
    userFileDepAdded: false,
    userFileDepReady: false,
    engineSingletonReady: Promise.resolve(true),
    assetsLoaded: Promise.resolve(),
    applyRendererPreferenceFromUrl() {},
    idbLoadAll: async () => savedFiles,
    console: {
      log: (...a) => logs.push(a.join(' ')),
      warn: (...a) => warnings.push(a.join(' ')),
    },
  };
  const preRunFnSrc = preRunSrc.replace(/^preRun:\s*\[/, 'var runPreRun = ').replace(/\],$/, ';');
  vm.runInNewContext(
    `${isFSReadySrc}\n${waitForFSSrc}\n${ensureDirSrc}\n${writeFileToFSSrc}\n${idbRestoreSavesSrc}\n${startGameSrc}\n${preRunFnSrc}`,
    ctx,
  );
  return { ctx, FS, dirs, files, overlayFiles, deps, removedDeps, statusElement, logs, warnings };
}

// 4a. Ordering A (the #48 race): startGame() + idbRestoreSaves() completes BEFORE preRun runs.
{
  const savedFiles = [
    { path: '/savedata/data0.ksd', data: new Uint8Array([1, 2, 3]) },
    { path: '/savedata/datasu.ksd', data: new Uint8Array([4, 5, 6]) },
    { path: '/savedata/datasc.ksd', data: new Uint8Array([7, 8, 9]) },
    { path: '/savedata/data1.ksd', data: new Uint8Array([10, 11]) },
  ];
  const h = makeStartupHarness({ savedFiles, fsRootReady: true });
  h.ctx.startGame();
  await new Promise((r) => setTimeout(r, 20));
  assert.equal(h.ctx.userFileDepReady, true);
  assert.equal(h.dirs.has('/savedata'), true);
  assert.equal(h.files.size, 4);
  assert.equal(h.overlayFiles.size, 4);
  assert.equal(h.statusElement.textContent, 'Starting game...');
  assert.ok(h.logs.some((l) => l.includes('[IDB] Restored 4 save file(s)')));

  // Now wasm finishes instantiating and Emscripten invokes preRun: must NOT throw ErrnoError(20).
  assert.doesNotThrow(() => h.ctx.runPreRun());
  await new Promise((r) => setTimeout(r, 20));
  assert.equal(h.deps.size, 0, `All run dependencies must clear, remaining: ${[...h.deps]}`);
  assert.ok(h.removedDeps.includes('user-file'));
  assert.equal(h.files.size, 4, 'Restored MEMFS saves must remain intact after preRun');
}

// 4b. Ordering B (normal): preRun runs BEFORE startGame() + idbRestoreSaves().
{
  const savedFiles = [{ path: '/savedata/datasu.ksd', data: new Uint8Array([9, 9]) }];
  const h = makeStartupHarness({ savedFiles, fsRootReady: true });
  assert.doesNotThrow(() => h.ctx.runPreRun());
  assert.ok(h.deps.has('user-file'));
  h.ctx.startGame();
  await new Promise((r) => setTimeout(r, 20));
  assert.equal(h.deps.size, 0);
  assert.equal(h.files.size, 1);
  assert.equal(h.overlayFiles.size, 1);
}

// 4c. waitForFS() waits until FS.root is mounted (not merely typeof FS !== 'undefined').
{
  const savedFiles = [{ path: '/savedata/datasu.ksd', data: new Uint8Array([42]) }];
  const h = makeStartupHarness({ savedFiles, fsRootReady: false });
  let restored = false;
  const p = h.ctx.idbRestoreSaves().then(() => { restored = true; });
  await new Promise((r) => setTimeout(r, 80));
  assert.equal(restored, false, 'idbRestoreSaves must wait until FS.root is ready');
  h.FS.root = {};
  await p;
  assert.equal(restored, true);
  assert.equal(h.files.size, 1);
}

console.log('Shell URL save-space selection, path matching, and restore-order tests passed');
