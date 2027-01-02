# The stream-reconnect decision and its one-try state: a pure unit, so it links its own translation
# unit and nothing else.

QT += core testlib

CONFIG += console testcase c++17
CONFIG -= app_bundle debug_and_release debug

TEMPLATE = app
TARGET = tst_stream_reconnect
DESTDIR = $$OUT_PWD

INCLUDEPATH += $$PWD/.. $$PWD/../app

SOURCES += \
    tst_stream_reconnect.cpp \
    ../app/seathub/stream_reconnect.cpp

HEADERS += \
    ../app/seathub/stream_reconnect.h
