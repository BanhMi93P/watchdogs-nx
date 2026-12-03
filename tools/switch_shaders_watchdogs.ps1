# Watch Dogs (TU1) - Nintendo Switch deko3d Shader Pipeline
param(
    [int]$Jobs = 10,
    [int]$UamTimeout = 120,
    [switch]$SkipSpirv,
    [switch]$SkipDeko3dShaders
)

$ErrorActionPreference = 'Stop'
$tempDir = 'G:\!Project\!port\Watch Dogs\temp'
if (-not (Test-Path -LiteralPath $tempDir)) { New-Item -ItemType Directory -Force $tempDir | Out-Null }
$env:TEMP = $tempDir
$env:TMP  = $tempDir

$root = Split-Path -Parent $PSScriptRoot
$py   = 'C:\Users\Admin\AppData\Local\Programs\Python\Python311\python.exe'
$exe  = Join-Path $root 'app\out\pc\xenos_recomp\build\XenosRecomp\XenosRecomp.exe'
$common = Join-Path $root 'app\thirdparty\reblue-XenosRecomp\XenosRecomp\shader_common.h'
$dump = Join-Path $root 'out\renut_shader_dump'
$work = Join-Path $root 'out\deko3d_shaders'
$pkg  = Join-Path $root 'app\out\renut_switch'
$rel  = Join-Path $root 'app\out\renut_switch_release'
$early = Join-Path $work 'early_alpha_hlsl'
$spirv = Join-Path $work 'spirv'

if (-not (Test-Path -LiteralPath $exe)) { throw "Missing XenosRecomp.exe at $exe" }

$ErrorActionPreference = 'Continue'

if (-not $SkipSpirv) {
    foreach ($d in @($early, $spirv)) {
        if (Test-Path -LiteralPath $d) { Remove-Item -Recurse -Force $d }
        New-Item -ItemType Directory -Force $d | Out-Null
    }
    Write-Host "[1/6] XenosRecomp early-alpha HLSL dump..."
    $env:BANJO_HLSL_DUMP_ONLY = '1'
    & $exe $dump (Join-Path $work 'early_alpha_pass1.cpp') $common $early
    if ($LASTEXITCODE -ne 0) { throw "XenosRecomp early-alpha dump failed ($LASTEXITCODE)" }
    Remove-Item Env:\BANJO_HLSL_DUMP_ONLY -ErrorAction SilentlyContinue

    Write-Host "[2/6] Running renut_early_alpha.py..."
    & $py (Join-Path $root 'tools\renut_early_alpha.py') $early
    if ($LASTEXITCODE -ne 0) { throw "renut_early_alpha.py failed ($LASTEXITCODE)" }

    $hashFile = Join-Path $root 'tools\watchdogs_no_fallthrough_hashes.txt'
    if (Test-Path -LiteralPath $hashFile) {
        & $py (Join-Path $root 'tools\pgr3_no_fallthrough.py') $early --hash-file $hashFile
        if ($LASTEXITCODE -ne 0) { throw "pgr3_no_fallthrough.py failed ($LASTEXITCODE)" }
    }

    Write-Host "[3/6] Generating deko3d SPIR-V (13,964 shaders)..."
    $env:BANJO_HLSL_OVERRIDE = $early
    $env:BANJO_DEKO3D_SPIRV_DIR = $spirv
    & $exe $dump (Join-Path $work 'shader_cache_deko3d.cpp') $common
    if ($LASTEXITCODE -ne 0) { throw "XenosRecomp deko3d SPIR-V failed ($LASTEXITCODE)" }
    Remove-Item Env:\BANJO_HLSL_OVERRIDE -ErrorAction SilentlyContinue
    Remove-Item Env:\BANJO_DEKO3D_SPIRV_DIR -ErrorAction SilentlyContinue
}

Push-Location $root
try {
    if (-not $SkipDeko3dShaders) {
        Write-Host "[4/6] Translating SPIR-V -> deko3d GLSL + uam check..."
        & $py tools\deko3d_shaders.py --spirv $spirv --out $work --jobs $Jobs --uam-timeout $UamTimeout
        if ($LASTEXITCODE -ne 0) { throw "deko3d_shaders.py failed ($LASTEXITCODE)" }
    }

    Write-Host "[5/6] Optimizing GLSL and building Switch shader packages..."
    & $py tools\deko3d_glsl_opt.py --in (Join-Path $work 'glsl') --out (Join-Path $work 'glsl_opt') --jobs $Jobs
    if ($LASTEXITCODE -ne 0) { throw "deko3d_glsl_opt.py failed ($LASTEXITCODE)" }

    & $py tools\deko3d_shader_package.py --glsl (Join-Path $work 'glsl_opt') --out $pkg
    if ($LASTEXITCODE -ne 0) { throw "deko3d_shader_package.py failed ($LASTEXITCODE)" }

    & $py tools\renut_switch_shader_cache.py --pc app\out\pc
    if ($LASTEXITCODE -ne 0) { throw "renut_switch_shader_cache.py failed ($LASTEXITCODE)" }

    & $py tools\renut_release_shaders.py --glsl (Join-Path $work 'glsl_opt') --cache (Join-Path $pkg 'shader_cache_switch.cpp') --out $rel
    if ($LASTEXITCODE -ne 0) { throw "renut_release_shaders.py failed ($LASTEXITCODE)" }

    Write-Host "[6/6] Precompiling Maxwell DKSH cache (deko3d_shaders.bin + .idx)..."
    & $py tools\deko3d_variant_cache.py --list app\out\pc\pipeline_list.bin --generic --glsl (Join-Path $work 'glsl_opt') --out (Join-Path $work 'deko3d_shaders.bin') --jobs $Jobs
    if ($LASTEXITCODE -ne 0) { throw "deko3d_variant_cache.py failed ($LASTEXITCODE)" }

    & $py tools\make_dksh_idx.py (Join-Path $work 'deko3d_shaders.bin')
    if ($LASTEXITCODE -ne 0) { throw "make_dksh_idx.py failed ($LASTEXITCODE)" }
} finally {
    Pop-Location
}

Write-Host "Switch shaders ready:"
Get-Item (Join-Path $rel 'shader_cache_switch.cpp'), (Join-Path $rel 'sd\deko3d_glsl.bin'), (Join-Path $work 'deko3d_shaders.bin'), (Join-Path $work 'deko3d_shaders.bin.idx') | Select-Object FullName, Length
