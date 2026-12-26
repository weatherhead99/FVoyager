# To do: report the odd-length FFT bug to DIPlib

Not part of the manual (`docs/conf.py` leaves this folder out).

- [ ] Check that <https://github.com/DIPlib/diplib/issues> still has no report
      of it (none found on 2026-12-26) and that the bug is still in `master`.
- [ ] Post the text below as a new issue.
- [ ] Once a DIPlib release has the fix and FVoyager uses it, remove the
      workaround: `transform()` in `src/core/Fourier.cpp` gives odd sizes to
      DIPlib as complex data (added in PR 10). Keep the test "fft against its
      definition" in `tests/test_fourier.cpp`.

Everything below is the report.

---

**Title:** `FourierTransform` of a real image with an odd size: highest frequencies are conjugated

### Component

DIPlib 3.6.1, C++ (`src/transform/fourier.cpp`). The same code is in `master`
as of 2026-12-26. Linux, GCC 16.

### Describe the bug

For real-valued input, if the dimension used for the real-to-complex transform
has an odd size, the values at the highest negative and positive frequency
along that dimension are wrong. In 1D, each is the complex conjugate of the
right value, so the two are swapped. The same data converted to a complex type
first gives the right result, and so do even sizes.

In 2D the magnitude is wrong too: the first and last columns (if x is that
dimension) are mirrored along y, because the other dimension is transformed
after the missing conjugation.

The inverse transform with `"real"` is right by itself. A forward transform of
an odd-sized real image followed by that inverse therefore does not give the
image back.

### To Reproduce

```cpp
#include <algorithm>
#include <cstdio>
#include "diplib.h"
#include "diplib/transform.h"

int main() {
   double const data[] = { 1, 2, 4, 8, 16 };
   dip::Image real( { 5 }, 1, dip::DT_DFLOAT );
   std::copy( data, data + 5, static_cast< double* >( real.Origin() ));
   dip::Image cplx = dip::Convert( real, dip::DT_DCOMPLEX );

   dip::Image fromReal = dip::FourierTransform( real );
   dip::Image fromComplex = dip::FourierTransform( cplx );
   dip::Image back = dip::FourierTransform( fromReal, { "inverse", "real" } );

   std::puts( " k   real input          complex input" );
   for( dip::uint ii = 0; ii < 5; ++ii ) {
      auto a = fromReal.At( ii ).As< dip::dcomplex >();
      auto b = fromComplex.At( ii ).As< dip::dcomplex >();
      std::printf( "%+d  %7.3f %+8.3fi   %7.3f %+8.3fi\n", static_cast< int >( ii ) - 2, a.real(), a.imag(), b.real(), b.imag() );
   }
   std::puts( "\ninput and round trip" );
   for( dip::uint ii = 0; ii < 5; ++ii ) {
      std::printf( "%7.3f  %7.3f\n", data[ ii ], back.At( ii ).As< double >() );
   }
}
```

Output:

```
 k   real input          complex input
-2    1.163  +10.739i     1.163  -10.739i
-1   -6.663  +14.523i    -6.663  +14.523i
+0   31.000   -0.000i    31.000   +0.000i
+1   -6.663  -14.523i    -6.663  -14.523i
+2    1.163  -10.739i     1.163  +10.739i

input and round trip
  1.000    9.171
  2.000   -3.050
  4.000    4.000
  8.000   13.050
 16.000    7.829
```

The values from the complex input agree with the definition of the DFT.

### Expected behaviour

The same result for real input as for complex input, and a round trip that
gives the input back.

### Cause and suggested fix

`ShiftCornerToCenterHalfLine()` reverses the half line and conjugates it, but
the second loop starts at 1:

```cpp
for( dip::uint ii = 1; ii < ( length + isOdd ); ++ii ) {
   data[ ii ] = std::conj( data[ ii ] );
}
```

For an even size, element 0 is the Nyquist frequency, which needs no
conjugation. For an odd size it is an ordinary frequency, and it does.
`DFT_R2C_1D_finalize()` then copies the wrong value, conjugated, to the other
end. The end of the loop already takes odd sizes into account, which is what
the inverse transform needs. This makes both directions right:

```cpp
for( dip::uint ii = isOdd ? 0 : 1; ii < ( length + isOdd ); ++ii ) {
```

With this change, the real and complex transforms agree and the round trips
give the input back for the sizes I tried: 5 in 1D, and 8x8, 9x8, 8x9 and 9x9
in 2D. I have not run DIPlib's own test suite with it.

The existing tests probably miss this because their input is a smooth Gaussian,
with next to nothing at the highest frequencies. Comparing the transforms of an
odd-sized real noise image and of its complex copy would catch it.
