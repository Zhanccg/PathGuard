#include "hub/DisplayHubController.h"
#include "network/CaneUdpReceiver.h"
#include "network/AndroidWsHub.h"
#include "storage/GaitSessionStore.h"

#include <QBuffer>
#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTextStream>
#include <QTimer>
#include <QVariantMap>
#include <cmath>
#include <cctype>
#include <numeric>

namespace pathguard {

namespace {

BoardStepModel loadBoardStepModel(const QString& metaPath) {
    QString path = qEnvironmentVariable("PATHGUARD_BOARD_STEP_MODEL");
    if (path.isEmpty()) {
        path = QFileInfo(metaPath).absolutePath() + "/board_step_length.json";
        if (!QFile::exists(path)) return {};
    }
    QFile file(path);
    if (file.open(QIODevice::ReadOnly)) {
        const auto obj = QJsonDocument::fromJson(file.readAll()).object();
        const auto w = obj.value("weights").toArray();
        const double scale = obj.value("personal_scale").toDouble(-1);
        if (obj.value("type").toString() == "hi3861_step_v2" && obj.value("fitted").isBool() && w.size() == 3 &&
            std::abs(w.at(0).toDouble(99)) <= 2 && std::abs(w.at(1).toDouble(99)) <= 2 &&
            std::abs(w.at(2).toDouble(99)) <= 2 && scale >= 0.5 && scale <= 2) {
            qInfo() << "Hi3861 step model" << path << "scale" << scale;
            return {w.at(0).toDouble(), w.at(1).toDouble(), w.at(2).toDouble(), scale,
                    obj.value("fitted").toBool()};
        }
    }
    qWarning() << "Invalid Hi3861 step model, using defaults" << path;
    return {};
}

constexpr int kMaxTtsHistory = 10;
constexpr double kGaitGateThreshold = 0.71;  // 向前走把握判定线

QString ttsSourceLabel(const QString& source) {
    if (source == QLatin1String("pc_tts")) return QStringLiteral("电脑引导");
    if (source == QLatin1String("narrator")) return QStringLiteral("状态播报");
    if (source == QLatin1String("reply")) return QStringLiteral("问答回复");
    if (source == QLatin1String("ui")) return QStringLiteral("界面");
    return source;
}

bool parseYamlMap(const QString& yamlPath,
                  QString& imageName,
                  double& resolution,
                  double& originX,
                  double& originY) {
    QFile f(yamlPath);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) return false;
    QTextStream ts(&f);
    while (!ts.atEnd()) {
        const QString line = ts.readLine().trimmed();
        if (line.startsWith(QStringLiteral("image:"))) {
            imageName = line.mid(6).trimmed();
        } else if (line.startsWith(QStringLiteral("resolution:"))) {
            resolution = line.mid(11).trimmed().toDouble();
        } else if (line.startsWith(QStringLiteral("origin:"))) {
            QString v = line.mid(7).trimmed();
            v.remove('[');
            v.remove(']');
            const auto parts = v.split(',', Qt::SkipEmptyParts);
            if (parts.size() >= 2) {
                originX = parts[0].trimmed().toDouble();
                originY = parts[1].trimmed().toDouble();
            }
        }
    }
    return true;
}

bool loadPgmImage(const QString& path, QImage& out) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return false;
    const QByteArray data = f.readAll();

    int pos = 0;
    auto nextToken = [&](QString& tok) -> bool {
        while (pos < data.size()) {
            const char c = data[pos];
            if (c == '#') {
                while (pos < data.size() && data[pos] != '\n') ++pos;
            } else if (std::isspace(static_cast<unsigned char>(c))) {
                ++pos;
            } else {
                break;
            }
        }
        if (pos >= data.size()) return false;
        const int start = pos;
        while (pos < data.size() &&
               !std::isspace(static_cast<unsigned char>(data[pos])) &&
               data[pos] != '#') {
            ++pos;
        }
        tok = QString::fromLatin1(data.mid(start, pos - start));
        return true;
    };

    QString magic, ws, hs, maxs;
    if (!nextToken(magic) || !nextToken(ws) ||
        !nextToken(hs) || !nextToken(maxs)) {
        return false;
    }
    const int w = ws.toInt();
    const int h = hs.toInt();
    const int maxv = maxs.toInt();
    if (w <= 0 || h <= 0) return false;

    QImage img(w, h, QImage::Format_RGB32);

    auto colorOf = [](int val) -> QColor {
        if (val >= 250) return QColor(245, 245, 245); // free
        if (val <= 50) return QColor(15, 15, 15);     // occupied
        return QColor(140, 140, 140);                 // unknown
    };

    if (magic == QStringLiteral("P2")) {
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                QString tok;
                if (!nextToken(tok)) return false;
                img.setPixelColor(x, y, colorOf(tok.toInt()));
            }
        }
    } else if (magic == QStringLiteral("P5")) {
        // 跳过 maxval 后一个空白
        if (pos < data.size() &&
            std::isspace(static_cast<unsigned char>(data[pos]))) {
            ++pos;
        }
        const int bytesPer = (maxv > 255) ? 2 : 1;
        const int need = w * h * bytesPer;
        if (data.size() - pos < need) return false;
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                int val = 0;
                if (bytesPer == 1) {
                    val = static_cast<unsigned char>(data[pos++]);
                } else {
                    val = (static_cast<unsigned char>(data[pos]) << 8) |
                          static_cast<unsigned char>(data[pos + 1]);
                    pos += 2;
                }
                img.setPixelColor(x, y, colorOf(val));
            }
        }
    } else {
        return false;
    }

    out = img;
    return true;
}

const char* gaitActivityName(GaitActivity a) {
    switch (a) {
        case GaitActivity::Walk: return "walk";
        case GaitActivity::SlowWalk: return "slow_walk";
        case GaitActivity::ShortStep: return "short_step";
        case GaitActivity::Turn: return "turn";
        case GaitActivity::Stop: return "stop";
        case GaitActivity::Shake: return "shake";
        case GaitActivity::StartStop: return "start_stop";
        default: return "unknown";
    }
}

AlgorithmConfig makeHubConfig() {
    AlgorithmConfig cfg;
    cfg.enable_particle_filter = true;
    cfg.enable_zupt_gyro_calibration = true;
    cfg.enable_radar_localization_aid = true;
    cfg.enable_corridor_heading_aid = true;
    cfg.step_source = StepInputSource::LegacyPeakDetector;
    // PC 端无法自动获知雷达到底是杖装/腰装还是独立安装，默认按独立安装处理，
    // 避免因缺少 mount 标记和俯仰补偿角度不匹配导致雷达测距被误判为无效。
    cfg.radar_mount_mode = RadarMountMode::IndependentUnaligned;
    return cfg;
}

}  // namespace

