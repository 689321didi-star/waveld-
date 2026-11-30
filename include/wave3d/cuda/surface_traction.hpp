#pragma once
#include "wave3d/acquisition/surface_traction.hpp"
#include "wave3d/cuda/free_surface.hpp"
namespace wave3d::cuda {
class DeviceSurfaceTraction {
    PreparedSurfaceTraction host_;
    DeviceBuffer<float> traction_;
public:
    explicit DeviceSurfaceTraction(const PreparedSurfaceTraction& p):host_(p),traction_(p.peak_traction_z_pa.size()){
        const auto checked=prepare_surface_traction(p.grid,p.specification);
        if(checked.peak_traction_z_pa!=p.peak_traction_z_pa||checked.nodal_area_m2!=p.nodal_area_m2||
            checked.contact_area_m2!=p.contact_area_m2||checked.integrated_force_z_n!=p.integrated_force_z_n)
            throw std::invalid_argument("Invalid prepared surface traction");
        traction_.copy_from_host(p.peak_traction_z_pa.data(),p.peak_traction_z_pa.size());
    }
    const PreparedSurfaceTraction& host()const noexcept{return host_;}
    const float* values()const noexcept{return traction_.get();}
    std::size_t bytes()const{return traction_.bytes();}
};
void apply_surface_traction_stresses(DeviceElasticWavefield&,const DeviceTractionFreeSurface&,const DeviceSurfaceTraction&,double stress_time_s);
}
