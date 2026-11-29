# Apple silicon port

Compile the Xbox 360 game for ARM64 and run it through ReXGlue 0.10.0. The first milestone is one offline round on an M4 Max.

## Build and runtime

Keep one game executable and the existing guest function mappings. A separate Mac launcher would duplicate package validation, input configuration, and startup.
Use the existing CMake target and launcher. Give macOS its own SDK path, runtime checks, and platform implementations.

1. The importer reads a user-supplied Xbox Live Arcade package and validates the extracted files with the game's installer.
2. Code generation reads the base executable and existing guest manifest. It emits the same prefixed guest functions that the Windows and Linux builds consume.
3. Apple Clang builds the guest and host for ARM64. ReXGlue handles Xbox services. Its Xenos plugin renders through Vulkan and MoltenVK.
4. The runtime build selects the game's shared patches and applicable Vulkan patches. Both sides of a blocking GPU wait must use the same wake mechanism.

Keep game files, generated C++, downloaded dependencies, and build output in the project's ignored directories. Use the upstream SDK version for reproducible inputs.

## Platform boundaries

Keep macOS filesystem, process, and diagnostics calls in the existing platform modules. Use SDL for the existing window, short-lived dialogs, audio, and input where supported.
The launcher must select the staged Vulkan loader and enumerate portability devices. An offline launch must work without contacting the lobby or updater.

## Acceptance

Build from your own base game package. Check the executable architecture and staged dynamic libraries. Launch with a separate user-data directory.
Verify the title screen, character selection, and an offline round. Record which behaviors ran on hardware and which only passed headless tests.
Evaluate cross-platform rollback with matching game revisions before claiming online compatibility. Track signed distribution and Intel hardware validation separately.

### Hardware results

On an M4 Max running macOS 27.2.1, the base game reached character selection and ran Ryu against Dee Jay in HD Remix Arcade Mode.
Keyboard input opened the pause menu and resumed the fight. The game awarded Dee Jay the first round and started the second.
The window counter showed 59.95 to 60.20 FPS in sampled fight frames. These readings cover one match on one machine.
The runtime opened the built-in speakers at 48 kHz. Physical controller input, listening quality, and cross-platform matches still need hardware testing.

## Build the base game

Use an Apple silicon Mac with Apple Clang, Git, Python 3, CMake, and Ninja. Run these commands from the project root.

```sh
bash tools/build-patched-rexruntime-macos.sh
python3 tools/import-base.py ~/Downloads/SuperStreetFighterIITurboHDRemix.zip
python3 tools/codegen-base.py
bash tools/build-macos.sh
```

The first command downloads the pinned SDK and builds the patched libraries. The importer also accepts the extensionless Xbox Live Arcade package.
The base release uses game version 0.0.1.3.

### Open the app

In Finder, open `out/build/mac-arm64-release/SSF2T HD Remix.app`. The bundle identifier is `com.tekrantgaming.ssf2t-hd-remix`.
If the app has no sibling `game` folder, the build links one to `game/extracted` in the checkout.
The app stores saves and settings in the sibling `user_data` folder when writable.
If you move the app, place the extracted game files in a `game` folder beside it.

To launch the executable from a terminal, run `bash tools/build-macos.sh --launch`. To use separate saves and settings, append `--user_data_root=/path/to/user_data`.

With keyboard input active, press Return for Start, Space for A, and Backspace for B. Use W, A, S, and D for the left stick.
