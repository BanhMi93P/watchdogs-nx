# Watch Dogs (TU1) - Package Nintendo Switch SD Card Release & ZIP
param(
    [string]$BuildDir = 'app\out\switch',
    [string]$OutRoot  = 'G:\!Project\!port\Watch Dogs\output',
    [switch]$Zip
)

$ErrorActionPreference = 'Stop'
$tempDir = 'G:\!Project\!port\Watch Dogs\temp'
if (-not (Test-Path -LiteralPath $tempDir)) { New-Item -ItemType Directory -Force $tempDir | Out-Null }
$env:TEMP = $tempDir
$env:TMP  = $tempDir

$gFreeGB = (Get-PSDrive G).Free / 1GB
if ($gFreeGB -lt 3) { throw ("G: has only {0:N2} GB free; refusing to package." -f $gFreeGB) }

$root  = Split-Path -Parent $PSScriptRoot
$bdir  = Join-Path $root $BuildDir
$py    = 'C:\Users\Admin\AppData\Local\Programs\Python\Python311\python.exe'

$nro      = Join-Path $bdir 'renut.nro'
$elf      = Join-Path $bdir 'renut'
$map      = Join-Path $bdir 'renut.map'
$glslBin  = Join-Path $root 'app\out\renut_switch_release\sd\deko3d_glsl.bin'
$dkshBin  = Join-Path $root 'out\deko3d_shaders\deko3d_shaders_f13708735.bin'
$dkshIdx  = Join-Path $root 'out\deko3d_shaders\deko3d_shaders_f13708735.bin.idx'
$tomlSrc  = Join-Path $root 'app\watchdogs_switch.toml'

foreach ($f in @($nro, $elf, $map, $glslBin, $dkshBin, $dkshIdx, $tomlSrc)) {
    if (-not (Test-Path -LiteralPath $f)) { throw "Missing required artifact: $f" }
}

$sdDir  = Join-Path $OutRoot 'watchdogs-nx'
$symDir = Join-Path $sdDir 'symbols'
foreach ($d in @($sdDir, $symDir, (Join-Path $sdDir 'game'), (Join-Path $sdDir 'Update'), (Join-Path $sdDir 'dlc'))) {
    New-Item -ItemType Directory -Force $d | Out-Null
}

Copy-Item $nro     (Join-Path $sdDir 'watchdogs_nx.nro') -Force
Copy-Item $tomlSrc (Join-Path $sdDir 'watchdogs_nx.toml') -Force
Copy-Item $tomlSrc (Join-Path $sdDir 'renut_play.toml') -Force
Copy-Item $glslBin (Join-Path $sdDir 'deko3d_glsl.bin') -Force
Remove-Item (Join-Path $sdDir 'deko3d_shaders.bin'), (Join-Path $sdDir 'deko3d_shaders.bin.idx') -ErrorAction SilentlyContinue
Copy-Item $dkshBin (Join-Path $sdDir 'deko3d_shaders_f13708735.bin') -Force
Copy-Item $dkshIdx (Join-Path $sdDir 'deko3d_shaders_f13708735.bin.idx') -Force
Copy-Item $elf     (Join-Path $symDir 'watchdogs_nx.elf') -Force
Copy-Item $map     (Join-Path $symDir 'watchdogs_nx.map') -Force

