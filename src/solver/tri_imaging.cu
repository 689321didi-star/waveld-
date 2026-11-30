#include "wave3d/cuda/tri_imaging.hpp"

#include <algorithm>
#include <cmath>

namespace wave3d::cuda {
namespace {

struct VelocityGrid {
    const float* components[3];
    std::size_t nx, ny, allocated_x, plane, physical_start, cells;
};

struct ModeFields {
    const float* divergence;
    const float* curl[3];
};

struct ImagingFields {
    double* image[5];
    double* maximum[5];
    std::uint32_t* peak_step[5];
    unsigned* nonfinite;
};

__device__ double collocated_speed_squared(const VelocityGrid& grid, std::size_t p) {
    const auto x = p % grid.nx;
    const auto y = (p / grid.nx) % grid.ny;
    const auto z = p / (grid.nx * grid.ny);
    const auto storage = grid.physical_start + x + grid.allocated_x * y + grid.plane * z;
    const std::size_t strides[3]{1, grid.allocated_x, grid.plane};
    double speed_squared = 0;
    for (int axis = 0; axis < 3; ++axis) {
        // Each component lives on the positive half step along its own axis.
        const auto* velocity = grid.components[axis];
        const double centered = 0.5 * (double(velocity[storage]) + velocity[storage - strides[axis]]);
        speed_squared += centered * centered;
    }
    return speed_squared;
}

__global__ void update_images(VelocityGrid velocity, ModeFields modes, ImagingFields output,
                              std::uint32_t frame, double dt) {
    const auto increment = std::size_t(blockDim.x) * gridDim.x;
    for (auto p = std::size_t(blockIdx.x) * blockDim.x + threadIdx.x; p < velocity.cells; p += increment) {
        const double divergence = modes.divergence ? modes.divergence[p] : 0;
        const double cx = modes.curl[0] ? modes.curl[0][p] : 0;
        const double cy = modes.curl[1] ? modes.curl[1][p] : 0;
        const double cz = modes.curl[2] ? modes.curl[2][p] : 0;
        const double pp = divergence * divergence;
        const double ss = cx * cx + cy * cy + cz * cz;
        // Promote before squaring. Even the product of four finite FP32
        // values fits FP64, including values whose product underflows FP32.
        const double ps_squared = pp * ss;
        const double attributes[5]{
            output.image[0] ? collocated_speed_squared(velocity, p) : 0,
            pp, ss, output.image[3] ? sqrt(ps_squared) : 0, ps_squared};

        for (int condition = 0; condition < 5; ++condition) {
            if (!output.image[condition]) continue;
            const auto value = attributes[condition];
            if (!isfinite(value)) {
                atomicExch(output.nonfinite, 1u);
                continue;
            }
            if (condition > 0) {
                const auto integral = fma(value, dt, output.image[condition][p]);
                if (!isfinite(integral)) {
                    atomicExch(output.nonfinite, 1u);
                    continue;
                }
                output.image[condition][p] = integral;
            }
            auto& maximum = output.maximum[condition][p];
            if (value > maximum) {
                maximum = value;
                output.peak_step[condition][p] = frame;
            }
        }
    }
}

template<class T>
void copy_volume(const DeviceBuffer<T>& buffer, std::vector<T>& host) {
    if (buffer.empty()) return;
    host.resize(buffer.size());
    buffer.copy_to_host(host.data(), host.size());
}

} // namespace

DeviceTriImages::DeviceTriImages(const Grid3D& grid, std::array<bool, 5> enabled)
    : grid_(grid), needs_divergence_(enabled[1] || enabled[3] || enabled[4]),
      needs_curl_(enabled[2] || enabled[3] || enabled[4]) {
    require_valid_grid_geometry(grid_);
    if (grid_.halo < grid_.radius()) {
        throw std::invalid_argument("TRI imaging requires halo >= spatial radius");
    }
    if (std::none_of(enabled.begin(), enabled.end(), [](bool flag) { return flag; })) {
        throw std::invalid_argument("TRI requires at least one imaging condition");
    }
    const auto cells = grid_.physical_cell_count();
    if (needs_divergence_ || needs_curl_) modes_.emplace(grid_);
    nonfinite_.allocate(1);
    nonfinite_.zero();
    for (std::size_t i = 0; i < enabled.size(); ++i) {
        if (!enabled[i]) continue;
        images_[i].allocate(cells);
        images_[i].zero();
        if (i > 0) {
            instantaneous_maxima_[i].allocate(cells);
            instantaneous_maxima_[i].zero();
        }
        peak_steps_[i].allocate(cells);
        check(cudaMemset(peak_steps_[i].get(), 0xff, peak_steps_[i].bytes()),
              "initialize TRI peak indices");
    }
}

void DeviceTriImages::update(const DeviceElasticWavefieldConstView& wavefield,
                             std::uint32_t frame, double dt, cudaEvent_t modes_complete) {
    if (!same_grid_geometry(wavefield.grid, grid_) || !std::isfinite(dt) || dt <= 0 ||
        frame == invalid_step || (last_frame_ != invalid_step && frame <= last_frame_)) {
        throw std::invalid_argument("TRI requires a matching grid, increasing frame indices and positive dt");
    }
    ModeFields modes{};
    if (modes_) {
        compute_mode_attributes(wavefield, *modes_, !needs_curl_);
        if (needs_divergence_) modes.divergence = modes_->fields[0].get();
        if (needs_curl_) {
            for (std::size_t axis = 0; axis < 3; ++axis) modes.curl[axis] = modes_->fields[axis + 1].get();
        }
    } else {
        require_valid_device_elastic_wavefield_view(wavefield);
    }
    if (modes_complete) check(cudaEventRecord(modes_complete, nullptr), "record TRI mode completion");

    const auto cells = grid_.physical_cell_count();
    const auto ax = grid_.allocated_nx();
    const auto plane = ax * grid_.allocated_ny();
    const auto start = grid_.linear_index(grid_.physical_origin_x(), grid_.physical_origin_y(),
                                          grid_.physical_origin_z());
    const VelocityGrid velocity{{wavefield.vx_m_s.data(), wavefield.vy_m_s.data(), wavefield.vz_m_s.data()},
                                grid_.nx, grid_.ny, ax, plane, start, cells};
    ImagingFields output{};
    for (std::size_t i = 0; i < images_.size(); ++i) {
        output.image[i] = images_[i].get();
        output.maximum[i] = i == 0 ? output.image[i] : instantaneous_maxima_[i].get();
        output.peak_step[i] = peak_steps_[i].get();
    }
    output.nonfinite = nonfinite_.get();
    constexpr unsigned threads = 256;
    const auto blocks = unsigned(std::min<std::size_t>(1 + (cells - 1) / threads, 65535));
    update_images<<<blocks, threads>>>(velocity, modes, output, frame, dt);
    check_last_launch("update TRI velocity and P/S images");
    last_frame_ = frame;
}

void DeviceTriImages::require_finite() const {
    unsigned nonfinite = 0;
    nonfinite_.copy_to_host(&nonfinite, 1);
    if (nonfinite) throw std::runtime_error("TRI detected a nonfinite instantaneous attribute or time integral");
}

TriImageVolumes DeviceTriImages::download() const {
    require_finite();
    TriImageVolumes host;
    for (std::size_t i = 0; i < images_.size(); ++i) {
        copy_volume(images_[i], host.images[i]);
        copy_volume(instantaneous_maxima_[i], host.instantaneous_maxima[i]);
        copy_volume(peak_steps_[i], host.peak_steps[i]);
    }
    return host;
}

DeviceTriImageView DeviceTriImages::view(TriCondition condition) const {
    const auto index = static_cast<std::size_t>(condition);
    const auto& image = images_.at(index);
    return {grid_, condition, image.get(),
            index == 0 ? image.get() : instantaneous_maxima_[index].get(),
            peak_steps_[index].get(), image.size()};
}

std::size_t DeviceTriImages::storage_bytes(const Grid3D& grid, const std::array<bool, 5>& enabled) {
    std::size_t per_cell = std::any_of(enabled.begin() + 1, enabled.end(), [](bool on) { return on; })
        ? 4 * sizeof(float) : 0;
    for (std::size_t i = 0; i < enabled.size(); ++i)
        if (enabled[i]) per_cell += (i ? 2 : 1) * sizeof(double) + sizeof(std::uint32_t);
    return detail::checked_size_add(
        detail::checked_size_product(grid.physical_cell_count(), per_cell, "TRI image memory overflow"),
        sizeof(unsigned), "TRI image memory overflow");
}

std::size_t DeviceTriImages::owned_device_bytes() const {
    auto bytes = nonfinite_.bytes();
    if (modes_) for (const auto& field : modes_->fields) bytes += field.bytes();
    for (std::size_t i = 0; i < images_.size(); ++i) {
        bytes += images_[i].bytes() + instantaneous_maxima_[i].bytes() + peak_steps_[i].bytes();
    }
    return bytes;
}

} // namespace wave3d::cuda
