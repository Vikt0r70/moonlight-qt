# REL-06: the release row's Ed25519 signature (cicd-ops 08-01).
#
# Links only the signature module and OpenSSL, which the app already links on Windows
# (app/app.pro: `-llibssl -llibcrypto`); the headers come from the same prebuilt libs tree.
#
# Build recipe (nothing is on PATH; see `seathub-ops/pins.yaml`):
#   call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
#   set PATH=C:\Qt\6.11.2\msvc2022_64\bin;%PATH%
#   cd tests && qmake tst_release_signature.pro && jom release && tst_release_signature.exe

QT += core testlib

CONFIG += console testcase c++17
CONFIG -= app_bundle debug_and_release debug

TEMPLATE = app
TARGET = tst_release_signature
DESTDIR = $$OUT_PWD

INCLUDEPATH += $$PWD/.. $$PWD/../app
win32: INCLUDEPATH += $$PWD/../libs/windows/include/x64
win32: LIBS += -L$$PWD/../libs/windows/lib/x64

DEFINES += FORK_ROOT=\\\"$$PWD/..\\\"

win32: LIBS += -llibcrypto

SOURCES += tst_release_signature.cpp \
    ../app/seathub/release_signature.cpp

HEADERS += ../app/seathub/release_signature.h \
    ../app/seathub/release_public_key.h
