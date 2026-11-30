#pragma once
#ifdef WAVE3D_ENABLE_CUDA
#include "controller.hpp"
#include "trace_panel.hpp"
#include "graphics/scalar_target.hpp"
#include "scalar_scope_validation.hpp"
#include "AppLanguage.h"
#include "AppTheme.h"
#include "home.hpp"
#include "imgui_internal.h"
#include "imgui_impl_glfw.h"
#include "imgui_impl_opengl3.h"
#include "implot.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <limits>
#include <stdexcept>

namespace workbench::rendering_performance_detail {
using Clock=std::chrono::steady_clock;
inline double milliseconds(Clock::time_point begin,Clock::time_point end){return std::chrono::duration<double,std::milli>(end-begin).count();}
inline void require(bool value,const char* message){if(!value)throw std::runtime_error(message);}
inline std::uint32_t bits(float value){std::uint32_t result=0;std::memcpy(&result,&value,sizeof(result));return result;}
inline void append_hash(std::uint64_t& hash,float value){hash^=bits(value);hash*=1099511628211ull;}
inline std::uint64_t hash_storage(const Record& record){
    std::uint64_t hash=1469598103934665603ull;
    for(int component=0;component<3;++component)for(const float value:record.values[component]){
        require(std::isfinite(value),"Synthetic trace fixture has a nonfinite raw value");append_hash(hash,value);}
    return hash;
}
inline void hash_samples(const Record& record,std::size_t first,std::uint64_t& hash){
    for(std::size_t sample=first;sample<record.samples;++sample)for(int component=0;component<3;++component)
        for(std::size_t receiver=0;receiver<record.positions.size();++receiver){const float value=record_sample(record,component,receiver,sample);
            require(std::isfinite(value),"Real UI run produced a nonfinite raw receiver sample");append_hash(hash,value);}
}
struct Measurement {
    double wall=0,panel=0,submit=0,wait=0,solver=0;
    std::size_t vertices=0,trace_vertices=0,points=0,samples=0,first=0,channels=0;
};
struct Summary {
    std::size_t frames=0,max_points=0,max_vertices=0;
    double wall=0,panel=0,submit=0,wait=0,solver=0,points=0,vertices=0;
    void add(const Measurement& sample){++frames;wall+=sample.wall;panel+=sample.panel;submit+=sample.submit;wait+=sample.wait;solver+=sample.solver;
        points+=double(sample.points);vertices+=double(sample.trace_vertices);max_points=std::max(max_points,sample.points);max_vertices=std::max(max_vertices,sample.trace_vertices);}
    void print(const char* label)const{const double count=double(std::max(std::size_t(1),frames));
        std::printf("Rendering performance %s frames=%zu wall_ms=%.3f solver_ms=%.3f trace_cpu_ms=%.3f GL_submit_ms=%.3f GL_wait_ms=%.3f trace_points=%.0f trace_vertices=%.0f max_points=%zu max_trace_vertices=%zu\n",
            label,frames,wall/count,solver/count,panel/count,submit/count,wait/count,points/count,vertices/count,max_points,max_vertices);std::fflush(stdout);}
};
inline void bounded_trace(const TracePanel& panel,const Record& record,bool live){
    const auto& metric=panel.render_metrics();const auto expected=live?std::min(record.samples,std::size_t(1000)):record.samples;
    require(metric.live==live&&metric.samples==expected&&metric.first_sample==record.samples-expected,
        "Trace preview did not retain its explicit LIVE/full raw-sample window");
    require(metric.channels==record.positions.size()&&metric.points>0&&metric.vertices>0&&panel.last_plot_height()>0,
        "Rendering performance fixture did not actually draw its receiver traces");
    // The plot's inner height is no larger than its requested panel height.
    // Two signed extrema per half-pixel bucket plus bracketing endpoints.
    const auto per_channel=2*std::size_t(std::ceil(std::max(1.f,panel.last_plot_height()*.5f)))+2;
    require(metric.points<=record.positions.size()*per_channel,"Trace draw points exceeded the screen-space envelope bound");
    require(metric.vertices<=metric.points*32+65536,"Trace draw vertices exceeded the bounded line/label allowance");
    require(panel.cache_bytes()<=32ull*1024*1024,"Rendering performance exceeded the 32 MiB CPU preview budget");
}
inline void begin_frame(){
    glfwPollEvents();ImGui_ImplOpenGL3_NewFrame();ImGui_ImplGlfw_NewFrame();
    ImGui::GetIO().AddFocusEvent(true);ImGui::GetIO().AddMousePosEvent(-1000,-1000);ImGui::NewFrame();
}
inline void submit_frame(GLFWwindow* window,Measurement& result,Clock::time_point begin){
    ImGui::Render();result.vertices=std::size_t(ImGui::GetDrawData()->TotalVtxCount);
    int width=0,height=0;glfwGetFramebufferSize(window,&width,&height);glBindFramebuffer(GL_FRAMEBUFFER,0);
    glViewport(0,0,width,height);glDisable(GL_SCISSOR_TEST);glColorMask(GL_TRUE,GL_TRUE,GL_TRUE,GL_TRUE);glClear(GL_COLOR_BUFFER_BIT);
    const auto submitted=Clock::now();ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());const auto waiting=Clock::now();glFinish();const auto completed=Clock::now();
    glfwSwapBuffers(window);result.submit=milliseconds(submitted,waiting);result.wait=milliseconds(waiting,completed);result.wall=milliseconds(begin,Clock::now());
}
inline Measurement metrics(const TracePanel& panel){const auto& value=panel.render_metrics();Measurement result;
    result.panel=value.cpu_ms;result.trace_vertices=value.vertices;result.points=value.points;result.samples=value.samples;result.first=value.first_sample;result.channels=value.channels;return result;}
