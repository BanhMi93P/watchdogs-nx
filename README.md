<p align="center">
  <a href="https://ko-fi.com/banhmi93p"><img src="https://ko-fi.com/img/githubbutton_sm.svg" alt="Support me on Ko-fi"></a>
</p>

<div align=center>

<img src="tools/switch/icon/watchdogs_icon.jpg" alt="Watch Dogs" width="30%">

</div>

<h1 align=center>Watch Dogs — Nintendo Switch (deko3d)</h1>

<p align=center>Static recompilation of <b>Watch Dogs (Xbox 360, TU1, Title ID <code>555308B7</code>)</b> running natively on Nintendo Switch via <b>ReXGlue</b> and <b>reNut's deko3d backend</b> (<code>watchdogs_nx.nro</code>), built with <b>ARM64 LTO</b> and real <b>on-console Switch PGO</b>.</p>

> [!NOTE]
> **You need your own copy of the game.** This repository contains no game files, no shaders, and no recompiled code generated from the game. Everything derived from your copy is generated on your own PC when building.

---

## Table of Contents

1. [How to Install](#how-to-install)
2. [Sphaira 39-Bit NSP Forwarder & 4-Core Unlock](#sphaira-39-bit-nsp-forwarder--4-core-unlock)
3. [Multi-Disc Setup, Title Update (TU1) & Optional DLC Installer](#multi-disc-setup-title-update-tu1--optional-dlc-installer)
4. [Verified File Sizes & Checksums](#verified-file-sizes--checksums)
5. [Controls (Nintendo Switch)](#controls-nintendo-switch)
6. [In-Game Settings Menu & Graphics Tuning](#in-game-settings-menu--graphics-tuning)
7. [Performance, Clocks & Recommended Overclock](#performance-clocks--recommended-overclock)
8. [How It Works](#how-it-works)
9. [Build](#build)
10. [Contributors](#contributors)
11. [Legal](#legal)

---

## How to Install

> [!IMPORTANT]
> **Required Xbox 360 Game Version:** You must use a retail Xbox 360 copy of **Watch Dogs (Title ID `555308B7`)** with **Title Update 1 (TU1)** applied / extracted (`game.xex` patched to TU1). Verify your files against [Verified File Sizes & Checksums](#verified-file-sizes--checksums) below.

Copy the release package contents to `sdmc:/switch/watchdogs-nx/`, then copy your extracted Xbox 360 **Watch Dogs** game files (Disc 2 play disc + Disc 1 installation data) into `sdmc:/switch/watchdogs-nx/`:

```text
sdmc:/switch/watchdogs-nx/
  watchdogs_nx.nro           <- Main Switch executable (ARM64 LTO + on-console PGO)
  watchdogs_nx.toml          <- Tuned Nintendo Switch configuration
  deko3d_glsl.bin            <- Pre-translated GLSL shader package (13,964 shaders)
  deko3d_shaders.bin         <- Precompiled Maxwell DKSH shader cache
  deko3d_shaders.bin.idx     <- Precompiled shader cache index
  game/                      <- Xbox 360 Disc 2 play disc (game.xex, early_loc.xml, worlds/, ...)
  disc1/                     <- Xbox 360 Disc 1 install disc (installation1/, installation2/)
  Update/                    <- Optional: raw TU1 STFS package or extracted TU1 files (disc001/game.xex)
  dlc/                       <- Optional: raw Watch Dogs Xbox 360 STFS DLC packages
```

> [!NOTE]
> Release distributions **do not** need any `pgo/` folder or `.stream` files on your Switch SD card — PGO branch counts from real Switch gameplay are already compiled directly into `watchdogs_nx.nro`. You can toggle overlays, frame caps, or diagnostics anytime from the in-game menu (**`+` + `−`**).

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

## Multi-Disc Setup, Title Update (TU1) & Optional DLC Installer

Watch Dogs on Xbox 360 ships across two discs plus Title Update 1 (`555308B7`):

- **Multi-Disc Mounting (`disc1` + `game`):** Place Disc 2 (the play disc containing `game.xex` and `early_loc.xml`) in `sdmc:/switch/watchdogs-nx/game/`, and Disc 1's `installation1/` and `installation2/` folders under `sdmc:/switch/watchdogs-nx/disc1/` (or directly inside `game/`). On startup, the runtime automatically mounts `installation1/` and `installation2/` to `\Device\Harddisk0\Partition1`.
- **Title Update (TU1) & Optional DLC Installer:** Copy raw Xbox 360 STFS Title Update (`Update/`) or Marketplace DLC (`dlc/`) packages into `sdmc:/switch/watchdogs-nx/Update/` and `sdmc:/switch/watchdogs-nx/dlc/`. On boot, the built-in startup installer (`watchdogs_startup_overlay.cpp`) automatically extracts and verifies packages, writes the required content headers under `555308B7`, and removes processed raw STFS files once verified (set `watchdogs_keep_stfs = true` to keep source packages).

---

## Verified File Sizes & Checksums

Use the tables below to verify that your release files and patched Xbox 360 executable match the tested build.

### Release Distribution Files (`switch/watchdogs-nx/`)

<div align="center">

| File | Size | SHA-256 | MD5 |
| --- | --- | --- | --- |
| `watchdogs_nx.nro` (PGO + LTO) | `185,106,485 B` (`176.53 MiB`) | `6cbe25067bc3ccf4f7690238dec3a36dd28a8d4e7eda8d099f6936edbc05ff93` | `4a752116fec00b020c7ff7d280123d16` |
| `watchdogs_nx.toml` | `5,650 B` | `be54d6411d50880f1bca36665121eb7e1330c6181070649c9683f1c8d6a443b8` | `74a75ab1b7c1520e2c2ca378d93839f3` |
| `deko3d_glsl.bin` (`13,964` shaders) | `59,325,792 B` (`56.58 MiB`) | `549e5c67e3211c3f5c06be889c2a9615f7330ab21efa0754006883e18bf78bb2` | `0cfe1c84cc8860120b5766b1c64bbccf` |
| `deko3d_shaders.bin` (Maxwell DKSH) | `556,632,888 B` (`530.85 MiB`) | `81240b2bb22b07d83d3b0f3817116f116d40b91032933f499a8b357df15b5a24` | `b68eed2e1ee8a84ef64379bece21a590` |
| `deko3d_shaders.bin.idx` | `778,704 B` (`0.74 MiB`) | `a608fcb8d214109f1b4f9a4f340164bb39b17370557deeb650acc777c4754fd8` | `1d18bed77aefbd22c6d4ab29f393f375` |

</div>

### Tested Xbox 360 Executable (`game/game.xex`)

<div align="center">

| File | Version / Title ID | Size | SHA-256 | MD5 |
| --- | --- | --- | --- | --- |
| `game/game.xex` | Title Update 1 (`555308B7`) | `13,619,200 B` (`12.99 MiB`) | `10317dbc0ef008f29fd820ed4e5a16442922848efc1257c6d4f8f7fd6a064c59` | `1da53e68583be32d10ad92a677cc2d8d` |

</div>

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

- **Static Recompilation with ARM64 LTO + On-Console Switch PGO:** [ReXGlue](https://github.com/rexglue/rexglue-sdk) statically recompiles **Watch Dogs TU1 (`game.xex`)** into C++ compiled with **ARM64 LTO**, **`359`** register-localized hot functions (`10` curated + `349` bulk in-place), **Port 755 Game-Code Batch 3** (`dot_merge.py` matrix/dot-product NEON merges, `vec_unaligned_loads.py`, 8-byte `byte_loops.py`, single-pair `ldxr`/`stxr` `interlocked.py`, and `card_groups.py`), and **profile-guided optimization trained directly on Switch hardware** (`894` merged `.gcda` files covering game code, GPU backend, and SDK with `0` coverage mismatches).
- **Disrupt Engine Native Hooks & Kernels:** Hand-written ARM64/NEON kernels (`watchdogs_hand_natives.h`, `watchdogs_wave38_natives.cpp`) for LZX decompression and hot inner loops, paired with native `CRenderConfig`, `CRealtreeConfig`, `CEngineConfig::CPhysicConfig`, `CTrafficConfig`, and `CCivilianOptimizationSettings` tuning (`device.cpp`).
- **deko3d GPU Backend & Real Occlusion Queries:** Ships with `13,964` pre-translated GLSL shaders (`deko3d_glsl.bin`) and precompiled Maxwell microcode (`deko3d_shaders.bin`) with `0` runtime `uam` stalls, hardware GPU occlusion queries timed via direct `cntpct_el0` reads (`OcclusionNowNs`), `rr6_frames_ahead = 2` render pipelining, and zero-overhead `< 8 KB` stream checks in `SameAsProven`.
- **4-Core Horizon Scheduling:** Pins `Main XThread` to Core `0` and `renut render` to Core `1`, while unlocking Disrupt worker threads (`@838CA2A8=0xF@2`), streaming (`@83939668`/`@839396C8=0xE@3`), and `rnbg ring cleaner=0xE@2` across free CPU headroom without stealing priority from Main/Render.

---

## Build

Requires Windows with LLVM Clang, Visual Studio Build Tools, [devkitPro](https://devkitpro.org) (`devkitA64`, `libnx`, `deko3d`), Python 3.11+, and your own legally obtained Xbox 360 copy of Watch Dogs (TU1). See [docs/building.md](docs/building.md) and [tools/build_switch_watchdogs.ps1](tools/build_switch_watchdogs.ps1) for full build details.

<div align="center">

| Folder | Contents |
| --- | --- |
| `app/` | Watch Dogs runtime hooks, Disrupt Engine config & native kernels, multi-disc / TU1 / DLC startup installer, game menu, reNut deko3d renderer, and codegen configs |
| `sdk/` | ReXGlue SDK with the Nintendo Switch (Horizon OS) layer, PPC intrinsics (`byte_loops.h`, `interlocked.h`, `vec_matrix.h`, `vec_unaligned_loads.h`), and codegen |
| `tools/` | Switch LTO/PGO build script (`build_switch_watchdogs.ps1`), post-codegen optimization passes (`post_codegen.py`), `pgo_merge.py`, and shader tools |
| `docs/` | Porting notes, build guide, and renderer references |

</div>

---

## Contributors

- **[BanhMi93P](https://github.com/BanhMi93P)** — Watch Dogs Nintendo Switch port, Disrupt Engine tuning & native hooks, multi-disc / TU1 / DLC installer, Switch LTO/PGO builds, and console benchmarking.
- **[ChanseyIsTheBest](https://github.com/ChanseyIsTheBest)** — [renut_nx_ultimate_base](https://github.com/ChanseyIsTheBest/renut_nx_ultimate_base) (Renut deko3d renderer, universal Xbox 360/Switch fixes, post-codegen & Port 755 game-code optimizations, and Switch PGO/LTO pipeline).
- **[StevensND](https://github.com/StevensND)** — Switch CPU/GPU performance optimizations adapted from [nfsmw-nx](https://github.com/StevensND/nfsmw-nx) (4-core thread mask scheduling, direct small-range `SameAsProven` hashing, direct `cntpct_el0` timing, and on-console PGO tuning workflow).

### Upstream Projects & Libraries

- **[ReXGlue SDK](https://github.com/rexglue/rexglue-sdk)** (Tom Clay) & **[Xenia](https://xenia.jp)** — Xbox 360 static recompilation SDK & OS emulation foundation.
- **[reNut](https://github.com/masterspike52/reNut)** (masterspike52), **[plume](https://github.com/renderbag/plume)**, **[XenosRecomp](https://github.com/hedge-dev/XenosRecomp)** — Direct3D9/Xenos renderer & shader translation.
- **[devkitPro](https://devkitpro.org)**, **[deko3d](https://github.com/devkitPro/deko3d)**, **[uam](https://github.com/devkitPro/uam)**, **[libnx](https://github.com/switchbrew/libnx)** — Nintendo Switch toolchain & Maxwell GPU libraries.
- See [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) for complete license notices.

---

## Legal

This project has no affiliation with Ubisoft, Microsoft, or Nintendo. This repository contains **no game files, no decrypted executables, no copyrighted assets, and no recompiled game code**. Users must supply their own legally obtained copy of Watch Dogs for Xbox 360 (plus TU1). Running homebrew on Nintendo Switch requires custom firmware; you are solely responsible for how you use it.

Source code is licensed under **GPL-3.0** ([LICENSE](LICENSE)); the SDK retains its **BSD-3-Clause** license and shader tools keep **MIT** licensing (see [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)).
