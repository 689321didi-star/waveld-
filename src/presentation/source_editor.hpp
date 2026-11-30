#pragma once
#include "model_grid_editor.hpp"
#include "readable_number_field.hpp"
#include "../workbench/source_sequence_draft.hpp"
#include "source_waveform_preview.hpp"
#include "source_mechanism_preview.hpp"
#include <cstdio>
#include <functional>

namespace wave3d::ui {
struct SourceEditor {
    workbench::Config* config=nullptr;
    const PhysicalModel* material_model=nullptr;
    workbench::SourceSequenceDraft sequence;
    SourceWaveformPreview waveform;
    SourceMechanismPreview mechanism_preview;
    bool locked=false,busy=false,model_available=false;
    std::function<void()> changed;
    std::function<std::string(const std::array<double,3>&)> position_error;
    std::array<double,3> generator_start{},generator_end{};
    int generator_count=1;
    bool replace_confirmed=false;
    using Properties=ModelGridEditor;

    bool editable()const{return config&&!locked&&!busy;}
    const char* edit_reason()const{return editable()?nullptr:locked?u8"请先终止当前模拟":u8"操作处理中";}
    void notify(){if(changed)changed();}
    void control_tip(std::string_view summary={})const{
        Properties::summary_tip(editable()?summary:edit_reason());
    }
    static void error(const std::string& message){
        if(message.empty())return;ImGui::PushStyleColor(ImGuiCol_Text,Appearance::error_color);
        ImGui::TextWrapped("%s",message.c_str());ImGui::PopStyleColor();
    }
    static void note(const char* message){ImGui::PushStyleColor(ImGuiCol_Text,ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));ImGui::TextWrapped("%s",message);ImGui::PopStyleColor();}
    bool xyz(const char* id,double* p){
        bool edited=false;const char* axes[]{u8"X（东）",u8"Y（北）",u8"Z（下）"};ImGui::PushID(id);
        Properties::vector([&](int a){edited|=readable_number_field("##Value",p[a],"",.5f);
            Properties::value_tip(axes[a],"m",edit_reason(),model_available?u8"":u8"加载模型后检查位置范围。");});ImGui::PopID();return edited;
    }
    bool scalar(const char* id,const char* name,double& value,float speed,const char* unit,
                const char* detail=nullptr){
        ImGui::PushID(id);Properties::label(name);
        const std::string_view input_unit=unit;
        const bool scaled=input_unit==u8"N·m"||input_unit=="Pa";
        const bool edited=readable_number_field("##Value",value,scaled?input_unit:std::string_view{},speed);
        Properties::value_tip(name,unit,edit_reason(),detail?detail:"");ImGui::PopID();return edited;
    }
    static void read_value(const char* name,double value,const char* unit){
        Properties::label(name);
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(display_quantity(value,unit,9).c_str());
    }
    bool mechanism_fields(){
        auto& c=*config;
        Properties::label(u8"矩张量机制");
        bool edited=ImGui::Combo("##Mechanism",&c.mechanism,
            u8"各向同性爆炸源 (ISO)\0双力偶剪切源 (DC)\0纯张拉源\0剪切—张拉混合源\0自定义矩张量\0");
        control_tip(u8"所有机制均加载六分量对称矩张量。");
        if(c.mechanism==workbench::FullMomentTensor){
            const auto& a=c.source_moment_nm;
            const bool complete=std::all_of(a.begin(),a.end(),[](double v){return std::isfinite(v);})&&
                std::any_of(a.begin(),a.end(),[](double v){return v!=0;});
            Properties::label(u8"六分量");
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(complete?u8"已配置":u8"待输入");
            return edited;
        }

        if(c.mechanism!=workbench::Explosion){
            edited|=scalar("Strike",u8"走向",c.strike,.5f,u8"°");
            if(!std::isfinite(c.strike)||c.strike<0||c.strike>=360)error(u8"走向必须在 [0, 360) 内。");
            edited|=scalar("Dip",u8"倾角",c.source_dip,.5f,u8"°");
            if(!std::isfinite(c.source_dip)||c.source_dip<0||c.source_dip>90)error(u8"倾角必须在 [0, 90] 内。");
            if(c.mechanism==workbench::DoubleCouple||c.mechanism==workbench::Mixed){
                const bool pure_opening=c.mechanism==workbench::Mixed&&c.tensile_angle_deg==90;
                ImGui::BeginDisabled(pure_opening);
                edited|=scalar("Rake",u8"滑动角",c.rake,.5f,u8"°");
                ImGui::EndDisabled();
                if(!pure_opening&&(!std::isfinite(c.rake)||c.rake< -180||c.rake>180))
                    error(u8"滑动角必须在 [-180, 180] 内。");
            }
            if(c.mechanism==workbench::Mixed){
                edited|=scalar("TensileAngle",u8"张拉角",c.tensile_angle_deg,.5f,u8"°");
                if(!std::isfinite(c.tensile_angle_deg)||c.tensile_angle_deg<0||c.tensile_angle_deg>90)
                    error(u8"张拉角必须在 [0, 90] 内。");
            }
        }
        edited|=scalar("Moment",c.mechanism==workbench::DoubleCouple?u8"标量地震矩":u8"矩张量尺度",
                       c.moment,1e8f,u8"N·m",u8"双击后以 N·m 输入，例如 1e11");
        if(!std::isfinite(c.moment)||c.moment<=0)error(u8"矩张量尺度必须为有限正数。");
        return edited;
    }
    struct PreviewSource {
        std::optional<PhysicalPoint3D> location;
        std::optional<workbench::SourceMaterial> local;
        std::optional<SymmetricMomentTensor> tensor;
        std::string material_error,tensor_error;
        std::size_t shot=0;
    };
    inline static constexpr int matrix_index[3][3]{{0,3,4},{3,1,5},{4,5,2}};
    PreviewSource resolve_preview()const{
        const auto& c=*config;
        PreviewSource result;
        result.location=PhysicalPoint3D{c.source[0],c.source[1],c.source[2]};
        if(sequence.multiple){
            const auto shot=std::find_if(sequence.points.begin(),sequence.points.end(),
                [](const auto& value){return value.enabled;});
            if(shot==sequence.points.end()){
                result.location.reset();
                result.tensor_error=u8"没有可预览的启用炮点。";
                return result;
            }
            result.shot=std::size_t(shot-sequence.points.begin())+1;
            result.location=PhysicalPoint3D{shot->position[0],shot->position[1],shot->position[2]};
        }
        try{
            if(material_model&&same_grid_geometry(workbench::grid(c),material_model->grid))
                result.local=workbench::source_material_at(*material_model,*result.location);
        }catch(const std::exception& e){result.material_error=e.what();}
        if(c.source_kind==0){
            try{
                if(workbench::source_needs_local_material(c)&&!result.local)
                    result.tensor_error=u8"等待与当前配置匹配的源点介质。";
                else result.tensor=workbench::resolve_source_moment(c,result.local?&*result.local:nullptr);
            }catch(const std::exception& e){result.tensor_error=e.what();}
        }
        return result;
    }
    static void exact_clipboard(const std::array<double,6>& components){
        std::string matrix;
        for(int row=0;row<3;++row)for(int column=0;column<3;++column){
            char b[64];
            const auto result=std::to_chars(b,b+sizeof(b),components[matrix_index[row][column]],
                std::chars_format::general,std::numeric_limits<double>::max_digits10);
            matrix.append(b,result.ptr);
            matrix+=column==2?'\n':'\t';
        }
        ImGui::SetClipboardText(matrix.c_str());
    }
    static int matrix_exponent(const std::array<double,6>& values){
        double magnitude=0;
        for(double v:values)if(std::isfinite(v))magnitude=std::max(magnitude,std::abs(v));
        if(magnitude==0)return 0;
        const int exponent=std::clamp(int(std::floor(std::log10(magnitude))),-300,300);
        if(std::abs(exponent)<3)return 0;
        const double factor=std::pow(10.,exponent);
        for(double v:values)if(v!=0&&v/factor==0)return 0;
        return exponent;
    }
    static std::string matrix_text(double scaled,float width){
        auto text=display_number(scaled,7);
        if(ImGui::CalcTextSize(text.c_str()).x<=width)return text;
        // On small viewports keep the exponent visible even at reduced precision.
        char compact[64];
        const auto result=std::to_chars(compact,compact+sizeof(compact),scaled,std::chars_format::general,3);
        return result.ec==std::errc{}?std::string(compact,result.ptr):text;
    }
    void draw_tensor(const PreviewSource& source){
        auto& c=*config;
        const bool custom=c.mechanism==workbench::FullMomentTensor;
        if(!source.tensor&&!custom){
            ImGui::SeparatorText(u8"矩张量 · END (N·m)");
            error(source.tensor_error);
            return;
        }
        std::array<double,6> values=c.source_moment_nm;
        if(source.tensor){
            const auto& m=*source.tensor;
            values={m.m_xx_nm,m.m_yy_nm,m.m_zz_nm,m.m_xy_nm,m.m_xz_nm,m.m_yz_nm};
        }
        const int exponent=matrix_exponent(values);
        const double factor=std::pow(10.,exponent);
        const auto heading=exponent?u8"矩张量 · END (× 10^"+std::to_string(exponent)+u8" N·m)":
            std::string(u8"矩张量 · END (N·m)");
        ImGui::SeparatorText(heading.c_str());
        constexpr const char* axis[]{"E","N","D"};
        bool edited=false;
        const auto flags=ImGuiTableFlags_SizingStretchSame|ImGuiTableFlags_BordersInnerV|ImGuiTableFlags_RowBg;
        ImGui::PushStyleVar(ImGuiStyleVar_CellPadding,{Appearance::px(4),Appearance::px(1)});
        if(ImGui::BeginTable("TensorMatrix",4,flags)){
            ImGui::TableSetupColumn("",ImGuiTableColumnFlags_WidthFixed,ImGui::GetTextLineHeight());
            for(const auto* h:axis)ImGui::TableSetupColumn(h);
            ImGui::TableHeadersRow();
            for(int row=0;row<3;++row){
                ImGui::TableNextRow();ImGui::TableNextColumn();
                ImGui::AlignTextToFramePadding();ImGui::TextUnformatted(axis[row]);
                for(int column=0;column<3;++column){
                    ImGui::TableNextColumn();
                    const auto k=matrix_index[row][column];
                    const double value=custom?c.source_moment_nm[k]:values[k];
                    if(custom&&column>=row){
                        ImGui::PushID(k);ImGui::SetNextItemWidth(-FLT_MIN);
                        ImGui::BeginDisabled(!editable());
                        const float width=ImGui::GetContentRegionAvail().x-2*ImGui::GetStyle().FramePadding.x;
                        edited|=readable_number_field("##TensorValue",c.source_moment_nm[k],"",0,matrix_text(value/factor,width));
                        ImGui::EndDisabled();
                        Properties::value_tip(u8"矩张量分量",u8"N·m",edit_reason()?edit_reason():u8"点击后以 N·m 输入");
                        ImGui::PopID();
                    }else{
                        ImGui::AlignTextToFramePadding();
                        const auto number=matrix_text(value/factor,ImGui::GetContentRegionAvail().x);
                        const auto label=Properties::elided(number.c_str(),ImGui::GetContentRegionAvail().x);
                        ImGui::TextUnformatted(label.c_str());
                        if(ImGui::IsItemHovered())ImGui::SetTooltip("%s",display_quantity(value,u8"N·m",9).c_str());
                    }
                }
            }
            ImGui::EndTable();
        }
        ImGui::PopStyleVar();
        ImGui::BeginDisabled(!source.tensor||edited);
        if(ImGui::SmallButton(u8"复制精确矩阵###CopyTensor"))exact_clipboard(values);
        ImGui::EndDisabled();
        if(!source.tensor)error(source.tensor_error);
        if(edited)notify();
    }
    static void point_label(const char* name,const PhysicalPoint3D& p){
        ImGui::TextWrapped("%s (%s, %s, %s) m",name,display_number(p.x_m,9).c_str(),
            display_number(p.y_m,9).c_str(),display_number(p.z_m,9).c_str());
    }
    void draw_source_values(const PreviewSource& source){
        if(config->source_kind==1){
            ImGui::SeparatorText(u8"地表牵引参数");
            read_value(u8"载荷幅值",config->surface_pressure_pa,"Pa");
            read_value(u8"接触尺寸 X",config->surface_width_x_m,"m");
            read_value(u8"接触尺寸 Y",config->surface_width_y_m,"m");
        }else draw_tensor(source);
        ImGui::SeparatorText(u8"源点介质与坐标");
        if(source.shot)ImGui::TextDisabled(u8"草稿启用炮点 #%zu",source.shot);
        if(source.location)point_label(u8"震源 END",*source.location);
        if(!source.local){
            if(source.material_error.empty())note(u8"物性取样节点及介质参数未解析。");
            else error(source.material_error);
            return;
        }
        point_label(u8"取样节点 END",source.local->node);
        const auto& m=source.local->material;
        const auto moduli=elastic_moduli(m);
        ImGui::TextWrapped(u8"Vp %s · Vs %s · ρ %s",display_quantity(m.vp_m_s,"m/s").c_str(),
            display_quantity(m.vs_m_s,"m/s").c_str(),display_quantity(m.density_kg_m3,u8"kg/m³").c_str());
        ImGui::TextWrapped(u8"λ %s · μ %s · ν %s",display_quantity(moduli.lambda_pa,"Pa").c_str(),
            display_quantity(moduli.shear_modulus_pa,"Pa").c_str(),
            display_number(moduli.lambda_pa/(2*(moduli.lambda_pa+moduli.shear_modulus_pa))).c_str());
    }
    void draw_source_signal(float height){
        const auto& c=*config;
        ImGui::SeparatorText(u8"震源时间函数 (STF)");
        ImGui::TextWrapped(u8"Ricker · 主频 %s · td 延迟 %s",display_quantity(c.frequency,"Hz").c_str(),
            display_quantity(c.delay,"s").c_str());
        if(c.source_kind==0&&c.delay==0)
            ImGui::TextWrapped(u8"灰 t0 = t0+td 发震与中心重合 %s",display_quantity(c.source_origin_time_s,"s").c_str());
        else if(c.source_kind==0)
            ImGui::TextWrapped(u8"蓝 t0 发震 %s · 灰 t0+td 中心 %s",display_quantity(c.source_origin_time_s,"s").c_str(),
                display_quantity(c.source_origin_time_s+c.delay,"s").c_str());
        else ImGui::TextWrapped(u8"灰 td 子波中心 %s",display_quantity(c.delay,"s").c_str());
        ImGui::PushFont(Fonts::body,Appearance::metrics.chrome_font);
        waveform.draw(c,height);
        ImGui::PopFont();
    }
    void preview_window(){
        constexpr const char* title=u8"震源预览###Source.PreviewWindow";
        constexpr const char* summary=u8"查看矩张量、辐射方向三联图和震源时间函数。";
        Properties::label(u8"震源预览");
        const bool requested=ImGui::Button(u8"详细配置…###PreviewDetails",{-1,0});
        Properties::summary_tip(summary);
        if(requested)preview_open_=true;
        if(!preview_open_)return;
        if(requested)ImGui::SetNextWindowFocus();
        const auto* viewport=ImGui::GetMainViewport();
        const float margin=Appearance::px(24);
        const float width=std::min(std::max(1400.f,Appearance::px(930)),viewport->WorkSize.x-margin);
        const float height=std::min(std::max(890.f,Appearance::px(570)),viewport->WorkSize.y-margin);
        ImGui::SetNextWindowPos({viewport->WorkPos.x+(viewport->WorkSize.x-width)*.5f,
            viewport->WorkPos.y+(viewport->WorkSize.y-height)*.5f},ImGuiCond_Appearing);
        ImGui::SetNextWindowSize({width,height},ImGuiCond_Appearing);
        ImGui::SetNextWindowSizeConstraints({std::min(width,Appearance::px(450)),std::min(height,Appearance::px(350))},
                                           {viewport->WorkSize.x,viewport->WorkSize.y});
        if(ImGui::Begin(title,&preview_open_,ImGuiWindowFlags_NoSavedSettings|ImGuiWindowFlags_NoDocking)){
            const auto source=resolve_preview();
            const float plot_height=std::clamp(ImGui::GetWindowHeight()*.28f,Appearance::px(103),Appearance::px(202));
            mechanism_preview.draw(*config,source.tensor,plot_height);
            ImGui::Spacing();
            if(ImGui::BeginTable("SourceDetails",2,ImGuiTableFlags_SizingStretchSame|ImGuiTableFlags_BordersInnerV)){
                ImGui::TableNextColumn();draw_source_values(source);
                if(config->mechanism==workbench::Mixed&&source.tensor)SourceMechanismPreview::draw_hudson(*source.tensor);
                ImGui::TableNextColumn();
                draw_source_signal(std::clamp(plot_height*.66f,Appearance::px(81),Appearance::px(120)));
                mechanism_preview.direction_summary(*config,source.tensor);
                ImGui::EndTable();
            }
        }
        ImGui::End();
    }
    std::string point_error(const std::array<double,3>& p)const{
        for(const auto v:p)if(!std::isfinite(v))return u8"震源坐标必须为有限数值。";
        return position_error?position_error(p):std::string{};
    }
    std::string sequence_error(const std::vector<workbench::ShotPointDraft>& list)const{
        if(list.empty())return u8"请至少配置一炮。";
        if(list.size()>workbench::SourceSequenceDraft::maximum_shots)return u8"当前最多配置 100 炮。";
        if(!workbench::SourceSequenceDraft::enabled_count(list))return u8"请至少启用一炮。";
        for(std::size_t i=0;i<list.size();++i){const auto e=point_error(list[i].position);if(!e.empty())return u8"第 "+std::to_string(i+1)+u8" 炮："+e;}
        return {};
    }
    void main_fields(){
        auto& c=*config;bool edited=false;
        Properties::label(u8"炮次模式");
        const float gap=ImGui::GetStyle().ItemInnerSpacing.x,width=std::max(1.f,(ImGui::GetContentRegionAvail().x-gap)*.5f);
        for(int i=0;i<2;++i){if(i)ImGui::SameLine(0,gap);const bool selected=sequence.multiple==(i==1);
            if(selected){const auto active=ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive);ImGui::PushStyleColor(ImGuiCol_Button,active);ImGui::PushStyleColor(ImGuiCol_ButtonHovered,active);}
            if(ImGui::Button(i?u8"多炮###Multiple":u8"单炮###Single",{width,0})&&!selected){sequence.multiple=i==1;
                if(!sequence.multiple){c.shots=1;c.shot_rows=1;}edited=true;}
            if(selected)ImGui::PopStyleColor(2);
            control_tip(i?u8"编辑多个炮点的位置、顺序和启用状态；各炮独立计算。":u8"使用一个震源位置。");}
        Properties::label(u8"震源加载方式");
        edited|=ImGui::Combo("##SourceKind",&c.source_kind,u8"矩张量源\0竖直地表牵引\0");
        control_tip(u8"矩张量加载到应力分量；地表牵引使用顶面边界。");
        if(!sequence.multiple){
            Properties::label(u8"震源位置");
            edited|=xyz("Position",c.source);
            error(point_error({c.source[0],c.source[1],c.source[2]}));
        }else{
            const auto status=sequence.points.empty()?std::string(u8"尚未配置炮次序列。"):
                u8"共 "+std::to_string(sequence.points.size())+u8" 炮，启用 "+
                    std::to_string(workbench::SourceSequenceDraft::enabled_count(sequence.points))+u8" 炮。";
            const auto summary=status+u8"\n各炮共用震源参数。任意炮点序列目前仅支持编辑草稿。";
            Properties::label(u8"炮次序列");
            if(ImGui::Button(u8"配置炮次序列…###EditSequence",{-1,0})){
                sequence.begin();ImGui::OpenPopup(u8"炮次序列###Source.Sequence");
            }
            control_tip(summary);
            if(!sequence.points.empty())error(sequence_error(sequence.points));
        }
        if(c.source_kind==1){
            edited|=scalar("Pressure",u8"载荷幅值",c.surface_pressure_pa,100.f,"Pa",u8"双击后以 Pa 输入，正值向下");
            if(!std::isfinite(c.surface_pressure_pa))error(u8"载荷幅值必须为有限数值。");
            edited|=scalar("ContactX",u8"接触尺寸 X",c.surface_width_x_m,.5f,"m");
            if(!std::isfinite(c.surface_width_x_m)||c.surface_width_x_m<=0)error(u8"接触尺寸 X 必须为有限正数。");
            edited|=scalar("ContactY",u8"接触尺寸 Y",c.surface_width_y_m,.5f,"m");
            if(!std::isfinite(c.surface_width_y_m)||c.surface_width_y_m<=0)error(u8"接触尺寸 Y 必须为有限正数。");
        }else edited|=mechanism_fields();
        ImGui::Separator();
        Properties::label(u8"激发信号");
        ImGui::AlignTextToFramePadding();ImGui::TextUnformatted("Ricker");
        Properties::summary_tip(u8"Ricker 子波中心时刻为发震时刻与子波延迟之和。");
        edited|=scalar("Frequency",u8"主频 (Hz)",c.frequency,.1f,"Hz");
        if(!std::isfinite(c.frequency)||c.frequency<=0)error(u8"主频必须为有限正数。");
        edited|=scalar("Delay",u8"子波延迟 (s)",c.delay,.001f,"s");
        if(!std::isfinite(c.delay)||c.delay<0)error(u8"子波延迟必须为有限非负数。");
        if(c.source_kind==0){
            edited|=scalar("OriginTime",u8"发震时刻 (s)",c.source_origin_time_s,.001f,"s");
            if(!std::isfinite(c.source_origin_time_s)||c.source_origin_time_s<0)
                error(u8"发震时刻必须为有限非负数。");
        }
        if(edited)notify();
    }
    void generator(){
        bool open=true;ImGui::SetNextWindowSize({std::min(Appearance::px(450),ImGui::GetMainViewport()->WorkSize.x-32),0},ImGuiCond_Appearing);
        if(ImGui::BeginPopupModal(u8"生成直线序列###Source.Generate",&open,ImGuiWindowFlags_AlwaysAutoResize|ImGuiWindowFlags_NoSavedSettings)){
            Properties::label(u8"起点");xyz("Start",generator_start.data());
            Properties::label(u8"终点");xyz("End",generator_end.data());
            Properties::label(u8"炮数");
            ImGui::DragInt("##Count",&generator_count,1,1,workbench::SourceSequenceDraft::maximum_shots,"%d",ImGuiSliderFlags_AlwaysClamp);
            Properties::value_tip(u8"炮数",u8"炮",edit_reason(),u8"范围为 1～100；一炮时使用起点。");
            std::string problem;
            if(generator_count<1||generator_count>workbench::SourceSequenceDraft::maximum_shots)problem=u8"炮数必须为 1～100。";
            for(const auto* point:{&generator_start,&generator_end})for(auto value:*point)if(!std::isfinite(value))problem=u8"起点和终点必须为有限坐标。";
            if(!sequence.working.empty()){
                ImGui::Checkbox(u8"确认替换现有序列###Replace",&replace_confirmed);
                Properties::summary_tip(u8"生成将替换本弹窗中的已有序列；取消主弹窗可保留原配置。");
            }
            error(problem);ImGui::BeginDisabled(!editable()||!problem.empty()||(!sequence.working.empty()&&!replace_confirmed));
            if(ImGui::Button(u8"生成###Generate")){sequence.generate(generator_start,generator_end,generator_count);ImGui::CloseCurrentPopup();}ImGui::EndDisabled();
            ImGui::SameLine();if(ImGui::Button(u8"取消###Cancel"))ImGui::CloseCurrentPopup();ImGui::EndPopup();
        }
    }
    void sequence_popup(){
        if(!sequence.editing)return;
        const auto avail=ImGui::GetMainViewport()->WorkSize;
        float toolbar_width=0;for(const auto* caption:{u8"生成序列…",u8"添加炮点",u8"删除选中",u8"上移",u8"下移"})toolbar_width+=ImGui::CalcTextSize(caption).x+2*ImGui::GetStyle().FramePadding.x;
        toolbar_width+=4*ImGui::GetStyle().ItemSpacing.x+2*ImGui::GetStyle().WindowPadding.x;
        const float minimum_height=ImGui::GetFrameHeightWithSpacing()*10+2*ImGui::GetStyle().WindowPadding.y;
        ImGui::SetNextWindowSizeConstraints({std::min(toolbar_width,avail.x-32),std::min(minimum_height,avail.y-32)},{avail.x-32,avail.y-32});
        ImGui::SetNextWindowSize({std::min(Appearance::px(740),avail.x-32),std::min(Appearance::px(500),avail.y-32)},ImGuiCond_Appearing);
        bool open=true;
        if(ImGui::BeginPopupModal(u8"炮次序列###Source.Sequence",&open,ImGuiWindowFlags_NoSavedSettings|ImGuiWindowFlags_NoDocking)){
            ImGui::BeginDisabled(!editable());
            if(ImGui::Button(u8"生成序列…###Generate")){generator_start={config->source[0],config->source[1],config->source[2]};generator_end=generator_start;
                if(!sequence.working.empty()){generator_start=sequence.working.front().position;generator_end=sequence.working.back().position;}
                generator_count=int(std::max(std::size_t(1),sequence.working.size()));replace_confirmed=false;ImGui::OpenPopup(u8"生成直线序列###Source.Generate");}
            ImGui::SameLine();ImGui::BeginDisabled(sequence.working.size()>=workbench::SourceSequenceDraft::maximum_shots);
            if(ImGui::Button(u8"添加炮点###Add"))sequence.add({config->source[0],config->source[1],config->source[2]});ImGui::EndDisabled();
            ImGui::SameLine();ImGui::BeginDisabled(sequence.selection()>=sequence.working.size());
            if(ImGui::Button(u8"删除选中###Delete"))sequence.erase();ImGui::EndDisabled();
            ImGui::SameLine();ImGui::BeginDisabled(sequence.selection()==0||sequence.selection()>=sequence.working.size());
            if(ImGui::Button(u8"上移###Up"))sequence.move(-1);ImGui::EndDisabled();
            ImGui::SameLine();ImGui::BeginDisabled(sequence.selection()+1>=sequence.working.size());
            if(ImGui::Button(u8"下移###Down"))sequence.move(1);ImGui::EndDisabled();
            generator();ImGui::EndDisabled();
            const auto problem=sequence_error(sequence.working);
            // Pin footer; only the table scrolls. Reserve the actual wrapped error height.
            const float wrap=std::max(1.f,ImGui::GetContentRegionAvail().x);
            const float error_height=problem.empty()?0:ImGui::CalcTextSize(problem.c_str(),nullptr,false,wrap).y+ImGui::GetStyle().ItemSpacing.y;
            const float footer=ImGui::GetFrameHeightWithSpacing()+ImGui::GetTextLineHeightWithSpacing()*(model_available?1:2)+error_height+ImGui::GetStyle().ItemSpacing.y;
            const float table_height=std::max(ImGui::GetFrameHeight()*2,ImGui::GetContentRegionAvail().y-footer);
            if(ImGui::BeginTable("Shots",5,ImGuiTableFlags_ScrollY|ImGuiTableFlags_BordersInnerH|ImGuiTableFlags_RowBg|ImGuiTableFlags_SizingStretchProp,{0,table_height})){
                ImGui::TableSetupColumn(u8"启用",ImGuiTableColumnFlags_WidthFixed,ImGui::GetFrameHeight()+Appearance::px(12));
                ImGui::TableSetupColumn(u8"炮号",ImGuiTableColumnFlags_WidthFixed,Appearance::px(64));
                for(const auto* axis:{"X","Y","Z"})ImGui::TableSetupColumn(axis);ImGui::TableSetupScrollFreeze(0,1);ImGui::TableHeadersRow();
                for(std::size_t i=0;i<sequence.working.size();++i){auto& p=sequence.working[i];const auto stable_id=std::to_string(p.id);ImGui::PushID(stable_id.c_str());
                    ImGui::TableNextRow();ImGui::TableNextColumn();ImGui::BeginDisabled(!editable());
                    ImGui::Checkbox("##Enabled",&p.enabled);ImGui::TableNextColumn();
                    const auto number=std::to_string(i+1);if(ImGui::Selectable((number+"###Select").c_str(),sequence.selected==p.id))sequence.selected=p.id;
                    for(int a=0;a<3;++a){ImGui::TableNextColumn();ImGui::PushID(a);ImGui::SetNextItemWidth(-1);
                        readable_number_field("##Position",p.position[a],"",.5f);
                        Properties::value_tip(a==0?"X":a==1?"Y":"Z","m",edit_reason());
                        if(ImGui::IsItemActivated())sequence.selected=p.id;ImGui::PopID();}
                    ImGui::EndDisabled();ImGui::PopID();}
                ImGui::EndTable();}
            if(!model_available)note(u8"未加载模型，位置范围尚未检查。");error(problem);
            ImGui::BeginDisabled(!editable()||!problem.empty());
            if(ImGui::Button(u8"确定###Accept")){sequence.commit();notify();ImGui::CloseCurrentPopup();}ImGui::EndDisabled();
            Properties::summary_tip(u8"将炮次序列存入草稿。共 "+std::to_string(sequence.working.size())+
                u8" 炮，启用 "+std::to_string(workbench::SourceSequenceDraft::enabled_count(sequence.working))+u8" 炮。");
            ImGui::SameLine();if(ImGui::Button(u8"取消###Cancel")){sequence.cancel();ImGui::CloseCurrentPopup();}
            ImGui::EndPopup();
        }
        if(!open||!ImGui::IsPopupOpen(u8"炮次序列###Source.Sequence"))sequence.cancel();
    }
    void draw(){
        if(!config){note(u8"震源配置尚未连接。");return;}
        sequence.adopt(*config);ImGui::PushID("Survey.Source");
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding,Appearance::px(2));ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize,0);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,{Appearance::px(8),Appearance::px(2)});ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,{Appearance::px(4),Appearance::px(2)});ImGui::PushStyleVar(ImGuiStyleVar_ItemInnerSpacing,{Appearance::px(2),Appearance::px(4)});
        ImGui::BeginDisabled(!editable());main_fields();ImGui::EndDisabled();
        preview_window();
        sequence_popup();ImGui::PopStyleVar(5);ImGui::PopID();
    }
private:
    bool preview_open_=false;
};
} // namespace wave3d::ui
