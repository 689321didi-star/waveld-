#include "graphics/volume_output.hpp"
#include <array>
#include <cstddef>
#include <cstdio>
#include <limits>
#include <stdexcept>

namespace {
using wave3d::graphics::VolumeOutputSize;
using wave3d::graphics::volume_output_size;
constexpr int maximum_axis=1536;
constexpr std::size_t output_budget=9ull*1024*1024;
std::size_t checks=0;
void require(bool value,const char* message){++checks;if(!value)throw std::runtime_error(message);}
void exact(double width,double height,double sx,double sy,int expected_width,int expected_height){
    const auto result=volume_output_size(width,height,sx,sy);
    if(result.width!=expected_width||result.height!=expected_height){
        char message[384];std::snprintf(message,sizeof(message),
            "Output mismatch: logical %.17g x %.17g, DPI %.17g x %.17g, got %d x %d, expected %d x %d",
            width,height,sx,sy,result.width,result.height,expected_width,expected_height);
        throw std::runtime_error(message);
    }
    ++checks;
}
void properties(double width,double height,double sx,double sy){
    const auto result=volume_output_size(width,height,sx,sy);
    require(result.width>=2&&result.height>=2&&result.width<=maximum_axis&&result.height<=maximum_axis,
        "Output escaped the 2..1536 dimension bounds");
    require(std::size_t(result.width)*std::size_t(result.height)*4<=output_budget,
        "RGBA output exceeded the independent 9 MiB budget");
    // Derive continuous target coordinates independently in long double.
    // Each floored coordinate is within one pixel of that endpoint, unless
    // the two-pixel minimum applies. The small tolerance only covers double
    // multiplication/division at an integer boundary; it cannot hide a pixel.
    const long double x=static_cast<long double>(width)*sx,y=static_cast<long double>(height)*sy;
    const long double longest=x>y?x:y;
    const long double expected_x=longest>maximum_axis?maximum_axis*(x/longest):x;
    const long double expected_y=longest>maximum_axis?maximum_axis*(y/longest):y;
    const auto coordinate=[&](int actual,long double expected){
        if(expected<2){require(actual==2,"Subpixel output did not retain its two-pixel minimum");return;}
        const long double difference=expected-actual;
        require(difference>=-1e-9L&&difference<=1+1e-9L,"Output lost its continuous aspect or floor endpoint");
    };
    coordinate(result.width,expected_x);coordinate(result.height,expected_y);
    const auto transposed=volume_output_size(height,width,sy,sx);
    require(result.width==transposed.height&&result.height==transposed.width,
        "Swapping logical axes and DPI scales did not transpose the output");
    // In the non-capped region each physical dimension is independent of the
    // other axis. Raising that axis by one exact pixel must raise its output.
    if(x>=2&&y>=2&&x<1400&&y<1400&&sx==1&&sy==1){
        const auto next=volume_output_size(width+1,height,1,1);
        require(next.width==result.width+1&&next.height==result.height,"Uncapped output did not follow a one-pixel viewport increase");
    }
}
template<class Exception,class Function>void rejects(Function&& operation,const char* message){
    bool rejected=false;
    try{operation();}catch(const Exception&){rejected=true;}catch(...){throw std::runtime_error("Output input failed with the wrong exception type");}
    require(rejected,message);
}
}

int main(){
    try{
        exact(640,480,1,1,640,480);exact(640,480,2,2,1280,960);
        exact(640,480,3,3,1536,1152);exact(800,600,1.25,1.25,1000,750);
        exact(1536,1536,1,1,1536,1536);exact(4096,4096,2,2,1536,1536);
        exact(4096,512,1,1,1536,192);exact(512,4096,1,1,192,1536);
        exact(10000,1,1,1,1536,2);exact(1,10000,1,1,2,1536);
        exact(.125,.25,1,1,2,2);exact(100,200,2,1,200,200);
        exact(400,300,4,1,1536,288);exact(300,400,1,4,288,1536);
        exact(127.75,63.875,2,2,255,127);
        exact(std::nextafter(512.0,0.0),64,1,1,511,64);
        exact(std::nextafter(512.0,1024.0),64,1,1,512,64);
        exact(256,64,std::nextafter(2.0,0.0),1,511,64);
        exact(256,64,std::nextafter(2.0,4.0),1,512,64);
        const auto maximum=volume_output_size(4096,4096,1,1);
        require(std::size_t(maximum.width)*std::size_t(maximum.height)*4==output_budget,
            "A square capped viewport did not use exactly the approved 9 MiB output");

        const std::array<double,13> dimensions{.125,1,1.999,2,17,63.875,511.999,640,1536,1536.001,2048,10000,1e100};
        const std::array<double,6> scales{.25,1,1.25,1.5,2,3};
        for(const double width:dimensions)for(const double height:dimensions)
            for(const double sx:scales)for(const double sy:scales)properties(width,height,sx,sy);
        // Common binary rescaling changes logical units and DPI inversely;
        // physical pixel size, including its cap, must remain identical.
        for(const double width:{17.25,640.5,4096.0})for(const double height:{2.5,511.25,2048.0})
            for(const double sx:{.5,1.25,4.0})for(const double sy:{.5,2.0,4.0}){
                const VolumeOutputSize first=volume_output_size(width,height,sx,sy);
                const VolumeOutputSize second=volume_output_size(width*2,height*4,sx/2,sy/4);
                require(first.width==second.width&&first.height==second.height,"Equivalent logical/DPI units changed output pixels");
            }
        const double tiny=std::numeric_limits<double>::denorm_min(),large=std::numeric_limits<double>::max();
        exact(tiny,tiny,1,1,2,2);exact(tiny,tiny,tiny,tiny,2,2);
        properties(large,large,1,1);properties(large,1,1,1);properties(1,large,1,1);
        properties(std::nextafter(1536.0,0.0),768,1,1);
        properties(std::nextafter(1536.0,large),768,1,1);
        const std::array<double,6> invalid{0,-0.0,-1,-std::numeric_limits<double>::infinity(),
            std::numeric_limits<double>::infinity(),std::numeric_limits<double>::quiet_NaN()};
        for(int argument=0;argument<4;++argument)for(const double value:invalid){
            std::array<double,4> input{640,480,1,1};input[std::size_t(argument)]=value;
            rejects<std::invalid_argument>([&]{(void)volume_output_size(input[0],input[1],input[2],input[3]);},
                "A nonpositive or nonfinite viewport/DPI input was accepted");
        }
        rejects<std::overflow_error>([&]{(void)volume_output_size(large,32,2,1);},"Width multiplication overflow was accepted");
        rejects<std::overflow_error>([&]{(void)volume_output_size(32,large,1,2);},"Height multiplication overflow was accepted");
        rejects<std::overflow_error>([&]{(void)volume_output_size(large,large,large,large);},"Simultaneous pixel multiplication overflow was accepted");
        std::printf("Volume output passed: %zu CPU checks; DPI/nonuniform density, wide/square/narrow, 1536 axes and 9 MiB RGBA cap, floor/roundoff, invalid/overflow inputs\n",checks);
        return 0;
    }catch(const std::exception& error){std::fprintf(stderr,"Volume output: %s\n",error.what());return 1;}
}
