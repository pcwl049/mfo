<div align="center">

<img src="docs/assets/mfo-icon.png" width="84" height="84" alt="风弦 MFO" />

# 风弦 MFO

**VRChat 插件化 OSC 桌面宿主——让多个头像扩展共用一个连接，不抢端口、不打架**

[![Version](https://img.shields.io/badge/version-0.4.2-2CB8EB?style=flat-square&labelColor=18222F)](CMakeLists.txt)
[![Platform](https://img.shields.io/badge/Windows-x64-4FA8D8?style=flat-square&labelColor=18222F)](#从源码构建)
[![C++23](https://img.shields.io/badge/C%2B%2B-23-5699C4?style=flat-square&labelColor=18222F)](#从源码构建)
[![UI](https://img.shields.io/badge/UI-Mokufu-32BDF2?style=flat-square&labelColor=18222F)](#快速开始)

<br />

<img src="docs/assets/preview.png" width="880" alt="风弦 MFO 桌面界面" />

</div>

---

## 为什么用风弦 MFO

- **多插件共存**：把表情、动作、面捕等扩展统一放在 `modules/` 里管理，直接从界面导入、更新、启停或卸载，改动自动生效。
- **不和轮盘打架**：你在游戏里手动改了衣服或表情，程序会尊重你的操作；顶栏随时可以一键**暂停输出**。
- **自动连接 VRChat**：无需反复填端口，自动识别当前头像、面捕能力和实时参数值，点一下就能复制参数路径。
- **省心耐看**：支持高分屏清晰显示、自动记住关闭时的窗口位置，最小化到后台依然持续收发。

```mermaid
flowchart LR
    VRC[VRChat] <--> CORE[风弦 MFO 核心]
    MOD[插件清单] --> CORE
    CORE <--> UI[桌面界面 mfo.exe]
    CORE <--> CLI[后台控制台 mfo-backend.exe]
```

## 快速开始

解压后直接运行 `mfo.exe` 即可（也可运行无界面的 `mfo-backend.exe`，二者只需开一个）：

| 程序 | 用途 |
| --- | --- |
| `mfo.exe` | 桌面主程序，提供概览、插件控制、我的头像与连接诊断 |
| `mfo-backend.exe` | 无界面后台版，适合常驻或脚本启动 |
| `mfo-modules.exe` | 命令行插件管理工具（`install` / `update` / `remove` / `list`） |

在界面「概览」点 **导入插件** 选择 `.json` 清单，或直接把文件放进程序旁的 `modules/` 目录后点 **重新扫描**。

## 插件清单示例

```json
{
  "schema": 1,
  "id": "example",
  "name": "示例控制",
  "version": "1.0.0",
  "description": "通过滑块或外部 OSC 控制头像参数与面捕。",
  "enabled": true,
  "routes": [
    { "state": "demo.intensity", "osc": "/avatar/parameters/Intensity" },
    { "state": "osc:/example/jaw", "face": "JawOpen", "priority": 10 }
  ]
}
```

- 普通键（如 `demo.intensity`）会自动在插件页生成快捷滑块；`osc:` 开头的键接收外部应用发来的消息。
- 需要限定特定头像时，加一行 `"avatar_ids": ["avtr_..."]` 即可。

<details>
<summary>常用启动参数与命令行管理</summary>

```powershell
# 指定插件目录或固定端口
.\mfo.exe --modules D:\OscModules
.\mfo.exe --listen 9101 --target 9100
.\mfo.exe --query-port 54321

# 命令行管理插件
.\mfo-modules.exe install D:\Downloads\example.json
.\mfo-modules.exe update  D:\Downloads\example-v2.json
.\mfo-modules.exe remove  example
.\mfo-modules.exe list
```

</details>

<details id="从源码构建">
<summary>从源码构建（Windows x64 / MSVC / Ninja）</summary>

在 **x64 Native Tools Command Prompt for VS 2022** 中执行：

```bat
:: 桌面完整版（需提供 Mokufu 源码路径）
cmake -S . -B build-desktop -G Ninja -DCMAKE_BUILD_TYPE=Release -DMOKUFU_SOURCE_DIR=E:/Projects/IMGUI
cmake --build build-desktop
ctest --test-dir build-desktop --output-on-failure

:: 仅后端与命令行工具
cmake -S . -B build-core -G Ninja -DCMAKE_BUILD_TYPE=Release -DHOST_BUILD_UI=OFF
cmake --build build-core
ctest --test-dir build-core --output-on-failure
```

</details>
