    ScientificPlotExporter scientific_exporter;
    ScientificPlotOptions scientific_options;
    bool scientific_open_requested=false,scientific_snapshotting=false,scientific_prior_error=false;
    bool scientific_paths_ready=false,scientific_all_receivers=true;
    int scientific_first=1,scientific_count=1;
    std::array<char,4096> scientific_python{},scientific_directory{};

    bool scientific_wave_available()const{
#ifdef WAVE3D_ENABLE_CUDA
        return engine.ready()&&engine.steps_done>0&&engine.solver()->last_completed_step().has_value();
#else
        return false;
#endif
    }
    bool scientific_record_available()const{
        return engine.record.samples>0&&!engine.record.positions.empty()&&engine.record.uniform_time;
    }
    void start_scientific_export(){
        if(background.busy()||scientific_exporter.busy())throw std::runtime_error("Another export or snapshot is active");
        auto snapshot=std::make_shared<ScientificPlotSnapshot>();snapshot->options=scientific_options;
        auto& o=snapshot->options;
        const auto directory=std::filesystem::u8path(scientific_directory.data());
        const auto python=std::filesystem::u8path(scientific_python.data());
        const auto script=getExecutableDirectory()/"scientific_plot"/"plot.py";
        if(directory.empty()||python.empty())throw std::runtime_error("Choose a Python interpreter and output directory");
        snapshot->revision=engine.revision;snapshot->completed_steps=engine.steps_done;
        std::shared_ptr<Record> frozen;
        std::function<void()> extract;
        if(o.kind==0){
#ifdef WAVE3D_ENABLE_CUDA
            if(!scientific_wave_available())throw std::runtime_error("No completed wavefield step is available");
            const auto field=engine.solver()->device_wavefield_view();const auto timing=*engine.solver()->last_completed_step();
            snapshot->grid=field.grid;snapshot->origin={engine.active.world_origin[0],engine.active.world_origin[1],0};
            snapshot->completed_steps=timing.completed_steps;snapshot->velocity_time=timing.velocity_time_s;snapshot->stress_time=timing.stress_time_s;
            const auto layers=observation_indices(field.grid,workspace_views.observation);
            o.layer=layers[o.axis==0?2:o.axis==1?1:0];
            snapshot->columns=o.axis==2?field.grid.ny:field.grid.nx;snapshot->rows=o.axis==0?field.grid.ny:field.grid.nz;
            extract=[snapshot,field]{snapshot->pixels=wave3d::extract_scientific_slice(field,snapshot->options.component,snapshot->options.axis,snapshot->options.layer);};
#else
            throw std::runtime_error("Wavefield export requires CUDA");
#endif
        }else{
            if(!scientific_record_available())throw std::runtime_error("No uniform-time archived receiver data is available");
            frozen=std::make_shared<Record>(borrow_record(engine.record));
            frozen->surface_load=engine.record.surface_load;
            snapshot->grid=frozen->grid;snapshot->origin={frozen->world_origin[0],frozen->world_origin[1],0};
            if((o.kind==3||!scientific_all_receivers)&&(scientific_first<1||(o.kind!=3&&scientific_count<1)))throw std::runtime_error("Receiver ordinal and count must be positive");
            o.first_receiver=scientific_all_receivers&&o.kind!=3?0:std::size_t(std::max(1,scientific_first)-1);
            o.receiver_count=scientific_all_receivers?0:std::size_t(std::max(1,scientific_count));
            if(o.first_receiver>=frozen->positions.size()||(o.kind!=3&&o.receiver_count>frozen->positions.size()-o.first_receiver))throw std::runtime_error("Receiver range exceeds the current record");
        }
        scientific_prior_error=engine.error;
        start_background(u8"科研图数据快照",[this,snapshot,frozen,extract,directory,python,script](CpuTask& task){
            try{
                operation_checkpoint(0,1,"Prepare independent scientific plot data");
                const auto job=ScientificPlotExporter::create_job(directory);
                if(extract)task.on_main(extract);
                ScientificPlotExporter::write_snapshot(job,*snapshot,frozen.get());
                operation_checkpoint(1,1,"Scientific snapshot complete");
                task.on_main([&]{scientific_exporter.start(python,script,job,snapshot->options.format);if(!engine.error)engine.message=scientific_exporter.message();});
            }catch(const OperationCancelled&){
                task.on_main([this]{scientific_exporter.fail(u8"科研图快照已取消；未生成图片");if(!engine.error)engine.message=scientific_exporter.message();});
            }catch(const std::exception& e){
                const auto message=std::string(u8"科研图快照失败：")+e.what();
                task.on_main([this,message]{scientific_exporter.fail(message);if(!engine.error)engine.message=message;});
            }
        });
        scientific_snapshotting=true;engine.error=scientific_prior_error;
    }
    void draw_scientific_export_dialog(){
        if(scientific_open_requested){
            scientific_open_requested=false;
            if(!scientific_paths_ready){
                std::array<wchar_t,32768> env{};const auto n=GetEnvironmentVariableW(L"WAVE3D_PLOT_PYTHON",env.data(),DWORD(env.size()));
                const auto python=n&&n<env.size()?std::filesystem::path(env.data()).u8string():std::string("python");
                const auto directory=(getExecutableDirectory()/"scientific_figures").u8string();
                std::snprintf(scientific_python.data(),scientific_python.size(),"%s",python.c_str());
                std::snprintf(scientific_directory.data(),scientific_directory.size(),"%s",directory.c_str());scientific_paths_ready=true;
            }
            if(workspace_views.active!=WorkspaceView::Volume)scientific_options.axis=int(workspace_views.active)-1;
            scientific_options.component=scientific_options.kind==0?component:std::min(component,2);
            ImGui::OpenPopup(u8"导出科研图###ScientificPlot.Dialog");
        }
        const float scale=wave3d::ui::Appearance::scale;
        const auto* viewport=ImGui::GetMainViewport();const auto viewport_size=viewport->WorkSize;
        ImGui::SetNextWindowSizeConstraints({std::min(420*scale,viewport_size.x-24),0},{std::max(1.f,viewport_size.x-24),std::max(1.f,viewport_size.y-24)});
        ImGui::SetNextWindowSize({560*scale,0},ImGuiCond_Appearing);
        ImGui::SetNextWindowPos({viewport->WorkPos.x+viewport_size.x*.5f,viewport->WorkPos.y+viewport_size.y*.5f},ImGuiCond_Appearing,{.5f,.5f});
        if(const auto* saved=ImGui::FindWindowByName(u8"导出科研图###ScientificPlot.Dialog")){
            const auto clamp_axis=[](float pos,float start,float span,float size){return std::clamp(pos,start+12,std::max(start+12,start+span-12-std::min(size,span-24)));};
            ImGui::SetNextWindowPos({clamp_axis(saved->Pos.x,viewport->WorkPos.x,viewport_size.x,saved->Size.x),clamp_axis(saved->Pos.y,viewport->WorkPos.y,viewport_size.y,saved->Size.y)});
        }
        bool open=true;
        if(!ImGui::BeginPopupModal(u8"导出科研图###ScientificPlot.Dialog",&open,ImGuiWindowFlags_AlwaysAutoResize|ImGuiWindowFlags_NoSavedSettings))return;
        const bool busy=scientific_snapshotting||scientific_exporter.busy();
        ImGui::BeginDisabled(busy);auto& o=scientific_options;
        const int parameter_rows=7+(o.kind==0?2:o.kind==3?1:3+(scientific_all_receivers?0:2)+(o.kind==2?2:0));
        const float body_height=std::min(parameter_rows*(ImGui::GetFrameHeightWithSpacing()+ImGui::GetStyle().CellPadding.y*2),
            std::max(ImGui::GetFrameHeight()*3,viewport_size.y-ImGui::GetFrameHeightWithSpacing()*7));
        ImGui::BeginChild("ScientificPlot.Fields",{0,body_height},ImGuiChildFlags_None);
        const auto row=[&](const char* label){ImGui::TableNextRow();ImGui::TableNextColumn();ImGui::AlignTextToFramePadding();ImGui::TextUnformatted(label);ImGui::TableNextColumn();ImGui::SetNextItemWidth(-1);};
        if(ImGui::BeginTable("ScientificPlot.Properties",2,ImGuiTableFlags_SizingStretchProp)){
            ImGui::TableSetupColumn("Name",ImGuiTableColumnFlags_WidthStretch,1);ImGui::TableSetupColumn("Value",ImGuiTableColumnFlags_WidthStretch,2.7f);
            row(u8"图片类型");if(ImGui::Combo("##Kind",&o.kind,u8"波场切片\0灰度道集\0Wiggle 变面积\0单检波器波形\0")){
                if(o.kind!=0)o.component=std::min(o.component,2);o.normalization=o.kind==2?1:0;o.clip_percentile=100;
            }
            row(u8"分量");ImGui::Combo("##Component",&o.component,o.kind==0?"Vx\0Vy\0Vz\0Magnitude\0Pressure\0":"Vx\0Vy\0Vz\0");
            if(o.kind==0){
                row(u8"切片方向");ImGui::Combo("##Plane",&o.axis,"XY\0XZ\0YZ\0");
                row(u8"位置");if(engine.ready()){
                    const auto& g=engine.active_model->physical.grid;const auto indices=observation_indices(g,workspace_views.observation);const int normal=o.axis==0?2:o.axis==1?1:0;
                    const double h[]{g.dx_m,g.dy_m,g.dz_m};const double origin=normal<2?engine.active.world_origin[normal]:0;
                    ImGui::Text("%c = %.8g m",'X'+normal,origin+indices[normal]*h[normal]);
                }else ImGui::TextDisabled("%s",u8"暂无完整波场");
            }else{
                if(o.kind!=3){row(u8"导出范围");ImGui::Checkbox(u8"全部接收器##All",&scientific_all_receivers);}
                if(o.kind==3||!scientific_all_receivers){row(u8"起始道序");ImGui::InputInt("##First",&scientific_first);if(o.kind!=3){row(u8"接收器数量");ImGui::InputInt("##Count",&scientific_count);}}
                if(o.kind!=3){row(u8"归一化");ImGui::Combo("##Norm",&o.normalization,u8"不归一化\0全局峰值\0逐道峰值\0");row(u8"裁剪百分位");ImGui::InputDouble("##Clip",&o.clip_percentile,0,0,"%.3g");}
                if(o.kind==2){row(u8"波形缩放");ImGui::InputDouble("##Wiggle",&o.wiggle_scale,0,0,"%.4g");row(u8"最多绘制道数");ImGui::InputInt("##MaxTraces",&o.max_traces);}
            }
            row(u8"格式");ImGui::Combo("##Format",&o.format,"PNG\0PDF\0SVG\0");
            row("DPI");ImGui::InputInt("##Dpi",&o.dpi);
            row(u8"图幅宽 × 高 (in)");ImGui::PushMultiItemsWidths(2,ImGui::GetContentRegionAvail().x);ImGui::InputDouble("##Width",&o.width_inches,0,0,"%.3g");ImGui::PopItemWidth();ImGui::SameLine();ImGui::InputDouble("##Height",&o.height_inches,0,0,"%.3g");ImGui::PopItemWidth();
            row("Python");ImGui::InputText("##Python",scientific_python.data(),scientific_python.size());
            if(ImGui::IsItemHovered())ImGui::SetTooltip("%s",u8"python.exe 路径；不接受命令参数");
            row(u8"输出目录");const float folder=ImGui::GetFrameHeight();ImGui::SetNextItemWidth(std::max(20.f,ImGui::GetContentRegionAvail().x-folder-ImGui::GetStyle().ItemSpacing.x));
            ImGui::InputText("##Directory",scientific_directory.data(),scientific_directory.size());ImGui::SameLine();
            if(ImGui::Button(wave3d::ui::Icons::folder,{folder,folder})){
                try{const auto selected=record_output_directory(L"选择科研图输出目录");if(!selected.empty())std::snprintf(scientific_directory.data(),scientific_directory.size(),"%s",selected.u8string().c_str());}
                catch(const std::exception& e){scientific_exporter.fail(e.what());}
            }
            ImGui::EndTable();
        }
        ImGui::EndChild();
        ImGui::EndDisabled();
        const bool available=o.kind==0?scientific_wave_available():scientific_record_available();
        if(!available)ImGui::TextDisabled("%s",o.kind==0?u8"至少完成一个时间步后可导出波场":u8"暂无有效的统一时间轴记录");
        if(scientific_snapshotting)ImGui::TextDisabled("%s",u8"正在制作独立数据快照…");
        else if(!scientific_exporter.message().empty()){
            if(scientific_exporter.failed())ImGui::PushStyleColor(ImGuiCol_Text,ImVec4(.95f,.35f,.32f,1));
            const float text_height=ImGui::CalcTextSize(scientific_exporter.message().c_str(),nullptr,false,ImGui::GetContentRegionAvail().x-16).y;
            ImGui::BeginChild("ScientificPlot.Status",{0,std::min(text_height+4,ImGui::GetTextLineHeightWithSpacing()*3)},ImGuiChildFlags_None);
            ImGui::PushTextWrapPos(0);ImGui::TextUnformatted(scientific_exporter.message().c_str());ImGui::PopTextWrapPos();
            ImGui::EndChild();
            if(scientific_exporter.failed())ImGui::PopStyleColor();
        }
        ImGui::BeginDisabled(busy||background.busy()||!available);
        if(ImGui::Button(u8"导出##ScientificPlot.Submit")){try{start_scientific_export();}catch(const std::exception& e){scientific_exporter.fail(e.what());if(!engine.error)engine.message=scientific_exporter.message();}}
        ImGui::EndDisabled();ImGui::SameLine();
        if(ImGui::Button(u8"关闭##ScientificPlot.Close"))ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
