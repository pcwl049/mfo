# 插件清单

一个插件就是一个 `.json` 文件，放进 `modules/` 目录或在「概览」点 **导入插件**。改动保存后点 **重新扫描** 即可生效，不用重启。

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

- 普通名字（如 `demo.intensity`）：插件页自动生成一个 0–1 的滑块。
- `osc:` 开头（如 `osc:/example/jaw`）：接收外部程序发给 MFO 的 OSC 消息，值原样往下传。

### 输出到头像参数 `osc`

```json
{ "state": "demo.intensity", "osc": "/avatar/parameters/Intensity", "label": "强度" }
```

| 字段 | 说明 |
| --- | --- |
| `osc` | 目标 OSC 地址，通常是 `/avatar/parameters/参数名` |
| `label` | 界面上显示的名字，不写则用参数名 |

头像里要有同名参数才会生效，见 [头像接入](avatar-setup.md#一普通参数路由osc)。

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
