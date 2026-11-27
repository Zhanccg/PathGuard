#pragma once
/**
 * @file AppController.h
 * @brief PC 中心前后端桥接中枢，严格实现 contracts/03_cpp_algorithm_contract.md 规定的 QML 接口
 * @author 成员 C 负责维护
 */

#include <QObject>
#include <QString>
#include <QVariantList>
#include <memory>
#include "pathguard/core_interfaces.h"

namespace pathguard {

class AppController : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool caneConnected READ caneConnected NOTIFY stateChanged)
    Q_PROPERTY(int harmonyClientsCount READ harmonyClientsCount NOTIFY stateChanged)
    Q_PROPERTY(bool simulationEnabled READ simulationEnabled WRITE setSimulationEnabled NOTIFY stateChanged)
    Q_PROPERTY(double poseX READ poseX NOTIFY poseUpdated)
    Q_PROPERTY(double poseY READ poseY NOTIFY poseUpdated)
    Q_PROPERTY(double walkYawDeg READ walkYawDeg NOTIFY poseUpdated)
    Q_PROPERTY(double caneYawDeg READ caneYawDeg NOTIFY poseUpdated)
    Q_PROPERTY(double canePitchDeg READ canePitchDeg NOTIFY poseUpdated)
    Q_PROPERTY(int stepCount READ stepCount NOTIFY poseUpdated)
    Q_PROPERTY(double radarHorizDistM READ radarHorizDistM NOTIFY poseUpdated)
    Q_PROPERTY(int alertLevel READ alertLevel NOTIFY navUpdated)
    Q_PROPERTY(QString latestVoiceText READ latestVoiceText NOTIFY navUpdated)
    Q_PROPERTY(double replanLatencyMs READ replanLatencyMs NOTIFY navUpdated)
    Q_PROPERTY(QVariantList globalPathPoints READ globalPathPoints NOTIFY navUpdated)
    Q_PROPERTY(QVariantList activePathPoints READ activePathPoints NOTIFY navUpdated)
    Q_PROPERTY(QVariantList tempObstaclePoints READ tempObstaclePoints NOTIFY navUpdated)

public:
    explicit AppController(QObject* parent = nullptr);

    bool caneConnected() const { return cane_connected_; }
    int harmonyClientsCount() const { return harmony_clients_; }
    bool simulationEnabled() const { return sim_enabled_; }
    void setSimulationEnabled(bool enabled);

    double poseX() const { return latest_pose_.x_m; }
    double poseY() const { return latest_pose_.y_m; }
    double walkYawDeg() const { return RadToDeg(latest_pose_.walk_yaw_rad); }
    double caneYawDeg() const { return RadToDeg(latest_pose_.cane_yaw_rad); }
    double canePitchDeg() const { return latest_pose_.cane_pitch_deg; }
    int stepCount() const { return static_cast<int>(latest_pose_.step_count); }
    double radarHorizDistM() const { return radar_horiz_dist_m_; }
    int alertLevel() const { return alert_level_; }
    QString latestVoiceText() const { return latest_voice_text_; }
    double replanLatencyMs() const { return replan_latency_ms_; }
    QVariantList globalPathPoints() const { return global_path_pts_; }
    QVariantList activePathPoints() const { return active_path_pts_; }
    QVariantList tempObstaclePoints() const { return temp_obs_pts_; }

    Q_INVOKABLE bool loadScene(const QString& poiJsonPath);
    Q_INVOKABLE void calibrateAtStart();
    Q_INVOKABLE void setCustomStartPose(double x_m, double y_m, double yaw_deg);
    Q_INVOKABLE void startNavigationTo(double goal_x_m, double goal_y_m, const QString& goalName);
    Q_INVOKABLE void injectVirtualObstacle(double x_m, double y_m);
    Q_INVOKABLE void clearAllTemporalObstacles();
    Q_INVOKABLE void setAlgorithmParams(double weinbergK, double safeRadiusM, double radarTriggerDistM);

signals:
    void stateChanged();
    void poseUpdated();
    void navUpdated();
    void mapLayersUpdated();
    void imuWaveformSampled(double accelMagFiltered, bool isStepPeak, double radarDistM);

private:
    AlgorithmConfig config_;
    std::unique_ptr<IGridMapEngine> map_engine_;
    std::unique_ptr<ILocalizationEngine> loc_engine_;
    std::unique_ptr<IPathPlanner> planner_;

    bool cane_connected_{false};
    int harmony_clients_{0};
    bool sim_enabled_{true};
    PoseEstimate latest_pose_{};
    double radar_horiz_dist_m_{9.99};
    int alert_level_{0};
    QString latest_voice_text_;
    double replan_latency_ms_{0.0};
    QVariantList global_path_pts_;
    QVariantList active_path_pts_;
    QVariantList temp_obs_pts_;
};

}  // namespace pathguard