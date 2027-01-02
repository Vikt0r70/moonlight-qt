/*****************************************************************************
 * What the QML shell suites share (tst_ui_screens, tst_ui_account, tst_ui_play, tst_ui_settings): the
 * stand-in facade and the helpers that load a screen and read its item tree back. `ui_fixture.pri` lists
 * this header so that moc builds its Q_OBJECT classes; every function here is therefore inline.
 *****************************************************************************/

#pragma once

#include <QtTest>
#include <QAbstractListModel>
#include <QAccessible>
#include <QColor>
#include <QDir>
#include <QFile>
#include <QFont>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QQuickStyle>
#include <QRectF>
#include <QScreen>
#include <QUrl>
#include <QVariantMap>

#include <algorithm>
#include <cmath>

#include <QSettings>
#include <QTemporaryDir>

#include "seathub/agent_config.h"
#include "seathub/look_fonts.h"
#include "seathub/reporting_consent.h"
#include "seathub/settings_bridge.h"
#include "settings/streamingpreferences.h"

namespace UiFixture {

inline constexpr const char* kSansFamily = "Inter";

inline constexpr const char* kMonoFamily = "Geist Mono";

// v2.0 03-06: Tokens.fontArabicDefault, the family the Arabic run must use (no new token).
inline constexpr const char* kArabicFamily = "IBM Plex Sans Arabic";

inline QString guiDir()
{
    QDir dir(QCoreApplication::applicationDirPath());
    for (int depth = 0; depth < 8; ++depth) {
        const QString candidate = dir.filePath(QStringLiteral("app/gui"));
        if (QFile::exists(candidate + QStringLiteral("/HomeScreen.qml"))) {
            return QDir::cleanPath(candidate);
        }
        if (!dir.cdUp()) {
            break;
        }
    }
    return QString();
}

// The bundled country list, read from the file the app compiles in as a resource.
inline QVariantList bundledCountries()
{
    QFile file(guiDir() + QStringLiteral("/../seathub/countries.json"));
    if (!file.open(QIODevice::ReadOnly)) {
        return QVariantList();
    }
    return QJsonDocument::fromJson(file.readAll()).array().toVariantList();
}

inline QString readSource(const QString& path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()) : QString();
}

inline void registerTokenSingletons(QQmlEngine* engine)
{
    qmlRegisterSingletonType(QUrl::fromLocalFile(guiDir() + QStringLiteral("/Tokens.qml")),
                             "SeatHub.Tokens", 1, 0, "Tokens");
    qmlRegisterSingletonType(QUrl::fromLocalFile(guiDir() + QStringLiteral("/Metrics.qml")),
                             "SeatHub.Tokens", 1, 0, "Metrics");
    qmlRegisterSingletonType(QUrl::fromLocalFile(guiDir() + QStringLiteral("/Look.qml")),
                             "SeatHub.Tokens", 1, 0, "Look");
    // The app compiles the new look's fonts in; a suite loads them only from a folder the run names
    // (scripts/fetch-fonts.ps1 fills one), so that saved pictures show the real faces.
    const QString fonts = qEnvironmentVariable("SEATHUB_FONTS_DIR");
    if (!fonts.isEmpty()) {
        LookFonts::apply(engine->singletonInstance<QObject*>("SeatHub.Tokens", "Look"), fonts);
    }
    // ADR-0107: SettingsPage.qml imports the ReportingConsent singleton. It is the real one; these
    // tests point its store at a test registry key (see ReportingConsentFixture) and never at the
    // customer's. Registered once per process: the type registry is global, not per engine.
    static bool consentRegistered = false;
    if (!consentRegistered) {
        ReportingConsent::registerQml();
        consentRegistered = true;
    }
}

// Points the reporting-choice store at a throwaway registry key and gives ReportingConsent a known
// recorded state, then removes the key and restores the unrecorded state on the way out.
struct ReportingConsentFixture {
    explicit ReportingConsentFixture(bool send, bool recorded = true)
    {
        reporting_consent_store::setKeyPathForTests(L"Software\\Seven Hills\\T021UiScreensTest\\Reporting");
        reporting_consent_store::clear();
        reporting_consent_store::Record record;
        record.recorded = recorded;
        record.send = send;
        record.noticeVersion = recorded ? reporting_consent_store::kCurrentNoticeVersion : 0;
        ReportingConsent::setStateForTests(true, record);
    }
    ~ReportingConsentFixture()
    {
        reporting_consent_store::clear();
        ReportingConsent::setStateForTests(true, reporting_consent_store::Record());
    }
};

inline QObject* instantiate(QQmlEngine* engine, const QString& fileName, QString* error)
{
    const QString path = guiDir() + QLatin1Char('/') + fileName;
    QQmlComponent component(engine, QUrl::fromLocalFile(path));
    QObject* root = component.create();
    if (!root && error) {
        *error = component.errorString();
    }
    return root;
}

inline QList<QObject*> textItems(QObject* root)
{
    QList<QObject*> items;
    for (QObject* child : root->findChildren<QObject*>()) {
        const QMetaObject* metaObject = child->metaObject();
        if (metaObject->indexOfProperty("text") >= 0 && metaObject->indexOfProperty("font") >= 0) {
            items.append(child);
        }
    }
    return items;
}

// The rendered text of every Text in the tree, in no particular order.
inline QStringList renderedTexts(QObject* root)
{
    QStringList texts;
    for (QObject* item : textItems(root)) {
        const QString value = item->property("text").toString();
        if (!value.isEmpty()) {
            texts.append(value);
        }
    }
    return texts;
}

// `visible` on an item whose parent is hidden is not visible. QQuickItem::isVisible()
// accounts for that, but only for items; this walks the property chain instead so the
// helper works for any text-bearing object.
inline bool effectivelyVisible(QObject* object)
{
    for (QObject* current = object; current; current = current->parent()) {
        const QMetaObject* metaObject = current->metaObject();
        if (metaObject->indexOfProperty("visible") >= 0
            && !current->property("visible").toBool()) {
            return false;
        }
    }
    return true;
}

inline QObject* findTextItem(QObject* root, const QString& text)
{
    for (QObject* item : textItems(root)) {
        if (item->property("text").toString() == text) {
            return item;
        }
    }
    return nullptr;
}

inline QObject* buttonNamed(QObject* screen, const QString& name);

inline QObject* itemNamed(QObject* root, const QString& name);

inline QList<QObject*> visibleButtons(QObject* root);

// A Popup's own lines live in the window overlay, not under the screen item, so they are read from
// the popup's contentItem instead (3.59.0/ADR-0203 AD-8).
inline QQuickItem* popupContent(QObject* root, const QString& popupName);

inline bool pressEndHoldThroughThePopup(QObject* screen, QObject* endHoldButton);

inline bool waitForBool(QObject* item, const char* name, bool expected);

inline QString bilingualActionProblem(QObject* button, const QString& english, const QString& arabic,
                               const QString& arabicFamily);

inline QObject* findVisibleTextItem(QObject* root, const QString& text)
{
    for (QObject* item : textItems(root)) {
        if (item->property("text").toString() == text && effectivelyVisible(item)) {
            return item;
        }
    }
    return nullptr;
}

inline double contrastRatio(const QColor& a, const QColor& b)
{
    auto luminance = [](const QColor& c) {
        auto channel = [](double value) {
            value /= 255.0;
            return value <= 0.04045 ? value / 12.92
                                    : std::pow((value + 0.055) / 1.055, 2.4);
        };
        return 0.2126 * channel(c.red()) + 0.7152 * channel(c.green())
               + 0.0722 * channel(c.blue());
    };
    const double la = luminance(a);
    const double lb = luminance(b);
    return la > lb ? (la + 0.05) / (lb + 0.05) : (lb + 0.05) / (la + 0.05);
}

// A stand-in for the facade's list models (`customer_lists.h`): the same properties and the same four
// row roles, with no control plane behind it. `tst_facade_wiring` asserts the real models expose these
// names, so this file's fake and the real thing cannot drift apart unnoticed.
class FakeList : public QAbstractListModel
{
    Q_OBJECT
    Q_PROPERTY(QString status READ status NOTIFY stateChanged)
    Q_PROPERTY(bool loadingMore READ loadingMore NOTIFY stateChanged)
    Q_PROPERTY(bool moreFailed READ moreFailed NOTIFY stateChanged)
    Q_PROPERTY(bool hasMore READ hasMore NOTIFY stateChanged)
    Q_PROPERTY(QString errorText READ errorText NOTIFY stateChanged)
    Q_PROPERTY(QString errorReference READ errorReference NOTIFY stateChanged)
    Q_PROPERTY(int count READ count NOTIFY countChanged)

public:
    struct Row
    {
        QString when;
        QString kind;
        QString amount;
        QString tone;
    };

    QString status() const { return m_status; }
    bool loadingMore() const { return m_loadingMore; }
    bool moreFailed() const { return m_moreFailed; }
    bool hasMore() const { return m_hasMore; }
    QString errorText() const { return m_errorText; }
    QString errorReference() const { return m_errorReference; }
    int count() const { return m_rows.size(); }

    int rowCount(const QModelIndex& parent = QModelIndex()) const override
    {
        return parent.isValid() ? 0 : m_rows.size();
    }
    QVariant data(const QModelIndex& index, int role) const override
    {
        if (!index.isValid() || index.row() >= m_rows.size()) {
            return QVariant();
        }
        const Row& row = m_rows.at(index.row());
        switch (role) {
        case Qt::UserRole + 1: return row.when;
        case Qt::UserRole + 2: return row.kind;
        case Qt::UserRole + 3: return row.amount;
        case Qt::UserRole + 4: return row.tone;
        default: return QVariant();
        }
    }
    QHash<int, QByteArray> roleNames() const override
    {
        return { { Qt::UserRole + 1, "whenText" }, { Qt::UserRole + 2, "kindText" },
                 { Qt::UserRole + 3, "amountText" }, { Qt::UserRole + 4, "tone" } };
    }

