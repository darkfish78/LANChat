#include "lanchatwindow.h"

#include <QAbstractButton>
#include <QApplication>
#include <QButtonGroup>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QCursor>
#include <QDate>
#include <QDateTime>
#include <QDesktopServices>
#include <QDesktopWidget>
#include <QDialog>
#include <QDir>
#include <QEvent>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontMetrics>
#include <QFormLayout>
#include <QFrame>
#include <QGraphicsOpacityEffect>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPixmap>
#include <QProgressBar>
#include <QPushButton>
#include <QSettings>
#include <QShortcut>
#include <QStatusBar>
#include <QStringList>
#include <QTextEdit>
#include <QUrl>
#include <QVBoxLayout>
#include <QWidgetAction>

#include <algorithm>

namespace {

QString formatClock(qint64 ts)
{
    if (ts <= 0) {
        return QString();
    }
    const QDateTime dt = QDateTime::fromMSecsSinceEpoch(ts);
    const QDate today = QDate::currentDate();
    if (dt.date() == today) {
        return dt.toString(QStringLiteral("HH:mm"));
    }
    if (dt.date() == today.addDays(-1)) {
        return QStringLiteral("昨天");
    }
    if (dt.date().year() == today.year()) {
        return dt.toString(QStringLiteral("MM/dd"));
    }
    return dt.toString(QStringLiteral("yyyy/MM/dd"));
}

QString formatDivider(qint64 ts)
{
    if (ts <= 0) {
        return QString();
    }
    const QDateTime dt = QDateTime::fromMSecsSinceEpoch(ts);
    const QDate today = QDate::currentDate();
    if (dt.date() == today) {
        return dt.toString(QStringLiteral("HH:mm"));
    }
    if (dt.date() == today.addDays(-1)) {
        return QStringLiteral("昨天 HH:mm");
    }
    return dt.toString(QStringLiteral("MM月dd日 HH:mm"));
}

QString humanSize(qint64 bytes)
{
    if (bytes < 1024) {
        return QStringLiteral("%1 B").arg(bytes);
    }
    if (bytes < 1024 * 1024) {
        return QStringLiteral("%1 KB").arg(bytes / 1024.0, 0, 'f', 1);
    }
    return QStringLiteral("%1 MB").arg(bytes / (1024.0 * 1024.0), 0, 'f', 1);
}

QString elide(const QString &text, const QFont &font, int maxWidth)
{
    QFontMetrics fm(font);
    return fm.elidedText(text, Qt::ElideRight, maxWidth);
}

QIcon icon(const QString &name)
{
    return QIcon(QStringLiteral(":/Icons/%1.png").arg(name));
}

QString initial(const QString &name)
{
    const QString trimmed = name.trimmed();
    return trimmed.isEmpty() ? QStringLiteral("?") : trimmed.left(1).toUpper();
}

// 由 uuid 稳定生成头像色，保证离线联系人颜色跨刷新一致
QString colorForUuid(const QString &uuid)
{
    static const char *palette[] = {
        "#0A84FF", "#07C160", "#FF9F0A", "#AF52DE",
        "#FF375F", "#5AC8FA", "#FF2D55", "#34C759"
    };
    int h = 0;
    for (int i = 0; i < uuid.size(); ++i) {
        h = (h * 31 + uuid.at(i).unicode()) & 0x7fffffff;
    }
    return QString::fromLatin1(palette[h % (sizeof(palette) / sizeof(palette[0]))]);
}

// 分组标题：文字 + 右侧人数，供通讯录分区使用
class SectionHeaderWidget : public QWidget
{
public:
    SectionHeaderWidget(const QString &title, int count, QWidget *parent = nullptr)
        : QWidget(parent)
    {
        QHBoxLayout *row = new QHBoxLayout(this);
        row->setContentsMargins(12, 12, 12, 4);
        row->setSpacing(6);
        QLabel *label = new QLabel(title, this);
        label->setObjectName(QStringLiteral("sectionTitle"));
        row->addWidget(label);
        QLabel *num = new QLabel(QString::number(count), this);
        num->setObjectName(QStringLiteral("sectionCount"));
        row->addWidget(num);
        row->addStretch(1);
        setFixedHeight(30);
    }
};

class ClickableImage : public QLabel
{
    Q_OBJECT
public:
    explicit ClickableImage(QWidget *parent = nullptr) : QLabel(parent) {}
signals:
    void clicked();
protected:
    void mousePressEvent(QMouseEvent *) override { emit clicked(); }
};

// 可点击的状态标签（失败时用于重试）
class ClickableLabel : public QLabel
{
    Q_OBJECT
public:
    explicit ClickableLabel(QWidget *parent = nullptr) : QLabel(parent) {}
signals:
    void clicked();
protected:
    void mousePressEvent(QMouseEvent *) override { emit clicked(); }
};

class ConversationItemWidget : public QWidget
{
public:
    ConversationItemWidget(const QString &name, const QString &summary,
                           const QString &time, const QString &color,
                           int unread, QWidget *parent = nullptr)
        : QWidget(parent)
    {
        QHBoxLayout *row = new QHBoxLayout(this);
        row->setContentsMargins(12, 8, 10, 8);
        row->setSpacing(10);

        QLabel *avatar = new QLabel(initial(name), this);
        avatar->setObjectName(QStringLiteral("avatar"));
        avatar->setFixedSize(38, 38);
        avatar->setStyleSheet(QStringLiteral("background:%1;").arg(color));
        row->addWidget(avatar);

        QVBoxLayout *info = new QVBoxLayout;
        info->setSpacing(3);
        QHBoxLayout *nameRow = new QHBoxLayout;
        nameRow->setSpacing(6);
        QLabel *nameLabel = new QLabel(elide(name, font(), 150), this);
        nameLabel->setObjectName(QStringLiteral("listName"));
        QLabel *timeLabel = new QLabel(time, this);
        timeLabel->setObjectName(QStringLiteral("listTime"));
        timeLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        nameRow->addWidget(nameLabel, 1);
        nameRow->addWidget(timeLabel);
        QLabel *summaryLabel = new QLabel(elide(summary, font(), 160), this);
        summaryLabel->setObjectName(QStringLiteral("listSummary"));
        info->addLayout(nameRow);
        info->addWidget(summaryLabel);
        row->addLayout(info, 1);

        if (unread > 0) {
            QLabel *badge = new QLabel(unread > 99 ? QStringLiteral("99+")
                                                  : QString::number(unread), this);
            badge->setObjectName(QStringLiteral("unreadBadge"));
            badge->setAlignment(Qt::AlignCenter);
            badge->setFixedWidth(unread > 99 ? 26 : 18);
            badge->setFixedHeight(18);
            row->addWidget(badge, 0, Qt::AlignRight | Qt::AlignVCenter);
        }
        setFixedHeight(58);
    }
};

class ContactItemWidget : public QWidget
{
public:
    // state: 0=在线 1=离线 2=房间口令不匹配；presence: 0=在线 1=忙碌 2=离开
    ContactItemWidget(const QString &name, const QString &sub, const QString &color,
                      int state, int presence = 0, QWidget *parent = nullptr)
        : QWidget(parent)
    {
        QHBoxLayout *row = new QHBoxLayout(this);
        row->setContentsMargins(12, 8, 10, 8);
        row->setSpacing(10);

        QLabel *avatar = new QLabel(initial(name), this);
        avatar->setObjectName(QStringLiteral("avatar"));
        avatar->setFixedSize(34, 34);
        // 离线/异房间用户头像降低透明度，弱化视觉权重
        avatar->setStyleSheet(QStringLiteral("background:%1;").arg(color));
        if (state != 0) {
            avatar->setWindowOpacity(0.6);
            QGraphicsOpacityEffect *fade = new QGraphicsOpacityEffect(avatar);
            fade->setOpacity(0.55);
            avatar->setGraphicsEffect(fade);
        }
        row->addWidget(avatar);

        QVBoxLayout *info = new QVBoxLayout;
        info->setSpacing(2);
        QLabel *nameLabel = new QLabel(elide(name, font(), 150), this);
        nameLabel->setObjectName(QStringLiteral("listName"));
        QLabel *subLabel = new QLabel(elide(sub, font(), 150), this);
        subLabel->setObjectName(QStringLiteral("listSummary"));
        info->addWidget(nameLabel);
        info->addWidget(subLabel);
        row->addLayout(info, 1);

        // 状态列：圆点（颜色）+ 文字（语义），双通道符合 WCAG 1.4.1
        QString dotName, stateName, stateLabel;
        if (state == 2) {
            dotName = QStringLiteral("warnDot");
            stateName = QStringLiteral("stateWarn");
            stateLabel = QStringLiteral("异房间");
        } else if (state == 1) {
            dotName = QStringLiteral("offlineDot");
            stateName = QStringLiteral("stateOffline");
            stateLabel = QStringLiteral("离线");
        } else if (presence == 1) {
            dotName = QStringLiteral("busyDot");
            stateName = QStringLiteral("stateBusy");
            stateLabel = QStringLiteral("忙碌");
        } else if (presence == 2) {
            dotName = QStringLiteral("awayDot");
            stateName = QStringLiteral("stateAway");
            stateLabel = QStringLiteral("离开");
        } else {
            dotName = QStringLiteral("onlineDot");
            stateName = QStringLiteral("stateOnline");
            stateLabel = QStringLiteral("在线");
        }
        QVBoxLayout *statusCol = new QVBoxLayout;
        statusCol->setSpacing(3);
        statusCol->setAlignment(Qt::AlignRight);
        QLabel *dot = new QLabel(this);
        dot->setObjectName(dotName);
        dot->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        QLabel *stateText = new QLabel(stateLabel, this);
        stateText->setObjectName(stateName);
        stateText->setAlignment(Qt::AlignRight);
        statusCol->addWidget(dot);
        statusCol->addWidget(stateText);
        row->addLayout(statusCol, 0);
        setFixedHeight(52);
    }
};

class BubbleWidget : public QWidget
{
    Q_OBJECT
public:
    BubbleWidget(const StoredMessage &msg, bool showName,
                 const QString &avatarColor, QWidget *parent = nullptr)
        : QWidget(parent), m_msg(msg)
    {
        QVBoxLayout *root = new QVBoxLayout(this);
        root->setContentsMargins(16, 4, 16, 4);
        root->setSpacing(4);

        if (msg.kind == QStringLiteral("system")) {
            QLabel *system = new QLabel(msg.text, this);
            system->setObjectName(QStringLiteral("systemTip"));
            system->setAlignment(Qt::AlignCenter);
            system->setWordWrap(true);
            root->addWidget(system);
            return;
        }

        QHBoxLayout *line = new QHBoxLayout;
        line->setSpacing(8);
        line->setContentsMargins(0, 0, 0, 0);

        QVBoxLayout *body = new QVBoxLayout;
        body->setSpacing(3);
        if (showName && !msg.self) {
            QLabel *sender = new QLabel(msg.fromName, this);
            sender->setObjectName(QStringLiteral("senderName"));
            body->addWidget(sender, 0, Qt::AlignLeft);
        }

        if (msg.kind == QStringLiteral("image")) {
            buildImage(body);
        } else if (msg.kind == QStringLiteral("file")) {
            buildFile(body);
        } else {
            QLabel *bubble = new QLabel(msg.text, this);
            bubble->setObjectName(msg.self ? QStringLiteral("bubbleSelf")
                                           : QStringLiteral("bubbleOther"));
            bubble->setWordWrap(true);
            bubble->setMaximumWidth(420);
            bubble->setTextInteractionFlags(Qt::TextSelectableByMouse);
            body->addWidget(bubble, 0, msg.self ? Qt::AlignRight : Qt::AlignLeft);
        }

        const QString color = avatarColor.isEmpty()
                                  ? (msg.self ? QStringLiteral("#0A84FF")
                                              : QStringLiteral("#8A5CF6"))
                                  : avatarColor;
        QLabel *avatar = new QLabel(initial(msg.fromName), this);
        avatar->setObjectName(QStringLiteral("bubbleAvatar"));
        avatar->setFixedSize(32, 32);
        avatar->setStyleSheet(QStringLiteral("background:%1;").arg(color));

        if (msg.self) {
            line->addStretch(1);
            line->addLayout(body, 0);
            line->addWidget(avatar, 0, Qt::AlignTop);
        } else {
            line->addWidget(avatar, 0, Qt::AlignTop);
            line->addLayout(body, 0);
            line->addStretch(1);
        }
        root->addLayout(line);

        if (msg.self && !msg.mid.isEmpty() && msg.state > 0) {
            m_delivery = new ClickableLabel(this);
            m_delivery->setObjectName(QStringLiteral("deliveryState"));
            m_delivery->setAlignment(Qt::AlignRight);
            connect(m_delivery, &ClickableLabel::clicked, this, [this]() {
                if (m_state == 3) {
                    emit retryRequested(m_msg.mid);
                }
            });
            root->addWidget(m_delivery);
            setDeliveryState(msg.state);
        } else if (msg.failed) {
            QLabel *error = new QLabel(QStringLiteral("发送失败 · 对方可能已离线"), this);
            error->setObjectName(QStringLiteral("sendFailed"));
            error->setAlignment(msg.self ? Qt::AlignRight : Qt::AlignLeft);
            root->addWidget(error);
        }
    }

