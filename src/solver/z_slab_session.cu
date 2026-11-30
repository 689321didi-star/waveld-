#include "wave3d/cuda/z_slab_session.hpp"
#include "wave3d/cuda/cuda_error.hpp"
#include <algorithm>
#include <limits>

namespace wave3d::cuda {
namespace {
using HostFields = std::array<std::vector<float>*,9>;
HostFields host_fields(ElasticWavefield& w) {
    return {&w.vx_m_s,&w.vy_m_s,&w.vz_m_s,&w.sxx_pa,&w.syy_pa,
        &w.szz_pa,&w.sxy_pa,&w.sxz_pa,&w.syz_pa};
}
std::vector<float> cut(const std::vector<float>& v, std::size_t begin, std::size_t count) {
    if (begin > v.size() || count > v.size()-begin)
        throw std::invalid_argument("Z slab slice outside global storage");
    return {v.begin()+begin,v.begin()+begin+count};
}
ElasticCoefficients cut_coefficients(const ElasticCoefficients& c, const ZSlabGeometry& g) {
    ElasticCoefficients out; out.grid=g.local_grid;
    const auto begin=g.global_storage_z_begin*c.grid.allocated_nx()*c.grid.allocated_ny();
    const auto count=g.local_grid.allocated_cell_count();
    // Slice already averaged global coefficients: never re-average at an interface.
    const std::array<const std::vector<float>*,9> src{&c.lambda_pa,&c.shear_modulus_pa,
        &c.bulk_modulus_pa,&c.buoyancy_x_m3_kg,&c.buoyancy_y_m3_kg,&c.buoyancy_z_m3_kg,
        &c.shear_modulus_xy_pa,&c.shear_modulus_xz_pa,&c.shear_modulus_yz_pa};
    const std::array<std::vector<float>*,9> dst{&out.lambda_pa,&out.shear_modulus_pa,
        &out.bulk_modulus_pa,&out.buoyancy_x_m3_kg,&out.buoyancy_y_m3_kg,&out.buoyancy_z_m3_kg,
        &out.shear_modulus_xy_pa,&out.shear_modulus_xz_pa,&out.shear_modulus_yz_pa};
    for(std::size_t i=0;i<dst.size();++i)*dst[i]=cut(*src[i],begin,count);
    return out;
}
CpmlProfile cut_profile(const CpmlProfile& p, const ZSlabGeometry& g, bool first, bool last) {
    auto out=p; out.grid=g.local_grid;
    out.parameters.sides.z_min=first; out.parameters.sides.z_max=last;
    auto& a=out.axes[2];
    for(auto* v:{&a.a_integer,&a.b_integer,&a.inverse_kappa_integer,
                 &a.a_half,&a.b_half,&a.inverse_kappa_half})
        *v=cut(*v,g.global_storage_z_begin,g.local_grid.allocated_nz());
    require_valid_cpml_profile(out);
    return out;
}
struct Injection { std::size_t index; int component; double moment,weight; };
struct DeviceFields {float* values[9];};
__global__ void inject_owned(DeviceFields fields,const Injection* nodes,std::size_t count,double scale) {
    const auto i=std::size_t(threadIdx.x); if(i>=count)return;
    const auto n=nodes[i];
    const double increment=scale*n.moment*n.weight;
    auto& value=fields.values[n.component+3][n.index];
    value=static_cast<float>(static_cast<double>(value)+increment);
}
}

struct SingleDeviceZSlabSession::Impl {
    struct Slab {
        DeviceElasticWavefield wave;
        DeviceElasticCoefficients coefficients;
        DeviceCpmlProfile profile;
        DeviceCpmlState cpml;
        DeviceBuffer<Injection> injection;
        Slab(const ElasticCoefficients& c,const CpmlProfile& p)
            :wave(c.grid),coefficients(c),profile(p),cpml(p) {}
    };
    Grid3D grid;
    double dt{};
    int device{};
    std::size_t step{};
    bool failed=false;
    std::optional<PreparedMomentTensorSource> source;
    std::vector<ZSlabGeometry> geometry;
    std::vector<std::unique_ptr<Slab>> data;

