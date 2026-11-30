#include "tri_m1_record.hpp"
#include "tri_m1_results.hpp"
#include "wave3d/cuda/forward_session.hpp"
#include "wave3d/cuda/receiver_propagation.hpp"
#include "wave3d/cuda/tri_imaging.hpp"
#include "wave3d/numerics/elastic_validation.hpp"
#include "workbench/model.hpp"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <numeric>
#include <string>

namespace {
namespace n = wave3d;
namespace d = n::cuda;
namespace m = n::tri_m1;
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

constexpr n::ElasticMaterial material{3000, 1500, 2200};
constexpr double dt = 0.000375;
constexpr double frequency = 25;
constexpr double design_frequency = 60;
constexpr double cfl_safety = .85;
constexpr double cpml_reflection = .001;
constexpr std::size_t benchmark_samples = 1600;
constexpr n::Grid3D benchmark_grid{96, 96, 72, 5, 5, 5, 6, {12, 12}, {12, 12}, {12, 12}, 12};

void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

double seconds_since(Clock::time_point start) {
    return std::chrono::duration<double>(Clock::now() - start).count();
}

std::ofstream output(const fs::path& path) {
    std::ofstream stream;
    stream.exceptions(std::ios::failbit | std::ios::badbit);
    stream.open(path, std::ios::binary);
    stream.precision(std::numeric_limits<double>::max_digits10);
    return stream;
}

struct Event {
    Event() { d::check(cudaEventCreate(&handle), "create TRI timing event"); }
    Event(const Event&) = delete;
    Event& operator=(const Event&) = delete;
    ~Event() { (void)cudaEventDestroy(handle); }

    void record() const { d::check(cudaEventRecord(handle), "record TRI timing event"); }

    double elapsed_to(const Event& end) const {
        float ms = 0;
        d::check(cudaEventElapsedTime(&ms, handle, end.handle), "read TRI timing event");
        return ms * .001;
    }

    cudaEvent_t handle{};
};

struct FrameEvents {
    Event start, propagated, injected, modes, imaged;
};

struct Performance {
    std::size_t free_before{}, device_total{}, lowest_free{}, forward_device_bytes{}, imaging_device_bytes{};
    double forward{}, record_write{}, record_read{}, reverse_wall{}, propagation{}, injection{}, modes{},
        imaging{}, download{}, peak_search{}, output{}, total{};

    Performance() {
        d::check(cudaFree(nullptr), "initialize CUDA runtime");
        d::check(cudaMemGetInfo(&free_before, &device_total), "read initial CUDA memory");
        lowest_free = free_before;
    }

    void observe_memory() {
        std::size_t free_now, total_now;
        d::check(cudaMemGetInfo(&free_now, &total_now), "sample TRI CUDA memory");
        lowest_free = std::min(lowest_free, free_now);
    }

