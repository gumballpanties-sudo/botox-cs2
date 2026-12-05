#pragma once
#include "selected_edge.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>

namespace mori::movement::pixelsurf::recovered
{
inline SelectedEdge surface_edge(const PixelSurface &surface)
{
    SelectedEdge e;e.nx=surface.read<float>(0);e.ny=surface.read<float>(4);
    e.anchor=surface.read<Vec3>(0xc);e.slope=surface.read<float>(0x24);
    e.along_reference=surface.read<float>(0x28);e.along_min=surface.read<float>(0x3c);e.along_max=surface.read<float>(0x40);
    e.valid=surface.read<std::uint8_t>(0x18)==1;
    for(float v:{e.nx,e.ny,e.anchor.x,e.anchor.y,e.anchor.z,e.slope,e.along_reference})e.valid&=std::isfinite(v);
    e.valid&=e.nx*e.nx+e.ny*e.ny>1e-8f;return e;
}
inline float edge_height(const SelectedEdge &e,Vec3 p)
{return e.anchor.z+(p.y*e.nx-p.x*e.ny-e.along_reference)*e.slope;}
inline Vec3 edge_projection(const SelectedEdge &e,Vec3 p)
{
    const float n2=e.nx*e.nx+e.ny*e.ny;
    const float d=((p.x-e.anchor.x)*e.nx+(p.y-e.anchor.y)*e.ny)/n2;
    p.x-=e.nx*d;p.y-=e.ny*d;
    const float a=p.y*e.nx-p.x*e.ny;
    if(std::isfinite(e.along_min)&&std::isfinite(e.along_max)&&e.along_min<e.along_max){
        const float delta=std::clamp(a,e.along_min,e.along_max)-a;
        p.x-=e.ny*delta/n2;p.y+=e.nx*delta/n2;
    }
    p.z=edge_height(e,p);return p;
}
inline bool same_edge(const SelectedEdge &a,const SelectedEdge &b)
{
    if(!a.valid||!b.valid)return false;
    const float na=std::hypot(a.nx,a.ny),nb=std::hypot(b.nx,b.ny);
    if((a.nx*b.nx+a.ny*b.ny)/(na*nb)<.999999f ||
       std::fabs((a.nx*b.ny-a.ny*b.nx)/(na*nb))>1e-5f)return false;
    if(std::fabs(((b.anchor.x-a.anchor.x)*a.nx+(b.anchor.y-a.anchor.y)*a.ny)/na)>.03125f ||
       std::fabs(edge_height(a,a.anchor)-edge_height(b,a.anchor))>.03125f ||
       std::fabs(a.slope*na-b.slope*nb)>1e-5f)return false;
    if(std::isfinite(a.along_min)&&std::isfinite(a.along_max)&&a.along_min<a.along_max&&
       std::isfinite(b.along_min)&&std::isfinite(b.along_max)&&b.along_min<b.along_max)
        return (std::max)(a.along_min/na,b.along_min/nb)<=(std::min)(a.along_max/na,b.along_max/nb)+.03125f;
    return true;
}
struct EdgeApproach
{
    PixelSurface surface;
    SelectedEdge edge;
    bool locked{};
    int forward{},left{};
    bool choose(const PixelSurfaces &surfaces,Vec3 origin,float radius)
    {
        if(locked)return edge.valid;
        float best=std::numeric_limits<float>::infinity();
        for(unsigned i=0;i<(std::min)(64u,surfaces.read<unsigned>(0x1200));++i){
            PixelSurface candidate;std::memcpy(candidate.bytes.data(),surfaces.bytes.data()+i*0x48,0x48);
            const auto e=surface_edge(candidate);if(!e.valid)continue;
            auto p=edge_projection(e,origin);const float length=std::hypot(e.nx,e.ny);
            const float support=radius*(std::fabs(e.nx)+std::fabs(e.ny))/length+.029f;
            p.x+=e.nx/length*support;p.y+=e.ny/length*support;
            const float distance=std::hypot(p.x-origin.x,p.y-origin.y);
            if(std::isfinite(distance)&&distance<best){best=distance;surface=candidate;edge=e;}
        }
        locked=std::isfinite(best);return locked;
    }
    void restrict_to_edge(PixelSurfaces &surfaces)
    {
        // A fresh collector record may update metadata for this SAME segment.
        // Never replace the lock with an unrelated nearest edge after a miss.
        for(unsigned i=0;i<(std::min)(64u,surfaces.read<unsigned>(0x1200));++i){
            PixelSurface candidate;std::memcpy(candidate.bytes.data(),surfaces.bytes.data()+i*0x48,0x48);
            if(same_edge(edge,surface_edge(candidate))){surface=candidate;break;}
        }
        std::memcpy(surfaces.bytes.data(),surface.bytes.data(),0x48);surfaces.write<unsigned>(0x1200,1);
    }
    Vec3 goal(const ModelState &state,const ModelRules &rules,float radius,float &seconds)const
    {
        const auto p=state.read<Vec3>(0),v=state.read<Vec3>(0xc);
        const float gravity=rules.read<float>(0)*state.read<float>(0x5c);
        seconds=.015625f;
        const float height=p.z-edge_height(edge,p);
        if(gravity>0&&height>0){const float t=(v.z+std::sqrt(v.z*v.z+2*gravity*height))/gravity;if(std::isfinite(t))seconds=std::clamp(t,.015625f,.35f);}
        auto target=edge_projection(edge,{p.x+v.x*seconds,p.y+v.y*seconds,p.z});
        const float length=std::hypot(edge.nx,edge.ny),support=radius*(std::fabs(edge.nx)+std::fabs(edge.ny))/length+.029f;
        target.x+=edge.nx/length*support;target.y+=edge.ny/length*support;return target;
    }
};

// Same digital-transition/analog-opening treatment as the verified movement
// writers. Own directional input only; preserve crouch, jump, fire and mouse.
inline bool approach_command(const ModelState &state,const CommandFrame &input,int forward,int left,CommandFrame &out)
{
    constexpr std::uint64_t mask=0x618;
    if(input.count>input.steps.size()||forward<-1||forward>1||left<-1||left>1)return false;
    out=input;out.count=0;out.forward=float(forward);out.left=float(left);
    const auto previous=state.read<std::uint64_t>(0xc0);
    const std::uint64_t desired=(forward>0?8ull:forward<0?16ull:0ull)|(left>0?512ull:left<0?1024ull:0ull);
    float f=(previous&0x18)?state.read<float>(0xe4):0.f,l=(previous&0x600)?state.read<float>(0xe8):0.f;
    if(!std::isfinite(f)||!std::isfinite(l))return false;
    for(std::uint64_t bit:{8ull,16ull,512ull,1024ull})if((previous^desired)&bit){
        const float delta=(bit==8||bit==512?1.f:-1.f)*((desired&bit)?1.f:-1.f);
        if(bit&0x18)f+=delta;else l+=delta;
    }
    const auto push=[&](CommandStep s){if(out.count>=32)return false;out.steps[out.count++]=s;return true;};
    CommandStep opening;opening.has_forward=opening.has_left=1;opening.forward_delta=out.forward-f;opening.left_delta=out.left-l;
    if(!push(opening))return false;
    for(std::uint64_t bit:{8ull,16ull,512ull,1024ull})if((previous^desired)&bit){CommandStep s;s.button=bit;s.pressed=(desired&bit)!=0;if(!push(s))return false;}
    for(unsigned i=0;i<input.count;++i){auto s=input.steps[i];s.button&=~mask;s.has_forward=s.has_left=0;s.forward_delta=s.left_delta=0;
        if((s.button||s.has_yaw||s.has_pitch)&&!push(s))return false;}
    out.held=(input.held&~mask)|desired;out.changed=(input.changed&~mask)|((previous^desired)&mask);out.scroll=input.scroll&~mask;
    for(unsigned i=1;i<out.count;++i)for(unsigned j=i;j&&out.steps[j].when<out.steps[j-1].when;--j)std::swap(out.steps[j],out.steps[j-1]);
    for(unsigned i=0;i<out.count;++i)out.indices[i]=int(i);
    return true;
}
} // namespace mori::movement::pixelsurf::recovered
