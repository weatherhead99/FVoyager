// The Windows C runtime declares its own extern "C" wcsset(), an old name of
// _wcsset(), which clashes with wcslib's. This hides the CRT's old names; it
// must come before every #include. Set here and not on the wcslib target,
// because HDF5's and Ceres's headers need others of them (off_t, j0).
#ifdef _MSC_VER
#define _CRT_DECLARE_NONSTDC_NAMES 0
#endif

#include "fv/core/Wcs.h"

#include "ParseNumber.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <mutex>
#include <string_view>

#ifdef FV_HAVE_WCSLIB
#include <wcslib/wcs.h>
#include <wcslib/wcserr.h>
#include <wcslib/wcsfix.h>
#include <wcslib/wcshdr.h>
#include <wcslib/wcsmath.h>
#endif

namespace fv {

namespace {

constexpr std::size_t kCard = 80;

bool readsAsNumber(std::string_view text) {
    if (text.empty()) return false;
    std::string s(text);
    for (char& c : s)
        if (c == 'D' || c == 'd') c = 'E';   // FITS allows a D exponent
    if (s.front() == '+') s.erase(0, 1);
    double value = 0.0;
    return detail::parseDouble(s, value);
}

/// The value as it goes in a card: numbers (D exponent as E) and logicals
/// bare, the rest quoted with '' for '.
std::string cardValue(const std::string& value) {
    if (value == "T" || value == "F") return value;
    if (readsAsNumber(value)) {
        std::string out = value;
        for (char& c : out)
            if (c == 'D' || c == 'd') c = 'E';
        return out;
    }
    std::string out = "'";
    for (char c : value) {
        out += c;
        if (c == '\'') out += '\'';
    }
    return out + "'";
}

/// Whether the header has keywords of description `alt`: the core WCS keys
/// with an axis number, ending in the letter for an alternate.
[[maybe_unused]] bool hasWcsKeywords(const Metadata& header, char alt) {
    static constexpr std::string_view kPrefixes[] = {"CTYPE", "CRVAL", "CRPIX", "CDELT", "CUNIT", "CD", "PC"};
    for (const MetadataRecord& r : header.records()) {
        std::string_view key = r.key;
        if (alt != ' ') {
            if (key.empty() || key.back() != alt) continue;
            key.remove_suffix(1);
        }
        if (key.empty() || !std::isdigit(static_cast<unsigned char>(key.back()))) continue;
        for (std::string_view prefix : kPrefixes) {
            if (!key.starts_with(prefix)) continue;
            const std::string_view rest = key.substr(prefix.size());
            if (!rest.empty() && std::all_of(rest.begin(), rest.end(), [](char c) {
                    return std::isdigit(static_cast<unsigned char>(c)) || c == '_';
                }))
                return true;
        }
    }
    return false;
}

[[maybe_unused]] std::string altText(char alt) { return alt == ' ' ? std::string("primary") : std::string("'") + alt + "'"; }

} // namespace

std::string headerCards(const Metadata& header) {
    std::string out;
    for (const MetadataRecord& r : header.records()) {
        const std::string& key = r.key;
        if (key.empty() || key.size() > 8 || key == "COMMENT" || key == "HISTORY" || key == "END" ||
            key == "CONTINUE")
            continue;
        std::string card = key;
        card.resize(8, ' ');
        card += "= " + cardValue(r.value);
        if (card.size() > kCard) continue;
        card.resize(kCard, ' ');
        out += card;
    }
    return out;
}

struct Wcs::Impl {
    char alt = ' ';
    std::string name;
    std::vector<WcsAxis> axes;
    int lng = -1, lat = -1;
    bool linear = false;
    std::string sky;   // celestialSystem()
    mutable std::mutex mutex;   // wcslib may touch the wcsprm while transforming
#ifdef FV_HAVE_WCSLIB
    wcsprm wcs{};
    Impl() { wcs.flag = -1; }
    ~Impl() { wcsfree(&wcs); }
    /// Copies `src`, fixes and checks it, and fills in the summary. Throws
    /// WcsError. `header` (if given) is what `src` was parsed from.
    void adopt(wcsprm& src, char description, const Metadata* header);
#else
    Impl() = default;
#endif
    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;
};

Wcs::Wcs(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
Wcs::Wcs(Wcs&&) noexcept = default;
Wcs& Wcs::operator=(Wcs&&) noexcept = default;
Wcs::~Wcs() = default;

char Wcs::alt() const { return impl_->alt; }
const std::string& Wcs::name() const { return impl_->name; }
int Wcs::axisCount() const { return static_cast<int>(impl_->axes.size()); }
const std::vector<WcsAxis>& Wcs::axes() const { return impl_->axes; }
int Wcs::longitudeAxis() const { return impl_->lng; }
int Wcs::latitudeAxis() const { return impl_->lat; }
bool Wcs::linear() const { return impl_->linear; }
const std::string& Wcs::celestialSystem() const { return impl_->sky; }

std::optional<std::vector<double>> Wcs::pixelToWorld(double x, double y) const {
    const double pixel[2] = {x, y};
    return pixelToWorld(std::span<const double>(pixel, 2));
}

std::optional<Affine2D> Wcs::linearMap() const {
    if (!linear() || axisCount() < 2) return std::nullopt;
    const auto w00 = pixelToWorld(0.0, 0.0), w10 = pixelToWorld(1.0, 0.0), w01 = pixelToWorld(0.0, 1.0),
               w11 = pixelToWorld(1.0, 1.0);
    if (!w00 || !w10 || !w01 || !w11) return std::nullopt;
    const Affine2D m{(*w10)[0] - (*w00)[0], (*w01)[0] - (*w00)[0], (*w10)[1] - (*w00)[1], (*w01)[1] - (*w00)[1],
                     (*w00)[0], (*w00)[1]};
    // The first two world axes must not depend on further pixel axes.
    if (axisCount() > 2) {
        std::vector<double> pixel(static_cast<std::size_t>(axisCount()), 0.0);
        for (std::size_t i = 2; i < pixel.size(); ++i) pixel[i] = 1.0;
        const auto other = pixelToWorld(pixel);
        if (!other) return std::nullopt;
        const double tol = 1e-9 * (1.0 + std::abs((*w00)[0]) + std::abs((*w00)[1]));
        if (std::abs((*other)[0] - (*w00)[0]) > tol || std::abs((*other)[1] - (*w00)[1]) > tol) return std::nullopt;
    }
    // Affine, as a linear description must be.
    const auto [px, py] = m.apply(1.0, 1.0);
    const double tol = 1e-9 * (1.0 + std::abs(px) + std::abs(py));
    if (std::abs(px - (*w11)[0]) > tol || std::abs(py - (*w11)[1]) > tol) return std::nullopt;
    return m;
}

#ifdef FV_HAVE_WCSLIB

namespace {

/// Every description of the header, freed with wcsvfree.
struct Parsed {
    int nwcs = 0;
    wcsprm* wcs = nullptr;
    ~Parsed() {
        if (wcs) wcsvfree(&nwcs, &wcs);
    }
};

void enableErrors() {
    static std::once_flag once;
    std::call_once(once, [] { wcserr_enable(1); });
}

void parse(const Metadata& header, Parsed& out) {
    enableErrors();
    std::string cards = headerCards(header);
    const int nkeyrec = static_cast<int>(cards.size() / kCard);
    int nreject = 0;
    // wcslib's header parser was not reentrant before 7.x.
    static std::mutex parserMutex;
    const std::lock_guard lock(parserMutex);
    const int status = wcspih(cards.data(), nkeyrec, WCSHDR_all, 0, &nreject, &out.nwcs, &out.wcs);
    if (status == 2) throw WcsError("cannot parse the header's WCS: out of memory");
    if (status != 0) throw WcsError("cannot parse the header's WCS (wcspih status " + std::to_string(status) + ")");
}

std::string errorText(const wcsprm& wcs, int status) {
    if (wcs.err && wcs.err->msg[0] != '\0') return wcs.err->msg;
    // Not wcs_errmsg[status]: wcslib's headers do not mark its data
    // __declspec(dllimport), so a wcslib DLL (Conan on Windows) cannot give
    // it to us. With wcserr_enable(1), wcs.err has the message anyway.
    return "wcslib error " + std::to_string(status);
}

/// Whether the header gives a CDi_j keyword of description `alt` in row or
/// column `axis` (1-based) of an n-axis matrix.
bool givesCd(const Metadata& header, char alt, int axis, int n) {
    const std::string suffix = alt == ' ' ? std::string() : std::string(1, alt);
    for (int j = 1; j <= n; ++j)
        for (const std::string& key : {"CD" + std::to_string(axis) + "_" + std::to_string(j) + suffix,
                                       "CD" + std::to_string(j) + "_" + std::to_string(axis) + suffix})
            if (header.find(key)) return true;
    return false;
}

std::string trimmed(const char* text) {
    std::string s(text);
    while (!s.empty() && s.back() == ' ') s.pop_back();
    return s;
}

/// ds9's name for a description's celestial system (see
/// Wcs::celestialSystem). wcsset has filled in RADESYS and EQUINOX from
/// their defaults where the header gives none.
std::string skySystem(const wcsprm& w) {
    if (w.lng < 0 || w.lat < 0) return {};
    const std::string type = trimmed(w.lngtyp);
    if (type == "GLON") return "galactic";
    if (type == "ELON") return "ecliptic";
    if (type != "RA") return "the " + type + " system";
    std::string frame = trimmed(w.radesys);
    for (char& c : frame) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    const bool noEquinox = undefined(w.equinox);
    if (frame == "icrs") return "icrs";
    if (frame == "fk5" && (noEquinox || w.equinox == 2000.0)) return "fk5";
    if (frame == "fk4" && (noEquinox || w.equinox == 1950.0)) return "fk4";
    if (!noEquinox && (frame == "fk5" || frame == "fk4"))
        return frame + " (equinox " + std::to_string(static_cast<int>(std::lround(w.equinox))) + ")";
    return frame.empty() ? std::string("an unnamed RA/Dec system") : frame;
}

} // namespace

bool Wcs::available() { return true; }

std::vector<char> Wcs::alternates(const Metadata& header) {
    Parsed parsed;
    try {
        parse(header, parsed);
    } catch (const WcsError&) {
        return {};
    }
    std::vector<char> out;
    for (int i = 0; i < parsed.nwcs; ++i) {
        const char a = parsed.wcs[i].alt[0] == '\0' ? ' ' : parsed.wcs[i].alt[0];
        if (hasWcsKeywords(header, a) && std::find(out.begin(), out.end(), a) == out.end()) out.push_back(a);
    }
    std::sort(out.begin(), out.end());   // ' ' sorts before 'A'
    return out;
}

void Wcs::Impl::adopt(wcsprm& src, char description, const Metadata* header) {
    wcsprm& w = wcs;
    int status = wcssub(1, &src, nullptr, nullptr, &w);
    if (status != 0) throw WcsError("cannot copy the " + altText(description) + " WCS: " + errorText(w, status));
    // wcsfix's cdfix takes a CD row and column of zeros for omitted keywords
    // and puts 1 on the diagonal: right for an axis the header gives no CDi_j
    // for (a cube's third axis), wrong for one it gives as zero, which is a
    // broken WCS and must not become 1 unit per pixel.
    if (header && (w.altlin & 2)) {
        const int n = w.naxis;
        for (int i = 0; i < n; ++i) {
            bool zero = true;
            for (int j = 0; j < n && zero; ++j) zero = w.cd[i * n + j] == 0.0 && w.cd[j * n + i] == 0.0;
            if (zero && givesCd(*header, description, i + 1, n))
                throw WcsError("the " + altText(description) + " WCS is invalid: its CD matrix is singular (row and "
                               "column " + std::to_string(i + 1) + " are all zero)");
        }
    }
    int fixes[NWCSFIX];
    wcsfix(1, nullptr, &w, fixes);   // best effort: units, dates, CDi_j without CDELT, ...
    status = wcsset(&w);
    if (status != 0) throw WcsError("the " + altText(description) + " WCS is invalid: " + errorText(w, status));

    alt = description;
    name = trimmed(w.wcsname);
    axes.clear();
    for (int i = 0; i < w.naxis; ++i) axes.push_back({trimmed(w.ctype[i]), trimmed(w.cunit[i])});
    lng = w.lng;
    lat = w.lat;
    sky = skySystem(w);
    linear = w.lng < 0 && w.lat < 0 && w.spec < 0 && w.cubeface < 0 && w.ntab == 0 &&
                  w.lin.dispre == nullptr && w.lin.disseq == nullptr;
}

Wcs Wcs::fromHeader(const Metadata& header, char alt) {
    if (alt != ' ' && (alt < 'A' || alt > 'Z')) throw WcsError("a WCS alternate is ' ' or 'A' to 'Z'");
    if (!hasWcsKeywords(header, alt)) throw WcsError("the header has no " + altText(alt) + " WCS");
    Parsed parsed;
    parse(header, parsed);
    for (int i = 0; i < parsed.nwcs; ++i) {
        const char a = parsed.wcs[i].alt[0] == '\0' ? ' ' : parsed.wcs[i].alt[0];
        if (a != alt) continue;
        auto impl = std::make_unique<Impl>();
        impl->adopt(parsed.wcs[i], alt, &header);
        return Wcs(std::move(impl));
    }
    throw WcsError("the header has no " + altText(alt) + " WCS that wcslib accepts");
}

Wcs::Wcs(const Wcs& other) : impl_(std::make_unique<Impl>()) {
    const std::lock_guard lock(other.impl_->mutex);
    impl_->adopt(other.impl_->wcs, other.impl_->alt, nullptr);
}

Wcs& Wcs::operator=(const Wcs& other) {
    if (this != &other) *this = Wcs(other);
    return *this;
}

std::optional<std::vector<double>> Wcs::pixelToWorld(std::span<const double> pixel) const {
    const std::size_t n = impl_->axes.size();
    std::vector<double> pixcrd(n, 1.0), imgcrd(n), world(n);
    for (std::size_t i = 0; i < std::min(n, pixel.size()); ++i) pixcrd[i] = pixel[i] + 1.0;   // FITS is 1-based
    double phi = 0.0, theta = 0.0;
    int stat = 0;
    const std::lock_guard lock(impl_->mutex);
    const int status = wcsp2s(&impl_->wcs, 1, static_cast<int>(n), pixcrd.data(), imgcrd.data(), &phi, &theta,
                              world.data(), &stat);
    if (status != 0 || stat != 0) return std::nullopt;
    for (double v : world)
        if (!std::isfinite(v)) return std::nullopt;
    return world;
}

std::optional<std::vector<double>> Wcs::worldToPixel(std::span<const double> world) const {
    const std::size_t n = impl_->axes.size();
    if (world.size() != n) return std::nullopt;
    std::vector<double> imgcrd(n), pixcrd(n);
    double phi = 0.0, theta = 0.0;
    int stat = 0;
    const std::lock_guard lock(impl_->mutex);
    const int status = wcss2p(&impl_->wcs, 1, static_cast<int>(n), world.data(), &phi, &theta, imgcrd.data(),
                              pixcrd.data(), &stat);
    if (status != 0 || stat != 0) return std::nullopt;
    for (double& v : pixcrd) {
        if (!std::isfinite(v)) return std::nullopt;
        v -= 1.0;
    }
    return pixcrd;
}

#else // no wcslib

bool Wcs::available() { return false; }

std::vector<char> Wcs::alternates(const Metadata&) { return {}; }

Wcs Wcs::fromHeader(const Metadata&, char) {
    throw WcsError("FVoyager was built without wcslib, so it cannot read WCS from headers");
}

Wcs::Wcs(const Wcs&) : impl_(std::make_unique<Impl>()) {}   // never reached: no Wcs exists
Wcs& Wcs::operator=(const Wcs&) { return *this; }

std::optional<std::vector<double>> Wcs::pixelToWorld(std::span<const double>) const { return std::nullopt; }
std::optional<std::vector<double>> Wcs::worldToPixel(std::span<const double>) const { return std::nullopt; }

#endif

} // namespace fv