DisplayHubController::DisplayHubController(QObject* parent)
    : QObject(parent),
      cfg_(makeHubConfig()),
      gait_inferencer_(std::make_unique<GaitInferencer>()),
      map_engine_(CreateGridMapEngine()),
      loc_engine_(CreateLocalizationEngine(cfg_)),
      planner_(CreatePathPlanner(cfg_)) {
    QString gaitModelPath = qEnvironmentVariable("PATHGUARD_GAIT_MODEL");
    if (gaitModelPath.isEmpty()) {
#ifdef PATHGUARD_SOURCE_DIR
        gaitModelPath = QStringLiteral(PATHGUARD_SOURCE_DIR) +
            "/01_slam_and_algo/gait_recognition/onnx_demo_bundle/gait_model.onnx";
#endif
    }
    QString gaitMetaPath = qEnvironmentVariable("PATHGUARD_GAIT_META");
    if (gaitMetaPath.isEmpty()) {
#ifdef PATHGUARD_SOURCE_DIR
        gaitMetaPath = QStringLiteral(PATHGUARD_SOURCE_DIR) +
            "/01_slam_and_algo/gait_recognition/onnx_demo_bundle/model_meta.json";
#endif
    }
    board_step_model_ = loadBoardStepModel(gaitMetaPath);
    if (!gaitModelPath.isEmpty() &&
        gait_inferencer_->load(gaitModelPath, gaitMetaPath)) {
        gait_model_active_ = true;
        cfg_.step_source = StepInputSource::DeepLearningGait;
    } else {
        gait_model_active_ = false;
        cfg_.step_source = StepInputSource::LegacyPeakDetector;
    }
    const QString mountEnv = qEnvironmentVariable("PATHGUARD_RADAR_MOUNT_MODE").toLower();
    if (mountEnv == QStringLiteral("independent") ||
        mountEnv == QStringLiteral("independent_unaligned") ||
        mountEnv == QStringLiteral("unaligned")) {
        cfg_.radar_mount_mode = RadarMountMode::IndependentUnaligned;
        radar_mount_override_ = cfg_.radar_mount_mode;
        has_radar_mount_override_ = true;
    } else if (mountEnv == QStringLiteral("waist") ||
               mountEnv == QStringLiteral("waist_horizontal")) {
        cfg_.radar_mount_mode = RadarMountMode::WaistHorizontal;
        radar_mount_override_ = cfg_.radar_mount_mode;
        has_radar_mount_override_ = true;
    } else if (mountEnv == QStringLiteral("cane") ||
               mountEnv == QStringLiteral("cane_pitch_compensated")) {
        cfg_.radar_mount_mode = RadarMountMode::CanePitchCompensated;
        radar_mount_override_ = cfg_.radar_mount_mode;
        has_radar_mount_override_ = true;
    }
    loc_engine_->updateConfig(cfg_);

    // 旧版本把步态库放在 users/ 子目录（与账号档案混放），迁移到数据根目录
    const QString legacyDb = userProfilesDir() + QStringLiteral("/pathguard.db");
    const QString dbPath = userDataDir() + QStringLiteral("/pathguard.db");
    if (!QFile::exists(dbPath) && QFile::exists(legacyDb)) {
        QDir().mkpath(userDataDir());
        QFile::rename(legacyDb, dbPath);
        if (QFile::exists(legacyDb + QStringLiteral("-wal"))) {
            QFile::rename(legacyDb + QStringLiteral("-wal"),
                          dbPath + QStringLiteral("-wal"));
        }
        if (QFile::exists(legacyDb + QStringLiteral("-shm"))) {
            QFile::rename(legacyDb + QStringLiteral("-shm"),
                          dbPath + QStringLiteral("-shm"));
        }
    }
    gait_store_ = std::make_unique<GaitSessionStore>(dbPath);
    if (!gait_store_->isOpen()) {
        qWarning() << "gait store open failed:" << gait_store_->dbPath()
                   << gait_store_->lastError();
    }

    auto* nav_timer = new QTimer(this);
    nav_timer->setInterval(100); // 契约 04 常规 10Hz
    connect(nav_timer, &QTimer::timeout,
            this, &DisplayHubController::onNavStateTimer);
    nav_timer->start();
}

DisplayHubController::~DisplayHubController() {
    if (gait_session_.active) {
        endGaitSession(QStringLiteral("controller_shutdown"));
    }
}

void DisplayHubController::bindNetwork(CaneUdpReceiver* cane,
                                       AndroidWsHub* android) {
    cane_udp_ = cane;
    android_ws_ = android;

    if (cane_udp_) {
        connect(cane_udp_, &CaneUdpReceiver::canePacketReceived,
                this, &DisplayHubController::onCanePacket);
        connect(cane_udp_, &CaneUdpReceiver::onlineChanged,
                this, &DisplayHubController::onCaneOnlineChanged);
    }

    if (android_ws_) {
        connect(android_ws_, &AndroidWsHub::phoneImuReceived,
                this, &DisplayHubController::onPhoneImu);
        connect(android_ws_, &AndroidWsHub::clientCmdReceived,
                this, &DisplayHubController::onAndroidCmd);
        connect(android_ws_, &AndroidWsHub::ttsReportReceived,
                this, &DisplayHubController::onTtsReport);
        connect(android_ws_, &AndroidWsHub::clientUserSyncReceived,
                this, &DisplayHubController::onAndroidUserSync);
        connect(android_ws_, &AndroidWsHub::clientConnectionChanged,
                this, &DisplayHubController::onAndroidOnlineChanged);
    }
}

// ---------------- 契约 04 扩展：用户档案存储 ----------------

/** 数据根目录（可用 PATHGUARD_USER_DIR 覆盖）：存放 pathguard.db，账号档案在其 users/ 子目录 */
QString DisplayHubController::userDataDir() const {
    QString dir = qEnvironmentVariable("PATHGUARD_USER_DIR");
    if (dir.isEmpty()) {
        dir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
        if (dir.isEmpty()) dir = QDir::homePath() + QStringLiteral("/.pathguard");
    }
    return dir;
}

QString DisplayHubController::userProfilesDir() const {
    return userDataDir() + QStringLiteral("/users");
}

QString DisplayHubController::currentUserLabel() const {
    if (current_user_id_.isEmpty()) return QStringLiteral("未登录");
    return current_user_name_.isEmpty() ? current_user_id_ : current_user_name_;
}

/**
 * 平板上行 user_sync：
 *  - save  ：把账号档案（昵称/偏好/常去地点）落盘到 users/<userId>.json，并回发 user_sync_ack；
 *  - pull  ：读取该账号档案，通过 user_profile 回传给平板（换机/重装恢复）；
 *  - delete：注销账号时删除该账号档案及 SQLite 中该用户的步态会话记录。
 */
