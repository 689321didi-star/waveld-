    wave3d::ui::SourceEditor& source_page(){return seven_regions.parameter_inspector.source_editor;}
    bool source_page_sequence_pending()const{
        const auto& state=seven_regions.parameter_inspector.source_editor.sequence;
        return state.initialized&&state.multiple;
    }
    std::string source_page_position_error(const std::array<double,3>& p)const{
        const auto& c=engine.draft;
        for(auto value:p)if(!std::isfinite(value))return u8"震源坐标必须为有限数值。";
        if(c.source_kind==1){
            if(!c.free_top)return u8"地表牵引要求顶面为自由表面。";
            if(p[2]!=0)return u8"地表牵引要求 Z=0；不会自动移动震源。";
        }
        if(!engine.model)return {};
        try{
            const auto& g=engine.model->physical.grid;
            const wave3d::PhysicalPoint3D location{p[0],p[1],p[2]};
            wave3d::require_point_in_physical_domain(g,location);
            if(c.source_kind==1){
                // Geometry-only preflight of prepare_surface_traction(). No
                // per-frame allocated-XY pressure/quadrature buffers in the UI.
                if(std::isfinite(c.surface_width_x_m)&&c.surface_width_x_m>0&&std::isfinite(c.surface_width_y_m)&&c.surface_width_y_m>0){
                    const auto max=wave3d::physical_domain_max(g);
                    if(p[0]-.5*c.surface_width_x_m<0||p[0]+.5*c.surface_width_x_m>max.x_m||
                       p[1]-.5*c.surface_width_y_m<0||p[1]+.5*c.surface_width_y_m>max.y_m)
                        return u8"整个接触矩形必须位于模型顶面内；不会裁剪接触区。";
                }
            }else{
                if(c.free_top&&p[2]<2.*g.dz_m)return u8"自由表面下矩张量源深度至少为 2 个 Z 向网格间距。";
                // Existing exact staggered interpolation rules, independent
                // of whether the user is temporarily editing an invalid amplitude.
                const auto source=wave3d::prepare_moment_tensor_source(g,location,0,wave3d::isotropic_explosion(1),{20,.06,1});
                (void)wave3d::prepare_moment_tensor_source_stencils(g,source);
            }
            return {};
        }catch(const std::exception& e){return std::string(u8"位置检查：")+e.what();}
    }
    void sync_source_page(){
        auto& view=source_page();view.config=&engine.draft;view.sequence.adopt(engine.draft);
        view.locked=model_page_simulation_locked()||engine.running;
        view.busy=background.busy();view.model_available=bool(engine.model);
        view.material_model=engine.model?&engine.model->physical:nullptr;
    }
