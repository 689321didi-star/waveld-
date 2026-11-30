#include "workbench/model.hpp"
#include "workbench/native_record.hpp"
#include "workbench/operation.hpp"
#include <array>
#include <chrono>
#include <cstring>
#include <fstream>
#include <iostream>
#include <utility>

namespace fs=std::filesystem;
using namespace workbench;
namespace {
void check(bool condition,const char* message){if(!condition)throw std::runtime_error(message);}
std::uint32_t bits(float value){std::uint32_t result;std::memcpy(&result,&value,4);return result;}
void hash_bytes(std::uint64_t& hash,const void* memory,std::size_t bytes){
    const auto* data=static_cast<const unsigned char*>(memory);
    for(std::size_t i=0;i<bytes;++i){hash^=data[i];hash*=1099511628211ull;}
}
std::uint64_t record_hash(const Record& r){
    std::uint64_t hash=1469598103934665603ull;
    hash_bytes(hash,&r.dt,sizeof(r.dt));hash_bytes(hash,&r.first_time,sizeof(r.first_time));
    hash_bytes(hash,&r.samples,sizeof(r.samples));hash_bytes(hash,&r.component_mask,sizeof(r.component_mask));
    for(const auto& p:r.positions){hash_bytes(hash,&p.x_m,8);hash_bytes(hash,&p.y_m,8);hash_bytes(hash,&p.z_m,8);}
    for(int component=0;component<3;++component)if(r.component_mask&(1u<<component)){
        const auto& values=record_values(r,component);hash_bytes(hash,values.data(),values.size()*sizeof(float));}
    return hash;
}
std::uint64_t file_hash(const fs::path& path){
    std::ifstream in(path,std::ios::binary);check(bool(in),"Cannot inspect a fixture file");
    std::array<char,4096> buffer{};std::uint64_t hash=1469598103934665603ull;
    while(in){in.read(buffer.data(),std::streamsize(buffer.size()));hash_bytes(hash,buffer.data(),std::size_t(in.gcount()));}
    check(in.eof(),"Fixture inspection failed");return hash;
}
fs::path appended(fs::path path,const std::string& suffix){path+=suffix;return path;}
bool part_exists(const fs::path& path){return fs::exists(appended(path,".part"));}
void no_output(const fs::path& path){check(!fs::exists(path)&&!part_exists(path),"Cancelled operation retained an output or .part");}
void no_segy_group(const fs::path& prefix,bool sampled=false){
    const auto actual=sampled?appended(prefix,"_resampled"):prefix;
    for(const char* suffix:{"_Vx.sgy","_Vy.sgy","_Vz.sgy",".geometry.csv",".sampling.csv"})no_output(appended(actual,suffix));
}
Record fixture(){
    Record r;r.grid.nx=32;r.grid.ny=24;r.grid.nz=32;r.grid.halo=6;r.grid.dx_m=r.grid.dy_m=r.grid.dz_m=10;
    r.grid.x_boundary={6,6};r.grid.y_boundary={6,6};r.grid.z_boundary={0,6};
    r.dt=.00025;r.first_time=r.dt;r.samples=8193;r.source.physical_location={155.125,115.25,90.5};
    r.source.storage_location={30.5,40.75,12.25};r.source.moment.m_xx_nm=1e11;
    for(int receiver=0;receiver<6;++receiver){r.positions.push_back({10.125+receiver*12.5,40.25,15.5});r.trace_ids.push_back(100+receiver);r.cmp_indices.push_back({1,receiver+1});}
    r.trace_first_times.assign(r.positions.size(),r.first_time);r.trace_intervals.assign(r.positions.size(),r.dt);
    for(int component=0;component<3;++component){auto& values=r.values[component];values.resize(r.positions.size()*r.samples);
        for(std::size_t receiver=0;receiver<r.positions.size();++receiver)for(std::size_t sample=0;sample<r.samples;++sample)
            values[receiver*r.samples+sample]=float(100000*(component+1)+10000*receiver+sample)*.125f;
        const std::uint32_t special[]{0x80000000u,0x00000001u,0x3f800001u};
        for(std::size_t i=0;i<std::size(special);++i)std::memcpy(&values[i],&special[i],4);}
    return r;
}
Record retained_record(){Record r;r.dt=.125;r.first_time=.375;r.samples=2;r.component_mask=4;r.positions={{1.25,2.5,3.75}};r.values[2]={-0.f,42.125f};return r;}
template<class Predicate,class Action>void cancel_when(Predicate predicate,Action action){
    OperationControl* operation=nullptr;bool reached=false;
    OperationControl control([&](const OperationProgress& progress){
        check(!progress.total||progress.completed<=progress.total,"Progress exceeds its declared total");
        if(predicate(progress)){reached=true;operation->request_cancel();}});
    operation=&control;OperationScope scope(control);bool cancelled=false;
    try{action();}catch(const OperationCancelled&){cancelled=true;}
    check(reached&&cancelled,"Requested checkpoint was not reached or did not cancel");
}
template<class Action>void rejects(Action action){bool rejected=false;try{action();}catch(const std::exception&){rejected=true;}check(rejected,"Existing output was unexpectedly accepted");}
void native_checks(const fs::path& directory,const Record& r){
    const auto original_hash=record_hash(r);const auto raw=directory/"committed_raw.w3dr";
    // No observer may be invoked after the successful rename boundary.
    std::size_t checkpoints=0;
    OperationControl successful([&](const OperationProgress& p){++checkpoints;check(!fs::exists(raw),"W3DR published a cancellable checkpoint after commit");
        check(!p.total||p.completed<=p.total,"Invalid successful W3DR progress");});
    {OperationScope scope(successful);write_native_record(raw,r,{},true);}
    check(checkpoints>5&&fs::exists(raw)&&!part_exists(raw),"Successful W3DR output did not exercise progress");
    const auto raw_file_hash=file_hash(raw);const auto reread=read_native_record(raw);
    check(record_hash(reread.record)==original_hash&&reread.source_complete&&reread.record.source_complete,"Normal W3DR samples/clock/completion did not roundtrip");
    int index=0;
    for(const char* phase:{"Preparing W3DR output metadata","Writing W3DR samples","Committing W3DR output"}){
        const auto cancelled=directory/("cancel_native_"+std::to_string(index++)+".w3dr");
        cancel_when([&](const OperationProgress& p){return p.phase==phase&&(p.phase!="Writing W3DR samples"||p.completed>=65536);},
            [&]{write_native_record(cancelled,r,{},true);});
        no_output(cancelled);check(record_hash(r)==original_hash,"Cancelled native write changed the input");}
    // Cancellation discards a local candidate, never the retained caller record.
    for(const char* phase:{"Allocating W3DR metadata","Reading W3DR metadata","Decoding W3DR metadata","Allocating W3DR samples","Reading W3DR samples","W3DR record ready"}){
        auto retained=retained_record();const auto before=record_hash(retained);
        cancel_when([&](const OperationProgress& p){return p.phase==phase&&(p.phase!="Reading W3DR samples"||p.completed>=65536);},
            [&]{auto candidate=read_native_record(raw);retained=std::move(candidate.record);});
        check(record_hash(retained)==before&&file_hash(raw)==raw_file_hash,"Cancelled native read changed retained state or its source file");}
    auto retained=retained_record();const auto retained_hash=record_hash(retained);
    cancel_when([](const OperationProgress& p){return p.phase=="Allocating W3DR samples"&&p.completed>0;},
        [&]{auto candidate=read_native_record(raw);retained=std::move(candidate.record);});
    check(record_hash(retained)==retained_hash,"Post-allocation cancellation committed a partial native record");
    OutputSamplingSpec spec;spec.mode=OutputSamplingMode::StepStride;spec.stride=3;spec.target_samples=2700;
    const auto sampled=directory/"subset_resampled.w3dr";write_native_record_sampled(sampled,r,spec,true);const auto subset=read_native_record(sampled);
    check(subset.record_kind==NativeRecordKind::Resampled&&subset.record.samples==2700&&subset.original_dt==r.dt&&subset.record.dt==r.dt*3&&subset.record.first_time==r.dt,"Native subset clocks/provenance changed");
    check(subset.record.output_sampling.mode==spec.mode&&subset.record.output_sampling.stride==spec.stride&&subset.record.output_sampling.target_samples==spec.target_samples&&subset.record.source_complete,
        "W3DR Record did not retain its frozen sampling/completion metadata");
    for(int component=0;component<3;++component)for(std::size_t receiver=0;receiver<r.positions.size();++receiver)for(std::size_t j=0;j<2700;++j)
        check(bits(record_sample(subset.record,component,receiver,j))==bits(record_sample(r,component,receiver,j*3)),"Native exact subset changed sample bits");
    const auto cancelled_sampled=directory/"cancel_resampled.w3dr";
    cancel_when([](const OperationProgress& p){return p.phase=="Writing W3DR samples"&&p.completed>=65536;},
        [&]{write_native_record_sampled(cancelled_sampled,r,spec,true);});
    no_output(cancelled_sampled);check(file_hash(raw)==raw_file_hash,"Cancelling a sampled option deleted the committed raw W3DR");
    spec.mode=OutputSamplingMode::Interval;spec.interval_s=.0003755;spec.target_samples=4500;
    const auto interpolated=directory/"interval_resampled.w3dr";write_native_record_sampled(interpolated,r,spec,true);const auto interval=read_native_record(interpolated);
    check(interval.record.dt==spec.interval_s&&interval.record.first_time==r.dt&&interval.record.samples==4500&&interval.original_samples==r.samples,"Noninteger-us W3DR clock changed");
    for(std::size_t j:{std::size_t(17),std::size_t(1001),std::size_t(4499)}){
        const auto expected=float((100000.0+double(j)*spec.interval_s/r.dt)*.125);
        check(std::abs(record_sample(interval.record,0,0,j)-expected)<=2*std::numeric_limits<float>::epsilon()*std::abs(expected),"Streamed interpolation differs from the analytic ramp");}
    rejects([&]{write_native_record(raw,r);});check(file_hash(raw)==raw_file_hash,"Native overwrite refusal altered the existing file");
    auto occupied=directory/"occupied.w3dr";{std::ofstream out(appended(occupied,".part"),std::ios::binary);out<<"existing temporary";}
    const auto occupied_hash=file_hash(appended(occupied,".part"));rejects([&]{write_native_record(occupied,r);});
    check(!fs::exists(occupied)&&file_hash(appended(occupied,".part"))==occupied_hash,"Existing native .part was removed or overwritten");
    check(record_hash(r)==original_hash,"Native progress handling changed the input record");
}
void segy_checks(const fs::path& directory,const Record& r){
    const auto original_hash=record_hash(r);const auto prefix=directory/"segy_normal",final=appended(prefix,".geometry.csv");std::size_t checkpoints=0;
    const auto committed_raw=directory/"committed_raw.w3dr";const auto committed_raw_hash=file_hash(committed_raw);
    OperationControl successful([&](const OperationProgress& p){++checkpoints;check(!fs::exists(final),"SEG-Y published a cancellable checkpoint after group commit");
        check(!p.total||p.completed<=p.total,"Invalid successful SEG-Y progress");});
    {OperationScope scope(successful);write_segy(prefix,r);}
    check(checkpoints>10&&fs::exists(final),"Successful SEG-Y did not exercise progress");
    const auto vx=appended(prefix,"_Vx.sgy");const auto source_hash=file_hash(vx);const auto normal=read_segy(vx);
    check(normal.dt==r.dt&&normal.first_time==r.dt&&normal.samples==r.samples&&normal.component_mask==1,"Normal SEG-Y clock/component changed");
    for(std::size_t receiver=0;receiver<r.positions.size();++receiver)for(std::size_t j=0;j<r.samples;++j)
        check(bits(record_sample(normal,0,receiver,j))==bits(record_sample(r,0,receiver,j)),"Normal SEG-Y sample bits changed");
    for(const char* phase:{"Reading SEG-Y trace headers","Allocating SEG-Y samples","Reading SEG-Y samples"}){
        auto retained=retained_record();const auto before=record_hash(retained);
        cancel_when([&](const OperationProgress& p){return p.phase==phase&&(p.phase=="Allocating SEG-Y samples"||p.completed>=2);},
            [&]{auto candidate=read_segy(vx);retained=std::move(candidate);});
        check(record_hash(retained)==before&&file_hash(vx)==source_hash,"Cancelled SEG-Y read changed retained state or source");}
    cancel_when([](const OperationProgress& p){return p.phase=="Allocating SEG-Y samples"&&p.completed>0;},[&]{(void)read_segy(vx);});
    const auto cancelled=directory/"cancel_segy";bool first_committed=false;
    const auto component_bytes=std::uint64_t(r.positions.size())*r.samples*4;
    cancel_when([&](const OperationProgress& p){if(p.phase=="Writing SEG-Y samples"&&p.completed>component_bytes){first_committed=fs::exists(appended(cancelled,"_Vx.sgy"));return true;}return false;},
        [&]{write_segy(cancelled,r);});
    check(first_committed,"SEG-Y cancellation did not exercise rollback of an already-created group member");no_segy_group(cancelled);
    std::size_t commits=0;const auto late=directory/"cancel_geometry_commit";
    cancel_when([&](const OperationProgress& p){return p.phase=="Committing record output"&&++commits==4;},[&]{write_segy(late,r);});
    no_segy_group(late);
    OutputSamplingSpec spec;spec.mode=OutputSamplingMode::StepStride;spec.stride=3;spec.target_samples=2700;
    const auto sampled=directory/"segy_sampled";write_segy_sampled(sampled,r,spec,true);
    const auto subset=read_segy(appended(sampled,"_resampled_Vx.sgy"));
    check(subset.samples==2700&&subset.dt==r.dt*3&&subset.first_time==r.dt,"Sampled SEG-Y clock changed");
    for(std::size_t receiver=0;receiver<r.positions.size();++receiver)for(std::size_t j=0;j<2700;++j)
        check(bits(record_sample(subset,0,receiver,j))==bits(record_sample(r,0,receiver,j*3)),"Sampled SEG-Y exact hit changed bits");
    const auto cancelled_sample_blocks=directory/"cancel_sampled_blocks";
    cancel_when([](const OperationProgress& p){return p.phase=="Writing SEG-Y samples"&&p.completed>0;},[&]{write_segy_sampled(cancelled_sample_blocks,r,spec,true);});
    no_segy_group(cancelled_sample_blocks,true);
    commits=0;const auto cancelled_sampled=directory/"cancel_sampled_group";
    cancel_when([&](const OperationProgress& p){return p.phase=="Committing record output"&&++commits==5;},[&]{write_segy_sampled(cancelled_sampled,r,spec,true);});
    no_segy_group(cancelled_sampled,true);
    check(file_hash(committed_raw)==committed_raw_hash,"Cancelling compatible SEG-Y output deleted the successful raw W3DR");
    const auto cancelled_geometry=directory/"cancel_geometry.csv";
    cancel_when([](const OperationProgress& p){return p.phase=="Writing record geometry"&&p.completed==1;},[&]{write_geometry(cancelled_geometry,r);});
    no_output(cancelled_geometry);
    rejects([&]{write_segy(prefix,r);});check(file_hash(vx)==source_hash,"SEG-Y overwrite refusal altered an existing component");
    check(record_hash(r)==original_hash,"SEG-Y progress/cancellation changed the input record");
}
}
int main(){fs::path directory;bool owned=false;
    const auto cleanup=[&]{if(owned&&fs::weakly_canonical(directory).parent_path()==fs::weakly_canonical(fs::temp_directory_path())&&!fs::is_symlink(directory))fs::remove_all(directory);};
    try{directory=fs::temp_directory_path()/("wave3d-record-operation-"+std::to_string(std::chrono::high_resolution_clock::now().time_since_epoch().count()));
        owned=fs::create_directory(directory);check(owned,"Temporary record-operation directory already exists");
        const auto r=fixture();native_checks(directory,r);segy_checks(directory,r);
        for(const auto& entry:fs::directory_iterator(directory))check(entry.path().extension()!=".part"||entry.path().filename()=="occupied.w3dr.part","Unexpected partial output remained");
        cleanup();std::cout<<"PASS CPU record I/O progress, deterministic cancellation, allocation boundaries, exact clocks/bits and transaction rollback\n";return 0;
    }catch(const std::exception& error){try{cleanup();}catch(...){}std::cerr<<"Record operation test failed: "<<error.what()<<'\n';return 1;}
}