    void setDeliveryState(int state)
    {
        m_state = state;
        if (!m_delivery) {
            return;
        }
        if (state == 1) {
            m_delivery->setText(QStringLiteral("发送中…"));
            m_delivery->setObjectName(QStringLiteral("deliverySending"));
            m_delivery->setToolTip(QString());
        } else if (state == 2) {
            m_delivery->setText(QStringLiteral("✓ 已送达"));
            m_delivery->setObjectName(QStringLiteral("deliveryDone"));
            m_delivery->setToolTip(QString());
        } else if (state == 3) {
            m_delivery->setText(QStringLiteral("发送失败 · 点击重试"));
            m_delivery->setObjectName(QStringLiteral("deliveryFailed"));
            m_delivery->setToolTip(QStringLiteral("点击重新发送"));
        }
        m_delivery->style()->polish(m_delivery);
        m_delivery->update();
    }

    void setProgress(qint64 done, qint64 total)
    {
        if (!m_progress) {
            return;
        }
        m_progress->setMaximum(total > 0 ? int(total) : 100);
        m_progress->setValue(int(done));
        if (m_status) {
            m_status->setText(total > 0
                                  ? QStringLiteral("传输中 %1%").arg(int(done * 100 / total))
                                  : QStringLiteral("传输中…"));
        }
    }

    void setFileFinished(const QString &path)
    {
        if (m_status) {
            m_status->setText(QStringLiteral("已完成 · 点击打开目录"));
            m_status->setObjectName(QStringLiteral("fileDone"));
            m_status->setToolTip(path);
            connect(m_status, &QLabel::linkHovered, this, [](const QString &) {});
        }
        if (m_progress) {
            m_progress->hide();
        }
    }

signals:
    void imageClicked(const QString &path);
    void openDirectory(const QString &path);
    void retryRequested(const QString &mid);

private:
    void buildImage(QVBoxLayout *body)
    {
        QPixmap pm(m_msg.extra);
        if (!pm.isNull()) {
            QPixmap scaled = pm.scaled(QSize(260, 190), Qt::KeepAspectRatio,
                                       Qt::SmoothTransformation);
            ClickableImage *image = new ClickableImage(this);
            image->setObjectName(QStringLiteral("imageBubble"));
            image->setPixmap(scaled);
            image->setToolTip(QStringLiteral("点击查看大图"));
            connect(image, &ClickableImage::clicked, this,
                    [this]() { emit imageClicked(m_msg.extra); });
            body->addWidget(image, 0, m_msg.self ? Qt::AlignRight : Qt::AlignLeft);
        } else {
            QLabel *fallback = new QLabel(QStringLiteral("[图片文件不可用]"), this);
            fallback->setObjectName(QStringLiteral("bubbleOther"));
            body->addWidget(fallback);
        }
    }

    void buildFile(QVBoxLayout *body)
    {
        QFrame *card = new QFrame(this);
        card->setObjectName(QStringLiteral("fileCard"));
        QVBoxLayout *cv = new QVBoxLayout(card);
        cv->setContentsMargins(10, 8, 10, 8);
        cv->setSpacing(5);

        QLabel *name = new QLabel(elide(m_msg.text, font(), 200), card);
        name->setObjectName(QStringLiteral("fileName"));
        cv->addWidget(name);
        QLabel *meta = new QLabel(humanSize(m_msg.fileSize), card);
        meta->setObjectName(QStringLiteral("fileMeta"));
        cv->addWidget(meta);
        m_progress = new QProgressBar(card);
        m_progress->setObjectName(QStringLiteral("fileProgress"));
        m_progress->setFixedHeight(6);
        m_progress->setTextVisible(false);
        m_progress->setRange(0, 100);
        m_progress->setValue(0);
        cv->addWidget(m_progress);
        m_status = new QLabel(QStringLiteral("等待接收…"), card);
        m_status->setObjectName(QStringLiteral("fileMeta"));
        m_status->setStyleSheet(QStringLiteral("cursor:pointer;"));
        cv->addWidget(m_status);
        body->addWidget(card, 0, m_msg.self ? Qt::AlignRight : Qt::AlignLeft);
    }

    StoredMessage m_msg;
    QProgressBar *m_progress = nullptr;
    QLabel *m_status = nullptr;
    ClickableLabel *m_delivery = nullptr;
    int m_state = 0;
};

} // namespace

