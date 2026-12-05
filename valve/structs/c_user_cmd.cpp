#include "c_user_cmd.h"

#include "../globals.h"

// newest cmd of the controller's slot (same path as the game's CreateMove / ValidateViewAngles)
CUserCmd* CUserCmd::GetUserCmd(CCSPlayerController* pController)
{
	CUserCmdArray* pBuffer = CUserCmdArray::Get(pController);
	return pBuffer ? Get(pController, pBuffer->m_nCommandNumber) : nullptr;
}

// client 0x1809447b0 (1.42.0.1): ring[n % 150], nullptr when the slot holds another number
CUserCmd* CUserCmd::Get(CCSPlayerController* pController, uint32_t nCmd)
{
	typedef CUserCmd* (__fastcall* GetUserCmdFn)(CCSPlayerController*, uint32_t);
	static auto GetUserCmd = (GetUserCmdFn)(Utils::Memory::SignatureScan("client.dll", "40 53 48 83 EC ? 8B DA E8 ? ? ? ? 4C 8B C0"));
	if (!GetUserCmd || !pController)
		return nullptr;

	return GetUserCmd(pController, nCmd);
}

// client 0x180944840: entindex - 1 -> lazily allocated 0x5970 buffer
CUserCmdArray* CUserCmdArray::Get(CCSPlayerController* pController)
{
	typedef CUserCmdArray* (__fastcall* GetCommandsFn)(CCSPlayerController*);
	static auto GetCommands = (GetCommandsFn)(Utils::Memory::SignatureScan("client.dll", "41 56 41 57 48 83 EC ? 48 8D 54 24 ? E8 ? ? ? ? 8B 44 24 ? 83 F8 FF"));
	if (!GetCommands || !pController)
		return nullptr;

	return GetCommands(pController);
}

void CUserCmd::SetButton(uint64_t button, bool down)
{
	const bool held = (ButtonState.Value & button) != 0;
	if (held != down)
		ButtonState.ValueChanged ^= button; // edge vs previous tick flips with the held state

	if (down)
		ButtonState.Value |= button;
	else
		ButtonState.Value &= ~button;

	SyncButtonsPB();
}

// mirrors CreateMove tail (client 0x180b61599): field set + bit when non zero, else zeroed + bit cleared
void CUserCmd::SyncButtonsPB()
{
	CBaseUserCmdPB* pBase = Base();
	if (!pBase || !pBase->ButtonState)
		return;

	CInButtonStatePb* pb = pBase->ButtonState;
	const uint64_t values[3] = { ButtonState.Value, ButtonState.ValueChanged, ButtonState.ValueScroll };
	uint64_t* fields[3] = { &pb->ButtonPressed, &pb->ButtonChanged, &pb->ButtonScroll };
	for (int i = 0; i < 3; i++)
	{
		*fields[i] = values[i];
		if (values[i])
			pb->SetBits(1u << i);
		else
			pb->ClearBits(1u << i);
	}
	pBase->SetBits(BASE_BITS_BUTTONS);
}

void CUserCmd::SetMove(float forward, float left)
{
	CBaseUserCmdPB* pBase = Base();
	if (!pBase)
		return;

	pBase->ForwardMove = forward;
	pBase->SideMove = left;
	pBase->SetBits(BASE_BITS_FORWARDMOVE | BASE_BITS_LEFTMOVE);
}

Vector3D* CUserCmd::GetViewAngles()
{
	CBaseUserCmdPB* pBase = Base();
	return pBase && pBase->ViewAngles ? &pBase->ViewAngles->Angle : nullptr;
}

int CUserCmd::GetClientTick()
{
	CBaseUserCmdPB* pBase = Base();
	return pBase ? pBase->ClientTick : 0;
}

CSubtickMoveStep* CUserCmd::AddSubtickButton(uint64_t button, bool pressed, float when)
{
	CBaseUserCmdPB* pBase = Base();
	if (!pBase)
		return nullptr;

	CSubtickMoveStep* pStep = pBase->CreateSubTickMoveStep();
	if (pStep)
		pStep->AddButton(button, when, pressed);
	return pStep;
}

CSubtickMoveStep* CBaseUserCmdPB::CreateSubTickMoveStep()
{
	if (this->SubtickMoves.pRep && this->SubtickMoves.nCurrentSize < this->SubtickMoves.pRep->nAllocatedSize)
		return this->SubtickMoves.pRep->tElements[this->SubtickMoves.nCurrentSize++];

	CSubtickMoveStep* subtickMoveStep = CSubtickMoveStep::Create(this->SubtickMoves.pArena);
	if (!subtickMoveStep)
		return nullptr;
	this->SubtickMoves.Add(subtickMoveStep);
	return subtickMoveStep;
}

// client 0x1804f8d00: Arena::CreateMaybeMessage<CSubtickMoveStep>(arena), called from the cmd builder at 0x180b58c7c
CSubtickMoveStep* CSubtickMoveStep::Create(void* pArena)
{
	typedef CSubtickMoveStep* (__fastcall* CreateSubtickMoveStepFn)(void* pArena);
	static auto CreateSubtickMoveStep = (CreateSubtickMoveStepFn)(Utils::Memory::RelativeAddress(Utils::Memory::SignatureScan("client.dll", "E8 ? ? ? ? 48 8B D0 48 8B CF E8 ? ? ? ? 48 8B D0"), 1, 5));
	return CreateSubtickMoveStep ? CreateSubtickMoveStep(pArena) : nullptr;
}

void CSubtickMoveStep::AddButton(uint64_t button, float when, bool pressed)
{
	this->SetBits(ESubtickMoveStepBits::MOVESTEP_BITS_BUTTON);
	this->Buttons = button;
	this->SetBits(ESubtickMoveStepBits::MOVESTEP_BITS_WHEN);
	this->When = when;
	this->SetBits(ESubtickMoveStepBits::MOVESTEP_BITS_PRESSED);
	this->Pressed = pressed;
}
