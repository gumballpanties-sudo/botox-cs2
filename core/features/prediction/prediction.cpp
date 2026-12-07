#include "../features.h"
#include "../../../valve/structs/c_user_cmd.h"
#include "../../config/variables.h"
#include "../../menu/menu_deps.h"
#include "run_command_trial.h"
#include "net_queue.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {
constexpr float kTickInterval = 1.0f / 64.0f;

int s_LastDelta = 0;
uint32_t s_LastPredictedCmd = 0;
void* s_LastPredictedClient = nullptr;
bool s_ShouldRestoreAfterMove = false;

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

// engine2 0x1800642a0 (1.42.0.1) "CNetworkGameClient::ClientSidePredict"(this, reason)
void Prediction::RunClientPrediction(PredictionStage predictionStage)
{
	typedef void(__fastcall* fnClientSidePrediction)(void*, PredictionStage);
	static auto ClientSidePrediction = (fnClientSidePrediction)(Utils::Memory::SignatureScan("engine2.dll", "40 55 41 56 48 83 EC ? 80 B9"));
	if (!ClientSidePrediction || !NetworkGameClientWrapper::pNetworkGameClientWrapper)
		return;

	ClientSidePrediction(NetworkGameClientWrapper::pNetworkGameClientWrapper, predictionStage);
}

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

void Prediction::RestoreBeforeMove(CUserCmd* pCmd)
{
	s_ShouldRestoreAfterMove = false;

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
	const PredictedState last = Post;
	Pre = Post = {};
	s_ShouldRestoreAfterMove = false;
	void* pClient = NetworkGameClientWrapper::pNetworkGameClientWrapper;
	if (!pCmd || !Globals::LocalPlayerPawn || !pClient)
		return false;

	if (AlreadyPredictedThisCmd(pCmd, pClient, s_LastDelta))
		return Pre.Valid && Post.Valid;

	// Preserve CUserCmd prediction flags (+0x8C/+0x90/+0x94, verified in client.dll 0x180BE0B66..0x180BE0B77)
	// so engine2's post-CreateMove ClientSidePredict still predicts pCmd cleanly for camera/rendering.
	auto* raw = reinterpret_cast<uint8_t*>(pCmd);
	const uint8_t savedHasBeenPredicted = raw[0x8C];
	const int32_t savedPredType = *reinterpret_cast<const int32_t*>(raw + 0x90);
	const int32_t savedCmdType = *reinterpret_cast<const int32_t*>(raw + 0x94);

	Pre = Capture(Globals::LocalPlayerPawn);

	// first pass of the next cmd: the engine's start should be where it predicted the last cmd to end. A server snapshot that
	// disagreed makes client.dll PostNetworkDataReceived (0x180be3450) drop every predicted slot and re-predict from the server
	// state (CPrediction::Update 0x180bee010 "full repredict"): that shows here.
	float node[3];
	if (RunCommandTrial::NodeOrigin(Globals::LocalPlayerPawn, node) && PostNodeValid && last.Valid && Pre.Valid && PostCommand + 1 == pCmd->CommandNumber)
	{
		// node origin only: the drawn abs origin interpolates between ticks (12-06 [camera] lines: abs walks, org holds), velocity
		// might too; a velocity-only correction moves the origin one tick later anyway
		const float distance = (Vector3D(node[0], node[1], node[2]) - PostNode).Length();
		const float speed = (Pre.Velocity - last.Velocity).Length();
		if (distance > 0.001f)
		{
			++Corrections;
			MaxCorrection = (std::max)(MaxCorrection, distance);
			MaxVelocityCorrection = (std::max)(MaxVelocityCorrection, speed);
		}
	}

	RunClientPrediction(PredictionStage::CLIENT_COMMAND_TICK);
	Post = Capture(Globals::LocalPlayerPawn);
	PostNodeValid = RunCommandTrial::NodeOrigin(Globals::LocalPlayerPawn, node);
	if (PostNodeValid)
		PostNode = Vector3D(node[0], node[1], node[2]);
	PostCommand = pCmd->CommandNumber;
	s_LastPredictedCmd = pCmd->CommandNumber;
	s_LastPredictedClient = pClient;

	raw[0x8C] = savedHasBeenPredicted;
	*reinterpret_cast<int32_t*>(raw + 0x90) = savedPredType;
	*reinterpret_cast<int32_t*>(raw + 0x94) = savedCmdType;

	s_ShouldRestoreAfterMove = (s_LastDelta > 0 && savedPredType == 2);
	return Pre.Valid && Post.Valid;
}

