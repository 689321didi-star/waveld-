#pragma once

// Private to the two propagation translation units. Source injection, receiver
// interpolation, host CPML preparation and public time/coordinate types do not
// use this alias. The production library never defines the experimental flag.
namespace wave3d::cuda {
#if defined(WAVE3D_EXPERIMENTAL_FP32_PROPAGATION) && WAVE3D_EXPERIMENTAL_FP32_PROPAGATION
using PropagationReal = float;
#else
using PropagationReal = double;
#endif
}