    void require_device() const {
        int current; check(cudaGetDevice(&current),"query Z slab device");
        if(current!=device)throw std::logic_error("Z slab session used on a different CUDA device");
        if(failed)throw std::logic_error("Z slab session is unusable after a failed operation");
    }
    void exchange(bool stresses) {
        const auto plane=grid.allocated_nx()*grid.allocated_ny();
        const auto width=grid.radius();
        const auto bytes=plane*width*sizeof(float);
        for(std::size_t i=0;i+1<data.size();++i) {
            auto left=SingleDeviceZSlabSession::fields(data[i]->wave);
            auto right=SingleDeviceZSlabSession::fields(data[i+1]->wave);
            const auto& a=geometry[i]; const auto& b=geometry[i+1];
            for(int c=stresses?3:0;c<(stresses?9:3);++c) {
                check(cudaMemcpyAsync(right[c]+(b.owned_z_begin-width)*plane,
                    left[c]+(a.owned_z_end-width)*plane,bytes,cudaMemcpyDeviceToDevice,0),"exchange lower Z halo");
                check(cudaMemcpyAsync(left[c]+a.owned_z_end*plane,
                    right[c]+b.owned_z_begin*plane,bytes,cudaMemcpyDeviceToDevice,0),"exchange upper Z halo");
            }
        }
    }
};

std::array<float*,9> SingleDeviceZSlabSession::fields(DeviceElasticWavefield& w) {
    return {w.vx_m_s_.get(),w.vy_m_s_.get(),w.vz_m_s_.get(),w.sxx_pa_.get(),
        w.syy_pa_.get(),w.szz_pa_.get(),w.sxy_pa_.get(),w.sxz_pa_.get(),w.syz_pa_.get()};
}

SingleDeviceZSlabSession::SingleDeviceZSlabSession(const ElasticCoefficients& c,
    const CpmlProfile& p,std::size_t count,std::optional<PreparedMomentTensorSource> source)
    :impl_(std::make_unique<Impl>()) {
    require_valid_elastic_coefficient_layout(c); require_valid_cpml_profile(p);
    if(CudaForwardSession::propagation_precision_id()!=0)
        throw std::invalid_argument("Z slab experiment supports mixed precision only");
    if(!same_grid_geometry(c.grid,p.grid))throw std::invalid_argument("Z slab coefficient/profile grid mismatch");
    const auto& sides=p.parameters.sides;
    if(!sides.x_min||!sides.x_max||!sides.y_min||!sides.y_max||!sides.z_min||!sides.z_max)
        throw std::invalid_argument("Z slab experiment requires full absorbing boundaries");
    if(count==0||count>c.grid.nz/c.grid.radius())
        throw std::invalid_argument("Each Z slab must own at least one stencil radius of physical cells");
    if(source) {
        require_valid_prepared_moment_tensor_source(*source);
        if(!same_grid_geometry(source->grid,c.grid))throw std::invalid_argument("Z slab source grid mismatch");
    }
    auto& s=*impl_; s.grid=c.grid; s.dt=p.parameters.dt_s; s.source=std::move(source);
    check(cudaGetDevice(&s.device),"select Z slab device");
    std::size_t begin=0;
    for(std::size_t i=0;i<count;++i) {
        const bool first=i==0,last=i+1==count;
        auto local=c.grid;local.nz=c.grid.nz/count+(i<c.grid.nz%count);
        local.z_boundary={first?c.grid.z_boundary.lower_absorbing:0,
                          last?c.grid.z_boundary.upper_absorbing:0};
        ZSlabGeometry g{local,begin,
            c.grid.physical_origin_z()+begin-local.physical_origin_z(),
            first?0:local.physical_origin_z(),
            last?local.allocated_nz():local.physical_origin_z()+local.nz};
        s.geometry.push_back(g);
        s.data.push_back(std::make_unique<Impl::Slab>(cut_coefficients(c,g),cut_profile(p,g,first,last)));
        begin+=local.nz;
        if(s.source) {
            const auto& src=*s.source; const auto& m=src.source.moment;
            const std::array<double,6> moments{m.m_xx_nm,m.m_yy_nm,m.m_zz_nm,m.m_xy_nm,m.m_xz_nm,m.m_yz_nm};
            const std::array<const TrilinearStencil*,6> stencils{&src.sxx,&src.syy,&src.szz,&src.sxy,&src.sxz,&src.syz};
            const auto plane=c.grid.allocated_nx()*c.grid.allocated_ny();
            std::vector<Injection> nodes;
            for(int component=0;component<6;++component)for(const auto& n:stencils[component]->nodes) {
                const auto global_z=n.linear_index/plane;
                if(global_z>=g.global_storage_z_begin+g.owned_z_begin && global_z<g.global_storage_z_begin+g.owned_z_end)
                    nodes.push_back({n.linear_index-g.global_storage_z_begin*plane,component,moments[component],n.weight});
            }
            s.data.back()->injection.allocate(nodes.size());
            s.data.back()->injection.copy_from_host(nodes.data(),nodes.size());
        }
    }
    synchronize();
}

SingleDeviceZSlabSession::~SingleDeviceZSlabSession() {
    // DeviceBuffer itself is device-agnostic: release this session on its owner.
    if(impl_) {
        int previous=impl_->device;
        if(cudaGetDevice(&previous)==cudaSuccess) {
            const int owner=impl_->device;
            if(cudaSetDevice(owner)==cudaSuccess) {impl_.reset(); (void)cudaSetDevice(previous);}
        }
    }
}
const Grid3D& SingleDeviceZSlabSession::grid()const noexcept{return impl_->grid;}
const std::vector<ZSlabGeometry>& SingleDeviceZSlabSession::slabs()const noexcept{return impl_->geometry;}
std::size_t SingleDeviceZSlabSession::completed_steps()const noexcept{return impl_->step;}

void SingleDeviceZSlabSession::reset(const ElasticWavefield& initial) {
    auto& s=*impl_;s.require_device();require_valid_elastic_wavefield_layout(initial);
    if(!same_grid_geometry(initial.grid,s.grid))throw std::invalid_argument("Z slab initial grid mismatch");
    const std::array<const std::vector<float>*,9> src{&initial.vx_m_s,&initial.vy_m_s,&initial.vz_m_s,
        &initial.sxx_pa,&initial.syy_pa,&initial.szz_pa,&initial.sxy_pa,&initial.sxz_pa,&initial.syz_pa};
    try {
        const auto plane=s.grid.allocated_nx()*s.grid.allocated_ny();
        for(std::size_t i=0;i<s.data.size();++i) {
            const auto& g=s.geometry[i];
            for(int c=0;c<9;++c)s.data[i]->wave.upload_component(c,cut(*src[c],g.global_storage_z_begin*plane,g.local_grid.allocated_cell_count()));
            s.data[i]->cpml.zero();
        }
        synchronize();s.step=0;
    }catch(...){s.failed=true;throw;}
}

void SingleDeviceZSlabSession::advance(std::size_t steps) {
    auto& s=*impl_;s.require_device();
    if(!steps||steps>std::numeric_limits<std::size_t>::max()-s.step)
        throw std::invalid_argument("Invalid Z slab advance count");
    const auto end=s.step+steps;
    try {
        for(;s.step<end;++s.step) {
            double scale=0;
            if(s.source) {
                const double time=double(s.step)*s.dt;
                scale=-s.dt*source_time_value(s.source->source,time)/
                    (double(s.grid.dx_m)*double(s.grid.dy_m)*double(s.grid.dz_m));
                if(!std::isfinite(time)||!std::isfinite(scale))throw std::overflow_error("Z slab source time/scale overflow");
            }
            for(std::size_t i=0;i<s.data.size();++i) {
                auto& d=*s.data[i];const auto& g=s.geometry[i];
                update_elastic_stresses_cpml_z_slab(d.wave,d.coefficients,d.profile,d.cpml,g.owned_z_begin,g.owned_z_end);
                if(!d.injection.empty()) {
                    DeviceFields f{};const auto ptr=fields(d.wave);std::copy(ptr.begin(),ptr.end(),f.values);
                    inject_owned<<<1,64>>>(f,d.injection.get(),d.injection.size(),scale);
                    check_last_launch("inject owned Z slab source");
                }
            }
            s.exchange(true);
            for(std::size_t i=0;i<s.data.size();++i) {
                auto& d=*s.data[i];const auto& g=s.geometry[i];
                update_elastic_velocities_cpml_z_slab(d.wave,d.coefficients,d.profile,d.cpml,g.owned_z_begin,g.owned_z_end);
            }
            s.exchange(false);
        }
        synchronize();
    }catch(...){s.failed=true;throw;}
}

void SingleDeviceZSlabSession::download_wavefield(ElasticWavefield& out)const {
    const auto& s=*impl_;s.require_device();require_valid_elastic_wavefield_layout(out);
    if(!same_grid_geometry(out.grid,s.grid))throw std::invalid_argument("Z slab output grid mismatch");
    const auto dst=host_fields(out);const auto plane=s.grid.allocated_nx()*s.grid.allocated_ny();
    for(std::size_t i=0;i<s.data.size();++i) {
        const auto& g=s.geometry[i];const auto src=fields(s.data[i]->wave);
        for(int c=0;c<9;++c)check(cudaMemcpy(dst[c]->data()+(g.global_storage_z_begin+g.owned_z_begin)*plane,
            src[c]+g.owned_z_begin*plane,(g.owned_z_end-g.owned_z_begin)*plane*sizeof(float),cudaMemcpyDeviceToHost),"gather owned Z slab field");
    }
}
void SingleDeviceZSlabSession::download_cpml_state(CpmlState& out)const {
    const auto& s=*impl_;s.require_device();
    if(!same_grid_geometry(out.grid,s.grid))throw std::invalid_argument("Z slab CPML output grid mismatch");
    for(const auto& f:out.fields)if(f.size()!=s.grid.allocated_cell_count())throw std::invalid_argument("Invalid Z slab CPML output layout");
    const auto plane=s.grid.allocated_nx()*s.grid.allocated_ny();
    for(std::size_t i=0;i<s.data.size();++i) {
        const auto& g=s.geometry[i];CpmlState local(g.local_grid);s.data[i]->cpml.download(local);
        for(int c=0;c<18;++c)std::copy(local.fields[c].begin()+g.owned_z_begin*plane,
            local.fields[c].begin()+g.owned_z_end*plane,
            out.fields[c].begin()+(g.global_storage_z_begin+g.owned_z_begin)*plane);
    }
}
} // namespace wave3d::cuda
