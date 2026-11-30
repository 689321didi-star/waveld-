#pragma once
#include "wave3d/cuda/elastic_propagator.hpp"
#include <array>
#include <cstdint>

namespace wave3d {
struct WavefieldFiniteResult {
    bool finite=true;
    // Node indices in the physical+absorbing display domain (halo excluded).
    std::array<int,3> domain_index{};
};
// CUDA only: no GL context, target, registration, texture, or amplitude maximum.
// Quantity 3 checks collocated |V|, including Vx/Vy/Vz; 4 checks pressure.
class WavefieldFiniteCheck {
public:
    WavefieldFiniteCheck()=default;
    ~WavefieldFiniteCheck();
    WavefieldFiniteCheck(const WavefieldFiniteCheck&)=delete;
    WavefieldFiniteCheck& operator=(const WavefieldFiniteCheck&)=delete;
    WavefieldFiniteResult check(const cuda::DeviceElasticWavefieldConstView&,int quantity);
    std::uint64_t checks()const noexcept{return checks_;}
private:
    unsigned int* result_=nullptr;
    std::uint64_t checks_=0;
};
}
