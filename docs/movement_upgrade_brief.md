# Movement upgrade brief (12-02 evening, lead = main session)

User asked: "add longjump minijump etc (ZOPA HACK movement), make edgebug better with more options (botox csgo), make pixelsurf / head surf better (tf2 edgesurf as reference), improve every movement feature, look at the interium dump, make the visual / sound stuff match botox csgo".

Read fully before work: `docs\movement_remake_brief.md` (current architecture: solace framework + velocity basics, `Movement::Run/RunPost/RunLast`, `MovementInternal::*`, `Variables::Misc` shim in `solace_vars.*`), and in `docs\port_agent_brief.md` the sections Threads / safety, No guessing, Honesty, Never write, Code rules. Those still apply. Movement code was remade today and is NOT yet confirmed in game: keep what works, add on top, never rewrite a working path wholesale.

## References
- Current code: `core\features\movement\*` (solace port + `velocity_*.cpp`), menu `core\menu\menu_tab_movement.cpp`, vars `core\config\variables.h` (`m_mv_*` block ~line 824), shim `core\features\movement\solace_vars.h/.cpp`, detections `core\features\indicators\indicators.cpp` (`run_detections`), lamps `indicators_draw.cpp`.
- Interium CS2 (best current-gen cs2 movement cheat, dump of 2026-12-01): menu labels + descriptions of every movement feature = `docs\interium_movement_strings.txt` (read it, it is the option spec). Mechanics RE notes land in `docs\interium_movement_re.md` (lead writes it; may appear while you work, re-check before finishing).
- botox csgo = behaviour / option / look spec: `C:\Users\huber\Desktop\botox\csgo-sdk\hacks\movement\*`, menu `hacks\menu\*`, visuals `hacks\visuals\*`. csgo physics numbers are NOT valid on cs2 (64 tick + subtick, own movement services).
- ZOPA HACK cs2: `C:\Users\huber\Desktop\botox-cs2-files\resources\ZOPA HACK\src\features\movement\*`.
- botox tf2 edge surf (csgo edge surf adapted, newest version): `C:\Users\huber\Desktop\botox-tf2\src\hacks\movement\edgesurf_core.h`, `edgesurf.inl`, `edgesurf_ramp.h`, `edgesurf_walkoff.h`, plus `pixelsurf.inl`, `texturebug.inl`. Notes: `C:\Users\huber\.claude\projects\c--Users-huber-Desktop-botox-tf2\memory\proj-edge-surf-1123.md`.
- User rules (MUST follow): `C:\Users\huber\.claude\projects\c--Users-huber-Desktop-botox-cs2-files-botox-cs2\memory\` files `proj-movement-rules-cs2.md`, `proj-movement-eb-jb.md`, `proj-movement-surf-tricks.md`, `feedback-assist-keeps-user-move.md`, `proj-movement-strafe-misc.md`, `proj-movement-ladder-fireman.md`, `feedback-instrument-before-theory.md`, `feedback-lab-before-ship.md`.

## Hard rules
- Assists never brake, hold, delay a jump, auto jump or force duck on their own (feedback-assist-keeps-user-move). An option the user switches on whose whole point is a duck / jump (air duck, auto duck, long jump) is fine; default off.
- Never send a changed view in the cmd for movement tricks (demos / others see it). Live view + rotated move.
- Edgebug: do NOT raise the search budget / tick count defaults or cmd clock (user rule: ask first). New options default to today's behaviour.
- Every new decision point gets a throttled log line (`MESSAGE_INFO("[<prefix>] ...")`, `LogEvery`) so the first in-game run proves it.
- No guessed offsets / schema / patterns (see port_agent_brief "No guessing"). Schema fields via project schema system.
- New config vars: `ADD_VARIABLE` in `core\config\variables.h` inside the `m_mv_*` block, names `m_mv_<feature>_<option>`. Mirror into `Variables::Misc` only if solace-style code needs it (edit `solace_vars.h/.cpp`).

## Shared files (several agents edit them at once)
`core\config\variables.h`, `core\menu\menu_tab_movement.cpp`, `core\features\movement\solace_vars.h/.cpp`, `core\features\movement\movement.cpp`, `core\features\movement\movement_internal.h`:
- Edit tool ONLY (never Write), small insertions, only inside rows / blocks of your own features. Re-Read right before each Edit; if an Edit fails because the file changed, re-Read and redo. Never reorder / reformat others' lines.
- Back up a shared file once before your first edit (`backups\` mirror, see Code rules).
- Menu: botox look (groups, `ImGui::Checkbox` + `ImGui::OptionPopup(... ImVec2( 220.f, -1.f ))` + `ImGui::Keybind`, sliders with `##id`), buttons stacked `ImVec2( -1, 15 )`. Option names = botox csgo names where the option came from csgo, else short lower-case names from interium's labels.

## Verify
`cmd //c "tools\check_one.bat <each .cpp you touched>"` must be clean (it prints error lines then DONE). Never build, never run gen_vcxproj.py (tell lead about new .cpp files; lead regenerates). No cs2 offline lab exists: say "unscored" for physics claims you could not test.

## Report (under 500 words)
Files created / edited; new vars (exact lines); new .cpp files; per feature DONE / SIMPLIFIED (what) / BLOCKED (why + evidence); first in-game checks (log lines).
