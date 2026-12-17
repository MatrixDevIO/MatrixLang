<#
    MatrixLang 构建脚本（Windows / MSVC）

    用法：
        .\build.ps1            构建解释器与测试
        .\build.ps1 -Clean     先清理 build 目录再构建
#>
param([switch]$Clean)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $MyInvocation.MyCommand.Path
$build = Join-Path $root 'build'

if ($Clean -and (Test-Path $build)) {
    Remove-Item -Path $build -Recurse -Force
}
New-Item -ItemType Directory -Force -Path $build | Out-Null

# ---- 定位 MSVC 环境（vcvars64.bat）----
$vcvars = $null
$candidates = @(
    "C:\Program Files\Microsoft Visual Studio\18\Enterprise\VC\Auxiliary\Build\vcvars64.bat",
    "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat",
    "C:\Program Files\Microsoft Visual Studio\2022\Professional\VC\Auxiliary\Build\vcvars64.bat",
    "C:\Program Files\Microsoft Visual Studio\2022\Enterprise\VC\Auxiliary\Build\vcvars64.bat"
)
foreach ($c in $candidates) {
    if (Test-Path $c) { $vcvars = $c; break }
}
if (-not $vcvars) {
    $found = Get-ChildItem -Path "C:\Program Files*\Microsoft Visual Studio" -Filter vcvars64.bat -Recurse -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($found) { $vcvars = $found.FullName }
}
if (-not $vcvars) {
    Write-Error "找不到 vcvars64.bat，请先安装 Visual Studio（含 C++ 桌面开发组件）。"
}

# ---- 载入 MSVC 环境变量 ----
$cmdLine = '"' + $vcvars + '" >nul && set'
foreach ($line in (& cmd.exe /c $cmdLine)) {
    if ($line -match '^([^=]+)=(.*)$') {
        Set-Item -Path ("Env:" + $matches[1]) -Value $matches[2] -ErrorAction SilentlyContinue
    }
}

$sources = @(
    "src\value.c", "src\lexer.c", "src\parser.c",
    "src\interp.c", "src\builtins.c", "src\module.c", "src\main.c"
)
$testSources = $sources | Where-Object { $_ -ne "src\main.c" }

Write-Host "==> 构建 mx.exe"
& cl.exe /nologo /utf-8 /std:c11 /W3 /O2 "/I$root\include" @($sources | ForEach-Object { Join-Path $root $_ }) "/Fe:$build\mx.exe" /link /SUBSYSTEM:CONSOLE
if ($LASTEXITCODE -ne 0) { Write-Error "构建 mx.exe 失败" }

Write-Host "==> 构建 mx-tests.exe"
& cl.exe /nologo /utf-8 /std:c11 /W3 /O2 "/I$root\include" @($testSources | ForEach-Object { Join-Path $root $_ }) (Join-Path $root "tests\test_mx.c") "/Fe:$build\mx-tests.exe" /link /SUBSYSTEM:CONSOLE
if ($LASTEXITCODE -ne 0) { Write-Error "构建 mx-tests.exe 失败" }

Write-Host "==> 构建完成：$build\mx.exe"
