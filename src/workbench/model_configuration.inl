    int model_tab_request=1;
    bool grid_budget_measured=false;
    std::uint64_t grid_budget_free=0,grid_budget_reclaimable=0;
    std::array<int,8> grid_budget_key{};
    GridLimits grid_budget_limits;
    GridMemoryBudget grid_memory_budget;
    std::string grid_budget_error;
    void reset_grid_budget_estimate(){grid_budget_measured=false;grid_budget_error.clear();}
    std::uint64_t model_page_point_budget(){
        if(!grid_budget_measured)return model_grid_capacity();
        const auto& c=engine.draft;
        const std::array<int,8> key{c.nx,c.ny,c.nz,c.pml,int(c.free_top),c.rx,c.ry,c.steps};
        if(key!=grid_budget_key||c.grid_limits!=grid_budget_limits){
            grid_budget_key=key;grid_budget_limits=c.grid_limits;
            try{grid_memory_budget=estimate_grid_memory_budget(c,grid_budget_free,grid_budget_reclaimable);grid_budget_error.clear();}
            catch(const std::exception& e){grid_memory_budget={};grid_budget_error=e.what();}
        }
        return grid_memory_budget.points;
    }
    void calculate_grid_memory_budget(){
        try{
#ifdef WAVE3D_ENABLE_CUDA
            if(gpu.success){
                std::size_t available=0,total=0;wave3d::cuda::check(cudaMemGetInfo(&available,&total),"Query grid-budget CUDA memory");
                grid_budget_free=available;grid_budget_reclaimable=engine.device_bytes;grid_budget_measured=true;grid_budget_key.fill(-1);
                free_vram=available;total_vram=total;refresh_memory=ImGui::GetTime()+1;
                (void)model_page_point_budget();return;
            }
#endif
            grid_budget_measured=false;grid_budget_error="CUDA memory unavailable; showing the software point limit.";
        }catch(const std::exception& e){grid_budget_error=e.what();}
    }
    void model_fitted_text(const char* value){
        const float original=ImGui::GetFontSize(),base=ImGui::GetStyle().FontSizeBase;
        const float width=ImGui::GetContentRegionAvail().x,text_width=ImGui::CalcTextSize(value).x;
        ImGui::PushFont(nullptr,base*std::max(9.f,std::min(original,original*(width-2)/std::max(1.f,text_width)))/original);
        ImGui::TextUnformatted(value);ImGui::PopFont();
        if(ImGui::IsItemHovered())ImGui::SetTooltip("%s",value);
    }
    GridLimits model_capacity_limits;
    int model_capacity_pml=-1;
    bool model_capacity_free_top=false;
    std::uint64_t model_capacity_points=0;
    std::uint64_t model_grid_capacity(){
        const auto& c=engine.draft;
        if(model_capacity_pml!=c.pml||model_capacity_free_top!=c.free_top||model_capacity_limits!=c.grid_limits){
            model_capacity_pml=c.pml;model_capacity_free_top=c.free_top;model_capacity_limits=c.grid_limits;
            try{model_capacity_points=maximum_physical_grid_points(c.grid_limits,c.pml,c.free_top);}
            catch(const std::invalid_argument&){model_capacity_points=0;}
        }
        return model_capacity_points;
    }
    void clear_model_configuration(){
        if(background.busy())return;
        auto& c=engine.draft;const Config defaults;
        // Retain source/survey grid indices as on every spacing edit. This
        // touches the staged model only; the active session and records live on.
        const double factor=std::isfinite(c.spacing)&&c.spacing>0?double(defaults.spacing)/c.spacing:1.;
        for(int axis=0;axis<3;++axis){c.source[axis]*=factor;c.receiver_origin[axis]*=factor;}
        for(int axis=0;axis<2;++axis)c.receiver_spacing[axis]*=factor;
        c.shot_dx*=factor;c.shot_dy*=factor;
        c.nx=defaults.nx;c.ny=defaults.ny;c.nz=defaults.nz;c.spacing=defaults.spacing;
        c.pml=defaults.pml;c.free_top=defaults.free_top;c.grid_limits=defaults.grid_limits;
        c.preset=defaults.preset;c.material=defaults.material;c.layer=defaults.layer;
        c.interface_depth=defaults.interface_depth;c.radius=defaults.radius;c.dip=defaults.dip;
        c.custom_model=false;c.regions.clear();raw_material_paths={};selected_material_region=0;new_region_shape=raw_material_byte_order=0;
        engine.model.reset();engine.model_path.clear();engine.imported=false;engine.pending=true;
        model_tab_request=1;reset_grid_budget_estimate();engine.error=false;engine.message="Model configuration cleared; other drafts and current results retained";
    }
    struct ModelConfigurationBounds {
        std::array<ImVec4,2> actions{};
        std::array<ImVec4,3> axes{},tabs{};
        ImVec4 free_top{};int selected_tab=0;
        ImVec4 budget_button{},progress{},total_points{};
        std::array<double,3> extents{};
        float region_left=0,region_right=0;
        std::uint64_t points=0,maximum=0;
        bool materials_available=true;
    } model_configuration_bounds;
    void model_configuration_controls(){
        model_configuration_bounds={};
        const auto rect=[](){const auto a=ImGui::GetItemRectMin(),b=ImGui::GetItemRectMax();return ImVec4{a.x,a.y,b.x,b.y};};
        if(begin_sidebar_tabs("Model settings pages",{"Model","Grid","Boundary"})){
            bool selected=sidebar_tab("Model",model_tab_request==0?ImGuiTabItemFlags_SetSelected:0);
            model_configuration_bounds.tabs[0]=rect();
            if(selected){model_configuration_bounds.selected_tab=0;material_configuration_controls();ImGui::EndTabItem();}
            selected=sidebar_tab("Grid",model_tab_request==1?ImGuiTabItemFlags_SetSelected:0);
            model_configuration_bounds.tabs[1]=rect();
            if(selected){model_configuration_bounds.selected_tab=1;model_grid_controls();ImGui::EndTabItem();}
            selected=sidebar_tab("Boundary",model_tab_request==2?ImGuiTabItemFlags_SetSelected:0);
            model_configuration_bounds.tabs[2]=rect();
            if(selected){model_configuration_bounds.selected_tab=2;
                auto& c=engine.draft;changed(W::Checkbox("Free surface at top",&c.free_top));model_configuration_bounds.free_top=rect();
                changed(W::InputInt("CPML cells",&c.pml));ImGui::EndTabItem();}
            ImGui::EndTabBar();model_tab_request=-1;
        }
    }
    void model_grid_controls(){
        auto& c=engine.draft;
        const auto rect=[](){const auto a=ImGui::GetItemRectMin(),b=ImGui::GetItemRectMax();return ImVec4{a.x,a.y,b.x,b.y};};
        const float original=ImGui::GetFontSize(),base=ImGui::GetStyle().FontSizeBase;
        const float width=ImGui::GetContentRegionAvail().x,height=ImGui::GetFrameHeight();
        model_configuration_bounds.region_left=ImGui::GetCursorScreenPos().x;model_configuration_bounds.region_right=model_configuration_bounds.region_left+width;
        const auto* label=AppUi::text("Calculate grid from available memory");
        const float label_width=ImGui::CalcTextSize(label).x;
        ImGui::PushFont(nullptr,base*std::max(9.f,std::min(original,original*(width-24)/std::max(1.f,label_width)))/original);
        if(button("Calculate grid from available memory",Role::Model,{width,height}))calculate_grid_memory_budget();
        model_configuration_bounds.budget_button=rect();ImGui::PopFont();
        const auto maximum=model_page_point_budget(),points=configured_grid_points(c);
        const double ratio=maximum?double(points)/double(maximum):0;
        char percentage[72];if(maximum)std::snprintf(percentage,sizeof(percentage),"%.2f%%",ratio*100);else std::snprintf(percentage,sizeof(percentage),"--%%");
        const bool exceeded=maximum&&points>maximum;
        if(exceeded)ImGui::PushStyleColor(ImGuiCol_PlotHistogram,AppUi::functionColor(Role::Warning));
        ImGui::ProgressBar(float(std::clamp(ratio,0.,1.)),{width,height},"");model_configuration_bounds.progress=rect();
        if(exceeded)ImGui::PopStyleColor();
        const auto r=model_configuration_bounds.progress;const auto size=ImGui::CalcTextSize(percentage);
        ImGui::GetWindowDrawList()->AddText({(r.x+r.z-size.x)*.5f,(r.y+r.w-size.y)*.5f},ImGui::GetColorU32(ImGuiCol_Text),percentage);
        ImGui::PushFont(nullptr,base*std::min(original,18.f)/original);
        W::TextWrapped("The button estimates a point budget from free VRAM and the current grid proportions without changing inputs. The bar shows budget usage; initialization still checks GPU and system memory.");
        ImGui::PushTextWrapPos();W::TextDisabled(grid_budget_measured?"VRAM snapshot estimate":"Software point limit; click to estimate VRAM");ImGui::PopTextWrapPos();
        ImGui::PopFont();
        if(!grid_budget_error.empty())sidebar_warning(grid_budget_error.c_str());
        else if(grid_budget_measured&&!maximum)sidebar_warning("The current VRAM budget cannot fit the minimum grid ranges.");
        ImGui::Spacing();
        if(ImGui::BeginTable("Model grid input and total",2,ImGuiTableFlags_SizingStretchProp)){
            ImGui::TableSetupColumn("Grid axes",ImGuiTableColumnFlags_WidthStretch,.62f);
            ImGui::TableSetupColumn("Point summary",ImGuiTableColumnFlags_WidthStretch,.38f);
            ImGui::TableNextColumn();int* axes[]{&c.nx,&c.ny,&c.nz};const char* axis_names[]{"X","Y","Z"};
            for(int axis=0;axis<3;++axis){ImGui::PushID(axis);ImGui::AlignTextToFramePadding();ImGui::TextUnformatted(axis_names[axis]);ImGui::SameLine();
                ImGui::SetNextItemWidth(-1);changed(ImGui::InputInt("##Grid count",axes[axis],0,0));model_configuration_bounds.axes[axis]=rect();ImGui::PopID();}
            ImGui::TableNextColumn();
            model_fitted_text(AppUi::text("Total grid points"));char count[48];
            std::snprintf(count,sizeof(count),"%llu",static_cast<unsigned long long>(configured_grid_points(c)));model_fitted_text(count);model_configuration_bounds.total_points=rect();
            model_fitted_text(AppUi::text("Grid point budget"));
            std::snprintf(count,sizeof(count),"%llu",static_cast<unsigned long long>(model_page_point_budget()));model_fitted_text(count);
            ImGui::EndTable();
        }
        model_configuration_bounds.points=configured_grid_points(c);model_configuration_bounds.maximum=model_page_point_budget();
        float spacing=c.spacing;
        if(W::InputFloat("Grid spacing (m)",&spacing,1.f,10.f,"%.2f"))file_operation([&]{set_spacing_preserving_indices(c,spacing);changed(true);});
        W::SeparatorText("Physical size (m)");model_configuration_bounds.extents=configured_grid_extents(c);
        if(ImGui::BeginTable("Model physical span",3,ImGuiTableFlags_SizingStretchSame)){
            const char* axis_names[]{"X","Y","Z"};
            for(int axis=0;axis<3;++axis){ImGui::TableNextColumn();ImGui::TextUnformatted(axis_names[axis]);}
            for(int axis=0;axis<3;++axis){ImGui::TableNextColumn();char value[96];
                if(std::isfinite(c.spacing)&&c.spacing>0&&c.nx>0&&c.ny>0&&c.nz>0)std::snprintf(value,sizeof(value),"%.1f",model_configuration_bounds.extents[axis]);
                else std::snprintf(value,sizeof(value),"--");model_fitted_text(value);}
            ImGui::EndTable();
        }
        if(ImGui::IsItemHovered())W::SetTooltip("Size uses (node count - 1) times spacing, excluding CPML and halo.");
        if(W::SmallButton("Grid point limits"))ImGui::OpenPopup("Model grid limits");
        if(ImGui::BeginPopup("Model grid limits")){
            W::SeparatorText("Grid point limits");auto& limits=c.grid_limits;
            changed(W::InputInt3("Minimum X / Y / Z",limits.minimum_axis.data()));
            changed(W::InputInt3("Maximum X / Y / Z",limits.maximum_axis.data()));
            changed(W::InputInt("Minimum total points",&limits.minimum_total,1000,1000000));
            changed(W::InputInt("Maximum total points",&limits.maximum_total,1000,1000000));
            if(W::SmallButton("Restore default grid limits")){limits=GridLimits{};changed(true);}
            ImGui::EndPopup();
        }
        spatial_sampling_reference();
    }
