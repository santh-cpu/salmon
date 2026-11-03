#include "detectors.h"
#include "music.h"
#include <algorithm>
#include <cmath>

constexpr double YIN_THRESHOLD = 0.12;
// Overtone handling: the strongest peak may be the Nth harmonic of the real
// fundamental. A lower peak is accepted as the fundamental if it is at least
// this fraction of the dominant peak's magnitude (0.1 = -20 dB).
constexpr double SUBHARMONIC_RATIO = 0.10;
constexpr int MAX_HARMONIC_ORDER = 6;
constexpr double CROSSVAL_CENTS = 25.0;
constexpr double MIN_FREQ = 30.0;
constexpr double MAX_FREQ = 1500.0;
constexpr int SAMPLE_RATE = 44100;
constexpr int FFT_SIZE = 8192;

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
  if (tau < 0)
    return {0.0, 1.0, db, false};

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

  return {kalman_.update(freq), cmnd_[tau], db, true};
}

void YINDetector::reset() { kalman_.reset(); }

PeakDetector::PeakDetector(int N) : N_(N), win_(N) {
  in_ = fftw_alloc_real(N);
  out_ = fftw_alloc_complex(N / 2 + 1);
  std::fill(in_, in_ + N, 0.0);
  plan_ = fftw_plan_dft_r2c_1d(N, in_, out_, FFTW_ESTIMATE);
}

PeakDetector::~PeakDetector() {
  fftw_destroy_plan(plan_);
  fftw_free(in_);
  fftw_free(out_);
}

// Parabolic interpolation on log-magnitude (exact for a Gaussian-shaped lobe,
// noticeably better than interpolating linear magnitude with a Hann window).
static double refinePeak(const std::vector<double> &mag, int k) {
  if (k <= 0 || k >= (int)mag.size() - 1)
    return k;
  constexpr double eps = 1e-30;
  double a = std::log(mag[k - 1] + eps);
  double b = std::log(mag[k] + eps);
  double c = std::log(mag[k + 1] + eps);
  double denom = a - 2.0 * b + c;
  if (std::abs(denom) < 1e-12)
    return k;
  return k + std::clamp(0.5 * (a - c) / denom, -1.0, 1.0);
}

// Strongest local maximum within +/-1 bin of the expected position, or -1.
static int localPeakNear(const std::vector<double> &mag, double expectedBin,
                         int lo, int hi) {
  int c = (int)std::lround(expectedBin);
  int best = -1;
  for (int k = c - 1; k <= c + 1; ++k) {
    if (k < std::max(lo, 1) || k > std::min(hi, (int)mag.size() - 2))
      continue;
    if (mag[k] < mag[k - 1] || mag[k] < mag[k + 1])
      continue;
    if (best < 0 || mag[k] > mag[best])
      best = k;
  }
  return best;
}

PeakResult PeakDetector::detect(const std::vector<double> &frame) {
  int n = std::min((int)frame.size(), N_);
  std::copy(frame.begin(), frame.begin() + n, in_);
  std::fill(in_ + n, in_ + N_, 0.0);

  double db = rmsDb(in_, N_, N_);

  win_.apply(in_, N_);
  fftw_execute(plan_);

  int bins = N_ / 2 + 1;
  std::vector<double> mag(bins);
  for (int k = 0; k < bins; ++k) {
    double re = out_[k][0], im = out_[k][1];
    mag[k] = std::sqrt(re * re + im * im);
  }

  int lo = std::max(2, (int)(MIN_FREQ * N_ / SAMPLE_RATE));
  int hi = std::min(bins - 2, (int)(MAX_FREQ * N_ / SAMPLE_RATE));

  // 1. Dominant peak: the highest-amplitude local maximum in range.
  int dom = -1;
  for (int k = lo; k <= hi; ++k) {
    if (mag[k] < mag[k - 1] || mag[k] < mag[k + 1])
      continue;
    if (dom < 0 || mag[k] > mag[dom])
      dom = k;
  }
  if (dom < 0 || mag[dom] <= 0.0)
    return {0.0, 0.0, db, false};

  double domBin = refinePeak(mag, dom);
  double domFreq = domBin * (double)SAMPLE_RATE / (double)N_;
  double domMag = mag[dom];

  // 2. Overtone check. If the dominant peak is the Nth harmonic, a peak must
  // exist near domFreq/N. Try the lowest candidate first (largest N) so a
  // 3rd/4th harmonic doesn't get stopped at the 2nd. A candidate fundamental
  // needs (a) enough energy relative to the dominant peak, and (b) for N >= 3,
  // at least one other harmonic of its own, so a stray low-frequency bump
  // (hum, rumble) can't masquerade as a fundamental. Missing harmonics are
  // allowed since plucking at a node (e.g. the 12th fret) kills even ones.
  int fund = dom;
  for (int order = MAX_HARMONIC_ORDER; order >= 2; --order) {
    double expected = domBin / order;
    if (expected < lo)
      continue;
    int cand = localPeakNear(mag, expected, lo, hi);
    if (cand < 0 || cand == dom || mag[cand] < SUBHARMONIC_RATIO * domMag)
      continue;

    double candBin = refinePeak(mag, cand);
    bool supported = (order == 2);
    for (int j = 2; j <= order + 1 && !supported; ++j) {
      if (j == order)
        continue; // that's the dominant peak itself
      int hk = localPeakNear(mag, candBin * j, lo, bins - 2);
      if (hk >= 0 && mag[hk] >= SUBHARMONIC_RATIO * domMag)
        supported = true;
    }
    if (!supported)
      continue;

    fund = cand;
    break;
  }

  double refined = (fund == dom) ? domBin : refinePeak(mag, fund);
  double freq = refined * (double)SAMPLE_RATE / (double)N_;
  if (freq < MIN_FREQ || freq > MAX_FREQ)
    return {0.0, domFreq, db, false};

  return {kalman_.update(freq), domFreq, db, true};
}

void PeakDetector::reset() { kalman_.reset(); }

CrossValidator::CrossValidator(int N) : yin_(N), peak_(N) {}

CrossResult CrossValidator::detect(const std::vector<double> &frame) {
  auto yr = yin_.detect(frame);
  auto pr = peak_.detect(frame);
  double db = yr.db;

  if (!yr.valid && !pr.valid)
    return {0.0, 1.0, db, false, false};
  if (yr.valid && !pr.valid)
    return {yr.freq, yr.confidence, db, true, false};
  if (!yr.valid && pr.valid)
    return {pr.freq, 1.0, db, true, false};

  // YIN's period estimate arbitrates octave/overtone ambiguity; the reported
  // pitch is the spectral peak (the strongest partial, folded to its
  // fundamental), which is what the user is actually tuning against.
  if (std::abs(Music::centsDiff(yr.freq, pr.freq)) <= CROSSVAL_CENTS) {
    return {pr.freq, yr.confidence, db, true, true};
  }
  return {0.0, 1.0, db, false, false};
}

void CrossValidator::reset() {
  yin_.reset();
  peak_.reset();
};
