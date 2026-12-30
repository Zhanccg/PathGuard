#pragma once
/**
 * @file DisplayHubController.h
 * @brief 成员 3 中转调度核心：按契约 01~04 对接算法、Hi3861 与 Android 端
 */
#include <QObject>
#include <QString>
#include <QVariantList>
#include <QImage>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QMap>
#include <vector>
#include <memory>
#include <deque>
#include "pathguard/core_interfaces.h"
#include "pathguard/board_gait.h"
#include "gait/GaitInferencer.h"

namespace pathguard {

class CaneUdpReceiver;
class AndroidWsHub;
class GaitSessionStore;

class DisplayHubController : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool caneOnline READ caneOnline NOTIFY statusChanged)
    Q_PROPERTY(bool androidOnline READ androidOnline NOTIFY statusChanged)
    Q_PROPERTY(QString imuSourceMode READ imuSourceMode NOTIFY statusChanged)
    Q_PROPERTY(bool gaitModelActive READ gaitModelActive NOTIFY statusChanged)
    Q_PROPERTY(bool boardGaitActive READ boardGaitActive NOTIFY statusChanged)
    Q_PROPERTY(double lastStepLengthM READ lastStepLengthM NOTIFY poseChanged)
    Q_PROPERTY(double gaitModelProb READ gaitModelProb NOTIFY gaitTraceChanged)
    Q_PROPERTY(double gaitGzDegS READ gaitGzDegS NOTIFY gaitTraceChanged)
    Q_PROPERTY(double gaitRawAccelG READ gaitRawAccelG NOTIFY gaitTraceChanged)
    Q_PROPERTY(double gaitCleanAccelG READ gaitCleanAccelG NOTIFY gaitTraceChanged)
    Q_PROPERTY(double gaitGateThreshold READ gaitGateThreshold CONSTANT)
    Q_PROPERTY(double canePacketRateHz READ canePacketRateHz NOTIFY caneTelemetryChanged)
    Q_PROPERTY(double caneThroughputKBps READ caneThroughputKBps NOTIFY caneTelemetryChanged)
    Q_PROPERTY(double caneLossRate READ caneLossRate NOTIFY caneTelemetryChanged)
    Q_PROPERTY(int caneDistCm READ caneDistCm NOTIFY caneTelemetryChanged)
    Q_PROPERTY(double poseX READ poseX NOTIFY poseChanged)
    Q_PROPERTY(double poseY READ poseY NOTIFY poseChanged)
    Q_PROPERTY(double yawDeg READ yawDeg NOTIFY poseChanged)
    Q_PROPERTY(double filteredAccelG READ filteredAccelG NOTIFY poseChanged)
    Q_PROPERTY(double imuAccelG READ imuAccelG NOTIFY poseChanged)
    Q_PROPERTY(int stepCount READ stepCount NOTIFY poseChanged)
    Q_PROPERTY(double posStdM READ posStdM NOTIFY poseChanged)
    Q_PROPERTY(double locConfidence READ locConfidence NOTIFY poseChanged)
    Q_PROPERTY(bool navPaused READ navPaused NOTIFY poseChanged)
    Q_PROPERTY(QString currentActivity READ currentActivity NOTIFY poseChanged)
    Q_PROPERTY(double estimatedStrideScale READ estimatedStrideScale NOTIFY poseChanged)
    Q_PROPERTY(bool mapClamped READ mapClamped NOTIFY poseChanged)
    Q_PROPERTY(bool stepDetected READ stepDetected NOTIFY poseChanged)
    Q_PROPERTY(double radarDistM READ radarDistM NOTIFY radarChanged)
    Q_PROPERTY(double radarAzimuthDeg READ radarAzimuthDeg NOTIFY radarChanged)
    Q_PROPERTY(int radarValidity READ radarValidity NOTIFY radarChanged)
    Q_PROPERTY(QString radarValidityText READ radarValidityText NOTIFY radarChanged)
    Q_PROPERTY(int alertLevel READ alertLevel NOTIFY navChanged)
    Q_PROPERTY(QString navStatus READ navStatus NOTIFY navChanged)
    Q_PROPERTY(QVariantList plannedPath READ plannedPath NOTIFY navChanged)
    Q_PROPERTY(QVariantList tempObstacles READ tempObstacles NOTIFY navChanged)
    Q_PROPERTY(QString latestVoiceText READ latestVoiceText NOTIFY navChanged)
    Q_PROPERTY(QVariantList ttsHistory READ ttsHistory NOTIFY ttsHistoryChanged)
    Q_PROPERTY(QImage mapImage READ mapImage NOTIFY mapChanged)
    Q_PROPERTY(QString sceneId READ sceneId NOTIFY mapChanged)
    Q_PROPERTY(QString sceneName READ sceneName NOTIFY mapChanged)
    Q_PROPERTY(int mapWidthPx READ mapWidthPx NOTIFY mapChanged)
    Q_PROPERTY(int mapHeightPx READ mapHeightPx NOTIFY mapChanged)
    Q_PROPERTY(double mapResolutionM READ mapResolutionM NOTIFY mapChanged)
    Q_PROPERTY(double mapOriginXM READ mapOriginXM NOTIFY mapChanged)
    Q_PROPERTY(double mapOriginYM READ mapOriginYM NOTIFY mapChanged)
    Q_PROPERTY(double mapWorldWidthM READ mapWorldWidthM NOTIFY mapChanged)
    Q_PROPERTY(double mapWorldHeightM READ mapWorldHeightM NOTIFY mapChanged)
    Q_PROPERTY(QVariantList pois READ pois NOTIFY mapChanged)
    Q_PROPERTY(QString pointCloudPath READ pointCloudPath CONSTANT)
    Q_PROPERTY(QString currentUserId READ currentUserId NOTIFY userChanged)
    Q_PROPERTY(QString currentUserLabel READ currentUserLabel NOTIFY userChanged)
    Q_PROPERTY(int currentUserPlaceCount READ currentUserPlaceCount NOTIFY userChanged)

