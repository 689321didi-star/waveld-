#pragma once
#include "model.hpp"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <iterator>
#include <list>
#include <map>
#include <memory>
#include <numeric>
#include <stdexcept>
#include <tuple>
#include <utility>
#include <vector>

namespace workbench {
inline constexpr std::size_t trace_preview_budget=32ull*1024*1024;
enum class TraceSelectionMode { All, XRow, YColumn, Range, Single };
struct TraceSelectionRequest {
    TraceSelectionMode mode=TraceSelectionMode::All;
    std::size_t first=0,count=std::numeric_limits<std::size_t>::max(),row=0,receiver=0;
    double tolerance_m=0;
};
struct TraceSelection {
    std::vector<std::size_t> indices;
    std::size_t row=0,row_count=0;
    double fixed_coordinate=0,depth=0;
    std::uint64_t key=0;
};

// Default rows use exact retained coordinate pairs. An explicit metre tolerance
// uses deterministic, sorted group anchors; members never extend an anchor's
// influence through chained neighbours. Original coordinates remain untouched.
inline TraceSelection select_traces(const Record& record,const TraceSelectionRequest& request={}){
    if(!std::isfinite(request.tolerance_m)||request.tolerance_m<0)throw std::invalid_argument("Receiver grouping tolerance must be finite and nonnegative");
    TraceSelection result;const auto total=record.positions.size();
    if(!total)return result;
    for(const auto& point:record.positions)if(!std::isfinite(point.x_m)||!std::isfinite(point.y_m)||!std::isfinite(point.z_m))
        throw std::invalid_argument("Trace selection contains non-finite receiver coordinates");
    if(request.mode==TraceSelectionMode::All){result.indices.resize(total);std::iota(result.indices.begin(),result.indices.end(),0);}
    else if(request.mode==TraceSelectionMode::Single)result.indices.push_back(std::min(request.receiver,total-1));
    else if(request.mode==TraceSelectionMode::Range){const auto first=std::min(request.first,total-1),count=std::min(request.count,total-first);
        result.indices.resize(count);std::iota(result.indices.begin(),result.indices.end(),first);}
    else if(request.mode==TraceSelectionMode::XRow||request.mode==TraceSelectionMode::YColumn){
        if(request.tolerance_m>0&&!record.coordinates_in_metres)throw std::invalid_argument("Metre grouping tolerance requires known metre coordinates");
        const auto key=[&](const wave3d::PhysicalPoint3D& p){return std::pair<double,double>{request.mode==TraceSelectionMode::XRow?p.y_m:p.x_m,p.z_m};};
        std::vector<std::pair<std::pair<double,double>,std::size_t>> ordered;ordered.reserve(total);
        for(std::size_t i=0;i<total;++i)ordered.push_back({key(record.positions[i]),i});std::sort(ordered.begin(),ordered.end());
        std::vector<std::pair<double,double>> rows;std::vector<std::vector<std::size_t>> members;
        for(const auto& item:ordered){std::size_t group=rows.size();
            if(request.tolerance_m==0){const auto found=std::lower_bound(rows.begin(),rows.end(),item.first);if(found!=rows.end()&&*found==item.first)group=std::size_t(found-rows.begin());}
            else for(std::size_t i=0;i<rows.size();++i)if(std::abs(item.first.first-rows[i].first)<=request.tolerance_m&&std::abs(item.first.second-rows[i].second)<=request.tolerance_m){group=i;break;}
            if(group==rows.size()){rows.push_back(item.first);members.emplace_back();}members[group].push_back(item.second);}
        result.row_count=rows.size();result.row=std::min(request.row,result.row_count-1);
        const auto selected=rows[result.row];result.fixed_coordinate=selected.first;result.depth=selected.second;
        result.indices=std::move(members[result.row]);
        std::stable_sort(result.indices.begin(),result.indices.end(),[&](auto a,auto b){
            return request.mode==TraceSelectionMode::XRow?record.positions[a].x_m<record.positions[b].x_m:record.positions[a].y_m<record.positions[b].y_m;});
    }else throw std::invalid_argument("Unknown trace selection mode");
    // Selection affects normalization outside per-channel processing; this token
    // also allows callers to invalidate a complete selected view consistently.
    result.key=1469598103934665603ull;
    const auto append=[&](std::uint64_t value){result.key^=value;result.key*=1099511628211ull;};
    std::uint64_t tolerance_bits=0;std::memcpy(&tolerance_bits,&request.tolerance_m,sizeof(tolerance_bits));
    append(std::uint64_t(request.mode));append(tolerance_bits);append(result.row);append(result.indices.size());for(auto i:result.indices)append(i);
    return result;
}

struct TraceAgcSettings {
    bool enabled=false;
    double window_ms=120,strength=1,max_boost=50,noise_floor_percent=.01;
};
struct TracePreviewSettings {
    TraceAgcSettings agc;
    std::size_t max_points=2048;
    std::size_t first_sample=0;
};
struct TracePreview {
    std::size_t receiver=0,source_samples=0,first_sample=0;
    std::int64_t trace_id=0;
    int component=0;
    std::vector<double> times,values;
    double raw_peak=0,peak=0;
};

namespace trace_detail {
inline std::size_t product(std::size_t a,std::size_t b){
    if(a&&b>std::numeric_limits<std::size_t>::max()/a)throw std::overflow_error("Trace preview size overflow");
    return a*b;
}
inline std::size_t add(std::size_t a,std::size_t b){
    if(b>std::numeric_limits<std::size_t>::max()-a)throw std::overflow_error("Trace preview size overflow");return a+b;
}
inline void validate(const TracePreviewSettings& settings){const auto& a=settings.agc;
    if(settings.max_points<4||!std::isfinite(a.window_ms)||a.window_ms<1||a.window_ms>5000||
        !std::isfinite(a.strength)||a.strength<0||a.strength>1||!std::isfinite(a.max_boost)||a.max_boost<1||a.max_boost>1000||
        !std::isfinite(a.noise_floor_percent)||a.noise_floor_percent<0||a.noise_floor_percent>10)
        throw std::invalid_argument("Invalid preview point limit or AGC settings");
}
inline std::size_t validate(const Record& record,std::size_t receiver,int component){
    if(!record.uniform_time)throw std::invalid_argument("Per-trace sampling clocks differ; explicitly resolve them before using a shared record time axis");
    if(component<0||component>2||!(record.component_mask&(1u<<component)))throw std::invalid_argument("Requested trace component is unavailable");
    if(receiver>=record.positions.size()||!record.samples)throw std::invalid_argument("Trace preview needs an existing receiver and samples");
    if(!record.trace_ids.empty()&&record.trace_ids.size()!=record.positions.size())throw std::invalid_argument("Trace ID count differs from receiver count");
    if(!std::isfinite(record.dt)||record.dt<=0||!std::isfinite(record_first_time(record)))throw std::invalid_argument("Trace sampling clock is invalid");
    const auto stride=record.storage_stride?record.storage_stride:record.samples;
    if(stride<record.samples)throw std::invalid_argument("Trace storage stride is shorter than its samples");
    const auto required=add(product(record.positions.size()-1,stride),record.samples);
    if(record_values(record,component).size()<required)throw std::invalid_argument("Trace storage does not match its receiver/sample metadata");
    const double last=record_first_time(record)+double(record.samples-1)*record.dt;
    if(!std::isfinite(last)||(record.samples>1&&(last<=record_first_time(record)||record_first_time(record)+record.dt<=record_first_time(record))))
        throw std::invalid_argument("Trace time axis is not representable");
    return stride;
}

// Streaming centered-window RMS and extrema reduction use O(max_points) extra
// storage. No full-length double trace, corrected trace or timestamp array exists.
inline void build(TracePreview& result,const Record& record,std::size_t receiver,int component,
                  const TracePreviewSettings& settings,std::int64_t trace_id){
    validate(settings);const auto stride=validate(record,receiver,component);
    if(settings.first_sample>=record.samples)throw std::invalid_argument("Trace preview window starts beyond its recorded samples");
    const auto count=record.samples-settings.first_sample,offset=add(product(receiver,stride),settings.first_sample);
    const auto& source=record_values(record,component);const double first=record_first_time(record);
    result.times.clear();result.values.clear();result.raw_peak=result.peak=0;
    result.receiver=receiver;result.trace_id=trace_id;result.component=component;result.source_samples=count;result.first_sample=settings.first_sample;
    const auto capacity=std::min(count,settings.max_points);result.times.reserve(capacity);result.values.reserve(capacity);
    const auto raw=[&](std::size_t at){return double(source[offset+at]);};
    const auto& a=settings.agc;const bool process_agc=a.enabled&&a.strength>0&&a.max_boost>1;
    if(process_agc)for(std::size_t i=0;i<count;++i){const double value=raw(i);
        if(!std::isfinite(value))throw std::invalid_argument("Trace contains non-finite amplitudes");result.raw_peak=std::max(result.raw_peak,std::abs(value));}
    const bool agc=process_agc&&result.raw_peak>0;
    double target=0,energy=0;std::size_t half=0,left=0,right=0;
    const double floor=a.noise_floor_percent*.01;
    if(agc){for(std::size_t i=0;i<count;++i){const double value=raw(i)/result.raw_peak;target+=value*value;}target=std::sqrt(target/double(count));
        const double half_samples=a.window_ms*.0005/record.dt;
        half=half_samples>=double(count-1)?count-1:std::size_t(std::floor(half_samples));}
    const auto buckets=(settings.max_points-2)/2;
    const auto bucket_size=count<=settings.max_points?count:count/buckets+(count%buckets!=0);
    std::size_t last_index=std::numeric_limits<std::size_t>::max(),low=0,high=0;double low_value=0,high_value=0,last_value=0;
    const auto append=[&](std::size_t at,double value){if(last_index==at)return;
        result.times.push_back(first+double(settings.first_sample+at)*record.dt);result.values.push_back(value);last_index=at;};
    for(std::size_t i=0;i<count;++i){double value=raw(i);
        if(!process_agc){if(!std::isfinite(value))throw std::invalid_argument("Trace contains non-finite amplitudes");result.raw_peak=std::max(result.raw_peak,std::abs(value));}
        if(agc){const auto begin=i>half?i-half:0,end=i>=count-1-half?count:i+half+1;
            while(right<end){const double normalized=raw(right++)/result.raw_peak;energy+=normalized*normalized;}
            while(left<begin){const double normalized=raw(left++)/result.raw_peak,removed=normalized*normalized;energy-=removed;
                if(energy<removed*1e-10){energy=0;for(std::size_t j=left;j<right;++j){const double normalized_value=raw(j)/result.raw_peak;energy+=normalized_value*normalized_value;}}}
            const double rms=std::sqrt(std::max(0.0,energy/double(std::max(std::size_t(1),right-left))));
            const double boost=std::clamp(std::pow(std::max(1.0,target/std::max(rms,std::max(floor,1e-30))),a.strength),1.0,a.max_boost);
            const double gate=floor>0?std::clamp((rms-floor)/floor,0.0,1.0):1.0;
            value*=1+gate*(boost-1);}
        if(!std::isfinite(value))throw std::overflow_error("Processed trace amplitude is not finite");
        result.peak=std::max(result.peak,std::abs(value));last_value=value;
        if(count<=settings.max_points){append(i,value);continue;}
        if(i==0)append(i,value);
        if(i%bucket_size==0){low=high=i;low_value=high_value=value;}
        else{if(value<low_value){low=i;low_value=value;}if(value>high_value){high=i;high_value=value;}}
        if((i+1)%bucket_size==0||i==count-1){if(low<=high){append(low,low_value);append(high,high_value);}else{append(high,high_value);append(low,low_value);}}
    }
    if(count>settings.max_points)append(count-1,last_value);
}
// Reuse the immutable prefix when an unpinned raw preview grows. The reduced
// envelope has the same buckets as build(); only its last old bucket and new
// samples need revisiting while that bucket width remains unchanged.
inline bool append_raw(TracePreview& result,const Record& record,std::size_t receiver,int component,
                       const TracePreviewSettings& settings){
    const auto& a=settings.agc;
    if((a.enabled&&a.strength>0&&a.max_boost>1)||result.first_sample!=settings.first_sample)return false;
    const auto count=record.samples-settings.first_sample,old=result.source_samples;
    if(count<=old)return false;
    const auto buckets=(settings.max_points-2)/2;
    const auto width=[&](std::size_t n){return n<=settings.max_points?0:n/buckets+(n%buckets!=0);};
    const auto old_width=width(old),new_width=width(count);
    if(old_width!=new_width)return false;
    const auto& source=record_values(record,component);const auto stride=record.storage_stride?record.storage_stride:record.samples;
    const auto offset=receiver*stride+settings.first_sample;const double first=record_first_time(record);
    const auto time=[&](std::size_t i){return first+double(settings.first_sample+i)*record.dt;};
    const auto raw=[&](std::size_t i){const double value=source[offset+i];
        if(!std::isfinite(value))throw std::invalid_argument("Trace contains non-finite amplitudes");return value;};
    const auto push=[&](std::size_t i,double value){const auto at=time(i);
        if(result.times.empty()||result.times.back()!=at){result.times.push_back(at);result.values.push_back(value);}};
    if(!new_width){
        for(std::size_t i=old;i<count;++i){const double value=raw(i);result.raw_peak=std::max(result.raw_peak,std::abs(value));push(i,value);}
    }else{
        const auto start=((old-1)/new_width)*new_width;
        const auto keep=std::size_t(std::lower_bound(result.times.begin(),result.times.end(),time(start))-result.times.begin());
        result.times.resize(keep);result.values.resize(keep);
        std::size_t low=start,high=start;double low_value=0,high_value=0,last=0;
        for(std::size_t i=start;i<count;++i){const double value=raw(i);last=value;
            if(i>=old)result.raw_peak=std::max(result.raw_peak,std::abs(value));
            if(i==0)push(i,value);
            if(i%new_width==0){low=high=i;low_value=high_value=value;}
            else{if(value<low_value){low=i;low_value=value;}if(value>high_value){high=i;high_value=value;}}
            if((i+1)%new_width==0||i==count-1){if(low<=high){push(low,low_value);push(high,high_value);}else{push(high,high_value);push(low,low_value);}}
        }
        push(count-1,last);
    }
    result.source_samples=count;result.peak=result.raw_peak;return true;
}
}

// Pixel envelopes contain indices into one already bounded preview. Preserve
// both extrema in each visible time bucket and one bracketing endpoint at each
// edge, in chronological order, without copying a second gather. The caller
// can reuse one scratch vector for all channels. Input comes from build/get.
inline void trace_pixel_envelope(std::vector<std::size_t>& out,const TracePreview& series,
                                 double time_min,double time_max,std::size_t bins){
    if(!bins||!std::isfinite(time_min)||!std::isfinite(time_max)||time_max<=time_min||!std::isfinite(time_max-time_min)||series.times.size()!=series.values.size())
        throw std::invalid_argument("Invalid trace pixel window or series");
    const auto limit=trace_detail::add(trace_detail::product(bins,2),2);
    if(trace_detail::product(limit,sizeof(std::size_t))>1024ull*1024)throw std::length_error("Trace pixel envelope exceeds its 1 MiB scratch limit");
    if(out.capacity()>1024ull*1024/sizeof(std::size_t))std::vector<std::size_t>().swap(out);
    out.clear();if(series.times.empty()||time_max<series.times.front()||time_min>series.times.back())return;
    const auto first=std::size_t(std::lower_bound(series.times.begin(),series.times.end(),time_min)-series.times.begin());
    const auto end=std::size_t(std::upper_bound(series.times.begin(),series.times.end(),time_max)-series.times.begin());
    const auto before=first?first-1:0,after=end<series.times.size()?end:series.times.size()-1;
    const auto required=std::min(series.times.size(),limit);
    if(out.capacity()<required){std::vector<std::size_t>().swap(out);out.reserve(required);}
    const auto push=[&](std::size_t i){if(out.empty()||out.back()!=i)out.push_back(i);};
    push(before);std::size_t cursor=first;
    for(std::size_t bin=0;bin<bins&&cursor<end;++bin){
        const double edge=bin+1==bins?time_max:time_min+(time_max-time_min)*(double(bin+1)/double(bins));
        const auto start=cursor;std::size_t low=cursor,high=cursor;
        while(cursor<end&&(series.times[cursor]<edge||(bin+1==bins&&series.times[cursor]<=edge))){
            if(!std::isfinite(series.times[cursor])||!std::isfinite(series.values[cursor])||(cursor&&series.times[cursor]<=series.times[cursor-1]))
                throw std::invalid_argument("Invalid trace preview samples for pixel envelope");
            if(series.values[cursor]<series.values[low])low=cursor;if(series.values[cursor]>series.values[high])high=cursor;++cursor;
        }
        if(cursor!=start){if(low<=high){push(low);push(high);}else{push(high);push(low);}}
    }
    push(after);
}

// Raw/AGC amplitudes stay in series.values. Normalization and gain are applied
// only as read-only plotting transforms, so changing them needs no AGC rebuild.
inline double trace_plot_amplitude(const TracePreview& series,std::size_t point,double common_peak,bool normalize_each,double gain=1){
    if(point>=series.values.size()||!std::isfinite(common_peak)||common_peak<0||!std::isfinite(gain)||gain<0)
        throw std::invalid_argument("Invalid trace plotting transform");
    const double scale=normalize_each?series.peak:common_peak;
    if(!std::isfinite(scale)||scale<0)throw std::invalid_argument("Invalid trace normalization scale");
    const double result=scale>0?series.values[point]/scale*gain:0;
    if(!std::isfinite(result))throw std::overflow_error("Trace plotting amplitude is not finite");return result;
}

// The user-approved CPU budget includes cached and externally pinned previews.
class TracePreviewCache {
    struct Key {
        std::uintptr_t source=0;
        std::uint64_t generation=0;
        std::size_t receiver=0,receivers=0,stride=0,points=0;
        std::int64_t id=0;
        int component=0;bool agc=false;
        double dt=0,first=0,window=0,strength=0,boost=0,noise=0;
        auto tuple()const{return std::tie(source,generation,receiver,id,receivers,stride,points,component,agc,dt,first,window,strength,boost,noise);}
        bool operator<(const Key& other)const{return tuple()<other.tuple();}
    };
    struct Allocation {std::size_t budget=0,bytes=0;};
    struct Owned {
        TracePreview preview;
        std::shared_ptr<Allocation> accounting;
        std::size_t charged;
        Owned(std::shared_ptr<Allocation> a,std::size_t bytes):accounting(std::move(a)),charged(bytes){accounting->bytes+=charged;}
        ~Owned(){accounting->bytes-=charged;}
    };
    struct Entry {Key key;std::shared_ptr<Owned> storage;};
    using Entries=std::list<Entry>;
    std::shared_ptr<Allocation> allocation_;
    Entries entries_;
    std::map<Key,typename Entries::iterator> lookup_;
    std::size_t hits_=0,misses_=0,incremental_updates_=0,rebuilds_=0;
    // Charge both key copies, ordered-map/list links and shared ownership along
    // with the payload; this intentionally overcounts evicted-but-pinned entries.
    static std::size_t charge(std::size_t points){return trace_detail::add(
        sizeof(Owned)+2*sizeof(Key)+32*sizeof(void*)+2*sizeof(std::shared_ptr<const TracePreview>),
        trace_detail::product(trace_detail::product(points,2),sizeof(double)));}
    void room(std::size_t bytes,const Owned* protected_storage=nullptr){
        if(bytes>allocation_->budget)throw std::length_error("One trace preview exceeds the configured CPU preview budget");
        while(allocation_->bytes>allocation_->budget-bytes&&!entries_.empty()){
            auto oldest=entries_.end();bool found=false;
            while(oldest!=entries_.begin()){--oldest;if(oldest->storage.get()!=protected_storage){found=true;break;}}
            if(!found)break;lookup_.erase(oldest->key);entries_.erase(oldest);}
        if(allocation_->bytes>allocation_->budget-bytes)throw std::length_error("Trace preview budget is pinned by active plotting data; release it or explicitly lower preview quality");
    }
    std::size_t capacity(const Record& record,const TracePreviewSettings& settings)const{
        if(allocation_->budget<charge(0))throw std::length_error("One trace preview exceeds the configured CPU preview budget");
        const auto available=(allocation_->budget-charge(0))/(2*sizeof(double));
        const auto result=std::min(settings.max_points,available),needed=std::min(record.samples-settings.first_sample,settings.max_points);
        if(result<needed)throw std::length_error("One trace preview exceeds the configured CPU preview budget");return result;
    }
    static std::size_t actual_bytes(const Owned& owned){return trace_detail::add(charge(0),
        trace_detail::product(trace_detail::add(owned.preview.times.capacity(),owned.preview.values.capacity()),sizeof(double)));}
    void reconcile(Owned& owned){
        const auto actual=actual_bytes(owned);
        if(actual>owned.charged)room(actual-owned.charged,&owned);
        allocation_->bytes=allocation_->bytes-owned.charged+actual;owned.charged=actual;
    }
    std::shared_ptr<Owned> create(const Record& record,std::size_t receiver,int component,
                                  const TracePreviewSettings& settings,std::int64_t id){
        auto points=capacity(record,settings);const auto minimum=std::min(record.samples-settings.first_sample,settings.max_points);
        try{room(charge(points));}catch(const std::length_error&){points=minimum;room(charge(points));}
        auto owned=std::make_shared<Owned>(allocation_,charge(points));
        owned->preview.times.reserve(points);owned->preview.values.reserve(points);
        trace_detail::build(owned->preview,record,receiver,component,settings,id);reconcile(*owned);++rebuilds_;return owned;
    }
    static std::shared_ptr<const TracePreview> result(const std::shared_ptr<Owned>& storage){return {storage,&storage->preview};}
public:
    explicit TracePreviewCache(std::size_t budget_bytes=trace_preview_budget):allocation_(std::make_shared<Allocation>()){
        if(!budget_bytes||budget_bytes>trace_preview_budget)throw std::invalid_argument("Trace preview CPU budget must be positive and at most 32 MiB");allocation_->budget=budget_bytes;}
    TracePreviewCache(const TracePreviewCache&)=delete;TracePreviewCache& operator=(const TracePreviewCache&)=delete;
    static std::size_t entry_bytes(std::size_t points){return charge(points);}
    std::size_t budget()const{return allocation_->budget;}std::size_t bytes()const{return allocation_->bytes;}
    std::size_t entries()const{return entries_.size();}std::size_t hits()const{return hits_;}std::size_t misses()const{return misses_;}
    std::size_t incremental_updates()const{return incremental_updates_;}std::size_t rebuilds()const{return rebuilds_;}
    void clear(){lookup_.clear();entries_.clear();}
    // generation must change when samples/geometry are replaced even if their
    // addresses and count are reused. The already published prefix must remain
    // immutable within one generation. Selection only changes plotting/scaling
    // outside per-channel processing, so its legacy token does not split entries.
    // Range start and end are checked before every hit, but replace the current
    // snapshot instead of retaining one LRU entry for every growing/live window.
    // trace_id optionally supplies an imported file's stable original channel ID.
    std::shared_ptr<const TracePreview> get(const Record& record,std::uint64_t generation,std::size_t receiver,int component,
                                          const TracePreviewSettings& settings={},std::uint64_t selection_key=0,std::int64_t trace_id=0){
        (void)selection_key;trace_detail::validate(settings);const auto stride=trace_detail::validate(record,receiver,component);const auto& a=settings.agc;
        if(settings.first_sample>=record.samples)throw std::invalid_argument("Trace preview window starts beyond its recorded samples");
        const auto id=trace_id?trace_id:record.trace_ids.empty()?std::int64_t(receiver+1):std::int64_t(record.trace_ids[receiver]);
        Key key{reinterpret_cast<std::uintptr_t>(&record),generation,receiver,
            record.positions.size(),stride,settings.max_points,id,component,a.enabled,record.dt,record_first_time(record),a.window_ms,a.strength,a.max_boost,a.noise_floor_percent};
        const auto found=lookup_.find(key);
        if(found!=lookup_.end()){
            const auto entry=found->second;entries_.splice(entries_.begin(),entries_,entry);
            auto& owned=*entry->storage;const auto& preview=owned.preview;
            if(preview.first_sample==settings.first_sample&&preview.source_samples==record.samples-settings.first_sample){++hits_;return result(entry->storage);}
            ++misses_;
            if(entry->storage.use_count()==1){
                try{
                    const auto needed=std::min(record.samples-settings.first_sample,settings.max_points);
                    if(owned.preview.times.capacity()<needed||owned.preview.values.capacity()<needed){
                        const auto points=capacity(record,settings),new_bytes=charge(points);
                        if(new_bytes>owned.charged)room(new_bytes-owned.charged,&owned);
                        // No caller holds this preview. Free old vectors before
                        // reserving a larger pair, avoiding transient double payload.
                        std::vector<double>().swap(owned.preview.times);std::vector<double>().swap(owned.preview.values);
                        allocation_->bytes-=owned.charged-charge(0);owned.charged=charge(0);
                        room(new_bytes-owned.charged,&owned);allocation_->bytes+=new_bytes-owned.charged;owned.charged=new_bytes;
                        owned.preview.times.reserve(points);owned.preview.values.reserve(points);
                        trace_detail::build(owned.preview,record,receiver,component,settings,id);++rebuilds_;
                    }else if(trace_detail::append_raw(owned.preview,record,receiver,component,settings))++incremental_updates_;
                    else{trace_detail::build(owned.preview,record,receiver,component,settings,id);++rebuilds_;}
                    reconcile(owned);return result(entry->storage);
                }catch(...){lookup_.erase(key);entries_.erase(entry);throw;}
            }
            // A caller may still be drawing the old immutable snapshot. Its
            // ownership/bytes survive eviction and count against the new build.
            lookup_.erase(found);entries_.erase(entry);
        }else ++misses_;
        auto owned=create(record,receiver,component,settings,id);
        entries_.push_front({key,owned});try{lookup_.emplace(key,entries_.begin());}catch(...){entries_.pop_front();throw;}
        return result(owned);
    }
};
}
