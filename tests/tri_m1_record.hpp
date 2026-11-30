#pragma once

#include "wave3d/acquisition/source.hpp"

#include <array>
#include <filesystem>
#include <vector>

namespace wave3d::tri_m1 {

using Traces = std::array<std::vector<float>, 3>;

struct RecordInput {
    // W3DR file order; each component is [receiver][sample].
    std::vector<PhysicalPoint3D> positions;
    Traces traces;
    double dt_s;
    double first_time_s;
    std::size_t samples;
};

void write_forward_w3dr(const std::filesystem::path&, const Grid3D&,
                       const std::vector<PhysicalPoint3D>&, const MomentTensorSource&,
                       const Traces&, std::size_t samples, double dt_s, int propagation_precision);

// The returned inputs never expose the source metadata stored in the archive.
RecordInput read_tri_w3dr(const std::filesystem::path&, const Grid3D& propagation_grid,
                         double solver_dt_s);

void verify_w3dr_roundtrip(const RecordInput&, const std::vector<PhysicalPoint3D>&, const Traces&,
                           std::size_t samples, double dt_s);

// Writes independent test fixtures to a new directory supplied by the caller.
void test_record_adapter(const std::filesystem::path& new_work_dir);

} // namespace wave3d::tri_m1
