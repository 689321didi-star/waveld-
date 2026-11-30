#pragma once
#include <array>
#include <cstddef>
#include <vector>

namespace matched_dispersion {
// A homogeneous plane wave embedded in the real three-dimensional kernels.
// Periodic test halos remove transverse boundaries and keep the opposite
// travelling pulse outside the preselected 2.2 s record window.
struct Spec {
    int nx=1024,ny=16,nz=16,source_x=256;
    std::array<int,3> receiver_x{276,296,316};
    double spacing=10,dt=double(float(.00025)),frequency=20,delay=.12;
    float vp=3000,vs=1500,density=2200,rate=1e8f;
    int steps=8800;
    bool shear=false;
    float lambda()const{return float(double(density)*(double(vp)*vp-2*double(vs)*vs));}
    float mu()const{return float(double(density)*vs*vs);}
    float buoyancy()const{return float(1.0/double(density));}
};
struct Layout {
    int nx,ny,nz,halo;
    int ax()const{return nx+2*halo;}
    int ay()const{return ny+2*halo;}
    int az()const{return nz+2*halo;}
    std::size_t cells()const{return std::size_t(ax())*ay()*az();}
};
struct Fields {float* p[9]{};}; // vx,vy,vz,xx,yy,zz,xy,xz,yz
struct Result {
    std::vector<float> samples; // [step][receiver], always integer-node collocation
    double seconds=0;
    std::size_t device_bytes=0;
    bool planar_exact=false;
};
Result run_wave3d(const Spec&,const std::vector<float>&);
Result run_v2(const Spec&,const std::vector<float>&);
} // namespace matched_dispersion