LanChatWindow::LanChatWindow(QWidget *parent)
    : QMainWindow(parent),
      m_peer(new LanPeer(this)),
      m_store(new MessageStore(this)),
      m_listWidget(nullptr),
      m_msgList(nullptr),
      m_editor(nullptr),
      m_search(nullptr),
      m_title(nullptr),
      m_subtitle(nullptr),
      m_navBadge(nullptr),
      m_navMessages(nullptr),
      m_navContacts(nullptr),
      m_tabMessages(nullptr),
      m_tabContacts(nullptr),
      m_sendButton(nullptr),
      m_statusBar(nullptr),
      m_listPane(nullptr)
{
    QFile style(QStringLiteral(":/theme.qss"));
    if (style.open(QIODevice::ReadOnly)) {
        qApp->setStyleSheet(QString::fromUtf8(style.readAll()));
    }

    m_nickname = m_peer->nickname();
    const QString dbPath = QDir::homePath() + QStringLiteral("/LANChat/messages.db");
    QDir().mkpath(QFileInfo(dbPath).absolutePath());
    m_store->open(dbPath);

    // 恢复历史联系人，使离线好友在重启后仍保留在通讯录
    {
        QSettings settings(QStringLiteral("LANChat"), QStringLiteral("LANChat"));
        const QVariantList saved = settings.value(QStringLiteral("knownPeers")).toList();
        for (const QVariant &v : saved) {
            const QStringList parts = v.toStringList();
            if (parts.size() < 4 || parts.at(0).isEmpty()) {
                continue;
            }
            LanPeerInfo info;
            info.uuid = parts.at(0);
            info.name = parts.at(1);
            info.ip = parts.at(2);
            info.color = parts.at(3);
            info.lastSeen = parts.size() > 4 ? parts.at(4).toLongLong() : 0;
            info.sameRoom = parts.size() > 5 ? parts.at(5) != QStringLiteral("0") : true;
            info.signature = parts.size() > 6 ? parts.at(6) : QString();
            info.presence = parts.size() > 7 ? parts.at(7).toInt() : 0;
            m_knownPeers.insert(info.uuid, info);
            ensureSession(info.uuid, info.name, info.ip, info.color);
        }
    }
    ensureSession(QString(), QStringLiteral("群聊"), QString(), QStringLiteral("#07C160"));
    setupUi();

    connect(m_peer, &LanPeer::peersChanged, this, &LanChatWindow::onPeersChanged);
    connect(m_peer, &LanPeer::messageReceived, this, &LanChatWindow::onMessageReceived);
    connect(m_peer, &LanPeer::imageReceived, this, &LanChatWindow::onImageReceived);
    connect(m_peer, &LanPeer::statusChanged, this, &LanChatWindow::onStatusChanged);
    connect(m_peer, &LanPeer::fileOffered, this, &LanChatWindow::onFileOffered);
    connect(m_peer, &LanPeer::fileProgress, this, &LanChatWindow::onFileProgress);
    connect(m_peer, &LanPeer::fileReceived, this, &LanChatWindow::onFileReceived);
    connect(m_peer, &LanPeer::fileRejected, this, &LanChatWindow::onFileRejected);
    connect(m_peer, &LanPeer::fileSent, this, &LanChatWindow::onFileSent);
    connect(m_peer, &LanPeer::messageDelivered, this, &LanChatWindow::onMessageDelivered);
    connect(m_peer, &LanPeer::messageFailed, this, &LanChatWindow::onMessageFailed);
    connect(m_peer, &LanPeer::messageResent, this, &LanChatWindow::onMessageResent);

    QSettings settings(QStringLiteral("LANChat"), QStringLiteral("LANChat"));
    m_peer->setRoomPassword(settings.value(QStringLiteral("roomPassword")).toString());
    // 恢复个人资料：昵称、签名、状态、头像色
    if (settings.contains(QStringLiteral("profileNickname"))) {
        m_nickname = settings.value(QStringLiteral("profileNickname")).toString();
        if (m_nickname.isEmpty()) {
            m_nickname = m_peer->nickname();
        }
    }
    m_peer->setProfile(m_nickname,
                       settings.value(QStringLiteral("profileSignature")).toString(),
                       settings.value(QStringLiteral("profilePresence"), 0).toInt(),
                       settings.value(QStringLiteral("profileColor")).toString());
    m_peer->start(m_nickname);
    loadHistory(m_target);
    updateTitle();

    QDesktopWidget desk;
    QRect screen = desk.availableGeometry(this);
    move((screen.width() - width()) / 2, (screen.height() - height()) / 2);
}

LanChatWindow::~LanChatWindow()
{
}

void LanChatWindow::setupUi()
{
    setWindowTitle(QStringLiteral("LANChat · 局域网聊天"));
    resize(1100, 740);
    setMinimumSize(640, 480);

    QWidget *central = new QWidget(this);
    setCentralWidget(central);
    QHBoxLayout *root = new QHBoxLayout(central);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    QFrame *nav = new QFrame(central);
    nav->setObjectName(QStringLiteral("navBar"));
    nav->setFixedWidth(60);
    QVBoxLayout *navLayout = new QVBoxLayout(nav);
    navLayout->setContentsMargins(6, 14, 6, 12);
    navLayout->setSpacing(10);

    QPushButton *avatarBtn = new QPushButton(icon(QStringLiteral("default_head_icon")),
                                             QString(), nav);
    avatarBtn->setObjectName(QStringLiteral("navButton"));
    avatarBtn->setIconSize(QSize(34, 34));
    avatarBtn->setToolTip(QStringLiteral("我的资料"));
    avatarBtn->setAccessibleName(QStringLiteral("我的资料"));
    connect(avatarBtn, &QPushButton::clicked, this, &LanChatWindow::onProfileClicked);
    navLayout->addWidget(avatarBtn, 0, Qt::AlignHCenter);

    QWidget *msgWrap = new QWidget(nav);
    msgWrap->setFixedSize(44, 44);
    m_navMessages = new QPushButton(icon(QStringLiteral("chat")), QString(), msgWrap);
    m_navMessages->setObjectName(QStringLiteral("navButton"));
    m_navMessages->setCheckable(true);
    m_navMessages->setChecked(true);
    m_navMessages->setIconSize(QSize(24, 24));
    m_navMessages->setToolTip(QStringLiteral("消息"));
    m_navMessages->setAccessibleName(QStringLiteral("消息"));
    m_navMessages->setGeometry(0, 0, 44, 44);
    connect(m_navMessages, &QPushButton::clicked, this, &LanChatWindow::onNavMessagesClicked);
    m_navBadge = new QLabel(msgWrap);
    m_navBadge->setObjectName(QStringLiteral("navBadge"));
    m_navBadge->setAlignment(Qt::AlignCenter);
    m_navBadge->setGeometry(27, 1, 17, 17);
    m_navBadge->hide();
    navLayout->addWidget(msgWrap, 0, Qt::AlignHCenter);

    m_navContacts = new QPushButton(icon(QStringLiteral("contact")), QString(), nav);
    m_navContacts->setObjectName(QStringLiteral("navButton"));
    m_navContacts->setCheckable(true);
    m_navContacts->setIconSize(QSize(24, 24));
    m_navContacts->setToolTip(QStringLiteral("通讯录"));
    m_navContacts->setAccessibleName(QStringLiteral("通讯录"));
    connect(m_navContacts, &QPushButton::clicked, this, &LanChatWindow::onNavContactsClicked);
    navLayout->addWidget(m_navContacts, 0, Qt::AlignHCenter);
    navLayout->addStretch(1);

    QPushButton *moreBtn = new QPushButton(icon(QStringLiteral("settings")), QString(), nav);
    moreBtn->setObjectName(QStringLiteral("navButton"));
    moreBtn->setIconSize(QSize(22, 22));
    moreBtn->setToolTip(QStringLiteral("更多"));
    moreBtn->setAccessibleName(QStringLiteral("更多"));
    connect(moreBtn, &QPushButton::clicked, this, &LanChatWindow::onMoreClicked);
    navLayout->addWidget(moreBtn, 0, Qt::AlignHCenter);
    root->addWidget(nav);

    m_listPane = new QWidget(central);
    m_listPane->setObjectName(QStringLiteral("peerPane"));
    m_listPane->setFixedWidth(280);
    QVBoxLayout *listLayout = new QVBoxLayout(m_listPane);
    listLayout->setContentsMargins(0, 0, 0, 0);
    listLayout->setSpacing(0);

    QFrame *searchBar = new QFrame(m_listPane);
    searchBar->setObjectName(QStringLiteral("searchBar"));
    QHBoxLayout *searchRow = new QHBoxLayout(searchBar);
    searchRow->setContentsMargins(12, 10, 12, 10);
    searchRow->setSpacing(6);
    QLabel *searchIcon = new QLabel(searchBar);
    searchIcon->setPixmap(icon(QStringLiteral("search")).pixmap(16, 16));
    m_search = new QLineEdit(searchBar);
    m_search->setPlaceholderText(QStringLiteral("搜索"));
    m_search->setAccessibleName(QStringLiteral("搜索用户或会话"));
    connect(m_search, &QLineEdit::textChanged, this, &LanChatWindow::onSearchChanged);
    searchRow->addWidget(searchIcon);
    searchRow->addWidget(m_search, 1);
    listLayout->addWidget(searchBar);

    QFrame *tabBar = new QFrame(m_listPane);
    tabBar->setObjectName(QStringLiteral("tabBar"));
    QHBoxLayout *tabRow = new QHBoxLayout(tabBar);
    tabRow->setContentsMargins(12, 0, 12, 0);
    tabRow->setSpacing(18);
    m_tabMessages = new QPushButton(QStringLiteral("消息"), tabBar);
    m_tabMessages->setObjectName(QStringLiteral("tabButton"));
    m_tabMessages->setCheckable(true);
    m_tabMessages->setChecked(true);
    m_tabContacts = new QPushButton(QStringLiteral("通讯录"), tabBar);
    m_tabContacts->setObjectName(QStringLiteral("tabButton"));
    m_tabContacts->setCheckable(true);
    connect(m_tabMessages, &QPushButton::clicked, this, &LanChatWindow::onTabMessagesClicked);
    connect(m_tabContacts, &QPushButton::clicked, this, &LanChatWindow::onTabContactsClicked);
    tabRow->addWidget(m_tabMessages);
    tabRow->addWidget(m_tabContacts);
    tabRow->addStretch(1);
    listLayout->addWidget(tabBar);

    m_listWidget = new QListWidget(m_listPane);
    m_listWidget->setObjectName(QStringLiteral("mainList"));
    m_listWidget->setAccessibleName(QStringLiteral("会话与联系人列表"));
    m_listWidget->setSpacing(0);
    m_listWidget->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_listWidget, &QListWidget::itemClicked, this, &LanChatWindow::onPeerClicked);
    connect(m_listWidget, &QListWidget::customContextMenuRequested,
            this, &LanChatWindow::onPeerContextMenu);
    listLayout->addWidget(m_listWidget, 1);
    root->addWidget(m_listPane);

    QWidget *chat = new QWidget(central);
    chat->setObjectName(QStringLiteral("chatPane"));
    QVBoxLayout *chatLayout = new QVBoxLayout(chat);
    chatLayout->setContentsMargins(0, 0, 0, 0);
    chatLayout->setSpacing(0);

    QFrame *header = new QFrame(chat);
    header->setObjectName(QStringLiteral("chatHeader"));
    QHBoxLayout *headerRow = new QHBoxLayout(header);
    headerRow->setContentsMargins(20, 14, 16, 14);
    headerRow->setSpacing(10);
    QVBoxLayout *titles = new QVBoxLayout;
    titles->setSpacing(2);
    m_title = new QLabel(header);
    m_title->setObjectName(QStringLiteral("sectionTitle"));
    m_subtitle = new QLabel(header);
    m_subtitle->setObjectName(QStringLiteral("subtle"));
    titles->addWidget(m_title);
    titles->addWidget(m_subtitle);
    QPushButton *moreChatBtn = new QPushButton(QStringLiteral("···"), header);
    moreChatBtn->setObjectName(QStringLiteral("iconButton"));
    moreChatBtn->setToolTip(QStringLiteral("会话更多操作"));
    moreChatBtn->setAccessibleName(QStringLiteral("会话更多操作"));
    connect(moreChatBtn, &QPushButton::clicked, this, &LanChatWindow::onMoreClicked);
    headerRow->addLayout(titles, 1);
    headerRow->addWidget(moreChatBtn);
    chatLayout->addWidget(header);

    m_msgList = new QListWidget(chat);
    m_msgList->setObjectName(QStringLiteral("msgList"));
    m_msgList->setAccessibleName(QStringLiteral("消息记录"));
    m_msgList->setSelectionMode(QAbstractItemView::NoSelection);
    m_msgList->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    m_msgList->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_msgList, &QListWidget::customContextMenuRequested,
            this, &LanChatWindow::onMessageContextMenu);
    chatLayout->addWidget(m_msgList, 1);

    QFrame *composer = new QFrame(chat);
    composer->setObjectName(QStringLiteral("composer"));
    QVBoxLayout *composerLayout = new QVBoxLayout(composer);
    composerLayout->setContentsMargins(10, 6, 10, 10);
    composerLayout->setSpacing(4);

    QHBoxLayout *toolRow = new QHBoxLayout;
    toolRow->setSpacing(4);
    auto addTool = [this, composer, toolRow](const QString &name, const QString &tip,
                                             void (LanChatWindow::*slot)()) {
        QPushButton *btn = new QPushButton(icon(name), QString(), composer);
        btn->setObjectName(QStringLiteral("toolButton"));
        btn->setIconSize(QSize(20, 20));
        btn->setToolTip(tip);
        btn->setAccessibleName(tip);
        connect(btn, &QPushButton::clicked, this, slot);
        toolRow->addWidget(btn);
    };
    addTool(QStringLiteral("emoji"), QStringLiteral("表情"),
            &LanChatWindow::onEmojiClicked);
    addTool(QStringLiteral("picture"), QStringLiteral("发送图片"),
            &LanChatWindow::onPictureClicked);
    addTool(QStringLiteral("file"), QStringLiteral("发送文件"),
            &LanChatWindow::onFileClicked);
    toolRow->addStretch(1);
    QLabel *hint = new QLabel(QStringLiteral("Enter 发送 · Shift+Enter 换行"), composer);
    hint->setObjectName(QStringLiteral("subtle"));
    toolRow->addWidget(hint);
    composerLayout->addLayout(toolRow);

    m_editor = new QTextEdit(composer);
    m_editor->setObjectName(QStringLiteral("editor"));
    m_editor->setPlaceholderText(QStringLiteral("输入消息…"));
    m_editor->setAccessibleName(QStringLiteral("消息输入框"));
    m_editor->setFixedHeight(62);
    m_editor->installEventFilter(this);
    connect(m_editor, &QTextEdit::textChanged, this, &LanChatWindow::onEditorTextChanged);
    composerLayout->addWidget(m_editor);

    QHBoxLayout *sendRow = new QHBoxLayout;
    sendRow->setContentsMargins(0, 0, 0, 0);
    sendRow->addStretch(1);
    m_sendButton = new QPushButton(QStringLiteral("发送"), composer);
    m_sendButton->setObjectName(QStringLiteral("primaryButton"));
    m_sendButton->setToolTip(QStringLiteral("发送消息 (Enter)"));
    m_sendButton->setAccessibleName(QStringLiteral("发送消息"));
    m_sendButton->setEnabled(false);
    connect(m_sendButton, &QPushButton::clicked, this, &LanChatWindow::onSendClicked);
    sendRow->addWidget(m_sendButton);
    composerLayout->addLayout(sendRow);
    chatLayout->addWidget(composer);
    root->addWidget(chat, 1);

    m_statusBar = new QStatusBar(this);
    setStatusBar(m_statusBar);
    m_statusBar->showMessage(QStringLiteral("正在发现同网段用户…"));

    QShortcut *searchShortcut = new QShortcut(QKeySequence(QStringLiteral("Ctrl+F")), this);
    connect(searchShortcut, &QShortcut::activated, [this]() { m_search->setFocus(); });
    QShortcut *escapeShortcut = new QShortcut(QKeySequence(QStringLiteral("Esc")), this);
    connect(escapeShortcut, &QShortcut::activated, [this]() { m_search->clear(); });

    refreshList();
}

