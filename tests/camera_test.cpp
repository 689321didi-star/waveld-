#include "graphics/camera.hpp"
#include <cstdio>
#include <limits>
#include <type_traits>

int main(){
    try{
        static_assert(GLM_VERSION_MAJOR==1&&GLM_VERSION_MINOR==0&&GLM_VERSION_PATCH==1,"Use the vendored GLM 1.0.1 release");
        static_assert(std::is_same_v<decltype(wave3d::graphics::OrbitCamera{}.yaw),double>,"Camera interface must retain double precision");
        const auto require=[](bool condition,const char* text){if(!condition)throw std::runtime_error(text);};
        const auto close=[&](double a,double b){require(std::abs(a-b)<=2e-11*(1+std::abs(b)),"GLM camera differs from independent orbit projection");};
        const auto rejects=[&](auto action){bool rejected=false;try{action();}catch(const std::exception&){rejected=true;}require(rejected,"Invalid camera input was accepted");};
        int checks=0;
        const glm::dvec2 origin{37.125,91.75},size{571.5,413.25};
        for(const auto dimensions:{glm::dvec3(64,48,64),glm::dvec3(300,50,300),glm::dvec3(1,19,3)})
        for(double yaw:{0.0,.6,1.5707963267948966,-1.1})for(double pitch:{0.0,.3,-1.2})for(double zoom:{.5,1.35,4.0}){
            const wave3d::graphics::OrbitCamera camera{yaw,pitch,zoom,.123456789,-.234567891};
            for(const auto point:{glm::dvec3(-.5,-.5,-.5),glm::dvec3(.5,.5,.5),glm::dvec3(.123456789,-.234567891,.345678912)}){
                const double maximum=std::max({dimensions.x,dimensions.y,dimensions.z});
                const double x=point.x*dimensions.x/maximum,y=point.z*dimensions.z/maximum,z=point.y*dimensions.y/maximum;
                const double camera_x=std::cos(yaw)*x-std::sin(yaw)*z;
                const double yaw_z=std::sin(yaw)*x+std::cos(yaw)*z;
                const double camera_y=std::cos(pitch)*y+std::sin(pitch)*yaw_z;
                const double camera_z=-std::sin(pitch)*y+std::cos(pitch)*yaw_z;
                const glm::dvec2 expected{origin.x+size.x*(.5+camera.pan_x+camera_x*zoom*.5),origin.y+size.y*(.5+camera.pan_y+camera_y*zoom*.5)};
                const auto projected=camera.project(point,dimensions,origin,size);close(projected.x,expected.x);close(projected.y,expected.y);
                const auto screen=(projected-origin)/size;
                const auto recovered=camera.grid_at(screen,camera_z+2,dimensions);
                for(int axis=0;axis<3;++axis)close(recovered[axis],point[axis]);
                const auto ray=camera.ray(screen);close(glm::length(ray.direction),1);
                checks+=6;
            }
        }
        const wave3d::graphics::OrbitCamera camera;
        const auto first=camera.project({.123456789123,.012345678912,.234567891234},{64,48,64},{0,0},{1000,1000});
        const auto second=camera.project({.123456789133,.012345678912,.234567891234},{64,48,64},{0,0},{1000,1000});
        require(second.x>first.x&&second.x-first.x<1e-6,"Fractional index precision was narrowed to float");
        rejects([&]{auto invalid=camera;invalid.zoom=0;(void)invalid.view_matrix();});
        rejects([&]{auto invalid=camera;invalid.yaw=std::numeric_limits<double>::quiet_NaN();(void)invalid.ray({.5,.5});});
        rejects([&]{(void)camera.project({0,0,0},{0,4,4},{0,0},{10,10});});
        rejects([&]{(void)camera.project({0,0,0},{4,4,4},{0,0},{0,10});});
        rejects([&]{(void)camera.project({std::numeric_limits<double>::quiet_NaN(),0,0},{4,4,4},{0,0},{10,10});});
        rejects([&]{(void)camera.grid_at({.5,.5},std::numeric_limits<double>::infinity(),{4,4,4});});
        std::printf("Camera math passed: %d independent projection/ray checks, fractional precision, invalid input rejection\n",checks);
        return 0;
    }catch(const std::exception& error){std::fprintf(stderr,"Camera math: %s\n",error.what());return 1;}
}
