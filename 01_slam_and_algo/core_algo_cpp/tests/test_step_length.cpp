#include "pathguard/board_gait.h"

int main() {
    using namespace pathguard;
    using A = GaitActivity;
    std::deque<std::array<double, 6>> window(50);
    for (auto& sample : window) sample[2] = 1.0;
    if (predictStepLength(window, A::Walk, 500, 50) != 0.62) return 1;
    window[0][2] = 8.0;  // Outside the last step.
    window[40][2] = 0.8;
    window[49][2] = 1.2;
    const double length = predictStepLength(window, A::Walk, 500, 50);
    if (std::abs(length - 0.6346486821112509) > 1e-9) return 2;
    if (predictStepLength(window, A::Walk, 700, 50) >= length) return 3;
    if (predictStepLength(window, A::ShortStep, 500, 50) >= length) return 4;
    for (auto activity : {A::Turn, A::Stop, A::Shake, A::Unknown}) {
        if (predictStepLength(window, activity, 500, 50) != 0.0) return 5;
    }
    if (predictStepLength(window, A::Walk, 500, 50, {1, 0, 0}) != 0.62) return 6;
    if (predictStepLength(window, A::Walk, 500, 50, {1, 1, 0}) != 0.95) return 7;

    BoardGaitTracker tracker;
    BoardGaitPacket p{true, true, true, 0.94, 17, 1000, 0.4};
    if (tracker.update(1020, p).step_event) return 8;  // Connect mid-walk.
    auto send = [&](uint32_t count, uint32_t stamp) {
        p.steps = count;
        p.step_ms = stamp;
        return tracker.update(stamp + 20, p);
    };
    auto first = send(18, 1500);
    if (!first.step_event || first.timestamp_ms != 1500 ||
        first.estimated_step_length_m != predictStepLengthFromSpan(0.4, A::Walk, 0)) return 9;
    if (tracker.update(1540, p).step_event || send(17, 1000).step_event ||
        send(18, 1500).step_event) return 10;
    const auto next = send(19, 2000);
    if (!next.step_event || std::abs(next.estimated_step_length_m - length) > 1e-9) return 11;
    if (send(21, 3000).estimated_step_length_m != first.estimated_step_length_m) return 12;
    p.moving = false;
    if (send(22, 3500).step_event) return 13;
    p.moving = true;
    if (tracker.update(3540, p).step_event || send(23, 4000).estimated_step_length_m !=
        first.estimated_step_length_m) return 14;
    p.valid = false;
    if (tracker.update(4100, p).stream_valid) return 15;
    p.valid = true;
    p.span_g = 0;
    if (send(24, 4500).step_event) return 16;
    p.span_g = 0.4;
    if (send(25, 7000).step_event || send(0, 0).step_event || !send(1, 1000).step_event) return 17;
    tracker.reset();
    if (send(1, 1000).step_event) return 18;
    p.steps = 2;
    p.step_ms = 1400;
    if (tracker.update(2020, p, {1, 0, 0}).estimated_step_length_m != 0.62) return 19;
    tracker.reset();
    send(33, UINT32_MAX - 800);
    send(34, UINT32_MAX - 300);
    if (std::abs(send(35, 199).estimated_step_length_m - length) > 1e-9) return 20;
    tracker.reset();
    send(7, 4000);
    if (!send(8, 4500).step_event || send(2, 1500).step_event ||
        send(8, 4500).step_event || !send(9, 5000).step_event) return 21;
    return 0;
}
