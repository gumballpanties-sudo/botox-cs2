#include "native.h"
#include "../trick_common.h"
#include <bitset>
#include <algorithm>
#include <cmath>
#include <cstring>
#undef min
#undef max
namespace movement::shared
{
namespace
{
struct Variable {const char *name;CConVar *value{};};
Variable vars[]={
    {"sv_gravity"},{"sv_airaccelerate"},{"sv_air_max_wishspeed"},
    {"sv_maxvelocity"},{"sv_maxspeed"},{"sv_bounce"},
    {"sv_walkable_normal"},{"sv_standable_normal"},{"sv_stepsize"},
    {"sv_staminarecoveryrate"},{"sv_timebetweenducks"},{"sv_friction"},
    {"sv_stopspeed"},{"sv_accelerate"},{"sv_step_move_vel_min"},
    {"sv_jump_precision_enable"},{"sv_legacy_jump"},
    {"sv_optimizedmovement"},{"sv_quantize_movement_input"},
    {"sv_subtick_movement_view_angles"},{"sv_accelerate_use_weapon_speed"},
    {"sv_enablebunnyhopping"},{"sv_jump_impulse"},
    {"sv_bhop_time_window"},{"sv_jump_spam_penalty_time"},
    {"sv_autobunnyhopping"}
};
bool initialized{},bindings_ready{};
ULONGLONG next_startup_retry{};
std::uintptr_t encoder_limit_address{},encoder_table_address{};
void cache_var(CConVar *v)
{
    if(!v || !v->szName)return;
    for(auto &entry:vars)if(!std::strcmp(entry.name,v->szName))entry.value=v;
}
bool velocity_coders(void *pawn,physics::MoveVars_t &mv)
{
    unsigned limit{};const void **table{};
    if(!encoder_limit_address || !encoder_table_address ||
       !copy(reinterpret_cast<void *>(encoder_limit_address),&limit,4) || !limit || limit>65536 ||
       !copy(reinterpret_cast<void *>(encoder_table_address),&table,8) || !table)
        return false;
    const auto offset=TrickCore::Field("C_BaseEntity","m_vecVelocity");
    if(!offset)return false;
    // CNetworkVelocityVector's inner schema is registered by server.dll. The
    // current client uses that same verified 40-byte encoded field layout.
    if(offset!=0x430)return false;
    for(int i=0;i<3;++i)
    {
        const auto axis=16+i*8;
        std::uint16_t reg{};const std::byte *encoder{};std::array<std::byte,32> data{};
        if(!copy(static_cast<char *>(pawn)+offset+axis+4,&reg,2) || reg>=limit ||
           !copy(table+reg,&encoder,8) || !encoder || !copy(encoder,data.data(),data.size()))
            return false;
        auto &q=mv.velCoder[i];std::memcpy(&q,data.data(),24);
        q.bits=std::to_integer<unsigned char>(data[29]);q.flags=std::to_integer<unsigned char>(data[30]);
        q.valid=std::isfinite(q.low) && std::isfinite(q.high) && q.low<q.high &&
            std::isfinite(q.scale) && std::isfinite(q.inv) && q.scale>0 && q.inv>0;
        if(!q.valid)return false;
    }
    mv.coderValid=1;return true;
}
// IEngineCVar::FindVarByIndex (tier0, the same pattern botox's IEngineCvar uses)
CConVar *find_var_by_index(void *cvars,std::uint64_t index)
{
    using Fn=CConVar *(__fastcall *)(void *,std::uint64_t);
    static const auto fn=reinterpret_cast<Fn>(Utils::Memory::SignatureScan("tier0.dll","48 89 5C 24 ? 48 89 74 24 ? 57 48 83 EC ? 48 8B DA 48 8D B9 ? ? ? ? 48 8B F1 FF 15 ? ? ? ? 8B D0 39 47 ? 75 ? 66 FF 47 ? EB ? 8B 07 90 85 C0 75 ? B9 ? ? ? ? F0 0F B1 0F 75 ? 66 C7 47 ? ? ? 89 57 ? EB ? 48 8B CF E8 ? ? ? ? BA"));
    return fn?fn(cvars,index):nullptr;
}
}
bool copy(const void *from,void *to,std::size_t size)
{
    __try{std::memcpy(to,from,size);return true;}
    __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
const TraceApi &trace_api()
{
    static TraceApi api;static bool resolved{};
    if(resolved)return api;
    resolved=true;
    // trick_common.cpp's signatures (TracePlayerBBox, the movement filter call, lea rcx,[rbx+0x7b0]) and
    // GetTraceMask's (0x8e11e0) prologue widened to a unique pattern; all four checked against client.dll build 14201
    api.hull=reinterpret_cast<TraceApi::Hull>(Utils::Memory::SignatureScan("client.dll",
        "48 89 74 24 18 55 57 41 54 41 55 41 56 48 8D AC 24 60 FF FF FF 48 81 EC A0 01 00 00 4C 8B B5 F0 00 00 00"));
    if(auto *call=Utils::Memory::SignatureScan("client.dll","00 00 41 B8 00 01 00 00 E8 ? ? ? ? 4C 39 7F 38"))
        api.filter=reinterpret_cast<TraceApi::Filter>(Utils::Memory::RelativeAddress(call+8,1,5));
    api.mask=reinterpret_cast<TraceApi::Mask>(Utils::Memory::SignatureScan("client.dll",
        "40 53 48 83 EC 20 48 83 79 38 00 48 8B D9 75 05 E8 ? ? ? ? 48 8B 4B 38 48 85 C9 74 ? 8B 81 ? ? ? ? C1 E8 04 A8 01"));
    if(auto *lea=Utils::Memory::SignatureScan("client.dll","48 8D 8B ? ? ? ? 48 89 44 24 28 48 8D 45 80 F3 0F 11 44 24 68 F3 0F 58 05"))
        api.context=*reinterpret_cast<std::uint32_t *>(lea+3);
    if(!api.ready())
        MESSAGE_ERROR("[physics] movement trace missing (hull %p, filter %p, mask %p, context +0x%X): pixelsurf off",
            reinterpret_cast<void *>(api.hull),reinterpret_cast<void *>(api.filter),reinterpret_cast<void *>(api.mask),api.context);
    return api;
}
void initialize()
{
    if(initialized && bindings_ready)return;
    const auto now=GetTickCount64();
    if(initialized && now<next_startup_retry)return;
    next_startup_retry=now+1000;
    auto *cvars=Interfaces::pConVar;if(!cvars)return;
    for(auto &v:vars)if(!v.value)v.value=cvars->GetConVar(v.name);
    // The public iterator omits developer cvars. Read their registry indices
    // without unlocking flags or changing values; index lookup retains its lock.
    std::byte *nodes{};std::uint16_t index{};
    if(copy(reinterpret_cast<char *>(cvars)+0x50,&nodes,8) && nodes &&
       copy(reinterpret_cast<char *>(cvars)+0x58,&index,2))
    {
        static std::bitset<65536> visited;visited.reset();
        while(index!=0xffff && !visited[index])
        {
            visited.set(index);cache_var(find_var_by_index(cvars,index));
            if(!copy(nodes+std::size_t(index)*16+0xa,&index,2))break;
        }
    }
    bindings_ready=trace_api().ready();
    const auto tier=GetModuleHandleW(L"tier0.dll");
    const auto encoder=reinterpret_cast<std::uintptr_t>(tier?GetProcAddress(tier,"GetQuantizedFloatEncoderByReg"):nullptr);
    std::array<unsigned char,24> code{};
    constexpr unsigned char prefix[]{0x48,0x83,0xec,0x48,0x0f,0xb7,0x01,0x3b,0x05};
    if(encoder && copy(reinterpret_cast<void *>(encoder),code.data(),code.size()) && !std::memcmp(code.data(),prefix,sizeof(prefix)))
    {
        std::int32_t count{},table{};std::memcpy(&count,code.data()+9,4);std::memcpy(&table,code.data()+20,4);
        encoder_limit_address=encoder+13+count;encoder_table_address=encoder+24+table;
    }
    else bindings_ready=false;
    for(const auto &v:vars)if(!v.value){bindings_ready=false;MESSAGE_INFO("[physics] required cvar unavailable: %s",v.name);}
    initialized=true;
    MESSAGE_INFO("[physics] private physics / native tracing %s",bindings_ready?"ready":"unavailable");
}
bool velocity_encoding(void *pawn,std::array<physics::Coder_t,3> &out)
{
    if(!initialized||!bindings_ready)initialize();
    if(!initialized||!bindings_ready||!pawn)return false;
    physics::MoveVars_t values{};const bool ok=velocity_coders(pawn,values);
    if(!ok)return false;
    std::copy_n(values.velCoder,3,out.begin());return true;
}
}
