// Smoke test for the DIPlib package: link, filter, Fourier transform, threads.

#include <cmath>
#include <cstdio>
#include <string>

#include <diplib.h>
#include <diplib/linear.h>
#include <diplib/math.h>
#include <diplib/multithreading.h>
#include <diplib/statistics.h>
#include <diplib/transform.h>

// DIPlib's public compile definitions must arrive through the CMake config
// that CMakeDeps writes (the recipe's package_info()).
#if defined(EXPECT_STATIC) != defined(DIP_CONFIG_DIP_IS_STATIC)
#error "DIP_CONFIG_DIP_IS_STATIC does not match the package's shared option"
#endif
#if defined(EXPECT_STACK_TRACE) != defined(DIP_CONFIG_ENABLE_STACK_TRACE)
#error "DIP_CONFIG_ENABLE_STACK_TRACE does not match the package's stack_trace option"
#endif
#if !defined(_MSC_VER) && !defined(DIP_CONFIG_HAS_PRETTY_FUNCTION)
#error "DIP_CONFIG_HAS_PRETTY_FUNCTION missing"
#endif

int main() {
   std::printf("DIPlib %s (%s), %zu thread(s)\n",
               dip::libraryInformation.version.c_str(), dip::libraryInformation.type.c_str(),
               static_cast<std::size_t>(dip::GetNumberOfThreads()));
#ifdef EXPECT_OPENMP
   if (dip::libraryInformation.type.find("with OpenMP") == std::string::npos) {
      std::printf("FAIL: DIPlib was built without OpenMP (multithreading=True)\n");
      return 1;
   }
#endif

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