    void write(const fs::path& path) const {
        auto stream = ::output(path);
        stream << "{\n"
               << "  \"forward_s\": " << forward
               << ",\n  \"record_write_s\": " << record_write
               << ",\n  \"record_read_s\": " << record_read
               << ",\n  \"reverse_wall_s\": " << reverse_wall
               << ",\n  \"reverse_propagation_s\": " << propagation
               << ",\n  \"receiver_injection_s\": " << injection
               << ",\n  \"mode_attributes_s\": " << modes
               << ",\n  \"imaging_accumulation_s\": " << imaging
               << ",\n  \"imaging_shared_s\": " << modes + imaging
               << ",\n  \"download_s\": " << download
               << ",\n  \"peak_search_s\": " << peak_search
               << ",\n  \"output_s\": " << output
               << ",\n  \"total_s\": " << total
               << ",\n  \"peak_gpu_bytes_estimate\": " << free_before - lowest_free
               << ",\n  \"device_total_bytes\": " << device_total
               << ",\n  \"forward_device_bytes\": " << forward_device_bytes
               << ",\n  \"imaging_device_bytes\": " << imaging_device_bytes
               << ",\n  \"gpu_timing\": \"default stream CUDA events; one synchronization after all reverse frames\""
               << ",\n  \"memory_measurement\": \"lowest sampled cudaMemGetInfo free bytes relative to post-context baseline\"\n}\n";
        stream.close();
    }
};

n::ElasticNumericalReport preflight(const n::Grid3D& grid, std::size_t samples) {
    const n::SimulationConfig config{
        grid, {dt, samples * dt}, {3000, 3000, 1500, 1500, 2200, 2200},
        n::TopBoundary::Absorbing, {cfl_safety, design_frequency}};
    const auto errors = n::validate_staggered_elastic(config);
    if (!errors.empty()) throw std::runtime_error(errors.front());
    return n::elastic_numerical_report(config);
}

n::PreparedReceiverSet prepare_receivers(const n::Grid3D& grid,
                                         const std::vector<n::PhysicalPoint3D>& stations) {
    return n::prepare_receiver_stencils(grid, n::prepare_receiver_set(grid, stations));
}

std::vector<n::PhysicalPoint3D> regular_array(std::size_t count, double origin) {
    std::vector<n::PhysicalPoint3D> stations;
    stations.reserve(count * count);
    for (std::size_t iy = 0; iy < count; ++iy) {
        for (std::size_t ix = 0; ix < count; ++ix) {
            stations.push_back({origin + 10 * ix, origin + 10 * iy, 10});
        }
    }
    return stations;
}

struct EventSource {
    n::MomentTensorSource source;
    const char* mechanism;
    double opening_deg;
};

EventSource synthetic_source(const n::PhysicalModel& model, const std::string& experiment,
                             const n::PhysicalPoint3D& position, bool smoke) {
    workbench::Config config;
    config.source[0] = position.x_m;
    config.source[1] = position.y_m;
    config.source[2] = position.z_m;
    config.source_origin_time_s = smoke ? 0 : .03;
    config.delay = smoke ? .006 : .06;
    config.frequency = frequency;
    config.moment = 1e10;
    config.strike = 25;
    config.source_dip = 55;
    config.rake = 40;
    config.tensile_angle_deg = 45;
    config.free_top = false;
    const char* mechanism = "double_couple";
    double opening = 0;
    config.mechanism = workbench::DoubleCouple;
    if (experiment == "E1") {
        config.mechanism = workbench::Explosion;
        mechanism = "isotropic_explosion";
    } else if (experiment == "E3") {
        config.mechanism = workbench::Tensile;
        mechanism = "tensile";
        opening = 90;
    } else if (experiment == "E4") {
        config.mechanism = workbench::Mixed;
        mechanism = "shear_tensile";
        opening = 45;
    }
    return {workbench::source(config, model), mechanism, opening};
}

void write_truth(const fs::path& path, const EventSource& event) {
    const auto& s = event.source;
    const auto& x = s.physical_location;
    const auto& mt = s.moment;
    auto stream = output(path);
    const double norm = std::sqrt(mt.m_xx_nm * mt.m_xx_nm + mt.m_yy_nm * mt.m_yy_nm +
        mt.m_zz_nm * mt.m_zz_nm + 2 * (mt.m_xy_nm * mt.m_xy_nm + mt.m_xz_nm * mt.m_xz_nm +
                                       mt.m_yz_nm * mt.m_yz_nm));
    stream << "{\"mechanism\":\"" << event.mechanism << "\",\"source_end_m\":[" << x.x_m << ','
           << x.y_m << ',' << x.z_m << "],\"origin_time_s\":" << s.origin_time_s
           << ",\"delay_s\":" << s.wavelet.peak_delay_s << ",\"dominant_frequency_hz\":"
           << s.wavelet.dominant_frequency_hz << ",\"peak_rate_s_inv\":" << s.wavelet.peak_rate_s_inv
           << ",\"strike_dip_rake_deg\":[25,55,40],\"opening_deg\":" << event.opening_deg
           << ",\"mechanism_scale_nm\":1e10,\"moment_end_nm\":[" << mt.m_xx_nm << ',' << mt.m_yy_nm
           << ',' << mt.m_zz_nm << ',' << mt.m_xy_nm << ',' << mt.m_xz_nm << ',' << mt.m_yz_nm
           << "],\"moment_frobenius_norm_nm\":" << norm << "}\n";
    stream.close();
}

void write_config(const fs::path& folder, const std::string& experiment, const n::Grid3D& g,
                  const m::RecordInput& record, const n::ElasticNumericalReport& numbers,
                  const std::array<bool, 5>& enabled) {
    auto config = output(folder / "config.json");
    config << "{\"experiment\":\"" << experiment << "\",\"grid\":{\"nx\":" << g.nx
           << ",\"ny\":" << g.ny << ",\"nz\":" << g.nz << ",\"dx_m\":" << g.dx_m
           << ",\"dy_m\":" << g.dy_m << ",\"dz_m\":" << g.dz_m
           << ",\"origin_end_m\":[0,0,0],\"allocated\":[" << g.allocated_nx() << ','
           << g.allocated_ny() << ',' << g.allocated_nz() << "],\"halo\":" << g.halo
           << ",\"spatial_order\":" << g.spatial_order << "},\n"
           << "\"material\":{\"vp_m_s\":3000,\"vs_m_s\":1500,\"density_kg_m3\":2200},"
           << "\"boundary\":\"six_face_cpml\",\"cpml_cells\":" << g.x_boundary.lower_absorbing
           << ",\"cpml_target_reflection\":" << cpml_reflection << ",\"cpml_power\":2,\"cpml_kappa_max\":1,"
           << "\"cpml_profile_frequency_hz\":" << frequency << ",\"design_frequency_hz\":" << design_frequency
           << ",\"safe_cfl_dt_s\":" << numbers.cfl_dt_limit_s << ",\"cfl_fraction\":" << numbers.cfl_fraction
           << ",\"min_s_points_per_wavelength\":" << numbers.shear_points_per_wavelength[0]
           << ",\"time_samples_per_period\":" << numbers.time_samples_per_period
           << ",\"s_axis_phase_velocity_ratio\":" << numbers.worst_axis_phase_velocity_ratio
           << ",\"s_axis_group_velocity_ratio\":" << numbers.worst_axis_group_velocity_ratio << ",\n"
           << "\"dt_s\":" << record.dt_s << ",\"samples\":" << record.samples
           << ",\"receiver_count\":" << record.positions.size() << ",\"record_first_s\":"
           << record.first_time_s << ",\"record_last_s\":" << dt * record.samples
           << ",\"imaging_first_step\":0,\"imaging_last_step\":" << record.samples - 1
           << ",\"integration_weight_s\":" << dt << ",\"tail_frames\":0,\"enabled\":[";
    for (std::size_t c = 0; c < enabled.size(); ++c) {
        if (c) config << ',';
        config << (enabled[c] ? "true" : "false");
    }
    config << "]}\n";
    config.close();

    int device_id, runtime_version, driver_version;
    cudaDeviceProp device{};
    d::check(cudaGetDevice(&device_id), "read TRI CUDA device");
    d::check(cudaGetDeviceProperties(&device, device_id), "read TRI CUDA properties");
    d::check(cudaRuntimeGetVersion(&runtime_version), "read CUDA runtime version");
    d::check(cudaDriverGetVersion(&driver_version), "read CUDA driver version");
    auto manifest = output(folder / "manifest.json");
    manifest << "{\"source_revision_sha256\":\"" << TRI_M1_SOURCE_REVISION
             << "\",\"build_configuration\":\"" << TRI_M1_BUILD_CONFIGURATION << "\",\"cuda_architectures\":\""
             << TRI_M1_CUDA_ARCHITECTURES << "\",\"cuda_runtime\":" << runtime_version << ",\"cuda_driver\":"
             << driver_version << ",\"gpu\":\"" << device.name << "\",\"propagation_precision_id\":"
             << d::CudaForwardSession::propagation_precision_id()
             << ",\"imaging_precision\":\"FP64 arithmetic and sums, FP32 mode input\","
             << "\"scale\":1,\"coordinate_convention\":\"local END metres\","
             << "\"array_order\":\"physical x fastest, then y, then z\","
             << "\"components\":[\"Vx\",\"Vy\",\"Vz\"],\"velocity_unit\":\"m/s\","
             << "\"record\":\"forward/receivers.w3dr\",\"geometry\":\"forward/geometry.csv\","
             << "\"record_traces\":\"receiver-major, sample-minor\",\"reverse_sign\":-1,"
             << "\"image_sampling\":\"post-injection rectangle sum on k=0..N-1; no tail\","
             << "\"invalid_peak_frame\":4294967295}\n";
    manifest.close();
}

void write_record_diagnostics(const fs::path& folder, const m::RecordInput& record) {
    auto geometry = output(folder / "forward" / "geometry.csv");
    geometry << "x_m,y_m,z_m\n";
    std::vector<double> northings;
    for (const auto& p : record.positions) {
        geometry << p.x_m << ',' << p.y_m << ',' << p.z_m << '\n';
        northings.push_back(p.y_m);
    }
    geometry.close();
    std::sort(northings.begin(), northings.end());
    northings.erase(std::unique(northings.begin(), northings.end()), northings.end());
    const auto center_y = northings[northings.size() / 2];
    auto traces = output(folder / "forward" / "representative_traces.csv");
    traces << "time_s,receiver,vx_m_s,vy_m_s,vz_m_s\n";
    for (std::size_t r = 0; r < record.positions.size(); ++r) {
        if (record.positions[r].y_m != center_y) continue;
        for (std::size_t j = 0; j < record.samples; ++j) {
            const auto i = r * record.samples + j;
            traces << record.first_time_s + j * record.dt_s << ',' << r << ','
                   << record.traces[0][i] << ',' << record.traces[1][i] << ',' << record.traces[2][i] << '\n';
        }
    }
    traces.close();
}

struct ImageDiagnostics {
    bool all_zero = true;
    double cauchy_ps = 0;
    double cauchy_time = 0;
};

ImageDiagnostics image_checks(const d::TriImageVolumes& result, double weight) {
    ImageDiagnostics summary;
    for (const auto& image : result.images) {
        for (double value : image) {
            require(std::isfinite(value) && value >= 0, "Invalid TRI image value");
            summary.all_zero = summary.all_zero && value == 0;
        }
    }
    const auto& a = result.images;
    if (a[3].empty()) return summary;
    for (std::size_t i = 0; i < a[3].size(); ++i) {
        const double lhs = a[3][i] * a[3][i];
        if (lhs == 0) continue;
        if (!a[1].empty() && !a[2].empty())
            summary.cauchy_ps = std::max(summary.cauchy_ps, (lhs - a[1][i] * a[2][i]) / lhs);
        if (!a[4].empty())
            summary.cauchy_time = std::max(summary.cauchy_time, (lhs - weight * a[4][i]) / lhs);
    }
    return summary;
}

void write_diagnostics(const fs::path& path, const m::RecordInput& record,
                       const ImageDiagnostics& checked, const std::optional<m::EvaluationTruth>& truth) {
    const auto tail = std::min(record.samples, std::size_t(std::ceil(.08 / dt)));
    auto stream = output(path);
    stream << "{\"first_frame\":{\"k\":0,\"record_index\":" << record.samples - 1
           << ",\"tau_s\":0,\"mapped_time_s\":" << record.samples * dt
           << ",\"stress_time_s\":null},\"last_frame\":{\"k\":" << record.samples - 1
           << ",\"record_index\":0,\"tau_s\":" << (record.samples - 1) * dt
           << ",\"mapped_time_s\":" << dt << ",\"stress_time_s\":" << (record.samples - 1.5) * dt
           << "},\"cauchy_positive_relative_excess_ps\":" << checked.cauchy_ps
           << ",\"cauchy_positive_relative_excess_time\":" << checked.cauchy_time
           << ",\"all_images_zero\":" << (checked.all_zero ? "true" : "false")
           << ",\"record_tail_s\":" << tail * dt << ",\"tail_energy_fraction_by_component\":[";
    for (std::size_t c = 0; c < record.traces.size(); ++c) {
        const auto& trace = record.traces[c];
        double energy = 0, late = 0;
        for (std::size_t i = 0; i < trace.size(); ++i) {
            const double square = double(trace[i]) * trace[i];
            energy += square;
            if (i % record.samples >= record.samples - tail) late += square;
        }
        if (c) stream << ',';
        stream << (energy > 0 ? late / energy : 0);
    }
    stream << ']';
    if (truth) {
        double rmax = 0;
        for (const auto& station : record.positions) {
            rmax = std::max(rmax, std::hypot(station.x_m - truth->position.x_m,
                station.y_m - truth->position.y_m, station.z_m - truth->position.z_m));
        }
        stream << ",\"evaluation_farthest_station_m\":" << rmax
               << ",\"evaluation_p_center_s\":" << truth->onset_s + truth->delay_s + rmax / 3000
               << ",\"evaluation_s_center_s\":" << truth->onset_s + truth->delay_s + rmax / 1500;
    }
    stream << "}\n";
    stream.close();
}

d::TriImageVolumes image_record(const n::ElasticCoefficients& coefficients, const n::CpmlProfile& cpml,
                               const m::RecordInput& input, const std::array<bool, 5>& enabled,
                               Performance& performance) {
    const auto& grid = coefficients.grid;
    const auto receivers = prepare_receivers(grid, input.positions);
    require(input.samples <= d::DeviceTriImages::invalid_step, "TRI frame count exceeds UInt32 index range");
    d::ReceiverPropagation reverse(coefficients, cpml, receivers, input.traces, input.samples);
    d::DeviceTriImages images(grid, enabled);
    performance.imaging_device_bytes = images.owned_device_bytes();
    const std::vector<FrameEvents> timeline(input.samples);
    performance.observe_memory();
    const auto start = Clock::now();
    const double tolerance = 8 * std::numeric_limits<double>::epsilon() * input.samples * dt;
    for (std::size_t k = 0; k < input.samples; ++k) {
        const auto& marks = timeline[k];
        marks.start.record();
        const auto frame = reverse.advance_frame(marks.propagated.handle);
        marks.injected.record();
        const auto j = input.samples - 1 - k;
        require(frame.step == k && frame.record_sample == j &&
                std::abs(frame.tau_s - k * dt) <= tolerance &&
                std::abs(frame.mapped_record_time_s - (j + 1) * dt) <= tolerance,
                "TRI reverse-frame index or clock mismatch");
        images.update(reverse.wavefield().const_view(), static_cast<std::uint32_t>(k), dt, marks.modes.handle);
        marks.imaged.record();
    }
    d::check(cudaEventSynchronize(timeline.back().imaged.handle), "finish TRI reverse imaging");
    performance.reverse_wall = seconds_since(start);
    performance.observe_memory();
    for (const auto& marks : timeline) {
        performance.propagation += marks.start.elapsed_to(marks.propagated);
        performance.injection += marks.propagated.elapsed_to(marks.injected);
        performance.modes += marks.injected.elapsed_to(marks.modes);
        performance.imaging += marks.modes.elapsed_to(marks.imaged);
    }
    const auto download_start = Clock::now();
    auto result = images.download();
    performance.download = seconds_since(download_start);
    return result;
}

void run(const fs::path& folder, const std::string& experiment, const std::array<bool, 5>& enabled,
         const fs::path& external = {}, bool smoke = false, bool zero = false) {
    const auto start = Clock::now();
    require(fs::create_directories(folder), "TRI-M1 requires a new output directory");
    fs::create_directory(folder / "forward");
    fs::create_directory(folder / "evaluation");
    const auto grid = smoke ? n::Grid3D{20, 20, 20, 5, 5, 5, 6, {8, 8}, {8, 8}, {8, 8}, 12} : benchmark_grid;
    const auto samples = smoke ? std::size_t{96} : benchmark_samples;
    const auto numbers = preflight(grid, samples);
    const auto model = n::make_homogeneous_model(grid, material);
    const auto coefficients = n::prepare_elastic_coefficients(model);
    const auto cpml = n::prepare_cpml_profile(grid, {dt, 3000, frequency, cpml_reflection, 2, 1, {}});
    const auto path = folder / "forward" / "receivers.w3dr";
    Performance performance;
    std::optional<m::EvaluationTruth> truth;
    m::RecordInput record;
    if (external.empty()) {
        const auto stations = regular_array(smoke ? 4 : 40, smoke ? 30 : 40);
        const auto event = synthetic_source(model, experiment,
            smoke ? n::PhysicalPoint3D{47.5, 46.25, 31.5} : n::PhysicalPoint3D{233.75, 231.25, 152.5}, smoke);
        truth = m::EvaluationTruth{event.source.physical_location, event.source.origin_time_s,
                                   event.source.wavelet.peak_delay_s};
        write_truth(folder / "evaluation" / "truth.json", event);
        m::Traces traces;
        if (zero) {
            for (auto& trace : traces) trace.resize(samples * stations.size());
        } else {
            const auto stage = Clock::now();
            const auto receivers = prepare_receivers(grid, stations);
            const auto source = n::prepare_moment_tensor_source_stencils(grid, event.source);
            d::CudaForwardSession forward(coefficients, source, receivers, cpml, std::nullopt, samples);
            performance.forward_device_bytes = forward.owned_device_bytes();
            performance.observe_memory();
            const auto final = forward.advance_remaining();
            require(final.velocity_time_s == samples * dt, "Wrong forward record end time");
            traces = forward.take_receiver_traces();
            performance.forward = seconds_since(stage);
        }
        auto stage = Clock::now();
        m::write_forward_w3dr(path, grid, stations, event.source, traces, samples, dt,
                            d::CudaForwardSession::propagation_precision_id());
        performance.record_write = seconds_since(stage);
        stage = Clock::now();
        record = m::read_tri_w3dr(path, grid, dt);
        performance.record_read = seconds_since(stage);
        m::verify_w3dr_roundtrip(record, stations, traces, samples, dt);
    } else {
        auto stage = Clock::now();
        fs::copy_file(external, path);
        performance.record_write = seconds_since(stage);
        stage = Clock::now();
        record = m::read_tri_w3dr(path, grid, dt);
        performance.record_read = seconds_since(stage);
    }
    std::cout << experiment << " receivers=" << record.positions.size() << " samples=" << record.samples
              << " dt_s=" << dt << " safe_cfl_s=" << numbers.cfl_dt_limit_s << std::endl;
    auto stage = Clock::now();
    write_config(folder, experiment, grid, record, numbers, enabled);
    write_record_diagnostics(folder, record);
    performance.output = seconds_since(stage);

    const auto mask = m::receiver_search_mask(grid, record.positions);
    auto result = image_record(coefficients, cpml, record, enabled, performance);
    const auto checked = image_checks(result, dt * record.samples);
    const double tolerance = 8 * std::numeric_limits<double>::epsilon() * record.samples;
    require(checked.cauchy_ps <= tolerance && checked.cauchy_time <= tolerance,
            "TRI image Cauchy-Schwarz validation failed");
    if (smoke) require(checked.all_zero == zero, "Unexpected zero or nonzero smoke-test images");
    const m::ImagingResult data{std::move(result.images), std::move(result.peak_steps),
                               std::move(result.instantaneous_maxima)};
    const auto timing = m::write_results(folder, grid, mask, data, record.samples, dt, truth);
    stage = Clock::now();
    write_diagnostics(folder / "evaluation" / "diagnostics.json", record, checked, truth);
    performance.output += timing.output_s + seconds_since(stage);
    performance.peak_search = timing.peak_search_s;
    performance.total = seconds_since(start);
    performance.write(folder / "evaluation" / "performance.json");
    std::cout << "completed " << experiment << " total_s=" << performance.total
              << " reverse_s=" << performance.reverse_wall << " shared_imaging_kernel_s="
              << performance.modes + performance.imaging << " output=" << folder.u8string() << '\n';
}

std::array<bool, 5> parse_methods(const std::string& values) {
    std::array<bool, 5> enabled{};
    for (std::size_t start = 0;;) {
        const auto end = values.find(',', start);
        const auto id = values.substr(start, end - start);
        require(id.size() == 2 && id[0] == 'I' && id[1] >= '1' && id[1] <= '5',
                "Methods must be a comma-separated list of I1 through I5");
        const auto index = static_cast<std::size_t>(id[1] - '1');
        require(!enabled[index], "Duplicate TRI imaging method");
        enabled[index] = true;
        if (end == std::string::npos) return enabled;
        start = end + 1;
    }
}

void integration() {
    m::check_locator();
    const auto unique = std::chrono::high_resolution_clock::now().time_since_epoch().count();
    const auto folder = fs::temp_directory_path() / ("wave3d-tri-m1-integration-" + std::to_string(unique));
    require(fs::create_directory(folder), "Cannot create TRI-M1 integration directory");
    std::cout << "integration artifacts=" << folder.u8string() << std::endl;
    m::test_record_adapter(folder / "record");
    run(folder / "zero", "integration-zero", {true, true, true, true, true}, {}, true, true);
    run(folder / "signal", "integration-signal", {true, true, true, true, true}, {}, true);
}
} // namespace

int main(int argc, char** argv) {
    try {
        if (argc == 2 && std::string(argv[1]) == "--integration") {
            integration();
            return 0;
        }
        require((argc == 5 || argc == 7) && std::string(argv[3]) == "--out",
            "Usage: tri_m1_experiment (--case E1|E2|E3|E4 | --record INPUT.w3dr) --out NEW_DIR [--methods I1,I2,I3,I4,I5]");
        const std::string command = argv[1];
        const std::string argument = argv[2];
        const auto folder = fs::u8path(argv[4]);
        auto enabled = std::array<bool, 5>{true, true, true, true, true};
        if (argc == 7) {
            require(std::string(argv[5]) == "--methods", "Expected --methods");
            enabled = parse_methods(argv[6]);
        }
        if (command == "--record") {
            run(folder, "replay", enabled, fs::u8path(argument));
        } else {
            require(command == "--case" && (argument == "E1" || argument == "E2" ||
                argument == "E3" || argument == "E4"), "Unknown TRI-M1 experiment");
            run(folder, argument, enabled);
        }
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "TRI-M1: " << error.what() << '\n';
        return 1;
    }
}
