#include "workbench/model.hpp"
#include "workbench/segy_codec.hpp"
#include <array>
#include <chrono>
#include <cstring>
#include <fstream>
#include <iostream>

namespace fs=std::filesystem;
using namespace workbench;
namespace {
void check(bool value,const char* message){if(!value)throw std::runtime_error(message);}
template<class F>void rejects(F&& action){bool threw=false;try{action();}catch(const std::exception&){threw=true;}check(threw,"Unsupported SEG-Y request was accepted");}
bool same(float a,float b){return std::memcmp(&a,&b,4)==0;}
void word(std::vector<unsigned char>& b,std::size_t p,std::uint32_t value,int bytes){for(int i=0;i<bytes;++i)b[p+i]=static_cast<unsigned char>(value>>(8*(bytes-i-1)));}
std::uint32_t network(const std::vector<unsigned char>& b,std::size_t p,int bytes){std::uint32_t value=0;for(int i=0;i<bytes;++i)value=value*256+b.at(p+i);return value;}
std::vector<unsigned char> bytes(const fs::path& path){std::ifstream f(path,std::ios::binary);return {std::istreambuf_iterator<char>(f),{}};}
void save(const fs::path& path,const std::vector<unsigned char>& b){std::ofstream f(path,std::ios::binary);f.write(reinterpret_cast<const char*>(b.data()),std::streamsize(b.size()));check(bool(f),"Fixture write failed");}
struct Fixture {
    int format=5,revision=1,extended=0;
    std::vector<std::uint32_t> patterns;
    std::vector<unsigned char> data;
    int width()const{return format==3?2:format==8?1:4;}
    std::size_t trace(std::size_t i)const{return 3600+std::size_t(extended)*3200+i*(240+width()*patterns.size());}
    Fixture(int f,std::vector<std::uint32_t> p,int rev=1,int ext=0):format(f),revision(rev),extended(ext),patterns(std::move(p)){
        data.resize(3600+ext*3200+2*(240+width()*patterns.size()));std::fill_n(data.begin(),3200,' ');
        word(data,3216,250,2);word(data,3220,std::uint32_t(patterns.size()),2);word(data,3224,format,2);word(data,3254,1,2);
        word(data,3500,revision?0x100:0,2);word(data,3502,1,2);word(data,3504,extended,2);
        for(int i=0;i<2;++i){const auto h=trace(i);word(data,h+8,7,4);word(data,h+12,i?std::uint32_t(-3):17,4);word(data,h+16,91,4);
            word(data,h+28,14,2);word(data,h+40,std::uint32_t(-12750),4);word(data,h+44,std::uint32_t(-10000),4);word(data,h+48,2500,4);
            word(data,h+68,std::uint16_t(-1000),2);word(data,h+70,std::uint16_t(-1000),2);word(data,h+72,20000,4);word(data,h+76,30000,4);
            word(data,h+80,10125+1000*i,4);word(data,h+84,40000,4);word(data,h+88,1,2);word(data,h+108,2500,2);
            word(data,h+114,std::uint32_t(patterns.size()),2);word(data,h+116,250,2);word(data,h+202,6,2);word(data,h+214,std::uint16_t(-10000),2);
            for(std::size_t s=0;s<patterns.size();++s)word(data,h+240+s*width(),patterns[s],width());}
    }
    Record read(const fs::path& directory,const char* name="fixture.sgy")const{const auto p=directory/name;save(p,data);return read_segy(p);}
};
void encoding_checks(const fs::path& dir){
    struct Case {int format;std::vector<std::uint32_t> bits;std::vector<float> values;};
    const std::vector<Case> cases{
        {1,{0x00000000u,0x80000000u,0x41100000u,0xc1200000u,0x40800000u,0x42100000u},{0.f,-0.f,1.f,-2.f,.5f,16.f}},
        {2,{0,1,0xffffffffu,0x7fffffffu,0x80000000u},{0,1,-1,2147483648.f,-2147483648.f}},
        {3,{0,1,0xffffu,0x7fffu,0x8000u},{0,1,-1,32767,-32768}},
        {5,{0x80000000u,0x3f800001u,0x00000001u,0x7f7fffffu,0xff7fffffu},{-0.f,1.00000011920928955078125f,std::numeric_limits<float>::denorm_min(),std::numeric_limits<float>::max(),-std::numeric_limits<float>::max()}},
        {8,{0,1,0xffu,0x7fu,0x80u},{0,1,-1,127,-128}}};
    for(const auto& c:cases){Fixture f(c.format,c.bits);const auto r=f.read(dir);
        check(r.component_mask==1&&r.values[1].empty()&&r.values[2].empty()&&r.values[0].size()==2*c.bits.size(),"Import allocated more than its actual component");
        for(std::size_t i=0;i<r.values[0].size();++i)check(same(r.values[0][i],c.values[i%c.values.size()]),"Fixed sample decoding fixture mismatch");
        check(r.segy_revision==1&&r.segy_format==c.format&&r.component_known&&r.component_name=="Vx"&&r.amplitude_unit=="m/s","Import encoding/component metadata mismatch");
        check(r.trace_ids==std::vector<std::int32_t>{17,-3}&&r.shot_id==7&&r.energy_source_id==91,"Trace and shot IDs were not preserved");
        check(r.positions[0].x_m==10.125&&r.positions[0].z_m==12.75&&r.source.physical_location.z_m==12.5,"Coordinate/depth scalar mismatch");
    }
    Fixture extended(5,{0x3f800000},1,2);check(extended.read(dir).samples==1,"Known extended text headers were not skipped");
    Fixture rev0(2,{1,0xffffffffu},0);word(rev0.data,3504,0xffff,2);word(rev0.data,rev0.trace(1)+214,1234,2);
    const auto old=rev0.read(dir);check(old.segy_revision==0&&old.uniform_time&&old.first_time==2.5&&!old.amplitude_unit_known,"rev0 interpreted rev1-only metadata");
    Fixture fallback(5,{0x3f800000});for(int i=0;i<2;++i){word(fallback.data,fallback.trace(i)+114,0,2);word(fallback.data,fallback.trace(i)+116,0,2);}
    check(fallback.read(dir).samples==1,"Zero trace clock did not use the binary header");
    Fixture trace_clock(5,{0x3f800000});word(trace_clock.data,3216,0,2);word(trace_clock.data,3220,0,2);
    check(trace_clock.read(dir).dt==.00025,"Missing binary clock did not use the trace header");
}
void metadata_checks(const fs::path& dir){
    const auto legacy_text=[](Fixture& f,const char* component){
        const std::string line="C01 Wave3D staggered elastic velocities in m/s; x=east y=north z=down";
        std::copy(line.begin(),line.end(),f.data.begin());
        const std::string second=std::string("C02 COMPONENT ")+component+"; first sample from delay time and time scalar";
        std::copy(second.begin(),second.end(),f.data.begin()+80);
    };
    Fixture standard(5,{0x3f800000});legacy_text(standard,"Vz");for(int i=0;i<2;++i)word(standard.data,standard.trace(i)+202,1,2);
    const auto authoritative=standard.read(dir);check(authoritative.component_mask==1&&authoritative.component_name=="Vx"&&authoritative.amplitude_unit=="Pa","Text overrode standard component/unit headers");
    Fixture legacy(5,{0x3f800000});legacy_text(legacy,"Vy");for(int i=0;i<2;++i){word(legacy.data,legacy.trace(i)+28,1,2);word(legacy.data,legacy.trace(i)+202,0,2);}
    const auto restored=legacy.read(dir);check(restored.component_mask==2&&restored.component_name=="Vy"&&restored.amplitude_unit_code==6,"Explicit old Wave3D metadata was not recovered");
    Fixture unknown=legacy;std::fill_n(unknown.data.begin(),80,' ');const auto unmapped=unknown.read(dir);
    check(!unmapped.component_known&&!unmapped.amplitude_unit_known&&unmapped.component_mask==1&&unmapped.component_name=="Unknown"&&unmapped.amplitude_unit=="Unknown","Unknown amplitudes were mislabeled as velocity");
    rejects([&]{write_segy(dir/"unknown",unmapped);});
    Fixture other=standard;for(int i=0;i<2;++i)word(other.data,other.trace(i)+202,0xffff,2);
    check(!other.read(dir).amplitude_unit_known,"Other amplitude units were relabeled as SI velocity");
    Fixture mixed(5,{0x3f800000});word(mixed.data,3502,0,2);word(mixed.data,mixed.trace(1)+116,500,2);word(mixed.data,mixed.trace(1)+108,3000,2);
    const auto clocks=mixed.read(dir);check(!clocks.uniform_time&&clocks.trace_intervals==std::vector<double>{.00025,.0005}&&clocks.trace_first_times[0]!=clocks.trace_first_times[1],"Per-trace clocks were flattened");
    rejects([&]{write_segy(dir/"mixed_time",clocks);});
    Fixture feet(5,{0x3f800000});word(feet.data,3254,2,2);const auto metres=feet.read(dir);
    check(metres.coordinates_in_metres&&std::abs(metres.positions[0].x_m-10.125*.3048)<1e-12&&std::abs(metres.source.physical_location.z_m-12.5*.3048)<1e-12,"Feet were not converted to metres");
    Fixture uncertain(5,{0x3f800000});word(uncertain.data,3254,0,2);const auto file_coordinates=uncertain.read(dir);
    check(!file_coordinates.coordinates_in_metres,"Unknown length units were labeled metres");rejects([&]{write_segy(dir/"unknown_coordinates",file_coordinates);});
}
void rejection_checks(const fs::path& dir){
    const Fixture good(5,{0x3f800000u,0x40000000u});
    const auto bad=[&](std::size_t offset,std::uint32_t value,int width){auto f=good;word(f.data,offset,value,width);rejects([&]{(void)f.read(dir);});};
    bad(3500,0x200,2);bad(3224,4,2);bad(3502,2,2);bad(3504,0xffff,2);bad(3504,4,2);
    bad(good.trace(1)+8,8,4);bad(good.trace(1)+16,92,4);bad(good.trace(1)+72,1,4);bad(good.trace(1)+48,1,4);
    bad(good.trace(1)+28,12,2);bad(good.trace(1)+202,1,2);bad(good.trace(1)+88,3,2);bad(good.trace(1)+114,1,2);
    bad(good.trace(1)+116,500,2);bad(good.trace(0)+240,0x7f800000u,4);bad(good.trace(0)+240,0x7fc00000u,4);
    {auto f=good;f.data.pop_back();rejects([&]{(void)f.read(dir);});}
    {auto f=good;f.data.resize(3500);rejects([&]{(void)f.read(dir);});}
    {Fixture f(1,{0x7fffffffu});rejects([&]{(void)f.read(dir);});}
    {const unsigned char x[4]{};rejects([&]{(void)segy::decode(x,7);});}
}
void writer_checks(const fs::path& dir){
    Fixture f(5,{0x80000000u,0x3f800001u,0x00000001u,0x7f7fffffu});auto r=f.read(dir);
    write_segy(dir/"roundtrip",r);const auto file=dir/"roundtrip_Vx.sgy";const auto written=bytes(file);const auto again=read_segy(file);
    check(network(written,3600+28,2)==14&&network(written,3600+202,2)==6&&network(written,3500,2)==0x100,"Writer lacks standard component/unit/revision headers");
    check(std::memcmp(r.values[0].data(),again.values[0].data(),r.values[0].size()*sizeof(float))==0&&again.first_time==r.first_time&&again.trace_ids==r.trace_ids,"IEEE roundtrip changed sample bits, origin or IDs");
    check(again.shot_id==r.shot_id&&again.energy_source_id==r.energy_source_id&&again.source.physical_location.z_m==r.source.physical_location.z_m,"Writer lost shot/source metadata");
    rejects([&]{write_segy(dir/"roundtrip",r);});check(bytes(file)==written,"Existing output was overwritten");
    {std::ofstream keep(dir/"rollback_Vy.sgy");keep<<"existing";}r.component_mask=7;r.values[1]=r.values[0];r.values[2]=r.values[0];
    rejects([&]{write_segy(dir/"rollback",r);});check(!fs::exists(dir/"rollback_Vx.sgy")&&fs::file_size(dir/"rollback_Vy.sgy")==8,"Writer rollback removed user output or retained partial components");
    r.component_mask=1;r.amplitude_unit_code=1;r.amplitude_unit="Pa";write_segy(dir/"pressure_unit",r);
    check(read_segy(dir/"pressure_unit_Vx.sgy").amplitude_unit=="Pa","Known non-velocity amplitude unit was lost");
    r.trace_intervals[1]=.001;rejects([&]{write_segy(dir/"inconsistent_clock",r);});
    r.trace_intervals.clear();r.trace_first_times.clear();r.dt=double(.2f)*1e-3;r.first_time=r.dt;
    const auto actual_dt=r.dt;rejects([&]{write_segy(dir/"float_clock_cannot_round",r);});check(r.dt==actual_dt,"Rejected export changed the native dt");
    r.dt=.00025;r.first_time=r.dt;r.amplitude_unit_code=6;r.amplitude_unit="m/s";r.world_origin={500000,4000000};r.cmp_indices={{{2,3}},{{4,5}}};
    write_segy(dir/"world",r);const auto world_bytes=bytes(dir/"world_Vx.sgy");const auto world=read_segy(dir/"world_Vx.sgy");
    check(network(world_bytes,3600+70,2)==std::uint16_t(-100),"World coordinates did not select the maximum safe decimal scale");
    check(std::abs(world.positions[0].x_m-(r.positions[0].x_m+r.world_origin[0]))<=.005001&&
          std::abs(world.positions[0].y_m-(r.positions[0].y_m+r.world_origin[1]))<=.005001,"World coordinate offset/scalar mismatch");
    check(world.cmp_indices==r.cmp_indices&&world.cmp_bin[0]==0&&world.cmp_bin[1]==0,"CMP labels were lost or unknown widths fabricated");
    check(network(world_bytes,3600+188,4)==2&&network(world_bytes,3600+192,4)==3,"Inline/crossline bin axis mismatch");
    const auto geometry_bytes=bytes(dir/"world.geometry.csv");const std::string geometry(geometry_bytes.begin(),geometry_bytes.end());
    check(geometry.find("x_local_m,y_local_m,z_local_m,x_world_m,y_world_m")!=std::string::npos&&geometry.find("500010.125")!=std::string::npos,"Geometry sidecar omitted exact local/world coordinates");
}
void streaming_checks(const fs::path& dir){
    std::vector<std::uint32_t> patterns(521);for(std::size_t i=0;i<patterns.size();++i){const float value=float(i)+.125f;std::memcpy(&patterns[i],&value,4);}
    Fixture source(5,patterns);auto r=source.read(dir);const auto before=r.values[0];
    OutputSamplingSpec requested;requested.mode=OutputSamplingMode::Interval;requested.interval_s=.000375;requested.target_samples=300;
    write_segy_sampled(dir/"stream",r,requested,false);const auto result=read_segy(dir/"stream_resampled_Vx.sgy");
    check(result.samples==300&&result.dt==.000375&&result.first_time==r.dt,"Streamed output clock mismatch");
    for(std::size_t receiver=0;receiver<2;++receiver)for(std::size_t j=0;j<result.samples;++j)
        check(result.values[0][receiver*result.samples+j]==float(j*1.5)+.125f,"Streamed block/tail interpolation mismatch");
    check(before.size()==r.values[0].size()&&!std::memcmp(before.data(),r.values[0].data(),before.size()*sizeof(float)),"Streaming changed raw history");
    const auto metadata_bytes=bytes(dir/"stream_resampled.sampling.csv");const std::string metadata(metadata_bytes.begin(),metadata_bytes.end());
    check(metadata.find("sampling_mode,interval")!=std::string::npos&&metadata.find("raw_samples,521")!=std::string::npos&&
          metadata.find("source_complete,0")!=std::string::npos&&metadata.find("output_complete,1")!=std::string::npos&&metadata.find("antialias_filter,none")!=std::string::npos,"Streamed sampling metadata is incomplete");
    requested.mode=OutputSamplingMode::StepStride;requested.stride=3;requested.target_samples=100;
    write_segy_sampled(dir/"subset",r,requested,true);const auto subset=read_segy(dir/"subset_resampled_Vx.sgy");
    for(std::size_t j=0;j<subset.samples;++j)check(same(subset.values[0][j],r.values[0][j*3]),"Streamed stride changed native bits");
    requested.target_samples=1000;rejects([&]{write_segy_sampled(dir/"not_ready",r,requested,false);});
    check(!fs::exists(dir/"not_ready_resampled_Vx.sgy"),"Incomplete target left an output file");
    requested.target_samples=100;requested.mode=OutputSamplingMode::Interval;requested.interval_s=.0002505;
    rejects([&]{write_segy_sampled(dir/"fractional_us",r,requested,true);});
    requested.interval_s=.000375;
    {std::ofstream exists(dir/"rollback_stream_resampled.sampling.csv");exists<<"keep sampling metadata";}
    rejects([&]{write_segy_sampled(dir/"rollback_stream",r,requested,true);});
    check(!fs::exists(dir/"rollback_stream_resampled_Vx.sgy")&&!fs::exists(dir/"rollback_stream_resampled.geometry.csv")&&
          fs::file_size(dir/"rollback_stream_resampled.sampling.csv")==22,"Sampling sidecar collision rollback failed");
}
}
int main(){fs::path directory;bool owned=false;
    const auto cleanup=[&]{if(owned&&fs::weakly_canonical(directory).parent_path()==fs::weakly_canonical(fs::temp_directory_path())&&!fs::is_symlink(directory))fs::remove_all(directory);};
    try{directory=fs::temp_directory_path()/("wave3d-segy-codec-"+std::to_string(std::chrono::high_resolution_clock::now().time_since_epoch().count()));
        owned=fs::create_directory(directory);check(owned,"Temporary fixture directory already exists");encoding_checks(directory);metadata_checks(directory);rejection_checks(directory);writer_checks(directory);streaming_checks(directory);
        cleanup();std::cout<<"PASS SEG-Y rev0/1 codecs, headers, identities, units, per-trace clocks, bounded import and rollback\n";return 0;
    }catch(const std::exception& e){try{cleanup();}catch(...){}std::cerr<<"SEG-Y codec test failed: "<<e.what()<<'\n';return 1;}}
