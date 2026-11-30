#pragma once
#ifdef WAVE3D_ENABLE_CUDA
#include "graphics/scalar_target.hpp"
#include "graphics/volume_output.hpp"
#include "wave3d/wave/elastic_wavefield.hpp"
#include "imgui_internal.h"
#include <array>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <limits>

namespace workbench {
// A short integration check of the actual UI/keyboard path. The eight solver
// steps only create a nonzero immutable fixture; no numerical baseline repeats.
template<class App>void validate_ui_alignment(App& app,GLFWwindow* window,const std::filesystem::path& captures={}){
    namespace fs=std::filesystem;using Clock=std::chrono::steady_clock;
    const auto require=[](bool value,const char* message){if(!value)throw std::runtime_error(message);};
    const auto started=Clock::now();const auto original_language=AppUi::currentLanguage();
    require(captures.empty()||(fs::is_directory(captures)&&!fs::is_symlink(captures)),"UI capture directory must already exist and not be a symlink");
    int original_width=0,original_height=0;glfwGetWindowSize(window,&original_width,&original_height);
    const auto directory=fs::temp_directory_path()/("wave3d-ui-alignment-"+std::to_string(started.time_since_epoch().count()));
    require(fs::create_directory(directory),"Cannot create an exclusive UI alignment fixture directory");
    const auto cleanup=[&]{AppUi::setLanguage(original_language,false);glfwSetWindowSize(window,original_width,original_height);
        require(fs::weakly_canonical(directory).parent_path()==fs::weakly_canonical(fs::temp_directory_path())&&!fs::is_symlink(directory)&&fs::is_empty(directory),
            "UI alignment fixture directory contains unexpected files");require(fs::remove(directory),"Cannot remove the empty UI alignment fixture directory");};
    std::size_t frames=0,preview_peak=0,display_peak=0;int auxiliary=0;
    bool focus_input=false,input_active=false,open_menu=false,close_menu=false,menu_visible=false,focus_traces=false,expected_background=false;
    char edit_text[64]="preserve original input";
    ImVec2 header_mouse{-1000,-1000};bool header_mouse_down=false;
    auto& io=ImGui::GetIO();
    const auto frame=[&]{
        glfwPollEvents();ImGui_ImplOpenGL3_NewFrame();ImGui_ImplGlfw_NewFrame();
        io.AddFocusEvent(true);io.AddMousePosEvent(header_mouse.x,header_mouse.y);io.AddMouseButtonEvent(ImGuiMouseButton_Left,header_mouse_down);ImGui::NewFrame();
        input_active=false;menu_visible=false;
        if(auxiliary){
            ImGui::SetNextWindowPos({30,85},ImGuiCond_Always);ImGui::SetNextWindowSize({460,110},ImGuiCond_Always);
            ImGui::Begin("UI alignment input guard###Wave3D.UiAlignmentGuard",nullptr,
                ImGuiWindowFlags_NoSavedSettings|ImGuiWindowFlags_NoDocking|ImGuiWindowFlags_NoCollapse);
            if(auxiliary==1){if(focus_input){ImGui::SetKeyboardFocusHere();focus_input=false;}
                ImGui::InputText("Fixture input",edit_text,sizeof(edit_text));input_active=ImGui::IsItemActive();}
            else{
                if(open_menu){ImGui::OpenPopup("Panels");open_menu=false;}
                if(close_menu){if(ImGui::BeginPopup("Panels")){ImGui::CloseCurrentPopup();ImGui::EndPopup();}close_menu=false;}
                else app.workspace_menu();
                menu_visible=ImGui::IsPopupOpen("Panels");
            }
            ImGui::End();
        }
        if(focus_traces){
            if(auto* trace=ImGui::FindWindowByName(AppUi::windowLabel(App::names[6]))){
                // FocusWindow deliberately does not immediately select a dock
                // tab in this ImGui version. Select the fixture's visible tab
                // before letting the real docking frame perform its layout.
                if(auto* node=trace->DockNode){node->SelectedTabId=trace->TabId;
                    if(node->TabBar)node->TabBar->SelectedTabId=node->TabBar->NextSelectedTabId=trace->TabId;}
                ImGui::SetWindowFocus(trace->Name);
            }
        }
        int width=0,height=0;glfwGetFramebufferSize(window,&width,&height);app.draw(width,height);
        if(app.screen==AppScreen::SeisSim_3D){const auto* panel=ImGui::FindWindowByName(AppUi::windowLabel(App::names[0]));
            if(panel&&panel->Active&&!panel->SkipItems){
                require(app.configuration_tabs[4].w<=panel->InnerRect.Max.y+.5f,"The last vertical configuration tab is clipped");
                const auto& footer=app.configuration_footer_bounds;
                for(int item=0;item<3;++item){const auto& r=footer[item];
                    require(r.x>=panel->InnerRect.Min.x-.5f&&r.z<=panel->InnerRect.Max.x+.5f&&r.w<=panel->InnerRect.Max.y+.5f,
                        "A configuration footer button is clipped");
                    require(std::abs(r.y-footer[0].y)<.5f&&std::abs(r.w-footer[0].w)<.5f&&std::abs((r.z-r.x)-(footer[0].z-footer[0].x))<.5f,
                        "Import/Clear/Initialize footer buttons have different sizes or baselines");
                    if(item)require(r.x>=footer[item-1].z,"Configuration footer buttons overlap");}
                require(std::abs(footer[2].z-panel->ContentRegionRect.Max.x)<1.5f,"Configuration footer is not right-aligned");}}
        if(app.screen==AppScreen::SeisSim_3D&&!app.controls_bounds.within()){
            const auto& b=app.controls_bounds;char message[320];
            std::snprintf(message,sizeof(message),"Second-row buttons/times overlap or progress is not the right half: buttons=%.2f times=[%.2f,%.2f] midpoint=%.2f progress=[%.2f,%.2f] right=%.2f",
                b.buttons_right,b.time_left,b.time_right,b.half,b.progress_left,b.progress_right,b.right);throw std::runtime_error(message);}
        if(app.screen==AppScreen::SeisSim_3D&&!app.header_bounds.within()){
            const auto& b=app.header_bounds;char message[320];
            std::snprintf(message,sizeof(message),"Workspace first-row menus/status overlap or lose right alignment: menus=%.2f status=[%.2f,%.2f] right=%.2f row=[%.2f,%.2f] statusY=[%.2f,%.2f]",
                b.menus_right,b.status_left,b.status_right,b.right_edge,b.top,b.bottom,b.status_top,b.status_bottom);throw std::runtime_error(message);}
        ImGui::Render();
        glViewport(0,0,width,height);glClear(GL_COLOR_BUFFER_BIT);ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());glfwSwapBuffers(window);++frames;
        preview_peak=std::max(preview_peak,app.trace_panel.cache_bytes());display_peak=std::max(display_peak,wave3d::graphics::ScalarTarget::all_bytes());
        require(preview_peak<=32ull*1024*1024,"UI alignment exceeded the 32 MiB trace preview budget");
        require(display_peak<=128ull*1024*1024,"UI alignment exceeded the 128 MiB explicit display budget");
        require(expected_background||!app.background.busy(),"A presentation shortcut unexpectedly started a model/session/file task");
        require(Clock::now()-started<std::chrono::seconds(5),"UI alignment validation exceeded its five-second finite frame budget");
    };
    const auto key=[&](ImGuiKey value,bool down){io.AddKeyEvent(value,down);frame();};
    const auto tap=[&](ImGuiKey value){key(value,true);key(value,false);};
    const auto bits=[](float value){std::uint32_t result=0;std::memcpy(&result,&value,sizeof(result));return result;};
    const auto click=[&](ImVec4 rect){header_mouse={(rect.x+rect.z)*.5f,(rect.y+rect.w)*.5f};
        header_mouse_down=true;frame();header_mouse_down=false;frame();header_mouse={-1000,-1000};};
    const auto capture=[&](const char* name){if(captures.empty())return;frame();frame();
        const auto path=captures/name;require(!fs::exists(path),"UI capture destination already exists");
        int width=0,height=0;glfwGetFramebufferSize(window,&width,&height);require(save_capture(path,width,height),"UI capture failed");};
    try{
        require(app.layout==0&&!app.engine.ready()&&!app.engine.model&&!app.engine.external_record&&app.engine.record.samples==0&&!app.can_start_run(),
            "Startup does not match Clear with the four-view default");
        app.enter(AppScreen::SeisSim_3D);frame();frame();frame();
        require(!app.background.busy()&&!app.shown_model()&&!app.engine.ready()&&!app.engine.stopped&&!app.can_start_run()&&
            wave3d::graphics::ScalarTarget::all_bytes()==0,"Entering the empty workspace generated a model/session or enabled Run");
        for(int item=0;item<6;++item){require(!app.controls_bounds.enabled[item],"An execution button is enabled before initialization");click(app.controls_bounds.buttons[item]);}
        tap(ImGuiKey_Space);tap(ImGuiKey_N);tap(ImGuiKey_C);
        require(!app.background.busy()&&!app.engine.ready()&&!app.shown_model(),"A disabled button/shortcut implicitly initialized a model");
        app.engine.draft.grid_limits.maximum_total=200000;
        click(app.header_bounds.presets_rect);require(app.header_bounds.presets_open,"Configuration presets menu did not open");
        click(app.preset_bounds[9]);frame();require(app.engine.draft.grid_limits.maximum_total==200000&&!app.initialization_enabled&&!app.engine.ready()&&!app.background.busy(),
            "A reference preset bypassed grid limits or initialized an out-of-budget grid");
        click(app.header_bounds.presets_rect);click(app.preset_bounds[2]);require(app.engine.draft.preset==2&&app.engine.draft.rx==16&&app.engine.pending&&!app.engine.ready()&&!app.background.busy()&&app.engine.draft.grid_limits.maximum_total==200000,
            "Preset did not fill a complete draft or initialized implicitly");
        app.engine.draft.frequency=0;frame();require(!app.initialization_enabled,"Incomplete source configuration enables Initialize model");
        app.engine.draft.frequency=20;frame();require(app.initialization_enabled,"Complete preset does not enable Initialize model");
        {const bool available=app.gpu.success;app.gpu.success=false;frame();require(app.initialization_enabled,"Valid form was greyed out by device state");app.gpu.success=available;}
        app.engine.draft.automatic_dt=false;app.engine.draft.dt_ms=100;frame();expected_background=true;click(app.initialization_bounds);
        for(int attempt=0;app.background.busy()&&attempt<240;++attempt)frame();expected_background=false;frame();
        require(!app.background.busy()&&!app.engine.ready()&&app.engine.error&&!app.can_start_run(),"Failed full CFL validation advertised READY or enabled Run");
        app.engine.draft.automatic_dt=true;app.engine.draft.dt_ms=.25f;
        std::array<ImGuiID,4> initial_docks{};
        for(int slot=0;slot<4;++slot){const auto* panel=ImGui::FindWindowByName(AppUi::windowLabel(App::names[slot+2]));
            require(panel&&panel->Active&&!panel->Hidden&&panel->DockId,"A default four-view panel is not visible");initial_docks[slot]=panel->DockId;}
        for(int a=0;a<4;++a)for(int b=a+1;b<4;++b)require(initial_docks[a]!=initial_docks[b],"Default workspace tabs views instead of showing four panels");
        app.enter(AppScreen::Intro0);app.enter(AppScreen::SeisSim_3D);frame();frame();
        require(!app.background.busy()&&!app.shown_model()&&!app.engine.ready()&&!app.can_start_run(),"Home/reentry repopulated the cleared workspace or enabled Run");
        app.engine.set_recovery_directory(directory);app.screen=AppScreen::SeisSim_3D;app.layout=0;app.reset_layout=true;app.testing_display=false;
        auto& config=app.engine.draft;config.nx=32;config.ny=24;config.nz=32;config.pml=6;config.steps=8;config.batch=1;config.preset=0;config.automatic_dt=false;config.dt_ms=.25f;
        config.source[0]=155.125;config.source[1]=115.25;config.source[2]=90.5;
        config.rx=8;config.ry=1;config.receiver_origin[0]=145;config.receiver_origin[1]=115.25;config.receiver_origin[2]=90.5;config.receiver_spacing[0]=3;
        frame();expected_background=true;click(app.initialization_bounds);
        for(int attempt=0;app.background.busy()&&attempt<240;++attempt)frame();expected_background=false;frame();
        require(app.engine.ready()&&!app.engine.error&&!app.engine.running&&app.engine.steps_done==0&&app.can_start_run()&&!app.can_stop_run()&&
            !app.controls_bounds.enabled[4]&&std::strcmp(app.workspace_status(),"READY")==0,"Initialize model did not enter READY with Stop disabled");
        for(int step=0;step<8;++step)app.engine.tick(true);app.engine.running=false;
        app.engine.running=true;frame();require(app.initialization_enabled,"Valid form was greyed out by running state");app.engine.running=false;frame();
        require(app.engine.finished()&&app.reset_needed()&&!app.can_start_run()&&std::strcmp(app.workspace_status(),"COMPLETE")==0,"Completed UI state does not require Reset before Run");
        {App setup(app.gpu);require(!setup.can_start_run()&&std::strcmp(setup.workspace_status(),"SETUP")==0&&!setup.engine.ready(),"Empty UI state enables Run before initialization");}
        // Populate both unit references before fixing display-only sentinels.
        frame();frame();app.select_component(4);frame();app.select_component(2);frame();
        // Check the textures actually submitted by all three slice panels,
        // rather than only the layout planner or a standalone extraction.
        for(int slot=0;slot<3;++slot){
            const auto& grid=app.engine.solver()->grid();const wave3d::VolumeLayout source{grid.nx,grid.ny,grid.nz};
            const auto shape=wave3d::graphics::bounded_slice_layout(source,slot==0?1:slot==1?2:0);
            require(app.views[slot]&&app.views[slot]->wave_texture(),"A native slice has no displayed texture");
            GLint saved=0,width=0,height=0,minimum=0,magnification=0;glGetIntegerv(GL_TEXTURE_BINDING_2D,&saved);
            glBindTexture(GL_TEXTURE_2D,app.views[slot]->wave_texture());
            glGetTexLevelParameteriv(GL_TEXTURE_2D,0,GL_TEXTURE_WIDTH,&width);glGetTexLevelParameteriv(GL_TEXTURE_2D,0,GL_TEXTURE_HEIGHT,&height);
            glGetTexParameteriv(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,&minimum);glGetTexParameteriv(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,&magnification);
            glBindTexture(GL_TEXTURE_2D,GLuint(saved));
            require(width==int(shape.nx)&&height==int(shape.ny)&&minimum==GL_LINEAR&&magnification==GL_LINEAR,
                "The visible slice lost its native grid dimensions or linear magnification");
            require(app.views[slot]->display_bytes()==shape.cells()*20+4,"The native slice retains a hidden fixed-size allocation");
        }
        app.gain=3.125f;app.opacity=.375f;app.automatic=false;app.hold=true;
        app.unit_manual[0]=.004375f;app.unit_manual[1]=1234.f;app.manual_range=app.unit_manual[0];
        app.unit_peaks[0]=2*std::max(app.statistics[0],1.f)+1;app.unit_peaks[1]=2*std::max(app.statistics[1],1.f)+1;app.peak=app.unit_peaks[0];
        const std::array<float,2> manual{app.unit_manual[0],app.unit_manual[1]},held{app.unit_peaks[0],app.unit_peaks[1]};
        const auto preserved_appearance=[&]{const int unit=app.component==4;
            require(bits(app.gain)==bits(3.125f)&&bits(app.opacity)==bits(.375f)&&!app.automatic&&app.hold,
                "A color/component shortcut changed gain, opacity or amplitude-reference mode");
            for(int i=0;i<2;++i)require(bits(app.unit_manual[i])==bits(manual[i])&&bits(app.unit_peaks[i])==bits(held[i]),"A display shortcut changed saved unit scales or held peaks");
            require(bits(app.manual_range)==bits(manual[unit])&&bits(app.peak)==bits(held[unit]),"A component switch did not retain its unit's manual scale/held peak");
        };
        const auto revision=app.engine.revision,steps=app.engine.steps_done;const auto samples=app.engine.record.samples;
        const double dt=app.engine.record.dt,first=record_first_time(app.engine.record);const auto positions=app.engine.record.positions;
        const auto source=app.engine.record.source.physical_location;const std::array<double,3> draft_source{config.source[0],config.source[1],config.source[2]};
        const std::array<float,3> slice_positions{app.slices[0],app.slices[1],app.slices[2]};const auto failures=app.preview_failures;
        const auto raw_hash=[&]{std::uint64_t hash=1469598103934665603ull;bool nonzero=false;
            for(int c=0;c<3;++c)for(std::size_t r=0;r<app.engine.record.positions.size();++r)for(std::size_t s=0;s<app.engine.record.samples;++s){
                const float value=record_sample(app.engine.record,c,r,s);hash^=bits(value);hash*=1099511628211ull;nonzero|=value!=0;}
            require(nonzero,"The UI alignment fixture did not produce a nonzero receiver sample");return hash;};
        wave3d::ElasticWavefield snapshot(app.engine.solver()->grid());
        const auto field_hash=[&]{app.engine.solver()->download_wavefield(snapshot);std::uint64_t hash=1469598103934665603ull;
            const std::vector<float>* fields[]{&snapshot.vx_m_s,&snapshot.vy_m_s,&snapshot.vz_m_s,&snapshot.sxx_pa,&snapshot.syy_pa,&snapshot.szz_pa,&snapshot.sxy_pa,&snapshot.sxz_pa,&snapshot.syz_pa};
            for(const auto* field:fields)for(const float value:*field){hash^=bits(value);hash*=1099511628211ull;}return hash;};
        const auto original_raw=raw_hash(),original_fields=field_hash();
        const auto click_header=[&](ImVec4 rect){header_mouse={(rect.x+rect.z)*.5f,(rect.y+rect.w)*.5f};
            header_mouse_down=true;frame();header_mouse_down=false;frame();header_mouse={-1000,-1000};};
        // Tab items use AllowOverlap: establish real hover before pressing.
        const auto click_sidebar_tab=[&](ImVec4 rect){header_mouse={(rect.x+rect.z)*.5f,(rect.y+rect.w)*.5f};frame();click_header(rect);frame();};
        const auto scroll_sidebar=[&](float amount){
            auto* context=ImGui::GetCurrentContext();
            for(auto* child:context->Windows)if(child->Active&&std::strstr(child->Name,"/Configuration content_")){
                ImGui::SetScrollY(child,amount<0?0:child->Scroll.y+amount);break;}
            header_mouse={-1000,-1000};frame();frame();};
        require(!app.controls_bounds.enabled[1]&&!app.controls_bounds.enabled[2]&&!app.controls_bounds.enabled[3]&&app.controls_bounds.enabled[4],
            "Completed toolbar enables Run/Continue/Step or hides Reset");
        // Select the actual parameter dock tab before clicking the five sidebar pages.
        if(auto* panel=ImGui::FindWindowByName(AppUi::windowLabel(App::names[0]))){
            if(auto* node=panel->DockNode){node->SelectedTabId=panel->TabId;
                if(node->TabBar)node->TabBar->SelectedTabId=node->TabBar->NextSelectedTabId=panel->TabId;}}
        frame();frame();
        {const auto* panel=ImGui::FindWindowByName(AppUi::windowLabel(App::names[0]));
            require(panel&&panel->DockNode&&(panel->DockNode->LocalFlags&ImGuiDockNodeFlags_NoTabBar),"Configuration still has the old horizontal dock tabs");
            for(int page=0;page<5;++page){const auto& r=app.configuration_tabs[page];require(r.w-r.y>r.z-r.x,"Configuration navigation text is not arranged vertically");}
            for(int old:{1,7}){const auto* legacy=ImGui::FindWindowByName(AppUi::windowLabel(App::names[old]));
                require(!legacy||!legacy->Active,"An old Display/Current parameters dock window is still active");}}
        for(int page=0;page<5;++page){click_header(app.configuration_tabs[page]);require(app.configuration_page==page,"A vertical configuration tab did not select its page");}
        click_header(app.configuration_tabs[0]);frame();click_sidebar_tab(app.model_configuration_bounds.tabs[1]);
        {const auto draft=app.engine.draft;const auto staged_model=app.engine.model;const auto model_path=app.engine.model_path;
            const bool pending=app.engine.pending,imported=app.engine.imported;const auto model_revision=app.engine.revision;
            app.engine.draft.grid_limits=GridLimits{};app.engine.draft.pml=12;frame();
            const auto& form=app.model_configuration_bounds;
            require(form.materials_available&&form.points==std::uint64_t(app.engine.draft.nx)*app.engine.draft.ny*app.engine.draft.nz&&form.maximum==52698468,
                "Model form did not expose physical points, the default boundary ceiling and the material editor");
            for(int axis=1;axis<3;++axis)require(std::abs(form.axes[axis].x-form.axes[0].x)<1&&form.axes[axis].y>=form.axes[axis-1].w,
                "Model X/Y/Z inputs are not stacked vertically");
            require(form.budget_button.w<=form.progress.y&&form.progress.w<form.axes[0].y&&form.total_points.x>=form.axes[0].z&&
                std::abs(form.progress.x-form.region_left)<1&&std::abs(form.progress.z-form.region_right)<1,
                "Grid budget button/bar/point summary do not follow the requested layout");
            const auto span=configured_grid_extents(app.engine.draft);
            require(form.extents==span,"Model physical size does not follow the current grid and spacing");
            capture("model-grid.ppm");
            for(int tab=0;tab<3;++tab){click_sidebar_tab(app.model_configuration_bounds.tabs[tab]);
                require(app.model_configuration_bounds.selected_tab==tab,"A model grid/material/boundary tab is unreachable");}
            const bool free_top=app.engine.draft.free_top;
            click_header(app.model_configuration_bounds.free_top);
            require(app.engine.draft.free_top!=free_top&&app.engine.revision==model_revision,"Boundary tab did not stage a free-top edit independently");
            click_header(app.model_configuration_bounds.free_top);capture("model-boundary.ppm");
            click_sidebar_tab(app.model_configuration_bounds.tabs[1]);
            app.engine.draft.free_top=false;frame();require(app.model_configuration_bounds.maximum==50794158,"Model ceiling ignored the top boundary");
            app.engine.draft.grid_limits.maximum_total=200000;frame();require(app.model_configuration_bounds.maximum==200000,"Model ceiling ignored the configured total limit");
            const auto budget_input=app.engine.draft;click_header(app.model_configuration_bounds.budget_button);
            require(app.grid_budget_measured&&app.model_configuration_bounds.maximum>0&&app.model_configuration_bounds.maximum<=200000&&
                app.grid_memory_budget.solver_bytes<=app.grid_memory_budget.solver_budget_bytes&&app.engine.revision==model_revision&&
                app.engine.draft.nx==budget_input.nx&&app.engine.draft.ny==budget_input.ny&&app.engine.draft.nz==budget_input.nz,
                "VRAM budget action changed geometry/session or exceeded the resource allowance");
            capture("model-grid-budget.ppm");
            app.engine.draft=draft;set_spacing_preserving_indices(app.engine.draft,20);frame();click_header(app.model_configuration_bounds.actions[1]);
            require(app.engine.ready()&&app.engine.revision==model_revision&&app.engine.pending&&!app.engine.model&&!app.engine.imported&&
                app.engine.draft.nx==Config{}.nx&&app.engine.draft.frequency==draft.frequency&&app.engine.draft.rx==draft.rx&&
                app.engine.draft.steps==draft.steps&&app.engine.draft.output_sampling.target_samples==draft.output_sampling.target_samples,
                "Model-only clear lost the active session, other configuration or retained the staged model");
            for(int axis=0;axis<3;++axis)require(app.engine.draft.source[axis]/app.engine.draft.spacing==draft.source[axis]/draft.spacing&&
                app.engine.draft.receiver_origin[axis]/app.engine.draft.spacing==draft.receiver_origin[axis]/draft.spacing,
                "Model-only clear moved source/receiver grid indices when restoring spacing");
            require(raw_hash()==original_raw&&field_hash()==original_fields,"Model-only clear changed native records or nine fields");
            app.engine.draft=draft;app.engine.model=staged_model;app.engine.model_path=model_path;app.engine.pending=pending;app.engine.imported=imported;frame();}
        {const auto draft=app.engine.draft;const auto staged=app.engine.model;const auto path=app.engine.model_path;
            const bool pending=app.engine.pending,imported=app.engine.imported;const auto material_revision=app.engine.revision;
            click_sidebar_tab(app.model_configuration_bounds.tabs[0]);
            app.engine.imported=false;app.engine.draft.custom_model=true;app.engine.draft.regions.clear();app.new_region_shape=1;
            app.material_definition_changed();frame();
            require(app.material_editor_bounds.visible,"The model/material editor is not rendered");
            click_header(app.material_editor_bounds.add);
            require(app.engine.draft.regions.size()==1&&app.engine.draft.regions[0].shape==RegionShape::Box&&app.engine.pending&&app.engine.revision==material_revision,
                "Add body did not stage a box without rebuilding the active solver");
            capture("custom-model.ppm");
            app.engine.draft.regions[0].top.vs_m_s=0;frame();require(!app.initialization_enabled,"Invalid custom material enabled Initialize");
            app.engine.draft.regions[0].top=app.engine.draft.layer;app.engine.draft.regions[0].gradient=true;frame();scroll_sidebar(450);capture("custom-geometry.ppm");
            app.engine.draft=draft;app.engine.model=staged;app.engine.model_path=path;app.engine.pending=pending;app.engine.imported=imported;scroll_sidebar(-1);
            require(app.engine.revision==material_revision&&raw_hash()==original_raw&&field_hash()==original_fields,"Custom material editing changed the active solver or native samples");}
        {const auto draft=app.engine.draft;const bool pending=app.engine.pending;const auto sidebar_revision=app.engine.revision;
            click_header(app.configuration_tabs[1]);frame();click_sidebar_tab(app.sidebar_bounds.survey_tabs[0]);
            scroll_sidebar(-1);
            const int counts[]{draft.nx,draft.ny,draft.nz};
            for(int axis=0;axis<3;++axis){const auto r=app.sidebar_bounds.source_sliders[axis];
                require(app.sidebar_bounds.source_slider_max[axis]==counts[axis]-1,"Source slider maximum is not the last valid grid index");
                header_mouse={r.x+10,(r.y+r.w)*.5f};frame();header_mouse_down=true;frame();
                header_mouse={r.x+(r.z-r.x)*(.25f+.17f*axis),(r.y+r.w)*.5f};frame();header_mouse_down=false;frame();
                const double index=app.engine.draft.source[axis]/app.engine.draft.spacing;
                require(index>=0&&index<=counts[axis]-1&&app.engine.draft.source[axis]!=draft.source[axis]&&app.engine.pending&&app.engine.revision==sidebar_revision,
                    "Dragging a source axis did not stage a bounded coordinate independently of the solver");}
            header_mouse={-1000,-1000};app.engine.draft.nx+=3;app.engine.draft.ny+=4;app.engine.draft.nz+=5;frame();
            require(app.sidebar_bounds.source_slider_max[0]==draft.nx+2&&app.sidebar_bounds.source_slider_max[1]==draft.ny+3&&app.sidebar_bounds.source_slider_max[2]==draft.nz+4,
                "Source slider bounds did not follow edited grid counts");
            app.engine.draft=draft;app.engine.pending=pending;frame();click_header(app.sidebar_bounds.source_center);
            require(app.engine.draft.source[0]==(draft.nx-1)*draft.spacing*.5&&app.engine.draft.source[1]==(draft.ny-1)*draft.spacing*.5&&
                app.engine.draft.source[2]==draft.source[2]&&app.engine.pending&&app.engine.revision==sidebar_revision,
                "Sidebar source centering moved depth or rebuilt the active session");
            for(int axis=0;axis<3;++axis)require(app.engine.draft.receiver_origin[axis]==draft.receiver_origin[axis],"Sidebar source centering moved the receivers");
            app.engine.draft=draft;app.engine.pending=pending;scroll_sidebar(-1);
            app.testing_display=true;app.fold=1;frame();app.testing_display=false;capture("source.ppm");
            for(int tab=0;tab<3;++tab){click_sidebar_tab(app.sidebar_bounds.survey_tabs[tab]);
                require(app.sidebar_bounds.selected_survey_tab==tab,"A combined source/receiver/shot tab is unreachable");
                if(tab==1)capture("receivers.ppm");}
            click_header(app.configuration_tabs[2]);frame();capture("run.ppm");
            for(int tab=0;tab<2;++tab){click_sidebar_tab(app.sidebar_bounds.run_tabs[tab]);
                if(tab==1)capture("preflight.ppm");
                if(app.sidebar_bounds.selected_run_tab!=tab){const auto r=app.sidebar_bounds.run_tabs[tab];char error[512];const auto* context=ImGui::GetCurrentContext();
                    std::snprintf(error,sizeof(error),"Sidebar run tab unreachable: requested=%d active=%d page=%d rect=%.1f,%.1f,%.1f,%.1f mouse=%.1f,%.1f hovered=%s active_id=%u",tab,app.sidebar_bounds.selected_run_tab,app.configuration_page,double(r.x),double(r.y),double(r.z),double(r.w),double(io.MousePos.x),double(io.MousePos.y),context->HoveredWindow?context->HoveredWindow->Name:"none",context->ActiveId);throw std::runtime_error(error);}}
            click_header(app.configuration_tabs[3]);frame();capture("display.ppm");
            for(int tab=0;tab<3;++tab){click_sidebar_tab(app.sidebar_bounds.display_tabs[tab]);
                require(app.sidebar_bounds.selected_display_tab==tab,"A wavefield/material/view display tab is unreachable");
                if(tab==1)capture("display-material.ppm");
                if(tab==2)capture("display-view.ppm");}
            click_header(app.configuration_tabs[4]);frame();
            for(int tab=0;tab<3;++tab){click_sidebar_tab(app.sidebar_bounds.export_tabs[tab]);
                require(app.sidebar_bounds.selected_export_tab==tab,"A sidebar record/model/configuration export tab is unreachable");}
            click_sidebar_tab(app.sidebar_bounds.export_tabs[0]);
            require(app.sidebar_bounds.record_export_enabled,"Native captured records are not available in sidebar export");
            capture("export.ppm");
            for(int format=0;format<4;++format){app.sidebar_record_format=format;frame();}
            require(app.engine.revision==sidebar_revision&&raw_hash()==original_raw&&field_hash()==original_fields,
                "Sidebar pages or format previews changed the active session, native samples or nine fields");}
        click_header(app.controls_bounds.buttons[5]);require(ImGui::IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopupId),"Export did not open its format menu");
        tap(ImGuiKey_Escape);frame();
        click_header(app.header_bounds.appearance_rect);
        require(app.header_bounds.appearance_open&&!app.header_bounds.workspace_open,"The real Appearance menu did not open from the first row");
        {const auto before=app.palette;tap(ImGuiKey_Q);require(app.palette==before,"A color shortcut escaped the open Appearance menu guard");}
        tap(ImGuiKey_Escape);frame();require(!app.header_bounds.appearance_open,"Escape did not close the Appearance menu");
        click_header(app.header_bounds.workspace_rect);
        require(app.header_bounds.workspace_open&&!app.header_bounds.appearance_open,"The real Workspace menu did not open from the first row");
        tap(ImGuiKey_Escape);frame();require(!app.header_bounds.workspace_open,"Escape did not close the Workspace menu");
        const int wave_count=app.packed_count(Seismic::wavePaletteNames),material_count=app.packed_count(material_palette_names);
        app.palette=wave_count-1;tap(ImGuiKey_Q);require(app.palette==0,"Q did not cycle/wrap the wave palette");preserved_appearance();
        key(ImGuiKey(ImGuiMod_Shift),true);tap(ImGuiKey_Q);require(app.palette==wave_count-1,"Shift+Q did not reverse the wave palette");key(ImGuiKey(ImGuiMod_Shift),false);preserved_appearance();
        app.material_options.palette=material_count-1;tap(ImGuiKey_E);require(app.material_options.palette==0,"E did not cycle/wrap the material palette");
        key(ImGuiKey(ImGuiMod_Shift),true);tap(ImGuiKey_E);require(app.material_options.palette==material_count-1,"Shift+E did not reverse the material palette");key(ImGuiKey(ImGuiMod_Shift),false);preserved_appearance();
        constexpr int components[]{2,0,1,3,4};
        for(int at=1;at<=5;++at){tap(ImGuiKey_W);require(app.component==components[at%5],"W did not follow the declared wave-component order");preserved_appearance();}
        key(ImGuiKey(ImGuiMod_Shift),true);
        for(int at=4;at>=0;--at){tap(ImGuiKey_W);require(app.component==components[at],"Shift+W did not reverse the wave-component order");preserved_appearance();}
        key(ImGuiKey(ImGuiMod_Shift),false);
        for(const auto modifier:{ImGuiMod_Ctrl,ImGuiMod_Alt}){
            const int palette=app.palette;key(ImGuiKey(modifier),true);tap(ImGuiKey_Q);require(app.palette==palette,"Ctrl/Alt Q leaked into a bare-key application shortcut");key(ImGuiKey(modifier),false);
        }
        auxiliary=1;focus_input=true;frame();frame();require(input_active,"The real InputText did not become active for the shortcut guard test");
        {const int palette=app.palette;tap(ImGuiKey_Q);require(input_active&&app.palette==palette,"Q changed presentation while a real text editor was active");}
        require(std::strcmp(edit_text,"preserve original input")==0,"The input-guard fixture altered its original edit text");tap(ImGuiKey_Escape);auxiliary=0;frame();
        auxiliary=2;open_menu=true;frame();frame();require(menu_visible,"The actual workspace menu did not open for the popup shortcut guard test");
        {const int palette=app.palette;tap(ImGuiKey_Q);require(menu_visible&&app.palette==palette,"Q changed presentation while the workspace menu popup was open");}
        close_menu=true;frame();auxiliary=0;frame();
        const bool previous_boundary=app.boundaries;key(ImGuiKey_B,true);require(app.boundaries!=previous_boundary&&app.fit_slices[0]&&app.fit_slices[1]&&app.fit_slices[2],"B did not toggle boundaries and request valid slice fitting");key(ImGuiKey_B,false);frame();
        app.yaw=1.1f;app.pitch=.7f;app.zoom=2.2f;app.pan_x=.2f;app.pan_y=-.1f;
        key(ImGuiKey_R,true);require(app.yaw==.65f&&app.pitch==.35f&&app.camera_distance==1.65f&&app.zoom==1.35f&&app.pan_x==0&&app.pan_y==0,"R did not reset the display camera");key(ImGuiKey_R,false);frame();
        app.fit_slices[1]=false;app.slice_zoom[1]=2;app.fit_slice_view(1);require(app.fit_slices[1]&&app.slice_zoom[1]==1,"Single-slice fit did not request its view reset");frame();frame();
        require(!app.fit_slices[1]&&std::abs(app.slice_zoom[1]-1)<1e-6f,"The fitted slice did not complete a real plot frame");
        distribute_receivers(config);app.changed(true);for(int i=0;i<3;++i)require(config.source[i]==draft_source[i],"Distributing the receiver mesh moved the edited source");
        // Resize the actual visible volume image while its nonzero eight-step
        // solver/record fixture stays paused. Observe the submitted image quad,
        // rather than assuming that a dock window's full size is its viewport.
        app.layout=0;app.reset_layout=true;app.volume=true;app.panels[5]=true;
        frame();frame();frame();
        require(app.views[3]&&app.views[3]->scalar_backend()&&app.views[3]->wave_texture(),"The paused volume fixture has no rendered scalar output");
        auto* const volume_view=app.views[3].get();const auto volume_texture=volume_view->wave_texture();
        const auto volume_extractions=volume_view->scalar_extractions(),volume_uploads=volume_view->volume_material_uploads();
        const auto volume_layout=volume_view->volume_material_layout();const auto volume_material_bytes=volume_view->volume_material_bytes();
        const auto volume_statistics=app.statistics_scans;
        const auto initial_output_bytes=std::size_t(volume_view->volume_output_width())*std::size_t(volume_view->volume_output_height())*4;
        require(volume_view->display_bytes()>=initial_output_bytes,"The volume output exceeds its reported owned allocation");
        const auto volume_data_bytes=volume_view->display_bytes()-initial_output_bytes;
        const auto check_volume=[&]{
            require(!app.engine.running&&app.views[3].get()==volume_view&&volume_view->wave_texture()==volume_texture,
                "Paused viewport/camera edits restarted the solver or replaced the volume view/texture ID");
            const auto* window_state=ImGui::FindWindowByName(AppUi::windowLabel(App::names[5]));
            require(app.volume&&app.panels[5]&&window_state&&window_state->Active&&!window_state->Hidden&&!window_state->SkipItems&&
                (!window_state->DockIsActive||window_state->DockTabIsVisible),"The volume resize fixture became hidden or selected a different dock tab");
            ImVec2 minimum{std::numeric_limits<float>::max(),std::numeric_limits<float>::max()},maximum{-minimum.x,-minimum.y};bool found=false;
            const auto* draw=window_state->DrawList;
            for(const auto& command:draw->CmdBuffer)if(command.GetTexID()==ImTextureID(volume_texture)&&command.ElemCount){
                for(unsigned int element=0;element<command.ElemCount;++element){
                    const auto index=std::size_t(command.IdxOffset)+element;
                    require(index<std::size_t(draw->IdxBuffer.Size),"Volume image command has an invalid index range");
                    const auto vertex=std::size_t(command.VtxOffset)+draw->IdxBuffer[int(index)];
                    require(vertex<std::size_t(draw->VtxBuffer.Size),"Volume image command has an invalid vertex range");
                    const auto position=draw->VtxBuffer[int(vertex)].pos;
                    minimum.x=std::min(minimum.x,position.x);minimum.y=std::min(minimum.y,position.y);
                    maximum.x=std::max(maximum.x,position.x);maximum.y=std::max(maximum.y,position.y);found=true;
                }
            }
            require(found&&maximum.x>minimum.x&&maximum.y>minimum.y,"A visible volume panel did not submit its actual output image");
            // GetContentRegionAvail uses ContentRegionRect in this non-table
            // panel. Subtracting its original image origin reproduces the
            // logical extent without losing a pixel to rounded quad endpoints.
            const ImVec2 logical{std::max(1.f,window_state->ContentRegionRect.Max.x-minimum.x),
                std::max(1.f,window_state->ContentRegionRect.Max.y-minimum.y)};
            require(std::abs(maximum.x-minimum.x-logical.x)<.01f&&std::abs(maximum.y-minimum.y-logical.y)<.01f,
                "Volume output image no longer fills its real logical viewport");
            const auto expected=wave3d::graphics::volume_output_size(logical.x,logical.y,io.DisplayFramebufferScale.x,io.DisplayFramebufferScale.y);
            const int width=volume_view->volume_output_width(),height=volume_view->volume_output_height();
            if(width!=expected.width||height!=expected.height){char message[512];std::snprintf(message,sizeof(message),
                "Volume resize mismatch: image %.3f x %.3f logical, DPI %.3f x %.3f, output %d x %d, planned %d x %d",
                double(logical.x),double(logical.y),double(io.DisplayFramebufferScale.x),double(io.DisplayFramebufferScale.y),width,height,expected.width,expected.height);
                throw std::runtime_error(message);}
            GLint previous=0,texture_width=0,texture_height=0;glGetIntegerv(GL_TEXTURE_BINDING_2D,&previous);glBindTexture(GL_TEXTURE_2D,volume_texture);
            glGetTexLevelParameteriv(GL_TEXTURE_2D,0,GL_TEXTURE_WIDTH,&texture_width);glGetTexLevelParameteriv(GL_TEXTURE_2D,0,GL_TEXTURE_HEIGHT,&texture_height);
            glBindTexture(GL_TEXTURE_2D,GLuint(previous));
            require(texture_width==width&&texture_height==height,"Volume output metadata differs from its actual OpenGL texture storage");
            require(std::abs(app.volume_aspect-logical.x/logical.y)<1e-5f,"Perspective aspect did not follow the logical volume image rectangle");
            const auto output_bytes=std::size_t(width)*std::size_t(height)*4;
            require(output_bytes<=9ull*1024*1024&&volume_view->display_bytes()==volume_data_bytes+output_bytes,
                "Volume resize exceeded 9 MiB or changed the scalar/PBO allocation instead of only the output");
            const auto current_layout=volume_view->volume_material_layout();
            require(current_layout.nx==volume_layout.nx&&current_layout.ny==volume_layout.ny&&current_layout.nz==volume_layout.nz&&
                volume_view->volume_material_bytes()==volume_material_bytes&&volume_view->scalar_extractions()==volume_extractions&&
                volume_view->volume_material_uploads()==volume_uploads&&app.statistics_scans==volume_statistics,
                "Paused viewport/camera/quality edits repeated scalar extraction, statistics or material upload");
        };
        check_volume();
        // Change width as well as height: a small height-only shrink can leave
        // this dock leaf at its existing minimum size and need no image resize.
        for(const std::array<int,2> extent:{std::array<int,2>{2000,1000},std::array<int,2>{1000,1100}}){
            const int width=volume_view->volume_output_width(),height=volume_view->volume_output_height();const auto draws=volume_view->scalar_draws();
            glfwSetWindowSize(window,extent[0],extent[1]);frame();frame();frame();check_volume();
            if(!((volume_view->volume_output_width()!=width||volume_view->volume_output_height()!=height)&&volume_view->scalar_draws()>draws)){
                int actual_width=0,actual_height=0;glfwGetWindowSize(window,&actual_width,&actual_height);char message[512];
                std::snprintf(message,sizeof(message),"Volume resize did not redraw: requested window=%dx%d actual=%dx%d display=%.0fx%.0f output=%dx%d -> %dx%d draws=%zu -> %zu",
                    extent[0],extent[1],actual_width,actual_height,double(io.DisplaySize.x),double(io.DisplaySize.y),width,height,
                    volume_view->volume_output_width(),volume_view->volume_output_height(),draws,volume_view->scalar_draws());
                throw std::runtime_error(message);
            }
        }
        {const auto draws=volume_view->scalar_draws();app.yaw=1.03f;app.pitch=.18f;app.camera_distance=2.1f;app.pan_x=.07f;app.pan_y=-.04f;
            frame();frame();check_volume();require(volume_view->scalar_draws()>draws,"Paused camera edits did not redraw the existing volume scalar cache");}
        for(const int recipe:{1,2}){const auto draws=volume_view->scalar_draws();app.apply_volume_recipe(recipe);
            frame();frame();check_volume();require(app.volume_recipe==recipe&&volume_view->scalar_draws()>draws,"A volume recipe did not redraw the existing scalar cache");}
        {const auto draws=volume_view->scalar_draws();app.volume_sampling=1.75f;app.volume_sharpness=2.25f;app.volume_size_opacity=false;app.ray_samples=160;
            frame();frame();check_volume();require(volume_view->scalar_draws()>draws,"Volume quality edits did not redraw the existing scalar cache");}
        app.reset_volume_camera();app.apply_volume_recipe(0);app.ray_samples=96;frame();frame();check_volume();
        // The GPU material upload updates only G (.y) and preserves wave R
        // (.x). A paused material change therefore uploads G once, without
        // extracting the unchanged wavefield or repeating full-grid stats.
        const int original_material_component=app.material_component;
        for(const int selected:{(original_material_component+1)%3,original_material_component}){
            const auto uploads=volume_view->volume_material_uploads(),extractions=volume_view->scalar_extractions();
            app.material_component=selected;frame();frame();
            require(!app.engine.running&&app.views[3].get()==volume_view&&volume_view->wave_texture()==volume_texture,
                "A paused material change restarted the solver or replaced the volume view/texture ID");
            if(volume_view->volume_material_uploads()!=uploads+1||volume_view->scalar_extractions()!=extractions){char message[384];
                std::snprintf(message,sizeof(message),"Paused material component %d: uploads %zu -> %zu, extractions %zu -> %zu; expected one material upload and no wave extraction",
                    selected,uploads,volume_view->volume_material_uploads(),extractions,volume_view->scalar_extractions());
                throw std::runtime_error(message);}
            require(app.statistics_scans==volume_statistics,"A paused material change repeated full-wavefield statistics");
        }
        // Real layouts and localized windows, including the shortest trace
        // panel. Focus the trace tab after the layout's two setup-focus frames.
        for(const int width:{960,1600})for(const auto language:{AppUi::Language::Chinese,AppUi::Language::English})for(int layout=0;layout<4;++layout){
            glfwSetWindowSize(window,width,width==960?720:1000);AppUi::setLanguage(language,false);app.layout=layout;app.reset_layout=true;
            focus_traces=false;frame();frame();frame();const auto plots=app.trace_panel.drawn_plots();focus_traces=true;frame();frame();focus_traces=false;
            const auto& toolbar=app.trace_panel.toolbar_bounds();
            if(!toolbar.within()||app.trace_panel.drawn_plots()<=plots||app.trace_panel.last_plot_height()<=0){
                const auto* trace=ImGui::FindWindowByName(AppUi::windowLabel(App::names[6]));char message[768];
                std::snprintf(message,sizeof(message),
                    "Trace layout failure: width=%d language=%s layout=%d plots=%zu->%zu plot_height=%.2f toolbar_valid=%d within=%d bounds=[%.2f,%.2f] options=[%.2f,%.2f] focus=[%.2f,%.2f] window=(%.1f,%.1f %.1fx%.1f) inner_height=%.1f work_height=%.1f active=%d hidden=%d skipped=%d dock_visible=%d tab=%u selected=%u next=%u",
                    width,language==AppUi::Language::Chinese?"Chinese":"English",layout,plots,app.trace_panel.drawn_plots(),double(app.trace_panel.last_plot_height()),
                    int(toolbar.valid),int(toolbar.within()),double(toolbar.left),double(toolbar.right),double(toolbar.options_left),double(toolbar.options_right),double(toolbar.focus_left),double(toolbar.focus_right),
                    trace?double(trace->Pos.x):0,trace?double(trace->Pos.y):0,trace?double(trace->Size.x):0,trace?double(trace->Size.y):0,
                    trace?double(trace->InnerRect.GetHeight()):0,trace?double(trace->WorkRect.GetHeight()):0,int(trace&&trace->Active),int(trace&&trace->Hidden),int(trace&&trace->SkipItems),int(trace&&trace->DockTabIsVisible),
                    trace?unsigned(trace->TabId):0,trace&&trace->DockNode?unsigned(trace->DockNode->SelectedTabId):0,trace&&trace->DockNode&&trace->DockNode->TabBar?unsigned(trace->DockNode->TabBar->NextSelectedTabId):0);
                throw std::runtime_error(message);
            }
        }
        preserved_appearance();require(app.preview_failures==failures&&!app.engine.error,"A UI alignment frame failed to prepare an actual display/preview");
        require(app.engine.revision==revision&&app.engine.steps_done==steps&&app.engine.record.samples==samples&&app.engine.record.dt==dt&&record_first_time(app.engine.record)==first,
            "A presentation action rebuilt, advanced or changed the original receiver clock");
        require(app.engine.record.positions.size()==positions.size(),"A presentation action changed the frozen receiver count");
        for(std::size_t i=0;i<positions.size();++i)require(app.engine.record.positions[i].x_m==positions[i].x_m&&app.engine.record.positions[i].y_m==positions[i].y_m&&app.engine.record.positions[i].z_m==positions[i].z_m,
            "A presentation action changed frozen receiver coordinates");
        require(app.engine.record.source.physical_location.x_m==source.x_m&&app.engine.record.source.physical_location.y_m==source.y_m&&app.engine.record.source.physical_location.z_m==source.z_m,
            "A presentation action changed the frozen acquisition source");
        for(int i=0;i<3;++i)require(app.slices[i]==slice_positions[i],"Fitting/toggling a view moved a slice's physical position");
        require(raw_hash()==original_raw&&field_hash()==original_fields,"UI/navigation/keyboard actions changed native record or nine-field float bit patterns");
        // Only after all immutable-fixture checks, exercise the six real controls.
        // Receiver-fit above deliberately leaves pending edits. Restore the
        // applied fixture before testing Run, which now requires initialization
        // of the complete current configuration rather than ignoring edits.
        app.engine.draft=app.engine.active;app.engine.pending=false;
        const auto reset_toolbar=[&]{expected_background=true;click_header(app.controls_bounds.buttons[4]);
            for(int attempt=0;app.background.busy()&&attempt<240;++attempt)frame();expected_background=false;
            require(!app.background.busy()&&!app.engine.error&&app.engine.ready()&&app.engine.steps_done==0&&!app.engine.stopped,
                "Reset button did not finish with a ready zero-step session");frame();};
        reset_toolbar();require(app.controls_bounds.enabled[1]&&!app.controls_bounds.enabled[2]&&!app.controls_bounds.enabled[4],"Reset did not enable Run and disable Continue/Stop");
        click_header(app.controls_bounds.buttons[1]);require(app.engine.running&&!app.can_start_run(),"Run did not start or stayed enabled during execution");
        click_header(app.controls_bounds.buttons[2]);require(!app.engine.running&&!app.controls_bounds.enabled[1]&&app.controls_bounds.enabled[2],"Pause did not expose Continue while keeping Run disabled");
        const auto paused_steps=app.engine.steps_done;const auto paused_time=app.runtime_clock.elapsed(App::wall_now());frame();frame();
        require(app.engine.steps_done==paused_steps&&app.runtime_clock.elapsed(App::wall_now())==paused_time,"Paused frames advanced the solver or runtime clock");
        click_header(app.controls_bounds.buttons[3]);require(!app.engine.running&&app.engine.steps_done==paused_steps+1,"Single step did not advance exactly one paused step");
        click_header(app.controls_bounds.buttons[2]);require(app.engine.running,"Continue did not resume the same session");
        click_header(app.controls_bounds.buttons[4]);require(app.engine.stopped&&!app.engine.running&&app.engine.record.samples>0,"Stop did not retain receiver results");
        frame();require(!app.controls_bounds.enabled[1]&&!app.controls_bounds.enabled[2]&&!app.controls_bounds.enabled[3]&&app.controls_bounds.enabled[4],"Stopped toolbar did not require Reset");
        click_header(app.configuration_tabs[1]);frame();click_sidebar_tab(app.sidebar_bounds.survey_tabs[1]);
        app.engine.draft.rx=7;app.engine.draft.ry=2;app.engine.draft.receiver_origin[0]=20;app.engine.draft.receiver_origin[1]=30;app.engine.draft.receiver_origin[2]=60;
        app.engine.draft.receiver_spacing[0]=30;app.engine.draft.receiver_spacing[1]=50;app.engine.pending=true;frame();scroll_sidebar(1000);
        require(app.sidebar_bounds.apply_survey_enabled,"Valid receiver draft did not enable Apply current survey");
        expected_background=true;click_header(app.sidebar_bounds.apply_survey);
        for(int attempt=0;app.background.busy()&&attempt<240;++attempt)frame();expected_background=false;frame();
        require(!app.engine.error&&!app.background.busy()&&app.engine.steps_done==0&&app.engine.active.rx==7&&app.engine.record.positions.size()==14&&
            !app.engine.pending&&app.can_start_run()&&app.project_markers,"Apply survey button did not rebuild receiver geometry, project all markers and return to READY");
        app.layout=0;app.reset_layout=true;frame();frame();capture("survey-applied.ppm");
        const auto language=AppUi::currentLanguage();const int retained_layout=app.layout;
        click_header(app.controls_bounds.buttons[0]);require(!app.engine.ready()&&!app.engine.model&&!app.engine.external_record&&app.engine.record.samples==0&&
            app.engine.draft.nx==Config{}.nx&&app.configuration_page==0&&AppUi::currentLanguage()==language&&app.layout==retained_layout,
            "Clear did not restore defaults/drop data or changed language/layout");
        frame();for(bool enabled:app.controls_bounds.enabled)require(!enabled,"Clear enabled an execution button before initialization");
        require(app.engine.draft.grid_limits==GridLimits{},"Clear did not restore the default grid limits");
        // Home is deliberately last: returning at the workspace entry releases
        // interop views before this frame can submit an image from an old view.
        tap(ImGuiKey_Tab);require(app.screen==AppScreen::Intro0&&wave3d::graphics::ScalarTarget::all_bytes()==0,
            "Tab/Home did not leave the workspace and release all formal display resources");
        std::printf("UI alignment passed: %zu real frames in %.3f s; preset menu/draft-only fill, disabled preinit controls/shortcuts, incomplete form and failed CFL rejection, pinned Initialize model/READY with Stop disabled, real Run/Pause/Step/Continue/Stop/Reset/Clear, menus/metrics/right-half progress, Q/W/E guards, B/R/fit, paused volume caches, 4 layouts x 2 languages x 2 widths, presentation preserves native/nine-field bits, preview %.3f MiB / display %.3f MiB\n",
            frames,std::chrono::duration<double>(Clock::now()-started).count(),double(preview_peak)/(1024*1024),double(display_peak)/(1024*1024));
        cleanup();
    }catch(...){cleanup();throw;}
}
} // namespace workbench
#endif
