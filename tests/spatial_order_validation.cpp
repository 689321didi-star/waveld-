#include "wave3d/cuda/forward_session.hpp"
#include "wave3d/physics/cpu_elastic_update.hpp"
#include "wave3d/numerics/elastic_validation.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <iostream>

namespace n=wave3d;namespace d=wave3d::cuda;
void check(bool v,const char* text){if(!v)throw std::runtime_error(text);}
auto fields(n::ElasticWavefield& w){return std::array<std::vector<float>*,9>{&w.vx_m_s,&w.vy_m_s,&w.vz_m_s,&w.sxx_pa,&w.syy_pa,&w.szz_pa,&w.sxy_pa,&w.sxz_pa,&w.syz_pa};}
void derivatives(int order){
    const auto coefficients=n::spatial_coefficients(order);const auto radius=n::spatial_radius(order);
    for(int power=1;power<order;power+=2){long double sum=0,scale=0;for(std::size_t k=0;k<radius;++k){const auto term=2*static_cast<long double>(coefficients[k])*std::pow(static_cast<long double>(k)+.5L,power);sum+=term;scale+=std::abs(term);}
        check(std::abs(sum-(power==1?1.L:0.L))<1e-14L*std::max(1.L,scale),"Incorrect staggered polynomial moment");}
    double previous=0;
    for(double h:{1.,.75,.5}){
        n::Grid3D g{16,2,2,float(h),1,1,radius,{}, {},{},order};std::vector<double> values(g.allocated_cell_count());
        for(std::size_t z=0;z<g.allocated_nz();++z)for(std::size_t y=0;y<g.allocated_ny();++y)for(std::size_t x=0;x<g.allocated_nx();++x)values[g.linear_index(x,y,z)]=std::sin(.9*(double(x)-8)*h);
        double error=0;for(const auto mapping:{n::StaggeredDerivativeMapping::IntegerToHalf,n::StaggeredDerivativeMapping::HalfToInteger}){
            const auto value=n::cpu_staggered_derivative_at(values,g,{8,radius,radius},n::DerivativeAxis::X,mapping);
            const auto exact=.9*std::cos(.9*(mapping==n::StaggeredDerivativeMapping::IntegerToHalf?.5:-.5)*h);error=std::max(error,std::abs(value-exact));}
        std::cout<<"derivative order="<<order<<" h="<<h<<" max_error="<<error<<'\n';
        if(previous)check(error<previous*std::pow(h/(h==.75?1.:.75),order-1),"Smooth derivative did not show expected convergence");previous=error;
    }
}
void cpu_gpu(int order){
    const auto radius=n::spatial_radius(order);const n::Grid3D g{8,7,8,10,10,10,radius,{2,2},{2,2},{2,2},order};
    const auto coefficients=n::prepare_elastic_coefficients(n::make_homogeneous_model(g,{3000,1500,2200}));
    n::ElasticWavefield expected(g),actual(g);auto arrays=fields(expected);
    for(int component=0;component<9;++component)for(std::size_t i=0;i<arrays[component]->size();++i)(*arrays[component])[i]=float(std::sin(.13*i+.4*component)*(component<3?1e-4:100));
    d::DeviceElasticWavefield gpu(g);d::DeviceElasticCoefficients dc(coefficients);gpu.upload(expected);
    n::cpu_update_elastic_stresses(expected,coefficients,.00025);n::cpu_update_elastic_velocities(expected,coefficients,.00025);
    d::update_elastic_stresses(gpu,dc,.00025);d::update_elastic_velocities(gpu,dc,.00025);d::synchronize();gpu.download(actual);
    const auto aa=fields(expected),bb=fields(actual);for(int component=0;component<9;++component){double error=0,peak=0;for(std::size_t i=0;i<aa[component]->size();++i){error=std::max(error,std::abs(double((*aa[component])[i])-(*bb[component])[i]));peak=std::max(peak,std::abs(double((*aa[component])[i])));}
        check(error<=1e-5*peak,"CUDA ordinary propagation differs from independent CPU update");}
}
void propagation(int order,bool heterogeneous,bool free_top,bool traction){
    const auto radius=n::spatial_radius(order);const n::Grid3D g{24,20,24,10,10,10,radius,{6,6},{6,6},{free_top?0u:6u,6},order};
    auto model=n::make_homogeneous_model(g,{3000,1500,2200});
    if(heterogeneous)for(std::size_t z=12;z<g.nz;++z)for(std::size_t y=0;y<g.ny;++y)for(std::size_t x=0;x<g.nx;++x){const auto i=x+g.nx*(y+g.ny*z);model.vp_m_s[i]=4200;model.vs_m_s[i]=2300;model.density_kg_m3[i]=2500;}
    const auto coefficients=n::prepare_elastic_coefficients(model);const double dt=.00025;constexpr std::size_t steps=640;
    const auto profile=n::prepare_cpml_profile(g,{dt,4200,20,1e-3,2,1,{true,true,true,true,!free_top,true}});
    std::optional<n::TractionFreeSurface> surface;if(free_top)surface=n::prepare_traction_free_surface(g);
    const auto receivers=n::prepare_receiver_stencils(g,n::prepare_receiver_set(g,{{115,95,free_top?0.:50.},{125,95,50}}));
    std::unique_ptr<d::CudaForwardSession> session;
    if(traction){const auto load=n::prepare_surface_traction(g,{{115.3,95.2,0},40,30,1e4,20,.025});session=std::make_unique<d::CudaForwardSession>(coefficients,load,receivers,profile,surface,steps);}
    else{const auto source=n::prepare_moment_tensor_source_stencils(g,n::prepare_moment_tensor_source(g,{115.3,95.2,50},0,n::isotropic_explosion(1e9),{20,.025,1}));session=std::make_unique<d::CudaForwardSession>(coefficients,source,receivers,profile,surface,steps);}
    const auto begin=std::chrono::steady_clock::now();while(!session->finished())(void)session->advance(64);session->refresh_receiver_preview();
    const auto wall=std::chrono::duration<double>(std::chrono::steady_clock::now()-begin).count();
    bool nonzero=false;double energy=0;for(int component=0;component<3;++component)for(float value:session->receiver_history(component)){check(std::isfinite(value),"Nonfinite propagation record");energy+=double(value)*value;nonzero|=value!=0;}
    check(nonzero&&energy>0,"All-zero order propagation fixture");n::CpmlState cp(g);session->download_cpml_state(cp);bool cp_nonzero=false;
    for(const auto& component:cp.fields)for(float value:component){check(std::isfinite(value),"Nonfinite CPML state");cp_nonzero|=value!=0;}check(cp_nonzero,"Order case never reached CPML");
    std::cout<<"propagation order="<<order<<" heterogeneous="<<heterogeneous<<" free_top="<<free_top<<" traction="<<traction<<" allocated="<<g.allocated_nx()<<'x'<<g.allocated_ny()<<'x'<<g.allocated_nz()<<" steps="<<steps<<" dt="<<dt<<" wall_s="<<wall<<" record_energy="<<energy<<'\n';
}
int main(){try{for(int order:{4,8,12}){derivatives(order);cpu_gpu(order);for(bool heterogeneous:{false,true})for(bool top:{false,true}){propagation(order,heterogeneous,top,false);if(top)propagation(order,heterogeneous,true,true);}}
    return 0;}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
