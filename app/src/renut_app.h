#pragma once
#include "profiler/banjo_pc_profiler.h"
#include "banjo_pgo.h"
#include <rex/filesystem.h>
#include <rex/platform.h>
#include <rex/rex_app.h>
#include "renut_engine/overlays/fps_overlay_dialog.h"
#include "renut_engine/renut_logging.h"
#include "renut_engine/overlays/renut_logging_overlay.h"
#if !REX_PLATFORM_SWITCH
#include "renut_engine/overlays/path_setup_wizard.h"
#include "renut_engine/overlays/mnk_controls_dialog.h"
#endif
#include "renut_engine/mnk_controls.h"
#include "renut_engine/Timer.h"
#include "renut_engine/Fps.h"
#include "renut_engine/perf/frame_stats.h"  // port 430 (Theft4-NX U22): the debug overlay's frame statistics
#include "renut_engine/hooks.h"
// katamari-nx: N&B's title update is not part of this port (Beautiful Katamari has no title update in the user's
// files). The DLC installer is (2026-10-31, the user's 16 DLC packages): reNut upstream's, game-agnostic.
#include <rex/filesystem/devices/host_path_device.h>
#include <rex/filesystem/vfs.h>
#include <rex/runtime.h>
#include <vector>

#include "renut_engine/dlc_install.h"
#include "profiler/profiler.h"
#include "profiler/profiler_overlay.h"
#include "game_menu.h"  // blur-nx (2026-11-18): the game menu (A+B+X+Y+L+R, F8)
#include "shader_prep_screen.h"  // S4ep2-XBLA-nx: the "Preparing shaders" screen (s4ep2_prepare_shaders_list)
#include "me/me_native_system.h"
#include "watchdogs_startup_overlay.h"

namespace watchdogs {
void RegisterExtraThunks(rex::runtime::FunctionDispatcher* fd);
}

REXCVAR_DECLARE(std::string, profile);
REXCVAR_DECLARE(std::string, update_data_root);
// banjo-nx (2026-10-16): Renut's Direct3D-level renderer, the boot choice banjo_renderer = "renut"
// (app/src/renut_engine/gpu, tools/renut_gpu_import.py, docs/renut-renderer-port.md).
#if BANJO_RENUT_RENDERER
#include "renut_engine/gpu/banjo_renut_select.h"
#include "renut_engine/gpu/overlay/app_integration.h"
#include "renut_engine/gpu/banjo_renut_capture.h"
#endif
#include "cpu/banjo_enhancements.h"
#if defined(KATAMARI_BUILTIN_CONFIG)
#include "katamari_builtin_config.h"  // generated from app/watchdogs_switch_defaults.toml and watchdogs_switch.toml (CMake)
#endif
namespace blur::small_alloc {
void Enable();  // blur-nx (2026-11-17, #220; renut-ultimate port 151): src/blur_small_alloc.cpp, after setup
}
#include "native/nfsmw_nativo_captura.h"
#if !REX_PLATFORM_SWITCH
#include "profiler/nfsmw_perfil_pc.h"
#endif
#include <rex/ui/window.h>
//#include <rex/discord_rpc.h>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <string>
#include <thread>

REXCVAR_DECLARE(bool, banjo_show_fps);  // banjo-nx (2026-10-21): profiler/profiler.cpp
REXCVAR_DECLARE(bool, switch_apm_on_thread);  // port 395 (Gears-NX): main.cpp
REXCVAR_DECLARE(bool, banjo_diag_runtime_census);  // cpu/banjo_codegen_checks.cpp
// S4ep2-XBLA-nx (s4ep2_frame_capture, s4ep2_capture_combo): the frame captures' request (render/draw.cpp) and the
// Switch input driver's L3 + R3 hook (sdk/src/input/switch/switch_input_driver.cpp).
namespace renut::gpu {
void S4CaptureRequest(int delay_ms, const char *why);
}
#if REX_PLATFORM_SWITCH
extern void (*rex_switch_capture_combo)();
#endif

