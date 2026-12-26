#include "fv/core/ImageMath.h"

#include "ImageMathKernel.h"
#include "ParseNumber.h"
#include "PlaneAccess.h"

#include "fv/core/ImageDocument.h"
#include "fv/core/ImagePlane.h"
#include "fv/core/io/FileCache.h"
#include "fv/core/io/FilePixels.h"
#include "fv/core/io/ImageFile.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <exception>
#include <limits>
#include <memory>
#include <mutex>
#include <set>
#include <sstream>
#include <thread>
#include <unordered_map>

namespace fv::math {

MathError::MathError(const std::string& message, std::size_t begin, std::size_t end)
    : std::runtime_error(message), begin_(begin), end_(std::max(begin, end)) {}

namespace {

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

// --- Functions --------------------------------------------------------------

enum class Reduce { Mean, Median, Sum, Min, Max, Std, Var, Percentile };

struct FunctionDef {
    FunctionInfo info;
    int minArgs = 1;
    int maxArgs = 1;
    /// ExprTk text with $0, $1, … for the arguments (element-wise ones).
    std::string exprtk;
    Reduce reduce = Reduce::Mean;   // reductions
    bool skipNaN = false;           // nan… forms
};

std::vector<FunctionDef> makeFunctions() {
    std::vector<FunctionDef> f;
    auto unary = [&](const std::string& name, const std::string& exprtkName, const std::string& help) {
        f.push_back({{name, name + "(x)", help, false}, 1, 1, exprtkName + "($0)"});
    };
    unary("abs", "abs", "absolute value");
    unary("sqrt", "sqrt", "square root");
    unary("square", "", "x squared");
    f.back().exprtk = "(($0)^2)";
    unary("exp", "exp", "e to the power x");
    unary("expm1", "expm1", "exp(x) - 1, accurate for small x");
    unary("log", "log", "natural logarithm");
    unary("log10", "log10", "base-10 logarithm");
    unary("log2", "log2", "base-2 logarithm");
    unary("log1p", "log1p", "log(1 + x), accurate for small x");
    unary("sin", "sin", "sine (radians)");
    unary("cos", "cos", "cosine (radians)");
    unary("tan", "tan", "tangent (radians)");
    unary("arcsin", "asin", "inverse sine");
    unary("arccos", "acos", "inverse cosine");
    unary("arctan", "atan", "inverse tangent");
    unary("sinh", "sinh", "hyperbolic sine");
    unary("cosh", "cosh", "hyperbolic cosine");
    unary("tanh", "tanh", "hyperbolic tangent");
    unary("arcsinh", "asinh", "inverse hyperbolic sine");
    unary("arccosh", "acosh", "inverse hyperbolic cosine");
    unary("arctanh", "atanh", "inverse hyperbolic tangent");
    unary("deg2rad", "deg2rad", "degrees to radians");
    unary("rad2deg", "rad2deg", "radians to degrees");
    unary("floor", "floor", "largest integer not above x");
    unary("ceil", "ceil", "smallest integer not below x");
    unary("round", "round", "nearest integer (halves away from zero)");
    unary("trunc", "trunc", "integer part, towards zero");
    unary("sign", "sgn", "-1, 0 or 1");
    unary("erf", "erf", "error function");
    unary("erfc", "erfc", "complementary error function");
    unary("isnan", "isnan", "1 where x is NaN, else 0");
    unary("isinf", "isinf", "1 where x is infinite, else 0");
    unary("isfinite", "isfinite", "1 where x is a finite number, else 0");
    f.push_back({{"arctan2", "arctan2(y, x)", "angle of the point (x, y)", false}, 2, 2, "atan2($0, $1)"});
    f.push_back({{"hypot", "hypot(x, y)", "sqrt(x² + y²)", false}, 2, 2, "hypot($0, $1)"});
    f.push_back({{"power", "power(x, y)", "x to the power y", false}, 2, 2, "pow($0, $1)"});
    f.push_back({{"minimum", "minimum(x, y)", "the smaller of x and y, pixel by pixel", false}, 2, 2, "min($0, $1)"});
    f.push_back({{"maximum", "maximum(x, y)", "the larger of x and y, pixel by pixel", false}, 2, 2, "max($0, $1)"});
    f.push_back({{"clip", "clip(x, low, high)", "x limited to [low, high]", false}, 3, 3, "clamp($1, $0, $2)"});
    f.push_back({{"where", "where(condition, a, b)", "a where the condition holds, else b", false}, 3, 3,
                 "if(($0), ($1), ($2))"});
    // On whole numbers, as numpy's; NaN for any others (ImageMathKernel.cpp).
    f.push_back({{"left_shift", "left_shift(x, n)", "x << n: the bits of x moved up by n, x × 2ⁿ", false}, 2, 2,
                 "fv_shl($0, $1)"});
    f.push_back({{"right_shift", "right_shift(x, n)", "x >> n: the bits of x moved down by n, x // 2ⁿ", false}, 2, 2,
                 "fv_shr($0, $1)"});
    f.push_back({{"bitwise_and", "bitwise_and(x, y)", "the bits set in both x and y", false}, 2, 2, "fv_and($0, $1)"});
    f.push_back({{"bitwise_or", "bitwise_or(x, y)", "the bits set in x, y or both", false}, 2, 2, "fv_or($0, $1)"});
    f.push_back({{"bitwise_xor", "bitwise_xor(x, y)", "the bits set in only one of x and y", false}, 2, 2,
                 "fv_xor($0, $1)"});
    f.push_back({{"bitwise_not", "bitwise_not(x)", "every bit of x flipped, as a signed number: -x - 1", false}, 1, 1,
                 "fv_not($0)"});
    auto reduction = [&](const std::string& name, Reduce r, const std::string& help, bool nan, int args = 1,
                         const std::string& extra = "") {
        const std::string sig = name + "(x" + extra + ", axis=None" +
                                (r == Reduce::Std || r == Reduce::Var ? ", ddof=0" : "") + ")";
        FunctionDef d{{name, sig, help, true}, args, args, ""};
        d.reduce = r;
        d.skipNaN = nan;
        f.push_back(d);
    };
    for (const bool nan : {false, true}) {
        const std::string p = nan ? "nan" : "";
        const std::string skip = nan ? ", skipping NaN" : "";
        reduction(p + "mean", Reduce::Mean, "mean" + skip, nan);
        reduction(p + "median", Reduce::Median, "median" + skip, nan);
        reduction(p + "sum", Reduce::Sum, "sum" + skip, nan);
        reduction(p + "min", Reduce::Min, "smallest value" + skip + "; min(a, b) is pixel by pixel", nan);
        reduction(p + "max", Reduce::Max, "largest value" + skip + "; max(a, b) is pixel by pixel", nan);
        reduction(p + "std", Reduce::Std, "standard deviation" + skip, nan);
        reduction(p + "var", Reduce::Var, "variance" + skip, nan);
        reduction(p + "percentile", Reduce::Percentile, "q-th percentile (0–100)" + skip, nan, 2, ", q");
    }
    return f;
}

const std::vector<FunctionDef>& functionDefs() {
    static const std::vector<FunctionDef> defs = makeFunctions();
    return defs;
}

const FunctionDef* findFunction(std::string_view name) {
    for (const FunctionDef& d : functionDefs())
        if (d.info.name == name) return &d;
    return nullptr;
}

bool isConstant(std::string_view name) {
    return name == "nan" || name == "inf" || name == "pi";
}

bool isWordOperator(std::string_view name) {
    return name == "and" || name == "or" || name == "not";
}

// --- Lexer ------------------------------------------------------------------

bool identStart(char c) {
    return std::isalpha(static_cast<unsigned char>(c)) || c == '_';
}
bool identChar(char c) {
    return std::isalnum(static_cast<unsigned char>(c)) || c == '_';
}

std::size_t skipSpace(std::string_view s, std::size_t i) {
    while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i]))) ++i;
    return i;
}

} // namespace

