#include "graphics/gl.hpp"
#include "workbench/model.hpp"
#include "wave3d/cuda/forward_session.hpp"
#include "wave3d/cuda/cuda_error.hpp"
#include <cuda_gl_interop.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
namespace n=wave3d;namespace d=wave3d::cuda;namespace w=workbench;
using Clock=std::chrono::steady_clock;
constexpr std::size_t warm_steps=8,measured_steps=16,profile_steps=warm_steps+measured_steps,total_steps=2000;
constexpr std::size_t reserve_bytes=512ull*1024*1024;
constexpr std::array<const char*,6> stage_names{"stress_bulk_cpml","source","free_surface_stress",
    "velocity_bulk_cpml","free_surface_velocity","receiver_sample"};
void require(bool value,const char* message){if(!value)throw std::runtime_error(message);}
double ms(Clock::time_point first,Clock::time_point last){return std::chrono::duration<double,std::milli>(last-first).count();}
std::uint32_t bits(float value){std::uint32_t result=0;std::memcpy(&result,&value,sizeof(result));return result;}
std::uint64_t hash(const std::vector<float>& values){std::uint64_t result=1469598103934665603ull;
    for(const float value:values){require(std::isfinite(value),"Profile recorded a nonfinite raw receiver sample");result^=bits(value);result*=1099511628211ull;}return result;}

