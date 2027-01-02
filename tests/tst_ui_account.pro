# QML shell tests: the restore splash, Sign in and the Profile.
# Built like tst_ui_screens (see the build lines there).

include(ui_fixture.pri)

TARGET = tst_ui_account
SOURCES += tst_ui_account.cpp \
    ../app/seathub/tv_wall_scene.cpp \
    ../app/seathub/tv_wall_item.cpp
HEADERS += ../app/seathub/tv_wall_scene.h \
    ../app/seathub/tv_wall_item.h
