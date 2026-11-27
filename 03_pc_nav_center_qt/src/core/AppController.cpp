#include "core/AppController.h"

namespace pathguard {

AppController::AppController(QObject* parent)
    : QObject(parent),
      map_engine_(CreateGridMapEngine()),
      loc_engine_(CreateLocalizationEngine(config_)),
      planner_(CreatePathPlanner(config_)) {}

void AppController::setSimulationEnabled(bool enabled) {
    if (sim_enabled_ != enabled) {
        sim_enabled_ = enabled;
        emit stateChanged();
    }
}

bool AppController::loadScene(const QString& poiJsonPath) {
    // TODO(成员 C): 解析 *_pois.json 并调用 map_engine_->loadFromYaml(...)
    (void)poiJsonPath;
    emit mapLayersUpdated();
    return true;
}

void AppController::calibrateAtStart() {
    loc_engine_->resetAndCalibrate(1.50, 1.50, 0.0, 0.0);
    latest_pose_ = loc_engine_->currentPose();
    emit poseUpdated();
}

void AppController::setCustomStartPose(double x_m, double y_m, double yaw_deg) {
    loc_engine_->resetAndCalibrate(x_m, y_m, DegToRad(yaw_deg), 0.0);
    latest_pose_ = loc_engine_->currentPose();
    emit poseUpdated();
}

void AppController::startNavigationTo(double goal_x_m, double goal_y_m, const QString& goalName) {
    (void)goalName;
    const auto res = planner_->plan(latest_pose_, Point2M{goal_x_m, goal_y_m}, *map_engine_, false);
    replan_latency_ms_ = res.compute_time_ms;
    latest_voice_text_ = QString::fromStdString(res.initial_guidance.tts_text);
    emit navUpdated();
}

void AppController::injectVirtualObstacle(double x_m, double y_m) {
    map_engine_->upsertTemporalObstacle(x_m, y_m, 0);
    emit navUpdated();
}

void AppController::clearAllTemporalObstacles() {
    map_engine_->clearTemporalObstacles();
    temp_obs_pts_.clear();
    emit navUpdated();
}

void AppController::setAlgorithmParams(double weinbergK, double safeRadiusM, double radarTriggerDistM) {
    config_.weinberg_k = weinbergK;
    config_.inflation_core_radius_m = safeRadiusM;
    config_.dynamic_obs_trigger_dist_m = radarTriggerDistM;
    loc_engine_->updateConfig(config_);
}

}  // namespace pathguard