<#
    MatrixLang build script (Windows / MSVC)

    Usage:
        .\build.ps1             build interpreter and tests
        .\build.ps1 -Clean      clean build directory first

    This script locates the MSVC toolchain and Windows SDK directly, without
    invoking vcvars64.bat (which relies on reg.exe and can be blocked in
    sandboxed environments).
#>
param([switch]$Clean)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $MyInvocation.MyCommand.Path
$build = Join-Path $root 'build'

if ($Clean -and (Test-Path $build)) {
    Remove-Item -Path $build -Recurse -Force
}
New-Item -ItemType Directory -Force -Path $build | Out-Null

# ---- Locate cl.exe (VC Tools MSVC, Hostx64/x64) ----
$cl = $null
foreach ($base in @(
    "D:\Program Files\Microsoft Visual Studio",
    "C:\Program Files\Microsoft Visual Studio",
    "C:\Program Files (x86)\Microsoft Visual Studio")) {
    if (-not (Test-Path $base)) { continue }
    $candidates = Get-ChildItem -Path $base -Filter cl.exe -Recurse -ErrorAction SilentlyContinue |
        Where-Object { $_.FullName -match '\\VC\\Tools\\MSVC\\' -and $_.FullName -match '\\bin\\Hostx64\\x64\\cl.exe$' }
    if ($candidates) { $cl = $candidates | Select-Object -First 1; break }
}
if (-not $cl) { Write-Error "cl.exe not found. Install Visual Studio with C++ desktop workload." }

$clDir = $cl.Directory.FullName
# MSVC root is three levels up from bin/Hostx64/x64
$msvcRoot = Split-Path -Parent (Split-Path -Parent (Split-Path -Parent $clDir))
$msvcInclude = Join-Path $msvcRoot 'include'
$msvcLib = Join-Path $msvcRoot 'lib\x64'

# ---- Locate Windows SDK (highest installed version) ----
$sdkRoot = $null
foreach ($base in @(
    "C:\Program Files (x86)\Windows Kits\10",
    "C:\Program Files\Windows Kits\10",
    "D:\Program Files (x86)\Windows Kits\10",
    "D:\Program Files\Windows Kits\10")) {
    if (Test-Path (Join-Path $base 'Include')) { $sdkRoot = $base; break }
}
if (-not $sdkRoot) { Write-Error "Windows SDK 10 not found." }

$sdkIncBase = Join-Path $sdkRoot 'Include'
$sdkLibBase = Join-Path $sdkRoot 'Lib'
$sdkVer = (Get-ChildItem -Path $sdkIncBase -Directory -ErrorAction SilentlyContinue |
    Sort-Object Name -Descending | Select-Object -First 1).Name
if (-not $sdkVer) { Write-Error "No Windows SDK include version found." }

$env:INCLUDE = (@($msvcInclude,
    (Join-Path $sdkIncBase "$sdkVer\um"),
    (Join-Path $sdkIncBase "$sdkVer\ucrt"),
    (Join-Path $sdkIncBase "$sdkVer\shared"),
    (Join-Path $sdkIncBase "$sdkVer\winrt")) -join ';')
$env:LIB = (@($msvcLib,
    (Join-Path $sdkLibBase "$sdkVer\ucrt\x64"),
    (Join-Path $sdkLibBase "$sdkVer\um\x64")) -join ';')

$inc = "/I$root\include"
$sources = @(
    "src\value.c", "src\lexer.c", "src\parser.c",
    "src\interp.c", "src\builtins.c", "src\module.c",
    "src\syswin.c", "src\main.c"
)
$testSources = $sources | Where-Object { $_ -ne "src\main.c" }
$srcPaths = @($sources | ForEach-Object { Join-Path $root $_ })
$testSrcPaths = @($testSources | ForEach-Object { Join-Path $root $_ })

Write-Host "==> Building mx.exe with $($cl.Name)"
& $cl.FullName /nologo /utf-8 /std:c11 /W3 /O2 $inc @srcPaths "/Fe:$build\mx.exe" /link /SUBSYSTEM:CONSOLE
if ($LASTEXITCODE -ne 0) { Write-Error "Failed to build mx.exe" }

Write-Host "==> Building mx-tests.exe"
& $cl.FullName /nologo /utf-8 /std:c11 /W3 /O2 $inc @testSrcPaths (Join-Path $root "tests\test_mx.c") "/Fe:$build\mx-tests.exe" /link /SUBSYSTEM:CONSOLE
if ($LASTEXITCODE -ne 0) { Write-Error "Failed to build mx-tests.exe" }

Write-Host "==> Build done: $build\mx.exe"
