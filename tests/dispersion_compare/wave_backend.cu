// Test adapter only: production kernels and material preparation are reused
// unchanged. Periodic halos and the shared discrete source belong to this
// comparison, not to the application's boundary/source implementations.
#include "experiment.hpp"
#include "test_cuda.cuh"
#include "wave3d/cuda/elastic_propagator.hpp"
#include "wave3d/model/elastic_coefficients.hpp"
#include "wave3d/model/physical_model.hpp"

#include <chrono>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <vector>

namespace matched_dispersion {
namespace {
void require_uniform_bits(const std::vector<float>& values,float expected,
                          const char* message){
    for(const float value:values)
        if(std::memcmp(&value,&expected,sizeof(float)))
            throw std::runtime_error(message);
}
}

Result run_wave3d(const Spec& spec,const std::vector<float>& source){
    if(spec.nx<=0||spec.ny<=0||spec.nz<=0||spec.steps<=0||
       !std::isfinite(spec.spacing)||spec.spacing<=0||
       !std::isfinite(spec.dt)||spec.dt<=0)
        throw std::invalid_argument("Invalid Wave3D comparison dimensions or clock");
    const Layout layout{spec.nx,spec.ny,spec.nz,6};
    const wave3d::Grid3D grid{
        std::size_t(spec.nx),std::size_t(spec.ny),std::size_t(spec.nz),
        float(spec.spacing),float(spec.spacing),float(spec.spacing),6,{},{},{}};
    // Preparing the real model also checks Vp/Vs/rho. All allocated material
    // cells, including ghosts, must have exactly the same float values as
    // the independent V2 adapter; otherwise this is not a matched medium.
    auto coefficients=[&]{
        const auto model=wave3d::make_homogeneous_model(
            grid,{spec.vp,spec.vs,spec.density});
        const auto host=wave3d::prepare_elastic_coefficients(model);
        require_uniform_bits(host.lambda_pa,spec.lambda(),"Wave3D lambda differs from the shared medium");
        require_uniform_bits(host.shear_modulus_pa,spec.mu(),"Wave3D mu differs from the shared medium");
        for(const auto* values:{&host.buoyancy_x_m3_kg,&host.buoyancy_y_m3_kg,&host.buoyancy_z_m3_kg})
            require_uniform_bits(*values,spec.buoyancy(),"Wave3D buoyancy differs from the shared medium");
        for(const auto* values:{&host.shear_modulus_xy_pa,&host.shear_modulus_xz_pa,&host.shear_modulus_yz_pa})
            require_uniform_bits(*values,spec.mu(),"Wave3D staggered mu differs from the shared medium");
        return wave3d::cuda::DeviceElasticCoefficients(host);
    }(); // Release the redundant host model and coefficient arrays now.
    wave3d::cuda::DeviceElasticWavefield wavefield(grid); // Zero initial state.
    const auto view=wavefield.const_view();
    // The owner above is non-const and exclusively belongs to this fixture.
    // Its const view normally supports read-only observers; the casts here
    // expose only this test owner's storage to the common source/halo code.
    // No production observer or solver API gains a mutable field accessor.
    const Fields fields{{
        const_cast<float*>(view.vx_m_s.data()),
        const_cast<float*>(view.vy_m_s.data()),
        const_cast<float*>(view.vz_m_s.data()),
        const_cast<float*>(view.sxx_pa.data()),
        const_cast<float*>(view.syy_pa.data()),
        const_cast<float*>(view.szz_pa.data()),
        const_cast<float*>(view.sxy_pa.data()),
        const_cast<float*>(view.sxz_pa.data()),
        const_cast<float*>(view.syz_pa.data())}};
    SharedRun run(layout,spec,source);run.bind(fields);
    check(cudaDeviceSynchronize(),"prepare matched Wave3D run");
    const auto started=std::chrono::steady_clock::now();
    for(int step=0;step<spec.steps;++step){
        wave3d::cuda::update_elastic_stresses(wavefield,coefficients,spec.dt);
        run.inject(step);
        run.periodic(3,6);
        wave3d::cuda::update_elastic_velocities(wavefield,coefficients,spec.dt);
        run.periodic(0,3);
        run.sample(step);
    }
    check(cudaDeviceSynchronize(),"finish matched Wave3D stepping");
    const double seconds=std::chrono::duration<double>(
        std::chrono::steady_clock::now()-started).count();
    return run.finish(seconds,wavefield.bytes()+coefficients.bytes());
}
} // namespace matched_dispersion
