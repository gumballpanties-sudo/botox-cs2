#pragma once

class CCSPlayerController
{
public:
	SCHEMA("CBasePlayerController", "m_hPawn", GetPawnHandle, C_BaseHandle)
	SCHEMA("CBasePlayerController", "m_nTickBase", GetTickBase, uint32_t)
	SCHEMA("CCSPlayerController", "m_sSanitizedPlayerName", GetName, const char*)
	
	uint32_t SetTickBase(uint32_t tickBase);
	static CCSPlayerController* GetLocalPlayer(); // demo: the watched player's
};

class C_CSPlayerPawn : public C_BaseEntity {
public:
	static C_CSPlayerPawn* GetLocalPlayer(); // demo: the player you watch in eye / chase
	static int DemoWatchMode(); // 0 = not watching a player in a demo, 2 in eye, 3 chase
	const Vector3D* ViewAngles(); // the local player's look: your input, in a demo his own eyes
	SCHEMA("C_BasePlayerPawn","m_pItemServices",GetItemServcices, CPlayer_ItemServices*)
	SCHEMA("C_CSPlayerPawn","m_ArmorValue",GetArmor,int)
	SCHEMA("C_BasePlayerPawn", "m_pMovementServices", GetMovementServices, CPlayerMovementServices*)
	SCHEMA("C_BasePlayerPawn","m_pWeaponServices",GetWeaponServices,CPlayer_WeaponServices*)
	SCHEMA("C_CSPlayerPawn", "m_iShotsFired", GetShotsFired, int)
};