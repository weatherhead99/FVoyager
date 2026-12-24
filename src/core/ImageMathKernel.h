#pragma once
// Internal: one compiled ExprTk expression (ImageMathKernel.cpp), kept apart
// so that only that file pays for ExprTk's long compile. Not installed.

#include <cstddef>
#include <memory>
#include <string>

namespace fv::math::detail {

/// An element-wise expression over scalar variables v0, v1, … (set them,
/// then call value()). Not for sharing between threads: each thread
/// compiles its own.
class Kernel {
public:
    /// Throws std::runtime_error with ExprTk's message if `text` does not compile.
    Kernel(const std::string& text, std::size_t variables);
    ~Kernel();
    Kernel(const Kernel&) = delete;
    Kernel& operator=(const Kernel&) = delete;

    double& variable(std::size_t i);
    double value();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace fv::math::detail