void LanChatWindow::ensureSession(const QString &uuid, const QString &name,
                                  const QString &ip, const QString &color)
{
    if (m_sessions.contains(uuid)) {
        ChatSession &s = m_sessions[uuid];
        if (!name.isEmpty() && s.name != name) {
            s.name = name;
        }
        if (!ip.isEmpty()) {
            s.ip = ip;
        }
        if (!color.isEmpty()) {
            s.color = color;
        }
        return;
    }
    ChatSession s;
    s.uuid = uuid;
    s.name = name;
    s.ip = ip;
    s.color = color.isEmpty() ? QStringLiteral("#0A84FF") : color;
    m_sessions.insert(uuid, s);
}

void LanChatWindow::touchSession(const QString &uuid, const QString &text, qint64 ts)
{
    ensureSession(uuid, QString(), QString(), QString());
    ChatSession &s = m_sessions[uuid];
    s.lastText = text;
    s.lastTs = ts > 0 ? ts : QDateTime::currentMSecsSinceEpoch();
}

void LanChatWindow::refreshList()
{
    if (!m_listWidget) {
        return;
    }
    m_listWidget->clear();
    const QString keyword = m_search->text().trimmed();
    if (m_tab == TabMessages) {
        refreshMessageList(keyword);
    } else {
        refreshContactList(keyword);
    }
}

void LanChatWindow::refreshMessageList(const QString &keyword)
{
    QList<ChatSession> sessions = m_sessions.values();
    std::sort(sessions.begin(), sessions.end(),
              [](const ChatSession &a, const ChatSession &b) {
                  if (a.lastTs != b.lastTs) {
                      return a.lastTs > b.lastTs;
                  }
                  return a.uuid.isEmpty() && !b.uuid.isEmpty();
              });

    for (const ChatSession &s : sessions) {
        if (!keyword.isEmpty() && !s.name.contains(keyword, Qt::CaseInsensitive)) {
            continue;
        }
        QString summary = s.lastText.isEmpty() ? QStringLiteral("暂无消息") : s.lastText;
        QListWidgetItem *item = new QListWidgetItem(m_listWidget);
        item->setData(Qt::UserRole, s.uuid);
        item->setSizeHint(QSize(240, 58));
        ConversationItemWidget *widget = new ConversationItemWidget(
            s.name, summary, formatClock(s.lastTs), s.color,
            m_unread.value(s.uuid, 0), m_listWidget);
        m_listWidget->setItemWidget(item, widget);
        if (s.uuid == m_target) {
            m_listWidget->setCurrentItem(item);
        }
    }
}