std::vector<Token> tokenize(std::string_view s) {
    std::vector<Token> out;
    auto add = [&](TokenKind kind, std::size_t b, std::size_t e, std::string text = {}) {
        out.push_back({kind, b, e, text.empty() && kind != TokenKind::String ? std::string(s.substr(b, e - b)) : text});
    };
    std::vector<std::size_t> open;   // indices of '(' not yet closed
    std::vector<std::size_t> openSelect;   // and of '['
    std::size_t i = 0;
    while (i < s.size()) {
        const char c = s[i];
        const std::size_t b = i;
        if (std::isspace(static_cast<unsigned char>(c))) {
            i = skipSpace(s, i);
            add(TokenKind::Space, b, i);
        } else if (std::isdigit(static_cast<unsigned char>(c)) ||
                   (c == '.' && i + 1 < s.size() && std::isdigit(static_cast<unsigned char>(s[i + 1])) &&
                    !(!out.empty() && (out.back().kind == TokenKind::Input || out.back().kind == TokenKind::QuotedInput) &&
                      out.back().end == i))) {
            while (i < s.size() && std::isdigit(static_cast<unsigned char>(s[i]))) ++i;
            if (i < s.size() && s[i] == '.') {
                ++i;
                while (i < s.size() && std::isdigit(static_cast<unsigned char>(s[i]))) ++i;
            }
            if (i < s.size() && (s[i] == 'e' || s[i] == 'E')) {
                std::size_t j = i + 1;
                if (j < s.size() && (s[j] == '+' || s[j] == '-')) ++j;
                if (j < s.size() && std::isdigit(static_cast<unsigned char>(s[j]))) {
                    i = j;
                    while (i < s.size() && std::isdigit(static_cast<unsigned char>(s[i]))) ++i;
                }
            }
            if (i < s.size() && identChar(s[i])) {   // 2x, 1e
                while (i < s.size() && identChar(s[i])) ++i;
                add(TokenKind::Error, b, i, "not a number: " + std::string(s.substr(b, i - b)));
            } else {
                add(TokenKind::Number, b, i);
            }
        } else if (c == '.' && !out.empty() &&
                   (out.back().kind == TokenKind::Input || out.back().kind == TokenKind::QuotedInput ||
                    out.back().kind == TokenKind::SelectClose) &&
                   out.back().end == i) {
            ++i;
            while (i < s.size() && identChar(s[i])) ++i;
            if (i == b + 1) add(TokenKind::Error, b, i, "a header keyword after '.', e.g. .EXPTIME");
            else add(TokenKind::Header, b, i, std::string(s.substr(b + 1, i - b - 1)));
        } else if (identStart(c)) {
            while (i < s.size() && identChar(s[i])) ++i;
            const std::string name(s.substr(b, i - b));
            const std::size_t next = skipSpace(s, i);
            const bool call = next < s.size() && s[next] == '(';
            const bool assign = next < s.size() && s[next] == '=' && !(next + 1 < s.size() && s[next + 1] == '=');
            if (isWordOperator(name)) {
                add(TokenKind::Operator, b, i);
            } else if (call) {
                if (const FunctionDef* f = findFunction(name))
                    add(f->info.reduction ? TokenKind::Reduction : TokenKind::Function, b, i);
                else
                    add(TokenKind::Error, b, i, "unknown function " + name);
            } else if (assign && !open.empty()) {
                add(TokenKind::Keyword, b, i);
            } else if (isConstant(name)) {
                add(TokenKind::Constant, b, i);
            } else {
                add(TokenKind::Input, b, i);
            }
        } else if (c == '`') {
            const std::size_t close = s.find('`', i + 1);
            if (close == std::string_view::npos) {
                i = s.size();
                add(TokenKind::Error, b, i, "a backquoted name needs its closing `");
            } else if (close == i + 1) {
                i = close + 1;
                add(TokenKind::Error, b, i, "an empty name");
            } else {
                i = close + 1;
                add(TokenKind::QuotedInput, b, i, std::string(s.substr(b + 1, close - b - 1)));
            }
        } else if (c == '\'' || c == '"') {
            const std::size_t close = s.find(c, i + 1);
            if (close == std::string_view::npos) {
                i = s.size();
                add(TokenKind::Error, b, i, std::string("a string needs its closing ") + c);
            } else {
                i = close + 1;
                add(TokenKind::String, b, i, std::string(s.substr(b + 1, close - b - 1)));
            }
        } else if (c == '(') {
            ++i;
            open.push_back(out.size());
            add(TokenKind::Open, b, i);
        } else if (c == ')') {
            ++i;
            add(TokenKind::Close, b, i);
            if (!open.empty()) {
                out.back().partner = open.back();
                out[open.back()].partner = out.size() - 1;
                open.pop_back();
            }
        } else if (c == '[') {
            ++i;
            openSelect.push_back(out.size());
            add(TokenKind::SelectOpen, b, i);
        } else if (c == ']') {
            ++i;
            add(TokenKind::SelectClose, b, i);
            if (!openSelect.empty()) {
                out.back().partner = openSelect.back();
                out[openSelect.back()].partner = out.size() - 1;
                openSelect.pop_back();
            }
        } else if (c == ',') {
            ++i;
            add(TokenKind::Comma, b, i);
        } else {
            static const char* const ops[] = {"**", "//", "<<", ">>", "==", "!=", "<=", ">=", "<", ">", "+", "-",
                                              "*",  "/",  "%",  "^",  "&",  "|",  "~"};
            const char* found = nullptr;
            for (const char* op : ops)
                if (s.substr(i, std::char_traits<char>::length(op)) == op) {
                    found = op;
                    break;
                }
            if (found) {
                i += std::char_traits<char>::length(found);
                add(TokenKind::Operator, b, i);
            } else if (c == '=' && !out.empty()) {
                // After a keyword (spaces skipped): a named argument.
                std::size_t k = out.size();
                while (k > 0 && out[k - 1].kind == TokenKind::Space) --k;
                ++i;
                if (k > 0 && out[k - 1].kind == TokenKind::Keyword) add(TokenKind::Assign, b, i);
                else add(TokenKind::Error, b, i, "'=' only names an argument, e.g. axis=1; compare with ==");
            } else if (c == '[' || c == ']') {
                ++i;
                add(TokenKind::Error, b, i, "indexing with [ ] is not supported");
            } else {
                ++i;
                add(TokenKind::Error, b, i, std::string("unexpected '") + c + "'");
            }
        }
    }
    return out;
}

