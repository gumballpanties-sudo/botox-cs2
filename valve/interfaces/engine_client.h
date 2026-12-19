#pragma once

class CEngineClient
{
public:
	bool IsInGame()
	{
		typedef bool(__thiscall* fnIsInGame)(CEngineClient*);
		static auto IsInGameFn = (fnIsInGame)(Utils::Memory::SignatureScan("engine2.dll", "48 8B 05 ? ? ? ? 48 85 C0 74 ? 80 B8 ? ? ? ? ? 75 ? 83 B8 ? ? ? ? ? 7C"));
		return IsInGameFn(this);
	}
	bool IsConnected()
	{
		typedef bool(__thiscall* fnIsConnected)(CEngineClient*);
		static auto IsConnectedFn = (fnIsConnected)(Utils::Memory::SignatureScan("engine2.dll", "48 8B 05 ? ? ? ? 48 85 C0 74 ? 83 B8 ? ? ? ? ? 0F 9D C0"));
		return IsConnectedFn(this);
	}
	// engine2 0x180074080 (vtable[42]): the demo player's "playing" byte, paused counts too
	bool IsPlayingDemo()
	{
		typedef bool(__thiscall* fnIsPlayingDemo)(CEngineClient*);
		static auto IsPlayingDemoFn = (fnIsPlayingDemo)(Utils::Memory::SignatureScan("engine2.dll", "48 83 3D ? ? ? ? 00 74 ? 48 8B 0D ? ? ? ? 48 8B 01 48 FF 60 58"));
		return IsPlayingDemoFn && IsPlayingDemoFn(this);
	}
	// "de_nuke"; "" when no map (Mori IVEngineToClient::GetLevelNameShort, unique in engine2 12-14)
	const char* GetLevelNameShort()
	{
		typedef const char*(__thiscall* fnGetLevelNameShort)(CEngineClient*);
		static auto GetLevelNameShortFn = (fnGetLevelNameShort)(Utils::Memory::SignatureScan("engine2.dll", "48 83 EC 28 E8 ? ? ? ? 84 C0 74 0C 48 8D ? ? ? ? ? 48 83 C4 28 C3 48 8B ? ? ? ? ? 48 85 C9 74 23 83 B9 30 02 00 00 02 7C 1A 48 8B 89 18 02 00 00 48 8D ? ? ? ? ? 48 85 C9 48 0F 45 C1 48 83 C4 28 C3 48 8D ? ? ? ? ? 48 83 C4 28 C3"));
		return GetLevelNameShortFn ? GetLevelNameShortFn(this) : nullptr;
	}
};