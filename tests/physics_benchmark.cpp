// Independent physical checks against analytic expectations. No OpenGL/UI and
// no reference-project writes. Thresholds/parameters were fixed before runs.
#include "wave3d/cuda/forward_session.hpp"
#include "wave3d/cuda/cuda_error.hpp"
#include "wave3d/model/physical_model.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <iomanip>
#include <iostream>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>
#include <filesystem>
#include <fstream>

namespace {
using Clock = std::chrono::steady_clock;
std::filesystem::path trace_directory;
using namespace wave3d;
constexpr double dt = 0.00025;
constexpr double vp = 3000.0, vs = 1500.0, frequency = 20.0, delay = 0.060;
constexpr double scalar_moment = 1.0e11;
constexpr double arrival_relative_tolerance = 0.05;
constexpr double minimum_correlation = 0.90;
constexpr double maximum_reflected_energy_ratio = 0.01;
constexpr double cpml_gate_begin = 0.22, cpml_gate_end = 0.55;

void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}
double elapsed(Clock::time_point start) {
    return std::chrono::duration<double>(Clock::now() - start).count();
}
Grid3D make_grid(std::size_t nx, std::size_t ny, std::size_t nz,
                 std::size_t pml = 12, bool free_top = false) {
    return {nx, ny, nz, 10.f, 10.f, 10.f, 6,
            {pml, pml}, {pml, pml}, {free_top ? 0u : pml, pml}};
}
CpmlProfile profile_for(const Grid3D& grid, bool free_top = false,
                        bool identity = false) {
    auto profile = prepare_cpml_profile(grid,
        {dt, vp, frequency, 1.0e-3, 2.0, 1.0,
            {true, true, true, true, !free_top, true}});
    if (identity) {
        // Keep geometry, kernels, compact-state layouts and all allocation
        // widths identical. All-disabled CpmlSides is intentionally rejected
        // by the production API, so neutralize only the test coefficients.
        for (auto& axis : profile.axes) {
            std::fill(axis.a_integer.begin(), axis.a_integer.end(), 0.f);
            std::fill(axis.a_half.begin(), axis.a_half.end(), 0.f);
            for (auto* values : {&axis.b_integer, &axis.b_half,
                                &axis.inverse_kappa_integer,
                                &axis.inverse_kappa_half})
                std::fill(values->begin(), values->end(), 1.f);
        }
    }
    return profile;
}
PreparedMomentTensorSource source_for(const Grid3D& grid,
    PhysicalPoint3D position, const SymmetricMomentTensor& moment) {
    return prepare_moment_tensor_source_stencils(grid,
        prepare_moment_tensor_source(grid, position, 0.0, moment,
                                     {frequency, delay, 1.0}));
}
PreparedReceiverSet receivers_for(const Grid3D& grid,
    const std::vector<PhysicalPoint3D>& positions) {
    return prepare_receiver_stencils(grid, prepare_receiver_set(grid, positions));
}
ElasticCoefficients homogeneous_coefficients(const Grid3D& grid) {
    // Physical model dies after coefficient preparation; no duplicate full
    // wavefield or host 18-volume CPML state is needed by these benchmarks.
    return prepare_elastic_coefficients(
        make_homogeneous_model(grid, {3000.f, 1500.f, 2200.f}));
}
void advance_batched(cuda::CudaForwardSession& session) {
    while (!session.finished()) (void)session.advance(64);
}
void print_common(const char* name, const Grid3D& grid, std::size_t steps,
                  std::size_t receivers, bool heterogeneous = false) {
    std::cout << "{\"event\":\"parameters\",\"case\":\"" << name
        << "\",\"physical_grid\":[" << grid.nx << ',' << grid.ny << ',' << grid.nz
        << "],\"allocated_grid\":[" << grid.allocated_nx() << ','
        << grid.allocated_ny() << ',' << grid.allocated_nz()
        << "],\"spacing_m\":10,\"halo\":6,\"pml\":["
        << grid.x_boundary.lower_absorbing << ',' << grid.x_boundary.upper_absorbing
        << ',' << grid.y_boundary.lower_absorbing << ',' << grid.y_boundary.upper_absorbing
        << ',' << grid.z_boundary.lower_absorbing << ',' << grid.z_boundary.upper_absorbing
        << "],\"dt_s\":" << dt << ",\"vp_m_s\":" << (heterogeneous ? "null" : "3000")
        << ",\"vs_m_s\":" << (heterogeneous ? "null" : "1500")
        << ",\"rho_kg_m3\":" << (heterogeneous ? "null" : "2200")
        << ",\"frequency_hz\":"
        << frequency << ",\"source_delay_s\":" << delay
        << ",\"scalar_moment_nm\":" << scalar_moment
        << ",\"cpml_target_reflection\":0.001,\"cpml_power\":2,\"cpml_kappa\":1"
        << ",\"steps\":" << steps << ",\"receivers\":" << receivers
        << ",\"first_velocity_time_s\":" << dt
        << ",\"last_velocity_time_s\":" << static_cast<double>(steps) * dt
        << ",\"last_stress_time_s\":" << (static_cast<double>(steps) - .5) * dt
        << "}\n";
}
struct CorrelationResult {
    double measured_delay_s = 0, correlation = 0;
    bool search_edge = false;
};
CorrelationResult correlation_delay(const float* near_trace,
    const float* far_trace, std::size_t samples, double interval,
    double near_begin, double near_end, double predicted_delay) {
    require(near_trace && far_trace && samples && std::isfinite(interval) && interval > 0,
            "Invalid correlation trace/time metadata");
    const auto first = static_cast<long long>(std::ceil(near_begin / interval)) - 1;
    const auto last = static_cast<long long>(std::floor(near_end / interval)) - 1;
    const auto low = static_cast<long long>(std::floor(.5 * predicted_delay / interval));
    const auto high = static_cast<long long>(std::ceil(1.5 * predicted_delay / interval));
    require(first >= 0 && last > first && low > 0 && high > low &&
            last + high < static_cast<long long>(samples),
            "Correlation windows must lie entirely in the original record");
    std::vector<double> correlations(static_cast<std::size_t>(high - low + 1));
    double best = -2.0;
    long long best_lag = low;
    const double count = static_cast<double>(last - first + 1);
    for (auto lag = low; lag <= high; ++lag) {
        double sum_a = 0, sum_b = 0, sum_aa = 0, sum_bb = 0, sum_ab = 0;
        for (auto i = first; i <= last; ++i) {
            const double a = near_trace[static_cast<std::size_t>(i)];
            const double b = far_trace[static_cast<std::size_t>(i + lag)];
            require(std::isfinite(a) && std::isfinite(b), "Non-finite arrival samples");
            sum_a += a; sum_b += b; sum_aa += a*a; sum_bb += b*b; sum_ab += a*b;
        }
        const double aa = std::max(0.0, sum_aa - sum_a * sum_a / count);
        const double bb = std::max(0.0, sum_bb - sum_b * sum_b / count);
        const double denominator = std::sqrt(aa * bb);
        const double score = denominator > 0 ?
            (sum_ab - sum_a * sum_b / count) / denominator : -2.0;
        correlations[static_cast<std::size_t>(lag-low)] = score;
        if (score > best) {best = score; best_lag = lag;}
    }
    require(best > -2 && std::isfinite(best), "Arrival window has no finite nonzero signal");
    double fractional = 0;
    const bool edge = best_lag == low || best_lag == high;
    if (!edge) {
        const auto i = static_cast<std::size_t>(best_lag-low);
        const double a = correlations[i-1], b = correlations[i], c = correlations[i+1];
        const double curvature = a - 2*b + c;
        if (std::isfinite(a) && std::isfinite(c) && curvature < 0)
            fractional = std::clamp(.5 * (a-c) / curvature, -.5, .5);
    }
    return {(static_cast<double>(best_lag) + fractional) * interval, best, edge};
}
bool arrival_case(bool shear) {
    constexpr std::size_t steps = 1280; // 0.32 s also contains the complete S correlation search.
    const auto grid = make_grid(96,96,96);
    const char* name = shear ? "arrival_s" : "arrival_p";
    print_common(name,grid,steps,2);
    const double speed = shear ? vs : vp;
    const double predicted = 120.0 / speed;
    const double near_center = delay + 120.0 / speed;
    std::cout << "{\"event\":\"arrival_geometry\",\"case\":\"" << name
        << "\",\"source_m\":[475,475,475],\"receivers_m\":[[595,475,475],[715,475,475]]"
        << ",\"moment_components\":[" << (shear ? "0,0,0,1e11,0,0" : "1e11,1e11,1e11,0,0,0")
        << "],\"component\":\"" << (shear ? "Vy" : "Vx")
        << "\",\"near_gate_s\":[" << near_center-.045 << ',' << near_center+.045
        << "],\"lag_search_s\":[" << .5*predicted << ',' << 1.5*predicted
        << "],\"expected_delay_s\":" << predicted
        << ",\"absolute_tolerance_s\":" << std::max(2*dt,arrival_relative_tolerance*predicted)
        << ",\"minimum_correlation\":" << minimum_correlation << "}\n";
    const auto coefficients = homogeneous_coefficients(grid);
    const SymmetricMomentTensor moment = shear ?
        SymmetricMomentTensor{0,0,0,scalar_moment,0,0} : isotropic_explosion(scalar_moment);
    const auto source = source_for(grid,{475,475,475},moment);
    const auto receivers = receivers_for(grid,{{595,475,475},{715,475,475}});
    const auto profile = profile_for(grid);
    const auto started = Clock::now();
    cuda::CudaForwardSession session(coefficients,source,receivers,profile,std::nullopt,steps);
    advance_batched(session);
    // The session already archives samples; read its owned history directly.
    const auto& traces = session.receiver_history(shear ? 1 : 0);
    require(traces.size() == 2*steps,"Unexpected original receiver history layout");
    const auto measured = correlation_delay(traces.data(),traces.data()+steps,steps,dt,
        near_center-.045,near_center+.045,predicted);
    const double error = std::abs(measured.measured_delay_s-predicted);
    const bool passed = !measured.search_edge && measured.correlation >= minimum_correlation &&
        error <= std::max(2*dt,arrival_relative_tolerance*predicted);
    std::cout << "{\"event\":\"result\",\"case\":\"" << name
        << "\",\"measured_delay_s\":" << measured.measured_delay_s
        << ",\"error_s\":" << error << ",\"relative_error\":" << error/predicted
        << ",\"correlation\":" << measured.correlation
        << ",\"search_edge\":" << (measured.search_edge ? "true" : "false")
        << ",\"owned_device_bytes\":" << session.owned_device_bytes()
        << ",\"elapsed_s\":" << elapsed(started)
        << ",\"passed\":" << (passed ? "true" : "false") << "}\n";
    return passed;
}
void copy_physical_plane(cuda::DeviceReadOnlyFloatView field, const Grid3D& grid,
    std::size_t storage_z, std::vector<float>& destination) {
    require(destination.size() == grid.nx*grid.ny,"Traction plane destination mismatch");
    const auto offset = grid.linear_index(grid.physical_origin_x(),grid.physical_origin_y(),storage_z);
    cuda::check(cudaMemcpy2D(destination.data(), grid.nx*sizeof(float),
        field.data()+offset, grid.allocated_nx()*sizeof(float),
        grid.nx*sizeof(float),grid.ny,cudaMemcpyDeviceToHost),"download traction plane");
}
struct TractionResidual {
    double szz_zero = 0, szz_odd = 0, sxz_odd = 0, syz_odd = 0, stress_norm = 0;
};
void update_norm(double value, double& norm) {
    require(std::isfinite(value),"Non-finite free-surface stress");
    norm = std::max(norm,std::abs(value));
}
TractionResidual traction_residual(cuda::DeviceElasticWavefieldConstView view,
    const TractionFreeSurface& surface) {
    const auto& grid = view.grid;
    const auto k0 = surface.surface_storage_z;
    std::vector<float> upper(grid.nx*grid.ny), lower(upper.size());
    TractionResidual result;
    copy_physical_plane(view.szz_pa,grid,k0,upper);
    for (float value : upper) update_norm(value,result.szz_zero);
    for (std::size_t d=1;d<=surface.ghost_depth;++d) {
        copy_physical_plane(view.szz_pa,grid,k0-d,upper);
        copy_physical_plane(view.szz_pa,grid,k0+d,lower);
        for (std::size_t i=0;i<upper.size();++i) {
            update_norm(static_cast<double>(upper[i])+lower[i],result.szz_odd);
            update_norm(lower[i],result.stress_norm);
        }
    }
    for (std::size_t c=0;c<2;++c) {
        const auto field = c ? view.syz_pa : view.sxz_pa;
        double& residual = c ? result.syz_odd : result.sxz_odd;
        for (std::size_t d=0;d<surface.ghost_depth;++d) {
            copy_physical_plane(field,grid,k0-1-d,upper);
            copy_physical_plane(field,grid,k0+d,lower);
            for (std::size_t i=0;i<upper.size();++i) {
                update_norm(static_cast<double>(upper[i])+lower[i],residual);
                update_norm(lower[i],result.stress_norm);
            }
        }
    }
    return result;
}
bool free_surface_case() {
    constexpr std::size_t steps = 640;
    const auto grid = make_grid(64,64,64,12,true);
    print_common("free_surface",grid,steps,1);
    std::cout << "{\"event\":\"free_surface_geometry\",\"source_m\":[315,315,80],"
        "\"receiver_m\":[395,315,80],\"moment_components\":[1e11,1e11,1e11,5e10,3e10,2e10],"
        "\"checkpoints\":[1,128,256,384,512,640],\"traction_absolute_tolerance_pa\":0,"
        "\"shear_surface_rule\":\"half-sum across k0-1 and k0, not sxz(k0)=0\"}\n";
    const auto coefficients = homogeneous_coefficients(grid);
    const auto source = source_for(grid,{315,315,80},
        {scalar_moment,scalar_moment,scalar_moment,.5*scalar_moment,.3*scalar_moment,.2*scalar_moment});
    const auto receivers = receivers_for(grid,{{395,315,80}});
    const auto surface = prepare_traction_free_surface(grid);
    const auto profile = profile_for(grid,true);
    const auto started = Clock::now();
    cuda::CudaForwardSession session(coefficients,source,receivers,profile,surface,steps);
    bool passed = true;
    double active_norm = 0;
    for (const std::size_t checkpoint : {1u,128u,256u,384u,512u,640u}) {
        const auto metadata = session.advance(checkpoint-session.completed_steps());
        const auto residual = traction_residual(session.device_wavefield_view(),surface);
        active_norm = std::max(active_norm,residual.stress_norm);
        passed = passed && residual.szz_zero == 0 && residual.szz_odd == 0 &&
                 residual.sxz_odd == 0 && residual.syz_odd == 0;
        require(metadata.completed_steps == checkpoint &&
            metadata.velocity_time_s == static_cast<double>(checkpoint)*dt &&
            metadata.stress_time_s == (static_cast<double>(checkpoint)-.5)*dt,
            "Completed-step velocity/stress clock changed");
        std::cout << "{\"event\":\"traction_checkpoint\",\"step\":" << checkpoint
            << ",\"velocity_time_s\":" << metadata.velocity_time_s
            << ",\"stress_time_s\":" << metadata.stress_time_s
            << ",\"szz_surface_pa\":" << residual.szz_zero
            << ",\"szz_odd_residual_pa\":" << residual.szz_odd
            << ",\"sxz_odd_residual_pa\":" << residual.sxz_odd
            << ",\"syz_odd_residual_pa\":" << residual.syz_odd
            << ",\"stress_norm_pa\":" << residual.stress_norm << "}\n";
    }
    passed = passed && active_norm > 0;
    std::cout << "{\"event\":\"result\",\"case\":\"free_surface\",\"field_nonzero\":"
        << (active_norm > 0 ? "true" : "false")
        << ",\"owned_device_bytes\":" << session.owned_device_bytes()
        << ",\"elapsed_s\":" << elapsed(started)
        << ",\"passed\":" << (passed ? "true" : "false") << "}\n";
    return passed;
}
double trace_energy(const std::array<std::vector<float>,3>& traces,
    std::size_t samples, double begin, double end) {
    double sum = 0;
    std::size_t count = 0;
    for (const auto& component : traces) {
        require(component.size() == samples,"CPML energy trace layout mismatch");
        for (std::size_t i=0;i<samples;++i) {
            const double t = static_cast<double>(i+1)*dt;
            if (t < begin || t > end) continue;
            const double value = component[i];
            require(std::isfinite(value),"Non-finite CPML receiver samples");
            sum += value*value;
            ++count;
        }
    }
    require(count > 0 && std::isfinite(sum),"Invalid CPML energy window");
    return sum*dt;
}
bool cpml_case() {
    constexpr std::size_t steps = 2200;
    const auto grid = make_grid(64,64,64,16);
    print_common("cpml_reflection",grid,steps,1);
    std::cout << "{\"event\":\"cpml_geometry\",\"source_m\":[315,315,315],"
        "\"receiver_m\":[395,315,315],\"source\":\"isotropic\","
        "\"moment_components\":[1e11,1e11,1e11,0,0,0],"
        "\"late_gate_s\":[0.22,0.55],\"energy_components\":\"Vx+Vy+Vz squared\","
        "\"maximum_energy_ratio\":0.01,\"baseline\":\"same grid, identity CPML coefficients\"}\n";
    const auto coefficients = homogeneous_coefficients(grid);
    const auto source = source_for(grid,{315,315,315},isotropic_explosion(scalar_moment));
    const auto receivers = receivers_for(grid,{{395,315,315}});
    std::array<double,2> late{}, direct{};
    const auto started = Clock::now();
    for (std::size_t baseline=0;baseline<2;++baseline) {
        const auto profile = profile_for(grid,false,baseline!=0);
        cuda::CudaForwardSession session(coefficients,source,receivers,profile,std::nullopt,steps);
        advance_batched(session);
        // Move the three histories instead of allocating duplicate full traces.
        const auto traces = session.take_receiver_traces();
        if(!trace_directory.empty())for(std::size_t component=0;component<3;++component){
            const auto name=std::string(baseline?"identity-":"cpml-")+std::to_string(component)+".f32";
            std::ofstream output(trace_directory/name,std::ios::binary);
            output.write(reinterpret_cast<const char*>(traces[component].data()),std::streamsize(traces[component].size()*sizeof(float)));
            require(bool(output),"Cannot write physical receiver traces");
        }
        late[baseline] = trace_energy(traces,steps,cpml_gate_begin,cpml_gate_end);
        direct[baseline] = trace_energy(traces,steps,.04,.15);
        std::cout << "{\"event\":\"cpml_run\",\"identity_baseline\":"
            << (baseline ? "true" : "false") << ",\"late_energy\":" << late[baseline]
            << ",\"direct_energy\":" << direct[baseline]
            << ",\"owned_device_bytes\":" << session.owned_device_bytes() << "}\n";
    }
    require(direct[0] > 0 && direct[1] > 0 && late[1] > 0,
        "CPML comparison must have nonzero incident and baseline reflected energy");
    const double ratio = late[0]/late[1];
    const bool passed = std::isfinite(ratio) && ratio <= maximum_reflected_energy_ratio;
    std::cout << "{\"event\":\"result\",\"case\":\"cpml_reflection\",\"energy_ratio\":"
        << ratio << ",\"ratio_db\":" << (ratio > 0 ? 10*std::log10(ratio) : -300)
        << ",\"direct_energy_ratio\":" << direct[0]/direct[1]
        << ",\"elapsed_s\":" << elapsed(started)
        << ",\"passed\":" << (passed ? "true" : "false") << "}\n";
    return passed;
}
struct MemoryInfo {std::size_t free_bytes = 0,total_bytes = 0;};
MemoryInfo memory_info() {
    MemoryInfo result;
    cuda::check(cudaMemGetInfo(&result.free_bytes,&result.total_bytes),"benchmark memory query");
    return result;
}
void performance_case(const char* name, const Grid3D& grid,
    std::size_t receiver_count, bool heterogeneous) {
    constexpr std::size_t warm_steps = 32, measured_steps = 128;
    print_common(name,grid,warm_steps+measured_steps,receiver_count,heterogeneous);
    const auto prep_started = Clock::now();
    auto model = make_homogeneous_model(grid,{3000.f,1500.f,2200.f});
    if (heterogeneous) {
        // Deterministic smooth layered contrast; every scalar is physically
        // valid and is fixed by the report, rather than randomized per run.
        for (std::size_t z=0;z<grid.nz;++z) for (std::size_t y=0;y<grid.ny;++y)
            for (std::size_t x=0;x<grid.nx;++x) {
                const auto i=grid.physical_linear_index(x,y,z);
                const float f = static_cast<float>(z)/static_cast<float>(grid.nz-1);
                model.vp_m_s[i]=2400.f+600.f*f;
                model.vs_m_s[i]=1200.f+300.f*f;
                model.density_kg_m3[i]=2000.f+200.f*f;
            }
    }
    const auto coefficients = prepare_elastic_coefficients(model);
    // Host model storage is needed by the production UI, so retain it in this
    // profile, and separately report its byte count rather than hiding it.
    const double cx=5.0*static_cast<double>(grid.nx-1);
    const double cy=5.0*static_cast<double>(grid.ny-1);
    const double cz=5.0*static_cast<double>(grid.nz-1);
    const auto source=source_for(grid,{cx,cy,cz},isotropic_explosion(scalar_moment));
    std::vector<PhysicalPoint3D> positions;
    positions.reserve(receiver_count);
    const std::size_t count_x=receiver_count==500?100:receiver_count;
    const std::size_t count_y=receiver_count==500?5:1;
    for(std::size_t y=0;y<count_y;++y)for(std::size_t x=0;x<count_x;++x) {
        const double fx=count_x>1 ? static_cast<double>(x)/static_cast<double>(count_x-1) : .5;
        const double fy=count_y>1 ? static_cast<double>(y)/static_cast<double>(count_y-1) : .5;
        positions.push_back({10.0+(static_cast<double>(grid.nx)-3)*10.0*fx,
                             10.0+(static_cast<double>(grid.ny)-3)*10.0*fy,10});
    }
    const auto receivers=receivers_for(grid,positions);
    const auto profile=profile_for(grid);
    std::cout << "{\"event\":\"performance_geometry\",\"case\":\"" << name
        << "\",\"source_m\":[" << cx << ',' << cy << ',' << cz
        << "],\"moment_components\":[1e11,1e11,1e11,0,0,0],\"receiver_grid\":["
        << count_x << ',' << count_y << "],\"receiver_x_range_m\":[10,"
        << (static_cast<double>(grid.nx)-2)*10
        << "],\"receiver_y_range_m\":[" << positions.front().y_m << ',' << positions.back().y_m
        << "],\"receiver_z_m\":10,\"material_profile\":\""
        << (heterogeneous ? "linear_z" : "homogeneous")
        << "\",\"vp_range_m_s\":[" << (heterogeneous ? 2400 : 3000)
        << ",3000],\"vs_range_m_s\":[" << (heterogeneous ? 1200 : 1500)
        << ",1500],\"rho_range_kg_m3\":[" << (heterogeneous ? 2000 : 2200) << ",2200]}\n";
    const double prepare_seconds=elapsed(prep_started);
    const auto before=memory_info();
    std::size_t owned_bytes=0;
    double create_seconds=0,warm_seconds=0,step_seconds=0;
    MemoryInfo during;
    {
        const auto create_start=Clock::now();
        cuda::CudaForwardSession session(coefficients,source,receivers,profile,std::nullopt,warm_steps+measured_steps);
        create_seconds=elapsed(create_start);
        owned_bytes=session.owned_device_bytes();
        during=memory_info();
        const auto warm_start=Clock::now();(void)session.advance(warm_steps);warm_seconds=elapsed(warm_start);
        const auto step_start=Clock::now();(void)session.advance(measured_steps);step_seconds=elapsed(step_start);
    }
    cuda::synchronize();
    const auto after=memory_info();
    std::cout << "{\"event\":\"performance\",\"case\":\"" << name
        << "\",\"heterogeneous\":" << (heterogeneous ? "true" : "false")
        << ",\"receiver_grid\":[" << count_x << ',' << count_y << ']'
        << ",\"host_model_bytes\":" << model.cell_count()*3*sizeof(float)
        << ",\"host_coefficient_bytes\":" << coefficients.cell_count()*9*sizeof(float)
        << ",\"owned_device_bytes\":" << owned_bytes
        << ",\"free_before_bytes\":" << before.free_bytes
        << ",\"free_during_bytes\":" << during.free_bytes
        << ",\"free_after_bytes\":" << after.free_bytes
        << ",\"total_device_bytes\":" << before.total_bytes
        << ",\"prepare_s\":" << prepare_seconds << ",\"session_create_s\":" << create_seconds
        << ",\"warm_steps\":" << warm_steps << ",\"warm_s\":" << warm_seconds
        << ",\"measured_steps\":" << measured_steps << ",\"step_wall_s\":" << step_seconds
        << ",\"steps_per_s\":" << measured_steps/step_seconds
        << ",\"physical_cells_steps_per_s\":" << static_cast<double>(grid.physical_cell_count())*measured_steps/step_seconds
        << ",\"allocated_cells_steps_per_s\":" << static_cast<double>(grid.allocated_cell_count())*measured_steps/step_seconds
        << ",\"display_included\":false,\"throughput_threshold\":null}\n";
}
void performance_suite() {
    performance_case("performance_small",make_grid(64,48,64),16,false);
    performance_case("performance_reference",make_grid(300,50,300),500,false);
    performance_case("performance_200cube",make_grid(200,200,200),500,false);
    performance_case("performance_heterogeneous",make_grid(64,64,64),64,true);
}
bool metrics_self_test() {
    constexpr std::size_t samples=1280;
    std::vector<float> a(samples),b(samples);
    constexpr double expected=.04;
    for(std::size_t i=0;i<samples;++i) {
        const double t=static_cast<double>(i+1)*dt;
        a[i]=static_cast<float>(ricker_value({20,.1,1},t));
        b[i]=static_cast<float>(2*ricker_value({20,.1+expected,1},t));
    }
    const auto result=correlation_delay(a.data(),b.data(),samples,dt,.055,.145,expected);
    require(std::abs(result.measured_delay_s-expected)<dt*.01 && result.correlation>.999999,
            "Independent delay metric rejected a known delayed/scaled Ricker signal");
    std::array<std::vector<float>,3> constant;
    for(auto& component:constant)component.assign(samples,2.f);
    const auto energy=trace_energy(constant,samples,.001,.002);
    // Inclusive original sample times: 1, 1.25, 1.5, 1.75 and 2 ms.
    require(std::abs(energy-3*5*4*dt)<1e-15,"Energy metric changed the original sample clock");
    std::fill(a.begin(),a.end(),0.f);std::fill(b.begin(),b.end(),0.f);
    bool rejected=false;
    try {(void)correlation_delay(a.data(),b.data(),samples,dt,.055,.145,expected);}
    catch(const std::runtime_error&) {rejected=true;}
    require(rejected,"Zero arrival data must not produce a successful correlation");
    std::cout << "{\"event\":\"metrics_self_test\",\"passed\":true,\"cuda_used\":false}\n";
    return true;
}
void describe() {
    std::cout << "Wave3D independent physical benchmark. No simulation runs without --run.\n"
        "--metrics-self-test  CPU-only analytic metric checks (no CUDA initialization).\n"
        "--run arrival       96^3, 1280 steps each, separate P and S source experiments.\n"
        "--run free-surface  64^3, top free, 640 steps; exact staggered traction residual.\n"
        "--run cpml          64^3, PML16, 2200 steps each; enabled versus identity baseline.\n"
        "--run performance   small/reference/200cube/nonuniform; 32 warm + 128 timed steps.\n"
        "--run all           physics checks, then informational performance profiles.\n"
        "Arrival |error| <= max(2dt, 5% theoretical delay), NCC >= 0.90; free traction == 0;\n"
        "CPML late three-component energy ratio <= 0.01 on the predeclared 0.22..0.55s gate.\n"
        "Each executed experiment prints JSON lines with parameters and measured results.\n"
        "Performance numbers describe the solver only; no FPS or display claims are made.\n";
}
} // namespace