void LanChatWindow::refreshContactList(const QString &keyword)
{
    // 当前在线的 uuid 集合，用于把联系人分为在线 / 离线
    QSet<QString> online;
    QMap<QString, LanPeerInfo> onlineInfo;
    for (const LanPeerInfo &info : m_peers) {
        online.insert(info.uuid);
        onlineInfo.insert(info.uuid, info);
    }

    auto addSection = [this](const QString &title, int count) {
        QListWidgetItem *header = new QListWidgetItem(m_listWidget);
        header->setSizeHint(QSize(240, 30));
        header->setFlags(Qt::NoItemFlags); // 分组标题不可点击、不可选中
        m_listWidget->setItemWidget(header, new SectionHeaderWidget(title, count,
                                                                    m_listWidget));
    };
    auto addContact = [this](const QString &uuid, const QString &name,
                             const QString &sub, const QString &color, int state,
                             int presence = 0) {
        QListWidgetItem *item = new QListWidgetItem(m_listWidget);
        item->setData(Qt::UserRole, uuid);
        item->setSizeHint(QSize(240, 52));
        ContactItemWidget *widget = new ContactItemWidget(name, sub, color, state,
                                                          presence, m_listWidget);
        m_listWidget->setItemWidget(item, widget);
        if (uuid == m_target) {
            m_listWidget->setCurrentItem(item);
        }
    };
    // 有签名就显示签名，否则显示 IP；搜索时两者都可匹配
    auto contactSub = [](const LanPeerInfo &info) {
        return info.signature.isEmpty() ? info.ip : info.signature;
    };
    auto matches = [&keyword](const QString &name, const QString &sub) {
        return keyword.isEmpty() || name.contains(keyword, Qt::CaseInsensitive)
               || sub.contains(keyword, Qt::CaseInsensitive);
    };

    bool anyShown = false;

    // 1) 群聊固定置顶，单独分组
    if (matches(QStringLiteral("群聊"), QStringLiteral("广播"))) {
        addSection(QStringLiteral("群聊"), 1);
        addContact(QString(), QStringLiteral("群聊"), QStringLiteral("向整个网段广播"),
                   QStringLiteral("#07C160"), 0);
        anyShown = true;
    }

    // 2) 在线且房间口令一致
    QList<LanPeerInfo> onlineSame, onlineOther;
    for (const LanPeerInfo &info : m_peers) {
        if (!matches(info.name, contactSub(info))) {
            continue;
        }
        if (info.sameRoom) {
            onlineSame.append(info);
        } else {
            onlineOther.append(info);
        }
    }
    auto byName = [](const LanPeerInfo &a, const LanPeerInfo &b) {
        return a.name.localeAwareCompare(b.name) < 0;
    };
    std::sort(onlineSame.begin(), onlineSame.end(), byName);
    std::sort(onlineOther.begin(), onlineOther.end(), byName);
    if (!onlineSame.isEmpty()) {
        addSection(QStringLiteral("在线"), onlineSame.size());
        for (const LanPeerInfo &info : onlineSame) {
            addContact(info.uuid, info.name, contactSub(info), info.color, 0,
                       info.presence);
        }
        anyShown = true;
    }

    // 3) 在线但口令不匹配：仍是在线用户，只是进不了同一房间
    if (!onlineOther.isEmpty()) {
        addSection(QStringLiteral("房间口令不匹配"), onlineOther.size());
        for (const LanPeerInfo &info : onlineOther) {
            addContact(info.uuid, info.name, QStringLiteral("在线 · 口令不一致"),
                       info.color, 2);
        }
        anyShown = true;
    }

    // 4) 离线联系人：从已知集合中取当前不在线的，按最后在线时间倒序
    QList<LanPeerInfo> offline;
    for (auto it = m_knownPeers.constBegin(); it != m_knownPeers.constEnd(); ++it) {
        if (online.contains(it.key())) {
            continue;
        }
        const LanPeerInfo &info = it.value();
        const QString sub = info.lastSeen > 0
            ? QStringLiteral("最后在线 %1").arg(formatClock(info.lastSeen))
            : QStringLiteral("离线");
        if (matches(info.name, sub)) {
            offline.append(info);
        }
    }
    std::sort(offline.begin(), offline.end(),
              [](const LanPeerInfo &a, const LanPeerInfo &b) {
                  if (a.lastSeen != b.lastSeen) {
                      return a.lastSeen > b.lastSeen;
                  }
                  return a.name.localeAwareCompare(b.name) < 0;
              });
    if (!offline.isEmpty()) {
        addSection(QStringLiteral("离线"), offline.size());
        for (const LanPeerInfo &info : offline) {
            const QString sub = info.lastSeen > 0
                ? QStringLiteral("最后在线 %1").arg(formatClock(info.lastSeen))
                : QStringLiteral("离线");
            const QString color = info.color.isEmpty() ? colorForUuid(info.uuid)
                                                       : info.color;
            addContact(info.uuid, info.name, sub, color, 1);
        }
        anyShown = true;
    }

    if (!anyShown) {
        QListWidgetItem *empty = new QListWidgetItem(QStringLiteral("没有匹配的联系人"),
                                                     m_listWidget);
        empty->setFlags(Qt::NoItemFlags);
        empty->setTextAlignment(Qt::AlignHCenter);
        empty->setSizeHint(QSize(240, 52));
    }
}

void LanChatWindow::loadHistory(const QString &uuid)
{
    if (!m_store || !m_store->isOpen() || m_loadedSessions.contains(uuid)) {
        return;
    }
    m_loadedSessions.insert(uuid);
    m_msgList->clear();
    m_msgItems.clear();
    m_sessions[uuid].dividerTs = 0;
    const QList<StoredMessage> history = m_store->loadSession(uuid, 300);
    for (StoredMessage msg : history) {
        // 重启后重传队列已丢失，未确认消息标记为失败，允许手动重试
        if (msg.state == 1 && !msg.mid.isEmpty()) {
            msg.state = 3;
            msg.failed = true;
            m_store->updateState(msg.mid, 3);
        }
        const bool showName = uuid.isEmpty() && msg.kind != QStringLiteral("system")
                              && !msg.self;
        addMessage(msg, showName, msg.self ? QStringLiteral("#0A84FF") : QString(), false);
    }
    m_msgList->scrollToBottom();
}

void LanChatWindow::onPeersChanged(const QList<LanPeerInfo> &peers)
{
    m_peers = peers;
    for (const LanPeerInfo &info : peers) {
        ensureSession(info.uuid, info.name, info.ip, info.color);
        // 记住每个见过的人，含最后 IP、颜色、房间归属；离线后仍保留
        LanPeerInfo known = m_knownPeers.value(info.uuid);
        known = info;
        m_knownPeers.insert(info.uuid, known);
    }
    refreshList();
    updateTitle();
}

void LanChatWindow::onStatusChanged(const QString &status, bool warning)
{
    m_statusBar->showMessage(status);
    if (warning) {
        StoredMessage msg;
        msg.kind = QStringLiteral("system");
        msg.text = status;
        addMessage(msg, false, QString(), false);
    }
}

void LanChatWindow::onSearchChanged(const QString &)
{
    refreshList();
}

void LanChatWindow::onPeerClicked(QListWidgetItem *item)
{
    if (!item || !(item->flags() & Qt::ItemIsSelectable)) {
        return; // 分组标题不可点击
    }
    const QString uuid = item->data(Qt::UserRole).toString();
    // 在通讯录点联系人，直接切到「消息」并打开会话，不再停留在列表页
    if (m_tab == TabContacts) {
        switchTab(TabMessages);
    }
    setTarget(uuid);
}

void LanChatWindow::switchTab(ListTab tab)
{
    m_tab = tab;
    const bool messages = (tab == TabMessages);
    m_navMessages->setChecked(messages);
    m_navContacts->setChecked(!messages);
    m_tabMessages->setChecked(messages);
    m_tabContacts->setChecked(!messages);
    refreshList();
}

void LanChatWindow::onNavMessagesClicked() { switchTab(TabMessages); }
void LanChatWindow::onNavContactsClicked() { switchTab(TabContacts); }
void LanChatWindow::onTabMessagesClicked() { switchTab(TabMessages); }
void LanChatWindow::onTabContactsClicked() { switchTab(TabContacts); }

void LanChatWindow::setTarget(const QString &uuid)
{
    m_target = uuid;
    m_unread.remove(uuid);
    updateNavBadge();
    loadHistory(uuid);
    refreshList();
    updateTitle();
}

void LanChatWindow::updateTitle()
{
    const QString secure = m_peer->encrypted() ? QStringLiteral(" · 已加密") : QString();
    if (m_target.isEmpty()) {
        m_title->setText(QStringLiteral("群聊"));
        m_subtitle->setText(QStringLiteral("消息广播到 %1 网段的所有在线用户%2")
                            .arg(m_peer->localAddress(), secure));
        return;
    }
    LanPeerInfo info = m_peer->peerByUuid(m_target);
    if (!info.isValid()) {
        info = m_knownPeers.value(m_target);
    }
    m_title->setText(info.name.isEmpty() ? QStringLiteral("用户离线") : info.name);
    if (info.isValid() && !info.sameRoom) {
        m_subtitle->setText(QStringLiteral("对方房间口令不同，消息无法送达"));
    } else if (info.isValid()) {
        const QString pres = LanPeerInfo::presenceText(info.presence);
        if (!info.signature.isEmpty()) {
            m_subtitle->setText(QStringLiteral("%1 · %2 · %3:%4%5")
                                .arg(pres, info.signature)
                                .arg(info.ip).arg(info.port).arg(secure));
        } else {
            m_subtitle->setText(QStringLiteral("%1 · %2:%3%4")
                                .arg(pres).arg(info.ip).arg(info.port).arg(secure));
        }
    } else {
        m_subtitle->setText(QStringLiteral("对方已离线，消息可能无法送达"));
    }
}

void LanChatWindow::updateNavBadge()
{
    if (!m_navBadge) {
        return;
    }
    int total = 0;
    for (int n : m_unread.values()) {
        total += n;
    }
    if (total > 0) {
        m_navBadge->setText(total > 99 ? QStringLiteral("99+") : QString::number(total));
        m_navBadge->show();
    } else {
        m_navBadge->hide();
    }
}

void LanChatWindow::addTimeDivider(qint64 ts)
{
    if (ts <= 0) {
        return;
    }
    QListWidgetItem *item = new QListWidgetItem(m_msgList);
    item->setSizeHint(QSize(20, 30));
    item->setFlags(Qt::NoItemFlags);
    QLabel *label = new QLabel(formatDivider(ts), m_msgList);
    label->setObjectName(QStringLiteral("timeDivider"));
    label->setAlignment(Qt::AlignCenter);
    m_msgList->setItemWidget(item, label);
}

