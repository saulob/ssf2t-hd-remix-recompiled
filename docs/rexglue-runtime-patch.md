# ReXGlue runtime and patches

The port runs on the [ReXGlue SDK](https://github.com/rexglue/rexglue-sdk), rebuilt from its pinned source with the patches
in `patches/rexglue-sdk`. `patches/rexglue-sdk/baseline.env` is the only place that names the release: version, tag, commit,
download hashes, the modules a program loads, links and ships, and the SHA-256 of every stock file. The Windows and Linux
scripts, CMake, code generation and packaging read it.

## Folders

| Folder | Content |
| --- | --- |
| `tools/rexglue/rexglue-sdk-<version>-<platform>.zip` | The official release archives, used only when their hash is the pinned one |
| `tools/rexglue/<version>/win-amd64`, `linux-amd64` | The extracted SDK, with the patched libraries and headers installed over the stock ones |
| `tools/rexglue/<version>/codegen-win-amd64` | The stock `rexglue.exe` and its modules, for code generation |
| `out/rexglue-sdk-<version>-<commit>` | The SDK source the patched modules are built from (`-linux` on Linux, or the project cache of UbuntuBuild). `SSF2T_SDK_SOURCE` names another folder |

Each release has folders of its own. Older ones, such as `tools/rexglue/0.15.0`, `out/rexglue-sdk-0.15.0-*` and the
`tools/rexglue/win-amd64` of ReXGlue 0.10, are not read, are never deleted by the scripts, and can be deleted by hand.

Building the runtime on Windows needs `fxc.exe`, which comes with the Windows SDK: ReXGlue 0.16 compiles its Direct3D 12
shaders during the build. The scripts look for it before they download or compile anything. The new `zstd` and `smol-v`
sources come with the SDK source. Linux needs nothing new.

## Modules

ReXGlue is one library per module since 0.15, and all of them sit next to the program:

- `rexbase`, `rexppc`, `rexkernel`, `rexxam`, `rexxbdm`, `rexapp`, `rexfilesystem`, `rexapu`, `rexhid`, `rexui`, `rexgpu`;
- the implementations loaded by name: `rexgpu-xenos-d3d12` (Windows), `rexgpu-xenos-vulkan`, `rexgpu-xenos-null`,
  `rexapu-sdl3`, `rexhid-sdl3`, `rexhid-xinput` (Windows) and `rexui-sdl3`;
- `SDL3`, and `TracyClient` outside Release.

Debug files end in `d` and RelWithDebInfo files in `rd`. The program links `rexfilesystem`, `rexhid` and `rexui` directly;
the stock Windows SDK has no import library for them, so the patched build installs those too, with the one of `rexapu`. The patches change public
headers, so the modules, import libraries, static libraries and headers are installed together, and every configuration,
Debug included, needs the patched build.

## Checks

`tools/build-patched-rexruntime.ps1` and `.sh` record what they installed in `rexruntime-patch-<Config>.txt` in the SDK
folder: the baseline, the compiler, the build settings, the hash of every patch and the hash of every installed file.
`tools/build.ps1`, `tools/build.sh`, every CMake build and the packaging scripts check that record and refuse

- an SDK folder of another release, or one whose package files and headers name different releases;
- a stock, missing or altered library, import library or header;
- a runtime built from another baseline, compiler or patch series;
- a build folder whose libraries differ from the installed ones, or that holds a library of another configuration or of 0.10.

The build scripts repair what they can: they rebuild the runtime, copy the libraries again and delete the ones that do not
belong. They delete only known runtime names, and only in a CMake build folder of this repository.

Code generation is tied to the SDK as well. `generated/<image>/ssf2t-guest.stamp` holds the SDK version, its commit and the
identity of the code generator, so code from another release is stale. The runtime modules in the SDK folder are patched,
and `rexglue.exe` loads the ones beside it, so it runs from its own folder of stock files.

```powershell
.\tools\build-patched-rexruntime.ps1 -Check -Config Release -Staged build-release   # verify only
.\tools\build-patched-rexruntime.ps1 -Config Release      # rebuild and install; build.ps1 does it when needed
.\tools\build-patched-rexruntime.ps1 -Restore             # put the stock files back
.\tools\test-rexglue-runtime.ps1                          # the rules above, on a fixture SDK
.\tools\test-sdk-counterproofs.ps1                        # each rule removed in a copy, and the check that notices
.\tools\test-rexglue-0161.ps1                             # the generator and both images against 0.16.0; after a build
.\tools\test.ps1 -Filter rexglue-0160                     # every test of the 0.16 migration
.\tools\test.ps1 -Filter rexglue-0161                     # every test of the move to 0.16.1
.\tools\test.ps1 -Filter rexglue-0161-log-cleanup         # the log of the test runtimes, their handles and controller mappings
```

```sh
SDK=tools/rexglue/<version>/linux-amd64
tools/build-patched-rexruntime.sh --check $SDK --config Release --staged out/build/linux-amd64-release
tools/build-patched-rexruntime.sh $SDK --config Release
tools/build-patched-rexruntime.sh --list     # the patches applied on Linux, in order
tools/test-rexglue-stack.sh                  # the rules above, on a fixture SDK
tools/test-sdk-counterproofs.sh              # each rule removed in a copy, and the check that notices
```

## Patches

`NNNN-name.patch` applies on both platforms, `NNNN-name.windows.patch` and `NNNN-name.linux.patch` on one. They are applied
in number order with `git apply`. A dropped patch keeps its number, which is never used again, and is listed
[below](#patches-dropped-for-016). There are 76: 73 apply on Windows and 58 on Linux.

**0.10** is the number of the patch in this project's previous series, for ReXGlue 0.10.0; `new` patches have no counterpart
there. The series came from the [Crackdown PC port](https://github.com/saulob/crackdown-xbox360-recompiled), which carries the
same changes for ReXGlue 0.15, except 0074 to 0082 and 0084 to 0086, which were written for this port, and 0083, which comes
from the Hard Corps Uprising port. Setting a boolean setting to `false` restores the stock behaviour.

| Patch | Name | Platform | 0.10 | Change |
| --- | --- | --- | --- | --- |
| 0001 | physical-release-order | both | 0001 | A physical heap release frees its own view before the parent heap, so another thread cannot allocate over stale entries. |
| 0002 | d3d12-occlusion-query-results | Windows | 0011 | D3D12 occlusion query results are written when their submission completes. |
| 0003 | d3d12-adapter-preference | Windows | 0027 | The Graphics card setting and the high-performance GPU decide the D3D12 adapter. |
| 0004 | vulkan-device-preference | both | 0026 | The same for the Vulkan device. |
| 0005 | msaa-2x-host-log | both | 0028 | Logs whether the host supports 2x MSAA. |
| 0006 | perf-counter-batching | both | 0006 | Performance counters are read in batches. |
| 0007 | vblank-thread-sleep-until-due | both | 0003, 0006 | The vblank thread sleeps until the next vblank is due. |
| 0008 | vblank-thread-priority | Windows | 0006 | Raises the priority of the vblank thread. |
| 0009 | command-processor-waits | both | 0003 | The command processor waits for work instead of polling. |
| 0010 | wait-reg-mem-vblank-wake | both | 0025 | `WAIT_REG_MEM` on a vblank value is woken by the vblank. |
| 0011 | ui-repaint-with-guest-frames | both | 0029 | Overlays are repainted once per guest frame (reimplemented for the 0.15 UI system). |
| 0012 | gpu-draw-path | both | 0004 | `gpu.xenos.primitive_processor_cache_min_indices` and `gpu.xenos.clear_memory_page_state` default to the cheaper values. |
| 0013 | critical-section-idle-spin | both | 0006 | Guest critical sections poll briefly before a kernel wait. |
| 0014 | linux-command-thread-wait | Linux | 0019 | The idle command thread waits without the alertable flag. |
| 0017 | edram-dump-dirty-tiles | both | 0008 | A resolve dumps only the EDRAM tiles drawn since the last dump. |
| 0018 | guest-fence-wake | both | 0009 | Memory writes of the command processor wake host waiters (see [GPU waits](#gpu-waits)). |
| 0019 | d3d12-submissions | Windows | 0011 | D3D12 submits early only while fewer than three submissions are in flight. |
| 0022 | d3d12-edram-dump-dirty-tiles | Windows | 0014 | D3D12 half of 0017. |
| 0023 | vulkan-submissions-and-occlusion | both | 0016 | Vulkan counterpart of 0019, with the occlusion query handling. |
| 0025 | vulkan-edram-dump-dirty-tiles | both | 0018 | Vulkan half of 0017. |
| 0026 | resolve-copy-into-textures | both | 0022 | `gpu.xenos.resolve_copy_into_textures`: a resolve is copied straight into the textures that sample it. |
| 0027 | d3d12-resolve-copy-into-textures | Windows | 0023 | D3D12 half of 0026. |
| 0028 | vulkan-resolve-copy-into-textures | both | 0024 | Vulkan half of 0026. |
| 0029 | resolve-deferred-writeback | both | 0030 | `gpu.xenos.resolve_defer_writeback`: above the original resolution, a resolve kept only in its texture is written back to memory when something needs it. |
| 0030 | d3d12-resolve-deferred-writeback | Windows | 0031 | D3D12 half of 0029. |
| 0031 | vulkan-resolve-deferred-writeback | both | 0032 | Vulkan half of 0029. |
| 0032 | internal-render-scale | both | 0036 | `gpu.xenos.internal_render_scale` (100, 75 or 50): render targets below the render resolution. |
| 0033 | d3d12-internal-render-scale | Windows | 0037 | D3D12 half of 0032. |
| 0034 | vulkan-internal-render-scale | both | 0038 | Vulkan half of 0032. |
| 0035 | vulkan-occlusion-query-results | both | 0016 | Vulkan occlusion query results are written when their submission completes. |
| 0036 | quiet-expected-file-probe-misses | both | 0039 | Expected misses of a file probe are logged at debug level. |
| 0037 | sdl-video-failure-guidance | Linux | 0047 | When SDL video cannot start, stderr names the SDL error and the display variables. |
| 0038 | command-processor-progress-wake | both | 0049 | The read pointer and scratch register writebacks also wake host waiters. |
| 0039 | d3d12-occlusion-query-index-reuse | Windows | 0011 | An occlusion query index is reused only after the query that held it has its result. |
| 0040 | gpu-draw-state-memo | both | 0044 | `gpu.xenos.gpu_draw_state_memo`: a draw that claims the same render target ranges as the one before skips the ownership walk. Also defines `gpu.xenos.gpu_skip_unchanged_constant_writes` (0048). Adapted from Unowa001/crackdown-recomp. |
| 0041 | d3d12-async-submission | Windows | 0045 | `gpu.d3d12.async_submission`, `gpu.d3d12.async_submission_draws`: a thread of its own replays, executes and fences the recorded command lists. Adapted from Unowa001/crackdown-recomp. |
| 0042 | d3d12-draw-state-memo | Windows | 0041, 0042 | D3D12 half of 0040: a draw without transfers or clears skips the transfer pass, and sampler parameters are recomputed only when their inputs changed. Adapted from Unowa001/crackdown-recomp. |
| 0043 | d3d12-host-threads-avoid-cpu0 | Windows | 0052 | `gpu.d3d12.gpu_host_threads_avoid_cpu0`: with 8 or more logical CPUs the GPU threads stay off CPUs 0 and 1. Adapted from Unowa001/crackdown-recomp. |
| 0044 | imgui-mouse-cursors | both | 0046 | Applies the cursor shape ImGui asks for, such as the hand over a link. |
| 0045 | input-activity-callback | both | 0048 | A callback reports each device whose input state changed. |
| 0047 | gpu-plugin-thinlto | Windows | 0056 | ThinLTO for the GPU modules in Release. |
| 0048 | d3d12-unchanged-constant-writes | Windows | 0057 | A constant rewritten with the value it already has keeps the uploaded buffers, bindings and sampler state. |
| 0049 | texture-cache-resolve-target-index | Windows | 0058 | A resolve finds its textures through an index by base page instead of scanning every texture. |
| 0050 | d3d12-per-draw-loops | Windows | 0059 | Vertex buffer invalidation and constant uploads work on runs instead of single entries. |
| 0051 | recompiled-module-unload-key | both | new | A user module is unloaded under the key it was loaded with. |
| 0052 | host-fp-exception-mask | both | new | Guest floating point control writes and calls keep the host exceptions masked. |
| 0053 | sdl-input-hotplug-and-rumble-safety | both | new | Duplicate controller events and a controller that cannot be opened are ignored; rumble stops on focus loss, removal and shutdown. |
| 0054 | xam-zero-size-profile-settings | both | new | Zero-size profile settings are read and written safely, and a short buffer reports the size it needs. |
| 0055 | profile-and-content-atomic-io | both | new | Profile, content header and achievement files are replaced atomically; a damaged achievement entry does not discard the others. |
| 0056 | xdbf-bounds-validation | both | new | XDBF headers, tables and blocks are checked against the file size. |
| 0057 | local-user-display-names | both | 0054 | `kernel.local_player_1_name` to `kernel.local_player_4_name`: the names of the local users, without changing the save folders. |
| 0058 | ui-export-image-decode | both | new | Exports the PNG decoder of the UI module; the launcher and overlays decode their artwork with it. |
| 0059 | filesystem-open-xex-title-xdbf | both | new | Reads a title's XDBF from its XEX without loading the title; the launcher's Achievements page uses it. |
| 0060 | ui-window-state-getters | both | new | The UI system reports the minimized, fullscreen and content scale state. |
| 0061 | sdl3-skip-elf-linker-options-for-msvc-targets | Windows | new | SDL3 builds with Clang for the MSVC target (submodule file). |
| 0063 | xam-content-create-opens-undeletable-content | both | new | Existing content that cannot be deleted is opened instead of failing the save. |
| 0064 | ui-serve-posts-dispatches-window-events | both | new | The UI thread dispatches window events while the title stops, so the window keeps answering. |
| 0065 | nt-file-io-writes-status-block-on-error | both | new | A failed file read or write fills in its status block. |
| 0066 | sdl3-input-pump-does-not-wait-for-ui-thread | both | new | The SDL input driver does not wait for the UI thread, which could deadlock on a focus change. |
| 0067 | present-thread-redraws-overlays-without-title-frames | both | new | Overlays keep their own rate while the title produces no frames. |
| 0068 | nt-file-io-reports-pending-on-async-handles | both | new | A successful asynchronous file request reports `STATUS_PENDING`. |
| 0069 | ui-no-sdk-developer-overlays | both | new | The SDK's developer overlays and their hotkeys are not registered. |
| 0070 | xam-wsa-wait-all-maps-to-wait-type | both | new | A guest wait for any of its socket events no longer waits for all of them. |
| 0074 | local-player-slots-and-guest-signin | both | 0053 | `hid.input_keyboard_own_user`: the keyboard keeps user 0 and controllers start at user 1. Users 1 to 3 sign in as offline guests while a controller feeds them. |
| 0075 | ui-title-draws-achievement-toast | both | new | Removes the SDK's English unlock notification; the port draws its own localized one. |
| 0076 | guest-clock-ratio-change-ordering | both | 0040 | The guest clock never goes back when its ratio changes during a read on another thread. |
| 0077 | xma-disabled-context-is-not-decoded | both | new | The XMA decoder checks again, under the lock of a context, that the title has not just disabled or released it, and a released context is no longer enabled. |
| 0078 | audio-worker-does-not-sleep-after-a-timeout | both | new | After a pause of the device the audio worker answers the first played frame at once, not up to 500 ms later. |
| 0079 | sdl3-audio-reads-the-channels-of-the-output | both | new | A stereo output behind PulseAudio or PipeWire is opened with 2 channels, so it gets the same stereo fold and level as on Windows. A 5.1 output keeps its 6 channels on every backend. |
| 0080 | crash-address-text-length | Linux | new | A crash report names the guest address and thread, without stack bytes after the text (libstdc++ 13). |
| 0081 | sdl3-builds-the-2d-renderer | both | new | SDL3 is built with SDL_Renderer (Direct3D 11 on Windows, OpenGL and OpenGL ES 2 on Linux, software on both), which the launcher draws with. The stock SDL3 has no renderer at all. |
| 0082 | sdl3-audio-logs-the-output | both | new | One log line each time the audio device opens: backend, channels asked for and opened, layout, rate and format of the device, and who mixes down. It replaces the line of 0.16 that prints the device name, which can carry a personal name into a bug report. |
| 0083 | present-vsync-follows-tearing | both | new | VSync off presents at once again, although `gpu.vsync` stays on for the guest's 60 Hz. VSync on shows whole frames, and with Direct3D 12 the newest one replaces a frame that was not shown yet. |
| 0084 | gpu-startup-and-device-loss-diagnostics | both | new | Log lines for the graphics device, each swap chain setup and a lost device (see [Graphics lines in the log](#graphics-lines-in-the-log)). Vulkan half and the shared code. |
| 0085 | d3d12-startup-and-device-loss-diagnostics | Windows | new | Direct3D 12 half of 0084. |
| 0086 | unregister-waits-for-the-running-callback | both | new | A render driver client is gone only when its callback is not running (see [Audio engine](#audio-engine)). |

### Review for 0.16

Every patch was compared with the source of 0.16.0: 49 are kept (`KEEP`), 21 were rewritten for the new code
(`ADAPT`), 3 keep only the part 0.16 lacks (`PARTIALLY_UPSTREAM`), 3 are new and 10 were dropped. Paths are below `src/` unless they name another folder. **Needs** lists the
patches whose code this one builds on; patches that share a file also depend on the number order. Under **Protected by**,
`build` means no test of its own: the patch is only checked by applying the series, compiling it and the recorded hashes. An
`SDK unit test in the patch` belongs to ReXGlue's own suite, which this project does not run.

| Patch | Status | Files | 0.16 and why the patch is still needed | Needs | Protected by |
| --- | --- | --- | --- | --- | --- |
| 0001 | KEEP | `kernel/memory`, `kernel/physical_heap_observer` | No equivalent. 0.16 changed other parts of the file (GPU write watches, the Linux address reservation). | - | physical_heap_stress |
| 0002 | KEEP | `gpu/xenos/d3d12/command_processor` | No equivalent. | - | build |
| 0003 | KEEP | `gpu/xenos/host/d3d12/d3d12_provider` | No equivalent. 0.16 dropped unused code in the file. | - | graphics_adapter (the port's side) |
| 0004 | KEEP | `gpu/xenos/host/vulkan/vulkan_provider` | No equivalent. | - | graphics_adapter (the port's side) |
| 0005 | KEEP | `gpu/xenos/d3d12/render_target_cache`, `gpu/xenos/vulkan/render_target_cache` | No equivalent. | - | log_filter (the line) |
| 0006 | KEEP | `base/perf/counter` | No equivalent. | - | build |
| 0007 | KEEP | `gpu/xenos/xenos_graphics_driver_base` | No equivalent. The vblank change of 0.16 is elsewhere: it ends the spin of the guest wait, not of this thread. | - | build |
| 0008 | KEEP | `gpu/xenos/xenos_graphics_driver_base` | No equivalent. | 0007 | build |
| 0009 | ADAPT | `gpu/xenos/command_processor` | 0.16 moved the wait into `WaitForRegisterOrMemory`; the change now lives there. | - | gpu_register_wake |
| 0010 | ADAPT | `gpu/xenos/command_processor`, `gpu/xenos/xenos_graphics_driver_base` | As 0009. 0.16 no longer spins for a vblank, but polls on a timer; this wakes the wait at the vblank. | 0007, 0009 | gpu_register_wake |
| 0011 | KEEP | `gpu/xenos/host/present_policy`, `gpu/xenos/host/presenter` | No equivalent. | - | SDK unit test in the patch |
| 0012 | KEEP | `gpu/xenos/xenos_settings` | 0.16 keeps the expensive defaults. | - | build |
| 0013 | KEEP | `kernel/xboxkrnl/xboxkrnl_rtl` | No equivalent. | - | build |
| 0014 | KEEP | `gpu/xenos/command_processor` | No equivalent. | 0009 | build |
| 0017 | ADAPT | `gpu/xenos/pipeline/render_target/cache` | No equivalent. Rebased on the 0.16 ownership walk. | - | build |
| 0018 | ADAPT | `gpu/xenos/CMakeLists.txt`, `gpu/xenos/command_processor`, `gpu/xenos/guest_wake` | No equivalent. Rebased on the 0.16 packet handlers. | - | gpu_fence_wait |
| 0019 | ADAPT | `gpu/xenos/d3d12/command_processor` | No equivalent. Rebased on the readback slots of 0.16. | - | d3d12_async_submission |
| 0022 | ADAPT | `gpu/xenos/d3d12/render_target_cache` | No equivalent. The 0.16 dump loop is shared code now. | 0017 | build |
| 0023 | ADAPT | `gpu/xenos/vulkan/command_processor` | 0.16 has the occlusion queries; the early submit rule stays. | - | build |
| 0025 | ADAPT | `gpu/xenos/vulkan/render_target_cache` | No equivalent. As 0022. | 0017 | build |
| 0026 | ADAPT | `gpu/xenos/draw_state`, `gpu/xenos/pipeline/render_target/cache`, `gpu/xenos/pipeline/texture/cache`, `gpu/xenos/xenos_settings` | No equivalent. 0.16 moved the texture loading out of the back ends. | - | build |
| 0027 | ADAPT | `gpu/xenos/d3d12/render_target_cache`, `gpu/xenos/d3d12/texture_cache` | No equivalent. | 0026 | build |
| 0028 | ADAPT | `gpu/xenos/host/vulkan/functions/device_1_0.inc`, `gpu/xenos/vulkan/deferred_command_buffer`, `gpu/xenos/vulkan/render_target_cache`, `gpu/xenos/vulkan/texture_cache` | No equivalent. | 0026 | build |
| 0029 | ADAPT | `gpu/xenos/pipeline/render_target/cache`, `gpu/xenos/pipeline/texture/cache`, `gpu/xenos/xenos_settings` | No equivalent. | 0026 | build |
| 0030 | ADAPT | `gpu/xenos/d3d12/command_processor`, `gpu/xenos/d3d12/render_target_cache`, `gpu/xenos/d3d12/texture_cache` | No equivalent. | 0027, 0029 | build |
| 0031 | ADAPT | `gpu/xenos/vulkan/command_processor`, `gpu/xenos/vulkan/render_target_cache`, `gpu/xenos/vulkan/texture_cache` | No equivalent. | 0028, 0029 | build |
| 0032 | ADAPT | `gpu/xenos/draw_state`, `gpu/xenos/pipeline/render_target/cache`, `gpu/xenos/pipeline/shader/dxbc_translator`, `gpu/xenos/pipeline/shader/spirv_translator`, `gpu/xenos/pipeline/texture/cache`, `gpu/xenos/xenos_settings` | No equivalent. The shader translators and `draw_state` were reorganized in 0.16. | - | global_feature_parity (the setting) |
| 0033 | ADAPT | `gpu/xenos/d3d12/command_processor`, `gpu/xenos/d3d12/pipeline_cache`, `gpu/xenos/d3d12/render_target_cache`, `gpu/xenos/pipeline/render_target/edram_dump_shader_dxbc` | No equivalent. The dump shaders have their own files in 0.16. | 0032 | build |
| 0034 | ADAPT | `gpu/xenos/pipeline/render_target/edram_dump_shader`, `gpu/xenos/vulkan/command_processor`, `gpu/xenos/vulkan/pipeline_cache`, `gpu/xenos/vulkan/render_target_cache` | No equivalent. As 0033. | 0032 | build |
| 0035 | PARTIALLY_UPSTREAM | `gpu/xenos/vulkan/command_processor` | 0.16 has the precise query and the readback barrier. Writing the results when the submission completes, without a wait, is still ours. | 0023 | build |
| 0036 | KEEP | `include/rex/filesystem/expected_miss`, `filesystem/file_system`, `kernel/xboxkrnl/xboxkrnl_io` | No equivalent. | - | build |
| 0037 | KEEP | `ui/sdl3/sdl3_ui_driver` | No equivalent. | - | build |
| 0038 | KEEP | `gpu/xenos/command_processor` | No equivalent. | 0018 | gpu_fence_wait, gpu_register_wake |
| 0039 | KEEP | `gpu/xenos/d3d12/command_processor` | No equivalent. | 0002 | build |
| 0040 | ADAPT | `gpu/xenos/pipeline/render_target/cache`, `gpu/xenos/xenos_settings` | No equivalent. 0.16 changed the ownership walk that this skips. | - | gpu_draw_state_memo |
| 0041 | ADAPT | `gpu/xenos/d3d12/command_processor`, `gpu/xenos/d3d12/deferred_command_list`, `gpu/xenos/host/d3d12/d3d12_settings` | No equivalent. Rebased on the 0.16 fences and readback slots. | 0019 | d3d12_async_submission |
| 0042 | ADAPT | `gpu/xenos/d3d12/command_processor`, `gpu/xenos/d3d12/render_target_cache` | No equivalent. As 0040. | 0040 | d3d12_sampler_memo, d3d12_transfer_short_circuit |
| 0043 | KEEP | `gpu/xenos/d3d12/command_processor`, `gpu/xenos/host/d3d12/d3d12_settings` | No equivalent. | 0041 | gpu_register_wake |
| 0044 | KEEP | `include/rex/ui/window`, `ui/imgui_host`, `ui/sdl3/sdl3_ui_driver`, `ui/ui_event`, `ui/ui_state`, `ui/ui_system`, `ui/window_settings` | No equivalent. | - | build |
| 0045 | KEEP | `include/rex/hid/input_system`, `hid/input_system` | No equivalent. | - | window_host |
| 0047 | KEEP | `gpu/xenos/CMakeLists.txt` | No equivalent. The flags cover the same two libraries. | - | build |
| 0048 | KEEP | `gpu/xenos/d3d12/command_processor` | No equivalent. | 0040 | build |
| 0049 | KEEP | `gpu/xenos/pipeline/texture/cache` | No equivalent. | 0026 | build |
| 0050 | PARTIALLY_UPSTREAM | `gpu/xenos/command_processor`, `gpu/xenos/draw_state` | The stencil loops are gone, so that part was dropped. | - | build |
| 0051 | KEEP | `kernel/module_registry` | No equivalent. | - | runtime_modules |
| 0052 | KEEP | `include/rex/ppc/context`, `kernel/function_dispatcher` | No equivalent. 0.16 only removed flush mode changes from generated loads and stores. | - | guest_arithmetic |
| 0053 | KEEP | `hid/sdl3/sdl3_input_driver` | No equivalent. | - | build |
| 0054 | KEEP | `xam/xam_user` | No equivalent. | - | build |
| 0055 | KEEP | `base/platform/file`, `xam/achievement_manager`, `xam/content_manager` | No equivalent. | - | achievement |
| 0056 | KEEP | `filesystem/xdbf` | No equivalent. | - | achievement |
| 0057 | KEEP | `include/rex/kernel/kernel_settings`, `include/rex/xam/user_display_name`, `include/rex/xam/user_profile`, `base/settings/aliases`, `xam/content_manager`, `xam/user_profile`, `xam/xam_module`, `xam/xam_user` | No equivalent. | - | player_name |
| 0058 | KEEP | `include/rex/ui/image_decode`, `ui/overlay/image_decode` | No equivalent. | - | build |
| 0059 | KEEP | `include/rex/filesystem/file_system_factory`, `filesystem/filesystem_module` | No equivalent. | - | achievement |
| 0060 | KEEP | `include/rex/ui/ui_system`, `ui/ui_event`, `ui/ui_state`, `ui/ui_system` | No equivalent. | - | SDK unit test in the patch |
| 0061 | KEEP | `thirdparty/sdl3/CMakeLists.txt`, `thirdparty/sdl3/cmake/macros.cmake` | 0.16 pins the same SDL3. | - | build |
| 0063 | KEEP | `xam/xam_content` | No equivalent. | - | SDK unit test in the patch |
| 0064 | KEEP | `ui/ui_system` | No equivalent. | - | lifecycle, title_thread_shutdown |
| 0065 | KEEP | `kernel/xboxkrnl/xboxkrnl_io` | No equivalent. | - | build |
| 0066 | PARTIALLY_UPSTREAM | `hid/sdl3/sdl3_input_driver` | 0.16 no longer waits for the UI thread either. Ours queues one pump at a time and is safe when the driver goes away first. | 0053 | build |
| 0067 | KEEP | `gpu/present_thread` | No equivalent. | - | build |
| 0068 | KEEP | `kernel/xboxkrnl/xboxkrnl_io` | No equivalent. | 0065 | SDK unit test in the patch |
| 0069 | KEEP | `ui/ui_system` | No equivalent. | - | console_removed |
| 0070 | KEEP | `xam/xam_net` | No equivalent. | - | build |
| 0074 | KEEP | `include/rex/hid/input_system`, `include/rex/xam/user_profile`, `hid/assignment`, `hid/input_internal`, `hid/input_system`, `xam/user_profile`, `xam/xam_user` | No equivalent. 0.16 added key chords beside it, untouched. | 0057 | player_name, keyboard |
| 0075 | KEEP | `ui/ui_event`, `ui/ui_state` | No equivalent. | - | achievement |
| 0076 | KEEP | `base/clock` | No equivalent. | - | guest_clock |
| 0077 | KEEP | `kernel/xma/context` | The XMA code is the same in 0.15 and 0.16. | - | xma_context, xma_context_without_0077 |
| 0078 | KEEP | `kernel/apu` | The audio worker is the same in 0.15 and 0.16. | - | audio_worker, audio_worker_without_0078 |
| 0079 | KEEP | `apu/sdl3/sdl3_audio_driver` | No equivalent. 0.16 changed only the log line in this file. | - | audio_driver, audio_driver_without_0079 |
| 0080 | KEEP | `kernel/memory` | No equivalent. | - | runtime_modules, crash_address, crash_address_without_0080 |
| 0081 | KEEP | `thirdparty/CMakeLists.txt` | 0.16 still turns the renderer off. | - | launcher_session |
| 0082 | ADAPT | `apu/sdl3/sdl3_audio_driver` | 0.16 logs the device by name; this line replaces it. | 0079 | audio_driver, audio_driver_without_0082 |
| 0083 | KEEP | `gpu/xenos/d3d12/d3d12_xenos_graphics_driver`, `gpu/xenos/host/d3d12/d3d12_presenter`, `gpu/xenos/host/present_policy`, `gpu/xenos/host/presenter`, `gpu/xenos/vulkan/vulkan_xenos_graphics_driver`, `gpu/xenos/xenos_graphics_driver_base` | No equivalent. The present policy of 0.16 still ties the interval to `gpu.vsync`. | 0011 | present_latency, present_latency_without_0083 |
| 0084 | NEW | `gpu/xenos/host/gpu_diagnostics`, `gpu/xenos/host/graphics_provider`, `gpu/xenos/host/presenter`, `gpu/xenos/host/vulkan/vulkan_device_fault`, `gpu/xenos/host/vulkan/vulkan_presenter`, `gpu/xenos/host/vulkan/vulkan_provider`, `gpu/xenos/vulkan/command_processor`, `gpu/xenos/xenos_graphics_driver_base` | 0.16 logs the Vulkan fault report; this keeps the first error and adds the device, swap chain and frame. | 0083 | gpu_diagnostics, report_graphics |
| 0085 | NEW | `gpu/xenos/d3d12/command_processor`, `gpu/xenos/host/d3d12/d3d12_presenter`, `gpu/xenos/host/d3d12/d3d12_provider` | 0.16 logs the reason of a removed device; as 0084, this keeps the first error and adds the device, swap chain and frame. | 0083, 0084 | gpu_diagnostics, report_graphics |
| 0086 | NEW | `kernel/apu` | 0.15 and 0.16 free the client while the audio worker may be in its callback. | - | audio_worker, audio_worker_without_0086, audio_worker_one_signal_for_all_mutant, ssf2_cjutr7 |

### Review for 0.16.1

0.16.1 changes 16 files of 0.16.0. Every patch was compared with them and applied, in order, on the clean source of the tag:
74 are kept (`KEEP`), 2 were rebased (`ADAPT`), none was dropped, merged or replaced, and none of their fixes is in the
release. The reasons and dependencies in the review for 0.16 still hold. 0044 on Windows and 0010 and 0084 on Linux apply
a few lines away from their stated position, as on 0.16.0, because patches of one platform come before them.

| Patch | Status | Platform | Files | 0.16.1 and the patch |
| --- | --- | --- | --- | --- |
| 0001 | KEEP | both | 2 | 0.16.1 changes none of its files. |
| 0002 | KEEP | windows | 2 | 0.16.1 changes none of its files. |
| 0003 | KEEP | windows | 1 | 0.16.1 changes none of its files. |
| 0004 | KEEP | both | 1 | 0.16.1 changes none of its files. |
| 0005 | KEEP | both | 2 | 0.16.1 changes none of its files. |
| 0006 | KEEP | both | 1 | 0.16.1 changes none of its files. |
| 0007 | KEEP | both | 1 | 0.16.1 changes none of its files. |
| 0008 | KEEP | windows | 1 | 0.16.1 changes none of its files. |
| 0009 | KEEP | both | 2 | 0.16.1 changes none of its files. |
| 0010 | KEEP | both | 3 | 0.16.1 changes none of its files. |
| 0011 | KEEP | both | 3 | 0.16.1 changes none of its files. |
| 0012 | KEEP | both | 1 | 0.16.1 changes none of its files. |
| 0013 | KEEP | both | 1 | 0.16.1 changes none of its files. |
| 0014 | KEEP | linux | 1 | 0.16.1 changes none of its files. |
| 0017 | KEEP | both | 2 | 0.16.1 changes none of its files. |
| 0018 | KEEP | both | 4 | 0.16.1 changes none of its files. |
| 0019 | KEEP | windows | 2 | 0.16.1 changes none of its files. |
| 0022 | KEEP | windows | 2 | 0.16.1 changes none of its files. |
| 0023 | KEEP | both | 2 | 0.16.1 changes none of its files. |
| 0025 | KEEP | both | 2 | 0.16.1 changes none of its files. |
| 0026 | KEEP | both | 6 | 0.16.1 changes none of its files. |
| 0027 | KEEP | windows | 4 | 0.16.1 changes none of its files. |
| 0028 | KEEP | both | 7 | 0.16.1 changes none of its files. |
| 0029 | KEEP | both | 5 | 0.16.1 changes none of its files. |
| 0030 | KEEP | windows | 5 | 0.16.1 changes none of its files. |
| 0031 | KEEP | both | 5 | 0.16.1 changes none of its files. |
| 0032 | KEEP | both | 11 | 0.16.1 changes none of its files. |
| 0033 | KEEP | windows | 5 | 0.16.1 changes none of its files. |
| 0034 | KEEP | both | 5 | 0.16.1 changes none of its files. |
| 0035 | KEEP | both | 2 | 0.16.1 changes none of its files. |
| 0036 | KEEP | both | 3 | 0.16.1 changes none of its files. |
| 0037 | KEEP | linux | 1 | 0.16.1 changes none of its files. |
| 0038 | KEEP | both | 1 | 0.16.1 changes none of its files. |
| 0039 | KEEP | windows | 1 | 0.16.1 changes none of its files. |
| 0040 | KEEP | both | 3 | 0.16.1 changes none of its files. |
| 0041 | KEEP | windows | 4 | 0.16.1 changes none of its files. |
| 0042 | KEEP | windows | 3 | 0.16.1 changes none of its files. |
| 0043 | KEEP | windows | 2 | 0.16.1 changes none of its files. |
| 0044 | KEEP | both | 8 | 0.16.1 changes none of its files. |
| 0045 | KEEP | both | 2 | 0.16.1 changes none of its files. |
| 0047 | KEEP | windows | 1 | 0.16.1 changes none of its files. |
| 0048 | KEEP | windows | 1 | 0.16.1 changes none of its files. |
| 0049 | KEEP | windows | 2 | 0.16.1 changes none of its files. |
| 0050 | KEEP | windows | 2 | 0.16.1 changes none of its files. |
| 0051 | KEEP | both | 1 | 0.16.1 changes none of its files. |
| 0052 | KEEP | both | 2 | 0.16.1 changes none of its files. |
| 0053 | KEEP | both | 1 | 0.16.1 changes none of its files. |
| 0054 | KEEP | both | 1 | 0.16.1 changes none of its files. |
| 0055 | KEEP | both | 3 | 0.16.1 changes none of its files. |
| 0056 | KEEP | both | 1 | 0.16.1 changes none of its files. |
| 0057 | KEEP | both | 9 | 0.16.1 changes none of its files. |
| 0058 | KEEP | both | 2 | 0.16.1 changes none of its files. |
| 0059 | KEEP | both | 3 | 0.16.1 changes none of its files. |
| 0060 | KEEP | both | 6 | 0.16.1 changes none of its files. |
| 0061 | KEEP | windows | 2 | 0.16.1 changes none of its files. |
| 0063 | ADAPT | both | 2 | Context only. 0.16.1 changed the line above it: the root name is copied before the asynchronous part. The rule for content that cannot be deleted is still ours. |
| 0064 | KEEP | both | 1 | 0.16.1 changes none of its files. |
| 0065 | KEEP | both | 1 | 0.16.1 changes none of its files. |
| 0066 | KEEP | both | 1 | 0.16.1 changes none of its files. |
| 0067 | KEEP | both | 1 | 0.16.1 changes none of its files. |
| 0068 | ADAPT | both | 2 | Context and line numbers only, in `tests/unit/kernel/files_test.cpp`, where 0.16.1 added tests. The change in the kernel is the same. |
| 0069 | KEEP | both | 1 | 0.16.1 changes none of its files. |
| 0070 | KEEP | both | 1 | 0.16.1 changes none of its files. |
| 0074 | KEEP | both | 11 | 0.16.1 changes none of its files. |
| 0075 | KEEP | both | 2 | 0.16.1 changes none of its files. |
| 0076 | KEEP | both | 1 | 0.16.1 changes none of its files. |
| 0077 | KEEP | both | 1 | 0.16.1 changes none of its files. |
| 0078 | KEEP | both | 1 | 0.16.1 changes none of its files. |
| 0079 | KEEP | both | 1 | 0.16.1 changes none of its files. |
| 0080 | KEEP | linux | 1 | 0.16.1 changes none of its files. |
| 0081 | KEEP | both | 1 | 0.16.1 changes none of its files. |
| 0082 | KEEP | both | 1 | 0.16.1 changes none of its files. |
| 0083 | KEEP | both | 7 | 0.16.1 changes none of its files. |
| 0084 | KEEP | both | 9 | 0.16.1 changes none of its files. |
| 0085 | KEEP | windows | 5 | 0.16.1 changes none of its files. |
| 0086 | KEEP | both | 2 | 0.16.1 changes none of its files. |

### Patches dropped for 0.16

| Patch | Name | Status | What replaces it in 0.16 |
| --- | --- | --- | --- |
| 0015 | render-target-transfer-performance | REMOVE | `GetOverwrittenRenderTargets` and `EstimateCoveredRectangle` find the rectangles a draw overwrites, and the transfers cut them out. |
| 0016 | render-target-stencil-regions | REMOVE | The same cutouts, with stencil transfers put off until something reads them, replace the stencil bits per tile. |
| 0020 | d3d12-render-target-transfers | REMOVE | D3D12 half of 0015; the shared code covers both back ends. |
| 0021 | d3d12-stencil-regions | REMOVE | D3D12 half of 0016. |
| 0024 | vulkan-render-target-transfers | REMOVE | Vulkan half of 0015. |
| 0046 | inline-bit-scan-forward | REMOVE | `rex/bit.h` has the function inline. |
| 0062 | glslang-find-python3 | REMOVE | The glslang pinned by 0.16 does not look for Python. |
| 0071 | command-processor-wait-cancellation | REMOVE | `WaitForRegisterOrMemory` returns on shutdown and its callers end without an error. |
| 0072 | gpu-readback-eviction-fence | REMOVE | `readback_policy.h` and `RetireReadbackSlot` hold a dropped buffer until its submission is done. |
| 0073 | d3d12-readback-eviction-fence | REMOVE | D3D12 half of 0072. |

### Patches of the 0.10 series that were not carried over

ReXGlue has these changes, or an equivalent, itself since 0.15:

| 0.10 | Name |
| --- | --- |
| 0002, 0050 | gpu-register-write-bulk-path, gpu-side-effect-free-register-ranges |
| 0010, 0035 | renderdoc-detect-loaded-only, cache-vulkan-swapchain-paint-pipeline |
| 0015 | windows-high-resolution-sleep |
| 0021 | posix-wait-multiple-contention |
| 0033 | stop-title-threads |
| 0034 | spirv-texture-exp-adjust |
| 0040 | lock-free-guest-clock (0076 keeps its ordering guarantee) |
| 0043 | shared-memory-fast-path |
| 0051 | draw-extent-scissor-signed-compare |

The upstream version also covers the timer queue of 0006 and the request ranges and draw extent of 0004. The settings
`ssf2t_d3d12_transfer_short_circuit` and `ssf2t_d3d12_sampler_memo` are gone; `gpu.xenos.gpu_draw_state_memo` controls both.

## Moving to another ReXGlue release

1. Update `baseline.env`: version, tag, commit, archive hashes, module lists and the `SHA256_` entries of the new archives.
2. Bring the series to the new source. Drop what the release already has and move it to a
   table of dropped patches, keep the other numbers, and keep the attribution lines of adapted patches.
3. Run `tools/codegen.ps1`: both images become stale because the stamp names the SDK.
4. Raise `kNetplayBuild` in `src/netplay/packet.h` when the generated code or the runtime can change the simulation.
5. Update the licenses in `packaging/licenses` and this page.
6. Run `tools/build.ps1` and `tools/test.ps1`. `tools/test-rexglue-runtime.ps1` replays both series on the pinned source
   when a build has fetched it.

## From 0.15 to 0.16

- The next `tools/build.ps1` or `tools/build.sh` downloads 0.16.0, builds the patched modules and regenerates both images. The
  code generator changed: `vrlb` is translated, and floating point loads and stores no longer change the flush mode.
- The pipeline files of 0.15 in the shader cache are not read, so the first session compiles the pipelines again. Nothing
  has to be deleted.
- `gpu.xenos.allow_invalid_fetch_constants` and `gpu.vulkan.cube_map_edge_filtering_off` no longer exist; a settings file that
  names them still loads. The new `gpu.xenos.vertex_math`, `gpu.xenos.texture_fetch` and
  `gpu.xenos.draw_resolution_scaled_texture_offsets` stay at the defaults of the release.

## From 0.16.0 to 0.16.1

| Change of the release | This port |
| --- | --- |
| `crnot`, `crclr`, `crset`, `crmove`, `rotld`, `mftbu` and the field mask of `mtfsf` in the code generator | Neither image has them. Each has 12 `mftb` and 5 `mtfsf 255`, which both releases translate alike. |
| The function scan expands short forms first, and the emitter revision is 10 | Both images are generated again. `tests/data/guest_code` holds a digest of the 0.16.0 code to compare them with. |
| `XamContentCreate` copies the root name before its asynchronous part | The game saves through it. It waits for the call before it uses the buffer again, so no damaged save is known. The save format and folders are the same. |
| `XamShowKeyboardUI` copies the default text before its asynchronous part | Neither image imports it. |
| An entry of the heap page table takes 8 bytes, not 16 | The tables have 617,504 entries, so they take 4.7 MiB instead of 9.4 MiB on both systems. This is counted from the source, not measured. The layout is in a public header: modules and headers of the two releases cannot be mixed. |
| `hlsl_translator` reads numbers without `std::from_chars` | Only the shader generator that runs while the SDK is built. |

- The next `tools/build.ps1` or `tools/build.sh` builds the patched modules, and `tools/codegen.ps1` regenerates both images.
- Saves, settings, `kNetplayBuild`, the online protocol and the service stay as they are.
- `Runtime build:` in the log names the loaded modules, the number of patches, the start of the runtime's fingerprint, the
  release that generated the game code and the images. `components=MIXED VERSIONS` means that they do not belong together.
- The source of the SDK takes its version from the git tag. The build stops when the checkout has no tag, and names the cause
  when `rexglue.exe` does not start.

## The log of the test runtimes

`tests/title_runtime_support.h` starts the runtime as the port does: without a log file of the runtime and without the optional
controller file. SDL's own mappings and the player's `hid_mappings_file` or `SDL_GAMECONTROLLERCONFIG` stay as they are.

- A suite that repeats the same work counts the log with `tests/log_digest.h` in place of printing it. It declares the lines
  that belong to the scenario and compares their number. Any other warning or error is printed at once and fails the suite.
- `ssf2t_dispatch_shutdown_tests` runs for 10 seconds in 4 processes, so the number of starts follows from the speed of the
  machine. Every start without game files writes one `no game_data_root` warning and one `Guest memory mapped` line. The suite
  checks both numbers against its starts, and the threads, handles and memory of the process at the end.
- `tests/owned_handles.h` closes what a test opened. A guest handle of 0 is not one of them: `CloseOwned` warns about it.

## Graphics lines in the log

Patches 0084 and 0085 write these at the default log level. A line about a setup is written again only when the setup
changes, not when the window is resized:

```text
DXGI adapter: <name> (vendor 0x10DE, device 0x2684) | dedicated | driver=32.0.15.6094 | dedicated memory=24142 MB | ...
Vulkan device: <name> (vendor 0x1002, device 0x73BF) | dedicated | driver=... | api=1.3.280 | ... | fault reports=yes
Swap chain: 2560x1440 | buffers=3 | format=... | present=... | vsync=off | tearing requested=yes supported=yes effective=yes
```

A lost device writes three error lines that start with `GPU device lost:`, once: the operation and the error, the guest and
presented frames with the last present and the video memory, and the swap chain. Later errors do not replace the first one. A
value the driver does not report is left out. Serial numbers and device UUIDs are not read. When a bug report has to leave out
the start of a long log, it repeats the graphics lines just before the failure.

## Audio engine

The game's XAudio mixes each period on two threads that meet at its end. In the game's own code the meeting works only while
both threads run at once, as on the console: a thread that the system pauses at the wrong moment never leaves, the other one
waits for it, and the sound stops while the game goes on. `src/audio_pass_hook.cpp` replaces that meeting on both images.

Patch 0086 covers the end of the engine. The game frees it right after it unregisters its render driver client, so
`APU::UnregisterClient` first lets a callback of that client finish. Each client has its own signal for that, so two
clients can leave at the same time.

The log and the crash report say what the engine does:

- `Runtime CPU:` has the processors of the PC, those the game may use, and who places its threads;
- `Audio engine: stands still while the game goes on, ...` comes at most four times in a session;
- `audio` in the last runtime state of a crash has the periods made, the time since the last one and the threads that wait.

## GPU waits

Patches 0018 and 0038 wake host threads waiting on a word the command processor wrote; `src/gpu_fence_wait.cpp` is the
waiter. Direct3D polls the GPU fence in a loop with no host wait in it, and `Swap` waits there for the flip of the frame
before, which holds until the next vblank, so the guest render thread otherwise spins through every frame on one
logical processor, with VSync on or off. The hook on the poll sleeps on the polled word instead (`WaitOnAddress`, or a
futex on Linux), for 2 ms at most before the guest re-checks. It covers the three waits on words the command processor
writes: fence, ring space and ring progress. The guest's conditions, memory and frame count do not change. The waits
on words the guest's own CPU code writes keep polling. Blocking turns itself off, with a warning in the log, if a word
proves not to be woken.

The `gpu_fence_wait` test compiles the fence writes and wakes from the patched command processor itself, so it checks
what the runtime does after an SDK update and not the text of a patch.

## Frame timing

Hard Corps Uprising's low-FPS catch-up (`game_delta_clock`) is not part of this port. That game advances its stage
scene from an accumulator that can be topped up by whole missed steps. This game calls its update with the literal
1/60 s once per main loop iteration, paced by the 60 Hz virtual vblank, so the only way to keep speed at low frame
rates would be to run the loop body more than once between presents, which needs a decoupled simulation and render.

The game's `Swap` puts its wait for the vblank in the command ring ahead of the packet that hands the picture over, so a
finished picture stayed on the guest side until the next vblank. `src/swap_present_order.cpp` queues the same wait behind
that packet, which is the order Direct3D's asynchronous swap has. The number of waits, the flips, the fences and the 60 Hz
pace do not change.