const std::vector<FunctionInfo>& functions() {
    static const std::vector<FunctionInfo> infos = [] {
        std::vector<FunctionInfo> v;
        for (const FunctionDef& d : functionDefs()) v.push_back(d.info);
        return v;
    }();
    return infos;
}

const std::vector<std::string>& constants() {
    static const std::vector<std::string> c{"nan", "inf", "pi"};
    return c;
}

namespace {

// --- Parser -----------------------------------------------------------------

struct Node {
    enum Kind { Number, Constant, Input, Header, Unary, Binary, Call } kind = Number;
    double value = 0;
    std::string op;            // operator, constant or keyword
    std::size_t input = 0;     // Input, Header: index into the inputs
    std::string layer;         // Input, Header: the layer picked (flat1['AMPE']); empty: all
    std::size_t operand = 0;   // Input, Header: index into Bound::operands (set by bind)
    const FunctionDef* fn = nullptr;
    bool reduction = false;    // a Call that reduces
    std::vector<int> args;     // children
    // Named arguments of a reduction.
    std::optional<int> axis;          // internal dimension: 0 planes, 1 y, 2 x (resolved later)
    std::optional<long> axisNumber;   // as typed (numpy, may be negative)
    std::optional<double> ddof;
    std::size_t begin = 0, end = 0;
};

struct Parsed {
    std::vector<Node> nodes;
    int root = -1;
    std::vector<Input> inputs;
};

class Parser {
public:
    explicit Parser(std::string_view text) : text_(text) {
        for (Token& t : tokenize(text))
            if (t.kind != TokenKind::Space) tokens_.push_back(std::move(t));
    }

    Parsed parse() {
        for (const Token& t : tokens_)
            if (t.kind == TokenKind::Error) throw MathError(t.text, t.begin, t.end);
        if (tokens_.empty()) throw MathError("an empty expression");
        out_.root = expr();
        if (pos_ < tokens_.size()) {
            const Token& t = tokens_[pos_];
            throw MathError(t.kind == TokenKind::Close ? "a ')' without its '('" : "unexpected '" + t.text + "'",
                            t.begin, t.end);
        }
        return std::move(out_);
    }

private:
    const Token* peek() const { return pos_ < tokens_.size() ? &tokens_[pos_] : nullptr; }
    bool isOp(const char* op) const {
        const Token* t = peek();
        return t && t->kind == TokenKind::Operator && t->text == op;
    }
    std::size_t endOfText() const { return text_.size(); }

    int add(Node n) {
        out_.nodes.push_back(std::move(n));
        return static_cast<int>(out_.nodes.size() - 1);
    }
    int binary(const std::string& op, int l, int r) {
        Node n;
        n.kind = Node::Binary;
        n.op = op;
        n.args = {l, r};
        n.begin = out_.nodes[static_cast<std::size_t>(l)].begin;
        n.end = out_.nodes[static_cast<std::size_t>(r)].end;
        return add(std::move(n));
    }

    int expr() { return orExpr(); }
    int orExpr() {
        int l = andExpr();
        while (isOp("or") || isOp("|")) {
            ++pos_;
            l = binary("or", l, andExpr());
        }
        return l;
    }
    int andExpr() {
        int l = notExpr();
        while (isOp("and") || isOp("&")) {
            ++pos_;
            l = binary("and", l, notExpr());
        }
        return l;
    }
    int notExpr() {
        if (isOp("not") || isOp("~")) {
            const Token& t = tokens_[pos_++];
            Node n;
            n.kind = Node::Unary;
            n.op = "not";
            n.args = {notExpr()};
            n.begin = t.begin;
            n.end = out_.nodes[static_cast<std::size_t>(n.args[0])].end;
            return add(std::move(n));
        }
        return comparison();
    }
    int comparison() {
        int l = shift();
        for (;;) {
            const Token* t = peek();
            if (!t || t->kind != TokenKind::Operator) return l;
            static const std::set<std::string> cmp{"==", "!=", "<", "<=", ">", ">="};
            if (!cmp.count(t->text)) return l;
            ++pos_;
            l = binary(t->text, l, shift());
        }
    }
    int shift() {   // below + and -, above comparisons, as in Python
        int l = sum();
        while (isOp("<<") || isOp(">>")) {
            const std::string op = tokens_[pos_++].text;
            l = binary(op, l, sum());
        }
        return l;
    }
    int sum() {
        int l = term();
        while (isOp("+") || isOp("-")) {
            const std::string op = tokens_[pos_++].text;
            l = binary(op, l, term());
        }
        return l;
    }
    int term() {
        int l = unary();
        while (isOp("*") || isOp("/") || isOp("//") || isOp("%")) {
            const std::string op = tokens_[pos_++].text;
            l = binary(op, l, unary());
        }
        return l;
    }
    int unary() {
        if (isOp("-") || isOp("+")) {
            const Token& t = tokens_[pos_++];
            Node n;
            n.kind = Node::Unary;
            n.op = t.text;
            n.args = {unary()};
            n.begin = t.begin;
            n.end = out_.nodes[static_cast<std::size_t>(n.args[0])].end;
            return add(std::move(n));
        }
        return power();
    }
    int power() {
        const int base = atom();
        if (isOp("**") || isOp("^")) {
            ++pos_;
            return binary("**", base, unary());   // right-associative; -x**2 is -(x**2)
        }
        return base;
    }

    std::size_t inputIndex(const std::string& label, const Token& t) {
        for (std::size_t i = 0; i < out_.inputs.size(); ++i)
            if (out_.inputs[i].label == label) return i;
        out_.inputs.push_back({label, t.begin, t.end, {}, {}});
        return out_.inputs.size() - 1;
    }

