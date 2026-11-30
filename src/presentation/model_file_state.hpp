#pragma once
#include <array>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>

namespace wave3d::ui {
struct ModelPageInfo {
    struct Material {
        std::size_t samples=0;
        bool range_ready=false,finite=true;
        double minimum=0,maximum=0;
    };
    std::string name;
    std::filesystem::path path;
    std::array<std::size_t,3> nodes{};
    std::size_t expected_samples=0;
    std::array<float,3> spacing{};
    std::array<Material,3> materials{};
};
// UI-thread state. Pending selection and genuinely loaded metadata are separate.
// Backend callbacks identify their import generation; old results are ignored.
struct ModelFileState {
    enum class Status { Idle,Selected,Importing,Loaded,Failed };
    enum class Check { Pending,Passed,Problem };
    struct Hooks {
        std::function<std::filesystem::path()> browse;
        std::function<void(const std::filesystem::path&,std::uint64_t)> import_model;
        std::function<void()> clear,properties;
        std::function<void(bool,int)> boundary;
    } hooks;
    std::filesystem::path path;
    std::optional<ModelPageInfo> current;
    Status status=Status::Idle;
    std::string reason,check_message;
    std::uint64_t generation=0;
    bool simulation_locked=false,external_busy=false,show_details=false,range_busy=false;
    bool free_top=true,allocated_valid=false;
    int cpml=12,cpml_min=1,cpml_max=64;
    Check check=Check::Pending;
    std::array<std::size_t,3> allocated{};

    bool busy()const{return status==Status::Importing||external_busy;}
    bool editable()const{return !busy()&&!simulation_locked;}
    bool can_import()const{return editable()&&!path.empty()&&bool(hooks.import_model);}
    bool can_clear()const{return editable()&&(!path.empty()||current.has_value())&&bool(hooks.clear);}
    bool select(std::filesystem::path selected){
        if(selected.empty()||!editable())return false;
        path=std::move(selected);++generation;status=Status::Selected;reason.clear();return true;
    }
    void request_import(){
        if(!can_import())return;
        const auto token=++generation;status=Status::Importing;reason.clear();
        try{hooks.import_model(path,token);}catch(const std::exception& e){fail_import(token,e.what());}
    }
    void fail_import(std::uint64_t token,std::string error){
        if(token!=generation||status!=Status::Importing)return;
        status=Status::Failed;reason=std::move(error);
    }
    // Publish only after the backend has committed the complete candidate.
    bool finish_import(std::uint64_t token,ModelPageInfo info){
        if(token!=generation||status!=Status::Importing)return false;
        current=std::move(info);status=Status::Loaded;reason.clear();check=Check::Pending;return true;
    }
    void set_current(std::optional<ModelPageInfo> info){
        current=std::move(info);show_details=false;range_busy=false;allocated_valid=false;check=Check::Pending;
        if(status!=Status::Importing&&status!=Status::Failed)status=path.empty()?(current?Status::Loaded:Status::Idle):Status::Selected;
    }
    void clear(){
        ++generation;path.clear();current.reset();status=Status::Idle;reason.clear();
        show_details=range_busy=allocated_valid=false;check=Check::Pending;check_message.clear();allocated={};
    }
    std::string message()const{
        const auto pending=path.filename().u8string();
        if(status==Status::Importing)return std::string(u8"正在导入 ")+pending+u8"…";
        if(status==Status::Failed)return pending+u8" 导入失败："+reason+(current?std::string(u8"；当前仍为 ")+current->name:std::string{});
        if(status==Status::Selected)return current?pending+u8" 待导入；当前模型："+current->name:std::string(u8"已选择，待导入");
        if(current)return std::string(u8"已加载 ")+current->name;
        return u8"未选择模型文件";
    }
};
} // namespace wave3d::ui
