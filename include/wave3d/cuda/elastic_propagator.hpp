#pragma once

#include "wave3d/acquisition/moment_source_injector.hpp"
#include "wave3d/acquisition/receiver_sampler.hpp"
#include "wave3d/core/checked_size.hpp"
#include "wave3d/cuda/device_buffer.hpp"
#include "wave3d/model/elastic_coefficients.hpp"
#include "wave3d/wave/elastic_wavefield.hpp"

#include <array>
#include <memory>
#include <cstring>
#include <cmath>
#include <cstddef>
#include <stdexcept>
#include <utility>
#include <vector>

namespace wave3d::cuda {

class DeviceElasticCoefficients;
class DeviceCpmlProfile;
class DeviceCpmlState;
class DeviceTractionFreeSurface;
class DeviceReceiverSet;
class DeviceRtmData;

class DeviceReadOnlyFloatView {
public:
    DeviceReadOnlyFloatView() noexcept = default;

    DeviceReadOnlyFloatView(
        const float* device_data,
        std::size_t element_count) noexcept
        : device_data_(device_data), element_count_(element_count) {}

    [[nodiscard]] const float* data() const noexcept { return device_data_; }
    [[nodiscard]] std::size_t size() const noexcept { return element_count_; }
    [[nodiscard]] bool empty() const noexcept { return element_count_ == 0; }

private:
    const float* device_data_{nullptr};
    std::size_t element_count_{0};
};

struct DeviceElasticWavefieldConstView {
    Grid3D grid{};
    DeviceReadOnlyFloatView vx_m_s;
    DeviceReadOnlyFloatView vy_m_s;
    DeviceReadOnlyFloatView vz_m_s;
    DeviceReadOnlyFloatView sxx_pa;
    DeviceReadOnlyFloatView syy_pa;
    DeviceReadOnlyFloatView szz_pa;
    DeviceReadOnlyFloatView sxy_pa;
    DeviceReadOnlyFloatView sxz_pa;
    DeviceReadOnlyFloatView syz_pa;

    [[nodiscard]] std::size_t cell_count() const noexcept {
        return vx_m_s.size();
    }
};

inline void require_valid_device_elastic_wavefield_view(
    const DeviceElasticWavefieldConstView& view) {
    require_valid_grid_geometry(view.grid);
    const auto cells = view.grid.allocated_cell_count();
    const std::array<DeviceReadOnlyFloatView, 9> fields{{
        view.vx_m_s,
        view.vy_m_s,
        view.vz_m_s,
        view.sxx_pa,
        view.syy_pa,
        view.szz_pa,
        view.sxy_pa,
        view.sxz_pa,
        view.syz_pa}};
    for (const auto& field : fields) {
        if (field.size() != cells || field.data() == nullptr) {
            throw std::invalid_argument(
                "CUDA read-only elastic field does not match its grid");
        }
    }
}

class DeviceElasticWavefield {
public:
    friend void add_receiver_transpose(DeviceElasticWavefield&,const DeviceReceiverSet&,const DeviceRtmData&,std::size_t,double);
    void upload_component(std::size_t component,const std::vector<float>& values){
        const std::array<DeviceBuffer<float>*,9> buffers{&vx_m_s_,&vy_m_s_,&vz_m_s_,&sxx_pa_,&syy_pa_,&szz_pa_,&sxy_pa_,&sxz_pa_,&syz_pa_};
        if(values.size()!=grid_.allocated_cell_count())throw std::invalid_argument("Checkpoint wavefield size mismatch");buffers.at(component)->copy_from_host(values.data(),values.size());
    }
    explicit DeviceElasticWavefield(const Grid3D& grid)
        : grid_(grid),
          vx_m_s_(validated_cell_count(grid)),
          vy_m_s_(vx_m_s_.size()),
          vz_m_s_(vx_m_s_.size()),
          sxx_pa_(vx_m_s_.size()),
          syy_pa_(vx_m_s_.size()),
          szz_pa_(vx_m_s_.size()),
          sxy_pa_(vx_m_s_.size()),
          sxz_pa_(vx_m_s_.size()),
          syz_pa_(vx_m_s_.size()) {
        zero();
    }

    DeviceElasticWavefield(const DeviceElasticWavefield&) = delete;
    DeviceElasticWavefield& operator=(const DeviceElasticWavefield&) = delete;
    DeviceElasticWavefield(DeviceElasticWavefield&&) noexcept = default;
    DeviceElasticWavefield& operator=(DeviceElasticWavefield&&) noexcept =
        default;

