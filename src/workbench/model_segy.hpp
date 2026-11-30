#pragma once
#include "model.hpp"
#include <memory>

namespace workbench {
// SEG-Y 2.1 envelope with the explicitly documented Wave3D elastic-model
// profile. This is separate from the particle-velocity seismogram codec.
Model read_model_segy(const std::filesystem::path&,const Config& import_settings);
void write_model_segy(const std::filesystem::path&,const Model&);

// An exclusive conversion directory is removed on failure/cancellation/stale
// completion. Retained files back model_path and saved run configurations.
struct ConvertedSegyModel {
    std::shared_ptr<Model> model;
    std::filesystem::path s3dm_path;
    ConvertedSegyModel()=default;
    ConvertedSegyModel(const ConvertedSegyModel&)=delete;
    ConvertedSegyModel& operator=(const ConvertedSegyModel&)=delete;
    ConvertedSegyModel(ConvertedSegyModel&&)noexcept;
    ~ConvertedSegyModel();
    void retain()noexcept{retained_=true;}
private:
    std::filesystem::path directory_;
    bool retained_=false;
    friend ConvertedSegyModel convert_model_segy(const std::filesystem::path&,const Config&,const std::filesystem::path&);
};
ConvertedSegyModel convert_model_segy(const std::filesystem::path&,const Config&,
                                    const std::filesystem::path& cache_root={});
}
