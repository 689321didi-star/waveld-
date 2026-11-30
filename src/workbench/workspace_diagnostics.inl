#ifdef WAVE3D_ENABLE_CUDA
    wave3d::WavefieldFiniteCheck finite_check;
    std::uint64_t finite_revision=std::numeric_limits<std::uint64_t>::max();
    std::size_t finite_step=0;
    int finite_quantity=-1;
    std::array<std::size_t,2> finite_checked_steps{{std::numeric_limits<std::size_t>::max(),std::numeric_limits<std::size_t>::max()}};
    std::string finite_failure;
    // Once per completed controller batch, also while minimized/rendering disabled.
    // A paused frame is rechecked only when its session, step, or quantity changes.
    void diagnose_wavefield(){
        if(finite_revision!=engine.revision){finite_failure.clear();finite_revision=engine.revision;finite_checked_steps.fill(std::numeric_limits<std::size_t>::max());}
        if(!finite_failure.empty()){engine.fail_forward(finite_failure);return;}
        if(!gpu.success||!engine.ready()||engine.error||engine.stopped||!engine.steps_done)return;
        const int quantity=component==4?4:3;
        if(finite_checked_steps[quantity==4]==engine.steps_done)return;
        const auto revision=engine.revision;const auto step=engine.steps_done;
        try{
            const auto result=finite_check.check(engine.solver()->device_wavefield_view(),quantity);
            finite_revision=revision;finite_step=step;finite_quantity=quantity;finite_checked_steps[quantity==4]=step;finite_failure.clear();
            if(!result.finite){
                const auto timing=engine.solver()->last_completed_step();char message[512];
                std::snprintf(message,sizeof(message),u8"数值异常：%s 出现 NaN/Inf；会话 %llu，完成步 %zu，物理域及吸收层节点 (%d, %d, %d)，速度时间 %.9g s，应力时间 %.9g s。已停止推进，保留当前场和记录。",
                    quantity==4?u8"压力":u8"速度模（Vx/Vy/Vz）",static_cast<unsigned long long>(revision),step,
                    result.domain_index[0],result.domain_index[1],result.domain_index[2],timing?timing->velocity_time_s:0,timing?timing->stress_time_s:0);
                finite_failure=message;engine.fail_forward(finite_failure);
            }
        }catch(const std::exception& e){
            finite_revision=revision;finite_step=step;finite_quantity=quantity;
            finite_failure=std::string(u8"数值诊断执行失败；会话 ")+std::to_string(revision)+u8"，完成步 "+std::to_string(step)+": "+e.what();
            engine.fail_forward(finite_failure);
        }
    }
#endif
