#pragma once

#include "fv/core/BuildInfo.h"
#include "fv/ui/export.h"

#include <vector>

namespace fv::ui {

/// Core component versions plus the GUI-only ones (Qwt).
FV_UI_EXPORT std::vector<ComponentVersion> allComponentVersions();

} // namespace fv::ui
