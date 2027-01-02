# tst_stream_close - CR-01 (08-09 repair): the stream window's native X must resolve the run's own
# confirmed stream-start fact. Hidden-safe: a real (hidden) SDL window and the production WM_CLOSE
# subclass, driven by button messages; no SendInput, no foreground, no display-mode row. The
# owner-driven, foreground suite stays tst_end_choice.
#
# Build recipe (nothing is on PATH machine-wide - Qt and MSVC are both absolute):
#   call "...\vcvars64.bat"
#   set PATH=C:\Qt\6.11.2\msvc2022_64\bin;%PATH%
#   cd tests && qmake tst_stream_close.pro && jom && tst_stream_close.exe -o tst_stream_close-out.txt,txt

QT += core gui testlib

CONFIG += console testcase c++17
CONFIG -= app_bundle debug_and_release debug

TARGET = tst_stream_close
OBJECTS_DIR = obj-tst_stream_close
MOC_DIR = obj-tst_stream_close

INCLUDEPATH += $$PWD/.. $$PWD/../app

win32 {
    INCLUDEPATH += $$PWD/../libs/windows/include $$PWD/../libs/windows/include/x64
    LIBS += -L$$PWD/../libs/windows/lib/x64 -lSDL2
    LIBS += -lcomctl32 -ldwmapi -luser32 -lgdi32 -lshell32
}

DEFINES += SEATHUB_DIALOG_TEST_ACCESS

SOURCES += tst_stream_close.cpp

HEADERS += ../app/seathub/end_choice_dialog.h ../app/seathub/end_choice_trigger.h
