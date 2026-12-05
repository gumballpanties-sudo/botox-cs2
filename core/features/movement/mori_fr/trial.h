#pragma once
// Mori CPrediction.h types the Fireman uses, in a fireman-only namespace (mori::prediction::State is tb_host's, without the ladder fields).
#include <cstdint>
#include <string>
namespace mori::movement::fr::prediction
{
struct State
{
    float origin[3]{}, velocity[3]{}, networked_velocity[3]{}, networked_origin[3]{};
    float last_movement_impulses[3]{}, surface_friction{};
    std::uint32_t flags{}, ground{};
    float stamina{}, duck{};
    int tick{};
    std::uint8_t move_type{},actual_move_type{};
    float ladder_normal[3]{},ladder_jump_time{};
    // Checked-build field availability and finite values; not a catch proof.
    bool ladder_valid{};
    // Keep persisted command axes separate from the native impulse vector.
    // Directional opening writers historically consume the command axes.
    float command_move[3]{};
    bool command_move_valid{};
};
struct Report
{
    std::string message = "Not tested";
    bool restored{};
    double rollback_ms{};
};
struct TrialStep { State before{}, after{}; };
}
