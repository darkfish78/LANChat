#include "lanpeer.h"
#include "crypto.h"

#ifdef Q_OS_WIN
#include <winsock2.h>
#endif

#include <QJsonDocument>
#include <QJsonValue>
#include <QDateTime>
#include <QDir>
#include <QDebug>
#include <QFileInfo>

static const quint16 LAN_PORT = 45454;
static const quint16 FILE_PORT = 45455;
static const int HEARTBEAT_MS = 3000;
static const int PEER_TIMEOUT_MS = 9000;
static const qint64 CHUNK_SIZE = 64 * 1024;

LanPeer::LanPeer(QObject *parent)
    : QObject(parent),
      m_udp(new QUdpSocket(this)),
      m_tcp(new QTcpServer(this)),
      m_heartbeatTimer(new QTimer(this)),
      m_cleanupTimer(new QTimer(this)),
      m_retryTimer(new QTimer(this)),
      m_scanTimer(new QTimer(this)),
      m_uuid(QUuid::createUuid().toString().mid(1, 36)),
      m_nickname(QString::fromLocal8Bit(qgetenv("USERNAME")) + QStringLiteral("-")
                 + QUuid::createUuid().toString().mid(1, 4)),
      m_fp(Crypto::roomFingerprint(QString())),
      m_multicastAddr(QHostAddress(QStringLiteral("239.255.43.21"))),
      m_multicastOk(false),
      m_seq(0),
      m_msgSeq(0)
{
    if (m_nickname.isEmpty()) {
        m_nickname = QStringLiteral("网内用户");
    }
}

LanPeer::~LanPeer()
{
    stop();
}

void LanPeer::start(const QString &nickname)
{
    if (!nickname.trimmed().isEmpty()) {
        m_nickname = nickname.trimmed();
    }

    // 自动识别所有活动网段（多网卡时覆盖全部），同时确定主出口 IP
    detectSegments();
    m_localIp = localIPv4();

    // 必须绑定 AnyIPv4：双栈 Any 下 joinMulticastGroup(IPv4) 会被 Qt 拒绝
    if (!m_udp->bind(QHostAddress::AnyIPv4, LAN_PORT,
                     QUdpSocket::ShareAddress | QUdpSocket::ReuseAddressHint)) {
        emit statusChanged(QStringLiteral("端口 45454 被占用，无法启动发现"), true);
        return;
    }
#ifdef Q_OS_WIN
    // 显式启用广播发送权限，否则 sendto(255.255.255.255) 可能被系统拒绝
    BOOL broadcast = TRUE;
    ::setsockopt(m_udp->socketDescriptor(), SOL_SOCKET, SO_BROADCAST,
                 reinterpret_cast<const char *>(&broadcast), sizeof(broadcast));
#endif
    connect(m_udp, &QUdpSocket::readyRead, this, &LanPeer::onUdpReadyRead);

    // 在所有活动网卡上加入组播；失败时仍可使用广播
    m_ifaces.clear();
    QList<QNetworkInterface> all = QNetworkInterface::allInterfaces();
    for (const QNetworkInterface &iface : all) {
        if (!(iface.flags() & QNetworkInterface::IsUp) ||
            !(iface.flags() & QNetworkInterface::IsRunning) ||
            (iface.flags() & QNetworkInterface::IsLoopBack)) {
            continue;
        }
        m_ifaces.append(iface);
        if (m_udp->joinMulticastGroup(m_multicastAddr, iface)) {
            m_multicastOk = true;
        }
    }

    m_tcp->listen(QHostAddress::AnyIPv4, FILE_PORT);
    connect(m_tcp, &QTcpServer::newConnection, this, &LanPeer::onTcpNewConnection);

    connect(m_heartbeatTimer, &QTimer::timeout, this, &LanPeer::onHeartbeat);
    connect(m_cleanupTimer, &QTimer::timeout, this, &LanPeer::onCleanup);
    connect(m_retryTimer, &QTimer::timeout, this, &LanPeer::onRetryTimer);
    connect(m_scanTimer, &QTimer::timeout, this, &LanPeer::onScanTimer);
    m_heartbeatTimer->start(HEARTBEAT_MS);
    m_cleanupTimer->start(HEARTBEAT_MS);
    m_retryTimer->start(400);

    onHeartbeat();
    const QString netInfo = QStringLiteral("已识别 %1 个网段（%2）")
                                .arg(m_segments.size())
                                .arg(m_segments.isEmpty()
                                     ? QStringLiteral("未发现有效网卡")
                                     : m_segments.first().cidr());
    emit statusChanged(netInfo + (m_multicastOk ? QStringLiteral("，组播已启用")
                                                : QStringLiteral("，组播不可用，已切换广播")),
                       m_segments.isEmpty());

    // 启动后主动扫描各网段在线主机，快速发现不依赖对方心跳
    scanNetwork();
}

void LanPeer::stop()
{
    sendBye();
    m_heartbeatTimer->stop();
    m_cleanupTimer->stop();
    m_retryTimer->stop();
    m_scanTimer->stop();
    m_tcp->close();
    m_udp->close();
}

void LanPeer::setNickname(const QString &name)
{
    if (!name.trimmed().isEmpty()) {
        m_nickname = name.trimmed();
        onHeartbeat();
    }
}

