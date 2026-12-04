# VRChat OSC Host

Windows x64 桌面宿主，使用 C++23、MSVC 和 Mokufu。可从界面启停 JSON 模块、调节测试输入、查看当前头像及 OSCQuery 参数。模块共享状态总线，由宿主统一收发 UDP。

## 试用 MoeKoeOsc 插件

解压完整运行包，打开宿主。在 **MoeKoeMusic 歌词** 栏填写现有 `MoeKoeOsc` 目录（包含 `run.py`），选择演示或播放器模式，再打开 **启用歌词插件**。本机需要能从 PATH 启动 `python.exe`；插件直接读取现用脚本、字库和原有配置。源目录需保留在原来的 `Interface` 目录结构中。

- **演示**：勾选「使用内置演示歌词」。原程序生成测试歌词，无需播放器或在线歌词服务。要看到头像效果仍需开启 VRChat OSC，并穿戴对应头像。
- **播放歌曲**：关闭演示选项，启用插件，然后在 MoeKoeMusic 播放歌曲。WebSocket 模式使用 Python 的 websocket-client 包，并要求 MoeKoeMusic 的 API 模式设为始终开启。沿用原程序的 SMTC/窗口标题回退和歌词来源；需要调用酷狗歌词 API 时，使用原配置中的服务地址。切换模式或目录前先停用插件。
- **KTV V6**：宿主转发插件的 `Ktv/Probe`，收到 `Ktv/Protocol` 回复后原播放器驱动 V6 歌词牌。**体素字幕**沿用原程序的非 V6 路径，输出三个 VS 控制参数和字幕帧。宿主仅在头像确认支持 Face Tracking 时发送合成后的整帧。
- **通道共存**：`modules/moekoe.json` 的 `face_channels` 按官方名称声明 96 个通道，其余 94–99 六个索引留给其他模块。Hyperform 示例使用其中的 TongueSquish（94）演示仲裁，实际 Hyperform 映射仍需用目标头像验证。体素字幕使用这套头像自己的编码。请在装有对应解码器的头像上启用；普通全脸追踪头像也可能报告支持 102 键。
- 宿主进程持有面向 VRChat 的 UDP 端口；固定 Python 桥接器与宿主通过本机 TCP 交换事件。请先退出旧的独立 `launch.bat` 实例，避免抢占 9001 或重复发送。插件启动/退出、头像切换和宿主关闭由宿主管理。源目录路径与演示选项保存于本机用户配置。
- 当前支持与所指 MoeKoeOsc 版本的适配。新增普通模块可继续使用声明式 JSON。MoeKoe 的播放器适配器随宿主发行，清单仅能选择已实现的适配器。

## 运行

解压完整的 Windows 包并运行 `vrchat-osc-host.exe`。保留旁边的 `modules`、`themes`、`assets` 和 `licenses`。需要 x64 Microsoft Visual C++ 2015–2022 运行库及支持 OpenGL 的桌面环境。

1. 在 VRChat 中开启 OSC。默认 VRChat 接收端是 `127.0.0.1:9000`，宿主独占 `127.0.0.1:9001` 接收 VRChat 输出。如果已有程序占用该端口，请选择其他端口，并同步设置 VRChat 输出目的地。
2. 宿主启动时通过 Windows 监听端口表寻找本机 VRChat.exe 的 OSCQuery 服务，读取 `/?HOST_INFO` 的 UDP 端口和 `/avatar/parameters` 参数树。也可在界面填入实际 HTTP 端口后手动查询。宿主未发布 mDNS 接收服务；VRChat 的输出端口需与宿主匹配。
3. 将 `modules/generic.json` 中的 `HostDemo` 改为头像已有的可写 Float 参数，重启后拖动 Generic OSC 滑块。界面收发计数表示本机数据报，最终效果请在头像上确认。
4. Hyperform 示例默认关闭。`hyperform.demo → TongueSquish` 仅用于验证链路。使用启用 **Use All Tracking Keys** 的测试头像，核对它的 Animator 和表情占用，再修改清单中的键名和优先级。宿主与其他可独立发送整帧的程序之间没有跨进程仲裁。

可选启动参数示例（PowerShell）：

```powershell
.\vrchat-osc-host.exe --listen 9101 --target 9100 --modules D:\MyOscModules
```

指定 `--target` 后使用手动目的端口；点击查询按钮可重新使用 OSCQuery。模块启用状态写入 `%LOCALAPPDATA%\VRChatOscHost\settings.json`，清单改动在下次启动时加载。

