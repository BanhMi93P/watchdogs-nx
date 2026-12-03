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
