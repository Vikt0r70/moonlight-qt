QT += core gui testlib

CONFIG += console testcase c++17
CONFIG -= app_bundle debug_and_release debug

TARGET = tst_end_choice
OBJECTS_DIR = obj-tst_end_choice
MOC_DIR = obj-tst_end_choice

INCLUDEPATH += $$PWD/.. $$PWD/../app

win32 {
    INCLUDEPATH += $$PWD/../libs/windows/include $$PWD/../libs/windows/include/x64
    LIBS += -L$$PWD/../libs/windows/lib/x64 -lSDL2
    LIBS += -lcomctl32 -ldwmapi -luser32 -lgdi32 -lshell32
}

DEFINES += SEATHUB_DIALOG_TEST_ACCESS

SOURCES += tst_end_choice.cpp

HEADERS += ../app/seathub/end_choice_dialog.h ../app/seathub/end_choice_trigger.h
