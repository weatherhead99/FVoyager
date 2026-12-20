// World coordinates from FITS headers (fv::Wcs, wcslib): header cards, a
// linear focal plane in mm, an alternate description, a TAN sky
// projection, a cube, and headers with no or a broken WCS. Built without
// wcslib, only the card writer and the refusals are checked.

#include "testing.h"

#include "fv/core/Metadata.h"
#include "fv/core/Wcs.h"

#include <string>
#include <vector>

using namespace fv;

namespace {

Metadata header(std::initializer_list<std::pair<const char*, const char*>> cards) {
    Metadata m;
    m.append({"SIMPLE", "T", ""});
    m.append({"BITPIX", "16", ""});
    for (const auto& [key, value] : cards) m.append({key, value, ""});
    return m;
}

/// 2-D focal plane: 15 µm pixels, pixel (0, 0) (FITS 1, 1) at (10, 20) mm.
Metadata focalPlane() {
    return header({{"NAXIS", "2"},
                   {"NAXIS1", "200"},
                   {"NAXIS2", "100"},
                   {"CTYPE1", "FOCX"},
                   {"CTYPE2", "FOCY"},
                   {"CUNIT1", "mm"},
                   {"CUNIT2", "mm"},
                   {"CRPIX1", "1"},
                   {"CRPIX2", "1"},
                   {"CRVAL1", "10"},
                   {"CRVAL2", "20"},
                   {"CDELT1", "0.015"},
                   {"CDELT2", "1.5D-2"}});   // FITS D exponent
}

void testCards() {
    Metadata m;
    m.append({"CTYPE1", "RA---TAN", "a comment that is dropped"});
    m.append({"OBJECT", "O'Brien's field", ""});
    m.append({"CDELT1", "1.5D-2", ""});
    m.append({"EXTEND", "T", ""});
    m.append({"COMMENT", "", "not a value"});
    m.append({"HIERARCH ESO DET", "1", ""});   // too long for a card key
    m.append({"LONGSTR", std::string(90, 'x'), ""});   // does not fit
    const std::string cards = headerCards(m);
    FV_CHECK(cards.size() == 4 * 80);
    FV_CHECK(cards.substr(0, 80).starts_with("CTYPE1  = 'RA---TAN'"));
    FV_CHECK(cards.substr(80, 80).starts_with("OBJECT  = 'O''Brien''s field'"));
    FV_CHECK(cards.substr(160, 80).starts_with("CDELT1  = 1.5E-2"));
    FV_CHECK(cards.substr(240, 80).starts_with("EXTEND  = T"));
}

void testWithoutWcslib() {
    if (Wcs::available()) return;
    FV_CHECK(Wcs::alternates(focalPlane()).empty());
    FV_CHECK_THROWS(Wcs::fromHeader(focalPlane()), WcsError);
}

void testLinear() {
    if (!Wcs::available()) return;
    const Metadata h = focalPlane();
    FV_CHECK(Wcs::alternates(h) == std::vector<char>{' '});
    const Wcs w = Wcs::fromHeader(h);
    FV_CHECK(w.alt() == ' ' && w.axisCount() == 2 && w.linear() && !w.celestial());
    FV_CHECK(w.axes()[0].type == "FOCX" && w.axes()[0].unit == "mm");

    auto world = w.pixelToWorld(0.0, 0.0);
    FV_CHECK(world && world->size() == 2);
    if (world) {
        FV_CHECK_NEAR((*world)[0], 10.0, 1e-12);
        FV_CHECK_NEAR((*world)[1], 20.0, 1e-12);
    }
    world = w.pixelToWorld(100.0, 10.0);
    if (world) {
        FV_CHECK_NEAR((*world)[0], 11.5, 1e-12);
        FV_CHECK_NEAR((*world)[1], 20.15, 1e-12);
        const auto pixel = w.worldToPixel(*world);
        FV_CHECK(pixel && pixel->size() == 2);
        if (pixel) {
            FV_CHECK_NEAR((*pixel)[0], 100.0, 1e-9);
            FV_CHECK_NEAR((*pixel)[1], 10.0, 1e-9);
        }
    }

    const auto map = w.linearMap();
    FV_CHECK(map.has_value());
    if (map) {
        FV_CHECK_NEAR(map->a, 0.015, 1e-15);
        FV_CHECK_NEAR(map->d, 0.015, 1e-15);
        FV_CHECK_NEAR(map->b, 0.0, 1e-15);
        FV_CHECK_NEAR(map->c, 0.0, 1e-15);
        FV_CHECK_NEAR(map->tx, 10.0, 1e-12);
        FV_CHECK_NEAR(map->ty, 20.0, 1e-12);
    }

    // A copy transforms the same way.
    const Wcs copy = w;
    const auto again = copy.pixelToWorld(100.0, 10.0);
    FV_CHECK(again && world && (*again)[0] == (*world)[0] && (*again)[1] == (*world)[1]);
}

void testAlternate() {
    if (!Wcs::available()) return;
    Metadata h = focalPlane();
    for (const auto& [key, value] : std::initializer_list<std::pair<const char*, const char*>>{
             {"WCSNAMEA", "detector"},
             {"CTYPE1A", "DETX"},
             {"CTYPE2A", "DETY"},
             {"CRPIX1A", "1"},
             {"CRPIX2A", "1"},
             {"CRVAL1A", "1"},
             {"CRVAL2A", "1"},
             {"CDELT1A", "1"},
             {"CDELT2A", "1"}})
        h.append({key, value, ""});
    FV_CHECK((Wcs::alternates(h) == std::vector<char>{' ', 'A'}));
    const Wcs a = Wcs::fromHeader(h, 'A');
    FV_CHECK(a.alt() == 'A' && a.name() == "detector");
    const auto world = a.pixelToWorld(4.0, 5.0);   // FITS pixel (5, 6)
    FV_CHECK(world && (*world)[0] == 5.0 && (*world)[1] == 6.0);
    FV_CHECK_THROWS(Wcs::fromHeader(h, 'B'), WcsError);
    FV_CHECK_THROWS(Wcs::fromHeader(h, 'b'), WcsError);
}

void testSky() {
    if (!Wcs::available()) return;
    const Metadata h = header({{"NAXIS", "2"},
                               {"NAXIS1", "101"},
                               {"NAXIS2", "101"},
                               {"CTYPE1", "RA---TAN"},
                               {"CTYPE2", "DEC--TAN"},
                               {"CRPIX1", "51"},
                               {"CRPIX2", "51"},
                               {"CRVAL1", "150.0"},
                               {"CRVAL2", "2.0"},
                               {"CD1_1", "-1.0E-4"},
                               {"CD1_2", "0.0"},
                               {"CD2_1", "0.0"},
                               {"CD2_2", "1.0E-4"},
                               {"RADESYS", "ICRS"}});
    const Wcs w = Wcs::fromHeader(h);
    FV_CHECK(w.celestial() && w.longitudeAxis() == 0 && w.latitudeAxis() == 1);
    FV_CHECK(!w.linear() && !w.linearMap());
    const auto centre = w.pixelToWorld(50.0, 50.0);   // CRPIX, 0-based
    FV_CHECK(centre.has_value());
    if (centre) {
        FV_CHECK_NEAR((*centre)[0], 150.0, 1e-12);
        FV_CHECK_NEAR((*centre)[1], 2.0, 1e-12);
    }
    const auto corner = w.pixelToWorld(0.0, 0.0);
    FV_CHECK(corner && (*corner)[0] > 150.0 && (*corner)[1] < 2.0);   // RA grows to the left
    if (corner) {
        const auto pixel = w.worldToPixel(*corner);
        FV_CHECK(pixel.has_value());
        if (pixel) {
            FV_CHECK_NEAR((*pixel)[0], 0.0, 1e-6);
            FV_CHECK_NEAR((*pixel)[1], 0.0, 1e-6);
        }
    }
}

void testCube() {
    if (!Wcs::available()) return;
    Metadata h = focalPlane();
    h.append({"NAXIS3", "5", ""});
    h.append({"CTYPE3", "TIME", ""});
    h.append({"CUNIT3", "s", ""});
    h.append({"CRPIX3", "1", ""});
    h.append({"CRVAL3", "0", ""});
    h.append({"CDELT3", "2", ""});
    const Wcs w = Wcs::fromHeader(h);
    FV_CHECK(w.axisCount() == 3);
    // Plane 2 (0-based): time 4 s; x and y as on plane 0.
    const double pixel[3] = {100.0, 10.0, 2.0};
    const auto world = w.pixelToWorld(pixel);
    FV_CHECK(world && world->size() == 3);
    if (world) {
        FV_CHECK_NEAR((*world)[0], 11.5, 1e-12);
        FV_CHECK_NEAR((*world)[2], 4.0, 1e-12);
    }
    FV_CHECK(w.linearMap().has_value());
}

void testBad() {
    // No WCS keywords at all: a plain image is not given an identity WCS.
    const Metadata plain = header({{"NAXIS", "2"}, {"NAXIS1", "10"}, {"NAXIS2", "10"}});
    FV_CHECK(Wcs::alternates(plain).empty());
    FV_CHECK_THROWS(Wcs::fromHeader(plain), WcsError);
    if (!Wcs::available()) return;

    // A singular matrix: refused with wcslib's reason.
    const Metadata singular = header({{"NAXIS", "2"},
                                      {"CTYPE1", "RA---TAN"},
                                      {"CTYPE2", "DEC--TAN"},
                                      {"CRPIX1", "1"},
                                      {"CRPIX2", "1"},
                                      {"CRVAL1", "10"},
                                      {"CRVAL2", "10"},
                                      {"CD1_1", "0"},
                                      {"CD1_2", "0"},
                                      {"CD2_1", "0"},
                                      {"CD2_2", "0"}});
    bool thrown = false;
    try {
        (void)Wcs::fromHeader(singular);
    } catch (const WcsError& e) {
        thrown = true;
        FV_CHECK(std::string(e.what()).find("singular") != std::string::npos);
    }
    FV_CHECK(thrown);

    // CD given for x and y only, none for the cube's third axis: wcslib's
    // cdfix supplies CD3_3 = 1, and the description is accepted.
    const Metadata cube = header({{"NAXIS", "3"},
                                  {"CTYPE1", "FOCX"},
                                  {"CTYPE2", "FOCY"},
                                  {"CTYPE3", "TIME"},
                                  {"CRPIX1", "1"},
                                  {"CRPIX2", "1"},
                                  {"CRPIX3", "1"},
                                  {"CD1_1", "0.015"},
                                  {"CD2_2", "0.015"}});
    const Wcs w = Wcs::fromHeader(cube);
    const double pixel[3] = {0.0, 0.0, 2.0};
    const auto world = w.pixelToWorld(pixel);
    FV_CHECK(world && world->size() == 3);
    if (world) FV_CHECK_NEAR((*world)[2], 2.0, 1e-12);
}

} // namespace

int main() {
    test::run("header cards", testCards);
    test::run("without wcslib", testWithoutWcslib);
    test::run("linear focal plane in mm", testLinear);
    test::run("alternate description", testAlternate);
    test::run("TAN sky projection", testSky);
    test::run("cube with a time axis", testCube);
    test::run("no WCS and a singular matrix", testBad);
    return test::report();
}
