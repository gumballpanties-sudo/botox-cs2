#pragma once
#include "recovered/selected_edge.h"
#include <algorithm>
namespace mori::movement::pixelsurf
{
using MarkerPoint=recovered::Vec3;
struct Marker
{
    MarkerPoint center,a,b,landing;
    bool valid{},arrival{};
};
inline Marker make_marker(const recovered::SelectedEdge &edge,MarkerPoint player,MarkerPoint arrival,bool predicted)
{
    Marker marker;if(!edge.valid)return marker;
    const auto finite=[](MarkerPoint p){return std::isfinite(p.x)&&std::isfinite(p.y)&&std::isfinite(p.z);};
    if(!finite(player))return marker;
    const float norm2=edge.nx*edge.nx+edge.ny*edge.ny,length=std::sqrt(norm2);
    const float tx=-edge.ny/length,ty=edge.nx/length;
    const auto along=[&](MarkerPoint p){return p.y*edge.nx-p.x*edge.ny;};
    const auto on_edge=[&](MarkerPoint p){
        const float delta=((p.x-edge.anchor.x)*edge.nx+(p.y-edge.anchor.y)*edge.ny)/norm2;
        p.x-=edge.nx*delta;p.y-=edge.ny*delta;
        if(std::isfinite(edge.along_min)&&std::isfinite(edge.along_max)&&edge.along_min<edge.along_max)
        {
            const float current=along(p),target=(std::clamp)(current,edge.along_min,edge.along_max),move=(target-current)/length;
            p.x+=tx*move;p.y+=ty*move;
        }
        // BD2200 / BD2240 centerline height; hull support margins are not a
        // visual edge height. Recompute at each end on a sloped edge.
        p.z=edge.anchor.z+(along(p)-edge.along_reference)*edge.slope;return p;
    };
    marker.center=on_edge(player);
    marker.a=on_edge({marker.center.x-tx*32,marker.center.y-ty*32,0});
    marker.b=on_edge({marker.center.x+tx*32,marker.center.y+ty*32,0});
    marker.valid=finite(marker.center)&&finite(marker.a)&&finite(marker.b);
    if(predicted&&finite(arrival)){marker.landing=on_edge(arrival);marker.arrival=finite(marker.landing);}
    return marker;
}
}