# Diagnostic A/B config preset (copy over watchdogs_nx.toml to measure Wave 9 A/B)
# Batch target 450 toggles all Wave 9 pixel-identical GPU & shader opts + lazy depth (104).
# Individual targets: 410 spec_cached_sync, 411 direct_cache_read, 412 vtx_state_dedupe,
#   413 vfetch_spec_fix, 414 vfetch_addr, 415 facesign_origin0, 416 fetchconv_tern,
#   419 fast_skip_no_invalidate, 420 clear_binds_cleared_only, 421 handover_pingpong,
#   104 lazy_depth_resolve, 122 vs_input_mask.
$abToml = (Get-Content -Raw -Encoding UTF8 $tomlSrc) `
    -replace '(?m)^banjo_renut_diag_gpu_shaders = false', 'banjo_renut_diag_gpu_shaders = true' `
    -replace '(?m)^log_level = "warn"', 'log_level = "info"' `
    -replace '(?m)^log_file_writer = false', 'log_file_writer = true' `
    -replace '(?m)^banjo_show_fps = false', 'banjo_show_fps = true' `
    -replace '(?m)^banjo_show_profiler = false', 'banjo_show_profiler = true'
$abToml += "`n# Wave 9 live A/B toggle`nbanjo_renut_ab_target = 450`nbanjo_renut_ab_s = 6`n"
[System.IO.File]::WriteAllText((Join-Path $sdDir 'renut_ab.toml'), $abToml, [System.Text.UTF8Encoding]::new($false))

$readme = @'
Watch Dogs (Title Update 1, 555308B7) - Nintendo Switch (`deko3d`) SD Card Guide
===============================================================================

1. Copy thu muc `watchdogs-nx/` vao the nho Nintendo Switch tai duong dan:
     sdmc:/switch/watchdogs-nx/
   (Xoa thu muc `symbols/` truoc khi chep vao the nho neu muon tiet kiem dung luong; file .zip da loai bo san `symbols/`.)

2. Cac file da co san trong `watchdogs-nx/` (khong chua du lieu game co ban quyen Xbox 360):
   - `watchdogs_nx.nro`        (Switch homebrew NRO, TU1, backend native `deko3d`, Author: Banh Mi)
   - `deko3d_glsl.bin`         (Goi GLSL shader da dich tu Xbox 360 Xenos)
   - `deko3d_shaders_f13708735.bin`      (Bo nho dem DKSH Maxwell UAM_BANJO_FLAGS=13708735 cho deko3d)
   - `deko3d_shaders_f13708735.bin.idx`  (Chi muc `BDKI` khop voi `deko3d_shaders_f13708735.bin` giup load nhanh)
   - `watchdogs_nx.toml`       (Cau hinh mac dinh: 720p, VSync OFF, SMAA OFF, logging OFF)
   - `renut_play.toml`         (Ban sao cau hinh choi game sach giong `watchdogs_nx.toml`)
   - `renut_ab.toml`           (Cau hinh chan doan: bat log, FPS, Profiler - chi chep de len `watchdogs_nx.toml` khi can debug)
   - Thu muc rong cho du lieu Xbox 360 cua ban: `game/`, `Update/`, `dlc/`

3. Cach chep du lieu Xbox 360 Watch Dogs (Title ID `555308B7`) cua ban:
   - **Base game (BAT BUOC — can DU Disc 1 Install Disc + Disc 2 Play Disc):**
     + **Disc 2 (Play Disc — BAT BUOC co `early_loc.xml`, `game.xex`, `sound_*.dat`):**
     + **Disc 1 (Install Disc — `installation1/`, `installation2/`):**
     Ban co the dat theo 1 trong 3 cach sau (NRO tu dong nhan dien dung `Disc 2` va mount `installation1/2`):
       - Cach 1 (Gop chung): Chep ca Disc 1 + Disc 2 (de Disc 2 ghi de) vao `sdmc:/switch/watchdogs-nx/game/`.
       - Cach 2 (Tach trong game/): Dat `disc1/` va `disc2/` vao ben trong `sdmc:/switch/watchdogs-nx/game/`.
       - Cach 3 (De ngang hang): Dat `disc1/` va `disc2/` ngay canh NRO trong `sdmc:/switch/watchdogs-nx/`.
   - **Title Update 1 (BAT BUOC — MediaID 3547CA94, `tu00000003_00000000`):**
     Chep file STFS Title Update 1 goc vao:
       sdmc:/switch/watchdogs-nx/Update/
   - **DLC tuy chon** (Conspiracy, Untouchables, DedSec Shadow, Breakthrough, Signature Shot; luu y Bad Blood yeu cau TU moi hon TU1):
     Tha cac file STFS DLC vao:
       sdmc:/switch/watchdogs-nx/dlc/
   - Khi mo game lan dau, bo cai dat tich hop (nen `installer.png`) se tu dong giai nen TU1 vao `Update/` va DLC vao thu muc content, xoa file STFS goc de tiet kiem dung luong the SD, hien splash `startup.png` 3 giay roi vao game.

