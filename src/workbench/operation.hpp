#pragma once
#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <stdexcept>
#include <string>
#include <utility>

namespace workbench {
class OperationCancelled final : public std::runtime_error {
public:
    OperationCancelled():std::runtime_error("Operation cancelled; uncommitted output removed"){}
};
struct OperationProgress {
    std::string phase;
    std::uint64_t completed=0,total=0;
};
// CPU-only cooperative control. An observer runs on the operation thread,
// outside the state lock, and can be used by headless clients as well as tests.
class OperationControl {
    std::atomic<bool> cancel_{false};
    mutable std::mutex mutex_;
    OperationProgress progress_;
    bool cancelable_=true;
    const std::function<void(const OperationProgress&)> observer_;
public:
    explicit OperationControl(std::function<void(const OperationProgress&)> observer={}):observer_(std::move(observer)){}
    void request_cancel()noexcept{std::lock_guard<std::mutex> lock(mutex_);if(cancelable_)cancel_.store(true,std::memory_order_relaxed);}
    bool cancelable()const noexcept{std::lock_guard<std::mutex> lock(mutex_);return cancelable_;}
    // The owner calls this immediately before replacing live state. A cancel
    // accepted before the barrier aborts; later requests cannot interrupt the
    // short CUDA commit or recovery of its protected receiver record.
    void begin_commit(){std::lock_guard<std::mutex> lock(mutex_);check_cancel();cancelable_=false;}
    bool cancel_requested()const noexcept{return cancel_.load(std::memory_order_relaxed);}
    OperationProgress progress()const{std::lock_guard<std::mutex> lock(mutex_);return progress_;}
    void check_cancel()const{if(cancel_requested())throw OperationCancelled();}
    void checkpoint(std::uint64_t completed,std::uint64_t total,const char* phase){
        check_cancel();OperationProgress snapshot;
        {std::lock_guard<std::mutex> lock(mutex_);if(phase)progress_.phase=phase;
            progress_.completed=completed;progress_.total=total;snapshot=progress_;}
        if(observer_)observer_(snapshot);check_cancel();
    }
};
inline thread_local OperationControl* current_operation=nullptr;
class OperationScope {
    OperationControl* previous_;
public:
    explicit OperationScope(OperationControl& control)noexcept:previous_(current_operation){current_operation=&control;}
    ~OperationScope(){current_operation=previous_;}
    OperationScope(const OperationScope&)=delete;
    OperationScope& operator=(const OperationScope&)=delete;
};
inline void operation_checkpoint(std::uint64_t completed=0,std::uint64_t total=0,const char* phase=nullptr){
    if(current_operation)current_operation->checkpoint(completed,total,phase);
}
} // namespace workbench