    void setRows(const QList<Row>& rows)
    {
        beginResetModel();
        m_rows = rows;
        endResetModel();
        emit countChanged();
    }
    void appendRows(const QList<Row>& rows)
    {
        beginInsertRows(QModelIndex(), m_rows.size(), m_rows.size() + rows.size() - 1);
        m_rows.append(rows);
        endInsertRows();
        emit countChanged();
    }
    void setState(const QString& status, bool hasMore = false, bool loadingMore = false,
                  bool moreFailed = false, const QString& errorText = QString(),
                  const QString& errorReference = QString())
    {
        m_status = status;
        m_hasMore = hasMore;
        m_loadingMore = loadingMore;
        m_moreFailed = moreFailed;
        m_errorText = errorText;
        m_errorReference = errorReference;
        emit stateChanged();
    }

    /// `n` ordinary rows: a date, a plain word and a length. Nothing in them names a rig.
    static QList<Row> plainRows(int n, int from = 0)
    {
        QList<Row> rows;
        for (int i = from; i < from + n; ++i) {
            rows.append({ QStringLiteral("Sat 12 Sep, 21:%1").arg(i % 60, 2, 10, QLatin1Char('0')),
                          QStringLiteral("You ended it"), QStringLiteral("%1 min").arg(i + 1),
                          QString() });
        }
        return rows;
    }

signals:
    void stateChanged();
    void countChanged();

private:
    QList<Row> m_rows;
    QString m_status = QStringLiteral("idle");
    bool m_loadingMore = false;
    bool m_moreFailed = false;
    bool m_hasMore = false;
    QString m_errorText;
    QString m_errorReference;
};

// A stand-in for SeatHubClient: the properties and invokables the shell screens read
// (D-35 keeps the surface this small on purpose). Signals are emitted by the test so a
// screen's reaction to the facade can be asserted without a control plane.
class FakeShellClient : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QString appState READ appState WRITE setAppState NOTIFY appStateChanged)
    Q_PROPERTY(bool inProfile READ inProfile WRITE setInProfile NOTIFY inProfileChanged)
    Q_PROPERTY(bool inSettings READ inSettings WRITE setInSettings NOTIFY inSettingsChanged)
    Q_PROPERTY(QRectF reconnectStopRect READ reconnectStopRect WRITE setReconnectStopRect NOTIFY reconnectStopRectChanged)
    Q_PROPERTY(bool reconnectStopFocused READ reconnectStopFocused WRITE setReconnectStopFocused NOTIFY reconnectStopFocusedChanged)
    Q_PROPERTY(QString homeStatus READ homeStatus NOTIFY homeStatusChanged)
    Q_PROPERTY(QString endReasonText READ endReasonText NOTIFY endReasonTextChanged)
    Q_PROPERTY(QString identity READ identity NOTIFY identityChanged)
    Q_PROPERTY(QString reference READ reference NOTIFY failureChanged)
    Q_PROPERTY(QVariantMap failure READ failure NOTIFY failureChanged)
    Q_PROPERTY(qint64 balanceMinutes READ balanceMinutes NOTIFY balanceChanged)
    Q_PROPERTY(QString balanceText READ balanceText NOTIFY balanceChanged)
    Q_PROPERTY(bool balanceStale READ balanceStale NOTIFY balanceChanged)
    Q_PROPERTY(QVariantList countries READ countries CONSTANT)
    Q_PROPERTY(QString defaultCountryCode READ defaultCountryCode CONSTANT)
    // 06.4-15 Task 3: settable now (was CONSTANT-false), so `theBalancePillPulsesOnALiveChange`'s
    // positive case can switch it on; every existing slot's default (false) is unchanged, so their
    // instant reveals keep working exactly as before.
    Q_PROPERTY(bool animationEffects READ animationEffects NOTIFY animationEffectsChanged)
    Q_PROPERTY(bool accountWaiting READ accountWaiting NOTIFY accountWaitingChanged)
    // 10-02: what the look's screens read of the client.
    Q_PROPERTY(QString appVersion READ appVersion CONSTANT)
    Q_PROPERTY(bool accountUnfinished READ accountUnfinished NOTIFY accountUnfinishedChanged)
    Q_PROPERTY(QVariantMap contact READ contact NOTIFY contactChanged)
    Q_PROPERTY(QString blockedReason READ blockedReason NOTIFY blockedChanged)
    Q_PROPERTY(QString blockedReference READ blockedReference NOTIFY blockedChanged)
    Q_PROPERTY(QString signInRefusalCode READ signInRefusalCode NOTIFY signInRefusalCodeChanged)
    // D-04, ADR-0067.
    Q_PROPERTY(bool liveUpdatesPaused READ liveUpdatesPaused NOTIFY liveUpdatesPausedChanged)
    // D-07, ADR-0067.
    Q_PROPERTY(bool signedOutNotice READ signedOutNotice NOTIFY signedOutNoticeChanged)
    Q_PROPERTY(bool diagnosticsNoticePending READ diagnosticsNoticePending NOTIFY diagnosticsNoticePendingChanged)
    // Not a property of the real facade any more (UD-04 R14: no customer Resume). Kept here so a
    // stand-in that still CLAIMS a live session proves the screens ignore it.
    Q_PROPERTY(bool liveSession READ liveSession NOTIFY liveSessionChanged)
    Q_PROPERTY(int connectStage READ connectStage NOTIFY connectStageChanged)
    // CUST-21/ADR-0171: the place line, both approved scripts, as the real facade reports them.
    Q_PROPERTY(QString queuePlaceText READ queuePlaceText NOTIFY queuePlaceTextChanged)
    Q_PROPERTY(QString queuePlaceTextArabic READ queuePlaceTextArabic NOTIFY queuePlaceTextChanged)
    Q_PROPERTY(bool connectFailed READ connectFailed NOTIFY connectFailedChanged)
    Q_PROPERTY(QString stalledStepText READ stalledStepText NOTIFY connectFailedChanged)
    Q_PROPERTY(QString stalledReasonText READ stalledReasonText NOTIFY connectFailedChanged)
    Q_PROPERTY(bool stalledReasonPlain READ stalledReasonPlain NOTIFY connectFailedChanged)
    // v2.0 03-06 (REQ-CUST01, ADR-0147): the Arabic run of the same outcome, and Contact support.
    Q_PROPERTY(QString endReasonTextArabic READ endReasonTextArabic NOTIFY outcomeExtrasChanged)
    Q_PROPERTY(bool contactSupportVisible READ contactSupportVisible NOTIFY outcomeExtrasChanged)
    Q_PROPERTY(QString returnOverLimitText READ returnOverLimitText NOTIFY returnOverLimitChanged)
    // CUST-26/CONT-02: the public content Home shows, mirroring the real facade's names.
    Q_PROPERTY(QString publicGreetingText READ publicGreetingText NOTIFY publicContentChanged)
    Q_PROPERTY(QString publicGreetingTextArabic READ publicGreetingTextArabic NOTIFY publicContentChanged)
    Q_PROPERTY(bool publicGreetingVisible READ publicGreetingVisible NOTIFY publicContentChanged)
    Q_PROPERTY(QString publicNoticeText READ publicNoticeText NOTIFY publicContentChanged)
    Q_PROPERTY(QString publicNoticeTextArabic READ publicNoticeTextArabic NOTIFY publicContentChanged)
    Q_PROPERTY(bool publicNoticeVisible READ publicNoticeVisible NOTIFY publicContentChanged)
    Q_PROPERTY(QString publicContentStatus READ publicContentStatus NOTIFY publicContentStatusChanged)
    Q_PROPERTY(bool supportOpen READ supportOpen NOTIFY publicContentChanged)
    Q_PROPERTY(QString supportAvailabilityText READ supportAvailabilityText NOTIFY publicContentChanged)
    Q_PROPERTY(QString supportCopyText READ supportCopyText NOTIFY publicContentChanged)
    Q_PROPERTY(QString supportCopyTextArabic READ supportCopyTextArabic NOTIFY publicContentChanged)
    Q_PROPERTY(QString supportHolidayText READ supportHolidayText NOTIFY publicContentChanged)
    Q_PROPERTY(QString supportHolidayTextArabic READ supportHolidayTextArabic NOTIFY publicContentChanged)
    Q_PROPERTY(QString engineEndMessage READ engineEndMessage NOTIFY engineEndMessageChanged)
    Q_PROPERTY(int liveRetrySeconds READ liveRetrySeconds NOTIFY retrySecondsChanged)
    Q_PROPERTY(QVariantMap account READ account NOTIFY accountChanged)
    Q_PROPERTY(QString accountStatus READ accountStatus NOTIFY accountChanged)
    Q_PROPERTY(QString accountError READ accountError NOTIFY accountChanged)
    Q_PROPERTY(QString accountErrorReference READ accountErrorReference NOTIFY accountChanged)
    Q_PROPERTY(QString totalsStatus READ totalsStatus NOTIFY totalsChanged)
    Q_PROPERTY(QString hoursPlayedText READ hoursPlayedText NOTIFY totalsChanged)
    Q_PROPERTY(QString creditLeftText READ creditLeftText NOTIFY totalsChanged)
    Q_PROPERTY(QString totalsError READ totalsError NOTIFY totalsChanged)
    Q_PROPERTY(QString totalsErrorReference READ totalsErrorReference NOTIFY totalsChanged)
    // ADR-0187 AD-2: the held PC. Default false, like the real facade with no hold.
    Q_PROPERTY(bool hasReturnHold READ hasReturnHold NOTIFY returnHoldChanged)
    Q_PROPERTY(bool returnHoldPaid READ returnHoldPaid NOTIFY returnHoldChanged)
    // ADR-0211 item 4b: the hold id the popup snapshots, and whether the hold qualifies for the
    // 5-minute minimum.
    Q_PROPERTY(QString returnHoldId READ returnHoldId NOTIFY returnHoldChanged)
    Q_PROPERTY(bool returnHoldCancelMinimum READ returnHoldCancelMinimum NOTIFY returnHoldChanged)
    // ADR-0187 AD-1: the unconfirmed-Cancel line's live state, mirroring the facade property.
    Q_PROPERTY(bool cancelUnconfirmed READ cancelUnconfirmed WRITE setCancelUnconfirmed NOTIFY cancelUnconfirmedChanged)
    // 04-28 / ADR-0189 AD-3: whether the attempt now on Connecting began as a Resume. Connecting
    // shows Keep/End only when this is true; a hold alone no longer selects them.
    Q_PROPERTY(bool connectingFromHold READ connectingFromHold WRITE setConnectingFromHold NOTIFY connectingFromHoldChanged)
    // 08-04 T1 / ADR-0203 AD-8: the Play's own route (`fast`, `boot`, `queue`, or empty until the
    // session read lands) and the seat it keeps. Connecting decides its controls from these two.
    Q_PROPERTY(QString startPath READ startPath NOTIFY startPathChanged)
    Q_PROPERTY(bool renterPaired READ renterPaired NOTIFY renterPairedChanged)
    // 3.68.0/ADR-0212 item 2: the server's per-Play Cancel-minimum fact, as the real facade exposes
    // it; while unknown it falls back to a `boot` start.
    Q_PROPERTY(bool cancelMinimumApplies READ cancelMinimumApplies NOTIFY cancelMinimumAppliesChanged)
    Q_PROPERTY(QVariantMap seatHold READ seatHold NOTIFY seatHoldChanged)
    // 08-17 / B7: the attempt the screen shows, and a recovered wait's own map, as the real facade
    // reports them. Every confirmation popup snapshots what it showed and hands it back on confirm.
    Q_PROPERTY(QString sessionId READ sessionId NOTIFY sessionIdChanged)
    Q_PROPERTY(QVariantMap heldWait READ heldWait NOTIFY heldWaitChanged)
    Q_PROPERTY(QObject* sessionHistory READ sessionHistory CONSTANT)
    Q_PROPERTY(QObject* creditHistory READ creditHistory CONSTANT)
    Q_PROPERTY(QObject* topupHistory READ topupHistory CONSTANT)

