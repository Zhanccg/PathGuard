#include "storage/GaitSessionStore.h"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QSqlError>
#include <QSqlQuery>
#include <QVariant>
#include <algorithm>

namespace pathguard {

namespace {

QVariant nullDouble() {
    return QVariant(QMetaType(QMetaType::Double));
}

}  // namespace

GaitSessionStore::GaitSessionStore(const QString& dbPath)
    : dbPath_(dbPath) {
    const QFileInfo fi(dbPath_);
    QDir().mkpath(fi.absolutePath());

    connectionName_ = QStringLiteral("pathguard_gait_%1")
        .arg(reinterpret_cast<quintptr>(this), 0, 16);
    db_ = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connectionName_);
    db_.setDatabaseName(dbPath_);
    if (!db_.open()) {
        lastError_ = db_.lastError().text();
        return;
    }
    if (!ensureSchema()) {
        db_.close();
    }
}

GaitSessionStore::~GaitSessionStore() {
    if (db_.isOpen()) db_.close();
    db_ = QSqlDatabase();
    if (!connectionName_.isEmpty()) {
        QSqlDatabase::removeDatabase(connectionName_);
    }
}

bool GaitSessionStore::ensureSchema() {
    QSqlQuery q(db_);
    if (!q.exec(QStringLiteral("PRAGMA journal_mode=WAL"))) {
        lastError_ = q.lastError().text();
    }
    const QStringList statements = {
        QStringLiteral(
            "CREATE TABLE IF NOT EXISTS gait_sessions ("
            "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
            "  user_id TEXT NOT NULL,"
            "  scene_id TEXT,"
            "  goal_name TEXT,"
            "  started_at INTEGER NOT NULL,"
            "  ended_at INTEGER NOT NULL,"
            "  duration_ms INTEGER NOT NULL,"
            "  step_count INTEGER NOT NULL,"
            "  step_length_mean_m REAL,"
            "  step_length_std_m REAL,"
            "  cadence_spm REAL,"
            "  distance_m REAL,"
            "  activity_ms TEXT,"
            "  end_reason TEXT,"
            "  created_at INTEGER NOT NULL"
            ")"),
        QStringLiteral(
            "CREATE INDEX IF NOT EXISTS idx_gait_sessions_user_started "
            "ON gait_sessions(user_id, started_at DESC)")
    };
    for (const auto& sql : statements) {
        if (!q.exec(sql)) {
            lastError_ = q.lastError().text();
            return false;
        }
    }
    return true;
}

bool GaitSessionStore::insertSession(const GaitSessionRecord& rec, qint64* outId) {
    if (!db_.isOpen()) {
        lastError_ = QStringLiteral("database is not open");
        return false;
    }
    QSqlQuery q(db_);
    q.prepare(QStringLiteral(
        "INSERT INTO gait_sessions ("
        " user_id, scene_id, goal_name, started_at, ended_at, duration_ms,"
        " step_count, step_length_mean_m, step_length_std_m, cadence_spm,"
        " distance_m, activity_ms, end_reason, created_at"
        ") VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?,?)"));
    q.addBindValue(rec.userId);
    q.addBindValue(rec.sceneId);
    q.addBindValue(rec.goalName);
    q.addBindValue(rec.startedAtMs);
    q.addBindValue(rec.endedAtMs);
    q.addBindValue(rec.durationMs);
    q.addBindValue(rec.stepCount);
    q.addBindValue(rec.hasStepLength ? QVariant(rec.stepLengthMeanM) : nullDouble());
    q.addBindValue(rec.hasStepLength ? QVariant(rec.stepLengthStdM) : nullDouble());
    q.addBindValue(rec.hasCadence ? QVariant(rec.cadenceSpm) : nullDouble());
    q.addBindValue(rec.distanceM);
    q.addBindValue(QString::fromUtf8(
        QJsonDocument(rec.activityMs).toJson(QJsonDocument::Compact)));
    q.addBindValue(rec.endReason);
    q.addBindValue(QDateTime::currentMSecsSinceEpoch());
    if (!q.exec()) {
        lastError_ = q.lastError().text();
        return false;
    }
    if (outId) *outId = q.lastInsertId().toLongLong();
    return true;
}

