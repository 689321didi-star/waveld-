#include "wave3d/cuda/surface_traction.hpp"
#include "wave3d/cuda/forward_session.hpp"
#include "wave3d/cuda/cuda_error.hpp"
#include "wave3d/model/physical_model.hpp"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iomanip>

namespace n=wave3d;namespace d=n::cuda;namespace fs=std::filesystem;
int selected_order=12;
void require(bool ok,const char* message){if(!ok)throw std::runtime_error(message);}
struct Nine {float* f[9];};
__global__ void plane_periodic(Nine fields,std::size_t nx,std::size_t ny,std::size_t cells,std::size_t cx,std::size_t cy){
    for(std::size_t i=std::size_t(blockIdx.x)*blockDim.x+threadIdx.x;i<cells;i+=std::size_t(blockDim.x)*gridDim.x){
        const auto centre=cx+nx*cy+(i/(nx*ny))*(nx*ny);
        if(i!=centre)for(int c=0;c<9;++c)fields.f[c][i]=fields.f[c][centre];
    }
}
void repeat_plane(d::DeviceElasticWavefield& wave){const auto v=wave.const_view();Nine fields{{const_cast<float*>(v.vx_m_s.data()),const_cast<float*>(v.vy_m_s.data()),const_cast<float*>(v.vz_m_s.data()),
    const_cast<float*>(v.sxx_pa.data()),const_cast<float*>(v.syy_pa.data()),const_cast<float*>(v.szz_pa.data()),const_cast<float*>(v.sxy_pa.data()),const_cast<float*>(v.sxz_pa.data()),const_cast<float*>(v.syz_pa.data())}};
    const auto& g=v.grid;plane_periodic<<<unsigned((g.allocated_cell_count()+255)/256),256>>>(fields,g.allocated_nx(),g.allocated_ny(),g.allocated_cell_count(),g.physical_origin_x()+g.nx/2,g.physical_origin_y()+g.ny/2);
    d::check_last_launch("test-only periodic plane extension");}
