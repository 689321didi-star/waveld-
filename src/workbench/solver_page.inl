    struct SolverFacts {double maximum_vp=0,minimum_vs=0;std::string identity,error;};
    SolverFacts solver_facts;
    std::weak_ptr<Model> solver_facts_model;
    bool solver_facts_ready=false,solver_check_requested=false,solver_device_queried=false,solver_plan_invalid=false;
    std::string solver_plan_error;
    Config solver_checked_config;
    bool solver_check_cached=false;
    wave3d::ui::SolverEditor& solver_page(){return seven_regions.parameter_inspector.solver_editor;}
    void refresh_solver_devices(){solver_page().devices=query_planning_devices();solver_device_queried=true;solver_check_cached=false;}
    void solver_page_changed(){engine.pending=true;solver_check_cached=false;model_page_check_cached=false;auto& page=solver_page();page.stability=page.dispersion=page.memory=u8"待检查";page.plan_checked=false;page.check_detail.clear();}
    bool solver_page_session_stale()const{
        return engine.ready()&&(engine.draft.solver!=engine.active.solver||engine.draft.automatic_dt!=engine.active.automatic_dt||engine.draft.dt_ms!=engine.active.dt_ms||engine.draft.spatial_order!=engine.active.spatial_order);
    }
    void inspect_solver_material(){
        if(!engine.model||background.busy()||model_page_simulation_locked())return;
        const auto selected=engine.model;solver_facts_model=selected;solver_facts_ready=false;solver_check_requested=false;
        start_background("Inspect solver material",[this,selected](CpuTask& task){
            SolverFacts facts;facts.minimum_vs=std::numeric_limits<double>::infinity();std::uint64_t hash=1469598103934665603ull;
            try{const auto& p=selected->physical;wave3d::require_valid_grid_geometry(p.grid);const auto n=p.grid.physical_cell_count();
                if(p.vp_m_s.size()!=n||p.vs_m_s.size()!=n||p.density_kg_m3.size()!=n)throw std::invalid_argument(u8"缺少完整 Vp、Vs、ρ");
                for(std::size_t i=0;i<n;++i){if(i%65536==0)task.control().checkpoint(i,n,"Inspect solver material");
                    const auto vp=p.vp_m_s[i],vs=p.vs_m_s[i],rho=p.density_kg_m3[i];
                    if(!std::isfinite(vp)||!std::isfinite(vs)||!std::isfinite(rho)||vp<=0||vs<=0||rho<=0||double(vp)*vp<=4./3*double(vs)*vs)throw std::invalid_argument(u8"物性存在非有限值或不满足各向同性弹性约束");
                    facts.maximum_vp=std::max(facts.maximum_vp,double(vp));facts.minimum_vs=std::min(facts.minimum_vs,double(vs));
                    for(float v:{vp,vs,rho}){std::uint32_t bits=0;std::memcpy(&bits,&v,4);for(int b=0;b<4;++b){hash^=(bits>>(b*8))&255;hash*=1099511628211ull;}}}
                std::ostringstream id;id<<std::hex<<hash;facts.identity=id.str();
            }catch(const OperationCancelled&){throw;}catch(const std::exception& e){facts.error=e.what();}
            task.on_main([this,selected,facts]{if(engine.model==selected){solver_facts=facts;solver_facts_ready=true;solver_check_cached=false;}});
        },false);
    }
    void update_solver_checks(){
        auto& page=solver_page();const auto& c=engine.draft;page.stability=page.dispersion=page.memory=u8"待检查";page.check_detail.clear();page.plan_checked=page.plan_valid=false;page.plan_problem.clear();solver_plan_invalid=false;solver_plan_error.clear();
        if(!engine.model||!solver_facts_ready)return;
        try{
            if(!solver_facts.error.empty())throw std::invalid_argument(solver_facts.error);
            const auto& material=engine.model->physical.grid;const auto g=grid(c);
            if(material.nx!=g.nx||material.ny!=g.ny||material.nz!=g.nz||material.dx_m!=g.dx_m||material.dy_m!=g.dy_m||material.dz_m!=g.dz_m)throw std::invalid_argument(u8"模型与配置网格不兼容");
            const auto dt=resolved_time_step(c,solver_facts.maximum_vp),upper=wave3d::elastic_cfl_dt_limit_s(g,solver_facts.maximum_vp,.5)*2;
            const auto steps=resolved_step_count(c,dt);const bool stable=std::isfinite(dt)&&dt>0&&dt<=wave3d::elastic_cfl_dt_limit_s(g,solver_facts.maximum_vp,c.automatic_dt&&c.solver.duration_enabled?c.solver.cfl_safety:.85);
            page.stability=stable?u8"通过":u8"超限";
            const bool dispersion=solver_facts.minimum_vs/(c.frequency*std::max({g.dx_m,g.dy_m,g.dz_m}))>=5&&std::isfinite(c.frequency)&&c.frequency>0&&c.frequency*dt<=.05;
            page.dispersion=dispersion?u8"通过":u8"不足";
            std::ostringstream detail;detail<<u8"稳定性：基于实际最大 Vp、当前阶数和网格；dt="<<dt<<u8" s，上限="<<upper<<u8" s。\n频散：现有 5 点/最短 S 波波长及 20 样本/周期设计检查；非严格误差界。\n实际步数="<<steps<<u8"，结束时间="<<steps*dt<<" s。";
            page.legacy_duration=c.solver.duration_enabled?c.solver.duration_s:c.steps*dt;
            Config planning=c;planning.steps=int(steps);
            PartitionRequest request;
            if(c.solver.multiple){request=c.solver.partition;if(request.devices.empty()){page.memory=u8"待规划";page.check_detail=detail.str();return;}}
            else{auto d=std::find_if(page.devices.begin(),page.devices.end(),[&](const auto& d){return c.solver.device_id.empty()?d.gl_compatible:d.id==c.solver.device_id;});
                if(d==page.devices.end()||!d->gl_compatible)throw std::invalid_argument(u8"设备缺失或不兼容当前显示上下文");request.devices={d->id};}
            auto plan=make_partition_plan(planning,page.devices,request,page.identity);
            page.memory=plan.valid()?u8"可用":u8"不通过";detail<<'\n'<<(plan.valid()?u8"显存：使用实际可用量，预留 512 MiB；初始化仍需重新检查。":plan.error);
            if(c.solver.multiple){page.plan_checked=true;page.plan_valid=plan.valid();page.plan_problem=plan.error;detail<<u8"\n仅规划预览；尚未接入多 GPU 执行。";solver_plan_invalid=!plan.valid();solver_plan_error=plan.error;}
            page.check_detail=detail.str();
        }catch(const std::exception& e){page.stability=page.dispersion=page.memory=u8"不通过";page.check_detail=e.what();}
    }
    void sync_solver_page(){
        auto& page=solver_page();if(!page.editing)page.preview.reset();page.config=&engine.draft;page.locked=model_page_simulation_locked()||engine.running;page.busy=background.busy();page.model_available=bool(engine.model);
        if(!solver_device_queried)refresh_solver_devices();
        if(solver_facts_model.lock()!=engine.model){solver_facts_ready=false;solver_check_cached=false;page.identity.clear();}
        if(solver_check_requested&&!solver_facts_ready&&!page.busy&&!page.locked)inspect_solver_material();
        if(engine.model&&solver_facts_ready&&solver_facts.error.empty())try{
            int precision=0;
#ifdef WAVE3D_ENABLE_CUDA
            precision=wave3d::cuda::CudaForwardSession::propagation_precision_id();
#endif
            page.identity=partition_identity(engine.draft,solver_facts.identity,precision);
        }catch(...){page.identity.clear();}
        if(!solver_check_cached||!same_configuration(solver_checked_config,engine.draft)){
            solver_checked_config=engine.draft;solver_check_cached=true;update_solver_checks();}
        if(page.editing&&page.plan.identity!=page.identity&&!page.plan.parts.empty()){page.plan.error=u8"模型或配置已变化，请重新划分";}
    }
