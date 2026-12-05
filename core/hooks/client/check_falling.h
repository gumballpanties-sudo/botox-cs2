#pragma once

// the game's landing check (sounds, punch, marks): not inside a movement trial (solace spread_seed.h, CheckFalling part)
class CheckFallingHook
{
public:
	typedef void(__fastcall* fnCheckFalling)(void* pServices, void* pMoveData, void* a3, void* a4);
	static inline fnCheckFalling oCheckFalling = nullptr;
	static void __fastcall hkCheckFalling(void* pServices, void* pMoveData, void* a3, void* a4);
};
