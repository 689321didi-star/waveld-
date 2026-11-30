#pragma once
#ifdef WAVE3D_ENABLE_CUDA
#include "view.hpp"
#include "slice_geometry.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <memory>
#include <stdexcept>
#include <vector>

namespace workbench::native_slice_validation_detail {
inline void require(bool condition,const char* message){if(!condition)throw std::runtime_error(message);}
inline bool same(float a,float b){return std::memcmp(&a,&b,sizeof(float))==0;}
inline std::array<std::vector<float>*,9> fields(wave3d::ElasticWavefield& f){
    return {&f.vx_m_s,&f.vy_m_s,&f.vz_m_s,&f.sxx_pa,&f.syy_pa,&f.szz_pa,&f.sxy_pa,&f.sxz_pa,&f.syz_pa};
}
inline std::vector<float> pairs(const wave3d::graphics::ScalarTarget& target){
    std::vector<float> result(target.layout().cells()*2);GLint previous=0;
    glGetIntegerv(GL_COPY_READ_BUFFER_BINDING,&previous);glBindBuffer(GL_COPY_READ_BUFFER,target.pbo().id());
    glGetBufferSubData(GL_COPY_READ_BUFFER,0,GLsizeiptr(result.size()*sizeof(float)),result.data());
    glBindBuffer(GL_COPY_READ_BUFFER,GLuint(previous));return result;
}
inline std::array<std::size_t,3> coordinates(int axis,std::size_t u,std::size_t v,std::size_t layer){
    // Independent axis mapping: rows increase in physical Z (or Y for XY).
    if(axis==0)return {u,v,layer};if(axis==1)return {u,layer,v};return {layer,u,v};
}
inline float nodal_wave(const wave3d::ElasticWavefield& host,int component,const std::array<std::size_t,3>& p){
    const auto& g=host.grid;
    const auto at=g.linear_index(p[0]+g.physical_origin_x(),p[1]+g.physical_origin_y(),p[2]+g.physical_origin_z());
    const auto stride_y=g.allocated_nx(),stride_z=stride_y*g.allocated_ny();
    if(component==4)return float(-(double(host.sxx_pa[at])+double(host.syy_pa[at])+double(host.szz_pa[at]))/3.0);
    const float vx=float((double(host.vx_m_s[at])+double(host.vx_m_s[at-1]))*.5);
    const float vy=float((double(host.vy_m_s[at])+double(host.vy_m_s[at-stride_y]))*.5);
    const float vz=float((double(host.vz_m_s[at])+double(host.vz_m_s[at-stride_z]))*.5);
    // Fixture velocities are small multiples of 1/8, so their products and
    // sum are exactly representable before sqrt on either CPU or GPU.
    return component==0?vx:component==1?vy:component==2?vz:std::sqrt(vx*vx+vy*vy+vz*vz);
}
inline bool wave_equal(float actual,float expected,int component){
    if(component!=3)return same(actual,expected);
    const float ulp=std::nextafter(expected,(std::numeric_limits<float>::infinity)())-expected;
    return std::isfinite(actual)&&std::abs(actual-expected)<=ulp;
}
inline void texture_shape(GLuint texture,int width,int height){
    require(texture!=0,"Native scalar slice has no valid output texture");GLint previous=0,w=0,h=0,min_filter=0,mag_filter=0;
    glGetIntegerv(GL_TEXTURE_BINDING_2D,&previous);glBindTexture(GL_TEXTURE_2D,texture);
    glGetTexLevelParameteriv(GL_TEXTURE_2D,0,GL_TEXTURE_WIDTH,&w);glGetTexLevelParameteriv(GL_TEXTURE_2D,0,GL_TEXTURE_HEIGHT,&h);
    glGetTexParameteriv(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,&min_filter);glGetTexParameteriv(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,&mag_filter);
    glBindTexture(GL_TEXTURE_2D,GLuint(previous));
    require(w==width&&h==height,"Formal scalar slice output lost its native rectangular dimensions");
    require(min_filter==GL_LINEAR&&mag_filter==GL_LINEAR,"Native scalar output is not linearly filtered when displayed");
}
} // namespace workbench::native_slice_validation_detail

