#pragma once

#include "wave3d/cuda/forward_session.hpp"
#include <memory>

namespace wave3d::cuda {

// Experimental single-device domain-decomposition backend. All slabs reside on
// the CUDA device current at construction. This is NOT multi-GPU execution.
// Full absorbing boundaries and moment sources only; no UI, free surface,
// surface traction, recording/archive management or checkpoint recovery yet.
struct ZSlabGeometry {
    Grid3D local_grid;
    std::size_t physical_z_begin{};
    std::size_t global_storage_z_begin{};
    std::size_t owned_z_begin{}, owned_z_end{}; // local, half-open
};

class SingleDeviceZSlabSession {
public:
    SingleDeviceZSlabSession(const ElasticCoefficients&, const CpmlProfile&,
        std::size_t slab_count,
        std::optional<PreparedMomentTensorSource> source = std::nullopt);
    ~SingleDeviceZSlabSession();
    SingleDeviceZSlabSession(const SingleDeviceZSlabSession&) = delete;
    SingleDeviceZSlabSession& operator=(const SingleDeviceZSlabSession&) = delete;

    const Grid3D& grid() const noexcept;
    const std::vector<ZSlabGeometry>& slabs() const noexcept;
    std::size_t completed_steps() const noexcept;
    // Reset to a global initial field, zero all CPML memory and restart time.
    void reset(const ElasticWavefield&);
    // Synchronous at batch end, like CudaForwardSession::advance().
    void advance(std::size_t steps);
    void download_wavefield(ElasticWavefield&) const;
    void download_cpml_state(CpmlState&) const;

private:
    static std::array<float*,9> fields(DeviceElasticWavefield&);
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace wave3d::cuda
