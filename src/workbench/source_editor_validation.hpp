#pragma once

#include <sstream>

namespace workbench {

inline void validate_radiation_graphics_math(){
    namespace r=wave3d::ui::source_radiation;
    const auto check=[](bool ok){if(!ok)throw std::runtime_error("Source preview radiation convention mismatch");};
    const auto matches=[](double a,double b){return std::abs(a-b)<2e-8;};
    const auto rim=r::lower_hemisphere(0,1),pole=r::lower_hemisphere(0,0),east=r::lower_hemisphere(1,0);
    check((rim==r::Direction{0,1,0})&&(pole==r::Direction{0,0,1})&&(east==r::Direction{1,0,0}));
    const r::Components explosion{1,1,1,0,0,0},dc{0,0,0,1,0,0};
    const auto ne=r::lower_hemisphere(.5,.5),nw=r::lower_hemisphere(-.5,.5);
    check(matches(r::p_amplitude(explosion,ne),1)&&matches(r::p_amplitude(dc,east),0)&&
          r::p_amplitude(dc,ne)>0&&r::p_amplitude(dc,nw)<0);
    const r::Components reversed{0,0,0,-1,0,0};
    check(matches(r::p_amplitude(dc,ne),-r::p_amplitude(reversed,ne)));
    const r::Components tensile{1./3,1./3,1,0,0,0};
    check(matches(r::p_amplitude(tensile,pole),3*r::p_amplitude(tensile,east)));
    const auto point=[&](const r::Components& m,double u,double v){
        const auto p=r::hudson(m);
        check(matches(p.u,u)&&matches(p.v,v));
    };
    point(explosion,0,1);point({-1,-1,-1,0,0,0},0,-1);
    point(dc,0,0);point({1,-1,0,0,0,0},0,0);
    point({1,-.5,-.5,0,0,0},-1,0);point({-1,.5,.5,0,0,0},1,0);
    point({1,1,-1,0,0,0},4./3,1./3);
    point(tensile,-4./9,5./9);
    const auto f=r::fault_frame(0,30);
    check(matches(f.strike[1],1)&&matches(f.opening[0],.5)&&matches(f.opening[2],-std::sqrt(.75))&&
          matches(f.opening[0]*f.down_dip[0]+f.opening[2]*f.down_dip[2],0));
    check(!r::normalized({})&&!r::normalized({NAN,0,0,0,0,0}));
    std::printf("PASS source preview math: END/Lambert, P polarities, tensile normal and Hudson reference points\n");
}

// Exercises the production editor without depending on docking or toolbar geometry.
inline void validate_source_editor(GLFWwindow* window, const std::filesystem::path& captures) {
    namespace fs=std::filesystem;
    if(!captures.empty()&&(!fs::is_directory(captures)||fs::is_symlink(captures)))
        throw std::invalid_argument("Source editor capture directory must exist");

    validate_radiation_graphics_math();
    Config config;
    config.source_origin_time_s=.012;
    config.source_moment_nm={1e10,-2e10,3e10,-7e9,5e9,-3e9};
    const auto original=config.source_moment_nm;
    const auto model=wave3d::make_homogeneous_model(grid(config),config.material);
    int edits=0;
    const auto draw=[&](int mechanism,bool advanced,float width,const char* capture,bool operate=false){
        config.mechanism=mechanism;
        config.frequency=20;
        config.delay=.06;
        config.source_origin_time_s=.012;
        config.strike=mechanism==Tensile?125:30;
        config.source_dip=mechanism==Tensile?35:mechanism==Mixed?70:85;
        config.rake=mechanism==Mixed?8:0;
        config.tensile_angle_deg=12;
        wave3d::ui::SourceEditor editor;
        editor.config=&config;
        editor.material_model=&model;
        editor.model_available=true;
        editor.changed=[&]{++edits;};
        float height=0;
        ImVec2 button_center{-1000,-1000};
        const int frame_count=advanced?5:2;
        ImGuiWindow* preview=nullptr;
        const auto render=[&](int frame,ImVec2 mouse,bool down,const char* file,float wheel=0.f){
            glfwPollEvents();
            ImGui_ImplOpenGL3_NewFrame();
            ImGui_ImplGlfw_NewFrame();
            auto& io=ImGui::GetIO();
            io.AddFocusEvent(true);
            io.AddMousePosEvent(mouse.x,mouse.y);
            io.AddMouseButtonEvent(ImGuiMouseButton_Left,down);
            if(wheel)io.AddMouseWheelEvent(0,wheel);
            ImGui::NewFrame();
            ImGui::SetNextWindowPos({24,24},ImGuiCond_Always);
            ImGui::SetNextWindowSize({width,820},ImGuiCond_Always);
            ImGui::Begin(u8"震源配置###SourceEditorValidation",nullptr,ImGuiWindowFlags_NoSavedSettings|
                ImGuiWindowFlags_NoResize|ImGuiWindowFlags_NoCollapse|ImGuiWindowFlags_NoDocking);
            const float begin=ImGui::GetCursorPosY();
            if(advanced&&frame==4){
                config.frequency=24;
                config.delay=.045;
                config.source_origin_time_s=.021;
            }
            editor.draw();
            if(advanced&&frame==0){
                ImGui::PushID("Survey.Source");
                const bool found=GImGui->LastItemData.ID==ImGui::GetID("###PreviewDetails");
                ImGui::PopID();
                if(!found)throw std::runtime_error("Advanced configuration button was not rendered");
                button_center=GImGui->LastItemData.Rect.GetCenter();
            }
            height=ImGui::GetCursorPosY()-begin;
            const bool fits=ImGui::GetCurrentWindow()->DC.CursorMaxPos.x<=
                ImGui::GetWindowPos().x+ImGui::GetWindowWidth()+1;
            preview=ImGui::FindWindowByName(u8"震源预览###Source.PreviewWindow");
            const bool preview_open=preview&&preview->Active;
            ImGui::End();
            ImGui::Render();
            if(!fits)throw std::runtime_error("Source editor fields overflow horizontally");
            if(frame==frame_count-1){
                if(preview_open!=advanced||ImGui::GetTopMostPopupModal())
                    throw std::runtime_error("Modeless source preview did not match button interaction");
                if(editor.waveform.cached!=advanced)
                    throw std::runtime_error("STF preview must draw only inside the details window");
                if(advanced&&(editor.waveform.frequency!=24||editor.waveform.delay!=.045||
                    (config.source_kind==0&&editor.waveform.origin!=.021)))
                    throw std::runtime_error("Open preview did not follow live signal changes");
            }
            int w=0,h=0;
            glfwGetFramebufferSize(window,&w,&h);
            glViewport(0,0,w,h);
            glClearColor(.08f,.08f,.08f,1);
            glClear(GL_COLOR_BUFFER_BIT);
            ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
            if(file&&!captures.empty()){
                const auto path=captures/file;
                if(fs::exists(path)||!save_capture(path,w,h))
                    throw std::runtime_error("Cannot save source editor capture");
            }
            glfwSwapBuffers(window);
        };
        for(int frame=0;frame<frame_count;++frame)
            render(frame,button_center,advanced&&frame==2,frame==frame_count-1?capture:nullptr);
        if(advanced&&config.source_kind==0){
            namespace r=wave3d::ui::source_radiation;
            const auto actual=workbench::source(config,model).moment;
            const auto resolved=editor.resolve_preview();
            const auto components=[](const wave3d::SymmetricMomentTensor& m){
                return r::Components{m.m_xx_nm,m.m_yy_nm,m.m_zz_nm,m.m_xy_nm,m.m_xz_nm,m.m_yz_nm};};
            if(!resolved.tensor||components(actual)!=components(*resolved.tensor)||
               editor.mechanism_preview.sampled_tensor()!=*r::normalized(actual))
                throw std::runtime_error("Preview matrix, triptych and solver tensors differ");
            const auto* table=ImGui::TableFindByID(preview->GetID("RadiationViews"));
            if(!table||table->ColumnsCount!=3||preview->Pos.x<0||preview->Pos.y<0||
                preview->Pos.x+preview->Size.x>ImGui::GetMainViewport()->WorkSize.x+1||
                std::abs(table->Columns[0].WidthGiven-table->Columns[2].WidthGiven)>2)
                throw std::runtime_error("Triptych is outside its viewport or columns have different sizes");
            if(operate){
                const ImVec2 away{-1000,-1000};
                const auto activate=[&](const char* id,const char* file=nullptr){
                    ImGui::ActivateItemByID(preview->GetID(id));
                    render(5,away,false,nullptr);
                    render(5,away,false,file);
                };
                activate("###RadiationP",mechanism==Tensile?"tensile-p-amplitude.ppm":nullptr);
                if(editor.mechanism_preview.mode_index()!=1)throw std::runtime_error("P amplitude button did not switch mode");
                activate("###RadiationS",mechanism==Tensile?"tensile-s-amplitude.ppm":"mixed-s-amplitude.ppm");
                if(editor.mechanism_preview.mode_index()!=2)throw std::runtime_error("S amplitude button did not switch mode");
                activate("###RadiationPolarity");
                if(editor.mechanism_preview.mode_index()!=0)throw std::runtime_error("Polarity button did not switch back");

                const auto initial=editor.mechanism_preview.view_state();
                const ImVec2 point{(table->Columns[0].MinX+table->Columns[0].MaxX)*.5f,table->OuterRect.Min.y+110};
                render(5,point,false,nullptr);
                render(5,point,true,nullptr);
                const ImVec2 dragged{point.x+61,point.y+37};
                render(5,dragged,true,nullptr);
                render(5,dragged,false,nullptr);
                const auto orbit=editor.mechanism_preview.view_state();
                if(orbit[0]==initial[0]||orbit[1]==initial[1])throw std::runtime_error("Orbital drag did not update shared camera");
                render(5,dragged,false,nullptr,1);
                if(editor.mechanism_preview.view_state()[2]<=initial[2])throw std::runtime_error("Wheel did not zoom the actual 3D view");
                activate("###RadiationReset");
                if(editor.mechanism_preview.view_state()!=initial)throw std::runtime_error("Reset did not restore both 3D views");
                editor.material_model=nullptr;
                render(5,away,false,nullptr);
                if(editor.resolve_preview().tensor||
                   ImGui::TableFindByID(preview->GetID("RadiationViews"))->LastFrameActive==ImGui::GetFrameCount())
                    throw std::runtime_error("Tensile or mixed preview rendered a stale tensor without material");
            }
        }
        return height;
    };
    const auto iso=draw(Explosion,true,340,"explosion-preview.ppm");
    const auto dc=draw(DoubleCouple,true,340,"dc-preview.ppm");
    const auto tensile=draw(Tensile,true,400,"tensile-preview.ppm",true);
    const auto mixed=draw(Mixed,true,340,"mixed-preview.ppm",true);
    const auto full=draw(FullMomentTensor,false,340,"full-mt-main.ppm");
    const auto expanded=draw(FullMomentTensor,true,340,"full-mt-preview.ppm");
    config.source_kind=1;config.source[2]=0;
    (void)draw(FullMomentTensor,true,340,"surface-traction.ppm");
    config.source_kind=0;
    config.source[2]=150;
    const std::array<double,6> precise{123456789012.34567,-2e11,3e-29,-7.123456789012345e9,5e20,-3e9};
    auto& platform=ImGui::GetPlatformIO();
    const auto original_clipboard=platform.Platform_SetClipboardTextFn;
    static std::string clipboard;
    platform.Platform_SetClipboardTextFn=[](ImGuiContext*,const char* text){clipboard=text;};
    wave3d::ui::SourceEditor::exact_clipboard(precise);
    platform.Platform_SetClipboardTextFn=original_clipboard;
    std::istringstream copy(clipboard);
    const std::array<double,9> matrix{precise[0],precise[3],precise[4],precise[3],precise[1],precise[5],
        precise[4],precise[5],precise[2]};
    for(double expected:matrix){
        double read=0;
        if(!(copy>>read)||read!=expected)throw std::runtime_error("Exact END matrix clipboard round trip failed");
    }
    glfwSetWindowSize(window,960,720);
    (void)draw(DoubleCouple,true,340,"compact-preview.ppm");
    if(!(iso<tensile&&tensile<dc&&dc<mixed&&full<dc&&std::abs(full-expanded)<1.f)||
        config.source_moment_nm!=original||edits!=0)
        throw std::runtime_error("Source editor mechanism, popup, or draft preservation check failed");
    std::printf("PASS source editor: five mechanisms, same solver/preview tensor, three radiation modes, orbit/zoom/reset, live STF, surface load and compact viewport\n");
}

} // namespace workbench
