#pragma once
#include "hann_window.h"
#include "kalman_smoother.h"
#include <fftw3.h>
#include <vector>

struct YINResult {
  double freq, confidence, db;
  bool valid;
};

struct PeakResult {
  double freq;     // fundamental, resolved from the dominant spectral peak
  double dominant; // frequency of the strongest spectral peak (may be an overtone)
  double db;
  bool valid;
};

struct CrossResult {
  double freq, confidence, db;
  bool valid, crossValidated;
};

class YINDetector {
  int N_, maxLag_, minLag_;
  std::vector<double> diff_, cmnd_;
  KalmanSmoother kalman_;

public:
  explicit YINDetector(int N);
  YINResult detect(const std::vector<double> &frame);
  void reset();
};

// Finds the strongest spectral peak and folds it down to its fundamental if
// it turns out to be an overtone.
class PeakDetector {
  int N_;
  fftw_plan plan_;
  double *in_;
  fftw_complex *out_;
  HannWindow win_;
  KalmanSmoother kalman_;

public:
  explicit PeakDetector(int N);
  ~PeakDetector();
  PeakResult detect(const std::vector<double> &frame);
  void reset();
};

class CrossValidator {
  YINDetector yin_;
  PeakDetector peak_;

public:
  explicit CrossValidator(int N);
  CrossResult detect(const std::vector<double> &frame);
  void reset();
};