void LanPeer::setSignature(const QString &text)
{
    m_signature = text.trimmed().left(80);
    onHeartbeat();
}

void LanPeer::setPresence(int presence)
{
    m_presence = qBound(0, presence, 2);
    onHeartbeat();
}

void LanPeer::setSelfColor(const QString &color)
{
    m_selfColor = color;
    onHeartbeat();
}

void LanPeer::setProfile(const QString &nickname, const QString &signature,
                         int presence, const QString &color)
{
    if (!nickname.trimmed().isEmpty()) {
        m_nickname = nickname.trimmed();
    }
    m_signature = signature.trimmed().left(80);
    m_presence = qBound(0, presence, 2);
    m_selfColor = color;
    onHeartbeat();
}

void LanPeer::setRoomPassword(const QString &password)
{
    // 口令不 trim，允许包含空格；空串表示回到明文开放房间
    m_password = password;
    m_key = m_password.isEmpty() ? QByteArray() : Crypto::deriveKey(m_password);
    m_fp = Crypto::roomFingerprint(m_password);

    // 口令变化后立刻用已记录的对方指纹重算归属，避免沿用旧的隔离判定
    bool changed = false;
    for (LanPeerInfo &info : m_peers) {
        const bool same = (info.fp.isEmpty() ? Crypto::roomFingerprint(QString()) : info.fp)
                          == m_fp;
        if (info.sameRoom != same) {
            info.sameRoom = same;
            changed = true;
        }
    }
    if (changed) {
        emit peersChanged(peers());
    }
    if (m_udp->state() == QAbstractSocket::BoundState) {
        sendHello(true);
    }
    emit roomPasswordChanged(m_password, encrypted());
    emit statusChanged(encrypted() ? QStringLiteral("房间加密已启用（AES-256）")
                                   : QStringLiteral("房间口令已关闭，报文明文传输"), false);
}

QHostAddress LanPeer::localIPv4() const
{
    // 用 UDP 路由探测找出真正的上网网卡：连接一个公共地址（不实际发包），
    // localAddress() 即是系统路由出口地址，可避开 VPN / 虚拟网卡 / APIPA。
    QUdpSocket probe;
    probe.connectToHost(QHostAddress(QStringLiteral("8.8.8.8")), 53);
    QHostAddress routed = probe.localAddress();
    if (routed.protocol() == QAbstractSocket::IPv4Protocol &&
        !routed.isLoopback() && routed != QHostAddress::Any &&
        !routed.toString().startsWith(QStringLiteral("169.254"))) {
        qDebug() << "LANChat: 路由出口网卡 =" << routed.toString();
        return routed;
    }

    // 回退：遍历网卡，排除虚拟网卡、APIPA 与回环后取第一个有效地址
    QList<QNetworkInterface> all = QNetworkInterface::allInterfaces();
    for (const QNetworkInterface &iface : all) {
        if (!(iface.flags() & QNetworkInterface::IsUp) ||
            (iface.flags() & QNetworkInterface::IsLoopBack)) {
            continue;
        }
        const QString name = iface.humanReadableName();
        if (name.contains(QStringLiteral("VPN"), Qt::CaseInsensitive) ||
            name.contains(QStringLiteral("VMware"), Qt::CaseInsensitive) ||
            name.contains(QStringLiteral("VirtualBox"), Qt::CaseInsensitive) ||
            name.contains(QStringLiteral("vEthernet"), Qt::CaseInsensitive) ||
            name.contains(QStringLiteral("Hyper-V"), Qt::CaseInsensitive) ||
            name.contains(QStringLiteral("TAP"), Qt::CaseInsensitive) ||
            name.contains(QStringLiteral("蓝牙"))) {
            continue;
        }
        for (const QNetworkAddressEntry &entry : iface.addressEntries()) {
            QHostAddress ip = entry.ip();
            if (ip.protocol() == QAbstractSocket::IPv4Protocol &&
                !ip.isLoopback() &&
                !ip.toString().startsWith(QStringLiteral("169.254"))) {
                return ip;
            }
        }
    }
    return QHostAddress(QHostAddress::LocalHost);
}

QHostAddress LanPeer::subnetBroadcast() const
{
    QList<QNetworkInterface> all = QNetworkInterface::allInterfaces();
    for (const QNetworkInterface &iface : all) {
        if (!(iface.flags() & QNetworkInterface::IsUp) ||
            (iface.flags() & QNetworkInterface::IsLoopBack)) {
            continue;
        }
        for (const QNetworkAddressEntry &entry : iface.addressEntries()) {
            if (entry.ip() == m_localIp && entry.netmask() != QHostAddress::Null) {
                quint32 ip = entry.ip().toIPv4Address();
                quint32 mask = entry.netmask().toIPv4Address();
                return QHostAddress((ip & mask) | (~mask));
            }
        }
    }
    return QHostAddress(QHostAddress::Broadcast);
}

