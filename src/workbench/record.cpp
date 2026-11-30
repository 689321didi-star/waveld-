#include "model.hpp"
#include "segy_codec.hpp"
#include "operation.hpp"
#include <fstream>
#include <cstring>
#include <iomanip>
#include <limits>

namespace workbench {
namespace {
void require(bool c,const char* message){if(!c)throw std::runtime_error(message);}
void put16(unsigned char* p,std::uint16_t n){p[0]=static_cast<unsigned char>(n>>8);p[1]=static_cast<unsigned char>(n);}
void put32(unsigned char* p,std::uint32_t n){for(int i=0;i<4;++i)p[i]=static_cast<unsigned char>(n>>(24-8*i));}
std::uint16_t get16(const unsigned char* p){return std::uint16_t(p[0])*256+p[1];}
std::uint32_t float_bits(float x){std::uint32_t n;std::memcpy(&n,&x,4);return n;}
struct CoordinateScale {int scalar;double factor;};
CoordinateScale coordinate_scale(double maximum){
    require(std::isfinite(maximum),"World coordinates and elevations must be finite");
    for(int n:{10000,1000,100,10,1})if(std::round(maximum*n)<=2147483647)return {n==1?1:-n,double(n)};
    for(int n:{10,100,1000,10000})if(std::round(maximum/n)<=2147483647)return {n,1.0/n};
    throw std::runtime_error("Coordinates exceed standard SEG-Y decimal scalar range");
}
std::int32_t coordinate(double m,CoordinateScale scale){const auto encoded=std::round(m*scale.factor);require(std::isfinite(encoded)&&std::abs(encoded)<=2147483647,"Coordinate exceeds the selected SEG-Y scalar");return std::int32_t(encoded);}
template<class F> void output_file(const std::filesystem::path& path,F f){
    operation_checkpoint(0,0,"Opening record output");
    require(!std::filesystem::exists(path),"Destination exists; choose a new prefix");auto temp=path;temp+=L".part";
    require(!std::filesystem::exists(temp),"Temporary output already exists");
    try{std::ofstream out(temp,std::ios::binary);require(bool(out),"Cannot create output");f(out);out.flush();require(bool(out),"Output write failed");out.close();require(bool(out),"Output close failed; destination not committed");
        operation_checkpoint(1,1,"Committing record output");std::filesystem::rename(temp,path);}
    catch(...){std::error_code e;std::filesystem::remove(temp,e);throw;}
}
void write_geometry_data(const std::filesystem::path& path,const Record& r,std::size_t samples,double dt,double first){
    operation_checkpoint(0,r.positions.size(),"Writing record geometry");
    require(r.coordinates_in_metres,"Geometry export requires positions explicitly interpreted in metres");
    output_file(path,[&](std::ostream& out){out<<std::setprecision(17)<<"# dt_s="<<dt<<",first_sample_s="<<first<<",samples="<<samples<<"\nreceiver,x_local_m,y_local_m,z_local_m,x_world_m,y_world_m,cmp_inline_y,cmp_crossline_x\n";
        require(r.trace_ids.empty()||r.trace_ids.size()==r.positions.size(),"Trace identifiers do not match the receiver count");
        require(r.cmp_indices.empty()||r.cmp_indices.size()==r.positions.size(),"CMP indices do not match the receiver count");
        for(std::size_t i=0;i<r.positions.size();++i){const auto& p=r.positions[i];out<<(r.trace_ids.empty()?std::int32_t(i+1):r.trace_ids[i])<<','<<p.x_m<<','<<p.y_m<<','<<p.z_m<<','<<p.x_m+r.world_origin[0]<<','<<p.y_m+r.world_origin[1]<<',';
            if(!r.cmp_indices.empty())out<<r.cmp_indices[i][0];out<<',';if(!r.cmp_indices.empty())out<<r.cmp_indices[i][1];out<<'\n';
            operation_checkpoint(i+1,r.positions.size(),"Writing record geometry");}
        out<<"# source_local,"<<r.source.physical_location.x_m<<','<<r.source.physical_location.y_m<<','<<r.source.physical_location.z_m<<'\n';
        out<<"# source_world,"<<r.source.physical_location.x_m+r.world_origin[0]<<','<<r.source.physical_location.y_m+r.world_origin[1]<<','<<r.source.physical_location.z_m<<'\n';
        if(r.surface_load){const auto& s=*r.surface_load;out<<"# physical_source,prescribed_surface_traction,z_down_positive\n# contact_width_m,"<<s.width_x_m<<','<<s.width_y_m
            <<"\n# traction_z_pa,"<<s.peak_traction_z_pa<<"\n# resultant_force_z_n,"<<s.peak_traction_z_pa*s.width_x_m*s.width_y_m<<"\n# time_shape,dimensionless_Ricker,"<<s.frequency_hz<<','<<s.delay_s<<'\n';}
        out<<"# world_origin_xy,"<<r.world_origin[0]<<','<<r.world_origin[1]<<"\n# cmp_bin_widths_xy,"<<r.cmp_bin[0]<<','<<r.cmp_bin[1]<<'\n';
        out<<"# shot_id,"<<r.shot_id<<",energy_source_id,"<<r.energy_source_id<<",shot_index_xy,"<<r.shot_index_x<<','<<r.shot_index_y<<'\n';});
}
using SampleBlockReader=std::function<void(int,std::size_t,std::size_t,std::size_t,float*)>;
void write_segy_data(const std::filesystem::path& prefix,const Record& r,std::size_t samples,double output_dt,double first_time,
                     const SampleBlockReader& read,const OutputSamplingMetadata* sampling=nullptr){
    operation_checkpoint(0,0,"Preparing SEG-Y output");
    require(r.component_known,"SEG-Y export requires an explicitly mapped component; imported component is unknown");
    require(r.amplitude_unit_known&&segy::known_unit(r.amplitude_unit_code),"SEG-Y export requires a known amplitude unit");
    require(r.coordinates_in_metres,"SEG-Y export requires coordinates explicitly interpreted in metres");
    require(r.cmp_indices.empty()||r.cmp_indices.size()==r.positions.size(),"CMP indices do not match the receiver count");
    require(r.uniform_time,"Mixed per-trace clocks cannot be exported as one uniform SEG-Y record");
    require(r.trace_ids.empty()||r.trace_ids.size()==r.positions.size(),"Trace identifiers do not match the receiver count");
    require(r.trace_first_times.empty()||r.trace_first_times.size()==r.positions.size(),"Trace origins do not match the receiver count");
    require(r.trace_intervals.empty()||r.trace_intervals.size()==r.positions.size(),"Trace intervals do not match the receiver count");
    for(double t:r.trace_first_times)require(t==record_first_time(r),"Per-trace origins differ from the uniform export clock");
    for(double t:r.trace_intervals)require(t==r.dt,"Per-trace intervals differ from the uniform export clock");
    const auto micros=output_dt*1e6,interval=std::round(micros);
    const auto clock_noise=8*std::numeric_limits<double>::epsilon()*std::max(1.0,std::abs(micros));
    require(std::isfinite(output_dt)&&output_dt>0&&interval>=1&&interval<=65535&&std::abs(micros-interval)<=clock_noise,"SEG-Y requires an integer microsecond interval in 1..65535; solver/output clocks cannot be rounded");
    require(samples>0&&samples<=32767&&r.positions.size()>0,"SEG-Y requires 1..32767 output samples and at least one receiver");
    require(r.positions.size()<=4096,"SEG-Y receiver budget exceeded");
    require(r.component_mask>0&&(r.component_mask&~7u)==0,"Invalid record component mask");
    require(!r.storage_stride||r.storage_stride>=r.samples,"Record stride is shorter than its sample count");
    const auto stride=r.storage_stride?r.storage_stride:r.samples;
    require(stride<=std::numeric_limits<std::size_t>::max()/r.positions.size(),"Record layout overflows size_t");
    for(int c=0;c<3;++c){if(r.component_mask&(1u<<c))require(record_values(r,c).size()>=r.positions.size()*stride,"Record layout mismatch");}
    require(std::isfinite(first_time),"First-sample time must be finite");
    int factor=10000;
    while(factor>1&&std::abs(first_time*1000*factor)>32767)factor/=10;
    const auto delay=std::round(first_time*1000*factor);
    require(std::abs(delay)<=32767&&std::abs(delay/(1000.0*factor)-first_time)<=8*std::numeric_limits<double>::epsilon()*std::abs(first_time),"First-sample time cannot be represented exactly in SEG-Y rev1 delay fields");
    const char* names[]{"Vx","Vy","Vz"};std::vector<std::filesystem::path> made;made.reserve(5);
    const auto component_count=unsigned(bool(r.component_mask&1))+unsigned(bool(r.component_mask&2))+unsigned(bool(r.component_mask&4));
    const auto sample_bytes=std::uint64_t(component_count)*r.positions.size()*samples*4;
    std::uint64_t written=0,reported=0;
    const auto& source=r.source.physical_location;const double sx=source.x_m+r.world_origin[0],sy=source.y_m+r.world_origin[1];
    require(std::isfinite(sx)&&std::isfinite(sy)&&std::isfinite(source.z_m),"Source world coordinates must be finite");
    double xy_max=std::max(std::abs(sx),std::abs(sy)),elev_max=std::abs(source.z_m);
    for(const auto& p:r.positions){const double x=p.x_m+r.world_origin[0],y=p.y_m+r.world_origin[1];require(std::isfinite(x)&&std::isfinite(y)&&std::isfinite(p.z_m),"Receiver world coordinates must be finite");
        xy_max=std::max({xy_max,std::abs(x),std::abs(y)});elev_max=std::max(elev_max,std::abs(p.z_m));}
    const auto xy_scale=coordinate_scale(xy_max),z_scale=coordinate_scale(elev_max);
    operation_checkpoint(0,sample_bytes,"Writing SEG-Y samples");
    try{
        for(int component=0;component<3;++component){if(!(r.component_mask&(1u<<component)))continue;auto path=prefix;path+=std::string("_")+names[component]+".sgy";
            output_file(path,[&](std::ostream& out){
                std::array<char,3200> text;text.fill(' ');
                const std::string description=r.amplitude_unit_code==6?"C01 Wave3D staggered elastic velocities in m/s; x=east y=north z=down":
                    std::string("C01 Wave3D elastic record; x=east y=north z=down; units=")+segy::unit_name(r.amplitude_unit_code);
                std::copy(description.begin(),description.end(),text.begin());
                const std::string channel=std::string("C02 COMPONENT ")+names[component]+"; first sample from delay time and time scalar";
                std::copy(channel.begin(),channel.end(),text.begin()+80);
                const std::string kind=sampling?"C03 OUTPUT RESAMPLED; exact native hits copied, otherwise linear interpolation":"C03 OUTPUT ORIGINAL_NATIVE_SAMPLES; no resampling or display processing";
                std::copy(kind.begin(),kind.end(),text.begin()+160);
                if(r.surface_load){const auto& s=*r.surface_load;
                    const std::string load="C04 SOURCE SURFACE TRACTION; +Z DOWN; PA "+std::to_string(s.peak_traction_z_pa);
                    const std::string area="C05 CONTACT RECT M "+std::to_string(s.width_x_m)+" X "+std::to_string(s.width_y_m);
                    std::copy_n(load.begin(),std::min<std::size_t>(80,load.size()),text.begin()+240);
                    std::copy_n(area.begin(),std::min<std::size_t>(80,area.size()),text.begin()+320);}
                const std::string revision="C39 SEG Y REV1",end="C40 END TEXTUAL HEADER";
                std::copy(revision.begin(),revision.end(),text.begin()+38*80);std::copy(end.begin(),end.end(),text.begin()+39*80);out.write(text.data(),text.size());
                std::array<unsigned char,400> binary{};put16(binary.data()+16,std::uint16_t(interval));put16(binary.data()+20,std::uint16_t(samples));
                put16(binary.data()+24,5);put16(binary.data()+54,1);put16(binary.data()+300,0x100);put16(binary.data()+302,1);
                out.write(reinterpret_cast<const char*>(binary.data()),binary.size());
                for(std::size_t receiver=0;receiver<r.positions.size();++receiver){
                    std::array<unsigned char,240> h{};put32(h.data(),std::uint32_t(receiver+1));put32(h.data()+4,std::uint32_t(receiver+1));
                    put32(h.data()+8,std::uint32_t(r.shot_id));put32(h.data()+12,std::uint32_t(r.trace_ids.empty()?std::int32_t(receiver+1):r.trace_ids[receiver]));
                    put32(h.data()+16,std::uint32_t(r.energy_source_id));put16(h.data()+28,std::uint16_t(segy::identification(component)));
                    const auto& p=r.positions[receiver];const double rx=p.x_m+r.world_origin[0],ry=p.y_m+r.world_origin[1];
                    put32(h.data()+40,std::uint32_t(coordinate(-p.z_m,z_scale)));
                    put32(h.data()+44,std::uint32_t(coordinate(-source.z_m,z_scale)));
                    put16(h.data()+68,std::uint16_t(std::int16_t(z_scale.scalar)));put16(h.data()+70,std::uint16_t(std::int16_t(xy_scale.scalar)));
                    put32(h.data()+72,std::uint32_t(coordinate(sx,xy_scale)));put32(h.data()+76,std::uint32_t(coordinate(sy,xy_scale)));
                    put32(h.data()+80,std::uint32_t(coordinate(rx,xy_scale)));put32(h.data()+84,std::uint32_t(coordinate(ry,xy_scale)));put16(h.data()+88,1);
                    put32(h.data()+180,std::uint32_t(coordinate(sx*.5+rx*.5,xy_scale)));put32(h.data()+184,std::uint32_t(coordinate(sy*.5+ry*.5,xy_scale)));
                    if(!r.cmp_indices.empty()){put32(h.data()+188,std::uint32_t(r.cmp_indices[receiver][0]));put32(h.data()+192,std::uint32_t(r.cmp_indices[receiver][1]));}
                    put16(h.data()+108,std::uint16_t(std::int16_t(delay)));put16(h.data()+114,std::uint16_t(samples));put16(h.data()+116,std::uint16_t(interval));
                    put16(h.data()+202,std::uint16_t(r.amplitude_unit_code));put16(h.data()+214,std::uint16_t(std::int16_t(-factor)));
                    out.write(reinterpret_cast<const char*>(h.data()),h.size());
                    std::array<float,256> block{};std::array<unsigned char,1024> encoded{};
                    for(std::size_t first=0;first<samples;){const auto count=std::min(block.size(),samples-first);read(component,receiver,first,count,block.data());
                        for(std::size_t i=0;i<count;++i){require(std::isfinite(block[i]),"Non-finite output record sample");put32(encoded.data()+i*4,float_bits(block[i]));}
                        out.write(reinterpret_cast<const char*>(encoded.data()),std::streamsize(count*4));require(bool(out),"SEG-Y write failed");first+=count;written+=count*4;
                        if(written-reported>=65536||first==samples){operation_checkpoint(written,sample_bytes,"Writing SEG-Y samples");reported=written;}}
                }
            });made.push_back(std::move(path));
        }
        auto geometry=prefix;geometry+=L".geometry.csv";write_geometry_data(geometry,r,samples,output_dt,first_time);made.push_back(std::move(geometry));
        if(sampling){auto info=prefix;info+=L".sampling.csv";output_file(info,[&](std::ostream& out){const auto& m=*sampling;
                out<<std::setprecision(17)<<"key,value\noutput_kind,resampled\nsampling_mode,"<<(m.mode==OutputSamplingMode::Raw?"raw":m.mode==OutputSamplingMode::StepStride?"step_stride":"interval")<<"\nsolver_dt_s,"<<m.solver_dt<<"\nraw_first_time_s,"<<m.raw_first_time
                   <<"\nraw_samples,"<<m.raw_samples<<"\nraw_last_time_s,"<<m.raw_last_time<<"\noutput_first_time_s,"<<m.output_first_time
                   <<"\noutput_interval_s,"<<m.output_interval<<"\noutput_samples,"<<m.output_samples<<"\noutput_last_time_s,"<<m.output_last_time
                   <<"\navailable_output_samples,"<<m.available_samples<<"\ntarget_samples,"<<m.target_samples<<"\nrequired_raw_samples,"<<m.required_raw_samples
                   <<"\ninterpolation,"<<m.interpolation<<"\nantialias_filter,none\nsource_complete,"<<int(m.source_complete)<<"\noutput_complete,"<<int(m.complete)<<'\n';});made.push_back(std::move(info));}
    }catch(...){for(const auto& p:made){std::error_code e;std::filesystem::remove(p,e);}throw;}
}
}
void write_geometry(const std::filesystem::path& path,const Record& r){write_geometry_data(path,r,r.samples,r.dt,record_first_time(r));}
void write_segy(const std::filesystem::path& prefix,const Record& r){
    write_segy_data(prefix,r,r.samples,r.dt,record_first_time(r),[&](int component,std::size_t receiver,std::size_t first,std::size_t count,float* out){
        for(std::size_t i=0;i<count;++i)out[i]=record_sample(r,component,receiver,first+i);});
}
void write_segy_sampled(const std::filesystem::path& prefix,const Record& r,const OutputSamplingSpec& spec,bool source_complete){
    operation_checkpoint(0,0,"Preparing resampled SEG-Y output");
    require(record_first_time(r)==r.dt,"Resampling supports the native solver origin dt; imported clocks require explicit mapping");
    const OutputSamplingClock clock(r.dt,spec);const auto meta=clock.metadata(r.samples,source_complete);
    require(!spec.target_samples||meta.complete,"Target resampled output is not yet covered by native history; extrapolation and silent truncation are disabled");
    auto output_prefix=prefix;output_prefix+=L"_resampled";
    write_segy_data(output_prefix,r,meta.output_samples,clock.interval_s(),clock.first_time(),[&](int component,std::size_t receiver,std::size_t first,std::size_t count,float* out){
        clock.read_block(first,count,r.samples,[&](std::size_t sample){return record_sample(r,component,receiver,sample);},out);},&meta);
}
Record read_segy(const std::filesystem::path& path){
    operation_checkpoint(0,0,"Opening SEG-Y record");
    std::ifstream in(path,std::ios::binary);require(bool(in),"Cannot open SEG-Y");
    std::array<char,3200> text{};std::array<unsigned char,400> binary{};in.read(text.data(),text.size());in.read(reinterpret_cast<char*>(binary.data()),binary.size());
    require(bool(in),"Truncated SEG-Y textual or binary header");
    const auto revision=get16(binary.data()+300);
    require(revision==0||revision==0x100,"Supported SEG-Y revisions are big-endian rev0 and rev1");
    require(!revision||get16(binary.data()+302)<=1,"Invalid SEG-Y fixed-length trace flag");
    const int format=get16(binary.data()+24),sample_bytes=segy::sample_bytes(format);
    const int extended=revision?segy::i16(binary.data()+304):0;
    require(extended>=0,"Unknown-count extended SEG-Y headers (-1) are unsupported");
    const std::uint64_t begin=3600+std::uint64_t(extended)*3200,bytes=std::filesystem::file_size(path);
    require(begin<=bytes&&bytes-begin>=240,"SEG-Y extended headers exceed the available file");
    const int length_units=get16(binary.data()+54);
    require(length_units<=2,"Unsupported SEG-Y length measurement system");
    const auto read_header=[&](std::uint64_t offset){std::array<unsigned char,240> h{};in.seekg(std::streamoff(offset));in.read(reinterpret_cast<char*>(h.data()),h.size());require(bool(in),"Truncated SEG-Y trace header");return h;};
    const auto first=read_header(begin);
    const auto ns=[&](const auto& h){return get16(h.data()+114)?get16(h.data()+114):get16(binary.data()+20);};
    const auto dt=[&](const auto& h){return get16(h.data()+116)?get16(h.data()+116):get16(binary.data()+16);};
    Record r;r.samples=ns(first);r.dt=dt(first)*1e-6;r.segy_revision=revision?1:0;r.segy_format=format;
    r.cmp_bin={0,0}; // SEG-Y integer bin labels do not declare physical bin widths.
    require(r.samples>0&&r.samples<=32767&&r.dt>0,"SEG-Y requires 1..32767 samples and a positive sample interval");
    const std::uint64_t trace_bytes=240+std::uint64_t(sample_bytes)*r.samples;
    require((bytes-begin)%trace_bytes==0,"SEG-Y trace length mismatch or truncated payload");
    const auto receivers=std::size_t((bytes-begin)/trace_bytes);
    require(receivers>0&&receivers<=4096&&receivers*r.samples*sizeof(float)<=512ull*1024*1024,"Imported record exceeds memory budget");
    const int identification=segy::i16(first.data()+28),measurement=revision?segy::i16(first.data()+202):0;
    const int coordinate_units=segy::i16(first.data()+88);
    require(coordinate_units==0||coordinate_units==1,"SEG-Y angular or unsupported coordinates cannot be used as Cartesian positions");
    r.coordinates_in_metres=coordinate_units==1&&(length_units==1||length_units==2);
    const double length_factor=r.coordinates_in_metres&&length_units==2?.3048:1;
    r.shot_id=segy::i32(first.data()+8);r.energy_source_id=segy::i32(first.data()+16);
    int component=segy::component(identification);
    const std::string header(text.data(),text.size());
    // Only the exact old Wave3D producer declaration is a trustworthy legacy
    // interpretation. A stray "COMPONENT Vz" in unrelated text is not metadata.
    const std::string legacy_producer="C01 Wave3D staggered elastic velocities in m/s; x=east y=north z=down";
    const bool legacy=header.compare(0,legacy_producer.size(),legacy_producer)==0;
    int legacy_component=-1;
    if(legacy){const char* names[]{"Vx","Vy","Vz"};for(int c=0;c<3;++c){
        const auto tag=std::string("C02 COMPONENT ")+names[c]+"; first sample from delay time and time scalar";
        if(header.compare(80,tag.size(),tag)==0)legacy_component=c;}}
    if(component<0&&(identification==0||identification==1))component=legacy_component;
    r.component_known=component>=0;r.component_name=r.component_known?(component==0?"Vx":component==1?"Vy":"Vz"):"Unknown";
    r.amplitude_unit_code=measurement;
    if(measurement==0&&legacy&&legacy_component>=0)r.amplitude_unit_code=6;
    r.amplitude_unit_known=segy::known_unit(r.amplitude_unit_code);r.amplitude_unit=segy::unit_name(r.amplitude_unit_code);
    const int storage_component=r.component_known?component:0;r.component_mask=1u<<storage_component;
    operation_checkpoint(0,receivers,"Allocating SEG-Y trace metadata");
    r.positions.reserve(receivers);r.trace_ids.reserve(receivers);r.trace_first_times.reserve(receivers);r.trace_intervals.reserve(receivers);r.cmp_indices.reserve(receivers);
    operation_checkpoint(receivers,receivers,"Allocating SEG-Y trace metadata");
    // Validate all headers before allocating the potentially large sample vector.
    operation_checkpoint(0,receivers,"Reading SEG-Y trace headers");
    for(std::size_t i=0;i<receivers;++i){const auto h=read_header(begin+i*trace_bytes);
        require(ns(h)==r.samples,"Variable SEG-Y trace lengths are unsupported");
        require(dt(h)>0,"SEG-Y trace interval is missing");
        if(revision&&get16(binary.data()+302)==1){
            require(!get16(binary.data()+20)||get16(binary.data()+20)==ns(h),"Fixed-length SEG-Y trace disagrees with binary sample count");
            require(!get16(binary.data()+16)||get16(binary.data()+16)==dt(h),"Fixed-length SEG-Y trace disagrees with binary interval");}
        require(segy::i32(h.data()+8)==r.shot_id&&segy::i32(h.data()+16)==r.energy_source_id,"SEG-Y contains multiple shots or energy source identifiers");
        require(segy::i16(h.data()+28)==identification&&(revision?segy::i16(h.data()+202):0)==measurement,"Mixed SEG-Y components or amplitude units are unsupported");
        require(segy::i16(h.data()+88)==coordinate_units,"Mixed SEG-Y coordinate units are unsupported");
        const double coord_scale=segy::scalar(segy::i16(h.data()+70))*length_factor,elev_scale=segy::scalar(segy::i16(h.data()+68))*length_factor;
        const int time_scale=revision?segy::i16(h.data()+214):0;
        const double first_time=time_scale<0?double(segy::i16(h.data()+108))/(1000.0*-time_scale):
            double(segy::i16(h.data()+108))*std::max(time_scale,1)/1000.0,interval=dt(h)*1e-6;
        if(!i)r.first_time=first_time;
        if(first_time!=r.first_time||interval!=r.dt)r.uniform_time=false;
        r.trace_ids.push_back(segy::i32(h.data()+12));r.trace_first_times.push_back(first_time);r.trace_intervals.push_back(interval);
        r.cmp_indices.push_back({segy::i32(h.data()+188),segy::i32(h.data()+192)});
        r.positions.push_back({segy::i32(h.data()+80)*coord_scale,segy::i32(h.data()+84)*coord_scale,-segy::i32(h.data()+40)*elev_scale});
        const wave3d::PhysicalPoint3D source{segy::i32(h.data()+72)*coord_scale,segy::i32(h.data()+76)*coord_scale,
            (double(segy::i32(h.data()+48))-segy::i32(h.data()+44))*elev_scale};
        if(!i)r.source.physical_location=source;
        else require(source.x_m==r.source.physical_location.x_m&&source.y_m==r.source.physical_location.y_m&&source.z_m==r.source.physical_location.z_m,"SEG-Y source position differs between traces");
        operation_checkpoint(i+1,receivers,"Reading SEG-Y trace headers");
    }
    operation_checkpoint(0,std::uint64_t(receivers)*r.samples*4,"Allocating SEG-Y samples");
    r.values[storage_component].resize(receivers*r.samples);
    operation_checkpoint(std::uint64_t(receivers)*r.samples*4,std::uint64_t(receivers)*r.samples*4,"Allocating SEG-Y samples");
    std::vector<unsigned char> payload(r.samples*sample_bytes);
    operation_checkpoint(0,receivers,"Reading SEG-Y samples");
    for(std::size_t i=0;i<receivers;++i){in.seekg(std::streamoff(begin+i*trace_bytes+240));in.read(reinterpret_cast<char*>(payload.data()),std::streamsize(payload.size()));require(bool(in),"Truncated SEG-Y trace samples");
        for(std::size_t s=0;s<r.samples;++s)r.values[storage_component][i*r.samples+s]=segy::decode(payload.data()+s*sample_bytes,format);
        operation_checkpoint(i+1,receivers,"Reading SEG-Y samples");}
    return r;
}
}
