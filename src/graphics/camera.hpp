#pragma once
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <cmath>
#include <optional>
#include <stdexcept>

namespace wave3d::graphics {
struct OrbitRay {glm::dvec3 origin,direction;};

// Display-only orthographic camera. All public coordinates remain double;
// conversion to ImGui/GL float coordinates belongs at the drawing boundary.
struct OrbitCamera {
    double yaw=.6,pitch=.3,zoom=1.35,pan_x=0,pan_y=0;
    void validate()const{
        if(!std::isfinite(yaw)||!std::isfinite(pitch)||!std::isfinite(zoom)||zoom<=0||
           !std::isfinite(pan_x)||!std::isfinite(pan_y))throw std::invalid_argument("Invalid orbit camera");
    }
    glm::dmat4 camera_to_world()const{
        validate();
        return glm::rotate(glm::rotate(glm::dmat4(1),yaw,glm::dvec3(0,1,0)),pitch,glm::dvec3(1,0,0));
    }
    glm::dmat4 view_matrix()const{return glm::transpose(camera_to_world());}
    glm::dmat4 projection_matrix()const{
        validate();glm::dmat4 matrix(1);matrix[0][0]=zoom;matrix[1][1]=zoom;
        matrix[3][0]=2*pan_x;matrix[3][1]=2*pan_y;return matrix;
    }
    static glm::dmat4 model_matrix(glm::dvec3 dimensions){
        for(int axis=0;axis<3;++axis)if(!std::isfinite(dimensions[axis])||dimensions[axis]<=0)
            throw std::invalid_argument("Orbit dimensions must be finite and positive");
        const double extent=std::max({dimensions.x,dimensions.y,dimensions.z});
        // Physical grid X/Y/Z maps to display X/Z/Y: depth increases downward.
        glm::dmat4 matrix(0);matrix[0][0]=dimensions.x/extent;
        matrix[1][2]=dimensions.y/extent;matrix[2][1]=dimensions.z/extent;matrix[3][3]=1;return matrix;
    }
    glm::dvec2 project(glm::dvec3 centered_grid,glm::dvec3 dimensions,glm::dvec2 origin,glm::dvec2 size)const{
        for(int axis=0;axis<3;++axis)if(!std::isfinite(centered_grid[axis]))throw std::invalid_argument("Projected grid coordinates must be finite");
        for(int axis=0;axis<2;++axis)if(!std::isfinite(origin[axis])||!std::isfinite(size[axis])||size[axis]<=0)
            throw std::invalid_argument("Projection viewport must be finite and positive");
        const auto clip=projection_matrix()*view_matrix()*model_matrix(dimensions)*glm::dvec4(centered_grid,1);
        return origin+(glm::dvec2(clip)*.5+.5)*size;
    }
    OrbitRay ray(glm::dvec2 normalized_screen)const{
        validate();
        if(!std::isfinite(normalized_screen.x)||!std::isfinite(normalized_screen.y))
            throw std::invalid_argument("Ray coordinates must be finite");
        const auto rotation=camera_to_world();
        return {glm::dvec3(rotation*glm::dvec4((normalized_screen.x-.5-pan_x)*2/zoom,
            (normalized_screen.y-.5-pan_y)*2/zoom,-2,1)),glm::dvec3(rotation*glm::dvec4(0,0,1,0))};
    }
    // Returns centered grid coordinates; convert to fractional indices only at
    // the UI boundary: (centered + .5) * (physical_grid_dimensions - 1).
    glm::dvec3 grid_at(glm::dvec2 normalized_screen,double ray_distance,glm::dvec3 dimensions)const{
        if(!std::isfinite(ray_distance))throw std::invalid_argument("Ray distance must be finite");
        const auto line=ray(normalized_screen);
        return glm::dvec3(glm::inverse(model_matrix(dimensions))*glm::dvec4(line.origin+ray_distance*line.direction,1));
    }
};
// V2-style perspective orbit camera. World Y points upward; physical depth Z
// therefore maps to negative world Y. UI coordinates passed to these methods
// use a top-left origin, matching ImGui's image rectangle. The volume image
// itself must use UV (0,1)..(1,0) to match the GL framebuffer convention.
struct PerspectiveOrbitCamera {
    double yaw=.65,pitch=.35,distance=1.65,pan_x=0,pan_y=0;
    static constexpr double screen_span=1.3;
    static constexpr double minimum_depth=1e-9;
    struct Basis {
        glm::dvec3 forward,right,up,target,origin;
    };