REXCVAR_DECLARE(bool, banjo_mesa_disk_cache_off);
REXCVAR_DECLARE(bool, masseffect_nvk_cache_per_stage);
REXCVAR_DECLARE(bool, banjo_gpu_boost);
#if BANJO_RENUT_RENDERER
REXCVAR_DECLARE(bool, banjo_renut_linked_stages);  // renut_engine/gpu/banjo_renut_tuning.cpp
#endif
REXCVAR_DECLARE(bool, banjo_gpu_zcull_greater);
#if REX_PLATFORM_SWITCH
extern "C" {
void RexSwitchApmRequestGpuMhz(int mhz);  // sdk/src/ui/switch_apm.cpp
void RexSwitchApmApply(void);
}
#endif

extern "C" const char* RexAppBuildStamp(void);  // port 193 (TFU-nx's): src/build_stamp.cpp

class RenutApp : public rex::ReXApp {
public:
    RenutApp(rex::ui::WindowedAppContext& ctx, std::string_view name, rex::PPCImageInfo info)
        : rex::ReXApp(ctx, name, info), app_name_(name) {}

    static std::unique_ptr<rex::ui::WindowedApp> Create(
        rex::ui::WindowedAppContext& ctx) {
        // katamari-nx: banjo-nx's name, so its config is renut.toml (the built-in config's build: OnConfigurePaths).
        return std::unique_ptr<RenutApp>(new RenutApp(ctx, "renut", PPCImageConfig));
    }

    // katamari-nx (2026-11-02, sa2-nx's design): the Switch build's fixed settings, compiled in and applied before
    // katamari.toml, which holds only the player's options (a key added there still overrides these: test runs).
    std::string_view BuiltInConfig() const override {
#if defined(KATAMARI_BUILTIN_CONFIG)
        return kKatamariBuiltInConfig;
#else
        return {};
#endif
    }
    // Without a katamari.toml next to the NRO, the player's default one is written there.
    std::string_view DefaultConfigFile() const override {
#if defined(KATAMARI_BUILTIN_CONFIG)
        return kKatamariPlayerConfig;
#else
        return {};
#endif
    }


    // void OnPostSetup() override {
    //     rex::discord_rpc::Presence rpc;

    //     rpc.details_ = "";
    //     rpc.state_ = "";
    //     rpc.large_image_key_ = "e242d6b6-c34e-47a1-8c2a-5297fe33bce7";
    //     rpc.large_image_text_ = "renut";

    //     //rex::discord_rpc::Start(Application ID, Settings);
    //     rex::discord_rpc::Start("1520303728047951892", rpc);

    //     rex::cvar::LoadConfig("renut.toml");
    // }

    // blur-nx (2026-11-18): the game menu's fonts (the console's own shared font) in the SDK drawer's atlas.
    void OnConfigureFonts(ImFontAtlas* atlas) override { blur::AddGameMenuFonts(atlas); }

