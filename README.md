<div align="center">

<img src="docs/assets/mfo-icon.png" width="84" height="84" alt="风弦 MFO" />

# 风弦 MFO

Windows x64 的 VRChat OSC 宿主

[![Version](https://img.shields.io/badge/version-0.1.6-2CB8EB?style=flat-square&labelColor=18222F)](https://github.com/pcwl049/mfo/releases/latest)
[![Platform](https://img.shields.io/badge/Windows-x64-4FA8D8?style=flat-square&labelColor=18222F)](#下载)

<br />

<img src="docs/assets/preview.png" width="880" alt="风弦 MFO 0.1.6 概览：深青玻璃界面、插件列表与当前头像" />

</div>

---

多个头像 OSC 功能共用一个进程收发。插件是 `modules/` 目录下的 JSON 文件，可以输出头像参数和 VRChat 原生面捕。

## 下载

到 [Releases](https://github.com/pcwl049/mfo/releases/latest) 下载 `MFO-Setup-版本号-x64.exe`，双击安装，然后从开始菜单打开 **风弦 MFO**。

更新在「概览」里检查和安装，配置与插件会保留。

## 使用

1. VRChat 里启用 OSC。
2. 打开 MFO，在「概览」点 **导入插件** 选择 `.json` 文件，或放进 `modules/` 后点 **重新扫描**。
3. 在插件页启用插件。

## 文档

- [插件清单](docs/manifest.md)：字段说明，包括外部面捕输入 `face_input`
- [头像接入](docs/avatar-setup.md)：头像需要的参数和面捕设置

<details>
<summary>命令行与启动参数</summary>

安装目录里还有两个程序：`mfo-backend.exe` 是无界面版本，`mfo-modules.exe` 用来在命令行管理插件。

```powershell
.\mfo.exe --modules D:\OscModules       # 指定插件目录
.\mfo.exe --listen 9101 --target 9100   # 手动指定端口
.\mfo.exe --query-port 54321

.\mfo-modules.exe install D:\Downloads\example.json
.\mfo-modules.exe update  D:\Downloads\example-v2.json
.\mfo-modules.exe remove  example
.\mfo-modules.exe list
```

</details>

<details>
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

</details>
