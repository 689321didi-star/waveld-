#pragma once
#include "wave3d/acquisition/source.hpp"
#include "wave3d/boundary/free_surface.hpp"
#include <algorithm>
#include <vector>

namespace wave3d {
// Prescribed vertical traction on z=0 (END coordinates). Positive traction is
// downward: outward normal is -ez, hence sigma_zz=-traction_z. This is not a
// vehicle/contact coupling model. Ricker is a dimensionless time shape here.
struct SurfaceTraction {
    PhysicalPoint3D centre_m{};
    double width_x_m=0,width_y_m=0;
    double peak_traction_z_pa=0;
    double frequency_hz=20,delay_s=.06;
};
struct PreparedSurfaceTraction {
    Grid3D grid{};
    SurfaceTraction specification{};
    std::vector<float> peak_traction_z_pa;
    std::vector<double> nodal_area_m2;
    double contact_area_m2=0,integrated_force_z_n=0;
};
inline double surface_pulse_value(const SurfaceTraction& s,double time_s){
    // Reuse the existing waveform evaluation without reinterpreting a moment
    // amplitude as a force. The unit-amplitude value is dimensionless.
    return ricker_value({s.frequency_hz,s.delay_s,1.0},time_s);
}
inline PreparedSurfaceTraction prepare_surface_traction(const Grid3D& g,const SurfaceTraction& s){
    (void)prepare_traction_free_surface(g);require_point_in_physical_domain(g,s.centre_m);
    const auto maximum=physical_domain_max(g);
    if(s.centre_m.z_m!=0||!std::isfinite(s.width_x_m)||!std::isfinite(s.width_y_m)||s.width_x_m<=0||s.width_y_m<=0||!std::isfinite(s.peak_traction_z_pa))
        throw std::invalid_argument("Surface traction requires Z=0, positive finite contact widths and finite pressure in Pa");
    (void)surface_pulse_value(s,0);
    const double x0=s.centre_m.x_m-.5*s.width_x_m,x1=s.centre_m.x_m+.5*s.width_x_m;
    const double y0=s.centre_m.y_m-.5*s.width_y_m,y1=s.centre_m.y_m+.5*s.width_y_m;
    if(x0<0||x1>maximum.x_m||y0<0||y1>maximum.y_m)
        throw std::invalid_argument("Entire surface contact rectangle must lie within the physical surface; it is not silently clipped");
    PreparedSurfaceTraction result;result.grid=g;result.specification=s;result.contact_area_m2=s.width_x_m*s.width_y_m;
    const auto count=g.allocated_nx()*g.allocated_ny();result.peak_traction_z_pa.resize(count);result.nodal_area_m2.resize(count);
    for(std::size_t y=0;y<g.ny;++y)for(std::size_t x=0;x<g.nx;++x){
        const double left=std::max(0.,(double(x)-.5)*g.dx_m),right=std::min(maximum.x_m,(double(x)+.5)*g.dx_m);
        const double top=std::max(0.,(double(y)-.5)*g.dy_m),bottom=std::min(maximum.y_m,(double(y)+.5)*g.dy_m);
        const double area=(right-left)*(bottom-top);
        if(area<=0)throw std::invalid_argument("Surface traction requires at least two physical points per horizontal axis");
        const double overlap=std::max(0.,std::min(right,x1)-std::max(left,x0))*std::max(0.,std::min(bottom,y1)-std::max(top,y0));
        const auto i=x+g.physical_origin_x()+g.allocated_nx()*(y+g.physical_origin_y());
        result.nodal_area_m2[i]=area;
        result.peak_traction_z_pa[i]=float(s.peak_traction_z_pa*overlap/area);
        if(!std::isfinite(result.peak_traction_z_pa[i]))throw std::overflow_error("Surface traction is not finite float32");
        result.integrated_force_z_n+=double(result.peak_traction_z_pa[i])*area;
    }
    // Cell-overlap quadrature integrates the prescribed rectangle exactly in
    // real arithmetic; only the existing float stress representation rounds it.
    const auto requested=s.peak_traction_z_pa*result.contact_area_m2;
    if(!std::isfinite(requested)||std::abs(result.integrated_force_z_n-requested)>1e-6*std::max(1.,std::abs(requested)))
        throw std::invalid_argument("Surface traction quadrature did not preserve its integrated force");
    return result;
}
inline PreparedSurfaceTraction prepare_surface_force(const Grid3D& g,SurfaceTraction s,double force_z_n){
    if(!std::isfinite(force_z_n)||!std::isfinite(s.width_x_m*s.width_y_m)||s.width_x_m*s.width_y_m<=0)
        throw std::invalid_argument("Surface resultant force requires finite N and positive area");
    s.peak_traction_z_pa=force_z_n/(s.width_x_m*s.width_y_m);return prepare_surface_traction(g,s);
}
}