    void OnCreateDialogs(rex::ui::ImGuiDrawer* drawer) override {
#if BANJO_RENUT_RENDERER
        // katamari-nx (2026-11-01): the app's dialogs draw with the ImGui inside this executable, whose context only
        // Renut's overlay drawer creates; under the SDK's presenter (banjo_renderer = "emulated") they would draw into
        // no context at all. The emulated GPU is a reference image: no overlays.
        if (!banjo::renut_gpu::Active()) return;
#endif
        // Port 430 (2026-11-30; Theft4-NX's U22): the SDK's debug overlay (F3, the "Debug" window) drew an empty
        // window: nothing gave it the game's frame statistics (SetGuestFrameStats had no caller). Renut's own (one game
        // frame = one D3DDevice_Swap). UI only.
        SetGuestFrameStats([] {
            const renut::frame_stats::Snapshot snap = renut::frame_stats::Get();
            rex::ui::FrameStats f;
            f.fps = snap.fps;
            f.frame_time_ms = snap.frame_ms;
            f.frame_count = snap.fps > 0.0 ? 1 : 0;
            return f;
        });
        //drawer->AddDialog(new FpsOverlayDialog(drawer));
        fps_dialog_ = std::make_unique<FpsOverlayDialog>(drawer);
        fps_dialog_->fpsManager = &fpsManager;
        fpsManager.showFPS = REXCVAR_GET(banjo_show_fps);  // banjo-nx (2026-10-21)
        fpsManager.GetCreateCounter("Shown");  // port 196 (S4ep1-nx's): made here, before the display thread ticks it
        drawer->AddDialog(fps_dialog_.get());
        drawer->AddDialog(new RenuLogOverlayDialog(drawer));
#if REX_PLATFORM_SWITCH
        // S4ep2-XBLA-nx (s4ep2_capture_combo): L3 + R3 asks for a frame capture (nothing without s4ep2_frame_capture).
        if (REXCVAR_QUERY(bool, s4ep2_capture_combo) && REXCVAR_QUERY(bool, s4ep2_frame_capture))
          rex_switch_capture_combo = [] { renut::gpu::S4CaptureRequest(0, "button (L3 + R3)"); };
#endif
        // CPU/GPU profiler window ported from UnleashedRecomp (F5 / banjo_show_profiler).
        profiler_dialog_ = std::make_unique<ProfilerOverlayDialog>(drawer);
        drawer->AddDialog(profiler_dialog_.get());
        // S4ep2-XBLA-nx (2026-11-19): the shaders prepared before the game (s4ep2_prepare_shaders_list); no frame asked
        // for unless that runs (Switch builds only).
        RegisterShaderPrepScreen(drawer);
        // blur-nx (2026-11-18, the user's request): the game menu. Attached for good (its constructor adds it), it
        // asks for no ImGui frame while closed (WantsFrame), so the drawer builds none for it then.
        game_menu_ = std::make_unique<blur::GameMenuDialog>(drawer, config_path(), [this] { return runtime(); },
                                                            [this] { return immediate_drawer(); });
        startup_dialog_ = std::make_unique<watchdogs::WatchDogsStartupDialog>(
            drawer, [this] { return immediate_drawer(); });
#if !REX_PLATFORM_SWITCH
        path_wizard_ = new PathSetupWizard(drawer);
        drawer->AddDialog(path_wizard_);

        // Keyboard & mouse: the window exists by the time dialogs are created,
        // so this is where the host-side listener gets attached.
        mnk_dialog_ = std::make_unique<MnkControlsDialog>(drawer);
        drawer->AddDialog(mnk_dialog_.get());
        renut::mnk::AttachWindow(window());
#endif
    }

