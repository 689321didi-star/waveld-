#pragma once

#include "experiment_results.hpp"
#include "record_input.hpp"

namespace wave3d::tri_experiment {

struct FileInput {
    std::filesystem::path path;
    std::string sha256;
};

struct ExperimentSpec {
    std::filesystem::path path, output, config, forward_model, reverse_model, stations, record;
    std::optional<int> order;
    std::optional<double> dt_s, cpml_frequency, design_frequency;
    cuda::TriConfig tri;
    std::size_t batch = 64;
    bool save_record = true, save_volumes = true;
    std::vector<std::size_t> snapshots;
    std::optional<std::array<double, 6>> roi;
    std::string model_mode = "auto";
};

struct PreparedExperiment {
    ExperimentSpec spec;
    std::optional<workbench::Model> forward;
    workbench::Model reverse;
    std::optional<FileInput> forward_file;
    FileInput reverse_file;
    std::optional<FileInput> record_file;
    std::optional<FileInput> station_file;
    std::optional<FileInput> w3d_file;
    std::string model_mode, source_strength;
    std::optional<workbench::SourceMaterial> local_material;
    std::optional<wave3d::PreparedMomentTensorSource> source;
    std::optional<workbench::Config> forward_config;
    workbench::Record record;
    cuda::TriPlan reverse_plan;
    std::optional<cuda::TriPlan> forward_plan;
    SearchMask mask;
};

ExperimentSpec read_experiment_spec(const std::filesystem::path&);
PreparedExperiment prepare_experiment(ExperimentSpec);
std::string file_sha256(const std::filesystem::path&);
void write_record_origin(const FileInput& record, const FileInput& forward);
std::string json_string(std::string_view);
std::ofstream output_file(const std::filesystem::path&);

} // namespace wave3d::tri_experiment