void Prediction::RestoreAfterMove()
{
	if (!s_ShouldRestoreAfterMove || !Globals::LocalPlayerPawn || !NetworkGameClientWrapper::pNetworkGameClientWrapper)
		return;
	s_ShouldRestoreAfterMove = false;
	RestoreEntityToSlot(s_LastDelta - 1, true);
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
	// clamps 0..2). At 0 any cmd more than 5 ms late finds the queue empty and gets substituted.
	struct NetState
	{
		CConVar* Queue = nullptr;
		bool Looked = false;
		net_queue::Hold Held;
		net_queue::Auto Auto;
		int LastChecked = 0;
		uint32_t Current = 0;
		uint64_t TrialsSeen = 0;
		uint8_t TrialCmd[256] = {}; // cmd & 0xff: a movement trial ran for it
		float WorkMs[256] = {};     // cmd & 0xff: our CreateMove time over its passes
		uint32_t Acked = 0, SubstituteCount = 0, TrialSubstituteCount = 0, SlowCount = 0, SlowSubstituteCount = 0;
		float MaxWorkMs = 0.f;
		ULONGLONG LastLog = 0;
	} netState;

	void QueueRestore(const char* why)
	{
		if (!netState.Held.Applied || !netState.Queue)
			return;
		// the game sets the queue from cl_net_buffer_ticks (client 0x18105be80); a change to exactly our value is invisible to Take
		static CConVar* const buffer = Interfaces::pConVar ? Interfaces::pConVar->GetConVar("cl_net_buffer_ticks") : nullptr;
		if (buffer && buffer->nType == 3) // 3 = int32
			netState.Held.User = static_cast<float>(buffer->value.i32);
		netState.Queue->value.fl = net_queue::Release(netState.Held, netState.Queue->value.fl);
		MESSAGE_INFO("[prediction] cmd queue back to %.0f (%s)", netState.Queue->value.fl, why);
	}

	CConVar* QueueVar()
	{
		if (!netState.Looked)
		{
			netState.Looked = true;
			netState.Queue = Interfaces::pConVar ? Interfaces::pConVar->GetConVar("cl_tickpacket_desired_queuelength") : nullptr;
			if (netState.Queue && netState.Queue->nType != 7) // 7 = float (lua_api e_cvar_type)
				netState.Queue = nullptr;
			if (!netState.Queue)
				MESSAGE_ERROR("[prediction] cl_tickpacket_desired_queuelength missing or not a float: high ping buffer off");
		}
		return netState.Queue;
	}

	void QueueApply(int ticks, int ping, bool substituted)
	{
		if (!QueueVar())
			return;

		float& value = netState.Queue->value.fl;
		const float want = net_queue::Take(netState.Held, value, static_cast<float>(ticks));
		if (value != want)
		{
			MESSAGE_INFO("[prediction] cmd queue %.0f -> %.0f ticks (ping %d ms%s)", value, want, ping, substituted ? ", the server substituted our cmds" : "");
			value = want;
		}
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
	if (command != netState.Current)
	{
		netState.Current = command;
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
				substituted = true;
			}
		}
		netState.LastChecked = executed;
	}

	int ping = 0;
	static const uint32_t pingOffset = SchemaManager::FindOffsetIn("CCSPlayerController", "m_iPing");
	if (Globals::LocalPlayerController && pingOffset)
		ping = *reinterpret_cast<const int*>(reinterpret_cast<uintptr_t>(Globals::LocalPlayerController) + pingOffset);

	// ping 0 = listen server, or the scoreboard not filled in yet: keep what holds
	const ULONGLONG now = GetTickCount64();
	if (g_ctx.m_unloading || !GET_VARIABLE(g_variables.m_mv_net_buffer, bool))
	{
		netState.Auto = {};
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
	MESSAGE_INFO("[prediction] net: ping %d ms, cmd queue %.0f (auto %d, server told %d) | %u of %u acked cmds ran as server substitutes (%u had trials) | %u corrections (max %.3f u, %.2f u/s) | shoot pos %u calls, %u drawn eye fallbacks, max %.3f u off drawn | our cmd time max %.1f ms, %u cmds over %.0f ms (%u of the substitutes)",
		ping, QueueVar() ? netState.Queue->value.fl : -1.f, netState.Auto.Level, asked ? asked->value.i32 : -1, netState.SubstituteCount, netState.Acked,
		netState.TrialSubstituteCount, Corrections, MaxCorrection, MaxVelocityCorrection, ShootCalls, ShootMisses, MaxShootDiff,
		netState.MaxWorkMs, netState.SlowCount, SLOW_CMD_MS, netState.SlowSubstituteCount);
	netState.Acked = netState.SubstituteCount = netState.TrialSubstituteCount = netState.SlowCount = netState.SlowSubstituteCount = 0;
	netState.MaxWorkMs = 0.f;
	Corrections = ShootCalls = ShootMisses = 0;
	MaxCorrection = MaxVelocityCorrection = MaxShootDiff = 0.f;
}

void Prediction::NetRestore()
{
	QueueRestore(g_ctx.m_unloading ? "eject" : "level shutdown");
	// the auto level stays, and gets its quiet minute again: a reconnect from 0 went 1 -> 2 and 134 of 381 cmds ran as
	// substitutes on the way (19:04:48 log)
	netState.Auto.LastTrouble = static_cast<double>(GetTickCount64()) / 1000.0;
	netState.LastChecked = 0;
	PostNodeValid = false;
}
