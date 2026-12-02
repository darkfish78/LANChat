#ifndef LANCHATWINDOW_H
#define LANCHATWINDOW_H

#include <QMainWindow>
#include <QListWidget>
#include "lanpeer.h"
#include "messagestore.h"

class QTextEdit;
class QLineEdit;
class QLabel;
class QPushButton;
class QStatusBar;
class QResizeEvent;
class QCloseEvent;
class QKeyEvent;
class QEvent;

// 一个会话的摘要信息（uuid 为空表示群聊）
struct ChatSession
{
    QString uuid;
    QString name;
    QString ip;
    QString color;
    QString lastText;
    qint64 lastTs = 0;
    qint64 dividerTs = 0;
};

class LanChatWindow : public QMainWindow
{
    Q_OBJECT

public:
    explicit LanChatWindow(QWidget *parent = nullptr);
    ~LanChatWindow();

private slots:
    void onPeersChanged(const QList<LanPeerInfo> &peers);
    void onMessageReceived(const QString &fromUuid, const QString &fromName,
                           const QString &text, bool group, qint64 ts);
    void onImageReceived(const QString &fromUuid, const QString &fromName,
                         const QString &path, bool group, qint64 ts);
    void onStatusChanged(const QString &status, bool warning);
    void onPeerClicked(QListWidgetItem *item);
    void onNavMessagesClicked();
    void onNavContactsClicked();
    void onTabMessagesClicked();
    void onTabContactsClicked();
    void onSendClicked();
    void onProfileClicked();
    void onRoomPasswordClicked();
    void onFileClicked();
    void onPictureClicked();
    void onEmojiClicked();
    void onClearHistoryClicked();
    void onEditorTextChanged();
    void onPeerContextMenu(const QPoint &pos);
    void onMessageContextMenu(const QPoint &pos);
    void onSearchChanged(const QString &text);
    void onMoreClicked();
    void onFileOffered(const QString &fromUuid, const QString &fromName,
                       const QString &fileName, qint64 size, const QString &token,
                       const QString &kind);
    void onFileProgress(const QString &token, qint64 done, qint64 total);
    void onFileReceived(const QString &token, const QString &path);
    void onFileRejected(const QString &token, const QString &reason);
    void onFileSent(const QString &token, const QString &path, const QString &kind);
    void onMessageDelivered(const QString &mid);
    void onMessageFailed(const QString &mid);
    void onMessageResent(const QString &mid);

protected:
    void resizeEvent(QResizeEvent *event) override;
    void closeEvent(QCloseEvent *event) override;
    bool eventFilter(QObject *obj, QEvent *event) override;

private:
    enum ListTab { TabMessages, TabContacts };

    void setupUi();
    void switchTab(ListTab tab);
    void refreshList();
    void refreshMessageList(const QString &keyword);
    void refreshContactList(const QString &keyword);
    void loadHistory(const QString &uuid);
    void addMessage(const StoredMessage &msg, bool showName,
                    const QString &avatarColor, bool persist = true);
    void addTimeDivider(qint64 ts);
    void setTarget(const QString &uuid);
    void ensureSession(const QString &uuid, const QString &name,
                       const QString &ip, const QString &color);
    void touchSession(const QString &uuid, const QString &text, qint64 ts);
    void updateTitle();
    void updateNavBadge();
    void sendFileTo(const QString &uuid);
    void sendPictureTo(const QString &uuid);
    void showImageViewer(const QString &path);
    void updateFileProgress(const QString &token, qint64 done, qint64 total,
                            bool finished, const QString &path = QString());
    void setMessageState(const QString &mid, int state);

    LanPeer *m_peer;
    MessageStore *m_store;
    QString m_target;
    QString m_nickname;
    QList<LanPeerInfo> m_peers;
    QMap<QString, LanPeerInfo> m_knownPeers; // 所有见过的联系人（含已离线），uuid -> 最后信息

    QMap<QString, ChatSession> m_sessions;
    QMap<QString, int> m_unread;
    QMap<QString, QString> m_fileNames;
    QMap<QString, QListWidgetItem *> m_msgItems; // mid -> 消息条目，用于更新送达状态
    QSet<QString> m_loadedSessions;

    ListTab m_tab = TabMessages;

    QListWidget *m_listWidget;
    QListWidget *m_msgList;
    QTextEdit *m_editor;
    QLineEdit *m_search;
    QLabel *m_title;
    QLabel *m_subtitle;
    QLabel *m_navBadge;
    QPushButton *m_navMessages;
    QPushButton *m_navContacts;
    QPushButton *m_tabMessages;
    QPushButton *m_tabContacts;
    QPushButton *m_sendButton;
    QStatusBar *m_statusBar;
    QWidget *m_listPane;
};

#endif // LANCHATWINDOW_H
