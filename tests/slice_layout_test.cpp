#include "graphics/slice_layout.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <limits>
#include <stdexcept>

namespace {
using wave3d::VolumeLayout;
using wave3d::graphics::bounded_slice_layout;
using wave3d::graphics::scalar_slice_max_cells;
using wave3d::graphics::scalar_slice_max_dimension;
std::size_t checks=0;
void require(bool condition,const char* message){++checks;if(!condition)throw std::runtime_error(message);}
void exact(VolumeLayout source,int axis,std::size_t width,std::size_t height){
    const auto result=bounded_slice_layout(source,axis);
    require(result.nx==width&&result.ny==height&&result.nz==1,"Unexpected exact slice layout");
}
template<class Exception,class Operation>void rejects(Operation operation,const char* message){
    bool rejected=false;
    try{operation();}catch(const Exception&){rejected=true;}catch(...){throw std::runtime_error("Wrong slice input exception type");}
    require(rejected,message);
}
VolumeLayout source_for(std::size_t width,std::size_t height,int axis){
    return axis==0?VolumeLayout{width,height,1}:axis==1?VolumeLayout{width,1,height}:VolumeLayout{1,width,height};
}
void properties(std::size_t source_width,std::size_t source_height,int axis){
    const auto result=bounded_slice_layout(source_for(source_width,source_height,axis),axis);
    const auto width=(std::max)(std::size_t(2),source_width),height=(std::max)(std::size_t(2),source_height);
    require(result.nz==1,"Slice has volume depth");
    require(result.nx>=2&&result.ny>=2,"Slice lost its two-pixel minimum");
    require(result.nx<=scalar_slice_max_dimension&&result.ny<=scalar_slice_max_dimension,"Slice exceeds its axis limit");
    require(result.cells()<=scalar_slice_max_cells,"Slice exceeds its pixel budget");
    require(result.nx<=width&&result.ny<=height,"Slice expanded a nonsingleton axis");
    require(result.cells()*20+4<=scalar_slice_max_cells*20+4,"Slice exceeds PBO/texture/FBO/diagnostic budget");
    const auto transposed=bounded_slice_layout(source_for(source_height,source_width,axis),axis);
    require(result.nx==transposed.ny&&result.ny==transposed.nx,"Transposition changed slice scaling");
    const bool native_fits=width<=scalar_slice_max_dimension&&height<=scalar_slice_max_dimension&&width*height<=scalar_slice_max_cells;
    if(native_fits){
        require(result.nx==width&&result.ny==height,"Legal native slice shape was changed");
        return;
    }
    require(result.nx<width||result.ny<height,"Oversized slice did not report reduced dimensions");
    // A uniform scale must put the shorter dimension within one pixel of
    // the longer dimension's scale, except for the required minimum of two.
    const bool wide=width>=height;
    const auto native_long=wide?width:height,native_short=wide?height:width;
    const auto output_long=wide?result.nx:result.ny,output_short=wide?result.ny:result.nx;
    const long double expected=static_cast<long double>(native_short)*static_cast<long double>(output_long)/static_cast<long double>(native_long);
    if(expected<2)require(output_short==2,"Very thin slice lost its replicated minimum");
    else require(expected-static_cast<long double>(output_short)>=-1e-9L&&expected-static_cast<long double>(output_short)<1+1e-9L,
        "Slice axes do not share a common scale");
    if(output_long<scalar_slice_max_dimension){
        const auto next_short=(std::max)(std::size_t(2),native_short*(output_long+1)/native_long);
        require((output_long+1)*next_short>scalar_slice_max_cells,"Slice unnecessarily discarded another fitting long-axis pixel");
    }
}
}

int main(){
    try{
        static_assert(scalar_slice_max_cells==147456,"Approved slice pixel budget changed");
        static_assert(scalar_slice_max_dimension==2048,"Approved slice axis limit changed");
        static_assert(3*scalar_slice_max_cells*20==8847360,"Three-slice 8.4375 MiB pixel allocation changed");
        exact({64,48,64},0,64,48);exact({64,48,64},1,64,64);exact({64,48,64},2,48,64);
        exact({300,50,300},0,300,50);exact({300,50,300},1,300,300);exact({300,50,300},2,50,300);
        exact({101,203,307},0,101,203);exact({101,203,307},1,101,307);exact({101,203,307},2,203,307);
        exact({1,1,1},0,2,2);exact({1,1,1},1,2,2);exact({1,1,1},2,2,2);
        exact({1,100,1},0,2,100);exact({1,100,1},1,2,2);exact({1,100,1},2,100,2);
        exact({384,384,1},0,384,384);exact({768,768,1},0,384,384);
        exact({2048,72,1},0,2048,72);exact({72,2048,1},0,72,2048);
        exact({2048,73,1},0,2047,72);exact({2049,2,1},0,2048,2);
        exact({300,1000,1},0,210,702);exact({1000,300,1},0,702,210);
        exact({1000000,1,1},0,2048,2);exact({1,1000000,1},0,2,2048);
        const std::array<std::size_t,26> dimensions{1,2,3,47,64,71,72,73,127,299,300,383,384,385,511,512,1536,2047,2048,2049,4096,10000,65535,1000000,1000000000,2000000000};
        const auto maximum=std::numeric_limits<std::size_t>::max();
        for(const auto width:dimensions)for(const auto height:dimensions){
            if(width>(maximum/4)/height)continue;
            for(int axis=0;axis<3;++axis)properties(width,height,axis);
        }
        // Values beyond exactly representable double integers must still
        // keep their limits and aspect, without any floating point casts.
        for(const auto huge:{maximum/4,maximum/8-1,maximum/16+1}){
            for(int axis=0;axis<3;++axis){properties(huge,1,axis);properties(1,huge,axis);}
        }
        for(int axis=0;axis<3;++axis){
            rejects<std::invalid_argument>([&]{(void)bounded_slice_layout({0,1,1},axis);},"Zero X accepted");
            rejects<std::invalid_argument>([&]{(void)bounded_slice_layout({1,0,1},axis);},"Zero Y accepted");
            rejects<std::invalid_argument>([&]{(void)bounded_slice_layout({1,1,0},axis);},"Zero Z accepted");
            rejects<std::overflow_error>([&]{(void)bounded_slice_layout({maximum,1,1},axis);},"Source byte overflow accepted");
            rejects<std::overflow_error>([&]{(void)bounded_slice_layout({maximum,maximum,2},axis);},"Source cell overflow accepted");
            rejects<std::overflow_error>([&]{(void)bounded_slice_layout({1,1,maximum},axis);},"Hidden source axis overflow accepted");
        }
        for(const int axis:{-100,-1,3,100})rejects<std::invalid_argument>([&]{(void)bounded_slice_layout({64,48,64},axis);},"Invalid slice axis accepted");
        std::printf("Slice layouts passed: %zu CPU checks; native grids, axis mapping, singleton replication, exact proportional bounds and overflow rejection\n",checks);
        return 0;
    }catch(const std::exception& error){std::fprintf(stderr,"Slice layout: %s\n",error.what());return 1;}
}
