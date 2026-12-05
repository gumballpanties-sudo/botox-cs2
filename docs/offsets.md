# botox-cs2 offsets / patterns

CS2 build: ClientVersion 2000951, PatchVersion 1.42.0.1, SourceRevision 11288028 (steam.inf, Nov 30 2026).
Binaries checked: client.dll sha256 afe9cf1f..., engine2.dll c525a3f5..., GameOverlayRenderer64.dll 21c0c1dd..., inputsystem.dll bcfc9c72..., schemasystem.dll d7869c7e...

How verified:
- **scan** = python PE-mapped scanner: pattern matches exactly once in the mapped image (same first-match rule as `Utils::Memory::SignatureScan`).
- **REA** = REA plugin, Ghidra 12.2 decompile/read_bytes/search_bytes. Ghidra runs out of heap on client.dll (37 MB, REA heap is fixed at server launch), so client.dll was checked with
- **dis** = capstone disassembly of the hit + **rtti** = MSVC RTTI vtable lookup (slot index of the hit in the class vtable).
Addresses are preferred-base VAs (image base 0x180000000).

## Hooks (core/hooks/hooks.cpp)

| name | module | pattern | hit | verified |
|---|---|---|---|---|
| PresentScene | gameoverlayrenderer64 | `48 89 5C 24 ? 48 89 6C 24 ? 56 57 41 54 41 56 41 57 48 83 EC ? 41 8B F0` | 0x18009c130 | scan + REA (swapchain, sync, flags; DXGI_PRESENT_TEST check) |
| CreateSwapChain | gameoverlayrenderer64 | long base pattern (hooks.cpp) | 0x18009d060 | scan + REA (factory, device, desc, ppSwapChain -> original -> post) |
| ResizeBuffers | gameoverlayrenderer64 | `40 53 55 56 57 41 54 41 56 41 57 48 83 EC ? 44 8B E2` | 0x18009c520 | scan + REA |
| OnClientOutput | engine2 | `4C 8B DC 49 89 5B ? 49 89 6B ? 49 89 73 ? 57 41 56 41 57 48 83 EC` | 0x1801e51f0 | scan + REA ("RenderService::OnClientOutput" vprof scope) |
| NetworkGameClientWrapper | engine2 | `40 53 48 83 EC ? 48 8B D9 48 8B 0D ? ? ? ? 48 8B 01 FF 50` | 0x180062ee0 | scan + REA (calls ClientSidePredict(this, 0)) |
| RelativeMouseMode | inputsystem | `48 89 6C 24 ? 48 89 74 24 ? 48 89 7C 24 ? 41 56 48 83 EC ? 0F B6 F2` | 0x18000af90 | scan + REA (this+0x54 = mode, SDL relative mouse per window) |
| MouseInput | client | `40 53 48 83 EC 20 80 B9 BC 0B 00 00 00 48 8B D9 0F 85 81 00 00 00 48 8B 0D` | 0x180cf9ed0 | scan + rtti (CCSGOInput vtable[23]) |
| AddEntity | client | `... 73 ? FF 81` (hooks.cpp) | 0x1809f73c0 | scan + rtti (CGameEntitySystem vtable[15], inc counter) |
| RemoveEntity | client | `... 73 ? FF 89` (hooks.cpp) | 0x1809f7e40 | scan + rtti (CGameEntitySystem vtable[16], dec counter) |
| CreateMove | client | `85 D2 0F 85 ? ? ? ? 48 8B C4 44 88 40` | 0x180b60580 | scan + rtti (CCSGOInput vtable[5]) + dis |
| ValidateUserCommand | client | `85 D2 0F 85 ? ? ? ? 48 89 5C 24 ? 56` | 0x180b67120 | scan + dis (called by CCSGOInput vtable[8]; (input, slot), copies cmd viewangles to input+0x688) |
| FrameStageNotify (new) | client | `48 89 5C 24 ? 48 89 6C 24 ? 57 48 83 EC ? 48 8B F9 33 ED 48 8B 89 ? ? ? ? 8B DA` | 0x180b67ea0 | scan + rtti (CSource2Client vtable[36]); ZOPA pattern had 2 hits |
| OverrideView (new) | client | `40 53 57 48 83 EC ? 48 8B FA E8 ? ? ? ? 48 8B 05 ? ? ? ? 80 78 58 00 0F 84` | 0x180d004a0 | scan + rtti (ClientModeCSNormal vtable[16]) + dis (writes setup+0x498/0x4a0/0x4b8) |
| LevelInit (new) | client | `48 89 74 24 ? 57 48 83 EC ? 48 8B 0D ? ? ? ? 48 8B FA` | 0x180b93280 | scan + rtti (ClientModeShared vtable[24], fires "game_newmap"/"mapname") |
| LevelShutdown (new) | client | `48 83 EC ? 48 8B 0D ? ? ? ? 48 8D 15 ? ? ? ? 45 33 C9 45 33 C0 48 8B 01 FF 50 ? 48 85 C0 74 ? 48 8B 0D ? ? ? ? 48 8B D0 4C 8B 01 41 FF 50 ? 48 83 C4 ? E9` | 0x180b93380 | scan + rtti (ClientModeShared vtable[25], fires "map_shutdown") |
| FireEventClientSide (new) | client | `40 53 56 41 54 48 83 EC 30 48 8B F2 48 8D 99 E0 00 00 00` | 0x1809e22c0 | scan + rtti (CGameEventManager vtable[8]); ZOPA pattern started 1 byte inside |

## Functions / globals

| name | module | pattern | resolve | hit | verified |
|---|---|---|---|---|---|
| ClientSidePredict | engine2 | `40 55 41 56 48 83 EC ? 80 B9` | raw | 0x1800642a0 | scan + REA ("CNetworkGameClient::ClientSidePredict"; reasons 0 client_command_tick, 1 postnetupdate, 2 client_frame_simulate) |
| IsInGame | engine2 | `48 8B 05 ? ? ? ? 48 85 C0 74 ? 80 B8 ? ? ? ? ? 75 ? 83 B8 ? ? ? ? ? 7C` | raw | 0x180073ef0 | scan + REA (state >= 6, ignores this) |
| IsConnected | engine2 | `48 8B 05 ? ? ? ? 48 85 C0 74 ? 83 B8 ? ? ? ? ? 0F 9D C0` | raw | 0x180073f20 | scan + REA (state > 1) |
| FindTypeScopeForModule | schemasystem | `48 89 5C 24 ? 48 89 74 24 ? 48 89 7C 24 ? 41 56 48 83 EC ? 48 8B DA` | raw | 0x180011350 | scan + REA (symbol table lookup, fallback global scope) |
| GlobalTypeScope | schemasystem | `48 8D 05 ? ? ? ? C3 CC ...` | raw | 0x180011340 | scan + REA (lea/ret right before FindTypeScope) |
| type scope classes | schemasystem | +0x478 node array (0x18 stride, value +0x10), +0x470 count | offset | - | REA search_bytes (+0x478 tree reads 0x1800147e0) + dis of ctor 0x180011930; count meaning cross-ref solace |
| GetConvarByIndex / GetFirst / GetNext | tier0 | see convars.cpp | raw | 0x18006c680 / 0x18006c950 / 0x18006ca90 | scan + rtti (CCvar vtable[41] / [12] / [13]); CConVar value @0x58 cross-ref ZOPA |
| EntitySystem ptr | client | `48 8B 0D ? ? ? ? E9 ? ? ? ? CC CC 48 8B 89` | rip+3,7 deref | 0x180af87e2 | scan + dis (mov rcx,[g]; jmp GetEntityByIndex) |
| GetEntityByIndex | client | `4C 8D 49 ? 81 FA` | raw | 0x1809f6210 | scan + dis (64 chunks x 512, identity 0x70) |
| GetEntityIndex | client | `48 83 EC ? 4C 8B 0D ? ? ? ? 4C 8B DA` | raw | 0x1815e0f40 | scan + dis ((entity, int* out)) |
| GetLocalPlayerController | client | long base pattern | raw | 0x18096abe0 | scan + dis (CreateMove calls it with slot) |
| GetLocalPlayerPawn | client | `... 8B 08 48 63 C1 4C 8D 05` | raw | 0x18096ac20 | scan + dis (controller -> m_hPawn +0x6bc) |
| CSGOInput object | client | `48 89 05 ? ? ? ? 0F 57 C0 0F 11 05` | rip+3,7 (no deref) | 0x1800ee2aa | scan + dis (static object, ctor stores CCSGOInput vtable 0x181c9d4b0 there) |
| GlobalVars ptr | client | `48 8B 0D ? ? ? ? 84 C0 41 8B C6 F3 0F 10 41 30` | rip+3,7 deref | 0x180d20ff8 -> 0x18222aad0 | scan + dis (same global CreateMove reads; +0x44 tick vs cmd ClientTick); +0x30 curtime cross-ref solace |
| SetViewAngles | client | `85 D2 75 ? 48 63 81` | raw | 0x180b7b990 | scan + dis (input+0x688 or subtick entry) |
| GetViewAngles | client | `4C 8B C1 85 D2 74 ? 48 8D 05` | raw | 0x180b6ba40 | scan + dis |
| in_thirdperson offset | client | `41 C6 80 ? ? ? ? ? F3 41 0F 11 80` | +3 u32 | 0x180b5e9ab -> 0x229 | scan + dis |
| GetUserCmd | client | `40 53 48 83 EC ? 8B DA E8 ? ? ? ? 4C 8B C0` | raw | 0x1809447b0 | scan + dis (ring n % 150, stride 0x98, [cmd+8]==n) |
| CUserCmdArray::Get (new) | client | `41 56 41 57 48 83 EC ? 48 8D 54 24 ? E8 ? ? ? ? 8B 44 24 ? 83 F8 FF` | raw | 0x180944840 | scan + dis (entindex-1 -> 0x5970 buffer, latest cmd number +0x5910) |
| CSubtickMoveStep create | client | `E8 ? ? ? ? 48 8B D0 48 8B CF E8 ? ? ? ? 48 8B D0` | call rel 1,5 | 0x180b58c7c -> 0x1804f8d00 | scan + dis (arena create, then AddAllocated) |
| RepeatedPtrField AddAllocated | client | `48 89 5C 24 ? 57 48 83 EC ? 48 8B D9 48 8B FA 48 8B 49 ? 48 85 C9 74 ? 8B 01` | raw | 0x1812345e0 | scan + dis |
| SetPredictionData | client | `48 89 5C 24 ? 57 48 83 EC ? 48 8B DA E8 ? ? ? ? 48 8B F8 48 85 C0 74` | raw | 0x180a76540 | scan + rtti (CCSPlayer_MovementServices vtable[47]; seed = base+0x6c) |
| ResetPredictionData | client | `48 83 EC ? B9 ? ? ? ? E8 ? ? ? ? 48 C7 05` | raw | 0x180a667e0 | scan + dis (called by vtable[48]) |
| PlayerRunCommand | client | vtable slot 32 | vfunc | 0x1808e4470 -> 0x180a725d0 | rtti + dis (calls 0x180960e90 then RunCommand 0x180a70aa0) |
| CTraceFilter ctor | client | `48 89 5C 24 ? 48 89 74 24 ? 57 48 83 EC ? 0F B6 41 ? 33 FF 24` | raw | 0x180353620 | scan + dis (pawn, mask +8, layer +0x38) |
| TraceShape | client | `48 89 54 24 ? 48 89 4C 24 ? 55 53 56 57 41 54 41 56 41 57 48 8D AC 24 ? ? ? ? B8` | raw | 0x180a19830 | scan + dis (target of the VPhys2World call site) |
| VPhys2World ptr | client | `48 8B 0D ? ? ? ? 48 8D 94 24 ? ? ? ? 4C 8B CF` | rip+3,7 deref | 0x180b7def8 | scan + dis (rcx of call TraceShape) |
| ViewMatrix | client | `48 8D 0D ? ? ? ? 48 89 44 24 ? 48 89 4C 24 ? 4C 8D 0D` | rip+3,7 | 0x180c0fd98 | scan + dis (5th arg of view-matrix builder); world-to-projection meaning inferred |
| entity schema binding | client | vtable slot 47 | vfunc | C_CSPlayerPawn 0x180c907e0 | rtti + dis (writes static binding into out) |

