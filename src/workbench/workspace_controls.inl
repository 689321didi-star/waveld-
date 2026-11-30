    std::uint64_t controls_revision=std::numeric_limits<std::uint64_t>::max();
    bool control_started=false;
    static double wall_now(){return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();}
    void sync_execution_clock(){
        if(controls_revision!=engine.revision){controls_revision=engine.revision;control_started=engine.steps_done>0;}
        if(engine.running||engine.steps_done)control_started=true;
        runtime_clock.synchronize(engine.revision,engine.ready()&&engine.running&&!engine.stopped&&!background.busy(),wall_now());
    }
    bool controls_armed()const{return engine.ready()&&(!engine.pending||control_started||engine.steps_done>0);}
    bool can_start_run(bool use_active=false)const{return !background.busy()&&gpu.success&&engine.ready()&&!model_page_session_stale()&&!solver_page_session_stale()&&!engine.draft.solver.multiple&&(!engine.pending||use_active)&&!engine.running&&!engine.stopped&&!engine.finished()&&!control_started&&engine.steps_done==0;}
    bool can_pause_resume()const{return !background.busy()&&engine.ready()&&!engine.stopped&&!engine.finished()&&(engine.running||control_started||engine.steps_done>0);}
    bool can_step_run(bool use_active=false)const{return !background.busy()&&gpu.success&&(use_active?engine.ready():controls_armed())&&!model_page_session_stale()&&!solver_page_session_stale()&&!engine.draft.solver.multiple&&!engine.running&&!engine.stopped&&!engine.finished();}
    bool can_stop_run()const{return can_pause_resume();}
    bool can_capture()const{return !background.busy()&&gpu.success&&engine.ready()&&!engine.pending&&!engine.running;}
    bool reset_needed()const{return engine.ready()&&(engine.stopped||engine.finished());}
    void start_run(bool use_active=false){
        if(!can_start_run(use_active))return;
        if(!begin_record_output())return;
        engine.running=true;control_started=true;sync_execution_clock();
    }
    void pause_resume_run(){if(can_pause_resume()){sync_execution_clock();if(!engine.running)leave_imported_model_preview();engine.running=!engine.running;control_started=true;sync_execution_clock();}}
    void step_existing_session(){
        leave_imported_model_preview();
        engine.running=false;runtime_clock.synchronize(engine.revision,true,wall_now());
        try{engine.tick(true);}catch(...){runtime_clock.synchronize(engine.revision,false,wall_now());throw;}
        runtime_clock.synchronize(engine.revision,false,wall_now());control_started=true;
    }
    void single_step_run(bool use_active=false){if(can_step_run(use_active)){if(!control_started&&!engine.steps_done&&!begin_record_output())return;step_existing_session();}}
    void stop_run(){if(!can_stop_run())return;sync_execution_clock();engine.cancel();abort_record_output(u8"模拟已终止");sync_execution_clock();}
    void reset_run(){if(background.busy()||!engine.ready())return;abort_record_output(u8"会话已重置");sync_execution_clock();initialize_async(false);}
    ImVec4 initialization_bounds{};bool initialization_enabled=false;
    std::array<ImVec4,3> configuration_footer_bounds{};
    void initialize_model(){
        const auto error=configuration_input_error(engine.draft,engine.imported);if(!error.empty())throw std::invalid_argument(error);
        if(background.busy())throw std::runtime_error("A model or file operation is already active");
        if(!gpu.success)throw std::runtime_error(gpu.name[0]?gpu.name:AppUi::text("CUDA solver unavailable"));
        initialize_async(true);
    }
    void initialization_footer(){
        const auto error=configuration_input_error(engine.draft,engine.imported);
        initialization_enabled=error.empty();
        const char* labels[]{"Import model","Clear model configuration","Initialize model"};
        const float available=ImGui::GetContentRegionAvail().x,gap=ImGui::GetStyle().ItemSpacing.x;
        const float original=ImGui::GetFontSize(),base=ImGui::GetStyle().FontSizeBase,height=ImGui::GetFrameHeight()*1.2f;
        float longest=1;for(const auto* label:labels)longest=std::max(longest,W::CalcTextSize(label).x);
        const float width=std::max(1.f,std::min(longest+24,(available-2*gap)/3));
        ImGui::SetCursorPosX(ImGui::GetCursorPosX()+std::max(0.f,available-3*width-2*gap));
        ImGui::PushFont(nullptr,base*std::max(9.f,std::min(original,original*(width-16)/longest))/original);
        for(int item=0;item<3;++item){if(item)ImGui::SameLine();
            ImGui::BeginDisabled(item==2?!initialization_enabled:background.busy());
            const bool clicked=button(labels[item],item==1?Role::Danger:Role::Model,{width,height});ImGui::EndDisabled();
            const auto a=ImGui::GetItemRectMin(),b=ImGui::GetItemRectMax();configuration_footer_bounds[item]={a.x,a.y,b.x,b.y};
            if(item<2)model_configuration_bounds.actions[item]=configuration_footer_bounds[item];else initialization_bounds=configuration_footer_bounds[item];
            if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)){
                if(item==0)W::SetTooltip("Import only stages model parameters and material data; click Initialize model to apply.");
                else if(item==1)W::SetTooltip("Clear the model draft only; retain other settings, the active session and receiver records.");
                else if(!error.empty())W::SetTooltip("%s",AppUi::text(error.c_str()));
                else W::SetTooltip("Validate all configuration and prepare the model without starting the solver.");}
            if(clicked){
                if(item==0)file_operation([&]{auto path=dialog(false,0);if(!path.empty()){last_file_path=path.u8string();load_model_async(path);}});
                else if(item==1)action([&]{clear_model_configuration();});else file_operation([&]{initialize_model();});
            }
        }
        ImGui::PopFont();
    }
    std::array<ImVec4,10> preset_bounds{};
    void apply_configuration_preset(int selected){
        if(background.busy())return;
        auto next=configuration_preset(selected);next.grid_limits=engine.draft.grid_limits;
        engine.draft=next;engine.imported=false;engine.pending=true;
        engine.error=false;engine.message="Preset filled; click Initialize model to apply";configuration_page=0;model_tab_request=1;
        raw_material_paths={};selected_material_region=0;
    }
    void configuration_presets_menu(){
        if(!ImGui::IsAnyItemActive()&&ImGui::IsKeyPressed(ImGuiKey_Escape,false)){ImGui::CloseCurrentPopup();return;}
        ImGui::BeginDisabled(background.busy());
        for(int i=0;i<10;++i){if(W::MenuItem(configuration_preset_names[i]))apply_configuration_preset(i);
            const auto a=ImGui::GetItemRectMin(),b=ImGui::GetItemRectMax();preset_bounds[i]={a.x,a.y,b.x,b.y};}
        ImGui::EndDisabled();
    }
    void clear_configuration(){
        if(background.busy())return;
        imported_model_preview.reset();for(auto& image:views)image.reset();trace_panel.clear();engine.clear_configuration();
        runtime_clock.reset();controls_revision=std::numeric_limits<std::uint64_t>::max();control_started=false;active_model_imported=false;
        configuration_page=0;model_tab_request=1;reset_grid_budget_estimate();trace_source=0;follow_record=true;binary_vti=true;last_file_path.clear();
        raw_material_paths={};selected_material_region=0;new_region_shape=raw_material_byte_order=0;
        fitted_model.reset();material_range_model.reset();model_ranges_valid.fill(false);peak=0;std::fill_n(unit_peaks,2,0.f);
        statistics_revision=display_revision=std::numeric_limits<std::uint64_t>::max();statistics_step=std::numeric_limits<std::size_t>::max();
        std::fill_n(statistics_valid,2,false);display_pending=true;rendered_revisions.fill(std::numeric_limits<std::uint64_t>::max());
    }
    template<class F>void export_menu_item(const char* label,bool enabled,int type,F export_file){
        if(W::MenuItem(label,nullptr,false,enabled))file_operation([&]{auto path=dialog(true,type);if(!path.empty()){last_file_path=path.u8string();export_file(path);}});
    }
    void export_menu(){
        if(!ImGui::BeginPopup("Workspace exports"))return;
        if(!ImGui::IsAnyItemActive()&&ImGui::IsKeyPressed(ImGuiKey_Escape,false)){ImGui::CloseCurrentPopup();ImGui::EndPopup();return;}
        const bool record=!background.busy()&&engine.record.samples>0;
        export_menu_item("Export exact raw W3DR",record,4,[&](auto path){export_record_async(path,0);});
        export_menu_item("Export resampled W3DR",record,4,[&](auto path){export_record_async(path,1);});
        export_menu_item("Export 3-C SEG-Y",record,2,[&](auto path){path.replace_extension();export_record_async(path,2);});
        export_menu_item("Export resampled 3-C SEG-Y",record,2,[&](auto path){path.replace_extension();export_record_async(path,3);});
        ImGui::Separator();
        const auto encoding=binary_vti?VtiEncoding::Appended:VtiEncoding::Ascii;
        export_menu_item("Export wavefield VTI",!background.busy()&&engine.ready(),3,[&](auto path){export_wave_async(path,encoding);});
        export_menu_item("Save S3DM model",!background.busy()&&bool(engine.model),0,[&](auto path){save_model_async(path);});
        export_menu_item("Export model VTI",!background.busy()&&bool(engine.model),3,[&](auto path){save_model_async(path,true,encoding);});
        export_menu_item("保存运行配置",!background.busy()&&bool(engine.model),1,[&](auto path){save_run_async(path);});
        ImGui::EndPopup();
    }
    struct ControlsBounds {
        bool valid=false;
        float left=0,right=0,half=0,buttons_right=0,time_left=0,time_right=0,progress_left=0,progress_right=0;
        std::array<ImVec4,6> buttons{};std::array<bool,6> enabled{};
        bool within()const{return valid&&buttons_right<=time_left+.5f&&time_right<=half+.5f&&
            std::abs(progress_left-half)<=1.5f&&std::abs(progress_right-right)<=1.5f;}
    } controls_bounds;
    void execution_toolbar(){
        sync_execution_clock();controls_bounds={};
        const ImVec2 origin=ImGui::GetCursorScreenPos();const float width=ImGui::GetContentRegionAvail().x,half=width*.5f;
        const float original=ImGui::GetFontSize(),base=ImGui::GetStyle().FontSizeBase;
        char simulation[96],elapsed[96];const double t=engine.ready()?engine.steps_done*engine.record.dt:0;
        std::snprintf(simulation,sizeof(simulation),AppUi::text("Simulation %.3f s"),t);
        std::snprintf(elapsed,sizeof(elapsed),AppUi::text("Runtime %.3f s"),runtime_clock.elapsed(wall_now()));
        float time_font=std::max(10.f,std::min(original*.65f,18.f));
        ImGui::PushFont(nullptr,base*time_font/original);
        float time_width=std::max(ImGui::CalcTextSize(simulation).x,ImGui::CalcTextSize(elapsed).x);ImGui::PopFont();
        if(time_width>half*.37f){time_font*=half*.37f/time_width;time_width=half*.37f;}
        const char* labels[]{"Clear","Run",engine.running?"Pause":can_pause_resume()?"Continue":"Pause","Single step",reset_needed()?"Reset":"Stop","Export"};
        float label_widths[6]{};
        for(int item=0;item<6;++item){label_widths[item]=ImGui::CalcTextSize(AppUi::text(labels[item])).x;
            if(item==2)label_widths[item]=std::max(ImGui::CalcTextSize(AppUi::text("Pause")).x,ImGui::CalcTextSize(AppUi::text("Continue")).x);
            if(item==4)label_widths[item]=std::max(ImGui::CalcTextSize(AppUi::text("Stop")).x,ImGui::CalcTextSize(AppUi::text("Reset")).x);
        }
        const float gap=std::clamp(width*.004f,5.f,12.f);constexpr float padding=8;
        const float buttons_available=half-time_width-gap*3;
        const float button_width=std::min(original*3.4f,(buttons_available-5*gap)/6);
        const float widest=*std::max_element(std::begin(label_widths),std::end(label_widths));
        const float fitted=std::max(9.f,std::min(original,original*(button_width-padding*2)/std::max(widest,1.f)));
        const float row_height=std::max(fitted+ImGui::GetStyle().FramePadding.y*2,time_font*2+2);
        ImGui::BeginGroup();
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,{padding,ImGui::GetStyle().FramePadding.y});
        ImGui::PushFont(nullptr,base*fitted/original);
        float x=origin.x;
        for(int item=0;item<6;++item){
            const bool enabled=controls_armed()&&(item==0?!background.busy():item==1?can_start_run():item==2?can_pause_resume():item==3?can_step_run():
                item==4?(reset_needed()?!background.busy():can_stop_run()):(!background.busy()&&(bool(shown_model())||engine.record.samples)));
            controls_bounds.enabled[item]=enabled;
            ImGui::SetCursorScreenPos({x,origin.y});ImGui::BeginDisabled(!enabled);
            const Role roles[]{Role::Danger,Role::Simulation,Role::Warning,Role::Simulation,Role::Danger,Role::Acquisition};
            const bool clicked=button(labels[item],roles[item],{button_width,row_height});ImGui::EndDisabled();
            const auto a=ImGui::GetItemRectMin(),b=ImGui::GetItemRectMax();controls_bounds.buttons[item]={a.x,a.y,b.x,b.y};x=b.x+gap;
            if(clicked)action([&]{if(item==0)clear_configuration();else if(item==1)start_run();else if(item==2)pause_resume_run();
                else if(item==3)single_step_run();else if(item==4){if(reset_needed())reset_run();else stop_run();}
                else ImGui::OpenPopup("Workspace exports");});
        }
        controls_bounds.buttons_right=x-gap;ImGui::PopFont();ImGui::PopStyleVar();
        const float time_x=origin.x+half-time_width-gap;
        ImGui::PushFont(nullptr,base*time_font/original);ImGui::SetCursorScreenPos({time_x,origin.y+(row_height-time_font*2-2)*.5f});
        ImGui::TextDisabled("%s",simulation);controls_bounds.time_left=ImGui::GetItemRectMin().x;
        controls_bounds.time_right=ImGui::GetItemRectMax().x;
        ImGui::SetCursorScreenPos({time_x,origin.y+(row_height-time_font*2-2)*.5f+time_font+2});ImGui::TextDisabled("%s",elapsed);
        controls_bounds.time_right=std::max(controls_bounds.time_right,ImGui::GetItemRectMax().x);ImGui::PopFont();
        char progress[96];std::snprintf(progress,sizeof(progress),AppUi::text("%zu / %zu steps"),engine.steps_done,
            engine.ready()?engine.planned_steps():std::size_t(std::max(1,engine.draft.steps)));
        ImGui::SetCursorScreenPos({origin.x+half,origin.y});
        ImGui::PushFont(nullptr,base*std::min(original,20.f)/original);
        ImGui::ProgressBar(engine.ready()?float(engine.steps_done)/float(engine.planned_steps()):0,{width-half,row_height},progress);ImGui::PopFont();
        controls_bounds.progress_left=ImGui::GetItemRectMin().x;controls_bounds.progress_right=ImGui::GetItemRectMax().x;
        controls_bounds.left=origin.x;controls_bounds.right=origin.x+width;controls_bounds.half=origin.x+half;controls_bounds.valid=true;
        ImGui::EndGroup();export_menu();
    }
    void workspace_configuration_status(){
        const float original=ImGui::GetFontSize(),base=ImGui::GetStyle().FontSizeBase;
        ImGui::PushFont(nullptr,base*std::min(original*.75f,20.f)/original);
        if(ImGui::BeginTable("Workspace configuration status",3,ImGuiTableFlags_SizingStretchProp)){
            ImGui::TableSetupColumn("State",ImGuiTableColumnFlags_WidthStretch,1.25f);
            ImGui::TableSetupColumn("XYZ",ImGuiTableColumnFlags_WidthStretch,1.f);
            ImGui::TableSetupColumn("GPU",ImGuiTableColumnFlags_WidthStretch,1.75f);
            ImGui::TableNextColumn();const auto& c=engine.ready()&&!previewing_imported_model()?engine.active:engine.draft;
            W::TextWrapped("%s",c.free_top?"Free top + CPML":"All faces CPML");
            W::Text("Boundary display: %s",boundaries?"ON":"OFF");W::Text("%s",engine.pending?"参数待应用":"参数已生效");
            ImGui::TableNextColumn();const auto model=shown_model();
            const int dimensions[]{model?int(model->physical.grid.nx):std::max(1,c.nx),model?int(model->physical.grid.ny):std::max(1,c.ny),model?int(model->physical.grid.nz):std::max(1,c.nz)};
            const double spacing=model?model->physical.grid.dx_m:c.spacing;
            for(int axis=0;axis<3;++axis){const int layer=slice_layer(slices[axis==0?2:axis==1?1:0],dimensions[axis]);
                W::Text("%c %d grid | %.1f m",'X'+axis,layer,layer*spacing);}
            ImGui::TableNextColumn();const auto* renderer=reinterpret_cast<const char*>(glGetString(GL_RENDERER));
            W::TextWrapped("GPU: %s",gpu.success?gpu.name:renderer?renderer:"Unavailable");
            ImGui::EndTable();
        }
        ImGui::PopFont();
    }
