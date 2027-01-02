/*****************************************************************************
 * QML shell tests: the Settings page and the diagnostics notice.
 * The stand-ins and helpers are in `ui_fixture.h`.
 *****************************************************************************/

#include "ui_fixture.h"

using namespace UiFixture;

class TstUiSettings : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void theNoticeShowsItsTextAndOneOK();
    void theNoticeIsHiddenWhileStreamingConnectingOrAnUpdateOfferIsUp();
    void okAcknowledgesAndEnterActivates();
    void theMainWindowHostsTheNotice();
    void settingsDropdownElidesLongOptionNames();
    void settingsDropdownPopupIsTallEnoughToShowItsOptions();
    void noComboBoxPopupHeightBindsToTheControlsOwnContentItem();
    void settingsPageRendersTheSevenUpstreamSectionsInOrder();
    void aSettingsRowD25RemovesRendersNoRowAtAll();
    void theStatsGroupRendersOneToggleAndTheyDefaultOff();
    void theHostSpeakerRowIsPresentAndEditableAtUpstreamsDefault();
    void theStreamingBannerAndNegotiatedFallbackStillRenderOnTheRebuiltPage();
    void noSettingsPageStringCarriesTheUpstreamBrand();
    void theSettingsPageShowsTheLogsQualityAndCrashReportsDisclosureSentence();
    void theSettingsPageHasOneReportingRowThatShowsTheRecordedChoice();
    void changingTheReportingRowRecordsTheChoiceAndStatesWhenItTakesEffect();
    void test_slider_allows_150_mbps();
    void theBitrateSliderFollowsUnlockKeysAndDragAtBothDesktopSizes();
    void customResolutionSelectionRevealsAndPersistsTheWidthHeightFields();
    void customFrameRateSelectionRevealsAndPersistsTheFpsField();
    void aStoredCustomResolutionOrFrameRateShowsItsFieldsOnLoad();
    void settingsHasSpecStates();
    void settingsIsTheDrawnPage();
    void theOpenSizeListShowsItsGroups();
    void aPairThatDoesNotFitShowsItsLine();
    void aChangedRateShowsItsNote();
    void reportsSayWhatReallyHappens();
    void theReportsNoticeIsTrueInBothCases();
    void settingsLockWhileAPictureRuns();
    void settingsPictures();

private:
    // The per-screen halves of the spec-states test, each run at both desktop sizes. A QVERIFY
    // inside one returns from it only, so the slot checks `currentTestFailed()` after each.
    void checkSettingsAt(const QSize& size);
};

void TstUiSettings::initTestCase()
{
    QVERIFY2(!guiDir().isEmpty(), "app/gui could not be located from the test binary");
    QQuickStyle::setStyle(QStringLiteral("Basic"));
}

void TstUiSettings::settingsDropdownElidesLongOptionNames()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeBridge bridge;
    QString error;
    QScopedPointer<QObject> row(instantiate(&engine, QStringLiteral("SeatHubSelect.qml"), &error));
    QVERIFY2(row, qPrintable(error));
    QVERIFY(row->setProperty("bridge", QVariant::fromValue(static_cast<QObject*>(&bridge))));
    row->setProperty("settingKey", QStringLiteral("videocodec"));
    row->setProperty("title", QStringLiteral("Video codec"));

    QObject* dropdown = nullptr;
    for (QObject* item : row->findChildren<QObject*>()) {
        if (item->inherits("QQuickComboBox")) {
            dropdown = item;
            break;
        }
    }
    QVERIFY2(dropdown, "the row must render a real ComboBox");

    // E9: the popup is pinned to the control's width - it may not widen the page to fit the
    // longest codec name.
    QObject* popup = dropdown->property("popup").value<QObject*>();
    QVERIFY2(popup, "the ComboBox must have a popup");
    QCOMPARE(popup->property("width").toReal(), dropdown->property("width").toReal());

    // And the popup's own delegate elides, exactly as the closed control does.
    QQmlComponent* delegate = dropdown->property("delegate").value<QQmlComponent*>();
    QVERIFY2(delegate, "the row must supply its own popup delegate");
    QQmlContext context(qmlContext(dropdown));
    context.setContextProperty(QStringLiteral("modelData"),
                               QStringLiteral("Hardware HEVC (a deliberately long decoder name)"));
    context.setContextProperty(QStringLiteral("index"), 0);
    QScopedPointer<QObject> delegateItem(delegate->create(&context));
    QVERIFY2(delegateItem, qPrintable(delegate->errorString()));

    QObject* label = delegateItem->property("contentItem").value<QObject*>();
    QVERIFY2(label, "the popup delegate must draw its label through a contentItem");
    QCOMPARE(label->property("elide").toInt(), int(Qt::ElideRight));
    QVERIFY2(label->property("width").toReal() <= dropdown->property("width").toReal(),
             "the popup label must fit the popup width");
}

void TstUiSettings::settingsDropdownPopupIsTallEnoughToShowItsOptions()
{
    // The bug this test pins (combobox-popup-collapsed): both SeatHubSelect.qml and the raw
    // ComboBox at SettingsPage.qml (captureWhenBox) bound `popup.height` to an UNQUALIFIED
    // `contentItem.implicitHeight`. That dot-property binding lives inside the ComboBox's own
    // body, not inside a `popup: T.Popup { ... }` block, so `contentItem` there resolves to the
    // ComboBox's OWN one-line display contentItem, not the popup's ListView - every opened
    // Settings dropdown rendered as a ~one-line grey band with no visible/selectable rows. The
    // pre-existing `settingsDropdownElidesLongOptionNames` test never opens the popup or measures
    // its height; object-existence and width assertions pass on a collapsed popup regardless.
    //
    // Confirmed against stock Qt source (Basic and Material ComboBox.qml): both set
    // `contentItem: ListView { implicitHeight: contentHeight }` on the POPUP itself, and compute
    // `height: Math.min(contentItem.implicitHeight [+ verticalPadding*2], ...)` from INSIDE the
    // popup's own scope, where the unqualified name correctly resolves to that ListView. The fix
    // re-qualifies the same expression as `popup.contentItem.implicitHeight + popup.topPadding +
    // popup.bottomPadding` (topPadding/bottomPadding generalize Material's verticalPadding*2 and
    // collapse to 0 under Basic, which sets none) - it is the minimal reversal of the scoping
    // mistake, not a new formula.
    //
    // A ComboBox popup is a Popup: it needs a shown, exposed window to lay out (the technique of
    // `menuPopupIsWideEnoughToShowItsThreeItems`).
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeBridge bridge;
    QQmlComponent component(&engine);
    component.setData(QByteArrayLiteral(
                          "import QtQuick\n"
                          "import QtQuick.Controls\n"
                          "ApplicationWindow {\n"
                          "    id: win\n"
                          "    width: 500; height: 700; visible: true\n"
                          "    property var bridge: null\n"
                          "    Column {\n"
                          "        anchors.fill: parent\n"
                          "        spacing: 8\n"
                          "        SeatHubSelect {\n"
                          "            objectName: \"shortList\"\n"
                          "            bridge: win.bridge\n"
                          "            title: \"Short\"\n"
                          "            optionsOverride: [\"Option A\", \"Option B\", \"Option C\", "
                          "\"Option D\", \"Option E\"]\n"
                          "        }\n"
                          "        SeatHubSelect {\n"
                          "            objectName: \"longList\"\n"
                          "            bridge: win.bridge\n"
                          "            title: \"Long\"\n"
                          "            optionsOverride: (function() { var a = []; "
                          "for (var i = 0; i < 30; i++) a.push(\"Option \" + i); return a; })()\n"
                          "        }\n"
                          "    }\n"
                          "}\n"),
                      QUrl::fromLocalFile(guiDir()
                                          + QStringLiteral("/tst_combobox_popup_height_window.qml")));
    QScopedPointer<QObject> created(component.create());
    QVERIFY2(created, qPrintable(component.errorString()));
    auto* window = qobject_cast<QQuickWindow*>(created.data());
    QVERIFY(window);
    QVERIFY(window->setProperty("bridge", QVariant::fromValue(static_cast<QObject*>(&bridge))));
    QVERIFY(QTest::qWaitForWindowExposed(window));
    window->requestActivate();
    QVERIFY(QTest::qWaitForWindowActive(window));

    auto findDropdown = [](QObject* row) -> QObject* {
        for (QObject* item : row->findChildren<QObject*>()) {
            if (item->inherits("QQuickComboBox"))
                return item;
        }
        return nullptr;
    };

    // --- Short list (5 options): the popup must show more than a single display line. ---
    QObject* shortRow = window->findChild<QObject*>(QStringLiteral("shortList"));
    QVERIFY(shortRow);
    QObject* shortDropdown = findDropdown(shortRow);
    QVERIFY2(shortDropdown, "the row must render a real ComboBox");

    QObject* shortPopup = shortDropdown->property("popup").value<QObject*>();
    QVERIFY(shortPopup);
    QVERIFY(QMetaObject::invokeMethod(shortPopup, "open"));
    QTRY_VERIFY_WITH_TIMEOUT(shortPopup->property("opened").toBool(), 3000);
    QTRY_VERIFY_WITH_TIMEOUT(shortPopup->property("visible").toBool(), 3000);

    auto* shortListView = shortPopup->property("contentItem").value<QQuickItem*>();
    QVERIFY2(shortListView && shortListView->inherits("QQuickListView"),
             "the popup's content item must be a ListView");

    auto* dropdownContentItem = shortDropdown->property("contentItem").value<QQuickItem*>();
    QVERIFY(dropdownContentItem);
    const qreal oneLineHeight = dropdownContentItem->property("implicitHeight").toReal();
    QVERIFY2(oneLineHeight > 0, "the ComboBox's own display line must have a real height");

    // Dump the runtime probe BEFORE the flip assertion below, which returns out of the test
    // function on failure - a dump placed after it would never print pre-fix, and "record the
    // REAL numbers" is the whole point of this probe.
    auto dumpProbe = [&](const char* label) {
        qWarning().noquote()
            << "COMBOPROBE" << label << "style=" << QQuickStyle::name()
            << "popup.height=" << shortPopup->property("height").toReal()
            << "popup.contentItem.contentHeight=" << shortListView->property("contentHeight").toReal()
            << "popup.contentItem.implicitHeight=" << shortListView->property("implicitHeight").toReal()
            << "popup.topPadding=" << shortPopup->property("topPadding").toReal()
            << "popup.bottomPadding=" << shortPopup->property("bottomPadding").toReal()
            << "dropdown.contentItem.implicitHeight=" << oneLineHeight;
    };
    dumpProbe("(at-visible)");

    // Core symptom, made a QTRY: post-fix, popup.height re-evaluates via a live binding once the
    // ListView's contentHeight settles a frame after `visible` flips, so an instantaneous read
    // right after QTRY_VERIFY(visible) risks a flaky red-or-green. On today's code popup.height is
    // pinned to oneLineHeight (the wrong object) and never grows regardless of how long this waits.
    QTRY_VERIFY_WITH_TIMEOUT(shortPopup->property("height").toReal() > oneLineHeight * 1.5, 3000);

    dumpProbe("(post-flip)");
    const qreal popupHeight = shortPopup->property("height").toReal();

    // Not just tall - the actual option rows must be inside the popup and visible, the same
    // "options are reachable, not just a box is tall" check the menu test made for width.
    // `QQuickItemView::itemAtIndex(int)` (the same mechanism ListView/GridView expose to QML) is
    // used rather than searching the QObject tree: ComboBox popup delegates are managed by the
    // view's own delegate model and are not reliably reachable via QObject::findChildren.
    QQuickItem* firstDelegate = nullptr;
    QQuickItem* secondDelegate = nullptr;
    auto realizedBothRows = [&]() {
        firstDelegate = nullptr;
        secondDelegate = nullptr;
        QMetaObject::invokeMethod(shortListView, "itemAtIndex", Q_RETURN_ARG(QQuickItem*, firstDelegate),
                                  Q_ARG(int, 0));
        QMetaObject::invokeMethod(shortListView, "itemAtIndex", Q_RETURN_ARG(QQuickItem*, secondDelegate),
                                  Q_ARG(int, 1));
        return firstDelegate != nullptr && secondDelegate != nullptr;
    };
    // contentHeight (and so popup.height) can settle before the ListView has actually incubated
    // its delegate items, so realizing them is its own QTRY.
    QTRY_VERIFY_WITH_TIMEOUT(realizedBothRows(), 3000);
    QVERIFY2(firstDelegate, "the first option row must be realized inside the popup");
    QVERIFY2(secondDelegate, "the second option row must be realized inside the popup - "
                             "one visible row is still the collapsed-popup symptom");
    QVERIFY2(firstDelegate->height() > 0, "the first option row must have a real height");
    QVERIFY2(secondDelegate->y() + secondDelegate->height() <= popupHeight + 0.5,
             "the second option row must fit inside the popup's own height");

    QVERIFY(QMetaObject::invokeMethod(shortPopup, "close"));
    QTRY_VERIFY_WITH_TIMEOUT(!shortPopup->property("opened").toBool(), 3000);

    // --- Long list (30 options): E9's 320px elision cap must still hold. ---
    QObject* longRow = window->findChild<QObject*>(QStringLiteral("longList"));
    QVERIFY(longRow);
    QObject* longDropdown = findDropdown(longRow);
    QVERIFY2(longDropdown, "the row must render a real ComboBox");
    QObject* longPopup = longDropdown->property("popup").value<QObject*>();
    QVERIFY(longPopup);
    QVERIFY(QMetaObject::invokeMethod(longPopup, "open"));
    QTRY_VERIFY_WITH_TIMEOUT(longPopup->property("opened").toBool(), 3000);
    QTRY_VERIFY_WITH_TIMEOUT(longPopup->property("visible").toBool(), 3000);
    auto* longListView = longPopup->property("contentItem").value<QQuickItem*>();
    QVERIFY2(longListView && longListView->inherits("QQuickListView"),
             "the popup's content item must be a ListView");
    // Wait for the real layout result: the 30-option list is taller than the E9 cap, and the
    // popup's height follows that content before the cap is read.
    QTRY_VERIFY_WITH_TIMEOUT(longListView->property("contentHeight").toReal() > 320.5, 3000);
    QTRY_VERIFY_WITH_TIMEOUT(longPopup->property("height").toReal() > oneLineHeight * 1.5, 3000);

    const qreal longPopupHeight = longPopup->property("height").toReal();
    qWarning().noquote() << "COMBOPROBE(long) popup.height=" << longPopupHeight;
    QVERIFY2(longPopupHeight <= 320.5,
             qPrintable(QStringLiteral("popup height %1 exceeds the E9 320px elision cap")
                            .arg(longPopupHeight)));
    QVERIFY2(longPopupHeight > oneLineHeight * 1.5,
             "the long-model popup must also show real rows, not just respect the cap");

    QVERIFY(QMetaObject::invokeMethod(longPopup, "close"));
    QTRY_VERIFY_WITH_TIMEOUT(!longPopup->property("opened").toBool(), 3000);
}

