#pragma once
#include "proportional_dock.hpp"
#include "native_imgui_style.hpp"
#include "run_console.hpp"
#include "parameter_inspector.hpp"
#include <GLFW/glfw3.h>
#include <cstdio>

namespace workbench {
// Layout only: no controller, solver, file-format or CUDA/GL resource access.
struct SevenRegionLayout {
    struct Dimensions {
        float left=.22f,right=.18f,records=.30f;
    } dimensions;
    inline static const std::string left_label=std::string(wave3d::ui::Icons::parameters)+u8" 参数配置###Wave3D.Seven.Parameters";
    inline static const std::string right_label=std::string(wave3d::ui::Icons::info)+u8" 显示控制###Wave3D.Seven.Status";
    inline static const char* left_name=left_label.c_str();
    inline static const char* right_name=right_label.c_str();
    inline static const std::string lower_left_label=std::string(wave3d::ui::Icons::info)+u8" 预留区域###Wave3D.LeftLower";
    inline static const char* lower_left_name=lower_left_label.c_str();
    static constexpr const char* center_name="Seven.Center###Wave3D.Seven.Center";
    inline static const std::string workspace_label=std::string(wave3d::ui::Icons::workspace)+u8" 工作区###Wave3D.Seven.Workspace";
    inline static const std::string records_label=std::string(wave3d::ui::Icons::records)+u8" 地震记录###Wave3D.Seven.Records";
    inline static const char* workspace_name=workspace_label.c_str();
    inline static const char* records_name=records_label.c_str();
    ProportionalDock outer;
    wave3d::ui::ParameterInspector parameter_inspector;
    std::function<void()> workspace_content;
    std::function<void()> render_controls;
    std::function<void()> records_content;
    std::function<void()> scientific_export;
    bool reset=false,about=false;
    ImGuiID outer_id=0;
    int requested_theme=-1;
    int minimum_client_width=0;
#ifdef WAVE3D_UI_DEV_TOOLS
    bool developer_tools=false,show_demo=false,show_style_editor=false;
#endif

