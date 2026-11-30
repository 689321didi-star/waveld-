#pragma once
#include "model.hpp"
#include "wave3d/model/elastic_coefficients.hpp"
#include <array>
#include <cmath>
#include <string>

namespace workbench {
inline constexpr const char* configuration_preset_names[]{
    "Uniform test","Two-layer test","Sphere test","Three-layer test","Dipping-interface test",
    "Low-velocity interbed test","Fault test","Depth-gradient test","Salt-dome test","Reference-scale test (500 receivers)"};
inline Config configuration_preset(int selected){
    if(selected<0||selected>=10)throw std::invalid_argument("Unknown configuration preset");
    Config c;c.preset=selected==9?1:selected;
    // V2 procedural examples supply material values. Wave3D keeps its own
    // analytic geometry, source, twelve-order solver, clock and CPML rules.
    c.material={3000,1700,2200};c.layer={4200,2400,2500};c.radius=.187f;
    if(selected==5){c.material={4200,2400,2500};c.layer={2400,1200,2100};c.radius=.15f;}
    if(selected==8){c.layer={4500,2600,2200};c.radius=.22f;}
    if(selected==9)apply_scale_preset(c,true);
    return c;
}
// Cheap form completeness checks only. Authoritative full-volume stability,
// stencils, output budgets and device allocation checks stay in prepare_session
// and must all succeed before the application can advertise READY.
inline std::string configuration_input_error(const Config& c,bool imported){
    try{
        const auto check=[](bool value,const char* message){if(!value)throw std::invalid_argument(message);};
        const auto g=grid(c);(void)shot_count(c);
        check(c.steps>0&&c.steps<=1000000&&c.batch>=1&&c.batch<=256,"Steps must be 1..1000000; batch 1..256");
        check(std::isfinite(c.frequency)&&c.frequency>0&&std::isfinite(c.delay)&&c.delay>=0,"Invalid source wavelet");
        check(c.automatic_dt||(std::isfinite(c.dt_ms)&&c.dt_ms>0),"Time step must be finite and positive");
        if(c.source_kind==0)validate_source_mechanism(c);
        check(c.source_kind==0||c.source_kind==1,"Unknown physical source type");
        if(c.source_kind==1){check(c.free_top&&c.source[2]==0,"Surface traction requires a free top and explicit source Z=0");
            check(std::isfinite(c.surface_pressure_pa)&&std::isfinite(c.surface_width_x_m)&&std::isfinite(c.surface_width_y_m)&&c.surface_width_x_m>0&&c.surface_width_y_m>0,"Surface traction requires finite Pa and positive contact widths");
            const double last_x=c.source[0]+(c.shots-1)*c.shot_dx,last_y=c.source[1]+(c.shot_rows-1)*c.shot_dy;
            check(std::min(c.source[0],last_x)>=c.surface_width_x_m*.5&&std::max(c.source[0],last_x)+c.surface_width_x_m*.5<=(g.nx-1)*double(c.spacing)&&
                std::min(c.source[1],last_y)>=c.surface_width_y_m*.5&&std::max(c.source[1],last_y)+c.surface_width_y_m*.5<=(g.ny-1)*double(c.spacing),"Entire surface contact must stay inside the physical surface for every shot");
        }else check(!c.free_top||c.source[2]>=2.*c.spacing,"Moment source under a free top requires depth >= 2 cells; use surface traction for Z=0");
        if(!imported)validate_model_definition(c);
        check(c.rx>0&&c.ry>0&&std::int64_t(c.rx)*c.ry<=4096,"Receiver count must be 1..4096");
        for(double value:c.receiver_spacing)check(std::isfinite(value)&&value>0,"Receiver spacing must be positive");
        double last_receiver[]{c.receiver_origin[0]+(c.rx-1)*c.receiver_spacing[0],c.receiver_origin[1]+(c.ry-1)*c.receiver_spacing[1],c.receiver_origin[2]};
        if(c.receiver_line_end){check(c.ry==1,"Explicit receiver line needs one row");
            if(c.rx>1){last_receiver[0]=(*c.receiver_line_end)[0];last_receiver[1]=(*c.receiver_line_end)[1];
                check(std::isfinite(std::hypot(last_receiver[0]-c.receiver_origin[0],last_receiver[1]-c.receiver_origin[1]))&&
                    (last_receiver[0]!=c.receiver_origin[0]||last_receiver[1]!=c.receiver_origin[1]),"Receiver line endpoints must be distinct");}}
        const double last_source[]{c.source[0]+(c.shots-1)*c.shot_dx,c.source[1]+(c.shot_rows-1)*c.shot_dy,c.source[2]};
        const std::size_t extent[]{g.nx,g.ny,g.nz};
        for(int axis=0;axis<3;++axis){const double limit=(extent[axis]-1)*double(c.spacing);
            for(double value:{c.source[axis],last_source[axis],c.receiver_origin[axis],last_receiver[axis]})
                check(std::isfinite(value)&&value>=0&&value<=limit,"Source or receiver is outside the physical model");}
        for(int axis=0;axis<2;++axis)check(std::isfinite(c.world_origin[axis])&&std::isfinite(c.cmp_bin[axis])&&c.cmp_bin[axis]>0,"World XY origin and positive CMP widths must be finite");
        check(c.sequence_output>=0&&c.sequence_output<=3,"Choose a valid per-shot export format");
        // A nominal positive clock checks mode/stride/interval completeness;
        // the actual automatic dt and covered output target are checked later.
        (void)OutputSamplingClock(.001,c.output_sampling);
        return {};
    }catch(const std::exception& error){return error.what();}
}
}
