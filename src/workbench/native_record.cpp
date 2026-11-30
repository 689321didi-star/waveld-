#include "native_record.hpp"
#include "operation.hpp"
#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <string_view>

namespace workbench {
namespace {
constexpr std::size_t header_size=96;
constexpr char magic[8]{'W','3','D','R','A','W','1','\0'};
void require(bool value,const char* message){if(!value)throw std::runtime_error(message);}
std::uint64_t product(std::uint64_t a,std::uint64_t b){require(!a||b<=std::numeric_limits<std::uint64_t>::max()/a,"W3DR count multiplication overflows");return a*b;}
std::size_t size_value(std::uint64_t n){require(n<=std::numeric_limits<std::size_t>::max(),"W3DR count exceeds this platform");return std::size_t(n);}
void put32(unsigned char* p,std::uint32_t v){for(int i=0;i<4;++i)p[i]=static_cast<unsigned char>(v>>(8*i));}
void put64(unsigned char* p,std::uint64_t v){for(int i=0;i<8;++i)p[i]=static_cast<unsigned char>(v>>(8*i));}
std::uint32_t get32(const unsigned char* p){std::uint32_t v=0;for(int i=0;i<4;++i)v|=std::uint32_t(p[i])<<(8*i);return v;}
std::uint64_t get64(const unsigned char* p){std::uint64_t v=0;for(int i=0;i<8;++i)v|=std::uint64_t(p[i])<<(8*i);return v;}
std::uint64_t bits(double v){std::uint64_t n;std::memcpy(&n,&v,8);return n;}
double real(std::uint64_t n){double v;std::memcpy(&v,&n,8);return v;}
std::uint32_t crc_update(std::uint32_t crc,const unsigned char* p,std::size_t count){
    static const auto table=[](){std::array<std::uint32_t,256> t{};for(std::uint32_t i=0;i<256;++i){auto c=i;for(int k=0;k<8;++k)c=(c>>1)^((c&1)?0xedb88320u:0);t[i]=c;}return t;}();
    for(std::size_t i=0;i<count;++i)crc=(crc>>8)^table[(crc^p[i])&255];return crc;
}
std::uint32_t crc(const std::vector<unsigned char>& b){return crc_update(0xffffffffu,b.data(),b.size())^0xffffffffu;}
bool utf8(std::string_view s){
    for(std::size_t i=0;i<s.size();){const auto a=static_cast<unsigned char>(s[i++]);if(!a)return false;if(a<0x80)continue;
        int continuation=0;std::uint32_t value=0,minimum=0;
        if(a>=0xc2&&a<=0xdf){continuation=1;value=a&31;minimum=0x80;}
        else if(a>=0xe0&&a<=0xef){continuation=2;value=a&15;minimum=0x800;}
        else if(a>=0xf0&&a<=0xf4){continuation=3;value=a&7;minimum=0x10000;}else return false;
        if(s.size()-i<std::size_t(continuation))return false;
        while(continuation--){const auto b=static_cast<unsigned char>(s[i++]);if((b&0xc0)!=0x80)return false;value=(value<<6)|(b&63);}
        if(value<minimum||value>0x10ffff||(value>=0xd800&&value<=0xdfff))return false;
    }return true;
}
struct Encoder {
    std::vector<unsigned char> data;
    void u32(std::uint32_t n){const auto at=data.size();data.resize(at+4);put32(data.data()+at,n);}
    void u64(std::uint64_t n){const auto at=data.size();data.resize(at+8);put64(data.data()+at,n);}
    void i32(std::int32_t n){u32(std::uint32_t(n));}
    void f64(double n){require(std::isfinite(n),"W3DR metadata must be finite");u64(bits(n));}
    void text(const std::string& s){require(s.size()<=65536&&utf8(s),"W3DR names must be bounded UTF-8 without NUL");u32(std::uint32_t(s.size()));data.insert(data.end(),s.begin(),s.end());}
};
struct Decoder {
    const std::vector<unsigned char>& data;std::size_t offset=0;
    const unsigned char* take(std::size_t n){require(n<=data.size()-offset,"Truncated W3DR metadata field");const auto* p=data.data()+offset;offset+=n;return p;}
    std::uint32_t u32(){return get32(take(4));}
    std::uint64_t u64(){return get64(take(8));}
    std::int32_t i32(){const auto n=u32();std::int32_t v;std::memcpy(&v,&n,4);return v;}
    double f64(){const auto v=real(u64());require(std::isfinite(v),"W3DR metadata contains a non-finite value");return v;}
    std::string text(){const auto n=u32();require(n<=65536,"W3DR text length exceeds its limit");const auto* p=take(n);std::string s(reinterpret_cast<const char*>(p),n);require(utf8(s),"W3DR text is not valid UTF-8");return s;}
};
unsigned components(unsigned mask){require(mask&&!(mask&~7u),"Invalid W3DR component mask");return unsigned(bool(mask&1))+unsigned(bool(mask&2))+unsigned(bool(mask&4));}
void valid_vector_count(std::size_t count,std::size_t receivers){require(!count||count==receivers,"W3DR optional trace metadata has the wrong count");}
void validate_metadata(const Record& r,const OutputSamplingSpec& spec,bool check_output_clock=true){
    require(r.spatial_order==r.grid.spatial_order,"Record spatial order differs from grid");
    require((r.spatial_order==4||r.spatial_order==8||r.spatial_order==12)&&(r.propagation_precision==0||r.propagation_precision==1),"Unsupported record spatial order or propagation precision");
    if(r.surface_load){const auto prepared=wave3d::prepare_surface_traction(r.grid,*r.surface_load);
        require(r.source.physical_location.x_m==r.surface_load->centre_m.x_m&&r.source.physical_location.y_m==r.surface_load->centre_m.y_m&&r.source.physical_location.z_m==0,"Surface record source geometry mismatch");(void)prepared;}
    require(r.positions.size()>0&&r.positions.size()<=4096&&r.samples>0,"W3DR requires native samples and 1..4096 receivers");
    (void)components(r.component_mask);require(std::isfinite(r.dt)&&r.dt>0&&std::isfinite(record_first_time(r)),"W3DR dt/origin must be finite, with dt positive");
    require(!std::isinf(r.first_time),"W3DR first-sample time cannot be infinite");
    valid_vector_count(r.trace_ids.size(),r.positions.size());valid_vector_count(r.trace_first_times.size(),r.positions.size());valid_vector_count(r.trace_intervals.size(),r.positions.size());valid_vector_count(r.cmp_indices.size(),r.positions.size());
    require(!r.amplitude_unit_known||(r.amplitude_unit_code>=1&&r.amplitude_unit_code<=9),"W3DR known amplitude unit has an invalid standard code");
    require(r.shot_index_x>=0&&r.shot_index_y>=0,"W3DR shot indices must be nonnegative");
    require(std::isfinite(spec.interval_s)&&spec.interval_s>=0,"W3DR output interval must be finite and nonnegative");
    if(check_output_clock)(void)OutputSamplingClock(r.dt,spec);
    require((!r.grid.nx&&!r.grid.ny&&!r.grid.nz)||(r.grid.nx&&r.grid.ny&&r.grid.nz),"W3DR grid must have three known or three unknown dimensions");
    for(float spacing:{r.grid.dx_m,r.grid.dy_m,r.grid.dz_m})require(std::isfinite(spacing)&&spacing>=0,"Invalid W3DR grid spacing");
    if(r.grid.nx)require(r.grid.dx_m>0&&r.grid.dy_m>0&&r.grid.dz_m>0,"Known W3DR grid requires positive spacings");
    require(std::isfinite(r.cmp_bin[0])&&std::isfinite(r.cmp_bin[1])&&((r.cmp_bin[0]==0&&r.cmp_bin[1]==0)||(r.cmp_bin[0]>0&&r.cmp_bin[1]>0)),"W3DR CMP widths must be positive, or both zero for unknown");
    for(double t:r.trace_first_times)require(std::isfinite(t)&&(!r.uniform_time||t==record_first_time(r)),"W3DR uniform trace origin is inconsistent");
    for(double t:r.trace_intervals)require(std::isfinite(t)&&t>0&&(!r.uniform_time||t==r.dt),"W3DR uniform trace interval is inconsistent");
}
struct RecordProvenance {
    NativeRecordKind kind=NativeRecordKind::Native;
    double dt=0,first=0;
    std::size_t samples=0;
    bool output_complete=false;
    std::string interpolation="none (native samples copied)";
};
std::vector<unsigned char> encode_metadata(const Record& r,const OutputSamplingSpec& spec,const RecordProvenance& original,double output_dt,double output_first){
    Encoder e;const auto& g=r.grid;
    for(auto n:{g.nx,g.ny,g.nz,g.halo,g.x_boundary.lower_absorbing,g.x_boundary.upper_absorbing,g.y_boundary.lower_absorbing,g.y_boundary.upper_absorbing,g.z_boundary.lower_absorbing,g.z_boundary.upper_absorbing})e.u64(n);
    e.f64(g.dx_m);e.f64(g.dy_m);e.f64(g.dz_m);
    const auto& s=r.source;for(double n:{s.physical_location.x_m,s.physical_location.y_m,s.physical_location.z_m,s.storage_location.x,s.storage_location.y,s.storage_location.z,s.origin_time_s,
        s.moment.m_xx_nm,s.moment.m_yy_nm,s.moment.m_zz_nm,s.moment.m_xy_nm,s.moment.m_xz_nm,s.moment.m_yz_nm,s.wavelet.dominant_frequency_hz,s.wavelet.peak_delay_s,s.wavelet.peak_rate_s_inv})e.f64(n);
    e.u32(static_cast<std::uint32_t>(spec.mode));e.u64(spec.stride);e.f64(spec.interval_s);e.u64(spec.target_samples);
    e.i32(r.amplitude_unit_code);e.i32(r.segy_revision);e.i32(r.segy_format);e.i32(r.shot_id);e.i32(r.energy_source_id);e.i32(r.shot_index_x);e.i32(r.shot_index_y);
    for(double n:{r.world_origin[0],r.world_origin[1],r.cmp_bin[0],r.cmp_bin[1]})e.f64(n);
    e.text(r.component_name);e.text(r.amplitude_unit);
    for(const auto& p:r.positions){e.f64(p.x_m);e.f64(p.y_m);e.f64(p.z_m);}
    e.u64(r.trace_ids.size());for(auto n:r.trace_ids)e.i32(n);
    e.u64(r.trace_first_times.size());for(auto n:r.trace_first_times)e.f64(original.kind==NativeRecordKind::Resampled?output_first:n);
    e.u64(r.trace_intervals.size());for(auto n:r.trace_intervals)e.f64(original.kind==NativeRecordKind::Resampled?output_dt:n);
    e.u64(r.cmp_indices.size());for(const auto& p:r.cmp_indices){e.i32(p[0]);e.i32(p[1]);}
    e.u32(static_cast<std::uint32_t>(original.kind));e.f64(original.dt);e.f64(original.first);e.u64(original.samples);e.u32(unsigned(original.output_complete));e.text(original.interpolation);
    if(r.surface_load||r.spatial_order!=12||r.propagation_precision!=0){
        e.u32(1);e.u32(std::uint32_t(r.spatial_order));e.u32(std::uint32_t(r.propagation_precision));e.u32(r.surface_load?1:0);
        if(r.surface_load){const auto& load=*r.surface_load;for(double value:{load.centre_m.x_m,load.centre_m.y_m,load.centre_m.z_m,load.width_x_m,load.width_y_m,load.peak_traction_z_pa,load.frequency_hz,load.delay_s})e.f64(value);}
    }
    require(e.data.size()<=native_metadata_budget,"W3DR metadata exceeds 1 MiB");return std::move(e.data);
}
void decode_metadata(const std::vector<unsigned char>& bytes,NativeRecordFile& f,std::size_t receivers,bool extended){
    Decoder d{bytes};auto& r=f.record;auto& g=r.grid;
    for(auto* n:{&g.nx,&g.ny,&g.nz,&g.halo,&g.x_boundary.lower_absorbing,&g.x_boundary.upper_absorbing,&g.y_boundary.lower_absorbing,&g.y_boundary.upper_absorbing,&g.z_boundary.lower_absorbing,&g.z_boundary.upper_absorbing})*n=size_value(d.u64());
    for(auto* spacing:{&g.dx_m,&g.dy_m,&g.dz_m}){const auto v=d.f64();*spacing=float(v);require(std::isfinite(*spacing)&&double(*spacing)==v,"W3DR grid spacing is not the original float32 value");}
    auto& s=r.source;for(auto* n:{&s.physical_location.x_m,&s.physical_location.y_m,&s.physical_location.z_m,&s.storage_location.x,&s.storage_location.y,&s.storage_location.z,&s.origin_time_s,
        &s.moment.m_xx_nm,&s.moment.m_yy_nm,&s.moment.m_zz_nm,&s.moment.m_xy_nm,&s.moment.m_xz_nm,&s.moment.m_yz_nm,&s.wavelet.dominant_frequency_hz,&s.wavelet.peak_delay_s,&s.wavelet.peak_rate_s_inv})*n=d.f64();
    const auto mode=d.u32();require(mode<=2,"Unknown W3DR output sampling mode");f.output_sampling.mode=static_cast<OutputSamplingMode>(mode);f.output_sampling.stride=size_value(d.u64());f.output_sampling.interval_s=d.f64();f.output_sampling.target_samples=size_value(d.u64());
    r.amplitude_unit_code=d.i32();r.segy_revision=d.i32();r.segy_format=d.i32();r.shot_id=d.i32();r.energy_source_id=d.i32();r.shot_index_x=d.i32();r.shot_index_y=d.i32();
    for(auto* n:{&r.world_origin[0],&r.world_origin[1],&r.cmp_bin[0],&r.cmp_bin[1]})*n=d.f64();
    r.component_name=d.text();r.amplitude_unit=d.text();r.positions.resize(receivers);
    for(auto& p:r.positions){p.x_m=d.f64();p.y_m=d.f64();p.z_m=d.f64();}
    const auto count=[&](){const auto n=size_value(d.u64());valid_vector_count(n,receivers);return n;};
    r.trace_ids.resize(count());for(auto& n:r.trace_ids)n=d.i32();
    r.trace_first_times.resize(count());for(auto& n:r.trace_first_times)n=d.f64();
    r.trace_intervals.resize(count());for(auto& n:r.trace_intervals)n=d.f64();
    r.cmp_indices.resize(count());for(auto& p:r.cmp_indices){p[0]=d.i32();p[1]=d.i32();}
    const auto kind=d.u32();require(kind<=1,"Unknown W3DR record kind");f.record_kind=static_cast<NativeRecordKind>(kind);
    f.original_dt=d.f64();f.original_first_time=d.f64();f.original_samples=size_value(d.u64());const auto complete=d.u32();require(complete<=1,"Invalid W3DR output completion flag");f.output_complete=complete!=0;f.interpolation=d.text();
    if(extended){require(d.u32()==1,"Unsupported W3DR solver metadata extension");r.spatial_order=int(d.u32());g.spatial_order=r.spatial_order;r.propagation_precision=int(d.u32());const auto source_kind=d.u32();require(source_kind<=1,"Unknown W3DR physical source type");
        if(source_kind==1){wave3d::SurfaceTraction load;for(double* value:{&load.centre_m.x_m,&load.centre_m.y_m,&load.centre_m.z_m,&load.width_x_m,&load.width_y_m,&load.peak_traction_z_pa,&load.frequency_hz,&load.delay_s})*value=d.f64();r.surface_load=load;}}
    require(d.offset==bytes.size(),"Unknown trailing W3DR metadata fields");validate_metadata(r,{},false);
    require(f.original_dt>0&&f.original_samples>0,"Invalid W3DR original clock provenance");const OutputSamplingClock clock(f.original_dt,f.output_sampling);
    if(f.record_kind==NativeRecordKind::Native){require(bits(f.original_dt)==bits(r.dt)&&bits(f.original_first_time)==bits(record_first_time(r))&&f.original_samples==r.samples,"W3DR native provenance disagrees with its clock");
        require(f.output_complete==f.source_complete&&f.interpolation=="none (native samples copied)","W3DR native completion/interpolation metadata is inconsistent");}
    else{const auto m=clock.metadata(f.original_samples,f.source_complete);
        require(f.original_first_time==f.original_dt&&r.uniform_time&&r.dt==m.output_interval&&record_first_time(r)==m.output_first_time&&r.samples==m.output_samples,"W3DR resampled clock disagrees with its provenance");
        require(f.output_complete==m.complete&&f.interpolation==m.interpolation,"W3DR resampled completion/interpolation metadata is inconsistent");}
}
void exact_read(std::istream& in,unsigned char* p,std::size_t n){in.read(reinterpret_cast<char*>(p),std::streamsize(n));require(bool(in),"Truncated W3DR data");}
std::size_t storage_bytes(std::size_t metadata,std::uint64_t payload){
    require(metadata<=native_metadata_budget,"W3DR metadata exceeds 1 MiB");
    require(payload<=native_record_budget-header_size-metadata,"W3DR samples plus metadata exceed the 512 MiB native-record budget");
    return header_size+metadata+size_value(payload);
}
using NativeBlockReader=std::function<void(int,std::size_t,std::size_t,std::size_t,unsigned char*)>;
void write_native_data(const std::filesystem::path& path,const Record& r,const OutputSamplingSpec& spec,bool source_complete,
                       std::size_t samples,double dt,double first_time,const RecordProvenance& original,const NativeBlockReader& read){
    static_assert(sizeof(float)==4&&sizeof(double)==8&&std::numeric_limits<float>::is_iec559&&std::numeric_limits<double>::is_iec559,"W3DR requires IEEE binary32/binary64");
    operation_checkpoint(0,1,"Preparing W3DR output metadata");
    validate_metadata(r,spec);const auto meta=encode_metadata(r,spec,original,dt,first_time);
    operation_checkpoint(1,1,"Preparing W3DR output metadata");
    const auto values=product(r.positions.size(),samples),payload=product(product(values,components(r.component_mask)),4);
    (void)storage_bytes(meta.size(),payload);
    const auto stride=r.storage_stride?r.storage_stride:r.samples;require(stride>=r.samples,"W3DR native storage stride is too short");
    const auto stored=product(stride,r.positions.size());
    for(int c=0;c<3;++c)if(r.component_mask&(1u<<c))require(record_values(r,c).size()>=stored,"W3DR native record storage is incomplete");
    require(!std::filesystem::exists(path),"W3DR destination exists; choose another filename");auto temp=path;temp+=L".part";
    require(!std::filesystem::exists(temp),"W3DR temporary output already exists");bool owned=false;
    try{std::ofstream out(temp,std::ios::binary);require(bool(out),"Cannot create W3DR output");owned=true;
        std::array<unsigned char,header_size> header{};std::memcpy(header.data(),magic,8);put32(header.data()+8,(r.surface_load||r.spatial_order!=12||r.propagation_precision!=0)?2:1);put32(header.data()+12,header_size);put64(header.data()+16,meta.size());put64(header.data()+24,r.positions.size());put64(header.data()+32,samples);put32(header.data()+40,r.component_mask);
        const unsigned flags=unsigned(source_complete)|(unsigned(r.uniform_time)<<1)|(unsigned(r.component_known)<<2)|(unsigned(r.amplitude_unit_known)<<3)|(unsigned(r.coordinates_in_metres)<<4);
        put32(header.data()+44,flags);put64(header.data()+48,bits(dt));put64(header.data()+56,bits(first_time));put64(header.data()+64,payload);put32(header.data()+72,crc(meta));
        out.write(reinterpret_cast<const char*>(header.data()),header.size());out.write(reinterpret_cast<const char*>(meta.data()),std::streamsize(meta.size()));
        operation_checkpoint(0,payload,"Writing W3DR samples");
        std::array<unsigned char,4096> block{};auto checksum=0xffffffffu;std::uint64_t written=0,reported=0;
        for(int c=0;c<3;++c)if(r.component_mask&(1u<<c))for(std::size_t receiver=0;receiver<r.positions.size();++receiver)
            for(std::size_t first=0;first<samples;){const auto count=std::min(block.size()/4,samples-first);read(c,receiver,first,count,block.data());
                out.write(reinterpret_cast<const char*>(block.data()),std::streamsize(count*4));require(bool(out),"W3DR write failed");checksum=crc_update(checksum,block.data(),count*4);first+=count;written+=count*4;
                if(written-reported>=65536||written==payload){operation_checkpoint(written,payload,"Writing W3DR samples");reported=written;}}
        put32(header.data()+76,checksum^0xffffffffu);put32(header.data()+80,crc_update(0xffffffffu,header.data(),header.size())^0xffffffffu);
        out.seekp(0);out.write(reinterpret_cast<const char*>(header.data()),header.size());out.flush();require(bool(out),"W3DR write failed");out.close();require(!out.fail(),"W3DR close failed");
        operation_checkpoint(payload,payload,"Committing W3DR output");std::filesystem::rename(temp,path);
    }catch(...){if(owned){std::error_code ignored;std::filesystem::remove(temp,ignored);}throw;}
}
}
std::size_t native_record_storage_bytes(const Record& r,const OutputSamplingSpec& spec,bool resampled){
    static_assert(sizeof(float)==4&&sizeof(double)==8&&std::numeric_limits<float>::is_iec559&&std::numeric_limits<double>::is_iec559,"W3DR requires IEEE binary32/binary64");
    operation_checkpoint(0,1,"Checking W3DR storage budget");
    validate_metadata(r,spec);
    auto samples=r.samples;double dt=r.dt,first=record_first_time(r);
    RecordProvenance original{NativeRecordKind::Native,r.dt,first,r.samples,false,"none (native samples copied)"};
    if(resampled){
        require(r.uniform_time&&first==r.dt,"W3DR resampling requires the native uniform clock starting at dt");
        const OutputSamplingClock clock(r.dt,spec);const auto m=clock.metadata(r.samples,false);
        require(m.output_samples>0&&(!spec.target_samples||m.complete),"W3DR resampling target is not covered; extrapolation and silent truncation are disabled");
        samples=clock.output_samples(r.samples);dt=clock.interval_s();first=clock.first_time();
        original={NativeRecordKind::Resampled,r.dt,record_first_time(r),r.samples,m.complete,m.interpolation};
    }
    const auto meta=encode_metadata(r,spec,original,dt,first);
    const auto payload=product(product(product(r.positions.size(),samples),components(r.component_mask)),sizeof(float));
    const auto result=storage_bytes(meta.size(),payload);operation_checkpoint(1,1,"Checking W3DR storage budget");return result;
}
void write_native_record(const std::filesystem::path& path,const Record& r,const OutputSamplingSpec& spec,bool source_complete){
    const RecordProvenance original{NativeRecordKind::Native,r.dt,record_first_time(r),r.samples,source_complete,"none (native samples copied)"};
    write_native_data(path,r,spec,source_complete,r.samples,r.dt,record_first_time(r),original,[&](int component,std::size_t receiver,std::size_t first,std::size_t count,unsigned char* out){
        const auto stride=r.storage_stride?r.storage_stride:r.samples;
        for(std::size_t i=0;i<count;++i){const auto& value=record_values(r,component)[receiver*stride+first+i];std::uint32_t n;std::memcpy(&n,&value,4);put32(out+i*4,n);}});
}
void write_native_record_sampled(const std::filesystem::path& path,const Record& r,const OutputSamplingSpec& spec,bool source_complete){
    operation_checkpoint(0,0,"Preparing resampled W3DR output");
    require(r.uniform_time&&record_first_time(r)==r.dt,"W3DR resampling requires the native uniform clock starting at dt");const OutputSamplingClock clock(r.dt,spec);const auto m=clock.metadata(r.samples,source_complete);
    require(m.output_samples>0&&(!spec.target_samples||m.complete),"W3DR resampling target is not covered; extrapolation and silent truncation are disabled");
    const RecordProvenance original{NativeRecordKind::Resampled,r.dt,record_first_time(r),r.samples,m.complete,m.interpolation};
    write_native_data(path,r,spec,source_complete,m.output_samples,clock.interval_s(),clock.first_time(),original,[&](int component,std::size_t receiver,std::size_t first,std::size_t count,unsigned char* out){
        std::array<float,1024> block{};require(count<=block.size(),"W3DR sample block exceeded its bounded buffer");clock.read_block(first,count,r.samples,[&](std::size_t sample){return record_sample(r,component,receiver,sample);},block.data());
        for(std::size_t i=0;i<count;++i){std::uint32_t n;std::memcpy(&n,&block[i],4);put32(out+i*4,n);}});
}
NativeRecordFile read_native_record(const std::filesystem::path& path,std::size_t budget){
    operation_checkpoint(0,0,"Opening W3DR record");
    require(budget>0&&budget<=native_record_budget,"W3DR read budget must be within 1..512 MiB");std::ifstream in(path,std::ios::binary);require(bool(in),"Cannot open W3DR record");
    std::array<unsigned char,header_size> h{};exact_read(in,h.data(),h.size());
    require(std::memcmp(h.data(),magic,8)==0&&(get32(h.data()+8)==1||get32(h.data()+8)==2)&&get32(h.data()+12)==header_size,"Unknown W3DR magic, version or fixed header size");
    require(get32(h.data()+84)==0&&get64(h.data()+88)==0,"Unsupported W3DR reserved header fields");
    const auto header_crc=get32(h.data()+80);put32(h.data()+80,0);require((crc_update(0xffffffffu,h.data(),h.size())^0xffffffffu)==header_crc,"W3DR fixed header CRC32 mismatch");
    const auto meta_size=get64(h.data()+16),receivers=get64(h.data()+24),samples=get64(h.data()+32),payload=get64(h.data()+64);const unsigned mask=get32(h.data()+40),flags=get32(h.data()+44);
    require(!(flags&~31u),"Unknown W3DR header flags");require(receivers>0&&receivers<=4096&&samples>0,"Invalid W3DR sample/receiver count");
    require(meta_size>0&&meta_size<=native_metadata_budget,"W3DR metadata exceeds its 1 MiB limit");
    require(payload==product(product(product(receivers,samples),components(mask)),4),"W3DR payload size disagrees with sample counts");
    require(meta_size<=budget&&header_size<=budget-meta_size&&payload<=budget-meta_size-header_size,"W3DR header, metadata and samples exceed the read budget");
    require(meta_size<=((budget-header_size)/2),"W3DR metadata parsing exceeds the read budget");
    require(std::filesystem::file_size(path)==header_size+meta_size+payload,"W3DR length mismatch or trailing data");
    NativeRecordFile result;auto& r=result.record;r.dt=real(get64(h.data()+48));r.first_time=real(get64(h.data()+56));r.samples=size_value(samples);r.component_mask=mask;
    result.source_complete=flags&1;r.uniform_time=flags&2;r.component_known=flags&4;r.amplitude_unit_known=flags&8;r.coordinates_in_metres=flags&16;
    operation_checkpoint(0,meta_size,"Allocating W3DR metadata");
    std::vector<unsigned char> meta(size_value(meta_size));operation_checkpoint(meta_size,meta_size,"Allocating W3DR metadata");
    exact_read(in,meta.data(),meta.size());require(crc(meta)==get32(h.data()+72),"W3DR metadata CRC32 mismatch");
    operation_checkpoint(meta_size,meta_size,"Reading W3DR metadata");
    operation_checkpoint(0,1,"Decoding W3DR metadata");decode_metadata(meta,result,size_value(receivers),get32(h.data()+8)==2);std::vector<unsigned char>().swap(meta);operation_checkpoint(1,1,"Decoding W3DR metadata");
    auto checksum=0xffffffffu;const auto count=size_value(product(receivers,samples));const std::uint16_t endian_probe=1;const bool little=*reinterpret_cast<const unsigned char*>(&endian_probe)==1;
    std::uint64_t allocated=0,read_bytes=0;
    for(int c=0;c<3;++c)if(mask&(1u<<c)){auto& values=r.values[c];const auto bytes=count*4;
        operation_checkpoint(allocated,payload,"Allocating W3DR samples");values.resize(count);allocated+=bytes;operation_checkpoint(allocated,payload,"Allocating W3DR samples");
        auto* raw=reinterpret_cast<unsigned char*>(values.data());operation_checkpoint(read_bytes,payload,"Reading W3DR samples");
        for(std::size_t first=0;first<bytes;){const auto block=std::min(std::size_t(65536),bytes-first);exact_read(in,raw+first,block);checksum=crc_update(checksum,raw+first,block);first+=block;read_bytes+=block;
            operation_checkpoint(read_bytes,payload,"Reading W3DR samples");}
        if(!little)for(std::size_t first=0;first<count;){const auto last=std::min(first+16384,count);
            for(std::size_t i=first;i<last;++i){const auto n=get32(raw+i*4);std::memcpy(raw+i*4,&n,4);}first=last;operation_checkpoint(first*4,bytes,"Converting W3DR byte order");}}
    require((checksum^0xffffffffu)==get32(h.data()+76),"W3DR payload CRC32 mismatch");
    r.output_sampling=result.output_sampling;r.source_complete=result.source_complete;
    operation_checkpoint(payload,payload,"W3DR record ready");return result;
}
}
