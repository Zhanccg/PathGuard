#pragma once
/**
 * @file AndroidWsHub.h
 * @brief WebSocket :9001 服务端，严格实现《接口契约四》
 */
#include <QObject>
#include <QList>
#include <QJsonObject>
#include <QWebSocket>
#include <QWebSocketServer>
#include "pathguard/core_types.h"

namespace pathguard {
class AndroidWsHub : public QObject {
    Q_OBJECT
public:
    explicit AndroidWsHub(uint16_t port = 9001, QObject* parent = nullptr);
    ~AndroidWsHub() override;

    void broadcastJson(const QString& jsonText);
    bool hasClients() const { return !clients_.isEmpty(); }
    bool isRunning() const { return server_.isListening(); }

public slots:
    // PC -> Android：契约 04 scene_meta
    void sendSceneMeta(const QString& sceneId,
                       const QString& sceneName,
                       int widthPx, int heightPx,
                       double resolutionM,
                       double originXM, double originYM,
                       const QString& mapPngBase64,
                       const QList<QJsonObject>& pois);

    // PC -> Android：契约 04 nav_state
    void sendNavState(const QJsonObject& navStateObj);

    // PC -> Android：用户档案恢复响应（契约 04 扩展 user_profile）
    void sendUserProfile(const QJsonObject& profileObj);

    // PC -> Android：用户档案保存确认（契约 04 扩展 user_sync_ack）
    void sendUserSyncAck(const QString& userId, bool ok, int places,
                         qint64 serverSavedAt);

    // PC -> Android：用户步态统计摘要（契约 04 扩展 user_stats）
    void sendUserStats(const QString& userId, const QJsonObject& gaitObj);

signals:
    // Android -> PC：契约 04 cmd / phone_imu
    void clientCmdReceived(const QString& action, const QJsonObject& payload);
    void phoneImuReceived(const pathguard::ImuSample& phoneImu);
    void ttsReportReceived(const QString& text, const QString& source,
                           const QString& priority);
    // Android -> PC：契约 04 扩展 user_sync（用户档案 save / pull / delete）
    void clientUserSyncReceived(const QString& action, const QJsonObject& payload);
    void clientConnectionChanged(bool connected);

private:
    void broadcastObject(const QJsonObject& obj);

    QWebSocketServer server_;
    QList<QWebSocket*> clients_;
};
}  // namespace pathguard