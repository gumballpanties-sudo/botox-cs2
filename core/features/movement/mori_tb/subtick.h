#pragma once
#include <cstdint>
#include <optional>
#include <vector>
#include <cstdint>
class CUserCmd;
class CBaseUserCmdPB;
// Ported from the pinned Andromeda Solace source; see PORT.md.
namespace mori::movement::source_move
{
// Full copy of a CSubtickMoveStep , absent fields stay absent when written back
struct SubtickStepData_t
{
	std::optional<uint64_t> m_nButton;
	std::optional<bool> m_bPressed;
	std::optional<float> m_flWhen;
	std::optional<float> m_flForwardDelta;
	std::optional<float> m_flLeftDelta;
	std::optional<float> m_flPitchDelta;
	std::optional<float> m_flYawDelta;

	inline auto GetButton() const -> uint64_t { return m_nButton.value_or( 0 ); }
	inline auto GetWhen() const -> float { return m_flWhen.value_or( 0.f ); }

	auto operator==( const SubtickStepData_t& ) const -> bool = default;
};

// Reads and rewrites the command subtick_moves through the same raw repeated field as CL_Bypass::AddSubtickMoveStep
class CL_SubtickMove final
{
public:
	auto Read( CUserCmd* pUserCmd ) -> std::vector<SubtickStepData_t>;
	auto ReadFrom( const CBaseUserCmdPB* pBase ) -> std::vector<SubtickStepData_t>;
	// Replaces the whole list in the given order: grows with blank steps , frees the extra ones like RemoveLast
	auto Write( CUserCmd* pUserCmd , const std::vector<SubtickStepData_t>& Steps ) -> bool;
	// Replaces the steps of a message we own ( CL_Bypass CRC backup ) through the regular protobuf API
	auto WriteTo( CBaseUserCmdPB* pBase , const std::vector<SubtickStepData_t>& Steps ) -> void;
	// Held buttons at the end of the command, must match the steps
	auto SetHeldButtons( CUserCmd* pUserCmd , uint64_t Buttons ) -> void;
};

auto GetCL_SubtickMove() -> CL_SubtickMove*;

}
