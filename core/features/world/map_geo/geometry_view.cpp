#include "geometry_view.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <numeric>
#include <stdexcept>
#include <tuple>

namespace n_vp_mapgeo
{
namespace
{
Vec3 lo(Vec3 a,Vec3 b){return {std::min(a.x,b.x),std::min(a.y,b.y),std::min(a.z,b.z)};}
Vec3 hi(Vec3 a,Vec3 b){return {std::max(a.x,b.x),std::max(a.y,b.y),std::max(a.z,b.z)};}
Vec3 sub(Vec3 a,Vec3 b){return {a.x-b.x,a.y-b.y,a.z-b.z};}
Vec3 cross(Vec3 a,Vec3 b){return {a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x};}
float dot(Vec3 a,Vec3 b){return a.x*b.x+a.y*b.y+a.z*b.z;}
bool finite(Vec3 a){return std::isfinite(a.x)&&std::isfinite(a.y)&&std::isfinite(a.z);}
auto key(Vec3 a)
{
    // Exact compiled coordinates: don't weld a narrow gap into a nonexistent join.
    return std::array<uint32_t,3>{std::bit_cast<uint32_t>(a.x==0?0.f:a.x),std::bit_cast<uint32_t>(a.y==0?0.f:a.y),std::bit_cast<uint32_t>(a.z==0?0.f:a.z)};
}
struct Contribution{Vec3 a,b,normal;uint32_t flags{},shape{};};
auto edge_key(const Contribution &e){return std::tuple(key(e.a),key(e.b),e.flags);}
bool cancelled(const std::atomic_bool *c){return c&&c->load(std::memory_order_relaxed);}
uint32_t build(PreparedGeometry &g,uint32_t first,uint32_t count,const std::atomic_bool *cancel)
{
    if(cancelled(cancel))throw std::runtime_error("Cancelled geometry preparation");
    const uint32_t index=uint32_t(g.nodes.size());g.nodes.push_back({});
    Vec3 minimum{INFINITY,INFINITY,INFINITY},maximum{-INFINITY,-INFINITY,-INFINITY};
    uint32_t flags=0;uint8_t kinds=0;
    for(uint32_t i=first;i<first+count;++i){const auto &l=g.lines[g.order[i]];minimum=lo(minimum,lo(l.a,l.b));maximum=hi(maximum,hi(l.a,l.b));flags|=l.flags;kinds|=l.kind;}
    g.nodes[index]={minimum,maximum,first,count,0,0,flags,kinds};
    if(count<=32)return index;
    const Vec3 extent=sub(maximum,minimum);int axis=extent.y>extent.x?1:0;if(extent.z>(axis?extent.y:extent.x))axis=2;
    const auto middle=first+count/2;
    std::nth_element(g.order.begin()+first,g.order.begin()+middle,g.order.begin()+first+count,[&](uint32_t a,uint32_t b){
        const auto &x=g.lines[a],&y=g.lines[b];
        if(axis==0)return double(x.a.x)+x.b.x<double(y.a.x)+y.b.x;
        if(axis==1)return double(x.a.y)+x.b.y<double(y.a.y)+y.b.y;
        return double(x.a.z)+x.b.z<double(y.a.z)+y.b.z;});
    const auto left=build(g,first,middle-first,cancel),right=build(g,middle,first+count-middle,cancel);
    g.nodes[index].count=0;g.nodes[index].left=left;g.nodes[index].right=right;return index;
}
double box_distance(Vec3 center,Vec3 minimum,Vec3 maximum)
{
    const double x=std::max({double(minimum.x)-center.x,0.,double(center.x)-maximum.x});
    const double y=std::max({double(minimum.y)-center.y,0.,double(center.y)-maximum.y});
    const double z=std::max({double(minimum.z)-center.z,0.,double(center.z)-maximum.z});return x*x+y*y+z*z;
}
}
std::shared_ptr<const PreparedGeometry> prepare_geometry(std::shared_ptr<const Geometry> geometry,const std::atomic_bool *cancel)
{
    if(!geometry||cancelled(cancel))return {};
    auto result=std::make_shared<PreparedGeometry>();result->geometry=geometry;
    std::vector<Contribution> edges;edges.reserve(geometry->triangles.size()*3);
    for(size_t i=0;i<geometry->triangles.size();++i)
    {
        if((i&4095)==0&&cancelled(cancel))return {};
        const auto &t=geometry->triangles[i];
        if(t.a>=geometry->vertices.size()||t.b>=geometry->vertices.size()||t.c>=geometry->vertices.size())throw std::runtime_error("Invalid triangle index during geometry preparation");
        const Vec3 vertices[]{geometry->vertices[t.a],geometry->vertices[t.b],geometry->vertices[t.c]};
        if(!finite(vertices[0])||!finite(vertices[1])||!finite(vertices[2]))throw std::runtime_error("Nonfinite geometry");
        auto normal=cross(sub(vertices[1],vertices[0]),sub(vertices[2],vertices[0]));const float length=std::sqrt(dot(normal,normal));
        if(length<1.e-10f)continue;normal={normal.x/length,normal.y/length,normal.z/length};
        for(int e=0;e<3;++e){auto a=vertices[e],b=vertices[(e+1)%3];if(key(b)<key(a))std::swap(a,b);edges.push_back({a,b,normal,t.flags,t.shapeId});}
    }
    std::sort(edges.begin(),edges.end(),[](const auto &a,const auto &b){return edge_key(a)<edge_key(b);});
    result->lines.reserve(edges.size()/2);
    for(size_t i=0;i<edges.size();)
    {
        if((i&4095)==0&&cancelled(cancel))return {};
        size_t end=i+1;while(end<edges.size()&&edge_key(edges[end])==edge_key(edges[i]))++end;
        const auto &e=edges[i];uint8_t kinds=TriangleEdge;
        if(end-i==1)kinds|=Boundary;
        if(end-i>2)kinds|=NonManifold;
        for(size_t j=i+1;j<end;++j){if(std::abs(dot(e.normal,edges[j].normal))<.9995f)kinds|=Crease;if(e.shape!=edges[j].shape)kinds|=ShapeJoin;}
        result->lines.push_back({e.a,e.b,e.flags,e.shape,kinds});i=end;
    }
    edges.clear();edges.shrink_to_fit();
    if(cancelled(cancel))return {};
    result->order.resize(result->lines.size());std::iota(result->order.begin(),result->order.end(),0u);
    result->nodes.reserve(result->lines.size()/16+1);
    if(!result->lines.empty())try{build(*result,0,uint32_t(result->lines.size()),cancel);}catch(...){if(cancelled(cancel))return {};throw;}
    return result;
}
void query_lines(const PreparedGeometry &g,Vec3 center,float radius,uint32_t flags,uint8_t kinds,size_t limit,std::vector<uint32_t> &output)
{
    output.clear();if(g.nodes.empty()||!finite(center)||!std::isfinite(radius)||radius<=0||!limit)return;
    const double squared=double(radius)*radius;std::array<uint32_t,128> stack{};size_t count=1;stack[0]=0;
    while(count&&output.size()<limit)
    {
        const auto &node=g.nodes[stack[--count]];
        if(!(node.flags&flags)||!(node.kinds&kinds))continue;
        if(box_distance(center,node.minimum,node.maximum)>squared)continue;
        if(node.count)
        {
            for(uint32_t i=node.first;i<node.first+node.count&&output.size()<limit;++i)
            {
                const auto id=g.order[i];const auto &l=g.lines[id];
                if((l.flags&flags)&&(l.kind&kinds)&&box_distance(center,lo(l.a,l.b),hi(l.a,l.b))<=squared)output.push_back(id);
            }
        }
        else
        {
            auto a=node.left,b=node.right;
            if(box_distance(center,g.nodes[a].minimum,g.nodes[a].maximum)<box_distance(center,g.nodes[b].minimum,g.nodes[b].maximum))std::swap(a,b);
            if(count+2<=stack.size()){stack[count++]=a;stack[count++]=b;}
        }
    }
}
bool project_line(const std::array<float,16> &m,Vec3 a,Vec3 b,float width,float height,ScreenPoint &out_a,ScreenPoint &out_b)
{
    if(!finite(a)||!finite(b)||!std::isfinite(width)||!std::isfinite(height)||width<=0||height<=0)return false;
    auto transform=[&](Vec3 p){return std::array<double,3>{m[0]*double(p.x)+m[1]*double(p.y)+m[2]*double(p.z)+m[3],
        m[4]*double(p.x)+m[5]*double(p.y)+m[6]*double(p.z)+m[7],m[12]*double(p.x)+m[13]*double(p.y)+m[14]*double(p.z)+m[15]};};
    auto x=transform(a),y=transform(b);for(auto q:x)if(!std::isfinite(q))return false;for(auto q:y)if(!std::isfinite(q))return false;
    double lower=0,upper=1;
    const auto plane=[&](double first,double second){if(first<0&&second<0)return false;if(first>=0&&second>=0)return true;
        const double t=first/(first-second);if(first<0)lower=std::max(lower,t);else upper=std::min(upper,t);return lower<=upper;};
    if(!plane(x[2]-.01,y[2]-.01)||!plane(x[2]+x[0],y[2]+y[0])||!plane(x[2]-x[0],y[2]-y[0])||
       !plane(x[2]+x[1],y[2]+y[1])||!plane(x[2]-x[1],y[2]-y[1]))return false;
    auto point=[&](double t){const double w=x[2]+(y[2]-x[2])*t;return ScreenPoint{float((.5+(x[0]+(y[0]-x[0])*t)/w*.5)*width),float((.5-(x[1]+(y[1]-x[1])*t)/w*.5)*height)};};
    out_a=point(lower);out_b=point(upper);return true;
}
}
