#pragma once
#ifdef WAVE3D_ENABLE_CUDA
#include "view.hpp"
#include "trace_preview.hpp"
#include "native_record.hpp"
#include "process_memory.hpp"
#include <chrono>
#include <cstdio>
#include <cstring>

namespace workbench {
namespace soak_detail {
inline void require(bool condition,const char* message){if(!condition)throw std::runtime_error(message);}
using Views=std::array<std::unique_ptr<View>,4>;
// Explicit references avoid MSVC 14.39 miscompiling a large implicit-reference
// closure in this header, while keeping display ownership on the main thread.
struct PausedRenderer {
    ProcessMemorySampler& cpu_memory;
    TracePreviewCache& preview;
    std::size_t& frames;
    std::size_t& preview_peak;
    std::size_t& display_peak;
    void operator()(Controller& controller,Views& views,std::uint64_t raw_generation){
        require(!controller.running,"Soak display changes must run while paused");const auto frame=frames++;
        const int composition=int(frame%3),component=int(frame%5);const bool close_panels=frame%8==3||frame%8==4;
        for(int slot=0;slot<4;++slot){if(close_panels&&(slot==1||slot==3))views[slot].reset();else if(!views[slot])views[slot]=std::make_unique<View>(true,true);}
        MaterialDisplayOptions material;material.component=int(frame%3);material.palette=int(frame%5);material.brightness=frame%2?.65f:1;
        const int axes[]{1,2,0};const float fraction=frame%2?.375f:.625f;
        if(composition!=1){for(int slot=0;slot<3;++slot)if(views[slot])views[slot]->material(controller.active_model,axes[slot],fraction,material);
            if(views[3])views[3]->prepare_volume_material(controller.active_model,material.component);}
        else if(views[3])views[3]->release_volume_material();
        const float maximum=composition==2?0:views[0]->measure_max(controller,component==4?4:3);
        wave3d::ViewOptions options;options.component=component;options.composition=composition;options.material_enabled=composition!=1;
        options.material_palette=material.palette;options.material_brightness=material.brightness;
        if(options.material_enabled){const auto range=views[0]->material_range(controller.active_model,material.component);options.material_min=range[0];options.material_max=range[1];}
        options.reference_max=maximum;options.common_velocity_scale=true;options.unipolar_magnitude=true;options.density_transfer=true;
        options.automatic=frame%2==0;options.range=component==4?1000.f:.001f;options.held_scale=frame%4?0:maximum*1.5f;
        options.gain=frame%2?1.8f:.8f;options.gamma=frame%2?.6f:1.3f;options.opacity=.7f;options.threshold=.01f;
        options.volume_gain=1.8f;options.volume_opacity=frame%2?2.6f:1.2f;options.volume_threshold=.018f;
        options.ray_samples=frame%3==0?32:frame%3==1?96:256;options.zoom=1.35f;options.yaw=.6f+float(frame%7)*.04f;options.pitch=.3f;
        options.pan_x=frame%2?.1f:-.1f;options.pan_y=-options.pan_x;
        for(int slot=0;slot<4;++slot)if(views[slot]){options.volume=slot==3;options.axis=slot<3?axes[slot]:1;options.fraction=fraction;
            if(options.volume)options.material_brightness=1;
            if(composition==2){if(slot==3)views[slot]->update_material_volume(controller.active_model,options);
                else views[slot]->update_material_slice(controller.active_model,axes[slot],fraction,options);}
            else views[slot]->update(controller,options);}
        if(controller.record.samples){
            const bool imported=controller.external_record.has_value()&&frame%4==0;
            const auto& record=imported?*controller.external_record:controller.record;
            TraceSelectionRequest request;request.mode=TraceSelectionMode(frame%5);request.first=frame%record.positions.size();request.count=4;request.row=frame%3;request.receiver=frame%record.positions.size();
            const auto selected=select_traces(record,request);TracePreviewSettings settings;settings.max_points=1024;
            settings.agc.enabled=frame%2;settings.agc.window_ms=frame%2?60:160;settings.agc.strength=.6;settings.agc.max_boost=20;
            const auto token=imported?(0x8000000000000000ull|controller.external_record_revision):raw_generation;
            for(const auto receiver:selected.indices){const int channel=int(frame%3);const auto data=preview.get(record,token,receiver,channel,settings,selected.key);
                const auto same=preview.get(record,token,receiver,channel,settings,selected.key);
                require(data==same,"Paused trace preview did not reuse its cache");
                require(data->times.size()==data->values.size()&&data->values.size()<=settings.max_points,"Soak trace preview exceeded its point budget");
                for(std::size_t i=0;i<data->values.size();++i)require(std::isfinite(data->times[i])&&std::isfinite(data->values[i])&&
                    std::isfinite(trace_plot_amplitude(*data,i,data->peak,frame%2,1.5)),"Soak preview produced a non-finite plotted value");}
        }
        require(preview.bytes()<=trace_preview_budget,"Soak exceeded the 32 MiB preview cache budget");preview_peak=std::max(preview_peak,preview.bytes());
        std::size_t explicit_display=0;for(const auto& view:views)if(view)explicit_display+=view->display_bytes();
        require(explicit_display<=wave3d::graphics::scalar_display_budget,"Soak exceeded the 128 MiB display budget");display_peak=std::max(display_peak,explicit_display);
        (void)cpu_memory.sample();
    }
};
} // namespace soak_detail
inline void validate_soak_views(){
    using Clock=std::chrono::steady_clock;
    constexpr std::size_t epoch_steps=4096,epochs=3,record_chunk=256;
    constexpr std::size_t gpu_tolerance=16ull*1024*1024;
    const auto require=[](bool condition,const char* message){if(!condition)throw std::runtime_error(message);};
    const auto mib=[](std::size_t bytes){return double(bytes)/(1024*1024);};
    const auto gpu_memory=[](){std::size_t free=0,total=0;wave3d::cuda::check(cudaMemGetInfo(&free,&total),"soak GPU memory query");return std::array<std::size_t,2>{free,total};};
    const auto idle_gpu=[&](){glFinish();wave3d::cuda::check(cudaDeviceSynchronize(),"soak idle GPU");return gpu_memory();};
    const auto bits=[](float value){std::uint32_t result=0;std::memcpy(&result,&value,sizeof(result));return result;};
    const auto prefix_hash=[&](const Record& record,std::size_t count){
        require(count<=record.samples,"Soak requested an unrecorded sample prefix");std::uint64_t hash=1469598103934665603ull;
        for(int component=0;component<3;++component)for(std::size_t receiver=0;receiver<record.positions.size();++receiver)
            for(std::size_t sample=0;sample<count;++sample){hash^=bits(record_sample(record,component,receiver,sample));hash*=1099511628211ull;}
        return hash;
    };
    const auto raw_bytes=[](const Record& record){std::size_t result=0;for(int component=0;component<3;++component)
        result+=record_values(record,component).capacity()*sizeof(float);return result;};
    struct TemporaryRecord {
        std::filesystem::path directory,file;
        bool owned=false;
        TemporaryRecord(){directory=std::filesystem::temp_directory_path()/("wave3d-v2-soak-"+std::to_string(Clock::now().time_since_epoch().count()));
            if(!std::filesystem::create_directory(directory))throw std::runtime_error("Cannot create an exclusive soak fixture directory");
            owned=true;file=directory/"prefix.w3dr";}
        void remove_file(){
            auto partial=file;partial+=L".part";
            for(const auto& path:{file,partial}){std::error_code error;std::filesystem::remove(path,error);
                if(error||std::filesystem::exists(path))throw std::runtime_error("Cannot remove the owned soak record fixture");}
        }
        void cleanup(){if(!owned)return;remove_file();std::error_code error;std::filesystem::remove(directory,error);
            if(error||std::filesystem::exists(directory))throw std::runtime_error("Cannot remove the exclusive soak fixture directory");owned=false;}
        ~TemporaryRecord(){try{cleanup();}catch(const std::exception& error){std::fprintf(stderr,"Soak fixture cleanup: %s\n",error.what());}}
    } temporary;
    ProcessMemorySampler cpu_memory;
    TracePreviewCache preview;
    Config configuration;apply_scale_preset(configuration,false);configuration.steps=int(epoch_steps);configuration.batch=32;
    const auto raw_capacity_limit=epoch_steps*std::size_t(configuration.rx*configuration.ry)*3*sizeof(float)*2;
    std::size_t preview_peak=0,raw_peak=0,imported_peak=0,display_peak=0,minimum_free=std::numeric_limits<std::size_t>::max();
    std::size_t frames=0,checkpoints=0,imports=0,total_steps=0,largest_residual_loss=0;
    std::uint64_t generation=0;
    using Views=soak_detail::Views;
    soak_detail::PausedRenderer render_paused{cpu_memory,preview,frames,preview_peak,display_peak};
    const auto view_mask=[](const Views& views){unsigned result=0;for(unsigned slot=0;slot<4;++slot)if(views[slot])result|=1u<<slot;return result;};
    std::array<std::size_t,16> warmed_resident{},warmed_owned{};
    std::array<std::array<std::size_t,16>,2> warm_round_resident{};
    require(wave3d::graphics::ScalarTarget::all_bytes()==0,"Soak must start without an existing formal display cache");
    // CUDA allocations and GL textures reserve pages/tiles in addition to their
    // logical payload. Calibrate actual resident use in the same loaded states;
    // do not mistake that fixed allocation padding for a leak. The 16 MiB
    // growth/return limits are unchanged, and every warmup owner is destroyed.
    // 120 frames cover the LCM of composition/component/close-panel periods.
    for(int warm=0;warm<2;++warm){
        const auto before=idle_gpu();
        {
            Controller controller;controller.draft=configuration;controller.initialize();++generation;
            const auto initialized=idle_gpu();
            std::printf("Soak warmup=%d initialized: idle_free=%zu live_free=%zu solver_payload=%zu actual_resident=%zu ring_steps=256\n",warm+1,before[0],initialized[0],controller.device_bytes,before[0]>initialized[0]?before[0]-initialized[0]:0);
            for(std::size_t step=0;step<record_chunk+1;++step)controller.tick(true);
            Views views;controller.running=false;
            for(int frame=0;frame<120;++frame){
                render_paused(controller,views,generation);const auto live=idle_gpu();const auto mask=view_mask(views);
                const auto owned=controller.device_bytes+wave3d::graphics::ScalarTarget::all_bytes();
                const auto resident=before[0]>live[0]?before[0]-live[0]:0;
                if(warmed_owned[mask])require(warmed_owned[mask]==owned,"Soak warmup changed owned bytes in the same loaded state");
                warmed_owned[mask]=owned;warmed_resident[mask]=std::max(warmed_resident[mask],resident);
                warm_round_resident[std::size_t(warm)][mask]=std::max(warm_round_resident[std::size_t(warm)][mask],resident);
            }
        }
        require(wave3d::graphics::ScalarTarget::all_bytes()==0,"Warmup retained owned display resources");
        const auto returned=idle_gpu();const auto loss=before[0]>returned[0]?before[0]-returned[0]:0;
        std::printf("Soak warmup=%d released: idle_free=%zu returned_free=%zu loss=%zu fixed_tolerance=%zu\n",warm+1,before[0],returned[0],loss,gpu_tolerance);
        require(loss<=gpu_tolerance,"Soak warmup did not return memory within the fixed 16 MiB allowance");
    }
    for(unsigned mask=0;mask<16;++mask)if(warmed_owned[mask]){
        require(warm_round_resident[1][mask]<=warm_round_resident[0][mask]+gpu_tolerance,"Repeated warmup grew actual resident use beyond 16 MiB");
        std::printf("Soak warm loaded state: view_mask=%u solver_plus_display_payload=%zu first_actual_peak=%zu second_actual_peak=%zu resident_baseline=%zu (MiB payload=%.6f actual=%.6f padding_and_driver=%.6f)\n",
            mask,warmed_owned[mask],warm_round_resident[0][mask],warm_round_resident[1][mask],warmed_resident[mask],mib(warmed_owned[mask]),mib(warmed_resident[mask]),mib(warmed_resident[mask]>warmed_owned[mask]?warmed_resident[mask]-warmed_owned[mask]:0));
    }
    const auto warmup_frames=frames;
    preview.clear();require(preview.bytes()==0,"Warmup pinned a trace preview");
    const auto warmed=idle_gpu();const auto start=Clock::now();
    std::printf("Soak method: sessions=3 steps_each=4096 total_steps=12288 grid=64x48x64 receivers=16 native_GPU_record_chunk=256; default physical configuration; frame_stride=64 checkpoint_stride=256; preview_cap_mib=32 raw_capacity_cap_mib=%.3f imported_capacity_cap_mib=%.3f GPU_return_tolerance_mib=16 CPU_sampling_ms=10. Bounded validation, not an unlimited-duration stability claim.\n",mib(raw_capacity_limit),mib(raw_capacity_limit));
    {
        Controller controller;controller.draft=configuration;Views views;
        wave3d::ElasticWavefield snapshot(grid(configuration));
        const auto field_hash=[&](){controller.solver()->download_wavefield(snapshot);std::uint64_t hash=1469598103934665603ull;
            const std::vector<float>* fields[]{&snapshot.vx_m_s,&snapshot.vy_m_s,&snapshot.vz_m_s,&snapshot.sxx_pa,&snapshot.syy_pa,&snapshot.szz_pa,&snapshot.sxy_pa,&snapshot.sxz_pa,&snapshot.syz_pa};
            for(const auto* values:fields)for(const float value:*values){require(std::isfinite(value),"Soak produced a non-finite solver field");hash^=bits(value);hash*=1099511628211ull;}return hash;};
        for(std::size_t epoch=0;epoch<epochs;++epoch){
            controller.initialize();++generation;const auto arrays=controller.device_bytes;const double interval=controller.record.dt;
            std::uint64_t preserved=1469598103934665603ull;std::size_t preserved_count=0,next_frame=64,next_checkpoint=256,next_progress=1024;
            bool imported=false;
            while(!controller.finished()){
                controller.running=true;const auto previous=controller.steps_done;controller.tick();controller.running=false;
                require(controller.steps_done>previous&&controller.record.samples==controller.steps_done,"Soak recording did not advance with the solver");
                if(controller.steps_done>=next_frame){render_paused(controller,views,generation);do{next_frame+=64;}while(next_frame<=controller.steps_done);}
                if(controller.steps_done>=next_checkpoint||controller.finished()){
                    ++checkpoints;require(controller.device_bytes==arrays&&controller.solver()->owned_device_bytes()==arrays,"Soak GPU recording grew instead of reusing its bounded ring");
                    require(controller.record.dt==interval&&record_first_time(controller.record)==interval,"Soak changed the native dt-origin clock");
                    require(prefix_hash(controller.record,preserved_count)==preserved,"A later record-ring wrap changed an archived sample prefix");
                    for(int component=0;component<3;++component)for(std::size_t receiver=0;receiver<controller.record.positions.size();++receiver)
                        for(std::size_t sample=preserved_count;sample<controller.record.samples;++sample)
                            require(std::isfinite(record_sample(controller.record,component,receiver,sample)),"Soak recorded NaN or infinity");
                    preserved_count=controller.record.samples;preserved=prefix_hash(controller.record,preserved_count);
                    const auto wave_before=field_hash();render_paused(controller,views,generation);render_paused(controller,views,generation);
                    require(field_hash()==wave_before&&prefix_hash(controller.record,preserved_count)==preserved,"Paused display/preview controls changed numerical state");
                    const auto raw=raw_bytes(controller.record);require(raw<=raw_capacity_limit,"Soak raw CPU history exceeded its fixed capacity limit");raw_peak=std::max(raw_peak,raw);
                    if(controller.external_record){const auto external=raw_bytes(*controller.external_record);require(external<=raw_capacity_limit,"Soak imported record exceeded its fixed capacity limit");imported_peak=std::max(imported_peak,external);}
                    const auto live=idle_gpu();minimum_free=std::min(minimum_free,live[0]);
                    const auto explicit_display=wave3d::graphics::ScalarTarget::all_bytes();
                    const auto owned=controller.device_bytes+explicit_display;
                    const auto mask=view_mask(views);require(warmed_owned[mask]==owned,"Soak has no equal-payload warm baseline for its loaded state");
                    const auto actual=warmed[0]>live[0]?warmed[0]-live[0]:0;
                    const auto residual=actual>warmed_resident[mask]?actual-warmed_resident[mask]:0;largest_residual_loss=std::max(largest_residual_loss,residual);
                    if(residual>gpu_tolerance){std::fprintf(stderr,"Soak GPU failure: session=%zu step=%zu frame=%zu view_mask=%u warmed_free=%zu live_free=%zu solver_owned=%zu display_owned=%zu total_owned=%zu actual_resident=%zu warm_loaded_baseline=%zu residual_growth=%zu tolerance=%zu (MiB warmed=%.6f live=%.6f solver=%.6f display=%.6f actual=%.6f baseline=%.6f growth=%.6f)\n",
                        epoch+1,controller.steps_done,frames,mask,warmed[0],live[0],controller.device_bytes,explicit_display,owned,actual,warmed_resident[mask],residual,gpu_tolerance,mib(warmed[0]),mib(live[0]),mib(controller.device_bytes),mib(explicit_display),mib(actual),mib(warmed_resident[mask]),mib(residual));std::fflush(stderr);}
                    require(residual<=gpu_tolerance,"Soak actual resident use grew beyond the equal-load warm baseline plus 16 MiB");
                    do{next_checkpoint+=record_chunk;}while(next_checkpoint<=controller.steps_done);
                }
                if(!imported&&controller.steps_done>=epoch_steps/2){
                    const auto before=prefix_hash(controller.record,controller.record.samples);const auto samples=controller.record.samples;
                    controller.export_native(temporary.file);controller.import_record(temporary.file);require(controller.external_record.has_value(),"Soak did not import its native record");
                    const auto& external=*controller.external_record;require(external.samples==samples&&external.dt==controller.record.dt&&record_first_time(external)==record_first_time(controller.record)&&
                        external.component_mask==7&&!external.source_complete,"Soak native import changed exact prefix metadata");
                    for(int component=0;component<3;++component)for(std::size_t receiver=0;receiver<external.positions.size();++receiver)
                        for(std::size_t sample=0;sample<samples;++sample)require(bits(record_sample(external,component,receiver,sample))==bits(record_sample(controller.record,component,receiver,sample)),"Soak native import changed a raw sample bit");
                    require(prefix_hash(controller.record,samples)==before,"Soak record import modified the live record");
                    temporary.remove_file();require(!std::filesystem::exists(temporary.file),"Soak native fixture remained after import");imported=true;++imports;
                }
                if(controller.steps_done>=next_progress||controller.finished()){
                    const auto cpu=cpu_memory.sample();const auto live=gpu_memory();const auto peaks=cpu_memory.peaks();
                    std::printf("Soak progress session=%zu step=%zu/%zu record=%zu chunk_wraps=%zu CUDA_free_mib=%.3f explicit_display_mib=%.3f preview_mib=%.3f PrivateUsage_mib=%.3f WorkingSet_mib=%.3f OS_PeakWorkingSet_mib=%.3f\n",
                        epoch+1,controller.steps_done,epoch_steps,controller.record.samples,controller.steps_done/record_chunk,mib(live[0]),mib(wave3d::graphics::ScalarTarget::all_bytes()),mib(preview.bytes()),mib(cpu.private_usage),mib(cpu.working_set),mib(peaks.os_peak_working_set));
                    std::fflush(stdout);do{next_progress+=1024;}while(next_progress<=controller.steps_done);
                }
            }
            require(controller.steps_done==epoch_steps&&controller.record.samples==epoch_steps&&controller.record.source_complete,"Soak lost final native samples or completeness");
            total_steps+=controller.steps_done;
        }
    }
    const auto preview_hits=preview.hits(),preview_misses=preview.misses();preview.clear();require(preview.bytes()==0,"Soak retained pinned CPU preview data");
    require(wave3d::graphics::ScalarTarget::all_bytes()==0,"Soak retained owned GPU display resources");
    const auto returned=idle_gpu();const auto final_loss=warmed[0]>returned[0]?warmed[0]-returned[0]:0;
    require(final_loss<=gpu_tolerance,"Soak did not return GPU memory within its fixed warmed-driver allowance");
    temporary.cleanup();require(!std::filesystem::exists(temporary.directory),"Soak temporary directory was not removed");
    const auto cpu=cpu_memory.sample();cpu_memory.stop();const auto cpu_peaks=cpu_memory.peaks();
    const double seconds=std::chrono::duration<double>(Clock::now()-start).count();
    require(total_steps==epoch_steps*epochs&&checkpoints>=epochs*epoch_steps/record_chunk&&imports==epochs,"Soak did not exercise its fixed number of steps/ring wraps/imports");
    require(preview_hits>0&&preview_misses>0,"Soak did not exercise preview cache reuse/replacement");require(glGetError()==GL_NO_ERROR,"Soak ended with an OpenGL error");
    std::printf("Soak bounds: total_steps=%zu sessions=%zu rebuilds=2 record_chunk_wraps=%zu finite_immutable_checkpoints=%zu paused_frames=%zu warmup_frames=%zu exact_imports=%zu raw_capacity_peak=%zu imported_capacity_peak=%zu preview_peak=%zu preview_cap=%zu preview_hits=%zu preview_misses=%zu display_peak=%zu display_cap=%zu\n",
        total_steps,epochs,total_steps/record_chunk,checkpoints,frames-warmup_frames,warmup_frames,imports,raw_peak,imported_peak,preview_peak,trace_preview_budget,preview_hits,preview_misses,display_peak,wave3d::graphics::scalar_display_budget);
    std::printf("Soak CPU: PrivateUsage_after_mib=%.3f WorkingSet_after_mib=%.3f sampled_private_peak_mib=%.3f sampled_working_peak_mib=%.3f OS_PeakWorkingSet_mib=%.3f OS_PeakPagefileUsage_mib=%.3f sampling_ms=10 samples=%llu\n",
        mib(cpu.private_usage),mib(cpu.working_set),mib(cpu_peaks.sampled_private),mib(cpu_peaks.sampled_working_set),mib(cpu_peaks.os_peak_working_set),mib(cpu_peaks.os_peak_pagefile_usage),static_cast<unsigned long long>(cpu_peaks.samples));
    std::printf("Soak GPU: warmed_free_mib=%.3f minimum_free_mib=%.3f returned_free_mib=%.3f final_loss_mib=%.6f maximum_loaded_growth_mib=%.6f fixed_growth_and_return_tolerance_mib=16 owned_display_after=0 preview_after=0 temporary_files_after=0\n",
        mib(warmed[0]),mib(minimum_free),mib(returned[0]),mib(final_loss),mib(largest_residual_loss));
    std::printf("Soak validation passed: %.3f seconds; bounded 12288-step/3-session run, 48 record-ring wraps, paused controls and exact native imports; not an unlimited-duration stability claim\n",seconds);
}
} // namespace workbench
#endif
