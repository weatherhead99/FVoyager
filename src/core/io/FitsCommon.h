#pragma once
// Helpers shared by the CFITSIO-based readers (private to fvcore).

#include "fv/core/io/FitsFile.h"

#include <fitsio.h>

#include <string>

namespace fv::io::detail {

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
