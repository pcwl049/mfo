# Build with PowerShell 5.1+ on Windows. No elevation or network access is needed.
[CmdletBinding()]
param(
    [Parameter(Mandatory)] [string] $ReleaseDir,
    [string] $CompilerPath,
    [string] $OutputDir = (Join-Path $PSScriptRoot '../out/installer'),
    [string] $VCRedistDir,
    [switch] $IsolatedTest
)
$ErrorActionPreference = 'Stop'

function Get-CompilerPath {
    if ($CompilerPath) { return (Get-Item -LiteralPath $CompilerPath).FullName }
    $found = Get-Command ISCC.exe -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($found) { return $found.Source }
    foreach ($dir in "$env:LOCALAPPDATA\Programs\Inno Setup 6", "${env:ProgramFiles(x86)}\Inno Setup 6") {
        $candidate = Join-Path $dir 'ISCC.exe'
        if (Test-Path -LiteralPath $candidate -PathType Leaf) { return $candidate }
    }
    throw 'Inno Setup 6.5+ is required. Supply -CompilerPath pointing to ISCC.exe.'
}

function Test-CrtFolder([string] $Dir) {
    if (-not $Dir) { return $false }
    foreach ($name in 'msvcp140.dll','vcruntime140.dll','vcruntime140_1.dll','msvcp140_atomic_wait.dll') {
        if (-not (Test-Path -LiteralPath (Join-Path $Dir $name) -PathType Leaf)) { return $false }
    }
    # Reject an accidentally staged x86/ARM64 redistributable.
    $file = [IO.File]::OpenRead((Join-Path $Dir 'msvcp140.dll'))
    $reader = [IO.BinaryReader]::new($file)
    try {
        $file.Position = 0x3c
        $file.Position = $reader.ReadInt32()
        return $reader.ReadUInt32() -eq 0x4550 -and $reader.ReadUInt16() -eq 0x8664
    } finally { $reader.Dispose() }
}

function Get-CrtFolder([string] $Release) {
    if ($VCRedistDir) {
        $dir = (Get-Item -LiteralPath $VCRedistDir).FullName
        if (-not (Test-CrtFolder $dir)) { throw "Incomplete or non-x64 VC runtime: $dir" }
        return $dir
    }
    if (Test-CrtFolder $Release) { return $Release }
    $vswhere = Join-Path "${env:ProgramFiles(x86)}" 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (Test-Path -LiteralPath $vswhere) {
        $installs = & $vswhere -all -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
        $candidates = foreach ($installation in $installs) {
            $redists = Join-Path $installation 'VC\Redist\MSVC'
            if (-not (Test-Path -LiteralPath $redists)) { continue }
            foreach ($versionDir in (Get-ChildItem -LiteralPath $redists -Directory)) {
                if ($versionDir.Name -notmatch '^\d+\.\d+\.\d+(\.\d+)?$') { continue }
                $x64 = Join-Path $versionDir.FullName 'x64'
                if (-not (Test-Path -LiteralPath $x64)) { continue }
                foreach ($crt in (Get-ChildItem -LiteralPath $x64 -Directory -Filter 'Microsoft.VC*.CRT')) {
                    if (Test-CrtFolder $crt.FullName) {
                        [pscustomobject]@{ Version = [version]$versionDir.Name; Dir = $crt.FullName }
                    }
                }
            }
        }
        $newest = $candidates | Sort-Object Version -Descending | Select-Object -First 1
        if ($newest) { return $newest.Dir }
    }
    throw 'Supply -VCRedistDir with the x64 Microsoft.VC*.CRT folder from the MSVC redistributable.'
}

$release = (Get-Item -LiteralPath $ReleaseDir).FullName
foreach ($required in 'mfo.exe','mfo-backend.exe','mfo-modules.exe','themes/glacier_cyan.json',
                      'assets/Inter-Regular.ttf','assets/LXGWWenKai-GB.ttf','assets/LXGWWenKai-Regular.ttf','assets/Inter-LICENSE.txt','assets/LXGWWenKai-OFL.txt',
                      'assets/lucide/LICENSE.txt','licenses/AndroidLiquidGlassView-LICENSE.txt') {
    if (-not (Test-Path -LiteralPath (Join-Path $release $required) -PathType Leaf)) {
        throw "Missing release file: $required"
    }
}
$cmake = Get-Content -LiteralPath (Join-Path $PSScriptRoot '../CMakeLists.txt') -Raw
$versionMatch = [regex]::Match($cmake,'(?im)^\s*project\s*\(\s*MFO\s+VERSION\s+(\d+\.\d+\.\d+)\b')
if (-not $versionMatch.Success) { throw 'Cannot find the MFO project version in CMakeLists.txt.' }
$version = $versionMatch.Groups[1].Value
$compiler = Get-CompilerPath
$crtDir = Get-CrtFolder $release
$output = [IO.Directory]::CreateDirectory($ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($OutputDir)).FullName
$arguments = @("/DAppVersion=$version","/DReleaseDir=$release","/DRedistDir=$crtDir","/O$output")
if ($IsolatedTest) { $arguments += '/DIsolatedTest=1' }
& $compiler @arguments (Join-Path $PSScriptRoot 'mfo.iss')
if ($LASTEXITCODE -ne 0) { throw "Inno Setup compiler failed ($LASTEXITCODE)." }
$suffix = if ($IsolatedTest) { '-TEST' } else { '' }
(Get-Item -LiteralPath (Join-Path $output "MFO-Setup-$version-x64$suffix.exe")).FullName
