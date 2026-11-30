#pragma once
#include "controller.hpp"
#include "native_record.hpp"
#include <algorithm>
#include <cctype>
#include <utility>

namespace workbench {
namespace background_data_detail {
inline void require_bounded_metadata(const Record& record){
    // Count only dynamic metadata, plus the fixed Record object. Sample storage
    // never participates in this copy, including a solver archive's unused tail.
    std::size_t used=0;
    const auto add=[&](std::size_t count,std::size_t element_bytes){
        if(count>(native_metadata_budget-used)/element_bytes)
            throw std::length_error("Background record metadata exceeds the 1 MiB budget");
        used+=count*element_bytes;
    };
    add(record.positions.size(),sizeof(wave3d::PhysicalPoint3D));
    add(record.trace_ids.size(),sizeof(std::int32_t));
    add(record.trace_first_times.size(),sizeof(double));
    add(record.trace_intervals.size(),sizeof(double));
    add(record.cmp_indices.size(),sizeof(std::array<std::int32_t,2>));
    add(record.component_name.size(),sizeof(char));add(record.amplitude_unit.size(),sizeof(char));
}
}

// This is a non-owning snapshot of metadata and storage pointers. The caller
// must freeze the source Record AND the ultimate backing vectors: keep them
// alive, do not advance/reset/move their owner or alter vector contents until
// the worker has finished. Borrowing an already borrowed record keeps pointers
// to its original backing vectors, rather than to the intermediate snapshot.
inline Record borrow_record(const Record& source){
    background_data_detail::require_bounded_metadata(source);
    Record result;
    result.grid=source.grid;result.positions=source.positions;result.source=source.source;
    result.dt=source.dt;result.first_time=source.first_time;result.component_mask=source.component_mask;result.samples=source.samples;
    result.storage_stride=source.storage_stride?source.storage_stride:source.samples;
    for(int component=0;component<3;++component)result.views[component]=&record_values(source,component);
    result.trace_ids=source.trace_ids;result.trace_first_times=source.trace_first_times;result.trace_intervals=source.trace_intervals;
    result.component_known=source.component_known;result.amplitude_unit_known=source.amplitude_unit_known;result.uniform_time=source.uniform_time;
    result.component_name=source.component_name;result.amplitude_unit=source.amplitude_unit;
    result.amplitude_unit_code=source.amplitude_unit_code;result.segy_revision=source.segy_revision;result.segy_format=source.segy_format;
    result.shot_id=source.shot_id;result.energy_source_id=source.energy_source_id;result.coordinates_in_metres=source.coordinates_in_metres;
    result.world_origin=source.world_origin;result.cmp_bin=source.cmp_bin;result.cmp_indices=source.cmp_indices;
    result.shot_index_x=source.shot_index_x;result.shot_index_y=source.shot_index_y;
    result.output_sampling=source.output_sampling;result.source_complete=source.source_complete;
    return result;
}
inline Record borrow_record(Record&&)=delete;
inline Record borrow_record(const Record&&)=delete;

struct RecordFileData {
    Record record;
    RecordProvenance provenance;
};
namespace background_data_detail {
inline RecordFileData native_file_data(NativeRecordFile file){
    RecordFileData result;
    auto& provenance=result.provenance;
    provenance.known=true;provenance.resampled=file.record_kind==NativeRecordKind::Resampled;
    provenance.source_complete=file.source_complete;provenance.output_complete=file.output_complete;
    provenance.original_dt=file.original_dt;provenance.original_first_time=file.original_first_time;provenance.original_samples=file.original_samples;
    provenance.output_sampling=file.output_sampling;provenance.interpolation=std::move(file.interpolation);
    file.record.output_sampling=file.output_sampling;file.record.source_complete=file.source_complete;
    result.record=std::move(file.record);return result;
}
}
inline RecordFileData read_record_file(const std::filesystem::path& path){
    auto extension=path.extension().u8string();
    std::transform(extension.begin(),extension.end(),extension.begin(),[](unsigned char value){return char(std::tolower(value));});
    if(extension==".w3dr")return background_data_detail::native_file_data(read_native_record(path));
    RecordFileData result;result.record=read_segy(path);return result;
}
// Recovery always reads an exact native file, regardless of its temporary name.
// Completion and sampling belong to NativeRecordFile's outer metadata and must
// be restored explicitly before the controller takes ownership of the record.
inline Record read_recovery_record(const std::filesystem::path& path){
    auto result=background_data_detail::native_file_data(read_native_record(path));return std::move(result.record);
}

enum class RecordFileKind { RawW3dr, SampledW3dr, RawSegy, SampledSegy };
// W3DR receives an exact filename; SEG-Y receives the existing prefix and
// retains its component/geometry filenames and _resampled suffix convention.
inline void write_record_file(const std::filesystem::path& path,const Record& record,
                              const OutputSamplingSpec& sampling,bool source_complete,RecordFileKind kind){
    switch(kind){
    case RecordFileKind::RawW3dr:write_native_record(path,record,sampling,source_complete);return;
    case RecordFileKind::SampledW3dr:write_native_record_sampled(path,record,sampling,source_complete);return;
    case RecordFileKind::RawSegy:write_segy(path,record);return;
    case RecordFileKind::SampledSegy:write_segy_sampled(path,record,sampling,source_complete);return;
    }
    throw std::invalid_argument("Unknown background record output kind");
}
} // namespace workbench