public:
    // --- the profile: the identity, the totals and the three lists, as the facade reports them ---
    QVariantMap account() const { return m_account; }
    QString accountStatus() const { return m_accountStatus; }
    bool hasReturnHold() const { return m_hasReturnHold; }
    bool returnHoldPaid() const { return m_returnHoldPaid; }
    void setReturnHold(bool has, bool paid)
    {
        m_hasReturnHold = has;
        m_returnHoldPaid = paid;
        emit returnHoldChanged();
    }
    QString returnHoldId() const { return m_returnHoldId; }
    void setReturnHoldId(const QString& id)
    {
        if (m_returnHoldId == id) {
            return;
        }
        m_returnHoldId = id;
        emit returnHoldChanged();
    }
    bool returnHoldCancelMinimum() const { return m_returnHoldCancelMinimum; }
    void setReturnHoldCancelMinimum(bool applies)
    {
        if (m_returnHoldCancelMinimum == applies) {
            return;
        }
        m_returnHoldCancelMinimum = applies;
        emit returnHoldChanged();
    }
    bool connectingFromHold() const { return m_connectingFromHold; }
    void setConnectingFromHold(bool fromHold)
    {
        if (m_connectingFromHold == fromHold) {
            return;
        }
        m_connectingFromHold = fromHold;
        emit connectingFromHoldChanged();
    }
    QString startPath() const { return m_startPath; }
    void setStartPath(const QString& path)
    {
        const bool before = cancelMinimumApplies();
        if (m_startPath == path) {
            return;
        }
        m_startPath = path;
        emit startPathChanged();
        if (before != cancelMinimumApplies()) {
            emit cancelMinimumAppliesChanged();
        }
    }
    bool renterPaired() const { return m_renterPaired; }
    void setRenterPaired(bool paired)
    {
        if (m_renterPaired == paired) {
            return;
        }
        m_renterPaired = paired;
        emit renterPairedChanged();
    }
    bool cancelMinimumApplies() const
    {
        return m_hasCancelMinimumApplies ? m_cancelMinimumApplies
                                         : m_startPath == QLatin1String("boot");
    }
    void setCancelMinimumApplies(bool applies)
    {
        const bool before = cancelMinimumApplies();
        m_hasCancelMinimumApplies = true;
        m_cancelMinimumApplies = applies;
        if (before != cancelMinimumApplies()) {
            emit cancelMinimumAppliesChanged();
        }
    }
    QVariantMap seatHold() const { return m_seatHold; }
    /// The map the real facade publishes: `held`, `busy`, `minutes`, `noLimit`, `text`,
    /// `textArabic`, `error` and `reference`, always all present so a binding never sees undefined.
    void setSeatHoldState(bool held, bool busy, int minutes, bool noLimit, const QString& text,
                          const QString& textArabic, const QString& error = QString(),
                          const QString& reference = QString())
    {
        m_seatHold.clear();
        m_seatHold.insert(QStringLiteral("held"), held);
        m_seatHold.insert(QStringLiteral("busy"), busy);
        m_seatHold.insert(QStringLiteral("minutes"), minutes);
        m_seatHold.insert(QStringLiteral("noLimit"), noLimit);
        m_seatHold.insert(QStringLiteral("text"), text);
        m_seatHold.insert(QStringLiteral("textArabic"), textArabic);
        m_seatHold.insert(QStringLiteral("error"), error);
        m_seatHold.insert(QStringLiteral("reference"), reference);
        // The held sentence's own pair, as the real facade publishes it (copy.md § Play flow).
        m_seatHold.insert(QStringLiteral("heldText"),
                          held ? QStringLiteral("Your seat is held.") : QString());
        m_seatHold.insert(QStringLiteral("heldTextArabic"),
                          held ? QString::fromUtf8("تم الاحتفاظ بمقعدك.") : QString());
        emit seatHoldChanged();
    }
    // What Connecting's Cancel and the popup's length presses reach. Counting them is the point:
    // the QML click happened, and what it asked for went through.
    Q_INVOKABLE void cancelConnecting(QWindow*) { ++m_cancelCalls; }
    int cancelCalls() const { return m_cancelCalls; }
    QString sessionId() const { return m_sessionId; }
    void setSessionId(const QString& id)
    {
        if (m_sessionId == id) {
            return;
        }
        m_sessionId = id;
        emit sessionIdChanged();
    }
    QVariantMap heldWait() const { return m_heldWait; }
    /// The map the real facade publishes for a recovered wait, always all keys present.
    /// `cancelMinimumApplies` is tri-state: -1 keeps the fallback rule (a `boot` start), 0 is the
    /// server's false and 1 its true.
    void setHeldWaitState(bool active, const QString& sessionId, const QString& startPath,
                          int minutes, bool noLimit, const QString& billingFrom,
                          bool busy = false, int cancelMinimumApplies = -1)
    {
        m_heldWait.clear();
        m_heldWait.insert(QStringLiteral("active"), active);
        m_heldWait.insert(QStringLiteral("sessionId"), sessionId);
        m_heldWait.insert(QStringLiteral("minutes"), minutes);
        m_heldWait.insert(QStringLiteral("noLimit"), noLimit);
        m_heldWait.insert(QStringLiteral("billingFrom"), billingFrom);
        m_heldWait.insert(QStringLiteral("startPath"), startPath);
        const bool feeApplies = cancelMinimumApplies < 0
            ? (startPath == QLatin1String("boot")) : (cancelMinimumApplies != 0);
        m_heldWait.insert(QStringLiteral("cancelMinimumApplies"), feeApplies);
        m_heldWait.insert(QStringLiteral("text"),
                          minutes > 0 ? QStringLiteral("%1 minutes").arg(minutes) : QString());
        m_heldWait.insert(QStringLiteral("textArabic"), QString());
        m_heldWait.insert(QStringLiteral("heldText"),
                          active ? QStringLiteral("Your seat is held.") : QString());
        m_heldWait.insert(QStringLiteral("heldTextArabic"),
                          active ? QString::fromUtf8("تم الاحتفاظ بمقعدك.") : QString());
        m_heldWait.insert(QStringLiteral("busy"), busy);
        m_heldWait.insert(QStringLiteral("error"), QString());
        m_heldWait.insert(QStringLiteral("reference"), QString());
        emit heldWaitChanged();
    }
    // 08-17 / B7 + 3.68.0/ADR-0212 items 1 and 2, as amended by 08-62 (W-1): a Cancel confirmation
    // sends when its shown attempt is still the one on screen and it is not paired, unless it was
    // shown free while the fee now applies. The recorded fee is the marker sent: only a shown fee
    // that still applies. The facade's rule, modelled at the seam.
    Q_INVOKABLE void confirmBootCancel(QWindow*, const QString& shownSessionId,
                                       bool shownFeeApplies)
    {
        const bool feeApplies = cancelMinimumApplies();
        if (shownSessionId.isEmpty() || shownSessionId != m_sessionId
            || (!shownFeeApplies && feeApplies) || m_renterPaired) {
            return;
        }
        ++m_confirmBootCancelCalls;
        m_lastConfirmBootCancelSessionId = shownSessionId;
        m_lastConfirmBootCancelFeeApplies = shownFeeApplies && feeApplies;
    }
    int confirmBootCancelCalls() const { return m_confirmBootCancelCalls; }
    QString lastConfirmBootCancelSessionId() const
    {
        return m_lastConfirmBootCancelSessionId;
    }
    bool lastConfirmBootCancelFeeApplies() const { return m_lastConfirmBootCancelFeeApplies; }
    // 08-17 / B7 (reopened wait), as amended by 08-62 (W-1): the snapshot must name the seat on
    // screen, its path, its length, whether it is no-limit and its billing origin; a stale or
    // mismatched confirmation sends nothing. A confirmation shown free when the fee now applies
    // sends nothing and asks for the popup to reopen with the fee; a shown fee that no longer
    // applies sends unmarked. The recorded fee is the marker sent.
    Q_INVOKABLE void releaseHeldWait(const QString& shownSessionId, const QString& shownStartPath,
                                     int shownMinutes, bool shownNoLimit,
                                     const QString& shownBillingFrom, bool shownFeeApplies)
    {
        if (shownSessionId.isEmpty() || !m_heldWait.value(QStringLiteral("active")).toBool()
            || shownSessionId != m_heldWait.value(QStringLiteral("sessionId")).toString()
            || shownStartPath != m_heldWait.value(QStringLiteral("startPath")).toString()
            || shownMinutes != m_heldWait.value(QStringLiteral("minutes")).toInt()
            || shownNoLimit != m_heldWait.value(QStringLiteral("noLimit")).toBool()
            || shownBillingFrom != m_heldWait.value(QStringLiteral("billingFrom")).toString()) {
            return;
        }
        const bool feeApplies = m_heldWait.value(QStringLiteral("cancelMinimumApplies")).toBool();
        if (!shownFeeApplies && feeApplies) {
            emit heldWaitFeeAppeared();
            return;
        }
        ++m_releaseHeldWaitCalls;
        m_releaseHeldWaitStartPaths.append(shownStartPath);
        m_releaseHeldWaitFeeApplies.append(shownFeeApplies && feeApplies);
    }
    int releaseHeldWaitCalls() const { return m_releaseHeldWaitCalls; }
    QStringList releaseHeldWaitStartPaths() const { return m_releaseHeldWaitStartPaths; }
    QList<bool> releaseHeldWaitFeeApplies() const { return m_releaseHeldWaitFeeApplies; }
    Q_INVOKABLE void requestSeatHold(int minutes) { m_seatHoldRequests.append(minutes); }
    Q_INVOKABLE void requestSeatHoldNoLimit() { m_seatHoldRequests.append(0); }
    QList<int> seatHoldRequests() const { return m_seatHoldRequests; }
    bool cancelUnconfirmed() const { return m_cancelUnconfirmed; }
    void setCancelUnconfirmed(bool unconfirmed)
    {
        if (m_cancelUnconfirmed == unconfirmed) {
            return;
        }
        m_cancelUnconfirmed = unconfirmed;
        emit cancelUnconfirmedChanged();
    }
    QString accountError() const { return m_accountError; }
    QString accountErrorReference() const { return m_accountErrorReference; }
    void setAccount(const QString& username, const QString& email, const QString& phone,
                    bool emailVerified)
    {
        m_account.clear();
        m_account.insert(QStringLiteral("username"), username);
        m_account.insert(QStringLiteral("email"), email);
        m_account.insert(QStringLiteral("phone"), phone);
        m_account.insert(QStringLiteral("email_verified"), emailVerified);
        m_accountStatus = QStringLiteral("ready");
        emit accountChanged();
    }
    void setAccountState(const QString& status, const QString& error = QString(),
                         const QString& reference = QString())
    {
        m_account.clear();
        m_accountStatus = status;
        m_accountError = error;
        m_accountErrorReference = reference;
        emit accountChanged();
    }

    QString totalsStatus() const { return m_totalsStatus; }
    QString hoursPlayedText() const { return m_hoursPlayed; }
    QString creditLeftText() const { return m_creditLeft; }
    QString totalsError() const { return m_totalsError; }
    QString totalsErrorReference() const { return m_totalsErrorReference; }
    void setTotals(const QString& status, const QString& hours = QString(),
                   const QString& credit = QString(), const QString& error = QString(),
                   const QString& reference = QString())
    {
        m_totalsStatus = status;
        m_hoursPlayed = hours;
        m_creditLeft = credit;
        m_totalsError = error;
        m_totalsErrorReference = reference;
        emit totalsChanged();
    }

    QObject* sessionHistory() { return &m_sessions; }
    QObject* creditHistory() { return &m_credit; }
    QObject* topupHistory() { return &m_topups; }
    FakeList* sessions() { return &m_sessions; }
    FakeList* credit() { return &m_credit; }
    FakeList* topups() { return &m_topups; }

    /// What the profile asked the facade to do, in order (`loadFirstPage:sessions`, ...).
    QStringList calls() const { return m_calls; }
    Q_INVOKABLE void openProfile() { m_calls.append(QStringLiteral("openProfile")); }
    Q_INVOKABLE void closeProfile() { m_calls.append(QStringLiteral("closeProfile")); }
    Q_INVOKABLE void loadFirstPage(const QString& list) { m_calls.append(QStringLiteral("loadFirstPage:") + list); }
    Q_INVOKABLE void loadNextPage(const QString& list) { m_calls.append(QStringLiteral("loadNextPage:") + list); }
    Q_INVOKABLE void reloadList(const QString& list) { m_calls.append(QStringLiteral("reloadList:") + list); }
    Q_INVOKABLE void reloadTotals() { m_calls.append(QStringLiteral("reloadTotals")); }
    Q_INVOKABLE void reloadAccount() { m_calls.append(QStringLiteral("reloadAccount")); }
    int profileOpens() const { return m_calls.count(QStringLiteral("openProfile")); }

    bool connectFailed() const { return m_connectFailed; }
    QString stalledStepText() const { return m_stalledStepText; }
    QString stalledReasonText() const { return m_stalledReasonText; }
    bool stalledReasonPlain() const { return m_stalledReasonPlain; }
    QString engineEndMessage() const { return m_engineEndMessage; }
    void setEngineEndMessage(const QString& text)
    {
        m_engineEndMessage = text;
        emit engineEndMessageChanged();
    }
    /// Moonlight's own pre-stream text (ADR-0091): raw, drawn as plain text.
    void setStalledPlain(const QString& step, const QString& reasonPlain)
    {
        setStalled(step, reasonPlain, QString());
        m_stalledReasonPlain = true;
        emit connectFailedChanged();
    }
    /// A connect that stopped, as the facade reports it: where, and why in the deck's words.
    void setStalled(const QString& step, const QString& reasonStyled, const QString& reference)
    {
        m_connectFailed = true;
        m_stalledStepText = step;
        m_stalledReasonText = reasonStyled;
        m_reference = reference;
        emit failureChanged();
        emit connectFailedChanged();
    }
    void clearStalled()
    {
        m_connectFailed = false;
        m_stalledStepText.clear();
        m_stalledReasonText.clear();
        m_stalledReasonPlain = false;
        m_reference.clear();
        emit failureChanged();
        emit connectFailedChanged();
    }
    QString appState() const { return m_appState; }
    void setAppState(const QString& state)
    {
        if (m_appState == state) {
            return;
        }
        m_appState = state;
        emit appStateChanged();
    }
    Q_INVOKABLE void interrupt() { ++m_interrupts; }
    int interrupts() const { return m_interrupts; }
    // Plan 261228-gny task 10: the reconnecting screen's one action.
    Q_INVOKABLE void stopReconnect() { ++m_reconnectStops; }
    int reconnectStops() const { return m_reconnectStops; }
    bool inProfile() const { return m_inProfile; }
    void setInProfile(bool open)
    {
        if (m_inProfile == open) {
            return;
        }
        m_inProfile = open;
        emit inProfileChanged();
    }
    bool inSettings() const { return m_inSettings; }
    void setInSettings(bool open)
    {
        if (m_inSettings == open) {
            return;
        }
        m_inSettings = open;
        emit inSettingsChanged();
    }
    QRectF reconnectStopRect() const { return m_reconnectStopRect; }
    void setReconnectStopRect(const QRectF& rect)
    {
        if (m_reconnectStopRect == rect) {
            return;
        }
        m_reconnectStopRect = rect;
        emit reconnectStopRectChanged();
    }
    bool reconnectStopFocused() const { return m_reconnectStopFocused; }
    void setReconnectStopFocused(bool focused)
    {
        if (m_reconnectStopFocused == focused) {
            return;
        }
        m_reconnectStopFocused = focused;
        emit reconnectStopFocusedChanged();
    }

    // v2.0 03-06: the Arabic line and the support control, set the way the facade sets them.
    QString endReasonTextArabic() const { return m_endReasonTextArabic; }
    bool contactSupportVisible() const { return m_contactSupport; }
    QString publicGreetingText() const { return m_publicGreetingText; }
    QString publicGreetingTextArabic() const { return m_publicGreetingTextArabic; }
    bool publicGreetingVisible() const { return m_publicGreetingVisible; }
    QString publicNoticeText() const { return m_publicNoticeText; }
    QString publicNoticeTextArabic() const { return m_publicNoticeTextArabic; }
    bool publicNoticeVisible() const { return m_publicNoticeVisible; }
    QString publicContentStatus() const { return m_publicContentStatus; }
    bool supportOpen() const { return m_supportOpen; }
    QString supportAvailabilityText() const { return m_supportAvailabilityText; }
    QString supportCopyText() const { return m_supportCopyText; }
    QString supportCopyTextArabic() const { return m_supportCopyTextArabic; }
    QString supportHolidayText() const { return m_supportHolidayText; }
    QString supportHolidayTextArabic() const { return m_supportHolidayTextArabic; }
    void setPublicGreeting(const QString& en, const QString& ar, bool visible)
    {
        m_publicGreetingText = en;
        m_publicGreetingTextArabic = ar;
        m_publicGreetingVisible = visible;
        emit publicContentChanged();
    }
    void setPublicNotice(const QString& en, const QString& ar, bool visible)
    {
        m_publicNoticeText = en;
        m_publicNoticeTextArabic = ar;
        m_publicNoticeVisible = visible;
        emit publicContentChanged();
    }
    void setPublicContentStatus(const QString& status)
    {
        m_publicContentStatus = status;
        emit publicContentStatusChanged();
    }
    void setSupportHours(bool open, const QString& availability,
                         const QString& copy = QString(), const QString& copyArabic = QString(),
                         const QString& holiday = QString(), const QString& holidayArabic = QString())
    {
        m_supportOpen = open;
        m_supportAvailabilityText = availability;
        m_supportCopyText = copy;
        m_supportCopyTextArabic = copyArabic;
        m_supportHolidayText = holiday;
        m_supportHolidayTextArabic = holidayArabic;
        emit publicContentChanged();
    }
    void setOutcomeExtras(const QString& arabic, bool contactSupport)
    {
        m_endReasonTextArabic = arabic;
        m_contactSupport = contactSupport;
        emit outcomeExtrasChanged();
    }
    Q_INVOKABLE void openSupport() { ++m_supportOpens; }
    // 06-07: a return that got no time back.
    QString returnOverLimitText() const { return m_returnOverLimitText; }
    void setReturnOverLimitText(const QString& text)
    {
        m_returnOverLimitText = text;
        emit returnOverLimitChanged();
    }
    // Phase 6 Task 10: the waiting account, set the way the facade sets it.
    bool accountWaiting() const { return m_accountWaiting; }
    void setAccountWaiting(bool waiting)
    {
        m_accountWaiting = waiting;
        emit accountWaitingChanged();
    }
    Q_INVOKABLE void openActivationContact() { ++m_activationOpens; }
    QString appVersion() const { return QStringLiteral("9.9.9"); }
    bool accountUnfinished() const { return m_accountUnfinished; }
    void setAccountUnfinished(bool unfinished)
    {
        m_accountUnfinished = unfinished;
        emit accountUnfinishedChanged();
    }
    QVariantMap contact() const { return m_contact; }
    void setContact(const QVariantMap& contact)
    {
        m_contact = contact;
        emit contactChanged();
    }
    Q_INVOKABLE void loadContact() { m_calls.append(QStringLiteral("loadContact")); }
    Q_INVOKABLE void openDiscord() { m_calls.append(QStringLiteral("openDiscord")); }
    QString blockedReason() const { return m_blockedReason; }
    QString blockedReference() const { return m_blockedReference; }
    void setBlocked(const QString& reason, const QString& reference)
    {
        m_blockedReason = reason;
        m_blockedReference = reference;
        emit blockedChanged();
    }
    Q_INVOKABLE void useAnotherAccount() { m_calls.append(QStringLiteral("useAnotherAccount")); }
    QString signInRefusalCode() const { return m_signInRefusalCode; }
    void setSignInRefusalCode(const QString& code)
    {
        m_signInRefusalCode = code;
        emit signInRefusalCodeChanged();
    }
    Q_INVOKABLE void acknowledgeSignedOutNotice()
    {
        m_calls.append(QStringLiteral("acknowledgeSignedOutNotice"));
    }
    /// How often one of the calls above was made, by its name.
    int callCount(const QString& name) const { return m_calls.count(name); }
    int supportOpens() const { return m_supportOpens; }
    int activationOpens() const { return m_activationOpens; }
