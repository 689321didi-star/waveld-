#include "graphics/camera.hpp"
#include <algorithm>
#include <array>
#include <cstdio>
#include <limits>
#include <stdexcept>
#include <type_traits>

namespace {
using Camera=wave3d::graphics::PerspectiveOrbitCamera;
struct Vec {double x,y,z;};
Vec add(Vec a,Vec b){return{a.x+b.x,a.y+b.y,a.z+b.z};}
Vec subtract(Vec a,Vec b){return{a.x-b.x,a.y-b.y,a.z-b.z};}
Vec multiply(Vec value,double scale){return{value.x*scale,value.y*scale,value.z*scale};}
double dot(Vec a,Vec b){return a.x*b.x+a.y*b.y+a.z*b.z;}
double length(Vec value){return std::sqrt(dot(value,value));}
Vec unit(Vec value){return multiply(value,1/length(value));}
Vec world(glm::dvec3 point,glm::dvec3 dimensions){
    const double maximum=std::max({dimensions.x,dimensions.y,dimensions.z});
    return{point.x*dimensions.x/maximum,-point.z*dimensions.z/maximum,point.y*dimensions.y/maximum};
}
struct Basis {Vec forward,right,up,target,origin;};
// Independent scalar equations: no GLM camera transforms, cross products,
// projection matrices or implementation helpers are used to form this oracle.
Basis basis(const Camera& camera){
    const double cy=std::cos(camera.yaw),sy=std::sin(camera.yaw),cp=std::cos(camera.pitch),sp=std::sin(camera.pitch);
    const double sign=cp<0?-1.:1.;
    const Vec forward{cp*sy,sp,cp*cy},right{sign*cy,0,-sign*sy};
    const Vec up{-sign*sp*sy,sign*cp,-sign*sp*cy};
    const auto target=add(multiply(right,camera.pan_x),multiply(up,camera.pan_y));
    return{forward,right,up,target,add(target,multiply(forward,camera.distance))};
}
void require(bool condition,const char* message){if(!condition)throw std::runtime_error(message);}
void close(double actual,double expected){
    require(std::isfinite(actual)&&std::isfinite(expected)&&std::abs(actual-expected)<=2e-11*(1+std::abs(expected)),
        "Perspective camera differs from independent scalar oracle");
}
void close(glm::dvec3 actual,Vec expected){close(actual.x,expected.x);close(actual.y,expected.y);close(actual.z,expected.z);}
template<class Action>void rejects(Action action){
    bool rejected=false;try{action();}catch(const std::exception&){rejected=true;}
    require(rejected,"Invalid perspective camera input was accepted");
}
}

