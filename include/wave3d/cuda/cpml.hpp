#pragma once

#include "wave3d/boundary/cpml.hpp"
#include "wave3d/core/compact_cpml.hpp"
#include "wave3d/cuda/device_buffer.hpp"
#include "wave3d/cuda/elastic_propagator.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <stdexcept>
#include <vector>

namespace wave3d::cuda {

struct DeviceCpmlAxisView {
    const float* a_integer{nullptr};
    const float* b_integer{nullptr};
    const float* inverse_kappa_integer{nullptr};
    const float* a_half{nullptr};
    const float* b_half{nullptr};
    const float* inverse_kappa_half{nullptr};
};

class DeviceCpmlProfile {
public:
    explicit DeviceCpmlProfile(const CpmlProfile& host)
        : grid_(host.grid),
          dt_s_(host.parameters.dt_s),
          sides_(host.parameters.sides),
          coefficients_(validated_element_count(host)) {
        std::vector<float> flattened(coefficients_.size());
        std::size_t offset = 0;
        for (std::size_t axis = 0; axis < 3; ++axis) {
            const auto& source = host.axes[axis];
            const std::array<const std::vector<float>*, 6> arrays{{
                &source.a_integer,
                &source.b_integer,
                &source.inverse_kappa_integer,
                &source.a_half,
                &source.b_half,
                &source.inverse_kappa_half}};
            for (std::size_t component = 0; component < arrays.size();
                 ++component) {
                offsets_[axis * 6 + component] = offset;
                std::copy(
                    arrays[component]->begin(),
                    arrays[component]->end(),
                    flattened.begin() + static_cast<std::ptrdiff_t>(offset));
                offset += arrays[component]->size();
            }
        }
        coefficients_.copy_from_host(flattened.data(), flattened.size());
    }

    DeviceCpmlProfile(const DeviceCpmlProfile&) = delete;
    DeviceCpmlProfile& operator=(const DeviceCpmlProfile&) = delete;
    DeviceCpmlProfile(DeviceCpmlProfile&&) noexcept = default;
    DeviceCpmlProfile& operator=(DeviceCpmlProfile&&) noexcept = default;

    [[nodiscard]] const Grid3D& grid() const noexcept { return grid_; }
    [[nodiscard]] double dt_s() const noexcept { return dt_s_; }
    [[nodiscard]] const CpmlSides& sides() const noexcept { return sides_; }
    [[nodiscard]] std::size_t bytes() const { return coefficients_.bytes(); }
    [[nodiscard]] DeviceCpmlAxisView axis(std::size_t axis_number) const {
        if (axis_number >= 3) {
            throw std::out_of_range("CUDA CPML axis is outside x/y/z");
        }
        const float* base = coefficients_.get();
        const auto start = axis_number * 6;
        return {
            base + offsets_[start],
            base + offsets_[start + 1],
            base + offsets_[start + 2],
            base + offsets_[start + 3],
            base + offsets_[start + 4],
            base + offsets_[start + 5]};
    }

private:
    [[nodiscard]] static std::size_t validated_element_count(
        const CpmlProfile& host) {
        require_valid_cpml_profile(host);
        std::size_t count = 0;
        for (const auto& axis : host.axes) {
            count = detail::checked_size_add(
                count,
                axis.bytes() / sizeof(float),
                "CUDA CPML coefficient count overflow");
        }
        return count;
    }

    Grid3D grid_{};
    double dt_s_{0.0};
    CpmlSides sides_{};
    std::array<std::size_t, 18> offsets_{};
    DeviceBuffer<float> coefficients_;
};

struct CompactCpmlMemory {
    float* values{};
    CpmlSlabLayout layout{};
};

class DeviceCpmlState {
public:
    explicit DeviceCpmlState(const CpmlProfile& profile) : grid_(profile.grid) {
        require_valid_cpml_profile(profile);
        const auto& sides = profile.parameters.sides;
        layouts_[0] = make_cpml_slab_layout(grid_, 0, sides.x_min, sides.x_max);
        layouts_[1] = make_cpml_slab_layout(grid_, 1, sides.y_min, sides.y_max);
        layouts_[2] = make_cpml_slab_layout(grid_, 2, sides.z_min, sides.z_max);
        for (int axis = 0; axis < 3; ++axis) {
            storage_[axis].allocate(detail::checked_size_product(layouts_[axis].cells, 6, "CPML packing overflow"));
            storage_[axis].zero();
        }
    }

    DeviceCpmlState(const DeviceCpmlState&) = delete;
    DeviceCpmlState& operator=(const DeviceCpmlState&) = delete;
    DeviceCpmlState(DeviceCpmlState&&) noexcept = default;
    DeviceCpmlState& operator=(DeviceCpmlState&&) noexcept = default;

    void zero() {
        for (auto& field : storage_) {
            field.zero();
        }
    }

