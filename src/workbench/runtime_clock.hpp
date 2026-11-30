#pragma once
#include <cmath>
#include <cstdint>
#include <stdexcept>

namespace workbench {
// Wall time for the current session. The caller supplies steady-clock time
// and marks actual running intervals; paused frames never add elapsed time.
class RuntimeClock {
    bool initialized_=false,running_=false;
    std::uint64_t revision_=0;
    double last_=0,accumulated_=0;
    void validate(double now)const{
        if(!std::isfinite(now)||(initialized_&&now<last_))throw std::invalid_argument("Invalid monotonic runtime clock");
    }
public:
    void reset()noexcept{*this=RuntimeClock{};}
    void synchronize(std::uint64_t revision,bool running,double now){
        validate(now);
        if(!initialized_||revision!=revision_){initialized_=true;revision_=revision;accumulated_=0;}
        else if(running_)accumulated_+=now-last_;
        last_=now;running_=running;
    }
    double elapsed(double now)const{
        validate(now);return initialized_?accumulated_+(running_?now-last_:0):0;
    }
};
}