signals:
    void accountWaitingChanged();
    void accountUnfinishedChanged();
    void contactChanged();
    void blockedChanged();
    void signInRefusalCodeChanged();
    void toastRequested(const QString& text);
    void outcomeExtrasChanged();
    void returnOverLimitChanged();
    void queuePlaceTextChanged();
    void startPathChanged();
    void renterPairedChanged();
    void cancelMinimumAppliesChanged();
    void seatHoldChanged();
    void sessionIdChanged();
    void heldWaitChanged();
    void heldWaitFeeAppeared();
public:

    // Home offline countdown and `Try now`.
    int liveRetrySeconds() const { return m_liveRetrySeconds; }
    void setLiveRetrySeconds(int seconds)
    {
        m_liveRetrySeconds = seconds;
        emit retrySecondsChanged();
    }
    Q_INVOKABLE void retryNow() { ++m_retryNows; }
    Q_INVOKABLE void copyText(const QString& text) { m_copied << text; }
    QStringList copied() const { return m_copied; }
    int retryNows() const { return m_retryNows; }
    int connectStage() const { return m_connectStage; }
    void setConnectStage(int stage)
    {
        m_connectStage = stage;
        emit connectStageChanged();
    }
    QString queuePlaceText() const { return m_queuePlaceText; }
    QString queuePlaceTextArabic() const { return m_queuePlaceTextArabic; }
    void setQueuePlaceText(const QString& english, const QString& arabic)
    {
        m_queuePlaceText = english;
        m_queuePlaceTextArabic = arabic;
        emit queuePlaceTextChanged();
    }
    bool liveSession() const { return m_liveSession; }
    void setLiveSession(bool live)
    {
        m_liveSession = live;
        emit liveSessionChanged();
    }
    void setIdentity(const QString& identity)
    {
        m_identity = identity;
        emit identityChanged();
    }

    QVariantList countries() const { return bundledCountries(); }
    QString defaultCountryCode() const { return QStringLiteral("JO"); }
    // Off by default: every existing slot's reveal is instant, so a test reads the end state
    // without waiting on a timer. Settable (06.4-15 Task 3) so `theBalancePillPulsesOnALiveChange`
    // can switch it on for its one positive case.
    bool animationEffects() const { return m_animationEffects; }
    void setAnimationEffects(bool enabled)
    {
        m_animationEffects = enabled;
        emit animationEffectsChanged();
    }

    // D-04, ADR-0067.
    bool liveUpdatesPaused() const { return m_liveUpdatesPaused; }
    void setLiveUpdatesPaused(bool paused)
    {
        m_liveUpdatesPaused = paused;
        emit liveUpdatesPausedChanged();
    }

    // D-07, ADR-0067.
    bool signedOutNotice() const { return m_signedOutNotice; }
    bool diagnosticsNoticePending() const { return m_diagnosticsNoticePending; }
    void setDiagnosticsNoticePending(bool pending)
    {
        m_diagnosticsNoticePending = pending;
        emit diagnosticsNoticePendingChanged();
    }
    Q_INVOKABLE void acknowledgeDiagnosticsNotice()
    {
        ++m_acknowledgements;
        setDiagnosticsNoticePending(false);
    }
    int acknowledgements() const { return m_acknowledgements; }
    void setSignedOutNotice(bool showing)
    {
        m_signedOutNotice = showing;
        emit signedOutNoticeChanged();
    }

    qint64 balanceMinutes() const { return m_balanceMinutes; }
    QString balanceText() const { return m_balanceText; }
    bool balanceStale() const { return m_balanceStale; }
    /// What `SeatHubClient` exposes: minutes (-1 = never read), the C++-formatted text, and
    /// whether the last read failed. The screens only display these.
    void setBalance(qint64 minutes, const QString& text, bool stale)
    {
        m_balanceMinutes = minutes;
        m_balanceText = text;
        m_balanceStale = stale;
        emit balanceChanged();
    }

    QString homeStatus() const { return m_homeStatus; }
    QString endReasonText() const { return m_endReasonText; }
    QString identity() const { return m_identity; }
    QString reference() const { return m_reference; }
    QVariantMap failure() const { return m_failure; }

    void setHomeStatus(const QString& status)
    {
        m_homeStatus = status;
        emit homeStatusChanged();
    }
    void setEndReasonText(const QString& text)
    {
        m_endReasonText = text;
        emit endReasonTextChanged();
    }
    void setFailure(const QString& message, const QString& reference)
    {
        m_failure.clear();
        m_failure.insert(QStringLiteral("error"), message);
        m_reference = reference;
        emit failureChanged();
    }

    Q_INVOKABLE void start() { ++m_starts; }
    Q_INVOKABLE void resumeHold() { ++m_resumeHolds; }
    Q_INVOKABLE void endHold() { ++m_endHolds; }
    Q_INVOKABLE void endHoldDisclosed(const QString& shownHoldId)
    {
        ++m_endHoldDisclosedCalls;
        m_lastEndHoldDisclosedHoldId = shownHoldId;
    }
    Q_INVOKABLE void refreshPublicContent() { m_calls.append(QStringLiteral("refreshPublicContent")); }
    Q_INVOKABLE void openSettings() { ++m_settingsOpens; }
    Q_INVOKABLE void closeSettings() { m_calls.append(QStringLiteral("closeSettings")); }
    Q_INVOKABLE bool openTopUp()
    {
        ++m_topUps;
        return true;
    }
    Q_INVOKABLE void signOut() { ++m_signOuts; }
    Q_INVOKABLE void retry() { ++m_retries; }
    Q_INVOKABLE void dismissError() { ++m_dismissals; }
    Q_INVOKABLE void signInWithPassword(const QString& identifier, const QString& password,
                                        const QString& region = QString())
    {
        m_passwordAttempts.append(qMakePair(identifier, password));
        m_passwordRegions.append(region);
    }
    Q_INVOKABLE bool openWebsite(const QString& target)
    {
        m_opened.append(target);
        return true;
    }

    QList<QPair<QString, QString>> passwordAttempts() const { return m_passwordAttempts; }
    /// The ISO region each sign-in attempt carried ("" for none).
    QStringList passwordRegions() const { return m_passwordRegions; }
    QStringList opened() const { return m_opened; }

    void deliverPasswordRejected(const QString& message, const QString& reference,
                                 bool noAccount = false)
    {
        emit passwordSignInRejected(message, reference, noAccount);
    }
    void deliverPasswordAccepted() { emit passwordSignInAccepted(); }

    int topUps() const { return m_topUps; }
    int settingsOpens() const { return m_settingsOpens; }
    int starts() const { return m_starts; }
    int resumeHolds() const { return m_resumeHolds; }
    int endHolds() const { return m_endHolds; }
    int endHoldDisclosedCalls() const { return m_endHoldDisclosedCalls; }
    QString lastEndHoldDisclosedHoldId() const { return m_lastEndHoldDisclosedHoldId; }
    int signOuts() const { return m_signOuts; }
    int retries() const { return m_retries; }
    int dismissals() const { return m_dismissals; }

