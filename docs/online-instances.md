# Two instances on one PC

Opens two copies of the game side by side to test online play with yourself. Both use the same official online service as
every other player, and everything online works as in a normal start: identity, friend codes, lobby, invites,
connection test, UPnP, direct connection and relay. No server or Node.js is needed.

Build the game first (`.\tools\build.ps1 -RequireTitleUpdate`, on Linux `./tools/build.sh`).

## Start

```powershell
.\tools\online-instances.ps1                                          # controller 1 and controller 2
.\tools\online-instances.ps1 -Controller1 keyboard -Controller2 pad1  # keyboard and one controller
.\tools\online-instances.ps1 -Player 2                                # one player only
```

Linux takes the same options: `./tools/online-instances.sh`.

| Option | Values | Default |
| --- | --- | --- |
| `-Player` | `1`, `2` | both |
| `-Controller1`, `-Controller2` | `keyboard`, `pad1` to `pad4` | `pad1`, `pad2` |
| `-Audio` | `Player1`, `Player2`, `Both`, `Muted` | `Player1` |
| `-DryRun` | sets the profiles up and prints what would start | |

Each player keeps its own controller, with or without the focus. The keyboard plays in the focused window only. A silent
player runs as the heard one; only its output is muted. Player 1 opens on the left and player 2 on the right (some
Wayland desktops place windows themselves).

## Play each other

1. On each launcher's **Online** page turn Online play on and run the **Connection test**.
2. Copy player 1's friend code, add it under **Add a friend** on player 2, and accept on player 1. Friend codes and
   friendships stay for the next runs.
3. Press **PLAY** on both, then **Multiplayer > Online Match**.
4. Host a match on one and invite the other from the game's screen, or use **Find Match**.

The instances are ordinary players of the official service: other players can see a public room you create, and Find
Match can pair an instance with someone else.

## Status, close, logs

```powershell
.\tools\online-instances.ps1 -Status
.\tools\online-instances.ps1 -Stop             # both
.\tools\online-instances.ps1 -Stop -Player 2   # one
```

`-Stop` closes only this build running on these two profiles. It asks each game to close and ends it only if it stays;
a game that is still open afterwards is reported and the command fails.

Each player has `build\online-instances\player1` or `player2`: `user_data` (settings, online identity, saves, progress)
and `logs`. The first start copies the display settings of `build\user_data` (on Linux, of the user folder beside the
program) and never its online identity. Deleting a player's folder also deletes its identity, so it gets a new friend
code.

The two share the installed game, so their launchers do not update, install or remove game files. Each takes UDP port
7001 or 7002, or any free one when another program holds both.
