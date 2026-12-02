#ifndef LANPEER_H
#define LANPEER_H

#include <QObject>
#include <QUdpSocket>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QHostAddress>
#include <QJsonObject>
#include <QNetworkInterface>
#include <QUuid>
#include <QFile>
#include <QMap>
#include <QSet>
#include <QByteArray>

// 启动时自动识别的本机网段
struct NetworkSegment
{
    QString ifaceName;          // 网卡可读名称（如"以太网"）
    QHostAddress ip;            // 本机在该网段的 IPv4 地址
    QHostAddress netmask;       // 子网掩码
    QHostAddress broadcast;     // 定向广播地址

    bool isValid() const { return !ip.isNull(); }
    QString cidr() const
    {
        if (netmask.isNull()) {
            return ip.toString();
        }
        int bits = 0;
        quint32 mask = netmask.toIPv4Address();
        while (mask) { bits += (mask & 1u); mask >>= 1; }
        return QStringLiteral("%1/%2").arg(ip.toString()).arg(bits);
    }
};

// 同网段 peers 信息
struct LanPeerInfo
{
    QString uuid;
    QString name;
    QString ip;
    quint16 port = 45454;
    QString color;
    QString signature;      // 个性签名
    int presence = 0;       // 0=在线 1=忙碌 2=离开
    qint64 lastSeen = 0;
    QString fp;             // 对方上报的房间指纹
    bool sameRoom = true;   // 房间口令一致，false 表示对方在另一个房间

    bool isValid() const { return !uuid.isEmpty(); }
    static QString presenceText(int p)
    {
        return p == 1 ? QStringLiteral("忙碌")
             : p == 2 ? QStringLiteral("离开") : QStringLiteral("在线");
    }
};

// 文件传输任务（发送方向每个 socket 独立一份，支持并发）
struct SendState
{
    QString token;
    QFile *file = nullptr;
    qint64 total = 0;
    qint64 written = 0;
    QByteArray nonce;   // CTR 流加密 nonce
};

// 待确认的文本消息（UDP 可靠投递）
struct PendingMessage
{
    QJsonObject envelope;
    QHostAddress addr;
    quint16 port = 45454;
    bool group = false;
    int attempts = 0;   // 已重传次数
    qint64 lastSent = 0;
};

// 局域网发现与通信：UDP 组播 + 广播双通道，TCP 点对点文件
class LanPeer : public QObject
{
    Q_OBJECT

public:
    explicit LanPeer(QObject *parent = nullptr);
    ~LanPeer();

    void start(const QString &nickname);
    void stop();

    QString selfUuid() const { return m_uuid; }
    QString nickname() const { return m_nickname; }
    void setNickname(const QString &name);

    // 个人资料：签名 / 在线状态 / 头像底色，修改后立即广播
    QString signature() const { return m_signature; }
    int presence() const { return m_presence; }
    QString selfColor() const { return m_selfColor; }
    void setSignature(const QString &text);
    void setPresence(int presence);
    void setSelfColor(const QString &color);
    void setProfile(const QString &nickname, const QString &signature,
                    int presence, const QString &color);

    // 房间口令：空串表示不加密；密钥与指纹只在内存中保存
    void setRoomPassword(const QString &password);
    QString roomPassword() const { return m_password; }
    QString roomFingerprint() const { return m_fp; }
    bool encrypted() const { return !m_key.isEmpty(); }