namespace workbench {
inline void validate_native_scalar_slices(){
    namespace N=native_slice_validation_detail;using Target=wave3d::graphics::ScalarTarget;
    wave3d::graphics::require_gl_context();N::require(glGetError()==GL_NO_ERROR,"Native slice validation entered with an OpenGL error");
    const auto baseline=Target::all_bytes();std::size_t node_checks=0,material_checks=0;
    {
        // 300 nodes catches the float-ratio round-trip defect (including node
        // 5 becoming node 4). Unequal axes also catch transposed slices.
        const wave3d::Grid3D grid{300,7,49,10,10,10,2,{},{},{}};
        const wave3d::VolumeLayout source{grid.nx,grid.ny,grid.nz};
        wave3d::ElasticWavefield host(grid),restored(grid);auto all=N::fields(host);
        for(std::size_t z=0;z<grid.allocated_nz();++z)for(std::size_t y=0;y<grid.allocated_ny();++y)for(std::size_t x=0;x<grid.allocated_nx();++x){
            const auto i=grid.linear_index(x,y,z);
            for(std::size_t f=0;f<all.size();++f){
                const int pulse=int((x*(73+f*2)+y*(29+f*4)+z*(11+f*6)+f*17)%127)-63;
                (*all[f])[i]=float(pulse)*.125f;
            }
        }
        std::vector<float> property(source.cells());
        for(std::size_t i=0;i<property.size();++i)property[i]=3000.f+float(i);
        wave3d::cuda::DeviceElasticWavefield device(grid);device.upload(host);
        // Unregister before freeing any registered GL buffers, also on error.
        std::array<Target,3> targets,cpu_targets;
        std::array<std::unique_ptr<wave3d::CudaInterop>,3> owners;
        std::array<wave3d::ScalarExtractionRequest,3> requests;
        const std::array<int,3> widths{int(grid.nx),int(grid.nx),int(grid.ny)};
        const std::array<int,3> heights{int(grid.ny),int(grid.nz),int(grid.nz)};
        const std::array<int,3> normals{int(grid.nz),int(grid.ny),int(grid.nx)};
        for(int axis=0;axis<3;++axis){
            targets[axis].allocate(false,source,widths[axis],heights[axis]);
            cpu_targets[axis].allocate(false,source,widths[axis],heights[axis]);
            owners[axis]=std::make_unique<wave3d::CudaInterop>(targets[axis].pbo().id(),true);
            owners[axis]->clear_scalar_wave(targets[axis].layout().cells());
            auto& r=requests[axis];r.interop=owners[axis].get();r.width=widths[axis];r.height=heights[axis];
            r.layout=targets[axis].layout();r.axis=axis;
        }
        for(int plane=0;plane<3;++plane){
            std::array<std::size_t,3> layers{};
            for(int axis=0;axis<3;++axis){
                const int layer=plane==0?0:plane==1?normals[axis]/2:normals[axis]-1;layers[axis]=std::size_t(layer);
                const float fraction=layer==0?0.f:layer==normals[axis]-1?1.f:slice_fraction(layer,normals[axis]);requests[axis].fraction=fraction;
                const auto previous=N::pairs(targets[axis]);
                owners[axis]->upload_scalar_material_slice(property.data(),source,widths[axis],heights[axis],axis,fraction);
                cpu_targets[axis].upload_material_host(property.data(),source,axis,fraction);
                const auto gpu=N::pairs(targets[axis]),cpu=N::pairs(cpu_targets[axis]);
                for(int v=0;v<heights[axis];++v)for(int u=0;u<widths[axis];++u){
                    const auto p=N::coordinates(axis,std::size_t(u),std::size_t(v),std::size_t(layer));
                    const auto at=std::size_t(u)+std::size_t(widths[axis])*v;
                    const float expected=property[p[0]+source.nx*(p[1]+source.ny*p[2])];
                    N::require(N::same(gpu[at*2+1],expected)&&N::same(cpu[at*2+1],expected),"Native CPU/CUDA material upload skipped or duplicated a source node");
                    N::require(N::same(gpu[at*2],previous[at*2]),"Native material upload overwrote the cached wave lane");++material_checks;
                }
            }
            for(int component=0;component<5;++component){
                std::array<std::vector<float>,3> standalone;
                for(int axis=0;axis<3;++axis){
                    requests[axis].component=component;
                    owners[axis]->write_scalar_slice(widths[axis],heights[axis],device.const_view(),axis,requests[axis].fraction,component);
                    standalone[axis]=N::pairs(targets[axis]);owners[axis]->clear_scalar_wave(targets[axis].layout().cells());
                }
                wave3d::CudaInterop::reset_batch_counters();
                const float maximum=wave3d::CudaInterop::write_scalar_batch(device.const_view(),requests.data(),requests.size(),component,false);
                N::require(maximum==0,"Extraction-only native slice batch returned a physical-domain statistic");
                const auto counters=wave3d::CudaInterop::batch_counters();
                N::require(counters.scalar_kernel_launches==1&&counters.map_calls==1&&counters.unmap_calls==1&&counters.extractions==3&&counters.statistics_scans==0,
                    "Native rectangular slices lost fused extraction or repeated a statistics scan");
                for(int axis=0;axis<3;++axis){const auto fused=N::pairs(targets[axis]);
                    N::require(fused.size()==standalone[axis].size()&&std::memcmp(fused.data(),standalone[axis].data(),fused.size()*sizeof(float))==0,
                        "Native fused and single-target scalar slices differ");
                    for(int v=0;v<heights[axis];++v)for(int u=0;u<widths[axis];++u){
                        const auto p=N::coordinates(axis,std::size_t(u),std::size_t(v),layers[axis]);
                        const auto at=std::size_t(u)+std::size_t(widths[axis])*v;const float expected=N::nodal_wave(host,component,p);
                        N::require(N::wave_equal(standalone[axis][at*2],expected,component)&&N::wave_equal(fused[at*2],expected,component),
                            "Native scalar extraction skipped a node, crossed its normal layer or changed staggered collocation");
                        const float material=property[p[0]+source.nx*(p[1]+source.ny*p[2])];
                        N::require(N::same(fused[at*2+1],material),"Native scalar extraction modified the static material lane");node_checks+=2;
                    }
                }
            }
        }
        // The exact full physical maximum remains independent of the slice
        // cache, even after all three views selected their last normal layer.
        float expected_max=0;
        for(std::size_t z=0;z<grid.nz;++z)for(std::size_t y=0;y<grid.ny;++y)for(std::size_t x=0;x<grid.nx;++x)
            expected_max=(std::max)(expected_max,std::abs(N::nodal_wave(host,4,{x,y,z})));
        N::require(N::same(owners[0]->measure_max(device.const_view(),4),expected_max),"Native slices changed the exact full-physical pressure maximum");
        for(int axis=0;axis<3;++axis){targets[axis].upload();wave3d::ViewOptions o;o.axis=axis;o.fraction=requests[axis].fraction;
            o.component=4;o.composition=1;o.material_enabled=false;o.automatic=false;o.range=100;targets[axis].draw(o,0,grid);
            N::texture_shape(targets[axis].output(),widths[axis],heights[axis]);}
        device.download(restored);const auto copied=N::fields(restored);
        for(std::size_t f=0;f<all.size();++f)N::require(all[f]->size()==copied[f]->size()&&std::memcmp(all[f]->data(),copied[f]->data(),all[f]->size()*sizeof(float))==0,
            "Native slice extraction changed an analytic solver field");
    }
    N::require(Target::all_bytes()==baseline,"Native slice fixture retained display allocations");
    N::require(glGetError()==GL_NO_ERROR,"Native slice validation ended with an OpenGL error");wave3d::CudaInterop::reset_batch_counters();
    std::printf("Native scalar slices passed: %zu independent node checks, %zu CPU/CUDA material checks; three axes/five components/first-middle-last layers, exact full-domain maximum, linear texture filtering; nine source fields unchanged\n",node_checks,material_checks);
}
} // namespace workbench
#endif
