#ifndef MESSAGESTORE_H
#define MESSAGESTORE_H

#include <QObject>
#include <QString>
#include <QList>
#include <QMap>
#include <QMetaType>

// 一条本地持久化消息
struct StoredMessage
{
    QString text;      // 文本内容 / 文件名 / 系统提示
    QString kind = QStringLiteral("text"); // text | image | file | system
    QString fromName;  // 发送者昵称（群聊显示用）
    qint64 ts = 0;
    bool self = false;
    bool failed = false;
    QString extra;     // 图片/文件的本地路径
    QString token;     // 传输任务的 token（文件消息）
    qint64 fileSize = 0; // 文件大小
    QString mid;       // 可靠投递的消息唯一 id
    int state = 0;     // 0=无状态 1=发送中 2=已送达 3=失败
};

Q_DECLARE_METATYPE(StoredMessage)

class QSqlDatabase;

class MessageStore : public QObject
{
public:
    explicit MessageStore(QObject *parent = nullptr);
    ~MessageStore();

    bool open(const QString &dbPath);
    void close();
    bool isOpen() const;

    void addMessage(const QString &session, const StoredMessage &msg);
    QList<StoredMessage> loadSession(const QString &session, int limit = 300);
    void clearSession(const QString &session);
    void updateState(const QString &mid, int state);

private:
    QString m_connection;
    bool m_open = false;
};

#endif // MESSAGESTORE_H
