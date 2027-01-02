// Settings bridge tests (Plan 05-11): the upstream-shaped catalogue (D-24), the forced values
// re-applied on every load (D-25/D-25a, T-05-45), the write-through and streaming guard carried
// over from Plan 03-04, and the per-value performance-stats toggles (D-23, CUST-17).
//
// The bridge is exercised against the real upstream `StreamingPreferences`, not a stand-in: the
// whole point of the bridge (D-12, STREAM-02) is that there is exactly one preference store, so a
// test that substituted a second one would be testing the bug the design forbids.
//
// QSettings is redirected to a temporary directory before any preference object exists, so a test
// run never reads or writes the preferences of the machine it runs on (upstream's own `main.cpp`
// uses an INI file too - `QSettings::setDefaultFormat(QSettings::IniFormat)` - so this changes the
// location, not the format).
//
// The QML page itself (`SettingsPage.qml`) is exercised in `tst_ui_screens.cpp` (Plan 05-11 Task
// 2) rather than here: this file is the bridge's own contract, checkable without a rebuilt page.

#include <QtTest>
#include <QSettings>
#include <QTemporaryDir>

#include "seathub/pc_screen_modes.h"
#include "seathub/settings_bridge.h"
#include "settings/streamingpreferences.h"

namespace {

QString modeText(const PcScreenModes::Mode& mode)
{
    return QStringLiteral("%1x%2@%3").arg(mode.width).arg(mode.height).arg(mode.fps);
}

// Size, rate and codec, chosen the way the page's custom fields write them.
bool choose(SettingsBridge* bridge, int width, int height, int fps,
            const QString& codec = QStringLiteral("Automatic (Recommended)"))
{
    return bridge->setValue(QStringLiteral("width"), width)
        && bridge->setValue(QStringLiteral("height"), height)
        && bridge->setValue(QStringLiteral("fps"), fps)
        && bridge->setValue(QStringLiteral("videocfg"), codec);
}

// What the store holds, which is what the next run of the app reads.
QString storedMode()
{
    const QSettings settings;
    return modeText({ settings.value(QStringLiteral("width")).toInt(),
                      settings.value(QStringLiteral("height")).toInt(),
                      settings.value(QStringLiteral("fps")).toInt() });
}

// What the engine reads at a start.
QString engineMode()
{
    const StreamingPreferences* prefs = StreamingPreferences::get();
    return modeText({ prefs->width, prefs->height, prefs->fps });
}

} // namespace

class TstSettingsBridge : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void init();
    void prepareForSessionKeepsTheStatsSlotEnabled();

    void catalogueMatchesUpstreamInventoryRowForRow();
    void bridgeReadsThroughToStreamingPreferences();
    void bridgeWritesThroughAndPersists();
    void invertedCheckboxesReadAndWriteTheOppositeOfTheStoredKey();
    void captureSystemKeysIsCheckboxPlusDropdownState();
    void writesRefusedDuringStream();
    void forcedValuesAreCorrectedOnEveryLoadNotOnlyTheFirst();
    void hostSpeakerRowStaysEditableAtUpstreamsDefault();
    void statsDefaultsAreFpsLatencyResolution();
    void statsTogglesDefaultOffAndTheDerivedOptionFollowsInBothDirections();
    void enabledStatsLabelsListsOnlyTheOnesTurnedOnInTheEnginesOwnOrder();
    void settingsShowTheSavedValuesOnly();
    void theOverrideMechanismIsGone();
    void negotiatedResultsAreExposedOnlyAfterConnectionStarted();
    void anEmptyStoreGetsTheMoonlightDefaultFor1080p60();
    void savedValuesAreNeverReset();
    void aSizeOrRateChangeRecalculatesLikeMoonlight();
    void aSameValueWriteKeepsAManualBitrate();
    void reselectingTheCurrentPresetKeepsAManualBitrate();
    void test_settings_bridge_recalculates_on_resolution_change();

    void theListsAreTheContracts();
    void aPairThePcLacksGetsTheNearestOne();
    void h264NeverGoesAbove4096();
    void theEngineGetsTheAskedPairAndTheSavedOneStays();
    void aChangeAfterAStartSavesOnlyThatChange();
    void matchMyScreenFollowsTheScreen();
    void choosingASizeMovesTheRateAndSaysSo();
    void aSavedRateUnder60Becomes60();
    void theModeNoticeNamesWhatTheCustomerGets();

    void aRefusedSettingIsStillNamedAfterTheSession();
    void theWarningGoesWithTheNextStartOrAChange();
    void aSettingTheRentedPcRefusedDoesNotBlameTheCustomersCard();
    void anEngineTextNeverNamesAChoiceNobodyMade();

private:
    QTemporaryDir m_settingsDir;
    SettingsBridge* m_bridge = nullptr;
};

void TstSettingsBridge::initTestCase()
{
    // Redirect QSettings before anything constructs one.
    QVERIFY(m_settingsDir.isValid());
    QCoreApplication::setOrganizationName(QStringLiteral("SeatHubTest"));
    QCoreApplication::setApplicationName(QStringLiteral("SeatHubSettingsBridgeTest"));
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_settingsDir.path());
    QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, m_settingsDir.path());
}

void TstSettingsBridge::init()
{
    // A fresh bridge (and a fresh constructor pass over applySeatHubDefaults/applyForcedValues/
    // recomputeShowPerfOverlay) for every test, so one test's writes cannot leak into another's
    // "on every load" assertion.
    delete m_bridge;
    // A start leaves the asked pair in the shared preference object; a new run of the app reads the
    // store again.
    StreamingPreferences::get()->reload();
    m_bridge = new SettingsBridge(this);
}

void TstSettingsBridge::prepareForSessionKeepsTheStatsSlotEnabled()
{
    struct RestoreToggles {
        SettingsBridge* bridge;
        QMap<QString, bool> values;
        ~RestoreToggles() {
            for (auto it = values.begin(); it != values.end(); ++it) bridge->setStatsToggle(it.key(), it.value());
        }
    } restore{m_bridge, {}};
    for (const auto& key : m_bridge->statsToggleKeys()) restore.values.insert(key, m_bridge->getStatsToggle(key));
    for (const auto& key : m_bridge->statsToggleKeys()) QVERIFY(m_bridge->setStatsToggle(key, false));
    QVERIFY(m_bridge->enabledStatsLabels().isEmpty());
    QVERIFY(!StreamingPreferences::get()->showPerformanceOverlay);
    m_bridge->prepareForSession();
    QVERIFY(StreamingPreferences::get()->showPerformanceOverlay);
    QVERIFY(m_bridge->enabledStatsLabels().isEmpty());
    QSettings settings;
    QVERIFY(!settings.value("showperfoverlay").toBool());
}

