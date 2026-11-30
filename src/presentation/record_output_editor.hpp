#pragma once
#include "source_editor.hpp"
namespace wave3d::ui {
struct RecordOutputEditor {
    workbench::RecordOutputSpec* config=nullptr;
    SourceEditor* source=nullptr;
    bool locked=false,busy=false,error=false;
    std::string message;
    std::function<std::filesystem::path()> browse;
    static void segmented(const char* id,const char* label,const char* first,const char* second,bool& value,
                          std::string_view summary={}){
        ImGui::PushID(id);
        ModelGridEditor::label(label);const float gap=ImGui::GetStyle().ItemInnerSpacing.x,width=std::max(1.f,(ImGui::GetContentRegionAvail().x-gap)*.5f);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,{Appearance::px(2),Appearance::px(2)});
        for(int i=0;i<2;++i){if(i)ImGui::SameLine(0,gap);ImGui::PushID(i);const bool selected=value==(i==1);
            if(selected){const auto color=ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive);ImGui::PushStyleColor(ImGuiCol_Button,color);ImGui::PushStyleColor(ImGuiCol_ButtonHovered,color);}
            const auto caption=std::string(i?second:first)+"###Choice";
            if(ImGui::Button(caption.c_str(),{width,0}))value=i==1;
            ModelGridEditor::summary_tip(summary);
            if(selected)ImGui::PopStyleColor(2);ImGui::PopID();}
        ImGui::PopStyleVar();ImGui::PopID();
    }
    void draw(){
        if(!config)return;const auto previous=*config;ImGui::PushID("Survey.RecordOutput");
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding,Appearance::px(2));ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize,0);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,{Appearance::px(8),Appearance::px(2)});ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,{Appearance::px(4),Appearance::px(2)});ImGui::PushStyleVar(ImGuiStyleVar_ItemInnerSpacing,{Appearance::px(2),Appearance::px(4)});
        ImGui::Separator();ImGui::TextUnformatted(u8"记录输出");ImGui::BeginDisabled(locked||busy);
        ModelGridEditor::label(u8"采样间隔 (μs)");
        ImGui::InputInt("##IntervalUs",&config->interval_us,0);
        ModelGridEditor::summary_tip(u8"0：随求解步长记录。\n1～32767：固定的 SEG-Y 采样间隔，例如 1000 μs = 1 ms。");
        if(!config->valid_interval())SourceEditor::error(u8"采样间隔须为 0 或 1～32767 μs。");
        segmented("Components",u8"分量组织",u8"分量合并",u8"分量分开",config->separate_components,
            u8"Vx、Vy、Vz 可写入同一个 SEG-Y 文件，也可各自保存。");
        const bool multiple=source&&source->sequence.multiple;
        if(multiple){bool merged=!config->per_shot;segmented("Shots",u8"炮集组织",u8"逐炮保存",u8"全部合并",merged,
            u8"选择按炮归档，或按执行顺序合并所有炮的记录。");config->per_shot=!merged;}
        const auto shots=multiple?workbench::SourceSequenceDraft::enabled_count(source->sequence.points):1;
        const auto planned=shots?u8"将生成 "+std::to_string(config->file_count(shots))+u8" 个 SEG-Y 文件。":
            std::string(u8"尚无启用炮次。");
        const auto path_help=u8"选择 SEG-Y 输出目录。"+planned;
        const float side=Appearance::px(Appearance::metrics.icon_button),gap=ImGui::GetStyle().ItemInnerSpacing.x;
        ModelGridEditor::label(u8"输出路径",side);const auto start=ImGui::GetCursorScreenPos();const float width=std::max(1.f,ImGui::GetContentRegionAvail().x-side-gap);
        auto visible=ModelGridEditor::elided(config->directory.empty()?u8"未选择目录":config->directory.c_str(),width-Appearance::px(4));
        ImGui::SetNextItemWidth(width);ImGui::SetCursorPosY(ImGui::GetCursorPosY()+(side-ImGui::GetFrameHeight())*.5f);
        ImGui::InputText("##Directory",visible.data(),visible.size()+1,ImGuiInputTextFlags_ReadOnly);
        ModelGridEditor::summary_tip(path_help,config->directory.empty()?u8"未选择输出目录":config->directory.c_str());
        ImGui::SameLine(0,gap);ImGui::SetCursorScreenPos({ImGui::GetCursorScreenPos().x,start.y});
        if(Icons::button("ChooseDirectory",Icons::folder,path_help.c_str(),bool(browse))){const auto path=browse();if(!path.empty())config->directory=path.u8string();}
        ImGui::EndDisabled();if(locked&&ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))ImGui::SetTooltip("%s",u8"请先终止当前模拟");
        if(*config!=previous){message.clear();error=false;}
        if(error)SourceEditor::error(message);else if(!message.empty())SourceEditor::note(message.c_str());
        ImGui::PopStyleVar(5);ImGui::PopID();
    }
};
}