void TstUiSettings::noComboBoxPopupHeightBindsToTheControlsOwnContentItem()
{
    // Recurrence guard for combobox-popup-collapsed: the defect was copy-pasted into TWO sites
    // (SeatHubSelect.qml and SettingsPage.qml's captureWhenBox) before this fix, and nothing
    // stopped a third. A functional test only covering SeatHubSelect would leave that second site,
    // and any future copy-paste, undetected. This scans every QML file the app ships for the
    // literal unqualified pattern, independent of which file it turns up in.
    const QDir dir(guiDir());
    const QStringList qmlFiles = dir.entryList(QStringList() << QStringLiteral("*.qml"), QDir::Files);
    QVERIFY2(!qmlFiles.isEmpty(), "app/gui could not be located from the test binary");

    const QRegularExpression unqualified(
        QStringLiteral("popup\\.height\\s*:\\s*Math\\.min\\(\\s*contentItem\\."));

    for (const QString& name : qmlFiles) {
        const QString source = readSource(dir.filePath(name));
        QVERIFY2(!unqualified.match(source).hasMatch(),
                 qPrintable(name + QStringLiteral(": popup.height binds to the unqualified "
                                                  "contentItem (the CONTROL's own content, not the "
                                                  "popup's) - use popup.contentItem.implicitHeight")));
    }
}

namespace {

// A fresh, isolated `SettingsBridge` for each Plan 05-11 settings test: QSettings is redirected
// to its own temporary directory so no test's writes can leak into another's, and so this suite
// never touches the machine's real preferences (same technique `tst_settings_bridge.cpp` uses).
struct SettingsFixture
{
    QTemporaryDir dir;
    SettingsBridge* bridge;
    FakeSettingsClient* client;

    SettingsFixture()
    {
        QCoreApplication::setOrganizationName(QStringLiteral("SeatHubTest"));
        QCoreApplication::setApplicationName(QStringLiteral("SeatHubUiScreensSettingsTest"));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir.path());
        QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, dir.path());
        // The preferences are one object for the whole run: read them again from the empty store,
        // and give "Match my screen" a made-up screen so no test depends on this PC's.
        StreamingPreferences::get()->reload();
        bridge = new SettingsBridge();
        bridge->setScreenForTests({ 2560, 1440, 144 });
        client = new FakeSettingsClient(bridge);
    }

    ~SettingsFixture()
    {
        delete client;
        delete bridge;
    }
};

// `client` is set at CREATION time (`createWithInitialProperties`, the same technique
// `ProfileScreen.qml`'s own tests already use), matching how `main.qml` actually wires it -
// `SettingsPage { client: seatHub }` inline, never a later `setProperty`. Setting `client` only
// after `component.create()` leaves every row's own `Component.onCompleted: refresh()` looking
// at a still-null bridge, which is a timing gap this page's own components do not otherwise
// guard against (they refresh on the bridge's `valueChanged`, not on the bridge object itself
// being attached later) - not a gap production ever hits, so this test matches production
// instead of instrumenting the components for a case they never see.
QObject* instantiateSettingsPage(QQmlEngine* engine, FakeSettingsClient* client, QString* error)
{
    QQmlComponent component(engine, QUrl::fromLocalFile(guiDir() + QStringLiteral("/SettingsPage.qml")));
    QObject* root = component.createWithInitialProperties(
        { { QStringLiteral("client"), QVariant::fromValue(static_cast<QObject*>(client)) } });
    if (!root && error) {
        *error = component.errorString();
    }
    return root;
}

// The CheckBox for a given row label, found by walking up from the label `Text` until an
// ancestor's subtree contains one - not by `objectName`, which Qt Quick Controls 2's "Basic"
// style CheckBox does not carry through to `QObject::objectName()` in this Qt build (verified:
// a `CheckBox { objectName: "x" }` reports `objectName() == ""` at the C++ boundary here, for
// every CheckBox on the page, not just the Repeater-built ones). Walking the tree structurally
// is what the pre-existing `settingsDropdownElidesLongOptionNames` test already does for a
// ComboBox, and what this does for a CheckBox: no assumption about exactly how many Column
// levels sit between a row's label and its control, so it covers both SeatHubToggle's
// `Row{Column{Text,Text};CheckBox}` shape and the stats group's flatter `Row{Text;CheckBox}`.
QObject* checkBoxNear(QObject* root, const QString& labelText)
{
    for (QObject* text : textItems(root)) {
        if (text->property("text").toString() != labelText) {
            continue;
        }
        QObject* ancestor = text->parent();
        for (int depth = 0; ancestor && depth < 5; depth++, ancestor = ancestor->parent()) {
            for (QObject* child : ancestor->findChildren<QObject*>()) {
                if (child->inherits("QQuickCheckBox")) {
                    return child;
                }
            }
        }
    }
    return nullptr;
}

void collectVisualItems(QQuickItem* item, QList<QQuickItem*>& out)
{
    for (QQuickItem* child : item->childItems()) {
        out.append(child);
        collectVisualItems(child, out);
    }
}

// The CheckBox for one stats-toggle row, found by walking the real (`QQuickItem`) VISUAL tree
// rather than the `QObject` tree `checkBoxNear`/`findChildren` walk. This is not a style choice:
// `Repeater` sets each delegate's `QQuickItem::parentItem()` (its rendering parent) to the
// Repeater's own parent, but does NOT reparent the delegate's `QObject::parent()` to match -
// verified empirically here (a Repeater reporting `count: 11` whose own `QObject::findChildren`
// returns 4, and whose parent Column's `findChildren` returns 0 of the 11 labels). Every other
// helper in this file (`textItems`, `checkBoxNear`) walks `QObject::children()`, which is why
// they see every statically declared row perfectly well and would see none of a Repeater's.
QObject* statsCheckBoxFor(QQuickItem* root, const QString& labelText)
{
    QList<QQuickItem*> all;
    collectVisualItems(root, all);
    for (QQuickItem* candidate : all) {
        if (candidate->property("text").toString() != labelText) {
            continue;
        }
        for (QQuickItem* ancestor = candidate->parentItem(); ancestor;
             ancestor = ancestor->parentItem()) {
            QList<QQuickItem*> siblings;
            collectVisualItems(ancestor, siblings);
            for (QQuickItem* sibling : siblings) {
                if (sibling->inherits("QQuickCheckBox")) {
                    return sibling;
                }
            }
        }
    }
    return nullptr;
}

// Every stats-toggle CheckBox, keyed by the bridge's own key (via its label - see
// `statsCheckBoxFor` for why this cannot use `checkBoxNear`). One entry per key
// `statsToggleKeys()` names.
QHash<QString, QObject*> statsCheckBoxesByKey(QObject* rootObject, SettingsBridge* bridge)
{
    QHash<QString, QObject*> out;
    QQuickItem* root = qobject_cast<QQuickItem*>(rootObject);
    if (!root) {
        return out;
    }
    for (const QString& key : bridge->statsToggleKeys()) {
        QObject* box = statsCheckBoxFor(root, bridge->statsToggleLabel(key));
        if (box) {
            out.insert(key, box);
        }
    }
    return out;
}

