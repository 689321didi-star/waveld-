#pragma once
#include "model.hpp"

namespace workbench {
// Bins are anchored at the model origin in world coordinates. Computing their
// offsets locally avoids cancellation of large world XY offsets.
inline std::array<std::int32_t,2> cmp_indices(const wave3d::PhysicalPoint3D& source,
    const wave3d::PhysicalPoint3D& receiver,const std::array<double,2>& widths){
    std::array<std::int32_t,2> result{};
    const double midpoint[]{source.x_m*.5+receiver.x_m*.5,source.y_m*.5+receiver.y_m*.5};
    for(int a=0;a<2;++a){
        if(!std::isfinite(midpoint[a])||!std::isfinite(widths[a])||widths[a]<=0)
            throw std::invalid_argument("CMP coordinates and positive bin widths must be finite");
        const double index=std::floor(midpoint[a]/widths[a])+1;
        if(!std::isfinite(index)||index<std::numeric_limits<std::int32_t>::min()||index>std::numeric_limits<std::int32_t>::max())
            throw std::overflow_error("CMP bin exceeds signed 32-bit metadata");
        result[1-a]=std::int32_t(index);
    }
    return result;
}
inline wave3d::PhysicalPoint3D world_point(const Record& record,wave3d::PhysicalPoint3D local){
    local.x_m+=record.world_origin[0];local.y_m+=record.world_origin[1];
    if(!std::isfinite(local.x_m)||!std::isfinite(local.y_m)||!std::isfinite(local.z_m))
        throw std::overflow_error("World coordinates are not finite");
    return local;
}
}
