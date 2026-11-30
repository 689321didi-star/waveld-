#pragma once
#ifdef WAVE3D_ENABLE_CUDA
#include "cuda_interop.hpp"
#include "graphics/scalar_target.hpp"
#include "wave3d/cuda/elastic_propagator.hpp"
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace workbench::scalar_batch_validation_detail {
inline void require(bool condition,const char* message){if(!condition)throw std::runtime_error(message);}
template<class F>void reject(const char* scenario,F action,bool nonfinite=false){
    bool rejected=false;
    try{action();}catch(const std::exception& error){
        rejected=true;
        if(nonfinite&&std::strstr(error.what(),"Non-finite wavefield detected")==nullptr)
            throw std::runtime_error(std::string("Scalar batch rejection '")+scenario+"' lost its non-finite diagnostic: "+error.what());
    }
    if(!rejected)throw std::runtime_error(std::string("Invalid scalar batch request was accepted: ")+scenario);
}
inline std::array<std::vector<float>*,9> host_fields(wave3d::ElasticWavefield& field){
    return {&field.vx_m_s,&field.vy_m_s,&field.vz_m_s,&field.sxx_pa,&field.syy_pa,&field.szz_pa,
        &field.sxy_pa,&field.sxz_pa,&field.syz_pa};
}
using Targets=std::array<wave3d::graphics::ScalarTarget,4>;
using Owners=std::array<std::unique_ptr<wave3d::CudaInterop>,4>;
using Requests=std::array<wave3d::ScalarExtractionRequest,4>;
using Packed=std::array<std::vector<unsigned char>,4>;
inline Packed read_pbos(const Targets& targets){
    Packed result;
    for(std::size_t i=0;i<targets.size();++i){
        result[i].resize(targets[i].pbo().bytes());
        GLint saved=0;glGetIntegerv(GL_COPY_READ_BUFFER_BINDING,&saved);
        glBindBuffer(GL_COPY_READ_BUFFER,targets[i].pbo().id());
        glGetBufferSubData(GL_COPY_READ_BUFFER,0,GLsizeiptr(result[i].size()),result[i].data());
        glBindBuffer(GL_COPY_READ_BUFFER,GLuint(saved));
        require(glGetError()==GL_NO_ERROR,"Scalar batch PBO is unavailable after unmapping");
    }
    return result;
}
inline void same_payload(const Packed& actual,const Packed& expected,const Targets& targets){
    for(std::size_t i=0;i<targets.size();++i){
        const auto bytes=targets[i].layout().cells()*2*sizeof(float);
        require(actual[i].size()>=bytes&&expected[i].size()>=bytes&&
            std::memcmp(actual[i].data(),expected[i].data(),bytes)==0,"Batch RG data differ from the legacy scalar extraction");
    }
}
inline void same_material(const Packed& actual,const Packed& expected,const Targets& targets){
    for(std::size_t target=0;target<targets.size();++target)for(std::size_t i=0;i<targets[target].layout().cells();++i)
        require(std::memcmp(actual[target].data()+i*8+4,expected[target].data()+i*8+4,sizeof(float))==0,"Scalar batch changed the static material channel");
}
inline void single_batch(bool measure,std::size_t extractions){
    const auto counters=wave3d::CudaInterop::batch_counters();
    require(counters.batches==1&&counters.map_calls==1&&counters.unmap_calls==1&&counters.mapped_targets==4,
        "Scalar batch did not map/unmap exactly four targets once");
    require(counters.diagnostic_reads==1&&counters.stream_syncs==1,"Scalar batch repeated the diagnostics read or explicit synchronization");
    require(counters.statistics_scans==(measure?1u:0u)&&counters.extractions==extractions,"Scalar batch repeated statistics or skipped/repeated an extraction");
    require(counters.scalar_kernel_launches==1,"Scalar batch did not fuse extraction and exact statistics into one kernel launch");
}
inline void no_batch(){
    const auto counters=wave3d::CudaInterop::batch_counters();
    require(!counters.batches&&!counters.map_calls&&!counters.unmap_calls&&!counters.mapped_targets&&
        !counters.diagnostic_reads&&!counters.stream_syncs&&!counters.statistics_scans&&!counters.extractions&&!counters.scalar_kernel_launches,
        "A rejected or empty scalar batch issued CUDA work");
}
inline void legacy_extract(const wave3d::cuda::DeviceElasticWavefieldConstView& field,const Requests& requests){
    for(const auto& request:requests){
        if(!request.extract)continue;
        if(request.volume)request.interop->write_scalar_volume(field,request.layout,request.component);
        else request.interop->write_scalar_slice(request.width,request.height,field,request.axis,request.fraction,request.component);
    }
}
inline void clear_waves(const Targets& targets,const Owners& owners){
    for(std::size_t i=0;i<targets.size();++i)owners[i]->clear_scalar_wave(targets[i].layout().cells());
}
inline bool same_float(float left,float right){return std::memcmp(&left,&right,sizeof(float))==0;}
} // namespace workbench::scalar_batch_validation_detail

