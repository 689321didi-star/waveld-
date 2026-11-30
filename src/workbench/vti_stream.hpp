#pragma once
#include "model.hpp"
#include <cstring>
#include <iomanip>
#include <ostream>

namespace workbench {
// VTK XML appended offsets include each UInt64 length prefix, measured after '_'.
// Each reader call supplies one physical XY plane, with X varying fastest.
inline void write_appended_vti(std::ostream& out,const wave3d::Grid3D& g,
    const char* const* names,std::size_t components,const WavePlaneReader& read,
    double stress_time=0,double velocity_time=0){
    operation_checkpoint(0,1,"Prepare appended VTI");
    if(!g.nx||!g.ny||!g.nz||!components||!std::isfinite(stress_time)||!std::isfinite(velocity_time))
        throw std::invalid_argument("Invalid VTI dimensions or clock");
    const auto maximum=std::numeric_limits<std::uint64_t>::max();
    if(g.nx>maximum/g.ny||g.nx*g.ny>maximum/g.nz||g.nx*g.ny*g.nz>maximum/4)
        throw std::overflow_error("VTI array size overflows UInt64");
    const auto length=std::uint64_t(g.nx*g.ny*g.nz)*4;
    if(length>maximum-8||components>maximum/(length+8))throw std::overflow_error("VTI offsets overflow UInt64");
    out<<std::setprecision(17)<<"<?xml version=\"1.0\"?>\n<VTKFile type=\"ImageData\" version=\"1.0\" byte_order=\"LittleEndian\" header_type=\"UInt64\">\n"
       <<"<ImageData WholeExtent=\"0 "<<g.nx-1<<" 0 "<<g.ny-1<<" 0 "<<g.nz-1<<"\" Origin=\"0 0 0\" Spacing=\""
       <<g.dx_m<<' '<<g.dy_m<<' '<<g.dz_m<<"\"><FieldData>"
       <<"<DataArray type=\"Float64\" Name=\"StressTime_s\" NumberOfTuples=\"1\" format=\"ascii\">"<<stress_time<<"</DataArray>"
       <<"<DataArray type=\"Float64\" Name=\"VelocityTime_s\" NumberOfTuples=\"1\" format=\"ascii\">"<<velocity_time<<"</DataArray>"
       <<"</FieldData><Piece Extent=\"0 "<<g.nx-1<<" 0 "<<g.ny-1<<" 0 "<<g.nz-1<<"\"><PointData>\n";
    for(std::size_t c=0;c<components;++c)
        out<<"<DataArray type=\"Float32\" Name=\""<<names[c]<<"\" format=\"appended\" offset=\""<<c*(length+8)<<"\"/>\n";
    out<<"</PointData><CellData/></Piece></ImageData>\n<AppendedData encoding=\"raw\">_";
    operation_checkpoint(0,1,"Allocate VTI plane");std::vector<float> plane(g.nx*g.ny);operation_checkpoint(1,1,"Allocate VTI plane");
    std::array<unsigned char,65536> encoded{};
    const auto cells=std::uint64_t(g.nx*g.ny*g.nz);
    const auto area=g.nx*g.ny;
    for(std::size_t c=0;c<components;++c){
        unsigned char prefix[8];for(int i=0;i<8;++i)prefix[i]=static_cast<unsigned char>(length>>(8*i));
        out.write(reinterpret_cast<const char*>(prefix),8);
        for(std::size_t z=0;z<g.nz;++z){
            operation_checkpoint(c*cells+z*area,components*cells,"Write appended VTI");
            read(int(c),z,plane);
            if(plane.size()!=g.nx*g.ny)throw std::runtime_error("VTI physical plane layout mismatch");
            for(std::size_t first=0;first<plane.size();){
                const auto count=std::min(plane.size()-first,encoded.size()/4);
                for(std::size_t i=0;i<count;++i){
                    const float value=plane[first+i];if(!std::isfinite(value))throw std::runtime_error("Non-finite VTI value");
                    std::uint32_t bits;std::memcpy(&bits,&value,4);
                    for(int b=0;b<4;++b)encoded[4*i+b]=static_cast<unsigned char>(bits>>(8*b));
                }
                out.write(reinterpret_cast<const char*>(encoded.data()),std::streamsize(count*4));first+=count;
                operation_checkpoint(c*cells+z*area+first,components*cells,"Write appended VTI");
            }
            if(!out)throw std::runtime_error("VTI appended output write failed");
        }
    }
    out<<"</AppendedData>\n</VTKFile>\n";
    operation_checkpoint(components*cells,components*cells,"Write appended VTI");
}
}
