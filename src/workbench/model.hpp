#pragma once
#include "wave3d/model/physical_model.hpp"
#include "wave3d/acquisition/source.hpp"
#include "wave3d/acquisition/surface_traction.hpp"
#include <filesystem>
#include <array>
#include <cstdint>
#include <functional>
#include <limits>
#include <string>
#include <utility>
#include <vector>
#include <optional>
#include "output_sampling.hpp"
#include "operation.hpp"
#include "grid_limits.hpp"
#include "record_output_spec.hpp"
#include "solver_settings.hpp"

namespace workbench {
inline constexpr int minimum_cpml_points=1,maximum_cpml_points=64;
enum class RegionShape { Layer, Box, Ellipsoid, Cylinder };
struct MaterialRegion {
    std::string name="Region";
    RegionShape shape=RegionShape::Layer;
    bool enabled=true,gradient=false;
    // Fractional physical-grid indices. Layer tilt is dz/dx and dz/dy,
    // referenced to the horizontal centre of the physical domain.
    std::array<double,3> lower{0,0,16},upper{63,47,32};
    std::array<double,2> tilt{0,0};
    double rotation_deg=0;
    wave3d::ElasticMaterial top{4200,2300,2500},bottom{4200,2300,2500};
};
enum MomentMechanism : int { Explosion = 0, DoubleCouple = 1, Tensile = 2, Mixed = 3, FullMomentTensor = 4 };

struct Config {
    GridLimits grid_limits;
    int nx=64, ny=48, nz=64, pml=12, steps=2000, batch=8;
    float spacing=10, dt_ms=.25f;
    bool free_top=true, automatic_dt=true;
    int preset=1;
    wave3d::ElasticMaterial material{3000,1500,2200}, layer{4200,2300,2500};
    float interface_depth=.5f, radius=.2f, dip=.25f;
    bool custom_model=false;
    std::vector<MaterialRegion> regions;
    double source[3]{315,235,150}, moment=1e11, frequency=20, delay=.06;
    int mechanism=0;
    int source_kind=0; // 0 moment tensor, 1 prescribed vertical surface traction
    int spatial_order=12;
    double surface_pressure_pa=1e5,surface_width_x_m=60,surface_width_y_m=60;
    double strike=0, source_dip=45, rake=90;
    double tensile_angle_deg=45, source_origin_time_s=0;
    std::array<double,6> source_moment_nm{};
    int rx=16, ry=1;
    double receiver_origin[3]{10,235,10}, receiver_spacing[2]{40,10};
    // Optional physical XY end of a horizontal straight line. Origin is the
    // existing receiver_origin, count is rx, and ry must be one.
    std::optional<std::array<double,2>> receiver_line_end;
    int shots=1;
    double shot_dx=10;
    int shot_rows=1;
    double shot_dy=10;
    double world_origin[2]{0,0},cmp_bin[2]{10,10};
    OutputSamplingSpec output_sampling;
    int sequence_output=2;
    RecordOutputSpec record_output;
    SolverSettings solver;
};
struct Model {
    wave3d::PhysicalModel physical;
    bool free_top=true;
};
// Geometry remains in metres in Config and version-1 run files.
double grid_index(double physical,double spacing);
void set_spacing_preserving_indices(Config&,float new_spacing);
void apply_scale_preset(Config&,bool reference_scale);
wave3d::Grid3D grid(const Config&);
// Long CPU operations observe an optional thread-local OperationScope at
// allocation, layer/block and pre-commit boundaries. Single core validation
// and system I/O calls are not forcibly interrupted.
Model generate(const Config&);
void validate_model_definition(const Config&);
std::pair<double,double> procedural_wave_speeds(const Config&); // max Vp, min Vs
void validate(const Config&, const Model&);
double time_step(const Config&, const Model&);
double resolved_time_step(const Config&,double maximum_vp);
std::size_t resolved_step_count(const Config&,double dt);
double cfl_limit(const Model&);
std::vector<wave3d::PhysicalPoint3D> receiver_positions(const Config&);
wave3d::MomentTensorSource source(const Config&, const wave3d::Grid3D&, int shot=0);
wave3d::MomentTensorSource source(const Config&, const wave3d::PhysicalModel&, int shot=0);
struct SourceMaterial {
    wave3d::ElasticMaterial material;
    wave3d::PhysicalPoint3D node;
};
bool source_needs_local_material(const Config&) noexcept;
SourceMaterial source_material_at(const wave3d::PhysicalModel&, const wave3d::PhysicalPoint3D&);
void validate_source_mechanism(const Config&);
wave3d::SymmetricMomentTensor resolve_source_moment(const Config&, const SourceMaterial* material=nullptr);
wave3d::PreparedSurfaceTraction surface_load(const Config&,const wave3d::Grid3D&,int shot=0);
std::size_t shot_count(const Config&);
Model read_s3dm(const std::filesystem::path&,const GridLimits& limits={},int spatial_order=12);
// Three headerless float32 volumes, x fastest: [z][y][x], SI units.
Model read_raw_materials(const Config&,const std::array<std::filesystem::path,3>&,bool big_endian=false);
void write_s3dm(const std::filesystem::path&, const Model&);
void write_config(const std::filesystem::path&, const Config&, const std::string& model_path);
Config read_config(const std::filesystem::path&, std::string& model_path);
enum class VtiEncoding { Ascii, Appended };
void write_vti(const std::filesystem::path&, const Model&, VtiEncoding=VtiEncoding::Ascii);
void write_wave_vti(const std::filesystem::path&, const wave3d::Grid3D&,
    const std::array<const std::vector<float>*,9>&, double stress_time=0,
    double velocity_time=0, VtiEncoding=VtiEncoding::Ascii);
using WavePlaneReader=std::function<void(int,std::size_t,std::vector<float>&)>;
void write_wave_vti(const std::filesystem::path&,const wave3d::Grid3D&,const WavePlaneReader&,
    double stress_time,double velocity_time,VtiEncoding=VtiEncoding::Ascii);
struct Record {
    wave3d::Grid3D grid;
    std::vector<wave3d::PhysicalPoint3D> positions;
    wave3d::MomentTensorSource source;
    std::optional<wave3d::SurfaceTraction> surface_load;
    int spatial_order=12,propagation_precision=0;
    double dt=0;
    double first_time=std::numeric_limits<double>::quiet_NaN();
    unsigned component_mask=7;
    std::size_t samples=0;
    std::array<std::vector<float>,3> values;
    std::array<const std::vector<float>*,3> views{};
    std::size_t storage_stride=0;
    std::vector<std::int32_t> trace_ids;
    std::vector<double> trace_first_times,trace_intervals;
    bool component_known=true,amplitude_unit_known=true,uniform_time=true;
    std::string component_name="Velocity",amplitude_unit="m/s";
    int amplitude_unit_code=6,segy_revision=-1,segy_format=5;
    std::int32_t shot_id=1,energy_source_id=0;
    bool coordinates_in_metres=true;
    std::array<double,2> world_origin{0,0},cmp_bin{10,10};
    std::vector<std::array<std::int32_t,2>> cmp_indices; // Inline(Y), Crossline(X).
    int shot_index_x=0,shot_index_y=0;
    OutputSamplingSpec output_sampling;
    bool source_complete=false;
};
inline const std::vector<float>& record_values(const Record& r,int c){return r.views[c]?*r.views[c]:r.values[c];}
inline float record_sample(const Record& r,int c,std::size_t receiver,std::size_t sample){return record_values(r,c)[receiver*(r.storage_stride?r.storage_stride:r.samples)+sample];}
inline double record_first_time(const Record& r){return std::isfinite(r.first_time)?r.first_time:r.dt;}
void write_segy(const std::filesystem::path& prefix, const Record&);
void write_segy_sampled(const std::filesystem::path& prefix,const Record&,const OutputSamplingSpec&,bool source_complete);
Record read_segy(const std::filesystem::path&);
void write_geometry(const std::filesystem::path&, const Record&);
}
