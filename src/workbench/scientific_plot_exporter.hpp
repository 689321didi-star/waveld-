#pragma once
#include "model.hpp"
#include "cpu_task.hpp"
#include <filesystem>

namespace workbench {
struct ScientificPlotOptions {
    // Protocol v1 kinds: wavefield, gather, wiggle, trace.
    int kind=0,component=2,axis=1,layer=0,format=0,dpi=300;
    std::size_t first_receiver=0,receiver_count=0;
    int normalization=0,max_traces=80;
    double width_inches=7,height_inches=4.5,clip_percentile=100,wiggle_scale=.45;
};
struct ScientificPlotSnapshot {
    ScientificPlotOptions options;
    std::vector<float> pixels; // wavefield only; row-major [vertical][horizontal]
    wave3d::Grid3D grid;
    std::array<double,3> origin{};
    std::uint64_t revision=0;
    std::size_t completed_steps=0,rows=0,columns=0;
    double velocity_time=0,stress_time=0;
};
// No GL resources, borrowed buffers, controller or solver ownership.
class ScientificPlotExporter {
    CpuTask worker_;
    std::filesystem::path output_;
    bool failed_=false;
    std::string message_;
public:
    bool busy()const{return worker_.busy();}
    bool failed()const{return failed_;}
    const std::string& message()const{return message_;}
    const std::filesystem::path& output()const{return output_;}
    void fail(std::string text){failed_=true;message_=std::move(text);}
    bool poll();
    void start(const std::filesystem::path& interpreter,const std::filesystem::path& script,const std::filesystem::path& job,int format);
    void cancel(){if(worker_.busy())worker_.request_cancel();}
    static std::filesystem::path create_job(const std::filesystem::path& directory);
    // record must be frozen until this CPU-only write returns. No pointers are
    // retained: Python receives only the independent, completed files.
    static void write_snapshot(const std::filesystem::path& job,const ScientificPlotSnapshot&,const Record* record=nullptr);
    static void run_python(const std::filesystem::path& interpreter,const std::filesystem::path& script,const std::filesystem::path& job,int format);
};
}
