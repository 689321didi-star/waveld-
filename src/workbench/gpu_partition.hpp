#pragma once
#include "model.hpp"
#include "wave3d/core/compact_cpml.hpp"
#include <algorithm>
#include <numeric>
#include <sstream>
#include <iomanip>

namespace workbench {
struct PlanningDevice {
    std::string id,name,pci,error;
    int ordinal=-1;
    std::uint64_t total=0,available=0;
    double weight=1;
    bool measured=false,gl_compatible=false;
    std::vector<std::string> peer_ids;
};
std::vector<PlanningDevice> query_planning_devices();
struct IndexBox {
    std::array<std::size_t,3> begin{},end{};
    std::size_t cells()const {std::size_t n=1;for(int a=0;a<3;++a)n=wave3d::detail::checked_size_product(n,end[a]-begin[a],"Partition size overflow");return n;}
};
struct GpuPartition {
    PlanningDevice device;
    IndexBox owned,storage;
    std::vector<IndexBox> receive_halo;
    int previous=-1,next=-1;
    std::uint64_t bytes=0,budget=0,cpml_cells=0;
};
struct PartitionPlan {
    std::uint32_t version=1;
    std::string identity,error;
    wave3d::Grid3D grid;
    IndexBox allocated,solve,physical;
    int axis=2;
    bool manual=false;
    std::vector<GpuPartition> parts;
    bool valid()const{return error.empty()&&!parts.empty();}
};
inline std::string partition_identity(const Config& c,const std::string& model_identity,int precision){
    const auto g=grid(c);std::ostringstream s;s<<model_identity<<':'<<precision<<':'<<std::setprecision(17)<<g.nx<<','<<g.ny<<','<<g.nz<<','<<g.dx_m<<','<<g.dy_m<<','<<g.dz_m<<','<<g.halo<<','<<c.pml<<','<<c.free_top<<','<<c.spatial_order<<','<<c.rx<<','<<c.ry<<','<<c.steps<<','<<c.source_kind<<','<<c.automatic_dt<<','<<c.dt_ms<<','<<c.solver.duration_enabled<<','<<c.solver.duration_s<<','<<c.solver.cfl_safety;return s.str();
}
inline std::size_t overlap(std::size_t a,std::size_t b,std::size_t c,std::size_t d){return std::min(b,d)>std::max(a,c)?std::min(b,d)-std::max(a,c):0;}
inline std::uint64_t partition_bytes(GpuPartition& p,const wave3d::Grid3D& g,const Config& c){
    // Mirrors current persistent storage (8 coefficient arrays, 9 fields,
    // compact CPML union, profiles, native record ring, source stencils).
    // Future communication is conservatively budgeted as double-buffered 9C
    // send+receive faces. This is a planning estimate, not a backend contract.
    auto bytes=std::uint64_t(p.storage.cells())*17*4;
    for(int axis=0;axis<3;++axis){const auto l=wave3d::make_cpml_slab_layout(g,axis,axis!=2||!c.free_top,true);
        const auto thickness=overlap(p.storage.begin[axis],p.storage.end[axis],l.lower_begin,l.lower_begin+l.lower_count)+overlap(p.storage.begin[axis],p.storage.end[axis],l.upper_begin,l.upper_end);
        std::uint64_t cells=thickness;for(int a=0;a<3;++a)if(a!=axis)cells*=p.storage.end[a]-p.storage.begin[a];p.cpml_cells+=cells;bytes+=cells*6*4;
        bytes+=(p.storage.end[axis]-p.storage.begin[axis])*6*4;}
    for(const auto& face:p.receive_halo)bytes+=face.cells()*9*4*4;
    const auto receivers=std::uint64_t(c.rx)*c.ry;
    bytes+=receivers*(24*(sizeof(std::size_t)+sizeof(double))+std::min(c.steps,256)*12);
    bytes+=c.source_kind==1?(p.storage.end[0]-p.storage.begin[0])*(p.storage.end[1]-p.storage.begin[1])*4:48*(sizeof(std::size_t)+sizeof(double));return bytes;
}
inline PartitionPlan make_partition_plan(const Config& c,const std::vector<PlanningDevice>& devices,const PartitionRequest& request,const std::string& identity){
    if(request.axis==-1&&!request.manual){
        // Geometric candidates only. No cross-device throughput/latency model
        // exists, so this objective is deliberately NOT a predicted step time.
        PartitionPlan best;double score=std::numeric_limits<double>::infinity();
        for(int axis=0;axis<3;++axis){auto candidate=request;candidate.axis=axis;auto p=make_partition_plan(c,devices,candidate,identity);if(!p.valid()){if(!best.valid()&&best.error.empty())best=p;continue;}
            double work=0,halo=0;for(const auto& part:p.parts){work=std::max(work,double(part.owned.cells())/part.device.weight);for(const auto& face:part.receive_halo)halo+=face.cells();}
            const auto cost=work+halo;if(cost<score){score=cost;best=std::move(p);}}
        return best;
    }
    PartitionPlan out;out.identity=identity;out.manual=request.manual;
    try{
        if(c.rx<1||c.ry<1||std::int64_t(c.rx)*c.ry>4096||c.steps<1||c.steps>1000000)throw std::invalid_argument(u8"接收器数量或推进步数无效");
        out.grid=grid(c);const auto& g=out.grid;
        out.allocated.end={g.allocated_nx(),g.allocated_ny(),g.allocated_nz()};
        out.solve.begin={g.halo,g.halo,g.halo};for(int a=0;a<3;++a)out.solve.end[a]=out.allocated.end[a]-g.halo;
        out.physical.begin={g.physical_origin_x(),g.physical_origin_y(),g.physical_origin_z()};out.physical.end={out.physical.begin[0]+g.nx,out.physical.begin[1]+g.ny,out.physical.begin[2]+g.nz};
        if(request.devices.empty())throw std::invalid_argument(u8"请选择设备");
        std::vector<PlanningDevice> selected;for(const auto& id:request.devices){const auto i=std::find_if(devices.begin(),devices.end(),[&](const auto& d){return d.id==id;});
            if(i==devices.end())throw std::invalid_argument(u8"设备缺失，请重新配置");if(!i->error.empty())throw std::invalid_argument(i->error);if(!(i->weight>0)||!std::isfinite(i->weight))throw std::invalid_argument(u8"设备权重无效");
            if(std::any_of(selected.begin(),selected.end(),[&](const auto& d){return d.id==id;}))throw std::invalid_argument(u8"设备重复");selected.push_back(*i);}
        if(request.axis< -1||request.axis>2)throw std::invalid_argument(u8"分解轴无效");
        out.axis=request.axis;
        if(out.axis<0){double best=std::numeric_limits<double>::infinity();for(int a=0;a<3;++a){const auto n=out.solve.end[a]-out.solve.begin[a];if(n<selected.size()*g.radius())continue;
                double face=1;for(int b=0;b<3;++b)if(a!=b)face*=out.solve.end[b]-out.solve.begin[b];if(face<best){best=face;out.axis=a;}}
            if(out.axis<0)throw std::invalid_argument(u8"各方向均无法容纳最小条带");}
        const int axis=out.axis;const auto lo=out.solve.begin[axis],hi=out.solve.end[axis],minimum=g.radius();
        if(hi-lo<selected.size()*minimum)throw std::invalid_argument(u8"子域太薄：每段至少一个差分半径");
        std::vector<std::size_t> cuts{lo};
        if(request.manual){if(request.identity!=identity)throw std::invalid_argument(u8"模型或格式已变化，请重新划分");if(request.cuts.size()+1!=selected.size())throw std::invalid_argument(u8"切分面数量与设备不符");for(auto x:request.cuts){if(x>hi)throw std::invalid_argument(u8"切分索引越界");cuts.push_back(std::size_t(x));}}
        else{const double total=std::accumulate(selected.begin(),selected.end(),0.,[](double sum,const auto& d){return sum+d.weight;});if(!std::isfinite(total)||total<=0)throw std::invalid_argument(u8"设备权重总和无效");double sum=0;
            for(std::size_t i=0;i+1<selected.size();++i){sum+=selected[i].weight;auto cut=lo+std::size_t(std::round((hi-lo)*sum/total));cut=std::clamp(cut,cuts.back()+minimum,hi-(selected.size()-i-1)*minimum);cuts.push_back(cut);}}
        cuts.push_back(hi);
        for(std::size_t i=0;i<selected.size();++i){if(cuts[i+1]<cuts[i]||cuts[i+1]-cuts[i]<minimum)throw std::invalid_argument(u8"切分面必须递增，子域不可小于差分半径");
            GpuPartition p;p.device=selected[i];p.owned=out.solve;p.owned.begin[axis]=cuts[i];p.owned.end[axis]=cuts[i+1];p.storage=out.allocated;
            p.storage.begin[axis]=i?cuts[i]-g.radius():0;p.storage.end[axis]=i+1<selected.size()?cuts[i+1]+g.radius():out.allocated.end[axis];
            p.previous=i?int(i)-1:-1;p.next=i+1<selected.size()?int(i)+1:-1;
            // Match the experimental Z-slab exchange's full transverse planes,
            // including exterior ghost fringes; these copies are not ownership.
            if(i){auto face=p.storage;face.begin[axis]=cuts[i]-g.radius();face.end[axis]=cuts[i];p.receive_halo.push_back(face);}
            if(i+1<selected.size()){auto face=p.storage;face.begin[axis]=cuts[i+1];face.end[axis]=cuts[i+1]+g.radius();p.receive_halo.push_back(face);}
            p.bytes=partition_bytes(p,g,c);constexpr auto reserve=512ull*1024*1024;p.budget=p.device.available>reserve?p.device.available-reserve:0;
            out.parts.push_back(p);if(p.bytes>p.budget)out.error="GPU "+std::to_string(p.device.ordinal)+u8" 预计显存超限（预留 512 MiB）";}
    }catch(const std::exception& e){out.error=e.what();}return out;
}
inline PartitionRequest request_from_plan(const PartitionPlan& plan){PartitionRequest request;request.axis=plan.axis;request.identity=plan.identity;request.manual=plan.manual;for(std::size_t i=0;i<plan.parts.size();++i){request.devices.push_back(plan.parts[i].device.id);if(i+1<plan.parts.size())request.cuts.push_back(plan.parts[i].owned.end[plan.axis]);}return request;}
}