// This standalone executable keeps a visible foreground GL context, selecting
// the same CUDA/GL-matched device as the application. No simulation image,
// ImGui UI, render texture, model file or receiver export is produced.
struct Window {
    GLFWwindow* window=nullptr;
    Window(){
        glfwSetErrorCallback([](int code,const char* message){std::fprintf(stderr,"GLFW %d: %s\n",code,message);});
        require(glfwInit()!=0,"Cannot initialize GLFW for the visible solver profile");
        try{
            glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR,3);glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR,3);
            glfwWindowHint(GLFW_OPENGL_PROFILE,GLFW_OPENGL_CORE_PROFILE);glfwWindowHint(GLFW_VISIBLE,GLFW_TRUE);
            window=glfwCreateWindow(640,360,"Wave3D solver stage profile - no field rendering",nullptr,nullptr);
            require(window!=nullptr,"Cannot create the visible profiling context");glfwMakeContextCurrent(window);glfwSwapInterval(0);
            const auto graphics=n::graphics::initialize_gl();unsigned count=0;int devices[16]{};
            d::check(cudaGLGetDevices(&count,devices,16,cudaGLDeviceListAll),"profile CUDA/GL device matching");
            require(count==1,"Expected one CUDA device matching the visible NVIDIA OpenGL context");
            d::check(cudaSetDevice(devices[0]),"select CUDA device matching the profile window");cudaDeviceProp properties{};
            d::check(cudaGetDeviceProperties(&properties,devices[0]),"read profile CUDA device properties");
            int driver=0,runtime=0;d::check(cudaDriverGetVersion(&driver),"read profile CUDA driver version");
            d::check(cudaRuntimeGetVersion(&runtime),"read profile CUDA runtime version");
            glfwShowWindow(window);glfwFocusWindow(window);glfwPollEvents();
            std::printf("Solver profile context: visible=%d focused=%d iconified=%d GL=%s vendor=%s renderer=%s CUDA_device=%d name=%s compute=%d.%d SMs=%d driver=%d runtime=%d\n",
                glfwGetWindowAttrib(window,GLFW_VISIBLE),glfwGetWindowAttrib(window,GLFW_FOCUSED),glfwGetWindowAttrib(window,GLFW_ICONIFIED),
                graphics.version.c_str(),graphics.vendor.c_str(),graphics.renderer.c_str(),devices[0],properties.name,
                properties.major,properties.minor,properties.multiProcessorCount,driver,runtime);
        }catch(...){if(window)glfwDestroyWindow(window);window=nullptr;glfwTerminate();throw;}
    }
    ~Window(){if(window)glfwDestroyWindow(window);glfwTerminate();}
    void poll()const{glfwPollEvents();require(!glfwWindowShouldClose(window),"Solver profile was interrupted by closing its window");}
};
// Events are timing-enabled and recorded on the original default stream. No
// event between stages is waited on; one wait follows the final receiver event.
struct Events {
    std::array<cudaEvent_t,7> values{};
    Events(){try{for(auto& event:values)d::check(cudaEventCreate(&event),"create solver profile event");}catch(...){release();throw;}}
    ~Events(){release();}
    void release()noexcept{for(auto& event:values)if(event){cudaEventDestroy(event);event=nullptr;}}
    void record(std::size_t position){d::check(cudaEventRecord(values.at(position),0),"record solver stage event");}
    double elapsed(std::size_t first,std::size_t last)const{float result=0;d::check(cudaEventElapsedTime(&result,values.at(first),values.at(last)),"read solver stage interval");
        require(std::isfinite(result)&&result>=0,"Solver stage event returned an invalid interval");return double(result);}
};
struct Step {
    std::array<double,6> stages{};
    double cuda_interval=0,host_submit=0,host_wait=0,advance_wall=0,record_archive=0,step_wall=0;
};
struct Summary {
    Step sum;std::size_t count=0;
    void add(const Step& value){++count;for(std::size_t i=0;i<sum.stages.size();++i)sum.stages[i]+=value.stages[i];
        sum.cuda_interval+=value.cuda_interval;sum.host_submit+=value.host_submit;sum.host_wait+=value.host_wait;
        sum.advance_wall+=value.advance_wall;sum.record_archive+=value.record_archive;sum.step_wall+=value.step_wall;}
    void print(const std::string& tag,const char* name,bool free_top)const{
        const double samples=double(std::max(std::size_t(1),count));
        std::printf("Solver profile tag=%s case=%s measured=%zu free_top=%d",tag.c_str(),name,count,int(free_top));
        for(std::size_t i=0;i<stage_names.size();++i)std::printf(" %s_ms=%.6f",stage_names[i],sum.stages[i]/samples);
        std::printf(" cuda_interval_ms=%.6f host_submit_ms=%.6f host_final_wait_ms=%.6f advance_wall_ms=%.6f record_archive_ms=%.6f step_wall_ms=%.6f\n",
            sum.cuda_interval/samples,sum.host_submit/samples,sum.host_wait/samples,sum.advance_wall/samples,sum.record_archive/samples,sum.step_wall/samples);
        std::fflush(stdout);
    }
};
struct Prepared {
    w::Config config;n::ElasticCoefficients coefficients;n::PreparedMomentTensorSource source;n::PreparedReceiverSet receivers;
    n::CpmlProfile profile;std::optional<n::TractionFreeSurface> surface;
    explicit Prepared(w::Config next):config(next){
        const auto model=w::generate(config);w::validate(config,model);const auto& grid=model.physical.grid;
        const auto dt=w::time_step(config,model);coefficients=n::prepare_elastic_coefficients(model.physical);
        source=n::prepare_moment_tensor_source_stencils(grid,w::source(config,grid));
        receivers=n::prepare_receiver_stencils(grid,n::prepare_receiver_set(grid,w::receiver_positions(config)));
        const double vp=*std::max_element(model.physical.vp_m_s.begin(),model.physical.vp_m_s.end());
        profile=n::prepare_cpml_profile(grid,{dt,vp,config.frequency,1e-3,2,1,{true,true,true,true,!config.free_top,true}});
        if(config.free_top)surface=n::prepare_traction_free_surface(grid);
    }
    std::size_t planned_bytes()const{
        const auto& grid=coefficients.grid;const auto& sides=profile.parameters.sides;
        auto result=d::DeviceElasticCoefficients::storage_bytes(coefficients);
        const auto add=[&](std::size_t count,std::size_t bytes){result=n::detail::checked_size_add(result,n::detail::checked_size_product(count,bytes,"Profile memory overflow"),"Profile memory overflow");};
        add(grid.allocated_cell_count(),9*sizeof(float));add(profile.bytes(),1);
        for(const auto layout:{n::make_cpml_slab_layout(grid,0,sides.x_min,sides.x_max),n::make_cpml_slab_layout(grid,1,sides.y_min,sides.y_max),n::make_cpml_slab_layout(grid,2,sides.z_min,sides.z_max)})add(layout.cells,6*sizeof(float));
        add(48,sizeof(std::size_t)+sizeof(double));add(receivers.receivers.size(),24*(sizeof(std::size_t)+sizeof(double)));
        add(receivers.receivers.size()*std::min(total_steps,std::size_t(256)),3*sizeof(float));return result;
    }
};
struct State {
    d::DeviceElasticCoefficients coefficients;d::DeviceElasticWavefield wave;d::DeviceMomentTensorSource source;
    d::DeviceReceiverSet receivers;d::DeviceReceiverTraces traces;d::DeviceCpmlProfile profile;d::DeviceCpmlState cpml;
    std::optional<d::DeviceTractionFreeSurface> surface;
    explicit State(const Prepared& input):coefficients(input.coefficients),wave(input.coefficients.grid),source(input.source),receivers(input.receivers),
        traces(input.receivers.receivers.size(),total_steps,input.profile.parameters.dt_s),profile(input.profile),cpml(input.profile){
        if(input.surface)surface.emplace(*input.surface);d::synchronize();std::size_t available=0,total=0;
        d::check(cudaMemGetInfo(&available,&total),"profile post-allocation CUDA reserve");require(available>=reserve_bytes,"Solver profile allocation exhausted the 512 MiB CUDA reserve");
    }
    std::size_t bytes()const{return coefficients.bytes()+wave.bytes()+source.bytes()+receivers.bytes()+traces.bytes()+profile.bytes()+cpml.bytes();}
    Step step(std::size_t index,Events& events){
        require(index+1<traces.capacity_steps()&&index+1<total_steps,"Profile measured an implicit receiver archival boundary");
        const auto begin=Clock::now();events.record(0);
        d::update_elastic_stresses_cpml(wave,coefficients,profile,cpml);events.record(1);
        d::inject_moment_tensor_source(wave,source,index,profile.dt_s());events.record(2);
        if(surface)d::apply_traction_free_stresses(wave,*surface);events.record(3);
        d::update_elastic_velocities_cpml(wave,coefficients,profile,cpml);events.record(4);
        if(surface)d::apply_traction_free_velocities(wave,*surface);events.record(5);
        d::sample_receivers_after_velocity_step(wave,receivers,traces,index);events.record(6);
        const auto submitted=Clock::now();d::check(cudaEventSynchronize(events.values.back()),"wait for final solver stage event");const auto complete=Clock::now();
        Step result;for(std::size_t stage=0;stage<result.stages.size();++stage)result.stages[stage]=events.elapsed(stage,stage+1);
        if(!surface)result.stages[2]=result.stages[4]=0;
        result.cuda_interval=events.elapsed(0,6);result.host_submit=ms(begin,submitted);result.host_wait=ms(submitted,complete);result.advance_wall=ms(begin,complete);
        const auto archive=Clock::now();traces.refresh_preview();const auto archived=Clock::now();result.record_archive=ms(archive,archived);
        // CUDA event query overhead is outside advance/record timings. The
        // application-equivalent whole step is advance plus native archival.
        result.step_wall=result.advance_wall+result.record_archive;
        require(traces.archived_steps()==index+1,"Profile did not preserve each original receiver step");return result;
    }
};
template<class Read>std::vector<float> raw_prefix(std::size_t receivers,Read read){
    std::vector<float> result;result.reserve(3*receivers*profile_steps);
    for(std::size_t component=0;component<3;++component){const auto& values=read(component);
        require(values.size()==receivers*total_steps,"Profile receiver history storage changed its production stride");
        for(std::size_t receiver=0;receiver<receivers;++receiver)for(std::size_t sample=0;sample<profile_steps;++sample)
            result.push_back(values[receiver*total_steps+sample]);}return result;
}
struct Case {const char* name;w::Config config;};
std::array<Case,4> cases(){
    w::Config small;small.steps=int(total_steps);small.batch=8;
    auto reference=small;w::apply_scale_preset(reference,true);
    auto heterogeneous=small;heterogeneous.preset=7;auto closed=heterogeneous;closed.free_top=false;
    return {{{"small",small},{"reference",reference},{"heterogeneous-free",heterogeneous},{"heterogeneous-cpml",closed}}};
}
void run(const Case& test,const std::string& tag,const Window& window){
    const auto prepared_at=Clock::now();Prepared input(test.config);const double prepare_ms=ms(prepared_at,Clock::now());
    std::size_t available=0,total=0;d::check(cudaMemGetInfo(&available,&total),"profile memory preflight");const auto expected=input.planned_bytes();
    require(available>=reserve_bytes&&expected<=available-reserve_bytes,"Solver profile would consume the 512 MiB CUDA reserve");
    const auto& grid=input.coefficients.grid;const auto receiver_count=input.receivers.receivers.size();std::vector<float> timed_raw;
    Summary measured;double allocated_ms=0;std::size_t owned=0;
    {
        const auto allocated_at=Clock::now();State state(input);Events events;allocated_ms=ms(allocated_at,Clock::now());owned=state.bytes();
        require(owned==expected,"Solver profile device-byte preflight differs from its actual arrays");
        for(std::size_t step=0;step<profile_steps;++step){window.poll();const auto result=state.step(step,events);if(step>=warm_steps)measured.add(result);}
        timed_raw=raw_prefix(receiver_count,[&](std::size_t component)->const std::vector<float>&{return state.traces.host_component(component);});
    }
    // All timed device arrays have been destroyed before the original session
    // is allocated. This short serial comparison checks composition/order,
    // not an independent numerical/physics baseline or a long-run replay.
    {
        d::CudaForwardSession session(input.coefficients,input.source,input.receivers,input.profile,input.surface,total_steps);
        require(session.owned_device_bytes()==owned,"Profile and production paths own different persistent arrays");window.poll();
        const auto metadata=session.advance(profile_steps);session.refresh_receiver_preview();
        require(metadata.completed_steps==profile_steps&&metadata.step_index_n==profile_steps-1&&metadata.velocity_time_s==double(profile_steps)*session.dt_s()&&
            metadata.stress_time_s==(double(profile_steps-1)+.5)*session.dt_s(),"Profile/production comparison lost staggered clocks or original step count");
        const auto production_raw=raw_prefix(receiver_count,[&](std::size_t component)->const std::vector<float>&{return session.receiver_history(component);});
        require(timed_raw.size()==production_raw.size()&&std::memcmp(timed_raw.data(),production_raw.data(),timed_raw.size()*sizeof(float))==0,
            "Timed split stages changed raw sample bits compared with the production forward session");
    }
    std::printf("Solver profile fixture tag=%s case=%s grid=%zux%zux%zu allocated=%zux%zux%zu halo=%zu pml=%d free_top=%d preset=%d receivers=%zu dt_s=%.12g first_raw_s=%.12g raw_stride=%zu ring_steps=256 warm=%zu measured=%zu host_prepare_ms=%.3f device_prepare_ms=%.3f owned_mib=%.3f raw_bits_same=1 raw_hash=%llu\n",
        tag.c_str(),test.name,grid.nx,grid.ny,grid.nz,grid.allocated_nx(),grid.allocated_ny(),grid.allocated_nz(),grid.halo,test.config.pml,int(test.config.free_top),test.config.preset,
        receiver_count,input.profile.parameters.dt_s,input.profile.parameters.dt_s,total_steps,warm_steps,measured_steps,prepare_ms,allocated_ms,double(owned)/(1024*1024),
        static_cast<unsigned long long>(hash(timed_raw)));measured.print(tag,test.name,test.config.free_top);
}
} // namespace

