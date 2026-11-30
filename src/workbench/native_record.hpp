#pragma once
#include "model.hpp"

namespace workbench {
inline constexpr std::size_t native_record_budget=512ull*1024*1024;
inline constexpr std::size_t native_metadata_budget=1024ull*1024;
enum class NativeRecordKind { Native, Resampled };
struct NativeRecordFile {
    Record record;
    OutputSamplingSpec output_sampling;
    bool source_complete=false;
    NativeRecordKind record_kind=NativeRecordKind::Native;
    double original_dt=0,original_first_time=0;
    std::size_t original_samples=0;
    bool output_complete=false;
    std::string interpolation="none (native samples copied)";
};
// Exact on-disk size, including the fixed header and encoded metadata. This
// validates the small metadata only: sample vectors/views need not be allocated.
// Resampled records require the explicit output target, if any, to be covered.
// Throws if the resulting file cannot fit the native-record budget.
std::size_t native_record_storage_bytes(const Record&,const OutputSamplingSpec& = {},
                                        bool resampled=false);
// The path is the exact output filename (normally ending in .w3dr).
// Values are always native samples; output_sampling is provenance, not a transform.
void write_native_record(const std::filesystem::path&,const Record&,
                         const OutputSamplingSpec& = {},bool source_complete=false);
void write_native_record_sampled(const std::filesystem::path&,const Record&,
                                 const OutputSamplingSpec&,bool source_complete=false);
NativeRecordFile read_native_record(const std::filesystem::path&,
                                   std::size_t budget=native_record_budget);
}
