#pragma once
#include "wave3d/core/grid.hpp"
#include <array>
#include <algorithm>
#include <cmath>

namespace workbench {
// Slice axes: 0=XY, 1=XZ, 2=YZ. All coordinates are physical-grid indices.
struct SliceGeometry {
    int horizontal,vertical,normal;
    std::array<double,3> last,lower,upper;
};
inline SliceGeometry slice_geometry(const wave3d::Grid3D& g,int axis){
    return {axis==2?1:0,axis==0?1:2,axis==0?2:axis==1?1:0,
        {double(g.nx-1),double(g.ny-1),double(g.nz-1)},
        {-double(g.x_boundary.lower_absorbing),-double(g.y_boundary.lower_absorbing),-double(g.z_boundary.lower_absorbing)},
        {double(g.nx-1+g.x_boundary.upper_absorbing),double(g.ny-1+g.y_boundary.upper_absorbing),double(g.nz-1+g.z_boundary.upper_absorbing)}};
}
inline int slice_layer(float fraction,int count){return std::clamp(int(fraction*(count-1)),0,count-1);}
inline float slice_fraction(int layer,int count){
    // Keep truncation in the existing GPU sampler on the selected integer layer.
    return std::nextafter(float(layer)/float(count-1),1.f);
}
inline bool intersects_slice(double normal_index,int layer){
    return std::isfinite(normal_index)&&std::floor(normal_index+.5)==layer;
}
}
