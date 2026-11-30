// Headless RTM engineering baseline. Positive-time reversed-data extrapolation,
// not the discrete propagation adjoint. Uses the unchanged forward solver.
#include "wave3d/cuda/forward_session.hpp"
#include "wave3d/cuda/rtm.hpp"
#include "wave3d/cuda/cuda_error.hpp"
#include "../src/memory_plan.hpp"
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <memory>

namespace n=wave3d;namespace d=n::cuda;namespace fs=std::filesystem;
using Clock=std::chrono::steady_clock;using Traces=std::array<std::vector<float>,3>;using Images=std::array<std::vector<double>,5>;
void require(bool value,const char* text){if(!value)throw std::runtime_error(text);}
template<class T>void write_values(const fs::path& path,const std::vector<T>& values){require(!fs::exists(path),"RTM output already exists");std::ofstream out(path,std::ios::binary);out.write(reinterpret_cast<const char*>(values.data()),std::streamsize(values.size()*sizeof(T)));out.close();require(bool(out),"RTM output failed");}
struct Options {std::string name="tiny";fs::path output;int order=12,shots=1,interface_index=-1;std::size_t block=128;bool verify=false,no_reflector=false;};
struct Setup {
    n::Grid3D grid;n::ElasticCoefficients background,truth;n::CpmlProfile profile;n::PreparedReceiverSet receivers;std::size_t steps;double dt;int interface_index;std::size_t gpu_budget,disk_budget;
    Setup(const Options& o){const bool large=o.name=="reference",tiny=o.name=="tiny";require(large||tiny||o.name=="small","RTM case must be tiny, small or reference");
        const std::size_t nx=large?300:tiny?24:64,ny=large?50:tiny?12:16,nz=large?300:tiny?32:64;const auto r=n::spatial_radius(o.order);
        grid={nx,ny,nz,10,10,10,r,{12,12},{12,12},{12,12},o.order};steps=large?3000:tiny?512:1600;dt=large?.00075:.0005;interface_index=o.interface_index<0?int(nz/2):o.interface_index;
        require(interface_index>=8&&interface_index<int(nz)-4,"RTM interface outside supported physical interval");
        auto model=n::make_homogeneous_model(grid,{3000,1500,2200});background=n::prepare_elastic_coefficients(model);
        if(!o.no_reflector)for(std::size_t z=std::size_t(interface_index);z<nz;++z)for(std::size_t y=0;y<ny;++y)for(std::size_t x=0;x<nx;++x){const auto i=grid.physical_linear_index(x,y,z);model.vp_m_s[i]=4200;model.vs_m_s[i]=2300;model.density_kg_m3[i]=2500;}
        truth=n::prepare_elastic_coefficients(model);profile=n::prepare_cpml_profile(grid,{dt,4200,20,1e-3,2,1,{true,true,true,true,true,true}});
        const std::size_t rx=large?100:tiny?12:32,ry=large?5:tiny?2:4;std::vector<n::PhysicalPoint3D> positions;
        for(std::size_t y=0;y<ry;++y)for(std::size_t x=0;x<rx;++x)positions.push_back({10+(nx-3)*10.*x/(rx-1),10+(ny-3)*10.*y/(ry-1),large?10.:20.});receivers=n::prepare_receiver_stencils(grid,n::prepare_receiver_set(grid,positions));
        const auto plan=n::estimate_memory({int(nx),int(ny),int(nz),int(r),12,int(positions.size()),int(steps),false,false,o.order});const auto cells=grid.physical_cell_count();
        gpu_budget=2*(plan.total_device-plan.display_slice)+cells*76+positions.size()*steps*12;
        if(o.verify)gpu_budget+=plan.total_device-plan.display_slice+cells*56+positions.size()*steps*12;
        disk_budget=(steps/o.block+1)*(plan.wavefields+plan.cpml_compact+positions.size()*steps*12+4096)+o.block*cells*4+cells*5*8*(o.shots+1)+o.shots*positions.size()*steps*36+512ull*1024*1024;
        std::size_t available=0,total=0;d::check(cudaMemGetInfo(&available,&total),"RTM memory preflight");require(gpu_budget+512ull*1024*1024<=available,"RTM working arrays exceed VRAM with reserve");
        require(disk_budget<=32ull*1024*1024*1024&&fs::space(o.output).available>disk_budget+1024ull*1024*1024,"RTM scratch exceeds 32 GiB budget or free disk");
        if(o.verify)require(cells*steps*4<=256ull*1024*1024,"All-time scalar reference exceeds explicit 256 MiB host budget");
    }
    n::PreparedMomentTensorSource source(int shot,const Options& o)const{const auto width=(grid.nx-1)*10.;const double x=width*.5+(double(shot)-.5*(o.shots-1))*std::min(300.,width*.25);
        return n::prepare_moment_tensor_source_stencils(grid,n::prepare_moment_tensor_source(grid,{x,(grid.ny-1)*5.,o.name=="reference"?750.:30.},0,n::isotropic_explosion(1e10),{20,.06,1}));}
};
std::unique_ptr<d::CudaForwardSession> session(const Setup& s,const n::ElasticCoefficients& c,const n::PreparedMomentTensorSource& source){return std::make_unique<d::CudaForwardSession>(c,source,s.receivers,s.profile,std::nullopt,s.steps);}
void advance_all(d::CudaForwardSession& s){while(!s.finished()){(void)s.advance(64);if(s.completed_steps()%512==0||s.finished())std::cout<<"Truth forward "<<s.completed_steps()<<'/'<<s.total_steps()<<std::endl;}}
Images download(const d::DeviceRtmImages& images){Images output;for(int i=0;i<5;++i){output[i].resize(images.grid.physical_cell_count());images.fields[i].copy_to_host(output[i].data(),output[i].size());for(double value:output[i])require(std::isfinite(value),"Nonfinite RTM image");}return output;}
void save_images(const fs::path& directory,const Images& images){const char* names[]={"pp","ps-x","ps-y","ps-z","illumination"};for(int i=0;i<5;++i)write_values(directory/(std::string(names[i])+".f64"),images[i]);}
struct Reverse {
    d::DeviceElasticWavefield wave;d::DeviceElasticCoefficients coefficients;d::DeviceCpmlProfile profile;d::DeviceCpmlState cpml;d::DeviceReceiverSet receivers;d::DeviceRtmData data;d::DeviceModeAttributes modes;d::DeviceRtmImages images;
    Reverse(const Setup& s,const Traces& traces):wave(s.grid),coefficients(s.background),profile(s.profile),cpml(s.profile),receivers(s.receivers),data(traces,s.receivers.receivers.size(),s.steps),modes(s.grid),images(s.grid){}
    void inject_and_image(std::size_t time,const d::DeviceBuffer<float>& source,double dt){d::add_receiver_transpose(wave,receivers,data,time-1,-1);d::compute_mode_attributes(wave.const_view(),modes);d::accumulate_rtm_images(source,modes,images,dt);}
    void next(){d::update_elastic_stresses_cpml(wave,coefficients,profile,cpml);d::update_elastic_velocities_cpml(wave,coefficients,profile,cpml);}
};
Images shot(const Setup& s,const Options& o,int shot_number,const fs::path& directory){
    const auto source=s.source(shot_number,o);fs::create_directory(directory);const auto scratch=directory/"scratch";require(fs::create_directory(scratch),"RTM scratch directory collision");
    Traces truth,background;
    std::cout<<"RTM shot="<<shot_number+1<<" truth forward started"<<std::endl;
    {auto forward=session(s,s.truth,source);advance_all(*forward);truth=forward->take_receiver_traces();}
    const auto cells=s.grid.physical_cell_count();std::vector<float> scalar(cells);std::vector<std::vector<float>> all_time;
    if(o.verify)all_time.resize(s.steps);
    const auto context=[&](std::size_t steps){return d::CheckpointContext{std::uint64_t(shot_number+1),steps,"elastic-rtm-source-background-v1"};};
    const auto checkpoint=[&](std::size_t n){return scratch/("source-"+std::to_string(n)+".w3dc");};
    {auto forward=session(s,s.background,source);d::DeviceModeAttributes modes(s.grid);
        while(!forward->finished()){
            const auto remaining=o.block-forward->completed_steps()%o.block;(void)forward->advance(o.verify?1:std::min(remaining,forward->remaining_steps()));
            if(o.verify){d::compute_mode_attributes(forward->device_wavefield_view(),modes,true);modes.fields[0].copy_to_host(scalar.data(),cells);all_time[forward->completed_steps()-1]=scalar;}
            if(forward->completed_steps()%o.block==0&&!forward->finished())forward->save_checkpoint(checkpoint(forward->completed_steps()),context(forward->completed_steps()));
            if(forward->completed_steps()%512==0||forward->finished())std::cout<<"Background forward/checkpoints "<<forward->completed_steps()<<'/'<<s.steps<<std::endl;
        }background=forward->take_receiver_traces();}
    Traces residual;bool nonzero=false;const char* components[]={"vx","vy","vz"};
    for(int c=0;c<3;++c){residual[c].resize(truth[c].size());for(std::size_t i=0;i<truth[c].size();++i){residual[c][i]=float(double(truth[c][i])-background[c][i]);nonzero|=residual[c][i]!=0;}
        write_values(directory/(std::string("true-")+components[c]+".f32"),truth[c]);write_values(directory/(std::string("background-")+components[c]+".f32"),background[c]);write_values(directory/(std::string("residual-")+components[c]+".f32"),residual[c]);}
    require(o.no_reflector?!nonzero:nonzero,"RTM residual zero/nonzero control failed");
    Reverse reverse(s,residual);d::DeviceBuffer<float> source_p(cells);std::size_t end=s.steps,checked=0;
    while(end){const auto begin=((end-1)/o.block)*o.block;const auto file=scratch/"source-p-block.f32";
        {auto forward=session(s,s.background,source);if(begin)forward->restore_checkpoint(checkpoint(begin),context(begin));d::DeviceModeAttributes modes(s.grid);std::ofstream archive(file,std::ios::binary);require(bool(archive),"Cannot create bounded P-mode block");
            for(std::size_t time=begin+1;time<=end;++time){(void)forward->advance(1);d::compute_mode_attributes(forward->device_wavefield_view(),modes,true);modes.fields[0].copy_to_host(scalar.data(),cells);
                if(o.verify){require(std::memcmp(scalar.data(),all_time[time-1].data(),cells*4)==0,"Checkpoint P attribute differs from continuous source");++checked;}
                archive.write(reinterpret_cast<const char*>(scalar.data()),std::streamsize(cells*4));}
            archive.close();require(bool(archive)&&fs::file_size(file)==(end-begin)*cells*4,"P-mode block length/write failure");}
        {std::ifstream archive(file,std::ios::binary);for(std::size_t time=end;time>begin;--time){archive.seekg(std::streamoff((time-begin-1)*cells*4));archive.read(reinterpret_cast<char*>(scalar.data()),std::streamsize(cells*4));require(bool(archive),"Cannot read P-mode block");source_p.copy_from_host(scalar.data(),cells);reverse.inject_and_image(time,source_p,s.dt);reverse.next();}}
        d::synchronize();fs::remove(file);if(begin)fs::remove(checkpoint(begin));end=begin;std::cout<<"RTM shot="<<shot_number+1<<" remaining="<<end<<'/'<<s.steps<<std::endl;
    }
    auto output=download(reverse.images);
    if(o.verify){Reverse direct(s,residual);for(std::size_t time=s.steps;time>0;--time){source_p.copy_from_host(all_time[time-1].data(),cells);direct.inject_and_image(time,source_p,s.dt);direct.next();}d::synchronize();const auto expected=download(direct.images);
        for(int c=0;c<5;++c)require(std::memcmp(output[c].data(),expected[c].data(),cells*8)==0,"Checkpoint RTM image differs from all-time scalar reference");require(checked==s.steps,"Missing source time in checkpoint verification");}
    if(o.no_reflector)for(int c=0;c<4;++c)for(double value:output[c])require(value==0,"Homogeneous residual generated a false image");
    save_images(directory,output);require(fs::is_empty(scratch),"RTM scratch files leaked");fs::remove(scratch);
    std::ofstream info(directory/"source.json");info<<std::setprecision(17)<<"{\"shot\":"<<shot_number+1<<",\"source_m\":["<<source.source.physical_location.x_m<<','<<source.source.physical_location.y_m<<','<<source.source.physical_location.z_m<<"],\"checkpoint_scalar_bitwise\":"<<(o.verify?"true":"null")<<",\"all_time_images_bitwise\":"<<(o.verify?"true":"null")<<"}\n";
    return output;
}
int main(int argc,char** argv){try{Options o;for(int i=1;i<argc;++i){const std::string arg=argv[i];if(arg=="--case"&&i+1<argc)o.name=argv[++i];else if(arg=="--out"&&i+1<argc)o.output=fs::u8path(argv[++i]);else if(arg=="--shots"&&i+1<argc)o.shots=std::stoi(argv[++i]);else if(arg=="--checkpoint-steps"&&i+1<argc)o.block=std::stoull(argv[++i]);else if(arg=="--order"&&i+1<argc)o.order=std::stoi(argv[++i]);else if(arg=="--interface-index"&&i+1<argc)o.interface_index=std::stoi(argv[++i]);else if(arg=="--verify-all-time")o.verify=true;else if(arg=="--no-reflector")o.no_reflector=true;else throw std::invalid_argument("Unknown RTM option");}
    require(!o.output.empty()&&o.shots>=1&&o.shots<=3&&o.block>=1&&o.block<=256,"Explicit RTM output, 1..3 shots and checkpoint interval 1..256 required");require(!fs::exists(o.output),"Refusing to overwrite RTM output directory");fs::create_directories(o.output);
    const auto begin=Clock::now();d::check(cudaFree(nullptr),"initialize RTM CUDA");Setup s(o);Images stack;for(auto& image:stack)image.assign(s.grid.physical_cell_count(),0);
    for(int index=0;index<o.shots;++index){const auto images=shot(s,o,index,o.output/("shot-"+std::to_string(index+1)));for(int c=0;c<5;++c)for(std::size_t i=0;i<images[c].size();++i)stack[c][i]+=images[c][i];}save_images(o.output,stack);
    cudaDeviceProp device{};int id=0;d::check(cudaGetDevice(&id),"RTM device");d::check(cudaGetDeviceProperties(&device,id),"RTM device properties");
    std::ofstream metadata(o.output/"parameters.json");metadata<<std::setprecision(17)<<"{\"case\":\""<<o.name<<"\",\"gpu\":\""<<device.name<<"\",\"propagation_precision\":"<<d::CudaForwardSession::propagation_precision_id()<<",\"physical\":["<<s.grid.nx<<','<<s.grid.ny<<','<<s.grid.nz<<"],\"allocated\":["<<s.grid.allocated_nx()<<','<<s.grid.allocated_ny()<<','<<s.grid.allocated_nz()<<"],\"spatial_order\":"<<o.order<<",\"halo\":"<<s.grid.halo<<",\"pml\":12,\"free_top\":false,\"spacing_m\":10,\"dt_s\":"<<s.dt<<",\"steps\":"<<s.steps<<",\"shots\":"<<o.shots<<",\"interface_index\":"<<s.interface_index<<",\"no_reflector\":"<<(o.no_reflector?"true":"false")<<",\"upper_material\":[3000,1500,2200],\"lower_material\":[4200,2300,2500],\"wavelet\":[20,0.06,1],\"isotropic_moment_nm\":1e10,\"cpml\":[4200,20,0.001,2,1],\"checkpoint_steps\":"<<o.block<<",\"gpu_working_estimate_bytes\":"<<s.gpu_budget<<",\"disk_scratch_estimate_bytes\":"<<s.disk_budget<<",\"receivers\":"<<s.receivers.receivers.size()<<",\"receiver_positions_m\":[";
    for(std::size_t i=0;i<s.receivers.receivers.size();++i){if(i)metadata<<',';const auto& p=s.receivers.receivers[i].receiver.physical_location;metadata<<'['<<p.x_m<<','<<p.y_m<<','<<p.z_m<<']';}
    metadata<<"],\"end_to_end_wall_s\":"<<std::chrono::duration<double>(Clock::now()-begin).count()<<",\"time_order\":2,\"render\":false,\"fast_math\":false,\"propagation_adjoint\":false,\"mode_units\":\"1/s\",\"image_units\":\"1/s\",\"ps_is_signed_vector\":true,\"all_time_verified\":"<<(o.verify?"true":"false")<<"}\n";metadata.close();require(bool(metadata),"RTM metadata write failed");return 0;
}catch(const std::exception& e){std::cerr<<"RTM experiment failed: "<<e.what()<<'\n';return 1;}}
