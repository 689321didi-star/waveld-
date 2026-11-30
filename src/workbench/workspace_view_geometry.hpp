#pragma once
#include "slice_geometry.hpp"
#include "graphics/camera.hpp"
#include "volume_layout.hpp"
#include <limits>
#include <imgui.h>
#include <array>
#include <optional>
#include <cstdio>
#include <string>
#include <climits>

namespace workbench {
enum class WorkspaceView : int { Volume=0,XY=1,XZ=2,YZ=3 };
inline const char* workspace_view_name(WorkspaceView id){const char* names[]{"3D","XY","XZ","YZ"};return names[int(id)];}
inline int workspace_view_slot(WorkspaceView id){return id==WorkspaceView::Volume?3:id==WorkspaceView::XY?2:id==WorkspaceView::XZ?0:1;}
struct ViewRect {
    ImVec2 min{},size{};
    ImVec2 max()const{return {min.x+size.x,min.y+size.y};}
    bool contains(ImVec2 point)const{return size.x>0&&size.y>0&&point.x>=min.x&&point.y>=min.y&&point.x<min.x+size.x&&point.y<min.y+size.y;}
};
struct SliceCamera {double zoom=1;std::array<double,2> pan{};};
// Coordinates here are local physical metres. World XY origins are applied
// only at the presentation boundary, matching Config/source/receiver storage.
struct SliceTransform {
    ViewRect rect;
    SliceGeometry axes;
    std::array<double,3> extent{};
    std::array<double,2> center{};
    double metres_per_pixel=1;
    bool down=false;
    SliceTransform(const wave3d::Grid3D& g,int axis,ViewRect area,const SliceCamera& camera):rect(area),axes(slice_geometry(g,axis)),
        extent{(g.nx-1)*double(g.dx_m),(g.ny-1)*double(g.dy_m),(g.nz-1)*double(g.dz_m)},down(axis!=0){
        const int h=axes.horizontal,v=axes.vertical;
        center={extent[h]*.5+camera.pan[0],extent[v]*.5+camera.pan[1]};
        metres_per_pixel=std::max(extent[h]/std::max(1.f,rect.size.x),extent[v]/std::max(1.f,rect.size.y))/camera.zoom;
        if(!std::isfinite(metres_per_pixel)||metres_per_pixel<=0)throw std::invalid_argument("Invalid slice camera/physical extent");
    }
    ImVec2 screen(double x,double y)const{return {float(rect.min.x+rect.size.x*.5+(x-center[0])/metres_per_pixel),float(rect.min.y+rect.size.y*.5+(down?1:-1)*(y-center[1])/metres_per_pixel)};}
    std::array<double,2> physical(ImVec2 pixel)const{return {center[0]+(pixel.x-rect.min.x-rect.size.x*.5)*metres_per_pixel,center[1]+(down?1:-1)*(pixel.y-rect.min.y-rect.size.y*.5)*metres_per_pixel};}
    bool in_model(const std::array<double,2>& p)const{return p[0]>=0&&p[1]>=0&&p[0]<=extent[axes.horizontal]&&p[1]<=extent[axes.vertical];}
    void zoom_at(SliceCamera& camera,double wheel,ImVec2 mouse)const{
        const auto before=physical(mouse);camera.zoom=std::clamp(camera.zoom*std::pow(1.15,wheel),.05,1000.);
        // Reconstruct using the effective factor, including limits.
        const double old_zoom=std::max(.05,metres_per_pixel>0?std::max(extent[axes.horizontal]/std::max(1.f,rect.size.x),extent[axes.vertical]/std::max(1.f,rect.size.y))/metres_per_pixel:1.);
        const double next=metres_per_pixel*old_zoom/camera.zoom;
        const double cx=before[0]-(mouse.x-rect.min.x-rect.size.x*.5)*next;
        const double cy=before[1]-(down?1:-1)*(mouse.y-rect.min.y-rect.size.y*.5)*next;
        camera.pan={cx-extent[axes.horizontal]*.5,cy-extent[axes.vertical]*.5};
    }
};
// Uses the same camera and node spans for volume overlays and surface queries.
// A ray-integrated volume pixel has no unique internal depth: hover samples
// are explicitly identified as the nearest grid point on the physical box.
struct VolumeTransform {
    wave3d::VolumeDisplayDomain domain;
    glm::dvec3 dimensions;
    std::array<double,3> spacing,upper;
    const wave3d::graphics::PerspectiveOrbitCamera& camera;
    ViewRect rect;
    VolumeTransform(const wave3d::Grid3D& g,bool boundaries,const wave3d::graphics::PerspectiveOrbitCamera& c,ViewRect r)
        :domain(wave3d::volume_display_domain(g,boundaries)),
        dimensions{(domain.layout.nx-1)*double(g.dx_m),(domain.layout.ny-1)*double(g.dy_m),(domain.layout.nz-1)*double(g.dz_m)},
        spacing{g.dx_m,g.dy_m,g.dz_m},upper{(g.nx-1)*double(g.dx_m),(g.ny-1)*double(g.dy_m),(g.nz-1)*double(g.dz_m)},camera(c),rect(r){}
    glm::dvec3 centered(const std::array<double,3>& point)const{
        const double count[]{double(domain.layout.nx),double(domain.layout.ny),double(domain.layout.nz)};
        glm::dvec3 q;for(int a=0;a<3;++a)q[a]=(point[a]/spacing[a]+domain.physical_offset[a])/(count[a]-1)-.5;return q;
    }
    std::optional<ImVec2> project(const std::array<double,3>& point)const{
        const auto p=camera.try_project(centered(point),dimensions,{rect.min.x,rect.min.y},{rect.size.x,rect.size.y});
        if(!p)return {};return ImVec2(float(p->x),float(p->y));
    }
    std::optional<std::array<double,3>> surface_point(ImVec2 pixel)const{
        if(!rect.contains(pixel))return {};
        const glm::dvec2 uv{(pixel.x-rect.min.x)/rect.size.x,(pixel.y-rect.min.y)/rect.size.y};
        const auto ray=camera.ray(uv,rect.size.x/rect.size.y);
        const auto matrix=camera.model_matrix(dimensions);
        const auto a=glm::dvec3(matrix*glm::dvec4(centered({0,0,0}),1)),b=glm::dvec3(matrix*glm::dvec4(centered(upper),1));
        const auto low=glm::min(a,b),high=glm::max(a,b);double entry_distance=0,exit_distance=std::numeric_limits<double>::infinity();
        for(int axis=0;axis<3;++axis){
            if(std::abs(ray.direction[axis])<1e-12){if(ray.origin[axis]<low[axis]||ray.origin[axis]>high[axis])return {};}
            else{const double x=(low[axis]-ray.origin[axis])/ray.direction[axis],y=(high[axis]-ray.origin[axis])/ray.direction[axis];entry_distance=std::max(entry_distance,std::min(x,y));exit_distance=std::min(exit_distance,std::max(x,y));}
        }
        if(entry_distance>exit_distance)return {};
        const auto q=camera.grid_at(uv,entry_distance,dimensions,rect.size.x/rect.size.y);
        const double count[]{double(domain.layout.nx),double(domain.layout.ny),double(domain.layout.nz)};std::array<double,3> point{};
        for(int axis=0;axis<3;++axis){point[axis]=((q[axis]+.5)*(count[axis]-1)-domain.physical_offset[axis])*spacing[axis];if(!std::isfinite(point[axis]))return {};point[axis]=std::clamp(point[axis],0.,upper[axis]);}
        return point;
    }
};
inline std::array<int,3> observation_indices(const wave3d::Grid3D& g,const std::array<double,3>& point){
    const double spacing[]{g.dx_m,g.dy_m,g.dz_m};const std::size_t count[]{g.nx,g.ny,g.nz};std::array<int,3> result{};
    for(int a=0;a<3;++a){
        if(!std::isfinite(point[a])||!std::isfinite(spacing[a])||spacing[a]<=0||count[a]<2||count[a]>std::size_t(INT_MAX))
            throw std::invalid_argument("Observation requires finite physical coordinates and valid grid dimensions");
        const auto index=std::clamp(point[a]/spacing[a],0.,double(count[a]-1));
        result[a]=int(std::llround(index));
    }
    return result;
}
inline double ruler_step(double span,int target){
    const double raw=span/std::max(1,target),power=std::pow(10.,std::floor(std::log10(raw))),fraction=raw/power;
    return (fraction<=1?1:fraction<=2?2:fraction<=5?5:10)*power;
}
inline std::string ruler_label(double value,double step){
    char text[96];if(step>=1e-6&&std::abs(value)<1e12){const int precision=std::clamp(int(std::ceil(-std::log10(step))),0,6);std::snprintf(text,sizeof(text),"%.*f",precision,std::abs(value)<step*1e-6?0:value);}else std::snprintf(text,sizeof(text),"%.5g",value);return text;
}
}

