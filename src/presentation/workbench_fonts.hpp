#pragma once
#include "workbench_appearance.hpp"
#include "ResourcePaths.h"
#include <stdexcept>

namespace wave3d::ui::Fonts {
inline ImFont* body=nullptr,*numbers=nullptr,*emphasis=nullptr;
inline void load(){
    auto& io=ImGui::GetIO();const auto system=getSystemFontDirectory();
    const auto chinese=system/"msyh.ttc",mono=system/"consola.ttf",bold=system/"msyhbd.ttc";
    const auto icons=getExecutableDirectory()/"assets/fonts/fa-solid-900.ttf";
    if(!std::filesystem::exists(chinese)||!std::filesystem::exists(icons))
        throw std::runtime_error("Missing Microsoft YaHei system font or bundled Font Awesome font");
    static const ImWchar exclude_icons[]{0xe000,0xf8ff,0};
    ImFontConfig base;base.GlyphExcludeRanges=exclude_icons;
    body=io.Fonts->AddFontFromFileTTF(chinese.u8string().c_str(),Appearance::metrics.font,&base,io.Fonts->GetGlyphRangesChineseFull());
    ImFontConfig merge;merge.MergeMode=true;merge.GlyphMinAdvanceX=Appearance::metrics.font;
    merge.GlyphOffset.y=Appearance::metrics.icon_offset_y;
    static const ImWchar range[]{0xf000,0xf8ff,0};
    if(!body||!io.Fonts->AddFontFromFileTTF(icons.u8string().c_str(),Appearance::metrics.icon_font,&merge,range))
        throw std::runtime_error("Cannot load Wave3D Chinese/icon font atlas");
    numbers=std::filesystem::exists(mono)?io.Fonts->AddFontFromFileTTF(mono.u8string().c_str(),Appearance::metrics.font):body;
    emphasis=std::filesystem::exists(bold)?io.Fonts->AddFontFromFileTTF(bold.u8string().c_str(),Appearance::metrics.font,nullptr,io.Fonts->GetGlyphRangesChineseFull()):body;
    io.FontDefault=body;
}
} // namespace wave3d::ui::Fonts
