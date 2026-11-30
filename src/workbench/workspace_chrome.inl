    bool function_tab(const char* label,Role role){AppUi::FunctionStyleScope colors(role);return W::BeginTabItem(label);}
    void toggle_run(bool use_active=false){
        if(can_pause_resume())pause_resume_run();else start_run(use_active);
    }
    const char* workspace_status()const{
        return background.busy()?"WORKING":previewing_imported_model()?"MODEL PREVIEW":!controls_armed()?"SETUP":engine.stopped?"STOPPED":engine.sequence?"CAPTURING":engine.running?"RUNNING":engine.finished()?"COMPLETE":!control_started&&engine.steps_done==0?"READY":"PAUSED";
    }
    void workspace_menu_contents(){
        if(!ImGui::IsAnyItemActive()&&ImGui::IsKeyPressed(ImGuiKey_Escape,false)){ImGui::CloseCurrentPopup();return;}
        constexpr const char* layouts[]{"Four views","Volume focus","Compact / tabbed","Receiver focus"};
        for(int i=0;i<4;++i)if(W::MenuItem(layouts[i],nullptr,layout==i)){layout=i;reset_layout=true;}
        if(W::MenuItem("Restore current preset"))reset_layout=true;
        if(W::MenuItem("Show boundary layers / walls",nullptr,&boundaries))std::fill_n(fit_slices,3,true);
        ImGui::Separator();
        for(const auto i:{0,2,3,4,5,6})W::MenuItem(names[i],nullptr,&panels[i]);
    }
    void workspace_menu(){
        if(!ImGui::BeginPopup("Panels"))return;
        workspace_menu_contents();ImGui::EndPopup();
    }
    void appearance_menu_contents(){
        if(!ImGui::IsAnyItemActive()&&ImGui::IsKeyPressed(ImGuiKey_Escape,false)){ImGui::CloseCurrentPopup();return;}
        AppUi::drawThemeMenu();AppUi::drawLanguageMenu();ImGui::Separator();
        W::SliderFloat("Text size",&workspace_text_scale,.85f,1.25f,"%.2fx",ImGuiSliderFlags_AlwaysClamp);
        if(W::BeginMenu("Visual preset")){
            const char* presets[]{"Wavefront contrast","Signed seismic","Geological layers","CUDA glow","Paper scientific"};
            for(int i=0;i<5;++i)if(W::MenuItem(presets[i],nullptr,visual_preset==i)){visual_preset=i;visual_colors();}
            ImGui::EndMenu();
        }
    }
    struct HeaderBounds {
        bool valid=false;
        bool workspace_open=false,appearance_open=false,presets_open=false;
        ImVec4 workspace_rect{},appearance_rect{},presets_rect{};
        float menus_right=0,status_left=0,status_right=0,right_edge=0,top=0,bottom=0,status_top=0,status_bottom=0;
        bool within()const{return valid&&menus_right<=status_left+.5f&&status_right<=right_edge+.5f&&
            std::abs(status_right-right_edge)<=1.5f&&status_top>=top-.5f&&status_bottom<=bottom+.5f;}
    } header_bounds;
    bool workspace_header(){
        header_bounds={};
        const float original_font=ImGui::GetFontSize();const auto& style=ImGui::GetStyle();
        const float original_base_font=style.FontSizeBase;
        const float available=ImGui::GetWindowSize().x-2*style.WindowPadding.x;
        const char* status=AppUi::text(workspace_status());char fps[48],memory[96];
        std::snprintf(fps,sizeof(fps),AppUi::text("%.0f FPS"),double(ImGui::GetIO().Framerate));
        const auto memory_text=[&](bool compact){
            if(total_vram)std::snprintf(memory,sizeof(memory),AppUi::text(compact?"VRAM %.1f/%.1f GiB":"VRAM %.2f / %.2f GiB"),
                double(total_vram-free_vram)/(1024*1024*1024),double(total_vram)/(1024*1024*1024));
            else std::snprintf(memory,sizeof(memory),"%s",AppUi::text("VRAM --"));
        };
        const float labels=ImGui::CalcTextSize(AppUi::text("Home page")).x+ImGui::CalcTextSize(AppUi::text("Workspace")).x+
            ImGui::CalcTextSize(AppUi::text("Appearance")).x+ImGui::CalcTextSize(AppUi::text("Configuration presets")).x+ImGui::CalcTextSize(status).x;
        // Keep all three menus and all three metrics on the first row. Only
        // this row adapts its font when a narrow window has large UI text.
        const float gaps=style.ItemSpacing.x*12+16;
        memory_text(false);std::string metrics=std::string(fps)+"  |  "+memory;
        if(labels+ImGui::CalcTextSize(metrics.c_str()).x+gaps>available){memory_text(true);metrics=std::string(fps)+" | "+memory;}
        const float text_width=labels+ImGui::CalcTextSize(metrics.c_str()).x;
        const float fitted=std::max(10.f,std::min(original_font,original_font*std::max(1.f,available-gaps)/std::max(1.f,text_width)));
        ImGui::PushFont(nullptr,original_base_font*fitted/original_font);
        bool home=false;
        if(ImGui::BeginMenuBar()){
            ImGui::BeginDisabled(background.busy());home=W::MenuItem("Home page");ImGui::EndDisabled();
            header_bounds.top=ImGui::GetItemRectMin().y;header_bounds.bottom=ImGui::GetItemRectMax().y;
            const auto item_rect=[](){const auto a=ImGui::GetItemRectMin(),b=ImGui::GetItemRectMax();return ImVec4(a.x,a.y,b.x,b.y);};
            header_bounds.workspace_open=W::BeginMenu("Workspace");header_bounds.workspace_rect=item_rect();
            if(header_bounds.workspace_open){ImGui::PushFont(nullptr,original_base_font);workspace_menu_contents();ImGui::PopFont();ImGui::EndMenu();}
            header_bounds.appearance_open=W::BeginMenu("Appearance");header_bounds.appearance_rect=item_rect();
            if(header_bounds.appearance_open){ImGui::PushFont(nullptr,original_base_font);appearance_menu_contents();ImGui::PopFont();ImGui::EndMenu();}
            header_bounds.presets_open=W::BeginMenu("Configuration presets");header_bounds.presets_rect=item_rect();
            if(header_bounds.presets_open){ImGui::PushFont(nullptr,original_base_font);configuration_presets_menu();ImGui::PopFont();ImGui::EndMenu();}
            header_bounds.menus_right=ImGui::GetCursorScreenPos().x;
            header_bounds.right_edge=ImGui::GetWindowPos().x+ImGui::GetWindowSize().x-style.WindowPadding.x;
            const float width=ImGui::CalcTextSize(status).x+style.ItemSpacing.x+ImGui::CalcTextSize(metrics.c_str()).x;
            ImGui::SetCursorPosX(header_bounds.right_edge-ImGui::GetWindowPos().x-width);
            ImGui::AlignTextToFramePadding();
            // Already localized before menu actions: a language selection
            // commits the whole header on the next frame without changing
            // these measured strings partway through the current row.
            ImGui::TextColored(AppUi::functionColor(engine.sequence?Role::Acquisition:engine.running?Role::Simulation:Role::Warning),"%s",status);
            header_bounds.status_left=ImGui::GetItemRectMin().x;header_bounds.status_top=ImGui::GetItemRectMin().y;
            header_bounds.status_bottom=ImGui::GetItemRectMax().y;
            ImGui::TextDisabled("%s",metrics.c_str());header_bounds.status_right=ImGui::GetItemRectMax().x;
            header_bounds.status_bottom=std::max(header_bounds.status_bottom,ImGui::GetItemRectMax().y);header_bounds.valid=true;
            if(ImGui::IsItemHovered()){
                ImGui::BeginTooltip();W::Text("%.0f FPS | %.2f ms/batch",double(ImGui::GetIO().Framerate),engine.compute_ms);
                if(total_vram)W::Text("VRAM %.2f / %.2f GiB",double(total_vram-free_vram)/(1024*1024*1024),double(total_vram)/(1024*1024*1024));
                ImGui::EndTooltip();
            }
            ImGui::EndMenuBar();
        }
        ImGui::PopFont();return home;
    }
    static bool shortcuts_available(){const auto& io=ImGui::GetIO();return !io.WantTextInput&&!ImGui::IsAnyItemActive()
        &&!ImGui::IsPopupOpen(nullptr,ImGuiPopupFlags_AnyPopupId|ImGuiPopupFlags_AnyPopupLevel)&&!io.KeyCtrl&&!io.KeyAlt&&!io.KeySuper;}
    static int cycle_selection(int current,int count,bool reverse){return (current+(reverse?count-1:1)+count)%count;}
    static int packed_count(const char* entries){int count=0;for(;*entries;entries+=std::strlen(entries)+1)++count;return count;}
    void workspace_shortcuts(){
        if(!shortcuts_available())return;const bool reverse=ImGui::GetIO().KeyShift;
        if(ImGui::IsKeyPressed(ImGuiKey_Q,false))palette=cycle_selection(palette,packed_count(Seismic::wavePaletteNames),reverse);
        if(ImGui::IsKeyPressed(ImGuiKey_W,false)){
            constexpr int order[]{2,0,1,3,4};int at=0;for(int i=0;i<5;++i)if(order[i]==component)at=i;
            select_component(order[cycle_selection(at,5,reverse)]);
        }
        if(ImGui::IsKeyPressed(ImGuiKey_E,false))material_options.palette=cycle_selection(material_options.palette,packed_count(material_palette_names),reverse);
        if(reverse)return;
        if(!background.busy()){
            if(ImGui::IsKeyPressed(ImGuiKey_Space,false))action([&]{toggle_run();});
            if(ImGui::IsKeyPressed(ImGuiKey_N,false))action([&]{single_step_run();});
            if(ImGui::IsKeyPressed(ImGuiKey_C,false))action([&]{reset_run();});
        }
        if(ImGui::IsKeyPressed(ImGuiKey_R,false))restore_views();
        if(ImGui::IsKeyPressed(ImGuiKey_G,false))grid_visible=!grid_visible;
        if(ImGui::IsKeyPressed(ImGuiKey_B,false)){boundaries=!boundaries;std::fill_n(fit_slices,3,true);}
        if(ImGui::IsKeyPressed(ImGuiKey_V,false))volume=!volume;
        if(ImGui::IsKeyPressed(ImGuiKey_F1,false))help=true;
    }
    void shortcut_help(){
        if(help){ImGui::OpenPopup("KeyboardShortcuts");help=false;}
        const auto available=ImGui::GetMainViewport()->WorkSize;
        ImGui::SetNextWindowSize({std::min(720.f,available.x-24),0},ImGuiCond_Appearing);
        ImGui::SetNextWindowSizeConstraints({200,100},{std::max(240.f,available.x-24),std::max(160.f,available.y-24)});
        if(!ImGui::BeginPopup("KeyboardShortcuts"))return;
        W::SeparatorText("3D keyboard shortcuts");
        const char* rows[][2]{{"Q / Shift+Q","Next / previous wave palette"},{"W / Shift+W","Next / previous wave component"},
            {"E / Shift+E","Next / previous model palette"},{"Space","Run / pause / resume"},{"N","Advance one solver step"},
            {"C","Reset wavefield and pause"},{"R","Fit all slices and reset camera"},{"G","Show / hide physical grid"},
            {"B","Show / hide boundary layers"},{"V","Enable / disable volume rendering"},{"F1","Open shortcut help"},{"Tab","Return to Home"}};
        if(ImGui::BeginTable("ShortcutTable",2,ImGuiTableFlags_RowBg|ImGuiTableFlags_BordersInnerH|ImGuiTableFlags_SizingStretchProp)){
            ImGui::TableSetupColumn("Keys",ImGuiTableColumnFlags_WidthFixed,ImGui::GetFontSize()*9);
            ImGui::TableSetupColumn("Action",ImGuiTableColumnFlags_WidthStretch);
            for(const auto& row:rows){ImGui::TableNextRow();ImGui::TableNextColumn();ImGui::TextUnformatted(row[0]);ImGui::TableNextColumn();W::TextWrapped("%s",row[1]);}
            ImGui::EndTable();
        }
        W::TextWrapped("Shortcuts are suspended while editing controls or using popups. Ctrl / Alt combinations are reserved. Color and component switches retain gains, opacity and raw data.");
        if(W::Button("Close"))ImGui::CloseCurrentPopup();ImGui::EndPopup();
    }
    void workspace_probe_status(){
        if(hover_valid)W::Text("XYZ [%d,%d,%d] (%.3g,%.3g,%.3g) m | Vp %.0f / Vs %.0f m/s | rho %.0f kg/m3",hover_index[0],hover_index[1],hover_index[2],
            hover_position[0],hover_position[1],hover_position[2],hover_properties[0],hover_properties[1],hover_properties[2]);
        else if(shown_model()){update_material_limits();const auto o=material_settings();
            W::TextDisabled("%s %.0f .. %.0f %s | Wave max %s | Hover: probe / drag tabs: dock",material_component==0?"Vp":material_component==1?"Vs":"Density",
                o.automatic_range?material_limits[0]:o.min,o.automatic_range?material_limits[1]:o.max,material_component==2?"kg/m3":"m/s",
                wave3d::ui::display_quantity(peak,component==4?"Pa":"m/s",3).c_str());
        }else W::TextDisabled("Initialize a model in Simulation | Workspace: layouts and panels | Space: run/pause");
        if(ImGui::IsItemHovered())W::SetTooltip("The ruler is in metres; source and receiver inputs retain fractional grid indices.");
    }
