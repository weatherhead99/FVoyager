// Parses a small TAN header, converts a pixel to sky and back, and checks
// the round trip. Includes the headers the way src/core/Wcs.cpp does.

// Hides the Windows C runtime's own wcsset(), as Wcs.cpp does (see there).
#ifdef _MSC_VER
#define _CRT_DECLARE_NONSTDC_NAMES 0
#endif
#include <wcslib/fitshdr.h>   // includes the recipe's wcsconfig.h
#include <wcslib/wcs.h>
#include <wcslib/wcserr.h>
#include <wcslib/wcsfix.h>
#include <wcslib/wcshdr.h>
#include <wcslib/wcsmath.h>
#include <wcslib/wcstrig.h>   // also includes wcsconfig.h

#include <cmath>
#include <cstdio>
#include <string>

namespace {

void card(std::string& header, const char* text) {
    char buf[81];
    std::snprintf(buf, sizeof buf, "%-80s", text);
    header += buf;
}

}  // namespace

int main() {
    std::printf("wcslib %s\n", wcslib_version(nullptr));
    wcserr_enable(1);

    std::string header;
    card(header, "NAXIS   =                    2");
    card(header, "NAXIS1  =                 1024");
    card(header, "NAXIS2  =                 1024");
    card(header, "CTYPE1  = 'RA---TAN'");
    card(header, "CTYPE2  = 'DEC--TAN'");
    card(header, "CRPIX1  =                512.5");
    card(header, "CRPIX2  =                512.5");
    card(header, "CRVAL1  =                150.0");
    card(header, "CRVAL2  =                  2.0");
    card(header, "CDELT1  =           -0.0002778");
    card(header, "CDELT2  =            0.0002778");
    card(header, "CUNIT1  = 'deg'");
    card(header, "CUNIT2  = 'deg'");
    card(header, "END");

    int nreject = 0, nwcs = 0;
    wcsprm* wcs = nullptr;
    int status = wcspih(header.data(), static_cast<int>(header.size() / 80), WCSHDR_all, 0,
                        &nreject, &nwcs, &wcs);
    if (status != 0 || nwcs != 1) {
        std::printf("FAIL: wcspih status %d, %d WCS\n", status, nwcs);
        return 1;
    }
    int fixes[NWCSFIX];
    wcsfix(1, nullptr, wcs, fixes);
    if ((status = wcsset(wcs)) != 0) {
        std::printf("FAIL: wcsset status %d: %s\n", status, wcs->err ? wcs->err->msg : "");
        return 1;
    }

    // The reference pixel lands on the reference value.
    double pix[2][2] = {{512.5, 512.5}, {100.5, 900.25}};
    double img[2][2], phi[2], theta[2], world[2][2], back[2][2];
    int stat[2];
    status = wcsp2s(wcs, 2, 2, pix[0], img[0], phi, theta, world[0], stat);
    if (status != 0) {
        std::printf("FAIL: wcsp2s status %d\n", status);
        return 1;
    }
    std::printf("pixel (%.2f, %.2f) -> (%.8f, %.8f) deg\n", pix[1][0], pix[1][1], world[1][0], world[1][1]);
    if (std::abs(world[0][0] - 150.0) > 1e-10 || std::abs(world[0][1] - 2.0) > 1e-10) {
        std::printf("FAIL: CRPIX gave (%.12f, %.12f), not CRVAL\n", world[0][0], world[0][1]);
        return 1;
    }
    // About 412 pixels left of the reference (CDELT1 < 0: east is left) is
    // east of it, so RA grows; 388 pixels up is north.
    if (!(world[1][0] > 150.0 && world[1][1] > 2.0)) {
        std::printf("FAIL: pixel went the wrong way on the sky\n");
        return 1;
    }

    status = wcss2p(wcs, 2, 2, world[0], phi, theta, img[0], back[0], stat);
    if (status != 0) {
        std::printf("FAIL: wcss2p status %d\n", status);
        return 1;
    }
    for (int i = 0; i < 2; ++i) {
        if (std::abs(back[i][0] - pix[i][0]) > 1e-8 || std::abs(back[i][1] - pix[i][1]) > 1e-8) {
            std::printf("FAIL: round trip gave (%.10f, %.10f) for (%.2f, %.2f)\n",
                        back[i][0], back[i][1], pix[i][0], pix[i][1]);
            return 1;
        }
    }
    std::printf("round trip back to (%.10f, %.10f)\n", back[1][0], back[1][1]);

    // wcslib's own trig (wcstrig.c): sincosd, with or without sincos().
    double s = 0.0, c = 0.0;
    sincosd(30.0, &s, &c);
    if (std::abs(s - 0.5) > 1e-15 || std::abs(c - std::sqrt(3.0) / 2.0) > 1e-15) {
        std::printf("FAIL: sincosd(30) gave (%.17g, %.17g)\n", s, c);
        return 1;
    }

    wcsvfree(&nwcs, &wcs);
    std::printf("OK\n");
    return 0;
}