signals:
    void accountChanged();
    void totalsChanged();
    void returnHoldChanged();
    void connectingFromHoldChanged();
    void cancelUnconfirmedChanged();
    void balanceChanged();
    void animationEffectsChanged();
    void liveUpdatesPausedChanged();
    void signedOutNoticeChanged();
    void diagnosticsNoticePendingChanged();
    void connectStageChanged();
    void connectFailedChanged();
    void retrySecondsChanged();
    void liveSessionChanged();
    void appStateChanged();
    void inProfileChanged();
    void inSettingsChanged();
    void reconnectStopRectChanged();
    void reconnectStopFocusedChanged();
    void homeStatusChanged();
    void publicContentChanged();
    void publicContentStatusChanged();
    void endReasonTextChanged();
    void engineEndMessageChanged();
    void identityChanged();
    void failureChanged();
    void passwordSignInRejected(const QString& message, const QString& reference, bool noAccount);
    void passwordSignInAccepted();

private:
    QList<QPair<QString, QString>> m_passwordAttempts;
    QStringList m_passwordRegions;
    QStringList m_opened;
    qint64 m_balanceMinutes = -1;
    QString m_balanceText;
    bool m_balanceStale = false;
    bool m_animationEffects = false;
    bool m_liveUpdatesPaused = false;
    bool m_signedOutNotice = false;
    bool m_diagnosticsNoticePending = false;
    int m_acknowledgements = 0;
    QString m_appState = QStringLiteral("home");
    bool m_inProfile = false;
    bool m_inSettings = false;
    QRectF m_reconnectStopRect;
    bool m_reconnectStopFocused = false;
    QString m_homeStatus = QStringLiteral("ready");
    QString m_endReasonText;
    // v2.0 03-06: the Arabic run and the support control.
    QString m_endReasonTextArabic;
    bool m_contactSupport = false;
    // CUST-26/CONT-02: the public content, as the real facade would report it.
    QString m_publicGreetingText;
    QString m_publicGreetingTextArabic;
    bool m_publicGreetingVisible = false;
    QString m_publicNoticeText;
    QString m_publicNoticeTextArabic;
    bool m_publicNoticeVisible = false;
    QString m_publicContentStatus = QStringLiteral("idle");
    bool m_supportOpen = false;
    QString m_supportAvailabilityText;
    QString m_supportCopyText;
    QString m_supportCopyTextArabic;
    QString m_supportHolidayText;
    QString m_supportHolidayTextArabic;
    int m_supportOpens = 0;
    QString m_returnOverLimitText;
    bool m_accountWaiting = false;
    bool m_accountUnfinished = false;
    QVariantMap m_contact{ { QStringLiteral("status"), QStringLiteral("idle") } };
    QString m_blockedReason;
    QString m_blockedReference;
    QString m_signInRefusalCode;
    int m_activationOpens = 0;
    QString m_identity = QStringLiteral("+962 7 0001 0002");
    QString m_reference;
    QVariantMap m_failure;
    bool m_liveSession = false;
    int m_connectStage = 0;
    QString m_queuePlaceText;
    QString m_queuePlaceTextArabic;
    bool m_connectFailed = false;
    QString m_stalledStepText;
    QString m_stalledReasonText;
    bool m_stalledReasonPlain = false;
    QString m_engineEndMessage;
    QVariantMap m_account;
    QString m_accountStatus = QStringLiteral("loading");
    bool m_hasReturnHold = false;
    bool m_returnHoldPaid = false;
    QString m_returnHoldId;
    bool m_returnHoldCancelMinimum = false;
    bool m_cancelUnconfirmed = false;
    bool m_connectingFromHold = false;
    QString m_startPath;
    bool m_renterPaired = false;
    bool m_hasCancelMinimumApplies = false;
    bool m_cancelMinimumApplies = false;
    QVariantMap m_seatHold;
    QString m_sessionId;
    QVariantMap m_heldWait;
    int m_cancelCalls = 0;
    int m_confirmBootCancelCalls = 0;
    QString m_lastConfirmBootCancelSessionId;
    bool m_lastConfirmBootCancelFeeApplies = false;
    int m_releaseHeldWaitCalls = 0;
    QStringList m_releaseHeldWaitStartPaths;
    QList<bool> m_releaseHeldWaitFeeApplies;
    QList<int> m_seatHoldRequests;
    QString m_accountError;
    QString m_accountErrorReference;
    QString m_totalsStatus = QStringLiteral("loading");
    QString m_hoursPlayed;
    QString m_creditLeft;
    QString m_totalsError;
    QString m_totalsErrorReference;
    FakeList m_sessions;
    FakeList m_credit;
    FakeList m_topups;
    QStringList m_calls;
    int m_interrupts = 0;    int m_topUps = 0;
    int m_reconnectStops = 0;
    int m_settingsOpens = 0;
    int m_starts = 0;
    int m_resumeHolds = 0;
    int m_endHolds = 0;
    int m_endHoldDisclosedCalls = 0;
    QString m_lastEndHoldDisclosedHoldId;
    int m_signOuts = 0;
    int m_retries = 0;
    int m_dismissals = 0;
    int m_liveRetrySeconds = -1;
    int m_retryNows = 0;
    QStringList m_copied;
};

