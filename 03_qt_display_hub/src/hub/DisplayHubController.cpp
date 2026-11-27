#include "hub/DisplayHubController.h"

namespace pathguard {

DisplayHubController::DisplayHubController(QObject* parent)
    : QObject(parent),
      map_engine_(CreateGridMapEngine()),
      loc_engine_(CreateLocalizationEngine(cfg_)),
      planner_(CreatePathPlanner(cfg_)) {}

bool DisplayHubController::loadScene(const QString& poiJsonPath) {
    (void)poiJsonPath;
    // TODO(成员 3): 加载 .pgm/.yaml 生成底图及 Base64 PNG，同步下发 scene_meta 给鸿蒙端
    return true;
}

void DisplayHubController::startNavTo(double xM, double yM, const QString& goalName) {
    (void)goalName;
    const auto res = planner_->plan(pose_, Point2M{xM, yM}, *map_engine_, false);
    latest_voice_text_ = QString::fromStdString(res.initial_guidance.tts_text);
    emit navChanged();
}

void DisplayHubController::injectMockObstacle(double xM, double yM) {
    map_engine_->upsertTemporalObstacle(xM, yM, 0);
    emit navChanged();
}

}  // namespace pathguard