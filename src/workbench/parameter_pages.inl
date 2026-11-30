    int sidebar_record_format=0;
    struct SidebarBounds {
        ImVec4 source_center{},record_export{},apply_survey{};
        bool apply_survey_enabled=false;
        std::array<ImVec4,3> survey_tabs{},display_tabs{},export_tabs{};
        std::array<ImVec4,3> source_sliders{};
        std::array<double,3> source_slider_max{};
        std::array<ImVec4,2> run_tabs{};
        bool record_export_enabled=false;
        int selected_survey_tab=0,selected_run_tab=0,selected_display_tab=0,selected_export_tab=0;
    } sidebar_bounds;
    static ImVec4 sidebar_item_rect(){const auto a=ImGui::GetItemRectMin(),b=ImGui::GetItemRectMax();return {a.x,a.y,b.x,b.y};}
    std::weak_ptr<Model> sidebar_imported_model;
    std::pair<double,double> sidebar_imported_speeds{};
    std::pair<double,double> sidebar_wave_speeds(){
        const auto& c=engine.draft;
        if(engine.imported&&engine.model){
            if(sidebar_imported_model.lock()!=engine.model){
                const auto& p=engine.model->physical;
                if(p.vp_m_s.empty()||p.vs_m_s.empty())throw std::invalid_argument("No model available");
                sidebar_imported_speeds={*std::max_element(p.vp_m_s.begin(),p.vp_m_s.end()),*std::min_element(p.vs_m_s.begin(),p.vs_m_s.end())};
                sidebar_imported_model=engine.model;
            }
            return sidebar_imported_speeds;
        }
        return procedural_wave_speeds(c);
    }
    void sidebar_note(const char* short_text,const char* detail){W::TextDisabled("%s",short_text);if(ImGui::IsItemHovered())W::SetTooltip("%s",detail);}
    void sidebar_warning(const char* message){ImGui::PushStyleColor(ImGuiCol_Text,AppUi::functionColor(Role::Warning));W::TextWrapped("%s",message);ImGui::PopStyleColor();}
    bool sidebar_indices(const char* id,double* physical,int count=3){
        bool edited=false;ImGui::PushID(id);
        const bool valid=std::isfinite(engine.draft.spacing)&&engine.draft.spacing>0;
        ImGui::BeginDisabled(!valid);
        if(ImGui::BeginTable("Indices",count,ImGuiTableFlags_SizingStretchSame)){
            const char* axes[]{"X","Y","Z"};
            for(int axis=0;axis<count;++axis){ImGui::TableNextColumn();ImGui::TextUnformatted(axes[axis]);}
            for(int axis=0;axis<count;++axis){ImGui::TableNextColumn();ImGui::PushID(axis);ImGui::SetNextItemWidth(-1);
                double index=valid?physical[axis]/engine.draft.spacing:0;
                if(ImGui::InputDouble("##Index",&index,0,0,"%.6g")){
                    const double value=index*engine.draft.spacing;
                    if(std::isfinite(value)){physical[axis]=value;edited=true;}}
                ImGui::PopID();}
            ImGui::EndTable();
        }
        ImGui::EndDisabled();ImGui::PopID();return edited;
    }
    void sidebar_pair_buttons(const char* first,const char* second,Role role,const std::function<void()>& a,const std::function<void()>& b){
        const float width=std::max(1.f,(ImGui::GetContentRegionAvail().x-ImGui::GetStyle().ItemSpacing.x)*.5f);
        const float original=ImGui::GetFontSize(),base=ImGui::GetStyle().FontSizeBase;
        const float text=std::max(W::CalcTextSize(first).x,W::CalcTextSize(second).x);
        ImGui::PushFont(nullptr,base*std::max(10.f,std::min(original,original*(width-16)/std::max(text,1.f)))/original);
        if(button(first,role,{width,0}))file_operation(a);ImGui::SameLine();if(button(second,role,{width,0}))file_operation(b);
        ImGui::PopFont();
    }
    void source_position_controls(){auto& c=engine.draft;
        W::SeparatorText("Source position (grid)");
        const int counts[]{c.nx,c.ny,c.nz};
        for(int axis=0;axis<3;++axis){ImGui::PushID(axis);
            const bool valid=counts[axis]>=2&&std::isfinite(c.spacing)&&c.spacing>0;
            const double minimum=0,maximum=counts[axis]>0?double(counts[axis])-1:0;
            const double current=valid?c.source[axis]/c.spacing:0;double index=std::isfinite(current)?current:0;
            W::Text("%c (grid) | 0 - %d",'X'+axis,int(maximum));ImGui::SetNextItemWidth(-1);ImGui::BeginDisabled(!valid);
            if(ImGui::SliderScalar("##Source coordinate",ImGuiDataType_Double,&index,&minimum,&maximum,"%.6g",ImGuiSliderFlags_AlwaysClamp|ImGuiSliderFlags_NoRoundToFormat)){
                c.source[axis]=index*c.spacing;changed(true);}
            sidebar_bounds.source_sliders[axis]=sidebar_item_rect();sidebar_bounds.source_slider_max[axis]=maximum;
            ImGui::EndDisabled();ImGui::PopID();}
        sidebar_note("Drag each axis; Ctrl-click to enter a fractional index.","Grid indices start at zero: N nodes span 0 to N-1. Initialization still validates source interpolation near boundaries.");
        if(button("Center source horizontally",Role::Source,{-1,0}))file_operation([&]{centre_source_xy(c);changed(true);});
        sidebar_bounds.source_center=sidebar_item_rect();
        apply_survey_controls();
    }
    void source_controls(){auto& c=engine.draft;
        source_position_controls();
        changed(W::Combo("Physical source",&c.source_kind,"Moment tensor\0Prescribed surface traction\0"));
        if(c.source_kind==1){
            W::TextWrapped("Prescribed vertical surface traction; positive is downward. No vehicle-ground coupling. Ricker pulse only; no sweep.");
            changed(W::InputDouble("Vertical traction (Pa)",&c.surface_pressure_pa,0,0,"%.6g"));
            changed(W::InputDouble("Contact width X (m)",&c.surface_width_x_m,0,0,"%.6g"));
            changed(W::InputDouble("Contact width Y (m)",&c.surface_width_y_m,0,0,"%.6g"));
            W::Text("Resultant Fz (N): %.6g",c.surface_pressure_pa*c.surface_width_x_m*c.surface_width_y_m);
            W::TextDisabled("Set Z=0 explicitly and enable a free top. The contact is never silently clipped.");
            if(button("Set source on surface Z=0",Role::Source,{-1,0})){c.source[2]=0;changed(true);}
        }else{
        W::SeparatorText("Source mechanism");
        changed(W::Combo("Mechanism",&c.mechanism,"Isotropic explosion\0Double couple\0"));
        changed(W::InputDouble("Scalar moment (N m)",&c.moment,0,0,"%.6g"));
        if(c.mechanism){changed(W::InputDouble("Strike (deg)",&c.strike,0,0,"%.3f"));
            changed(W::InputDouble("Dip (deg)",&c.source_dip,0,0,"%.3f"));changed(W::InputDouble("Rake (deg)",&c.rake,0,0,"%.3f"));
            try{(void)wave3d::double_couple_from_strike_dip_rake(c.moment,c.strike,c.source_dip,c.rake);}
            catch(const std::exception& e){sidebar_warning(e.what());}}
        }
        W::SeparatorText("SOURCE WAVELET");
        changed(W::InputDouble("Ricker f0 (Hz)",&c.frequency,1,10,"%.3f"));
        double delay=c.delay*1000;if(W::InputDouble("Peak delay (ms)",&delay,1,10,"%.3f")){c.delay=delay*.001;changed(true);}
        if(section("Wavelet preview",Role::Source)){
            if(std::isfinite(c.frequency)&&c.frequency>0&&std::isfinite(c.delay)&&c.delay>=0){
                const double end=std::max(5./c.frequency,c.delay+2.5/c.frequency);
                if(std::isfinite(end)&&end<1e9){std::array<double,160> t{},q{};
                    for(int i=0;i<160;++i){const auto time=end*i/159;t[i]=time*1000;q[i]=wave3d::ricker_value({c.frequency,c.delay,1},time);}
                    if(ImPlot::BeginPlot("##Source wavelet",{-1,140},ImPlotFlags_NoLegend|ImPlotFlags_NoMenus)){
                        ImPlot::SetupAxes(AppUi::text("Time (ms)"),c.source_kind==1?"q (dimensionless)":"q (s^-1)",ImPlotAxisFlags_AutoFit,ImPlotAxisFlags_AutoFit);
                        ImPlot::PlotLine("Ricker",t.data(),q.data(),160);ImPlot::EndPlot();}}}
        }
    }
    void spatial_sampling_reference(){const auto& c=engine.draft;
        if(section("Spatial sampling reference",Role::Model))preview([&]{const auto speeds=sidebar_wave_speeds();
            if(!std::isfinite(c.frequency)||c.frequency<=0||!std::isfinite(c.spacing)||c.spacing<=0)throw std::invalid_argument("Complete source frequency and grid spacing first");
            W::Text("Source f0 %.3f Hz | minimum Vs %.1f m/s",c.frequency,speeds.second);
            W::Text("S-wave PPW at f0: %.2f",speeds.second/(c.frequency*c.spacing));
            W::Text("S-wave PPW at 2.5 f0: %.2f",speeds.second/(2.5*c.frequency*c.spacing));
            sidebar_note("Sampling reference only; initialization validates the model.","The 2.5 f0 value is a bandwidth reference, not a new solver threshold. Imported models use their actual velocity extrema.");});
    }
    void sampling_controls(){auto& sampling=engine.draft.output_sampling;
        W::SeparatorText("Output sampling clock");int mode=int(sampling.mode);
        if(W::Combo("Output sampling",&mode,"Native samples\0Integer step stride\0Interval (ms)\0")){
            sampling.mode=OutputSamplingMode(mode);if(mode==2&&sampling.interval_s<=0)sampling.interval_s=double(engine.draft.dt_ms)*.001;changed(true);}
        if(sampling.mode==OutputSamplingMode::StepStride){int stride=int(std::min(sampling.stride,std::size_t(INT_MAX)));
            if(W::InputInt("Native steps per output",&stride))file_operation([&]{if(stride<1)throw std::invalid_argument("Output stride must be positive");sampling.stride=std::size_t(stride);changed(true);});}
        if(sampling.mode==OutputSamplingMode::Interval){double interval=sampling.interval_s*1000;
            if(W::InputDouble("Output interval (ms)",&interval,.1,1,"%.6g"))file_operation([&]{if(!std::isfinite(interval)||interval<=0)throw std::invalid_argument("Output interval must be finite and positive");sampling.interval_s=interval*.001;changed(true);});}
        int target=int(std::min(sampling.target_samples,std::size_t(INT_MAX)));
        if(W::InputInt("Target output samples (0 = step limit)",&target))file_operation([&]{if(target<0)throw std::invalid_argument("Output target cannot be negative");sampling.target_samples=std::size_t(target);changed(true);});
        sidebar_note("Native 3-C samples are always retained.","Resampling starts at dt without extrapolation. A target pauses the run; exceeding the explicit step limit requires editing the limit.");
    }
    void receiver_configuration(){auto& c=engine.draft;int mode=receiver_layout(c);
        if(W::Combo("Receiver geometry",&mode,"X receiver line\0Y receiver line\0X-Y receiver grid\0")){choose_receiver_layout(c,mode);changed(true);}
        int counts[]{c.rx,c.ry};if(W::InputInt2("Receiver X / Y",counts)){c.rx=counts[0];c.ry=counts[1];changed(true);}
        W::SeparatorText("Receiver origin (grid)");changed(sidebar_indices("Receiver coordinates",c.receiver_origin));
        W::SeparatorText("Receiver spacing (grid)");changed(sidebar_indices("Receiver spacing",c.receiver_spacing,2));
        sidebar_pair_buttons("Fit receiver counts","Distribute receivers",Role::Acquisition,
            [&]{fit_receiver_counts(c);changed(true);},[&]{distribute_receivers(c);changed(true);});
        try{const int x=receiver_axis_capacity(c,0),y=receiver_axis_capacity(c,1);
            W::Text("Receivers: %lld / 4096",static_cast<long long>(c.rx)*c.ry);
            W::Text("Position capacity X / Y: %d / %d",x,y);
            if(c.rx<1||c.ry<1||c.rx>x||c.ry>y||std::int64_t(c.rx)*c.ry>4096)sidebar_warning("Receiver counts exceed the current geometry.");
            const double maximum=(double(c.nz)-1)*c.spacing;
            if(!std::isfinite(c.receiver_origin[2])||c.receiver_origin[2]<0||c.receiver_origin[2]>maximum)sidebar_warning("Receiver depth is outside the model.");}
        catch(const std::exception& e){sidebar_warning(e.what());}
        sidebar_note("Fit counts preserves coordinates and spacing.","Distribute spans the interior in active axes, preserving receiver depth, inactive coordinates and the source. All edits remain staged.");
        apply_survey_controls();
    }
    void apply_survey_controls(){
        std::string survey_error;
        if(!engine.ready())survey_error="Initialize a model before applying the survey";
        else try{survey_error=configuration_input_error(survey_configuration(engine.active,engine.draft),true);}catch(const std::exception& e){survey_error=e.what();}
        sidebar_bounds.apply_survey_enabled=!background.busy()&&gpu.success&&survey_error.empty();
        ImGui::BeginDisabled(!sidebar_bounds.apply_survey_enabled);
        if(button("Apply current survey",Role::Acquisition,{-1,0}))file_operation([&]{apply_survey_async();});
        sidebar_bounds.apply_survey=sidebar_item_rect();ImGui::EndDisabled();
        if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))W::SetTooltip("%s",survey_error.empty()?"Apply source, receivers and multi-shot settings to the active model. Reset fields and records to step zero; retain other staged model/run settings.":survey_error.c_str());
        sidebar_note("Apply to show all receivers on every slice.","Source and receiver markers are projected onto X-Z, Y-Z and X-Y slices. Their physical coordinates remain unchanged.");
    }
    void shot_configuration(){auto& c=engine.draft;
        int counts[]{c.shots,c.shot_rows};if(W::InputInt2("Shots X / Y",counts)){c.shots=counts[0];c.shot_rows=counts[1];changed(true);}
        W::SeparatorText("Shot increments (grid)");double increments[]{c.shot_dx,c.shot_dy};
        if(sidebar_indices("Shot spacing",increments,2)){c.shot_dx=increments[0];c.shot_dy=increments[1];changed(true);}
        if(section("WORLD COORDINATES / CMP",Role::Acquisition)){
            changed(W::InputDouble("World origin X (m)",&c.world_origin[0]));changed(W::InputDouble("World origin Y (m)",&c.world_origin[1]));
            changed(W::InputDouble("CMP bin X (m)",&c.cmp_bin[0],1,10));changed(W::InputDouble("CMP bin Y (m)",&c.cmp_bin[1],1,10));}
        preview([&]{W::Text("Shots: %zu / 100",shot_count(c));});
        sidebar_note("Shot order: X first, then Y.","World XY offsets only affect metadata. CMP bins are left-closed/right-open, numbered from 1, with X as crossline and Y as inline.");
        W::SeparatorText("Per-shot export");
        changed(W::Combo("Per-shot outputs",&c.sequence_output,"Raw SEG-Y\0Exact raw W3DR\0Raw + resampled W3DR\0Raw W3DR + resampled SEG-Y\0"));
        ImGui::BeginDisabled(!can_capture());file_action("启动多炮并逐炮导出",true,2,[&](auto p){p.replace_extension();initialize_async(true,true,false,p,SequenceOutputMode(c.sequence_output));});ImGui::EndDisabled();
        ImGui::BeginDisabled(!engine.sequence);if(button("取消炮序列",Role::Warning,{-1,0}))engine.cancel();ImGui::EndDisabled();
    }
    void acquisition_controls(){
        if(begin_sidebar_tabs("Acquisition pages",{"Source","Receiver setup","Multi-shot"})){
            bool selected=sidebar_tab("Source");sidebar_bounds.survey_tabs[0]=sidebar_item_rect();
            if(selected){sidebar_bounds.selected_survey_tab=0;AppUi::FunctionStyleScope colors(Role::Source);source_controls();ImGui::EndTabItem();}
            selected=sidebar_tab("Receiver setup");sidebar_bounds.survey_tabs[1]=sidebar_item_rect();
            if(selected){sidebar_bounds.selected_survey_tab=1;receiver_configuration();ImGui::Spacing();
                file_action("Import record",false,2,[&](auto p){import_record_async(p);});
                sidebar_note("Imported records use a separate viewer.","Import retains the current model and every native receiver sample.");ImGui::EndTabItem();}
            selected=sidebar_tab("Multi-shot");sidebar_bounds.survey_tabs[2]=sidebar_item_rect();
            if(selected){sidebar_bounds.selected_survey_tab=2;shot_configuration();ImGui::EndTabItem();}
            ImGui::EndTabBar();}
    }
    void simulation_controls(){auto& c=engine.draft;
        int order_index=c.spatial_order==4?0:c.spatial_order==8?1:2;
        if(W::Combo("Spatial order",&order_index,"4\0" "8\0" "12\0")){c.spatial_order=order_index==0?4:order_index==1?8:12;changed(true);}
        preview([&]{const double points=sidebar_wave_speeds().second/(c.frequency*c.spacing);
            if(points>2)W::Text("Spatial phase error at f0: %.5g %%",100*(wave3d::staggered_spatial_phase_velocity_ratio(points,c.spatial_order)-1));});
        W::SeparatorText("Time / stability");changed(W::Checkbox("Automatic CFL",&c.automatic_dt));
        ImGui::BeginDisabled(c.automatic_dt);changed(W::InputFloat("Time step (ms)",&c.dt_ms,.01f,.1f,"%.4f"));ImGui::EndDisabled();
        changed(W::InputInt("Stop after steps",&c.steps,100,1000));
        sampling_controls();
        W::SeparatorText("Staged run estimate");
        preview([&]{const auto timing=parameter_timing(c,sidebar_wave_speeds().first);
            W::Text("CFL ceiling %.4f ms | dt %.4f ms",timing.cfl*1000,timing.dt*1000);
            W::Text("Native steps %zu | output samples %zu",timing.raw_steps,timing.output_samples);
            W::Text("Planned duration %.6g s",timing.duration);
            if(timing.raw_steps>std::size_t(std::max(1,c.steps)))sidebar_warning("Output target exceeds the step limit.");
            if(timing.dt>timing.cfl)sidebar_warning("Time step exceeds the CFL ceiling.");});
        sidebar_note("Estimate; full validation runs at initialization.","Procedural models use conservative material extrema. The solver keeps its existing CFL and source/spatial sampling checks.");
        W::SeparatorText("Interface responsiveness");
        if(W::SliderInt("Steps per frame",&c.batch,1,256))engine.active.batch=c.batch;
        sidebar_note("Batch size applies immediately.","This scheduling setting changes interface responsiveness; it does not change dt, physics or the native sampling clock.");
    }
    void run_preflight_controls(){const auto& c=engine.draft;
        W::SeparatorText("Configuration check");
        const auto input_error=configuration_input_error(c,engine.imported);
        if(input_error.empty())sidebar_note("Basic fields complete; initialize for full validation.","This page provides estimates only. Initialization validates the material, interpolation ranges, sampling and actual resource availability.");
        else sidebar_warning(input_error.c_str());
        if(section("Stability reference",Role::Simulation,true))preview([&]{
            const auto timing=parameter_timing(c,sidebar_wave_speeds().first);
            W::Text("CFL ceiling %.4f ms | dt %.4f ms",timing.cfl*1000,timing.dt*1000);
            if(timing.dt>timing.cfl)sidebar_warning("Time step exceeds the CFL ceiling.");
            if(timing.raw_steps>std::size_t(std::max(1,c.steps)))sidebar_warning("Output target exceeds the step limit.");
            sidebar_note("Estimate; full validation runs at initialization.","Procedural models use conservative material extrema. The solver keeps its existing CFL and source/spatial sampling checks.");});
        if(section("Memory / stability estimate",Role::Warning,true))preview([&]{
            const auto g=grid(c);const auto positions=receiver_positions(c);
            const auto planned=parameter_timing(c,sidebar_wave_speeds().first);
            const int record_steps=int(std::min(planned.raw_steps,std::size_t(c.steps)));
            const auto p=wave3d::estimate_memory({c.nx,c.ny,c.nz,int(wave3d::spatial_radius(c.spatial_order)),c.pml,int(positions.size()),record_steps,c.free_top,c.source_kind==1,c.spatial_order});
            W::Text("Wavefields %s",mib(p.wavefields).c_str());W::Text("Compact CPML %s",mib(p.cpml_compact).c_str());
            W::Text("Solver upper bound %s",mib(p.total_device-p.display_slice).c_str());
            W::Text("Host record %s",mib(p.receiver_history_host).c_str());
            W::Text("Allocated points: %zu / 67108864",g.allocated_cell_count());
#ifdef WAVE3D_ENABLE_CUDA
            if(gpu.success){W::Text("Available GPU memory %s",mib(free_vram).c_str());
                W::Text("Reclaimable solver memory %s",mib(engine.device_bytes).c_str());}
#endif
#ifdef _WIN32
            MEMORYSTATUSEX host{};host.dwLength=sizeof(host);
            if(GlobalMemoryStatusEx(&host)){
                W::Text("Available system RAM %s",mib(host.ullAvailPhys).c_str());
                W::Text("Available system commit %s",mib(host.ullAvailPageFile).c_str());}
#endif
            sidebar_note("Display: 128 MiB; GPU reserve: 512 MiB.","These budgets are retained. Initialization checks actual device availability and full model validity.");});
        parameters();
    }
    void run_configuration_controls(){
        if(begin_sidebar_tabs("Run settings pages",{"Solve / sampling","Preflight / parameters"})){
            bool selected=sidebar_tab("Solve / sampling");sidebar_bounds.run_tabs[0]=sidebar_item_rect();
            if(selected){sidebar_bounds.selected_run_tab=0;simulation_controls();ImGui::EndTabItem();}
            selected=sidebar_tab("Preflight / parameters");sidebar_bounds.run_tabs[1]=sidebar_item_rect();
            if(selected){sidebar_bounds.selected_run_tab=1;run_preflight_controls();ImGui::EndTabItem();}
            ImGui::EndTabBar();}
    }
    void export_configuration_controls(){
        if(begin_sidebar_tabs("Export settings pages",{"Receiver traces","Model / wavefield","Run configuration"})){
            bool selected=sidebar_tab("Receiver traces");sidebar_bounds.export_tabs[0]=sidebar_item_rect();
            if(selected){
                sidebar_bounds.selected_export_tab=0;
                W::Combo("Record format",&sidebar_record_format,"Exact raw W3DR\0Resampled W3DR\0Raw 3-C SEG-Y\0Resampled 3-C SEG-Y\0");
                if(engine.record.samples){const auto& r=engine.record;
                    W::Text("Receivers %zu | raw samples %zu",r.positions.size(),r.samples);
                    W::Text("Raw dt %.6g ms | first %.6g ms",r.dt*1000,record_first_time(r)*1000);
                    if(sidebar_record_format%2)preview([&]{const auto info=OutputSamplingClock(r.dt,r.output_sampling).metadata(r.samples,r.source_complete);
                        W::Text("Output interval %.6g ms | output samples %zu",info.output_interval*1000,info.output_samples);});}
                const auto clock_error=record_export_clock_error(engine.record,sidebar_record_format);
                sidebar_bounds.record_export_enabled=clock_error.empty();ImGui::BeginDisabled(!sidebar_bounds.record_export_enabled);
                const int format=sidebar_record_format;
                file_action("Export receiver record",true,format<2?4:2,[&](auto p){if(format>=2)p.replace_extension();export_record_async(p,format);});
                sidebar_bounds.record_export=sidebar_item_rect();ImGui::EndDisabled();
                if(engine.record.samples&&!clock_error.empty())sidebar_warning(clock_error.c_str());
                sidebar_note("Exports use the captured sampling settings.","Exact W3DR preserves the original clock and samples. Resampling is saved separately. SEG-Y clocks are never rounded; display gain and AGC are excluded.");
                ImGui::EndTabItem();}
            selected=sidebar_tab("Model / wavefield");sidebar_bounds.export_tabs[1]=sidebar_item_rect();
            if(selected){
                sidebar_bounds.selected_export_tab=1;
                const bool model_export=bool(engine.model)&&!engine.pending;
                ImGui::BeginDisabled(!model_export);
                file_action("Save S3DM model",true,0,[&](auto p){save_model_async(p);});
                ImGui::EndDisabled();W::Checkbox("Binary appended VTI",&binary_vti);
                const auto encoding=binary_vti?VtiEncoding::Appended:VtiEncoding::Ascii;
                ImGui::BeginDisabled(!model_export);file_action("Export model VTI",true,3,[&](auto p){save_model_async(p,true,encoding);});ImGui::EndDisabled();
                ImGui::BeginDisabled(!engine.ready());file_action("Export wavefield VTI",true,3,[&](auto p){export_wave_async(p,encoding);});ImGui::EndDisabled();
                if(engine.pending)W::TextWrapped("Initialize pending edits before exporting the model.");
                sidebar_note("Model and wavefield are separate files.","S3DM stores the physical model. VTI wavefield snapshots use raw SI values and are not restart checkpoints.");ImGui::EndTabItem();}
            selected=sidebar_tab("Run configuration");sidebar_bounds.export_tabs[2]=sidebar_item_rect();
            if(selected){
                sidebar_bounds.selected_export_tab=2;
                file_action("读取运行配置",false,1,[&](auto p){load_run_async(p);});
                ImGui::BeginDisabled(!configuration_input_error(engine.draft,engine.imported).empty());
                file_action("保存运行配置",true,1,[&](auto p){save_run_async(p);});ImGui::EndDisabled();
                sidebar_note("W3D stores parameters and the model link.","Configuration import uses the existing background task and record-recovery workflow. Saved files remain unchanged until an explicit export.");ImGui::EndTabItem();}
            ImGui::EndTabBar();}
        if(!last_file_path.empty()){ImGui::Spacing();W::TextWrapped("%s",std::filesystem::u8path(last_file_path).filename().u8string().c_str());
            if(ImGui::IsItemHovered())W::SetTooltip("%s",last_file_path.c_str());}
    }
