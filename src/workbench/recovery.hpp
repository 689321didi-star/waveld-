#pragma once
#include <cstdint>
#include <filesystem>
#include <utility>

namespace workbench {
// An uncommitted backup belongs to its worker transaction. Only the owning
// controller may retain it at the irreversible CUDA/session release boundary.
class RecoveryPlan {
    std::filesystem::path path_;
    std::uint64_t revision_=0;
    std::uint64_t lock_token_=0;
    std::size_t samples_=0;
    const void* owner_=nullptr;
    std::filesystem::path lock_path_;
    bool keep_=false,owned_file_=false;
    friend class Controller;
    void discard()noexcept;
public:
    RecoveryPlan()=default;
    ~RecoveryPlan(){discard();}
    RecoveryPlan(const RecoveryPlan&)=delete;
    RecoveryPlan& operator=(const RecoveryPlan&)=delete;
    RecoveryPlan(RecoveryPlan&& other)noexcept
        :path_(std::move(other.path_)),revision_(other.revision_),lock_token_(other.lock_token_),samples_(other.samples_),owner_(other.owner_),lock_path_(std::move(other.lock_path_)),keep_(other.keep_),owned_file_(other.owned_file_){other.path_.clear();other.lock_path_.clear();}
    RecoveryPlan& operator=(RecoveryPlan&& other)noexcept{
        if(this!=&other){discard();path_=std::move(other.path_);revision_=other.revision_;lock_token_=other.lock_token_;samples_=other.samples_;owner_=other.owner_;lock_path_=std::move(other.lock_path_);keep_=other.keep_;owned_file_=other.owned_file_;other.path_.clear();other.lock_path_.clear();}return *this;
    }
    const std::filesystem::path& path()const noexcept{return path_;}
    explicit operator bool()const noexcept{return !path_.empty();}
};
} // namespace workbench
