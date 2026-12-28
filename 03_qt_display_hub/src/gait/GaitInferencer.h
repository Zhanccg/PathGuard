#pragma once
#include <QString>
#include "pathguard/step_length.h"

namespace pathguard {

class GaitInferencer {
public:
    GaitInferencer();
    ~GaitInferencer();

    bool load(const QString& modelPath, const QString& metaPath);
    bool isReady() const { return ready_; }
    StepLengthWeights stepWeights() const;
    void reset();

    // Feed one raw IMU frame; fills current gait model output state.
    bool processFrame(const ImuSample& imu, GaitModelOutput& out);

private:
    struct Impl;
    Impl* impl_{nullptr};
    bool ready_{false};
};

}  // namespace pathguard