int main(int argc,char** argv) {
    std::cout << std::setprecision(17) << std::unitbuf;
    try {
        if(argc==1 || (argc==2 && std::string(argv[1])=="--describe")) {describe();return 0;}
        if(argc==2 && std::string(argv[1])=="--metrics-self-test")return metrics_self_test()?0:1;
        if((argc!=3&&argc!=5) || std::string(argv[1])!="--run") {describe();return 2;}
        const std::string selected=argv[2];
        if(argc==5){require(selected=="cpml"&&std::string(argv[3])=="--trace-dir","Trace output currently supports --run cpml --trace-dir DIRECTORY");
            trace_directory=std::filesystem::u8path(argv[4]);require(!std::filesystem::exists(trace_directory),"Refusing to overwrite physical trace output");std::filesystem::create_directories(trace_directory);}
        if(selected!="all" && selected!="arrival" && selected!="free-surface" &&
           selected!="cpml" && selected!="performance") {describe();return 2;}
        // Initialize before memory measurements so lazy CUDA-context overhead
        // is not mistaken for a solver leak in the first case.
        cuda::check(cudaFree(nullptr),"initialize benchmark CUDA context");
        int device=0;cudaDeviceProp properties{};
        cuda::check(cudaGetDevice(&device),"benchmark CUDA device");
        cuda::check(cudaGetDeviceProperties(&properties,device),"benchmark device properties");
        int runtime=0,driver=0;
        cuda::check(cudaRuntimeGetVersion(&runtime),"benchmark runtime version");
        cuda::check(cudaDriverGetVersion(&driver),"benchmark driver version");
        std::cout << "{\"event\":\"environment\",\"device\":" << device
            << ",\"gpu\":\"" << properties.name << "\",\"runtime_version\":" << runtime
            << ",\"driver_version\":" << driver << ",\"compute_capability\":["
            << properties.major << ',' << properties.minor << "]}\n";
        bool passed=true;
        const auto run=[&](const char* name,auto action) {
            try {const bool ok=action();passed=ok&&passed;}
            catch(const std::exception& e) {
                // Error text is plain stderr; JSON result stays valid even if
                // a CUDA message contains quotes or a Windows path.
                std::cerr << name << ": " << e.what() << '\n';
                std::cout << "{\"event\":\"result\",\"case\":\"" << name
                    << "\",\"exception\":true,\"passed\":false}\n";
                passed=false;
            }
        };
        if(selected=="all" || selected=="arrival") {
            run("arrival_p",[]{return arrival_case(false);});
            run("arrival_s",[]{return arrival_case(true);});
        }
        if(selected=="all" || selected=="free-surface")run("free_surface",free_surface_case);
        if(selected=="all" || selected=="cpml")run("cpml_reflection",cpml_case);
        if(selected=="all" || selected=="performance")
            run("performance",[]{performance_suite();return true;});
        std::cout << "{\"event\":\"summary\",\"suite\":\"" << selected
            << "\",\"passed\":" << (passed?"true":"false") << "}\n";
        return passed?0:1;
    } catch(const std::exception& e) {std::cerr << "physics benchmark: " << e.what() << '\n';return 1;}
}
