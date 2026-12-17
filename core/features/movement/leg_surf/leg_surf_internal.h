#pragma once

#include "../shared/feature_api.h"
#include "../shared/trick_plan.h"
#include "../shared/air_model.h"
#include "../shared/physics_mesh.h"

#include <array>
#include <functional>
#include <vector>

#define LEG_SURF_HAS_ACCEL_ASSIST

namespace LegSurf
{
	constexpr float TICK = 1.f / 64.f;
	constexpr float HOLD_GAP = 0.02734375f;
	constexpr float BAND = 0.03125f;
	constexpr float RISE_VZ = 9.5f;
	// client 0xb00bd0: a ducked step's wish and max speed scale by (amount * 0.34 + 1) - amount, amount 1, in the air too
	constexpr float DUCK_WISH = (1.f * 0.34f + 1.f) - 1.f;

	struct Switches
	{
		bool Leg = false;
		bool Head = false;
		bool Bounce = false;     // Leg Bounce (sw[2])
		bool HeadBounce = false; // Head Bounce (sw[3])
		bool SurfGlue = false;   // sw[4]: brake to a stop on a line and hang there; the surf path then runs leg | head
		bool DuckPose = false;
		bool Accel = false;
		bool Quick = false;      // tb bind: the assist brakes straight off the wall and may lose speed for a catch
		float AssistFov = 0.f;
		int MaxTicks = 0;

		bool AnyBounce() const { return Bounce || HeadBounce; }
	};

	// player state the clone moves (MoveState)
	struct Body
	{
		AirModel::Player P;
		bool Ok = true;
		bool Walk = true;
		int Tick = 0;
		uint64_t Held = 0;
		float FwdNow = 0.f, LeftNow = 0.f;
		float ViewYaw = 0.f;
	};

	// what the game cuts an air tick at on its own, on top of the cmd's steps (client 0x1808e5380 / 0x1808e5180), and the jump its
	// vz is taken from (0x1808e4b60). As the live cmd starts; ticks as m_nLastLandedTick counts them
	struct GameTimes
	{
		bool Valid = false;                  // the fields found
		bool Modern = false;                 // sv_legacy_jump 0: the landing's cuts
		int LandTick = 0, JumpTick = 0, LiveTick = 0;
		float LandFrac = 0.f, LandVz = 0.f, Window = 0.f;
		float JumpFrac = 0.f, JumpVz = 0.f;
		float StashWhen = 0.f;               // jump + 0.1 s, game time
		float FrictionFrac = 0.f;            // live tick only, 0 = none
		int Shift = 0;                       // Body::Tick + this = the game's count
	};

	struct World
	{
		AirModel::Rules Rules;
		GameTimes Times;
		float HullHalf = 16.f;
		float AccelMult = 1.f;
		bool Quantize = false;
		std::array<float, 3> QLow{}, QHigh{};
		std::array<double, 3> QScale{}, QInv{};
		std::array<uint8_t, 3> QBits{}, QFlags{};
		double SimCost = 0.0;
	};

	// one tick of input: 1 = whole tick one yaw, 2 = cut at N/64, 3 = commit coast; Count > 0 = pieces
	struct Plan
	{
		int Type = 1;
		int N = 0;
		bool Fwd0 = false, Fwd1 = false;
		float Yaw0 = 0.f, Yaw1 = 0.f;
		float Extra[2] = {};
		int Count = 0;
		uint8_t Cut[16] = {};
		float Yaw[16] = {};
		int8_t Fwd[16] = {};
		bool Duck = false;
	};

	struct TickRec
	{
		bool Ok = false;
		bool Ended = false;
		Vector3D Origin;
		float Vx = 0.f, Vy = 0.f, Vz = 0.f;
		float Aux = 0.f;
	};

	struct Line
	{
		float ZMin = 0.f, ZMax = 0.f;
		float HeadClear = 0.f, LegClear = 0.f, FaceBelow = 0.f;
		float TLo = 0.f, ZLo = 0.f, THi = 0.f, ZHi = 0.f;
	};

