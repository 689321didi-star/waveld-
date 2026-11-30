#pragma once
#include "gl.hpp"
#include "camera.hpp"
#include "workbench/gpu_partition.hpp"
#include <imgui.h>
#include <glm/gtc/type_ptr.hpp>

namespace wave3d::graphics {
inline ImVec4 partition_color(std::size_t index){
    constexpr ImVec4 colors[]{{.70f,.45f,.22f,1},{.30f,.57f,.62f,1},{.50f,.58f,.35f,1},{.57f,.43f,.62f,1},{.68f,.54f,.40f,1},{.40f,.51f,.69f,1}};
    return colors[index%6];
}
inline ImVec4 partition_color(const std::string& id){std::size_t hash=2166136261u;for(unsigned char c:id)hash=(hash^c)*16777619u;return partition_color(hash);}
class PartitionPreview {
public:
    PerspectiveOrbitCamera camera;
    int selected=0,cut=-1;
    bool show_halo=true,selected_halo_only=true;
    float opacity=.3f;
    ImVec4 bounds{};
    ~PartitionPreview(){reset();}
    void reset()noexcept;
    std::size_t bytes()const{return std::size_t(width_)*height_*8;}
    // Returns a changed integer cut; never mutates solver geometry.
    std::optional<std::pair<int,std::size_t>> draw(const workbench::PartitionPlan&,ImVec2 size);
private:
    GLuint fbo_=0,depth_=0,texture_=0,program_=0,vao_=0,vbo_=0;
    int width_=0,height_=0;
    bool dragging_camera_=false;
    void render(const workbench::PartitionPlan&,int width,int height,const glm::mat4& view,const glm::mat4& projection,const glm::mat4& model);
};
}
