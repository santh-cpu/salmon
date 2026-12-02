#include "detectors.h"
#include "hum_filter.h"
#include "music.h"
#include <algorithm>
#include <cmath>

constexpr double YIN_THRESHOLD = 0.12;
// Real low strings are inharmonic enough that the best dip can sit above the
// strict threshold. Accept the best dip up to this value, but only the
// spectrum's harmonic check is allowed to confirm such a reading.
constexpr double YIN_RELAXED_THRESHOLD = 0.35;
constexpr double YIN_RELAXED_SLACK = 0.05;
constexpr double CROSSVAL_CENTS = 25.0;
constexpr double MIN_FREQ = 30.0;
constexpr double MAX_FREQ = 1500.0;
constexpr int SAMPLE_RATE = 44100;

// Zero padding makes the spectrum finely sampled so peak interpolation is
// accurate to a fraction of a cent (4x: ~0.2 cent vs ~2 cent unpadded at E2).
constexpr int ZERO_PAD = 4;
// A peak must stand this far above the local median to count as a tone, so
// broadband noise can never be mistaken for a note. Relative, not absolute:
// it works at any input level.
constexpr double FLOOR_RATIO = 4.0; // 12 dB
constexpr double FLOOR_HALF_WIDTH_HZ = 100.0;
constexpr int MAX_HARMONIC_ORDER = 6;
// Measure from the lowest harmonic within 6 dB of the strongest one. The
// strongest partial gives the best SNR, but the higher the harmonic the more
// string inharmonicity pushes it sharp, so prefer the lowest strong one.
constexpr double PICK_RATIO = 0.5;
// If YIN picked an octave too high and the real fundamental is reasonably
// strong, it sits at hint/2 (or /3) within this fraction of the strongest peak.
constexpr double SUBHARMONIC_PROBE_RATIO = 0.5;
// With harmonic structure to back it up, a much weaker sub-peak is enough.
constexpr double WEAK_SUBHARMONIC_RATIO = 0.03;

// Level for display / onset detection only. It is NOT used to gate detection.
static double rmsDb(const double *x, int n, int normN) {
  double rms = 0.0;
  for (int i = 0; i < n; ++i)
    rms += x[i] * x[i];
  rms = std::sqrt(rms / normN);
  return (rms > 1e-10) ? 20.0 * std::log10(rms) : -120.0;
}

YINDetector::YINDetector(int N)
    : N_(N), maxLag_((int)(SAMPLE_RATE / MIN_FREQ) + 1),
      minLag_((int)(SAMPLE_RATE / MAX_FREQ)), diff_(maxLag_, 0.0),
      cmnd_(maxLag_, 0.0) {}

YINResult YINDetector::detect(const std::vector<double> &frame) {
  double db = rmsDb(frame.data(), (int)frame.size(), (int)frame.size());

  std::fill(diff_.begin(), diff_.end(), 0.0);
  int limit = (int)frame.size() - maxLag_;
  if (limit <= 0)
    return {0.0, 1.0, db, false};

  for (int tau = 1; tau < maxLag_; ++tau) {
    for (int i = 0; i < limit; ++i) {
      double delta = frame[i] - frame[i + tau];
      diff_[tau] += delta * delta;
    }
  }

  cmnd_[0] = 1.0;
  double running = 0.0;
  for (int tau = 1; tau < maxLag_; ++tau) {
    running += diff_[tau];
    cmnd_[tau] = (running > 0.0) ? diff_[tau] * tau / running : 1.0;
  }

  int tau = -1;
  for (int t = minLag_; t < maxLag_; ++t) {
    if (cmnd_[t] < YIN_THRESHOLD) {
      while (t + 1 < maxLag_ && cmnd_[t + 1] < cmnd_[t])
        ++t;
      tau = t;
      break;
    }
  }
  if (tau < 0) {
    // No dip below the strict threshold: take the first dip that is within a
    // small slack of the global minimum (so 2T, 3T don't win over T).
    double gmin = 1e9;
    for (int t = minLag_; t < maxLag_; ++t)
      gmin = std::min(gmin, cmnd_[t]);
    if (gmin >= YIN_RELAXED_THRESHOLD)
      return {0.0, 1.0, db, false};
    for (int t = minLag_; t < maxLag_ - 1; ++t) {
      if (cmnd_[t] <= gmin + YIN_RELAXED_SLACK && cmnd_[t] <= cmnd_[t + 1] &&
          (t == minLag_ || cmnd_[t] <= cmnd_[t - 1])) {
        tau = t;
        break;
      }
    }
    if (tau < 0)
      return {0.0, 1.0, db, false};
  }

  double refined = tau;
  if (tau > 1 && tau < maxLag_ - 1) {
    double a = cmnd_[tau - 1], b = cmnd_[tau], c = cmnd_[tau + 1];
    double denom = a - 2.0 * b + c;
    if (std::abs(denom) > 1e-12)
      refined += std::clamp(0.5 * (a - c) / denom, -1.0, 1.0);
  }

  double freq = (double)SAMPLE_RATE / refined;
  if (freq < MIN_FREQ || freq > MAX_FREQ)
    return {0.0, 1.0, db, false};

  return {freq, cmnd_[tau], db, true};
}