QVariantList GaitSessionStore::recentSessions(const QString& userId, int limit) const {
    QVariantList result;
    if (!db_.isOpen()) return result;
    const int safeLimit = std::clamp(limit, 1, 500);
    QSqlQuery q(db_);
    q.prepare(QStringLiteral(
        "SELECT id, user_id, scene_id, goal_name, started_at, ended_at, duration_ms,"
        " step_count, step_length_mean_m, step_length_std_m, cadence_spm,"
        " distance_m, activity_ms, end_reason"
        " FROM gait_sessions WHERE user_id = ?"
        " ORDER BY started_at DESC, id DESC LIMIT ?"));
    q.addBindValue(userId);
    q.addBindValue(safeLimit);
    if (!q.exec()) {
        lastError_ = q.lastError().text();
        return result;
    }
    while (q.next()) {
        QVariantMap row;
        row[QStringLiteral("id")] = q.value(0).toLongLong();
        row[QStringLiteral("userId")] = q.value(1).toString();
        row[QStringLiteral("sceneId")] = q.value(2).toString();
        row[QStringLiteral("goalName")] = q.value(3).toString();
        row[QStringLiteral("startedAtMs")] = q.value(4).toLongLong();
        row[QStringLiteral("endedAtMs")] = q.value(5).toLongLong();
        row[QStringLiteral("durationMs")] = q.value(6).toLongLong();
        row[QStringLiteral("stepCount")] = q.value(7).toInt();
        row[QStringLiteral("stepLengthMeanM")] = q.isNull(8) ? QVariant() : q.value(8);
        row[QStringLiteral("stepLengthStdM")] = q.isNull(9) ? QVariant() : q.value(9);
        row[QStringLiteral("cadenceSpm")] = q.isNull(10) ? QVariant() : q.value(10);
        row[QStringLiteral("distanceM")] = q.value(11).toDouble();
        const auto doc = QJsonDocument::fromJson(q.value(12).toString().toUtf8());
        row[QStringLiteral("activityMs")] = doc.isObject() ? doc.object().toVariantMap()
                                                           : QVariantMap{};
        row[QStringLiteral("endReason")] = q.value(13).toString();
        result.append(row);
    }
    return result;
}

bool GaitSessionStore::deleteUserSessions(const QString& userId) {
    if (!db_.isOpen()) {
        lastError_ = QStringLiteral("database is not open");
        return false;
    }
    QSqlQuery q(db_);
    q.prepare(QStringLiteral("DELETE FROM gait_sessions WHERE user_id = ?"));
    q.addBindValue(userId);
    if (!q.exec()) {
        lastError_ = q.lastError().text();
        return false;
    }
    return true;
}

QVariantMap GaitSessionStore::summary(const QString& userId) const {
    QVariantMap out;
    if (!db_.isOpen()) return out;
    QSqlQuery q(db_);
    q.prepare(QStringLiteral(
        "SELECT COUNT(*), COALESCE(SUM(step_count), 0),"
        " COALESCE(SUM(distance_m), 0),"
        " CASE WHEN SUM(CASE WHEN step_length_mean_m IS NOT NULL THEN step_count ELSE 0 END) > 0"
        "      THEN SUM(step_length_mean_m * step_count) /"
        "           SUM(CASE WHEN step_length_mean_m IS NOT NULL THEN step_count ELSE 0 END)"
        "      ELSE NULL END,"
        " AVG(cadence_spm), MAX(started_at),"
        " COALESCE(SUM(duration_ms), 0),"
        " AVG(CASE WHEN step_length_mean_m IS NOT NULL AND step_length_std_m IS NOT NULL"
        "               AND step_length_mean_m > 0"
        "          THEN step_length_std_m / step_length_mean_m END)"
        " FROM gait_sessions WHERE user_id = ?"));
    q.addBindValue(userId);
    if (!q.exec() || !q.next()) {
        lastError_ = (q.lastError().isValid()) ? q.lastError().text() : lastError_;
        return out;
    }
    out[QStringLiteral("userId")] = userId;
    out[QStringLiteral("sessionCount")] = q.value(0).toInt();
    out[QStringLiteral("totalSteps")] = q.value(1).toLongLong();
    out[QStringLiteral("totalDistanceM")] = q.value(2).toDouble();
    out[QStringLiteral("meanStepLengthM")] = q.isNull(3) ? QVariant() : q.value(3);
    out[QStringLiteral("meanCadenceSpm")] = q.isNull(4) ? QVariant() : q.value(4);
    out[QStringLiteral("lastSessionAtMs")] = q.isNull(5) ? QVariant() : q.value(5);
    const qint64 totalDurationMs = q.value(6).toLongLong();
    const double totalDistanceM = out.value(QStringLiteral("totalDistanceM")).toDouble();
    out[QStringLiteral("totalDurationMs")] = totalDurationMs;
    out[QStringLiteral("avgSpeedMps")] =
        totalDurationMs > 0 ? totalDistanceM / (totalDurationMs / 1000.0) : 0.0;
    out[QStringLiteral("stepLenCv")] = q.isNull(7) ? 0.0 : q.value(7).toDouble();
    return out;
}

}  // namespace pathguard
