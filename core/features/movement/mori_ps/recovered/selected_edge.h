#pragma once
#include "pixel_search.h"
#include <cmath>
namespace mori::movement::pixelsurf::recovered
{
struct SelectedEdge
{
    Vec3 anchor;
    float nx{},ny{},slope{},along_reference{},along_min{},along_max{};
    bool valid{};
};
// A selected result has a four-byte header BEFORE its standalone surface.
// Native D1D941/D1D948, D2D7C9 and D369D2 verify this layout. Display only.
inline SelectedEdge selected_edge(const PixelResult &result)
{
    SelectedEdge edge;
    edge.nx=result.read<float>(4);edge.ny=result.read<float>(8);
    edge.anchor=result.read<Vec3>(0x10);edge.slope=result.read<float>(0x28);
    edge.along_reference=result.read<float>(0x2c);
    edge.along_min=result.read<float>(0x40);edge.along_max=result.read<float>(0x44);
    edge.valid=result.read<std::uint8_t>(0x1c)==1;
    for(float x:{edge.nx,edge.ny,edge.anchor.x,edge.anchor.y,edge.anchor.z,edge.slope,edge.along_reference})
        edge.valid&=std::isfinite(x);
    edge.valid&=edge.nx*edge.nx+edge.ny*edge.ny>1e-8f;
    return edge;
}
}
