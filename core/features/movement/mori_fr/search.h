#pragma once
#include "planner.h"
namespace mori::movement::fr
{
struct ProbeHit {float fraction=1;Vec point{},normal{};bool start_solid{},ladder{};};
struct SideSearch
{
    unsigned fronts{},probes{},hits{},wrong_normal{},blocked{},accepted{};
};
// Trace IO is injected so the measured-boundary algorithm can be checked on
// finite planes without a live game. Probe implementations enforce their budget.
template<class Probe>bool face_at(Probe &probe,const Target &t,Vec point)
{
    // Each height follows the measured plane, rather than scanning a fixed
    // vertical column that leaves even a slightly inclined ladder face.
    point=point-t.normal*(dot(point-t.point,t.normal)+t.plane_slope*(point.z-t.point.z));
    ProbeHit h;
    return probe.ladder(point+t.normal*4,point-t.normal*4,{.05f,.05f,.05f},h)&&
        !h.start_solid&&h.ladder&&h.fraction<1&&dot(h.normal,t.normal)>.8f;
}
template<class Probe>bool validate_side_front(Probe &probe,Target &t,const prediction::State &root,Vec half)
{
    if(!t.mapped||!t.has_face||!t.bottom_known||t.top<=t.face_bottom)return false;
    Vec point=t.point;point.z=std::clamp(root.origin[2]+half.z*.5f,t.face_bottom+.1f,t.top-.1f);
    // A side route can begin above or behind the finite front plane. Validate
    // the local surface instead of requiring the player-to-front sightline;
    // native movement still has to prove every segment around the corner.
    if(!face_at(probe,t,point))return false;t.native_ladder=true;return probe.healthy();
}
template<class Probe>bool validate_mapped_target(Probe &probe,Target &t,const prediction::State &root,Vec half)
{
    if(!t.mapped||!t.has_face||!t.bottom_known||t.top<=t.face_bottom)return false;
    const Vec p=position(root);const float lateral=dot(p-t.point,t.tangent);
    Vec point=t.point+t.tangent*std::clamp(lateral,-std::max(0.f,t.half_width-.1f),std::max(0.f,t.half_width-.1f));
    point.z=std::clamp(p.z+half.z*.5f,t.face_bottom+.1f,t.top-.1f);
    Vec start{p.x,p.y,point.z};ProbeHit ladder_hit,solid_hit;
    const Vec finish=point-t.normal*4;
    if(!probe.ladder(start,finish,{.05f,.05f,.05f},ladder_hit)||ladder_hit.start_solid||!ladder_hit.ladder||
        dot(ladder_hit.normal,t.normal)<.8f)return false;
    if(!probe.solid(start,finish,{.05f,.05f,.05f},solid_hit)||solid_hit.start_solid||
        solid_hit.fraction+.002f<ladder_hit.fraction)return false;
    t.native_ladder=true;
    start=alignment_goal(root,t,half,false,true);start.z=p.z+1;Vec down=start;down.z-=4096;ProbeHit floor;
    if(!probe.solid(start,down,half,floor))return false;
    if(!floor.start_solid&&floor.fraction<1&&floor.normal.z>=.7f)
    {t.floor_known=true;t.floor_z=floor.point.z;t.bottom=std::max(t.face_bottom,t.floor_z);}
    return probe.healthy();
}
template<class Probe>bool measure_target(Probe &probe,Target &t,const prediction::State &root,Vec half)
{
    if(!t.has_face)return false;
    Vec seed=t.point;bool found=false;
    // A hull hit supplies a plane, not its actual contact height or width.
    // Find a point on that plane before measuring any boundaries.
    for(float z:{.1f,half.z*.5f,std::max(.1f,half.z-.1f)})
    {
        for(float lateral:{0.f,8.f,-8.f,16.f,-16.f})
        {
            Vec point=face_point_at(t,root.origin[2]+z)+t.tangent*lateral;
            if(face_at(probe,t,point)){seed=point;found=true;break;}
        }
        if(found)break;
    }
    if(!found)return false;
    t.native_ladder=true;
    float bottom=seed.z;bool end=false;
    for(int i=1;i<=32;++i)
    {
        Vec p=seed;p.z=seed.z-64*i;
        if(!face_at(probe,t,p))
        {
            // A rejected/failed trace is not a measured absence.
            if(!probe.healthy())return false;
            float lo=p.z,hi=p.z+64;
            for(int j=0;j<9;++j){p.z=(lo+hi)*.5f;if(face_at(probe,t,p))hi=p.z;else lo=p.z;if(!probe.healthy())return false;}
            bottom=hi;end=true;break;
        }
    }
    if(!end)return false;
    // Use tiny probes: a standing hull would extend the ladder bottom by72u.
    t.bottom=t.face_bottom=bottom;t.bottom_known=true;
    float edges[2]{};
    for(int side=0;side<2;++side)
    {
        const float sign=side?1.f:-1.f;bool bounded=false;
        for(int i=1;i<=16;++i)
        {
            Vec p=seed+t.tangent*(sign*16*i);
            if(!face_at(probe,t,p))
            {
                if(!probe.healthy())return false;
                float lo=float((i-1)*16),hi=float(i*16);
                for(int j=0;j<7;++j){const float mid=(lo+hi)*.5f;if(face_at(probe,t,seed+t.tangent*(sign*mid)))lo=mid;else hi=mid;if(!probe.healthy())return false;}
                edges[side]=sign*lo;bounded=true;break;
            }
        }
        if(!bounded)return false;
    }
    t.point=seed+t.tangent*((edges[0]+edges[1])*.5f);
    t.point=face_point_at(t,root.origin[2]);t.half_width=(edges[1]-edges[0])*.5f;
    if(t.half_width<.05f)return false;
    // Only player-solid support is a floor; ladder contents alone is not.
    Vec start=target_origin(t,half);start.z=root.origin[2]+1;
    Vec finish=start;finish.z-=4096;ProbeHit floor;
    if(!probe.solid(start,finish,half,floor))return false;
    if(!floor.start_solid&&floor.fraction<1&&floor.normal.z>=.7f)
    {
        t.floor_known=true;t.floor_z=floor.point.z;
        t.bottom=std::max(t.bottom,t.floor_z);
    }
    return probe.healthy();
}
// Front bounds direct native probes; they do not manufacture side geometry.
// Some Source2 ladders are open front meshes: a hull-edge hit can establish a
// perpendicular acquisition normal even when no point-sized side strip exists.
template<class Probe>void discover_sides(Probe &probe,const Target &front,const prediction::State &root,Vec half,std::vector<Target> &out,SideSearch &report)
{
    if(!front.has_face||!front.native_ladder||!front.bottom_known||front.half_width<.1f||out.size()>=8)return;
    ++report.fronts;
    const float lo=front.face_bottom+.1f,hi=front.top-.1f;
    if(!std::isfinite(lo)||!std::isfinite(hi)||hi<=lo)return;
    const float z=std::clamp(root.origin[2]+half.z*.5f,lo,hi);
    for(float sign:{-1.f,1.f})
    {
        if(!probe.healthy()||out.size()>=8)return;
        const Vec side_normal=front.tangent*sign;
        Vec edge=front.point+front.tangent*(sign*front.half_width);edge.z=z;
        ProbeHit hit;bool found=false,edge_only=false;
        // Probe behind the front by0.1u first, as Lumia does for thin/sunken
        // sides. Wider offsets can find a real finite strip without assuming
        // the visible ladder's collision thickness.
        for(float depth:{.1f,1.f,4.f,8.f})
        {
            ++report.probes;const Vec a=edge-front.normal*depth+side_normal*4,b=a-side_normal*8;
            if(!probe.ladder(a,b,{.025f,.025f,.05f},hit))return;
            if(hit.start_solid||!hit.ladder||hit.fraction>=1)continue;
            ++report.hits;if(dot(hit.normal,side_normal)<.9f){++report.wrong_normal;continue;}found=true;break;
        }
        const float side_support=std::abs(side_normal.x)*half.x+std::abs(side_normal.y)*half.y;
        const float front_support=std::abs(front.normal.x)*half.x+std::abs(front.normal.y)*half.y;
        if(!found)
        {
            for(float overlap:{.125f,.5f,1.f})
            {
                ++report.probes;const Vec a=edge+front.normal*(front_support-overlap)+side_normal*(side_support+4),b=a-side_normal*8;
                if(!probe.ladder(a,b,{half.x,half.y,.1f},hit))return;
                if(hit.start_solid||!hit.ladder||hit.fraction>=1)continue;
                ++report.hits;if(dot(hit.normal,side_normal)<.9f){++report.wrong_normal;continue;}found=edge_only=true;break;
            }
        }
        if(!found)continue;
        Target t=front;t.side=true;t.side_path=true;t.side_edge=edge_only;
        t.front_normal=front.normal;t.front_point=edge;t.normal=side_normal;t.tangent={-side_normal.y,side_normal.x,0};t.plane_slope=0;
        t.point=edge;t.half_width=0;t.floor_known=false;t.native_ladder=true;t.mapped=false;
        if(!edge_only)
        {
            // Measure the finite strip with the same native tiny-probe reader.
            t.point=hit.point;t.bottom_known=false;
            if(!measure_target(probe,t,root,half))continue;
            // Keep the validated front intersection, rather than shifting it
            // behind a wall by the tiny width-probe's boundary tolerance.
            t.front_point=edge+side_normal*dot(t.point-edge,side_normal);t.front_point.z=z;
        }
        // Find clearance at the catch column, moving in from free space. This
        // accounts for a side sunk into its supporting wall; no point-rectangle
        // fit claim substitutes for the full native catch forecast.
        const Vec free=t.front_point+side_normal*(side_support+1)+front.normal*(front_support+3);
        const Vec close=t.front_point+side_normal*(side_support+1)+front.normal*(front_support-1);
        ProbeHit room;++report.probes;
        if(!probe.solid(free,close,{half.x,half.y,.1f},room))return;
        if(room.start_solid){++report.blocked;continue;}
        t.side_front_offset=front_support-1;
        if(room.fraction<1)t.side_front_offset=dot(room.point-t.front_point,front.normal)+.05f;
        if(t.side_front_offset>front_support-.05f){++report.blocked;continue;}
        Vec column=t.front_point+side_normal*(side_support+3)+front.normal*t.side_front_offset;column.z=root.origin[2]+1;
        Vec below=column;below.z-=4096;ProbeHit floor;++report.probes;
        if(!probe.solid(column,below,half,floor))return;
        if(!floor.start_solid&&floor.fraction<1&&floor.normal.z>=.7f)
        {t.floor_known=true;t.floor_z=floor.point.z;t.bottom=std::max(t.face_bottom,t.floor_z);}
        t.front_point.z=t.point.z=root.origin[2];out.push_back(t);++report.accepted;
    }
}
inline bool same_face(const Target &a,const Target &b)
{
    return a.has_face&&b.has_face&&a.side==b.side&&dot(a.normal,b.normal)>.95f&&
        std::abs(a.plane_slope-b.plane_slope)<.005f&&std::abs(dot(face_point_at(a,b.point.z)-b.point,a.normal))<2&&
        std::abs(dot(a.point-b.point,a.tangent))<std::max(24.f,a.half_width+b.half_width);
}
}