    // Native renderer: with masseffect_renderer_native = true the graphics system is the app's own
    // (src/me, from masseffect-nx) and the emulated Xenos GPU plugin is not loaded (ReXApp only loads it
    // when config.graphics is empty).
    void OnPreSetup(rex::RuntimeConfig& config) override {
        REXLOG_INFO("[watchdogs] Watch Dogs TU4 (555308B7, v0.0.4.6) build={} profile={}",
                    RexAppBuildStamp(), REXCVAR_GET(profile));
        banjo::ApplyMasterSwitches();
#if REX_PLATFORM_SWITCH
        // Before the Vulkan device exists (the graphics system creates it after this). Mesa's own disk cache
        // (fossilize file on the SD card) duplicates the renderer's pipeline cache file, and on the console its
        // writer thread held the cache lock during slow SD writes while the ring thread, in the middle of a
        // vkCreateGraphicsPipelines, waited on that lock for its lookup (switch stall dumps). Same pipelines.
        if (banjo::EnhancementActive(banjo::EnhancementGroup::kNonCpu, REXCVAR_GET(banjo_mesa_disk_cache_off))) {
            setenv("MESA_SHADER_CACHE_DISABLE", "true", 1);
        }
        // banjo_gpu_zcull_greater: the driver reads NVK_ZCULL once, at its first render pass.
        if (banjo::EnhancementActive(banjo::EnhancementGroup::kNonCpu, REXCVAR_GET(banjo_gpu_zcull_greater))) {
            setenv("NVK_ZCULL", "greater", 1);
        }
        // Per-stage shader cache keys in NVK (the patched driver reads it at vkCreateDevice; an unpatched one ignores
        // it): a vertex or pixel shader already compiled for another pipeline is not compiled again. In this driver
        // the linked compile only drops vertex outputs the pixel shader does not read, so the image is the same.
        bool per_stage_cache = banjo::EnhancementActive(banjo::EnhancementGroup::kNonCpu,
                                                        REXCVAR_GET(masseffect_nvk_cache_per_stage));
#if BANJO_RENUT_RENDERER
        // banjo_renut_linked_stages (package 26): not with Renut's renderer. Per-stage keys compile each stage without
        // the other (disable_lto), which banjo-nx's translator allows for by pruning the vertex outputs itself; Renut's
        // vertex shaders write every output (zeros for the unused ones), and only the linked compile drops the ones the
        // pixel shader does not read.
        if (per_stage_cache && banjo::renut_gpu::Active() &&
            banjo::EnhancementActive(banjo::EnhancementGroup::kNonCpu, REXCVAR_GET(banjo_renut_linked_stages))) {
            per_stage_cache = false;
        }
#endif
        if (per_stage_cache) {
            setenv("NVK_SWITCH_STAGE_CACHE", "1", 1);
        }
        // banjo_gpu_boost (from sa2-nx): the official handheld GPU profile; switch_apm.cpp logs what it did on stderr
        // (rex_stderr.log) and requests nothing when docked.
        if (banjo::EnhancementActive(banjo::EnhancementGroup::kNonCpu, REXCVAR_GET(banjo_gpu_boost))) {
            RexSwitchApmRequestGpuMhz(460);
            // Port 395 (Gears-NX, 2026-11-27): on a thread of its own (switch_apm_on_thread): its StillMemoryDuring poll
            // held the start about 1.5 s before the window was made. Joined at OnShutdown (std::thread::detach throws
            // ENOSYS on the Switch).
            if (REXCVAR_GET(switch_apm_on_thread))
                apm_thread_ = std::thread([] { RexSwitchApmApply(); });
            else
                RexSwitchApmApply();
        }
#endif
#if BANJO_RENUT_RENDERER
        if (banjo::renut_gpu::Active()) {
            // No SDK graphics system and no GPU plugin: the renderer is the app's (detached mode).
            renut::gpu::ConfigureRuntime(config);
            banjo::profiler::SetRendererInfo("Renut native (Direct3D level, plume)", "");
            return;
        }
#endif
        if (me::native::Enabled()) {
            config.graphics = me::native::CreateGraphicsSystem();
            banjo::profiler::SetRendererInfo("Native Vulkan (PM4 ring)", "");
        }
    }

#if BANJO_RENUT_RENDERER
    // Renut's renderer draws the SDK's ImGui through its own plume drawer, and resizes its swapchain itself.
    std::unique_ptr<rex::ui::ImmediateDrawer> OnCreateImmediateDrawer() override {
        if (banjo::renut_gpu::Active()) return renut::gpu::CreateOverlayDrawer();
        return rex::ReXApp::OnCreateImmediateDrawer();
    }
    void OnWindowPixelSizeChanged(uint32_t pixel_width, uint32_t pixel_height) override {
        rex::ReXApp::OnWindowPixelSizeChanged(pixel_width, pixel_height);
        if (banjo::renut_gpu::Active()) renut::gpu::OnWindowResized();
    }
    // The window exists here (the path wizard is drawn before the game starts): Renut's renderer comes up first.
    void StartRenutRenderer() {
        if (banjo::renut_gpu::Active())
            renut::gpu::StartRenderer(app_context(), [this] { return imgui_drawer(); });
    }
#else
    void StartRenutRenderer() {}
#endif

    void OnLoadXexImage(std::string& xex_image) override {
        auto* rt = runtime();
        if (!rt) return;
        std::error_code ec;
        const auto& upd = rt->update_data_root();
        const auto& game = rt->game_data_root();
        if (!upd.empty() && std::filesystem::is_regular_file(upd / "disc001" / "game.xex", ec)) {
            xex_image = "update:\\disc001\\game.xex";
        } else if (!upd.empty() && std::filesystem::is_regular_file(upd / "game.xex", ec)) {
            xex_image = "update:\\game.xex";
        } else if (!upd.empty() && std::filesystem::is_regular_file(upd / "disc002" / "game.xex", ec)) {
            xex_image = "update:\\disc002\\game.xex";
        } else if (!game.empty() && std::filesystem::is_regular_file(game / "game.xex", ec)) {
            xex_image = "game:\\game.xex";
        }
        REXLOG_INFO("[watchdogs] Selected entrypoint XEX: {}", xex_image);
    }

