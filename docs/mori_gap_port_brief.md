# Mori gap port brief (12-04)

User request: "look at movement features from mori and add in features we dont have yet". User picked: AirStuck, Fireman,
Advanced (Reverie) autostrafe, head surf hit sound (lead did the sound). Fireman activation = Mori 1:1 (bind + Mori options).

Read `docs\mori_port_brief.md` FIRST: its Paths, Method, Rules (hard) and Report sections all apply here unchanged.
Port = 1:1 with Mori: copy Mori algorithm files verbatim where host-independent, write only the botox host layer. Do not
simplify, re-derive or "improve" Mori math, constants, budgets, ordering. Say plainly what you could not port.

What Mori runs: `Mori-cs2\mori\mori\MoriClient\Features\CMovement\CMovement.cpp::run` (gates, order, ownership, yields),
`movement_options.h` (options + defaults), feature docs in `Mori-cs2\docs\`.

Botox state you build on (already landed, do not rewrite):
- `core\features\movement\mori_tb\` = Mori texturebug (Lumia) on botox: `tb_host.*` emulates Mori `prediction::trial`
  (rewind / step / replay_step / Report) on botox `RunCommandTrial`; `tb_entry.cpp` = Mori texturebug::run entry.
- `core\features\movement\mori_shared\` = Mori movement_shared (physics, command encoders, CommandBackup).
- `core\features\movement\velocity_jump.cpp` = Mori bunnyhop + jumpbug on botox trials; holds a Mori client.dll contract
  block (TIMESTAMP / IMAGE_SIZE / MOVEMENT_TABLE / byte-checked RVAs, ~line 168) = installed build matched 12-03.
- `risebug.cpp`, `head_surf.cpp`, `head_*.h`, `solace_plan.*` = solace layer patched to Mori text (Mori `solace_port\vendor\...`
  + `solace_port\*.cpp` are the donors).
- ODR lesson (12-03): never redeclare a Mori type in a namespace another botox module already defines (LNK2005). Reuse
  mori_shared / tb_host types or put private copies in a namespace unique to your feature.

Reverse engineering (offsets / RVAs / vtable slots / signatures not already in botox): load skill
`rea:reverse-engineer-anything` first and use the `rea` MCP tools on the installed
`C:\Program Files (x86)\Steam\steamapps\common\Counter-Strike Global Offensive\game\csgo\bin\win64\client.dll`.
Never guess an offset. A Mori RVA is only valid if botox's contract check (timestamp + bytes) proves the same build.

Shared files = lead only (describe exact edits in your report): `movement.cpp`, `movement_internal.h`, `movement.h`,
`velocity_movement.h`, `solace_vars.*`, `core\config\variables.h`, `core\menu\*`, `subtick_steps.cpp`, `move_hold.cpp`,
`air_sim.cpp`, vcxproj. New config knobs: declare `inline` globals with Mori defaults in YOUR header (e.g.
`namespace MoriFr { inline bool Enabled = false; ... }`); lead adds `m_mv_*` vars + menu + sync. List them in the report.

Verify: `tools\check_one.bat <each new/changed .cpp>` from repo root must print only `DONE`. Do not build, do not run
gen_vcxproj (lead does; it picks new .cpp under core\ automatically).
