# 插件清单

一个插件就是一个 `.json` 文件。在「概览」点 **导入插件**，加载成功后会打开插件详情，可以在这里启用插件。也可以把文件放进 `modules/` 目录，再点 **重新扫描**。手动编辑清单后也可用重新扫描加载改动。

## 最小例子

```json
{
  "schema": 1,
  "id": "example",
  "name": "示例控制",
  "version": "1.0.0",
  "description": "控制头像参数与面捕通道",
  "enabled": true,
  "routes": [
    { "state": "demo.intensity", "osc": "/avatar/parameters/Intensity" },
    { "state": "osc:/example/jaw", "face": "JawOpen", "priority": 10 }
  ]
}
```

## 顶层字段

| 字段 | 必填 | 说明 |
| --- | --- | --- |
| `schema` | 是 | 固定为 `1` |
| `id` | 是 | 唯一标识，只能用小写字母、数字、`.`、`_`、`-` |
| `name` | 是 | 显示名称 |
| `version` | | 版本号，显示在插件页 |
| `description` | | 插件说明 |
| `enabled` | | 首次加载时是否启用，默认 `false`；之后以用户在界面里的开关为准 |
| `routes` | 是 | 路由数组，见下文；用 `face_input` 时可以为空数组 |
| `avatar_ids` | | `["avtr_..."]`，只在这些头像上生效；不写则对所有头像生效 |
| `face_refresh_hz` | | 1–30，值不变时也按这个频率重发整帧面捕；需要有面捕路由或 `face_input` |
| `face_input` | | 接收外部面捕软件的数据，见下文；不能和 `face` 路由混用 |

## 路由

每条路由把一个 **输入**（`state`）接到一个 **输出**（`osc` 或 `face`，二选一）。

### 输入 `state`

- 普通名字（如 `demo.intensity`）：由插件页上的本地控件输入，默认是 0–1 的滑块。
- `osc:` 开头（如 `osc:/example/jaw`）：接收外部程序发给 MFO 的 OSC 消息，值原样往下传。

### 输出到头像参数 `osc`

```json
{ "state": "demo.intensity", "osc": "/avatar/parameters/Intensity", "label": "强度" }
```

| 字段 | 说明 |
| --- | --- |
| `osc` | 目标 OSC 地址，通常是 `/avatar/parameters/参数名` |
| `label` | 界面上显示的名字，不写则用参数名 |
| `control` | 本地控件类型。默认 `slider`，发送 0–1 的 Float。也可用 `toggle` 发送 Bool，或用 `select` 发送所选项的 Int |
| `options` | `select` 必填，填写非空的 `[{ "label": "蓝", "value": 2 }]` 数组。选项名和值各自唯一，值必须是有符号 32 位整数 |
| `visible_when` | 可选。用 `{ "state": "coat", "equals": true }` 引用同插件的另一个本地普通 OSC 控件 |

头像里要有同名参数才会生效，见 [头像接入](avatar-setup.md#一普通参数路由osc)。

#### 本地控件示例

```json
{
  "schema": 1,
  "id": "wardrobe",
  "name": "服装控制",
  "enabled": true,
  "routes": [
    {
      "state": "coat",
      "osc": "/avatar/parameters/Coat",
      "label": "外套",
      "control": "toggle"
    },
    {
      "state": "coat.color",
      "osc": "/avatar/parameters/CoatColor",
      "label": "外套颜色",
      "control": "select",
      "options": [
        { "label": "蓝", "value": 2 },
        { "label": "红", "value": 5 }
      ],
      "visible_when": { "state": "coat", "equals": true }
    },
    {
      "state": "coat.intensity",
      "osc": "/avatar/parameters/CoatIntensity",
      "label": "外套效果强度",
      "control": "slider"
    }
  ]
}
```

`equals` 必须匹配被引用控件的类型。开关用布尔值，滑块用 0–1 的数字，单选用已配置的选项值。条件不能引用自身或形成循环。示例中外套开启时显示颜色选项，外套关闭或状态未知时隐藏颜色选项。

操作控件会更新界面并提交要发送的值。头像参数控件会标出「待发送」或「已发送」，收到有效回报后显示回报值。切换头像后，在收到回报或再次操作前显示「等待回报」。回报的类型或值无效时，会提示「类型不匹配」「值超出范围」或「未知选项」。其他本地控件尚无值时显示「未设置」。仅收到回报或条件改变时不会发送控件值。

`control`、`options` 和 `visible_when` 仅用于本地普通 OSC 路由。已有清单省略 `control` 时仍使用 Float 滑块。面捕开关继续用 `"toggle": true`。

当前头像上已启用的路由有多条写入同一个 OSC 地址，或不同插件共享本地 `state` 时，界面会提示涉及的插件和控件。

同一插件的多条普通 OSC 路由可以共享本地 `state`，条件是 `control` 类型、`options` 和 `visible_when` 一致。普通 OSC 路由和面捕路由共享 `state` 时，普通路由须沿用旧写法，省略 `control` 和 `visible_when`。

当前头像上启用的不同插件共享本地 `state`，且其中有普通路由声明了 `control` 或 `visible_when` 时，普通 OSC 路由只会转发类型和选项均适用的值。例如 Bool 开关的值不会转发给同名 Float 滑块。

### 输出到面捕通道 `face`

```json
{ "state": "mouth", "face": "JawOpen", "label": "张嘴", "initial": 0, "priority": 10 }
```

| 字段 | 说明 |
| --- | --- |
| `face` | Unified Expressions 键名，完整列表见 [VRChat 文档](https://creators.vrchat.com/avatars/face-tracking/osc/#tracking-key-order)；同一插件内不能重复 |
| `priority` | -100000–100000，默认 `0`；多个插件写同一通道时取最高的 |
| `initial` | 0–1，插件第一次发送面捕时这个通道的起始值 |
| `label` | 界面上显示的名字 |
| `toggle` | `true` 时显示为开关，只发 0 或 255；只能用于本地输入，`initial` 只能是 0 或 1 |

输入值可以是 0–1 的浮点、0–255 的整数或布尔。插件开启后要有一次控制输入才开始发送。

## 外部面捕输入 `face_input`

在指定端口接收其他软件发出的 `/tracking/face/v1` 面捕帧，和其他插件按优先级合并后转发给 VRChat。

```json
{
  "schema": 1,
  "id": "my-tracker",
  "name": "面捕软件",
  "enabled": true,
  "routes": [],
  "face_input": {
    "listen_port": 9200,
    "channels": "all",
    "priority": 0,
    "timeout_ms": 500
  }
}
```

| 字段 | 必填 | 说明 |
| --- | --- | --- |
| `listen_port` | 是 | 1–65535。把面捕软件的 OSC 输出端口改成这个；不能和 MFO 自己的收发端口相同，多个插件也不能共用 |
| `channels` | 是 | `"all"` 或键名数组（如 `["JawOpen", "TongueOut"]`），只接管列出的通道 |
| `priority` | | 默认 `0`，规则同 `face` 路由 |
| `timeout_ms` | | 50–5000，默认 `500`；超过这么久没收到新帧就释放通道，交给其他插件 |

只有当前头像支持原生面捕（`/avatar/avatarfullfacetracking` 为 `true`）且没暂停输出时才会转发。端口冲突或被占用会显示在「概览」的插件问题里。

> [!TIP]
> 想让手动滑块盖过面捕软件：另写一个插件，用 `face` 路由写同一个键，`priority` 设得比 `face_input` 高。
