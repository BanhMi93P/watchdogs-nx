<p align="center">
  <a href="https://ko-fi.com/banhmi93p"><img src="https://ko-fi.com/img/githubbutton_sm.svg" alt="Support me on Ko-fi"></a>
</p>

<div align=center>

<img src="tools/switch/icon/watchdogs_icon.jpg" alt="Watch Dogs" width="30%">

</div>

<h1 align=center>Watch Dogs — Nintendo Switch (deko3d)</h1>

<p align=center>Static recompilation of <b>Watch Dogs (Xbox 360, TU4 <code>v0.0.4.6</code>, Title ID <code>555308B7</code>)</b> running natively on Nintendo Switch via <b>ReXGlue</b> and <b>reNut's deko3d backend</b> (<code>watchdogs_nx.nro</code> v1.0.1), built with <b>ARM64 PGO + LTO</b> and CPU/renderer optimizations.</p>

> [!NOTE]
> **You need your own copy of the game.** This repository contains no game files, no shaders, and no recompiled code generated from the game. Everything derived from your copy is generated on your own PC when building.

---

## Table of Contents

1. [What's New in v1.0.1](#whats-new-in-v101)
2. [How to Install](#how-to-install)
3. [Sphaira 39-Bit NSP Forwarder & 4-Core Unlock](#sphaira-39-bit-nsp-forwarder--4-core-unlock)
4. [Multi-Disc Setup, Included Title Update 4 (TU4) & Optional DLC Installer](#multi-disc-setup-included-title-update-4-tu4--optional-dlc-installer)
5. [Verified File Sizes & Checksums](#verified-file-sizes--checksums)
6. [Controls (Nintendo Switch)](#controls-nintendo-switch)
7. [In-Game Settings Menu & Graphics Tuning](#in-game-settings-menu--graphics-tuning)
8. [Performance, Clocks & Recommended Overclock](#performance-clocks--recommended-overclock)
9. [How It Works](#how-it-works)
10. [Build](#build)
11. [Contributors](#contributors)
12. [Legal](#legal)

---

## What's New in v1.0.1

- **Bundled Title Update 4 (`TU4 v0.0.4.6`):** Pre-included in `Update/` (`game.xex`, `patch.dat`, `patch.fat`), eliminating the Xbox Live Title Update prompt and enabling full DLC support (*Bad Blood*, *Season Pass*, etc.) without manual TU installation.
- **CPU & Renderer Optimizations:** Rebuilt with fresh on-console Switch PGO + ARM64 LTO (`400+` localized hot functions, `RENUT_QUIET_CARDS=OFF` removing veneer overhead), plus D3D/command-buffer/render-thread, LZX decompression, and upload-ring optimizations.
- **Distant LOD & Traffic Tuning:** Trimmed distant building/object LOD and far traffic/fake-traffic draw overhead in `performance` preset while preserving full GI lighting.
- **Release Config & Layout:** File logging and stall watchdog disabled by default for zero overhead (`log_level = "off"`, `log_file_writer = false`), `language = "English"` in `watchdogs_nx.toml`, and `disc1/` + `disc2/` placed directly beside `watchdogs_nx.nro`.

---

## How to Install

> [!IMPORTANT]
> **Required Xbox 360 Game Version:** You must supply the matching Xbox 360 retail 2-disc release listed below — **Title Update 4 (`TU4 v0.0.4.6`) is already included** in the release `Update/` folder, so **no separate Title Update download or installation is required**:
> - **Title:** `Watch Dogs` — Xbox 360 Retail (`Disc 1` Install Disc + `Disc 2` Play Disc)
> - **Title ID:** `555308B7`
> - **Media ID:** `3547CA94`
> - **Included Update:** **Title Update 4 (`TU4 v0.0.4.6`)** — pre-bundled in `Update/` (`game.xex`, `patch.dat`, `patch.fat`)
>
> Verify your files against [Verified File Sizes & Checksums](#verified-file-sizes--checksums) below.

Copy the release package contents (including the pre-bundled `Update/` folder) to `sdmc:/switch/watchdogs-nx/`, then copy your extracted Xbox 360 **Watch Dogs** game discs into `disc1/` (install disc) and `disc2/` (play disc) directly beside `watchdogs_nx.nro`:

```text
sdmc:/switch/watchdogs-nx/
  watchdogs_nx.nro           <- Main Switch executable (v1.0.1, ARM64 PGO + LTO)
  watchdogs_nx.toml          <- Tuned Nintendo Switch configuration
  deko3d_glsl.bin            <- Pre-translated GLSL shader package (13,964 shaders)
  deko3d_shaders.bin         <- Precompiled Maxwell DKSH shader cache
  deko3d_shaders.bin.idx     <- Precompiled shader cache index
  Update/                    <- Included TU4 files (game.xex, patch.dat, patch.fat) — no separate install needed
  disc1/                     <- Xbox 360 Disc 1 install disc (installation1/, installation2/, default.xex)
  disc2/                     <- Xbox 360 Disc 2 play disc (game.xex, default.xex, early_loc.xml, ...)
  dlc/                       <- Optional: place raw Watch Dogs Xbox 360 STFS DLC packages here
```

---

## Sphaira 39-Bit NSP Forwarder & 4-Core Unlock

**Album applet mode does not have enough memory.** Launch the port via a **39-bit NSP forwarder created with Sphaira** (recommended — unlocks 4-core CPU mode) or full-RAM Title Takeover (`R` + launch any installed game -> hbmenu, 3 cores).

### Step-by-Step Sphaira Setup (39-Bit + 4-Core Unlock)

1. Open **Sphaira** on your Nintendo Switch (via Title Takeover or Homebrew Menu).
2. Navigate to `sdmc:/switch/watchdogs-nx/` and select `watchdogs_nx.nro`.
3. Open **Options -> Install Forwarder** (NSP forwarder creator):
   - Make sure **39-bit address space** is enabled (required for Xbox 360 guest memory mapping).
   - Set the title name (e.g. `Watch Dogs`) and install to your Home Menu.
4. **Activate 4-Core Mode (Two-Launch Flow):**
   - `watchdogs_nx.toml` ships with `four_core_mode = true` and `banjo_system_core = 1`.
   - **1st launch:** Start the forwarder from the Home Menu. The runtime detects its forwarder Title ID and automatically writes `sdmc:/atmosphere/contents/<ForwarderTitleID>/exefs/main.npdm` granting access to CPU Cores `0–3`.
   - **Close and relaunch once:** Exit the app and launch the forwarder a **2nd time** so Atmosphère loads the newly written `main.npdm`.
   - All launches from the 2nd launch onward run across **4 CPU cores** (`Main XThread` on Core `0`, `renut render` on Core `1`, Disrupt worker threads across Cores `0–3` via `0xF@2` / `0xE@3`, and `rnbg ring cleaner` / XMA / system threads balanced without starving the main threads).
   - *Note:* If you launch through standard hbmenu / Title Takeover instead of a Sphaira forwarder, the port still runs in 3-core mode.

---

## Multi-Disc Setup, Included Title Update 4 (TU4) & Optional DLC Installer

Watch Dogs on Xbox 360 ships across two base discs, and **v1.0.1 includes Title Update 4 (`TU4 v0.0.4.6`, `555308B7`) directly inside `Update/`**:

- **Multi-Disc Mounting (`disc1/` + `disc2/`):** Place Disc 1's install data (`installation1/`, `installation2/`) in `sdmc:/switch/watchdogs-nx/disc1/` and Disc 2 (the play disc containing `game.xex` and `early_loc.xml`) in `sdmc:/switch/watchdogs-nx/disc2/` right beside `watchdogs_nx.nro`. On startup, the runtime automatically mounts `installation1/` and `installation2/` to `\Device\Harddisk0\Partition1`.
- **Included Title Update 4 (`Update/`):** **TU4 (`v0.0.4.6`)** (`game.xex`, `patch.dat`, `patch.fat`) ships in `sdmc:/switch/watchdogs-nx/Update/`. On boot, the runtime automatically loads `Update/game.xex` and priority-mounts `Update/` ahead of the base disc layers on `\Device\Harddisk0\Partition1` — **no manual Title Update download or STFS extraction is needed**, preventing the Xbox Live Title Update prompt and satisfying the TU4 requirement for Bad Blood and Season Pass.
- **Supported Optional DLC (`dlc/`):** Copy any raw Xbox 360 STFS DLC packages (**`Watch Dogs - Bad Blood [Part 1]`**, **`Watch Dogs - Bad Blood [Part 2]`**, **`Watch Dogs - Digital Trip Conspiracy!`**, **`Watch Dogs - Season pass`**, **`Watch Dogs - ULC Pack`**) into `sdmc:/switch/watchdogs-nx/dlc/`.
- **Automatic First-Boot DLC Installer:** On launch, the built-in startup installer (`watchdogs_startup_overlay.cpp`) skips STFS title updates when built-in TU4 `Update/` is present, scans `dlc/`, extracts and verifies all DLC packages, writes the required content headers under `555308B7`, and deletes processed raw STFS files once verified to save SD space (set `watchdogs_keep_stfs = true` to keep source packages).

---

## Verified File Sizes & Checksums

Use the tables below to verify that your release files and patched Xbox 360 executable match the tested build.

### Release Distribution Files (`switch/watchdogs-nx/`)

<div align="center">

| File | Size | SHA-256 | MD5 |
| --- | --- | --- | --- |
| `watchdogs_nx.nro` (`v1.0.1`, ARM64 PGO + LTO) | `194,613,301 B` (`185.60 MiB`) | `f9b5f47149fd8e6c79ed36f74f86a002d6945cfb55c06dbadff12b64494542cc` | `5b14fb1d8b90b29789e2e0ff03350381` |
| `watchdogs_nx.toml` | `5,721 B` | `d672f2ff959fe3dcbf6692f853581860543feecae50e2791bb5e510e0c026d09` | `1080e903dd21eb20652d3151de4d8ab6` |
| `deko3d_glsl.bin` (`13,964` shaders) | `59,325,792 B` (`56.58 MiB`) | `549e5c67e3211c3f5c06be889c2a9615f7330ab21efa0754006883e18bf78bb2` | `0cfe1c84cc8860120b5766b1c64bbccf` |
| `deko3d_shaders.bin` (Maxwell DKSH) | `556,632,888 B` (`530.85 MiB`) | `81240b2bb22b07d83d3b0f3817116f116d40b91032933f499a8b357df15b5a24` | `b68eed2e1ee8a84ef64379bece21a590` |
| `deko3d_shaders.bin.idx` | `778,704 B` (`0.74 MiB`) | `a608fcb8d214109f1b4f9a4f340164bb39b17370557deeb650acc777c4754fd8` | `1d18bed77aefbd22c6d4ab29f393f375` |

</div>

### Tested Base Executables (`disc1/`, `disc2/`) & Included Title Update 4 (`Update/`)

<div align="center">

| File | Version / ID | Size | SHA-256 | MD5 |
| --- | --- | --- | --- | --- |
| `disc2/game.xex` | Base Disc 2 (`555308B7` / `3547CA94`) | `13,598,720 B` (`12.97 MiB`) | `2a003e7cd7e06b2da2d8faf371dff24e404c37ca5705cc196a61c03f242cd0c9` | `10ae5e367d124ba68ae89b1828519457` |
| `disc2/default.xex` | Base Disc 2 Launcher (`555308B7`) | `2,007,040 B` (`1.91 MiB`) | `a0e77d0a69f76ba2150777a3834f04e08c4f78285a48c9384b5a53353d91dc83` | `09bc76475f03b771c838a033d0957c62` |
| `disc1/default.xex` | Base Disc 1 Installer (`555308B7`) | `2,007,040 B` (`1.91 MiB`) | `ec2a2e0507d1bd882625150dce0b4ab13fcfc6647ef5a48f7f37deb4acd34d81` | `e51379f2c3c9a99994b7f9e21a836f2f` |
| `Update/game.xex` | Included TU4 `v0.0.4.6` (`555308B7` / `54A95DF1`) | `13,891,584 B` (`13.25 MiB`) | `02e589e369f7d7bb25023d7e2f4fca8f1fc9de47a16f2b1fe2b38622a1c681e0` | `779da49a569be22ebc29079cbc4b02ab` |
| `Update/patch.dat` | Included TU4 Patch Data | `15,545,720 B` (`14.83 MiB`) | `f95637ac1b8281770568fcfdb3059c6e280fd72e9b1f13132499df9a8062c344` | `9f0ba8701f95178f8c8b344fc5802d17` |
| `Update/patch.fat` | Included TU4 Patch Index | `14,404 B` | `7f47200acbd4aae7d80944d414bea93e19c087c1420435ce44c0c1f0b4079f65` | `c79c33023030500a59268346eeaa481a` |

</div>

<details>
<summary><b>Tested Optional DLC (<code>dlc/</code>) Packages — All 5 Packs</b></summary>

<div align="center">

| File Name | Content Name | Size | SHA-256 | MD5 |
| --- | --- | --- | --- | --- |
| `dlc/AC6ECA18B03B6C8D636D0D44AEE0FD22BC211E0C55` | Watch Dogs - Bad Blood [Part 1] | `2,282,749,952 B` (`2,177.00 MiB`) | `612160c0fbeb5b7639d7c74ea19d98809f97e1888edf99ee7af437e32527d20d` | `183b95a85e863d8924b0133f7d3e4e7a` |
| `dlc/2970839B7773816929F5FBC8174BA3B30DA74E0755` | Watch Dogs - Bad Blood [Part 2] | `348,200,960 B` (`332.07 MiB`) | `e2ff4799dc218e11b89d41090a4a576ec59c7d435b9e98d4dcbc63a5a82a3ecc` | `32fdab728c3a99771e1b5b8e3b9a15e6` |
| `dlc/6CFF7E56423DBDF28D93242559C4F88B5DA4646A55` | Watch Dogs - Digital Trip Conspiracy! | `17,752,064 B` (`16.93 MiB`) | `b2998b7dac0369f5f49e5ab990d237a4a8f4c7bf9b82095a25d883d0b7bae2d2` | `d68e8a31530000e65b3aa0013385495f` |
| `dlc/29D9F32476FD08D48F65048F7F2F39FB67561E9E55` | Watch Dogs - Season pass | `57,344 B` (`0.05 MiB`) | `c3818dc299aa48b4cc00d316ff69ff58c12385b7f1155ba1070fbfcc9bcc3639` | `205ea34a7e26ca54a7f4bdd4222904ca` |
| `dlc/357206EE43BFACC9AED75AC2833763AB7E64192555` | Watch Dogs - ULC Pack | `57,344 B` (`0.05 MiB`) | `58d2615ca8d3dfee82e80d272426149103d4b2701d331ec62d8a8e4f8c1ca4cc` | `197cfc9b370ca9f8494bdb2b0e91ce82` |

</div>

</details>

---

## Controls (Nintendo Switch)

Controls default to Nintendo Switch button lettering in menus (`input_xbox_layout = false`) while preserving ergonomic Xbox 360 trigger/stick gameplay mapping, and every button can be customized live in `+` + `−` -> `P1`.

<div align="center">

| Switch Input | Menu / Pause Screen | In-Game Action (On Foot / Driving) |
| --- | --- | --- |
| **`A`** *(Right)* | Confirm / Select | Take Cover / Handbrake |
| **`B`** *(Bottom)* | Back / Cancel | Vault / Climb / Interact |
| **`Y`** *(Left)* | `X`-slot prompt | Reload / Enter-Exit Vehicle |
| **`X`** *(Top)* | `Y`-slot prompt | **Profiler / Hack / Blackout** |
| **`ZL`** / **`ZR`** | Page / Trigger | Aim Down Sights / Reverse & Brake — Fire / Accelerate |
| **`L`** / **`R`** | Tab / Bumper | Weapon Wheel / Focus / Look Back & Throw Gadget |
| **Left Stick (`LS` click)** | — | Sprint / Horn |
| **Right Stick (`RS` click)** | — | Takedown / Camera Center |
| **D-Pad** | Navigation | Smartphone / Car-on-Demand / Songs / Gadgets |
| **`+` (Plus)** | Pause / Confirm | Pause Menu |
| **`−` (Minus)** | — | Chicago Map |
| **`+` + `−`** *(Hold together)* | **Open / Close In-Game Settings Menu** | **Open / Close In-Game Settings Menu** |

</div>

> [!TIP]
> You can switch between **Switch** and **Xbox** face labels, enable **Sideways Joy-Con**, or change the menu combo anytime under **`+` + `−`** -> **`Settings`**.

---

## In-Game Settings Menu & Graphics Tuning

Hold **`+` + `−`** at any time to open the live overlay menu (saved automatically to `watchdogs_nx.toml`).

- **Display & Scaling (`960x540` 3D + Native `720p` UI):** Release `watchdogs_nx.toml` renders the 3D scene at **`960x540`** (`banjo_renut_render_height_handheld = 540`, `banjo_renut_render_height_docked = 540`) while keeping all HUD/UI/map crisp at native **`1280x720`** (`watchdogs_renut_keep_720p_ui = true`, `asura_renut_scale_without_composite_list = true`).
- **Performance Preset & Full GI Preservation (`watchdogs_perf_preset = "performance"`):** Tunes Disrupt Engine render distances, LOD scales (`CRenderConfig`), vegetation budgets (`CRealtreeConfig`), traffic/civilian pooling (`CTrafficConfig`, `CCivilianOptimizationSettings`), and physics caps while preserving Watch Dogs' full GI clipmap lighting and real GPU occlusion queries (`renut_occlusion_real = true`).
- **Language & Zero-Overhead Release Logging:** Ships with `language = "English"` (changeable anytime under **`+` + `−`** -> **`Settings`** -> **`Language`** or directly in `watchdogs_nx.toml`, supporting `"System"`, `"English"`, `"French"`, `"German"`, `"Italian"`, `"Spanish"`, `"Polish"`, `"Russian"`, `"Portuguese"`, `"Japanese"`, `"Korean"`, `"Chinese (Simplified)"`, and `"Chinese (Traditional)"` when present in your game dump) and disables SD card file logging & stall watchdogs (`log_level = "off"`, `log_file_writer = false`, `banjo_stall_watch_seconds = 0`, `banjo_stall_watch_waits = false`) for maximum gameplay performance.
- **Framerate Cap & Telemetry:** Choose `Game` / `30 fps` / `60 fps` / `Off`, toggle `Show FPS Counter` / `Show Profiler Overlay`, or adjust live brightness (`ssasr_brightness`).

---

## Performance, Clocks & Recommended Overclock

Measured on Nintendo Switch hardware with the **4-core Sphaira forwarder** and release `watchdogs_nx.nro` (`PGO + LTO`):

<div align="center">

| OC Profile (CPU / GPU / RAM) | Indoors / Interiors | Outdoors (Wide Streets / Crowded City) |
| --- | --- | --- |
| **Mild OC (`1224 / 460 / 1300 MHz`)** | **30 FPS** (locked/smooth) | **22–25 FPS** |
| **Recommended CPU OC (`1428 / 460 / 1300 MHz`)** | **30 FPS** (locked/smooth) | **25–28 FPS** |

</div>

- **Recommended daily clocks:** **`1428 MHz` CPU / `460 MHz` GPU / `1300 MHz` RAM** brings outdoor downtown Chicago driving and wide-view streets up to **25–28 FPS** while maintaining **30 FPS** indoors.

<details>
<summary>Nintendo Switch Overclocking & Voltage Safety Guide (from switch-oc-suite / EOS)</summary>

Higher GPU and RAM clocks on Switch often require **Nintendo Switch OC Suite / EOS** or **`sys-clk`**:
- **switch-oc-suite / EOS** (includes undervolt & `1330+ MHz` / `1600 MHz+` RAM & Mariko/Erista tables): [switch-oc-suite](https://github.com/hanai3Bi/Switch-OC-Suite) / [EOS Overclocking Guide](https://www.switch-eos.org/Guide/Overclocking/)
- **sys-clk:** [RetroNX/sys-clk](https://github.com/retronx-team/sys-clk)

> [!CAUTION]
> **Overclock at your own risk.** Never exceed safe voltage/frequency limits for your Switch revision (Erista vs Mariko / OLED), monitor battery/SoC temperatures, and remember modded consoles risk bans if connected online without protection.

</details>

---

## How It Works

- **Static Recompilation with ARM64 PGO + LTO & CPU Optimizations:** [ReXGlue](https://github.com/rexglue/rexglue-sdk) statically recompiles **Watch Dogs TU4 (`game.xex`, `v0.0.4.6`)** (`169,554` functions, `0` veneers) into C++ compiled with **ARM64 PGO + LTO**, **`400+`** register-localized hot functions, **Port 755 Game-Code Batch 3** (`dot_merge.py`, `vec_unaligned_loads.py`, `byte_loops.py`, `interlocked.py`, `card_groups.py`), **Batch 4** (`RENUT_QUIET_CARDS=OFF`, `SemaphoreWord` direct futex wait/wake, shared indirect call trampolines + `2048`-entry function table, `late_forms.py`, `tiny_calls.py`, inline `memcpy`/`memset`, hidden symbol visibility), and native D3D/command-buffer/render-thread/LZX/upload-ring fast paths.
- **Disrupt Engine Native Hooks & Kernels:** Hand-written ARM64/NEON kernels (`watchdogs_hand_natives.h`, `watchdogs_wave38_natives.cpp`) for LZX decompression and hot inner loops, paired with native `CRenderConfig`, `CRealtreeConfig`, `CEngineConfig::CPhysicConfig`, `CTrafficConfig`, and `CCivilianOptimizationSettings` tuning (`device.cpp`).
- **deko3d GPU Backend & Real Occlusion Queries:** Ships with `13,964` pre-translated GLSL shaders (`deko3d_glsl.bin`) and precompiled Maxwell microcode (`deko3d_shaders.bin`) with `0` runtime `uam` stalls, hardware GPU occlusion queries timed via direct `cntpct_el0` reads (`OcclusionNowNs`), `rr6_frames_ahead = 2` render pipelining, and zero-overhead `< 8 KB` stream checks in `SameAsProven`.
- **4-Core Horizon Scheduling:** Pins `Main XThread` to Core `0` and `renut render` to Core `1`, while unlocking Disrupt worker threads (`@83955598=0xF@2`), streaming (`@839C48F0`/`@839C4950=0xE@3`), and `rnbg ring cleaner=0xE@2` across free CPU headroom without stealing priority from Main/Render.

---

## Build

Requires Windows with LLVM Clang, Visual Studio Build Tools, [devkitPro](https://devkitpro.org) (`devkitA64`, `libnx`, `deko3d`), Python 3.11+, and your own legally obtained Xbox 360 copy of Watch Dogs (plus TU4 `game.xex`). See [docs/building.md](docs/building.md) and [tools/build_switch_watchdogs.ps1](tools/build_switch_watchdogs.ps1) for full build details.

<div align="center">

| Folder | Contents |
| --- | --- |
| `app/` | Watch Dogs runtime hooks, Disrupt Engine config & native kernels, multi-disc / TU4 / DLC startup installer, game menu, reNut deko3d renderer, and codegen configs |
| `sdk/` | ReXGlue SDK with the Nintendo Switch (Horizon OS) layer, PPC intrinsics (`byte_loops.h`, `interlocked.h`, `vec_matrix.h`, `vec_unaligned_loads.h`, `semaphore_word.h`), and codegen |
| `tools/` | Switch LTO/PGO build script (`build_switch_watchdogs.ps1`), post-codegen optimization passes (`post_codegen.py`), `pgo_merge.py`, and shader tools |
| `docs/` | Porting notes, build guide, and renderer references |

</div>

---

## Contributors

- **[BanhMi93P](https://github.com/BanhMi93P)** — Watch Dogs Nintendo Switch port, TU4 migration & `Update/` VFS integration, Disrupt Engine tuning & native hooks, multi-disc / DLC installer, Switch LTO/PGO builds, and console benchmarking.
- **[ChanseyIsTheBest](https://github.com/ChanseyIsTheBest)** — [renut_nx_ultimate_base](https://github.com/ChanseyIsTheBest/renut_nx_ultimate_base) (Renut deko3d renderer, universal Xbox 360/Switch fixes, post-codegen & Port 755 / Batch 4 Ports 762 & 764–766 game-code optimizations, and Switch PGO/LTO pipeline).
- **[StevensND](https://github.com/StevensND)** — Switch CPU/GPU performance optimizations adapted from [nfsmw-nx](https://github.com/StevensND/nfsmw-nx) (4-core thread mask scheduling, direct small-range `SameAsProven` hashing, direct `cntpct_el0` timing, and on-console PGO tuning workflow).

### Upstream Projects & Libraries

- **[ReXGlue SDK](https://github.com/rexglue/rexglue-sdk)** (Tom Clay) & **[Xenia](https://xenia.jp)** — Xbox 360 static recompilation SDK & OS emulation foundation.
- **[reNut](https://github.com/masterspike52/reNut)** (masterspike52), **[plume](https://github.com/renderbag/plume)**, **[XenosRecomp](https://github.com/hedge-dev/XenosRecomp)** — Direct3D9/Xenos renderer & shader translation.
- **[devkitPro](https://devkitpro.org)**, **[deko3d](https://github.com/devkitPro/deko3d)**, **[uam](https://github.com/devkitPro/uam)**, **[libnx](https://github.com/switchbrew/libnx)** — Nintendo Switch toolchain & Maxwell GPU libraries.
- See [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) for complete license notices.

---

## Legal

This project has no affiliation with Ubisoft, Microsoft, or Nintendo. This repository contains **no game files, no decrypted executables, no copyrighted assets, and no recompiled game code**. Users must supply their own legally obtained copy of Watch Dogs for Xbox 360. Running homebrew on Nintendo Switch requires custom firmware; you are solely responsible for how you use it.

Source code is licensed under **GPL-3.0** ([LICENSE](LICENSE)); the SDK retains its **BSD-3-Clause** license and shader tools keep **MIT** licensing (see [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)).