inline void trace_isolation(GLFWwindow* window){
    constexpr std::size_t receivers=500,stride=4096;
    Record record;record.grid={500,1,1,10,10,10,0,{},{},{}};record.positions.resize(receivers);record.trace_ids.resize(receivers);
    record.storage_stride=stride;record.dt=.00025;record.first_time=record.dt;record.component_mask=7;
    for(std::size_t receiver=0;receiver<receivers;++receiver){record.positions[receiver]={double(receiver)*10,0,10};record.trace_ids[receiver]=std::int32_t(receiver+1);}
    for(int component=0;component<3;++component){auto& samples=record.values[component];samples.resize(receivers*stride);
        for(std::size_t receiver=0;receiver<receivers;++receiver)for(std::size_t sample=0;sample<stride;++sample){
            const auto phase=(sample+receiver*7+std::size_t(component)*11)%127;
            const float pulse=phase==0?1.f:phase==1?-.8f:phase==2?.35f:0.f;
            samples[receiver*stride+sample]=(1.f+float(receiver%11)*.03f)*pulse+float(int(sample%13)-6)*1e-5f;}}
    const auto raw_hash=hash_storage(record);TracePanel panel;panel.style=0;panel.selection_mode=0;panel.component=2;
    panel.processing.agc.enabled=false;panel.auto_fit=true;panel.normalize_each=false;
    TraceRecordStatus status;status.source_label="Synthetic native";status.live=true;
    constexpr std::uint64_t generation=0x72656e646572ull;
    const auto frame=[&]{const auto started=Clock::now();begin_frame();ImGui::PushFont(nullptr,26.f);
        ImGui::SetNextWindowPos({0,0},ImGuiCond_Always);ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize,ImGuiCond_Always);
        require(ImGui::Begin("Trace rendering performance###Wave3D.TracePerformance",nullptr,ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoSavedSettings|ImGuiWindowFlags_NoDocking),
            "Trace isolation window was hidden");
        const auto plots=panel.drawn_plots();panel.draw(record,generation,status);require(panel.drawn_plots()>plots,"Trace isolation failed to submit a real ImPlot plot");
        ImGui::End();ImGui::PopFont();auto result=metrics(panel);submit_frame(window,result,started);bounded_trace(panel,record,panel.live_window&&status.live);return result;};
    for(const bool full:{false,true})for(const std::size_t count:{128u,1000u,2000u,4000u}){
        panel.clear();panel.live_window=!full;panel.reset_view();Summary summary;
        for(std::size_t frame_index=0;frame_index<16;++frame_index){record.samples=count+frame_index;const auto result=frame();if(frame_index>=8)summary.add(result);}
        char label[160];std::snprintf(label,sizeof(label),"trace-isolation mode=%s raw_N=%zu..%zu stride=%zu generation=fixed",
            full?"FULL":"LIVE",count,record.samples,stride);summary.print(label);
        std::printf("Trace cache mode=%s hits=%zu misses=%zu preview_bytes=%zu drawdata_vertices_last=%zu\n",full?"FULL":"LIVE",panel.cache_hits(),panel.cache_misses(),panel.cache_bytes(),std::size_t(ImGui::GetDrawData()->TotalVtxCount));std::fflush(stdout);
    }
    status.live=false;record.source_complete=true;panel.live_window=true;panel.clear();
    for(int i=0;i<8;++i)(void)frame();const auto hits=panel.cache_hits(),misses=panel.cache_misses();Summary frozen;
    for(int i=0;i<8;++i)frozen.add(frame());frozen.print("trace-isolation FROZEN full clock/generation unchanged");
    require(panel.cache_hits()>=hits+receivers*8&&panel.cache_misses()==misses,"Frozen trace fixture did not reuse its real preview cache");
    require(hash_storage(record)==raw_hash&&record.storage_stride==stride&&record.dt==.00025&&record.first_time==record.dt,
        "Trace rendering modified raw float storage or its native clock");
    panel.clear();require(panel.cache_bytes()==0,"Trace isolation retained its preview cache after cleanup");
}
} // namespace workbench::rendering_performance_detail

