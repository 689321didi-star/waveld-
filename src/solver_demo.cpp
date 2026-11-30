#include "solver_demo.hpp"

namespace wave3d {
SolverDemo::SolverDemo() {
    Grid3D grid{32, 24, 32, 10, 10, 10, 6, {8,8}, {8,8}, {0,8}};
    PhysicalModel model;
    model.grid = grid;
    model.vp_m_s.assign(grid.physical_cell_count(), 2500.0f);
    model.vs_m_s.assign(grid.physical_cell_count(), 1250.0f);
    model.density_kg_m3.assign(grid.physical_cell_count(), 2200.0f);
    const auto coefficients = prepare_elastic_coefficients(model);
    const auto source = prepare_moment_tensor_source_stencils(grid,
        prepare_moment_tensor_source(grid, {155,115,120}, 0,
            isotropic_explosion(1e11), {35.0, 0.025, 1.0}));
    std::vector<PhysicalPoint3D> locations;
    for (int x = 0; x < 16; ++x) locations.push_back({10.0 + x * 19.0, 115, 20});
    const auto receivers = prepare_receiver_stencils(grid, prepare_receiver_set(grid, locations));
    const auto profile = prepare_cpml_profile(grid,
        {0.00025, 2500, 35, 1e-3, 2, 1, {true,true,true,true,false,true}});
    session_ = std::make_unique<cuda::CudaForwardSession>(coefficients, source, receivers,
        profile, prepare_traction_free_surface(grid), 1024);
}
}