    void zero() {
        vx_m_s_.zero();
        vy_m_s_.zero();
        vz_m_s_.zero();
        sxx_pa_.zero();
        syy_pa_.zero();
        szz_pa_.zero();
        sxy_pa_.zero();
        sxz_pa_.zero();
        syz_pa_.zero();
    }

    void upload(const ElasticWavefield& host) {
        require_valid_elastic_wavefield_layout(host);
        require_same_grid(host.grid);
        copy_from_host(host.vx_m_s, vx_m_s_);
        copy_from_host(host.vy_m_s, vy_m_s_);
        copy_from_host(host.vz_m_s, vz_m_s_);
        copy_from_host(host.sxx_pa, sxx_pa_);
        copy_from_host(host.syy_pa, syy_pa_);
        copy_from_host(host.szz_pa, szz_pa_);
        copy_from_host(host.sxy_pa, sxy_pa_);
        copy_from_host(host.sxz_pa, sxz_pa_);
        copy_from_host(host.syz_pa, syz_pa_);
    }

    void download(ElasticWavefield& host) const {
        require_valid_elastic_wavefield_layout(host);
        require_same_grid(host.grid);
        copy_to_host(vx_m_s_, host.vx_m_s);
        copy_to_host(vy_m_s_, host.vy_m_s);
        copy_to_host(vz_m_s_, host.vz_m_s);
        copy_to_host(sxx_pa_, host.sxx_pa);
        copy_to_host(syy_pa_, host.syy_pa);
        copy_to_host(szz_pa_, host.szz_pa);
        copy_to_host(sxy_pa_, host.sxy_pa);
        copy_to_host(sxz_pa_, host.sxz_pa);
        copy_to_host(syz_pa_, host.syz_pa);
    }

    [[nodiscard]] const Grid3D& grid() const noexcept { return grid_; }
    [[nodiscard]] std::size_t cell_count() const noexcept {
        return vx_m_s_.size();
    }
    [[nodiscard]] std::size_t bytes() const {
        return detail::checked_size_product(
            9, vx_m_s_.bytes(), "CUDA elastic wavefield bytes overflow");
    }
    [[nodiscard]] DeviceElasticWavefieldConstView const_view() const noexcept {
        const auto cells = vx_m_s_.size();
        return {
            grid_,
            {vx_m_s_.get(), cells},
            {vy_m_s_.get(), cells},
            {vz_m_s_.get(), cells},
            {sxx_pa_.get(), cells},
            {syy_pa_.get(), cells},
            {szz_pa_.get(), cells},
            {sxy_pa_.get(), cells},
            {sxz_pa_.get(), cells},
            {syz_pa_.get(), cells}};
    }

private:
    friend void update_elastic_stresses_cpml_z_slab(
        DeviceElasticWavefield&, const DeviceElasticCoefficients&,
        const DeviceCpmlProfile&, DeviceCpmlState&, std::size_t, std::size_t);
    friend void update_elastic_velocities_cpml_z_slab(
        DeviceElasticWavefield&, const DeviceElasticCoefficients&,
        const DeviceCpmlProfile&, DeviceCpmlState&, std::size_t, std::size_t);
    friend class SingleDeviceZSlabSession;

    friend void update_elastic_stresses(
        DeviceElasticWavefield&, const class DeviceElasticCoefficients&, double);
    friend void inject_moment_tensor_source(
        DeviceElasticWavefield&,
        const class DeviceMomentTensorSource&,
        std::size_t,
        double);
    friend void update_elastic_velocities(
        DeviceElasticWavefield&, const class DeviceElasticCoefficients&, double);
    friend void sample_receivers_after_velocity_step(
        const DeviceElasticWavefield&,
        const class DeviceReceiverSet&,
        class DeviceReceiverTraces&,
        std::size_t);
    friend void update_elastic_stresses_cpml(
        DeviceElasticWavefield&,
        const class DeviceElasticCoefficients&,
        const DeviceCpmlProfile&,
        DeviceCpmlState&);
    friend void update_elastic_velocities_cpml(
        DeviceElasticWavefield&,
        const class DeviceElasticCoefficients&,
        const DeviceCpmlProfile&,
        DeviceCpmlState&);
    friend void apply_traction_free_stresses(
        DeviceElasticWavefield&, const DeviceTractionFreeSurface&);
    friend void apply_traction_free_velocities(
        DeviceElasticWavefield&, const DeviceTractionFreeSurface&);
    friend void apply_surface_traction_stresses(DeviceElasticWavefield&,
        const DeviceTractionFreeSurface&, const class DeviceSurfaceTraction&, double);

