#include "workbench/controller.hpp"
#include "workbench/configuration_presets.hpp"
#include "workbench/grid_capacity.hpp"
#include "workbench/parameter_workflow.hpp"
#include "workbench/native_record.hpp"
#include "workbench/segy_output_task.hpp"
#include "workbench/grid_memory_budget.hpp"
#include "workbench/slice_geometry.hpp"
#include "workbench/survey.hpp"
#include "volume_layout.hpp"
#include "wave3d/acquisition/moment_source_injector.hpp"
#include "wave3d/acquisition/receiver_sampler.hpp"
#ifdef WAVE3D_ENABLE_CUDA
#include "wave3d/cuda/cuda_error.hpp"
#endif
#ifdef WAVE3D_S3DM_REFERENCE_READER
#include "S3dmReader3D.h"
#endif
#include <fstream>
#include <iostream>
#include <cstring>
#include <sstream>
#include <chrono>
#include <iomanip>

namespace fs=std::filesystem;
using namespace workbench;
namespace {
void check(bool ok,const char* message){if(!ok)throw std::runtime_error(message);}
template<class F>void rejects(F f){bool threw=false;try{f();}catch(const std::exception&){threw=true;}check(threw,"Invalid input was accepted");}
std::vector<unsigned char> bytes(const fs::path& p){std::ifstream in(p,std::ios::binary);return {std::istreambuf_iterator<char>(in),{}};}
void output(const fs::path& p,const std::vector<unsigned char>& data){std::ofstream out(p,std::ios::binary);out.write(reinterpret_cast<const char*>(data.data()),data.size());check(bool(out),"Test output failed");}
unsigned le(const unsigned char* p){return unsigned(p[0])|(unsigned(p[1])<<8)|(unsigned(p[2])<<16)|(unsigned(p[3])<<24);}
unsigned be16(const unsigned char* p){return unsigned(p[0])*256+p[1];}
unsigned be32(const unsigned char* p){return(unsigned(p[0])<<24)|(unsigned(p[1])<<16)|(unsigned(p[2])<<8)|p[3];}
bool equal(const std::vector<float>& a,const std::vector<float>& b){return a.size()==b.size()&&std::memcmp(a.data(),b.data(),a.size()*sizeof(float))==0;}
Config small(){Config c;c.nx=32;c.ny=24;c.nz=32;c.pml=6;c.steps=521;c.batch=17;c.automatic_dt=false;
    c.source[0]=155;c.source[1]=115;c.source[2]=90;c.rx=8;c.receiver_origin[1]=115;c.receiver_spacing[0]=40;return c;}
void material_volume_checks(){
    using wave3d::VolumeLayout;using wave3d::material_volume_layout;using wave3d::sample_material_volume;
    const auto same_shape=[](VolumeLayout a,VolumeLayout b){return a.nx==b.nx&&a.ny==b.ny&&a.nz==b.nz;};
    for(const auto shape:{VolumeLayout{64,48,64},VolumeLayout{300,50,300},VolumeLayout{200,200,200}})
        check(same_shape(material_volume_layout(shape.nx,shape.ny,shape.nz),shape),"An in-budget material volume was unnecessarily reduced");
    check(material_volume_layout(64,48,64).bytes()==786432&&material_volume_layout(300,50,300).bytes()==18000000,
        "Small/reference material cache byte count");
    for(const auto source:{VolumeLayout{400,400,400},VolumeLayout{100000000,1,1},VolumeLayout{1,40000000,3},
                           VolumeLayout{2,1,100000000},VolumeLayout{std::numeric_limits<std::size_t>::max()/4,1,1}}){
        const auto target=material_volume_layout(source.nx,source.ny,source.nz);
        check(target.bytes()<=wave3d::material_volume_budget,"Material cache exceeded 64 MiB");
        check(target.nx<=source.nx&&target.ny<=source.ny&&target.nz<=source.nz&&
            target.nx>=std::min(std::size_t(2),source.nx)&&target.ny>=std::min(std::size_t(2),source.ny)&&
            target.nz>=std::min(std::size_t(2),source.nz),"Material layout lost endpoints or expanded a source axis");
    }
    const auto cubic=material_volume_layout(400,400,400);check(cubic.nx==cubic.ny&&cubic.ny==cubic.nz,"Material layout did not use common scaling");
    const auto tiny=material_volume_layout(20,12,9,35);check(tiny.bytes()<=35&&tiny.nx==2&&tiny.ny==2&&tiny.nz==2,"Non-multiple float32 byte budget");
    check(material_volume_layout(1,1,1,4).bytes()==4,"Singleton material layout");
    rejects([&]{(void)material_volume_layout(0,2,2);});rejects([&]{(void)material_volume_layout(2,0,2);});
    rejects([&]{(void)material_volume_layout(2,2,0);});rejects([&]{(void)material_volume_layout(2,2,2,0);});
    rejects([&]{(void)material_volume_layout(20,12,9,31);});rejects([&]{(void)material_volume_layout(1,1,1,3);});
    rejects([&]{(void)VolumeLayout{std::numeric_limits<std::size_t>::max(),2,1}.cells();});
    rejects([&]{(void)VolumeLayout{std::numeric_limits<std::size_t>::max(),1,1}.bytes();});
    rejects([&]{(void)material_volume_layout(std::numeric_limits<std::size_t>::max(),1,1);});

    const VolumeLayout source{5,4,3},target{4,3,2};std::vector<float> values(source.cells());
    for(std::size_t z=0;z<source.nz;++z)for(std::size_t y=0;y<source.ny;++y)for(std::size_t x=0;x<source.nx;++x)
        values[x+source.nx*(y+source.ny*z)]=float(1.25+2*double(x)-3*double(y)+.5*double(z));
    const auto before=values;
    for(std::size_t z=0;z<target.nz;++z)for(std::size_t y=0;y<target.ny;++y)for(std::size_t x=0;x<target.nx;++x){
        const double sx=double(x)*(source.nx-1)/(target.nx-1),sy=double(y)*(source.ny-1)/(target.ny-1),sz=double(z)*(source.nz-1)/(target.nz-1);
        const float expected=float(1.25+2*sx-3*sy+.5*sz),actual=sample_material_volume(values.data(),source,x,y,z,target);
        check(std::abs(actual-expected)<=4*std::numeric_limits<float>::epsilon()*std::max(1.f,std::abs(expected)),"Endpoint-aligned trilinear linear field");
        if((x==0||x==target.nx-1)&&(y==0||y==target.ny-1)&&(z==0||z==target.nz-1)){
            const auto source_value=values[std::size_t(sx)+source.nx*(std::size_t(sy)+source.ny*std::size_t(sz))];
            check(std::memcmp(&actual,&source_value,sizeof(float))==0,"Material resampling changed an endpoint");}
    }
    check(equal(values,before),"Material resampling modified source values");
    check(sample_material_volume(values.data(),source,0,0,0,{1,1,1})==values.front(),"Singleton target did not select source index zero");
    std::vector<float> constant(source.cells(),37.125f);
    for(std::size_t z=0;z<target.nz;++z)for(std::size_t y=0;y<target.ny;++y)for(std::size_t x=0;x<target.nx;++x)
        check(sample_material_volume(constant.data(),source,x,y,z,target)==37.125f,"Material resampling changed a constant field");
    const float thin_values[]{1,3,5,7};
    check(sample_material_volume(thin_values,{1,4,1},1,1,1,{2,3,2})==4&&
        sample_material_volume(thin_values,{1,4,1},1,2,1,{2,3,2})==7,"Singleton source axis interpolation");
    const std::uint32_t patterns[]{0x80000000u,0x3f800001u,0x00000001u,0x7f7fffffu,0xff7fffffu,0x00800001u};
    for(std::size_t i=0;i<std::size(patterns);++i)std::memcpy(&values[i],&patterns[i],sizeof(float));
    for(std::size_t z=0;z<source.nz;++z)for(std::size_t y=0;y<source.ny;++y)for(std::size_t x=0;x<source.nx;++x){
        const auto actual=sample_material_volume(values.data(),source,x,y,z,source);const auto& expected=values[x+source.nx*(y+source.ny*z)];
        check(std::memcmp(&actual,&expected,sizeof(float))==0,"Native material cache sample changed float bits");}
    rejects([&]{(void)sample_material_volume(nullptr,source,0,0,0,target);});
    rejects([&]{(void)sample_material_volume(values.data(),{0,4,3},0,0,0,target);});
    rejects([&]{(void)sample_material_volume(values.data(),source,0,0,0,{4,0,2});});
    rejects([&]{(void)sample_material_volume(values.data(),source,target.nx,0,0,target);});
    rejects([&]{(void)sample_material_volume(values.data(),source,0,target.ny,0,target);});
    rejects([&]{(void)sample_material_volume(values.data(),source,0,0,target.nz,target);});
    std::cout<<"PASS bounded material volume layouts, thin axes, endpoint interpolation and native float bits\n";
}
void slice_geometry_checks(){
    for(int n:{12,24,32,48,50,64,200,300})for(int k=0;k<n;++k)
        check(slice_layer(slice_fraction(k,n),n)==k,"Slice layer was changed by float index conversion");
    Config c=small();for(bool free_top:{false,true}){c.free_top=free_top;const auto g=grid(c);
        for(int axis=0;axis<3;++axis){const auto s=slice_geometry(g,axis);
            check(s.normal==(axis==0?2:axis==1?1:0)&&s.horizontal==(axis==2?1:0)&&s.vertical==(axis==0?1:2),"Slice axes/linking mismatch");
            check(s.lower[0]==-6&&s.lower[1]==-6&&s.lower[2]==(free_top?0:-6),"CPML overlay included halo or a nonexistent free-top layer");
            check(s.upper[0]==37&&s.upper[1]==29&&s.upper[2]==37,"CPML upper extents mismatch");}}
    check(intersects_slice(31.5,32)&&!intersects_slice(31.5,31)&&intersects_slice(12.25,12),"Fractional marker slice membership mismatch");
    check(!intersects_slice(std::numeric_limits<double>::quiet_NaN(),0),"Nonfinite marker reached slice");
    std::cout<<"PASS integer slice selection, fractional marker membership and actual CPML extents\n";
}
bool same_geometry_bits(const Config& a,const Config& b){
    return std::memcmp(a.source,b.source,sizeof(a.source))==0&&
        std::memcmp(a.receiver_origin,b.receiver_origin,sizeof(a.receiver_origin))==0&&
        std::memcmp(a.receiver_spacing,b.receiver_spacing,sizeof(a.receiver_spacing))==0&&
        std::memcmp(&a.shot_dx,&b.shot_dx,sizeof(a.shot_dx))==0;
}
void same_stencil(const wave3d::TrilinearStencil& a,const wave3d::TrilinearStencil& b){
    check(a.lattice==b.lattice&&a.nodes.size()==b.nodes.size(),"Changed stencil lattice or count");
    for(std::size_t i=0;i<a.nodes.size();++i)check(a.nodes[i].linear_index==b.nodes[i].linear_index&&
        std::memcmp(&a.nodes[i].weight,&b.nodes[i].weight,sizeof(double))==0,"Changed interpolation node or weight");
}
void coordinate_config(const fs::path& dir){
    check(grid_index(315,10)==31.5&&grid_index(12.5,10)==1.25,"Fractional grid index was rounded");
    for(double spacing:{0.0,-1.0,std::numeric_limits<double>::infinity(),std::numeric_limits<double>::quiet_NaN()})
        rejects([&]{(void)grid_index(315,spacing);});
    rejects([&]{(void)grid_index(std::numeric_limits<double>::max(),std::numeric_limits<double>::min());});
    Config original=small();original.source[0]=155.12345678901235;original.source[1]=115.98765432109876;
    original.source[2]=90.12345678901234;original.receiver_origin[0]=10.123456789012345;
    original.receiver_origin[1]=115.12345678901234;original.receiver_origin[2]=10.987654321098765;
    original.receiver_spacing[0]=37.123456789012345;original.receiver_spacing[1]=10.123456789012345;
    original.shots=3;original.shot_dx=1.2345678901234567;
    auto unchanged=original;set_spacing_preserving_indices(unchanged,original.spacing);
    check(same_geometry_bits(unchanged,original),"Unchanged spacing rewrote physical geometry");
    auto doubled=original;set_spacing_preserving_indices(doubled,20);
    for(int axis=0;axis<3;++axis){
        check(doubled.source[axis]==original.source[axis]*2&&doubled.receiver_origin[axis]==original.receiver_origin[axis]*2,
            "Source/receiver grid index changed with spacing");
    }
    for(int axis=0;axis<2;++axis)check(doubled.receiver_spacing[axis]==original.receiver_spacing[axis]*2,"Receiver interval index changed with spacing");
    check(doubled.spacing==20&&doubled.shot_dx==original.shot_dx*2,"Shot interval index changed with spacing");
    auto fractional_spacing=original;set_spacing_preserving_indices(fractional_spacing,3.25f);
    const auto same_index=[&](double old_value,double new_value){
        const double expected=grid_index(old_value,original.spacing),actual=grid_index(new_value,fractional_spacing.spacing);
        check(std::abs(expected-actual)<=8*std::numeric_limits<double>::epsilon()*std::max(1.0,std::abs(expected)),"Fractional spacing changed grid index");
    };
    for(int axis=0;axis<3;++axis){same_index(original.source[axis],fractional_spacing.source[axis]);same_index(original.receiver_origin[axis],fractional_spacing.receiver_origin[axis]);}
    for(int axis=0;axis<2;++axis)same_index(original.receiver_spacing[axis],fractional_spacing.receiver_spacing[axis]);
    same_index(original.shot_dx,fractional_spacing.shot_dx);
    for(float spacing:{0.f,-1.f,std::numeric_limits<float>::infinity(),std::numeric_limits<float>::quiet_NaN()}){
        auto candidate=original;rejects([&]{set_spacing_preserving_indices(candidate,spacing);});
        check(candidate.spacing==original.spacing&&same_geometry_bits(candidate,original),"Invalid spacing partly changed configuration");
    }
    auto overflow=original;overflow.shot_dx=std::numeric_limits<double>::max();const auto before=overflow;
    rejects([&]{set_spacing_preserving_indices(overflow,std::numeric_limits<float>::max());});
    check(overflow.spacing==before.spacing&&same_geometry_bits(overflow,before),"Late coordinate overflow partly changed configuration");
    auto underflow=original;underflow.shot_dx=std::numeric_limits<double>::min();const auto underflow_before=underflow;
    rejects([&]{set_spacing_preserving_indices(underflow,std::numeric_limits<float>::min());});
    check(underflow.spacing==underflow_before.spacing&&same_geometry_bits(underflow,underflow_before),"Late coordinate underflow partly changed configuration");
    auto invalid_current=original;invalid_current.spacing=0;
    rejects([&]{set_spacing_preserving_indices(invalid_current,20);});
    check(invalid_current.spacing==0&&same_geometry_bits(invalid_current,original),"Invalid current spacing partly changed configuration");

    write_config(dir/"fractional_v1.w3d",original,"model.s3dm");std::string link;
    const auto loaded=read_config(dir/"fractional_v1.w3d",link);
    check(link=="model.s3dm"&&same_geometry_bits(loaded,original)&&loaded.grid_limits==GridLimits{},"Version-1 geometry/default grid limits changed");
    write_config(dir/"fractional_v1_copy.w3d",loaded,link);
    check(bytes(dir/"fractional_v1.w3d")==bytes(dir/"fractional_v1_copy.w3d"),"Unedited version-1 save changed file or coordinate semantics");
    const auto reloaded=read_config(dir/"fractional_v1_copy.w3d",link);
    check(same_geometry_bits(reloaded,original),"Version-1 save/reload changed physical geometry");
    const auto g=grid(original);
    const auto a=wave3d::prepare_receiver_stencils(g,wave3d::prepare_receiver_set(g,receiver_positions(original)));
    const auto b=wave3d::prepare_receiver_stencils(g,wave3d::prepare_receiver_set(g,receiver_positions(reloaded)));
    for(std::size_t i=0;i<a.receivers.size();++i){same_stencil(a.receivers[i].vx,b.receivers[i].vx);same_stencil(a.receivers[i].vy,b.receivers[i].vy);same_stencil(a.receivers[i].vz,b.receivers[i].vz);}
    for(int shot=0;shot<original.shots;++shot){
        const auto sa=wave3d::prepare_moment_tensor_source_stencils(g,source(original,g,shot));
        const auto sb=wave3d::prepare_moment_tensor_source_stencils(g,source(reloaded,g,shot));
        same_stencil(sa.sxx,sb.sxx);same_stencil(sa.syy,sb.syy);same_stencil(sa.szz,sb.szz);
        same_stencil(sa.sxy,sb.sxy);same_stencil(sa.sxz,sb.sxz);same_stencil(sa.syz,sb.syz);
    }
    std::cout<<"PASS fractional indices, transactional spacing and bit-preserving version-1 geometry/stencils\n";
}
void scale_presets(){
    for(bool reference:{false,true})for(bool free_top:{false,true})for(int shots:{1,100}){
        auto c=small();c.spacing=12.5f;c.free_top=free_top;c.shots=shots;c.shot_dx=shots==1?17.125:-100000;
        c.frequency=17.25;c.delay=.123456789;c.moment=3.5e10;c.material={3100,1600,2300};c.layer={4300,2400,2600};
        const auto before=c;apply_scale_preset(c,reference);
        check(c.nx==(reference?300:64)&&c.ny==(reference?50:48)&&c.nz==(reference?300:64)&&
            c.rx==(reference?100:16)&&c.ry==(reference?5:1),"Scale preset dimensions or receiver count");
        check(c.spacing==before.spacing&&c.pml==before.pml&&c.steps==before.steps&&c.batch==before.batch&&
            c.dt_ms==before.dt_ms&&c.automatic_dt==before.automatic_dt&&c.free_top==before.free_top&&
            c.frequency==before.frequency&&c.delay==before.delay&&c.moment==before.moment&&c.shots==before.shots&&
            c.preset==before.preset&&c.interface_depth==before.interface_depth&&c.radius==before.radius&&c.dip==before.dip&&
            c.mechanism==before.mechanism&&c.strike==before.strike&&c.source_dip==before.source_dip&&c.rake==before.rake&&
            c.material.vp_m_s==before.material.vp_m_s&&c.material.vs_m_s==before.material.vs_m_s&&c.material.density_kg_m3==before.material.density_kg_m3&&
            c.layer.vp_m_s==before.layer.vp_m_s&&c.layer.vs_m_s==before.layer.vs_m_s&&c.layer.density_kg_m3==before.layer.density_kg_m3,
            "Scale preset changed material, wavelet, timing or boundary settings");
        const auto g=grid(c);const auto positions=receiver_positions(c);
        check(positions.size()==std::size_t(reference?500:16),"Scale preset receiver layout count");
        const auto prepared=wave3d::prepare_receiver_stencils(g,wave3d::prepare_receiver_set(g,positions));
        check(prepared.receivers.size()==positions.size(),"Scale preset receiver stencils");
        for(const auto& point:positions)check(point.x_m>=0&&point.x_m<=(c.nx-1)*double(c.spacing)&&
            point.y_m>=0&&point.y_m<=(c.ny-1)*double(c.spacing)&&point.z_m>=0&&point.z_m<=(c.nz-1)*double(c.spacing),
            "Scale preset receiver outside physical model");
        for(int shot=0;shot<c.shots;++shot){const auto prepared_source=wave3d::prepare_moment_tensor_source_stencils(g,source(c,g,shot));
            const auto& point=prepared_source.source.physical_location;
            check(point.x_m>=0&&point.x_m<=(c.nx-1)*double(c.spacing)&&point.y_m>=0&&point.y_m<=(c.ny-1)*double(c.spacing)&&
                point.z_m>=0&&point.z_m<=(c.nz-1)*double(c.spacing),"Scale preset shot outside physical model");
        }
    }
    std::cout<<"PASS small/reference scale presets, frozen physics and receiver/source boundary stencils\n";
}
void model_io(const fs::path& dir){
    const auto c=small();const auto m=generate(c);validate(c,m);const auto path=dir/fs::u8path("三维模型.s3dm");write_s3dm(path,m);
    auto data=bytes(path);check(data.size()==36+12*m.physical.grid.physical_cell_count(),"S3DM byte count");
    check(std::memcmp(data.data(),"S3DMOD1",8)==0&&le(data.data()+8)==1&&le(data.data()+12)==32&&le(data.data()+28)==1,"S3DM independent header");
    const auto restored=read_s3dm(path);check(equal(m.physical.vp_m_s,restored.physical.vp_m_s)&&equal(m.physical.vs_m_s,restored.physical.vs_m_s)&&equal(m.physical.density_kg_m3,restored.physical.density_kg_m3),"S3DM float bit preservation");
#ifdef WAVE3D_S3DM_REFERENCE_READER
    Seis3D::S3dmReader3D reader(path);check(reader.header3D().cellCount3D==m.physical.grid.physical_cell_count(),"V2 header reader");
    for(unsigned z=0;z<unsigned(c.nz);++z)for(unsigned y=0;y<unsigned(c.ny);++y)for(unsigned x=0;x<unsigned(c.nx);++x){const auto v=reader.readVoxel3D(x,y,z);const auto i=m.physical.grid.physical_linear_index(x,y,z);check(v[0]==m.physical.vp_m_s[i]&&v[1]==m.physical.vs_m_s[i]&&v[2]==m.physical.density_kg_m3[i],"V2 independent payload reader");}
#endif
    rejects([&]{write_s3dm(path,m);});check(bytes(path)==data,"Existing S3DM was modified");
    const auto modified=dir/"modified.s3dm";data[8]=2;output(modified,data);check(read_s3dm(modified).free_top,"S3DM v2 free top");
    data[28]=0;output(modified,data);check(!read_s3dm(modified).free_top,"S3DM v2 six-face CPML");
    data[28]=2;output(modified,data);rejects([&]{read_s3dm(modified);});
    data=bytes(path);data.pop_back();output(modified,data);rejects([&]{read_s3dm(modified);});
    data=bytes(path);data[40]=data[41]=data[42]=data[43]=0;output(modified,data);rejects([&]{read_s3dm(modified);});
    write_config(dir/"run.w3d",c,path.filename().u8string());std::string link;const auto run=read_config(dir/"run.w3d",link);
    check(link==path.filename().u8string()&&run.steps==521&&run.source[1]==115&&run.material.vp_m_s==c.material.vp_m_s,"Configuration round trip");
    auto conf=bytes(dir/"run.w3d");conf.insert(conf.end(),{'n','x',' ','1','2','\n'});output(dir/"bad.w3d",conf);rejects([&]{read_config(dir/"bad.w3d",link);});
    Config unstable=c;unstable.dt_ms=100;rejects([&]{validate(unstable,m);});unstable=c;unstable.source[0]=-50;rejects([&]{validate(unstable,m);});
    write_vti(dir/"model.vti",m);const auto vti=bytes(dir/"model.vti");check(std::string(vti.begin(),vti.end()).find("Name=\"Density\"")!=std::string::npos,"Material VTI arrays");
    std::cout<<"PASS S3DM, version/boundary rejection, configuration and physical validation\n";
}
void record_io(const fs::path& dir){
    Record r;r.dt=.00025;r.samples=19;r.positions={{10.125,22.5,30},{-2,41.25,12.75}};r.source.physical_location={3.125,4.5,5.75};
    for(int c=0;c<3;++c){r.values[c].resize(r.samples*r.positions.size());for(std::size_t i=0;i<r.values[c].size();++i)r.values[c][i]=float((int(i)-17)*(c+1))*.03125f;}
    write_segy(dir/"record",r);const char* names[]{"Vx","Vy","Vz"};
    for(int c=0;c<3;++c){const auto file=dir/(std::string("record_")+names[c]+".sgy");const auto data=bytes(file);check(data.size()==3600+2*(240+4*19),"SEG-Y exact length");
        check(be16(data.data()+3216)==250&&be16(data.data()+3220)==19&&be16(data.data()+3224)==5&&be16(data.data()+3500)==0x100,"SEG-Y independent binary header");
        const auto coordinate_scalar=std::int16_t(be16(data.data()+3600+70));
        const double coordinate_factor=coordinate_scalar<0?1.0/-double(coordinate_scalar):coordinate_scalar>0?coordinate_scalar:1;
        check(std::int32_t(be32(data.data()+3600+80))*coordinate_factor==10.125&&std::int16_t(be16(data.data()+3600+108))==2500&&std::int16_t(be16(data.data()+3600+214))==-10000,"SEG-Y independent geometry/time scalar");
        const auto imported=read_segy(file);check(imported.component_mask==(1u<<c)&&equal(imported.values[c],r.values[c]),"SEG-Y sample bits");
        check(std::abs(imported.first_time-r.dt)<1e-12&&imported.positions[0].x_m==10.125&&imported.positions[1].z_m==12.75,"SEG-Y coordinates and first sample");
        for(int other=0;other<3;++other)if(other!=c)check(imported.values[other].empty(),"Unused imported components allocated");
        write_segy(dir/(std::string("copy_")+names[c]),imported);
    }
    const auto before=bytes(dir/"record_Vx.sgy");rejects([&]{write_segy(dir/"record",r);});check(before==bytes(dir/"record_Vx.sgy"),"Existing SEG-Y changed");
    {std::ofstream existing(dir/"rollback_Vy.sgy");existing<<"preserve";}rejects([&]{write_segy(dir/"rollback",r);});check(!fs::exists(dir/"rollback_Vx.sgy")&&fs::file_size(dir/"rollback_Vy.sgy")==8,"Multi-component rollback");
    r.first_time=-.00125;write_segy(dir/"negative_delay",r);check(read_segy(dir/"negative_delay_Vz.sgy").first_time==r.first_time,"Negative first sample time");
    r.dt=.0002505;rejects([&]{write_segy(dir/"fractional_dt",r);});r.dt=.00025;r.samples=32768;rejects([&]{write_segy(dir/"too_long",r);});
    std::cout<<"PASS SEG-Y sample bits, geometry, time origins, single-component budget and rollback\n";
}
void acquisition_config(const fs::path& dir){
    auto c=small();c.shots=2;c.shot_rows=2;c.shot_dx=17.5;c.shot_dy=12.5;
    c.world_origin[0]=500000.125;c.world_origin[1]=4000000.25;c.cmp_bin[0]=25;c.cmp_bin[1]=20;
    c.output_sampling={OutputSamplingMode::StepStride,3,0,71};
    const auto g=grid(c);const auto m=generate(c);validate(c,m);check(shot_count(c)==4,"X/Y shot product");
    for(int flat=0;flat<4;++flat){const auto point=source(c,g,flat).physical_location;
        check(point.x_m==c.source[0]+(flat%2)*17.5&&point.y_m==c.source[1]+(flat/2)*12.5,"Shot order must be X-fastest");}
    check(cmp_indices({10,20,0},{30,60,0},{20,20})==std::array<std::int32_t,2>{3,2},"CMP half-open boundary/inline-crossline order");
    const double below=std::nextafter(20.0,0.0);
    check(cmp_indices({below,below,0},{below,below,0},{20,20})==std::array<std::int32_t,2>{1,1},"CMP immediately below boundary");
    check(cmp_indices({-1,-1,0},{-1,-1,0},{20,20})==std::array<std::int32_t,2>{0,0},"CMP signed bin boundary");
    Record record;record.world_origin={c.world_origin[0],c.world_origin[1]};const auto world=world_point(record,{10.125,20.25,30.5});
    check(world.x_m==500010.25&&world.y_m==4000020.5&&world.z_m==30.5,"World origin must only translate XY metadata");
    write_config(dir/"survey_v2.w3d",c,"");std::string linked;const auto restored=read_config(dir/"survey_v2.w3d",linked);
    check(restored.shot_rows==2&&restored.shot_dy==12.5&&restored.world_origin[0]==c.world_origin[0]&&
        restored.world_origin[1]==c.world_origin[1]&&restored.cmp_bin[0]==25&&restored.output_sampling.target_samples==71&&restored.output_sampling.stride==3,"Version 2 sampling/survey round trip");
    auto invalid=c;invalid.shot_rows=100;rejects([&]{validate(invalid,generate(invalid));});
    invalid=c;invalid.cmp_bin[0]=0;rejects([&]{validate(invalid,generate(invalid));});
    invalid=c;invalid.output_sampling.target_samples=1000;rejects([&]{validate(invalid,generate(invalid));});
    std::cout<<"PASS v2 sampling/survey configuration, XY shot order, world metadata and CMP boundaries\n";
}
void fixed_record_output_checks(const fs::path& dir){
    auto config=small();
    auto& spec=config.record_output;
    spec.interval_us=1000;spec.directory=dir.u8string();spec.separate_components=true;
    const auto saved=dir/"fixed_record_clock.w3d";
    write_config(saved,config,"");
    std::string path;
    check(same_configuration(config,read_config(saved,path)),"Fixed output clock was lost from run config");
    Record record;record.positions={{10,20,30}};record.source.physical_location={10,20,50};
    record.dt=.000872585103126710;record.first_time=record.dt;record.samples=5;record.source_complete=true;
    for(int c=0;c<3;++c)for(std::size_t i=0;i<record.samples;++i)
        record.values[c].push_back(float(c*10+(i+1)*record.dt*1000));
    rejects([&]{SegyOutputTask::preflight(record);});
    SegyOutputTask::preflight(record,7,false,spec);
    auto short_record=record;short_record.samples=1;
    rejects([&]{SegyOutputTask::preflight(short_record,7,false,spec);});
    auto invalid=spec;invalid.interval_us=32768;
    rejects([&]{SegyOutputTask::preflight(record,7,false,invalid);});
    auto too_many=record;too_many.samples=40000;
    rejects([&]{SegyOutputTask::preflight(too_many,7,false,spec);});
    SegyOutputTask output;output.begin(spec,{1});output.append(record);check(output.complete(),"Fixed SEG-Y task did not finish");
    constexpr const char* names[]{"vx","vy","vz"};
    for(int c=0;c<3;++c){
        const auto file=output.directory()/(std::string("shot_000001_")+names[c]+".sgy");
        const auto binary=bytes(file);
        check(binary.size()==3600+240+16&&be16(binary.data()+3216)==1000&&be16(binary.data()+3220)==4&&
              be16(binary.data()+3600+116)==1000&&be16(binary.data()+3600+114)==4,
              "Fixed sampling header or trace size did not match the output clock");
        const auto exported=read_segy(file);
        check(exported.dt==.001&&record_first_time(exported)==.001&&exported.samples==4,
              "Fixed clock first sample, interval or count was not encoded");
        for(std::size_t i=0;i<4;++i)
            check(std::abs(record_sample(exported,c,0,i)-float(c*10+i+1))<2e-6f,"SEG-Y samples were not interpolated at file times");
    }
    record.dt=.00025;record.first_time=record.dt;spec.interval_us=0;
    SegyOutputTask raw;raw.begin(spec,{1});raw.append(record);
    const auto native=read_segy(raw.directory()/"shot_000001_vz.sgy");
    check(native.dt==record.dt&&native.first_time==record.dt&&equal(native.values[2],record.values[2]),
        "Native SEG-Y mode changed its clock or sample bits");
    std::cout<<"PASS fixed SEG-Y clock: configuration, preflight, 3C header/data, interpolation, bounds and native bit preservation\n";
}
#ifdef WAVE3D_ENABLE_CUDA
void fixed_record_output_session(const fs::path& dir){
    auto c=small();c.automatic_dt=true;c.solver.duration_enabled=true;c.solver.duration_s=.08;
    c.record_output.interval_us=1000;c.record_output.directory=dir.u8string();c.record_output.separate_components=true;
    auto model=std::make_shared<Model>(generate(c));
    auto prepared=Controller::prepare_session(c,model,0);
    const auto planned=Controller::planned_record(prepared);
    check(std::abs(planned.dt*1e6-std::round(planned.dt*1e6))>.01,"Fixture did not generate a fractional-microsecond solver step");
    rejects([&]{SegyOutputTask::preflight(planned,7,false);});
    SegyOutputTask::preflight(planned,7,false,c.record_output);
    Controller run;run.set_recovery_directory(dir);run.commit_session(prepared);
    run.running=true;while(run.running)run.tick();
    const auto& record=run.record;
    check(record.source_complete&&record.dt==planned.dt&&record.samples==planned.samples,
        "Fixed output setting changed the native CUDA clock or sample count");
    SegyOutputTask task;task.begin(c.record_output,{1});task.append(record);
    const auto written=read_segy(task.directory()/"shot_000001_vz.sgy");
    check(written.dt==.001&&record_first_time(written)==.001&&written.samples<record.samples,
        "CUDA traces did not export using the configured independent clock");
    bool has_signal=false;
    for(std::size_t i=0;i<written.samples;++i){
        const double t=(i+1)*.001,pos=t/record.dt-1;
        const auto lower=std::size_t(std::floor(pos));const double w=pos-lower;
        const double expected=(1-w)*record_sample(record,2,0,lower)+w*record_sample(record,2,0,lower+1);
        const float sample=record_sample(written,2,0,i);
        has_signal=has_signal||sample!=0;
        check(std::abs(sample-expected)<=1e-7*std::max(1e-12,std::abs(expected)),"CUDA SEG-Y trace does not match independent time interpolation");
    }
    check(has_signal,"Independent SEG-Y fixture exported only zeros");
    std::cout<<"PASS automatic CUDA solver dt "<<std::setprecision(12)<<record.dt*1e6
        <<" us ("<<record.samples<<" native samples), SEG-Y "<<written.dt*1e6<<" us ("
        <<written.samples<<" samples), first "<<record_first_time(written)*1e6<<" us\n";
}
void sampling_session(){
    auto c=small();Controller baseline;baseline.draft=c;baseline.capture();while(baseline.running)baseline.tick();
    for(int batch:{1,8,256}){
        Controller sampled;sampled.draft=c;sampled.draft.batch=batch;
        sampled.draft.output_sampling={OutputSamplingMode::StepStride,4,0,66};sampled.capture();
        check(sampled.active.steps==521&&sampled.planned_steps()==261,"Output target changed the explicit solver limit or planned steps");
        while(sampled.running)sampled.tick();
        check(sampled.finished()&&sampled.steps_done==261&&sampled.record.samples==261&&!sampled.record.views[0],"Target did not stop accurately or transfer raw ownership");
        for(int component=0;component<3;++component)for(std::size_t receiver=0;receiver<sampled.record.positions.size();++receiver)
            check(std::memcmp(sampled.record.values[component].data()+receiver*261,baseline.record.values[component].data()+receiver*521,261*sizeof(float))==0,"Sampling target/batch altered a native sample");
        const auto metadata=OutputSamplingClock(sampled.record.dt,sampled.active.output_sampling).metadata(sampled.record.samples,sampled.finished());
        check(metadata.output_samples==66&&metadata.complete,"Output completion metadata differs from target");
    }
    Controller invalid;invalid.draft=c;invalid.draft.output_sampling={OutputSamplingMode::StepStride,4,0,1000};
    rejects([&]{invalid.capture();});check(!invalid.ready()&&invalid.draft.steps==521,"Oversized output target was accepted or silently changed the limit");
    std::cout<<"PASS target sampling at batches 1/8/256 across the 256-step ring boundary; native prefixes bit-identical\n";
}
void session_io(const fs::path& dir){
    Controller engine;engine.draft=small();engine.initialize();check(engine.ready()&&engine.device_bytes>0,"Session initialization");engine.tick(true);
    check(engine.steps_done==1&&engine.record.samples==1&&engine.record.views[0]&&engine.record.values[0].empty(),"Single-step bounded preview");
    check(record_first_time(engine.record)==engine.solver()->last_completed_step()->velocity_time_s,"Receiver first time differs from original solver clock");
    engine.export_record(dir/"one_step");const auto first=read_segy(dir/"one_step_Vz.sgy");
    engine.running=true;while(!engine.finished()){engine.tick();if(engine.steps_done>256&&!engine.finished())check(engine.record.samples==engine.steps_done&&engine.record.views[0],"Chunk-boundary live view");}
    check(engine.record.samples==521&&!engine.record.views[0]&&engine.record.values[0].size()==8*521,"Completed record ownership transfer");
    check(engine.solver()->receiver_count()==8,"Session metadata after history transfer");
    rejects([&]{engine.solver()->receiver_history(0);});
    check(record_sample(first,2,0,0)==record_sample(engine.record,2,0,0),"First sample preserved across GPU blocks");
    engine.export_record(dir/"complete");for(int c=0;c<3;++c){const char* names[]{"Vx","Vy","Vz"};const auto read=read_segy(dir/(std::string("complete_")+names[c]+".sgy"));check(equal(read.values[c],engine.record.values[c]),"Real solver SEG-Y sample bits");}
    engine.export_wave(dir/"wave.vti");wave3d::ElasticWavefield host(engine.active_model->physical.grid);engine.solver()->download_wavefield(host);
    const auto metadata=[](const fs::path& p,const char* key){const auto b=bytes(p);const std::string xml(b.begin(),b.end());const auto begin=xml.find(std::string("Name=\"")+key+"\"");check(begin!=std::string::npos,"Missing VTI clock");return std::stod(xml.substr(xml.find('>',begin)+1));};
    const auto clock=engine.solver()->last_completed_step();check(std::abs(metadata(dir/"wave.vti","StressTime_s")-clock->stress_time_s)<1e-9&&std::abs(metadata(dir/"wave.vti","VelocityTime_s")-clock->velocity_time_s)<1e-9,"VTI clocks differ from original solver metadata");
    write_wave_vti(dir/"wave_host.vti",host.grid,{&host.vx_m_s,&host.vy_m_s,&host.vz_m_s,&host.sxx_pa,&host.syy_pa,&host.szz_pa,&host.sxy_pa,&host.sxz_pa,&host.syz_pa});
    const auto values=[](const fs::path& p){const auto b=bytes(p);const std::string text(b.begin(),b.end());return text.substr(text.find("<PointData>"));};
    check(values(dir/"wave.vti")==values(dir/"wave_host.vti"),"Bounded plane export differs from full-field collocation");
    engine.draft.source[0]+=10;engine.initialize(false);check(engine.active.source[0]==155&&engine.steps_done==0,"Reset changed active physics");
    engine.initialize(true);check(engine.active.source[0]==165,"Draft parameters were not applied");
    engine.draft.steps=9;engine.draft.shots=2;engine.start_sequence(dir/"sequence");while(engine.running)engine.tick();
    check(!engine.sequence&&fs::exists(dir/"sequence_shot001_Vz.sgy")&&fs::exists(dir/"sequence_shot002_Vz.sgy"),"Two-shot sequence");
    const auto s1=read_segy(dir/"sequence_shot001_Vz.sgy"),s2=read_segy(dir/"sequence_shot002_Vz.sgy");check(s2.source.physical_location.x_m-s1.source.physical_location.x_m==10,"Shot source increment");
    engine.open_model(dir/fs::u8path("三维模型.s3dm"));check(!engine.ready()&&!engine.active_model&&engine.device_bytes==0,"Loaded model retained stale solver allocation");engine.save_run(dir/"linked.w3d");
    Controller restored;restored.open_run(dir/"linked.w3d");check(restored.imported&&equal(engine.model->physical.vp_m_s,restored.model->physical.vp_m_s),"Linked S3DM configuration");
    restored.initialize();restored.tick(true);restored.cancel();check(restored.record.samples==1&&!restored.running,"Stop discarded completed samples");
    std::cout<<"PASS CUDA partial/full/tail records, VTI collocation, reset/apply, shot sequence and linked S3DM\n";
}
#endif
}
void grid_limit_checks(const fs::path& directory){
    Config exact=configuration_preset(0);exact.grid_limits.minimum_axis={64,48,64};exact.grid_limits.maximum_axis={64,48,64};
    exact.grid_limits.minimum_total=exact.grid_limits.maximum_total=64*48*64;
    check(grid(exact).physical_cell_count()==64*48*64,"Inclusive grid-limit boundary rejected");
    const auto baseline=generate(configuration_preset(0)),bounded=generate(exact);
    check(baseline.physical.vp_m_s==bounded.physical.vp_m_s&&baseline.physical.vs_m_s==bounded.physical.vs_m_s&&baseline.physical.density_kg_m3==bounded.physical.density_kg_m3,
        "Grid limits changed model samples");
    auto invalid=exact;invalid.nx=63;rejects([&]{generate(invalid);});invalid=exact;invalid.nx=65;rejects([&]{grid(invalid);});
    invalid=configuration_preset(0);invalid.grid_limits.minimum_total=64*48*64+1;rejects([&]{grid(invalid);});
    invalid=configuration_preset(0);invalid.grid_limits.maximum_total=64*48*64-1;rejects([&]{grid(invalid);});
    check(!configuration_input_error(invalid,false).empty(),"Out-of-budget grid enables initialization");
    invalid=exact;invalid.grid_limits.maximum_axis[0]=63;rejects([&]{grid(invalid);});
    invalid=Config{};invalid.grid_limits.minimum_axis[0]=11;rejects([&]{grid(invalid);});
    invalid=Config{};invalid.grid_limits.maximum_total=maximum_allocated_points+1;rejects([&]{grid(invalid);});
    invalid=exact;invalid.grid_limits.minimum_total=1728;invalid.grid_limits.maximum_total=100000;rejects([&]{grid(invalid);});
    invalid=Config{};invalid.nx=invalid.ny=invalid.nz=400;rejects([&]{grid(invalid);}); // CPML/halo still hit the hard budget.
    const auto path=directory/"grid_limits_v3.w3d";write_config(path,exact,"");std::string linked;const auto restored=read_config(path,linked);
    check(restored.grid_limits==exact.grid_limits,"Custom grid limits were not preserved in v3");
    const auto data=bytes(path);check(std::string(data.begin(),data.begin()+15)=="Wave3DConfig 3\n","Custom limits did not get an explicit configuration version");
    write_config(directory/"grid_limits_v3_copy.w3d",restored,linked);check(bytes(directory/"grid_limits_v3_copy.w3d")==data,"Grid-limit v3 round trip changed values");
    auto missing=data;const std::string contents(data.begin(),data.end());const auto last=contents.find("grid_max_points ");check(last!=std::string::npos,"Missing v3 test field");missing.resize(last);
    output(directory/"grid_limits_missing.w3d",missing);rejects([&]{read_config(directory/"grid_limits_missing.w3d",linked);});
    auto duplicate=data;const std::string extra="grid_min_points 1728\n";duplicate.insert(duplicate.end(),extra.begin(),extra.end());output(directory/"grid_limits_duplicate.w3d",duplicate);
    rejects([&]{read_config(directory/"grid_limits_duplicate.w3d",linked);});
    const auto model_file=directory/"grid_limited_model.s3dm";write_s3dm(model_file,bounded);
    check(read_s3dm(model_file,exact.grid_limits).physical.grid.nx==64,"Valid bounded S3DM import failed");
    GridLimits restricted;restricted.maximum_axis[0]=63;rejects([&]{read_s3dm(model_file,restricted);});
    Controller controller;controller.model=std::make_shared<Model>(baseline);controller.draft.grid_limits=restricted;
    controller.record.samples=1;controller.record.values[0]={123.f};const auto previous=controller.model;const auto revision=controller.revision;
    rejects([&]{controller.open_model(model_file);});rejects([&]{controller.commit_model(std::make_shared<Model>(bounded),model_file);});
    auto rejected=exact;rejected.grid_limits=restricted;rejects([&]{controller.commit_run(rejected,std::make_shared<Model>(bounded),{});});
    check(controller.model==previous&&controller.revision==revision&&controller.record.samples==1&&controller.record.values[0]==std::vector<float>{123.f},
        "Rejected grid limits replaced the current model or record");
    std::cout<<"PASS grid limits: inclusive axis/total bounds, invalid/conflicting ranges, hard CPML budget, v3 round trip/missing/duplicate fields, bounded imports and rejection retention\n";
}
void grid_memory_budget_checks(){
    constexpr std::uint64_t MiB=1024*1024;Config c;
    check(c.pml==12&&c.free_top,"Default CPML/free-top settings changed");
    const auto original=c;
    const auto ample=estimate_grid_memory_budget(c,8*1024*MiB),limited=estimate_grid_memory_budget(c,1024*MiB);
    check(ample.points>limited.points&&limited.points>0&&ample.solver_bytes<=ample.solver_budget_bytes,"VRAM budget does not track memory or exceeds its solver allowance");
    check(ample.solver_budget_bytes+grid_budget_reserve_bytes+grid_budget_display_bytes==ample.available_bytes,"VRAM estimate lost the agreed reserve/display allowance");
    Config selected=c;selected.nx=ample.shape[0];selected.ny=ample.shape[1];selected.nz=ample.shape[2];
    check(grid(selected).allocated_cell_count()<=maximum_allocated_points&&configured_grid_points(selected)==ample.points,"Estimated shape exceeds the actual grid guard");
    check(c.nx==original.nx&&c.ny==original.ny&&c.nz==original.nz,"VRAM estimate changed user geometry");
    check(estimate_grid_memory_budget(c,640*MiB).points==0,"An estimate without solver allowance reports a usable grid");
    check(estimate_grid_memory_budget(c,1024*MiB,512*MiB).points>limited.points,"Replacing an active solver did not credit its owned allocations");
    c.grid_limits.minimum_axis=c.grid_limits.maximum_axis={12,12,12};c.grid_limits.minimum_total=c.grid_limits.maximum_total=1728;
    const auto min_plan=wave3d::estimate_memory({12,12,12,6,12,c.rx*c.ry,c.steps,true});
    const auto exact=grid_budget_reserve_bytes+grid_budget_display_bytes+min_plan.total_device-min_plan.display_slice;
    check(estimate_grid_memory_budget(c,exact).points==1728&&estimate_grid_memory_budget(c,exact-1).points==0,"Exact minimum-grid VRAM boundary is not inclusive");
    c=original;c.grid_limits.maximum_total=100000;
    check(estimate_grid_memory_budget(c,8*1024*MiB).points<=100000,"VRAM estimate ignored custom total-point bounds");
    c=original;const auto extent=configured_grid_extents(c);check(extent[0]==630&&extent[1]==470&&extent[2]==630,"Physical span does not use node count minus one");
    c.spacing=2.5f;check(configured_grid_extents(c)[0]==157.5,"Physical span did not follow spacing");
    c.nx=-1;check(configured_grid_points(c)==0,"Invalid counts became an unsigned grid total");
    c.nx=c.ny=c.nz=INT_MAX;check(configured_grid_points(c)==std::numeric_limits<std::uint64_t>::max(),"Grid count overflow was not bounded");
    std::cout<<"PASS grid VRAM budget: defaults, resource monotonicity, reserve/display allowances, active allocation credit, hard/custom limits, exact minimum and physical extents\n";
}
void parameter_workflow_checks(){
    Config c=configuration_preset(0);const auto original=c;
    {auto staged=c;set_spacing_preserving_indices(staged,20);staged.nx=96;staged.steps=123;staged.material.vp_m_s=5000;
        staged.rx=4;staged.source[0]=100;staged.receiver_origin[0]=80;staged.shots=2;staged.world_origin[0]=123.5;
        const auto applied=survey_configuration(c,staged);
        check(applied.nx==c.nx&&applied.steps==c.steps&&applied.material.vp_m_s==c.material.vp_m_s&&applied.spacing==c.spacing,
            "Applying survey included unrelated model/run drafts");
        check(applied.source[0]==50&&applied.receiver_origin[0]==40&&applied.rx==4&&applied.shots==2&&applied.world_origin[0]==123.5,
            "Survey transfer lost grid-index coordinates or metadata");
        check(same_configuration(c,c)&&!same_configuration(applied,c)&&!same_configuration(applied,staged),"Pending configuration comparison missed survey or other drafts");
        auto changed=applied;changed.output_sampling.target_samples=10;check(!same_configuration(applied,changed),"Output-only draft was lost after survey apply");
        changed=applied;changed.regions.push_back(MaterialRegion{});check(!same_configuration(applied,changed),"Material body draft was lost after survey apply");}
    c.source[0]=10;c.source[1]=10;const double depth=c.source[2];centre_source_xy(c);
    check(c.source[0]==(c.nx-1)*c.spacing*.5&&c.source[1]==(c.ny-1)*c.spacing*.5&&c.source[2]==depth,"Source centering changed depth");
    for(int axis=0;axis<3;++axis)check(c.receiver_origin[axis]==original.receiver_origin[axis],"Source centering moved receivers");
    choose_receiver_layout(c,1);check(c.rx==1&&c.ry==16&&receiver_layout(c)==1,"X to Y line lost the selected count");
    choose_receiver_layout(c,0);check(c.rx==16&&c.ry==1&&receiver_layout(c)==0,"Y to X line lost the selected count");
    c.receiver_origin[0]=620;c.receiver_origin[1]=235;c.receiver_spacing[0]=10;c.rx=100;fit_receiver_counts(c);
    check(c.rx==2&&c.ry==1&&c.receiver_origin[0]==620&&c.receiver_spacing[0]==10,"Fit counts moved geometry or missed the inclusive boundary");
    c.receiver_origin[0]=631;const auto invalid=c;rejects([&]{fit_receiver_counts(c);});
    check(c.rx==invalid.rx&&c.receiver_origin[0]==invalid.receiver_origin[0],"Rejected receiver fit changed the draft");
    c=original;c.rx=c.ry=100;c.receiver_origin[0]=c.receiver_origin[1]=0;c.receiver_spacing[0]=c.receiver_spacing[1]=.01;
    fit_receiver_counts(c);check(c.rx==100&&c.ry==40&&c.receiver_origin[0]==0,"Fit counts missed the coupled 4096 limit");
    c=original;c.receiver_origin[2]=15.5;c.rx=100;c.ry=5;distribute_receivers(c);
    check(c.receiver_origin[2]==15.5&&c.receiver_origin[0]==10&&std::abs(c.receiver_origin[0]+99*c.receiver_spacing[0]-620)<1e-10,"Receiver distribution moved depth or missed the interior extent");
    for(int axis=0;axis<3;++axis)check(c.source[axis]==original.source[axis],"Receiver distribution moved the source");
    c=original;c.automatic_dt=false;c.dt_ms=.25f;c.steps=100;c.output_sampling.mode=OutputSamplingMode::Interval;
    c.output_sampling.interval_s=.000375;c.output_sampling.target_samples=10;
    const auto estimate=parameter_timing(c,3000);check(estimate.dt==.00025&&estimate.raw_steps==15&&estimate.output_samples==10&&estimate.duration==15*estimate.dt,"Run estimate differs from the exact native clock/target coverage");
    c.steps=10;check(parameter_timing(c,3000).raw_steps==15&&c.steps==10,"Run estimate silently increased the step limit");
    c=original;const auto model=generate(c);check(parameter_timing(c,3000).dt==time_step(c,model),"Automatic draft dt differs from uniform-model preparation");
    Record record;record.samples=100;record.dt=.0002501;record.output_sampling.mode=OutputSamplingMode::Interval;record.output_sampling.interval_s=.001;
    check(record_export_clock_error(record,0).empty()&&!record_export_clock_error(record,2).empty()&&record_export_clock_error(record,3).empty(),
        "Export clock preview rounded raw SEG-Y or blocked separately resampled SEG-Y/W3DR");
    record.dt=.00025025;check(!record_export_clock_error(record,3).empty(),"Export preview missed an unrepresentable first-sample time");
    record.samples=40000;record.dt=.00025;check(!record_export_clock_error(record,2).empty()&&record_export_clock_error(record,0).empty(),"Export preview confused W3DR and SEG-Y sample limits");
    std::cout<<"PASS sidebar workflow: independent source/receiver edits, explicit line/grid actions, inclusive/coupled capacities, rejection retention and native/output clock estimates\n";
}
void moment_mechanism_checks(const fs::path& dir){
    namespace n=wave3d;
    auto components=[](const n::SymmetricMomentTensor& m){
        return std::array<double,6>{m.m_xx_nm,m.m_yy_nm,m.m_zz_nm,m.m_xy_nm,m.m_xz_nm,m.m_yz_nm};
    };
    Config c=small();
    c.mechanism=Mixed;c.strike=37;c.source_dip=54;c.rake=-29;c.tensile_angle_deg=31;
    c.moment=2.1e10;c.source_origin_time_s=.012;c.delay=.051;
    c.source_moment_nm={1e10,-2e10,3e10,-7e9,5e9,-3e9};
    const SourceMaterial local{{3000,1500,2200},{}};
    constexpr double to_rad=3.14159265358979323846/180;
    const double strike=c.strike*to_rad,dip=c.source_dip*to_rad,rake=c.rake*to_rad,angle=c.tensile_angle_deg*to_rad;
    const std::array<double,3> along{std::cos(strike),std::sin(strike),0};
    const std::array<double,3> down{-std::sin(strike)*std::cos(dip),std::cos(strike)*std::cos(dip),std::sin(dip)};
    const auto cross=[](auto a,auto b){
        return std::array<double,3>{a[1]*b[2]-a[2]*b[1],a[2]*b[0]-a[0]*b[2],a[0]*b[1]-a[1]*b[0]};
    };
    const auto normal=cross(down,along);
    std::array<double,3> slip{};
    double normal_slip=0;
    for(int k=0;k<3;++k){
        slip[k]=std::cos(angle)*(along[k]*std::cos(rake)-down[k]*std::sin(rake))+std::sin(angle)*normal[k];
        normal_slip+=slip[k]*normal[k];
    }
    const auto expected=[&](int i,int j){
        return c.moment*(2*(i==j)*normal_slip+slip[i]*normal[j]+slip[j]*normal[i]);
    };
    const std::array<double,6> reference{expected(1,1),expected(0,0),expected(2,2),
        expected(1,0),expected(1,2),expected(0,2)};
    const auto actual=components(resolve_source_moment(c,&local));
    for(std::size_t i=0;i<actual.size();++i)
        check(std::abs(actual[i]-reference[i])<c.moment*1e-14,"Mixed tensor disagrees with the independent NED dislocation");
    auto pure=c;pure.mechanism=Tensile;pure.source_dip=0;
    auto endpoint=pure;endpoint.mechanism=Mixed;endpoint.tensile_angle_deg=90;
    const SourceMaterial poisson_quarter{{3000,float(3000/std::sqrt(3.)),2200},{}};
    const auto opening=components(resolve_source_moment(pure,&poisson_quarter));
    check(opening==components(resolve_source_moment(endpoint,&poisson_quarter))&&
          std::abs(opening[2]/opening[0]-3)<1e-6,"90 degree endpoint or pure tensile ratio changed");
    auto dc=c;dc.mechanism=DoubleCouple;dc.strike=0;dc.source_dip=45;dc.rake=90;
    endpoint=dc;endpoint.mechanism=Mixed;endpoint.tensile_angle_deg=0;
    const auto shear=components(resolve_source_moment(dc));
    check(shear==components(resolve_source_moment(endpoint))&&shear[0]<0&&shear[2]>0,
          "Zero degree endpoint or positive up-dip rake polarity changed");

    auto two=pure;two.shots=2;two.shot_dx=20;
    auto physical=n::make_homogeneous_model(grid(two),local.material);
    const n::PhysicalPoint3D second{two.source[0]+two.shot_dx,two.source[1],two.source[2]};
    const auto sampled=source_material_at(physical,second);
    const auto index=physical.grid.physical_linear_index(std::size_t(sampled.node.x_m/two.spacing),
        std::size_t(sampled.node.y_m/two.spacing),std::size_t(sampled.node.z_m/two.spacing));
    physical.vs_m_s[index]=poisson_quarter.material.vs_m_s;
    check(std::abs(source(two,physical,0).moment.m_zz_nm/source(two,physical,0).moment.m_xx_nm-2)<1e-12&&
          std::abs(source(two,physical,1).moment.m_zz_nm/source(two,physical,1).moment.m_xx_nm-3)<1e-6,
          "Tensile shots did not use independent local material");

    auto full=c;full.mechanism=FullMomentTensor;full.moment=-10;full.rake=999;
    const auto full_source=source(full,grid(full));
    check(components(full_source.moment)==full.source_moment_nm&&full_source.origin_time_s==full.source_origin_time_s&&
          full_source.wavelet.peak_delay_s==full.delay&&n::source_time_value(full_source,0)==0&&
          n::source_time_value(full_source,full.delay+full.source_origin_time_s)==1,
          "Custom tensor was rescaled or its source clock was lost");
    auto invalid=full;invalid.source_moment_nm={};rejects([&]{(void)source(invalid,grid(invalid));});
    auto bad_angle=c;bad_angle.tensile_angle_deg=-1;rejects([&]{(void)resolve_source_moment(bad_angle,&local);});
    const auto saved=dir/"moment-mechanisms.w3d";std::string model_path;
    write_config(saved,full,"");
    const auto loaded=read_config(saved,model_path);
    const auto applied=survey_configuration(c,loaded);
    check(same_configuration(full,loaded)&&applied.source_moment_nm==full.source_moment_nm&&
          applied.source_origin_time_s==full.source_origin_time_s&&applied.tensile_angle_deg==full.tensile_angle_deg,
          "New source fields did not survive save/load or survey application");
#ifdef WAVE3D_ENABLE_CUDA
    const auto prepared=Controller::prepare_session(applied,std::make_shared<Model>(generate(applied)));
    const auto planned=Controller::planned_record(prepared);
    check(components(planned.source.moment)==full.source_moment_nm&&
          planned.source.origin_time_s==full.source_origin_time_s&&planned.source.wavelet.peak_delay_s==full.delay,
          "Workbench session preparation lost the custom tensor or source clock");
#endif
    std::cout<<"PASS source mechanisms: signed independent dislocation, endpoints, per-shot material, Full MT and source clock/config roundtrip\n";
}

