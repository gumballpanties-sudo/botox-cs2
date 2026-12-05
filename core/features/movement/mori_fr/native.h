#pragma once
#include "options.h"
#include <string>
class CUserCmd;
class CCSPlayerController;
namespace mori::movement::fr
{
struct Status
{
    bool active{},owns{},predicted{},hit{},side{};
    std::string reason="Idle";unsigned steps{},traces{};
    std::string phase="Idle";unsigned sequence{};
    bool bottom_known{},floor_known{};
    float height{},vertical_speed{},gap{},bottom{},floor_z{},cooldown{};
    double milliseconds{},worst_ms{};
};
// botox: the binds' held state comes from botox keybinds (Mori BindState hold / toggle = Keybind::IsActive)
bool begin(const Options &,bool key_active,bool side_key_active,unsigned actor,unsigned sequence);
bool run(CUserCmd *,void *pawn,void *movement,CCSPlayerController *,unsigned sequence,const Options &);
bool finish(CUserCmd *);
void yield(const char *owner=nullptr);
void reset();
}
