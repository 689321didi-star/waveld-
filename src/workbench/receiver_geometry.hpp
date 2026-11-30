#pragma once
#include "model.hpp"
#include <algorithm>
#include <tuple>

namespace workbench {
struct ReceiverGeometry {
    static constexpr int maximum_receivers=4096;
    bool array=false;
    std::array<double,2> first{10,10},last{100,100};
    double z=10;
    int nx=16,ny=1;
    bool operator==(const ReceiverGeometry& b)const{return std::tie(array,first,last,z,nx,ny)==std::tie(b.array,b.first,b.last,b.z,b.nx,b.ny);}
    bool operator!=(const ReceiverGeometry& b)const{return !(*this==b);}
    void normalize(){if(array)for(int a=0;a<2;++a)if(first[a]>last[a])std::swap(first[a],last[a]);}
    std::string error()const{
        for(double v:first)if(!std::isfinite(v))return u8"坐标必须为有限数值。";
        if(array||nx>1)for(double v:last)if(!std::isfinite(v))return u8"坐标必须为有限数值。";
        if(!std::isfinite(z))return u8"接收深度必须为有限数值。";
        if(nx<1||nx>maximum_receivers||ny<1||ny>maximum_receivers||
            (array&&std::int64_t(nx)*ny>maximum_receivers))return u8"接收器总数必须为 1～4096。";
        if(array){if(nx<2||ny<2||!(last[0]>first[0])||!(last[1]>first[1]))return u8"面阵要求 X/Y 数量均至少为 2，范围非零；退化布置请使用测线。";
            for(int a=0;a<2;++a)if(!std::isfinite(last[a]-first[a]))return u8"面阵范围过大。";
        }else if(nx>1){const double length=std::hypot(last[0]-first[0],last[1]-first[1]);if(!std::isfinite(length)||length<=0)return u8"多接收器测线的起终点不能重合，长度必须有限。";}
        return {};
    }
    std::size_t count()const{return nx>0&&ny>0?std::size_t(nx)*(array?std::size_t(ny):1):0;}
    std::array<double,2> spacing()const{return array?std::array<double,2>{(last[0]-first[0])/(nx-1),(last[1]-first[1])/(ny-1)}:
        std::array<double,2>{nx>1?std::hypot(last[0]-first[0],last[1]-first[1])/(nx-1):0,0};}
    void write(Config& c)const{
        const auto problem=error();if(!problem.empty())throw std::invalid_argument(problem);
        c.rx=nx;c.ry=array?ny:1;c.receiver_origin[0]=first[0];c.receiver_origin[1]=first[1];c.receiver_origin[2]=z;
        if(array){c.receiver_line_end.reset();c.receiver_spacing[0]=spacing()[0];c.receiver_spacing[1]=spacing()[1];}
        else{c.receiver_line_end=nx==1?first:last;c.receiver_spacing[0]=nx>1?spacing()[0]:1;c.receiver_spacing[1]=1;}
    }
    std::vector<wave3d::PhysicalPoint3D> positions()const{Config c;write(c);return receiver_positions(c);}
    static ReceiverGeometry read(const Config& c){ReceiverGeometry r;r.first={c.receiver_origin[0],c.receiver_origin[1]};r.z=c.receiver_origin[2];
        if(c.receiver_line_end){r.last=*c.receiver_line_end;r.nx=c.rx;r.ny=1;}
        else if(c.rx>1&&c.ry>1){r.array=true;r.nx=c.rx;r.ny=c.ry;r.last={r.first[0]+(c.rx-1)*c.receiver_spacing[0],r.first[1]+(c.ry-1)*c.receiver_spacing[1]};}
        else{r.nx=std::max(c.rx,c.ry);r.ny=1;r.last={r.first[0]+(c.rx-1)*c.receiver_spacing[0],r.first[1]+(c.ry-1)*c.receiver_spacing[1]};}
        return r;}
    std::string summary()const{if(array)return u8"面阵 · "+std::to_string(nx)+" × "+std::to_string(ny)+u8"，共 "+std::to_string(count())+u8" 个";
        return u8"测线 · "+std::to_string(nx)+u8" 个";}
};
} // namespace workbench
