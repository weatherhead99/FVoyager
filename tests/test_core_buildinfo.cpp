// Minimal dependency-free test: verifies fvcore links, reports versions and
// that every core dependency works in memory. A test framework can replace
// this once there is real logic to test.

#include "fv/core/BuildInfo.h"

#include <iostream>

int main() {
    int failures = 0;

    if (fv::version().empty()) {
        std::cerr << "fv::version() is empty\n";
        ++failures;
    }

    for (const auto& [name, version] : fv::coreComponentVersions()) {
        std::cout << name << ": " << version << "\n";
        if (version.empty()) {
            std::cerr << "empty version for " << name << "\n";
            ++failures;
        }
    }

    if (const std::string errors = fv::selfTest(); !errors.empty()) {
        std::cerr << "selfTest failed:\n" << errors;
        ++failures;
    }

    return failures == 0 ? 0 : 1;
}
