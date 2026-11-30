#pragma once
#include "trace_preview.hpp"
#include "trace_density_cache.hpp"
#include "AppWidgets.h"
#include "AppTheme.h"
#include "display_number.hpp"
#include "WavePalettes.h"
#include "implot.h"
#include "workbench_appearance.hpp"
#include "imgui_toggle.h"
#include "imgui_toggle_presets.h"
#include "imgui_toggle_palette.h"
#include <cstdio>
#include <string>
#include <optional>
#include <chrono>

namespace workbench {
struct TraceRecordStatus {
    const char* source_label="NATIVE";
    bool live=false;
    // Zero inherits this native record's count. nullopt means that the
    // original count is unknown; resampled W3DR supplies its frozen raw count.
    std::optional<std::size_t> native_samples{std::size_t(0)};
};
class TracePanel {
public:
    struct ToolbarBounds {
        float left=0,right=0,options_left=0,options_right=0,focus_left=0,focus_right=0;
        bool valid=false,compact=false;
        bool within(float tolerance=.5f)const{return valid&&options_left>=left-tolerance&&focus_left>=left-tolerance&&options_right<=right+tolerance&&focus_right<=right+tolerance;}
    };
    struct RenderMetrics {std::size_t first_sample=0,samples=0,channels=0,points=0,vertices=0;double cpu_ms=0;bool live=false;};
    const RenderMetrics& render_metrics()const{return render_metrics_;}
private:
    static constexpr std::size_t density_budget_=8ull*1024*1024,auxiliary_budget_=1024*1024;
    TracePreviewCache cache_{trace_preview_budget-density_budget_-auxiliary_budget_};
    TraceDensityCache density_cache_;
    bool plot_only_=false;
    bool fit_=true;
    const Record* last_record_=nullptr;
    std::uint64_t last_generation_=0;
    int row_=1,first_=1,count_=150,receiver_=1;
    TraceSelection cached_selection_;
    TraceSelectionRequest cached_request_;
    const Record* selection_record_=nullptr;
    std::uint64_t selection_generation_=0;
    std::size_t selection_receivers_=0;
    double shown_raw_peak_=0;
    std::size_t shown_channels_=0,shown_points_=0;
    int shown_heat_rows_=0;
    std::size_t drawn_plots_=0;
    float last_plot_height_=0;
    ToolbarBounds toolbar_bounds_;
    bool source_inline_=false;
    bool live_active_=false;
    std::size_t first_preview_sample_=0;
    std::vector<std::size_t> envelope_;
    RenderMetrics render_metrics_;
    struct PlotEnd {~PlotEnd(){ImPlot::EndPlot();}};
    struct IdEnd {~IdEnd(){ImGui::PopID();}};
    struct StyleEnd {int count;~StyleEnd(){ImGui::PopStyleVar(count);}};
    struct Wiggle {
        const TracePreview* series;
        double baseline,scale,gain;
        int polarity=0;
        bool single=false;
        const std::vector<std::size_t>* indices=nullptr;
    };
    static ImPlotPoint point(int at,void* pointer){const auto& p=*static_cast<Wiggle*>(pointer);const auto index=p.indices?(*p.indices)[std::size_t(at)]:std::size_t(at);double value=p.series->values[index];
        if(p.polarity>0)value=std::max(0.0,value);if(p.polarity<0)value=std::min(0.0,value);
        value=p.scale>0?value/p.scale*p.gain:0;
        return p.single?ImPlotPoint{p.series->times[index],value}:ImPlotPoint{p.baseline+value,p.series->times[index]};}
    static ImPlotPoint baseline(int at,void* pointer){const auto& p=*static_cast<Wiggle*>(pointer);
        const auto index=p.indices?(*p.indices)[std::size_t(at)]:std::size_t(at);
        return p.single?ImPlotPoint{p.series->times[index],0}:ImPlotPoint{p.baseline,p.series->times[index]};}
    static std::int64_t id(const Record& record,std::size_t receiver){return record.trace_ids.empty()?std::int64_t(receiver+1):record.trace_ids[receiver];}
    static std::string component_label(const Record& record,int channel){
        if(!record.component_known)return record.component_name.empty()?AppUi::text("Amplitude"):record.component_name;
        return channel==0?"Vx":channel==1?"Vy":"Vz";
    }
    static std::string unit(const Record& record){return record.amplitude_unit_known&&!record.amplitude_unit.empty()?record.amplitude_unit:"file units";}
    void status_cell(const Record& record,const TraceRecordStatus& status,bool source_inline,float width){namespace W=AppUi::Widgets;
        const auto raw=status.native_samples?std::optional<std::size_t>(*status.native_samples?*status.native_samples:record.samples):std::nullopt;
        const char* source=status.source_label?status.source_label:"NATIVE";char count[64];
        if(raw)std::snprintf(count,sizeof(count),AppUi::text("raw %zu | t(s)"),*raw);
        else std::snprintf(count,sizeof(count),"%s",AppUi::text("raw ? | t(s)"));
        const std::string label=(live_active_?std::string("LIVE "):std::string{})+(source_inline?std::string(count):std::string(AppUi::text(source))+" | "+count);
        const auto at=ImGui::GetCursorScreenPos();const float height=ImGui::GetFrameHeight();width=std::max(1.f,width);
        ImGui::Dummy({width,height});const ImVec4 clip{at.x,at.y,at.x+width,at.y+height};
        ImGui::GetWindowDrawList()->AddText(ImGui::GetFont(),ImGui::GetFontSize(),{at.x,at.y+ImGui::GetStyle().FramePadding.y},
            ImGui::ColorConvertFloat4ToU32(AppUi::functionColor(AppUi::FunctionRole::Acquisition)),label.c_str(),nullptr,0,&clip);
        if(ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)){
            ImGui::BeginTooltip();W::Text("Record source: %s",source);W::Text("Displayed samples: %zu",record.samples-first_preview_sample_);
            if(raw)W::Text("Native samples: %zu",*raw);else W::TextUnformatted("Native sample count unknown");
            if(record.samples&&record.dt>0)W::Text("Time (s): first %.6g | interval %.6g",record_first_time(record),record.dt);
            else W::TextUnformatted("Time unit: seconds");
            W::Text("%zu channels",record.positions.size());ImGui::EndTooltip();
        }
    }
    const TraceSelection& selection(const Record& record,std::uint64_t generation,const TraceSelectionRequest& request){
        const auto& previous=cached_request_;
        if(selection_record_!=&record||selection_generation_!=generation||selection_receivers_!=record.positions.size()||
            previous.mode!=request.mode||previous.first!=request.first||previous.count!=request.count||previous.row!=request.row||
            previous.receiver!=request.receiver||previous.tolerance_m!=request.tolerance_m){
            cached_selection_=select_traces(record,request);cached_request_=request;selection_record_=&record;selection_generation_=generation;selection_receivers_=record.positions.size();}
        return cached_selection_;
    }
    ImVec4 polarity_color(bool positive)const{const auto& c=Seismic::wavePalette(palette)[positive?4:0];return {c[0],c[1],c[2],1};}
    ImPlotColormap colormap(int palette_index=-1)const{
        if(palette_index<0)palette_index=palette;
        const int alpha=std::clamp(int(std::lround(density_opacity*20)),1,20);
        const auto name="Wave3DTracePalette"+std::to_string(palette_index)+"Alpha"+std::to_string(alpha);
        const auto found=ImPlot::GetColormapIndex(name.c_str());if(found>=0)return found;
        ImVec4 colors[5];const auto& p=Seismic::wavePalette(palette_index);
        for(int i=0;i<5;++i)colors[i]={p[i][0],p[i][1],p[i][2],alpha*.05f};
        return ImPlot::AddColormap(name.c_str(),colors,5,false);
    }
    void navigation(ImVec2 size){const auto p=ImGui::GetCursorScreenPos(),mouse=ImGui::GetIO().MousePos;
        const bool inside=mouse.x>=p.x&&mouse.y>=p.y&&mouse.x<p.x+size.x&&mouse.y<p.y+size.y;
        if(inside&&ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem)&&
            (ImGui::GetIO().MouseWheel!=0||ImGui::IsMouseDragging(ImGuiMouseButton_Left)||ImGui::IsMouseDragging(ImGuiMouseButton_Right)||ImGui::IsMouseDragging(ImGuiMouseButton_Middle))){auto_fit=false;fit_=false;}}
    TracePreviewSettings quality(std::size_t channels)const{auto result=processing;if(!channels)return result;
        result.first_sample=first_preview_sample_;
        const auto per_channel=cache_.budget()/channels,base=TracePreviewCache::entry_bytes(0);
        if(per_channel<TracePreviewCache::entry_bytes(4))throw std::length_error("Selected traces exceed the CPU preview budget even at minimum display quality");
        result.max_points=std::min(result.max_points,(per_channel-base)/(2*sizeof(double)));
        return result;
    }
    void choose_component(const Record& record,const char* label){namespace W=AppUi::Widgets;
        if(W::BeginCombo(label,component_label(record,component).c_str())){
            for(int c=0;c<3;++c)if(record.component_mask&(1u<<c))if(W::Selectable(component_label(record,c).c_str(),component==c)){component=c;fit_=true;}
            ImGui::EndCombo();}
    }
    void selection_control(const Record& record,const TraceSelection& selected,bool labeled){namespace W=AppUi::Widgets;
        if(selection_mode==1||selection_mode==2){row_=int(selected.row)+1;
            fit_|=W::SliderInt(labeled?"Receiver row":"##TraceRow",&row_,1,int(std::max(std::size_t(1),selected.row_count)),"%d");}
        else if(selection_mode==3){int range[]{first_,count_};if(W::InputInt2(labeled?"First / visible traces":"##TraceRange",range)){
                first_=std::clamp(range[0],1,int(record.positions.size()));count_=std::clamp(range[1],1,int(record.positions.size())-first_+1);fit_=true;}}
        else if(selection_mode==4)fit_|=W::SliderInt(labeled?"Receiver":"##TraceReceiver",&receiver_,1,int(record.positions.size()),"%d");
        else W::TextDisabled("%zu channels",selected.indices.size());
        if(!labeled&&ImGui::IsItemHovered())W::SetTooltip(selection_mode==1||selection_mode==2?"Receiver row":selection_mode==3?"First / visible traces":"Receiver");
    }
    TraceSelectionRequest request(const Record& record)const{TraceSelectionRequest value;value.mode=static_cast<TraceSelectionMode>(selection_mode);
        value.row=std::size_t(std::max(0,row_-1));value.first=std::size_t(std::max(0,first_-1));value.count=std::size_t(std::max(1,count_));value.receiver=std::size_t(std::max(0,receiver_-1));
        if(selection_mode==1||selection_mode==2)value.tolerance_m=record.coordinates_in_metres?tolerance_m:0;
        return value;
    }
    void details(const Record& record){namespace W=AppUi::Widgets;
        W::TextDisabled(selection_mode==4&&style<3?"Horizontal: time (s) | Vertical: display amplitude":"Horizontal: receiver ID | Vertical: time (s), downward");
        W::TextDisabled("Visible %zu / %zu channels | raw peak %s",shown_channels_,cached_selection_.indices.size(),wave3d::ui::display_quantity(shown_raw_peak_,unit(record),4).c_str());
        W::TextDisabled("Signed-extrema preview <= %zu / %zu points per trace | heatmap %zu x %d | CPU %.2f / 32 MiB",shown_points_,record.samples,shown_channels_,shown_heat_rows_,double(cache_bytes())/(1024*1024));
        if(processing.agc.enabled)W::TextDisabled("AGC ON | %.0f ms | strength %.2f | max %.0fx | raw data retained",processing.agc.window_ms,processing.agc.strength,processing.agc.max_boost);
    }
    void options_popup(const Record& record,const TraceSelection& selected){namespace W=AppUi::Widgets;
        if(!ImGui::BeginPopup("TraceOptions"))return;
        if(W::Checkbox("LIVE window (1000 raw steps)",&live_window))fit_=true;
        if(ImGui::IsItemHovered())W::SetTooltip("LIVE shows the most recent 1000 raw steps. Original three-component samples and exports are retained. Disable it to inspect the complete record.");
        if(live_active_&&processing.agc.enabled)W::TextWrapped("LIVE AGC and amplitude scaling use the visible preview window; raw samples are retained.");
        ImGui::SetNextItemWidth(ImGui::GetFontSize()*9);choose_component(record,"Component");
        selection_control(record,selected,true);
        if(selection_mode==4&&record.component_known)W::Checkbox("Overlay available 3C",&three_components);
        if(!record.amplitude_unit_known&&!record.amplitude_unit.empty())W::TextDisabled("Unconfirmed unit metadata: %s",record.amplitude_unit.c_str());
        if(style==3||style==4){W::SliderFloat("Heatmap range",&heatmap_range,.01f,2.f,"%.2f");W::SliderFloat("Density opacity",&density_opacity,.05f,1.f,"%.2f");
            if(selection_mode==4)W::TextWrapped("Heatmap shows the selected component; waveform view overlays available 3C.");}
        W::Combo("Record palette",&palette,Seismic::wavePaletteNames);
        if(selection_mode==1||selection_mode==2){ImGui::BeginDisabled(!record.coordinates_in_metres);
            double edited=tolerance_m;if(W::InputDouble("Grouping tolerance (m)",&edited,.01,.1,"%.6g")){
                if(std::isfinite(edited)&&edited>=0){tolerance_m=edited;fit_=true;}
                else W::TextWrapped("Receiver grouping tolerance must be finite and nonnegative");}ImGui::EndDisabled();
            if(!record.coordinates_in_metres)W::TextWrapped("Metre tolerance disabled: file coordinates have unknown/non-metre units.");
            else W::TextDisabled("Grouping tolerance %.6g m | fixed %.6g, depth %.6g %s",tolerance_m,selected.fixed_coordinate,selected.depth,"m");}
        fit_|=W::SliderFloat("Trace gain",&gain,.1f,20.f,"%.2fx",ImGuiSliderFlags_AlwaysClamp);
        W::Checkbox("Automatic gain compensation",&processing.agc.enabled);
        if(processing.agc.enabled){auto slider=[&](const char* name,double& value,float lo,float hi,const char* format){float edited=float(value);
                if(W::SliderFloat(name,&edited,lo,hi,format,ImGuiSliderFlags_AlwaysClamp))value=edited;};
            slider("AGC window (ms)",processing.agc.window_ms,1,2000,"%.0f ms");slider("AGC strength",processing.agc.strength,0,1,"%.2f");
            slider("Maximum AGC boost",processing.agc.max_boost,1,200,"%.0fx");slider("Noise floor (percent of peak)",processing.agc.noise_floor_percent,0,2,"%.3f%%");}
        W::Checkbox("Normalize each trace",&normalize_each);W::Checkbox("Auto fit traces",&auto_fit);
        W::TextWrapped("AGC, gain and normalization change display only. Raw samples and exports are retained.");
        W::TextWrapped(normalize_each?"Each channel has its own scale; relative amplitudes are not comparable.":"A shared scale preserves relative amplitudes among the visible channels.");
        if(W::Button("Reset viewer display")){processing={};gain=1;normalize_each=false;auto_fit=true;style=0;palette=1;heatmap_range=1;density_opacity=.85f;fit_=true;}
        if(W::Button("Record focus"))request_record_focus=true;
        details(record);
        ImGui::EndPopup();
    }
