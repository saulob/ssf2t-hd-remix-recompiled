# CPU opponent colors

The **CPU Opponent Colors** option (Gameplay page, setting `ssf2t_cpu_palette`) sets the colors of the fighters the CPU plays in offline matches, as asked in [Issue #20](https://github.com/saulob/ssf2t-hd-remix-recompiled/issues/20). A missing or unknown value counts as `remix`.

| Option | Value | CPU opponents wear |
|---|---|---|
| HD Remix Default | `remix` | the color the game picks, untouched |
| Classic SFII Colors | `classic` | the fighter's original color |
| Random Colors | `random` | one of the fighter's own colors, drawn once per fight |

The option is about colors only. It has nothing to do with the Classic play style, and it works in both styles.

## Where it applies

| Match | Effect |
|---|---|
| Arcade against the CPU, HD Remix and Classic, player on either side | yes |
| Local Match against the CPU, on either side | yes |
| Continue, Restart Match, rematch and the next Arcade opponent | the color of the new fight |
| A second player who joins the Arcade, Local Match of two players | none |
| Training | none: the dummy keeps the color picked for it |
| Online Match, Player Match, developer Netplay Test | none |
| Demonstration and bonus stages | none |

What counts is the match being played. Turning Online Play on in the launcher does not turn the option off for offline matches.

## Original colors

Every fighter but Akuma has ten colors, 0 to 9. The game keeps the ones from before Super Street Fighter II as 8 and 9, and color 0 is the Super Turbo one.

| Fighter | Color | Look |
|---|---|---|
| Ryu | 8 | white |
| E. Honda | 8 | light blue |
| Blanka | 9 | green skin (8 is yellow in the HD art) |
| Guile | 8 | green |
| Ken | 8 | red |
| Chun-Li | 8 | blue |
| Zangief | 8 | red |
| Dhalsim | 8 | yellow shorts |
| M. Bison | 8 | red |
| Sagat | 8 | purple shorts |
| Balrog | 8 | light blue |
| Vega | 8 | purple |
| Cammy | 8 | green |
| T. Hawk | 8 | light blue |
| Fei Long | 8 | black |
| Dee Jay | 8 | orange |
| Akuma | 10 | his usual look; 11 is his only other one |

A fighter has two palettes per color: the HD one, which paints every fighter on screen in both play styles, and the sixteen arcade pens, which the game still loads for its original sprites. The numbers mean the same color in both, with two exceptions made by the HD artists:

- **Blanka**: the arcade pens give 8 and 9 the same yellowish skin and change only the hair. In HD, 8 is yellow and 9 is green.
- **Akuma**: the hair of 11 is white in HD and red in the arcade pens.

## The same fighter on both sides

The player keeps the color they picked. If the CPU's original color is the same, or too close to tell the two apart, the CPU takes the other old color, or else the first one that differs. Random Colors leaves the close ones out of the draw. HD Remix Default does what the game does.

## Fighters with one look

Evil Ryu and Violent Ken have a single look, which is what sets them apart from Ryu and Ken, so all three options leave them as they are. A CPU Ryu against a player's Evil Ryu is not a mirror match and gets Ryu's color.

## Limits

- The game has one fixed large portrait for Sagat, Vega, Fei Long and Akuma, with no colors to choose from. Their fighters change color, their portraits do not.
- Two Evil Ryus or two Violent Kens differ in HD, but their packages have one set of arcade pens for both.
- The Arcade's hidden Akuma is announced as M. Bison on the VS screen, as in the original.

## How it works

The code is in `src/character/cpu_palette.h` and `src/character/cpu_palette_hook.cpp`. The game sets up each match in one function, which also picks the color of an Arcade opponent. The port lets it finish and then writes the color of the CPU's fighter, one byte the VS screen, the fight and its palettes are all read from. Nothing runs per frame, and no game file or shared table is changed. Random Colors has a generator of its own, because the game's decides the fight.

[HDRemixEnhanced](https://github.com/BTr-RJ/HDRemixEnhanced) by BTr-RJ, a GPL-2.0 fork of this port, had the feature first and was the reference for it. The code here was written for this port.
