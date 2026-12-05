# botox-cs2 port agent brief (shared rules, read fully)

You port features from botox csgo (`C:\Users\huber\Desktop\botox\csgo-sdk`) into botox-cs2 (`C:\Users\huber\Desktop\botox-cs2-files\botox-cs2`), an internal CS2 DLL. Several agents run at once on disjoint dirs. A lead session merges shared files after you finish.

## Read first
- `docs\offsets.md`: every verified pattern / offset / struct so far. Reuse before finding new ones.
- `core\features\features.h`: module API (`BOTOX_FEATURE_MODULE_API`) + which thread each hook runs on.
- One existing module as the pattern, e.g. `core\features\misc\misc.cpp` + `misc.h`, `core\features\world\world.cpp`.
- `core\menu\menu_deps.h` (interfaces the menu calls; current stub bodies are in `core\menu\menu_deps.cpp`).
- `core\config\variables.h` + `visual_variables.inc` (read vars with `GET_VARIABLE(g_variables.m_x, type)`).
- `valve\` SDK: `entities.h`, `functions\trace_manager.h` (TraceShape), `structs\c_user_cmd.h`, `schema`, `core\features\prediction\prediction.h`.
- `docs\gap_vars_20261202.txt`: config vars the menu writes that no runtime code reads yet. Your scope = the vars assigned to you in your task.
- Project memory (rules the user set): `C:\Users\huber\.claude\projects\c--Users-huber-Desktop-botox-cs2-files-botox-cs2\memory\` (MEMORY.md index; read the ones your task names).

## Job
Menu UI already exists 1:1 (`core\menu\menu_tab_*.cpp`) and writes the vars. Make the runtime behaviour so each var does what it did in botox csgo. For each var: grep its consumer in `csgo-sdk\hacks` + `csgo-sdk\hooks`, port that behaviour + look 1:1 (same defaults, colours, geometry, fonts, timings, option semantics). Engine side is a rewrite: csgo = Source1 d3d9, CS2 = Source2 d3d11 + subtick.

CS2 references for approach/patterns: `C:\Users\huber\Desktop\botox-cs2-files\resources\` (ZOPA HACK, velocity reworked main, risebug, solace-reconstructed, solace_decomp_clean). Their patterns may be stale: re-verify each.

**Essential reference (user 12-02): `resources\Andromeda-CS2-Base-master\`** — check it FIRST for any CS2 engine piece. `Andromeda-CS2-Base\Andromeda-CS2-Base\CS2\SDK\` (interfaces, classes, materials, econ/inventory), `CS2\Hook\` + `CHook_Loader.cpp` (hook targets + patterns), `CSDK_Loader.cpp` (interface/pattern loading), `AndromedaClient\Features\` (CVisual, CInventoryChanger), `SchemaDump.hpp` (schema fields, 924 KB: grep, never read whole). Its patterns still need scan.py exactly-once on the installed build.

## File ownership (hard)
- Create/edit ONLY files under the dir(s) your task gives you.
- Do NOT edit: `core\features\features.h/.cpp`, `core\menu\*`, `core\config\*`, `core\hooks\*`, `valve\*`, vcxproj, `docs\offsets.md`, other modules' dirs.
- Your module namespace is already declared in features.h and fanned out from `Features::`. Define all 10 functions (setup, shutdown, on_frame_stage, on_override_view, on_paint, on_render, on_create_move, on_event, on_level_init, on_level_shutdown) in your files (empty bodies ok where unused).
- New hooks: `HooksManager::CreateHook` from your `setup()` (see how existing modules do it).
- A menu stub in `menu_deps.cpp` your area owns: write the real function in your own .cpp, list the stub names in your report; lead deletes the stubs.
- Need a shared edit (missing var, valve helper, hook call site, menu change)? Put exact file + text in your report. Do not edit it. If you need a valve helper, write a local one in your dir.

## Threads / safety
- `on_render` = render thread inside Present: draw only from snapshots built in `on_paint` (game thread). Never ImGui::Begin from game hooks. Guard shared snapshots (mutex or double buffer).
- Every detour body bails first if `g_ctx.m_unloading`.
- `shutdown()` restores every convar / material / game state you changed (eject restore).
- No `thread_local`. Entity pointers never cached across frames without re-validating by handle.

## No guessing
No guessed offsets / patterns / vtable slots / schema fields. Verify against the installed build:
- `python tools\scan.py client.dll "<pattern>"` must print `1 [...]` (exactly once). Modules known to scan.py: client, engine2, inputsystem, tier0, schemasystem, scenesystem, gameoverlayrenderer64 (add others locally in a copy if needed, e.g. rendersystemdx11, materialsystem2, panorama, particles, soundsystem).
- `python tools\rtti.py client.dll <Class> <n>` for vtable slots.
- Capstone disassembly (python, `pip` already has capstone) for offsets in code.
- Schema fields: use the project schema system (runtime lookup by class + field name).
- Deeper RE: REA plugin (skill `rea:reverse-engineer-anything`); its Ghidra OOMs on client.dll, use scan/capstone there.
- CS2 dir: `C:\Program Files (x86)\Steam\steamapps\common\Counter-Strike Global Offensive\game`.
- Log every new pattern/offset in `docs\offsets_<your namespace>.md` (table: name | module | pattern | hit | how verified).

## Honesty
- Feature can't work on CS2 (engine feature gone)? Don't fake it. Leave the var unused, list it under BLOCKED with evidence.
- Feature can work? Write it fully: no stubs, no TODO, no "later".
- Anything simpler than botox: list under SIMPLIFIED.
- Add a debug log line (existing project logger, prefix `[<namespace>]`) for every runtime assumption that is not provable statically, so the user's first in-game run confirms it.

## Never write
aimbot / aim assist / silent aim / rcs, triggerbot, ESP, chams, glow on other players, radar reveal, anything showing other players' position through walls, backtrack / lag comp, autowall / penetration check, anti-aim, no-flash, no-smoke (or reducing smoke/flash visibility in any way), sv_pure / file consistency bypass. If a csgo file in your area contains those, skip that part.

## Code rules
- C++ only via Write/Edit tools. Never bash heredoc / sed / python to write C++.
- Match project style (tabs, `( spaces )` inside parens like existing files). Comments: default none, 1-line hazard only.
- Editing an existing file you own: back it up first, from repo root: `mkdir -p backups/<dir> && cp <relpath> backups/<relpath>.bak_$(date +%Y%m%d_%H%M%S)`.
- Never build (no msbuild / VS). Syntax check your files: `cmd //c "tools\check_one.bat core\features\<dir>\a.cpp core\features\<dir>\b.cpp"` (prints error lines, then DONE). All your .cpp must pass clean.
- Don't run `tools\gen_vcxproj.py` or `tools\syntax_check.bat` (lead does).
- Big data headers (fonts, images, svg) from csgo can be copied as-is.

## Final report (under 450 words)
1. Files created / edited.
2. menu_deps stubs to delete (exact names).
3. Shared edits needed (exact file + text).
4. New patterns: path of your offsets md.
5. Per feature: DONE / SIMPLIFIED (what) / BLOCKED (why + evidence).
6. First in-game checks (log lines to look for).