void DisplayHubController::onAndroidUserSync(const QString& action,
                                             const QJsonObject& payload) {
    const QString uid = payload.value("userId").toString().trimmed();
    static const QRegularExpression idRe(QStringLiteral("^[A-Za-z0-9_-]{1,64}$"));
    if (!idRe.match(uid).hasMatch()) {
        qWarning() << "user_sync: invalid userId" << uid;
        return;
    }
    const QDir dir(userProfilesDir());
    const QString filePath = dir.filePath(uid + QStringLiteral(".json"));

    if (action == QStringLiteral("delete")) {
        if (QFile::exists(filePath)) QFile::remove(filePath);
        // 注销账号时一并清除电脑端为该用户保存的步态历史（SQLite gait_sessions）
        if (gait_store_ && gait_store_->isOpen()) {
            if (!gait_store_->deleteUserSessions(uid)) {
                qWarning() << "user_sync: delete gait sessions failed"
                           << gait_store_->lastError();
            }
        }
        if (current_user_id_ == uid) {
            if (gait_session_.active && gait_session_.userId == uid) {
                endGaitSession(QStringLiteral("user_deleted"));
            }
            current_user_id_.clear();
            current_user_name_.clear();
            current_user_place_count_ = 0;
            emit userChanged();
        }
        emit gaitHistoryChanged();
        if (android_ws_) {
            android_ws_->sendUserSyncAck(uid, true, 0,
                QDateTime::currentMSecsSinceEpoch());
        }
        qInfo() << "user_sync: deleted" << filePath;
        return;
    }

    if (action == QStringLiteral("pull")) {
        QJsonObject resp;
        resp["found"] = false;
        resp["userId"] = uid;
        QFile f(filePath);
        if (f.open(QIODevice::ReadOnly)) {
            const auto doc = QJsonDocument::fromJson(f.readAll());
            if (doc.isObject()) {
                resp = doc.object();
                resp["found"] = true;
            }
            f.close();
        }
        if (android_ws_) android_ws_->sendUserProfile(resp);
        qInfo() << "user_sync: pull" << uid << "found=" << resp.value("found").toBool();
        return;
    }

    if (action != QStringLiteral("save")) return;

    QJsonObject record = payload;
    record.remove(QStringLiteral("type"));
    record.remove(QStringLiteral("action"));
    record["userId"] = uid;
    const qint64 savedAt = QDateTime::currentMSecsSinceEpoch();
    record["serverSavedAt"] = static_cast<double>(savedAt);

    dir.mkpath(QStringLiteral("."));
    QSaveFile saveFile(filePath);
    if (!saveFile.open(QIODevice::WriteOnly)) {
        qWarning() << "user_sync: cannot write" << filePath;
        if (android_ws_) android_ws_->sendUserSyncAck(uid, false, 0, savedAt);
        return;
    }
    saveFile.write(QJsonDocument(record).toJson(QJsonDocument::Indented));
    if (!saveFile.commit()) {
        qWarning() << "user_sync: commit failed" << filePath;
        if (android_ws_) android_ws_->sendUserSyncAck(uid, false, 0, savedAt);
        return;
    }

    const QString nickname = record.value("nickname").toString();
    const QString username = record.value("username").toString();
    const bool switchedUser = gait_session_.active && gait_session_.userId != uid;
    current_user_id_ = uid;
    current_user_name_ = !nickname.isEmpty() ? nickname
                       : (!username.isEmpty() ? username : uid);
    current_user_place_count_ = record.value("places").toArray().size();
    if (switchedUser) {
        endGaitSession(QStringLiteral("user_changed"));
        if (has_goal_ && nav_status_ != QStringLiteral("arrived") &&
            nav_status_ != QStringLiteral("idle")) {
            beginGaitSession(goal_name_);
        }
    }
    emit userChanged();
    emit gaitHistoryChanged();
    if (android_ws_) {
        android_ws_->sendUserSyncAck(uid, true, current_user_place_count_, savedAt);
        sendUserStats(uid);
    }
    qInfo() << "user_sync: saved" << filePath
            << "places=" << current_user_place_count_;
}

void DisplayHubController::sendUserStats(const QString& userId) {
    if (!android_ws_) return;
    const QString uid = resolvedGaitUserId(userId);
    const QVariantMap s = (gait_store_ && gait_store_->isOpen())
        ? gait_store_->summary(uid) : QVariantMap{};

    auto numOrZero = [&s](const QString& key) -> double {
        const QVariant v = s.value(key);
        return (v.isValid() && !v.isNull()) ? v.toDouble() : 0.0;
    };

    QJsonObject gait;
    gait["sessions"] = static_cast<int>(numOrZero(QStringLiteral("sessionCount")));
    gait["totalSteps"] = static_cast<int>(s.value(QStringLiteral("totalSteps")).toLongLong());
    gait["totalDistanceM"] = numOrZero(QStringLiteral("totalDistanceM"));
    gait["totalDurationMs"] = static_cast<double>(
        s.value(QStringLiteral("totalDurationMs")).toLongLong());
    gait["meanStepLenM"] = numOrZero(QStringLiteral("meanStepLengthM"));
    gait["meanCadenceSpm"] = numOrZero(QStringLiteral("meanCadenceSpm"));
    gait["avgSpeedMps"] = numOrZero(QStringLiteral("avgSpeedMps"));
    gait["stepLenCv"] = numOrZero(QStringLiteral("stepLenCv"));
    const QVariant lastAt = s.value(QStringLiteral("lastSessionAtMs"));
    gait["lastSessionAtMs"] = (lastAt.isValid() && !lastAt.isNull())
        ? static_cast<double>(lastAt.toLongLong()) : 0.0;
    android_ws_->sendUserStats(uid, gait);
}

// ---------------- 步态长期存储（导航会话级） ----------------

QString DisplayHubController::resolvedGaitUserId(const QString& explicitUserId) const {
    if (!explicitUserId.trimmed().isEmpty()) return explicitUserId.trimmed();
    return current_user_id_.isEmpty() ? QStringLiteral("__default__") : current_user_id_;
}

void DisplayHubController::beginGaitSession(const QString& goalName) {
    gait_session_ = GaitSessionAccumulator{};
    gait_session_.active = true;
    gait_session_.userId = resolvedGaitUserId();
    gait_session_.sceneId = scene_id_;
    gait_session_.goalName = goalName;
    gait_session_.startedAtMs = QDateTime::currentMSecsSinceEpoch();
    gait_session_.lastFrameMs = gait_session_.startedAtMs;
}

void DisplayHubController::endGaitSession(const QString& reason) {
    if (!gait_session_.active) return;
    const qint64 endedAt = QDateTime::currentMSecsSinceEpoch();

    if (gait_session_.stepCount > 0 && gait_store_ && gait_store_->isOpen()) {
        GaitSessionRecord rec;
        rec.userId = gait_session_.userId;
        rec.sceneId = gait_session_.sceneId;
        rec.goalName = gait_session_.goalName;
        rec.startedAtMs = gait_session_.startedAtMs;
        rec.endedAtMs = endedAt;
        rec.durationMs = std::max<qint64>(0, endedAt - gait_session_.startedAtMs);
        rec.stepCount = gait_session_.stepCount;
        rec.distanceM = gait_session_.distanceM;
        rec.hasStepLength = gait_session_.stepLengthCount > 0;
        if (rec.hasStepLength) {
            const double n = static_cast<double>(gait_session_.stepLengthCount);
            rec.stepLengthMeanM = gait_session_.stepLengthSumM / n;
            const double variance = std::max(
                0.0, gait_session_.stepLengthSqSumM / n -
                     rec.stepLengthMeanM * rec.stepLengthMeanM);
            rec.stepLengthStdM = std::sqrt(variance);
        }
        if (gait_session_.stepCount >= 2 &&
            gait_session_.lastStepMs > gait_session_.firstStepMs) {
            const double spanMin =
                (gait_session_.lastStepMs - gait_session_.firstStepMs) / 60000.0;
            if (spanMin > 1e-6) {
                rec.cadenceSpm = (gait_session_.stepCount - 1) / spanMin;
                rec.hasCadence = true;
            }
        }
        QJsonObject activity;
        for (auto it = gait_session_.activityMs.cbegin();
             it != gait_session_.activityMs.cend(); ++it) {
            activity[it.key()] = static_cast<double>(it.value());
        }
        rec.activityMs = activity;
        rec.endReason = reason;

        qint64 id = -1;
        if (gait_store_->insertSession(rec, &id)) {
            qInfo() << "gait session saved:" << rec.userId
                    << "id=" << id << "steps=" << rec.stepCount
                    << "meanStepLen=" << rec.stepLengthMeanM
                    << "cadence=" << rec.cadenceSpm
                    << "reason=" << reason;
            emit gaitHistoryChanged();
            sendUserStats(rec.userId);
        } else {
            qWarning() << "gait session save failed:" << gait_store_->lastError();
        }
    }
    gait_session_ = GaitSessionAccumulator{};
}

void DisplayHubController::accumulateGaitActivity(qint64 nowMs) {
    if (!gait_session_.active) return;
    const qint64 dt = nowMs - gait_session_.lastFrameMs;
    gait_session_.lastFrameMs = nowMs;
    if (dt <= 0 || dt > 1000) return;
    const QString key = QString::fromLatin1(gaitActivityName(current_activity_));
    gait_session_.activityMs[key] += dt;
}