	// acquire output (0x2d8 situation)
	struct Sit
	{
		const Body* S = nullptr;
		const Body* Base = nullptr;
		int Tick = 0;
		bool LegFlag = false, HeadFlag = false;
		bool Rising = false;
		bool Hit = false;
		float Nx = 0.f, Ny = 0.f;
		float Gap = 0.f;
		bool MeshPlane = false, GroundFound = false;
		float GroundZ = 0.f, MinGap = 0.f;
		bool HasLeg = false, HasHead = false, NonMesh = false;
		bool SlopeTop = false;               // falling: an edge on the face within 6 ticks of the feet has a slope behind it, no floor
		float LegZ = 0.f, HeadZ = 0.f;
		Line Head[8]; int HeadCount = 0;
		Line Leg[8]; int LegCount = 0;
		Vector3D Pred;
		float Dz = 0.f, Vz0 = 0.f;
		float Speed2D = 0.f, VAlong = 0.f, VInto = 0.f;
		bool SlideOk = true;
		float SlideYaw = 0.f, Side = 1.f;
		float VMax = 30.f, AccelTick = 0.f;
		float HalfUlpN = 0.f, TolF = 0.f, Support = 16.f;
		float VRef = 0.f;

		float GapAt(float x, float y) const { return Gap + Nx * (x - S->P.Origin.x) + (y - S->P.Origin.y) * Ny; }
		float T(float x, float y) const { return -Ny * x + Nx * y; }
	};

	struct Score
	{
		bool Bad = false;
		double Value = 0.0;
		bool Indirect = false;
		float Speed = 0.f;
		bool Inconclusive = false;
	};

	struct Cand
	{
		Plan P;
		TickRec R;
		bool Head = false;
	};

	enum class Kind : int { None = 0, Surf = 1, Approach = 3, Bounce = 4, SurfGlue = 5, Assist = 6 };

	struct Result
	{
		Kind Type = Kind::None;
		Plan P;
		TickRec Pred;
		bool Head = false;
		bool Duck = false;
		bool LineValid = false;
		float Nx = 0.f, Ny = 0.f, Gap = 0.f;
		int Work = 0;
		const char* Why = "";
		bool Parked = false;
		float ParkedVx = 0.f, ParkedVy = 0.f;
	};

	// deviation: a cmd's search ends at this AirModel::Clock ms (0 = none); the work budgets alone let one cmd take 25 ms live
	inline double SearchUntilMs = 0.0;
	inline bool PastSearchTime() { return SearchUntilMs > 0.0 && AirModel::Clock() > SearchUntilMs; }

	struct Budget
	{
		int Limit[2] = { 2000, 3000 };
		int Used[2] = {};
		int Pool = 0;
		// the deadline sets Stop: loops that skip only on Used >= Limit (Scheduler) end on Stop, else they spin (12-14 freeze)
		mutable bool Stop = false;
		bool Out() const
		{
			if (!Stop && PastSearchTime())
				Stop = true;
			return Stop || Used[Pool] >= Limit[Pool];
		}
	};

	using Emit = std::function<bool(const Cand&)>;

	// world.cpp
	bool BuildWorld(uintptr_t pawn, uintptr_t services, World& out);
	bool BodyFromPre(const MovementInternal::PreState& pre, int tick, Body& out);
	// the services as they are now; tick = the controller's tick base of the cmd they start
	void ReadGameTimes(uintptr_t services, int tick, GameTimes& out);
	bool TraceHull(const World& w, const Vector3D& from, const Vector3D& to, const Vector3D& mins, const Vector3D& maxs, CGameTrace& tr);
	bool QueryTris(const World& w, const Vector3D& lo, const Vector3D& hi, std::vector<std::array<Vector3D, 3>>& tris, bool& nonMesh);
	float Norm180(float yaw);
	// per-cmd cost of QueryTris (reset by the entry)
	extern double QueryMs;
	extern int Queries;
	// QueryTris takes the meshes of a box probed this cmd within 12 u: the live bounce search only (surf rows move by noise with it)
	extern bool QueryNear;