// The settings row (a SeatHubSelect or SeatHubNumberField) carrying a given `title` - the label
// the user reads. Every row on the page has a unique title, so the title alone identifies one, the
// same way `checkBoxNear` finds a control by its label rather than by an objectName the Basic-style
// controls do not carry to the C++ boundary in this Qt build. A hidden row is still in the object
// tree, so this finds the Custom fields whether or not they are visible.
QObject* itemByTitle(QObject* root, const QString& title)
{
    for (QObject* child : root->findChildren<QObject*>()) {
        if (child->metaObject()->indexOfProperty("title") >= 0
            && child->property("title").toString() == title) {
            return child;
        }
    }
    return nullptr;
}

// The real ComboBox inside a SeatHubSelect row.
QObject* comboInside(QObject* row)
{
    for (QObject* item : row->findChildren<QObject*>()) {
        if (item->inherits("QQuickComboBox")) {
            return item;
        }
    }
    return nullptr;
}

} // namespace

void TstUiSettings::settingsPageRendersTheSevenUpstreamSectionsInOrder()
{
    SettingsFixture fixture;
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    QString error;
    QScopedPointer<QObject> root(instantiateSettingsPage(&engine, fixture.client, &error));
    QVERIFY2(root, qPrintable(error));

    // D-24: upstream's own sections in upstream's own order. S11 draws Host and UI as one card and
    // adds the cards for reports and stats.
    const QStringList sections = { QStringLiteral("Basic Settings"), QStringLiteral("Audio Settings"),
                                   QStringLiteral("Host & UI Settings"), QStringLiteral("Input Settings"),
                                   QStringLiteral("Gamepad Settings"), QStringLiteral("Advanced Settings"),
                                   QStringLiteral("Reports"),
                                   QStringLiteral("Show performance stats while streaming") };
    QList<QObject*> items = textItems(root.data());
    QList<int> positions;
    for (const QString& section : sections) {
        int position = -1;
        for (int i = 0; i < items.size(); i++) {
            if (items.at(i)->property("text").toString() != section) {
                continue;
            }
            const QFont font = items.at(i)->property("font").value<QFont>();
            if (font.weight() == QFont::Bold) { // a card's title
                position = i;
                break;
            }
        }
        QVERIFY2(position >= 0, qPrintable(QStringLiteral("SettingsPage must render the ")
                                          + section + QStringLiteral(" heading (D-24)")));
        positions.append(position);
    }
    for (int i = 1; i < positions.size(); i++) {
        QVERIFY2(positions.at(i) > positions.at(i - 1),
                 qPrintable(QStringLiteral("section out of upstream order at ") + sections.at(i)));
    }

    // The way back Task 2 asks for.
    bool sawBack = false;
    for (QObject* item : items) {
        if (item->property("text").toString() == QStringLiteral("Back")) {
            sawBack = true;
            break;
        }
    }
    QVERIFY2(sawBack, "the settings page must offer a way back to the home view");
}

void TstUiSettings::aSettingsRowD25RemovesRendersNoRowAtAll()
{
    SettingsFixture fixture;
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    QString error;
    QScopedPointer<QObject> root(instantiateSettingsPage(&engine, fixture.client, &error));
    QVERIFY2(root, qPrintable(error));

    // D-25/D-25a: not disabled, not behind a disclosure - not rendered at all. Five forced rows
    // plus the derived `showperfoverlay` (replaced by the stats group, not a row of its own).
    const QStringList removedLabels = {
        QStringLiteral("Language"),
        QStringLiteral("Discord Rich Presence integration"),
        QStringLiteral("Automatically find PCs on the local network (Recommended)"),
        QStringLiteral("Automatically detect blocked connections (Recommended)"),
        QStringLiteral("Quit app on host PC after ending stream"),
    };
    for (QObject* item : textItems(root.data())) {
        const QString text = item->property("text").toString();
        for (const QString& removed : removedLabels) {
            QVERIFY2(text != removed,
                     qPrintable(QStringLiteral("a removed row must not render at all: ") + removed));
        }
    }

    // And no leftover "Managed by SeatHub" disclosure section (Phase 3's pattern, prohibited now).
    for (QObject* item : textItems(root.data())) {
        QVERIFY2(item->property("text").toString() != QStringLiteral("Managed by SeatHub"),
                 "removed rows must not be disclosed on screen; the audit carries them instead");
    }
}

void TstUiSettings::theStatsGroupRendersOneToggleAndTheyDefaultOff()
{
    SettingsFixture fixture;
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    QString error;
    QScopedPointer<QObject> root(instantiateSettingsPage(&engine, fixture.client, &error));
    QVERIFY2(root, qPrintable(error));

    // The group's own title.
    bool sawGroupTitle = false;
    for (QObject* item : textItems(root.data())) {
        if (item->property("text").toString() == QStringLiteral("Show performance stats while streaming")) {
            sawGroupTitle = true;
            break;
        }
    }
    QVERIFY2(sawGroupTitle, "the stats group title must be upstream's own label");

    // D-23/OD-03: one toggle per line, eleven of them. D-10 (Plan 16, `06.6-16-PLAN.md`) ticks
    // three of them by default (RES/FPS/LATENCY, "the essentials any person understands"); the
    // other eight are off. Found through the real (visual) item tree, not
    // `QObject::findChildren` - see `statsCheckBoxFor`'s comment for why a Repeater's own
    // delegates are invisible to that walk.
    const QStringList keys = fixture.bridge->statsToggleKeys();
    QCOMPARE(keys.size(), 11);
    const QHash<QString, QObject*> boxes = statsCheckBoxesByKey(root.data(), fixture.bridge);
    QCOMPARE(boxes.size(), 11);
    const QStringList onByDefault = { QStringLiteral("statsVideoStream"),
                                      QStringLiteral("statsRenderingFrameRate"),
                                      QStringLiteral("statsNetworkLatency") };
    for (auto it = boxes.constBegin(); it != boxes.constEnd(); ++it) {
        const bool expectedChecked = onByDefault.contains(it.key());
        QVERIFY2(it.value()->property("checked").toBool() == expectedChecked,
                 qPrintable(QStringLiteral("stats toggle default mismatch: ") + it.key()));
    }

    // Each toggle's own label is Moonlight's own line text (`copy.md` § Settings), with no
    // number in it (OD-03) - `statsCheckBoxesByKey` already proved a control exists for
    // "Average network latency" specifically, since it is one of the eleven keys.
    QVERIFY2(boxes.contains(QStringLiteral("statsNetworkLatency")),
             "a stats toggle must be labelled with the line's own text");
}

void TstUiSettings::theHostSpeakerRowIsPresentAndEditableAtUpstreamsDefault()
{
    SettingsFixture fixture;
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    // Upstream's own default: `playAudioOnHost = false`, shown checked (host muted) because the
    // row is the inverse of the stored key (D-25a).
    QCOMPARE(fixture.bridge->getValue(QStringLiteral("hostaudio")).toBool(), true);

    QString error;
    QScopedPointer<QObject> root(instantiateSettingsPage(&engine, fixture.client, &error));
    QVERIFY2(root, qPrintable(error));

    QObject* checkbox = checkBoxNear(root.data(), QStringLiteral("Mute host PC speakers while streaming"));
    QVERIFY2(checkbox, "D-25a: the host-speaker row must be present");
    QVERIFY2(checkbox->property("checked").toBool(), "must ship checked, upstream's own default");
    QVERIFY2(checkbox->property("enabled").toBool(), "D-25a: the row must stay user-editable");
}

void TstUiSettings::theStreamingBannerAndNegotiatedFallbackStillRenderOnTheRebuiltPage()
{
    SettingsFixture fixture;
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    QString error;
    QScopedPointer<QObject> root(instantiateSettingsPage(&engine, fixture.client, &error));
    QVERIFY2(root, qPrintable(error));

    auto bannerVisible = [&]() {
        for (QObject* item : textItems(root.data())) {
            if (item->property("text").toString()
                == QStringLiteral("You're streaming. These settings can't be changed until the session ends.")) {
                return item->property("visible").toBool();
            }
        }
        return false;
    };
    QVERIFY2(!bannerVisible(), "the banner must be hidden while writable");

    fixture.bridge->setStreamingActive(true);
    QVERIFY2(bannerVisible(), "Pitfall 6: the banner must show while a session is streaming");

    fixture.bridge->setStreamingActive(false);
    QVERIFY2(!bannerVisible(), "the banner must clear once the session ends");

    // D-14: a fallback the engine negotiated is shown beside the saved value, in SeatHub's own
    // words, without rewriting what was saved.
    fixture.bridge->noteLaunchWarning(QStringLiteral("Your host PC doesn't support HDR streaming."));
    bool sawWarning = false;
    for (QObject* item : textItems(root.data())) {
        if (item->property("text").toString()
            == QStringLiteral("The PC can't use HDR, so pick another value.")) {
            // Drawn as a yellow strip under the row.
            sawWarning = item->property("visible").toBool() && item->parent()
                && item->parent()->property("warn").toBool();
            break;
        }
    }
    QVERIFY2(sawWarning, "a negotiated fallback must render beside the saved value");
}

void TstUiSettings::noSettingsPageStringCarriesTheUpstreamBrand()
{
    SettingsFixture fixture;
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    QString error;
    QScopedPointer<QObject> root(instantiateSettingsPage(&engine, fixture.client, &error));
    QVERIFY2(root, qPrintable(error));

    for (QObject* item : textItems(root.data())) {
        const QString text = item->property("text").toString();
        QVERIFY2(!text.contains(QStringLiteral("Moonlight")),
                 qPrintable(QStringLiteral("a rendered string carries the upstream brand: ") + text));
    }
}

// D-14, ADR-0063, screens.md § 27 permitted change 4: the one plain-text disclosure sentence
// under the page title - no switch, no link, verbatim from copy.md § Settings.
void TstUiSettings::theSettingsPageShowsTheLogsQualityAndCrashReportsDisclosureSentence()
{
    ReportingConsentFixture consent(true);
    SettingsFixture fixture;
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    QString error;
    QScopedPointer<QObject> root(instantiateSettingsPage(&engine, fixture.client, &error));
    QVERIFY2(root, qPrintable(error));

    int found = 0;
    bool oldFound = false;
    for (QObject* item : textItems(root.data())) {
        if (item->property("text").toString()
            == QStringLiteral(
                "RentaPC sends diagnostic logs, stream quality numbers and crash reports to us so we can fix problems.")) {
            ++found;
        }
        oldFound |= item->property("text").toString() == QStringLiteral(
            "SeatHub sends diagnostic logs and crash reports to SevenHills so we can fix problems.");
    }
    QCOMPARE(found, 1);
    QVERIFY2(!oldFound, "the old disclosure must not survive beside the updated one");
}

