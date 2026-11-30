#include "scientific_plot_exporter.hpp"
#include <fstream>
#include <iomanip>
#include <chrono>
#include <atomic>
#include <sstream>
#include <cstring>
#include <locale>
#ifdef _WIN32
#include <windows.h>
#endif

namespace workbench {namespace {
const char* formats[]{"png","pdf","svg"};
std::string quoted(const std::string& s){std::ostringstream o;o<<'"';for(unsigned char c:s){if(c=='"'||c=='\\')o<<'\\'<<char(c);else if(c<32)o<<"\\u00"<<std::hex<<std::setw(2)<<std::setfill('0')<<int(c)<<std::dec;else o<<char(c);}o<<'"';return o.str();}
void checked(bool ok,const char* text){if(!ok)throw std::runtime_error(text);}
void floats(std::ofstream& out,const float* values,std::size_t count){
    static_assert(sizeof(float)==4&&std::numeric_limits<float>::is_iec559);const std::uint32_t endian=1;checked(*reinterpret_cast<const unsigned char*>(&endian)==1,"Snapshot requires a little-endian host");
    for(std::size_t i=0;i<count;++i)if(!std::isfinite(values[i]))throw std::runtime_error("Scientific plot input contains NaN/Inf");
    out.write(reinterpret_cast<const char*>(values),std::streamsize(count*sizeof(float)));checked(bool(out),"Cannot write scientific plot binary data");
}
std::string tail(const std::filesystem::path& path){std::ifstream in(path,std::ios::binary);if(!in)return {};in.seekg(0,std::ios::end);const auto bytes=in.tellg();if(bytes>std::streamoff(4096)){in.seekg(bytes-std::streamoff(4096));std::string skip;std::getline(in,skip);}else in.seekg(0);return {std::istreambuf_iterator<char>(in),{}};}
#ifdef _WIN32
struct Handle {HANDLE h=INVALID_HANDLE_VALUE;~Handle(){if(h&&h!=INVALID_HANDLE_VALUE)CloseHandle(h);}Handle()=default;explicit Handle(HANDLE v):h(v){};Handle(const Handle&)=delete;};
std::wstring win_quote(const std::wstring& s){std::wstring r=L"\"";unsigned slashes=0;for(wchar_t c:s){if(c==L'\\'){++slashes;continue;}if(c==L'"')r.append(slashes*2+1,L'\\');else r.append(slashes,L'\\');slashes=0;r+=c;}r.append(slashes*2,L'\\');return r+L'"';}
std::filesystem::path python_path(const std::filesystem::path& input){
    std::vector<wchar_t> result(32768);const DWORD n=SearchPathW(nullptr,input.c_str(),L".exe",DWORD(result.size()),result.data(),nullptr);
    if(!n||n>=result.size()||!std::filesystem::is_regular_file(result.data()))throw std::runtime_error("Python interpreter not found; select python.exe (a command with arguments is not supported)");
    return result.data();
}
#endif
}
std::filesystem::path ScientificPlotExporter::create_job(const std::filesystem::path& directory){
    checked(!directory.empty(),"Choose a scientific plot output directory");std::filesystem::create_directories(directory);
    static std::atomic<unsigned> next{0};const auto now=std::chrono::system_clock::now().time_since_epoch().count();
    for(unsigned attempt=0;attempt<100;++attempt){const auto job=directory/("wave3d_plot_"+std::to_string(now)+"_"+std::to_string(next++));if(std::filesystem::create_directory(job))return std::filesystem::absolute(job);}
    throw std::runtime_error("Cannot create a unique scientific plot job");
}
void ScientificPlotExporter::write_snapshot(const std::filesystem::path& job,const ScientificPlotSnapshot& s,const Record* r){
    const auto& o=s.options;checked(o.kind>=0&&o.kind<4&&o.format>=0&&o.format<3,"Unknown plot type/format");
    checked(o.normalization>=0&&o.normalization<=2&&o.dpi>=72&&o.dpi<=1200&&std::isfinite(o.width_inches)&&o.width_inches>=2&&o.width_inches<=30&&std::isfinite(o.height_inches)&&o.height_inches>=2&&o.height_inches<=30,"Invalid plot settings");
    const char* kinds[]{"wavefield","gather","wiggle","trace"};const char* names[]{"Vx","Vy","Vz","Magnitude","Pressure"};
    checked(o.component>=0&&o.component<(o.kind==0?5:3),"Unsupported scientific plot component");
    checked(std::isfinite(o.clip_percentile)&&o.clip_percentile>0&&o.clip_percentile<=100&&std::isfinite(o.wiggle_scale)&&o.wiggle_scale>0&&o.wiggle_scale<=10&&o.max_traces>=1&&o.max_traces<=1000,"Invalid clipping or wiggle settings");
    checked(o.width_inches*o.height_inches*double(o.dpi)*o.dpi<=100000000,"Figure exceeds 100 megapixels");
    wave3d::require_valid_grid_geometry(s.grid);for(double origin:s.origin)checked(std::isfinite(origin),"Nonfinite model coordinate origin");
    const auto partial=job/"task.json.part";checked(!std::filesystem::exists(job/"task.json")&&!std::filesystem::exists(job/"data.f32"),"Scientific plot job already contains data");
    std::ofstream data(job/"data.f32",std::ios::binary);checked(bool(data),"Cannot create scientific plot data");
    std::size_t rows=s.rows,cols=s.columns,first=o.first_receiver,count=0;
    constexpr std::size_t maximum_samples=std::size_t(2)*1024*1024*1024/sizeof(float);
    if(o.kind==0){checked(rows&&cols&&cols<=maximum_samples&&rows<=maximum_samples/cols&&s.pixels.size()==rows*cols,"Invalid or excessive wavefield snapshot shape");floats(data,s.pixels.data(),s.pixels.size());}
    else{
        checked(r&&r->samples&&!r->positions.empty()&&r->uniform_time,"No uniform-time receiver record available");
        checked(r->component_mask&(1u<<o.component),"Requested record component is unavailable");
        checked(r->component_known&&r->amplitude_unit_known,"Record component or amplitude unit is unknown");
        checked(r->coordinates_in_metres,"Record coordinate units are unknown or not metres");
        checked(std::isfinite(r->dt)&&r->dt>0&&std::isfinite(record_first_time(*r)),"Invalid record clock");
        checked((r->trace_first_times.empty()||r->trace_first_times.size()==r->positions.size())&&(r->trace_intervals.empty()||r->trace_intervals.size()==r->positions.size()),"Invalid per-trace clocks");
        for(std::size_t i=0;i<r->positions.size();++i){
            checked(r->trace_first_times.empty()||r->trace_first_times[i]==record_first_time(*r),"Nonuniform trace start times are not supported");
            checked(r->trace_intervals.empty()||r->trace_intervals[i]==r->dt,"Nonuniform trace intervals are not supported");
        }
        const auto stride=r->storage_stride?r->storage_stride:r->samples;
        checked(stride>=r->samples&&first<r->positions.size(),"Invalid receiver range/storage stride");
        count=o.kind==3?1:o.receiver_count?o.receiver_count:r->positions.size()-first;
        checked(count<=r->positions.size()-first,"Receiver range exceeds the current record");
        checked(count&&r->positions.size()<=std::numeric_limits<std::size_t>::max()/stride,"Receiver dimensions overflow");
        const auto& values=record_values(*r,o.component);checked(values.size()>=(r->positions.size()-1)*stride+r->samples,"Incomplete receiver buffer");
        checked(r->trace_ids.empty()||r->trace_ids.size()==r->positions.size(),"Receiver IDs do not match positions");
        rows=count;cols=r->samples;
        checked(cols<=maximum_samples&&rows<=maximum_samples/cols,"Plot snapshot exceeds the 2 GiB renderer limit");
        for(std::size_t receiver=first;receiver<first+count;++receiver){operation_checkpoint(receiver-first,count,"Snapshot receiver traces");floats(data,values.data()+receiver*stride,r->samples);}
    }
    data.close();checked(!data.fail(),"Cannot finish plot data");
    std::ofstream out(partial,std::ios::binary);checked(bool(out),"Cannot create plot JSON");out.imbue(std::locale::classic());out<<std::setprecision(17);
    out<<"{\"schema\":\"wave3d.scientific_plot\",\"version\":1,\"kind\":"<<quoted(kinds[o.kind])<<",\"component\":"<<quoted(names[o.component]);
    out<<",\"amplitude_unit\":"<<quoted(o.kind==0?(o.component==4?"Pa":"m/s"):r->amplitude_unit);
    out<<",\"data\":{\"file\":\"data.f32\",\"dtype\":\"float32\",\"byte_order\":\"little\",\"order\":\"C\",\"shape\":["<<rows<<','<<cols<<"]}";
    const auto& g=s.grid;out<<",\"grid\":{\"shape_xyz\":["<<g.nx<<','<<g.ny<<','<<g.nz<<"],\"spacing_m\":["<<g.dx_m<<','<<g.dy_m<<','<<g.dz_m<<"],\"origin_m\":["<<s.origin[0]<<','<<s.origin[1]<<','<<s.origin[2]<<"],\"axes\":\"X east, Y north, Z positive down; local model metres plus origin\"}";
    out<<",\"snapshot\":{\"revision\":"<<s.revision<<",\"completed_steps\":"<<s.completed_steps;
    if(o.kind==0)out<<",\"velocity_time_s\":"<<s.velocity_time<<",\"stress_time_s\":"<<s.stress_time<<",\"field_time_s\":"<<(o.component==4?s.stress_time:s.velocity_time);
    out<<"}";
    if(o.kind==0){checked(o.axis>=0&&o.axis<=2&&o.layer>=0,"Invalid slice");const int normal[]{2,1,0};out<<",\"slice\":{\"plane\":"<<quoted(o.axis==0?"XY":o.axis==1?"XZ":"YZ")<<",\"normal_axis\":"<<normal[o.axis]<<",\"layer\":"<<o.layer<<",\"collocation\":\"physical nodes; staggered velocities averaged to nodes, pressure=-(sxx+syy+szz)/3; halo/CPML excluded\"}";}
    else{
        out<<",\"record\":{\"shot_id\":"<<r->shot_id<<",\"first_time_s\":"<<record_first_time(*r)<<",\"dt_s\":"<<r->dt<<",\"samples\":"<<r->samples<<",\"sampling\":\"actual archived record clock, independent of solver or output draft\",\"source_complete\":"<<(r->source_complete?"true":"false")<<",\"trace_ids\":[";
        for(std::size_t i=0;i<count;++i){if(i)out<<',';out<<(r->trace_ids.empty()?std::int64_t(first+i+1):r->trace_ids[first+i]);}out<<"],\"receiver_indices\":[";
        for(std::size_t i=0;i<count;++i){if(i)out<<',';out<<first+i;}out<<"],\"positions_local_m\":[";
        for(std::size_t i=0;i<count;++i){if(i)out<<',';const auto& p=r->positions[first+i];checked(std::isfinite(p.x_m)&&std::isfinite(p.y_m)&&std::isfinite(p.z_m),"Nonfinite receiver coordinates");out<<'['<<p.x_m<<','<<p.y_m<<','<<p.z_m<<']';}
        const double frequency=r->surface_load?r->surface_load->frequency_hz:r->source.wavelet.dominant_frequency_hz;
        const double delay=r->surface_load?r->surface_load->delay_s:r->source.wavelet.peak_delay_s;
        checked(std::isfinite(frequency)&&std::isfinite(delay),"Invalid source time metadata");
        out<<"],\"time_definition\":\"t=first_time+sample*dt; native velocity is sampled after a complete step; Ricker delay is not record delay\",\"source_type\":"<<quoted(r->surface_load?"surface_traction":"moment_tensor")<<",\"ricker_frequency_hz\":"<<frequency<<",\"ricker_peak_delay_s\":"<<delay<<"}";
    }
    const char* norms[]{"none","global","per_trace"};out<<",\"plot\":{\"format\":"<<quoted(formats[o.format])<<",\"dpi\":"<<o.dpi<<",\"width_inches\":"<<o.width_inches<<",\"height_inches\":"<<o.height_inches<<",\"normalization\":"<<quoted(norms[o.normalization])<<",\"clip_percentile\":"<<o.clip_percentile<<",\"wiggle_scale\":"<<o.wiggle_scale<<",\"max_traces\":"<<o.max_traces<<",\"max_wiggle_points\":4000,\"symmetric\":"<<(o.component==3&&o.kind==0?"false":"true")<<"}}\n";
    out.close();checked(!out.fail(),"Cannot finish plot JSON");std::filesystem::rename(partial,job/"task.json");
}
void ScientificPlotExporter::run_python(const std::filesystem::path& interpreter,const std::filesystem::path& script,const std::filesystem::path& job,int format){
    checked(format>=0&&format<3&&std::filesystem::is_regular_file(script),"Scientific plotting script is missing beside the executable");
#ifdef _WIN32
    const auto python=python_path(interpreter);SECURITY_ATTRIBUTES sa{sizeof(sa),nullptr,TRUE};
    Handle log(CreateFileW((job/"python.log").c_str(),GENERIC_WRITE,FILE_SHARE_READ,&sa,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr));
    checked(log.h!=INVALID_HANDLE_VALUE,"Cannot create Python log");Handle input(CreateFileW(L"NUL",GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE,&sa,OPEN_EXISTING,0,nullptr));checked(input.h!=INVALID_HANDLE_VALUE,"Cannot open process input");
    SIZE_T bytes=0;InitializeProcThreadAttributeList(nullptr,1,0,&bytes);std::vector<unsigned char> attrs(bytes);
    auto* list=reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attrs.data());checked(InitializeProcThreadAttributeList(list,1,0,&bytes)!=FALSE,"Cannot initialize process attributes");
    struct Attributes {LPPROC_THREAD_ATTRIBUTE_LIST p;~Attributes(){DeleteProcThreadAttributeList(p);}} cleanup{list};
    HANDLE handles[]{log.h,input.h};checked(UpdateProcThreadAttribute(list,0,PROC_THREAD_ATTRIBUTE_HANDLE_LIST,handles,sizeof(handles),nullptr,nullptr)!=FALSE,"Cannot restrict Python inherited handles");
    STARTUPINFOEXW start{};start.StartupInfo.cb=sizeof(start);start.StartupInfo.dwFlags=STARTF_USESTDHANDLES;start.StartupInfo.hStdOutput=start.StartupInfo.hStdError=log.h;start.StartupInfo.hStdInput=input.h;start.lpAttributeList=list;
    auto command=win_quote(python.wstring())+L" -B -X utf8 "+win_quote(script.wstring())+L" "+win_quote((job/"task.json").wstring());PROCESS_INFORMATION info{};
    checked(CreateProcessW(python.c_str(),command.data(),nullptr,nullptr,TRUE,CREATE_NO_WINDOW|EXTENDED_STARTUPINFO_PRESENT,nullptr,job.c_str(),&start.StartupInfo,&info)!=FALSE,"Cannot launch Python interpreter (CreateProcessW)");
    Handle process(info.hProcess),thread(info.hThread);
    try{for(;;){const auto wait=WaitForSingleObject(process.h,50);if(wait==WAIT_OBJECT_0)break;checked(wait==WAIT_TIMEOUT,"Cannot wait for Python");operation_checkpoint(0,1,"Python scientific plotting");}}
    catch(...){TerminateProcess(process.h,1);WaitForSingleObject(process.h,5000);throw;}
    DWORD code=1;checked(GetExitCodeProcess(process.h,&code)!=FALSE,"Cannot read Python exit status");
    if(code)throw std::runtime_error("Python plotting failed (exit "+std::to_string(code)+"). "+tail(job/"python.log"));
    const auto output=job/(std::string("figure.")+formats[format]);checked(std::filesystem::is_regular_file(output)&&std::filesystem::file_size(output)>0&&std::filesystem::is_regular_file(job/"result.json"),"Python exited without a completed scientific figure");
#else
    (void)interpreter;(void)script;(void)job;throw std::runtime_error("Python plotting process currently requires Windows");
#endif
}
void ScientificPlotExporter::start(const std::filesystem::path& python,const std::filesystem::path& script,const std::filesystem::path& job,int format){
    checked(!busy(),"Another scientific plot is running");checked(format>=0&&format<3,"Invalid plot format");output_=job/(std::string("figure.")+formats[format]);failed_=false;message_=u8"正在绘制科研图…";
    worker_.start("Scientific plotting",[python,script,job,format](CpuTask&){run_python(python,script,job,format);});
}
bool ScientificPlotExporter::poll(){if(!worker_.poll())return false;failed_=worker_.result()!=CpuTask::Result::Success;message_=failed_?std::string(u8"科研图导出失败：")+worker_.error():std::string(u8"科研图已导出：")+output_.u8string();return true;}
}
