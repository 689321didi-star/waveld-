#include "wave3d/cuda/rtm.hpp"
#include "wave3d/cuda/cuda_error.hpp"
#include <cmath>
#include <iostream>

namespace n=wave3d;namespace d=n::cuda;
void require(bool value,const char* message){if(!value)throw std::runtime_error(message);}
void modes(int order){
    const n::Grid3D g{16,12,16,5,5,5,n::spatial_radius(order),{},{},{},order};const double norm=std::sqrt(14.),k=2*std::acos(-1.)/200;
    const std::array<double,3> direction{1/norm,2/norm,3/norm};
    for(int kind=0;kind<3;++kind){n::ElasticWavefield host(g);const std::array<double,3> polarization=kind==0?direction:kind==1?std::array<double,3>{2/std::sqrt(5.),-1/std::sqrt(5.),0}:std::array<double,3>{0,0,1};
        const std::array<std::vector<float>*,3> v{&host.vx_m_s,&host.vy_m_s,&host.vz_m_s};
        for(std::size_t z=0;z<g.allocated_nz();++z)for(std::size_t y=0;y<g.allocated_ny();++y)for(std::size_t x=0;x<g.allocated_nx();++x)for(int c=0;c<3;++c){
            const double position[3]={(double(x)-g.physical_origin_x()+(c==0?.5:0))*5,(double(y)-g.physical_origin_y()+(c==1?.5:0))*5,(double(z)-g.physical_origin_z()+(c==2?.5:0))*5};
            const double phase=kind==2?k*position[2]:k*(direction[0]*position[0]+direction[1]*position[1]+direction[2]*position[2]);(*v[c])[g.linear_index(x,y,z)]=float(polarization[c]*std::sin(phase+.4));}
        d::DeviceElasticWavefield wave(g);wave.upload(host);d::DeviceModeAttributes attributes(g);d::compute_mode_attributes(wave.const_view(),attributes);d::synchronize();
        std::array<std::vector<float>,4> fields;for(int c=0;c<4;++c){fields[c].resize(g.physical_cell_count());attributes.fields[c].copy_to_host(fields[c].data(),fields[c].size());}
        double p2=0,s2=0;for(std::size_t i=0;i<fields[0].size();++i){p2+=double(fields[0][i])*fields[0][i];for(int c=1;c<4;++c)s2+=double(fields[c][i])*fields[c][i];}
        // Independent continuum amplitudes/signs, including the known
        // four-edge interpolation response of the collocated curl.
        const auto axis=kind==2?std::array<double,3>{0,0,1}:direction;double dot=0;for(int c=0;c<3;++c)dot+=axis[c]*polarization[c];
        std::array<double,3> cross{};for(int c=0;c<3;++c)cross[c]=axis[(c+1)%3]*polarization[(c+2)%3]-axis[(c+2)%3]*polarization[(c+1)%3];
        double error=0;for(std::size_t z=0;z<g.nz;++z)for(std::size_t y=0;y<g.ny;++y)for(std::size_t x=0;x<g.nx;++x){const auto i=g.physical_linear_index(x,y,z);const double phase=k*5*(axis[0]*x+axis[1]*y+axis[2]*z)+.4;
            error=std::max(error,std::abs(double(fields[0][i])-k*dot*std::cos(phase)));
            for(int c=0;c<3;++c){const double expected=k*cross[c]*std::cos(phase)*std::cos(.5*k*5*axis[(c+1)%3])*std::cos(.5*k*5*axis[(c+2)%3]);error=std::max(error,std::abs(double(fields[c+1][i])-expected));}}
        require(error<k*1e-4,"P/S mode amplitude, units or polarity differs from analytic plane wave");
        if(kind==0)require(s2<1e-8*p2,"Pure P leaked significant curl");if(kind==1)require(p2<1e-8*s2,"Pure S leaked significant divergence");if(kind==2)require(s2==0&&p2>0,"Normal-incidence P did not give exactly zero S");
        std::cout<<"modes order="<<order<<" kind="<<kind<<" div_energy="<<p2<<" curl_energy="<<s2<<'\n';
    }
}
void correlation(){
    const n::Grid3D g{2,2,2,10,10,10,6,{},{},{}};d::DeviceBuffer<float> source(g.physical_cell_count());std::vector<float> p(source.size(),2.f);source.copy_from_host(p.data(),p.size());d::DeviceModeAttributes modes(g);d::DeviceRtmImages images(g);
    for(int c=0;c<4;++c){std::vector<float> values(p.size(),float(c+1));modes.fields[c].copy_from_host(values.data(),values.size());}d::accumulate_rtm_images(source,modes,images,.001);d::synchronize();
    for(int c=0;c<5;++c){std::vector<double> values(p.size());images.fields[c].copy_to_host(values.data(),values.size());const double expected=c<4?-.001*2*(c+1):.001*4;for(double value:values)require(std::abs(value-expected)<1e-14,"RTM dt/velocity-reversal sign or correlation amplitude mismatch");}
}
void transpose(){
    const n::Grid3D g{12,10,12,5,5,5,6,{2,2},{2,2},{2,2}};const auto receivers=n::prepare_receiver_stencils(g,n::prepare_receiver_set(g,{{12.3,23.4,15.6},{27.1,10.4,8.9},{12.7,23.1,15.2}}));
    n::ElasticWavefield host(g);for(std::size_t i=0;i<g.allocated_cell_count();++i){host.vx_m_s[i]=float(std::sin(i*.31));host.vy_m_s[i]=float(std::cos(i*.13));host.vz_m_s[i]=float(std::sin(i*.19+.7));}
    d::DeviceElasticWavefield wave(g),back(g);wave.upload(host);d::DeviceReceiverSet dr(receivers);d::DeviceReceiverTraces sampled(3,1,.001);d::sample_receivers_after_velocity_step(wave,dr,sampled,0);d::synchronize();
    const std::array<std::vector<float>,3> input{std::vector<float>{.3f,-.7f,.2f},std::vector<float>{-.9f,.5f,.1f},std::vector<float>{.6f,.4f,-.8f}};d::DeviceRtmData data(input,3,1);d::add_receiver_transpose(back,dr,data,0);d::synchronize();n::ElasticWavefield result(g);back.download(result);
    double lhs=0,rhs=0;for(int c=0;c<3;++c)for(int r=0;r<3;++r)lhs+=double(sampled.host_component(c)[r])*input[c][r];
    const std::array<const std::vector<float>*,3> a{&host.vx_m_s,&host.vy_m_s,&host.vz_m_s},b{&result.vx_m_s,&result.vy_m_s,&result.vz_m_s};for(int c=0;c<3;++c)for(std::size_t i=0;i<a[c]->size();++i)rhs+=double((*a[c])[i])*(*b[c])[i];
    const auto relative=std::abs(lhs-rhs)/std::max({std::abs(lhs),std::abs(rhs),1e-12});require(relative<1e-6,"Sampler/transpose dot-product mismatch");std::cout<<"sampler_transpose_relative="<<relative<<" (not propagation adjoint)\n";
}
int main(){try{transpose();correlation();for(int order:{4,8,12})modes(order);return 0;}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