    int atom() {
        const Token* t = peek();
        if (!t) throw MathError("the expression ends too soon", endOfText(), endOfText());
        switch (t->kind) {
        case TokenKind::Number: {
            ++pos_;
            Node n;
            n.kind = Node::Number;
            if (!fv::detail::parseDouble(t->text, n.value)) throw MathError("not a number: " + t->text, t->begin, t->end);
            n.begin = t->begin;
            n.end = t->end;
            return add(std::move(n));
        }
        case TokenKind::Constant: {
            ++pos_;
            Node n;
            n.kind = Node::Constant;
            n.op = t->text;
            n.begin = t->begin;
            n.end = t->end;
            return add(std::move(n));
        }
        case TokenKind::Input:
        case TokenKind::QuotedInput: {
            ++pos_;
            Node n;
            n.kind = Node::Input;
            n.input = inputIndex(t->text, *t);
            n.begin = t->begin;
            n.end = t->end;
            if (const Token* open = peek(); open && open->kind == TokenKind::SelectOpen) {
                ++pos_;
                const Token* name = peek();
                if (!name || name->kind != TokenKind::String || name->text.empty())
                    throw MathError("a layer's name or label in quotes, e.g. " + t->text + "['AMPE']", open->begin,
                                    name ? name->end : open->end);
                ++pos_;
                const Token* close = peek();
                if (!close || close->kind != TokenKind::SelectClose)
                    throw MathError("this '[' is not closed", open->begin, open->end);
                ++pos_;
                n.layer = name->text;
                n.end = close->end;
                auto& layers = out_.inputs[n.input].layers;
                if (std::find(layers.begin(), layers.end(), n.layer) == layers.end()) layers.push_back(n.layer);
            }
            if (const Token* h = peek(); h && h->kind == TokenKind::Header) {
                ++pos_;
                n.kind = Node::Header;
                n.op = h->text;
                n.end = h->end;
                auto& keywords = out_.inputs[n.input].keywords;
                if (std::find(keywords.begin(), keywords.end(), h->text) == keywords.end()) keywords.push_back(h->text);
            }
            return add(std::move(n));
        }
        case TokenKind::Open: {
            ++pos_;
            const int inner = expr();
            const Token* close = peek();
            if (!close || close->kind != TokenKind::Close)
                throw MathError("this '(' is not closed", t->begin, t->end);
            ++pos_;
            return inner;
        }
        case TokenKind::Function:
        case TokenKind::Reduction:
            return call();
        case TokenKind::Close:
            throw MathError(t->partner == Token::npos ? "a ')' without its '('" : "a value is missing before ')'",
                            t->begin, t->end);
        case TokenKind::Header:
            throw MathError("a header keyword belongs after an input, e.g. flat1.EXPTIME", t->begin, t->end);
        case TokenKind::String:
            throw MathError("a string is only an argument's value, e.g. axis='x'", t->begin, t->end);
        case TokenKind::SelectOpen:
            throw MathError("'[' picks a layer of an image, e.g. flat1['AMPE']", t->begin, t->end);
        case TokenKind::SelectClose:
            throw MathError(t->partner == Token::npos ? "a ']' without its '['" : "a layer's name is missing",
                            t->begin, t->end);
        default:
            throw MathError("a value is missing before '" + t->text + "'", t->begin, t->end);
        }
    }

    int call() {
        const Token& name = tokens_[pos_++];
        const Token& open = tokens_[pos_++];   // the lexer saw '(' next
        const FunctionDef* fn = findFunction(name.text);
        Node n;
        n.kind = Node::Call;
        n.fn = fn;
        n.op = name.text;
        n.begin = name.begin;
        std::vector<std::pair<const Token*, const Token*>> named;   // keyword, value
        bool first = true;
        for (;;) {
            const Token* t = peek();
            if (!t) throw MathError("this '(' is not closed", open.begin, open.end);
            if (t->kind == TokenKind::Close) {
                n.end = t->end;
                ++pos_;
                break;
            }
            if (!first) {
                if (t->kind != TokenKind::Comma) throw MathError("expected ',' or ')'", t->begin, t->end);
                ++pos_;
                t = peek();
                if (!t) throw MathError("this '(' is not closed", open.begin, open.end);
            }
            first = false;
            if (t->kind == TokenKind::Keyword) {
                const Token* kw = t;
                pos_ += 2;   // keyword, '='
                const Token* v = peek();
                if (!v) throw MathError("a value after '='", kw->begin, kw->end);
                std::string sign;
                if (v->kind == TokenKind::Operator && v->text == "-") {
                    ++pos_;
                    sign = "-";
                    v = peek();
                    if (!v || v->kind != TokenKind::Number) throw MathError("a number after '-'", kw->begin, kw->end);
                }
                if (v->kind != TokenKind::Number && v->kind != TokenKind::String &&
                    !(v->kind == TokenKind::Input && v->text == "None"))
                    throw MathError("a number or a string, e.g. axis=1 or axis='x'", v->begin, v->end);
                ++pos_;
                named.emplace_back(kw, v);
                if (!sign.empty()) negative_.insert(v);
                continue;
            }
            if (!named.empty()) throw MathError("a positional argument after a named one", t->begin, t->end);
            n.args.push_back(expr());
        }
        const int count = static_cast<int>(n.args.size());
        // min/max with two values or more: pixel by pixel.
        if (fn->info.reduction && (fn->info.name == "min" || fn->info.name == "max") && count >= 2 && named.empty()) {
            n.reduction = false;
            Node m = n;
            // Fold into nested two-argument calls of the element-wise form.
            const FunctionDef* pair = findFunction(fn->info.name == "min" ? "minimum" : "maximum");
            int acc = n.args[0];
            for (int k = 1; k < count; ++k) {
                Node c;
                c.kind = Node::Call;
                c.fn = pair;
                c.op = pair->info.name;
                c.args = {acc, n.args[static_cast<std::size_t>(k)]};
                c.begin = n.begin;
                c.end = n.end;
                acc = add(std::move(c));
            }
            return acc;
        }
        if (count < fn->minArgs || count > fn->maxArgs) {
            std::ostringstream m;
            m << fn->info.name << " takes " << fn->minArgs;
            if (fn->maxArgs != fn->minArgs) m << " to " << fn->maxArgs;
            m << " value" << (fn->maxArgs == 1 ? "" : "s") << ": " << fn->info.signature;
            throw MathError(m.str(), n.begin, n.end);
        }
        n.reduction = fn->info.reduction;
        for (const auto& [kw, v] : named) {
            const bool negative = negative_.count(v) > 0;
            if (!n.reduction) throw MathError(fn->info.name + " takes no named arguments", kw->begin, v->end);
            if (kw->text == "axis") {
                if (v->kind == TokenKind::Input) continue;   // None: all
                if (v->kind == TokenKind::String) {
                    if (v->text == "x") n.axis = 2;
                    else if (v->text == "y") n.axis = 1;
                    else if (v->text == "plane" || v->text == "z") n.axis = 0;
                    else throw MathError("axis is a number, 'x', 'y' or 'plane'", v->begin, v->end);
                } else {
                    double a = 0;
                    if (!fv::detail::parseDouble(v->text, a) || a != std::floor(a))
                        throw MathError("axis is a whole number", v->begin, v->end);
                    n.axisNumber = static_cast<long>(negative ? -a : a);
                }
            } else if (kw->text == "ddof" && (fn->reduce == Reduce::Std || fn->reduce == Reduce::Var)) {
                double d = 0;
                if (v->kind != TokenKind::Number || !fv::detail::parseDouble(v->text, d) || negative)
                    throw MathError("ddof is a number of 0 or more", v->begin, v->end);
                n.ddof = d;
            } else {
                throw MathError(fn->info.name + " has no argument " + kw->text + ": " + fn->info.signature, kw->begin,
                                kw->end);
            }
        }
        if (fn->reduce == Reduce::Percentile && n.reduction) {
            const Node& q = out_.nodes[static_cast<std::size_t>(n.args[1])];
            const bool number = q.kind == Node::Number ||
                                (q.kind == Node::Unary && out_.nodes[static_cast<std::size_t>(q.args[0])].kind == Node::Number);
            if (!number) throw MathError("q is a number from 0 to 100", q.begin, q.end);
        }
        return add(std::move(n));
    }

