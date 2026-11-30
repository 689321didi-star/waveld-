#pragma once
#include "native_imgui_style.hpp"
#include <filesystem>
#include <fstream>

namespace wave3d::ui::Appearance {
// Theme_Lumix adapted from nem0/LumixEngine, commit
// 9b2f82eeb5607a99b536ff48445618472fec99f5. MIT, copyright Mikulas Florek.
// See third_party/lumix_theme/LICENSE and SOURCE.json.
enum class Theme { NativeDark=0, Lumix=1 };
struct Metrics {
    float font=18,icon_font=16,icon_offset_y=1,icon_button=28,minimum_line=360;
    float chrome_font=14,fps_font=11;
    ImVec2 chrome_padding{4,1},minimum_panel{120,60};
    float console_padding_y=2,console_gap=4,console_separator_padding=6,console_separator=1;
    float console_progress_gap=10,console_text_padding=10,console_progress_space=40,console_progress_min=120;
};
inline constexpr Metrics metrics{};
inline const ImVec4 error_color{.95f,.42f,.35f,1}; // Existing dark-theme error semantic.
inline Theme selected=Theme::Lumix;
inline float scale=1;
inline std::filesystem::path directory;
inline bool save_failed=false;
inline ImGuiStyle build(Theme theme,float factor){
    ImGuiStyle style{};ImGui::StyleColorsDark(&style);
    if(theme==Theme::Lumix){
        auto* colors=style.Colors;
	colors[ImGuiCol_Text] = {1.000000f, 1.000000f, 1.000000f, 1.000000f};
	colors[ImGuiCol_TextDisabled] = {0.500000f, 0.500000f, 0.500000f, 1.000000f};
	colors[ImGuiCol_WindowBg] = {0.160000f, 0.160000f, 0.160000f, 1.000000f};
	colors[ImGuiCol_ChildBg] = {0.160000f, 0.160000f, 0.160000f, 1.000000f};
	colors[ImGuiCol_PopupBg] = {0.140000f, 0.140000f, 0.140000f, 1.000000f};
	colors[ImGuiCol_Border] = {0.240000f, 0.240000f, 0.240000f, 1.000000f};
	colors[ImGuiCol_BorderShadow] = {0.000000f, 0.000000f, 0.000000f, 0.000000f};
	colors[ImGuiCol_FrameBg] = {0.260000f, 0.260000f, 0.260000f, 1.000000f};
	colors[ImGuiCol_FrameBgHovered] = {0.320000f, 0.320000f, 0.320000f, 1.000000f};
	colors[ImGuiCol_FrameBgActive] = {0.370000f, 0.370000f, 0.370000f, 1.000000f};
	colors[ImGuiCol_TitleBg] = {0.156863f, 0.156863f, 0.156863f, 1.000000f};
	colors[ImGuiCol_TitleBgActive] = {0.156863f, 0.156863f, 0.156863f, 1.000000f};
	colors[ImGuiCol_TitleBgCollapsed] = {0.160000f, 0.160000f, 0.160000f, 1.000000f};
	colors[ImGuiCol_MenuBarBg] = {0.140000f, 0.140000f, 0.140000f, 1.000000f};
	colors[ImGuiCol_ScrollbarBg] = {0.020000f, 0.020000f, 0.020000f, 0.000000f};
	colors[ImGuiCol_ScrollbarGrab] = {0.310000f, 0.310000f, 0.310000f, 1.000000f};
	colors[ImGuiCol_ScrollbarGrabHovered] = {0.410000f, 0.410000f, 0.410000f, 1.000000f};
	colors[ImGuiCol_ScrollbarGrabActive] = {0.510000f, 0.510000f, 0.510000f, 1.000000f};
	colors[ImGuiCol_CheckMark] = {0.510000f, 0.510000f, 0.510000f, 1.000000f};
	colors[ImGuiCol_SliderGrab] = {0.510000f, 0.510000f, 0.510000f, 1.000000f};
	colors[ImGuiCol_SliderGrabActive] = {0.560000f, 0.560000f, 0.560000f, 1.000000f};
	colors[ImGuiCol_Button] = {0.270000f, 0.270000f, 0.270000f, 1.000000f};
	colors[ImGuiCol_ButtonHovered] = {0.340000f, 0.340000f, 0.340000f, 1.000000f};
	colors[ImGuiCol_ButtonActive] = {1.000000f, 0.501961f, 0.000000f, 1.000000f};
	colors[ImGuiCol_Header] = {0.350000f, 0.350000f, 0.350000f, 1.000000f};
	colors[ImGuiCol_HeaderHovered] = {0.390000f, 0.390000f, 0.390000f, 1.000000f};
	colors[ImGuiCol_HeaderActive] = {0.440000f, 0.440000f, 0.440000f, 1.000000f};
	colors[ImGuiCol_Separator] = {0.240000f, 0.240000f, 0.240000f, 1.000000f};
	colors[ImGuiCol_SeparatorHovered] = {0.310000f, 0.310000f, 0.310000f, 1.000000f};
	colors[ImGuiCol_SeparatorActive] = {0.340000f, 0.340000f, 0.340000f, 1.000000f};
	colors[ImGuiCol_ResizeGrip] = {0.240000f, 0.240000f, 0.240000f, 1.000000f};
	colors[ImGuiCol_ResizeGripHovered] = {0.310000f, 0.310000f, 0.310000f, 1.000000f};
	colors[ImGuiCol_ResizeGripActive] = {0.370000f, 0.370000f, 0.370000f, 1.000000f};
	colors[ImGuiCol_Tab] = {0.313726f, 0.313726f, 0.313726f, 1.000000f};
	colors[ImGuiCol_TabHovered] = {0.579487f, 0.579487f, 0.579487f, 1.000000f};
	colors[ImGuiCol_TabSelected] = {0.501961f, 0.501961f, 0.501961f, 1.000000f};
	colors[ImGuiCol_TabDimmed] = {0.313726f, 0.313726f, 0.313726f, 1.000000f};
	colors[ImGuiCol_TabDimmedSelected] = {0.376471f, 0.376471f, 0.376471f, 1.000000f};
	colors[ImGuiCol_DockingPreview] = {0.550000f, 0.550000f, 0.550000f, 1.000000f};
	colors[ImGuiCol_DockingEmptyBg] = {0.200000f, 0.200000f, 0.200000f, 1.000000f};
	colors[ImGuiCol_TableHeaderBg] = {0.190000f, 0.190000f, 0.200000f, 1.000000f};
	colors[ImGuiCol_TableBorderStrong] = {0.310000f, 0.310000f, 0.350000f, 1.000000f};
	colors[ImGuiCol_TableBorderLight] = {0.230000f, 0.230000f, 0.250000f, 1.000000f};
	colors[ImGuiCol_TableRowBg] = {0.000000f, 0.000000f, 0.000000f, 0.000000f};
	colors[ImGuiCol_TableRowBgAlt] = {1.000000f, 1.000000f, 1.000000f, 0.060000f};
	colors[ImGuiCol_TextSelectedBg] = {0.260000f, 0.590000f, 0.980000f, 0.350000f};
	colors[ImGuiCol_DragDropTarget] = {1.000000f, 1.000000f, 0.000000f, 0.900000f};
	colors[ImGuiCol_NavCursor] = {0.780000f, 0.880000f, 1.000000f, 1.000000f};
	colors[ImGuiCol_NavWindowingHighlight] = {1.000000f, 1.000000f, 1.000000f, 0.700000f};
	colors[ImGuiCol_NavWindowingDimBg] = {0.800000f, 0.800000f, 0.800000f, 0.200000f};
	colors[ImGuiCol_ModalWindowDimBg] = {0.440000f, 0.440000f, 0.440000f, 0.650000f};
	style.WindowMenuButtonPosition = ImGuiDir_Right;
	style.Alpha = 1.000000;
	style.WindowPadding = {4.000000, 4.000000};
	style.WindowRounding = 2.000000;
	style.WindowBorderSize = 1.000000;
	style.WindowMinSize = {32.000000, 32.000000};
	style.WindowTitleAlign = {0.000000, 0.500000};
	style.ChildRounding = 2.000000;
	style.ChildBorderSize = 1.000000;
	style.PopupRounding = 2.000000;
	style.PopupBorderSize = 1.000000;
	style.FramePadding = {8.000000, 2.000000};
	style.FrameRounding = 2.000000;
	style.FrameBorderSize = 0.000000;
	style.ItemSpacing = {4.000000, 2.000000};
	style.ItemInnerSpacing = {2.000000, 4.000000};
	style.TouchExtraPadding = {0.000000, 0.000000};
	style.IndentSpacing = 21.000000;
	style.ColumnsMinSpacing = 6.000000;
	style.ScrollbarSize = 14.000000;
	style.ScrollbarRounding = 2.000000;
	style.GrabMinSize = 10.000000;
	style.GrabRounding = 2.000000;
	style.TabRounding = 2.000000;
	style.TabBorderSize = 0.000000;
	style.DisplayWindowPadding = {19.000000, 19.000000};
	style.DisplaySafeAreaPadding = {3.000000, 3.000000};
        // The reference predates these tab-overline slots; keep them neutral.
        colors[ImGuiCol_TabSelectedOverline]=colors[ImGuiCol_TabSelected];
        colors[ImGuiCol_TabDimmedSelectedOverline]=colors[ImGuiCol_TabDimmedSelected];
        style.DockingSeparatorSize=2;
    }
    style.ScaleAllSizes(factor);
    style.FontSizeBase=metrics.font;style.FontScaleMain=1;style.FontScaleDpi=factor;
    return style;
}
inline void apply(Theme theme,float factor){
    IM_ASSERT(factor>0&&ImGui::GetCurrentContext());
    const auto old=ImGui::GetStyle();auto style=build(theme,factor);
    for(const auto slot:{ImGuiCol_PlotLines,ImGuiCol_PlotLinesHovered,ImGuiCol_PlotHistogram,ImGuiCol_PlotHistogramHovered})style.Colors[slot]=old.Colors[slot];
    ImGui::GetStyle()=style;selected=theme;scale=factor;
    native_docking_style_active=true;native_ui_scale=factor;
}
inline void initialize(const std::filesystem::path& preferences,float factor){
    directory=preferences;Theme theme=Theme::Lumix;
    std::ifstream in(directory/"wave3d_appearance.ini");std::string tag;int version=0,value=-1;
    if(in>>tag>>version>>value&&tag=="Wave3DAppearance"&&version==1&&value>=0&&value<=1)theme=Theme(value);
    ImGui::GetIO().ConfigFlags|=ImGuiConfigFlags_DockingEnable|ImGuiConfigFlags_NavEnableKeyboard;
    apply(theme,factor);
}
inline bool select(Theme theme,bool persist=true){
    apply(theme,scale);
    if(!persist)return true;
    std::ofstream out(directory/"wave3d_appearance.ini",std::ios::trunc);
    out<<"Wave3DAppearance 1 "<<int(theme)<<'\n';out.flush();save_failed=!out;return !save_failed;
}
inline float px(float logical){return logical*scale;}

// One typography role for all native docking titles and the top menu.
// Bodies retain the normal font and frame metrics, without per-panel fitting.
struct ChromeScope {
    ImVec2 body_padding=ImGui::GetStyle().FramePadding;
    ChromeScope(){
        ImGui::PushFont(nullptr,metrics.chrome_font);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,{px(metrics.chrome_padding.x),px(metrics.chrome_padding.y)});
    }
    ~ChromeScope(){ImGui::PopStyleVar();ImGui::PopFont();}
    ChromeScope(const ChromeScope&)=delete;
};
struct BodyScope {
    explicit BodyScope(const ChromeScope& chrome){
        ImGui::PushFont(nullptr,metrics.font);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,chrome.body_padding);
    }
    ~BodyScope(){ImGui::PopStyleVar();ImGui::PopFont();}
    BodyScope(const BodyScope&)=delete;
};
} // namespace wave3d::ui::Appearance
