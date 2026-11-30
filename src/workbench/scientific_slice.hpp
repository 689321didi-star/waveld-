#pragma once
#include "wave3d/cuda/elastic_propagator.hpp"
#include <vector>
namespace wave3d {
// Owner-thread, completed-step read only. Axis 0=XY, 1=XZ, 2=YZ.
// Output contains physical nodes only, row-major [vertical][horizontal].
// Uses the same staggered-to-node scalar definition as the workspace, without
// palette, gain, range reduction, GL registration or a complete-volume copy.
std::vector<float> extract_scientific_slice(const cuda::DeviceElasticWavefieldConstView& field,
                                          int component,int axis,int layer);
}
