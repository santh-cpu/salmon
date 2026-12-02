#include "hum_filter.h"
#include <cmath>

HumFilter::HumFilter(double sampleRate) {
  for (double base : {50.0, 60.0}) {
    for (int k = 1; k <= HUM_HARMONICS; ++k) {
      double w0 = 2.0 * M_PI * base * k / sampleRate;
      double alpha = std::sin(w0) / (2.0 * NOTCH_Q);
      double a0 = 1.0 + alpha;
      stages_.push_back({1.0 / a0, -2.0 * std::cos(w0) / a0, 1.0 / a0,
                         -2.0 * std::cos(w0) / a0, (1.0 - alpha) / a0});
    }
  }
}

void HumFilter::process(std::vector<double> &samples) {
  for (double &s : samples)
    for (auto &st : stages_)
      s = st.process(s);
}

void HumFilter::reset() {
  for (auto &st : stages_)
    st.x1 = st.x2 = st.y1 = st.y2 = 0.0;
}
