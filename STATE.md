# STATE

Version/target: Bedrock 26.70 Windows x64 (package 1.26.7003.0 / 1.26.7001.0)
Builds in CI? (yes/no, last error): yes — run 49674639860 on `c5fdd15` (Seed Mode toggle + seed setting) passed all steps (Configure, Build `RelWithDebInfo`, Test ctest, Upload DLL; 6m57s). Earlier passing code runs: 49667183394 on `2345f19` (5m58s) and 49666007969 on `225e0b1` (5m41s). Earlier module failures, kept for history: run 49663826602 (`Gui.cpp` `categoryCard` used undeclared `dc`, and `IDC_ARROW` is `LPSTR` without `UNICODE`), run 49664956046 (only the `IDC_ARROW` line); fixed in `a802ed6` / `225e0b1`.
Tested in-game? (no — waiting on Windows PC / yes, date + result): no — waiting on Windows PC (no Bedrock install on the Linux dev box)
Done:
- Base forked from `miked06/baritone-bedrock` @ `f87a619` (v1.11.1) into `Cooljett1234567890/bedrock-anarchy-client`.
- Kept upstream's `.github/workflows/build.yml` (windows-latest, MSVC via CMake, `RelWithDebInfo`, ctest, artifact `BaritoneBedrock` with `BaritoneBedrock.dll`, `.pdb`, `BaritoneControlPanel.exe`).
- Added `STATE.md`, `CLAUDE.md`, and `AGENTS.md`.
- Phase 2 — Block ESP (`src/modules/jett/Esp.cpp`): scans the base's `WorldSnapshot` chunks on a per-chunk cache (keyed by chunk coords + `shared_ptr` identity + `ChunkData::revision()`, rescanned only when the chunk changed or block lists/water filter changed). Draws through-wall outlined boxes after the game's `renderLevel` pass using the base's `ui_fill_color` material (blended, depth test off) and restores shader color. Categories: Containers (chest, trapped chest, ender chest, barrel), Shulkers (all shulker boxes incl. undyed), Budding (budding amethyst only, not clusters), Custom (empty by default; editable list), Water sources (`minecraft:water` with `liquid_depth == 0`, optional underground Y range, connected water bodies larger than the "max natural body" limit excluded via bounded flood fill at scan time). Per-category toggle/color/max distance + global max distance; defaults OFF on first load. Scan budget 4 chunks/tick and ~4 ms, render cap 2000 boxes; `ChunkData::revision()` is bumped only when `WorldSnapshot::setBlock` actually changes a block (so `refreshAround` rewriting equal blocks does not force rescans).
- Pearl ESP (`src/modules/jett/Esp.cpp`): reads the base's per-tick `EntityInfo` cache (`Bot::get().player().entities()`), boxes thrown ender pearls (`minecraft:ender_pearl`) and dropped pearl items (`isItem && itemName == "minecraft:ender_pearl"`), toggle/color/max distance/keybind, default OFF.
- Phase 3 — Xray (`src/modules/jett/Esp.cpp` + `Gui.cpp` Xray page): configurable block list (defaults: diamond ore + deepslate variant, ancient debris, emerald ore + deepslate, gold ore + deepslate, iron ore + deepslate, coal ore + deepslate, lapis ore + deepslate, redstone ore + deepslate, chest), per-material color, max distance, toggle + keybind, through-wall boxes. LIMITATION recorded here: this base exposes only the post-terrain `LevelRenderer::renderLevel` hook (no chunk-rebuild/visibility-filter hook and signatures must not be guessed), so Xray is the closest working "highlight through walls" mode rather than hiding stone/terrain. It reuses the same snapshot cache/boxes as Block ESP.
- Phase 3.5 — Click GUI (`src/modules/jett/Gui.cpp`): in-DLL Win32/GDI window on its own thread, no external process, no ImGui/D3D hook. Pages: Block ESP (master toggle/keybind in sidebar, max distance, 5 category cards with toggle + click-to-expand RGB sliders + max distance, water filter card, searchable/checkable block picker with "add block" for names outside the catalog), Xray (toggle/keybind/max distance/how-it-works/block count/searchable picker), Pearl ESP (toggle/keybind/max distance/RGB), Keybinds (rebind for Block ESP, Xray, Pearl ESP, Click GUI). Auto Mine row in sidebar shows read-only upstream pathing status (green dot when a Baritone process is in control). Every edit publishes through `jett::pushConfig`, the game thread writes `baritone::Settings` and calls `Bot::saveSettings()` (`settings.txt`) immediately, and `#set`/control-panel changes are read back each frame so GUI stays in sync. Default ON/OFF all OFF; defaults: Block ESP = F6, Xray = F7, Pearl ESP = F8, Click GUI = Right Shift. While open the GUI releases the game's cursor grab (`cursorGrabbedFlag = false`) and restores the previous value when closed; it closes on Esc, the GUI hotkey, Alt+F4, or when focus returns to the game window.
- Seed Mode toggle (requested after Phases 1–4; Realm seed `-2537589530939630286`): settings `jettSeedMode` (bool, default OFF) and `jettSeed` (int64, default `-2537589530939630286`) in `Settings.h` (288 settings after `gen_settings_doc.py`). GUI: "Seed Mode" row with toggle in the sidebar, a "SEED MODE (MINING)" card on the Xray page with the on/off state, an editable world-seed field (digits/`-`, Enter or Apply, Esc cancels) and a note card on the Block ESP page; page subtitles and the sidebar sub-label change while it is ON; every change goes through `jett::pushConfig` → `Settings` + `settings.txt` immediately and survives restart; `#set jettSeedMode true` / `#set jettSeed <n>` stay in sync. Behaviour: OFF (default) = original live chunk-snapshot scan, Block ESP categories (containers, shulkers, budding amethyst, custom, water) + Xray block list = base hunting exactly as before. ON = mining ore view: both Block ESP and Xray render only the Xray/ore block list (within the active module distance; Block ESP categories are hidden). Seed Mode is part of `classificationKey`, so toggling it or editing the seed rebuilds the per-chunk cache.
- Seed-based ore prediction limitation (recorded, not guessed): true seed-predicted ore coordinates for Bedrock 26.70 cannot be implemented honestly with what is publicly verifiable. Bedrock's ore feature RNG (chunk-seed derivation, per-rule hash, MT19937 draw order, decoration order, biome/feature selection) is undocumented by Mojang; Java Edition algorithms/Cubiomes do not apply to Bedrock ores; third-party Bedrock ore sites are closed source and advertise only approximate accuracy (e.g. 85–96%, "may not be 100%"), and the only open-source Bedrock worldgen engine found (`stirante/featurelab`, Go) needs the vanilla behavior pack + biome/terrain/cave data and is not a drop-in predictor. So Seed Mode does NOT fabricate seed-derived ore coordinates: it uses the authoritative live chunk snapshot for ore boxes in loaded chunks (which always contain the real blocks) and keeps `jettSeed` stored/displayed as the seed setting for a future verified Bedrock predictor. Structure prediction was not added (user wants base hunting on the original live scan).
- Phase 4 — Auto Mine verified as existing upstream feature (not rewritten): `#mine [amount] <block> [block...]` (e.g. `#mine 64 diamond`, `#mine 32 wood`, `#mine iron coal`, `#mine ancient_debris`; ore families include deepslate variants, item names map to ores, `wood`/`log`/`leaves`/`planks` expand), `#goto <x y z | x z | y | block>` (block form looks in loaded chunks + long-distance cache), `#blacklist` (during `#goto <block>`/`#mine`, ignore closest target), `#stop` (stop all bot activity), `#find <block> [block...]`, `#path`, `#goal`, `#thisway <distance>`. Status shown live in the GUI sidebar. In-game execution still to be exercised on the Windows PC (checklist below).