#include "trace_gather_ui.inl"
    void draw_line(const char* label,Wiggle& plot,const ImVec4& color){
        const auto count=int(plot.indices?plot.indices->size():plot.series->values.size());
        render_metrics_.points+=std::size_t(count);
        const int fill=plot_only_?(gather_mode_==3?0:gather_fill_):style;
        if(fill==1||fill==2){plot.polarity=fill==1?1:-1;ImPlot::SetNextFillStyle(polarity_color(fill==1),.3f);
            ImPlot::PlotShadedG(label,point,&plot,baseline,&plot,count);}
        plot.polarity=0;ImPlot::SetNextLineStyle(color,1.2f);ImPlot::PlotLineG(label,point,&plot,count);
    }
    void single(const Record& record,std::uint64_t generation,const TraceSelection& selected){namespace W=AppUi::Widgets;
        auto settings=quality(3);if(plot_only_)settings.agc={};const auto receiver=selected.indices.front();std::array<std::shared_ptr<const TracePreview>,3> series;
        double peak=0,raw_peak=0;for(int c=0;c<3;++c)if((record.component_mask&(1u<<c))&&(plot_only_?(gather_components_&(1u<<c))!=0:(three_components&&record.component_known||c==component))){
            series[c]=cache_.get(record,generation,receiver,c,settings,selected.key);peak=std::max(peak,series[c]->peak);raw_peak=std::max(raw_peak,series[c]->raw_peak);}
        const auto available=plot_only_?gather_plot_size_:ImGui::GetContentRegionAvail();const ImVec2 size{std::max(1.f,available.x),std::max(1.f,available.y)};navigation(size);
        const bool short_plot=size.y<4*ImGui::GetFontSize();
        const ImPlotAxisFlags compact_x=plot_only_?ImPlotAxisFlags_NoDecorations:short_plot?ImPlotAxisFlags_NoLabel|ImPlotAxisFlags_NoTickLabels:0;
        const ImPlotAxisFlags compact_y=plot_only_?ImPlotAxisFlags_NoDecorations:short_plot?ImPlotAxisFlags_NoLabel:0;
        const auto amplitude=normalize_each?std::string(AppUi::text("Normalized display amplitude")):std::string(AppUi::text(processing.agc.enabled?"AGC display amplitude":"Display amplitude"))+" ("+unit(record)+")";
        if(ImPlot::BeginPlot("Single receiver###TraceSingle",size,plot_only_?ImPlotFlags_CanvasOnly|ImPlotFlags_NoFrame:ImPlotFlags_NoTitle|(short_plot?ImPlotFlags_NoLegend:0))){
            PlotEnd end;++drawn_plots_;last_plot_height_=size.y;ImPlot::SetupAxes(AppUi::text("Time (s)"),amplitude.c_str(),compact_x,compact_y);if(!plot_only_)ImPlot::SetupLegend(ImPlotLocation_NorthEast,ImPlotLegendFlags_Horizontal);
            if(fit_||auto_fit){ImPlot::SetupAxisLimits(ImAxis_X1,record_first_time(record)+double(first_preview_sample_)*record.dt-(record.samples==1?.5*record.dt:0),record_first_time(record)+double(record.samples-1)*record.dt+(record.samples==1?.5*record.dt:0),ImPlotCond_Always);
                const double limit=normalize_each?1.15:std::max(peak,1e-20)*1.15;ImPlot::SetupAxisLimits(ImAxis_Y1,-limit,limit,ImPlotCond_Always);fit_=false;}
            ImPlot::SetupFinish();const auto limits=ImPlot::GetPlotLimits();const auto bins=std::size_t(std::max(1.f,std::ceil(ImPlot::GetPlotSize().x*.5f)));
            const auto& p=Seismic::wavePalette(palette);const int color_index[]{0,3,4};
            for(int c=0;c<3;++c)if(series[c]){Wiggle line{series[c].get(),0,normalize_each?series[c]->peak:1,double(gain),0,true};
                trace_pixel_envelope(envelope_,*series[c],limits.X.Min,limits.X.Max,bins);line.indices=&envelope_;
                const auto& color=p[color_index[c]];const auto label=component_label(record,c);const ImVec4 on_white[]{ImVec4(.12f,.3f,.72f,1),ImVec4(.12f,.5f,.25f,1),ImVec4(.75f,.15f,.16f,1)};
                draw_line(label.c_str(),line,plot_only_?on_white[c]:ImVec4(color[0],color[1],color[2],1));}
            if(plot_only_){gather_ticks(record,selected,true);if(ImPlot::IsPlotHovered()&&ImPlot::GetPlotMousePos().x>=record_first_time(record)&&ImPlot::GetPlotMousePos().x<=record_first_time(record)+(record.samples-1)*record.dt){const auto mouse=ImPlot::GetPlotMousePos();const auto sample=std::size_t(std::clamp(std::llround((mouse.x-record_first_time(record))/record.dt),0ll,static_cast<long long>(record.samples-1)));std::string text;char line[128];std::snprintf(line,sizeof(line),"ID %lld\nt %.9g",static_cast<long long>(id(record,receiver)),record_first_time(record)+sample*record.dt);text=line;for(int c=0;c<3;++c)if(series[c]){std::snprintf(line,sizeof(line),"\n%s %.6g",component_label(record,c).c_str(),double(record_sample(record,c,receiver,sample)));text+=line;}ImGui::SetTooltip("%s",text.c_str());}}

        }
        shown_raw_peak_=raw_peak;shown_channels_=1;shown_points_=settings.max_points;shown_heat_rows_=0;
        if(!plot_only_&&ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)){ImGui::BeginTooltip();W::TextDisabled("Horizontal: time (s) | Vertical: display amplitude");W::TextDisabled("R%lld | raw peak %s | preview <= %zu / %zu samples",static_cast<long long>(id(record,receiver)),wave3d::ui::display_quantity(raw_peak,unit(record),4).c_str(),settings.max_points,record.samples);ImGui::EndTooltip();}
    }
    void section(const Record& record,std::uint64_t generation,const TraceSelection& selected){namespace W=AppUi::Widgets;
        const int plot_style=plot_only_?(gather_mode_==1?0:gather_mode_==2?4:3):this->style,plot_component=this->component;
        const bool per_trace=plot_only_?false:this->normalize_each;
        const float plot_gain=this->gain,plot_range=plot_only_?1/std::max(.01f,this->gain):this->heatmap_range;
        const auto total=selected.indices.size();auto settings=quality(total);if(plot_only_)settings.agc={};const auto available=plot_only_?gather_plot_size_:ImGui::GetContentRegionAvail();
        const float colorbar_width=std::max(100.f,ImGui::CalcTextSize("-2.00").x+3*ImGui::GetFontSize());
        const bool colorbar=!plot_only_&&(plot_style==3||plot_style==4)&&available.x>=colorbar_width+ImGui::GetStyle().ItemSpacing.x+8*ImGui::GetFontSize()&&available.y>=4*ImGui::GetFontSize();
        const ImVec2 size{std::max(1.f,available.x-(colorbar?colorbar_width+ImGui::GetStyle().ItemSpacing.x:0.f)),std::max(1.f,available.y)};navigation(size);
        const bool short_plot=size.y<4*ImGui::GetFontSize();
        const ImPlotAxisFlags compact_x=plot_only_?ImPlotAxisFlags_NoDecorations:short_plot?ImPlotAxisFlags_NoLabel|ImPlotAxisFlags_NoTickLabels:0;
        const ImPlotAxisFlags compact_y=ImPlotAxisFlags_Invert|(plot_only_?ImPlotAxisFlags_NoDecorations:short_plot?ImPlotAxisFlags_NoLabel:0);
        double common_peak=0,raw_peak=0;std::size_t visible_count=0;int heat_rows=0;
        if(ImPlot::BeginPlot("Receiver section###TraceSection",size,plot_only_?ImPlotFlags_CanvasOnly|ImPlotFlags_NoFrame:ImPlotFlags_NoTitle|ImPlotFlags_NoLegend)){
            PlotEnd end;++drawn_plots_;last_plot_height_=size.y;ImPlot::SetupAxes(plot_only_?u8"道序":AppUi::text("Receiver (recorded ID)"),AppUi::text("Time (s)"),compact_x,compact_y);
            const double time_min=record_first_time(record)+double(first_preview_sample_)*record.dt-.5*record.dt,time_max=record_first_time(record)+(double(record.samples)-.5)*record.dt;
            if(short_plot&&!plot_only_)ImPlot::SetupAxisTicks(ImAxis_Y1,time_min,time_max,2,nullptr,false);
            if(fit_||auto_fit){const double margin=plot_only_?.5:.5*plot_gain+.1;ImPlot::SetupAxisLimits(ImAxis_X1,1-margin,double(total)+margin,ImPlotCond_Always);
                ImPlot::SetupAxisLimits(ImAxis_Y1,time_min,time_max,ImPlotCond_Always);fit_=false;}
            std::vector<double> ticks;std::vector<std::string> labels;std::vector<const char*> text;
            const auto tick_stride=std::max(std::size_t(1),(total+19)/20);
            for(std::size_t i=0;i<total;i+=tick_stride){ticks.push_back(double(i+1));labels.push_back(plot_only_?std::to_string(i+1):"R"+std::to_string(id(record,selected.indices[i])));}
            for(const auto& label:labels)text.push_back(label.c_str());if(!plot_only_)ImPlot::SetupAxisTicks(ImAxis_X1,ticks.data(),int(ticks.size()),text.data());
            ImPlot::SetupFinish();const auto limits=ImPlot::GetPlotLimits();const double margin=std::ceil(.5*plot_gain)+1;
            const auto bins=std::size_t(std::max(1.f,std::ceil(ImPlot::GetPlotSize().y*.5f)));
            const auto begin=std::size_t(std::clamp(std::floor(limits.X.Min-margin-1),0.0,double(total)));
            const auto finish=std::size_t(std::clamp(std::ceil(limits.X.Max+margin),double(begin),double(total)));visible_count=finish-begin;
            if((plot_style==3||plot_style==4)&&visible_count){
                heat_rows=int(std::min({std::size_t(1024),record.samples-first_preview_sample_,bins*2,density_budget_/(sizeof(float)*visible_count)}));
                if(heat_rows<1)throw std::length_error("Visible heatmap exceeds its bounded CPU buffer");
                density_cache_.update(record,generation,selected,plot_component,settings,begin,finish,heat_rows,per_trace,cache_);
                common_peak=density_cache_.peak;raw_peak=density_cache_.raw_peak;
                const double scale=per_trace?1:common_peak>0?common_peak:1;
                ImPlot::PushColormap(colormap(plot_only_&&gather_gray_?3:-1));
                ImPlot::PlotHeatmap("##TraceDensity",density_cache_.pixels.data(),heat_rows,int(visible_count),-scale*plot_range,scale*plot_range,nullptr,
                    {double(begin)+.5,time_max},{double(finish)+.5,time_min});ImPlot::PopColormap();
            }else for(std::size_t i=begin;i<finish;++i){const auto value=cache_.get(record,generation,selected.indices[i],plot_component,settings,selected.key);
                common_peak=std::max(common_peak,value->peak);raw_peak=std::max(raw_peak,value->raw_peak);}
            if(plot_only_&&ImPlot::IsPlotHovered()){
                const auto mouse=ImPlot::GetPlotMousePos();
                if(mouse.x>=.5&&mouse.x<double(total)+.5&&mouse.y>=time_min&&mouse.y<=time_max){
                    const auto col=std::size_t(std::clamp(std::llround(mouse.x)-1,0ll,static_cast<long long>(total-1)));
                    const auto receiver=selected.indices[col];const auto sample=std::size_t(std::clamp(std::llround((mouse.y-record_first_time(record))/record.dt),0ll,static_cast<long long>(record.samples-1)));
                    ImGui::SetTooltip(u8"道序 %zu / ID %lld\n时间 %.9g\n原始幅值 %.6g",receiver+1,static_cast<long long>(id(record,receiver)),record_first_time(record)+sample*record.dt,double(record_sample(record,plot_component,receiver,sample)));
                }
            }
            if(plot_style!=3)for(std::size_t i=begin;i<finish;++i){const auto value=cache_.get(record,generation,selected.indices[i],plot_component,settings,selected.key);
                Wiggle line{value.get(),double(i+1),per_trace?value->peak:common_peak,.45*plot_gain};
                trace_pixel_envelope(envelope_,*value,limits.Y.Min,limits.Y.Max,bins);line.indices=&envelope_;
                const auto label="R"+std::to_string(value->trace_id)+"###Trace"+std::to_string(value->receiver);
                draw_line(label.c_str(),line,plot_only_&&gather_mode_==1?ImVec4(.08f,.08f,.08f,1):AppUi::palette().text);}
            if(plot_only_)gather_ticks(record,selected,false);
        }
        shown_raw_peak_=raw_peak;shown_channels_=visible_count;shown_points_=settings.max_points;shown_heat_rows_=heat_rows;
        const bool plot_hovered=ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal);
        if(colorbar){
            ImGui::SameLine();ImPlot::ColormapScale(AppUi::text("Normalized amplitude"),-plot_range,plot_range,
                {colorbar_width,size.y},"%.2f",ImPlotColormapScaleFlags_None,colormap());
            if(ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)){
                ImGui::BeginTooltip();W::TextUnformatted(per_trace?"Each channel has its own scale; relative amplitudes are not comparable.":"A shared scale preserves relative amplitudes among the visible channels.");
                W::TextWrapped("AGC, plot_gain and normalization change display only. Raw samples and exports are retained.");ImGui::EndTooltip();}
        }
        if(plot_hovered&&!plot_only_){ImGui::BeginTooltip();details(record);ImGui::EndTooltip();}
    }