// The Home screen hosted in a shown window (defined with `openConnecting` below), declared here so
// the End hold tests can use it; `FakeShellClient` is complete at this point.
inline QObject* openHome(QQmlEngine& engine, QQuickWindow& window, FakeShellClient& client, QString* error);

class FakeUpdates : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QString state READ state NOTIFY changed)
    Q_PROPERTY(QVariantMap availableUpdate READ availableUpdate NOTIFY changed)
    Q_PROPERTY(int progress READ progress NOTIFY changed)
    Q_PROPERTY(QVariantMap failure READ failure NOTIFY changed)
    Q_PROPERTY(bool blockedBySession READ blockedBySession NOTIFY changed)
    Q_PROPERTY(bool readyToInstall READ readyToInstall NOTIFY changed)
    Q_PROPERTY(bool mandatory READ mandatory NOTIFY changed)
    Q_PROPERTY(bool exhausted READ exhausted NOTIFY changed)
    Q_PROPERTY(QString nextAttemptText READ nextAttemptText NOTIFY changed)

public:
    QString state() const { return m_state; }
    QVariantMap availableUpdate() const { return m_availableUpdate; }
    int progress() const { return m_progress; }
    QVariantMap failure() const { return m_failure; }
    bool blockedBySession() const { return m_blockedBySession; }
    bool readyToInstall() const { return false; }
    bool mandatory() const { return m_mandatory; }
    bool exhausted() const { return m_exhausted; }
    QString nextAttemptText() const { return m_when; }
    void variant(bool required, bool exhausted, const QString& state, const QString& when = {})
    {
        m_mandatory = required; m_exhausted = exhausted; m_state = state; m_when = when;
        m_failure = state == "failed" ? QVariantMap{{"error", "The installer couldn't be started."},
                                                    {"reference", "SUPPORT-REF"}} : QVariantMap{};
        emit changed();
    }
    Q_INVOKABLE bool openManualDownload() { ++m_opens; return true; }
    Q_INVOKABLE bool tryAgain() { ++m_installs; return true; }

    void offerUpdate()
    {
        m_state = QStringLiteral("available");
        m_availableUpdate = QVariantMap{{QStringLiteral("version"), QStringLiteral("9.9.9")},
                                        {QStringLiteral("url"), QStringLiteral("https://example.invalid/x")},
                                        {QStringLiteral("sha256"), QString(64, QLatin1Char('a'))}};
        emit changed();
    }

    Q_INVOKABLE void downloadUpdate() { ++m_downloads; }
    Q_INVOKABLE void installDownloaded() { ++m_installs; }

    int downloads() const { return m_downloads; }

signals:
    void changed();

private:
    QString m_state = QStringLiteral("idle");
    QVariantMap m_availableUpdate;
    int m_progress = 0;
    QVariantMap m_failure;
    bool m_blockedBySession = false;
    int m_downloads = 0;
    int m_installs = 0;
    bool m_mandatory = true, m_exhausted = false;
    QString m_when;
    int m_opens = 0;
};

// The `bridge` a settings row talks to (SettingsBridge in production).
class FakeBridge : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool writable READ writable NOTIFY writableChanged)

public:
    bool writable() const { return true; }

    Q_INVOKABLE QVariantList enumOptions(const QString&) const
    {
        return {QStringLiteral("Software H.264 (a deliberately long codec name)"),
                QStringLiteral("Hardware HEVC (a deliberately long decoder name)")};
    }
    Q_INVOKABLE QVariant getValue(const QString&) const
    {
        return QStringLiteral("Software H.264 (a deliberately long codec name)");
    }
    Q_INVOKABLE bool setValue(const QString&, const QVariant&) { return true; }
    Q_INVOKABLE QString negotiationWarning(const QString&) const { return QString(); }

signals:
    void writableChanged();
    void valueChanged(const QString& key);
    void negotiationChanged();
    void sessionOverridesChanged();
};

// The `client` a SettingsPage row talks to for Plan 05-11's own tests (D-24 rebuild): the real
// `SettingsBridge` behind `client.settings`, exactly as production wires it, rather than
// `FakeBridge` above - the rebuild's own truths (which keys render, which are forced, the
// eleven stats toggles) are the bridge's real catalogue, not a hand-maintained stand-in that
// could silently drift from it.
class FakeSettingsClient : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QObject* settings READ settings CONSTANT)

public:
    explicit FakeSettingsClient(SettingsBridge* bridge, QObject* parent = nullptr)
        : QObject(parent), m_bridge(bridge) {}

    QObject* settings() const { return m_bridge; }

    Q_INVOKABLE void closeSettings() { ++m_closes; }
    int closes() const { return m_closes; }

private:
    SettingsBridge* m_bridge;
    int m_closes = 0;
};

// The buttons a screen shows, visible ones only.
inline QList<QObject*> visibleButtons(QObject* root)
{
    QList<QObject*> buttons;
    for (QObject* item : root->findChildren<QObject*>()) {
        if (item->inherits("QQuickButton") && effectivelyVisible(item)) {
            buttons.append(item);
        }
    }
    return buttons;
}

inline QString accessibleName(QObject* item);

/// WR-01 (screens.md § 24, *Paid-prompt action labels*): a paid-prompt action shows its copy.md
/// English label with the copy.md Arabic label as a second line beneath it, the Arabic in the
/// Arabic face, and its accessible name carries both. Empty when it does; otherwise what is wrong.
inline QString bilingualActionProblem(QObject* button, const QString& english, const QString& arabic,
                               const QString& arabicFamily)
{
    if (!button) {
        return QStringLiteral("no such action");
    }
    const QString name = button->objectName();
    if (button->property("text").toString() != english) {
        return name + QStringLiteral(": English label is '") + button->property("text").toString()
               + QStringLiteral("'");
    }
    QObject* line = itemNamed(button, name + QStringLiteral("Arabic"));
    if (!line) {
        return name + QStringLiteral(": no Arabic label line");
    }
    if (line->property("text").toString() != arabic) {
        return name + QStringLiteral(": Arabic label is '") + line->property("text").toString()
               + QStringLiteral("'");
    }
    if (!line->property("visible").toBool()) {
        return name + QStringLiteral(": the Arabic label is not shown");
    }
    const QString family = qvariant_cast<QFont>(line->property("font")).family();
    if (family != arabicFamily) {
        return name + QStringLiteral(": Arabic label face is '") + family + QStringLiteral("'");
    }
    // A Column positions its children from a deferred polish that an unshown test window may not
    // run after an earlier test; ask the button's Column to lay out now so the order is real.
    if (auto* contentColumn = qvariant_cast<QObject*>(button->property("contentItem"))) {
        QMetaObject::invokeMethod(contentColumn, "forceLayout");
    }
    QObject* englishLine = itemNamed(button, name + QStringLiteral("English"));
    auto* englishItem = qobject_cast<QQuickItem*>(englishLine);
    auto* arabicItem = qobject_cast<QQuickItem*>(line);
    if (!englishItem || !arabicItem) {
        return name + QStringLiteral(": no English label line");
    }
    if (englishItem->property("text").toString() != english) {
        return name + QStringLiteral(": the English line reads '")
               + englishItem->property("text").toString() + QStringLiteral("'");
    }
    if (englishItem->mapToScene(QPointF(0, 0)).y() >= arabicItem->mapToScene(QPointF(0, 0)).y()) {
        return name + QStringLiteral(": English must sit above Arabic (English y=%1, Arabic y=%2)")
                          .arg(englishItem->mapToScene(QPointF(0, 0)).y())
                          .arg(arabicItem->mapToScene(QPointF(0, 0)).y());
    }
    const QString expectedName = english + QLatin1Char('\n') + arabic;
    if (accessibleName(button) != expectedName) {
        return name + QStringLiteral(": accessible name is '") + accessibleName(button)
               + QStringLiteral("'");
    }
    return QString();
}

