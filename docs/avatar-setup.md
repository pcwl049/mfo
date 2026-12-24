# 头像接入

插件清单里的路由分两类，头像需要的设置不同：

| 路由 | MFO 发出的 | 头像需要 |
| --- | --- | --- |
| `"osc": "/avatar/parameters/Xxx"` | 普通 OSC 参数 | Expression Parameters + Animator 里有同名参数 |
| `"face": "JawOpen"` / `face_input` | 原生面捕 `/tracking/face/v1`（102 字节 blob） | Avatar Descriptor 开启 Face Tracking 并映射 blendshape |

---

## 一、普通参数路由（`osc`）

```json
{ "state": "demo.intensity", "osc": "/avatar/parameters/Intensity" }
```

1. **Expression Parameters** 里加 `Intensity`，名字与地址最后一段完全一致（区分大小写）。
2. **类型按发出的值选**：
   - 滑块（`"control": "slider"`，可省略）发送 0–1 的 Float → 参数用 **Float**。
   - 开关（`"control": "toggle"`）发送 Bool → 参数用 **Bool**。
   - 单选（`"control": "select"`）发送选项配置的整数 → 参数用 **Int**。Animator 过渡使用选项的 `value`，例如 [清单示例](manifest.md#本地控件示例)中的 `2` 和 `5`。
   - `osc:` 输入原样转发外部值的类型（Bool / Int / Float），头像参数类型要对上，否则 VRChat 直接丢弃。
3. 需要别人看到效果就勾 **Synced**；只自己本地用可以不勾，省同步预算。
4. FX（或其他）Animator Controller 的 Parameters 里加同名同类型参数，再用它驱动 Blend Tree、过渡条件或 Motion Time。
5. 上传 / Build & Test 后，在 MFO「概览」的参数列表里能看到这个名字，就说明 VRChat 已经认出它。

> [!TIP]
> 改过参数后 VRChat 里没反应，先换一次头像；还不行就删掉 `%USERPROFILE%\AppData\LocalLow\VRChat\VRChat\OSC\usr_*\Avatars\` 下对应 `avtr_*.json`，让 VRChat 重新生成 OSC 配置。

## 二、面捕路由（`face` / `face_input`）

```json
{ "state": "mouth", "face": "JawOpen", "label": "张嘴" }
```

面捕走 VRChat 原生 OSC 面捕，不是 avatar 参数，**不需要也不应该**在 Expression Parameters 里建 `JawOpen`。

1. 选中头像 → **VRC Avatar Descriptor** → 展开 **Face Tracking** → **Enable**。
2. 勾选 **Use All Tracking Keys**。不勾的话 VRChat 认为头像不支持完整面捕，MFO 发的大部分通道都不生效。
3. **Add Mesh** 加入带表情 blendshape 的 Skinned Mesh Renderer（最多 16 个）。
4. 展开 **Blendshapes Sets** → **Auto-Fill Blendshapes**，再逐项检查：MFO 清单里用到的每个 `face` 键都要在这里对应一个 blendshape，可用 **Multiplier** 调幅度。
5. Build & Test。VRChat 会通过 `/avatar/avatarfullfacetracking` 报告 `true`，MFO 收到后才算这个头像支持面捕。

面捕数据由 VRChat 自带的面捕同步发给其他玩家，不占自定义同步参数预算。用 [`face_input`](manifest.md#外部面捕输入-face_input) 接外部面捕软件时，头像这边的设置完全一样。

### 开关类面捕（`"toggle": true`）

开关只会发 0 或 255（即 0.0 / 1.0）。除了直接映射 blendshape，也可以拿它当触发器：

1. **Parameter Behaviors** 新增一项，Target 选 **Forward to Animator**，名字比如 `FT_Tongue`。
2. Combine 选 **Max**，Input Tracking Keys 加对应键（如 `TongueOut`）。
3. Animator 里建同名 **Float** 参数，用 `FT_Tongue > 0.5` 做过渡条件。

转发出来的参数默认不同步，只有需要绕开面捕的有损同步时才在 Expression Parameters 里把它设为 Synced。

### 多个插件抢同一个通道

同一个面捕键被多个插件写入时，MFO 取 `priority` 最高的那个；头像端只会收到最终值。头像里多个 Blendshapes Set 映射到同一个 blendshape 时，VRChat 取最大值，不是相加。

## 排查

| 现象 | 先查 |
| --- | --- |
| 操作普通 OSC 控件后头像没反应 | 参数名大小写、类型是否与控件匹配、Animator 里有没有同名同类型参数 |
| 别人看不到效果 | Expression Parameters 里是否勾了 Synced |
| 面捕完全不动 | Face Tracking 是否 Enable、是否勾 Use All Tracking Keys、VRChat 的 OSC 是否开启 |
| 某个面捕键不动 | Blendshapes Set 里这个 Tracking Key 有没有映射到 blendshape、Multiplier 是否为 0 |
| 插件只对某些头像生效 | 清单里的 `avatar_ids` 是否包含当前头像 ID |

参考：[VRChat Face Tracking](https://creators.vrchat.com/avatars/face-tracking/) · [OSC Face Tracking 键顺序](https://creators.vrchat.com/avatars/face-tracking/osc/#tracking-key-order)