void TstSettingsBridge::catalogueMatchesUpstreamInventoryRowForRow()
{
    // D-24: the seven upstream sections, in upstream's own two-column order.
    const QStringList groups = m_bridge->groups();
    QCOMPARE(groups, (QStringList{ QStringLiteral("basic"), QStringLiteral("audio"),
                                   QStringLiteral("host"), QStringLiteral("ui"),
                                   QStringLiteral("input"), QStringLiteral("gamepad"),
                                   QStringLiteral("advanced") }));
    QCOMPARE(m_bridge->groupTitle(QStringLiteral("basic")), QStringLiteral("Basic Settings"));
    QCOMPARE(m_bridge->groupTitle(QStringLiteral("audio")), QStringLiteral("Audio Settings"));
    QCOMPARE(m_bridge->groupTitle(QStringLiteral("host")), QStringLiteral("Host Settings"));
    QCOMPARE(m_bridge->groupTitle(QStringLiteral("ui")), QStringLiteral("UI Settings"));
    QCOMPARE(m_bridge->groupTitle(QStringLiteral("input")), QStringLiteral("Input Settings"));
    QCOMPARE(m_bridge->groupTitle(QStringLiteral("gamepad")), QStringLiteral("Gamepad Settings"));
    QCOMPARE(m_bridge->groupTitle(QStringLiteral("advanced")),
             QStringLiteral("Advanced Settings"));

    // D-11/D-47: the full 38-key completeness baseline is unchanged by the re-grouping - nothing
    // was added or removed from the catalogue, only re-sectioned, re-labelled and re-flagged.
    QCOMPARE(m_bridge->keys().size(), 38);

    // Sampled labels, matching RESEARCH Q4's inventory verbatim (with "Moonlight" read as
    // "SeatHub" where upstream's own tooltip names it).
    QCOMPARE(m_bridge->labelOf(QStringLiteral("hostaudio")),
             QStringLiteral("Mute host PC speakers while streaming"));
    QCOMPARE(m_bridge->labelOf(QStringLiteral("muteonfocusloss")),
             QStringLiteral("Mute audio stream when RentaPC is not the active window"));
    QCOMPARE(m_bridge->labelOf(QStringLiteral("uidisplaymode")),
             QStringLiteral("GUI display mode"));
    QCOMPARE(m_bridge->labelOf(QStringLiteral("backgroundgamepad")),
             QStringLiteral("Process gamepad input when RentaPC is in the background"));
    QCOMPARE(m_bridge->labelOf(QStringLiteral("hdr")),
             QStringLiteral("Enable HDR (Experimental)"));

    // Sections moved to match upstream, not Phase 3's own D-48 grouping: capture-system-keys is
    // Input, keep-awake is UI (RESEARCH Q4).
    QCOMPARE(m_bridge->groupOf(QStringLiteral("capturesyskeys")), QStringLiteral("input"));
    QCOMPARE(m_bridge->groupOf(QStringLiteral("keepawake")), QStringLiteral("ui"));
    QCOMPARE(m_bridge->groupOf(QStringLiteral("hostaudio")), QStringLiteral("audio"));
    QCOMPARE(m_bridge->groupOf(QStringLiteral("quitAppAfter")), QStringLiteral("host"));

    // Merged controls: the resolution and frame-rate presets, same pattern as the display-mode
    // and launcher-display-mode merges already covered below.
    QVERIFY(m_bridge->isMerged(QStringLiteral("fps")));
    QVERIFY(m_bridge->mergedSources(QStringLiteral("frameRatePreset"))
                .contains(QStringLiteral("fps")));
}

void TstSettingsBridge::bridgeReadsThroughToStreamingPreferences()
{
    StreamingPreferences* prefs = StreamingPreferences::get();

    // The stored value, read straight off the upstream object.
    prefs->width = 1600;
    QCOMPARE(m_bridge->getValue(QStringLiteral("width")).toInt(), 1600);

    // Nothing is cached: change the preference behind the bridge's back and the next read sees
    // it. A bridge that had grown its own copy of the values would fail here (D-12, STREAM-02).
    prefs->width = 1024;
    QCOMPARE(m_bridge->getValue(QStringLiteral("width")).toInt(), 1024);

    // The same for a merged key: `fullscreen` has no control of its own, it is the legacy input
    // the display-mode control projects from `windowmode` (`streamingpreferences.cpp:165-168`).
    prefs->windowMode = StreamingPreferences::WM_WINDOWED;
    QCOMPARE(m_bridge->getValue(QStringLiteral("fullscreen")).toString(), QStringLiteral("Windowed"));
    QCOMPARE(m_bridge->displayMode(), QStringLiteral("Windowed"));

    // And for an enum read through the catalogue.
    prefs->videoCodecConfig = StreamingPreferences::VCC_FORCE_HEVC;
    QCOMPARE(m_bridge->getValue(QStringLiteral("videocfg")).toString(),
             QStringLiteral("HEVC (H.265)"));
}

void TstSettingsBridge::bridgeWritesThroughAndPersists()
{
    QVERIFY(m_bridge->setValue(QStringLiteral("width"), 1920));
    QCOMPARE(StreamingPreferences::get()->width, 1920);

    // D-13: saved immediately. The value is already in QSettings, not waiting for a flush.
    QSettings settings;
    QCOMPARE(settings.value(QStringLiteral("width")).toInt(), 1920);

    // A relaunch re-reads the same store: `reload()` is what a fresh process does first.
    StreamingPreferences::get()->reload();
    QCOMPARE(m_bridge->getValue(QStringLiteral("width")).toInt(), 1920);

    // A merged control writes both of the keys it owns.
    QVERIFY(m_bridge->setResolutionPreset(QStringLiteral("2560x1440")));
    QCOMPARE(m_bridge->getValue(QStringLiteral("width")).toInt(), 2560);
    QCOMPARE(m_bridge->getValue(QStringLiteral("height")).toInt(), 1440);

    // Same pattern for the frame-rate preset: the rates the rented PC has at that size (D-20).
    QCOMPARE(m_bridge->frameRatePresets(),
             (QStringList{ QStringLiteral("Match my screen"), QStringLiteral("60"),
                           QStringLiteral("75"), QStringLiteral("90"), QStringLiteral("100"),
                           QStringLiteral("120"), QStringLiteral("144"), QStringLiteral("165"),
                           QStringLiteral("200"), QStringLiteral("240"), QStringLiteral("244"),
                           QStringLiteral("Custom") }));
    QVERIFY(m_bridge->setFrameRatePreset(QStringLiteral("75")));
    QCOMPARE(m_bridge->getValue(QStringLiteral("fps")).toInt(), 75);
    QCOMPARE(m_bridge->frameRatePreset(), QStringLiteral("75"));
    QVERIFY(m_bridge->setValue(QStringLiteral("fps"), 45));
    QCOMPARE(m_bridge->frameRatePreset(), QStringLiteral("Custom"));

    // Bitrate's ceiling widens only while unlockbitrate is on (D-26; upstream's own Slider
    // bound), not a new value this bridge invents.
    QCOMPARE(m_bridge->bitrateMaximum(), 150000);
    QVERIFY(m_bridge->setValue(QStringLiteral("unlockbitrate"), true));
    QCOMPARE(m_bridge->bitrateMaximum(), 500000);
    QVERIFY(m_bridge->setValue(QStringLiteral("unlockbitrate"), false));
    QCOMPARE(m_bridge->bitrateMaximum(), 150000);

    // An unknown key, and a value the setting cannot hold, are both refused rather than stored.
    QVERIFY(!m_bridge->setValue(QStringLiteral("not-a-key"), 1));
    QVERIFY(!m_bridge->setValue(QStringLiteral("fps"), 0));
    // D-09: `packetsize` is now a forced key, so this write is refused for being forced - not by
    // the 1024 floor (the assertion outcome is unchanged; only the reason moved).
    QVERIFY(!m_bridge->setValue(QStringLiteral("packetsize"), 512)); // upstream floor is 1024
}

void TstSettingsBridge::invertedCheckboxesReadAndWriteTheOppositeOfTheStoredKey()
{
    // RESEARCH Q4: three upstream checkboxes are the logical NOT of the key they write. The
    // catalogue carries the inversion (advisor point 4) so no QML row has to know about it.
    StreamingPreferences* prefs = StreamingPreferences::get();

    prefs->playAudioOnHost = false;
    QCOMPARE(m_bridge->getValue(QStringLiteral("hostaudio")).toBool(), true); // shown checked
    QVERIFY(m_bridge->setValue(QStringLiteral("hostaudio"), false));           // unchecked
    QCOMPARE(prefs->playAudioOnHost, true);
    QVERIFY(m_bridge->setValue(QStringLiteral("hostaudio"), true));            // back to checked
    QCOMPARE(prefs->playAudioOnHost, false);

    prefs->absoluteTouchMode = true;
    QCOMPARE(m_bridge->getValue(QStringLiteral("abstouchmode")).toBool(), false);
    QVERIFY(m_bridge->setValue(QStringLiteral("abstouchmode"), true));
    QCOMPARE(prefs->absoluteTouchMode, false);

    prefs->multiController = true;
    QCOMPARE(m_bridge->getValue(QStringLiteral("multicontroller")).toBool(), false);
    QVERIFY(m_bridge->setValue(QStringLiteral("multicontroller"), true));
    QCOMPARE(prefs->multiController, false);
}

