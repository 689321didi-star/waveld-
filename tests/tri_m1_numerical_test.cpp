#include "tri_m0_receiver_propagation.hpp"
#include "wave3d/cuda/tri_imaging.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <limits>
#include <numeric>
#include <string_view>

namespace {
namespace n = wave3d;
namespace d = n::cuda;

// Asymmetric padding, unequal axis spacings, and nonsquare extents help expose
// incorrect storage offsets and cross-axis indexing.
const n::Grid3D grid{11, 8, 9, 2, 3, 4, 6, {2, 1}, {1, 3}, {1, 2}, 12};
constexpr double dt = 0.003;
constexpr double formula_tolerance = 5e-13;

void require(bool condition, const char* reason) {
    if (!condition) throw std::runtime_error(reason);
}

template<class Exception, class Function>
void expect_rejected(Function action, const char* reason) {
    try {
        action();
    } catch (const Exception&) {
        return;
    }
    throw std::runtime_error(reason);
}

template<class Function>
void populate_velocity(n::ElasticWavefield& host, Function evaluate) {
    const auto& g = host.grid;
    const std::array<std::vector<float>*, 3> fields{&host.vx_m_s, &host.vy_m_s, &host.vz_m_s};
    for (std::size_t z = 0; z < g.allocated_nz(); ++z) {
        for (std::size_t y = 0; y < g.allocated_ny(); ++y) {
            for (std::size_t x = 0; x < g.allocated_nx(); ++x) {
                const auto i = g.linear_index(x, y, z);
                for (int c = 0; c < 3; ++c) {
                    const double xx = (double(x) - g.physical_origin_x() + (c == 0 ? 0.5 : 0)) * g.dx_m;
                    const double yy = (double(y) - g.physical_origin_y() + (c == 1 ? 0.5 : 0)) * g.dy_m;
                    const double zz = (double(z) - g.physical_origin_z() + (c == 2 ? 0.5 : 0)) * g.dz_m;
                    (*fields[c])[i] = float(evaluate(xx, yy, zz)[c]);
                }
            }
        }
    }
}

void check_zero_volume(const d::TriImageVolumes& result) {
    for (std::size_t c = 0; c < result.images.size(); ++c) {
        require(!result.images[c].empty() && result.images[c].size() == result.peak_steps[c].size(),
                "Missing TRI image or time index");
        for (const auto value : result.images[c]) require(value == 0, "Nonzero image from zero record");
        for (const auto frame : result.peak_steps[c]) {
            require(frame == d::DeviceTriImages::invalid_step, "Zero attribute has a peak time index");
        }
        for (const auto value : result.instantaneous_maxima[c]) {
            require(value == 0, "Nonzero instantaneous maximum from zero record");
        }
    }
}

void zero_record() {
    const n::Grid3D g{15, 13, 13, 5, 5, 5, 6, {6, 6}, {6, 6}, {6, 6}, 12};
    const auto coeffs = n::prepare_elastic_coefficients(n::make_homogeneous_model(g, {3000, 1500, 2200}));
    constexpr double step_s = 0.0004;
    const auto cpml = n::prepare_cpml_profile(g, {step_s, 3000, 25, 1e-3, 2, 1, {true, true, true, true, true, true}});
    const auto receivers = n::prepare_receiver_stencils(g, n::prepare_receiver_set(g, {{14.2, 17.3, 20.1}}));
    const std::array<std::vector<float>, 3> traces{std::vector<float>(3), std::vector<float>(3), std::vector<float>(3)};
    n::tri_m0::ReceiverPropagation reverse(coeffs, cpml, receivers, traces, 3);
    d::DeviceTriImages imaging(g);
    check_zero_volume(imaging.download());
    for (std::uint32_t k = 0; k < 3; ++k) {
        const auto frame = reverse.advance_frame();
        require(frame.step == k && frame.record_sample == 2 - k, "Unexpected zero-record reverse clock");
        imaging.update(reverse.wavefield().const_view(), k, step_s);
    }
    check_zero_volume(imaging.download());
}

void constant_velocity() {
    n::ElasticWavefield host(grid);
    populate_velocity(host, [](double, double, double) { return std::array<double, 3>{1, -2, 3}; });
    d::DeviceElasticWavefield wave(grid);
    wave.upload(host);
    d::DeviceTriImages imaging(grid);
    imaging.update(wave.const_view(), 0, dt);
    const auto result = imaging.download();
    for (std::size_t c = 0; c < result.images.size(); ++c) {
        for (std::size_t i = 0; i < grid.physical_cell_count(); ++i) {
            require(result.images[c][i] == (c == 0 ? 14.0 : 0.0), "Constant-field TRI magnitude or derivative mismatch");
            require(result.peak_steps[c][i] == (c == 0 ? 0u : d::DeviceTriImages::invalid_step),
                    "Constant-field peak index mismatch");
        }
    }
}

std::array<double, 3> affine_velocity(double x, double y, double z) {
    return {1 + 0.25 * x + 0.0625 * y - 0.125 * z,
            -2 + 0.125 * x - 0.25 * y + 0.5 * z,
            4 + 0.5 * x + 0.125 * y + 0.75 * z};
}

// Independent continuous solution for an affine wavefield. Staggered half-step
// interpolation and high-order differences are exact on such a field. Compute
// the full offline time series at each physical node before reducing it.
double compare_reference(const d::TriImageVolumes& result, const std::vector<double>& amplitudes,
                         std::array<bool, 5> enabled) {
    double max_relative_error = 0;
    for (std::size_t z = 0; z < grid.nz; ++z) {
        for (std::size_t y = 0; y < grid.ny; ++y) {
            for (std::size_t x = 0; x < grid.nx; ++x) {
                const auto value = affine_velocity(x * double(grid.dx_m), y * double(grid.dy_m), z * double(grid.dz_m));
                const auto i = grid.physical_linear_index(x, y, z);
                const double speed = std::hypot(value[0], value[1], value[2]);
                const double curl = std::hypot(-0.375, -0.625, 0.0625);
                std::array<std::vector<double>, 5> series;
                for (const auto amplitude : amplitudes) {
                    const auto v = amplitude * speed;
                    const auto d = amplitude * 0.75;
                    const auto s = amplitude * curl;
                    const auto joint = std::abs(d * s);
                    const std::array<double, 5> sample{v * v, d * d, s * s, joint, joint * joint};
                    for (std::size_t c = 0; c < series.size(); ++c) series[c].push_back(sample[c]);
                }
                for (std::size_t c = 0; c < series.size(); ++c) {
                    if (!enabled[c]) {
                        require(result.images[c].empty() && result.peak_steps[c].empty() &&
                                result.instantaneous_maxima[c].empty(), "Disabled condition allocated output volumes");
                        continue;
                    }
                    const auto peak = std::max_element(series[c].begin(), series[c].end());
                    const auto expected = c == 0 ? *peak : dt * std::accumulate(series[c].begin(), series[c].end(), 0.0);
                    const auto maximum = c == 0 ? result.images[c][i] : result.instantaneous_maxima[c][i];
                    require(expected > 0, "Reference pulse did not enter the integration window");
                    max_relative_error = std::max({max_relative_error,
                        std::abs(result.images[c][i] / expected - 1), std::abs(maximum / *peak - 1)});
                    require(result.peak_steps[c][i] == std::size_t(peak - series[c].begin()),
                            "TRI instantaneous maximum time or tie handling mismatch");
                }
                if (enabled[1] && enabled[2] && enabled[3] && enabled[4]) {
                    const auto i4 = result.images[3][i];
                    require(i4 * i4 <= result.images[1][i] * result.images[2][i] * (1 + formula_tolerance),
                            "Cauchy bound I4^2 <= I2*I3 failed");
                    require(i4 * i4 <= (dt * amplitudes.size()) * result.images[4][i] * (1 + formula_tolerance),
                            "Cauchy bound I4^2 <= Tw*I5 failed");
                }
            }
        }
    }
    require(max_relative_error < formula_tolerance, "TRI image differs from offline CPU FP64 formula");
    return max_relative_error;
}

void affine_series(std::vector<double> amplitudes, std::array<bool, 5> enabled, int power, std::string_view label) {
    n::ElasticWavefield host(grid);
    d::DeviceElasticWavefield wave(grid);
    d::DeviceTriImages imaging(grid, enabled);
    for (std::size_t k = 0; k < amplitudes.size(); ++k) {
        amplitudes[k] = std::ldexp(amplitudes[k], power);
        populate_velocity(host, [amplitude = amplitudes[k]](double x, double y, double z) {
            auto value = affine_velocity(x, y, z);
            for (auto& v : value) v *= amplitude;
            return value;
        });
        wave.upload(host);
        imaging.update(wave.const_view(), static_cast<std::uint32_t>(k), dt);
    }
    const auto result = imaging.download();
    const auto error = compare_reference(result, amplitudes, enabled);
    if (power < 0) {
        require(result.images[4][0] > 0 && result.images[4][0] < std::numeric_limits<float>::denorm_min(),
                "I5 small-scale regression did not exercise FP32 underflow range");
    }
    if (power > 0) {
        require(std::isfinite(result.images[4][0]) && result.images[4][0] > std::numeric_limits<float>::max(),
                "I5 large-scale regression did not exercise FP32 overflow range");
    }
    std::cout << label << " CPU_FP64_max_relative=" << error;
    if (enabled[4]) std::cout << " I5_first_cell=" << result.images[4][0];
    std::cout << '\n';
}

void mode_leakage(bool shear) {
    n::ElasticWavefield host(grid);
    d::DeviceElasticWavefield wave(grid);
    const std::array<double, 3> direction{1 / std::sqrt(14.), 2 / std::sqrt(14.), 3 / std::sqrt(14.)};
    const auto polarization = shear ? std::array<double, 3>{2 / std::sqrt(5.), -1 / std::sqrt(5.), 0} : direction;
    populate_velocity(host, [&](double x, double y, double z) {
        const auto phase = (direction[0] * x + direction[1] * y + direction[2] * z) * (2 * std::acos(-1.) / 160.) + 0.4;
        const double q = std::sin(phase);
        return std::array<double, 3>{q * polarization[0], q * polarization[1], q * polarization[2]};
    });
    wave.upload(host);
    d::DeviceTriImages imaging(grid);
    imaging.update(wave.const_view(), 0, dt);
    const auto result = imaging.download();
    const auto pp = std::accumulate(result.images[1].begin(), result.images[1].end(), 0.0);
    const auto ss = std::accumulate(result.images[2].begin(), result.images[2].end(), 0.0);
    const auto primary = shear ? ss : pp;
    const auto leakage = shear ? pp : ss;
    require(primary > 0 && leakage < 1e-8 * primary, "Pure-mode manufactured wave leaked into the orthogonal attribute");
    std::cout << (shear ? "pure S" : "pure P") << " relative_leakage_energy=" << leakage / primary << '\n';
}

void invalid_inputs() {
    n::ElasticWavefield host(grid);
    d::DeviceElasticWavefield wave(grid);
    d::DeviceTriImages imaging(grid);
    expect_rejected<std::invalid_argument>([&] { imaging.update(wave.const_view(), 0, 0); }, "Accepted zero integration weight");
    expect_rejected<std::invalid_argument>([&] { imaging.update(wave.const_view(), d::DeviceTriImages::invalid_step, dt); },
                                          "Accepted a reserved frame number");
    imaging.update(wave.const_view(), 0, dt);
    expect_rejected<std::invalid_argument>([&] { imaging.update(wave.const_view(), 0, dt); }, "Integrated a frame twice");
    const auto cell = grid.linear_index(grid.physical_origin_x(), grid.physical_origin_y(), grid.physical_origin_z());
    host.vx_m_s[cell] = std::numeric_limits<float>::quiet_NaN();
    wave.upload(host);
    imaging.update(wave.const_view(), 1, dt);
    expect_rejected<std::runtime_error>([&] { (void)imaging.download(); }, "Nonfinite field produced an image silently");

    populate_velocity(host, [](double x, double y, double z) {
        auto field = affine_velocity(x, y, z);
        for (auto& v : field) v *= 16;
        return field;
    });
    wave.upload(host);
    d::DeviceTriImages overflow(grid);
    overflow.update(wave.const_view(), 0, std::numeric_limits<double>::max());
    expect_rejected<std::runtime_error>([&] { (void)overflow.download(); }, "Nonfinite integral produced an image silently");
}

} // namespace

int main() {
    try {
        constexpr std::array<bool, 5> all{true, true, true, true, true};
        zero_record();
        constant_velocity();
        affine_series({0, 1, 0}, all, 0, "single pulse");
        affine_series({0, 0.5, -2, 2, 1, 0}, all, 0, "multiframe peak and sum");
        affine_series({0, 0.5, -2, 2, 1, 0}, all, -80, "FP32 underflow range");
        affine_series({0, 0.5, -2, 2, 1, 0}, all, 80, "FP32 overflow range");
        for (std::size_t condition = 0; condition < all.size(); ++condition) {
            std::array<bool, 5> enabled{};
            enabled[condition] = true;
            affine_series({0, 0.5, 1}, enabled, 0, "individually enabled condition");
        }
        mode_leakage(false);
        mode_leakage(true);
        invalid_inputs();
        std::cout << "PASS TRI-M1 E0 CPU/GPU, zero record, clock, accumulation and mode leakage\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
