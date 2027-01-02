# The TV wall: the website's geometry and layout, the item and its worker thread, and the picture
# read back from OpenGL. Built like tst_ui_account (see the build lines there).

QT += core testlib gui qml quick

CONFIG += console testcase c++17
CONFIG -= app_bundle debug_and_release debug

TEMPLATE = app
DESTDIR = $$OUT_PWD

INCLUDEPATH += $$PWD/.. $$PWD/../app

DEFINES += FORK_ROOT=\\\"$$PWD/..\\\"

TARGET = tst_tv_wall
SOURCES += tst_tv_wall.cpp \
    ../app/seathub/tv_wall_scene.cpp \
    ../app/seathub/tv_wall_item.cpp
HEADERS += ../app/seathub/tv_wall_scene.h \
    ../app/seathub/tv_wall_item.h