    void validate()const{
        if(!std::isfinite(yaw)||!std::isfinite(pitch)||!std::isfinite(distance)||distance<=0||
           !std::isfinite(pan_x)||!std::isfinite(pan_y))
            throw std::invalid_argument("Invalid perspective orbit camera");
        if(std::abs(std::cos(pitch))<=1e-12)
            throw std::invalid_argument("Perspective forward direction is parallel to world up");
    }
    Basis basis()const{
        validate();
        const auto forward=glm::dvec3(std::cos(pitch)*std::sin(yaw),std::sin(pitch),std::cos(pitch)*std::cos(yaw));
        const auto right=glm::normalize(glm::cross(glm::dvec3(0,1,0),forward));
        const auto up=glm::cross(forward,right);
        const auto target=pan_x*right+pan_y*up;
        const auto origin=target+distance*forward;
        require_finite(target,"Perspective target is not finite");
        require_finite(origin,"Perspective origin is not finite");
        return{forward,right,up,target,origin};
    }
    static glm::dmat4 model_matrix(glm::dvec3 dimensions){
        const auto extent=normalized_extent(dimensions);
        glm::dmat4 matrix(0);
        matrix[0][0]=extent.x;matrix[1][2]=extent.y;matrix[2][1]=-extent.z;matrix[3][3]=1;
        return matrix;
    }
    OrbitRay ray(glm::dvec2 normalized_ui,double aspect)const{
        require_finite(normalized_ui,"Perspective ray coordinates must be finite");
        require_aspect(aspect);
        const auto camera=basis();
        const auto direction=-camera.forward+
            ((normalized_ui.x-.5)*screen_span*aspect)*camera.right+
            ((.5-normalized_ui.y)*screen_span)*camera.up;
        const double length=glm::length(direction);
        if(!std::isfinite(length)||length<=0)
            throw std::invalid_argument("Perspective ray direction is not representable");
        return{camera.origin,direction/length};
    }
    // A point behind or too close to the camera plane cannot be projected.
    // Points outside the image still return their unclamped screen position so
    // the caller can clip lines/labels against the same image rectangle.
    std::optional<glm::dvec2> try_project(glm::dvec3 centered_grid,glm::dvec3 dimensions,
                                         glm::dvec2 origin,glm::dvec2 size)const{
        require_finite(centered_grid,"Projected grid coordinates must be finite");
        require_finite(origin,"Projection viewport origin must be finite");
        require_finite(size,"Projection viewport size must be finite");
        if(size.x<=0||size.y<=0)
            throw std::invalid_argument("Projection viewport must be positive");
        const double aspect=size.x/size.y;
        require_aspect(aspect);
        const auto camera=basis();
        const auto world=glm::dvec3(model_matrix(dimensions)*glm::dvec4(centered_grid,1));
        require_finite(world,"Perspective model coordinates are not representable");
        const double depth=glm::dot(world-camera.origin,-camera.forward);
        if(!std::isfinite(depth))throw std::invalid_argument("Perspective depth is not representable");
        if(depth<=minimum_depth)return std::nullopt;
        const auto relative=world-camera.target;
        const glm::dvec2 normalized{
            .5+glm::dot(relative,camera.right)/(screen_span*aspect*depth),
            .5-glm::dot(relative,camera.up)/(screen_span*depth)};
        const auto projected=origin+normalized*size;
        require_finite(projected,"Perspective screen coordinates are not representable");
        return projected;
    }
    glm::dvec2 project(glm::dvec3 centered_grid,glm::dvec3 dimensions,
                       glm::dvec2 origin,glm::dvec2 size)const{
        const auto projected=try_project(centered_grid,dimensions,origin,size);
        if(!projected)throw std::domain_error("Point is behind or too close to the perspective camera plane");
        return *projected;
    }
    // distance_along_ray is a nonnegative world-space distance, because ray()
    // returns a unit direction. The result remains centered fractional grid
    // coordinates; conversion to node indices belongs to the UI boundary.
    glm::dvec3 grid_at(glm::dvec2 normalized_ui,double distance_along_ray,
                       glm::dvec3 dimensions,double aspect)const{
        if(!std::isfinite(distance_along_ray)||distance_along_ray<0)
            throw std::invalid_argument("Perspective ray distance must be finite and nonnegative");
        const auto extent=normalized_extent(dimensions);
        const auto line=ray(normalized_ui,aspect);
        const auto world=line.origin+distance_along_ray*line.direction;
        const glm::dvec3 result{world.x/extent.x,world.z/extent.y,-world.y/extent.z};
        require_finite(result,"Perspective grid coordinates are not representable");
        return result;
    }
private:
    static void require_finite(glm::dvec2 value,const char* message){
        if(!std::isfinite(value.x)||!std::isfinite(value.y))throw std::invalid_argument(message);
    }
    static void require_finite(glm::dvec3 value,const char* message){
        if(!std::isfinite(value.x)||!std::isfinite(value.y)||!std::isfinite(value.z))throw std::invalid_argument(message);
    }
    static void require_aspect(double aspect){
        if(!std::isfinite(aspect)||aspect<=0)
            throw std::invalid_argument("Perspective viewport aspect must be finite and positive");
    }
    static glm::dvec3 normalized_extent(glm::dvec3 dimensions){
        require_finite(dimensions,"Perspective dimensions must be finite");
        if(dimensions.x<=0||dimensions.y<=0||dimensions.z<=0)
            throw std::invalid_argument("Perspective dimensions must be positive");
        const double maximum=std::max({dimensions.x,dimensions.y,dimensions.z});
        const auto extent=dimensions/maximum;
        if(extent.x<=0||extent.y<=0||extent.z<=0)
            throw std::invalid_argument("Perspective dimension ratios are not representable");
        return extent;
    }
};
} // namespace wave3d::graphics