## Struct layouts

| struct | field | offset | verified |
|---|---|---|---|
| protobuf msg | vtable / metadata / has_bits / cached_size | 0x0 / 0x8 / 0x10 / 0x14 | dis CBaseUserCmdPB::Clear 0x1804f6d60 |
| CBaseUserCmdPB | subtick_moves (arena, size, total, rep) | 0x18 / 0x20 / 0x24 / 0x28 | dis Clear |
| CBaseUserCmdPB | move_crc, buttons_pb, viewangles, execution_notes | 0x30/0x38/0x40/0x48 bits 1/2/4/8 | dis Clear |
| CBaseUserCmdPB | legacy_cmd, client_tick, fwd, left | 0x50..0x5c bits 0x10..0x80 | dis Clear (0xF0 -> 0x50..0x60) + CreateMove (fwd bit 0x40, left bit 0x80) |
| CBaseUserCmdPB | up .. consumed_server_angles | 0x60..0x7c bits 0x100..0x8000 | dis Clear |
| CBaseUserCmdPB | cmd_flags, pawn_handle | 0x80 / 0x84 bits 0x10000/0x20000 | dis Clear (default 0xffffff) |
| CSubtickMoveStep | button, pressed, when, deltas | 0x18 / 0x20 / 0x24 / 0x28..0x34 | dis Clear + builder (or eax,5) |
| CInButtonStatePB | buttonstate1/2/3 | 0x18/0x20/0x28 bits 1/2/4 | dis CreateMove tail 0x180b61599 |
| CSGOUserCmdPB | input_history, base, bools, attack idx | 0x18 / 0x30 bit1 / 0x38 / 0x3c,0x40 | dis Clear 0x1807af810 |
| CUserCmd | number, CSGOUserCmdPB, CInButtonState | 0x8 / 0x10 / 0x58 (Value 0x60, Changed 0x68, Scroll 0x70) | dis GetUserCmd + CreateMove |
| CCSGOInput | in_thirdperson / viewangles / subtick count / entries | 0x229 / 0x688 / 0xb50 / 0xb58 (stride 0x440) | dis |
| CViewSetup | fov / origin / angles | 0x498 / 0x4a0 / 0x4b8 | dis OverrideView; viewmodel fov 0x49c adjacency only |
| IN_* | all values in c_user_cmd.h | - | client schema enum InputBitMask_t data |
| MoveType_t | values in entities.h | - | client schema enum data |

## Schema fields (runtime offsets, declaring class confirmed from client.dll static schema data)

C_BaseEntity: m_fFlags 0x3f4, m_vecAbsVelocity 0x3f8, m_MoveType 0x525, m_nActualMoveType 0x526, m_hGroundEntity 0x530, m_iHealth 0x34c, m_iMaxHealth 0x348, m_pGameSceneNode 0x330, m_pCollision 0x340, m_iTeamNum 0x3e7 (uint8), m_flSimulationTime 0x3b8.
CGameSceneNode: m_vecAbsOrigin 0xc8. C_BasePlayerPawn: m_pMovementServices 0x1330, m_pWeaponServices 0x12f0, m_pItemServices 0x12f8.
CPlayer_MovementServices: m_flMaxspeed 0x1ac, m_nLastCommandNumberProcessed 0x188, m_flForwardMove 0x1c0, m_flLeftMove 0x1c4.
CPlayer_MovementServices_Humanoid: m_flSurfaceFriction 0x26c, m_flFallVelocity 0x25c. CCSPlayer_MovementServices: m_flDuckAmount 0x40c, m_flDuckSpeed 0x410, m_bDucked 0x408, m_bDucking 0x416.
CBasePlayerController: m_nTickBase 0x6b8, m_hPawn 0x6bc.

## Not verified

- leftmove sign (+ = left): only proto/schema naming (leftmove, m_flCmdLeftMove, m_vecLeft); key->move path not traced.
- CViewSetup +0x49c viewmodel fov (adjacency).
- CGlobalVars +0x30 curtime (solace cross-ref; +0x44 tick is code-backed).
- type scope +0x470 as class count (layout matches solace, runtime-proven there; not traced here).
- TraceShape by-value Vector3D ABI (base code, unchanged).
- GetViewModelOffsets (ZOPA): pattern no longer matches; not ported.

## P2 f_world (core/features/world)

| name | module | pattern | hit | verified |
|---|---|---|---|---|
| GetViewModelOffsets | client | `48 89 5C 24 ? 48 89 6C 24 ? 48 89 74 24 ? 57 48 83 EC 20 49 8B E8 48 8B F2 48 8B F9 E8` | 0x1808ceff0 | scan + dis: reads viewmodel_offset_x/y/z + viewmodel_fov globals, tail-calls clamp 0x1808c6620; caller 0x180ced280 = ClientModeCSNormal vtable[28] (rtti). Replaces dead ZOPA pattern above. |
| DrawAggregateSceneObject | scenesystem | `48 8B C4 4C 89 40 ? 48 89 50 ? 55 53 41 57` | 0x18007a540 | scan + dis: prim stride 0x70, +0x50 rgba, +0x20 material |
| DrawSkyboxArray | scenesystem | `45 85 C9 0F 8E ? ? ? ? 4C 8B DC` | 0x180154fb0 | scan + dis: sky obj = prim[count-1]+0x18; tint floats +0xe8/+0xec/+0xf0; material +0xd0 |
| DrawLightScene | scenesystem | `48 89 54 24 ? 55 57 41 56 48 83 EC` | 0x18019f300 | scan + dis: 3 args |
| CreateEntityByClassName | client | `48 89 5C 24 ? 48 89 6C 24 ? 48 89 74 24 ? 48 89 7C 24 ? 41 56 48 83 EC ? 49 8B F8 44 8B F2` | 0x1815b32c0 | scan + dis ("Attempted to create unknown entity classname") |

- C_GradientFog vtable[10] PostDataUpdate (0x180ae1200), [151] SUB_Remove (0x180b13b20): rtti + strings.
- CMaterial2 vtable[0] GetName (materialsystem2 0x18000b350): rtti + dis.
- CGameEvent vtable[7] GetInt, [9] GetFloat (xmm2 default, xmm0 ret): rtti + dis.
- CSceneLightObject colour +0xe4: ZOPA only, NOT traced (guarded finite 0..1e4, restored after draw).

## P2 f_misc (core/features/misc)

- ExecuteClientCmd = Source2EngineToClient001 vtable[51] (engine2 0x1800738d0) `(this, int slot, const char*, bool unrestricted, double delay, u64)`: dis. Runtime check: vtable[39] == IsInGame pattern, else commands disabled.
- NOT verified: m_bIsHLTV / m_pActionTrackingServices declaring class, weapon vector layout (+0 count, +8 data), convar flags +0x30.

## P2 f_world follow-up (sun, precip)