void LanChatWindow::addMessage(const StoredMessage &msg, bool showName,
                               const QString &avatarColor, bool persist)
{
    const QString session = m_target;
    if (msg.kind != QStringLiteral("system") && msg.ts > 0) {
        ChatSession &s = m_sessions[session];
        if (s.dividerTs == 0 || msg.ts - s.dividerTs > 3 * 60 * 1000) {
            s.dividerTs = msg.ts;
            addTimeDivider(msg.ts);
        }
    }

    QListWidgetItem *item = new QListWidgetItem(m_msgList);
    item->setData(Qt::UserRole, msg.text);
    item->setData(Qt::UserRole + 1, msg.token);
    BubbleWidget *widget = new BubbleWidget(msg, showName, avatarColor, m_msgList);
    connect(widget, &BubbleWidget::imageClicked, this, &LanChatWindow::showImageViewer);
    connect(widget, &BubbleWidget::openDirectory, this, [this](const QString &path) {
        QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(path).absolutePath()));
    });
    if (!msg.mid.isEmpty()) {
        const QString mid = msg.mid;
        connect(widget, &BubbleWidget::retryRequested, this, [this, mid, item]() {
            if (m_peer->resendMessage(mid) ||
                m_peer->resendText(mid, m_target, item->data(Qt::UserRole).toString())) {
                setMessageState(mid, 1);
            }
        });
        m_msgItems.insert(mid, item);
    }
    item->setSizeHint(widget->sizeHint());
    m_msgList->setItemWidget(item, widget);
    m_msgList->scrollToBottom();

    if (persist && m_store) {
        m_store->addMessage(session, msg);
    }
}

void LanChatWindow::onMessageReceived(const QString &fromUuid, const QString &fromName,
                                      const QString &text, bool group, qint64 ts)
{
    const QString key = group ? QString() : fromUuid;
    ensureSession(key, group ? QStringLiteral("群聊") : fromName,
                  QString(), group ? QStringLiteral("#07C160") : QString());
    const QString summary = group ? QStringLiteral("%1：%2").arg(fromName, text) : text;
    touchSession(key, summary, ts);

    StoredMessage msg;
    msg.kind = QStringLiteral("text");
    msg.text = text;
    msg.fromName = fromName;
    msg.ts = ts;

    if (key == m_target) {
        addMessage(msg, group, QString(), true);
    } else {
        if (m_store) {
            m_store->addMessage(key, msg);
        }
        m_unread[key] = m_unread.value(key, 0) + 1;
        updateNavBadge();
    }
    refreshList();
}

void LanChatWindow::onImageReceived(const QString &fromUuid, const QString &fromName,
                                    const QString &path, bool group, qint64 ts)
{
    const QString key = group ? QString() : fromUuid;
    ensureSession(key, group ? QStringLiteral("群聊") : fromName,
                  QString(), group ? QStringLiteral("#07C160") : QString());
    touchSession(key, QStringLiteral("[图片]"), ts);

    StoredMessage msg;
    msg.kind = QStringLiteral("image");
    msg.text = QStringLiteral("[图片]");
    msg.fromName = fromName;
    msg.extra = path;
    msg.ts = ts;

    if (key == m_target) {
        addMessage(msg, group, QString(), true);
    } else {
        if (m_store) {
            m_store->addMessage(key, msg);
        }
        m_unread[key] = m_unread.value(key, 0) + 1;
        updateNavBadge();
    }
    refreshList();
}

void LanChatWindow::onSendClicked()
{
    const QString text = m_editor->toPlainText().trimmed();
    if (text.isEmpty()) {
        return;
    }
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const QString mid = m_peer->sendMessage(m_target, text);
    touchSession(m_target, text, now);

    StoredMessage msg;
    msg.kind = QStringLiteral("text");
    msg.text = text;
    msg.fromName = m_nickname;
    msg.ts = now;
    msg.self = true;
    msg.mid = mid;
    msg.state = mid.isEmpty() ? 3 : 1; // 无 mid 表示对方离线，直接失败
    msg.failed = mid.isEmpty();
    addMessage(msg, false, QStringLiteral("#0A84FF"), true);

    m_editor->clear();
    m_sendButton->setEnabled(false);
    m_editor->setFocus();
    refreshList();
}

void LanChatWindow::setMessageState(const QString &mid, int state)
{
    if (mid.isEmpty()) {
        return;
    }
    if (m_store) {
        m_store->updateState(mid, state);
    }
    auto it = m_msgItems.constFind(mid);
    if (it == m_msgItems.constEnd()) {
        return; // 消息不在当前视图，状态已入库，切换会话时会加载
    }
    QListWidgetItem *item = it.value();
    if (!item) {
        return;
    }
    BubbleWidget *bubble = qobject_cast<BubbleWidget *>(m_msgList->itemWidget(item));
    if (bubble) {
        bubble->setDeliveryState(state);
    }
}

void LanChatWindow::onMessageDelivered(const QString &mid)
{
    setMessageState(mid, 2);
}

void LanChatWindow::onMessageFailed(const QString &mid)
{
    setMessageState(mid, 3);
}

void LanChatWindow::onMessageResent(const QString &mid)
{
    setMessageState(mid, 1);
}

void LanChatWindow::onEditorTextChanged()
{
    m_sendButton->setEnabled(!m_editor->toPlainText().trimmed().isEmpty());
}

bool LanChatWindow::eventFilter(QObject *obj, QEvent *event)
{
    if (obj == m_editor && event->type() == QEvent::KeyPress) {
        QKeyEvent *key = static_cast<QKeyEvent *>(event);
        if ((key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter) &&
            !(key->modifiers() & Qt::ShiftModifier) &&
            !(key->modifiers() & Qt::ControlModifier)) {
            onSendClicked();
            return true;
        }
    }
    return QMainWindow::eventFilter(obj, event);
}

