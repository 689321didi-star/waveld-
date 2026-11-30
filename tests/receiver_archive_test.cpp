#include "wave3d/cuda/elastic_propagator.hpp"
#include "wave3d/cuda/cuda_error.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <vector>

namespace {
void require(bool condition,const char* message){if(!condition)throw std::runtime_error(message);}
template<class F>void rejects(F operation,const char* message){
    bool rejected=false;try{operation();}catch(const std::exception&){rejected=true;}
    require(rejected,message);
}
using Components=std::array<std::vector<float>,3>;
std::array<std::vector<float>*,9> fields(wave3d::ElasticWavefield& value){
    return {&value.vx_m_s,&value.vy_m_s,&value.vz_m_s,&value.sxx_pa,&value.syy_pa,&value.szz_pa,
        &value.sxy_pa,&value.sxz_pa,&value.syz_pa};
}
wave3d::PreparedReceiverSet make_receivers(const wave3d::Grid3D& grid,std::size_t count){
    std::vector<wave3d::PhysicalPoint3D> positions;positions.reserve(count);
    for(std::size_t i=0;i<count;++i){
        const double x=.25+.5*double(i%16),y=.25+.5*double((i/16)%12),z=.25+.5*double(i/(16*12));
        positions.push_back({x*grid.dx_m,y*grid.dy_m,z*grid.dz_m});
    }
    return wave3d::prepare_receiver_stencils(grid,wave3d::prepare_receiver_set(grid,positions));
}
struct Fixture {
    const wave3d::Grid3D grid{9,7,11,8,16,32,2,{},{},{}};
    const std::size_t receiver_count;
    wave3d::ElasticWavefield host{grid},restored{grid};
    Components base;
    wave3d::PreparedReceiverSet prepared;
    wave3d::cuda::DeviceElasticWavefield device{grid};
    wave3d::cuda::DeviceReceiverSet receivers;
    explicit Fixture(std::size_t count):receiver_count(count),prepared(make_receivers(grid,count)),receivers(prepared){
        for(auto& component:base)component.resize(grid.allocated_cell_count());
        for(std::size_t z=0;z<grid.allocated_nz();++z)for(std::size_t y=0;y<grid.allocated_ny();++y)for(std::size_t x=0;x<grid.allocated_nx();++x){
            const auto i=grid.linear_index(x,y,z);
            base[0][i]=float(1+3*x+5*y+7*z)*.125f;
            base[1][i]=-float(3+11*x+13*y+17*z)*.25f;
            base[2][i]=float(5+19*x+23*y+29*z)*.5f;
        }
        // Quarter-grid receivers and binary spacings make all stencil weights
        // exact multiples of 1/64. The small encoded fields are also exactly
        // representable, so CPU/GPU interpolation must agree at the bit level.
        for(const auto& receiver:prepared.receivers)for(const auto* stencil:{&receiver.vx,&receiver.vy,&receiver.vz})
            for(const auto& node:stencil->nodes)require(node.weight*64==std::floor(node.weight*64),"Archive fixture has a non-dyadic interpolation weight");
    }
    void upload_step(std::size_t step){
        const float time_code=8.f*float(step);
        for(std::size_t i=0;i<base[0].size();++i){
            host.vx_m_s[i]=base[0][i]+time_code;host.vy_m_s[i]=base[1][i]-time_code;host.vz_m_s[i]=base[2][i]+time_code;
        }
        device.upload(host);
    }
    void expected_step(Components& expected,std::size_t samples,std::size_t step)const{
        const std::array<const std::vector<float>*,3> input{&host.vx_m_s,&host.vy_m_s,&host.vz_m_s};
        for(std::size_t receiver=0;receiver<receiver_count;++receiver){
            const auto& p=prepared.receivers[receiver];const std::array<const wave3d::TrilinearStencil*,3> stencils{&p.vx,&p.vy,&p.vz};
            for(std::size_t component=0;component<3;++component){
                double value=0;
                for(const auto& node:stencils[component]->nodes)value+=node.weight*double((*input[component])[node.linear_index]);
                const float sample=float(value);require(std::isfinite(sample),"Archive fixture generated a non-finite expected sample");
                expected[component][receiver*samples+step]=sample;
            }
        }
    }
    void unchanged(){
        device.download(restored);const auto original=fields(host),actual=fields(restored);
        for(std::size_t i=0;i<original.size();++i)
            require(std::memcmp(original[i]->data(),actual[i]->data(),original[i]->size()*sizeof(float))==0,"Receiver archival changed the sampled numerical fields");
    }
};
void check_range(const wave3d::cuda::DeviceReceiverTraces& traces,const Components& expected,
                 std::size_t first,std::size_t end){
    if(first==end)return;
    require(first<end&&end<=traces.sample_count(),"Archive test range is invalid");
    for(std::size_t component=0;component<3;++component){
        const auto& actual=traces.host_component(component);
        require(actual.size()==expected[component].size(),"Receiver archive storage stride changed");
        for(std::size_t receiver=0;receiver<traces.receiver_count();++receiver){
            const auto offset=receiver*traces.sample_count()+first;
            require(std::memcmp(actual.data()+offset,expected[component].data()+offset,(end-first)*sizeof(float))==0,
                "Archived receiver samples differ from the independent CPU interpolation");
        }
    }
}
void same_components(const Components& actual,const Components& expected){
    for(std::size_t component=0;component<3;++component)
        require(actual[component].size()==expected[component].size()&&
            std::memcmp(actual[component].data(),expected[component].data(),expected[component].size()*sizeof(float))==0,
            "Completed receiver samples changed their float bits");
}
void run_case(Fixture& fixture,std::size_t capacity,std::size_t samples,std::size_t preview_every,bool full_prefix){
    constexpr double dt=.0005;
    wave3d::cuda::DeviceReceiverTraces traces(fixture.receiver_count,samples,dt,capacity);
    Components expected,downloaded;
    for(std::size_t component=0;component<3;++component){
        expected[component].resize(fixture.receiver_count*samples);downloaded[component].resize(expected[component].size());
    }
    require(traces.capacity_steps()==std::min(capacity,samples)&&traces.dt_s()==dt,"Archive capacity or native time step changed");
    require(traces.archived_steps()==0&&traces.copied_receiver_values()==0,"New receiver archive is not empty");
    rejects([&]{traces.download(downloaded[0],downloaded[1],downloaded[2]);},"Incomplete receiver history was downloadable");
    std::size_t previous=0;
    for(std::size_t step=0;step<samples;++step){
        fixture.upload_step(step);fixture.expected_step(expected,samples,step);
        wave3d::cuda::sample_receivers_after_velocity_step(fixture.device,fixture.receivers,traces,step);
        const auto end=step+1;
        if(preview_every&&end%preview_every==0)traces.refresh_preview();
        const auto published=traces.archived_steps();
        const auto block_prefix=(end/traces.capacity_steps())*traces.capacity_steps();
        const auto preview_prefix=preview_every?(end/preview_every)*preview_every:0;
        const auto expected_prefix=end==samples?samples:std::max(block_prefix,preview_prefix);
        require(published==expected_prefix&&published>=previous,"Receiver prefix was published early, late or out of sequence");
        require(traces.copied_receiver_values()==3*fixture.receiver_count*published,"Receiver archive downloaded an already-published prefix");
        // Small cases recheck the complete retained prefix after every sample.
        // The 500-receiver case checks new tails and the complete final result.
        check_range(traces,expected,full_prefix?0:previous,published);previous=published;
        if(preview_every&&end%preview_every==0){
            const auto before=traces.copied_receiver_values();traces.refresh_preview();
            require(traces.copied_receiver_values()==before,"Unchanged receiver preview repeated a transfer");
        }
    }
    require(traces.archived_steps()==samples&&traces.copied_receiver_values()==3*fixture.receiver_count*samples,
        "Completed receiver archive did not copy each original sample exactly once");
    check_range(traces,expected,0,samples);traces.download(downloaded[0],downloaded[1],downloaded[2]);same_components(downloaded,expected);
    const auto before=traces.copied_receiver_values();traces.refresh_preview();traces.refresh_preview();
    require(traces.copied_receiver_values()==before,"Completed receiver preview repeated a transfer");
    auto transferred=traces.take_history();same_components(transferred,expected);
    rejects([&]{(void)traces.host_component(0);},"Moved receiver history remained accessible");
    rejects([&]{traces.download(downloaded[0],downloaded[1],downloaded[2]);},"Moved receiver history remained downloadable");
    fixture.unchanged();
    std::printf("Receiver archive capacity=%zu samples=%zu receivers=%zu preview_every=%zu copied_values=%zu copied_steps=%zu: bit-identical\n",
        capacity,samples,fixture.receiver_count,preview_every,before,before/(3*fixture.receiver_count));
}
void reject_sample(Fixture& fixture,wave3d::cuda::DeviceReceiverTraces& traces,std::size_t step){
    const auto cursor=traces.archived_steps(),copied=traces.copied_receiver_values();
    Components before,after;
    for(std::size_t component=0;component<3;++component)before[component]=traces.host_component(component);
    bool rejected=false;
    try{wave3d::cuda::sample_receivers_after_velocity_step(fixture.device,fixture.receivers,traces,step);}
    catch(const std::logic_error& error){
        require(std::strcmp(error.what(),"Receiver samples must be sequential")==0,"Invalid sample failed through an unexpected guard");
        rejected=true;
    }
    require(rejected,"Skipped or duplicate receiver sample was accepted");
    require(traces.archived_steps()==cursor&&traces.copied_receiver_values()==copied,"Rejected sample changed the archive cursor or transfer counter");
    for(std::size_t component=0;component<3;++component)after[component]=traces.host_component(component);
    same_components(after,before);fixture.unchanged();
}
void sequence_guards(Fixture& fixture){
    constexpr std::size_t samples=17;
    wave3d::cuda::DeviceReceiverTraces traces(fixture.receiver_count,samples,.0005,8);
    Components expected,downloaded;
    for(std::size_t component=0;component<3;++component){
        expected[component].resize(fixture.receiver_count*samples);downloaded[component].resize(expected[component].size());
    }
    fixture.upload_step(0);reject_sample(fixture,traces,1);
    for(std::size_t step=0;step<samples;++step){
        fixture.upload_step(step);fixture.expected_step(expected,samples,step);
        wave3d::cuda::sample_receivers_after_velocity_step(fixture.device,fixture.receivers,traces,step);traces.refresh_preview();
        check_range(traces,expected,0,step+1);
        require(traces.copied_receiver_values()==3*fixture.receiver_count*(step+1),"Legal samples after a rejection repeated or skipped an archive transfer");
        if(step==0||step==7){reject_sample(fixture,traces,step);reject_sample(fixture,traces,step+2);}
    }
    traces.download(downloaded[0],downloaded[1],downloaded[2]);same_components(downloaded,expected);fixture.unchanged();
    std::printf("Receiver sample guards passed: five skip/duplicate rejections preserve history, archive cursor, transfer counter and nine fields; later legal sampling remains bit-identical\n");
}
} // namespace