namespace workbench {
template<class App>void validate_rendering_performance(App& app,GLFWwindow* window){
    namespace D=rendering_performance_detail;namespace fs=std::filesystem;using Target=wave3d::graphics::ScalarTarget;
    D::require(window&&glfwGetCurrentContext()==window,"Rendering performance needs its current GLFW OpenGL context");
    D::require(!app.background.busy()&&!app.engine.ready()&&!app.engine.record.samples,"Rendering performance must start with an empty independent application");
    D::require(Target::all_bytes()==0,"Rendering performance needs an empty display-resource baseline");
    const auto language=AppUi::currentLanguage();const auto theme=AppUi::currentTheme();const auto style=ImGui::GetStyle();auto& io=ImGui::GetIO();
    const auto* ini=io.IniFilename;const auto* log=io.LogFilename;const auto mouse=io.MousePos;const bool focused=!io.AppFocusLost;
    auto* imgui_context=ImGui::GetCurrentContext();auto* implot_context=ImPlot::GetCurrentContext();
    int original_width=0,original_height=0;glfwGetWindowSize(window,&original_width,&original_height);
    const auto directory=fs::temp_directory_path()/("wave3d-rendering-performance-"+std::to_string(D::Clock::now().time_since_epoch().count()));
    D::require(fs::create_directory(directory),"Cannot create an exclusive rendering-performance fixture directory");
    scalar_scope_validation_detail::Restore gl_state;
    const auto cleanup=[&]{app.engine.running=false;app.engine.sequence=false;app.enter(AppScreen::Intro0);app.trace_panel.clear();app.engine.set_recovery_directory({});
        ImGui::SetCurrentContext(imgui_context);ImPlot::SetCurrentContext(implot_context);AppUi::setLanguage(language,false);AppUi::setTheme(theme,false);ImGui::GetStyle()=style;
        io.IniFilename=ini;io.LogFilename=log;io.AddMousePosEvent(mouse.x,mouse.y);io.AddFocusEvent(focused);glfwSetWindowSize(window,original_width,original_height);
        D::require(fs::weakly_canonical(directory).parent_path()==fs::weakly_canonical(fs::temp_directory_path())&&!fs::is_symlink(directory)&&fs::is_empty(directory),
            "Rendering performance fixture directory contains unexpected files");D::require(fs::remove(directory),"Cannot remove the empty rendering-performance fixture directory");};
    try{
        io.IniFilename=io.LogFilename=nullptr;glfwSwapInterval(0);glfwSetWindowSize(window,1800,360);AppUi::setLanguage(AppUi::Language::Chinese,false);AppUi::setTheme(AppUi::ThemeId::PaperSand,false);
        std::printf("Rendering performance method: actual ImGui/ImPlot/OpenGL frames, swap interval 0, glFinish included in wall/wait; trace CPU includes TracePanel headers; isolation window=1800x360 font=26 Paper/Chinese/waveform/AGCoff, 8 warm + 8 measured frames per increasing-N case, fixed raw stride=4096/generation; full UI=1600x1000/layout1. GL submission is CPU submission, not pure GPU time. Hardware FPS has no pass threshold.\n");std::fflush(stdout);
        D::trace_isolation(window);
        glfwSetWindowSize(window,1600,1000);
        app.engine.set_recovery_directory(directory);app.engine.draft=Config{};apply_scale_preset(app.engine.draft,true);
        auto& config=app.engine.draft;config.steps=2000;config.batch=8;config.output_sampling={};config.shots=config.shot_rows=1;
        app.layout=1;app.screen=AppScreen::SeisSim_3D;app.reset_layout=true;app.testing_display=false;app.trace_source=0;
        std::fill_n(app.panels,8,true);app.volume=true;app.display_stride=1;app.ray_samples=96;app.display_mode=0;
        app.trace_panel.selection_mode=0;app.trace_panel.style=0;app.trace_panel.component=2;app.trace_panel.live_window=true;
        app.trace_panel.processing.agc.enabled=false;app.trace_panel.normalize_each=false;app.trace_panel.auto_fit=true;
        const auto started=D::Clock::now();app.engine.initialize();app.engine.running=true;
        const double native_dt=app.engine.record.dt,native_first=record_first_time(app.engine.record);const auto revision=app.engine.revision;
        const auto positions=app.engine.record.positions;const auto source=app.engine.record.source.physical_location;
        D::require(positions.size()==500&&native_dt>0&&native_first==native_dt,"Real UI performance fixture lost its 500 receivers or first-dt clock");
        std::uint64_t appended_hash=1469598103934665603ull;std::size_t archived=0,frames=0,preview_peak=0,display_peak=0,window_restores=0;
        std::array<D::Summary,3> ranges;std::size_t actual_plots=0;const auto batch_begin=wave3d::CudaInterop::batch_counters();
        while(app.engine.running){
            D::require(D::Clock::now()-started<std::chrono::seconds(300),"Real UI rendering-performance run exceeded its finite 300-second budget");
            const auto before=wave3d::CudaInterop::batch_counters();const auto plots=app.trace_panel.drawn_plots();const auto begin=D::Clock::now();D::begin_frame();
            if(auto* trace=ImGui::FindWindowByName(AppUi::windowLabel(App::names[6]))){if(auto* node=trace->DockNode){node->SelectedTabId=trace->TabId;
                    if(node->TabBar)node->TabBar->SelectedTabId=node->TabBar->NextSelectedTabId=trace->TabId;}}
            int width=0,height=0;glfwGetFramebufferSize(window,&width,&height);
            if(glfwGetWindowAttrib(window,GLFW_ICONIFIED)||width<=0||height<=0||io.DisplaySize.x<=0||io.DisplaySize.y<=0){
                // A minimized GLFW window reports a zero framebuffer. Do not
                // advance the solver or corrupt docking with a zero-size UI.
                // Restore only this independent validation window; all 2000
                // measured frames must still submit the actual receiver plot.
                ImGui::EndFrame();D::require(!glfwWindowShouldClose(window),"Rendering validation window was closed");
                glfwRestoreWindow(window);glfwSetWindowSize(window,1600,1000);app.reset_layout=true;++window_restores;
                std::printf("Rendering validation restored its minimized/zero-framebuffer window; raw_steps=%zu restores=%zu\n",app.engine.steps_done,window_restores);std::fflush(stdout);
                glfwWaitEventsTimeout(.02);continue;
            }
            app.draw(width,height);auto result=D::metrics(app.trace_panel);
            result.solver=app.engine.compute_ms;D::submit_frame(window,result,begin);++frames;
            D::require(!app.engine.error&&app.preview_failures==0&&!app.background.busy(),"Real UI performance frame reported a solver/display/preview task failure");
            const auto& record=app.engine.record;D::require(record.samples==app.engine.steps_done&&record.samples>archived&&record.samples<=2000,
                "Real UI performance run dropped native per-step receiver samples");
            D::require(record.dt==native_dt&&record_first_time(record)==native_first&&app.engine.revision==revision,
                "Real UI display changed the native clock or rebuilt the solver");
            const auto previous_steps=archived;D::hash_samples(record,archived,appended_hash);archived=record.samples;
            preview_peak=std::max(preview_peak,app.trace_panel.cache_bytes());display_peak=std::max(display_peak,Target::all_bytes());
            D::require(preview_peak<=32ull*1024*1024&&display_peak<=128ull*1024*1024,"Real UI rendering exceeded its CPU/GPU display cache budgets");
            if(app.trace_panel.drawn_plots()>plots){++actual_plots;D::bounded_trace(app.trace_panel,record,!app.engine.finished());}
            else if(frames>20){
                const auto* trace=ImGui::FindWindowByName(AppUi::windowLabel(App::names[6]));
                std::fprintf(stderr,"Rendering missing plot: frame=%zu step=%zu framebuffer=%dx%d display=%.0fx%.0f visible=%d focused=%d iconified=%d layout=%d panel=%d trace_present=%d active=%d hidden=%d collapsed=%d skip_items=%d size=%.0fx%.0f\n",
                    frames,app.engine.steps_done,width,height,double(io.DisplaySize.x),double(io.DisplaySize.y),
                    glfwGetWindowAttrib(window,GLFW_VISIBLE),glfwGetWindowAttrib(window,GLFW_FOCUSED),glfwGetWindowAttrib(window,GLFW_ICONIFIED),
                    app.layout,int(app.panels[6]),int(trace!=nullptr),trace?int(trace->Active):0,trace?int(trace->Hidden):0,
                    trace?int(trace->Collapsed):0,trace?int(trace->SkipItems):0,trace?double(trace->Size.x):0.,trace?double(trace->Size.y):0.);
                D::require(false,"Real UI receiver panel stopped drawing its actual plot");
            }
            const auto after=wave3d::CudaInterop::batch_counters();if(frames>20){
                D::require(after.map_calls-before.map_calls<=1&&after.unmap_calls-before.unmap_calls<=1&&after.stream_syncs-before.stream_syncs<=1&&
                    after.diagnostic_reads-before.diagnostic_reads<=1&&after.statistics_scans-before.statistics_scans<=1&&after.scalar_kernel_launches-before.scalar_kernel_launches<=1,
                    "A steady real UI frame repeated CUDA display mapping, synchronization or global statistics");}
            const auto steps=app.engine.steps_done;const int range=steps>=100&&steps<=300?0:steps>=900&&steps<=1100?1:steps>=1700&&steps<=1900?2:-1;
            if(range>=0)ranges[std::size_t(range)].add(result);
            if(steps/200!=previous_steps/200){std::printf("Rendering UI progress steps=%zu/2000 frames=%zu elapsed_s=%.3f last_wall_ms=%.3f solver_ms=%.3f trace_cpu_ms=%.3f\n",steps,frames,D::milliseconds(started,D::Clock::now())*.001,result.wall,result.solver,result.panel);std::fflush(stdout);}
        }
        D::require(D::Clock::now()-started<std::chrono::seconds(300),"Real UI rendering-performance run exceeded its finite 300-second budget");
        D::require(app.engine.finished()&&archived==2000&&app.engine.record.source_complete&&actual_plots>20,"Real UI performance did not complete all 2000 raw steps and actual receiver plots");
        std::printf("Rendering validation window restores=%zu; invalid-size frames never advanced the solver or entered performance ranges\n",window_restores);
        for(const auto& range:ranges)D::require(range.frames>0,"Real UI performance missed an early/middle/late observation range");
        ranges[0].print("UI EARLY raw_steps=100..300");ranges[1].print("UI MIDDLE raw_steps=900..1100");ranges[2].print("UI LATE raw_steps=1700..1900");
        std::uint64_t complete_hash=1469598103934665603ull;D::hash_samples(app.engine.record,0,complete_hash);
        D::require(complete_hash==appended_hash,"Real UI preview modified a previously archived raw sample");
        const auto& record=app.engine.record;D::require(record.positions.size()==positions.size()&&record.source.physical_location.x_m==source.x_m&&
            record.source.physical_location.y_m==source.y_m&&record.source.physical_location.z_m==source.z_m,"Real UI preview changed frozen acquisition geometry");
        for(std::size_t i=0;i<positions.size();++i)D::require(record.positions[i].x_m==positions[i].x_m&&record.positions[i].y_m==positions[i].y_m&&record.positions[i].z_m==positions[i].z_m,
            "Real UI preview moved a receiver");
        const auto counters=wave3d::CudaInterop::batch_counters();std::printf("Real UI rendering passed: 300x50x300, 500R, requested batch=8, raw_steps=2000 frames=%zu seconds=%.3f preview_peak_mib=%.3f display_peak_mib=%.3f map=%llu unmap=%llu sync=%llu diag=%llu stats=%llu raw_hash=%llu; no FPS threshold\n",
            frames,std::chrono::duration<double>(D::Clock::now()-started).count(),double(preview_peak)/(1024*1024),double(display_peak)/(1024*1024),
            static_cast<unsigned long long>(counters.map_calls-batch_begin.map_calls),static_cast<unsigned long long>(counters.unmap_calls-batch_begin.unmap_calls),
            static_cast<unsigned long long>(counters.stream_syncs-batch_begin.stream_syncs),static_cast<unsigned long long>(counters.diagnostic_reads-batch_begin.diagnostic_reads),
            static_cast<unsigned long long>(counters.statistics_scans-batch_begin.statistics_scans),static_cast<unsigned long long>(complete_hash));std::fflush(stdout);
        app.enter(AppScreen::Intro0);app.trace_panel.clear();D::require(Target::all_bytes()==0&&app.trace_panel.cache_bytes()==0,"Home retained rendering-performance display/preview caches");
        cleanup();
    }catch(...){cleanup();throw;}
}
} // namespace workbench
#endif