void DisplayHubController::recordGaitStep(double stepLenM, qint64 stepMs) {
    if (!gait_session_.active) return;
    ++gait_session_.stepCount;
    if (gait_session_.stepCount == 1) gait_session_.firstStepMs = stepMs;
    gait_session_.lastStepMs = stepMs;
    if (std::isfinite(stepLenM) && stepLenM >= 0.05 && stepLenM <= 2.0) {
        ++gait_session_.stepLengthCount;
        gait_session_.stepLengthSumM += stepLenM;
        gait_session_.stepLengthSqSumM += stepLenM * stepLenM;
        gait_session_.distanceM += stepLenM;
    }
}

QVariantList DisplayHubController::recentGaitSessions(int limit) const {
    return userGaitSessions(resolvedGaitUserId(), limit);
}

QVariantList DisplayHubController::userGaitSessions(const QString& userId, int limit) const {
    if (!gait_store_ || !gait_store_->isOpen()) return {};
    return gait_store_->recentSessions(resolvedGaitUserId(userId), limit);
}

QVariantMap DisplayHubController::currentGaitSummary() const {
    return userGaitSummary(resolvedGaitUserId());
}

QVariantMap DisplayHubController::userGaitSummary(const QString& userId) const {
    if (!gait_store_ || !gait_store_->isOpen()) return {};
    return gait_store_->summary(resolvedGaitUserId(userId));
}

QString DisplayHubController::gaitDatabasePath() const {
    return gait_store_ ? gait_store_->dbPath() : QString();
}

double DisplayHubController::canePacketRateHz() const {
    return cane_udp_ ? cane_udp_->packetRateHz() : 0.0;
}

double DisplayHubController::caneThroughputKBps() const {
    return cane_udp_ ? cane_udp_->throughputKBps() : 0.0;
}

double DisplayHubController::caneLossRate() const {
    return cane_udp_ ? cane_udp_->lossRate() : 0.0;
}

QString DisplayHubController::pointCloudPath() const {
    QString p = qEnvironmentVariable("PATHGUARD_POINTCLOUD");
    if (!p.isEmpty() && QFileInfo::exists(p)) return p;
#ifdef PATHGUARD_SOURCE_DIR
    p = QStringLiteral(PATHGUARD_SOURCE_DIR) +
        "/01_slam_and_algo/slam_rtabmap/room_cloud.ply";
    if (QFileInfo::exists(p)) return p;
#endif
    p = QStringLiteral("/home/pegasus/map/pointcloud/room_cloud.ply");
    if (QFileInfo::exists(p)) return p;
    return {};
}

QString DisplayHubController::currentActivity() const {
    return QString::fromLatin1(gaitActivityName(current_activity_));
}

double DisplayHubController::gaitGateThreshold() const {
    return kGaitGateThreshold;
}

QString DisplayHubController::radarValidityText() const {
    switch (radar_validity_) {
        case RadarValidity::ValidClear: return QStringLiteral("有效(畅通)");
        case RadarValidity::ValidObstacle: return QStringLiteral("有效(障碍)");
        case RadarValidity::InvalidPitchOutOfRange: return QStringLiteral("俯仰超限");
        case RadarValidity::InvalidTimeoutOrNoData: return QStringLiteral("无数据/超量程");
        default: return QStringLiteral("未知");
    }
}

// ---------------- 契约 01：场景加载 ----------------

void DisplayHubController::resetSceneState() {
    endGaitSession(QStringLiteral("scene_reset"));
    map_engine_->clearTemporalObstacles();
    temp_obstacle_records_.clear();
    temp_obstacles_.clear();
    activeWaypoints_.clear();
    planned_path_.clear();
    has_goal_ = false;
    goal_x_m_ = 0.0;
    goal_y_m_ = 0.0;
    goal_name_.clear();
    nav_status_ = QStringLiteral("idle");
    alert_level_ = 0;
    last_dist_bucket_ = 0;
    latest_voice_text_.clear();
    tts_history_.clear();
    emit ttsHistoryChanged();
    tts_speak_now_ = false;
    gait_model_prob_ = 0.0;
    gait_gz_deg_s_ = 0.0;
    gait_clean_accel_g_ = -1.0;
    radar_dist_m_ = 9.99;
    radar_azimuth_deg_ = 0.0;
    radar_validity_ = RadarValidity::InvalidTimeoutOrNoData;
    nav_paused_ = false;
    current_activity_ = GaitActivity::Unknown;
    step_detected_ = false;
    map_clamped_ = false;
    filtered_accel_g_ = 0.0;
    imu_accel_g_ = 0.0;
}

bool DisplayHubController::loadScene(const QString& poiJsonPath) {
    resetSceneState();

    if (poiJsonPath.isEmpty()) {
        scene_id_ = QStringLiteral("corridor_demo");
        scene_name_ = QStringLiteral("实验楼三层L型走廊演示区");
        map_width_px_ = 320;
        map_height_px_ = 200;
        resolution_m_ = 0.05;
        origin_xm_ = 0.0;
        origin_ym_ = 0.0;
        pois_.clear();
        pois_view_.clear();

        default_start_x_m_ = 0.0;
        default_start_y_m_ = 0.0;
        default_start_yaw_rad_ = 0.0;

        map_image_ = QImage(map_width_px_, map_height_px_, QImage::Format_RGB32);
        map_image_.fill(QColor(18, 28, 48));
        QPainter p(&map_image_);
        p.setPen(QPen(QColor(80, 120, 180), 1));
        for (int x = 0; x <= map_image_.width(); x += 16)
            p.drawLine(x, 0, x, map_image_.height());
        for (int y = 0; y <= map_image_.height(); y += 16)
            p.drawLine(0, y, map_image_.width(), y);

        applyCalibration(0.0, 0.0, 0.0);
        emit mapChanged();
        emit poseChanged();
        emit radarChanged();
        emit navChanged();
        emit statusChanged();
        sendSceneMetaToAndroid();
        return true;
    }

    QFile jf(poiJsonPath);
    if (!jf.open(QIODevice::ReadOnly)) {
        qWarning() << "loadScene: cannot open" << poiJsonPath;
        return false;
    }
    const auto doc = QJsonDocument::fromJson(jf.readAll());
    if (!doc.isObject()) return false;
    const auto root = doc.object();

    scene_id_ = root.value("scene_id").toString(QStringLiteral("corridor_demo"));
    scene_name_ = root.value("scene_name").toString(QStringLiteral("未命名场景"));
    const QString mapYaml = root.value("map_yaml").toString();

    // 默认起点
    const auto ds = root.value("default_start").toObject();
    default_start_x_m_ = ds.value("x_m").toDouble(0.0);
    default_start_y_m_ = ds.value("y_m").toDouble(0.0);
    default_start_yaw_rad_ =
        ds.value("init_yaw_deg").toDouble(0.0) *
        3.14159265358979323846 / 180.0;

    // POI：契约 01 用 x_m/y_m，契约 04 转 xM/yM
    pois_.clear();
    pois_view_.clear();
    const auto poisArr = root.value("pois").toArray();
    for (const auto& v : poisArr) {
        const auto o = v.toObject();
        QJsonObject p;
        p["id"] = o.value("id").toString();
        p["name"] = o.value("name").toString();
        p["xM"] = o.value("x_m").toDouble();
        p["yM"] = o.value("y_m").toDouble();
        pois_.append(p);

        QVariantMap vm;
        vm["id"] = p.value("id").toVariant();
        vm["name"] = p.value("name").toVariant();
        vm["xM"] = p.value("xM").toVariant();
        vm["yM"] = p.value("yM").toVariant();
        pois_view_.append(vm);
    }

    const QFileInfo fi(poiJsonPath);
    const QDir dir = fi.dir();
    const QString yamlPath =
        dir.filePath(mapYaml.isEmpty() ? scene_id_ + ".yaml" : mapYaml);

    const bool mapLoaded =
        map_engine_->loadFromYaml(yamlPath.toStdString(), cfg_);
    if (!mapLoaded) {
        qWarning() << "loadScene: algorithm map load failed" << yamlPath;
    }

    QString imageName;
    double res = 0.05, ox = 0.0, oy = 0.0;
    if (parseYamlMap(yamlPath, imageName, res, ox, oy)) {
        resolution_m_ = res;
        origin_xm_ = ox;
        origin_ym_ = oy;
    } else {
        qWarning() << "loadScene: yaml parse failed" << yamlPath;
        resolution_m_ = 0.05;
        origin_xm_ = origin_ym_ = 0.0;
    }

    if (mapLoaded) {
        const MapMetaInfo meta = map_engine_->metaInfo();
        if (meta.width_px > 0 && meta.height_px > 0) {
            map_width_px_ = meta.width_px;
            map_height_px_ = meta.height_px;
        }
        if (meta.resolution_m > 0.0) resolution_m_ = meta.resolution_m;
        origin_xm_ = meta.origin_x_m;
        origin_ym_ = meta.origin_y_m;
    }

    const QString pgmPath =
        dir.filePath(imageName.isEmpty() ? scene_id_ + ".pgm" : imageName);
    QImage img;
    if (loadPgmImage(pgmPath, img)) {
        map_image_ = img;
    } else {
        qWarning() << "loadScene: pgm load failed" << pgmPath;
        map_image_ = QImage(320, 200, QImage::Format_RGB32);
        map_image_.fill(QColor(18, 28, 48));
    }
    if (map_width_px_ <= 0 || map_height_px_ <= 0) {
        map_width_px_ = map_image_.width();
        map_height_px_ = map_image_.height();
    }

    applyCalibration(default_start_x_m_, default_start_y_m_,
                     default_start_yaw_rad_);

    emit mapChanged();
    emit poseChanged();
    emit radarChanged();
    emit navChanged();
    emit statusChanged();
    sendSceneMetaToAndroid();
    return true;
}

