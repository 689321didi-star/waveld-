#include "model_segy.hpp"
#include "segy_codec.hpp"
#include "wave3d/core/coordinates.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <climits>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <system_error>

namespace workbench {
namespace {
constexpr char signature[]="C01 WAVE3D ELASTIC MODEL 1";
constexpr char properties[]="C06 PROPERTY_TRACE_ID 256 VP_M_S 257 VS_M_S 258 RHO_KG_M3";
constexpr char depth_domain[]="C09 DOMAIN DEPTH; SAMPLE_INTERVAL_UNIT METRES; NOT A TIME RECORD";
constexpr char unit_stanza[]="Data Sample Measurement Unit = kilograms per cubic metre (kg/m^3)";
constexpr std::uint64_t data_offset=6800;
using Binary=std::array<unsigned char,400>;
using Trace=std::array<unsigned char,240>;
void require(bool value,const char* error){if(!value)throw std::runtime_error(error);}
void put16(unsigned char* p,int n){p[0]=static_cast<unsigned char>(unsigned(n)>>8);p[1]=static_cast<unsigned char>(n);}
void put32(unsigned char* p,std::uint32_t n){for(int i=0;i<4;++i)p[i]=static_cast<unsigned char>(n>>(24-8*i));}
void put64(unsigned char* p,std::uint64_t n){for(int i=0;i<8;++i)p[i]=static_cast<unsigned char>(n>>(56-8*i));}
std::uint64_t get64(const unsigned char* p){return(std::uint64_t(segy::u32(p))<<32)|segy::u32(p+4);}
std::string card(const std::array<char,3200>& text,int number){auto s=std::string(text.data()+(number-1)*80,80);while(!s.empty()&&s.back()==' ')s.pop_back();return s;}
void set_card(std::array<char,3200>& text,int number,const std::string& value){require(value.size()<=80,"Model SEG-Y metadata exceeds an 80-character card");std::copy(value.begin(),value.end(),text.begin()+(number-1)*80);}
std::string number(double v){std::ostringstream s;s<<std::setprecision(9)<<v;return s.str();}
int interval(const wave3d::Grid3D& g){
    require(g.dx_m==g.dy_m&&g.dx_m==g.dz_m,"Model SEG-Y profile 1 and S3DM require uniform XYZ spacing; resampling is not performed");
    require(std::isfinite(g.dz_m)&&g.dz_m>=1&&g.dz_m<=32767&&std::floor(g.dz_m)==g.dz_m,
        "Model SEG-Y profile 1 supports exact integer spacing 1..32767 metres; fractional spacing needs a format extension");
    require(g.nz<=32767,"Model SEG-Y profile 1 supports at most 32767 depth samples per trace");return int(g.dz_m);
}
std::int32_t coordinate(std::size_t index,double spacing){
    const double n=double(index)*spacing*1000;
    require(std::isfinite(n)&&n<=INT32_MAX&&n>=INT32_MIN&&std::floor(n)==n,"Model SEG-Y coordinate exceeds exact millimetre int32 representation");return std::int32_t(n);
}
void read_exact(std::istream& in,void* data,std::size_t count){in.read(static_cast<char*>(data),std::streamsize(count));require(bool(in),"Truncated model SEG-Y file");}
void write_exact(std::ostream& out,const void* data,std::size_t count){out.write(static_cast<const char*>(data),std::streamsize(count));require(bool(out),"Model SEG-Y write failed");}
std::filesystem::path cache_directory(){
#ifdef _WIN32
    std::size_t size=0;if(_wgetenv_s(&size,nullptr,0,L"LOCALAPPDATA")==0&&size>1){std::vector<wchar_t> text(size);
        if(_wgetenv_s(&size,text.data(),text.size(),L"LOCALAPPDATA")==0)return std::filesystem::path(text.data())/L"Wave3D"/L"model-cache";}
#endif
    return std::filesystem::temp_directory_path()/"Wave3D"/"model-cache";
}
}

void write_model_segy(const std::filesystem::path& path,const Model& model){
    wave3d::require_valid_physical_model(model.physical);const auto& g=model.physical.grid;const int dz=interval(g);
    // Check coordinates before creating output; no unit truncation or clipping.
    (void)coordinate(g.nx-1,g.dx_m);(void)coordinate(g.ny-1,g.dy_m);
    const std::uint64_t traces=3ull*g.nx*g.ny;require(traces<=INT32_MAX,"Too many model SEG-Y traces");
    require(!path.empty()&&!std::filesystem::exists(path),"Model SEG-Y destination already exists or is empty");auto part=path;part+=L".part";
    require(!std::filesystem::exists(part),"Model SEG-Y temporary destination already exists");
    try{
        operation_checkpoint(0,traces,"Write elastic model SEG-Y");std::ofstream out(part,std::ios::binary);require(bool(out),"Cannot create model SEG-Y output");
        std::array<char,3200> text;text.fill(' ');set_card(text,1,signature);
        set_card(text,2,"C02 NX "+std::to_string(g.nx)+" NY "+std::to_string(g.ny)+" NZ "+std::to_string(g.nz));
        set_card(text,3,"C03 DX_M "+number(g.dx_m)+" DY_M "+number(g.dy_m)+" DZ_M "+number(g.dz_m));set_card(text,4,"C04 ORIGIN_M 0 0 0");
        set_card(text,5,"C05 TRACE_ORDER Y X PROPERTY; SAMPLES Z POSITIVE DOWN");set_card(text,6,properties);
        set_card(text,7,"C07 INLINE_BYTES 189-192=Y+1; CROSSLINE_BYTES 193-196=X+1");
        set_card(text,8,"C08 CDP_XY_BYTES 181-188; COORDINATE_SCALAR -1000; UNITS METRES");set_card(text,9,depth_domain);
        set_card(text,10,"C10 VP/VS TRACE_UNIT 6; RHO TRACE_UNIT -1 SEE EXTENDED HEADER");
        set_card(text,11,"C11 IEEE754 FLOAT32 BIG_ENDIAN; NO RESAMPLING GAIN OR NORMALIZATION");
        set_card(text,12,"C12 LOCAL CARTESIAN X EAST Y NORTH Z DOWN; MODEL SURFACE Z=0; NO EPSG");
        set_card(text,13,"C13 SOURCE/RECEIVER AND TIME FIELDS UNSPECIFIED; THIS IS A MATERIAL MODEL");
        set_card(text,14,"C14 BOUNDARIES COME FROM WAVE3D IMPORT CONFIGURATION, NOT THIS FILE");
        set_card(text,39,"C39 SEG-Y REV2.1");set_card(text,40,"C40 END TEXTUAL HEADER");
        Binary binary{};put16(binary.data()+12,3);put16(binary.data()+16,dz);put16(binary.data()+20,int(g.nz));put16(binary.data()+24,5);
        put16(binary.data()+28,0);put16(binary.data()+54,1);put32(binary.data()+96,0x01020304);binary[300]=2;binary[301]=1;
        put16(binary.data()+302,1);put16(binary.data()+304,1);put16(binary.data()+308,24);put64(binary.data()+312,traces);put64(binary.data()+320,data_offset);
        std::array<char,3200> extended;extended.fill(' ');const std::string stanza=std::string("((SEG: Data Sample Measurement Unit ver 1.0))\n")+unit_stanza+
            "\n((Wave3D: Elastic Model ver 1.0))\nProfile = Wave3D elastic model 1\nTrace identification 256 = Vp (m/s)\nTrace identification 257 = Vs (m/s)\nTrace identification 258 = density (kg/m^3)\nDomain = depth in metres, positive down, origin zero\n((SEG: EndText))\n";
        std::copy(stanza.begin(),stanza.end(),extended.begin());write_exact(out,text.data(),text.size());write_exact(out,binary.data(),binary.size());write_exact(out,extended.data(),extended.size());
        const std::vector<float>* values[]{&model.physical.vp_m_s,&model.physical.vs_m_s,&model.physical.density_kg_m3};std::vector<unsigned char> samples(g.nz*4);
        std::uint64_t sequence=0;
        for(std::size_t y=0;y<g.ny;++y)for(std::size_t x=0;x<g.nx;++x)for(int p=0;p<3;++p){
            if((sequence&255)==0)operation_checkpoint(sequence,traces,"Write model depth columns");Trace h{};put32(h.data(),std::uint32_t(sequence+1));put32(h.data()+4,std::uint32_t(sequence+1));
            put32(h.data()+20,std::uint32_t(y*g.nx+x+1));put32(h.data()+24,p+1);put16(h.data()+28,256+p);put16(h.data()+70,-1000);put16(h.data()+88,1);
            put32(h.data()+180,std::uint32_t(coordinate(x,g.dx_m)));put32(h.data()+184,std::uint32_t(coordinate(y,g.dy_m)));
            put32(h.data()+188,std::uint32_t(y+1));put32(h.data()+192,std::uint32_t(x+1));put16(h.data()+114,int(g.nz));put16(h.data()+116,dz);put16(h.data()+202,p<2?6:-1);
            for(std::size_t z=0;z<g.nz;++z){std::uint32_t bits=0;const float v=(*values[p])[g.physical_linear_index(x,y,z)];std::memcpy(&bits,&v,4);put32(samples.data()+z*4,bits);}
            write_exact(out,h.data(),h.size());write_exact(out,samples.data(),samples.size());++sequence;
        }
        out.flush();require(bool(out),"Model SEG-Y flush failed");out.close();require(bool(out),"Model SEG-Y close failed");operation_checkpoint(traces,traces,"Commit model SEG-Y");
        std::filesystem::rename(part,path);
    }catch(...){std::error_code error;std::filesystem::remove(part,error);throw;}
}

Model read_model_segy(const std::filesystem::path& path,const Config& settings){
    operation_checkpoint(0,1,"Read model SEG-Y metadata");std::ifstream in(path,std::ios::binary);require(bool(in),"Cannot open model SEG-Y file");
    std::array<char,3200> text;Binary binary{};read_exact(in,text.data(),text.size());read_exact(in,binary.data(),binary.size());
    require(card(text,1)==signature&&card(text,6)==properties&&card(text,9)==depth_domain,
        u8"不支持的模型 SEG-Y：需要 Wave3D 模型标识、Vp、Vs、密度和深度网格；不能导入地震记录。");
    require(binary[300]==2&&binary[301]==1&&segy::u16(binary.data()+24)==5&&segy::u32(binary.data()+96)==0x01020304,
        "Model SEG-Y requires revision 2.1, big-endian IEEE float32 (code 5)");
    require(segy::u16(binary.data()+302)==1&&segy::i16(binary.data()+304)==1&&segy::u16(binary.data()+306)==0,
        "Model SEG-Y requires fixed traces, one extended textual header and no trace header extensions");
    require(segy::u16(binary.data()+54)==1&&segy::u32(binary.data()+68)==0&&segy::u32(binary.data()+72)==0&&segy::u32(binary.data()+76)==0&&segy::u32(binary.data()+328)==0,
        "Unsupported model SEG-Y units, extended sample counts/intervals or data trailers");
    require(get64(binary.data()+320)==data_offset,"Model SEG-Y first-trace offset differs from profile 1");
    Config c=settings;std::string key;long long nx=0,ny=0,nz=0;double dx=0,dy=0,dz=0,ox=0,oy=0,oz=0;
    {std::istringstream s(card(text,2));require(bool(s>>key)&&key=="C02"&&bool(s>>key)&&key=="NX"&&bool(s>>nx)&&bool(s>>key)&&key=="NY"&&bool(s>>ny)&&bool(s>>key)&&key=="NZ"&&bool(s>>nz),"Invalid model SEG-Y dimensions");s>>std::ws;require(s.eof(),"Unexpected model SEG-Y dimension metadata");}
    {std::istringstream s(card(text,3));require(bool(s>>key)&&key=="C03"&&bool(s>>key)&&key=="DX_M"&&bool(s>>dx)&&bool(s>>key)&&key=="DY_M"&&bool(s>>dy)&&bool(s>>key)&&key=="DZ_M"&&bool(s>>dz),"Missing model SEG-Y XYZ spacings");s>>std::ws;require(s.eof(),"Unexpected model SEG-Y spacing metadata");}
    {std::istringstream s(card(text,4));require(bool(s>>key)&&key=="C04"&&bool(s>>key)&&key=="ORIGIN_M"&&bool(s>>ox>>oy>>oz)&&ox==0&&oy==0&&oz==0,"Model SEG-Y profile 1 requires local origin (0,0,0); origin conversion is not implicit");s>>std::ws;require(s.eof(),"Unexpected model SEG-Y origin metadata");}
    require(nx>=12&&ny>=12&&nz>=12&&nx<=INT_MAX&&ny<=INT_MAX&&nz<=32767,"Model SEG-Y grid dimensions exceed supported ranges");
    require(std::isfinite(dx)&&dx==dy&&dx==dz&&dx>=1&&dx<=32767&&std::floor(dx)==dx,"Nonuniform/fractional model SEG-Y spacing requires an explicit extension; no resampling performed");
    c.nx=int(nx);c.ny=int(ny);c.nz=int(nz);c.spacing=float(dx);const auto g=grid(c);const int depth_step=interval(g);
    (void)coordinate(g.nx-1,g.dx_m);(void)coordinate(g.ny-1,g.dy_m);
    const auto traces=3ull*g.nx*g.ny;require(traces<=INT32_MAX&&get64(binary.data()+312)==traces,"Model SEG-Y trace count does not contain exactly all Vp/Vs/density columns");
    require(segy::u16(binary.data()+16)==depth_step&&segy::u16(binary.data()+20)==g.nz,"Model SEG-Y binary header disagrees with depth spacing or sample count");
    require(std::filesystem::file_size(path)==data_offset+traces*(240+4ull*g.nz),"Model SEG-Y byte count is inconsistent or truncated");
    std::array<char,3200> extended;read_exact(in,extended.data(),extended.size());require(std::string(extended.data(),extended.size()).find(unit_stanza)!=std::string::npos,
        "Model SEG-Y density measurement-unit stanza is missing");
    Model model;model.free_top=c.free_top;model.physical.grid=g;auto& data=model.physical;const auto cells=g.physical_cell_count();
    operation_checkpoint(0,cells,"Allocate model SEG-Y physical properties");data.vp_m_s.resize(cells);operation_checkpoint(0,cells,"Allocate model Vs");data.vs_m_s.resize(cells);operation_checkpoint(0,cells,"Allocate model density");data.density_kg_m3.resize(cells);
    std::vector<float>* values[]{&data.vp_m_s,&data.vs_m_s,&data.density_kg_m3};std::vector<unsigned char> seen(std::size_t(traces),0),samples(g.nz*4);Trace h{};
    for(std::uint64_t i=0;i<traces;++i){
        if((i&255)==0)operation_checkpoint(i,traces,"Read model SEG-Y depth columns");read_exact(in,h.data(),h.size());read_exact(in,samples.data(),samples.size());
        const auto y=std::int64_t(segy::i32(h.data()+188))-1,x=std::int64_t(segy::i32(h.data()+192))-1;const int p=segy::i16(h.data()+28)-256;
        require(x>=0&&y>=0&&x<c.nx&&y<c.ny&&p>=0&&p<3,"Model SEG-Y has unknown property code or out-of-range grid coordinates");
        const auto column=3*(std::size_t(y)*g.nx+std::size_t(x))+p;require(!seen[column],"Model SEG-Y contains duplicate property/grid columns");seen[column]=1;
        require(segy::u16(h.data()+114)==g.nz&&segy::u16(h.data()+116)==depth_step&&segy::i16(h.data()+202)==(p<2?6:-1),"Model SEG-Y trace sample count, depth spacing or property unit mismatch");
        require(segy::i16(h.data()+70)==-1000&&segy::i16(h.data()+88)==1&&segy::i32(h.data()+180)==coordinate(std::size_t(x),g.dx_m)&&segy::i32(h.data()+184)==coordinate(std::size_t(y),g.dy_m),"Model SEG-Y CDP coordinates/scalar disagree with model geometry");
        require(std::all_of(h.begin()+232,h.end(),[](unsigned char v){return v==0;})||std::memcmp(h.data()+232,"SEG00000",8)==0,"Model SEG-Y nonstandard trace header name/extension is unsupported");
        for(std::size_t z=0;z<g.nz;++z)(*values[p])[g.physical_linear_index(std::size_t(x),std::size_t(y),z)]=segy::decode(samples.data()+z*4,5);
    }
    require(std::all_of(seen.begin(),seen.end(),[](unsigned char n){return n==1;}),"Model SEG-Y is missing a property/grid column");
    operation_checkpoint(traces,traces,"Validate model SEG-Y physical properties");wave3d::require_valid_physical_model(data);return model;
}

ConvertedSegyModel::ConvertedSegyModel(ConvertedSegyModel&& other)noexcept:model(std::move(other.model)),s3dm_path(std::move(other.s3dm_path)),directory_(std::move(other.directory_)),retained_(other.retained_){other.retained_=true;}
ConvertedSegyModel::~ConvertedSegyModel(){
    if(retained_||directory_.empty())return;std::error_code error;std::filesystem::remove(s3dm_path,error);auto part=s3dm_path;part+=L".part";std::filesystem::remove(part,error);std::filesystem::remove(directory_,error);
}
ConvertedSegyModel convert_model_segy(const std::filesystem::path& source,const Config& settings,const std::filesystem::path& root){
    ConvertedSegyModel converted;auto model=read_model_segy(source,settings);const auto cache=root.empty()?cache_directory():root;std::filesystem::create_directories(cache);
    static std::atomic<unsigned long long> serial{0};
    for(int attempt=0;attempt<100;++attempt){auto directory=cache/("model-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())+"-"+std::to_string(serial.fetch_add(1)));
        if(std::filesystem::create_directory(directory)){converted.directory_=std::move(directory);break;}}
    require(!converted.directory_.empty(),"Cannot reserve an exclusive converted-model cache directory");
    converted.s3dm_path=converted.directory_/"model.s3dm";write_s3dm(converted.s3dm_path,model);
    // Actually consume the native format before publishing a usable model.
    auto native=std::make_shared<Model>(read_s3dm(converted.s3dm_path,settings.grid_limits,settings.spatial_order));
    require(native->physical.vp_m_s==model.physical.vp_m_s&&native->physical.vs_m_s==model.physical.vs_m_s&&native->physical.density_kg_m3==model.physical.density_kg_m3,
        "SEG-Y to S3DM conversion changed physical property samples");converted.model=std::move(native);return converted;
}
}