int main(){
    try{
        int devices=0;wave3d::cuda::check(cudaGetDeviceCount(&devices),"receiver archive CUDA devices");
        require(devices>0,"Receiver archive validation requires a CUDA device");wave3d::cuda::check(cudaSetDevice(0),"receiver archive select CUDA device");
        Fixture small(3);std::size_t cases=0;
        for(const std::size_t capacity:{std::size_t(8),std::size_t(256)})
            for(const std::size_t samples:{std::size_t(1),capacity,capacity+1,2*capacity+(capacity==8?3:9)})
                for(const std::size_t cadence:{std::size_t(0),std::size_t(1),std::size_t(3),std::size_t(8),std::size_t(41)}){
                    run_case(small,capacity,samples,cadence,true);++cases;
                }
        sequence_guards(small);
        Fixture reference_scale(500);run_case(reference_scale,256,2000,1,false);++cases;
        wave3d::cuda::synchronize();
        std::printf("Receiver archive passed: %zu cases; 500 receivers x 2000 steps copies 3000000 values / 12000000 bytes, 2000 columns instead of the prior 3992; native samples and nine fields unchanged\n",cases);
        return 0;
    }catch(const std::exception& error){std::fprintf(stderr,"Receiver archive: %s\n",error.what());return 1;}
}
