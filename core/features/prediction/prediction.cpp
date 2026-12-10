#include "../features.h"
#include "../../../valve/structs/c_user_cmd.h"
#include "../../config/variables.h"
#include "../../menu/menu_deps.h"
#include "run_command_trial.h"
#include "net_queue.h"
#include "../../schema/schema.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {
constexpr float kTickInterval = 1.0f / 64.0f;

bool ServerCopy(uintptr_t from, void* to, size_t size)
{
	__try { std::memcpy(to, reinterpret_cast<const void*>(from), size); return true; }
	__except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

bool ServerWrite(uintptr_t to, const void* from, size_t size)
{
	__try { std::memcpy(reinterpret_cast<void*>(to), from, size); return true; }
	__except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

// server.dll's own schema scope: its classes share names with client.dll's (CGameSceneNode, CCSPlayer_MovementServices) at
// other offsets. className null = the first class declaring the field.
uint32_t ServerField(CSchemaSystemTypeScope* scope, const char* className, const char* fieldName)
{
	for (int i = 0; i < scope->uNumDeclaredClasses; ++i)
	{
		CSchemaDeclaredClass* declared = scope->pDeclaredClasses[i].pDeclaredClass;
		CSchemaClassBinding* binding = declared ? declared->pClass : nullptr;
		if (!binding || !binding->szName || !binding->pFields || (className && std::strcmp(binding->szName, className)))
			continue;
		for (int f = 0; f < binding->uNumFields; ++f)
			if (binding->pFields[f].szName && !std::strcmp(binding->pFields[f].szName, fieldName))
				return binding->pFields[f].uOffset;
	}
	return 0;
}

struct ServerOffsets
{
	bool Ok = false, Told = false;
	HMODULE Module = nullptr;
	ULONGLONG Tried = 0;
	// server.dll CGameEntitySystem* global: the 91 call sites of server GetEntityByIndex (0x180c0d550, same code as client
	// 0x1809f6210: identity chunks [es+0x10 + (i>>9)*8], 0x70 each, handle at +0x10) load it (0x182175e98, 1.42.0.1)
	uintptr_t Global = 0;
	CSchemaSystemTypeScope* Scope = nullptr;
	uint32_t Body = 0, SceneNode = 0, AbsOrigin = 0, AbsVelocity = 0, BaseVelocity = 0, Flags = 0, Services = 0, Remainder = 0, DuckAmount = 0, LastCommand = 0;
};

const ServerOffsets& Server()
{
	static ServerOffsets o;
	const HMODULE module = GetModuleHandleA("server.dll");
	if (module != o.Module)
	{
		o = ServerOffsets{};
		o.Module = module;
	}
	if (o.Ok || !module || GetTickCount64() - o.Tried < 2000)
		return o;
	o.Tried = GetTickCount64();
	CSchemaSystemTypeScope* scope = Interfaces::pSchemaSystem ? Interfaces::pSchemaSystem->FindTypeScopeForModule("server.dll") : nullptr;
	if (!scope || !scope->pDeclaredClasses)
		return o;
	o.Scope = scope;
	o.Global = reinterpret_cast<uintptr_t>(Utils::Memory::RelativeAddress(Utils::Memory::SignatureScan("server.dll", "48 8B 0D ? ? ? ? 8B D0 E8 ? ? ? ? 48 8B D8 4D 85 F6"), 3, 7));
	o.Body = ServerField(scope, "CBaseEntity", "m_CBodyComponent");
	o.SceneNode = ServerField(scope, nullptr, "m_pSceneNode");
	o.AbsOrigin = ServerField(scope, "CGameSceneNode", "m_vecAbsOrigin");
	o.AbsVelocity = ServerField(scope, "CBaseEntity", "m_vecAbsVelocity");
	o.BaseVelocity = ServerField(scope, "CBaseEntity", "m_vecBaseVelocity");
	o.Flags = ServerField(scope, "CBaseEntity", "m_fFlags");
	o.Services = ServerField(scope, "CBasePlayerPawn", "m_pMovementServices");
	o.Remainder = ServerField(scope, "CCSPlayer_MovementServices", "m_flAccumulatedJumpError");
	o.DuckAmount = ServerField(scope, "CCSPlayer_MovementServices", "m_flDuckAmount");
	o.LastCommand = ServerField(scope, "CPlayer_MovementServices", "m_nLastCommandNumberProcessed");
	o.Ok = o.Global && o.Body && o.SceneNode && o.AbsOrigin && o.AbsVelocity && o.BaseVelocity && o.Flags && o.Services && o.Remainder && o.DuckAmount && o.LastCommand;
	if (o.Ok || !o.Told)
		MESSAGE_INFO("[prediction] server peek %s: entity system global %p, body %x node %x origin %x velocity %x base %x flags %x services %x jump error %x duck %x last cmd %x",
			o.Ok ? "ready" : "missing a piece", reinterpret_cast<void*>(o.Global), o.Body, o.SceneNode, o.AbsOrigin, o.AbsVelocity, o.BaseVelocity, o.Flags, o.Services,
			o.Remainder, o.DuckAmount, o.LastCommand);
	o.Told = true;
	return o;
}

int s_LastDelta = 0;
uint32_t s_LastPredictedCmd = 0;
void* s_LastPredictedClient = nullptr;

bool AlreadyPredictedThisCmd(const CUserCmd* pCmd, void* pClient, int delta)
{
	return pCmd && delta > 0 && s_LastPredictedClient == pClient && s_LastPredictedCmd == pCmd->CommandNumber;
}

bool CanEnginePredictAfterCreateMove(const CUserCmd* pCmd, int delta)
{
	if (!pCmd || delta <= 0)
		return false;

	// CUserCmd + 0x90: prediction state (2 = unpredicted, engine2!ClientSidePredict will predict after CreateMove returns)
	return *reinterpret_cast<const int32_t*>(reinterpret_cast<const uint8_t*>(pCmd) + 0x90) == 2;
}

uint8_t* GetClientPrediction()
{
	static uint8_t* s_Prediction = nullptr;
	if (s_Prediction)
		return s_Prediction;

	HMODULE clientMod = GetModuleHandleA("client.dll");
	if (!clientMod)
		return nullptr;

	using CreateInterfaceFn = void* (*)(const char* name, int* pReturn);
	auto create = reinterpret_cast<CreateInterfaceFn>(GetProcAddress(clientMod, "CreateInterface"));
	if (!create)
		return nullptr;

	s_Prediction = static_cast<uint8_t*>(create("Source2ClientPrediction001", nullptr));
	return s_Prediction;
}

uint8_t* GetPredictionSplit(uint8_t* pPrediction)
{
	if (!pPrediction)
		return nullptr;

	// CPrediction + 0x50: split count, CPrediction + 0x58: pSplit array (verified in client.dll 1.42.0.1)
	const int32_t splitCount = *reinterpret_cast<const int32_t*>(pPrediction + 0x50);
	uint8_t* pSplit = *reinterpret_cast<uint8_t* const*>(pPrediction + 0x58);
	return (splitCount > 0 && pSplit) ? pSplit : nullptr;
}

int ComputeDelta(const uint8_t* pSplit)
{
	if (!pSplit)
		return 0;

	// pSplit + 0x84: m_nServerTickCount, pSplit + 0x88: m_nCurrentTickcount (verified in client.dll 1.42.0.1)
	const int32_t serverTick = *reinterpret_cast<const int32_t*>(pSplit + 0x84);
	const int32_t currentTick = *reinterpret_cast<const int32_t*>(pSplit + 0x88);
	return currentTick - serverTick;
}

void RestoreEntityToSlot(int slot, bool useClientInterpTick)
{
	using SetInterpolationPhaseFn = void(__fastcall*)(void*, float);
	using RestorePredictionEntityFn = void(__fastcall*)(void*, void*, int);
	using GetClientTickFn = int(__fastcall*)(void*);

	static auto SetInterpolationPhase = reinterpret_cast<SetInterpolationPhaseFn>(
		Utils::Memory::SignatureScan("client.dll", "48 8B C4 48 89 58 08 48 89 68 10 48 89 70 18 57 48 81 EC ? ? ? ? 8B 35"));
	static auto RestorePredictionEntity = reinterpret_cast<RestorePredictionEntityFn>(
		Utils::Memory::SignatureScan("client.dll", "48 8B C4 44 89 40 18 55 48 8D A8 ? ? ? ? 48 81 EC ? ? ? ? 48"));

	void* pClient = NetworkGameClientWrapper::pNetworkGameClientWrapper;
	uint8_t* pPrediction = GetClientPrediction();
	uint8_t* pSplit = GetPredictionSplit(pPrediction);
	if (!SetInterpolationPhase || !RestorePredictionEntity || !pClient || !pSplit)
		return;

	int targetTick = 0;
	if (useClientInterpTick)
	{
		// CNetworkGameClient vtable[5] (+0x28): GetClientTick() (verified in client.dll 1.42.0.1)
		const auto vtable = *reinterpret_cast<const uintptr_t* const*>(pClient);
		auto getClientTick = reinterpret_cast<GetClientTickFn>(vtable[5]);
		targetTick = getClientTick(pClient);
	}
	else
	{
		// RestoreBeforeMove must evaluate at the exact uninterpolated tick of `slot` (`m_nServerTickCount + slot + 1`),
		// otherwise GetClientTick() lags on online servers and interpolates m_vecAbsOrigin / m_vecAbsVelocity backwards.
		const int32_t serverTick = *reinterpret_cast<const int32_t*>(pSplit + 0x84);
		targetTick = (slot >= 0) ? (serverTick + slot + 1) : serverTick;
	}

	SetInterpolationPhase(nullptr, static_cast<float>(targetTick) * kTickInterval);
	RestorePredictionEntity(pPrediction, pSplit, slot);
}

} // namespace

static PredictedState Capture(C_CSPlayerPawn* pPawn)
{
	PredictedState state;
	if (!pPawn || !pPawn->GetSceneNode())
		return state;

	state.Valid = true;
	state.Flags = pPawn->GetFlags();
	state.Velocity = pPawn->GetAbsVelocity();
	state.Origin = pPawn->GetSceneNode()->GetAbsOrigin();
	return state;
}

namespace {
uint32_t JumpErrorRows = 0, JumpErrorBehind = 0, JumpErrorSynced = 0, OriginSynced = 0;
float JumpErrorMaxOff = 0.f, OriginMaxOff = 0.f, VelocityMaxOff = 0.f;

}

void Prediction::RestoreBeforeMove(CUserCmd* pCmd)
{
	void* pClient = NetworkGameClientWrapper::pNetworkGameClientWrapper;
	if (!pCmd || !Globals::LocalPlayerPawn || !pClient)
	{
		s_LastDelta = 0;
		return;
	}

	uint8_t* pSplit = GetPredictionSplit(GetClientPrediction());
	const int delta = ComputeDelta(pSplit);
	if (AlreadyPredictedThisCmd(pCmd, pClient, delta))
		return;

	s_LastDelta = delta;
	RestorePreEntity(pCmd);
}

bool Prediction::Run(CUserCmd* pCmd)
{
	Pre = Post = {};
	void* pClient = NetworkGameClientWrapper::pNetworkGameClientWrapper;
	C_CSPlayerPawn* const pawn = Globals::LocalPlayerPawn;
	CCSPlayerController* const controller = Globals::LocalPlayerController;
	if (!pCmd || !pawn || !pClient)
		return false;

	if (AlreadyPredictedThisCmd(pCmd, pClient, s_LastDelta))
		return Pre.Valid && Post.Valid;

	Pre = Capture(pawn);

	// first pass of the next cmd: the engine's start should be where it predicted the last cmd to end. A server snapshot that
	// disagreed makes client.dll PostNetworkDataReceived (0x180be3450) drop every predicted slot and re-predict from the server
	// state (CPrediction::Update 0x180bee010 "full repredict"): that shows here.
	float node[3];
	if (Pre.Valid && TrialCommand + 1 == pCmd->CommandNumber && CorrectionChecked != pCmd->CommandNumber && RunCommandTrial::NodeOrigin(pawn, node))
	{
		CorrectionChecked = pCmd->CommandNumber;
		++Checked;
		// node origin only: the drawn abs origin interpolates between ticks (12-06 [camera] lines: abs walks, org holds), velocity
		// might too; a velocity-only correction moves the origin one tick later anyway
		const float distance = (Vector3D(node[0], node[1], node[2]) - TrialEnd).Length();
		const float speed = (Pre.Velocity - TrialVelocity).Length();
		if (distance > 0.001f)
		{
			++Corrections;
			MaxCorrection = (std::max)(MaxCorrection, distance);
			MaxVelocityCorrection = (std::max)(MaxVelocityCorrection, speed);
		}
	}

	// Post = a 1 tick trial (the game's movement on a snapshot, restored after), not engine2 ClientSidePredict: every predict
	// run steps the own animgraph a tick (pawn vt[0x498] -> client 0x180959bf0; the client keeps m_nLastExecutedCommandTick at
	// -1, nothing dedupes), so ours + the engine's after CreateMove ran 3rd person / first person legs at 2x (12-07 a/b)
	PostNodeValid = false;
	static std::vector<CUserCmd*> before;
	if (controller && pawn->IsEntityAlive() && RunCommandTrial::Ready() && !RunCommandTrial::Running() &&
		RunCommandTrial::CommandStart(controller, pawn, pCmd, {}) && RunCommandTrial::Unpredicted(controller, pawn, pCmd, before))
	{
		RunCommandTrial::Run(controller, pawn, pCmd, before, 1, [&](int) -> bool
			{
				Post = Capture(pawn);
				PostNodeValid = RunCommandTrial::NodeOrigin(pawn, node);
				return true;
			}, false);
	}
	if (PostNodeValid)
	{
		PostNode = Vector3D(node[0], node[1], node[2]);
		Post.Origin = PostNode;
		TrialCommand = pCmd->CommandNumber;
		TrialEnd = PostNode;
		TrialVelocity = Post.Velocity;
	}
	PostCommand = pCmd->CommandNumber;
	s_LastPredictedCmd = pCmd->CommandNumber;
	s_LastPredictedClient = pClient;
	return Pre.Valid && Post.Valid;
}

void Prediction::RestorePreEntity(const CUserCmd* pCmd)
{
	void* pClient = NetworkGameClientWrapper::pNetworkGameClientWrapper;
	if (!pCmd || !Globals::LocalPlayerPawn || !pClient)
		return;
	const int delta = ComputeDelta(GetPredictionSplit(GetClientPrediction()));
	if (!CanEnginePredictAfterCreateMove(pCmd, delta))
		return;
	const auto* raw = reinterpret_cast<const uint8_t*>(pCmd);
	const bool hasBeenPredicted = raw[0x8C] != 0;
	const int preSlot = hasBeenPredicted ? (delta - 1) : (delta >= 2 ? delta - 2 : -1);
	RestoreEntityToSlot(preSlot, false);
}

// client 0x18080cf60 (murky CalculateShootPosition, 12-06 build): the server's shoot position check (strings "calculated shoot
// time [ #%d + %.3f ] does not match time from cmd", "Shoot pos for player %s does not match"). (out, pawn, time, cmd pos, cmd
// time): time + ~1 tick looked up in the weapon services' 32 entry shoot position history (+0xe8, lerp of the bracketing pair),
// miss -> services vt[32] current eye. cmd pos / time only feed those dev logs: null skips them.
struct ShootTime { int32_t Tick; float Fraction; };
using CalculateShootPosition_t = Vector3D*(__fastcall*)(Vector3D*, C_CSPlayerPawn*, const ShootTime*, const Vector3D*, const ShootTime*);

static bool SehCalculateShootPosition(CalculateShootPosition_t calculate, Vector3D* out, C_CSPlayerPawn* pawn, const ShootTime* time)
{
	__try
	{
		calculate(out, pawn, time, nullptr, nullptr);
		return true;
	}
	__except (EXCEPTION_EXECUTE_HANDLER)
	{
		return false;
	}
}

namespace {
// the server entity with this client entity's index (indices are the same on both sides), its scene node and movement services
bool ServerPawn(const ServerOffsets& o, void* clientPawn, uintptr_t& entity, uintptr_t& node, uintptr_t& services)
{
	const int index = EntitySystem::GetEntityIndex(static_cast<C_BaseEntity*>(clientPawn));
	if (index < 0 || index > 0x7ffe)
		return false;
	uintptr_t es = 0, chunk = 0, body = 0;
	uint32_t handle = 0;
	if (!ServerCopy(o.Global, &es, 8) || !es || !ServerCopy(es + 0x10 + static_cast<uintptr_t>(index >> 9) * 8, &chunk, 8) || !chunk)
		return false;
	const uintptr_t identity = chunk + static_cast<uintptr_t>(index & 0x1ff) * 0x70;
	if (!ServerCopy(identity + 0x10, &handle, 4) || static_cast<int>(handle & 0x7fff) != index || !ServerCopy(identity, &entity, 8) || !entity)
		return false;
	return ServerCopy(entity + o.Body, &body, 8) && body && ServerCopy(body + o.SceneNode, &node, 8) && node &&
		ServerCopy(entity + o.Services, &services, 8) && services;
}

struct DiffField
{
	const char* Name;
	uint32_t Client, Server, Size;
	bool Pawn;
};

// fields one class declares on the server, sized by the next field's offset; 8-byte fields (pointers) skipped, structs past
// 16 bytes compared after their first 8 (vtable)
void AddDiffFields(std::vector<DiffField>& out, CSchemaSystemTypeScope* scope, const char* clientClass, const char* serverClass, bool pawn,
	const std::vector<const char*>& only)
{
	for (int i = 0; i < scope->uNumDeclaredClasses; ++i)
	{
		CSchemaDeclaredClass* declared = scope->pDeclaredClasses[i].pDeclaredClass;
		CSchemaClassBinding* binding = declared ? declared->pClass : nullptr;
		if (!binding || !binding->szName || !binding->pFields || std::strcmp(binding->szName, serverClass))
			continue;
		for (int f = 0; f < binding->uNumFields; ++f)
		{
			const CSchemaField& field = binding->pFields[f];
			if (!field.szName || (!only.empty() && std::none_of(only.begin(), only.end(), [&](const char* n) { return !std::strcmp(n, field.szName); })))
				continue;
			uint32_t end = binding->uSize;
			for (int g = 0; g < binding->uNumFields; ++g)
				if (binding->pFields[g].uOffset > field.uOffset && binding->pFields[g].uOffset < end)
					end = binding->pFields[g].uOffset;
			const uint32_t size = end > field.uOffset ? (std::min)(end - field.uOffset, 0x40u) : 0;
			const uint32_t client = SchemaManager::FindOffsetIn(clientClass, field.szName);
			if (size && size != 8 && client)
				out.push_back({ field.szName, client, field.uOffset, size, pawn });
		}
		return;
	}
}
}

int Prediction::ServerDiff(void* clientPawn, uint32_t& serverCommand, char* out, size_t size)
{
	out[0] = 0;
	const ServerOffsets& o = Server();
	uintptr_t entity = 0, node = 0, services = 0;
	if (!o.Ok || !clientPawn || !ServerPawn(o, clientPawn, entity, node, services) || !ServerCopy(services + o.LastCommand, &serverCommand, 4))
		return -1;
	static std::vector<DiffField> fields;
	static CSchemaSystemTypeScope* built = nullptr;
	if (built != o.Scope)
	{
		built = o.Scope;
		fields.clear();
		AddDiffFields(fields, o.Scope, "CCSPlayer_MovementServices", "CCSPlayer_MovementServices", false, {});
		AddDiffFields(fields, o.Scope, "CPlayer_MovementServices_Humanoid", "CPlayer_MovementServices_Humanoid", false, {});
		AddDiffFields(fields, o.Scope, "CPlayer_MovementServices", "CPlayer_MovementServices", false, {});
		AddDiffFields(fields, o.Scope, "C_BaseEntity", "CBaseEntity", true,
			{ "m_hGroundEntity", "m_MoveType", "m_nActualMoveType", "m_flGravityScale", "m_flWaterLevel", "m_fFlags", "m_flFriction", "m_vecBaseVelocity", "m_vecAbsVelocity" });
		MESSAGE_INFO("[prediction] server diff: %d fields compared", static_cast<int>(fields.size()));
	}
	const uintptr_t clientServices = *reinterpret_cast<uintptr_t*>(reinterpret_cast<uintptr_t>(clientPawn) + SchemaManager::FindOffsetIn("C_BasePlayerPawn", "m_pMovementServices"));
	if (!clientServices)
		return -1;
	int count = 0;
	size_t used = 0;
	for (const DiffField& field : fields)
	{
		uint8_t c[0x40], s[0x40];
		const uintptr_t clientBase = field.Pawn ? reinterpret_cast<uintptr_t>(clientPawn) : clientServices;
		const uintptr_t serverBase = field.Pawn ? entity : services;
		if (!ServerCopy(clientBase + field.Client, c, field.Size) || !ServerCopy(serverBase + field.Server, s, field.Size))
			continue;
		const uint32_t skip = field.Size > 16 ? 8 : 0;
		if (!std::memcmp(c + skip, s + skip, field.Size - skip))
			continue;
		++count;
		if (used + 200 >= size)
			continue;
		int n = snprintf(out + used, size - used, " %s", field.Name);
		if (n > 0) used += n;
		if (field.Size == 4)
		{
			float cf, sf;
			std::memcpy(&cf, c, 4);
			std::memcpy(&sf, s, 4);
			uint32_t ci, si;
			std::memcpy(&ci, c, 4);
			std::memcpy(&si, s, 4);
			n = snprintf(out + used, size - used, " client %g/%d server %g/%d;", cf, static_cast<int>(ci), sf, static_cast<int>(si));
		}
		else
		{
			n = snprintf(out + used, size - used, " (%u bytes) client", field.Size);
			if (n > 0) used += n;
			for (uint32_t k = skip; k < field.Size && k < skip + 24 && used + 8 < size; ++k) { n = snprintf(out + used, size - used, "%02x", c[k]); if (n > 0) used += n; }
			n = snprintf(out + used, size - used, " server");
			if (n > 0) used += n;
			for (uint32_t k = skip; k < field.Size && k < skip + 24 && used + 8 < size; ++k) { n = snprintf(out + used, size - used, "%02x", s[k]); if (n > 0) used += n; }
			n = snprintf(out + used, size - used, ";");
		}
		if (n > 0) used += n;
	}
	return count;
}

bool Prediction::ServerPlayerOf(void* clientPawn, uint32_t& command, uint32_t (&words)[12])
{
	const ServerOffsets& o = Server();
	if (!o.Ok || !clientPawn)
		return false;
	uintptr_t entity = 0, node = 0, services = 0;
	uint32_t before = 0, after = 0;
	if (!ServerPawn(o, clientPawn, entity, node, services))
		return false;
	// the server may run on another thread: a cmd run between the reads tears the row
	if (!ServerCopy(services + o.LastCommand, &before, 4) ||
		!ServerCopy(node + o.AbsOrigin, words, 12) || !ServerCopy(entity + o.AbsVelocity, words + 3, 12) ||
		!ServerCopy(entity + o.BaseVelocity, words + 6, 12) || !ServerCopy(services + o.Remainder, words + 9, 4) ||
		!ServerCopy(services + o.DuckAmount, words + 10, 4) || !ServerCopy(entity + o.Flags, words + 11, 4) ||
		!ServerCopy(services + o.LastCommand, &after, 4) || before != after || !before)
		return false;
	command = before;
	return true;
}

// Listen server: z is rounded to 1/64 with the rest in m_flAccumulatedJumpError, set at the jump (client 0x1808c4287 /
// 0x1808e86b0: rest = z - round64(z)). 12-10 log8: client and server rest differ by a constant per air phase, origins equal,
// so a catch on a rounding edge holds on one side and falls on the other. Writing the server's into the client lost:
// CPrediction::Update restores the client's own copy before the engine predicts (log 12-10 09:10: trial == server, engine
// prediction fell). The server keeps what it is given, so it takes the client's rest at the end of cmd - 1.
void Prediction::SyncJumpError(const CUserCmd* pCmd)
{
	C_CSPlayerPawn* const pawn = Globals::LocalPlayerPawn;
	const ServerOffsets& o = Server();
	uint32_t command = 0, words[12];
	uintptr_t entity = 0, node = 0, services = 0;
	if (!pawn || !pCmd || !Prediction::ServerPlayerOf(pawn, command, words) || !ServerPawn(o, pawn, entity, node, services))
		return;
	++JumpErrorRows;
	if (command + 1 != pCmd->CommandNumber)
	{
		++JumpErrorBehind;
		return;
	}
	static const uint32_t servicesOffset = SchemaManager::FindOffsetIn("C_BasePlayerPawn", "m_pMovementServices");
	static const uint32_t errorOffset = SchemaManager::FindOffsetIn("CCSPlayer_MovementServices", "m_flAccumulatedJumpError");
	const uintptr_t clientServices = servicesOffset ? *reinterpret_cast<uintptr_t*>(reinterpret_cast<uintptr_t>(pawn) + servicesOffset) : 0;
	if (!clientServices || !errorOffset)
		return;
	const float client = *reinterpret_cast<float*>(clientServices + errorOffset);
	float server;
	std::memcpy(&server, &words[9], 4);
	const bool error = std::isfinite(client) && std::memcmp(&client, &server, 4) != 0 && ServerWrite(services + o.Remainder, &client, 4);

	// 12-10 log16: a hold keeps x (vx 0), the client's x = the net-quantized origin, the server's exact one 2-30 ulps off across
	// the wall; holds off that grid (gap 0.0272) fell on the server after 1-3 cmds. Rounding-size gaps only, never a correction.
	static const uint32_t velocityOffset = SchemaManager::FindOffsetIn("C_BaseEntity", "m_vecAbsVelocity");
	float origin[3], velocity[3], serverOrigin[3], serverVelocity[3];
	float originOff = 0.f, velocityOff = 0.f;
	bool finite = velocityOffset && RunCommandTrial::PredictedOrigin(pawn, origin);
	if (finite)
	{
		std::memcpy(velocity, reinterpret_cast<const uint8_t*>(pawn) + velocityOffset, 12);
		std::memcpy(serverOrigin, words, 12);
		std::memcpy(serverVelocity, words + 3, 12);
		for (int k = 0; k < 3; ++k)
		{
			finite = finite && std::isfinite(origin[k]) && std::isfinite(velocity[k]);
			originOff = (std::max)(originOff, std::fabs(origin[k] - serverOrigin[k]));
			velocityOff = (std::max)(velocityOff, std::fabs(velocity[k] - serverVelocity[k]));
		}
	}
	const bool moved = finite && originOff <= 1.f / 256.f && velocityOff <= 0.01f &&
		(std::memcmp(origin, serverOrigin, 12) || std::memcmp(velocity, serverVelocity, 12)) &&
		ServerWrite(node + o.AbsOrigin, origin, 12) && ServerWrite(entity + o.AbsVelocity, velocity, 12);

	uint32_t after = 0;
	if (!ServerCopy(services + o.LastCommand, &after, 4) || after != command)
		return;
	if (error)
	{
		++JumpErrorSynced;
		JumpErrorMaxOff = (std::max)(JumpErrorMaxOff, std::fabs(client - server));
	}
	if (moved)
	{
		++OriginSynced;
		OriginMaxOff = (std::max)(OriginMaxOff, originOff);
		VelocityMaxOff = (std::max)(VelocityMaxOff, velocityOff);
	}
}

Vector3D Prediction::ShootPosition(CUserCmd* pCmd)
{
	C_CSPlayerPawn* const pawn = Globals::LocalPlayerPawn;
	if (!pawn || !pawn->GetSceneNode())
		return {};
	const Vector3D drawn = pawn->GetEyePosition();
	if (!pCmd)
		return drawn;

	static const auto calculate = reinterpret_cast<CalculateShootPosition_t>(Utils::Memory::SignatureScan("client.dll", "48 89 5C 24 ? 48 89 6C 24 ? 56 57 41 56 48 83 EC 60 44 8B 92 ? ? ? ?"));
	static bool told = false;
	if (!calculate && !told)
	{
		told = true;
		MESSAGE_ERROR("[prediction] CalculateShootPosition sig missing: aimbot eye = drawn eye");
	}

	++ShootCalls;
	// the shot's frame: the entry the attack started in, else the newest one (the view the aimbot just aimed with)
	const auto& history = pCmd->CSGOUserCmd.InputHistoryEntry;
	const int count = history.pRep ? history.nCurrentSize : 0;
	const int start = pCmd->CSGOUserCmd.Attack1StartHistoryIndex;
	const CSGOInputHistoryEntryPB* entry = count > 0 ? history.pRep->tElements[(start >= 0 && start < count) ? start : count - 1] : nullptr;
	if (!calculate || !entry || entry->PlayerTickCount <= 0)
	{
		++ShootMisses;
		return drawn;
	}

	const ShootTime time{ entry->PlayerTickCount, entry->PlayerTickFraction };
	Vector3D out = drawn;
	if (!SehCalculateShootPosition(calculate, &out, pawn, &time))
	{
		++ShootMisses;
		return drawn;
	}

	// a lookup that lands far off is a wrong time or layout: keep the drawn eye
	const float diff = (out - drawn).Length();
	if (!std::isfinite(diff) || diff > 64.f)
	{
		++ShootMisses;
		return drawn;
	}
	MaxShootDiff = (std::max)(MaxShootDiff, diff);
	return out;
}

namespace
{
	// engine2 CNetworkGameClient (1.42.0.1 vtable 0x1805d0770; the NetworkGameClientWrapper hook is its [81]):
	//   [9]  the last cmd the server executed (this + 0x2c3578, every snapshot's last_cmd_number_executed)
	//   [10] that cmd ran as a server substitute: executed, never received (0x1800694f0 flags (last received, last executed]
	//        in a 256 ring at this + 0x2c35a8). client.dll PostNetworkDataReceived asks [10] per acked cmd: "Cmd %d likely
	//        server substitute".
	// The server queues one cmd per tick (cq_enable). An empty queue makes it copy the last cmd it got minus subtick moves, key
	// presses and weapon switch (server.dll 0x180ecc420 -> 0x180b4eb70 mode 0); the real cmd then runs late at frametime 0
	// (0x180c79cc0, sv_late_commands_allowed). Whatever a trick wrote into that cmd's subtick steps never happens on the server.
	void* NetClient()
	{
		static void* checked = nullptr;
		static bool usable = false;
		void* const client = NetworkGameClientWrapper::pNetworkGameClientWrapper;
		if (!client)
			return nullptr;
		if (client != checked)
		{
			checked = client;
			void** const vtable = *static_cast<void***>(client);
			const uint8_t* const last = static_cast<const uint8_t*>(vtable[9]);
			const uint8_t* const substituted = static_cast<const uint8_t*>(vtable[10]);
			// [9] mov eax, [rcx + X]; ret   [10] test edx, edx; jle; cmp edx, [rcx + X] (the same X)
			usable = last[0] == 0x8B && last[1] == 0x81 && last[6] == 0xC3 && substituted[0] == 0x85 && substituted[1] == 0xD2 &&
				substituted[2] == 0x7E && substituted[4] == 0x3B && substituted[5] == 0x91 && !std::memcmp(last + 2, substituted + 6, 4);
			MESSAGE_INFO("[prediction] server substitute check %s", usable ? "ready" : "off: CNetworkGameClient [9] / [10] bytes differ (game update)");
		}
		return usable ? client : nullptr;
	}

	int LastExecuted(void* client)
	{
		return reinterpret_cast<int(__fastcall*)(void*)>((*static_cast<void***>(client))[9])(client);
	}

	bool Substituted(void* client, int command)
	{
		return reinterpret_cast<bool(__fastcall*)(void*, int)>((*static_cast<void***>(client))[10])(client, command);
	}

	// engine2 cl_tickpacket_desired_queuelength (float 0..5, default 0, not archived; cl_net_buffer_ticks writes it too). Every
	// send (0x1800611a0 / 0x180062f90) turns max(it, sv_cq_min_queue) ticks + cl_tickpacket_recvmargin_desired (5 ms) into the
	// cl_cq_min_queue userinfo and paces cmds to arrive that early; the server then keeps that many queued (server.dll 0x180b62520
	// clamps 0..2). At 0 any cmd more than 5 ms late finds the queue empty and gets substituted. Past queue 2 the margin itself
	// grows (net_queue.h MarginMs): the clock aims the earliest arrival at it, the server keeps up to 150 ms queued.
	struct NetVar
	{
		const char* Name;
		CConVar* Var = nullptr;
		bool Looked = false;
		net_queue::Hold Held;
	};

	struct NetState
	{
		NetVar Queue{ "cl_tickpacket_desired_queuelength" };
		NetVar Margin{ "cl_tickpacket_recvmargin_desired" };
		net_queue::Auto Auto;
		ULONGLONG RateStart = 0;
		int RateCount = 0, CmdRate = 64; // cmds/s over the last window, log only
		ULONGLONG MadeMs[256] = {};      // cmd & 0xff: when it was made
		uint32_t LocalSubstituteCount = 0;
		int LastChecked = 0;
		uint32_t Current = 0;
		uint64_t TrialsSeen = 0;
		uint8_t TrialCmd[256] = {}; // cmd & 0xff: a movement trial ran for it
		float WorkMs[256] = {};     // cmd & 0xff: our CreateMove time over its passes
		uint32_t Acked = 0, SubstituteCount = 0, TrialSubstituteCount = 0, SlowCount = 0, SlowSubstituteCount = 0;
		float MaxWorkMs = 0.f;
		ULONGLONG LastLog = 0;
	} netState;

	float GetNumber(const CConVar* var)
	{
		switch (var->nType)
		{
		case 3: return static_cast<float>(var->value.i32);
		case 4: return static_cast<float>(var->value.u32);
		case 8: return static_cast<float>(var->value.db);
		default: return var->value.fl;
		}
	}

	void SetNumber(CConVar* var, float value)
	{
		switch (var->nType)
		{
		case 3: var->value.i32 = static_cast<int>(std::lround(value)); break;
		case 4: var->value.u32 = static_cast<uint32_t>(std::lround((std::max)(value, 0.f))); break;
		case 8: var->value.db = value; break;
		default: var->value.fl = value; break;
		}
	}

	CConVar* FindNetVar(NetVar& v)
	{
		if (!v.Looked)
		{
			v.Looked = true;
			v.Var = Interfaces::pConVar ? Interfaces::pConVar->GetConVar(v.Name) : nullptr;
			const uint32_t type = v.Var ? v.Var->nType : 0xffffffffu;
			if (v.Var && !net_queue::NumberType(type))
				v.Var = nullptr;
			if (!v.Var)
			{
				MESSAGE_ERROR("[prediction] %s missing or not a number (type %d): high ping buffer part off", v.Name, static_cast<int>(type));
			}
			else
			{
				MESSAGE_INFO("[prediction] %s found, type %u, value %.0f", v.Name, type, GetNumber(v.Var));
			}
		}
		return v.Var;
	}

	void Release(NetVar& v, const char* why)
	{
		if (!v.Held.Applied || !v.Var)
			return;
		if (&v == &netState.Queue)
		{
			// the game sets the queue from cl_net_buffer_ticks (client 0x18105be80); a change to exactly our value is invisible to Take
			static CConVar* const buffer = Interfaces::pConVar ? Interfaces::pConVar->GetConVar("cl_net_buffer_ticks") : nullptr;
			if (buffer && buffer->nType == 3) // 3 = int32
				v.Held.User = static_cast<float>(buffer->value.i32);
		}
		SetNumber(v.Var, net_queue::Release(v.Held, GetNumber(v.Var)));
		MESSAGE_INFO("[prediction] %s back to %.0f (%s)", v.Name, GetNumber(v.Var), why);
	}

	void Hold(NetVar& v, float target, int ping, bool substituted)
	{
		if (!FindNetVar(v))
			return;
		const float value = GetNumber(v.Var);
		const float want = net_queue::Take(v.Held, value, target);
		if (value != want)
		{
			MESSAGE_INFO("[prediction] %s %.0f -> %.0f (auto %d, ping %d ms%s)", v.Name, value, want, netState.Auto.Level, ping, substituted ? ", the server substituted our cmds" : "");
			SetNumber(v.Var, want);
		}
	}

	void QueueRestore(const char* why)
	{
		Release(netState.Queue, why);
		Release(netState.Margin, why);
	}

	void QueueApply(int level, int ping, bool substituted)
	{
		Hold(netState.Queue, static_cast<float>(net_queue::QueueTicks(level)), ping, substituted);
		if (level > 2)
			Hold(netState.Margin, net_queue::MarginMs(level), ping, substituted);
		else
			Release(netState.Margin, "auto: queue alone holds");
	}
}

// a cmd that took this long here may go out after the server's queue ran dry
constexpr float SLOW_CMD_MS = 8.f;

void Prediction::NetTick(CUserCmd* pCmd, double workMs)
{
	if (!pCmd)
		return;

	// trials run before this in the same CreateMove pass: they belong to this cmd
	const uint32_t command = pCmd->CommandNumber;
	const ULONGLONG now = GetTickCount64();
	if (command != netState.Current)
	{
		netState.Current = command;
		++netState.RateCount;
		netState.MadeMs[command & 0xff] = now;
		netState.TrialCmd[command & 0xff] = 0;
		netState.WorkMs[command & 0xff] = 0.f;
	}
	float& work = netState.WorkMs[command & 0xff];
	const bool wasSlow = work > SLOW_CMD_MS;
	work += static_cast<float>(workMs);
	netState.SlowCount += !wasSlow && work > SLOW_CMD_MS;
	netState.MaxWorkMs = (std::max)(netState.MaxWorkMs, work);
	if (const uint64_t trials = RunCommandTrial::Trials(); trials != netState.TrialsSeen)
	{
		netState.TrialsSeen = trials;
		netState.TrialCmd[command & 0xff] = 1;
	}

	bool substituted = false;
	if (void* const client = NetClient())
	{
		const int executed = LastExecuted(client);
		for (int number = net_queue::FirstUnchecked(netState.LastChecked, executed); number <= executed; ++number)
		{
			++netState.Acked;
			if (Substituted(client, number))
			{
				++netState.SubstituteCount;
				netState.TrialSubstituteCount += netState.TrialCmd[number & 0xff];
				netState.SlowSubstituteCount += netState.WorkMs[number & 0xff] > SLOW_CMD_MS;
				if (net_queue::CmdPaceOk(netState.MadeMs[number & 0xff], netState.MadeMs[(number - 8) & 0xff]))
					substituted = true;
				else
					++netState.LocalSubstituteCount;
				if (number == static_cast<int>(HopCommand) || number == static_cast<int>(HopRepressCommand))
					MESSAGE_INFO("[prediction] hop: cmd %d (%s) ran as a server substitute, its presses never happened there%s", number,
						number == static_cast<int>(HopCommand) ? "the hop press" : "the press again", number == static_cast<int>(HopCommand) && HopRepressCommand == HopCommand + 1 ?
						" -> the next cmd pressed again" : number == static_cast<int>(HopCommand) ? " -> NO press again (missed hop)" : "");
			}
		}
		netState.LastChecked = executed;
	}

	int ping = 0;
	static const uint32_t pingOffset = SchemaManager::FindOffsetIn("CCSPlayerController", "m_iPing");
	if (Globals::LocalPlayerController && pingOffset)
		ping = *reinterpret_cast<const int*>(reinterpret_cast<uintptr_t>(Globals::LocalPlayerController) + pingOffset);

	// ping 0 = listen server, or the scoreboard not filled in yet: keep what holds
	if (now - netState.RateStart >= 1000)
	{
		netState.CmdRate = static_cast<int>(netState.RateCount * 1000ull / (now - netState.RateStart));
		netState.RateCount = 0;
		netState.RateStart = now;
	}
	if (g_ctx.m_unloading || !GET_VARIABLE(g_variables.m_mv_net_buffer, bool))
	{
		// auto level + quiet window kept: they describe the connection, not the switch (19:21:57 off/on restarted at 0)
		QueueRestore(g_ctx.m_unloading ? "eject" : "high ping buffer off");
	}
	else if (ping > 0)
	{
		if (const int level = net_queue::Step(netState.Auto, static_cast<double>(now) / 1000.0, ping, substituted); level > 0)
			QueueApply(level, ping, substituted);
		else
			QueueRestore("auto: low ping, no substitutes for a minute");
	}

	if (now - netState.LastLog < 3000)
		return;
	netState.LastLog = now;
	static CConVar* const asked = Interfaces::pConVar ? Interfaces::pConVar->GetConVar("cl_cq_min_queue") : nullptr;
	MESSAGE_INFO("[prediction] net: ping %d ms, cmd queue %.0f, recv margin %.0f ms (auto %d, server told %d), %d cmds/s | %u of %u acked cmds ran as server substitutes (%u had trials, %u made too slow here: ignored) | %u corrections of %u cmds checked (max %.3f u, %.2f u/s) | jump error to the server %u of %u rows (%u behind), max off %.5f, origin/velocity %u, max off %.6f u %.5f u/s | shoot pos %u calls, %u drawn eye fallbacks, max %.3f u off drawn | our cmd time max %.1f ms, %u cmds over %.0f ms (%u of the substitutes)",
		ping, FindNetVar(netState.Queue) ? GetNumber(netState.Queue.Var) : -1.f, FindNetVar(netState.Margin) ? GetNumber(netState.Margin.Var) : -1.f,
		netState.Auto.Level, asked ? asked->value.i32 : -1, netState.CmdRate, netState.SubstituteCount, netState.Acked,
		netState.TrialSubstituteCount, netState.LocalSubstituteCount, Corrections, Checked, MaxCorrection, MaxVelocityCorrection, JumpErrorSynced, JumpErrorRows, JumpErrorBehind, JumpErrorMaxOff, OriginSynced, OriginMaxOff, VelocityMaxOff, ShootCalls, ShootMisses, MaxShootDiff,
		netState.MaxWorkMs, netState.SlowCount, SLOW_CMD_MS, netState.SlowSubstituteCount);
	netState.Acked = netState.SubstituteCount = netState.TrialSubstituteCount = netState.LocalSubstituteCount = netState.SlowCount = netState.SlowSubstituteCount = 0;
	netState.MaxWorkMs = 0.f;
	Corrections = Checked = ShootCalls = ShootMisses = 0;
	JumpErrorRows = JumpErrorBehind = JumpErrorSynced = OriginSynced = 0;
	JumpErrorMaxOff = OriginMaxOff = VelocityMaxOff = 0.f;
	MaxCorrection = MaxVelocityCorrection = MaxShootDiff = 0.f;
}

void Prediction::NetRestore()
{
	QueueRestore(g_ctx.m_unloading ? "eject" : "level shutdown");
	// the auto level stays, and gets its quiet window again: a reconnect from 0 went 1 -> 2 and 134 of 381 cmds ran as
	// substitutes on the way (19:04:48 log)
	netState.Auto.LastTrouble = static_cast<double>(GetTickCount64()) / 1000.0;
	netState.LastChecked = 0;
	PostNodeValid = false;
}
