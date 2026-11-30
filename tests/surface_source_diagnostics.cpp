#include "wave3d/cuda/free_surface.hpp"
#include "wave3d/cuda/cuda_error.hpp"
#include "wave3d/acquisition/moment_source_injector.hpp"
#include "wave3d/acquisition/receiver_sampler.hpp"
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>

namespace n=wave3d;namespace d=n::cuda;
void check(bool v,const char* s){if(!v)throw std::runtime_error(s);}
int main(int argc,char** argv){try{
    const n::Grid3D g{32,28,32,10,10,10,6,{12,12},{12,12},{0,12}};
    const auto surface=n::prepare_traction_free_surface(g);std::ofstream file;
    if(argc==2){file.open(std::filesystem::u8path(argv[1]));check(bool(file),"Cannot open diagnostic output");}
    std::ostream& out=file.is_open()?file:std::cout;out<<std::setprecision(17);
    const std::array<const char*,9> names{"vx","vy","vz","sxx","syy","szz","sxy","sxz","syz"};
    for(const auto location:{n::PhysicalPoint3D{155,135,0},n::PhysicalPoint3D{155.3,135.7,2.5},n::PhysicalPoint3D{155.3,135.7,20},n::PhysicalPoint3D{0,0,0}}){
        auto source=n::prepare_moment_tensor_source_stencils(g,n::prepare_moment_tensor_source(g,location,0,{1e9,1e9,1e9,1e9,1e9,1e9},{20,0,1}));
        n::ElasticWavefield before(g),after(g),gpu_after(g);
        n::inject_moment_tensor_source(before,source,0,.001);
        n::inject_moment_tensor_source(after,source,0,.001);n::apply_traction_free_stresses(after,surface);
        d::DeviceElasticWavefield device(g);d::DeviceMomentTensorSource ds(source);
        d::inject_moment_tensor_source(device,ds,0,.001);d::apply_traction_free_stresses(device,d::DeviceTractionFreeSurface(surface));
        d::synchronize();device.download(gpu_after);
        const std::array<const std::vector<float>*,9> b{&before.vx_m_s,&before.vy_m_s,&before.vz_m_s,&before.sxx_pa,&before.syy_pa,&before.szz_pa,&before.sxy_pa,&before.sxz_pa,&before.syz_pa};
        const std::array<const std::vector<float>*,9> a{&after.vx_m_s,&after.vy_m_s,&after.vz_m_s,&after.sxx_pa,&after.syy_pa,&after.szz_pa,&after.sxy_pa,&after.sxz_pa,&after.syz_pa};
        const std::array<const std::vector<float>*,9> ga{&gpu_after.vx_m_s,&gpu_after.vy_m_s,&gpu_after.vz_m_s,&gpu_after.sxx_pa,&gpu_after.syy_pa,&gpu_after.szz_pa,&gpu_after.sxy_pa,&gpu_after.sxz_pa,&gpu_after.syz_pa};
        for(std::size_t c=0;c<9;++c)check(std::memcmp(a[c]->data(),ga[c]->data(),a[c]->size()*4)==0,"CPU/GPU source/free-surface mismatch");
        out<<"{\"source_m\":["<<location.x_m<<','<<location.y_m<<','<<location.z_m<<"],\"origin\":["<<g.physical_origin_x()<<','<<g.physical_origin_y()<<','<<g.physical_origin_z()<<"],\"components\":[";
        const std::array<const n::TrilinearStencil*,6> st{&source.sxx,&source.syy,&source.szz,&source.sxy,&source.sxz,&source.syz};
        for(std::size_t c=0;c<6;++c){if(c)out<<',';out<<"{\"field\":\""<<names[c+3]<<"\",\"nodes\":[";
            for(std::size_t k=0;k<8;++k){const auto& node=st[c]->nodes[k];if(k)out<<',';out<<"{\"xyz\":["<<node.storage_index.x<<','<<node.storage_index.y<<','<<node.storage_index.z<<"],\"weight\":"<<node.weight<<",\"before_pa\":"<<(*b[c+3])[node.linear_index]<<",\"after_pa\":"<<(*a[c+3])[node.linear_index]<<'}';}
            out<<"]}";}
        out<<"],\"receiver_nodes\":[";
        const auto rs=n::prepare_receiver_stencils(g,n::prepare_receiver_set(g,{location}));
        const std::array<const n::TrilinearStencil*,3> vst{&rs.receivers[0].vx,&rs.receivers[0].vy,&rs.receivers[0].vz};
        for(std::size_t c=0;c<3;++c){if(c)out<<',';out<<"{\"component\":\""<<names[c]<<"\",\"nodes\":[";
            for(std::size_t k=0;k<8;++k){const auto& nd=vst[c]->nodes[k];if(k)out<<',';out<<"{\"xyz\":["<<nd.storage_index.x<<','<<nd.storage_index.y<<','<<nd.storage_index.z<<"],\"weight\":"<<nd.weight<<'}';}out<<"]}";}
        out<<"]}\n";
        if(location.z_m==0)for(const auto& nd:source.szz.nodes)if(nd.weight>0)check(after.szz_pa[nd.linear_index]==0,"Surface szz must be overwritten by current free boundary");
        if(location.z_m==20)for(const auto& nd:source.szz.nodes)if(nd.weight>0)check(after.szz_pa[nd.linear_index]==before.szz_pa[nd.linear_index],"Buried source was unexpectedly erased");
        // Surface velocity is not zero. Its vertical interpolant uses the
        // symmetric ghost at z=-dz/2 and physical sample at z=+dz/2.
        n::ElasticWavefield velocity(g);std::fill(velocity.vx_m_s.begin(),velocity.vx_m_s.end(),1.f);
        std::fill(velocity.vy_m_s.begin(),velocity.vy_m_s.end(),2.f);std::fill(velocity.vz_m_s.begin(),velocity.vz_m_s.end(),3.f);
        n::apply_traction_free_velocities(velocity,surface);
        const auto& r=rs.receivers[0];check(n::detail::interpolate_receiver_component(velocity.vx_m_s,r.vx)==1.f&&n::detail::interpolate_receiver_component(velocity.vy_m_s,r.vy)==2.f&&n::detail::interpolate_receiver_component(velocity.vz_m_s,r.vz)==3.f,"Surface sample lost nonzero velocity");
    }
    for(const auto invalid:{n::PhysicalPoint3D{-1,0,0},n::PhysicalPoint3D{0,0,-.001},n::PhysicalPoint3D{0,0,320}}){bool rejected=false;
        try{(void)n::prepare_receiver_set(g,{invalid});}catch(const std::exception&){rejected=true;}check(rejected,"Illegal receiver accepted");}
    std::cerr<<"Surface source diagnostics passed; zero/fractional/buried/side locations, invalid coordinates, CPU/GPU and nonzero surface velocity\n";return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