void DisplayHubController::sendSceneMetaToAndroid() {
    if (!android_ws_) return;

    QString mapPngBase64;
    if (!map_image_.isNull()) {
        QByteArray bytes;
        QBuffer buf(&bytes);
        buf.open(QIODevice::WriteOnly);
        map_image_.save(&buf, "PNG");
        mapPngBase64 = QString::fromLatin1(bytes.toBase64());
    }

    android_ws_->sendSceneMeta(
        scene_id_, scene_name_,
        map_width_px_, map_height_px_,
        resolution_m_, origin_xm_, origin_ym_,
        mapPngBase64,
        pois_);
}

void DisplayHubController::applyCalibration(double xM, double yM,
                                            double yawRad) {
    // 同步重置成员 1 PDR 内部状态，使其以场景起点/校准点为基准
    if (gait_inferencer_) gait_inferencer_->reset();
    board_tracker_.reset();
    last_step_length_m_ = 0.0;
    recent_step_lengths_m_.clear();
    spoken_waypoint_.reset();
    gait_model_prob_ = 0.0;
    gait_clean_accel_g_ = -1.0;
    loc_engine_->resetAndCalibrate(xM, yM, yawRad, last_imu_yaw_deg_);
    pose_ = loc_engine_->currentPose();
    step_count_ = static_cast<int>(pose_.step_count);
    filtered_accel_g_ = 0.0;
    radar_validity_ = RadarValidity::InvalidTimeoutOrNoData;
    nav_paused_ = false;
    current_activity_ = GaitActivity::Unknown;
    step_detected_ = false;
    map_clamped_ = false;
}

void DisplayHubController::setBoardGaitActive(bool active) {
    if (active == board_gait_active_) return;
    board_gait_active_ = active;
    board_tracker_.reset();
    gait_inferencer_->reset();
    last_step_length_m_ = 0.0;
    recent_step_lengths_m_.clear();
    // Both model paths deliver confirmed events through updateWithGait.
    cfg_.step_source = (active || gait_model_active_) ? StepInputSource::DeepLearningGait
                                                      : StepInputSource::LegacyPeakDetector;
    loc_engine_->updateConfig(cfg_);
    emit statusChanged();
}

// ---------------- 契约 03：4 步传感器流水线 ----------------

