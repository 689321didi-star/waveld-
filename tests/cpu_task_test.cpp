#include "workbench/cpu_task.hpp"
#include <iostream>

using namespace workbench;
void require(bool value,const char* message){if(!value)throw std::runtime_error(message);}
void drain(CpuTask& task){const auto limit=std::chrono::steady_clock::now()+std::chrono::seconds(5);while(task.busy()){
    task.poll();if(std::chrono::steady_clock::now()>limit)throw std::runtime_error("CPU task dispatch timed out");std::this_thread::yield();}}
int main(){try{
    const auto owner=std::this_thread::get_id();CpuTask task;std::atomic<int> phase{0};int committed=0;
    task.start("Dispatch",[&](CpuTask& t){require(std::this_thread::get_id()!=owner,"Work did not leave owner thread");
        operation_checkpoint(1,2,"CPU preparation");t.on_main([&]{require(std::this_thread::get_id()==owner,"Commit left owner thread");++committed;});phase=1;});
    drain(task);require(task.result()==CpuTask::Result::Success&&phase==1&&committed==1,"Successful task was not committed");
    phase=0;task.start("Cancel",[&](CpuTask&){phase=1;while(phase==1)std::this_thread::yield();operation_checkpoint(0,1,"Cancelable");++committed;});
    while(!phase.load())std::this_thread::yield();task.request_cancel();phase=2;drain(task);
    require(task.result()==CpuTask::Result::Cancelled&&committed==1,"Accepted cancel changed committed state");
    phase=0;task.start("Commit barrier",[&](CpuTask& t){t.control().begin_commit();phase=1;while(phase==1)std::this_thread::yield();
        operation_checkpoint(1,1,"Committing");t.on_main([&]{++committed;});});
    while(!phase.load())std::this_thread::yield();require(!task.cancelable(),"Commit barrier remained cancelable");task.request_cancel();phase=2;drain(task);
    require(task.result()==CpuTask::Result::Success&&committed==2,"Late cancel interrupted critical commit");
    task.start("Owner exception",[](CpuTask& t){t.on_main([]{throw std::runtime_error("owner failure");});});drain(task);
    require(task.result()==CpuTask::Result::Failed&&task.error()=="owner failure","Owner exception was lost");
    phase=0;task.start("Close pending dispatch",[&](CpuTask& t){t.control().begin_commit();phase=1;t.on_main([&]{++committed;});});
    while(!phase.load())std::this_thread::yield();task.shutdown();require(!task.busy()&&committed==3,"Shutdown dropped a critical main-thread request");
    // Once a writer has committed, its completion callback must survive a late
    // cancellation. No hidden check may misreport/remove that successful file.
    phase=0;task.start("Committed file",[&](CpuTask& t){phase=1;while(phase==1)std::this_thread::yield();t.on_main([&]{++committed;});});
    while(!phase.load())std::this_thread::yield();task.request_cancel();phase=2;drain(task);
    require(task.result()==CpuTask::Result::Success&&committed==4,"Late cancel discarded a committed output notification");
    std::cout<<"CPU task passed: owner dispatch, cooperative cancel, commit barrier, exception propagation, shutdown drain, committed output\n";return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
