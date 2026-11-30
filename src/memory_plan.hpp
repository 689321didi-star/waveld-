#pragma once

#include <cstdint>

namespace wave3d {

struct GridSettings {
    int nx = 300;
    int ny = 50;
    int nz = 300;
    int halo = 6;
    int pml = 12;
    int receivers = 150;
    int steps = 2000;
    bool free_surface = true;
    bool surface_traction = false;
    int spatial_order = 12;
};

struct MemoryPlan {
    std::uint64_t allocated_cells = 0;
    std::uint64_t wavefields = 0;
    std::uint64_t coefficients = 0;
    std::uint64_t cpml_compact = 0;
    std::uint64_t cpml_full_volume = 0;
    std::uint64_t display_slice = 0;
    std::uint64_t receiver_traces = 0;
    std::uint64_t receiver_history_host = 0;
    std::uint64_t solver_auxiliary = 0;
    std::uint64_t total_device = 0;
};

MemoryPlan estimate_memory(const GridSettings& settings);

} // namespace wave3d
