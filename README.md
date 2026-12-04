<div align="center">

<img src="docs/assets/mfo-icon.png" width="84" height="84" alt="风弦 MFO" />

# 风弦 MFO

**Windows x64 的插件化 VRChat OSC 宿主**

[![Version](https://img.shields.io/badge/version-0.1.2-2CB8EB?style=flat-square&labelColor=18222F)](CMakeLists.txt)
[![Platform](https://img.shields.io/badge/Windows-x64-4FA8D8?style=flat-square&labelColor=18222F)](#从源码构建)
[![C++23](https://img.shields.io/badge/C%2B%2B-23-5699C4?style=flat-square&labelColor=18222F)](#从源码构建)
[![UI](https://img.shields.io/badge/UI-Mokufu-32BDF2?style=flat-square&labelColor=18222F)](#使用)

<br />

<img src="docs/assets/preview.png" width="880" alt="风弦 MFO 界面" />

</div>

---

多个 VRChat 头像扩展共用同一个 OSC 宿主进程。统一收发 UDP、自动发现 VRChat 连接、查看头像实时参数，插件通过 `modules/` 下的 JSON 清单热加载。

```mermaid
flowchart LR
    VRC[VRChat] <--> CORE[风弦 MFO]
    MOD[modules 插件清单] --> CORE
    CORE <--> UI[mfo.exe]
    CORE <--> CLI[mfo-backend.exe]
```

## 安装与更新

从 [GitHub Releases](https://github.com/pcwl049/mfo/releases/latest) 下载 Windows x64 安装程序（`MFO-Setup-版本号-x64.exe`），双击即可为当前用户安装，默认目录为 `E:\Program Files\MFO`。没有可用的 E 盘时优先选择其他非系统固定盘，已有安装升级时沿用原目录。安装后从开始菜单打开 **风弦 MFO**。卸载入口在 Windows 设置的「已安装的应用」中。

桌面版启动时在后台检查稳定版本，也可在「概览」手动检查。发现新版后，点击 **下载并安装**；程序核对 GitHub 发布资产的大小与 SHA-256，再打开安装程序进行升级。覆盖安装沿用原安装目录，保留用户配置和模块。

## 使用

| 程序 | 说明 |
| --- | --- |
| `mfo.exe` | 桌面主程序 |
| `mfo-backend.exe` | 无界面后台版 |
| `mfo-modules.exe` | 命令行插件管理 |

启动 `mfo.exe` 后，在「概览」点击 **导入插件** 加载 `.json` 清单，或将文件放入同级 `modules/` 目录后点击 **重新扫描**。顶栏可随时暂停或恢复全部输出。

## 插件清单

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

- 非 `osc:` 键会在插件页生成快捷滑块；`osc:` 键接收外部 OSC 输入。
- 指定 `"avatar_ids": ["avtr_..."]` 可将插件限定在特定头像生效。
- 面捕路由可用 `initial` 为首次操作设置 0–1 的初始值，`label` 指定控件名称；本地面捕路由设 `"toggle":true` 时用开关发送 0 或 255，初值只能是 0 或 1。模块可选 `face_refresh_hz`（1–30），让宿主在值不变时定期刷新整帧。开启模块后要有控制输入才会开始发送。

<details>
<summary>启动参数与命令行管理</summary>

```powershell
.\mfo.exe --modules D:\OscModules
.\mfo.exe --listen 9101 --target 9100
.\mfo.exe --query-port 54321

.\mfo-modules.exe install D:\Downloads\example.json
.\mfo-modules.exe update  D:\Downloads\example-v2.json
.\mfo-modules.exe remove  example
.\mfo-modules.exe list
```

</details>

<details id="从源码构建">
<summary>从源码构建（Windows x64 / MSVC / Ninja）</summary>

```bat
:: 桌面版（指定 Mokufu 源码目录）
cmake -S . -B build-desktop -G Ninja -DCMAKE_BUILD_TYPE=Release -DMOKUFU_SOURCE_DIR=E:/Projects/IMGUI
cmake --build build-desktop
ctest --test-dir build-desktop --output-on-failure

:: 打包 Windows 安装程序（PowerShell；需要 Inno Setup 6.5+）
powershell -NoProfile -File installer\build.ps1 -ReleaseDir build-desktop -CompilerPath "E:\Tools\InnoSetup6\ISCC.exe"

:: 仅后端与 CLI
cmake -S . -B build-core -G Ninja -DCMAKE_BUILD_TYPE=Release -DHOST_BUILD_UI=OFF
cmake --build build-core
ctest --test-dir build-core --output-on-failure
```
