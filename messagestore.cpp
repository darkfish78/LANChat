#include "messagestore.h"

#include <QSqlDatabase>
#include <QSqlQuery>
#include <QSqlError>
#include <QVariant>
#include <QStringList>
#include <QDebug>

MessageStore::MessageStore(QObject *parent)
    : QObject(parent),
      m_connection(QStringLiteral("lanchat-messages"))
{
}

MessageStore::~MessageStore()
{
    close();
}

bool MessageStore::open(const QString &dbPath)
{
    if (m_open) {
        return true;
    }
    QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), m_connection);
    db.setDatabaseName(dbPath);
    if (!db.open()) {
        qDebug() << "LANChat: 消息数据库打开失败" << db.lastError().text();
        return false;
    }
    QSqlQuery q(db);
    bool ok = q.exec(QStringLiteral(
        "CREATE TABLE IF NOT EXISTS messages ("
        "id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "session TEXT NOT NULL,"
        "kind TEXT NOT NULL,"
        "text TEXT,"
        "from_name TEXT,"
        "ts INTEGER,"
        "self INTEGER,"
        "failed INTEGER,"
        "extra TEXT,"
        "token TEXT,"
        "file_size INTEGER,"
        "mid TEXT,"
        "state INTEGER DEFAULT 0"
        ")"));
    if (!ok) {
        qDebug() << "LANChat: 建表失败" << q.lastError().text();
    }
    // 兼容已有数据库：缺列则补上，避免旧记录丢失
    QStringList columns;
    QSqlQuery info(db);
    if (info.exec(QStringLiteral("PRAGMA table_info(messages)"))) {
        while (info.next()) {
            columns.append(info.value(1).toString());
        }
    }
    if (!columns.contains(QStringLiteral("mid"))) {
        q.exec(QStringLiteral("ALTER TABLE messages ADD COLUMN mid TEXT"));
    }
    if (!columns.contains(QStringLiteral("state"))) {
        q.exec(QStringLiteral("ALTER TABLE messages ADD COLUMN state INTEGER DEFAULT 0"));
    }
    q.exec(QStringLiteral("CREATE INDEX IF NOT EXISTS idx_msg_session ON messages(session, id)"));
    m_open = true;
    return true;
}

void MessageStore::close()
{
    if (m_open) {
        QSqlDatabase::removeDatabase(m_connection);
        m_open = false;
    }
}

bool MessageStore::isOpen() const
{
    return m_open;
}

void MessageStore::addMessage(const QString &session, const StoredMessage &msg)
{
    if (!m_open) {
        return;
    }
    QSqlDatabase db = QSqlDatabase::database(m_connection);
    QSqlQuery q(db);
    q.prepare(QStringLiteral(
        "INSERT INTO messages (session, kind, text, from_name, ts, self, failed, "
        "extra, token, file_size, mid, state) "
        "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)"));
    q.addBindValue(session);
    q.addBindValue(msg.kind);
    q.addBindValue(msg.text);
    q.addBindValue(msg.fromName);
    q.addBindValue(msg.ts);
    q.addBindValue(msg.self ? 1 : 0);
    q.addBindValue(msg.failed ? 1 : 0);
    q.addBindValue(msg.extra);
    q.addBindValue(msg.token);
    q.addBindValue(msg.fileSize);
    q.addBindValue(msg.mid);
    q.addBindValue(msg.state);
    if (!q.exec()) {
        qDebug() << "LANChat: 消息入库失败" << q.lastError().text();
    }
}

QList<StoredMessage> MessageStore::loadSession(const QString &session, int limit)
{
    QList<StoredMessage> result;
    if (!m_open) {
        return result;
    }
    QSqlDatabase db = QSqlDatabase::database(m_connection);
    QSqlQuery q(db);
    q.prepare(QStringLiteral(
        "SELECT kind, text, from_name, ts, self, failed, extra, token, file_size, mid, state FROM messages "
        "WHERE session = ? ORDER BY id DESC LIMIT ?"));
    q.addBindValue(session);
    q.addBindValue(limit);
    if (!q.exec()) {
        qDebug() << "LANChat: 读取历史失败" << q.lastError().text();
        return result;
    }
    while (q.next()) {
        StoredMessage msg;
        msg.kind = q.value(0).toString();
        msg.text = q.value(1).toString();
        msg.fromName = q.value(2).toString();
        msg.ts = q.value(3).toLongLong();
        msg.self = q.value(4).toBool();
        msg.failed = q.value(5).toBool();
        msg.extra = q.value(6).toString();
        msg.token = q.value(7).toString();
        msg.fileSize = q.value(8).toLongLong();
        msg.mid = q.value(9).toString();
        msg.state = q.value(10).toInt();
        result.prepend(msg);
    }
    return result;
}

void MessageStore::clearSession(const QString &session)
{
    if (!m_open) {
        return;
    }
    QSqlDatabase db = QSqlDatabase::database(m_connection);
    QSqlQuery q(db);
    q.prepare(QStringLiteral("DELETE FROM messages WHERE session = ?"));
    q.addBindValue(session);
    q.exec();
}

void MessageStore::updateState(const QString &mid, int state)
{
    if (!m_open || mid.isEmpty()) {
        return;
    }
    QSqlDatabase db = QSqlDatabase::database(m_connection);
    QSqlQuery q(db);
    q.prepare(QStringLiteral("UPDATE messages SET state = ?, failed = ? WHERE mid = ?"));
    q.addBindValue(state);
    q.addBindValue(state == 3 ? 1 : 0);
    q.addBindValue(mid);
    if (!q.exec()) {
        qDebug() << "LANChat: 更新消息状态失败" << q.lastError().text();
    }
}
