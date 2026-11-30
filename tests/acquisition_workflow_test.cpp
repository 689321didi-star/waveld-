#include "workbench/controller.hpp"
#include "workbench/native_record.hpp"
#include <array>
#include <chrono>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <thread>
#include <cstdlib>
#ifdef _WIN32
#include <process.h>
#endif

#ifndef WAVE3D_ENABLE_CUDA
#error Acquisition workflow validation requires the real CUDA solver
#endif

namespace fs=std::filesystem;
using namespace workbench;
namespace {
void check(bool value,const char* message){if(!value)throw std::runtime_error(message);}
template<class F>void rejects(F&& action){bool threw=false;try{action();}catch(const std::exception&){threw=true;}check(threw,"Expected acquisition/export failure was not reported");}
bool same(float a,float b){return std::memcmp(&a,&b,4)==0;}
std::vector<unsigned char> bytes(const fs::path& path){std::ifstream f(path,std::ios::binary);return {std::istreambuf_iterator<char>(f),{}};}
void sentinel(const fs::path& path){std::ofstream f(path,std::ios::binary);f<<"existing user result";check(bool(f),"Cannot create collision fixture");}
Config small(){
    Config c;c.nx=32;c.ny=24;c.nz=32;c.pml=6;c.steps=259;c.batch=8;c.automatic_dt=false;c.dt_ms=.25f;
    c.source[0]=155.125;c.source[1]=115.25;c.source[2]=90.5;c.shots=2;c.shot_rows=2;c.shot_dx=17.5;c.shot_dy=12.5;
    c.rx=3;c.ry=2;c.receiver_origin[0]=140.25;c.receiver_origin[1]=100.5;c.receiver_origin[2]=80.25;c.receiver_spacing[0]=40;c.receiver_spacing[1]=30;
    c.world_origin[0]=500000.125;c.world_origin[1]=4000000.25;c.cmp_bin[0]=25;c.cmp_bin[1]=20;
    c.output_sampling={OutputSamplingMode::Interval,1,.0003755,48};c.sequence_output=2;return c;
}
std::size_t required(const Config& c){return OutputSamplingClock(double(c.dt_ms)*.001,c.output_sampling).required_raw_samples(c.output_sampling.target_samples);}
void finish(Controller& c){for(int attempt=0;c.running&&attempt<2000;++attempt)c.tick();check(!c.running,"Acquisition did not stop within its bounded step budget");}
void until_shot(Controller& c,int shot){for(int attempt=0;c.running&&c.shot<shot&&attempt<2000;++attempt)c.tick();check(c.shot==shot&&c.running,"Sequence did not reach the expected next shot");}
fs::path shot_file(const fs::path& prefix,int shot,const char* suffix){std::ostringstream name;name<<"_shot"<<std::setw(3)<<std::setfill('0')<<shot+1<<suffix;auto path=prefix;path+=name.str();return path;}
std::array<std::vector<float>,3> snapshot(const Record& r){std::array<std::vector<float>,3> result;
    for(int c=0;c<3;++c)if(r.component_mask&(1u<<c)){result[c].resize(r.positions.size()*r.samples);for(std::size_t receiver=0;receiver<r.positions.size();++receiver)
        for(std::size_t sample=0;sample<r.samples;++sample)result[c][receiver*r.samples+sample]=record_sample(r,c,receiver,sample);}return result;}
void unchanged(const Record& r,const std::array<std::vector<float>,3>& before){const auto current=snapshot(r);for(int c=0;c<3;++c)check(current[c].size()==before[c].size()&&(current[c].empty()||!std::memcmp(current[c].data(),before[c].data(),current[c].size()*4)),"A control/import/cancel operation changed native samples");}
void compare_raw(const Record& a,const Record& b){check(a.samples==b.samples&&a.positions.size()==b.positions.size()&&a.dt==b.dt,"Raw comparison layout/clock mismatch");
    for(int c=0;c<3;++c){check(a.values[c].size()==b.values[c].size(),"Raw component size differs");check(a.values[c].empty()||!std::memcmp(a.values[c].data(),b.values[c].data(),a.values[c].size()*4),"A sequence shot differs from an independently rebuilt source-identical shot");}}
std::array<double,16> source_metadata(const wave3d::MomentTensorSource& s){return {
    s.physical_location.x_m,s.physical_location.y_m,s.physical_location.z_m,
    s.storage_location.x,s.storage_location.y,s.storage_location.z,s.origin_time_s,
    s.moment.m_xx_nm,s.moment.m_yy_nm,s.moment.m_zz_nm,s.moment.m_xy_nm,s.moment.m_xz_nm,s.moment.m_yz_nm,
    s.wavelet.dominant_frequency_hz,s.wavelet.peak_delay_s,s.wavelet.peak_rate_s_inv};}
void frozen_geometry(const Record& r,const Config& c,int shot){
    const double sx=c.source[0]+(shot%2)*c.shot_dx,sy=c.source[1]+(shot/2)*c.shot_dy;
    check(r.source.physical_location.x_m==sx&&r.source.physical_location.y_m==sy&&r.source.physical_location.z_m==c.source[2],"Source order is not X-fast/Y-slow or frozen source changed");
    check(r.shot_id==shot+1&&r.energy_source_id==shot+1&&r.shot_index_x==shot%2&&r.shot_index_y==shot/2,"Per-shot identifiers are not frozen");
    check(r.world_origin[0]==c.world_origin[0]&&r.world_origin[1]==c.world_origin[1]&&r.cmp_bin[0]==c.cmp_bin[0]&&r.cmp_bin[1]==c.cmp_bin[1],"World origin/CMP widths changed with draft edits");
    check(r.positions.size()==6&&r.cmp_indices.size()==6,"Receiver/CMP array count mismatch");
    for(std::size_t i=0;i<6;++i){const double x=c.receiver_origin[0]+double(i%3)*c.receiver_spacing[0],y=c.receiver_origin[1]+double(i/3)*c.receiver_spacing[1];const auto& p=r.positions[i];
        check(p.x_m==x&&p.y_m==y&&p.z_m==c.receiver_origin[2],"Frozen receiver geometry changed");
        const std::array<std::int32_t,2> bin{std::int32_t(std::floor((sy*.5+y*.5)/c.cmp_bin[1])+1),std::int32_t(std::floor((sx*.5+x*.5)/c.cmp_bin[0])+1)};
        check(r.cmp_indices[i]==bin,"CMP bin uses wrong axis, origin or world-offset arithmetic");}
}
void config_checks(const fs::path& directory){
    auto c=small();const auto path=directory/"capture_v2.w3d";write_config(path,c,"");std::string linked;const auto read=read_config(path,linked);
    check(read.shots==2&&read.shot_rows==2&&read.shot_dy==12.5&&read.sequence_output==2&&read.world_origin[0]==c.world_origin[0]&&read.cmp_bin[1]==20&&read.output_sampling.interval_s==.0003755&&read.output_sampling.target_samples==48,"Sampling/survey configuration lost fields");
    Config only_y;only_y.shot_dy=27.125;write_config(directory/"future_y_step.w3d",only_y,"");
    check(read_config(directory/"future_y_step.w3d",linked).shot_dy==27.125,"A single-row configuration lost its edited future Y increment");
    auto invalid=c;invalid.spatial_order=6;rejects([&]{write_config(directory/"invalid-order.w3d",invalid,"");});
    invalid=c;invalid.source_kind=2;rejects([&]{write_config(directory/"invalid-kind.w3d",invalid,"");});
}
void surface_workflow(const fs::path& directory){
    auto config=small();config.steps=640;config.shots=config.shot_rows=1;config.rx=3;config.ry=1;
    config.source_kind=1;config.source[0]=155.125;config.source[1]=115.25;config.source[2]=0;
    config.surface_pressure_pa=10000;config.surface_width_x_m=43.1;config.surface_width_y_m=37.7;
    config.frequency=20;config.delay=.04;config.receiver_origin[0]=135;config.receiver_origin[1]=115;config.receiver_origin[2]=0;
    config.receiver_spacing[0]=20;config.output_sampling={};
    const auto path=directory/"surface.w3d";write_config(path,config,"");std::string linked;const auto loaded=read_config(path,linked);
    const auto contents=bytes(path);check(std::string(contents.begin(),contents.end()).find("Wave3DConfig 5")!=std::string::npos,"Surface source did not select configuration v5");
    check(loaded.source_kind==1&&loaded.surface_pressure_pa==config.surface_pressure_pa&&loaded.surface_width_x_m==43.1&&loaded.surface_width_y_m==37.7&&loaded.source[2]==0,"Surface configuration lost physical parameters");
    const auto g=grid(loaded);const auto load=surface_load(loaded,g);
    check(std::abs(load.integrated_force_z_n-10000*43.1*37.7)<1,"Fractional contact force changed in workbench");
    auto bad=loaded;bad.source[2]=1;rejects([&]{(void)surface_load(bad,grid(bad));});
    bad=loaded;bad.free_top=false;rejects([&]{(void)surface_load(bad,grid(bad));});
    bad=loaded;bad.source[0]=1;rejects([&]{(void)surface_load(bad,grid(bad));});
    rejects([&]{write_config(directory/"invalid-contact.w3d",bad,"");});check(!fs::exists(directory/"invalid-contact.w3d"),"Invalid contact was committed to disk");
    bad=loaded;bad.source_kind=0;rejects([&]{(void)source(bad,grid(bad));});
    Controller c;c.draft=loaded;c.initialize();c.running=true;finish(c);
    check(c.finished()&&c.record.samples==640&&bool(c.record.surface_load),"Surface controller lost source type or sample count");
    const auto before=snapshot(c.record);bool nonzero=false;
    for(const auto& component:before)for(float value:component){check(std::isfinite(value),"Nonfinite surface record");nonzero|=value!=0;}
    check(nonzero,"Surface integration fixture produced only zero records");
    c.export_native(directory/"surface.w3dr");const auto raw=read_native_record(directory/"surface.w3dr");
    check(raw.record.surface_load&&raw.record.surface_load->peak_traction_z_pa==10000&&raw.record.surface_load->width_x_m==43.1&&raw.record.surface_load->centre_m.z_m==0,"Native source metadata did not round-trip");
    unchanged(raw.record,before);const auto native=bytes(directory/"surface.w3dr");check(native.size()>12&&native[8]==2,"Surface metadata did not select W3DR v2");
    write_geometry(directory/"surface_geometry.csv",raw.record);write_segy(directory/"surface",raw.record);
    const auto csv=bytes(directory/"surface_geometry.csv"),segy=bytes(directory/"surface_Vz.sgy");
    check(std::string(csv.begin(),csv.end()).find("prescribed_surface_traction")!=std::string::npos,"CSV lost physical source type");
    check(std::string(segy.begin(),segy.begin()+3200).find("SOURCE SURFACE TRACTION")!=std::string::npos,"SEG-Y lost physical source type");
    double velocity_scale=0;for(const auto& component:before)for(float value:component)velocity_scale=std::max(velocity_scale,2.*std::abs(double(value)));
    // Elastic components exchange roundoff. Use one velocity-unit scale for
    // this algebraic check; this is not a production accuracy acceptance gate.
    for(double amplitude:{-10000.,-20000.,0.}){Controller scaled;scaled.draft=loaded;scaled.draft.surface_pressure_pa=amplitude;scaled.initialize();scaled.running=true;finish(scaled);
        const auto actual=snapshot(scaled.record);for(int component=0;component<3;++component){double peak=0,error=0;std::size_t unequal=0;
            for(std::size_t i=0;i<actual[component].size();++i){const double expected=amplitude/10000.*before[component][i];peak=std::max(peak,std::abs(expected));error=std::max(error,std::abs(double(actual[component][i])-expected));unequal+=actual[component][i]!=expected;}
            std::cout<<"surface scaling amplitude="<<amplitude<<" component="<<component<<" peak="<<peak<<" max_abs_error="<<error<<" unequal="<<unequal<<'\n';
            check(amplitude==0?error==0:error<=32*std::numeric_limits<float>::epsilon()*velocity_scale,"Controller changed zero/sign/linear surface response");}}
    std::cout<<"PASS prescribed surface traction: v5 config, legal positions, fractional integral force, 640 nonzero-step records, W3DR v2 bits, CSV/SEG-Y source labels, zero/sign/scaling\n";
}
void order_workflow(const fs::path& directory){
    for(int order:{4,8}){
        auto c=small();c.shots=c.shot_rows=1;c.spatial_order=order;c.output_sampling={};c.steps=320;
        const auto prefix=directory/("order-"+std::to_string(order));auto config_path=prefix;config_path+=".w3d";
        write_config(config_path,c,"");std::string linked;const auto restored=read_config(config_path,linked);
        check(restored.spatial_order==order&&grid(restored).halo==std::size_t(order/2),"Order configuration/radius did not roundtrip");
        Controller controller;controller.draft=restored;
        // Reuse a material model prepared under the old numerical order.
        auto original=restored;original.spatial_order=12;controller.model=std::make_shared<Model>(generate(original));controller.imported=true;
        controller.initialize();controller.running=true;finish(controller);
        check(controller.record.spatial_order==order&&controller.record.grid.spatial_order==order&&controller.solver()->grid().halo==std::size_t(order/2),"Imported material did not adopt selected numerical order");
        auto native=prefix;native+=".w3dr";controller.export_native(native);const auto file=read_native_record(native);unchanged(file.record,snapshot(controller.record));
        check(file.record.spatial_order==order&&file.record.grid.spatial_order==order,"W3DR lost selected order");
    }
    std::cout<<"PASS 4/8 order configuration v6, imported-material rebinding, selected halo and exact native order metadata\n";
}
void toolbar_lifecycle(const fs::path& directory){
    Controller c;c.set_recovery_directory(directory);c.draft=small();c.initialize();
    c.tick(true);c.tick(true);const auto steps=c.steps_done,samples=c.record.samples;
    const auto before=snapshot(c.record);const auto active_model=c.active_model;
    const auto source=source_metadata(c.record.source);const auto revision=c.revision;
    const auto saved=directory/"toolbar_saved.w3dr";c.export_native(saved);const auto saved_bytes=bytes(saved);
    c.cancel();check(c.stopped&&!c.running&&c.ready()&&c.steps_done==steps&&c.record.samples==samples,"Stop did not retain its session/results");
    c.running=true;c.tick(true);check(!c.running&&c.steps_done==steps&&c.record.samples==samples,"Stopped session accepted a forced resume/step");unchanged(c.record,before);
    c.draft.source[0]+=1;c.pending=true;c.initialize(false);
    check(!c.stopped&&!c.running&&c.ready()&&c.steps_done==0&&c.record.samples==0&&c.revision>revision,
        "Reset did not restore a ready zero-step session");
    check(c.active_model==active_model&&source_metadata(c.record.source)==source&&c.pending&&c.draft.source[0]!=c.active.source[0],
        "Reset changed the applied model/source or silently applied pending edits");
    c.tick(true);c.import_record(saved);check(bool(c.external_record),"Clear fixture did not import an external record");
    c.deferred_sequence=true;const auto external_revision=c.external_record_revision;c.clear_configuration();const Config defaults;
    check(!c.ready()&&!c.running&&!c.stopped&&!c.model&&!c.active_model&&!c.external_record&&c.record.samples==0&&c.device_bytes==0&&c.steps_done==0,
        "Clear retained a session, model or receiver history");
    check(c.deferred_sequence&&c.pending&&!c.imported&&c.model_path.empty()&&c.external_record_revision>external_revision&&
        c.draft.nx==defaults.nx&&c.draft.steps==defaults.steps&&c.draft.source[0]==defaults.source[0]&&c.draft.rx==defaults.rx&&
        c.draft.output_sampling.target_samples==defaults.output_sampling.target_samples,"Clear did not restore default configuration");
    check(bytes(saved)==saved_bytes,"Clear changed a saved user file");fs::remove(saved);
    std::cout<<"PASS toolbar lifecycle: Stop retains samples and blocks resume/step; Reset keeps applied model/source; Clear restores defaults, drops data and preserves saved files\n";
}
void full_sequence(const fs::path& directory,const Config& frozen){
    Controller c;c.draft=frozen;const auto prefix=directory/"survey";c.start_sequence(prefix,SequenceOutputMode::RawAndResampledNative);
    check(c.active.steps==259&&c.planned_steps()==required(frozen),"Output target changed the solver limit or selected incorrect raw steps");
    c.draft.source[0]=100;c.draft.receiver_origin[0]=10;c.draft.world_origin[0]=1000;c.draft.cmp_bin[0]=99;c.draft.shots=1;c.draft.shot_rows=1;c.draft.output_sampling.target_samples=2;c.draft.output_sampling.interval_s=.001;c.pending=true;
    finish(c);check(!c.sequence&&c.shot==4&&c.finished()&&c.record.source_complete,"2x2 sequence did not complete exactly four shots");
    check(c.active.steps==259&&c.active.world_origin[0]==frozen.world_origin[0]&&c.active.output_sampling.target_samples==48,"Draft edits leaked into active acquisition settings");
    bool nonzero=false;
    for(int shot=0;shot<4;++shot){const auto native=read_native_record(shot_file(prefix,shot,"_raw.w3dr")),sampled=read_native_record(shot_file(prefix,shot,"_resampled.w3dr"));
        const auto& raw=native.record;frozen_geometry(raw,frozen,shot);frozen_geometry(sampled.record,frozen,shot);
        check(native.record_kind==NativeRecordKind::Native&&native.source_complete&&native.output_complete&&raw.samples==required(frozen)&&raw.first_time==raw.dt,"Per-shot raw clock/completion metadata mismatch");
        check(native.output_sampling.target_samples==48&&native.output_sampling.interval_s==frozen.output_sampling.interval_s,"Draft output settings changed a frozen file");
        check(sampled.record_kind==NativeRecordKind::Resampled&&sampled.source_complete&&sampled.output_complete&&sampled.record.samples==48&&sampled.record.dt==.0003755&&sampled.record.first_time==raw.dt&&sampled.original_dt==raw.dt&&sampled.original_samples==raw.samples,"Per-shot resampling clock/provenance mismatch");
        Controller single;single.draft=frozen;single.draft.shots=single.draft.shot_rows=1;single.draft.source[0]=frozen.source[0]+(shot%2)*frozen.shot_dx;single.draft.source[1]=frozen.source[1]+(shot/2)*frozen.shot_dy;single.capture();finish(single);
        compare_raw(raw,single.record);
        for(int component=0;component<3;++component)for(std::size_t receiver=0;receiver<raw.positions.size();++receiver)for(std::size_t j=0;j<48;++j){
            const double position=double(j)*.0003755/raw.dt;const auto lower=std::size_t(std::floor(position));const double weight=position-lower;
            const float a=raw.values[component][receiver*raw.samples+lower];const float expected=weight==0?a:float(double(a)*(1-weight)+double(raw.values[component][receiver*raw.samples+lower+1])*weight);
            const float actual=sampled.record.values[component][receiver*48+j];check(std::abs(actual-expected)<=4*std::numeric_limits<float>::epsilon()*std::max(std::abs(expected),1e-30f),"Real-solver resampling differs from independent bracket interpolation");
            nonzero|=a!=0;if(weight==0)check(same(actual,a),"A resampled exact hit changed native bits");}
    }
    check(nonzero,"The real-solver acquisition fixture did not produce a meaningful nonzero trace");
    std::cout<<"PASS four X-fast/Y-slow shots: frozen survey metadata, raw/source reset bits, exact resampling clocks\n";
}
void cancellation(const fs::path& directory,const Config& config){
    Controller c;c.draft=config;const auto prefix=directory/"cancel";c.start_sequence(prefix,SequenceOutputMode::RawAndResampledNative);until_shot(c,1);
    const auto completed_path=shot_file(prefix,0,"_raw.w3dr");const auto completed=bytes(completed_path);
    for(int attempt=0;c.record.samples<10&&attempt<50;++attempt)c.tick();
    check(c.record.samples>0&&c.record.samples<c.planned_steps(),"Cancellation fixture did not retain a partial second shot");
    const auto count=c.record.samples,before_steps=c.steps_done;const auto before=snapshot(c.record);c.cancel();c.tick();
    check(!c.running&&!c.sequence&&c.record.samples==count&&c.steps_done==before_steps&&!c.record.source_complete,"Cancel cleared samples or marked a partial shot complete");unchanged(c.record,before);
    c.export_native(directory/"partial_raw.w3dr");const auto partial=read_native_record(directory/"partial_raw.w3dr");
    check(!partial.source_complete&&!partial.output_complete&&partial.original_samples==count&&partial.record.samples==count,"Partial native file lost its completion metadata");
    unchanged(partial.record,before);rejects([&]{c.export_native(directory/"uncovered_resampled.w3dr",true);});
    check(bytes(completed_path)==completed&&!fs::exists(shot_file(prefix,1,"_raw.w3dr")),"Cancellation changed a completed shot or invented a completed current file");
    std::cout<<"PASS cancellation retains complete shot files and explicitly partial live/native history\n";
}
void export_failures(const fs::path& directory,const Config& config){
    {
        Controller c;c.draft=config;const auto prefix=directory/"collision",existing=shot_file(prefix,1,"_resampled.w3dr");sentinel(existing);const auto original=bytes(existing);
        c.start_sequence(prefix,SequenceOutputMode::RawAndResampledNative);rejects([&]{finish(c);});
        check(!c.running&&c.shot==1&&c.record.source_complete&&c.record.samples==required(config),"Destination collision advanced or discarded the completed current shot");
        check(fs::exists(shot_file(prefix,0,"_raw.w3dr"))&&fs::exists(shot_file(prefix,0,"_resampled.w3dr"))&&!fs::exists(shot_file(prefix,1,"_raw.w3dr"))&&bytes(existing)==original,"Destination collision changed user output or erased a completed shot");
        c.cancel();check(c.record.samples==required(config),"Cancel after export failure erased raw history");
    }
    {
        Controller c;c.draft=config;c.start_sequence(directory/"missing_parent"/"write_failure",SequenceOutputMode::RawAndResampledNative);rejects([&]{finish(c);});
        check(!c.running&&c.shot==0&&c.record.source_complete&&c.record.samples==required(config),"Write failure progressed to a new shot or erased current samples");
    }
    {
        Controller c;c.draft=config;const auto prefix=directory/"optional_segy";c.start_sequence(prefix,SequenceOutputMode::RawNativeAndResampledSegy);rejects([&]{finish(c);});
        const auto raw=read_native_record(shot_file(prefix,0,"_raw.w3dr"));
        check(c.shot==0&&!c.running&&raw.source_complete&&raw.record.samples==required(config)&&!fs::exists(shot_file(prefix,0,"_resampled_Vx.sgy")),"An unrepresentable optional SEG-Y lost exact raw data or advanced the sequence");
    }
    std::cout<<"PASS prefix/write/optional-SEG-Y failures preserve exact native data and do not advance\n";
}
void import_and_generations(const fs::path& directory,const Config& config){
    Controller c;c.draft=config;c.draft.shots=c.draft.shot_rows=1;c.capture();c.tick();
    const auto revision=c.revision,steps=c.steps_done;const auto live=snapshot(c.record);const auto model=c.active_model;const auto prefix=directory/"survey";
    c.import_record(shot_file(prefix,0,"_raw.w3dr"));
    check(c.external_record_revision==1&&c.external_provenance.known&&!c.external_provenance.resampled&&c.external_provenance.source_complete&&c.external_provenance.output_complete,"Native import provenance/generation mismatch");
    c.import_record(shot_file(prefix,0,"_resampled.w3dr"));
    check(c.external_record_revision==2&&c.external_provenance.known&&c.external_provenance.resampled&&c.external_provenance.original_dt==.00025&&c.external_provenance.original_samples==required(config)&&c.external_record->dt==.0003755&&c.external_record->samples==48,"Resampled import discarded source/output identity or clocks");
    c.import_record(directory/"partial_raw.w3dr");check(c.external_record_revision==3&&!c.external_provenance.source_complete&&!c.external_provenance.output_complete&&c.external_provenance.original_samples==c.external_record->samples,"Partial import falsely claims completion");
    const auto imported=snapshot(*c.external_record);const auto provenance=c.external_provenance;
    {std::ofstream bad(directory/"corrupt.w3dr");bad<<"not a native record";}
    rejects([&]{c.import_record(directory/"corrupt.w3dr");});
    check(c.external_record_revision==3&&c.external_provenance.original_samples==provenance.original_samples&&c.external_provenance.source_complete==provenance.source_complete,"Failed import changed generation/provenance");unchanged(*c.external_record,imported);
    auto complete=read_native_record(shot_file(prefix,0,"_raw.w3dr"));write_segy(directory/"known_import",complete.record);c.import_record(directory/"known_import_Vy.sgy");
    check(c.external_record_revision==4&&!c.external_provenance.known&&c.external_record->component_mask==2&&c.external_record->amplitude_unit=="m/s","SEG-Y import retained stale native provenance or mislabeled its component");
    check(c.revision==revision&&c.steps_done==steps&&c.active_model==model&&c.running,"Import paused or rebuilt the active numerical session");unchanged(c.record,live);c.cancel();
    std::cout<<"PASS transactional native/resampled/partial/SEG-Y import generations preserve the running solver\n";
}
void reset_completed_sequences(const fs::path& directory,const Config& frozen){
    for(const int side:{1,2}){
        auto config=frozen;config.shots=config.shot_rows=side;
        Controller c;c.draft=config;c.start_sequence(directory/(side==1?"reset_single":"reset_2x2"),SequenceOutputMode::RawNative);finish(c);
        const auto count=int(shot_count(config));const auto previous_source=source_metadata(c.record.source);const auto previous_cmp=c.record.cmp_indices;
        const auto model=c.active_model;const auto revision=c.revision;
        check(c.shot==count&&c.finished()&&c.record.source_complete,"Completed sequence did not preserve its existing end cursor");
        // Reset-current must ignore pending edits, map the end cursor to the
        // final acquired source, and retain the frozen active configuration.
        c.draft.source[0]=-10;c.pending=true;c.initialize(false);
        check(c.ready()&&!c.running&&!c.sequence&&!c.finished()&&c.shot==count-1&&c.steps_done==0&&c.record.samples==0&&!c.record.source_complete,
            "Reset-current after a completed sequence did not initialize the last valid shot");
        check(c.active_model==model&&c.revision==revision+1&&c.pending&&c.active.shots==side&&c.active.shot_rows==side&&
            source_metadata(c.record.source)==previous_source&&c.record.cmp_indices==previous_cmp&&c.record.shot_id==count&&c.record.energy_source_id==count,
            "Reset-current used draft edits, lost last-shot metadata or rebuilt the active model");
        check(!c.solver()->last_completed_step(),"Reset-current retained old completed-step timing");
        c.tick(true);const auto timing=c.solver()->last_completed_step();
        check(c.steps_done==1&&c.record.samples==1&&timing&&timing->completed_steps==1&&timing->velocity_time_s==c.record.dt&&
            timing->stress_time_s==.5*c.record.dt&&source_metadata(c.record.source)==previous_source,
            "Reset last-shot session could not advance with the original clock/source");
        c.draft=config;c.initialize(true);
        check(c.ready()&&c.shot==0&&!c.pending&&c.record.shot_id==1&&c.record.shot_index_x==0&&c.record.shot_index_y==0&&
            source_metadata(c.record.source)==source_metadata(source(config,c.record.grid,0)),
            "Initialize-draft no longer starts from the first shot");
    }
    std::cout<<"PASS one-shot/2x2 end cursor resets the last frozen shot; initialize-draft restarts the first\n";
}
void cpu_rebuild_failure(const fs::path& directory,const Config& frozen){
    for(const bool complete:{false,true}){
        Controller c;c.draft=frozen;
        if(complete){c.draft.shots=c.draft.shot_rows=1;c.capture();finish(c);}
        else{c.start_sequence(directory/"cpu_failure_partial",SequenceOutputMode::RawNative);c.tick();}
        check(c.record.samples>0&&c.ready(),"CPU failure fixture has no retained native samples");
        const auto before=snapshot(c.record);const auto active=c.active;const auto model=c.model,active_model=c.active_model;
        const auto session=c.solver();const auto timing=session->last_completed_step();const auto native_source=source_metadata(c.record.source);
        const auto source_before=source_metadata(source(active,session->grid(),c.shot));const auto views=c.record.views;
        const auto cmp=c.record.cmp_indices;const auto world=c.record.world_origin;const auto bins=c.record.cmp_bin;
        const auto generation=c.revision,steps=c.steps_done,samples=c.record.samples,device_bytes=c.device_bytes,planned=c.planned_steps();
        const auto dt=c.record.dt,first=record_first_time(c.record),compute=c.compute_ms,transfer=c.transfer_ms,elapsed=c.elapsed_s;
        const int shot=c.shot,shot_id=c.record.shot_id,energy_source=c.record.energy_source_id;
        const bool running=c.running,sequence=c.sequence,source_complete=c.record.source_complete,imported=c.imported;
        const auto message=c.message,model_path=c.model_path;
        c.draft.nx+=1;c.draft.source[0]=-10;c.draft.world_origin[0]+=500;c.draft.output_sampling.target_samples=47;c.pending=true;
        rejects([&]{c.initialize(true);});
        check(c.ready()&&c.solver()==session&&c.model==model&&c.active_model==active_model&&c.revision==generation&&c.steps_done==steps&&
            c.record.samples==samples&&c.record.views==views&&c.record.source_complete==source_complete&&c.device_bytes==device_bytes&&c.planned_steps()==planned,
            "CPU rebuild failure discarded ownership, raw samples or the previous CUDA session");
        const auto after=c.solver()->last_completed_step();
        check(timing&&after&&timing->step_index_n==after->step_index_n&&timing->completed_steps==after->completed_steps&&
            timing->velocity_time_s==after->velocity_time_s&&timing->stress_time_s==after->stress_time_s,
            "CPU rebuild failure changed the last completed solver metadata");
        check(c.active.nx==active.nx&&c.active.ny==active.ny&&c.active.nz==active.nz&&c.active.spacing==active.spacing&&
            c.active.world_origin[0]==active.world_origin[0]&&c.active.output_sampling.target_samples==active.output_sampling.target_samples&&
            source_metadata(source(c.active,c.solver()->grid(),c.shot))==source_before&&source_metadata(c.record.source)==native_source&&
            c.record.shot_id==shot_id&&c.record.energy_source_id==energy_source&&c.record.cmp_indices==cmp&&c.record.world_origin==world&&c.record.cmp_bin==bins,
            "CPU rebuild failure committed candidate settings or mismatched active source/record metadata");
        check(c.pending&&c.shot==shot&&c.running==running&&c.sequence==sequence&&c.imported==imported&&c.message==message&&c.model_path==model_path&&
            c.record.dt==dt&&record_first_time(c.record)==first&&c.compute_ms==compute&&c.transfer_ms==transfer&&c.elapsed_s==elapsed,
            "CPU rebuild failure changed pending/run/acquisition state or recorded timing");
        unchanged(c.record,before);
        if(!complete){c.tick(true);check(c.steps_done==steps+1&&c.record.samples==samples+1,"A retained partial session could not continue after CPU rebuild rejection");}
        c.cancel();
    }
    std::cout<<"PASS rejected CPU rebuild preserves partial/complete sample bits, ownership, active state and last solver metadata\n";
}
std::size_t recovery_files(const fs::path& directory){
    if(!fs::exists(directory))return 0;
    std::size_t count=0;for(const auto& file:fs::directory_iterator(directory)){(void)file;++count;}return count;
}
#ifdef _WIN32
std::string encoded_path(const fs::path& path){
    const char digits[]="0123456789abcdef";std::string result;
    for(const unsigned char c:path.u8string()){result.push_back(digits[c>>4]);result.push_back(digits[c&15]);}return result;
}
fs::path decoded_path(const std::string& value){
    const auto digit=[](char c)->unsigned{if(c>='0'&&c<='9')return unsigned(c-'0');if(c>='a'&&c<='f')return unsigned(c-'a'+10);throw std::runtime_error("Invalid child fixture path");};
    check(value.size()%2==0,"Invalid child fixture path length");std::string result;
    for(std::size_t i=0;i<value.size();i+=2)result.push_back(char((digit(value[i])<<4)|digit(value[i+1])));return fs::u8path(result);
}
void crash_restart_recovery(const fs::path& directory,const std::string& executable){
    const auto recovery_directory=directory/"crash_restart_recovery",source=shot_file(directory/"survey",0,"_raw.w3dr");
    const auto dir_arg=encoded_path(recovery_directory),source_arg=encoded_path(source);
    const char* arguments[]{"acquisition_workflow_test","--leave-recovery-slot",dir_arg.c_str(),source_arg.c_str(),nullptr};
    check(_spawnv(_P_WAIT,executable.c_str(),arguments)==0,"The bounded child recovery fixture did not exit successfully");
    Controller restarted;restarted.set_recovery_directory(recovery_directory);const auto retained=restarted.recovery_path();auto lock=retained;lock+=L".lock";
    check(!retained.empty()&&fs::exists(retained)&&fs::exists(lock/"owner"),"A child process did not leave its fixed recovery slot and PID-owned lock");
    const auto original=read_native_record(source);const auto before=snapshot(original.record);restarted.recover_record(retained);unchanged(restarted.record,before);
    check(!restarted.ready()&&restarted.record.source_complete&&restarted.record.output_sampling.target_samples==original.output_sampling.target_samples&&
        source_metadata(restarted.record.source)==source_metadata(original.record.source)&&restarted.record.cmp_indices==original.record.cmp_indices&&
        restarted.recovery_path().empty()&&recovery_files(recovery_directory)==0,
        "Cross-process restart did not recover exact metadata/samples and remove only the known dead-owner lock");
    std::cout<<"PASS actual child-process exit/restart discovers one fixed slot, restores exact record and cleans its recognized dead-owner claim\n";
}
#endif
void recovery_transactions(const fs::path& directory,const Config& frozen){
    const auto recovery_directory=directory/"recovery";
    for(const bool complete:{false,true}){
        Controller c;c.set_recovery_directory(recovery_directory);c.draft=frozen;c.draft.shots=c.draft.shot_rows=1;c.capture();
        if(complete)finish(c);else for(int i=0;i<4;++i)c.tick();
        const auto before=snapshot(c.record);const auto samples=c.record.samples;const auto dt=c.record.dt,first=record_first_time(c.record);
        const auto source_before=source_metadata(c.record.source);const auto origin=c.record.world_origin,bins=c.record.cmp_bin;
        const auto cmp=c.record.cmp_indices;const auto target=c.record.output_sampling.target_samples;
        const auto session=c.solver();const auto revision=c.revision,steps=c.steps_done;
        check(samples>0&&c.record.source_complete==complete,"Recovery fixture has no meaningful partial/complete history");
        // Cancellation after a complete streaming backup but before the CUDA
        // release must delete that uncommitted file and keep every old owner.
        OperationControl* observer_control=nullptr;
        OperationControl cancellation([&](const OperationProgress& p){if(p.phase=="Recovery record saved")observer_control->request_cancel();});observer_control=&cancellation;
        {OperationScope scope(cancellation);rejects([&]{auto plan=c.prepare_recovery();(void)plan;});}
        check(c.solver()==session&&c.revision==revision&&c.steps_done==steps&&recovery_files(recovery_directory)==0,
            "Pre-release recovery cancellation changed solver ownership or retained temporary output");unchanged(c.record,before);
        {
            auto uncommitted=c.prepare_recovery();check(fs::exists(uncommitted.path()),"Prepared recovery file is missing");
            check(c.solver()==session&&c.record.samples==samples,"Preparing recovery changed the frozen solver");
            Controller other;other.set_recovery_directory(recovery_directory);
            check(other.recovery_path()==uncommitted.path(),"A second controller did not discover the fixed recovery slot");
            rejects([&]{other.recover_record(uncommitted.path());});
            check(fs::exists(uncommitted.path())&&!other.record.samples,"Another controller consumed/deleted an active recovery claim");
        }
        check(recovery_files(recovery_directory)==0,"An abandoned uncommitted recovery plan left its temporary output");
        // Deterministically simulate an allocation/construction exception only
        // after releasing the old CUDA owner; never allocate a second session.
        c.fail_next_session_creation_for_testing();rejects([&]{c.initialize(false);});
        const auto retained=c.recovery_path();check(!c.ready()&&!c.running&&!c.sequence&&!c.record.samples&&!retained.empty()&&fs::exists(retained)&&recovery_files(recovery_directory)==1,
            "Post-release construction failure did not retain exactly one readable recovery file");
        {
            const auto file=read_native_record(retained);unchanged(file.record,before);
            check(file.record.samples==samples&&file.record.dt==dt&&record_first_time(file.record)==first&&file.source_complete==complete&&
                source_metadata(file.record.source)==source_before&&file.record.world_origin==origin&&file.record.cmp_bin==bins&&file.record.cmp_indices==cmp&&
                file.record.output_sampling.target_samples==target,"Recovery file lost original sample clock, source, survey or completion metadata");
        }
        char original_header=0;
        {std::fstream file(retained,std::ios::binary|std::ios::in|std::ios::out);file.read(&original_header,1);file.seekp(0);const char corrupt=char(original_header^0x40);file.write(&corrupt,1);check(bool(file),"Cannot create a recovery read-failure fixture");}
        rejects([&]{c.recover_record(retained);});
        check(!c.ready()&&!c.record.samples&&c.recovery_path()==retained&&fs::exists(retained),"A failed recovery read deleted the retained record or committed invalid samples");
        {std::fstream file(retained,std::ios::binary|std::ios::in|std::ios::out);file.write(&original_header,1);check(bool(file),"Cannot repair the recovery read-failure fixture");}
        Controller restarted;restarted.set_recovery_directory(recovery_directory);restarted.draft=c.draft;
        check(restarted.recovery_path()==retained,"A fresh controller did not discover the retained fixed-slot record");
        rejects([&]{restarted.initialize(true);});
        check(!restarted.ready()&&!restarted.record.samples&&restarted.recovery_path()==retained&&fs::exists(retained),
            "An empty fresh controller initialized a GPU session before restoring its retained record");
        {
            auto protected_file=read_native_record(retained);Controller blocked;blocked.set_recovery_directory(recovery_directory);blocked.record=std::move(protected_file.record);
            rejects([&]{auto second=blocked.prepare_recovery();(void)second;});
            unchanged(blocked.record,before);check(recovery_files(recovery_directory)==1,"An existing complete recovery slot was overwritten or a second backup was created");
        }
        restarted.recover_record(retained);unchanged(restarted.record,before);
        check(!restarted.ready()&&!restarted.running&&!restarted.sequence&&restarted.record.samples==samples&&restarted.record.source_complete==complete&&restarted.recovery_path().empty()&&!fs::exists(retained)&&recovery_files(recovery_directory)==0,
            "Successful recovery did not preserve owned history/delete its file, or pretended to resume the old wavefield");
        restarted.tick(true);unchanged(restarted.record,before);check(!restarted.ready(),"Recovered record incorrectly exposed a resumable old CUDA session");
        restarted.initialize(true);check(restarted.ready()&&!restarted.record.samples&&restarted.recovery_path().empty()&&recovery_files(recovery_directory)==0,
            "Successful session replacement left recovery files or retained a second native history");
    }
    {
        Controller c;c.set_recovery_directory(recovery_directory);c.draft=frozen;c.draft.shots=c.draft.shot_rows=1;c.capture();for(int i=0;i<4;++i)c.tick();
        const auto before=snapshot(c.record);const auto session=c.solver();const auto revision=c.revision,steps=c.steps_done;const auto views=c.record.views;
        const auto blocker=directory/"recovery_directory_is_file";sentinel(blocker);c.set_recovery_directory(blocker);
        rejects([&]{c.initialize(false);});
        check(c.ready()&&c.solver()==session&&c.revision==revision&&c.steps_done==steps&&c.record.views==views&&c.running&&c.recovery_path().empty(),
            "A backup write failure discarded or paused the previous live session");unchanged(c.record,before);
        auto next=std::make_shared<Model>(generate(c.draft));
        rejects([&]{c.commit_model(next,directory/"blocked_model.s3dm");});
        rejects([&]{c.commit_run(c.draft,next,{});});
        check(c.ready()&&c.solver()==session&&c.revision==revision&&c.steps_done==steps&&c.record.views==views&&c.running,
            "A model/configuration backup failure changed active session ownership or run state");unchanged(c.record,before);
        const auto foreign_directory=directory/"foreign_recovery";fs::create_directory(foreign_directory);const auto foreign_slot=foreign_directory/"receiver-recovery.w3dr";
        sentinel(foreign_slot);const auto original=bytes(foreign_slot);c.set_recovery_directory(foreign_directory);
        rejects([&]{auto recovery=c.prepare_recovery();(void)recovery;});
        check(bytes(foreign_slot)==original&&recovery_files(foreign_directory)==1,"Recovery preparation changed an existing foreign fixed-slot file");
        fs::remove(foreign_slot);auto part=foreign_slot;part+=L".part";sentinel(part);const auto part_bytes=bytes(part);
        c.set_recovery_directory(foreign_directory);rejects([&]{auto recovery=c.prepare_recovery();(void)recovery;});
        check(bytes(part)==part_bytes&&recovery_files(foreign_directory)==1,"Recovery preparation removed an existing uncommitted/foreign part file");fs::remove(part);
        auto lock=foreign_slot;lock+=L".lock";fs::create_directory(lock);sentinel(lock/"foreign-owner");
        rejects([&]{auto recovery=c.prepare_recovery();(void)recovery;});
        check(fs::exists(lock/"foreign-owner")&&c.solver()==session&&c.steps_done==steps,"Recovery preparation deleted a foreign lock or changed the retained solver");
        unchanged(c.record,before);c.cancel();
    }
    for(const bool configuration:{false,true}){
        Controller c;c.set_recovery_directory(recovery_directory);c.draft=frozen;c.draft.shots=c.draft.shot_rows=1;c.capture();for(int i=0;i<4;++i)c.tick();
        const auto before=snapshot(c.record);const auto samples=c.record.samples;const auto source_before=source_metadata(c.record.source);const auto cmp=c.record.cmp_indices;
        auto next=std::make_shared<Model>(generate(c.draft));
        if(configuration){
            auto recovery=c.prepare_recovery(false);const auto saved=recovery.path();
            c.commit_run(c.draft,next,{},&recovery,true);
            check(!c.ready()&&!c.record.samples&&c.recovery_path()==saved&&fs::exists(saved),"Deferred model commit retained borrowed pointers or lost its pending recovery path");
            auto restored=read_native_record(saved);c.finish_recovery(std::move(restored.record));
        }else c.commit_model(next,directory/"next_model.s3dm");
        unchanged(c.record,before);
        check(!c.ready()&&!c.running&&!c.sequence&&c.model==next&&c.pending&&c.record.samples==samples&&!c.record.views[0]&&
            source_metadata(c.record.source)==source_before&&c.record.cmp_indices==cmp&&c.recovery_path().empty()&&recovery_files(recovery_directory)==0,
            "Model/configuration replacement lost the original partial record, retained a borrowed session view or left temporary recovery files");
    }
    {
        Controller c;c.set_recovery_directory(recovery_directory);c.draft=frozen;c.draft.shots=c.draft.shot_rows=1;c.capture();finish(c);
        const auto before=snapshot(c.record);const std::array<const float*,3> allocation{c.record.values[0].data(),c.record.values[1].data(),c.record.values[2].data()};
        auto next=std::make_shared<Model>(generate(c.draft));c.commit_model(next,directory/"completed_model.s3dm");unchanged(c.record,before);
        check(!c.ready()&&c.record.source_complete&&c.record.values[0].data()==allocation[0]&&c.record.values[1].data()==allocation[1]&&c.record.values[2].data()==allocation[2]&&recovery_files(recovery_directory)==0,
            "Replacing a model copied an already owned completed history or unnecessarily wrote a recovery file");
    }
    std::cout<<"PASS one-file disk recovery: partial/complete native bits and metadata, pre-release cancel/write failure, post-release failure, deferred model/run restore and successful cleanup\n";
}
void deferred_sequences(const fs::path& directory,const Config& config){
    const auto recovery_directory=directory/"deferred_recovery";
    {
        Controller c;c.set_recovery_directory(recovery_directory);c.deferred_sequence=true;c.draft=config;
        const auto prefix=directory/"deferred_survey";c.start_sequence(prefix,SequenceOutputMode::RawAndResampledNative);
        for(int shot=0;shot<4;++shot){
            finish(c);const auto task=c.sequence_task();check(task&&c.sequence&&c.shot==shot&&task->shot==shot&&task->next_shot==shot+1&&task->record==&c.record&&
                task->has_next==(shot<3)&&!fs::exists(shot_file(prefix,shot,"_raw.w3dr")),"Deferred tick performed I/O or did not freeze the current completed shot");
            const auto before=snapshot(c.record);const auto session=c.solver();const auto revision=c.revision;
            PreparedSession next;RecoveryPlan backup;std::exception_ptr failure;
            std::thread worker([&]{try{
                Controller::export_sequence_task(*task);
                if(task->has_next){next=Controller::prepare_session(task->config,task->model,task->next_shot);backup=c.prepare_recovery();}
            }catch(...){failure=std::current_exception();}});worker.join();if(failure)std::rethrow_exception(failure);
            check(c.solver()==session&&c.revision==revision&&c.shot==shot&&!c.running&&c.sequence,
                "A background export/CPU preparation mutated the frozen CUDA owner or advanced a shot");unchanged(c.record,before);
            if(shot==0){c.draft.world_origin[0]=1;c.draft.source[0]=-10;c.draft.shots=c.draft.shot_rows=1;c.pending=true;}
            c.complete_sequence_task(*task,next.inputs?&next:nullptr,&backup);
            check(!c.sequence_task(),"Committing a deferred task did not clear its pending descriptor");
            if(shot<3)check(c.running&&c.sequence&&c.shot==shot+1&&c.record.samples==0,"Deferred task did not start exactly the prepared next shot");
        }
        check(c.shot==4&&!c.running&&!c.sequence&&c.record.source_complete&&c.finished()&&recovery_files(recovery_directory)==0,
            "Deferred four-shot sequence did not terminate with the final record and clean recovery slot");
        for(int shot=0;shot<4;++shot){
            const auto raw=read_native_record(shot_file(prefix,shot,"_raw.w3dr"));const auto original=read_native_record(shot_file(directory/"survey",shot,"_raw.w3dr"));
            compare_raw(raw.record,original.record);frozen_geometry(raw.record,config,shot);
            const auto resampled=read_native_record(shot_file(prefix,shot,"_resampled.w3dr"));check(resampled.record.samples==48&&resampled.record.dt==.0003755,"Deferred export changed output sampling");
        }
    }
    for(const bool cancel_export:{false,true}){
        Controller c;c.set_recovery_directory(recovery_directory);c.deferred_sequence=true;c.draft=config;
        const auto prefix=directory/(cancel_export?"deferred_cancel":"deferred_write_failure");
        c.start_sequence(prefix,SequenceOutputMode::RawNative);finish(c);const auto task=c.sequence_task();check(bool(task),"Deferred failure fixture has no pending shot");
        const auto before=snapshot(c.record);const auto revision=c.revision;const auto session=c.solver();
        if(cancel_export){
            OperationControl* observed=nullptr;OperationControl control([&](const OperationProgress& p){if(p.phase=="Writing W3DR samples"&&p.completed)observed->request_cancel();});observed=&control;
            std::exception_ptr failure;std::thread worker([&]{OperationScope scope(control);try{Controller::export_sequence_task(*task);}catch(...){failure=std::current_exception();}});worker.join();check(bool(failure),"A deferred export ignored cooperative cancellation");
            check(!fs::exists(shot_file(prefix,0,"_raw.w3dr"))&&!fs::exists(shot_file(prefix,0,"_raw.w3dr.part")),"Cancelled deferred export retained its partial output");
        }else{
            const auto output=shot_file(prefix,0,"_raw.w3dr");sentinel(output);const auto original=bytes(output);
            rejects([&]{Controller::export_sequence_task(*task);});check(bytes(output)==original,"Failed deferred export overwrote user output");
        }
        c.fail_sequence_task();check(!c.running&&!c.sequence&&!c.sequence_task()&&c.shot==0&&c.solver()==session&&c.revision==revision&&c.record.source_complete,
            "A cancelled/failed background shot task discarded the current completed record or advanced acquisition");unchanged(c.record,before);
        rejects([&]{c.complete_sequence_task(*task);});
    }
    std::cout<<"PASS deferred four-shot workflow: background-only I/O/CPU preparation, frozen controller ownership, identical raw bits, failure/cancel retention and no pending tasks\n";
}
}
int main(int argc,char** argv){fs::path directory;bool owned=false;
    const auto cleanup=[&]{if(owned&&fs::weakly_canonical(directory).parent_path()==fs::weakly_canonical(fs::temp_directory_path())&&!fs::is_symlink(directory))fs::remove_all(directory);};
    try{
        if(argc==3&&std::string(argv[1])=="--surface-output"){
            directory=fs::u8path(argv[2]);check(fs::create_directory(directory),"Surface evidence directory must be new");surface_workflow(directory);return 0;
        }
#ifdef _WIN32
        if(argc==4&&std::string(argv[1])=="--leave-recovery-slot"){
            Controller fixture;fixture.set_recovery_directory(decoded_path(argv[2]));auto file=read_native_record(decoded_path(argv[3]));fixture.record=std::move(file.record);
            auto recovery=fixture.prepare_recovery();check(bool(recovery)&&fs::exists(recovery.path()),"The child could not create its recovery fixture");
            // Deliberately bypass RAII to exercise a true previous-process
            // disk record and dead PID lock, without any CUDA allocations.
            std::_Exit(0);
        }
#else
        (void)argc;(void)argv;
#endif
        directory=fs::temp_directory_path()/("wave3d-acquisition-workflow-"+std::to_string(std::chrono::high_resolution_clock::now().time_since_epoch().count()));owned=fs::create_directory(directory);check(owned,"Temporary acquisition fixture directory already exists");
        const auto config=small();config_checks(directory);surface_workflow(directory);order_workflow(directory);toolbar_lifecycle(directory);full_sequence(directory,config);cancellation(directory,config);export_failures(directory,config);import_and_generations(directory,config);
        reset_completed_sequences(directory,config);cpu_rebuild_failure(directory,config);recovery_transactions(directory,config);deferred_sequences(directory,config);
#ifdef _WIN32
        crash_restart_recovery(directory,argv[0]);
#endif
        cleanup();
        std::cout<<"PASS real CUDA acquisition workflow: two clocks, four shots, frozen state, cancellation and failures\n";return 0;
    }catch(const std::exception& e){try{cleanup();}catch(...){}std::cerr<<"Acquisition workflow test failed: "<<e.what()<<'\n';return 1;}}
