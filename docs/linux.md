# Linux

The Linux build is a native x86_64 program, not a Windows build under Proton or Wine. It uses the same code and the same
launcher as the Windows build: the ReXGlue SDK's Linux modules with the Vulkan backend of the Xenos GPU, built with
the project's patches (see [rexglue-runtime-patch.md](rexglue-runtime-patch.md)). It ships as one AppImage.

**Experimental.** The AppImage is built and checked by the project's scripts, but this release has not yet been validated
on real Linux PCs or Steam Deck hardware. Reports are welcome.

Every launcher setting works on Linux. **Graphics card** lists the Vulkan hardware devices (the dedicated GPU first). Until
a card is chosen there, the runtime prefers the dedicated GPU, and the usual selection variables (`DRI_PRIME`,
`MESA_VK_DEVICE_SELECT`, `VK_LOADER_DEVICE_SELECT`, `__NV_PRIME_RENDER_OFFLOAD`) take precedence when they are set. After a
crash the log ends with a CRASH REPORT section, as on Windows. It holds the signal, the address, the registers and the call
stack as text. The port writes no crash dump file on Linux and changes nothing about the system's core dumps; the Bug Report
page sends the log and works the same otherwise.

## Requirements

- 64-bit x86 Linux with glibc 2.31 or newer, such as Ubuntu 20.04 or later (`ldd --version` shows it)
- A Vulkan driver for the game (Mesa RADV on most AMD and Intel PCs); the launcher opens without one
- An X11 or Wayland desktop
- `xdg-open` for the launcher's folder buttons (optional)
- For online play, the system's OpenSSL (`libssl.so.3` or `libssl.so.1.1`, installed on every common distribution); it
  is loaded when the game connects, so its certificate store is the system's own
- Your own Super Street Fighter II Turbo HD Remix Xbox Live Arcade package (game version 0.0.1.3) and, optionally, its Title Update #1
  package (version 0.0.2.3); see the README

The AppImage carries the C++ runtime of its build machine (GCC 13 or newer). It is used only when the system's own copy
is older than GCC 13.

## Installing

1. Download **SSF2THDRemix-v…-x86_64.AppImage** and put it in a folder you can write to.
2. Make it executable: right-click it > **Properties** > **Permissions** > **Is executable**, or
   `chmod +x SSF2THDRemix-v*-x86_64.AppImage`.
3. Run it. The launcher opens.
4. On the **Play** page click **Install Game** and pick your Xbox Live Arcade package. The game files are
   copied into a `game` folder next to the AppImage.
5. Optional: click **Install Title Update** and pick the Title Update #1 package. The two are installed separately, in either
   order, and only `default.xexp` is taken from the update.
6. Wait for **Ready to play**, then press **PLAY**. It is enabled as soon as the game package is installed (game version 0.0.1.3), or plays 0.0.2.3 when the Title Update is installed too.

Steam Deck is not a tested target for v0.5.0. Adding the AppImage as a non-Steam game should work, but nobody has tried it.

### Choosing the package files

No file dialog program has to be installed. The launcher tries these in order and moves on when one is missing or fails:

1. The desktop's own dialog, through xdg-desktop-portal
2. `zenity`, then `kdialog`, when they are installed
3. The launcher's own file picker, inside the launcher window

Closing a dialog without choosing a file cancels; no other dialog opens after it. While a desktop dialog is open, the
launcher shows **Use the launcher's file picker**, for a dialog that never appears.

The launcher's own picker works with keyboard, mouse and controller. It lists the home folder, mounted drives and other
usual places that exist on the system, accepts a typed or pasted path, and can show hidden files. It lists only files
that are Xbox 360 packages until **All files** is chosen. A folder that could be read only in part says so, and
**Refresh** tries again.

The log records which picker was used and why another one was skipped, on lines that start with `File picker:`.

The fallback is covered by automated tests, but it has not been tried on Batocera or on other systems without a desktop.

### If the AppImage does not start

