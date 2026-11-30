    bool experiment_preflight_job=false,experiment_preflight_passed=false,experiment_preflight_failed=false;
    Config experiment_preflight_config;
    std::weak_ptr<Model> experiment_preflight_model;
    std::uint64_t experiment_preflight_revision=0;
    std::string experiment_preflight_message;
    bool experiment_preflight_current()const{
        return experiment_preflight_passed&&engine.ready()&&!engine.error&&!engine.pending&&
            experiment_preflight_revision==engine.revision&&experiment_preflight_model.lock()==engine.model&&
            same_configuration(experiment_preflight_config,engine.draft)&&!source_page_sequence_pending();
    }
    bool can_experiment_preflight()const{
        return engine.model&&gpu.success&&!background.busy()&&!engine.running&&
            (!engine.ready()||(!control_started&&engine.steps_done==0));
    }
    const char* experiment_preflight_hint()const{
        if(background.busy())return experiment_preflight_job?u8"实验预检中，请稍候":u8"实验预检：请等待当前操作完成";
        if(!engine.model)return u8"实验预检：请先导入模型";
        if(!gpu.success)return u8"实验预检：当前 CUDA 设备不可用";
        if(!can_experiment_preflight())return u8"实验预检：请先终止并重置当前正演";
        return u8"实验预检：检查配置、输出及 GPU，并准备正演会话";
    }
    void refresh_experiment_preflight(){
        if(experiment_preflight_passed&&!experiment_preflight_current()){
            experiment_preflight_passed=false;
            experiment_preflight_message=u8"配置或会话已变化，请重新进行实验预检。";
        }
    }
    void accept_experiment_preflight(){
        experiment_preflight_config=engine.draft;experiment_preflight_model=engine.model;
        experiment_preflight_revision=engine.revision;experiment_preflight_passed=true;experiment_preflight_failed=false;
        experiment_preflight_message=u8"实验预检通过，可以启动正演。";
        record_output_page().message.clear();record_output_page().error=false;
    }
    void renew_experiment_preflight_after_reset(){
        if(experiment_preflight_passed&&!engine.pending&&experiment_preflight_model.lock()==engine.model&&
            same_configuration(experiment_preflight_config,engine.draft))experiment_preflight_revision=engine.revision;
    }
    void experiment_preflight(){
        if(!can_experiment_preflight())return;
        experiment_preflight_passed=false;experiment_preflight_failed=false;experiment_preflight_message.clear();
        try{
            const auto error=configuration_input_error(engine.draft,engine.imported);
            if(!error.empty())throw std::invalid_argument(error);
            if(engine.draft.solver.multiple)throw std::runtime_error(u8"多 GPU 尚未接入执行，请选择单 GPU。" );
            experiment_preflight_job=true;
            initialize_async(true,false,false,{},SequenceOutputMode::RawSegy,true);
        }catch(const std::exception& e){
            experiment_preflight_job=false;experiment_preflight_failed=true;
            experiment_preflight_message=std::string(u8"实验预检未通过：")+AppUi::text(e.what());
            engine.error=true;engine.message=experiment_preflight_message;
        }
    }
    bool finish_experiment_preflight(CpuTask::Result result){
        if(!experiment_preflight_job)return false;experiment_preflight_job=false;task_resume=task_sequence=false;
        engine.running=engine.sequence=false;
        if(result==CpuTask::Result::Success&&experiment_preflight_current()){
            engine.error=false;engine.message=experiment_preflight_message;return true;
        }
        experiment_preflight_passed=false;experiment_preflight_failed=result!=CpuTask::Result::Cancelled;
        experiment_preflight_message=result==CpuTask::Result::Cancelled?u8"实验预检已取消，请重新预检。":
            std::string(u8"实验预检未通过：")+AppUi::text(background.error().empty()?"Configuration changed during preparation":background.error().c_str());
        engine.error=experiment_preflight_failed;engine.message=experiment_preflight_message;return true;
    }
    void start_preflighted_run(){
        if(!experiment_preflight_current())return;
        start_run(true);
        if(!engine.running&&record_output_page().error){
            experiment_preflight_passed=false;experiment_preflight_failed=true;
            experiment_preflight_message=record_output_page().message;
        }
    }
