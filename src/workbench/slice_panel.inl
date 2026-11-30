    // The plot still owns its validated index-space camera and picking. Only
    // its decoration is replaced: a fitted canvas and three metre rulers.
    void slice_panel(int slot){
        ImGui::PushID(slot);
        const int axis=slot==0?1:slot==1?2:0;
        const auto model=shown_model();
        if(!model){W::TextWrapped("Generate or load a model to inspect this slice.");ImGui::PopID();return;}
        const auto& g=model->physical.grid;
        const auto geometry=slice_geometry(g,axis);
        const int n=int(geometry.last[geometry.normal]+1);
        int position=slice_layer(slices[axis],n);
        ImGui::SetNextItemWidth(-1);
        if(W::SliderInt("##Slice",&position,0,n-1,"%d",ImGuiSliderFlags_AlwaysClamp))slices[axis]=slice_fraction(position,n);
        const bool compact_header=ImGui::GetContentRegionAvail().x<ImGui::GetFontSize()*13;
        if(compact_header)ImGui::PushFont(nullptr,ImGui::GetFontSize()*.76f);
        if(W::SmallButton(compact_header?"Fit###Wave3D.SliceFit":"Reset view###Wave3D.SliceFit"))fit_slice_view(slot);
        if(ImGui::IsItemHovered())W::SetTooltip("Fit this slice to its panel. Keeps the current slice position and wavefield.");
        if(fit_slices[slot])slice_zoom[slot]=1;
        const double spacing[]{g.dx_m,g.dy_m,g.dz_m};
        char status[96];
        std::snprintf(status,sizeof(status),compact_header?"%.0f%% %c%.0fm":"%.0f%% | %c = %.0f m",double(slice_zoom[slot])*100,'X'+geometry.normal,position*spacing[geometry.normal]);
        const float status_width=ImGui::CalcTextSize(status).x;
        const float content_right=ImGui::GetWindowPos().x+ImGui::GetWindowContentRegionMax().x;
        if(ImGui::GetItemRectMax().x+ImGui::GetStyle().ItemSpacing.x+status_width<=content_right)ImGui::SameLine();
        ImGui::PushStyleColor(ImGuiCol_Text,AppUi::palette().muted);W::TextWrapped("%s",status);ImGui::PopStyleColor();
        if(compact_header)ImGui::PopFont();

        auto& image=view(slot);
        const int shown_mode=view_display_mode();
        if(shown_mode!=1&&!preview([&]{image.material(model,axis,slices[axis],material_settings());material_limits=image.material_range(model,material_component);})){
            ImGui::PopID();return;
        }
#ifdef WAVE3D_ENABLE_CUDA
        if(engine.ready()&&shown_mode!=2)action([&]{update_image(slot);},false);
#endif
        if(shown_mode!=1&&(!engine.ready()||shown_mode==2))
            preview([&]{image.update_material_slice(model,axis,slices[axis],options(axis,false));});

        const int h=geometry.horizontal,v=geometry.vertical;
        const double xmax=geometry.last[h],ymax=geometry.last[v];
        const double lower_x=boundaries?geometry.lower[h]:0,upper_x=boundaries?geometry.upper[h]:xmax;
        const double lower_y=boundaries?geometry.lower[v]:0,upper_y=boundaries?geometry.upper[v]:ymax;
        const double span_x=upper_x-lower_x,span_y=upper_y-lower_y;
        const float ruler_font=std::max(12.f,ImGui::GetFontSize()*.76f);
        char low_label[96],high_label[96];
        std::snprintf(low_label,sizeof(low_label),"%.0f",lower_y*spacing[v]);
        std::snprintf(high_label,sizeof(high_label),"%.0f",upper_y*spacing[v]);
        const float ruler_width=std::max(ImGui::GetFont()->CalcTextSizeA(ruler_font,1e6f,0,low_label).x,
            ImGui::GetFont()->CalcTextSizeA(ruler_font,1e6f,0,high_label).x)+10;
        const float ruler_height=ruler_font+8;
        const auto available=ImGui::GetContentRegionAvail(),area_at=ImGui::GetCursorScreenPos();
        const float area_width=available.x-ruler_width,area_height=available.y-ruler_height-ImGui::GetStyle().ItemSpacing.y-2;
        if(area_width<8||area_height<8){ImGui::PopID();return;}
        const double ratio=span_x/span_y;
        const ImVec2 plot_size=double(area_width)/area_height>ratio?
            ImVec2(float(area_height*ratio),area_height):ImVec2(area_width,float(area_width/ratio));
        const ImVec2 plot_at{area_at.x+ruler_width+(area_width-plot_size.x)*.5f,area_at.y+(area_height-plot_size.y)*.5f};
        ImGui::SetCursorScreenPos(plot_at);
        // Equal axes retain the Y scale when the plot rectangle changes. A
        // narrower dock, translated toolbar or larger font can therefore crop
        // X even though the preceding rectangle was fitted. Refit a fitted
        // view on rectangle changes; a zoomed view keeps its ImPlot camera.
        auto* plot_storage=ImGui::GetStateStorage();
        const auto width_id=ImGui::GetID("##SliceFitWidth"),height_id=ImGui::GetID("##SliceFitHeight");
        const bool resized=plot_storage->GetFloat(width_id,-1)!=plot_size.x||plot_storage->GetFloat(height_id,-1)!=plot_size.y;
        const bool fitting=fit_slices[slot]||(resized&&std::abs(slice_zoom[slot]-1)<1e-5f);
        if(fitting){
            // ImPlot fits at EndPlot, which leaves one frame with the old
            // limits. Submit the complete range before setup instead. Match
            // the actual float rectangle, including screen-coordinate
            // rounding, so Equal cannot shrink either fitted dimension.
            const double pixels_x=double((plot_at.x+plot_size.x)-plot_at.x);
            const double pixels_y=double((plot_at.y+plot_size.y)-plot_at.y);
            const double units=std::max(span_x/pixels_x,span_y/pixels_y);
            const double fitted_x=units*pixels_x,fitted_y=units*pixels_y;
            const double center_x=(lower_x+upper_x)*.5,center_y=(lower_y+upper_y)*.5;
            ImPlot::SetNextAxesLimits(center_x-fitted_x*.5,center_x+fitted_x*.5,
                center_y-fitted_y*.5,center_y+fitted_y*.5,ImPlotCond_Always);
            slice_zoom[slot]=1;
        }
        ImPlot::PushStyleVar(ImPlotStyleVar_PlotPadding,ImVec2(0,0));
        ImPlot::PushStyleVar(ImPlotStyleVar_FitPadding,ImVec2(0,0));
        ImPlot::PushStyleVar(ImPlotStyleVar_PlotBorderSize,0.f);
        const auto flags=ImPlotFlags_NoLegend|ImPlotFlags_Equal|ImPlotFlags_NoFrame|ImPlotFlags_NoTitle|ImPlotFlags_NoMenus|ImPlotFlags_NoMouseText;
        if(ImPlot::BeginPlot("##SlicePlot",plot_size,flags)){
            ImPlot::SetupAxes(nullptr,nullptr,ImPlotAxisFlags_NoDecorations,ImPlotAxisFlags_NoDecorations|ImPlotAxisFlags_Invert);
            fit_slices[slot]=false;
            plot_storage->SetFloat(width_id,plot_size.x);plot_storage->SetFloat(height_id,plot_size.y);
            const double bounds_x[]{lower_x,upper_x},bounds_y[]{lower_y,upper_y};
            ImPlot::SetNextMarkerStyle(ImPlotMarker_Circle,0,{0,0,0,0},0,{0,0,0,0});
            ImPlot::PlotScatter("##DomainBounds",bounds_x,bounds_y,2);
            const auto limits=ImPlot::GetPlotLimits();
            if(testing_display&&(limits.X.Min>1e-6||limits.X.Max<xmax-1e-6||limits.Y.Min>1e-6||limits.Y.Max<ymax-1e-6)){
                const auto actual=ImPlot::GetPlotSize();char diagnostic[384];
                std::snprintf(diagnostic,sizeof(diagnostic),"Fitted equal-aspect slice cropped the physical domain: slot %d, fitting %d, resized %d, limits X [%.12g, %.12g] Y [%.12g, %.12g], domain [0, %.12g] [0, %.12g], widget %.9g x %.9g, plot %.9g x %.9g",slot,int(fitting),int(resized),limits.X.Min,limits.X.Max,limits.Y.Min,limits.Y.Max,xmax,ymax,double(plot_size.x),double(plot_size.y),double(actual.x),double(actual.y));
                throw std::runtime_error(diagnostic);
            }
            if(!fitting){
                const double zoom_x=span_x/(limits.X.Max-limits.X.Min),zoom_y=span_y/(limits.Y.Max-limits.Y.Min);
                const double magnification=std::min(zoom_x,zoom_y);
                if(std::isfinite(magnification)&&magnification>0)slice_zoom[slot]=std::abs(magnification-1)<1e-5?1:float(magnification);
            }
            if(image.wave_texture()&&(shown_mode!=1||engine.ready()))
                ImPlot::PlotImage("model + wave",ImTextureRef(ImTextureID(image.wave_texture())),{0,0},{xmax,ymax},{0,1},{1,0});
            const auto rect_at=ImPlot::GetPlotPos(),rect_size=ImPlot::GetPlotSize();
            const ImVec2 rect_end{rect_at.x+rect_size.x,rect_at.y+rect_size.y};
            auto* draw=ImPlot::GetPlotDrawList();
            ImPlot::PushPlotClipRect();
            if(grid_visible){
                const auto grid_color=AppUi::color(AppUi::palette().muted,.16f);
                for(int tick=1;tick<5;++tick){const double fraction=double(tick)/5;
                    const float px=ImPlot::PlotToPixels(xmax*fraction,0).x,py=ImPlot::PlotToPixels(0,ymax*fraction).y;
                    draw->AddLine({px,rect_at.y},{px,rect_end.y},grid_color);
                    draw->AddLine({rect_at.x,py},{rect_end.x,py},grid_color);
                }
            }
            if(boundaries){const auto tint=IM_COL32(225,160,40,int(boundary_opacity*255));
                const auto rect=[&](double x0,double y0,double x1,double y1){if(x1>x0&&y1>y0)draw->AddRectFilled(ImPlot::PlotToPixels(x0,y0),ImPlot::PlotToPixels(x1,y1),tint);};
                rect(geometry.lower[h],geometry.lower[v],0,geometry.upper[v]);rect(xmax,geometry.lower[v],geometry.upper[h],geometry.upper[v]);
                rect(0,geometry.lower[v],xmax,0);rect(0,ymax,xmax,geometry.upper[v]);
                draw->AddRect(ImPlot::PlotToPixels(0,0),ImPlot::PlotToPixels(xmax,ymax),IM_COL32(180,130,35,220));
            }
            ImPlot::PopPlotClipRect();
            // Draw the caption beneath observation markers, so it cannot hide them.
            const char* wave_names[]{"Vx","Vy","Vz","|V|","Pressure"};
            const char* property_names[]{"Vp","Vs","Density"};
            const char* name=shown_mode==2?property_names[material_component]:wave_names[component];
            const char* unit=shown_mode==2?(material_component==2?"kg/m3":"m/s"):(component==4?"Pa":"m/s");
            char caption[128];std::snprintf(caption,sizeof(caption),"%s / %s",AppUi::text(name),unit);
            const auto caption_size=ImGui::GetFont()->CalcTextSizeA(ruler_font,1e6f,0,caption);
            if(rect_size.x>caption_size.x+16&&rect_size.y>70){
                draw->AddRectFilled({rect_at.x+5,rect_at.y+5},{rect_at.x+caption_size.x+15,rect_at.y+ruler_font+13},AppUi::color(AppUi::palette().background,.9f),3);
                W::drawText(draw,ImGui::GetFont(),ruler_font,{rect_at.x+10,rect_at.y+8},AppUi::color(AppUi::palette().text),caption);
            }
            const bool active_survey=engine.ready()&&!previewing_imported_model();
            const auto& c=active_survey?engine.active:engine.draft;
            const auto source=active_survey?engine.record.source.physical_location:wave3d::PhysicalPoint3D{c.source[0],c.source[1],c.source[2]};
            const auto indices=[&](const wave3d::PhysicalPoint3D& p){return std::array<double,3>{p.x_m/g.dx_m,p.y_m/g.dy_m,p.z_m/g.dz_m};};
            const auto s=indices(source);
            if(project_markers||intersects_slice(s[geometry.normal],position)){double sx=s[h],sy=s[v];
                ImPlot::SetNextMarkerStyle(ImPlotMarker_Circle,4,{.75f,.3f,.05f,1});ImPlot::PlotScatter("source",&sx,&sy,1);}
            std::vector<double> x,y;
            if(active_survey||(c.rx>0&&c.ry>0))preview([&]{const auto points=active_survey?engine.record.positions:receiver_positions(c);
                for(const auto& p:points){const auto q=indices(p);if(project_markers||intersects_slice(q[geometry.normal],position)){x.push_back(q[h]);y.push_back(q[v]);}}});
            if(!x.empty()){ImPlot::SetNextMarkerStyle(ImPlotMarker_Down,2,{.12f,.45f,.45f,1});ImPlot::PlotScatter("receivers",x.data(),y.data(),int(x.size()));}
            if(crosshairs){const int xaxis=h==0?2:1,yaxis=v==1?1:0;
                const double cx=slice_layer(slices[xaxis],int(xmax+1)),cy=slice_layer(slices[yaxis],int(ymax+1));
                ImPlot::SetNextLineStyle({.15f,.5f,.5f,.65f});ImPlot::PlotInfLines("##LinkedX",&cx,1);
                ImPlot::SetNextLineStyle({.15f,.5f,.5f,.65f});ImPlot::PlotInfLines("##LinkedY",&cy,1,ImPlotInfLinesFlags_Horizontal);
            }
            if(ImPlot::IsPlotHovered()){
                const auto mouse=ImPlot::GetPlotMousePos();
                if(mouse.x>=0&&mouse.x<=xmax&&mouse.y>=0&&mouse.y<=ymax){
                    std::array<int,3> p{};p[geometry.normal]=position;
                    p[h]=std::clamp(int(std::lround(mouse.x)),0,int(xmax));p[v]=std::clamp(int(std::lround(mouse.y)),0,int(ymax));
                    const auto i=g.physical_linear_index(p[0],p[1],p[2]);
                    hover_valid=true;hover_index=p;hover_position={p[0]*spacing[0],p[1]*spacing[1],p[2]*spacing[2]};
                    hover_properties={model->physical.vp_m_s[i],model->physical.vs_m_s[i],model->physical.density_kg_m3[i]};
                    W::SetTooltip("Index %d / %d / %d\nVp %.3f m/s | Vs %.3f m/s\nDensity %.3f kg/m3",p[0],p[1],p[2],hover_properties[0],hover_properties[1],hover_properties[2]);
                    if(ImGui::IsMouseClicked(ImGuiMouseButton_Left)){const int dims[]{int(g.nx),int(g.ny),int(g.nz)};
                        for(int a=0;a<3;++a)if(a!=geometry.normal)slices[a==0?2:a==1?1:0]=slice_fraction(p[a],dims[a]);}
                }else if(boundaries)W::SetTooltip("External CPML region; halo is excluded. The wavefield image covers the physical domain.");
            }
            std::array<ImPlotPoint,3> ruler_points;
            for(int tick=0;tick<3;++tick){const float fraction=float(tick)*.5f;
                ruler_points[tick]=fitting?ImPlotPoint(lower_x+fraction*span_x,lower_y+fraction*span_y):
                    ImPlot::PixelsToPlot(rect_at.x+fraction*rect_size.x,rect_at.y+fraction*rect_size.y);}
            ImPlot::EndPlot();
            // EndPlot restores the panel clip rect; metre labels may now sit
            // outside the image without expanding the index-space fit range.
            draw=ImGui::GetWindowDrawList();const auto label_color=AppUi::color(AppUi::palette().muted);
            draw->AddRect(rect_at,rect_end,AppUi::color(AppUi::palette().accent,.7f));
            for(int tick=0;tick<3;++tick){const float fraction=float(tick)*.5f;char horizontal[96],vertical[96];
                std::snprintf(horizontal,sizeof(horizontal),"%.0f m",ruler_points[tick].x*spacing[h]);
                std::snprintf(vertical,sizeof(vertical),"%.0f",ruler_points[tick].y*spacing[v]);
                const auto horizontal_size=ImGui::GetFont()->CalcTextSizeA(ruler_font,1e6f,0,horizontal);
                const auto vertical_size=ImGui::GetFont()->CalcTextSizeA(ruler_font,1e6f,0,vertical);
                const float tx=rect_at.x+fraction*rect_size.x,ty=rect_at.y+fraction*rect_size.y;
                draw->AddLine({tx,rect_end.y},{tx,rect_end.y+3},label_color);
                if((tick!=1||rect_size.x>=horizontal_size.x*3+16)&&(tick!=2||rect_size.x>=horizontal_size.x*2+8))
                    W::drawText(draw,ImGui::GetFont(),ruler_font,{std::max(rect_at.x,std::min(tx-horizontal_size.x*.5f,rect_end.x-horizontal_size.x)),rect_end.y+4},label_color,horizontal);
                draw->AddLine({rect_at.x-3,ty},{rect_at.x,ty},label_color);
                W::drawText(draw,ImGui::GetFont(),ruler_font,{rect_at.x-7-vertical_size.x,std::max(rect_at.y,std::min(ty-ruler_font*.5f,rect_end.y-ruler_font))},label_color,vertical);
            }
            ImGui::SetCursorScreenPos({area_at.x,rect_end.y+ruler_height});ImGui::Dummy({1,1});
        }
        ImPlot::PopStyleVar(3);ImGui::PopID();
    }