namespace {

const QString kReportingLabel = QStringLiteral("Send crash reports, logs and session evidence");

const QString kReportingOn = QStringLiteral(
    "RentaPC sends crash reports and logs to Sentry, and stream quality numbers and session evidence to us, to help us fix problems.");

const QString kReportingOff = QStringLiteral(
    "Nothing in that list leaves your PC. We can't give proper support for errors with this turned off.");

const QString kReportingEffect = QStringLiteral(
    "This takes full effect the next time you start RentaPC.");

const QString kTopLineOn = QStringLiteral(
    "RentaPC sends diagnostic logs, stream quality numbers and crash reports to us so we can fix problems.");

const QString kTopLineOff = QStringLiteral(
    "You turned reports off. Crash reports stop once RentaPC has been restarted.");

int countText(QObject* root, const QString& text)
{
    int found = 0;
    for (QObject* item : textItems(root)) {
        found += item->property("text").toString() == text ? 1 : 0;
    }
    return found;
}

} // namespace

// ADR-0107, screens.md § 27, copy.md § Settings: ONE labelled row in the first column shows the
// recorded choice (ticked on a fresh install, unticked once the customer said no) and states what
// leaves the PC - and the effective-time sentence - from the recorded value, never from a server.
void TstUiSettings::theSettingsPageHasOneReportingRowThatShowsTheRecordedChoice()
{
    for (const bool send : { true, false }) {
        ReportingConsentFixture consent(send);
        SettingsFixture fixture;
        QQuickStyle::setStyle(QStringLiteral("Basic"));
        QQmlEngine engine;
        registerTokenSingletons(&engine);

        QString error;
        QScopedPointer<QObject> root(instantiateSettingsPage(&engine, fixture.client, &error));
        QVERIFY2(root, qPrintable(error));

        QCOMPARE(countText(root.data(), kReportingLabel), 1);
        QCOMPARE(countText(root.data(), send ? kReportingOn : kReportingOff), 1);
        QCOMPARE(countText(root.data(), send ? kReportingOff : kReportingOn), 0);
        QCOMPARE(countText(root.data(), kReportingEffect), 1);
        QCOMPARE(countText(root.data(), QStringLiteral("Reports")), 1);

        QObject* box = checkBoxNear(root.data(), kReportingLabel);
        QVERIFY2(box, "the reporting row has its check box");
        QCOMPARE(box->property("checked").toBool(), send);
        // Like every row on the page it is editable when no stream runs (the fixture is writable).
        QVERIFY(box->property("enabled").toBool());
    }
}

// The row records through the same store the setup window wrote, and the text flips with it.
void TstUiSettings::changingTheReportingRowRecordsTheChoiceAndStatesWhenItTakesEffect()
{
    ReportingConsentFixture consent(true);
    SettingsFixture fixture;
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    QString error;
    QScopedPointer<QObject> root(instantiateSettingsPage(&engine, fixture.client, &error));
    QVERIFY2(root, qPrintable(error));

    QObject* box = checkBoxNear(root.data(), kReportingLabel);
    QVERIFY(box);
    QVERIFY(ReportingConsent::coveredUploadsAllowed());

    // A user click sets `checked` and then emits `toggled`; do the same two steps.
    box->setProperty("checked", false);
    QMetaObject::invokeMethod(box, "toggled");

    QVERIFY(!ReportingConsent::coveredUploadsAllowed());
    const reporting_consent_store::Record stored = reporting_consent_store::read();
    QVERIFY(stored.recorded);
    QVERIFY(!stored.send);
    QCOMPARE(stored.noticeVersion, reporting_consent_store::kCurrentNoticeVersion);
    QCOMPARE(countText(root.data(), kReportingOff), 1);
    QCOMPARE(countText(root.data(), kReportingOn), 0);
    QCOMPARE(countText(root.data(), kReportingEffect), 1);

    box->setProperty("checked", true);
    QMetaObject::invokeMethod(box, "toggled");
    QVERIFY(ReportingConsent::coveredUploadsAllowed());
    QVERIFY(reporting_consent_store::read().send);
    QCOMPARE(countText(root.data(), kReportingOn), 1);
}

void TstUiSettings::test_slider_allows_150_mbps()
{
    SettingsFixture fixture;
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    QString error;
    QScopedPointer<QObject> root(instantiateSettingsPage(&engine, fixture.client, &error));
    QVERIFY2(root, qPrintable(error));

    QObject* bitrateSlider = root->findChild<QObject*>(QStringLiteral("bitrateSlider"));
    if (!bitrateSlider) {
        for (QObject* object : root->findChildren<QObject*>()) {
            if (object->property("stepSize").isValid() && object->property("from").isValid() && object->property("to").isValid()) {
                if (object->property("from").toInt() == 500) {
                    bitrateSlider = object;
                    break;
                }
            }
        }
    }
    QVERIFY2(bitrateSlider, "bitrate slider starting at 500 kbps must be present on SettingsPage");
    QCOMPARE(bitrateSlider->property("from").toInt(), 500);
    QCOMPARE(bitrateSlider->property("to").toInt(), 150000);
    QCOMPARE(bitrateSlider->property("stepSize").toInt(), 500);
}

void TstUiSettings::theNoticeShowsItsTextAndOneOK()
{
    QQmlEngine engine; registerTokenSingletons(&engine);
    FakeShellClient client;
    QString error;
    // Source existence is the intentional RED assertion, not a QML import failure.
    QVERIFY2(QFile::exists(guiDir() + "/DiagnosticsNotice.qml"), "the frozen diagnostics notice is not implemented");
    QScopedPointer<QObject> notice(instantiate(&engine, "DiagnosticsNotice.qml", &error));
    QVERIFY2(notice, qPrintable(error));
    QVERIFY(notice->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));
    client.setDiagnosticsNoticePending(true);
    QVERIFY(findVisibleTextItem(notice.data(), "What RentaPC sends us"));
    QVERIFY(findVisibleTextItem(notice.data(), "While you play, RentaPC sends us how the stream is running: frame rate, delay, lost frames and picture size. If an update fails, it also sends a short note about what went wrong. It never sends your PIN, password, email or phone number, or the address of the PC you rent."));
    int buttons = 0;
    for (QObject* child : notice->findChildren<QObject*>()) {
        if (child->inherits("QQuickButton")) {
            ++buttons; QCOMPARE(child->property("text").toString(), QStringLiteral("Got it"));
        }
        QVERIFY(!child->inherits("QQuickSwitch"));
    }
    QCOMPARE(buttons, 1);
    QVERIFY(!readSource(guiDir() + "/DiagnosticsNotice.qml").contains("openUrlExternally"));
}

void TstUiSettings::theNoticeIsHiddenWhileStreamingConnectingOrAnUpdateOfferIsUp()
{
    QQmlEngine engine; registerTokenSingletons(&engine);
    FakeShellClient client;
    QVERIFY2(QFile::exists(guiDir() + "/DiagnosticsNotice.qml"), "the diagnostics notice is not implemented");
    QString error;
    QScopedPointer<QObject> notice(instantiate(&engine, "DiagnosticsNotice.qml", &error));
    QVERIFY2(notice, qPrintable(error));
    notice->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client)));
    QObject* panel = notice->findChild<QObject*>("diagnosticsPanel"); QVERIFY(panel);
    // The facade owns eligibility (the real state transitions are tested in tst_facade_wiring).
    for (const QString& state : QStringList{"signed_out", "connecting", "streaming", "required offer", "optional offer"}) {
        client.setDiagnosticsNoticePending(false);
        QVERIFY2(!effectivelyVisible(panel), qPrintable(state));
        client.setDiagnosticsNoticePending(true);
        QVERIFY(effectivelyVisible(panel));
    }
}

void TstUiSettings::okAcknowledgesAndEnterActivates()
{
    QQmlEngine engine; registerTokenSingletons(&engine);
    FakeShellClient client;
    QVERIFY2(QFile::exists(guiDir() + "/DiagnosticsNotice.qml"), "the diagnostics notice is not implemented");
    QString error;
    QScopedPointer<QObject> notice(instantiate(&engine, "DiagnosticsNotice.qml", &error));
    QVERIFY2(notice, qPrintable(error));
    auto* item = qobject_cast<QQuickItem*>(notice.data()); QVERIFY(item);
    QQuickWindow window; window.resize(960, 640); item->setParentItem(window.contentItem());
    notice->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client)));
    window.show(); QVERIFY(QTest::qWaitForWindowExposed(&window));
    window.requestActivate(); QVERIFY(QTest::qWaitForWindowActive(&window));
    auto* ok = notice->findChild<QQuickItem*>("diagnosticsOK"); QVERIFY(ok);
    QObject* panel = notice->findChild<QObject*>("diagnosticsPanel"); QVERIFY(panel);
    int acknowledgements = 0;
    for (const auto key : {Qt::Key_Return, Qt::Key_Space}) {
        client.setDiagnosticsNoticePending(true);
        QTRY_VERIFY(ok->hasActiveFocus()); // no test-side focus repair
        QTest::keyClick(&window, Qt::Key_Escape);
        QVERIFY(effectivelyVisible(panel)); QCOMPARE(client.acknowledgements(), acknowledgements);
        QTest::keyClick(&window, key);
        QCOMPARE(client.acknowledgements(), ++acknowledgements);
        QVERIFY(!effectivelyVisible(panel));
    }
    client.setDiagnosticsNoticePending(true);
    QTRY_VERIFY(ok->hasActiveFocus());
    window.grabWindow(); // the button's place is known once a frame is drawn
    QTest::mouseClick(&window, Qt::LeftButton, Qt::NoModifier,
                     ok->mapToScene(QPointF(ok->width()/2, ok->height()/2)).toPoint());
    QCOMPARE(client.acknowledgements(), ++acknowledgements);
    QVERIFY(!effectivelyVisible(panel));
}

void TstUiSettings::theMainWindowHostsTheNotice()
{
    const QString main = readSource(guiDir() + "/main.qml");
    const int start = main.indexOf("\n    DiagnosticsNotice {");
    QVERIFY2(start >= 0, "notice must be a direct window child outside the Loader");
    const int end = main.indexOf("\n    }", start);
    QVERIFY(end > start);
    QVERIFY(main.mid(start, end - start).contains("client: seatHub"));
    QVERIFY(start > main.indexOf("\n    SignedOutNotice {"));
    QVERIFY(start < main.indexOf("\n    ForcedUpdateModal {"));
    QVERIFY(readSource(guiDir() + "/../qml.qrc").contains("<file>gui/DiagnosticsNotice.qml</file>"));
    QQmlEngine engine; registerTokenSingletons(&engine);
    QString error; QScopedPointer<QObject> notice(instantiate(&engine, "DiagnosticsNotice.qml", &error));
    QVERIFY2(notice, qPrintable(error));
    QVERIFY(notice->property("z").toReal() < 1000);
}

