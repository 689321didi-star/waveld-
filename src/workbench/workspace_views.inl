    WorkspaceViews workspace_views;
    struct WorkspaceCanvas {ViewRect area,plot;ImDrawList* draw=nullptr;bool hovered=false,ready=false;std::optional<SliceTransform> slice;};
    std::array<WorkspaceCanvas,4> workspace_canvases;
    std::weak_ptr<Model> workspace_seen_model,workspace_bound_model,workspace_bound_active;
    std::shared_ptr<Model> workspace_frame_model;
    std::array<wave3d::ViewOptions,4> workspace_settings;
    std::array<GLuint,4> workspace_textures{};
    std::array<double,2> workspace_origin{};
    std::vector<WorkspaceMarker> workspace_markers;
    Config workspace_marker_config;
    std::vector<ShotPointDraft> workspace_marker_sequence;
    bool workspace_marker_cached=false,workspace_marker_active=false,workspace_frame_wave=false,workspace_had_model=false;
    std::uint64_t workspace_frame_revision=0;
    std::size_t workspace_frame_step=0;
    std::optional<wave3d::ForwardStepMetadata> workspace_frame_timing;
    std::string workspace_error;
    bool workspace_wave_compatible()const{
        return engine.model&&engine.ready()&&(engine.model==engine.active_model||
            (workspace_bound_model.lock()==engine.model&&workspace_bound_active.lock()==engine.active_model));
    }
    void bind_workspace_model(const std::shared_ptr<Model>& selected){
        if(workspace_bound_active.lock()!=selected||workspace_bound_model.lock()!=engine.model)workspace_bound_model=selected;
        workspace_bound_active=engine.active_model;
    }
    void sync_workspace_model(){
        // A weak owner may already have expired when the final loaded model is
        // cleared. Keep presence separately so that transition still releases GL.
        if(workspace_seen_model.lock()==engine.model&&workspace_had_model==bool(engine.model))return;
        workspace_had_model=bool(engine.model);
        workspace_seen_model=engine.model;workspace_marker_cached=false;workspace_markers.clear();workspace_error.clear();workspace_textures.fill(0);
        workspace_frame_model=engine.model;workspace_frame_wave=false;workspace_frame_revision=0;workspace_frame_step=0;
        for(auto& image:views)image.reset();statistics_valid[0]=statistics_valid[1]=false;
        material_range_model.reset();model_ranges_valid.fill(false);workspace_frame_timing.reset();
        if(!engine.model)return;
        const auto& g=engine.model->physical.grid;wave3d::require_valid_grid_geometry(g);
        const auto max=wave3d::physical_domain_max(g);const double extent[]{max.x_m,max.y_m,max.z_m};bool legal=workspace_views.observation_ready;
        for(int a=0;a<3;++a)legal&=std::isfinite(workspace_views.observation[a])&&workspace_views.observation[a]>=0&&workspace_views.observation[a]<=extent[a];
        if(!legal){const int count[]{int(g.nx),int(g.ny),int(g.nz)};std::array<double,3> point{};const double spacing[]{g.dx_m,g.dy_m,g.dz_m};
            for(int a=0;a<3;++a){const int axis=a==0?2:a==1?1:0;const float f=std::isfinite(slices[axis])&&slices[axis]>=0&&slices[axis]<=1?slices[axis]:.5f;point[a]=slice_layer(f,count[a])*spacing[a];}workspace_views.set_observation(g,point);}
        else workspace_views.set_observation(g,workspace_views.observation);
    }
    void set_workspace_observation(const std::array<double,3>& point){if(engine.model)workspace_views.set_observation(engine.model->physical.grid,point);}
    void workspace_position_slider(WorkspaceView id,float width){
        const int normal=id==WorkspaceView::XY?2:id==WorkspaceView::XZ?1:0;
        const char* labels[]{"X","Y","Z"};
        ImGui::TextUnformatted(labels[normal]);ImGui::SameLine(0,wave3d::ui::Appearance::px(4));
        ImGui::SetNextItemWidth(std::max(1.f,width-ImGui::CalcTextSize(labels[normal]).x-wave3d::ui::Appearance::px(4)));
        const double origin=normal<2?workspace_origin[normal]:0;
        double value=workspace_views.observation[normal]+origin,lo=origin,hi=origin;
        if(engine.model){const auto& g=engine.model->physical.grid;const std::size_t count[]{g.nx,g.ny,g.nz};const double spacing[]{g.dx_m,g.dy_m,g.dz_m};hi+=(count[normal]-1)*spacing[normal];}
        else value=0;
        ImGui::BeginDisabled(!engine.model);
        if(ImGui::SliderScalar("##SlicePosition",ImGuiDataType_Double,&value,&lo,&hi,"%.6g",ImGuiSliderFlags_AlwaysClamp)){
            auto point=workspace_views.observation;point[normal]=value-origin;set_workspace_observation(point);
        }
        ImGui::EndDisabled();
    }
    void workspace_canvas_input(WorkspaceView id){
        auto& canvas=workspace_canvases[int(id)];canvas={};canvas.area={ImGui::GetCursorScreenPos(),ImGui::GetContentRegionAvail()};canvas.area.size.x=std::max(1.f,canvas.area.size.x-1);canvas.area.size.y=std::max(1.f,canvas.area.size.y-1);canvas.draw=ImGui::GetWindowDrawList();canvas.plot=canvas.area;
        if(id!=WorkspaceView::Volume&&engine.model&&workspace_views.render.enabled(id)){
            ImGui::PushFont(wave3d::ui::Fonts::numbers,wave3d::ui::Appearance::metrics.chrome_font);
            const auto& g=engine.model->physical.grid;const auto geometry=slice_geometry(g,int(id)-1);const double extent[]{(g.nx-1)*double(g.dx_m),(g.ny-1)*double(g.dy_m),(g.nz-1)*double(g.dz_m)};
            const int v=geometry.vertical;const double origin=v<2?workspace_origin[v]:0;const auto label=ruler_label(std::max(std::abs(origin),std::abs(origin+extent[v])),ruler_step(extent[v],3));
            const float left=ImGui::CalcTextSize(label.c_str()).x+wave3d::ui::Appearance::px(10),bottom=ImGui::GetTextLineHeight()+wave3d::ui::Appearance::px(8);
            canvas.plot.min.x+=left;canvas.plot.size.x-=left+2;canvas.plot.size.y-=bottom;ImGui::PopFont();
            if(canvas.plot.size.x>8&&canvas.plot.size.y>8)canvas.slice.emplace(g,int(id)-1,canvas.plot,workspace_views.slices[int(id)-1]);
        }
        if(canvas.area.size.x<2||canvas.area.size.y<2)return;
        ImGui::InvisibleButton("Image",canvas.area.size,ImGuiButtonFlags_MouseButtonLeft|ImGuiButtonFlags_MouseButtonRight|ImGuiButtonFlags_MouseButtonMiddle);
        canvas.hovered=ImGui::IsItemHovered();const bool held=ImGui::IsItemActive();const auto& io=ImGui::GetIO();
        if(canvas.hovered&&ImGui::IsMouseClicked(0))workspace_views.activate(id);
        const bool swapping=canvas.hovered&&!io.KeyShift&&ImGui::IsMouseDoubleClicked(0)&&workspace_views.order[0]!=id;
        if(swapping)workspace_views.exchange(id);
        if(!workspace_views.render.enabled(id)||!engine.model||!canvas.plot.contains(io.MousePos)||(!canvas.hovered&&!held)||swapping||
            !ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem))return;
        if(id==WorkspaceView::Volume){auto& camera=workspace_views.camera;
            if(canvas.hovered&&io.MouseWheel)camera.distance=std::clamp(camera.distance*std::exp(-io.MouseWheel*.15),1.,8.);
            if(held&&!io.KeyShift&&ImGui::IsMouseDragging(0)){camera.yaw-=io.MouseDelta.x*.008;camera.pitch=std::clamp(camera.pitch+io.MouseDelta.y*.008,-1.45,1.45);}
            if(held&&ImGui::IsMouseDragging(1))camera.distance=std::clamp(camera.distance*std::exp(io.MouseDelta.y*.01),1.,8.);
            if(held&&ImGui::IsMouseDragging(2)){camera.pan_x-=io.MouseDelta.x*.002;camera.pan_y+=io.MouseDelta.y*.002;}
        }else if(canvas.slice){const auto t=*canvas.slice;auto& camera=workspace_views.slices[int(id)-1];
            if(canvas.hovered&&io.MouseWheel)t.zoom_at(camera,io.MouseWheel,io.MousePos);
            if(held&&ImGui::IsMouseDragging(2)){camera.pan[0]-=io.MouseDelta.x*t.metres_per_pixel;camera.pan[1]-=(t.down?1:-1)*io.MouseDelta.y*t.metres_per_pixel;}
            if(canvas.hovered&&io.KeyShift&&ImGui::IsMouseClicked(0)){const auto point=t.physical(io.MousePos);if(t.in_model(point)){auto p=workspace_views.observation;p[t.axes.horizontal]=point[0];p[t.axes.vertical]=point[1];set_workspace_observation(p);}}
            canvas.slice.emplace(engine.model->physical.grid,int(id)-1,canvas.plot,camera);
        }
    }
    wave3d::ViewOptions workspace_options(WorkspaceView id,const std::array<float,2>& range,bool wave){
        wave3d::ViewOptions o;const auto& g=engine.model->physical.grid;const auto index=observation_indices(g,workspace_views.observation);
        o.axis=id==WorkspaceView::Volume?1:int(id)-1;const int normal=o.axis==0?2:o.axis==1?1:0;const int count[]{int(g.nx),int(g.ny),int(g.nz)};
        o.fraction=slice_fraction(index[normal],count[normal]);o.component=component;o.gain=gain;o.range=manual_range;o.opacity=opacity;o.threshold=threshold;o.automatic=automatic;o.held_scale=hold?peak:0;o.gamma=gamma;
        o.volume=id==WorkspaceView::Volume;o.perspective=o.volume;o.physical_aspect=true;const auto& camera=workspace_views.camera;o.yaw=float(camera.yaw);o.pitch=float(camera.pitch);o.camera_distance=float(camera.distance);o.pan_x=float(camera.pan_x);o.pan_y=float(camera.pan_y);
        const auto& area=workspace_canvases[int(id)].plot;o.viewport_aspect=area.size.x/std::max(1.f,area.size.y);o.zoom=zoom;
        o.volume_gain=volume_gain;o.volume_opacity=volume_opacity;o.volume_threshold=volume_threshold;o.ray_samples=ray_samples;o.volume_sampling=volume_sampling;o.volume_sharpness=volume_sharpness;o.size_consistent_opacity=volume_size_opacity;
        o.composition=wave?display_mode:2;o.material_enabled=o.composition!=1;o.material_palette=material_options.palette;o.material_min=material_options.automatic_range?range[0]:material_options.min;o.material_max=material_options.automatic_range?range[1]:material_options.max;o.material_brightness=o.volume||o.composition==2?1:material_options.brightness;o.model_opacity=model_opacity;
        o.show_boundaries=o.volume&&boundaries;o.boundary_opacity=boundary_opacity;o.common_velocity_scale=true;o.unipolar_magnitude=true;o.density_transfer=true;
        const auto& colors=Seismic::wavePalette(palette);for(int i=0;i<5;++i)for(int j=0;j<3;++j)o.palette[i*3+j]=colors[i][j];return o;
    }
    void update_workspace_markers(){
        const bool active=workspace_wave_compatible()&&(engine.steps_done||!engine.pending);const auto& c=active?engine.active:engine.draft;
        const auto same_geometry=[](const Config& a,const Config& b){return std::tie(a.rx,a.ry,a.receiver_origin[0],a.receiver_origin[1],a.receiver_origin[2],a.receiver_spacing[0],a.receiver_spacing[1],a.source[0],a.source[1],a.source[2],a.shots,a.shot_rows,a.shot_dx,a.shot_dy)==std::tie(b.rx,b.ry,b.receiver_origin[0],b.receiver_origin[1],b.receiver_origin[2],b.receiver_spacing[0],b.receiver_spacing[1],b.source[0],b.source[1],b.source[2],b.shots,b.shot_rows,b.shot_dx,b.shot_dy)&&a.receiver_line_end==b.receiver_line_end;};
        const auto& sequence=source_page().sequence;const bool same_sequence=workspace_marker_sequence.size()==sequence.points.size()&&std::equal(sequence.points.begin(),sequence.points.end(),workspace_marker_sequence.begin(),[](const auto& a,const auto& b){return a.id==b.id&&a.position==b.position&&a.enabled==b.enabled;});
        if(workspace_marker_cached&&workspace_marker_active==active&&same_geometry(workspace_marker_config,c)&&same_sequence&&(!active||workspace_marker_revision==engine.revision)&&workspace_marker_multiple==sequence.multiple)return;
        workspace_marker_cached=true;workspace_marker_active=active;workspace_marker_config=c;workspace_marker_sequence=sequence.points;workspace_marker_multiple=sequence.multiple;workspace_marker_revision=engine.revision;workspace_markers.clear();
        const auto& g=engine.model->physical.grid;const auto add=[&](wave3d::PhysicalPoint3D p,bool source,std::int64_t id){try{wave3d::require_point_in_physical_domain(g,p);workspace_markers.push_back({p,source,id});}catch(...){}};
        if(active){const auto p=engine.record.source.physical_location;add(p,true,engine.record.shot_id);for(std::size_t i=0;i<engine.record.positions.size();++i)add(engine.record.positions[i],false,engine.record.trace_ids.empty()?std::int64_t(i+1):engine.record.trace_ids[i]);}
        else{if(sequence.multiple){for(const auto& p:sequence.points)if(p.enabled)add({p.position[0],p.position[1],p.position[2]},true,std::int64_t(p.id));}else add({c.source[0],c.source[1],c.source[2]},true,1);
            try{const auto points=receiver_positions(c);for(std::size_t i=0;i<points.size();++i)add(points[i],false,std::int64_t(i+1));}catch(...){}}
    }
    std::uint64_t workspace_marker_revision=0;
    bool workspace_marker_multiple=false;
    std::array<float,2> workspace_material_range(){
        const auto model=engine.model;
        if(material_range_model.lock()!=model){material_range_model=model;model_ranges_valid.fill(false);}
        if(material_component<0||material_component>2)throw std::invalid_argument("Invalid material component");
        if(!model_ranges_valid[material_component]){
            const auto& p=material_component==0?model->physical.vp_m_s:material_component==1?model->physical.vs_m_s:model->physical.density_kg_m3;
            if(p.empty())throw std::invalid_argument("Material model is empty");float lo=p.front(),hi=lo;
            for(float v:p){if(!std::isfinite(v))throw std::invalid_argument("Material model contains non-finite properties");lo=std::min(lo,v);hi=std::max(hi,v);}
            model_ranges[material_component]={lo,hi};model_ranges_valid[material_component]=true;
        }
        auto range=model_ranges[material_component];if(range[1]<=range[0])range[1]=range[0]+std::max(1.f,std::abs(range[0])*1e-5f);
        material_limits=range;return range;
    }
    void prepare_workspace_images(){
        workspace_textures.fill(0);workspace_frame_model=engine.model;workspace_frame_wave=false;workspace_frame_revision=0;workspace_frame_step=0;workspace_frame_timing.reset();
        bool any=false;for(int i=0;i<4;++i){auto& canvas=workspace_canvases[i];canvas.ready=workspace_views.render.enabled(WorkspaceView(i))&&canvas.draw&&canvas.plot.size.x>8&&canvas.plot.size.y>8;any|=canvas.ready;}
        if(!engine.model||!any)return;
#ifdef WAVE3D_ENABLE_CUDA
        if(engine.error&&!finite_failure.empty()){for(auto& canvas:workspace_canvases)canvas.ready=false;return;}
#endif
        workspace_frame_wave=workspace_wave_compatible()&&engine.steps_done>0;workspace_frame_revision=workspace_frame_wave?engine.revision:0;workspace_frame_step=workspace_frame_wave?engine.steps_done:0;
#ifdef WAVE3D_ENABLE_CUDA
        if(workspace_frame_wave)workspace_frame_timing=engine.solver()->last_completed_step();
#endif
        update_workspace_markers();
        wave3d::graphics::ScalarTarget::FrameScope frame_scope;
        const auto range=workspace_material_range();
        for(int i=0;i<4;++i){const auto id=WorkspaceView(i);auto& canvas=workspace_canvases[i];
            if(!canvas.ready)continue;auto& image=view(workspace_view_slot(id));workspace_settings[i]=workspace_options(id,range,workspace_frame_wave);auto& o=workspace_settings[i];
            if(id==WorkspaceView::Volume){const auto pixels=wave3d::graphics::volume_output_size(canvas.plot.size.x,canvas.plot.size.y,ImGui::GetIO().DisplayFramebufferScale.x,ImGui::GetIO().DisplayFramebufferScale.y);image.set_volume_output(pixels.width,pixels.height);}
            if(o.material_enabled){if(id==WorkspaceView::Volume){
#ifdef WAVE3D_ENABLE_CUDA
                image.prepare_volume_material(engine.model,material_component,boundaries,workspace_frame_wave?&engine.solver()->grid():nullptr);
#endif
            }else{auto material=material_settings();material.component=material_component;material.automatic_range=false;material.min=range[0];material.max=range[1]>range[0]?range[1]:range[0]+std::max(1.f,std::abs(range[0])*1e-5f);image.material(engine.model,o.axis,o.fraction,material);}}
        }
#ifdef WAVE3D_ENABLE_CUDA
        if(workspace_frame_wave){
            if(statistics_revision!=engine.revision){statistics_revision=engine.revision;statistics_step=SIZE_MAX;unit_peaks[0]=unit_peaks[1]=0;}
            if(statistics_step!=engine.steps_done){statistics_step=engine.steps_done;statistics_valid[0]=statistics_valid[1]=false;}
            std::array<wave3d::ScalarExtractionRequest,4> requests{};std::array<int,4> ids{};std::size_t count=0;bool extract=false;const int unit=component==4;
            for(int i=0;i<4;++i)if(workspace_canvases[i].ready){ids[count]=i;requests[count]=view(workspace_view_slot(WorkspaceView(i))).prepare_scalar_batch(engine,workspace_settings[i]);extract|=requests[count].extract;++count;}
            const bool measure=display_mode!=2&&!statistics_valid[unit];if(count&&(extract||measure)){const auto measured=wave3d::CudaInterop::write_scalar_batch(engine.solver()->device_wavefield_view(),requests.data(),count,unit?4:3,measure);
                if(measure){statistics[unit]=measured;statistics_valid[unit]=true;++statistics_scans;}for(std::size_t j=0;j<count;++j)view(workspace_view_slot(WorkspaceView(ids[j]))).commit_scalar_batch(engine,workspace_settings[ids[j]],requests[j].extract);}
            unit_peaks[unit]=std::max(unit_peaks[unit],statistics[unit]);peak=hold?unit_peaks[unit]:statistics[unit];
            for(std::size_t j=0;j<count;++j){const int i=ids[j];auto& o=workspace_settings[i];o.reference_max=statistics[unit];o.held_scale=hold?peak:0;auto& image=view(workspace_view_slot(WorkspaceView(i)));image.draw_scalar_batch(engine,o,statistics[unit]);workspace_textures[i]=image.wave_texture();rendered_steps[workspace_view_slot(WorkspaceView(i))]=engine.steps_done;rendered_revisions[workspace_view_slot(WorkspaceView(i))]=engine.revision;}
        }else
#endif
        for(int i=0;i<4;++i)if(workspace_canvases[i].ready){auto& image=view(workspace_view_slot(WorkspaceView(i)));auto o=workspace_settings[i];o.composition=2;if(i==0)image.render_model_volume(engine.model,material_component,o);
            else image.update_material_slice(engine.model,int(i)-1,o.fraction,o);workspace_textures[i]=image.wave_texture();}
    }
    void present_workspace_views(){
        const auto model=workspace_frame_model;std::optional<std::array<int,3>> hover;int hover_id=0;
        for(int i=0;i<4;++i){const auto id=WorkspaceView(i);auto& canvas=workspace_canvases[i];if(!canvas.draw)continue;auto* draw=canvas.draw;draw->PushClipRect(canvas.area.min,canvas.area.max(),true);
            if(!workspace_views.render.enabled(id)){
                const auto text=u8"渲染已关闭";const auto size=ImGui::CalcTextSize(text);
                draw->AddText({canvas.area.min.x+(canvas.area.size.x-size.x)*.5f,canvas.area.min.y+(canvas.area.size.y-size.y)*.5f},ImGui::GetColorU32(ImGuiCol_TextDisabled),text);
            }else if(!model){if(workspace_views.order[0]==id){const auto text=u8"请先导入模型";const auto size=ImGui::CalcTextSize(text);draw->AddText({canvas.area.min.x+(canvas.area.size.x-size.x)*.5f,canvas.area.min.y+(canvas.area.size.y-size.y)*.5f},ImGui::GetColorU32(ImGuiCol_TextDisabled),text);}}
            else if(canvas.ready){const auto& g=model->physical.grid;const double spacing[]{g.dx_m,g.dy_m,g.dz_m};const auto index=observation_indices(g,workspace_views.observation);
                draw->PushClipRect(canvas.plot.min,canvas.plot.max(),true);
                if(i==0){
                    if(workspace_textures[i])draw->AddImage(ImTextureRef(ImTextureID(workspace_textures[i])),canvas.plot.min,canvas.plot.max(),{0,1},{1,0});
                    const auto* display_grid=&g;
#ifdef WAVE3D_ENABLE_CUDA
                    if(workspace_frame_wave)display_grid=&engine.solver()->grid();
#endif
                    const VolumeTransform transform(*display_grid,boundaries,workspace_views.camera,canvas.plot);
                    const auto project=[&](const std::array<double,3>& point){return transform.project(point);};
                    if(canvas.hovered)if(const auto point=transform.surface_point(ImGui::GetIO().MousePos)){hover=observation_indices(g,*point);hover_id=i;}
                    if(workspace_views.show_reference){const auto color=ImGui::GetColorU32(ImGuiCol_TextDisabled);const double upper[]{(g.nx-1)*double(g.dx_m),(g.ny-1)*double(g.dy_m),(g.nz-1)*double(g.dz_m)};
                        // Physical box and the three shared observation planes use the
                        // same camera/physical aspect as the GLSL volume.
                        for(int axis=0;axis<3;++axis)for(int a=0;a<2;++a)for(int b=0;b<2;++b){std::array<double,3> p{},q{};q[axis]=upper[axis];p[(axis+1)%3]=q[(axis+1)%3]=a*upper[(axis+1)%3];p[(axis+2)%3]=q[(axis+2)%3]=b*upper[(axis+2)%3];const auto x=project(p),y=project(q);if(x&&y)draw->AddLine(*x,*y,ImGui::GetColorU32(ImGuiCol_Border));}
                        for(int normal=0;normal<3;++normal){const int h=(normal+1)%3,v=(normal+2)%3;std::array<std::array<double,3>,4> corners{};for(int k=0;k<4;++k){corners[k][normal]=workspace_views.observation[normal];corners[k][h]=(k==1||k==2)?upper[h]:0;corners[k][v]=k>=2?upper[v]:0;}for(int k=0;k<4;++k){const auto a=project(corners[k]),b=project(corners[(k+1)%4]);if(a&&b)draw->AddLine(*a,*b,color);}}}
                    if(workspace_views.show_markers)for(const auto& marker:workspace_markers)if(auto p=project({marker.point.x_m,marker.point.y_m,marker.point.z_m}))draw_workspace_marker(draw,*p,marker.source,false,workspace_views.selected_marker==std::optional<std::pair<bool,std::int64_t>>{{marker.source,marker.id}});
                    draw_workspace_orientation(draw,canvas.plot,workspace_views.camera);
                }else if(canvas.slice){const auto& t=*canvas.slice;draw_slice_texture(draw,t,workspace_textures[i]);
                    if(grid_visible){const auto color=IM_COL32(120,120,120,32);for(int k=1;k<5;++k){const auto x=t.screen(t.extent[t.axes.horizontal]*k/5,0),y=t.screen(0,t.extent[t.axes.vertical]*k/5);draw->AddLine({x.x,t.rect.min.y},{x.x,t.rect.max().y},color);draw->AddLine({t.rect.min.x,y.y},{t.rect.max().x,y.y},color);}}
                    if(crosshairs){const auto point=t.screen(workspace_views.observation[t.axes.horizontal],workspace_views.observation[t.axes.vertical]);const auto color=ImGui::GetColorU32(ImGuiCol_TextDisabled);draw->AddLine({point.x,t.rect.min.y},{point.x,t.rect.max().y},color);draw->AddLine({t.rect.min.x,point.y},{t.rect.max().x,point.y},color);}
                    if(workspace_views.show_markers)for(const auto& marker:workspace_markers){const double p[]{marker.point.x_m,marker.point.y_m,marker.point.z_m};const bool projected=!intersects_slice(p[t.axes.normal]/spacing[t.axes.normal],index[t.axes.normal]);if(projected&&!project_markers)continue;const auto marker_pixel=t.screen(p[t.axes.horizontal],p[t.axes.vertical]);draw_workspace_marker(draw,marker_pixel,marker.source,projected,workspace_views.selected_marker==std::optional<std::pair<bool,std::int64_t>>{{marker.source,marker.id}});}
                    if(canvas.hovered&&t.rect.contains(ImGui::GetIO().MousePos)){const auto point=t.physical(ImGui::GetIO().MousePos);if(t.in_model(point)){auto position=workspace_views.observation;position[t.axes.horizontal]=point[0];position[t.axes.vertical]=point[1];hover=observation_indices(g,position);hover_id=i;}}
                }
                draw->PopClipRect();if(i>0&&canvas.slice){ImGui::PushFont(wave3d::ui::Fonts::numbers,wave3d::ui::Appearance::metrics.chrome_font);draw_slice_rulers(draw,*canvas.slice,workspace_origin);ImGui::PopFont();}
            }
            draw->PopClipRect();const auto region=workspace_views.regions[i];draw->AddRect(region.min,region.max(),ImGui::GetColorU32(workspace_views.active==id?ImGuiCol_ButtonActive:ImGuiCol_Border),0,0,1);
        }
        if(hover&&model){
            const auto& g=model->physical.grid;const auto p=*hover;std::vector<std::string> lines;char line[256];
            std::snprintf(line,sizeof(line),"[%.6g;%.6g;%.6g]",p[0]*double(g.dx_m)+workspace_origin[0],p[1]*double(g.dy_m)+workspace_origin[1],p[2]*double(g.dz_m));lines.emplace_back(line);
            const auto n=g.physical_cell_count(),offset=g.physical_linear_index(p[0],p[1],p[2]);
            const auto property=[&](const std::vector<float>& values){
                if(values.size()!=n||!std::isfinite(values[offset]))return std::string("-");
                char text[48];std::snprintf(text,sizeof(text),"%.6g",double(values[offset]));return std::string(text);
            };
            lines.emplace_back("["+property(model->physical.vp_m_s)+","+property(model->physical.vs_m_s)+","+property(model->physical.density_kg_m3)+"]");
            const auto& canvas=workspace_canvases[hover_id];draw_workspace_query(canvas.draw,canvas.plot,lines,ImGui::GetIO().MousePos);
        }
    }
    void draw_workspace_views(){
        workspace_canvases={};workspace_frame_model=engine.model;
        try{sync_workspace_model();const auto& c=workspace_wave_compatible()&&(engine.steps_done||!engine.pending)?engine.active:engine.draft;workspace_origin={c.world_origin[0],c.world_origin[1]};
            workspace_canvases={};workspace_views.draw([this](WorkspaceView id){workspace_canvas_input(id);},[this](WorkspaceView id,float width){workspace_position_slider(id,width);});prepare_workspace_images();workspace_error.clear();present_workspace_views();
        }catch(const std::exception& e){workspace_textures.fill(0);workspace_error=e.what();present_workspace_views();}
    }