// Every item named `name` in `root`'s visual tree. A Repeater's delegates are children of the item
// they are laid out in, not of the Repeater in the object tree, so `findChildren` cannot see them.
inline void collectNamed(QQuickItem* item, const QString& name, QList<QObject*>* out)
{
    for (QQuickItem* child : item->childItems()) {
        if (child->objectName() == name) {
            out->append(child);
        }
        collectNamed(child, name, out);
    }
}

inline QList<QObject*> itemsNamed(QObject* root, const QString& name)
{
    QList<QObject*> found;
    if (auto* item = qobject_cast<QQuickItem*>(root)) {
        collectNamed(item, name, &found);
    }
    return found;
}

inline QObject* itemNamed(QObject* root, const QString& name)
{
    const QList<QObject*> found = itemsNamed(root, name);
    return found.isEmpty() ? nullptr : found.first();
}

inline QQuickItem* popupContent(QObject* root, const QString& popupName)
{
    QObject* popup = root ? root->findChild<QObject*>(popupName) : nullptr;
    if (!popup) {
        return nullptr;
    }
    return qobject_cast<QQuickItem*>(popup->property("contentItem").value<QObject*>());
}

// D-08: `End hold` asks first, so every press goes through the popup - the button opens it, the
// popup's own confirm is what ends the hold. Returns false when any step did not happen. A Popup
// becomes visible only after the event loop has run, so each step waits for the change.
inline bool waitForBool(QObject* item, const char* name, bool expected)
{
    for (int i = 0; i < 200 && item; ++i) {
        if (item->property(name).toBool() == expected) {
            return true;
        }
        QTest::qWait(5);
    }
    return false;
}

// A Home screen hosted in a shown window, the way `openConnecting` hosts the Connecting screen: the
// End hold popup needs a window to own its overlay.
inline QObject* openHome(QQmlEngine& engine, QQuickWindow& window, FakeShellClient& client, QString* error)
{
    QObject* screen = instantiate(&engine, QStringLiteral("HomeScreen.qml"), error);
    if (!screen) {
        return nullptr;
    }
    screen->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client)));
    auto* item = qobject_cast<QQuickItem*>(screen);
    if (!item) {
        return screen;
    }
    window.resize(960, 640);
    item->setParentItem(window.contentItem());
    item->setSize(QSizeF(960, 640));
    window.show();
    window.requestActivate();
    QTest::qWaitForWindowExposed(&window);
    return screen;
}

inline bool pressEndHoldThroughThePopup(QObject* screen, QObject* endHoldButton)
{
    QObject* popup = screen ? screen->findChild<QObject*>(QStringLiteral("endHoldPopup")) : nullptr;
    if (!popup || !endHoldButton || popup->property("visible").toBool()) {
        return false;
    }
    if (!QMetaObject::invokeMethod(endHoldButton, "clicked") || !waitForBool(popup, "visible", true)) {
        return false;
    }
    QQuickItem* content = popupContent(screen, QStringLiteral("endHoldPopup"));
    QObject* confirmButton = itemNamed(content, QStringLiteral("endHoldConfirmButton"));
    if (!confirmButton || !QMetaObject::invokeMethod(confirmButton, "clicked")) {
        return false;
    }
    return waitForBool(popup, "visible", false);
}

// `Text.Wrap` and `Text.NoWrap` as QML's `wrapMode` property reports them (QQuickText::WrapMode).
inline const int QQuickText_NoWrap = 0;

inline QObject* buttonNamed(QObject* screen, const QString& name)
{
    return itemNamed(screen, name);
}

// The screens items are found by walking both trees: the QObject children and the Quick item
// children. Delegates a Repeater or a ListView makes are visual children of the item they sit in and
// are not always QObject children of anything above it, so `findChild` alone would never see a row.
inline QList<QObject*> visualTree(QObject* root)
{
    QList<QObject*> all;
    QSet<QObject*> seen;
    QList<QObject*> queue;
    queue.append(root);
    while (!queue.isEmpty()) {
        QObject* current = queue.takeFirst();
        if (!current || seen.contains(current)) {
            continue;
        }
        seen.insert(current);
        all.append(current);
        for (QObject* child : current->children()) {
            queue.append(child);
        }
        if (auto* item = qobject_cast<QQuickItem*>(current)) {
            for (QQuickItem* child : item->childItems()) {
                queue.append(child);
            }
        }
    }
    return all;
}

inline QList<QObject*> deepChildren(QObject* root, const QString& name)
{
    QList<QObject*> found;
    if (!root) {
        return found;
    }
    for (QObject* object : visualTree(root)) {
        if (object != root && object->objectName() == name) {
            found.append(object);
        }
    }
    return found;
}

inline QObject* deepChild(QObject* root, const QString& name)
{
    const QList<QObject*> found = deepChildren(root, name);
    return found.isEmpty() ? nullptr : found.first();
}

// Whether an item is actually shown: a Quick item has its own effective visibility, which follows the
// visual parents (the QObject parent chain of a delegate is not the one that hides it).
inline bool isShown(QObject* object)
{
    if (auto* item = qobject_cast<QQuickItem*>(object)) {
        return item->isVisible();
    }
    return effectivelyVisible(object);
}

inline bool seesText(QObject* root, const QString& text)
{
    for (QObject* object : visualTree(root)) {
        const QMetaObject* meta = object->metaObject();
        if (meta->indexOfProperty("text") >= 0 && meta->indexOfProperty("font") >= 0
                && object->property("text").toString() == text && isShown(object)) {
            return true;
        }
    }
    return false;
}

inline const QList<QSize>& customerDesktopSizes()
{
    // screens.md Common shell: "fixed window 1100x720 minimum 960x640".
    static const QList<QSize> sizes = { QSize(1100, 720), QSize(960, 640) };
    return sizes;
}

// The signed-in header is 64px (screens.md Common shell); a signed-in screen fills what is below it.
inline const int kSignedInHeaderPx = 64;

// The attached `Accessible` object of an item (`QQuickAccessibleAttached`) is a QObject child of it; its
// properties are read through the meta-object so the test needs no private Qt header.
inline QObject* accessibleOf(QObject* item)
{
    if (!item) {
        return nullptr;
    }
    for (QObject* child : item->children()) {
        if (qstrcmp(child->metaObject()->className(), "QQuickAccessibleAttached") == 0) {
            return child;
        }
    }
    return nullptr;
}

inline QString accessibleName(QObject* item)
{
    QObject* attached = accessibleOf(item);
    return attached ? attached->property("name").toString() : QString();
}

inline bool accessibleIgnored(QObject* item)
{
    QObject* attached = accessibleOf(item);
    return attached && attached->property("ignored").toBool();
}

inline int accessibleRole(QObject* item)
{
    QObject* attached = accessibleOf(item);
    return attached ? attached->property("role").toInt() : -1;
}

// The item an item's `Accessible.labelledBy` names. The Windows UI Automation bridge reports it as the
// element's "labeled by" (QAccessibleQuickItem::relations answers it for QAccessible::Label), so it is
// what a screen reader reads when the control's own name is empty.
inline QQuickItem* accessibleLabelItem(QObject* item)
{
    QObject* attached = accessibleOf(item);
    return attached ? qvariant_cast<QQuickItem*>(attached->property("labelledBy")) : nullptr;
}

// What a screen reader is told for an item: its own `Accessible.name`, else the label Qt Quick Controls
// take from a button's text, else the label the item is `Accessible.labelledBy`. Qt reports an empty
// own name for a password-echo field while accessibility is active, so the label relation is how that
// field is named whether or not accessibility is active.
inline QString spokenName(QObject* item)
{
    const QString own = accessibleName(item);
    if (!own.isEmpty()) {
        return own;
    }
    if (item && item->inherits("QQuickAbstractButton")) {
        return item->property("text").toString();
    }
    if (QQuickItem* label = accessibleLabelItem(item)) {
        const QString labelName = accessibleName(label);
        return labelName.isEmpty() ? label->property("text").toString() : labelName;
    }
    return QString();
}

// The name for a control: its own, or that of the nearest named group it sits in below `stopAt`.
inline QString nameOrGroupName(QQuickItem* control, QQuickItem* stopAt)
{
    const QString own = spokenName(control);
    if (!own.isEmpty()) {
        return own;
    }
    for (QQuickItem* item = control->parentItem(); item; item = item->parentItem()) {
        const QString group = accessibleName(item);
        if (!group.isEmpty()) {
            return group;
        }
        if (item == stopAt) {
            break;
        }
    }
    return QString();
}

inline bool isInteractiveControl(QObject* object)
{
    return object->inherits("QQuickAbstractButton") || object->inherits("QQuickTextInput")
           || object->inherits("QQuickComboBox") || object->inherits("QQuickAbstractSlider")
           || object->inherits("QQuickSpinBox");
}