    void OnPostSetup() override {
        REXLOG_INFO("[build] {}", RexAppBuildStamp());  // port 193 (TFU-nx's): ties this log to its build
        // blur-nx (2026-11-17, #220; renut-ultimate port 151): the small-block arena, blur_small_alloc_mb (32 MB by
        // default, Blur's size; 0 in a game's toml turns it off). Before the DLC install, as Blur has it.
        blur::small_alloc::Enable();
        MountWatchDogsDiscLayers();
        if (runtime()) {
            watchdogs::RegisterExtraThunks(runtime()->function_dispatcher());
        }
        // katamari-nx (2026-10-31): DLC packages in the "dlc" folder next to the NRO / exe installed before the game
        // starts (reNut upstream's installer, renut_engine/dlc_install.cpp, as banjo-nx does).
        renut::dlc::InstallPackages(runtime());
        // One log line with every enhancement and whether it is active (src/cpu/banjo_enhancements.h).
        banjo::LogEnhancements();
        // PC: function-level CPU profile (banjo_pc_profile_s = N seconds per report; 0 = off; from futari-nx).
        banjo::pc_profiler::Start();
        // Switch: per-thread CPU accounting, the optional sampler and the stall watchdog.
        banjo::profiler::Start();
        // PNG captures of the game image for testing (nfsmw_captura_cada_s = N seconds; 0 = off). Taken from
        // the presenter, so no overlay or window can cover them.
#if BANJO_RENUT_RENDERER
        // Renut's renderer has no SDK presenter: its own Present reads the frame back (banjo_renut_capture.h).
        if (banjo::renut_gpu::Active()) {
            nfsmw::captura::Arrancar(nfsmw::captura::Capturador(
                [](rex::ui::RawImage& image) { return renut::gpu::CaptureFrame(image); }));
        } else
#endif
        nfsmw::captura::Arrancar([this]() -> rex::ui::Presenter* {
            const auto* rt = runtime();
            const auto* graphics = rt ? rt->graphics_system() : nullptr;
            return graphics ? graphics->presenter() : nullptr;
        });
#if !REX_PLATFORM_SWITCH
        // Sampling CPU profiler for PC tests (nfsmw_perfil_pc_desde_s; off by default).
        nfsmw::perfil_pc::Arrancar();
#endif
        // The PGO-instrumented build (BANJO_PGO=generate) saves its counts to pgo/ every 2 minutes (nothing otherwise).
        banjo::pgo::Start();
        // Port 395 (Gears-NX): the runtime census's "[census]" lines come with Renut's 10 s line, which the emulated GPU
        // (banjo_renderer = "emulated") never runs: with Renut off and banjo_diag_runtime_census on, a thread of its own
        // reports them every 10 s (CG-13's census of a game on the emulated GPU).
        bool renut_active = false;
#if BANJO_RENUT_RENDERER
        renut_active = banjo::renut_gpu::Active();
#endif
        if (!renut_active && REXCVAR_GET(banjo_diag_runtime_census)) {
            census_reporter_ = std::thread([this] {
                auto next = std::chrono::steady_clock::now();
                while (!census_stop_.load(std::memory_order_relaxed)) {
                    next += std::chrono::seconds(10);
                    while (!census_stop_.load(std::memory_order_relaxed) && std::chrono::steady_clock::now() < next)
                        std::this_thread::sleep_for(std::chrono::milliseconds(200));
                    if (!census_stop_.load(std::memory_order_relaxed)) banjo::CodegenChecksReport(10);
                }
            });
        }
    }

    // The PGO-instrumented build saves its counts when the game loses focus (HOME menu): it may be closed from there.
    void OnWindowFocusChanged(bool focused) override {
        if (!focused) banjo::pgo::DumpNow();
    }

    void OnShutdown() override {
        // Port 269 (2026-11-24, the Peggle 2 session's finding): the app's own dialogs go first, while the SDK's
        // ImGuiDrawer still exists. ReXApp::OnDestroy frees the drawer right after OnShutdown, and these members
        // were destroyed only later, in the app's destructor: each ImGuiDialog destructor calls the freed drawer's
        // RemoveDialog, and Peggle 1's normal quit (the game ending its title) faulted at 0x0 in
        // ImGui::IsAnyMouseDown (~GameMenuDialog -> ~ImGuiDialog -> ImGuiDrawer::ClearInput). The game menu first, as
        // Peggle's fix; the overlays the same way. OnDestroy runs this on the UI thread, where the overlay pump records
        // them (app_integration.cpp); port 159's close path runs it on a worker while the UI thread waits for it.
        if (startup_dialog_) {
            startup_dialog_->Stop();
            startup_dialog_.reset();
        }
        game_menu_.reset();
        profiler_dialog_.reset();
        fps_dialog_.reset();
        // Port 395 (Gears-NX): the census reporter and the APM thread (both empty unless started).
        census_stop_.store(true, std::memory_order_relaxed);
        if (census_reporter_.joinable()) census_reporter_.join();
        if (apm_thread_.joinable()) apm_thread_.join();
#if !REX_PLATFORM_SWITCH
        mnk_dialog_.reset();
#endif
#if BANJO_RENUT_RENDERER
        if (banjo::renut_gpu::Active()) renut::gpu::ShutdownRenderer();
#endif
        banjo::pc_profiler::Stop();
        nfsmw::captura::Parar();
#if !REX_PLATFORM_SWITCH
        nfsmw::perfil_pc::Parar();
#endif
        renut::mnk::DetachWindow();
        banjo::pgo::Stop();
    }