void TstSettingsBridge::captureSystemKeysIsCheckboxPlusDropdownState()
{
    // ADR-0042 / D-49: SeatHub's default is checked + "In fullscreen", which is deliberately not
    // upstream's own default (never). The bridge applies it once, through StreamingPreferences,
    // so there is no second store holding a default the preference object disagrees with.
    QCOMPARE(m_bridge->getValue(QStringLiteral("capturesyskeys")).toString(),
             QStringLiteral("fullscreen"));
    QCOMPARE(StreamingPreferences::get()->captureSysKeysMode,
             StreamingPreferences::CSK_FULLSCREEN);

    // The checkbox's unchecked state.
    QVERIFY(m_bridge->setCaptureSysKeysMode(QStringLiteral("never")));
    QCOMPARE(m_bridge->getValue(QStringLiteral("capturesyskeys")).toString(),
             QStringLiteral("never"));
    QCOMPARE(StreamingPreferences::get()->captureSysKeysMode, StreamingPreferences::CSK_OFF);

    // The dropdown's other choice.
    QVERIFY(m_bridge->setCaptureSysKeysMode(QStringLiteral("always")));
    QCOMPARE(m_bridge->getValue(QStringLiteral("capturesyskeys")).toString(),
             QStringLiteral("always"));
    QCOMPARE(StreamingPreferences::get()->captureSysKeysMode, StreamingPreferences::CSK_ALWAYS);

    // The dropdown offers exactly upstream's two states, never "never" (ADR-0042).
    const QStringList modes = m_bridge->captureSysKeysModes();
    QCOMPARE(modes.size(), 2);
    QVERIFY(modes.contains(QStringLiteral("fullscreen")));
    QVERIFY(modes.contains(QStringLiteral("always")));
    QVERIFY(!modes.contains(QStringLiteral("never")));
}

void TstSettingsBridge::writesRefusedDuringStream()
{
    QVERIFY(m_bridge->setValue(QStringLiteral("width"), 2560));

    m_bridge->setStreamingActive(true);
    QVERIFY(!m_bridge->writable());
    QVERIFY(m_bridge->sessionActive());

    // Pitfall 6 / T-03-15: a settings write during an active stream is refused, and the stored
    // value is left exactly as it was.
    QVERIFY(!m_bridge->setValue(QStringLiteral("width"), 1280));
    QCOMPARE(m_bridge->getSavedValue(QStringLiteral("width")).toInt(), 2560);
    QCOMPARE(StreamingPreferences::get()->width, 2560);
    QVERIFY(!m_bridge->setResolutionPreset(QStringLiteral("1280x720")));
    QVERIFY(!m_bridge->setCaptureSysKeysMode(QStringLiteral("always")));

    m_bridge->setStreamingActive(false);
    QVERIFY(m_bridge->writable());
    QVERIFY(m_bridge->setValue(QStringLiteral("width"), 1920));
    QCOMPARE(StreamingPreferences::get()->width, 1920);
}

void TstSettingsBridge::forcedValuesAreCorrectedOnEveryLoadNotOnlyTheFirst()
{
    // D-25(b)/(c), T-05-45; D-09/D-10 (A-68): exactly these six keys are forced, matching
    // D-25a's amendment that excludes `hostaudio`. `packetsize` is forced since 06.2 (D-09):
    // 1392 is SeatHub's fixed transport packet size, not a customer control.
    QVERIFY(m_bridge->isForced(QStringLiteral("language")));
    QVERIFY(m_bridge->isForced(QStringLiteral("richpresence")));
    QVERIFY(m_bridge->isForced(QStringLiteral("mdns")));
    QVERIFY(m_bridge->isForced(QStringLiteral("detectnetblocking")));
    QVERIFY(m_bridge->isForced(QStringLiteral("quitAppAfter")));
    QVERIFY(m_bridge->isForced(QStringLiteral("packetsize")));
    QVERIFY(!m_bridge->isForced(QStringLiteral("hostaudio")));
    QVERIFY(!m_bridge->isForced(QStringLiteral("defaultver")));
    QVERIFY(!m_bridge->isForced(QStringLiteral("showperfoverlay")));

    // A forced key refuses a direct write, unlike a merely-dropped one.
    QVERIFY(!m_bridge->setValue(QStringLiteral("language"), QStringLiteral("French")));

    // The construction pass already forced everything once; edit the store BY HAND, behind the
    // bridge's back (`StreamingPreferences` directly, the way a stray INI edit or an upstream
    // code path would), and prove a fresh "load" corrects it - this is the exact scenario T-05-45
    // names, and the exact call `SeatHubClient` makes before every connect attempt. D-09/D-10:
    // 0 is what a customer-facing writer or a stray store edit would leave `packetSize` at, and
    // the value whose remote-mode 1024-byte cap SeatHub removes by forcing 1392 (A-68).
    StreamingPreferences* prefs = StreamingPreferences::get();
    prefs->language = StreamingPreferences::LANG_AUTO;
    prefs->richPresence = true;
    prefs->enableMdns = true;
    prefs->detectNetworkBlocking = true;
    prefs->quitAppAfter = true;
    prefs->packetSize = 0;
    prefs->save();

    QCOMPARE(prefs->language, StreamingPreferences::LANG_AUTO);
    QCOMPARE(prefs->packetSize, 0);

    m_bridge->prepareForSession();

    QCOMPARE(m_bridge->getValue(QStringLiteral("language")).toString(),
             QStringLiteral("English"));
    QCOMPARE(prefs->language, StreamingPreferences::LANG_EN);
    QCOMPARE(m_bridge->getValue(QStringLiteral("richpresence")).toBool(), false);
    QCOMPARE(m_bridge->getValue(QStringLiteral("mdns")).toBool(), false);
    QCOMPARE(m_bridge->getValue(QStringLiteral("detectnetblocking")).toBool(), false);
    QCOMPARE(m_bridge->getValue(QStringLiteral("quitAppAfter")).toBool(), false);
    QCOMPARE(m_bridge->getValue(QStringLiteral("packetsize")).value<int>(), 1392);
    QCOMPARE(prefs->packetSize, 1392);

    // And the correction is actually persisted, not just held in memory - a fresh reload from
    // disk still reads the fixed value.
    prefs->reload();
    QCOMPARE(prefs->language, StreamingPreferences::LANG_EN);
    QCOMPARE(prefs->richPresence, false);
    QCOMPARE(prefs->enableMdns, false);
    QCOMPARE(prefs->detectNetworkBlocking, false);
    QCOMPARE(prefs->quitAppAfter, false);
    QCOMPARE(prefs->packetSize, 1392);
}

void TstSettingsBridge::hostSpeakerRowStaysEditableAtUpstreamsDefault()
{
    // D-25a: NOT forced, and a hand-edit survives a fresh load exactly because it is not one of
    // the six corrected keys - the opposite of the previous test, on purpose.
    StreamingPreferences* prefs = StreamingPreferences::get();
    prefs->playAudioOnHost = false; // upstream default -> the row shows checked (muted)
    prefs->save();

    QCOMPARE(m_bridge->getValue(QStringLiteral("hostaudio")).toBool(), true);

    m_bridge->prepareForSession(); // a "load" moment - must NOT touch hostaudio
    QCOMPARE(prefs->playAudioOnHost, false);
    QCOMPARE(m_bridge->getValue(QStringLiteral("hostaudio")).toBool(), true);

    // The customer unticks it (unmutes the host), and that choice survives a "load" too.
    QVERIFY(m_bridge->setValue(QStringLiteral("hostaudio"), false));
    QCOMPARE(prefs->playAudioOnHost, true);
    m_bridge->prepareForSession();
    QCOMPARE(prefs->playAudioOnHost, true);
    QCOMPARE(m_bridge->getValue(QStringLiteral("hostaudio")).toBool(), false);
}