void TstUiSettings::customResolutionSelectionRevealsAndPersistsTheWidthHeightFields()
{
    // custom-resolution-fps-dead: picking "Custom" in the Resolution dropdown must reveal the
    // Custom width and Custom height fields, and they must STAY revealed while width/height are
    // edited to a preset-matching pair. "Custom" was a value DERIVED from the stored pair, never a
    // requestable mode: setResolutionPreset("Custom") stored nothing and emitted no valueChanged
    // while the values still matched a preset, so refreshDerived() never ran and the fields'
    // `visible` gate (bound to page.customResolution) never turned true. No prior test drove the
    // select to "Custom" or asserted the fields appear, which is how this shipped.
    SettingsFixture fixture;
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    // Start on a listed size - the reported starting state, and the one the derive-only bug needs:
    // resolutionPreset() returns the size, so the pre-fix "Custom" write is a silent no-op.
    fixture.bridge->setValue(QStringLiteral("width"), 1280);
    fixture.bridge->setValue(QStringLiteral("height"), 720);
    QCOMPARE(fixture.bridge->resolutionPreset(), QStringLiteral("1280x720"));

    QString error;
    QScopedPointer<QObject> root(instantiateSettingsPage(&engine, fixture.client, &error));
    QVERIFY2(root, qPrintable(error));

    QObject* resolutionSelect = itemByTitle(root.data(), QStringLiteral("Resolution"));
    QVERIFY2(resolutionSelect, "the Basic Settings section must render a Resolution select");
    QObject* widthField = itemByTitle(root.data(), QStringLiteral("Custom width"));
    QObject* heightField = itemByTitle(root.data(), QStringLiteral("Custom height"));
    // Exist regardless of visibility - a hidden Item is still in the object tree. The bug is that
    // they never become visible, not that they are absent (guards a vacuous "object exists" pass).
    QVERIFY2(widthField, "the Custom width field must exist in the page tree");
    QVERIFY2(heightField, "the Custom height field must exist in the page tree");

    // Anchor the visibility reads: the Resolution select is unconditionally visible in this same
    // instantiation, so a `visible:false` reading on the Custom fields is the real bug, not a dead
    // or unrealized item tree.
    QVERIFY2(effectivelyVisible(resolutionSelect),
             "the Resolution select must be visible - anchors the fields' visibility reads");

    // Pre-reveal: at a preset start the Custom fields are correctly hidden.
    QVERIFY2(!widthField->property("visible").toBool(), "Custom width starts hidden at a preset");
    QVERIFY2(!heightField->property("visible").toBool(), "Custom height starts hidden at a preset");

    // Drive the real ComboBox the way the user does: select "Custom" and fire activated, which runs
    // SeatHubSelect.onActivated -> edited("Custom") -> the page's onEdited handler -> the select's
    // own refresh(). A bare edited() emit would skip that trailing refresh and leave the
    // dropdown-display half of the fix (the select must show "Custom", not snap back) untested.
    QObject* combo = comboInside(resolutionSelect);
    QVERIFY2(combo, "the Resolution select must render a real ComboBox");
    const int customIdx = fixture.bridge->resolutionPresets().indexOf(QStringLiteral("Custom"));
    QVERIFY2(customIdx >= 0, "the resolution options must offer Custom");
    QVERIFY(combo->setProperty("currentIndex", customIdx));
    QVERIFY2(QMetaObject::invokeMethod(combo, "activated", Q_ARG(int, customIdx)),
             "could not fire the Resolution ComboBox's activated signal");

    // (a) picking Custom reveals BOTH fields - the reported failure. RED on today's code (they stay
    // hidden, the "Custom" write being a silent no-op from a preset start).
    QVERIFY2(widthField->property("visible").toBool(), "picking Custom must reveal Custom width");
    QVERIFY2(heightField->property("visible").toBool(), "picking Custom must reveal Custom height");
    QVERIFY(effectivelyVisible(widthField));
    QVERIFY(effectivelyVisible(heightField));
    // The dropdown must DISPLAY Custom, not snap back to "720p" for the still-preset stored pair.
    QCOMPARE(resolutionSelect->property("value").toString(), QStringLiteral("Custom"));

    // (b) the fields STAY visible while width/height are edited to a PRESET-MATCHING pair (1080p) -
    // the mid-edit-vanish a refreshDerived()-from-the-pair-only fix leaves. Prove the pair really
    // matches a preset first, or this guard - the one that separates the real fix from the naive
    // one - passes vacuously.
    fixture.bridge->setValue(QStringLiteral("width"), 1920);
    fixture.bridge->setValue(QStringLiteral("height"), 1080);
    QCOMPARE(fixture.bridge->resolutionPreset(), QStringLiteral("1920x1080"));
    QVERIFY2(widthField->property("visible").toBool(),
             "Custom width must stay visible while editing to a preset-matching pair");
    QVERIFY2(heightField->property("visible").toBool(),
             "Custom height must stay visible while editing to a preset-matching pair");

    // (c) picking a concrete preset hides the fields again and stores that preset.
    const int idx720 = fixture.bridge->resolutionPresets().indexOf(QStringLiteral("1280x720"));
    QVERIFY(idx720 >= 0);
    QVERIFY(combo->setProperty("currentIndex", idx720));
    QVERIFY(QMetaObject::invokeMethod(combo, "activated", Q_ARG(int, idx720)));
    QVERIFY2(!widthField->property("visible").toBool(), "picking a preset must hide Custom width");
    QVERIFY2(!heightField->property("visible").toBool(), "picking a preset must hide Custom height");
    QCOMPARE(fixture.bridge->resolutionPreset(), QStringLiteral("1280x720"));
    QCOMPARE(resolutionSelect->property("value").toString(), QStringLiteral("1280x720"));
}

void TstUiSettings::customFrameRateSelectionRevealsAndPersistsTheFpsField()
{
    // custom-resolution-fps-dead, the Frame rate half: identical derive-only bug in
    // setFrameRatePreset("Custom") (settings_bridge.cpp), gating the Custom frame rate field.
    SettingsFixture fixture;
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    // Start on a listed rate (60 at 1920x1080).
    fixture.bridge->setValue(QStringLiteral("width"), 1920);
    fixture.bridge->setValue(QStringLiteral("height"), 1080);
    fixture.bridge->setValue(QStringLiteral("fps"), 60);
    QCOMPARE(fixture.bridge->frameRatePreset(), QStringLiteral("60"));

    QString error;
    QScopedPointer<QObject> root(instantiateSettingsPage(&engine, fixture.client, &error));
    QVERIFY2(root, qPrintable(error));

    QObject* frameRateSelect = itemByTitle(root.data(), QStringLiteral("Frame rate"));
    QVERIFY2(frameRateSelect, "the Basic Settings section must render a Frame rate select");
    QObject* fpsField = itemByTitle(root.data(), QStringLiteral("Custom frame rate"));
    QVERIFY2(fpsField, "the Custom frame rate field must exist in the page tree");
    QVERIFY2(effectivelyVisible(frameRateSelect),
             "the Frame rate select must be visible - anchors the field's visibility reads");
    QVERIFY2(!fpsField->property("visible").toBool(), "Custom frame rate starts hidden at a preset");

    QObject* combo = comboInside(frameRateSelect);
    QVERIFY2(combo, "the Frame rate select must render a real ComboBox");
    const int customIdx = fixture.bridge->frameRatePresets().indexOf(QStringLiteral("Custom"));
    QVERIFY2(customIdx >= 0, "the frame-rate options must offer Custom");
    QVERIFY(combo->setProperty("currentIndex", customIdx));
    QVERIFY2(QMetaObject::invokeMethod(combo, "activated", Q_ARG(int, customIdx)),
             "could not fire the Frame rate ComboBox's activated signal");

    // (a) picking Custom reveals the fps field. RED on today's code.
    QVERIFY2(fpsField->property("visible").toBool(), "picking Custom must reveal the fps field");
    QVERIFY(effectivelyVisible(fpsField));
    QCOMPARE(frameRateSelect->property("value").toString(), QStringLiteral("Custom"));

    // (b) the field STAYS visible while fps is edited to a listed rate (75). Prove the value is
    // listed first.
    fixture.bridge->setValue(QStringLiteral("fps"), 75);
    QCOMPARE(fixture.bridge->frameRatePreset(), QStringLiteral("75"));
    QVERIFY2(fpsField->property("visible").toBool(),
             "the fps field must stay visible while editing to a preset-matching value");

    // (c) picking a concrete preset hides the field again and stores that preset.
    const int idx60 = fixture.bridge->frameRatePresets().indexOf(QStringLiteral("60"));
    QVERIFY(idx60 >= 0);
    QVERIFY(combo->setProperty("currentIndex", idx60));
    QVERIFY(QMetaObject::invokeMethod(combo, "activated", Q_ARG(int, idx60)));
    QVERIFY2(!fpsField->property("visible").toBool(), "picking a preset must hide the fps field");
    QCOMPARE(fixture.bridge->frameRatePreset(), QStringLiteral("60"));
    QCOMPARE(frameRateSelect->property("value").toString(), QStringLiteral("60"));
}

void TstUiSettings::aStoredCustomResolutionOrFrameRateShowsItsFieldsOnLoad()
{
    // (d): a stored pair/value that is already non-preset (genuinely custom) must show its fields
    // on load - the one path that worked before the fix, kept as a regression guard so a future
    // change to refreshDerived() cannot silently break it.
    SettingsFixture fixture;
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    // Unlisted values: 1366x768 is not a listed size, and 100 is not a rate of 1280x720, the size
    // the PC gives in its place.
    fixture.bridge->setValue(QStringLiteral("width"), 1366);
    fixture.bridge->setValue(QStringLiteral("height"), 768);
    fixture.bridge->setValue(QStringLiteral("fps"), 100);
    QCOMPARE(fixture.bridge->resolutionPreset(), QStringLiteral("Custom"));
    QCOMPARE(fixture.bridge->frameRatePreset(), QStringLiteral("Custom"));

    QString error;
    QScopedPointer<QObject> root(instantiateSettingsPage(&engine, fixture.client, &error));
    QVERIFY2(root, qPrintable(error));

    QObject* widthField = itemByTitle(root.data(), QStringLiteral("Custom width"));
    QObject* heightField = itemByTitle(root.data(), QStringLiteral("Custom height"));
    QObject* fpsField = itemByTitle(root.data(), QStringLiteral("Custom frame rate"));
    QVERIFY(widthField && heightField && fpsField);
    QVERIFY2(widthField->property("visible").toBool(), "a stored custom pair must show Custom width on load");
    QVERIFY2(heightField->property("visible").toBool(), "a stored custom pair must show Custom height on load");
    QVERIFY2(fpsField->property("visible").toBool(), "a stored custom fps must show the fps field on load");

    // And the selects display Custom for the custom stored state.
    QObject* resolutionSelect = itemByTitle(root.data(), QStringLiteral("Resolution"));
    QObject* frameRateSelect = itemByTitle(root.data(), QStringLiteral("Frame rate"));
    QVERIFY(resolutionSelect && frameRateSelect);
    QCOMPARE(resolutionSelect->property("value").toString(), QStringLiteral("Custom"));
    QCOMPARE(frameRateSelect->property("value").toString(), QStringLiteral("Custom"));
}