	// sim.cpp (481a60 / 4934b0 / 96070 / 96330 / 487020)
	// plans that share their first piece (a coast to the cut): the state after it, run once
	struct FirstPiece
	{
		bool Valid = false;
		AirModel::Player P;
		int Cuts = 0;
	};
	// coastVz: a tick that ends with this vz touched nothing the caller asks for, its last ground check is left out (Ended may be false then)
	TickRec SimPlan(const World& w, const Body& start, const Plan& p, Body* end = nullptr, std::vector<Vector3D>* pieces = nullptr, const float* coastVz = nullptr,
		FirstPiece* first = nullptr);
	// the velocity as a tick starts with it: the network lattice per axis (SetupMove, every tick; Mori StartVelocity 0xaff7c0)
	Vector3D NetVelocity(const World& w, Vector3D v);
	// the game's own cuts of a tick that starts like this, ascending, inside (0, 1)
	int GameCuts(const World& w, int tick, const AirModel::Player& p, float out[6]);
	// the plan's pieces of positive length: end (fraction of the tick), yaw, forward
	int Pieces(const Plan& p, float end[16], float yaw[16], bool fwd[16]);
	bool LegAccept(const Sit& s, const TickRec& r);
	bool RiseAccept(const Sit& s, const TickRec& r);
	bool IsHold(const Sit& s, const TickRec& r);

	// acquire.cpp (482610, 47bd50)
	bool Acquire(const World& w, Sit& s);

	// lean off straight into the wall (degrees, side + = the way the box slides) of a `part` tick press that moves it at `want` u/s into the
	// wall; accel = one tick's. The accel's first half goes in before the move. in / along: its speed, out = what the whole press leaves.
	// To the last bit: a line flush in the wall holds only a move a few float steps wide
	inline float LeanFor(float accel, float want, float side, float part, float& in, float& along)
	{
		const float full = accel * part;
		const auto add = [&](float a) { return (std::max)(0.f, 30.f - in * cosf(a) - side * along * sinf(a)); };
		float lo = 0.f, hi = 3.14159265f;
		for (int i = 0; i < 28; ++i)
		{
			const float a = 0.5f * (lo + hi);
			(in + (std::min)(0.5f * full, add(a)) * cosf(a) > want ? lo : hi) = a;
		}
		const float a = 0.5f * (lo + hi), gain = (std::min)(full, add(a));
		in += gain * cosf(a);
		along += side * gain * sinf(a);
		return side * a * 57.29578f;
	}

	// wish.cpp (4959d0, 4a8700, 4964b0, a7b10)
	bool WishAngle(const Sit& s, int n, double hold, double vyTarget, Plan& out, double* gapAtCut, double* endGap);
	double ThetaMax(const Sit& s, int n, double accelScale);
	// end: where the second piece's sweep ends (1, or one of the game's own cuts)
	bool SolveTwoPiece(const Sit& s, int n, double gapAtCut, double endGap, Plan& out, double end = 1.0);

	// candidates.cpp (487b50 + records 4939f0 / 4924b0)
	void Candidates(const World& w, const Sit& s, const Plan* prev, const Emit& emit, Budget& b, bool nested, double* prepass = nullptr);
	// st+0x288: on while SurfGlue() runs its candidates and its verify loop (zero-velocity results, brake twins, type 2 head arcs)
	extern bool GlueMode;

	// commit.cpp (486bf0, 49c6a0)
	bool Commit(const World& w, const Sit& s, Cand& io);
	// full-speed approach + stay-on steering in Commit; off while the surf glue bind is held (it brakes instead)
	extern bool SteerHold;
	// deviation: the wall gap a rise's approach steers to (0 = Interium's 7/256). The bounce search sets one whose crossing tick has a bounce
	extern double RiseGap;

