#pragma once

#include "fv/core/export.h"

#include <string>
#include <vector>

namespace fv {

struct ComponentVersion {
    std::string name;
    std::string version;
};

/// FVoyager version from git tags, e.g. "0.1.0" or "0.1.0.post3+gabc1234".
FV_CORE_EXPORT std::string version();

/// Versions of the libraries fvcore is built against (Qt, DIPlib, CFITSIO,
/// HDF5, ZeroMQ, Protobuf, Python).
FV_CORE_EXPORT std::vector<ComponentVersion> coreComponentVersions();

/// Exercises each core dependency once, entirely in memory (no files, no
/// network). Returns an empty string on success, otherwise a description of
/// every failure.
FV_CORE_EXPORT std::string selfTest();

} // namespace fv
