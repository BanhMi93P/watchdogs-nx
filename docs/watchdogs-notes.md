# Watch Dogs (`watchdogs-nx`) — Port Notes

Game-specific fixes, censuses, XDK `2.0.21256.16384` hook/offset findings, and decisions for Watch Dogs (Title ID `555308B7`, Title Update 1).

## Inputs & Verification
- **Target Executable:** `dlc-update/update/disc001/game.xex` (TU1, `13,619,200` B, `EntryPoint = 0x824C6FD8`, `ImageBase = 0x82000000`, `MappedImageSize = 0x21F0000` / `33.94 MB`, `MediaID = 3547CA94`, `Ver = 00000103`, XDK `2.0.21256.16384`, `D3D9`).
- **Base Cryptographic Match:** `tu00000003_00000000` SHA-1 RSA digests verified against `disc1/default.xex`, `disc2/default.xex`, and `disc2/game.xex`.
- **DLCs (5 STFS LIVE packages, 2.53 GB):** Bad Blood Part 1 & 2, Digital Trip Conspiracy!, Season Pass, ULC Pack.

## Rendering Fixes (Gate B / PC Vulkan & Switch `deko3d`-ready)
- **Disrupt Engine Deferred Pipeline Flags (`renut_pc.toml`, `app/watchdogs_switch_defaults.toml`):**
  - `sasrt_renut_depth_restore = true` + `renut_restore_stencil = true`: Restores EDRAM depth+stencil (`FB03DA70 -> FA0FCAE0`, base `1433`, `1200x648`) required by deferred lighting stencil/depth tests.
  - `asura_renut_view_sync_32bpp = true` + `dmc_renut_view_sync_write_seq = true`: Synchronizes dual-range HDR `7e3` (`3F`) <-> `2_10_10_10` (`36`) EDRAM views before lighting resolve.
  - `watchdogs_renut_fmt8_alias = true`: Fixes **BUG-005** (3D real-time May Stadium scene blackout behind HUD):
    - **Root cause:** Watch Dogs renders SSAO into `FA0FC840` (`k_8_8_8_8`, `format_word 0x04900186` = `D3DFMT_A8`, `colour mask 0x8` alpha-only), resolves to `Fmt8` (`640x336`, `R8_UNORM`), blurs across `160x336` `Fmt8_8_8_8` aliases on the same physical page (`109B5`) with `Endian=2` (`Swap8In32`), and multiplies the final deferred scene by `Fmt8.w` (swizzle `0x124`, red channel). Because targets used `R16G16B16A16_UNORM` (`high_precision_post`) or `R8G8B8A8_UNORM`, plain copy left `.x` uninitialized/zero and skipped `8bpp <-> 32bpp` tiled aliasing.
    - **Fix:** Added native host shaders `resolve_fmt8_ps.hlsl` (extracts `.w` for `D3DFMT_A8` into `R8_UNORM`) and `tiled_8_32_alias_ps.hlsl` (closed-form Xenos 2D tiled `8bpp WxH <-> 32bpp W/4xH` permutation supporting `R8G8B8A8_UNORM`, `R16G16B16A16_UNORM`, and `B8G8R8A8_UNORM`), integrated into `draw.cpp`, `textures.cpp`, `video.cpp`, `gpu.cmake`. Both shaders compile via `renut_host_shader` for Vulkan SPIR-V, DXIL, and Switch `deko3d`.
- **Verification (`wd_3d_fix4`, 420s PC Vulkan, 1280x720):**
  - Clean 3D rendering confirmed visually across both pre-gameplay cutscene (`captura_034`–`035`) and real-time `"Shoot Maurice."` May Stadium locker room (`captura_036`–`041`): full deferred lighting, SSAO, textures, shadows, zero black cutouts or edge strips.
  - Performance & CPU verification: steady **30.00 fps** (`mean 33.33 ms`, GPU `12.68 ms`, render thread `10.65 ms`), `0` differences across `1.30B` flush checks / `3.96B` r1 mirror checks / `18.97M` stack forwards.

## Phase 3 — Nintendo Switch Native `deko3d` Build & Release Packaging
- **Compiler / Linker & Runtime Fixes:**
  - `sdk/src/ui/switch_crash_hooks.c`: added `#include <sys/stdio.h>` and switched `flockfile`/`funlockfile` to newlib macros `_flockfile`/`_funlockfile` so `RexSwitchStderrToFile` links cleanly with `devkitA64` GCC 15.1.0.
  - `app/src/watchdogs_startup_overlay.cpp` & `app/src/renut_app.h`: added `/switch/watchdogs-nx/{Update,dlc}` fallback scan directories and `"disc1"` auto-detection alongside `"game"` / `"game_root"` for Switch SD card layouts.
  - `app/watchdogs_switch_defaults.toml` & `app/watchdogs_switch.toml`: validated via Python 3.11 `tomllib`; configured native `deko3d` (`renut_gpu_backend = "deko3d"`, `banjo_renderer = "renut"`), 720p, `renut_vsync = false`, `banjo_renut_smaa = false`, `log_file_writer = false`, and all 5 Watch Dogs rendering flags enabled.