SpectrumAnalyzer::SpectrumAnalyzer(int N)
    : N_(N), M_(N * ZERO_PAD), win_(N), mag_(M_ / 2 + 1, 0.0) {
  in_ = fftw_alloc_real(M_);
  out_ = fftw_alloc_complex(M_ / 2 + 1);
  std::fill(in_, in_ + M_, 0.0);
  plan_ = fftw_plan_dft_r2c_1d(M_, in_, out_, FFTW_ESTIMATE);
}

SpectrumAnalyzer::~SpectrumAnalyzer() {
  fftw_destroy_plan(plan_);
  fftw_free(in_);
  fftw_free(out_);
}

void SpectrumAnalyzer::analyze(const std::vector<double> &frame) {
  int n = std::min((int)frame.size(), N_);
  std::copy(frame.begin(), frame.begin() + n, in_);
  std::fill(in_ + n, in_ + M_, 0.0);
  win_.apply(in_, N_);
  fftw_execute(plan_);
  for (int k = 0; k <= M_ / 2; ++k)
    mag_[k] = std::hypot(out_[k][0], out_[k][1]);
}

// Strongest local maximum near freq (log-parabolic interpolation). The search
// window is wide enough to absorb YIN's sharp bias and string inharmonicity.
SpectrumAnalyzer::Peak SpectrumAnalyzer::peakNear(double freq) const {
  Peak p;
  double binHz = (double)SAMPLE_RATE / M_;
  double tolHz = std::max(1.5 * SAMPLE_RATE / N_, 0.015 * freq);
  int c = (int)std::lround(freq / binHz);
  int tol = (int)std::lround(tolHz / binHz);
  int best = -1;
  for (int k = std::max(c - tol, 1); k <= std::min(c + tol, M_ / 2 - 1); ++k) {
    if (mag_[k] < mag_[k - 1] || mag_[k] < mag_[k + 1])
      continue;
    if (best < 0 || mag_[k] > mag_[best])
      best = k;
  }
  if (best < 0 || mag_[best] <= 0.0)
    return p;

  constexpr double eps = 1e-30;
  double a = std::log(mag_[best - 1] + eps);
  double b = std::log(mag_[best] + eps);
  double cc = std::log(mag_[best + 1] + eps);
  double denom = a - 2.0 * b + cc;
  double r = best;
  if (std::abs(denom) > 1e-12)
    r += std::clamp(0.5 * (a - cc) / denom, -1.0, 1.0);
  p.freq = r * binHz;
  p.mag = mag_[best];
  p.found = true;
  return p;
}

// Peak must stand FLOOR_RATIO above the median magnitude around it.
bool SpectrumAnalyzer::aboveFloor(const Peak &p) const {
  if (!p.found)
    return false;
  double binHz = (double)SAMPLE_RATE / M_;
  int c = (int)std::lround(p.freq / binHz);
  int half = (int)(FLOOR_HALF_WIDTH_HZ / binHz);
  int lo = std::max(1, c - half), hi = std::min(M_ / 2, c + half);
  std::vector<double> w(mag_.begin() + lo, mag_.begin() + hi + 1);
  std::nth_element(w.begin(), w.begin() + w.size() / 2, w.end());
  return p.mag >= FLOOR_RATIO * w[w.size() / 2];
}

