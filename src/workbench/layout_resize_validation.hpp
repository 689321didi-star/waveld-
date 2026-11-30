#pragma once
#include "imgui_internal.h"
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <vector>

namespace workbench {
// Measure the actual dock rectangles across window-system transitions. No
// solver/session or output files are needed for this layout regression.
template<class App>void validate_layout_resize(App& app,GLFWwindow* window){
    const auto require=[](bool value,const char* message){if(!value)throw std::runtime_error(message);};
    struct Split {ImGuiID id,first,second;int axis;float ratio;float first_size;};
    std::vector<Split> splits;std::size_t frames=0,checks=0;
    const auto start=std::chrono::steady_clock::now();
    ImVec2 mouse{-1000,-1000};bool down=false;auto& io=ImGui::GetIO();
    const auto frame=[&]{
        glfwPollEvents();ImGui_ImplOpenGL3_NewFrame();ImGui_ImplGlfw_NewFrame();
        io.AddFocusEvent(true);io.AddMousePosEvent(mouse.x,mouse.y);io.AddMouseButtonEvent(ImGuiMouseButton_Left,down);ImGui::NewFrame();
        int width=0,height=0;glfwGetFramebufferSize(window,&width,&height);app.draw(width,height);
        if(auto* panel=ImGui::FindWindowByName(AppUi::windowLabel(App::names[0]))){if(panel->Active&&!panel->SkipItems){
            const auto& r=app.initialization_bounds;
            require(r.x>=panel->InnerRect.Min.x&&r.z<=panel->InnerRect.Max.x+1&&r.w<=panel->InnerRect.Max.y+1,
                "Initialize model is outside the configuration footer");
            require(app.configuration_tabs[4].w<=r.y+1,"Vertical configuration tabs overlap Initialize model");}}
        require(app.header_bounds.within()&&app.controls_bounds.within(),"Presets menu or execution toolbar overflows after resize");
        for(bool enabled:app.controls_bounds.enabled)require(!enabled,"Uninitialized workspace has an enabled execution control");
        ImGui::Render();
        glViewport(0,0,width,height);glClear(GL_COLOR_BUFFER_BIT);ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());glfwSwapBuffers(window);++frames;
        require(std::chrono::steady_clock::now()-start<std::chrono::seconds(20),"Layout resize check exceeded its finite time budget");
    };
    const auto settle=[&]{for(int i=0;i<6;++i)frame();};
    const auto root=[&]{auto* panel=ImGui::FindWindowByName(AppUi::windowLabel(App::names[0]));
        require(panel&&panel->DockNode,"Missing configuration dock in resize check");auto* node=panel->DockNode;while(node->ParentNode)node=node->ParentNode;return node;};
    const auto snapshot=[&](auto&& self,ImGuiDockNode* node)->void{
        if(!node->IsSplitNode())return;auto* a=node->ChildNodes[0];auto* b=node->ChildNodes[1];const int axis=node->SplitAxis;
        splits.push_back({node->ID,a->ID,b->ID,axis,a->Size[axis]/(a->Size[axis]+b->Size[axis]),a->Size[axis]});self(self,a);self(self,b);
    };
    const auto check=[&]{for(const auto& s:splits){const auto* node=ImGui::DockBuilderGetNode(s.id);
        require(node&&node->ChildNodes[0]&&node->ChildNodes[1]&&node->ChildNodes[0]->ID==s.first&&node->ChildNodes[1]->ID==s.second,
            "Window resize rebuilt the dock topology");const auto* a=node->ChildNodes[0];const auto* b=node->ChildNodes[1];
        const float available=a->Size[s.axis]+b->Size[s.axis];
        const float error=std::abs(a->Size[s.axis]-available*s.ratio);
        if(error>2.5f){char message[256];std::snprintf(message,sizeof(message),"Dock proportions changed: layout=%d node=%u axis=%d expected=%.6f actual=%.6f error=%.2f px",
            app.layout,unsigned(s.id),s.axis,s.ratio,a->Size[s.axis]/available,error);throw std::runtime_error(message);}++checks;}
        const auto* sidebar=root()->ChildNodes[0];const auto* workspace=root()->ChildNodes[1];
        require(std::abs(sidebar->Size.x-(sidebar->Size.x+workspace->Size.x)/5.5f)<=2.5f,
            "Parameters/workspace width ratio differs from 1:4.5");
        require(!app.engine.ready()&&!app.shown_model()&&!app.background.busy(),"Resizing prepared simulation data");};
    glfwShowWindow(window);app.enter(AppScreen::SeisSim_3D);
    try{
        for(int layout=0;layout<4;++layout){
            glfwRestoreWindow(window);glfwSetWindowSize(window,1600,1000);app.layout=layout;app.reset_layout=true;settle();
            // The sidebar split is fixed; resizing and splitter drags must
            // retain 1:4.5 while the views' internal splitters remain usable.
            auto* node=root();auto* left=node->ChildNodes[0];const float old_width=left->Size.x;
            mouse={left->Pos.x+left->Size.x+ImGui::GetStyle().DockingSeparatorSize*.5f,node->Pos.y+node->Size.y*.5f};frame();
            down=true;frame();mouse.x-=50;frame();down=false;frame();mouse={-1000,-1000};settle();
            require(std::abs(root()->ChildNodes[0]->Size.x-old_width)<=1,"Fixed sidebar splitter accepted a drag");
            auto* view_area=root()->ChildNodes[1];
            if(auto* views=view_area;views->IsSplitNode()){
                auto* first=views->ChildNodes[0];const int axis=views->SplitAxis;const float old_size=first->Size[axis];
                mouse=first->Pos;mouse[axis]+=first->Size[axis]+ImGui::GetStyle().DockingSeparatorSize*.5f;
                mouse[1-axis]+=first->Size[1-axis]*.5f;frame();down=true;frame();mouse[axis]-=24;frame();down=false;frame();mouse={-1000,-1000};settle();
                require(std::abs(views->ChildNodes[0]->Size[axis]-old_size)>10,"Internal view splitter is unexpectedly locked");
            }
            splits.clear();snapshot(snapshot,root());
            for(int cycle=0;cycle<2;++cycle){
                glfwMaximizeWindow(window);settle();require(glfwGetWindowAttrib(window,GLFW_MAXIMIZED)!=0,"Resize fixture did not maximize");check();
                glfwRestoreWindow(window);settle();check();
                for(const std::array<int,2> size:{std::array<int,2>{960,720},std::array<int,2>{2000,1100},std::array<int,2>{1600,1000}}){
                    glfwSetWindowSize(window,size[0],size[1]);settle();check();}
            }
            // Actual GLFW fullscreen at the monitor's existing video mode.
            auto* monitor=glfwGetPrimaryMonitor();const auto* mode=glfwGetVideoMode(monitor);require(mode!=nullptr,"Missing fullscreen video mode");
            glfwSetWindowMonitor(window,monitor,0,0,mode->width,mode->height,mode->refreshRate);settle();check();
            glfwSetWindowMonitor(window,nullptr,100,100,1600,1000,GLFW_DONT_CARE);settle();check();
        }
        std::printf("Layout resize passed: %zu frames, %zu split checks; fixed sidebar/workspace 1:4.5, four presets, internal custom splitters, repeated maximize/restore, window resize and fullscreen/return; no session or output files\n",frames,checks);
    }catch(...){if(glfwGetWindowMonitor(window))glfwSetWindowMonitor(window,nullptr,100,100,1600,1000,GLFW_DONT_CARE);throw;}
}
}