void TstUiSettings::checkSettingsAt(const QSize& size)
{
    const QString where = QStringLiteral("Settings at ") + sizeLabel(size);
    ReportingConsentFixture consent(true);
    SettingsFixture fixture;
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    Hosted host;
    QString error;
    QScopedPointer<QObject> screen(instantiateSettingsPage(&engine, fixture.client, &error));
    QVERIFY2(screen, qPrintable(error));
    QVERIFY2(host.show(screen.data(), size, kSignedInHeaderPx), qPrintable(where));

    // The page is local preferences read synchronously: no empty, loading or error state arises, and
    // the page says only what screens.md §27 allows under its title - the one disclosure sentence.
    QVERIFY2(seesText(screen.data(), QStringLiteral("Settings")), qPrintable(where));
    QVERIFY2(seesText(screen.data(),
                      QStringLiteral("RentaPC sends diagnostic logs, stream quality numbers and crash reports "
                                     "to us so we can fix problems.")),
             qPrintable(where));
    QVERIFY2(!seesText(screen.data(), QStringLiteral("Changes are saved immediately and apply to your next stream.")),
             "§27 allows no line of the page's own under the title besides the disclosure");
    // Nothing a developer wrote for a developer reaches a customer: every description is Moonlight's own
    // line (with "Moonlight" read as "SeatHub"), a plain sentence.
    static const QRegularExpression developerWords(
        QStringLiteral("upstream|merges the|\\bkeys?\\b|capturesyskeys|streamsettings|engine's|\\bQSettings\\b"),
        QRegularExpression::CaseInsensitiveOption);
    for (QObject* object : visualTree(screen.data())) {
        const QMetaObject* meta = object->metaObject();
        if (meta->indexOfProperty("text") < 0 || meta->indexOfProperty("font") < 0) {
            continue;
        }
        const QString text = object->property("text").toString();
        // S11's own words: here "keys" are the ones on the keyboard.
        if (text == QStringLiteral("Sends Alt+Tab and Windows keys to the remote PC.")) {
            continue;
        }
        QVERIFY2(!text.contains(developerWords),
                 qPrintable(where + QStringLiteral(": developer wording on a customer screen: ") + text));
    }

    // Stream quality is chosen here and nowhere else: the resolution, frame rate and bitrate rows exist
    // on this page (the other screens are held to the opposite in their own checks).
    for (const QString& row : { QStringLiteral("Resolution"), QStringLiteral("Frame rate"),
                                QStringLiteral("Video bitrate") }) {
        QVERIFY2(itemByTitle(screen.data(), row), qPrintable(where + QStringLiteral(": ") + row));
    }

    // Accessible names: each row names its control as a group around it, and every control on the page
    // - shown or reached by a Custom field - has a name of its own or from that group.
    int namedRows = 0;
    for (QObject* object : visualTree(screen.data())) {
        const QMetaObject* meta = object->metaObject();
        if (meta->indexOfProperty("title") < 0 || meta->indexOfProperty("bridge") < 0) {
            continue;
        }
        ++namedRows;
        const QString title = object->property("title").toString();
        QVERIFY2(!title.isEmpty(), qPrintable(where));
        QCOMPARE(accessibleName(object), title);
        QCOMPARE(accessibleRole(object), int(QAccessible::Grouping));
    }
    QVERIFY2(namedRows >= 25, qPrintable(where + QStringLiteral(": rows found ") + QString::number(namedRows)));
    QVERIFY2(unnamedControls(screen.data(), false).isEmpty(),
             qPrintable(where + QStringLiteral(": ") + unnamedControls(screen.data(), false).join(", ")));
    // S11: every on/off control is drawn as the 38x22 switch.
    int switches = 0;
    for (QObject* object : visualTree(screen.data())) {
        auto* box = qobject_cast<QQuickItem*>(object);
        if (!box || !box->inherits("QQuickCheckBox")) {
            continue;
        }
        ++switches;
        QCOMPARE(box->width(), 38.0);
        QCOMPARE(box->height(), 22.0);
    }
    QVERIFY2(switches >= 25, qPrintable(where + QStringLiteral(": switches ") + QString::number(switches)));

    // Keyboard order: every stop is a real, named control, there are no duplicates, and the way back is
    // the last stop. While a stream runs nothing is editable, so only the way back is left.
    const QStringList stops = host.tabOrder();
    QVERIFY2(stops.size() > 20, qPrintable(stops.join(" | ")));
    QCOMPARE(stops.last(), QStringLiteral("Back"));
    for (const QString& stop : stops) {
        QVERIFY2(!stop.startsWith(QLatin1Char('(')), qPrintable(where + QStringLiteral(": ") + stop));
    }
    fixture.bridge->setStreamingActive(true);
    QVERIFY2(seesText(screen.data(),
                      QStringLiteral("You're streaming. These settings can't be changed until the session ends.")),
             qPrintable(where));
    COMPARE_TABS( QStringList{ QStringLiteral("Back") });
    fixture.bridge->setStreamingActive(false);

    // The page never runs sideways out of the window (it scrolls vertically).
    QVERIFY2(host.textsOutsideWindow(screen.data(), false).isEmpty(),
             qPrintable(where + QStringLiteral(": ") + host.textsOutsideWindow(screen.data(), false).join(" | ")));
}

// F2 (wave 29 cycle 1): the Unlock ceiling must follow the toggle inside ONE page instance, the value
// is the mono trailing label, and the arrow keys and a drag write through - at both desktop sizes.
void TstUiSettings::theBitrateSliderFollowsUnlockKeysAndDragAtBothDesktopSizes()
{
    for (const QSize& size : customerDesktopSizes()) {
        const QString where = QStringLiteral("Bitrate slider at ") + sizeLabel(size);
        SettingsFixture fixture;
        QQuickStyle::setStyle(QStringLiteral("Basic"));
        QQmlEngine engine;
        registerTokenSingletons(&engine);
        SettingsBridge* bridge = fixture.bridge;

        // Unlock OFF, a saved value the default ceiling holds.
        QVERIFY(bridge->setValue(QStringLiteral("unlockbitrate"), false));
        QVERIFY(bridge->setValue(QStringLiteral("bitrate"), 45000));

        Hosted host;
        QString error;
        QScopedPointer<QObject> screen(instantiateSettingsPage(&engine, fixture.client, &error));
        QVERIFY2(screen, qPrintable(error));
        QVERIFY2(host.show(screen.data(), size, kSignedInHeaderPx), qPrintable(where));

        QObject* slider = deepChild(screen.data(), QLatin1String("bitrateSlider"));
        QObject* valueLabel = deepChild(screen.data(), QLatin1String("bitrateValue"));
        QVERIFY2(slider && valueLabel, qPrintable(where));
        auto savedBitrate = [&]() { return bridge->getSavedValue(QStringLiteral("bitrate")).toInt(); };

        // Mono trailing value in Mbps; the title keeps the display font.
        QCOMPARE(valueLabel->property("text").toString(), QStringLiteral("45 Mbps"));
        QObject* titleLabel = deepChild(screen.data(), QLatin1String("bitrateTitle"));
        QVERIFY2(titleLabel, qPrintable(where));
        QVERIFY2(valueLabel->property("font").value<QFont>().family()
                     != titleLabel->property("font").value<QFont>().family(),
                 qPrintable(where + QStringLiteral(": the value must be mono, the title display")));
        QVERIFY2(seesText(screen.data(), QStringLiteral("Video bitrate:")), qPrintable(where));
        QCOMPARE(slider->property("from").toInt(), 500);
        QCOMPARE(slider->property("to").toInt(), 150000);

        // Bring the slider into view and give it the keyboard focus (the page scrolls).
        auto reveal = [&]() {
            QQuickItem* item = qobject_cast<QQuickItem*>(slider);
            for (QQuickItem* p = item->parentItem(); p; p = p->parentItem()) {
                if (p->metaObject()->indexOfProperty("contentY") >= 0) {
                    const QPointF at = item->mapToItem(p->property("contentItem").value<QQuickItem*>(),
                                                       QPointF(0, 0));
                    p->setProperty("contentY", std::max(0.0, at.y() - 100.0));
                    break;
                }
            }
            QTest::qWait(30);
        };
        reveal();
        QVERIFY(QMetaObject::invokeMethod(slider, "forceActiveFocus"));

        // Arrow keys: one step of 500 each way; Page Up / Page Down do nothing.
        QTest::keyClick(&host.window, Qt::Key_Right);
        QCOMPARE(savedBitrate(), 45500);
        QCOMPARE(valueLabel->property("text").toString(), QStringLiteral("45.5 Mbps"));
        QTest::keyClick(&host.window, Qt::Key_Left);
        QCOMPARE(savedBitrate(), 45000);
        QTest::keyClick(&host.window, Qt::Key_PageUp);
        QTest::keyClick(&host.window, Qt::Key_PageDown);
        QCOMPARE(savedBitrate(), 45000);

        // Unlock false -> true in the SAME instance: the ceiling widens, a high saved value is kept.
        QVERIFY(bridge->setValue(QStringLiteral("unlockbitrate"), true));
        QCOMPARE(slider->property("to").toInt(), 500000);
        QVERIFY(bridge->setValue(QStringLiteral("bitrate"), 300000));
        QCOMPARE(slider->property("value").toInt(), 300000);
        QCOMPARE(valueLabel->property("text").toString(), QStringLiteral("300 Mbps"));
        QTest::keyClick(&host.window, Qt::Key_Right);
        QCOMPARE(savedBitrate(), 300500);

        // Unlock true -> false: the ceiling narrows, the saved value never lowers itself, and the
        // label tells the stored truth.
        QVERIFY(bridge->setValue(QStringLiteral("unlockbitrate"), false));
        QCOMPARE(slider->property("to").toInt(), 150000);
        QCOMPARE(savedBitrate(), 300500);
        QCOMPARE(valueLabel->property("text").toString(), QStringLiteral("300.5 Mbps"));

        // And back on: the handle returns to the saved value.
        QVERIFY(bridge->setValue(QStringLiteral("unlockbitrate"), true));
        QCOMPARE(slider->property("to").toInt(), 500000);
        QCOMPARE(slider->property("value").toInt(), 300500);

        // Drag: with Unlock off, press and release mid-track; the value snaps to a 500 step, is
        // written through to the store and persisted.
        QVERIFY(bridge->setValue(QStringLiteral("unlockbitrate"), false));
        QVERIFY(bridge->setValue(QStringLiteral("bitrate"), 20000));
        reveal();
        QQuickItem* sliderItem = qobject_cast<QQuickItem*>(slider);
        const QPointF mid = sliderItem->mapToScene(QPointF(sliderItem->width() / 2, sliderItem->height() / 2));
        QTest::mousePress(&host.window, Qt::LeftButton, Qt::NoModifier, mid.toPoint());
        QTest::mouseMove(&host.window, QPoint(mid.toPoint().x() + 20, mid.toPoint().y()));
        QTest::mouseRelease(&host.window, Qt::LeftButton, Qt::NoModifier, QPoint(mid.toPoint().x() + 20, mid.toPoint().y()));
        const int dragged = savedBitrate();
        QVERIFY2(dragged != 20000 && dragged % 500 == 0 && dragged > 500 && dragged <= 150000,
                 qPrintable(where + QStringLiteral(": drag wrote ") + QString::number(dragged)));
        QCOMPARE(QSettings().value(QStringLiteral("bitrate")).toInt(), dragged);
    }
}

void TstUiSettings::settingsHasSpecStates()
{
    for (const QSize& size : customerDesktopSizes()) {
        checkSettingsAt(size);
        QVERIFY2(!QTest::currentTestFailed(), "§27 Settings");
    }
}

