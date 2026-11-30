#include "experiment.hpp"
#include <cuda_runtime.h>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
void require(bool condition,const char* message){if(!condition)throw std::runtime_error(message);}
std::uint64_t source_hash(const std::vector<float>& source){
    std::uint64_t hash=1469598103934665603ull;
    for(float value:source){std::uint32_t bits=0;std::memcpy(&bits,&value,sizeof(bits));hash^=bits;hash*=1099511628211ull;}return hash;
}
void save_record(const std::filesystem::path& file,const matched_dispersion::Spec& s,const matched_dispersion::Result& r){
    require(!std::filesystem::exists(file),"Refusing to overwrite an existing comparison record");
    require(r.samples.size()==std::size_t(s.steps)*3,"Receiver record dimensions differ");
    std::ofstream out(file);out.exceptions(std::ios::badbit|std::ios::failbit);out<<std::setprecision(17)<<"time_s,r0,r1,r2\n";
    for(int n=0;n<s.steps;++n)out<<(n+1)*s.dt<<','<<r.samples[n*3]<<','<<r.samples[n*3+1]<<','<<r.samples[n*3+2]<<'\n';
}
}
int main(int argc,char** argv){
    try{
        require(argc==2,"Usage: matched_dispersion <new-output-directory>");
        const auto output=std::filesystem::absolute(std::filesystem::u8path(argv[1]));
        require(!std::filesystem::exists(output),"Comparison output directory must not exist");
        require(std::filesystem::create_directories(output),"Cannot create comparison output directory");
        cudaDeviceProp device{};require(cudaGetDeviceProperties(&device,0)==cudaSuccess,"Cannot inspect CUDA device 0");
        require(cudaSetDevice(0)==cudaSuccess,"Cannot select CUDA device 0");
        matched_dispersion::Spec spec;std::vector<float> source(spec.steps);
        constexpr double pi=3.1415926535897932384626433832795;
        for(int n=0;n<spec.steps;++n){const double phase=pi*spec.frequency*(n*spec.dt-spec.delay);
            source[n]=float(spec.dt*spec.rate*(1-2*phase*phase)*std::exp(-phase*phase));}
        const auto original_hash=source_hash(source);
        std::cout<<std::setprecision(17)<<"Matched numerical experiment: "<<device.name<<"; grid="<<spec.nx<<'x'<<spec.ny<<'x'<<spec.nz
            <<" h="<<spec.spacing<<" dt="<<spec.dt<<" steps="<<spec.steps<<" source_hash="<<original_hash<<'\n';
        std::ofstream metadata(output/"experiment.json");metadata.exceptions(std::ios::badbit|std::ios::failbit);
        metadata<<std::setprecision(17)<<"{\n  \"device\":\""<<device.name<<"\",\n  \"grid\":["<<spec.nx<<','<<spec.ny<<','<<spec.nz
            <<"],\n  \"spacing_m\":"<<spec.spacing<<",\n  \"dt_s\":"<<spec.dt<<",\n  \"steps\":"<<spec.steps
            <<",\n  \"vp_m_s\":"<<spec.vp<<",\n  \"vs_m_s\":"<<spec.vs<<",\n  \"density_kg_m3\":"<<spec.density
            <<",\n  \"source_frequency_hz\":"<<spec.frequency<<",\n  \"source_delay_s\":"<<spec.delay
            <<",\n  \"source_rate_pa_s\":"<<spec.rate<<",\n  \"source_plane_index\":"<<spec.source_x
            <<",\n  \"receiver_indices\":["<<spec.receiver_x[0]<<','<<spec.receiver_x[1]<<','<<spec.receiver_x[2]
            <<"],\n  \"receiver_distances_m\":[200,400,600],\n  \"receiver_distances_note\":\"offset from integer X index 256; P source at x=2560m, XYHalf S source at x=2565m\",\n  \"p_source_x_m\":2560,\n  \"s_source_x_m\":2565,\n  \"p_receiver_distances_m\":[200,400,600],\n  \"s_receiver_distances_m\":[195,395,595],\n  \"planarity_check\":\"all physical transverse rows of all nine fields, bitwise\",\n  \"source_float_hash_fnv1a_u32\":\""<<original_hash
            <<"\",\n  \"boundary\":\"periodic test halos; no CPML/free surface; direct-wave time window\",\n  \"runs\":[\n";
        bool first=true;
        for(bool shear:{false,true}){spec.shear=shear;
            for(bool reference:{false,true}){
                const std::string name=std::string(reference?"v2_":"wave3d_")+(shear?"s":"p");
                const auto result=reference?matched_dispersion::run_v2(spec,source):matched_dispersion::run_wave3d(spec,source);
                require(source_hash(source)==original_hash,"A backend changed the shared source sequence");
                require(result.planar_exact,"A backend lost the common plane-wave model");save_record(output/(name+".csv"),spec,result);
                if(!first)metadata<<",\n";first=false;
                metadata<<"    {\"name\":\""<<name<<"\",\"seconds\":"<<result.seconds<<",\"device_bytes\":"<<result.device_bytes<<",\"planar_exact\":true}";
                metadata.flush();std::cout<<name<<": seconds="<<result.seconds<<" GPU bytes="<<result.device_bytes<<" common source verified, planar bits exact\n"<<std::flush;
            }
        }
        metadata<<"\n  ]\n}\n";
        std::ofstream source_out(output/"source.csv");source_out.exceptions(std::ios::badbit|std::ios::failbit);
        source_out<<std::setprecision(17)<<"time_s,stress_increment_pa\n";
        for(int n=0;n<spec.steps;++n)source_out<<n*spec.dt<<','<<source[n]<<'\n';
        std::cout<<"Matched experiment completed; raw traces and source saved to "<<output.u8string()<<'\n';return 0;
    }catch(const std::exception& error){std::cerr<<"Matched dispersion: "<<error.what()<<'\n';return 1;}
}