In progress:
- None on the dev box; module code compiles and all offline tests pass in CI.

Next up:
- Windows PC: complete the Phase 5 checklist (in-game verification of Block ESP, Xray highlight, GUI, persistence, Auto Mine, Seed Mode toggle + seed field). Fix anything found there one commit at a time and update this file in the same commit.
- Seed Mode real seed-predicted ore coordinates: blocked until a verified open Bedrock 26.70 ore-generation algorithm/pack is available; do not guess or copy unverified third-party approximations. The seed setting, toggle, GUI, persistence and mining-view target path are in place for such a provider.

Upstream files touched (keep this list short):
- `CMakeLists.txt` — add `src/modules/jett/*.cpp src/modules/jett/*.h` to `DLL_SOURCES`.
- `src/baritone/Settings.h` — appended `jett*` `X(...)` entries to `BARITONE_SETTINGS` (incl. `jettSeedMode`, `jettSeed`).
- `docs/SETTINGS.md` — regenerated with `python3 tools/gen_settings_doc.py` for the new settings (288 settings).
- `src/baritone/world/WorldSnapshot.h` — `ChunkData::revision()` + `bumpRevision()`.
- `src/baritone/world/WorldSnapshot.cpp` — bump revision on `WorldSnapshot::setBlock` (in-place block write).
- `src/core/Bot.cpp` — `jett::init()` after hooks install in `Bot::start()`, `jett::shutdown()` in `Bot::stop()`.
- `src/hooks/GameHooks.cpp` — `jett::onTick()` in `subTick`, `jett::onFrame()` in `update`, `jett::render(renderer, screen)` in `renderLevel`.
- New files only: `src/modules/jett/Config.h`, `Config.cpp`, `Internal.h`, `Jett.cpp`, `Esp.cpp`, `Gui.cpp`.