// 启动时扫描所有活动网卡，识别本机所处的每个 IPv4 网段
void LanPeer::detectSegments()
{
    m_segments.clear();
    const QList<QNetworkInterface> all = QNetworkInterface::allInterfaces();
    for (const QNetworkInterface &iface : all) {
        const QNetworkInterface::InterfaceFlags flags = iface.flags();
        if (!(flags & QNetworkInterface::IsUp) ||
            !(flags & QNetworkInterface::IsRunning) ||
            (flags & QNetworkInterface::IsLoopBack)) {
            continue;
        }
        const QString name = iface.humanReadableName();
        // 排除 VPN / 虚拟网卡 / 蓝牙等，避免把虚拟网段当成局域网
        if (name.contains(QStringLiteral("VPN"), Qt::CaseInsensitive) ||
            name.contains(QStringLiteral("VMware"), Qt::CaseInsensitive) ||
            name.contains(QStringLiteral("VirtualBox"), Qt::CaseInsensitive) ||
            name.contains(QStringLiteral("vEthernet"), Qt::CaseInsensitive) ||
            name.contains(QStringLiteral("Hyper-V"), Qt::CaseInsensitive) ||
            name.contains(QStringLiteral("TAP"), Qt::CaseInsensitive) ||
            name.contains(QStringLiteral("蓝牙"), Qt::CaseInsensitive)) {
            continue;
        }
        for (const QNetworkAddressEntry &entry : iface.addressEntries()) {
            const QHostAddress ip = entry.ip();
            const QHostAddress mask = entry.netmask();
            if (ip.protocol() != QAbstractSocket::IPv4Protocol ||
                ip.isLoopback() || mask.isNull() ||
                ip.toString().startsWith(QStringLiteral("169.254"))) {
                continue;
            }
            NetworkSegment seg;
            seg.ifaceName = name;
            seg.ip = ip;
            seg.netmask = mask;
            const quint32 ipNum = ip.toIPv4Address();
            const quint32 maskNum = mask.toIPv4Address();
            seg.broadcast = QHostAddress((ipNum & maskNum) | (~maskNum));
            m_segments.append(seg);
        }
    }
    qDebug() << "LANChat: 识别到" << m_segments.size() << "个网段";
    for (const NetworkSegment &seg : m_segments) {
        qDebug() << "  " << seg.ifaceName << seg.cidr()
                 << "broadcast=" << seg.broadcast.toString();
    }
}

// 主动扫描：对每个网段的有效主机地址分批发 hello probe，收到回应即纳入 peers
void LanPeer::scanNetwork()
{
    if (m_udp->state() != QAbstractSocket::BoundState || m_segments.isEmpty()) {
        return;
    }
    m_scanTargets.clear();
    m_scanned = 0;
    const quint32 selfIp = m_localIp.toIPv4Address();

    // 每个网段最多扫描 1024 个地址（约 /22），避免把扫描变成网络风暴。
    // 超大网段依赖组播/广播发现，不逐地址探测。
    for (const NetworkSegment &seg : m_segments) {
        const quint32 mask = seg.netmask.toIPv4Address();
        const quint32 network = seg.ip.toIPv4Address() & mask;
        const quint32 bc = seg.broadcast.toIPv4Address();
        const quint64 hostCount = quint64(bc) - quint64(network) - 1;
        if (hostCount == 0 || hostCount > 1024) {
            continue;
        }
        for (quint32 h = network + 1; h < bc; ++h) {
            if (h == selfIp) {
                continue;
            }
            m_scanTargets.append(QHostAddress(h));
        }
    }
    if (m_scanTargets.isEmpty()) {
        return;
    }
    m_scanTimer->start(20);   // 每 20ms 一个探测包，约 50 包/秒，流量轻微
    emit statusChanged(QStringLiteral("已识别 %1 个网段，正在扫描 %2 个在线地址…")
                           .arg(m_segments.size()).arg(m_scanTargets.size()), false);
}

void LanPeer::onScanTimer()
{
    if (m_scanTargets.isEmpty() || m_udp->state() != QAbstractSocket::BoundState) {
        m_scanTimer->stop();
        return;
    }
    // 每 tick 发 2 个，约 100 包/秒，加快发现同时保持低负载
    for (int i = 0; i < 2 && !m_scanTargets.isEmpty(); ++i) {
        const QHostAddress target = m_scanTargets.takeFirst();
        QJsonObject probe = baseEnvelope(QStringLiteral("hello"));
        probe.insert(QStringLiteral("ack"), true);
        probe.insert(QStringLiteral("scan"), true);
        sendEnvelope(probe, target, LAN_PORT);
        ++m_scanned;
    }
    if (m_scanTargets.isEmpty()) {
        m_scanTimer->stop();
        emit statusChanged(QStringLiteral("网段扫描完成，已探测 %1 个地址").arg(m_scanned), false);
    }
}

QString LanPeer::colorFor(const QString &uuid) const
{
    // 由 uuid 稳定映射到头像底色，避免依赖外部头像文件
    static const char *palette[] = {"#0A84FF", "#2EA121", "#FF8F1F", "#8A5CF6", "#F54A45"};
    int sum = 0;
    for (int i = 0; i < uuid.size(); ++i) {
        sum += uuid.at(i).unicode();
    }
    return QString::fromLatin1(palette[sum % 5]);
}

