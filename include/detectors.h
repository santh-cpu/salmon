#pragma once
#include "hann_window.h"
#include "kalman_smoother.h"
#include <fftw3.h>
#include <vector>

struct YINResult {
  double freq, confidence, db; // freq is the raw (unsmoothed) estimate
  bool valid;
};

// Result of looking for a given pitch's harmonics in the spectrum.
struct HarmonicEstimate {
  double freq;  // fundamental implied by the chosen partial (partial / order)
  int order;    // which harmonic was used (1 = fundamental)
  bool valid;
  bool overrodeHint; // spectrum contradicted YIN's octave (YIN was too high)
};

struct CrossResult {
  double freq, confidence, db;
  bool valid, crossValidated;
};

class YINDetector {
  int N_, maxLag_, minLag_;
  std::vector<double> diff_, cmnd_;

public:
  explicit YINDetector(int N);
  YINResult detect(const std::vector<double> &frame);
};

// Zero-padded FFT of the frame. YIN decides *which* pitch is being played (it
// is robust to missing fundamentals); the spectrum is used to *measure* it,
// because a time-domain match is pulled sharp by string inharmonicity while a
// spectral peak is not.
class SpectrumAnalyzer {
  int N_, M_;
  fftw_plan plan_;
  double *in_;
  fftw_complex *out_;
  HannWindow win_;
  std::vector<double> mag_;

  struct Peak {
    double freq = 0.0, mag = 0.0;
    bool found = false;
  };
  Peak peakNear(double freq) const;
  bool aboveFloor(const Peak &p) const;

public:
  explicit SpectrumAnalyzer(int N);
  ~SpectrumAnalyzer();
  SpectrumAnalyzer(const SpectrumAnalyzer &) = delete;
  SpectrumAnalyzer &operator=(const SpectrumAnalyzer &) = delete;

  void analyze(const std::vector<double> &frame);
  // Given a pitch from YIN, measure it from its strongest low-order harmonic.
  HarmonicEstimate measure(double hintFreq) const;
};

class CrossValidator {
  YINDetector yin_;
  SpectrumAnalyzer spec_;
  KalmanSmoother kalman_;

public:
  explicit CrossValidator(int N);
  CrossResult detect(const std::vector<double> &frame);
  void reset();
};
