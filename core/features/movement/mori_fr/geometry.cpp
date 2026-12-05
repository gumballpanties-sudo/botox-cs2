#include "geometry.h"
#include <algorithm>
#include <cmath>
#include <limits>

namespace mori::movement::fr
{
namespace
{
bool finite(Vec p)
{
    return std::isfinite(p.x)&&std::isfinite(p.y)&&std::isfinite(p.z)&&
        std::abs(p.x)<=10000000.f&&std::abs(p.y)<=10000000.f&&std::abs(p.z)<=10000000.f;
}
Vec add(Vec a,Vec b){return {a.x+b.x,a.y+b.y,a.z+b.z};}
Vec sub(Vec a,Vec b){return {a.x-b.x,a.y-b.y,a.z-b.z};}
Vec mul(Vec a,float s){return {a.x*s,a.y*s,a.z*s};}
float dot(Vec a,Vec b){return a.x*b.x+a.y*b.y+a.z*b.z;}
float horizontal_distance(Vec a,Vec b){return std::hypot(a.x-b.x,a.y-b.y);}
struct Basis {Vec x,y,z;};
bool basis(const geometry_detail::Record &r,Basis &b)
{
    if(!finite(r.origin)||!std::isfinite(r.scale)||r.scale<=0||r.scale>64)return false;
    for(float a:r.angles)if(!std::isfinite(a)||std::abs(a)>100000.f)return false;
    constexpr float rad=3.14159265358979323846f/180.f;
    const float sp=std::sin(r.angles[0]*rad),cp=std::cos(r.angles[0]*rad);
    const float sy=std::sin(r.angles[1]*rad),cy=std::cos(r.angles[1]*rad);
    const float sr=std::sin(r.angles[2]*rad),cr=std::cos(r.angles[2]*rad);
    b={{cp*cy,cp*sy,-sp},{sp*sr*cy-cr*sy,sp*sr*sy+cr*cy,sr*cp},{sp*cr*cy+sr*sy,sp*cr*sy-sr*cy,cr*cp}};
    return finite(b.x)&&finite(b.y)&&finite(b.z);
}
Vec transform(const geometry_detail::Record &r,const Basis &b,Vec p)
{
    return add(r.origin,mul(add(add(mul(b.x,p.x),mul(b.y,p.y)),mul(b.z,p.z)),r.scale));
}
void append(const geometry_detail::Record &r,Vec eye,float reach,bool sides,std::vector<Target> &out)
{
    if(!r.enabled||!finite(r.mount_top)||!finite(r.mount_bottom))return;
    const float bottom=std::min(r.mount_bottom.z,r.mount_top.z),top=std::max(r.mount_bottom.z,r.mount_top.z);
    if(top-bottom<4||top-bottom>8192||eye.z<bottom-96||eye.z>top+96)return;
    const Vec start=r.mount_bottom,delta=sub(r.mount_top,start);
    const float t=std::clamp((eye.z-start.z)/(r.mount_top.z-start.z),0.f,1.f);
    const Vec mount=add(start,mul(delta,t));
    if(!sides&&horizontal_distance(eye,mount)<=reach)
        out.push_back({mount,{}, {},0,bottom,top,r.handle,false,false});
    Basis b;
    if(!r.bounds||!finite(r.mins)||!finite(r.maxs)||!basis(r,b))return;
    const Vec size=sub(r.maxs,r.mins);
    // Equal-width or substantially tilted boxes do not establish a physical
    // front/side distinction. Mount-only hints remain available in normal mode.
    if(size.x<.01f||size.y<.01f||size.z<4||size.x>1024||size.y>1024||size.z>8192||std::abs(b.z.z)<.99f)return;
    const bool thin_x=size.x<size.y;
    const float thickness=thin_x?size.x:size.y,width=thin_x?size.y:size.x;
    if(thickness*2>width)return;
    const Vec local=mul({dot(sub(eye,r.origin),b.x),dot(sub(eye,r.origin),b.y),dot(sub(eye,r.origin),b.z)},1/r.scale);
    for(int side=0;side<2;++side)
    {
        if(bool(side)!=sides)continue;
        const int axis=(thin_x?0:1)^(side?1:0);
        const Vec direction=axis?b.y:b.x;
        const float half=(axis?size.x:size.y)*r.scale*.5f;
        for(float sign:{-1.f,1.f})
        {
            Vec p{std::clamp(local.x,r.mins.x,r.maxs.x),std::clamp(local.y,r.mins.y,r.maxs.y),std::clamp(local.z,r.mins.z,r.maxs.z)};
            if(axis)p.y=sign<0?r.mins.y:r.maxs.y;else p.x=sign<0?r.mins.x:r.maxs.x;
            const Vec point=transform(r,b,p),normal=mul(direction,sign);
            if(!finite(point)||horizontal_distance(eye,point)>reach)continue;
            out.push_back({point,normal,{-normal.y,normal.x,0},half,bottom,top,r.handle,bool(side),true});
        }
    }
}
}
void geometry_detail::targets(std::span<const Record> records,Vec origin,float reach,bool sides_only,std::vector<Target> &out)
{
    out.clear();if(!finite(origin)||!std::isfinite(reach)||reach<=0)return;
    reach=std::min(reach,1024.f);
    for(size_t i=0;i<std::min<size_t>(records.size(),128);++i)append(records[i],origin,reach,sides_only,out);
    std::sort(out.begin(),out.end(),[&](const auto &a,const auto &b) {
        const auto da=horizontal_distance(a.point,origin),db=horizontal_distance(b.point,origin);
        if(da!=db)return da<db;
        if(a.has_face!=b.has_face)return a.has_face>b.has_face;
        if(a.handle!=b.handle)return a.handle<b.handle;
        return a.side<b.side;
    });
    if(out.size()>16)out.resize(16);
}
}


