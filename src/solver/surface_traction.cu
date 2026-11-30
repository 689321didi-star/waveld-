#include "wave3d/cuda/surface_traction.hpp"
#include "wave3d/cuda/cuda_error.hpp"
namespace wave3d::cuda {
namespace {
__global__ void traction_image(std::size_t plane,std::size_t z0,std::size_t depth,
    const float* traction,double pulse,float* xx,float* yy,float* zz,float* xy,float* xz,float* yz){
    for(std::size_t p=std::size_t(blockIdx.x)*blockDim.x+threadIdx.x;p<plane;p+=std::size_t(blockDim.x)*gridDim.x){
        const float boundary=float(-double(traction[p])*pulse);
        zz[p+plane*z0]=boundary;
        for(std::size_t d=1;d<=depth;++d){const auto a=p+plane*(z0-d),b=p+plane*(z0+d);
            zz[a]=float(2.*double(boundary)-double(zz[b]));xx[a]=xx[b];yy[a]=yy[b];xy[a]=xy[b];}
        for(std::size_t d=0;d<depth;++d){const auto a=p+plane*(z0-1-d),b=p+plane*(z0+d);xz[a]=-xz[b];yz[a]=-yz[b];}
    }
}
}
void apply_surface_traction_stresses(DeviceElasticWavefield& w,const DeviceTractionFreeSurface& s,const DeviceSurfaceTraction& load,double time){
    const auto& p=load.host();
    if(!same_grid_geometry(w.grid(),s.grid())||!same_grid_geometry(w.grid(),p.grid)||!std::isfinite(time)||time<0)
        throw std::invalid_argument("Surface traction requires matching surface/grid and finite nonnegative stress time");
    const auto plane=w.grid().allocated_nx()*w.grid().allocated_ny();
    traction_image<<<unsigned(std::min<std::size_t>((plane+255)/256,65535)),256>>>(plane,s.surface_storage_z(),s.ghost_depth(),load.values(),surface_pulse_value(p.specification,time),
        w.sxx_pa_.get(),w.syy_pa_.get(),w.szz_pa_.get(),w.sxy_pa_.get(),w.sxz_pa_.get(),w.syz_pa_.get());
    check_last_launch("prescribed surface traction image");
}
}
