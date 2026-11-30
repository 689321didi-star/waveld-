#pragma once
#include "model.hpp"
#include "memory_plan.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace workbench {
inline constexpr std::uint64_t grid_budget_display_bytes=128ull*1024*1024;
inline constexpr std::uint64_t grid_budget_reserve_bytes=512ull*1024*1024;
struct GridMemoryBudget {
    std::array<int,3> shape{};
    std::uint64_t points=0,solver_bytes=0,available_bytes=0,solver_budget_bytes=0;
};
// Find a conservative grid along the current aspect ratio. This estimates
// owned solver arrays only; it does not allocate them or change user inputs.
inline GridMemoryBudget estimate_grid_memory_budget(const Config& c,std::uint64_t free_bytes,std::uint64_t reclaimable_solver_bytes=0){
    validate_grid_limits(c.grid_limits);
    if(c.nx<1||c.ny<1||c.nz<1||c.pml<1||c.pml>64)
        throw std::invalid_argument("Enter positive X/Y/Z counts and CPML in 1..64 before estimating");
    if(c.rx<1||c.ry<1||std::int64_t(c.rx)*c.ry>4096||c.steps<1||c.steps>1000000)
        throw std::invalid_argument("Complete receiver counts and run step limit before estimating");
    GridMemoryBudget best;
    best.available_bytes=free_bytes>std::numeric_limits<std::uint64_t>::max()-reclaimable_solver_bytes?
        std::numeric_limits<std::uint64_t>::max():free_bytes+reclaimable_solver_bytes;
    const auto fixed=grid_budget_display_bytes+grid_budget_reserve_bytes;
    if(best.available_bytes<=fixed)return best;
    best.solver_budget_bytes=best.available_bytes-fixed;
    const std::array<int,3> ratio{c.nx,c.ny,c.nz};const int longest=*std::max_element(ratio.begin(),ratio.end());
    const auto bounded_product=[](const std::array<int,3>& shape){std::uint64_t value=1;
        for(const auto axis:shape)value=std::min<std::uint64_t>(maximum_allocated_points+1,value*std::uint64_t(axis));return value;};
    int low=1,high=maximum_allocated_points;
    while(low<=high){const int length=low+(high-low)/2;std::array<int,3> shape{},allocated{};bool fits=true;
        for(int axis=0;axis<3;++axis){
            shape[axis]=std::max(c.grid_limits.minimum_axis[axis],int(std::int64_t(ratio[axis])*length/longest));
            fits&=shape[axis]<=c.grid_limits.maximum_axis[axis];
            allocated[axis]=shape[axis]+2*int(wave3d::spatial_radius(c.spatial_order))+(axis==2&&c.free_top?c.pml:2*c.pml);}
        const auto points=bounded_product(shape);
        fits&=points<=std::uint64_t(c.grid_limits.maximum_total)&&bounded_product(allocated)<=maximum_allocated_points;
        std::uint64_t bytes=0;
        if(fits){const auto plan=wave3d::estimate_memory({shape[0],shape[1],shape[2],int(wave3d::spatial_radius(c.spatial_order)),c.pml,c.rx*c.ry,c.steps,c.free_top,c.source_kind==1,c.spatial_order});
            bytes=plan.total_device-plan.display_slice;fits=bytes<=best.solver_budget_bytes;}
        if(fits){best.shape=shape;best.points=points;best.solver_bytes=bytes;low=length+1;}else high=length-1;
    }
    if(best.points<std::uint64_t(c.grid_limits.minimum_total)){best.shape={};best.points=best.solver_bytes=0;}
    return best;
}
inline std::uint64_t configured_grid_points(const Config& c){
    if(c.nx<1||c.ny<1||c.nz<1)return 0;
    const auto xy=std::uint64_t(c.nx)*std::uint64_t(c.ny),z=std::uint64_t(c.nz);
    return xy>std::numeric_limits<std::uint64_t>::max()/z?std::numeric_limits<std::uint64_t>::max():xy*z;
}
inline std::array<double,3> configured_grid_extents(const Config& c){
    if(!std::isfinite(c.spacing)||c.spacing<=0||c.nx<1||c.ny<1||c.nz<1)return {};
    return {(double(c.nx)-1)*c.spacing,(double(c.ny)-1)*c.spacing,(double(c.nz)-1)*c.spacing};
}
}
