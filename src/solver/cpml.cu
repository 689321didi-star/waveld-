#include "wave3d/cuda/cpml.hpp"

#include "wave3d/cuda/cuda_error.hpp"
#include "propagation_precision.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <stdexcept>
#include <type_traits>

namespace wave3d::cuda {
namespace {

constexpr unsigned int threads_per_block = 256;
constexpr std::size_t maximum_block_count = 65535;

__device__ __constant__ PropagationReal derivative_coefficients[6] = {
    160083.0 / 131072.0,
    -12705.0 / 131072.0,
    22869.0 / 1310720.0,
    -5445.0 / 1835008.0,
    847.0 / 2359296.0,
    -63.0 / 2883584.0};

__device__ __constant__ PropagationReal derivative_coefficients_4[2] = {9.0/8.0,-1.0/24.0};
__device__ __constant__ PropagationReal derivative_coefficients_8[4] = {1225.0/1024.0,-245.0/3072.0,49.0/5120.0,-5.0/7168.0};

template<class F> void dispatch_radius(const Grid3D& grid,F&& launch){
    switch(grid.radius()){case 2:launch(std::integral_constant<int,2>{});break;case 4:launch(std::integral_constant<int,4>{});break;default:launch(std::integral_constant<int,6>{});break;}
}

struct KernelGrid {
    std::size_t nx{0};
    std::size_t ny{0};
    std::size_t nz{0};
    std::size_t cell_count{0};
    PropagationReal inverse_dx{PropagationReal{0}};
    PropagationReal inverse_dy{PropagationReal{0}};
    PropagationReal inverse_dz{PropagationReal{0}};
};

[[nodiscard]] KernelGrid make_kernel_grid(const Grid3D& grid) {
    require_valid_grid_geometry(grid);
    if(grid.halo<grid.radius())throw std::invalid_argument("Propagation halo is smaller than spatial radius");
    return {
        grid.allocated_nx(),
        grid.allocated_ny(),
        grid.allocated_nz(),
        grid.allocated_cell_count(),
        PropagationReal{1} / static_cast<PropagationReal>(grid.dx_m),
        PropagationReal{1} / static_cast<PropagationReal>(grid.dy_m),
        PropagationReal{1} / static_cast<PropagationReal>(grid.dz_m)};
}

[[nodiscard]] unsigned int launch_block_count(std::size_t work_items) {
    const auto required = (work_items - 1) / threads_per_block + 1;
    return static_cast<unsigned int>(std::min(required, maximum_block_count));
}

template<int Radius>
__device__ bool in_integer_to_half_range(
    std::size_t coordinate,
    std::size_t extent) {
    return coordinate >= Radius-1 && coordinate < extent - Radius;
}

template<int Radius>
__device__ bool in_half_to_integer_range(
    std::size_t coordinate,
    std::size_t extent) {
    return coordinate >= Radius && coordinate < extent - (Radius-1);
}

template<int Radius>
__device__ PropagationReal derivative(
    const float* field,
    std::size_t target,
    std::size_t stride,
    PropagationReal inverse_spacing,
    bool integer_to_half) {
    PropagationReal value = PropagationReal{0};
#pragma unroll
    for (std::size_t coefficient = 0; coefficient < Radius; ++coefficient) {
        std::size_t positive = 0;
        std::size_t negative = 0;
        if (integer_to_half) {
            positive = target + (coefficient + 1) * stride;
            negative = target - coefficient * stride;
        } else {
            positive = target + coefficient * stride;
            negative = target - (coefficient + 1) * stride;
        }
        const auto weight = Radius==2 ? derivative_coefficients_4[coefficient] : Radius==4 ? derivative_coefficients_8[coefficient] : derivative_coefficients[coefficient];
        value += weight *
                 (static_cast<PropagationReal>(field[positive]) -
                  static_cast<PropagationReal>(field[negative]));
    }
    return value * inverse_spacing;
}

// The private call sites fix the derivative axis; each state slot still owns
// its original compact slab. Reuse the caller's XYZ without re-decoding index.
template<int Axis>
__device__ PropagationReal cpml_correct(
    PropagationReal raw_derivative,
    CompactCpmlMemory memory,
    std::size_t x,
    std::size_t y,
    std::size_t z,
    const DeviceCpmlAxisView& axis,
    std::size_t coordinate,
    bool target_is_half) {
    const float* a = target_is_half ? axis.a_half : axis.a_integer;
    const float* b = target_is_half ? axis.b_half : axis.b_integer;
    const float* inverse_kappa = target_is_half
                                     ? axis.inverse_kappa_half
                                     : axis.inverse_kappa_integer;
    const auto& l = memory.layout;
    if (coordinate < l.lower_begin || coordinate >= l.upper_end ||
        (coordinate >= l.lower_begin + l.lower_count && coordinate < l.upper_begin)) {
        return static_cast<PropagationReal>(inverse_kappa[coordinate]) * raw_derivative + PropagationReal{0};
    }
    const auto lane = coordinate < l.lower_begin + l.lower_count ? coordinate - l.lower_begin
        : l.lower_count + coordinate - l.upper_begin;
    const auto compact_index = Axis == 0 ? lane + l.axis_count * (y + l.ny * z)
        : Axis == 1 ? x + l.nx * (lane + l.axis_count * z)
        : x + l.nx * (y + l.ny * lane);
    const PropagationReal updated = static_cast<PropagationReal>(b[coordinate]) *
                               static_cast<PropagationReal>(memory.values[compact_index]) +
                           static_cast<PropagationReal>(a[coordinate]) * raw_derivative;
    memory.values[compact_index] = static_cast<float>(updated);
    return static_cast<PropagationReal>(inverse_kappa[coordinate]) * raw_derivative +
           static_cast<PropagationReal>(memory.values[compact_index]);
}

template<int Radius, bool RestrictZ = false>
__global__ void update_stresses_cpml_kernel(
    KernelGrid grid,
    const float* vx,
    const float* vy,
    const float* vz,
    float* sxx,
    float* syy,
    float* szz,
    float* sxy,
    float* sxz,
    float* syz,
    const float* lambda,
    const float* mu,
    const float* mu_xy,
    const float* mu_xz,
    const float* mu_yz,
    DeviceCpmlAxisView cpml_x,
    DeviceCpmlAxisView cpml_y,
    DeviceCpmlAxisView cpml_z,
    CompactCpmlMemory memory_dvx_dx,
    CompactCpmlMemory memory_dvy_dy,
    CompactCpmlMemory memory_dvz_dz,
    CompactCpmlMemory memory_dvx_dy,
    CompactCpmlMemory memory_dvy_dx,
    CompactCpmlMemory memory_dvx_dz,
    CompactCpmlMemory memory_dvz_dx,
    CompactCpmlMemory memory_dvy_dz,
    CompactCpmlMemory memory_dvz_dy,
    PropagationReal dt_s,
    std::size_t owned_z_begin = 0,
    std::size_t owned_z_end = 0) {
    const auto start = static_cast<std::size_t>(blockIdx.x) * blockDim.x +
                       threadIdx.x;
    const auto step = static_cast<std::size_t>(blockDim.x) * gridDim.x;
    const auto xy_stride = grid.nx * grid.ny;
    for (auto index = start; index < grid.cell_count; index += step) {
        const auto x = index % grid.nx;
        const auto yz = index / grid.nx;
        const auto y = yz % grid.ny;
        const auto z = yz / grid.ny;
        if constexpr (RestrictZ) {
            if (z < owned_z_begin || z >= owned_z_end) continue;
        }
        const bool x_i2h = in_integer_to_half_range<Radius>(x, grid.nx);
        const bool y_i2h = in_integer_to_half_range<Radius>(y, grid.ny);
        const bool z_i2h = in_integer_to_half_range<Radius>(z, grid.nz);
        const bool x_h2i = in_half_to_integer_range<Radius>(x, grid.nx);
        const bool y_h2i = in_half_to_integer_range<Radius>(y, grid.ny);
        const bool z_h2i = in_half_to_integer_range<Radius>(z, grid.nz);

        if (x_h2i && y_h2i && z_h2i) {
            const PropagationReal dvx_dx = cpml_correct<0>(
                derivative<Radius>(vx, index, 1, grid.inverse_dx, false),
                memory_dvx_dx, x, y, z, cpml_x, x, false);
            const PropagationReal dvy_dy = cpml_correct<1>(
                derivative<Radius>(vy, index, grid.nx, grid.inverse_dy, false),
                memory_dvy_dy, x, y, z, cpml_y, y, false);
            const PropagationReal dvz_dz = cpml_correct<2>(
                derivative<Radius>(vz, index, xy_stride, grid.inverse_dz, false),
                memory_dvz_dz, x, y, z, cpml_z, z, false);
            const PropagationReal lambda_value = lambda[index];
            const PropagationReal mu_value = mu[index];
            sxx[index] = static_cast<float>(
                static_cast<PropagationReal>(sxx[index]) +
                dt_s * ((lambda_value + PropagationReal{2} * mu_value) * dvx_dx +
                        lambda_value * (dvy_dy + dvz_dz)));
            syy[index] = static_cast<float>(
                static_cast<PropagationReal>(syy[index]) +
                dt_s * ((lambda_value + PropagationReal{2} * mu_value) * dvy_dy +
                        lambda_value * (dvx_dx + dvz_dz)));
            szz[index] = static_cast<float>(
                static_cast<PropagationReal>(szz[index]) +
                dt_s * ((lambda_value + PropagationReal{2} * mu_value) * dvz_dz +
                        lambda_value * (dvx_dx + dvy_dy)));
        }
        if (x_i2h && y_i2h) {
            const PropagationReal dvx_dy = cpml_correct<1>(
                derivative<Radius>(vx, index, grid.nx, grid.inverse_dy, true),
                memory_dvx_dy, x, y, z, cpml_y, y, true);
            const PropagationReal dvy_dx = cpml_correct<0>(
                derivative<Radius>(vy, index, 1, grid.inverse_dx, true),
                memory_dvy_dx, x, y, z, cpml_x, x, true);
            sxy[index] = static_cast<float>(
                static_cast<PropagationReal>(sxy[index]) + dt_s * mu_xy[index] *
                    (dvx_dy + dvy_dx));
        }
        if (x_i2h && z_i2h) {
            const PropagationReal dvx_dz = cpml_correct<2>(
                derivative<Radius>(vx, index, xy_stride, grid.inverse_dz, true),
                memory_dvx_dz, x, y, z, cpml_z, z, true);
            const PropagationReal dvz_dx = cpml_correct<0>(
                derivative<Radius>(vz, index, 1, grid.inverse_dx, true),
                memory_dvz_dx, x, y, z, cpml_x, x, true);
            sxz[index] = static_cast<float>(
                static_cast<PropagationReal>(sxz[index]) + dt_s * mu_xz[index] *
                    (dvx_dz + dvz_dx));
        }
        if (y_i2h && z_i2h) {
            const PropagationReal dvy_dz = cpml_correct<2>(
                derivative<Radius>(vy, index, xy_stride, grid.inverse_dz, true),
                memory_dvy_dz, x, y, z, cpml_z, z, true);
            const PropagationReal dvz_dy = cpml_correct<1>(
                derivative<Radius>(vz, index, grid.nx, grid.inverse_dy, true),
                memory_dvz_dy, x, y, z, cpml_y, y, true);
            syz[index] = static_cast<float>(
                static_cast<PropagationReal>(syz[index]) + dt_s * mu_yz[index] *
                    (dvy_dz + dvz_dy));
        }
    }
}

template<int Radius, bool RestrictZ = false>
__global__ void update_velocities_cpml_kernel(
    KernelGrid grid,
    float* vx,
    float* vy,
    float* vz,
    const float* sxx,
    const float* syy,
    const float* szz,
    const float* sxy,
    const float* sxz,
    const float* syz,
    const float* buoyancy_x,
    const float* buoyancy_y,
    const float* buoyancy_z,
    DeviceCpmlAxisView cpml_x,
    DeviceCpmlAxisView cpml_y,
    DeviceCpmlAxisView cpml_z,
    CompactCpmlMemory memory_dsxx_dx,
    CompactCpmlMemory memory_dsxy_dy,
    CompactCpmlMemory memory_dsxz_dz,
    CompactCpmlMemory memory_dsxy_dx,
    CompactCpmlMemory memory_dsyy_dy,
    CompactCpmlMemory memory_dsyz_dz,
    CompactCpmlMemory memory_dsxz_dx,
    CompactCpmlMemory memory_dsyz_dy,
    CompactCpmlMemory memory_dszz_dz,
    PropagationReal dt_s,
    std::size_t owned_z_begin = 0,
    std::size_t owned_z_end = 0) {
    const auto start = static_cast<std::size_t>(blockIdx.x) * blockDim.x +
                       threadIdx.x;
    const auto step = static_cast<std::size_t>(blockDim.x) * gridDim.x;
    const auto xy_stride = grid.nx * grid.ny;
    for (auto index = start; index < grid.cell_count; index += step) {
        const auto x = index % grid.nx;
        const auto yz = index / grid.nx;
        const auto y = yz % grid.ny;
        const auto z = yz / grid.ny;
        if constexpr (RestrictZ) {
            if (z < owned_z_begin || z >= owned_z_end) continue;
        }
        const bool x_i2h = in_integer_to_half_range<Radius>(x, grid.nx);
        const bool y_i2h = in_integer_to_half_range<Radius>(y, grid.ny);
        const bool z_i2h = in_integer_to_half_range<Radius>(z, grid.nz);
        const bool x_h2i = in_half_to_integer_range<Radius>(x, grid.nx);
        const bool y_h2i = in_half_to_integer_range<Radius>(y, grid.ny);
        const bool z_h2i = in_half_to_integer_range<Radius>(z, grid.nz);

        if (x_i2h && y_h2i && z_h2i) {
            const PropagationReal dsxx_dx = cpml_correct<0>(
                derivative<Radius>(sxx, index, 1, grid.inverse_dx, true),
                memory_dsxx_dx, x, y, z, cpml_x, x, true);
            const PropagationReal dsxy_dy = cpml_correct<1>(
                derivative<Radius>(sxy, index, grid.nx, grid.inverse_dy, false),
                memory_dsxy_dy, x, y, z, cpml_y, y, false);
            const PropagationReal dsxz_dz = cpml_correct<2>(
                derivative<Radius>(sxz, index, xy_stride, grid.inverse_dz, false),
                memory_dsxz_dz, x, y, z, cpml_z, z, false);
            vx[index] = static_cast<float>(
                static_cast<PropagationReal>(vx[index]) + dt_s * buoyancy_x[index] *
                    (dsxx_dx + dsxy_dy + dsxz_dz));
        }
        if (x_h2i && y_i2h && z_h2i) {
            const PropagationReal dsxy_dx = cpml_correct<0>(
                derivative<Radius>(sxy, index, 1, grid.inverse_dx, false),
                memory_dsxy_dx, x, y, z, cpml_x, x, false);
            const PropagationReal dsyy_dy = cpml_correct<1>(
                derivative<Radius>(syy, index, grid.nx, grid.inverse_dy, true),
                memory_dsyy_dy, x, y, z, cpml_y, y, true);
            const PropagationReal dsyz_dz = cpml_correct<2>(
                derivative<Radius>(syz, index, xy_stride, grid.inverse_dz, false),
                memory_dsyz_dz, x, y, z, cpml_z, z, false);
            vy[index] = static_cast<float>(
                static_cast<PropagationReal>(vy[index]) + dt_s * buoyancy_y[index] *
                    (dsxy_dx + dsyy_dy + dsyz_dz));
        }
        if (x_h2i && y_h2i && z_i2h) {
            const PropagationReal dsxz_dx = cpml_correct<0>(
                derivative<Radius>(sxz, index, 1, grid.inverse_dx, false),
                memory_dsxz_dx, x, y, z, cpml_x, x, false);
            const PropagationReal dsyz_dy = cpml_correct<1>(
                derivative<Radius>(syz, index, grid.nx, grid.inverse_dy, false),
                memory_dsyz_dy, x, y, z, cpml_y, y, false);
            const PropagationReal dszz_dz = cpml_correct<2>(
                derivative<Radius>(szz, index, xy_stride, grid.inverse_dz, true),
                memory_dszz_dz, x, y, z, cpml_z, z, true);
            vz[index] = static_cast<float>(
                static_cast<PropagationReal>(vz[index]) + dt_s * buoyancy_z[index] *
                    (dsxz_dx + dsyz_dy + dszz_dz));
        }
    }
}

void require_cpml_device_inputs(
    const DeviceElasticWavefield& wavefield,
    const DeviceElasticCoefficients& coefficients,
    const DeviceCpmlProfile& profile,
    const DeviceCpmlState& state) {
    if (!same_grid_geometry(wavefield.grid(), coefficients.grid()) ||
        !same_grid_geometry(wavefield.grid(), profile.grid()) ||
        !same_grid_geometry(wavefield.grid(), state.grid()) || !state.matches_sides(profile.sides())) {
        throw std::invalid_argument("CUDA CPML inputs must use one exact grid");
    }
    if (!std::isfinite(profile.dt_s()) || !(profile.dt_s() > 0.0)) {
        throw std::invalid_argument("CUDA CPML dt must be finite and positive");
    }
}

} // namespace

void update_elastic_stresses_cpml(
    DeviceElasticWavefield& wavefield,
    const DeviceElasticCoefficients& coefficients,
    const DeviceCpmlProfile& profile,
    DeviceCpmlState& state) {
    require_cpml_device_inputs(wavefield, coefficients, profile, state);
    const auto grid = make_kernel_grid(wavefield.grid_);
    dispatch_radius(wavefield.grid_,[&](auto radius){
    update_stresses_cpml_kernel<decltype(radius)::value><<<
        launch_block_count(grid.cell_count),
        threads_per_block>>>(
        grid,
        wavefield.vx_m_s_.get(), wavefield.vy_m_s_.get(),
        wavefield.vz_m_s_.get(), wavefield.sxx_pa_.get(),
        wavefield.syy_pa_.get(), wavefield.szz_pa_.get(),
        wavefield.sxy_pa_.get(), wavefield.sxz_pa_.get(),
        wavefield.syz_pa_.get(), coefficients.lambda_pa_->get(),
        coefficients.shear_modulus_pa_->get(),
        coefficients.shear_modulus_xy_pa_->get(),
        coefficients.shear_modulus_xz_pa_->get(),
        coefficients.shear_modulus_yz_pa_->get(), profile.axis(0),
        profile.axis(1), profile.axis(2),
        state.memory(0), state.memory(1),
        state.memory(2), state.memory(3),
        state.memory(4), state.memory(5),
        state.memory(6), state.memory(7),
        state.memory(8), profile.dt_s());
    });
    check_last_launch("update_stresses_cpml_kernel launch");
}

void update_elastic_velocities_cpml(
    DeviceElasticWavefield& wavefield,
    const DeviceElasticCoefficients& coefficients,
    const DeviceCpmlProfile& profile,
    DeviceCpmlState& state) {
    require_cpml_device_inputs(wavefield, coefficients, profile, state);
    const auto grid = make_kernel_grid(wavefield.grid_);
    dispatch_radius(wavefield.grid_,[&](auto radius){
    update_velocities_cpml_kernel<decltype(radius)::value><<<
        launch_block_count(grid.cell_count),
        threads_per_block>>>(
        grid,
        wavefield.vx_m_s_.get(), wavefield.vy_m_s_.get(),
        wavefield.vz_m_s_.get(), wavefield.sxx_pa_.get(),
        wavefield.syy_pa_.get(), wavefield.szz_pa_.get(),
        wavefield.sxy_pa_.get(), wavefield.sxz_pa_.get(),
        wavefield.syz_pa_.get(), coefficients.buoyancy_x_m3_kg_->get(),
        coefficients.buoyancy_y_m3_kg_->get(),
        coefficients.buoyancy_z_m3_kg_->get(), profile.axis(0),
        profile.axis(1), profile.axis(2),
        state.memory(9), state.memory(10),
        state.memory(11), state.memory(12),
        state.memory(13), state.memory(14),
        state.memory(15), state.memory(16),
        state.memory(17), profile.dt_s());
    });
    check_last_launch("update_velocities_cpml_kernel launch");
}

void update_elastic_stresses_cpml_z_slab(
    DeviceElasticWavefield& wavefield,
    const DeviceElasticCoefficients& coefficients,
    const DeviceCpmlProfile& profile,
    DeviceCpmlState& state,
    std::size_t owned_z_begin,
    std::size_t owned_z_end) {
    if (owned_z_begin >= owned_z_end || owned_z_end > wavefield.grid().allocated_nz())
        throw std::invalid_argument("Invalid Z slab ownership interval");
    require_cpml_device_inputs(wavefield, coefficients, profile, state);
    const auto grid = make_kernel_grid(wavefield.grid_);
    dispatch_radius(wavefield.grid_,[&](auto radius){
    update_stresses_cpml_kernel<decltype(radius)::value, true><<<
        launch_block_count(grid.cell_count),
        threads_per_block>>>(
        grid,
        wavefield.vx_m_s_.get(), wavefield.vy_m_s_.get(),
        wavefield.vz_m_s_.get(), wavefield.sxx_pa_.get(),
        wavefield.syy_pa_.get(), wavefield.szz_pa_.get(),
        wavefield.sxy_pa_.get(), wavefield.sxz_pa_.get(),
        wavefield.syz_pa_.get(), coefficients.lambda_pa_->get(),
        coefficients.shear_modulus_pa_->get(),
        coefficients.shear_modulus_xy_pa_->get(),
        coefficients.shear_modulus_xz_pa_->get(),
        coefficients.shear_modulus_yz_pa_->get(), profile.axis(0),
        profile.axis(1), profile.axis(2),
        state.memory(0), state.memory(1),
        state.memory(2), state.memory(3),
        state.memory(4), state.memory(5),
        state.memory(6), state.memory(7),
        state.memory(8), profile.dt_s(), owned_z_begin, owned_z_end);
    });
    check_last_launch("update_stresses_cpml_kernel launch");
}

void update_elastic_velocities_cpml_z_slab(
    DeviceElasticWavefield& wavefield,
    const DeviceElasticCoefficients& coefficients,
    const DeviceCpmlProfile& profile,
    DeviceCpmlState& state,
    std::size_t owned_z_begin,
    std::size_t owned_z_end) {
    if (owned_z_begin >= owned_z_end || owned_z_end > wavefield.grid().allocated_nz())
        throw std::invalid_argument("Invalid Z slab ownership interval");
    require_cpml_device_inputs(wavefield, coefficients, profile, state);
    const auto grid = make_kernel_grid(wavefield.grid_);
    dispatch_radius(wavefield.grid_,[&](auto radius){
    update_velocities_cpml_kernel<decltype(radius)::value, true><<<
        launch_block_count(grid.cell_count),
        threads_per_block>>>(
        grid,
        wavefield.vx_m_s_.get(), wavefield.vy_m_s_.get(),
        wavefield.vz_m_s_.get(), wavefield.sxx_pa_.get(),
        wavefield.syy_pa_.get(), wavefield.szz_pa_.get(),
        wavefield.sxy_pa_.get(), wavefield.sxz_pa_.get(),
        wavefield.syz_pa_.get(), coefficients.buoyancy_x_m3_kg_->get(),
        coefficients.buoyancy_y_m3_kg_->get(),
        coefficients.buoyancy_z_m3_kg_->get(), profile.axis(0),
        profile.axis(1), profile.axis(2),
        state.memory(9), state.memory(10),
        state.memory(11), state.memory(12),
        state.memory(13), state.memory(14),
        state.memory(15), state.memory(16),
        state.memory(17), profile.dt_s(), owned_z_begin, owned_z_end);
    });
    check_last_launch("update_velocities_cpml_kernel launch");
}

void advance_elastic_cpml_step(
    DeviceElasticWavefield& wavefield,
    const DeviceElasticCoefficients& coefficients,
    const DeviceMomentTensorSource& source,
    const DeviceReceiverSet& receivers,
    DeviceReceiverTraces& traces,
    const DeviceCpmlProfile& profile,
    DeviceCpmlState& state,
    std::size_t step_index_n) {
    if (step_index_n >= traces.sample_count()) {
        throw std::out_of_range("CUDA CPML step is outside trace storage");
    }
    require_cpml_device_inputs(wavefield, coefficients, profile, state);
    if (!same_grid_geometry(wavefield.grid(), source.grid()) ||
        !same_grid_geometry(wavefield.grid(), receivers.grid()) ||
        receivers.receiver_count() != traces.receiver_count()) {
        throw std::invalid_argument(
            "CUDA CPML step source/receiver inputs do not match");
    }
    if (traces.dt_s() != profile.dt_s()) {
        throw std::invalid_argument("CUDA CPML trace dt does not match profile");
    }

    update_elastic_stresses_cpml(wavefield, coefficients, profile, state);
    inject_moment_tensor_source(
        wavefield, source, step_index_n, profile.dt_s());
    update_elastic_velocities_cpml(wavefield, coefficients, profile, state);
    sample_receivers_after_velocity_step(
        wavefield, receivers, traces, step_index_n);
}

} // namespace wave3d::cuda
