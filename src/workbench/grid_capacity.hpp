#pragma once
#include "grid_limits.hpp"
#include <cmath>

namespace workbench {
// Integer physical-point ceiling under the existing allocated-cell policy.
// This is independent of available VRAM and never changes solver limits.
inline std::uint64_t maximum_physical_grid_points(const GridLimits& limits,int pml,bool free_top,
    int allocated_limit=maximum_allocated_points){
    validate_grid_limits(limits);
    if(pml<1||pml>64||allocated_limit<1)return 0;
    const std::int64_t bx=12+2*pml,by=bx,bz=12+(free_top?pml:2*pml);
    const std::int64_t xmin=limits.minimum_axis[0],ymin=limits.minimum_axis[1],zmin=limits.minimum_axis[2];
    const std::int64_t cap=allocated_limit,total=limits.maximum_total;
    const auto xmax=std::min({std::int64_t(limits.maximum_axis[0]),cap/(ymin+by)/(zmin+bz)-bx,total/ymin/zmin});
    std::int64_t best=0;
    for(std::int64_t x=xmin;x<=xmax;++x){
        const auto k=cap/(x+bx);
        const double continuous=double(x)*std::pow(std::sqrt(double(k))-std::sqrt(double(by*bz)),2);
        if(continuous+1e-5<double(best))continue;
        const auto ymax=std::min({std::int64_t(limits.maximum_axis[1]),k/(zmin+bz)-by,total/x/zmin});
        for(std::int64_t y=ymin;y<=ymax;++y){
            const auto z=std::min({std::int64_t(limits.maximum_axis[2]),k/(y+by)-bz,total/x/y});
            if(z>=zmin)best=std::max(best,x*y*z);
            if(best==total)return std::uint64_t(best);
        }
    }
    return best>=limits.minimum_total?std::uint64_t(best):0;
}
}
