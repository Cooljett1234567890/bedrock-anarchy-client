# Agent rules — Bedrock Anarchy Client

This repo is a fork of `miked06/baritone-bedrock` with two small add-on modules
(Block ESP and Xray) plus an in-client click GUI, kept in their own folder so
upstream signature updates can be rebased without untangling a merge.

## Commit rules (non-negotiable)

- After **every** bug fix or feature: update `STATE.md` in the same commit, then
  commit and push before starting the next thing.
- `main` must always compile in CI. Broken work goes on a `wip` branch.
- One fix/feature per commit.
- Update the "Upstream files touched" list in `STATE.md` whenever an upstream
  file is edited, and keep that list as short as possible.

## Architecture rules

1. Keep the new modules separate from upstream code. All new code goes in
   `src/modules/jett/`. Touch upstream files only at minimum registration
   points, and list every upstream file touched in `STATE.md`.
2. Reuse the base's existing systems: tick/input/camera/chat/render hooks, the
   `WorldTracker` / `WorldSnapshot` chunk snapshot, the config/settings file,
   and the base's control panel/renderer where it makes sense.
3. No new hooking framework, no second injector, no external overlay process.
   One DLL, injected the same way the base already is.
4. Everything is toggleable at runtime with keybinds and persisted config.
   Modules default OFF on first load.
5. Never invent or guess signatures, offsets, vtable slots, or calling
   conventions. If a signature is missing or stale, stop and say so in
   `STATE.md` instead of making one up.
6. Keep the base's exact Bedrock 26.70 version check.

## Target

- Minecraft Bedrock 26.70 on Windows 10/11 x64 (package 1.26.7003.0 /
  1.26.7001.0).
- Realm seed `-2537589530939630286` (only if a module needs seed prediction,
  using Bedrock algorithms).

## Scope

Only Block ESP, Xray, the existing Auto Mine (`#mine` / `#goto`, verify — do
not rewrite), and the GUI. No PvP, KillAura, Fly/Speed, anti-cheat bypass,
account/session handling, or auto-updater.

## Build

Windows runner / MSVC C++23 via CMake, `RelWithDebInfo` only:
`cmake -S . -B build -A x64` then `cmake --build build --config RelWithDebInfo`.
See `docs/BUILDING.md`, `docs/ARCHITECTURE.md`, `docs/DEVELOPMENT.md`,
`docs/COMMANDS.md`.