## 编写模块

每个模块是目录下的一个 UTF-8 JSON 文件。清单指定唯一小写 ASCII ID、显示名、默认启用状态和路由；加载器仅解释已知字段。示例把 VRChat 输出的 Float 路由到另一个参数：

```json
{
  "schema": 1,
  "id": "mirror",
  "name": "Mirror input",
  "enabled": true,
  "routes": [
    {"state": "osc:/avatar/parameters/Input", "osc": "/avatar/parameters/Output"}
  ]
}
```

- 普通命名状态可通过界面写入 0–1 浮点值。入站单参数 OSC 消息以 `osc:<地址>` 发布到同一总线，支持 bool、int32、float32、string。泛用输出保留值类型。入站支持单条消息及嵌套 OSC bundle。MoeKoe 插件可转发协议允许的即时 bundle；宿主未实现定时调度。
- Face 路由形如 `{"state":"tracking.jaw","face":"JawOpen","priority":10}`。bool 映射为 0/255，整数接受 0–255，浮点接受 0–1 并四舍五入量化。每个键独立仲裁，较高优先级优先，同级取字典序较小的模块 ID。停用后交还给其他活跃来源，其余键补零。
- 宿主保留 `/tracking/face/v1`，按官方顺序封装一个 `,b`，102 字节有效数据加 OSC 对齐共 132 字节。普通路由仅在头像能力已确认且合成值变化后发送。体素字幕的活跃帧保留原播放器的重复发送节奏。切换头像会清空旧状态与发送队列。正常退出时，已发送过非中性帧的宿主会尝试发送中性帧。
- 102 个键各有固定表情语义，UDP 与远端头像同步不保证逐字节交付。[VRChat Face Tracking 协议与键表](https://creators.vrchat.com/avatars/face-tracking/osc/) · [VRChat OSCQuery 指南](https://github.com/vrchat-community/osc/wiki/OSCQuery)

## 从源码构建

安装 Visual Studio 2022 17.14 或兼容的较新 MSVC、Desktop development with C++、Windows SDK、CMake 3.26+ 和 Ninja。准备可读的 [Mokufu 仓库](https://github.com/pcwl049/mokufu)，本次使用提交 `b11c1c47035af90b943d2c82ce71a42e944506cd`。首次配置需要获取 nlohmann/json、GLFW 和 Dear ImGui，已有依赖缓存也可使用。宿主通过 CMake 引入 Mokufu，所有编译产物位于宿主自己的 build 目录。

在 **x64 Native Tools Command Prompt for VS 2022** 中，从本仓库根目录执行：

```bat
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DMOKUFU_SOURCE_DIR=E:/Projects/IMGUI
cmake --build build
ctest --test-dir build --output-on-failure
build\vrchat-osc-host.exe
```

也可用 Visual Studio 的“打开文件夹”打开本仓库，在 CMake 设置中指定 `MOKUFU_SOURCE_DIR`。用 Visual Studio 多配置生成器时，构建加 `--config Release`，测试加 `-C Release`。

## 源码与验证

| 文件 | 职责 |
| --- | --- |
| src/main.cpp | Mokufu 界面、后台 UDP 循环、查询和头像事件协调 |
| src/protocol.* | OSC 编解码、官方键表、每键仲裁与整帧编码 |
| src/runtime.* | JSON 校验、启停与配置、状态路由、头像能力门控 |
| src/network.* | 独占 UDP 传输、Windows 本机端点发现与 OSCQuery HTTP 客户端 |
| src/moekoe_process.* | 歌词插件进程、握手与双向事件传递 |
| plugins/moekoe/bridge.py | 复用现用播放器的配置、歌词源与 KTV/体素字幕输出 |
| modules/*.json | MoeKoeOsc、Generic OSC 与待验证的 Hyperform 映射 |
| tests/* | 字节级协议、模块与状态、真实 UDP/HTTP 回环和示例模块端到端测试 |

要运行实际歌词插件的端到端测试，在配置 CMake 前设置环境变量 `MOEKOE_SOURCE` 为包含 `run.py` 的现用目录；需安装 Python 并加到 PATH。测试启动桌面程序和演示子进程，使用临时配置和 UDP 端口模拟头像回复。桌面冒烟测试通过隐藏的 Mokufu 窗口实际渲染四帧。协议和回环测试可在没有运行 VRChat 的机器上执行。下一步在目标头像上验证 Generic 参数、切换头像的能力状态，以及 Hyperform 的输入键、渲染效果和通道占用。
