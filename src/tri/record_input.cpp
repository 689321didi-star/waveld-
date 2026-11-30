#include "record_input.hpp"

#include <unordered_set>

namespace wave3d::tri_experiment {

cuda::TriRecordView record_view(const workbench::Record& record) {
    const bool native = record.source_complete && record.uniform_time &&
        record.component_mask == 7 && record.component_known && record.component_name == "Velocity" &&
        record.coordinates_in_metres && record.amplitude_unit_known &&
        record.amplitude_unit_code == 6 && record.amplitude_unit == "m/s" &&
        record.grid.spatial_order == record.spatial_order && !record.surface_load &&
        record.segy_revision == -1;
    if (!record.trace_ids.empty()) {
        const std::unordered_set<std::int32_t> ids(record.trace_ids.begin(), record.trace_ids.end());
        if (ids.size() != record.positions.size() || record.trace_ids.size() != ids.size())
            throw std::invalid_argument("TRI record receiver IDs are incomplete or duplicated");
    }
    for (const double first : record.trace_first_times)
        if (first != record.first_time) throw std::invalid_argument("TRI trace first times are not uniform");
    for (const double dt : record.trace_intervals)
        if (dt != record.dt) throw std::invalid_argument("TRI trace intervals are not uniform");
    if ((!record.trace_first_times.empty() && record.trace_first_times.size() != record.positions.size()) ||
        (!record.trace_intervals.empty() && record.trace_intervals.size() != record.positions.size()))
        throw std::invalid_argument("TRI record trace clock metadata has the wrong size");
    return {record.grid, record.positions,
            {&workbench::record_values(record, 0), &workbench::record_values(record, 1),
             &workbench::record_values(record, 2)}, record.samples, record.dt, record.first_time,
            native, record.storage_stride};
}

workbench::Record read_record(const std::filesystem::path& path) {
    auto archive = workbench::read_native_record(path);
    if (archive.record_kind != workbench::NativeRecordKind::Native ||
        !archive.source_complete || !archive.output_complete)
        throw std::invalid_argument("TRI requires an original, complete, unresampled W3DR");
    return std::move(archive.record);
}

} // namespace wave3d::tri_experiment
