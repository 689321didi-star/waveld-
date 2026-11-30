#pragma once
#include "workbench_appearance.hpp"
#include <string>

namespace wave3d::ui::Icons {
// Font Awesome Free 5.13 Solid codepoints. Font: SIL OFL 1.1, unchanged.
inline constexpr const char* play=u8"\uf04b",*pause=u8"\uf04c",*restart=u8"\uf01e";
inline constexpr const char* step=u8"\uf051",*snapshot=u8"\uf030";
inline constexpr const char* folder=u8"\uf07b";
inline constexpr const char* preflight=u8"\uf002";
inline constexpr const char* import_file=u8"\uf56f";
inline constexpr const char* ready=u8"\uf058",*running=u8"\uf144",*completed=u8"\uf00c";
inline constexpr const char* error=u8"\uf071",*info=u8"\uf05a",*busy=u8"\uf110",*stopped=u8"\uf04d";
inline constexpr const char* parameters=u8"\uf1de",*workspace=u8"\uf1b2",*records=u8"\uf83e";
inline constexpr const char* file=u8"\uf15b",*view=u8"\uf06e",*help=u8"\uf059",*palette=u8"\uf53f";

// Adapted from Lumix ImGuiEx::IconButton/ToolbarButton (MIT), using only
// public ImGui API. Fixed hit size and stable ID survive play/pause changes.
inline bool button(const char* id,const char* icon,const char* tooltip,bool enabled){
    ImGui::PushID(id);ImGui::BeginDisabled(!enabled);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,{0,0});
    ImGui::PushStyleColor(ImGuiCol_Button,{0,0,0,0});
    const std::string label=std::string(icon)+"###IconButton";
    const float side=Appearance::px(Appearance::metrics.icon_button);
    const bool hit=ImGui::Button(label.c_str(),{side,side});
    ImGui::PopStyleColor();ImGui::PopStyleVar();ImGui::EndDisabled();
    if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))ImGui::SetTooltip("%s",tooltip);
    ImGui::PopID();return hit;
}
} // namespace wave3d::ui::Icons
