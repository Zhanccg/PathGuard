#pragma once
/**
 * @file DisplayHubController.h
 * @brief 成员 3 中转调度核心：收 Hi3861 UDP & 鸿蒙 IMU -> 调成员 1 算法 -> 刷新大屏 & 推送鸿蒙端
 * @note 对应契约: contracts/03_algo_and_qt_hub_contract.md
 */
#include <QObject>
#include <QString>
#include <QVariantList>
#include <memory>
#include "pathguard/core_interfaces.h"

namespace pathguard {

class DisplayHubController : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool caneOnline READ caneOnline NOTIFY statusChanged)
    Q_PROPERTY(bool harmonyOnline READ harmonyOnline NOTIFY statusChanged)
    Q_PROPERTY(QString imuSourceMode READ imuSourceMode NOTIFY statusChanged)
    Q_PROPERTY(double poseX READ poseX NOTIFY poseChanged)
    Q_PROPERTY(double poseY READ poseY NOTIFY poseChanged)
    Q_PROPERTY(double yawDeg READ yawDeg NOTIFY poseChanged)
    Q_PROPERTY(double radarDistM READ radarDistM NOTIFY navChanged)
    Q_PROPERTY(int alertLevel READ alertLevel NOTIFY navChanged)
    Q_PROPERTY(QVariantList plannedPath READ plannedPath NOTIFY navChanged)
    Q_PROPERTY(QVariantList tempObstacles READ tempObstacles NOTIFY navChanged)
    Q_PROPERTY(QString latestVoiceText READ latestVoiceText NOTIFY navChanged)

public:
    explicit DisplayHubController(QObject* parent = nullptr);

    bool caneOnline() const { return cane_online_; }
    bool harmonyOnline() const { return harmony_online_; }
    QString imuSourceMode() const { return imu_source_mode_; }
    double poseX() const { return pose_.x_m; }
    double poseY() const { return pose_.y_m; }
    double yawDeg() const { return RadToDeg(pose_.walk_yaw_rad); }
    double radarDistM() const { return radar_dist_m_; }
    int alertLevel() const { return alert_level_; }
    QVariantList plannedPath() const { return planned_path_; }
    QVariantList tempObstacles() const { return temp_obstacles_; }
    QString latestVoiceText() const { return latest_voice_text_; }

    Q_INVOKABLE bool loadScene(const QString& poiJsonPath);
    Q_INVOKABLE void startNavTo(double xM, double yM, const QString& goalName);
    Q_INVOKABLE void injectMockObstacle(double xM, double yM);

signals:
    void statusChanged();
    void poseChanged();
    void navChanged();

private:
    AlgorithmConfig cfg_;
    std::unique_ptr<IGridMapEngine> map_engine_;
    std::unique_ptr<ILocalizationEngine> loc_engine_;
    std::unique_ptr<IPathPlanner> planner_;

    bool cane_online_{false};
    bool harmony_online_{false};
    QString imu_source_mode_{QStringLiteral("cane")};
    PoseEstimate pose_{};
    double radar_dist_m_{9.99};
    int alert_level_{0};
    QVariantList planned_path_;
    QVariantList temp_obstacles_;
    QString latest_voice_text_;
};

}  // namespace pathguard