public:
    explicit DisplayHubController(QObject* parent = nullptr);
    ~DisplayHubController() override;

    bool caneOnline() const { return cane_online_; }
    bool androidOnline() const { return android_online_; }
    QString imuSourceMode() const { return imu_source_mode_; }
    bool gaitModelActive() const { return gait_model_active_; }
    bool boardGaitActive() const { return board_gait_active_; }
    double lastStepLengthM() const { return last_step_length_m_; }
    double gaitModelProb() const { return gait_model_prob_; }
    double gaitGzDegS() const { return gait_gz_deg_s_; }
    double gaitRawAccelG() const { return imu_accel_g_; }
    double gaitCleanAccelG() const { return gait_clean_accel_g_; }
    double gaitGateThreshold() const;
    double canePacketRateHz() const;
    double caneThroughputKBps() const;
    double caneLossRate() const;
    int caneDistCm() const { return last_radar_.dist_cm; }
    double poseX() const { return pose_.x_m; }
    double poseY() const { return pose_.y_m; }
    double yawDeg() const { return RadToDeg(pose_.walk_yaw_rad); }
    double filteredAccelG() const { return filtered_accel_g_; }
    double imuAccelG() const { return imu_accel_g_; }
    int stepCount() const { return step_count_; }
    double posStdM() const { return pose_.pos_std_m; }
    double locConfidence() const { return pose_.localization_confidence; }
    bool navPaused() const { return nav_paused_; }
    QString currentActivity() const;
    double estimatedStrideScale() const { return pose_.estimated_stride_scale; }
    bool mapClamped() const { return map_clamped_; }
    bool stepDetected() const { return step_detected_; }
    double radarDistM() const { return radar_dist_m_; }
    double radarAzimuthDeg() const { return radar_azimuth_deg_; }
    int radarValidity() const { return static_cast<int>(radar_validity_); }
    QString radarValidityText() const;
    int alertLevel() const { return alert_level_; }
    QString navStatus() const { return nav_status_; }
    QVariantList plannedPath() const { return planned_path_; }
    QVariantList tempObstacles() const { return temp_obstacles_; }
    QString latestVoiceText() const { return latest_voice_text_; }
    QVariantList ttsHistory() const { return tts_history_; }
    QImage mapImage() const { return map_image_; }
    QString sceneId() const { return scene_id_; }
    QString sceneName() const { return scene_name_; }
    int mapWidthPx() const { return map_width_px_; }
    int mapHeightPx() const { return map_height_px_; }
    double mapResolutionM() const { return resolution_m_; }
    double mapOriginXM() const { return origin_xm_; }
    double mapOriginYM() const { return origin_ym_; }
    double mapWorldWidthM() const { return map_width_px_ * resolution_m_; }
    double mapWorldHeightM() const { return map_height_px_ * resolution_m_; }
    QVariantList pois() const { return pois_view_; }
    QString pointCloudPath() const;
    QString currentUserId() const { return current_user_id_; }
    QString currentUserLabel() const;
    int currentUserPlaceCount() const { return current_user_place_count_; }

    void bindNetwork(CaneUdpReceiver* cane, AndroidWsHub* android);

    Q_INVOKABLE bool loadScene(const QString& poiJsonPath);
    Q_INVOKABLE void startNavTo(double xM, double yM, const QString& goalName);
    Q_INVOKABLE void injectMockObstacle(double xM, double yM);
    Q_INVOKABLE void injectObstacleAhead();
    Q_INVOKABLE void calibrateOrigin();
    Q_INVOKABLE void pauseNav();
    Q_INVOKABLE void triggerEmergency();

    // 步态长期存储接口（SQLite gait_sessions 表）
    Q_INVOKABLE QVariantList recentGaitSessions(int limit) const;
    Q_INVOKABLE QVariantList userGaitSessions(const QString& userId, int limit) const;
    Q_INVOKABLE QVariantMap currentGaitSummary() const;
    Q_INVOKABLE QVariantMap userGaitSummary(const QString& userId) const;
    Q_INVOKABLE QString gaitDatabasePath() const;

