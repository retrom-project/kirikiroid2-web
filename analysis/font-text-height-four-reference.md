# Four-reference verification: `Font.getTextHeight` / `tTVPNativeBaseBitmap::GetTextSize`

## Verification scope (2026-12-17)

Fresh IDA MCP decompilation across all four Kirikiroid2 1.3.9 reference binaries
confirms that `Font.getTextHeight(text)` always returns `std::abs(Font.Height)`
for both layer-attached and standalone `Font` objects.

| Reference binary | `tTJSNC_Font` ctor | `Font.getTextHeight` callback | `tTJSNI_BaseLayer::GetTextHeight` | `tTVPNativeBaseBitmap::GetTextHeight` | `tTVPNativeBaseBitmap::GetTextSize` |
|---|---|---|---|---|---|
| `Kirikiroid2_1.3.9_Android_arm64-v8a.so` | `0x830DC8` | `0x831520` | `0x810DA8` | `0xA7846C` | `0xA7827C` |
| `Kirikiroid2_1.3.9_Android_armabi-v7a.so` | `0x648B80` | `0x649228` | `0x63688C` | `0x79A48A` | `0x79A340` |
| `Kirikiroid2_1.3.9_iOS_arm64` | `0x1000956C0` | `0x100095D94` | `0x100081590` | `0x1000525F8` | `0x100052478` |
| `Kirikiroid2_1.3.9_iOS_armv7` | `0x93A08` | `0x9428C` | `0x7F208` | `0x518C2` | `0x51798` |

## Findings

- In all four binaries, `tTVPNativeBaseBitmap::GetTextSize` accumulates per-character
  horizontal advances into `TextWidth` (either from `PrerenderedFont` or
  `GetCurrentRasterizer()->GetTextExtent`), ignores the vertical extent output,
  and unconditionally stores `TextHeight = std::abs(Font.Height)`.
- In all four binaries, `tTJSNI_Font::GetTextHeight` delegates to
  `Layer->GetTextHeight(text)` when attached to a layer, and returns
  `std::abs(Font.Height)` when standalone.
- A prior Web-only override replaced `TextHeight` with FreeType's `hhea` line
  height (`ascender - descender`), which for CJK OpenType fonts such as Noto
  Sans CJK / Source Han Sans (`ascender=1160`, `descender=-288..-320` on
  1000 UPM) reported ~1.45×–1.48× `Font.Height` (e.g. `36px` for a `24px` font)
  even though `drawText` aligns glyphs to the declared EM-box `LayoutAscent`
  (`880/1000`). Standard KAG3 vertical-centering code such as
  `NameLayer::processNameText` (`y = (height - font.getTextHeight(text)) \ 2`)
  then produced negative or zero `y` offsets, pushing speaker names flush
  against the top edge of their name frame.
- Restoring `Font.getTextHeight` and escapement height on Web to
  `std::abs(Font.Height)` aligns Web with all four Kirikiroid2 1.3.9 references
  and Windows KiriKiri2/Z while retaining `FontBaseline::designAscent` and
  upward-rounded `GetAscent()` for top-clipping prevention.