QJsonObject LanPeer::baseEnvelope(const QString &kind) const
{
    QJsonObject obj;
    obj.insert(QStringLiteral("v"), 1);
    obj.insert(QStringLiteral("kind"), kind);
    obj.insert(QStringLiteral("from"), m_uuid);
    obj.insert(QStringLiteral("name"), m_nickname);
    obj.insert(QStringLiteral("ip"), m_localIp.toString());
    obj.insert(QStringLiteral("port"), LAN_PORT);
    obj.insert(QStringLiteral("ts"), QDateTime::currentMSecsSinceEpoch());
    obj.insert(QStringLiteral("seq"), ++const_cast<LanPeer *>(this)->m_seq);
    obj.insert(QStringLiteral("fp"), m_fp);
    // 个人资料随每个 envelope 广播，加密时在 body 内一并保护
    obj.insert(QStringLiteral("sig"), m_signature);
    obj.insert(QStringLiteral("presence"), m_presence);
    obj.insert(QStringLiteral("color"),
               m_selfColor.isEmpty() ? colorFor(m_uuid) : m_selfColor);
    return obj;
}

QString LanPeer::nextMid()
{
    // mid 全局唯一且稳定：重传时保持不变，接收端据此去重
    return m_uuid.mid(0, 8) + QStringLiteral("-") + QString::number(++m_msgSeq);
}

QJsonObject LanPeer::wrapEnvelope(const QJsonObject &full) const
{
    if (m_key.isEmpty()) {
        return full;
    }
    // 头部保留路由与去重所需字段，其余全部进入加密 body
    static const char *headKeys[] = {"v", "kind", "from", "ip", "port", "ts", "seq", "fp"};
    QJsonObject head;
    QJsonObject body;
    for (const QString &key : full.keys()) {
        bool isHead = false;
        for (const char *hk : headKeys) {
            if (key == QLatin1String(hk)) {
                isHead = true;
                break;
            }
        }
        if (isHead) {
            head.insert(key, full.value(key));
        } else {
            body.insert(key, full.value(key));
        }
    }
    QByteArray iv;
    const QByteArray cipher = Crypto::encryptCbc(
        QJsonDocument(body).toJson(QJsonDocument::Compact), m_key, &iv);
    head.insert(QStringLiteral("enc"), 1);
    head.insert(QStringLiteral("iv"), QString::fromLatin1(iv.toBase64()));
    head.insert(QStringLiteral("body"), QString::fromLatin1(cipher.toBase64()));
    return head;
}

QJsonObject LanPeer::unwrapEnvelope(const QJsonObject &wire)
{
    if (!wire.value(QStringLiteral("enc")).toInt()) {
        return wire; // 明文报文；房间指纹已在 handleEnvelope 校验
    }
    if (m_key.isEmpty()) {
        return QJsonObject(); // 我方开放房间，不处理加密报文
    }
    const QByteArray iv = QByteArray::fromBase64(
        wire.value(QStringLiteral("iv")).toString().toLatin1());
    const QByteArray cipher = QByteArray::fromBase64(
        wire.value(QStringLiteral("body")).toString().toLatin1());
    const QByteArray plain = Crypto::decryptCbc(cipher, m_key, iv);
    if (plain.isEmpty()) {
        return QJsonObject();
    }
    QJsonParseError error;
    const QJsonDocument doc = QJsonDocument::fromJson(plain, &error);
    if (error.error != QJsonParseError::NoError || !doc.isObject()) {
        return QJsonObject();
    }
    QJsonObject obj = doc.object();
    for (const QString &key : wire.keys()) {
        if (key == QStringLiteral("enc") || key == QStringLiteral("iv") ||
            key == QStringLiteral("body")) {
            continue;
        }
        if (!obj.contains(key)) {
            obj.insert(key, wire.value(key));
        }
    }
    return obj;
}

void LanPeer::sendEnvelope(const QJsonObject &envelope, const QHostAddress &addr, quint16 port)
{
    const QByteArray data = QJsonDocument(wrapEnvelope(envelope)).toJson(QJsonDocument::Compact);
    qint64 written = m_udp->writeDatagram(data, addr, port);
    if (written < 0) {
        qDebug() << "LANChat: send failed ->" << addr.toString() << port
                 << m_udp->errorString();
    }
}

void LanPeer::sendToAll(const QJsonObject &envelope)
{
    if (m_multicastOk) {
        for (const QNetworkInterface &iface : m_ifaces) {
            m_udp->setMulticastInterface(iface);
            sendEnvelope(envelope, m_multicastAddr, LAN_PORT);
        }
    }
    // 广播兜底：对识别到的每个网段都发定向广播，兼容多网卡 / 关闭组播的设备
    bool sentSubnet = false;
    for (const NetworkSegment &seg : m_segments) {
        sendEnvelope(envelope, seg.broadcast, LAN_PORT);
        if (seg.ip == m_localIp) {
            sentSubnet = true;
        }
    }
    if (!sentSubnet) {
        sendEnvelope(envelope, subnetBroadcast(), LAN_PORT);
    }
    sendEnvelope(envelope, QHostAddress(QHostAddress::Broadcast), LAN_PORT);
}

void LanPeer::sendHello(bool replyAck)
{
    QJsonObject obj = baseEnvelope(QStringLiteral("hello"));
    obj.insert(QStringLiteral("ack"), replyAck);
    sendToAll(obj);
}

