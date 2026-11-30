#pragma once
#include "wave3d/cuda/forward_session.hpp"
#include <memory>

namespace wave3d {
// A small fixed case demonstrates the backend without implying that the model
// editor already configures arbitrary production runs.
class SolverDemo {
public:
    SolverDemo();
    cuda::CudaForwardSession& session() { return *session_; }
private:
    std::unique_ptr<cuda::CudaForwardSession> session_;
};
}
