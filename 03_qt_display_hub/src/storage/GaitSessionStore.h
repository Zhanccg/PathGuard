#pragma once

#include <QSqlDatabase>
#include <QString>
#include <QVariantList>
#include <QVariantMap>
#include <QJsonObject>

namespace pathguard {

struct GaitSessionRecord {
    QString userId;
    QString sceneId;
    QString goalName;
    qint64 startedAtMs{0};
    qint64 endedAtMs{0};
    qint64 durationMs{0};
    int stepCount{0};
    bool hasStepLength{false};
    double stepLengthMeanM{0.0};
    double stepLengthStdM{0.0};
    bool hasCadence{false};
    double cadenceSpm{0.0};
    double distanceM{0.0};
    QJsonObject activityMs;
    QString endReason;
};

class GaitSessionStore {
public:
    explicit GaitSessionStore(const QString& dbPath);
    ~GaitSessionStore();

    bool isOpen() const { return db_.isOpen(); }
    QString dbPath() const { return dbPath_; }
    QString lastError() const { return lastError_; }

    bool insertSession(const GaitSessionRecord& rec, qint64* outId = nullptr);
    QVariantList recentSessions(const QString& userId, int limit) const;
    QVariantMap summary(const QString& userId) const;
    /** 注销账号时删除该用户全部步态会话记录 */
    bool deleteUserSessions(const QString& userId);

private:
    bool ensureSchema();

    QString dbPath_;
    QString connectionName_;
    QSqlDatabase db_;
    mutable QString lastError_;
};

}  // namespace pathguard
