    void parameters(){
        const auto& a=engine.active;const auto& d=engine.draft;
        if(section("Active / draft parameters",Role::Simulation,true)){
            if(ImGui::BeginTable("ActiveDraft",3,ImGuiTableFlags_RowBg|ImGuiTableFlags_BordersInnerH|ImGuiTableFlags_SizingStretchProp)){
                ImGui::TableSetupColumn(AppUi::text("Parameter"),ImGuiTableColumnFlags_WidthStretch,1.4f);
                ImGui::TableSetupColumn(AppUi::text("Active"));ImGui::TableSetupColumn(AppUi::text("Draft"));ImGui::TableHeadersRow();
                const auto row=[&](const char* name,double current,double draft){
                    ImGui::TableNextRow();ImGui::TableNextColumn();W::TextWrapped("%s",name);
                    ImGui::TableNextColumn();if(engine.ready())W::Text("%.5g",current);else W::TextDisabled("-");
                    ImGui::TableNextColumn();const bool edited=!engine.ready()||current!=draft;
                    if(edited)ImGui::PushStyleColor(ImGuiCol_Text,AppUi::functionColor(Role::Warning));
                    W::Text("%.5g",draft);if(edited)ImGui::PopStyleColor();
                };
                row("NX",a.nx,d.nx);row("NY",a.ny,d.ny);row("NZ",a.nz,d.nz);row("Spacing",a.spacing,d.spacing);
                row("Spatial order",a.spatial_order,d.spatial_order);
                row("CPML",a.pml,d.pml);row("Frequency",a.frequency,d.frequency);row("Steps",a.steps,d.steps);
                row("Receivers",double(a.rx)*a.ry,double(d.rx)*d.ry);
                for(int i=0;i<3;++i){row(i==0?"Source X (grid)":i==1?"Source Y (grid)":"Source Z (grid)",a.source[i]/a.spacing,d.source[i]/d.spacing);
                    row(i==0?"Origin X (grid)":i==1?"Origin Y (grid)":"Depth (grid)",a.receiver_origin[i]/a.spacing,d.receiver_origin[i]/d.spacing);}
                ImGui::EndTable();
            }
            if(engine.pending)W::TextColored(AppUi::functionColor(Role::Warning),"参数编辑待应用；当前会话保持生效值。");
            W::SeparatorText("Active simulation parameters");
            if(!engine.ready())W::TextWrapped("Initialize 3D to activate the staged parameters.");
            else{
                W::Text("Grid %d x %d x %d | %.1f m",a.nx,a.ny,a.nz,a.spacing);
                W::Text("Solver dt: %.6f ms",engine.record.dt*1000);
                W::TextWrapped(engine.record.propagation_precision?"Propagation arithmetic: experimental FP32":"Propagation arithmetic: original mixed precision");
                W::Text("Step %zu | Time %.6f s",engine.steps_done,engine.steps_done*engine.record.dt);
                W::TextWrapped(a.free_top?"顶面自由表面 + 五面 CPML":"六面 CPML");
                W::Text("Active frequency: %.2f Hz | delay %.3f ms",a.frequency,a.delay*1000);
                W::Text("Receivers: %zu | raw samples %zu",engine.record.positions.size(),engine.record.samples);
                preview([&]{const auto clock=OutputSamplingClock(engine.record.dt,a.output_sampling);const auto metadata=clock.metadata(engine.record.samples,engine.finished());
                    W::Text("Output interval %.6g ms | output samples %zu",clock.interval_s()*1000,metadata.output_samples);});
            }
        }
    }
