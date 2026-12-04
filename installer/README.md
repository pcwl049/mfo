# MFO Windows x64 安装包

在仓库根目录运行下面的命令。Release 目录应包含同一次构建生成的三个程序、主题、字体和许可文件。脚本从根 CMakeLists.txt 读取版本，输出 MFO-Setup-<版本>-x64.exe。

```powershell
.\installer\build.ps1 -ReleaseDir .\build-release -CompilerPath 'E:\Tools\InnoSetup6\ISCC.exe' -OutputDir .\out\installer
```

需要 Inno Setup 6.5 或更高的 6.x 版本。脚本优先使用 Release 目录中已有的 x64 VC 运行库，或通过 vswhere 找到已安装 MSVC 的 x64 CRT。构建机也可用 `-VCRedistDir` 指定微软提供的 `Microsoft.VC*.CRT` 目录。打包过程无需联网。

首次安装优先选择 `E:\Program Files\MFO`；E 盘不适用时按盘符顺序选择其他非 C、非系统固定盘。没有可用数据盘时需手动选择安装目录，在当前用户的开始菜单和「已安装的应用」中注册为「风弦 MFO」，可选创建桌面快捷方式。安装包携带应用本地 VC 运行库。字体和 Lucide 许可随素材分发，Dear ImGui、GLFW、nlohmann/json、glad 和安装器许可在 `licenses` 中。

安装器只创建空的 `modules` 目录。升级沿用原安装目录和用户的快捷方式选择，保留模块及 `%LOCALAPPDATA%\MFO` 中的用户配置；卸载保留用户添加的模块和配置。更新程序可运行安装包并传入 `/UPDATE`。已有安装成功更新后会启动一次 MFO，便携版用户第一次安装时会看到正常的安装向导。需要关闭运行中的文件时使用 Windows Restart Manager。无人值守测试使用 `/NOAPPSTART`。

## 用独立身份验收

在一次性 Windows x64 桌面或 Windows Sandbox 内执行安装和卸载。先用 `-IsolatedTest` 编译出带 `-TEST` 后缀的安装包。该构建使用独立的卸载键 `HKCU\Software\Microsoft\Windows\CurrentVersion\Uninstall\MFO.pcwl049.InstallerTest_is1`，两个快捷方式重定向到安装目录的 `test-shortcuts` 中。发布版的卸载键为 `MFO.pcwl049.Desktop_is1`。

```powershell
.\installer\build.ps1 -ReleaseDir .\build-release -CompilerPath 'E:\Tools\InnoSetup6\ISCC.exe' -OutputDir .\out\installer -IsolatedTest
```

在测试桌面使用 64 位 PowerShell，将 `$setup` 指向本次构建的测试版。脚本同时验证安装、覆盖升级、快捷方式、卸载登记和外部模块保留。

```powershell
$setup = (Resolve-Path '.\MFO-Setup-0.1.0-x64-TEST.exe').Path
$caseDir = Join-Path $env:TEMP ('mfo-install-' + [guid]::NewGuid())
$appDir = Join-Path $caseDir 'MFO'
$arp = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\MFO.pcwl049.InstallerTest_is1'
if (Test-Path $arp) { throw '测试身份已存在，请使用新的测试桌面。' }
New-Item -ItemType Directory $caseDir | Out-Null

function Invoke-Setup([string]$exe, [string[]]$arguments) {
    $p = Start-Process -FilePath $exe -ArgumentList $arguments -Wait -PassThru
    if ($p.ExitCode -ne 0) { throw "Installer exit code $($p.ExitCode)" }
}
$flags = @('/VERYSILENT','/SUPPRESSMSGBOXES','/NORESTART','/NOAPPSTART')
Invoke-Setup $setup ($flags + @('/TASKS=desktopicon',('/DIR="' + $appDir + '"')))
if (!(Test-Path $arp)) { throw '测试卸载登记缺失' }
foreach ($file in 'mfo.exe','mfo-backend.exe','mfo-modules.exe','msvcp140.dll','vcruntime140_1.dll',
                  'test-shortcuts\Start Menu\MFO Installer Test.lnk','test-shortcuts\Desktop\MFO Installer Test.lnk') {
    if (!(Test-Path -LiteralPath (Join-Path $appDir $file))) { throw "缺少 $file" }
}
$fixture = Join-Path $appDir 'modules\user-test.json'
Set-Content -LiteralPath $fixture -Value '{"schema":1,"id":"test","name":"Test","routes":[]}'
Invoke-Setup $setup ($flags + '/UPDATE')
if (!(Test-Path -LiteralPath $fixture)) { throw '升级丢失模块' }
Invoke-Setup (Join-Path $appDir 'unins000.exe') @('/VERYSILENT','/SUPPRESSMSGBOXES','/NORESTART')
if ((Test-Path $arp) -or (Test-Path (Join-Path $appDir 'mfo.exe'))) { throw '卸载未完成' }
if (!(Test-Path -LiteralPath $fixture)) { throw '卸载删除了用户模块' }
```

测试交互式便携版首次安装，可从全新测试桌面运行带 `/UPDATE` 的安装包；测试升级后的自动启动时，请去掉 `/NOAPPSTART`。打包脚本只生成安装程序。