#ifdef WAVE3D_ENABLE_CUDA
void moment_radiation_checks(){
    namespace n=wave3d;
    namespace d=n::cuda;
    constexpr double pi=3.14159265358979323846, vp=3000, vs=1500, rho=2200;
    constexpr double dt=.00025, frequency=32, start=.012, delay=.045, moment=1e10;
    constexpr std::size_t steps=640;
    const n::Grid3D g{129,129,129,2.5f,2.5f,2.5f,6,{20,20},{20,20},{20,20},12};
    const auto material=n::make_homogeneous_model(g,{vp,vs,rho});
    const auto coefficients=n::prepare_elastic_coefficients(material);
    const auto profile=n::prepare_cpml_profile(g,{dt,vp,frequency,1e-3,2,1,{true,true,true,true,true,true}});
    using Vec=std::array<double,3>;
    const std::array<Vec,4> offsets{{{90,0,0},{0,0,100},{60,0,80},{-60,0,80}}};
    std::vector<n::PhysicalPoint3D> positions;
    for(const auto& r:offsets)positions.push_back({160+r[0],160+r[1],160+r[2]});
    const auto receivers=n::prepare_receiver_stencils(g,n::prepare_receiver_set(g,positions));
    const auto norm=[](const Vec& x){return std::sqrt(x[0]*x[0]+x[1]*x[1]+x[2]*x[2]);};
    const auto rate=[&](double t){
        if(t<start)return 0.;
        const double z=pi*frequency*(t-start-delay);
        return (1-2*z*z)*std::exp(-z*z);
    };
    // Isotropic full-space point-force Green tensor convolved with the
    // moment-rate shape. Its negative spatial divergence gives velocity for
    // the symmetric force dipole. Include the near-field term at these ranges.
    const auto green=[&](const Vec& r,double t){
        const double distance=norm(r),p=distance/vp,s=distance/vs;
        const double dp=rate(t-p)/(vp*vp*distance),ds=rate(t-s)/(vs*vs*distance);
        const double end=std::max(p,std::min(s,t-start));
        double integral=0;
        constexpr int count=96;
        for(int j=0;j<count;++j){const double u=p+(end-p)*(j+.5)/count;integral+=u*rate(t-u);}
        const double near=integral*(end-p)/(count*distance*distance*distance);
        std::array<Vec,3> result{};
        for(int i=0;i<3;++i)for(int j=0;j<3;++j){
            const double rr=r[i]*r[j]/(distance*distance),identity=i==j?1.:0.;
            result[i][j]=(rr*dp+(identity-rr)*ds+(3*rr-identity)*near)/(4*pi*rho);
        }
        return result;
    };
    for(const int mode:{Tensile,Mixed}){
        Config c;c.source_kind=0;c.free_top=false;c.source[0]=c.source[1]=c.source[2]=160;
        c.frequency=frequency;c.delay=delay;c.source_origin_time_s=start;c.moment=moment;
        c.mechanism=mode;c.strike=90;c.source_dip=0;c.rake=0;c.tensile_angle_deg=45;
        const auto prepared=n::prepare_moment_tensor_source_stencils(g,source(c,material));
        d::CudaForwardSession session(coefficients,prepared,receivers,profile,std::nullopt,steps);
        (void)session.advance_remaining();
        const auto calculated=session.take_receiver_traces();
        const double a=mode==Tensile?moment:moment/std::sqrt(2.);
        const double xz=mode==Tensile?0:-a; // Upward normal, eastward shear.
        const std::array<Vec,3> matrix{{{2*a,0,xz},{0,2*a,0},{xz,0,4*a}}};
        std::array<double,2> squared_error{},squared_reference{};
        for(std::size_t rec=0;rec<offsets.size();++rec){
            const auto& r=offsets[rec];const double length=norm(r);
            for(std::size_t k=0;k<steps;++k){
                const double t=(k+1)*dt;
                const double tp=start+delay+length/vp,ts=start+delay+length/vs;
                const int gate=std::abs(t-tp)<.012?0:std::abs(t-ts)<.012?1:-1;
                if(gate<0)continue;
                Vec reference{};
                for(int j=0;j<3;++j){
                    constexpr double increment=.05;
                    auto left=r,right=r;left[j]-=increment;right[j]+=increment;
                    const auto lower=green(left,t),upper=green(right,t);
                    for(int i=0;i<3;++i)for(int p=0;p<3;++p)
                        reference[i]-=matrix[p][j]*(upper[i][p]-lower[i][p])/(2*increment);
                }
                for(int i=0;i<3;++i){
                    const double error=calculated[i][rec*steps+k]-reference[i];
                    squared_error[gate]+=error*error;
                    squared_reference[gate]+=reference[i]*reference[i];
                }
            }
        }
        const double p_error=std::sqrt(squared_error[0]/squared_reference[0]);
        const double s_error=std::sqrt(squared_error[1]/squared_reference[1]);
        std::cout<<"Source radiation "<<(mode==Tensile?"tensile":"mixed")
            <<" signed relative L2, P="<<p_error<<" S="<<s_error<<'\n';
        check(p_error<.08&&s_error<.08,"Tensile or mixed GPU traces disagree with independent full-space Green tensor");
    }
}
#endif

