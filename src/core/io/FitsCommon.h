#pragma once
// Helpers shared by the CFITSIO-based readers (private to fvcore).

#include "fv/core/io/FitsFile.h"

#include <fitsio.h>

#include <mutex>
#include <optional>
#include <string>

namespace fv::io::detail {

/// Held around every call into CFITSIO when it was built without thread
/// safety (fits_is_reentrant() is 0: Conan's default, for one), since files
/// are read on worker threads too. Reentrant builds (most distributions')
/// take no lock.
class LibraryGuard {
public:
    LibraryGuard() {
        static const bool reentrant = fits_is_reentrant() != 0;
        if (!reentrant) lock_.emplace(mutex());
    }

private:
    static std::recursive_mutex& mutex() {
        static std::recursive_mutex m;
        return m;
    }
    std::optional<std::lock_guard<std::recursive_mutex>> lock_;
};

/// Throws FitsError with CFITSIO's message stack if status is non-zero.
inline void check(int status, const std::string& context) {
    if (status == 0) return;
    char text[FLEN_STATUS] = {};
    fits_get_errstatus(status, text);
    std::string message = context + ": " + text;
    char detail[FLEN_ERRMSG] = {};
    while (fits_read_errmsg(detail)) {
        message += "\n  ";
        message += detail;
    }
    throw FitsError(message, status);
}

inline std::string trim(const char* s) {
    std::string str(s);
    const auto first = str.find_first_not_of(' ');
    if (first == std::string::npos) return {};
    const auto last = str.find_last_not_of(' ');
    return str.substr(first, last - first + 1);
}

} // namespace fv::io::detail
