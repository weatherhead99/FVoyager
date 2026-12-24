#pragma once
// Image Math: numpy-like expressions over images (docs/DESIGN.md §7, "Image
// Math"). An expression such as `flat1 - flat2`, `(A - B) / 2` or
// `raw - mean(raw, axis=1)` is parsed here, its inputs resolved to frames,
// and evaluated pixel by pixel (ExprTk) per layer, with numpy-style
// broadcasting and reductions computed first.

#include "fv/core/Frame.h"
#include "fv/core/Metadata.h"
#include "fv/core/export.h"

#include <cstddef>
#include <functional>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace fv::math {

/// What went wrong, with where in the expression (characters [begin, end)
/// of the text typed; begin == end: no particular place).
class FV_CORE_EXPORT MathError : public std::runtime_error {
public:
    explicit MathError(const std::string& message, std::size_t begin = 0, std::size_t end = 0);
    std::size_t begin() const { return begin_; }
    std::size_t end() const { return end_; }

private:
    std::size_t begin_;
    std::size_t end_;
};

// --- Tokens: for highlighting and completion as well as parsing -----------

enum class TokenKind {
    Space,
    Number,       ///< 2, 6e4, .5
    Operator,     ///< + - * / // % ** ^ == != < <= > >= & | ~ and or not
    Open,         ///< (
    Close,        ///< )
    Comma,
    Input,        ///< an identifier naming an input (a target, or a label)
    QuotedInput,  ///< `any name` (text: without the backquotes)
    Header,       ///< .KEYWORD after an input (text: the keyword)
    Function,     ///< an element-wise function before '(' (sqrt, where, min…)
    Reduction,    ///< a reduction before '(' (mean, median, nanstd…)
    Constant,     ///< nan, inf, pi
    Keyword,      ///< a named argument before '=' (axis, ddof)
    Assign,       ///< the '=' of a named argument
    String,       ///< 'x' or "x" (text: without the quotes)
    SelectOpen,   ///< the '[' of a layer selector, flat1['AMPE']
    SelectClose,  ///< its ']'
    Error,        ///< not understood (text: why)
};

struct Token {
    static constexpr std::size_t npos = static_cast<std::size_t>(-1);
    TokenKind kind = TokenKind::Error;
    std::size_t begin = 0;   ///< characters [begin, end) of the expression
    std::size_t end = 0;
    std::string text;        ///< the name, keyword or number as typed; for Error, the message
    std::size_t partner = npos;   ///< Open/Close, SelectOpen/SelectClose: the matching bracket's index, npos if none
};

/// The expression's tokens, spaces included; never throws (what is not
/// understood comes back as Error tokens).
FV_CORE_EXPORT std::vector<Token> tokenize(std::string_view expression);

/// A function the expressions know, for completion and help.
struct FunctionInfo {
    std::string name;
    std::string signature;   ///< e.g. "mean(x, axis=None)"
    std::string help;        ///< one line
    bool reduction = false;
};
FV_CORE_EXPORT const std::vector<FunctionInfo>& functions();
/// nan, inf, pi.
FV_CORE_EXPORT const std::vector<std::string>& constants();

// --- Inputs ---------------------------------------------------------------

/// An input of an expression: a free identifier (or backquoted name), with
/// the header keywords read from it (`flat1.EXPTIME`).
struct Input {
    std::string label;
    std::size_t begin = 0;   ///< its first use
    std::size_t end = 0;
    std::vector<std::string> keywords;
    std::vector<std::string> layers;   ///< layers picked from it (`flat1['AMPE']`)
};

/// The expression's inputs in order of first use. Throws MathError if the
/// expression does not parse.
FV_CORE_EXPORT std::vector<Input> inputs(std::string_view expression);

/// `name` as an expression writes it: as is if it reads as one input,
/// else in backquotes (`flat_001[AMPE]`, a function's name such as `mean`);
/// empty if it cannot be written (it contains a backquote).
FV_CORE_EXPORT std::string quoteName(const std::string& name);

/// `expression` with every use of the input `from` (as a name or in
/// backquotes, header values included) written as `to`; nullopt if `to`
/// cannot be written (see quoteName). Spaces and the rest are kept.
FV_CORE_EXPORT std::optional<std::string> renameInput(const std::string& expression, const std::string& from,
                                                      const std::string& to);

// --- Evaluation -----------------------------------------------------------

enum class ResultType { Float32, Float64 };

/// An image an input is bound to.
struct Operand {
    Frame frame;   ///< layers with pixels here (documents)
    /// The primary header of a layer's file, for header values a layer's own
    /// header lacks; unset: read from the layer's source file, if any.
    std::function<std::optional<Metadata>(const Layer&)> primary;
};

/// Finds the image called `name` (a target, or the open file by its Python
/// name); nullopt if there is none.
using Resolver = std::function<std::optional<Operand>(const std::string& name)>;

struct Request {
    std::string expression;
    /// Label -> name: an input's explicit binding. An input without one is
    /// looked up by its own label.
    std::map<std::string, std::string> bindings;
    ResultType type = ResultType::Float32;
};

struct LayerPlan {
    std::string name;
    std::size_t width = 0;
    std::size_t height = 0;
    std::size_t planes = 1;
};

/// What a request will give, worked out without computing it.
struct FV_CORE_EXPORT Plan {
    std::vector<std::string> names;   ///< per input (inputs() order): the image it is bound to
    std::string reference;            ///< the image whose layers the result follows
    std::vector<LayerPlan> layers;
    std::vector<std::string> notes;   ///< e.g. layers left out
    ResultType type = ResultType::Float32;
    /// e.g. "2 layers, 2048 × 4096, float32".
    std::string summary() const;
};

/// Parses the expression, resolves its inputs, matches their layers and
/// checks the shapes. Throws MathError.
FV_CORE_EXPORT Plan plan(const Request& request, const Resolver& resolve);

struct Result {
    /// One layer per matched layer of the reference image, placed as it is
    /// (as given, with its crop, readout and label), with its header.
    Frame frame;
    Plan plan;
};

/// Computes the expression. Throws MathError.
FV_CORE_EXPORT Result evaluate(const Request& request, const Resolver& resolve);

} // namespace fv::math
