#pragma once

#include "wave3d/acquisition/source.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <optional>

namespace wave3d::ui::source_radiation {

using Direction = std::array<double,3>; // East, north, down.
using Components = std::array<double,6>; // XX, YY, ZZ, XY, XZ, YZ.
inline constexpr double pi=3.14159265358979323846;

inline std::optional<Components> normalized(const SymmetricMomentTensor& m) {
    Components a{m.m_xx_nm,m.m_yy_nm,m.m_zz_nm,m.m_xy_nm,m.m_xz_nm,m.m_yz_nm};
    double scale=0;
    for(double v:a){
        if(!std::isfinite(v))return std::nullopt;
        scale=std::max(scale,std::abs(v));
    }
    if(scale==0)return std::nullopt;
    for(auto& v:a)v/=scale;
    return a;
}

// Unit disk: east to the right, north up, down at the center. Inverse
// Lambert equal-area projection normalized to radius 1 at the equator.
inline Direction lower_hemisphere(double east,double north) {
    const double r2=std::min(1.,east*east+north*north);
    const double h=std::sqrt(2-r2);
    return {east*h,north*h,1-r2};
}

inline double p_amplitude(const Components& m,const Direction& r) {
    const auto [x,y,z]=r;
    return m[0]*x*x+m[1]*y*y+m[2]*z*z+2*(m[3]*x*y+m[4]*x*z+m[5]*y*z);
}

inline std::array<double,3> principal_moments(const Components& m) {
    const auto [xx,yy,zz,xy,xz,yz]=m;
    const double mean=(xx+yy+zz)/3;
    const double a=xx-mean,b=yy-mean,c=zz-mean;
    const double p=std::sqrt((a*a+b*b+c*c+2*(xy*xy+xz*xz+yz*yz))/6);
    if(p<1e-15)return {mean,mean,mean};
    const double A=a/p,B=b/p,C=c/p,D=xy/p,E=xz/p,F=yz/p;
    const double det=A*B*C+2*D*E*F-A*F*F-B*E*E-C*D*D;
    const double phi=std::acos(std::clamp(det*.5,-1.,1.))/3;
    const double high=mean+2*p*std::cos(phi);
    const double low=mean+2*p*std::cos(phi+2*pi/3);
    return {high,3*mean-high-low,low};
}

struct HudsonPoint { double u,v; };

// Hudson, Pearce & Rogers (1989), equal-area (u,v) plot. The direct
// principal-moment expression and its parallelogram are equivalent to
// the piecewise transform of the original T,k coordinates.
inline HudsonPoint hudson(const Components& m) {
    const auto [l1,l2,l3]=principal_moments(m);
    const double scale=std::max(std::abs(l1),std::abs(l3));
    return {(2*l2-l1-l3)*2/(3*scale),(l1+l2+l3)/(3*scale)};
}

struct FaultFrame {
    Direction strike,down_dip,opening;
};

inline FaultFrame fault_frame(double strike_deg,double dip_deg) {
    const double s=strike_deg*pi/180,d=dip_deg*pi/180;
    return {{std::sin(s),std::cos(s),0},
            {std::cos(d)*std::cos(s),-std::cos(d)*std::sin(s),std::sin(d)},
            {std::sin(d)*std::cos(s),-std::sin(d)*std::sin(s),-std::cos(d)}};
}

} // namespace wave3d::ui::source_radiation
