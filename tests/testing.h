#pragma once
// Minimal test helpers: CHECK macros that count failures, so each test file
// is a plain executable returning non-zero on failure (run by ctest).

#include <cmath>
#include <exception>
#include <iostream>
#include <string>

namespace fv::test {

inline int& failureCount() {
    static int count = 0;
    return count;
}

inline void fail(const char* file, int line, const std::string& what) {
    ++failureCount();
    std::cerr << file << ":" << line << ": FAILED: " << what << "\n";
}

/// Runs one test function, catching exceptions as failures.
template <typename Fn>
void run(const char* name, Fn&& fn) {
    const int before = failureCount();
    try {
        fn();
    } catch (const std::exception& e) {
        fail(name, 0, std::string("unexpected exception: ") + e.what());
    }
    std::cout << (failureCount() == before ? "[ ok ] " : "[FAIL] ") << name << "\n";
}

inline int report() {
    if (failureCount() == 0) {
        std::cout << "all tests passed\n";
        return 0;
    }
    std::cerr << failureCount() << " check(s) failed\n";
    return 1;
}

} // namespace fv::test

#define FV_CHECK(cond)                                                       \
    do {                                                                     \
        if (!(cond)) ::fv::test::fail(__FILE__, __LINE__, #cond);            \
    } while (0)

#define FV_CHECK_NEAR(a, b, tol)                                                                        \
    do {                                                                                                \
        const double fv_a_ = static_cast<double>(a), fv_b_ = static_cast<double>(b);                    \
        if (!(std::abs(fv_a_ - fv_b_) <= (tol)))                                                        \
            ::fv::test::fail(__FILE__, __LINE__,                                                        \
                             std::string(#a " ~= " #b ": ") + std::to_string(fv_a_) + " vs " +           \
                                 std::to_string(fv_b_));                                                \
    } while (0)

#define FV_CHECK_THROWS(expr, ExceptionType)                                              \
    do {                                                                                  \
        bool fv_thrown_ = false;                                                          \
        try {                                                                             \
            (void)(expr);                                                                 \
        } catch (const ExceptionType&) {                                                  \
            fv_thrown_ = true;                                                            \
        }                                                                                 \
        if (!fv_thrown_) ::fv::test::fail(__FILE__, __LINE__, #expr " did not throw " #ExceptionType); \
    } while (0)
