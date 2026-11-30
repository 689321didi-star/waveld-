#include "model.hpp"
#include "vti_stream.hpp"
#include "survey.hpp"
#include "native_record.hpp"
#include "wave3d/model/elastic_coefficients.hpp"
#include "wave3d/numerics/elastic_validation.hpp"
#include "wave3d/acquisition/receiver_sampler.hpp"
#include "wave3d/acquisition/moment_source_injector.hpp"
#ifdef WAVE3D_ENABLE_CUDA
#include "wave3d/cuda/forward_session.hpp"
#endif
#include <fstream>
#include <iomanip>
#include <cstring>
#include <limits>
#include <map>

namespace workbench {
namespace {
constexpr std::size_t maximum_cells=maximum_allocated_points;
constexpr std::size_t operation_block_bytes=1024*1024;
void require(bool condition,const char* message) { if(!condition) throw std::runtime_error(message); }
template<class F> void atomic_file(const std::filesystem::path& path,F write) {
    operation_checkpoint(0,1,"Prepare output");
    require(!path.empty(),"Choose a filename");
    require(!std::filesystem::exists(path),"Destination exists; choose a new filename");
    auto temp=path; temp+=L".part";
    require(!std::filesystem::exists(temp),"Temporary file already exists");
    try { std::ofstream out(temp,std::ios::binary); require(bool(out),"Cannot create output file");
        write(out);operation_checkpoint(0,1,"Flush output");out.flush();require(bool(out),"Output write failed");out.close();require(bool(out),"Output close failed; destination not committed");
        operation_checkpoint(0,1,"Commit output");
        // Rename is the commit point. Never observe cancellation after success.
        std::filesystem::rename(temp,path);
    } catch(...) {std::error_code error;std::filesystem::remove(temp,error);throw;}
}
void put_le(std::ostream& out,std::uint32_t value) {
    const unsigned char b[]{static_cast<unsigned char>(value),static_cast<unsigned char>(value>>8),
        static_cast<unsigned char>(value>>16),static_cast<unsigned char>(value>>24)};
    out.write(reinterpret_cast<const char*>(b),4);
}
std::uint32_t get_le(std::istream& in) {
    unsigned char b[4]{};in.read(reinterpret_cast<char*>(b),4);require(bool(in),"Truncated S3DM");
    return std::uint32_t(b[0])|(std::uint32_t(b[1])<<8)|(std::uint32_t(b[2])<<16)|(std::uint32_t(b[3])<<24);
}
std::uint32_t bits(float value){std::uint32_t out;std::memcpy(&out,&value,4);return out;}
float scalar(std::uint32_t value){float out;std::memcpy(&out,&value,4);return out;}
std::uint32_t decode_le(const unsigned char* b){return std::uint32_t(b[0])|(std::uint32_t(b[1])<<8)|(std::uint32_t(b[2])<<16)|(std::uint32_t(b[3])<<24);}
void encode_le(unsigned char* b,std::uint32_t value){for(int i=0;i<4;++i)b[i]=static_cast<unsigned char>(value>>(8*i));}
void vti_header(std::ostream& out,const wave3d::Grid3D& g,double stress_time=0,double velocity_time=0){
    out<<std::setprecision(9)<<"<?xml version=\"1.0\"?>\n<VTKFile type=\"ImageData\" version=\"0.1\" byte_order=\"LittleEndian\">\n<ImageData WholeExtent=\"0 "
       <<g.nx-1<<" 0 "<<g.ny-1<<" 0 "<<g.nz-1<<"\" Origin=\"0 0 0\" Spacing=\""<<g.dx_m<<' '<<g.dy_m<<' '<<g.dz_m
       <<"\"><FieldData><DataArray type=\"Float64\" Name=\"StressTime_s\" NumberOfTuples=\"1\" format=\"ascii\">"<<stress_time
       <<"</DataArray><DataArray type=\"Float64\" Name=\"VelocityTime_s\" NumberOfTuples=\"1\" format=\"ascii\">"<<velocity_time
       <<"</DataArray></FieldData><Piece Extent=\"0 "<<g.nx-1<<" 0 "<<g.ny-1<<" 0 "<<g.nz-1<<"\"><PointData>\n";
}
void vti_end(std::ostream& out){out<<"</PointData><CellData/></Piece></ImageData></VTKFile>\n";}
}
double grid_index(double physical,double spacing){
    require(std::isfinite(spacing)&&spacing>0,"Spacing must be finite and positive");
    require(std::isfinite(physical),"Coordinate must be finite");
    const double index=physical/spacing;
    require(std::isfinite(index)&&(physical==0||index!=0),"Grid index is not representable");
    return index;
}
void set_spacing_preserving_indices(Config& c,float new_spacing){
    require(std::isfinite(new_spacing)&&new_spacing>0,"Spacing must be finite and positive");
    require(std::isfinite(c.spacing)&&c.spacing>0,"Current spacing must be finite and positive");
    if(new_spacing==c.spacing)return;
    Config next=c;
    const auto rescale=[&](double physical){
        require(std::isfinite(physical),"Coordinate must be finite");
        const double result=physical*(double(new_spacing)/double(c.spacing));
        require(std::isfinite(result)&&(physical==0||result!=0),"Rescaled coordinate is not representable");
        return result;
    };
    for(int axis=0;axis<3;++axis){next.source[axis]=rescale(c.source[axis]);next.receiver_origin[axis]=rescale(c.receiver_origin[axis]);}
    for(int axis=0;axis<2;++axis)next.receiver_spacing[axis]=rescale(c.receiver_spacing[axis]);
    if(next.receiver_line_end)for(auto& value:*next.receiver_line_end)value=rescale(value);
    next.surface_width_x_m=rescale(c.surface_width_x_m);next.surface_width_y_m=rescale(c.surface_width_y_m);
    next.shot_dx=rescale(c.shot_dx);next.shot_dy=rescale(c.shot_dy);next.spacing=new_spacing;
    c=next;
}
void apply_scale_preset(Config& c,bool reference_scale){
    require(std::isfinite(c.spacing)&&c.spacing>0,"Spacing must be finite and positive");
    (void)shot_count(c);
    Config next=c;next.receiver_line_end.reset();
    next.nx=reference_scale?300:64;next.ny=reference_scale?50:48;next.nz=reference_scale?300:64;
    next.rx=reference_scale?100:16;next.ry=reference_scale?5:1;
    const double h=c.spacing;
    next.source[0]=(next.nx-1)*.5*h;next.source[1]=(next.ny-1)*.5*h;
    next.source[2]=(reference_scale?75.0:15.0)*h;
    next.receiver_origin[0]=h;next.receiver_origin[1]=next.ry==1?next.source[1]:h;next.receiver_origin[2]=h;
    next.receiver_spacing[0]=(reference_scale?3.0:4.0)*h;
    next.receiver_spacing[1]=next.ry==1?h:(next.ny-3)*h/(next.ry-1);
    if(next.shots>1){
        const double lower=(h-next.source[0])/(next.shots-1);
        const double upper=((next.nx-2)*h-next.source[0])/(next.shots-1);
        next.shot_dx=std::clamp(next.shot_dx,lower,upper);
    }
    if(next.shot_rows>1){
        const double lower=(h-next.source[1])/(next.shot_rows-1);
        const double upper=((next.ny-2)*h-next.source[1])/(next.shot_rows-1);
        next.shot_dy=std::clamp(next.shot_dy,lower,upper);
    }
    c=next;
}
wave3d::Grid3D grid(const Config& c){
    validate_grid_limits(c.grid_limits);
    require(c.nx>=12&&c.ny>=12&&c.nz>=12&&c.pml>=minimum_cpml_points&&c.pml<=maximum_cpml_points,"Grid >=12 per axis and CPML 1..64 required");
    const int dimensions[]{c.nx,c.ny,c.nz};
    for(int axis=0;axis<3;++axis)require(dimensions[axis]>=c.grid_limits.minimum_axis[axis]&&dimensions[axis]<=c.grid_limits.maximum_axis[axis],
        "Physical axis point count is outside the configured range");
    require(std::isfinite(c.spacing)&&c.spacing>0,"Spacing must be positive");
    wave3d::Grid3D g{std::size_t(c.nx),std::size_t(c.ny),std::size_t(c.nz),c.spacing,c.spacing,c.spacing,wave3d::spatial_radius(c.spatial_order),
        {std::size_t(c.pml),std::size_t(c.pml)},{std::size_t(c.pml),std::size_t(c.pml)},
        {c.free_top?0u:std::size_t(c.pml),std::size_t(c.pml)},c.spatial_order};
    const auto physical=g.physical_cell_count();
    require(physical>=std::size_t(c.grid_limits.minimum_total)&&physical<=std::size_t(c.grid_limits.maximum_total),
        "Physical total point count is outside the configured range");
    require(g.allocated_cell_count()<=maximum_cells,"Grid exceeds the 64M allocated-cell budget");return g;
}
void validate_model_definition(const Config& c){
    wave3d::require_valid_elastic_material(c.material);
    require(c.regions.size()<=128,"At most 128 material regions are supported");
    if(!c.custom_model){wave3d::require_valid_elastic_material(c.layer);
        require(c.preset>=0&&c.preset<=8,"Unknown model preset");
        require(std::isfinite(c.interface_depth)&&c.interface_depth>0&&c.interface_depth<1&&
            std::isfinite(c.radius)&&c.radius>0&&c.radius<1&&std::isfinite(c.dip),"Invalid model geometry");return;}
    for(const auto& r:c.regions){
        require(!r.name.empty()&&r.name.size()<=96&&r.name.find_first_of("\r\n")==std::string::npos,"Region name must contain 1..96 UTF-8 bytes on one line");
        require(int(r.shape)>=0&&int(r.shape)<=3,"Unknown material region shape");
        if(!r.enabled)continue;
        for(int a=0;a<3;++a)require(std::isfinite(r.lower[a])&&std::isfinite(r.upper[a])&&r.upper[a]>r.lower[a],"Region bounds must be finite and increasing");
        require(std::isfinite(r.tilt[0])&&std::isfinite(r.tilt[1])&&std::isfinite(r.rotation_deg)&&
            std::abs(r.tilt[0])<=1e6&&std::abs(r.tilt[1])<=1e6&&std::abs(r.rotation_deg)<=36000,"Invalid region tilt or rotation");
        for(double v:r.lower)require(std::abs(v)<=1e9,"Region coordinates exceed the supported range");
        for(double v:r.upper)require(std::abs(v)<=1e9,"Region coordinates exceed the supported range");
        wave3d::require_valid_elastic_material(r.top);if(r.gradient)wave3d::require_valid_elastic_material(r.bottom);
    }
}
std::pair<double,double> procedural_wave_speeds(const Config& c){
    validate_model_definition(c);double vp=c.material.vp_m_s,vs=c.material.vs_m_s;
    const auto include=[&](const wave3d::ElasticMaterial& m){vp=std::max(vp,double(m.vp_m_s));vs=std::min(vs,double(m.vs_m_s));};
    if(c.custom_model){for(const auto& r:c.regions)if(r.enabled){include(r.top);if(r.gradient)include(r.bottom);}}
    else if(c.preset)include(c.layer);
    return {vp,vs};
}
namespace {
struct PreparedRegion {
    const MaterialRegion* region;
    std::array<double,3> centre{},half{};
    double cosine=1,sine=0;
};
wave3d::ElasticMaterial region_material(const Config& c,const std::vector<PreparedRegion>& regions,double x,double y,double z){
    for(auto it=regions.rbegin();it!=regions.rend();++it){const auto& r=*it->region;
        double local_z=z,q=0;bool inside=false;
        if(r.shape==RegionShape::Layer){
            local_z-=r.tilt[0]*(x-(c.nx-1)*.5)+r.tilt[1]*(y-(c.ny-1)*.5);
            inside=local_z>=r.lower[2]&&local_z<=r.upper[2];
        }else{
            if(z<r.lower[2]||z>r.upper[2])continue;
            const double dx=x-it->centre[0],dy=y-it->centre[1];
            const double u=(it->cosine*dx+it->sine*dy)/it->half[0],v=(-it->sine*dx+it->cosine*dy)/it->half[1];
            const double w=(z-it->centre[2])/it->half[2];
            if(r.shape==RegionShape::Box)inside=std::abs(u)<=1&&std::abs(v)<=1;
            else{q=u*u+v*v;if(r.shape==RegionShape::Ellipsoid)q+=w*w;inside=q<=1;}
        }
        if(!inside)continue;
        if(!r.gradient)return r.top;
        const double t=std::clamp((local_z-r.lower[2])/(r.upper[2]-r.lower[2]),0.,1.);
        const auto lerp=[&](float a,float b){return float(double(a)+t*(double(b)-a));};
        return {lerp(r.top.vp_m_s,r.bottom.vp_m_s),lerp(r.top.vs_m_s,r.bottom.vs_m_s),lerp(r.top.density_kg_m3,r.bottom.density_kg_m3)};
    }
    return c.material;
}
}
Model generate(const Config& c){
    operation_checkpoint(0,1,"Prepare model generation");validate_model_definition(c);
    std::vector<PreparedRegion> regions;
    if(c.custom_model)for(const auto& r:c.regions)if(r.enabled){PreparedRegion p{};p.region=&r;
        for(int a=0;a<3;++a){p.centre[a]=(r.lower[a]+r.upper[a])*.5;p.half[a]=(r.upper[a]-r.lower[a])*.5;}
        const double angle=r.rotation_deg*(3.14159265358979323846/180);p.cosine=std::cos(angle);p.sine=std::sin(angle);regions.push_back(p);}
    Model m;m.physical.grid=grid(c);m.free_top=c.free_top;auto& p=m.physical;const auto& g=p.grid;
    operation_checkpoint(0,3,"Allocate model");p.vp_m_s.resize(g.physical_cell_count());
    operation_checkpoint(1,3,"Allocate model");p.vs_m_s.resize(p.vp_m_s.size());
    operation_checkpoint(2,3,"Allocate model");p.density_kg_m3.resize(p.vp_m_s.size());operation_checkpoint(3,3,"Allocate model");
    for(std::size_t z=0;z<g.nz;++z){operation_checkpoint(z,g.nz,"Generate model");
      for(std::size_t y=0;y<g.ny;++y)for(std::size_t x=0;x<g.nx;++x){
        if(c.custom_model){const auto i=x+g.nx*(y+g.ny*z);if((i&4095)==0)operation_checkpoint(i,g.physical_cell_count(),"Compose material regions");
            const auto material=region_material(c,regions,double(x),double(y),double(z));
            p.vp_m_s[i]=material.vp_m_s;p.vs_m_s[i]=material.vs_m_s;p.density_kg_m3[i]=material.density_kg_m3;continue;}
        const double u=double(x)/(g.nx-1)-.5,v=double(y)/(g.ny-1)-.5,d=double(z)/(g.nz-1);
        double t=0;
        switch(c.preset){
        case 1:t=d>=c.interface_depth;break;
        case 2:t=u*u+v*v+(d-.5)*(d-.5)<c.radius*c.radius;break;
        case 3:t=d<.333?0:d<.667?.5:1;break;
        case 4:t=d>=c.interface_depth+c.dip*u;break;
        case 5:t=std::abs(d-c.interface_depth)<c.radius*.5;break;
        case 6:t=d>=c.interface_depth+c.dip*u+(u>0?.12:0);break;
        case 7:t=d;break;
        case 8:t=(u*u+v*v)/(c.radius*c.radius)+(d-.8)*(d-.8)/.25<1;break;
        }
        const auto i=x+g.nx*(y+g.ny*z);
        p.vp_m_s[i]=float(c.material.vp_m_s+t*(c.layer.vp_m_s-c.material.vp_m_s));
        p.vs_m_s[i]=float(c.material.vs_m_s+t*(c.layer.vs_m_s-c.material.vs_m_s));
        p.density_kg_m3[i]=float(c.material.density_kg_m3+t*(c.layer.density_kg_m3-c.material.density_kg_m3));
      }operation_checkpoint(z+1,g.nz,"Generate model");
    }
    operation_checkpoint(0,1,"Validate generated model");wave3d::require_valid_physical_model(p);
    operation_checkpoint(1,1,"Validate generated model");return m;
}
Model read_raw_materials(const Config& c,const std::array<std::filesystem::path,3>& paths,bool big_endian){
    operation_checkpoint(0,1,"Check raw model files");const auto g=grid(c);const auto cells=g.physical_cell_count();
    std::array<std::ifstream,3> inputs;
    for(int component=0;component<3;++component){
        require(!paths[component].empty()&&std::filesystem::file_size(paths[component])==std::uint64_t(cells)*4,"Raw model file size must equal NX * NY * NZ * 4 bytes");
        inputs[component].open(paths[component],std::ios::binary);require(bool(inputs[component]),"Cannot open raw material file");}
    Model m;m.physical.grid=g;m.free_top=c.free_top;
    std::vector<float>* fields[]{&m.physical.vp_m_s,&m.physical.vs_m_s,&m.physical.density_kg_m3};
    for(int component=0;component<3;++component){operation_checkpoint(component,3,"Allocate raw model");fields[component]->resize(cells);}
    std::vector<unsigned char> block(operation_block_bytes);
    for(int component=0;component<3;++component)for(std::size_t first=0;first<cells;){
        operation_checkpoint(std::size_t(component)*cells+first,3*cells,"Read raw model");
        const auto count=std::min(cells-first,block.size()/4);inputs[component].read(reinterpret_cast<char*>(block.data()),std::streamsize(count*4));
        require(bool(inputs[component]),"Truncated raw material file");
        for(std::size_t i=0;i<count;++i){const auto* b=block.data()+4*i;
            const std::uint32_t value=big_endian?(std::uint32_t(b[0])<<24|std::uint32_t(b[1])<<16|std::uint32_t(b[2])<<8|std::uint32_t(b[3])):decode_le(b);
            (*fields[component])[first+i]=scalar(value);}
        first+=count;}
    for(auto& input:inputs)require(input.peek()==std::char_traits<char>::eof(),"Raw material file changed size during import");
    operation_checkpoint(0,1,"Validate raw model");wave3d::require_valid_physical_model(m.physical);
    operation_checkpoint(1,1,"Validate raw model");return m;
}
double cfl_limit(const Model& m){return wave3d::elastic_cfl_dt_limit_s(m.physical.grid,
    *std::max_element(m.physical.vp_m_s.begin(),m.physical.vp_m_s.end()),.85);}
double resolved_time_step(const Config& c,double maximum_vp){
    if(!c.solver.duration_enabled){const auto limit=wave3d::elastic_cfl_dt_limit_s(grid(c),maximum_vp,.85);return c.automatic_dt?std::floor(std::min(limit,1.0/(20*c.frequency))*1e6)*1e-6:double(c.dt_ms)*.001;}
    {
        require(!c.automatic_dt||(std::isfinite(c.solver.cfl_safety)&&c.solver.cfl_safety>0&&c.solver.cfl_safety<1),"CFL safety must be between 0 and 1");
        return c.automatic_dt?wave3d::elastic_cfl_dt_limit_s(grid(c),maximum_vp,c.solver.cfl_safety):double(c.dt_ms)*.001;
    }
}
std::size_t resolved_step_count(const Config& c,double dt){
    if(!c.solver.duration_enabled)return std::size_t(std::max(1,c.steps));
    require(std::isfinite(c.solver.duration_s)&&c.solver.duration_s>0&&std::isfinite(dt)&&dt>0,"Target duration and time step must be finite and positive");
    const auto steps=std::ceil(c.solver.duration_s/dt);require(std::isfinite(steps)&&steps>=1&&steps<=1000000,"Target duration requires outside 1..1000000 steps");
    require(!c.output_sampling.target_samples,"Target duration cannot be combined with a legacy output sample target");return std::size_t(steps);
}
double time_step(const Config& c,const Model& m){return resolved_time_step(c,*std::max_element(m.physical.vp_m_s.begin(),m.physical.vp_m_s.end()));}
std::vector<wave3d::PhysicalPoint3D> receiver_positions(const Config& c){
    require(c.rx>0&&c.ry>0&&c.rx<=4096&&c.ry<=4096&&std::int64_t(c.rx)*c.ry<=4096,"Receiver count must be 1..4096");
    for(double value:c.receiver_origin) require(std::isfinite(value),"Non-finite receiver origin");
    if(c.receiver_line_end){
        require(c.ry==1,"An explicit receiver line must have one row");
        const auto end=*c.receiver_line_end;for(double v:end)require(std::isfinite(v),"Non-finite receiver line endpoint");
        const double length=std::hypot(end[0]-c.receiver_origin[0],end[1]-c.receiver_origin[1]);
        require(c.rx==1||(std::isfinite(length)&&length>0),"Multi-receiver line endpoints must be distinct with finite length");
        std::vector<wave3d::PhysicalPoint3D> p;p.reserve(c.rx);
        for(int i=0;i<c.rx;++i){const double t=c.rx==1?0:double(i)/(c.rx-1);
            p.push_back({i==0?c.receiver_origin[0]:i==c.rx-1?end[0]:(1-t)*c.receiver_origin[0]+t*end[0],
                         i==0?c.receiver_origin[1]:i==c.rx-1?end[1]:(1-t)*c.receiver_origin[1]+t*end[1],c.receiver_origin[2]});}
        return p;
    }
    for(double value:c.receiver_spacing) require(std::isfinite(value)&&value>0,"Receiver spacing must be positive");
    std::vector<wave3d::PhysicalPoint3D> p;
    for(int y=0;y<c.ry;++y)for(int x=0;x<c.rx;++x)p.push_back({c.receiver_origin[0]+x*c.receiver_spacing[0],c.receiver_origin[1]+y*c.receiver_spacing[1],c.receiver_origin[2]});return p;
}
std::size_t shot_count(const Config& c){
    require(c.shots>=1&&c.shots<=100&&c.shot_rows>=1&&c.shot_rows<=100&&
        c.shots*c.shot_rows<=100&&std::isfinite(c.shot_dx)&&std::isfinite(c.shot_dy),"Shot X/Y product must be 1..100 with finite increments");
    return std::size_t(c.shots)*std::size_t(c.shot_rows);
}
bool source_needs_local_material(const Config& c) noexcept {
    return c.source_kind == 0 && (c.mechanism == Tensile ||
        (c.mechanism == Mixed && c.tensile_angle_deg != 0));
}

SourceMaterial source_material_at(const wave3d::PhysicalModel& m,
                                  const wave3d::PhysicalPoint3D& point) {
    const auto cell = wave3d::physical_to_grid_coordinate(m.grid, point);
    // Coordinates are nonnegative. Halfway points choose the greater index.
    const wave3d::PhysicalGridIndex3D nearest{
        std::min(m.grid.nx-1, std::size_t(std::round(cell.x))),
        std::min(m.grid.ny-1, std::size_t(std::round(cell.y))),
        std::min(m.grid.nz-1, std::size_t(std::round(cell.z)))};
    const auto i = m.grid.physical_linear_index(nearest.x, nearest.y, nearest.z);
    const wave3d::ElasticMaterial material{
        m.vp_m_s.at(i), m.vs_m_s.at(i), m.density_kg_m3.at(i)};
    wave3d::require_valid_elastic_material(material);
    return {material, wave3d::physical_index_to_point(m.grid, nearest)};
}

void validate_source_mechanism(const Config& c) {
    require(c.mechanism>=Explosion&&c.mechanism<=FullMomentTensor,"Unknown moment tensor mechanism");
    require(std::isfinite(c.source_origin_time_s)&&c.source_origin_time_s>=0,
            "Source origin time must be finite and non-negative");
    if(c.mechanism==FullMomentTensor){
        const auto& a=c.source_moment_nm;
        wave3d::require_valid_moment_tensor({a[0],a[1],a[2],a[3],a[4],a[5]});
        return;
    }
    require(std::isfinite(c.moment)&&c.moment>0,"Moment scale must be finite and positive");
    if(c.mechanism==Explosion)return;
    require(std::isfinite(c.strike)&&c.strike>=0&&c.strike<360,"Strike must be in [0, 360) degrees");
    require(std::isfinite(c.source_dip)&&c.source_dip>=0&&c.source_dip<=90,"Dip must be in [0, 90] degrees");
    if(c.mechanism==Mixed)
        require(std::isfinite(c.tensile_angle_deg)&&c.tensile_angle_deg>=0&&c.tensile_angle_deg<=90,
                "Tensile angle must be in [0, 90] degrees");
    if(c.mechanism==DoubleCouple||(c.mechanism==Mixed&&c.tensile_angle_deg<90))
        require(std::isfinite(c.rake)&&c.rake>=-180&&c.rake<=180,"Rake must be in [-180, 180] degrees");
}

wave3d::SymmetricMomentTensor resolve_source_moment(const Config& c, const SourceMaterial* local) {
    validate_source_mechanism(c);
    if(c.mechanism==Explosion)return wave3d::isotropic_explosion(c.moment);
    if(c.mechanism==FullMomentTensor){
        const auto& a=c.source_moment_nm;return {a[0],a[1],a[2],a[3],a[4],a[5]};
    }
    if(!source_needs_local_material(c))
        return wave3d::double_couple_from_strike_dip_rake(c.moment,c.strike,c.source_dip,c.rake);

    require(local!=nullptr,"Tensile source requires the material model at the shot position");
    const auto moduli=wave3d::elastic_moduli(local->material);
    const double ratio=moduli.lambda_pa/moduli.shear_modulus_pa;
    constexpr double radians=3.14159265358979323846/180;
    const double strike=c.strike*radians,dip=c.source_dip*radians;
    // The fault normal in textbook NED is (-sin(dip)*sin(strike),
    // sin(dip)*cos(strike), -cos(dip)). Use its END components here.
    const double x=std::sin(dip)*std::cos(strike);
    const double y=-std::sin(dip)*std::sin(strike);
    const double z=-std::cos(dip);
    const bool pure=c.mechanism==Tensile||c.tensile_angle_deg==90;
    const double opening=c.moment*(pure?1:std::sin(c.tensile_angle_deg*radians));
    wave3d::SymmetricMomentTensor result{
        opening*(ratio+2*x*x),opening*(ratio+2*y*y),opening*(ratio+2*z*z),
        opening*2*x*y,opening*2*x*z,opening*2*y*z};
    if(!pure){
        const auto shear=wave3d::double_couple_from_strike_dip_rake(
            c.moment*std::cos(c.tensile_angle_deg*radians),c.strike,c.source_dip,c.rake);
        result.m_xx_nm+=shear.m_xx_nm;result.m_yy_nm+=shear.m_yy_nm;result.m_zz_nm+=shear.m_zz_nm;
        result.m_xy_nm+=shear.m_xy_nm;result.m_xz_nm+=shear.m_xz_nm;result.m_yz_nm+=shear.m_yz_nm;
    }
    wave3d::require_valid_moment_tensor(result);
    return result;
}

static wave3d::MomentTensorSource resolve_shot_source(const Config& c,const wave3d::Grid3D& g,
                                                      int shot,const wave3d::PhysicalModel* model){
    require(shot>=0&&std::size_t(shot)<shot_count(c),"Shot index outside the configured X/Y sequence");
    require(c.source_kind==0||c.source_kind==1,"Unknown physical source type");
    const wave3d::PhysicalPoint3D p{c.source[0]+(shot%c.shots)*c.shot_dx,c.source[1]+(shot/c.shots)*c.shot_dy,c.source[2]};
    if(c.source_kind==1){
        require(c.free_top&&p.z_m==0,"Surface traction requires a free top and explicit source Z=0");
        // Legacy record geometry slot only. Zero moment is never injected;
        // the actual physical source is carried by Record::surface_load.
        return {p,wave3d::physical_to_storage_coordinate(g,p),0,{}, {c.frequency,c.delay,1}};
    }
    require(!c.free_top||c.source[2]>=2.*g.dz_m,"Moment tensor source under a free surface requires depth >= 2 grid spacings; use surface traction for Z=0");
    std::optional<SourceMaterial> local;
    if(model&&source_needs_local_material(c))local=source_material_at(*model,p);
    return wave3d::prepare_moment_tensor_source(g,p,c.source_origin_time_s,
        resolve_source_moment(c,local?&*local:nullptr),{c.frequency,c.delay,1});
}
wave3d::MomentTensorSource source(const Config& c,const wave3d::Grid3D& g,int shot){
    return resolve_shot_source(c,g,shot,nullptr);
}
wave3d::MomentTensorSource source(const Config& c,const wave3d::PhysicalModel& m,int shot){
    return resolve_shot_source(c,m.grid,shot,&m);
}
wave3d::PreparedSurfaceTraction surface_load(const Config& c,const wave3d::Grid3D& g,int shot){
    require(c.source_kind==1,"Surface load requested for a moment tensor source");const auto geometry=source(c,g,shot);
    return wave3d::prepare_surface_traction(g,{geometry.physical_location,c.surface_width_x_m,c.surface_width_y_m,c.surface_pressure_pa,c.frequency,c.delay});
}
void validate(const Config& c,const Model& m){
    operation_checkpoint(0,6,"Validate model");
    const auto expected=grid(c);auto material_grid=m.physical.grid;material_grid.spatial_order=expected.spatial_order;material_grid.halo=expected.halo;
    require(wave3d::same_grid_geometry(expected,material_grid)&&c.free_top==m.free_top,"Model geometry differs from draft parameters; rebuild or reload model");
    operation_checkpoint(1,6,"Validate model");
    wave3d::require_valid_physical_model(m.physical);
    operation_checkpoint(2,6,"Validate model");
    require(c.steps>0&&c.steps<=1000000&&c.batch>=1&&c.batch<=256,"Steps must be 1..1000000; batch 1..256");
    (void)shot_count(c);
    for(int a=0;a<2;++a)require(std::isfinite(c.world_origin[a])&&std::isfinite(c.cmp_bin[a])&&c.cmp_bin[a]>0,"World XY origin and positive CMP widths must be finite");
    require(std::isfinite(c.frequency)&&c.frequency>0&&std::isfinite(c.delay)&&c.delay>=0,"Invalid source wavelet");
    const auto limit=wave3d::elastic_cfl_dt_limit_s(expected,*std::max_element(m.physical.vp_m_s.begin(),m.physical.vp_m_s.end()),c.solver.duration_enabled&&c.automatic_dt?c.solver.cfl_safety:.85);
    const auto dt=time_step(c,m);require(std::isfinite(dt)&&dt>0&&dt<=limit,"Time step exceeds selected-order CFL limit");
    const auto min_vs=*std::min_element(m.physical.vs_m_s.begin(),m.physical.vs_m_s.end());
    require(min_vs/(c.frequency*c.spacing)>=5,"Fewer than 5 shear-wave points per wavelength; refine grid or reduce frequency");
    require(c.frequency*dt<=.05,"Fewer than 20 time samples per period");
    operation_checkpoint(3,6,"Validate model");
    const auto positions=receiver_positions(c);
    const OutputSamplingClock clock(dt,c.output_sampling);
    const auto native_steps=c.output_sampling.target_samples?clock.required_raw_samples(c.output_sampling.target_samples):std::size_t(c.steps);
    require(native_steps<=std::size_t(c.steps),"Output target exceeds the explicit native step limit");
    require(std::uint64_t(positions.size())*native_steps*12<=512ull*1024*1024,"Receiver host history exceeds 512 MiB; shorten run or reduce receivers");
    // Preflight the exact native-file budget, including geometry/clock metadata,
    // before allocating either a solver session or the full host history.
    Record planned;planned.grid=expected;planned.spatial_order=c.spatial_order;planned.positions=positions;planned.source=resolve_shot_source(c,expected,0,&m.physical);
#ifdef WAVE3D_ENABLE_CUDA
    planned.propagation_precision=wave3d::cuda::CudaForwardSession::propagation_precision_id();
#endif
    planned.dt=dt;planned.first_time=dt;planned.samples=native_steps;
    if(c.source_kind==1)planned.surface_load=surface_load(c,expected,0).specification;
    planned.world_origin={c.world_origin[0],c.world_origin[1]};planned.cmp_bin={c.cmp_bin[0],c.cmp_bin[1]};
    planned.cmp_indices.resize(positions.size());
    operation_checkpoint(4,6,"Validate model");
    (void)native_record_storage_bytes(planned,c.output_sampling);
    if(c.sequence_output==2)(void)native_record_storage_bytes(planned,c.output_sampling,true);
    (void)wave3d::prepare_receiver_stencils(expected,wave3d::prepare_receiver_set(expected,positions));
    operation_checkpoint(5,6,"Validate model");
    for(std::size_t shot=0;shot<shot_count(c);++shot){
        operation_checkpoint(shot,shot_count(c),"Validate acquisition");
        const auto prepared=resolve_shot_source(c,expected,int(shot),&m.physical);
        if(c.source_kind==1)(void)surface_load(c,expected,int(shot));else (void)wave3d::prepare_moment_tensor_source_stencils(expected,prepared);
        for(const auto& receiver:positions){(void)cmp_indices(prepared.physical_location,receiver,{c.cmp_bin[0],c.cmp_bin[1]});
            require(std::isfinite(receiver.x_m+c.world_origin[0])&&std::isfinite(receiver.y_m+c.world_origin[1]),"World receiver coordinates overflow");}
        require(std::isfinite(prepared.physical_location.x_m+c.world_origin[0])&&std::isfinite(prepared.physical_location.y_m+c.world_origin[1]),"World source coordinates overflow");
        operation_checkpoint(shot+1,shot_count(c),"Validate acquisition");
    }
    operation_checkpoint(6,6,"Validate model");
}
Model read_s3dm(const std::filesystem::path& path,const GridLimits& limits,int spatial_order){
    operation_checkpoint(0,1,"Read S3DM header");
    std::ifstream in(path,std::ios::binary);require(bool(in),"Cannot open S3DM model");char magic[8]{};in.read(magic,8);
    require(std::memcmp(magic,"S3DMOD1",8)==0,"Invalid S3DM signature");const auto version=get_le(in);require(version==1||version==2,"Unsupported S3DM version");
    Config c;c.nx=int(get_le(in));c.ny=int(get_le(in));c.nz=int(get_le(in));c.pml=int(get_le(in));const auto boundary=get_le(in);
    require(boundary<=1,"S3DM reflecting-slip boundary requires a separately validated solver; this backend accepts CPML/free top");
    c.grid_limits=limits;c.spatial_order=spatial_order;c.free_top=boundary==1;c.spacing=scalar(get_le(in));const auto g=grid(c);
    require(std::filesystem::file_size(path)==36+12*g.physical_cell_count(),"S3DM length does not match dimensions");
    operation_checkpoint(1,1,"Read S3DM header");
    Model m;m.physical.grid=g;m.free_top=c.free_top;auto& p=m.physical;
    operation_checkpoint(0,3,"Allocate S3DM model");p.vp_m_s.resize(g.physical_cell_count());
    operation_checkpoint(1,3,"Allocate S3DM model");p.vs_m_s.resize(p.vp_m_s.size());
    operation_checkpoint(2,3,"Allocate S3DM model");p.density_kg_m3.resize(p.vp_m_s.size());operation_checkpoint(3,3,"Allocate S3DM model");
    constexpr std::size_t block_cells=operation_block_bytes/12;
    std::vector<unsigned char> block(std::min(block_cells,p.vp_m_s.size())*12);
    for(std::size_t first=0;first<p.vp_m_s.size();){operation_checkpoint(first,p.vp_m_s.size(),"Read S3DM payload");
        const auto count=std::min(block_cells,p.vp_m_s.size()-first);in.read(reinterpret_cast<char*>(block.data()),std::streamsize(count*12));require(bool(in),"Truncated S3DM");
        for(std::size_t i=0;i<count;++i){const auto* cell=block.data()+i*12;
            p.vp_m_s[first+i]=scalar(decode_le(cell));p.vs_m_s[first+i]=scalar(decode_le(cell+4));p.density_kg_m3[first+i]=scalar(decode_le(cell+8));}
        first+=count;operation_checkpoint(first,p.vp_m_s.size(),"Read S3DM payload");
    }
    operation_checkpoint(0,1,"Validate S3DM model");wave3d::require_valid_physical_model(p);
    operation_checkpoint(1,1,"Validate S3DM model");return m;
}
void write_s3dm(const std::filesystem::path& path,const Model& m){
    operation_checkpoint(0,1,"Validate S3DM model");
    wave3d::require_valid_physical_model(m.physical);const auto& g=m.physical.grid;
    operation_checkpoint(1,1,"Validate S3DM model");
    require(g.dx_m==g.dy_m&&g.dx_m==g.dz_m,"S3DM requires equal spacing on all axes");
    require(g.x_boundary.lower_absorbing==g.x_boundary.upper_absorbing&&g.y_boundary.lower_absorbing==g.x_boundary.lower_absorbing&&
        g.y_boundary.upper_absorbing==g.x_boundary.lower_absorbing&&g.z_boundary.upper_absorbing==g.x_boundary.lower_absorbing&&
        g.z_boundary.lower_absorbing==(m.free_top?0:g.x_boundary.lower_absorbing),"S3DM cannot represent asymmetric CPML widths");
    atomic_file(path,[&](std::ostream& out){out.write("S3DMOD1",8);put_le(out,1);put_le(out,std::uint32_t(g.nx));put_le(out,std::uint32_t(g.ny));put_le(out,std::uint32_t(g.nz));
        put_le(out,std::uint32_t(g.x_boundary.lower_absorbing));put_le(out,m.free_top?1:0);put_le(out,bits(g.dx_m));
        constexpr std::size_t block_cells=operation_block_bytes/12;const auto cells=g.physical_cell_count();
        std::vector<unsigned char> block(std::min(block_cells,cells)*12);
        for(std::size_t first=0;first<cells;){operation_checkpoint(first,cells,"Write S3DM payload");const auto count=std::min(block_cells,cells-first);
            for(std::size_t i=0;i<count;++i){auto* cell=block.data()+i*12;encode_le(cell,bits(m.physical.vp_m_s[first+i]));
                encode_le(cell+4,bits(m.physical.vs_m_s[first+i]));encode_le(cell+8,bits(m.physical.density_kg_m3[first+i]));}
            out.write(reinterpret_cast<const char*>(block.data()),std::streamsize(count*12));require(bool(out),"S3DM payload write failed");
            first+=count;operation_checkpoint(first,cells,"Write S3DM payload");}
    });
}

// A versioned, named text configuration is independent from the S3DM material payload.
#define CONFIG_FIELDS(X) X(nx) X(ny) X(nz) X(pml) X(steps) X(batch) X(spacing) X(dt_ms) X(free_top) X(automatic_dt) X(preset) X(interface_depth) X(radius) X(dip) X(moment) X(frequency) X(delay) X(mechanism) X(strike) X(source_dip) X(rake) X(rx) X(ry) X(shots) X(shot_dx)
void write_config(const std::filesystem::path& path,const Config& c,const std::string& model_path){
    operation_checkpoint(0,1,"Prepare configuration");
    (void)wave3d::spatial_radius(c.spatial_order);
    require(c.source_kind==0||c.source_kind==1,"Unknown physical source type");
    if(c.source_kind==1)(void)surface_load(c,grid(c),0);
    const bool new_receivers=bool(c.receiver_line_end);if(new_receivers)(void)receiver_positions(c);
    require(c.record_output.valid_interval(),"Record output interval must be 0 or 1..32767 microseconds");
    const bool new_clock=c.record_output.interval_us!=0;
    const bool new_mechanism=new_clock||c.mechanism>DoubleCouple||c.source_origin_time_s!=0||c.tensile_angle_deg!=45||
        c.source_moment_nm!=std::array<double,6>{};
    const bool new_solver=new_mechanism||c.solver!=SolverSettings{};
    const bool new_output=c.record_output!=RecordOutputSpec{}||new_solver;
    validate_grid_limits(c.grid_limits);const bool new_numerics=c.spatial_order!=12||new_receivers||new_output;const bool new_source=c.source_kind!=0||new_numerics;const bool recipe=c.custom_model||!c.regions.empty();
    if(recipe)validate_model_definition(c);
    const bool custom_limits=c.grid_limits!=GridLimits{}||recipe||new_source;
    const auto& sampling=c.output_sampling;
    const bool extended=custom_limits||sampling.mode!=OutputSamplingMode::Raw||sampling.stride!=1||sampling.interval_s!=0||sampling.target_samples!=0||
        c.shot_rows!=1||c.shot_dy!=10||c.world_origin[0]!=0||c.world_origin[1]!=0||c.cmp_bin[0]!=10||c.cmp_bin[1]!=10||c.sequence_output!=2;
#define COUNT_FIELD(name) +1
    constexpr std::size_t regular_fields=0 CONFIG_FIELDS(COUNT_FIELD);
#undef COUNT_FIELD
    const auto total=regular_fields+6+(extended?10:0)+(custom_limits?4:0)+((recipe||new_source)?2+c.regions.size():0)+(new_source?4:0)+(new_numerics?1:0)+(new_receivers?1:0)+(new_output?3:0)+(new_solver?2:0)+(new_mechanism?3:0)+std::size_t(new_clock);std::size_t completed=0;
    atomic_file(path,[&](std::ostream& out){operation_checkpoint(0,total,"Write configuration");
        out<<std::setprecision(17)<<"Wave3DConfig "<<(new_clock?11:new_mechanism?10:new_solver?9:new_output?8:new_receivers?7:new_numerics?6:new_source?5:recipe?4:custom_limits?3:extended?2:1)<<"\nmodel "<<std::quoted(model_path)<<'\n';
        if(new_mechanism){
            out<<"source_origin_time_s "<<c.source_origin_time_s<<"\ntensile_angle_deg "<<c.tensile_angle_deg<<"\nsource_moment_nm";
            for(const auto value:c.source_moment_nm)out<<' '<<value;
            out<<'\n';completed+=3;
        }
        if(new_solver){const auto& v=c.solver;const auto& r=v.partition;
            out<<"solver_settings "<<v.duration_enabled<<' '<<v.duration_s<<' '<<v.cfl_safety<<' '<<v.multiple<<' '<<std::quoted(v.device_id)<<'\n';
            out<<"partition_request "<<r.axis<<' '<<r.manual<<' '<<std::quoted(r.identity)<<' '<<r.devices.size();for(const auto& id:r.devices)out<<' '<<std::quoted(id);out<<' '<<r.cuts.size();for(auto cut:r.cuts)out<<' '<<cut;out<<'\n';completed+=2;}
        if(new_output){out<<"record_components_separate "<<c.record_output.separate_components<<"\nrecord_shots_separate "<<c.record_output.per_shot<<"\nrecord_output_directory "<<std::quoted(c.record_output.directory)<<'\n';completed+=3;}
        if(new_clock){out<<"record_interval_us "<<c.record_output.interval_us<<'\n';++completed;}
        if(new_receivers){out<<"receiver_line_end "<<(*c.receiver_line_end)[0]<<' '<<(*c.receiver_line_end)[1]<<'\n';++completed;}
        if(new_numerics){out<<"spatial_order "<<c.spatial_order<<'\n';++completed;}
        if(new_source){out<<"source_kind "<<c.source_kind<<"\nsurface_pressure_pa "<<c.surface_pressure_pa<<"\nsurface_width_x_m "<<c.surface_width_x_m<<"\nsurface_width_y_m "<<c.surface_width_y_m<<'\n';completed+=4;}
        operation_checkpoint(++completed,total,"Write configuration");
#define SAVE_FIELD(name) out<<#name<<' '<<c.name<<'\n';operation_checkpoint(++completed,total,"Write configuration");
        CONFIG_FIELDS(SAVE_FIELD)
#undef SAVE_FIELD
        out<<"material "<<c.material.vp_m_s<<' '<<c.material.vs_m_s<<' '<<c.material.density_kg_m3<<'\n';
        out<<"layer "<<c.layer.vp_m_s<<' '<<c.layer.vs_m_s<<' '<<c.layer.density_kg_m3<<'\n';
        out<<"source "<<c.source[0]<<' '<<c.source[1]<<' '<<c.source[2]<<'\n';
        out<<"receiver_origin "<<c.receiver_origin[0]<<' '<<c.receiver_origin[1]<<' '<<c.receiver_origin[2]<<'\n';
        out<<"receiver_spacing "<<c.receiver_spacing[0]<<' '<<c.receiver_spacing[1]<<'\n';
        completed+=5;operation_checkpoint(completed,total,"Write configuration");
        if(extended)out<<"coordinate_units metres\noutput_mode "<<int(sampling.mode)<<"\noutput_stride "<<sampling.stride
            <<"\noutput_interval_s "<<sampling.interval_s<<"\noutput_target_samples "<<sampling.target_samples
            <<"\nshot_rows "<<c.shot_rows<<"\nshot_dy "<<c.shot_dy<<"\nworld_origin "<<c.world_origin[0]<<' '<<c.world_origin[1]
            <<"\ncmp_bin "<<c.cmp_bin[0]<<' '<<c.cmp_bin[1]<<"\nsequence_output "<<c.sequence_output<<'\n';
        if(extended)completed+=10;
        if(custom_limits){const auto& limits=c.grid_limits;
            out<<"grid_min_axis "<<limits.minimum_axis[0]<<' '<<limits.minimum_axis[1]<<' '<<limits.minimum_axis[2]
                <<"\ngrid_max_axis "<<limits.maximum_axis[0]<<' '<<limits.maximum_axis[1]<<' '<<limits.maximum_axis[2]
                <<"\ngrid_min_points "<<limits.minimum_total<<"\ngrid_max_points "<<limits.maximum_total<<'\n';completed+=4;}
        if(recipe||new_source){out<<"custom_model "<<c.custom_model<<"\nregion_count "<<c.regions.size()<<'\n';
            for(std::size_t i=0;i<c.regions.size();++i){const auto& r=c.regions[i];
                out<<"region_"<<i<<' '<<std::quoted(r.name)<<' '<<int(r.shape)<<' '<<r.enabled<<' '<<r.gradient;
                for(double v:r.lower)out<<' '<<v;for(double v:r.upper)out<<' '<<v;
                out<<' '<<r.tilt[0]<<' '<<r.tilt[1]<<' '<<r.rotation_deg
                    <<' '<<r.top.vp_m_s<<' '<<r.top.vs_m_s<<' '<<r.top.density_kg_m3
                    <<' '<<r.bottom.vp_m_s<<' '<<r.bottom.vs_m_s<<' '<<r.bottom.density_kg_m3<<'\n';}
            completed+=2+c.regions.size();}
        operation_checkpoint(completed,total,"Write configuration");
    });
}
Config read_config(const std::filesystem::path& path,std::string& model_path){
    operation_checkpoint(0,0,"Read configuration");
    std::ifstream in(path);std::string tag,key;int version=0;in>>tag>>version;require(tag=="Wave3DConfig"&&(version>=1&&version<=11),"Invalid run configuration");
    Config c;std::map<std::string,bool> seen;std::string linked_model;std::size_t completed=0;
    const auto read_count=[&](std::size_t& destination){std::string token;in>>token;
        require(!token.empty()&&std::all_of(token.begin(),token.end(),[](unsigned char ch){return ch>='0'&&ch<='9';}),"Sampling counts must be unsigned decimal integers");
        const auto parsed=std::stoull(token);require(parsed<=std::numeric_limits<std::size_t>::max(),"Sampling count overflows size_t");destination=std::size_t(parsed);};
    while(in>>key){operation_checkpoint(completed,0,"Read configuration fields");require(!seen[key],"Duplicate configuration field");seen[key]=true;
        if(key=="model")in>>std::quoted(linked_model);
        else if(version>=10&&key=="source_origin_time_s")in>>c.source_origin_time_s;
        else if(version>=10&&key=="tensile_angle_deg")in>>c.tensile_angle_deg;
        else if(version>=10&&key=="source_moment_nm"){for(auto& value:c.source_moment_nm)in>>value;}
        else if(version>=9&&key=="solver_settings"){auto& v=c.solver;in>>v.duration_enabled>>v.duration_s>>v.cfl_safety>>v.multiple>>std::quoted(v.device_id);}
        else if(version>=9&&key=="partition_request"){auto& r=c.solver.partition;std::size_t n=0;in>>r.axis>>r.manual>>std::quoted(r.identity)>>n;require(n<=64,"Too many partition devices");r.devices.resize(n);for(auto& id:r.devices)in>>std::quoted(id);in>>n;require(n<=63,"Too many partition cuts");r.cuts.resize(n);for(auto& cut:r.cuts)in>>cut;}
        else if(version>=8&&key=="record_components_separate")in>>c.record_output.separate_components;
        else if(version>=8&&key=="record_shots_separate")in>>c.record_output.per_shot;
        else if(version>=8&&key=="record_output_directory")in>>std::quoted(c.record_output.directory);
        else if(version>=11&&key=="record_interval_us")in>>c.record_output.interval_us;
        else if(version>=7&&key=="receiver_line_end"){std::array<double,2> end{};in>>end[0]>>end[1];c.receiver_line_end=end;}
        else if(version>=6&&key=="spatial_order")in>>c.spatial_order;
        else if(version>=5&&key=="source_kind")in>>c.source_kind;
        else if(version>=5&&key=="surface_pressure_pa")in>>c.surface_pressure_pa;
        else if(version>=5&&key=="surface_width_x_m")in>>c.surface_width_x_m;
        else if(version>=5&&key=="surface_width_y_m")in>>c.surface_width_y_m;
#define READ_FIELD(name) else if(key==#name)in>>c.name;
        CONFIG_FIELDS(READ_FIELD)
#undef READ_FIELD
        else if(key=="material")in>>c.material.vp_m_s>>c.material.vs_m_s>>c.material.density_kg_m3;
        else if(key=="layer")in>>c.layer.vp_m_s>>c.layer.vs_m_s>>c.layer.density_kg_m3;
        else if(key=="source")in>>c.source[0]>>c.source[1]>>c.source[2];
        else if(key=="receiver_origin")in>>c.receiver_origin[0]>>c.receiver_origin[1]>>c.receiver_origin[2];
        else if(key=="receiver_spacing")in>>c.receiver_spacing[0]>>c.receiver_spacing[1];
        else if(version>=2&&key=="coordinate_units"){std::string units;in>>units;require(units=="metres","Unsupported configuration coordinate units");}
        else if(version>=2&&key=="output_mode"){int mode=-1;in>>mode;require(mode>=0&&mode<=2,"Invalid output sampling mode");c.output_sampling.mode=OutputSamplingMode(mode);}
        else if(version>=2&&key=="output_stride")read_count(c.output_sampling.stride);
        else if(version>=2&&key=="output_interval_s")in>>c.output_sampling.interval_s;
        else if(version>=2&&key=="output_target_samples")read_count(c.output_sampling.target_samples);
        else if(version>=2&&key=="shot_rows")in>>c.shot_rows;
        else if(version>=2&&key=="shot_dy")in>>c.shot_dy;
        else if(version>=2&&key=="world_origin")in>>c.world_origin[0]>>c.world_origin[1];
        else if(version>=2&&key=="cmp_bin")in>>c.cmp_bin[0]>>c.cmp_bin[1];
        else if(version>=2&&key=="sequence_output")in>>c.sequence_output;
        else if(version>=3&&key=="grid_min_axis")in>>c.grid_limits.minimum_axis[0]>>c.grid_limits.minimum_axis[1]>>c.grid_limits.minimum_axis[2];
        else if(version>=3&&key=="grid_max_axis")in>>c.grid_limits.maximum_axis[0]>>c.grid_limits.maximum_axis[1]>>c.grid_limits.maximum_axis[2];
        else if(version>=3&&key=="grid_min_points")in>>c.grid_limits.minimum_total;
        else if(version>=3&&key=="grid_max_points")in>>c.grid_limits.maximum_total;
        else if(version>=4&&key=="custom_model")in>>c.custom_model;
        else if(version>=4&&key=="region_count"){std::size_t count=0;read_count(count);require(count<=128,"At most 128 material regions are supported");c.regions.resize(count);}
        else if(version>=4&&key.rfind("region_",0)==0){
            require(seen["region_count"],"Region count must precede region entries");
            const auto token=key.substr(7);require(!token.empty()&&std::all_of(token.begin(),token.end(),[](char ch){return ch>='0'&&ch<='9';}),"Invalid region index");
            const auto index=std::stoull(token);require(index<c.regions.size()&&key=="region_"+std::to_string(index),"Invalid region index");
            auto& r=c.regions[std::size_t(index)];int shape=-1;in>>std::quoted(r.name)>>shape>>r.enabled>>r.gradient;
            require(shape>=0&&shape<=3,"Unknown material region shape");r.shape=RegionShape(shape);
            for(double& v:r.lower)in>>v;for(double& v:r.upper)in>>v;
            in>>r.tilt[0]>>r.tilt[1]>>r.rotation_deg>>r.top.vp_m_s>>r.top.vs_m_s>>r.top.density_kg_m3
                >>r.bottom.vp_m_s>>r.bottom.vs_m_s>>r.bottom.density_kg_m3;
        }
        else throw std::runtime_error("Unknown run configuration field: "+key);
        require(bool(in),"Invalid run configuration value");
        operation_checkpoint(++completed,0,"Read configuration fields");
    }
#define REQUIRE_FIELD(name) require(seen[#name],"Incomplete run configuration");
    CONFIG_FIELDS(REQUIRE_FIELD)
#undef REQUIRE_FIELD
    for(const auto* field:{"model","material","layer","source","receiver_origin","receiver_spacing"})require(seen[field],"Incomplete run configuration");
    if(version>=2)for(const auto* field:{"coordinate_units","output_mode","output_stride","output_interval_s","output_target_samples"})require(seen[field],"Incomplete output sampling configuration");
    const bool survey_fields=seen["shot_rows"]||seen["shot_dy"]||seen["world_origin"]||seen["cmp_bin"];
    if(survey_fields)for(const auto* field:{"shot_rows","shot_dy","world_origin","cmp_bin"})require(seen[field],"Incomplete survey configuration");
    if(version>=3)for(const auto* field:{"grid_min_axis","grid_max_axis","grid_min_points","grid_max_points"})require(seen[field],"Incomplete grid limit configuration");
    if(version>=4){require(seen["custom_model"]&&seen["region_count"],"Incomplete material composition");
        for(std::size_t i=0;i<c.regions.size();++i)require(seen["region_"+std::to_string(i)],"Incomplete material region entries");
        validate_model_definition(c);}
    if(version>=6)require(seen["spatial_order"],"Missing spatial order");
    if(version>=9)require(seen["solver_settings"]&&seen["partition_request"],"Incomplete solver settings");
    if(version>=10)for(const auto* field:{"source_origin_time_s","tensile_angle_deg","source_moment_nm"})
        require(seen[field],"Incomplete mechanism configuration");
    else require(c.mechanism==Explosion||c.mechanism==DoubleCouple,"Unsupported mechanism in legacy configuration");
    if(version==7)require(seen["receiver_line_end"],"Missing receiver line endpoint");
    if(c.receiver_line_end)(void)receiver_positions(c);
    if(version>=8)for(const auto* field:{"record_components_separate","record_shots_separate","record_output_directory"})require(seen[field],"Incomplete record output configuration");
    if(version>=11)require(seen["record_interval_us"]&&c.record_output.valid_interval(),"Invalid record output interval");
    if(version>=5){for(const auto* field:{"source_kind","surface_pressure_pa","surface_width_x_m","surface_width_y_m"})require(seen[field],"Incomplete physical source configuration");
        require(c.source_kind==0||c.source_kind==1,"Unknown physical source type");if(c.source_kind==1)(void)surface_load(c,grid(c),0);}
    require(c.output_sampling.stride>0&&std::isfinite(c.output_sampling.interval_s)&&c.output_sampling.interval_s>=0&&
        (c.output_sampling.mode!=OutputSamplingMode::Interval||c.output_sampling.interval_s>0),"Invalid output sampling description");
    require(c.sequence_output>=0&&c.sequence_output<=3,"Unknown sequence output mode");
    operation_checkpoint(0,1,"Validate configuration");(void)grid(c);operation_checkpoint(1,1,"Validate configuration");
    model_path=std::move(linked_model);return c;
}
#undef CONFIG_FIELDS
void write_vti(const std::filesystem::path& path,const Model& m,VtiEncoding encoding){
    operation_checkpoint(0,1,"Validate VTI model");
    wave3d::require_valid_physical_model(m.physical);operation_checkpoint(1,1,"Validate VTI model");
    if(encoding==VtiEncoding::Appended){
        atomic_file(path,[&](std::ostream& out){
            const char* names[]{"Vp","Vs","Density"};
            const std::vector<float>* values[]{&m.physical.vp_m_s,&m.physical.vs_m_s,&m.physical.density_kg_m3};
            const auto area=m.physical.grid.nx*m.physical.grid.ny;
            write_appended_vti(out,m.physical.grid,names,3,[&](int c,std::size_t z,std::vector<float>& plane){
                std::copy_n(values[c]->data()+z*area,area,plane.data());
            });
        });return;
    }
    atomic_file(path,[&](std::ostream& out){vti_header(out,m.physical.grid);
        const std::array<const char*,3> names{"Vp","Vs","Density"};
        const std::array<const std::vector<float>*,3> values{&m.physical.vp_m_s,&m.physical.vs_m_s,&m.physical.density_kg_m3};
        const auto cells=m.physical.grid.physical_cell_count(),area=m.physical.grid.nx*m.physical.grid.ny;
        for(int c=0;c<3;++c){out<<"<DataArray type=\"Float32\" Name=\""<<names[c]<<"\" format=\"ascii\">\n";
            for(std::size_t z=0;z<m.physical.grid.nz;++z){operation_checkpoint(std::size_t(c)*cells+z*area,3*cells,"Write VTI ASCII");
                for(std::size_t first=0;first<area;){const auto count=std::min(operation_block_bytes/sizeof(float),area-first);
                    for(std::size_t i=0;i<count;++i)out<<(*values[c])[z*area+first+i]<<' ';
                    first+=count;operation_checkpoint(std::size_t(c)*cells+z*area+first,3*cells,"Write VTI ASCII");}
            }out<<"\n</DataArray>\n";}vti_end(out);});
}
void write_wave_vti(const std::filesystem::path& path,const wave3d::Grid3D& g,const std::array<const std::vector<float>*,9>& values,
    double stress_time,double velocity_time,VtiEncoding encoding){
    operation_checkpoint(0,1,"Validate wavefield VTI");
    require(g.physical_origin_x()>0&&g.physical_origin_y()>0&&g.physical_origin_z()>0,"Collocation requires a lower halo");
    for(const auto* v:values)require(v&&v->size()==g.allocated_cell_count(),"Wavefield layout mismatch");
    operation_checkpoint(1,1,"Validate wavefield VTI");
    write_wave_vti(path,g,[&](int c,std::size_t z,std::vector<float>& plane){
        const int hx=c==0||c==6||c==7,hy=c==1||c==6||c==8,hz=c==2||c==7||c==8;
        for(std::size_t y=0;y<g.ny;++y)for(std::size_t x=0;x<g.nx;++x){double sum=0;
            for(int dz=0;dz<=hz;++dz)for(int dy=0;dy<=hy;++dy)for(int dx=0;dx<=hx;++dx)
                sum+=(*values[c])[g.linear_index(x+g.physical_origin_x()-dx,y+g.physical_origin_y()-dy,z+g.physical_origin_z()-dz)];
            plane[x+g.nx*y]=float(sum/((hx+1)*(hy+1)*(hz+1)));}
    },stress_time,velocity_time,encoding);
}
void write_wave_vti(const std::filesystem::path& path,const wave3d::Grid3D& g,const WavePlaneReader& read,double stress_time,double velocity_time,VtiEncoding encoding){
    operation_checkpoint(0,1,"Prepare wavefield VTI");
    if(encoding==VtiEncoding::Appended){
        atomic_file(path,[&](std::ostream& out){const char* names[]{"Vx","Vy","Vz","Sxx","Syy","Szz","Sxy","Sxz","Syz"};
            write_appended_vti(out,g,names,9,read,stress_time,velocity_time);
        });return;
    }
    atomic_file(path,[&](std::ostream& out){vti_header(out,g,stress_time,velocity_time);const char* names[]{"Vx","Vy","Vz","Sxx","Syy","Szz","Sxy","Sxz","Syz"};
        operation_checkpoint(0,1,"Allocate VTI plane");std::vector<float> plane(g.nx*g.ny);operation_checkpoint(1,1,"Allocate VTI plane");
        const auto cells=g.physical_cell_count(),area=g.nx*g.ny;
        for(int c=0;c<9;++c){out<<"<DataArray type=\"Float32\" Name=\""<<names[c]<<"\" format=\"ascii\">\n";
            for(std::size_t z=0;z<g.nz;++z){operation_checkpoint(std::size_t(c)*cells+z*area,9*cells,"Write VTI ASCII");read(c,z,plane);require(plane.size()==area,"Wavefield plane layout mismatch");
                for(std::size_t first=0;first<area;){const auto count=std::min(operation_block_bytes/sizeof(float),area-first);
                    for(std::size_t i=0;i<count;++i){const float value=plane[first+i];require(std::isfinite(value),"Non-finite wavefield sample");out<<value<<' ';}
                    first+=count;operation_checkpoint(std::size_t(c)*cells+z*area+first,9*cells,"Write VTI ASCII");}}
            out<<"\n</DataArray>\n";}vti_end(out);});
}
}