- CGameSceneNode vtable[25] node update/relatch: client 0x1809fa370 (rtti CGameSceneNode vtable 0x181c2ebf8 + dis: dl&1 copies +0xb8 -> +0xf0, flags +0x105, rebuilds +0xd4 / m_nodeToWorld, calls vfunc[15]).
- gameSceneNodeLocalAnglesChanged callback 0x1809f7c80: dis, evidence only.
- CGameSceneNode m_angRotation +0xb8, m_angAbsRotation +0xd4, m_nodeToWorld +0x10: static schema.
- C_LightEnvironmentEntity RTTI vtable 0x181ae8e10; C_LightEntity m_CLightComponent +0x1098 (unused).
- csm_max_shadow_dist_override: string 0x181c3d860, float type checked at runtime. CConVar value +0x58 (getter 0x180160870).

## P2 f_skins (core/features/skins)

| name | hit | verified |
|---|---|---|
| SetModel | client 0x180964650 | scan exactly once + dis |
| ApplyEconCustomization | client 0x180821070 | "clientside_reload_custom_econ" string; C_CSWeaponBase vtable[11] |
| RegenerateWeaponSkin | client 0x1814e8ff0 | same target as game composite-material call site; called on ent+0x610 (CCompositeMaterialOwner). Only RELEASES composites (owner +0x4a0 done / +0x4b8 building); rebuild vcall only if some existed |
| CreateWeaponComposite | client 0x1807fef20 | ( ent, C_EconItemView*, force, has_custom, null ); refuses while ent+0xab0 / +0xac8 > 0. Game refresh loop 0x180829e50 = regen then this. Weapon +0x1b60 = "custom visuals built" flag, makes ReloadCustomEconVisuals 0x180804a60 one-shot |
| ItemHasCustomVisuals | client 0x180dadad0 | ( C_EconItemView* ), checks m_iAccountID +0x1d8 vs local |
| UpdateSubClass | client 0x1802089a0 | dis: reads m_nSubclassID 0x380 |
| SetMeshGroupMask | client 0x180abdbf0 | dis: writes +0x140 model state +0x208 mask (= schema) |
| SetBodyGroup | client 0x180963570 | ZOPA pattern (4 hits) extended to unique |

- Item schema via GetEconItemSystem singleton (+8). Paint kits schema +0x2a0 (id, name +8, token +0x18, rarity +0x44, legacy +0xAE). Sticker kits schema +0x2c0 tree root +0x18. Keychain defs tree schema +0x480 (id +0, codename +0x20, token +0x28; client 0x181102150). Attribute entry 0x48 bytes.
- Localize_001 vtable[18]; ResourceSystem013 vtable[41] PrecacheResource.
- Attributes: 299 keychain slot 0 id, 300/301/302 offset x/y/z, 306 seed (items_game).
- NOT verified in binary: entity "safe to modify" flag values (Source 2 SDK enum), subclass hash formula (ZOPA).
- ZOPA stale: update skin vtable 110 / update weapon data 195 point elsewhere in 1.42.0.1 (dropped).

## P2 f_world viewmodel bob/sway

| name | module | pattern | hit | verified |
|---|---|---|---|---|
| HudModelArmsMotion (hook) | client | `48 8B C4 55 56 57 41 57 48 8D A8 ? ? ? ? 48 81 EC ? ? ? ? 48 8B F9 49 8B F0 8B 89` | 0x1810c9ac0 | scan + dis: only caller 0x1810d544b in UpdateAndSetupView; rdx pos, r8 angles; arms state +0x1350..+0x13a0 |
| C_CS2HudModelArms::UpdateAndSetupView (hint) | client | `48 8B C4 44 88 48 20 48 89 50 10 55` | 0x1810d5050 | scan + profiler string; via 0x180c97340 (pawn +0x1dd8 m_hHudModelArms) |