    std::size_t compact_size(std::size_t slot)const{return layouts_[derivative_axes.at(slot)].cells;}
    std::vector<float> download_compact(std::size_t slot)const{
        const auto axis=derivative_axes.at(slot);std::vector<float> values(compact_size(slot));
        if(!values.empty())check(cudaMemcpy(values.data(),storage_[axis].get()+field_offset(slot),values.size()*sizeof(float),cudaMemcpyDeviceToHost),"checkpoint CPML download");return values;
    }
    void upload_compact(std::size_t slot,const std::vector<float>& values){
        const auto axis=derivative_axes.at(slot);if(values.size()!=compact_size(slot))throw std::invalid_argument("Checkpoint CPML size mismatch");
        if(!values.empty())check(cudaMemcpy(storage_[axis].get()+field_offset(slot),values.data(),values.size()*sizeof(float),cudaMemcpyHostToDevice),"checkpoint CPML upload");
    }
    void download(CpmlState& host) const {
        if (!same_grid_geometry(grid_, host.grid)) {
            throw std::invalid_argument(
                "host and device CPML state grids must match");
        }
        for (std::size_t field = 0; field < derivative_axes.size(); ++field) {
            if (host.fields[field].size() != grid_.allocated_cell_count()) {
                throw std::invalid_argument(
                    "host CPML state field has invalid size");
            }
            std::fill(host.fields[field].begin(), host.fields[field].end(), 0.0f);
            const auto& l = layouts_[derivative_axes[field]];
            std::vector<float> compact(l.cells);
            if (!compact.empty()) check(cudaMemcpy(compact.data(),
                storage_[derivative_axes[field]].get() + field_offset(field),
                compact.size() * sizeof(float), cudaMemcpyDeviceToHost), "download compact CPML");
            for (std::size_t z = 0; z < l.nz; ++z)
                for (std::size_t y = 0; y < l.ny; ++y)
                    for (std::size_t x = 0; x < l.nx; ++x) {
                        std::array<std::size_t, 3> p{x, y, z};
                        const auto c = p[l.axis];
                        if (c < l.lower_begin || c >= l.upper_end ||
                            (c >= l.lower_begin + l.lower_count && c < l.upper_begin)) continue;
                        p[l.axis] = c < l.lower_begin + l.lower_count ? c - l.lower_begin
                            : l.lower_count + c - l.upper_begin;
                        const auto nx = l.axis == 0 ? l.axis_count : l.nx;
                        const auto ny = l.axis == 1 ? l.axis_count : l.ny;
                        host.fields[field][x + l.nx * (y + l.ny * z)] =
                            compact[p[0] + nx * (p[1] + ny * p[2])];
                    }
        }
    }

    [[nodiscard]] const Grid3D& grid() const noexcept { return grid_; }
    [[nodiscard]] std::size_t bytes() const {
        std::size_t total = 0;
        for (const auto& field : storage_)
            total = detail::checked_size_add(total, field.bytes(), "CPML state overflow");
        return total;
    }

    CompactCpmlMemory memory(std::size_t slot) {
        const auto axis = derivative_axes.at(slot);
        auto* data = storage_[axis].get();
        return {data ? data + field_offset(slot) : nullptr, layouts_[axis]};
    }
    bool matches_sides(const CpmlSides& sides) const {
        const std::array<bool, 3> lower{sides.x_min, sides.y_min, sides.z_min};
        const std::array<bool, 3> upper{sides.x_max, sides.y_max, sides.z_max};
        for (int axis = 0; axis < 3; ++axis) {
            const auto expected = make_cpml_slab_layout(grid_, axis, lower[axis], upper[axis]);
            if (layouts_[axis].lower_count != expected.lower_count ||
                layouts_[axis].upper_begin != expected.upper_begin) return false;
        }
        return true;
    }

private:
    friend void update_elastic_stresses_cpml(
        DeviceElasticWavefield&,
        const DeviceElasticCoefficients&,
        const DeviceCpmlProfile&,
        DeviceCpmlState&);
    friend void update_elastic_velocities_cpml(
        DeviceElasticWavefield&,
        const DeviceElasticCoefficients&,
        const DeviceCpmlProfile&,
        DeviceCpmlState&);

    Grid3D grid_{};
    inline static constexpr std::array<int, 18> derivative_axes{
        0, 1, 2, 1, 0, 2, 0, 2, 1, 0, 1, 2, 0, 1, 2, 0, 1, 2};
    std::array<CpmlSlabLayout, 3> layouts_{};
    std::size_t field_offset(std::size_t slot) const {
        const auto axis = derivative_axes.at(slot);
        std::size_t preceding = 0;
        for (std::size_t i = 0; i < slot; ++i) preceding += derivative_axes[i] == axis;
        return preceding * layouts_[axis].cells;
    }
    std::array<DeviceBuffer<float>, 3> storage_;
};

void update_elastic_stresses_cpml(
    DeviceElasticWavefield& wavefield,
    const DeviceElasticCoefficients& coefficients,
    const DeviceCpmlProfile& profile,
    DeviceCpmlState& state);

void update_elastic_velocities_cpml(
    DeviceElasticWavefield& wavefield,
    const DeviceElasticCoefficients& coefficients,
    const DeviceCpmlProfile& profile,
    DeviceCpmlState& state);

// Experimental ownership-restricted entry points; ordinary calls retain their path.
void update_elastic_stresses_cpml_z_slab(
    DeviceElasticWavefield&, const DeviceElasticCoefficients&,
    const DeviceCpmlProfile&, DeviceCpmlState&, std::size_t, std::size_t);
void update_elastic_velocities_cpml_z_slab(
    DeviceElasticWavefield&, const DeviceElasticCoefficients&,
    const DeviceCpmlProfile&, DeviceCpmlState&, std::size_t, std::size_t);

void advance_elastic_cpml_step(
    DeviceElasticWavefield& wavefield,
    const DeviceElasticCoefficients& coefficients,
    const DeviceMomentTensorSource& source,
    const DeviceReceiverSet& receivers,
    DeviceReceiverTraces& traces,
    const DeviceCpmlProfile& profile,
    DeviceCpmlState& state,
    std::size_t step_index_n);

} // namespace wave3d::cuda