void grid_capacity_checks(){
    check(maximum_physical_grid_points(GridLimits{},12,true)==52698468,"Free-top physical capacity changed");
    check(maximum_physical_grid_points(GridLimits{},12,false)==50794158,"Six-face physical capacity changed");
    GridLimits fixed;fixed.minimum_axis=fixed.maximum_axis={374,374,374};
    check(maximum_physical_grid_points(fixed,12,true)==52313624,"Fixed inclusive axis capacity failed");
    fixed.minimum_axis=fixed.maximum_axis={375,375,375};
    check(maximum_physical_grid_points(fixed,12,true)==0,"Over-budget fixed cube has a nonzero capacity");
    for(int trial=0;trial<24;++trial){GridLimits limits;
        limits.minimum_axis={12+trial%3,12+(trial/3)%3,12+(trial/7)%3};limits.maximum_axis={24,26,28};
        limits.maximum_total=4000+trial*337;const int budget=20000+trial*2311,pml=1+trial%4;const bool free_top=trial%2;
        std::uint64_t brute=0;
        for(int x=limits.minimum_axis[0];x<=limits.maximum_axis[0];++x)
            for(int y=limits.minimum_axis[1];y<=limits.maximum_axis[1];++y)
                for(int z=limits.minimum_axis[2];z<=limits.maximum_axis[2];++z){
                    const std::uint64_t physical=std::uint64_t(x)*y*z;
                    if((x+12+2*pml)*(y+12+2*pml)*(z+12+(free_top?pml:2*pml))<=budget&&physical<=std::uint64_t(limits.maximum_total))
                        brute=std::max(brute,physical);}
        check(maximum_physical_grid_points(limits,pml,free_top,budget)==brute,"Physical capacity differs from exhaustive bounded search");}
    std::cout<<"PASS physical capacity: default/six-face ceilings, inclusive axes, rejection, 24 exhaustive constrained searches\n";
}
void configuration_presets_checks(){
    for(int i=0;i<10;++i){const auto c=configuration_preset(i);check(configuration_input_error(c,false).empty(),"Preset form is incomplete");
        const auto m=generate(c);validate(c,m);check(c.nx==(i==9?300:64)&&c.rx*c.ry==(i==9?500:16),"Preset grid/receiver scale changed");}
    Config c;c.frequency=0;check(!configuration_input_error(c,false).empty(),"Missing source frequency enables initialization");
    c=Config{};c.receiver_origin[0]=-1;check(!configuration_input_error(c,false).empty(),"Outside receiver enables initialization");
    c=Config{};c.steps=0;check(!configuration_input_error(c,false).empty(),"Missing run steps enables initialization");
    c=Config{};c.material.density_kg_m3=0;check(!configuration_input_error(c,false).empty(),"Missing density enables initialization");
    std::cout<<"PASS ten complete V2-style configuration presets through authoritative full-model validation; incomplete forms rejected\n";
}
void solve_example_config(const Config& config,Model model,const fs::path& output={}){
#ifdef WAVE3D_ENABLE_CUDA
    const auto started=std::chrono::steady_clock::now();
    auto selected=std::make_shared<Model>(std::move(model));auto prepared=Controller::prepare_session(config,selected,0);
    Controller runner;runner.set_recovery_directory(fs::temp_directory_path()/("wave3d-example-"+std::to_string(started.time_since_epoch().count())));
    runner.commit_session(prepared);const auto requested=runner.planned_steps();runner.running=true;
    const auto ready=std::chrono::steady_clock::now();auto last_report=ready;
    while(runner.running){runner.tick();const auto now=std::chrono::steady_clock::now();
        if(now-last_report>=std::chrono::seconds(10)||!runner.running){
            std::cout<<"PROGRESS "<<output.filename().string()<<" steps="<<runner.steps_done<<'/'<<requested<<" time_s="<<runner.steps_done*runner.record.dt
                <<" elapsed_s="<<std::chrono::duration<double>(now-started).count()<<std::endl;last_report=now;}}
    const auto solved=std::chrono::steady_clock::now();
    check(runner.finished()&&runner.steps_done==requested&&runner.record.samples==requested,"Example did not complete all requested native steps");
    double record_energy=0;std::array<double,3> energy{},peak{};
    for(int component=0;component<3;++component)for(float value:record_values(runner.record,component)){
        check(std::isfinite(value),"Example receiver record is non-finite");energy[component]+=double(value)*value;peak[component]=std::max(peak[component],std::abs(double(value)));}
    for(double value:energy)record_energy+=value;
    check(std::isfinite(record_energy)&&record_energy>0,"Example record has no finite nonzero signal");
    const auto view=runner.solver()->device_wavefield_view();const auto& g=view.grid;
    const std::array<wave3d::cuda::DeviceReadOnlyFloatView,9> fields{view.vx_m_s,view.vy_m_s,view.vz_m_s,view.sxx_pa,view.syy_pa,view.szz_pa,view.sxy_pa,view.sxz_pa,view.syz_pa};
    const auto area=g.allocated_nx()*g.allocated_ny();std::vector<float> plane(area);double field_peak=0;
    for(const auto& field:fields)for(std::size_t z=0;z<g.allocated_nz();++z){
        wave3d::cuda::check(cudaMemcpy(plane.data(),field.data()+area*z,area*sizeof(float),cudaMemcpyDeviceToHost),"Read example wavefield plane");
        for(float value:plane){check(std::isfinite(value),"Example contains a non-finite allocated wavefield value");field_peak=std::max(field_peak,std::abs(double(value)));}}
    check(field_peak>0,"Example wavefield is identically zero");
    const auto scanned=std::chrono::steady_clock::now();
    if(!output.empty()){
        write_native_record(output/"receiver_raw.w3dr",runner.record,config.output_sampling,true);
        write_segy(output/"receiver",runner.record);
        std::ofstream section(output/"model_xz_vp.csv");check(bool(section),"Cannot create model section");
        const auto& p=selected->physical;const auto& physical=p.grid;const std::size_t row=80;
        check(row<physical.ny,"Model diagnostic Y index is outside the grid");section<<std::setprecision(9);
        for(std::size_t z=0;z<physical.nz;++z){for(std::size_t x=0;x<physical.nx;++x){if(x)section<<',';section<<p.vp_m_s[x+physical.nx*(row+physical.ny*z)];}section<<'\n';}
        section.flush();check(bool(section),"Cannot finish model section");section.close();
        const auto ended=std::chrono::steady_clock::now();
        auto temporary=output/"metrics.json.part";std::ofstream metrics(temporary);check(bool(metrics),"Cannot create run metrics");
        metrics<<std::setprecision(17)<<"{\n\"completed_steps\":"<<runner.steps_done<<",\n\"samples\":"<<runner.record.samples
            <<",\n\"receivers\":"<<runner.record.positions.size()<<",\n\"dt_s\":"<<runner.record.dt<<",\n\"first_time_s\":"<<record_first_time(runner.record)
            <<",\n\"last_time_s\":"<<runner.steps_done*runner.record.dt<<",\n\"owned_gpu_bytes\":"<<runner.device_bytes
            <<",\n\"nine_allocated_fields_finite\":true,\n\"field_nonzero\":true,\n\"prepare_s\":"<<std::chrono::duration<double>(ready-started).count()
            <<",\n\"solve_s\":"<<std::chrono::duration<double>(solved-ready).count()<<",\n\"scan_s\":"<<std::chrono::duration<double>(scanned-solved).count()
            <<",\n\"export_s\":"<<std::chrono::duration<double>(ended-scanned).count()<<",\n\"components\":[";
        for(int c=0;c<3;++c){if(c)metrics<<',';metrics<<"{\"peak_abs_m_s\":"<<peak[c]<<",\"sum_squares\":"<<energy[c]<<'}';}metrics<<"]\n}\n";
        metrics.flush();check(bool(metrics),"Cannot finish run metrics");metrics.close();fs::rename(temporary,output/"metrics.json");
        std::cout<<"SAVED "<<output.string()<<std::endl;
    }
    std::cout<<"PASS finite-solve | steps "<<runner.steps_done<<" | samples "<<runner.record.samples<<" | raw energy sum "<<record_energy
        <<" | nine fields finite | owned GPU bytes "<<runner.device_bytes<<" | elapsed "<<std::chrono::duration<double>(std::chrono::steady_clock::now()-started).count()<<" s\n";
#else
    (void)config;(void)model;(void)output;throw std::runtime_error("Example solving requires a CUDA build");
#endif
}
int main(int argc,char** argv){
    if(argc>1){
        const bool save=std::strcmp(argv[1],"--save-configs")==0,solve=save||std::strcmp(argv[1],"--run-configs")==0;
        const int first=save?3:2;if(argc<=first||(!solve&&std::strcmp(argv[1],"--check-configs")))return 2;
        try{const auto root=save?fs::u8path(argv[2]):fs::path{};
            if(save)check(fs::is_directory(root)&&!fs::is_symlink(root),"Output directory must exist and must not be a symlink");
            for(int i=first;i<argc;++i){const auto path=fs::u8path(argv[i]);std::string linked;
                const auto config=read_config(path,linked);auto model=linked.empty()?generate(config):read_s3dm(path.parent_path()/fs::u8path(linked),config.grid_limits);
                validate(config,model);
                std::cout<<"PASS config "<<path.filename().string()<<" | grid "<<config.nx<<'x'<<config.ny<<'x'<<config.nz
                    <<" | dt "<<time_step(config,model)*1000<<" ms | steps "<<config.steps<<" | receivers "<<receiver_positions(config).size()<<std::endl;
                fs::path output;if(save){check(linked.empty(),"Saved comparison inputs must be self-contained procedural models");output=root/path.stem();
                    check(fs::create_directory(output),"Case output folder already exists; refusing to overwrite records");write_config(output/"configuration.w3d",config,"");}
                if(solve)solve_example_config(config,std::move(model),output);}
            return 0;}catch(const std::exception& error){std::cerr<<"FAIL config: "<<error.what()<<'\n';return 1;}
    }
    const auto dir=fs::current_path()/("workbench-validation-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    try{check(fs::create_directory(dir),"Cannot create isolated test directory");grid_memory_budget_checks();parameter_workflow_checks();moment_mechanism_checks(dir);grid_capacity_checks();grid_limit_checks(dir);configuration_presets_checks();material_volume_checks();slice_geometry_checks();coordinate_config(dir);scale_presets();model_io(dir);record_io(dir);acquisition_config(dir);fixed_record_output_checks(dir);
#ifdef WAVE3D_ENABLE_CUDA
        fixed_record_output_session(dir);
        moment_radiation_checks();
        session_io(dir);
        sampling_session();
#endif
        fs::remove_all(dir);return 0;
    }catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<'\n';std::error_code ignored;fs::remove_all(dir,ignored);return 1;}
}