HarmonicEstimate SpectrumAnalyzer::measure(double hint) const {
  const HarmonicEstimate none{0.0, 0, false, false};
  Peak hs[MAX_HARMONIC_ORDER + 1];
  double strongest = 0.0;

  auto collect = [&](double f0) {
    strongest = 0.0;
    for (int n = 1; n <= MAX_HARMONIC_ORDER; ++n) {
      hs[n] = Peak{};
      // Skip partials sitting on a hum-notch skirt: the filter skews them.
      if (n * f0 < 0.45 * SAMPLE_RATE && !HumFilter::nearNotch(n * f0))
        hs[n] = peakNear(n * f0);
      if (hs[n].found)
        strongest = std::max(strongest, hs[n].mag);
    }
  };

  double base = hint;
  bool overrode = false;
  collect(base);
  if (strongest <= 0.0)
    return none;

  // YIN can land an octave (or a twelfth) too high when the fundamental is
  // weak. Two ways to tell: a real peak at hint/2 (or /3) that is comparably
  // strong, or -- for a weak fundamental -- peaks at the half-integer
  // multiples of the hint (1.5x, 2.5x, 3.5x), which only exist if the true
  // fundamental is hint/2.
  for (int dv : {2, 3}) {
    if (hint / dv < MIN_FREQ)
      continue;
    Peak sub = peakNear(hint / dv);
    bool subOk = sub.found && aboveFloor(sub);
    bool strong = subOk && sub.mag >= SUBHARMONIC_PROBE_RATIO * strongest;
    bool structural = false;
    if (dv == 2) {
      int halfInteger = 0;
      for (double k : {1.5, 2.5, 3.5}) {
        if (k * hint >= 0.45 * SAMPLE_RATE)
          continue;
        Peak h = peakNear(k * hint);
        if (h.found && aboveFloor(h))
          ++halfInteger;
      }
      // All three present settles it even with the fundamental itself gone
      // (laptop mics): nothing else produces peaks halfway between harmonics.
      structural = (subOk && sub.mag >= WEAK_SUBHARMONIC_RATIO * strongest &&
                    halfInteger >= 2) ||
                   halfInteger == 3;
    }
    if (strong || structural) {
      base = hint / dv;
      overrode = true;
      collect(base);
      break;
    }
  }

  // The opposite error: YIN locks onto 2T (an octave too low) when the signal
  // is noisy. A real fundamental has energy at its odd harmonics too; if none
  // of 1, 3, 5 stand out of the noise but the even ones do, the note is at
  // twice the hinted pitch.
  if (!overrode && 2.0 * hint <= MAX_FREQ) {
    auto present = [&](int n) { return hs[n].found && aboveFloor(hs[n]); };
    bool odd = present(1) || present(3) || present(5);
    bool even = present(2) || present(4) || present(6);
    if (!odd && even) {
      base = 2.0 * hint;
      overrode = true;
      collect(base);
    }
  }

  int pick = 0;
  for (int n = 1; n <= MAX_HARMONIC_ORDER; ++n) {
    if (hs[n].found && hs[n].mag >= PICK_RATIO * strongest) {
      pick = n;
      break;
    }
  }
  if (pick == 0 || !aboveFloor(hs[pick]))
    return none;

  double f = hs[pick].freq / pick;
  if (f < MIN_FREQ || f > MAX_FREQ ||
      std::abs(Music::centsDiff(f, base)) > CROSSVAL_CENTS)
    return none;
  return {f, pick, true, overrode};
}

CrossValidator::CrossValidator(int N) : yin_(N), spec_(N) {}

CrossResult CrossValidator::detect(const std::vector<double> &frame) {
  auto yr = yin_.detect(frame);
  double db = yr.db;
  // No pitch from YIN means no reading. A spectrum-only fallback was removed:
  // without YIN it cannot tell an overtone from a fundamental when the
  // fundamental is weak, and would report the wrong octave.
  if (!yr.valid)
    return {0.0, 1.0, db, false, false};

  spec_.analyze(frame);
  // YIN says which pitch; the spectrum measures it.
  auto est = spec_.measure(yr.freq);
  if (est.valid)
    return {kalman_.update(est.freq), yr.confidence, db, true,
            !est.overrodeHint};

  // No harmonic evidence in the spectrum. Only a strict YIN hit is allowed to
  // stand alone (and then unvalidated, so it needs more stable frames).
  if (yr.confidence < YIN_THRESHOLD)
    return {kalman_.update(yr.freq), yr.confidence, db, true, false};
  return {0.0, 1.0, db, false, false};
}

void CrossValidator::reset() { kalman_.reset(); }
