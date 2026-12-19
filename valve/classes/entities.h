#pragma once

class CUserCmd;

class C_BaseHandle
{
public:
    C_BaseHandle()
        : nIndex(0xFFFFFFFF) {}

    explicit C_BaseHandle(uint32_t rawHandle)
        : nIndex(rawHandle) {}

    bool IsValid() const
    {
        return nIndex != 0xFFFFFFFF;
    }

    int GetEntryIndex() const
    {
        return nIndex & 0x7FFF;
    }

    uint32_t GetRaw() const
    {
        return nIndex;
    }

private:
    uint32_t nIndex;
};

class C_EconItemView {
public:
	SCHEMA("C_EconItemView", "m_iItemDefinitionIndex", GetDefinitionIndex, UINT16)
};

class C_AttributeContainer {
public:
	SCHEMA("C_AttributeContainer", "m_Item", GetEconItemView, C_EconItemView)
};

class CPlayer_WeaponServices {
public:
    SCHEMA("CPlayer_WeaponServices","m_hActiveWeapon",GetWeaponHandle,C_BaseHandle)
};

class C_CSWeapon {
public:
    SCHEMA("C_CSWeaponBase","m_bInReload",IsReloading,bool)
    SCHEMA("C_BasePlayerWeapon", "m_iClip1", GetClip, int)
    SCHEMA("C_BasePlayerWeapon", "m_nNextPrimaryAttackTick",GetNextPrimaryAttackTick,int)
};

class CPlayer_ItemServices {
public:
    SCHEMA("CCSPlayer_ItemServices", "m_bHasHelmet", HasHelmet, bool)
};

class CEntityInstance {
public:
    CSchemaClassBinding* GetSchemaClassBinding();
};

class CCollisionProperty
{
public:
    SCHEMA("CCollisionProperty","m_vecMins",GetMins,Vector3D)
    SCHEMA("CCollisionProperty","m_vecMaxs",GetMaxs,Vector3D)
};

class alignas(16) CBoneData {
public:
    Vector3D position;
    float scale;
    Vector3D rotation;
};

class CModelState {
public:
    PAD(0x80);
    CBoneData* GetBoneData;
};

class CSkeletonInstance
{
public:
    SCHEMA("CSkeletonInstance","m_modelState",GetModelState,CModelState)
};

class CGameSceneNode : public CSkeletonInstance {
public:
    SCHEMA("CGameSceneNode", "m_vecAbsOrigin", GetAbsOrigin, Vector3D)
};

// CCSPlayer_MovementServices; fields resolved per declaring class (CPlayer_MovementServices -> _Humanoid -> CCSPlayer_)
class CPlayerMovementServices {
public:
    void SetPredictionData(CUserCmd* pCommand); // vtable[47]: random seed = base->RandomSeed, predicted player
	void ResetPredictionData(); // called by vtable[48]
    void PlayerRunCommand(CUserCmd* pCommand) { Utils::Memory::CallVMT<void>(this, 32, pCommand); } // [32] -> 0x180a725d0 -> RunCommand 0x180a70aa0
    SCHEMA("CPlayer_MovementServices", "m_flMaxspeed", GetMaxSpeed, float)
    SCHEMA("CPlayer_MovementServices", "m_nLastCommandNumberProcessed", GetLastCommandNumberProcessed, int)
    SCHEMA("CPlayer_MovementServices", "m_flForwardMove", GetForwardMove, float)
    SCHEMA("CPlayer_MovementServices", "m_flLeftMove", GetLeftMove, float)
    SCHEMA("CPlayer_MovementServices_Humanoid", "m_flSurfaceFriction", GetSurfaceFriction, float)
    SCHEMA("CPlayer_MovementServices_Humanoid", "m_flFallVelocity", GetFallVelocity, float)
    SCHEMA("CCSPlayer_MovementServices", "m_flDuckAmount", GetDuckAmount, float)
    SCHEMA("CCSPlayer_MovementServices", "m_flDuckSpeed", GetDuckSpeed, float)
    SCHEMA("CCSPlayer_MovementServices", "m_bDucked", IsDucked, bool)
    SCHEMA("CCSPlayer_MovementServices", "m_bDucking", IsDucking, bool)
};

// MoveType_t (client schema enum, 1.42.0.1)
enum EMoveType : uint8_t
{
    MOVETYPE_NONE = 0,
    MOVETYPE_OBSOLETE = 1,
    MOVETYPE_WALK = 2,
    MOVETYPE_FLY = 3,
    MOVETYPE_FLYGRAVITY = 4,
    MOVETYPE_VPHYSICS = 5,
    MOVETYPE_PUSH = 6,
    MOVETYPE_NOCLIP = 7,
    MOVETYPE_LADDER = 9,
};

class C_BaseEntity : public CEntityInstance
{
public:
    bool IsEntityPlayerController();
    bool IsEntityPlayer();
    bool IsEntityAlive();
    Vector3D GetEyePosition();
    SCHEMA("C_BaseModelEntity","m_vecViewOffset",GetViewOffset,Vector3D)
    SCHEMA("C_BaseEntity","m_iHealth", GetHealth,int)
	SCHEMA("C_BaseEntity", "m_iMaxHealth", GetMaxHealth, int)
    SCHEMA("C_BaseEntity", "m_pGameSceneNode",GetSceneNode,CGameSceneNode*)
    SCHEMA("C_BaseEntity","m_pCollision",GetCollisionProperty,CCollisionProperty*)
    SCHEMA("C_BaseEntity","m_iTeamNum",GetTeamNum,uint8_t) // 0x3e7: 1 byte
	SCHEMA("C_BaseEntity", "m_flSimulationTime", GetSimulationTime, float)
    SCHEMA("C_EconEntity","m_AttributeManager",GetAttributeManager,C_AttributeContainer)
    SCHEMA("C_BaseEntity","m_fFlags",GetFlags, int32_t)
    SCHEMA("C_BaseEntity", "m_vecAbsVelocity", GetAbsVelocity, Vector3D)
    SCHEMA("C_BaseEntity", "m_MoveType", GetMoveType, uint8_t)
    SCHEMA("C_BaseEntity", "m_nActualMoveType", GetActualMoveType, uint8_t)
    SCHEMA("C_BaseEntity", "m_hGroundEntity", GetGroundEntity, C_BaseHandle)
};