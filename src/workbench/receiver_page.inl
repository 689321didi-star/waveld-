    wave3d::ui::ReceiverEditor& receiver_page(){return seven_regions.parameter_inspector.receiver_editor;}
    std::string validate_receiver_page(const workbench::ReceiverGeometry&,const std::vector<wave3d::PhysicalPoint3D>& points,std::vector<bool>& invalid){
        const auto& domain=receiver_page().domain;if(!domain)return u8"请先导入模型。";
        try{(void)wave3d::prepare_receiver_stencils(*domain,wave3d::prepare_receiver_set(*domain,points));return {};}
        catch(const std::exception& e){
            for(std::size_t i=0;i<points.size();++i)try{(void)wave3d::prepare_receiver_stencils(*domain,wave3d::prepare_receiver_set(*domain,{points[i]}));}catch(const std::exception&){invalid[i]=true;}
            return std::string(u8"接收位置不符合物理范围或三分量采样规则：")+e.what();}
    }
    void commit_receiver_page(const workbench::ReceiverGeometry& geometry){
        if(!model_page_mutable()||engine.running||!engine.model)throw std::runtime_error(u8"请先终止当前模拟并导入模型。");
        const auto points=geometry.positions();std::vector<bool> bad(points.size());const auto problem=validate_receiver_page(geometry,points,bad);
        if(!problem.empty())throw std::invalid_argument(problem);
        geometry.write(engine.draft);engine.pending=true;
        // Existing workbench view is a placeholder. No second marker renderer
        // or CUDA initialization is created by an acquisition edit.
    }
    void sync_receiver_page(){
        auto& page=receiver_page();page.config=&engine.draft;page.sources=&source_page();page.locked=model_page_simulation_locked()||engine.running;page.busy=background.busy();
        std::optional<wave3d::Grid3D> domain;
        if(engine.model){const auto& g=engine.model->physical.grid;domain=g;
            try{if(g.nx<=INT_MAX&&g.ny<=INT_MAX&&g.nz<=INT_MAX&&g.dx_m==g.dy_m&&g.dx_m==g.dz_m){auto candidate=engine.draft;candidate.nx=int(g.nx);candidate.ny=int(g.ny);candidate.nz=int(g.nz);candidate.spacing=g.dx_m;domain=grid(candidate);}}catch(const std::exception&){}
        }
        page.set_domain(domain,engine.model.get());
    }
