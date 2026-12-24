# Akuma bug fixes

The **Akuma bug fixes** option (Gameplay page, setting `ssf2t_akuma_bug_fixes`, off by default) corrects the four bugs designer David Sirlin lists for HD Remix Akuma in [his article](https://www.sirlin.net/sf-hdr/akuma), as tracked in [Issue #13](https://github.com/saulob/ssf2t-hd-remix-recompiled/issues/13). It is experimental: experienced players have not validated it yet.

Sirlin describes the bugs, but gives almost no numbers. The sizes and frames below come from the game's own data and code, on both builds (0.0.1.3 and 0.0.2.3). They are a reconstruction, not official values.

## Where the fixes apply

| | Option Off | Option On |
|---|---|---|
| HD Remix Akuma in Local Match and Training, played by a person or by the CPU | original | four fixes |
| HD Remix Akuma played by a person in Arcade | original | four fixes |
| Akuma as the hidden opponent in Arcade, and a player's Akuma facing him | original | original |
| Classic Akuma | original | original |
| Online Match and the developer Netplay Test | original | original |
| Every other fighter, Evil Ryu included | original | original |

Online play stays original because the option is not negotiated: two games that disagree on a hit would stop matching. The option is independent of **Enable Akuma**, which only makes him selectable.

The hidden opponent in Arcade is an exception of the game itself: even in HD Remix it loads the Classic fighter data for that fight, for both sides. The four bugs belong to the Remix data, so the option leaves that fight alone.

The code is in `src/character/akuma_bug_fixes.*`. The Dragon Punch and red fireball fixes change 24 bytes of the Remix Akuma's animation data when a match loads, and put them back when the option no longer applies. The other two change no data.

## Air fireball

Every strength and every frame of the projectile uses the same attack box. Distances are in the game's pixels, from the projectile's position, with positive numbers towards the front:

| | Back | Front | Width | Bottom to top |
|---|---|---|---|---|
| Original | -2 | 16 | 18 | 0 to 20 |
| Corrected | 2 | 16 | 14 | 0 to 20 |

**Cause.** The box starts 2 px behind the projectile's position. That back edge lies under the drawn ball, and on the ball's widest frame up to 3 px of it are empty, so the fireball hits an opponent who is already past it.

**Correction.** Only the back 4 px are removed. The front, height, position, speed, damage, stun, animation and picture stay as they were. The box is not scaled or centred again. The same 4 px disappear behind the projectile against every opponent, on both sides of the screen: a standing Ryu, for example, was hit up to 27 px behind it and is now hit up to 23 px behind it.

**Isolation.** Classic Akuma reads the same box table, so the table is never written. When the game compares this box with an opponent, `TestAttackOverlap` gives it a corrected copy for that one comparison. It does so only in HD Remix, only for this box, and only when the projectile belongs to Akuma.

## Dragon Punch

**Cause.** The first two animation frames show the same pose. The first lasts 1 tick and has no attack; the second lasts 3 ticks (4 for heavy) and carries the strongest hit of the move. The hit itself is a normal part of the move: its damage was set for each strength in HD Remix, and Ken's heavy Dragon Punch is built from the same three hits. Only its timing is wrong.

**Correction.** The two frames trade lengths. The startup pose is now shown for 3 ticks (4 for heavy) without an attack, then the same hit is active for 1 tick. Every later frame starts when it always did. No attack, box or damage value changes.

| | Light | Medium | Heavy |
|---|---|---|---|
| First frame that hits, original | 2 | 2 | 2 |
| First frame that hits, corrected | 4 | 4 | 5 |
| Frames with the strong hit, original | 2 to 4 | 2 to 4 | 2 to 5 |
| Frames with the strong hit, corrected | 4 | 4 | 5 |
| Frames with the two later hits, unchanged | 5 to 22 | 5 to 30 | 6 to 35 |
| Invulnerable frames, unchanged | 1 to 22 | 1 to 30 | 1 to 35 |
| Length without contact, unchanged | 44 | 55 | 67 |

Damage to a standing Ryu, hit by hit, from the same start (full health is 144). The gap is the distance between the two fighters:

| Gap | Light | Medium | Heavy |
|---|---|---|---|
| 30, original | 21 + 7 + 7 = 35 | 20 + 10 + 9 = 39 | 22 + 8 + 8 = 38 |
| 30, corrected | 19 + 7 + 7 = 33 | 20 + 10 + 9 = 39 | 23 + 8 + 8 = 39 |
| 60, both | 7 + 8 = 15 | 9 + 11 = 20 | 8 + 12 = 20 |
| 70, both | 7 + 8 = 15 | 9 + 7 = 16 | 8 + 8 = 16 |
| 80, both | 7 + 8 = 15 | 9 + 7 = 16 | 8 |
| 90, both | 10 | 7 | 8 |

The game draws each hit's damage at random, with new numbers every frame, so a hit that lands two frames later can take a little more or less. When the original move is started later, so that its strong hit lands on the same frame, it takes exactly the same.

**Safe jumps.** The original beats every one of them. Now a jump that lands in time blocks. The latest jump that still blocks lies between the ones that work against Ken and against Ryu:

| Latest safe jump, in frames before Akuma stands up | Light | Medium | Heavy |
|---|---|---|---|
| Against Ken | 47 | 47 | none |
| Against Akuma, corrected | 46 | 46 | 45 |
| Against Ryu | 45 | 45 | 45 |

A later jump still loses to the Dragon Punch.

**What the startup changes besides.** These follow from the hit coming later, and the damage is not adjusted to hide them:

- In a combo the target slides away while the startup runs. Against Ryu, a low punch into the Dragon Punch still combos, but the short strong hit no longer reaches him: about 38 damage becomes 15 to 20. Against Zangief all three hits still land.
- An opponent who blocks next to Akuma can block the third hit too, for 2 more damage. Ken's heavy Dragon Punch does the same.
- Against a jump-in, the early hit sometimes knocked the opponent away alone. The later hits now connect more often, so against a Ryu who jumps in with a kick the average damage rises by 15 to 23%. The most one Dragon Punch takes there stays the same (39 to 45).

## Red fireball

The first four frames had no hurt boxes, so nothing could hit or throw Akuma. They now have the standing boxes the rest of the startup already uses. An attack that lands there stops the move, and the projectile does not come out. From the fifth frame on, the move is unchanged.

## Raging Demon

After blocking an air fireball, an opponent who held up was often grabbed on the frame between the end of blockstun and the jump. While the opponent holds up in that frame, the dash now waits, so the jump always starts. Blocking, crouching or standing still is grabbed as before, and so is pressing up too late.

## Tests

```powershell
.\tools\test.ps1 -Issue 13                 # the tests and counterproofs of these fixes, Windows and Linux, both builds
.\tools\test.ps1 -Filter issue-13-matrix   # the same rules against every fighter
```

`tests/akuma_combat_tests.cpp` plays these situations on the recompiled game with the port's hooks and compares Off with On frame by frame. The fighters' animation tables come from the game's own loader, which picks different ones for a player, the CPU, Classic and Arcade. Each counterproof first passes without a defect, then adds one defect, such as the original box or a fix that leaks into Classic, and must fail for that reason alone.

What tests cannot decide is whether the new air fireball feels right to HD Remix players. Please report that on Issue #13.