	// solver.cpp (4a4ce0, adb80, ad870, 487170, 482060, 4823b0)
	// out is written only on true (Why on false); false also drops the next tick's seed
	bool Solve(const World& w, const Body& prim, const Body* sec, const Switches& sw, Result& out, Sit* outSit, bool probe = false);
	// the found result re-run from so's start, then a catch searched one tick on (search gate 4a6f30)
	bool GateKeep(const World& w, const Result& r, const Sit& so, const Switches& sw, int& work);
	// the kept-check rejected the tick: no seed from it
	void DropSeed();
	// assist ea30 SaveP / RestoreP: the seed + the surf glue prev (0x1b8 / 0x1b9 / 0x290..0x2af) kept, off for the nested search
	struct NestedSearch
	{
		NestedSearch();
		~NestedSearch();
		NestedSearch(const NestedSearch&) = delete;
		NestedSearch& operator=(const NestedSearch&) = delete;
		bool Valid = false, Prev = false;
		int Tick = 0;
		Plan P;
	};
	struct SolveStats
	{
		int Cands = 0, Evals = 0, Queued = 0, Skipped = 0, CatchIn = 0;
		double Score = 0.0;
		float Speed = 0.f, RefSpeed = 0.f;
	};
	extern SolveStats LastSolve;
	// the cmd's non-probe solve: its wall and leg lines (ride log only)
	struct SolveLine
	{
		bool Wall = false, Mesh = false, HasLeg = false;
		int Legs = 0;
		float LegDz = 0.f;
	};
	extern SolveLine LastLine;

	// bounce.cpp (49d440 + a2980 / a3da0 / a4b00 / a3d20)
	// dpAlt = pre-check's Use Duck Pose alternative (transition ? stable : want alt): the other pose is searched when this one has no bounce
	bool Bounce(const World& w, const Body& prim, const Body* sec, const Switches& sw, Result& out, bool dpAlt = false);
	// a25e0: true = the result's hull top is nearer a head line than its bottom is to a leg line
	bool HeadOrLeg(const Sit& s, const TickRec& r);

	// solver.cpp, Interium Air Stuck (search 0x1807c425730, dump 28392): acquire, gate, candidates in GlueMode into the 4 slowest,
	// the first whose next tick still catches wins -> out.Type = SurfGlue. Fills LastSurfGlue either way.
	bool SurfGlue(const World& w, const Body& prim, const Body* sec, bool head, Result& out);
	// search L972: a searched tick without a type 5 result
	void SurfGluePrevOff();
	struct SurfGlueStats
	{
		const char* Why = "";
		bool Rising = false, Leg = false, Head = false, Prev = false;
		bool HasLeg = false, HasHead = false;   // acquire's lines (Leg / Head = the gate's flags)
		float Gap = 0.f, Speed0 = 0.f, PickSpeed = 0.f;
		float FeetZ = 0.f, LegZ = 0.f, HeadZ = 0.f;
		int Cands = 0, Kept = 0, Tried = 0, Pick = -1, BudgetLeft = 0;
	};
	extern SurfGlueStats LastSurfGlue;
	// live tick only (null otherwise): the bounce candidate through the game's own movement, false = the game does not bounce it
	// 1 = game keeps it, 0 = game refuses, -1 = no trials left. Kept = the game's own tick is a bounce; r.Pred becomes the game's tick
	extern int (*BounceGameCheck)(Result& r);
	// candidates.cpp: set by the bounce search, rising verifies the model did not pass (contact, no bounce) land here
	extern std::vector<Cand>* RiseNearMisses;
	// look-ahead tests of the bounce: few cuts, PieceFamily only
	extern bool RiseProbe;

	// accel.cpp (498700), assist.cpp (49ea30)
	int AccelVariants(const World& w, const Sit& s, const Cand& best, Plan out[16]);
	bool Assist(const World& w, const Body& body, const Switches& sw, const Result& found, bool candsRan, Result& out);
	void AssistReject();
	extern int CandRuns;
	// leg_surf.cpp: one tick's search (rising = bounce, else leg surf), the duck twin
	const char* SearchTick(CUserCmd* cmd, const World& w, const Body& body, const Switches& sw, Result& r);
	bool DuckTwin(const World& w, const Body& body, Body& alt);
	// pixel finder: r (this tick's surf plan) catches and the ride's own keepers hold it on: a line flush in the wall, or `ticks` more
	bool RidesOn(const World& w, const Body& body, Result& r, int ticks, double until);

	// write.cpp (478fb0 / 481480 on botox steps)
	bool WritePlan(CUserCmd* cmd, const Plan& p, float viewYaw, float startForward, float startLeft);
}
