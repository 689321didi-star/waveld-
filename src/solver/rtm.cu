#include "wave3d/cuda/rtm.hpp"
#include "wave3d/cuda/cuda_error.hpp"
#include <algorithm>

namespace wave3d::cuda {
namespace {
struct Three {float* values[3];};struct ConstThree {const float* values[3];};
struct Four {float* values[4];};struct ConstFour {const float* values[4];};struct Five {double* values[5];};
__global__ void scatter(Three wave,ConstThree data,const std::size_t* indices,const double* weights,std::size_t receivers,std::size_t samples,std::size_t sample,double scale){
    const auto component=threadIdx.x;if(component>=3)return;
    for(std::size_t receiver=0;receiver<receivers;++receiver){const double value=scale*double(data.values[component][receiver*samples+sample]);if(value==0)continue;
        for(std::size_t node=0;node<8;++node){const auto flat=(receiver*3+component)*8+node;auto& target=wave.values[component][indices[flat]];target=float(double(target)+weights[flat]*value);}}
}
struct Stencil {std::size_t nx,ny,px,py,count,ox,oy,oz;int radius;double inverse[3],coeff[6];};
__device__ double derivative(const float* values,std::size_t target,std::size_t stride,int axis,bool i2h,const Stencil& s){double sum=0;
    for(int k=0;k<s.radius;++k){const auto positive=i2h?target+(k+1)*stride:target+k*stride;const auto negative=i2h?target-k*stride:target-(k+1)*stride;sum+=s.coeff[k]*(double(values[positive])-values[negative]);}return sum*s.inverse[axis];
}
__device__ double edge_curl(ConstThree v,std::size_t index,int axis,const Stencil& s){const std::size_t stride[3]={1,s.nx,s.nx*s.ny};const int a=(axis+1)%3,b=(axis+2)%3;
    return derivative(v.values[b],index,stride[a],a,true,s)-derivative(v.values[a],index,stride[b],b,true,s);
}
__global__ void modes(ConstThree v,Four out,Stencil s,bool p_only){
    for(auto p=std::size_t(blockIdx.x)*blockDim.x+threadIdx.x;p<s.count;p+=std::size_t(blockDim.x)*gridDim.x){const auto x=p%s.px,y=(p/s.px)%s.py,z=p/(s.px*s.py);const auto i=x+s.ox+s.nx*(y+s.oy+s.ny*(z+s.oz));
        const std::size_t stride[3]={1,s.nx,s.nx*s.ny};double divergence=0;for(int axis=0;axis<3;++axis)divergence+=derivative(v.values[axis],i,stride[axis],axis,false,s);out.values[0][p]=float(divergence);
        if(!p_only)for(int axis=0;axis<3;++axis){const auto a=stride[(axis+1)%3],b=stride[(axis+2)%3];out.values[axis+1][p]=float(.25*(edge_curl(v,i,axis,s)+edge_curl(v,i-a,axis,s)+edge_curl(v,i-b,axis,s)+edge_curl(v,i-a-b,axis,s)));}
    }
}
__global__ void correlate(const float* source,ConstFour receiver,Five images,std::size_t cells,double dt){
    for(auto i=std::size_t(blockIdx.x)*blockDim.x+threadIdx.x;i<cells;i+=std::size_t(blockDim.x)*gridDim.x){const double p=source[i];for(int c=0;c<4;++c)images.values[c][i]-=dt*p*double(receiver.values[c][i]);images.values[4][i]+=dt*p*p;}
}
unsigned blocks(std::size_t n){return unsigned(std::min<std::size_t>((n+255)/256,65535));}
}
void add_receiver_transpose(DeviceElasticWavefield& w,const DeviceReceiverSet& receivers,const DeviceRtmData& data,std::size_t sample,double scale){
    if(!same_grid_geometry(w.grid(),receivers.grid())||receivers.receiver_count()!=data.receiver_count()||sample>=data.sample_count()||!std::isfinite(scale))throw std::invalid_argument("RTM injection geometry/time mismatch");
    scatter<<<1,32>>>(Three{{w.vx_m_s_.get(),w.vy_m_s_.get(),w.vz_m_s_.get()}},ConstThree{{data.component(0),data.component(1),data.component(2)}},receivers.linear_indices_.get(),receivers.weights_.get(),data.receiver_count(),data.sample_count(),sample,scale);
    check_last_launch("deterministic receiver transpose injection");
}
void compute_mode_attributes(const DeviceElasticWavefieldConstView& v,DeviceModeAttributes& output,bool p_only){
    require_valid_device_elastic_wavefield_view(v);const auto& g=v.grid;if(!same_grid_geometry(g,output.grid)||g.halo<g.radius())throw std::invalid_argument("RTM mode grid/radius mismatch");
    for(const auto& field:output.fields)if(field.size()!=g.physical_cell_count())throw std::invalid_argument("RTM mode output size mismatch");
    Stencil s{g.allocated_nx(),g.allocated_ny(),g.nx,g.ny,g.physical_cell_count(),g.physical_origin_x(),g.physical_origin_y(),g.physical_origin_z(),int(g.radius()),{1./g.dx_m,1./g.dy_m,1./g.dz_m},{}};
    const auto coefficients=spatial_coefficients(g.spatial_order);for(int i=0;i<6;++i)s.coeff[i]=coefficients[i];
    modes<<<blocks(s.count),256>>>(ConstThree{{v.vx_m_s.data(),v.vy_m_s.data(),v.vz_m_s.data()}},Four{{output.fields[0].get(),output.fields[1].get(),output.fields[2].get(),output.fields[3].get()}},s,p_only);check_last_launch("physical P/S rate attributes");
}
void accumulate_rtm_images(const DeviceBuffer<float>& source,const DeviceModeAttributes& receiver,DeviceRtmImages& images,double dt){
    if(!same_grid_geometry(receiver.grid,images.grid)||source.size()!=images.grid.physical_cell_count()||!std::isfinite(dt)||dt<=0)throw std::invalid_argument("RTM correlation requires matching fields and positive dt");
    for(const auto& field:receiver.fields)if(field.size()!=source.size())throw std::invalid_argument("RTM receiver attribute size mismatch");
    for(const auto& field:images.fields)if(field.size()!=source.size())throw std::invalid_argument("RTM image size mismatch");
    correlate<<<blocks(source.size()),256>>>(source.get(),ConstFour{{receiver.fields[0].get(),receiver.fields[1].get(),receiver.fields[2].get(),receiver.fields[3].get()}},Five{{images.fields[0].get(),images.fields[1].get(),images.fields[2].get(),images.fields[3].get(),images.fields[4].get()}},source.size(),dt);check_last_launch("PP/vector-PS cross correlation");
}
}