    [[nodiscard]] static std::size_t validated_cell_count(const Grid3D& grid) {
        require_valid_grid_geometry(grid);
        return grid.allocated_cell_count();
    }

    void require_same_grid(const Grid3D& other) const {
        if (!same_grid_geometry(grid_, other)) {
            throw std::invalid_argument(
                "host and device elastic wavefield grids must match");
        }
    }

    static void copy_from_host(
        const std::vector<float>& host,
        DeviceBuffer<float>& device) {
        device.copy_from_host(host.data(), host.size());
    }

    static void copy_to_host(
        const DeviceBuffer<float>& device,
        std::vector<float>& host) {
        device.copy_to_host(host.data(), host.size());
    }

    Grid3D grid_{};
    DeviceBuffer<float> vx_m_s_;
    DeviceBuffer<float> vy_m_s_;
    DeviceBuffer<float> vz_m_s_;
    DeviceBuffer<float> sxx_pa_;
    DeviceBuffer<float> syy_pa_;
    DeviceBuffer<float> szz_pa_;
    DeviceBuffer<float> sxy_pa_;
    DeviceBuffer<float> sxz_pa_;
    DeviceBuffer<float> syz_pa_;
};

class DeviceElasticCoefficients {
public:
    static std::array<const std::vector<float>*, 8> input_fields(const ElasticCoefficients& host) {
        return {&host.lambda_pa, &host.shear_modulus_pa, &host.buoyancy_x_m3_kg,
            &host.buoyancy_y_m3_kg, &host.buoyancy_z_m3_kg, &host.shear_modulus_xy_pa,
            &host.shear_modulus_xz_pa, &host.shear_modulus_yz_pa};
    }
    static std::size_t storage_bytes(const ElasticCoefficients& host) {
        require_valid_elastic_coefficient_layout(host);
        const auto input = input_fields(host);
        const auto bytes = detail::checked_size_product(input[0]->size(), sizeof(float), "Coefficient overflow");
        std::size_t result = 0;
        for (std::size_t i = 0; i < input.size(); ++i) {
            bool duplicate = false;
            for (std::size_t j = 0; j < i; ++j)
                if (std::memcmp(input[i]->data(), input[j]->data(), bytes) == 0) { duplicate = true; break; }
            if (!duplicate) result = detail::checked_size_add(result, bytes, "Coefficient overflow");
        }
        return result;
    }
    explicit DeviceElasticCoefficients(const ElasticCoefficients& host)
        : grid_(host.grid) {
        require_valid_elastic_coefficient_layout(host);
        const std::array<const std::vector<float>*, 8> input{
            &host.lambda_pa, &host.shear_modulus_pa,
            &host.buoyancy_x_m3_kg, &host.buoyancy_y_m3_kg, &host.buoyancy_z_m3_kg,
            &host.shear_modulus_xy_pa, &host.shear_modulus_xz_pa, &host.shear_modulus_yz_pa};
        const std::array<std::shared_ptr<DeviceBuffer<float>>*, 8> output{
            &lambda_pa_, &shear_modulus_pa_, &buoyancy_x_m3_kg_,
            &buoyancy_y_m3_kg_, &buoyancy_z_m3_kg_, &shear_modulus_xy_pa_,
            &shear_modulus_xz_pa_, &shear_modulus_yz_pa_};
        const auto bytes = detail::checked_size_product(input[0]->size(), sizeof(float), "Coefficient overflow");
        for (std::size_t i = 0; i < input.size(); ++i) {
            for (std::size_t j = 0; j < i; ++j) {
                if (std::memcmp(input[i]->data(), input[j]->data(), bytes) == 0) {
                    *output[i] = *output[j];
                    break;
                }
            }
            if (!*output[i]) {
                auto allocation = std::make_shared<DeviceBuffer<float>>(input[i]->size());
                allocation->copy_from_host(input[i]->data(), input[i]->size());
                *output[i] = std::move(allocation);
                allocated_bytes_ = detail::checked_size_add(allocated_bytes_, bytes, "Coefficient overflow");
            }
        }
    }
    DeviceElasticCoefficients(const DeviceElasticCoefficients&) = delete;
    DeviceElasticCoefficients& operator=(const DeviceElasticCoefficients&) =
        delete;
    DeviceElasticCoefficients(DeviceElasticCoefficients&&) noexcept = default;
    DeviceElasticCoefficients& operator=(DeviceElasticCoefficients&&) noexcept =
        default;

