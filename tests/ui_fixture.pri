# What the four QML shell suites share: modules, paths, the real `SettingsBridge` and reporting consent,
# and `ui_fixture.h`, listed so that moc builds the stand-ins' Q_OBJECT classes.

QT += core testlib gui qml quick quickcontrols2

CONFIG += console testcase c++17
CONFIG -= app_bundle debug_and_release debug

TEMPLATE = app
DESTDIR = $$OUT_PWD

INCLUDEPATH += $$PWD/.. $$PWD/../app $$PWD/../libs/windows/include

win32 {
    INCLUDEPATH += $$PWD/../libs/windows/include/x64
    LIBS += -L$$PWD/../libs/windows/lib/x64 -lSDL2
}

DEFINES += FORK_ROOT=\\\"$$PWD/..\\\"

# Plan 05-11: the Settings-page tests exercise the real `SettingsBridge` (D-24 rebuild), not a
# hand-maintained fake of its whole catalogue surface - the same pairing `tst_facade_wiring.pro`
# and `tst_settings_bridge.pro` already link for the same reason. `app/wm.cpp` comes with it
# because `StreamingPreferences::reload()` consults `WMUtils::isRunningWayland()`.
# `streamingpreferences.h` is listed so qmake runs moc on it: without its own meta-object the
# upstream class links as unresolved externals.
SOURCES += ../app/seathub/agent_config.cpp \
    ../app/seathub/reporting_consent.cpp \
    ../app/seathub/settings_bridge.cpp \
    ../app/settings/streamingpreferences.cpp \
    ../app/wm.cpp

# ADR-0107: SettingsPage.qml imports the ReportingConsent singleton, so the suite builds the real one
# (registered by registerTokenSingletons) rather than a stand-in. reporting_consent.cpp moc-processes
# its own Q_OBJECT; the header-only store comes with it.
HEADERS += $$PWD/ui_fixture.h \
    ../app/seathub/agent_config.h \
    ../app/seathub/reporting_consent.h \
    ../app/seathub/reporting_consent_store.h \
    ../app/seathub/settings_bridge.h \
    ../app/seathub/stats_catalogue.h \
    ../app/settings/streamingpreferences.h \
    ../app/utils.h
