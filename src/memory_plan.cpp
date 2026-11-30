#include "memory_plan.hpp"
#include "wave3d/core/compact_cpml.hpp"

#include <algorithm>

namespace wave3d {

MemoryPlan estimate_memory(const GridSettings& s) {
    // Conservative UI budget; the session also checks its exact persistent arrays.
    const auto nx = static_cast<std::uint64_t>(std::max(1, s.nx));
    const auto ny = static_cast<std::uint64_t>(std::max(1, s.ny));
    const auto nz = static_cast<std::uint64_t>(std::max(1, s.nz));
    const auto h = static_cast<std::uint64_t>(std::max(0, s.halo));
    const auto p = static_cast<std::uint64_t>(std::max(0, s.pml));
    const auto ax = nx + 2 * (h + p);
    const auto ay = ny + 2 * (h + p);
    const auto az = nz + 2 * h + (s.free_surface ? p : 2 * p);

    MemoryPlan out;
    out.allocated_cells = ax * ay * az;
    out.wavefields = 9 * out.allocated_cells * sizeof(float);
    out.coefficients = 8 * out.allocated_cells * sizeof(float);
    out.cpml_full_volume = 18 * out.allocated_cells * sizeof(float);

    // Same conservative integer/half support union as the actual solver.
    const Grid3D grid{std::size_t(nx), std::size_t(ny), std::size_t(nz), 1, 1, 1,
        std::size_t(h), {std::size_t(p), std::size_t(p)}, {std::size_t(p), std::size_t(p)},
        {s.free_surface ? 0u : std::size_t(p), std::size_t(p)},s.spatial_order};
    if (p) for (int axis = 0; axis < 3; ++axis)
        out.cpml_compact += 6 * make_cpml_slab_layout(grid, axis,
            axis != 2 || !s.free_surface, true).cells * sizeof(float);

    // Up to four independent visible panels: PBO, RGBA texture, material texture, scalar.
    out.display_slice = 4 * (3 * 384 * 384 * sizeof(std::uint32_t) + sizeof(unsigned int));
    const auto receivers = static_cast<std::uint64_t>(std::max(0, s.receivers));
    const auto steps = static_cast<std::uint64_t>(std::max(0, s.steps));
    out.receiver_traces = receivers * std::min<std::uint64_t>(steps, 256) * 3 * sizeof(float);
    out.receiver_history_host = receivers * steps * 3 * sizeof(float);
    out.solver_auxiliary = 6 * (ax + ay + az) * sizeof(float)
        + receivers * 24 * (sizeof(std::size_t) + sizeof(double))
        + (s.surface_traction ? ax * ay * sizeof(float) : 48 * (sizeof(std::size_t) + sizeof(double)));
    out.total_device = out.wavefields + out.coefficients + out.cpml_compact
        + out.display_slice + out.receiver_traces + out.solver_auxiliary;
    return out;
}

} // namespace wave3d