void LanPeer::sendBye()
{
    if (m_udp->state() != QAbstractSocket::BoundState) {
        return;
    }
    sendToAll(baseEnvelope(QStringLiteral("bye")));
}

void LanPeer::onHeartbeat()
{
    // 与重传定时器同理：bind 后 isOpen() 可能为 false，必须判断 BoundState
    if (m_udp->state() == QAbstractSocket::BoundState) {
        sendHello(false);
    }
}

void LanPeer::onCleanup()
{
    qint64 now = QDateTime::currentMSecsSinceEpoch();
    bool changed = false;
    for (auto it = m_peers.begin(); it != m_peers.end();) {
        if (now - it->lastSeen > PEER_TIMEOUT_MS) {
            it = m_peers.erase(it);
            changed = true;
        } else {
            ++it;
        }
    }
    if (changed) {
        emit peersChanged(peers());
    }
    if (m_seenSeq.size() > 1000) {
        m_seenSeq.clear();
    }
    emit statusChanged(QStringLiteral("在线 %1 人").arg(m_peers.size() + 1), false);
}

QList<LanPeerInfo> LanPeer::peers() const
{
    QList<LanPeerInfo> result;
    for (auto it = m_peers.constBegin(); it != m_peers.constEnd(); ++it) {
        result.append(it.value());
    }
    return result;
}

LanPeerInfo LanPeer::peerByUuid(const QString &uuid) const
{
    return m_peers.value(uuid);
}

int LanPeer::onlineCount() const
{
    return m_peers.size() + 1;
}

void LanPeer::onUdpReadyRead()
{
    while (m_udp->hasPendingDatagrams()) {
        QByteArray datagram;
        datagram.resize(int(m_udp->pendingDatagramSize()));
        QHostAddress sender;
        quint16 port = 0;
        m_udp->readDatagram(datagram.data(), datagram.size(), &sender, &port);

        QJsonParseError error;
        QJsonDocument doc = QJsonDocument::fromJson(datagram, &error);
        if (error.error != QJsonParseError::NoError || !doc.isObject()) {
            continue;
        }
        handleEnvelope(doc.object(), sender);
    }
}