- **Shader Pipeline (`tools/switch_shaders_watchdogs.ps1`, `uam 1.1.0`, tag `uam110-sw8-bnx4`):**
  - Custom Watch Dogs host shaders `resolve_fmt8_ps.hlsl` and `tiled_8_32_alias_ps.hlsl` verified through DXC -> SPIRV-Cross -> `deko3d_glsl.py` -> `uam` with exit code 0 and `0` warnings.
  - Translated all `13,964` unique Xenos shaders (`4,701 VS`, `9,263 PS`) to `deko3d` GLSL: **`13,964` compiled, `0` failed, `0` timeouts**.
  - Packaged external `deko3d_glsl.bin` (`66,269,712` B / `63.20 MB`, `BDKG` v1 verified) and stripped SPIR-V from `shader_cache_switch.cpp` (`incbin`-free, `BANJO_RENUT_RELEASE_SHADERS=ON`).
  - Precompiled `23,394 / 23,394` Maxwell DKSH stage variants (`0` failed) from `pipeline_list.bin` + generic variants into `deko3d_shaders.bin` (`344,454,576` B / `328.50 MB`) and `deko3d_shaders.bin.idx` (`374,384` B / `0.36 MB`, `BDKI` v1 verified via `tools/make_dksh_idx.py`).
- **Switch NRO Build & Static Verification (`tools/build_switch_watchdogs.ps1`):**
  - Built native `deko3d`-only (`REXGLUE_SWITCH_NVK=OFF`) ELF (`197,176,976` B), map (`85,554,627` B), NACP (`16,384` B), and NRO (`160,358,453` B / `152.93 MB`).
  - Verified `NRO0` + `ASET` JPEG icon + UTF-8 NACP (`Watch Dogs` | `Bánh Mì` | `1.0.0`), embedded builtin TOML, `dkDeviceCreate` / `plume::Deko3DDevice` / `WatchDogsStartupDialog` / `resolve_fmt8_ps` / `tiled_8_32_alias_ps` symbols, and `switch_vulkan_stubs` with `0` `libvulkan.a` linkage.
- **Release Package (`tools/package_switch_watchdogs.ps1` -> `G:\!Project\!port\Watch Dogs\output\`):**
  - `watchdogs_nx.nro` (`152.94 MB`, `md5=5c61fef3e121866876b104c3edaedffc`)
  - `deko3d_glsl.bin` (`63.20 MB`, `md5=648a00359dcf7e8d31b1a5c338190965`)
  - `deko3d_shaders.bin` (`328.50 MB`, `md5=b4fe488a294238f5801c635b23f5d398`)
  - `deko3d_shaders.bin.idx` (`0.36 MB`, `md5=b567bb49593c157beec507e8ed6aafe1`)
  - ZIP creation is opt-in via `-Zip` (not created during test iterations); `symbols/watchdogs_nx.{elf,map}` kept beside the staged folder.
- **BUG-007 (Fixed — Switch `Disc Read Error` / `game:\early_loc.xml` missing):**
  - **Symptom & Log (`output/watchdogs-nx/log/renut_001.log`):** After Update/DLC installation and splash, TU1 booted cleanly into `update:\disc001\game.xex` then triggered `XamShowDirtyDiscErrorUI` due to `[NtCreateFile] FAILED: path='game:\early_loc.xml' -> 0xc000000f`.
  - **Root Cause:** `early_loc.xml` resides on Watch Dogs Disc 2 (Play Disc), while Disc 1 (Install Disc) only contains `installation1/` and `installation2/`. Previously `OnConfigurePaths` checked `{"game", "game_root", "disc1"}` by directory existence only, so an empty `game/`, a nested `game/disc2/`, or a side-by-side `disc1/` + `disc2/` layout pointed `game:` away from the Play Disc.
  - **Fix:** Updated `OnConfigurePaths` (`app/src/renut_app.h`) to probe `game/`, `game/disc2/`, `disc2/`, `game_root/`, `game_root/disc2/` for `early_loc.xml` or `game.xex`, expanded `MountWatchDogsDiscLayers` to mount `installation1/` & `installation2/` across both `game_data_root` and `exe_dir` layouts, added `license_mask = 1` + `kernel_scatter_read_offset_zero = true` to `app/watchdogs_switch_defaults.toml`, and clarified Disc 1 + Disc 2 SD card layouts in `README_INSTALL.txt`.
- **BUG-006 (Fixed — Switch installer crash in `eh_globals_dtor`):**
  - **Symptom & Log (`output/watchdogs-nx/log/rex_crash.log`):** On real Switch at the installer screen (`watchdogs_nx.nro`), `image+0x7cfe3f4` (`eh_globals_dtor(void* x0 = 0xffffff04179f1cdf)`) faulted via `threadExit` (`image+0x7e8e070`) <- `__syscall_thread_exit` (`image+0x7ea2154`) <- `_EntryWrap` (`image+0x7e8e168`) when a short-lived thread exited after `apm_thread_` / startup initialization.
  - **Root Cause:** `libnx 4.9.0`'s `_EntryWrap` leaves the 27 TLS slots at `armGetTls() + 0x108..0x1e0` uninitialized; when `threadExit()` runs `eh_globals_dtor` on non-null garbage in `tls_array[0]`, `ldr x19, [x0]` faults.
  - **Fix (matching `DMC-07`/`DMC-09`):** Added `RexSwitchSanitizeThreadTls()` and `RexSwitchThreadExit()` (`sdk/src/core/threading_switch.{h,cpp}`), sanitized `main()` (`windowed_app_main_switch.cpp`), `ProfilerMain` & `WrappedThreadEntry` via `--wrap=threadCreate` (`switch_perf.cpp`), POSIX thread entry/exit (`threading_posix.cpp`), added `--wrap=threadExit` + `--wrap=__cxa_get_globals{,_fast}` / `_ZSt18uncaught_exception{,s}v` (`rexglue_switch.cmake`, backed by `thread_local s_rex_eh_globals`). Verified symbols in `renut` and repackaged `watchdogs_nx.nro` + `watchdogs-nx-v1.0.0.zip`.
