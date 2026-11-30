#pragma once
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#ifdef _WIN32
#include <windows.h>
#ifndef PSAPI_VERSION
#define PSAPI_VERSION 2
#endif
#include <psapi.h>
#endif

namespace workbench {
struct ProcessMemorySample {
    std::size_t private_usage=0,working_set=0,peak_working_set=0,peak_pagefile_usage=0;
};
inline ProcessMemorySample sample_process_memory(){
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS_EX counters{};counters.cb=DWORD(sizeof(counters));
    if(!K32GetProcessMemoryInfo(GetCurrentProcess(),reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters),DWORD(sizeof(counters))))
        throw std::runtime_error("K32GetProcessMemoryInfo failed: "+std::to_string(GetLastError()));
    return {std::size_t(counters.PrivateUsage),std::size_t(counters.WorkingSetSize),std::size_t(counters.PeakWorkingSetSize),std::size_t(counters.PeakPagefileUsage)};
#else
    throw std::runtime_error("Process memory validation requires native Windows");
#endif
}
struct ProcessMemoryPeaks {
    std::size_t sampled_private=0,sampled_working_set=0,os_peak_working_set=0,os_peak_pagefile_usage=0;
    std::uint64_t samples=0;
};

// This worker only queries Windows process counters; CUDA, GL, model and record
// ownership always stays with the main thread. The sampled PrivateUsage peak
// is explicitly distinguished from the OS-maintained process-lifetime peaks.
class ProcessMemorySampler {
    mutable std::mutex mutex_;
    std::condition_variable changed_;
    std::thread worker_;
    bool stopping_=false;
    std::string error_;
    ProcessMemoryPeaks peaks_;
    void observe(const ProcessMemorySample& sample){
        peaks_.sampled_private=std::max(peaks_.sampled_private,sample.private_usage);
        peaks_.sampled_working_set=std::max(peaks_.sampled_working_set,sample.working_set);
        peaks_.os_peak_working_set=std::max(peaks_.os_peak_working_set,sample.peak_working_set);
        peaks_.os_peak_pagefile_usage=std::max(peaks_.os_peak_pagefile_usage,sample.peak_pagefile_usage);++peaks_.samples;
    }
public:
    ProcessMemorySampler(){
        observe(sample_process_memory());
        worker_=std::thread([this]{try{for(;;){const auto sample=sample_process_memory();std::unique_lock<std::mutex> lock(mutex_);observe(sample);
            if(changed_.wait_for(lock,std::chrono::milliseconds(10),[this]{return stopping_;}))break;}}
            catch(const std::exception& error){std::lock_guard<std::mutex> lock(mutex_);error_=error.what();stopping_=true;}});
    }
    ~ProcessMemorySampler(){stop();}
    ProcessMemorySampler(const ProcessMemorySampler&)=delete;
    ProcessMemorySampler& operator=(const ProcessMemorySampler&)=delete;
    void stop()noexcept{
        {std::lock_guard<std::mutex> lock(mutex_);stopping_=true;}changed_.notify_all();if(worker_.joinable())worker_.join();
    }
    ProcessMemorySample sample(){const auto value=sample_process_memory();std::lock_guard<std::mutex> lock(mutex_);
        if(!error_.empty())throw std::runtime_error(error_);observe(value);return value;}
    ProcessMemoryPeaks peaks()const{std::lock_guard<std::mutex> lock(mutex_);if(!error_.empty())throw std::runtime_error(error_);return peaks_;}
};
} // namespace workbench
