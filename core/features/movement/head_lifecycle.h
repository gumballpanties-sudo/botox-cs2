#pragma once
#include <cstdint>

namespace head_lifecycle
{
// A later CreateMove pass is another decision for this command, not another
// elapsed movement command. Reevaluate it from the same logical baseline.
template<class State> class CommandState
{
public:
    void begin(std::uint32_t command,State& state)
    {
        if(valid_&&command_==command)state=before_;
        else {before_=state;command_=command;valid_=true;}
    }
    void reset(){valid_=false;before_={};command_=0;}
private:
    State before_{};std::uint32_t command_{};bool valid_{};
};
}