void TstSettingsBridge::statsTogglesDefaultOffAndTheDerivedOptionFollowsInBothDirections()
{
    // D-23/CUST-17/OD-03: one toggle per line, eleven of them, in `copy.md`'s own order.
    const QStringList keys = m_bridge->statsToggleKeys();
    QCOMPARE(keys.size(), 11);

    QCOMPARE(m_bridge->statsToggleLabel(keys.first()), QStringLiteral("Video stream"));
    QCOMPARE(m_bridge->statsToggleLabel(keys.last()),
             QStringLiteral("Average rendering time (including monitor V-sync latency)"));
    QVERIFY(keys.contains(QStringLiteral("statsNetworkLatency")));
    QCOMPARE(m_bridge->statsToggleLabel(QStringLiteral("statsNetworkLatency")),
             QStringLiteral("Average network latency"));

    // D-10 (Plan 16): three keys are ticked by default (RES/FPS/LATENCY, covered in full by
    // `statsDefaultsAreFpsLatencyResolution` below); the derived master follows (on, since
    // something is ticked). Drive all three off explicitly to reach the "every toggle off" state
    // OD-04 says is still valid, so the rest of this test (which is about the derived master
    // following individual toggles, not about D-10's own defaults) starts from a known baseline.
    QVERIFY(m_bridge->setStatsToggle(QStringLiteral("statsVideoStream"), false));
    QVERIFY(m_bridge->setStatsToggle(QStringLiteral("statsRenderingFrameRate"), false));
    QVERIFY(m_bridge->setStatsToggle(QStringLiteral("statsNetworkLatency"), false));
    for (const QString& key : keys) {
        QVERIFY2(!m_bridge->getStatsToggle(key), qPrintable(key));
    }
    QCOMPARE(m_bridge->getValue(QStringLiteral("showperfoverlay")).toBool(), false);

    // Turning any one on turns the derived master on (CUST-17: "on when any toggle is on").
    QVERIFY(m_bridge->setStatsToggle(QStringLiteral("statsNetworkLatency"), true));
    QCOMPARE(m_bridge->getStatsToggle(QStringLiteral("statsNetworkLatency")), true);
    QCOMPARE(m_bridge->getValue(QStringLiteral("showperfoverlay")).toBool(), true);

    // A second one on, master stays on.
    QVERIFY(m_bridge->setStatsToggle(QStringLiteral("statsDecodingFrameRate"), true));
    QCOMPARE(m_bridge->getValue(QStringLiteral("showperfoverlay")).toBool(), true);

    // Turning the first back off, with the second still on, leaves the master on.
    QVERIFY(m_bridge->setStatsToggle(QStringLiteral("statsNetworkLatency"), false));
    QCOMPARE(m_bridge->getValue(QStringLiteral("showperfoverlay")).toBool(), true);

    // Turning the last one off too, master goes off ("off when none is").
    QVERIFY(m_bridge->setStatsToggle(QStringLiteral("statsDecodingFrameRate"), false));
    QCOMPARE(m_bridge->getValue(QStringLiteral("showperfoverlay")).toBool(), false);

    // The master itself is not a customer control any more: a direct write is refused.
    QVERIFY(!m_bridge->setValue(QStringLiteral("showperfoverlay"), true));

    // Refused during a stream, exactly like any other write.
    m_bridge->setStreamingActive(true);
    QVERIFY(!m_bridge->setStatsToggle(QStringLiteral("statsVideoStream"), true));
    m_bridge->setStreamingActive(false);
}

// D-10 (Plan 16, `06.6-16-PLAN.md`): with no saved keys, the three "essentials any person
// understands" (the owner's own words, `06.6-CONTEXT.md` D-10) are ticked - `statsVideoStream`
// (RES), `statsRenderingFrameRate` (FPS) and `statsNetworkLatency` (LATENCY) - and the other
// eight stay off; the derived master (`showperfoverlay`) follows. A saved choice always wins over
// the default (OD-03's own "a customer's earlier choice is never overridden" rule), whichever way
// it was set.
void TstSettingsBridge::statsDefaultsAreFpsLatencyResolution()
{
    QVERIFY(m_bridge->getStatsToggle(QStringLiteral("statsVideoStream")));
    QVERIFY(m_bridge->getStatsToggle(QStringLiteral("statsRenderingFrameRate")));
    QVERIFY(m_bridge->getStatsToggle(QStringLiteral("statsNetworkLatency")));
    QCOMPARE(m_bridge->getValue(QStringLiteral("showperfoverlay")).toBool(), true);

    const QStringList offByDefault = {
        QStringLiteral("statsIncomingFrameRate"),      QStringLiteral("statsDecodingFrameRate"),
        QStringLiteral("statsHostProcessingLatency"),  QStringLiteral("statsNetworkDroppedFrames"),
        QStringLiteral("statsJitterDroppedFrames"),    QStringLiteral("statsDecodingTime"),
        QStringLiteral("statsFrameQueueDelay"),        QStringLiteral("statsRenderingTime"),
    };
    for (const QString& key : offByDefault) {
        QVERIFY2(!m_bridge->getStatsToggle(key), qPrintable(key));
    }

    // A saved false stays false even though the key defaults to true (a customer's earlier
    // choice is never overridden by a later default change).
    QVERIFY(m_bridge->setStatsToggle(QStringLiteral("statsRenderingFrameRate"), false));
    QCOMPARE(m_bridge->getStatsToggle(QStringLiteral("statsRenderingFrameRate")), false);
}

void TstSettingsBridge::enabledStatsLabelsListsOnlyTheOnesTurnedOnInTheEnginesOwnOrder()
{
    // Phase 5 plan 12 (D-26): the one place `moonlight_engine_session.cpp`'s overlay filter
    // wiring reads the customer's choice from. D-10 (Plan 16) ticks three keys by default, so
    // this test - about tick ORDER, not about D-10's own defaults (`statsDefaultsAreFpsLatencyResolution`
    // covers those) - starts by driving all three off to reach a known "nothing enabled" baseline.
    QVERIFY(m_bridge->setStatsToggle(QStringLiteral("statsVideoStream"), false));
    QVERIFY(m_bridge->setStatsToggle(QStringLiteral("statsRenderingFrameRate"), false));
    QVERIFY(m_bridge->setStatsToggle(QStringLiteral("statsNetworkLatency"), false));
    QVERIFY(m_bridge->enabledStatsLabels().isEmpty());

    // Turned on out of the engine's own order - "Rendering frame rate" before "Video stream" -
    // the result must still read in the engine's order.
    QVERIFY(m_bridge->setStatsToggle(QStringLiteral("statsRenderingFrameRate"), true));
    QVERIFY(m_bridge->setStatsToggle(QStringLiteral("statsVideoStream"), true));

    QCOMPARE(m_bridge->enabledStatsLabels(),
             QStringList({ QStringLiteral("Video stream"), QStringLiteral("Rendering frame rate") }));

    QVERIFY(m_bridge->setStatsToggle(QStringLiteral("statsVideoStream"), false));
    QCOMPARE(m_bridge->enabledStatsLabels(), QStringList({ QStringLiteral("Rendering frame rate") }));

    QVERIFY(m_bridge->setStatsToggle(QStringLiteral("statsRenderingFrameRate"), false));
    QVERIFY(m_bridge->enabledStatsLabels().isEmpty());
}

// A-68 / D-06 reversal (RESEARCH-QUALITY.md § 3 item 2): Settings are the one place the
// stream's quality comes from now, so `getValue()` always answers the saved value - there is
// no override mechanism left to shadow it.
void TstSettingsBridge::settingsShowTheSavedValuesOnly()
{
    QVERIFY(m_bridge->setValue(QStringLiteral("width"), 2560));
    QVERIFY(m_bridge->setValue(QStringLiteral("height"), 1440));
    QVERIFY(m_bridge->setValue(QStringLiteral("fps"), 30));

    QCOMPARE(m_bridge->getValue(QStringLiteral("width")).toInt(), 2560);
    QCOMPARE(m_bridge->getValue(QStringLiteral("height")).toInt(), 1440);
    QCOMPARE(m_bridge->getValue(QStringLiteral("fps")).toInt(), 30);

    // getValue() and getSavedValue() must always agree - there is no second, overriding source.
    QCOMPARE(m_bridge->getValue(QStringLiteral("fps")), m_bridge->getSavedValue(QStringLiteral("fps")));
}

