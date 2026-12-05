#pragma once
// Mori native::field / native::copy on botox: schema offset of the declaring class (SolacePort::Field), SEH-guarded read.
#include "../solace_common.h"
#include "../mori_shared/native.h"
#include <optional>
#include <string>
#undef min
#undef max
namespace mori::movement::fr::native
{
inline bool copy(const void *from,void *to,std::size_t size){return shared::copy(from,to,size);}
template<class T>std::optional<T> field(const void *p,const char *type,const char *name)
{
    const auto offset=SolacePort::Field(type,name);T value{};
    if(!p||!offset||!copy(static_cast<const char *>(p)+offset,&value,sizeof(T)))return std::nullopt;
    return value;
}
// Mori keys its per-map state on the level name; botox has no level name reader on the game thread, the CGlobalVars
// block is swapped per map (interfaces.h), so its address names the map. Empty: not in game.
inline std::string map_key()
{
    if(!Interfaces::pEngineClient||!Interfaces::pEngineClient->IsInGame()||!Interfaces::GlobalVars())return {};
    char text[32];std::snprintf(text,sizeof(text),"%p",static_cast<void *>(Interfaces::GlobalVars()));return text;
}
}
