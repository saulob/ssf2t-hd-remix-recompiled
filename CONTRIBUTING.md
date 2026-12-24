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

## Running the checks

```powershell
.\tools\build.ps1                          # once, to configure the build and stage the runtime
.\tools\test.ps1                           # the whole gate, Windows and Linux (WSL)
.\tools\test.ps1 -Filter issues-19-26      # online access and purchase screen
.\tools\test.ps1 -Filter issue-22          # sound volume, channels and stability
.\tools\test.ps1 -Filter issue-23          # Character Select grid
.\tools\test.ps1 -Filter issue-17          # level of CPU opponents in Local Match
.\tools\test.ps1 -Filter issue-17-matrix   # the same for every fighter and level, not part of the gate
.\tools\test.ps1 -Filter launcher-lifecycle # Play starts the game and the launcher ends
.\tools\test.ps1 -List                     # step ids and names
.\tools\test.ps1 -Filter issue-23 -FailFast # stop at the first failure; -ShowFailures lists each one
```

The terminal ends with a short summary; `failures.txt` in the run folder has each group of failures with its evidence and logs. A group marked `similar symptoms` shares what was seen, not a proven cause.

A new suite needs a target under `ssf2t_runtime_tests` in `CMakeLists.txt`, an entry in `tools/test.ps1` and in `tools/test.sh`, and a line for its feature in `src/feature_parity.h`.
