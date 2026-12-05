#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace head_continuation
{
// Collect calls this on fresh, untested lips from ONE collision mesh/face.
// Connectivity is required: proximity along an infinite line cannot bridge a gap.
template<class Lip> unsigned stitch(std::vector<Lip>& lips)
{
    constexpr unsigned limit=256;
    if(lips.size()<2||lips.size()>limit)return 0;
    struct Span{double x{},y{},z{},bx{},by{},nx{},ny{};unsigned parent{},parts=1;};
    std::array<Span,limit> spans{};const auto count=unsigned(lips.size());
    for(unsigned i=0;i<count;++i){const auto& l=lips[i];spans[i]={l.A.x,l.A.y,l.A.z,l.B.x,l.B.y,l.Normal.x,l.Normal.y,i,1};}
    const auto root=[&](unsigned i){while(spans[i].parent!=i)i=spans[i].parent;return i;};
    unsigned joins=0;
    for(unsigned i=0;i<count;++i)for(unsigned j=i+1;j<count;++j)
    {
        auto a=root(i),b=root(j);if(a==b)continue;if(std::abs(lips[a].A.z-lips[a].B.z)>.001||std::abs(lips[b].A.z-lips[b].B.z)>.001)continue;if(a>b)std::swap(a,b);
        auto& s=spans[a];const auto& t=spans[b];
        if(std::abs(s.z-t.z)>.001||s.nx*t.nx+s.ny*t.ny<.999999)continue;
        const double dx=s.bx-s.x,dy=s.by-s.y,length=std::hypot(dx,dy);
        const double tx=t.bx-t.x,ty=t.by-t.y,other=std::hypot(tx,ty);
        if(length<.001||other<.001||std::abs((dx*tx+dy*ty)/(length*other))<.999999)continue;
        const double ux=dx/length,uy=dy/length;
        const double ax=t.x-s.x,ay=t.y-s.y,bx=t.bx-s.x,by=t.by-s.y;
        if(std::abs(ax*uy-ay*ux)>.001||std::abs(bx*uy-by*ux)>.001)continue;
        const double p=ax*ux+ay*uy,q=bx*ux+by*uy;
        const double lo=(std::min)(p,q),hi=(std::max)(p,q);
        if(lo>length+.0001||hi<-.0001)continue;
        const double from=(std::min)(0.,lo),to=(std::max)(length,hi);
        s.bx=s.x+ux*to;s.by=s.y+uy*to;s.x+=ux*from;s.y+=uy*from;
        s.parts+=t.parts;spans[b].parent=a;++joins;
    }
    if(!joins)return 0;
    std::vector<Lip> merged;merged.reserve(count-joins);
    for(unsigned i=0;i<count;++i)if(root(i)==i)
    {
        auto lip=std::move(lips[i]);const auto& s=spans[i];
        if(s.parts>1)
        {
            const double length=std::hypot(s.bx-s.x,s.by-s.y);
            lip.A.x=float(s.x);lip.A.y=float(s.y);lip.A.z=float(s.z);
            lip.B.x=float(s.bx);lip.B.y=float(s.by);lip.B.z=float(s.z);
            lip.Dir.x=float((s.bx-s.x)/length);lip.Dir.y=float((s.by-s.y)/length);lip.Dir.z=0;
            lip.Length=float(length);lip.GeometryParts=s.parts;
            lip.Pieces=std::clamp(int(std::ceil(length/8.)),1,512);
            lip.Standing.assign(lip.Pieces,0);lip.Ducked.assign(lip.Pieces,0);
            lip.FloorStanding.clear();lip.FloorDucked.clear();
        }
        merged.push_back(std::move(lip));
    }
    lips=std::move(merged);return joins;
}

struct Range {double from{},to{};unsigned uncertain{},blocked{};bool valid{};};
// A failed probabilistic catch sample is not a physical endpoint. Keep the
// finite connected mesh span, stopping at actual start-solid observations.
// Every selected command still runs through the existing native catch checks.
template<class Lip> Range travel(const Lip& lip,double position,bool ducked)
{
    Range result;const auto& states=lip.States(ducked);
    if(lip.Pieces<=0||states.size()!=unsigned(lip.Pieces)||!std::isfinite(position))return result;
    int first=std::clamp(int(position/8.),0,lip.Pieces-1),last=first;
    if(states[first]==3){result.blocked=1;return result;}
    while(first>0&&states[first-1]!=3)--first;
    while(last+1<lip.Pieces&&states[last+1]!=3)++last;
    result.from=first*8.;result.to=last+1==lip.Pieces?lip.Length:(std::min)((last+1)*8.,double(lip.Length));
    result.blocked=unsigned(first>0)+unsigned(last+1<lip.Pieces);
    for(int i=first;i<=last;++i)if(states[i]!=2)++result.uncertain;
    result.valid=result.to>result.from;return result;
}
}