int main(){
    try{
        static_assert(std::is_same_v<decltype(Camera{}.yaw),double>&&std::is_same_v<decltype(Camera{}.distance),double>,
            "Perspective camera must preserve double precision");
        const glm::dvec2 origin{37.125,91.75};
        const std::array<glm::dvec2,4> sizes{{{571.5,413.25},{800,800},{250,1000},{1300,200}}};
        const std::array<glm::dvec3,4> dimensions{{{64,48,64},{300,50,300},{1,19,3},{330.125,99.375,27.75}}};
        const std::array<glm::dvec2,3> pans{{{0,0},{.123456789,-.234567891},{-.45,.31}}};
        const std::array<glm::dvec3,3> points{{{-.5,-.5,-.5},{.5,.5,.5},{.123456789,-.234567891,.345678912}}};
        std::size_t cases=0;
        for(const auto extent:dimensions)for(const auto size:sizes)
        for(const double yaw:{0.,.65,1.5707963267948966,-1.1})for(const double pitch:{0.,.35,-1.2,1.2,2.1})
        for(const double distance:{1.,1.65,8.})for(const auto pan:pans){
            const Camera camera{yaw,pitch,distance,pan.x,pan.y};
            const auto expected=basis(camera);const auto actual=camera.basis();
            close(actual.forward,expected.forward);close(actual.right,expected.right);close(actual.up,expected.up);
            close(actual.target,expected.target);close(actual.origin,expected.origin);
            const double aspect=size.x/size.y;
            for(const auto point:points){
                const auto location=world(point,extent),relative=subtract(location,expected.target);
                const double depth=distance-dot(relative,expected.forward);
                require(depth>0,"Independent fixture unexpectedly placed a point behind the camera");
                const glm::dvec2 normalized{
                    .5+dot(relative,expected.right)/(1.3*aspect*depth),
                    .5-dot(relative,expected.up)/(1.3*depth)};
                const glm::dvec2 expected_pixel{origin.x+normalized.x*size.x,origin.y+normalized.y*size.y};
                const auto projected=camera.project(point,extent,origin,size);
                const auto optional=camera.try_project(point,extent,origin,size);
                require(optional.has_value(),"Visible perspective point was skipped");
                close(projected.x,expected_pixel.x);close(projected.y,expected_pixel.y);
                close(optional->x,expected_pixel.x);close(optional->y,expected_pixel.y);
                const glm::dvec2 screen{(projected.x-origin.x)/size.x,(projected.y-origin.y)/size.y};
                const auto ray=camera.ray(screen,aspect);
                const auto expected_direction=unit(add(multiply(expected.forward,-1),
                    add(multiply(expected.right,(screen.x-.5)*1.3*aspect),multiply(expected.up,(.5-screen.y)*1.3))));
                close(ray.origin,expected.origin);close(ray.direction,expected_direction);close(glm::length(ray.direction),1);
                const auto recovered=camera.grid_at(screen,length(subtract(location,expected.origin)),extent,aspect);
                close(recovered.x,point.x);close(recovered.y,point.y);close(recovered.z,point.z);
                ++cases;
            }
        }
        const Camera camera;
        const auto first=camera.project({.123456789123,.012345678912,.234567891234},{64,48,64},{0,0},{1000,700});
        const auto second=camera.project({.123456789133,.012345678912,.234567891234},{64,48,64},{0,0},{1000,700});
        require(second.x>first.x&&second.x-first.x<1e-6,"Perspective fractional input was narrowed to float");

        const Camera flat{0,0,1.65,0,0};
        const auto top=flat.project({0,0,-.5},{1,1,1},{0,0},{100,100});
        const auto bottom=flat.project({0,0,.5},{1,1,1},{0,0},{100,100});
        require(top.y<bottom.y,"Perspective physical Z depth is not downward in the UI");
        require(!flat.try_project({0,2,0},{1,1,1},{0,0},{100,100}),"Point behind the camera was projected");
        require(!flat.try_project({0,1.65,0},{1,1,1},{0,0},{100,100}),"Point on the camera plane was projected");
        require(!flat.try_project({0,1.65-1e-12,0},{1,1,1},{0,0},{100,100}),"Point too close to the camera plane was projected");
        rejects([&]{(void)flat.project({0,2,0},{1,1,1},{0,0},{100,100});});
        // Offscreen geometry is returned unclamped for the caller's line clipping.
        const auto outside=flat.try_project({10,0,0},{1,1,1},{0,0},{100,100});
        require(outside&&outside->x>100,"Offscreen perspective geometry was clamped or skipped");

        const double nan=std::numeric_limits<double>::quiet_NaN(),infinity=std::numeric_limits<double>::infinity();
        for(const double bad:{0.,-1.,nan,infinity}){
            rejects([&]{auto invalid=camera;invalid.distance=bad;(void)invalid.basis();});
            rejects([&]{(void)camera.ray({.5,.5},bad);});
            rejects([&]{(void)camera.project({0,0,0},{bad,1,1},{0,0},{100,100});});
            rejects([&]{(void)camera.project({0,0,0},{1,1,1},{0,0},{bad,100});});
        }
        for(const double bad:{nan,infinity}){
            rejects([&]{auto invalid=camera;invalid.yaw=bad;(void)invalid.basis();});
            rejects([&]{auto invalid=camera;invalid.pitch=bad;(void)invalid.basis();});
            rejects([&]{auto invalid=camera;invalid.pan_x=bad;(void)invalid.basis();});
            rejects([&]{auto invalid=camera;invalid.pan_y=bad;(void)invalid.basis();});
            rejects([&]{(void)camera.ray({bad,.5},1);});
            rejects([&]{(void)camera.ray({.5,bad},1);});
            rejects([&]{(void)camera.project({bad,0,0},{1,1,1},{0,0},{100,100});});
            rejects([&]{(void)camera.project({0,0,0},{1,1,1},{bad,0},{100,100});});
            rejects([&]{(void)camera.grid_at({.5,.5},bad,{1,1,1},1);});
        }
        for(const double vertical:{1.5707963267948966,-1.5707963267948966,4.71238898038469})
            rejects([&]{auto invalid=camera;invalid.pitch=vertical;(void)invalid.basis();});
        rejects([&]{(void)camera.grid_at({.5,.5},-1,{1,1,1},1);});
        rejects([&]{(void)camera.grid_at({.5,.5},1,{1,0,1},1);});
        std::printf("Perspective camera passed: %zu independent point/projection/ray cases, aspect and signed-depth checks, fractional precision, behind-camera skip and invalid inputs\n",cases);
        return 0;
    }catch(const std::exception& error){std::fprintf(stderr,"Perspective camera: %s\n",error.what());return 1;}
}
