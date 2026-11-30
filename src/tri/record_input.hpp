#pragma once

#include "wave3d/cuda/tri_session.hpp"
#include "workbench/native_record.hpp"

namespace wave3d::tri_experiment {

// Accepts a completed live workbench Record without copying the traces.
cuda::TriRecordView record_view(const workbench::Record&);
workbench::Record read_record(const std::filesystem::path&);

} // namespace wave3d::tri_experiment
