#include "segy_output_task.hpp"
#include "segy_codec.hpp"
#include "operation.hpp"
#include <fstream>
#include <iomanip>
#include <sstream>
#include <set>
#include <atomic>
#include <chrono>
#include <ctime>
#include <algorithm>
#ifdef _WIN32
#include <windows.h>
#endif

namespace workbench {
namespace {
void need(bool ok,const std::string& message){if(!ok)throw std::runtime_error(message);}
void p16(unsigned char* p,std::int64_t n){const auto u=std::uint16_t(n);p[0]=static_cast<unsigned char>(u>>8);p[1]=static_cast<unsigned char>(u);}
void p32(unsigned char* p,std::int64_t n){const auto u=std::uint32_t(n);for(int i=0;i<4;++i)p[i]=static_cast<unsigned char>(u>>(24-8*i));}
bool same(double a,double b){return std::isfinite(a)&&std::isfinite(b)&&std::abs(a-b)<=8*std::numeric_limits<double>::epsilon()*std::max(std::abs(a),std::abs(b));}
struct Scale {int scalar=1;double factor=1;};
bool encode(double value,Scale s,std::int64_t minimum,std::int64_t maximum,std::int64_t& n){
    const double raw=value*s.factor;if(!std::isfinite(raw))return false;
    const double rounded=std::round(raw);if(rounded<double(minimum)||rounded>double(maximum)||!same(rounded/s.factor,value))return false;
    n=std::int64_t(rounded);return true;
}
Scale scale_for(const std::vector<double>& values,std::int64_t minimum,std::int64_t maximum,const char* field){
    for(int scalar:{-10000,-1000,-100,-10,1,10,100,1000,10000}){Scale s{scalar,scalar<0?-double(scalar):1./scalar};bool good=true;
        for(auto v:values){std::int64_t n=0;if(!encode(v,s,minimum,maximum,n)){good=false;break;}}if(good)return s;}
    throw std::runtime_error(std::string(field)+" cannot be represented exactly by SEG-Y Rev1 integer/scalar fields");
}
std::int64_t encoded(double v,Scale scale,std::int64_t lo=INT32_MIN,std::int64_t hi=INT32_MAX){std::int64_t n=0;need(encode(v,scale,lo,hi,n),"SEG-Y scalar conversion is not exact");return n;}
struct Clock {std::int16_t micros=0,delay=0,time_scalar=1;};
Clock segy_clock(double interval,double first,std::size_t samples){
    const double us=interval*1e6,n=std::round(us);
    need(std::isfinite(us)&&n>=1&&n<=RecordOutputSpec::max_interval_us&&same(us,n),
        u8"SEG-Y 采样间隔须为 1～32767 的整数微秒；请在观测配置的记录输出中设置固定采样间隔。");
    need(samples>=1&&samples<=INT16_MAX,u8"SEG-Y 每道样本数须为 1～32767；请缩短模拟时长或增大记录采样间隔。");
    const double ms=first*1000;const auto s=scale_for({ms},INT16_MIN,INT16_MAX,"Record first-sample time");
    return {std::int16_t(n),std::int16_t(encoded(ms,s,INT16_MIN,INT16_MAX)),std::int16_t(s.scalar)};
}
struct SegySampling {
    std::optional<OutputSamplingClock> sampled;
    double interval,first;
    std::size_t samples;
    Clock header;
};
SegySampling sampling_plan(const Record& r,const RecordOutputSpec& output){
    need(output.valid_interval(),u8"采样间隔须为 0 或 1～32767 μs。");
    SegySampling plan{std::nullopt,r.dt,record_first_time(r),r.samples,{}};
    if(output.interval_us){
        need(std::isfinite(r.dt)&&r.dt>0&&plan.first==r.dt,"Fixed SEG-Y sampling requires the native solver clock");
        const double interval=double(output.interval_us)/1e6;
        const double ratio=r.dt/interval,n=std::round(ratio);
        // Anchor the file clock to the first interval boundary covered by the native trace.
        const double tick=std::max(1.,same(ratio,n)?n:std::ceil(ratio));
        const double first=(tick*output.interval_us)/1e6;
        const OutputSamplingSpec spec{OutputSamplingMode::Interval,1,interval,0};
        plan.sampled.emplace(r.dt,spec,first);
        plan.interval=plan.sampled->interval_s();
        plan.first=plan.sampled->first_time();
        plan.samples=plan.sampled->output_samples(r.samples);
        need(plan.samples>0,u8"模拟记录时长未覆盖第一个固定采样时刻；请减小采样间隔或延长模拟时长。");
    }
    plan.header=segy_clock(plan.interval,plan.first,plan.samples);
    return plan;
}
std::pair<Scale,Scale> scales(const Record& r){
    const auto& s=r.source.physical_location;
    std::vector<double> xy{s.x_m+r.world_origin[0],s.y_m+r.world_origin[1]},z{s.z_m,0};
    need(std::isfinite(s.z_m)&&s.z_m>=0,"Forward source depth below model Z=0 must be finite and nonnegative");
    for(const auto& p:r.positions){xy.push_back(p.x_m+r.world_origin[0]);xy.push_back(p.y_m+r.world_origin[1]);z.push_back(-p.z_m);}
    return {scale_for(xy,INT32_MIN,INT32_MAX,"Source/receiver XY"),scale_for(z,INT32_MIN,INT32_MAX,"Elevation/depth")};
}
unsigned count(unsigned mask){return bool(mask&1)+unsigned(bool(mask&2))+unsigned(bool(mask&4));}
std::string json(const std::string& value){std::ostringstream o;o<<'"';for(unsigned char c:value){if(c=='"'||c=='\\')o<<'\\'<<char(c);else if(c<32)o<<"\\u"<<std::hex<<std::setw(4)<<std::setfill('0')<<int(c)<<std::dec;else o<<char(c);}o<<'"';return o.str();}
void close_checked(std::ofstream& out){out.flush();need(bool(out),"Record output flush failed");out.close();need(bool(out),"Record output close failed");}
void publish(const std::filesystem::path& from,const std::filesystem::path& to,bool replace=false){
#ifdef _WIN32
    if(!MoveFileExW(from.c_str(),to.c_str(),MOVEFILE_WRITE_THROUGH|(replace?MOVEFILE_REPLACE_EXISTING:0)))throw std::system_error(GetLastError(),std::system_category(),"Cannot publish output");
#else
    if(replace)std::filesystem::rename(from,to);else{std::filesystem::create_hard_link(from,to);std::filesystem::remove(from);}
#endif
}
std::string component_name(int c){return c<0?"all":c==0?"vx":c==1?"vy":"vz";}
std::string shot_name(std::int32_t id){std::ostringstream o;o<<"shot_"<<std::setw(6)<<std::setfill('0')<<id;return o.str();}
std::string real(double value){std::ostringstream o;o<<std::setprecision(17)<<value;return o.str();}
}

struct SegyOutputTask::State {
    struct File {std::string name;std::uint64_t traces=0;std::size_t samples=0,receivers=0;double dt=0,first=0;unsigned mask=0;bool final=false,owned=false;};
    RecordOutputSpec spec;std::vector<std::int32_t> plan,done;unsigned mask=7;std::filesystem::path dir;std::string id,status="running",reason;
    std::vector<File> files;std::uint64_t line_base=0;
    void manifest(){
        auto tmp=dir/"manifest.json.part";std::ofstream out(tmp,std::ios::binary|std::ios::trunc);need(bool(out),"Cannot write task manifest");
        out<<"{\n\"task_id\":"<<json(id)<<",\n\"status\":"<<json(status)<<",\n\"complete\":"<<(status=="complete"?"true":"false")<<",\n\"reason\":"<<json(reason)
            <<",\n\"segy_revision\":1,\"sample_format\":5,\"record_interval_us\":"<<spec.interval_us
            <<",\"sample_storage\":"<<json(spec.interval_us?"float32 fixed clock; linear interpolation; no antialias filter":"float32 native; no gain or resampling")
            <<",\n\"separate_components\":"<<(spec.separate_components?"true":"false")
            <<",\"per_shot\":"<<(spec.per_shot?"true":"false")<<",\"component_mask\":"<<mask<<",\n\"planned_shot_ids\":[";
        for(std::size_t i=0;i<plan.size();++i){if(i)out<<',';out<<plan[i];}out<<"],\n\"completed_shot_ids\":[";
        for(std::size_t i=0;i<done.size();++i){if(i)out<<',';out<<done[i];}out<<"],\n\"files\":[";
        for(std::size_t i=0;i<files.size();++i){if(i)out<<',';const auto& f=files[i];out<<"{\"name\":"<<json(f.name)<<",\"traces\":"<<f.traces<<",\"complete\":"<<(f.final?"true":"false")<<'}';}
        out<<"],\n\"trace_map\":\"traces.csv\",\"source_parameters\":\"shots.csv\",\n\"receiver_id_scheme\":\"record trace_ids if present, otherwise fixed receiver order 1-based within task\",\n\"coordinates\":\"local Cartesian; X east inline, Y north crossline, Z down; no EPSG; XY=local+world_origin; vertical datum model Z=0\"\n}\n";
        close_checked(out);publish(tmp,dir/"manifest.json",true);
    }
    void remove_parts(){for(const auto& f:files)if(f.owned&&!f.final){std::error_code error;std::filesystem::remove(dir/(f.name+".part"),error);}}
    void stop(const std::string& message,const char* state){status=state;reason=message;remove_parts();manifest();}
    void verify_file(const File& f){
        const auto path=dir/(f.name+".part");need(std::filesystem::file_size(path)==3600+f.traces*(240+4*f.samples),"SEG-Y output size does not match trace/sample counts");
        std::ifstream in(path,std::ios::binary);std::array<unsigned char,400> h{};in.seekg(3200);in.read(reinterpret_cast<char*>(h.data()),h.size());
        need(bool(in)&&segy::u16(h.data()+24)==5&&segy::u16(h.data()+28)==5&&segy::u16(h.data()+300)==256&&segy::u16(h.data()+20)==f.samples&&
            segy::u16(h.data()+16)==std::llround(f.dt*1e6),"SEG-Y binary header verification failed");
    }
    void finish_file(File& f){verify_file(f);publish(dir/(f.name+".part"),dir/f.name);f.final=true;}
    void header(std::ostream& out,const Record& r,const File& f,const Clock& c){
        std::array<char,3200> text;text.fill(' ');
        const std::vector<std::string> rows{
            "WAVE3D SYNTHETIC PRESTACK VELOCITY RECORDS; SEG-Y REVISION 1.0",
            "IEEE 754 FLOAT32 FORMAT 5; BIG ENDIAN; ASCII TEXT; NO EXTENDED HEADERS",
            "COMPONENTS: "+std::string((f.mask&1)?"VX ":"")+((f.mask&2)?"VY ":"")+((f.mask&4)?"VZ":""),
            std::string("ORGANIZATION: ")+(spec.per_shot?"PER SHOT; ":"ALL SHOTS; ")+(spec.separate_components?"COMPONENT FILES":"COMPONENTS TOGETHER"),
            "TRACE ORDER: SHOT EXECUTION ORDER, RECEIVER ORDER, VX VY VZ",
            "ONE COMPONENT PER TRACE; NO STACK, SUM, GAIN, AGC OR NORMALIZATION",
            "COORDINATES: LOCAL CARTESIAN METRES; NO GEODETIC CRS OR EPSG ASSIGNED",
            "X EAST = INLINE, Y NORTH = CROSSLINE, Z DOWN; NO VECTOR ROTATION",
            "VX +EAST CODE14; VY +NORTH CODE13; VZ +DOWN CODE12; SAMPLES IN M/S",
            "XY = LOCAL POSITION + RECORD WORLD_ORIGIN_XY; SEE TRACES.CSV",
            "VERTICAL DATUM: MODEL Z=0; FLAT SOURCE SURFACE ELEVATION=0",
            "RECEIVER ELEVATION=-Z; SOURCE DEPTH=+Z; NO TOPOGRAPHY ASSUMED",
            "TIME: FIRST_SAMPLE_S="+real(f.first),"SAMPLE_INTERVAL_S="+real(f.dt)+"; SAMPLES_PER_TRACE="+std::to_string(f.samples),
            spec.interval_us?"VELOCITY: FIXED OUTPUT CLOCK; LINEAR INTERPOLATION; NO ANTIALIAS FILTER":
                "VELOCITY SAMPLE TIMES FOLLOW THE COMPLETED SOLVER RECEIVER CLOCK",
            "RECORD DELAY IS FIRST SAMPLE TIME, NOT RICKER PEAK DELAY",
            "PER-SHOT SOURCE/WAVELET PARAMETERS AND PRECISE TIMES IN SHOTS.CSV",
            "LINE TRACE NUMBER = TASK LOGICAL TRACE INDEX ACROSS COMPONENT FILES",
            "FILE TRACE NUMBER STARTS AT 1; ORIGINAL TRACE = ZERO_BASED_RX*C+ORDINAL",
            "C=EXPORTED COMPONENT COUNT; ORDINAL IS 1-BASED IN VX,VY,VZ ORDER",
            "STABLE RECEIVER IDS ARE IN TRACES.CSV, NOT IN UNRELATED HEADER FIELDS",
            "ALL TRACES HERE HAVE UNIFORM NS/DT; FLOAT32 AMPLITUDES",
            "CURRENT MERGED OUTPUT REQUIRES THE SAME RECEIVER COUNT FOR ALL SHOTS",
            "HEADER NUMBER FIELDS ARE SIGNED EXCEPT REVISION; OUT-OF-RANGE REJECTED"};
        for(std::size_t i=0;i<rows.size();++i){need(rows[i].size()<=76,"SEG-Y text row too long");char prefix[5];std::snprintf(prefix,sizeof(prefix),"C%02u ",unsigned(i+1));std::copy_n(prefix,4,text.begin()+i*80);std::copy(rows[i].begin(),rows[i].end(),text.begin()+i*80+4);}
        const std::string rev="C39 SEG Y REV1",end="C40 END TEXTUAL HEADER";std::copy(rev.begin(),rev.end(),text.begin()+38*80);std::copy(end.begin(),end.end(),text.begin()+39*80);out.write(text.data(),text.size());
        std::array<unsigned char,400> b{};p16(b.data()+12,r.positions.size()*count(f.mask));p16(b.data()+14,0);p16(b.data()+16,c.micros);p16(b.data()+18,c.micros);p16(b.data()+20,f.samples);p16(b.data()+22,f.samples);p16(b.data()+24,5);p16(b.data()+26,r.positions.size()*count(f.mask));p16(b.data()+28,5);p16(b.data()+30,1);p16(b.data()+48,1);p16(b.data()+50,2);p16(b.data()+52,1);p16(b.data()+54,1);p16(b.data()+300,256);p16(b.data()+302,1);p16(b.data()+304,0);out.write(reinterpret_cast<const char*>(b.data()),b.size());
    }
};
SegyOutputTask::SegyOutputTask()=default;
SegyOutputTask::~SegyOutputTask(){if(active())try{abort("Application closed before all planned shots completed");}catch(...){} }
bool SegyOutputTask::active()const{return state_&&state_->status=="running";}
bool SegyOutputTask::complete()const{return state_&&state_->status=="complete";}
std::size_t SegyOutputTask::completed_shots()const{return state_?state_->done.size():0;}
std::filesystem::path SegyOutputTask::directory()const{return state_?state_->dir:std::filesystem::path{};}
void SegyOutputTask::preflight(const Record& r,unsigned mask,bool require_complete,const RecordOutputSpec& output){
    need(!require_complete||r.source_complete,"Only complete shot records can be exported");need(mask&&!(mask&~7u)&&(mask&r.component_mask)==mask,"Requested components were not recorded");
    need(r.component_known&&r.amplitude_unit_known&&r.amplitude_unit_code==6&&r.coordinates_in_metres,"Forward SEG-Y export requires known velocity in m/s and length coordinates in metres");
    need(r.uniform_time,"Nonuniform trace clocks cannot be merged");(void)sampling_plan(r,output);(void)scales(r);
    need(r.shot_id>0,"Shot record ID must be a positive signed 32-bit number");need(!r.positions.empty()&&r.positions.size()<=4096,"Receiver count must be 1..4096");
    need(r.trace_ids.empty()||r.trace_ids.size()==r.positions.size(),"Receiver ID count mismatch");
    need(r.trace_first_times.empty()||r.trace_first_times.size()==r.positions.size(),"Trace origin count mismatch");need(r.trace_intervals.empty()||r.trace_intervals.size()==r.positions.size(),"Trace interval count mismatch");
    for(auto t:r.trace_first_times)need(t==record_first_time(r),"Per-trace time origins differ");for(auto t:r.trace_intervals)need(t==r.dt,"Per-trace intervals differ");
    if(!require_complete)return;
    const auto stride=r.storage_stride?r.storage_stride:r.samples;need(stride>=r.samples&&stride<=SIZE_MAX/r.positions.size(),"Receiver storage stride/size is invalid");
    for(int c=0;c<3;++c)if(mask&(1u<<c)){need(record_values(r,c).size()>=stride*r.positions.size(),"Receiver sample buffer is incomplete");
        if(require_complete)for(std::size_t i=0;i<r.positions.size();++i){operation_checkpoint(i,r.positions.size(),"Validate SEG-Y sample amplitudes");for(std::size_t j=0;j<r.samples;++j)need(std::isfinite(record_sample(r,c,i,j)),"Non-finite SEG-Y sample");}}
}
void SegyOutputTask::preflight_directory(const RecordOutputSpec& spec){
    const auto root=std::filesystem::u8path(spec.directory);
    need(!spec.directory.empty()&&std::filesystem::is_directory(root),u8"请在观测配置的记录输出中选择一个有效输出目录。");
    static std::atomic<std::uint64_t> serial{0};std::filesystem::path directory;
    for(int i=0;i<100;++i){auto candidate=root/(".wave3d-preflight-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())+"-"+std::to_string(serial++));
        if(std::filesystem::create_directory(candidate)){directory=std::move(candidate);break;}}
    need(!directory.empty(),u8"输出目录无法创建预检临时目录。");
    const auto probe=directory/"write.probe",committed=directory/"rename.probe";
    try{
        operation_checkpoint(0,1,"Check recording output directory");
        std::ofstream out(probe,std::ios::binary);need(bool(out),u8"输出目录不可写。");out.put('1');close_checked(out);
        std::filesystem::rename(probe,committed);need(std::filesystem::remove(committed),u8"无法清理输出预检文件。");
        need(std::filesystem::remove(directory),u8"无法清理输出预检目录。");
    }catch(...){std::error_code error;std::filesystem::remove(probe,error);std::filesystem::remove(committed,error);std::filesystem::remove(directory,error);throw;}
}
void SegyOutputTask::begin(const RecordOutputSpec& spec,std::vector<std::int32_t> ids,unsigned mask){
    need(spec.valid_interval(),u8"采样间隔须为 0 或 1～32767 μs。");
    need(!active(),"Output task already active");need(!ids.empty()&&ids.size()<=100&&mask&&!(mask&~7u),"Invalid output shot/component plan");std::set<std::int32_t> unique;for(auto id:ids)need(id>0&&unique.insert(id).second,"Shot IDs must be positive and unique");
    const auto root=std::filesystem::u8path(spec.directory);need(!spec.directory.empty()&&std::filesystem::is_directory(root),"Choose an existing, writable output directory");
    auto s=std::make_unique<State>();s->spec=spec;s->spec.per_shot=ids.size()==1||spec.per_shot;s->plan=std::move(ids);s->mask=mask;
    static std::atomic<std::uint64_t> nonce{0};const auto now=std::chrono::system_clock::now();const auto time=std::chrono::system_clock::to_time_t(now);std::tm tm{};
#ifdef _WIN32
    gmtime_s(&tm,&time);
#else
    gmtime_r(&time,&tm);
#endif
    std::ostringstream stamp;stamp<<std::put_time(&tm,"wave3d_%Y%m%dT%H%M%SZ_");
    bool made=false;for(int i=0;i<100&&!made;++i){s->id=stamp.str()+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())+"_"+std::to_string(nonce++);s->dir=root/s->id;made=std::filesystem::create_directory(s->dir);}need(made,"Cannot create unique output task directory");
    state_=std::move(s);
    try{std::ofstream traces(state_->dir/"traces.csv",std::ios::binary),shots(state_->dir/"shots.csv",std::ios::binary);need(bool(traces)&&bool(shots),"Cannot write selected output directory");
        traces<<"shot_id,receiver_id,receiver_index,file,file_trace,line_trace,record_trace,component,sx_m,sy_m,sz_m,rx_m,ry_m,rz_m,first_sample_s,dt_s,samples,xy_scalar,z_scalar,time_scalar\n";
        shots<<"shot_id,sx_local_m,sy_local_m,sz_local_m,origin_x_m,origin_y_m,first_sample_s,dt_s,samples,source_kind,ricker_frequency_hz,ricker_peak_delay_s,ricker_peak_rate_s_inv,source_origin_time_s,mxx_nm,myy_nm,mzz_nm,mxy_nm,mxz_nm,myz_nm,traction_pa,contact_x_m,contact_y_m,complete";
        if(spec.interval_us)shots<<",native_dt_s,native_first_sample_s,native_samples";
        shots<<'\n';
        close_checked(traces);close_checked(shots);state_->manifest();
    }catch(const std::exception& e){state_->status="failed";state_->reason=e.what();try{state_->manifest();}catch(...){}throw;}
}
void SegyOutputTask::append(const Record& r){
    need(active(),"No active output task");auto& s=*state_;
    try{
        preflight(r,s.mask,true,s.spec);need(s.done.size()<s.plan.size()&&r.shot_id==s.plan[s.done.size()],"Completed shot does not match frozen execution plan");
        const auto plan=sampling_plan(r,s.spec);
        const auto clock_data=plan.header;const auto coordinate_scales=scales(r);const auto xy=coordinate_scales.first,z=coordinate_scales.second;const auto components=count(s.mask);
        need(s.line_base+std::uint64_t(r.positions.size())*components<=INT32_MAX,"Task line trace number exceeds SEG-Y int32 range");
        std::ofstream mapping(s.dir/"traces.csv",std::ios::binary|std::ios::app);need(bool(mapping),"Cannot append trace manifest");mapping<<std::setprecision(17);
        std::vector<std::size_t> touched;
        for(int component_group=-1;component_group<3;++component_group){if(s.spec.separate_components?(component_group<0||!(s.mask&(1u<<component_group))):component_group!=-1)continue;
            const unsigned file_mask=component_group<0?s.mask:1u<<component_group;
            const std::string filename=(s.spec.per_shot?shot_name(r.shot_id):"survey")+"_"+component_name(component_group)+".sgy";
            auto it=std::find_if(s.files.begin(),s.files.end(),[&](const auto& f){return f.name==filename;});
            if(it==s.files.end()){State::File f;f.name=filename;f.samples=plan.samples;f.receivers=r.positions.size();f.dt=plan.interval;f.first=plan.first;f.mask=file_mask;s.files.push_back(f);it=s.files.end()-1;}
            auto& f=*it;need(!f.final&&f.samples==plan.samples&&f.dt==plan.interval&&f.first==plan.first&&f.receivers==r.positions.size(),"Merged SEG-Y requires equal samples, interval, first-sample time and receiver count for every shot");
            const auto path=s.dir/(filename+".part");if(f.traces)need(std::filesystem::file_size(path)==3600+f.traces*(240+4*f.samples),"Partial output changed outside the task");else need(!std::filesystem::exists(path)&&!std::filesystem::exists(s.dir/filename),"Output file already exists; refusing overwrite");
            std::ofstream out(path,std::ios::binary|(f.traces?std::ios::app:std::ios::trunc));need(bool(out),"Cannot open SEG-Y output");if(!f.traces){f.owned=true;s.header(out,r,f,clock_data);}
            std::vector<unsigned char> samples(plan.samples*4);
            std::vector<float> interpolated(plan.sampled?plan.samples:0);
            for(std::size_t receiver=0;receiver<r.positions.size();++receiver){operation_checkpoint(receiver,r.positions.size(),"Write completed SEG-Y shot");unsigned ordinal=0;
                for(int c=0;c<3;++c){if(!(s.mask&(1u<<c)))continue;const auto trace_in_shot=receiver*components+ordinal+1;const auto logical=s.line_base+trace_in_shot;++ordinal;if(!(file_mask&(1u<<c)))continue;
                    std::array<unsigned char,240> h{};p32(h.data(),logical);p32(h.data()+4,++f.traces);p32(h.data()+8,r.shot_id);p32(h.data()+12,trace_in_shot);p32(h.data()+16,r.energy_source_id);p32(h.data()+20,r.shot_id);p32(h.data()+24,receiver*count(file_mask)+(s.spec.separate_components?1:ordinal));
                    p16(h.data()+28,segy::identification(c));p16(h.data()+30,1);p16(h.data()+32,1);p16(h.data()+34,1);
                    const auto& p=r.positions[receiver];const auto& source=r.source.physical_location;const double sx=source.x_m+r.world_origin[0],sy=source.y_m+r.world_origin[1],rx=p.x_m+r.world_origin[0],ry=p.y_m+r.world_origin[1];
                    p32(h.data()+40,encoded(-p.z_m,z));p32(h.data()+44,0);p32(h.data()+48,encoded(source.z_m,z));p16(h.data()+68,z.scalar);p16(h.data()+70,xy.scalar);
                    p32(h.data()+72,encoded(sx,xy));p32(h.data()+76,encoded(sy,xy));p32(h.data()+80,encoded(rx,xy));p32(h.data()+84,encoded(ry,xy));p16(h.data()+88,1);
                    p16(h.data()+108,clock_data.delay);p16(h.data()+114,plan.samples);p16(h.data()+116,clock_data.micros);p16(h.data()+202,6);p16(h.data()+214,clock_data.time_scalar);
                    out.write(reinterpret_cast<const char*>(h.data()),h.size());
                    const auto read=[&](std::size_t j){return record_sample(r,c,receiver,j);};
                    if(plan.sampled)plan.sampled->read_block(0,plan.samples,r.samples,read,interpolated.data());
                    for(std::size_t j=0;j<plan.samples;++j){const float value=plan.sampled?interpolated[j]:read(j);std::uint32_t bits=0;std::memcpy(&bits,&value,4);p32(samples.data()+j*4,bits);}
                    out.write(reinterpret_cast<const char*>(samples.data()),samples.size());need(bool(out),"SEG-Y sample write failed");
                    mapping<<r.shot_id<<','<<(r.trace_ids.empty()?std::int32_t(receiver+1):r.trace_ids[receiver])<<','<<receiver+1<<','<<filename<<','<<f.traces<<','<<logical<<','<<trace_in_shot<<','<<component_name(c)<<','<<sx<<','<<sy<<','<<source.z_m<<','<<rx<<','<<ry<<','<<p.z_m<<','<<plan.first<<','<<plan.interval<<','<<plan.samples<<','<<xy.scalar<<','<<z.scalar<<','<<clock_data.time_scalar<<'\n';
                }}
            close_checked(out);s.verify_file(f);touched.push_back(std::size_t(it-s.files.begin()));
        }
        close_checked(mapping);
        if(s.spec.per_shot)for(auto index:touched)s.finish_file(s.files[index]);
        std::ofstream shots(s.dir/"shots.csv",std::ios::binary|std::ios::app);need(bool(shots),"Cannot append shot manifest");shots<<std::setprecision(17);const auto& source=r.source;const auto& m=source.moment;
        shots<<r.shot_id<<','<<source.physical_location.x_m<<','<<source.physical_location.y_m<<','<<source.physical_location.z_m<<','<<r.world_origin[0]<<','<<r.world_origin[1]<<','<<plan.first<<','<<plan.interval<<','<<plan.samples<<','<<(r.surface_load?"surface_traction":"moment_tensor")<<','<<(r.surface_load?r.surface_load->frequency_hz:source.wavelet.dominant_frequency_hz)<<','<<(r.surface_load?r.surface_load->delay_s:source.wavelet.peak_delay_s)<<','<<(r.surface_load?std::string{}:real(source.wavelet.peak_rate_s_inv))<<','<<source.origin_time_s<<','<<m.m_xx_nm<<','<<m.m_yy_nm<<','<<m.m_zz_nm<<','<<m.m_xy_nm<<','<<m.m_xz_nm<<','<<m.m_yz_nm<<','<<(r.surface_load?r.surface_load->peak_traction_z_pa:0)<<','<<(r.surface_load?r.surface_load->width_x_m:0)<<','<<(r.surface_load?r.surface_load->width_y_m:0)<<",true";
        if(s.spec.interval_us)shots<<','<<r.dt<<','<<record_first_time(r)<<','<<r.samples;
        shots<<'\n';close_checked(shots);
        s.done.push_back(r.shot_id);s.line_base+=r.positions.size()*components;
        if(s.done.size()==s.plan.size()){if(!s.spec.per_shot)for(auto& f:s.files)s.finish_file(f);s.status="complete";}
        s.manifest();
    }catch(const OperationCancelled& e){try{s.stop(e.what(),"aborted");}catch(...){}throw;}
    catch(const std::exception& e){try{s.stop(e.what(),"failed");}catch(...){}throw;}
}
void SegyOutputTask::abort(const std::string& reason){if(active())state_->stop(reason,"aborted");}
}
