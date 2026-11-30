#include "tri/record_input.hpp"
#include "wave3d/cuda/forward_session.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>

namespace {
namespace n = wave3d;
namespace d = n::cuda;
namespace fs = std::filesystem;
constexpr double dt = .000375;
constexpr std::size_t frames = 128;

void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

template<class F>
void reject(F operation, std::string_view message) {
    try { operation(); }
    catch (const std::exception& error) {
        if (std::string_view(error.what()).find(message) != std::string_view::npos) return;
        throw;
    }
    throw std::runtime_error("Accepted invalid input: " + std::string(message));
}

n::Grid3D grid(std::size_t nx, std::size_t ny, std::size_t nz, std::size_t pml) {
    return {nx, ny, nz, 5, 5, 5, 6, {pml, pml}, {pml, pml}, {pml, pml}, 12};
}

n::PhysicalModel two_layer(const n::Grid3D& grid) {
    return n::make_horizontal_layered_model(grid, {{0, {2800, 1500, 2200}},
                                                   {100, {3500, 1900, 2400}}});
}

void text_file(const fs::path& path, const std::string& contents) {
    require(!fs::exists(path), "fixture already exists");
    std::ofstream out(path, std::ios::binary);
    out.exceptions(std::ios::badbit | std::ios::failbit);
    out << contents;
    out.close();
}

workbench::Config config(const n::Grid3D& g, n::PhysicalPoint3D p, std::size_t samples) {
    workbench::Config c;
    c.nx = int(g.nx); c.ny = int(g.ny); c.nz = int(g.nz);
    c.pml = int(g.x_boundary.lower_absorbing); c.free_top = false;
    c.spacing = g.dx_m; c.dt_ms = .375f; c.automatic_dt = false;
    c.steps = int(samples); c.preset = 0;
    c.source[0] = p.x_m; c.source[1] = p.y_m; c.source[2] = p.z_m;
    c.moment = 1e10; c.frequency = 25; c.source_origin_time_s = .03; c.delay = .06;
    c.strike = 25; c.source_dip = 55; c.rake = 40; c.mechanism = workbench::DoubleCouple;
    return c;
}

void prepare_fixtures(const fs::path& path, const fs::path& existing_full) {
    require(fs::create_directories(path), "fixture directory must be new");
    const auto uniform = grid(96, 96, 72, 12);
    workbench::write_s3dm(path / "uniform.s3dm", {n::make_homogeneous_model(uniform, {3000,1500,2200}), false});
    auto c = config(uniform, {233.75, 231.25, 152.5}, 1600);
    c.rx = c.ry = 40;
    c.receiver_origin[0] = c.receiver_origin[1] = 40;
    c.receiver_origin[2] = 10;
    c.receiver_spacing[0] = c.receiver_spacing[1] = 10;
    workbench::write_config(path / "uniform.w3d", c, "uniform.s3dm");
    text_file(path / "uniform.tri", "Wave3DTri 1\nw3d uniform.w3d\nout uniform-result\n"
              "model_mode matched\nprofile 1\ndesign_frequency_hz 60\n");

    const auto small_grid = grid(48, 48, 40, 8);
    auto small = two_layer(small_grid);
    workbench::write_s3dm(path / "two_layer.s3dm", {small, false});
    for (auto& v : small.vp_m_s) v *= .95f;
    for (auto& v : small.vs_m_s) v *= .95f;
    workbench::write_s3dm(path / "perturbed.s3dm", {small, false});
    c = config(small_grid, {118.75, 116.25, 122.5}, 820);
    c.frequency = 35; c.source_origin_time_s = .01; c.delay = .045;
    c.mechanism = workbench::Mixed; c.tensile_angle_deg = 45;
    c.rx = c.ry = 11;
    c.receiver_origin[0] = c.receiver_origin[1] = 40;
    c.receiver_origin[2] = 15;
    c.receiver_spacing[0] = c.receiver_spacing[1] = 15;
    workbench::write_config(path / "two_layer.w3d", c, "two_layer.s3dm");
    std::string stations = "x_m,y_m,z_m\n";
    for (int y = 0; y < 11; ++y) for (int x = 0; x < 11; ++x)
        stations += std::to_string(40 + 15 * x) + ',' + std::to_string(40 + 15 * y) + ',' +
                    std::to_string(15.0 + .5 * ((x + y) % 3)) + '\n';
    text_file(path / "stations.csv", stations);
    text_file(path / "two_layer.tri", "Wave3DTri 1\nw3d two_layer.w3d\nstations stations.csv\n"
              "out two-layer-result\nmodel_mode matched\nprofile 1\nsnapshots 0 420 819\n");
    text_file(path / "perturbed.tri", "Wave3DTri 1\nw3d two_layer.w3d\nstations stations.csv\n"
              "out perturbed-result\nreverse_model perturbed.s3dm\nmodel_mode perturbed\nprofile 1\n");
    text_file(path / "replay.tri", "Wave3DTri 1\nrecord two-layer-result/forward/receivers.w3dr\n"
              "out replay-result\nreverse_model perturbed.s3dm\ncpml_frequency_hz 35\n"
              "design_frequency_hz 35\nmodel_mode perturbed\nmethods I1 I2 I3 I4 I5\n");

    c.rx = 10; c.ry = 1;
    c.receiver_line_end = std::array<double, 2>{180, 155};
    workbench::write_config(path / "oblique_line.w3d", c, "two_layer.s3dm");
    text_file(path / "oblique_line.tri", "Wave3DTri 1\nw3d oblique_line.w3d\nout line-result\n"
              "methods I1 I4\nreverse_steps 840\nallow_tail 1\nimage_window 100 840\n"
              "save_volumes 0\nsnapshots 839\nsearch_box_m 30 200 30 200 40 165\n");

    if (!existing_full.empty()) {
        auto full = workbench::read_s3dm(existing_full);
        const auto& v = full.physical.vp_m_s;
        const auto& g = full.physical.grid;
        const auto plane = g.nx * g.ny;
        std::size_t first_change = 1;
        while (first_change < g.nz && v[first_change * plane] == v[0]) ++first_change;
        std::cout << "Original " << g.nx << 'x' << g.ny << 'x' << g.nz << " spacing=" << g.dx_m
                  << " free_top=" << full.free_top << " cpml=" << g.x_boundary.lower_absorbing
                  << " first Vp change depth=" << first_change * g.dz_m << " m\n";
        // Explicit compatibility fixture. Preserve the original physical
        // arrays, and change only the imported top boundary in the new file.
        full.free_top = false;
        full.physical.grid.z_boundary.lower_absorbing = full.physical.grid.z_boundary.upper_absorbing;
        workbench::write_s3dm(path / "two_layer_200_absorbing.s3dm", full);
        c = config(full.physical.grid, {501.25, 498.75, 551.25}, 1280);
        c.source_origin_time_s = .02; c.delay = .055;
        c.rx = c.ry = 17;
        c.receiver_origin[0] = c.receiver_origin[1] = 300;
        c.receiver_origin[2] = 250;
        c.receiver_spacing[0] = c.receiver_spacing[1] = 25;
        workbench::write_config(path / "two_layer_200.w3d", c, "two_layer_200_absorbing.s3dm");
        text_file(path / "two_layer_200.tri", "Wave3DTri 1\nw3d two_layer_200.w3d\n"
                  "out two-layer-200-result\nmodel_mode matched\nprofile 1\n");
    }
}

workbench::Record forward(const n::PhysicalModel& model, const d::TriConfig& config,
                          const std::vector<n::PhysicalPoint3D>& positions) {
    const auto& g = model.grid;
    const auto source = n::prepare_moment_tensor_source_stencils(g, n::prepare_moment_tensor_source(
        g, {34.75, 37.25, 39.5}, 0, n::double_couple_from_strike_dip_rake(1e10,25,55,40), {25, .012, 1}));
    const auto receivers = n::prepare_receiver_stencils(g, n::prepare_receiver_set(g, positions));
    const auto coefficients = n::prepare_elastic_coefficients(model);
    const auto cpml = n::prepare_cpml_profile(g, {dt, 3000, config.cpml_frequency_hz, 1e-3, 2., 1., {}});
    d::CudaForwardSession session(coefficients, source, receivers, cpml, std::nullopt, frames);
    (void)session.advance_remaining();
    workbench::Record record;
    record.grid = g;
    record.positions = positions;
    record.source = source.source;
    record.samples = frames;
    record.dt = record.first_time = dt;
    record.source_complete = true;
    record.values = session.take_receiver_traces();
    return record;
}

bool equal(const d::TriImageVolumes& a, const d::TriImageVolumes& b) {
    return a.images == b.images && a.peak_steps == b.peak_steps &&
           a.instantaneous_maxima == b.instantaneous_maxima;
}

std::array<const std::vector<float>*, 9> fields(const n::ElasticWavefield& host) {
    return {&host.vx_m_s, &host.vy_m_s, &host.vz_m_s, &host.sxx_pa, &host.syy_pa,
            &host.szz_pa, &host.sxy_pa, &host.sxz_pa, &host.syz_pa};
}

void check_same_wave(const n::ElasticWavefield& a, const n::ElasticWavefield& b) {
    const auto x = fields(a), y = fields(b);
    for (int i = 0; i < 9; ++i) require(*x[i] == *y[i], "reverse wavefield differs from M1 stepper");
}

void controls(const fs::path& root) {
    const auto g = grid(19, 18, 17, 4);
    const n::PhysicalModel model = n::make_homogeneous_model(g, {3000,1500,2200});
    const std::vector<n::PhysicalPoint3D> stations{{20.25, 34., 12.5}, {41.75, 34.5, 12.},
                                                  {50., 46.75, 26.25}};
    d::TriConfig config;
    config.dt_s = dt;
    config.cpml_frequency_hz = 25;
    config.design_frequency_hz = 25;
    const auto recording = forward(model, config, stations);
    const auto s3dm = root / "uniform.s3dm";
    workbench::write_s3dm(s3dm, {model, false});
    auto external = workbench::read_s3dm(s3dm).physical;
    require(model.vp_m_s == external.vp_m_s && model.vs_m_s == external.vs_m_s &&
            model.density_kg_m3 == external.density_kg_m3 && n::same_grid_geometry(g, external.grid),
            "S3DM round-trip changed an input value");
    const auto second = forward(external, config, stations);
    require(recording.values == second.values, "external and internal model raw recordings differ");

    d::TriSession session;
    const auto view = n::tri_experiment::record_view(second);
    session.initialize(external, view, config);
    require(session.status().state == d::TriState::Ready && !session.status().last_frame &&
            session.status().owned_device_bytes == session.plan().required_bytes &&
            session.wavefield().vx_m_s.size() == g.allocated_cell_count() &&
            session.image(d::TriCondition::Velocity).instantaneous_maxima == session.image(d::TriCondition::Velocity).values,
            "initialized device views or status mismatch");
    const auto coefficients = n::prepare_elastic_coefficients(model);
    const auto cpml = n::prepare_cpml_profile(g, {dt, 3000, 25, 1e-3, 2., 1., {}});
    const auto prepared = n::prepare_receiver_stencils(g, n::prepare_receiver_set(g, stations));
    d::ReceiverPropagation reference(coefficients, cpml, prepared, recording.values, frames);
    d::DeviceTriImages reference_images(g);
    n::ElasticWavefield actual(g), expected(g);
    for (std::size_t k = 0; k < frames; ++k) {
        const auto frame = reference.advance_frame();
        reference_images.update(reference.wavefield().const_view(), std::uint32_t(k), dt);
        session.advance(1);
        const auto& found = *session.status().last_frame;
        require(found.step == frame.step && found.record_sample == frame.record_sample &&
                found.tau_s == frame.tau_s && found.mapped_record_time_s == frame.mapped_record_time_s,
                "M1 and session clocks differ");
        if (k == 0 || k == 43 || k + 1 == frames) {
            reference.wavefield().download(expected);
            session.download_wavefield(actual);
            check_same_wave(actual, expected);
        }
    }
    const auto reference_result = reference_images.download();
    require(equal(reference_result, session.result()), "I1-I5 changed from direct M1 stepper");
    std::cout << "PASS V2 external S3DM properties, forward records, 9 reverse fields at k=0/43/127, I1-I5 bit equal\n";

    for (const std::vector<std::size_t>& chunks : {std::vector<std::size_t>{9}, {1, 23, 7, 53}, {frames + 7}}) {
        session.initialize(external, view, config);
        std::size_t i = 0;
        while (session.status().state != d::TriState::Completed)
            session.advance(chunks[i++ % chunks.size()]);
        require(session.status().processed == frames && equal(reference_result, session.result()),
                "batching changed accumulation or peak frames");
    }
    session.initialize(external, view, config);
    session.advance(13);
    require(session.status().state == d::TriState::Paused && session.status().processed == 13, "wrong paused progress");
    session.stop();
    require(session.status().state == d::TriState::Stopped && session.status().owned_device_bytes == 0,
            "stopped session retained CUDA resources");
    reject([&] { session.advance(1); }, "not ready");
    reject([&] { (void)session.wavefield(); }, "no live");
    session.reset();
    require(session.status().state == d::TriState::Empty && !session.status().last_frame,
            "reset retained the previous session");

    auto padded = second;
    padded.storage_stride = frames + 5;
    for (auto& component : padded.values) {
        const auto packed = component;
        component.assign(stations.size() * padded.storage_stride, std::numeric_limits<float>::quiet_NaN());
        for (std::size_t r = 0; r < stations.size(); ++r)
            std::copy_n(packed.data() + r * frames, frames, component.data() + r * padded.storage_stride);
    }
    session.initialize(external, n::tri_experiment::record_view(padded), config);
    session.advance(frames);
    require(equal(reference_result, session.result()), "valid pitched in-memory traces changed results");
    session.reset();
    std::cout << "PASS V3 single/fixed/variable/full, pause/stop/reset and native in-memory stride\n";

    auto option = config;
    option.steps = frames + 4;
    reject([&] { (void)d::preflight_tri(external, stations, frames, option); }, "tail");
    option.allow_tail = true;
    option.image_begin = frames;
    option.image_end = frames + 4;
    option.conditions = {true, false, false, false, false};
    session.initialize(external, view, option);
    session.advance(frames + 8);
    require(!session.status().last_frame->record_sample && session.status().imaged_frames == 4 &&
            session.status().last_frame->mapped_record_time_s < 0 && !session.image(d::TriCondition::PP),
            "undriven-tail image window or disabled image is inconsistent");
    const auto tail = session.result();
    require(std::any_of(tail.peak_steps[0].begin(), tail.peak_steps[0].end(),
                [](auto k) { return k >= frames && k < frames + 4; }), "no valid tail peak time");
    session.reset();

    auto bad = view;
    bad.interval_s *= 2;
    reject([&] { session.initialize(external, bad, config); }, "both equal");
    require(session.status().state == d::TriState::Failed && session.status().owned_device_bytes == 0,
            "failed initialization retained resources");
    auto incomplete = view;
    incomplete.complete_native_end_velocity = false;
    reject([&] { d::require_tri_record(incomplete, g, dt); }, "complete native");
    auto invalid = external;
    invalid.vs_m_s.front() = 0;
    reject([&] { (void)d::preflight_tri(invalid, stations, frames, config); }, "Vs must be");
    invalid = external;
    invalid.grid.z_boundary.lower_absorbing = 0;
    reject([&] { (void)d::preflight_tri(invalid, stations, frames, config); }, "six-face CPML");
    bad.grid.nx--;
    reject([&] { d::require_tri_record(bad, g, dt); }, "grid/order/CPML");
    const std::vector<n::PhysicalPoint3D> outside{{0, 0, 1000}};
    reject([&] { (void)d::preflight_tri(external, outside, frames, config); }, "outside");
    const std::vector<n::PhysicalPoint3D> large(4096, stations[0]);
    reject([&] { (void)d::preflight_tri(external, large, 10000000, config); }, "runtime reserve");
    auto zeros = second;
    for (auto& component : zeros.values) std::fill(component.begin(), component.end(), 0.0f);
    session.initialize(external, n::tri_experiment::record_view(zeros), config);
    session.advance(frames);
    const auto zero = session.result();
    for (std::size_t i = 0; i < zero.images.size(); ++i) {
        require(std::all_of(zero.images[i].begin(), zero.images[i].end(), [](double x) { return x == 0; }),
                "zero input produced a nonzero image");
        require(std::all_of(zero.peak_steps[i].begin(), zero.peak_steps[i].end(),
            [](std::uint32_t k) { return k == d::DeviceTriImages::invalid_step; }), "fake zero-record focus");
    }
    session.reset();
    std::cout << "PASS V6 rejection, explicit tail window, zero record and successful reinitialization\n";
}
} // namespace

int main(int argc, char** argv) {
    fs::path folder;
    try {
        if ((argc == 3 || argc == 4) && std::string(argv[1]) == "--fixtures") {
            prepare_fixtures(fs::u8path(argv[2]), argc == 4 ? fs::u8path(argv[3]) : fs::path{});
            return 0;
        }
        const auto count = std::chrono::high_resolution_clock::now().time_since_epoch().count();
        folder = fs::temp_directory_path() / ("wave3d-tri-m2-" + std::to_string(count));
        require(fs::create_directory(folder), "Cannot isolate TRI test files");
        controls(folder);
        fs::remove(folder / "uniform.s3dm");
        fs::remove(folder);
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "TRI-M2 test: " << error.what() << " (fixtures: " << folder.u8string() << ")\n";
        return 1;
    }
}
