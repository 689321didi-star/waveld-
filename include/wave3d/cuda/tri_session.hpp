#pragma once

#include "wave3d/cuda/receiver_propagation.hpp"
#include "wave3d/cuda/tri_imaging.hpp"

#include <memory>
#include <string>

namespace wave3d::cuda {

// Borrowed only during preflight/initialize. Component slots are Vx/Vy/Vz in
// END, m/s, and each row is a station's uniform native samples in time order.
struct TriRecordView {
    Grid3D grid;
    const std::vector<PhysicalPoint3D>& receivers;
    ReceiverTraceViews velocities;
    std::size_t samples;
    double interval_s, first_time_s;
    bool complete_native_end_velocity;
    std::size_t stride = 0; // 0 -> tightly packed, otherwise floats per station.
};

struct TriConfig {
    double dt_s = 0;
    double cpml_frequency_hz = 0; // CPML profile parameter, independent of the design band.
    std::optional<double> design_frequency_hz;
    double cfl_safety = .85;
    std::array<bool, 5> conditions{true, true, true, true, true};
    std::size_t steps = 0;         // Zero uses the record length.
    std::size_t image_begin = 0;
    std::optional<std::size_t> image_end; // Exclusive. Default stops at last driven frame.
    bool allow_tail = false;
    bool profile = false;
    int device = -1;              // Use the current CUDA device.
};

enum class TriStage { Forward, Reverse };

struct TriPlan {
    Grid3D grid{};
    std::size_t samples{}, steps{}, image_begin{}, image_end{};
    double dt_s{}, cfl_limit_s{};
    std::optional<double> min_shear_points_per_wavelength;
    int device = -1;
    std::string device_name;
    std::size_t free_bytes{}, total_bytes{}, required_bytes{}, imaging_bytes{};
    float max_vp_m_s{}, min_vs_m_s{};
};

// Performs all host/grid checks and the exact persistent device-buffer budget
// without allocating CUDA arrays. Forward estimates use the existing trace ring.
[[nodiscard]] TriPlan preflight_tri(const PhysicalModel&, const std::vector<PhysicalPoint3D>&,
                                    std::size_t samples, const TriConfig&, TriStage = TriStage::Reverse);
void require_tri_record(const TriRecordView&, const Grid3D&, double dt_s);

enum class TriState { Empty, Ready, Running, Paused, Completed, Stopped, Failed };

struct TriTiming {
    double wall_s{}, propagation_s{}, injection_s{}, mode_s{}, imaging_s{};
};

struct TriStatus {
    TriState state = TriState::Empty;
    std::size_t processed{}, total{}, imaged_frames{}, owned_device_bytes{};
    std::optional<ReverseFrame> last_frame;
    TriTiming timing;
    std::string error;
};

// Synchronous batches on the selected device's default stream. Callers serialize
// operations. Between batches, read-only device views may be consumed on that
// device. Complete any external work with a view before advance/stop/reset.
// Views are invalidated by stop/reset/reinitialize/destruction and see updated
// contents after the next batch. The session owns the device memory.
class TriSession {
public:
    TriSession();
    ~TriSession();
    TriSession(const TriSession&) = delete;
    TriSession& operator=(const TriSession&) = delete;

    void initialize(const PhysicalModel&, const TriRecordView&, const TriConfig&);
    void advance(std::size_t steps);
    void stop();
    void reset() noexcept;

    [[nodiscard]] const TriStatus& status() const noexcept { return status_; }
    [[nodiscard]] const TriPlan& plan() const;
    [[nodiscard]] DeviceElasticWavefieldConstView wavefield() const;
    [[nodiscard]] DeviceTriImageView image(TriCondition) const;
    void download_wavefield(ElasticWavefield&) const;
    [[nodiscard]] TriImageVolumes result() const;

private:
    struct Resources;
    void release() noexcept;
    void require_resources() const;

    TriStatus status_;
    TriPlan plan_;
    bool profile_ = false;
    std::unique_ptr<Resources> resources_;
};

} // namespace wave3d::cuda
