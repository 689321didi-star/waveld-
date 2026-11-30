#include "experiment_config.hpp"

#include "wave3d/cuda/forward_session.hpp"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <iostream>

namespace {
namespace fs = std::filesystem;
namespace n = wave3d;
namespace d = n::cuda;
namespace m = n::tri_experiment;
using Clock = std::chrono::steady_clock;

void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

double seconds(Clock::time_point start) {
    return std::chrono::duration<double>(Clock::now() - start).count();
}

std::string boolean(bool value) { return value ? "true" : "false"; }

void point(std::ostream& out, const n::PhysicalPoint3D& p) {
    out << '[' << p.x_m << ',' << p.y_m << ',' << p.z_m << ']';
}

void file_info(std::ostream& out, const m::FileInput& file) {
    out << "{\"path\":" << m::json_string(file.path.u8string()) << ",\"sha256\":"
        << m::json_string(file.sha256) << '}';
}

void file_info(std::ostream& out, const std::optional<m::FileInput>& file) {
    if (file) file_info(out, *file);
    else out << "null";
}

void plan_info(std::ostream& out, const d::TriPlan& plan) {
    out << "{\"required_device_bytes\":" << plan.required_bytes << ",\"imaging_device_bytes\":" << plan.imaging_bytes
        << ",\"free_device_bytes\":" << plan.free_bytes << ",\"total_device_bytes\":" << plan.total_bytes
        << ",\"device\":" << plan.device << ",\"device_name\":" << m::json_string(plan.device_name)
        << ",\"max_vp_m_s\":" << plan.max_vp_m_s << ",\"min_vs_m_s\":" << plan.min_vs_m_s
        << ",\"cfl_limit_s\":" << plan.cfl_limit_s << ",\"min_shear_points_per_wavelength\":";
    if (plan.min_shear_points_per_wavelength) out << *plan.min_shear_points_per_wavelength;
    else out << "null";
    out << '}';
}

void write_config(const fs::path& root, const m::PreparedExperiment& run) {
    fs::create_directory(root / "config");
    const auto& g = run.reverse.physical.grid;
    const auto& plan = run.reverse_plan;
    const auto& spec = run.spec;
    auto out = m::output_file(root / "config" / "resolved_config.json");
    out << "{\n\"input_config\":" << m::json_string(spec.path.u8string())
        << ",\n\"entry\":" << (run.source ? "\"synthetic\"" : "\"w3dr_replay\"")
        << ",\"model_mode\":" << m::json_string(run.model_mode)
        << ",\"output\":" << m::json_string(root.u8string())
        << ",\n\"grid\":{\"nx\":" << g.nx << ",\"ny\":" << g.ny << ",\"nz\":" << g.nz
        << ",\"dx_m\":" << g.dx_m << ",\"dy_m\":" << g.dy_m << ",\"dz_m\":" << g.dz_m
        << ",\"allocated\":[" << g.allocated_nx() << ',' << g.allocated_ny() << ',' << g.allocated_nz()
        << "],\"halo\":" << g.halo << ",\"spatial_order\":" << g.spatial_order << ",\"extent_end_m\":";
    point(out, n::physical_domain_max(g));
    out << "},\n\"boundary\":\"six_face_cpml\",\"cpml_faces\":[" << g.x_boundary.lower_absorbing
        << ',' << g.x_boundary.upper_absorbing << ',' << g.y_boundary.lower_absorbing << ','
        << g.y_boundary.upper_absorbing << ',' << g.z_boundary.lower_absorbing << ','
        << g.z_boundary.upper_absorbing << "],\"cpml_frequency_hz\":" << spec.tri.cpml_frequency_hz
        << ",\"cpml_reflection_target\":0.001,\"cpml_power\":2,\"cpml_kappa_max\":1,\"cfl_safety\":"
        << spec.tri.cfl_safety << ",\"design_frequency_hz\":";
    if (spec.tri.design_frequency_hz) out << *spec.tri.design_frequency_hz;
    else out << "null";
    out << ",\n\"dt_s\":" << plan.dt_s << ",\"samples\":" << plan.samples
        << ",\"record_first_s\":" << run.record.first_time << ",\"record_last_s\":" << plan.samples * plan.dt_s
        << ",\"receiver_count\":" << run.record.positions.size()
        << ",\"receiver_geometry\":\"forward/geometry.csv\",\"reverse_steps\":" << plan.steps
        << ",\"image_begin\":" << plan.image_begin << ",\"image_end_exclusive\":" << plan.image_end
        << ",\"allow_tail\":" << boolean(spec.tri.allow_tail) << ",\"batch\":" << spec.batch
        << ",\"profile\":" << boolean(spec.tri.profile) << ",\"save_record\":"
        << boolean(spec.save_record && run.source.has_value()) << ",\"save_volumes\":" << boolean(spec.save_volumes)
        << ",\"enabled\":[";
    for (std::size_t i = 0; i < 5; ++i) out << (i ? "," : "") << boolean(spec.tri.conditions[i]);
    out << "],\"snapshots\":[";
    for (std::size_t i = 0; i < spec.snapshots.size(); ++i) out << (i ? "," : "") << spec.snapshots[i];
    out << "],\"search_box_end_m\":";
    if (spec.roi) {
        out << '[';
        for (std::size_t i = 0; i < 6; ++i) out << (i ? "," : "") << (*spec.roi)[i];
        out << ']';
    } else out << "null";
    out << ",\"search_mask_nodes\":" << std::count(run.mask.begin(), run.mask.end(), std::uint8_t{1})
        << ",\n\"forward_preflight\":";
    if (run.forward_plan) plan_info(out, *run.forward_plan);
    else out << "null";
    out << ",\"reverse_preflight\":";
    plan_info(out, plan);
    out << "\n}\n";
    out.close();
}

void write_manifest(const fs::path& root, const m::PreparedExperiment& run,
                    const std::optional<m::FileInput>& record_artifact) {
    int driver, runtime;
    d::check(cudaDriverGetVersion(&driver), "query CUDA driver");
    d::check(cudaRuntimeGetVersion(&runtime), "query CUDA runtime");
    auto out = m::output_file(root / "config" / "manifest.json");
    out << "{\n\"source_revision_sha256\":" << m::json_string(TRI_M2_SOURCE_REVISION)
        << ",\"build_configuration\":" << m::json_string(TRI_M2_BUILD_CONFIGURATION)
        << ",\"cuda_architectures\":" << m::json_string(TRI_M2_CUDA_ARCHITECTURES)
        << ",\"cuda_runtime\":" << runtime << ",\"cuda_driver\":" << driver
        << ",\"propagation_precision_id\":" << d::CudaForwardSession::propagation_precision_id()
        << ",\"cuda_device\":" << run.reverse_plan.device << ",\"gpu\":" << m::json_string(run.reverse_plan.device_name)
        << ",\"coordinate_system\":\"local END metres\",\"record_components\":[\"Vx\",\"Vy\",\"Vz\"]"
        << ",\"velocity_unit\":\"m/s\",\"imaging_precision\":\"FP64 arithmetic and sums; FP32 mode input\""
        << ",\n\"model_mode\":" << m::json_string(run.model_mode)
        << ",\"record_model_provenance\":" << (run.source ? "\"generated_in_this_run\"" :
            (run.forward_file ? "\"w3dr_source_sidecar\"" : "\"unknown\""))
        << ",\"forward_model\":";
    file_info(out, run.forward_file);
    out << ",\"reverse_model\":";
    file_info(out, run.reverse_file);
    out << ",\"w3d\":";
    file_info(out, run.w3d_file);
    out << ",\"explicit_stations\":";
    file_info(out, run.station_file);
    out << ",\"record\":";
    file_info(out, record_artifact);
    out << ",\"synthetic_truth\":" << (run.source ? "\"evaluation/truth.json\"" : "null")
        << ",\"resolved_config\":\"config/resolved_config.json\",\"performance\":\"evaluation/performance.json\"\n}\n";
    out.close();
}

std::optional<m::EvaluationTruth> write_truth(const fs::path& root, const m::PreparedExperiment& run) {
    if (!run.source) return std::nullopt;
    const auto& s = run.source->source;
    const auto& c = *run.forward_config;
    const auto& mt = s.moment;
    const auto& material = run.local_material->material;
    const auto moduli = n::elastic_moduli(material);
    const char* mechanism[]{"isotropic_explosion", "double_couple", "tensile", "shear_tensile", "full_moment_tensor"};
    auto out = m::output_file(root / "evaluation" / "truth.json");
    out << "{\"source_end_m\":";
    point(out, s.physical_location);
    out << ",\"origin_time_s\":" << s.origin_time_s << ",\"delay_s\":" << s.wavelet.peak_delay_s
        << ",\"dominant_frequency_hz\":" << s.wavelet.dominant_frequency_hz
        << ",\"wavelet\":\"Ricker\",\"peak_rate_s_inv\":" << s.wavelet.peak_rate_s_inv
        << ",\"mechanism\":" << m::json_string(mechanism[c.mechanism]) << ",\"scale_definition\":"
        << m::json_string(run.source_strength) << ",\"input_scale_nm\":";
    if (c.mechanism == workbench::FullMomentTensor) out << "null";
    else out << c.moment;
    out << ",\"strike_dip_rake_deg\":[" << c.strike << ',' << c.source_dip << ',' << c.rake
        << "],\"tensile_angle_deg\":";
    if (c.mechanism == workbench::Mixed) out << c.tensile_angle_deg;
    else if (c.mechanism == workbench::Tensile) out << 90;
    else out << "null";
    out << ",\"moment_end_nm\":[" << mt.m_xx_nm << ',' << mt.m_yy_nm << ',' << mt.m_zz_nm << ','
        << mt.m_xy_nm << ',' << mt.m_xz_nm << ',' << mt.m_yz_nm << "],\"local_material_node_m\":";
    point(out, run.local_material->node);
    out << ",\"local_material\":{\"vp_m_s\":" << material.vp_m_s << ",\"vs_m_s\":" << material.vs_m_s
        << ",\"density_kg_m3\":" << material.density_kg_m3 << ",\"lambda_pa\":" << moduli.lambda_pa
        << ",\"mu_pa\":" << moduli.shear_modulus_pa << "}}\n";
    out.close();
    return m::EvaluationTruth{s.physical_location, s.origin_time_s, s.wavelet.peak_delay_s};
}

struct Performance {
    double forward{}, record_write{}, input{}, snapshots{};
    std::size_t peak_delta{}, forward_bytes{};
    std::size_t free_initial{};