void LanChatWindow::onProfileClicked()
{
    QDialog dialog(this);
    dialog.setWindowTitle(QStringLiteral("我的资料"));
    dialog.resize(420, 500);

    QVBoxLayout *root = new QVBoxLayout(&dialog);
    root->setContentsMargins(20, 18, 20, 16);
    root->setSpacing(12);

    // 头像预览 + 当前昵称
    QHBoxLayout *head = new QHBoxLayout;
    head->setSpacing(14);
    QLabel *avatar = new QLabel(initial(m_nickname), &dialog);
    avatar->setObjectName(QStringLiteral("profileAvatar"));
    avatar->setFixedSize(64, 64);
    avatar->setAlignment(Qt::AlignCenter);
    const char *palette[] = {
        "#0A84FF", "#07C160", "#FF9F0A", "#AF52DE",
        "#FF375F", "#5AC8FA", "#FF2D55", "#34C759"
    };
    auto applyAvatarColor = [avatar](const QString &color) {
        avatar->setStyleSheet(QStringLiteral("background:%1;").arg(color));
    };
    const QString savedColor = m_peer->selfColor().isEmpty()
                               ? colorForUuid(m_peer->selfUuid()) : m_peer->selfColor();
    applyAvatarColor(savedColor);

    QVBoxLayout *headInfo = new QVBoxLayout;
    headInfo->setSpacing(4);
    QLabel *headName = new QLabel(m_nickname, &dialog);
    headName->setObjectName(QStringLiteral("profileName"));
    QLabel *headPresence = new QLabel(
        LanPeerInfo::presenceText(m_peer->presence()), &dialog);
    headPresence->setObjectName(QStringLiteral("profilePresence"));
    headInfo->addWidget(headName);
    headInfo->addWidget(headPresence);
    headInfo->addStretch(1);
    head->addWidget(avatar);
    head->addLayout(headInfo, 1);
    root->addLayout(head);

    QFormLayout *form = new QFormLayout;
    form->setLabelAlignment(Qt::AlignRight);
    form->setHorizontalSpacing(12);
    form->setVerticalSpacing(10);

    QLineEdit *nameEdit = new QLineEdit(m_nickname, &dialog);
    nameEdit->setMaxLength(24);
    nameEdit->setPlaceholderText(QStringLiteral("昵称将广播给同网段用户"));
    form->addRow(QStringLiteral("昵称"), nameEdit);

    QLineEdit *sigEdit = new QLineEdit(m_peer->signature(), &dialog);
    sigEdit->setMaxLength(80);
    sigEdit->setPlaceholderText(QStringLiteral("一句话介绍自己"));
    form->addRow(QStringLiteral("签名"), sigEdit);

    QComboBox *presenceCombo = new QComboBox(&dialog);
    presenceCombo->addItem(QStringLiteral("在线"), 0);
    presenceCombo->addItem(QStringLiteral("忙碌"), 1);
    presenceCombo->addItem(QStringLiteral("离开"), 2);
    presenceCombo->setCurrentIndex(m_peer->presence());
    form->addRow(QStringLiteral("状态"), presenceCombo);

    // 头像颜色选择：色块按钮，选中态用边框标识
    QWidget *colorPane = new QWidget(&dialog);
    QHBoxLayout *colorRow = new QHBoxLayout(colorPane);
    colorRow->setContentsMargins(0, 0, 0, 0);
    colorRow->setSpacing(8);
    QButtonGroup *colorGroup = new QButtonGroup(&dialog);
    colorGroup->setExclusive(true);
    for (const char *hex : palette) {
        const QString color = QString::fromLatin1(hex);
        QPushButton *swatch = new QPushButton(colorPane);
        swatch->setObjectName(QStringLiteral("colorSwatch"));
        swatch->setCheckable(true);
        swatch->setChecked(color == savedColor);
        swatch->setFixedSize(26, 26);
        swatch->setStyleSheet(QStringLiteral(
            "#colorSwatch{background:%1;border-radius:5px;border:2px solid transparent;}"
            "#colorSwatch:checked{border:2px solid #1F2329;}"
            "#colorSwatch:hover{border:2px solid #646A73;}").arg(color));
        swatch->setToolTip(color);
        colorGroup->addButton(swatch);
        colorRow->addWidget(swatch);
    }
    colorRow->addStretch(1);
    form->addRow(QStringLiteral("头像色"), colorPane);
    root->addLayout(form);

    // 只读身份信息
    QFrame *infoBox = new QFrame(&dialog);
    infoBox->setObjectName(QStringLiteral("profileInfoBox"));
    QFormLayout *infoForm = new QFormLayout(infoBox);
    infoForm->setContentsMargins(12, 10, 12, 10);
    infoForm->setHorizontalSpacing(12);
    infoForm->setVerticalSpacing(6);
    auto readOnly = [infoForm, infoBox](const QString &label, const QString &value) {
        QLabel *v = new QLabel(value, infoBox);
        v->setObjectName(QStringLiteral("profileReadonly"));
        v->setTextInteractionFlags(Qt::TextSelectableByMouse);
        infoForm->addRow(label, v);
    };
    readOnly(QStringLiteral("本机 IP"), m_peer->localAddress());
    readOnly(QStringLiteral("端口"), QStringLiteral("45454 / 45455"));
    readOnly(QStringLiteral("身份 ID"), m_peer->selfUuid());
    readOnly(QStringLiteral("房间"), m_peer->encrypted()
             ? QStringLiteral("已加密（AES-256）") : QStringLiteral("开放房间"));
    // 启动时自动识别的网段清单（网卡 / CIDR / 广播地址）
    const QList<NetworkSegment> segs = m_peer->networkSegments();
    if (segs.isEmpty()) {
        readOnly(QStringLiteral("识别网段"), QStringLiteral("未发现有效网卡"));
    } else {
        for (int i = 0; i < segs.size(); ++i) {
            const NetworkSegment &seg = segs.at(i);
            const QString label = segs.size() == 1
                                      ? QStringLiteral("识别网段")
                                      : QStringLiteral("网段 %1").arg(i + 1);
            readOnly(label, QStringLiteral("%1 · %2")
                     .arg(seg.ifaceName, seg.cidr()));
        }
    }
    root->addWidget(infoBox);

    // 保存后同步头像预览
    connect(nameEdit, &QLineEdit::textChanged, [headName](const QString &t) {
        headName->setText(t.isEmpty() ? QStringLiteral("未命名") : t);
    });
    connect(colorGroup, static_cast<void (QButtonGroup::*)(QAbstractButton *)>(
                            &QButtonGroup::buttonClicked),
            [avatar, applyAvatarColor](QAbstractButton *btn) {
                applyAvatarColor(btn->toolTip());
            });
    connect(presenceCombo, static_cast<void (QComboBox::*)(int)>(
                               &QComboBox::currentIndexChanged),
            [headPresence](int idx) {
                headPresence->setText(LanPeerInfo::presenceText(idx));
            });

    root->addStretch(1);
    QHBoxLayout *buttons = new QHBoxLayout;
    buttons->addStretch(1);
    QPushButton *cancelBtn = new QPushButton(QStringLiteral("取消"), &dialog);
    QPushButton *saveBtn = new QPushButton(QStringLiteral("保存"), &dialog);
    saveBtn->setObjectName(QStringLiteral("primaryButton"));
    buttons->addWidget(cancelBtn);
    buttons->addWidget(saveBtn);
    root->addLayout(buttons);

    connect(cancelBtn, &QPushButton::clicked, &dialog, &QDialog::reject);
    connect(saveBtn, &QPushButton::clicked, &dialog, &QDialog::accept);

    if (dialog.exec() != QDialog::Accepted) {
        return;
    }

    QString name = nameEdit->text().trimmed();
    if (name.isEmpty()) {
        name = m_nickname;
    }
    QString color;
    if (QAbstractButton *checked = colorGroup->checkedButton()) {
        color = checked->toolTip();
    }
    m_nickname = name;
    m_peer->setProfile(m_nickname, sigEdit->text(), presenceCombo->currentIndex(), color);

    QSettings settings(QStringLiteral("LANChat"), QStringLiteral("LANChat"));
    settings.setValue(QStringLiteral("profileNickname"), m_nickname);
    settings.setValue(QStringLiteral("profileSignature"), m_peer->signature());
    settings.setValue(QStringLiteral("profilePresence"), m_peer->presence());
    settings.setValue(QStringLiteral("profileColor"), color);

    m_statusBar->showMessage(QStringLiteral("资料已更新并广播"));
    updateTitle();
}

void LanChatWindow::onRoomPasswordClicked()
{
    bool ok = false;
    const QString pwd = QInputDialog::getText(
        this, QStringLiteral("房间口令"),
        QStringLiteral("只有口令相同的用户才能互相通信。\n"
                       "留空则关闭加密，退回明文开放房间。"),
        QLineEdit::Password, m_peer->roomPassword(), &ok);
    if (!ok) {
        return;
    }
    m_peer->setRoomPassword(pwd);
    QSettings settings(QStringLiteral("LANChat"), QStringLiteral("LANChat"));
    settings.setValue(QStringLiteral("roomPassword"), pwd);
    updateTitle();
    refreshList();
}

void LanChatWindow::sendFileTo(const QString &uuid)
{
    if (uuid.isEmpty()) {
        StoredMessage tip;
        tip.kind = QStringLiteral("system");
        tip.text = QStringLiteral("群聊暂不支持发送文件，请先在通讯录选择一个用户");
        addMessage(tip, false, QString(), false);
        return;
    }
    const QString path = QFileDialog::getOpenFileName(this, QStringLiteral("选择要发送的文件"));
    if (path.isEmpty()) {
        return;
    }
    m_peer->sendFile(uuid, path);
}

void LanChatWindow::sendPictureTo(const QString &uuid)
{
    if (uuid.isEmpty()) {
        StoredMessage tip;
        tip.kind = QStringLiteral("system");
        tip.text = QStringLiteral("群聊暂不支持发送图片，请先在通讯录选择一个用户");
        addMessage(tip, false, QString(), false);
        return;
    }
    const QString path = QFileDialog::getOpenFileName(
        this, QStringLiteral("选择要发送的图片"), QString(),
        QStringLiteral("图片文件 (*.png *.jpg *.jpeg *.gif *.bmp *.webp)"));
    if (path.isEmpty()) {
        return;
    }
    m_peer->sendImage(uuid, path);
}

void LanChatWindow::onFileClicked()
{
    sendFileTo(m_target);
}

void LanChatWindow::onPictureClicked()
{
    sendPictureTo(m_target);
}

void LanChatWindow::onEmojiClicked()
{
    static const char *emojis[] = {
        "😀", "😄", "😊", "😍", "😂", "🤣", "😉", "😎",
        "👍", "👎", "👏", "🙏", "💪", "❤", "🔥", "🎉",
        "🚀", "💡", "✅", "❌", "😅", "😭", "🤝", "⏰"
    };

    QMenu menu(this);
    QWidget *panel = new QWidget(&menu);
    QGridLayout *grid = new QGridLayout(panel);
    grid->setContentsMargins(6, 6, 6, 6);
    grid->setSpacing(2);
    const int columns = 8;
    for (int i = 0; i < int(sizeof(emojis) / sizeof(emojis[0])); ++i) {
        const QString ch = QString::fromUtf8(emojis[i]);
        QPushButton *btn = new QPushButton(ch, panel);
        btn->setObjectName(QStringLiteral("toolButton"));
        btn->setToolTip(ch);
        btn->setFixedSize(34, 34);
        btn->setAccessibleName(QStringLiteral("插入表情 %1").arg(ch));
        connect(btn, &QPushButton::clicked, [this, &menu, ch]() {
            m_editor->insertPlainText(ch);
            m_editor->setFocus();
            menu.close();
        });
        grid->addWidget(btn, i / columns, i % columns);
    }
    QWidgetAction *action = new QWidgetAction(&menu);
    action->setDefaultWidget(panel);
    menu.addAction(action);

    QPushButton *btn = qobject_cast<QPushButton *>(sender());
    if (btn) {
        menu.exec(btn->mapToGlobal(QPoint(0, btn->height())));
    }
}

void LanChatWindow::onClearHistoryClicked()
{
    if (m_store) {
        m_store->clearSession(m_target);
    }
    m_msgList->clear();
    m_msgItems.clear();
    m_sessions[m_target].dividerTs = 0;
    m_loadedSessions.insert(m_target);
    StoredMessage tip;
    tip.kind = QStringLiteral("system");
    tip.text = QStringLiteral("已清空当前会话的聊天记录");
    addMessage(tip, false, QString(), true);
    touchSession(m_target, QString(), 0);
    refreshList();
}