Decisions / don't redo:
- Never invent or guess signatures, offsets, vtable slots, or calling conventions. If a signature is missing or stale, stop and record it here.
- Keep the base's exact-package version check. Do not remove it.
- All new client code lives in `src/modules/jett/`. Upstream files are touched only at minimal registration points and every touched file is listed above.
- Reuse the base's tick/input/camera/chat/render hooks, its `WorldTracker` / `WorldSnapshot` chunk copy, its `PathRenderer` line/box conventions, its `settings.txt` storage, and its single-DLL injection.
- No new hooking framework, no second injector, no external overlay process.
- All modules default OFF on first load. Every toggle is runtime-rebindable and persisted.
- One fix/feature per commit; update this file in the same commit; push to `main` only when CI compiles; broken work goes on a `wip` branch.
- Xray = through-wall highlight boxes (not terrain hiding) because no chunk-rebuild/visibility hook exists in the base; documented above.
- Seed Mode = global toggle, not per-module: OFF keeps the original live chunk scan for base hunting; ON switches both Block ESP and Xray to the mining ore list (Xray blocks) with `jettSeed` stored/displayed. Do not replace the live snapshot scan with guessed/hallucinated seed-derived ore positions; only add seed-predicted coordinates if a Bedrock 26.70 algorithm is verified (see limitation above).
- Rendering uses the existing `renderLevel` hook + `ui_fill_color` material (same as PathRenderer's ignore-depth lines); no new render hook.

Known bugs:
- None yet (untested in-game by design). Untested risks to check first on Windows: GUI DPI/scaling and input while the game window has focus, cursor grab release/restore, topmost/z-order of the GUI over fullscreen Minecraft (use windowed/borderless if the GUI is not visible), settings round-trip with `#set`, ESP colors/width at different distances.

## Phase 5 — On the Windows PC (checklist)

1. Install/update Bedrock, confirm version shows 26.70 (package 1.26.7003.0 or 1.26.7001.0).
2. Download the CI-built artifact (`BaritoneBedrock`) and inject `BaritoneBedrock.dll` the same way the base is injected (see `docs/BUILDING.md` / `tools/inject.py`). Check the base's log file for load/version-check messages (should include `Jett modules loaded: ...`).
3. Test in a singleplayer world first:
   - open the GUI with Right Shift (or the rebound key);
   - toggle each hack from the GUI (sidebar toggles and F6/F7/F8) and confirm chat/log messages;
   - change the ESP block selection in the picker and confirm the boxes update;
   - Auto Mine `#mine 16 <block>` a common block, confirm the sidebar status changes and `#stop` cancels it;
   - toggle Block ESP near a chest / shulker / budding amethyst / underground water; confirm containers, shulkers, budding amethyst only, and water source filtering (underground Y range + max natural body);
   - toggle Xray underground and confirm through-wall ore highlight for selected blocks;
   - Seed Mode toggle (sidebar / Xray page): with it OFF confirm the original categories + Xray behave as before; turn it ON and confirm Block ESP + Xray show only the Xray ore list (Block ESP categories hidden); edit the seed field (default `-2537589530939630286`), press Enter/Apply, confirm it saves to `settings.txt` (`jettSeedMode`, `jettSeed`) and survives restart; confirm `#set jettSeedMode true/false` stays in sync with the GUI;
   - throw an ender pearl and check Pearl ESP;
   - confirm the GUI releases the mouse and restores cursor grab on close (Esc, hotkey, clicking game);
   - rebind keys and confirm they take effect immediately;
   - restart the game and confirm GUI settings persisted in `settings.txt`.
4. Only after singleplayer works: join the anarchy Realm and repeat.
5. If it crashes: save the log + exact step that crashed, put both in `STATE.md`, commit, and debug from there. One fix per commit.