    [[nodiscard]] const Grid3D& grid() const noexcept { return grid_; }
    [[nodiscard]] std::size_t bytes() const {
        return allocated_bytes_;
    }

private:
    friend void update_elastic_stresses_cpml_z_slab(
        DeviceElasticWavefield&, const DeviceElasticCoefficients&,
        const DeviceCpmlProfile&, DeviceCpmlState&, std::size_t, std::size_t);
    friend void update_elastic_velocities_cpml_z_slab(
        DeviceElasticWavefield&, const DeviceElasticCoefficients&,
        const DeviceCpmlProfile&, DeviceCpmlState&, std::size_t, std::size_t);

    friend void update_elastic_stresses(
        DeviceElasticWavefield&, const DeviceElasticCoefficients&, double);
    friend void update_elastic_velocities(
        DeviceElasticWavefield&, const DeviceElasticCoefficients&, double);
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

    [[nodiscard]] static std::size_t validated_cell_count(
        const ElasticCoefficients& host) {
        require_valid_elastic_coefficient_layout(host);
        return host.grid.allocated_cell_count();
    }

    static void copy(
        const std::vector<float>& host,
        DeviceBuffer<float>& device) {
        device.copy_from_host(host.data(), host.size());
    }

    std::size_t allocated_bytes_ = 0;
    Grid3D grid_{};
    std::shared_ptr<DeviceBuffer<float>> lambda_pa_;
    std::shared_ptr<DeviceBuffer<float>> shear_modulus_pa_;

    std::shared_ptr<DeviceBuffer<float>> buoyancy_x_m3_kg_;
    std::shared_ptr<DeviceBuffer<float>> buoyancy_y_m3_kg_;
    std::shared_ptr<DeviceBuffer<float>> buoyancy_z_m3_kg_;
    std::shared_ptr<DeviceBuffer<float>> shear_modulus_xy_pa_;
    std::shared_ptr<DeviceBuffer<float>> shear_modulus_xz_pa_;
    std::shared_ptr<DeviceBuffer<float>> shear_modulus_yz_pa_;
};

class DeviceMomentTensorSource {
public:
    explicit DeviceMomentTensorSource(const PreparedMomentTensorSource& host)
        : grid_(host.grid),
          source_(host.source),
          linear_indices_(48),
          weights_(48) {
        require_valid_prepared_moment_tensor_source(host);
        std::array<std::size_t, 48> indices{};
        std::array<double, 48> weights{};
        const std::array<const TrilinearStencil*, 6> stencils{{
            &host.sxx, &host.syy, &host.szz, &host.sxy, &host.sxz, &host.syz}};
        for (std::size_t component = 0; component < stencils.size(); ++component) {
            for (std::size_t node = 0; node < 8; ++node) {
                const auto flat = component * 8 + node;
                indices[flat] = stencils[component]->nodes[node].linear_index;
                weights[flat] = stencils[component]->nodes[node].weight;
            }
        }
        linear_indices_.copy_from_host(indices.data(), indices.size());
        weights_.copy_from_host(weights.data(), weights.size());
    }

    DeviceMomentTensorSource(const DeviceMomentTensorSource&) = delete;
    DeviceMomentTensorSource& operator=(const DeviceMomentTensorSource&) = delete;
    DeviceMomentTensorSource(DeviceMomentTensorSource&&) noexcept = default;
    DeviceMomentTensorSource& operator=(DeviceMomentTensorSource&&) noexcept =
        default;

    [[nodiscard]] const Grid3D& grid() const noexcept { return grid_; }
    [[nodiscard]] std::size_t bytes() const {
        return linear_indices_.bytes() + weights_.bytes();
    }

private:
    friend void inject_moment_tensor_source(
        DeviceElasticWavefield&,
        const DeviceMomentTensorSource&,
        std::size_t,
        double);

