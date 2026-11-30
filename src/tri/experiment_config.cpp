#include "experiment_config.hpp"

#include "wave3d/acquisition/receiver_sampler.hpp"

#include <algorithm>
#include <fstream>
#include <iomanip>
#include <numeric>
#include <set>
#include <sstream>

namespace wave3d::tri_experiment {
namespace {
namespace fs = std::filesystem;

void require(bool ok, const char* message) {
    if (!ok) throw std::invalid_argument(message);
}

template<class T>
T read_value(std::istream& input) {
    T value{};
    require(bool(input >> value), "missing or invalid value");
    return value;
}

std::size_t read_count(std::istream& input) {
    const auto n = read_value<long long>(input);
    require(n >= 0 && static_cast<unsigned long long>(n) <= SIZE_MAX, "invalid nonnegative count");
    return static_cast<std::size_t>(n);
}

bool read_bool(std::istream& input) {
    const auto value = read_value<int>(input);
    require(value == 0 || value == 1, "boolean must be 0 or 1");
    return value != 0;
}

fs::path relative_to(const fs::path& base, const std::string& value) {
    if (value.empty()) return {};
    auto path = fs::u8path(value);
    return (path.is_absolute() ? path : base / path).lexically_normal();
}

std::string path_token(std::istream& input) {
    std::string value;
    require(bool(input >> std::quoted(value)) && !value.empty(), "invalid or empty path");
    return value;
}

FileInput identify(const fs::path& path) {
    require(!path.empty() && fs::is_regular_file(path), "a required model, record, or config file is missing");
    const auto resolved = fs::canonical(path);
    return {resolved, file_sha256(resolved)};
}

void check_stable(const FileInput& file) {
    if (file_sha256(file.path) != file.sha256)
        throw std::runtime_error("TRI input changed while reading " + file.path.u8string());
}

std::optional<FileInput> record_origin(const FileInput& record) {
    auto path = record.path;
    path += ".source";
    if (!fs::exists(path)) return std::nullopt;
    std::ifstream input(path);
    std::string signature;
    std::getline(input, signature);
    auto digest = read_value<std::string>(input);
    auto forward_digest = read_value<std::string>(input);
    auto forward = fs::u8path(path_token(input));
    input >> std::ws;
    require(signature == "Wave3DTriRecordSource 1" && input.eof() && digest == record.sha256 &&
            forward_digest.size() == 64 &&
            forward_digest.find_first_not_of("0123456789abcdef") == std::string::npos,
            "W3DR source sidecar does not match the record or has invalid metadata");
    return FileInput{std::move(forward), std::move(forward_digest)};
}

std::vector<PhysicalPoint3D> read_stations(const fs::path& path) {
    std::ifstream input(path);
    require(bool(input), "cannot read receiver coordinate file");
    std::vector<PhysicalPoint3D> points;
    std::string line;
    bool first = true;
    while (std::getline(input, line)) {
        std::istringstream row(line);
        row >> std::ws;
        if (row.eof() || row.peek() == '#') continue;
        if (first && (line == "x_m,y_m,z_m" || line == "x_m,y_m,z_m\r")) {
            first = false;
            continue;
        }
        first = false;
        PhysicalPoint3D p;
        char comma1, comma2;
        require(bool(row >> p.x_m >> comma1 >> p.y_m >> comma2 >> p.z_m) &&
                comma1 == ',' && comma2 == ',', "stations CSV expects x_m,y_m,z_m columns");
        row >> std::ws;
        require(row.eof(), "extra columns in stations CSV");
        points.push_back(p);
        require(points.size() <= 4096, "stations CSV exceeds 4096 receivers");
    }
    require(input.eof() && !points.empty(), "stations CSV is empty or unreadable");
    return points;
}

PreparedExperiment prepare_synthetic(ExperimentSpec spec) {
    PreparedExperiment result;
    result.spec = std::move(spec);
    const auto& s = result.spec;
    require(!s.config.empty(), "synthetic TRI requires a w3d config");
    result.w3d_file = identify(s.config);
    std::string link;
    auto forward_config = workbench::read_config(result.w3d_file->path, link);
    check_stable(*result.w3d_file);
    require(workbench::shot_count(forward_config) == 1 && forward_config.source_kind == 0,
            "TRI synthetic experiments require a single moment-tensor source");
    require(forward_config.steps >= 1 && forward_config.steps <= 1000000 &&
            std::isfinite(forward_config.frequency) && forward_config.frequency > 0,
            "invalid forward steps or Ricker frequency");
    const auto& sampling = forward_config.output_sampling;
    require(sampling.mode == workbench::OutputSamplingMode::Raw && sampling.stride == 1 &&
            sampling.interval_s == 0 && sampling.target_samples == 0,
            "TRI synthesis requires native sampling and uses the forward step count");
    const auto forward_path = s.forward_model.empty() ? relative_to(result.w3d_file->path.parent_path(), link)
                                                      : s.forward_model;
    result.forward_file = identify(forward_path);
    result.reverse_file = s.reverse_model.empty() ? *result.forward_file : identify(s.reverse_model);
    const auto order = s.order.value_or(forward_config.spatial_order);
    const auto limits = forward_config.grid_limits;
    result.reverse = workbench::read_s3dm(result.reverse_file.path, limits, order);
    check_stable(result.reverse_file);
    if (result.reverse_file.path != result.forward_file->path) {
        result.forward.emplace(workbench::read_s3dm(result.forward_file->path, limits, order));
        check_stable(*result.forward_file);
    }
    const auto& forward = result.forward ? *result.forward : result.reverse;
    const auto& g = forward.physical.grid;
    require(!forward.free_top && !result.reverse.free_top, "TRI requires six-face CPML; a free top was specified");
    require(same_grid_geometry(g, result.reverse.physical.grid),
            "forward and reverse grid/order/CPML differ; no model resampling is supported");
    const auto& a = forward.physical;
    const auto& b = result.reverse.physical;
    const bool matched = !result.forward || (a.vp_m_s == b.vp_m_s && a.vs_m_s == b.vs_m_s &&
                                             a.density_kg_m3 == b.density_kg_m3);
    result.model_mode = matched ? "matched" : "perturbed";
    require(s.model_mode == "auto" || s.model_mode == result.model_mode,
            "model_mode disagrees with the actual forward/reverse material arrays");

    forward_config.nx = static_cast<int>(g.nx);
    forward_config.ny = static_cast<int>(g.ny);
    forward_config.nz = static_cast<int>(g.nz);
    forward_config.spacing = g.dx_m;
    forward_config.pml = static_cast<int>(g.x_boundary.lower_absorbing);
    forward_config.spatial_order = g.spatial_order;
    forward_config.free_top = false;
    auto& tri = result.spec.tri;
    tri.dt_s = s.dt_s ? *s.dt_s : workbench::time_step(forward_config, forward);
    tri.cpml_frequency_hz = s.cpml_frequency.value_or(forward_config.frequency);
    tri.design_frequency_hz = s.design_frequency.value_or(forward_config.frequency);
    tri.cfl_safety = !s.dt_s && forward_config.automatic_dt && forward_config.solver.duration_enabled
        ? forward_config.solver.cfl_safety : .85;
    const auto steps = workbench::resolved_step_count(forward_config, tri.dt_s);
    const auto source = workbench::source(forward_config, forward.physical);
    result.source = prepare_moment_tensor_source_stencils(g, source);
    result.local_material = workbench::source_material_at(forward.physical, source.physical_location);
    const char* definitions[]{"isotropic_diagonal_scale", "double_couple_scalar_moment",
        "opening_scale", "shear_opening_scale", "explicit_symmetric_tensor"};
    result.source_strength = definitions[forward_config.mechanism];
    result.forward_config = forward_config;

    auto& record = result.record;
    if (s.stations.empty()) record.positions = workbench::receiver_positions(forward_config);
    else {
        result.station_file = identify(s.stations);
        record.positions = read_stations(result.station_file->path);
        check_stable(*result.station_file);
    }
    record.grid = g;
    record.spatial_order = g.spatial_order;
    record.source = source;
    record.dt = record.first_time = tri.dt_s;
    record.samples = steps;
    record.trace_ids.resize(record.positions.size());
    std::iota(record.trace_ids.begin(), record.trace_ids.end(), 1);
    record.world_origin = {forward_config.world_origin[0], forward_config.world_origin[1]};
    record.cmp_bin = {forward_config.cmp_bin[0], forward_config.cmp_bin[1]};
    if (s.save_record) (void)workbench::native_record_storage_bytes(record);
    const auto trace_bytes = detail::checked_size_product(
        detail::checked_size_product(record.positions.size(), steps, "TRI trace count overflow"),
        3 * sizeof(float), "TRI host history overflow");
    require(trace_bytes <= workbench::native_record_budget, "TRI forward history exceeds 512 MiB");
    result.forward_plan = cuda::preflight_tri(forward.physical, record.positions, steps, tri, cuda::TriStage::Forward);
    return result;
}

PreparedExperiment prepare_replay(ExperimentSpec spec) {
    PreparedExperiment result;
    result.spec = std::move(spec);
    const auto& s = result.spec;
    require(s.config.empty() && s.forward_model.empty() && s.stations.empty(),
            "replay reads its receiver geometry from W3DR; forward-only keys are prohibited");
    require(s.cpml_frequency.has_value(), "replay requires cpml_frequency_hz (CPML tuning, not an assumed signal band)");
    result.record_file = identify(s.record);
    result.record = read_record(result.record_file->path);
    check_stable(*result.record_file);
    result.forward_file = record_origin(*result.record_file);
    result.reverse_file = identify(s.reverse_model);
    result.reverse = workbench::read_s3dm(result.reverse_file.path, {}, s.order.value_or(result.record.spatial_order));
    check_stable(result.reverse_file);
    require(!result.reverse.free_top, "TRI requires six-face CPML; the reverse model has a free top");
    auto& tri = result.spec.tri;
    tri.dt_s = s.dt_s.value_or(result.record.dt);
    tri.cpml_frequency_hz = *s.cpml_frequency;
    tri.design_frequency_hz = s.design_frequency;
    result.model_mode = !result.forward_file ? "unknown" :
        (result.forward_file->sha256 == result.reverse_file.sha256 ? "matched" : "different_model_file");
    require(s.model_mode == "auto" || s.model_mode == result.model_mode ||
            (s.model_mode == "perturbed" && result.model_mode == "different_model_file"),
            "record source provenance does not substantiate the requested model_mode");
    cuda::require_tri_record(record_view(result.record), result.reverse.physical.grid, tri.dt_s);
    return result;
}
} // namespace

ExperimentSpec read_experiment_spec(const fs::path& path) {
    ExperimentSpec spec;
    spec.path = fs::absolute(path).lexically_normal();
    const auto parent = spec.path.parent_path();
    std::ifstream input(spec.path);
    std::string line;
    require(bool(std::getline(input, line)) && (line == "Wave3DTri 1" || line == "Wave3DTri 1\r"),
            "expected Wave3DTri 1 config header");
    std::set<std::string> seen;
    std::size_t number = 1;
    while (std::getline(input, line)) {
        ++number;
        std::istringstream row(line);
        std::string key;
        if (!(row >> key) || key.front() == '#') continue;
        try {
            require(seen.insert(key).second, "duplicate key");
            if (key == "w3d") spec.config = relative_to(parent, path_token(row));
            else if (key == "forward_model") spec.forward_model = relative_to(parent, path_token(row));
            else if (key == "reverse_model") spec.reverse_model = relative_to(parent, path_token(row));
            else if (key == "record") spec.record = relative_to(parent, path_token(row));
            else if (key == "stations") spec.stations = relative_to(parent, path_token(row));
            else if (key == "out") spec.output = relative_to(parent, path_token(row));
            else if (key == "order") spec.order = read_value<int>(row);
            else if (key == "dt_s") spec.dt_s = read_value<double>(row);
            else if (key == "device") spec.tri.device = read_value<int>(row);
            else if (key == "batch") spec.batch = read_count(row);
            else if (key == "reverse_steps") spec.tri.steps = read_count(row);
            else if (key == "allow_tail") spec.tri.allow_tail = read_bool(row);
            else if (key == "profile") spec.tri.profile = read_bool(row);
            else if (key == "save_record") spec.save_record = read_bool(row);
            else if (key == "save_volumes") spec.save_volumes = read_bool(row);
            else if (key == "cpml_frequency_hz") spec.cpml_frequency = read_value<double>(row);
            else if (key == "design_frequency_hz") spec.design_frequency = read_value<double>(row);
            else if (key == "model_mode") spec.model_mode = read_value<std::string>(row);
            else if (key == "image_window") {
                spec.tri.image_begin = read_count(row);
                spec.tri.image_end = read_count(row);
            } else if (key == "search_box_m") {
                spec.roi.emplace();
                for (auto& coordinate : *spec.roi) coordinate = read_value<double>(row);
            } else if (key == "methods") {
                spec.tri.conditions.fill(false);
                for (std::string method; row >> method;) {
                    require(method.size() == 2 && method[0] == 'I' && method[1] >= '1' && method[1] <= '5',
                            "methods expects a space-separated list of I1..I5");
                    bool& enabled = spec.tri.conditions[method[1] - '1'];
                    require(!enabled, "duplicate imaging method");
                    enabled = true;
                }
            } else if (key == "snapshots") {
                for (row >> std::ws; !row.eof(); row >> std::ws) spec.snapshots.push_back(read_count(row));
            } else throw std::invalid_argument("unknown key");
            row >> std::ws;
            require(row.eof(), "unexpected trailing fields");
        } catch (const std::exception& error) {
            throw std::invalid_argument(spec.path.u8string() + ":" + std::to_string(number) +
                                        " (" + key + "): " + error.what());
        }
    }
    require(input.eof() && spec.batch > 0 && spec.batch <= 4096, "invalid config or batch outside 1..4096");
    require(spec.model_mode == "auto" || spec.model_mode == "matched" || spec.model_mode == "perturbed",
            "model_mode must be auto, matched or perturbed");
    require((!spec.record.empty() && !spec.reverse_model.empty()) ||
            (spec.record.empty() && !spec.config.empty()), "provide w3d or a W3DR with reverse_model");
    std::sort(spec.snapshots.begin(), spec.snapshots.end());
    require(std::adjacent_find(spec.snapshots.begin(), spec.snapshots.end()) == spec.snapshots.end(),
            "duplicate snapshot frame");
    return spec;
}

PreparedExperiment prepare_experiment(ExperimentSpec spec) {
    const bool synthesis = spec.record.empty();
    auto prepared = synthesis ? prepare_synthetic(std::move(spec)) : prepare_replay(std::move(spec));
    const auto& g = prepared.reverse.physical.grid;
    prepared.reverse_plan = cuda::preflight_tri(prepared.reverse.physical, prepared.record.positions,
                                               prepared.record.samples, prepared.spec.tri);
    prepared.spec.tri.device = prepared.reverse_plan.device;
    require(prepared.spec.snapshots.empty() || prepared.spec.snapshots.back() < prepared.reverse_plan.steps,
            "snapshot frame is past the final reverse frame");
    prepared.mask = receiver_search_mask(g, prepared.record.positions);
    if (prepared.spec.roi) restrict_search_mask(g, prepared.mask, *prepared.spec.roi);
    return prepared;
}

} // namespace wave3d::tri_experiment