An AppImage mounts itself with FUSE before any of its own code runs. Where that mount is not possible, the AppImage
unpacks itself into a private folder under `/tmp`, runs the game from there with the same arguments, returns the game's
exit status and removes the folder afterwards. A restart from the launcher starts the original AppImage again. Where FUSE
works, nothing is unpacked. `game`, `logs` and `user_data` stay next to the AppImage in both cases.

A line such as `Error: $FUSERMOUNT_PROG not set` can still appear in the terminal; it is expected and harmless. To force
the unpacking, run `APPIMAGE_EXTRACT_AND_RUN=1 ./SSF2THDRemix-v*-x86_64.AppImage` or pass `--appimage-extract-and-run`.
`VERBOSE=1` makes the AppImage print which path it took.

### If Vulkan is unavailable

The launcher does not use Vulkan, so installing, settings and the `logs` folder stay within reach. When the game's Vulkan
graphics cannot start after **PLAY**, a message says so and the launcher opens again.

### The launcher's renderer

The launcher tries OpenGL, then OpenGL ES 2, then drawing on the CPU, and keeps the first one that shows a test frame. The
CPU renderer needs no graphics driver. No package has to be installed for any of them: OpenGL is loaded only when the
system has it.

If the driver crashes or stops responding while the launcher opens, the next start draws on the CPU until the port is
updated or acceleration is asked for again:

```sh
./SSF2THDRemix-v*-x86_64.AppImage --launcher-renderer software   # draw on the CPU
./SSF2THDRemix-v*-x86_64.AppImage --launcher-renderer auto       # try acceleration again
./SSF2THDRemix-v*-x86_64.AppImage --launcher                     # show the launcher when it is turned off
```

The note about an unfinished start is `launcher-renderer-<number>.txt` in `user_data`, never inside the AppImage. The log
has the choice on lines that start with `Launcher renderer:`. None of this changes the game's Vulkan settings.

## Where things are

| What | Where |
| --- | --- |
| Game files | `game` next to the AppImage |
| Logs | `logs` next to the AppImage (`user_data/logs` if that folder is not writable) |
| Settings, saves, achievements | `user_data` next to the AppImage |

Nothing is written inside the AppImage, which is read-only. A build run outside an AppImage keeps `game`, `logs` and
`user_data` next to the program instead. `--game_data_root` and `--user_data_root` override the folders, as on Windows.

The program tells the desktop it is `io.github.saulob.ssf2t-hd-remix` (the Wayland app_id and the X11 window class). The
`.desktop` file in `packaging/linux` has the same name and sets it as `StartupWMClass`, and `tools/package-linux.sh` stops
if they differ. Restarting from the launcher starts the original AppImage file, never the mounted or unpacked copy.

## Known limits

- No testing on real hardware: rendering, audio, controllers and performance are unconfirmed on Linux.
- Holding **Shift** to bring the launcher back works only if the window gets keyboard focus while Shift is still held; `--launcher` does not depend on it.
- The VSync setting maps to Vulkan's present mode: **Off** allows immediate presentation (tearing), **On** uses mailbox or FIFO.
- On a Wayland desktop with display scaling above 100%, window sizes can come out larger than chosen.

## Building the AppImage

Run on Linux or WSL, after `tools/codegen.ps1` has generated `generated/base` and `generated/tu` (the game versions
0.0.1.3 and 0.0.2.3) on Windows, which needs `default.xexp` for `generated/tu`. No game file is needed here; the build only
checks that the generated code matches `config/guest`:

```sh
tools/package-linux.sh            # incremental Release build, then package
tools/package-linux.sh --clean    # clean Release build first
tools/package-linux.sh --verify-only dist/SSF2THDRemix-v0.5.0-x86_64.AppImage
tools/test.sh                     # the headless Linux parity gate (tools/test.ps1 runs it in WSL)
```