    Grid3D grid_{};
    MomentTensorSource source_{};
    DeviceBuffer<std::size_t> linear_indices_;
    DeviceBuffer<double> weights_;
};

class DeviceReceiverSet {
public:
    friend void add_receiver_transpose(DeviceElasticWavefield&,const DeviceReceiverSet&,const DeviceRtmData&,std::size_t,double);
    explicit DeviceReceiverSet(const PreparedReceiverSet& host)
        : grid_(host.grid),
          receiver_count_(validated_receiver_count(host)),
          linear_indices_(detail::checked_size_product(
              receiver_count_, 24, "CUDA receiver stencil size overflow")),
          weights_(linear_indices_.size()) {
        std::vector<std::size_t> indices(linear_indices_.size());
        std::vector<double> weights(weights_.size());
        for (std::size_t receiver = 0; receiver < receiver_count_; ++receiver) {
            const std::array<const TrilinearStencil*, 3> stencils{{
                &host.receivers[receiver].vx,
                &host.receivers[receiver].vy,
                &host.receivers[receiver].vz}};
            for (std::size_t component = 0; component < stencils.size();
                 ++component) {
                for (std::size_t node = 0; node < 8; ++node) {
                    const auto flat = (receiver * 3 + component) * 8 + node;
                    indices[flat] =
                        stencils[component]->nodes[node].linear_index;
                    weights[flat] = stencils[component]->nodes[node].weight;
                }
            }
        }
        linear_indices_.copy_from_host(indices.data(), indices.size());
        weights_.copy_from_host(weights.data(), weights.size());
    }

    DeviceReceiverSet(const DeviceReceiverSet&) = delete;
    DeviceReceiverSet& operator=(const DeviceReceiverSet&) = delete;
    DeviceReceiverSet(DeviceReceiverSet&&) noexcept = default;
    DeviceReceiverSet& operator=(DeviceReceiverSet&&) noexcept = default;

    [[nodiscard]] const Grid3D& grid() const noexcept { return grid_; }
    [[nodiscard]] std::size_t receiver_count() const noexcept {
        return receiver_count_;
    }
    [[nodiscard]] std::size_t bytes() const {
        return linear_indices_.bytes() + weights_.bytes();
    }

private:
    friend void sample_receivers_after_velocity_step(
        const DeviceElasticWavefield&,
        const DeviceReceiverSet&,
        class DeviceReceiverTraces&,
        std::size_t);

    [[nodiscard]] static std::size_t validated_receiver_count(
        const PreparedReceiverSet& host) {
        require_valid_prepared_receiver_set(host);
        return host.receivers.size();
    }

