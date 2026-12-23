// fv::detail::parseDouble (src/core/ParseNumber.h). Built with the strtod_l
// fallback forced on, the one Apple's libc++ uses, so it is tested on every
// platform; where std::from_chars reads doubles, the two must agree.

#define FV_PARSE_NUMBER_STRTOD 1
#include "ParseNumber.h"

#include "testing.h"

#include <charconv>
#include <clocale>
#include <cmath>
#include <optional>
#include <string>
#include <string_view>

namespace {

using fv::detail::parseDouble;

std::optional<double> parse(std::string_view text) {
    double value = -12345.0;
    if (!parseDouble(text, value)) {
        if (value != -12345.0) fv::test::fail(__FILE__, __LINE__, "output changed on failure");
        return std::nullopt;
    }
    return value;
}

void testAccepted() {
    FV_CHECK(parse("0") == 0.0);
    FV_CHECK(parse("42") == 42.0);
    FV_CHECK(parse("-3.5") == -3.5);
    FV_CHECK(parse("1.5E+03") == 1500.0);
    FV_CHECK(parse("2.5e-3") == 0.0025);
    FV_CHECK(parse(".5") == 0.5);
    FV_CHECK(parse("5.") == 5.0);
    FV_CHECK(parse("123456789.125") == 123456789.125);
    const auto inf = parse("inf");
    FV_CHECK(inf && std::isinf(*inf));
    const auto nan = parse("nan");
    FV_CHECK(nan && std::isnan(*nan));
}

void testRejected() {
    for (const char* text : {"", " 1", "1 ", "+1", "1.0D3", "0x10", "1e", "abc", "1,5", "--1", "1e999"})
        if (parse(text)) fv::test::fail(__FILE__, __LINE__, std::string("accepted \"") + text + "\"");
}

void testLocaleIndependent() {
    // A locale with a decimal comma must not change what is read.
    for (const char* name : {"de_DE.UTF-8", "fr_FR.UTF-8", "de_DE", "fr_FR"}) {
        if (!std::setlocale(LC_ALL, name)) continue;
        FV_CHECK(parse("1.25") == 1.25);
        FV_CHECK(!parse("1,25"));
        std::setlocale(LC_ALL, "C");
        return;
    }
    std::cout << "(no decimal-comma locale installed; locale check skipped)\n";
}

#if defined(__cpp_lib_to_chars) && __cpp_lib_to_chars >= 201611L
void testAgreesWithFromChars() {
    for (const char* text : {"0", "-0", "1", "3.14159", "6.02214076e23", "1e-300", "-2.5E-7", "1e308",
                             "0.1", "123.456e-2", "9007199254740993"}) {
        const std::string_view s(text);
        double expected = 0.0;
        const auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), expected);
        const auto got = parse(s);
        FV_CHECK(ec == std::errc{} && ptr == s.data() + s.size());
        if (!got || *got != expected)
            fv::test::fail(__FILE__, __LINE__, std::string("disagrees with from_chars on ") + text);
    }
}
#endif

} // namespace

int main() {
    fv::test::run("parse number: accepted", testAccepted);
    fv::test::run("parse number: rejected", testRejected);
    fv::test::run("parse number: locale", testLocaleIndependent);
#if defined(__cpp_lib_to_chars) && __cpp_lib_to_chars >= 201611L
    fv::test::run("parse number: agrees with from_chars", testAgreesWithFromChars);
#endif
    return fv::test::report();
}