struct Result {double relative=0;std::vector<float> vx,vy,vz;double dt=0;};
Result run(double h,bool plane,double amplitude,const fs::path& output){
    const std::size_t nh=plane?12:std::size_t(400/h)+1,nz=std::size_t((plane?600:400)/h)+1;
    const std::size_t pml=12;
    const n::Grid3D grid{nh,nh,nz,float(h),float(h),float(h),n::spatial_radius(selected_order),{plane?0u:pml,plane?0u:pml},{plane?0u:pml,plane?0u:pml},{0,pml},selected_order};
    const auto model=n::make_homogeneous_model(grid,{3000,1500,2200});const auto coefficients=n::prepare_elastic_coefficients(model);
    const double dt=h*.15/3000;const auto steps=std::size_t(std::ceil(.2/dt));
    n::SurfaceTraction specification{{plane?(nh-1)*h*.5:200,plane?(nh-1)*h*.5:200,0},plane?(nh-1)*h:60,plane?(nh-1)*h:60,amplitude,20,.08};
    const auto load=n::prepare_surface_traction(grid,specification);d::DeviceSurfaceTraction dl(load);
    const auto profile=n::prepare_cpml_profile(grid,{dt,3000,20,1e-3,2,1,{!plane,!plane,!plane,!plane,false,true}});
    d::DeviceCpmlProfile dp(profile);d::DeviceCpmlState cp(profile);d::DeviceElasticCoefficients dc(coefficients);d::DeviceElasticWavefield wave(grid);
    const auto surface=n::prepare_traction_free_surface(grid);d::DeviceTractionFreeSurface ds(surface);
    const n::PhysicalPoint3D receiver{plane?(nh-1)*h*.5:260,plane?(nh-1)*h*.5:200,plane?100.:0.};
    const auto rec=n::prepare_receiver_stencils(grid,n::prepare_receiver_set(grid,{receiver}));d::DeviceReceiverSet dr(rec);d::DeviceReceiverTraces traces(1,steps,dt);
    for(std::size_t step=0;step<steps;++step){
        d::update_elastic_stresses_cpml(wave,dc,dp,cp);
        d::apply_surface_traction_stresses(wave,ds,dl,(double(step)+.5)*dt);
        if(plane)repeat_plane(wave);
        d::update_elastic_velocities_cpml(wave,dc,dp,cp);
        d::apply_traction_free_velocities(wave,ds);
        if(plane)repeat_plane(wave);
        d::sample_receivers_after_velocity_step(wave,dr,traces,step);
        if((step+1)%64==0)d::synchronize();
    }
    d::synchronize();Result result;result.dt=dt;result.vx.resize(steps);result.vy.resize(steps);result.vz.resize(steps);traces.download(result.vx,result.vy,result.vz);
    if(!plane&&h==20){
        d::CudaForwardSession session(coefficients,load,rec,profile,surface,steps);
        while(!session.finished())(void)session.advance(64);
        const std::array<const std::vector<float>*,3> expected{&result.vx,&result.vy,&result.vz};
        for(std::size_t c=0;c<3;++c)require(std::memcmp(session.receiver_history(c).data(),expected[c]->data(),steps*sizeof(float))==0,"Loaded session changed original sample bits");
        n::ElasticWavefield a(grid),b(grid);wave.download(a);session.download_wavefield(b);
        const std::array<const std::vector<float>*,9> aa{&a.vx_m_s,&a.vy_m_s,&a.vz_m_s,&a.sxx_pa,&a.syy_pa,&a.szz_pa,&a.sxy_pa,&a.sxz_pa,&a.syz_pa};
        const std::array<const std::vector<float>*,9> bb{&b.vx_m_s,&b.vy_m_s,&b.vz_m_s,&b.sxx_pa,&b.syy_pa,&b.szz_pa,&b.sxy_pa,&b.sxz_pa,&b.syz_pa};
        for(std::size_t c=0;c<9;++c)require(std::memcmp(aa[c]->data(),bb[c]->data(),aa[c]->size()*4)==0,"Loaded session changed allocated field bits");
        n::CpmlState ca(grid),cb(grid);cp.download(ca);session.download_cpml_state(cb);
        for(std::size_t c=0;c<18;++c)require(std::memcmp(ca.fields[c].data(),cb.fields[c].data(),ca.fields[c].size()*4)==0,"Loaded session changed CPML bits");
    }
    double error=0,denom=0;std::ofstream csv;if(!output.empty()){csv.open(output);csv<<std::setprecision(17)<<"time_s,vx_m_s,vy_m_s,vz_m_s,plane_exact_vz_m_s\n";}
    for(std::size_t i=0;i<steps;++i){const auto time=(i+1)*dt;const double expected=time>=100./3000?amplitude*n::surface_pulse_value(specification,time-100./3000)/(2200.*3000):0;
        if(time>=.055&&time<=.18){error+=std::pow(double(result.vz[i])-expected,2);denom+=expected*expected;}
        require(std::isfinite(result.vz[i])&&std::isfinite(result.vx[i])&&std::isfinite(result.vy[i]),"Nonfinite surface response");
        if(csv)csv<<time<<','<<result.vx[i]<<','<<result.vy[i]<<','<<result.vz[i]<<','<<(plane?expected:0)<<'\n';}
    result.relative=plane&&denom?std::sqrt(error/denom):0;
    std::cout<<"{\"plane\":"<<(plane?"true":"false")<<",\"h_m\":"<<h<<",\"dt_s\":"<<dt<<",\"steps\":"<<steps<<",\"force_z_n\":"<<load.integrated_force_z_n<<",\"relative_plane_l2\":";
    if(plane)std::cout<<result.relative;else std::cout<<"null";std::cout<<"}\n";
    return result;
}
void boundary_tests(){
    const n::Grid3D g{32,28,32,10,10,10,n::spatial_radius(selected_order),{12,12},{12,12},{0,12},selected_order};
    const n::SurfaceTraction s{{155.3,135.2,0},43.1,37.7,1234,20,.06};const auto p=n::prepare_surface_traction(g,s);
    require(std::abs(p.integrated_force_z_n-1234*43.1*37.7)<.1,"Surface force quadrature failed");
    for(double force:{0.,-1200.,2400.}){const auto q=n::prepare_surface_force(g,s,force);require(std::abs(q.integrated_force_z_n-force)<1e-3,"Force/Pa conversion failed");}
    d::DeviceElasticWavefield wave(g);n::ElasticWavefield host(g);std::fill(host.szz_pa.begin(),host.szz_pa.end(),7.f);wave.upload(host);
    d::DeviceSurfaceTraction device(p);d::DeviceTractionFreeSurface surface(n::prepare_traction_free_surface(g));
    d::apply_surface_traction_stresses(wave,surface,device,.06);d::synchronize();wave.download(host);
    const auto plane=g.allocated_nx()*g.allocated_ny(),z=g.physical_origin_z();
    for(std::size_t i=0;i<plane;++i){require(host.szz_pa[i+plane*z]==-p.peak_traction_z_pa[i],"Contact/noncontact traction condition failed");
        for(std::size_t k=1;k<=g.radius();++k)require(host.szz_pa[i+plane*(z-k)]==float(-2.*p.peak_traction_z_pa[i]-7.),"Loaded normal ghost image failed");}
    bool rejected=false;try{auto bad=s;bad.centre_m.z_m=1;(void)n::prepare_surface_traction(g,bad);}catch(const std::exception&){rejected=true;}require(rejected,"Buried load accepted as surface traction");
}
int main(int argc,char** argv){try{std::cout<<std::setprecision(17);
    int first=1;if(argc>2&&std::string(argv[1])=="--order"){selected_order=std::stoi(argv[2]);(void)n::spatial_radius(selected_order);first=3;}
    if(argc==first+1&&std::string(argv[first])=="--session-check"){boundary_tests();(void)run(20,false,1e5,{});return 0;}
    fs::path directory;if(argc>first){directory=fs::u8path(argv[first]);fs::create_directories(directory);}boundary_tests();
    std::array<Result,3> results;int i=0;for(double h:{20.,10.,5.})results[i++]=run(h,true,1e5,directory.empty()?fs::path{}:directory/("plane-"+std::to_string(int(h))+".csv"));
    // Analytic refinement, in addition to exact force/traction and linearity.
    // This explicitly tests the loaded boundary; it does not claim order 12
    // convergence for a nonhomogeneous surface condition.
    require(results[1].relative<results[0].relative/2&&results[2].relative<results[1].relative/2,"Loaded boundary failed analytic mesh convergence");
    const auto negative=run(10,true,-2e5,{}),zero=run(10,true,0,{});
    for(std::size_t k=0;k<negative.vz.size();++k){require(negative.vz[k]==-2.f*results[1].vz[k],"Linear force scaling/sign failed");require(zero.vz[k]==0&&zero.vx[k]==0&&zero.vy[k]==0,"Zero traction generated a wave");}
    if(argc>first+1&&std::string(argv[first+1])=="--patch"){
        (void)run(2.5,true,1e5,directory/"plane-2.5.csv");
        for(double h:{20.,10.,5.,2.5})(void)run(h,false,1e5,directory/(h==2.5?"patch-2.5.csv":"patch-"+std::to_string(int(h))+".csv"));
    }
    return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
