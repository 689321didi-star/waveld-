#pragma once
#include "wave3d/core/coordinates.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <stdexcept>

namespace wave3d {
inline constexpr std::size_t material_volume_budget=64ull*1024*1024;
// 128 MiB shared display budget: 8.4375 MiB slices, 9 MiB volume
// output, 1 MiB auxiliary storage, and this RG32F PBO/texture pair.
inline constexpr std::size_t scalar_volume_pair_budget=109ull*1024*1024+576ull*1024;

// Display-cache dimensions only: these never change the solver or physical model.
struct VolumeLayout {
    std::size_t nx,ny,nz;
    std::size_t cells() const {
        if(!nx||!ny||!nz)throw std::invalid_argument("Volume dimensions must be positive");
        const auto maximum=std::numeric_limits<std::size_t>::max();
        if(nx>maximum/ny||nx*ny>maximum/nz)throw std::overflow_error("Volume cell count overflows size_t");
        return nx*ny*nz;
    }
    std::size_t bytes() const {
        static_assert(sizeof(float)==4,"Material cache requires float32");
        const auto count=cells();
        if(count>std::numeric_limits<std::size_t>::max()/sizeof(float))throw std::overflow_error("Volume byte count overflows size_t");
        return count*sizeof(float);
    }
};

// Metadata for one selected display domain. The CPML domain excludes halo;
// physical_offset is measured in source-domain nodes, never allocated cells.
// Bounds use node endpoints because volume sampling preserves first/last
// nodes. A singleton source axis always samples its only node over [0,1].
struct VolumeDisplayDomain {
    VolumeLayout layout{};
    std::array<std::size_t,3> physical_offset{};
    std::array<double,3> physical_low{},physical_high{};
};
inline VolumeDisplayDomain volume_display_domain(const Grid3D& grid,bool include_boundaries=false){
    require_valid_grid_geometry(grid);
    const std::array<std::size_t,3> physical{grid.nx,grid.ny,grid.nz};
    const std::array<AxisBoundary,3> boundaries{grid.x_boundary,grid.y_boundary,grid.z_boundary};
    std::array<std::size_t,3> dimensions=physical;
    VolumeDisplayDomain result;
    for(std::size_t axis=0;axis<3;++axis){
        if(include_boundaries){
            result.physical_offset[axis]=boundaries[axis].lower_absorbing;
            dimensions[axis]=detail::checked_size_add(
                detail::checked_size_add(physical[axis],boundaries[axis].lower_absorbing,"Display domain dimension overflow"),
                boundaries[axis].upper_absorbing,"Display domain dimension overflow");
        }
        if(dimensions[axis]>1){
            const auto offset=result.physical_offset[axis];
            result.physical_low[axis]=double(offset)/double(dimensions[axis]-1);
            result.physical_high[axis]=double(offset+physical[axis]-1)/double(dimensions[axis]-1);
        }else{result.physical_low[axis]=0;result.physical_high[axis]=1;}
    }
    result.layout={dimensions[0],dimensions[1],dimensions[2]};
    (void)result.layout.bytes();
    return result;
}

inline VolumeLayout material_volume_layout(std::size_t nx,std::size_t ny,std::size_t nz,
                                           std::size_t budget=material_volume_budget){
    const VolumeLayout source{nx,ny,nz};
    const auto source_bytes=source.bytes();
    if(!budget)throw std::invalid_argument("Material cache budget must be positive");
    const VolumeLayout minimum{std::min(std::size_t(2),nx),std::min(std::size_t(2),ny),std::min(std::size_t(2),nz)};
    if(minimum.bytes()>budget)throw std::invalid_argument("Material cache budget cannot preserve volume endpoints");
    if(source_bytes<=budget)return source;
    const auto scaled=[&](double ratio){
        const auto axis=[&](std::size_t count){
            if(count<=2)return count;
            return std::clamp(std::size_t(std::floor(double(count)*ratio)),std::size_t(2),count);
        };
        return VolumeLayout{axis(nx),axis(ny),axis(nz)};
    };
    // A common ratio preserves shape. Bisection also handles axes fixed at 1/2
    // without an unbounded per-cell decrement loop for very long thin models.
    double lower=0,upper=1;
    VolumeLayout result=minimum;
    for(int iteration=0;iteration<80;++iteration){
        const double ratio=lower+(upper-lower)*.5;
        if(ratio==lower||ratio==upper)break;
        const auto candidate=scaled(ratio);
        if(candidate.bytes()<=budget){lower=ratio;result=candidate;}
        else upper=ratio;
    }
    if(result.bytes()>budget)throw std::logic_error("Material cache dimensions exceed their byte budget");
    return result;
}

// Read one target node from source float32 data, with X varying fastest.
// Endpoint alignment retains the physical box. A singleton target axis uses
// source index zero. The caller owns source.cells() readable floats; no copy or
// full target-volume allocation is performed here.
inline float sample_material_volume(const float* values,VolumeLayout source,
                                    std::size_t x,std::size_t y,std::size_t z,VolumeLayout target){
    (void)source.bytes();(void)target.bytes();
    if(!values)throw std::invalid_argument("Material source pointer is null");
    if(x>=target.nx||y>=target.ny||z>=target.nz)throw std::out_of_range("Material target index is outside its volume");
    const auto index=[&](std::size_t ix,std::size_t iy,std::size_t iz){return ix+source.nx*(iy+source.ny*iz);};
    if(source.nx==target.nx&&source.ny==target.ny&&source.nz==target.nz)return values[index(x,y,z)];
    struct Axis {std::size_t first,last;double fraction;};
    const auto axis=[](std::size_t at,std::size_t from,std::size_t to){
        if(from==1||to==1||at==0)return Axis{0,0,0};
        if(at==to-1)return Axis{from-1,from-1,0};
        const double position=double(at)*double(from-1)/double(to-1);
        const auto first=std::min(std::size_t(position),from-1);
        return Axis{first,std::min(first+1,from-1),first==from-1?0.0:position-double(first)};
    };
    const auto ax=axis(x,source.nx,target.nx),ay=axis(y,source.ny,target.ny),az=axis(z,source.nz,target.nz);
    if(ax.fraction==0&&ay.fraction==0&&az.fraction==0)return values[index(ax.first,ay.first,az.first)];
    double result=0;
    for(int dz=0;dz<2;++dz)for(int dy=0;dy<2;++dy)for(int dx=0;dx<2;++dx){
        const double weight=(dx?ax.fraction:1-ax.fraction)*(dy?ay.fraction:1-ay.fraction)*(dz?az.fraction:1-az.fraction);
        if(weight!=0)result+=double(values[index(dx?ax.last:ax.first,dy?ay.last:ay.first,dz?az.last:az.first)])*weight;
    }
    return float(result);
}

// Construct once per upload, then sample directly from the physical property.
// Only this small metadata/pointer view is retained: no extended property
// volume is built on either CPU or GPU. Grid and byte-count validation happen
// once rather than once per voxel in a potentially multi-million-node cache.
class MaterialDomainSampler {
public:
    MaterialDomainSampler(const float* values,const Grid3D& grid,VolumeLayout target)
        :values_(values),source_{grid.nx,grid.ny,grid.nz},target_(target),domain_(volume_display_domain(grid,true)){
        (void)source_.bytes();(void)target_.bytes();
        if(!values_)throw std::invalid_argument("Material source pointer is null");
    }
    float sample(std::size_t x,std::size_t y,std::size_t z)const{
        if(x>=target_.nx||y>=target_.ny||z>=target_.nz)
            throw std::out_of_range("Material target index is outside its volume");
        const auto ax=axis(x,source_.nx,domain_.layout.nx,domain_.physical_offset[0],target_.nx);
        const auto ay=axis(y,source_.ny,domain_.layout.ny,domain_.physical_offset[1],target_.ny);
        const auto az=axis(z,source_.nz,domain_.layout.nz,domain_.physical_offset[2],target_.nz);
        if(ax.fraction==0&&ay.fraction==0&&az.fraction==0)return values_[index(ax.first,ay.first,az.first)];
        double result=0;
        for(int dz=0;dz<2;++dz)for(int dy=0;dy<2;++dy)for(int dx=0;dx<2;++dx){
            const double weight=(dx?ax.fraction:1-ax.fraction)*(dy?ay.fraction:1-ay.fraction)*(dz?az.fraction:1-az.fraction);
            if(weight!=0)result+=double(values_[index(dx?ax.last:ax.first,dy?ay.last:ay.first,dz?az.last:az.first)])*weight;
        }
        return float(result);
    }
    float sample_linear(std::size_t index)const{
        if(index>=target_.nx*target_.ny*target_.nz)
            throw std::out_of_range("Material target index is outside its volume");
        return sample(index%target_.nx,(index/target_.nx)%target_.ny,index/(target_.nx*target_.ny));
    }
    const VolumeDisplayDomain& domain()const noexcept{return domain_;}
private:
    struct Axis {std::size_t first,last;double fraction;};
    static Axis axis(std::size_t at,std::size_t physical,std::size_t domain_count,std::size_t offset,std::size_t to){
        const double domain_position=to<=1?0.0:at==to-1?double(domain_count-1):double(at)*double(domain_count-1)/double(to-1);
        const double position=std::clamp(domain_position-double(offset),0.0,double(physical-1));
        const auto first=std::min(std::size_t(position),physical-1);
        return{first,std::min(first+1,physical-1),first==physical-1?0.0:position-double(first)};
    }
    std::size_t index(std::size_t x,std::size_t y,std::size_t z)const noexcept{return x+source_.nx*(y+source_.ny*z);}
    const float* values_;
    VolumeLayout source_,target_;
    VolumeDisplayDomain domain_;
};
// Convenience function for single samples. Repeated uploads should construct
// MaterialDomainSampler once and use sample()/sample_linear() for each node.
inline float sample_material_domain(const float* values,const Grid3D& grid,
                                    std::size_t x,std::size_t y,std::size_t z,VolumeLayout target){
    return MaterialDomainSampler(values,grid,target).sample(x,y,z);
}
}
