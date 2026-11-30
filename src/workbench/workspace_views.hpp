#pragma once
#include "workspace_view_geometry.hpp"
#include "workspace_render_settings.hpp"
#include "workbench_appearance.hpp"
#include "workbench_fonts.hpp"
#include "imgui_toggle.h"
#include "imgui_toggle_presets.h"
#include "imgui_toggle_palette.h"
#include <filesystem>
#include <fstream>
#include <functional>
#include <numeric>

namespace workbench {
struct WorkspaceViews {
    WorkspaceRenderSettings render;
    std::array<WorkspaceView,4> order{WorkspaceView::Volume,WorkspaceView::XY,WorkspaceView::XZ,WorkspaceView::YZ};
    WorkspaceView active=WorkspaceView::Volume;
    double main_fraction=.70;
    std::array<double,3> height_fraction{1./3,1./3,1./3};
    std::array<SliceCamera,3> slices;
    wave3d::graphics::PerspectiveOrbitCamera camera;
    std::array<double,3> observation{};
    bool observation_ready=false,show_markers=true,show_reference=true;
    std::optional<std::pair<bool,std::int64_t>> selected_marker;
    std::filesystem::path preferences;
    bool dirty=false;
    std::array<ViewRect,4> regions{};
    void load(const std::filesystem::path& path){
        preferences=path;std::ifstream in(path);std::string tag;int version=0,a=0;double fraction=0;std::array<double,3> heights{};std::array<int,4> ids{};
        if(!(in>>tag>>version>>fraction>>heights[0]>>heights[1]>>heights[2]>>ids[0]>>ids[1]>>ids[2]>>ids[3]>>a)||tag!="Wave3DWorkspaceViews"||(version!=1&&version!=2))return;
        auto sorted=ids;std::sort(sorted.begin(),sorted.end());if(sorted!=std::array<int,4>{0,1,2,3}||a<0||a>3||!std::isfinite(fraction)||fraction<=0||fraction>=1)return;
        double sum=0;for(double h:heights){if(!std::isfinite(h)||h<=0)return;sum+=h;}if(std::abs(sum-1)>1e-6)return;
        main_fraction=fraction;height_fraction=heights;active=WorkspaceView(a);for(int i=0;i<4;++i)order[i]=WorkspaceView(ids[i]);
        render={};
        if(version==2&&in>>tag&&tag=="Render"){
            std::array<bool*,5> flags{{&render.workspace,&render.views[0],&render.views[1],&render.views[2],&render.views[3]}};
            for(auto* flag:flags){std::string value;if(!(in>>value))break;if(value=="0"||value=="1")*flag=value=="1";}
        }
    }
    void save(){
        if(!dirty||preferences.empty())return;std::ofstream out(preferences,std::ios::trunc);out.precision(17);out<<"Wave3DWorkspaceViews 2 "<<main_fraction;for(auto h:height_fraction)out<<' '<<h;for(auto id:order)out<<' '<<int(id);out<<' '<<int(active)<<"\nRender "<<int(render.workspace);for(bool enabled:render.views)out<<' '<<int(enabled);out<<'\n';out.close();if(!out.fail())dirty=false;
    }
    void draw_render_controls(){
        ImGui::PushID("Workspace.RenderControls");bool toggled=false;
        if(ImGui::BeginTable("Properties",2,ImGuiTableFlags_SizingStretchProp)){
            ImGui::TableSetupColumn("Label",ImGuiTableColumnFlags_WidthStretch,2.f);
            ImGui::TableSetupColumn("Switch",ImGuiTableColumnFlags_WidthStretch,1.f);
            auto config=ImGuiTogglePresets::RectangleStyle();config.AnimationDuration=.1f;
            ImGuiTogglePalette on{},off{};
            on.Frame=on.FrameHover=ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive);on.Knob=on.KnobHover=ImGui::GetStyleColorVec4(ImGuiCol_Text);
            off.Frame=ImGui::GetStyleColorVec4(ImGuiCol_FrameBg);off.FrameHover=ImGui::GetStyleColorVec4(ImGuiCol_FrameBgHovered);off.Knob=off.KnobHover=ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled);
            config.On.Palette=&on;config.Off.Palette=&off;
            config.Size={wave3d::ui::Appearance::px(36),ImGui::GetFrameHeight()};
            const auto row=[&](const char* label,const char* id,bool& enabled,bool disabled){
                ImGui::TableNextRow();ImGui::TableNextColumn();ImGui::AlignTextToFramePadding();ImGui::TextUnformatted(label);ImGui::TableNextColumn();
                ImGui::BeginDisabled(disabled);if(ImGui::Toggle(id,&enabled,config))dirty=toggled=true;ImGui::EndDisabled();
            };
            row(u8"工作区渲染","##Workspace",render.workspace,false);
            const char* labels[]{"3D","XY","XZ","YZ"};
            for(int i=0;i<4;++i){ImGui::PushID(i);row(labels[i],"##View",render.views[i],!render.workspace);ImGui::PopID();}
            ImGui::EndTable();
        }
        ImGui::PopID();if(toggled)save();
    }
    void activate(WorkspaceView id){if(active!=id){active=id;dirty=true;}}
    void exchange(WorkspaceView id){for(int i=1;i<4;++i)if(order[i]==id){std::swap(order[0],order[i]);activate(id);dirty=true;break;}}
    void set_observation(const wave3d::Grid3D& g,const std::array<double,3>& point){const auto index=observation_indices(g,point);observation={index[0]*double(g.dx_m),index[1]*double(g.dy_m),index[2]*double(g.dz_m)};observation_ready=true;}
    void reset_camera(WorkspaceView id){if(id==WorkspaceView::Volume)camera={};else slices[int(id)-1]={};}
    void draw(const std::function<void(WorkspaceView)>& draw_view,const std::function<void(WorkspaceView,float)>& draw_position={}){
        using namespace wave3d::ui;const auto available=ImGui::GetContentRegionAvail();if(available.x<8||available.y<8)return;
        ImGui::PushID("Workspace.FourViews");ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,{0,0});
        if(ImGui::BeginChild("Container",available,ImGuiChildFlags_None,ImGuiWindowFlags_NoScrollbar|ImGuiWindowFlags_NoScrollWithMouse)){
            const auto base=ImGui::GetCursorScreenPos();const auto size=ImGui::GetContentRegionAvail();const float gap=std::min({Appearance::px(5),size.x*.02f,size.y*.1f});
            const float width=std::max(2.f,size.x-gap),minimum_main=std::min(Appearance::px(140),width*.45f),minimum_side=std::min(Appearance::px(100),width*.35f);
            const float main=std::clamp(float(width*main_fraction),minimum_main,width-minimum_side),side=width-main;
            const float usable=std::max(3.f,size.y-2*gap),minimum=std::min(Appearance::px(58),usable/3);
            std::array<float,3> heights{float(usable*height_fraction[0]),float(usable*height_fraction[1]),float(usable*height_fraction[2])};
            for(int i=0;i<3;++i)heights[i]=std::max(minimum,heights[i]);
            float extra=heights[0]+heights[1]+heights[2]-usable;if(extra>0){const float spare=usable-3*minimum;for(auto& h:heights)h=minimum+(spare>0?(h-minimum)*(usable-3*minimum)/(spare+extra):0);}
            std::array<ViewRect,4> slots{ViewRect{base,{main,size.y}},ViewRect{{base.x+main+gap,base.y},{side,heights[0]}},ViewRect{{base.x+main+gap,base.y+heights[0]+gap},{side,heights[1]}},ViewRect{{base.x+main+gap,base.y+heights[0]+heights[1]+2*gap},{side,heights[2]}}};
            const auto splitter=[&](const char* id,ViewRect rect,bool horizontal,int index){ImGui::SetCursorScreenPos(rect.min);ImGui::InvisibleButton(id,rect.size);const bool hovered=ImGui::IsItemHovered(),held=ImGui::IsItemActive();if(hovered||held)ImGui::SetMouseCursor(horizontal?ImGuiMouseCursor_ResizeEW:ImGuiMouseCursor_ResizeNS);ImGui::GetWindowDrawList()->AddRectFilled(rect.min,rect.max(),ImGui::GetColorU32(held?ImGuiCol_ButtonActive:ImGuiCol_Separator));
                if(held&&ImGui::IsMouseDragging(0)){if(horizontal)main_fraction=std::clamp(double((main+ImGui::GetIO().MouseDelta.x)/width),double(minimum_main/width),double(1-minimum_side/width));else{for(int j=0;j<3;++j)height_fraction[j]=heights[j]/usable;const float delta=std::clamp(ImGui::GetIO().MouseDelta.y,minimum-heights[index],heights[index+1]-minimum);height_fraction[index]=(heights[index]+delta)/usable;height_fraction[index+1]=(heights[index+1]-delta)/usable;height_fraction[2]=1-height_fraction[0]-height_fraction[1];}dirty=true;}if(ImGui::IsItemDeactivated())save();};
            splitter("MainSplit",{{base.x+main,base.y},{gap,size.y}},true,0);
            splitter("SideSplit0",{{base.x+main+gap,base.y+heights[0]},{side,gap}},false,0);splitter("SideSplit1",{{base.x+main+gap,base.y+heights[0]+gap+heights[1]},{side,gap}},false,1);
            for(int slot=0;slot<4;++slot){const auto id=order[slot];const auto box=slots[slot];regions[int(id)]=box;ImGui::SetCursorScreenPos(box.min);ImGui::PushID(int(id));
                if(ImGui::BeginChild("View",box.size,ImGuiChildFlags_None,ImGuiWindowFlags_NoScrollbar|ImGuiWindowFlags_NoScrollWithMouse)){
                    ImGui::PushFont(Fonts::body,Appearance::metrics.chrome_font);ImGui::SetCursorPos({Appearance::px(4),Appearance::px(1)});const auto title_at=ImGui::GetCursorScreenPos();const float title_height=ImGui::GetTextLineHeight();
                    const float name_width=ImGui::CalcTextSize(workspace_view_name(id)).x;
                    ImGui::InvisibleButton("Title",{id==WorkspaceView::Volume?std::max(1.f,box.size.x-Appearance::px(8)):name_width,title_height});
                    if(ImGui::IsItemHovered()&&ImGui::IsMouseClicked(0)){activate(id);if(!ImGui::GetIO().KeyShift&&ImGui::IsMouseDoubleClicked(0)&&order[0]!=id)exchange(id);}
                    const auto after=ImGui::GetCursorScreenPos();
                    ImGui::GetWindowDrawList()->AddText(title_at,ImGui::GetColorU32(ImGuiCol_Text),workspace_view_name(id));
                    if(id!=WorkspaceView::Volume&&draw_position){
                        const float start=title_at.x+name_width+Appearance::px(6);
                        ImGui::SetCursorScreenPos({start,title_at.y});
                        ImGui::PushClipRect(title_at,{box.max().x-Appearance::px(4),title_at.y+title_height},true);
                        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,{Appearance::px(3),0});
                        draw_position(id,std::max(1.f,box.max().x-Appearance::px(4)-start));
                        ImGui::PopStyleVar();ImGui::PopClipRect();
                    }
                    ImGui::PopFont();ImGui::SetCursorScreenPos(after);
                    ImGui::GetWindowDrawList()->AddLine({box.min.x,after.y},{box.max().x,after.y},ImGui::GetColorU32(ImGuiCol_Separator));
                    ImGui::SetCursorScreenPos({box.min.x+1,after.y+1});draw_view(id);
                }ImGui::EndChild();ImGui::PopID();}
        }ImGui::EndChild();ImGui::PopStyleVar();ImGui::PopID();
        if(dirty&&!ImGui::IsMouseDown(0))save();
    }
};
}