void LanChatWindow::onPeerContextMenu(const QPoint &pos)
{
    QListWidgetItem *item = m_listWidget->itemAt(pos);
    if (!item || !(item->flags() & Qt::ItemIsSelectable)) {
        return; // 分组标题不弹菜单
    }
    const QString uuid = item->data(Qt::UserRole).toString();
    const bool isGroup = uuid.isEmpty();
    LanPeerInfo info = m_peer->peerByUuid(uuid);
    if (!info.isValid()) {
        info = m_knownPeers.value(uuid); // 离线联系人用最后已知信息
    }

    QMenu menu(this);
    QAction *chatAct = menu.addAction(QStringLiteral("打开会话"));
    QAction *fileAct = nullptr;
    QAction *copyAct = nullptr;
    if (!isGroup) {
        fileAct = menu.addAction(QStringLiteral("发送文件"));
        fileAct->setEnabled(info.isValid() && info.sameRoom); // 离线或异房间不可发送
        copyAct = menu.addAction(QStringLiteral("复制 IP 地址"));
        copyAct->setEnabled(!info.ip.isEmpty());
    }
    QAction *chosen = menu.exec(m_listWidget->viewport()->mapToGlobal(pos));

    if (chosen == chatAct) {
        if (m_tab == TabContacts) {
            switchTab(TabMessages);
        }
        setTarget(uuid);
    } else if (chosen == fileAct && fileAct->isEnabled()) {
        sendFileTo(uuid);
    } else if (chosen == copyAct && copyAct->isEnabled()) {
        qApp->clipboard()->setText(info.ip);
        m_statusBar->showMessage(QStringLiteral("已复制 IP：%1").arg(info.ip));
    }
}

void LanChatWindow::onMessageContextMenu(const QPoint &pos)
{
    QListWidgetItem *item = m_msgList->itemAt(pos);
    if (!item) {
        return;
    }
    const QString text = item->data(Qt::UserRole).toString();
    QMenu menu(this);
    QAction *copyAct = menu.addAction(QStringLiteral("复制文本"));
    copyAct->setEnabled(!text.isEmpty() && !text.startsWith(QStringLiteral("[")));
    QAction *deleteAct = menu.addAction(QStringLiteral("删除这条"));
    QAction *chosen = menu.exec(m_msgList->viewport()->mapToGlobal(pos));

    if (chosen == copyAct && !text.isEmpty()) {
        qApp->clipboard()->setText(text);
        m_statusBar->showMessage(QStringLiteral("已复制消息文本"));
    } else if (chosen == deleteAct) {
        for (auto it = m_msgItems.begin(); it != m_msgItems.end();) {
            if (it.value() == item) {
                it = m_msgItems.erase(it);
            } else {
                ++it;
            }
        }
        delete m_msgList->takeItem(m_msgList->row(item));
    }
}

void LanChatWindow::onMoreClicked()
{
    QMenu menu(this);
    QAction *profileAct = menu.addAction(QStringLiteral("我的资料"));
    QAction *roomAct = menu.addAction(m_peer->encrypted()
                                      ? QStringLiteral("房间口令（已加密）")
                                      : QStringLiteral("房间口令（未加密）"));
    QAction *clearAct = menu.addAction(QStringLiteral("清空当前会话"));
    menu.addSeparator();
    QAction *aboutAct = menu.addAction(QStringLiteral("关于 LANChat"));
    menu.addSeparator();
    QAction *quitAct = menu.addAction(QStringLiteral("退出"));
    QAction *chosen = menu.exec(QCursor::pos());

    if (chosen == profileAct) {
        onProfileClicked();
    } else if (chosen == roomAct) {
        onRoomPasswordClicked();
    } else if (chosen == clearAct) {
        onClearHistoryClicked();
    } else if (chosen == aboutAct) {
        QMessageBox::about(this, QStringLiteral("关于 LANChat"),
                           QStringLiteral("LANChat 是一款无需服务器的局域网聊天工具。\n"
                                          "通过 UDP 组播/广播发现同网段用户，私聊采用点对点 UDP，"
                                          "文件与图片传输使用 TCP 直连。\n\n"
                                          "聊天记录保存在本地 SQLite 数据库。"));
    } else if (chosen == quitAct) {
        close();
    }
}

void LanChatWindow::onFileSent(const QString &token, const QString &path,
                               const QString &kind)
{
    StoredMessage msg;
    msg.kind = kind == QStringLiteral("image") ? QStringLiteral("image")
                                               : QStringLiteral("file");
    msg.text = QFileInfo(path).fileName();
    msg.fromName = m_nickname;
    msg.ts = QDateTime::currentMSecsSinceEpoch();
    msg.self = true;
    msg.extra = path;
    msg.token = token;
    msg.fileSize = QFileInfo(path).size();
    addMessage(msg, false, QStringLiteral("#0A84FF"), true);
    m_fileNames.insert(token, msg.text);
    updateFileProgress(token, 0, msg.fileSize, false);
}

void LanChatWindow::updateFileProgress(const QString &token, qint64 done, qint64 total,
                                       bool finished, const QString &path)
{
    for (int i = 0; i < m_msgList->count(); ++i) {
        QListWidgetItem *item = m_msgList->item(i);
        if (item->data(Qt::UserRole + 1).toString() != token) {
            continue;
        }
        BubbleWidget *widget = qobject_cast<BubbleWidget *>(m_msgList->itemWidget(item));
        if (!widget) {
            continue;
        }
        if (finished) {
            widget->setFileFinished(path);
        } else {
            widget->setProgress(done, total);
        }
        break;
    }
}

void LanChatWindow::onFileOffered(const QString &fromUuid, const QString &fromName,
                                  const QString &fileName, qint64 size, const QString &token,
                                  const QString &kind)
{
    Q_UNUSED(fromUuid);
    Q_UNUSED(fromName);
    m_fileNames.insert(token, fileName);

    StoredMessage msg;
    msg.kind = kind == QStringLiteral("image") ? QStringLiteral("image")
                                               : QStringLiteral("file");
    msg.text = fileName;
    msg.fromName = fromName;
    msg.ts = QDateTime::currentMSecsSinceEpoch();
    msg.token = token;
    msg.fileSize = size;
    addMessage(msg, false, QString(), false);

    if (kind == QStringLiteral("image")) {
        m_peer->acceptFile(token);
    } else {
        QMessageBox::StandardButton answer = QMessageBox::question(
            this, QStringLiteral("收到文件"),
            QStringLiteral("%1 发来文件「%2」（%3），是否接收？")
                .arg(fromName, fileName, humanSize(size)),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::Yes);
        if (answer == QMessageBox::Yes) {
            m_peer->acceptFile(token);
        } else {
            m_peer->rejectFile(token);
        }
    }
}

void LanChatWindow::onFileProgress(const QString &token, qint64 done, qint64 total)
{
    updateFileProgress(token, done, total, false);
    if (total > 0) {
        m_statusBar->showMessage(QStringLiteral("文件 %1：%2%")
                                 .arg(m_fileNames.value(token, QStringLiteral("传输中")))
                                 .arg(int(done * 100 / total)));
    }
}

void LanChatWindow::onFileReceived(const QString &token, const QString &path)
{
    updateFileProgress(token, 0, 0, true, path);
    m_statusBar->showMessage(QStringLiteral("已保存文件：%1").arg(path));
}

void LanChatWindow::onFileRejected(const QString &token, const QString &reason)
{
    updateFileProgress(token, 0, 0, true);
    m_statusBar->showMessage(QStringLiteral("传输取消：%1").arg(reason));
    StoredMessage tip;
    tip.kind = QStringLiteral("system");
    tip.text = QStringLiteral("文件传输已取消：%1").arg(reason);
    addMessage(tip, false, QString(), false);
}

void LanChatWindow::showImageViewer(const QString &path)
{
    if (path.isEmpty() || !QFileInfo(path).exists()) {
        return;
    }
    QPixmap pm(path);
    if (pm.isNull()) {
        return;
    }
    QDialog dialog(this);
    dialog.setWindowTitle(QFileInfo(path).fileName());
    dialog.resize(pm.width() + 40, pm.height() + 80);
    QVBoxLayout *layout = new QVBoxLayout(&dialog);
    QLabel *view = new QLabel(&dialog);
    view->setPixmap(pm);
    view->setAlignment(Qt::AlignCenter);
    layout->addWidget(view, 1);
    QPushButton *saveBtn = new QPushButton(QStringLiteral("另存为…"), &dialog);
    connect(saveBtn, &QPushButton::clicked, [this, &dialog, path]() {
        const QString dest = QFileDialog::getSaveFileName(
            &dialog, QStringLiteral("另存图片"), QFileInfo(path).fileName(),
            QStringLiteral("图片文件 (*.png *.jpg *.jpeg *.gif *.bmp *.webp)"));
        if (!dest.isEmpty()) {
            QFile::copy(path, dest);
        }
    });
    layout->addWidget(saveBtn, 0, Qt::AlignRight);
    dialog.exec();
}

void LanChatWindow::resizeEvent(QResizeEvent *event)
{
    QMainWindow::resizeEvent(event);
    if (!m_listPane) {
        return;
    }
    const int w = width();
    m_listPane->setFixedWidth(w >= 1024 ? 280 : (w >= 768 ? 240 : 190));
}

void LanChatWindow::closeEvent(QCloseEvent *event)
{
    // 持久化已知联系人，离线好友跨重启保留（含最后在线时间与房间归属）
    QVariantList saved;
    for (auto it = m_knownPeers.constBegin(); it != m_knownPeers.constEnd(); ++it) {
        const LanPeerInfo &info = it.value();
        saved.append(QStringList{
            info.uuid, info.name, info.ip, info.color,
            QString::number(info.lastSeen),
            info.sameRoom ? QStringLiteral("1") : QStringLiteral("0"),
            info.signature, QString::number(info.presence)
        });
    }
    QSettings settings(QStringLiteral("LANChat"), QStringLiteral("LANChat"));
    settings.setValue(QStringLiteral("knownPeers"), saved);

    m_peer->stop();
    QMainWindow::closeEvent(event);
}

#include "lanchatwindow.moc"
