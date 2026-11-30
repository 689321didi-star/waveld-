#pragma once

#include "wave3d/cuda/cpml.hpp"
#include "wave3d/cuda/rtm.hpp"

#include <optional>

namespace wave3d::cuda {

struct ReverseFrame {
    std::size_t step;
    double tau_s;
    std::optional<std::size_t> record_sample;
    double mapped_record_time_s;
};

// Same-clock, native 3-C velocity records. A frame is read just after velocity
// injection at tau = k*dt. For k > 0 its stresses are at tau - dt/2.
// The frame at k = 0 has zero stresses. No forward wavefield is used.
class ReceiverPropagation {
public:
    ReceiverPropagation(const ElasticCoefficients& coefficients, const CpmlProfile& profile,
                        const PreparedReceiverSet& receivers,
                        const std::array<std::vector<float>, 3>& traces, std::size_t samples)
        : ReceiverPropagation(coefficients, profile, receivers,
              ReceiverTraceViews{&traces[0], &traces[1], &traces[2]}, samples, 0) {}

    ReceiverPropagation(const ElasticCoefficients& coefficients, const CpmlProfile& profile,
                        const PreparedReceiverSet& receivers, const ReceiverTraceViews& traces,
                        std::size_t samples, std::size_t stride)
        : dt_(profile.parameters.dt_s), wave_(coefficients.grid), coefficients_(coefficients),
          profile_(profile), cpml_(profile), receivers_(receivers),
          data_(traces, receivers.receivers.size(), samples, stride) {
        if (!same_grid_geometry(coefficients.grid, profile.grid) ||
            !same_grid_geometry(coefficients.grid, receivers.grid)) {
            throw std::invalid_argument("Receiver propagation requires a common grid");
        }
    }

    // Optional timing marker between propagation and scatter on the default
    // stream. Recording the event does not synchronize the host or device.
    ReverseFrame advance_frame(cudaEvent_t propagation_end = nullptr) {
        const auto k = next_step_;
        if (k > 0) {
            update_elastic_stresses_cpml(wave_, coefficients_, profile_, cpml_);
            update_elastic_velocities_cpml(wave_, coefficients_, profile_, cpml_);
        }
        if (propagation_end) {
            check(cudaEventRecord(propagation_end, nullptr), "record receiver propagation timing");
        }
        const auto count = data_.sample_count();
        std::optional<std::size_t> sample;
        if (k < count) {
            sample = count - 1 - k;
            // The time-reversed velocity variable has the opposite sign.
            add_receiver_transpose(wave_, receivers_, data_, *sample, -1.0);
        }
        ++next_step_;
        const double tau = static_cast<double>(k) * dt_;
        // Native solver records start at dt. After their last reverse
        // sample the mapped clock continues, but no further data are injected.
        return {k, tau, sample, static_cast<double>(count) * dt_ - tau};
    }

    const DeviceElasticWavefield& wavefield() const noexcept { return wave_; }
    std::size_t owned_device_bytes() const {
        return wave_.bytes() + coefficients_.bytes() + profile_.bytes() +
               cpml_.bytes() + receivers_.bytes() + data_.bytes();
    }

private:
    double dt_;
    std::size_t next_step_{0};
    DeviceElasticWavefield wave_;
    DeviceElasticCoefficients coefficients_;
    DeviceCpmlProfile profile_;
    DeviceCpmlState cpml_;
    DeviceReceiverSet receivers_;
    DeviceRtmData data_;
};

} // namespace wave3d::cuda
