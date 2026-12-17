# PackinOne data-pack writer (`Scripts.saveDataPack`)

## Evidence and scope (2026-12-17)

This extends the supplemental PackinOne plugin (`cpp/plugins/datapack/`) with
`Scripts.saveDataPack`, the write counterpart to `Scripts.loadDataPack`. As
recorded in `analysis/datapack-reader.md`, none of the four Kirikiroid2 1.3.9
reference binaries registers `loadDataPack` or `saveDataPack` on `Scripts`.

The supplemental PE32 `PackinOne.dll` analyzed via `mcp__idalib__*` has
SHA-256 `5a818e93dc2b653cdcc133639a26f996eb704bc896c606e1a31b4cae315e7047`.
No game name, hash, or path allowlist selects this implementation.

## Supplemental mapping

Every address in this section belongs only to the analyzed Windows `PackinOne.dll`.

| Function / component | Address |
|---|---|
| `Scripts` data-pack registration (`saveDataPack`, `loadDataPack`) | `0x1000EE30` |
| `SimpleBinder` wrapper for `saveDataPack` | `0x10009BB0` |
| `Scripts.saveDataPack` entry point | `0x10012220` |
| Write orchestration (`WriteHeader` + filter chain + `WriteVariantArchive`) | `0x10014590` |
| `WriteHeader` (16-byte `TJS/` or `TJS\` header + IV) | `0x1001C860` |
| Write filter chain builder (`StreamCryptReaderWriter`, `LZ4CompressStream`) | `0x1000C100` |
| `StreamCryptReaderWriter` construction / `Write` | `0x1000EB90` / `0x1001C440` |
| `LZ4CompressStream` selection / constructor / `SetBlockSize` / `Write` | `0x1000EAE0` / `0x1000C1D0` / `0x10018DC0` / `0x1001C230` |
| `StorageWriter` constructor (`TVPCreateIStream(..., TJS_BS_WRITE)`) | `0x1000C460` |
| `WriteVariantArchive` (root variant + 3-step checker advance + trailing u32) | `0x1001C630` |
| `WriteVariant` / `WriteArray` / `WriteDictionary` | `0x100142A0` / `0x10013CE0` / `0x10013EB0` |
| `WriteString` (`tTJSString` / `tTJSVariantString`) / `WriteOctet` | `0x10014200` / `0x100144F0` / `0x10014450` |
| PNG thumbnail probe / `Start` / `Write` / `Finish` / length backpatch | `0x100113B0` / `0x10017910` (`0x10018D40`) / `0x1001C400` / `0x10017220` / `0x1001C7E0` |
| JPG thumbnail probe / `Start` / `Write` / close chunk / `Finish` | `0x10010980` / `0x100178B0` (`0x1000C180`) / `0x1001C130` / `0x10015780` / `0x10017100` |
| IEEE CRC32 helper | `0x1000E0D0` |
| `Storages.saveOctet` / `Storages.loadOctet` | `0x10012910` / `0x10010EB0` |

## Contract summary

1. **Signature**: `Scripts.saveDataPack(storageOrVoid, data, options?, thumb?) -> Octet?`
   - Requires at least 2 parameters (`TJS_E_BADPARAMCOUNT` otherwise).
   - If `storageOrVoid` is a String, opens a writable `tTJSBinaryStream` via
     `TVPCreateStream(TVPNormalizeStorageName(path), TJS_BS_WRITE)`.
   - If the caller requests a return value (`result != nullptr`), returns the
     serialized raw TJS data-pack bytes as an Octet (matching `StreamMultiplyer`
     fan-out to both carrier-wrapped storage and in-memory `StringWriter`).
2. **Header & Filters**:
   - Writes `TJS/` (LE) or `TJS\` (BE), `'4'` (`compress == 1`) or `'n'`, `'s'`, `'0'`, `0`,
     u32 `seed` (defaulting `0` to `0x00534A54`), u16 `cryptmode`, u16 `ivSize`,
     and `iv` bytes directly to the raw output sink.
   - Wraps the sink with `StreamCryptWriter` (when `cryptmode != 0`, using
     `outeriv` if non-empty else `iv`) and `LZ4CompressStream` (when `compress == 1`,
     4096-byte alternating history buffers with `LZ4_compress_fast_continue` and
     little-endian u16 compressed block length prefix).
3. **Variant archive**:
   - Uses the exact same `DefaultTypeByteChecker(seed)` and type tags
     (`0`=void, `1`=null, `2`=string, `3`=octet, `4`=int64, `5`=real,
     `0x81`=array, `0xc1`=dictionary with sorted keys) as `ReadVariantArchive`.
   - Advances checker 3 times and writes the raw 4-byte state value so
     `ReadVariantArchive` validates both little-endian and big-endian streams.
4. **Optional PNG/JPG thumbnail carrier**:
   - Supports Octet or storage-path thumbnail input.
   - PNG writes prefix before existing `tjSs`/`IEND`, wraps payload in a `tjSs`
     chunk with CRC32 and backpatched big-endian length, appends optional
     `iTXtComment` chunk and `IEND`.
   - JPG writes prefix before existing `0xFFEB` or `0xFFD9`, wraps payload in
     `0x4000`-byte `0xFFEB` chunks escaping `0xFF` as `0xFF 0x00`, appends
     optional `0xFFFE` comment and `0xFFD9`.

## `Scripts.makeDataPackDigest` and `Scripts.makeDataPackThumb`

Verified from the same `PackinOne.dll` (`sub_1000ee30` registration table):

- `Scripts.makeDataPackDigest(data, seed=0, extra=void, mode=0)` (`sub_100110d0` -> `sub_10013a70`, `sub_1000ed60`, `sub_1001bb30`):
  - Serializes `data` and `extra` using the `BinaryStreamForWrite` little-endian `VariantArchive` encoder (`seed = 0`, `bigendian = false`).
  - `mode == 0`: `XXH32Hasher` initialized with `seed`, returning the unsigned 32-bit digest as `tTVInteger` (`sub_100176e0`).
  - `mode == 1`: `Blake2sHasher` initialized with `0x01010408` (`digest_length = 8`, `key_length = 4`, `fanout = 1`, `depth = 1`) and 4-byte LE `seed` padded to a 64-byte key block (`sub_1000c030`), returning the 64-bit LE digest (`sub_100176c0`).
  - Any other mode returns `-1`.
- `Scripts.makeDataPackThumb(layer, formatOrOctet, quality=0, components=3)` (`sub_10011220` -> `sub_10014ba0`, `sub_10018260`, `sub_1000f900`, `sub_1000f850`, `sub_1001c2c0`, `sub_10010010`):
  - Encode mode (`formatOrOctet` is `void` or string): reads `hasImage`, `imageWidth`, `imageHeight`, `mainImageBufferPitch`, `mainImageBuffer`, `type` from `layer`, normalizes format (`void`/empty -> `"png"`, strips leading `.`, lowercases, maps `"jpg"` -> `"jpeg"`), encodes via the engine's PNG/JPEG encoders into an in-memory octet.
  - Decode mode (`formatOrOctet` is `octet`): decodes PNG/JPEG/BMP bytes into `layer` via `setImageSize`, `mainImageBufferForWrite`, `mainImageBufferPitch`, and `update`.
