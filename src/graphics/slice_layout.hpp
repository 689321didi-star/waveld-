#pragma once
#include "volume_layout.hpp"
#include <algorithm>
#include <cstddef>
#include <stdexcept>

namespace wave3d::graphics {
inline constexpr std::size_t scalar_slice_max_cells=384ull*384;
inline constexpr std::size_t scalar_slice_max_dimension=2048;

// Slice axes are 0=XY, 1=XZ and 2=YZ. Preserve one pixel per source
// node whenever it fits; duplicate singleton axes into two pixels. Larger
// slices use one common scale, with the shorter axis rounded down, while
// retaining at least two pixels on each axis. Only display caches change.
inline VolumeLayout bounded_slice_layout(VolumeLayout source,int axis){
    (void)source.bytes();
    if(axis<0||axis>2)throw std::invalid_argument("Slice axis must be XY, XZ or YZ");
    const std::size_t width=(std::max)(std::size_t(2),axis==2?source.ny:source.nx);
    const std::size_t height=(std::max)(std::size_t(2),axis==0?source.ny:source.nz);
    const VolumeLayout native{width,height,1};
    // Validating source.bytes() leaves room for both singleton duplications,
    // so this product, and shorter*candidate below, cannot overflow size_t.
    const auto native_cells=native.cells();
    if(width<=scalar_slice_max_dimension&&height<=scalar_slice_max_dimension&&native_cells<=scalar_slice_max_cells)
        return native;

    const auto longer=(std::max)(width,height),shorter=(std::min)(width,height);
    const auto scaled_shorter=[&](std::size_t candidate){
        return (std::max)(std::size_t(2),shorter*candidate/longer);
    };
    // Search integer long-axis lengths instead of floating point ratios.
    // This preserves exact budget-edge shapes and is symmetric under axis
    // transposition, even for extremely long or singleton source axes.
    std::size_t lower=2,upper=(std::min)(longer,scalar_slice_max_dimension);
    while(lower<upper){
        const auto candidate=lower+(upper-lower+1)/2;
        if(candidate*scaled_shorter(candidate)<=scalar_slice_max_cells)lower=candidate;
        else upper=candidate-1;
    }
    const auto small=scaled_shorter(lower);
    return width>=height?VolumeLayout{lower,small,1}:VolumeLayout{small,lower,1};
}
} // namespace wave3d::graphics
