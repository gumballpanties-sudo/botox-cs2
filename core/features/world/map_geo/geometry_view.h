#pragma once
#include "resource_geometry.h"
#include <array>
#include <memory>
#include <span>

namespace n_vp_mapgeo
{
enum LineKind : uint8_t { TriangleEdge=1, Boundary=2, Crease=4, NonManifold=8, ShapeJoin=16 };
struct Line { Vec3 a,b;uint32_t flags{},shape{};uint8_t kind=TriangleEdge; };
struct Node {Vec3 minimum,maximum;uint32_t first{},count{},left{},right{},flags{};uint8_t kinds{};};
struct PreparedGeometry
{
    std::shared_ptr<const Geometry> geometry;
    std::vector<Line> lines;
    std::vector<Node> nodes;
    std::vector<uint32_t> order;
};
std::shared_ptr<const PreparedGeometry> prepare_geometry(std::shared_ptr<const Geometry>,const std::atomic_bool *cancel=nullptr);
// Bounded nearby query. Category and edge-kind filtering happens BEFORE the cap.
void query_lines(const PreparedGeometry &,Vec3 center,float radius,uint32_t flags,uint8_t kinds,
                 size_t limit,std::vector<uint32_t> &output);
struct ScreenPoint {float x{},y{};};
// Clips in homogeneous space, including segments that cross the near plane.
bool project_line(const std::array<float,16> &,Vec3 a,Vec3 b,float width,float height,
                  ScreenPoint &out_a,ScreenPoint &out_b);
}