4. Cach chay & Phim tat:
   - **BAT BUOC** chay bang **Title Override** (giu `R` khi mo bat ky game Switch nao) hoac qua forwarder NSP 39-bit (che do Album khong du RAM).
   - Giu `PLUS + MINUS` (`+` va `-`) hoac to hop `A + B + X + Y + L + R` bat ky luc nao de mo Menu Cai dat / Debug (do phan giai, VSync, MSAA/SMAA, FPS/Profiler).

-------------------------------------------------------------------------------
English Quick Guide:
- Copy `watchdogs-nx/` to `sdmc:/switch/watchdogs-nx/` (omit `symbols/` on SD card).
- Put extracted Xbox 360 Disc 1 + Disc 2 files into `game/` (or `disc1/` + `disc2/` beside the NRO).
- Put raw Xbox 360 TU1 STFS (`tu00000003_00000000`) into `Update/` (REQUIRED).
- Put compatible raw Xbox 360 STFS DLCs into `dlc/` (OPTIONAL).
- Launch using Title Override (`R` + Game) or a full-RAM forwarder.
'@
[System.IO.File]::WriteAllText((Join-Path $sdDir 'README_INSTALL.txt'), $readme, [System.Text.UTF8Encoding]::new($false))

$zipPath = Join-Path $OutRoot 'watchdogs-nx-v1.0.0.zip'
$artifacts = @(
    (Join-Path $sdDir 'watchdogs_nx.nro'),
    (Join-Path $sdDir 'deko3d_glsl.bin'),
    (Join-Path $sdDir 'deko3d_shaders_f13708735.bin'),
    (Join-Path $sdDir 'deko3d_shaders_f13708735.bin.idx')
)
if ($Zip) {
    Write-Host "Creating SD release zip: $zipPath (excluding symbols/, log/, logs/)..."
    & $py -c @"
import os, sys, zipfile
sd_dir, zip_path = sys.argv[1], sys.argv[2]
tmp_zip = zip_path + '.tmp'
with zipfile.ZipFile(tmp_zip, 'w', compression=zipfile.ZIP_DEFLATED, compresslevel=6) as zf:
    for root, dirs, files in os.walk(sd_dir):
        rel_root = os.path.relpath(root, os.path.dirname(sd_dir))
        dirs[:] = sorted(d for d in dirs if d not in ('symbols', 'log', 'logs'))
        if not files and not dirs:
            zf.writestr(rel_root.replace(os.sep, '/') + '/', b'')
        for fn in sorted(files):
            full = os.path.join(root, fn)
            arc = os.path.join(rel_root, fn).replace(os.sep, '/')
            zf.write(full, arc)
with zipfile.ZipFile(tmp_zip, 'r') as zf:
    bad = zf.testzip()
    if bad is not None:
        sys.exit(f'zip verify failed at {bad}')
    print('zip entries:', len(zf.namelist()))
os.replace(tmp_zip, zip_path)
"@ $sdDir $zipPath
    if ($LASTEXITCODE -ne 0) { throw "Zip creation/verification failed" }
    $artifacts += $zipPath
}

Write-Host "`n--- Staged Artifacts & Checksums ---"
foreach ($a in $artifacts) {
    $it = Get-Item $a
    $md5 = (Get-FileHash -Algorithm MD5 $a).Hash.ToLower()
    "{0,-28} {1,10:N2} MB  md5={2}" -f $it.Name, ($it.Length / 1MB), $md5
}