void LanPeer::handleEnvelope(const QJsonObject &wire, const QHostAddress &sender)
{
    const QString uuid = wire.value(QStringLiteral("from")).toString();
    if (uuid.isEmpty() || uuid == m_uuid) {
        return; // 忽略自身回环报文
    }

    const QString kind = wire.value(QStringLiteral("kind")).toString();
    const QString ip = wire.value(QStringLiteral("ip")).toString();
    const quint16 port = quint16(wire.value(QStringLiteral("port")).toInt(LAN_PORT));
    const qint64 ts = qint64(wire.value(QStringLiteral("ts")).toDouble());

    // 房间指纹放在明文头部：先隔离不同口令的用户，再尝试解密正文
    const QString fp = wire.value(QStringLiteral("fp")).toString();
    const QString peerFp = fp.isEmpty() ? Crypto::roomFingerprint(QString()) : fp;
    const bool sameRoom = peerFp == m_fp;

    LanPeerInfo info = m_peers.value(uuid);
    const bool isNew = !info.isValid();
    const bool roomChanged = !isNew && (info.sameRoom != sameRoom || info.fp != peerFp);
    // 使用 UDP 包的真实来源 IP，避免报文内填写的本地网卡 IP 是虚拟网卡地址
    info.uuid = uuid;
    info.ip = sender.toString();
    info.port = port;
    info.fp = peerFp;
    info.sameRoom = sameRoom;
    info.lastSeen = QDateTime::currentMSecsSinceEpoch();
    // 明文模式下头部即含 name/color，先取一份作为兜底；加密模式会在 unwrap 后覆盖
    if (!wire.value(QStringLiteral("enc")).toInt()) {
        info.name = wire.value(QStringLiteral("name")).toString();
        info.color = wire.value(QStringLiteral("color")).toString();
    }
    if (info.name.isEmpty()) {
        info.name = ip;
    }
    m_peers.insert(uuid, info);

    if (!sameRoom) {
        if (isNew || roomChanged) {
            qDebug() << "LANChat: peer in different room" << info.name << info.ip;
            emit peersChanged(peers());
        }
        return;
    }

    const QJsonObject obj = unwrapEnvelope(wire);
    if (obj.isEmpty()) {
        qDebug() << "LANChat: unwrap failed, kind=" << kind
                 << "enc=" << wire.value(QStringLiteral("enc")).toInt();
        return; // 解密失败或口令不匹配
    }

    // 个人资料位于 body（加密时受保护）：昵称、签名、状态、头像色
    bool profileChanged = false;
    const QString decName = obj.value(QStringLiteral("name")).toString();
    const QString decColor = obj.value(QStringLiteral("color")).toString();
    const QString decSig = obj.value(QStringLiteral("sig")).toString();
    const int decPresence = obj.value(QStringLiteral("presence")).toInt(0);
    if (!decName.isEmpty() && decName != info.name) {
        info.name = decName;
        profileChanged = true;
    }
    QString newColor = decColor.isEmpty() ? colorFor(uuid) : decColor;
    if (newColor != info.color) {
        info.color = newColor;
        profileChanged = true;
    }
    if (decSig != info.signature) {
        info.signature = decSig;
        profileChanged = true;
    }
    if (decPresence != info.presence) {
        info.presence = decPresence;
        profileChanged = true;
    }
    if (profileChanged) {
        m_peers.insert(uuid, info);
    }
    if (isNew || roomChanged || profileChanged) {
        qDebug() << "LANChat: discovered/updated" << info.name << info.ip << info.port;
        emit peersChanged(peers());
    }

    const QString mid = obj.value(QStringLiteral("mid")).toString();

    // 按 mid 去重：重传消息的 envelope seq 会变化，但 mid 保持不变
    const bool duplicate = !mid.isEmpty() && m_seenSeq.contains(mid);
    if (!mid.isEmpty() && (kind == QStringLiteral("msg") ||
                           kind == QStringLiteral("msgack"))) {
        m_seenSeq.insert(mid);
    }

    if (kind == QStringLiteral("hello")) {
        // 收到心跳即单播 ack；首次发现时只回一次，避免风暴
        if (isNew || obj.value(QStringLiteral("ack")).toBool()) {
            QJsonObject ack = baseEnvelope(QStringLiteral("ack"));
            sendEnvelope(ack, sender, port);
        }
        emit peersChanged(peers());
    } else if (kind == QStringLiteral("ack")) {
        // 收到对方对我方 hello 的确认时，同样要刷新列表（首次发现可能只收到 ack）
        if (isNew) {
            emit peersChanged(peers());
        }
    } else if (kind == QStringLiteral("bye")) {
        m_peers.remove(uuid);
        emit peersChanged(peers());
    } else if (kind == QStringLiteral("msg")) {
        const QString to = obj.value(QStringLiteral("to")).toString();
        const QString text = obj.value(QStringLiteral("text")).toString();
        bool isGroup = (to == QStringLiteral("*") || to.isEmpty());
        bool forMe = isGroup || to == m_uuid;
        if (forMe && !text.isEmpty()) {
            // 先回确认；即使重复包也回，防止 ACK 本身丢失
            if (!mid.isEmpty()) {
                QJsonObject ack = baseEnvelope(QStringLiteral("msgack"));
                ack.insert(QStringLiteral("mid"), mid);
                ack.insert(QStringLiteral("to"), uuid);
                sendEnvelope(ack, sender, port);
            }
            if (!duplicate) {
                emit messageReceived(uuid, info.name, text, isGroup, ts);
            }
        }
    } else if (kind == QStringLiteral("msgack")) {
        // 发送方收到接收确认：结束重传，通知界面标记「已送达」
        if (!mid.isEmpty() && obj.value(QStringLiteral("to")).toString() == m_uuid) {
            if (m_pendingMsgs.remove(mid) > 0) {
                m_failedMsgs.remove(mid);
                emit messageDelivered(mid);
            }
        }
    } else if (kind == QStringLiteral("filereject")) {
        const QString token = obj.value(QStringLiteral("token")).toString();
        if (!token.isEmpty()) {
            m_outgoingFiles.remove(token);
            m_outgoingKinds.remove(token);
            emit fileRejected(token, obj.value(QStringLiteral("reason")).toString());
        }
    } else if (kind == QStringLiteral("fileoffer")) {
        QJsonObject file = obj.value(QStringLiteral("file")).toObject();
        QJsonObject offer = baseEnvelope(QStringLiteral("fileget"));
        const QString token = file.value(QStringLiteral("token")).toString();
        if (token.isEmpty()) {
            return;
        }
        RecvState state;
        state.token = token;
        state.fileName = file.value(QStringLiteral("name")).toString();
        state.total = qint64(file.value(QStringLiteral("size")).toDouble());
        state.fromIp = info.ip;
        state.fromUuid = uuid;
        state.fromName = info.name;
        state.kind = file.value(QStringLiteral("kind")).toString(QStringLiteral("file"));
        state.group = obj.value(QStringLiteral("to")).toString().isEmpty() ||
                      obj.value(QStringLiteral("to")).toString() == QStringLiteral("*");
        state.ts = ts;
        m_incomingFiles.insert(token, state);
        emit fileOffered(uuid, info.name, state.fileName, state.total, token, state.kind);
        Q_UNUSED(offer);
    }
}

QString LanPeer::sendMessage(const QString &toUuid, const QString &text)
{
    if (text.trimmed().isEmpty()) {
        return QString();
    }
    return queueMessage(toUuid, text, nextMid(), false);
}

bool LanPeer::resendText(const QString &mid, const QString &toUuid, const QString &text)
{
    if (mid.isEmpty() || text.trimmed().isEmpty()) {
        return false;
    }
    return !queueMessage(toUuid, text, mid, true).isEmpty();
}

