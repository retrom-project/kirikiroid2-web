# Web 模态窗口叠加与比例呈示（四参考分析）

本页补充 `analysis/web-window-activation-four-reference.md`，记录
`TVPWindowLayer::RecalcPaintBox`、`TVPWindowLayer::ResetDrawSprite`、`TVPWindowLayer::BringToFront`
与 `TVPWindowLayer::ShowWindowAsModal` 的四参考共同实现，以及 Web 端在模态子窗口打开时保持宿主窗口可见并按宿主逻辑比例居中呈示的平台扩展边界。

## 四参考映射

以下函数均通过原生 IDA MCP 完整反编译，未截断。

| 参考文件 | `BringToFront` | `ShowWindowAsModal` | `RecalcPaintBox` | `ResetDrawSprite` |
| --- | --- | --- | --- | --- |
| `Kirikiroid2_1.3.9_Android_arm64-v8a.so` | `0xaa5388` | `0xaa5424` | `0xaa7344` | `0xaa745c` |
| `Kirikiroid2_1.3.9_Android_armabi-v7a.so` | `0x7ba930` | `0x7ba9b4` | `0x7bbd6c` | `0x7bbe60` |
| `Kirikiroid2_1.3.9_iOS_arm64` | `0x100e45afc` | `0x100e45b70` | `0x100e47640` | `0x100e47730` |
| `Kirikiroid2_1.3.9_iOS_armv7` | `0xc532c8` | `0xc533ac` | `0xc54e78` | `0xc54fe4` |

## 四参考共同控制流

```text
ResetDrawSprite(this):
    if !DrawSprite: return
    size = getContentSize()
    scale = float(ActualZoomNumer) / float(ActualZoomDenom)
    size = size / scale
    DrawSprite.setScale(_drawTextureScaleX, _drawTextureScaleY)
    DrawSprite.setTextureRect(Rect(0, 0, LayerWidth, LayerHeight))
    DrawSprite.setPosition(Vec2(0, size.height))
    PrimaryLayerArea.setContentSize(size)
    PrimaryLayerArea.setScale(scale)

RecalcPaintBox(this):
    if !LayerWidth || !LayerHeight: return
    ResetDrawSprite()
    view = getViewSize()
    cont = getContentSize()
    if (cont.width / cont.height) > (view.width / view.height):
        scale = view.width / cont.width
        offset = Vec2(0, (view.height - cont.height * scale) * 0.5)
    else:
        scale = view.height / cont.height
        offset = Vec2((view.width - cont.width * scale) * 0.5, 0)
    setMinScale(scale)
    setMaxScale(scale * 2)
    setZoomScale(scale)
    setContentOffset(offset, false)
    updateInset()
```

`BringToFront` 与 `ShowWindowAsModal` 的共同控制流已记录于 `analysis/web-window-activation-four-reference.md`。

## 四参考差异

- 四个参考在 `RecalcPaintBox` 与 `ResetDrawSprite` 上的算术和调用顺序一致。
- 差异仅限于 ABI 指针宽度、字段偏移、NEON/标量浮点指令选择与 stack cookie（Android 含 cookie，iOS arm64 无 cookie）。
- 四参考均采用移动端单窗口全屏适配：任一窗口激活时将先前窗口移至 `(viewSize.width, 0)` 屏外，并对每个 `TVPWindowLayer` 独立铺满整个视口。

## Web 平台边界扩展（`#ifdef __EMSCRIPTEN__`）

桌面与浏览器宽屏环境下，KAG/NVL 等脚本创建的模态确认框（如 `YesNoDialogWindow`，常见逻辑尺寸 `200x84`～`280x110`）在原版 Windows 引擎中以宿主游戏窗口的同一逻辑比例居中浮于主画面之上。
若沿用移动端单窗口行为：
1. `BringToFront` 将主游戏窗口移至屏外，画面退化为纯黑背景；
2. `RecalcPaintBox` 将 `200x84` 对话框等比放大至铺满整个 `1280x720` 画布（约 6.4 倍），超出 4:3 pillarbox 边界并严重模糊。

Web 端在 `#ifdef __EMSCRIPTEN__` 下做纯呈示层扩展（不改变脚本逻辑坐标、主层矩形或非模态窗口契约）：
- `ShowWindowAsModal` 启动时若存在不同的可见当前窗口（或 `SetVisible(true)` 先行触发时，栈中最后一个可见非自身窗口），将其记录为 `_modalHostWindow`（在 `~TVPWindowLayer` 中同步清理任何悬空引用）并确保其位于 `Vec2::ZERO`。
- `BringToFront` 对处于模态的窗口保持 `_modalHostWindow` 在 `Vec2::ZERO` 可见（仍调用 `OnReleaseCapture()`，并在 Web 侧同步清理切出窗口的 `MouseEventOwnsCurrentPress` 与残留 `_touches` 状态），并将模态窗口 `localZOrder` 置于宿主之上；随后重新调用 `RecalcPaintBox()`。
- `RecalcPaintBox` 在 `in_mode_` 时通过 `resolveModalPresentationHost()` 沿 `_modalHostWindow` 链向上解析根非模态可见宿主窗口（避免嵌套模态以子模态尺寸作为宿主导致全宽拉伸），再调用 `KirikiriWeb::fitModalOverHost(view, hostLogicalSize, contSize)`：
  - 按宿主窗口在视口中的等比缩放因子呈示模态窗口（若模态窗口尺寸超过视口可用范围，则同步缩小至适配视口）；
  - 将模态窗口居中对齐在宿主窗口呈示矩形内（超出宿主时居中于视口）；
  - 同一套 `setZoomScale` + `setContentOffset` 同时驱动渲染与 `PrimaryLayerArea->convertToNodeSpace` 指针命中映射。
- Web 端 `onMouseDownEvent` / `onMouseUpEvent` / `onMouseScroll` 与 `onMouseMoveEvent` 对齐，仅在 `_currentWindowLayer == this` 时消费指针事件，防止点击模态框时事件穿透到背后仍可见的宿主窗口（如在 `onMouseDown` 中打开模态框的存档槽列表）；同时 `onMouseUpEvent` 仅在当前窗口持有 `MouseEventOwnsCurrentPress` 时派发，避免打开模态框的那次抬起事件在模态窗口上伪造 `onClick(0, 0)`。
- Web 端 `CCGLViewImpl-emscripten.cpp` 将 `SDLK_RETURN` 映射为 `EventKeyboard::KeyCode::KEY_ENTER`（原生移动端映射为 `KEY_RETURN`），因此在 `CCKeyCodeConv.cpp` 的 `#ifdef __EMSCRIPTEN__` 边界下将 `KEY_ENTER` 映射为 `VK_RETURN`，保证键盘焦点确认（如方向键选中按钮后按回车）在模态框及普通界面一致生效。
- 模态退出（`ShowWindowAsModal` 结束、`SetVisible(false)` 或析构）时清除 `_modalHostWindow` 并将焦点交还宿主窗口。