signals:
    void statusChanged();
    void poseChanged();
    void gaitTraceChanged();
    void navChanged();
    void mapChanged();
    void ttsHistoryChanged();
    void caneTelemetryChanged();
    void radarChanged();
    void userChanged();
    void gaitHistoryChanged();

private slots:
    void onCanePacket(bool hasImu,
                      const pathguard::ImuSample& imu,
                      const pathguard::RadarSample& radar,
                      const pathguard::BoardGaitPacket& gait);
    void onPhoneImu(const pathguard::ImuSample& imu);
    void onAndroidCmd(const QString& action, const QJsonObject& payload);
    void onTtsReport(const QString& text, const QString& source,
                     const QString& priority);
    void onAndroidUserSync(const QString& action, const QJsonObject& payload);
    void onCaneOnlineChanged(bool online);
    void onAndroidOnlineChanged(bool online);
    void onNavStateTimer();

private:
    struct TempObstacleRecord {
        double x;
        double y;
        qint64 ts;
        int hits = 1;
    };

    void processSensor(const ImuSample& imu,
                       const RadarSample& radar,
                       bool allowReplan,
                       const BoardGaitPacket& board = {});
    void setBoardGaitActive(bool active);
    void speakStepGuidance(const GuidanceOutput& guidance);
    QString resolvedGaitUserId(const QString& explicitUserId = QString()) const;
    void beginGaitSession(const QString& goalName);
    void endGaitSession(const QString& reason);
    void accumulateGaitActivity(qint64 nowMs);
    void recordGaitStep(double stepLenM, qint64 stepMs);
    void rebuildPlannedPath();
    void rebuildTempObstacleList();
    void addTempObstacle(double x, double y, uint64_t nowMs, bool confirmed = false);
    bool updateAlertFromDistance(double distM, const QString& plannerText);
    void setTtsEvent(const QString& text,
                     const QString& priority,
                     bool speakNow);
    void publishNavState(bool immediate);
    void sendSceneMetaToAndroid();
    void sendUserStats(const QString& userId);
    QString userDataDir() const;
    QString userProfilesDir() const;
    void applyCalibration(double xM, double yM, double yawRad);
    void resetSceneState();
    void syncImuSourceConfig(const ImuSample& imu);
    QString calcVibrationMode() const;
    double calcRemainDistM() const;
    QJsonArray pathPointsJson() const;
    QJsonArray tempObstaclesJson() const;

    AlgorithmConfig cfg_;
    std::unique_ptr<GaitInferencer> gait_inferencer_;
    std::unique_ptr<IGridMapEngine> map_engine_;
    std::unique_ptr<ILocalizationEngine> loc_engine_;
    std::unique_ptr<IPathPlanner> planner_;

    CaneUdpReceiver* cane_udp_{nullptr};
    AndroidWsHub* android_ws_{nullptr};

    bool cane_online_{false};
    bool android_online_{false};
    QString imu_source_mode_{QStringLiteral("cane")}; // "cane" / "phone"

    PoseEstimate pose_{};
    RadarSample last_radar_{};
    double last_imu_yaw_deg_{0.0};
    double radar_dist_m_{9.99};
    double radar_azimuth_deg_{0.0};
    RadarValidity radar_validity_{RadarValidity::InvalidTimeoutOrNoData};
    bool nav_paused_{false};
    GaitActivity current_activity_{GaitActivity::Unknown};
    bool step_detected_{false};
    bool map_clamped_{false};
    bool gait_model_active_{false};
    bool board_gait_active_{false};
    BoardGaitTracker board_tracker_;
    BoardStepModel board_step_model_;
    double last_step_length_m_{0.0};
    std::deque<double> recent_step_lengths_m_;
    std::optional<size_t> spoken_waypoint_;
    bool spoken_with_steps_{false};
    double gait_model_prob_{0.0};
    double gait_gz_deg_s_{0.0};
    double gait_clean_accel_g_{-1.0};
    bool has_radar_mount_override_{false};
    RadarMountMode radar_mount_override_{RadarMountMode::IndependentUnaligned};
    int alert_level_{0}; // 0安全 /1注意 /2绕行重规划 /3紧急停步
    double filtered_accel_g_{0.0}; // 算法滤波后步态加速度波形
    double imu_accel_g_{0.0};      // 原始 IMU 三轴加速度模值

    QVariantList planned_path_;     // QML: [{x,y}]
    QVariantList temp_obstacles_;   // QML: [{x,y}]
    QList<TempObstacleRecord> temp_obstacle_records_;
    QString latest_voice_text_;
    QVariantList tts_history_; // QML: [{text, source, sourceLabel, priority, ts, time}]
    QImage map_image_;

    // 距 2.0 / 1.2 / 0.5m 阈值分档，用于跨越阈值时立即补发 nav_state
    int last_dist_bucket_{0};

    // 契约 01 场景默认起点，calibrate_origin payload 为空时恢复到此位置
    double default_start_x_m_{0.0};
    double default_start_y_m_{0.0};
    double default_start_yaw_rad_{0.0};

    bool has_phone_imu_{false};
    ImuSample last_phone_imu_{};

    bool has_goal_{false};
    double goal_x_m_{0.0};
    double goal_y_m_{0.0};
    QString goal_name_;
    std::vector<Point2M> activeWaypoints_;
    QString nav_status_{QStringLiteral("idle")};
    int step_count_{0};
    qint64 last_replan_ms_{0};

    // TTS 防重
    int tts_event_id_{0};
    bool tts_speak_now_{false};
    QString tts_priority_{QStringLiteral("normal")};

    // 契约 01 场景信息
    QString scene_id_{QStringLiteral("corridor_demo")};
    QString scene_name_{QStringLiteral("实验楼三层L型走廊演示区")};
    int map_width_px_{320};
    int map_height_px_{200};
    double resolution_m_{0.05};
    double origin_xm_{0.0};
    double origin_ym_{0.0};
    QList<QJsonObject> pois_;
    QVariantList pois_view_;

    // 用户档案（来自平板 user_sync，落盘到 users/<userId>.json）
    QString current_user_id_;
    QString current_user_name_;
    int current_user_place_count_{0};

    // 步态长期存储：导航会话级统计（SQLite）
    struct GaitSessionAccumulator {
        bool active{false};
        QString userId;
        QString sceneId;
        QString goalName;
        qint64 startedAtMs{0};
        qint64 lastFrameMs{0};
        int stepCount{0};
        int stepLengthCount{0};
        double stepLengthSumM{0.0};
        double stepLengthSqSumM{0.0};
        double distanceM{0.0};
        qint64 firstStepMs{0};
        qint64 lastStepMs{0};
        QMap<QString, qint64> activityMs;
    };
    std::unique_ptr<GaitSessionStore> gait_store_;
    GaitSessionAccumulator gait_session_;
};
}  // namespace pathguard
