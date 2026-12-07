#pragma once
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <string>

namespace movement::texturebug::air_log
{
struct Reasons
{
    std::array<const char*,6> text{};std::array<int,6> times{};int count{},other{};
    void add(const char* reason)
    {
        if(!reason)reason="?";
        int at=0;
        while(at<count&&std::strcmp(text[at],reason)!=0)++at;
        if(at<count)++times[at];
        else if(count<int(text.size())){text[count]=reason;times[count++]=1;}
        else ++other;
    }
    std::string str()const
    {
        std::array<int,6> order{0,1,2,3,4,5};
        std::stable_sort(order.begin(),order.begin()+count,[&](int a,int b){return times[a]>times[b];});
        std::string out;
        for(int i=0;i<count;++i)out+=(i?"; ":"")+std::string(text[order[i]])+" x"+std::to_string(times[order[i]]);
        if(other)out+="; other x"+std::to_string(other);
        return out.empty()?"-":out;
    }
};

struct Sample
{
    bool owns{},ground{},wall{},caught{},head_asked{},head_starved{},head_proposed{},head_owns{};
    bool rise_asked{},rise_proposed{},rise_owns{},stopped{},confirmed{},better{},out_of_time{};
    const char *reason="?",*head_reason="?",*rise_reason="?";
    double z{},speed{},gap{},target{},ms{};
    int brakes{};
};

inline const char* stage(const Sample& s)
{
    return s.head_owns?s.head_reason:s.confirmed?"stopped, seen on real roots":s.stopped?"stop predicted, awaiting real roots":
        s.rise_owns?"rise-assisted contact, not stopped":s.better?"braking on a held seam":
        s.caught?"seam held, no better brake verified":"steering to a seam, not caught";
}

struct Miss
{
    int cmds{},walls{},head_asked{},head_starved{},head_proposed{},rise_asked{},rise_proposed{},out_of_time{};
    double nearest=1e9;
    Reasons why,head,rise;
    bool add(const Sample& s)
    {
        if(s.owns||s.ground)return false;
        ++cmds;why.add(s.reason);
        if(s.wall){++walls;nearest=(std::min)(nearest,s.gap);}
        if(s.head_asked){++head_asked;head_starved+=s.head_starved;head_proposed+=s.head_proposed;head.add(s.head_reason);}
        if(s.rise_asked){++rise_asked;rise_proposed+=s.rise_proposed;rise.add(s.rise_reason);}
        out_of_time+=s.out_of_time;
        return true;
    }
    std::string line()const
    {
        char text[160];
        std::string out="("+std::to_string(cmds)+" airborne cmds): "+why.str();
        if(walls){std::snprintf(text,sizeof(text)," | wall in reach %d cmds, nearest gap %.4f, search out of time %d",walls,nearest,out_of_time);out+=text;}
        if(head_asked){std::snprintf(text,sizeof(text)," | head lip asked %d (no time left %d, proposed %d): ",head_asked,head_starved,head_proposed);out+=text+head.str();}
        if(rise_asked){std::snprintf(text,sizeof(text)," | rise asked %d (proposed %d): ",rise_asked,rise_proposed);out+=text+rise.str();}
        return out;
    }
};

struct Hold
{
    int cmds{},approach{},seam{},head{},rise{},stopped{},confirmed{},run{},longest{},brakes{},better{},out_of_time{};
    double z_first{},z_last{},speed_first{},speed_last{},speed_low{},gap_min=1e9,gap_max=-1e9,target{};
    void add(const Sample& s)
    {
        if(!cmds){z_first=s.z;speed_first=speed_low=s.speed;}
        ++cmds;z_last=s.z;speed_last=s.speed;speed_low=(std::min)(speed_low,s.speed);
        if(s.head_owns)++head;else if(s.rise_owns)++rise;else if(s.caught)++seam;else ++approach;
        if(s.wall&&!s.head_owns){gap_min=(std::min)(gap_min,s.gap);gap_max=(std::max)(gap_max,s.gap);target=s.target;}
        stopped+=s.stopped||s.confirmed;confirmed+=s.confirmed;
        run=s.confirmed?run+1:0;longest=(std::max)(longest,run);
        brakes+=s.brakes;better+=s.better;out_of_time+=s.out_of_time;
    }
    bool caught()const{return seam+head+rise>0;}
    std::string line(const char* why)const
    {
        char text[420];
        const bool gap=gap_min<=gap_max;
        std::snprintf(text,sizeof(text),"%d cmds (%d steering, %d on a seam, %d on a head lip, %d rise), stopped %d (%d seen live, %d in a row), z %.3f -> %.3f, %.1f -> %.1f u/s (lowest %.1f), gap %.5f .. %.5f (target %.5f), brake trials %d (%d better), search out of time %d: %s",
            cmds,approach,seam,head,rise,stopped,confirmed,longest,z_first,z_last,speed_first,speed_last,speed_low,
            gap?gap_min:0.,gap?gap_max:0.,target,brakes,better,out_of_time,why?why:"?");
        return text;
    }
};
}
