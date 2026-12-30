<div align="center">

# Super Street Fighter II Turbo HD Remix - PC Port

### Super Street Fighter II Turbo HD Remix for Xbox Live Arcade, running natively on Windows, and experimentally on Linux and Steam Deck, through static recompilation, with online play, the TRG launcher and modern PC options

[![Latest release](https://img.shields.io/github/v/release/saulob/ssf2t-hd-remix-recompiled?style=for-the-badge&label=release&color=FF8514&labelColor=07101f&include_prereleases)](https://github.com/saulob/ssf2t-hd-remix-recompiled/releases/latest)
[![Downloads](https://img.shields.io/github/downloads/saulob/ssf2t-hd-remix-recompiled/total?style=for-the-badge&color=FF8514&labelColor=07101f)](https://github.com/saulob/ssf2t-hd-remix-recompiled/releases)
![Platforms](https://img.shields.io/badge/platforms-Windows%20%7C%20Linux%20experimental%20%7C%20Steam%20Deck%20experimental-00acc1?style=for-the-badge&labelColor=07101f)

<sub>The original Xbox 360 game code, statically recompiled to native PC code with the <a href="https://github.com/rexglue/rexglue-sdk">ReXGlue SDK</a>. <b>No game files included</b>: bring your own Super Street Fighter II Turbo HD Remix Xbox Live Arcade package. The official Xbox 360 Title Update #1 is optional and plays the updated game version 0.0.2.3.</sub>

</div>

<img width="1930" height="1149" alt="title screen" src="https://github.com/user-attachments/assets/d52ee275-da0b-4860-ae1d-24216df5b05f" />

## Features

- **Online play**: Online Match with friends over the internet, with rollback netplay, direct UDP connections and an automatic relay fallback. Friend codes and friend requests, presence, an optional public Lobby to find other players, Find Match, Create Match, Invite Player, a Connection test and a Ping display. See [Online play](#online-play).
- **Native static recompilation**: the game's own code, not an emulator. Windows, plus an experimental Linux AppImage.
- **TRG launcher** with a game package installer, an optional Title Update installer, an Online page (Settings, Friends and Lobby), display and graphics options, an Achievements page and a Bug Report page.
- **Base game or Title Update**: both game versions (`0.0.1.3` and `0.0.2.3`) are built into the program with the same features, and the Title Update can be added or removed at any time.
- **Launcher updates**: the launcher checks GitHub releases once per start and installs a newer release only when you choose UPDATE NOW. Game files, saves, settings and logs are kept.
- **Display**: Windowed or Borderless Fullscreen (**F11**), window size, monitor and VSync. Per-monitor high-DPI support, and the game window opens where and how large you chose.
- **Presentation**: Letterbox keeps the picture's proportions, Stretch fills the window. Aspect ratios 16:9, 16:10, 21:9, 32:9, 4:3 and 5:4.
- **Fight Area**: Original keeps the fight's original framing, Fill 16:9 removes the black bars at the sides of the fight, Character Select, VS and the winner screen.
- **Render resolution and Internal render resolution**: Render resolution (1x to 4x) sets the target resolution of the picture. Internal render resolution (100% Native, 75% Performance, 50% Low-end) lowers the resolution the GPU draws at before the picture is scaled up, trading sharpness for performance. Both are separate from the Window size.
- **Graphics card selection**: choose which compatible GPU renders the game.
- **Anti-aliasing, multisampling and texture filtering** choices.
- **Language**: English, French, German, Italian, Spanish or **Português Brasil**. Português Brasil is a localization added by this port; the original game has no Portuguese option (see [docs/localization-pt-br.md](docs/localization-pt-br.md)).
- **Local saves**: the game saves and loads as on the console.
- **Offline achievements**: the game's 12 achievements (200G) are kept on this PC, listed with **F7**, in the game's own Achievements menu item and in the launcher. There is no Xbox Live connection, and Ranked Match is not offered, so the four achievements that need online ranked matches cannot be earned.
- **Xbox controller support** with no setup, and keyboard play as an Xbox 360 controller.
- **In-game frame counter** (**F2**), online **Ping display** (**F3**), and optional frame rate or render resolution in
  the window title.
- **CPU opponent in Local Match**: in the Local Match lobby, **X** adds a CPU opponent to the empty side and cycles its difficulty from 1 to 8, **Y** removes it.
- **Enable Akuma** (optional, off by default): Akuma is selectable on Character Select without the secret input.
- **Evil Ryu and Violent Ken** (optional, off by default): two extra fighters with their own Character Select cells, moves, palettes, presentation and online compatibility. Turn them on in the launcher's Gameplay page; see [docs/ultra-fighters.md](docs/ultra-fighters.md).
- **Akuma bug fixes** (optional, off by default, experimental): corrects HD Remix Akuma bugs documented by designer David Sirlin. See [Akuma bug fixes](#akuma-bug-fixes).
- **CPU opponent colors** (optional): CPU opponents in offline matches keep the HD Remix colors, wear their classic SFII colors or get a random color in each fight. See [CPU opponent colors](#cpu-opponent-colors).
- **Match end music fade**: the stage music fades out when a match ends, instead of stopping at once. On by default; see [Match end music fade](#match-end-music-fade).
- **Bug Report**: send a problem report with one of the newest logs from the launcher. The log is shown first with names, folders, network addresses and online identifiers removed; after a crash on Windows a small crash dump can be added if you choose to; **My reports** shows each report's status, replies from the developer and, when a fix is ready to try, asks whether it worked.
- **Portable user data**: saves, settings and achievements are in a `user_data` folder beside the program.

The game runs at its original speed of 60 updates per second.

## What you need

**Supported builds:** Base013 (`default.xex` 0.0.1.3, CRC32 `B734F075`) and TU023 (Base013 plus the official Title Update #1, `default.xexp` CRC32 `38DE2310`, game version 0.0.2.3). Both are supported and play online against the same build only.

- **Windows:** Windows 10 or 11, 64-bit, and a DirectX 12 graphics card, with the latest Microsoft Visual C++ 2015-2022 Redistributable (x64). Most PCs have it.
- **Linux / Steam Deck (experimental):** 64-bit x86 with glibc 2.31 or newer and a Vulkan driver. Steam Deck support is experimental and has not yet been validated on hardware. See [docs/linux.md](docs/linux.md).
- **Your own Super Street Fighter II Turbo HD Remix Xbox Live Arcade package** (required), and optionally **the official Title Update #1 package**. The game package alone plays game version `0.0.1.3`. Installing the Title Update enables the updated version `0.0.2.3`; removing it returns to `0.0.1.3`. The same program runs both, because the code of both versions is built into it, and installing or removing the Title Update never needs a new download or build.

| | Game package (required) | Title Update package (optional) |
| --- | --- | --- |
| Game | Super Street Fighter II Turbo HD Remix, Xbox Live Arcade | SuperStreetFighter2THD Title Update #1 |
| Title ID | `584108A4` | `584108A4` |
| Media ID | `37B7D7D3` | `37B7D7D3` |
| Content type | `000D0000` (Xbox Live Arcade), STFS `LIVE` | `000B0000` (Title Update), STFS `LIVE` |
| On an Xbox 360 drive | `Content\0000000000000000\584108A4\000D0000\` | `Content\0000000000000000\584108A4\000B0000\` |
| Version | `0.0.1.3` (Base013) | updates `0.0.1.3` to `0.0.2.3` (TU023) |
| File the port uses | `default.xex`: 3,932,160 bytes, CRC32 `B734F075`, SHA-256 `6E1C2F9ED7D1102A311A5F5626563527EDA5F85B2FBE8DB8405B866DED3F31EE` | `default.xexp`: 2,166,784 bytes, CRC32 `38DE2310`, SHA-256 `A2E8E66B482C5D3A0D3A5D3F67A3CECB7A12CE1F6189196694FD3E765910606C` |

The launcher tells the two packages apart by their content type, checks the Title ID, and checks `default.xex` and `default.xexp` after extracting them. Any other version is refused with the version that was found, because the port supports exactly these two versions of the game code. A game package without a full license (a trial) is refused, and the game folder is left as it was. The installer records the package license in `game/ssf2t_license.txt`; installs made before that record existed keep working without reinstalling.

## Installing

1. Download **SSF2THDRemix-v0.5.0-windows-x64.zip** from the [latest release](https://github.com/saulob/ssf2t-hd-remix-recompiled/releases/latest) and extract it anywhere you can write to.
2. Run **ssf2t_hd_remix.exe**. The launcher opens.
3. On the **Play** page click **Install Game** and pick your game package. It is one file with a long hexadecimal name and no extension. On an Xbox 360 drive it is in `Content\0000000000000000\584108A4\000D0000\`.
4. Optional: click **Install Title Update** and pick the Title Update #1 package (`Content\0000000000000000\584108A4\000B0000\` on an Xbox 360 drive). The two packages are installed separately and either can go first. Installing one does not install the other, and each button refuses the other kind of package.
5. Wait until **Ready to play** appears. The game files (about 370 MB) are copied into the `game` folder next to the program; from the Title Update the launcher takes only `default.xexp`.
6. Press **PLAY**. It is enabled as soon as the game package is installed (game version `0.0.1.3`), or `0.0.2.3` when the Title Update is installed too.

**No game files and no Title Update files are included** in the release. **Reinstall Game** repairs the game files and keeps your settings, saves and an installed Title Update. **Remove Title Update** deletes only `default.xexp` from the `game` folder and returns to game version `0.0.1.3`; the game files, saves, settings and achievements are not touched, and the game is still ready to play. An unsupported `default.xexp` blocks Play until it is removed or replaced.

### Linux AppImage (experimental)

Download **SSF2THDRemix-v0.5.0-x86_64.AppImage**, make it executable (`chmod +x`) and run it from a folder you can write to. The launcher works as on Windows, and picking the game package needs no extra program: when the desktop has no file dialog, the launcher opens its own file picker. `game`, `logs` and `user_data` are created next to the AppImage file. It has not yet been validated on real Linux or Steam Deck hardware. Details, requirements and the FUSE fallback are in [docs/linux.md](docs/linux.md).

### Windows SmartScreen

Windows may warn the first time you run the program, because the release is not digitally signed. Choose **More info**, then **Run anyway**.

## The launcher

Your choices are saved to `settings.toml` in the `user_data` folder next to the program. To turn the launcher off, set **Show this launcher** to **Off** on the Play page. Hold **Shift** while starting, or start with `--launcher`, to bring it back.

- **Play**: status, Install Game or Reinstall Game, Install Title Update or Remove Title Update
- **Online**: Online play, then three tabs: **Settings** (Online name, Friend code, Connection test, Ping display, secret characters), **Friends** (friend requests and friends) and **Lobby** (Show me in Lobby and the players who chose to be listed)
- **Display**: Display mode, Window size, Monitor, Aspect Ratio, VSync, Presentation (Letterbox or Stretch) and Fight Area (Original or Fill 16:9)
- **Graphics**: Graphics card, Render resolution, Internal render resolution, Anti-aliasing, Multisampling, Texture filtering
- **Gameplay**: Language, Skip intro (starts directly at the title screen, Press Start), frame rate and render resolution in the title, frame counter, Enable Akuma, Akuma bug fixes, Enable Evil Ryu and Violent Ken, CPU Opponent Colors, Match End Music Fade, Infinite Time and the Local Match player names
- **Achievements**: unlocked achievements and gamerscore
- **Controls**: keyboard on or off, every key remappable, and **Keyboard defaults** to restore the standard layout
- **Bug Report**: describe a problem, preview the scrubbed log, choose whether to add the crash dump, send it, and follow **My reports**
- **About**: GitHub Sponsors link, versions, folders (game, saves and settings, logs), **Show settings file**, **Detailed logging**, **Open logs folder** and **Reset all settings**

During gameplay the mouse cursor follows the last input device: mouse activity shows it, keyboard or controller activity hides it, and mouse-driven overlays always show it.

### Launcher window and recovery

The launcher draws its own window and closes it before the game's graphics start. On Windows it uses Direct3D 11, and drawing without the graphics card when Direct3D 11 does not work; on Linux it uses OpenGL with the same fallback, so it opens without a Vulkan driver. It draws at most 60 frames per second, 15 when nothing happens for 3 seconds, 5 in the background and none while minimized; installs and downloads go on.

If a graphics driver crashes or stops responding while the launcher opens, the next start draws without the graphics card. These arguments change that by hand. They affect only the launcher, never the game's graphics:

| Argument | Effect |
| --- | --- |
| `--launcher` | Shows the launcher even when **Show this launcher** is Off |
| `--launcher-renderer software` | Draws without the graphics card |
| `--launcher-renderer direct3d11` | Direct3D 11 (Windows only); software if it does not open |
| `--launcher-renderer auto` | Forgets an earlier failed start and tries the graphics card again |

### CPU opponent colors

**CPU Opponent Colors** is a Gameplay setting for the fighters the CPU plays in Arcade and in Local Match, in the HD Remix and Classic styles, on either side:

| Option | What CPU opponents wear |
| --- | --- |
| HD Remix Default | The colors the game picks. Nothing changes. |
| Classic SFII Colors | The fighter's original color: Ryu in white, Ken in red, Chun-Li in blue, Guile in green, Blanka with green skin. |
| Random Colors | One of the fighter's own colors, drawn for each new fight and kept in all its rounds. |

When you play the same fighter as the CPU, you keep your color and the CPU takes one that looks different. The option never changes a player's color, Training, matches of two players, online matches or the game's demonstration, and it has no effect on how the CPU fights. Evil Ryu and Violent Ken have one look each and keep it. The full table and the limits are in [docs/cpu-opponent-colors.md](docs/cpu-opponent-colors.md).

### Match end music fade

**Match End Music Fade** is a Gameplay setting, **On by default**. When a match ends, the stage music falls to silence in a second and a half; the original stops it at once. It works in Arcade, Local Match and online, and each player decides for themselves. A round that does not end the match keeps its music, and so do Training, the demonstration and the bonus stages. Fighters, announcer, effects, menus and the victory music are never touched. Off plays the original. The details are in [docs/match-end-music-fade.md](docs/match-end-music-fade.md).

### Akuma bug fixes

**Akuma bug fixes** is an optional Gameplay setting, **Off by default**. It is separate from **Enable Akuma**: Enable Akuma makes him selectable, this setting decides how he plays. It changes HD Remix Akuma only, including a CPU-controlled one in Local Match. Classic mode stays original, and so do online matches and the developer Netplay Test, because the two players' games must run the same way and the option is not negotiated between them.

Designer David Sirlin documented four unintended bugs in HD Remix Akuma ([Akuma, August 18, 2014](https://www.sirlin.net/sf-hdr/akuma), under "Bugs That Ruined Akuma"). This option follows [Issue #13](https://github.com/saulob/ssf2t-hd-remix-recompiled/issues/13). It is experimental: nothing here has been validated by experienced HD Remix players yet.

| Sirlin's bug | Status | What the option does |
| --- | --- | --- |
| Raging Demon: about 25% chance to jump out after air-fireball blockstun | Corrected, needs community validation | While the opponent holds up in the tick between blockstun and pre-jump, the dash waits, so the jump always starts. |
| Red fireball: invulnerable, unthrowable startup | Corrected, needs community validation | The first two startup frames get the standing hurt boxes the rest of the startup already uses. Timing and recovery are unchanged. |
| Dragon Punch: zero-frame startup | Corrected, needs community validation | The first hit now comes on the 4th frame (5th for fierce) instead of the 2nd, between Ken's Dragon Punch and Ryu's. The article gives no target value. The hits, their damage, the invulnerability, the height and the total length stay as they were, except that some combos into the move lose its strong first hit. |
| Air fireball: oversized hit box behind the projectile | Corrected, needs community validation | The rear 4 px of the box are gone: it now starts 2 px ahead of the projectile's position instead of 2 px behind it. Its front, height, speed, damage and picture are unchanged. The article gives no size: this one is reconstructed from the game's own data and drawing, not an official value. |

Please compare Off and On in Training and report differences on Issue #13:

- **Raging Demon:** block an air fireball, land, and start Raging Demon during the blockstun while the opponent holds up. With the option On the jump should always come out. Without holding up, or after a move the opponent is committed to, Demon should still catch as before.
- **Red fireball:** hit or throw Akuma on the first frames of his red fireball. With the option On this should work. Speed, projectile and recovery should match Off.
- **Dragon Punch:** try safe jumps against each strength. With the option On, Akuma should no longer hit on the first frame. Damage, invulnerability, height and recovery should match Off.
- **Air fireball:** Honda's torpedo passing under the back of the fireball is the case the article names. With the option On the back should miss a little sooner, and hits in front should match Off.

The measurements, the reasons behind them and what the tests cover are in [docs/akuma-bug-fixes.md](docs/akuma-bug-fixes.md).

## Online play

Online Match plays one friend at a time. The online service handles sign-in, friends, presence, finding a match, signalling and the relay fallback. The fight itself runs directly between the two PCs over UDP whenever possible, so you never type an IP address. Full details are in [docs/online.md](docs/online.md). To try it alone on one PC, see [docs/online-instances.md](docs/online-instances.md).

1. Launcher, **Online** page: set **Online play** to On and choose an **Online name**.
2. Run the **Connection test**. With Online play on, **PLAY** waits until one test has finished, whatever its result (Ready, Limited or Failed).
3. Share your **Friend code**, paste a friend's code and **Send request**; they **Accept**.
4. Both press **PLAY**, then choose **Multiplayer > Online Match** in the game.
5. One player picks **Create Match** (and may use **Invite Player**), the other picks **Find Match** or accepts the invite.

The **Lobby** tab lists the players who turned on **Show me in Lobby** (Off by default), with their Online name, status, platform and whether their version is compatible, so you can send them a friend request. Nothing else about you is shown, and matches are still played between friends.

Friends and compatible versions are what matches are found through: you and your friend must run the same game build (Base013 with Base013, TU023 with TU023). Online play is off by default, and with it off the program never connects to the service. **F3** shows the Ping display; Infinite Time is disabled while Online play is on.

Direct UDP is always tried first (STUN and UDP hole punching). If it cannot be established, the match uses the relay automatically. Direct play between two PCs on different internet connections has been tested; the relay fallback is implemented and tested by script, and was not yet tried between real players. If your network behaves unusually, run the Connection test and send the log.

## Screenshots

<img width="1935" height="1158" alt="gameplay" src="https://github.com/user-attachments/assets/a5295360-0c5a-40b2-9bc1-c45fcd6d2e30" />

## Reporting problems

The launcher's **Bug Report** page sends a report with a log you choose; the log is previewed with personal details removed before anything is sent, and **My reports** shows the ticket, its status and any reply. You can also open an [issue](https://github.com/saulob/ssf2t-hd-remix-recompiled/issues).
If the game does not start or crashes, please open an [issue](https://github.com/saulob/ssf2t-hd-remix-recompiled/issues). Attach the newest `ssf2t_hd_remix_*.log` file from the `logs` folder next to the program, and say what you were doing when the problem happened. The launcher and the game write to the same log for one application session. For an online problem, also say whether you were using Direct or Relay (the log lists `transport selected=`), and run the Connection test first. After a crash the log ends with a `CRASH REPORT` section, and on Windows a small crash dump with the log's name (`ssf2t_hd_remix_*.dmp`) is written beside it. It never leaves your PC by itself. A crash dump cannot be cleaned of personal details the way the log is, so do not attach it to a public issue: send it from the Bug Report page instead. For a non-crash problem, turn Detailed logging on in the launcher's About page, reproduce it, and send the newest log.

## Building it yourself

The recompiled C++ is generated from your own game files, so the repository does not contain it. The TRG launcher is included in `third_party\trg-launcher`.

1. Install Visual Studio with the C++, Windows SDK and LLVM/Clang components (Clang 22 or newer), and Git.
2. Extract your game package into `game\extracted` with `tools\extract_stfs.ps1`, so that `game\extracted\default.xex` exists. Optionally extract the Title Update package the same way (`default.xexp`) to build the updated version too.
3. `.\tools\codegen.ps1` downloads the ReXGlue SDK release that `patches\rexglue-sdk\baseline.env` pins into `tools\rexglue\<version>` and generates the C++ of `generated\base` from `default.xex` (0.0.1.3) and, when `default.xexp` is present, of `generated\tu` from `default.xex` with `default.xexp` (0.0.2.3). Their symbols are prefixed `base013_` and `tu023_` so both link into one program. Without `default.xexp` the build holds the base game alone, which is a complete build. An image that is already current is skipped. `python -I tools\xex_image.py` writes the updated image to `game\analysis\default.image.bin` for the function scanner and the image tests.
4. `.\tools\build.ps1` builds `build\ssf2t_hd_remix.exe`; it runs `codegen.ps1` first, so a build never needs `default.xexp`. It also checks that the ReXGlue modules in `tools\rexglue\<version>` were built from this project's patches (`patches\rexglue-sdk`) and rebuilds them from the pinned source when they were not; the first time that downloads the source and takes a while. See [docs/rexglue-runtime-patch.md](docs/rexglue-runtime-patch.md).
5. `.\tools\test.ps1` runs the headless tests for Windows and, inside WSL (Ubuntu 20.04: the `UbuntuBuild` distribution, or the one `SSF2T_WSL_DISTRO` names), for Linux; it is the only command needed for parity, run for reviews, version preparation and releases.

   The terminal shows one progress area and then a short summary, with the failures grouped by what they have in common. Each run keeps everything else in a new `build\logs\validation\run_NNN` folder: `summary.txt`, `summary.json`, `failures.txt` (each group with its evidence), `validation.log` and one log per step in `suites\`; `build\logs\validation\latest` holds a copy of the newest run's files. The estimated time left comes from the durations of earlier runs (`timings.json`) and says so when it rests on little history. The exit code is 0 when everything passed, 1 when something failed or could not run, and 2 for a partial run with nothing failed.

   ```powershell
   .\tools\test.ps1 -Issue 2                     # only the tests of one fixed issue (-ListIssues shows them all)
   .\tools\test.ps1 -List                        # step ids and names
   .\tools\test.ps1 -Filter netplay              # steps matching an id or name, with what they need
   .\tools\test.ps1 -Platform Windows -Verbose   # one platform, with the output on screen
   .\tools\test.ps1 -Jobs 8 -Timeout 1200        # steps at once (default: what the processors and memory allow), seconds per step
   .\tools\test.ps1 -Resume                      # only what has no valid result yet: failed, changed, stopped or never run
   .\tools\test.ps1 -MaxMinutes 30               # time limit of the whole run (default 60, 0 for none)
   .\tools\test.ps1 -FailFast                    # stop at the first failure
   .\tools\test.ps1 -ShowFailures                # list every failed step after the summary
   ```

   A run that reaches its time limit ends as INCOMPLETE, never as passed, and prints the command that continues it. `-Resume` uses an earlier result only while the program, libraries, game files, sources, scripts and arguments it rests on have the same contents; the summary counts those results apart from what ran.

   `-SkipLinux`, `-SkipRuntime`, `-Config` and `-BuildDir` work as before.

   Every change that fixes an issue or a bug report adds a regression test to that gate and registers it for `-Issue`; see [CONTRIBUTING.md](CONTRIBUTING.md).
6. `.\tools\package-release.ps1` (PowerShell 7, and MSYS2 CLANG64 for the update helper) makes the release ZIP in `dist\`. It refuses to package a runtime that does not match the patches and publishes nothing. See [docs/release.md](docs/release.md).

## Sponsoring

Super Street Fighter II Turbo HD Remix Recompiled is maintained and developed in my free time. If you enjoy the project or find it useful, consider supporting its continued development.

<p align="center">
<a href="https://github.com/sponsors/saulob" target="_blank"><img src="https://img.shields.io/badge/GitHub%20Sponsors-Sponsor-EA4AAA?style=for-the-badge&logo=githubsponsors&logoColor=white" alt="GitHub Sponsors"></a>
</p>

## Credits

- Super Street Fighter II Turbo HD Remix is a game by its original rights holders. This is an unofficial fan-made PC port. It is not affiliated with or endorsed by them, and it contains none of their files.
- [ReXGlue SDK](https://github.com/rexglue/rexglue-sdk) for the recompiler and runtime (BSD 3-Clause)
- [TRG Launcher](https://github.com/TekRantGaming/trg-launcher), the launcher interface, pinned at v1.1.0 (revision b384a28), licensed under the MIT License
- [HDRemixEnhanced](https://github.com/BTr-RJ/HDRemixEnhanced) by BTr-RJ (GPL-2.0), a fork of this port, whose offline opponent colors were the reference for **CPU Opponent Colors**
- The licenses of the libraries the release includes are in the `licenses` folder of the ZIP

## AI disclosure

AI tools were used to assist with code analysis, development, debugging and documentation. Changes were directed, tested and reviewed by the maintainer.

## License

Original code in this project is licensed under the GNU General Public License v2.0 only (GPL-2.0-only). See [LICENSE](LICENSE).

Third-party components retain their respective licenses and notices. See [licenses/ReXGlue-LICENSE.txt](packaging/licenses/ReXGlue-LICENSE.txt) and [licenses/THIRD-PARTY-LICENSES.txt](packaging/licenses/THIRD-PARTY-LICENSES.txt).

No game files are included. Super Street Fighter II Turbo HD Remix and its assets are not covered by this project's license.
