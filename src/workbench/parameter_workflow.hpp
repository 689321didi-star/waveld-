#pragma once
#include "configuration_presets.hpp"
#include "wave3d/numerics/elastic_validation.hpp"
#include <tuple>

namespace workbench {
// Survey coordinates are edited as grid indices, even when another staged
// model uses a different spacing. Apply them against the active model only.
inline Config survey_configuration(const Config& active,const Config& draft){
    if(!std::isfinite(draft.spacing)||draft.spacing<=0||!std::isfinite(active.spacing)||active.spacing<=0)
        throw std::invalid_argument("Spacing must be finite and positive");
    Config result=active;const double factor=double(active.spacing)/draft.spacing;
    for(int a=0;a<3;++a){result.source[a]=draft.source[a]*factor;result.receiver_origin[a]=draft.receiver_origin[a]*factor;}
    for(int a=0;a<2;++a){result.receiver_spacing[a]=draft.receiver_spacing[a]*factor;result.world_origin[a]=draft.world_origin[a];result.cmp_bin[a]=draft.cmp_bin[a];}
    result.rx=draft.rx;result.ry=draft.ry;result.shots=draft.shots;result.shot_rows=draft.shot_rows;result.record_output=draft.record_output;result.solver=draft.solver;
    result.receiver_line_end=draft.receiver_line_end;
    if(result.receiver_line_end)for(auto& value:*result.receiver_line_end)value*=factor;
    result.shot_dx=draft.shot_dx*factor;result.shot_dy=draft.shot_dy*factor;result.sequence_output=draft.sequence_output;
    result.moment=draft.moment;result.frequency=draft.frequency;result.delay=draft.delay;result.mechanism=draft.mechanism;
    result.spatial_order=draft.spatial_order;result.source_kind=draft.source_kind;result.surface_pressure_pa=draft.surface_pressure_pa;result.surface_width_x_m=draft.surface_width_x_m*factor;result.surface_width_y_m=draft.surface_width_y_m*factor;
    result.strike=draft.strike;result.source_dip=draft.source_dip;result.rake=draft.rake;
    result.tensile_angle_deg=draft.tensile_angle_deg;
    result.source_origin_time_s=draft.source_origin_time_s;
    result.source_moment_nm=draft.source_moment_nm;
    return result;
}
inline bool same_configuration(const Config& a,const Config& b){
    if(a.tensile_angle_deg!=b.tensile_angle_deg||a.source_origin_time_s!=b.source_origin_time_s||
        a.source_moment_nm!=b.source_moment_nm)return false;
    const auto material_equal=[](const auto& x,const auto& y){return x.vp_m_s==y.vp_m_s&&x.vs_m_s==y.vs_m_s&&x.density_kg_m3==y.density_kg_m3;};
#define CONFIG_COMPARISON(c) std::tie(c.grid_limits,c.nx,c.ny,c.nz,c.pml,c.steps,c.batch,c.spacing,c.dt_ms,c.free_top,c.automatic_dt,c.preset,c.interface_depth,c.radius,c.dip,c.custom_model,c.spatial_order,c.source_kind,c.surface_pressure_pa,c.surface_width_x_m,c.surface_width_y_m,c.moment,c.frequency,c.delay,c.mechanism,c.strike,c.source_dip,c.rake,c.rx,c.ry,c.shots,c.shot_dx,c.shot_rows,c.shot_dy,c.sequence_output,c.output_sampling.mode,c.output_sampling.stride,c.output_sampling.interval_s,c.output_sampling.target_samples)
    if(CONFIG_COMPARISON(a)!=CONFIG_COMPARISON(b)||a.receiver_line_end!=b.receiver_line_end||a.record_output!=b.record_output||a.solver!=b.solver||!material_equal(a.material,b.material)||!material_equal(a.layer,b.layer))return false;
#undef CONFIG_COMPARISON
    for(int i=0;i<3;++i)if(a.source[i]!=b.source[i]||a.receiver_origin[i]!=b.receiver_origin[i])return false;
    for(int i=0;i<2;++i)if(a.receiver_spacing[i]!=b.receiver_spacing[i]||a.world_origin[i]!=b.world_origin[i]||a.cmp_bin[i]!=b.cmp_bin[i])return false;
    if(a.regions.size()!=b.regions.size())return false;
    for(std::size_t i=0;i<a.regions.size();++i){const auto& x=a.regions[i];const auto& y=b.regions[i];
        if(std::tie(x.name,x.shape,x.enabled,x.gradient,x.lower,x.upper,x.tilt,x.rotation_deg)!=std::tie(y.name,y.shape,y.enabled,y.gradient,y.lower,y.upper,y.tilt,y.rotation_deg)||
            !material_equal(x.top,y.top)||!material_equal(x.bottom,y.bottom))return false;}
    return true;
}
inline void centre_source_xy(Config& c){
    if(c.nx<12||c.ny<12||!std::isfinite(c.spacing)||c.spacing<=0)
        throw std::invalid_argument("Grid >=12 per axis and positive spacing required");
    c.source[0]=(c.nx-1)*double(c.spacing)*.5;c.source[1]=(c.ny-1)*double(c.spacing)*.5;
}
inline int receiver_layout(const Config& c){return c.rx==1&&c.ry>1?1:c.ry==1?0:2;}
inline void choose_receiver_layout(Config& c,int mode){
    if(mode<0||mode>2)throw std::invalid_argument("Unknown receiver geometry");
    c.receiver_line_end.reset();
    if(mode==0){c.rx=std::max(1,c.rx==1?c.ry:c.rx);c.ry=1;}
    else if(mode==1){c.ry=std::max(1,c.ry==1?c.rx:c.ry);c.rx=1;}
    else{c.rx=std::max(2,c.rx);c.ry=std::max(2,c.ry);}
}
inline int receiver_axis_capacity(const Config& c,int axis){
    const int count=axis?c.ny:c.nx;
    const double start=c.receiver_origin[axis],step=c.receiver_spacing[axis],end=(double(count)-1)*c.spacing;
    if(count<12||!std::isfinite(c.spacing)||c.spacing<=0||!std::isfinite(start)||start<0||start>end||!std::isfinite(step)||step<=0)
        throw std::invalid_argument("Correct receiver start and positive spacing before fitting counts");
    const double ratio=(end-start)/step;
    int capacity=ratio>=4095?4096:std::max(1,int(std::floor(ratio))+1);
    while(capacity>1&&start+(capacity-1)*step>end)--capacity;
    return capacity;
}
inline void fit_receiver_counts(Config& c){
    const double depth=c.receiver_origin[2],maximum=(double(c.nz)-1)*c.spacing;
    if(c.nz<12||!std::isfinite(depth)||depth<0||depth>maximum)
        throw std::invalid_argument("Correct receiver depth before fitting counts");
    Config next=c;next.rx=std::clamp(c.rx,1,receiver_axis_capacity(c,0));next.ry=std::clamp(c.ry,1,receiver_axis_capacity(c,1));
    if(std::int64_t(next.rx)*next.ry>4096)next.ry=std::max(1,4096/next.rx);
    c=next;
}
inline void distribute_receivers(Config& c){
    if(c.nx<12||c.ny<12||c.nz<12||!std::isfinite(c.spacing)||c.spacing<=0||c.rx<1||c.ry<1||std::int64_t(c.rx)*c.ry>4096)
        throw std::invalid_argument("Valid grid and 1..4096 receivers required");
    Config next=c;
    for(int axis=0;axis<2;++axis){const int count=axis?c.ry:c.rx,nodes=axis?c.ny:c.nx;
        if(count>1){next.receiver_origin[axis]=c.spacing;next.receiver_spacing[axis]=(nodes-3)*double(c.spacing)/(count-1);}}
    // Fitting validates retained inactive coordinates and depth; count changes
    // are not committed by this action, which only distributes chosen traces.
    auto checked=next;fit_receiver_counts(checked);
    c=next;
}
struct ParameterTiming {
    double cfl=0,dt=0,duration=0;
    std::size_t raw_steps=0,output_samples=0;
};
inline ParameterTiming parameter_timing(const Config& c,double max_vp){
    if(c.steps<1||c.steps>1000000||!std::isfinite(c.frequency)||c.frequency<=0)
        throw std::invalid_argument("Complete run steps and source frequency first");
    ParameterTiming result;result.cfl=wave3d::elastic_cfl_dt_limit_s(grid(c),max_vp,.85);
    result.dt=resolved_time_step(c,max_vp);
    if(!std::isfinite(result.dt)||result.dt<=0)throw std::invalid_argument("Time step must be finite and positive");
    const OutputSamplingClock clock(result.dt,c.output_sampling);
    result.raw_steps=c.output_sampling.target_samples?clock.required_raw_samples(c.output_sampling.target_samples):resolved_step_count(c,result.dt);
    result.output_samples=clock.output_samples(result.raw_steps);result.duration=result.raw_steps*result.dt;
    return result;
}
// Cheap UI clock feedback only; writers remain the authoritative validation.
inline std::string record_export_clock_error(const Record& record,int format){
    try{
        if(format<0||format>3)throw std::invalid_argument("Unknown record format");
        if(!record.samples)throw std::invalid_argument("No recorded samples available");
        double interval=record.dt,first=record_first_time(record);auto samples=record.samples;
        if(format%2){
            if(first!=record.dt)throw std::invalid_argument("Resampling requires the original first sample at dt");
            const OutputSamplingClock clock(record.dt,record.output_sampling);
            interval=clock.interval_s();samples=clock.output_samples(record.samples);
            if(!samples)throw std::invalid_argument("No covered output samples available");
        }
        if(format>=2){
            const auto micros=interval*1e6,rounded=std::round(micros);
            if(!std::isfinite(interval)||interval<=0||rounded<1||rounded>65535||
                std::abs(micros-rounded)>8*std::numeric_limits<double>::epsilon()*std::max(1.,std::abs(micros)))
                throw std::invalid_argument("SEG-Y needs an exact integer microsecond interval; choose W3DR or separate resampling");
            if(samples>32767)throw std::invalid_argument("SEG-Y supports at most 32767 samples per trace; choose W3DR");
            int factor=10000;while(factor>1&&std::abs(first*1000*factor)>32767)factor/=10;
            const auto delay=std::round(first*1000*factor);
            if(!std::isfinite(first)||std::abs(delay)>32767||std::abs(delay/(1000.*factor)-first)>8*std::numeric_limits<double>::epsilon()*std::abs(first))
                throw std::invalid_argument("SEG-Y cannot represent this first-sample time exactly; choose W3DR");
        }
        return {};
    }catch(const std::exception& e){return e.what();}
}
}
