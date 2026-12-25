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

Each release has folders of its own. Older ones, such as `tools/rexglue/win-amd64` and `out/rexglue-sdk-src` of ReXGlue
0.10, are not read and can be deleted by hand.

## Modules

ReXGlue 0.10 was one library, `rexruntime`, and one GPU plugin, `rexgpu-xenos`. ReXGlue 0.15 is one library per module, and
all of them sit next to the program:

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
```

```sh
SDK=tools/rexglue/<version>/linux-amd64
tools/build-patched-rexruntime.sh --check $SDK --config Release --staged out/build/linux-amd64-release
tools/build-patched-rexruntime.sh $SDK --config Release
tools/build-patched-rexruntime.sh --list     # the patches applied on Linux, in order
tools/test-rexglue-stack.sh                  # the rules above, on a fixture SDK
```

## Patches

`NNNN-name.patch` applies on both platforms, `NNNN-name.windows.patch` and `NNNN-name.linux.patch` on one. They are applied
in number order with `git apply`, and the numbers have no gaps. There are 83: 80 apply on Windows and 61 on Linux.

**0.10** is the number of the patch in this project's previous series, for ReXGlue 0.10.0; `new` patches have no counterpart
there. The patches for 0.15 were taken from the series of the
[Crackdown PC port](https://github.com/saulob/crackdown-xbox360-recompiled), which carries the same changes on this release,
except 0074 to 0082, which were written for this port, and 0083, which comes from the Hard Corps Uprising port. Setting a boolean setting to `false` restores the stock behaviour.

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
| 0015 | render-target-transfer-performance | both | 0005 | Render target transfers skip the rectangles a draw provably overwrites. |
| 0016 | render-target-stencil-regions | both | 0007 | Stencil bits are tracked per EDRAM tile. |
| 0017 | edram-dump-dirty-tiles | both | 0008 | A resolve dumps only the EDRAM tiles drawn since the last dump. |
| 0018 | guest-fence-wake | both | 0009 | Memory writes of the command processor wake host waiters (see [GPU waits](#gpu-waits)). |
| 0019 | d3d12-submissions | Windows | 0011 | D3D12 submits early only while fewer than three submissions are in flight. |
| 0020 | d3d12-render-target-transfers | Windows | 0012 | D3D12 half of 0015. |
| 0021 | d3d12-stencil-regions | Windows | 0013 | D3D12 half of 0016. |
| 0022 | d3d12-edram-dump-dirty-tiles | Windows | 0014 | D3D12 half of 0017. |
| 0023 | vulkan-submissions-and-occlusion | both | 0016 | Vulkan counterpart of 0019, with the occlusion query handling. |
| 0024 | vulkan-render-target-transfers | both | 0017 | Vulkan half of 0015. |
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
| 0046 | inline-bit-scan-forward | Windows | 0055 | `rex::bit_scan_forward` is inline, so the per-draw loops do not call it through the import table. |
| 0047 | gpu-plugin-thinlto | Windows | 0056 | ThinLTO for the GPU modules in Release. |
| 0048 | d3d12-unchanged-constant-writes | Windows | 0057 | A constant rewritten with the value it already has keeps the uploaded buffers, bindings and sampler state. |
| 0049 | texture-cache-resolve-target-index | Windows | 0058 | A resolve finds its textures through an index by base page instead of scanning every texture. |
| 0050 | d3d12-per-draw-loops | Windows | 0059 | Vertex buffer invalidation, constant uploads and stencil bits work on runs instead of single entries. |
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
| 0062 | glslang-find-python3 | Windows | new | glslang finds Python 3 with current CMake (submodule file). |
| 0063 | xam-content-create-opens-undeletable-content | both | new | Existing content that cannot be deleted is opened instead of failing the save. |
| 0064 | ui-serve-posts-dispatches-window-events | both | new | The UI thread dispatches window events while the title stops, so the window keeps answering. |
| 0065 | nt-file-io-writes-status-block-on-error | both | new | A failed file read or write fills in its status block. |
| 0066 | sdl3-input-pump-does-not-wait-for-ui-thread | both | new | The SDL input driver does not wait for the UI thread, which could deadlock on a focus change. |
| 0067 | present-thread-redraws-overlays-without-title-frames | both | new | Overlays keep their own rate while the title produces no frames. |
| 0068 | nt-file-io-reports-pending-on-async-handles | both | new | A successful asynchronous file request reports `STATUS_PENDING`. |
| 0069 | ui-no-sdk-developer-overlays | both | new | The SDK's developer overlays and their hotkeys are not registered. |
| 0070 | xam-wsa-wait-all-maps-to-wait-type | both | new | A guest wait for any of its socket events no longer waits for all of them. |
| 0071 | command-processor-wait-cancellation | both | new | A packet cancelled by shutdown is logged as a cancellation, not as a failure. |
| 0072 | gpu-readback-eviction-fence | both | new | A readback buffer dropped from the cache is released behind the submission fence. |
| 0073 | d3d12-readback-eviction-fence | Windows | new | D3D12 half of 0072. |
| 0074 | local-player-slots-and-guest-signin | both | 0053 | `hid.input_keyboard_own_user`: the keyboard keeps user 0 and controllers start at user 1. Users 1 to 3 sign in as offline guests while a controller feeds them. |
| 0075 | ui-title-draws-achievement-toast | both | new | Removes the SDK's English unlock notification; the port draws its own localized one. |
| 0076 | guest-clock-ratio-change-ordering | both | 0040 | The guest clock never goes back when its ratio changes during a read on another thread. |
| 0077 | xma-disabled-context-is-not-decoded | both | new | The XMA decoder checks again, under the lock of a context, that the title has not just disabled or released it, and a released context is no longer enabled. |
| 0078 | audio-worker-does-not-sleep-after-a-timeout | both | new | After a pause of the device the audio worker answers the first played frame at once, not up to 500 ms later. |
| 0079 | sdl3-audio-reads-the-channels-of-the-output | both | new | A stereo output behind PulseAudio or PipeWire is opened with 2 channels, so it gets the same stereo fold and level as on Windows. A 5.1 output keeps its 6 channels on every backend. |
| 0080 | crash-address-text-length | Linux | new | A crash report names the guest address and thread, without stack bytes after the text (libstdc++ 13). |
| 0081 | sdl3-builds-the-2d-renderer | both | new | SDL3 is built with SDL_Renderer (Direct3D 11 on Windows, OpenGL and OpenGL ES 2 on Linux, software on both), which the launcher draws with. The stock SDL3 has no renderer at all. |
| 0082 | sdl3-audio-logs-the-output | both | new | One log line each time the audio device opens: backend, channels asked for and opened, layout, rate and format of the device, and who mixes down. It has no device name. |
| 0083 | present-vsync-follows-tearing | both | new | VSync off presents at once again, although `gpu.vsync` stays on for the guest's 60 Hz. VSync on shows whole frames, and with Direct3D 12 the newest one replaces a frame that was not shown yet. One log line describes each Direct3D 12 swap chain. |

### Patches of the 0.10 series that were not carried over

ReXGlue 0.15 has these changes, or an equivalent, itself:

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
2. Bring the series to the new source. Drop what the release already has, renumber without gaps, and keep the attribution
   lines of adapted patches.
3. Run `tools/codegen.ps1`: both images become stale because the stamp names the SDK.
4. Raise `kNetplayBuild` in `src/netplay/packet.h` when the generated code or the runtime can change the simulation.
5. Update the licenses in `packaging/licenses` and this page.
6. Run `tools/build.ps1` and `tools/test.ps1`. `tools/test-rexglue-runtime.ps1` replays both series on the pinned source
   when a build has fetched it.

## GPU waits

Patches 0018 and 0038 wake host threads waiting on a word the command processor wrote; `src/gpu_fence_wait.cpp` is the
waiter. Direct3D polls the GPU fence in a loop with no host wait in it, and `Swap` waits there for the flip of the frame
before, which holds until the next vblank, so the guest render thread otherwise spins through every frame on one
logical processor, with VSync on or off. The hook on the poll sleeps on the polled word instead (`WaitOnAddress`, or a
futex on Linux), for 2 ms at most before the guest re-checks. It covers the three waits on words the command processor
writes: fence, ring space and ring progress. The guest's conditions, memory and frame count do not change. The waits
on words the guest's own CPU code writes keep polling. Blocking turns itself off, with a warning in the log, if a word
proves not to be woken.

## Frame timing

Hard Corps Uprising's low-FPS catch-up (`game_delta_clock`) is not part of this port. That game advances its stage
scene from an accumulator that can be topped up by whole missed steps. This game calls its update with the literal
1/60 s once per main loop iteration, paced by the 60 Hz virtual vblank, so the only way to keep speed at low frame
rates would be to run the loop body more than once between presents, which needs a decoupled simulation and render.

The game's `Swap` puts its wait for the vblank in the command ring ahead of the packet that hands the picture over, so a
finished picture stayed on the guest side until the next vblank. `src/swap_present_order.cpp` queues the same wait behind
that packet, which is the order Direct3D's asynchronous swap has. The number of waits, the flips, the fences and the 60 Hz
pace do not change.
