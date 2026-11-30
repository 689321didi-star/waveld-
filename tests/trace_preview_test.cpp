#include "workbench/trace_preview.hpp"
#include <cstring>
#include <iostream>

using namespace workbench;
namespace {
void check(bool ok,const char* text){if(!ok)throw std::runtime_error(text);}
template<class F>void rejects(F action){bool threw=false;try{action();}catch(const std::exception&){threw=true;}check(threw,"Invalid trace preview input was accepted");}
bool same(const std::vector<float>& a,const std::vector<float>& b){return a.size()==b.size()&&std::memcmp(a.data(),b.data(),a.size()*sizeof(float))==0;}
Record record(std::size_t receivers,std::size_t samples){Record r;r.dt=.001;r.first_time=.001;r.samples=samples;
    for(std::size_t i=0;i<receivers;++i)r.positions.push_back({double(i)+.25,5.5,1.25});
    for(auto& component:r.values)component.assign(receivers*samples,0);return r;}
void selection(){auto r=record(5,4);r.positions={{20.25,5.5,1.25},{10.5,5.5,1.25},{10.5,6.75,1.25},{10.5,5.5,2.5},{10.5,std::nextafter(5.5,6.0),1.25}};
    check(select_traces(r).indices==std::vector<std::size_t>({0,1,2,3,4}),"All traces changed order or omitted receivers");
    TraceSelectionRequest request;request.mode=TraceSelectionMode::XRow;const auto x=select_traces(r,request);
    check(x.indices==std::vector<std::size_t>({1,0})&&x.row_count==4&&x.fixed_coordinate==5.5&&x.depth==1.25,"X row lost fractional coordinates or mixed depths");
    request.mode=TraceSelectionMode::YColumn;const auto y=select_traces(r,request);
    check(y.indices==std::vector<std::size_t>({1,4,2})&&y.row_count==3,"Y column rounded near coordinates or changed stable IDs");
    request.mode=TraceSelectionMode::Range;request.first=1;request.count=3;
    check(select_traces(r,request).indices==std::vector<std::size_t>({1,2,3}),"Local range changed original receiver IDs");
    request.count=0;check(select_traces(r,request).indices.empty(),"Empty range selected a receiver");
    request.mode=TraceSelectionMode::Single;request.receiver=99;check(select_traces(r,request).indices==std::vector<std::size_t>({4}),"Single trace clamping");
    auto anchored=record(4,4);anchored.positions={{30,.18,1},{20,.09,1},{10,0,1},{40,.05,1.09}};
    TraceSelectionRequest tolerance;tolerance.mode=TraceSelectionMode::XRow;
    const auto exact=select_traces(anchored,tolerance);tolerance.tolerance_m=.1;const auto grouped=select_traces(anchored,tolerance);
    check(grouped.row_count==2&&grouped.indices==std::vector<std::size_t>({2,1,3})&&grouped.key!=exact.key,
        "Metre grouping chained neighbours, ignored depth or omitted tolerance from key");
    check(anchored.positions[0].y_m==.18&&anchored.positions[1].y_m==.09&&anchored.positions[3].z_m==1.09,"Grouping moved original coordinates");
    anchored.coordinates_in_metres=false;rejects([&]{(void)select_traces(anchored,tolerance);});
    tolerance.tolerance_m=0;check(select_traces(anchored,tolerance).row_count==4,"Exact grouping incorrectly assumed metre units");
    tolerance.tolerance_m=-1;rejects([&]{(void)select_traces(anchored,tolerance);});
    request.mode=static_cast<TraceSelectionMode>(99);rejects([&]{(void)select_traces(r,request);});
    r.positions[0].x_m=std::numeric_limits<double>::quiet_NaN();rejects([&]{(void)select_traces(r);});
    check(select_traces(Record{}).indices.empty(),"Empty receiver selection");
}
void extrema_and_clock(){auto r=record(2,5000);r.values[0][0]=.25f;r.values[0][4999]=-.125f;r.values[0][3123]=8;r.values[0][3124]=-7;
    r.values[0][5000+2500]=4;const auto original=r.values;TracePreviewCache cache;
    TracePreviewSettings settings;settings.max_points=64;const auto selected=select_traces(r);
    auto series=cache.get(r,1,0,0,settings,selected.key);
    check(series->values.size()<=64&&series->raw_peak==8&&series->peak==8&&series->trace_id==1,"Bounded extrema preview metadata");
    check(series->values.front()==.25&&series->values.back()==-.125&&series->times.front()==.001&&series->times.back()==.001+4999*.001,"Preview changed first/last sample clock");
    bool positive=false,negative=false;for(std::size_t i=0;i<series->values.size();++i){
        if(series->values[i]==8)positive=series->times[i]==.001+3123*.001;
        if(series->values[i]==-7)negative=series->times[i]==.001+3124*.001;
        if(i)check(series->times[i]>series->times[i-1],"Extrema times became unordered or duplicated");}
    check(positive&&negative,"Narrow signed pulses disappeared during preview reduction");
    const auto again=cache.get(r,1,0,0,settings,selected.key);check(again.get()==series.get()&&cache.hits()==1&&cache.misses()==1,"Frozen preview repeated processing");
    r.trace_ids={-42,0};check(cache.get(r,1,0,0,settings)->trace_id==-42&&cache.get(r,1,1,0,settings)->trace_id==0,"Imported signed/zero trace IDs were replaced");
    const auto generation=cache.get(r,2,0,0,settings);check(generation.get()!=series.get(),"Record generation was omitted from cache key");
    r.first_time=-.25;const auto delayed=cache.get(r,2,0,0,settings);check(delayed->times.front()==-.25,"Changed trace time origin reused stale preview");
    r.dt=.002;const auto interval=cache.get(r,2,0,0,settings);check(interval->times.back()==-.25+4999*.002,"Changed interval reused stale preview");
    const auto another_selection=cache.get(r,2,0,0,settings,999);check(another_selection.get()==interval.get(),"Selection rebuilt independent per-channel processing");
    for(int c=0;c<3;++c)check(same(r.values[c],original[c]),"Preview or cache modified original receiver samples");
    auto live=record(2,4);live.storage_stride=7;for(auto& v:live.values)v.assign(14,0);live.values[0][7]=3;live.values[0][10]=-4;
    const auto strided=cache.get(live,1,1,0);check(strided->values.front()==3&&strided->values.back()==-4,"Bounded live-block stride was ignored");
}
void agc_and_normalization(){auto r=record(1,41);for(std::size_t i=0;i<41;++i)r.values[0][i]=float((i<12?1.0:i<24?.01:i==27?5.0:i>33?0.0:.1)*(i%2?-1:1));
    const auto original=r.values;TracePreviewSettings settings;settings.agc={true,9,.65,4,.1};TracePreviewCache cache;
    const auto output=cache.get(r,3,0,0,settings);double peak=0,total=0;for(float value:r.values[0])peak=std::max(peak,std::abs(double(value)));
    for(float value:r.values[0])total+=(double(value)/peak)*(double(value)/peak);const double target=std::sqrt(total/41),floor=.001;
    for(std::size_t i=0;i<41;++i){double energy=0;std::size_t n=0;
        for(std::size_t j=0;j<41;++j)if(std::abs(double(j)-double(i))*.001<=.0045){const double value=r.values[0][j]/peak;energy+=value*value;++n;}
        const double rms=std::sqrt(energy/double(n)),boost=std::clamp(std::pow(std::max(1.0,target/std::max(rms,floor)),.65),1.0,4.0);
        const double gate=std::clamp((rms-floor)/floor,0.0,1.0),expected=r.values[0][i]*(1+gate*(boost-1));
        check(std::abs(output->values[i]-expected)<=1e-10*std::max(1.0,std::abs(expected)),"Streaming AGC differs from independent centered-window RMS oracle");
        check(std::abs(output->values[i])<=std::abs(double(r.values[0][i]))*4+1e-12,"AGC exceeded its boost cap");}
    auto disabled=settings;disabled.agc.strength=0;const auto raw=cache.get(r,3,0,0,disabled);
    for(std::size_t i=0;i<41;++i)check(raw->values[i]==r.values[0][i],"Zero AGC strength changed samples");
    auto silence=record(1,9);check(cache.get(silence,1,0,0,settings)->peak==0,"AGC amplified silence");
    TracePreview a,b;a.values={2,4};a.peak=4;b.values={1,2};b.peak=2;
    check(trace_plot_amplitude(a,1,4,false)==1&&trace_plot_amplitude(b,1,4,false)==.5,"Shared normalization changed inter-trace amplitude ratios");
    check(trace_plot_amplitude(a,1,4,true)==1&&trace_plot_amplitude(b,1,4,true)==1&&trace_plot_amplitude(b,1,4,false,3)==1.5,"Per-trace normalization or display gain");
    for(int c=0;c<3;++c)check(same(r.values[c],original[c]),"AGC changed original component samples");
}
void cache_budget_and_rejection(){auto r=record(3,200);TracePreviewSettings settings;settings.max_points=64;
    TracePreviewCache one;auto pinned=one.get(r,1,0,0,settings);const auto charge=one.bytes();check(charge>0&&charge<=one.budget(),"Preview allocation not charged");pinned.reset();one.clear();check(one.bytes()==0,"Clear leaked unpinned preview bytes");
    TracePreviewCache bounded(charge);auto first=bounded.get(r,1,0,0,settings);
    rejects([&]{(void)bounded.get(r,1,1,0,settings);});check(bounded.bytes()==charge,"Pinned preview escaped the configured CPU budget");
    first.reset();check(bounded.bytes()==0,"Evicted pinned result was not released after final owner");
    {auto next=bounded.get(r,1,1,0,settings);check(bounded.bytes()<=bounded.budget(),"LRU replacement exceeded budget");}
    (void)bounded.get(r,1,2,0,settings);check(bounded.bytes()<=bounded.budget(),"Unpinned LRU replacement exceeded budget");
    auto retained=bounded.get(r,1,2,0,settings);bounded.clear();check(bounded.bytes()>0,"Clear forgot externally pinned preview memory");retained.reset();check(bounded.bytes()==0,"Pinned preview lifetime accounting leaked");
    rejects([&]{TracePreviewCache invalid(0);});rejects([&]{TracePreviewCache invalid(trace_preview_budget+1);});
    auto wrong=settings;wrong.max_points=3;rejects([&]{(void)one.get(r,1,0,0,wrong);});
    wrong=settings;wrong.agc.max_boost=0;rejects([&]{(void)one.get(r,1,0,0,wrong);});
    wrong=settings;wrong.agc.window_ms=std::numeric_limits<double>::quiet_NaN();rejects([&]{(void)one.get(r,1,0,0,wrong);});
    r.component_mask=1;rejects([&]{(void)one.get(r,1,0,1,settings);});r.component_mask=7;
    r.uniform_time=false;rejects([&]{(void)one.get(r,1,0,0,settings);});r.uniform_time=true;
    r.values[0][0]=std::numeric_limits<float>::infinity();rejects([&]{(void)one.get(r,2,0,0,settings);});r.values[0][0]=0;
    r.storage_stride=199;rejects([&]{(void)one.get(r,3,0,0,settings);});r.storage_stride=0;
    r.dt=0;rejects([&]{(void)one.get(r,4,0,0,settings);});r.dt=.001;
    r.first_time=1e30;rejects([&]{(void)one.get(r,5,0,0,settings);});
}
void equal_preview(const TracePreview& a,const TracePreview& b){
    check(a.receiver==b.receiver&&a.component==b.component&&a.trace_id==b.trace_id&&a.source_samples==b.source_samples&&a.first_sample==b.first_sample,
        "Incremental preview metadata differs from a fresh build");
    check(a.raw_peak==b.raw_peak&&a.peak==b.peak&&a.times==b.times&&a.values==b.values,"Incremental preview differs point-for-point from a fresh full build");
}
void fill_raw(Record& r){const auto stride=r.storage_stride?r.storage_stride:r.samples;
    for(int c=0;c<3;++c)for(std::size_t receiver=0;receiver<r.positions.size();++receiver)for(std::size_t i=0;i<stride;++i)
        r.values[c][receiver*stride+i]=float((int((i*37+receiver*13)%101)-50)*.01*(c+1));
    if(stride>702){r.values[0][701]=9;r.values[0][702]=-11;}
}
void incremental_raw_and_windows(){
    auto r=record(2,8192);r.storage_stride=8192;fill_raw(r);const auto original=r.values;
    TracePreviewSettings settings;TracePreviewCache cache;const TracePreview* first=nullptr;const double* buffer=nullptr;std::size_t charged=0;
    for(const std::size_t count:{1,2,7,16,127,512,1000,2000}){
        r.samples=count;auto result=cache.get(r,7,0,0,settings,123);
        TracePreview fresh;trace_detail::build(fresh,r,0,0,settings,1);equal_preview(*result,fresh);
        for(std::size_t i=0;i<count;++i)check(result->values[i]==r.values[0][i]&&result->times[i]==r.first_time+double(i)*r.dt,"Full raw preview lost an exact sample or clock");
        if(!first){first=result.get();buffer=result->values.data();charged=cache.bytes();}
        else check(result.get()==first&&result->values.data()==buffer&&cache.bytes()==charged,"Unpinned raw growth replaced its bounded object or payload buffers");
        check(cache.entries()==1&&cache.bytes()<=cache.budget(),"Growing samples retained obsolete LRU preview versions");
    }
    check(cache.incremental_updates()==7&&cache.rebuilds()==1,"Raw sample growth did not use the incremental update path");
    settings.first_sample=1000;
    {auto live=cache.get(r,7,0,0,settings);TracePreview fresh;trace_detail::build(fresh,r,0,0,settings,1);equal_preview(*live,fresh);
        check(live->source_samples==1000&&live->first_sample==1000&&live->raw_peak<=.5&&live->times.front()==r.first_time+1000*r.dt,"LIVE window retained an old peak or lost its global time origin");}
    ++r.samples;++settings.first_sample;
    {auto live=cache.get(r,7,0,0,settings);TracePreview fresh;trace_detail::build(fresh,r,0,0,settings,1);equal_preview(*live,fresh);}
    check(cache.entries()==1,"Moving LIVE window retained old window cache versions");
    settings.first_sample=0;r.samples=130;
    {auto shortened=cache.get(r,7,0,0,settings);TracePreview fresh;trace_detail::build(fresh,r,0,0,settings,1);equal_preview(*shortened,fresh);
        check(shortened->raw_peak<=.5,"Shortening the history retained a discarded peak");}
    r.samples=2000;{auto again=cache.get(r,7,0,0,settings);TracePreview fresh;trace_detail::build(fresh,r,0,0,settings,1);equal_preview(*again,fresh);}
    for(int c=0;c<3;++c)check(same(r.values[c],original[c]),"Incremental/LIVE processing changed the original float history");
    settings.first_sample=r.samples;rejects([&]{(void)cache.get(r,7,0,0,settings);});
    settings.first_sample=std::numeric_limits<std::size_t>::max();rejects([&]{(void)cache.get(r,7,0,0,settings);});

    // Verify bucket transitions, partial buckets, equal extrema and appended
    // endpoint replacement against the original full-build envelope.
    for(const std::size_t points:{4,16,64,2048}){
        TracePreviewCache reduced;TracePreviewSettings quality;quality.max_points=points;
        for(std::size_t count=1;count<260;++count){r.samples=count;auto result=reduced.get(r,9,1,0,quality);
            TracePreview fresh;trace_detail::build(fresh,r,1,0,quality,2);equal_preview(*result,fresh);}
        for(const std::size_t count:{511,512,513,1024,2000,5000,5001,7000}){r.samples=count;auto result=reduced.get(r,9,1,0,quality);
            TracePreview fresh;trace_detail::build(fresh,r,1,0,quality,2);equal_preview(*result,fresh);check(result->values.size()<=points,"Incremental extrema exceeded their point budget");}
        check(reduced.entries()==1&&reduced.bytes()<=reduced.budget(),"Reduced streaming envelopes accumulated obsolete histories");
    }
}
void incremental_identity_pins_and_agc(){
    auto r=record(1,128);r.storage_stride=128;fill_raw(r);TracePreviewSettings settings;settings.max_points=64;r.samples=20;
    TracePreviewCache cache;auto pinned=cache.get(r,1,0,0,settings);const auto old_times=pinned->times,old_values=pinned->values;const auto old_peak=pinned->peak;
    r.samples=40;auto grown=cache.get(r,1,0,0,settings);
    check(grown.get()!=pinned.get()&&pinned->times==old_times&&pinned->values==old_values&&pinned->peak==old_peak,"Growing history mutated a published immutable preview");
    TracePreview fresh;trace_detail::build(fresh,r,0,0,settings,1);equal_preview(*grown,fresh);
    check(cache.entries()==1&&cache.bytes()>=2*TracePreviewCache::entry_bytes(64),"Pinned old and current snapshots were not both charged");
    const auto same_selection=cache.get(r,1,0,0,settings,987654);check(same_selection.get()==grown.get(),"Selection changes rebuilt an identical per-channel preview");
    r.first_time=-.1;r.dt=.002;auto changed_clock=cache.get(r,1,0,0,settings);trace_detail::build(fresh,r,0,0,settings,1);equal_preview(*changed_clock,fresh);
    check(changed_clock.get()!=grown.get(),"Clock replacement reused a stale live preview");
    r.storage_stride=120;auto changed_stride=cache.get(r,1,0,0,settings);trace_detail::build(fresh,r,0,0,settings,1);equal_preview(*changed_stride,fresh);
    check(changed_stride.get()!=changed_clock.get(),"Stride replacement reused a stale live preview");
    r.values[0][0]=123;auto replaced=cache.get(r,2,0,0,settings);check(replaced->raw_peak==123&&grown->raw_peak<123,"Generation replacement reused or changed a published snapshot");

    TracePreviewCache bounded(TracePreviewCache::entry_bytes(64));r.samples=20;auto only=bounded.get(r,3,0,0,settings);
    const auto old=only->values;r.samples=40;rejects([&]{(void)bounded.get(r,3,0,0,settings);});
    check(only->values==old&&bounded.bytes()<=bounded.budget(),"Pinned update escaped budget or modified the old result");only.reset();bounded.clear();check(bounded.bytes()==0,"Pinned failed update leaked its charge");
    r.samples=41;r.dt=.001;r.first_time=.001;r.storage_stride=128;
    settings.agc={true,9,.65,4,.1};settings.max_points=128;TracePreviewCache agc;
    const auto raw=r.values;
    for(const std::size_t count:{1,2,7,16,41}){r.samples=count;auto result=agc.get(r,8,0,0,settings);trace_detail::build(fresh,r,0,0,settings,1);equal_preview(*result,fresh);}
    check(agc.incremental_updates()==0&&agc.rebuilds()==5,"AGC improperly appended values without recomputing its centered/global statistics");
    settings.first_sample=10;auto window=agc.get(r,8,0,0,settings);
    auto cropped=record(1,31);cropped.dt=r.dt;cropped.first_time=r.first_time+10*r.dt;
    std::copy(r.values[0].begin()+10,r.values[0].begin()+41,cropped.values[0].begin());
    auto crop_settings=settings;crop_settings.first_sample=0;TracePreview expected;trace_detail::build(expected,cropped,0,0,crop_settings,1);
    check(window->values==expected.values&&window->peak==expected.peak&&window->raw_peak==expected.raw_peak,"LIVE AGC did not use the stated window-local centered algorithm");
    for(std::size_t i=0;i<window->times.size();++i)check(window->times[i]==r.first_time+double(10+i)*r.dt,"Windowed AGC rebased or rounded its original clock");
    for(int c=0;c<3;++c)check(same(r.values[c],raw[c]),"Windowed AGC modified the original history");
}
void pixel_extrema(){
    auto r=record(1,1000);r.values[0][342]=9;r.values[0][343]=-7;r.values[0][800]=3;
    TracePreview series;TracePreviewSettings settings;trace_detail::build(series,r,0,0,settings,1);
    const auto original_times=series.times,original_values=series.values;std::vector<std::size_t> indices;
    const double lower=series.times[200],upper=series.times[800];const std::size_t bins=8;
    trace_pixel_envelope(indices,series,lower,upper,bins);
    check(indices.size()<=2*bins+2&&indices.front()==199&&indices.back()==801,"Pixel envelope lost its bracketing endpoints or exceeded its size bound");
    for(std::size_t i=0;i<indices.size();++i)check(indices[i]<series.values.size()&&(!i||indices[i]>indices[i-1]),"Pixel envelope indices are invalid, repeated or unordered");
    check(std::find(indices.begin(),indices.end(),342)!=indices.end()&&std::find(indices.begin(),indices.end(),343)!=indices.end(),"A narrow positive or negative pulse disappeared in the pixel envelope");
    for(std::size_t bin=0;bin<bins;++bin){const double start=lower+(upper-lower)*double(bin)/bins,end=bin+1==bins?upper:lower+(upper-lower)*double(bin+1)/bins;
        std::size_t low=1000,high=1000;
        for(std::size_t i=0;i<series.times.size();++i)if(series.times[i]>=start&&(series.times[i]<end||(bin+1==bins&&series.times[i]<=end))){
            if(low==1000||series.values[i]<series.values[low])low=i;if(high==1000||series.values[i]>series.values[high])high=i;}
        if(low!=1000)check(std::find(indices.begin(),indices.end(),low)!=indices.end()&&std::find(indices.begin(),indices.end(),high)!=indices.end(),"Pixel bucket lost a signed extremum");
    }
    trace_pixel_envelope(indices,series,series.times.front(),series.times.back(),1);
    check(indices.size()<=4&&indices.front()==0&&indices.back()==999&&std::find(indices.begin(),indices.end(),342)!=indices.end()&&
        std::find(indices.begin(),indices.end(),343)!=indices.end(),"Single-pixel preview lost first/last or global signed extrema");
    trace_pixel_envelope(indices,series,2,3,8);check(indices.empty(),"Disjoint visible time range produced extrapolated samples");
    trace_pixel_envelope(indices,series,series.times[400]+r.dt*.25,series.times[400]+r.dt*.75,8);
    check(indices==std::vector<std::size_t>({400,401}),"Sub-sample viewport did not retain its exact bracketing samples");
    check(series.times==original_times&&series.values==original_values,"Pixel envelope changed its source preview");
    rejects([&]{trace_pixel_envelope(indices,series,0,1,0);});rejects([&]{trace_pixel_envelope(indices,series,1,0,8);});
    rejects([&]{trace_pixel_envelope(indices,series,0,1,std::numeric_limits<std::size_t>::max());});
    rejects([&]{trace_pixel_envelope(indices,series,0,1,100000);});
    auto invalid=series;invalid.values.pop_back();rejects([&]{trace_pixel_envelope(indices,invalid,0,1,8);});
    auto tiny=record(1,100);tiny.dt=1e-12;tiny.first_time=1e-8;tiny.values[0][49]=1;tiny.values[0][50]=-1;
    trace_detail::build(series,tiny,0,0,settings,1);trace_pixel_envelope(indices,series,series.times.front(),series.times.back(),9);
    check(indices.front()==0&&indices.back()==99&&std::find(indices.begin(),indices.end(),49)!=indices.end()&&
        std::find(indices.begin(),indices.end(),50)!=indices.end(),"Tiny-interval pixel envelope rounded away adjacent signed pulses");
}
}
int main(){try{selection();extrema_and_clock();agc_and_normalization();cache_budget_and_rejection();
    incremental_raw_and_windows();incremental_identity_pins_and_agc();pixel_extrema();
    std::cout<<"PASS trace selection, incremental/full/LIVE signed extrema, windowed AGC, exact clocks, pixel envelopes, raw immutability and pinned lifetime budget\n";return 0;
}catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}}
