#pragma once
// Internal: parsing a whole string as a double, independent of the locale.
// Not installed.
//
// std::from_chars for floating point is missing from Apple's libc++ (it
// came late to libc++, and Xcode lags behind it), so there this falls back
// to strtod_l in the "C" locale (_strtod_l on Windows), made to accept what
// from_chars accepts: no leading whitespace, no '+', no hexadecimal.

#include <charconv>
#include <string_view>
#include <system_error>

#if !defined(FV_PARSE_NUMBER_STRTOD) && \
    !((defined(__cpp_lib_to_chars) && __cpp_lib_to_chars >= 201611L) || defined(_MSC_VER))
#define FV_PARSE_NUMBER_STRTOD 1
#endif

#if FV_PARSE_NUMBER_STRTOD
#include <cctype>
#include <cerrno>
#include <clocale>
#include <cstdlib>
#include <string>
#if defined(__APPLE__)
#include <xlocale.h>
#else
#include <locale.h>
#endif
#endif

namespace fv::detail {

/// The whole of `text` as a double (decimal, with an optional exponent, or
/// inf/nan). False, leaving `out` alone, for anything else, including a
/// leading '+' or whitespace and values out of range.
inline bool parseDouble(std::string_view text, double& out) {
#if FV_PARSE_NUMBER_STRTOD
    if (text.empty()) return false;
    const unsigned char first = static_cast<unsigned char>(text.front());
    if (first == '+' || std::isspace(first)) return false;
    for (char c : text)
        if (c == 'x' || c == 'X') return false;   // strtod reads hex; from_chars does not
    const std::string s(text);                    // strtod needs the terminating NUL
    char* end = nullptr;
    errno = 0;
#if defined(_WIN32)
    // The CRT's names for the same thing (the tests force this path on
    // every platform, MSVC included).
    static const _locale_t c_locale = _create_locale(LC_ALL, "C");
    const double value = _strtod_l(s.c_str(), &end, c_locale);
#else
    static const locale_t c_locale = newlocale(LC_ALL_MASK, "C", static_cast<locale_t>(nullptr));
    const double value = strtod_l(s.c_str(), &end, c_locale);
#endif
    if (end != s.c_str() + s.size() || errno == ERANGE) return false;
    out = value;
    return true;
#else
    double value = 0.0;
    const auto [ptr, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (ec != std::errc{} || ptr != text.data() + text.size()) return false;
    out = value;
    return true;
#endif
}

} // namespace fv::detail
