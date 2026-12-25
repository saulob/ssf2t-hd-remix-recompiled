# Match end music fade

The **Match End Music Fade** option (Gameplay page, setting `ssf2t_match_end_music_fade`, On by default) fades the stage music out when a match ends, as asked in [Issue #18](https://github.com/saulob/ssf2t-hd-remix-recompiled/issues/18). A missing or unreadable value counts as On. With Off, the music is the original's.

The launcher has no page or section for sound, so the option is with the others about the match, on Gameplay.

## What it does

When the round that decides the match has its result, the stage music falls to silence in 1.5 seconds and then stops. The volume follows the square of the time left:

| Part of the fade | 0% | 25% | 50% | 75% | 100% |
|---|---|---|---|---|---|
| Volume | 100% | 56% | 25% | 6% | 0% |

It starts at the volume the music has at that moment and never goes above it. No screen waits for it: the result stays up for about 3.5 seconds after a win and 2 seconds after a draw, so the fade fits as it is. If the victory music, a rematch or another music starts earlier, the fade ends there and the new music plays at its own volume. Music that starts or stops between the result and the fade cancels it: that match end no longer fades or cuts anything.

Only the stage music changes. Fighters, announcer, hits, stage and menu sounds, the victory music and the volume you chose stay as they are.

## Why the original cuts

| When | What the game does |
|---|---|
| The low health music is playing | It asks for a fade of its own as the result appears, but the function behind that request stops the music and frees its voice at once |
| The normal music is playing | It goes on until the victory or continue music replaces it, which stops it in one step |

## Where it applies

| Match | Effect |
|---|---|
| Arcade (HD Remix and Classic, hidden Akuma included), Local Match, Local Match against the CPU | yes |
| Online Match, Player Match | yes |
| Rounds that do not end the match, draws that lead to another round | none |
| Training, demonstration, bonus stages | none |
| Leaving a match, disconnections, menus | none |

The end of the match is not a KO or a round number. It is the rule the game itself applies after the result: one fighter has more wins than the match allows, or a draw comes after the last possible round. Every number of rounds works.

## Online

The option belongs to each player: it is not sent, not compared and not part of the state a rollback saves. The fade begins nine frames after the result, one more than the longest rollback, so a KO that is taken back never touches the music, and frames played again do not advance it or start it over. The nine frames come from the default depth, `netplay::kMaxRollback`; a session set to predict further makes the fade wait one frame more than its own depth. The fade never changes that depth. The low health music's cut waits for the same nine frames. If the result is taken back, or the option is turned Off while the cut waits, the cut happens as in the original. A fade that has already begun finishes.

## How it works

| File | Part |
|---|---|
| `src/match_end_fade.h` | whether the match is over, and for how long |
| `src/music_fade.h` | the curve; it knows neither the game nor the music |
| `src/match_end_fade_hook.cpp` | the hooks that join them to the music's voice, on 0.0.1.3 and 0.0.2.3 |

The game runs its sound queue once per displayed frame, and the fade advances there by the time that passed, so it lasts the same at any frame rate. It multiplies the volume the game computes for its music and never keeps a voice alive: when the slot has another voice, or none, the fade is over. A pause holds it.

A late update does not jump. The fade moves by at most twice the time since the previous update (and never more than 0.1 s at once), and the time left over is paid back by the next updates, so a stall of up to half a second does not make the fade longer. A gap of more than 0.75 s is a game that stopped, not one that was slow: the fade goes on from where it was.

## Limits

- The volume changes once per frame, in steps of 2% of the original level or less at 60 FPS. After a stall the steps are larger while the time is paid back, at most 13% of the original level, and the game's mixer ramps each one.
- Below 10 updates a second the fade lasts longer than 1.5 seconds.
- After a win the fade begins 0.15 seconds after the result appears, because of the nine frames above.

## Tests

`.\tools\test.ps1 -Issue 18` runs everything on Windows and Linux (`-Platform Windows` or `-Platform Linux` for one of them). It needs the game files and opens no window or audio device.

| Suite | What it plays |
|---|---|
| `match_end_fade_*` | whole matches of the recompiled game, decided by its own code, and what the hooks do to the music |
| `match_end_fade_live_*` | a fight of the recompiled game and its own sound together: the game decides the match and asks for its sounds, and the fade is measured in memory |
| `match_end_fade_audio_*` | the end of a match through the game's own XAudio, measured in the samples the device receives |
| `match_end_fade_timing` | the length and the steps of the fade under slow, grouped, stalled and irregular updates |
| `match_end_fade_rollback` | the fade waits for the rollback depth of the session and leaves it alone |
| `match_end_fade_setting` | the option in the settings file and in the launcher |

Each defect the suites must notice is a test of its own, which runs the healthy scenarios first and passes only when the checks it names fail and no other does. The ones of `match_end_fade_*` run the whole suite both times.
