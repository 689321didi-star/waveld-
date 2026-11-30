#pragma once
#include "workspace_views.hpp"
#include "graphics/gl.hpp"
#include <vector>
#include "wave3d/core/coordinates.hpp"

namespace workbench {
struct WorkspaceMarker {wave3d::PhysicalPoint3D point;bool source=false;std::int64_t id=0;};
inline void draw_workspace_orientation(ImDrawList* draw,const ViewRect& area,const wave3d::graphics::PerspectiveOrbitCamera& camera){
    namespace Appearance=wave3d::ui::Appearance;
    const float radius=Appearance::px(28),margin=Appearance::px(3),length=Appearance::px(17);
    if(area.size.x<2*radius+2*margin||area.size.y<2*radius+2*margin)return;
    const ImVec2 origin{area.max().x-margin-radius,area.max().y-margin-radius};
    const auto basis=camera.basis();
    // Equal physical unit axes through the SAME model transform as the volume.
    // Column-major GLM: X -> world X, Y -> world Z, Z -> -world Y.
    const auto model=camera.model_matrix({1,1,1});
    struct Axis {int id;glm::dvec3 view;};std::array<Axis,3> axes{};
    for(int i=0;i<3;++i){glm::dvec4 unit(0);unit[i]=1;const auto world=glm::dvec3(model*unit);
        axes[i]={i,{glm::dot(world,basis.right),-glm::dot(world,basis.up),glm::dot(world,basis.forward)}};}
    std::sort(axes.begin(),axes.end(),[](const Axis& a,const Axis& b){return a.view.z<b.view.z;});
    const ImU32 colors[]{IM_COL32(230,98,98,255),IM_COL32(110,197,125,255),IM_COL32(104,158,235,255)};
    const char* labels[]{"X","Y","Z"};
    draw->PushClipRect(area.min,area.max(),true);
    ImGui::PushFont(wave3d::ui::Fonts::body,Appearance::metrics.chrome_font);
    for(const auto& axis:axes){
        const ImVec2 delta{float(axis.view.x)*length,float(axis.view.y)*length};
        const float projected=std::hypot(delta.x,delta.y);const ImVec2 end{origin.x+delta.x,origin.y+delta.y};
        const auto color=colors[axis.id];
        if(projected>Appearance::px(3)){
            const float ux=delta.x/projected,uy=delta.y/projected,head=std::min(Appearance::px(4),projected*.4f);
            draw->AddLine(origin,end,color,Appearance::px(1.5f));
            draw->AddTriangleFilled(end,{end.x-ux*head-uy*head*.5f,end.y-uy*head+ux*head*.5f},{end.x-ux*head+uy*head*.5f,end.y-uy*head-ux*head*.5f},color);
        }else{
            // End-on positive axes: solid dot toward camera, ring away.
            if(axis.view.z>=0)draw->AddCircleFilled(end,Appearance::px(2.5f),color);
            else draw->AddCircle(end,Appearance::px(2.5f),color,12,Appearance::px(1));
        }
        const float ux=projected>Appearance::px(3)?delta.x/projected:1.f,uy=projected>Appearance::px(3)?delta.y/projected:0.f;
        const auto size=ImGui::CalcTextSize(labels[axis.id]);
        draw->AddText({end.x+ux*Appearance::px(4)-size.x*.5f,end.y+uy*Appearance::px(4)-size.y*.5f},color,labels[axis.id]);
    }
    draw->AddCircleFilled(origin,Appearance::px(1.8f),ImGui::GetColorU32(ImGuiCol_Text));
    ImGui::PopFont();
    draw->PopClipRect();
}
inline void draw_workspace_marker(ImDrawList* draw,ImVec2 at,bool source,bool projected,bool selected){
    const float scale=wave3d::ui::Appearance::scale,r=(source?4.f:2.6f)*scale;const auto accent=ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive);
    const ImU32 color=source?ImGui::ColorConvertFloat4ToU32(accent):IM_COL32(85,174,181,230);
    if(source){const ImVec2 a{at.x,at.y-r},b{at.x-r,at.y+r},c{at.x+r,at.y+r};if(projected)draw->AddTriangle(a,b,c,color,scale);else draw->AddTriangleFilled(a,b,c,color);}
    else if(projected)draw->AddCircle(at,r,color,10,scale);else draw->AddCircleFilled(at,r,color,10);
    if(selected)draw->AddCircle(at,r+2*scale,ImGui::GetColorU32(ImGuiCol_Text),16,scale);
}
inline void draw_slice_rulers(ImDrawList* draw,const SliceTransform& t,const std::array<double,2>& world_origin){
    const auto& r=t.rect;const auto end=r.max();const auto font=ImGui::GetFont();const float text_height=ImGui::GetFontSize();const auto color=ImGui::GetColorU32(ImGuiCol_TextDisabled);
    const float margin=wave3d::ui::Appearance::px(4);
    const auto p0=t.physical(r.min),p1=t.physical(end);
    for(int a=0;a<2;++a){const int coordinate=a?t.axes.vertical:t.axes.horizontal;const double offset=coordinate<2?world_origin[coordinate]:0;
        const double lower=std::min(p0[a],p1[a])+offset,upper=std::max(p0[a],p1[a])+offset,span=upper-lower;
        const float length=a?r.size.y:r.size.x;
        const auto sample=ruler_label(std::max(std::abs(lower),std::abs(upper)),ruler_step(span,3));
        const float label_size=a?text_height+8:ImGui::CalcTextSize(sample.c_str()).x+14;
        const double step=ruler_step(span,std::max(1,int(length/label_size)));double value=std::ceil(lower/step)*step;
        float previous=-1e9f;
        for(int i=0;i<128&&value<=upper+step*1e-8;++i,value+=step){const auto at=a?t.screen(t.center[0],value-offset):t.screen(value-offset,t.center[1]);const auto label=ruler_label(value,step);const auto size=font->CalcTextSizeA(text_height,1e6f,0,label.c_str());
            if(a){if(at.y<r.min.y+text_height+margin)continue;const float y=std::clamp(at.y-size.y*.5f,r.min.y,end.y-size.y);if(std::abs(y-previous)<text_height+3)continue;previous=y;draw->AddLine({r.min.x-3,at.y},{r.min.x,at.y},color);draw->AddText({r.min.x-6-size.x,y},color,label.c_str());}
            else{const float axis_width=ImGui::CalcTextSize("X").x;if(at.x+size.x*.5f>end.x-axis_width-margin)continue;const float x=std::clamp(at.x-size.x*.5f,r.min.x,end.x-size.x);if(x<previous+4)continue;previous=x+size.x;draw->AddLine({at.x,end.y},{at.x,end.y+3},color);draw->AddText({x,end.y+4},color,label.c_str());}}
    }
    const char* axes[]{"X","Y","Z"};draw->AddText({end.x-ImGui::CalcTextSize(axes[t.axes.horizontal]).x,end.y+4},ImGui::GetColorU32(ImGuiCol_Text),axes[t.axes.horizontal]);
    draw->AddText({r.min.x-6-ImGui::CalcTextSize(axes[t.axes.vertical]).x,r.min.y},ImGui::GetColorU32(ImGuiCol_Text),axes[t.axes.vertical]);
}
// Query overlays belong to this image's draw list, not a global tooltip or
// foreground window. Even a tiny secondary view cannot paint over its peers.
inline void draw_workspace_query(ImDrawList* draw,const ViewRect& rect,const std::vector<std::string>& lines,ImVec2 mouse){
    if(lines.empty()||rect.size.x<16||rect.size.y<16)return;
    const float padding=wave3d::ui::Appearance::px(4),line_height=ImGui::GetTextLineHeight();float width=0;
    for(const auto& line:lines)width=std::max(width,ImGui::CalcTextSize(line.c_str()).x);
    const ImVec2 size{std::min(rect.size.x-2,width+2*padding),std::min(rect.size.y-2,line_height*lines.size()+2*padding)};
    const ImVec2 at{std::clamp(mouse.x+padding*2,rect.min.x+1,rect.max().x-size.x-1),std::clamp(mouse.y+padding*2,rect.min.y+1,rect.max().y-size.y-1)};
    const ImVec2 end{at.x+size.x,at.y+size.y};draw->PushClipRect(rect.min,rect.max(),true);
    draw->AddRectFilled(at,end,ImGui::GetColorU32(ImGuiCol_PopupBg));draw->AddRect(at,end,ImGui::GetColorU32(ImGuiCol_Border));
    draw->PushClipRect({at.x+padding,at.y+padding},{end.x-padding,end.y-padding},true);float y=at.y+padding;
    for(const auto& line:lines){if(y+line_height>end.y-padding+.1f)break;draw->AddText({at.x+padding,y},ImGui::GetColorU32(ImGuiCol_Text),line.c_str());y+=line_height;}
    draw->PopClipRect();draw->PopClipRect();
}
inline void draw_slice_texture(ImDrawList* draw,const SliceTransform& t,GLuint texture){
    if(!texture)return;const int h=t.axes.horizontal,v=t.axes.vertical;
    const auto top=t.physical(t.rect.min),bottom=t.physical(t.rect.max());
    const double lx=std::max(0.,top[0]),hx=std::min(t.extent[h],bottom[0]),ly=std::max(0.,std::min(top[1],bottom[1])),hy=std::min(t.extent[v],std::max(top[1],bottom[1]));
    if(hx<lx||hy<ly)return;
    const auto a=t.screen(lx,t.down?ly:hy),b=t.screen(hx,t.down?hy:ly);
    const ImVec2 uv0{float(lx/t.extent[h]),float((t.down?ly:hy)/t.extent[v])},uv1{float(hx/t.extent[h]),float((t.down?hy:ly)/t.extent[v])};
    draw->AddImage(ImTextureRef(ImTextureID(texture)),a,b,uv0,uv1);
}
}
