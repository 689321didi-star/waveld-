#include "wave3d/cuda/forward_session.hpp"

#include "wave3d/core/checked_size.hpp"
#include "wave3d/cuda/cuda_error.hpp"

#include <algorithm>
#include <stdexcept>

namespace wave3d::cuda {
namespace {

[[nodiscard]] Grid3D validated_session_grid(
    const ElasticCoefficients& coefficients,
    const PreparedMomentTensorSource* source,
    const PreparedSurfaceTraction* load,
    const PreparedReceiverSet& receivers,
    const CpmlProfile& cpml_profile,
    const std::optional<TractionFreeSurface>& free_surface,
    std::size_t total_steps) {
    require_valid_elastic_coefficient_layout(coefficients);
    if((source==nullptr)==(load==nullptr))throw std::invalid_argument("Session requires exactly one physical source type");
    if(source)require_valid_prepared_moment_tensor_source(*source);
    if(load){(void)prepare_surface_traction(load->grid,load->specification);
        if(!free_surface)throw std::invalid_argument("Prescribed surface traction requires a free top, not top CPML");}
    require_valid_prepared_receiver_set(receivers);
    require_valid_cpml_profile(cpml_profile);
    if (total_steps == 0) {
        throw std::invalid_argument(
            "CUDA forward session requires at least one time step");
    }
    const auto& grid = coefficients.grid;
    if (!same_grid_geometry(grid, source?source->grid:load->grid) ||
        !same_grid_geometry(grid, receivers.grid) ||
        !same_grid_geometry(grid, cpml_profile.grid)) {
        throw std::invalid_argument(
            "CUDA forward session inputs must use one exact grid");
    }
    if (free_surface.has_value()) {
        require_valid_traction_free_surface(*free_surface);
        if (!same_grid_geometry(grid, free_surface->grid)) {
            throw std::invalid_argument(
                "CUDA forward session free surface must use the session grid");
        }
        if (cpml_profile.parameters.sides.z_min) {
            throw std::invalid_argument(
                "CUDA forward session free surface requires top CPML disabled");
        }
    } else if (!cpml_profile.parameters.sides.z_min) {
        throw std::invalid_argument(
            "CUDA forward session without a free surface requires top CPML");
    }
    // All persistent CUDA arrays, excluding external renderer resources. Query
    // current free memory so already-created GL allocations are accounted for.
    auto required = DeviceElasticCoefficients::storage_bytes(coefficients);
    const auto add = [&required](std::size_t count, std::size_t bytes) {
        required = detail::checked_size_add(required,
            detail::checked_size_product(count, bytes, "Session memory overflow"), "Session memory overflow");
    };
    add(grid.allocated_cell_count(), 9 * sizeof(float));
    const auto& sides = cpml_profile.parameters.sides;
    for (const auto& layout : {
        make_cpml_slab_layout(grid, 0, sides.x_min, sides.x_max),
        make_cpml_slab_layout(grid, 1, sides.y_min, sides.y_max),
        make_cpml_slab_layout(grid, 2, sides.z_min, sides.z_max)}) add(layout.cells, 6 * sizeof(float));
    for (const auto extent : {grid.allocated_nx(), grid.allocated_ny(), grid.allocated_nz()}) add(extent, 6 * sizeof(float));
    const auto receiver_count = receivers.receivers.size();
    add(receiver_count, 24 * (sizeof(std::size_t) + sizeof(double)));
    add(detail::checked_size_product(receiver_count, std::min<std::size_t>(total_steps, 256),
        "Receiver memory overflow"), 3 * sizeof(float));
    if(source)add(48, sizeof(std::size_t) + sizeof(double));
    else add(grid.allocated_nx()*grid.allocated_ny(),sizeof(float));
    std::size_t available = 0, total = 0;
    check(cudaMemGetInfo(&available, &total), "session memory preflight");
    constexpr std::size_t reserve = 512ull * 1024 * 1024;
    if (available < reserve || required > available - reserve)
        throw std::length_error("Solver allocations exceed free VRAM with 512 MiB runtime reserve");
    return grid;
}

[[nodiscard]] std::optional<DeviceTractionFreeSurface> make_device_surface(
    const std::optional<TractionFreeSurface>& surface) {
    if (!surface.has_value()) {
        return std::nullopt;
    }
    return std::optional<DeviceTractionFreeSurface>{
        std::in_place, *surface};
}

} // namespace

CudaForwardSession::CudaForwardSession(
    const ElasticCoefficients& coefficients,
    const PreparedMomentTensorSource& source,
    const PreparedReceiverSet& receivers,
    const CpmlProfile& cpml_profile,
    std::optional<TractionFreeSurface> free_surface,
    std::size_t total_steps):CudaForwardSession(coefficients,&source,nullptr,receivers,cpml_profile,std::move(free_surface),total_steps) {}

CudaForwardSession::CudaForwardSession(const ElasticCoefficients& c,const PreparedSurfaceTraction& load,
    const PreparedReceiverSet& r,const CpmlProfile& p,std::optional<TractionFreeSurface> surface,std::size_t count)
    :CudaForwardSession(c,nullptr,&load,r,p,std::move(surface),count) {}

CudaForwardSession::CudaForwardSession(const ElasticCoefficients& coefficients,const PreparedMomentTensorSource* source,const PreparedSurfaceTraction* load,
    const PreparedReceiverSet& receivers,const CpmlProfile& cpml_profile,std::optional<TractionFreeSurface> free_surface,std::size_t total_steps)
    : grid_(validated_session_grid(
          coefficients,
          source,
          load,
          receivers,
          cpml_profile,
          free_surface,
          total_steps)),
      total_steps_(total_steps),
      dt_s_(cpml_profile.parameters.dt_s),
      checkpoint_identity_(input_identity(coefficients,source,load,receivers,cpml_profile,free_surface,total_steps)),
      device_coefficients_(coefficients),
      wavefield_(grid_),
      device_receivers_(receivers),
      device_traces_(receivers.receivers.size(), total_steps_, dt_s_),
      device_cpml_profile_(cpml_profile),
      device_cpml_state_(cpml_profile),
      device_free_surface_(make_device_surface(free_surface)) {
    if(source)device_source_.emplace(*source);else device_surface_load_.emplace(*load);
    synchronize();
}

std::size_t CudaForwardSession::owned_device_bytes() const {
    require_usable();
    std::size_t result = 0;
    for (const auto bytes : {
             device_coefficients_.bytes(),
             wavefield_.bytes(),
             device_source_?device_source_->bytes():device_surface_load_->bytes(),
             device_receivers_.bytes(),
             device_traces_.bytes(),
             device_cpml_profile_.bytes(),
             device_cpml_state_.bytes()}) {
        result = detail::checked_size_add(
            result, bytes, "CUDA forward session byte count overflow");
    }
    return result;
}

std::optional<ForwardStepMetadata>
CudaForwardSession::last_completed_step() const {
    require_usable();
    if (completed_steps_ == 0) {
        return std::nullopt;
    }
    const auto step = completed_steps_ - 1;
    ForwardStepMetadata metadata{
        step,
        completed_steps_,
        static_cast<double>(completed_steps_) * dt_s_,
        (static_cast<double>(step) + 0.5) * dt_s_};
    require_valid_forward_step_metadata(metadata);
    return metadata;
}

ForwardStepMetadata CudaForwardSession::advance(
    std::size_t requested_steps) {
    require_usable();
    if (requested_steps == 0) {
        throw std::invalid_argument(
            "CUDA forward session advance count must be positive");
    }
    if (finished()) {
        throw std::out_of_range(
            "CUDA forward session has already completed");
    }
    const auto batch_steps = std::min(requested_steps, remaining_steps());
    const auto target = completed_steps_ + batch_steps;
    try {
        for (auto step = completed_steps_; step < target; ++step) {
            if(device_surface_load_){
                update_elastic_stresses_cpml(wavefield_,device_coefficients_,device_cpml_profile_,device_cpml_state_);
                apply_surface_traction_stresses(wavefield_,*device_free_surface_,*device_surface_load_,(double(step)+.5)*dt_s_);
                update_elastic_velocities_cpml(wavefield_,device_coefficients_,device_cpml_profile_,device_cpml_state_);
                apply_traction_free_velocities(wavefield_,*device_free_surface_);
                sample_receivers_after_velocity_step(wavefield_,device_receivers_,device_traces_,step);
            } else if (device_free_surface_.has_value()) {
                advance_elastic_free_surface_step(
                    wavefield_,
                    device_coefficients_,
                    *device_source_,
                    device_receivers_,
                    device_traces_,
                    device_cpml_profile_,
                    device_cpml_state_,
                    *device_free_surface_,
                    step);
            } else {
                advance_elastic_cpml_step(
                    wavefield_,
                    device_coefficients_,
                    *device_source_,
                    device_receivers_,
                    device_traces_,
                    device_cpml_profile_,
                    device_cpml_state_,
                    step);
            }
        }
        synchronize();
        completed_steps_ = target;
    } catch (...) {
        failed_ = true;
        throw;
    }
    return *last_completed_step();
}

ForwardStepMetadata CudaForwardSession::advance_remaining() {
    require_usable();
    if (finished()) {
        throw std::out_of_range(
            "CUDA forward session has already completed");
    }
    return advance(remaining_steps());
}

DeviceElasticWavefieldConstView
CudaForwardSession::device_wavefield_view() const {
    require_usable();
    const auto view = wavefield_.const_view();
    require_valid_device_elastic_wavefield_view(view);
    return view;
}

void CudaForwardSession::download_wavefield(
    ElasticWavefield& destination) const {
    require_usable();
    wavefield_.download(destination);
}

void CudaForwardSession::download_receiver_traces(
    std::vector<float>& vx_m_s,
    std::vector<float>& vy_m_s,
    std::vector<float>& vz_m_s) const {
    require_usable();
    if (!finished()) {
        throw std::logic_error(
            "CUDA forward session traces require a completed run");
    }
    device_traces_.download(vx_m_s, vy_m_s, vz_m_s);
}

void CudaForwardSession::require_usable() const {
    if (failed_) {
        throw std::logic_error(
            "CUDA forward session cannot be reused after a CUDA failure");
    }
}

} // namespace wave3d::cuda
