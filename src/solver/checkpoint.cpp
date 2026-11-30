#include "wave3d/cuda/forward_session.hpp"
#include "wave3d/cuda/cuda_error.hpp"
#include "checkpoint_io.hpp"
#include "propagation_precision.hpp"
#include <fstream>
#include <cstring>
#include <limits>

namespace wave3d::cuda {
namespace {
namespace io=checkpoint_detail;namespace fs=std::filesystem;
constexpr std::size_t header_size=192;
using Header=std::array<unsigned char,header_size>;
void require(bool value,const char* text){if(!value)throw std::runtime_error(text);}
std::size_t size_value(std::uint64_t value){require(value<=std::numeric_limits<std::size_t>::max(),"Checkpoint count overflow");return std::size_t(value);}
std::size_t bytes(std::size_t count){return detail::checked_size_product(count,4,"Checkpoint byte count overflow");}
std::vector<unsigned char> context_bytes(const CheckpointContext& c){
    require(c.output_identity.size()<=65536,"Checkpoint output identity exceeds 64 KiB");std::vector<unsigned char> out(24+c.output_identity.size());
    io::put(out.data(),c.shot_id,8);io::put(out.data()+8,c.output_cursor,8);io::put(out.data()+16,c.output_identity.size(),8);std::copy(c.output_identity.begin(),c.output_identity.end(),out.begin()+24);return out;
}
struct Writer {
    std::ostream& stream;io::Crc32 crc;std::size_t count=0;
    void write(const void* p,std::size_t n){stream.write(static_cast<const char*>(p),std::streamsize(n));require(bool(stream),"Checkpoint write failed");crc.add(p,n);count+=n;}
    void number(std::uint64_t value){unsigned char raw[8];io::put(raw,value,8);write(raw,8);}
    void floats(const std::vector<float>& values){number(values.size());if(!values.empty())write(values.data(),bytes(values.size()));}
};
struct Reader {
    std::istream& stream;io::Crc32 crc;std::size_t count=0;
    void read(void* p,std::size_t n){stream.read(static_cast<char*>(p),std::streamsize(n));require(bool(stream),"Truncated checkpoint");crc.add(p,n);count+=n;}
    std::uint64_t number(){unsigned char raw[8];read(raw,8);return io::get(raw,8);}
    void skip(std::size_t n){std::array<unsigned char,65536> block{};while(n){const auto k=std::min(n,block.size());read(block.data(),k);n-=k;}}
    std::vector<float> floats(std::size_t expected,bool allocate){require(number()==expected,"Checkpoint array layout mismatch");if(!allocate){skip(bytes(expected));return {};}
        std::vector<float> values(expected);if(expected)read(values.data(),bytes(expected));return values;}
};
std::size_t payload_size(std::size_t cells,std::size_t history,const DeviceCpmlState& cp,std::size_t context){
    auto result=context;const auto add=[&](std::size_t n){result=detail::checked_size_add(result,detail::checked_size_add(8,bytes(n),"Checkpoint overflow"),"Checkpoint overflow");};
    for(int i=0;i<9;++i)add(cells);for(int i=0;i<18;++i)add(cp.compact_size(i));for(int i=0;i<3;++i)add(history);return result;
}
std::array<DeviceReadOnlyFloatView,9> views(const DeviceElasticWavefield& w){const auto v=w.const_view();return {v.vx_m_s,v.vy_m_s,v.vz_m_s,v.sxx_pa,v.syy_pa,v.szz_pa,v.sxy_pa,v.sxz_pa,v.syz_pa};}
}

int CudaForwardSession::propagation_precision_id()noexcept{return sizeof(PropagationReal)==4?1:0;}

std::array<unsigned char,32> CudaForwardSession::input_identity(const ElasticCoefficients& c,const PreparedMomentTensorSource* source,const PreparedSurfaceTraction* load,
    const PreparedReceiverSet& receivers,const CpmlProfile& cp,const std::optional<TractionFreeSurface>& surface,std::size_t total){
    io::native_format();io::Sha256 hash;
    const auto integer=[&](std::uint64_t value){unsigned char raw[8];io::put(raw,value,8);hash.add(raw,8);};
    const auto real=[&](double value){integer(io::bits(value));};
    const auto volume=[&](const std::vector<float>& values){integer(values.size());if(!values.empty())hash.add(values.data(),bytes(values.size()));};
    const auto stencil=[&](const TrilinearStencil& s){integer(std::uint64_t(s.lattice));for(const auto& node:s.nodes){integer(node.linear_index);real(node.weight);}};
    const auto& g=c.grid;for(auto n:{g.nx,g.ny,g.nz,g.halo,g.x_boundary.lower_absorbing,g.x_boundary.upper_absorbing,g.y_boundary.lower_absorbing,g.y_boundary.upper_absorbing,g.z_boundary.lower_absorbing,g.z_boundary.upper_absorbing})integer(n);
    integer(g.spatial_order);real(g.dx_m);real(g.dy_m);real(g.dz_m);integer(total);integer(propagation_precision_id());integer(surface.has_value());
    // Revision of the time/space/source convention; bump for incompatible kernels.
    integer(1);
    for(const auto* field:{&c.lambda_pa,&c.shear_modulus_pa,&c.bulk_modulus_pa,&c.buoyancy_x_m3_kg,&c.buoyancy_y_m3_kg,&c.buoyancy_z_m3_kg,&c.shear_modulus_xy_pa,&c.shear_modulus_xz_pa,&c.shear_modulus_yz_pa})volume(*field);
    integer(source?0:1);
    if(source){const auto& s=source->source;for(double value:{s.physical_location.x_m,s.physical_location.y_m,s.physical_location.z_m,s.storage_location.x,s.storage_location.y,s.storage_location.z,s.origin_time_s,
        s.moment.m_xx_nm,s.moment.m_yy_nm,s.moment.m_zz_nm,s.moment.m_xy_nm,s.moment.m_xz_nm,s.moment.m_yz_nm,s.wavelet.dominant_frequency_hz,s.wavelet.peak_delay_s,s.wavelet.peak_rate_s_inv})real(value);
        for(const auto* s:{&source->sxx,&source->syy,&source->szz,&source->sxy,&source->sxz,&source->syz})stencil(*s);
    }else{const auto& s=load->specification;for(double value:{s.centre_m.x_m,s.centre_m.y_m,s.centre_m.z_m,s.width_x_m,s.width_y_m,s.peak_traction_z_pa,s.frequency_hz,s.delay_s})real(value);volume(load->peak_traction_z_pa);}
    integer(receivers.receivers.size());for(const auto& r:receivers.receivers){for(double value:{r.receiver.physical_location.x_m,r.receiver.physical_location.y_m,r.receiver.physical_location.z_m,r.receiver.storage_location.x,r.receiver.storage_location.y,r.receiver.storage_location.z})real(value);stencil(r.vx);stencil(r.vy);stencil(r.vz);}
    const auto& p=cp.parameters;for(double value:{p.dt_s,p.maximum_velocity_m_s,p.dominant_frequency_hz,p.target_reflection,p.polynomial_power,p.kappa_max})real(value);
    for(bool side:{p.sides.x_min,p.sides.x_max,p.sides.y_min,p.sides.y_max,p.sides.z_min,p.sides.z_max})integer(side);
    for(const auto& axis:cp.axes)for(const auto* field:{&axis.a_integer,&axis.b_integer,&axis.inverse_kappa_integer,&axis.a_half,&axis.b_half,&axis.inverse_kappa_half})volume(*field);
    return hash.finish();
}

void CudaForwardSession::save_checkpoint(const fs::path& path,const CheckpointContext& context){
    require_usable();io::native_format();require(completed_steps_>0,"Checkpoint requires a completed full time step");
    auto part=path;part+=".part";require(!fs::exists(path)&&!fs::exists(part),"Checkpoint destination or temporary file already exists");
    const auto encoded_context=context_bytes(context);device_traces_.refresh_preview();synchronize();
    const auto history=detail::checked_size_product(receiver_count(),completed_steps_,"Checkpoint history overflow");
    Header header{};std::memcpy(header.data(),"W3DCHK1\0",8);io::put(header.data()+8,1,4);io::put(header.data()+12,header_size,4);
    for(const auto& item:{std::pair<std::size_t,std::uint64_t>{16,completed_steps_},{24,total_steps_},{32,grid_.allocated_cell_count()},{40,receiver_count()},{48,io::bits(dt_s_)},
        {64,payload_size(grid_.allocated_cell_count(),history,device_cpml_state_,encoded_context.size())},{104,encoded_context.size()},
        {120,grid_.allocated_nx()},{128,grid_.allocated_ny()},{136,grid_.allocated_nz()},{144,grid_.halo},{152,device_traces_.copied_receiver_values()},
        {160,io::bits((double(completed_steps_)-.5)*dt_s_)},{168,io::bits(double(completed_steps_)*dt_s_)}})io::put(header.data()+item.first,item.second,8);
    io::put(header.data()+56,grid_.spatial_order,4);io::put(header.data()+60,propagation_precision_id(),4);io::put(header.data()+176,device_surface_load_?1:0,4);io::put(header.data()+180,2,4);
    std::copy(checkpoint_identity_.begin(),checkpoint_identity_.end(),header.begin()+72);
    bool created=false;
    try{std::ofstream out(part,std::ios::binary);require(bool(out),"Cannot create checkpoint temporary file");created=true;out.write(reinterpret_cast<const char*>(header.data()),header.size());Writer writer{out};writer.write(encoded_context.data(),encoded_context.size());
        for(const auto& field:views(wavefield_)){std::vector<float> host(field.size());check(cudaMemcpy(host.data(),field.data(),bytes(host.size()),cudaMemcpyDeviceToHost),"checkpoint wavefield download");writer.floats(host);}
        for(int slot=0;slot<18;++slot)writer.floats(device_cpml_state_.download_compact(slot));
        for(int component=0;component<3;++component){writer.number(history);const auto& values=device_traces_.host_component(component);for(std::size_t receiver=0;receiver<receiver_count();++receiver)writer.write(values.data()+receiver*total_steps_,bytes(completed_steps_));}
        require(writer.count==io::get(header.data()+64,8),"Internal checkpoint size mismatch");io::put(header.data()+112,writer.crc.value(),4);io::Crc32 crc;crc.add(header.data(),header.size());io::put(header.data()+116,crc.value(),4);
        out.seekp(0);out.write(reinterpret_cast<const char*>(header.data()),header.size());out.flush();require(bool(out),"Checkpoint flush failed");out.close();require(bool(out),"Checkpoint close failed");require(!fs::exists(path),"Checkpoint destination appeared before commit");fs::rename(part,path);
    }catch(...){if(created){std::error_code ignored;fs::remove(part,ignored);}throw;}
}

void CudaForwardSession::restore_checkpoint(const fs::path& path,const CheckpointContext& context){
    require_usable();io::native_format();require(completed_steps_==0&&device_traces_.archived_steps()==0,"Checkpoint restore requires a fresh session");
    std::ifstream in(path,std::ios::binary);require(bool(in),"Cannot open checkpoint");Header header{};in.read(reinterpret_cast<char*>(header.data()),header.size());require(bool(in),"Truncated checkpoint header");
    require(std::memcmp(header.data(),"W3DCHK1\0",8)==0&&io::get(header.data()+8,4)==1&&io::get(header.data()+12,4)==header_size,"Unsupported checkpoint signature/version");
    const auto expected_crc=io::get(header.data()+116,4);io::put(header.data()+116,0,4);io::Crc32 crc;crc.add(header.data(),header.size());require(crc.value()==expected_crc,"Checkpoint header CRC32 mismatch");
    require(std::equal(checkpoint_identity_.begin(),checkpoint_identity_.end(),header.begin()+72),"Checkpoint model/source/receiver/CPML/numerics identity mismatch");
    const auto steps=size_value(io::get(header.data()+16,8));require(steps>0&&steps<=total_steps_,"Invalid checkpoint completed step");
    const auto encoded_context=context_bytes(context);const auto history=detail::checked_size_product(receiver_count(),steps,"Checkpoint history overflow");
    require(io::get(header.data()+24,8)==total_steps_&&io::get(header.data()+32,8)==grid_.allocated_cell_count()&&io::get(header.data()+40,8)==receiver_count()&&io::get(header.data()+48,8)==io::bits(dt_s_),"Checkpoint dimensions/time do not match session");
    require(io::get(header.data()+56,4)==std::uint64_t(grid_.spatial_order)&&io::get(header.data()+60,4)==std::uint64_t(propagation_precision_id())&&io::get(header.data()+104,8)==encoded_context.size(),"Checkpoint precision/order/context layout mismatch");
    require(io::get(header.data()+120,8)==grid_.allocated_nx()&&io::get(header.data()+128,8)==grid_.allocated_ny()&&io::get(header.data()+136,8)==grid_.allocated_nz()&&io::get(header.data()+144,8)==grid_.halo,"Checkpoint allocated grid mismatch");
    require(io::get(header.data()+160,8)==io::bits((double(steps)-.5)*dt_s_)&&io::get(header.data()+168,8)==io::bits(double(steps)*dt_s_)&&io::get(header.data()+176,4)==std::uint64_t(device_surface_load_?1:0)&&io::get(header.data()+180,4)==2&&io::get(header.data()+184,8)==0,"Checkpoint time-layer/source convention mismatch");
    const auto payload=payload_size(grid_.allocated_cell_count(),history,device_cpml_state_,encoded_context.size());require(io::get(header.data()+64,8)==payload,"Checkpoint payload size mismatch");
    in.seekg(0,std::ios::end);require(in.tellg()==std::streamoff(header_size+payload),"Checkpoint file length mismatch");
    const auto walk=[&](bool upload){in.clear();in.seekg(header_size);Reader reader{in};std::vector<unsigned char> actual_context(encoded_context.size());reader.read(actual_context.data(),actual_context.size());require(actual_context==encoded_context,"Checkpoint shot/output context mismatch");
        for(int component=0;component<9;++component){auto values=reader.floats(grid_.allocated_cell_count(),upload);if(upload)wavefield_.upload_component(component,values);}
        for(int slot=0;slot<18;++slot){auto values=reader.floats(device_cpml_state_.compact_size(slot),upload);if(upload)device_cpml_state_.upload_compact(slot,values);}
        std::array<std::vector<float>,3> prefix;for(auto& values:prefix)values=reader.floats(history,upload);
        require(reader.count==payload&&reader.crc.value()==io::get(header.data()+112,4),"Checkpoint payload CRC32 mismatch");
        if(upload)device_traces_.restore_archived_prefix(steps,prefix,size_value(io::get(header.data()+152,8)));
    };
    // First pass validates all array lengths and CRCs without mutating the GPU.
    walk(false);
    try{walk(true);synchronize();completed_steps_=steps;}catch(...){failed_=true;throw;}
}
}
