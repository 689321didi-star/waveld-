#pragma once
#ifdef WAVE3D_ENABLE_CUDA
#include "cuda_interop.hpp"
#include "graphics/scalar_target.hpp"
#include "wave3d/cuda/elastic_propagator.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <memory>
#include <stdexcept>
#include <vector>

namespace workbench::cpml_volume_validation_detail {
inline void require(bool condition,const char* message){if(!condition)throw std::runtime_error(message);}
template<class Action>void rejects(Action action){
    bool rejected=false;try{action();}catch(const std::exception&){rejected=true;}
    require(rejected,"Invalid CPML volume request was accepted");
}
inline bool same(float actual,float expected){return std::memcmp(&actual,&expected,sizeof(float))==0;}
inline std::array<std::vector<float>*,9> fields(wave3d::ElasticWavefield& field){
    return{&field.vx_m_s,&field.vy_m_s,&field.vz_m_s,&field.sxx_pa,&field.syy_pa,&field.szz_pa,
        &field.sxy_pa,&field.sxz_pa,&field.syz_pa};
}
inline wave3d::Grid3D grid(bool free_top){return{7,5,9,8,9,10,2,{2,3},{1,2},{free_top?0u:3u,2}};}
inline wave3d::VolumeLayout domain_shape(const wave3d::Grid3D& grid){
    return{grid.nx+grid.x_boundary.lower_absorbing+grid.x_boundary.upper_absorbing,
        grid.ny+grid.y_boundary.lower_absorbing+grid.y_boundary.upper_absorbing,
        grid.nz+grid.z_boundary.lower_absorbing+grid.z_boundary.upper_absorbing};
}
// All source values are generated in physical-index coordinates. The far
// upper CPML corner has a conspicuous finite signal; an even larger upper
// halo corner must never enter either the volume cache or physical statistics.
inline float raw(const wave3d::Grid3D& grid,int component,int x,int y,int z){
    double value=16+x+2*y+4*z;
    if(x>=int(grid.nx)&&y>=int(grid.ny)&&z>=int(grid.nz))value+=256;
    if(x==int(grid.nx+grid.x_boundary.upper_absorbing+grid.halo-1)&&
       y==int(grid.ny+grid.y_boundary.upper_absorbing+grid.halo-1)&&
       z==int(grid.nz+grid.z_boundary.upper_absorbing+grid.halo-1))value+=4096;
    if(component==0)return float(2*(value+.5));
    if(component==1)return float(3*(value+1));
    if(component==2)return float(6*(value+2));
    if(component<6)return float(-(64+value));
    return float(component==6?x-y+.5:component==7?y-z+.25:z-x+.125);
}
// Independent CPU collocation of the analytic source, not a call into the
// display sampler. Integer/dyadic values keep products below 2^24, making the
// norm oracle independent of host/device FMA scheduling and sqrt precision.
inline float node(const wave3d::Grid3D& grid,int component,int x,int y,int z){
    if(component==4)return float(-(double(raw(grid,3,x,y,z))+raw(grid,4,x,y,z)+raw(grid,5,x,y,z))/3);
    const float vx=float((double(raw(grid,0,x,y,z))+raw(grid,0,x-1,y,z))*.5);
    const float vy=float((double(raw(grid,1,x,y,z))+raw(grid,1,x,y-1,z))*.5);
    const float vz=float((double(raw(grid,2,x,y,z))+raw(grid,2,x,y,z-1))*.5);
    return component==0?vx:component==1?vy:component==2?vz:float(std::sqrt(double(vx)*vx+double(vy)*vy+double(vz)*vz));
}
inline std::array<double,3> physical_position(const wave3d::Grid3D& grid,wave3d::VolumeLayout target,
                                             std::size_t x,std::size_t y,std::size_t z){
    const auto shape=domain_shape(grid);
    const std::array<std::size_t,3> at{x,y,z},from{shape.nx,shape.ny,shape.nz},to{target.nx,target.ny,target.nz};
    const std::array<std::size_t,3> lower{grid.x_boundary.lower_absorbing,grid.y_boundary.lower_absorbing,grid.z_boundary.lower_absorbing};
    std::array<double,3> result{};
    for(std::size_t axis=0;axis<3;++axis)
        result[axis]=(to[axis]>1?double(at[axis])*double(from[axis]-1)/double(to[axis]-1):0)-double(lower[axis]);
    return result;
}
inline float expected_wave(const wave3d::Grid3D& grid,wave3d::VolumeLayout target,
                            std::size_t x,std::size_t y,std::size_t z,int component){
    const auto position=physical_position(grid,target,x,y,z);
    // Choose floor in physical coordinates: translating by the integer PML
    // offset commutes with interpolation and avoids using production helpers.
    const std::array<int,3> first{int(std::floor(position[0])),int(std::floor(position[1])),int(std::floor(position[2]))};
    const std::array<double,3> fraction{position[0]-first[0],position[1]-first[1],position[2]-first[2]};
    double value=0;
    for(int iz=0;iz<2;++iz)for(int iy=0;iy<2;++iy)for(int ix=0;ix<2;++ix){
        const double weight=(ix?fraction[0]:1-fraction[0])*(iy?fraction[1]:1-fraction[1])*(iz?fraction[2]:1-fraction[2]);
        if(weight)value+=weight*node(grid,component,first[0]+ix,first[1]+iy,first[2]+iz);
    }
    return float(value);
}
inline float expected_material(const wave3d::Grid3D& grid,wave3d::VolumeLayout target,
                                std::size_t x,std::size_t y,std::size_t z){
    const auto point=physical_position(grid,target,x,y,z);
    return float(2000+8*std::clamp(point[0],0.,double(grid.nx-1))+
        16*std::clamp(point[1],0.,double(grid.ny-1))+32*std::clamp(point[2],0.,double(grid.nz-1)));
}
inline std::vector<float> read(const wave3d::graphics::ScalarTarget& target){
    std::vector<float> result(target.layout().cells()*2);GLint saved=0;
    glGetIntegerv(GL_COPY_READ_BUFFER_BINDING,&saved);glBindBuffer(GL_COPY_READ_BUFFER,target.pbo().id());
    glGetBufferSubData(GL_COPY_READ_BUFFER,0,GLsizeiptr(result.size()*sizeof(float)),result.data());
    glBindBuffer(GL_COPY_READ_BUFFER,GLuint(saved));
    require(glGetError()==GL_NO_ERROR,"CPML volume PBO remained unavailable after unmapping");return result;
}
inline void no_batch(){
    const auto counters=wave3d::CudaInterop::batch_counters();
    require(!counters.batches&&!counters.map_calls&&!counters.unmap_calls&&!counters.mapped_targets&&
        !counters.diagnostic_reads&&!counters.stream_syncs&&!counters.statistics_scans&&!counters.extractions&&!counters.scalar_kernel_launches,
        "Invalid CPML volume issued CUDA mapping or extraction work");
}
inline void one_batch(){
    const auto counters=wave3d::CudaInterop::batch_counters();
    require(counters.batches==1&&counters.map_calls==1&&counters.unmap_calls==1&&counters.mapped_targets==2&&
        counters.diagnostic_reads==1&&counters.stream_syncs==1&&counters.statistics_scans==1&&counters.extractions==2&&counters.scalar_kernel_launches==1,
        "CPML volume did not fuse two targets and physical statistics into one bounded batch");
}
inline void metadata(std::size_t& rejections){
    for(const bool free_top:{false,true}){
        const auto geometry=grid(free_top);
        const auto physical=wave3d::volume_display_domain(geometry,false),domain=wave3d::volume_display_domain(geometry,true);
        const auto shape=domain_shape(geometry);
        require(domain.layout.nx==shape.nx&&domain.layout.ny==shape.ny&&domain.layout.nz==shape.nz,
            "CPML cache dimensions included halo or omitted an absorbing side");
        require(physical.layout.nx==7&&physical.layout.ny==5&&physical.layout.nz==9,"Physical cache changed with boundary visibility");
        const std::array<std::size_t,3> counts{shape.nx,shape.ny,shape.nz},nodes{7,5,9},lower{2,1,free_top?0u:3u};
        for(std::size_t axis=0;axis<3;++axis){
            require(domain.physical_offset[axis]==lower[axis]&&domain.physical_low[axis]==double(lower[axis])/double(counts[axis]-1)&&
                domain.physical_high[axis]==double(lower[axis]+nodes[axis]-1)/double(counts[axis]-1),"CPML physical bounds lost node endpoint alignment");
            require(physical.physical_offset[axis]==0&&physical.physical_low[axis]==0&&physical.physical_high[axis]==1,
                "Physical-only bounds did not cover their own cache");
        }
    }
    const wave3d::Grid3D singleton{1,1,1,1,1,1,1,{},{},{}};
    const auto one=wave3d::volume_display_domain(singleton,true);
    require(one.layout.cells()==1&&one.physical_low==std::array<double,3>{0,0,0}&&one.physical_high==std::array<double,3>{1,1,1},
        "Singleton CPML metadata is invalid");
    auto shell=singleton;shell.x_boundary={1,2};shell.y_boundary={0,1};shell.z_boundary={2,0};
    const auto surrounded=wave3d::volume_display_domain(shell,true);
    require(surrounded.layout.nx==4&&surrounded.layout.ny==2&&surrounded.layout.nz==3&&
        surrounded.physical_low==surrounded.physical_high,"Singleton physical node did not remain a plane inside its CPML domain");
    const float only=-123.5f;wave3d::MaterialDomainSampler sampler(&only,shell,{3,3,3});
    for(std::size_t i=0;i<27;++i)require(same(sampler.sample_linear(i),only),"Singleton property did not extend constantly into CPML");
    const auto reject=[&](auto action){rejects(action);++rejections;};
    reject([&]{auto invalid=singleton;invalid.nx=0;(void)wave3d::volume_display_domain(invalid,true);});
    reject([&]{auto invalid=singleton;invalid.dx_m=0;(void)wave3d::volume_display_domain(invalid,true);});
    reject([&]{auto invalid=singleton;invalid.nx=std::numeric_limits<std::size_t>::max();invalid.x_boundary={1,0};
        (void)wave3d::volume_display_domain(invalid,true);});
    reject([&]{auto invalid=singleton;invalid.halo=0;invalid.nx=std::numeric_limits<std::size_t>::max()/sizeof(float)+1;
        (void)wave3d::volume_display_domain(invalid,true);});
    reject([&]{wave3d::MaterialDomainSampler invalid(nullptr,shell,{3,3,3});(void)invalid;});
    reject([&]{wave3d::MaterialDomainSampler invalid(&only,shell,{0,3,3});(void)invalid;});
    reject([&]{(void)sampler.sample(3,0,0);});reject([&]{(void)sampler.sample_linear(27);});
}
inline void run_case(bool free_top,std::size_t& checked_pairs,std::size_t& rejections){
    const auto baseline=wave3d::graphics::ScalarTarget::all_bytes();
    std::array<GLuint,2> pbo_ids{},output_ids{};
    {
        const auto geometry=grid(free_top);const auto source=domain_shape(geometry);
        const wave3d::VolumeLayout physical{geometry.nx,geometry.ny,geometry.nz};
        wave3d::ElasticWavefield host(geometry),restored(geometry);auto original=fields(host);
        for(std::size_t iz=0;iz<geometry.allocated_nz();++iz)for(std::size_t iy=0;iy<geometry.allocated_ny();++iy)for(std::size_t ix=0;ix<geometry.allocated_nx();++ix){
            const auto index=geometry.linear_index(ix,iy,iz);
            const int x=int(ix)-int(geometry.physical_origin_x()),y=int(iy)-int(geometry.physical_origin_y()),z=int(iz)-int(geometry.physical_origin_z());
            for(int component=0;component<9;++component)(*original[component])[index]=raw(geometry,component,x,y,z);
        }
        wave3d::cuda::DeviceElasticWavefield device(geometry);device.upload(host);
        std::vector<float> property(physical.cells());
        for(std::size_t z=0;z<physical.nz;++z)for(std::size_t y=0;y<physical.ny;++y)for(std::size_t x=0;x<physical.nx;++x)
            property[x+physical.nx*(y+physical.ny*z)]=float(2000+8*x+16*y+32*z);
        // Registration owners follow targets so they unregister before GL
        // destruction, including when an assertion throws.
        std::array<wave3d::graphics::ScalarTarget,2> targets;
        std::array<std::unique_ptr<wave3d::CudaInterop>,2> owners;
        std::array<wave3d::ScalarExtractionRequest,2> requests{};
        const std::array<wave3d::VolumeLayout,2> shapes{source,wave3d::VolumeLayout{3,3,3}};
        std::array<std::vector<float>,2> material;
        std::size_t bytes=0;
        for(std::size_t target=0;target<targets.size();++target){
            targets[target].allocate(true,shapes[target],13,9);bytes+=targets[target].bytes();
            require(targets[target].layout().nx==shapes[target].nx&&targets[target].layout().ny==shapes[target].ny&&targets[target].layout().nz==shapes[target].nz,
                "Tiny CPML volume was unexpectedly budget-downsampled");
            pbo_ids[target]=targets[target].pbo().id();output_ids[target]=targets[target].output();
            owners[target]=std::make_unique<wave3d::CudaInterop>(pbo_ids[target],true);
            owners[target]->clear_scalar_wave(shapes[target].cells());
            owners[target]->upload_scalar_material_volume(property.data(),physical,shapes[target],&geometry);
            material[target]=read(targets[target]);
            auto& request=requests[target];request.interop=owners[target].get();request.volume=true;request.include_boundaries=true;
            request.layout=shapes[target];request.width=13;request.height=9;
            for(std::size_t z=0;z<shapes[target].nz;++z)for(std::size_t y=0;y<shapes[target].ny;++y)for(std::size_t x=0;x<shapes[target].nx;++x){
                const auto index=x+shapes[target].nx*(y+shapes[target].ny*z);
                require(same(material[target][index*2+1],expected_material(geometry,shapes[target],x,y,z)),
                    "CPML material differs from independent physical-edge extension");
            }
        }
        require(wave3d::graphics::ScalarTarget::all_bytes()==baseline+bytes,"CPML volume has unaccounted display bytes");
        for(int component=0;component<5;++component){
            float expected_maximum=0,domain_maximum=0;
            for(int z=0;z<int(geometry.nz);++z)for(int y=0;y<int(geometry.ny);++y)for(int x=0;x<int(geometry.nx);++x)
                expected_maximum=std::max(expected_maximum,std::abs(node(geometry,component,x,y,z)));
            for(std::size_t z=0;z<source.nz;++z)for(std::size_t y=0;y<source.ny;++y)for(std::size_t x=0;x<source.nx;++x)
                domain_maximum=std::max(domain_maximum,std::abs(expected_wave(geometry,source,x,y,z,component)));
            require(domain_maximum>expected_maximum*2,"CPML fixture lacks its deliberately larger external signal");
            require(same(owners[0]->measure_max(device.const_view(),component),expected_maximum),"Legacy maximum included CPML/halo or missed a physical sample");
            std::array<std::vector<float>,2> expected;
            for(std::size_t target=0;target<targets.size();++target){
                requests[target].component=component;
                owners[target]->write_scalar_volume(device.const_view(),shapes[target],component,true);
                expected[target]=read(targets[target]);
                for(std::size_t z=0;z<shapes[target].nz;++z)for(std::size_t y=0;y<shapes[target].ny;++y)for(std::size_t x=0;x<shapes[target].nx;++x){
                    const auto index=x+shapes[target].nx*(y+shapes[target].ny*z);
                    require(same(expected[target][index*2],expected_wave(geometry,shapes[target],x,y,z,component)),
                        "CPML wave cache differs from independent collocation/interpolation");
                }
                owners[target]->clear_scalar_wave(shapes[target].cells());
            }
            wave3d::CudaInterop::reset_batch_counters();
            const float maximum=wave3d::CudaInterop::write_scalar_batch(device.const_view(),requests.data(),requests.size(),component,true);
            one_batch();require(same(maximum,expected_maximum),"Fused CPML volume polluted the exact physical maximum");
            for(std::size_t target=0;target<targets.size();++target){
                const auto actual=read(targets[target]);
                require(actual.size()==expected[target].size()&&std::memcmp(actual.data(),expected[target].data(),actual.size()*sizeof(float))==0,
                    "Fused CPML RG pairs differ from independent single-target extraction");
                for(std::size_t index=0;index<shapes[target].cells();++index)
                    require(same(actual[index*2+1],material[target][index*2+1]),"Fused CPML wave extraction changed material channel");
                checked_pairs+=shapes[target].cells();
            }
            const float outside=expected_wave(geometry,source,source.nx-1,source.ny-1,source.nz-1,component);
            const float clamped=node(geometry,component,int(geometry.nx-1),int(geometry.ny-1),int(geometry.nz-1));
            require(!same(outside,clamped),"CPML volume incorrectly duplicates physical-clamped edge values");
        }
        auto invalid=requests;invalid[0].volume=false;
        wave3d::CudaInterop::reset_batch_counters();
        rejects([&]{(void)wave3d::CudaInterop::write_scalar_batch(device.const_view(),invalid.data(),invalid.size(),3,true);});
        no_batch();++rejections;
        {
            const wave3d::Grid3D no_halo{3,3,3,1,1,1,0,{1,1},{1,1},{1,1}};
            wave3d::cuda::DeviceElasticWavefield unpadded(no_halo);
            wave3d::CudaInterop::reset_batch_counters();
            rejects([&]{(void)wave3d::CudaInterop::write_scalar_batch(unpadded.const_view(),requests.data(),requests.size(),3,true);});
            no_batch();++rejections;
            rejects([&]{owners[0]->write_scalar_volume(unpadded.const_view(),source,3,true);});++rejections;
        }
        const auto before_recovery0=read(targets[0]),before_recovery1=read(targets[1]);
        wave3d::CudaInterop::reset_batch_counters();
        (void)wave3d::CudaInterop::write_scalar_batch(device.const_view(),requests.data(),requests.size(),4,true);one_batch();
        require(read(targets[0])==before_recovery0&&read(targets[1])==before_recovery1,"CPML volume did not recover after rejected requests");
        device.download(restored);const auto restored_fields=fields(restored);
        for(std::size_t component=0;component<original.size();++component)
            require(std::memcmp(original[component]->data(),restored_fields[component]->data(),original[component]->size()*sizeof(float))==0,
                "CPML volume display changed one of the nine numerical fields");
        require(wave3d::graphics::ScalarTarget::all_bytes()==baseline+bytes,"CPML volume changed resource accounting");
        std::printf("CPML volume free_top=%d physical=7x5x9 domain=%zux%zux%zu excludes_halo=2; full and 3x3x3 caches, five components, exact physical maxima and edge-extended material passed\n",
            int(free_top),source.nx,source.ny,source.nz);
    }
    require(wave3d::graphics::ScalarTarget::all_bytes()==baseline,"CPML volume retained display resources");
    for(std::size_t target=0;target<pbo_ids.size();++target)
        require(glIsBuffer(pbo_ids[target])==GL_FALSE&&glIsTexture(output_ids[target])==GL_FALSE,"CPML volume retained a released GL object ID");
}
} // namespace workbench::cpml_volume_validation_detail

namespace workbench {
inline void validate_cpml_volume(){
    namespace C=cpml_volume_validation_detail;
    wave3d::graphics::require_gl_context();C::require(glGetError()==GL_NO_ERROR,"CPML volume entered with a GL error");
    const auto baseline=wave3d::graphics::ScalarTarget::all_bytes();std::size_t pairs=0,rejections=0;
    C::metadata(rejections);C::run_case(false,pairs,rejections);C::run_case(true,pairs,rejections);
    C::require(wave3d::graphics::ScalarTarget::all_bytes()==baseline,"CPML volume changed the existing display budget");
    C::require(glGetError()==GL_NO_ERROR,"CPML volume finished with a GL error");wave3d::CudaInterop::reset_batch_counters();
    std::printf("CPML volume validation passed: %zu exact RG pairs, physical-only maximum despite CPML/halo peaks, node metadata/singleton, %zu invalid/recovery checks, nine fields unchanged and display IDs/budget released\n",pairs,rejections);
}
} // namespace workbench
#endif
