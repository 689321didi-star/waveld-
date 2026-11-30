#include "workbench/native_record.hpp"
#include <array>
#include <chrono>
#include <cstring>
#include <fstream>
#include <iostream>

namespace fs=std::filesystem;
using namespace workbench;
namespace {
void check(bool value,const char* message){if(!value)throw std::runtime_error(message);}
template<class F>void rejects(F&& action){bool threw=false;try{action();}catch(const std::exception&){threw=true;}check(threw,"Invalid W3DR request was accepted");}
template<class T>bool same(T a,T b){return std::memcmp(&a,&b,sizeof(T))==0;}
std::vector<unsigned char> bytes(const fs::path& p){std::ifstream in(p,std::ios::binary);return {std::istreambuf_iterator<char>(in),{}};}
void save(const fs::path& p,const std::vector<unsigned char>& b){std::ofstream out(p,std::ios::binary);out.write(reinterpret_cast<const char*>(b.data()),std::streamsize(b.size()));check(bool(out),"Fixture write failed");}
std::uint64_t le(const std::vector<unsigned char>& b,std::size_t p,int width){std::uint64_t n=0;for(int k=width-1;k>=0;--k)n=n*256+b.at(p+k);return n;}
void put(std::vector<unsigned char>& b,std::size_t p,std::uint64_t n,int width){for(int k=0;k<width;++k)b.at(p+k)=static_cast<unsigned char>(n>>(k*8));}
std::uint32_t checksum(const unsigned char* p,std::size_t n){std::uint32_t value=0xffffffffu;for(std::size_t i=0;i<n;++i){value^=p[i];for(int k=0;k<8;++k)value=(value>>1)^((value&1)?0xedb88320u:0);}return value^0xffffffffu;}
void fix_header(std::vector<unsigned char>& b){put(b,80,0,4);put(b,80,checksum(b.data(),96),4);}
Record fixture(bool finite=false){
    Record r;r.grid.nx=32;r.grid.ny=24;r.grid.nz=32;r.grid.halo=6;r.grid.dx_m=10;r.grid.dy_m=12.5f;r.grid.dz_m=8;
    r.grid.x_boundary={6,7};r.grid.y_boundary={8,9};r.grid.z_boundary={0,12};r.dt=double(.2f)*1e-3;r.first_time=r.dt;r.samples=521;
    r.positions={{10.125,15.25,12.75},{25.5,30.125,10.25},{70.25,35.75,15.5}};r.trace_ids={-3,17,405};r.trace_first_times.assign(3,r.first_time);r.trace_intervals.assign(3,r.dt);
    r.source.physical_location={155.125,115.25,90.5};r.source.storage_location={30.5,40.75,12.25};r.source.origin_time_s=-.0125;
    r.source.moment={1e11,2e11,-3e11,4.5e10,-5.5e10,6.5e10};r.source.wavelet={20,.06,1.25};
    r.world_origin={500000.123456789,4000000.987654321};r.cmp_bin={10.25,20.5};r.cmp_indices={{{2,3}},{{4,5}},{{6,7}}};r.shot_id=41;r.energy_source_id=93;r.shot_index_x=2;r.shot_index_y=3;
    r.component_name="Velocity 原始";r.amplitude_unit="m/s";
    const std::uint32_t patterns[]{0x80000000u,0x3f800001u,0x00000001u,0x7f7fffffu,0xff7fffffu,0x7fc12345u,0x7f800001u,0x7f800000u,0xff800000u};
    for(int c=0;c<3;++c){r.values[c].resize(r.positions.size()*r.samples);for(std::size_t i=0;i<r.values[c].size();++i){
        if(finite)r.values[c][i]=float(i%r.samples)+float(c)*1000+.125f;
        else std::memcpy(&r.values[c][i],&patterns[(i+c)%std::size(patterns)],4);}}
    return r;
}
void compare(const Record& a,const Record& b){
    check(same(a.dt,b.dt)&&same(record_first_time(a),record_first_time(b))&&a.samples==b.samples&&a.component_mask==b.component_mask,"Native clock/mask did not roundtrip exactly");
    check(a.positions.size()==b.positions.size()&&a.trace_ids==b.trace_ids&&a.trace_first_times==b.trace_first_times&&a.trace_intervals==b.trace_intervals,"Trace metadata changed");
    for(std::size_t i=0;i<a.positions.size();++i)check(same(a.positions[i].x_m,b.positions[i].x_m)&&same(a.positions[i].y_m,b.positions[i].y_m)&&same(a.positions[i].z_m,b.positions[i].z_m),"Local binary64 geometry changed");
    check(a.world_origin==b.world_origin&&a.cmp_bin==b.cmp_bin&&a.cmp_indices==b.cmp_indices&&a.shot_id==b.shot_id&&a.energy_source_id==b.energy_source_id&&a.shot_index_x==b.shot_index_x&&a.shot_index_y==b.shot_index_y,"World/survey metadata changed");
    check(a.component_name==b.component_name&&a.amplitude_unit==b.amplitude_unit&&a.component_known==b.component_known&&a.amplitude_unit_known==b.amplitude_unit_known&&a.coordinates_in_metres==b.coordinates_in_metres&&a.uniform_time==b.uniform_time,"UTF-8/unknown/unit flags changed");
    check(same(a.source.physical_location.x_m,b.source.physical_location.x_m)&&same(a.source.physical_location.z_m,b.source.physical_location.z_m)&&a.source.moment.m_yz_nm==b.source.moment.m_yz_nm&&a.source.wavelet.peak_delay_s==b.source.wavelet.peak_delay_s,"Source metadata changed");
    check(a.grid.nx==b.grid.nx&&a.grid.dy_m==b.grid.dy_m&&a.grid.x_boundary.upper_absorbing==b.grid.x_boundary.upper_absorbing&&a.grid.z_boundary.lower_absorbing==b.grid.z_boundary.lower_absorbing,"Grid metadata changed");
    for(int c=0;c<3;++c){if(!(a.component_mask&(1u<<c))){check(b.values[c].empty(),"Reader allocated an absent component");continue;}
        check(b.values[c].size()==a.positions.size()*a.samples,"Readback history contains padding or duplicated samples");
        for(std::size_t receiver=0;receiver<a.positions.size();++receiver)for(std::size_t j=0;j<a.samples;++j){const auto stride=a.storage_stride?a.storage_stride:a.samples;
            const auto& first=record_values(a,c)[receiver*stride+j];const auto& second=b.values[c][receiver*b.samples+j];check(!std::memcmp(&first,&second,4),"Native IEEE sample bits changed");}}
}
void native_checks(const fs::path& directory){
    auto r=fixture();OutputSamplingSpec spec;spec.mode=OutputSamplingMode::StepStride;spec.stride=3;spec.target_samples=170;
    const auto path=directory/"exact_raw.w3dr";write_native_record(path,r,spec,false);const auto original=bytes(path);const auto read=read_native_record(path);compare(r,read.record);
    check(native_record_storage_bytes(r,spec)==original.size(),"Native size preflight disagrees with the encoded file");
    check(read.record_kind==NativeRecordKind::Native&&!read.source_complete&&!read.output_complete&&read.original_dt==r.dt&&read.original_samples==r.samples&&read.output_sampling.stride==3&&read.output_sampling.target_samples==170,"Native provenance mismatch");
    check(std::string(reinterpret_cast<const char*>(original.data()),8)==std::string("W3DRAW1\0",8)&&le(original,8,4)==1&&le(original,12,4)==96&&le(original,24,8)==3&&le(original,32,8)==521,"Independent fixed header checks failed");
    check(le(original,64,8)==3*3*521*4&&original.size()==96+le(original,16,8)+le(original,64,8),"Independent native payload size mismatch");
    (void)read_native_record(path,original.size());rejects([&]{(void)read_native_record(path,original.size()-1);});
    rejects([&]{write_native_record(path,r,spec,true);});check(bytes(path)==original,"Existing native record was overwritten");
    auto part=directory/"occupied_raw.w3dr.part";{std::ofstream out(part);out<<"existing";}rejects([&]{write_native_record(directory/"occupied_raw.w3dr",r);});check(fs::file_size(part)==8,"Existing native temporary file was removed");
    // Borrowed archive with unused tail capacity must serialize only valid prefixes.
    auto borrowed=r;borrowed.storage_stride=600;std::array<std::vector<float>,3> archive;
    for(int c=0;c<3;++c){archive[c].assign(3*600,-999);for(std::size_t receiver=0;receiver<3;++receiver)std::memcpy(archive[c].data()+receiver*600,r.values[c].data()+receiver*r.samples,r.samples*4);
        borrowed.values[c].clear();borrowed.views[c]=&archive[c];}
    write_native_record(directory/"borrowed_raw.w3dr",borrowed,spec,true);compare(borrowed,read_native_record(directory/"borrowed_raw.w3dr").record);
    auto single=r;single.component_mask=4;single.values[0].clear();single.values[1].clear();single.component_known=false;single.amplitude_unit_known=false;single.component_name="Unknown 分量";single.amplitude_unit="未知幅度";single.amplitude_unit_code=-1;single.coordinates_in_metres=false;single.uniform_time=false;
    single.trace_first_times[1]=-.001234567891011;single.trace_intervals[2]=.000200000001;
    write_native_record(directory/"unknown_raw.w3dr",single);compare(single,read_native_record(directory/"unknown_raw.w3dr").record);
    check(native_record_storage_bytes(single)==fs::file_size(directory/"unknown_raw.w3dr"),"Single-component/mixed-clock size preflight is incorrect");
    auto bad=r;bad.component_name=std::string("\xc0\x80",2);rejects([&]{write_native_record(directory/"bad_utf8.w3dr",bad);});
    bad=r;bad.values[1].pop_back();rejects([&]{write_native_record(directory/"bad_layout.w3dr",bad);});check(!fs::exists(directory/"bad_layout.w3dr.part"),"Failed native export retained a partial file");
    bad=r;bad.dt=0;rejects([&]{write_native_record(directory/"bad_clock.w3dr",bad);});
    auto long_record=fixture(true);long_record.positions.resize(1);long_record.trace_ids.clear();long_record.trace_first_times.clear();long_record.trace_intervals.clear();long_record.cmp_indices.clear();long_record.component_mask=1;long_record.samples=40000;long_record.values[0].assign(40000,1.25f);long_record.values[1].clear();long_record.values[2].clear();
    write_native_record(directory/"long_raw.w3dr",long_record);compare(long_record,read_native_record(directory/"long_raw.w3dr").record);
}
void corruption_checks(const fs::path& directory){
    auto r=fixture();const auto valid=directory/"valid_raw.w3dr";write_native_record(valid,r);const auto original=bytes(valid);
    const auto reject_bytes=[&](const std::vector<unsigned char>& b){const auto file=directory/"corrupt.w3dr";save(file,b);rejects([&]{(void)read_native_record(file);});};
    for(std::size_t offset:{std::size_t(48),std::size_t(96),original.size()-1}){auto b=original;b[offset]^=1;reject_bytes(b);}
    for(const auto field:std::vector<std::array<std::uint64_t,3>>{{8,2,4},{12,100,4},{24,4097,8},{32,std::numeric_limits<std::uint64_t>::max(),8},{40,0,4},{44,32,4},{16,1024*1024+1,8},{84,1,4}}){auto b=original;put(b,std::size_t(field[0]),field[1],int(field[2]));fix_header(b);reject_bytes(b);}
    {auto b=original;b.pop_back();reject_bytes(b);}
    {auto b=original;b.push_back(0);reject_bytes(b);}
    {auto b=original;put(b,96+232,99,4);const auto meta=std::size_t(le(b,16,8));put(b,72,checksum(b.data()+96,meta),4);fix_header(b);reject_bytes(b);}
    {auto b=original;b[96+324]=0xff;const auto meta=std::size_t(le(b,16,8));put(b,72,checksum(b.data()+96,meta),4);fix_header(b);reject_bytes(b);}
    rejects([&]{(void)read_native_record(valid,0);});rejects([&]{(void)read_native_record(valid,native_record_budget+1);});
}
void sampled_checks(const fs::path& directory){
    const auto r=fixture(true);OutputSamplingSpec spec;spec.mode=OutputSamplingMode::Interval;spec.interval_s=.0002505;spec.target_samples=300;
    const auto path=directory/"exact_resampled.w3dr";write_native_record_sampled(path,r,spec,false);const auto f=read_native_record(path);
    check(native_record_storage_bytes(r,spec,true)==fs::file_size(path),"Resampled size preflight disagrees with the encoded file");
    check(f.record_kind==NativeRecordKind::Resampled&&!f.source_complete&&f.output_complete&&f.record.samples==300&&same(f.record.dt,spec.interval_s)&&same(f.record.first_time,r.dt),"Noninteger-us resampled clock/provenance mismatch");
    check(same(f.original_dt,r.dt)&&same(f.original_first_time,r.dt)&&f.original_samples==521&&f.output_sampling.interval_s==spec.interval_s,"Resampled native source provenance was lost");
    for(int c=0;c<3;++c)for(std::size_t receiver=0;receiver<3;++receiver)for(std::size_t j=0;j<300;++j){const float expected=float(double(j)*spec.interval_s/r.dt+double(c)*1000+.125);
        check(std::abs(f.record.values[c][receiver*300+j]-expected)<=2*std::numeric_limits<float>::epsilon()*std::max(1.f,std::abs(expected)),"Native streamed resampling differs from analytic ramp");}
    check(f.record.trace_intervals==std::vector<double>(3,spec.interval_s)&&f.record.trace_first_times==std::vector<double>(3,r.dt),"Resampled per-trace metadata uses the original interval");
    spec.target_samples=1000;rejects([&]{write_native_record_sampled(directory/"uncovered_resampled.w3dr",r,spec,true);});
    rejects([&]{(void)native_record_storage_bytes(r,spec,true);});
    check(!fs::exists(directory/"uncovered_resampled.w3dr.part"),"Uncovered resampling left a native partial file");
    spec.mode=OutputSamplingMode::StepStride;spec.stride=3;spec.target_samples=170;
    const auto bits_record=fixture();write_native_record_sampled(directory/"subset_resampled.w3dr",bits_record,spec,true);const auto subset=read_native_record(directory/"subset_resampled.w3dr");
    check(native_record_storage_bytes(bits_record,spec,true)==fs::file_size(directory/"subset_resampled.w3dr"),"Exact-subset size preflight used the native sample count");
    for(int c=0;c<3;++c)for(std::size_t j=0;j<170;++j)check(!std::memcmp(&subset.record.values[c][j],&bits_record.values[c][j*3],4),"Native streamed exact hit changed IEEE bits");
    spec.mode=OutputSamplingMode::Interval;spec.interval_s=1e308;spec.target_samples=1;
    write_native_record_sampled(directory/"one_sample_resampled.w3dr",r,spec,true);
    check(read_native_record(directory/"one_sample_resampled.w3dr").record.dt==1e308,"A valid singleton output interval was rejected");
}
void storage_preflight_checks(){
    // The production boundary must be checked without allocating a 512 MiB
    // sample history. Geometry is mandatory; optional fields cost another 28 R.
    Record r;r.dt=.00025;r.first_time=r.dt;r.samples=10922;r.positions.resize(4096);
    r.trace_ids.resize(4096);r.trace_first_times.assign(4096,r.dt);r.trace_intervals.assign(4096,r.dt);r.cmp_indices.resize(4096);
    r.storage_stride=1; // Not a storage-layout check: no backing history exists.
    constexpr std::size_t R=4096,step_bytes=R*3*4;
    // Fixed metadata excluding positions/optional arrays is 435 bytes with
    // these default ASCII names and the native copied-samples declaration.
    constexpr std::size_t mandatory=96+435+24*R,full=mandatory+28*R;
    check(step_bytes*10922<native_record_budget&&step_bytes*10922+mandatory>native_record_budget,"Boundary fixture does not isolate the geometry overhead");
    rejects([&]{(void)native_record_storage_bytes(r);});
    r.samples=10919;rejects([&]{(void)native_record_storage_bytes(r);});
    r.samples=10918;check(native_record_storage_bytes(r)==full+step_bytes*r.samples,"Full-metadata budget preflight did not count exact bytes");
    r.samples=10919;r.trace_ids.clear();r.trace_first_times.clear();r.trace_intervals.clear();r.cmp_indices.clear();
    check(native_record_storage_bytes(r)==mandatory+step_bytes*r.samples,"Removing optional metadata did not recover the exact budget");
    r.samples=10922;rejects([&]{(void)native_record_storage_bytes(r);});
    OutputSamplingSpec spec;spec.mode=OutputSamplingMode::StepStride;spec.stride=2;
    check(native_record_storage_bytes(r,spec,true)==mandatory+step_bytes*5461,"Resampled preflight did not use the output count");
    spec.target_samples=5462;rejects([&]{(void)native_record_storage_bytes(r,spec,true);});
    // A raw record keeps native samples even when its future output target is
    // not covered. Only the transformed file requires full target coverage.
    r.samples=32;check(native_record_storage_bytes(r,spec)==mandatory+step_bytes*32,"Raw preflight incorrectly transformed samples or required output completion");
    r.component_mask=4;check(native_record_storage_bytes(r)==mandatory+R*32*4,"Preflight allocated or counted absent components");
    for(int c=0;c<3;++c)check(r.values[c].empty()&&r.views[c]==nullptr,"Preflight allocated or changed sample storage");
    r.samples=std::numeric_limits<std::size_t>::max();rejects([&]{(void)native_record_storage_bytes(r);});
    r.samples=32;r.trace_ids.resize(1);rejects([&]{(void)native_record_storage_bytes(r);});r.trace_ids.clear();
    r.positions[0].x_m=std::numeric_limits<double>::infinity();rejects([&]{(void)native_record_storage_bytes(r);});
}
}
int main(int argc,char** argv){fs::path directory;bool owned=false;
    const auto cleanup=[&]{if(owned&&fs::weakly_canonical(directory).parent_path()==fs::weakly_canonical(fs::temp_directory_path())&&!fs::is_symlink(directory))fs::remove_all(directory);};
    try{if(argc==3&&std::string(argv[1])=="--write-surface-fixture"){
            auto r=fixture(true);wave3d::SurfaceTraction load{{155.125,115.25,0},43.1,37.7,-10000,20,.04};
            r.surface_load=load;r.source.physical_location=load.centre_m;r.source.moment={};
            write_native_record(fs::u8path(argv[2]),r);const auto read=read_native_record(fs::u8path(argv[2]));compare(r,read.record);
            check(read.record.surface_load&&read.record.surface_load->peak_traction_z_pa==-10000,"Surface native metadata changed");return 0;}
        if(argc==3&&std::string(argv[1])=="--write-fixture"){auto r=fixture();OutputSamplingSpec spec;spec.mode=OutputSamplingMode::StepStride;spec.stride=3;spec.target_samples=170;write_native_record(fs::u8path(argv[2]),r,spec,false);return 0;}
        if(argc==3&&std::string(argv[1])=="--write-sampled-fixture"){auto r=fixture(true);OutputSamplingSpec spec;spec.mode=OutputSamplingMode::Interval;spec.interval_s=.0002505;spec.target_samples=300;write_native_record_sampled(fs::u8path(argv[2]),r,spec,false);return 0;}
        directory=fs::temp_directory_path()/("wave3d-native-record-"+std::to_string(std::chrono::high_resolution_clock::now().time_since_epoch().count()));owned=fs::create_directory(directory);check(owned,"Temporary fixture directory already exists");
        native_checks(directory);corruption_checks(directory);sampled_checks(directory);storage_preflight_checks();cleanup();std::cout<<"PASS W3DR native IEEE bits, binary64 clocks/geometry, provenance, CRC32, exact storage preflight and streamed resampling\n";return 0;
    }catch(const std::exception& e){try{cleanup();}catch(...){}std::cerr<<"Native record test failed: "<<e.what()<<'\n';return 1;}}
