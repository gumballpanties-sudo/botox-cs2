#pragma once
#include "subtick.h"
// Ported from the pinned Andromeda Solace source; see PORT.md.
namespace mori::movement::source_move
{
// A strafe inside the command ( acceleration in a detect ) the way the auto strafe turns: the keys stay those of the move ,
// the movement yaw of every phase ( from its when to the next one , the last to the end of the command ) goes into subtick
// yaw deltas. Gravity runs once a tick and the move at every subtick step , so the detect yaw can hold the first part of
// the tick and the phases gain speed in the rest of it. Needs sv_subtick_movement_view_angles. No strafe without phases
struct MoveStrafe_t
{
	struct Key_t
	{
		float m_flWhen = 0.0f;
		float m_flYaw = 0.0f;
	};

	static constexpr int MAX_KEYS = 24;
	Key_t m_Keys[MAX_KEYS] = {};
	int m_nKeys = 0;

	auto IsActive() const -> bool { return m_nKeys > 0; }
	// Phases go in when order: one not after the last , out of [ 0 , 1 ) or past the cap is dropped
	auto Add( float flWhen , float flYaw ) -> bool
	{
		if ( m_nKeys >= MAX_KEYS || !( flWhen >= 0.0f && flWhen < 1.0f ) || ( m_nKeys > 0 && !( flWhen > m_Keys[m_nKeys - 1].m_flWhen ) ) )
			return false;

		m_Keys[m_nKeys++] = { flWhen , flYaw };
		return true;
	}
};

// The command writer of the Solace movement features ( texture bug 0x1802034a0 , pixel surf 0x1801f7880 ) with their
// perfect silent ( 0x18020fed0 ).
// Move keys: the buttons of every subtick step lose the move bits and all their deltas , one step without a button at
// when 0 first carries the analog change from the last command , the held / changed / scroll button states follow the keys.
// Perfect silent ( sv_subtick_movement_view_angles ): the command view keeps the camera yaw , the first step carries the yaw
// change as its yaw delta and a blank step closes the command at when 1 , so the movement turns and the camera does not
struct MoveWrite_t
{
	float m_flCameraYaw = 0.0f; // the view of the command as the player made it ( this call )
	float m_flYaw = 0.0f; // the yaw the movement uses
	float m_flForward = 0.0f;
	float m_flLeft = 0.0f;
	float m_flOpeningForward = 0.0f; // the move the last command ended with
	float m_flOpeningLeft = 0.0f;
	bool m_bSilent = true;
	// Texture bug: the pitch / yaw deltas of the steps cleared and a silent command without keys keeps the camera yaw as
	// it is. Pixel surf keeps the deltas and always goes through perfect silent
	bool m_bClearViewDeltas = true;
	bool m_bIdleCamera = true;
	// The keys the write owns: cleared from the steps , held from the move , their flips reported , no scroll of them. The
	// edge bug writer ( 0x1801eb8d0 ) owns duck and attack2 too ( mask 0xe1c ) and holds duck with the route
	uint64_t m_nOwnedKeys = 0x618; // IN_FORWARD | IN_BACK | IN_MOVELEFT | IN_MOVERIGHT
	uint64_t m_nHeldKeys = 0;
	// Edge bug ( 0x1801eb8d0 / 0x1801ebe80 ): without an attack in the command ( IN_ATTACK held or an attack step ) the yaw deltas
	// of the steps go , pitch stays ; with one the deltas stay and there is no perfect silent
	bool m_bAttackKeepsView = false;
	// The movement turns to every phase of the strafe ( blank steps bound them , the view of the command stays )
	MoveStrafe_t m_Strafe{};
};

// The command as the player made it: every write starts from it
struct MoveBase_t
{
	std::vector<SubtickStepData_t> m_Steps;
	uint64_t m_nButtons[3] = {};

	// What a write changes besides the steps and buttons , put back by RestoreMove ( 0x1801f8210 )
	bool m_bButtonsPb = false;
	uint64_t m_nButtonsPb[3] = {};
	std::optional<float> m_flForward;
	std::optional<float> m_flLeft;
	std::optional<int32_t> m_nMouseDx;
	std::optional<int32_t> m_nMouseDy;
	bool m_bViewAngles = false;
	float m_flViewAngles[3] = {};
};

auto CaptureMove( CUserCmd* pUserCmd ) -> MoveBase_t;
// True when the yaw went through perfect silent
auto WriteMove( CUserCmd* pUserCmd , const MoveBase_t& Base , const MoveWrite_t& Move ) -> bool;
// The command back as it was captured
auto RestoreMove( CUserCmd* pUserCmd , const MoveBase_t& Base ) -> void;

}