- arms bob phase +0x1350 (float), smoothed speed +0x1360: dis 0x1810c9fc4..0x1810ca010 only.
- viewmodel offset apply 0x1810ca740 (calls GetViewModelOffsets): dis.
- viewmodel.vnmgraph family (decompressed): no bob/sway inputs; bob is procedural in 0x1810c9ac0.
- CViewSetup +0x49c still unverified: 0x180e6a9b4 writes 12 bytes at +0x49c..+0x4a7 (conflicts with velocity's layout).
- velocity CalcViewModel pattern `40 55 53 56 41 56 41 57 48 8B EC`: 0 hits on 1.42.0.1 (same func as GetViewModelOffsets).


## P4 f_chud (merged from offsets_f_chud.md, 12-02)


Panorama RunScript / CSGOHud panel: reused from f_view (`docs/offsets_f_view.md`, `n_view::run_hud_script`). Independently re-checked here: CUIEngineSource2 vtable 0x1804c3740 slot 77 = 0x1800b45c0 (refs "CUIEngine::RunScript (compile+run)"); args (this, panel, script, origin, u64), u64 low dword != 0 skips the per-origin compiled-script cache (dis 0x1800b46e2). Global 0x1825cf6c8 written by `CCSGO_Hud` ctor 0x180e75d40 (RTTI .?AVCCSGO_Hud@@), base CPanel2D (+8 = IUIPanel from uiengine CreatePanel, ctor 0x1817b0ab0).

| name | module | pattern / slot | hit | how verified |
|---|---|---|---|---|
| CGameEvent::GetString | client | vtable[10] (this, key symbol, default) -> const char* | 0x1809e8bb0 -> KV3 0x1819bd8d0 | rtti CGameEvent vtable 0x181c31d50 + dis (returns default on miss, inline / pointer string types) |
| weapon vdata ptr | client | `48 8B 81 ? ? ? ? 48 8B 88 ? ? ? ? 48 8D 05` (+3 = 0x388) | 0x1807cc5d0 | scan 1 hit + dis; runtime = schema C_BaseEntity::m_nSubclassID (0x380) + 8, logged |
| m_iAmmo element | client | uint16[] at CPlayer_WeaponServices+0x68, index = int8 CBasePlayerWeaponVData::m_nPrimaryAmmoType (0xff none) | 0x180a7faec / 0x180a840c5 | dis `movzx eax, word ptr [rdi+rbx*2+68h]` |
| pango / fontconfig / freetype exports | libpango-1.0-0, libpangoft2-1.0-0, libfontconfig-1, libfreetype-6 | GetProcAddress by name | - | pefile: all 13 Fc*, 9 pango, cache_clear, FT_Load_Glyph exported; panorama_text_pango imports from_string / attr_family_new / set_font_description / set_size / attr_size_new / list_families / FT_Load_Glyph |

Schema fields (declaring class from client.dll static schema arrays): C_BasePlayerWeapon m_iClip1 0x1928, m_pReserveAmmo 0x1930; CBasePlayerWeaponVData m_iMaxClip1 0x4d0, m_nPrimaryAmmoType 0x4ce; CCSWeaponBaseVData m_GearSlot 0x700, m_szName 0x720; C_PlantedC4 m_bBombTicking 0x1288, m_flC4Blow 0x12b8, m_bBombDefused 0x12dc; CPlayer_ObserverServices m_hObserverTarget 0x4c; CCSPlayerController m_pInGameMoneyServices 0x818, m_hObserverPawn 0x930, m_bPawnIsAlive 0x934; CCSPlayerController_InGameMoneyServices m_iAccount 0x40; CPlayer_WeaponServices m_hMyWeapons 0x48, m_hActiveWeapon 0x60, m_iAmmo 0x68; C_CSPlayerPawn m_bIsScoped 0x1ed0.

Item def ids (items_game.txt in pak01): usp_silencer 61, m4a1_silencer 60, cz75a 63, revolver 64, mp5sd 23, knife 42, knife_t 59, knifegg 41, knives 500..525.

Panorama ids (pak01 panorama/layout/hud/hud.vxml_c, LZ4 KV3 strings): HudTopCenter, HudTopLeft, HudTopRight, HudBottomCenter, HudBottomRight, HudLowerLeft, HudRadio, HudWinPanel, HudVote, HudSpectatorVignetting, HudDeathPanel, HudRetake, EndOfMatch, MapDraft, HudGameIcons, HudCompass, HudMutatorsPanel, HudMissionPanel, HudDMBonusPanel, HudWeaponSelection, HudDeathNotice, HudMoney, HudRadar, HudAlerts, HudProgressBar, HudTeamCounter > TimerText, HudBlur, TeamSelectMenu, HudChat. JS APIs present in cs2 scripts: FriendsListAPI.IsGameInWarmup, CSGOAvatarImage, AddBlurPanel, .steamid. Image path `file://{images}/hud/deathnotice/inairkill.svg` (vsvg_c in pak01).

Not verified: m_hMyWeapons vector layout (+0 count, +8 data, same as misc.cpp); KV3 GetInt on the bool `headshot` / `attackerinair` keys; https image src in cs2 panorama (panorama.dll has "https://" strings); `crosshair` / `cl_drawhud` convar presence (logged).


## P4 f_depth (merged from offsets_f_depth.md, 12-02)


| name | module | pattern | hit | how verified |
|---|---|---|---|---|
| CPanoramaProceduralLayer vtable[0] (render, forwards to [this+8]->vfunc0) | engine2 | `48 89 6C 24 ? 56 57 41 56 48 83 EC ? 48 8B F9 49 8B F1 48 8B 49 ? 49 8B E8 4C 8B F2 48 85 C9 74 ? 48 89 5C 24 ? 48 8B 5F` | 1 @ 0x18013fde0 | scan.py; rtti.py vtable 0x1805f1100 slot 0; capstone dis. "render" meaning = runtime log ([f_depth] hud point live) |
| GetMatricesForView (w2v, v2p, w2p, w2px) | client | `48 8B C4 48 89 68 ? 48 89 70 ? 57 48 81 EC ? ? ? ? 0F 29 70 ? 49 8B F1` | 1 @ 0x1803b7d60 | scan.py; Andromeda CHook_Loader.cpp signature + arg list |
| ID3D11DeviceContext OMSetRenderTargets / OMSetRenderTargetsAndUAVs / OMSetDepthStencilState / ClearDepthStencilView / FinishCommandList | d3d11 vtable | slots 33 / 34 / 36 / 53 / 114 | - | parsed ID3D11DeviceContextVtbl from Windows SDK 10.0.22621 d3d11.h |
| r_dx11_software_cmd_lists default | rendersystemdx11 | cvar reg 0x180006e70, value byte [rsp+0x30]=0 | - | capstone: default 0 -> game records on deferred contexts (FinishCommandList at 0x18003fc22 path) |

Notes
- Main depth = most-bound DSV texture shaped like the back buffer, same one 3 presents (runtime, logged).
- Depth linearization from GetMatricesForView view->projection: d = A + B / w (logged once).
- rendersystemdx11 strings: `RenderSystem/UseReverseDepth`, `S_REVERSE_DEPTH_BUFFER`; client pipeline layer names include `Panorama`, `ViewModel`, `Depth Resolve`, `CopyDepth`.
- 12-02: ID3D11DeviceContext PSSetShaderResources 8 / CSSetShaderResources 67 (awk count of d3d11.h 10.0.22621 ID3D11DeviceContextVtbl, same count gives 33/53/114 above). Main depth now = depth texture (BIND_DEPTH_STENCIL) the game samples as SRV, fallback most-bound DSV.
- CS2 own DoF (client strings `DOF2 CoC`, `DOF2 Final`, `materials/dev/dof2.vmat`, `depthtolineardepth.vmat` -> `FullLinearDepth`) only runs for point_camera / demo cam (`dof_enabled`, `dac_dof_*`, `CPointCamera_API::EnableDOF`): not live by default. 12-04 engine dof path (REA ghidra engine2 + capstone client, sha engine2 c525a3f5): engine2 render view 0x18023fbf0 uploads dof constants 0x2acab07c (near_blurry, near_crisp, far_crisp, far_blurry) + 0xb08b5100 (tilt) when CViewSetup +0x4d8 or `r_dof_override` (bool, FCVAR_CHEAT, handle 0x1809b2390); `r_dof_override_*` floats replace setup +0x4dc..+0x4ec. client 0x1811e1b53 looks up 0x2acab07c, non zero + `r_depth_of_field` (int32, handle 0x1825efa40, value +0x58) > 0 -> DOF2 builder 0x1811fa2d0. `r_dof2_radiusscale` 0.25 / `r_dof2_maxblursize` 5 floats. Defaults near_blurry -100, near_crisp 0, far_crisp 180, far_blurry 2000, tilt 0.5. Unknown: client gate [rbp-0x5c] flag. Used by core/features/world/dof.cpp. Always-on depth readers: `CCsgoResolveDepthProceduralLayerRenderer` (rtti, client), `SmokeDepthCopy`, `WaterRefractionDepthCopy`, `SSAODepth` (r_ssao). grep -a only, no disassembly.


## P4 f_extras (merged from offsets_f_extras.md, 12-02)


Build: same as offsets.md (1.42.0.1). Reused from offsets.md: ViewMatrix (web quad), CGameEvent vtable[7] GetInt, [18] pawn handle (hud.cpp).

## system.cpp (console color, logs)

| name | module | pattern | hit | how verified |
|---|---|---|---|---|
| LoggingSystem_GetChannelCount | tier0 | export (extern "C") | 0x180129d60 | dis: returns channel count global |
| LoggingSystem_GetChannelColor | tier0 | export | 0x18012a030 | dis: reads u32 at table 0x1803ad9c0 + id*0x50 + 0x20 |
| LoggingSystem_SetChannelColor | tier0 | export | 0x18012a050 | dis: writes edx u32 at same slot, sets flag bit 4 at +0x50 (not restored on eject) |
| ConColorMsg | tier0 | export `?ConColorMsg@@YAXAEBVColor@@PEBDZZ` | - | mangled signature (const Color&, const char*, ...) |
| CGameEvent::GetString | client | CGameEvent vtable[10] | 0x1809e8bb0 -> 0x1819bd8d0 | rtti (vtable 0x181c31d50) + dis: KV3 member lookup, returns char* (inline +8 / table) or r8 default |
| HitGroup_t | client | schema enum strings | - | string order INVALID, GENERIC..RIGHTLEG, NECK(8), UNUSED, GEAR(10), SPECIAL |

## net.cpp (botox network, evidence only, nothing hooked)

| name | module | pattern | hit | how verified |
|---|---|---|---|---|
| CCLCMsg_VoiceData vtable | engine2 | rtti | 0x1805f40b8 | rtti.py |
| CSVCMsg_VoiceData vtable | engine2 | rtti | 0x1805fa430 | rtti.py |
| CMsgVoiceAudio vtable | engine2 | rtti | 0x1805f47f8 | rtti.py |
| CNetMessagePB<0x16,CCLCMsg_VoiceData> | engine2 | rtti | 0x1805dfa98 | rtti.py |
| CNetMessagePB<0x2F,CSVCMsg_VoiceData> | engine2 | rtti | 0x1805d1fb8 | rtti.py |
| server voice relay ("Sending voice from: %s - playerslot") | engine2 | string xref | 0x1800b260a | lea xref only, relay of audio fields NOT traced |
| CMsgVoiceAudio descriptor | client | string | 0x181b7e4c5 | field numbers 1..6 same as csgo |

## clantag.cpp (name prefix route, velocity-cs2)

| name | module | pattern | hit | how verified |
|---|---|---|---|---|
| ExecuteClientCmd (velocity engine_client_cmd) | engine2 | `48 8B C4 48 89 58 ? 48 89 68 ? 48 89 70 ? 57 41 56 41 57 48 81 EC ? ? ? ? 0F 29 70 ? 41 0F B6 E9` | 0x1800738d0 | scan; same function as CEngineClient vtable[51] already used by f_misc exec_now |
| setinfo handler (velocity set_info, NOT hooked) | engine2 | `40 55 41 57 48 8D 6C 24 ? 48 81 EC ? ? ? ? 45 33 FF` | 0x180100fd0 | scan + dis: argc +0x438 == 3, argv +0x440 ( [1] key +8, [2] value +0x10 ), convar flags +0x30: bit 10 skips, bit 9 USERINFO required ("Convar %s is already registered but not as user"), bit 14 cheat |
| "name" convar flags | - | CConVar +0x30 | - | dis above; we set USERINFO, clear PROTECTED (5) + bit 10 while active, restore on disable / eject |

No true clan tag path on CS2 (evidence below + networkbasetypes CMsgPlayerInfo has only clan_member / clan_officer bools, server-filled).

## clantag (no client clan path, evidence)

- No `cl_clanid`, `cl_clantag`, `SetClanTag` string in client.dll / engine2.dll / server.dll / matchmaking.dll (grep -a).
- client.dll has only panorama/GC names: `MainMenu_OnChangeClanTagPressed`, `GetPlayerClanTag`, `m_sSanitizedClanTag`, `sv_clantags_enabled`; server.dll `m_szClan`, `_SetClanId`, `k_EGCMsgGetClanDetails`.

- Andromeda-CS2-Base: no clantag / netchan send / voice hook either; only `CNetworkMessages::Serialize` (networksystem, outgoing serialization, NOT scan-verified here) = possible future outgoing voice interception point.

## chat.cpp

| name | module | pattern | hit | how verified |
|---|---|---|---|---|
| CHudChatDelegate::SayText (hook) | client | `48 83 EC 58 8B 42 54 83 F8 FF 74 04 FF C8 EB 05 B8 FF FF FF FF 4C 8B 4A 48` | 0x1811ab310 | scan + rtti (vtable[11]) + dis; registration 0x1811a6730 wires msg id 0x75 to vtable+0x58 |
| CHudChatDelegate::SayText2 (hook) | client | `48 89 4C 24 08 55 41 56 48 8D AC 24 68 F3 FF FF 48 81 EC 98 0D 00 00 48 8B 0D ? ? ? ? 4C 8B F2` | 0x1811aabb0 | scan + rtti (vtable[12], id 0x76) + dis |
| CHudChatDelegate::TextMsg (hook) | client | `48 89 4C 24 08 55 41 55 41 56 48 8D AC 24 30 E8 FF FF B8 D0 18 00 00` | 0x1811ab3b0 | scan + rtti (vtable[13], id 0x7c) + dis |
| ChatPrintf (slot, fmt, ...) | client | `4C 89 44 24 18 4C 89 4C 24 20 53 B8 40 10 00 00 E8 ? ? ? ? 48 2B E0 48 8B 0D ? ? ? ? 8B DA` | 0x1811a77d0 | scan + dis (game SayText handler calls it with "%s") |
| ChatPrintf +0xbc name lea / +0xc3 find element / +0xea add line | client | in-function offsets | 0x180e811a0 / 0x180ec0dc0 | dis; bytes re-checked at runtime |

Message layouts (handler dis + proto descriptors): SayText text +0x48, chat +0x50, playerindex +0x54. SayText2 messagename +0x48, param1..4 +0x50..+0x68, bool +0x70, entityindex +0x74. TextMsg repeated param +0x48 (size +8, items rep+8+i*8), dest +0x60. Strings = protobuf ptr (low 2 bits masked) -> MSVC std::string (size +0x10, cap +0x18, heap when cap > 15).
NOT proven: add-line copies html raw when flags byte 0 = 1; panorama loading remote `<img>`.


## P4 f_indicators (merged from offsets_f_indicators.md, 12-02)


| name | module | pattern | hit | how verified |
|---|---|---|---|---|
| FindHudElement | client | `40 53 48 83 EC 20 48 8B 05 ? ? ? ? 48 8B D9 48 85 C0 74 ? 48 89 5C 24 38` | 0x180e811a0 | scan.py 1 hit + capstone: hud +0x258 name map, "[%d] Could not find Hud Element: %s" on miss (ZOPA / solace pattern) |
| HudChat print | client | `48 89 5C 24 10 48 89 74 24 18 48 89 7C 24 20 55 41 56 41 57 48 8D AC 24 A0 F0 FF FF B8 60 10 00 00` | 0x180ec0dc0 | scan.py 1 hit + capstone: (this, text, int filter, u8* flags); flags[0] != 0 = text copied verbatim, flags[1] == 0 = console echo |
| chat object | client | FindHudElement("CCSGO_HudVoiceStatus") - 0x20 | - | capstone of the game's own call sites 0x180cde332 / 0x180f87078: `lea rcx,[rax-0x20]`, r8d = -1, then call 0x180ec0dc0 |

Schema (runtime lookup, logged once on first use): `CCSPlayer_MovementServices::m_flStamina`, `C_CSPlayerPawn::m_flVelocityModifier` (field names present in client.dll strings, cross-ref risebug / solace).

Not verified: CS2 chat renders `<font color='#rrggbb'>` (ZOPA / solace / risebug all print this way; check in game).


## P4 f_materials (merged from offsets_f_materials.md, 12-02)


Verified with a local copy of tools/scan.py (+ materialsystem2, resourcesystem, particles, rendersystemdx11, worldrenderer, vphysics2), capstone disassembly, rtti.py, PE export table.

| name | module | pattern / export | hit | how verified |
|---|---|---|---|---|
| KeyValues3 SetType | tier0 | `40 53 48 83 EC ? 80 FA ? 0F B6 C2 41 B9` | 0x1802150b0 | scan 1 + dis: writes kv +0/+8 (16-byte KeyValues3), returns this. ZOPA/velocity call (kv, 1, 6) |
| LoadKV3 (text) | tier0 | export `?LoadKV3@@YA_NPEAVKeyValues3@@PEAVCUtlString@@PEBDAEBUKV3ID_t@@2I@Z` | 0x1801249e0 | export + dis: wraps text in an external CUtlBuffer, calls the CUtlBuffer LoadKV3 0x180124ab0. Args (kv, err, text, id, "", 0) = Andromeda FunctionListSDK |
| CMaterialSystem2::CreateMaterial | materialsystem2 | vtable[29] of VMaterialSystem2_001; pattern `48 89 5C 24 ? 48 89 6C 24 ? 48 89 74 24 ? 48 89 7C 24 ? 41 56 48 81 EC ? ? ? ? 48 8B 05 ? ? ? ? 48 8B F2` | 0x18003af00 | scan 1 + rtti CMaterialSystem2 vtable 0x18012d920 [29] + dis: rcx unused, (out rdx, name r8, kv r9, dword arg5, byte arg6), 'vmat' fourcc, returns out. Runtime: vtable[29] == pattern hit or chain off. Andromeda pattern `48 89 5C 24 08 48 89 6C 24 18 56 57 41 56 48 81 EC` = 0 hits (stale), its index 29 matches |
| CMaterialSystem2::FindOrCreateFromResource | materialsystem2 | vtable[14] | 0x180037280 | rtti + dis: (out, name) -> CBufferString 'vmat' -> resource system vfunc +0x278 ([79]) with load=1, *out = handle |
| CMaterial2::GetName | materialsystem2 | vtable[0] | 0x18000b350 | rtti CMaterial2 (offsets.md row) |
| CResourceSystem::PrecacheResource | resourcesystem | ResourceSystem013 vtable[41]; ZOPA pattern `40 53 55 57 48 81 EC 80 00 00 00 48 8B 01 49 8B E8 48 8B FA` | 0x180016b20 | scan 1 + rtti CResourceSystem vtable 0x180065348 [41] |
| resource name init (velocity "InitParticlePathBuffer") | client | `48 89 5C 24 ? 57 48 83 EC ? 8B 41 ? 48 8D 79` | 0x18197e020 | scan 1 + dis: CBufferString Insert into a {len, 0xc00000c8, 0xc8 inline} buffer, zeroes +0xd0/+0xd8; game calls it at 0x1809fdb13 before CreateEffect. +0xd8 = fourcc ('vtex' / 'vpcf') |
| particle manager global | client | `48 8B 35 ? ? ? ? 44 89 6C 24 ?` rip+3,7 deref | 0x1809fdad2 -> 0x182221ef8 | scan 1 + dis: rsi = [global] passed as rcx to CreateEffect 0x1807c8210 |
| CGameParticleManager CreateEffect | client | `4C 8B DC 53 48 81 EC 90 00 00 00 F2 0F 10 05` | 0x1807c8210 | scan 1 + dis: (mgr, int* out, path, attach, p5, p6, p7, int) -> 0x1809d4820; game call uses attach 8 + zeros |
| particle SetControlPoint | client | `48 83 EC 58 F3 41 0F 10 51 04 F3 41 0F 10 09 F3 41 0F 10 59 08` | 0x180a11640 | scan 1 + dis: reads Vector at r9 (+0,+4,+8); (mgr, idx, cp, const Vector*, 0) per velocity |
| CGameEventManager global | client | `48 8B 0D ? ? ? ? 48 8B 01 FF 50 ? FF C3` rip+3,7 deref | 0x1809b07d6 -> 0x182221b70 | scan 1 + dis: calls vfunc +0x28 ([5] RemoveListener) on listener slots. Runtime: vtable[8] == FireEventClientSide pattern or listeners off |
| AddListener / RemoveListener | client | CGameEventManager vtable[3] / [5] | 0x1809c97d0 / 0x180a00c50 | rtti vtable 0x181c31ff8 + dis [3]: (this, listener, name, bool), lock at +0xe0, name lookup |
| RenderDecals | client | `44 88 4C 24 20 55 53 41 54 41 55 48 8D 6C 24 ? 48 81 EC ? ? ? ? 4C 8B 15 ? ? ? ? 4C 8B EA 4C 8B E1` | 0x1811d7300 | scan 1 + dis: "DecalDepthWithTranslucent" / "Decals Translucent Depth" passes; 2 callers (0x1811da38b, 0x1811e06b4), both ignore rax and skip the call themselves on a flag |
| CSceneObjectDesc::GeneratePrimitives | scenesystem | `48 8B C4 48 89 58 20 4C 89 40 18 48 89 50 10 48 89 48 08 55 56 57 41 54 41 55 41 56 41 57 48 8D A8 ? ? ? ? 48 81 EC ? ? ? ? 44 0F 29 40` | 0x18007d7c0 | scan 1 + rtti: vtable[4] of CAnimatableSceneObjectDesc (0x1805e5c90) and CBaseSceneObjectDesc (0x1805e5d70) |
| DrawArray (offsets.md "DrawAggregateSceneObject") | scenesystem | existing f_world hook | 0x18007a540 | rtti: CSceneObjectDesc vtable[1] = generic DrawArray for every scene object desc |
| DrawSkyboxArray | scenesystem | existing f_world hook | 0x180154fb0 | rtti: CSkyBoxObjectDesc vtable[1] |

## Struct / field facts

| what | value | verified |
|---|---|---|
| KeyValues3 size | 16 bytes (allocated 0x100 zeroed) | dis SetType writes +0 / +8 only |
| resource name struct | CBufferString 0xd0 (len, flags 0xc00000c8, 0xc8 inline) + hash +0xd0 + fourcc +0xd8 | dis materialsystem2 0x18003afd5.. stack build, client 0x18197e08e |
| sky material slot | prim[count-1]+0x18 -> object, object+0xd0 -> CStrongHandle, *slot = CMaterial2* | offsets.md f_world row + ZOPA/velocity; swapped only around the original DrawSkyboxArray |
| scene object owner handle | object+0xc0 | ZOPA only, NOT traced; used as a compare against the local C_CS2HudModelWeapon index, log reports a mismatch |
| primitive output buffer | 0x28: array, cap, size, overflow size, reserved, overflow array, overflow cap, flags | ZOPA only; ZOPA's bounds checks kept |
| C_SmokeGrenadeProjectile::m_vSmokeColor | runtime schema (0x136c in Andromeda dump) | Andromeda SchemaDump + string in client.dll |
| C_CSPlayerPawn::m_vRagdollDamageForce | runtime schema (0x1d28 in dump) | Andromeda SchemaDump |
| convars | mat_fullbright (ref type 3 int32), r_draw3dskybox (bool, flags 0), cl_disable_ragdolls (FCVAR_CHEAT), ragdoll_gravity_scale (replicated+cheat, float, unused) | xref of registration / ConVarRef calls in client.dll; type checked at runtime |

## Content paths (pak01_dir.vpk listing of this build)
- skies: sky_csgo_cloudy01_cube_pfm_f9a0b177, sky_rain_night_01_exr_8d775aee, cs_italy_s2_skybox_sunset_2_exr_e56cedf6, jungle_cube_pfm_bc16d813, sky_cs_office_45_0_exr_d0152542, sky_cs15_daylight01_hdr_cube_pfm_a4b050d1, sky_de_nuke_exr_f04e84b2, sky_de_vertigo_exr_c70a3937, sky_dust_cube_pfm_22d042c9, sky_hr_aztec_02_exr_f84f8de9 (+12 extra in the custom list). All exist as .vtex_c.
- world presets: 34 vmats in textures.cpp k_presets, all exist as .vmat_c.
- footstep vpcf: blood_impact_mist_heavy, chicken_gone_feathers, molotov_explosion_child_fireball1, slime_splash_01_reversed, pet_photo/confetti/photo_confetti, water_splash_01, water_splash_02.

## Not verified (runtime log lines cover them)
- CreateMaterial / FindOrCreateFromResource results on a live game.
- owner handle +0xc0, output buffer layout.
- smoke colour units (logged on first smoke, 0..255 vs 0..1 picked from the game's own value).
- ragdoll force read timing vs the ragdoll build.


## P4 f_move (merged from offsets_f_move.md, 12-02)


No new signatures: f_move uses the existing TraceShape / CTraceFilter / ClientSidePredict / SetViewAngles / GetViewAngles / CreateSubTickMoveStep from docs\offsets.md.

| name | module | where | value | how verified |
|---|---|---|---|---|
| Ray shape type byte | client | TraceShape 0x180a19923 `movzx eax, byte [rsi+0x28]` (rsi = ray arg) | ray + 0x28 (valve CRay::Type +0x34 is NOT read) | dis (capstone) |
| Ray hull layout | client | same function | mins +0x00, maxs +0x0c, type 2 = hull, 0 = line | type value: hl2sdk Ray_t enum + solace-reconstructed trace_manager (runtime log `hull trace check`) |
| CGameTrace start solid | client | TraceShape 0x180a19cc8 `cmp byte [r14+0xbb],0`; writer 0x1809d2a92 `mov [rbx+0xbb], al` | trace + 0xbb (CGameTrace::AllSolid +0xb6 is not it) | dis + Andromeda GameTrace.hpp bStartSolid 0xBB |
| TraceShape return | client | 0x180a19cb6..0x180a19cd7 | true = fraction < 1 or start solid ( false = clear path ) | dis |
| CGameTrace start / end / normal / fraction | client | 0x180a198fb / 0x180a19910 / 0x1809d2a67 / 0x1809d2a87 | +0x78 / +0x84 / +0x90 / +0xac | dis |
| sv_quantize_movement_input | client | movement services SetupMove vfunc 0x1808e4de0, read 0x1808e4e7f | when set: movedata +0x2c/+0x30/+0x34 (fwd/left/up) through tier0 V_roundf (import 0x181aaeaf8) | dis + import table; convar string 0x181c10dc8 |
| sv_subtick_movement_view_angles | client | string 0x181c10f40 "Whether or not subtick view angles are taken into account during movement" | read at runtime | strings |
| CMsgQAngle has bits | client | protobuf head +0x10 | x/y/z = 1/2/4 | CBasePB layout ( offsets.md protobuf msg row ) |

Schema fields (runtime lookup, declaring class from Andromeda SchemaDump.hpp):
CCSPlayer_MovementServices m_bDucked m_bDucking m_flDuckAmount m_flDuckSpeed m_flLastDuckTime m_flStamina m_vecLadderNormal;
CPlayer_MovementServices_Humanoid m_flSurfaceFriction; CPlayer_MovementServices m_flMaxspeed m_flLeftMove; C_CSPlayerPawn m_flVelocityModifier.

Edgebug window: vz after the tick in [-8.293, -5.629] * sv_gravity / 800, fall stopped ( vz > previous + 1 ), not on ground (strafe.one numbers via solace air_sim.cpp). Pixelsurf vz = -0.5 * sv_gravity / 64.


## P4 f_oldhuds (merged from offsets_f_oldhuds.md, 12-02)


No new hooks, no new patterns. Everything below is a vtable slot, a static data layout or a runtime schema lookup.

| name | module | location | value | how verified |
|---|---|---|---|---|
| CGameEvent::GetBool | client | CGameEvent vtable[6] | 0x1809e37c0 -> 0x1819bcf30 | rtti.py CGameEvent + capstone: `movzx edi, r8b` default, returns `movzx eax, dil` (bool) |
| CGameEvent::GetString | client | CGameEvent vtable[10] | 0x1809e8bb0 -> 0x1819bd8d0 | rtti.py + capstone: r8 default pointer kept in rbx, miss path `mov rax, rbx` (const char*) |
| weapon VData ptr | client | entity + m_nSubclassID + 8 | +0x388 | capstone UpdateSubClass 0x1802089a0: reads [rbx+0x380], stores lookup result to [rbx+0x388] on both paths |
| cl_drawhud flags | client | ConVar registration 0x1800d28c5 | 0x4000 (FCVAR_CHEAT) | capstone of the string xref: `mov r8d, 0x4000` -> not usable to hide the hud |
| cl_draw_only_deathnotices flags | client | 0x1800ec5d5 | 0x80000 | capstone (not used: panorama hide instead, keeps chat) |
| vtex_c radar | pak01 | panorama/images/overheadmaps/<map>_radar_psd.vtex_c | DATA: w/h u16 +20/+22, fmt u8 +26 (28 = BGRA8888), mips +27, extra +32/+36; extra type 4 = per-mip LZ4 sizes; pixels at header size (u32 +0), smallest mip first | python decode of de_dust2 / mirage / inferno / nuke / ancient: LZ4 output exactly w*h*4, dust2 image checked visually |
| vpk dir | pak01_dir.vpk | v2 header 28 bytes, entry crc/preload/archive/offset/length/0xffff | - | python parser lists resource/overviews/*.txt + overheadmaps |

Panorama hide: f_view `n_view::run_hud_script` (verified there, docs/offsets_f_view.md). Panel ids = f_view k_hud_panels list ( HudChat / ChatContainer / HudVote left visible ), marker attribute `bxoh`.

Schema fields (runtime SchemaManager lookup; declaring class confirmed from client.dll static schema data with a python walk of the class bindings):
C_BaseEntity m_nSubclassID 0x380, m_hOwnerEntity 0x520; CBasePlayerWeaponVData m_iMaxClip1 0x4d0, m_nPrimaryAmmoType 0x4ce (int8);
CCSWeaponBaseVData m_nPrimaryReserveAmmoMax 0x714, m_bIsFullAuto 0x72d, m_flMaxSpeed 0x748 (float[2]), m_flInaccuracyStand 0x760 (float[2]);
C_BasePlayerWeapon m_iClip1 0x1928, m_pReserveAmmo 0x1930; C_CSWeaponBase m_fAccuracyPenalty 0x1a58, m_bBurstMode 0x1a6c;
CPlayer_WeaponServices m_hMyWeapons 0x48, m_hActiveWeapon 0x60, m_iAmmo 0x68 (read as uint16[32], logged);
C_CSPlayerPawnBase m_flFlashDuration 0x1510; C_CSPlayerPawn m_bIsScoped 0x1ed0, m_ArmorValue 0x1f00, m_szLastPlaceName 0x15bc, m_angEyeAngles 0x3630, m_bIsDefusing 0x1ed2;
CCSPlayerController m_pInGameMoneyServices 0x818, m_iPing 0x838, m_hPlayerPawn 0x92c, m_bPawnIsAlive 0x934, m_iScore 0x954, m_pActionTrackingServices 0x828;
CCSPlayerController_InGameMoneyServices m_iAccount 0x40; CCSPlayerController_ActionTrackingServices m_matchStats 0xa8, m_iNumRoundKills 0x128; CSPerRoundStats_t m_iKills 0x30, m_iDeaths 0x34;
C_CSGameRulesProxy m_pGameRules 0x600; C_CSGameRules m_bFreezePeriod 0x40, m_bWarmupPeriod 0x41, m_fWarmupPeriodEnd 0x44, m_iRoundTime 0x68, m_fRoundStartTime 0x70, m_totalRoundsPlayed 0x88;
C_Team m_iScore 0x630; C_CSPlayerResource m_bombsiteCenterA 0x648 / B 0x654; C_PlantedC4 m_bBombTicking 0x1288, m_flC4Blow 0x12b8, m_bBeingDefused 0x12c4, m_flDefuseLength 0x12d4, m_flDefuseCountDown 0x12d8;
CCSPlayer_MovementServices m_flDuckAmount 0x40c, m_bDucked 0x408, m_flStamina 0x694; CPlayer_ObserverServices m_iObserverMode 0x48, m_hObserverTarget 0x4c; CGameSceneNode m_bDormant 0x103.

items_game def -> classname / #SFUI_WPNHUD_ token table in oldhuds.cpp: generated from pak01 scripts/items/items_game.txt (prefab item_name resolved).

Not verified (logged on first run): m_iAmmo element size (uint16), m_pReserveAmmo[0] as int32, ObserverMode_t numbering (f_hud's mapping), RoundEndReason 10 / 16 (round_end winner/reason logged), weapon_fire reaching the client.


## P4 f_practice (merged from offsets_f_practice.md, 12-02)


No new patterns or vtable slots. Reused from docs\offsets.md: SetViewAngles / GetViewAngles (CCSGOInput), TraceShape + CTraceFilter ctor, CSubtickMoveStep create + AddAllocated, CUserCmd layout, ViewMatrix (Math::WorldToScreen), GlobalVars not used.

| name | module | pattern / string | hit | how verified |
|---|---|---|---|---|
| setpos / setang | client.dll, server.dll | `\0setpos\0`, `\0setang\0` | 1 each | grep -a on installed dlls |
| setpos_exact / setang_exact | client.dll, server.dll | strings | 1 each | grep -a (unused) |
| RunScriptCode | server.dll | string | 0 | grep -a: no vscript, csgo velocity reset dropped |
| slot1..slot5 | client.dll | strings | 1 each | grep -a (force same weapons) |
| sv_jump_impulse, sv_air_max_wishspeed, sv_airaccelerate, sv_friction, sv_stopspeed, sv_gravity | client.dll + server.dll | strings | 1 each | grep -a; read at runtime via IEngineCvar::GetConVar |
| CDemoUserCmd | engine2.dll | string | 2 | grep -a: cs2 demos store usercmds (fake pov evidence) |
| GetLocalViewAngles | client.dll / engine2.dll | string | 0 | grep -a: csgo fake pov hook point gone |

Schema fields used (runtime lookup): C_EconEntity m_AttributeManager -> C_AttributeContainer m_Item -> C_EconItemView m_iItemDefinitionIndex; CCSPlayer_MovementServices m_flDuckAmount; CPlayer_MovementServices m_flMaxspeed; CPlayer_MovementServices_Humanoid m_flSurfaceFriction (all existing SCHEMA accessors).

Cross-ref: Andromeda CL_Bypass::SetViewAngles writes base viewangles + every input history entry view_angles, same as recorder set_view().

Round 2: pixel finder probes = f_move::sim_tick / trace_hull / trace_line / hull_stuck (docs\offsets_f_move.md: ray type +0x28, start solid +0xbb); n_practice::trace now goes through f_move::trace_line. Jumpstats chat = f_indicators chat_print (docs\offsets_f_indicators.md FindHudElement + HudChat print). No new patterns.


## P4 f_skins (merged from offsets_f_skins.md, 12-02)


| name | module | pattern / value | hit | how verified |
|---|---|---|---|---|
| CompositeMaterialInput_AddToTail | client | `48 89 6C 24 18 48 89 7C 24 20 41 56 48 83 EC 20 48 63 29 4C 8B F2 48 8B F9 3B 69 10 0F 85 ? ? ? ? F7 41 14 00 00 00 40 0F 85 ? ? ? ? 8B 49 10 48 89 5C 24 30 48 89 74 24 38 81 F9 FE FF FF 7F 7E 0B BA 01 00 00 00 FF 15 ? ? ? ? 8B 4F 10 41 B9 88 02 00 00` | 1 (0x1807fed10) | scan.py; capstone: CUtlVector AddToTail, element 0x288, calls move ctor 0x180780210 (moves ptrs, nulls source) |
| BuildModernWeaponSkinMaterial | client | `48 85 C9 0F 84 ? ? ? ? 48 8B C4 48 89 50 10` | 1 (0x180e42820) | scan.py; capstone: rcx = C_EconItemView (reads +0x1e9 m_bDisallowSOC), 8 args (callee reads [rbp+0x590..0x5a8]), void (callers ignore rax); builds loose vars g_flWearAmount, g_nRandomSeed (weapon) / g_nRandomSeedAlt (gloves) -> container "econ_instance" |
| CompositeMaterialInputLooseVariable_t | client schema | size 0x288, m_strName +0 (CUtlString), m_nVariableType +0x40, m_cValueColor4 +0x8c | - | static schema data (class info 0x1822662e8, field records); runtime SchemaManager + layout check in n_skins_paint::setup |
| LOOSE_VARIABLE_TYPE_COLOR4 | client schema enum | 9 | - | static enum record |
| legacy paint vcompmat | pak01 | GENERATE_TEXTURE g_tColor: initial container "paint" (kit vmat), then COPY_MATCHING_KEYS from "econ_instance" | - | gen_kit_colors.py KV3 decode of weapons/paints/legacy/*.vcompmat_c: extra g_vColor0..3 loose vars override the paint vmat colours |
| kit colours | pak01 | paint vmat m_vectorParams g_vColor0..3 | 940 kits | core/features/skins/gen_kit_colors.py -> kit_colors.inc (KV3 v5 decoder asserts full stream consumption) |


## P4 f_surf (merged from offsets_f_surf.md, 12-02)


No new signatures, vtable slots or schema fields. f_surf uses f_move's trace / sim / schema reads only.

| name | module | where | value | how verified |
|---|---|---|---|---|
| sv_enablebunnyhopping handle | client | string 0x181c100e0, registered 0x1800b19b7 (`lea rcx,[0x18252b828]`) | only rip refs: 0x1800b193f / 0x1800b19ba (register) + 0x181a82e04 / 0x181a82e10 (exit unregister) | capstone + rip-relative scan (scratch xref.py) |
| sv_autobunnyhopping handle | client | 0x18252b838 | same shape: no reader found by rip scan, yet the game uses it | same scan: absence of a rip ref is NOT proof a convar is unused, so the bhop cap is learned at runtime (log `bhop cap check`) |
| convar reader shape | client | 0x1808c44f8 `lea rcx,[0x18252b530]` (sv_staminajumpcost) + `call 0x180160870` | movement reads convars as lea handle + getter | capstone |
| m_ignoreLadderJumpTime | schema | SchemaDump.hpp: CCSPlayerPawn (server) +0x14F4, no client class has it | ladder jump cooldown still exists server side; f_surf assumes csgo 0.2 s, log `[fr] ride t=` proves it | grep Andromeda SchemaDump |
| CONTENTS_LADDER | valve | trace_manager.h | 1ull << LAYER_INDEX_CONTENTS_LADDER | header; runtime log `[fr] ladder ( CONTENTS_LADDER )` proves the trace mask hits ladders |
| pixel surf pin | f_move | is_pixelsurf_vz | vz = -0.5 * sv_gravity / 64 | f_move offsets doc + solace-reconstructed pixelsurf_recode.cpp header (CS2 donor) |


## P4 f_view (merged from offsets_f_view.md, 12-02)


| name | module | pattern / location | hit | how verified |
|---|---|---|---|---|
| PostFxLayers (hook) | client | `48 89 5C 24 18 55 56 41 54 41 56 41 57 48 8D 6C 24 D1 48 81` | 0x1811f0150 | scan 1 hit + dis: 5th arg struct {float +0 health boost, bool +4 scope}; adds layers "Health Boost Effect" / "Legacy Sniper Scope" (strings 0x181d2d6c0); only caller 0x1811ee7fa |
| CSGOHud global | client | `48 8B 05 ? ? ? ? 48 85 C0 74 71` rip+3,7 deref, +8 = root IUIPanel | 0x180d5495b -> 0x1825cf6c8 | scan 1 hit + dis: 0x180e78159 global+8 -> vtable[48] FindChildTraverse("jsHudSpecplayer__Bg") |
| PanoramaUIEngine001 vtable[13] | panorama | `mov rax,[rcx+28h]; ret` | 0x18006d960 | rtti CPanoramaUIEngine + dis; runtime byte check |
| CUIEngine vtable[77] RunScript | panorama | (this, panel, script, origin, u64) | 0x1800b45c0 | rtti CUIEngine@panorama vtable 0x1804c9020 + xref "CUIEngine::RunScript (compile+run)"; runtime prologue byte check |
| GetInaccuracy | client | `48 89 5C 24 ? 55 56 57 48 81 EC ? ? ? ? 44 0F 29 84 24` | 0x18080beb0 | scan 1 hit + rtti C_CSWeaponBase vtable[415] (velocity ref) |
| GetSpread | client | `48 63 91 ? ? ? ? 48 8B 81 ? ? ? ? 85 D2 78 ? 48 83 FA 02 73 ? F3 0F 10 84 90 50 07 00 00` | 0x18080d1e0 | scan 1 hit + dis: vdata+0x750[weapon+0x1a40]; Andromeda SchemaDump m_flSpread 0x750; runtime schema check (m_flSpread 0x750, m_weaponMode 0x1a40) |
| CViewSetup aspect | client | +0x4d4 float, +0x551 bit 2 = explicit | - | dis 5 sites `test byte [reg+551h],2` -> `movss [reg+4d4h]` else w/h (+0x430/+0x438); builder 0x180b97597 calls OverrideView ([rsi+80h]) at 0x180b97791 before the aspect block, scale = atan(tan(fov/2)*aspect*0.75) (const 0.75 at 0x180b97ba0) |
| CViewSetup viewmodel fov | client | +0x49c | - | dis 0x180b97908 `lea rdi,[rbx+49Ch]` scaled with fov (resolves offsets.md "adjacency only") |

Schema (runtime lookup): CCSPlayerBase_CameraServices m_iFOV / m_iFOVStart, C_BasePlayerPawn m_pCameraServices, C_CSPlayerPawn m_flHealthShotBoostExpirationTime / m_bIsScoped, C_CSWeaponBase m_flTurningInaccuracyDelta..m_flRecoilIndex, CCSPlayerController m_iPing (all names present in client.dll, classes cross-checked in Andromeda SchemaDump).

Convars (strings in client / panorama): cl_radar_square_always, r_csgo_postprocess_enable, panorama_disable_blur (panorama.dll), cl_prefer_lefthanded, cl_crosshaircolor / _r / _g / _b, cl_crosshairalpha, weapon_accuracy_nospread. Absent on 1.42.0.1: r_aspectratio, net_graph*, cl_hud_bomb_under_radar, cl_crosshairusealpha, m_aimPunchAngle.

Panorama ids: pak01 panorama/layout/hud/*.vxml_c (LZ4 KV3 decoded): HudRadar, HudDeathNotice, HudMoney, HudTeamCounter, HudChat, ChatContainer, HudAlerts, HudRadio, HudVote, HudWeaponSelection, HudWinPanel, HudDeathPanel, HudSpectatorVignetting, HudSpecplayer__Bg; classes hud-HA-main, hud-WPN-main, hud-hint, weapon-selection-item--bomb, hud-colorize-wash(--hsv), cl-hud-wash-color, DeathNotice_Killer + SpawnTime attribute.

## 12-05 visuals fix pass (client / scenesystem 1.42.0.1, client.dll 2026-11-24 build)

Verified with REA Ghidra (scenesystem) + scan.py / rtti.py / capstone (client, too big for a cold Ghidra import).

| name | module | pattern / slot | hit | verified |
|---|---|---|---|---|
| CAggregateSceneObjectDesc DrawArray | scenesystem | `45 85 C9 0F 8E ? ? ? ? 48 8B C4 4C 89 40 18 48 89 50 10 48 89 48 08 55 56 57 41 55 41 56 48 8D A8` | 0x180042330 | scan 1 + rtti vtable 0x1805e4518 [1] + Ghidra: prim stride 0x70, +0x18 scene object, +0x20 material ( same layout as generic ) |
| CAggregateSceneObjectDesc vtable[7] ( ZOPA "UpdateAggregateSceneObject" ) | scenesystem | ZOPA pattern ( offsets f_world hooks ) | 0x18003c5a0 | scan 1 + rtti [7] + Ghidra: ( desc, view, arr ); object = *( arr[0] + 0x28 ), arr[1] +4 count, +0x38 first record; records 0x20 bytes in light data queue, dword +0 = rgba from draw entry +0x28 |
| light data queue global | scenesystem | `48 8B 05 ? ? ? ? 4C 63 D3` rip+3,7 | 0x180921a28 | scan 1, rip target = global used at 0x18003ce56 ( CMemoryStack*, base +0x18 ). velocity `48 8B 05 ? ? ? ? 48 C1 E1 04` resolves 0x180921a20 = other stack ( stale ) |
| generic DrawArray 0x18007a540 | scenesystem | existing hook | - | CBaseSceneObjectDesc [1] 0x18007d750 forwards here; world geometry never does ( own desc ) -> old world tint hit decals only |
| arms turn lag ( sway ) | client | inside HudModelArmsMotion 0x1810ca3a3..0x1810ca470 | - | dis: lag angles arms +0x1388/+0x138c/+0x1390, k = 0.075 ( 0x181d0d464 ), pos += fwd( ang - lag*k ) - fwd( ang ); AngleVectors 0x181743ed0 ( ang, fwd, right, up ) |
| controller name rebuild | client | `48 89 5C 24 18 48 89 4C 24 08 55 56 57 41 54 41 55 41 56 41 57 48 8D AC 24 30 FB FF FF 48 81 EC D0 05 00 00 44 8B A9 F4 03 00 00` | 0x18089f020 | scan 1 + dis: m_iszPlayerName ( getter 0x1809426c0 = +0x6fc ) -> sanitize 0x180d54ee0 -> CUtlString set +0x878 m_sSanitizedPlayerName, +0x974 dirty = 1. refresh-all loop caller 0x18089ea67 |
| controller clan rebuild | client | `48 89 5C 24 10 48 89 74 24 18 55 57 41 56 48 8D AC 24 40 FC FF FF 48 81 EC C0 04 00 00 48 8B 81 ? ? ? ? 48 8D 3D` | 0x18089f520 | scan 1 + dis: m_szClan +0x868 ( symbol ptr ) -> sanitize -> +0x880 m_sSanitizedClanTag, dirty = 1 |
| dirty consumer | client | - | 0x1808a1361 | dis: dirty -> 0x180dba130( ui, slot ) refresh, clears flag |
| weapon_debug_spread_show | client | convar handle 0x1825c16c0, value ptr at +8 | - | readers: ShouldDrawCrosshair 0x180829d30 ( returns true when set ), hud crosshair 0x180eb49d0 ( skips sniper check ), 0x180d9f70a. flags 0xc008 ( cheat, not replicated ): memory write sticks |
| DestroyEffect | client | `83 FA FF 0F 84 ? ? ? ? 41 54 41 56 41 57 48 83 EC 40 48 89 5C 24 60 45 0F B6 E1` | 0x1809d5930 | scan 1 + dis; game stop at 0x1809fdc99 = ( mgr, index, 0, 0 ) then index = -1 |
| FireEventClientSide re-scan | client | - | - | MinHook patches the prologue, so the old `event manager` check ( re-scan == vtable[8] ) always failed after hooking: listener never added -> no player_footstep. manager now = hook arg |

- CS2 clan path: client -> GC `CMsgGCCStrike15_v2_SetClanId` ( steam group id ), server fills m_szClan / m_unClanId32bit. Arbitrary text only on own client.
- precipitation: scripts/precipitation.vdata -> particles/rain_fx/{rain,ash,rain_storm,snow}.vpcf, all C_INIT_CreateWithinSphereTransform around a control point + C_INIT_RtEnvCull PRECIPITATIONBLOCKER ( LZ4 KV3 v3 strings ). CP index not traced ( ints ): 0 and 1 both set.

### 12-05 round 2

| name | module | pattern | hit | verified |
|---|---|---|---|---|
| ShouldDrawCrosshair ( weapon ) | client | `48 89 5C 24 08 57 48 83 EC 20 48 8B D9 E8 ? ? ? ? 48 85 C0 0F 84 ? ? ? ? 48 8B 05 ? ? ? ? 80 78 58 00` | 0x180829d30 | scan 1, single caller 0x180eb4a1a ( hud crosshair ); false on vdata +0x72c == 0 ( snipers ) or type 7; weapon vtable[380] ( +0xbe0 ) = weapon type |
| zoom gate ( hud crosshair ) | client | - | 0x180833b40 | single caller 0x180eb49e8: true when state ( rcx-0x1c10 +0x1cc0 ) in {0,1} and [rcx+0x20] > 0.5 -> hides; passes unscoped |
| weapon_debug_spread_show side effect | client | - | 0x180d9f70a | also skips the crosshair style check ( [rdi+0x64] style ) = "my crosshair style changes" |
| "player_name" ui event | client | `40 53 48 83 EC 30 48 8B 0D ? ? ? ? 8B DA 48 8B 01 FF 90 98 00 00 00 44 8B C3 48 8D 54 24 20 48 8B 08 C7 44 24 20 1D FD 03 17` | 0x180dba130 | scan 1 + dis: ( unused, slot ), event hash 0x1703fd1d name "player_name"; fired by controller OnDataChanged ( vtable[11] 0x1808a0c30 ) when dirty |
| FindOrCreateFromResource on a non-resident vmat | materialsystem2 | vtable[14] | - | runtime log 12-05: returns materials/error.vmat ( pbr_reflectivity_50b, snow_mix_2, hr_concrete_wall_painted_001_orange ); resident white_1 fine |
| hud weapons | client | C_CS2HudModelWeapon | - | runtime log 12-05: one entity per carried weapon ( 17096..17098 ), only drawn ones generate primitives; scene object +0xc0 owner handle confirmed |
- 12-05 world texture presets re-checked against pak01 ( vmat_c strings, KV3 v3 / v5 LZ4 ): all exist with their vtex. Swapped: dev -> dev/dev_measuredesk, dev wall -> dev/blockout/tiles_01a ( pbr_reflectivity_50b / 70b = csgo_black_unlit, renders black ), metal floor / wall / roof -> hr_metal_floor_001_dark / metalwall031a / metal_corrugated03a ( hr_metal_* = csgo_complex model shader ). Script: scratchpad preset_deps.py ( vpk listing + kv3 strings ).

### 12-05 round 3 ( user test 11:04 )

| name | module | pattern | hit | verified |
|---|---|---|---|---|
| SetControlPointEnt | client | `41 54 41 55 41 57 48 81 EC ? ? ? ? 4D 8B F9 45 8B E0 4C 8B D9 83 FA FF` | 0x180a11710 | scan 1 + dis: vscript "SetParticleControlEnt" binding 0x1803982d8 -> native 0x1803e66a0 -> ( mgr, index, cp, C_BaseEntity*, attach type, const char* attachment, const Vector* offset, bool lock, 0 ). returns false when index not in mgr +0xa0 list ( id +0x38 ) or effect +0x10 +0x50 null ( collection not built yet ) |
| CParticleSystemDefinition vtable[8] | particles | - | 0x1800a9b70 | rtti vtable 0x1804d5278: returns def +0x374 = m_nAllowRenderControlPoint ( schema ) |
| SortPrimitives ( ZOPA ) | scenesystem | `45 85 C9 0F 84 ? ? ? ? 55 56 57 48 83 EC 30` | 0x1800ed4c0 | scan 1 + dis: ( a1, view, prims r8 stride 0x70, count r9d ) |
| UpdateAggregateSceneObject skip | scenesystem | - | 0x18003cdf0 | dis: arr[1] +0x38 != -1 -> jumps to exit, no record write ( records already built by an earlier view this frame ) |
| CGameEventManager object | client | ( global above ) | - | runtime log 12-05: value 0x7FFACE041F90 = static object inside client.dll; n_materials::sane() ceiling 0x7FF000000000 rejected it |

- pak01 rain_fx ( KV3 v3 decoded, scratchpad vpcf.py ): rain / snow / ash have m_nAllowRenderControlPoint 2, rain_storm none ( only storm showed in game ). all spawn C_INIT_CreateWithinSphereTransform on cp 1 ( rain 120 r, snow / ash 300 r lower half ), C_OP_DistanceCull 1000 on cp 1.
- materials/dev/primary_white_color_tga_21186c76.vtex ( ZOPA glow g_tColor ) not in pak01 1.42.0.1; default_mask_tga_fde710a5 is.