namespace workbench {
// Requires the calling thread's current GL context and its already-selected
// matching CUDA device. The tiny fixture owns no solver/session state.
inline void validate_scalar_batch(){
    namespace B=scalar_batch_validation_detail;
    wave3d::graphics::require_gl_context();
    B::require(glGetError()==GL_NO_ERROR,"Scalar batch validation entered with an OpenGL error");
    const auto baseline_bytes=wave3d::graphics::ScalarTarget::all_bytes();
    std::size_t checked_pairs=0,rejections=0;
    {
        const wave3d::Grid3D grid{9,7,11,10,10,10,2,{},{},{}};
        const wave3d::VolumeLayout shape{grid.nx,grid.ny,grid.nz};
        wave3d::ElasticWavefield host(grid),restored(grid);
        for(std::size_t z=0;z<grid.allocated_nz();++z)for(std::size_t y=0;y<grid.allocated_ny();++y)for(std::size_t x=0;x<grid.allocated_nx();++x){
            const auto i=grid.linear_index(x,y,z);
            const float px=float(x)-float(grid.physical_origin_x()),py=float(y)-float(grid.physical_origin_y()),pz=float(z)-float(grid.physical_origin_z());
            host.vx_m_s[i]=10+2*px+.5f*py-.25f*pz;host.vy_m_s[i]=-7+.25f*px+3*py+.5f*pz;host.vz_m_s[i]=4-.5f*px+.25f*py+4*pz;
            host.sxx_pa[i]=-(300+5*px+7*py+11*pz);host.syy_pa[i]=-(200+3*px+5*py+7*pz);host.szz_pa[i]=-(100+px+3*py+5*pz);
            host.sxy_pa[i]=px-py;host.sxz_pa[i]=py-pz;host.syz_pa[i]=pz-px;
        }
        wave3d::cuda::DeviceElasticWavefield device(grid);device.upload(host);
        std::vector<float> property(shape.cells());
        for(std::size_t z=0;z<shape.nz;++z)for(std::size_t y=0;y<shape.ny;++y)for(std::size_t x=0;x<shape.nx;++x)
            property[x+shape.nx*(y+shape.ny*z)]=3000+40*float(x)+50*float(y)+60*float(z);
        // Owners are declared after their targets so CUDA unregisters before
        // the GL PBOs are released, including any exceptional exit.
        B::Targets targets;B::Owners owners;B::Requests requests;
        constexpr int width=13,height=9;
        std::size_t fixture_bytes=0;
        for(std::size_t i=0;i<targets.size();++i){
            const bool volume=i==3;targets[i].allocate(volume,shape,width,height);fixture_bytes+=targets[i].bytes();
            owners[i]=std::make_unique<wave3d::CudaInterop>(targets[i].pbo().id(),true);
            owners[i]->clear_scalar_wave(targets[i].layout().cells());
            auto& request=requests[i];request.interop=owners[i].get();request.width=width;request.height=height;
            request.layout=targets[i].layout();request.axis=int(i%3);request.fraction=.5f;request.volume=volume;
            if(volume)owners[i]->upload_scalar_material_volume(property.data(),shape,request.layout);
            else owners[i]->upload_scalar_material_slice(property.data(),shape,width,height,request.axis,request.fraction);
        }
        B::require(wave3d::graphics::ScalarTarget::all_bytes()==baseline_bytes+fixture_bytes,"Scalar batch fixture has unaccounted display storage");
        const auto material=B::read_pbos(targets);
        std::array<float,5> maxima{};B::Packed pressure_reference;
        for(int component=0;component<5;++component){
            for(auto& request:requests)request.component=component;
            B::legacy_extract(device.const_view(),requests);
            maxima[component]=owners[0]->measure_max(device.const_view(),component);
            const auto expected=B::read_pbos(targets);
            if(component==4)pressure_reference=expected;
            B::clear_waves(targets,owners);wave3d::CudaInterop::reset_batch_counters();
            const float maximum=wave3d::CudaInterop::write_scalar_batch(device.const_view(),requests.data(),requests.size(),component,true);
            B::require(B::same_float(maximum,maxima[component]),"Batch maximum changed the exact legacy full-domain statistic");
            B::single_batch(true,4);const auto actual=B::read_pbos(targets);
            B::same_payload(actual,expected,targets);B::same_material(actual,material,targets);
            for(const auto& target:targets)checked_pairs+=target.layout().cells();
        }
        // An extraction-only submission returns zero and still checks samples.
        for(auto& request:requests)request.component=2;
        B::legacy_extract(device.const_view(),requests);const auto expected=B::read_pbos(targets);
        B::clear_waves(targets,owners);wave3d::CudaInterop::reset_batch_counters();
        B::require(wave3d::CudaInterop::write_scalar_batch(device.const_view(),requests.data(),requests.size(),3,false)==0,"Unmeasured scalar batch returned a maximum");
        B::single_batch(false,4);B::same_payload(B::read_pbos(targets),expected,targets);
        // A no-op may not change RG data, diagnostics or even map a resource.
        for(auto& request:requests)request.extract=false;
        const auto before_noop=B::read_pbos(targets);wave3d::CudaInterop::reset_batch_counters();
        B::require(wave3d::CudaInterop::write_scalar_batch(device.const_view(),requests.data(),requests.size(),3,false)==0,"Empty scalar batch returned a maximum");
        B::no_batch();B::require(B::read_pbos(targets)==before_noop,"Empty scalar batch changed a PBO or its diagnostics");
        wave3d::CudaInterop::reset_batch_counters();
        B::require(B::same_float(wave3d::CudaInterop::write_scalar_batch(device.const_view(),requests.data(),requests.size(),3,true),maxima[3]),"Statistics-only batch returned a stale maximum");
        B::single_batch(true,0);B::same_payload(B::read_pbos(targets),before_noop,targets);
        for(auto& request:requests)request.extract=true;
        constexpr const char* invalid_cases[]{"duplicate target","slice width below two","NaN slice fraction",
            "component above four","null target","zero volume axis","volume above resource-pair cap"};
        for(int test=0;test<7;++test){
            auto invalid=requests;
            switch(test){
            case 0:invalid[1].interop=invalid[0].interop;break;
            case 1:invalid[0].width=1;break;
            case 2:invalid[0].fraction=std::numeric_limits<float>::quiet_NaN();break;
            case 3:invalid[2].component=5;break;
            case 4:invalid[2].interop=nullptr;break;
            case 5:invalid[3].layout={0,1,1};break;
            default:invalid[3].layout={2048,2048,2};break;
            }
            wave3d::CudaInterop::reset_batch_counters();
            B::reject(invalid_cases[test],[&]{wave3d::CudaInterop::write_scalar_batch(device.const_view(),invalid.data(),invalid.size(),3,true);});
            B::no_batch();++rejections;
        }
        // Capacity is known only after mapping. The failure must release all
        // four resources before GL reads or a subsequent valid CUDA batch.
        auto too_large=requests;too_large[1].width=width+1;
        const auto before_capacity=B::read_pbos(targets);wave3d::CudaInterop::reset_batch_counters();
        B::reject("13x9 logical PBO used as 14x9",[&]{wave3d::CudaInterop::write_scalar_batch(device.const_view(),too_large.data(),too_large.size(),3,true);});++rejections;
        const auto failed=wave3d::CudaInterop::batch_counters();
        B::require(failed.batches==1&&failed.map_calls==1&&failed.unmap_calls==1&&failed.mapped_targets==4&&
            !failed.diagnostic_reads&&!failed.stream_syncs&&!failed.statistics_scans&&!failed.extractions,"Invalid capacity did not unmap the entire batch before execution");
        B::require(B::read_pbos(targets)==before_capacity,"Rejected capacity changed scalar data");
        wave3d::CudaInterop::reset_batch_counters();
        (void)wave3d::CudaInterop::write_scalar_batch(device.const_view(),requests.data(),requests.size(),3,true);B::single_batch(true,4);
        // A legitimate zero maximum remains measured, with unchanged material.
        device.zero();for(auto& request:requests)request.component=3;
        wave3d::CudaInterop::reset_batch_counters();
        B::require(B::same_float(wave3d::CudaInterop::write_scalar_batch(device.const_view(),requests.data(),requests.size(),3,true),0.f),"Zero scalar maximum was treated as unmeasured");
        B::single_batch(true,4);const auto zero=B::read_pbos(targets);B::same_material(zero,material,targets);
        for(std::size_t target=0;target<targets.size();++target)for(std::size_t i=0;i<targets[target].layout().cells();++i){
            float value=1;std::memcpy(&value,zero[target].data()+i*8,sizeof(value));
            B::require(B::same_float(value,0.f),"Zero field batch retained stale wave samples");
        }
        device.upload(host);
        // Pressure at (1,1,1) is outside all three middle slices. Excluding
        // volume extraction proves the full-domain statistic finds errors
        // independently of the displayed samples.
        const auto fault=grid.linear_index(grid.physical_origin_x()+1,grid.physical_origin_y()+1,grid.physical_origin_z()+1);const float original=host.sxx_pa[fault];
        for(const float invalid:{std::numeric_limits<float>::infinity(),std::numeric_limits<float>::quiet_NaN()}){
            host.sxx_pa[fault]=invalid;device.upload(host);
            for(auto& request:requests)request.component=4;requests[3].extract=false;
            B::legacy_extract(device.const_view(),requests);
            wave3d::CudaInterop::reset_batch_counters();
            B::reject(std::isinf(invalid)?"unsampled physical Inf":"unsampled physical NaN",
                [&]{wave3d::CudaInterop::write_scalar_batch(device.const_view(),requests.data(),requests.size(),4,true);},true);++rejections;
            B::single_batch(true,3);(void)B::read_pbos(targets);
            host.sxx_pa[fault]=original;device.upload(host);requests[3].extract=true;
            wave3d::CudaInterop::reset_batch_counters();
            B::require(B::same_float(wave3d::CudaInterop::write_scalar_batch(device.const_view(),requests.data(),requests.size(),4,true),maxima[4]),"Scalar batch failed to recover after a non-finite statistic");
            B::single_batch(true,4);B::same_payload(B::read_pbos(targets),pressure_reference,targets);
        }
        device.download(restored);const auto original_fields=B::host_fields(host),current_fields=B::host_fields(restored);
        for(std::size_t field=0;field<original_fields.size();++field)
            B::require(std::memcmp(original_fields[field]->data(),current_fields[field]->data(),original_fields[field]->size()*sizeof(float))==0,"Scalar batch changed an analytic numerical field");
        B::require(wave3d::graphics::ScalarTarget::all_bytes()==baseline_bytes+fixture_bytes,"Scalar batch changed its owned resource budget");
    }
    B::require(wave3d::graphics::ScalarTarget::all_bytes()==baseline_bytes,"Scalar batch validation retained display resources");
    B::require(glGetError()==GL_NO_ERROR,"Scalar batch validation ended with an OpenGL error");
    wave3d::CudaInterop::reset_batch_counters();
    std::printf("Scalar batch validation passed: five components, %zu exact RG pairs, static material, one map/read/sync/unmap, zero/statistics-only/no-op, %zu rejection/recovery checks; nine fields unchanged, display budget restored\n",checked_pairs,rejections);
}
} // namespace workbench
#endif
