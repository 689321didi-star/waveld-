#pragma once
#include "operation.hpp"
#include <condition_variable>
#include <chrono>
#include <exception>
#include <memory>
#include <thread>

namespace workbench {
// One CPU worker, with explicit requests back to the owning graphics thread.
// poll/shutdown must be called by that owner; neither worker nor progress
// callbacks may call OpenGL, CUDA, ImGui or mutate the controller directly.
class CpuTask {
public:
    enum class Result { Success, Cancelled, Failed };
private:
    struct MainCall {std::function<void()> function;std::exception_ptr error;bool done=false,announced=false;};
    std::unique_ptr<OperationControl> control_;
    std::thread worker_;
    const std::thread::id owner_=std::this_thread::get_id();
    mutable std::mutex mutex_;
    std::condition_variable changed_;
    std::shared_ptr<MainCall> pending_;
    bool busy_=false,done_=false;
    Result result_=Result::Success;
    std::string error_,label_;
    void require_owner()const{if(std::this_thread::get_id()!=owner_)throw std::logic_error("Background task dispatched from a non-owner thread");}
public:
    CpuTask()=default;
    CpuTask(const CpuTask&)=delete;
    CpuTask& operator=(const CpuTask&)=delete;
    ~CpuTask(){shutdown();}
    bool busy()const noexcept{return busy_;}
    const std::string& label()const noexcept{return label_;}
    Result result()const noexcept{return result_;}
    const std::string& error()const noexcept{return error_;}
    OperationControl& control(){return *control_;}
    OperationProgress progress()const{return control_?control_->progress():OperationProgress{};}
    bool cancelable()const noexcept{return control_&&control_->cancelable();}
    void request_cancel()noexcept{if(control_)control_->request_cancel();}
    void start(std::string label,std::function<void(CpuTask&)> function){
        require_owner();if(busy_)throw std::logic_error("Another file or model operation is still active");
        control_=std::make_unique<OperationControl>();label_=std::move(label);error_.clear();result_=Result::Success;
        {std::lock_guard<std::mutex> lock(mutex_);pending_.reset();done_=false;}
        busy_=true;
        try{worker_=std::thread([this,function=std::move(function)]{
            OperationScope scope(*control_);Result result=Result::Success;std::string error;
            try{function(*this);}catch(const OperationCancelled& e){result=Result::Cancelled;error=e.what();}
            catch(const std::exception& e){result=Result::Failed;error=e.what();}
            catch(...){result=Result::Failed;error="Unknown background operation failure";}
            {std::lock_guard<std::mutex> lock(mutex_);result_=result;error_=std::move(error);done_=true;}
            changed_.notify_all();
        });}catch(...){busy_=false;throw;}
    }
    void on_main(std::function<void()> function){
        if(std::this_thread::get_id()==owner_)throw std::logic_error("on_main must be requested by the CPU worker");
        auto call=std::make_shared<MainCall>();call->function=std::move(function);
        std::unique_lock<std::mutex> lock(mutex_);pending_=call;changed_.notify_all();
        changed_.wait(lock,[&]{return call->done;});lock.unlock();
        if(call->error)std::rethrow_exception(call->error);
    }
    // Executes at most one queued main-thread operation per call. Returns true
    // once on task completion, after borrowed data and worker captures are gone.
    bool poll(){
        require_owner();if(!busy_)return false;std::shared_ptr<MainCall> call;
        {std::lock_guard<std::mutex> lock(mutex_);
            // Give a critical resource commit one presented frame to display
            // its phase and disabled Cancel button before entering CUDA.
            if(pending_&&!pending_->announced&&!control_->cancelable()){pending_->announced=true;return false;}
            call=std::move(pending_);}
        if(call){std::exception_ptr error;
            try{call->function();}catch(...){error=std::current_exception();}
            {std::lock_guard<std::mutex> lock(mutex_);call->error=error;call->done=true;}
            changed_.notify_all();
        }
        bool done=false;{std::lock_guard<std::mutex> lock(mutex_);done=done_;}
        if(!done)return false;worker_.join();busy_=false;return true;
    }
    void shutdown()noexcept{
        if(!busy_)return;request_cancel();
        // The worker can be waiting for a plane download or an irreversible
        // commit. Drain these requests before controller/context destruction.
        while(busy_){try{if(poll())break;}catch(...){std::terminate();}
            std::unique_lock<std::mutex> lock(mutex_);
            changed_.wait_for(lock,std::chrono::milliseconds(2),[&]{return pending_||done_;});
        }
    }
};
} // namespace workbench
