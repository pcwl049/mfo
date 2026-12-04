<div align="center">

<img src="docs/assets/mfo-icon.png" width="88" height="88" alt="风弦 MFO" />

# 风弦 MFO

**Windows x64 · C++23 模块化 VRChat OSC 桌面宿主与共享运行时**

[![Version](https://img.shields.io/badge/version-0.4.2-2CB8EB?style=flat-square&labelColor=18222F)](CMakeLists.txt)
[![Platform](https://img.shields.io/badge/platform-Windows%20x64-4FA8D8?style=flat-square&labelColor=18222F)](#从源码构建与测试)
[![Standard](https://img.shields.io/badge/C%2B%2B-23%20%2F%20MSVC-5699C4?style=flat-square&labelColor=18222F)](#从源码构建与测试)
[![UI](https://img.shields.io/badge/UI-Mokufu%20%2F%20OpenGL-32BDF2?style=flat-square&labelColor=18222F)](#桌面界面)
[![Protocol](https://img.shields.io/badge/protocol-OSC%20%26%20OSCQuery-2A82B2?style=flat-square&labelColor=18222F)](#端口oscquery-与启动参数)

[核心特性](#核心特性) · [桌面界面](#桌面界面) · [快速开始](#快速开始) · [编写插件清单](#编写插件清单) · [端口与诊断](#端口oscquery-与启动参数) · [从源码构建](#从源码构建与测试)

<br />

<img src="docs/assets/preview.png" width="900" alt="风弦 MFO 桌面界面预览" />

</div>

---

**风弦 MFO** 将 VRChat 的独占 UDP 收发、OSCQuery 端点自动发现、头像参数状态追踪与 102 键 Face Tracking 仲裁收拢到一个共享宿主进程中。桌面界面（`mfo.exe`）与无界面控制台（`mfo-backend.exe`）共用同一后端，外部功能以声明式 JSON 插件清单热加载，发布包默认保持零内置插件。

## 架构概览

```mermaid
flowchart LR
    VRC["VRChat\n(UDP + OSCQuery HTTP)"] <-->|"9001 接收 / 自动发现目的端口"| CORE["风弦 MFO 核心运行时\nUDP · OSCQuery · 状态总线 · 102 键 FaceMux"]
    EXT["外部 OSC 应用 / 控制器"] -->|"入站 OSC 消息 & Bundle"| CORE
    JSON["modules/*.json\n声明式插件清单（热监听）"] -->|"隔离重载 & 原子更新"| CORE
    CORE <--> UI["mfo.exe\nMokufu 桌面宿主"]
    CORE <--> CLI["mfo-backend.exe\n控制台宿主"]
    MGR["mfo-modules.exe\n清单管理 CLI"] -.->|"PathWriteLock 原子落盘"| JSON
```

## 核心特性

| 维度 | 能力说明 |
| --- | --- |
| **统一宿主与共享总线** | 单进程独占 UDP 收发与 102 键 `/tracking/face/v1` 合成器，8ms 独立后台 I/O 线程在窗口最小化时持续运行。 |
| **声明式插件热加载** | 监听 `modules/` 目录变更，运行中导入、更新、启停、移除即刻生效；坏清单单文件隔离，更新出错自动保留上一版有效配置。 |
| **尊重玩家手操与安全切换** | 记录 VRChat 回报的实际参数值，玩家在轮盘改动后自动撤销冲突待发写入；切头像先挂起输出，确认新头像与端点后再恢复，并与用户手动「暂停输出」完全独立。 |
| **原生高分屏桌面体验** | Per-Monitor DPI V2 清晰渲染、低疲劳冷灰岩 × 淡蓝青主题、关闭位置与多屏工作区记忆、基于弹簧物理的交互动效（遵守 Reduced Motion）。 |

## 桌面界面

`mfo.exe` 将常用操作与底层排错清晰分层，分为四个视图：

- **概览**：集中呈现 VRChat 连接态、当前头像与面捕能力、顶栏一键**暂停输出**，以及插件的**导入**、**重新扫描**、**打开目录**与快捷开关。
- **插件详情**：自动为可写状态键生成快捷滑块；展开「高级详情」即可核对路由映射、102 键 Face 通道分布，并进行**更新清单**或二次确认**移除插件**。
- **我的头像**：展示当前头像 ID、面捕就绪状态、可筛选参数表与**实时观测值**，点击即可复制路径。
- **连接与调试**：查看 UDP 收发速率、手动查询/重绑端点、一键复制本机 `/?MODULES` 与 `/?AVATAR_STATE` 诊断地址，以及带高亮变化的实时 OSC 状态总线与清单错误报告。

> [!NOTE]
> 桌面端内置的「导入插件 / 更新清单 / 移除插件」与命令行 `mfo-modules.exe` 共享 `src/module_store.*` 原子落盘引擎，全程加跨进程写锁并先验证临时副本再替换。

## 快速开始

解压完整运行包后，按需启动**桌面版**或**控制台版**之一（二者共享同一套端口，无需同时启动）：

| 可执行文件 | 定位 | 典型场景 |
| --- | --- | --- |
| `mfo.exe` | 桌面宿主界面 | 日常游玩、可视化管理插件与查看实时头像参数 |
| `mfo-backend.exe` | 控制台宿主 | 轻量驻留、脚本拉起或无头环境（`Ctrl+C` 正常退出） |
| `mfo-modules.exe` | 插件管理 CLI | 自动化校验、安装、更新、启停、移除或查询运行中宿主状态 |

默认加载同级 `modules/` 目录，配置保存于 `%LOCALAPPDATA%\MFO\settings.json`（兼容读取旧版 `VRChatOscHost` 配置目录），窗口几何单独保存于 `%LOCALAPPDATA%\MFO\ui-window.json`。

```powershell
# 指定外部插件目录启动
.\mfo.exe --modules D:\OscModules
.\mfo-backend.exe --modules D:\OscModules
```

<details>
<summary>展开查看 <code>mfo-modules.exe</code> 命令行清单管理示例</summary>

```powershell
.\mfo-modules.exe validate D:\Downloads\example.json   # 仅校验清单语法与路由
.\mfo-modules.exe install  D:\Downloads\example.json   # 校验并原子安装到 modules/
.\mfo-modules.exe list                                 # 列出磁盘清单与校验诊断
.\mfo-modules.exe enable   example                     # 启用指定插件
.\mfo-modules.exe disable  example                     # 停用指定插件
.\mfo-modules.exe update   D:\Downloads\example-v2.json
.\mfo-modules.exe remove   example
.\mfo-modules.exe status   <本机OSCQuery端口>          # 查询运行中宿主的 /?MODULES 快照
```

自定义插件目录时，在子命令前附加 `--modules D:\OscModules`。

</details>

## 编写插件清单

每个插件是一个 UTF-8 JSON 文件（`schema: 1`）。宿主仅解释声明式状态路由，不通过清单启动外部脚本、播放器或 DLL。

```json
{
  "schema": 1,
  "id": "example",
  "name": "示例控制",
  "version": "1.0.0",
  "description": "将外部 OSC 或快捷滑块路由到头像参数与面捕通道。",
  "enabled": true,
  "avatar_ids": ["avtr_00000000-0000-0000-0000-000000000000"],
  "routes": [
    { "state": "demo.intensity", "osc": "/avatar/parameters/Intensity" },
    { "state": "osc:/example/value", "osc": "/avatar/parameters/Output" },
    { "state": "osc:/example/jaw", "face": "JawOpen", "priority": 10 }
  ]
}
```

- **共享状态总线**：入站单参数 OSC（`bool` / `int32` / `float32` / `string` 及嵌套即时 bundle）以 `osc:<地址>` 进入总线；非 `osc:` 键在桌面端自动生成快捷调节滑块。路由自动去重并抑制直接回声。
- **头像作用域**：省略 `avatar_ids` 为全头像通用；填写后仅在当前头像匹配时参与路由与面捕仲裁。
- **Face Tracking 仲裁**：遵循[官方 102 键表](https://creators.vrchat.com/avatars/face-tracking/osc/)每键独立仲裁（高优先级优先，同级按模块 ID 字典序），仅在头像确认支持面捕后输出 `/tracking/face/v1`（102 字节 `,b`）；停用或移除自动交还通道并归零。

## 端口、OSCQuery 与启动参数

- 默认本机 UDP `9001` 接收、向 `9000` 发送；自动查找本机 `VRChat.exe` 的 OSCQuery 服务，读取目的 UDP 端口、头像 ID、面捕能力与参数树（失败每 2 秒重试，正常每 10 秒更新，切头像立即重查）。
- 宿主在 `127.0.0.1` 提供只读 OSCQuery HTTP 服务，并暴露以下诊断接口：
  - `GET /?MODULES` — 当前清单代次、已加载模块版本/启停状态与逐文件诊断 JSON。
  - `GET /?AVATAR_STATE` — 当前头像 ID、生效模块及关注参数的最近观测值（普通值按 100ms 合并）。

| 启动选项 | 说明 |
| --- | --- |
| `--modules <目录>` | 指定外部插件清单目录 |
| `--listen <端口> --target <端口>` | 固定本机收发端口，停止自动发现与多播公告 |
| `--query-port <端口>` | 手动指定本机 VRChat OSCQuery HTTP 端口 |
| `--advertise-mdns` | 允许在局域网公告 OSC/OSCQuery 服务名（实际数据仍限本机环回） |
| `--smoke` | 隐藏窗口执行 4 帧 OpenGL 冒烟自检（不读写用户窗口位置） |

> [!IMPORTANT]
> 自动发现模式下切换头像时，宿主会先挂起写入直到新查询确认头像身份与目标端口，避免把旧状态写入切换中的头像；确认期间仍照常接收新头像的参数与面捕能力回报。

## 从源码构建与测试

依赖环境：Windows x64、Visual Studio 2022（17.14+，C++ 桌面开发 + Windows SDK）、CMake 3.26+、Ninja。首次配置自动获取固定版本的 `nlohmann/json`。

在 **x64 Native Tools Command Prompt for VS 2022** 中运行：

```bat
:: 完整桌面版（需指定 Mokufu 源码目录，已验证提交 b11c1c47035af90b943d2c82ce71a42e944506cd）
cmake -S . -B build-desktop -G Ninja -DCMAKE_BUILD_TYPE=Release -DMOKUFU_SOURCE_DIR=E:/Projects/IMGUI
cmake --build build-desktop
ctest --test-dir build-desktop --output-on-failure
```

<details>
<summary>仅构建无界面后端与 CLI（无需 Mokufu / OpenGL）</summary>

```bat
cmake -S . -B build-core -G Ninja -DCMAKE_BUILD_TYPE=Release -DHOST_BUILD_UI=OFF
cmake --build build-core
ctest --test-dir build-core --output-on-failure
```

若本机已安装 Python 3，CTest 会额外运行 `module_manager` 与 `live_management` 端到端测试。

</details>

<details>
<summary>项目代码结构</summary>

| 路径 | 职责 |
| --- | --- |
| `src/main.cpp` | 桌面入口、PMv2 DPI 初始化、8ms 后台 I/O 线程与窗口位置协调 |
| `src/ui.*` | 桌面四页界面、弹簧微动效、平滑提示与插件管理交互 |
| `src/backdrop.*` / `themes/glacier_cyan.json` | 零绿调冷灰岩淡蓝青主题与外置 OpenGL 玻璃背景 |
| `src/window_state.*` | 窗口位置与最大化态持久化及多显示器工作区钳制 |
| `src/backend.*` / `src/backend_main.cpp` | 统一会话循环、自动发现、头像切换与控制台入口 |
| `src/runtime.*` / `src/protocol.*` | 清单校验、热加载隔离、状态路由、手操反馈与 102 键面捕仲裁 |
| `src/module_store.*` / `src/module_manager.cpp` | 桌面端与 CLI 共用的原子安装、更新与移除引擎 |
| `src/network.*` / `src/receiver_*` / `src/catalog_watcher.*` | 独占 UDP、OSCQuery 双向服务、mDNS 与目录变更监听 |
| `resources/*` | Windows 应用图标与版本资源 |
| `tests/*` | 协议、运行时、热加载、头像状态、端到端与桌面 GL 冒烟测试 |

</details>
