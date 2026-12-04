# VRChat OSC Host

Windows x64、C++23 的通用 VRChat OSC 宿主。桌面和控制台使用同一后端。发布包默认有零个模块，具体应用单独开发和分发。

## 启动

解压整个运行包。打开 `vrchat-osc-host.exe` 使用桌面界面，或运行 `vrchat-osc-backend.exe` 使用控制台。二者都是宿主入口，同一套端口只需启动一个。控制台显示实际 UDP 端口、OSCQuery HTTP 端口、发现状态和模块数量。Ctrl+C 正常退出。

宿主在启动时读取可执行文件旁 `modules/` 中的 UTF-8 JSON 清单，也可以显式指定外部目录：

```powershell
.\vrchat-osc-backend.exe --modules D:\OscModules
```

## 管理外部模块

`vrchat-osc-modules.exe` 与宿主放在同一目录，默认操作同一个 `modules/`，启停设置位于 `%LOCALAPPDATA%\VRChatOscHost\settings.json`。如果宿主使用自定义目录，管理命令也加上 `--modules D:\OscModules`。以下命令中的文件由模块作者提供，发布包保持空目录。

```powershell
.\vrchat-osc-modules.exe validate D:\Downloads\example.json
.\vrchat-osc-modules.exe install D:\Downloads\example.json
.\vrchat-osc-modules.exe list
.\vrchat-osc-modules.exe enable example
.\vrchat-osc-modules.exe update D:\Downloads\example-v2.json
.\vrchat-osc-modules.exe disable example
.\vrchat-osc-modules.exe remove example
```

- **查磁盘与查运行状态**。`list` 按磁盘文件列出 ID、启停状态、版本、路径和校验问题；`status HTTP端口` 查询正在运行的宿主，端口见控制台的 OSCQuery HTTP 一栏。返回 JSON，含当前清单代次、实际加载的版本、启用状态及逐文件诊断。程序也可在本机 GET `/?MODULES` 获取同一份只读快照。
- **安装与更新**。两种操作都会先验证临时副本，再提交到目录。安装遇到相同 ID 会失败。更新以 ID 定位原文件，保留文件名与用户启停设置。可选的 `version` 是非空显示字符串；当前不做远程下载、依赖求解或自动升级。移除只删除选定清单，用户启停偏好保留。
- **热加载与故障隔离**。Windows 文件变更通知驱动目录刷新，多次连续保存合并处理。安装、更新、启停、卸载都能在宿主运行中生效。坏文件独立报告；已加载模块的编辑无效时，当前进程继续沿用最后一次有效版本，修好后自动切换。冷启动时没有内存副本，错误文件会被跳过。重复 ID 会报告冲突。
- **路由交接**。改动绑定或卸载会释放旧模块占用的面捕通道、撤销它尚未发出的消息。普通新绑定能读取已有状态。目标为 `/avatar/parameters/*` 的路由必须等新的输入才会发送。未变更模块不会因其他模块更新而重发。OSCQuery 输入树与运行时目录一起刷新，HTTP/UDP 端口保持稳定。

## 模块接口

当前接口是声明式 JSON。宿主执行清单中的状态路由，外部应用以 OSC 消息传入输入。源码、脚本、播放器和 DLL 都不由清单启动。

以下示意清单可由模块作者保存到自己的模块目录：

```json
{
  "schema": 1,
  "id": "example",
  "name": "Example",
  "version": "1.0.0",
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

## 头像状态与玩家操作

宿主分别记录模块输入、发出的请求和 VRChat 最近回报的参数值。以 `/avatar/parameters/Coat` 为例，模块发出 `true` 后，实际值仍可能未知；玩家在轮盘里关闭衣服并回报 `false` 后，宿主记录 `false`，撤销发往同一参数的待发与待重试请求。相同的旧 OSC 输入、模块重新启用、清单热更新都不会自动把衣服打开。新的显式操作仍可改变该参数。

- 宿主在 OSCQuery 接收树中声明模块的头像参数目标。VRChat 的 UDP 参数消息提供反馈；查询头像树时也提取可读的标量 `VALUE`。HTTP 快照不触发路由；同一次查询期间收到的 UDP 值优先。未知值保持为 `null`。
- 可在清单顶层指定可选的 `"avatar_ids": ["avtr_…"]`，填写实际头像 ID。只有当前头像匹配时，已启用的模块才参与路由和面捕仲裁。省略该字段保留跨头像适用。切换和重新加载头像都会清除旧观察、队列及通道占用。
- 在控制台找到宿主的 OSCQuery HTTP 端口，访问 `http://127.0.0.1:端口/?AVATAR_STATE`，可查看头像 ID、当前适用且已启用的模块，以及模块关心的头像参数的最近观测值。接口最多每 100 毫秒合并一次普通值更新；路由和取消待发写入直接按收到的消息处理。
- 回报取决于头像的 OSC 输出配置。轮盘、Gesture 或 Animator 的改动只有体现在可读或可输出的参数上时才可见；OSC 参数消息不标明操作者。已交给 UDP 的数据包无法撤回。持续变化的新模块输入仍会按清单路由，请避免让两个来源持续控制同一参数。

自动发现模式下，已连接的头像切换后，宿主会暂停写入，直到新查询确认头像身份和目标端口。确认期间仍接收新头像的参数与面捕能力反馈；操作请在确认后重新发起。若服务从不暴露头像 ID，只能重新确认原有 HTTP/UDP 端点，无法凭未知身份推断端口已迁移。手动固定 UDP 模式沿用指定端口。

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

构建后端与模块管理器无需 Mokufu 或 OpenGL。运行程序无需 Python；如已安装 Python，CTest 额外执行管理器和真实宿主的端到端测试：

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
