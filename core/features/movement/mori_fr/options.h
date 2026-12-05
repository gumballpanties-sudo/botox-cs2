#pragma once
// Mori fireman/options.h. Binds (key / side_key, Mori default unbound + hold) and the indicator are botox keybinds the
// lead wires; their held state comes in through MovementInternal::Fireman.
namespace mori::movement::fr
{
struct Options
{
    bool enabled=false;
    bool sides_only=false,crouch_jump=true,approach=true,diagnostics=false;
    bool real_bind=true; // botox: key style hold / toggle, not always
};
}
// lead wires config (m_mv_*) + menu + SolaceVars sync onto these
namespace MoriFr
{
	inline bool Enabled = false;      // "auto fireman"
	inline bool SidesOnly = false;    // options: "Sides only" (shows the side key)
	inline bool CrouchJump = true;    // options: "Crouch jump"
	inline bool Approach = true;      // options: "Move to ladder"
	inline bool Diagnostics = false;  // "Diagnostics" (Mori log window -> [fireman] MESSAGE_INFO lines)
	inline bool RealBind = true;      // fireman key style != always
}
