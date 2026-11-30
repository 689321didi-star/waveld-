#pragma once

#include "wave3d/core/grid.hpp"
#include <array>

namespace wave3d {

// Union of integer/half profile support intersected with the reference
// selected-order derivative target ranges. Retains the fringe actually updated
// in ghost coordinates without storing unreachable outer ghost planes.
struct CpmlSlabLayout {
    std::size_t nx{}, ny{}, nz{};
    std::size_t lower_begin{}, lower_count{}, upper_begin{}, upper_end{}, axis_count{}, cells{};
    int axis{};
};

inline CpmlSlabLayout make_cpml_slab_layout(
    const Grid3D& grid, int axis, bool lower, bool upper) {
    if (axis < 0 || axis > 2) throw std::invalid_argument("Invalid CPML axis");
    const std::array<std::size_t, 3> allocated{
        grid.allocated_nx(), grid.allocated_ny(), grid.allocated_nz()};
    const std::array<std::size_t, 3> physical{grid.nx, grid.ny, grid.nz};
    const std::array<std::size_t, 3> origin{
        grid.physical_origin_x(), grid.physical_origin_y(), grid.physical_origin_z()};
    CpmlSlabLayout result{};
    result.nx = allocated[0]; result.ny = allocated[1]; result.nz = allocated[2];
    result.axis = axis;
    const auto radius=grid.radius();result.lower_begin=radius-1;
    if (grid.halo < radius) throw std::invalid_argument("CPML requires halo >= spatial radius");
    result.lower_count = lower ? origin[axis] - result.lower_begin : 0;
    result.upper_end = allocated[axis] - (radius-1);
    // Half-grid profile starts absorbing at the last physical integer cell.
    result.upper_begin = upper ? origin[axis] + physical[axis] - 1 : result.upper_end;
    result.axis_count = result.lower_count + result.upper_end - result.upper_begin;
    auto compact = allocated;
    compact[axis] = result.axis_count;
    result.cells = detail::checked_size_product(
        detail::checked_size_product(compact[0], compact[1], "CPML slab overflow"),
        compact[2], "CPML slab overflow");
    return result;
}
} // namespace wave3d