// The bridge's own meta-object proves the mechanism is gone, not merely unused: no property, no
// signal and no invokable method for it remain (checked via QMetaObject, not by calling any of
// them - they must not exist to be called).
void TstSettingsBridge::theOverrideMechanismIsGone()
{
    const QMetaObject* meta = m_bridge->metaObject();
    QVERIFY2(meta->indexOfProperty("hasSessionOverrides") < 0,
             "hasSessionOverrides must not exist");
    QVERIFY2(meta->indexOfSignal("sessionOverridesChanged()") < 0,
             "sessionOverridesChanged must not exist");
    QVERIFY2(meta->indexOfMethod("applySessionOverride(QString)") < 0,
             "applySessionOverride must not exist");
}

void TstSettingsBridge::negotiatedResultsAreExposedOnlyAfterConnectionStarted()
{
    // D-14 / IN-04: nothing is reported before there is a connection to report about.
    QVERIFY(!m_bridge->hasNegotiatedResults());
    QVERIFY(!m_bridge->getNegotiatedValue(QStringLiteral("width")).isValid());
    QVERIFY(m_bridge->getNegotiatedValues().isEmpty());

    m_bridge->noteConnectionStarted();
    QVERIFY(m_bridge->hasNegotiatedResults());
    QCOMPARE(m_bridge->getNegotiatedValue(QStringLiteral("width")).toInt(),
             m_bridge->getValue(QStringLiteral("width")).toInt());
    QVERIFY(!m_bridge->getNegotiatedValues().isEmpty());

    // The engine's fallback report, through its own public signal seam: the setting it could not
    // honour gets a SeatHub sentence beside the saved value, and - D-14's hard rule - the saved
    // value is not rewritten to match what the stream actually settled on.
    QVERIFY(!m_bridge->hasNegotiationWarning(QStringLiteral("hdr")));
    m_bridge->noteLaunchWarning(
        QStringLiteral("Your host PC doesn't support HDR streaming."));
    QVERIFY(m_bridge->hasNegotiationWarning(QStringLiteral("hdr")));
    QVERIFY(!m_bridge->negotiationWarning(QStringLiteral("hdr")).isEmpty());
    QCOMPARE(m_bridge->getSavedValue(QStringLiteral("hdr")),
             m_bridge->getValue(QStringLiteral("hdr")));

    // An engine sentence the catalogue cannot attribute is still not shown to anybody.
    m_bridge->noteLaunchWarning(QStringLiteral("Some other engine message entirely."));
    QCOMPARE(m_bridge->negotiationWarnings().size(), 1);

    // F45: the negotiated values go with the connection; the refused setting stays named until the
    // next start.
    m_bridge->noteSessionFinished();
    QVERIFY(!m_bridge->hasNegotiatedResults());
    QVERIFY(m_bridge->getNegotiatedValues().isEmpty());
    QVERIFY(m_bridge->hasNegotiationWarning(QStringLiteral("hdr")));

    m_bridge->prepareForSession();
    QVERIFY(!m_bridge->hasNegotiationWarning(QStringLiteral("hdr")));
    QCOMPARE(m_bridge->negotiationWarnings().size(), 0);
}

void TstSettingsBridge::anEmptyStoreGetsTheMoonlightDefaultFor1080p60()
{
    // Empty settings store: SeatHub defaults to 1080p 60fps at Moonlight default bitrate (20 Mbps = 20000 kbps)
    QSettings settings;
    settings.clear();
    StreamingPreferences::get()->reload();

    SettingsBridge freshBridge(this);

    QCOMPARE(freshBridge.getValue(QStringLiteral("width")).toInt(), 1920);
    QCOMPARE(freshBridge.getValue(QStringLiteral("height")).toInt(), 1080);
    QCOMPARE(freshBridge.getValue(QStringLiteral("fps")).toInt(), 60);
    QCOMPARE(freshBridge.getValue(QStringLiteral("bitrate")).toInt(), 20000);
    QCOMPARE(StreamingPreferences::get()->captureSysKeysMode, StreamingPreferences::CSK_FULLSCREEN);
}

void TstSettingsBridge::savedValuesAreNeverReset()
{
    // Existing saved values in settings must be preserved and never overwritten on startup
    QSettings settings;
    settings.clear();
    settings.setValue(QStringLiteral("width"), 2560);
    settings.setValue(QStringLiteral("height"), 1440);
    settings.setValue(QStringLiteral("fps"), 120);
    settings.setValue(QStringLiteral("bitrate"), 45000);
    settings.sync();

    StreamingPreferences::get()->reload();
    SettingsBridge bridge(this);

    QCOMPARE(bridge.getValue(QStringLiteral("width")).toInt(), 2560);
    QCOMPARE(bridge.getValue(QStringLiteral("height")).toInt(), 1440);
    QCOMPARE(bridge.getValue(QStringLiteral("fps")).toInt(), 120);
    QCOMPARE(bridge.getValue(QStringLiteral("bitrate")).toInt(), 45000);
}

void TstSettingsBridge::aSizeOrRateChangeRecalculatesLikeMoonlight()
{
    // Changing framerate or resolution recalculates bitrate via StreamingPreferences::getDefaultBitrate
    QVERIFY(m_bridge->setValue(QStringLiteral("fps"), 75));
    const int expected75Fps = StreamingPreferences::getDefaultBitrate(
        m_bridge->getValue(QStringLiteral("width")).toInt(),
        m_bridge->getValue(QStringLiteral("height")).toInt(),
        75,
        StreamingPreferences::get()->enableYUV444);
    QCOMPARE(m_bridge->getValue(QStringLiteral("bitrate")).toInt(), expected75Fps);

    // Changing resolution preset also recalculates bitrate
    QVERIFY(m_bridge->setResolutionPreset(QStringLiteral("1280x720")));
    const int expected720p75 = StreamingPreferences::getDefaultBitrate(
        1280, 720, 75, StreamingPreferences::get()->enableYUV444);
    QCOMPARE(m_bridge->getValue(QStringLiteral("bitrate")).toInt(), expected720p75);

    // The exact round trip: 1080p 60 -> 4K 60 -> 1080p 60 (Moonlight's formula: 20,000 and 80,000).
    QVERIFY(m_bridge->setResolutionPreset(QStringLiteral("1920x1080")));
    QVERIFY(m_bridge->setValue(QStringLiteral("fps"), 60));
    QCOMPARE(m_bridge->getValue(QStringLiteral("bitrate")).toInt(), 20000);
    QVERIFY(m_bridge->setResolutionPreset(QStringLiteral("3840x2160")));
    QCOMPARE(m_bridge->getValue(QStringLiteral("bitrate")).toInt(), 80000);
    QVERIFY(m_bridge->setResolutionPreset(QStringLiteral("1920x1080")));
    QCOMPARE(m_bridge->getValue(QStringLiteral("bitrate")).toInt(), 20000);
}

