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

// 1. Static guard: URL-param autoSelectSpace must NOT skip IndexedDB when hasFileSystemAPI is true.
assert.ok(!autoSelectSrc.includes('hasFileSystemAPI'), 'autoSelectSpace must not bail out on hasFileSystemAPI');

// 2. Static guard: preRun must gate removeRunDependency('user-file') on userFileDepReady, not gameFileReady.
assert.ok(html.includes('var userFileDepReady = false;'), 'Missing userFileDepReady flag');
assert.ok(html.includes('if (userFileDepReady) {\n                    Module.removeRunDependency(\'user-file\');'),
  'preRun must wait for userFileDepReady (after idbRestoreSaves) before removing user-file dependency');
assert.ok(html.includes('idbDeleteFile(path)'), 'VLFS.onUnlink must delete removed save files from IndexedDB');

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

console.log('Shell URL save-space selection, path matching, and restore-order tests passed');
