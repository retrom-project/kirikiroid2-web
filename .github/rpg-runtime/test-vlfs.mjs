import assert from 'node:assert/strict';
import fs from 'node:fs/promises';
import vm from 'node:vm';
import {webcrypto, createHash} from 'node:crypto';
const source = await fs.readFile(new URL('../../platforms/web/vlfs.js', import.meta.url), 'utf8');
const sandbox = {Blob, DataView, DecompressionStream, ReadableStream, Response, Map, Math, TextDecoder, TextEncoder,
 Uint8Array, URL, AbortController, clearTimeout, console: {log(){},warn(){}}, crypto:webcrypto,
 navigator:{storage:{async getDirectory(){throw Error('unavailable');}}},window:{},
 fetch(){throw Error('VLFS must not fetch');}};
// Timers of 15 seconds or more fire at once, so a read that outlasts such a deadline finishes quickly here.
sandbox.setTimeout=(callback,ms,...args)=>setTimeout(callback,ms>=15000?0:ms,...args);
vm.createContext(sandbox); vm.runInContext(source,sandbox);
const vlfs=sandbox.window.VLFS; await vlfs.init();
assert.equal(vlfs.contentAbi,'content-io-v1');
assert.equal(vlfs.contractSha256,'e1f59c8e5e6c1175444a09c0e8c8c4095a3be6d6c3d836a1c594e4f67f026e21');
assert.equal(vlfs.registerRemote,undefined); assert.equal(vlfs.registerZipRemote,undefined);
assert.doesNotMatch(source,/\bfetch\s*\(|XMLHttpRequest|FULL_DOWNLOAD_FALLBACK/);
let closed=false,warm=false,reads=0,pending;
const reader={abi:'content-io-v1',id:'file-one',sizeBytes:2**32+128,
 tryReadInto(pos,out){if(closed)throw Error('CONTENT_IO_ABORTED'); if(!warm)return null;out.fill(pos%251);return out.length;},
 async readInto(pos,out,signal){if(closed||signal?.aborted)throw Error('CONTENT_IO_ABORTED');++reads;if(pending)await pending;out.fill(pos%251);warm=true;return out.length;},
 async *stream(pos,len){yield new Uint8Array(len).fill(pos%251);}};
vlfs.registerContent('/Data.xp3',{fileId:reader.id,sizeBytes:reader.sizeBytes},reader);
assert.equal(reads,0); assert.equal(vlfs.resolveCase('/data.xp3'),'/Data.xp3');
const fd=vlfs.open('/data.xp3',0);vlfs.seek(fd,2**32+3,0);
assert.equal(vlfs.readCached(fd,8),null);
assert.deepEqual(Array.from(await vlfs.read(fd,8)),Array(8).fill((2**32+3)%251));
assert.equal(vlfs.stats().blockCacheBytes,0);vlfs.seek(fd,2**32+3,0);
assert.deepEqual(Array.from(vlfs.readCached(fd,8)),Array(8).fill((2**32+3)%251));
const position=vlfs.seek(fd,0,1);let release;pending=new Promise(r=>release=r);
const active=vlfs.read(fd,8);await Promise.resolve();vlfs.close(fd);release();
await assert.rejects(active,/CONTENT_IO_ABORTED/);assert.equal(vlfs._fds.has(fd),false);
// A read waiting for the network longer than 15 seconds completes; only closing or aborting ends it.
const slow=vlfs.open('/Data.xp3',0);vlfs.seek(slow,64,0);pending=new Promise(r=>setTimeout(r,20));
assert.deepEqual(Array.from(await vlfs.read(slow,4)),Array(4).fill(64));vlfs.close(slow);
pending=null;closed=true;const eof=vlfs.open('/Data.xp3',0);vlfs.seek(eof,reader.sizeBytes,0);
assert.throws(()=>vlfs.readCached(eof,0),/CONTENT_IO_ABORTED/);
await assert.rejects(vlfs.read(eof,0),/CONTENT_IO_ABORTED/);
closed=false;const overlay=vlfs.open('/save/save.ksd',1);vlfs.write(overlay,new Uint8Array([1,2]));vlfs.close(overlay);
assert.deepEqual(Array.from(await vlfs.read(vlfs.open('/save/save.ksd',0),2)),[1,2]);
const restoredBytes = await vlfs.read(vlfs.open('/save/save.ksd',0),2);
vlfs.registerOverlayFile('/savedata/restored.ksd',restoredBytes);
const restored = vlfs.open('/savedata/restored.ksd',0);
assert.deepEqual(Array.from(vlfs.readCached(restored,2)),[1,2]);
vlfs.close(restored);
let saved;
vlfs.onWriteClose = (path,data) => {saved = {path,data};};
const rewritten = vlfs.open('/savedata/restored.ksd',1);
vlfs.write(rewritten,restoredBytes); vlfs.close(rewritten);
assert.equal(saved.path,'/savedata/restored.ksd');
assert.deepEqual(Array.from(saved.data),[1,2]);
assert.equal(await vlfs.derivedKey('raw-key','dir/file',8,123),createHash('sha256').update(JSON.stringify(['vlfs-derived',1,'raw-key','dir/file',8,123])).digest('hex'));
const files=['content-io.d.ts','errors.json','protocol.schema.json','vectors.json'];
const manifest=await fs.readFile(new URL('../../platforms/web/content-io-v1/CONTRACT.sha256',import.meta.url),'utf8');
let listing='';
for(const file of files.sort()){const bytes=await fs.readFile(new URL('../../platforms/web/content-io-v1/'+file,import.meta.url));listing+=file+'\n'+createHash('sha256').update(bytes).digest('hex')+'\n';}
assert.equal(createHash('sha256').update(listing).digest('hex'),vlfs.contractSha256);assert.equal(manifest.trim(),vlfs.contractSha256);
// Multi-block unaligned readContent: block-aligned slices, shared concurrency <= 10, exact bytes, abort & error cancellation.
{
 const BLOCK = 256 * 1024;
 const totalSize = BLOCK * 14 + 12345;
 const backing = new Uint8Array(totalSize);
 for (let i = 0; i < backing.length; i++) backing[i] = (i * 31 + 17) & 0xff;
 let inFlight = 0, maxInFlight = 0, failSlice = -1, abortedSignals = 0, callIndex = 0;
 let holdGate = null;
 const pipeReader = {
  abi: 'content-io-v1', id: 'pipe-file', sizeBytes: totalSize,
  tryReadInto(pos, out) { out.set(backing.subarray(pos, pos + out.length)); return out.length; },
  async readInto(pos, out, signal) {
   if (signal?.aborted) throw Error('CONTENT_IO_ABORTED');
   if (out.length > 0) {
    assert.equal(Math.floor(pos / BLOCK), Math.floor((pos + out.length - 1) / BLOCK), 'slice crossed BLOCK_SIZE');
   }
   const myCall = callIndex++;
   inFlight++;
   if (inFlight > maxInFlight) maxInFlight = inFlight;
   const onAbort = () => { abortedSignals++; };
   signal?.addEventListener('abort', onAbort, {once: true});
   try {
    if (holdGate) await holdGate;
    else await new Promise((resolve, reject) => {
     const timer = setTimeout(resolve, 2);
     const cancel = () => { clearTimeout(timer); reject(Error('CONTENT_IO_ABORTED')); };
     signal?.addEventListener('abort', cancel, {once: true});
    });
    if (signal?.aborted) throw Error('CONTENT_IO_ABORTED');
    if (myCall === failSlice) throw Error('INJECTED_SLICE_ERROR');
    out.set(backing.subarray(pos, pos + out.length));
    return out.length;
   } finally {
    signal?.removeEventListener('abort', onAbort);
    inFlight--;
   }
  },
  async *stream(pos, len) { yield backing.subarray(pos, pos + len); }
 };
 vlfs.registerContent('/big.xp3', {fileId: pipeReader.id, sizeBytes: pipeReader.sizeBytes}, pipeReader);
 const pfd = vlfs.open('/big.xp3', 0);
 const startPos = BLOCK - 777;
 const readLen = BLOCK * 12 + 1500;
 vlfs.seek(pfd, startPos, 0);
 const got = await vlfs.read(pfd, readLen);
 assert.equal(got.length, readLen);
 assert.deepEqual(got, backing.subarray(startPos, startPos + readLen));
 assert.ok(maxInFlight >= 2 && maxInFlight <= 10, `expected 2 <= maxInFlight <= 10, got ${maxInFlight}`);

 // Two concurrent multi-block reads share the module-level concurrency cap (<= 10 total).
 maxInFlight = 0;
 const pfd2 = vlfs.open('/big.xp3', 0);
 vlfs.seek(pfd, startPos, 0);
 vlfs.seek(pfd2, startPos, 0);
 const [g1, g2] = await Promise.all([vlfs.read(pfd, readLen), vlfs.read(pfd2, readLen)]);
 assert.deepEqual(g1, backing.subarray(startPos, startPos + readLen));
 assert.deepEqual(g2, backing.subarray(startPos, startPos + readLen));
 assert.ok(maxInFlight >= 8 && maxInFlight <= 10, `expected shared cap 8 <= maxInFlight <= 10, got ${maxInFlight}`);
 vlfs.close(pfd2);

 // Error in one slice aborts sibling slices cleanly.
 failSlice = callIndex + 1;
 abortedSignals = 0;
 vlfs.seek(pfd, startPos, 0);
 await assert.rejects(vlfs.read(pfd, readLen), /INJECTED_SLICE_ERROR/);
 assert.ok(abortedSignals >= 1, 'expected sibling slices to be aborted on error');
 failSlice = -1;

 // Mid-transfer close aborts all in-flight slices.
 let releaseHold;
 holdGate = new Promise(r => { releaseHold = r; });
 abortedSignals = 0;
 vlfs.seek(pfd, startPos, 0);
 const inflightRead = vlfs.read(pfd, readLen);
 await Promise.resolve();
 vlfs.close(pfd);
 releaseHold();
 await assert.rejects(inflightRead, /CONTENT_IO_ABORTED/);
 assert.ok(abortedSignals >= 2, `expected >= 2 aborted slices, got ${abortedSignals}`);
 holdGate = null;

 // Stored ZIP entry over content-io-v1 uses synchronous readCached once dataOffset is resolved.
 const payload = new Uint8Array([10, 20, 30, 40, 50, 60, 70, 80]);
 const nameBytes = new TextEncoder().encode('data.xp3');
 const lfh = new Uint8Array(30 + nameBytes.length);
 const lv = new DataView(lfh.buffer);
 lv.setUint32(0, 0x04034b50, true); lv.setUint16(4, 20, true); lv.setUint16(8, 0, true);
 lv.setUint32(18, payload.length, true); lv.setUint32(22, payload.length, true);
 lv.setUint16(26, nameBytes.length, true); lfh.set(nameBytes, 30);
 const cdh = new Uint8Array(46 + nameBytes.length);
 const cv = new DataView(cdh.buffer);
 cv.setUint32(0, 0x02014b50, true); cv.setUint16(4, 20, true); cv.setUint16(6, 20, true);
 cv.setUint16(10, 0, true); cv.setUint32(20, payload.length, true); cv.setUint32(24, payload.length, true);
 cv.setUint16(28, nameBytes.length, true); cv.setUint32(42, 0, true); cdh.set(nameBytes, 46);
 const eocd = new Uint8Array(22);
 const ev = new DataView(eocd.buffer);
 ev.setUint32(0, 0x06054b50, true); ev.setUint16(8, 1, true); ev.setUint16(10, 1, true);
 ev.setUint32(12, cdh.length, true); ev.setUint32(16, lfh.length + payload.length, true);
 const zipBuf = new Uint8Array(lfh.length + payload.length + cdh.length + eocd.length);
 zipBuf.set(lfh, 0); zipBuf.set(payload, lfh.length);
 zipBuf.set(cdh, lfh.length + payload.length); zipBuf.set(eocd, lfh.length + payload.length + cdh.length);
 let zipTryHits = 0;
 const zipReader = {
  abi: 'content-io-v1', id: 'zip-file', sizeBytes: zipBuf.length,
  tryReadInto(pos, out) { if (out.length > 0) zipTryHits++; out.set(zipBuf.subarray(pos, pos + out.length)); return out.length; },
  async readInto(pos, out) { out.set(zipBuf.subarray(pos, pos + out.length)); return out.length; },
  async *stream(pos, len) { yield zipBuf.subarray(pos, pos + len); }
 };
 await vlfs.registerZipContent({fileId: zipReader.id, sizeBytes: zipReader.sizeBytes}, zipReader, 'raw-zip-key', {eagerDeflate: false});
 const zfd = vlfs.open('/data.xp3', 0);
 assert.equal(vlfs.readCached(zfd, 4), null); // dataOffset unresolved before first async read
 assert.deepEqual(Array.from(await vlfs.read(zfd, 4)), [10, 20, 30, 40]);
 assert.deepEqual(Array.from(vlfs.readCached(zfd, 4)), [50, 60, 70, 80]);
 assert.equal(zipTryHits, 1);
 vlfs.close(zfd);
}
// Bundled deflated NotoSansSC-Regular.otf aliases DroidSansFallback.ttf even without OPFS.
{
 const {deflateRawSync} = await import('node:zlib');
 const fontPayload = new TextEncoder().encode('OTTO-MOCK-NOTO-SANS-SC-FONT-DATA');
 const compressed = deflateRawSync(fontPayload);
 const nameBytes = new TextEncoder().encode('NotoSansSC-Regular.otf');
 const lfh = new Uint8Array(30 + nameBytes.length);
 const lv = new DataView(lfh.buffer);
 lv.setUint32(0, 0x04034b50, true); lv.setUint16(4, 20, true); lv.setUint16(8, 8, true);
 lv.setUint32(18, compressed.length, true); lv.setUint32(22, fontPayload.length, true);
 lv.setUint16(26, nameBytes.length, true); lfh.set(nameBytes, 30);
 const cdh = new Uint8Array(46 + nameBytes.length);
 const cv = new DataView(cdh.buffer);
 cv.setUint32(0, 0x02014b50, true); cv.setUint16(4, 20, true); cv.setUint16(6, 20, true);
 cv.setUint16(10, 8, true); cv.setUint32(20, compressed.length, true); cv.setUint32(24, fontPayload.length, true);
 cv.setUint16(28, nameBytes.length, true); cv.setUint32(42, 0, true); cdh.set(nameBytes, 46);
 const eocd = new Uint8Array(22);
 const ev = new DataView(eocd.buffer);
 ev.setUint32(0, 0x06054b50, true); ev.setUint16(8, 1, true); ev.setUint16(10, 1, true);
 ev.setUint32(12, cdh.length, true); ev.setUint32(16, lfh.length + compressed.length, true);
 const zipBuf = new Uint8Array(lfh.length + compressed.length + cdh.length + eocd.length);
 zipBuf.set(lfh, 0); zipBuf.set(compressed, lfh.length);
 zipBuf.set(cdh, lfh.length + compressed.length); zipBuf.set(eocd, lfh.length + compressed.length + cdh.length);
 await vlfs.registerZipBlob(new Blob([zipBuf]), {stripPrefix: '', eagerDeflate: false});
 assert.equal(vlfs.has('/NotoSansSC-Regular.otf'), 1);
 assert.equal(vlfs.has('/DroidSansFallback.ttf'), 1);
 assert.equal(vlfs.stat('/DroidSansFallback.ttf').size, fontPayload.length);
 const afd = vlfs.open('/DroidSansFallback.ttf', 0);
 assert.deepEqual(await vlfs.read(afd, fontPayload.length), fontPayload);
 vlfs.close(afd);
}
// Static shell.html <-> vlfs.js API contract check: every VLFS.<method>(...)
// call in platforms/web/shell.html must exist on VLFS, and no removed legacy
// transport method may be referenced.
{
 const shellHtml = await fs.readFile(new URL('../../platforms/web/shell.html', import.meta.url), 'utf8');
 const calledMethods = new Set();
 for (const match of shellHtml.matchAll(/\bVLFS\.([A-Za-z_$][A-Za-z0-9_$]*)\s*\(/g)) {
  calledMethods.add(match[1]);
 }
 assert.ok(calledMethods.has('registerContent'), 'shell.html must use VLFS.registerContent for ?xp3= Range loading');
 assert.ok(calledMethods.has('registerZipContent'), 'shell.html must use VLFS.registerZipContent for ?game= lazy Range loading');
 for (const name of calledMethods) {
  assert.equal(typeof vlfs[name], 'function', `shell.html calls missing VLFS.${name}()`);
 }
 assert.doesNotMatch(shellHtml, /\bVLFS\.(registerRemote|registerZipRemote|registerWebDav|writeWebDavFile|deleteWebDavFile)\b/);
}
console.log('test-vlfs: PASS');