#ifndef MORI_FIREMAN_GEOMETRY_OFFLINE
// botox host: EntitySystem + schema reads in place of Mori's CGameEntitySystem / CHandle / native::field
#include "host.h"
#include "../../../../valve/functions/entity_system.h"
#include <chrono>
#include <cstring>
#include <string>
#undef min
#undef max
namespace mori::movement::fr
{
namespace
{
constexpr int ENT_ENTRY_MASK=0x7fff;
struct Cached {std::uint32_t handle{};C_BaseEntity *entity{};geometry_detail::Record record;};
std::vector<Cached> ladders;
int cursor{};
std::string map;
std::chrono::steady_clock::time_point next;
bool raw_identity(C_BaseEntity *entity,std::uint32_t *out)
{
    __try
    {
        if(!entity)return false;
        void *identity{};const auto at=SolacePort::Field("CEntityInstance","m_pEntity");
        if(!at||!native::copy(reinterpret_cast<char *>(entity)+at,&identity,sizeof(identity))||!identity)return false;
        if(!native::copy(static_cast<char *>(identity)+0x10,out,sizeof(*out))||*out==0xffffffffu)return false;
        return EntitySystem::GetEntityByHandle(C_BaseHandle(*out))==entity;
    }
    __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
bool ladder_class(C_BaseEntity *entity)
{
    __try
    {
        const auto *binding=entity->GetSchemaClassBinding();
        if(!binding)return false;
        const char *name=binding->szName;
        if(!name)return false;
        char text[64]{};
        for(size_t i=0;i+1<sizeof(text);++i)
        {
            if(!native::copy(name+i,text+i,1))return false;
            if(!text[i])return !std::strcmp(text,"C_FuncLadder");
        }
        return false;
    }
    __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
C_BaseEntity *raw_entity(int index)
{
    __try{return EntitySystem::GetEntityByIndex(index);}
    __except(EXCEPTION_EXECUTE_HANDLER){return nullptr;}
}
bool enabled(C_BaseEntity *entity)
{
    const auto disabled=native::field<bool>(entity,"C_FuncLadder","m_bDisabled");
    const auto fake=native::field<bool>(entity,"C_FuncLadder","m_bFakeLadder");
    return disabled&&fake&&!*disabled&&!*fake;
}
bool read(C_BaseEntity *entity,geometry_detail::Record &out)
{
    if(!ladder_class(entity)||!enabled(entity))return false;
    const auto top=native::field<Vec>(entity,"C_FuncLadder","m_vecPlayerMountPositionTop");
    const auto bottom=native::field<Vec>(entity,"C_FuncLadder","m_vecPlayerMountPositionBottom");
    const auto scene=native::field<void *>(entity,"C_BaseEntity","m_pGameSceneNode");
    if(!top||!bottom||!finite(*top)||!finite(*bottom)||!scene||!*scene)return false;
    if(native::field<bool>(*scene,"CGameSceneNode","m_bDormant").value_or(true))return false;
    out={};out.mount_top=*top;out.mount_bottom=*bottom;
    const auto collision=SolacePort::Field("C_BaseModelEntity","m_Collision");
    if(!collision)return true;
    auto *object=reinterpret_cast<char *>(entity)+collision;
    const auto minimum=native::field<Vec>(object,"CCollisionProperty","m_vecMins");
    const auto maximum=native::field<Vec>(object,"CCollisionProperty","m_vecMaxs");
    const auto origin=native::field<Vec>(*scene,"CGameSceneNode","m_vecAbsOrigin");
    const auto rotation=native::field<std::array<float,3>>(*scene,"CGameSceneNode","m_angAbsRotation");
    const auto scale=native::field<float>(*scene,"CGameSceneNode","m_flAbsScale");
    if(minimum&&maximum&&origin&&rotation&&scale)
    {out.mins=*minimum;out.maxs=*maximum;out.origin=*origin;out.angles=*rotation;out.scale=*scale;out.bounds=true;}
    return true;
}
void update()
{
    const auto now=std::chrono::steady_clock::now();if(now<next)return;
    next=now+std::chrono::milliseconds(100);
    const int highest=EntitySystem::GetHighestEntityIndex();
    if(highest<0||highest>ENT_ENTRY_MASK){ladders.clear();return;}
    for(int n=0;n<256&&cursor<=highest;++n,++cursor)
    {
        auto *entity=raw_entity(cursor);std::uint32_t handle{};
        if(!raw_identity(entity,&handle)||!ladder_class(entity)||ladders.size()>=128)continue;
        if(std::find_if(ladders.begin(),ladders.end(),[&](const auto &v){return v.handle==handle;})!=ladders.end())continue;
        geometry_detail::Record record;if(!read(entity,record))continue;record.handle=handle;
        ladders.push_back({handle,entity,record});
    }
    if(cursor>highest)cursor=0;
    std::erase_if(ladders,[&](Cached &value) {
        auto *entity=raw_entity(int(value.handle&ENT_ENTRY_MASK));std::uint32_t current{};
        if(entity!=value.entity||!raw_identity(entity,&current)||current!=value.handle||!read(entity,value.record))return true;
        value.record.handle=value.handle;return false;
    });
}
}
void geometry_reset(){ladders.clear();cursor=0;map.clear();next={};}
void geometry_targets(Vec origin,float reach,bool sides_only,std::vector<Target> &out)
{
    out.clear();
    const std::string level=native::map_key();
    if(level.empty()){geometry_reset();return;}
    if(map!=level){geometry_reset();map=level;}
    update();
    std::array<geometry_detail::Record,128> records;size_t count=0;
    for(const auto &value:ladders)
    {
        // Recheck current identity and enable state when publishing a cached
        // hint, even between the bounded 100ms geometry refreshes.
        auto *entity=raw_entity(int(value.handle&ENT_ENTRY_MASK));std::uint32_t current{};
        if(entity==value.entity&&raw_identity(entity,&current)&&current==value.handle&&enabled(entity))records[count++]=value.record;
    }
    geometry_detail::targets(std::span(records.data(),count),origin,reach,sides_only,out);
}
}
#endif
