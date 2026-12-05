# offsets_movement (solace movement port, 12-02)

Installed client.dll (37.4 MB, vtable CCSPlayer_MovementServices at 0x181c11968; solace was written on the 11-24 build, vtable 0x181c0b928). Every pattern: `python tools\scan.py client.dll "<pattern>"` = exactly 1 hit.

| name | module | pattern | hit | how verified |
|---|---|---|---|---|
| AirMove hook (PreSource1AirMove, AirProbe) | client | `48 8B C4 55 53 56 57 41 56 48 8D 68 C8 48 81 EC 10 01 00 00 0F 29 70 C8 4C 8D 05` | 1 @0x1808e5b30 | scan.py; capstone: move data +0x14 view angles, +0x2c forward, +0x30 side (air_probe.cpp constants) |
| CheckFalling hook | client | `40 55 57 48 81 EC C8 01 00 00 48 83 79 38 00 48 8B EA 48 8B` | 1 @0x1808c3190 | scan.py |
| player trace (solace_common TraceApi.Trace) | client | `48 89 74 24 18 55 57 41 54 41 55 41 56 48 8D AC 24 60 FF FF FF 48 81 EC A0 01 00 00 4C 8B B5 F0 00 00 00` | 1 @0x1808e0b20 | scan.py |
| movement filter (call +8, rel 1,5) | client | `00 00 41 B8 00 01 00 00 E8 ? ? ? ? 4C 39 7F 38` | 1 @0x1808dc0f5 | scan.py |
| trace context offset (lea +3 = disp) | client | `48 8D 8B ? ? ? ? 48 89 44 24 28 48 8D 45 80 F3 0F 11 44 24 68 F3 0F 58 05` | 1 @0x1808c653e | scan.py; offset read at runtime, logged when > 0x2000 |
| trial required 1..6 (build check) | client | run_command_trial.cpp `required[]` | each 1 (0x1815c3d60, 0x180202650, 0x180a533d0, 0x180a65810, 0x180a65da0, 0x180203e30) | scan.py |
| RunCommand (fn7) | client | `48 8B C4 53 55 56 57 41 54 41 55 41 56 41 57 48 81 EC B8 00 00 00 8B AA 94 00 00 00 4C 8B EA 0F 29 70 A8 48 8D 50 08 0F 29 78 98 48 8B F9` | 1 @0x180a70aa0 | scan.py; slot 32 body calls it between slot 47 and 48 (capstone) |
| prediction random seed (rel 2,6) | client | `8B 3D ? ? ? ? 48 8B 03 48 8B CB` | 1 @0x1808228b9 | scan.py |
| predicted player (match+4, rel 3,7) | client | `4C 8B 43 38 4C 39 05 ? ? ? ? 40 0F 94 C5` | 1 @0x180a66b94 | scan.py |
| global vars (botox Interfaces::ppGlobalVars, solace GlobalVars) | client | `48 8B 0D ? ? ? ? 84 C0 41 8B C6 F3 0F 10 41 30` | 1 @0x180d20ff8 | scan.py (same sig as interfaces.cpp) |
| TraceShape / phys world / filter ctor / GetUserCmd / chat find hud / chat print | client | botox's existing patterns (trace_manager.cpp, c_user_cmd.cpp, indicators.cpp) | each 1 | scan.py re-run 12-02 |

| hard offset / slot | value | how verified |
|---|---|---|
| CCSPlayer_MovementServices vtable [32] PlayerRunCommand | 0x1808e4470 -> jmp 0x180a725d0 | rtti.py + capstone: calls [vt+0x178] (47), fn7 0x180a70aa0, [vt+0x180] (48) |
| [47] | 0x180a76540 | capstone: reads cmd base (+0x40) +0x6c random seed, stores predicted player global |
| [48] | 0x1808cb8a0 | capstone: byte services+0xfd0 = 1 (has ever processed command) |
| controller + 0x780 current CUserCmd* | 0x780 | capstone 0x180960ebe `mov rbp, [rdi+0x780]` then `[rbp+8]` (cmd number), called from the slot 32 body; runtime: ControllerOk schema check (size 0x800, m_CommandContext 0x608, tick base 0x6b8) logs + disables trials if moved |
| CSchemaClassBinding size | +0x20 | Andromeda CShemaSystemSDK.hpp m_SizeOf 0x20 + solace; botox had +0x18 (unused before) |
| CRay hull layout (CHullRay) | mins +0, maxs +0xc, type byte +0x28 | solace + botox old move_sim (dis 0x180a19923 movzx [rsi+0x28]) |
| CGameTrace start solid | byte +0xbb | botox docs\offsets.md (f_move compat uses it; solace code uses its own StartSolid +0xbb and AllSolid +0xb6 as written) |
| globals +0x50 / +0x58 (trial mode 0) | not re-verified | solace notes only; trial runs restore them |

Schema fields: all by name (SchemaManager::GetOffset / FindOffsetIn / GetClassSize).
