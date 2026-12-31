# Release

The project version is the `project(ssf2t_hd_remix VERSION x.y.z)` line in `CMakeLists.txt`. The executable's version resource, the launcher's About page, `tools\package-release.ps1` and the artifact names all read it.

The tag, the package names, the launcher, logs and reports all use the three numbers: version 0.5.0 is tagged `v0.5.0`. The updater of v0.4.0 and older ignores a release tagged `v0.5`. Versions compare as numbers, so 0.10.0 is newer than 0.5.0. `src/port_version.h` shortens what players read only from 0.50.0 on. `tests/public_updater` is the updater v0.4.0 shipped; `tools\test.ps1` runs it against the tag and package names of the current version.

The launcher deletes the ReXGlue 0.10 modules an update from v0.4.0 leaves next to the program (`src/retired_runtime.h`), only when their contents are the released ones.

## Windows package

    pwsh -NoProfile -ExecutionPolicy Bypass -File tools\package-release.ps1            # Release build, then package
    pwsh -NoProfile -ExecutionPolicy Bypass -File tools\package-release.ps1 -Clean     # clean Release build first
    pwsh -NoProfile -ExecutionPolicy Bypass -File tools\package-release.ps1 -VerifyOnly dist\<name>.zip

It builds `build-release\` (Release), requires `tools\rexglue\<version>\win-amd64` to hold the Release modules built from `patches\rexglue-sdk` (`rexruntime-patch-Release.txt`; stock, stale, missing or mixed files are refused, see [rexglue-runtime-patch.md](rexglue-runtime-patch.md)), stages the allowlisted files into `out\package-windows\SSF2THDRemix-v<version>-windows-x64\`, runs `tools\check-release-folder.ps1` on it, writes the ZIP and `.sha256` next to it, then extracts the ZIP and checks it again. Only then the package replaces the one in `dist`.

Both packagers copy the finished files, compare them and put them in `dist` together. When anything fails, or a run is cut short, `dist` gets the earlier package back. `dist` holds only the release: `tools/package-linux.sh --out-dir` refuses every folder inside it, such as `dist/rebuild`. `tools\package-release.ps1 -CheckRecords` checks that both packages in `dist`, their `.sha256` and `.manifest` files, the release notes and the documents in `dist` name the same hashes.

Both packagers only build a release from a commit. They stop when a source file differs from `HEAD`; line endings and file permissions do not count, because a Windows checkout has CRLF files and a Windows drive shows every file as executable in WSL. The `.manifest` written next to each package names the commit and every file with its SHA-256. `-VerifyOnly` (Windows) and `--verify-only` (Linux) check a finished package against its `.sha256`, the release rules and, when it exists, its `.manifest`; they read the package and start nothing in it. Players do not need the `.manifest`.

The ZIP holds one folder, `SSF2THDRemix-v<version>-windows-x64`, with `ssf2t_hd_remix.exe`, `trg-updater.exe`, the 18 ReXGlue modules (`rex*.dll`) and `SDL3.dll`, `ssf2t_hd_remix.toml`, `README.txt`, `LICENSE`, `licenses\ReXGlue-LICENSE.txt`, `licenses\THIRD-PARTY-LICENSES.txt`, the launcher art and the 16 character packages in `assets\characters`. Nothing else: no `rexruntime.dll` or `rexgpu-xenos.dll` of ReXGlue 0.10, no Debug or RelWithDebInfo module, no game files, `default.xex` or `default.xexp` in any casing or any other `*.xex` or `*.xexp`, `user_data`, logs, dumps, symbols, RenderDoc or Vulkan layers, developer paths or `DEBUG_SAULO` text.

The character packages of Evil Ryu and Violent Ken come from `assets\characters`, a local folder git ignores, and must match `src\character\character_packages.h`. `package-release.ps1` refuses to start without all of them; the scanner refuses a missing, stale or unknown package. See [ultra-fighters.md](ultra-fighters.md#package-lifecycle).

`trg-updater.exe` in the ZIP is not the CMake build: `tools\build-updater.ps1` compiles the same `src\updater` sources with MSYS2 CLANG64 (`C:\msys64`, package `mingw-w64-clang-x86_64-toolchain`), with the toolchain and flags of the Dragon's Crown Pro PC update helper: static libc++, only Windows system DLLs and the Windows UCRT. Its debug information goes to `dist\SSF2THDRemix-v<version>-windows-x64-symbols\trg-updater.debug`, outside the ZIP; the executable keeps a `.gnu_debuglink` to it. `tools\test.ps1 -Config Release -BuildDir build-release` runs the helper tests against it as well.

The same symbols folder receives `ssf2t_hd_remix.exe` and its `ssf2t_hd_remix.pdb`. Both are needed to read a player's crash dump and
cannot be rebuilt later, so keep the folder privately for every published version. It is never zipped or published.

## Reading a crash dump

A Windows crash dump (`ssf2t_hd_remix_<number>.dmp`) is a small minidump: exception, threads, stacks and modules, no heap. It can hold
personal details of the player, so keep it private and never commit it (`*.dmp` is ignored by Git).

1. Download the dump and the log of the report from the dashboard. The log's `CRASH REPORT` names the port version, the
   exception, the module and its offset, and `Minidump:` names the file and the crash id. The dump's comment repeats the version, the crash id
   and the log's name.
2. Take the symbols folder of that exact version. A dump matches an executable by the time stamp and image size of the
   module, and a PDB by its GUID and age; a rebuild of the same source does not match.
3. In WinDbg: `.sympath+ <symbols folder>`, `.exepath+ <symbols folder>`, open the dump, then `.ecxr`, `kb`, `~*kb` and
   `lmv m ssf2t_hd_remix`. `.reload /f` followed by `!sym noisy` shows why a symbol file is refused. LLDB opens it with
   `lldb -c <file>.dmp <symbols folder>\ssf2t_hd_remix.exe`.
4. An offset from the text report alone (`ssf2t_hd_remix.exe+0x1234`) resolves with
   `llvm-symbolizer --relative-address --obj=<symbols folder>\ssf2t_hd_remix.exe 0x1234`.

Functions and lines are available, local variables are not. The ReXGlue modules (`rex*.dll`) and the graphics driver have no
symbols here: their frames show as module and offset, which compare with the same file of the SDK used for that version. A
RelWithDebInfo build has its own `ssf2t_hd_remix.pdb` in its build folder. On Linux there is no dump: resolve the addresses of
the log's crash section with the `.debug` file of the Linux symbols folder and `llvm-symbolizer`.

`tools\test-release-check.ps1` (part of `tools\test.ps1`) runs the scanner against staged folders that each add one forbidden item. `tools\test.ps1 -Filter release-050-package-security` runs every packaging check on both systems, and `-Filter release-050-package-integrity` only the checks of publication, records, copied sources, runtime, download cache and the files the updater and the online identity leave.

## Antivirus detections

Compare the SHA-256 of the scanned file with the package first. Then run the two verify commands and compare the package with the last clean release: runtime, file list, libraries, imports. A detection is not a false positive because other engines disagree. Never pack, obfuscate or alter a program to avoid one, and never ask players to add an exclusion.

## Release notes

`.github\release-notes-v<version>.md`. The checksum is filled from the generated ZIP.

## Linux AppImage (experimental)

    tools/package-linux.sh            # on Ubuntu 20.04 or WSL; incremental Release build, then package
    tools/package-linux.sh --verify-only dist/SSF2THDRemix-v<version>-x86_64.AppImage

It builds the patched ReXGlue Linux libraries when the patches changed, builds the `linux-amd64-release` preset, stages an allow-listed AppDir, checks every library's RPATH, unresolved libraries, the glibc 2.31 baseline, that the program and the libraries use the same C++ headers, local paths, forbidden files and the character packages in `usr/bin/assets/characters`, builds the AppImage with the pinned runtime (`patches/appimage-runtime`), reads it back with `unsquashfs`, compares it with the AppDir and the build, and writes `dist/SSF2THDRemix-v<version>-x86_64.AppImage`, `.sha256` and `.manifest`. A build that fails leaves the previous package in `dist`. The program's debug information goes to `dist/SSF2THDRemix-v<version>-x86_64-symbols/`, outside the AppImage. See [linux.md](linux.md).

`tools\stamp-release-hashes.ps1` fills the Checksums table of the release notes with both artifacts' hashes.
