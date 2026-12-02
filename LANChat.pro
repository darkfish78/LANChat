QT += core gui network widgets sql

greaterThan(QT_MAJOR_VERSION, 4): QT += widgets

TARGET = LANChat
TEMPLATE = app

CONFIG += c++11
DEFINES += QT_DEPRECATED_WARNINGS

win32: LIBS += -lws2_32

SOURCES += \
    main.cpp \
    lanchatwindow.cpp \
    lanpeer.cpp \
    messagestore.cpp \
    crypto.cpp

HEADERS += \
    lanchatwindow.h \
    lanpeer.h \
    messagestore.h \
    crypto.h

RESOURCES += \
    resources.qrc
