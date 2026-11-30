#pragma once
#include "wave3d/cuda/elastic_propagator.hpp"

namespace wave3d::cuda {
// Euclidean transpose of the existing staggered 3-C sampler, not an elastic
// propagation adjoint. Each component scatters in fixed receiver/node order.
using ReceiverTraceViews = std::array<const std::vector<float>*, 3>;

class DeviceRtmData {
    std::array<DeviceBuffer<float>,3> data_;
    std::size_t receivers_,samples_;
public:
    DeviceRtmData(const std::array<std::vector<float>,3>& data,std::size_t receivers,std::size_t samples)
        : DeviceRtmData(ReceiverTraceViews{&data[0], &data[1], &data[2]}, receivers, samples, 0) {}

    // A zero stride describes tightly packed arrays and requires an exact size.
    // Live receiver histories may have a larger allocated pitch than sample count.
    DeviceRtmData(const ReceiverTraceViews& data, std::size_t receivers,
                  std::size_t samples, std::size_t stride)
        : receivers_(receivers), samples_(samples) {
        const auto pitch = stride ? stride : samples;
        if (!receivers || !samples || pitch < samples)
            throw std::invalid_argument("RTM data requires nonzero dimensions and a valid stride");
        const auto count = detail::checked_size_product(receivers, samples, "RTM data overflow");
        const auto required = detail::checked_size_add(
            detail::checked_size_product(receivers - 1, pitch, "RTM data stride overflow"),
            samples, "RTM data stride overflow");
        for (std::size_t c = 0; c < data.size(); ++c) {
            if (!data[c] || (stride ? data[c]->size() < required : data[c]->size() != required))
                throw std::invalid_argument("RTM data size mismatch");
            for (std::size_t r = 0; r < receivers; ++r) {
                const auto row = data[c]->data() + r * pitch;
                for (std::size_t i = 0; i < samples; ++i)
                    if (!std::isfinite(row[i])) throw std::invalid_argument("Nonfinite RTM data");
            }
            data_[c].allocate(count);
            if (pitch == samples) {
                data_[c].copy_from_host(data[c]->data(), count);
            } else {
                const auto row_bytes = samples * sizeof(float);
                const auto pitch_bytes = detail::checked_size_product(pitch, sizeof(float), "RTM pitch overflow");
                check(cudaMemcpy2D(data_[c].get(), row_bytes, data[c]->data(), pitch_bytes,
                                   row_bytes, receivers, cudaMemcpyHostToDevice),
                      "pack receiver trace rows on device");
            }
        }
    }
    std::size_t receiver_count()const{return receivers_;}std::size_t sample_count()const{return samples_;}
    const float* component(std::size_t c)const{return data_.at(c).get();}
    std::size_t bytes() const { return data_[0].bytes() + data_[1].bytes() + data_[2].bytes(); }
};
void add_receiver_transpose(DeviceElasticWavefield&,const DeviceReceiverSet&,const DeviceRtmData&,std::size_t sample,double scale=1);

// P=div(v), S=curl(v), units 1/s. This is a scalar/vector mode attribute,
// not an amplitude-preserving P/S velocity projection. Curl edges are averaged
// to integer nodes before correlation with P. All outputs use physical x-fast.
struct DeviceModeAttributes {
    Grid3D grid;
    std::array<DeviceBuffer<float>,4> fields;
    explicit DeviceModeAttributes(const Grid3D& g):grid(g){for(auto& field:fields)field.allocate(g.physical_cell_count());}
};
// p_only computes only field[0]; fields[1..3] are not valid mode outputs.
void compute_mode_attributes(const DeviceElasticWavefieldConstView&,DeviceModeAttributes&,bool p_only=false);
struct DeviceRtmImages {
    Grid3D grid;
    // PP, PSx, PSy, PSz, source-P illumination; correlation units 1/s.
    std::array<DeviceBuffer<double>,5> fields;
    explicit DeviceRtmImages(const Grid3D& g):grid(g){for(auto& field:fields){field.allocate(g.physical_cell_count());field.zero();}}
};
// Receiver reverse variables are u=-v(Ndt-tau); minus sign maps back to v.
void accumulate_rtm_images(const DeviceBuffer<float>& source_p,const DeviceModeAttributes& reverse_modes,DeviceRtmImages&,double positive_dt);
}