// ------------------------------------------------------------- the drawn page (10-07, S11 and N1)

namespace {

// The visible sentences that contain `part`.
QList<QObject*> shownWith(QObject* root, const QString& part)
{
    QList<QObject*> out;
    for (QObject* item : textItems(root)) {
        if (item->property("visible").toBool() && item->property("text").toString().contains(part)) {
            out.append(item);
        }
    }
    return out;
}

// Where a visible sentence is drawn; `x` and `y` are -1 when it is not on the page.
QPointF placeOf(QObject* root, const QString& text)
{
    auto* item = qobject_cast<QQuickItem*>(findVisibleTextItem(root, text));
    return item ? item->mapToScene(QPointF(0, 0)) : QPointF(-1, -1);
}

// One page in a shown window, with one frame drawn so that positions are real.
struct ShownSettings
{
    QQmlEngine engine;
    Hosted host;
    QScopedPointer<QObject> page;
    QString error;

    bool show(FakeSettingsClient* client, const QSize& size = QSize(1100, 720))
    {
        registerTokenSingletons(&engine);
        page.reset(instantiateSettingsPage(&engine, client, &error));
        if (!page || !host.show(page.data(), size, kSignedInHeaderPx)
            || !QTest::qWaitForWindowActive(&host.window)) {
            return false;
        }
        host.window.grabWindow();
        return true;
    }
};

void chooseMode(SettingsBridge* bridge, int width, int height, int fps)
{
    QVERIFY(bridge->setValue(QStringLiteral("width"), width));
    QVERIFY(bridge->setValue(QStringLiteral("height"), height));
    QVERIFY(bridge->setValue(QStringLiteral("fps"), fps));
}

// Choose an option of the row's dropdown as a click on it does.
void pick(QObject* root, const QString& rowTitle, int index)
{
    QObject* row = itemByTitle(root, rowTitle);
    QVERIFY2(row, qPrintable(rowTitle));
    QObject* combo = comboInside(row);
    QVERIFY(combo);
    QVERIFY(combo->setProperty("currentIndex", index));
    QVERIFY(QMetaObject::invokeMethod(combo, "activated", Q_ARG(int, index)));
}

bool openList(QObject* root, const QString& rowTitle)
{
    QObject* row = itemByTitle(root, rowTitle);
    QObject* combo = row ? comboInside(row) : nullptr;
    QObject* popup = combo ? combo->property("popup").value<QObject*>() : nullptr;
    return popup && QMetaObject::invokeMethod(combo, "forceActiveFocus")
        && QMetaObject::invokeMethod(popup, "open")
        && QTest::qWaitFor([popup]() { return popup->property("opened").toBool(); }, 3000);
}

// Scroll the page until the named sentence is near the top of the body.
bool scrollTo(QQuickItem* root, const QString& text)
{
    QList<QQuickItem*> all;
    collectVisualItems(root, all);
    for (QQuickItem* item : all) {
        if (!item->isVisible() || item->property("text").toString() != text) {
            continue;
        }
        for (QQuickItem* up = item->parentItem(); up; up = up->parentItem()) {
            if (up->metaObject()->indexOfProperty("contentY") < 0) {
                continue;
            }
            auto* content = up->property("contentItem").value<QQuickItem*>();
            const qreal most = std::max(0.0, up->property("contentHeight").toReal() - up->height());
            const qreal wanted = item->mapToItem(content, QPointF(0, 0)).y() - 60.0;
            return up->setProperty("contentY", std::min(most, std::max(0.0, wanted)));
        }
    }
    return false;
}

const QString kStreaming = QStringLiteral(
    "You're streaming. These settings can't be changed until the session ends.");

const QString kNoticeOn = QStringLiteral(
    "While you play, RentaPC sends us how the stream is running: frame rate, delay, lost frames and picture size. If an update fails, it also sends a short note about what went wrong. It never sends your PIN, password, email or phone number, or the address of the PC you rent.");

const QString kNoticeOff = QStringLiteral(
    "Reporting is off, so RentaPC doesn't send stream numbers or crash reports. You can turn it on in Settings.");

} // namespace

void TstUiSettings::settingsIsTheDrawnPage()
{
    ReportingConsentFixture consent(true);
    SettingsFixture fixture;
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    chooseMode(fixture.bridge, 1920, 1080, 60);
    QVERIFY(fixture.bridge->setCaptureSysKeysMode(QStringLiteral("fullscreen")));

    ShownSettings shown;
    QVERIFY2(shown.show(fixture.client), qPrintable(shown.error));
    QObject* page = shown.page.data();

    QVERIFY(findVisibleTextItem(page, QStringLiteral("Settings")));
    QVERIFY(findVisibleTextItem(page, QStringLiteral("Back")));
    // Back sits at the right of the title, above the body.
    QVERIFY(placeOf(page, QStringLiteral("Back")).x() > 900);
    QVERIFY(placeOf(page, QStringLiteral("Back")).y() < placeOf(page, QStringLiteral("Basic Settings")).y());

    QStringList left{ QStringLiteral("Basic Settings"), QStringLiteral("Resolution"),
                      QStringLiteral("Frame rate"), QStringLiteral("Video bitrate:"),
                      QStringLiteral("Display mode"), QStringLiteral("V-Sync"), QStringLiteral("Frame pacing"),
                      QStringLiteral("Audio Settings"), QStringLiteral("Audio configuration"),
                      QStringLiteral("Mute host PC speakers while streaming"),
                      QStringLiteral("Mute audio stream when RentaPC is not the active window"),
                      QStringLiteral("Host & UI Settings"),
                      QStringLiteral("Optimize game settings for streaming"),
                      QStringLiteral("GUI display mode"), QStringLiteral("Show connection quality warnings"),
                      QStringLiteral("Keep the display awake while streaming") };
    QStringList right{ QStringLiteral("Input Settings"), QStringLiteral("Capture system keyboard shortcuts"),
                       QStringLiteral("Capture shortcuts when"),
                       QStringLiteral("Optimize mouse for remote desktop instead of games"),
                       QStringLiteral("Use touchscreen as a virtual trackpad"),
                       QStringLiteral("Swap left and right mouse buttons"),
                       QStringLiteral("Reverse mouse scrolling direction"), QStringLiteral("Gamepad Settings"),
                       QStringLiteral("Swap A/B and X/Y gamepad buttons"),
                       QStringLiteral("Force gamepad #1 always connected"),
                       QStringLiteral("Enable mouse control with gamepads by holding the 'Start' button"),
                       QStringLiteral("Process gamepad input when RentaPC is in the background"),
                       QStringLiteral("Advanced Settings"), QStringLiteral("Video decoder"),
                       QStringLiteral("Video codec"), QStringLiteral("Enable HDR (Experimental)"),
                       QStringLiteral("Enable YUV 4:4:4 (Experimental)"),
                       QStringLiteral("Unlock bitrate limit (Experimental)"), QStringLiteral("Reports"),
                       kReportingLabel };
    // The stats card is last. Its rows are made by a Repeater, which `textItems` cannot see.
    right.append(QStringLiteral("Show performance stats while streaming"));

    for (const QStringList& column : { left, right }) {
        qreal above = 0;
        const qreal columnLeft = placeOf(page, column.first()).x();
        for (const QString& name : column) {
            const QPointF at = placeOf(page, name);
            QVERIFY2(at.y() > above, qPrintable(name));
            QVERIFY2(std::abs(at.x() - columnLeft) < 2, qPrintable(name));
            above = at.y();
        }
    }
    QVERIFY(placeOf(page, right.first()).x() > placeOf(page, left.first()).x() + 400);
    QCOMPARE(placeOf(page, right.first()).y(), placeOf(page, left.first()).y());

    QQuickItem* pageItem = qobject_cast<QQuickItem*>(page);
    const QHash<QString, QObject*> stats = statsCheckBoxesByKey(pageItem, fixture.bridge);
    QCOMPARE(stats.size(), 11);
    for (QObject* box : stats) {
        QVERIFY(qobject_cast<QQuickItem*>(box)->mapToScene(QPointF(0, 0)).y()
                > placeOf(page, right.last()).y());
    }

    // The page opens on its first control.
    QObject* resolution = comboInside(itemByTitle(page, QStringLiteral("Resolution")));
    QVERIFY(resolution);
    QTRY_VERIFY(resolution->property("activeFocus").toBool());
}

void TstUiSettings::theOpenSizeListShowsItsGroups()
{
    ReportingConsentFixture consent(true);
    SettingsFixture fixture;
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    chooseMode(fixture.bridge, 3840, 2160, 60);

    ShownSettings shown;
    QVERIFY2(shown.show(fixture.client), qPrintable(shown.error));
    QVERIFY(openList(shown.page.data(), QStringLiteral("Resolution")));
    QObject* combo = comboInside(itemByTitle(shown.page.data(), QStringLiteral("Resolution")));
    QObject* popup = combo->property("popup").value<QObject*>();
    auto* list = popup->property("contentItem").value<QQuickItem*>();
    QVERIFY(list);
    QCOMPARE(list->property("count").toInt(), 13);
    QTRY_VERIFY(popup->property("height").toReal() > 100);
    QVERIFY(popup->property("height").toReal() <= 320.5);

    QHash<int, QString> headings;
    for (int i = 0; i < 13; ++i) {
        // 4 is ListView.Contain.
        QVERIFY(QMetaObject::invokeMethod(list, "positionViewAtIndex", Q_ARG(int, i), Q_ARG(int, 4)));
        QQuickItem* row = nullptr;
        QTRY_VERIFY(QMetaObject::invokeMethod(list, "itemAtIndex", Q_RETURN_ARG(QQuickItem*, row),
                                              Q_ARG(int, i))
                    && row);
        const QString heading = row->property("heading").toString();
        if (!heading.isEmpty()) {
            headings.insert(i, heading);
            QVERIFY2(!shownWith(row, heading).isEmpty(), qPrintable(heading));
        }
    }
    const QHash<int, QString> expected{ { 1, QStringLiteral("Standard screens (16:9)") },
                                        { 6, QStringLiteral("Taller screens (16:10)") },
                                        { 8, QStringLiteral("Wide screens") } };
    QCOMPARE(headings, expected);

    // 3840x2160 is the last of its group: one step down is the next size, not the heading.
    QCOMPARE(combo->property("highlightedIndex").toInt(), 5);
    QTest::keyClick(&shown.host.window, Qt::Key_Down);
    QCOMPARE(combo->property("highlightedIndex").toInt(), 6);
    QTest::keyClick(&shown.host.window, Qt::Key_Return);
    QTRY_COMPARE(fixture.bridge->resolutionPreset(), QStringLiteral("1920x1200"));
}

