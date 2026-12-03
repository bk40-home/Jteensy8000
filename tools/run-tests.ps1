# =============================================================================
# run-tests.ps1 - run the host test suite ("make test") on Windows
# =============================================================================
# The Makefile needs three things on PATH:
#   * mingw32-make + g++  : WinLibs GCC (what built build\jt8000_tests.exe)
#   * sh, mkdir           : a Unix shell (Git for Windows / GitHub Desktop's
#                           bundled git / MSYS2), because the recipes use
#                           "mkdir -p" and "./build/..."
# This script finds both, puts them on PATH for this run only, and runs the
# suite.  The folders it found are remembered in build\toolchain.txt (build\ is
# git-ignored), so only the first run searches.  Delete that file to search
# again (e.g. after updating WinLibs).
#
# Usage (VS Code: Terminal > Run Task > "JT: host tests ..."):
#   powershell -ExecutionPolicy Bypass -File tools\run-tests.ps1
#   powershell -ExecutionPolicy Bypass -File tools\run-tests.ps1 -Filter "*patch_store*"
#     -Filter runs only the test FILES matching the pattern (doctest -sf),
#     after building everything.
# =============================================================================
param([string]$Filter = "")

$ErrorActionPreference = "Stop"
$repo = Split-Path -Parent $PSScriptRoot
Set-Location $repo

# The first folder (wildcards allowed) that holds $file, or $null.
function Find-Dir([string[]]$candidates, [string]$file) {
    foreach ($c in $candidates) {
        foreach ($d in @(Get-Item -Path $c -ErrorAction SilentlyContinue)) {
            if (Test-Path (Join-Path $d.FullName $file)) { return $d.FullName }
        }
    }
    return $null
}

$cache = Join-Path $repo "build\toolchain.txt"
$gccDir = $null; $shDir = $null
if (Test-Path $cache) {
    $lines = Get-Content $cache
    if ($lines.Count -ge 2 -and (Test-Path (Join-Path $lines[0] "mingw32-make.exe")) -and
        (Test-Path (Join-Path $lines[1] "sh.exe"))) {
        $gccDir = $lines[0]; $shDir = $lines[1]
    }
}

if (-not $gccDir) {
    # 1. On PATH already?
    $onPath = Get-Command mingw32-make.exe -ErrorAction SilentlyContinue
    if ($onPath) { $gccDir = Split-Path -Parent $onPath.Source }
}
if (-not $gccDir) {
    # 2. The usual WinLibs / MinGW places.
    $gccDir = Find-Dir @(
        "C:\mingw64\bin", "C:\winlibs*\mingw64\bin", "C:\tools\mingw64\bin",
        "C:\Program Files\mingw64\bin", "C:\Program Files\winlibs*\mingw64\bin",
        "$env:LOCALAPPDATA\Microsoft\WinGet\Packages\BrechtSanders.WinLibs*\mingw64\bin",
        "$env:USERPROFILE\mingw64\bin", "$env:USERPROFILE\winlibs*\mingw64\bin",
        "$env:USERPROFILE\Downloads\winlibs*\mingw64\bin",
        "$env:USERPROFILE\Documents\winlibs*\mingw64\bin",
        "C:\msys64\ucrt64\bin", "C:\msys64\mingw64\bin") "mingw32-make.exe"
}
if (-not $gccDir) {
    # 3. Last resort: search every fixed drive, home folder first (a few
    #    minutes, once; the result is remembered).  A winget install sits 10
    #    folders deep (Users\you\AppData\Local\Microsoft\WinGet\Packages\...).
    $roots = @($env:USERPROFILE) + @(Get-PSDrive -PSProvider FileSystem |
             Where-Object { $_.Free -ne $null } | ForEach-Object { $_.Root })
    foreach ($root in $roots) {
        Write-Host "Searching $root for mingw32-make.exe (first run only)..."
        $hit = Get-ChildItem -Path $root -Filter "mingw32-make.exe" -Recurse -Depth 14 `
                   -ErrorAction SilentlyContinue | Select-Object -First 1
        if ($hit) { $gccDir = $hit.DirectoryName; break }
    }
}
if (-not $gccDir) {
    Write-Host ""
    Write-Host "WinLibs GCC (mingw32-make.exe) is not on this computer."
    Write-Host "Install it once with:   winget install BrechtSanders.WinLibs.POSIX.UCRT"
    Write-Host "then close and reopen VS Code and run the task again."
    exit 1
}

$shDir = Find-Dir @(
    "C:\Program Files\Git\usr\bin", "C:\Program Files (x86)\Git\usr\bin",
    "$env:LOCALAPPDATA\Programs\Git\usr\bin",
    "$env:LOCALAPPDATA\GitHubDesktop\app-*\resources\app\git\usr\bin",
    "C:\msys64\usr\bin") "sh.exe"
if (-not $shDir) {
    Write-Host ""
    Write-Host "No Unix shell (sh.exe) found for the Makefile."
    Write-Host "Install it once with:   winget install Git.Git"
    Write-Host "then close and reopen VS Code and run the task again."
    exit 1
}

New-Item -ItemType Directory -Force -Path (Join-Path $repo "build") | Out-Null
Set-Content -Path $cache -Value @($gccDir, $shDir)
Write-Host "Compiler: $gccDir"
Write-Host "Shell:    $shDir"

# For this run only: the compiler first, then the shell's tools.
$env:PATH = "$gccDir;$shDir;$env:PATH"

# MinGW's <math.h> only defines M_PI with _USE_MATH_DEFINES (glibc defines it
# by default), and several tests use M_PI.  Defined here, for the Windows
# runner only, so no source file changes.  CXX on the command line also beats
# any CXX environment variable the machine may have.
$cxx = "CXX=g++ -D_USE_MATH_DEFINES"
$jobs = [Math]::Max(1, [int]$env:NUMBER_OF_PROCESSORS)
if ($Filter -eq "") {
    & mingw32-make "-j$jobs" $cxx test
} else {
    & mingw32-make "-j$jobs" $cxx build/jt8000_tests
    if ($LASTEXITCODE -eq 0) { & ".\build\jt8000_tests.exe" "-sf=$Filter" }
}
exit $LASTEXITCODE
