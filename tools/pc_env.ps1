# Pure PowerShell environment setup for building Watch Dogs ReXGlue host tools & Windows PC build.
# Usage: . .\tools\pc_env.ps1

$ErrorActionPreference = 'Stop'

$wdTemp = 'G:\!Project\!port\Watch Dogs\temp'
if (-not (Test-Path -LiteralPath $wdTemp)) {
    New-Item -ItemType Directory -Path $wdTemp -Force | Out-Null
}
$env:TEMP = $wdTemp
$env:TMP  = $wdTemp

$vsDevShell = 'D:\Visual Studio\Common7\Tools\Launch-VsDevShell.ps1'
if (-not (Test-Path -LiteralPath $vsDevShell)) {
    throw "Missing Launch-VsDevShell.ps1 at $vsDevShell"
}
& $vsDevShell -Arch amd64 -SkipAutomaticLocation | Out-Null

$prependPaths = @(
    'C:\Program Files\Git\cmd',
    'D:\Visual Studio\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin',
    'D:\Visual Studio\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja',
    'C:\Users\Admin\AppData\Local\Programs\Python\Python311',
    'C:\Program Files\LLVM\bin'
)
$env:PATH = ($prependPaths -join ';') + ';' + $env:PATH

$repoRoot = Split-Path -Parent $PSScriptRoot
$env:REXGLUE_DUMP_IMAGE = Join-Path $repoRoot 'out\renut_image.bin'

$script:REX_CMAKE_COMPILERS = @(
    '-DCMAKE_C_COMPILER=C:/Program Files/LLVM/bin/clang.exe',
    '-DCMAKE_CXX_COMPILER=C:/Program Files/LLVM/bin/clang++.exe',
    '-DCMAKE_C_COMPILER_TARGET=x86_64-pc-windows-msvc',
    '-DCMAKE_CXX_COMPILER_TARGET=x86_64-pc-windows-msvc',
    '-DCMAKE_LINKER_TYPE=LLD',
    '-DCMAKE_RC_COMPILER=C:/Program Files/LLVM/bin/llvm-rc.exe',
    '-DCMAKE_AR=C:/Program Files/LLVM/bin/llvm-ar.exe',
    '-DCMAKE_C_FLAGS=-march=x86-64-v2',
    '-DCMAKE_CXX_FLAGS=-march=x86-64-v2',
    '-DPYTHON_EXECUTABLE=C:/Users/Admin/AppData/Local/Programs/Python/Python311/python.exe',
    '-DPython3_EXECUTABLE=C:/Users/Admin/AppData/Local/Programs/Python/Python311/python.exe'
)