QString LanPeer::queueMessage(const QString &toUuid, const QString &text,
                              const QString &mid, bool notifyResent)
{
    QJsonObject obj = baseEnvelope(QStringLiteral("msg"));
    obj.insert(QStringLiteral("mid"), mid);
    obj.insert(QStringLiteral("to"), toUuid.isEmpty() ? QStringLiteral("*") : toUuid);
    obj.insert(QStringLiteral("text"), text.left(8000));

    PendingMessage pending;
    pending.envelope = obj;
    pending.group = toUuid.isEmpty();
    if (pending.group) {
        sendToAll(obj);
    } else {
        LanPeerInfo target = m_peers.value(toUuid);
        if (!target.isValid() || !target.sameRoom) {
            // 对方离线或房间口令不同：界面直接标记失败，不进入 ACK 流程
            return QString();
        }
        pending.addr = QHostAddress(target.ip);
        pending.port = target.port;
        sendEnvelope(obj, pending.addr, pending.port);
    }
    pending.lastSent = QDateTime::currentMSecsSinceEpoch();
    m_pendingMsgs.insert(mid, pending);
    m_failedMsgs.remove(mid);
    if (notifyResent) {
        emit messageResent(mid);
    }
    return mid;
}

void LanPeer::sendPending(const QString &mid, PendingMessage &pending)
{
    Q_UNUSED(mid);
    pending.lastSent = QDateTime::currentMSecsSinceEpoch();
    if (pending.group) {
        sendToAll(pending.envelope);
    } else {
        sendEnvelope(pending.envelope, pending.addr, pending.port);
    }
}

void LanPeer::onRetryTimer()
{
    // 注意：QUdpSocket::bind() 后 isOpen() 仍为 false，必须检查 BoundState
    if (m_pendingMsgs.isEmpty() ||
        m_udp->state() != QAbstractSocket::BoundState) {
        return;
    }
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const int maxAttempts = 3;
    for (auto it = m_pendingMsgs.begin(); it != m_pendingMsgs.end();) {
        PendingMessage &p = it.value();
        // 每次重传间隔递增：1.5s / 2.1s / 2.7s；最后一次等待 1.5s 后判失败
        const qint64 interval = (p.attempts >= maxAttempts)
                                ? 1500 : 900 + (p.attempts + 1) * 600;
        if (now - p.lastSent < interval) {
            ++it;
            continue;
        }
        if (p.attempts >= maxAttempts) {
            const QString mid = it.key();
            m_failedMsgs.insert(mid, p);
            if (m_failedMsgs.size() > 200) {
                m_failedMsgs.erase(m_failedMsgs.begin());
            }
            it = m_pendingMsgs.erase(it);
            qDebug() << "LANChat: message failed after retries" << mid;
            emit messageFailed(mid);
            continue;
        }
        ++p.attempts;
        qDebug() << "LANChat: retry" << p.attempts << it.key();
        sendPending(it.key(), p);
        ++it;
    }
}

bool LanPeer::resendMessage(const QString &mid)
{
    if (!m_failedMsgs.contains(mid) ||
        m_udp->state() != QAbstractSocket::BoundState) {
        return false;
    }
    PendingMessage p = m_failedMsgs.take(mid);
    p.attempts = 0;
    m_pendingMsgs.insert(mid, p);
    sendPending(mid, m_pendingMsgs[mid]);
    emit messageResent(mid);
    return true;
}

bool LanPeer::transferFile(const QString &toUuid, const QString &path,
                           const QString &kind)
{
    LanPeerInfo target = m_peers.value(toUuid);
    QFileInfo fi(path);
    if (!target.isValid() || !target.sameRoom || !fi.exists()) {
        return false;
    }

    const QString token = QUuid::createUuid().toString().mid(1, 36);
    m_outgoingFiles.insert(token, path);
    m_outgoingKinds.insert(token, kind);

    QJsonObject obj = baseEnvelope(QStringLiteral("fileoffer"));
    obj.insert(QStringLiteral("to"), toUuid.isEmpty() ? QStringLiteral("*") : toUuid);
    QJsonObject file;
    file.insert(QStringLiteral("name"), fi.fileName());
    file.insert(QStringLiteral("size"), fi.size());
    file.insert(QStringLiteral("token"), token);
    file.insert(QStringLiteral("kind"), kind);
    obj.insert(QStringLiteral("file"), file);
    if (toUuid.isEmpty()) {
        sendToAll(obj);
    } else {
        sendEnvelope(obj, QHostAddress(target.ip), target.port);
    }
    emit fileSent(token, path, kind);
    return true;
}

void LanPeer::sendFile(const QString &toUuid, const QString &path)
{
    transferFile(toUuid, path, QStringLiteral("file"));
}

void LanPeer::sendImage(const QString &toUuid, const QString &path)
{
    transferFile(toUuid, path, QStringLiteral("image"));
}

QString LanPeer::receiveDir() const
{
    return QDir::homePath() + QStringLiteral("/LANChat/RecvFiles");
}

void LanPeer::acceptFile(const QString &token)
{
    if (!m_incomingFiles.contains(token)) {
        return;
    }
    RecvState &state = m_incomingFiles[token];

    QDir().mkpath(receiveDir());
    QString filePath = receiveDir() + QStringLiteral("/") + state.fileName;
    QFile *file = new QFile(filePath, this);
    if (!file->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        emit statusChanged(QStringLiteral("无法写入接收目录"), true);
        file->deleteLater();
        return;
    }
    state.file = file;
    if (!m_key.isEmpty()) {
        state.nonce = Crypto::ctrNonce(token, m_key);
    }

    QTcpSocket *socket = new QTcpSocket(this);
    m_receiverTokens.insert(socket, token);
    connect(socket, &QTcpSocket::readyRead, this, &LanPeer::onReceiverReadyRead);
    connect(socket, &QTcpSocket::disconnected, this, &LanPeer::onReceiverDisconnected);
    socket->connectToHost(QHostAddress(state.fromIp), FILE_PORT);
    socket->write(token.toUtf8() + '\n');
}

