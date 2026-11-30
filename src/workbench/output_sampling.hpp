#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <optional>
#include <stdexcept>

namespace workbench {
enum class OutputSamplingMode { Raw, StepStride, Interval };

struct OutputSamplingSpec {
    OutputSamplingMode mode=OutputSamplingMode::Raw;
    std::size_t stride=1;
    double interval_s=0;
    // Zero leaves the output target unspecified; it does not stop a solver.
    std::size_t target_samples=0;
};

struct OutputSampleLocation {
    std::size_t lower=0,upper=0;
    double weight=0;
    bool exact()const noexcept{return lower==upper;}
};

struct OutputSamplingMetadata {
    OutputSamplingMode mode=OutputSamplingMode::Raw;
    double solver_dt=0,raw_first_time=0,raw_last_time=0;
    double output_first_time=0,output_interval=0,output_last_time=0;
    std::size_t raw_samples=0,available_samples=0,output_samples=0;
    std::size_t target_samples=0,required_raw_samples=0;
    bool source_complete=false,complete=false;
    const char* interpolation="none";
};

// A read-only view of the native clock t[k]=(k+1)*dt. This class owns no history
// and has no authority to stop acquisition or advance a solver. No filtering is
// implied by interval conversion or by the linear interpolation below.
class OutputSamplingClock {
    double dt_=0,interval_=0,first_=0;
    long double first_offset_=0;
    OutputSamplingSpec spec_;
    // An explicitly integer clock never goes through floating-point division.
    std::size_t exact_stride_=0;
    static constexpr std::size_t precise_limit(){
        return std::numeric_limits<std::size_t>::digits>53?
            std::size_t(9007199254740991ull):std::numeric_limits<std::size_t>::max()-1;
    }
    static std::size_t add(std::size_t a,std::size_t b){
        if(b>std::numeric_limits<std::size_t>::max()-a)throw std::overflow_error("Output sample count overflows size_t");
        return a+b;
    }
    static std::size_t multiply(std::size_t a,std::size_t b){
        if(a&&b>std::numeric_limits<std::size_t>::max()/a)throw std::overflow_error("Output sample index overflows size_t");
        return a*b;
    }
    static double checked_time(double first,std::size_t index,double interval){
        if(index>precise_limit())throw std::overflow_error("Time index exceeds binary64 integer precision");
        const double value=first+double(index)*interval;
        if(!std::isfinite(value))throw std::overflow_error("Output time is not finite");
        if(index&&value<=first+double(index-1)*interval)
            throw std::overflow_error("Consecutive output times cannot be distinguished in binary64");
        return value;
    }
    double raw_time(std::size_t index)const{return checked_time(dt_,index,dt_);}
    long double native_offset(std::size_t index)const{
        return first_offset_+static_cast<long double>(index)*interval_;
    }
    OutputSampleLocation locate(std::size_t index)const{
        if(exact_stride_){const auto raw=multiply(index,exact_stride_);return {raw,raw,0};}
        const double target=time(index);
        const long double position=native_offset(index)/dt_;
        if(!std::isfinite(position)||position>static_cast<long double>(precise_limit()))
            throw std::overflow_error("Interpolated raw sample index exceeds supported precision");
        const auto lower=std::size_t(std::floor(position));
        // Compare canonical time stamps, not a fixed epsilon in seconds. This
        // preserves valid small-dt interpolation and copies actual hits as float.
        if(target==raw_time(lower))return {lower,lower,0};
        const auto upper=add(lower,1);
        if(target==raw_time(upper))return {upper,upper,0};
        const double weight=double(position-static_cast<long double>(lower));
        if(weight==0)return {lower,lower,0};
        return {lower,upper,weight};
    }
    bool covered(std::size_t index,std::size_t raw_count)const{
        if(!raw_count)return false;
        if(exact_stride_){
            // Division avoids overflowing a probe beyond the available range.
            return index<=(raw_count-1)/exact_stride_;
        }
        const long double offset=native_offset(index);
        const long double last=static_cast<long double>(raw_count-1)*dt_;
        // The clock is expressed as binary64 seconds. Equal rounded offsets
        // are handled by locate's exact-hit check; greater offsets never extrapolate.
        if(offset>last&&double(offset)!=double(last))return false;
        const auto at=locate(index);
        return at.upper<raw_count;
    }
public:
    explicit OutputSamplingClock(double solver_dt,OutputSamplingSpec spec={},std::optional<double> first_time={})
        :dt_(solver_dt),first_(first_time.value_or(solver_dt)),spec_(spec){
        if(!std::isfinite(dt_)||dt_<=0)throw std::invalid_argument("Solver dt must be finite and positive");
        const double roundoff=8*std::numeric_limits<double>::epsilon()*dt_;
        if(!std::isfinite(first_)||first_<=0||dt_-first_>roundoff)
            throw std::invalid_argument("Output first time precedes the recorded solver history");
        if(first_-dt_>roundoff)first_offset_=static_cast<long double>(first_)-dt_;
        switch(spec_.mode){
        case OutputSamplingMode::Raw:exact_stride_=1;interval_=dt_;break;
        case OutputSamplingMode::StepStride:
            if(!spec_.stride)throw std::invalid_argument("Output stride must be positive");
            exact_stride_=spec_.stride;interval_=dt_*double(exact_stride_);break;
        case OutputSamplingMode::Interval:{
            interval_=spec_.interval_s;
            if(!std::isfinite(interval_)||interval_<=0)throw std::invalid_argument("Output interval must be finite and positive");
            const double ratio=interval_/dt_,nearest=std::round(ratio);
            if(std::isfinite(nearest)&&nearest>=1&&nearest<=double(precise_limit())&&nearest*dt_==interval_)
                exact_stride_=std::size_t(nearest);
            break;}
        default:throw std::invalid_argument("Unknown output sampling mode");
        }
        if(first_offset_!=0)exact_stride_=0;
        if(!std::isfinite(interval_)||interval_<=0)throw std::overflow_error("Output interval overflows binary64");
        if(!std::isfinite(first_+interval_)||first_+interval_<=first_)
            throw std::overflow_error("Output interval cannot be represented on the solver time axis");
        if(spec_.target_samples)(void)required_raw_samples(spec_.target_samples);
    }
    const OutputSamplingSpec& spec()const noexcept{return spec_;}
    double solver_dt()const noexcept{return dt_;}
    double first_time()const noexcept{return first_;}
    double interval_s()const noexcept{return interval_;}
    double time(std::size_t index)const{return checked_time(first_,index,interval_);}
    std::size_t required_raw_samples(std::size_t output_count)const{
        if(!output_count)return 0;
        const auto at=locate(output_count-1);
        // Check the final native timestamp as well as integer count overflow.
        (void)raw_time(at.upper);
        return add(at.upper,1);
    }
    // All target times covered by the native prefix, independent of a requested target.
    std::size_t available_samples(std::size_t raw_count)const{
        if(!raw_count)return 0;
        if(exact_stride_)return (raw_count-1)/exact_stride_+1;
        const long double span=static_cast<long double>(raw_count-1)*dt_-first_offset_;
        const long double estimate=std::max(0.L,span)/interval_;
        if(!std::isfinite(estimate)||estimate>=static_cast<long double>(precise_limit()-2))
            throw std::overflow_error("Available output count exceeds supported precision");
        // A bounded binary search handles rounded endpoint hits consistently
        // with location(), without repeatedly adding a floating interval.
        std::size_t low=0,high=std::size_t(std::floor(estimate))+2;
        while(low<high){const auto middle=low+(high-low)/2;
            if(covered(middle,raw_count))low=middle+1;else high=middle;}
        return low;
    }
    std::size_t output_samples(std::size_t raw_count)const{
        const auto available=available_samples(raw_count);
        return spec_.target_samples?std::min(available,spec_.target_samples):available;
    }
    OutputSampleLocation location(std::size_t index,std::size_t raw_count)const{
        if(spec_.target_samples&&index>=spec_.target_samples)throw std::out_of_range("Output index exceeds its explicit target");
        if(!covered(index,raw_count))throw std::out_of_range("Output sample needs native samples that are not available; extrapolation is disabled");
        return locate(index);
    }
    template<class Reader>float sample(std::size_t index,std::size_t raw_count,Reader&& reader)const{
        const auto at=location(index,raw_count);const float a=reader(at.lower);
        if(at.exact())return a;
        const float b=reader(at.upper);
        if(!std::isfinite(a)||!std::isfinite(b))throw std::invalid_argument("Cannot interpolate non-finite native samples");
        return float(double(a)*(1-at.weight)+double(b)*at.weight);
    }
    // The caller owns a bounded per-trace/per-block buffer. A short source
    // prefix throws before writing, rather than silently truncating this request.
    template<class Reader>void read_block(std::size_t first,std::size_t count,std::size_t raw_count,
                                          Reader&& reader,float* destination)const{
        if(!count)return;
        if(!destination)throw std::invalid_argument("Output block destination is null");
        const auto last=add(first,count-1);(void)location(last,raw_count);
        for(std::size_t i=0;i<count;++i)destination[i]=sample(first+i,raw_count,reader);
    }
    OutputSamplingMetadata metadata(std::size_t raw_count,bool source_complete=false)const{
        OutputSamplingMetadata m;m.mode=spec_.mode;m.solver_dt=dt_;m.raw_first_time=dt_;
        m.raw_samples=raw_count;m.raw_last_time=raw_count?raw_time(raw_count-1):0;
        m.output_first_time=first_;m.output_interval=interval_;m.available_samples=available_samples(raw_count);
        m.output_samples=spec_.target_samples?std::min(m.available_samples,spec_.target_samples):m.available_samples;
        m.output_last_time=m.output_samples?time(m.output_samples-1):0;
        m.target_samples=spec_.target_samples;m.required_raw_samples=required_raw_samples(spec_.target_samples);
        m.source_complete=source_complete;m.complete=spec_.target_samples?m.output_samples==spec_.target_samples:source_complete;
        m.interpolation=exact_stride_?"none (native samples copied)":"linear between available native samples; exact hits copied";
        return m;
    }
};
}
