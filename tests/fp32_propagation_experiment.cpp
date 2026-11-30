// Headless precision experiment. No alternate formulas, layout, launch shapes,
// sampling or CPML support. Both executables link the same sources; only the
// private propagation scalar differs. No accuracy pass threshold is invented.
#include "wave3d/cuda/forward_session.hpp"
#include "wave3d/cuda/cuda_error.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <memory>
#include <string>

namespace {
namespace n=wave3d; namespace d=n::cuda; namespace fs=std::filesystem;
using Clock=std::chrono::steady_clock;
constexpr std::array<const char*,9> wave_names{"vx","vy","vz","sxx","syy","szz","sxy","sxz","syz"};
constexpr std::array<const char*,18> cpml_names{"dvx_dx","dvy_dy","dvz_dz","dvx_dy","dvy_dx","dvx_dz","dvz_dx","dvy_dz","dvz_dy",
    "dsxx_dx","dsxy_dy","dsxz_dz","dsxy_dx","dsyy_dy","dsyz_dz","dsxz_dx","dsyz_dy","dszz_dz"};
void require(bool ok,const char* message){if(!ok)throw std::runtime_error(message);}
double seconds(Clock::time_point first){return std::chrono::duration<double>(Clock::now()-first).count();}
std::uint64_t hash(const std::vector<float>& values){std::uint64_t result=1469598103934665603ull;
    for(float value:values){require(std::isfinite(value),"Nonfinite output");std::uint32_t bits;std::memcpy(&bits,&value,4);result^=bits;result*=1099511628211ull;}return result;}
void write_floats(const fs::path& path,const std::vector<float>& values){(void)hash(values);std::ofstream out(path,std::ios::binary);
    out.write(reinterpret_cast<const char*>(values.data()),std::streamsize(values.size()*4));require(bool(out),"Cannot write output floats");}
struct Fixture {
    std::string name;
    n::Grid3D grid;
    bool free_top=false,layered=false,ordinary=false;
    std::size_t steps=1200;
    double dt=.0005;
    double max_vp=3120;
    n::PhysicalPoint3D source_position{};
    std::vector<n::PhysicalPoint3D> positions;
    n::ElasticCoefficients coefficients;
    n::PreparedMomentTensorSource source;
    n::PreparedReceiverSet receivers;
    n::CpmlProfile profile;
    std::optional<n::TractionFreeSurface> surface;
    explicit Fixture(const std::string& selected,int order=12):name(selected){
        const bool reference=selected=="reference"||selected=="reference-background";
        const bool strong=selected=="strong-free"||selected=="strong-closed";
        ordinary=selected=="ordinary";
        require(reference||strong||ordinary||selected=="uniform-free"||selected=="uniform-closed"||selected=="layered-free"||selected=="layered-closed","Unknown fixture");
        free_top=reference||selected.find("-free")!=std::string::npos;
        layered=strong||selected=="reference"||selected.find("layered-")==0;
        const std::size_t nx=reference?300:48,ny=reference?50:32,nz=reference?300:64,pml=12;
        grid={nx,ny,nz,10,10,10,n::spatial_radius(order),{pml,pml},{pml,pml},{free_top?0u:pml,pml},order};
        steps=reference?3000:ordinary?320:1200;dt=reference?.00075:.0005;
        if(strong){steps=12000;dt=.00025;max_vp=6000;}
        auto model=n::make_homogeneous_model(grid,{3000,1500,2200});
        if(layered)for(std::size_t z=nz/2;z<nz;++z)for(std::size_t y=0;y<ny;++y)for(std::size_t x=0;x<nx;++x){
            const auto i=grid.physical_linear_index(x,y,z);model.vp_m_s[i]=strong?6000.f:3120.f;model.vs_m_s[i]=strong?3200.f:1560.f;model.density_kg_m3[i]=strong?2800.f:2244.f;}
        coefficients=n::prepare_elastic_coefficients(model);
        source_position={(nx-1)*5.0,(ny-1)*5.0,reference?750.:130.};
        source=n::prepare_moment_tensor_source_stencils(grid,n::prepare_moment_tensor_source(grid,source_position,0,
            {1e11,-.4e11,.8e11,.2e11,-.3e11,.1e11},{20,.06,1}));
        const std::size_t rx=reference?100:12,ry=reference?5:3;
        for(std::size_t y=0;y<ry;++y)for(std::size_t x=0;x<rx;++x)
            positions.push_back({10.+(nx-3)*10.*x/(rx-1),10.+(ny-3)*10.*y/(ry-1),reference?10.:80.});
        receivers=n::prepare_receiver_stencils(grid,n::prepare_receiver_set(grid,positions));
        profile=n::prepare_cpml_profile(grid,{dt,max_vp,20,1e-3,2,1,{true,true,true,true,!free_top,true}});
        if(free_top)surface=n::prepare_traction_free_surface(grid);
    }
    void metadata(const fs::path& directory)const{
        fs::create_directories(directory);std::ofstream out(directory/"parameters.json");out<<std::setprecision(17);
        out<<"{\"variant\":\""<<WAVE3D_EXPERIMENT_VARIANT<<"\",\"case\":\""<<name<<"\",\"physical\":["<<grid.nx<<','<<grid.ny<<','<<grid.nz
           <<"],\"allocated\":["<<grid.allocated_nx()<<','<<grid.allocated_ny()<<','<<grid.allocated_nz()<<"],\"spatial_order\":"<<grid.spatial_order<<",\"halo\":"<<grid.halo<<",\"pml\":[12,12,12,12,"<<(free_top?0:12)
           <<",12],\"free_top\":"<<(free_top?"true":"false")<<",\"ordinary\":"<<(ordinary?"true":"false")<<",\"layered\":"<<(layered?"true":"false")
           <<",\"steps\":"<<steps<<",\"dt_s\":"<<dt<<",\"spacing_m\":10,\"upper_material\":[3000,1500,2200],\"lower_material\":["
           <<(max_vp==6000?"6000,3200,2800":layered?"3120,1560,2244":"3000,1500,2200")<<"],\"interface_z_m\":"<<(grid.nz/2)*10
           <<",\"source_m\":["<<source_position.x_m<<','<<source_position.y_m<<','<<source_position.z_m
           <<"],\"moment_nm\":[1e11,-4e10,8e10,2e10,-3e10,1e10],\"wavelet\":[20,0.06,1],\"cpml\":["<<max_vp<<",20,0.001,2,1]"
           <<",\"ring_steps\":256,\"advance_batch\":64,\"preview\":false,\"render\":false,\"fast_math\":false,\"receiver_layout\":\"receiver-major; components separate\",\"receivers_m\":[";
        for(std::size_t i=0;i<positions.size();++i){if(i)out<<',';out<<'['<<positions[i].x_m<<','<<positions[i].y_m<<','<<positions[i].z_m<<']';}
        out<<"]}\n";require(bool(out),"Cannot write metadata");
    }
};
struct StageEvents {
    std::array<cudaEvent_t,4> events{};
    StageEvents(){for(auto& e:events)d::check(cudaEventCreate(&e),"create stage event");}
    ~StageEvents(){for(auto e:events)cudaEventDestroy(e);}
    void record(std::size_t i){d::check(cudaEventRecord(events[i],0),"record stage event");}
    double ms(std::size_t a,std::size_t b)const{float value=0;d::check(cudaEventElapsedTime(&value,events[a],events[b]),"stage elapsed");return value;}
};
struct State {
    const Fixture& f;
    d::DeviceElasticCoefficients coefficients;
    d::DeviceElasticWavefield wave;
    d::DeviceMomentTensorSource source;
    d::DeviceReceiverSet receivers;
    d::DeviceReceiverTraces traces;
    d::DeviceCpmlProfile profile;
    d::DeviceCpmlState cpml;
    std::optional<d::DeviceTractionFreeSurface> surface;
    explicit State(const Fixture& input):f(input),coefficients(f.coefficients),wave(f.grid),source(f.source),receivers(f.receivers),
        traces(f.positions.size(),f.steps,f.dt),profile(f.profile),cpml(f.profile){if(f.surface)surface.emplace(*f.surface);d::synchronize();}
    void step(std::size_t index,StageEvents* timing=nullptr){
        if(timing)timing->record(0);
        if(f.ordinary)d::update_elastic_stresses(wave,coefficients,f.dt);
        else d::update_elastic_stresses_cpml(wave,coefficients,profile,cpml);
        if(timing)timing->record(1);
        d::inject_moment_tensor_source(wave,source,index,f.dt);
        if(surface)d::apply_traction_free_stresses(wave,*surface);
        if(timing)timing->record(2);
        if(f.ordinary)d::update_elastic_velocities(wave,coefficients,f.dt);
        else d::update_elastic_velocities_cpml(wave,coefficients,profile,cpml);
        if(timing)timing->record(3);
        if(surface)d::apply_traction_free_velocities(wave,*surface);
        d::sample_receivers_after_velocity_step(wave,receivers,traces,index);
    }
    void snapshot(const fs::path& directory,std::size_t step_index){
        const auto target=directory/("step-"+std::to_string(step_index));fs::create_directories(target);
        const auto view=wave.const_view();
        const float* fields[]{view.vx_m_s.data(),view.vy_m_s.data(),view.vz_m_s.data(),view.sxx_pa.data(),view.syy_pa.data(),view.szz_pa.data(),view.sxy_pa.data(),view.sxz_pa.data(),view.syz_pa.data()};
        std::vector<float> buffer(f.grid.allocated_cell_count());
        for(std::size_t i=0;i<9;++i){d::check(cudaMemcpy(buffer.data(),fields[i],buffer.size()*4,cudaMemcpyDeviceToHost),"snapshot wave component");write_floats(target/(std::string(wave_names[i])+".f32"),buffer);}
        // Read each compact state in its existing layout, without introducing
        // a full-domain CPML allocation or changing any solver state.
        for(std::size_t i=0;i<18;++i){const auto memory=cpml.memory(i);buffer.resize(memory.layout.cells);
            if(!buffer.empty())d::check(cudaMemcpy(buffer.data(),memory.values,buffer.size()*4,cudaMemcpyDeviceToHost),"snapshot compact CPML");
            write_floats(target/("cpml-"+std::string(cpml_names[i])+".f32"),buffer);}
    }
};
void profile(const Fixture& f,const fs::path& directory){
    State state(f);for(std::size_t i=0;i<32;++i)state.step(i);d::synchronize();
    std::vector<std::unique_ptr<StageEvents>> timings;for(int i=0;i<128;++i)timings.push_back(std::make_unique<StageEvents>());
    const auto begin=Clock::now();
    for(std::size_t i=0;i<128;++i){state.step(i+32,timings[i].get());if((i+1)%64==0)d::synchronize();}
    const double wall=seconds(begin);double stress=0,velocity=0;
    for(const auto& t:timings){stress+=t->ms(0,1);velocity+=t->ms(2,3);}
    std::ofstream out(directory/"profile.json");out<<std::setprecision(17)<<"{\"warm_steps\":32,\"measured_steps\":128,\"stress_ms\":"<<stress/128
        <<",\"velocity_ms\":"<<velocity/128<<",\"wall_s\":"<<wall<<",\"scope\":\"CUDA events bracket kernels; host gaps possible; 64-step completion; no preview; ring boundaries excluded\"}\n";
    std::cout<<"PROFILE "<<WAVE3D_EXPERIMENT_VARIANT<<' '<<f.name<<" stress_ms="<<stress/128<<" velocity_ms="<<velocity/128<<std::endl;
}
void run(const Fixture& f,const fs::path& directory,bool snapshots){
    // Warm the same code/geometry in a disposable state. Measured propagation
    // then restarts at step zero and retains exactly the requested sample clock.
    {State warm(f);for(std::size_t i=0;i<32;++i)warm.step(i);d::synchronize();}
    const auto prepare=Clock::now();State state(f);const double prepare_s=seconds(prepare);
    const auto begin=Clock::now();double solve_s=0,snapshot_s=0;std::size_t cursor=0;
    const std::array<std::size_t,4> checkpoints=f.steps==3000?std::array<std::size_t,4>{256,1024,2048,3000}:
        std::array<std::size_t,4>{1,256,f.steps/2,f.steps};
    while(cursor<f.steps){auto next=std::min(cursor+64,f.steps);if(snapshots)for(auto point:checkpoints)if(point>cursor&&point<next)next=point;
        const auto segment=Clock::now();for(;cursor<next;++cursor)state.step(cursor);d::synchronize();solve_s+=seconds(segment);
        if(snapshots&&std::find(checkpoints.begin(),checkpoints.end(),cursor)!=checkpoints.end()){
            const auto copy=Clock::now();state.snapshot(directory,cursor);snapshot_s+=seconds(copy);}
        if(cursor%512==0||cursor==f.steps)std::cout<<"PROGRESS "<<WAVE3D_EXPERIMENT_VARIANT<<' '<<f.name<<' '<<cursor<<'/'<<f.steps<<std::endl;
    }
    const double propagation_wall_s=seconds(begin);
    std::array<std::uint64_t,3> hashes{};std::array<std::size_t,3> nonzero{};
    for(std::size_t c=0;c<3;++c){const auto& values=state.traces.host_component(c);hashes[c]=hash(values);
        for(float v:values)nonzero[c]+=v!=0;write_floats(directory/(std::string(wave_names[c])+"-traces.f32"),values);}
    std::ofstream out(directory/"run.json");out<<std::setprecision(17)<<"{\"variant\":\""<<WAVE3D_EXPERIMENT_VARIANT<<"\",\"case\":\""<<f.name
        <<"\",\"device_prepare_s\":"<<prepare_s<<",\"warm_steps\":32,\"steps\":"<<f.steps<<",\"solve_s\":"<<solve_s
        <<",\"snapshot_s\":"<<snapshot_s<<",\"propagation_wall_s\":"<<propagation_wall_s<<",\"snapshots\":"<<(snapshots?"true":"false")
        <<",\"scope\":\"zero-state full forward; numerical kernels, source, free surface, per-step receiver sampling, production 256-step ring archival, 64-step completion; excludes initialization and snapshot/file I/O\",\"hashes\":["
        <<hashes[0]<<','<<hashes[1]<<','<<hashes[2]<<"],\"nonzero\":["<<nonzero[0]<<','<<nonzero[1]<<','<<nonzero[2]<<"]}\n";
    std::cout<<"RUN "<<WAVE3D_EXPERIMENT_VARIANT<<' '<<f.name<<" solve_s="<<solve_s<<" snapshot_s="<<snapshot_s<<std::endl;
}
}
int main(int argc,char** argv){
    try{
        std::cout<<std::setprecision(17);std::string selected="",mode="run";fs::path directory;bool snapshots=false;int order=12;
        for(int i=1;i<argc;++i){const std::string a=argv[i];if(a=="--case"&&i+1<argc)selected=argv[++i];else if(a=="--out"&&i+1<argc)directory=argv[++i];
            else if(a=="--spatial-order"&&i+1<argc)order=std::stoi(argv[++i]);
            else if(a=="--profile")mode="profile";else if(a=="--snapshots")snapshots=true;else throw std::invalid_argument("Usage: --case CASE --out DIRECTORY [--profile|--snapshots] [--spatial-order 4|8|12]");}
        require(!selected.empty()&&!directory.empty(),"Explicit case and output directory required");
        require(!fs::exists(directory/(mode=="profile"?"profile.json":"run.json")),"Refusing to overwrite a completed experiment");
        d::check(cudaFree(nullptr),"initialize CUDA");cudaDeviceProp p{};int device=0,driver=0,runtime=0;
        d::check(cudaGetDevice(&device),"device");d::check(cudaGetDeviceProperties(&p,device),"properties");
        d::check(cudaDriverGetVersion(&driver),"driver");d::check(cudaRuntimeGetVersion(&runtime),"runtime");
        fs::create_directories(directory);std::ofstream env(directory/"environment.json");env<<"{\"gpu\":\""<<p.name<<"\",\"SMs\":"<<p.multiProcessorCount
            <<",\"compute\":["<<p.major<<','<<p.minor<<"],\"driver\":"<<driver<<",\"runtime\":"<<runtime<<",\"device_memory_bytes\":"<<p.totalGlobalMem<<"}\n";
        Fixture fixture(selected,order);fixture.metadata(directory);if(mode=="profile")profile(fixture,directory);else run(fixture,directory,snapshots);return 0;
    }catch(const std::exception& error){std::cerr<<"FP32 experiment failed: "<<error.what()<<std::endl;return 1;}
}
