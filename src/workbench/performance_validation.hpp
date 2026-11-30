#pragma once
#ifdef WAVE3D_ENABLE_CUDA
#include "view.hpp"
#include "graphics/gl.hpp"
#include "process_memory.hpp"
#include <cuda_runtime_api.h>
#include <chrono>
#include <cstdio>
#include <numeric>

namespace workbench {
inline void validate_performance_views(){
    ProcessMemorySampler cpu_memory;
    using Clock=std::chrono::steady_clock;
    const auto require=[](bool condition,const char* text){if(!condition)throw std::runtime_error(text);};
    const auto milliseconds=[](Clock::time_point begin){return std::chrono::duration<double,std::milli>(Clock::now()-begin).count();};
    const auto memory=[](){std::size_t free=0,total=0;wave3d::cuda::check(cudaMemGetInfo(&free,&total),"performance memory query");return std::array<std::size_t,2>{free,total};};
    const auto synchronized_memory=[&](){glFinish();wave3d::cuda::check(cudaDeviceSynchronize(),"performance resource synchronization");return memory();};
    const auto mean=[](const std::vector<double>& samples){return samples.empty()?0:std::accumulate(samples.begin(),samples.end(),0.0)/samples.size();};
    const auto p95=[](std::vector<double> samples){if(samples.empty())return 0.0;std::sort(samples.begin(),samples.end());return samples[(samples.size()*95+99)/100-1];};
    const auto mib=[](std::size_t bytes){return double(bytes)/(1024*1024);};
    const auto context=wave3d::graphics::initialize_gl();int device_index=0,driver=0,runtime=0;cudaDeviceProp device{};
    wave3d::cuda::check(cudaGetDevice(&device_index),"performance CUDA device");wave3d::cuda::check(cudaGetDeviceProperties(&device,device_index),"performance device properties");
    wave3d::cuda::check(cudaDriverGetVersion(&driver),"performance driver API");wave3d::cuda::check(cudaRuntimeGetVersion(&runtime),"performance runtime API");
    const bool gl_timer=GLEW_VERSION_3_3&&glQueryCounter&&glGetQueryObjectui64v;
    std::printf("Performance hardware: CUDA_device=%d name=%s compute=%d.%d driver_api=%d runtime_api=%d total_vram_mib=%.3f\n",device_index,device.name,device.major,device.minor,driver,runtime,mib(device.totalGlobalMem));
    std::printf("Performance GL: actual=%d.%d version=%s vendor=%s renderer=%s requested=3.3 GLSL=330 GPU_timestamp=%s\n",context.major,context.minor,context.version.c_str(),context.vendor.c_str(),context.renderer.c_str(),gl_timer?"available":"unavailable");
    std::printf("Performance method: warmup=8 measured=32 single solver steps; 3 x 384^2 slices + 384^2 volume, 96 ray samples; CPU solver excludes record archival; CUDA step interval includes tick/record submission gaps; GL timestamp interval includes CUDA-GL extraction/upload/draw synchronization, not just shader execution. No FPS comparison.\n");
    std::printf("Performance storage: RG32F retains both scalar channels in single-mode views; exact pair bytes are reported, unused-channel packing is a future optimization. Raw record storage is reported separately; trace-preview processing is not exercised by this display benchmark.\n");
    struct Events {
        cudaEvent_t begin=nullptr,end=nullptr;
        Events(){wave3d::cuda::check(cudaEventCreate(&begin),"create performance event");
            try{wave3d::cuda::check(cudaEventCreate(&end),"create performance event");}catch(...){cudaEventDestroy(begin);throw;}}
        ~Events(){if(begin)cudaEventDestroy(begin);if(end)cudaEventDestroy(end);}
    } events;
    struct Queries {GLuint values[2]{};bool active=false;
        explicit Queries(bool enabled):active(enabled){if(active)glGenQueries(2,values);}
        ~Queries(){if(active)glDeleteQueries(2,values);}
    } queries(gl_timer);
    using Views=std::array<std::unique_ptr<View>,4>;
    const auto draw=[&](Controller& controller,Views& views){
        MaterialDisplayOptions material;material.component=0;material.palette=4;material.brightness=1;
        for(auto& image:views)if(!image)image=std::make_unique<View>(true,true);
        const int axes[]{1,2,0};
        for(int slot=0;slot<3;++slot)views[slot]->material(controller.active_model,axes[slot],.5f,material);
        views[3]->prepare_volume_material(controller.active_model,0);
        const float speed_maximum=views[0]->measure_max(controller,3);
        wave3d::ViewOptions options;options.component=2;options.composition=0;options.material_enabled=true;options.material_palette=4;
        options.material_min=views[0]->material_min;options.material_max=views[0]->material_max;options.material_brightness=1;
        options.reference_max=speed_maximum;options.common_velocity_scale=true;options.unipolar_magnitude=true;options.density_transfer=true;
        options.gain=1.8f;options.gamma=1;options.opacity=1;options.threshold=.015f;options.zoom=1.35f;
        options.volume_gain=1.8f;options.volume_opacity=2;options.volume_threshold=.018f;options.ray_samples=96;
        for(int slot=0;slot<4;++slot){options.volume=slot==3;options.axis=slot<3?axes[slot]:1;options.fraction=.5f;views[slot]->update(controller,options);}
    };
    const auto baseline_bytes=wave3d::graphics::ScalarTarget::all_bytes();
    Config small;apply_scale_preset(small,false);
    Config reference;apply_scale_preset(reference,true);
    Config cube;cube.nx=cube.ny=cube.nz=200;cube.source[0]=cube.source[1]=995;cube.source[2]=497.5;cube.receiver_origin[1]=995;
    Config heterogeneous;heterogeneous.nx=96;heterogeneous.ny=80;heterogeneous.nz=96;heterogeneous.preset=7;
    heterogeneous.source[0]=475;heterogeneous.source[1]=395;heterogeneous.source[2]=237.5;heterogeneous.receiver_origin[1]=395;
    const std::array<Config,4> cases{small,reference,cube,heterogeneous};const char* names[]{"default-small","reference-scale","cube-200","continuous-heterogeneous"};
    for(std::size_t case_index=0;case_index<cases.size();++case_index){
        const auto free_before=synchronized_memory()[0];
        {
            Controller controller;controller.draft=cases[case_index];controller.draft.steps=40;controller.draft.batch=1;
            controller.draft.output_sampling={};controller.draft.shots=controller.draft.shot_rows=1;
            const auto initialization=Clock::now();controller.initialize();const double initialization_ms=milliseconds(initialization);
            Views views;
            for(int step=0;step<8;++step){
                wave3d::cuda::check(cudaEventRecord(events.begin,0),"warm solver event");controller.tick(true);
                wave3d::cuda::check(cudaEventRecord(events.end,0),"warm solver event");wave3d::cuda::check(cudaEventSynchronize(events.end),"warm solver event synchronization");
                if(gl_timer)glQueryCounter(queries.values[0],GL_TIMESTAMP);draw(controller,views);if(gl_timer){glQueryCounter(queries.values[1],GL_TIMESTAMP);
                    GLuint64 ignored=0;glGetQueryObjectui64v(queries.values[1],GL_QUERY_RESULT,&ignored);}else glFinish();
            }
            glFinish();
            std::vector<double> solver_cpu,step_cuda,record_cpu,render_cpu,render_gpu;
            std::size_t minimum_free=memory()[0];
            for(int step=0;step<32;++step){
                wave3d::cuda::check(cudaEventRecord(events.begin,0),"begin measured solver step");controller.tick(true);
                wave3d::cuda::check(cudaEventRecord(events.end,0),"end measured solver step");wave3d::cuda::check(cudaEventSynchronize(events.end),"wait measured solver step");
                float elapsed=0;wave3d::cuda::check(cudaEventElapsedTime(&elapsed,events.begin,events.end),"measure solver GPU interval");
                solver_cpu.push_back(controller.compute_ms);step_cuda.push_back(elapsed);record_cpu.push_back(controller.transfer_ms);
                const auto render_begin=Clock::now();if(gl_timer)glQueryCounter(queries.values[0],GL_TIMESTAMP);
                draw(controller,views);if(gl_timer)glQueryCounter(queries.values[1],GL_TIMESTAMP);render_cpu.push_back(milliseconds(render_begin));
                if(gl_timer){GLuint64 begin=0,end=0;glGetQueryObjectui64v(queries.values[0],GL_QUERY_RESULT,&begin);glGetQueryObjectui64v(queries.values[1],GL_QUERY_RESULT,&end);
                    require(end>=begin,"OpenGL timestamp counter moved backwards");render_gpu.push_back(double(end-begin)*1e-6);}
                else glFinish();
                minimum_free=std::min(minimum_free,memory()[0]);
            }
            require(controller.steps_done==40&&controller.record.samples==40,"Performance fixture did not retain all 40 native samples");
            std::size_t display=0,raw_cpu=0,material_uploads=0,extractions=0;
            for(const auto& view:views){display+=view->display_bytes();material_uploads+=view->volume_material_uploads();extractions+=view->scalar_extractions();}
            for(int component=0;component<3;++component)raw_cpu+=record_values(controller.record,component).capacity()*sizeof(float);
            const auto layout=views[3]->volume_material_layout();const auto& config=controller.active;
            require(display<=wave3d::graphics::scalar_display_budget,"Performance case exceeded the 128 MiB display resource limit");
            std::printf("Performance case=%s grid=%dx%dx%d halo=6 cpml=%d free_top=%d preset=%d spacing_m=%.6g dt_s=%.9g receivers=%zu source_grid=(%.6g,%.6g,%.6g) raw_steps=%zu init_ms=%.3f\n",
                names[case_index],config.nx,config.ny,config.nz,config.pml,int(config.free_top),config.preset,double(config.spacing),controller.record.dt,controller.record.positions.size(),
                config.source[0]/config.spacing,config.source[1]/config.spacing,config.source[2]/config.spacing,controller.steps_done,initialization_ms);
            std::printf("Performance bytes case=%s solver_arrays=%zu raw_cpu_capacity=%zu model_cpu=%zu display_total=%zu volume_RG_pair=%zu volume_cache=%zux%zux%zu material_uploads=%zu scalar_extractions=%zu free_before_mib=%.3f minimum_free_mib=%.3f actual_used_peak_mib=%.3f\n",
                names[case_index],controller.device_bytes,raw_cpu,controller.active_model->physical.grid.physical_cell_count()*3*sizeof(float),display,
                layout.cells()*16+sizeof(unsigned int),layout.nx,layout.ny,layout.nz,material_uploads,extractions,mib(free_before),mib(minimum_free),mib(device.totalGlobalMem-minimum_free));
            std::printf("Performance timings case=%s measured=32 solver_cpu_mean_ms=%.6f solver_cpu_p95_ms=%.6f cuda_step_mean_ms=%.6f record_cpu_mean_ms=%.6f render_cpu_mean_ms=%.6f render_cpu_p95_ms=%.6f render_GL_gpu_mean_ms=%.6f render_GL_gpu_p95_ms=%.6f GPU_timer=%s\n",
                names[case_index],mean(solver_cpu),p95(solver_cpu),mean(step_cuda),mean(record_cpu),mean(render_cpu),p95(render_cpu),mean(render_gpu),p95(render_gpu),gl_timer?"available":"unavailable");
            const auto cpu=cpu_memory.sample();const auto peaks=cpu_memory.peaks();
            std::printf("Performance CPU case=%s PrivateUsage_mib=%.3f WorkingSet_mib=%.3f sampled_private_peak_mib=%.3f sampled_working_peak_mib=%.3f OS_PeakWorkingSet_mib=%.3f OS_PeakPagefileUsage_mib=%.3f sampling_ms=10 samples=%llu process_lifetime_OS_peaks=1\n",
                names[case_index],mib(cpu.private_usage),mib(cpu.working_set),mib(peaks.sampled_private),mib(peaks.sampled_working_set),mib(peaks.os_peak_working_set),mib(peaks.os_peak_pagefile_usage),static_cast<unsigned long long>(peaks.samples));
        }
        const auto free_after=synchronized_memory()[0];
        require(wave3d::graphics::ScalarTarget::all_bytes()==baseline_bytes,"Performance case retained explicit display allocations");
        std::printf("Performance release case=%s free_after_mib=%.3f explicit_display_bytes=%zu\n",names[case_index],mib(free_after),wave3d::graphics::ScalarTarget::all_bytes()-baseline_bytes);
    }
    const auto resource_cycle=[&](){
        {
            Controller controller;controller.draft=small;controller.draft.steps=2;controller.draft.batch=1;controller.initialize();controller.tick(true);
            Views views;draw(controller,views);
            views[3]->release_volume_material();views[3]->prepare_volume_material(controller.active_model,1);
            views[1].reset();views[3].reset();draw(controller,views);
        }
        require(wave3d::graphics::ScalarTarget::all_bytes()==baseline_bytes,"Resource cycle retained an owned display resource");
        return synchronized_memory()[0];
    };
    (void)resource_cycle();const auto warmed_free=resource_cycle();
    constexpr std::size_t driver_tolerance=16ull*1024*1024;std::size_t largest_loss=0;
    for(int cycle=0;cycle<6;++cycle){const auto free=resource_cycle();const auto loss=warmed_free>free?warmed_free-free:0;largest_loss=std::max(largest_loss,loss);
        std::printf("Performance lifecycle cycle=%d warmed_free_mib=%.3f free_mib=%.3f loss_mib=%.6f tolerance_mib=16 explicit_display_bytes=%zu\n",cycle+1,mib(warmed_free),mib(free),mib(loss),wave3d::graphics::ScalarTarget::all_bytes()-baseline_bytes);
        require(loss<=driver_tolerance,"GPU memory did not return within the fixed 16 MiB warmed-driver tolerance");}
    require(glGetError()==GL_NO_ERROR,"Performance validation ended with an OpenGL error");
    (void)cpu_memory.sample();cpu_memory.stop();const auto cpu_peaks=cpu_memory.peaks();
    std::printf("Performance CPU total: sampled_private_peak_mib=%.3f sampled_working_peak_mib=%.3f OS_PeakWorkingSet_mib=%.3f OS_PeakPagefileUsage_mib=%.3f sampling_ms=10 samples=%llu\n",
        mib(cpu_peaks.sampled_private),mib(cpu_peaks.sampled_working_set),mib(cpu_peaks.os_peak_working_set),mib(cpu_peaks.os_peak_pagefile_usage),static_cast<unsigned long long>(cpu_peaks.samples));
    std::printf("Performance validation passed: 4 cases x (8 warmup + 32 measured steps), 6 measured rebuild/view cycles; maximum warmed GPU loss=%.6f MiB, fixed tolerance=16 MiB\n",mib(largest_loss));
}
} // namespace workbench
#endif