int main(int argc,char** argv){
    try{
        std::string tag="current",selected="all";
        for(int i=1;i<argc;++i){const std::string argument=argv[i];if((argument=="--tag"||argument=="--case")&&i+1<argc){
                if(argument=="--tag")tag=argv[++i];else selected=argv[++i];}
            else if(argument=="--help"){std::printf("solver_profile [--tag label] [--case all|small|reference|heterogeneous-free|heterogeneous-cpml]\n");return 0;}
            else throw std::invalid_argument("Unknown/incomplete solver profile option");}
        const auto inputs=cases();require(selected=="all"||std::any_of(inputs.begin(),inputs.end(),[&](const auto& value){return selected==value.name;}),"Unknown solver profile case");
        std::printf("Solver profiling method: original 12th-order/double kernels and CPML storage; default-stream CUDA events delimit stress+CPML, source, free stress, velocity+CPML, free velocity, receiver sampling. One final event wait per measured step; no per-stage synchronization. GPU intervals can include host submission starvation and event overhead, so tiny phases are not claimed as isolated kernel execution. CPU submit and final wait overlap GPU execution and must not be added to GPU intervals. CPU archival is the separate native refresh_preview call after completion; ring boundaries are excluded. 8 warm + 16 measured steps per case, followed by one serial 24-step same-version composition/raw-bit sanity comparison; no GL field rendering, file output, FPS or hardware timing pass threshold.\n");
        std::fflush(stdout);Window window;for(const auto& test:inputs)if(selected=="all"||selected==test.name)run(test,tag,window);
        std::printf("Solver stage profile passed: all requested short cases retain original raw clocks and same-version composition/raw-bit sanity. The reference-scale 24-step receiver prefix can be entirely zero; this comparison is not an independent old-solver numerical oracle.\n");return 0;
    }catch(const std::exception& error){std::fprintf(stderr,"Solver profile failed: %s\n",error.what());return 1;}
}
