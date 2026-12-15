#include "fv/ui/BuildInfo.h"

#include <qwt_global.h>

namespace fv::ui {

std::vector<ComponentVersion> allComponentVersions() {
    auto versions = coreComponentVersions();
    versions.push_back({"Qwt", QWT_VERSION_STR});
    return versions;
}

} // namespace fv::ui
