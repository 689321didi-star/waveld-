#include "tri_m0_receiver_propagation.hpp"
#include "wave3d/cuda/forward_session.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <string>

namespace {
namespace n = wave3d;
namespace d = n::cuda;
namespace fs = std::filesystem;
using n::tri_m0::ReceiverPropagation;
using n::tri_m0::ReverseFrame;
using Traces = std::array<std::vector<float>, 3>;

constexpr double dt_s = 0.0004;
constexpr double vp_m_s = 3000.0;
constexpr std::size_t event_samples = 640;
constexpr std::size_t tail_steps = 384;

void require(bool condition, const char* error) {
    if (!condition) throw std::runtime_error(error);
}

struct Medium {
    n::Grid3D grid{45, 41, 43, 5, 5, 5, 6, {10, 10}, {10, 10}, {10, 10}, 12};
    n::ElasticCoefficients coefficients = n::prepare_elastic_coefficients(
        n::make_homogeneous_model(grid, {vp_m_s, 1500, 2200}));
    n::CpmlProfile cpml = n::prepare_cpml_profile(
        grid, {dt_s, vp_m_s, 30, 1e-3, 2, 1, {true, true, true, true, true, true}});

    n::PreparedReceiverSet prepare(const std::vector<n::PhysicalPoint3D>& positions) const {
        return n::prepare_receiver_stencils(grid, n::prepare_receiver_set(grid, positions));
    }
};

Traces empty_traces(std::size_t samples) {
    return {std::vector<float>(samples), std::vector<float>(samples), std::vector<float>(samples)};
}

std::array<const std::vector<float>*, 9> components(const n::ElasticWavefield& f) {
    return {&f.vx_m_s, &f.vy_m_s, &f.vz_m_s, &f.sxx_pa, &f.syy_pa, &f.szz_pa,
            &f.sxy_pa, &f.sxz_pa, &f.syz_pa};
}

void check_clock(const ReverseFrame& frame, std::size_t k, std::size_t count) {
    require(frame.step == k && std::abs(frame.tau_s - k * dt_s) < 1e-12,
            "Wrong reverse frame time");
    if (k < count) {
        const auto j = count - 1 - k;
        require(frame.record_sample && *frame.record_sample == j &&
                std::abs(frame.mapped_record_time_s - (j + 1) * dt_s) < 1e-12,
                "Reverse input index or native record time is wrong");
    } else {
        require(!frame.record_sample && std::abs(frame.mapped_record_time_s -
                (double(count) - double(k)) * dt_s) < 1e-12, "Unexpected tail injection or clock");
    }
}

void check_impulses(const Medium& medium) {
    const auto& g = medium.grid;
    // Coordinates are exactly a quarter cell above integer (10,12,14).
    const auto receiver = medium.prepare({{51.25, 61.25, 71.25}});
    const std::array<float, 3> values{2, -4, 8};
    constexpr std::size_t count = 3;
    n::ElasticWavefield host(g);
    const auto fields = components(host);

    for (const auto active_sample : {count - 1, std::size_t{0}}) {
        auto traces = empty_traces(count);
        for (std::size_t c = 0; c < values.size(); ++c) traces[c][active_sample] = values[c];
        ReceiverPropagation reverse(medium.coefficients, medium.cpml, receiver, traces, count);
        const auto active_step = count - 1 - active_sample;
        for (std::size_t k = 0; k <= active_step; ++k) {
            check_clock(reverse.advance_frame(), k, count);
            reverse.wavefield().download(host);
            for (std::size_t c = 0; c < fields.size(); ++c) {
                std::vector<float> expected(g.allocated_cell_count());
                if (c < 3 && k == active_step) {
                    std::array<std::size_t, 3> base{g.physical_origin_x() + 10,
                        g.physical_origin_y() + 12, g.physical_origin_z() + 14};
                    --base[c];
                    std::array<float, 3> upper{0.25F, 0.25F, 0.25F};
                    upper[c] = 0.75F;
                    for (std::size_t z = 0; z < 2; ++z)
                        for (std::size_t y = 0; y < 2; ++y)
                            for (std::size_t x = 0; x < 2; ++x) {
                                const auto i = g.linear_index(base[0] + x, base[1] + y, base[2] + z);
                                expected[i] = -values[c] * (x ? upper[0] : 1 - upper[0]) *
                                    (y ? upper[1] : 1 - upper[1]) * (z ? upper[2] : 1 - upper[2]);
                            }
                }
                require(*fields[c] == expected, "Wrong impulse frame, staggered nodes, or injection polarity");
            }
        }
    }

    ReceiverPropagation reverse(medium.coefficients, medium.cpml, receiver, empty_traces(count), count);
    for (std::size_t k = 0; k < 12; ++k) check_clock(reverse.advance_frame(), k, count);
    reverse.wavefield().download(host);
    for (const auto* f : fields) {
        require(std::all_of(f->begin(), f->end(), [](float x) { return x == 0; }),
                "Zero records generated a wavefield");
    }
    std::cout << "PASS exact first/last sample impulse, three staggered stencils, negative polarity, zero input\n";
}

void check_travel_time(const Medium& medium) {
    constexpr std::size_t samples = 320;
    const auto receiver = medium.prepare({{35, 100, 100}});
    constexpr double near_x_m = 95;
    constexpr double far_x_m = 155;
    const d::DeviceReceiverSet probes(medium.prepare({{near_x_m, 100, 100}, {far_x_m, 100, 100}}));
    auto input = empty_traces(samples);
    constexpr double pulse_center_s = 0.032;
    // Construct the record independently in forward time. The compact
    // raised cosine places its derivative lobe on the direct P arrival.
    const double t_last_s = samples * dt_s;
    for (std::size_t j = 0; j < samples; ++j) {
        const double offset = (j + 1) * dt_s - (t_last_s - pulse_center_s);
        constexpr double half_width_s = 0.008;
        if (std::abs(offset) < half_width_s) {
            input[0][j] = float(0.5 * (1.0 + std::cos(std::acos(-1.0) * offset / half_width_s)));
        }
    }
    ReceiverPropagation reverse(medium.coefficients, medium.cpml, receiver, input, samples);
    d::DeviceReceiverTraces traces(2, samples, dt_s);
    for (std::size_t k = 0; k < samples; ++k) {
        check_clock(reverse.advance_frame(), k, samples);
        // This uses only the sampling kernel. Here its slot k labels tau=k*dt.
        d::sample_receivers_after_velocity_step(reverse.wavefield(), probes, traces, k);
    }
    d::synchronize();
    const auto& v = traces.host_component(0);
    require(std::all_of(v.begin(), v.end(), [](float x) { return std::isfinite(x); }),
            "Nonfinite pulse probe");
    auto lobe = [&](std::size_t probe, double begin, double end) {
        const auto start = v.begin() + probe * samples;
        const auto lower = start + std::size_t(std::round(begin / dt_s));
        const auto upper = start + std::size_t(std::round(end / dt_s));
        const auto peak = std::max_element(lower, upper);
        require(peak != lower && peak + 1 != upper && *peak > 0, "No interior direct P lobe");
        return double(peak - start) * dt_s;
    };
    // Search the corresponding positive direct P lobes before late arrivals.
    const double near = lobe(0, 0.052, 0.062);
    const double far = lobe(1, 0.072, 0.082);
    const double expected = (far_x_m - near_x_m) / vp_m_s;
    const double error = std::abs(far - near - expected);
    std::cout << "P probe near_s=" << near << " far_s=" << far << " lag_s=" << far - near
              << " analytic_lag_s=" << expected << " absolute_error_s=" << error << '\n';
    require(error <= 0.002, "Direct P probe lag differs from homogeneous analytic travel time");
}

struct FieldStats {
    double velocity_max = 0;
    double velocity_rms = 0;
    double stress_max = 0;
};

FieldStats statistics(const n::ElasticWavefield& host) {
    FieldStats result;
    double squares = 0;
    const auto fields = components(host);
    for (std::size_t c = 0; c < fields.size(); ++c) {
        for (const auto value : *fields[c]) {
            require(std::isfinite(value), "Nonfinite reverse wavefield");
            const double magnitude = std::abs(double(value));
            if (c < 3) {
                result.velocity_max = std::max(result.velocity_max, magnitude);
                squares += magnitude * magnitude;
            } else {
                result.stress_max = std::max(result.stress_max, magnitude);
            }
        }
    }
    result.velocity_rms = std::sqrt(squares / (3.0 * host.grid.allocated_cell_count()));
    return result;
}

std::ofstream csv(const fs::path& file) {
    std::ofstream stream;
    stream.exceptions(std::ios::failbit | std::ios::badbit);
    stream.open(file);
    stream << std::setprecision(12);
    return stream;
}

void write_slice(const fs::path& folder, const n::ElasticWavefield& field, std::size_t step) {
    const auto& g = field.grid;
    const auto plane = g.ny / 2;
    auto out = csv(folder / ("xz-step-" + std::to_string(step) + ".csv"));
    out << "x_m,y_m,z_m,vx_m_s,vy_m_s,vz_m_s\n";
    for (std::size_t z = 0; z < g.nz; ++z) {
        for (std::size_t x = 0; x < g.nx; ++x) {
            const auto i = g.linear_index(g.physical_origin_x() + x, g.physical_origin_y() + plane,
                                          g.physical_origin_z() + z);
            // Interpolate each face velocity to the integer physical node.
            const double vx = 0.5 * (double(field.vx_m_s[i]) + field.vx_m_s[i - 1]);
            const double vy = 0.5 * (double(field.vy_m_s[i]) + field.vy_m_s[i - g.allocated_nx()]);
            const double vz = 0.5 * (double(field.vz_m_s[i]) +
                field.vz_m_s[i - g.allocated_nx() * g.allocated_ny()]);
            out << x * g.dx_m << ',' << plane * g.dy_m << ',' << z * g.dz_m
                << ',' << vx << ',' << vy << ',' << vz << '\n';
        }
    }
    out.close();
}

void write_traces(const fs::path& folder, const std::vector<n::PhysicalPoint3D>& positions,
                  const Traces& traces) {
    auto out = csv(folder / "event-record.csv");
    out << "receiver,sample,time_s,x_m,y_m,z_m,vx_m_s,vy_m_s,vz_m_s\n";
    for (std::size_t r = 0; r < positions.size(); ++r) {
        const auto& p = positions[r];
        for (std::size_t j = 0; j < event_samples; ++j) {
            const auto i = r * event_samples + j;
            out << r << ',' << j << ',' << (j + 1) * dt_s << ',' << p.x_m << ',' << p.y_m
                << ',' << p.z_m << ',' << traces[0][i] << ',' << traces[1][i] << ',' << traces[2][i] << '\n';
        }
    }
    out.close();
}

void run_event(const Medium& medium, const fs::path& folder) {
    const auto& g = medium.grid;
    const std::vector<n::PhysicalPoint3D> positions{
        {24.5, 36, 27.25}, {181.5, 36.75, 32}, {40, 163.2, 34.5}, {170, 157, 29.5},
        {28.75, 102, 155}, {182, 114.5, 163}, {110, 31.25, 161.5}, {101.5, 173.25, 155}};
    const auto receivers = medium.prepare(positions);
    const auto source = n::prepare_moment_tensor_source_stencils(g, n::prepare_moment_tensor_source(
        g, {97.5, 91.25, 101.5}, 0.015, n::isotropic_explosion(1e10), {30, 0.05, 1}));
    Traces traces;
    {
        d::CudaForwardSession forward(medium.coefficients, source, receivers, medium.cpml,
                                      std::nullopt, event_samples);
        const auto metadata = forward.advance_remaining();
        require(std::abs(metadata.velocity_time_s - event_samples * dt_s) < 1e-12,
                "Forward recording endpoint mismatch");
        traces = forward.take_receiver_traces();
    }
    for (std::size_t c = 0; c < traces.size(); ++c) {
        double peak = 0;
        require(traces[c].size() == positions.size() * event_samples, "Incomplete forward event record");
        for (const auto sample : traces[c]) {
            require(std::isfinite(sample), "Nonfinite forward event record");
            peak = std::max(peak, std::abs(double(sample)));
        }
        require(peak > 0, "Empty forward event component");
        std::cout << "record component=" << c << " samples=" << traces[c].size() << " max_abs=" << peak << '\n';
    }
    std::ofstream log;
    if (!folder.empty()) {
        write_traces(folder, positions, traces);
        log = csv(folder / "reverse-stats.csv");
        log << "step,tau_s,record_sample,mapped_record_time_s,max_abs_velocity_m_s,"
               "rms_velocity_m_s,max_abs_stress_pa\n";
    }
    ReceiverPropagation reverse(medium.coefficients, medium.cpml, receivers, traces, event_samples);
    n::ElasticWavefield host(g);
    const std::array<std::size_t, 8> snapshots{0, 160, 320, 480, 639, 640, 800, 1023};
    double driven_rms = 0;
    double tail_peak_rms = 0;
    FieldStats last;
    for (std::size_t k = 0; k < event_samples + tail_steps; ++k) {
        const auto frame = reverse.advance_frame();
        check_clock(frame, k, event_samples);
        const bool snapshot = std::binary_search(snapshots.begin(), snapshots.end(), k);
        if (!snapshot && k % 16 != 0) continue;
        reverse.wavefield().download(host);
        last = statistics(host);
        if (frame.record_sample) driven_rms = std::max(driven_rms, last.velocity_rms);
        else tail_peak_rms = std::max(tail_peak_rms, last.velocity_rms);
        if (log.is_open()) {
            log << k << ',' << frame.tau_s << ',';
            if (frame.record_sample) log << *frame.record_sample;
            log << ',' << frame.mapped_record_time_s << ',' << last.velocity_max << ','
                << last.velocity_rms << ',' << last.stress_max << '\n';
            if (snapshot) write_slice(folder, host, k);
        }
        if (snapshot) {
            std::cout << "frame=" << k << " tau_s=" << frame.tau_s << " record_sample=";
            if (frame.record_sample) std::cout << *frame.record_sample;
            else std::cout << "none";
            std::cout << " max_v=" << last.velocity_max << " rms_v=" << last.velocity_rms
                      << " max_stress=" << last.stress_max << '\n';
        }
    }
    if (log.is_open()) log.close();
    require(driven_rms > 0 && tail_peak_rms > 0 && last.stress_max > 0,
            "No wave propagated during the event and undriven tail");
    require(tail_peak_rms <= 2 * driven_rms && last.velocity_rms < 0.5 * tail_peak_rms,
            "Unexpected growth or insufficient decay in the undriven tail");
    std::cout << "PASS event propagation, driven_rms=" << driven_rms << " tail_peak_rms="
              << tail_peak_rms << " final_rms=" << last.velocity_rms << '\n';
}
} // namespace

int main(int argc, char** argv) {
    try {
        const std::string mode = argc > 1 ? argv[1] : "";
        require((mode == "--controls" && argc == 2) ||
                (mode == "--event" && (argc == 2 || (argc == 4 && std::string(argv[2]) == "--out"))),
                "Usage: tri_m0_experiment --controls | --event [--out NEW_DIRECTORY]");
        const Medium medium;
        std::cout << std::setprecision(9);
        if (mode == "--controls") {
            check_impulses(medium);
            check_travel_time(medium);
        } else {
            fs::path folder;
            if (argc == 4) {
                folder = fs::u8path(argv[3]);
                require(!fs::exists(folder) && fs::create_directories(folder),
                        "TRI-M0 requires a new output directory");
            }
            run_event(medium, folder);
        }
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