Releases are built on Ubuntu 20.04 (glibc 2.31); the script stops on a newer machine and if any packaged library needs
glibc above 2.31. `tools/setup-linux-build-env.sh` prepares a clean Ubuntu 20.04 machine as root (clang 20, the GCC 13
runtime, CMake 3.31.8, libdecor and PipeWire headers).

A Windows drive shows every file as executable, so the copy sets the modes itself (644, and 755 for the scripts) instead
of keeping them; otherwise `git apply` warns about the launcher patches (`has type 100755, expected 100644`). Files are
compared by contents and get a new date when they change, so that ninja also rebuilds for an older source put back.

The script copies the sources to `/var/lib/ubuntu-build/work/ssf2t/release` in `UbuntuBuild` (`~/ssf2t-linux-build` where
`ub-run` does not exist; `SSF2T_WORK` overrides both), downloads the pinned ReXGlue SDK and
appimagetool with SHA-256 checks (kept in the shared download cache `UB_DL_CACHE` when set; a damaged entry is replaced), builds the patched ReXGlue
libraries when the patches changed (`tools/build-patched-rexruntime.sh`, recorded like the Windows modules; stock, stale,
missing or mixed libraries are refused),
builds the `linux-amd64-release` preset, checks that the AppDir holds exactly the allow-listed files and no game files,
saves, logs, local paths (ASCII and UTF-16), checks the RPATH, unresolved libraries and glibc symbols of the program and
every library, builds
the AppImage, reads it back with `unsquashfs` and runs the same checks on the result, which must hold exactly the staged
files. It writes `dist/SSF2THDRemix-v<version>-x86_64.AppImage`, its `.sha256` and its `.manifest`, and publishes nothing. The packaged program is built
without its debug sections; they go to `dist/SSF2THDRemix-v<version>-x86_64-symbols/ssf2t_hd_remix.debug`, outside the
AppImage.

### Shared build environment (UbuntuBuild)

The maintainer builds in a WSL distribution named `UbuntuBuild`, shared with other projects and provisioned outside this
repository. It is optional elsewhere: `tools/test.ps1` uses it unless `SSF2T_WSL_DISTRO` names another Ubuntu 20.04
distribution, and the scripts work without it.

Where its runner `ub-run` exists, `tools/package-linux.sh`, `tools/test.sh` and `tools/build.sh` run themselves through
it (configurations `release`, `test` and the `build.sh` preset), with a private temporary folder, a shared download
cache and at most 4 workers. Do not install packages there (`ub-doctor` checks it, and
`tools/setup-linux-build-env.sh` does nothing in it unless `UB_FORCE_SETUP=1`), and do not run two `tools/build.sh`
presets at once: they share the SDK folder in `tools/rexglue`.

The AppImage runtime is built from the pinned upstream AppImage/type2-runtime commit with the patch in
`patches/appimage-runtime` (`tools/build-appimage-runtime.sh`), so that an AppImage whose FUSE mount fails falls back to
extract-and-run instead of stopping.

The reviewed runtime has the SHA-256 in `patches/appimage-runtime/baseline.env`; any other result is refused before it is started
or put in place of the one in use. The
pinned Alpine packages are no longer served, so that runtime cannot be rebuilt: when `UB_RUNTIME_STORE` is set,
`tools/build-appimage-runtime.sh` first takes `<RUNTIME_SHA256>/runtime-x86_64` (and `runtime.manifest`) from that store, still
checks it against the pinned SHA-256 and the version string, and keeps a verified runtime there with the same layout.
`tools/build-appimage-runtime.sh --check-image FILE` proves that an AppImage starts with exactly that runtime (appimagetool
only fills the runtime's 16-byte `.digest_md5` section), and `tools/test-appimage-release.sh` checks the pins: runtime
commit, runtime patch, appimagetool 1.9.1 and its SHA-256, and `--runtime-file` on every appimagetool call. The shipped
`librex*.so` and `libSDL3.so.0` have their symbol tables stripped (`strip --strip-unneeded`); the program keeps
its dynamic symbols and its debug information is in the separate symbols folder.
