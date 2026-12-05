#include "classes.h"

bool C_BaseEntity::IsEntityPlayerController()
{
    return FNV1A::Hash(this->GetSchemaClassBinding()->szName) == FNV1A::Hash("CCSPlayerController");
}

bool C_BaseEntity::IsEntityPlayer()
{
    return FNV1A::Hash(this->GetSchemaClassBinding()->szName) == FNV1A::Hash("C_CSPlayerPawn");
}

bool C_BaseEntity::IsEntityAlive()
{
    return this->GetHealth() > 0;
}

Vector3D C_BaseEntity::GetEyePosition()
{
    return this->GetViewOffset() + this->GetSceneNode()->GetAbsOrigin();
}

CSchemaClassBinding* CEntityInstance::GetSchemaClassBinding()
{
    CSchemaClassBinding* pBinding = nullptr;
    Utils::Memory::CallVMT<void>(this, 47, &pBinding); // entity vtable slot, not sig: one sig can't cover every class
    return pBinding;
}

// client 0x180a76540 = CCSPlayer_MovementServices vtable[47]
void CPlayerMovementServices::SetPredictionData(CUserCmd* pCommand)
{
    typedef void(__thiscall* fnSetPredictionData)(CPlayerMovementServices*, CUserCmd*);
    static auto SetPredictionData = (fnSetPredictionData)(Utils::Memory::SignatureScan("client.dll", "48 89 5C 24 ? 57 48 83 EC ? 48 8B DA E8 ? ? ? ? 48 8B F8 48 85 C0 74"));
    if (SetPredictionData)
        SetPredictionData(this, pCommand);
}

// client 0x180a667e0: seed = -1, predicted player = null (called by vtable[48])
void CPlayerMovementServices::ResetPredictionData()
{
    typedef void(__thiscall* fnResetPredictionData)(CPlayerMovementServices*);
    static auto ResetPredictionData = (fnResetPredictionData)(Utils::Memory::SignatureScan("client.dll", "48 83 EC ? B9 ? ? ? ? E8 ? ? ? ? 48 C7 05"));
    if (ResetPredictionData)
        ResetPredictionData(this);
}
