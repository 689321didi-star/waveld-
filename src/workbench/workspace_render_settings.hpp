#pragma once
#include "workspace_view_geometry.hpp"
#include <array>

namespace workbench {
// Presentation preferences only. Indices are WorkspaceView identities, never slots.
struct WorkspaceRenderSettings {
    bool workspace=true;
    std::array<bool,4> views{{true,true,true,true}};
    bool enabled(WorkspaceView id)const{return workspace&&views[std::size_t(id)];}
};
}