void TstSettingsBridge::aSameValueWriteKeepsAManualBitrate()
{
    // V-STREAM: the bitrate is recalculated only when the size or rate actually changes. Writing
    // the value that is already saved must leave a bitrate the customer chose alone.
    QVERIFY(m_bridge->setResolutionPreset(QStringLiteral("1920x1080")));
    QVERIFY(m_bridge->setValue(QStringLiteral("fps"), 60));
    QVERIFY(m_bridge->setValue(QStringLiteral("bitrate"), 45000));

    QVERIFY(m_bridge->setValue(QStringLiteral("fps"), 60));
    QCOMPARE(m_bridge->getValue(QStringLiteral("bitrate")).toInt(), 45000);
    QVERIFY(m_bridge->setValue(QStringLiteral("width"), 1920));
    QCOMPARE(m_bridge->getValue(QStringLiteral("bitrate")).toInt(), 45000);
    QVERIFY(m_bridge->setValue(QStringLiteral("height"), 1080));
    QCOMPARE(m_bridge->getValue(QStringLiteral("bitrate")).toInt(), 45000);

    // A real change still recalculates, so the guard is not simply disabling the recalculation.
    QVERIFY(m_bridge->setValue(QStringLiteral("fps"), 30));
    QCOMPARE(m_bridge->getValue(QStringLiteral("bitrate")).toInt(),
             StreamingPreferences::getDefaultBitrate(1920, 1080, 30,
                                                     StreamingPreferences::get()->enableYUV444));
}

void TstSettingsBridge::reselectingTheCurrentPresetKeepsAManualBitrate()
{
    QVERIFY(m_bridge->setResolutionPreset(QStringLiteral("1920x1080")));
    QVERIFY(m_bridge->setFrameRatePreset(QStringLiteral("60")));
    QVERIFY(m_bridge->setValue(QStringLiteral("bitrate"), 45000));

    QVERIFY(m_bridge->setResolutionPreset(QStringLiteral("1920x1080")));
    QVERIFY(m_bridge->setFrameRatePreset(QStringLiteral("60")));
    QCOMPARE(m_bridge->getValue(QStringLiteral("bitrate")).toInt(), 45000);
}

void TstSettingsBridge::test_settings_bridge_recalculates_on_resolution_change()
{
    // Verified grep target: recalculate bitrate when resolution changes
    QVERIFY(m_bridge->setValue(QStringLiteral("fps"), 60));
    QVERIFY(m_bridge->setResolutionPreset(QStringLiteral("2560x1440")));
    const int expected1440p = StreamingPreferences::getDefaultBitrate(
        2560, 1440, 60, StreamingPreferences::get()->enableYUV444);
    QCOMPARE(m_bridge->getValue(QStringLiteral("bitrate")).toInt(), expected1440p);
}

// ------------------------------------------------------------------ the rented PC's sizes (D-20)

void TstSettingsBridge::theListsAreTheContracts()
{
    struct Size {
        int width;
        int height;
        QString group;
        QStringList rates;
    };
    const QString standard = QStringLiteral("Standard screens (16:9)");
    const QString taller = QStringLiteral("Taller screens (16:10)");
    const QString wide = QStringLiteral("Wide screens");
    const auto rates = [](const char* list) {
        return QString::fromLatin1(list).split(QLatin1Char(' '));
    };
    const QList<Size> sizes = {
        { 1280, 720, standard, rates("60 75 120 144 165 200 240") },
        { 1600, 900, standard, rates("60 75") },
        { 1920, 1080, standard, rates("60 75 90 100 120 144 165 200 240 244") },
        { 2560, 1440, standard, rates("60 75 90 100 120 144 165 200 240 244") },
        { 3840, 2160, standard, rates("60 75 90 120") },
        { 1920, 1200, taller, rates("60 75 120 144 165") },
        { 2560, 1600, taller, rates("60 75 90 120 144 165 200 240") },
        { 2560, 1080, wide, rates("60 75 120 144") },
        { 3440, 1440, wide, rates("60 75 120 144 165 200") },
        { 3840, 1600, wide, rates("60 75 120 144") },
        { 5120, 1440, wide, rates("60 75 120 144") },
    };

    QStringList values{ QStringLiteral("Match my screen") };
    QStringList labels{ QStringLiteral("Match my screen (2560x1440)") };
    QStringList groups{ QString() };
    for (const Size& size : sizes) {
        const QString name = QStringLiteral("%1x%2").arg(size.width).arg(size.height);
        values.append(name);
        labels.append(name);
        groups.append(size.group);
    }
    values.append(QStringLiteral("Custom"));
    labels.append(QStringLiteral("Custom"));
    groups.append(QString());

    m_bridge->setScreenForTests({ 2560, 1440, 144 });
    QCOMPARE(m_bridge->resolutionPresets(), values);

    QStringList optionValues;
    QStringList optionLabels;
    QStringList optionGroups;
    const QVariantList options = m_bridge->resolutionOptions();
    for (const QVariant& option : options) {
        const QVariantMap row = option.toMap();
        optionValues.append(row.value(QStringLiteral("value")).toString());
        optionLabels.append(row.value(QStringLiteral("label")).toString());
        optionGroups.append(row.value(QStringLiteral("group")).toString());
    }
    QCOMPARE(optionValues, values);
    QCOMPARE(optionLabels, labels);
    QCOMPARE(optionGroups, groups);

    for (const Size& size : sizes) {
        QVERIFY(choose(m_bridge, size.width, size.height, 60));
        const QString name = QStringLiteral("%1x%2").arg(size.width).arg(size.height);
        QCOMPARE(m_bridge->resolutionPreset(), name);
        const QStringList expected = QStringList{ QStringLiteral("Match my screen") }
            + size.rates + QStringList{ QStringLiteral("Custom") };
        QCOMPARE(name + QLatin1String(": ") + m_bridge->frameRatePresets().join(QLatin1Char(' ')),
                 name + QLatin1String(": ") + expected.join(QLatin1Char(' ')));
    }
}

void TstSettingsBridge::aPairThePcLacksGetsTheNearestOne()
{
    using PcScreenModes::nearestMode;
    QCOMPARE(modeText(nearestMode({ 3440, 1440, 100 }, false)), QStringLiteral("3440x1440@75"));
    QCOMPARE(modeText(nearestMode({ 3840, 2160, 240 }, false)), QStringLiteral("3840x2160@120"));
    QCOMPARE(modeText(nearestMode({ 1366, 768, 60 }, false)), QStringLiteral("1280x720@60"));
    QCOMPARE(modeText(nearestMode({ 2256, 1504, 60 }, false)), QStringLiteral("1920x1080@60"));
    QCOMPARE(modeText(nearestMode({ 1920, 1080, 300 }, false)), QStringLiteral("1920x1080@244"));
    QCOMPARE(modeText(nearestMode({ 1600, 900, 50 }, false)), QStringLiteral("1600x900@60"));
}

void TstSettingsBridge::h264NeverGoesAbove4096()
{
    StreamingPreferences* prefs = StreamingPreferences::get();
    QCOMPARE(modeText(PcScreenModes::nearestMode({ 5120, 1440, 60 }, true)),
             QStringLiteral("1920x1080@60"));

    QVERIFY(choose(m_bridge, 5120, 1440, 60, QStringLiteral("H.264")));
    m_bridge->prepareForSession();
    QCOMPARE(engineMode(), QStringLiteral("1920x1080@60"));
    QCOMPARE(prefs->videoCodecConfig, StreamingPreferences::VCC_FORCE_H264);

    QVERIFY(m_bridge->setValue(QStringLiteral("videocfg"),
                               QStringLiteral("Automatic (Recommended)")));
    m_bridge->prepareForSession();
    QCOMPARE(engineMode(), QStringLiteral("5120x1440@60"));
    // Automatic could pick H.264 on a computer without an HEVC chip.
    QCOMPARE(prefs->videoCodecConfig, StreamingPreferences::VCC_FORCE_HEVC);
    QCOMPARE(m_bridge->getSavedValue(QStringLiteral("videocfg")).toString(),
             QStringLiteral("Automatic (Recommended)"));
    QCOMPARE(QSettings().value(QStringLiteral("videocfg")).toInt(),
             int(StreamingPreferences::VCC_AUTO));
}

