    std::unique_ptr<SegyOutputTask> record_output_task;
    bool record_output_job=false;
    std::uint64_t record_output_revision=0;
    wave3d::ui::RecordOutputEditor& record_output_page(){return seven_regions.parameter_inspector.record_output_editor;}
    void record_output_message(const std::string& text,bool error=false){auto& page=record_output_page();page.message=text;page.error=error;}
    bool begin_record_output(){
        if(record_output_task&&record_output_task->active()){if(record_output_revision==engine.revision)return true;abort_record_output(u8"会话已变化");}
        try{
            if(source_page_sequence_pending()&&!engine.sequence)throw std::runtime_error(u8"任意炮点序列尚未接入执行，不能用单炮或旧规则炮序代替。");
            if(!engine.ready()||engine.steps_done)throw std::runtime_error(u8"请从已初始化会话的第 0 步开始新的输出任务。");
            const auto& output=engine.draft.record_output;
            Record planned=engine.record;planned.samples=engine.planned_steps();SegyOutputTask::preflight(planned,7,false,output);
            std::vector<std::int32_t> shots;if(engine.sequence)for(std::size_t i=engine.shot;i<shot_count(engine.active);++i)shots.push_back(std::int32_t(i+1));else shots.push_back(engine.record.shot_id);
            if(engine.sequence&&source_page_sequence_pending()){
                std::vector<const ShotPointDraft*> enabled;for(const auto& p:source_page().sequence.points)if(p.enabled)enabled.push_back(&p);
                if(enabled.size()!=shots.size())throw std::runtime_error(u8"待运行炮序与当前生效规则炮序不一致，不能导出为另一套炮号。");
                for(std::size_t i=0;i<shots.size();++i){const auto actual=source(engine.active,engine.active_model->physical,shots[i]-1).physical_location;const auto& p=*enabled[i];
                    if(p.id!=std::uint64_t(shots[i])||p.position!=std::array<double,3>{actual.x_m,actual.y_m,actual.z_m})throw std::runtime_error(u8"任意炮序尚未接入执行；炮号、顺序与位置必须匹配当前生效规则炮序。");}}
            if(engine.sequence)for(auto id:shots){planned.source=source(engine.active,engine.active_model->physical,id-1);planned.shot_id=id;SegyOutputTask::preflight(planned,7,false,output);}
            record_output_task=std::make_unique<SegyOutputTask>();record_output_task->begin(output,std::move(shots),7);record_output_revision=engine.revision;
            record_output_message(u8"输出任务已冻结，完成每炮后写入 SEG-Y。");return true;
        }catch(const std::exception& e){record_output_message(std::string(u8"输出准备失败：")+e.what(),true);return false;}
    }
    void abort_record_output(const char* reason){
        if(record_output_task&&record_output_task->active())try{record_output_task->abort(reason);record_output_message(std::string(u8"输出已中止：")+reason);}catch(const std::exception& e){record_output_message(std::string(u8"输出中止清理失败：")+e.what(),true);}
    }
    void record_output_saved(){
        if(!record_output_task)return;
        record_output_message(record_output_task->complete()?u8"SEG-Y 输出完成："+record_output_task->directory().u8string():
            u8"已归档 "+std::to_string(record_output_task->completed_shots())+u8" 炮；任务尚未全部完成。");
    }
    bool finish_record_output_job(CpuTask::Result result){
        if(!record_output_job)return false;record_output_job=false;
        if(result==CpuTask::Result::Success)return false;
        const auto error=background.error();const bool export_error=!task_sequence||result==CpuTask::Result::Cancelled||error.rfind("SEG-Y:",0)==0;
        abort_record_output(export_error?u8"导出失败或取消":u8"下一炮准备失败");
        if(!export_error)return false;
        if(task_sequence)engine.fail_sequence_task();engine.running=false;task_resume=task_sequence=false;
        record_output_message(std::string(u8"记录导出失败：")+(error.empty()?u8"操作已取消":error),true);return true;
    }
    void poll_record_output(){
        if(background.busy()||!record_output_task||!record_output_task->active())return;
        if(engine.stopped||engine.error||record_output_revision!=engine.revision){abort_record_output(u8"模拟终止、错误或会话发生变化");return;}
        if(!engine.record.source_complete||engine.sequence_task())return;
        const auto* record=&engine.record;
        start_background("Write SEG-Y shot",[this,record](CpuTask& task){
            try{record_output_task->append(*record);}catch(const OperationCancelled&){throw;}catch(const std::exception& e){throw std::runtime_error(std::string("SEG-Y:")+e.what());}
            task.on_main([this]{record_output_saved();});
        },false);record_output_job=true;
    }
    void sync_record_output_page(){
        auto& page=record_output_page();page.config=&engine.draft.record_output;page.source=&source_page();
        page.locked=model_page_simulation_locked()||engine.running;page.busy=background.busy();
    }
