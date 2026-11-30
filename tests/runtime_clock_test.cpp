#include "workbench/runtime_clock.hpp"
#include <cmath>
#include <cstdio>
#include <limits>
#include <stdexcept>

int main(){
    int checks=0;
    const auto equal=[&](double actual,double expected){++checks;if(std::abs(actual-expected)>1e-10)throw std::runtime_error("Runtime includes paused time or loses running time");};
    const auto rejects=[&](auto action){++checks;try{action();}catch(const std::invalid_argument&){return;}throw std::runtime_error("Invalid runtime timestamp accepted");};
    try{
        workbench::RuntimeClock clock;equal(clock.elapsed(0),0);
        clock.synchronize(1,false,0);clock.synchronize(1,true,1);equal(clock.elapsed(3),2);
        clock.synchronize(1,false,3);equal(clock.elapsed(100),2);
        clock.synchronize(1,true,100);equal(clock.elapsed(104),6);
        clock.synchronize(1,false,104);equal(clock.elapsed(200),6);
        // Stepping while otherwise paused contributes only the step interval.
        clock.synchronize(1,true,200);clock.synchronize(1,false,200.25);equal(clock.elapsed(500),6.25);
        // Model/session replacement starts a new wall clock, regardless of
        // how long an earlier shot ran or remained paused.
        clock.synchronize(2,true,500);equal(clock.elapsed(501),1);
        clock.synchronize(2,false,501);equal(clock.elapsed(1000),1);
        clock.synchronize(3,false,1000);equal(clock.elapsed(2000),0);
        rejects([&]{clock.synchronize(3,true,999);});rejects([&]{clock.elapsed(999);});
        rejects([&]{clock.synchronize(4,false,std::numeric_limits<double>::quiet_NaN());});
        rejects([&]{clock.elapsed(std::numeric_limits<double>::infinity());});
        clock.reset();equal(clock.elapsed(0),0);clock.synchronize(1,true,0);clock.synchronize(1,false,.125);equal(clock.elapsed(10),.125);
        std::printf("Runtime clock passed: %d checks; wall time, pause/resume, single-step intervals, session reset and monotonic timestamp validation\n",checks);return 0;
    }catch(const std::exception& error){std::fprintf(stderr,"%s\n",error.what());return 1;}
}