void DisplayHubController::processSensor(const ImuSample& imu,
                                         const RadarSample& radar,
                                         bool allowReplan,
                                         const BoardGaitPacket& board) {
    const uint64_t nowMs =
        static_cast<uint64_t>(QDateTime::currentMSecsSinceEpoch());

    // Step 1: 衰减清理过期临时障碍物
    map_engine_->decayTemporalObstacles(nowMs);

    // Step 2: 融合定位 + 雷达转临时障碍判别
    LocalizationOutput loc;
    double stepLenForStats = 0.0;
    if (board_gait_active_ || gait_model_active_) {
        GaitModelOutput gaitOut;
        if (board_gait_active_) {
            gaitOut = board_tracker_.update(static_cast<uint32_t>(imu.timestamp_ms), board,
                                            board_step_model_);
        } else {
            gait_inferencer_->processFrame(imu, gaitOut);
        }
        loc = loc_engine_->updateWithGait(imu, radar, gaitOut, *map_engine_);
        if (loc.step_detected) {
            last_step_length_m_ = gaitOut.estimated_step_length_m;
            stepLenForStats = last_step_length_m_;
            if (last_step_length_m_ >= 0.20 && last_step_length_m_ <= 0.95) {
                recent_step_lengths_m_.push_back(last_step_length_m_);
                if (recent_step_lengths_m_.size() > 5) recent_step_lengths_m_.pop_front();
            }
        }
        gait_model_prob_ = gaitOut.stream_valid ? gaitOut.step_prob : 0.0;
    } else {
        loc = loc_engine_->update(imu, radar, *map_engine_);
        if (loc.step_detected) {
            const double d = std::hypot(loc.pose.x_m - pose_.x_m,
                                        loc.pose.y_m - pose_.y_m);
            if (d >= 0.05 && d <= 2.0) stepLenForStats = d;
        }
        gait_model_prob_ = 0.0;
    }
    gait_gz_deg_s_ = imu.gz_deg_s;
    gait_clean_accel_g_ = board.clean_a;
    pose_ = loc.pose;
    filtered_accel_g_ = loc.filtered_accel_mag_g;
    imu_accel_g_ = std::sqrt(imu.ax_g * imu.ax_g +
                             imu.ay_g * imu.ay_g +
                             imu.az_g * imu.az_g);
    step_count_ = static_cast<int>(pose_.step_count);
    radar_validity_ = loc.radar_validity;
    nav_paused_ = loc.nav_paused;
    if (nav_paused_) recent_step_lengths_m_.clear();
    current_activity_ = loc.current_activity;
    step_detected_ = loc.step_detected;
    map_clamped_ = pose_.map_clamped;

    if (gait_session_.active) {
        const qint64 wallMs = static_cast<qint64>(nowMs);
        accumulateGaitActivity(wallMs);
        if (loc.step_detected) recordGaitStep(stepLenForStats, wallMs);
    }

    // 雷达距离与可选方位
    radar_dist_m_ = (radar.dist_cm >= 900) ? 9.99 : (radar.dist_cm / 100.0);
    radar_azimuth_deg_ = radar.azimuth_deg;

    emit poseChanged();
    emit gaitTraceChanged();
    emit radarChanged();

    // Step 3: 雷达检出动态障碍物 -> 写入临时障碍物
    if (loc.detected_dynamic_obstacle.has_value()) {
        const auto& ob = *loc.detected_dynamic_obstacle;
        map_engine_->upsertTemporalObstacle(ob.x_m, ob.y_m, nowMs);
        addTempObstacle(ob.x_m, ob.y_m, nowMs);
    }
    rebuildTempObstacleList();

    double guideDist = loc.radar_horiz_dist_m;
    if (guideDist <= 0.0 || guideDist > 9.0) guideDist = radar_dist_m_;

    const bool radarValid =
        (loc.radar_validity == RadarValidity::ValidClear ||
         loc.radar_validity == RadarValidity::ValidObstacle);
    if (!radarValid) {
        spoken_waypoint_.reset();
        if (!has_radar_mount_override_ &&
            loc.radar_validity == RadarValidity::InvalidPitchOutOfRange &&
            cfg_.radar_mount_mode != RadarMountMode::IndependentUnaligned) {
            radar_mount_override_ = RadarMountMode::IndependentUnaligned;
            has_radar_mount_override_ = true;
            cfg_.radar_mount_mode = radar_mount_override_;
            loc_engine_->updateConfig(cfg_);
        }
        // 严禁将雷达失效误当成前方畅通：保留当前报警等级，不做距离降级
        emit navChanged();
        return;
    }

    // 传感器断流/重启重预热期间暂停前进语音与重规划，
    // 但雷达测距告警仍需更新，避免雷达面板不显示已检测到的障碍点。
    if (loc.nav_paused) {
        spoken_waypoint_.reset();
        const bool changed = updateAlertFromDistance(radar_dist_m_, QString());
        if (changed) publishNavState(true);
        emit navChanged();
        return;
    }

    // Step 4: 检查是否挡住路线 -> 重规划；否则算引导
    if (has_goal_ && allowReplan && nav_status_ != QStringLiteral("arrived")) {
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        const bool needReplan =
            planner_->shouldReplan(pose_, activeWaypoints_, *map_engine_);

        if (needReplan && (now - last_replan_ms_ > 250)) {
            last_replan_ms_ = now;
            auto replanRes = planner_->plan(
                pose_, Point2M{goal_x_m_, goal_y_m_},
                *map_engine_, true);
            activeWaypoints_ = replanRes.pruned_waypoints;
            rebuildPlannedPath();
            nav_status_ = replanRes.success ? QStringLiteral("replanning")
                                            : QStringLiteral("blocked");

            const QString tts = replanRes.success
                ? QString::fromStdString(replanRes.initial_guidance.tts_text)
                : QStringLiteral("前方受阻，请停步等待重新规划");
            updateAlertFromDistance(radar_dist_m_, tts);
            if (!latest_voice_text_.isEmpty()) {
                setTtsEvent(latest_voice_text_,
                            (alert_level_ >= 2) ? QStringLiteral("urgent")
                                                : QStringLiteral("normal"),
                            true);
            }
            emit navChanged();
            publishNavState(true);
        } else {
            if (nav_status_ != QStringLiteral("arrived") &&
                nav_status_ != QStringLiteral("blocked")) {
                nav_status_ = QStringLiteral("navigating");
            }
            const auto guidance = planner_->computeGuidance(
                pose_, activeWaypoints_, std::min(guideDist, radar_dist_m_));
            const bool canGuide = radar_dist_m_ > 2.0 && guideDist > 2.0 &&
                                  guidance.next_waypoint_index &&
                                  std::abs(guidance.next_heading_error_rad) < DegToRad(165.0);
            const QString tts = canGuide ? QString() : QString::fromStdString(guidance.tts_text);
            const bool changed =
                updateAlertFromDistance(radar_dist_m_, tts);
            if (canGuide && nav_status_ == QStringLiteral("navigating")) {
                speakStepGuidance(guidance);
            } else {
                spoken_waypoint_.reset();
            }
            if (changed) {
                publishNavState(true);
            }
        }
    } else {
        const bool changed =
            updateAlertFromDistance(radar_dist_m_, QString());
        if (changed) {
            publishNavState(true);
        }
    }
}

bool DisplayHubController::updateAlertFromDistance(double distM,
                                                   const QString& plannerText) {
    int newLevel = 0;
    QString fallback;
    QString priority = QStringLiteral("normal");

    if (distM <= 0.5) {
        newLevel = 3;
        priority = QStringLiteral("urgent");
        fallback = QStringLiteral("前方 0.5 米内紧急障碍，请立即停步");
    } else if (distM < 1.2) {
        newLevel = 2;
        priority = QStringLiteral("urgent");
        fallback = QStringLiteral("前方有障碍物，请停步等待绕行指引");
    } else if (distM < 2.0) {
        newLevel = 1;
        fallback = QStringLiteral("前方有障碍物，请注意");
    }

    const int newDistBucket = (distM <= 0.5) ? 3
                             : (distM < 1.2) ? 2
                             : (distM < 2.0) ? 1 : 0;
    const bool bucketChanged = (newDistBucket != last_dist_bucket_);
    last_dist_bucket_ = newDistBucket;

    const QString newText = (newLevel == 3 || plannerText.isEmpty()) ? fallback : plannerText;

    const bool levelChanged = (newLevel != alert_level_);
    const bool textChanged =
        !newText.isEmpty() && (newText != latest_voice_text_);

    alert_level_ = newLevel;

    if (textChanged) {
        setTtsEvent(newText, priority, true);
    }

    if (levelChanged || textChanged) {
        emit navChanged();
    }
    return levelChanged || bucketChanged || textChanged;
}

void DisplayHubController::speakStepGuidance(const GuidanceOutput& guidance) {
    const size_t waypoint = *guidance.next_waypoint_index;
    const bool haveStepLength = !recent_step_lengths_m_.empty();
    if (spoken_waypoint_ == waypoint && (spoken_with_steps_ || !haveStepLength)) return;

    const Point2M here{pose_.x_m, pose_.y_m};
    if (!map_engine_->isSegmentCollisionFree(here, activeWaypoints_[waypoint], true)) return;

    QString text;
    if (std::abs(guidance.next_heading_error_rad) > DegToRad(35.0)) {
        text = guidance.next_heading_error_rad > 0
            ? QStringLiteral("请左转后，向前走") : QStringLiteral("请右转后，向前走");
    } else {
        text = QStringLiteral("请向前走");
    }
    if (haveStepLength) {
        const double mean = std::accumulate(recent_step_lengths_m_.begin(),
                                            recent_step_lengths_m_.end(), 0.0)
                          / recent_step_lengths_m_.size();
        const int steps = std::max(1, static_cast<int>(std::lround(guidance.next_waypoint_dist_m / mean)));
        text += QStringLiteral("大约 %1 步").arg(steps);
    } else {
        text += QStringLiteral("大约 %1 米").arg(guidance.next_waypoint_dist_m, 0, 'f', 1);
    }
    spoken_waypoint_ = waypoint;
    spoken_with_steps_ = haveStepLength;
    setTtsEvent(text, QStringLiteral("normal"), true);
    emit navChanged();
    publishNavState(true);
}

void DisplayHubController::setTtsEvent(const QString& text,
                                       const QString& priority,
                                       bool speakNow) {
    ++tts_event_id_;
    latest_voice_text_ = text;
    tts_priority_ = priority;
    tts_speak_now_ = speakNow;
}