    Grid3D grid_{};
    std::size_t receiver_count_{0};
    DeviceBuffer<std::size_t> linear_indices_;
    DeviceBuffer<double> weights_;
};

class DeviceReceiverTraces {
public:
    DeviceReceiverTraces(std::size_t receivers, std::size_t samples, double dt,
                         std::size_t chunk_steps = 256)
        : receiver_count_(receivers), sample_count_(samples), dt_s_(dt) {
        if (!receivers || !samples || !chunk_steps || !std::isfinite(dt) || dt <= 0)
            throw std::invalid_argument("Invalid receiver recording dimensions/time step");
        capacity_ = std::min(samples, chunk_steps);
        const auto count = detail::checked_size_product(receivers, capacity_, "Receiver block overflow");
        const auto full = detail::checked_size_product(receivers, samples, "Receiver history overflow");
        for (auto& component : history_) component.resize(full);
        vx_m_s_.allocate(count); vy_m_s_.allocate(count); vz_m_s_.allocate(count);
    }
    DeviceReceiverTraces(const DeviceReceiverTraces&) = delete;
    DeviceReceiverTraces& operator=(const DeviceReceiverTraces&) = delete;
    DeviceReceiverTraces(DeviceReceiverTraces&&) noexcept = default;
    DeviceReceiverTraces& operator=(DeviceReceiverTraces&&) noexcept = default;
    void download(std::vector<float>& vx, std::vector<float>& vy, std::vector<float>& vz) const {
        require_history_owned();
        if (recorded_ != sample_count_) throw std::logic_error("Receiver history is incomplete");
        const std::array<std::vector<float>*, 3> out{&vx, &vy, &vz};
        for (std::size_t c = 0; c < 3; ++c) {
            if (out[c]->size() != history_[c].size()) throw std::invalid_argument("Receiver destination size mismatch");
            std::copy(history_[c].begin(), history_[c].end(), out[c]->begin());
        }
    }
    std::size_t receiver_count() const noexcept { return receiver_count_; }
    std::size_t sample_count() const noexcept { return sample_count_; }
    double dt_s() const noexcept { return dt_s_; }
    std::size_t bytes() const { return 3 * vx_m_s_.bytes(); }
    std::size_t capacity_steps() const noexcept { return capacity_; }
    const std::vector<float>& host_component(std::size_t c) const { require_history_owned();return history_.at(c); }
    std::size_t archived_steps() const noexcept { return archived_; }
    // Counts actual float values copied successfully across all receivers and
    // components, including any component completed before a later copy fails.
    std::size_t copied_receiver_values() const noexcept { return copied_values_; }
    void refresh_preview() { append_tail(recorded_); }
    std::array<std::vector<float>,3> take_history() {
        require_history_owned();
        if(recorded_!=sample_count_)throw std::logic_error("Receiver history is incomplete");
        history_taken_=true;
        return std::move(history_);
    }
    void restore_archived_prefix(std::size_t steps,const std::array<std::vector<float>,3>& prefix,std::size_t copied){
        require_history_owned();if(recorded_||archived_||steps>sample_count_)throw std::logic_error("Checkpoint traces require a fresh recording");
        const auto count=detail::checked_size_product(receiver_count_,steps,"Checkpoint history overflow");
        for(const auto& values:prefix)if(values.size()!=count)throw std::invalid_argument("Checkpoint receiver prefix size mismatch");
        for(std::size_t c=0;c<3;++c)for(std::size_t r=0;r<receiver_count_;++r)std::copy_n(prefix[c].data()+r*steps,steps,history_[c].data()+r*sample_count_);
        recorded_=archived_=steps;copied_values_=copied;
    }
private:
    void require_history_owned() const {if(history_taken_)throw std::logic_error("Receiver history ownership has been transferred");}
    friend void sample_receivers_after_velocity_step(
        const DeviceElasticWavefield&, const DeviceReceiverSet&, DeviceReceiverTraces&, std::size_t);
    void append_tail(std::size_t end) {
        if (end == archived_) return;
        require_history_owned();
        if (end < archived_ || end > sample_count_)
            throw std::logic_error("Receiver archive endpoint is outside pending samples");
        const auto chunk_begin = ((end - 1) / capacity_) * capacity_;
        if (archived_ < chunk_begin)
            throw std::logic_error("Receiver archive would read an overwritten block");
        const auto first = archived_ - chunk_begin;
        const auto count = end - archived_;
        const std::array<const float*, 3> input{vx_m_s_.get(), vy_m_s_.get(), vz_m_s_.get()};
        for (std::size_t c = 0; c < 3; ++c) {
            check(cudaMemcpy2D(history_[c].data() + archived_, sample_count_ * sizeof(float),
                input[c] + first, capacity_ * sizeof(float), count * sizeof(float), receiver_count_,
                cudaMemcpyDeviceToHost), "archive receiver tail");
            copied_values_ += count * receiver_count_;
        }
        // Publish only a completely copied three-component prefix. A failed
        // transfer cannot advance either this endpoint or complete_sample's
        // recorded_ cursor; session failure handling remains with its caller.
        archived_ = end;
    }
    void complete_sample(std::size_t step) {
        const auto count = step % capacity_ + 1;
        if (count == capacity_ || step + 1 == sample_count_) append_tail(step + 1);
        recorded_ = step + 1;
    }
    std::size_t receiver_count_{}, sample_count_{}, capacity_{}, recorded_{}, archived_{};
    std::size_t copied_values_{};
    double dt_s_{};
    bool history_taken_=false;
    DeviceBuffer<float> vx_m_s_, vy_m_s_, vz_m_s_;
    std::array<std::vector<float>, 3> history_;
};
void update_elastic_stresses(
    DeviceElasticWavefield& wavefield,
    const DeviceElasticCoefficients& coefficients,
    double dt_s);

void inject_moment_tensor_source(
    DeviceElasticWavefield& wavefield,
    const DeviceMomentTensorSource& source,
    std::size_t step_index_n,
    double dt_s);

void update_elastic_velocities(
    DeviceElasticWavefield& wavefield,
    const DeviceElasticCoefficients& coefficients,
    double dt_s);

void sample_receivers_after_velocity_step(
    const DeviceElasticWavefield& wavefield,
    const DeviceReceiverSet& receivers,
    DeviceReceiverTraces& traces,
    std::size_t step_index_n);

void advance_elastic_interior_step(
    DeviceElasticWavefield& wavefield,
    const DeviceElasticCoefficients& coefficients,
    const DeviceMomentTensorSource& source,
    const DeviceReceiverSet& receivers,
    DeviceReceiverTraces& traces,
    std::size_t step_index_n);

} // namespace wave3d::cuda