void TstSettingsBridge::theEngineGetsTheAskedPairAndTheSavedOneStays()
{
    QVERIFY(choose(m_bridge, 2560, 1440, 300));

    m_bridge->prepareForSession();
    QCOMPARE(engineMode(), QStringLiteral("2560x1440@244"));
    QCOMPARE(m_bridge->getSavedValue(QStringLiteral("fps")).toInt(), 300);
    QCOMPARE(storedMode(), QStringLiteral("2560x1440@300"));
    // What the rest of the app reads: the pair it asks for.
    QCOMPARE(m_bridge->effectiveValues().value(QStringLiteral("fps")).toInt(), 244);

    // The next Play in the same run, then a write that saves the whole preference object.
    m_bridge->prepareForSession();
    QCOMPARE(engineMode(), QStringLiteral("2560x1440@244"));
    const QStringList defaultsOn = { QStringLiteral("statsVideoStream"),
                                     QStringLiteral("statsRenderingFrameRate"),
                                     QStringLiteral("statsNetworkLatency") };
    for (const QString& key : defaultsOn) {
        QVERIFY(m_bridge->setStatsToggle(key, false));
    }
    const QString stored = storedMode();
    const QString preset = m_bridge->frameRatePreset();
    const int saved = m_bridge->getSavedValue(QStringLiteral("fps")).toInt();
    const QString engine = engineMode();
    for (const QString& key : defaultsOn) {
        QVERIFY(m_bridge->setStatsToggle(key, true));
    }
    QCOMPARE(stored, QStringLiteral("2560x1440@300"));
    QCOMPARE(preset, QStringLiteral("Custom"));
    QCOMPARE(saved, 300);
    QCOMPARE(engine, QStringLiteral("2560x1440@244"));
}

void TstSettingsBridge::aChangeAfterAStartSavesOnlyThatChange()
{
    QVERIFY(choose(m_bridge, 1366, 768, 60));
    m_bridge->prepareForSession();
    QCOMPARE(engineMode(), QStringLiteral("1280x720@60"));

    QVERIFY(m_bridge->setValue(QStringLiteral("fps"), 75));
    QCOMPARE(storedMode(), QStringLiteral("1366x768@75"));
    QCOMPARE(m_bridge->getSavedValue(QStringLiteral("bitrate")).toInt(),
             StreamingPreferences::getDefaultBitrate(1366, 768, 75,
                                                     StreamingPreferences::get()->enableYUV444));
}

void TstSettingsBridge::matchMyScreenFollowsTheScreen()
{
    QVERIFY(choose(m_bridge, 1920, 1080, 60));
    // Windows reports 143 for a 144 Hz screen.
    m_bridge->setScreenForTests({ 2560, 1440, 143 });
    QVERIFY(m_bridge->setResolutionPreset(QStringLiteral("Match my screen")));
    QVERIFY(m_bridge->setFrameRatePreset(QStringLiteral("Match my screen")));
    m_bridge->prepareForSession();
    QCOMPARE(engineMode(), QStringLiteral("2560x1440@144"));
    QCOMPARE(m_bridge->resolutionPreset(), QStringLiteral("Match my screen"));
    QCOMPARE(m_bridge->frameRatePreset(), QStringLiteral("Match my screen"));

    m_bridge->setScreenForTests({ 1920, 1080, 60 });
    m_bridge->prepareForSession();
    QCOMPARE(engineMode(), QStringLiteral("1920x1080@60"));

    // A new run of the app.
    delete m_bridge;
    StreamingPreferences::get()->reload();
    m_bridge = new SettingsBridge(this);
    m_bridge->setScreenForTests({ 2560, 1440, 144 });
    QCOMPARE(m_bridge->resolutionPreset(), QStringLiteral("Match my screen"));
    QCOMPARE(m_bridge->frameRatePreset(), QStringLiteral("Match my screen"));
    m_bridge->prepareForSession();
    QCOMPARE(engineMode(), QStringLiteral("2560x1440@144"));

    // Any other choice ends it.
    QVERIFY(m_bridge->setResolutionPreset(QStringLiteral("1920x1080")));
    QVERIFY(m_bridge->setFrameRatePreset(QStringLiteral("60")));
    QCOMPARE(m_bridge->resolutionPreset(), QStringLiteral("1920x1080"));
    QCOMPARE(m_bridge->frameRatePreset(), QStringLiteral("60"));
    m_bridge->prepareForSession();
    QCOMPARE(engineMode(), QStringLiteral("1920x1080@60"));
}

void TstSettingsBridge::choosingASizeMovesTheRateAndSaysSo()
{
    QVERIFY(choose(m_bridge, 1920, 1080, 100));
    QVERIFY(m_bridge->setResolutionPreset(QStringLiteral("3440x1440")));
    QCOMPARE(m_bridge->getSavedValue(QStringLiteral("fps")).toInt(), 75);
    QCOMPARE(m_bridge->rateNote(),
             QStringLiteral("100 FPS isn't available at 3440x1440, so 75 was chosen."));

    QVERIFY(m_bridge->setFrameRatePreset(QStringLiteral("60")));
    QCOMPARE(m_bridge->rateNote(), QString());

    // A rate the customer typed is kept; the strip under it says what the PC shows.
    QVERIFY(choose(m_bridge, 1920, 1080, 300));
    QVERIFY(m_bridge->setResolutionPreset(QStringLiteral("2560x1440")));
    QCOMPARE(m_bridge->getSavedValue(QStringLiteral("fps")).toInt(), 300);
    QCOMPARE(m_bridge->rateNote(), QString());
}

void TstSettingsBridge::aSavedRateUnder60Becomes60()
{
    QSettings settings;
    settings.setValue(QStringLiteral("fps"), 30);
    settings.setValue(QStringLiteral("bitrate"), 45000);
    settings.sync();
    StreamingPreferences::get()->reload();

    SettingsBridge bridge;
    QCOMPARE(bridge.getSavedValue(QStringLiteral("fps")).toInt(), 60);
    QCOMPARE(QSettings().value(QStringLiteral("fps")).toInt(), 60);
    QCOMPARE(bridge.getSavedValue(QStringLiteral("bitrate")).toInt(), 45000);
}

void TstSettingsBridge::theModeNoticeNamesWhatTheCustomerGets()
{
    const auto notice = [this] {
        const QVariantMap map = m_bridge->modeNotice();
        return map.isEmpty() ? QString()
                             : map.value(QStringLiteral("key")).toString() + QLatin1String(" | ")
                                 + map.value(QStringLiteral("text")).toString();
    };

    QVERIFY(choose(m_bridge, 2560, 1440, 300));
    QCOMPARE(notice(), QStringLiteral(
        "fps | Our PC can't show 2560x1440 at 300 FPS, so you'll get 2560x1440 at 244 FPS. To choose "
        "yourself, pick another resolution or frame rate."));

    QVERIFY(choose(m_bridge, 1366, 768, 60));
    QCOMPARE(notice(), QStringLiteral(
        "width | Our PC can't show 1366x768 at 60 FPS, so you'll get 1280x720 at 60 FPS. To choose "
        "yourself, pick another resolution or frame rate."));

    QVERIFY(choose(m_bridge, 5120, 1440, 60, QStringLiteral("H.264")));
    QCOMPARE(notice(), QStringLiteral(
        "width | 5120x1440 at 60 FPS needs HEVC or AV1, so you'll get 1920x1080 at 60 FPS. Set Video "
        "codec to Automatic, or pick another resolution."));

    QVERIFY(choose(m_bridge, 1920, 1080, 60));
    QCOMPARE(notice(), QString());
}

void TstSettingsBridge::aRefusedSettingIsStillNamedAfterTheSession()
{
    m_bridge->noteConnectionStarted();
    m_bridge->noteLaunchWarning(QStringLiteral(
        "This PC's GPU doesn't support HEVC Main10 decoding for HDR streaming."));
    m_bridge->noteSessionFinished();

    QCOMPARE(m_bridge->negotiationWarning(QStringLiteral("hdr")),
             QStringLiteral("Your graphics card can't use HDR, so pick another value."));
}