// Every control under `root`; `onlyShown` keeps those a customer can see.
inline QList<QQuickItem*> controlsUnder(QObject* root, bool onlyShown)
{
    QList<QQuickItem*> controls;
    for (QObject* object : visualTree(root)) {
        auto* item = qobject_cast<QQuickItem*>(object);
        if (item && item != root && isInteractiveControl(item) && (!onlyShown || item->isVisible())) {
            controls.append(item);
        }
    }
    return controls;
}

// The controls with no name of their own and in no named group: what a screen reader would call
// "button" or "edit" and nothing else.
inline QStringList unnamedControls(QObject* root, bool onlyShown)
{
    QStringList unnamed;
    for (QQuickItem* control : controlsUnder(root, onlyShown)) {
        if (nameOrGroupName(control, qobject_cast<QQuickItem*>(root)).isEmpty()) {
            unnamed.append(QString::fromLatin1(control->metaObject()->className())
                           + QLatin1Char('#') + control->objectName());
        }
    }
    return unnamed;
}

// A screen in a real window of a given size, below the header when the screen has one. The window is
// shown and exposed so the Qt tab chain and the layout are the real ones.
struct Hosted
{
    QQuickWindow window;
    QQuickItem* item = nullptr;
    QSize size;

    bool show(QObject* root, const QSize& windowSize, int topInset, int fixedHeight = -1)
    {
        item = qobject_cast<QQuickItem*>(root);
        if (!item) {
            return false;
        }
        size = windowSize;
        window.resize(windowSize);
        item->setParentItem(window.contentItem());
        item->setPosition(QPointF(0, topInset));
        item->setSize(QSizeF(windowSize.width(),
                             fixedHeight >= 0 ? fixedHeight : windowSize.height() - topInset));
        window.show();
        if (!QTest::qWaitForWindowExposed(&window)) {
            return false;
        }
        window.requestActivate();
        return true;
    }

    // The window's own tab chain, in order: the label of each stop.
    QStringList tabOrder() const
    {
        QStringList stops;
        QSet<QQuickItem*> seen;
        QQuickItem* start = window.contentItem();
        QQuickItem* current = start->nextItemInFocusChain(true);
        // The chain wraps: the walk ends on the first item seen twice (or back at the window).
        for (int guard = 0; current && current != start && !seen.contains(current) && guard < 400;
             ++guard, current = current->nextItemInFocusChain(true)) {
            seen.insert(current);
            QString label = nameOrGroupName(current, item);
            if (current->inherits("QQuickListView")) {
                label = QStringLiteral("list:") + label;
            }
            stops.append(label.isEmpty() ? QStringLiteral("(unnamed ")
                                               + QString::fromLatin1(current->metaObject()->className())
                                               + QLatin1Char(')')
                                         : label);
        }
        return stops;
    }

    // The sentences that run outside the window (left, right, or - when `checkBottom` - below it).
    QStringList textsOutsideWindow(QObject* root, bool checkBottom)
    {
        window.grabWindow();
        QStringList outside;
        const QRectF bounds(0, 0, size.width(), size.height());
        for (QObject* object : visualTree(root)) {
            auto* text = qobject_cast<QQuickItem*>(object);
            if (!text || text->metaObject()->indexOfProperty("font") < 0
                || text->metaObject()->indexOfProperty("text") < 0 || !text->isVisible()
                || text->property("text").toString().isEmpty() || text->width() <= 0) {
                continue;
            }
            const QRectF where = text->mapRectToScene(QRectF(0, 0, text->width(), text->height()));
            if (where.left() < -1 || where.right() > bounds.right() + 1 || where.top() < -1
                || (checkBottom && where.bottom() > bounds.bottom() + 1)) {
                outside.append(text->property("text").toString());
            }
        }
        return outside;
    }
};

// The window's tab chain is exactly `expected`, in order. Uses the `host` and `where` of the check that
// calls it, and says what the chain really was when it differs.
#define COMPARE_TABS(expected)                                                                          \
    do {                                                                                                \
        const QStringList actualTabs = host.tabOrder();                                                 \
        const QStringList expectedTabs = (expected);                                                    \
        QVERIFY2(actualTabs == expectedTabs,                                                            \
                 qPrintable(where + QStringLiteral(": tab order is [") + actualTabs.join(" | ")         \
                            + QStringLiteral("], expected [") + expectedTabs.join(" | ")                \
                            + QStringLiteral("]")));                                                    \
    } while (0)

inline QString sizeLabel(const QSize& size)
{
    return QStringLiteral("%1x%2").arg(size.width()).arg(size.height());
}

// Words a stream-quality selector would carry. Settings alone determines stream quality (SC13): none of
// them may be on any other customer screen.
inline bool carriesAQualitySelectorWord(const QString& text)
{
    static const QRegularExpression words(
        QStringLiteral("bitrate|resolution|frame rate|1080p|1440p|720p|quality"),
        QRegularExpression::CaseInsensitiveOption);
    return text.contains(words);
}

inline void expectNoQualitySelector(QObject* root, const QString& where)
{
    for (QObject* object : visualTree(root)) {
        const QMetaObject* meta = object->metaObject();
        if (meta->indexOfProperty("text") < 0 || meta->indexOfProperty("font") < 0 || !isShown(object)) {
            continue;
        }
        const QString text = object->property("text").toString();
        QVERIFY2(!carriesAQualitySelectorWord(text),
                 qPrintable(where + QStringLiteral(": a stream quality control or word outside Settings: ")
                            + text));
    }
}

// A sentence's item, and whether it sits above another item on the screen (error text sits above the
// field or the button it belongs to, screens.md §22).
inline qreal sceneTop(QObject* object)
{
    auto* item = qobject_cast<QQuickItem*>(object);
    return item ? item->mapToScene(QPointF(0, 0)).y() : 0;
}

// An inline icon glyph is drawn at the `ui.md` §8 size, 20px (`Metrics.s5`), and fits the container it
// sits in (`containerHeight`, when given) without being squeezed or pushing its neighbours out.
inline void expectInlineGlyph(QObject* glyph, const QString& what, qreal containerHeight = -1)
{
    QVERIFY2(glyph, qPrintable(what + QStringLiteral(": the glyph is missing")));
    const int pixelSize = glyph->property("font").value<QFont>().pixelSize();
    QVERIFY2(pixelSize == 20,
             qPrintable(what + QStringLiteral(": glyph is %1px, ui.md §8 says 20px inline").arg(pixelSize)));
    if (containerHeight >= 0) {
        const qreal height = glyph->property("height").toReal();
        QVERIFY2(height <= containerHeight + 0.5,
                 qPrintable(what + QStringLiteral(": a %1px-tall glyph does not fit its %2px container")
                                .arg(height).arg(containerHeight)));
    }
}

// The app's window as main.qml lays it out, for pictures and whole-window checks: the title bar, then
// `shellContent` with the header (when asked) and one screen below it, and the sizing edges. The screen
// is QML source; it and the header read `client`.
struct LookWindow
{
    QScopedPointer<QObject> owner;
    QQuickWindow* window = nullptr;
    QString error;

    // True when the window is on screen and has drawn one frame.
    bool show(QQmlEngine& engine, QObject* client, const QByteArray& screen, bool header, const QSize& size)
    {
        engine.rootContext()->setContextProperty(QStringLiteral("fake"), client);
        const QByteArray source =
            "import QtQuick\n"
            "import QtQuick.Window\n"
            "import SeatHub.Tokens 1.0\n"
            "Window {\n"
            "    id: window\n"
            "    property alias shellContent: shell\n"
            "    flags: Qt.Window | Qt.FramelessWindowHint\n"
            "    color: Look.page\n"
            "    width: " + QByteArray::number(size.width()) + "\n"
            "    height: " + QByteArray::number(size.height()) + "\n"
            "    TitleBar {\n"
            "        id: titleBar\n"
            "        objectName: 'titleBar'\n"
            "        window: window\n"
            "        anchors.left: parent.left\n"
            "        anchors.right: parent.right\n"
            "        anchors.top: parent.top\n"
            "    }\n"
            "    Item {\n"
            "        id: shell\n"
            "        anchors.left: parent.left\n"
            "        anchors.right: parent.right\n"
            "        anchors.top: titleBar.bottom\n"
            "        anchors.bottom: parent.bottom\n"
            "        AppHeader {\n"
            "            id: header\n"
            "            client: fake\n"
            "            visible: " + QByteArray(header ? "true" : "false") + "\n"
            "            anchors.left: parent.left\n"
            "            anchors.right: parent.right\n"
            "            anchors.top: parent.top\n"
            "        }\n"
            "        Item {\n"
            "            anchors.left: parent.left\n"
            "            anchors.right: parent.right\n"
            "            anchors.top: header.visible ? header.bottom : parent.top\n"
            "            anchors.bottom: parent.bottom\n"
            + screen +
            "\n        }\n"
            "    }\n"
            "    ResizeEdges { window: window }\n"
            "}\n";

        QQmlComponent component(&engine);
        component.setData(source, QUrl::fromLocalFile(guiDir() + QStringLiteral("/LookWindow.qml")));
        owner.reset(component.create());
        window = qobject_cast<QQuickWindow*>(owner.data());
        if (!window) {
            error = component.errorString();
            return false;
        }
        window->show();
        if (!QTest::qWaitForWindowExposed(window)) {
            error = QStringLiteral("the window was never exposed");
            return false;
        }
        window->requestActivate();
        if (window->grabWindow().isNull()) {
            error = QStringLiteral("the window drew no frame");
            return false;
        }
        return true;
    }
};

// Saves the window as drawn to `<SEATHUB_LOOK_DIR>/<state>@<window width>.png`, to hold beside the drawing
// (`state` is its id there, `rentapc.html#<state>@1100`). Does nothing while SEATHUB_LOOK_DIR is empty.
inline void savePicture(QQuickWindow* window, const QString& state)
{
    const QString folder = qEnvironmentVariable("SEATHUB_LOOK_DIR");
    if (folder.isEmpty()) {
        return;
    }
    QVERIFY(QDir().mkpath(folder));
    const QString path = QStringLiteral("%1/%2@%3.png").arg(folder, state).arg(window->width());
    QVERIFY2(window->grabWindow().save(path), qPrintable(path));
}

} // namespace UiFixture
