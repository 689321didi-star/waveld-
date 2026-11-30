    // Presentation state only, never written into the solver configuration.
    int gather_mode_=0,gather_fill_=0;
    unsigned gather_components_=7;
    bool gather_render_=true,gather_gray_=true;
    ImVec2 gather_min_{},gather_size_{},gather_plot_size_{},gather_clip_min_{},gather_clip_max_{};
    float gather_band_=0;
    float gather_y_tick_em_=1;
    void gather_gain_control(float width){
        namespace Appearance=wave3d::ui::Appearance;
        const float gap=Appearance::px(4),value_width=ImGui::GetFontSize()*3.5f;
        ImGui::AlignTextToFramePadding();ImGui::TextUnformatted(u8"增益");ImGui::SameLine(0,gap);
        const float slider_width=std::max(Appearance::px(70),width-ImGui::CalcTextSize(u8"增益").x-value_width-2*gap);
        const float diameter=ImGui::GetFrameHeight()*.5f;
        ImGui::PushStyleVar(ImGuiStyleVar_GrabMinSize,diameter);
        for(const auto slot:{ImGuiCol_FrameBg,ImGuiCol_FrameBgHovered,ImGuiCol_FrameBgActive,ImGuiCol_SliderGrab,ImGuiCol_SliderGrabActive})ImGui::PushStyleColor(slot,{0,0,0,0});
        ImGui::SetNextItemWidth(slider_width);
        // Keep native keyboard/focus/drag behavior; only replace its artwork.
        ImGui::SliderFloat("##GatherGainSlider",&gain,.01f,100.f,"",ImGuiSliderFlags_Logarithmic|ImGuiSliderFlags_AlwaysClamp|ImGuiSliderFlags_NoInput);
        const auto lo=ImGui::GetItemRectMin(),hi=ImGui::GetItemRectMax();const bool active=ImGui::IsItemActive(),hovered=ImGui::IsItemHovered();
        ImGui::PopStyleColor(5);ImGui::PopStyleVar();
        auto* draw=ImGui::GetWindowDrawList();const float radius=diameter*.5f,track=Appearance::px(4),y=(lo.y+hi.y)*.5f;
        const float left=lo.x+2+radius,right=std::max(left,hi.x-2-radius);
        const float t=std::clamp(float((std::log(std::max(.01f,gain))-std::log(.01f))/std::log(100.f/.01f)),0.f,1.f),x=left+(right-left)*t;
        draw->AddRectFilled({left,y-track*.5f},{right,y+track*.5f},ImGui::GetColorU32(ImGuiCol_FrameBgHovered),track*.5f);
        draw->AddRectFilled({left,y-track*.5f},{x,y+track*.5f},ImGui::GetColorU32(ImGuiCol_ButtonActive),track*.5f);
        draw->AddCircleFilled({x,y},radius,ImGui::GetColorU32(ImGuiCol_Text));
        draw->AddCircle({x,y},radius,ImGui::GetColorU32(active||hovered?ImGuiCol_ButtonActive:ImGuiCol_Border),0,Appearance::px(1));
        ImGui::SameLine(0,gap);ImGui::SetNextItemWidth(value_width);
        ImGui::InputFloat("##GatherGainValue",&gain,0,0,"%.2f",ImGuiInputTextFlags_AutoSelectAll);
    }
    static std::string compact_tick(double value){
        if(value==0)value=0; // Suppress a negative zero introduced by tick arithmetic.
        char text[48];std::snprintf(text,sizeof(text),"%.3g",value);std::string result=text;
        if(result.size()>5){std::snprintf(text,sizeof(text),"%.0e",value);result=text;}
        const auto e=result.find('e');if(e!=std::string::npos){auto at=e+1;if(result[at]=='+')result.erase(at,1);if(result[at]=='-')++at;while(at+1<result.size()&&result[at]=='0')result.erase(at,1);}
        return result;
    }
    void gather_component_boxes(const Record& record){
        for(int c=0;c<3;++c){if(c)ImGui::SameLine();bool selected=(gather_components_&(1u<<c))!=0;
            ImGui::BeginDisabled(!(record.component_mask&(1u<<c)));
            const char* names[]{"Vx","Vy","Vz"};if(ImGui::Checkbox(names[c],&selected)){
                const auto next=selected?gather_components_|(1u<<c):gather_components_&~(1u<<c);
                if(next&record.component_mask){gather_components_=next;fit_=true;}}
            ImGui::EndDisabled();}
    }
    void gather_mode_parameters(const Record& record,bool popup){
        const bool density=gather_mode_==0||gather_mode_==2,wave=gather_mode_==1||gather_mode_==2;
        const float width=ImGui::GetFontSize()*6;
        if(density){ImGui::SetNextItemWidth(width);const char* preview=Seismic::wavePaletteNames;
            for(int i=0;i<palette&&*preview;++i)preview+=std::strlen(preview)+1;
            if(ImGui::BeginCombo("##GatherPalette",gather_gray_?u8"灰度":preview)){
                if(ImGui::Selectable(u8"灰度",gather_gray_))gather_gray_=true;
                // The legacy scientific palettes remain unchanged.
                const char* name=Seismic::wavePaletteNames;
                for(int i=0;*name;++i,name+=std::strlen(name)+1)if(ImGui::Selectable(name,!gather_gray_&&palette==i)){gather_gray_=false;palette=i;}
                ImGui::EndCombo();}
            if(!popup&&wave)ImGui::SameLine();}
        if(wave){ImGui::SetNextItemWidth(width);ImGui::Combo("##GatherFill",&gather_fill_,u8"无填充\0正波瓣\0负波瓣\0");}
        if(gather_mode_==3){ImGui::SetNextItemWidth(width);if(ImGui::DragInt("##GatherReceiver",&receiver_,1,1,std::max(1,int(record.positions.size())),u8"道 %d",ImGuiSliderFlags_AlwaysClamp))fit_=true;
            if(popup)gather_component_boxes(record);else{ImGui::SameLine();gather_component_boxes(record);}}
    }
    void gather_toolbar(const Record& record){
        namespace Appearance=wave3d::ui::Appearance;
        const auto start=ImGui::GetCursorScreenPos();const float width=ImGui::GetContentRegionAvail().x;
        const float gap=Appearance::px(4),mode_w=ImGui::CalcTextSize(u8"密度＋波形").x+ImGui::GetFrameHeight(),component_w=ImGui::GetFontSize()*3.4f;
        const float select_w=ImGui::CalcTextSize(u8"道选择…").x+2*ImGui::GetStyle().FramePadding.x;
        const float gain_w=ImGui::GetFontSize()*13,option_w=ImGui::CalcTextSize(u8"选项").x+2*ImGui::GetStyle().FramePadding.x;
        const float side=ImGui::GetFrameHeight(),toggle_w=Appearance::px(40);
        const float required=mode_w+component_w+select_w+gain_w+side+toggle_w+5*gap;
        const float params=gather_mode_==3?ImGui::GetFontSize()*18:ImGui::GetFontSize()*6*(gather_mode_==2?2:1)+gap;
        const bool compact=width<required+params+gap;
        // At very small widths options also hold gain/component; no wrapping.
        const bool narrow=width<required+option_w+gap;
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing,{gap,ImGui::GetStyle().ItemSpacing.y});
        ImGui::SetNextItemWidth(mode_w);if(ImGui::Combo("##GatherMode",&gather_mode_,u8"密度图\0多道波形\0密度＋波形\0单道曲线\0"))fit_=true;
        if(!narrow){ImGui::SameLine();ImGui::SetNextItemWidth(component_w);
            if(gather_mode_==3){const unsigned mask=gather_components_&record.component_mask;const auto count=std::to_string(int(bool(mask&1))+int(bool(mask&2))+int(bool(mask&4)))+"C";
                if(ImGui::BeginCombo("##GatherComponent",count.c_str())){gather_component_boxes(record);ImGui::EndCombo();}}
            else if(ImGui::Combo("##GatherComponent",&component,"Vx\0Vy\0Vz\0"))fit_=true;}
        ImGui::SameLine();if(ImGui::Button(u8"道选择…###GatherSelection",{select_w,0}))ImGui::OpenPopup("GatherSelection");
        ImGui::SameLine();
        if(compact||narrow){if(ImGui::Button(u8"选项###GatherOptions",{option_w,0}))ImGui::OpenPopup("GatherOptions");}
        else gather_mode_parameters(record,false);
        if(!narrow){ImGui::SameLine();gather_gain_control(std::max(gain_w,start.x+width-ImGui::GetCursorScreenPos().x-side-toggle_w-3*gap));}
        ImGui::SameLine();const float controls_right=start.x+width;
        // Keep the two final controls on the right, including narrow layouts.
        ImGui::SetCursorScreenPos({std::max(ImGui::GetCursorScreenPos().x,controls_right-toggle_w-side-gap),start.y});
        if(ImGui::Button(u8"\uf065###GatherFit",{side,side}))reset_view();
        if(ImGui::IsItemHovered())ImGui::SetTooltip("%s",u8"适配视图");ImGui::SameLine();
        ImGui::SetCursorScreenPos({ImGui::GetCursorScreenPos().x,start.y+side*.125f});
        auto config=ImGuiTogglePresets::DefaultStyle();config.Size={toggle_w,side*.75f};config.Flags|=ImGuiToggleFlags_Animated;config.AnimationDuration=.12f;
        config.On.KnobInset=config.Off.KnobInset=ImOffsetRect(Appearance::px(1.5f));
        ImGuiTogglePalette on{},off{};on.Frame=on.FrameHover=ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive);on.Knob=on.KnobHover=ImGui::GetStyleColorVec4(ImGuiCol_Text);
        off.Frame=ImGui::GetStyleColorVec4(ImGuiCol_FrameBg);off.FrameHover=ImGui::GetStyleColorVec4(ImGuiCol_FrameBgHovered);off.Knob=off.KnobHover=ImGui::GetStyleColorVec4(ImGuiCol_Text);config.On.Palette=&on;config.Off.Palette=&off;
        ImGui::Toggle("##GatherRender",&gather_render_,config);if(ImGui::IsItemHovered())ImGui::SetTooltip("%s",u8"地震记录渲染");
        if(ImGui::BeginPopup("GatherOptions")){
            if(narrow&&gather_mode_!=3){ImGui::SetNextItemWidth(component_w);if(ImGui::Combo("##PopupComponent",&component,"Vx\0Vy\0Vz\0"))fit_=true;}
            gather_mode_parameters(record,true);
            if(narrow)gather_gain_control(gain_w);
            ImGui::EndPopup();}
        if(ImGui::BeginPopup("GatherSelection")){
            ImGui::BeginDisabled(record.positions.empty());ImGui::SetNextItemWidth(ImGui::GetFontSize()*12);
            if(gather_mode_!=3&&ImGui::Combo("##GatherSelectionMode",&selection_mode,u8"全部道\0面阵行\0面阵列\0指定范围\0单道\0"))fit_=true;
            ImGui::SetNextItemWidth(ImGui::GetFontSize()*12);
            if(gather_mode_==3){if(ImGui::InputInt(u8"道序",&receiver_)){receiver_=std::clamp(receiver_,1,std::max(1,int(record.positions.size())));fit_=true;}}
            else if(selection_mode==1||selection_mode==2){if(ImGui::InputInt(u8"行/列序号",&row_)){row_=std::max(1,row_);fit_=true;}}
            else if(selection_mode==3){int range[]{first_,count_};if(ImGui::InputInt2(u8"起始道序/数量",range)){first_=std::clamp(range[0],1,std::max(1,int(record.positions.size())));count_=std::clamp(range[1],1,std::max(1,int(record.positions.size())-first_+1));fit_=true;}}
            else if(selection_mode==4){if(ImGui::InputInt(u8"道序",&receiver_)){receiver_=std::clamp(receiver_,1,std::max(1,int(record.positions.size())));fit_=true;}}
            ImGui::EndDisabled();ImGui::EndPopup();}
        if(!std::isfinite(gain))gain=1;gain=std::clamp(gain,.01f,100.f);
        ImGui::PopStyleVar();ImGui::SetCursorScreenPos({start.x,start.y+side});
    }
    void gather_frame_begin(){
        namespace Appearance=wave3d::ui::Appearance;
        gather_min_=ImGui::GetCursorScreenPos();gather_size_=ImGui::GetContentRegionAvail();
        gather_band_=std::ceil(std::max(ImGui::GetTextLineHeight(),gather_y_tick_em_*ImGui::GetFontSize())+Appearance::px(4));
        gather_plot_size_={std::max(1.f,gather_size_.x-2*gather_band_),std::max(1.f,gather_size_.y-gather_band_)};
        auto* draw=ImGui::GetWindowDrawList();gather_clip_min_=draw->GetClipRectMin();gather_clip_max_=draw->GetClipRectMax();
        // Neutral themed surround; white is a waveform canvas, not a transfer
        // function or a modification of density pixels.
        const auto background=ImGui::GetStyleColorVec4(ImGuiCol_WindowBg),border=ImGui::GetStyleColorVec4(ImGuiCol_Border),text=ImGui::GetStyleColorVec4(ImGuiCol_Text);
        draw->AddRectFilled(gather_min_,{gather_min_.x+gather_size_.x,gather_min_.y+gather_size_.y},ImGui::ColorConvertFloat4ToU32(background));
        ImPlot::PushStyleColor(ImPlotCol_PlotBg,gather_mode_==1||gather_mode_==3?ImVec4(1,1,1,1):background);
        ImPlot::PushStyleColor(ImPlotCol_PlotBorder,border);
        ImPlot::PushStyleColor(ImPlotCol_AxisText,text);
        ImPlot::PushStyleColor(ImPlotCol_AxisTick,text);
        ImGui::SetCursorScreenPos({gather_min_.x+gather_band_,gather_min_.y});
        ImPlot::PushStyleVar(ImPlotStyleVar_PlotPadding,{0,0});ImPlot::PushStyleVar(ImPlotStyleVar_FitPadding,{0,0});
        ImPlot::PushStyleVar(ImPlotStyleVar_LabelPadding,{0,0});
    }
    void gather_frame_end(){
        ImPlot::PopStyleColor(4);ImPlot::PopStyleVar(3);ImGui::SetCursorScreenPos(gather_min_);ImGui::Dummy(gather_size_);
    }
    void gather_ticks(const Record& record,const TraceSelection& selected,bool single){
        const auto limits=ImPlot::GetPlotLimits();const auto p=ImPlot::GetPlotPos(),size=ImPlot::GetPlotSize();auto* draw=ImGui::GetWindowDrawList();
        const auto color=ImGui::GetColorU32(ImGuiCol_Text),line=ImGui::GetColorU32(ImGuiCol_Border),tick_color=gather_mode_==1||gather_mode_==3?IM_COL32(70,70,70,255):color;const float h=ImGui::GetTextLineHeight(),pad=wave3d::ui::Appearance::px(2);
        float left_width=h;
        draw->PushClipRect(gather_clip_min_,gather_clip_max_,false);
        draw->AddRect(p,{p.x+size.x,p.y+size.y},line);
        const auto tick=[&](double value,bool horizontal,const std::string& label){const auto at=ImPlot::PlotToPixels(horizontal?value:limits.X.Min,horizontal?limits.Y.Max:value);const auto text=ImGui::CalcTextSize(label.c_str());
            ImVec2 text_at;
            if(horizontal){if(at.x<p.x||at.x>p.x+size.x)return;text_at={std::clamp(at.x-text.x*.5f,gather_min_.x+pad,gather_min_.x+gather_size_.x-pad-text.x),p.y+size.y+(gather_band_-h)*.5f};draw->AddLine({at.x,p.y+size.y},{at.x,p.y+size.y-pad},tick_color);}
            else{if(at.y<p.y||at.y>p.y+size.y)return;left_width=std::max(left_width,text.x);text_at={p.x-pad-text.x,std::clamp(at.y-h*.5f,p.y,p.y+size.y-h)};draw->AddLine({p.x,at.y},{p.x+pad,at.y},tick_color);}
            draw->AddText(text_at,color,label.c_str());
            const auto mouse=ImGui::GetIO().MousePos;if(ImGui::IsWindowHovered()&&mouse.x>=text_at.x&&mouse.x<=text_at.x+text.x&&mouse.y>=text_at.y&&mouse.y<=text_at.y+h){if(horizontal&&!single)ImGui::SetTooltip("%s",label.c_str());else ImGui::SetTooltip("%.12g",value);}
        };
        const auto numeric=[&](double lo,double hi,float pixels,bool horizontal){const float spacing=horizontal?std::max({ImGui::CalcTextSize(compact_tick(lo).c_str()).x,ImGui::CalcTextSize(compact_tick(hi).c_str()).x,h})+2*pad:h*2;
            const double raw=(hi-lo)/std::max(1.,double(pixels/spacing));if(!(raw>0)||!std::isfinite(raw))return;
            const double base=std::pow(10.,std::floor(std::log10(raw))),v=raw/base,step=(v<=1?1:v<=2?2:v<=5?5:10)*base;
            for(double x=std::ceil(lo/step)*step;std::isfinite(x)&&x<=hi;){tick(x,horizontal,compact_tick(x));const double next=x+step;if(!(next>x))break;x=next;}
        };
        // Tick density must not depend on the band it sizes: otherwise a
        // wider label can change tick count and make the band oscillate.
        const float tick_height=std::max(h,gather_size_.y-std::max(h,ImGui::CalcTextSize("-1e-3").x)-2*pad);
        numeric(limits.Y.Min,limits.Y.Max,tick_height,false);
        if(single)numeric(limits.X.Min,limits.X.Max,size.x,true);
        else{const int first=int(std::clamp(std::ceil(limits.X.Min),1.,double(selected.indices.size()+1)))-1,last=int(std::clamp(std::floor(limits.X.Max),0.,double(selected.indices.size())))-1;
            float width=0;for(int i=first;i<=last;++i)width=std::max(width,ImGui::CalcTextSize(std::to_string(id(record,selected.indices[std::size_t(i)])).c_str()).x);
            const double pixels_per_trace=size.x/limits.X.Size();
            const int stride=int(std::clamp(std::ceil((width+2*pad)/pixels_per_trace),1.,double(std::max(1,last-first+1))));
            for(int i=((first+stride-1)/stride)*stride;i<=last;i+=stride)tick(i+1,true,std::to_string(id(record,selected.indices[std::size_t(i)])));}
        gather_y_tick_em_=left_width/ImGui::GetFontSize();
        draw->PopClipRect();
    }
