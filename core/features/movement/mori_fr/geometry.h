#pragma once
#include <array>
#include <span>
#include <vector>

namespace mori::movement::fr
{
struct Vec {float x{},y{},z{};};
// A hint is not evidence of a native ladder catch. has_face identifies a plane
// derived from a measured thin entity box; native simulation must confirm use.
struct Target
{
    Vec point{},normal{},tangent{};
    float half_width{},bottom{},top{};
    unsigned handle{};
    bool side{},has_face{},native_ladder{},bottom_known{},floor_known{};
    float floor_z{},face_bottom{};
    bool mapped{};
    // dot(normal.xy, p.xy-point.xy) + plane_slope*(p.z-point.z) =0.
    // normal stays horizontal for legal wish/yaw math; retain native tilt
    // separately so boundary probes and alignment follow the actual face.
    float plane_slope{};
    // A native-validated side/edge of a finite front face. front_normal points
    // toward free space; the approach stages outside that front before turning
    // toward the narrow side, rather than trying to cross the front ladder.
    bool side_path{},side_edge{};
    Vec front_point{},front_normal{};
    float side_front_offset{};
};
// Command-thread only. Discovery/refresh is bounded and cached; no workers or
// process writes. Root actor/map resets should call geometry_reset as well.
void geometry_targets(Vec origin,float reach,bool sides_only,std::vector<Target>& out);
void geometry_reset();

namespace geometry_detail
{
// Value-only boundary used by the native reader and offline geometry checks.
struct Record
{
    Vec mount_top{},mount_bottom{},origin{},mins{},maxs{};
    std::array<float,3> angles{};
    float scale=1;
    unsigned handle{};
    bool bounds{},enabled=true;
};
void targets(std::span<const Record>,Vec origin,float reach,bool sides_only,std::vector<Target>& out);
}
}
