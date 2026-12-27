# Contributing

## Every fix comes with a regression test

A fix for a GitHub issue or a launcher bug report includes at least one automated regression test that reproduces the defect and validates the fix.

- The test is part of the official gate: `tools\test.ps1` on Windows and `tools/test.sh` for Linux. A test that no runner executes does not count.
- It covers every variant the defect can reach: Base013 and TU023, Windows and Linux.
- It exercises production code: the real sources and hooks and, where it matters, the recompiled game images and the game files. Searching source text, or a mock standing in for the fixed logic, is not enough on its own.
- It shows that the old behaviour is detected: a mutant build, or a switch that reintroduces the defect, makes it fail.
- It is headless: no window, no audio, no game or launcher run.
- It reports only what ran. A missing tool, service or game file is `NOT RUN`, which fails the gate, never a pass.
- A scenario that can be automated is not handed to the user as a manual test. When part of one truly cannot be, automate the rest and state exactly what is not covered and why.
- It is registered for its issue number in `tools/issues.json`, so `tools\test.ps1 -Issue NUMBER` runs it.
- A fix is not validated by reading the code, or by generic suites that never exercise the defect.

## Validating a fix

```powershell
.\tools\test.ps1 -Issue 2                  # after fixing issue #2: its tests and counterproofs, Windows and Linux
```

That run is the validation of the fix: it builds only what its tests need and passes only when every one of them passed. The whole gate (`tools\test.ps1` without arguments) is for general reviews, version preparation and releases, not for each fix.

```powershell
.\tools\test.ps1 -ListIssues                # registered issues and how many tests each has
.\tools\test.ps1 -Issue 19,26               # several issues; shared builds and tests run once
.\tools\test.ps1 -Issue 23 -Platform Windows # one platform
.\tools\test.ps1 -Issue 17 -List            # what would run
```

A record in `tools/issues.json` names suite step ids without the platform prefix (`*` covers the variants): `tests`, `counterproofs`, `linuxTests` and `linuxCounterproofs` for what exists on Linux alone, `evidence` for why those tests belong to the issue, or `sameTestsAs` another number. Register only a proven association. `-Issue` exits 0 when everything passed, 1 when something failed, crashed, timed out or was blocked, and 2 when `-Filter`, `-SkipLinux` or `-SkipRuntime` left part of the scope out.

## Running the checks

The Linux half needs the packages listed in `tools/setup-linux-build-env.sh`; the file picker suite uses `dbus` and `libdbus-1-dev` from that list.

```powershell
.\tools\build.ps1                          # once, to configure the build and stage the runtime
.\tools\test.ps1                           # the whole gate, Windows and Linux (WSL)
.\tools\test.ps1 -Filter netplay            # steps matching an id or name, with what they need
.\tools\test.ps1 -Filter issue-23          # the wider set of suites around a fix (also issue-2, issue-13, issue-17, issue-22, issues-19-26)
.\tools\test.ps1 -Filter issue-17-matrix   # every fighter and level, not part of the gate
.\tools\test.ps1 -Filter issue-13-matrix   # Akuma's fixes against every fighter, not part of the gate
.\tools\test.ps1 -Filter launcher-lifecycle # Play starts the game and the launcher ends
.\tools\test.ps1 -Filter launcher-performance # the launcher's renderer, frame limits, recovery and hand-over
.\tools\test.ps1 -Filter runner-log-throughput # the validation runner itself: large outputs, slow terminals, limits, Ctrl+C
.\tools\test.ps1 -Filter runner-log-benchmark  # its times and memory for each volume, not part of the gate
.\tools\test.ps1 -Filter worker-admin       # bug reports: the Worker, the admin page, My reports and the Bug Report page
.\tools\test.ps1 -Filter minidump           # crash dumps: writing, matching with the log, consent, upload, the Worker and the admin page
.\tools\test.ps1 -List                     # step ids and names
.\tools\test.ps1 -Filter issue-23 -FailFast # stop at the first failure; -ShowFailures lists each one
```

The terminal ends with a short summary; `failures.txt` in the run folder has each group of failures with its evidence and logs. A group marked `similar symptoms` shares what was seen, not a proven cause.

A fix that changes how a fight plays is tested in fights: `tests/fight_arena.h` boots a recompiled image, starts a round between any two fighters and steps it frame by frame with scripted pads. `tests/versus_cpu_ai_tests.cpp` and `tests/akuma_combat_tests.cpp` are built on it.

A new suite needs a target under `ssf2t_runtime_tests` in `CMakeLists.txt`, an entry in `tools/test.ps1` and in `tools/test.sh`, its issue number in `tools/issues.json` when it proves a fix, and a line for its feature in `src/feature_parity.h`.
