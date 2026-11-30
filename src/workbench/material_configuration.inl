    int selected_material_region=0,new_region_shape=0,raw_material_byte_order=0;
    std::array<std::filesystem::path,3> raw_material_paths{};
    struct MaterialEditorBounds {ImVec4 definition{},add{},duplicate{},remove{},preview{};bool visible=false;} material_editor_bounds;
    bool elastic_material_inputs(const char* id,wave3d::ElasticMaterial& m){
        ImGui::PushID(id);bool edited=false;
        if(ImGui::BeginTable("Material values",3,ImGuiTableFlags_SizingStretchSame)){
            for(const auto* label:{"Vp (m/s)","Vs (m/s)","Density (kg/m3)"}){ImGui::TableNextColumn();W::TextUnformatted(label);}
            float* fields[]{&m.vp_m_s,&m.vs_m_s,&m.density_kg_m3};
            for(int i=0;i<3;++i){ImGui::TableNextColumn();ImGui::PushID(i);ImGui::SetNextItemWidth(-1);
                edited|=ImGui::InputFloat("##Value",fields[i],0,0,"%.6g");ImGui::PopID();}ImGui::EndTable();}
        ImGui::PopID();return edited;
    }
    void material_definition_changed(){engine.pending=true;if(!engine.imported){engine.model.reset();engine.model_path.clear();}}
    void add_material_region(){
        auto& c=engine.draft;if(c.regions.size()>=128)return;
        MaterialRegion r;r.shape=RegionShape(new_region_shape);r.name=std::string(AppUi::text("Region"))+" "+std::to_string(c.regions.size()+1);
        const int counts[]{c.nx,c.ny,c.nz};for(int a=0;a<3;++a){const double extent=std::max(1,counts[a]-1);
            r.lower[a]=extent*.25;r.upper[a]=extent*.75;}
        r.top=c.layer;r.bottom=c.layer;c.regions.push_back(r);selected_material_region=int(c.regions.size())-1;material_definition_changed();
    }
    void material_region_controls(){auto& c=engine.draft;
        W::SeparatorText("Ordered material regions");
        W::Combo("New region shape",&new_region_shape,"Layer / tilted layer\0Box\0Ellipsoid\0Vertical elliptical cylinder\0");
        ImGui::BeginDisabled(c.regions.size()>=128);if(button("Add region",Role::Model,{-1,0}))add_material_region();
        material_editor_bounds.add=sidebar_item_rect();ImGui::EndDisabled();
        sidebar_note("Later regions override earlier regions.","Bounds use fractional grid indices. Shared boundary nodes belong to the last matching region. Shapes are clipped to the physical domain; CPML is filled by the existing solver.");
        if(c.regions.empty()){W::TextDisabled("No regions: background material fills the domain.");return;}
        selected_material_region=std::clamp(selected_material_region,0,int(c.regions.size())-1);
        W::TextUnformatted("Region list");
        if(ImGui::BeginListBox("##Regions",{-1,ImGui::GetTextLineHeightWithSpacing()*std::min(4,int(c.regions.size()))+8})){
            for(int i=0;i<int(c.regions.size());++i){ImGui::PushID(i);const auto& r=c.regions[i];
                const auto label=std::to_string(i+1)+"  "+r.name+(r.enabled?"":" [off]");
                if(ImGui::Selectable(label.c_str(),selected_material_region==i))selected_material_region=i;ImGui::PopID();}ImGui::EndListBox();}
        const float half=std::max(1.f,(ImGui::GetContentRegionAvail().x-ImGui::GetStyle().ItemSpacing.x)*.5f);
        ImGui::BeginDisabled(selected_material_region==0);if(W::Button("Move earlier",{half,0})){
            std::swap(c.regions[selected_material_region],c.regions[selected_material_region-1]);--selected_material_region;material_definition_changed();}ImGui::EndDisabled();ImGui::SameLine();
        ImGui::BeginDisabled(selected_material_region+1==int(c.regions.size()));if(W::Button("Move later",{half,0})){
            std::swap(c.regions[selected_material_region],c.regions[selected_material_region+1]);++selected_material_region;material_definition_changed();}ImGui::EndDisabled();
        ImGui::BeginDisabled(c.regions.size()>=128);if(W::Button("Duplicate region",{half,0})){
            auto copy=c.regions[selected_material_region];if(copy.name.size()>91){std::size_t end=91;
                while(end&&(static_cast<unsigned char>(copy.name[end])&0xc0)==0x80)--end;copy.name.resize(end);}copy.name+=" copy";
            c.regions.insert(c.regions.begin()+selected_material_region+1,std::move(copy));++selected_material_region;material_definition_changed();}
        material_editor_bounds.duplicate=sidebar_item_rect();ImGui::EndDisabled();ImGui::SameLine();
        if(button("Delete region",Role::Danger,{half,0})){
            c.regions.erase(c.regions.begin()+selected_material_region);selected_material_region=std::max(0,selected_material_region-1);material_definition_changed();}
        material_editor_bounds.remove=sidebar_item_rect();if(c.regions.empty())return;
        auto& r=c.regions[selected_material_region];ImGui::PushID(selected_material_region);
        if(W::Checkbox("Region enabled",&r.enabled))material_definition_changed();
        std::array<char,128> name{};std::copy_n(r.name.data(),std::min(r.name.size(),name.size()-1),name.data());
        W::TextUnformatted("Region name");ImGui::SetNextItemWidth(-1);
        if(ImGui::InputText("##Region name",name.data(),97)){r.name=name.data();material_definition_changed();}
        int shape=int(r.shape);if(W::Combo("Region shape",&shape,"Layer / tilted layer\0Box\0Ellipsoid\0Vertical elliptical cylinder\0")){r.shape=RegionShape(shape);material_definition_changed();}
        W::SeparatorText("Geometry (grid indices)");
        if(r.shape==RegionShape::Layer){
            if(W::InputDouble("Layer top at centre (grid)",&r.lower[2],0,0,"%.6g"))material_definition_changed();
            if(W::InputDouble("Layer bottom at centre (grid)",&r.upper[2],0,0,"%.6g"))material_definition_changed();
            if(W::InputDouble("X slope (dz/dx)",&r.tilt[0],0,0,"%.6g"))material_definition_changed();
            if(W::InputDouble("Y slope (dz/dy)",&r.tilt[1],0,0,"%.6g"))material_definition_changed();
        }else{
            if(ImGui::BeginTable("Region bounds",3,ImGuiTableFlags_SizingStretchSame)){
                ImGui::TableSetupColumn(AppUi::text("Axis"));ImGui::TableSetupColumn(AppUi::text("Lower"));ImGui::TableSetupColumn(AppUi::text("Upper"));ImGui::TableHeadersRow();
                for(int a=0;a<3;++a){ImGui::TableNextRow();ImGui::TableNextColumn();ImGui::TextUnformatted(a==0?"X":a==1?"Y":"Z");ImGui::PushID(a);
                    ImGui::TableNextColumn();ImGui::SetNextItemWidth(-1);if(ImGui::InputDouble("##Lower",&r.lower[a],0,0,"%.6g"))material_definition_changed();
                    ImGui::TableNextColumn();ImGui::SetNextItemWidth(-1);if(ImGui::InputDouble("##Upper",&r.upper[a],0,0,"%.6g"))material_definition_changed();ImGui::PopID();}ImGui::EndTable();}
            if(W::InputDouble("Z rotation (deg)",&r.rotation_deg,0,0,"%.3f"))material_definition_changed();
        }
        if(W::Checkbox("Linear depth gradient",&r.gradient))material_definition_changed();
        W::SeparatorText(r.gradient?"Top material":"Region material");if(elastic_material_inputs("Region top",r.top))material_definition_changed();
        if(r.gradient){W::SeparatorText("Bottom material");if(elastic_material_inputs("Region bottom",r.bottom))material_definition_changed();}
        ImGui::PopID();
    }
    void external_material_controls(){
        if(section("External model import",Role::Model)){
            W::TextWrapped("Use Import model in the bottom action bar to load S3DM.");
            sidebar_note("S3DM carries grid, spacing, boundaries and material volumes.","Import stages validated material arrays without changing the active CUDA session or receiver history. Click Initialize model to apply.");
            if(section("Raw float32 volumes",Role::Model)){
                W::TextWrapped("Three separate headerless float32 files: Vp, Vs and density; SI units; X fastest, array shape [NZ, NY, NX]. Grid and boundary metadata use the current model page.");
                const char* labels[]{"Choose Vp file","Choose Vs file","Choose density file"};
                for(int a=0;a<3;++a){ImGui::PushID(a);if(W::Button(labels[a],{-1,0}))file_operation([&]{const auto path=dialog(false,5);if(!path.empty())raw_material_paths[a]=path;});
                    if(!raw_material_paths[a].empty()){ImGui::TextWrapped("%s",raw_material_paths[a].filename().u8string().c_str());if(ImGui::IsItemHovered())ImGui::SetTooltip("%s",raw_material_paths[a].u8string().c_str());}ImGui::PopID();}
                W::Combo("Byte order",&raw_material_byte_order,"Little endian\0Big endian\0");
                const bool complete=std::all_of(raw_material_paths.begin(),raw_material_paths.end(),[](const auto& p){return !p.empty();});
                ImGui::BeginDisabled(!complete);if(button("Import material volumes",Role::Model,{-1,0}))file_operation([&]{load_raw_model_async(raw_material_paths,raw_material_byte_order==1);});ImGui::EndDisabled();
            }
        }
    }
    void material_configuration_controls(){auto& c=engine.draft;material_editor_bounds={};material_editor_bounds.visible=true;bool definition_valid=true;
        W::SeparatorText("Model / materials");
        if(engine.imported){
            W::TextWrapped("Imported model (staged)");
            if(!engine.model_path.empty())ImGui::TextWrapped("%s",std::filesystem::u8path(engine.model_path).filename().u8string().c_str());
            else W::TextWrapped("Raw model: save S3DM before saving its configuration.");
            if(engine.model){const auto& g=engine.model->physical.grid;W::Text("Grid %d x %d x %d | %.1f m",int(g.nx),int(g.ny),int(g.nz),g.dx_m);}
            if(button("Use procedural model",Role::Model,{-1,0})){engine.imported=false;material_definition_changed();}
        }else{
            int selected=c.custom_model?9:c.preset;
            if(W::Combo("Model definition",&selected,"Homogeneous\0Two layers\0Sphere\0Three layers\0Dipping interface\0Thin interbed\0Fault\0Depth gradient\0Salt dome\0Custom composition\0")){
                c.custom_model=selected==9;if(!c.custom_model)c.preset=selected;material_definition_changed();}
            material_editor_bounds.definition=sidebar_item_rect();
            W::SeparatorText("Background material");if(elastic_material_inputs("Background",c.material))material_definition_changed();
            if(c.custom_model)material_region_controls();
            else if(c.preset){
                W::SeparatorText("Secondary material");if(elastic_material_inputs("Secondary",c.layer))material_definition_changed();
                if(c.preset==1||c.preset==4||c.preset==5||c.preset==6){
                    float index=c.interface_depth*std::max(1,c.nz-1);
                    if(W::InputFloat("Interface depth (grid)",&index,0.f,0.f,"%.3f")){c.interface_depth=index/std::max(1,c.nz-1);material_definition_changed();}}
                if(c.preset==2||c.preset==5||c.preset==8)if(W::InputFloat("Relative radius / thickness",&c.radius,0.f,0.f,"%.4f"))material_definition_changed();
                if(c.preset==4||c.preset==6)if(W::InputFloat("Normalized interface slope",&c.dip,0.f,0.f,"%.4f"))material_definition_changed();
                sidebar_note("Analytic presets retain their original geometry.","Relative radius and normalized slope use the existing unit-domain definitions. Use Custom composition for explicit grid-index geometry, rotation and gradients.");
            }
            try{validate_model_definition(c);}catch(const std::exception& error){definition_valid=false;sidebar_warning(error.what());}
            ImGui::BeginDisabled(!definition_valid);if(button("Generate model draft",Role::Model,{-1,0}))file_operation([&]{prepare_model_async();});
            material_editor_bounds.preview=sidebar_item_rect();ImGui::EndDisabled();
        }
        if(definition_valid)preview([&]{const auto speeds=sidebar_wave_speeds();W::Text("Maximum Vp %.1f m/s | minimum Vs %.1f m/s",speeds.first,speeds.second);});
        sidebar_note("Model edits apply at Initialize model.","Generating or importing a model prepares CPU material data only. The current CUDA session and native records are retained until explicit initialization.");
        external_material_controls();
    }