void LanPeer::rejectFile(const QString &token)
{
    if (!m_incomingFiles.contains(token)) {
        return;
    }
    RecvState state = m_incomingFiles.take(token);
    LanPeerInfo target = m_peers.value(state.fromUuid);
    if (target.isValid()) {
        QJsonObject obj = baseEnvelope(QStringLiteral("filereject"));
        obj.insert(QStringLiteral("to"), state.fromUuid);
        obj.insert(QStringLiteral("token"), token);
        obj.insert(QStringLiteral("reason"), QStringLiteral("对方拒绝接收"));
        sendEnvelope(obj, QHostAddress(target.ip), target.port);
    }
    emit fileRejected(token, QStringLiteral("已拒绝"));
}

void LanPeer::onTcpNewConnection()
{
    while (m_tcp->hasPendingConnections()) {
        QTcpSocket *socket = m_tcp->nextPendingConnection();
        connect(socket, &QTcpSocket::readyRead, this, &LanPeer::onSenderReadyRead);
        connect(socket, &QTcpSocket::bytesWritten, this, &LanPeer::onSenderBytesWritten);
        connect(socket, &QTcpSocket::disconnected, this, &LanPeer::onSenderDisconnected);
    }
}

void LanPeer::onSenderReadyRead()
{
    QTcpSocket *socket = qobject_cast<QTcpSocket *>(sender());
    if (!socket) {
        return;
    }
    m_pendingTokens[socket].append(socket->readAll());
    int nl = m_pendingTokens[socket].indexOf('\n');
    if (nl < 0) {
        return;
    }

    const QString token = QString::fromUtf8(m_pendingTokens[socket].left(nl));
    m_pendingTokens.remove(socket);
    const QString path = m_outgoingFiles.take(token);
    if (path.isEmpty()) {
        socket->disconnectFromHost();
        return;
    }

    QFile *file = new QFile(path, socket);
    if (!file->open(QIODevice::ReadOnly)) {
        socket->disconnectFromHost();
        return;
    }
    SendState state;
    state.token = token;
    state.file = file;
    state.total = file->size();
    if (!m_key.isEmpty()) {
        state.nonce = Crypto::ctrNonce(token, m_key);
    }
    m_senders.insert(socket, state);
    writeChunk(socket);
}

void LanPeer::writeChunk(QTcpSocket *socket)
{
    if (!m_senders.contains(socket)) {
        return;
    }
    SendState &state = m_senders[socket];
    if (!state.file || state.file->atEnd()) {
        socket->flush();
        socket->disconnectFromHost();
        return;
    }
    QByteArray chunk = state.file->read(CHUNK_SIZE);
    const QByteArray wire = state.nonce.isEmpty()
                            ? chunk
                            : Crypto::xorCtr(chunk, quint64(state.written), m_key, state.nonce);
    socket->write(wire);
    state.written += chunk.size();   // CTR 保长，密文偏移等于明文偏移
    emit fileProgress(state.token, state.written, state.total);
}

void LanPeer::onSenderBytesWritten(qint64)
{
    QTcpSocket *socket = qobject_cast<QTcpSocket *>(sender());
    if (socket) {
        writeChunk(socket);
    }
}

void LanPeer::onSenderDisconnected()
{
    QTcpSocket *socket = qobject_cast<QTcpSocket *>(sender());
    if (!socket) {
        return;
    }
    if (m_senders.contains(socket)) {
        SendState state = m_senders.take(socket);
        m_outgoingFiles.remove(state.token);
        m_outgoingKinds.remove(state.token);
        delete state.file;
    }
    m_pendingTokens.remove(socket);
    socket->deleteLater();
}

void LanPeer::onReceiverReadyRead()
{
    QTcpSocket *socket = qobject_cast<QTcpSocket *>(sender());
    if (!socket) {
        return;
    }
    const QString token = m_receiverTokens.value(socket);
    if (!m_incomingFiles.contains(token)) {
        return;
    }
    RecvState &state = m_incomingFiles[token];
    QByteArray data = socket->readAll();
    if (!state.nonce.isEmpty()) {
        data = Crypto::xorCtr(data, quint64(state.received), m_key, state.nonce);
    }
    if (state.file && data.size() > 0) {
        state.file->write(data);
        state.received += data.size();
        emit fileProgress(token, state.received, state.total);
    }
}

void LanPeer::onReceiverDisconnected()
{
    QTcpSocket *socket = qobject_cast<QTcpSocket *>(sender());
    if (!socket) {
        return;
    }
    const QString token = m_receiverTokens.take(socket);
    if (m_incomingFiles.contains(token)) {
        RecvState state = m_incomingFiles.take(token);
        QString path;
        if (state.file) {
            state.file->flush();
            path = state.file->fileName();
            state.file->close();
            delete state.file;
        }
        emit fileReceived(token, path);
        if (state.kind == QStringLiteral("image") && !path.isEmpty()) {
            emit imageReceived(state.fromUuid, state.fromName, path, state.group, state.ts);
        }
    }
    socket->deleteLater();
}
