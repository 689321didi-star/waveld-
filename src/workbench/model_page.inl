    std::weak_ptr<Model> model_page_source,model_page_segy_owner;
    std::string model_page_segy_source;
    // Optional native cache location; empty follows the OS application-data path.
    std::filesystem::path model_conversion_cache_root;
    std::string model_page_source_path;
    bool model_page_check_cached=false,model_page_check_wait=false;
    Config model_page_check_config;
    std::optional<std::uint64_t> model_page_import_task;
    bool model_page_range_task=false;
    wave3d::ui::ModelFileState& model_page(){return seven_regions.parameter_inspector.model_grid.model_file;}
    bool model_page_simulation_locked()const{
        return engine.ready()&&!engine.stopped&&!engine.finished()&&(engine.running||control_started||engine.steps_done>0);
    }
    bool model_page_mutable()const{return !background.busy()&&!model_page_simulation_locked();}
    bool model_page_session_stale()const{
        if(!engine.ready())return false;
        const auto& c=engine.draft;const auto& a=engine.active;
        if(!engine.model||c.free_top!=a.free_top||c.pml!=a.pml||c.spatial_order!=a.spatial_order)return true;
        const auto& p=engine.model->physical;const auto& g=p.grid;
        if(g.nx!=std::size_t(a.nx)||g.ny!=std::size_t(a.ny)||g.nz!=std::size_t(a.nz)||g.dx_m!=a.spacing||g.dy_m!=a.spacing||g.dz_m!=a.spacing)return true;
        try{const auto n=g.physical_cell_count();return p.vp_m_s.size()!=n||p.vs_m_s.size()!=n||p.density_kg_m3.size()!=n;}catch(...){return true;}
    }
    static wave3d::ui::ModelPageInfo model_page_info(const Model& source,const std::string& path){
        wave3d::ui::ModelPageInfo info;const auto& p=source.physical;const auto& g=p.grid;
        info.path=std::filesystem::u8path(path);info.name=info.path.empty()?u8"内存模型":info.path.filename().u8string();
        info.nodes={g.nx,g.ny,g.nz};info.spacing={g.dx_m,g.dy_m,g.dz_m};
        try{info.expected_samples=g.physical_cell_count();}catch(const std::exception&){}
        info.materials[0].samples=p.vp_m_s.size();info.materials[1].samples=p.vs_m_s.size();info.materials[2].samples=p.density_kg_m3.size();return info;
    }
    void sync_model_page(){
        auto& view=model_page();const auto& c=engine.draft;bool invalidate=false;
        const auto& display_path=engine.model&&model_page_segy_owner.lock()==engine.model&&!model_page_segy_source.empty()?model_page_segy_source:engine.model_path;
        if(model_page_source.lock()!=engine.model||model_page_source_path!=display_path){
            model_page_source=engine.model;model_page_source_path=display_path;
            // Import completion already publishes the same metadata. Do not
            // turn its Loaded state back into Selected on the following frame.
            if(!(engine.model&&model_page_segy_owner.lock()==engine.model&&view.current&&view.current->path==std::filesystem::u8path(display_path)&&view.status==wave3d::ui::ModelFileState::Status::Loaded))
                view.set_current(engine.model?std::optional<wave3d::ui::ModelPageInfo>(model_page_info(*engine.model,display_path)):std::nullopt);
            invalidate=true;
        }
        view.simulation_locked=model_page_simulation_locked();view.external_busy=background.busy();
        view.free_top=c.free_top;view.cpml=c.pml;view.cpml_min=minimum_cpml_points;view.cpml_max=maximum_cpml_points;
        if(!model_page_check_cached||model_page_check_config.free_top!=c.free_top||model_page_check_config.pml!=c.pml||model_page_check_config.spatial_order!=c.spatial_order||model_page_check_config.grid_limits!=c.grid_limits)invalidate=true;
        if(invalidate){model_page_check_config=c;model_page_check_cached=true;model_page_check_wait=true;view.check=wave3d::ui::ModelFileState::Check::Pending;view.check_message.clear();view.allocated_valid=false;return;}
        if(!model_page_check_wait)return;model_page_check_wait=false;
        view.check=wave3d::ui::ModelFileState::Check::Pending;view.allocated_valid=false;
        if(!engine.model){view.check_message=u8"无已加载模型，分配网格待计算。";return;}
        try{
            const auto& p=engine.model->physical;const auto& g=p.grid;wave3d::require_valid_grid_geometry(g);
            if(g.nx>INT_MAX||g.ny>INT_MAX||g.nz>INT_MAX)throw std::invalid_argument(u8"模型维度超过当前配置整数范围。");
            Config candidate_config=c;candidate_config.nx=int(g.nx);candidate_config.ny=int(g.ny);candidate_config.nz=int(g.nz);candidate_config.spacing=g.dx_m;
            const auto allocated=grid(candidate_config);view.allocated={allocated.allocated_nx(),allocated.allocated_ny(),allocated.allocated_nz()};view.allocated_valid=true;
            if(g.dx_m!=g.dy_m||g.dx_m!=g.dz_m)throw std::invalid_argument(u8"三方向间距不等：当前工作台配置仅支持统一间距，不能初始化；未执行重采样。");
            const auto n=g.physical_cell_count();
            if(p.vp_m_s.size()!=n||p.vs_m_s.size()!=n||p.density_kg_m3.size()!=n)throw std::invalid_argument(u8"Vp、Vs、ρ 缺失或数组长度不符，不能进行三维弹性波正演。");
            if(view.current)for(const auto& material:view.current->materials)if(material.range_ready&&(!material.finite||material.minimum<=0))throw std::invalid_argument(u8"物性含非有限值或非正数，请检查模型。");
            view.check=wave3d::ui::ModelFileState::Check::Passed;
            view.check_message=u8"仅检查模型网格、边界及物性数组长度；物性数值、源检、CFL 等完整条件仍由初始化校验。";
            if(model_page_session_stale())view.check_message+=u8" 当前会话需要重新初始化。";
        }catch(const std::exception& e){view.check=wave3d::ui::ModelFileState::Check::Problem;view.check_message=e.what();}
    }
    void set_model_page_boundary(bool free_top,int pml){
        if(!model_page_mutable())return;
        if(engine.draft.free_top==free_top&&engine.draft.pml==pml)return;
        engine.draft.free_top=free_top;engine.draft.pml=pml;engine.pending=true;
        model_page_check_cached=false;auto& view=model_page();view.free_top=free_top;view.cpml=pml;view.check=wave3d::ui::ModelFileState::Check::Pending;view.allocated_valid=false;
    }
    void import_model_page(const std::filesystem::path& path,std::uint64_t token){
        if(!model_page_mutable()){model_page().fail_import(token,u8"请先终止当前模拟，或等待当前操作完成。");return;}
        const auto config=engine.draft;const auto cache=model_conversion_cache_root;
        start_background("Import SEG-Y model",[this,path,token,config,cache](CpuTask& task){
            auto converted=convert_model_segy(path,config,cache);
            auto staged=model_import_configuration(config,*converted.model);
            auto info=model_page_info(*converted.model,path.u8string());
            auto native_path=converted.s3dm_path.u8string();auto source_path=path.u8string();
            task.control().checkpoint(0,1,"Publish converted S3DM model preview");task.control().begin_commit();
            task.on_main([&]{auto& view=model_page();
                if(view.generation!=token||view.status!=wave3d::ui::ModelFileState::Status::Importing)return;
                publish_model_preview(std::move(staged),converted.model,std::move(native_path));
                model_page_segy_owner=engine.model;model_page_segy_source=std::move(source_path);
                view.finish_import(token,std::move(info));model_page_check_cached=false;
                converted.retain();
            });
        },false);
        model_page_import_task=token;
    }
    void finish_model_page_task(CpuTask::Result result){
        if(model_page_import_task){
            auto& view=model_page();if(view.status==wave3d::ui::ModelFileState::Status::Importing)
                view.fail_import(*model_page_import_task,result==CpuTask::Result::Cancelled?u8"导入已取消。":background.error().empty()?u8"导入未完成，旧模型保持不变。":background.error());
            model_page_import_task.reset();
        }
        if(model_page_range_task){model_page().range_busy=false;model_page_range_task=false;}
    }
    void clear_model_page(){
        if(!model_page_mutable())return;
        engine.model.reset();engine.model_path.clear();engine.imported=false;engine.pending=true;
        imported_model_preview.reset();material_range_model.reset();fitted_model.reset();model_ranges_valid.fill(false);
        if(views[3])views[3]->release_volume_material();
        // Active CUDA wavefields and all receiver histories remain owned by the
        // existing controller; they are never reset/deleted by this operation.
        model_page_source.reset();model_page_source_path.clear();model_page_segy_owner.reset();model_page_segy_source.clear();model_page_check_cached=false;model_page().clear();
    }
    void inspect_model_page(){
        auto& view=model_page();if(!engine.model||!view.current||view.range_busy||!model_page_mutable())return;
        bool needed=false;for(const auto& material:view.current->materials)needed|=material.samples&&!material.range_ready;if(!needed)return;
        const auto source=engine.model;view.range_busy=true;
        try{start_background("Inspect material ranges",[this,source](CpuTask& task){
            auto info=model_page_info(*source,"");const auto& p=source->physical;const std::array<const std::vector<float>*,3> data{&p.vp_m_s,&p.vs_m_s,&p.density_kg_m3};
            for(int i=0;i<3;++i){auto& summary=info.materials[i];const auto& values=*data[i];if(values.empty())continue;
                summary.range_ready=true;summary.minimum=std::numeric_limits<double>::infinity();summary.maximum=-summary.minimum;
                for(std::size_t j=0;j<values.size();++j){if(j%65536==0)task.control().checkpoint(j,values.size(),"Inspect material range");const double value=values[j];if(!std::isfinite(value)){summary.finite=false;continue;}
                    summary.minimum=std::min(summary.minimum,value);summary.maximum=std::max(summary.maximum,value);}
            }
            task.on_main([this,source,materials=info.materials]{auto& current=model_page();if(engine.model==source&&current.current){current.current->materials=materials;current.range_busy=false;model_page_check_cached=false;}});
        },false);model_page_range_task=true;}catch(...){view.range_busy=false;throw;}
    }

