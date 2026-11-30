#pragma once
#include "workbench_icons.hpp"
#include "workbench_fonts.hpp"
#include <cstddef>
#include <cstdio>
#include <algorithm>

namespace wave3d::ui {
enum class RunStatus { NoSession,Setup,Ready,Running,Paused,Stopped,Complete,Working,Error };
enum class ConsoleAction { None,Preflight,Toggle,Reset,Step };
struct ConsoleView {
    RunStatus status=RunStatus::NoSession;
    bool ready=false,can_preflight=false,can_toggle=false,can_reset=false,can_step=false,continue_run=false;
    const char* preflight_hint=u8"实验预检";
    std::size_t step=0,total=0,expected_total=9999;
    double time=0;
    const char* message="";
};
inline const char* status_text(RunStatus s){
    switch(s){
    case RunStatus::Setup:return u8"待预检";case RunStatus::Ready:return u8"就绪";
    case RunStatus::Running:return u8"运行中";case RunStatus::Paused:return u8"已暂停";
    case RunStatus::Stopped:return u8"已停止";case RunStatus::Complete:return u8"已完成";
    case RunStatus::Working:return u8"处理中";case RunStatus::Error:return u8"错误";
    default:return u8"未建立会话";
    }
}
inline const char* status_icon(RunStatus s){
    switch(s){
    case RunStatus::Ready:return Icons::ready;case RunStatus::Running:return Icons::running;
    case RunStatus::Paused:return Icons::pause;case RunStatus::Stopped:return Icons::stopped;
    case RunStatus::Complete:return Icons::completed;case RunStatus::Working:return Icons::busy;
    case RunStatus::Error:return Icons::error;default:return Icons::info;
    }
}
inline void draw_status(const ConsoleView& v,bool wrap=false){
    const auto text=std::string(status_icon(v.status))+"  "+status_text(v.status);
    const bool error=v.status==RunStatus::Error;
    if(error)ImGui::PushStyleColor(ImGuiCol_Text,Appearance::error_color);
    if(wrap)ImGui::TextWrapped("%s",text.c_str());else ImGui::TextUnformatted(text.c_str());
    if(error)ImGui::PopStyleColor();
    if(v.message&&*v.message&&ImGui::IsItemHovered())ImGui::SetTooltip("%s",v.message);
}
struct ConsoleSizes {
    float button=0,gap=0,separator_padding=0,separator=0,progress_gap=0,padding_y=0,progress_min=0;
    float minimum_content()const{return 5*button+3*gap+2*separator_padding+separator+progress_gap+progress_min;}
};
// Measure with the unchanged body font, before entering the compact title scope.
inline ConsoleSizes console_sizes(const ConsoleView& v){
    using namespace Appearance;
    ImGui::PushFont(Fonts::body,metrics.font);
    const auto total=std::max<std::size_t>({v.total,v.expected_total,9999});
    char digits[32];std::snprintf(digits,sizeof(digits),"%zu",total);
    char widest='0';float width=0;
    for(char c='0';c<='9';++c){const char digit[]{c,0};const float w=ImGui::CalcTextSize(digit).x;if(w>width){width=w;widest=c;}}
    const std::string number(std::char_traits<char>::length(digits),widest);
    const std::string label="Step "+number+" / "+number;
    const float text_width=ImGui::CalcTextSize(label.c_str()).x;
    ImGui::PopFont();
    return {px(metrics.icon_button),px(metrics.console_gap),px(metrics.console_separator_padding),px(metrics.console_separator),
        px(metrics.console_progress_gap),px(metrics.console_padding_y),
        std::max(px(metrics.console_progress_min),text_width+2*px(metrics.console_text_padding)+px(metrics.console_progress_space))};
}
inline ConsoleAction draw_console(const ConsoleView& v){
    ConsoleAction action=ConsoleAction::None;
    const auto sizes=console_sizes(v);const auto& style=ImGui::GetStyle();
    // Only reduce this row's top padding; the workspace body, font and theme stay intact.
    ImGui::SetCursorPosY(ImGui::GetCursorPosY()+sizes.padding_y-style.WindowPadding.y);
    const ImVec2 origin=ImGui::GetCursorScreenPos();
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,{sizes.gap,sizes.padding_y});
    if(Icons::button("Preflight",Icons::preflight,v.preflight_hint,v.can_preflight))action=ConsoleAction::Preflight;
    ImGui::SameLine(0,sizes.gap);
    const char* tooltip=v.status==RunStatus::Running?u8"暂停正演":v.continue_run?u8"继续正演":u8"启动正演";
    if(!v.can_toggle)tooltip=v.status==RunStatus::Setup||!v.ready?u8"启动正演：请先点击左侧放大镜完成实验预检":u8"启动／暂停／继续：当前状态不可操作";
    if(Icons::button("Run",v.status==RunStatus::Running?Icons::pause:Icons::play,tooltip,v.can_toggle))action=ConsoleAction::Toggle;
    ImGui::SameLine(0,sizes.gap);
    if(Icons::button("Stop",Icons::stopped,u8"终止并重置本次正演（需确认）",v.can_reset))ImGui::OpenPopup(u8"终止正演###Console.StopConfirm");
    ImGui::SameLine(0,sizes.separator_padding);
    const auto line=ImGui::GetCursorScreenPos();
    ImGui::Dummy({sizes.separator,sizes.button});
    ImGui::GetWindowDrawList()->AddRectFilled({line.x,line.y+sizes.padding_y},{line.x+sizes.separator,line.y+sizes.button-sizes.padding_y},ImGui::GetColorU32(ImGuiCol_Separator));
    ImGui::SameLine(0,sizes.separator_padding);
    if(Icons::button("Step",Icons::step,u8"单步：推进一个完整时间步后保持暂停",v.can_step))action=ConsoleAction::Step;
    ImGui::SameLine(0,sizes.gap);
    Icons::button("Snapshot",Icons::snapshot,u8"保存波场快照\n暂未接入：后续读取完整时间步的波场数据，用 Python 绘图并保存。",false);
    ImGui::SameLine(0,sizes.progress_gap);
    const ImVec2 track=ImGui::GetCursorScreenPos();
    const float height=std::min(sizes.button,ImGui::GetFrameHeight());
    ImGui::SetCursorScreenPos({track.x,origin.y+(sizes.button-height)*.5f});
    const float fraction=v.ready&&v.total?float(std::min(1.,double(v.step)/double(v.total))):0;
    char text[96];if(v.ready&&v.total)std::snprintf(text,sizeof(text),"Step %zu / %zu",v.step,v.total);else std::snprintf(text,sizeof(text),"%s",u8"未开始");
    const bool lumix=Appearance::selected==Appearance::Theme::Lumix;
    if(lumix)ImGui::PushStyleColor(ImGuiCol_PlotHistogram,ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
    ImGui::ProgressBar(fraction,{std::max(1.f,ImGui::GetContentRegionAvail().x),height},"");
    if(lumix)ImGui::PopStyleColor();
    const auto lo=ImGui::GetItemRectMin(),hi=ImGui::GetItemRectMax(),text_size=ImGui::CalcTextSize(text);
    // Native ProgressBar anchors its overlay to the fill edge. Center on the entire track instead.
    ImGui::GetWindowDrawList()->AddText({lo.x+(hi.x-lo.x-text_size.x)*.5f,lo.y+(hi.y-lo.y-text_size.y)*.5f},ImGui::GetColorU32(ImGuiCol_Text),text);
    if(ImGui::IsItemHovered()){
        ImGui::BeginTooltip();ImGui::TextUnformatted(status_text(v.status));
        if(v.ready&&v.total){ImGui::Text("%.2f%%",100.*double(fraction));ImGui::Text(u8"模拟时间：%.6f s",v.time);}
        ImGui::EndTooltip();
    }
    ImGui::PopStyleVar();
    ImGui::SetCursorScreenPos({origin.x,origin.y+sizes.button+sizes.padding_y});
    if(ImGui::BeginPopupModal(u8"终止正演###Console.StopConfirm",nullptr,ImGuiWindowFlags_AlwaysAutoResize)){
        ImGui::TextUnformatted(u8"终止后将清除本次波场和地震记录，步数归零，\n保留当前生效模型与参数。是否继续？");
        if(ImGui::Button(u8"取消###Console.Cancel"))ImGui::CloseCurrentPopup();
        ImGui::SameLine();ImGui::BeginDisabled(!v.can_reset);
        if(ImGui::Button(u8"终止并重置###Console.Confirm")){action=ConsoleAction::Reset;ImGui::CloseCurrentPopup();}
        ImGui::EndDisabled();ImGui::EndPopup();
    }
    return action;
}
} // namespace wave3d::ui
