## Super Street Fighter II Turbo HD Remix PC Port v0.5.0

**v0.5.0 is a stability and polish release.** It fixes the reported freezes, the old purchase screens and several sound problems, adds a new Character Select grid, lowers input latency and makes matches between friends more dependable. Windows and Linux change together, on both supported game builds.

No game files are included. You need your own Super Street Fighter II Turbo HD Remix Xbox Live Arcade package, and optionally the official Title Update #1 package.

> **Online play: everyone needs v0.5.0.** Matches between v0.5.0 and v0.4.0 or older are refused before they start, because the two versions no longer run a fight the same way. Friends lists work across versions. Both players also need the same game build: Base013 with Base013, TU023 with TU023.

## Highlights

- **No more purchase or trial screens** that open again and again ([#19](https://github.com/saulob/ssf2t-hd-remix-recompiled/issues/19), [#26](https://github.com/saulob/ssf2t-hd-remix-recompiled/issues/26)).
- **Freeze fixes**, including one on Character Select caused by the sound engine.
- **New 7x3 Character Select grid** with Akuma, Evil Ryu and Violent Ken in every mode ([#23](https://github.com/saulob/ssf2t-hd-remix-recompiled/issues/23)).
- **Better matches with friends**: safer invites, and lobbies and matches that recover after a short connection loss.
- **Corrected sound**: volume, left and right position, and effects cut off between stages ([#22](https://github.com/saulob/ssf2t-hd-remix-recompiled/issues/22)).
- **A lighter launcher** that opens in its own window, separate from the game's graphics.

## Characters and gameplay

- **Character Select** uses one 7x3 grid in Arcade, Local Match, Training and Online Match, with corrected cursor movement, confirmation and portraits ([#23](https://github.com/saulob/ssf2t-hd-remix-recompiled/issues/23)).
- **Akuma bug fixes** (experimental, Off by default) now covers all four bugs documented by David Sirlin: the air-fireball hit box is corrected too, and the Dragon Punch keeps its hits and damage. Classic, online matches and the hidden Arcade fight stay original ([#13](https://github.com/saulob/ssf2t-hd-remix-recompiled/issues/13)).
- **CPU difficulty** in Local Match rises evenly from level 1 to 8 in the Remix and Classic styles, and the first levels are easier ([#17](https://github.com/saulob/ssf2t-hd-remix-recompiled/issues/17)).
- **CPU Opponent Colors** (new, Gameplay page): HD Remix Default, Classic SFII Colors or Random Colors ([#20](https://github.com/saulob/ssf2t-hd-remix-recompiled/issues/20)).
- **Evil Ryu and Violent Ken**: fixes for their portraits, Classic colors, match results and online matches.

## Graphics and input

- **Fight Area, Fill 16:9** covers the edges of the arenas that still showed black: floors, ceilings and skies. The original presentation is unchanged when the option is off ([#3](https://github.com/saulob/ssf2t-hd-remix-recompiled/issues/3)).
- **Lower input latency**: a finished picture is shown before the game waits for the next frame. **VSync Off** presents at once again.

## Sound

- Volume and left and right position are correct from the first time a sound plays, and fighters keep their sounds when the stage changes ([#22](https://github.com/saulob/ssf2t-hd-remix-recompiled/issues/22)).
- **Match End Music Fade** (new, Gameplay page, On by default): the stage music fades out when a match ends instead of stopping at once. Off plays the original ([#18](https://github.com/saulob/ssf2t-hd-remix-recompiled/issues/18)).

## Online

- Two players who invite each other at the same time now meet in one match.
- After a short connection loss the game returns to its lobby, invite or match when that is still possible, and a room or match you left is closed properly.
- A fight that cannot start, or that can no longer be kept in sync, ends with a message instead of leaving a player waiting or alone.
- An online match can no longer stay on a black screen after its last round when the connection is slow.
- **Online Match** no longer asks to buy the game.
- The **Network Smoothing** row, which had no effect in this port, was removed.
- On Linux, losing the connection to the online service can no longer close the game, and a possible connection drop during online play was fixed.
- On Windows, a stalled connection to the online service no longer holds up leaving online play.
- The online service, your friend code, friends and history stay the same. Direct UDP is still tried first, with the relay as fallback.

## Launcher

- The launcher draws its own window (Direct3D 11 on Windows, OpenGL on Linux) and closes it before the game starts. If the graphics driver fails, it opens without the graphics card on the next start.
- It draws less when idle, in the background and while minimized.
- On Linux without a desktop file dialog, Batocera included, a built-in file picker opens. It works with keyboard, mouse and controller ([#2](https://github.com/saulob/ssf2t-hd-remix-recompiled/issues/2)).
- A game package without a full license (a trial) is refused with a clear message.

## Bug Report

- **My reports** can ask you to test a fix, and you can answer from the launcher.
- After a crash on Windows you can choose to send a small crash dump with the report. It is never sent without your choice.
- The page picks the log of the last game more reliably, and hides an earlier online name and a Windows user name with accents or other scripts too.

## Under the hood

- ReXGlue SDK 0.16.1.
- Files and folders with accents or other scripts in their names are handled better.

## Updating from v0.4.0

The v0.4.0 launcher offers this update when it starts; choose **UPDATE NOW**. Game files, an installed Title Update, saves, settings, achievements, your online identity and logs are kept, and nothing has to be reinstalled. On Windows the launcher then removes two files of the previous runtime that are no longer used, `rexruntime.dll` and `rexgpu-xenos.dll`.

## Base Game and Title Update Support

The base game 0.0.1.3 is fully supported on its own. Title Update #1 (0.0.2.3) stays optional, and the changes above are made for both.

## Install

- **Windows**: unzip **SSF2THDRemix-v0.5.0-windows-x64.zip** anywhere you can write to and run **ssf2t_hd_remix.exe**. On the launcher's **Play** page click **Install Game** and pick your own package, optionally **Install Title Update**, then press **PLAY**.
- **Linux AppImage (experimental)**: download **SSF2THDRemix-v0.5.0-x86_64.AppImage**, run `chmod +x` on it and start it from a folder you can write to. `game`, `logs` and `user_data` are kept next to the AppImage. It needs glibc 2.31 or newer and a Vulkan driver (see `docs/linux.md`).

## Known limitations

- The Akuma bug fixes still need validation by experienced players.
- Evil Ryu and Violent Ken use the art their packages provide; some poses and effects are approximations.
- Some arenas keep the gaps their original art has.
- Some fixed arcade and interface artwork stays in English in Português Brasil.
- Relay fallback has not been played between real players; Direct UDP has.
- Friend matches only; no Ranked Match or Tournament Match.
- Windows is the supported platform. The Linux AppImage is experimental.

## Reporting problems

Use the launcher's **Bug Report** page, or open an issue and attach the newest `ssf2t_hd_remix_*.log` file from the `logs` folder next to the program, with a line about what you were doing.

## Requirements

Windows 10 or 11 (64-bit), a DirectX 12 graphics card, and the latest Microsoft Visual C++ 2015-2022 Redistributable (x64). Linux: x86_64 with Vulkan and glibc 2.31 or newer. Online play and Bug Report need an internet connection.

## Checksums

The SHA-256 of each file is published with the release as `SSF2THDRemix-v0.5.0-windows-x64.sha256` and `SSF2THDRemix-v0.5.0-x86_64.sha256`, so you can verify your download.

| File | SHA-256 |
| --- | --- |
| `SSF2THDRemix-v0.5.0-windows-x64.zip` | `0c7bb044be79e745e6354c7e1603c2248c7adb1862fb48d9d3257586cf3b8a63` |
| `SSF2THDRemix-v0.5.0-x86_64.AppImage` | `0039feaefd63ca99926630162288996f61e3590924f2b20e27b8feb9fbc4fc92` |

## VirusTotal

Both release packages were scanned on December 31, 2026. No security vendors flagged either file at the time of verification.

| Platform | Detection ratio | Report |
| --- | --- | --- |
| Windows x64 ZIP | 0/65 | [View VirusTotal report](https://www.virustotal.com/gui/file/0c7bb044be79e745e6354c7e1603c2248c7adb1862fb48d9d3257586cf3b8a63) |
| Linux x86_64 AppImage | 0/65 | [View VirusTotal report](https://www.virustotal.com/gui/file/0039feaefd63ca99926630162288996f61e3590924f2b20e27b8feb9fbc4fc92) |

These reports correspond to the exact downloadable files listed in the checksums above.
