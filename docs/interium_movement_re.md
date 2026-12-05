# Interium CS2 movement RE notes (12-02)

Dump: `C:\Users\huber\Documents\!\dump_cs2_21704\rebuilt_18099000000.dll` (flat image, file offset == RVA, base 0x18099000000). Strings plain (menu labels: `docs\interium_movement_strings.txt`). Full Ghidra on 54 MB is too slow: work on slice PEs.

## Tools (scratchpad, copy if needed)
`C:\Users\huber\AppData\Local\Temp\claude\45cce592c48dc71b\acc759e3-97a4-479e-bf50-ff75ea274f06\scratchpad\`
- `xref.py dll lo hi target...` : RIP-relative refs to targets (numpy, run WITHOUT `-I`, numpy is in user site).
- `callers.py addr...` : direct E8/E9 callers.
- `fstart.py addr...` : function bounds by int3 padding.
- `xdisasm.py addr n back_hex` : capstone listing.
- `slice_pe.py src out lo hi [lo hi...]` + `add_exports.py in out fnaddr...` : slice PE with exports so Ghidra disassembles (REA `open_binary` then `procedure_pseudo_code` on the export addr). Current slice: `re\interium_move3.dll` (0xC80000-0xD60000 + string pages), exports listed below.

## Object model
Movement feature object `this` (rsi): vtable dispatch from 0x18099cbbbf0 (per-cmd runner). `this+0x38` = cmd (`+0x30c` u32 = command number / tick; `+0xf0/+0xf8/+0x100` = buttonstate1/2/3 u64 of CInButtonState: IN_JUMP = 2, IN_DUCK = 4). `this+0x40` = local state (`+0x4d4` bit0 = on ground; `+0x28` float compared to `this+0x210`). Global `*(0x1809b76d040)` = interium subtick input builder:
- vfunc 0x210(button, 0x101) = button pressed this cmd? ; (button, 0x100) = held?
- vfunc 0x218(button, 0x101) = that button's subtick step ptr (`+0xc` float when, `+0x13` bool)
- vfunc 0x220(button, x) = remove that button's steps
- vfunc 0x260(button, when, pressed, -1, tag string, 0...) = add subtick button step (tag = "DoLongJump" etc, debug only)

## Long Jump (fn 0x18099cc1e20, "DoLongJump")
Menu: "Enables the first jump to reach 57 units of height. Does not press jump by itself. Compatible with Bunny Hop, Edge Jump and manual +jump".
- Trigger: enabled && jump pressed this cmd && on ground && state+0x28 >= this+0x210 -> remember cmd number (this+0x988).
- For that cmd and the next one (delta <= 1): force IN_DUCK held in buttonstate1/3, clear from buttonstate2.
- On the jump cmd itself: when = jump step's `when` (max with a learned value at this+0x98c if a keyed entry exists); add IN_DUCK press at `when`; remember if jump was held, remove jump steps, re-add IN_JUMP press at `when`, and if jump was held before re-add its release.
= duck pressed at the exact subtick instant of the jump (crouch jump on the jump moment), duck held through the next tick.

## Crouch Bug (fn 0x18099cc6a00, "DoCrouchBug")
Menu: poses Standing / Crouching.
- Once per fall (flag this+0x219). Needs fall speed: schema float of pawn (obfuscated offset) >= this+0x214.
- ducked = pawn ducked byte; landing = vfunc 0x120(this, ducked + 0x100) -> predicted landing fraction (0 or sentinel = none).
- Pose filter: (standing allowed && !ducked) || (crouching allowed && ducked).
- Strip IN_DUCK from buttonstates (state1/3 cleared, state2 set = released), remove duck steps; vfunc 0x1f0 gate; then: if standing -> duck press at 0 + duck release at landing `when`; if ducked -> duck release at landing `when`.
= jumpbug's duck part without the jump: unduck exactly at the landing subtick.

## Others located, not decoded yet
- AutoFireman 0x18099cb2910 (called from runner at +0x5e0 sub-object), LadderGlide 0x18099d27830 (+0x630 sub-object, 35 KB), EdgeJump 0x18099cbec50.
- Unnamed in runner area (candidates for Mini Jump / Auto Duck / Air Duck / No Ladder Regrab / Null Strafes / Snap Tap): 0x18099cbd700, 0x18099cc7070, 0x18099d37780 (clears IN_DUCK at 0x18099d3a405), 0x18099cb38a0, 0x18099cb9480, 0x18099cba810, 0x18099cba900, 0x18099cbad40, 0x18099cbb2c0, 0x18099d30cc0, 0x18099cb7710.
- Other duck writers: 0x18099ab6ac0 (sets + clears IN_DUCK, 476 bytes, outside slice: make a new slice).
- Jump clearers (and f0,0xfd = bhop-like): 0x18099b527c0, cb38a0, cb9480, cba810, cba900, cbad40, cbb2c0, cbd700, cc7070, d30a40, d30b40, d30cc0.

## Jump / ladder / strafe agent findings (12-02 late)
Slice `re\interium_move4.dll` (scratchpad): 0xAB6000-0xAB7000, 0xB52000-0xB54000, 0xC80000-0xD60000, tag strings 0x27EB000, labels 0x281D000-0x2821000; exports for every fn named below. Debug tag strings (`DoLandingJump` 0x1809b7eb2d0..330, `EdgeJump` ..350..3b0, `AutoFireman` ..290, `LadderGlide` ..730) are xref'd only by their own fn: tag xref = fn identity.
- **DoLandingJump = bunny hop, fn 0x18099cbd700.** Skip if this+0x218. Strip jump: state2 |= 2, state1/3 &= ~2, remove jump steps (0x220). landing = vfunc 0x120(this, 0); sentinel -> return (jump stays stripped). Landing != 0: step IN_JUMP pressed at `landing`, then IN_JUMP released at the same `landing` (a tap, jump not left held). Landing == 0 (on the ground at the tick start): vfunc 0x110 path (not decoded, obfuscated).
- **EdgeJump fn 0x18099cbec50.** Move type (state+0x188): 9 = ladder branch (0x18099cbfa96), 2 = walk: vfunc 0x110 gate, pre-cmd state (this+0x40) on ground AND post-prediction state (this+0x48) NOT on ground = the cmd walks off. Then a loop over a sim object at this+0x50 (init 0x18099ce9300, step vfunc 0x60) with 64 slots and `hi - lo <= 1` exit = bisection over the 64 sub-tick moments for the last one still grounded; press steps via 0x260 at that moment.
- **AutoFireman 0x18099cb2910**: calls planners 0x18099cb3bc0 / cbaaa0 / cb6950 / cba120 / cb3940 and vfunc 0x2a8(0x618 = W|S|A|D mask) three times (held move keys test = activation gate); jump strip + 0x260 press at 0x18099cb38ac..3930. Not decoded further (big; separate pass).
- No Fall Damage / No Land Inaccuracy: only the menu rows (0x18099fb194b / 0x18099fb1a37) and config registrations (0x18099fbddbb / 0x18099fbde26) were found; no consumer located in this pass -> no client mechanism shown.
- Engine facts used (Mori's decompiled client physics, `Mori-cs2\...\movement_shared\physics.cpp` Jump 0xb03e00 / CheckJump 0xb04430): modern jump = a press counts from landed - sv_bhop_time_window/2 (0.0078125/2 s = 1/4 tick) to landed + 1 tick and then jumps with the LANDING's velocity (Now = Landed) when faster than max speed; a press within sv_jump_spam_penalty_time (1 tick) of the last actual press is spam (ignored, still resets the timer). Landing moment = m_ModernJump.m_flLastLandedFrac (solved in the split it landed in).
- Mini jump (murky cstrike 0x18025cd60 via Mori `ebanat_reference\CMiniJump`): duck pressed at the jump's moment, released +0.01 tick; landing trace = full hull then 3 quarter hulls (0x18025c010).
