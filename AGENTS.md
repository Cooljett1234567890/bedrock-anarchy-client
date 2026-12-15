# AGENTS.md

See `CLAUDE.md` — the same rules apply to every coding agent working in this repo.

- Fork of `miked06/baritone-bedrock`; new code lives only in `src/modules/jett/`.
- After **every** bug fix or feature: update `STATE.md` in the same commit, then
  commit and push before starting the next thing.
- `main` must always compile in CI; broken work goes on a `wip` branch.
- One fix/feature per commit.
- Never invent or guess signatures, offsets, vtable slots, or calling
  conventions; record missing/stale ones in `STATE.md` and stop.
- List every upstream file touched in `STATE.md`; keep the list short.
- Modules default OFF; runtime keybinds + persisted config/settings; stay in
  sync between GUI and config.
- No new hooking framework, no second injector, no external overlay process.
- Out of scope: PvP, KillAura, Fly/Speed, anti-cheat bypass, account/session
  handling, auto-updater.
