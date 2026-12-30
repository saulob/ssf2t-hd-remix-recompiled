# Launcher visual system

The launcher is the TRG Launcher (`third_party/trg-launcher`, v1.1.0, unmodified) built from a patched copy:
`patches/trg-launcher/*.patch` are applied in order by CMake at configure time. `0001`–`0007` are the port's own
changes (hyperlinks, download headers and allowed URLs, Linux file dialog, Ctrl+S in text inputs, the UI translator and
the Sponsor link). `0008`–`0016` carry the launcher's layout and visual system.

## Window and renderer

The launcher runs inside the ReXGlue app's `OnConfigure`, when the runtime's modules are loaded but no game window, GPU
device, audio or guest memory exists. It owns its SDL window, SDL renderer and ImGui context, and closes all three before
the runtime starts the game's Direct3D 12 or Vulkan renderer. Settings changed in it reach the game in the same process;
only another game version (Title Update installed or removed) restarts the program. The game's graphics driver is first
asked for its cards when the Graphics page is opened, so a broken one does not keep the launcher from opening.

| File | Role |
|---|---|
| `src/launcher.cpp` | the pages; no renderer calls |
| `src/launcher_host.*` | window, SDL renderer, ImGui backends, events, the loop |
| `src/launcher_renderer.h` | which renderers are tried, the test frame, the recovery record |
| `src/launcher_journal.*` | the record's file in `user_data`, held by one launcher at a time |
| `src/launcher_pacing.h`, `src/launcher_loop.h` | when a frame is drawn and how long the loop waits |
| `src/launcher_arguments.h` | `--launcher`, `--launcher-renderer` |
| `third_party/imgui-backends` | Dear ImGui 1.92.5's SDL3 and SDL_Renderer backends, unmodified |

- Renderers: Direct3D 11 then software on Windows; OpenGL, OpenGL ES 2 then software on Linux. SDK patch 0081 builds SDL3
  with them. `d3d11.dll` and `dxgi.dll` come from the system folder only.
- A renderer is accepted after a test texture, a clear, a draw and a present all succeed. A refused one is released with
  its window before the next is tried. Three failed presents in a row later on also move the launcher to software.
- An accelerated attempt is on record until the launcher's first frame. A record left behind means a crash or a hang, and
  Auto then uses software until the port's version changes or `--launcher-renderer` asks for acceleration.
- Frame rates: 60 in use, 30 while an operation shows progress, 15 after 3 s without input, 5 without focus, none while
  minimized or hidden. Input, a controller command or a change of state ends a wait. The game's pacing is not involved.
- The log has one `Launcher loop:` line per state, written when the launcher closes or a state is first left.

## Where the visual patches come from

`0008`–`0011` reproduce the final state of the TRG layout and polish patches of the sister port that shares this
launcher library, re-applied onto this port's patch stack and merged by hand where the translator and Sponsor patches
differ. They add `trg/layout.h` (every metric in logical pixels) and `trg/page_navigation.h`.

| This port | Concept | Origin |
|---|---|---|
| `0008-compact-layout` | type scale, control height, row padding, compact header and footer, sidebar icon slot (`Page::icon`), `Ui::RowLeft`/`RowControl`/`InfoGrid` | sister `0006` |
| `0009-page-frames-and-sidebar-footer` | one page per frame, sidebar and footer alignment, keycap shortcuts, outlined panels | sister `0007`, `0008` |
| `0010-visual-polish` | Sponsor card and button, panel borders, text hierarchy | sister `0009` |
| `0011-final-polish-and-row-rhythm` | stable scrollbar gutter, drawn row separators, row rhythm, sidebar proportions and adaptive sidebar rows | sister `0010`–`0015` |
| `0012-translate-remaining-text` | translates input hints, task labels and section titles | this port |
| `0013-achievement-card-type` | achievement cards use the type scale | this port |
| `0014-sponsor-before-footer-note` | in a narrow window the footer note gives way to the Sponsor button | this port |
| `0015-device-pixel-ratio` | `Launcher::SetPixelRatio`: icons, panel borders and separators land on whole device pixels | this port |
| `0016-file-dialog-outcomes-and-overlay` | native file dialogs report why they did not answer, without a shell; `LauncherConfig::overlay` draws the port's file picker over the pages | this port |
| `0017-small-windows` | in a window as short as 768x388 (1920x1080 at 225%) every page stays in the sidebar, descriptions and labels wrap, and the footer's text never runs under its buttons | this port |

Not ported: the sidebar count badge (`Page::badge`), which this launcher does not use.

## Page icons

`assets/launcher/icons/*.svg` are compiled into the executable (`cmake/embed_files.cmake`) and rasterized with
nanosvg (`third_party/nanosvg`) at the exact pixel size the sidebar asks for: `kSidebarIcon * scale * framebuffer scale`,
rounded to whole pixels, so icons stay sharp at 100%, 150% and 225%. The program draws the launcher in logical units, so it
tells the launcher the display scale with `SetPixelRatio`; without it the icons are rasterized at logical size and enlarged. The image is white; the sidebar tints it (selected:
on-accent, hovered: text, idle: dim). `src/launcher_pages.h` maps each page to its file; `assets/launcher/icons/SOURCES.md`
records the sources and licences.

| Page | Icon |
|---|---|
| Play | play |
| Display | monitor |
| Graphics | sliders |
| Gameplay | gamepad |
| Online | globe |
| Achievements | trophy |
| Controls | keyboard |
| Bug Report | bug file |
| About | info |

## Pages

- Online: label-size tabs on a crisp row line; friend requests, the required Connection test and the Lobby list as
  cards; the Friend Code as an emphasized row with a full-width Copy; controls fill the right column; the Lobby players
  sit in one bordered list.
- Bug Report: the same page as the sister port's: the four numbered sections, the selected-log facts with View selected
  log, My reports with rows and an expanded card, the Remove confirmation dialog, and content kept clear of the
  scrollbar (`src/page_margin.h`, which reads the window from `GetCurrentContext()` because the runtime does not export
  `GImGui`).
- Play: the Title Update button stacks under the game button instead of halving a narrow column; the long package note
  moved under the row.
- Achievements: the summary and cards use the type scale.

## Tests

`ssf2t_launcher_visual_tests` checks the page order, that every page has an icon that rasterizes at 21, 32 and 47 px, the
sidebar fit for every window height, the layout constants, the footer shortcuts and that the launcher is wired to the
patched TRG. `ssf2t_localization_tests` checks that every label, help and button text a page hands to the launcher has a
pt-BR row and that sidebar names and footer shortcuts keep their shape in pt-BR. They compare no pixels.

`tests/launcher_*_scenarios.cpp` cover the renderer choice, the loop, the window and the hand-over to the game without a
window or a graphics card: SDL runs on its dummy video driver and `tests/launcher_sdl.*` injects the refusals. Each
`ssf2t_launcher_defect` line in `CMakeLists.txt` builds a copy with one defect, which must fail exactly the named check.
`.\tools\test.ps1 -Filter launcher-performance` runs them.
