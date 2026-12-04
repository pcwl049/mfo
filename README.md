# VRChat OSC Host

Windows x64、C++23 的通用 VRChat OSC 宿主。桌面和控制台使用同一后端。发布包默认有零个模块，具体应用单独开发和分发。

## 启动

解压整个运行包。打开 `vrchat-osc-host.exe` 使用桌面界面，或运行 `vrchat-osc-backend.exe` 使用控制台。二者都是宿主入口，同一套端口只需启动一个。控制台显示实际 UDP 端口、OSCQuery HTTP 端口、发现状态和模块数量。Ctrl+C 正常退出。

宿主在启动时读取可执行文件旁 `modules/` 中的 UTF-8 JSON 清单，也可以显式指定外部目录：

```powershell
.\vrchat-osc-backend.exe --modules D:\OscModules
```

模块的启用状态保存于 `%LOCALAPPDATA%\VRChatOscHost\settings.json`。删除程序目录不会删除该用户配置。调整清单内容后重新启动宿主。桌面界面可启停模块；控制台也读取相同的启用状态。

## 模块接口

当前接口是声明式 JSON。宿主执行清单中的状态路由，外部应用以 OSC 消息传入输入。源码、脚本、播放器和 DLL 都不由清单启动。

以下示意清单可由模块作者保存到自己的模块目录：

```json
{
  "schema": 1,
  "id": "example",
  "name": "Example",
  "enabled": true,
  "routes": [
    {"state": "osc:/example/value", "osc": "/avatar/parameters/Output"},
    {"state": "osc:/example/jaw", "face": "JawOpen", "priority": 10}
  ]
}
```

- 单条 OSC 输入以 `osc:<地址>` 发布到共享状态总线。支持 bool、int32、float32、string 和嵌套的即时输入 bundle。路由保留标量类型；相同状态值去重，直接回写来源地址的路由会抑制回声。
- Face 路由按官方语义键声明所有权。较高优先级获胜，同级按模块 ID 字典序。布尔映射到 0/255，整数接受 0–255，浮点接受 0–1。停用模块时，通道回退到下一个活跃来源；没有来源时回到零。
- 一个 UDP 传输实例负责收发，一个合成器按官方顺序发送 `/tracking/face/v1`，每帧一个 `,b`、102 字节有效载荷。头像通过 `/avatar/avatarfullfacetracking` 或 OSCQuery 确认能力后才发送。所有语义通道使用相同仲裁规则。切换头像会清理旧声明、状态、能力与待发队列。[VRChat Face Tracking 键表](https://creators.vrchat.com/avatars/face-tracking/osc/)

## 端口与发现

默认在本机 UDP 9001 接收，向本机 9000 发送。后台根据 Windows 监听端口表找到 VRChat.exe 的 OSCQuery 服务，读取 `/?HOST_INFO` 中的实际发送目的端口、头像 ID、面捕能力和参数树。查询失败后每两秒重试，成功后每十秒更新；头像切换会立即重新查询。旧查询结果按会话代次丢弃。固定接收端口被占用时，宿主按两秒间隔重新绑定。

宿主自身也提供只监听 `127.0.0.1` 的 OSCQuery HTTP 服务，在参数树声明头像事件和外部模块订阅的 OSC 地址。可选启动方式：

| 选项 | 用途 |
| --- | --- |
| `--listen 9101 --target 9100` | 固定本机收发端口，停止自动发现和多播公告。VRChat 输出需与接收端口匹配。 |
| `--query-port 端口` | 指定本机 VRChat 的 OSCQuery HTTP 端口，发送目的 UDP 端口从服务获知。 |
| `--advertise-mdns` | 允许在局域网公布 OSC/OSCQuery 服务名与端口；OSC 和 HTTP 数据仍限本机。未指定接收端口且 9001 被占用时可选择空闲端口并公告。 |

Windows 的回环接口可能接受 DNS-SD 注册而无法被其他进程浏览；固定端口模式不依赖多播。局域网模式的可见性还取决于 Windows 网卡和防火墙。[VRChat OSCQuery 指南](https://github.com/vrchat-community/osc/wiki/OSCQuery)

## MSVC 构建与测试

使用 Visual Studio 2022 17.14 或更新版本的 x64 Native Tools Command Prompt，安装 C++ 桌面开发、Windows SDK、Ninja 和 CMake 3.26+。首次配置会获取固定版本的 nlohmann/json。

只构建后端及测试，无需 Mokufu、OpenGL 或 Python：

```bat
cmake -S . -B build-core -G Ninja -DCMAKE_BUILD_TYPE=Release -DHOST_BUILD_UI=OFF
cmake --build build-core
ctest --test-dir build-core --output-on-failure
build-core\vrchat-osc-backend.exe
```

桌面构建额外指定 Mokufu 源码目录，已验证提交 `b11c1c47035af90b943d2c82ce71a42e944506cd`：

```bat
cmake -S . -B build-desktop -G Ninja -DCMAKE_BUILD_TYPE=Release -DMOKUFU_SOURCE_DIR=E:/Projects/IMGUI
cmake --build build-desktop
ctest --test-dir build-desktop --output-on-failure
```

`src/backend.*` 管理连接与头像会话，`runtime.*` 解释外部清单并路由状态，`protocol.*` 实现基础消息和整帧仲裁，`network.*` 与 `receiver_service.*` 提供 UDP 和 OSCQuery 双向接口。测试仅使用临时模块、独立本机端口和模拟头像。
