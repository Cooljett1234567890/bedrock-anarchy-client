# STATE

Version/target: Bedrock 26.70 Windows x64 (package 1.26.7003.0 / 1.26.7001.0)
Builds in CI? (yes/no, last error): yes — baseline fork run 49659608196 on `main`: Configure, Build (`RelWithDebInfo`), Test (ctest) and Upload DLL all green (5m19s, artifact `BaritoneBedrock`).
Tested in-game? (no — waiting on Windows PC / yes, date + result): no — waiting on Windows PC (Phase 1 is build-only)
Done:
- Base forked from `miked06/baritone-bedrock` @ `f87a619` (v1.11.1) into `Cooljett1234567890/bedrock-anarchy-client`.
- Kept upstream's `.github/workflows/build.yml` (windows-latest, MSVC via CMake, `RelWithDebInfo`, ctest, artifact `BaritoneBedrock` with `BaritoneBedrock.dll`, `.pdb`, `BaritoneControlPanel.exe`).
- Added `STATE.md`, `CLAUDE.md`, and `AGENTS.md`.

In progress:
- Phase 1: proving the unmodified fork compiles in CI before any module code.

Next up:
- Phase 2: Block ESP (snapshot-backed, per-chunk cache, outline boxes through walls, per-category toggles/colors/max distance, water filters, optional pearl ESP).
- Phase 3: Xray (closest working version that fits the base's render hook; document limitations).
- Phase 3.5: in-DLL click GUI (toggles, searchable block pickers, sliders, keybinds, immediate save).
- Phase 4: verify existing Auto Mine (`#mine` / `#goto`) and document exact commands.

Upstream files touched (keep this list short):
- None yet (Phase 1 baseline only adds new files: `STATE.md`, `CLAUDE.md`, `AGENTS.md`).

Decisions / don't redo:
- Never invent or guess signatures, offsets, vtable slots, or calling conventions. If a signature is missing or stale, stop and record it here.
- Keep the base's exact-package version check. Do not remove it.
- All new client code lives in `src/modules/jett/`. Upstream files are touched only at minimal registration points and every touched file is listed above.
- Reuse the base's tick/input/camera/chat/render hooks, its `WorldTracker` / `WorldSnapshot` chunk copy, its `PathRenderer` (lines/boxes with ignore-depth), its settings storage, and its single-DLL injection.
- No new hooking framework, no second injector, no external overlay process.
- All modules default OFF on first load. Every toggle is runtime-rebindable and persisted.
- One fix/feature per commit; update this file in the same commit; push to `main` only when CI compiles; broken work goes on a `wip` branch.

Known bugs:
- None yet (untested in-game by design).

## Phase 5 — On the Windows PC (checklist)

1. Install/update Bedrock, confirm version shows 26.70 (package 1.26.7003.0 or 1.26.7001.0).
2. Download the CI-built artifact (`BaritoneBedrock`) and inject `BaritoneBedrock.dll` the same way the base is injected (see `docs/BUILDING.md` / `tools/inject.py`). Check the base's log file for load/version-check messages.
3. Test in a singleplayer world first:
   - open the GUI with its keybind;
   - toggle each hack from the GUI;
   - change the ESP block selection in the picker and confirm the boxes update;
   - Auto Mine `#mine` a common block;
   - toggle ESP near a chest / budding amethyst / water;
   - toggle Xray underground;
   - restart the game and confirm GUI settings persisted.
4. Only after singleplayer works: join the anarchy Realm and repeat.
5. If it crashes: save the log + exact step that crashed, put both in `STATE.md`, commit, and debug from there. One fix per commit.
