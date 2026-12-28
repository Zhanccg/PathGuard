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
};

// UDP repeats the last confirmed step on every sample. Only a new count can move PDR.
class BoardGaitTracker {
public:
    void reset() { *this = BoardGaitTracker{}; }

    GaitModelOutput update(uint32_t now, const BoardGaitPacket& packet,
                           const StepLengthWeights& weights = kDefaultStepWeights) {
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
        out.estimated_step_length_m = predictStepLengthFromSpan(
            packet.span_g, out.activity, continuous_ && delta == 1 ? interval : 0, weights);
        out.timestamp_ms = packet.step_ms;
        out.step_event = true;
        continuous_ = true;
        return out;
    }

private:
    bool initialized_{false};
    bool continuous_{false};
    uint32_t count_{0};
    uint32_t last_packet_ms_{0};
    uint32_t last_step_ms_{0};
};

}  // namespace pathguard
