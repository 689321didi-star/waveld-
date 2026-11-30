#include "workbench/vti_stream.hpp"
#include <iostream>
#include <sstream>

namespace {
void check(bool ok,const char* message){if(!ok)throw std::runtime_error(message);}
std::uint64_t little(const std::string& bytes,std::size_t at,int count){
    check(at+count<=bytes.size(),"Truncated VTI block");std::uint64_t value=0;
    for(int i=0;i<count;++i)value|=std::uint64_t(static_cast<unsigned char>(bytes[at+i]))<<(8*i);
    return value;
}
template<class F>void rejects(F f){bool failed=false;try{f();}catch(const std::exception&){failed=true;}check(failed,"Invalid VTI request accepted");}
}
int main(){try{
    const wave3d::Grid3D g{2,3,2,12.5,10,7.5,6,{0,0},{0,0},{0,0}};
    const char* names[]{"Vx","Vy","Vz","Sxx","Syy","Szz","Sxy","Sxz","Syz"};
    std::ostringstream out(std::ios::binary);std::size_t calls=0;
    workbench::write_appended_vti(out,g,names,9,[&](int c,std::size_t z,std::vector<float>& plane){
        check(plane.size()==6,"Writer did not bound staging to one XY plane");++calls;
        for(std::size_t y=0;y<3;++y)for(std::size_t x=0;x<2;++x)plane[x+2*y]=float(1000*c+100*z+10*y+x)+1.25f;
    },.123456789012345,.25);
    const auto data=out.str();const auto marker=data.find("<AppendedData encoding=\"raw\">_");
    check(marker!=std::string::npos,"Missing raw appended marker");
    const auto start=data.find('_',marker)+1;
    check(data.find("header_type=\"UInt64\"")!=std::string::npos&&data.find("byte_order=\"LittleEndian\"")!=std::string::npos,"Missing storage metadata");
    check(data.find("WholeExtent=\"0 1 0 2 0 1\"")!=std::string::npos&&data.find("Spacing=\"12.5 10 7.5\"")!=std::string::npos,"Incorrect physical domain");
    check(data.find("0.123456789012345")!=std::string::npos&&data.find(">0.25</DataArray>")!=std::string::npos,"Lost field clocks");
    check(calls==18,"Writer did not stream each component one plane at a time");
    for(std::size_t c=0;c<9;++c){
        const auto offset=56*c;
        check(data.substr(0,marker).find("offset=\""+std::to_string(offset)+"\"")!=std::string::npos,"Incorrect declared appended offset");
        check(little(data,start+offset,8)==48,"Incorrect UInt64 block length");
        for(std::size_t z=0;z<2;++z)for(std::size_t y=0;y<3;++y)for(std::size_t x=0;x<2;++x){
            const auto bits=std::uint32_t(little(data,start+offset+8+4*(x+2*(y+3*z)),4));float value;std::memcpy(&value,&bits,4);
            check(value==float(1000*c+100*z+10*y+x)+1.25f,"Decoded value or X-fastest plane order differs");
        }
    }
    check(little(data,start+8,4)==0x3fa00000,"First sample is not little-endian IEEE float32 1.25");
    check(data.substr(start+9*56)=="</AppendedData>\n</VTKFile>\n","Unexpected trailing or missing payload bytes");
    rejects([&]{std::ostringstream target;workbench::write_appended_vti(target,g,names,9,[](int,std::size_t,std::vector<float>& p){p.clear();});});
    rejects([&]{std::ostringstream target;workbench::write_appended_vti(target,g,names,1,[](int,std::size_t,std::vector<float>& p){p[0]=std::numeric_limits<float>::infinity();});});
    auto overflow=g;overflow.nx=std::numeric_limits<std::size_t>::max();
    rejects([&]{std::ostringstream target;workbench::write_appended_vti(target,overflow,names,1,{});});
    std::cout<<"PASS UInt64 appended VTI: independent byte decode, axes, clocks, streaming and invalid input\n";return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
