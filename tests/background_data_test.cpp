#include "workbench/background_data.hpp"
#include <chrono>
#include <cstring>
#include <fstream>
#include <iostream>
#include <type_traits>

namespace fs=std::filesystem;
using namespace workbench;
namespace {
void check(bool condition,const char* message){if(!condition)throw std::runtime_error(message);}
template<class T>bool same(T a,T b){return std::memcmp(&a,&b,sizeof(T))==0;}
template<class T,class=void>struct CanBorrow:std::false_type{};
template<class T>struct CanBorrow<T,std::void_t<decltype(borrow_record(std::declval<T>()))>>:std::true_type{};
static_assert(CanBorrow<const Record&>::value&&!CanBorrow<Record&&>::value&&!CanBorrow<const Record&&>::value,"Borrowing must require a live lvalue owner");
struct Fixtures {
    fs::path directory;std::vector<fs::path> owned;
    Fixtures(){directory=fs::temp_directory_path()/("wave3d-background-data-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        check(fs::create_directory(directory),"Cannot create exclusive background-data fixture directory");}
    fs::path file(const std::string& name){auto result=directory/name;owned.push_back(result);auto partial=result;partial+=L".part";owned.push_back(partial);return result;}
    fs::path prefix(const std::string& name){auto result=file(name);for(const auto* mode:{"","_resampled"}){
        for(const auto* suffix:{"_Vx.sgy","_Vy.sgy","_Vz.sgy",".geometry.csv",".sampling.csv"})file(name+mode+suffix);}return result;}
    void cleanup(){for(const auto& path:owned){std::error_code error;fs::remove(path,error);if(error)throw std::runtime_error("Cannot remove owned background-data fixture");}
        std::error_code error;fs::remove(directory,error);if(error||fs::exists(directory))throw std::runtime_error("Background-data fixture directory was not emptied");}
    ~Fixtures(){try{cleanup();}catch(const std::exception& error){std::cerr<<error.what()<<'\n';}}
};
Record fixture(){
    Record r;r.grid={32,24,32,10,12.5,8,6,{6,7},{8,9},{0,12}};r.samples=17;r.dt=.00025;r.first_time=r.dt;
    r.positions={{10.125,15.25,12.75},{25.5,30.125,10.25},{70.25,35.75,15.5}};
    r.source.physical_location={155.125,115.25,90.5};r.source.storage_location={30.5,40.75,12.25};r.source.origin_time_s=-.0125;
    r.source.moment={1e11,2e11,-3e11,4.5e10,-5.5e10,6.5e10};r.source.wavelet={20,.06,1.25};
    r.trace_ids={-3,17,405};r.trace_first_times.assign(3,r.dt);r.trace_intervals.assign(3,r.dt);
    r.world_origin={5000.125,-4000.25};r.cmp_bin={10.25,20.5};r.cmp_indices={{{2,3}},{{4,5}},{{6,7}}};
    r.shot_id=41;r.energy_source_id=93;r.shot_index_x=2;r.shot_index_y=3;r.segy_revision=1;r.segy_format=5;
    r.component_name="Velocity original";r.amplitude_unit="m/s";
    r.output_sampling.mode=OutputSamplingMode::StepStride;r.output_sampling.stride=3;r.output_sampling.target_samples=5;
    for(int c=0;c<3;++c){r.values[c].resize(r.positions.size()*r.samples);for(std::size_t receiver=0;receiver<r.positions.size();++receiver)
        for(std::size_t sample=0;sample<r.samples;++sample)r.values[c][receiver*r.samples+sample]=float(c*1000+receiver*100+sample)+.125f;}
    return r;
}
void compare_sampling(const OutputSamplingSpec& a,const OutputSamplingSpec& b){check(a.mode==b.mode&&a.stride==b.stride&&same(a.interval_s,b.interval_s)&&a.target_samples==b.target_samples,"Output sampling provenance changed");}
void compare_metadata(const Record& a,const Record& b){
    check(wave3d::same_grid_geometry(a.grid,b.grid),"Borrow lost grid geometry/boundaries/spacing");
    check(same(a.dt,b.dt)&&same(a.first_time,b.first_time)&&a.component_mask==b.component_mask&&a.samples==b.samples,"Borrow lost record clock/mask/count");
    check(a.positions.size()==b.positions.size(),"Borrow lost receiver geometry");
    for(std::size_t i=0;i<a.positions.size();++i)check(same(a.positions[i].x_m,b.positions[i].x_m)&&same(a.positions[i].y_m,b.positions[i].y_m)&&same(a.positions[i].z_m,b.positions[i].z_m),"Borrow changed binary64 receiver geometry");
    const auto& s=a.source;const auto& t=b.source;
    const double sa[]{s.physical_location.x_m,s.physical_location.y_m,s.physical_location.z_m,s.storage_location.x,s.storage_location.y,s.storage_location.z,s.origin_time_s,
        s.moment.m_xx_nm,s.moment.m_yy_nm,s.moment.m_zz_nm,s.moment.m_xy_nm,s.moment.m_xz_nm,s.moment.m_yz_nm,
        s.wavelet.dominant_frequency_hz,s.wavelet.peak_delay_s,s.wavelet.peak_rate_s_inv};
    const double sb[]{t.physical_location.x_m,t.physical_location.y_m,t.physical_location.z_m,t.storage_location.x,t.storage_location.y,t.storage_location.z,t.origin_time_s,
        t.moment.m_xx_nm,t.moment.m_yy_nm,t.moment.m_zz_nm,t.moment.m_xy_nm,t.moment.m_xz_nm,t.moment.m_yz_nm,
        t.wavelet.dominant_frequency_hz,t.wavelet.peak_delay_s,t.wavelet.peak_rate_s_inv};
    for(std::size_t i=0;i<std::size(sa);++i)check(same(sa[i],sb[i]),"Borrow lost source geometry/tensor/wavelet");
    check(a.trace_ids==b.trace_ids&&a.trace_first_times==b.trace_first_times&&a.trace_intervals==b.trace_intervals,"Borrow lost per-trace IDs/clocks");
    check(a.component_known==b.component_known&&a.amplitude_unit_known==b.amplitude_unit_known&&a.uniform_time==b.uniform_time&&
        a.component_name==b.component_name&&a.amplitude_unit==b.amplitude_unit&&a.amplitude_unit_code==b.amplitude_unit_code&&a.segy_revision==b.segy_revision&&a.segy_format==b.segy_format,"Borrow lost names/known flags/SEG-Y metadata");
    check(a.shot_id==b.shot_id&&a.energy_source_id==b.energy_source_id&&a.coordinates_in_metres==b.coordinates_in_metres&&a.world_origin==b.world_origin&&a.cmp_bin==b.cmp_bin&&
        a.cmp_indices==b.cmp_indices&&a.shot_index_x==b.shot_index_x&&a.shot_index_y==b.shot_index_y,"Borrow lost survey/world/CMP metadata");
    compare_sampling(a.output_sampling,b.output_sampling);check(a.source_complete==b.source_complete,"Borrow lost completion provenance");
}
void compare_samples(const Record& a,const Record& b){
    check(a.samples==b.samples&&a.positions.size()==b.positions.size()&&a.component_mask==b.component_mask,"Record file changed sample dimensions");
    for(int c=0;c<3;++c)if(a.component_mask&(1u<<c))for(std::size_t receiver=0;receiver<a.positions.size();++receiver)for(std::size_t sample=0;sample<a.samples;++sample)
        check(same(record_sample(a,c,receiver,sample),record_sample(b,c,receiver,sample)),"Record file changed sample bits");
}
void check_borrow(const Record& source,const Record& borrowed){
    compare_metadata(source,borrowed);check(borrowed.storage_stride==(source.storage_stride?source.storage_stride:source.samples),"Borrow lost actual archive stride");
    for(int c=0;c<3;++c){check(borrowed.values[c].empty()&&borrowed.values[c].capacity()==0,"Borrow allocated/copied a waveform vector");
        check(borrowed.views[c]==&record_values(source,c)&&&record_values(borrowed,c)==&record_values(source,c),"Borrow does not reference the ultimate existing vector");}
}
void borrow_checks(){
    auto r=fixture();r.source_complete=true;r.uniform_time=false;r.component_known=false;r.amplitude_unit_known=false;r.coordinates_in_metres=false;r.amplitude_unit_code=-1;
    r.component_name="Unknown component with full metadata";r.amplitude_unit="unknown amplitude";r.trace_first_times[1]=-.001234567891;r.trace_intervals[2]=.000250000001;
    r.output_sampling.mode=OutputSamplingMode::Interval;r.output_sampling.interval_s=.0003505;
    const auto pointers=std::array<const float*,3>{r.values[0].data(),r.values[1].data(),r.values[2].data()};
    auto borrowed=borrow_record(r);check_borrow(r,borrowed);compare_samples(r,borrowed);
    const auto nested=[&](){const auto intermediate=borrow_record(r);return borrow_record(intermediate);}();check_borrow(r,nested);compare_samples(r,nested);
    for(int c=0;c<3;++c)check(r.values[c].data()==pointers[c],"Borrow moved/reallocated source waveform ownership");
    r.first_time=std::numeric_limits<double>::quiet_NaN();const auto no_origin=borrow_record(r);check_borrow(r,no_origin);check(record_first_time(no_origin)==r.dt,"Borrow changed unspecified-origin clock fallback");
    auto padded=fixture();constexpr std::size_t stride=8192;std::array<std::vector<float>,3> archive;
    for(int c=0;c<3;++c){archive[c].assign(padded.positions.size()*stride,-999);for(std::size_t receiver=0;receiver<padded.positions.size();++receiver)
        std::copy_n(padded.values[c].data()+receiver*padded.samples,padded.samples,archive[c].data()+receiver*stride);padded.values[c].clear();padded.values[c].shrink_to_fit();padded.views[c]=&archive[c];}
    padded.storage_stride=stride;const auto padded_borrow=borrow_record(padded);check_borrow(padded,padded_borrow);compare_samples(padded,padded_borrow);
    auto single=fixture();single.component_mask=4;single.values[0].clear();single.values[1].clear();const auto partial=borrow_record(single);check_borrow(single,partial);compare_samples(single,partial);
    Record planned;planned.samples=std::numeric_limits<std::size_t>::max()/8;planned.storage_stride=std::numeric_limits<std::size_t>::max()/4;
    const auto huge=borrow_record(planned);check_borrow(planned,huge); // No waveform allocation or traversal, even for a planned huge stride.
    auto excessive=fixture();excessive.component_name.assign(native_metadata_budget+1,'x');bool threw=false;
    try{(void)borrow_record(excessive);}catch(const std::length_error&){threw=true;}check(threw,"Borrow copied unbounded metadata");
}
void file_checks(Fixtures& fixtures){
    auto source=fixture();const auto borrowed=borrow_record(source);const auto spec=source.output_sampling;
    const auto raw=fixtures.file("RAW.W3DR");write_record_file(raw,borrowed,spec,true,RecordFileKind::RawW3dr);
    const auto loaded=read_record_file(raw);compare_samples(source,loaded.record);
    check(loaded.provenance.known&&!loaded.provenance.resampled&&loaded.provenance.source_complete&&loaded.provenance.output_complete&&
        same(loaded.provenance.original_dt,source.dt)&&same(loaded.provenance.original_first_time,source.first_time)&&loaded.provenance.original_samples==source.samples&&
        loaded.provenance.interpolation=="none (native samples copied)","Raw W3DR import lost native provenance");
    compare_sampling(spec,loaded.provenance.output_sampling);compare_sampling(spec,loaded.record.output_sampling);check(loaded.record.source_complete,"Raw W3DR outer completion was not restored to Record");
    const auto sampled=fixtures.file("sampled.w3dr");write_record_file(sampled,borrowed,spec,false,RecordFileKind::SampledW3dr);const auto output=read_record_file(sampled);
    check(output.provenance.known&&output.provenance.resampled&&!output.provenance.source_complete&&output.provenance.output_complete&&output.record.samples==5&&
        output.provenance.original_samples==source.samples&&same(output.provenance.original_dt,source.dt)&&same(output.record.dt,source.dt*3)&&same(output.record.first_time,source.dt),"Resampled W3DR import changed source/output clocks or completion");
    compare_sampling(spec,output.record.output_sampling);check(!output.record.source_complete,"Resampled W3DR outer completion was not restored");
    for(int c=0;c<3;++c)for(std::size_t receiver=0;receiver<source.positions.size();++receiver)for(std::size_t j=0;j<5;++j)
        check(same(record_sample(output.record,c,receiver,j),record_sample(source,c,receiver,j*3)),"Sampled helper changed exact native hits");
    const auto recovery=fixtures.file("history.recovery-cache");write_record_file(recovery,borrowed,spec,true,RecordFileKind::RawW3dr);
    const auto restored=read_recovery_record(recovery);compare_samples(source,restored);compare_sampling(spec,restored.output_sampling);check(restored.source_complete,"Recovery lost native outer completion");
    auto one=fixture();one.component_mask=4;one.values[0].clear();one.values[1].clear();const auto one_borrowed=borrow_record(one);
    const auto prefix=fixtures.prefix("segy");write_record_file(prefix,one_borrowed,{},true,RecordFileKind::RawSegy);auto segy_path=prefix;segy_path+=L"_Vz.sgy";
    const auto segy=read_record_file(segy_path);compare_samples(one,segy.record);check(!segy.provenance.known,"SEG-Y import invented W3DR provenance");
    const auto sampled_prefix=fixtures.prefix("segy-sampled");write_record_file(sampled_prefix,one_borrowed,spec,true,RecordFileKind::SampledSegy);
    auto sampled_segy_path=sampled_prefix;sampled_segy_path+=L"_resampled_Vz.sgy";const auto sampled_segy=read_record_file(sampled_segy_path);
    check(sampled_segy.record.samples==5&&same(sampled_segy.record.dt,.00075)&&!sampled_segy.provenance.known,"Sampled SEG-Y helper changed existing suffix/clock rules");
    for(std::size_t receiver=0;receiver<one.positions.size();++receiver)for(std::size_t sample=0;sample<5;++sample)
        check(same(record_sample(sampled_segy.record,2,receiver,sample),record_sample(one,2,receiver,sample*3)),"Sampled SEG-Y helper changed exact hits");
    bool rejected=false;try{write_record_file(fixtures.file("invalid-kind"),borrowed,spec,true,static_cast<RecordFileKind>(99));}catch(const std::invalid_argument&){rejected=true;}
    check(rejected,"Unknown output kind was accepted");
}
}
int main(){try{Fixtures fixtures;borrow_checks();file_checks(fixtures);fixtures.cleanup();check(!fs::exists(fixtures.directory),"Background-data fixtures remained");
    std::cout<<"Background record borrowing/provenance checks passed\n";return 0;
}catch(const std::exception& error){std::cerr<<"Background data test: "<<error.what()<<'\n';return 1;}}