void TstSettingsBridge::theWarningGoesWithTheNextStartOrAChange()
{
    m_bridge->noteLaunchWarning(QStringLiteral("Your host PC doesn't support HDR streaming."));
    m_bridge->noteLaunchWarning(QStringLiteral(
        "GeForce Experience 3.0 or higher is required for 4K streaming."));
    m_bridge->noteLaunchWarning(QStringLiteral(
        "Failed to open audio device. Audio will be unavailable during this session."));
    m_bridge->noteSessionFinished();

    QVERIFY(m_bridge->setValue(QStringLiteral("hdr"), false));
    QVERIFY(!m_bridge->hasNegotiationWarning(QStringLiteral("hdr")));
    QVERIFY(m_bridge->hasNegotiationWarning(QStringLiteral("width")));
    QVERIFY(m_bridge->setValue(QStringLiteral("height"), 1080));
    QVERIFY(!m_bridge->hasNegotiationWarning(QStringLiteral("width")));
    QVERIFY(m_bridge->hasNegotiationWarning(QStringLiteral("audiocfg")));

    QSignalSpy changed(m_bridge, &SettingsBridge::negotiationChanged);
    m_bridge->prepareForSession();
    QVERIFY(m_bridge->negotiationWarnings().isEmpty());
    QCOMPARE(changed.count(), 1);
}

void TstSettingsBridge::aSettingTheRentedPcRefusedDoesNotBlameTheCustomersCard()
{
    QVERIFY(choose(m_bridge, 1920, 1080, 60, QStringLiteral("AV1 (Experimental)")));
    m_bridge->noteLaunchWarning(
        QStringLiteral("Your host software or GPU doesn't support encoding AV1."));

    QCOMPARE(m_bridge->negotiationWarning(QStringLiteral("videocfg")),
             QStringLiteral("The PC can't use AV1, so pick another value."));
}

void TstSettingsBridge::anEngineTextNeverNamesAChoiceNobodyMade()
{
    const QString automatic = QStringLiteral("Automatic (Recommended)");
    const QString h264 = QStringLiteral("H.264");
    const QString hevc = QStringLiteral("HEVC (H.265)");
    const QString av1 = QStringLiteral("AV1 (Experimental)");

    // Every warning on screen after one start says this engine text, as "key | sentence".
    const auto shown = [this](const QString& engineText) {
        m_bridge->prepareForSession();
        m_bridge->noteLaunchWarning(engineText);
        const QVariantMap map = m_bridge->negotiationWarnings();
        QStringList out;
        for (auto it = map.cbegin(); it != map.cend(); ++it) {
            out << it.key() + QLatin1String(" | ") + it.value().toString();
        }
        return out.join(QLatin1Char('\n'));
    };
    const auto yours = [](const char* key, const char* setting) {
        return QStringLiteral("%1 | Your graphics card can't use %2, so pick another value.")
            .arg(QLatin1String(key), QLatin1String(setting));
    };
    const auto pcs = [](const char* key, const char* setting) {
        return QStringLiteral("%1 | The PC can't use %2, so pick another value.")
            .arg(QLatin1String(key), QLatin1String(setting));
    };
    const auto forced = [](const char* what) {
        return QStringLiteral("Using software decoding due to your selection to force %1 without "
                              "GPU support. This may cause poor streaming performance.")
            .arg(QLatin1String(what));
    };
    const QString encodingHevc = QStringLiteral("Your host PC doesn't support encoding HEVC.");

    // A size H.264 cannot carry makes this start HEVC, which the customer never chose.
    QVERIFY(choose(m_bridge, 5120, 1440, 60));
    QCOMPARE(shown(forced("HEVC")), yours("width", "5120x1440"));
    QCOMPARE(shown(encodingHevc), pcs("width", "5120x1440"));
    QCOMPARE(shown(QStringLiteral(
                 "This PC's GPU doesn't support HEVC Main10 decoding for HDR streaming.")),
             yours("hdr", "HDR"));
    QVERIFY(m_bridge->setValue(QStringLiteral("videocfg"), hevc));
    QCOMPARE(shown(forced("HEVC")), yours("videocfg", "HEVC"));

    struct Case {
        QString engineText;
        QString codec;
        QString onAutomatic;
        QString onCodec;
    };
    const auto always = [&](const QString& engineText, const QString& expected) {
        return Case{ engineText, hevc, expected, expected };
    };
    const QString hdrH264 = QStringLiteral("hdr | HDR doesn't work with H.264, so pick another value.");
    const Case cases[] = {
        { forced("AV1"), av1, QString(), yours("videocfg", "AV1") },
        { forced("HEVC"), hevc, QString(), yours("videocfg", "HEVC") },
        { forced("H.264"), h264, QString(), yours("videocfg", "H.264") },
        { QStringLiteral("Your host software or GPU doesn't support encoding AV1."), av1,
          QString(), pcs("videocfg", "AV1") },
        { encodingHevc, hevc, QString(), pcs("videocfg", "HEVC") },
        always(forced("HDR"), yours("hdr", "HDR")),
        always(QStringLiteral("This PC's GPU doesn't support 10-bit HEVC or AV1 decoding for HDR "
                              "streaming."), yours("hdr", "HDR")),
        always(QStringLiteral("This PC's GPU doesn't support AV1 Main10 decoding for HDR "
                              "streaming."), yours("hdr", "HDR")),
        always(QStringLiteral("This PC's GPU doesn't support HEVC Main10 decoding for HDR "
                              "streaming."), yours("hdr", "HDR")),
        always(forced("YUV 4:4:4"), yours("yuv444", "YUV 4:4:4")),
        always(QStringLiteral("This PC's GPU doesn't support YUV 4:4:4 decoding for selected video "
                              "codec."), yours("yuv444", "YUV 4:4:4")),
        always(QStringLiteral("Your host PC doesn't support HDR streaming."), pcs("hdr", "HDR")),
        always(QStringLiteral("Your host PC and client PC don't support the same HDR video "
                              "codecs."), pcs("hdr", "HDR")),
        always(QStringLiteral("Your host PC doesn't support YUV 4:4:4 streaming."),
               pcs("yuv444", "YUV 4:4:4")),
        always(QStringLiteral("Your host PC doesn't support YUV 4:4:4 streaming for selected video "
                              "codec."), pcs("yuv444", "YUV 4:4:4")),
        always(QStringLiteral("HDR is not supported using the H.264 codec."), hdrH264),
        always(QStringLiteral("Your host PC and client PC don't support the same video codecs. "
                              "This may cause poor streaming performance."), QString()),
        { QStringLiteral("Your client GPU doesn't support H.264 decoding. This may cause poor "
                         "streaming performance."), h264, QString(), QString() },
        always(QStringLiteral("Your settings selection to force software decoding may cause poor "
                              "streaming performance."), QString()),
    };
    QVERIFY(choose(m_bridge, 1920, 1080, 60));
    for (const Case& c : cases) {
        QVERIFY(m_bridge->setValue(QStringLiteral("videocfg"), automatic));
        QCOMPARE(shown(c.engineText), c.onAutomatic);
        QVERIFY(m_bridge->setValue(QStringLiteral("videocfg"), c.codec));
        QCOMPARE(shown(c.engineText), c.onCodec);
    }

    QVERIFY(choose(m_bridge, 3840, 2160, 60));
    QCOMPARE(shown(QStringLiteral(
                 "GeForce Experience 3.0 or higher is required for 4K streaming.")),
             pcs("width", "3840x2160"));

    // The engine falls from one codec to the next: a text on another codec changes nothing.
    QVERIFY(choose(m_bridge, 1920, 1080, 60, av1));
    QCOMPARE(shown(forced("AV1")), yours("videocfg", "AV1"));
    m_bridge->noteLaunchWarning(encodingHevc);
    QCOMPARE(m_bridge->negotiationWarning(QStringLiteral("videocfg")),
             QStringLiteral("Your graphics card can't use AV1, so pick another value."));
    QCOMPARE(m_bridge->negotiationWarnings().size(), 1);
}

QTEST_MAIN(TstSettingsBridge)

#include "tst_settings_bridge.moc"
