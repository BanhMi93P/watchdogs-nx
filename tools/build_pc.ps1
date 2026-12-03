# Configure + build Watch Dogs (watchdogs-nx) for Windows (PC Vulkan) using pc_env.ps1.
# Usage: powershell -NoProfile -ExecutionPolicy Bypass -File tools\build_pc.ps1 [extra cmake --build args]
$ErrorActionPreference = 'Stop'

. (Join-Path $PSScriptRoot 'pc_env.ps1')

$root = Split-Path -Parent $PSScriptRoot
$buildDir = if ($env:BUILD_DIR) { $env:BUILD_DIR } else { Join-Path $root 'app\out\pc' }
$sdkDir = if ($env:REXSDK_DIR) { $env:REXSDK_DIR } else { Join-Path $root 'sdk' }

if (-not (Test-Path -LiteralPath (Join-Path $root 'app\generated\rexglue.cmake'))) {
    throw "Missing app\generated\rexglue.cmake; run tools\codegen.ps1 and tools\post_codegen.py first."
}

$cacheFile = Join-Path $buildDir 'CMakeCache.txt'
if (-not (Test-Path -LiteralPath $cacheFile)) {
    & cmake -S (Join-Path $root 'app') -B $buildDir -G Ninja `
        -DCMAKE_BUILD_TYPE=Release `
        @script:REX_CMAKE_COMPILERS `
        -DREXGLUE_ENABLE_TRACY=OFF `
        -DREXGLUE_USE_D3D12=ON `
        -DREXGLUE_USE_VULKAN=ON `
        "-DREXSDK_DIR=$sdkDir" `
        -DBANJO_RENUT_RENDERER=ON `
        -DWATCHDOGS_RENUT_HOOKS=ON `
        -DKATAMARI_RENUT_HOOKS=OFF
    if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
}

& cmake --build $buildDir -j 14 @args
exit $LASTEXITCODE
