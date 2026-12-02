#include <QApplication>

#include "lanchatwindow.h"

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("LANChat"));
    app.setApplicationDisplayName(QStringLiteral("LANChat 局域网聊天"));

    LanChatWindow window;
    window.show();

    return app.exec();
}
