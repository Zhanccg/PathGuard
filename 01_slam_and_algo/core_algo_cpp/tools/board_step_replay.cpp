// Emit the exact features consumed by Qt. Old 50 Hz captures can be replayed
// through the compiled firmware model when they predate the UDP step fields.
#include "gait_binary_model.h"
#include "pathguard/board_gait.h"
#include <iomanip>
#include <iostream>
#include <string>

int main(int argc, char** argv) {
    if (argc != 2) return 1;
    const std::string mode(argv[1]);
    if (mode != "imu" && mode != "udp") return 1;
    GaitStepTracker fw{};
    gait_tracker_init(&fw, GAIT_DEFAULT_THRESHOLD);
    pathguard::BoardGaitTracker tracker;
    std::cout << std::setprecision(16)
              << "report_ms,steps,step_ts,step_span,interval_ms,weinberg_m,cadence_offset_hz,default_m,legacy_m\n";
    uint32_t now;
    while (std::cin >> now) {
        pathguard::BoardGaitPacket p{};
        if (mode == "imu") {
            float ax, ay, az, gz, roll, pitch;
            if (!(std::cin >> ax >> ay >> az >> gz >> roll >> pitch)) return 2;
            gait_tracker_push_50hz(&fw, ax, ay, az, gz, roll, pitch, now);
            p = {true, true, fw.mv != 0, std::round(fw.mvp * 100.) / 100.,
                 fw.total_steps, fw.last_step_ms, std::round(fw.last_step_span_g * 1000.) / 1000.};
        } else {
            p.present = p.valid = true;
            if (!(std::cin >> p.moving >> p.probability >> p.steps >> p.step_ms >> p.span_g))
                return 2;
        }
        const auto event = tracker.update(now, p);
        if (!event.step_event) continue;
        const auto dt = tracker.lastIntervalMs();
        const auto x = pathguard::boardStepFeatures(p.span_g, dt);
        std::cout << now << ',' << p.steps << ',' << p.step_ms << ',' << p.span_g << ','
                  << dt << ',' << x.weinberg_m << ',' << x.cadence_offset_hz << ','
                  << event.estimated_step_length_m << ','
                  << pathguard::predictStepLengthFromSpan(p.span_g, pathguard::GaitActivity::Walk, dt) << '\n';
    }
    return std::cin.eof() ? 0 : 2;
}
