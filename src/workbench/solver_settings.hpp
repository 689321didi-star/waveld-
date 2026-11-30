#pragma once
#include <string>
#include <vector>
#include <cstdint>
#include <tuple>

namespace workbench {
// A planning request, never an executable multi-device session.
struct PartitionRequest {
    int axis=-1;
    std::vector<std::string> devices;
    std::vector<std::uint64_t> cuts;
    std::string identity;
    bool manual=false;
    friend bool operator==(const PartitionRequest& a,const PartitionRequest& b){return std::tie(a.axis,a.devices,a.cuts,a.identity,a.manual)==std::tie(b.axis,b.devices,b.cuts,b.identity,b.manual);}
};
struct SolverSettings {
    bool duration_enabled=false,multiple=false;
    double duration_s=.5,cfl_safety=.85;
    std::string device_id;
    PartitionRequest partition;
    friend bool operator==(const SolverSettings& a,const SolverSettings& b){return std::tie(a.duration_enabled,a.multiple,a.duration_s,a.cfl_safety,a.device_id)==std::tie(b.duration_enabled,b.multiple,b.duration_s,b.cfl_safety,b.device_id)&&a.partition==b.partition;}
    friend bool operator!=(const SolverSettings& a,const SolverSettings& b){return !(a==b);}
};
}