    // A game_root folder next to the executable is used when no path was given.
    // On the Switch that is sdmc:/switch/katamari-nx/game_root (the extracted disc).
    void OnConfigurePaths(rex::PathConfig& paths) override {
#if defined(KATAMARI_BUILTIN_CONFIG)
        // The player's settings file. Not renut.toml: the test builds' full one, left on an SD card, would override
        // every built-in setting.
        paths.config_path = rex::filesystem::GetExecutableFolder() / "watchdogs_nx.toml";
#endif
        if (paths.game_data_root.empty()) {
            const auto folder = rex::filesystem::GetExecutableFolder();
            std::error_code ec;
            if (!folder.empty()) {
                const std::vector<std::filesystem::path> play_candidates = {
                    folder / "game",
                    folder / "game" / "disc2",
                    folder / "game" / "Disc2",
                    folder / "disc2",
                    folder / "Disc2",
                    folder / "game_root",
                    folder / "game_root" / "disc2",
                    folder / "game_root" / "Disc2",
                };
                auto has_play_disc_files = [](const std::filesystem::path& dir) {
                    std::error_code fec;
                    return std::filesystem::is_regular_file(dir / "early_loc.xml", fec) ||
                           std::filesystem::is_regular_file(dir / "game.xex", fec);
                };
                for (const auto& cand : play_candidates) {
                    if (std::filesystem::is_directory(cand, ec) && has_play_disc_files(cand)) {
                        paths.game_data_root = cand;
                        break;
                    }
                    ec.clear();
                }
                if (paths.game_data_root.empty()) {
                    for (const char* name : {"game", "disc2", "game_root", "disc1"}) {
                        const auto extracted = folder / name;
                        if (std::filesystem::is_directory(extracted, ec)) {
                            paths.game_data_root = extracted;
                            break;
                        }
                        ec.clear();
                    }
                }
            }
        }
        if (paths.update_data_root.empty()) {
            const std::string upd_cvar = REXCVAR_GET(update_data_root);
            if (!upd_cvar.empty()) {
                paths.update_data_root = upd_cvar;
            } else {
                const auto folder = rex::filesystem::GetExecutableFolder();
                std::error_code uec;
                for (const char* uname : {"Update", "update"}) {
                    const auto cand = folder / uname;
                    if (std::filesystem::is_regular_file(cand / "game.xex", uec) ||
                        std::filesystem::is_regular_file(cand / "patch.dat", uec) ||
                        std::filesystem::is_regular_file(cand / "disc001" / "game.xex", uec)) {
                        paths.update_data_root = cand;
                        break;
                    }
                    uec.clear();
                }
            }
        }
        renut::dlc::SetUserDataRoot(paths.user_data_root);  // the folder the DLC installer checks for installed ones
    }

#if !REX_PLATFORM_SWITCH
    std::optional<rex::PathConfig> OnFinalizePaths(
        const rex::PathConfig& defaults,
        std::function<void(rex::PathConfig)> resume) override
    {
        StartRenutRenderer();
        auto resolve_update_root = [](rex::PathConfig& cfg) {
            if (!cfg.update_data_root.empty()) return;
            const std::string upd_cvar = REXCVAR_GET(update_data_root);
            if (!upd_cvar.empty()) {
                cfg.update_data_root = upd_cvar;
                return;
            }
            std::error_code uec;
            for (const char* uname : {"Update", "update"}) {
                const auto exe_upd = rex::filesystem::GetExecutableFolder() / uname;
                if (std::filesystem::is_regular_file(exe_upd / "game.xex", uec) ||
                    std::filesystem::is_regular_file(exe_upd / "patch.dat", uec) ||
                    std::filesystem::is_regular_file(exe_upd / "disc001" / "game.xex", uec)) {
                    cfg.update_data_root = exe_upd;
                    break;
                }
                uec.clear();
            }
        };
        auto run_startup = [this, resume, resolve_update_root](rex::PathConfig resolved) {
            resolve_update_root(resolved);
            renut::dlc::SetUserDataRoot(resolved.user_data_root);
            if (!startup_dialog_) {
                app_context().CallInUIThreadDeferred(
                    [resume, resolved = std::move(resolved)]() mutable { resume(std::move(resolved)); });
                return;
            }
            startup_dialog_->Begin(
                resolved,
                [this, resume](rex::PathConfig final_paths) {
                    app_context().CallInUIThreadDeferred([resume, final_paths = std::move(final_paths)]() mutable {
                        renut::dlc::SetUserDataRoot(final_paths.user_data_root);
                        resume(std::move(final_paths));
                    });
                },
                [this] { app_context().QuitFromUIThread(); });
        };
        // renut-ultimate (port 69, 2026-11-10, blur-nx): with no saved paths, a game folder given on the command line or
        // in the toml (or the game_root next to the executable) that holds default.xex is used as given, with no wizard.
        // Before, a new port's first PC run waited for a click on the path dialog, which looked like a hang right after
        // the swapchain was made. Saved paths still come first, as the wizard takes them (a player's own folders).
        std::error_code given_ec;
        const bool given = !defaults.game_data_root.empty() &&
                           (std::filesystem::is_regular_file(defaults.game_data_root / "game.xex", given_ec) ||
                            std::filesystem::is_regular_file(defaults.game_data_root / "default.xex", given_ec)) &&
                           !PathConfigStore::TryLoad(app_name_);
        if (!path_wizard_ || given) {
            run_startup(defaults);
            return std::nullopt;
        }
        path_wizard_->Init(app_name_, defaults, [run_startup](rex::PathConfig resolved) {
            run_startup(std::move(resolved));
        });
        return std::nullopt;
    }
#else
    std::optional<rex::PathConfig> OnFinalizePaths(
        const rex::PathConfig& defaults,
        std::function<void(rex::PathConfig)> resume) override
    {
        StartRenutRenderer();
        rex::PathConfig resolved = defaults;
        if (resolved.update_data_root.empty()) {
            const std::string upd_cvar = REXCVAR_GET(update_data_root);
            if (!upd_cvar.empty()) {
                resolved.update_data_root = upd_cvar;
            } else {
                std::error_code uec;
                for (const char* uname : {"Update", "update"}) {
                    const auto exe_upd = rex::filesystem::GetExecutableFolder() / uname;
                    if (std::filesystem::is_regular_file(exe_upd / "game.xex", uec) ||
                        std::filesystem::is_regular_file(exe_upd / "patch.dat", uec) ||
                        std::filesystem::is_regular_file(exe_upd / "disc001" / "game.xex", uec)) {
                        resolved.update_data_root = exe_upd;
                        break;
                    }
                    uec.clear();
                }
            }
        }
        if (!startup_dialog_) {
            return rex::ReXApp::OnFinalizePaths(resolved, std::move(resume));
        }
        renut::dlc::SetUserDataRoot(resolved.user_data_root);
        startup_dialog_->Begin(
            resolved,
            [this, resume](rex::PathConfig final_paths) {
                app_context().CallInUIThreadDeferred([resume, final_paths = std::move(final_paths)]() mutable {
                    renut::dlc::SetUserDataRoot(final_paths.user_data_root);
                    resume(std::move(final_paths));
                });
            },
            [this] { app_context().QuitFromUIThread(); });
        return std::nullopt;
    }
#endif

private:
    void MountWatchDogsDiscLayers() {
        auto* rt = runtime();
        auto* vfs = rt ? rt->file_system() : nullptr;
        if (!rt || !vfs) return;

        const auto& game_root = rt->game_data_root();
        const auto& update_root = rt->update_data_root();
        REXLOG_INFO("[watchdogs] game_data_root={} update_data_root={}",
                    game_root.string(), update_root.string());
        const auto parent_root = game_root.parent_path();
        const auto exe_dir = rex::filesystem::GetExecutableFolder();

        // Mount integrated TU4 Update/ (game.xex, patch.dat, patch.fat) at front of Partition1 so
        // game:\patch.dat and game:\patch.fat always override any older base disc files without manual TU install.
        std::vector<std::filesystem::path> update_layers;
        if (!update_root.empty()) {
            update_layers.push_back(update_root / "disc001");
            update_layers.push_back(update_root);
        }
        if (!exe_dir.empty()) {
            update_layers.push_back(exe_dir / "Update" / "disc001");
            update_layers.push_back(exe_dir / "Update");
            update_layers.push_back(exe_dir / "update");
        }
        for (const auto& udir : update_layers) {
            std::error_code ec;
            if (!std::filesystem::is_directory(udir, ec)) continue;
            if (!std::filesystem::is_regular_file(udir / "patch.dat", ec) &&
                !std::filesystem::is_regular_file(udir / "game.xex", ec)) {
                continue;
            }
            auto dev = std::make_unique<rex::filesystem::HostPathDevice>(
                "\\Device\\Harddisk0\\Partition1", udir, true);
            if (dev->Initialize() && vfs->RegisterDeviceFront(std::move(dev))) {
                REXLOG_INFO("[watchdogs] Mounted TU4 Update layer (front) {} -> \\Device\\Harddisk0\\Partition1",
                            udir.string());
                break;
            }
        }

        const std::vector<std::filesystem::path> candidates = {
            game_root / "installation1",
            game_root / "installation2",
            parent_root / "disc1" / "installation1",
            parent_root / "disc1" / "installation2",
#if !REX_PLATFORM_SWITCH
            parent_root / "Disc1" / "installation1",
            parent_root / "Disc1" / "installation2",
#endif
            parent_root / "disc2" / "installation1",
            parent_root / "disc2" / "installation2",
            exe_dir / "game" / "installation1",
            exe_dir / "game" / "installation2",
            exe_dir / "game" / "disc1" / "installation1",
            exe_dir / "game" / "disc1" / "installation2",
            exe_dir / "disc1" / "installation1",
            exe_dir / "disc1" / "installation2",
#if !REX_PLATFORM_SWITCH
            exe_dir / "Disc1" / "installation1",
            exe_dir / "Disc1" / "installation2",
#endif
        };
        std::vector<std::string> mounted_canonical;
        for (const auto& dir : candidates) {
            std::error_code ec;
            if (!std::filesystem::is_directory(dir, ec)) continue;
            auto canon = std::filesystem::weakly_canonical(dir, ec);
            if (ec) canon = dir;
            std::string key = canon.generic_string();
#if REX_PLATFORM_SWITCH || defined(_WIN32)
            for (char& ch : key) {
                if (ch >= 'A' && ch <= 'Z') ch = char(ch - 'A' + 'a');
            }
#endif
            bool duplicate = false;
            for (const auto& prev : mounted_canonical) {
                if (prev == key) {
                    duplicate = true;
                    break;
                }
            }
            if (duplicate) continue;

            auto dev = std::make_unique<rex::filesystem::HostPathDevice>(
                "\\Device\\Harddisk0\\Partition1", dir, !REXCVAR_GET(allow_game_relative_writes));
            if (dev->Initialize() && vfs->RegisterDevice(std::move(dev))) {
                mounted_canonical.push_back(std::move(key));
                REXLOG_INFO("[watchdogs] Mounted multi-disc layer {} -> \\Device\\Harddisk0\\Partition1",
                            dir.string());
            } else {
                REXLOG_WARN("[watchdogs] Failed to mount multi-disc layer {}", dir.string());
            }
        }
    }

    std::string      app_name_;
#if !REX_PLATFORM_SWITCH
    PathSetupWizard* path_wizard_ = nullptr;
    std::unique_ptr<MnkControlsDialog> mnk_dialog_;
#endif
    std::unique_ptr<FpsOverlayDialog> fps_dialog_;
    std::unique_ptr<ProfilerOverlayDialog> profiler_dialog_;
    std::unique_ptr<blur::GameMenuDialog> game_menu_;  // blur-nx (2026-11-18)
    std::unique_ptr<watchdogs::WatchDogsStartupDialog> startup_dialog_;
    std::thread census_reporter_;  // port 395 (Gears-NX): the census under the emulated GPU (OnPostSetup)
    std::thread apm_thread_;       // port 395 (Gears-NX): the handheld GPU profile (OnPreSetup)
    std::atomic<bool> census_stop_{false};
};
