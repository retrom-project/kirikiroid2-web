# 图像头嗅探 JPEG 标记边界（四参考分析）

`TVPLoadGraphicRouter` 与 `TVPLoadHeaderRouter`（`cpp/core/visual/GraphicsLoaderIntf.cpp`）
在根据文件头魔数分发解码器时，原四参考只接受 `FF D8 FF E0..EF`（SOI 后紧跟 APP0–APP15）。
本次修复将其扩展为接受符合 ITU-T T.81 标准的 JPEG 起始流（SOI `FF D8` 后紧跟任意有效标记，
包括直接以 DQT `FF DB`、SOF `FF C0`/`FF C2`、DHT `FF C4`、COM `FF FE` 或允许的 `0xFF` 填充字节开头的 JPEG）。
这是有意的格式兼容偏离，四参考原生实现保留共同控制流记录于此。

## 四参考映射

以下函数均通过原生 IDA MCP 完整反编译，未截断。

| 参考文件 | `TVPLoadGraphicRouter` | `TVPLoadHeaderRouter` |
| --- | --- | --- |
| `Kirikiroid2_1.3.9_Android_arm64-v8a.so` | `sub_7EFDF4` (`0x7efdf4`, JPEG 判定 `0x7efed8`) | `sub_7F0118` (`0x7f0118`, JPEG 判定 `0x7f01e0`) |
| `Kirikiroid2_1.3.9_Android_armabi-v7a.so` | `sub_62414C` (`0x62414c`, JPEG 判定 `0x6241e4`) | `sub_62436C` (`0x62436c`, JPEG 判定 `0x6243e8`) |
| `Kirikiroid2_1.3.9_iOS_arm64` | `sub_10006EB54` (`0x10006eb54`, JPEG 判定 `0x10006ec3c`) | `sub_10006EE70` (`0x10006ee70`, JPEG 判定 `0x10006ef38`) |
| `Kirikiroid2_1.3.9_iOS_armv7` | `sub_6C4F4` (`0x6c4f4`, JPEG 判定 `0x6c5e4`) | `sub_6C7C4` (`0x6c7c4`, JPEG 判定 `0x6c89c`) |

## 四参考共同控制流

```text
TVPLoadGraphicRouter(formatdata, ..., src, ...) / TVPLoadHeaderRouter(formatdata, src, dic):
    origPos = src.GetPosition()
    if src.Read(header, 16) != 16:
        throw TVPImageLoadError("Invalid image")
    src.SetPosition(origPos)
    if header[0..1] == "BM":                  return BMP loader/header
    if header[0..3] == "\x89PNG":             return PNG loader/header
    if header[0..2] == "TLG":                 return TLG loader/header
    if header[0..2] == "\xFF\xD8\xFF" and (header[3] & 0xF0) == 0xE0:
                                              return JPEG loader/header
    if header[0..2] == "BPG":                 return BPG loader/header
    if header[0..3] == "RIFF" and header[8..14] == "WEBPVP8":
                                              return WEBP loader/header
    if header[0..3] == "\x49\x49\xBC\x01":    return JXR loader/header
    if header[0..3] == "PVR\x03":             return PVRv3 loader/header
    throw TVPImageLoadError("Invalid image")
```

## 四参考差异

- 四个参考的魔数分发顺序、长度（16 字节）、流回退和异常消息完全一致。
- Android arm64/armv7 与 iOS armv7 包含 stack cookie；iOS arm64 无 stack cookie。
- ARMv7/ARM64 指针宽度和调用约定不同；核心分支逻辑完全一致。

## 有意兼容偏离

Windows KiriKiri2/Z 按扩展名 `.jpg`/`.jpeg` 直接交给 libjpeg，因此由工具生成的无 JFIF/Exif APP 段、
直接以 `FF D8 FF DB`（SOI + DQT）等合法标记开头的 JPEG 文件可以正常解码。
四参考将 JPEG 路由限制为 `(header[3] & 0xF0) == 0xE0`，会拒绝此类合法 JPEG 并抛出 `Invalid image`。

在 `TVPLoadGraphicRouter` 与 `TVPLoadHeaderRouter` 中改用统一的 `TVPIsJpegHeader(header, sizeof(header))`：
- 校验前 3 字节为 `0xFF 0xD8 0xFF`；
- 从第 4 字节起跳过标准允许的 `0xFF` 标记填充字节，要求首个非 `0xFF` 字节不为 `0x00`；
- 其余格式（BMP/PNG/TLG/BPG/WEBP/JXR/PVRv3）及非法字节流行为保持不变。