    QList<LanPeerInfo> peers() const;
    LanPeerInfo peerByUuid(const QString &uuid) const;
    int onlineCount() const;
    bool multicastAvailable() const { return m_multicastOk; }
    QString localAddress() const { return m_localIp.toString(); }
    QList<NetworkSegment> networkSegments() const { return m_segments; }
    QString receiveDir() const;

signals:
    void peersChanged(const QList<LanPeerInfo> &peers);
    void messageReceived(const QString &fromUuid, const QString &fromName,
                         const QString &text, bool group, qint64 ts);
    void imageReceived(const QString &fromUuid, const QString &fromName,
                       const QString &path, bool group, qint64 ts);
    void statusChanged(const QString &status, bool warning);
    void fileOffered(const QString &fromUuid, const QString &fromName,
                     const QString &fileName, qint64 size, const QString &token,
                     const QString &kind);
    void fileProgress(const QString &token, qint64 done, qint64 total);
    void fileReceived(const QString &token, const QString &path);
    void fileRejected(const QString &token, const QString &reason);
    void fileSent(const QString &token, const QString &path, const QString &kind);
    void messageDelivered(const QString &mid);
    void messageFailed(const QString &mid);
    void messageResent(const QString &mid);
    void roomPasswordChanged(const QString &password, bool encrypted);

public slots:
    // 返回消息唯一 id（mid），用于界面追踪送达状态
    QString sendMessage(const QString &toUuid, const QString &text);
    bool resendMessage(const QString &mid);
    // 程序重启后用原 mid 重发历史消息（重传队列不持久化）
    bool resendText(const QString &mid, const QString &toUuid, const QString &text);
    void sendImage(const QString &toUuid, const QString &path);
    void sendFile(const QString &toUuid, const QString &path);
    void acceptFile(const QString &token);
    void rejectFile(const QString &token);

private slots:
    void onUdpReadyRead();
    void onHeartbeat();
    void onCleanup();
    void onTcpNewConnection();
    void onSenderReadyRead();
    void onSenderBytesWritten(qint64 bytes);
    void onSenderDisconnected();
    void onReceiverReadyRead();
    void onReceiverDisconnected();
    void onRetryTimer();
    void onScanTimer();

private:
    void sendHello(bool replyAck = false);
    void sendBye();
    void sendEnvelope(const QJsonObject &envelope, const QHostAddress &addr, quint16 port);
    void sendToAll(const QJsonObject &envelope);
    QJsonObject wrapEnvelope(const QJsonObject &full) const;
    QJsonObject unwrapEnvelope(const QJsonObject &wire);
    void handleEnvelope(const QJsonObject &obj, const QHostAddress &sender);

    QHostAddress localIPv4() const;
    QHostAddress subnetBroadcast() const;
    void detectSegments();
    void scanNetwork();
    QString colorFor(const QString &uuid) const;
    QJsonObject baseEnvelope(const QString &kind) const;
    QString nextMid();
    QString queueMessage(const QString &toUuid, const QString &text,
                         const QString &mid, bool notifyResent);
    void sendPending(const QString &mid, PendingMessage &pending);
    void writeChunk(QTcpSocket *socket);
    bool transferFile(const QString &toUuid, const QString &path, const QString &kind);

    QUdpSocket *m_udp;
    QTcpServer *m_tcp;
    QTimer *m_heartbeatTimer;
    QTimer *m_cleanupTimer;
    QTimer *m_retryTimer;
    QTimer *m_scanTimer;

    QString m_uuid;
    QString m_nickname;
    QString m_signature;
    int m_presence = 0;         // 0=在线 1=忙碌 2=离开
    QString m_selfColor;        // 自定义头像底色；空串表示按 uuid 自动生成
    QString m_password;
    QByteArray m_key;
    QString m_fp;
    QHostAddress m_localIp;
    QHostAddress m_multicastAddr;
    QList<QNetworkInterface> m_ifaces;
    QList<NetworkSegment> m_segments;   // 启动时识别的本机网段
    QList<QHostAddress> m_scanTargets;  // 主动扫描目标队列
    int m_scanned = 0;                  // 已扫描数量（状态栏进度）
    bool m_multicastOk;

    QMap<QString, LanPeerInfo> m_peers;
    QSet<QString> m_seenSeq;      // 收到的 msg / msgack 去重（按 mid）
    int m_seq;                    // envelope 序号
    int m_msgSeq;                 // 文本消息序号，用于生成 mid

    // 可靠投递：mid -> 待确认 / 已失败的消息
    QMap<QString, PendingMessage> m_pendingMsgs;
    QMap<QString, PendingMessage> m_failedMsgs;

    // 文件发送：token -> 路径 / kind；每个 socket 独立进度
    QMap<QString, QString> m_outgoingFiles;
    QMap<QString, QString> m_outgoingKinds;
    QMap<QTcpSocket *, QByteArray> m_pendingTokens;
    QMap<QTcpSocket *, SendState> m_senders;

    // 文件接收：token -> 接收状态
    struct RecvState {
        QString token;
        QString fileName;
        QString fromIp;
        QString fromUuid;
        QString fromName;
        QString kind = QStringLiteral("file");
        bool group = false;
        qint64 ts = 0;
        qint64 total = 0;
        qint64 received = 0;
        QFile *file = nullptr;
        QByteArray buffer;
        QByteArray nonce;   // CTR 流加密 nonce
    };
    QMap<QString, RecvState> m_incomingFiles;
    QMap<QTcpSocket *, QString> m_receiverTokens;
};

#endif // LANPEER_H
