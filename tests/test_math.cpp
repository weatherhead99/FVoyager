// Image Math: tokens, inputs, evaluation with broadcasting, reductions,
// header values, bindings and per-layer matching (docs/DESIGN.md §7).

#include "testing.h"

#include "fv/core/ImageDocument.h"
#include "fv/core/ImageMath.h"
#include "fv/core/ImagePlane.h"

#include <cmath>
#include <map>
#include <memory>

using namespace fv;
using namespace fv::math;

namespace {

/// A w × h float image with value f(x, y), optionally with a header.
template <typename F>
std::shared_ptr<ImageDocument> image(std::size_t w, std::size_t h, F f, Metadata md = {}, dip::DataType type = dip::DT_SFLOAT) {
    dip::Image img({w, h}, 1, dip::DT_DFLOAT);
    auto* d = static_cast<double*>(img.Origin());
    for (std::size_t y = 0; y < h; ++y)
        for (std::size_t x = 0; x < w; ++x) d[y * w + x] = f(static_cast<double>(x), static_cast<double>(y));
    img.Convert(type);
    return std::make_shared<ImageDocument>(img, md);
}

Layer layer(std::string name, std::shared_ptr<ImageDocument> doc, std::string label = {}) {
    Layer l;
    l.name = std::move(name);
    l.document = std::move(doc);
    l.label = std::move(label);
    return l;
}

Frame frameOf(std::vector<Layer> layers) {
    Frame f;
    f.layers() = std::move(layers);
    return f;
}

/// A resolver over a map of frames.
struct Images {
    std::map<std::string, Frame> frames;
    Resolver resolver() const {
        return [this](const std::string& name) -> std::optional<Operand> {
            const auto it = frames.find(name);
            if (it == frames.end()) return std::nullopt;
            Operand op;
            op.frame = it->second;
            op.primary = [](const Layer&) -> std::optional<Metadata> {
                Metadata m;
                m.append({"EXPTIME", "2.5", ""});
                return m;
            };
            return op;
        };
    }
};

double at(const Frame& f, std::size_t layerIndex, std::size_t x, std::size_t y) {
    return sampleAt(planeView(*f.layers()[layerIndex].document), x, y).value_or(std::nan(""));
}

bool isNan(const Frame& f, std::size_t layerIndex, std::size_t x, std::size_t y) {
    return !sampleAt(planeView(*f.layers()[layerIndex].document), x, y);
}

void testTokens() {
    const std::vector<Token> t = tokenize("mean(flat1, axis=1) - `mef[AMPB]`.EXPTIME ** 2");
    std::vector<TokenKind> kinds;
    for (const Token& k : t)
        if (k.kind != TokenKind::Space) kinds.push_back(k.kind);
    FV_CHECK((kinds == std::vector<TokenKind>{TokenKind::Reduction, TokenKind::Open, TokenKind::Input, TokenKind::Comma,
                                               TokenKind::Keyword, TokenKind::Assign, TokenKind::Number, TokenKind::Close,
                                               TokenKind::Operator, TokenKind::QuotedInput, TokenKind::Header,
                                               TokenKind::Operator, TokenKind::Number}));
    // Brackets know their partners.
    FV_CHECK(t[1].kind == TokenKind::Open && t[t[1].partner].kind == TokenKind::Close);
    // A quoted name keeps its text without the backquotes; a header its keyword.
    bool quoted = false, header = false;
    for (const Token& k : t) {
        quoted = quoted || (k.kind == TokenKind::QuotedInput && k.text == "mef[AMPB]");
        header = header || (k.kind == TokenKind::Header && k.text == "EXPTIME");
    }
    FV_CHECK(quoted && header);
    // Errors are tokens, not exceptions.
    const std::vector<Token> bad = tokenize("foo(a) + b[1] + `open");
    int errors = 0;
    for (const Token& k : bad) errors += k.kind == TokenKind::Error;
    FV_CHECK(errors == 2);   // unknown function, unclosed backquote ('[' and ']' pick a layer)
    // An unmatched bracket has no partner.
    const std::vector<Token> open = tokenize("(a + (b)");
    FV_CHECK(open[0].partner == Token::npos);
    // Functions and constants are listed for completion.
    bool mean = false;
    for (const FunctionInfo& f : functions()) mean = mean || (f.name == "mean" && f.reduction);
    FV_CHECK(mean && constants().size() == 3);
}

void testInputs() {
    const std::vector<Input> in = inputs("(A - B) / 2 + A.EXPTIME + `flat 1` - max(A, 3)");
    FV_CHECK(in.size() == 3);
    const std::vector<std::string> keywords{"EXPTIME"};   // named: GCC 16 warns falsely about a temporary
    FV_CHECK(in[0].label == "A" && in[0].keywords == keywords);
    FV_CHECK(in[1].label == "B" && in[2].label == "flat 1");
    FV_CHECK(in[0].begin == 1 && in[0].end == 2);
    // Parse errors say where.
    try {
        inputs("A + * B");
        FV_CHECK(false);
    } catch (const MathError& e) {
        FV_CHECK(e.begin() == 4 && e.end() == 5);
    }
    FV_CHECK_THROWS(inputs("mean(A, axis=1"), MathError);
    FV_CHECK_THROWS(inputs("A ="), MathError);
    FV_CHECK_THROWS(inputs("sqrt(A, B)"), MathError);
    FV_CHECK_THROWS(inputs("mean(A, bogus=1)"), MathError);
    FV_CHECK_THROWS(inputs(""), MathError);
}

void testBitwise() {
    Images im;
    // 0, 1, 2, … 11, and the same less 6.5: not whole.
    im.frames["n"] = Frame::single(image(4, 3, [](double x, double y) { return 4 * y + x; }));
    im.frames["half"] = Frame::single(image(4, 3, [](double x, double y) { return 4 * y + x - 6.5; }));
    const auto value = [&](const std::string& e, std::size_t x = 3, std::size_t y = 2) {   // n is 11 there
        return at(evaluate({e, {}, ResultType::Float64}, im.resolver()).frame, 0, x, y);
    };
    FV_CHECK(value("n << 4") == 176.0 && value("n >> 1") == 5.0 && value("n >> 4") == 0.0);
    FV_CHECK(value("left_shift(n, 4)") == 176.0 && value("right_shift(n, 1)") == 5.0);
    FV_CHECK(value("2 << n", 2, 0) == 8.0);   // by an image
    // Python's precedence: + first, comparisons last; from the left.
    FV_CHECK(value("0*n + 1 << 2 + 1") == 8.0 && value("n >> 1 == 5") == 1.0 && value("n << 3 >> 1") == 44.0);
    FV_CHECK(value("n>>1>4") == 1.0 && value("n<<1<=22") == 1.0);
    // Negative numbers round down, as in numpy.
    FV_CHECK(value("-n >> 1") == -6.0 && value("-n << 1") == -22.0 && value("0*n - 1 >> 5000") == -1.0);
    // Past 32 bits.
    FV_CHECK(value("n << 40") == 11.0 * 1099511627776.0 && value("(n << 40) >> 40") == 11.0);

    FV_CHECK(value("bitwise_and(n, 6)") == 2.0 && value("bitwise_or(n, 4)") == 15.0 && value("bitwise_xor(n, 3)") == 8.0);
    FV_CHECK(value("bitwise_not(n)") == -12.0 && value("bitwise_and(n, bitwise_not(1))") == 10.0);
    FV_CHECK(value("bitwise_or(n << 8, n)") == 2827.0);
    FV_CHECK(value("n & 4") == 1.0 && value("~n") == 0.0);   // & | ~ stay logical

    // No result where a value has no bits, or the shift is negative.
    for (const char* e : {"half << 1", "half >> 1", "bitwise_and(half, 1)", "bitwise_not(half)", "n << -1", "n >> 0.5",
                          "n*nan >> 1", "bitwise_or(n, inf)", "bitwise_and(0*n + 2**60, 1)"})
        FV_CHECK(std::isnan(value(e)));
    FV_CHECK(value("trunc(half) << 1") == 8.0);
    // Where, for the editor to mark.
    try {
        inputs("n << * 2");
        FV_CHECK(false);
    } catch (const MathError& e) {
        FV_CHECK(e.begin() == 5 && e.end() == 6);
    }
}

void testArithmetic() {
    Images im;
    im.frames["flat1"] = Frame::single(image(4, 3, [](double x, double y) { return 10 * y + x; }));
    im.frames["flat2"] = Frame::single(image(4, 3, [](double, double) { return 2.0; }));
    Result r = evaluate({"flat1 - flat2", {}, ResultType::Float32}, im.resolver());
    FV_CHECK(r.frame.layers().size() == 1);
    FV_CHECK(r.frame.layers()[0].document->image().DataType() == dip::DT_SFLOAT);
    FV_CHECK(at(r.frame, 0, 3, 2) == 21.0);
    FV_CHECK(r.plan.summary() == "4 × 3, float32");
    // numpy precedence: -x**2 is -(x**2); ** is right-associative.
    r = evaluate({"-flat2**2 + 2**3**2", {}, ResultType::Float64}, im.resolver());
    FV_CHECK(at(r.frame, 0, 0, 0) == 508.0);
    FV_CHECK(r.frame.layers()[0].document->image().DataType() == dip::DT_DFLOAT);
    // Python's % and //, comparisons, where, & and ~.
    r = evaluate({"(flat1 - 5) % 3 + 10 * ((flat1 - 5) // 3)", {}, ResultType::Float64}, im.resolver());
    FV_CHECK(at(r.frame, 0, 0, 0) == 1.0 + 10 * -2.0);   // -5 % 3 = 1, -5 // 3 = -2
    r = evaluate({"where((flat1 > 10) & ~(flat1 > 20), flat1, nan)", {}, ResultType::Float32}, im.resolver());
    FV_CHECK(isNan(r.frame, 0, 0, 0) && at(r.frame, 0, 2, 1) == 12.0 && isNan(r.frame, 0, 1, 2));
    // Functions and constants.
    r = evaluate({"clip(flat1, 2, 5) + minimum(flat2, 1) + max(flat2, 3, 4) + isnan(nan) + sqrt(flat2**2)", {},
                  ResultType::Float64},
                 im.resolver());
    FV_CHECK(at(r.frame, 0, 3, 2) == 5 + 1 + 4 + 1 + 2);
}

void testBroadcastingAndReductions() {
    Images im;
    // Row y holds y*10 + x: each row's mean is 10y + 1.5; each column's mean is 10 + x.
    im.frames["raw"] = Frame::single(image(4, 3, [](double x, double y) { return 10 * y + x; }));
    Result r = evaluate({"raw - mean(raw, axis=1)", {}, ResultType::Float64}, im.resolver());
    FV_CHECK_NEAR(at(r.frame, 0, 0, 2), -1.5, 1e-12);
    FV_CHECK_NEAR(at(r.frame, 0, 3, 0), 1.5, 1e-12);
    r = evaluate({"raw - mean(raw, axis='y')", {}, ResultType::Float64}, im.resolver());
    FV_CHECK_NEAR(at(r.frame, 0, 2, 0), -10.0, 1e-12);
    // Without an axis: one value for the whole image; nested reductions.
    r = evaluate({"raw - mean(raw) + std(raw - mean(raw, axis=-1), axis=1)", {}, ResultType::Float64}, im.resolver());
    FV_CHECK_NEAR(at(r.frame, 0, 0, 0), 0 - 11.5 + std::sqrt(1.25), 1e-12);
    // A reduced result keeps the reduced axis with size 1.
    r = evaluate({"median(raw, axis=0)", {}, ResultType::Float64}, im.resolver());
    FV_CHECK(r.frame.layers()[0].width() == 4 && r.frame.layers()[0].height() == 1);
    FV_CHECK(at(r.frame, 0, 1, 0) == 11.0);
    r = evaluate({"percentile(raw, 25, axis=1) + var(raw, ddof=1) * 0", {}, ResultType::Float64}, im.resolver());
    FV_CHECK_NEAR(at(r.frame, 0, 0, 2), 20.75, 1e-12);
    // NaN: plain reductions give NaN, nan… ones skip it.
    im.frames["holes"] = Frame::single(image(2, 1, [](double x, double) { return x == 0 ? std::nan("") : 4.0; }));
    r = evaluate({"mean(holes) + 0 * holes", {}, ResultType::Float64}, im.resolver());
    FV_CHECK(isNan(r.frame, 0, 1, 0));
    r = evaluate({"nanmean(holes) + 0 * nan_to_zero", {{"nan_to_zero", "holes"}}, ResultType::Float64}, im.resolver());
    FV_CHECK(isNan(r.frame, 0, 0, 0) && at(r.frame, 0, 1, 0) == 4.0);
    r = evaluate({"0 * holes + 0 / holes", {}, ResultType::Float64}, im.resolver());   // not folded to 0
    FV_CHECK(isNan(r.frame, 0, 0, 0) && at(r.frame, 0, 1, 0) == 0.0);
    // Shapes that do not broadcast name both.
    im.frames["small"] = Frame::single(image(3, 3, [](double, double) { return 1.0; }));
    try {
        evaluate({"raw + small", {}, ResultType::Float32}, im.resolver());
        FV_CHECK(false);
    } catch (const MathError& e) {
        FV_CHECK(std::string(e.what()).find("(3, 4) and (3, 3)") != std::string::npos);
    }
    FV_CHECK_THROWS(evaluate({"mean(raw, axis=2)", {}, ResultType::Float32}, im.resolver()), MathError);
}

void testHeadersAndBindings() {
    Images im;
    Metadata md;
    md.append({"GAIN", "1.5", ""});
    md.append({"OBJECT", "flat", ""});
    im.frames["flat1"] = Frame::single(image(2, 2, [](double, double) { return 6.0; }, md));
    im.frames["flat2"] = Frame::single(image(2, 2, [](double, double) { return 2.0; }));
    // The layer's header, then the primary header (here from the resolver).
    Result r = evaluate({"flat1 * flat1.GAIN / flat1.EXPTIME", {}, ResultType::Float64}, im.resolver());
    FV_CHECK_NEAR(at(r.frame, 0, 0, 0), 6 * 1.5 / 2.5, 1e-12);
    FV_CHECK_THROWS(evaluate({"flat1.OBJECT", {}, ResultType::Float32}, im.resolver()), MathError);
    FV_CHECK_THROWS(evaluate({"flat1 + flat1.NOPE", {}, ResultType::Float32}, im.resolver()), MathError);
    // Labels bound to images; an explicit binding wins over a name.
    r = evaluate({"(A - B) / 2", {{"A", "flat1"}, {"B", "flat2"}}, ResultType::Float32}, im.resolver());
    FV_CHECK(at(r.frame, 0, 1, 1) == 2.0);
    const std::vector<std::string> names{"flat1", "flat2"};   // named, as in testInputs
    FV_CHECK(r.plan.names == names);
    r = evaluate({"flat1 - flat2", {{"flat1", "flat2"}}, ResultType::Float32}, im.resolver());
    FV_CHECK(at(r.frame, 0, 0, 0) == 0.0);
    // Unknown names and bindings are errors at the input.
    try {
        evaluate({"flat1 + C", {}, ResultType::Float32}, im.resolver());
        FV_CHECK(false);
    } catch (const MathError& e) {
        FV_CHECK(e.begin() == 8 && e.end() == 9);
    }
    FV_CHECK_THROWS(evaluate({"A", {{"A", "gone"}}, ResultType::Float32}, im.resolver()), MathError);
    FV_CHECK_THROWS(evaluate({"1 + 2", {}, ResultType::Float32}, im.resolver()), MathError);
    // Integers are read as numbers; their blank value is NaN.
    auto ints = image(2, 1, [](double x, double) { return x == 0 ? -1.0 : 7.0; }, {}, dip::DT_SINT16);
    ints->setBlankValue(-1.0);
    im.frames["ints"] = Frame::single(ints);
    r = evaluate({"ints / 2", {}, ResultType::Float32}, im.resolver());
    FV_CHECK(isNan(r.frame, 0, 0, 0) && at(r.frame, 0, 1, 0) == 3.5);
}

void testMosaics() {
    Images im;
    auto value = [](double v) { return [v](double, double) { return v; }; };
    // Two exposures of a two-amplifier detector, named alike.
    Layer e = layer("AMPE", image(3, 2, value(10)), "5E");
    e.toFrame = Affine2D::translation(0, 0);
    e.crop = PixelRect{1, 2, 0, 1};
    e.scan = ScanOrder{true, false, true};
    e.ccd = CcdSections{1, 0, 2, 2};
    Layer f = layer("AMPF", image(3, 2, value(20)), "5F");
    f.toFrame = Affine2D::translation(3, 0);
    im.frames["exp1"] = frameOf({e, f});
    im.frames["exp2"] = frameOf({layer("AMPF", image(3, 2, value(2))), layer("AMPE", image(3, 2, value(1)))});
    im.frames["bias"] = Frame::single(image(3, 2, value(0.5)));
    Result r = evaluate({"exp1 - exp2 - bias", {}, ResultType::Float32}, im.resolver());
    FV_CHECK(r.frame.layers().size() == 2);
    FV_CHECK(r.frame.layers()[0].name == "AMPE" && at(r.frame, 0, 0, 0) == 8.5);   // by name, not position
    FV_CHECK(at(r.frame, 1, 0, 0) == 17.5);
    // Placement, crop and label carry over from the reference.
    FV_CHECK(r.frame.layers()[1].toFrame.tx == 3.0 && r.frame.layers()[0].crop == e.crop);
    FV_CHECK(r.frame.layers()[0].label == "5E");
    FV_CHECK(r.frame.layers()[0].scan == e.scan && r.frame.layers()[0].ccd == e.ccd);
    FV_CHECK(!r.frame.layers()[1].scan && !r.frame.layers()[1].ccd);
    FV_CHECK(r.plan.reference == "exp1" && r.plan.summary() == "2 layers, 3 × 2, float32");
    // A single-layer first input: the result follows the first with several.
    r = evaluate({"bias + exp1", {}, ResultType::Float32}, im.resolver());
    FV_CHECK(r.plan.reference == "exp1" && r.frame.layers().size() == 2);
    // By label when the names differ.
    im.frames["relabelled"] = frameOf({layer("5 AMPF", image(3, 2, value(3)), "5F"),
                                       layer("5 AMPE", image(3, 2, value(4)), "5E")});
    r = evaluate({"exp1 - relabelled", {}, ResultType::Float32}, im.resolver());
    FV_CHECK(at(r.frame, 0, 0, 0) == 6.0 && at(r.frame, 1, 0, 0) == 17.0);
    // Layers missing from an input are left out, with a note.
    im.frames["partial"] = frameOf({layer("AMPF", image(3, 2, value(1))), layer("AMPG", image(3, 2, value(1))),
                                    layer("AMPH", image(3, 2, value(1)))});
    r = evaluate({"exp1 - partial", {}, ResultType::Float32}, im.resolver());
    FV_CHECK(r.frame.layers().size() == 1 && r.frame.layers()[0].name == "AMPF");
    FV_CHECK(r.plan.notes.size() == 1 && r.plan.notes[0].find("AMPE") != std::string::npos);
    // plan() works it out without computing.
    const Plan p = plan({"exp1 * 2", {}, ResultType::Float64}, im.resolver());
    FV_CHECK(p.layers.size() == 2 && p.summary() == "2 layers, 3 × 2, float64");
}

void testLayerSelector() {
    Images im;
    auto value = [](double v) { return [v](double, double) { return v; }; };
    Metadata eh;
    eh.append({"GAIN", "2.5", ""});
    Layer e = layer("AMPE", image(3, 2, value(10), eh), "5E");
    Layer f = layer("AMPF", image(3, 2, value(20)), "5F");
    f.toFrame = Affine2D::translation(3, 0);
    im.frames["exp1"] = frameOf({e, f});
    im.frames["exp2"] = frameOf({layer("AMPE", image(3, 2, value(1))), layer("AMPF", image(3, 2, value(2)))});
    // One layer by name: a one-layer result, placed as that layer.
    Result r = evaluate({"exp1['AMPF'] * 2", {}, ResultType::Float32}, im.resolver());
    FV_CHECK(r.frame.layers().size() == 1 && at(r.frame, 0, 0, 0) == 40.0);
    FV_CHECK(r.frame.layers()[0].name == "AMPF" && r.frame.layers()[0].toFrame.tx == 3.0);
    FV_CHECK(r.plan.reference == "exp1" && (r.plan.names == std::vector<std::string>{"exp1"}));
    // By profile label, and two layers of one image.
    r = evaluate({"exp1[\"5F\"] - exp1['AMPE']", {}, ResultType::Float32}, im.resolver());
    FV_CHECK(r.frame.layers().size() == 1 && at(r.frame, 0, 0, 0) == 10.0);
    // A picked layer applies to every layer of a mosaic used whole.
    r = evaluate({"exp2 + exp1['AMPE']", {}, ResultType::Float32}, im.resolver());
    FV_CHECK(r.frame.layers().size() == 2 && at(r.frame, 0, 0, 0) == 11.0 && at(r.frame, 1, 0, 0) == 12.0);
    // Its header, and through a label.
    r = evaluate({"A['AMPE'] / A['AMPE'].GAIN", {{"A", "exp1"}}, ResultType::Float32}, im.resolver());
    FV_CHECK(at(r.frame, 0, 0, 0) == 4.0);
    // No such layer: an error naming the image's layers, at the selector.
    try {
        (void)plan({"exp1 + exp1['AMPX']", {}, ResultType::Float32}, im.resolver());
        FV_CHECK(false);
    } catch (const MathError& err) {
        const std::string what = err.what();
        FV_CHECK(what.find("AMPE (5E)") != std::string::npos && what.find("AMPF (5F)") != std::string::npos);
        FV_CHECK(err.begin() == 7 && err.end() == 19);
    }
    FV_CHECK_THROWS((void)plan({"exp1[AMPE]", {}, ResultType::Float32}, im.resolver()), MathError);
    FV_CHECK_THROWS((void)plan({"exp1['AMPE'", {}, ResultType::Float32}, im.resolver()), MathError);
    // Tokens: brackets partnered, for the editor.
    const std::vector<Token> t = tokenize("a['x']");
    FV_CHECK(t.size() == 4 && t[1].kind == TokenKind::SelectOpen && t[1].partner == 3 && t[3].partner == 1);
    FV_CHECK((inputs("a['x'] + a['y']").at(0).layers == std::vector<std::string>{"x", "y"}));
}

void testThreads() {
    // Large enough to run on several threads; every row computed once.
    Images im;
    im.frames["big"] = Frame::single(image(512, 600, [](double x, double y) { return x + 1000 * y; }));
    const Result r = evaluate({"big * 2 - mean(big, axis=1)", {}, ResultType::Float64}, im.resolver());
    double worst = 0;
    for (std::size_t y = 0; y < 600; y += 37)
        for (std::size_t x = 0; x < 512; x += 51)
            worst = std::max(worst, std::abs(at(r.frame, 0, x, y) - (2 * (x + 1000.0 * y) - (255.5 + 1000.0 * y))));
    FV_CHECK(worst < 1e-9);
}

} // namespace

int main() {
    fv::test::run("tokens", testTokens);
    fv::test::run("inputs", testInputs);
    fv::test::run("arithmetic", testArithmetic);
    fv::test::run("bitwise operations", testBitwise);
    fv::test::run("broadcasting and reductions", testBroadcastingAndReductions);
    fv::test::run("headers and bindings", testHeadersAndBindings);
    fv::test::run("mosaics", testMosaics);
    fv::test::run("layer selector", testLayerSelector);
    fv::test::run("threads", testThreads);
    return fv::test::report();
}