    void observe() {
        std::size_t free, total;
        d::check(cudaMemGetInfo(&free, &total), "observe TRI CUDA memory");
        if (free < free_initial) peak_delta = std::max(peak_delta, free_initial - free);
    }
};

void synthesize(m::PreparedExperiment& run, Performance& performance) {
    if (!run.source) return;
    const auto start = Clock::now();
    const auto& model = run.forward ? run.forward->physical : run.reverse.physical;
    const auto& g = model.grid;
    const auto& plan = *run.forward_plan;
    const auto coefficients = n::prepare_elastic_coefficients(model);
    const auto cpml = n::prepare_cpml_profile(g,
        {plan.dt_s, plan.max_vp_m_s, run.spec.tri.cpml_frequency_hz, 1e-3, 2., 1., {}});
    const auto receivers = n::prepare_receiver_stencils(g, n::prepare_receiver_set(g, run.record.positions));
    d::CudaForwardSession forward(coefficients, *run.source, receivers, cpml, std::nullopt, plan.steps);
    performance.forward_bytes = forward.owned_device_bytes();
    require(performance.forward_bytes == plan.required_bytes, "TRI forward estimate differs from actual allocation");
    performance.observe();
    while (!forward.finished()) (void)forward.advance(run.spec.batch);
    run.record.values = forward.take_receiver_traces();
    run.record.propagation_precision = d::CudaForwardSession::propagation_precision_id();
    run.record.source_complete = true;
    performance.forward = seconds(start);
}

void write_plot_inputs(const fs::path& root, const workbench::Record& record) {
    auto geo = m::output_file(root / "forward" / "geometry.csv");
    geo << "x_m,y_m,z_m\n";
    std::vector<double> northings;
    for (const auto& p : record.positions) {
        geo << p.x_m << ',' << p.y_m << ',' << p.z_m << '\n';
        northings.push_back(p.y_m);
    }
    geo.close();
    std::sort(northings.begin(), northings.end());
    northings.erase(std::unique(northings.begin(), northings.end()), northings.end());
    const auto y = northings[northings.size() / 2];
    std::vector<std::size_t> selected;
    for (std::size_t r = 0; r < record.positions.size(); ++r)
        if (record.positions[r].y_m == y) selected.push_back(r);
    if (selected.size() < 2) {
        selected.resize(record.positions.size());
        for (std::size_t r = 0; r < selected.size(); ++r) selected[r] = r;
    }
    auto traces = m::output_file(root / "forward" / "representative_traces.csv");
    traces << "time_s,receiver,vx_m_s,vy_m_s,vz_m_s\n";
    const auto nr = std::min<std::size_t>(40, selected.size());
    for (std::size_t i = 0; i < nr; ++i) {
        const auto r = selected[i * selected.size() / nr];
        for (std::size_t j = 0; j < record.samples; ++j)
            traces << record.first_time + j * record.dt << ',' << r << ','
                   << workbench::record_sample(record, 0, r, j) << ','
                   << workbench::record_sample(record, 1, r, j) << ','
                   << workbench::record_sample(record, 2, r, j) << '\n';
    }
    traces.close();
}

void write_model_slices(const fs::path& folder, const n::PhysicalModel& model, const char* prefix) {
    const auto& g = model.grid;
    const std::array<std::size_t, 3> count{g.nx, g.ny, g.nz};
    const std::array<double, 3> spacing{g.dx_m, g.dy_m, g.dz_m};
    for (int fixed = 0; fixed < 3; ++fixed) {
        const auto a = fixed == 0 ? 1 : 0, b = fixed == 2 ? 1 : 2;
        const std::string plane[]{ "yz", "xz", "xy" };
        auto out = m::output_file(folder / (std::string(prefix) + "_" + plane[fixed] + ".csv"));
        out << "x_m,y_m,z_m,vp_m_s,vs_m_s,density_kg_m3\n";
        std::array<std::size_t, 3> index{};
        index[fixed] = count[fixed] / 2;
        for (index[b] = 0; index[b] < count[b]; ++index[b]) {
            for (index[a] = 0; index[a] < count[a]; ++index[a]) {
                const auto i = g.physical_linear_index(index[0], index[1], index[2]);
                out << index[0] * spacing[0] << ',' << index[1] * spacing[1] << ','
                    << index[2] * spacing[2] << ',' << model.vp_m_s[i] << ',' << model.vs_m_s[i]
                    << ',' << model.density_kg_m3[i] << '\n';
            }
        }
        out.close();
    }
}

void save_snapshot(const fs::path& folder, const d::TriSession& session,
                   n::ElasticWavefield& host, std::ostream& timeline) {
    const auto frame = *session.status().last_frame;
    session.download_wavefield(host);
    const std::array<const std::vector<float>*, 9> values{&host.vx_m_s, &host.vy_m_s, &host.vz_m_s,
        &host.sxx_pa, &host.syy_pa, &host.szz_pa, &host.sxy_pa, &host.sxz_pa, &host.syz_pa};
    const auto stress_time = frame.step ? frame.tau_s - .5 * session.plan().dt_s : 0.;
    const auto filename = "reverse_" + std::to_string(frame.step) + ".vti";
    workbench::write_wave_vti(folder / filename, host.grid, values, stress_time, frame.tau_s,
                             workbench::VtiEncoding::Appended);
    timeline << frame.step << ',' << frame.tau_s << ',' << frame.mapped_record_time_s << ',';
    if (frame.step) timeline << stress_time;
    timeline << ',' << filename << '\n';
}

void advance(const fs::path& root, d::TriSession& session, const m::ExperimentSpec& spec,
             Performance& performance) {
    std::optional<n::ElasticWavefield> host;
    std::ofstream timeline;
    const auto folder = root / "wavefield";
    if (!spec.snapshots.empty()) {
        fs::create_directory(folder);
        host.emplace(session.plan().grid);
        timeline = m::output_file(folder / "timeline.csv");
        timeline << "frame,velocity_tau_s,mapped_record_time_s,stress_tau_s,file\n";
    }
    std::size_t snapshot = 0;
    while (session.status().state != d::TriState::Completed) {
        auto count = spec.batch;
        if (snapshot < spec.snapshots.size())
            count = std::min(count, spec.snapshots[snapshot] + 1 - session.status().processed);
        session.advance(count);
        if (snapshot < spec.snapshots.size() && session.status().last_frame->step == spec.snapshots[snapshot]) {
            const auto start = Clock::now();
            save_snapshot(folder, session, *host, timeline);
            performance.snapshots += seconds(start);
            ++snapshot;
        }
    }
    if (timeline.is_open()) timeline.close();
    performance.observe();
}

void write_performance(const fs::path& root, const Performance& p, const m::PreparedExperiment& run,
                       const d::TriStatus& status, const m::ResultTimings& results, double total_s) {
    auto out = m::output_file(root / "evaluation" / "performance.json");
    const auto& t = status.timing;
    out << "{\"forward_s\":" << p.forward << ",\"record_write_s\":" << p.record_write
        << ",\"input_and_preflight_s\":" << p.input << ",\"reverse_wall_s\":" << t.wall_s;
    if (run.spec.tri.profile)
        out << ",\"reverse_propagation_s\":" << t.propagation_s << ",\"receiver_injection_s\":" << t.injection_s
            << ",\"mode_attributes_s\":" << t.mode_s << ",\"imaging_accumulation_s\":" << t.imaging_s
            << ",\"imaging_shared_s\":" << t.mode_s + t.imaging_s;
    out << ",\"profiling_enabled\":" << boolean(run.spec.tri.profile) << ",\"peak_search_s\":" << results.peak_search_s
        << ",\"result_output_s\":" << results.output_s << ",\"snapshot_s\":" << p.snapshots
        << ",\"total_s\":" << total_s << ",\"forward_device_bytes\":" << p.forward_bytes
        << ",\"reverse_device_bytes\":" << status.owned_device_bytes
        << ",\"peak_gpu_bytes_estimate\":" << p.peak_delta
        << ",\"imaging_device_bytes\":" << run.reverse_plan.imaging_bytes << "}\n";
    out.close();
}

void save_run(const fs::path& root, m::ExperimentSpec spec) {
    const auto start = Clock::now();
    require(fs::create_directories(root), "TRI requires a new output directory");
    try {
        spec.output = root;
        auto run = m::prepare_experiment(std::move(spec));
        auto log = m::output_file(root / "run.log");
        log << "preflight passed on " << run.reverse_plan.device_name << '\n';
        log << "forward provenance " << run.model_mode << '\n';
        if (!run.spec.design_frequency && !run.source)
            log << "record band unknown; design-band dispersion check skipped; CPML tuning independent\n";
        d::check(cudaSetDevice(run.reverse_plan.device), "select CLI CUDA device");
        Performance p;
        std::size_t unused;
        d::check(cudaMemGetInfo(&p.free_initial, &unused), "query CLI initial free memory");
        p.input = seconds(start);
        fs::create_directories(root / "evaluation");
        fs::create_directories(root / "forward");
        fs::create_directories(root / "model_slices");
        write_config(root, run);
        const auto truth = write_truth(root, run);
        synthesize(run, p); // Forward device buffers are released before reverse initialization.
        auto record_artifact = run.record_file;
        if (run.source && run.spec.save_record) {
            const auto write_start = Clock::now();
            const auto path = root / "forward" / "receivers.w3dr";
            workbench::write_native_record(path, run.record, {}, true);
            record_artifact = m::FileInput{path, m::file_sha256(path)};
            m::write_record_origin(*record_artifact, *run.forward_file);
            p.record_write = seconds(write_start);
        }
        write_manifest(root, run, record_artifact);
        write_plot_inputs(root, run.record);
        write_model_slices(root / "model_slices", run.reverse.physical, "reverse");
        if (run.forward) write_model_slices(root / "model_slices", run.forward->physical, "forward");
        d::TriSession session;
        session.initialize(run.reverse.physical, m::record_view(run.record), run.spec.tri);
        p.observe();
        advance(root, session, run.spec, p);
        auto raw = session.result();
        const m::ImagingResult volumes{std::move(raw.images), std::move(raw.peak_steps),
                                       std::move(raw.instantaneous_maxima)};
        const auto& plan = session.plan();
        const auto results = m::write_results(root, plan.grid, run.mask, volumes, plan.samples, plan.dt_s, truth,
            {plan.image_begin, plan.image_end, run.spec.save_volumes, run.spec.roi});
        write_performance(root, p, run, session.status(), results, seconds(start));
        log << "completed " << session.status().processed << " reverse frames, "
            << session.status().imaged_frames << " imaged\n";
        log.close();
        std::cout << "TRI completed: " << root.u8string() << '\n';
    } catch (const std::exception& error) {
        try {
            auto failure = m::output_file(root / "failure.log");
            failure << error.what() << '\n';
        } catch (...) { }
        throw;
    }
}

void print_preflight(const m::PreparedExperiment& run) {
    auto& out = std::cout;
    out << "{\"mode\":" << m::json_string(run.model_mode) << ",\"samples\":" << run.reverse_plan.samples
        << ",\"steps\":" << run.reverse_plan.steps << ",\"dt_s\":" << run.reverse_plan.dt_s
        << ",\"receivers\":" << run.record.positions.size() << ",\"forward\":";
    if (run.forward_plan) plan_info(out, *run.forward_plan);
    else out << "null";
    out << ",\"reverse\":";
    plan_info(out, run.reverse_plan);
    out << "}\n";
    if (!run.spec.design_frequency && !run.source)
        std::cerr << "TRI preflight: record band unknown; dispersion check skipped\n";
}

int batch(const fs::path& root, int argc, char** argv) {
    require(fs::create_directories(root), "TRI batch requires a new output directory");
    auto summary = m::output_file(root / "summary.json");
    summary << "{\"runs\":[\n";
    bool failed = false;
    for (int i = 3; i < argc; ++i) {
        const auto config = fs::u8path(argv[i]);
        const auto out = root / (std::to_string(i - 2) + "_" + config.stem().u8string());
        std::string error;
        try {
            save_run(fs::absolute(out).lexically_normal(), m::read_experiment_spec(config));
        } catch (const std::exception& e) {
            failed = true;
            error = e.what();
            std::cerr << config.u8string() << ": " << error << '\n';
        }
        if (i != 3) summary << ",\n";
        summary << "{\"config\":" << m::json_string(config.u8string()) << ",\"output\":"
                << m::json_string(out.u8string()) << ",\"completed\":" << boolean(error.empty())
                << ",\"error\":" << m::json_string(error) << '}';
    }
    summary << "\n]}\n";
    summary.close();
    return failed ? 1 : 0;
}
} // namespace

int main(int argc, char** argv) {
    try {
        const std::string command = argc > 1 ? argv[1] : "";
        if (command == "batch" && argc >= 4) return batch(fs::u8path(argv[2]), argc, argv);
        if (command == "preflight" && argc == 3) {
            print_preflight(m::prepare_experiment(m::read_experiment_spec(fs::u8path(argv[2]))));
            return 0;
        }
        if (command == "run" && (argc == 3 || (argc == 5 && std::string(argv[3]) == "--out"))) {
            auto spec = m::read_experiment_spec(fs::u8path(argv[2]));
            const auto out = argc == 5 ? fs::u8path(argv[4]) : spec.output;
            require(!out.empty(), "TRI run needs an output directory (out or --out)");
            save_run(fs::absolute(out).lexically_normal(), std::move(spec));
            return 0;
        }
        std::cerr << "Usage: tri_m2_experiment preflight CONFIG.tri | run CONFIG.tri [--out NEW_DIR]"
                     " | batch NEW_DIR CONFIG.tri ...\n";
        return 2;
    } catch (const std::exception& error) {
        std::cerr << "TRI: " << error.what() << '\n';
        return 1;
    }
}
