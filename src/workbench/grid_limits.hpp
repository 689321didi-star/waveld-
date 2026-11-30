#pragma once
#include <array>
#include <algorithm>
#include <cstdint>
#include <stdexcept>

namespace workbench {
inline constexpr int minimum_axis_points=12;
inline constexpr int maximum_allocated_points=64*1024*1024;
struct GridLimits {
    std::array<int,3> minimum_axis{12,12,12};
    std::array<int,3> maximum_axis{maximum_allocated_points,maximum_allocated_points,maximum_allocated_points};
    int minimum_total=12*12*12,maximum_total=maximum_allocated_points;
    friend bool operator==(const GridLimits& a,const GridLimits& b){return a.minimum_axis==b.minimum_axis&&a.maximum_axis==b.maximum_axis&&a.minimum_total==b.minimum_total&&a.maximum_total==b.maximum_total;}
    friend bool operator!=(const GridLimits& a,const GridLimits& b){return !(a==b);}
};
inline void validate_grid_limits(const GridLimits& limits){
    const auto require=[](bool value,const char* message){if(!value)throw std::invalid_argument(message);};
    require(limits.minimum_total>=12*12*12&&limits.maximum_total>=limits.minimum_total&&limits.maximum_total<=maximum_allocated_points,
        "Total point limits must satisfy 1728 <= minimum <= maximum <= 67108864");
    std::int64_t smallest=1,largest=1;
    for(int axis=0;axis<3;++axis){require(limits.minimum_axis[axis]>=minimum_axis_points&&limits.maximum_axis[axis]>=limits.minimum_axis[axis]&&limits.maximum_axis[axis]<=maximum_allocated_points,
            "Axis point limits must satisfy 12 <= minimum <= maximum <= 67108864");
        // Only intersection with the hard total budget matters. Saturate the
        // products to avoid overflow even while the user edits invalid ranges.
        smallest=std::min<std::int64_t>(maximum_allocated_points+1,smallest*limits.minimum_axis[axis]);
        largest=std::min<std::int64_t>(maximum_allocated_points,largest*limits.maximum_axis[axis]);}
    require(smallest<=limits.maximum_total&&largest>=limits.minimum_total,"Axis and total point limits have no common grid size");
}
}
