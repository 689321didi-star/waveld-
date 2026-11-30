#include "workbench/output_sampling.hpp"
#include <array>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <vector>

using namespace workbench;
namespace {
void check(bool value,const char* message){if(!value)throw std::runtime_error(message);}
template<class F>void rejects(F&& action){bool threw=false;try{action();}catch(const std::exception&){threw=true;}check(threw,"Invalid sampling request was accepted");}
bool same(float a,float b){return std::memcmp(&a,&b,sizeof(float))==0;}
OutputSamplingSpec stride(std::size_t count){OutputSamplingSpec s;s.mode=OutputSamplingMode::StepStride;s.stride=count;return s;}
OutputSamplingSpec interval(double value){OutputSamplingSpec s;s.mode=OutputSamplingMode::Interval;s.interval_s=value;return s;}
void integer_checks(){
    std::array<std::uint32_t,8> bits{0x80000000u,0x3f800001u,0x00000001u,0x7f7fffffu,0xff7fffffu,0x00800001u,0x00000000u,0x3eaaaaabu};
    std::vector<float> raw(521);for(std::size_t k=0;k<raw.size();++k)std::memcpy(&raw[k],&bits[k%bits.size()],sizeof(float));
    const auto original=raw;const auto reader=[&](std::size_t k){return raw.at(k);};
    for(const auto step:{std::size_t(1),std::size_t(2),std::size_t(3),std::size_t(256)}){
        OutputSamplingClock c(.00025,stride(step));check(c.first_time()==.00025,"Stride changed the first time");
        const auto total=(raw.size()-1)/step+1;check(c.available_samples(raw.size())==total,"Stride availability mismatch");
        std::array<float,17> block{};
        for(std::size_t begin=0;begin<total;){const auto count=std::min(block.size(),total-begin);c.read_block(begin,count,raw.size(),reader,block.data());
            for(std::size_t j=0;j<count;++j)check(same(block[j],raw[(begin+j)*step]),"Stride output changed native float bits");begin+=count;}
        check(c.required_raw_samples(total)==(total-1)*step+1,"Stride native requirement mismatch");
        rejects([&]{(void)c.sample(total,raw.size(),reader);});
    }
    OutputSamplingClock native(.00025);check(native.output_samples(raw.size())==raw.size(),"Raw sample count mismatch");
    for(std::size_t j=0;j<raw.size();++j)check(same(native.sample(j,raw.size(),reader),raw[j]),"Raw output changed a float");
    check(std::memcmp(original.data(),raw.data(),raw.size()*sizeof(float))==0,"Output modified native history");
    // The interval API also recognizes an exactly representable integer multiple.
    OutputSamplingClock hit(.00025,interval(.001));for(std::size_t j=0;j<hit.output_samples(raw.size());++j)
        check(same(hit.sample(j,raw.size(),reader),raw[j*4]),"Exact interval hit changed native bits");
}
void interpolation_checks(){
    const auto run=[](double dt){
        OutputSamplingClock c(dt,interval(dt*1.5));std::vector<float> raw(521);
        for(std::size_t k=0;k<raw.size();++k)raw[k]=float(2+3*double(k));
        const auto read=[&](std::size_t k){return raw.at(k);};
        check(c.available_samples(raw.size())==347,"Noninteger interval count mismatch");
        for(std::size_t j=0;j<c.output_samples(raw.size());++j){
            const float actual=c.sample(j,raw.size(),read),expected=float(2+4.5*double(j));
            check(std::abs(actual-expected)<=2*std::numeric_limits<float>::epsilon()*std::max(1.f,std::abs(expected)),"Linear ramp interpolation differs from analytic value");
        }
        check(c.required_raw_samples(347)==520,"Noninteger final bracket requirement mismatch");
        check(c.time(346)==dt+346*c.interval_s(),"Time used repeated addition");
        rejects([&]{(void)c.sample(347,raw.size(),read);});
    };
    run(.25);run(1e-300);
    OutputSamplingClock c(.25,interval(.375));const std::vector<float> pulse{0,0,8,0,-4,0};
    const auto read=[&](std::size_t k){return pulse.at(k);};
    check(c.sample(0,pulse.size(),read)==0&&c.sample(1,pulse.size(),read)==4&&c.sample(2,pulse.size(),read)==0&&c.sample(3,pulse.size(),read)==-2,
        "Pulse linear interpolation mismatch");
    check(c.available_samples(0)==0&&c.available_samples(1)==1,"Empty/singleton native coverage mismatch");
    rejects([&]{(void)c.sample(1,2,read);});check(c.sample(1,3,read)==4,"A future endpoint was not accepted once available");
    // True small fractional offsets are not rounded away by an absolute epsilon.
    OutputSamplingClock tiny(1e-300,interval(1e-310));
    check(tiny.location(1,2).upper==1&&tiny.location(1,2).weight>0,"Small dt interpolation was snapped to zero");
    const auto invalid_read=[](std::size_t k){return k?std::numeric_limits<float>::infinity():0.f;};
    rejects([&]{(void)c.sample(1,3,invalid_read);});
}
void coverage_checks(){
    OutputSamplingClock below(.25,interval(std::nextafter(.5,0.0)));
    OutputSamplingClock above(.25,interval(std::nextafter(.5,1.0)));
    check(below.available_samples(3)==2,"Output just inside the endpoint was rejected");
    check(above.available_samples(3)==1,"Output just outside the endpoint was extrapolated");
    rejects([&]{(void)above.location(1,3);});
    // Fixed-size blocks across both 256-step receiver boundaries and a tail.
    OutputSamplingClock c(.25,interval(.375));std::vector<float> raw(521);for(std::size_t k=0;k<raw.size();++k)raw[k]=float(k);
    const auto read=[&](std::size_t k){return raw.at(k);};
    for(std::size_t available:{1,17,255,256,257,259,512,521}){
        const auto total=c.output_samples(available);std::array<float,19> block{};std::size_t copied=0;
        while(copied<total){const auto count=std::min(block.size(),total-copied);c.read_block(copied,count,available,read,block.data());
            for(std::size_t j=0;j<count;++j)check(block[j]==float((copied+j)*1.5),"Block streaming value mismatch");copied+=count;}
        check(copied==total,"Block streaming dropped a tail");
    }
    std::array<float,4> unchanged{9,9,9,9};rejects([&]{c.read_block(0,4,2,read,unchanged.data());});
    check(unchanged==std::array<float,4>{9,9,9,9},"Incomplete block partially overwrote its destination");
    rejects([&]{c.read_block(0,1,raw.size(),read,nullptr);});
    c.read_block(0,0,0,read,nullptr);
}
void metadata_and_failure_checks(){
    auto s=interval(.375);s.target_samples=5;OutputSamplingClock c(.25,s);
    const auto partial=c.metadata(6),full=c.metadata(7),later=c.metadata(30);
    check(partial.raw_first_time==.25&&partial.output_first_time==.25&&partial.output_interval==.375&&
          partial.raw_samples==6&&partial.output_samples==4&&!partial.complete&&partial.required_raw_samples==7,"Partial metadata mismatch");
    check(full.output_samples==5&&full.complete&&!full.source_complete&&full.output_last_time==1.75,"Target completion metadata mismatch");
    check(later.available_samples==20&&later.output_samples==5,"Explicit target did not cap export count");
    rejects([&]{(void)c.location(5,30);});
    OutputSamplingClock native(.25);check(!native.metadata(2).complete&&native.metadata(2,true).complete,"Unspecified target guessed source completion");
    for(double bad:{0.,-1.,std::numeric_limits<double>::infinity(),std::numeric_limits<double>::quiet_NaN()}){
        rejects([&]{OutputSamplingClock x(bad);});rejects([&]{OutputSamplingClock x(.25,interval(bad));});}
    rejects([&]{OutputSamplingClock x(.25,stride(0));});
    rejects([&]{OutputSamplingClock x(std::numeric_limits<double>::max());});
    rejects([&]{OutputSamplingClock x(1.,interval(std::numeric_limits<double>::denorm_min()));});
    rejects([&]{OutputSamplingSpec x;x.mode=static_cast<OutputSamplingMode>(-1);OutputSamplingClock clock(1,x);});
    const auto maximum=std::numeric_limits<std::size_t>::max();
    OutputSamplingClock giant(1e-300,stride(maximum));
    rejects([&]{(void)giant.required_raw_samples(3);});
    rejects([&]{(void)native.time(maximum);});
    rejects([&]{(void)native.required_raw_samples(maximum);});
    OutputSamplingClock oversampled(1.,interval(1e-15));
    rejects([&]{(void)oversampled.available_samples(maximum);});
    float destination=0;rejects([&]{native.read_block(maximum,2,maximum,[](std::size_t){return 0.f;},&destination);});
}
void independent_origin_checks(){
    constexpr double dt=.000872585103126710;
    OutputSamplingClock c(dt,interval(.001),.001);
    check(c.output_samples(1)==0&&c.output_samples(5)==4,"Shifted clock coverage used the native origin");
    const auto p=c.location(0,5);
    check(p.lower==0&&p.upper==1&&std::abs(p.weight-(.001-dt)/dt)<1e-14,
          "Independent first sample did not interpolate on the native clock");
    const auto m=c.metadata(5,true);
    check(m.raw_first_time==dt&&m.output_first_time==.001&&m.output_last_time==.004&&m.complete,
          "Shifted output metadata has the wrong time axis");
    rejects([&]{(void)c.location(4,5);});
    rejects([&]{OutputSamplingClock before(dt,interval(.001),.0005);});
    OutputSamplingClock later(.00125,interval(.001),.002);
    check(later.output_samples(1)==0&&later.output_samples(4)==4&&later.required_raw_samples(4)==4,
          "Late first sample or exact endpoint was dropped");
    OutputSamplingClock rounded(std::nextafter(.001,0.),interval(.001),.001);
    check(rounded.output_samples(1)==1&&rounded.location(0,1).exact(),
          "Floating-point rounding lost a nominally coincident first sample");
}
}
int main(){try{integer_checks();interpolation_checks();coverage_checks();metadata_and_failure_checks();independent_origin_checks();
    std::cout<<"PASS output clocks: native bits, integer subsets, linear interpolation, bounded blocks, endpoints and overflow\n";return 0;
}catch(const std::exception& e){std::cerr<<"Output sampling test failed: "<<e.what()<<'\n';return 1;}}
