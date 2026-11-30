    template<class F>void start_background(const char* label,F function,bool resume=true,bool sequence_job=false){
        if(background.busy())throw std::runtime_error("A model or file operation is already active");
        task_resume=resume&&engine.running;task_revision=engine.revision;task_step=engine.steps_done;task_sequence=sequence_job;
        engine.running=false;
        try{background.start(label,std::move(function));}catch(...){engine.running=task_resume;throw;}
        engine.error=false;
    }
    void poll_background(){
        if(!background.poll())return;
        const auto result=background.result();
        finish_model_page_task(result);
        if(finish_experiment_preflight(result))return;
        if(finish_record_output_job(result))return;
        if(result==CpuTask::Result::Success){engine.error=false;}
        else{
            if(task_sequence)engine.fail_sequence_task();
            engine.error=result==CpuTask::Result::Failed;
            engine.message=std::string(AppUi::text(background.label().c_str()))+": "+AppUi::text(background.error().c_str());
        }
        if(!task_sequence&&task_resume&&engine.revision==task_revision&&engine.steps_done==task_step&&engine.ready()&&!engine.finished()&&!engine.stopped)engine.running=true;
        task_resume=task_sequence=false;
    }
    void task_controls(){
        if(!background.busy()&&engine.recovery_path().empty())return;
        const auto* v=ImGui::GetMainViewport();
        ImGui::SetNextWindowPos({v->WorkPos.x+v->WorkSize.x*.5f,v->WorkPos.y+90},ImGuiCond_Always,{.5f,0});
        ImGui::SetNextWindowSize({std::min(740.f,v->WorkSize.x-32),0});
        W::Begin("Model / file operation###Wave3D.Operation",nullptr,ImGuiWindowFlags_AlwaysAutoResize|ImGuiWindowFlags_NoDocking|ImGuiWindowFlags_NoSavedSettings);
        if(background.busy()){
            ++background_frames;const auto progress=background.progress();W::TextWrapped("%s",AppUi::text(background.label().c_str()));
            W::TextWrapped("%s",AppUi::text(progress.phase.empty()?"Preparing operation":progress.phase.c_str()));
            if(progress.total){char count[96];std::snprintf(count,sizeof(count),"%llu / %llu",static_cast<unsigned long long>(progress.completed),static_cast<unsigned long long>(progress.total));
                ImGui::ProgressBar(float(double(progress.completed)/double(progress.total)),{-1,0},count);}
            else W::TextDisabled("Working; progress is reported at stage boundaries");
            ImGui::BeginDisabled(!background.cancelable());if(W::Button("Cancel operation"))background.request_cancel();ImGui::EndDisabled();
            if(!background.cancelable())W::TextWrapped("Committing resources / restoring record; please wait");
            W::TextWrapped("The solver is paused while this operation uses its model or record.");
        }
        if(!engine.recovery_path().empty()){
            W::TextWrapped("Receiver recovery file: %s",engine.recovery_path().u8string().c_str());
            W::TextWrapped("This file restores receiver samples; the previous wavefield cannot be resumed.");
            ImGui::BeginDisabled(background.busy()||engine.ready()||engine.record.samples!=0);
            if(W::Button("Restore receiver record"))file_operation([&]{restore_record_async();});ImGui::EndDisabled();
            if(W::Button("Open recovery folder")){const auto folder=engine.recovery_path().parent_path();ShellExecuteW(nullptr,L"open",folder.c_str(),nullptr,nullptr,SW_SHOWNORMAL);}
        }
        ImGui::End();
    }
    void prepare_model_async(){
        const auto config=engine.draft;
        start_background("Generate model",[this,config](CpuTask& task){
            auto next=std::make_shared<Model>(generate(config));task.control().begin_commit();
            task.on_main([&]{engine.model=std::move(next);engine.imported=false;engine.model_path.clear();engine.pending=true;engine.message="Model draft generated; click Initialize model to apply";});
        });
    }
    bool active_model_imported=false;
    void initialize_async(bool use_draft=true,bool run=false,bool single_step=false,
                          std::filesystem::path prefix={},SequenceOutputMode mode=SequenceOutputMode::RawSegy,bool preflight=false){
        if(use_draft&&source_page_sequence_pending())
            throw std::runtime_error(u8"任意炮点序列尚未接入执行；不能用旧的规则炮点网格代替。请切回单炮，或等待序列执行接口接入。");
        if(!engine.recovery_path().empty()&&std::filesystem::exists(engine.recovery_path()))
            throw std::runtime_error(AppUi::text("Restore the retained receiver record before preparing a new CUDA session"));
        const Config config=use_draft?engine.draft:engine.active;
        auto selected_model=use_draft?engine.model:engine.active_model;
        const auto initial_model=engine.model;
        const bool generate_model=use_draft&&!engine.imported;
        const bool imported_model=engine.imported;
        auto path=engine.model_path;int shot=use_draft?0:engine.shot;
        if(!use_draft&&std::size_t(shot)==shot_count(config))--shot;
        start_background(preflight?u8"实验预检":"Prepare CUDA session",[this,config,selected_model,initial_model,generate_model,imported_model,path,shot,use_draft,run,single_step,prefix,mode,preflight](CpuTask& task)mutable{
            if(generate_model){selected_model=std::make_shared<Model>(generate(config));path.clear();}
            auto prepared=Controller::prepare_session(config,selected_model,shot);
            if(preflight){
                auto planned=Controller::planned_record(prepared);
                SegyOutputTask::preflight(planned,7,false,config.record_output);
                SegyOutputTask::preflight_directory(config.record_output);
            }
            auto recovery=engine.prepare_recovery();task.control().begin_commit();
            task.control().checkpoint(0,1,"Committing CUDA session");
            task.on_main([&]{
                if(preflight&&(engine.model!=initial_model||!same_configuration(config,engine.draft)))
                    throw std::runtime_error(u8"预检期间配置已变化，请重新预检。");
                engine.commit_session(prepared,&recovery);
                bind_workspace_model(selected_model);
                if(use_draft){if(engine.draft.solver.duration_enabled)engine.draft.steps=engine.active.steps;engine.model=selected_model;engine.model_path=std::move(path);engine.pending=false;active_model_imported=imported_model;}
                leave_imported_model_preview();
                engine.running=run;engine.sequence=false;engine.message="3D session initialized; ready to run";peak=0;
                if(!prefix.empty())engine.arm_sequence(prefix,mode);
                if((run||single_step||!prefix.empty())&&!begin_record_output()){engine.running=engine.sequence=false;return;}
                else if(single_step)step_existing_session();
                if(preflight)accept_experiment_preflight();else if(!use_draft)renew_experiment_preflight_after_reset();
            });
        },!preflight);
    }
    void restore_after_model_commit(CpuTask& task){
        std::filesystem::path recovery;
        task.on_main([&]{recovery=engine.recovery_path();});
        if(recovery.empty())return;
        auto file=read_native_record(recovery);
        file.record.output_sampling=file.output_sampling;file.record.source_complete=file.source_complete;
        task.on_main([&]{engine.finish_recovery(std::move(file.record));});
    }
    void apply_survey_async(){
        if(source_page_sequence_pending())
            throw std::runtime_error(u8"任意炮点序列尚未接入执行，不能作为旧的规则炮点网格应用。");
        if(!engine.ready()||!engine.active_model)throw std::runtime_error("Initialize a model before applying the survey");
        if(!gpu.success)throw std::runtime_error(gpu.name[0]?gpu.name:AppUi::text("CUDA solver unavailable"));
        if(!engine.recovery_path().empty()&&std::filesystem::exists(engine.recovery_path()))
            throw std::runtime_error(AppUi::text("Restore the retained receiver record before preparing a new CUDA session"));
        const auto config=survey_configuration(engine.active,engine.draft);const auto selected=engine.active_model;
        const auto input_error=configuration_input_error(config,true);if(!input_error.empty())throw std::invalid_argument(input_error);
        start_background("Apply current survey",[this,config,selected](CpuTask& task){
            auto prepared=Controller::prepare_session(config,selected,0);auto recovery=engine.prepare_recovery();task.control().begin_commit();
            task.on_main([&]{engine.commit_session(prepared,&recovery);
                bind_workspace_model(selected);
                engine.pending=!same_configuration(engine.draft,engine.active)||engine.imported!=active_model_imported||(engine.imported&&engine.model!=engine.active_model);
                leave_imported_model_preview();
                project_markers=true;std::fill_n(fit_slices,3,true);
                engine.running=engine.sequence=false;peak=0;engine.message="Survey applied at step zero; other staged settings retained";});
        });
    }
    // Shared native-model staging: CPU geometry preparation first, one owner-
    // thread publication. This preserves the existing source/receiver index rule.
    static Config model_import_configuration(Config staged,const Model& next){
        const auto& g=next.physical.grid;
        if(std::isfinite(staged.spacing)&&staged.spacing>0){const double factor=double(g.dx_m)/staged.spacing;
            for(int axis=0;axis<3;++axis){staged.source[axis]*=factor;staged.receiver_origin[axis]*=factor;}
            for(int axis=0;axis<2;++axis)staged.receiver_spacing[axis]*=factor;
            if(staged.receiver_line_end)for(auto& value:*staged.receiver_line_end)value*=factor;
            staged.shot_dx*=factor;staged.shot_dy*=factor;}
        staged.spacing=g.dx_m;staged.custom_model=false;staged.regions.clear();
        staged.nx=int(g.nx);staged.ny=int(g.ny);staged.nz=int(g.nz);staged.pml=int(g.x_boundary.lower_absorbing);staged.free_top=next.free_top;
        (void)grid(staged);return staged;
    }
    void publish_model_preview(Config staged,std::shared_ptr<Model> next,std::string native_path){
        std::string message="Imported model preview; click Initialize model to apply";
        // Keep the active CUDA session, model, records and revision intact.
        engine.draft=std::move(staged);engine.model=std::move(next);engine.model_path=std::move(native_path);
        engine.imported=true;engine.pending=true;engine.message=std::move(message);engine.error=false;
        preview_imported_model();configuration_page=0;model_tab_request=0;
    }
    void load_model_async(std::filesystem::path path){
        start_background("Load S3DM model",[this,path,config=engine.draft](CpuTask& task){
            auto next=std::make_shared<Model>(read_s3dm(path,config.grid_limits,config.spatial_order));
            auto staged=model_import_configuration(config,*next);auto native_path=path.u8string();
            task.control().begin_commit();task.control().checkpoint(0,1,"Staging imported model");
            task.on_main([&]{publish_model_preview(std::move(staged),std::move(next),std::move(native_path));});
        });
    }
    void load_run_async(std::filesystem::path path){
        start_background("Load run configuration",[this,path](CpuTask& task){
            std::string linked;auto next=read_config(path,linked);std::shared_ptr<Model> next_model;
            std::filesystem::path model_path;
            if(linked.empty())next_model=std::make_shared<Model>(generate(next));
            else{model_path=std::filesystem::u8path(linked);if(model_path.is_relative())model_path=path.parent_path()/model_path;next_model=std::make_shared<Model>(read_s3dm(model_path,next.grid_limits,next.spatial_order));}
            validate(next,*next_model);auto recovery=engine.prepare_recovery(false);task.control().begin_commit();
            task.control().checkpoint(0,1,"Committing run configuration");
            task.on_main([&]{engine.commit_run(next,std::move(next_model),model_path,&recovery,true);});
            if(recovery)restore_after_model_commit(task);
        });
    }
    void load_raw_model_async(std::array<std::filesystem::path,3> paths,bool big_endian){
        const auto config=engine.draft;
        start_background("Import raw material volumes",[this,config,paths,big_endian](CpuTask& task){
            auto next=std::make_shared<Model>(read_raw_materials(config,paths,big_endian));task.control().begin_commit();
            task.on_main([&]{engine.model=std::move(next);engine.model_path.clear();engine.imported=true;engine.pending=true;
                engine.draft.custom_model=false;engine.draft.regions.clear();selected_material_region=0;
                engine.error=false;engine.message="Raw model staged; initialize to apply, save S3DM before saving its configuration";
                configuration_page=0;model_tab_request=0;});
        });
    }
    void save_model_async(std::filesystem::path path,bool vti=false,VtiEncoding encoding=VtiEncoding::Appended){
        const auto config=engine.draft;auto selected=engine.model;
        const bool generate_model=vti?!selected:!engine.imported;
        start_background(vti?"Export model VTI":"Save S3DM model",[this,path,vti,encoding,config,selected,generate_model](CpuTask& task)mutable{
            if(generate_model){selected=std::make_shared<Model>(generate(config));validate(config,*selected);}
            if(!selected)throw std::runtime_error("No model available");
            if(vti)write_vti(path,*selected,encoding);else write_s3dm(path,*selected);
            task.on_main([&]{if(generate_model){engine.model=selected;engine.imported=false;engine.model_path.clear();engine.pending=true;}
                else if(!vti&&engine.imported&&engine.model==selected)engine.model_path=path.u8string();
                engine.message=vti?"Model VTI exported":"S3DM model saved";});
        });
    }
    void save_run_async(std::filesystem::path path){
        const auto config=engine.draft;auto linked=engine.model_path;const bool imported=engine.imported;
        start_background("Save run configuration",[this,path,config,linked,imported](CpuTask& task)mutable{
            if(imported&&linked.empty())throw std::runtime_error("Save the imported S3DM model before saving its configuration");
            if(!linked.empty()){std::error_code error;auto relative=std::filesystem::relative(std::filesystem::u8path(linked),path.parent_path(),error);if(!error)linked=relative.u8string();}
            write_config(path,config,linked);task.on_main([&]{engine.message="Run configuration saved";});
        });
    }
    void import_record_async(std::filesystem::path path){
        start_background("Import record",[this,path](CpuTask& task){
            auto loaded=read_record_file(path);task.control().begin_commit();
            task.on_main([&]{engine.commit_import(std::move(loaded.record),std::move(loaded.provenance));trace_source=1;});
        });
    }
    void restore_record_async(){
        const auto path=engine.recovery_path();
        start_background("Restore receiver record",[this,path](CpuTask& task){
            auto file=read_native_record(path);file.record.output_sampling=file.output_sampling;file.record.source_complete=file.source_complete;
            task.control().begin_commit();task.on_main([&]{engine.finish_recovery(std::move(file.record));});
        },false);
    }
    void export_record_async(std::filesystem::path path,int format){
        auto snapshot=std::make_shared<Record>(borrow_record(engine.record));
        start_background("Export receiver record",[this,path,format,snapshot](CpuTask& task){
            if(!snapshot->samples)throw std::runtime_error("No recorded samples available");
            if(format==0)write_native_record(path,*snapshot,snapshot->output_sampling,snapshot->source_complete);
            else if(format==1)write_native_record_sampled(path,*snapshot,snapshot->output_sampling,snapshot->source_complete);
            else if(format==2)write_segy(path,*snapshot);
            else write_segy_sampled(path,*snapshot,snapshot->output_sampling,snapshot->source_complete);
            task.on_main([&]{engine.message="Receiver record exported";});
        });
    }
    void sequence_async(){
        const auto descriptor=engine.sequence_task();if(!descriptor)return;
        const auto job=*descriptor;
        const bool configured_output=record_output_task&&record_output_task->active();
        start_background("Export / prepare next shot",[this,job,configured_output](CpuTask& task){
            if(configured_output){try{record_output_task->append(*job.record);}catch(const OperationCancelled&){throw;}catch(const std::exception& e){throw std::runtime_error(std::string("SEG-Y:")+e.what());}}
            else Controller::export_sequence_task(job);
            PreparedSession prepared;RecoveryPlan recovery;
            if(std::size_t(job.next_shot)<shot_count(job.config)){
                prepared=Controller::prepare_session(job.config,job.model,job.next_shot);recovery=engine.prepare_recovery();
            }
            task.control().begin_commit();task.on_main([&]{engine.complete_sequence_task(job,prepared.inputs?&prepared:nullptr,&recovery);if(configured_output){record_output_revision=engine.revision;record_output_saved();}});
        },false,true);
        record_output_job=configured_output;
    }
    void export_wave_async(std::filesystem::path path,VtiEncoding encoding){
#ifdef WAVE3D_ENABLE_CUDA
        if(!engine.solver())throw std::runtime_error("Initialize the solver first");
        const auto field=engine.solver()->device_wavefield_view();const auto timing=engine.solver()->last_completed_step();
        start_background("Export wavefield VTI",[this,path,encoding,field,timing](CpuTask& task){
            const auto& g=field.grid;
            const float* fields[]{field.vx_m_s.data(),field.vy_m_s.data(),field.vz_m_s.data(),field.sxx_pa.data(),field.syy_pa.data(),field.szz_pa.data(),field.sxy_pa.data(),field.sxz_pa.data(),field.syz_pa.data()};
            std::vector<float> staging;
            write_wave_vti(path,g,[&](int c,std::size_t z,std::vector<float>& plane){
                const int hx=c==0||c==6||c==7,hy=c==1||c==6||c==8,hz=c==2||c==7||c==8;
                const auto width=g.nx+hx,height=g.ny+hy,area=width*height;staging.resize(area*(hz+1));
                task.on_main([&]{
                    try{for(int dz=0;dz<=hz;++dz){const auto start=g.linear_index(g.physical_origin_x()-hx,g.physical_origin_y()-hy,g.physical_origin_z()+z-hz+dz);
                        wave3d::cuda::check(cudaMemcpy2D(staging.data()+dz*area,width*sizeof(float),fields[c]+start,g.allocated_nx()*sizeof(float),width*sizeof(float),height,cudaMemcpyDeviceToHost),"export wavefield plane");}}
                    catch(...){task_resume=false;engine.cancel();throw;}
                });
                for(std::size_t y=0;y<g.ny;++y)for(std::size_t x=0;x<g.nx;++x){double sum=0;
                    for(int dz=0;dz<=hz;++dz)for(int dy=0;dy<=hy;++dy)for(int dx=0;dx<=hx;++dx)sum+=staging[(x+dx)+width*(y+dy)+area*dz];
                    plane[x+g.nx*y]=float(sum/((hx+1)*(hy+1)*(hz+1)));}
            },timing?timing->stress_time_s:0,timing?timing->velocity_time_s:0,encoding);
            task.on_main([&]{engine.message="Cell-centred wavefield VTI exported";});
        });
#else
        (void)path;(void)encoding;throw std::runtime_error("CUDA solver unavailable");
#endif
    }
