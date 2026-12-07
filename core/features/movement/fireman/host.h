#pragma once
// native::field / native::copy: schema offset of the declaring class (TrickCore::Field), SEH-guarded read.
#include "../shared/trick_common.h"
#include "../shared/physics/native.h"
#include <optional>
#include <string>
#undef min
#undef max
namespace movement::fireman::native
{
inline bool copy(const void *from,void *to,std::size_t size){return shared::copy(from,to,size);}
template<class T>std::optional<T> field(const void *p,const char *type,const char *name)
{
    const auto offset=TrickCore::Field(type,name);T value{};
    if(!p||!offset||!copy(static_cast<const char *>(p)+offset,&value,sizeof(T)))return std::nullopt;
    return value;
}
// per-map state key: there is no level name reader on the game thread, the CGlobalVars
// block is swapped per map (interfaces.h), so its address names the map. Empty: not in game.
inline std::string map_key()
{
    if(!Interfaces::pEngineClient||!Interfaces::pEngineClient->IsInGame()||!Interfaces::GlobalVars())return {};
    char text[32];std::snprintf(text,sizeof(text),"%p",static_cast<void *>(Interfaces::GlobalVars()));return text;
}
}