void TstUiSettings::aPairThatDoesNotFitShowsItsLine()
{
    ReportingConsentFixture consent(true);
    SettingsFixture fixture;
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    chooseMode(fixture.bridge, 2560, 1440, 300);

    ShownSettings shown;
    QVERIFY2(shown.show(fixture.client), qPrintable(shown.error));
    QObject* page = shown.page.data();

    // A typed rate the PC cannot show: one line, under the custom rate.
    QList<QObject*> lines = shownWith(page, QStringLiteral("Our PC can't show"));
    QCOMPARE(lines.size(), 1);
    QCOMPARE(lines.first()->property("text").toString(),
             QStringLiteral("Our PC can't show 2560x1440 at 300 FPS, so you'll get 2560x1440 at 244 FPS. "
                            "To choose yourself, pick another resolution or frame rate."));
    QVERIFY(sceneTop(lines.first()) > placeOf(page, QStringLiteral("Custom frame rate")).y());
    QVERIFY(sceneTop(lines.first()) < placeOf(page, QStringLiteral("Video bitrate:")).y());

    // A typed size the PC cannot show: one line, under the size.
    chooseMode(fixture.bridge, 1366, 768, 60);
    shown.host.window.grabWindow();
    lines = shownWith(page, QStringLiteral("Our PC can't show"));
    QCOMPARE(lines.size(), 1);
    QVERIFY(lines.first()->property("text").toString().contains(QStringLiteral("1280x720 at 60 FPS")));
    QVERIFY(sceneTop(lines.first()) > placeOf(page, QStringLiteral("Custom width / height")).y());
    QVERIFY(sceneTop(lines.first()) < placeOf(page, QStringLiteral("Frame rate")).y());

    chooseMode(fixture.bridge, 1920, 1080, 60);
    QVERIFY(shownWith(page, QStringLiteral("Our PC can't show")).isEmpty());
}

void TstUiSettings::aChangedRateShowsItsNote()
{
    ReportingConsentFixture consent(true);
    SettingsFixture fixture;
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    chooseMode(fixture.bridge, 2560, 1440, 100);

    ShownSettings shown;
    QVERIFY2(shown.show(fixture.client), qPrintable(shown.error));
    QObject* page = shown.page.data();
    const QString note = QStringLiteral("100 FPS isn't available at 3440x1440, so 75 was chosen.");
    QVERIFY(shownWith(page, note).isEmpty());

    pick(page, QStringLiteral("Resolution"),
         fixture.bridge->resolutionPresets().indexOf(QStringLiteral("3440x1440")));
    shown.host.window.grabWindow();
    const QList<QObject*> notes = shownWith(page, note);
    QCOMPARE(notes.size(), 1);
    QVERIFY(sceneTop(notes.first()) > placeOf(page, QStringLiteral("Frame rate")).y());
    QVERIFY(sceneTop(notes.first()) < placeOf(page, QStringLiteral("Video bitrate:")).y());
    QCOMPARE(itemByTitle(page, QStringLiteral("Frame rate"))->property("value").toString(),
             QStringLiteral("75"));

    pick(page, QStringLiteral("Resolution"),
         fixture.bridge->resolutionPresets().indexOf(QStringLiteral("1920x1080")));
    QVERIFY(shownWith(page, note).isEmpty());
}

void TstUiSettings::reportsSayWhatReallyHappens()
{
    for (const bool send : { true, false }) {
        ReportingConsentFixture consent(send);
        SettingsFixture fixture;
        QQuickStyle::setStyle(QStringLiteral("Basic"));

        ShownSettings shown;
        QVERIFY2(shown.show(fixture.client), qPrintable(shown.error));
        QObject* page = shown.page.data();

        QCOMPARE(shownWith(page, send ? kTopLineOn : kTopLineOff).size(), 1);
        QVERIFY(shownWith(page, send ? kTopLineOff : kTopLineOn).isEmpty());
        const QPointF card = placeOf(page, QStringLiteral("Reports"));
        QVERIFY(placeOf(page, send ? kReportingOn : kReportingOff).y() > card.y());
        QVERIFY(placeOf(page, kReportingEffect).y() > placeOf(page, send ? kReportingOn : kReportingOff).y());
        QVERIFY(!findVisibleTextItem(page, send ? kReportingOff : kReportingOn));
    }
}

void TstUiSettings::theReportsNoticeIsTrueInBothCases()
{
    for (const bool send : { true, false }) {
        ReportingConsentFixture consent(send);
        QQmlEngine engine;
        registerTokenSingletons(&engine);
        FakeShellClient client;
        QString error;
        QScopedPointer<QObject> notice(instantiate(&engine, "DiagnosticsNotice.qml", &error));
        QVERIFY2(notice, qPrintable(error));
        auto* item = qobject_cast<QQuickItem*>(notice.data());
        QVERIFY(item);
        QQuickWindow window;
        window.resize(960, 640);
        item->setParentItem(window.contentItem());
        notice->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client)));
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        window.requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(&window));

        client.setDiagnosticsNoticePending(true);
        QVERIFY(findVisibleTextItem(notice.data(), "What RentaPC sends us"));
        QVERIFY(findVisibleTextItem(notice.data(), send ? kNoticeOn : kNoticeOff));
        QVERIFY(!findVisibleTextItem(notice.data(), send ? kNoticeOff : kNoticeOn));

        auto* got = notice->findChild<QQuickItem*>("diagnosticsOK");
        QVERIFY(got);
        QCOMPARE(got->property("text").toString(), QStringLiteral("Got it"));
        QTRY_VERIFY(got->hasActiveFocus());
        QTest::keyClick(&window, Qt::Key_Escape);
        QVERIFY(findVisibleTextItem(notice.data(), "What RentaPC sends us"));
        QCOMPARE(client.acknowledgements(), 0);
    }
}

void TstUiSettings::settingsLockWhileAPictureRuns()
{
    ReportingConsentFixture consent(true);
    SettingsFixture fixture;
    QQuickStyle::setStyle(QStringLiteral("Basic"));

    ShownSettings shown;
    QVERIFY2(shown.show(fixture.client), qPrintable(shown.error));
    QObject* page = shown.page.data();
    QVERIFY(shownWith(page, kStreaming).isEmpty());

    fixture.bridge->setStreamingActive(true);
    QCOMPARE(shownWith(page, kStreaming).size(), 1);
    int controls = 0;
    for (QObject* object : visualTree(page)) {
        if (object->inherits("QQuickComboBox") || object->inherits("QQuickCheckBox")
            || object->inherits("QQuickSlider") || object->inherits("QQuickTextField")) {
            ++controls;
            QVERIFY2(!object->property("enabled").toBool(),
                     object->metaObject()->className());
        }
    }
    QVERIFY2(controls >= 35, qPrintable(QString::number(controls)));
}

// The page and the notice as drawn, with made-up data. Pictures are saved only when
// SEATHUB_LOOK_DIR names a folder; the ids are the drawing's.
void TstUiSettings::settingsPictures()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    const QStringList states{ QStringLiteral("s11-good"), QStringLiteral("s11-res"), QStringLiteral("s11-fps"),
                              QStringLiteral("s11-adjusted"), QStringLiteral("s11-locked"),
                              QStringLiteral("s11-off"), QStringLiteral("s11-cardwarn"),
                              QStringLiteral("s11-pair"), QStringLiteral("s11-custom"),
                              QStringLiteral("s11-always"), QStringLiteral("n1-on"), QStringLiteral("n1-off") };

    for (const QSize& size : customerDesktopSizes()) {
        for (const QString& state : states) {
            const QString where = state + QStringLiteral(" at ") + sizeLabel(size);
            const bool notice = state.startsWith(QStringLiteral("n1"));
            ReportingConsentFixture consent(state != QStringLiteral("s11-off")
                                            && state != QStringLiteral("n1-off"));
            SettingsFixture fixture;
            chooseMode(fixture.bridge, 1920, 1080, 60);
            if (state == QStringLiteral("s11-pair")) {
                chooseMode(fixture.bridge, 2560, 1440, 300);
            } else if (state == QStringLiteral("s11-custom")) {
                chooseMode(fixture.bridge, 1366, 768, 100);
            } else if (state == QStringLiteral("s11-adjusted")) {
                chooseMode(fixture.bridge, 2560, 1440, 100);
            }
            QVERIFY(fixture.bridge->setCaptureSysKeysMode(state == QStringLiteral("s11-always")
                                                              ? QStringLiteral("always")
                                                              : QStringLiteral("fullscreen")));

            QQmlEngine engine;
            registerTokenSingletons(&engine);
            FakeShellClient shell;
            shell.setIdentity(QStringLiteral("player1"));
            shell.setAccount(QStringLiteral("player1"), QStringLiteral("player1@example.com"), QString(), true);
            shell.setBalance(135, QStringLiteral("2 h 15 min"), false);
            shell.setDiagnosticsNoticePending(notice);
            engine.rootContext()->setContextProperty(QStringLiteral("settingsClient"), fixture.client);

            LookWindow host;
            const QByteArray screen = notice
                ? QByteArray("DiagnosticsNotice { client: fake }")
                : QByteArray("SettingsPage { anchors.fill: parent; client: settingsClient }");
            QVERIFY2(host.show(engine, &shell, screen, true, size), qPrintable(host.error));
            QQuickItem* content = host.window->contentItem();

            if (!notice) {
                QQuickItem* page = nullptr;
                QList<QQuickItem*> all;
                collectVisualItems(content, all);
                for (QQuickItem* candidate : all) {
                    if (QByteArray(candidate->metaObject()->className()).startsWith("SettingsPage")) {
                        page = candidate;
                        break;
                    }
                }
                QVERIFY2(page, qPrintable(where));

                if (state == QStringLiteral("s11-res")) {
                    QVERIFY(openList(page, QStringLiteral("Resolution")));
                } else if (state == QStringLiteral("s11-fps")) {
                    QVERIFY(openList(page, QStringLiteral("Frame rate")));
                } else if (state == QStringLiteral("s11-adjusted")) {
                    pick(page, QStringLiteral("Resolution"),
                         fixture.bridge->resolutionPresets().indexOf(QStringLiteral("3440x1440")));
                } else if (state == QStringLiteral("s11-locked")) {
                    fixture.bridge->setStreamingActive(true);
                } else if (state == QStringLiteral("s11-cardwarn")) {
                    fixture.bridge->noteLaunchWarning(QStringLiteral(
                        "This PC's GPU doesn't support HEVC Main10 decoding for HDR streaming."));
                    host.window->grabWindow();
                    QVERIFY(scrollTo(page, QStringLiteral("Advanced Settings")));
                }
            }
            QTest::qWait(300); // longer than any switch or list takes to settle
            QVERIFY(!host.window->grabWindow().isNull());

            QList<QQuickItem*> drawn;
            collectVisualItems(content, drawn);
            for (QQuickItem* item : drawn) {
                if (!item->isVisible() || item->metaObject()->indexOfProperty("font") < 0
                    || item->property("text").toString().isEmpty() || item->width() <= 0) {
                    continue;
                }
                const QRectF at = item->mapRectToScene(QRectF(0, 0, item->width(), item->height()));
                QVERIFY2(at.left() >= -1 && at.right() <= size.width() + 1,
                         qPrintable(where + QStringLiteral(": ") + item->property("text").toString()));
            }

            savePicture(host.window, state);
            QVERIFY(!QTest::currentTestFailed());
        }
    }
}

QTEST_MAIN(TstUiSettings)

#include "tst_ui_settings.moc"
