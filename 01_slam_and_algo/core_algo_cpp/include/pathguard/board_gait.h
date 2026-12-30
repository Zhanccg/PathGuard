#pragma once

#include "pathguard/step_length.h"

namespace pathguard {

struct BoardGaitPacket {
    bool present{false};
    bool valid{false};
    bool moving{false};
    double probability{0};
    uint32_t steps{0};
    uint32_t step_ms{0};
    double span_g{0};
    double clean_a{-1.0};
};

// The board reports a binary moving flag. No activity prior is available here.
struct BoardStepFeatures {
    double weinberg_m;
    double cadence_offset_hz;
};

inline BoardStepFeatures boardStepFeatures(double span_g, uint32_t interval_ms) {
    const double cadence = interval_ms >= 320 && interval_ms <= 1500
        ? std::clamp(1000.0 / interval_ms - 1.8, -1.0, 1.0) : 0.0;
    return {0.45 * std::pow(9.80665 * span_g, 0.25), cadence};
}

struct BoardStepModel {
    // Uncalibrated starting values. A fitted model has its own intercept.
    double intercept_m{0.0};
    double amplitude_gain{1.0};
    double cadence_gain{0.12};
    double personal_scale{1.0};
    bool fitted{false};

    double predict(BoardStepFeatures x) const {
        const double raw = intercept_m + amplitude_gain * x.weinberg_m +
                           cadence_gain * x.cadence_offset_hz;
        // Before training, allow short steps without increasing the previous
        // estimator's distance on high-amplitude false positives.
        const double legacy = 0.31 + 0.5 * std::clamp(x.weinberg_m, 0.20, 0.95)
                              + 0.04 * x.cadence_offset_hz;
        const double base = fitted ? raw : std::min(raw, legacy);
        return std::clamp(personal_scale * std::clamp(base, 0.20, 0.95), 0.20, 0.95);
    }
};

// UDP repeats the last confirmed step on every sample. Only a new count can move PDR.
class BoardGaitTracker {
public:
    void reset() { *this = BoardGaitTracker{}; }

    GaitModelOutput update(uint32_t now, const BoardGaitPacket& packet,
                           const BoardStepModel& model = {}) {
        GaitModelOutput out{};
        out.timestamp_ms = now;
        out.stream_valid = packet.valid;
        if (!packet.valid) return out;
        out.model_total_steps = packet.steps;
        out.activity = packet.moving ? GaitActivity::Walk : GaitActivity::Unknown;
        out.confidence = packet.probability;

        // Unsigned differences allow the 32-bit millisecond clock to wrap.
        const uint32_t elapsed = now - last_packet_ms_;
        if (initialized_ && elapsed > 0x7fffffffU) {
            // Ignore delayed packets, even when they are several seconds old.
            // After a reboot the board starts with no confirmed steps.
            if (now >= 1500U || packet.steps != 0 || packet.step_ms != 0) return out;
            initialized_ = false;
        }
        const uint32_t delta = packet.steps - count_;
        const uint32_t interval = packet.step_ms - last_step_ms_;
        const bool baseline = !initialized_ || elapsed > 1500U;
        if (!baseline && delta > 0x7fffffffU) return out;
        initialized_ = true;
        last_packet_ms_ = now;
        if (!packet.moving || baseline) continuous_ = false;
        if (!baseline && delta == 0) return out;
        count_ = packet.steps;
        last_step_ms_ = packet.step_ms;
        // A recovered startup peak may precede its report by up to 650 ms.
        if (baseline || !packet.moving || now - packet.step_ms > 1000U ||
            !(packet.span_g > 0) || !std::isfinite(packet.span_g) ||
            (continuous_ && (interval < 320U || interval > 0x7fffffffU))) {
            continuous_ = false;
            return out;
        }
        // A count jump contains only the newest span. Never invent missing positions.
        interval_ms_ = continuous_ && delta == 1 ? interval : 0;
        out.estimated_step_length_m = model.predict(boardStepFeatures(packet.span_g, interval_ms_));
        out.timestamp_ms = packet.step_ms;
        out.step_event = true;
        continuous_ = true;
        return out;
    }

    uint32_t lastIntervalMs() const { return interval_ms_; }

private:
    uint32_t interval_ms_{0};
    bool initialized_{false};
    bool continuous_{false};
    uint32_t count_{0};
    uint32_t last_packet_ms_{0};
    uint32_t last_step_ms_{0};
};

}  // namespace pathguard
