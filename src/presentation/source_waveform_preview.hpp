#pragma once
#include "../workbench/model.hpp"
#include "wave3d/acquisition/surface_traction.hpp"
#include "workbench_appearance.hpp"
#include "implot.h"
#include <array>
#include <cstdint>
#include <cstring>

namespace wave3d::ui {
// CPU analytic preview, before spatial weights, dt/cell-volume and tensor injection.
// Config's backend uses a unit-peak Ricker rate for moment sources.
struct SourceWaveformPreview {
    std::array<double,1025> times{},values{};
    std::array<std::uint64_t,4> key{};
    bool cached=false,fit_pending=false;
    int kind=0;
    double frequency=0,delay=0,origin=0,amplitude=0,xmin=0,xmax=1,ymin=-1,ymax=1;
    std::string problem;
    double value(double t)const{
        if(kind==1){SurfaceTraction load;load.frequency_hz=frequency;load.delay_s=delay;return amplitude*surface_pulse_value(load,t);}
        MomentTensorSource source;source.origin_time_s=origin;source.wavelet={frequency,delay,1};
        return source_time_value(source,t);
    }
    bool update(const workbench::Config& c){
        const double parameters[]{double(c.source_kind),c.frequency,c.delay,c.source_kind==1?c.surface_pressure_pa:c.source_origin_time_s};
        std::array<std::uint64_t,4> next{};static_assert(sizeof(double)==sizeof(std::uint64_t));
        for(int i=0;i<4;++i)std::memcpy(&next[i],parameters+i,sizeof(double));
        if(cached&&next==key)return false;
        cached=true;key=next;fit_pending=true;kind=c.source_kind;frequency=c.frequency;delay=c.delay;
        origin=kind==0?parameters[3]:0;amplitude=kind==1?parameters[3]:0;problem.clear();
        try{
            if(kind!=0&&kind!=1)throw std::invalid_argument(u8"当前震源类型不支持波形预览");
            if(!std::isfinite(frequency)||frequency<=0)throw std::invalid_argument(u8"主频必须为有限正数");
            if(!std::isfinite(delay)||delay<0)throw std::invalid_argument(u8"时间延迟必须为有限非负数");
            require_valid_ricker_wavelet({frequency,delay,1});
            if(!std::isfinite(amplitude))throw std::invalid_argument(u8"载荷幅值无效");
            if(!std::isfinite(origin)||origin<0)throw std::invalid_argument(u8"发震时刻必须为有限非负数");
            const double half=1.5/frequency,peak=origin+delay;
            const double pulse_begin=std::max(0.,peak-half);
            xmin=kind==0?std::max(0.,std::min(pulse_begin,origin-.15/frequency)):pulse_begin;
            xmax=peak+half;
            if(!std::isfinite(xmax)||!(xmax>xmin))throw std::invalid_argument(u8"无法表示当前子波时间范围");
            double lo=0,hi=0;
            for(std::size_t i=0;i<times.size();++i){
                times[i]=i==0?xmin:pulse_begin+(xmax-pulse_begin)*(double(i-1)/(times.size()-2));
                values[i]=value(times[i]);
                if(!std::isfinite(values[i]))throw std::invalid_argument(u8"震源波形包含非有限数值");
                lo=std::min(lo,values[i]);hi=std::max(hi,values[i]);}
            const double pad=std::max(std::abs(lo),std::abs(hi))*.12;
            ymin=pad?lo-pad:-1;ymax=pad?hi+pad:1;
            if(!std::isfinite(ymin)||!std::isfinite(ymax)||!(ymax>ymin))throw std::invalid_argument(u8"无法表示当前子波幅值范围");
        }catch(const std::exception& e){problem=e.what();}
        return true;
    }
    void draw(const workbench::Config& c,float height){
        update(c);ImGui::PushID("Source.WaveformPreview");
        if(!problem.empty()){ImGui::TextWrapped("%s",problem.c_str());ImGui::PopID();return;}
        auto grid=ImGui::GetStyleColorVec4(ImGuiCol_Border);grid.w*=.5f;
        ImPlot::PushStyleColor(ImPlotCol_FrameBg,ImGui::GetStyleColorVec4(ImGuiCol_WindowBg));
        ImPlot::PushStyleColor(ImPlotCol_PlotBg,ImGui::GetStyleColorVec4(ImGuiCol_WindowBg));
        ImPlot::PushStyleColor(ImPlotCol_PlotBorder,ImGui::GetStyleColorVec4(ImGuiCol_Border));
        ImPlot::PushStyleColor(ImPlotCol_AxisText,ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImPlot::PushStyleColor(ImPlotCol_AxisGrid,grid);
        ImPlot::PushStyleColor(ImPlotCol_AxisTick,ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        if(ImPlot::BeginPlot("##Waveform",{-1,height},ImPlotFlags_NoTitle|ImPlotFlags_NoLegend|ImPlotFlags_NoMenus|ImPlotFlags_NoBoxSelect)){
            constexpr auto axes=ImPlotAxisFlags_NoGridLines|ImPlotAxisFlags_NoHighlight;
            ImPlot::SetupAxes(u8"时间 (s)",kind==1?u8"压力 (Pa)":u8"矩率 q(t) (1/s)",axes,axes);
            if(fit_pending){ImPlot::SetupAxesLimits(xmin,xmax,ymin,ymax,ImGuiCond_Always);fit_pending=false;}
            const double peak=origin+delay;
            if(kind==0&&origin!=peak){
                ImPlot::SetNextLineStyle({.44f,.70f,.98f,1});
                ImPlot::PlotInfLines("##Origin",&origin,1);
            }
            ImPlot::SetNextLineStyle({.62f,.65f,.69f,1});
            ImPlot::PlotInfLines("##Peak",&peak,1);
            ImPlot::SetNextLineStyle(ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive),Appearance::px(1.5f));
            ImPlot::PlotLine("##Ricker",times.data(),values.data(),int(times.size()));
            ImPlot::EndPlot();
        }
        ImPlot::PopStyleColor(6);ImGui::PopID();
    }
};
}
