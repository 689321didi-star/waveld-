#pragma once

#include "wave3d/cuda/rtm.hpp"

#include <array>
#include <cstdint>
#include <limits>
#include <optional>
#include <vector>

namespace wave3d::cuda {

struct TriImageVolumes {
    // I1..I5, physical x-fast coordinates. Disabled conditions have empty arrays.
    std::array<std::vector<double>, 5> images;
    // I1 already holds its instantaneous maximum in images[0].
    std::array<std::vector<double>, 5> instantaneous_maxima;
    std::array<std::vector<std::uint32_t>, 5> peak_steps;
};

enum class TriCondition : std::size_t { Velocity, PP, SS, PsMagnitude, PsSquared };

struct DeviceTriImageView {
    Grid3D grid;
    TriCondition condition;
    const double* values;
    const double* instantaneous_maxima;
    const std::uint32_t* peak_steps;
    std::size_t cells;

    [[nodiscard]] explicit operator bool() const noexcept { return values != nullptr; }
};

class DeviceTriImages {
public:
    static constexpr auto invalid_step = std::numeric_limits<std::uint32_t>::max();

    explicit DeviceTriImages(const Grid3D& grid,
                             std::array<bool, 5> enabled = {true, true, true, true, true});

    // Submit one post-injection frame to the propagation default stream.
    // If present, modes_complete separates mode calculation from image updates.
    // Frames are strictly increasing. The first positive maximum wins ties.
    void update(const DeviceElasticWavefieldConstView& wavefield,
                std::uint32_t frame, double dt, cudaEvent_t modes_complete = nullptr);

    [[nodiscard]] TriImageVolumes download() const;
    [[nodiscard]] DeviceTriImageView view(TriCondition) const;
    void require_finite() const;
    [[nodiscard]] static std::size_t storage_bytes(const Grid3D&, const std::array<bool, 5>&);
    [[nodiscard]] std::size_t owned_device_bytes() const;

private:
    Grid3D grid_;
    bool needs_divergence_;
    bool needs_curl_;
    std::optional<DeviceModeAttributes> modes_;
    std::array<DeviceBuffer<double>, 5> images_;
    std::array<DeviceBuffer<double>, 5> instantaneous_maxima_;
    std::array<DeviceBuffer<std::uint32_t>, 5> peak_steps_;
    DeviceBuffer<unsigned> nonfinite_;
    std::uint32_t last_frame_ = invalid_step;
};

} // namespace wave3d::cuda