public:
    TracePreviewSettings processing;
    double tolerance_m=0;
    int selection_mode=0,style=0,component=2,palette=1;
    bool three_components=true,normalize_each=false,auto_fit=true,request_record_focus=false;
    bool live_window=true;
    float gain=1,heatmap_range=1,density_opacity=.85f;
    void reset_view(){fit_=true;}
    void clear(){cache_.clear();density_cache_.clear();std::vector<std::size_t>().swap(envelope_);cached_selection_={};selection_record_=nullptr;last_record_=nullptr;fit_=true;request_record_focus=false;source_inline_=false;render_metrics_={};}
    std::size_t cache_bytes()const{return cache_.bytes()+density_cache_.pixels.capacity()*sizeof(float)+envelope_.capacity()*sizeof(std::size_t);}
    std::size_t cache_hits()const{return cache_.hits();}std::size_t cache_misses()const{return cache_.misses();}
    std::size_t drawn_plots()const{return drawn_plots_;}float last_plot_height()const{return last_plot_height_;}
    const ToolbarBounds& toolbar_bounds()const{return toolbar_bounds_;}
    // This standalone combo owns and closes its complete ID/style scope. The
    // caller can select the corresponding immutable record immediately, then
    // draw() continues the first header row without an extra permanent row.
    void draw_source_selector(int& source,bool has_import){namespace W=AppUi::Widgets;
        ImGui::PushID(this);IdEnd id_scope;if(!has_import)source=0;source=std::clamp(source,0,1);
        const auto& ui=ImGui::GetStyle();const float width=ImGui::GetContentRegionAvail().x;
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,ImVec2(ui.FramePadding.x,2));StyleEnd compact_style{1};
        ImGui::SetNextItemWidth(std::max(1.f,std::min(ImGui::GetFontSize()*5.2f,width*.23f)));
        ImGui::BeginDisabled(!has_import);W::Combo("##TraceRecordSource",&source,"Native\0Imported\0");ImGui::EndDisabled();
        if(ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))W::SetTooltip("Record source");
        ImGui::SameLine(0,std::min(ui.ItemSpacing.x,std::max(0.f,width*.03f)));source_inline_=true;
    }
    // Single-row controls and one plot; no legacy header/status rows.
    void draw_gather_only(const Record& record,std::uint64_t generation){
        const auto size=ImGui::GetContentRegionAvail();if(size.x<32||size.y<24)return;
        ImGui::PushID("ActiveGather");IdEnd id_scope;
        if(last_record_!=&record||last_generation_!=generation||!record.samples){
            cache_.clear();density_cache_.clear();selection_record_=nullptr;
            last_record_=&record;last_generation_=generation;fit_=auto_fit=true;
        }
        gather_toolbar(record);
        if(!gather_render_){ImGui::TextDisabled("%s",u8"\u8bb0\u5f55\u6e32\u67d3\u5df2\u5173\u95ed");return;}
        if(!record.samples||record.positions.empty()){ImGui::TextDisabled("%s",u8"\u6682\u65e0\u5730\u9707\u8bb0\u5f55");return;}
        if(!record.uniform_time){ImGui::TextDisabled("%s",u8"\u8bb0\u5f55\u9053\u65f6\u949f\u4e0d\u4e00\u81f4");return;}
        if(gather_mode_!=3&&!(record.component_mask&(1u<<component))){ImGui::TextDisabled("%s",u8"\u5f53\u524d\u5206\u91cf\u65e0\u8bb0\u5f55");return;}
        try{
            if(record.positions.size()>std::size_t(std::numeric_limits<int>::max()))throw std::length_error("Too many receiver traces");
            receiver_=std::clamp(receiver_,1,int(record.positions.size()));
            first_=std::clamp(first_,1,int(record.positions.size()));count_=std::clamp(count_,1,int(record.positions.size())-first_+1);
            int validate_component=component;if(gather_mode_==3){validate_component=0;while(validate_component<3&&!(gather_components_&record.component_mask&(1u<<validate_component)))++validate_component;}
            if(validate_component>2)throw std::invalid_argument("No selected components");
            (void)trace_detail::validate(record,record.positions.size()-1,validate_component);
            const double low=record_first_time(record)-.5*record.dt,high=record_first_time(record)+(double(record.samples)-.5)*record.dt;
            if(!std::isfinite(low)||!std::isfinite(high)||!(high>low))throw std::invalid_argument("Trace cell edges are not representable");
            auto query=request(record);if(gather_mode_==3){query.mode=TraceSelectionMode::Single;query.receiver=std::size_t(receiver_-1);}
            const auto& selected=selection(record,generation,query);first_preview_sample_=0;live_active_=false;
            if(gather_mode_!=3&&(selection_mode==1||selection_mode==2))row_=int(selected.row)+1;
            if(selected.indices.empty())return;
            struct Scope {bool& flag;explicit Scope(bool& f):flag(f){flag=true;}~Scope(){flag=false;}} scope(plot_only_);
            gather_frame_begin();
            struct FrameEnd {TracePanel& owner;~FrameEnd(){owner.gather_frame_end();}} frame{*this};
            if(gather_plot_size_.x<2*ImGui::GetFontSize()||gather_plot_size_.y<ImGui::GetTextLineHeight())return;
            if(gather_mode_==3)single(record,generation,selected);else section(record,generation,selected);
        }catch(const std::exception&){density_cache_.clear();ImGui::TextDisabled("%s",u8"\u8bb0\u5f55\u6570\u636e\u6216\u65f6\u95f4\u8f74\u65e0\u6548");}
    }
    std::size_t density_builds()const{return density_cache_.builds();}
    std::size_t density_appends()const{return density_cache_.appends();}
    void draw(const Record& record,std::uint64_t generation,const TraceRecordStatus& status={}){namespace W=AppUi::Widgets;
        ImGui::PushID(this);IdEnd id_scope;
        live_active_=live_window&&status.live;first_preview_sample_=live_active_&&record.samples>1000?record.samples-1000:0;
        struct Measure {RenderMetrics& value;ImDrawList* draw;int vertices;std::chrono::steady_clock::time_point start;
            ~Measure(){value.vertices=std::size_t(draw->VtxBuffer.Size-vertices);value.cpu_ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();}};
        render_metrics_={first_preview_sample_,record.samples-first_preview_sample_,0,0,0,0,live_active_};
        auto* list=ImGui::GetWindowDrawList();Measure measure{render_metrics_,list,list->VtxBuffer.Size,std::chrono::steady_clock::now()};
        const bool source_inline=source_inline_;source_inline_=false;
        toolbar_bounds_={};
        if(!record.samples||record.positions.empty()){status_cell(record,status,source_inline,ImGui::GetContentRegionAvail().x);W::TextWrapped("Run or import a record to inspect receiver traces.");return;}
        if(!record.uniform_time){status_cell(record,status,source_inline,ImGui::GetContentRegionAvail().x);W::TextWrapped("Per-trace clocks differ. Original timing is retained; choose an explicit resampling or alignment policy before using one display time axis.");return;}
        if(!record.trace_ids.empty()&&record.trace_ids.size()!=record.positions.size())throw std::invalid_argument("Record trace IDs do not match receiver geometry");
        if(record.positions.size()>std::size_t(std::numeric_limits<int>::max()))throw std::length_error("Receiver count exceeds UI index limits");
        receiver_=std::clamp(receiver_,1,int(record.positions.size()));first_=std::clamp(first_,1,int(record.positions.size()));count_=std::clamp(count_,1,int(record.positions.size())-first_+1);
        if(last_record_!=&record||last_generation_!=generation){last_record_=&record;last_generation_=generation;fit_=true;}
        if(component<0||component>2||!(record.component_mask&(1u<<component))){component=0;while(component<3&&!(record.component_mask&(1u<<component)))++component;}
        if(component>2){status_cell(record,status,source_inline,ImGui::GetContentRegionAvail().x);W::TextWrapped("This record contains no available amplitude component.");return;}
        const TraceSelection* selected=nullptr;
        {
            const auto& ui=ImGui::GetStyle();
            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,ImVec2(ui.FramePadding.x,2));
            ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,ImVec2(ui.ItemSpacing.x,3));StyleEnd compact_style{2};
            // Exactly two header rows. Complete settings remain in the popup;
            // narrower panels omit optional header controls instead of wrapping.
            if(ImGui::BeginTable("TraceHeader",3,ImGuiTableFlags_SizingStretchProp|ImGuiTableFlags_NoPadOuterX)){
                const float available=ImGui::GetContentRegionAvail().x,font=ImGui::GetFontSize();
                ImGui::TableSetupColumn("##Selection",ImGuiTableColumnFlags_WidthStretch,1);
                ImGui::TableSetupColumn("##Style",ImGuiTableColumnFlags_WidthStretch,1);
                ImGui::TableSetupColumn("##Status",ImGuiTableColumnFlags_WidthFixed,std::max(1.f,std::min(font*7.2f,available*.40f)));
                ImGui::TableNextColumn();ImGui::SetNextItemWidth(-1);fit_|=W::Combo("##TraceSelection",&selection_mode,"All traces\0X row (fixed Y)\0Y column (fixed X)\0Selected range\0Single (3C)\0");
                if(ImGui::IsItemHovered())W::SetTooltip("Selection");
                ImGui::TableNextColumn();ImGui::SetNextItemWidth(-1);fit_|=W::Combo("##TraceDisplay",&style,"Waveform\0Positive variable area\0Negative variable area\0Heatmap\0Heatmap + waveform\0");
                if(ImGui::IsItemHovered())W::SetTooltip("Display");
                ImGui::TableNextColumn();status_cell(record,status,source_inline,ImGui::GetContentRegionAvail().x);ImGui::EndTable();}
            selected=&selection(record,generation,request(record));
            const float width=ImGui::GetContentRegionAvail().x,font=ImGui::GetFontSize();
            if(width<=2)return;
            const float gap=std::min(ui.ItemSpacing.x,std::max(0.f,(width-2)*.1f));
            const float full_options_width=W::CalcTextSize("Trace options").x+2*ui.FramePadding.x;
            const float fit_width=W::CalcTextSize("Fit").x+2*ui.FramePadding.x;
            const float auto_width=W::CalcTextSize("Auto").x+ImGui::GetFrameHeight()+ui.ItemInnerSpacing.x;
            float focus_width=font*1.7f;
            const bool compact_options=width<full_options_width+fit_width+focus_width+2*gap;
            float options_width=compact_options?ImGui::CalcTextSize("...").x+2*ui.FramePadding.x:full_options_width;
            const bool minimum_only=width<options_width+focus_width+gap;
            if(minimum_only){focus_width=(width-gap)*.45f;options_width=width-gap-focus_width;}
            const bool show_fit=!minimum_only&&width>=options_width+fit_width+focus_width+2*gap;
            const float minimum_buttons=options_width+focus_width+gap+(show_fit?fit_width+gap:0);
            const bool show_auto=show_fit&&width>=minimum_buttons+auto_width+gap;
            const float buttons=minimum_buttons+(show_auto?auto_width+gap:0);
            const bool show_component=width>=buttons+font*3+gap;
            const bool show_selection=width>=buttons+(show_component?font*3+gap:0)+font*3+gap;
            const int columns=2+int(show_fit)+int(show_auto)+int(show_component)+int(show_selection);
            toolbar_bounds_.left=ImGui::GetCursorScreenPos().x;toolbar_bounds_.right=toolbar_bounds_.left+width;toolbar_bounds_.compact=compact_options;
            bool open_options=false;
            // Explicit zero cell padding makes the measured widths authoritative
            // even when large English labels consume most of a narrow panel.
            ImGui::PushStyleVar(ImGuiStyleVar_CellPadding,ImVec2(0,ui.CellPadding.y));
            {
            StyleEnd no_cell_padding{1};
            if(ImGui::BeginTable("TraceTools",columns,ImGuiTableFlags_SizingFixedFit|ImGuiTableFlags_NoPadInnerX|ImGuiTableFlags_NoPadOuterX)){
                if(show_component)ImGui::TableSetupColumn("##Component",ImGuiTableColumnFlags_WidthFixed,font*3+gap);
                if(show_selection)ImGui::TableSetupColumn("##Receiver",ImGuiTableColumnFlags_WidthStretch);
                ImGui::TableSetupColumn("##Options",ImGuiTableColumnFlags_WidthFixed,options_width+gap);
                if(show_fit)ImGui::TableSetupColumn("##Fit",ImGuiTableColumnFlags_WidthFixed,fit_width+gap);
                if(show_auto)ImGui::TableSetupColumn("##Auto",ImGuiTableColumnFlags_WidthFixed,auto_width+gap);
                ImGui::TableSetupColumn("##Focus",ImGuiTableColumnFlags_WidthFixed,focus_width);
                if(show_component){ImGui::TableNextColumn();ImGui::SetNextItemWidth(-1);choose_component(record,"##TraceComponent");}
                if(show_selection){ImGui::TableNextColumn();ImGui::SetNextItemWidth(-1);selection_control(record,*selected,false);}
                ImGui::TableNextColumn();open_options=W::Button(compact_options?"...###TraceOptionsButton":"Trace options###TraceOptionsButton",ImVec2(options_width,0));
                toolbar_bounds_.options_left=ImGui::GetItemRectMin().x;toolbar_bounds_.options_right=ImGui::GetItemRectMax().x;
                if(ImGui::IsItemHovered())W::SetTooltip("Trace options");
                if(show_fit){ImGui::TableNextColumn();if(W::Button("Fit",ImVec2(fit_width,0)))reset_view();if(ImGui::IsItemHovered())W::SetTooltip("Reset View");}
                if(show_auto){ImGui::TableNextColumn();W::Checkbox("Auto",&auto_fit);if(ImGui::IsItemHovered())W::SetTooltip("Auto fit traces");}
                ImGui::TableNextColumn();if(ImGui::Button(">>",ImVec2(focus_width,0)))request_record_focus=true;
                toolbar_bounds_.focus_left=ImGui::GetItemRectMin().x;toolbar_bounds_.focus_right=ImGui::GetItemRectMax().x;toolbar_bounds_.valid=true;
                if(ImGui::IsItemHovered())W::SetTooltip("Record focus");ImGui::EndTable();
            }
            }
            if(open_options)ImGui::OpenPopup("TraceOptions");
            selected=&selection(record,generation,request(record));
            options_popup(record,*selected);
            live_active_=live_window&&status.live;first_preview_sample_=live_active_&&record.samples>1000?record.samples-1000:0;
            render_metrics_.live=live_active_;render_metrics_.first_sample=first_preview_sample_;render_metrics_.samples=record.samples-first_preview_sample_;
            selected=&selection(record,generation,request(record));
        }
        if(selected->indices.empty())return;
        const auto remaining=ImGui::GetContentRegionAvail();
        if(remaining.x<4*ImGui::GetFontSize()||remaining.y<std::max(24.f,ImGui::GetFontSize()*.8f)){
            if(W::SmallButton("Record focus"))request_record_focus=true;
            if(ImGui::IsItemHovered())W::SetTooltip("Enlarge the record panel or use Record focus to inspect the plot.");return;}
        if(selection_mode==4&&style<3)single(record,generation,*selected);else section(record,generation,*selected);
        render_metrics_.channels=shown_channels_;
    }
};
}

