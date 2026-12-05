#pragma once
// The protobuf surface Mori's Controller writes (CUserCmd button_states / base / subtick steps, bhop::fraction / add), recorded
// into Output. strafe_entry.cpp writes Output into botox's raw CUserCmd (Apply).
#include "../../../../valve/structs/c_user_cmd.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
namespace mori::movement::advanced_strafe
{
inline constexpr std::uint64_t IN_SPEED=IN_SPRINT;
namespace command {inline bool movement_edited{};}
struct Step
{
    float when{},forward{},left{},yaw{};
    bool has_yaw{};
    void set_when(float v){when=v;}
    void set_analog_forward_delta(float v){forward=v;}
    void set_analog_left_delta(float v){left=v;}
    void set_yaw_delta(float v){yaw=v;has_yaw=true;}
};
struct Output
{
    int base_steps{};
    Step steps[32]{};
    int count{};
    bool move_set{};
    float forward{},left{};
};
struct Angles {float yaw_{};float y() const {return yaw_;}};
// Mori sync() copies button_states into the protobuf; Apply writes button_states into both
struct ButtonsPb
{
    void set_buttonstate1(std::uint64_t){}
    void set_buttonstate2(std::uint64_t){}
    void set_buttonstate3(std::uint64_t){}
};
struct Base
{
    Output *out{};
    Angles angles;
    ButtonsPb pb;
    int subtick_moves_size() const {return out->base_steps+out->count;}
    Step *add_subtick_moves()
    {
        if(out->base_steps+out->count>=32)return nullptr;
        out->steps[out->count]={};
        return &out->steps[out->count++];
    }
    void set_forwardmove(float v){out->move_set=true;out->forward=v;}
    void set_leftmove(float v){out->move_set=true;out->left=v;}
    const Angles &viewangles() const {return angles;}
    ButtonsPb *mutable_buttons_pb(){return &pb;}
};
struct Proto
{
    Base b;
    Base *mutable_base(){return &b;}
    const Base &base() const {return b;}
};
struct Cmd
{
    struct {std::uint64_t buttonstate1{},buttonstate2{},buttonstate3{};} button_states;
    Proto cmd;
};
using CUserCmd=Cmd;
using AppendStep=Step *(*)(Cmd *);
// Mori bunnyhop.h fraction verbatim; add without its swap loop (Apply sorts the real steps, stable: same order)
namespace bhop
{
inline float fraction(int step, int ticks, bool boost = false)
{
    if (!boost || step == 0 || step == ticks) return float(step) / float(ticks);
    if (step == 1) return 1.f / 64.f;
    return float(step - 1) / float(ticks - 1);
}
inline Step *add(Cmd &command, float when, AppendStep append)
{
    auto *base = command.cmd.mutable_base();
    if (base->subtick_moves_size() >= 32) return nullptr;
    auto *step = append ? append(&command) : base->add_subtick_moves();
    if (!step) return nullptr;
    step->set_when(when);
    command::movement_edited = true;
    return step;
}
}
}