    static void lock_leaf(ImGuiID id,bool structural=false){
        if(auto* node=ImGui::DockBuilderGetNode(id)){
            node->LocalFlags&=~(ImGuiDockNodeFlags_NoTabBar|ImGuiDockNodeFlags_HiddenTabBar|ImGuiDockNodeFlags_AutoHideTabBar);
            node->LocalFlags|=ImGuiDockNodeFlags_NoDockingSplit|ImGuiDockNodeFlags_NoDockingOverMe;
            if(structural)node->LocalFlags|=ImGuiDockNodeFlags_NoTabBar;
        }
    }
    static void restore_native_tab(const char* name){
        if(auto* window=ImGui::FindWindowByName(name))if(window->DockNode)lock_leaf(window->DockNode->ID);
    }
    static bool current_topology(const ImGuiDockNode* root){
        if(!root||!root->IsSplitNode()||root->SplitAxis!=ImGuiAxis_X)return false;
        const auto* left=root->ChildNodes[0];const auto* right=root->ChildNodes[1];
        return left->IsSplitNode()&&left->SplitAxis==ImGuiAxis_Y&&right->IsSplitNode()&&right->SplitAxis==ImGuiAxis_Y&&
            right->ChildNodes[0]->IsSplitNode()&&right->ChildNodes[0]->SplitAxis==ImGuiAxis_X;
    }
    Dimensions migrated_dimensions(const ImGuiDockNode* root)const{
        auto result=dimensions;
        // Read valid saved proportions once, before replacing the old tree.
        // Ignore degenerate geometry written by an older minimized window.
        if(root&&root->IsSplitNode()&&root->SplitAxis==ImGuiAxis_X&&root->Size.x>=800&&root->Size.y>=400){
            const auto* left=root->ChildNodes[0];const auto* rest=root->ChildNodes[1];
            const float total=left->SizeRef.x+rest->SizeRef.x;
            if(total>0)result.left=std::clamp(left->SizeRef.x/total,.12f,.45f);
            if(rest->IsSplitNode()&&rest->SplitAxis==ImGuiAxis_X){
                const float span=rest->ChildNodes[0]->SizeRef.x+rest->ChildNodes[1]->SizeRef.x;
                if(span>0)result.right=std::clamp((1-result.left)*rest->ChildNodes[1]->SizeRef.x/span,.10f,.35f);
            }
        }
        const auto old_views=ImHashStr("Seven.Views",0,ImHashStr(center_name));
        if(const auto* node=ImGui::DockBuilderGetNode(old_views);node&&node->IsSplitNode()&&node->SplitAxis==ImGuiAxis_Y){
            const float span=node->ChildNodes[0]->SizeRef.y+node->ChildNodes[1]->SizeRef.y;
            if(span>0)result.records=std::clamp(node->ChildNodes[1]->SizeRef.y/span,.15f,.60f);
        }
        return result;
    }
    void seed_outer(ImGuiID id,ImVec2 size,Dimensions initial){
        outer.reset();ImGui::DockBuilderRemoveNode(id);
        const auto old_views=ImHashStr("Seven.Views",0,ImHashStr(center_name));
        if(ImGui::DockBuilderGetNode(old_views))ImGui::DockBuilderRemoveNode(old_views);
        ImGui::DockBuilderAddNode(id,ImGuiDockNodeFlags_DockSpace);ImGui::DockBuilderSetNodeSize(id,size);
        auto right_area=id;
        auto left_top=ImGui::DockBuilderSplitNode(right_area,ImGuiDir_Left,initial.left,nullptr,&right_area);
        const auto left_bottom=ImGui::DockBuilderSplitNode(left_top,ImGuiDir_Down,initial.records,nullptr,&left_top);
        auto top=right_area;
        const auto records=ImGui::DockBuilderSplitNode(top,ImGuiDir_Down,initial.records,nullptr,&top);
        auto workspace=top;
        const auto status=ImGui::DockBuilderSplitNode(workspace,ImGuiDir_Right,initial.right/(1-initial.left),nullptr,&workspace);
        ImGui::DockBuilderDockWindow(left_name,left_top);ImGui::DockBuilderDockWindow(lower_left_name,left_bottom);
        ImGui::DockBuilderDockWindow(right_name,status);
        ImGui::DockBuilderDockWindow(workspace_name,workspace);ImGui::DockBuilderDockWindow(records_name,records);
        for(const auto leaf:{left_top,left_bottom,workspace,status,records})lock_leaf(leaf);
        ImGui::DockBuilderFinish(id);
    }
    void placeholder(const char* name,const char* text){
        wave3d::ui::Appearance::ChromeScope chrome;
        if(ImGui::Begin(name,nullptr,ImGuiWindowFlags_NoMove|ImGuiWindowFlags_NoCollapse)){
            wave3d::ui::Appearance::BodyScope body(chrome);ImGui::TextWrapped("%s",text);
        }
        ImGui::End();
    }
    void menu(){
        if(!ImGui::BeginMenuBar())return;
        if(ImGui::BeginMenu(u8"文件###Seven.File")){
            if(ImGui::MenuItem(u8"导出科研图…###Seven.ScientificExport",nullptr,false,bool(scientific_export)))scientific_export();
            if(ImGui::MenuItem(u8"退出###Seven.Exit"))glfwSetWindowShouldClose(glfwGetCurrentContext(),true);
            ImGui::EndMenu();
        }
        if(ImGui::BeginMenu(u8"视图###Seven.View")){
            if(ImGui::MenuItem(u8"重置区域布局###Seven.Reset"))reset=true;
            if(ImGui::BeginMenu(u8"界面主题###Seven.Appearance")){
                if(ImGui::MenuItem(u8"Lumix 参考样式###Seven.Lumix",nullptr,wave3d::ui::Appearance::selected==wave3d::ui::Appearance::Theme::Lumix))requested_theme=int(wave3d::ui::Appearance::Theme::Lumix);
                if(ImGui::MenuItem(u8"原生暗色（回退）###Seven.Native",nullptr,wave3d::ui::Appearance::selected==wave3d::ui::Appearance::Theme::NativeDark))requested_theme=int(wave3d::ui::Appearance::Theme::NativeDark);
                if(wave3d::ui::Appearance::save_failed)ImGui::TextDisabled("%s",u8"界面偏好未能保存");
                ImGui::EndMenu();
            }
#ifdef WAVE3D_UI_DEV_TOOLS
            if(developer_tools){
                ImGui::Separator();
                ImGui::MenuItem("ImGui Demo###Seven.Demo",nullptr,&show_demo);
                ImGui::MenuItem("ImGui Style Editor###Seven.StyleEditor",nullptr,&show_style_editor);
            }
#endif
            ImGui::EndMenu();
        }
        if(ImGui::BeginMenu(u8"帮助###Seven.Help")){
            if(ImGui::MenuItem(u8"关于###Seven.About"))about=true;
            ImGui::EndMenu();
        }
        const float menu_font=ImGui::GetFontSize();
        ImGui::PushFont(wave3d::ui::Fonts::numbers,wave3d::ui::Appearance::metrics.fps_font);
        char fps[48];std::snprintf(fps,sizeof(fps),"FPS:%.0f",double(ImGui::GetIO().Framerate));
        const float right=ImGui::GetWindowWidth()-ImGui::GetStyle().FramePadding.x;
        ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(),right-ImGui::CalcTextSize(fps).x));
        ImGui::SetCursorPosY(ImGui::GetCursorPosY()+std::max(0.f,(menu_font-ImGui::GetFontSize())*.5f));
        ImGui::TextUnformatted(fps);
        ImGui::PopFont();
        ImGui::EndMenuBar();
    }
    wave3d::ui::ConsoleAction draw(const wave3d::ui::ConsoleView& console={}){
        if(requested_theme>=0){wave3d::ui::Appearance::select(wave3d::ui::Appearance::Theme(requested_theme));requested_theme=-1;}
        wave3d::ui::ConsoleAction action=wave3d::ui::ConsoleAction::None;
        const auto* viewport=ImGui::GetMainViewport();
        if(glfwGetWindowAttrib(glfwGetCurrentContext(),GLFW_ICONIFIED)||viewport->WorkSize.x<2||viewport->WorkSize.y<2){
            const auto id=ImHashStr("Seven.Columns",0,ImHashStr("Seven.Host###Wave3D.Seven.Host"));
            if(ImGui::DockBuilderGetNode(id))ImGui::DockSpace(id,{0,0},ImGuiDockNodeFlags_KeepAliveOnly);
            return action;
        }
        const auto& style=ImGui::GetStyle();
        const auto console_size=wave3d::ui::console_sizes(console);
        const float workspace_minimum=std::ceil(console_size.minimum_content()+2*(style.WindowPadding.x+style.WindowBorderSize)+style.ScrollbarSize);
        const float parameter_minimum=wave3d::ui::ParameterInspector::minimum_width();
        const int client_minimum=std::max(960,int(std::ceil(workspace_minimum+parameter_minimum+wave3d::ui::Appearance::px(wave3d::ui::Appearance::metrics.minimum_panel.x)+2*style.DockingSeparatorSize)));
        if(client_minimum!=minimum_client_width){
            minimum_client_width=client_minimum;
            auto* window=glfwGetCurrentContext();glfwSetWindowSizeLimits(window,client_minimum,600,GLFW_DONT_CARE,GLFW_DONT_CARE);
            int width=0,height=0;glfwGetWindowSize(window,&width,&height);
            if(width<client_minimum)glfwSetWindowSize(window,client_minimum,height);
        }
        // GLFW enforces this for OS resizing. A DPI/font change may need one
        // event/frame to report the new client width; keep the old tree alive.
        if(viewport->WorkSize.x<client_minimum){
            const auto id=ImHashStr("Seven.Columns",0,ImHashStr("Seven.Host###Wave3D.Seven.Host"));
            if(ImGui::DockBuilderGetNode(id))ImGui::DockSpace(id,{0,0},ImGuiDockNodeFlags_KeepAliveOnly);
            return action;
        }
        const float footer_height=ImGui::GetTextLineHeight()+style.FramePadding.y*2;
        ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize,{wave3d::ui::Appearance::px(wave3d::ui::Appearance::metrics.minimum_panel.x),wave3d::ui::Appearance::px(wave3d::ui::Appearance::metrics.minimum_panel.y)});
        {
        wave3d::ui::Appearance::ChromeScope chrome;
        ImGui::SetNextWindowPos(viewport->WorkPos);ImGui::SetNextWindowSize(viewport->WorkSize);
        ImGui::SetNextWindowViewport(viewport->ID);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,{0,0});
        const auto host_flags=ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoMove|ImGuiWindowFlags_NoResize|
            ImGuiWindowFlags_NoDocking|ImGuiWindowFlags_NoSavedSettings|ImGuiWindowFlags_NoBringToFrontOnFocus|ImGuiWindowFlags_MenuBar;
        ImGui::Begin("Seven.Host###Wave3D.Seven.Host",nullptr,host_flags);ImGui::PopStyleVar();menu();
        outer_id=ImGui::GetID("Seven.Columns");
        const ImVec2 size{ImGui::GetContentRegionAvail().x,std::max(1.f,ImGui::GetContentRegionAvail().y-footer_height-style.ItemSpacing.y)};
        const bool rebuild=reset;reset=false;
        auto* root=ImGui::DockBuilderGetNode(outer_id);
        if(rebuild||!current_topology(root))seed_outer(outer_id,size,rebuild?dimensions:migrated_dimensions(root));
        for(const auto name:{left_name,lower_left_name,right_name,workspace_name,records_name})restore_native_tab(name);
        root=ImGui::DockBuilderGetNode(outer_id);
        outer.minimum_width(root->ChildNodes[1]->ChildNodes[0]->ChildNodes[0]->ID,workspace_minimum);
        outer.additional_minimum_width(root->ChildNodes[0]->ChildNodes[0]->ID,parameter_minimum);
        outer.prepare(root,size);outer.dock_space(root,size);
        outer.capture(ImGui::DockBuilderGetNode(outer_id));
        {
        wave3d::ui::Appearance::BodyScope body(chrome);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,style.FramePadding);
        if(ImGui::BeginChild("Seven.Footer",{0,footer_height},ImGuiChildFlags_Borders|ImGuiChildFlags_AlwaysUseWindowPadding,
            ImGuiWindowFlags_NoScrollbar|ImGuiWindowFlags_NoScrollWithMouse))wave3d::ui::draw_status(console);
        ImGui::EndChild();ImGui::PopStyleVar();
        }
        ImGui::End();
        }

        {
        wave3d::ui::Appearance::ChromeScope chrome;
        if(ImGui::Begin(left_name,nullptr,ImGuiWindowFlags_NoMove|ImGuiWindowFlags_NoCollapse|ImGuiWindowFlags_NoScrollbar|ImGuiWindowFlags_NoScrollWithMouse)){
            wave3d::ui::Appearance::BodyScope body(chrome);parameter_inspector.draw();
        }ImGui::End();
        }
        placeholder(lower_left_name,u8"功能位置预留");
        {
        wave3d::ui::Appearance::ChromeScope chrome;
        if(ImGui::Begin(right_name,nullptr,ImGuiWindowFlags_NoMove|ImGuiWindowFlags_NoCollapse)){
            wave3d::ui::Appearance::BodyScope body(chrome);if(render_controls)render_controls();
        }ImGui::End();
        }
        {
        wave3d::ui::Appearance::ChromeScope chrome;
        if(ImGui::Begin(workspace_name,nullptr,ImGuiWindowFlags_NoMove|ImGuiWindowFlags_NoCollapse)){
            wave3d::ui::Appearance::BodyScope body(chrome);
            action=wave3d::ui::draw_console(console);
            ImGui::Separator();if(workspace_content)workspace_content();
        }ImGui::End();
        }
        {
        wave3d::ui::Appearance::ChromeScope chrome;
        if(ImGui::Begin(records_name,nullptr,ImGuiWindowFlags_NoMove|ImGuiWindowFlags_NoCollapse)){
            wave3d::ui::Appearance::BodyScope body(chrome);if(records_content)records_content();
        }ImGui::End();
        }
        ImGui::PopStyleVar();
        if(about){ImGui::OpenPopup("Seven.About");about=false;}
        if(ImGui::BeginPopupModal("Seven.About",nullptr,ImGuiWindowFlags_AlwaysAutoResize)){
            if(wave3d::ui::Fonts::emphasis)ImGui::PushFont(wave3d::ui::Fonts::emphasis,wave3d::ui::Appearance::metrics.font);
            ImGui::TextUnformatted("Wave3D");if(wave3d::ui::Fonts::emphasis)ImGui::PopFont();
            ImGui::TextUnformatted(u8"Wave3D · Lumix 参考样式");
            if(ImGui::Button(u8"关闭###Seven.CloseAbout"))ImGui::CloseCurrentPopup();ImGui::EndPopup();
        }
#ifdef WAVE3D_UI_DEV_TOOLS
        if(developer_tools){
            if(show_demo)ImGui::ShowDemoWindow(&show_demo);
            if(show_style_editor){
                if(ImGui::Begin("ImGui Style Editor",&show_style_editor))ImGui::ShowStyleEditor();ImGui::End();
            }
        }
#endif
        return action;
    }
};
} // namespace workbench