    std::string_view text_;
    std::vector<Token> tokens_;
    std::size_t pos_ = 0;
    std::set<const Token*> negative_;
    Parsed out_;
};

// --- Shapes -----------------------------------------------------------------

/// Planes, rows, columns (numpy order for a cube; 2-D images have one plane).
struct Shape {
    std::size_t p = 1, h = 1, w = 1;
    std::size_t size() const { return p * h * w; }
    std::size_t dim(int d) const { return d == 0 ? p : d == 1 ? h : w; }
    void setDim(int d, std::size_t v) { (d == 0 ? p : d == 1 ? h : w) = v; }
    bool operator==(const Shape&) const = default;
};

std::string shapeText(const Shape& s) {
    std::ostringstream o;
    if (s.size() == 1) return "a single value";
    o << '(';
    if (s.p > 1) o << s.p << ", ";
    o << s.h << ", " << s.w << ')';
    return o.str();
}

std::optional<Shape> broadcast(const Shape& a, const Shape& b) {
    Shape r;
    for (int d = 0; d < 3; ++d) {
        const std::size_t x = a.dim(d), y = b.dim(d);
        if (x != y && x != 1 && y != 1) return std::nullopt;
        r.setDim(d, std::max(x, y));
    }
    return r;
}

/// A small or full array of doubles in Shape order (planes, rows, columns).
struct Array {
    Shape shape;
    std::vector<double> data;
};

// --- Layers: which layer of each input goes into each result layer ---------

struct Source {
    const Layer* layer = nullptr;           // an input's layer for this result layer
    std::optional<Metadata> primary;        // its file's primary header, if read
    bool primaryRead = false;
};

struct LayerJob {
    std::size_t referenceLayer = 0;
    std::vector<Source> sources;   // per input
    Shape shape;                   // of the result layer
    std::unordered_map<int, Shape> shapes;   // per node
    std::unordered_map<int, Array> reduced;  // per reduction node, once computed
};

Shape layerShape(const Layer& l) {
    Shape s;
    s.w = l.width();
    s.h = l.height();
    s.p = std::max<std::size_t>(1, l.planeCount());
    return s;
}

struct Bound {
    Parsed parsed;
    std::vector<std::string> names;     // per input
    /// Per input, then one per layer picked (flat1['AMPE']): that layer alone.
    std::vector<Operand> operands;
    std::vector<std::string> operandNames;   // for messages: "flat1", "flat1['AMPE']"
    std::vector<bool> used;                  // an input used only with a layer picked is not
    std::vector<std::size_t> inputOf;        // per operand: its input
    std::size_t reference = 0;          // input whose layers the result follows
    std::vector<LayerJob> jobs;
    std::vector<std::string> notes;
};

int resolveAxis(const Node& n, const Shape& argShape) {
    if (n.axis) return *n.axis;
    const long ndim = argShape.p > 1 ? 3 : 2;
    long a = *n.axisNumber;
    if (a < 0) a += ndim;
    if (a < 0 || a >= ndim) {
        std::ostringstream m;
        m << "axis " << *n.axisNumber << " is out of range for " << ndim << "-D data " << shapeText(argShape);
        throw MathError(m.str(), n.begin, n.end);
    }
    return ndim == 3 ? static_cast<int>(a) : static_cast<int>(a) + 1;
}

Shape inferShape(const Parsed& p, int index, LayerJob& job) {
    const Node& n = p.nodes[static_cast<std::size_t>(index)];
    Shape s;
    switch (n.kind) {
    case Node::Number:
    case Node::Constant:
    case Node::Header:
        break;
    case Node::Input:
        s = layerShape(*job.sources[n.operand].layer);
        break;
    case Node::Unary:
        s = inferShape(p, n.args[0], job);
        break;
    case Node::Binary:
    case Node::Call: {
        if (n.kind == Node::Call && n.reduction) {
            const Shape arg = inferShape(p, n.args[0], job);
            if (n.args.size() > 1) inferShape(p, n.args[1], job);
            if (n.axis || n.axisNumber) {
                s = arg;
                s.setDim(resolveAxis(n, arg), 1);   // kept as size 1, so it broadcasts back
            }
            break;
        }
        bool firstArg = true;
        for (const int a : n.args) {
            const Shape c = inferShape(p, a, job);
            if (firstArg) {
                s = c;
                firstArg = false;
                continue;
            }
            const std::optional<Shape> b = broadcast(s, c);
            if (!b) {
                const Node& an = p.nodes[static_cast<std::size_t>(a)];
                throw MathError("shapes " + shapeText(s) + " and " + shapeText(c) + " do not broadcast", n.begin,
                                std::max(n.end, an.end));
            }
            s = *b;
        }
        break;
    }
    }
    job.shapes[index] = s;
    return s;
}

std::optional<Metadata> readPrimary(const Layer& layer) {
    if (layer.source.path.empty()) return std::nullopt;
    try {
        const auto file = io::FileCache::shared().open(layer.source.path);
        if (file->hdus().empty()) return std::nullopt;
        return file->readHeader(file->hdus().front().index);
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

Bound bind(const Request& request, const Resolver& resolve) {
    Bound b;
    b.parsed = Parser(request.expression).parse();
    const auto& inputs = b.parsed.inputs;
    if (inputs.empty()) throw MathError("the expression uses no image");
    for (const Input& in : inputs) {
        const auto it = request.bindings.find(in.label);
        const std::string name = it != request.bindings.end() ? it->second : in.label;
        std::optional<Operand> op = resolve(name);
        if (!op) {
            throw MathError(it != request.bindings.end() ? in.label + " is bound to " + name + ", which is not open"
                                                         : "no image called " + in.label + " (or bind it to one)",
                            in.begin, in.end);
        }
        for (const Layer& l : op->frame.layers()) {
            if (!l.document && !io::filePixels(l))   // read in parts: read whole when evaluated
                throw MathError(name + " has no pixels here (a server's image: run the math on that server)", in.begin,
                                in.end);
        }
        if (op->frame.empty()) throw MathError(name + " has no layers", in.begin, in.end);
        b.names.push_back(name);
        b.operandNames.push_back(name);
        b.operands.push_back(std::move(*op));
        b.used.push_back(false);
        b.inputOf.push_back(b.inputOf.size());
    }
    // Layers picked: each its own one-layer operand, by name, else label.
    std::map<std::pair<std::size_t, std::string>, std::size_t> picked;
    for (Node& n : b.parsed.nodes) {
        if (n.kind != Node::Input && n.kind != Node::Header) continue;
        n.operand = n.input;
        if (n.layer.empty()) {
            b.used[n.input] = true;
            continue;
        }
        const auto key = std::make_pair(n.input, n.layer);
        if (const auto it = picked.find(key); it != picked.end()) {
            n.operand = it->second;
            continue;
        }
        const Operand& base = b.operands[n.input];
        const Layer* match = nullptr;
        for (const Layer& l : base.frame.layers())
            if (l.name == n.layer) match = &l;
        if (!match)
            for (const Layer& l : base.frame.layers())
                if (!l.label.empty() && l.label == n.layer) match = &l;
        if (!match) {
            std::string list;
            for (const Layer& l : base.frame.layers()) {
                if (!list.empty()) list += ", ";
                list += l.name.empty() ? std::string("(unnamed)") : l.name;
                if (!l.label.empty() && l.label != l.name) list += " (" + l.label + ")";
            }
            throw MathError(b.names[n.input] + " has no layer '" + n.layer + "' (its layers: " + list + ")", n.begin,
                            n.end);
        }
        Operand one;
        one.frame.setLayoutName(base.frame.layoutName());
        one.frame.layers() = {*match};
        one.frame.layers().front().visible = true;
        one.primary = base.primary;
        n.operand = b.operands.size();
        picked[key] = n.operand;
        b.operands.push_back(std::move(one));
        b.operandNames.push_back(b.names[n.input] + "['" + n.layer + "']");
        b.used.push_back(true);
        b.inputOf.push_back(n.input);
    }
    // The result follows the first input used with several layers, else the
    // first used.
    b.reference = static_cast<std::size_t>(std::find(b.used.begin(), b.used.end(), true) - b.used.begin());
    for (std::size_t i = 0; i < b.operands.size(); ++i)
        if (b.used[i] && b.operands[i].frame.layers().size() > 1) {
            b.reference = i;
            break;
        }
    const auto& refLayers = b.operands[b.reference].frame.layers();
    std::map<std::string, std::vector<std::string>> missing;   // input name -> layers it lacks
    for (std::size_t li = 0; li < refLayers.size(); ++li) {
        const Layer& ref = refLayers[li];
        LayerJob job;
        job.referenceLayer = li;
        bool complete = true;
        for (std::size_t k = 0; k < b.operands.size(); ++k) {
            const auto& layers = b.operands[k].frame.layers();
            const Layer* match = nullptr;
            if (k == b.reference) match = &ref;
            else if (!b.used[k] || layers.size() == 1) match = &layers.front();   // one layer: every result layer
            else {
                for (const Layer& l : layers)
                    if (!ref.name.empty() && l.name == ref.name) match = &l;
                if (!match)
                    for (const Layer& l : layers)
                        if (!ref.label.empty() && l.label == ref.label) match = &l;
                if (!match && layers.size() == refLayers.size()) match = &layers[li];
            }
            if (!match) {
                complete = false;
                missing[b.operandNames[k]].push_back(ref.name.empty() ? "#" + std::to_string(li) : ref.name);
                break;
            }
            job.sources.push_back({match, std::nullopt, false});
        }
        if (!complete) continue;
        job.shape = inferShape(b.parsed, b.parsed.root, job);
        b.jobs.push_back(std::move(job));
    }
    for (const auto& [name, layers] : missing) {
        std::string list;
        for (std::size_t i = 0; i < layers.size(); ++i) list += (i ? ", " : "") + layers[i];
        b.notes.push_back("left out (not in " + name + "): " + list);
    }
    if (b.jobs.empty()) throw MathError("no layers of " + b.operandNames[b.reference] + " are in all the images");
    return b;
}

Plan makePlan(const Bound& b, ResultType type) {
    Plan plan;
    plan.names = b.names;
    plan.reference = b.names[b.inputOf[b.reference]];
    plan.notes = b.notes;
    plan.type = type;
    const auto& refLayers = b.operands[b.reference].frame.layers();
    for (const LayerJob& job : b.jobs)
        plan.layers.push_back({refLayers[job.referenceLayer].name, job.shape.w, job.shape.h, job.shape.p});
    return plan;
}

// --- Evaluation -------------------------------------------------------------

/// What a kernel variable reads.
struct Variable {
    enum Kind { Image, Scalar, Reduced } kind = Scalar;
    const Layer* layer = nullptr;    // Image
    double value = 0;                // Scalar
    const Array* array = nullptr;    // Reduced
};

class Emitter {
public:
    Emitter(const Parsed& p, LayerJob& job, const Bound& bound) : p_(p), job_(job), bound_(bound) {}

    std::string emit(int index) {
        const Node& n = p_.nodes[static_cast<std::size_t>(index)];
        switch (n.kind) {
        case Node::Number: {
            // A variable, not a literal: ExprTk folds 0 * x to 0 (and 0 / x),
            // which is wrong where x is NaN.
            Variable v;
            v.value = n.value;
            return var(v, "n" + std::to_string(index));
        }
        case Node::Constant:
            return n.op;
        case Node::Input: {
            Variable v;
            v.kind = Variable::Image;
            v.layer = job_.sources[n.operand].layer;
            return var(v, "i" + std::to_string(n.operand));
        }
        case Node::Header: {
            Variable v;
            v.value = headerValue(n);
            return var(v, "h" + std::to_string(index));
        }
        case Node::Unary: {
            const std::string a = emit(n.args[0]);
            if (n.op == "not") return "not(" + a + ")";
            return "(" + n.op + a + ")";
        }
        case Node::Binary: {
            const std::string a = emit(n.args[0]), b = emit(n.args[1]);
            if (n.op == "**") return "(" + a + "^" + b + ")";
            if (n.op == "<<") return "fv_shl(" + a + ", " + b + ")";
            if (n.op == ">>") return "fv_shr(" + a + ", " + b + ")";
            if (n.op == "//") return "floor(" + a + "/" + b + ")";
            // Python's modulo: the sign of the divisor.
            if (n.op == "%") return "(" + a + "-" + b + "*floor(" + a + "/" + b + "))";
            return "(" + a + " " + n.op + " " + b + ")";
        }
        case Node::Call: {
            if (n.reduction) {
                Variable v;
                v.kind = Variable::Reduced;
                v.array = &job_.reduced.at(index);
                return var(v, "r" + std::to_string(index));
            }
            std::string t = n.fn->exprtk;
            for (std::size_t k = n.args.size(); k-- > 0;) {
                const std::string key = "$" + std::to_string(k);
                const std::string a = emit(n.args[k]);
                for (std::size_t at = t.find(key); at != std::string::npos; at = t.find(key, at + a.size()))
                    t.replace(at, key.size(), a);
            }
            return t;
        }
        }
        return {};
    }

    std::vector<Variable> variables;

private:
    std::string var(const Variable& v, const std::string& key) {
        if (const auto it = keys_.find(key); it != keys_.end()) return "v" + std::to_string(it->second);
        keys_[key] = variables.size();
        variables.push_back(v);
        return "v" + std::to_string(variables.size() - 1);
    }

    double headerValue(const Node& n) {
        Source& s = job_.sources[n.operand];
        const std::string input = p_.inputs[n.input].label + (n.layer.empty() ? std::string() : "['" + n.layer + "']");
        if (std::optional<double> v = s.layer->metadata().number(n.op)) return *v;
        if (!s.primaryRead) {
            const Operand& op = bound_.operands[n.operand];
            s.primary = op.primary ? op.primary(*s.layer) : readPrimary(*s.layer);
            s.primaryRead = true;
        }
        if (s.primary)
            if (std::optional<double> v = s.primary->number(n.op)) return *v;
        const bool present = s.layer->metadata().find(n.op) || (s.primary && s.primary->find(n.op));
        throw MathError(present ? input + "." + n.op + " is not a number"
                                : input + " has no header keyword " + n.op +
                                      (s.layer->name.empty() ? std::string() : " (layer " + s.layer->name + ")"),
                        n.begin, n.end);
    }

    const Parsed& p_;
    LayerJob& job_;
    const Bound& bound_;
    std::map<std::string, std::size_t> keys_;
};

/// Reads row y of plane p of a variable into `row` (length w of the output),
/// broadcasting along whatever has size 1.
void fillRow(const Variable& v, std::size_t p, std::size_t y, std::size_t w, double* row) {
    switch (v.kind) {
    case Variable::Scalar:
        std::fill(row, row + w, v.value);
        return;
    case Variable::Reduced: {
        const Shape& s = v.array->shape;
        const std::size_t base = ((s.p == 1 ? 0 : p) * s.h + (s.h == 1 ? 0 : y)) * s.w;
        if (s.w == 1) std::fill(row, row + w, v.array->data[base]);
        else std::copy(v.array->data.begin() + static_cast<std::ptrdiff_t>(base),
                       v.array->data.begin() + static_cast<std::ptrdiff_t>(base + w), row);
        return;
    }
    case Variable::Image: {
        const Layer& l = *v.layer;
        const std::size_t planes = std::max<std::size_t>(1, l.planeCount());
        const PlaneView view = planeView(*l.document, planes == 1 ? 0 : p);
        const std::size_t yy = view.height == 1 ? 0 : y;
        fv::detail::visitPlane(view, [&](const auto* data) {
            const auto* r = data + static_cast<std::ptrdiff_t>(yy) * view.strideY;
            if (view.width == 1) {
                const double s = static_cast<double>(r[0]);
                std::fill(row, row + w, view.blank && s == *view.blank ? kNaN : s);
                return;
            }
            // NaN and infinities pass through; the blank value becomes NaN.
            for (std::size_t x = 0; x < w; ++x) {
                const double s = static_cast<double>(r[static_cast<std::ptrdiff_t>(x) * view.strideX]);
                row[x] = view.blank && s == *view.blank ? kNaN : s;
            }
        });
        return;
    }
    }
}

/// Evaluates node `index` over `shape`, calling sink(p, y, row) for every
/// row, on several threads (each with its own compiled kernel).
template <typename Sink>
void run(const Parsed& p, int index, LayerJob& job, const Bound& bound, const Shape& shape, Sink&& sink);

void computeReductions(const Parsed& p, int index, LayerJob& job, const Bound& bound);

Array reduce(const Node& n, const Array& in, const Shape& outShape, double q) {
    Array out;
    out.shape = outShape;
    out.data.assign(outShape.size(), kNaN);
    const Reduce r = n.fn->reduce;
    const bool skip = n.fn->skipNaN;
    const double ddof = n.ddof.value_or(0.0);
    // Which input elements go into output element o: those whose index
    // equals o's in every dimension the output keeps.
    const Shape& is = in.shape;
    std::vector<std::vector<double>> groups(outShape.size());
    for (std::size_t pp = 0; pp < is.p; ++pp)
        for (std::size_t y = 0; y < is.h; ++y)
            for (std::size_t x = 0; x < is.w; ++x) {
                const std::size_t o = ((outShape.p == 1 ? 0 : pp) * outShape.h + (outShape.h == 1 ? 0 : y)) * outShape.w +
                                      (outShape.w == 1 ? 0 : x);
                groups[o].push_back(in.data[(pp * is.h + y) * is.w + x]);
            }
    for (std::size_t o = 0; o < groups.size(); ++o) {
        std::vector<double>& g = groups[o];
        if (skip) std::erase_if(g, [](double v) { return std::isnan(v); });
        else if (std::any_of(g.begin(), g.end(), [](double v) { return std::isnan(v); })) {
            out.data[o] = kNaN;
            continue;
        }
        if (g.empty()) {
            out.data[o] = r == Reduce::Sum ? 0.0 : kNaN;
            continue;
        }
        const double count = static_cast<double>(g.size());
        double v = kNaN;
        switch (r) {
        case Reduce::Sum:
        case Reduce::Mean: {
            double s = 0;
            for (double x : g) s += x;
            v = r == Reduce::Sum ? s : s / count;
            break;
        }
        case Reduce::Min:
            v = *std::min_element(g.begin(), g.end());
            break;
        case Reduce::Max:
            v = *std::max_element(g.begin(), g.end());
            break;
        case Reduce::Std:
        case Reduce::Var: {
            double s = 0;
            for (double x : g) s += x;
            const double mean = s / count;
            double ss = 0;
            for (double x : g) ss += (x - mean) * (x - mean);
            const double var = count - ddof > 0 ? ss / (count - ddof) : kNaN;
            v = r == Reduce::Var ? var : std::sqrt(var);
            break;
        }
        case Reduce::Median:
        case Reduce::Percentile: {
            // numpy's default ("linear") interpolation between order statistics.
            const double frac = r == Reduce::Median ? 0.5 : q / 100.0;
            const double pos = frac * (count - 1);
            const std::size_t lo = static_cast<std::size_t>(std::floor(pos));
            const std::size_t hi = std::min(lo + 1, g.size() - 1);
            std::nth_element(g.begin(), g.begin() + static_cast<std::ptrdiff_t>(lo), g.end());
            const double a = g[lo];
            double b = a;
            if (hi != lo) b = *std::min_element(g.begin() + static_cast<std::ptrdiff_t>(lo) + 1, g.end());
            v = a + (b - a) * (pos - static_cast<double>(lo));
            break;
        }
        }
        out.data[o] = v;
    }
    return out;
}

void computeReductions(const Parsed& p, int index, LayerJob& job, const Bound& bound) {
    const Node& n = p.nodes[static_cast<std::size_t>(index)];
    if (n.kind == Node::Call && n.reduction) {
        if (job.reduced.count(index)) return;
        computeReductions(p, n.args[0], job, bound);   // reductions inside its argument first
        const Shape argShape = job.shapes.at(n.args[0]);
        Array arg;
        arg.shape = argShape;
        arg.data.resize(argShape.size());
        run(p, n.args[0], job, bound, argShape, [&](std::size_t pp, std::size_t y, const double* row) {
            std::copy(row, row + argShape.w, arg.data.begin() + static_cast<std::ptrdiff_t>((pp * argShape.h + y) * argShape.w));
        });
        double q = 0;
        if (n.fn->reduce == Reduce::Percentile) {
            const Node& qn = p.nodes[static_cast<std::size_t>(n.args[1])];
            q = qn.kind == Node::Number ? qn.value : -p.nodes[static_cast<std::size_t>(qn.args[0])].value;
            if (q < 0 || q > 100) throw MathError("q is from 0 to 100", qn.begin, qn.end);
        }
        job.reduced[index] = reduce(n, arg, job.shapes.at(index), q);
        return;
    }
    for (const int a : n.args) computeReductions(p, a, job, bound);
}

template <typename Sink>
void run(const Parsed& p, int index, LayerJob& job, const Bound& bound, const Shape& shape, Sink&& sink) {
    computeReductions(p, index, job, bound);
    Emitter emitter(p, job, bound);
    const std::string text = emitter.emit(index);
    const std::vector<Variable> vars = emitter.variables;
    const std::size_t rows = shape.p * shape.h;
    const std::size_t hw = std::max(1u, std::thread::hardware_concurrency());
    const std::size_t threads = std::clamp<std::size_t>(shape.size() / 65536, 1, std::min<std::size_t>(hw, rows));
    std::atomic<std::size_t> next{0};
    std::mutex errorMutex;
    std::exception_ptr error;
    auto work = [&] {
        try {
            detail::Kernel kernel(text, vars.size());
            std::vector<std::vector<double>> in(vars.size(), std::vector<double>(shape.w));
            std::vector<double> out(shape.w);
            std::vector<double*> slots;
            for (std::size_t k = 0; k < vars.size(); ++k) slots.push_back(&kernel.variable(k));
            for (std::size_t r = next++; r < rows; r = next++) {
                const std::size_t pp = r / shape.h, y = r % shape.h;
                for (std::size_t k = 0; k < vars.size(); ++k) fillRow(vars[k], pp, y, shape.w, in[k].data());
                for (std::size_t x = 0; x < shape.w; ++x) {
                    for (std::size_t k = 0; k < vars.size(); ++k) *slots[k] = in[k][x];
                    out[x] = kernel.value();
                }
                sink(pp, y, out.data());
            }
        } catch (...) {
            const std::lock_guard lock(errorMutex);
            if (!error) error = std::current_exception();
            next = rows;   // the others stop too
        }
    };
    if (threads == 1) {
        work();
    } else {
        std::vector<std::thread> pool;
        for (std::size_t t = 0; t < threads; ++t) pool.emplace_back(work);
        for (std::thread& t : pool) t.join();
    }
    if (error) {
        try {
            std::rethrow_exception(error);
        } catch (const MathError&) {
            throw;
        } catch (const std::exception& e) {
            throw MathError(std::string("the expression could not be evaluated: ") + e.what());
        }
    }
}

Metadata resultHeader(const Metadata& from, const std::string& expression) {
    Metadata out;
    // The values are physical numbers now: no scaling or blank value.
    static const std::set<std::string> drop{"BSCALE", "BZERO", "BLANK", "BITPIX"};
    for (const MetadataRecord& r : from.records())
        if (!drop.count(r.key)) out.append(r);
    out.append({"HISTORY", "", "FVoyager Image Math: " + expression});
    return out;
}

} // namespace

std::string Plan::summary() const {
    std::ostringstream o;
    const char* t = type == ResultType::Float64 ? "float64" : "float32";
    if (layers.empty()) return "nothing";
    if (layers.size() > 1) o << layers.size() << " layers";
    bool same = true;
    for (const LayerPlan& l : layers)
        same = same && l.width == layers[0].width && l.height == layers[0].height && l.planes == layers[0].planes;
    if (same) {
        if (layers.size() > 1) o << ", ";
        o << layers[0].width << " × " << layers[0].height;
        if (layers[0].planes > 1) o << " × " << layers[0].planes;
    }
    o << ", " << t;
    return o.str();
}

std::vector<Input> inputs(std::string_view expression) {
    return Parser(expression).parse().inputs;
}

std::string quoteName(const std::string& name) {
    if (name.empty() || name.find('`') != std::string::npos) return {};
    const std::vector<Token> t = tokenize(name);
    if (t.size() == 1 && t[0].kind == TokenKind::Input && t[0].text == name) return name;
    return "`" + name + "`";
}

std::optional<std::string> renameInput(const std::string& expression, const std::string& from, const std::string& to) {
    const std::string written = quoteName(to);
    if (written.empty()) return std::nullopt;
    std::string out = expression;
    const std::vector<Token> tokens = tokenize(expression);
    for (auto it = tokens.rbegin(); it != tokens.rend(); ++it)
        if ((it->kind == TokenKind::Input || it->kind == TokenKind::QuotedInput) && it->text == from)
            out.replace(it->begin, it->end - it->begin, written);
    return out;
}

Plan plan(const Request& request, const Resolver& resolve) {
    return makePlan(bind(request, resolve), request.type);
}

Result evaluate(const Request& request, const Resolver& resolve) {
    Bound b = bind(request, resolve);
    for (Operand& op : b.operands)   // images read in parts: whole now, within the limit
        for (Layer& l : op.frame.layers())
            if (const auto p = io::filePixels(l)) {
                try {
                    l.document = p->readWhole();
                } catch (const std::runtime_error& e) {
                    throw MathError(e.what());
                }
                l.remote.reset();
            }
    Result result;
    result.plan = makePlan(b, request.type);
    const Frame& refFrame = b.operands[b.reference].frame;
    result.frame.setLayoutName(refFrame.layoutName());
    const bool f64 = request.type == ResultType::Float64;
    for (LayerJob& job : b.jobs) {
        const Layer& ref = refFrame.layers()[job.referenceLayer];
        const Shape s = job.shape;
        dip::UnsignedArray sizes{s.w, s.h};
        if (s.p > 1) sizes.push_back(s.p);
        dip::Image image(sizes, 1, f64 ? dip::DT_DFLOAT : dip::DT_SFLOAT);
        const dip::IntegerArray strides = image.Strides();
        auto* origin = static_cast<std::uint8_t*>(image.Origin());
        const std::size_t bytes = f64 ? sizeof(double) : sizeof(float);
        run(b.parsed, b.parsed.root, job, b, s, [&](std::size_t pp, std::size_t y, const double* row) {
            std::uint8_t* at = origin + (static_cast<std::ptrdiff_t>(y) * strides[1] +
                                         (s.p > 1 ? static_cast<std::ptrdiff_t>(pp) * strides[2] : 0)) *
                                            static_cast<std::ptrdiff_t>(bytes);
            if (f64) {
                auto* d = reinterpret_cast<double*>(at);
                for (std::size_t x = 0; x < s.w; ++x) d[static_cast<std::ptrdiff_t>(x) * strides[0]] = row[x];
            } else {
                auto* d = reinterpret_cast<float*>(at);
                for (std::size_t x = 0; x < s.w; ++x) d[static_cast<std::ptrdiff_t>(x) * strides[0]] = static_cast<float>(row[x]);
            }
        });
        Provenance prov;
        prov.hduName = ref.name;
        auto document = std::make_shared<ImageDocument>(image, resultHeader(ref.metadata(), request.expression), prov);
        Layer layer;
        layer.name = ref.name;
        layer.document = std::move(document);
        layer.toFrame = ref.toFrame;
        // These describe the reference's pixels: they hold
        // when the result has its size (not when a reduction shrank it).
        if (s.w == ref.width() && s.h == ref.height()) {
            layer.crop = ref.crop;
            layer.scan = ref.scan;
            layer.ccd = ref.ccd;
        }
        layer.label = ref.label;
        layer.ignoredSections = ref.ignoredSections;
        layer.visible = ref.visible;
        result.frame.layers().push_back(std::move(layer));
    }
    return result;
}

} // namespace fv::math
