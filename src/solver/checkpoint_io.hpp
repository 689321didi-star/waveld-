#pragma once
#include <array>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <stdexcept>

namespace wave3d::cuda::checkpoint_detail {
// SHA-256, FIPS 180-4. Streamed identity of exact input bits, not struct padding.
class Sha256 {
    std::array<std::uint32_t,8> h_{0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19};
    std::array<unsigned char,64> block_{};std::size_t used_=0;std::uint64_t bytes_=0;
    static std::uint32_t rotate(std::uint32_t x,int n){return (x>>n)|(x<<(32-n));}
    void compress(){
        static constexpr std::uint32_t k[64]={
            0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
            0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
            0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
            0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
            0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
            0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
            0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
            0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2};
        std::uint32_t w[64]{};for(int i=0;i<16;++i)for(int j=0;j<4;++j)w[i]=(w[i]<<8)|block_[4*i+j];
        for(int i=16;i<64;++i){const auto a=w[i-15],b=w[i-2];w[i]=w[i-16]+(rotate(a,7)^rotate(a,18)^(a>>3))+w[i-7]+(rotate(b,17)^rotate(b,19)^(b>>10));}
        auto a=h_[0],b=h_[1],c=h_[2],d=h_[3],e=h_[4],f=h_[5],g=h_[6],h=h_[7];
        for(int i=0;i<64;++i){const auto t=h+(rotate(e,6)^rotate(e,11)^rotate(e,25))+((e&f)^(~e&g))+k[i]+w[i];const auto u=(rotate(a,2)^rotate(a,13)^rotate(a,22))+((a&b)^(a&c)^(b&c));h=g;g=f;f=e;e=d+t;d=c;c=b;b=a;a=t+u;}
        h_[0]+=a;h_[1]+=b;h_[2]+=c;h_[3]+=d;h_[4]+=e;h_[5]+=f;h_[6]+=g;h_[7]+=h;
    }
public:
    void add(const void* input,std::size_t size){auto* p=static_cast<const unsigned char*>(input);bytes_+=size;while(size){const auto n=std::min(size,64-used_);std::memcpy(block_.data()+used_,p,n);used_+=n;p+=n;size-=n;if(used_==64){compress();used_=0;}}}
    std::array<unsigned char,32> finish(){const auto bits=bytes_*8;const unsigned char marker=0x80,zero=0;add(&marker,1);while(used_!=56)add(&zero,1);unsigned char tail[8]{};for(int i=0;i<8;++i)tail[7-i]=static_cast<unsigned char>(bits>>(8*i));add(tail,8);std::array<unsigned char,32> out{};for(int i=0;i<8;++i)for(int j=0;j<4;++j)out[4*i+j]=static_cast<unsigned char>(h_[i]>>(24-8*j));return out;}
};
class Crc32 {
    std::uint32_t state_=0xffffffffu;
public:
    void add(const void* input,std::size_t size){const auto* p=static_cast<const unsigned char*>(input);for(std::size_t i=0;i<size;++i){state_^=p[i];for(int k=0;k<8;++k)state_=(state_>>1)^((state_&1)?0xedb88320u:0);}}
    std::uint32_t value()const{return state_^0xffffffffu;}
};
inline void put(unsigned char* p,std::uint64_t value,int width){for(int i=0;i<width;++i)p[i]=static_cast<unsigned char>(value>>(8*i));}
inline std::uint64_t get(const unsigned char* p,int width){std::uint64_t value=0;for(int i=width-1;i>=0;--i)value=(value<<8)|p[i];return value;}
inline std::uint64_t bits(double value){std::uint64_t result;std::memcpy(&result,&value,8);return result;}
inline void native_format(){const std::uint32_t one=1;if(*reinterpret_cast<const unsigned char*>(&one)!=1||sizeof(float)!=4||sizeof(double)!=8)throw std::runtime_error("Checkpoint v1 requires IEEE little-endian host");}
}
