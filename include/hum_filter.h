#pragma once
#include <cmath>
#include <vector>

// Cascade of narrow notch filters at mains hum (50 Hz and 60 Hz) and their
// first harmonics. Stateful: feed it consecutive hops so the filter state
// carries across them. Notches are ~2 Hz wide, so notes sitting next to a
// hum harmonic (e.g. G2 at 98 Hz next to 100 Hz) are barely touched.
class HumFilter {
  struct Biquad {
    double b0, b1, b2, a1, a2;
    double x1 = 0, x2 = 0, y1 = 0, y2 = 0;
    double process(double x) {
      double y = b0 * x + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
      x2 = x1;
      x1 = x;
      y2 = y1;
      y1 = y;
      return y;
    }
  };
  std::vector<Biquad> stages_;

public:
  static constexpr double NOTCH_Q = 30.0;
  static constexpr int HUM_HARMONICS = 4;

  // True if freq lies on the skirt of one of the notches. A spectral peak
  // there is distorted by the filter, so measurements should avoid it.
  static bool nearNotch(double freq) {
    for (double base : {50.0, 60.0}) {
      for (int k = 1; k <= HUM_HARMONICS; ++k) {
        double fn = base * k;
        if (std::abs(freq - fn) < 1.5 * fn / NOTCH_Q)
          return true;
      }
    }
    return false;
  }

  explicit HumFilter(double sampleRate);
  void process(std::vector<double> &samples);
  void reset();
};
