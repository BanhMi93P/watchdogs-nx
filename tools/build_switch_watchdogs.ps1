# Watch Dogs (TU1) - Nintendo Switch Native deko3d NRO Build Script
param(
    [int]$Jobs = 10,
    [string]$BuildDir = 'app\out\switch',
    [switch]$Reconfigure
)

$ErrorActionPreference = 'Stop'
$tempDir = 'G:\!Project\!port\Watch Dogs\temp'
if (-not (Test-Path -LiteralPath $tempDir)) { New-Item -ItemType Directory -Force $tempDir | Out-Null }
$env:TEMP = $tempDir
$env:TMP  = $tempDir
$env:DEVKITPRO = 'C:/devkitPro'

$env:PATH = @(
    'C:\Users\Admin\AppData\Local\Programs\Python\Python311',
    'D:\Visual Studio\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin',
    'D:\Visual Studio\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja',
    'C:\devkitPro\devkitA64\bin',
    $env:PATH
) -join ';'

$root = Split-Path -Parent $PSScriptRoot
$bdir = Join-Path $root $BuildDir
$pyFwd = 'C:/Users/Admin/AppData/Local/Programs/Python/Python311/python.exe'
$toolchainFwd = ($root + '\tools\switch\cmake\switch-devkitA64.cmake') -replace '\\', '/'
$sdkFwd = ($root + '\sdk') -replace '\\', '/'

if ($Reconfigure -or -not (Test-Path -LiteralPath (Join-Path $bdir 'CMakeCache.txt'))) {
    Write-Host "[1/2] Configuring Switch native deko3d CMake build in $bdir..."
    & cmake -S (Join-Path $root 'app') -B $bdir -G Ninja `
        -DCMAKE_BUILD_TYPE=Release `
        "-DCMAKE_TOOLCHAIN_FILE=$toolchainFwd" `
        "-DREXSDK_DIR=$sdkFwd" `
        -DREXGLUE_SWITCH_NVK=OFF `
        -DREX_THREADING_HORIZON_WAITS=ON `
        -DBANJO_RENUT_RENDERER=ON `
        -DWATCHDOGS_RENUT_HOOKS=ON `
        -DKATAMARI_RENUT_HOOKS=OFF `
        -DBANJO_RENUT_RELEASE_SHADERS=ON `
        -DKATAMARI_BUILTIN_CONFIG=ON `
        -DBANJO_SWITCH_LTO=ON `
        -DBANJO_SWITCH_LTO_JOBS=8 `
        -DSSASR_NO_AB=ON `
        -DSSASR_NO_THREADSAFE_STATICS_MORE=ON `
        -DBANJO_SWITCH_RENUT_DEBUG_INFO=OFF `
        -DBANJO_GENERATED_NO_TRAPPING_MATH=ON `
        -DBLUR_NEAR_EXACT=ON `
        -DBLUR_CARD_VIEWS_ONLY=OFF `
        -DSASRT_HOT_LR_ELIDE=ON `
        "-DPYTHON_EXECUTABLE=$pyFwd" `
        "-DPython3_EXECUTABLE=$pyFwd"
    if ($LASTEXITCODE -ne 0) { throw "CMake configure failed ($LASTEXITCODE)" }
}

Write-Host "[2/2] Building Watch Dogs Switch NRO (-j $Jobs)..."
& cmake --build $bdir -j $Jobs
if ($LASTEXITCODE -ne 0) { throw "CMake build failed ($LASTEXITCODE)" }

Get-Item (Join-Path $bdir 'renut.nro'), (Join-Path $bdir 'renut'), (Join-Path $bdir 'renut.map'), (Join-Path $bdir 'renut.nacp') | Select-Object FullName, Length
