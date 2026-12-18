# TJS2 类体未初始化 `var` 与继承原生属性冲突（四参考分析）

KAG 3.24 及更早版本（基于 KiriKiri 2.24 / TJS2 2.4.13）的 `MessageLayer.tjs` 中，
`class MessageLayer extends KAGLayer`（继承自原生类 `Layer`）在类体内声明了未初始化成员 `var face;`（原意为字体名），
同时在 `clearLayer()` 等方法中直接执行 `face = dfProvince; colorRect(0, 0, imageWidth, imageHeight, 0); face = dfAuto;`。
本页记录 `TJS::tTJSInterCodeContext::AddLocalVariable` 在四参考中的实现，以及与早期 KiriKiri 2.24 的语义差异与最小兼容修正。

## 四参考映射

以下函数均通过原生 IDA MCP 完整反编译，未截断。

| 参考文件 | `tTJSInterCodeContext::AddLocalVariable` | 发射字节码 |
| --- | --- | --- |
| `Kirikiroid2_1.3.9_Android_arm64-v8a.so` | `sub_9E1A58` (`0x9e1a58`, 发射点 `0x9e1b5c`) | `111` (`VM_SPDS`) |
| `Kirikiroid2_1.3.9_Android_armabi-v7a.so` | `sub_748A78` (`0x748a78`, 发射点 `0x748b56`) | `111` (`VM_SPDS`) |
| `Kirikiroid2_1.3.9_iOS_arm64` | `sub_1000AE020` (`0x1000ae020`, 发射点 `0x1000ae130`) | `111` (`VM_SPDS`) |
| `Kirikiroid2_1.3.9_iOS_armv7` | `sub_ACD50` (`0xacd50`, 发射点 `0xace84`) | `111` (`VM_SPDS`) |

## 四参考共同控制流

```text
tTJSInterCodeContext::AddLocalVariable(this, name, init):
    base = (ContextType == ctClass) ? 2 : 1
    if Namespace.GetLevel() >= base:
        Namespace.Add(name)
        n = Namespace.Find(name)
        if init != 0:
            PutCode(VM_CP, reg(-n - VariableReserveCount - 1), reg(init))
        else:
            PutCode(VM_CL, reg(-n - VariableReserveCount - 1))
    else:
        dp = PutData(tTJSVariant(name))
        PutCode(VM_SPDS, reg(-1), reg(dp), reg(init))
```

## 四参考差异

- 四个参考在分支逻辑、类体阈值 `ContextType == 6`（`ctClass`）与操作码 `111`（`VM_SPDS`）上完全一致。
- 仅 `sizeof(tTJSVariant)` 步长不同：64 位架构为 `20`（`reg(-1)` 为 `-20` / `0xFFFFFFEC`），32 位架构为 `12`（`reg(-1)` 为 `-12`）。

## 根因与有意兼容偏离

通过 Wine 实机探针对比原始 Windows 引擎：
- **KiriKiri 2.24.2.893 / TJS2 2.4.13**（`TRUE REMEMBRANCE`、`送電塔のミメイ` 原配内核）：
  派生类声明 `var face;` 不会用 `void` 覆盖基类原生属性 `Layer.face`（`this.face` 仍指向 `Layer.face`）。
  因此 `face = dfProvince` 正确切换 `DrawFace = dfProvince`，`colorRect(0, 0, w, h, 0)` 只清空领域图而不改动主图像。
- **KiriKiri 2.30+ / 2.32 / KiriKiri Z / Kirikiroid2 1.3.9（TJS2 2.4.27+）**：
  `AddLocalVariable` 发射 `VM_SPDS`（`TJS_MEMBERENSURE | TJS_IGNOREPROP`），导致未初始化的 `var face;` 直接用 `void` 覆盖了继承自 `Layer` 的原生属性 `face`。
  此后 `face = dfProvince` 只修改了普通成员变量，`DrawFace` 停留在 `dfAddAlpha`，随后的 `colorRect(0, 0, w, h, 0)`（默认 `opa = 255`）触发 `FillColorOnAddAlpha(..., 255)`，将整张透明消息层填满不透明黑色 `0xFF000000`。

为了在不破坏 TJS2 2.4.27+ 类成员覆盖语义（包括纯 TJS 属性覆盖、带初值 `var x = val` 覆盖以及只读原生属性）且不改动字节码 ABI 的前提下兼容早期 KAG 3.2x 脚本：
- 在 `tTJSInterCodeContext::SetPropertyDirect` 执行 `VM_SPDS`（`flag == (TJS_MEMBERENSURE | TJS_IGNOREPROP)`）时，
  仅当满足全部以下条件：
  1. 当前上下文为类体初始化（`ContextType == ctClass`）；
  2. 目标为 `objthis`（`code[1] == TJS_TO_VM_REG_ADDR(-1)`）且写入值为未初始化寄存器 `%0`（`code[3] == 0`）；
  3. 目标对象上已存在同名成员，且该成员对象本身是可写的原生类属性（`tTJSNativeClassProperty` 且具备 setter）；
  跳过本次用 `void` 覆盖属性对象的写入，保留继承的原生类属性。
- 任何带初值的 `var x = expr;`、任何纯 TJS `property` 覆盖、任何只读原生属性、任何方法内 `&obj.prop = void` 均保持四参考与 TJS2 2.4.27+ 原有行为不变。