void DisplayHubController::onTtsReport(const QString& text,
                                       const QString& source,
                                       const QString& priority) {
    const QString trimmed = text.trimmed();
    if (trimmed.isEmpty()) return;

    const QDateTime now = QDateTime::currentDateTime();
    QVariantMap entry;
    entry["text"] = trimmed;
    entry["source"] = source;
    entry["sourceLabel"] = ttsSourceLabel(source);
    entry["priority"] = priority;
    entry["ts"] = now.toMSecsSinceEpoch();
    entry["time"] = now.toString(QStringLiteral("HH:mm:ss"));

    tts_history_.prepend(entry);
    while (tts_history_.size() > kMaxTtsHistory) tts_history_.removeLast();
    emit ttsHistoryChanged();
}

// ---------------- 导航 ----------------

void DisplayHubController::startNavTo(double xM, double yM,
                                      const QString& goalName) {
    if (gait_session_.active) {
        endGaitSession(QStringLiteral("new_goal"));
    }
    goal_x_m_ = xM;
    goal_y_m_ = yM;
    goal_name_ = goalName;
    has_goal_ = true;
    nav_status_ = QStringLiteral("navigating");

    auto res = planner_->plan(
        pose_, Point2M{xM, yM}, *map_engine_, false);
    if (!res.success) {
        has_goal_ = false;
        activeWaypoints_.clear();
        rebuildPlannedPath();
        nav_status_ = QStringLiteral("blocked");
        setTtsEvent(QStringLiteral("无法规划到目标点，请重新选择"),
                    QStringLiteral("urgent"), true);
        emit navChanged();
        publishNavState(true);
        return;
    }
    beginGaitSession(goalName);
    activeWaypoints_ = res.pruned_waypoints;
    rebuildPlannedPath();

    const QString tts =
        QString::fromStdString(res.initial_guidance.tts_text);
    if (!tts.isEmpty()) {
        setTtsEvent(tts, QStringLiteral("normal"), true);
    }

    emit navChanged();
    publishNavState(true);
}

void DisplayHubController::pauseNav() {
    endGaitSession(QStringLiteral("cancelled"));
    has_goal_ = false;
    goal_name_.clear();
    activeWaypoints_.clear();
    rebuildPlannedPath();
    nav_status_ = QStringLiteral("idle");
    setTtsEvent(QStringLiteral("导航已取消"),
                QStringLiteral("normal"), true);
    emit navChanged();
    publishNavState(true);
}

void DisplayHubController::triggerEmergency() {
    alert_level_ = 3;
    nav_status_ = QStringLiteral("blocked");
    setTtsEvent(QStringLiteral("已触发紧急呼救"),
                QStringLiteral("urgent"), true);
    emit navChanged();
    publishNavState(true);
}

void DisplayHubController::injectMockObstacle(double xM, double yM) {
    const uint64_t nowMs =
        static_cast<uint64_t>(QDateTime::currentMSecsSinceEpoch());
    map_engine_->upsertTemporalObstacle(xM, yM, nowMs);
    addTempObstacle(xM, yM, nowMs, true);
    rebuildTempObstacleList();

    if (has_goal_) {
        auto res = planner_->plan(
            pose_, Point2M{goal_x_m_, goal_y_m_},
            *map_engine_, true);
        activeWaypoints_ = res.pruned_waypoints;
        rebuildPlannedPath();
        nav_status_ = res.success ? QStringLiteral("replanning") : QStringLiteral("blocked");
        const QString tts =
            res.success ? QString::fromStdString(res.initial_guidance.tts_text)
                        : QStringLiteral("前方受阻，请停步等待重新规划");
        if (!tts.isEmpty()) {
            setTtsEvent(tts, QStringLiteral("urgent"), true);
        }
    }

    emit navChanged();
    publishNavState(true);
}

void DisplayHubController::injectObstacleAhead() {
    const double dist = 1.20;
    const double x = pose_.x_m + dist * std::cos(pose_.walk_yaw_rad);
    const double y = pose_.y_m + dist * std::sin(pose_.walk_yaw_rad);
    injectMockObstacle(x, y);
}

void DisplayHubController::calibrateOrigin() {
    applyCalibration(default_start_x_m_, default_start_y_m_,
                     default_start_yaw_rad_);
    emit poseChanged();
    emit radarChanged();
    setTtsEvent(QStringLiteral("已校准当前位置与朝向"),
                QStringLiteral("normal"), true);
    emit navChanged();
    publishNavState(true);
}

// ---------------- 临时障碍与路径 QML 列表 ----------------

void DisplayHubController::addTempObstacle(double x, double y,
                                           uint64_t nowMs, bool confirmed) {
    for (auto& rec : temp_obstacle_records_) {
        const double dx = rec.x - x;
        const double dy = rec.y - y;
        if (dx * dx + dy * dy < 0.20) {
            rec.x = 0.7 * rec.x + 0.3 * x;
            rec.y = 0.7 * rec.y + 0.3 * y;
            rec.ts = static_cast<qint64>(nowMs);
            rec.hits = confirmed ? 3 : rec.hits + 1;
            return;
        }
    }
    temp_obstacle_records_.append(
        {x, y, static_cast<qint64>(nowMs), confirmed ? 3 : 1});
}

void DisplayHubController::rebuildTempObstacleList() {
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    QList<TempObstacleRecord> alive;
    for (const auto& rec : temp_obstacle_records_) {
        if (now - rec.ts <= 2000) alive.append(rec);
    }
    temp_obstacle_records_ = alive;

    temp_obstacles_.clear();
    for (const auto& rec : temp_obstacle_records_) {
        if (rec.hits < 3) continue;
        QVariantMap m;
        m["x"] = rec.x;
        m["y"] = rec.y;
        temp_obstacles_.append(m);
    }
}

void DisplayHubController::rebuildPlannedPath() {
    spoken_waypoint_.reset();
    planned_path_.clear();
    for (const auto& p : activeWaypoints_) {
        QVariantMap m;
        m["x"] = p.x_m;
        m["y"] = p.y_m;
        planned_path_.append(m);
    }
}

QJsonArray DisplayHubController::pathPointsJson() const {
    QJsonArray arr;
    for (const auto& p : activeWaypoints_) {
        QJsonArray pt;
        pt.append(p.x_m);
        pt.append(p.y_m);
        arr.append(pt);
    }
    return arr;
}

QJsonArray DisplayHubController::tempObstaclesJson() const {
    QJsonArray arr;
    for (const auto& v : temp_obstacles_) {
        const auto m = v.toMap();
        QJsonArray pt;
        pt.append(m.value("x").toDouble());
        pt.append(m.value("y").toDouble());
        arr.append(pt);
    }
    return arr;
}

double DisplayHubController::calcRemainDistM() const {
    if (!has_goal_) return 0.0;
    if (!activeWaypoints_.empty()) {
        return planner_->computeGuidance(pose_, activeWaypoints_, 999.0).remain_dist_m;
    }
    const double dx = goal_x_m_ - pose_.x_m;
    const double dy = goal_y_m_ - pose_.y_m;
    return std::sqrt(dx * dx + dy * dy);
}

QString DisplayHubController::calcVibrationMode() const {
    if (alert_level_ >= 3) return QStringLiteral("stop_danger");
    if (alert_level_ == 2) {
        if (latest_voice_text_.contains(QStringLiteral("左")))
            return QStringLiteral("avoid_left");
        if (latest_voice_text_.contains(QStringLiteral("右")))
            return QStringLiteral("avoid_right");
        return QStringLiteral("stop_danger");
    }
    if (alert_level_ == 1) return QStringLiteral("pulse_notice");
    return QStringLiteral("none");
}

