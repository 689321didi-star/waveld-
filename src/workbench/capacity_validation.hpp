#pragma once
#ifdef WAVE3D_ENABLE_CUDA
#include "graphics/scalar_target.hpp"
#include "wave3d/cuda/cuda_error.hpp"
#include <psapi.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#pragma comment(lib,"psapi.lib")

namespace workbench {
struct CapacityHostMemory {
    std::uint64_t physical=0,commit=0,private_bytes=0,peak_commit=0,peak_working_set=0;
};
inline CapacityHostMemory capacity_host_memory(){
    MEMORYSTATUSEX memory{};memory.dwLength=sizeof(memory);
    if(!GlobalMemoryStatusEx(&memory))throw std::runtime_error("Cannot inspect capacity-test host memory");
    PROCESS_MEMORY_COUNTERS_EX process{};process.cb=sizeof(process);
    if(!GetProcessMemoryInfo(GetCurrentProcess(),reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&process),sizeof(process)))
        throw std::runtime_error("Cannot inspect capacity-test process memory");
    return {memory.ullAvailPhys,memory.ullAvailPageFile,process.PrivateUsage,process.PeakPagefileUsage,process.PeakWorkingSetSize};
}
struct CapacityLocalCheck {std::size_t values=0,nonzero=0;double step_s=0;};
template<class App>CapacityLocalCheck capacity_local_check(App& app){
    using Clock=std::chrono::steady_clock;CapacityLocalCheck result;
    if(app.engine.active.steps<2)return result;
    const auto& original=*app.engine.active_model;const auto& g=original.physical.grid;auto config=app.engine.active;
    config.nx=int(std::min<std::size_t>(g.nx,64));config.ny=int(std::min<std::size_t>(g.ny,64));config.nz=int(std::min<std::size_t>(g.nz,64));
    const auto ox=std::size_t(std::clamp(int(std::floor(config.source[0]/config.spacing))-31,0,int(g.nx)-config.nx));
    const auto oy=std::size_t(std::clamp(int(std::floor(config.source[1]/config.spacing))-31,0,int(g.ny)-config.ny));
    const auto oz=std::size_t(std::clamp(int(std::floor(config.source[2]/config.spacing))-31,0,int(g.nz)-config.nz));
    config.source[0]-=ox*double(config.spacing);config.source[1]-=oy*double(config.spacing);config.source[2]-=oz*double(config.spacing);
    Model small;small.physical.grid=grid(config);small.free_top=config.free_top;auto& p=small.physical;const auto& local=p.grid;
    p.vp_m_s.resize(local.physical_cell_count());p.vs_m_s.resize(p.vp_m_s.size());p.density_kg_m3.resize(p.vp_m_s.size());
    for(std::size_t z=0;z<local.nz;++z)for(std::size_t y=0;y<local.ny;++y)for(std::size_t x=0;x<local.nx;++x){
        const auto source=x+ox+g.nx*(y+oy+g.ny*(z+oz)),target=x+local.nx*(y+local.ny*z);
        p.vp_m_s[target]=original.physical.vp_m_s[source];p.vs_m_s[target]=original.physical.vs_m_s[source];p.density_kg_m3[target]=original.physical.density_kg_m3[source];}
    const double dt=app.engine.record.dt,max_vp=*std::max_element(original.physical.vp_m_s.begin(),original.physical.vp_m_s.end());
    const auto coefficients=wave3d::prepare_elastic_coefficients(p);
    const auto prepared_source=wave3d::prepare_moment_tensor_source_stencils(local,source(config,local,0));
    const auto prepared_receivers=wave3d::prepare_receiver_stencils(local,wave3d::prepare_receiver_set(local,{{config.source[0]+config.spacing,config.source[1],config.source[2]}}));
    const auto cpml=wave3d::prepare_cpml_profile(local,{dt,max_vp,config.frequency,1e-3,2,1,{true,true,true,true,!config.free_top,true}});
    std::optional<wave3d::TractionFreeSurface> surface;if(config.free_top)surface=wave3d::prepare_traction_free_surface(local);
    wave3d::cuda::CudaForwardSession reference(coefficients,prepared_source,prepared_receivers,cpml,surface,2);
    const auto begin=Clock::now();app.engine.tick(true);app.engine.tick(true);result.step_s=std::chrono::duration<double>(Clock::now()-begin).count();
    (void)reference.advance(2);const auto a=app.engine.solver()->device_wavefield_view(),b=reference.device_wavefield_view();
    const float* large[]{a.vx_m_s.data(),a.vy_m_s.data(),a.vz_m_s.data(),a.sxx_pa.data(),a.syy_pa.data(),a.szz_pa.data(),a.sxy_pa.data(),a.sxz_pa.data(),a.syz_pa.data()};
    const float* little[]{b.vx_m_s.data(),b.vy_m_s.data(),b.vz_m_s.data(),b.sxx_pa.data(),b.syy_pa.data(),b.szz_pa.data(),b.sxy_pa.data(),b.sxz_pa.data(),b.syz_pa.data()};
    const auto depth=local.nz,count=local.nx*local.ny*depth;
    std::vector<float> first(count),second(count);
    const auto copy=[&](const float* field,const wave3d::Grid3D& grid,std::size_t x,std::size_t y,std::size_t z,std::vector<float>& output){
        cudaMemcpy3DParms transfer{};transfer.srcPtr={const_cast<float*>(field),grid.allocated_nx()*sizeof(float),grid.allocated_nx()*sizeof(float),grid.allocated_ny()};
        transfer.srcPos={(grid.physical_origin_x()+x)*sizeof(float),grid.physical_origin_y()+y,grid.physical_origin_z()+z};
        transfer.dstPtr={output.data(),local.nx*sizeof(float),local.nx*sizeof(float),local.ny};
        transfer.extent={local.nx*sizeof(float),local.ny,depth};transfer.kind=cudaMemcpyDeviceToHost;
        wave3d::cuda::check(cudaMemcpy3D(&transfer),"capacity local consistency region");};
    for(int c=0;c<9;++c){copy(large[c],g,ox,oy,oz,first);copy(little[c],local,0,0,0,second);
        for(std::size_t i=0;i<count;++i){if(!std::isfinite(first[i])||!std::isfinite(second[i])||
            (!(first[i]==0&&second[i]==0)&&std::memcmp(&first[i],&second[i],sizeof(float)))){
                std::printf("CAPACITY local_mismatch component=%d index=%zu large=%.9g small=%.9g\n",c,i,first[i],second[i]);
                throw std::runtime_error("Large-grid field differs from identical local small-grid physics after two steps");}
            ++result.values;result.nonzero+=first[i]!=0;}}
    if(!result.nonzero)throw std::runtime_error("Local capacity comparison has no nonzero signal");
    std::printf("CAPACITY local_consistency steps=2 checked=%zu nonzero=%zu exact_nonzero_bits=1 signed_zeros_equivalent=1\n",result.values,result.nonzero);std::fflush(stdout);
    return result;
}
// Exercise the real Controller, kernels and optional complete workspace. No
// model, trace export, preference or whole-volume CPU wavefield copy is made.
// mode=-1 estimates only; 0 solver; 1 four-view ImGui/ImPlot/CUDA-GL workspace.
template<class App>int validate_capacity(App& app,GLFWwindow* window,int nx,int ny,int nz,int steps,int pml,bool free_top,int receivers,int mode,int model_kind=1,double source_z=-1){
    using Clock=std::chrono::steady_clock;constexpr std::uint64_t MiB=1024ull*1024;
    const auto require=[](bool value,const char* message){if(!value)throw std::runtime_error(message);};
    require(mode>=-1&&mode<=1&&steps>0&&steps<=1000000&&receivers>0&&receivers<=4096&&model_kind>=0&&model_kind<=8,"Invalid capacity-probe parameters");
    Config config;config.nx=nx;config.ny=ny;config.nz=nz;config.pml=pml;config.free_top=free_top;config.steps=steps;config.batch=8;
    config.preset=model_kind;
    config.rx=receivers%5==0?receivers/5:receivers;config.ry=receivers%5==0?5:1;
    const double h=config.spacing;
    config.source[0]=(double(nx)-1)*h*.5;config.source[1]=(double(ny)-1)*h*.5;config.source[2]=std::min(3.5,(double(nz)-1)*.25)*h;
    if(source_z>=0)config.source[2]=source_z*h;
    config.receiver_origin[0]=h;config.receiver_origin[1]=config.ry==1?config.source[1]:h;config.receiver_origin[2]=config.source[2];
    config.receiver_spacing[0]=(double(nx)-3)*h/std::max(1,config.rx-1);config.receiver_spacing[1]=(double(ny)-3)*h/std::max(1,config.ry-1);
    wave3d::Grid3D geometry;
    try{geometry=grid(config);}catch(const std::exception& error){std::printf("CAPACITY status=GRID_REJECT nx=%d ny=%d nz=%d reason=%s\n",nx,ny,nz,error.what());return 2;}
    const auto physical=geometry.physical_cell_count(),allocated=geometry.allocated_cell_count();
    const auto plan=wave3d::estimate_memory({nx,ny,nz,6,pml,receivers,steps,free_top});
    const auto cpu_min=12ull*physical+36ull*allocated+12ull*receivers*steps;
    const auto gpu_estimate=plan.total_device-plan.display_slice+(mode==1?128*MiB:0);
    std::size_t gpu_free=0,gpu_total=0;wave3d::cuda::check(cudaMemGetInfo(&gpu_free,&gpu_total),"capacity preflight memory");
    const auto host=capacity_host_memory();
    std::printf("CAPACITY estimate nx=%d ny=%d nz=%d physical=%zu allocated=%zu pml=%d free_top=%d receivers=%d steps=%d mode=%d model=%d source_z_grid=%.17g cpu_prepare_min_bytes=%llu gpu_estimate_bytes=%llu gpu_free_bytes=%zu gpu_total_bytes=%zu host_physical_free=%llu host_commit_free=%llu\n",
        nx,ny,nz,physical,allocated,pml,int(free_top),receivers,steps,mode,model_kind,config.source[2]/h,cpu_min,static_cast<unsigned long long>(gpu_estimate),gpu_free,gpu_total,
        static_cast<unsigned long long>(host.physical),static_cast<unsigned long long>(host.commit));std::fflush(stdout);
    if(mode==-1){std::printf("CAPACITY status=ESTIMATE_ONLY\n");return 0;}
    // This is a probe safety guard, not a new production model restriction.
    // WDDM also charges GPU backing allocations against Windows commit. Keep
    // that conservative allowance as well as the CPU preparation peak.
    if(host.commit<cpu_min+gpu_estimate+512*MiB){std::printf("CAPACITY status=HOST_BUDGET_SKIP required_commit_with_headroom=%llu\n",cpu_min+gpu_estimate+512*MiB);return 3;}
    if(gpu_free<gpu_estimate+512*MiB){std::printf("CAPACITY status=GPU_BUDGET_SKIP required_with_reserve=%llu\n",static_cast<unsigned long long>(gpu_estimate+512*MiB));return 4;}
    struct OwnedDirectory {std::filesystem::path path;bool owned=false;~OwnedDirectory(){std::error_code error;
        if(owned&&!std::filesystem::is_symlink(path,error)&&std::filesystem::is_empty(path,error))std::filesystem::remove(path,error);}};
    OwnedDirectory recovery{std::filesystem::temp_directory_path()/("wave3d-capacity-"+std::to_string(GetCurrentProcessId())+"-"+std::to_string(Clock::now().time_since_epoch().count()))};
    recovery.owned=std::filesystem::create_directory(recovery.path);require(recovery.owned,"Cannot create an independent capacity recovery directory");app.engine.set_recovery_directory(recovery.path);
    const auto started=Clock::now();std::string phase;auto progress_time=started;
    OperationControl progress([&](const OperationProgress& p){const auto now=Clock::now();
        if(p.phase!=phase||now-progress_time>std::chrono::seconds(10)){phase=p.phase;progress_time=now;
            std::printf("CAPACITY preparation phase=%s completed=%llu total=%llu elapsed_s=%.3f host_commit_free=%llu\n",phase.c_str(),
                static_cast<unsigned long long>(p.completed),static_cast<unsigned long long>(p.total),std::chrono::duration<double>(now-started).count(),
                static_cast<unsigned long long>(capacity_host_memory().commit));std::fflush(stdout);}});
    app.engine.draft=config;
    {OperationScope scope(progress);app.engine.initialize();}
    const double initialization_s=std::chrono::duration<double>(Clock::now()-started).count();
    const auto initialized_host=capacity_host_memory();const auto device_bytes=app.engine.device_bytes;
    const auto revision=app.engine.revision;const double dt=app.engine.record.dt;
    const auto local_check=capacity_local_check(app);
    app.screen=AppScreen::SeisSim_3D;app.layout=0;app.reset_layout=true;
    std::size_t frames=0,display_peak=0,preview_peak=0,window_restores=0;std::size_t minimum_free=gpu_free;
    auto& io=ImGui::GetIO();io.IniFilename=io.LogFilename=nullptr;glfwSwapInterval(0);
    const auto check_memory=[&]{std::size_t available=0,total=0;wave3d::cuda::check(cudaMemGetInfo(&available,&total),"capacity running memory");
        minimum_free=std::min(minimum_free,available);display_peak=std::max(display_peak,wave3d::graphics::ScalarTarget::all_bytes());
        preview_peak=std::max(preview_peak,app.trace_panel.cache_bytes());
        require(available>=512*MiB,"Capacity probe breached the 512 MiB CUDA reserve");
        require(display_peak<=128*MiB&&preview_peak<=32*MiB,"Capacity probe exceeded the display/preview budget");};
    const auto frame=[&]{glfwPollEvents();require(!glfwWindowShouldClose(window),"Capacity probe window closed by user");
        int width=0,height=0;glfwGetFramebufferSize(window,&width,&height);
        if(width<=0||height<=0||glfwGetWindowAttrib(window,GLFW_ICONIFIED)){
            glfwRestoreWindow(window);glfwSetWindowSize(window,1600,1000);glfwPollEvents();++window_restores;glfwGetFramebufferSize(window,&width,&height);
            if(width<=0||height<=0){glfwWaitEventsTimeout(.05);return;}}
        ImGui_ImplOpenGL3_NewFrame();ImGui_ImplGlfw_NewFrame();io.AddFocusEvent(true);ImGui::NewFrame();
        app.draw(width,height);ImGui::Render();
        glViewport(0,0,width,height);glClear(GL_COLOR_BUFFER_BIT);ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());glfwSwapBuffers(window);glFinish();++frames;
        require(!app.engine.error&&!app.preview_failures&&!app.background.busy(),"Capacity workspace reported a preparation/render failure");check_memory();};
    if(mode==1){char title[160];std::snprintf(title,sizeof(title),"Wave3D capacity probe - %d x %d x %d",nx,ny,nz);glfwSetWindowTitle(window,title);glfwShowWindow(window);frame();frame();frame();
        for(const auto& view:app.views)require(bool(view)&&view->wave_texture(),"A capacity view failed to allocate its actual image");}
    else check_memory();
    const auto run_start=Clock::now();auto next_report=run_start;app.engine.running=true;
    while(app.engine.running){if(mode==1)frame();else{glfwPollEvents();app.engine.tick();check_memory();}
        require(app.engine.record.samples==app.engine.steps_done&&app.engine.revision==revision&&app.engine.record.dt==dt&&record_first_time(app.engine.record)==dt,
            "Capacity run changed record count, original clock or session");
        const auto now=Clock::now();if(now>=next_report||!app.engine.running){const auto memory=capacity_host_memory();
            std::printf("CAPACITY running step=%zu/%d elapsed_s=%.3f gpu_min_free=%zu device_bytes=%zu display_bytes=%zu host_peak_commit=%llu host_commit_free=%llu\n",
                app.engine.steps_done,steps,std::chrono::duration<double>(now-run_start).count(),minimum_free,device_bytes,display_peak,
                static_cast<unsigned long long>(memory.peak_commit),static_cast<unsigned long long>(memory.commit));std::fflush(stdout);next_report=now+std::chrono::seconds(10);}
        require(now-run_start<std::chrono::minutes(12),"Capacity run exceeded its bounded twelve-minute budget");}
    const double run_s=std::chrono::duration<double>(Clock::now()-run_start).count()+local_check.step_s;
    require(app.engine.finished()&&app.engine.steps_done==std::size_t(steps)&&app.engine.record.samples==std::size_t(steps),"Capacity run did not finish all requested native steps");
    std::size_t nonzero_traces=0;for(int c=0;c<3;++c)for(std::size_t r=0;r<app.engine.record.positions.size();++r)for(std::size_t s=0;s<app.engine.record.samples;++s){
        const float value=record_sample(app.engine.record,c,r,s);require(std::isfinite(value),"Capacity receiver contains NaN/Inf");nonzero_traces+=value!=0;}
    require(nonzero_traces>0,"Capacity probe produced no nonzero native signal");
    // Stream every allocated plane of all nine fields; avoid a nine-volume
    // CPU duplicate at precisely the scale whose memory capacity is tested.
    const auto fields=app.engine.solver()->device_wavefield_view();const float* pointers[]{fields.vx_m_s.data(),fields.vy_m_s.data(),fields.vz_m_s.data(),fields.sxx_pa.data(),fields.syy_pa.data(),fields.szz_pa.data(),fields.sxy_pa.data(),fields.sxz_pa.data(),fields.syz_pa.data()};
    const auto area=geometry.allocated_nx()*geometry.allocated_ny();std::vector<float> plane(area);std::size_t checked=0,nonzero_fields=0;
    for(int c=0;c<9;++c)for(std::size_t z=0;z<geometry.allocated_nz();++z){
        wave3d::cuda::check(cudaMemcpy(plane.data(),pointers[c]+z*area,area*sizeof(float),cudaMemcpyDeviceToHost),"capacity finite wavefield plane");
        for(const float value:plane){require(std::isfinite(value),"Capacity wavefield contains NaN/Inf");++checked;nonzero_fields+=value!=0;}}
    require(checked==allocated*9&&nonzero_fields>0,"Capacity wavefield coverage is incomplete");check_memory();const auto final_host=capacity_host_memory();
    std::printf("CAPACITY status=PASS nx=%d ny=%d nz=%d physical=%zu allocated=%zu pml=%d free_top=%d receivers=%d steps=%d mode=%d model=%d init_s=%.3f run_s=%.3f ms_per_step=%.3f frames=%zu device_bytes=%zu display_peak_bytes=%zu preview_peak_bytes=%zu gpu_min_free_bytes=%zu cpu_peak_commit_bytes=%llu cpu_after_prepare_bytes=%llu checked_field_values=%zu nonzero_field_values=%zu nonzero_trace_values=%zu dt_s=%.17g local_values=%zu cpu_peak_working_set_bytes=%llu\n",
        nx,ny,nz,physical,allocated,pml,int(free_top),receivers,steps,mode,model_kind,initialization_s,run_s,run_s*1000/steps,frames,device_bytes,display_peak,preview_peak,minimum_free,
        static_cast<unsigned long long>(final_host.peak_commit),static_cast<unsigned long long>(initialized_host.private_bytes),checked,nonzero_fields,nonzero_traces,dt,local_check.values,
        static_cast<unsigned long long>(final_host.peak_working_set));
    app.clear_configuration();require(!app.engine.ready()&&wave3d::graphics::ScalarTarget::all_bytes()==0,"Capacity run retained solver/display resources");
    std::size_t released_free=0,released_total=0;wave3d::cuda::check(cudaMemGetInfo(&released_free,&released_total),"capacity cleanup memory");
    std::printf("CAPACITY cleanup solver_ready=0 display_bytes=0 gpu_free_after=%zu window_restores=%zu\n",released_free,window_restores);std::fflush(stdout);return 0;
}
}
#endif
