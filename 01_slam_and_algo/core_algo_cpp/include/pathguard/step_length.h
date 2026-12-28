#pragma once

#include "pathguard/core_types.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <deque>
#include <limits>

namespace pathguard {

// Mirrors gait_model/step_length.py. Input is the physical window before normalization.
using StepLengthWeights = std::array<double, 3>;
inline constexpr StepLengthWeights kDefaultStepWeights{0.5, 0.5, 0.04};

inline double stepLengthPrior(GaitActivity activity) {
    switch (activity) {
        case GaitActivity::Walk: return 0.62;
        case GaitActivity::SlowWalk: return 0.48;
        case GaitActivity::ShortStep: return 0.34;
        case GaitActivity::StartStop: return 0.50;
        default: return 0.0;
    }
}

// Hi3861 reports the acceleration peak-to-valley difference in g, not m/s².
inline double predictStepLengthFromSpan(double span_g, GaitActivity activity, double interval_ms,
                                        const StepLengthWeights& weights = kDefaultStepWeights) {
    const double prior = stepLengthPrior(activity);
    if (prior == 0.0) return 0.0;
    const double span = span_g * 9.80665;
    const bool valid = std::isfinite(span) && span >= 1e-6;
    const bool continuous = interval_ms >= 250 && interval_ms <= 1500;
    const double amplitude = valid ? std::clamp(0.45 * std::pow(span, 0.25), 0.20, 0.95) : prior;
    const double cadence = valid && continuous ? std::clamp(1000.0 / interval_ms - 1.8, -1.0, 1.0) : 0.0;
    return std::clamp(prior * weights[0] + amplitude * weights[1] + cadence * weights[2], 0.20, 0.95);
}

inline double predictStepLength(const std::deque<std::array<double, 6>>& window,
                                GaitActivity activity, double interval_ms, double hz,
                                const StepLengthWeights& weights = kDefaultStepWeights) {
    const double prior = stepLengthPrior(activity);
    if (prior == 0.0 || window.empty()) return 0.0;
    const bool continuous = interval_ms >= 250 && interval_ms <= 1500;
    const double duration = continuous ? interval_ms * 0.001 : 0.6;
    const auto samples = std::max<size_t>(2, static_cast<size_t>(duration * hz + 0.5));
    double lo = std::numeric_limits<double>::infinity(), hi = 0.0;
    for (size_t i = window.size() - std::min(samples, window.size()); i < window.size(); ++i) {
        const auto& a = window[i];
        const double g = std::sqrt(a[0]*a[0] + a[1]*a[1] + a[2]*a[2]);
        if (!std::isfinite(g)) { hi = lo; break; }
        lo = std::min(lo, g);
        hi = std::max(hi, g);
    }
    return predictStepLengthFromSpan(hi - lo, activity, interval_ms, weights);
}

}  // namespace pathguard