// ---------------- 契约 04 nav_state ----------------

void DisplayHubController::publishNavState(bool immediate) {
    (void)immediate;

    if (!android_ws_ || !android_ws_->hasClients()) {
        tts_speak_now_ = false;
        return;
    }

    const double remain = calcRemainDistM();
    if (has_goal_ && !activeWaypoints_.empty() && !nav_paused_ && alert_level_ == 0 && remain < 0.35 &&
        nav_status_ != QStringLiteral("arrived")) {
        nav_status_ = QStringLiteral("arrived");
        endGaitSession(QStringLiteral("arrived"));
        setTtsEvent(QStringLiteral("已到达目的地"),
                    QStringLiteral("normal"), true);
        emit navChanged();
    }

    QJsonObject poseObj;
    poseObj["xM"] = pose_.x_m;
    poseObj["yM"] = pose_.y_m;
    poseObj["yawDeg"] = yawDeg();
    poseObj["stepCount"] = step_count_;

    QJsonObject obsObj;
    obsObj["frontDistM"] = (radar_dist_m_ >= 9.0) ? 999.0 : radar_dist_m_;
    obsObj["alertLevel"] = alert_level_;

    QJsonObject ttsObj;
    ttsObj["eventId"] = tts_event_id_;
    ttsObj["speakNow"] = tts_speak_now_;
    ttsObj["priority"] = tts_priority_;
    ttsObj["text"] = latest_voice_text_;

    QJsonObject navObj;
    navObj["status"] = nav_status_;
    navObj["goalName"] = goal_name_;
    navObj["remainDistM"] = remain;
    navObj["pathPoints"] = pathPointsJson();
    navObj["tempObstacles"] = tempObstaclesJson();
    navObj["tts"] = ttsObj;
    navObj["vibrationMode"] = calcVibrationMode();

    QJsonObject root;
    root["timestampMs"] =
        static_cast<double>(QDateTime::currentMSecsSinceEpoch());
    root["pose"] = poseObj;
    root["obstacle"] = obsObj;
    root["navigation"] = navObj;

    android_ws_->sendNavState(root);
    tts_speak_now_ = false;
}

void DisplayHubController::onNavStateTimer() {
    publishNavState(false);
}

// ---------------- Android 上行 ----------------

void DisplayHubController::onAndroidCmd(const QString& action,
                                        const QJsonObject& payload) {
    if (action == QStringLiteral("set_destination")) {
        const double x = payload.value("targetXM").toDouble(0.0);
        const double y = payload.value("targetYM").toDouble(0.0);
        QString name = payload.value("poiName").toString();
        if (name.isEmpty()) name = payload.value("poiId").toString();
        startNavTo(x, y, name);
    } else if (action == QStringLiteral("calibrate_origin")) {
        // 命名规范：payload 可为空对象，此时恢复到场景默认起点；字段仅接受小驼峰
        double x = default_start_x_m_;
        double y = default_start_y_m_;
        double yawDeg = RadToDeg(default_start_yaw_rad_);
        if (payload.contains("xM")) x = payload.value("xM").toDouble(x);
        if (payload.contains("yM")) y = payload.value("yM").toDouble(y);
        if (payload.contains("yawDeg"))
            yawDeg = payload.value("yawDeg").toDouble(yawDeg);

        applyCalibration(
            x, y, yawDeg * 3.14159265358979323846 / 180.0);
        emit poseChanged();
        emit radarChanged();
        setTtsEvent(QStringLiteral("已校准当前位置与朝向"),
                    QStringLiteral("normal"), true);
        emit navChanged();
        publishNavState(true);
    } else if (action == QStringLiteral("cancel_navigation")) {
        pauseNav();
    }
}

void DisplayHubController::syncImuSourceConfig(const ImuSample& imu) {
    QString mode = QStringLiteral("cane");
    RadarMountMode mount = RadarMountMode::IndependentUnaligned;
    switch (imu.source) {
        case ImuSource::WaistExternalImu:
            mode = QStringLiteral("waist");
            mount = RadarMountMode::WaistHorizontal;
            break;
        case ImuSource::AndroidPhoneImu:
            mode = QStringLiteral("phone");
            mount = RadarMountMode::IndependentUnaligned;
            break;
        case ImuSource::CaneExternalImu:
        default:
            mode = QStringLiteral("cane");
            mount = RadarMountMode::IndependentUnaligned;
            break;
    }
    bool changed = false;
    if (imu_source_mode_ != mode) {
        imu_source_mode_ = mode;
        recent_step_lengths_m_.clear();
        spoken_waypoint_.reset();
        changed = true;
    }
    if (has_radar_mount_override_) {
        mount = radar_mount_override_;
    }
    if (cfg_.radar_mount_mode != mount) {
        cfg_.radar_mount_mode = mount;
        loc_engine_->updateConfig(cfg_);
        changed = true;
    }
    if (changed) emit statusChanged();
}

void DisplayHubController::onPhoneImu(const ImuSample& imu) {
    last_phone_imu_ = imu;
    has_phone_imu_ = true;
    last_imu_yaw_deg_ = imu.yaw_deg;

    if (!android_online_) {
        android_online_ = true;
        emit statusChanged();
    }

    if (!cane_online_ || imu_source_mode_ == QStringLiteral("phone")) {
        syncImuSourceConfig(imu);
        // 手机 IMU 单独到达且手杖离线时，用最近雷达帧更新定位（不频繁重规划）
        if (!cane_online_) {
            processSensor(imu, last_radar_, false);
        }
    }
}

// ---------------- 手杖 UDP ----------------

void DisplayHubController::onCanePacket(bool hasImu,
                                        const ImuSample& imu,
                                        const RadarSample& radar,
                                        const BoardGaitPacket& gait) {
    if (!cane_online_) {
        cane_online_ = true;
        emit statusChanged();
    }

    last_radar_ = radar;

    ImuSample use_imu = imu;
    if (hasImu) {
        use_imu = imu;
        syncImuSourceConfig(use_imu);
    } else if (has_phone_imu_) {
        use_imu = last_phone_imu_;
        use_imu.source = ImuSource::AndroidPhoneImu;
        syncImuSourceConfig(use_imu);
    } else {
        syncImuSourceConfig(use_imu);
    }

    if (hasImu || has_phone_imu_) {
        last_imu_yaw_deg_ = use_imu.yaw_deg;
    }

    // Lock to one counter per stream. A malformed packet must not start a second counter.
    const bool phoneFallback = !hasImu && has_phone_imu_;
    setBoardGaitActive(!phoneFallback && (gait.present || board_gait_active_));
    if (!hasImu) board_tracker_.reset();
    processSensor(use_imu, radar, true, gait);
    emit caneTelemetryChanged();
}

// ---------------- 在线状态 ----------------

void DisplayHubController::onCaneOnlineChanged(bool online) {
    if (cane_online_ == online) return;
    cane_online_ = online;
    if (!online) setBoardGaitActive(false);

    if (!cane_online_ && android_online_ && has_phone_imu_) {
        imu_source_mode_ = QStringLiteral("phone");
    } else if (cane_online_) {
        imu_source_mode_ = QStringLiteral("cane");
    }
    emit statusChanged();
    emit caneTelemetryChanged();
}

void DisplayHubController::onAndroidOnlineChanged(bool online) {
    if (android_online_ != online) {
        android_online_ = online;
        emit statusChanged();
    }
    // 命名规范：客户端连上后立即补发一次 scene_meta
    if (online) {
        spoken_waypoint_.reset();
        sendSceneMetaToAndroid();
    }
}

}  // namespace pathguard
