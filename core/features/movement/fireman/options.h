#pragma once
// Binds (key / side_key, default unbound + hold) and the indicator are botox keybinds the
// lead wires; their held state comes in through MovementInternal::Fireman.
namespace movement::fireman
{
struct Options
{
    bool enabled=false;
    bool sides_only=false,crouch_jump=true,approach=true,diagnostics=false;
};
}
// lead wires config (m_mv_*) + menu + MoveVars sync onto these
namespace FiremanVars
{
	inline bool Enabled = false;      // "auto fireman"
	inline bool SidesOnly = false;    // options: "Sides only" (shows the side key)
	inline bool CrouchJump = true;    // options: "Crouch jump"
	inline bool Approach = true;      // options: "Move to ladder"
	inline bool Diagnostics = false;  // "Diagnostics" ([fireman] MESSAGE_INFO lines)
}
