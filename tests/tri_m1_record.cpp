#include "tri_m1_record.hpp"
#include "workbench/native_record.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iostream>
#include <limits>
#include <numeric>
#include <string_view>
#include <unordered_set>
#include <utility>

namespace wave3d::tri_m1 {
namespace {
namespace fs = std::filesystem;

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

bool same_position(const PhysicalPoint3D& lhs, const PhysicalPoint3D& rhs) {
    return lhs.x_m == rhs.x_m && lhs.y_m == rhs.y_m && lhs.z_m == rhs.z_m;
}

void check_native_clock(double dt_s, double first_s, std::size_t samples, double solver_dt_s) {
    require(std::isfinite(solver_dt_s) && solver_dt_s > 0, "TRI-M1 requires a positive, finite solver dt");
    require(dt_s == solver_dt_s,
            "W3DR sample interval differs from the TRI-M1 solver step; use an original same-clock record");
    require(first_s == solver_dt_s,
            "TRI-M1 requires the first W3DR sample at one solver step after time zero");
    require(samples > 0 && std::isfinite(double(samples) * solver_dt_s), "W3DR record end time is invalid");
}

void check_payload(const Grid3D& grid, const std::vector<PhysicalPoint3D>& positions,
                   const Traces& traces, std::size_t samples) {
    require(!positions.empty() && positions.size() <= 4096, "TRI-M1 supports 1..4096 receivers");
    for (const auto& point : positions) require_point_in_physical_domain(grid, point);
    const auto count = detail::checked_size_product(positions.size(), samples, "W3DR sample count overflow");
    for (const auto& component : traces) {
        require(component.size() == count, "W3DR receiver-major trace layout mismatch");
        require(std::all_of(component.begin(), component.end(), [](float value) { return std::isfinite(value); }),
                "W3DR velocity samples contain NaN or Inf");
    }
}

workbench::Record record_header(const Grid3D& grid, const std::vector<PhysicalPoint3D>& positions,
                                const MomentTensorSource& source, std::size_t samples, double dt_s,
                                int propagation_precision) {
    workbench::Record result;
    result.grid = grid;
    result.spatial_order = grid.spatial_order;
    result.propagation_precision = propagation_precision;
    result.positions = positions;
    result.source = source;
    result.dt = dt_s;
    result.first_time = dt_s;
    result.samples = samples;
    result.trace_ids.resize(positions.size());
    std::iota(result.trace_ids.begin(), result.trace_ids.end(), 1);
    return result;
}

template <class Read>
void expect_rejected(Read read, std::string_view reason) {
    try {
        read();
    } catch (const std::exception& error) {
        if (std::string_view(error.what()).find(reason) != std::string_view::npos) return;
        throw std::runtime_error(std::string("Unexpected TRI-M1 record rejection: ") + error.what());
    }
    throw std::runtime_error(std::string("Expected TRI-M1 record rejection: ") + std::string(reason));
}
} // namespace

void write_forward_w3dr(const fs::path& path, const Grid3D& grid,
                        const std::vector<PhysicalPoint3D>& positions, const MomentTensorSource& source,
                        const Traces& traces, std::size_t samples, double dt_s, int propagation_precision) {
    check_native_clock(dt_s, dt_s, samples, dt_s);
    check_payload(grid, positions, traces, samples);
    auto record = record_header(grid, positions, source, samples, dt_s, propagation_precision);
    for (std::size_t axis = 0; axis < traces.size(); ++axis) record.views[axis] = &traces[axis];
    workbench::write_native_record(path, record, {}, true);
}

RecordInput read_tri_w3dr(const fs::path& path, const Grid3D& grid, double solver_dt_s) {
    require_valid_grid_geometry(grid);
    require(grid.x_boundary.lower_absorbing && grid.x_boundary.upper_absorbing &&
            grid.y_boundary.lower_absorbing && grid.y_boundary.upper_absorbing &&
            grid.z_boundary.lower_absorbing && grid.z_boundary.upper_absorbing,
            "TRI-M1 requires a six-face CPML grid");
    auto file = workbench::read_native_record(path); // Validates header, metadata and payload CRC32.
    auto& record = file.record;
    require(file.record_kind == workbench::NativeRecordKind::Native, "TRI-M1 requires an original, unresampled W3DR record");
    require(file.source_complete && file.output_complete, "TRI-M1 requires a complete W3DR record");
    require(record.uniform_time, "TRI-M1 requires a uniform record clock");
    check_native_clock(record.dt, record.first_time, record.samples, solver_dt_s);
    require(same_grid_geometry(grid, record.grid), "W3DR grid geometry differs from the TRI-M1 propagation grid");
    // W3DR mask bits 0, 1, 2 bind the native Velocity planes to local END
    // Vx, Vy, Vz. Samples and positions are stored in the same receiver order.
    require(record.component_mask == 7 && record.component_known && record.component_name == "Velocity",
            "TRI-M1 requires W3DR native END Vx, Vy and Vz velocity components");
    require(record.coordinates_in_metres && record.amplitude_unit_known && record.amplitude_unit_code == 6 &&
            record.amplitude_unit == "m/s", "TRI-M1 requires W3DR metric coordinates and velocity in m/s");
    std::unordered_set<std::int32_t> ids;
    for (const auto id : record.trace_ids) {
        require(ids.insert(id).second, "W3DR contains ambiguous duplicate trace IDs");
    }
    check_payload(grid, record.positions, record.values, record.samples);
    return {std::move(record.positions), std::move(record.values), record.dt, record.first_time, record.samples};
}

void verify_w3dr_roundtrip(const RecordInput& input, const std::vector<PhysicalPoint3D>& positions,
                           const Traces& traces, std::size_t samples, double dt_s) {
    require(input.samples == samples && input.dt_s == dt_s && input.first_time_s == dt_s,
            "W3DR roundtrip changed the sample clock");
    require(input.positions.size() == positions.size() &&
            std::equal(positions.begin(), positions.end(), input.positions.begin(), same_position),
            "W3DR roundtrip changed receiver coordinates or ordering");
    for (std::size_t axis = 0; axis < traces.size(); ++axis) {
        const auto& expected = traces[axis];
        const auto& actual = input.traces[axis];
        require(actual.size() == expected.size() &&
                (actual.empty() || std::memcmp(actual.data(), expected.data(), actual.size() * sizeof(float)) == 0),
                "W3DR roundtrip changed velocity sample bits or component ordering");
    }
}

void test_record_adapter(const fs::path& folder) {
    require(fs::create_directories(folder), "TRI-M1 record validation output directory must be new");
    const Grid3D grid{12, 13, 14, 5, 5, 5, 6, {6, 6}, {6, 6}, {6, 6}, 12};
    const std::vector<PhysicalPoint3D> positions{{20, 12.5, 10}, {7.5, 30, 10}};
    constexpr std::size_t samples = 3;
    constexpr double dt_s = .000375;
    const auto source = prepare_moment_tensor_source(grid, {25, 25, 25}, .03,
                                                    isotropic_explosion(1e10), {25, .06, 1});
    const Traces traces{{{-0.f, 1.f, 2.f, 3.f, 4.f, 5.f},
                         {10.f, 11.f, 12.f, 13.f, 14.f, 15.f},
                         {-20.f, -21.f, -22.f, -23.f, -24.f, -25.f}}};
    const auto valid = folder / "native.w3dr";
    write_forward_w3dr(valid, grid, positions, source, traces, samples, dt_s, 0);
    verify_w3dr_roundtrip(read_tri_w3dr(valid, grid, dt_s), positions, traces, samples, dt_s);

    expect_rejected([&] { (void)read_tri_w3dr(valid, grid, 2 * dt_s); }, "sample interval differs");
    auto other_grid = grid;
    other_grid.nx += 1;
    expect_rejected([&] { (void)read_tri_w3dr(valid, other_grid, dt_s); }, "grid geometry differs");
    other_grid.z_boundary.lower_absorbing = 0;
    expect_rejected([&] { (void)read_tri_w3dr(valid, other_grid, dt_s); }, "six-face CPML");

    auto fixture = record_header(grid, positions, source, samples, dt_s, 0);
    fixture.values = traces;
    const auto reject_variant = [&](const char* name, const char* reason, auto change, bool complete = true) {
        auto invalid = fixture;
        change(invalid);
        const auto path = folder / name;
        workbench::write_native_record(path, invalid, {}, complete);
        expect_rejected([&] { (void)read_tri_w3dr(path, grid, dt_s); }, reason);
    };
    reject_variant("partial.w3dr", "complete W3DR", [](auto&) {}, false);
    reject_variant("units.w3dr", "velocity in m/s", [](auto& r) { r.amplitude_unit_known = false; });
    reject_variant("single-component.w3dr", "native END Vx", [](auto& r) { r.component_mask = 4; });
    reject_variant("orientation.w3dr", "native END Vx", [](auto& r) { r.component_known = false; });
    reject_variant("clock-origin.w3dr", "first W3DR sample", [](auto& r) { r.first_time = 0; });
    reject_variant("nonuniform.w3dr", "uniform record clock", [](auto& r) { r.uniform_time = false; });
    reject_variant("station-position.w3dr", "outside the physical grid", [](auto& r) { r.positions[0].x_m = -5; });
    reject_variant("trace-id.w3dr", "duplicate trace IDs", [](auto& r) { r.trace_ids[1] = r.trace_ids[0]; });
    reject_variant("nan.w3dr", "NaN or Inf", [](auto& r) { r.values[2][1] = std::numeric_limits<float>::quiet_NaN(); });
    reject_variant("inf.w3dr", "NaN or Inf", [](auto& r) { r.values[0][4] = std::numeric_limits<float>::infinity(); });
    workbench::OutputSamplingSpec sampled;
    sampled.mode = workbench::OutputSamplingMode::StepStride;
    sampled.stride = 2;
    const auto resampled = folder / "resampled.w3dr";
    workbench::write_native_record_sampled(resampled, fixture, sampled, true);
    expect_rejected([&] { (void)read_tri_w3dr(resampled, grid, dt_s); }, "unresampled W3DR");

    const auto corrupt = folder / "corrupt.w3dr";
    fs::copy_file(valid, corrupt);
    {
        std::fstream file(corrupt, std::ios::binary | std::ios::in | std::ios::out);
        file.seekg(-1, std::ios::end);
        char byte{};
        file.get(byte);
        file.seekp(-1, std::ios::end);
        file.put(static_cast<char>(byte ^ 1));
        require(bool(file), "Could not prepare corrupted W3DR test fixture");
    }
    expect_rejected([&] { (void)read_tri_w3dr(corrupt, grid, dt_s); }, "payload CRC32");
    std::cout << "PASS native W3DR bitwise roundtrip and 15 incompatible/corrupted inputs\n";
}

} // namespace wave3d::tri_m1
