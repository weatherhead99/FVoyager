// Smoke test for the DIPlib package: link, filter, Fourier transform, threads.

#include <cmath>
#include <cstdio>

#include <diplib.h>
#include <diplib/linear.h>
#include <diplib/math.h>
#include <diplib/multithreading.h>
#include <diplib/statistics.h>
#include <diplib/transform.h>

int main() {
   std::printf("DIPlib %s (%s), %zu thread(s)\n",
               dip::libraryInformation.version.c_str(), dip::libraryInformation.type.c_str(),
               static_cast<std::size_t>(dip::GetNumberOfThreads()));

   // A unit impulse blurred by a Gaussian keeps its sum, and its peak is
   // 1 / (2 pi sigma^2).
   dip::Image img({64, 64}, 1, dip::DT_SFLOAT);
   img.Fill(0);
   img.At(32, 32) = 1.0;
   double const sigma = 2.0;
   dip::Image blurred = dip::Gauss(img, {sigma});
   double const sum = dip::Sum(blurred).As<double>();
   double const peak = blurred.At(32, 32).As<double>();
   double const expected = 1.0 / (2.0 * 3.14159265358979323846 * sigma * sigma);
   std::printf("Gauss: sum %.6f, peak %.6f (expected %.6f)\n", sum, peak, expected);
   if (std::abs(sum - 1.0) > 1e-3 || std::abs(peak - expected) > 1e-3) {
      std::printf("FAIL: Gauss result is off\n");
      return 1;
   }

   // PocketFFT, bundled with DIPlib.
   dip::Image ft = dip::FourierTransform(img);
   if (!ft.DataType().IsComplex() || ft.Sizes() != img.Sizes()) {
      std::printf("FAIL: Fourier transform gave the wrong type or size\n");
      return 1;
   }

   // DIPlib errors are exceptions across the shared-library boundary.
   try {
      dip::Image bad = dip::Gauss(img, {1.0, 1.0, 1.0});   // three sigmas for a 2D image
      std::printf("FAIL: expected an exception\n");
      return 1;
   } catch (dip::Error const&) {
      std::printf("exception caught as expected\n");
   }

   std::printf("OK\n");
   return 0;
}
