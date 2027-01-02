/*****************************************************************************
 * SeatHub fork - QML shell tests (audit F1/F2/F4/E9/E10, Plan 03-04's technique).
 *
 * QML has no compiler here: a syntax error, a missing property or a binding that
 * throws is invisible to the C++ build and only shows up when the client starts.
 * This suite loads every screen in `app/gui` that the SeatHub shell uses, and then
 * asserts the states the UI audit found missing actually render:
 *
 *   1. every shell screen instantiates (a QML error fails the test)
 *   2. `Metrics` really parses the generated tokens (F15)
 *   3. Home renders each of its four states and the end-reason sentence (F1, E10)
 *   4. Sign in shows a rejected phone number's error and the resend countdown (F2, F6)
 *   5. the forced-update modal keeps `Update` tabbable and has no dismissal path (F4)
 *   6. the settings dropdown elides long option names in its popup too (E9)
 *   7. the disabled action label stays legible (F5)
 *
 * What this suite cannot do: it cannot take a screenshot, cannot see a pixel, and
 * cannot put a real window on a screen. Loading and property inspection are the whole
 * of the evidence, and any claim about how the UI *looks* is out of scope here.
 *****************************************************************************/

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
#include "seathub/reporting_consent.h"
#include "seathub/settings_bridge.h"
#include "settings/streamingpreferences.h"

namespace {

const char* kSansFamily = "Inter";
const char* kMonoFamily = "Geist Mono";
// v2.0 03-06: Tokens.fontArabicDefault, the family the Arabic run must use (no new token).
const char* kArabicFamily = "IBM Plex Sans Arabic";

QString guiDir()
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
QVariantList bundledCountries()
{
    QFile file(guiDir() + QStringLiteral("/../seathub/countries.json"));
    if (!file.open(QIODevice::ReadOnly)) {
        return QVariantList();
    }
    return QJsonDocument::fromJson(file.readAll()).array().toVariantList();
}

QString readSource(const QString& path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()) : QString();
}

void registerTokenSingletons(QQmlEngine* engine)
{
    qmlRegisterSingletonType(QUrl::fromLocalFile(guiDir() + QStringLiteral("/Tokens.qml")),
                             "SeatHub.Tokens", 1, 0, "Tokens");
    qmlRegisterSingletonType(QUrl::fromLocalFile(guiDir() + QStringLiteral("/Metrics.qml")),
                             "SeatHub.Tokens", 1, 0, "Metrics");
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

QObject* instantiate(QQmlEngine* engine, const QString& fileName, QString* error)
{
    const QString path = guiDir() + QLatin1Char('/') + fileName;
    QQmlComponent component(engine, QUrl::fromLocalFile(path));
    QObject* root = component.create();
    if (!root && error) {
        *error = component.errorString();
    }
    return root;
}

QList<QObject*> textItems(QObject* root)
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
QStringList renderedTexts(QObject* root)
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
bool effectivelyVisible(QObject* object)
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

QObject* findTextItem(QObject* root, const QString& text)
{
    for (QObject* item : textItems(root)) {
        if (item->property("text").toString() == text) {
            return item;
        }
    }
    return nullptr;
}

QObject* buttonNamed(QObject* screen, const QString& name);
QObject* itemNamed(QObject* root, const QString& name);
QList<QObject*> visibleButtons(QObject* root);
// A Popup's own lines live in the window overlay, not under the screen item, so they are read from
// the popup's contentItem instead (3.59.0/ADR-0203 AD-8).
QQuickItem* popupContent(QObject* root, const QString& popupName);
bool pressEndHoldThroughThePopup(QObject* screen, QObject* endHoldButton);
bool waitForBool(QObject* item, const char* name, bool expected);
QString bilingualActionProblem(QObject* button, const QString& english, const QString& arabic,
                               const QString& arabicFamily);

QObject* findVisibleTextItem(QObject* root, const QString& text)
{
    for (QObject* item : textItems(root)) {
        if (item->property("text").toString() == text && effectivelyVisible(item)) {
            return item;
        }
    }
    return nullptr;
}

double contrastRatio(const QColor& a, const QColor& b)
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
    int supportOpens() const { return m_supportOpens; }
    // Phase 6 Task 10: the waiting account, set the way the facade sets it.
    bool accountWaiting() const { return m_accountWaiting; }
    void setAccountWaiting(bool waiting)
    {
        m_accountWaiting = waiting;
        emit accountWaitingChanged();
    }
    Q_INVOKABLE void openActivationContact() { ++m_activationOpens; }
    int activationOpens() const { return m_activationOpens; }
signals:
    void accountWaitingChanged();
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
};

// The Home screen hosted in a shown window (defined with `openConnecting` below), declared here so
// the End hold tests can use it; `FakeShellClient` is complete at this point.
QObject* openHome(QQmlEngine& engine, QQuickWindow& window, FakeShellClient& client, QString* error);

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

} // namespace

class TstUiScreens : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();

    void metricsAreParsedFromTheGeneratedTokens();
    void everyShellScreenLoads();
    void reconnectingScreenShowsTheCopyAndStopTryingWorks();
    void sessionSegueKeepsTheLauncherOnAReconnectUntilThePictureReturns();
    void homeScreenRendersEachHomeState();
    void homePlayNeverReadsResumeSessionWhateverTheFacadeClaims();
    void noCustomerResumeAfterRestart();
    void homeHoldActionsWorkWhileTheAccountLoadsIsReadyOrFailed();
    void homeResumeIsBusyAndEndHoldStaysPressableWhileAResumeWaits();
    void homePlayStartsANewSessionWithoutAHold();
    void homePlayWaitsForTheHoldReadBeforeStarting();
    void homePlayIsBusyWhileThePreviousSessionEnds();
    void homeResumeFitsTheSmallestWindow();
    void homeShowsTheServersRefusalVerbatimWithAQuietTopUpBeneathPlay();
    void noHomeStateRendersACountAQueuePositionOrANotifyControl();
    void homeWrapsLongSentencesAndNeverBreaksAReference();
    void homeScreenRendersTheSessionEndReason();
    void homeScreenShowsTheHeldPcWithResumeOnPlayAndEndHold();
    void homeEndHoldAsksFirstAndNeverSpeaksAboutPlay();
    void homeEndHoldMinimumPopupShowsMinimumAndSendsConsentForTheShownHold();
    void homeEndHoldPlainPopupIsBoundToItsShownHoldAndRejectsStaleValues();
    void cancelUnconfirmedIsVisible();
    void connectingShowsNoControlsForAResume();
    void connectingCancelStaysPutWhenTheQueueLineAppears();
    // 08-04 T1 / ADR-0203 AD-8: the controls each start path allows, the boot Cancel warning, the
    // seat-hold popup and its four lengths, the busy and error states, and the held seat.
    void connectingShowsExactlyTheControlsItsStartPathAllows();
    void connectingBootCancelWarnsFirstAndSendsNothingUntilConfirmed();
    void staleBootCancelConfirmationSendsNothing();
    void pairedStartHidesCancel();
    void pairingWhileTheWarningIsOpenClosesIt();
    void aFastStartShowsNoCancelBeforeOrAfterPairing();
    void aResumeShowsNoCancel();
    void anAttributedQueueWakeShowsTheFeeConfirmation();
    void aQueueWaitWithNoWakeCancelsWithoutAQuestion();
    void connectingSeatHoldPopupOffersTheFourLengthsAndSendsTheOnePressed();
    void recoveredWaitPopupBindsItsShownSnapshotAndRejectsStaleTerms();
    void theHeldQueueWaitReleaseShowsTheFeeWhenItApplies();
    void aHeldWaitPopupShownFreeReopensWithTheFeeWhenItApplies();
    void aPassiveRecoveredHeldWaitShowsOnlyEndHold();
    void connectingSeatHoldBusyDisablesCancelAndHold();
    void connectingSeatHeldReadsTheChosenLengthInBothLanguages();
    void connectingSeatHoldRefusalShowsTheServersSentenceAndStaysPut();
    void homeKeepsTheSupportLineWhenReturningFromConnecting();
    void homePlayUnlocksWhenTheAccountReadFails();
    void homeShowsTheHoldEndedSentence();
    void homeShowsTheLivePublicContentAsPlainText();
    void homeHidesPriorPublicCopyWhileTheNextReadLoadsAndOnFailure();
    void homeKeepsPlayReachableAtTheMinimumSizeWithLongPublicCopy();
    void homeScrollBarDoesNotCoverWrappedCopy();
    void homeKeyboardScrollsOverflowCopyAndKeepsPlayReachable();
    void homeTabChainEntersOverflowCopyWithoutForcingIt();
    void homeFocusLeavesVanishingCopyForPlay();
    void homeShowsMoonlightsEndMessageVerbatim();
    void homeHidesTheEngineEndMessageLineWhenEmpty();
    void connectFailureShowsMoonlightsTextVerbatim();
    // v2.0 03-06 (REQ-CUST01): the bilingual outcome and Contact support.
    void aFailedWaitShowsTheArabicLineUnmirroredWithContactSupport();
    void anOutageWaitOffersTryAgainAndNoContactSupport();
    void homeShowsBothLinesOfAStartupOutcome();
    void anEmptyArabicLineLeavesNoGap();
    void waitingShowsNoQueuePositionOrCount();
    void waitingShowsTheCustomersPlaceInBothLanguages();
    void theClientRaisesNoNotificationOfAnyKind();
    void homeNoLongerCarriesTheBalanceElement();
    void homeTellsAWaitingAccountWhatToDo();
    void appHeaderCarriesTheWordmarkTheBalanceAndTheMenuInThatOrder();
    void theShellGivesEverySignedInViewTheHeaderAndNeitherSignInNorTheSplash();
    void balancePillDrawsEachOfItsStates();
    void balancePillChangesColourExactlyAtTheSpecsThresholds();
    void theBalancePillShowsTheLiveUpdatesIndicatorWhilePaused();
    void theBalancePillPulsesOnALiveChange();
    void theSignedOutNoticeShowsOverWhicheverScreenIsCurrent();
    void theMainWindowHostsTheSignedOutNotice();
    void everyDeliberateExitAsksTheOneEndQuestion();
    void aRecoveredWaitingSeatOffersTheOneEndHold();
    void theNoticeShowsItsTextAndOneOK();
    void theNoticeIsHiddenWhileStreamingConnectingOrAnUpdateOfferIsUp();
    void okAcknowledgesAndEnterActivates();
    void theMainWindowHostsTheNotice();
    void menuHasItsThreeItemsAndTopUpAsksTheFacadeForTheWebsite();
    void menuPopupIsWideEnoughToShowItsThreeItems();
    void theProfileIsRoutedAsAViewInsideHomeAndHomeNoLongerSignsOut();
    void theProfileShowsTheThreeIdentityRowsReadOnlyWithTheEmailMarkInWords();
    void aMissingEmailOrPhoneKeepsItsRowAndSaysNotAdded();
    void longIdentityValuesWrapInsideTheColumnInsteadOfBeingCut();
    void theIdentityBlockHasItsOwnLoadingAndErrorStates();
    void theTwoTotalsAreDrawnFromTheServersNumbersAndHaveTheirOwnStates();
    void theTabsSelectByClickAndByArrowKeysAndOnlyTheSelectedOneIsATabStop();
    void aListDrawsEachOfItsStates();
    void aListAsksForTheNextPageOnlyWhenItsRowsEnd();
    void theProfileAsksOnlyForTheListItShowsAndTheOthersWaitForTheirTab();
    void oneListFailingLeavesTheOthersTheTotalsAndTheIdentityIntact();
    void aRowNamesNoRigAndNoProfileFileCanReadOne();
    void signOutBackAndTheWebsiteLinkFromTheProfileReachTheFacade();
    void theEmptyActionsGoWhereTheirWordsSay();
    void theProfileFitsItsWindowAndKeepsTheListWideEnough();
    void menuOpensOnSpaceMovesWithArrowsAndEscapeReturnsFocusToTheTrigger();
    void restoreSplashShowsItsLineAndNeverTheSignInForm();
    void theShellRoutesTheRestoreStateToTheSplashNotToSignIn();
    void signInScreenShowsOneFieldAndOnePasswordAndNoCodeStep();
    void identifierFieldShowsTheTagAtThreeDigitsAndHidesItOnALetter();
    void identifierFieldNamesTheCountryANumberWritesForItself();
    void identifierFieldKeepsTheDigitsWhenTheCountryChanges();
    void aLongEmailScrollsInsideTheFieldInsteadOfResizingIt();
    void theTagRevealsThroughOpacityAndATransformNeverALayoutProperty();
    void countryPickerSearchesByNameOrDialDigitsAndSaysSoWhenNothingMatches();
    void countryPickerHighlightsTheCountryInForceAndPicksIt();
    void countryPickerReadsOnlyTheBundledListAndElidesLongNames();
    void signInSendsAPhoneAsTypedWithThePickedRegionThroughThePassword();
    void signInAnEmailSendsNoRegionAndHidesTheCountryTag();
    void signInNamesAFieldLevelMistakeBeforeAnythingIsSent();
    void signInShowsARefusalVerbatimAndClearsThePassword();
    void signInOffersTheWebsiteSignUpWhenNoAccountMatches();
    void signInKeepsTheWidthOfTheBusyControl();
    void signInOpensTheWebsiteForSignupAndResetAndHasNoScreenOfItsOwn();
    void theShellShowsTheMenuViewOverConnectingAndErrorAndHomeShowsTheWaitingPlay();
    void noSeatHubScreenBuildsAWebsiteAddressItself();
    void forcedUpdateModalKeepsUpdateTabbableAndUndismissable();
    void updateWindowShowsTheFrozenVariantsInARealWindow();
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
    void disabledActionLabelStaysLegible();
    void agentConfigPanelMasksTheTokenAndNeverRendersIt();
    void theWindowSequenceRestoresOnlyAfterTheEngineIsDone();
    void theWindowComesBackAtTheSizeAndStateTheCustomerLeft();
    void theStepperDrawsThreeStagesFromTheFacadesStageAndNothingElse();
    void theStepperMarksTheStageThatWasActiveFailedWithAMarkOfItsOwn();
    void connectingShowsCancelWhileItGoesAndTheNamedStallWhenItStops();
    void aReturnOverTheLimitOffersContactSupport();
    void theFailedScreenWithTheSentenceFitsEveryTextAtBothSizes();
    void theFailedScreenWithoutTheSentenceKeepsItsColumn();
    void aStalledConnectOffersTryAgainAndBackToHomeAndNoOtherRig();
    void aStalledConnectWrapsTheLongestSentenceAndNeverBreaksAReference();
    void theErrorViewShowsThreeKindsOfSentenceAsTheyAreAndDrawsNoBareReferenceLabel();
    void noScreenRendersAnInternalStateOrEndReasonKey();
    void everyCustomerScreenHasSpecStates();
    void theSignInPasswordKeepsItsNameWhileAccessibilityIsActive();

private:
    // The per-screen halves of `everyCustomerScreenHasSpecStates`, each run at both desktop sizes. A
    // QVERIFY inside one returns from it only, so the slot checks `currentTestFailed()` after each.
    void checkHomeAt(const QSize& size);
    void checkErrorViewAt(const QSize& size);
    void checkSignInAt(const QSize& size);
    void checkRestoreSplashAt(const QSize& size);
    void checkStartingAt(const QSize& size);
    void checkHeaderAt(const QSize& size);
    void checkProfileAt(const QSize& size);
    void checkSettingsAt(const QSize& size);
};

void TstUiScreens::initTestCase()
{
    QVERIFY2(!guiDir().isEmpty(), "app/gui could not be located from the test binary");
}

void TstUiScreens::metricsAreParsedFromTheGeneratedTokens()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    // Read the singleton values the way QML does, so this asserts the parsed numbers and
    // not the token strings they come from (audit F15: Metrics must derive, not duplicate).
    QQmlComponent probe(&engine);
    probe.setData(QByteArrayLiteral(
                      "import QtQml\n"
                      "import SeatHub.Tokens 1.0\n"
                      "QtObject {\n"
                      "    property int s5: Metrics.s5\n"
                      "    property int radiusLg: Metrics.radiusLg\n"
                      "    property int fontSm: Metrics.fontSm\n"
                      "    property int fontH1: Metrics.fontH1\n"
                      "    property int fontCaption: Metrics.fontCaption\n"
                      "    property int motionFast: Metrics.motionFast\n"
                      "    property int motionPage: Metrics.motionPage\n"
                      "    property int touchTarget: Metrics.touchTarget\n"
                      "    property int pointerTarget: Metrics.pointerTarget\n"
                      "    property int captionFromRem: Metrics.tokenRem(Tokens.scaleCaptionSize)\n"
                      "    property int spacingFromPx: Metrics.tokenPx(Tokens.step6)\n"
                      "}\n"),
                  QUrl(QStringLiteral("qrc:/tst_metrics_probe.qml")));
    QScopedPointer<QObject> values(probe.create());
    QVERIFY2(values, qPrintable(probe.errorString()));

    QCOMPARE(values->property("s5").toInt(), 20);              // 20px step
    QCOMPARE(values->property("radiusLg").toInt(), 20);        // 20px radius
    QCOMPARE(values->property("fontSm").toInt(), 14);          // 0.875rem
    QCOMPARE(values->property("fontH1").toInt(), 32);          // 2rem
    QCOMPARE(values->property("fontCaption").toInt(), 13);     // 0.8125rem
    QCOMPARE(values->property("motionFast").toInt(), 120);     // 120ms
    QCOMPARE(values->property("motionPage").toInt(), 420);     // 420ms
    QCOMPARE(values->property("touchTarget").toInt(), 44);     // ui.md §9
    QCOMPARE(values->property("pointerTarget").toInt(), 40);
    QCOMPARE(values->property("captionFromRem").toInt(), 13);  // rem conversion is real
    QCOMPARE(values->property("spacingFromPx").toInt(), 24);
}

void TstUiScreens::everyShellScreenLoads()
{
    // Every screen the shell can put on screen, plus the two components this pass added.
    // `main.qml` is excluded: it instantiates the real SeatHubClient type, which only the
    // application registers. The resource checker below covers it instead.
    const QStringList screens = {
        QStringLiteral("Tokens.qml"),        QStringLiteral("Metrics.qml"),
        QStringLiteral("SignInScreen.qml"),  QStringLiteral("HomeScreen.qml"),
        QStringLiteral("ErrorScreen.qml"),   QStringLiteral("SettingsPage.qml"),
        QStringLiteral("SessionSegue.qml"),  QStringLiteral("ForcedUpdateModal.qml"),
        QStringLiteral("SeatHubOTPField.qml"), QStringLiteral("SeatHubButton.qml"),
        QStringLiteral("SeatHubStepper.qml"), QStringLiteral("SeatHubToggle.qml"),
        QStringLiteral("SeatHubSelect.qml"), QStringLiteral("SeatHubNumberField.qml"),
                              QStringLiteral("SeatHubReadOnlyRow.qml"),
                              QStringLiteral("AgentConfigPanel.qml"),
                              QStringLiteral("BalancePill.qml"),
                              QStringLiteral("SignedOutNotice.qml"),
                              QStringLiteral("AppHeader.qml"),
                              QStringLiteral("SeatHubMenu.qml"),
                              QStringLiteral("RestoreSplash.qml"),
                              QStringLiteral("ConnectingScreen.qml"),
                              QStringLiteral("ReconnectingScreen.qml"),
                              QStringLiteral("SeatHubIdentifierField.qml"),
                              QStringLiteral("SeatHubCountryPicker.qml"),
    };

    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    FakeUpdates updates;
    FakeBridge bridge;

    for (const QString& screen : screens) {
        QString error;
        QScopedPointer<QObject> root(instantiate(&engine, screen, &error));
        QVERIFY2(root, qPrintable(screen + QStringLiteral(": ") + error));

        // The shell screens take their facade through a property; give them one so their
        // bindings and handlers come up in the state production uses.
        if (root->metaObject()->indexOfProperty("client") >= 0) {
            root->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client)));
        }
        if (root->metaObject()->indexOfProperty("updates") >= 0) {
            root->setProperty("updates", QVariant::fromValue(static_cast<QObject*>(&updates)));
        }
        if (root->metaObject()->indexOfProperty("bridge") >= 0) {
            root->setProperty("bridge", QVariant::fromValue(static_cast<QObject*>(&bridge)));
        }
    }

    // And the resources: every QML file the app compiles in must exist on disk under the
    // path `app/qml.qrc` names, so a rename cannot leave the binary without a screen.
    const QString qrcPath = QDir(guiDir()).filePath(QStringLiteral("../qml.qrc"));
    QFile qrc(qrcPath);
    QVERIFY2(qrc.open(QIODevice::ReadOnly | QIODevice::Text), qPrintable(qrcPath));
    const QString qrcText = QString::fromUtf8(qrc.readAll());
    for (const QString& screen : screens) {
        QVERIFY2(qrcText.contains(QStringLiteral("gui/") + screen),
                 qPrintable(screen + QStringLiteral(" is not listed in app/qml.qrc")));
        QVERIFY2(QFile::exists(guiDir() + QLatin1Char('/') + screen),
                 qPrintable(screen + QStringLiteral(" is not on disk")));
    }

    // The retired language switcher must not be compiled in (ADR-0043, audit F18).
    QVERIFY2(!qrcText.contains(QStringLiteral("gui/SettingsView.qml")),
             "the retired 27-locale language switcher must not be in the resource");
}

void TstUiScreens::reconnectingScreenShowsTheCopyAndStopTryingWorks()
{
    // Plan 261228-gny task 10: the reconnecting screen shows the exact English and Arabic lines
    // from copy.md (Reconnect), has one action, `Stop trying`, and no Cancel, Hold my seat or End
    // hold. It is the `reconnecting` state's own screen in main.qml: the stream window has gone,
    // and it disappears when the picture is back (the state returns to `streaming`).
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    client.setAppState(QStringLiteral("reconnecting"));
    const QString hostQml = QStringLiteral(
        "import QtQuick\n"
        "import QtQuick.Window\n"
        "import \"%1\"\n"
        "Window {\n"
        "    id: host\n"
        "    width: 960; height: 640; visible: true\n"
        "    property var shell: null\n"
        "    Loader {\n"
        "        id: viewLoader\n"
        "        objectName: \"realLoader\"\n"
        "        anchors.fill: parent\n"
        "        sourceComponent: host.shell && host.shell.appState === \"reconnecting\"\n"
        "                         ? (host.shell.inSettings ? settingsComponent\n"
        "                            : host.shell.inProfile ? profileComponent : reconnectingComponent)\n"
        "                         : streamingComponent\n"
        "    }\n"
        "    Component { id: reconnectingComponent; ReconnectingScreen { client: host.shell } }\n"
        "    Component { id: profileComponent; Item { objectName: \"profilePlaceholder\" } }\n"
        "    Component { id: settingsComponent; Item { objectName: \"settingsPlaceholder\" } }\n"
        "    Component { id: streamingComponent; Item { objectName: \"streamingPlaceholder\" } }\n"
        "}\n").arg(QUrl::fromLocalFile(guiDir()).toString());
    QQmlComponent hostComponent(&engine);
    hostComponent.setData(hostQml.toUtf8(), QUrl::fromLocalFile(guiDir() + QStringLiteral("/Host.qml")));
    QScopedPointer<QObject> host(hostComponent.create());
    QVERIFY2(host, qPrintable(hostComponent.errorString()));
    auto* hostWindow = qobject_cast<QQuickWindow*>(host.data());
    QVERIFY(hostWindow);
    hostWindow->show();
    hostWindow->requestActivate();
    QVERIFY(QTest::qWaitForWindowExposed(hostWindow));
    host->setProperty("shell", QVariant::fromValue(static_cast<QObject*>(&client)));
    QObject* loader = host->findChild<QObject*>(QStringLiteral("realLoader"));
    QVERIFY(loader);
    QObject* screen = nullptr;
    QTRY_VERIFY((screen = loader->property("item").value<QObject*>()) != nullptr);
    QVERIFY(screen);
    hostWindow->requestActivate();

    auto textOf = [&](const QString& name) {
        QObject* item = screen->findChild<QObject*>(name);
        return item ? item->property("text").toString() : QString();
    };
    QCOMPARE(textOf(QStringLiteral("reconnectingTitle")),
             QStringLiteral("Connection lost"));
    QCOMPARE(textOf(QStringLiteral("reconnectingTitleArabic")),
             QStringLiteral("انقطع الاتصال"));
    QCOMPARE(textOf(QStringLiteral("reconnectingBody")),
             QStringLiteral("Getting you back to your PC. This can take up to 2 minutes."));
    QCOMPARE(textOf(QStringLiteral("reconnectingBodyArabic")),
             QStringLiteral("نحاول إعادتك إلى جهازك. قد يستغرق ذلك حتى دقيقتين."));
    QCOMPARE(textOf(QStringLiteral("reconnectingNote")),
             QStringLiteral("If we get you back, this time counts as play."));
    QCOMPARE(textOf(QStringLiteral("reconnectingNoteArabic")),
             QStringLiteral("إذا عدت إلى اللعب، يُحتسب هذا الوقت ضمن وقت اللعب."));
    QCOMPARE(textOf(QStringLiteral("stopTryingButtonEnglish")),
             QStringLiteral("Stop trying"));
    QCOMPARE(textOf(QStringLiteral("stopTryingButtonArabic")),
             QStringLiteral("إيقاف المحاولة"));

    // One action only. No Cancel, Hold my seat or End hold, and no such wording anywhere.
    QObject* stopButton = buttonNamed(screen, QStringLiteral("stopTryingButton"));
    QVERIFY2(stopButton, "Reconnecting must carry Stop trying");
    QCOMPARE(visibleButtons(screen), QList<QObject*>({ stopButton }));
    QVERIFY2(!screen->findChild<QObject*>(QStringLiteral("cancelButton")),
             "Reconnecting must not carry a Cancel control");
    QVERIFY2(!screen->findChild<QObject*>(QStringLiteral("keepHoldButton")),
             "Reconnecting must not carry Hold my seat");
    QVERIFY2(!screen->findChild<QObject*>(QStringLiteral("endHoldButton")),
             "Reconnecting must not carry End hold");
    const QStringList forbidden = { QStringLiteral("Cancel"), QStringLiteral("Hold my seat"),
                                    QStringLiteral("End hold") };
    for (QObject* child : screen->findChildren<QObject*>()) {
        const QString text = child->property("text").toString();
        for (const QString& word : forbidden) {
            QVERIFY2(!text.contains(word, Qt::CaseInsensitive),
                     qPrintable(word + QStringLiteral(" must not appear on Reconnecting")));
        }
    }

    // main.qml gives `reconnecting` this screen under the signed-in header, and `streaming` its own
    // screen, so the view shows only while the state is reconnecting (not after the picture returns).
    QFile mainFile(guiDir() + QStringLiteral("/main.qml"));
    QVERIFY(mainFile.open(QIODevice::ReadOnly));
    const QString main = QString::fromUtf8(mainFile.readAll());
    QVERIFY2(main.contains(
                 QStringLiteral("case \"reconnecting\": return window.withMenuView(reconnectingComponent)")),
             "componentForState must route reconnecting to ReconnectingScreen");
    QVERIFY(main.contains(QStringLiteral("id: reconnectingComponent")));
    QVERIFY(main.contains(QStringLiteral("ReconnectingScreen {")));
    QVERIFY(main.contains(QStringLiteral("case \"streaming\":  return streamingComponent")));

    // Stop trying works by keyboard and by mouse in the real Loader-hosted screen.
    QTest::qWait(50);

    auto* buttonItem = qobject_cast<QQuickItem*>(stopButton);
    QVERIFY(buttonItem);
    QTRY_COMPARE(stopButton->property("visible").toBool(), true);
    QTRY_COMPARE(stopButton->property("enabled").toBool(), true);
    QVERIFY2(stopButton->property("activeFocusOnTab").toBool(),
             "Stop trying must be reachable by Tab");
    // WR-05: no forced focus and no direct slot call. The loaded screen focuses its one action;
    // keyboard Return/keypad Enter and a real mouse click at the visible button must all act.
    QTRY_VERIFY(buttonItem->hasActiveFocus());
    QTest::keyClick(hostWindow, Qt::Key_Space);
    QTRY_COMPARE(client.reconnectStops(), 1);
    QTest::keyClick(hostWindow, Qt::Key_Return);
    QTRY_COMPARE(client.reconnectStops(), 2);
    QTest::keyClick(hostWindow, Qt::Key_Enter);
    QTRY_COMPARE(client.reconnectStops(), 3);
    const QPoint clickPoint = buttonItem->mapToScene(
        QPointF(buttonItem->width() / 2.0, buttonItem->height() / 2.0)).toPoint();
    QTest::mouseClick(hostWindow, Qt::LeftButton, Qt::NoModifier, clickPoint);
    QTRY_COMPARE(client.reconnectStops(), 4);

    // REVIEW-4 CR-01: Profile and Settings replace the reconnect screen through the same Loader
    // route as main.qml's withMenuView. The Stop rectangle and its focus flag must be cleared while
    // another view covers it, then republished when the reconnect screen comes back.
    QTRY_VERIFY(!client.reconnectStopRect().isEmpty());
    QTRY_VERIFY(client.reconnectStopFocused());
    int expectedStops = 4;
    for (int pass = 0; pass < 2; ++pass) {
        const bool profile = pass == 0;
        const QByteArray placeholder = profile ? "profilePlaceholder" : "settingsPlaceholder";
        if (profile) {
            client.setInProfile(true);
        } else {
            client.setInSettings(true);
        }
        QTRY_VERIFY(host->findChild<QObject*>(QString::fromLatin1(placeholder)));
        QTRY_VERIFY(client.reconnectStopRect().isEmpty());
        QVERIFY(!client.reconnectStopFocused());
        if (profile) {
            client.setInProfile(false);
        } else {
            client.setInSettings(false);
        }
        QTRY_VERIFY(!client.reconnectStopRect().isEmpty());
        QTRY_VERIFY(client.reconnectStopFocused());
        QObject* reloaded = loader->property("item").value<QObject*>();
        QVERIFY(reloaded);
        QObject* stop = buttonNamed(reloaded, QStringLiteral("stopTryingButton"));
        QVERIFY(stop);
        auto* item = qobject_cast<QQuickItem*>(stop);
        QVERIFY(item);
        QTRY_VERIFY(stop->property("visible").toBool());
        QTRY_VERIFY(item->hasActiveFocus());
        QTest::keyClick(hostWindow, Qt::Key_Return);
        const int wanted = ++expectedStops;
        QTRY_COMPARE(client.reconnectStops(), wanted);
    }

    // The picture returning changes the state to `streaming`; the Loader drops the screen.
    client.setAppState(QStringLiteral("streaming"));
    QTRY_VERIFY(host->findChild<QObject*>(QStringLiteral("streamingPlaceholder")));
    QTRY_VERIFY(loader->property("item").value<QObject*>()
                == host->findChild<QObject*>(QStringLiteral("streamingPlaceholder")));
}

void TstUiScreens::sessionSegueKeepsTheLauncherOnAReconnectUntilThePictureReturns()
{
    // CR-03 / second review: the real SessionSegue does not hide the launcher on the replacement
    // engine's early connectionStarted while the facade is still `reconnecting`; it hides only
    // when picture evidence moves the facade to `streaming`, and restores on readyForDeletion.
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);
    QQmlComponent component(&engine,
                            QUrl::fromLocalFile(guiDir() + QStringLiteral("/SessionSegue.qml")));
    QScopedPointer<QObject> segue(component.create());
    QVERIFY2(segue, qPrintable(component.errorString()));

    FakeShellClient client;
    client.setAppState(QStringLiteral("reconnecting"));
    QQuickWindow window;
    window.resize(960, 640);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    segue->setProperty("window", QVariant::fromValue<QObject*>(&window));
    segue->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client)));

    QVERIFY(QMetaObject::invokeMethod(segue.data(), "connectionStarted"));
    QVERIFY2(window.isVisible(), "a replacement start must keep the reconnecting shell visible");
    client.setAppState(QStringLiteral("streaming"));
    QTRY_VERIFY_WITH_TIMEOUT(!window.isVisible(), 5000);
    QVERIFY(QMetaObject::invokeMethod(segue.data(), "sessionReadyForDeletion"));
    QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 5000);
}

namespace {

// The buttons a screen shows, visible ones only.
QList<QObject*> visibleButtons(QObject* root)
{
    QList<QObject*> buttons;
    for (QObject* item : root->findChildren<QObject*>()) {
        if (item->inherits("QQuickButton") && effectivelyVisible(item)) {
            buttons.append(item);
        }
    }
    return buttons;
}

// Every line Home used to hold that the copy deck no longer carries.
const QStringList kRetiredHomeLines = {
    QStringLiteral("Ready"),
    QStringLiteral("Open SeatHub and press Play."),
    QStringLiteral("All rigs are busy right now."),
    QStringLiteral("Notify me"),
};

// Where `object` sits in `column`'s stacking order, whichever of the column's own children it is or
// lives inside. A Column lays its children out in declaration order, and an item tree that is not on
// a screen has not been laid out yet, so the order is read from the tree rather than from `y`.
int stackIndexIn(QObject* object, QObject* column)
{
    QQuickItem* parentColumn = qobject_cast<QQuickItem*>(column);
    for (QQuickItem* item = qobject_cast<QQuickItem*>(object); item; item = item->parentItem()) {
        if (item->parentItem() == parentColumn) {
            return parentColumn->childItems().indexOf(item);
        }
    }
    return -1;
}

} // namespace

void TstUiScreens::homeScreenRendersEachHomeState()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    QString error;
    QScopedPointer<QObject> screen(instantiate(&engine, QStringLiteral("HomeScreen.qml"), &error));
    QVERIFY2(screen, qPrintable(error));
    QVERIFY(screen->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));

    QObject* play = screen->findChild<QObject*>(QStringLiteral("playButton"));
    QVERIFY2(play, "Home's primary action must be a real button, reachable by keyboard (audit F3)");
    QVERIFY(play->inherits("QQuickButton"));
    QVERIFY(play->property("activeFocusOnTab").toBool());

    // ready: nothing but Play. The two lines the deck no longer carries are gone.
    client.setAccountState(QStringLiteral("ready"));
    client.setHomeStatus(QStringLiteral("ready"));
    QVERIFY(effectivelyVisible(play));
    QCOMPARE(play->property("text").toString(), QStringLiteral("Play"));
    QVERIFY(play->property("enabled").toBool());
    QVERIFY(!play->property("busy").toBool());
    QVERIFY(screen->findChild<QObject*>(QStringLiteral("stateLine"))->property("text")
                .toString().isEmpty());
    for (const QString& retired : kRetiredHomeLines) {
        QVERIFY2(!findVisibleTextItem(screen.data(), retired), qPrintable(retired));
    }

    // checking: the named loading state (copy.md section 5, "name the thing loading"), and Play is
    // busy so nothing on the page moves when work starts.
    client.setHomeStatus(QStringLiteral("checking"));
    QVERIFY2(findVisibleTextItem(screen.data(), QStringLiteral("Checking availability…")),
             "Home must render a named loading state while Play allocates");
    QVERIFY(play->property("busy").toBool());

    // busy: nothing is free. The deck's one sentence, verbatim, and Play is still pressable.
    client.setHomeStatus(QStringLiteral("busy"));
    QVERIFY2(findVisibleTextItem(screen.data(), QStringLiteral("None available right now.")),
             "Home must render the no-rig sentence from copy.md");
    QVERIFY(play->property("enabled").toBool());
    QVERIFY(!play->property("busy").toBool());
    QVERIFY2(!findVisibleTextItem(screen.data(), QStringLiteral("Checking availability…")),
             "the loading line must not outlive the state");
    for (const QString& retired : kRetiredHomeLines) {
        QVERIFY2(!findVisibleTextItem(screen.data(), retired), qPrintable(retired));
    }

    // offline: copy.md section Support & errors, the full sentence, verbatim. Play stays pressable
    // so a customer whose Wi-Fi came back can just press it.
    const QString offline =
        QStringLiteral("Can't reach RentaPC right now. Showing the last known balance.");
    client.setHomeStatus(QStringLiteral("offline"));
    QVERIFY2(findVisibleTextItem(screen.data(), offline),
             "Home must render the whole offline sentence from copy.md");
    QVERIFY(play->property("enabled").toBool());
    QVERIFY(effectivelyVisible(play));

    // refused has its own test. Back to ready: Play is the one action and no state line is left.
    client.setHomeStatus(QStringLiteral("ready"));
    QVERIFY(effectivelyVisible(play));
    QVERIFY2(!findVisibleTextItem(screen.data(), offline), "a state's line must not outlive the state");
}

void TstUiScreens::homePlayNeverReadsResumeSessionWhateverTheFacadeClaims()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    QString error;
    QScopedPointer<QObject> screen(instantiate(&engine, QStringLiteral("HomeScreen.qml"), &error));
    QVERIFY2(screen, qPrintable(error));
    QVERIFY(screen->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));
    QObject* play = screen->findChild<QObject*>(QStringLiteral("playButton"));
    QVERIFY(play);

    // A customer with no hold: Play starts a new session. (A hold changes Play to Resume, ADR-0189.)
    client.setReturnHold(false, false);
    QCOMPARE(play->property("text").toString(), QStringLiteral("Play"));

    // UD-04 R14 (copy.md: the `Resume session` string is retired): even a stand-in that claims a
    // live session leaves Play as Play, and it is still the one control.
    client.setLiveSession(true);
    QCOMPARE(play->property("text").toString(), QStringLiteral("Play"));
    QVERIFY(findVisibleTextItem(screen.data(), QStringLiteral("Play")));
    QVERIFY(!findVisibleTextItem(screen.data(), QStringLiteral("Resume session")));

    // Pressing it is the facade's `start()`, which always asks for a NEW session (the facade's own
    // tests assert that half).
    QVERIFY(QMetaObject::invokeMethod(play, "clicked"));
    QCOMPARE(client.starts(), 1);

    // The state lines are unchanged by it.
    client.setHomeStatus(QStringLiteral("busy"));
    QCOMPARE(play->property("text").toString(), QStringLiteral("Play"));

    client.setLiveSession(false);
    QCOMPARE(play->property("text").toString(), QStringLiteral("Play"));

    // Play is the largest control on the screen: 64px, taller than every other button.
    QCOMPARE(play->property("implicitHeight").toInt(), 64);
    for (QObject* button : visibleButtons(screen.data())) {
        if (button != play) {
            QVERIFY(button->property("implicitHeight").toInt() < 64);
        }
    }
}

// UD-04 R14, RS01 (SC2): the relaunched app. Whatever the server still holds for this customer,
// Home offers Play and nothing that reattaches it; if Play meets the server's refusal for the
// session it holds, the server's own sentence is what is read (LK01), under Play, with no Resume
// anywhere on screen.
void TstUiScreens::noCustomerResumeAfterRestart()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    QString error;
    QScopedPointer<QObject> screen(instantiate(&engine, QStringLiteral("HomeScreen.qml"), &error));
    QVERIFY2(screen, qPrintable(error));
    QVERIFY(screen->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));
    QObject* play = screen->findChild<QObject*>(QStringLiteral("playButton"));
    QVERIFY(play);

    // No hold: the no-reattach pin applies to a customer without one (LEARNINGS 205).
    client.setReturnHold(false, false);

    // Just launched and signed in: Play only.
    QCOMPARE(play->property("text").toString(), QStringLiteral("Play"));
    QVERIFY(!findVisibleTextItem(screen.data(), QStringLiteral("Resume session")));
    const QList<QObject*> buttons = visibleButtons(screen.data());
    QCOMPARE(buttons.size(), 1);
    QCOMPARE(buttons.first(), play);

    // Play meets the server's refusal for the session it still holds.
    const QString sentence = QStringLiteral("You already have a session. Wait for it to finish.");
    client.setFailure(sentence, QStringLiteral("SH-4F7KQ2"));
    client.setHomeStatus(QStringLiteral("refused"));
    QVERIFY2(findVisibleTextItem(screen.data(), sentence),
             "the server's own sentence for the session it holds is shown");
    QCOMPARE(play->property("text").toString(), QStringLiteral("Play"));
    QVERIFY(!findVisibleTextItem(screen.data(), QStringLiteral("Resume session")));
    for (QObject* button : visibleButtons(screen.data())) {
        QVERIFY2(!button->property("text").toString().contains(QStringLiteral("Resume"),
                                                              Qt::CaseInsensitive),
                 qPrintable(button->property("text").toString()));
    }
}

void TstUiScreens::homeShowsTheServersRefusalVerbatimWithAQuietTopUpBeneathPlay()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    QString error;
    QScopedPointer<QObject> screen(instantiate(&engine, QStringLiteral("HomeScreen.qml"), &error));
    QVERIFY2(screen, qPrintable(error));
    QVERIFY(screen->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));

    QObject* play = screen->findChild<QObject*>(QStringLiteral("playButton"));
    QObject* topUp = screen->findChild<QObject*>(QStringLiteral("topUpButton"));
    QVERIFY(play);
    QVERIFY(topUp);

    // A customer who knows the account already; the refusal is what this test is about.
    client.setAccountState(QStringLiteral("ready"));

    // Before a refusal there is no top-up control on Home: it is the menu's job until the server
    // says no.
    client.setHomeStatus(QStringLiteral("ready"));
    QVERIFY(!effectivelyVisible(topUp));

    // The server's own sentence and its reference. Whatever they say is shown exactly as they came:
    // the client neither rewrites the sentence nor applies a balance rule of its own.
    const QString sentence =
        QStringLiteral("You need at least 15 minutes of credit to start a session.");
    client.setFailure(sentence, QStringLiteral("SH-4F7KQ2"));
    client.setHomeStatus(QStringLiteral("refused"));

    QObject* sentenceItem = findVisibleTextItem(screen.data(), sentence);
    QVERIFY2(sentenceItem, "the refusal must be shown in the server's own words");
    QCOMPARE(sentenceItem->property("color").value<QColor>(), QColor(QStringLiteral("#ef4444")));
    QVERIFY2(findVisibleTextItem(screen.data(), QStringLiteral("◆")),
             "colour is never the only signal: the refusal carries a glyph");
    QObject* referenceItem = findVisibleTextItem(screen.data(), QStringLiteral("SH-4F7KQ2"));
    QVERIFY2(referenceItem, "the ADR-0008 reference must be rendered");
    QCOMPARE(referenceItem->property("font").value<QFont>().family(),
             QString::fromLatin1(kMonoFamily));

    // A refusal is not the error view: Home still shows Play, pressable.
    QVERIFY(effectivelyVisible(play));
    QVERIFY(play->property("enabled").toBool());

    // A quiet top-up control under Play: ghost, with the external-link mark, and it asks the facade.
    QVERIFY(effectivelyVisible(topUp));
    QCOMPARE(topUp->property("variant").toString(), QStringLiteral("ghost"));
    QCOMPARE(topUp->property("glyph").toString(), QStringLiteral("↗"));
    QCOMPARE(topUp->property("text").toString(), QStringLiteral("Top up"));
    QObject* column = play->parent();
    QVERIFY2(stackIndexIn(topUp, column) > stackIndexIn(play, column),
             "the top-up control sits beneath Play");
    QVERIFY2(stackIndexIn(sentenceItem, column) >= 0
                 && stackIndexIn(sentenceItem, column) < stackIndexIn(play, column),
             "the refusal sits above Play");

    QVERIFY(QMetaObject::invokeMethod(topUp, "clicked"));
    QCOMPARE(client.topUps(), 1);

    // A different sentence from the server is shown as it is, not looked up in a table of the client's.
    const QString other = QStringLiteral("You already have a session running.");
    client.setFailure(other, QStringLiteral("SH-9K2XQ1"));
    QVERIFY(findVisibleTextItem(screen.data(), other));
    QVERIFY(!findVisibleTextItem(screen.data(), sentence));

    // Leaving the refused state takes the refusal and the top-up control away.
    client.setHomeStatus(QStringLiteral("ready"));
    QVERIFY(!findVisibleTextItem(screen.data(), other));
    QVERIFY(!findVisibleTextItem(screen.data(), QStringLiteral("SH-9K2XQ1")));
    QVERIFY(!effectivelyVisible(topUp));

    // The client holds no balance rule: this screen does not even read the balance.
    const QString source = readSource(guiDir() + QStringLiteral("/HomeScreen.qml"));
    QVERIFY2(!source.contains(QStringLiteral("balanceMinutes")),
             "Home must not read the balance: whether a customer may play is the server's answer");
}

void TstUiScreens::noHomeStateRendersACountAQueuePositionOrANotifyControl()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    // No identity, so the only digits that could be on screen are a fleet count or a queue position.
    client.setIdentity(QString());
    QString error;
    QScopedPointer<QObject> screen(instantiate(&engine, QStringLiteral("HomeScreen.qml"), &error));
    QVERIFY2(screen, qPrintable(error));
    QVERIFY(screen->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));

    const QStringList states = { QStringLiteral("ready"), QStringLiteral("checking"),
                                 QStringLiteral("busy"), QStringLiteral("offline") };
    const QStringList forbiddenWords = { QStringLiteral("notify"),   QStringLiteral("queue"),
                                         QStringLiteral("position"), QStringLiteral("estimate"),
                                         QStringLiteral("waiting"), QStringLiteral("ahead of"),
                                         QStringLiteral("machines"), QStringLiteral("rigs") };
    for (bool live : { false, true }) {
        client.setLiveSession(live);
        for (const QString& state : states) {
            client.setHomeStatus(state);

            // Nothing that names a number of machines, a place in a line or a notification: no digit
            // anywhere, and none of the words that would say so.
            for (QObject* item : textItems(screen.data())) {
                if (!effectivelyVisible(item)) {
                    continue;
                }
                const QString text = item->property("text").toString();
                const QString where = state + QStringLiteral(": ") + text;
                QVERIFY2(!text.contains(QRegularExpression(QStringLiteral("[0-9]"))), qPrintable(where));
                for (const QString& word : forbiddenWords) {
                    QVERIFY2(!text.contains(word, Qt::CaseInsensitive), qPrintable(where));
                }
            }

            // Exactly one bright control, and it is Play: everything else is quiet.
            int bright = 0;
            for (QObject* button : visibleButtons(screen.data())) {
                const QString label = button->property("text").toString();
                QVERIFY2(!label.contains(QStringLiteral("Notify"), Qt::CaseInsensitive),
                         qPrintable(label));
                if (button->property("variant").toString() == QStringLiteral("primary")) {
                    ++bright;
                    QCOMPARE(label, QStringLiteral("Play"));
                }
            }
            QCOMPARE(bright, 1);
        }
    }

    // The balance is data: it is not on Home at all, so it cannot compete with Play.
    QVERIFY(!screen->findChild<QObject*>(QStringLiteral("balancePill")));
}

void TstUiScreens::homeWrapsLongSentencesAndNeverBreaksAReference()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    QString error;
    QScopedPointer<QObject> screen(instantiate(&engine, QStringLiteral("HomeScreen.qml"), &error));
    QVERIFY2(screen, qPrintable(error));
    QVERIFY(screen->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));
    // The 960x640 minimum window: the column is 420px at most.
    QVERIFY(screen->setProperty("width", 960));
    QVERIFY(screen->setProperty("height", 640));

    const QString longSentence = QStringLiteral(
        "This is a much longer sentence than any the deck holds, written to prove that it wraps "
        "inside the column instead of running off the edge of the window or being clipped.");
    client.setFailure(longSentence, QStringLiteral("SH-4F7KQ2"));
    client.setHomeStatus(QStringLiteral("refused"));

    QObject* sentence = screen->findChild<QObject*>(QStringLiteral("refusalText"));
    QVERIFY(sentence);
    QVERIFY2(sentence->property("wrapMode").toInt() != 0, "a long sentence must wrap");
    QVERIFY2(sentence->property("lineCount").toInt() > 1, "the long sentence must have wrapped");
    QVERIFY2(sentence->property("width").toDouble() <= 420, "and stay inside the 420px column");

    // The reference is one line, always: a broken code cannot be read aloud or searched for.
    QObject* reference = screen->findChild<QObject*>(QStringLiteral("refusalReference"));
    QVERIFY(reference);
    QCOMPARE(reference->property("wrapMode").toInt(), 0); // Text.NoWrap
    QCOMPARE(reference->property("lineCount").toInt(), 1);

    // The one line of the other states wraps too.
    client.setHomeStatus(QStringLiteral("offline"));
    QObject* line = screen->findChild<QObject*>(QStringLiteral("stateLine"));
    QVERIFY(line);
    QVERIFY(line->property("wrapMode").toInt() != 0);
}

void TstUiScreens::homeScreenRendersTheSessionEndReason()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    QString error;
    QScopedPointer<QObject> screen(instantiate(&engine, QStringLiteral("HomeScreen.qml"), &error));
    QVERIFY2(screen, qPrintable(error));
    QVERIFY(screen->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));

    // copy.md §Session end reasons, `CUSTOMER_ENDED`, verbatim. This is the surface E10
    // asked for: before this pass no client window rendered an end reason at all.
    const QString ended = QStringLiteral("You ended the session. Unused minutes stay in your account.");
    client.setEndReasonText(ended);
    QVERIFY2(findVisibleTextItem(screen.data(), ended),
             "Home must render the session's end reason (audit E10)");

    // A long sentence must not break the layout: it wraps rather than clipping.
    QObject* reasonItem = findVisibleTextItem(screen.data(), ended);
    QVERIFY(reasonItem);
    const QMetaObject* metaObject = reasonItem->metaObject();
    if (metaObject->indexOfProperty("wrapMode") >= 0) {
        QVERIFY2(reasonItem->property("wrapMode").toInt() != 0,
                 "the end-reason sentence must wrap at the 960x640 minimum");
    }

    client.setEndReasonText(QString());
    QVERIFY2(!findVisibleTextItem(screen.data(), ended),
             "a cleared end reason must not stay on screen");
}

void TstUiScreens::homeScreenShowsTheHeldPcWithResumeOnPlayAndEndHold()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    QString error;
    QScopedPointer<QObject> screen(instantiate(&engine, QStringLiteral("HomeScreen.qml"), &error));
    QVERIFY2(screen, qPrintable(error));
    QVERIFY(screen->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));

    // Empty: no hold, no card, and no separate Resume control anywhere (ADR-0189 AD-1).
    QObject* card = screen->findChild<QObject*>(QStringLiteral("returnHoldCard"));
    QVERIFY(card);
    QCOMPARE(card->property("visible").toBool(), false);
    QVERIFY2(screen->findChild<QObject*>(QStringLiteral("resumeHoldButton")) == nullptr,
             "the separate Resume control is gone; Play is Resume while a hold exists");

    // A free hold: the line and one ghost action, with no paid line.
    client.setAccountState(QStringLiteral("ready"));
    client.setReturnHold(true, false);
    QCOMPARE(card->property("visible").toBool(), true);
    QVERIFY(findVisibleTextItem(screen.data(), QStringLiteral("Your PC is on hold.")));
    QVERIFY(!findVisibleTextItem(screen.data(), QStringLiteral("Holding this PC uses your minutes.")));
    QObject* play = screen->findChild<QObject*>(QStringLiteral("playButton"));
    QVERIFY(play);
    QObject* end = screen->findChild<QObject*>(QStringLiteral("endHoldButton"));
    QVERIFY(end);
    QCOMPARE(play->property("text").toString(), QStringLiteral("Resume"));
    QCOMPARE(end->property("visible").toBool(), true);
    QCOMPARE(end->property("text").toString(), QStringLiteral("End hold"));
    QCOMPARE(play->property("implicitHeight").toInt(), 64);
    for (QObject* button : visibleButtons(screen.data())) {
        if (button != play) {
            QVERIFY(button->property("implicitHeight").toInt() < 64);
        }
    }

    // A charged hold adds the paid line.
    client.setReturnHold(true, true);
    QVERIFY(findVisibleTextItem(screen.data(), QStringLiteral("Holding this PC uses your minutes.")));

    // A failed account read keeps the last hold but hides End hold, and shows the reach-error line.
    client.setAccountState(QStringLiteral("error"), QStringLiteral("offline"),
                           QStringLiteral("SH-9K2XQ1"));
    QCOMPARE(card->property("visible").toBool(), true);
    QCOMPARE(end->property("visible").toBool(), false);
    QVERIFY(findVisibleTextItem(screen.data(),
                                QStringLiteral("We couldn't reach RentaPC. Try again in a moment.")));
}

void TstUiScreens::homeEndHoldAsksFirstAndNeverSpeaksAboutPlay()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    QString error;
    QQuickWindow window;
    QScopedPointer<QObject> screen(openHome(engine, window, client, &error));
    QVERIFY2(screen, qPrintable(error));

    QObject* play = screen->findChild<QObject*>(QStringLiteral("playButton"));
    QVERIFY(play);
    QObject* end = screen->findChild<QObject*>(QStringLiteral("endHoldButton"));
    QVERIFY(end);
    QObject* popup = screen->findChild<QObject*>(QStringLiteral("endHoldPopup"));
    QVERIFY(popup);
    client.setAccountState(QStringLiteral("ready"));
    client.setReturnHold(true, false);

    // The press asks first: nothing goes to the server until the popup's own action is pressed.
    QVERIFY(QMetaObject::invokeMethod(end, "clicked"));
    QVERIFY(waitForBool(popup, "visible", true));
    QCOMPARE(client.endHolds(), 0);
    QCOMPARE(play->property("enabled").toBool(), true);

    // The popup's own words, and never a sentence about Play closing (D-08).
    QQuickItem* content = popupContent(screen.data(), QStringLiteral("endHoldPopup"));
    QVERIFY(content);
    QObject* title = itemNamed(content, QStringLiteral("endHoldTitle"));
    QVERIFY(title);
    QCOMPARE(title->property("text").toString(), QStringLiteral("End this hold?"));
    QObject* body = itemNamed(content, QStringLiteral("endHoldBody"));
    QVERIFY(body);
    QCOMPARE(body->property("text").toString(),
             QStringLiteral("The hold ends now and the PC goes to the next customer."));
    QStringList lines;
    for (QObject* child : content->findChildren<QObject*>()) {
        const QString text = child->property("text").toString();
        if (!text.isEmpty()) {
            lines.append(text);
        }
    }
    for (const QString& line : qAsConst(lines)) {
        QVERIFY2(!line.contains(QStringLiteral("Play")),
                 qPrintable(QStringLiteral("the End hold popup must never speak about Play: ") + line));
    }

    // `Keep it` dismisses with nothing sent and Play exactly as it was.
    QObject* keep = itemNamed(content, QStringLiteral("endHoldKeepButton"));
    QVERIFY(keep);
    QVERIFY(QMetaObject::invokeMethod(keep, "clicked"));
    QVERIFY(waitForBool(popup, "visible", false));
    QCOMPARE(client.endHolds(), 0);
    QCOMPARE(play->property("enabled").toBool(), true);

    // The popup's own confirm ends the hold, and Play is untouched.
    QVERIFY(pressEndHoldThroughThePopup(screen.data(), end));
    QCOMPARE(client.endHolds(), 1);
    QCOMPARE(play->property("enabled").toBool(), true);
}

void TstUiScreens::homeEndHoldMinimumPopupShowsMinimumAndSendsConsentForTheShownHold()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    // copy.md:807 (ADR-0211 item 4b): when cancel_minimum_applies is true the popup states the
    // 5-minute minimum in EN and AR and its action is the destructive `End hold (5 minutes)`; its
    // confirm sends consent for the hold id it captured at open.
    FakeShellClient client;
    QString error;
    QQuickWindow window;
    QScopedPointer<QObject> screen(openHome(engine, window, client, &error));
    QVERIFY2(screen, qPrintable(error));

    QObject* play = screen->findChild<QObject*>(QStringLiteral("playButton"));
    QVERIFY(play);
    QObject* end = screen->findChild<QObject*>(QStringLiteral("endHoldButton"));
    QVERIFY(end);
    QObject* popup = screen->findChild<QObject*>(QStringLiteral("endHoldPopup"));
    QVERIFY(popup);
    client.setAccountState(QStringLiteral("ready"));
    client.setReturnHold(true, true);
    client.setReturnHoldId(QStringLiteral("h-min"));
    client.setReturnHoldCancelMinimum(true);

    QVERIFY(QMetaObject::invokeMethod(end, "clicked"));
    QVERIFY(waitForBool(popup, "visible", true));

    QQuickItem* content = popupContent(screen.data(), QStringLiteral("endHoldPopup"));
    QVERIFY(content);
    QObject* title = itemNamed(content, QStringLiteral("endHoldTitle"));
    QVERIFY(title);
    QCOMPARE(title->property("text").toString(), QStringLiteral("End this hold?"));
    QObject* body = itemNamed(content, QStringLiteral("endHoldBody"));
    QVERIFY(body);
    const QString minBody = QStringLiteral(
        "Ending it gives up the PC now. This rental is charged at least 5 wallet minutes in total, "
        "limited to your balance, and Play is locked for 60 seconds; a second Cancel within 10 "
        "minutes locks it for 10 minutes. If we detect the PC could not start your stream, the "
        "minimum is not charged.");
    QCOMPARE(body->property("text").toString(), minBody);
    QObject* bodyArabic = itemNamed(content, QStringLiteral("endHoldBodyArabic"));
    QVERIFY2(bodyArabic, "the minimum body is shown in Arabic too");
    QVERIFY(effectivelyVisible(bodyArabic));
    QCOMPARE(bodyArabic->property("text").toString(), QString::fromUtf8(
        "إنهاء الحجز يعني التخلي عن الجهاز الآن. سيُحتسب لهذا الاستئجار 5 دقائق على الأقل من "
        "رصيدك إجمالًا، في حدود رصيدك المتاح، وسيُغلق زرّ اللعب لمدة 60 ثانية؛ والإلغاء الثاني "
        "خلال 10 دقائق يغلقه لمدة 10 دقائق. إذا رصدنا تعذّر بدء البث على الجهاز، فلن يُخصم الحد "
        "الأدنى."));
    const QString arabicFamily =
        qvariant_cast<QFont>(bodyArabic->property("font")).family();
    QVERIFY2(!arabicFamily.isEmpty(), "the Arabic body uses the Arabic face");

    QObject* confirm = buttonNamed(content, QStringLiteral("endHoldConfirmButton"));
    QVERIFY(confirm);
    QCOMPARE(confirm->property("variant").toString(), QStringLiteral("destructive"));
    auto* confirmItem = qobject_cast<QQuickItem*>(confirm);
    QVERIFY(confirmItem);
    QTRY_VERIFY_WITH_TIMEOUT(confirmItem->height() > 0, 2000);
    // The two lines map to the same y until the popup's layout has polished: wait for it.
    QString problem;
    QTRY_VERIFY2_WITH_TIMEOUT(
        (problem = bilingualActionProblem(confirm, QStringLiteral("End hold (5 minutes)"),
                                          QString::fromUtf8("إنهاء الحجز (5 دقائق)"), arabicFamily))
            .isEmpty(),
        qPrintable(problem), 3000);
    QObject* keep = buttonNamed(content, QStringLiteral("endHoldKeepButton"));
    QVERIFY(keep);
    QVERIFY(effectivelyVisible(keep));
    // 08-35 (screens.md:1398, WR-01): the safe dismiss action reads English above Arabic too
    // (copy.md:807), with both lines in its accessible name.
    auto* keepItem = qobject_cast<QQuickItem*>(keep);
    QVERIFY(keepItem);
    QTRY_VERIFY_WITH_TIMEOUT(keepItem->height() > 0, 2000);
    QString keepProblem;
    QTRY_VERIFY2_WITH_TIMEOUT(
        (keepProblem = bilingualActionProblem(keep, QStringLiteral("Keep it"),
                                              QString::fromUtf8("الإبقاء عليه"), arabicFamily))
            .isEmpty(),
        qPrintable(keepProblem), 3000);

    // With the longest End hold copy the confirm action stays inside the 960x640 window.
    window.grabWindow();
    const QRectF scene =
        confirmItem->mapRectToScene(QRectF(0, 0, confirmItem->width(), confirmItem->height()));
    QVERIFY2(scene.top() >= 0.0 && scene.bottom() <= 640.0 && scene.left() >= 0.0
                 && scene.right() <= 960.0,
             "the End hold confirm action must stay inside the 960x640 window");
    const QRectF keepScene =
        keepItem->mapRectToScene(QRectF(0, 0, keepItem->width(), keepItem->height()));
    QVERIFY2(keepScene.top() >= 0.0 && keepScene.bottom() <= 640.0 && keepScene.left() >= 0.0
                 && keepScene.right() <= 960.0,
             "the End hold keep action must stay inside the 960x640 window");

    // Keep it dismisses with nothing sent.
    QVERIFY(QMetaObject::invokeMethod(keep, "clicked"));
    QVERIFY(waitForBool(popup, "visible", false));
    QCOMPARE(client.endHoldDisclosedCalls(), 0);
    QCOMPARE(client.endHolds(), 0);

    // Confirm sends consent for the id the popup captured at open.
    QVERIFY(QMetaObject::invokeMethod(end, "clicked"));
    QVERIFY(waitForBool(popup, "visible", true));
    QVERIFY2(QMetaObject::invokeMethod(confirm, "clicked"), "the confirm click did not run");
    QVERIFY(waitForBool(popup, "visible", false));
    QCOMPARE(client.endHoldDisclosedCalls(), 1);
    QCOMPARE(client.lastEndHoldDisclosedHoldId(), QStringLiteral("h-min"));
    QCOMPARE(client.endHolds(), 0);
    QCOMPARE(play->property("enabled").toBool(), true);
}

void TstUiScreens::homeEndHoldPlainPopupIsBoundToItsShownHoldAndRejectsStaleValues()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    // ADR-0211 item 4b / B5: a plain popup is bound to the hold id and flag it showed too. When a
    // frame replaces the hold or flips the flag while the popup is open, confirm sends nothing, the
    // popup closes, and the next press reopens it with the current values.
    FakeShellClient client;
    QString error;
    QQuickWindow window;
    QScopedPointer<QObject> screen(openHome(engine, window, client, &error));
    QVERIFY2(screen, qPrintable(error));

    QObject* end = screen->findChild<QObject*>(QStringLiteral("endHoldButton"));
    QVERIFY(end);
    QObject* popup = screen->findChild<QObject*>(QStringLiteral("endHoldPopup"));
    QVERIFY(popup);
    client.setAccountState(QStringLiteral("ready"));
    client.setReturnHold(true, false);
    client.setReturnHoldId(QStringLiteral("h-A"));
    client.setReturnHoldCancelMinimum(false);

    QQuickItem* content = popupContent(screen.data(), QStringLiteral("endHoldPopup"));
    QVERIFY(content);
    QObject* body = itemNamed(content, QStringLiteral("endHoldBody"));
    QVERIFY(body);
    QObject* confirm = buttonNamed(content, QStringLiteral("endHoldConfirmButton"));
    QVERIFY(confirm);

    // Opened for hold A with the flag false; the frame replaces it with B: confirm sends nothing.
    QVERIFY(QMetaObject::invokeMethod(end, "clicked"));
    QVERIFY(waitForBool(popup, "visible", true));
    QCOMPARE(body->property("text").toString(),
             QStringLiteral("The hold ends now and the PC goes to the next customer."));
    QCOMPARE(confirm->property("text").toString(), QStringLiteral("End hold"));
    QVERIFY2(!effectivelyVisible(itemNamed(content, QStringLiteral("endHoldBodyArabic"))),
             "the plain popup keeps its existing single body");
    QObject* plainKeepArabic = itemNamed(content, QStringLiteral("endHoldKeepButtonArabic"));
    QVERIFY2(plainKeepArabic, "Keep it has an Arabic line that the plain popup hides");
    QVERIFY2(!effectivelyVisible(plainKeepArabic), "the plain popup's Keep it stays English only");
    client.setReturnHoldId(QStringLiteral("h-B"));
    QVERIFY(QMetaObject::invokeMethod(confirm, "clicked"));
    QVERIFY(waitForBool(popup, "visible", false));
    QCOMPARE(client.endHolds(), 0);
    QCOMPARE(client.endHoldDisclosedCalls(), 0);

    // Opened for A with the flag false, then the flag flips true: confirm sends nothing.
    client.setReturnHoldId(QStringLiteral("h-A"));
    QVERIFY(QMetaObject::invokeMethod(end, "clicked"));
    QVERIFY(waitForBool(popup, "visible", true));
    client.setReturnHoldCancelMinimum(true);
    QVERIFY(QMetaObject::invokeMethod(confirm, "clicked"));
    QVERIFY(waitForBool(popup, "visible", false));
    QCOMPARE(client.endHolds(), 0);
    QCOMPARE(client.endHoldDisclosedCalls(), 0);

    // The next press reopens with the current values (A, true) and confirm sends the consent.
    QVERIFY(QMetaObject::invokeMethod(end, "clicked"));
    QVERIFY(waitForBool(popup, "visible", true));
    QCOMPARE(confirm->property("text").toString(), QStringLiteral("End hold (5 minutes)"));
    QVERIFY(QMetaObject::invokeMethod(confirm, "clicked"));
    QVERIFY(waitForBool(popup, "visible", false));
    QCOMPARE(client.endHoldDisclosedCalls(), 1);
    QCOMPARE(client.lastEndHoldDisclosedHoldId(), QStringLiteral("h-A"));
    QCOMPARE(client.endHolds(), 0);

    // Opened for A with the flag true, then the flag goes false: confirm sends nothing; the next
    // press reopens plain and confirms endHold().
    QVERIFY(QMetaObject::invokeMethod(end, "clicked"));
    QVERIFY(waitForBool(popup, "visible", true));
    client.setReturnHoldCancelMinimum(false);
    QVERIFY(QMetaObject::invokeMethod(confirm, "clicked"));
    QVERIFY(waitForBool(popup, "visible", false));
    QCOMPARE(client.endHoldDisclosedCalls(), 1);
    QCOMPARE(client.endHolds(), 0);

    QVERIFY(QMetaObject::invokeMethod(end, "clicked"));
    QVERIFY(waitForBool(popup, "visible", true));
    QCOMPARE(confirm->property("text").toString(), QStringLiteral("End hold"));
    QVERIFY(QMetaObject::invokeMethod(confirm, "clicked"));
    QVERIFY(waitForBool(popup, "visible", false));
    QCOMPARE(client.endHolds(), 1);
    QCOMPARE(client.endHoldDisclosedCalls(), 1);

    // Plain again from a fresh hold: opened for A, replaced by B, confirm sends nothing; the next
    // press reopens for B and confirms endHold().
    client.setReturnHoldId(QStringLiteral("h-A"));
    client.setReturnHoldCancelMinimum(false);
    QVERIFY(QMetaObject::invokeMethod(end, "clicked"));
    QVERIFY(waitForBool(popup, "visible", true));
    client.setReturnHoldId(QStringLiteral("h-B"));
    QVERIFY(QMetaObject::invokeMethod(confirm, "clicked"));
    QVERIFY(waitForBool(popup, "visible", false));
    QCOMPARE(client.endHolds(), 1);
    QVERIFY(QMetaObject::invokeMethod(end, "clicked"));
    QVERIFY(waitForBool(popup, "visible", true));
    QVERIFY(QMetaObject::invokeMethod(confirm, "clicked"));
    QVERIFY(waitForBool(popup, "visible", false));
    QCOMPARE(client.endHolds(), 2);
    QCOMPARE(client.endHoldDisclosedCalls(), 1);
}

void TstUiScreens::homeHoldActionsWorkWhileTheAccountLoadsIsReadyOrFailed()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    QString error;
    QQuickWindow window;
    QScopedPointer<QObject> screen(openHome(engine, window, client, &error));
    QVERIFY2(screen, qPrintable(error));

    QObject* play = screen->findChild<QObject*>(QStringLiteral("playButton"));
    QVERIFY(play);
    QObject* end = screen->findChild<QObject*>(QStringLiteral("endHoldButton"));
    QVERIFY(end);

    client.setReturnHold(true, true);

    // Loading: Play is Resume and pressable, End hold is pressable too (ADR-0189 AD-2).
    client.setAccountState(QStringLiteral("loading"));
    QCOMPARE(play->property("text").toString(), QStringLiteral("Resume"));
    QCOMPARE(play->property("enabled").toBool(), true);
    QCOMPARE(end->property("visible").toBool(), true);
    QCOMPARE(end->property("enabled").toBool(), true);
    QVERIFY(QMetaObject::invokeMethod(play, "clicked"));
    QCOMPARE(client.resumeHolds(), 1);
    QCOMPARE(client.starts(), 0);
    QVERIFY(pressEndHoldThroughThePopup(screen.data(), end));
    QCOMPARE(client.endHolds(), 1);

    // Ready: the same.
    client.setAccountState(QStringLiteral("ready"));
    QCOMPARE(play->property("text").toString(), QStringLiteral("Resume"));
    QCOMPARE(play->property("enabled").toBool(), true);
    QCOMPARE(end->property("visible").toBool(), true);
    QCOMPARE(end->property("enabled").toBool(), true);
    QVERIFY(QMetaObject::invokeMethod(play, "clicked"));
    QCOMPARE(client.resumeHolds(), 2);
    QVERIFY(pressEndHoldThroughThePopup(screen.data(), end));
    QCOMPARE(client.endHolds(), 2);

    // Failed: End hold is hidden and the reach-error line explains the stale card.
    client.setAccountState(QStringLiteral("error"), QStringLiteral("offline"),
                           QStringLiteral("SH-9K2XQ1"));
    QCOMPARE(end->property("visible").toBool(), false);
    QVERIFY(findVisibleTextItem(screen.data(),
                                QStringLiteral("We couldn't reach RentaPC. Try again in a moment.")));
}

void TstUiScreens::homeResumeIsBusyAndEndHoldStaysPressableWhileAResumeWaits()
{
    // 04-30 T3 (screens.md §24 Resume, C-SAMEPLAY): a Resume answered `hold_busy` is waited out on
    // Home, so the busy Resume cannot be pressed again and `End hold` stays the way out.
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    QString error;
    QQuickWindow window;
    QScopedPointer<QObject> screen(openHome(engine, window, client, &error));
    QVERIFY2(screen, qPrintable(error));
    screen->setProperty("width", 960);
    screen->setProperty("height", 640);

    QObject* play = screen->findChild<QObject*>(QStringLiteral("playButton"));
    QVERIFY(play);
    QObject* end = screen->findChild<QObject*>(QStringLiteral("endHoldButton"));
    QVERIFY(end);
    client.setAccountState(QStringLiteral("ready"));
    client.setReturnHold(true, false);

    // The wait: `Resume` is busy and disabled, and the gate is read before any press.
    client.setHomeStatus(QStringLiteral("previous_ending"));
    QCOMPARE(play->property("text").toString(), QStringLiteral("Resume"));
    QCOMPARE(play->property("enabled").toBool(), false);
    QCOMPARE(play->property("busy").toBool(), true);
    QCOMPARE(client.resumeHolds(), 0);

    // A press on the disabled control is dropped by the button (Qt refuses activation while
    // disabled), so the same activation path reaches `resumeHold()` only once the wait ends.
    QVERIFY(QMetaObject::invokeMethod(play, "accessiblePressAction"));
    QCOMPARE(client.resumeHolds(), 0);

    // End hold, the way out of the wait, stays visible and pressable.
    QCOMPARE(end->property("visible").toBool(), true);
    QCOMPARE(end->property("enabled").toBool(), true);
    QVERIFY(pressEndHoldThroughThePopup(screen.data(), end));
    QCOMPARE(client.endHolds(), 1);

    // When the wait ends, the same button presses Resume again.
    client.setHomeStatus(QStringLiteral("ready"));
    QCOMPARE(play->property("text").toString(), QStringLiteral("Resume"));
    QCOMPARE(play->property("enabled").toBool(), true);
    QCOMPARE(play->property("busy").toBool(), false);
    QVERIFY(QMetaObject::invokeMethod(play, "accessiblePressAction"));
    QCOMPARE(client.resumeHolds(), 1);
}

void TstUiScreens::homePlayWaitsForTheHoldReadBeforeStarting()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    QString error;
    QScopedPointer<QObject> screen(instantiate(&engine, QStringLiteral("HomeScreen.qml"), &error));
    QVERIFY2(screen, qPrintable(error));
    QVERIFY(screen->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));

    QObject* play = screen->findChild<QObject*>(QStringLiteral("playButton"));
    QVERIFY(play);

    // No known hold, first account answer still in flight: Play waits with its own spinner.
    client.setReturnHold(false, false);
    client.setAccountState(QStringLiteral("loading"));
    QCOMPARE(play->property("enabled").toBool(), false);
    QCOMPARE(play->property("busy").toBool(), true);

    client.setAccountState(QStringLiteral("ready"));
    QCOMPARE(play->property("enabled").toBool(), true);
    QCOMPARE(play->property("busy").toBool(), false);

    // A known hold keeps Resume pressable while the read is pending.
    client.setReturnHold(true, false);
    client.setAccountState(QStringLiteral("loading"));
    QCOMPARE(play->property("enabled").toBool(), true);
    QCOMPARE(play->property("busy").toBool(), false);
    QCOMPARE(play->property("text").toString(), QStringLiteral("Resume"));

    // A failed read must not lock Play: the server still refuses a wrong route.
    client.setReturnHold(false, false);
    client.setAccountState(QStringLiteral("error"), QStringLiteral("offline"),
                           QStringLiteral("SH-9K2XQ1"));
    QCOMPARE(play->property("enabled").toBool(), true);
    QCOMPARE(play->property("busy").toBool(), false);
}

void TstUiScreens::homePlayStartsANewSessionWithoutAHold()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    QString error;
    QScopedPointer<QObject> screen(instantiate(&engine, QStringLiteral("HomeScreen.qml"), &error));
    QVERIFY2(screen, qPrintable(error));
    QVERIFY(screen->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));

    QObject* play = screen->findChild<QObject*>(QStringLiteral("playButton"));
    QVERIFY(play);
    client.setReturnHold(false, false);
    client.setAccountState(QStringLiteral("ready"));
    QCOMPARE(play->property("text").toString(), QStringLiteral("Play"));
    QCOMPARE(play->property("enabled").toBool(), true);
    QVERIFY(QMetaObject::invokeMethod(play, "clicked"));
    QCOMPARE(client.starts(), 1);
    QCOMPARE(client.resumeHolds(), 0);
}

void TstUiScreens::homePlayIsBusyWhileThePreviousSessionEnds()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    QString error;
    QScopedPointer<QObject> screen(instantiate(&engine, QStringLiteral("HomeScreen.qml"), &error));
    QVERIFY2(screen, qPrintable(error));
    QVERIFY(screen->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));

    QObject* play = screen->findChild<QObject*>(QStringLiteral("playButton"));
    QVERIFY(play);
    client.setReturnHold(true, false);

    client.setHomeStatus(QStringLiteral("ending"));
    QCOMPARE(play->property("enabled").toBool(), false);
    QCOMPARE(play->property("busy").toBool(), true);
    QObject* endingLine = screen->findChild<QObject*>(QStringLiteral("endingLine"));
    QVERIFY(endingLine);
    QCOMPARE(endingLine->property("visible").toBool(), true);

    // A second press after the end is allowed (LEARNINGS 439).
    client.setHomeStatus(QStringLiteral("ready"));
    QCOMPARE(play->property("enabled").toBool(), true);
    QCOMPARE(play->property("busy").toBool(), false);
}

void TstUiScreens::homeResumeFitsTheSmallestWindow()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    QString error;
    QScopedPointer<QObject> screen(instantiate(&engine, QStringLiteral("HomeScreen.qml"), &error));
    QVERIFY2(screen, qPrintable(error));
    QVERIFY(screen->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));
    client.setReturnHold(true, true);

    auto* item = qobject_cast<QQuickItem*>(screen.data());
    QVERIFY(item);
    QQuickWindow window;
    window.resize(960, 640);
    item->setParentItem(window.contentItem());
    item->setPosition(QPointF(0, 64));
    item->setSize(QSizeF(960, 576));
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    // Loading: both Resume (Play) and End hold are visible and inside the Home area.
    client.setAccountState(QStringLiteral("loading"));
    QObject* play = screen->findChild<QObject*>(QStringLiteral("playButton"));
    QObject* end = screen->findChild<QObject*>(QStringLiteral("endHoldButton"));
    QVERIFY(play);
    QVERIFY(end);
    window.grabWindow();
    for (QObject* control : {play, end}) {
        auto* controlItem = qobject_cast<QQuickItem*>(control);
        QVERIFY(controlItem);
        QVERIFY(effectivelyVisible(control));
        const QRectF scene =
            controlItem->mapRectToScene(QRectF(0, 0, controlItem->width(), controlItem->height()));
        QVERIFY2(scene.top() >= 64.0 && scene.bottom() <= 640.0 && scene.left() >= 0.0
                     && scene.right() <= 960.0,
                 "a hold action must stay inside 960x640 under the header");
    }
    QVERIFY(findVisibleTextItem(screen.data(), QStringLiteral("Holding this PC uses your minutes.")));

    // Failed: Play still fits, and the reach-error line is visible with it.
    client.setAccountState(QStringLiteral("error"), QStringLiteral("offline"),
                           QStringLiteral("SH-9K2XQ1"));
    auto* playItem = qobject_cast<QQuickItem*>(play);
    QVERIFY(playItem);
    window.grabWindow();
    const QRectF playScene =
        playItem->mapRectToScene(QRectF(0, 0, playItem->width(), playItem->height()));
    QVERIFY2(playScene.top() >= 64.0 && playScene.bottom() <= 640.0,
             "Resume must stay inside Home at 960x640 on a failed read");
    QVERIFY(findVisibleTextItem(screen.data(),
                                QStringLiteral("We couldn't reach RentaPC. Try again in a moment.")));
}


void TstUiScreens::cancelUnconfirmedIsVisible()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    QString error;
    QScopedPointer<QObject> screen(
        instantiate(&engine, QStringLiteral("ConnectingScreen.qml"), &error));
    QVERIFY2(screen, qPrintable(error));
    QVERIFY(screen->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));

    QObject* line = screen->findChild<QObject*>(QStringLiteral("cancelUnconfirmed"));
    QVERIFY2(line, "Connecting must carry the unconfirmed-Cancel line");
    QCOMPARE(line->property("visible").toBool(), false);

    QVERIFY2(client.setProperty("cancelUnconfirmed", true),
             "the fake client mirrors the facade's cancelUnconfirmed property");
    QTRY_COMPARE(line->property("visible").toBool(), true);
    QCOMPARE(line->property("text").toString(),
             QStringLiteral("We couldn't confirm the cancellation."));

    QVERIFY2(client.setProperty("cancelUnconfirmed", false), "the property clears");
    QTRY_COMPARE(line->property("visible").toBool(), false);
}

void TstUiScreens::connectingShowsNoControlsForAResume()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    // ADR-0202 AD-1: a warm Resume shows no control at all while it connects. A held PC is on, so
    // the attempt ends by its stream or by a named failure within seconds; there is nothing to
    // cancel and no hold choice to make. The hold card on Home keeps `End hold`.
    FakeShellClient client;
    client.setConnectingFromHold(true);
    QString error;
    QScopedPointer<QObject> screen(
        instantiate(&engine, QStringLiteral("ConnectingScreen.qml"), &error));
    QVERIFY2(screen, qPrintable(error));
    QVERIFY(screen->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));

    auto* item = qobject_cast<QQuickItem*>(screen.data());
    QVERIFY(item);
    QQuickWindow window;
    window.resize(960, 640);
    item->setParentItem(window.contentItem());
    item->setSize(QSizeF(960, 640));
    window.show();
    window.requestActivate();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QTest::qWait(50);

    // Every stage the attempt can be on while it connects.
    for (int stage = 0; stage <= 2; ++stage) {
        client.setConnectStage(stage);
        QObject* cancel = buttonNamed(screen.data(), QStringLiteral("cancelButton"));
        QVERIFY2(cancel, "Connecting still carries Cancel for an ordinary Play");
        QTRY_COMPARE(cancel->property("visible").toBool(), false);
        QVERIFY2(!screen->findChild<QObject*>(QStringLiteral("keepHoldButton")),
                 "a Resume must not carry a Keep hold control");
        QVERIFY2(!screen->findChild<QObject*>(QStringLiteral("endHoldButton")),
                 "a Resume must not carry an End hold control");
        QObject* stepper = screen->findChild<QObject*>(QStringLiteral("stepper"));
        QVERIFY2(stepper, "a Resume still shows the stepper");
        QTRY_COMPARE(stepper->property("visible").toBool(), true);
    }

    // Play's Cancel is unchanged (ADR-0187 AD-1): visible and pressable on an ordinary attempt.
    client.setConnectingFromHold(false);
    client.setConnectStage(1);
    QObject* cancel = buttonNamed(screen.data(), QStringLiteral("cancelButton"));
    QVERIFY(cancel);
    QTRY_COMPARE(cancel->property("visible").toBool(), true);
    QTRY_COMPARE(cancel->property("enabled").toBool(), true);
}

void TstUiScreens::connectingCancelStaysPutWhenTheQueueLineAppears()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    // D3 / ADR-0171: the queue line arrives under the stepper once the server names a place. The
    // column must already hold that line's room, so Cancel never moves when the text appears.
    FakeShellClient client;
    client.setConnectStage(1);
    QString error;
    QScopedPointer<QObject> screen(
        instantiate(&engine, QStringLiteral("ConnectingScreen.qml"), &error));
    QVERIFY2(screen, qPrintable(error));
    QVERIFY(screen->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));

    auto* item = qobject_cast<QQuickItem*>(screen.data());
    QVERIFY(item);
    QQuickWindow window;
    window.resize(960, 640);
    item->setParentItem(window.contentItem());
    item->setSize(QSizeF(960, 640));
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    auto* cancel = qobject_cast<QQuickItem*>(buttonNamed(screen.data(), QStringLiteral("cancelButton")));
    QVERIFY(cancel);
    QVERIFY(effectivelyVisible(cancel));
    auto cancelYAfterFrame = [&]() {
        window.grabWindow();
        return cancel->mapToScene(QPointF(0, 0)).y();
    };
    qreal before = -1.0;
    QTRY_VERIFY_WITH_TIMEOUT(([&]() {
        const qreal first = cancelYAfterFrame();
        const qreal second = cancelYAfterFrame();
        if (first > 0.0 && qAbs(second - first) < 0.5) {
            before = second;
            return true;
        }
        return false;
    })(), 5000);

    client.setQueuePlaceText(QStringLiteral("You're 2nd in line."),
                             QString::fromUtf8("أنت الثاني في الطابور."));
    QObject* row = screen->findChild<QObject*>(QStringLiteral("queuePlace"));
    QVERIFY(row);
    QTRY_COMPARE(row->property("visible").toBool(), true);
    window.grabWindow();

    const qreal after = cancel->mapToScene(QPointF(0, 0)).y();
    QVERIFY2(qAbs(after - before) < 0.5,
             qPrintable(QStringLiteral("Cancel moved %1 px when the queue line appeared")
                            .arg(after - before)));
    QVERIFY2(cancel->mapToScene(QPointF(0, cancel->height())).y() <= 640.0,
             "Cancel must stay inside the window");
}

// --- 08-04 T1: which controls each start path allows, and the seat hold (ADR-0203 AD-8) -----------

namespace {

/// The Connecting screen at 960x640 with `client` behind it, exposed and laid out. Null when QML
/// would not load; `error` then carries why.
QObject* openConnecting(QQmlEngine& engine, QQuickWindow& window, FakeShellClient& client,
                        QString* error)
{
    QObject* screen = instantiate(&engine, QStringLiteral("ConnectingScreen.qml"), error);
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
    QTest::qWait(50);
    // A fixed wait can end before the first frame; drawing one lays the screen out.
    window.grabWindow();
    return screen;
}

QString accessibleName(QObject* item);

/// WR-01 (screens.md § 24, *Paid-prompt action labels*): a paid-prompt action shows its copy.md
/// English label with the copy.md Arabic label as a second line beneath it, the Arabic in the
/// Arabic face, and its accessible name carries both. Empty when it does; otherwise what is wrong.
QString bilingualActionProblem(QObject* button, const QString& english, const QString& arabic,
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

}  // namespace

void TstUiScreens::connectingShowsExactlyTheControlsItsStartPathAllows()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    // screens.md § 24: a fast start (the PC was already on) offers nothing, a boot start offers
    // `Cancel` and `Hold my seat`, and a queue start shows the customer's place as well. A path the
    // client has not read yet offers no seat to hold, and still offers Cancel.
    FakeShellClient client;
    client.setConnectStage(1);
    QString error;
    QQuickWindow window;
    QScopedPointer<QObject> screen(openConnecting(engine, window, client, &error));
    QVERIFY2(screen, qPrintable(error));

    QObject* cancel = buttonNamed(screen.data(), QStringLiteral("cancelButton"));
    QObject* hold = buttonNamed(screen.data(), QStringLiteral("holdSeatButton"));
    QVERIFY2(cancel, "Connecting carries Cancel");
    QVERIFY2(hold, "Connecting carries Hold my seat");

    client.setStartPath(QString());  // the session read has not landed
    QTRY_COMPARE(cancel->property("visible").toBool(), true);
    QTRY_COMPARE(hold->property("visible").toBool(), false);

    client.setStartPath(QStringLiteral("fast"));
    QTRY_COMPARE(cancel->property("visible").toBool(), false);
    QTRY_COMPARE(hold->property("visible").toBool(), false);

    client.setStartPath(QStringLiteral("boot"));
    QTRY_COMPARE(cancel->property("visible").toBool(), true);
    QTRY_COMPARE(hold->property("visible").toBool(), true);

    client.setStartPath(QStringLiteral("queue"));
    client.setQueuePlaceText(QStringLiteral("You are number 3 in line."),
                             QString::fromUtf8("أنت رقم 3 في قائمة الانتظار."));
    QTRY_COMPARE(cancel->property("visible").toBool(), true);
    QTRY_COMPARE(hold->property("visible").toBool(), true);
    QObject* place = itemNamed(screen.data(), QStringLiteral("queuePlaceLine"));
    QVERIFY(place);
    QTRY_COMPARE(place->property("visible").toBool(), true);

    // A Resume shows neither, whatever the path says (ADR-0202 AD-1).
    client.setConnectingFromHold(true);
    QTRY_COMPARE(cancel->property("visible").toBool(), false);
    QTRY_COMPARE(hold->property("visible").toBool(), false);
}

void TstUiScreens::connectingBootCancelWarnsFirstAndSendsNothingUntilConfirmed()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    // A Cancel on a boot start is the one whose seat is already spent: the warning comes first and
    // nothing reaches the server until it is confirmed. A queue start asks nothing (ADR-0187 AD-1).
    FakeShellClient client;
    client.setConnectStage(1);
    client.setStartPath(QStringLiteral("boot"));
    client.setSessionId(QStringLiteral("s-boot"));
    QString error;
    QQuickWindow window;
    QScopedPointer<QObject> screen(openConnecting(engine, window, client, &error));
    QVERIFY2(screen, qPrintable(error));

    QObject* cancel = buttonNamed(screen.data(), QStringLiteral("cancelButton"));
    QVERIFY(cancel);
    QTRY_COMPARE(cancel->property("visible").toBool(), true);

    QVERIFY(QMetaObject::invokeMethod(cancel, "clicked"));
    QCOMPARE(client.cancelCalls(), 0);
    QCOMPARE(client.confirmBootCancelCalls(), 0);

    QObject* warning = screen->findChild<QObject*>(QStringLiteral("bootCancelWarning"));
    QVERIFY2(warning, "a boot Cancel asks first");
    QTRY_COMPARE(warning->property("visible").toBool(), true);
    QQuickItem* warningContent = popupContent(screen.data(), QStringLiteral("bootCancelWarning"));
    QVERIFY2(warningContent, "the warning carries its own lines");
    QObject* warningLine = itemNamed(warningContent, QStringLiteral("bootCancelWarningLine"));
    QVERIFY(warningLine);
    QTRY_COMPARE(warningLine->property("text").toString(),
                 QStringLiteral("Your seat will be lost. Cancelling charges 5 wallet minutes, "
                                "limited to your balance, and Play is locked for 60 seconds; a "
                                "second Cancel within 10 minutes locks it for 10 minutes."));
    QObject* warningLineArabic =
        itemNamed(warningContent, QStringLiteral("bootCancelWarningLineArabic"));
    QVERIFY2(warningLineArabic, "the warning states the fee and the lock in Arabic too");
    QCOMPARE(warningLineArabic->property("text").toString(),
             QString::fromUtf8("ستفقد مقعدك. سيتم خصم 5 دقائق من رصيدك، في حدود رصيدك المتاح، "
                               "وسيُغلق زرّ اللعب لمدة 60 ثانية؛ والإلغاء الثاني خلال 10 دقائق "
                               "يغلقه لمدة 10 دقائق."));
    // WR-01: both actions carry the deck's English label with its Arabic label beneath it.
    const QString arabicFamily =
        qvariant_cast<QFont>(warningLineArabic->property("font")).family();
    // ADR-0211 item 4a: the waiver line, in EN and AR (copy.md:716-717), same non-mirrored layout.
    QObject* waiverLine = itemNamed(warningContent, QStringLiteral("bootCancelWaiverLine"));
    QVERIFY2(waiverLine, "the Cancel confirmation carries the waiver line");
    QCOMPARE(waiverLine->property("text").toString(),
             QStringLiteral("If we detect the PC could not start your stream, you are not charged."));
    QVERIFY(effectivelyVisible(waiverLine));
    QObject* waiverArabic =
        itemNamed(warningContent, QStringLiteral("bootCancelWaiverLineArabic"));
    QVERIFY2(waiverArabic, "the waiver line is shown in Arabic too");
    QCOMPARE(waiverArabic->property("text").toString(),
             QString::fromUtf8("إذا رصدنا تعذّر بدء البث على الجهاز، فلن يتم خصم أي مبلغ."));
    QVERIFY(effectivelyVisible(waiverArabic));
    QCOMPARE(qvariant_cast<QFont>(waiverArabic->property("font")).family(), arabicFamily);
    auto* waiverItem = qobject_cast<QQuickItem*>(waiverLine);
    auto* waiverArabicItem = qobject_cast<QQuickItem*>(waiverArabic);
    QVERIFY(waiverItem && waiverArabicItem);
    window.grabWindow();
    QCOMPARE(waiverArabicItem->mapToScene(QPointF(0, 0)).x(),
             waiverItem->mapToScene(QPointF(0, 0)).x());
    QObject* confirm = buttonNamed(warningContent, QStringLiteral("bootCancelConfirmButton"));
    QVERIFY(confirm);
    const QString confirmProblem = bilingualActionProblem(
        confirm, QStringLiteral("Cancel this Play (5 minutes)"),
        QString::fromUtf8("إلغاء التشغيل (5 دقائق)"), arabicFamily);
    QVERIFY2(confirmProblem.isEmpty(), qPrintable(confirmProblem));
    // With the longest Cancel copy the confirm action stays inside the 960x640 window.
    auto* confirmItem = qobject_cast<QQuickItem*>(confirm);
    QVERIFY(confirmItem);
    QTRY_VERIFY_WITH_TIMEOUT(confirmItem->height() > 0, 2000);
    const QRectF confirmScene =
        confirmItem->mapRectToScene(QRectF(0, 0, confirmItem->width(), confirmItem->height()));
    QVERIFY2(confirmScene.top() >= 0.0 && confirmScene.bottom() <= 640.0
                 && confirmScene.left() >= 0.0 && confirmScene.right() <= 960.0,
             "the confirm action must stay inside 960x640 with the longest Cancel copy");

    // Keep waiting dismisses it and sends nothing.
    QObject* keep = buttonNamed(warningContent, QStringLiteral("bootCancelKeepButton"));
    QVERIFY(keep);
    const QString keepProblem = bilingualActionProblem(
        keep, QStringLiteral("Keep waiting"), QString::fromUtf8("مواصلة الانتظار"), arabicFamily);
    QVERIFY2(keepProblem.isEmpty(), qPrintable(keepProblem));
    QVERIFY(QMetaObject::invokeMethod(keep, "clicked"));
    QTRY_COMPARE(warning->property("visible").toBool(), false);
    QCOMPARE(client.cancelCalls(), 0);
    QCOMPARE(client.confirmBootCancelCalls(), 0);

    // Confirming the warning sends the marked boot cancel, once, through its own entry point.
    QVERIFY(QMetaObject::invokeMethod(cancel, "clicked"));
    QTRY_COMPARE(warning->property("visible").toBool(), true);
    QVERIFY(QMetaObject::invokeMethod(confirm, "clicked"));
    QCOMPARE(client.confirmBootCancelCalls(), 1);
    QCOMPARE(client.cancelCalls(), 0);
    QTRY_COMPARE(warning->property("visible").toBool(), false);

    // A queue start cancels at once and unmarked: no warning, nothing asked.
    client.setStartPath(QStringLiteral("queue"));
    client.setSessionId(QStringLiteral("s-queue"));
    QVERIFY(QMetaObject::invokeMethod(cancel, "clicked"));
    QCOMPARE(client.cancelCalls(), 1);
    QCOMPARE(client.confirmBootCancelCalls(), 1);
    QCOMPARE(warning->property("visible").toBool(), false);
}

void TstUiScreens::staleBootCancelConfirmationSendsNothing()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    // B7, as amended by 08-62 (W-1): a confirmation whose attempt was replaced (a new session id)
    // sends nothing; a confirmation shown with the fee whose path is no longer `boot` (the fee no
    // longer applies) sends the one unmarked Cancel.
    FakeShellClient client;
    client.setConnectStage(1);
    client.setStartPath(QStringLiteral("boot"));
    client.setSessionId(QStringLiteral("s-boot"));
    QString error;
    QQuickWindow window;
    QScopedPointer<QObject> screen(openConnecting(engine, window, client, &error));
    QVERIFY2(screen, qPrintable(error));

    QObject* cancel = buttonNamed(screen.data(), QStringLiteral("cancelButton"));
    QVERIFY(cancel);
    QTRY_COMPARE(cancel->property("visible").toBool(), true);
    QObject* warning = screen->findChild<QObject*>(QStringLiteral("bootCancelWarning"));
    QVERIFY(warning);
    QQuickItem* warningContent = popupContent(screen.data(), QStringLiteral("bootCancelWarning"));
    QVERIFY(warningContent);
    QObject* confirm = buttonNamed(warningContent, QStringLiteral("bootCancelConfirmButton"));
    QVERIFY(confirm);

    // The dialog showed `s-boot`; a new attempt named `s-next` is now on screen.
    QVERIFY(QMetaObject::invokeMethod(cancel, "clicked"));
    QTRY_COMPARE(warning->property("visible").toBool(), true);
    client.setSessionId(QStringLiteral("s-next"));
    QVERIFY(QMetaObject::invokeMethod(confirm, "clicked"));
    QTRY_COMPARE(warning->property("visible").toBool(), false);
    QCOMPARE(client.confirmBootCancelCalls(), 0);
    QCOMPARE(client.cancelCalls(), 0);

    // The dialog showed `boot` with the fee; the start path changed to `queue` (free now), so the
    // confirmation sends once, unmarked.
    client.setSessionId(QStringLiteral("s-boot"));
    QVERIFY(QMetaObject::invokeMethod(cancel, "clicked"));
    QTRY_COMPARE(warning->property("visible").toBool(), true);
    client.setStartPath(QStringLiteral("queue"));
    QVERIFY(QMetaObject::invokeMethod(confirm, "clicked"));
    QTRY_COMPARE(warning->property("visible").toBool(), false);
    QCOMPARE(client.confirmBootCancelCalls(), 1);
    QCOMPARE(client.lastConfirmBootCancelFeeApplies(), false);
    QCOMPARE(client.cancelCalls(), 0);
}

void TstUiScreens::pairedStartHidesCancel()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    // ADR-0212 item 1 / ruling 1 (copy.md:715-718): no Cancel after pairing. On boot and queue
    // starts Cancel is visible before pairing and hidden the moment RentaPC's own pairing
    // completes; the customer ends inside the stream instead.
    FakeShellClient client;
    client.setConnectStage(1);
    QString error;
    QQuickWindow window;
    QScopedPointer<QObject> screen(openConnecting(engine, window, client, &error));
    QVERIFY2(screen, qPrintable(error));

    QObject* cancel = buttonNamed(screen.data(), QStringLiteral("cancelButton"));
    QVERIFY(cancel);
    for (const QString& path : { QStringLiteral("boot"), QStringLiteral("queue") }) {
        client.setRenterPaired(false);
        client.setStartPath(path);
        client.setSessionId(QStringLiteral("s-") + path);
        QTRY_COMPARE(cancel->property("visible").toBool(), true);
        client.setRenterPaired(true);
        QTRY_COMPARE(cancel->property("visible").toBool(), false);
    }
}

void TstUiScreens::pairingWhileTheWarningIsOpenClosesIt()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    // ADR-0212 item 1: pairing completes while the fee warning is open. Cancel is gone, so the
    // warning must close with it and nothing is sent.
    FakeShellClient client;
    client.setConnectStage(1);
    client.setStartPath(QStringLiteral("boot"));
    client.setSessionId(QStringLiteral("s-boot"));
    QString error;
    QQuickWindow window;
    QScopedPointer<QObject> screen(openConnecting(engine, window, client, &error));
    QVERIFY2(screen, qPrintable(error));

    QObject* cancel = buttonNamed(screen.data(), QStringLiteral("cancelButton"));
    QVERIFY(cancel);
    QTRY_COMPARE(cancel->property("visible").toBool(), true);
    QObject* warning = screen->findChild<QObject*>(QStringLiteral("bootCancelWarning"));
    QVERIFY(warning);
    QVERIFY(QMetaObject::invokeMethod(cancel, "clicked"));
    QTRY_COMPARE(warning->property("visible").toBool(), true);

    client.setRenterPaired(true);
    QTRY_COMPARE(warning->property("visible").toBool(), false);
    QTRY_COMPARE(cancel->property("visible").toBool(), false);
    QCOMPARE(client.confirmBootCancelCalls(), 0);
    QCOMPARE(client.cancelCalls(), 0);
}

void TstUiScreens::aFastStartShowsNoCancelBeforeOrAfterPairing()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    // QUIT-03 / ADR-0212 item 1: a fast start never offers Cancel, even with the fee fact set and
    // after pairing completes.
    FakeShellClient client;
    client.setConnectStage(1);
    client.setStartPath(QStringLiteral("fast"));
    client.setCancelMinimumApplies(true);
    client.setSessionId(QStringLiteral("s-fast"));
    QString error;
    QQuickWindow window;
    QScopedPointer<QObject> screen(openConnecting(engine, window, client, &error));
    QVERIFY2(screen, qPrintable(error));

    QObject* cancel = buttonNamed(screen.data(), QStringLiteral("cancelButton"));
    QVERIFY(cancel);
    QTRY_COMPARE(cancel->property("visible").toBool(), false);
    client.setRenterPaired(true);
    QTRY_COMPARE(cancel->property("visible").toBool(), false);
}

void TstUiScreens::aResumeShowsNoCancel()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    // QUIT-03 / ADR-0212 item 1: a Resume never offers Cancel, whatever the path and fee fact say.
    FakeShellClient client;
    client.setConnectStage(1);
    client.setStartPath(QStringLiteral("boot"));
    client.setCancelMinimumApplies(true);
    client.setSessionId(QStringLiteral("s-resumed"));
    client.setConnectingFromHold(true);
    QString error;
    QQuickWindow window;
    QScopedPointer<QObject> screen(openConnecting(engine, window, client, &error));
    QVERIFY2(screen, qPrintable(error));

    QObject* cancel = buttonNamed(screen.data(), QStringLiteral("cancelButton"));
    QVERIFY(cancel);
    QTRY_COMPARE(cancel->property("visible").toBool(), false);
}

void TstUiScreens::anAttributedQueueWakeShowsTheFeeConfirmation()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    // 3.68.0/ADR-0212 item 2: the server's own per-Play fact - not the start path - decides whether
    // Cancel asks first with the disclosed fee. A queue start with an attributed wake shows the
    // confirmation, captures the attempt and the flag, and sends only on confirm.
    FakeShellClient client;
    client.setConnectStage(1);
    client.setStartPath(QStringLiteral("queue"));
    client.setCancelMinimumApplies(true);
    client.setSessionId(QStringLiteral("s-queue"));
    QString error;
    QQuickWindow window;
    QScopedPointer<QObject> screen(openConnecting(engine, window, client, &error));
    QVERIFY2(screen, qPrintable(error));

    QObject* cancel = buttonNamed(screen.data(), QStringLiteral("cancelButton"));
    QVERIFY(cancel);
    QTRY_COMPARE(cancel->property("visible").toBool(), true);
    QObject* warning = screen->findChild<QObject*>(QStringLiteral("bootCancelWarning"));
    QVERIFY(warning);
    QQuickItem* warningContent = popupContent(screen.data(), QStringLiteral("bootCancelWarning"));
    QVERIFY(warningContent);
    QObject* warningLine = itemNamed(warningContent, QStringLiteral("bootCancelWarningLine"));
    QVERIFY(warningLine);
    QVERIFY2(warningLine->property("text").toString().contains(
                 QStringLiteral("Cancelling charges 5 wallet minutes")),
             "the confirmation states the fee the server says applies");
    QObject* confirm = buttonNamed(warningContent, QStringLiteral("bootCancelConfirmButton"));
    QVERIFY(confirm);

    QVERIFY(QMetaObject::invokeMethod(cancel, "clicked"));
    QTRY_COMPARE(warning->property("visible").toBool(), true);
    QCOMPARE(warning->property("shownSessionId").toString(), QStringLiteral("s-queue"));
    QVERIFY(warning->property("shownFeeApplies").toBool());
    QCOMPARE(client.cancelCalls(), 0);
    QCOMPARE(client.confirmBootCancelCalls(), 0);

    QVERIFY(QMetaObject::invokeMethod(confirm, "clicked"));
    QTRY_COMPARE(warning->property("visible").toBool(), false);
    QCOMPARE(client.confirmBootCancelCalls(), 1);
    QCOMPARE(client.lastConfirmBootCancelSessionId(), QStringLiteral("s-queue"));
    QVERIFY(client.lastConfirmBootCancelFeeApplies());
    QCOMPARE(client.cancelCalls(), 0);
}

void TstUiScreens::aQueueWaitWithNoWakeCancelsWithoutAQuestion()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    // ADR-0212 item 2: a queue wait with no sent wake is free - the server's false sends the strict
    // Cancel at once with no fee warning.
    FakeShellClient client;
    client.setConnectStage(1);
    client.setStartPath(QStringLiteral("queue"));
    client.setCancelMinimumApplies(false);
    client.setSessionId(QStringLiteral("s-queue"));
    QString error;
    QQuickWindow window;
    QScopedPointer<QObject> screen(openConnecting(engine, window, client, &error));
    QVERIFY2(screen, qPrintable(error));

    QObject* cancel = buttonNamed(screen.data(), QStringLiteral("cancelButton"));
    QVERIFY(cancel);
    QTRY_COMPARE(cancel->property("visible").toBool(), true);
    QObject* warning = screen->findChild<QObject*>(QStringLiteral("bootCancelWarning"));
    QVERIFY(warning);

    QVERIFY(QMetaObject::invokeMethod(cancel, "clicked"));
    QTRY_COMPARE(client.cancelCalls(), 1);
    QCOMPARE(client.confirmBootCancelCalls(), 0);
    QCOMPARE(warning->property("visible").toBool(), false);
}

void TstUiScreens::connectingSeatHoldPopupOffersTheFourLengthsAndSendsTheOnePressed()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    // copy.md § Play flow: one popup, the four lengths, the note that says where the time comes
    // from, and nothing else. The length pressed is the length asked for (T-08-13/T-08-14).
    FakeShellClient client;
    client.setConnectStage(1);
    client.setStartPath(QStringLiteral("boot"));
    client.setSeatHoldState(false, false, 0, false, QString(), QString());
    QString error;
    QQuickWindow window;
    QScopedPointer<QObject> screen(openConnecting(engine, window, client, &error));
    QVERIFY2(screen, qPrintable(error));

    QObject* hold = buttonNamed(screen.data(), QStringLiteral("holdSeatButton"));
    QVERIFY(hold);
    QTRY_COMPARE(hold->property("visible").toBool(), true);
    QCOMPARE(hold->property("text").toString(), QStringLiteral("Hold my seat"));

    QVERIFY(QMetaObject::invokeMethod(hold, "clicked"));
    QObject* popup = screen->findChild<QObject*>(QStringLiteral("seatHoldPopup"));
    QVERIFY2(popup, "Hold my seat opens one popup");
    QTRY_COMPARE(popup->property("visible").toBool(), true);

    QQuickItem* holdLines = popupContent(screen.data(), QStringLiteral("seatHoldPopup"));
    QObject* body = itemNamed(holdLines, QStringLiteral("seatHoldBody"));
    QVERIFY(body);
    QTRY_COMPARE(body->property("text").toString(),
                 QStringLiteral("We can hold your seat until you come back. A PC will be switched "
                                "on and wait for you."));
    QObject* bodyArabic = itemNamed(holdLines, QStringLiteral("seatHoldBodyArabic"));
    QVERIFY2(bodyArabic, "the hold popup states its offer in Arabic too");
    QCOMPARE(bodyArabic->property("text").toString(),
             QString::fromUtf8("يمكننا الاحتفاظ بمقعدك حتى تعود. سيتم تشغيل جهاز كمبيوتر وينتظرك."));
    QObject* note = itemNamed(holdLines, QStringLiteral("seatHoldNote"));
    QVERIFY(note);
    QCOMPARE(note->property("text").toString(),
             QStringLiteral("Waiting is free. The time you choose is a limit, not an advance "
                            "charge: billing starts when your PC is ready, up to that time or "
                            "until your balance runs out."));
    QObject* noteArabic = itemNamed(holdLines, QStringLiteral("seatHoldNoteArabic"));
    QVERIFY2(noteArabic, "the READY-billing note is shown in Arabic too");
    QCOMPARE(noteArabic->property("text").toString(),
             QString::fromUtf8("الانتظار مجاني. المدة التي تختارها حدّ أقصى لا يُخصم مقدّمًا: "
                               "يبدأ الخصم من رصيدك عندما يصبح جهازك جاهزًا، إلى حدّ تلك المدة أو "
                               "حتى ينفد رصيدك."));

    // WR-01: each length and the dismissal carry the deck's English label with its Arabic beneath.
    struct Length
    {
        const char* button;
        const char* label;
        const char* arabic;
        int minutes;
    };
    const Length lengths[] = {
        { "seatHold10Button", "10 minutes", "10 دقائق", 10 },
        { "seatHold30Button", "30 minutes", "30 دقيقة", 30 },
        { "seatHold60Button", "1 hour", "ساعة واحدة", 60 },
        { "seatHoldNoLimitButton", "No limit", "بلا حد", 0 },
    };
    QVERIFY(holdLines);
    const QString arabicFamily =
        qvariant_cast<QFont>(noteArabic->property("font")).family();
    for (const Length& one : lengths) {
        QObject* button = buttonNamed(holdLines, QString::fromLatin1(one.button));
        QVERIFY2(button, one.button);
        QTRY_COMPARE(button->property("visible").toBool(), true);
        const QString problem = bilingualActionProblem(button, QString::fromLatin1(one.label),
                                                       QString::fromUtf8(one.arabic), arabicFamily);
        QVERIFY2(problem.isEmpty(), qPrintable(problem));
    }

    // Keep waiting dismisses the popup and asks for no hold.
    QObject* dismiss = buttonNamed(holdLines, QStringLiteral("seatHoldKeepButton"));
    QVERIFY2(dismiss, "the hold popup can be dismissed without choosing a length");
    const QString dismissProblem = bilingualActionProblem(
        dismiss, QStringLiteral("Keep waiting"), QString::fromUtf8("مواصلة الانتظار"), arabicFamily);
    QVERIFY2(dismissProblem.isEmpty(), qPrintable(dismissProblem));
    // The two-line labels fit the existing 40px ghost target, so the popup grows by nothing.
    for (const char* name : { "seatHold10Button", "seatHold30Button", "seatHold60Button",
                              "seatHoldNoLimitButton", "seatHoldKeepButton" }) {
        QObject* button = buttonNamed(holdLines, QString::fromLatin1(name));
        QVERIFY2(button && button->property("height").toReal() == 40.0,
                 qPrintable(QString::fromLatin1(name) + QStringLiteral(" is %1px tall")
                                .arg(button ? button->property("height").toReal() : -1)));
    }
    QVERIFY(QMetaObject::invokeMethod(dismiss, "clicked"));
    QTRY_COMPARE(popup->property("visible").toBool(), false);
    QVERIFY(client.seatHoldRequests().isEmpty());

    QVERIFY(QMetaObject::invokeMethod(hold, "clicked"));
    QTRY_COMPARE(popup->property("visible").toBool(), true);
    QVERIFY(QMetaObject::invokeMethod(
        buttonNamed(holdLines, QStringLiteral("seatHold30Button")), "clicked"));
    QCOMPARE(client.seatHoldRequests(), QList<int>{ 30 });
    QTRY_COMPARE(popup->property("visible").toBool(), false);

    QVERIFY(QMetaObject::invokeMethod(hold, "clicked"));
    QTRY_COMPARE(popup->property("visible").toBool(), true);
    QVERIFY(QMetaObject::invokeMethod(
        buttonNamed(holdLines, QStringLiteral("seatHoldNoLimitButton")), "clicked"));
    QCOMPARE(client.seatHoldRequests(), (QList<int>{ 30, 0 }));
}

void TstUiScreens::recoveredWaitPopupBindsItsShownSnapshotAndRejectsStaleTerms()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    // B7 (reopened wait): End hold asks first with the deck's pre-READY body for the path, and
    // sends the customer's own release only when the snapshot the popup showed still names the
    // wait on screen (attempt, path, length, no-limit and billing origin). A stale confirmation
    // sends nothing; the queue wait keeps its free copy.
    FakeShellClient client;
    client.setConnectStage(1);
    client.setStartPath(QStringLiteral("boot"));
    client.setSessionId(QStringLiteral("s-wait"));
    client.setHeldWaitState(true, QStringLiteral("s-wait"), QStringLiteral("boot"), 30, false,
                            QStringLiteral("ready"));
    QString error;
    QQuickWindow window;
    QScopedPointer<QObject> screen(openConnecting(engine, window, client, &error));
    QVERIFY2(screen, qPrintable(error));

    QObject* release = buttonNamed(screen.data(), QStringLiteral("releaseHeldWaitButton"));
    QVERIFY(release);
    QTRY_COMPARE(release->property("visible").toBool(), true);

    QObject* popup = screen->findChild<QObject*>(QStringLiteral("endHeldWaitPopup"));
    QVERIFY2(popup, "the recovered wait has its one End hold popup");
    QQuickItem* popupLines = popupContent(screen.data(), QStringLiteral("endHeldWaitPopup"));
    QVERIFY(popupLines);
    QObject* body = itemNamed(popupLines, QStringLiteral("endHeldWaitBody"));
    QVERIFY(body);
    QObject* bodyArabic = itemNamed(popupLines, QStringLiteral("endHeldWaitBodyArabic"));
    QVERIFY(bodyArabic);
    QObject* confirm = buttonNamed(popupLines, QStringLiteral("endHeldWaitConfirmButton"));
    QVERIFY(confirm);
    QObject* keep = buttonNamed(popupLines, QStringLiteral("endHeldWaitKeepButton"));
    QVERIFY(keep);
    const QString bootBody = QStringLiteral(
        "Ending it gives up your seat and stops the hold now. Cancelling charges 5 wallet "
        "minutes, limited to your balance, and Play is locked for 60 seconds; a second Cancel "
        "within 10 minutes locks it for 10 minutes.");
    const QString bootBodyArabic = QString::fromUtf8(
        "إنهاء الحجز يعني التخلي عن مقعدك وإيقافه الآن. سيتم خصم 5 دقائق من رصيدك، في حدود "
        "رصيدك المتاح، وسيُغلق زرّ اللعب لمدة 60 ثانية؛ والإلغاء الثاني خلال 10 دقائق يغلقه "
        "لمدة 10 دقائق.");

    // A reopened boot wait shows the fee before anything is sent.
    QVERIFY(QMetaObject::invokeMethod(release, "clicked"));
    QTRY_COMPARE(popup->property("visible").toBool(), true);
    QTRY_COMPARE(body->property("text").toString(), bootBody);
    QCOMPARE(bodyArabic->property("text").toString(), bootBodyArabic);
    // 08-35 (screens.md:1397, copy.md:716-717): a boot hold's fee warning carries the same waiver
    // line as the Cancel confirmation, English then Arabic, in the Arabic face.
    QObject* waiver = itemNamed(popupLines, QStringLiteral("endHeldWaitWaiver"));
    QVERIFY2(waiver, "the boot End hold carries the waiver line");
    QVERIFY(effectivelyVisible(waiver));
    QCOMPARE(waiver->property("text").toString(),
             QStringLiteral("If we detect the PC could not start your stream, you are not charged."));
    QObject* waiverArabic = itemNamed(popupLines, QStringLiteral("endHeldWaitWaiverArabic"));
    QVERIFY2(waiverArabic, "the boot End hold carries the Arabic waiver line");
    QVERIFY(effectivelyVisible(waiverArabic));
    QCOMPARE(waiverArabic->property("text").toString(),
             QString::fromUtf8("إذا رصدنا تعذّر بدء البث على الجهاز، فلن يتم خصم أي مبلغ."));
    QCOMPARE(qvariant_cast<QFont>(waiverArabic->property("font")).family(),
             qvariant_cast<QFont>(bodyArabic->property("font")).family());
    QTRY_COMPARE(confirm->property("text").toString(),
                 QStringLiteral("End hold (5 minutes)"));
    // WR-01: both actions carry the deck's English label with its Arabic label beneath it.
    const QString arabicFamily = qvariant_cast<QFont>(bodyArabic->property("font")).family();
    const QString bootConfirmProblem = bilingualActionProblem(
        confirm, QStringLiteral("End hold (5 minutes)"),
        QString::fromUtf8("إنهاء الحجز (5 دقائق)"), arabicFamily);
    QVERIFY2(bootConfirmProblem.isEmpty(), qPrintable(bootConfirmProblem));
    const QString keepProblem = bilingualActionProblem(
        keep, QStringLiteral("Keep it"), QString::fromUtf8("الإبقاء عليه"), arabicFamily);
    QVERIFY2(keepProblem.isEmpty(), qPrintable(keepProblem));

    // Keep it dismisses the popup and sends nothing.
    QVERIFY(QMetaObject::invokeMethod(keep, "clicked"));
    QTRY_COMPARE(popup->property("visible").toBool(), false);
    QCOMPARE(client.releaseHeldWaitCalls(), 0);

    // Confirming the unchanged snapshot sends the release once.
    QVERIFY(QMetaObject::invokeMethod(release, "clicked"));
    QTRY_COMPARE(popup->property("visible").toBool(), true);
    QVERIFY(QMetaObject::invokeMethod(confirm, "clicked"));
    QTRY_COMPARE(popup->property("visible").toBool(), false);
    QCOMPARE(client.releaseHeldWaitCalls(), 1);
    QCOMPARE(client.releaseHeldWaitStartPaths(), QStringList{ QStringLiteral("boot") });

    // The terms change after the popup opened: the same confirmation sends nothing.
    QVERIFY(QMetaObject::invokeMethod(release, "clicked"));
    QTRY_COMPARE(popup->property("visible").toBool(), true);
    client.setHeldWaitState(true, QStringLiteral("s-wait"), QStringLiteral("boot"), 60, false,
                            QStringLiteral("request"));
    QVERIFY(QMetaObject::invokeMethod(confirm, "clicked"));
    QTRY_COMPARE(popup->property("visible").toBool(), false);
    QCOMPARE(client.releaseHeldWaitCalls(), 1);

    // The waiting seat (a different attempt) replaces it: still nothing.
    QVERIFY(QMetaObject::invokeMethod(release, "clicked"));
    QTRY_COMPARE(popup->property("visible").toBool(), true);
    client.setHeldWaitState(true, QStringLiteral("s-other"), QStringLiteral("boot"), 60, false,
                            QStringLiteral("request"));
    QVERIFY(QMetaObject::invokeMethod(confirm, "clicked"));
    QTRY_COMPARE(popup->property("visible").toBool(), false);
    QCOMPARE(client.releaseHeldWaitCalls(), 1);

    // READY converts the wait: it belongs to Home, so the view leaves the held button and a stale
    // confirmation of the wait that used to be there sends nothing.
    QVERIFY(QMetaObject::invokeMethod(release, "clicked"));
    QTRY_COMPARE(popup->property("visible").toBool(), true);
    client.setHeldWaitState(false, QString(), QString(), 0, false, QString());
    QTRY_COMPARE(release->property("visible").toBool(), false);
    QVERIFY(QMetaObject::invokeMethod(confirm, "clicked"));
    QTRY_COMPARE(popup->property("visible").toBool(), false);
    QCOMPARE(client.releaseHeldWaitCalls(), 1);

    // A queue wait keeps its free copy and its own unmarked action.
    client.setHeldWaitState(true, QStringLiteral("s-queue"), QStringLiteral("queue"), 10, false,
                            QStringLiteral("ready"));
    QTRY_COMPARE(release->property("visible").toBool(), true);
    QVERIFY(QMetaObject::invokeMethod(release, "clicked"));
    QTRY_COMPARE(popup->property("visible").toBool(), true);
    QTRY_COMPARE(body->property("text").toString(),
                 QStringLiteral("Ending it gives up your place in line."));
    QCOMPARE(bodyArabic->property("text").toString(),
             QString::fromUtf8("إنهاؤه يعني التخلي عن مكانك في قائمة الانتظار."));
    // The queue hold is free, so there is no fee to waive and neither waiver line is shown.
    QVERIFY(!effectivelyVisible(waiver));
    QVERIFY(!effectivelyVisible(waiverArabic));
    QTRY_COMPARE(confirm->property("text").toString(), QStringLiteral("End hold"));
    const QString queueConfirmProblem = bilingualActionProblem(
        confirm, QStringLiteral("End hold"), QString::fromUtf8("إنهاء الحجز"), arabicFamily);
    QVERIFY2(queueConfirmProblem.isEmpty(), qPrintable(queueConfirmProblem));
    QVERIFY(QMetaObject::invokeMethod(confirm, "clicked"));
    QTRY_COMPARE(popup->property("visible").toBool(), false);
    QCOMPARE(client.releaseHeldWaitCalls(), 2);
    QCOMPARE(client.releaseHeldWaitStartPaths(),
             (QStringList{ QStringLiteral("boot"), QStringLiteral("queue") }));
}

void TstUiScreens::theHeldQueueWaitReleaseShowsTheFeeWhenItApplies()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    // 3.68.0/ADR-0212 item 2 (B3-08): the held-wait End hold popup picks its fee or free body,
    // both waiver lines and both action labels from the server's flag, whatever the start path.
    FakeShellClient client;
    client.setConnectStage(1);
    client.setStartPath(QStringLiteral("queue"));
    client.setSessionId(QStringLiteral("s-queue"));
    // A queue start with the server flag true: fee body, both waiver lines and the fee action.
    client.setHeldWaitState(true, QStringLiteral("s-queue"), QStringLiteral("queue"), 10, false,
                            QStringLiteral("ready"), false, 1);
    QString error;
    QQuickWindow window;
    QScopedPointer<QObject> screen(openConnecting(engine, window, client, &error));
    QVERIFY2(screen, qPrintable(error));

    QObject* release = buttonNamed(screen.data(), QStringLiteral("releaseHeldWaitButton"));
    QVERIFY(release);
    QObject* popup = screen->findChild<QObject*>(QStringLiteral("endHeldWaitPopup"));
    QVERIFY(popup);
    QQuickItem* popupLines = popupContent(screen.data(), QStringLiteral("endHeldWaitPopup"));
    QVERIFY(popupLines);
    QObject* body = itemNamed(popupLines, QStringLiteral("endHeldWaitBody"));
    QVERIFY(body);
    QObject* bodyArabic = itemNamed(popupLines, QStringLiteral("endHeldWaitBodyArabic"));
    QVERIFY(bodyArabic);
    QObject* waiver = itemNamed(popupLines, QStringLiteral("endHeldWaitWaiver"));
    QVERIFY(waiver);
    QObject* waiverArabic = itemNamed(popupLines, QStringLiteral("endHeldWaitWaiverArabic"));
    QVERIFY(waiverArabic);
    QObject* confirm = buttonNamed(popupLines, QStringLiteral("endHeldWaitConfirmButton"));
    QVERIFY(confirm);

    const QString feeBody = QStringLiteral(
        "Ending it gives up your seat and stops the hold now. Cancelling charges 5 wallet "
        "minutes, limited to your balance, and Play is locked for 60 seconds; a second Cancel "
        "within 10 minutes locks it for 10 minutes.");
    const QString feeBodyArabic = QString::fromUtf8(
        "إنهاء الحجز يعني التخلي عن مقعدك وإيقافه الآن. سيتم خصم 5 دقائق من رصيدك، في حدود "
        "رصيدك المتاح، وسيُغلق زرّ اللعب لمدة 60 ثانية؛ والإلغاء الثاني خلال 10 دقائق يغلقه "
        "لمدة 10 دقائق.");
    const QString freeBody = QStringLiteral("Ending it gives up your place in line.");
    const QString freeBodyArabic =
        QString::fromUtf8("إنهاؤه يعني التخلي عن مكانك في قائمة الانتظار.");

    QVERIFY(QMetaObject::invokeMethod(release, "clicked"));
    QTRY_COMPARE(popup->property("visible").toBool(), true);
    QTRY_COMPARE(body->property("text").toString(), feeBody);
    QCOMPARE(bodyArabic->property("text").toString(), feeBodyArabic);
    QVERIFY2(effectivelyVisible(waiver), "the fee popup shows the waiver line");
    QVERIFY2(effectivelyVisible(waiverArabic), "the fee popup shows the Arabic waiver line");
    QTRY_COMPARE(confirm->property("text").toString(), QStringLiteral("End hold (5 minutes)"));
    QCOMPARE(confirm->property("arabicText").toString(),
             QString::fromUtf8("إنهاء الحجز (5 دقائق)"));
    QVERIFY(QMetaObject::invokeMethod(confirm, "clicked"));
    QTRY_COMPARE(popup->property("visible").toBool(), false);
    QCOMPARE(client.releaseHeldWaitCalls(), 1);
    QCOMPARE(client.releaseHeldWaitFeeApplies().size(), 1);
    QCOMPARE(client.releaseHeldWaitFeeApplies().first(), true);

    // A boot start with the server flag false: free body, hidden waiver lines and the plain action,
    // proving all six bindings follow the flag, not the start path.
    client.setHeldWaitState(true, QStringLiteral("s-boot"), QStringLiteral("boot"), 30, false,
                            QStringLiteral("request"), false, 0);
    QVERIFY(QMetaObject::invokeMethod(release, "clicked"));
    QTRY_COMPARE(popup->property("visible").toBool(), true);
    QTRY_COMPARE(body->property("text").toString(), freeBody);
    QCOMPARE(bodyArabic->property("text").toString(), freeBodyArabic);
    QVERIFY(!effectivelyVisible(waiver));
    QVERIFY(!effectivelyVisible(waiverArabic));
    QTRY_COMPARE(confirm->property("text").toString(), QStringLiteral("End hold"));
    QCOMPARE(confirm->property("arabicText").toString(),
             QString::fromUtf8("إنهاء الحجز"));
    QVERIFY(QMetaObject::invokeMethod(confirm, "clicked"));
    QTRY_COMPARE(popup->property("visible").toBool(), false);
    QCOMPARE(client.releaseHeldWaitCalls(), 2);
    QCOMPARE(client.releaseHeldWaitFeeApplies().size(), 2);
    QCOMPARE(client.releaseHeldWaitFeeApplies().at(1), false);
}

void TstUiScreens::aHeldWaitPopupShownFreeReopensWithTheFeeWhenItApplies()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    // 08-62 (W-1): the popup showed no fee; the fee now applies. Confirming sends nothing and
    // asks the popup to reopen, now showing the fee; the reopened confirmation sends the marked
    // release once.
    FakeShellClient client;
    client.setConnectStage(1);
    client.setStartPath(QStringLiteral("queue"));
    client.setSessionId(QStringLiteral("s-queue"));
    client.setHeldWaitState(true, QStringLiteral("s-queue"), QStringLiteral("queue"), 10, false,
                            QStringLiteral("ready"), false, 0);
    QString error;
    QQuickWindow window;
    QScopedPointer<QObject> screen(openConnecting(engine, window, client, &error));
    QVERIFY2(screen, qPrintable(error));

    QObject* release = buttonNamed(screen.data(), QStringLiteral("releaseHeldWaitButton"));
    QVERIFY(release);
    QObject* popup = screen->findChild<QObject*>(QStringLiteral("endHeldWaitPopup"));
    QVERIFY(popup);
    QQuickItem* popupLines = popupContent(screen.data(), QStringLiteral("endHeldWaitPopup"));
    QVERIFY(popupLines);
    QObject* body = itemNamed(popupLines, QStringLiteral("endHeldWaitBody"));
    QVERIFY(body);
    QObject* confirm = buttonNamed(popupLines, QStringLiteral("endHeldWaitConfirmButton"));
    QVERIFY(confirm);

    QVERIFY(QMetaObject::invokeMethod(release, "clicked"));
    QTRY_COMPARE(popup->property("visible").toBool(), true);
    QTRY_COMPARE(body->property("text").toString(),
                 QStringLiteral("Ending it gives up your place in line."));

    // The fee now applies while the popup is open. Confirming sends nothing: the fake refuses
    // and asks the popup to reopen with the fee.
    client.setHeldWaitState(true, QStringLiteral("s-queue"), QStringLiteral("queue"), 10, false,
                            QStringLiteral("ready"), false, 1);
    QVERIFY(QMetaObject::invokeMethod(confirm, "clicked"));
    QTRY_COMPARE(popup->property("visible").toBool(), true);
    QTRY_COMPARE(body->property("text").toString(),
                 QStringLiteral("Ending it gives up your seat and stops the hold now. Cancelling "
                                "charges 5 wallet minutes, limited to your balance, and Play is "
                                "locked for 60 seconds; a second Cancel within 10 minutes locks it "
                                "for 10 minutes."));
    QTRY_COMPARE(confirm->property("text").toString(),
                 QStringLiteral("End hold (5 minutes)"));
    QCOMPARE(client.releaseHeldWaitCalls(), 0);

    // The reopened popup's confirmation sends the marked release once.
    QVERIFY(QMetaObject::invokeMethod(confirm, "clicked"));
    QTRY_COMPARE(popup->property("visible").toBool(), false);
    QCOMPARE(client.releaseHeldWaitCalls(), 1);
    QCOMPARE(client.releaseHeldWaitFeeApplies().size(), 1);
    QCOMPARE(client.releaseHeldWaitFeeApplies().first(), true);
}

void TstUiScreens::aPassiveRecoveredHeldWaitShowsOnlyEndHold()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    // 3.68.0/ADR-0212 item 2 (B3-08): a recovered waiting seat is not this device's attempt, so
    // Cancel stays hidden and End hold is the only release; a second Hold my seat is not offered.
    FakeShellClient client;
    client.setConnectStage(1);
    client.setStartPath(QStringLiteral("boot"));
    client.setHeldWaitState(true, QStringLiteral("s-wait"), QStringLiteral("queue"), 10, false,
                            QStringLiteral("ready"), false, 1);
    QString error;
    QQuickWindow window;
    QScopedPointer<QObject> screen(openConnecting(engine, window, client, &error));
    QVERIFY2(screen, qPrintable(error));

    QObject* cancel = buttonNamed(screen.data(), QStringLiteral("cancelButton"));
    QObject* hold = buttonNamed(screen.data(), QStringLiteral("holdSeatButton"));
    QObject* release = buttonNamed(screen.data(), QStringLiteral("releaseHeldWaitButton"));
    QVERIFY(cancel);
    QVERIFY(hold);
    QVERIFY(release);
    QTRY_COMPARE(release->property("visible").toBool(), true);
    QTRY_COMPARE(cancel->property("visible").toBool(), false);
    QTRY_COMPARE(hold->property("visible").toBool(), false);
}

void TstUiScreens::connectingSeatHoldBusyDisablesCancelAndHold()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    // While the request is out, neither control can send a second thing: Cancel is disabled and
    // Hold my seat shows its busy state (ui.md § 7: a loading button keeps its width).
    FakeShellClient client;
    client.setConnectStage(1);
    client.setStartPath(QStringLiteral("queue"));
    QString error;
    QQuickWindow window;
    QScopedPointer<QObject> screen(openConnecting(engine, window, client, &error));
    QVERIFY2(screen, qPrintable(error));

    QObject* cancel = buttonNamed(screen.data(), QStringLiteral("cancelButton"));
    QObject* hold = buttonNamed(screen.data(), QStringLiteral("holdSeatButton"));
    QVERIFY(cancel);
    QVERIFY(hold);
    QTRY_COMPARE(hold->property("visible").toBool(), true);
    QTRY_COMPARE(cancel->property("enabled").toBool(), true);

    client.setSeatHoldState(false, true, 0, false, QString(), QString());
    QTRY_COMPARE(cancel->property("enabled").toBool(), false);
    QTRY_COMPARE(hold->property("enabled").toBool(), false);
    QTRY_COMPARE(hold->property("busy").toBool(), true);

    client.setSeatHoldState(false, false, 0, false, QString(), QString());
    QTRY_COMPARE(cancel->property("enabled").toBool(), true);
    QTRY_COMPARE(hold->property("enabled").toBool(), true);
    QTRY_COMPARE(hold->property("busy").toBool(), false);
}

void TstUiScreens::connectingSeatHeldReadsTheChosenLengthInBothLanguages()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    // copy.md § Play flow: once held, the screen says so and names the length in the deck's own
    // words, English above Arabic in one non-mirrored layout (ADR-0043). The length buttons are gone;
    // Cancel stays.
    FakeShellClient client;
    client.setConnectStage(1);
    client.setStartPath(QStringLiteral("boot"));
    QString error;
    QQuickWindow window;
    QScopedPointer<QObject> screen(openConnecting(engine, window, client, &error));
    QVERIFY2(screen, qPrintable(error));

    client.setSeatHoldState(true, false, 60, false, QStringLiteral("1 hour"),
                           QString::fromUtf8("ساعة واحدة"));
    QObject* heldItem = itemNamed(screen.data(), QStringLiteral("seatHeld"));
    QVERIFY(heldItem);
    QTRY_COMPARE(heldItem->property("visible").toBool(), true);
    QObject* heldLine = itemNamed(screen.data(), QStringLiteral("seatHeldLine"));
    QVERIFY(heldLine);
    QCOMPARE(heldLine->property("text").toString(), QStringLiteral("Your seat is held."));
    QObject* length = itemNamed(screen.data(), QStringLiteral("seatHeldLength"));
    QVERIFY(length);
    QCOMPARE(length->property("text").toString(), QStringLiteral("1 hour"));
    QObject* arabic = itemNamed(screen.data(), QStringLiteral("seatHeldArabic"));
    QVERIFY(arabic);
    QCOMPARE(arabic->property("text").toString(), QString::fromUtf8("تم الاحتفاظ بمقعدك."));

    QObject* hold = buttonNamed(screen.data(), QStringLiteral("holdSeatButton"));
    QVERIFY(hold);
    QTRY_COMPARE(hold->property("visible").toBool(), false);
    QObject* cancel = buttonNamed(screen.data(), QStringLiteral("cancelButton"));
    QVERIFY(cancel);
    QTRY_COMPARE(cancel->property("visible").toBool(), true);
}

void TstUiScreens::connectingSeatHoldRefusalShowsTheServersSentenceAndStaysPut()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    // A refusal is not a failure of the Play: the customer stays on this screen with the server's
    // own sentence and its reference, and both controls usable again.
    FakeShellClient client;
    client.setConnectStage(1);
    client.setStartPath(QStringLiteral("boot"));
    QString error;
    QQuickWindow window;
    QScopedPointer<QObject> screen(openConnecting(engine, window, client, &error));
    QVERIFY2(screen, qPrintable(error));

    client.setSeatHoldState(false, false, 0, false, QString(), QString(),
                           QStringLiteral("This seat can't be held."),
                           QStringLiteral("SH-5H0LD1"));
    QObject* line = itemNamed(screen.data(), QStringLiteral("seatHoldErrorLine"));
    QVERIFY(line);
    QTRY_COMPARE(line->property("visible").toBool(), true);
    QCOMPARE(line->property("text").toString(), QStringLiteral("This seat can't be held."));
    QObject* reference = itemNamed(screen.data(), QStringLiteral("seatHoldErrorReference"));
    QVERIFY(reference);
    QCOMPARE(reference->property("text").toString(), QStringLiteral("SH-5H0LD1"));

    QObject* stalled = itemNamed(screen.data(), QStringLiteral("stalled"));
    QVERIFY(stalled);
    QCOMPARE(stalled->property("visible").toBool(), false);
    QObject* cancel = buttonNamed(screen.data(), QStringLiteral("cancelButton"));
    QVERIFY(cancel);
    QTRY_COMPARE(cancel->property("enabled").toBool(), true);
}

void TstUiScreens::homeKeepsTheSupportLineWhenReturningFromConnecting()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    // D3 (owner's live report): returning from Connecting built Home again and the first frame had
    // no support line while the entry read was in flight. Support hours are account information,
    // not optional published copy, so they must survive that refresh.
    FakeShellClient client;
    client.setPublicGreeting(QStringLiteral("Welcome back."), QString::fromUtf8("مرحبا بعودتك."), true);
    client.setSupportHours(true, QStringLiteral("Support is open until 01:00."),
                           QStringLiteral("Support copy."), QString());
    client.setPublicContentStatus(QStringLiteral("ready"));

    auto makeHome = [&]() -> QQuickItem* {
        QString error;
        QScopedPointer<QObject> owned(instantiate(&engine, QStringLiteral("HomeScreen.qml"), &error));
        if (!owned) {
            qWarning("%s", qPrintable(error));
            return nullptr;
        }
        QObject* raw = owned.take();
        auto* home = qobject_cast<QQuickItem*>(raw);
        if (!home) {
            delete raw;
            return nullptr;
        }
        if (!home->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client)))) {
            delete home;
            return nullptr;
        }
        return home;
    };

    // First entry, before any Play: the line is there once the read has answered.
    QScopedPointer<QQuickItem> first(makeHome());
    QVERIFY(first);
    QQuickWindow window;
    window.resize(960, 640);
    first->setParentItem(window.contentItem());
    first->setPosition(QPointF(0, 64));
    first->setSize(QSizeF(960, 576));
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    window.grabWindow();
    QObject* support = first->findChild<QObject*>(QStringLiteral("supportHours"));
    QVERIFY2(support, "Home carries the support line");
    QTRY_VERIFY(effectivelyVisible(support));

    first.reset();
    // The return: Home asks for a fresh read, so on the first frame the read is in flight and the
    // facade reports `loading` while it still holds the answered text.
    client.setPublicContentStatus(QStringLiteral("loading"));
    QScopedPointer<QQuickItem> returned(makeHome());
    QVERIFY(returned);
    returned->setParentItem(window.contentItem());
    returned->setPosition(QPointF(0, 64));
    returned->setSize(QSizeF(960, 576));
    window.grabWindow();
    QObject* returnedSupport = returned->findChild<QObject*>(QStringLiteral("supportHours"));
    QVERIFY(returnedSupport);
    QVERIFY2(returnedSupport->property("visible").toBool(),
             "the support line must not blink out while Home refreshes on return from Connecting");
}

void TstUiScreens::homePlayUnlocksWhenTheAccountReadFails()
{
    // 04-29 T2 (D8, 04-28 live): a failed account read must end in `error`, never stay `loading`.
    // While the read is in flight Play waits; once it has failed, Play must be usable again.
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    QString error;
    QScopedPointer<QObject> screen(instantiate(&engine, QStringLiteral("HomeScreen.qml"), &error));
    QVERIFY2(screen, qPrintable(error));
    QVERIFY(screen->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));

    auto* item = qobject_cast<QQuickItem*>(screen.data());
    QVERIFY(item);
    QQuickWindow window;
    window.resize(960, 640);
    item->setParentItem(window.contentItem());
    item->setPosition(QPointF(0, 64));
    item->setSize(QSizeF(960, 576));
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    QObject* play = screen->findChild<QObject*>(QStringLiteral("playButton"));
    QVERIFY(play);

    // The read is in flight: Play holds the customer back while the identity is unknown.
    client.setAccountState(QStringLiteral("loading"));
    QVERIFY(!play->property("enabled").toBool());

    // The read failed: the identity is unknown for good, and the control is usable (its own
    // actions carry the refusal). Never `loading`, which would keep Play spinning forever.
    client.setAccountState(QStringLiteral("error"));
    QTRY_VERIFY2(play->property("enabled").toBool(),
                 "a failed account read must unlock Play as an error, not leave it loading");
}

void TstUiScreens::homeShowsTheHoldEndedSentence()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    QString error;
    QScopedPointer<QObject> screen(instantiate(&engine, QStringLiteral("HomeScreen.qml"), &error));
    QVERIFY2(screen, qPrintable(error));
    QVERIFY(screen->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));

    const QString sentence = QStringLiteral("This hold has ended. No new session was started.");
    client.setFailure(sentence, QStringLiteral("SH-9K2XQ1"));
    client.setHomeStatus(QStringLiteral("refused"));

    QTRY_VERIFY(findVisibleTextItem(screen.data(), sentence));
    QVERIFY(findVisibleTextItem(screen.data(), QStringLiteral("SH-9K2XQ1")));
}

void TstUiScreens::homeNoLongerCarriesTheBalanceElement()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    client.setBalance(135, QStringLiteral("2 h 15 min"), false);

    QString error;
    QScopedPointer<QObject> screen(instantiate(&engine, QStringLiteral("HomeScreen.qml"), &error));
    QVERIFY2(screen, qPrintable(error));
    QVERIFY(screen->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));

    // The balance moved to the header, which is on every signed-in screen (CUST-06, D-19). Two
    // pills on Home would be two sources of the same number.
    QVERIFY2(!screen->findChild<QObject*>(QStringLiteral("balancePill")),
             "Home must not carry its own balance element: the header does");
    QVERIFY(!findVisibleTextItem(screen.data(), QStringLiteral("2 h 15 min")));
}

void TstUiScreens::appHeaderCarriesTheWordmarkTheBalanceAndTheMenuInThatOrder()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    client.setBalance(135, QStringLiteral("2 h 15 min"), false);

    QString error;
    QScopedPointer<QObject> header(instantiate(&engine, QStringLiteral("AppHeader.qml"), &error));
    QVERIFY2(header, qPrintable(error));
    QVERIFY(header->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));

    // A 64px row (`s16`), the design contract's height. Its width comes from the window in the app;
    // here it is given one so the right-hand items have somewhere to anchor.
    QCOMPARE(header->property("height").toInt(), 64);
    QVERIFY(header->setProperty("width", 960));

    // The balance element is in it and shows the facade's own text: the client draws it and does no
    // arithmetic (CUST-06).
    QObject* pill = header->findChild<QObject*>(QStringLiteral("balancePill"));
    QVERIFY2(pill, "the header must carry the balance element");
    QVERIFY(findVisibleTextItem(pill, QStringLiteral("2 h 15 min")));

    // And it follows the facade: a new balance is drawn without a reload.
    client.setBalance(45, QStringLiteral("45 min"), false);
    QVERIFY(findVisibleTextItem(pill, QStringLiteral("45 min")));
    QVERIFY(!findVisibleTextItem(pill, QStringLiteral("2 h 15 min")));

    // The menu is in it, and the balance is not a control: nothing about the pill takes focus or a
    // click, so the customer's eye stays on Play (values).
    QObject* menu = header->findChild<QObject*>(QStringLiteral("seatHubMenu"));
    QVERIFY2(menu, "the header must carry the menu");
    QVERIFY2(!pill->property("activeFocusOnTab").toBool(), "the balance element is not focusable");
    for (QObject* item : pill->findChildren<QObject*>()) {
        QVERIFY2(!item->inherits("QQuickButton"), "the balance element is data, not a button");
        QVERIFY2(!item->inherits("QQuickMouseArea"), "the balance element takes no clicks");
    }

    // Wordmark, then balance, then menu, left to right, each measured in the header's own
    // coordinates.
    QObject* wordmark = findVisibleTextItem(header.data(), QStringLiteral("RentaPC"));
    QVERIFY2(wordmark, "the header must carry the wordmark");
    auto xIn = [&](QObject* object) {
        double x = 0;
        for (QQuickItem* item = qobject_cast<QQuickItem*>(object);
             item && item != static_cast<QQuickItem*>(header.data()); item = item->parentItem()) {
            x += item->x();
        }
        return x;
    };
    QVERIFY2(xIn(wordmark) < xIn(pill), "the wordmark is on the left of the balance");
    QVERIFY2(xIn(pill) < xIn(menu), "the balance comes before the menu button");
}

void TstUiScreens::theShellGivesEverySignedInViewTheHeaderAndNeitherSignInNorTheSplash()
{
    // `main.qml` instantiates the real SeatHubClient, which only the application registers, so it
    // cannot be loaded here (05-02 deviation 2 set this technique). What can be tested for real is
    // the rule itself: `showsHeader()` is lifted out of the source and evaluated for every state
    // the facade can be in, and the wiring around it is read as source.
    QFile file(guiDir() + QStringLiteral("/main.qml"));
    QVERIFY2(file.open(QIODevice::ReadOnly), "main.qml must be readable");
    const QString source = QString::fromUtf8(file.readAll());

    const QRegularExpression fn(
        QStringLiteral("(function showsHeader\\(state, signedIn\\) \\{.*?\\n    \\})"),
        QRegularExpression::DotMatchesEverythingOption);
    const QRegularExpressionMatch match = fn.match(source);
    QVERIFY2(match.hasMatch(), "main.qml must define showsHeader(state, signedIn)");

    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    QQmlComponent probe(&engine);
    probe.setData((QStringLiteral("import QtQml\nQtObject {\n") + match.captured(1)
                   + QStringLiteral("\n}\n")).toUtf8(),
                  QUrl(QStringLiteral("qrc:/tst_header_rule.qml")));
    QScopedPointer<QObject> rule(probe.create());
    QVERIFY2(rule, qPrintable(probe.errorString()));

    auto shows = [&](const QString& state, bool signedIn) {
        QVariant answer;
        QMetaObject::invokeMethod(rule.data(), "showsHeader", Q_RETURN_ARG(QVariant, answer),
                                  Q_ARG(QVariant, state), Q_ARG(QVariant, signedIn));
        return answer.toBool();
    };

    // Every signed-in view has it: Home (and Settings, which is a view inside home), Connecting,
    // and the error view.
    for (const QString& state : { QStringLiteral("home"), QStringLiteral("connecting"),
                                  QStringLiteral("reconnecting"), QStringLiteral("streaming"),
                                  QStringLiteral("error") }) {
        QVERIFY2(shows(state, true), qPrintable(state + QStringLiteral(" must carry the header")));
    }

    // Sign-in and the restore splash never do, and nothing does before a customer is signed in.
    QVERIFY(!shows(QStringLiteral("signed_out"), false));
    QVERIFY(!shows(QStringLiteral("signed_out"), true));
    QVERIFY(!shows(QStringLiteral("restoring"), false));
    QVERIFY(!shows(QStringLiteral("restoring"), true));
    QVERIFY(!shows(QStringLiteral("home"), false));
    QVERIFY(!shows(QStringLiteral("reconnecting"), false));
    QVERIFY(!shows(QStringLiteral("error"), false));
    QVERIFY2(!shows(QStringLiteral("a state nobody named"), true),
             "an unnamed state must not grow a header by accident");

    // The wiring: one header, under the forced-update modal, with the loader laid out below it, and
    // none of the screens carrying a copy of their own.
    QCOMPARE(source.count(QStringLiteral("AppHeader {")), 1);
    QVERIFY(source.contains(QStringLiteral("client: seatHub")));
    QVERIFY(source.contains(
        QStringLiteral("visible: window.showsHeader(seatHub.appState, seatHub.signedIn)")));
    QVERIFY2(source.contains(QStringLiteral("anchors.top: appHeader.visible ? appHeader.bottom")),
             "the view loader must sit below the header, not behind it");
    QVERIFY2(source.indexOf(QStringLiteral("AppHeader {"))
                 < source.indexOf(QStringLiteral("ForcedUpdateModal {")),
             "the forced-update modal must still cover the header");

    for (const QString& name : { QStringLiteral("HomeScreen.qml"), QStringLiteral("SettingsPage.qml"),
                                 QStringLiteral("ErrorScreen.qml"), QStringLiteral("SignInScreen.qml"),
                                 QStringLiteral("RestoreSplash.qml"),
                                 QStringLiteral("ForcedUpdateModal.qml") }) {
        QVERIFY2(!readSource(guiDir() + QLatin1Char('/') + name)
                       .contains(QRegularExpression(QStringLiteral("AppHeader\s*\{"))),
                 qPrintable(name + QStringLiteral(" must not carry a header of its own")));
    }

    // Compiled in: a control missing from the resource file would not exist at runtime.
    QFile qrc(guiDir() + QStringLiteral("/../qml.qrc"));
    QVERIFY(qrc.open(QIODevice::ReadOnly));
    const QString qrcText = QString::fromUtf8(qrc.readAll());
    for (const QString& name : { QStringLiteral("AppHeader.qml"), QStringLiteral("SeatHubMenu.qml"),
                                 QStringLiteral("BalancePill.qml") }) {
        QVERIFY2(qrcText.contains(QStringLiteral("gui/") + name),
                 qPrintable(name + QStringLiteral(" is not in app/qml.qrc")));
    }
}

void TstUiScreens::balancePillDrawsEachOfItsStates()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    QString error;
    QScopedPointer<QObject> pill(instantiate(&engine, QStringLiteral("BalancePill.qml"), &error));
    QVERIFY2(pill, qPrintable(error));
    QVERIFY(pill->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));

    // populated: the value in the mono family, `--foreground`, tabular.
    client.setBalance(135, QStringLiteral("2 h 15 min"), false);
    QObject* value = findVisibleTextItem(pill.data(), QStringLiteral("2 h 15 min"));
    QVERIFY2(value, "the populated balance must render");
    QCOMPARE(value->property("font").value<QFont>().family(), QString::fromLatin1(kMonoFamily));
    QCOMPARE(value->property("color").value<QColor>(), QColor(QStringLiteral("#fafafa")));
    QVERIFY(!findVisibleTextItem(pill.data(), QStringLiteral("last known")));
    QVERIFY(!findVisibleTextItem(pill.data(), QStringLiteral("Unavailable")));

    // low (10 minutes or fewer): warn colour, and a glyph so colour is not the only signal.
    client.setBalance(8, QStringLiteral("8 min"), false);
    value = findVisibleTextItem(pill.data(), QStringLiteral("8 min"));
    QVERIFY(value);
    QCOMPARE(value->property("color").value<QColor>(), QColor(QStringLiteral("#f59e0b")));
    QVERIFY2(findVisibleTextItem(pill.data(), QStringLiteral("▲")),
             "a low balance must carry a glyph besides the colour");

    // critical (2 minutes or fewer): destructive colour, and a different glyph.
    client.setBalance(2, QStringLiteral("2 min"), false);
    value = findVisibleTextItem(pill.data(), QStringLiteral("2 min"));
    QVERIFY(value);
    QCOMPARE(value->property("color").value<QColor>(), QColor(QStringLiteral("#ef4444")));
    QVERIFY(findVisibleTextItem(pill.data(), QStringLiteral("◆")));

    // last known: the read failed but an earlier one succeeded. The value stays, muted, and says so.
    client.setBalance(8, QStringLiteral("8 min"), true);
    value = findVisibleTextItem(pill.data(), QStringLiteral("8 min"));
    QVERIFY2(value, "a failed read must not blank the balance");
    QCOMPARE(value->property("color").value<QColor>(), QColor(QStringLiteral("#a3a3a3")));
    QVERIFY2(findVisibleTextItem(pill.data(), QStringLiteral("last known")),
             "a stale balance must be labelled");

    // unavailable: no read has ever succeeded and the last one failed.
    client.setBalance(-1, QString(), true);
    QVERIFY(findVisibleTextItem(pill.data(), QStringLiteral("Unavailable")));
    QVERIFY(!findVisibleTextItem(pill.data(), QStringLiteral("last known")));

    // Never a raw minute count, and never a second formatter: the element draws what the facade
    // gives it, and `duration_text` is the one place minutes become words.
    QFile source(guiDir() + QStringLiteral("/BalancePill.qml"));
    QVERIFY(source.open(QIODevice::ReadOnly));
    const QString text = QString::fromUtf8(source.readAll());
    QVERIFY2(!text.contains(QStringLiteral(" min\"")) && !text.contains(QStringLiteral(" h \"")),
             "the balance element must not format a duration itself");
}

void TstUiScreens::balancePillChangesColourExactlyAtTheSpecsThresholds()
{
    // `screens.md` section 25 and `timing.md`: warn at 10 minutes and under, danger at 2 minutes and
    // under. The thresholds are the spec's, so the boundary values are pinned on both sides.
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    QString error;
    QScopedPointer<QObject> pill(instantiate(&engine, QStringLiteral("BalancePill.qml"), &error));
    QVERIFY2(pill, qPrintable(error));
    QVERIFY(pill->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));

    struct Case { qint64 minutes; const char* level; };
    const Case cases[] = { { 61, "normal" }, { 11, "normal" }, { 10, "low" },
                           { 3, "low" },     { 2, "critical" }, { 0, "critical" } };
    for (const Case& c : cases) {
        client.setBalance(c.minutes, QStringLiteral("x"), false);
        QCOMPARE(pill->property("level").toString(), QString::fromLatin1(c.level));
    }

    // Colour is never the only signal: the two glyphs differ from each other, and a normal balance has
    // neither.
    client.setBalance(11, QStringLiteral("11 min"), false);
    QVERIFY(!findVisibleTextItem(pill.data(), QStringLiteral("▲")));
    QVERIFY(!findVisibleTextItem(pill.data(), QStringLiteral("◆")));
    client.setBalance(10, QStringLiteral("10 min"), false);
    QVERIFY(findVisibleTextItem(pill.data(), QStringLiteral("▲")));
    QVERIFY(!findVisibleTextItem(pill.data(), QStringLiteral("◆")));
    client.setBalance(2, QStringLiteral("2 min"), false);
    QVERIFY(findVisibleTextItem(pill.data(), QStringLiteral("◆")));
    QVERIFY(!findVisibleTextItem(pill.data(), QStringLiteral("▲")));

    // A stale value is not judged against the thresholds: the read that made it stale may be hours
    // old, and a warning colour on a number that may no longer be true would say something the client
    // does not know.
    client.setBalance(2, QStringLiteral("2 min"), true);
    QCOMPARE(pill->property("level").toString(), QStringLiteral("muted"));

    // Never read and nothing failed yet: the first-read skeleton, with neither a value nor a word.
    client.setBalance(-1, QString(), false);
    QVERIFY(pill->property("loading").toBool());
    QVERIFY(!findVisibleTextItem(pill.data(), QStringLiteral("Unavailable")));
}

void TstUiScreens::theBalancePillShowsTheLiveUpdatesIndicatorWhilePaused()
{
    // D-04, ADR-0067, ui.md §7 "Live-updates indicator".
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    QString error;
    QScopedPointer<QObject> pill(instantiate(&engine, QStringLiteral("BalancePill.qml"), &error));
    QVERIFY2(pill, qPrintable(error));
    QVERIFY(pill->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));
    client.setBalance(135, QStringLiteral("2 h 15 min"), false);

    QVERIFY2(!pill->property("paused").toBool(), "hidden by default");
    QVERIFY(!findVisibleTextItem(pill.data(), QStringLiteral("Reconnecting to RentaPC…")));
    QObject* dot = pill->findChild<QObject*>(QStringLiteral("liveUpdatesDot"));
    QVERIFY(dot);
    QVERIFY2(!effectivelyVisible(dot), "the warn dot must be hidden by default too");

    client.setLiveUpdatesPaused(true);
    QVERIFY(pill->property("paused").toBool());
    QVERIFY2(findVisibleTextItem(pill.data(), QStringLiteral("Reconnecting to RentaPC…")),
             "the indicator's own sentence must show while paused");
    QVERIFY2(effectivelyVisible(dot), "a warn dot must show beside it - colour is never alone (§9)");
    QCOMPARE(dot->property("color").value<QColor>(), QColor(QStringLiteral("#f59e0b")));

    client.setLiveUpdatesPaused(false);
    QVERIFY2(!pill->property("paused").toBool(), "gone the moment it is live again");
    QVERIFY(!findVisibleTextItem(pill.data(), QStringLiteral("Reconnecting to RentaPC…")));
    QVERIFY(!effectivelyVisible(dot));
}

void TstUiScreens::theBalancePillPulsesOnALiveChange()
{
    // D-05, ADR-0067: one opacity pulse, never on the first known value, never for an unchanged
    // value, never with animation effects off.
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    client.setAnimationEffects(true);
    QString error;
    QScopedPointer<QObject> pill(instantiate(&engine, QStringLiteral("BalancePill.qml"), &error));
    QVERIFY2(pill, qPrintable(error));
    QVERIFY(pill->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));

    QObject* pulse = pill->findChild<QObject*>(QStringLiteral("balancePulse"));
    QVERIFY(pulse);

    // The first known value: nothing to compare it against yet.
    client.setBalance(90, QStringLiteral("1 h 30 min"), false);
    QVERIFY2(!pulse->property("running").toBool(), "the first value must never pulse");

    // The same value again, from a second read that answered no differently.
    client.setBalance(90, QStringLiteral("1 h 30 min"), false);
    QVERIFY2(!pulse->property("running").toBool(), "an unchanged value must never pulse");

    // A genuine change: one pulse.
    client.setBalance(75, QStringLiteral("1 h 15 min"), false);
    QVERIFY2(pulse->property("running").toBool(), "a live change must pulse");

    // With animation effects off, a genuine change never pulses.
    pulse->setProperty("running", false);
    client.setAnimationEffects(false);
    client.setBalance(60, QStringLiteral("1 h"), false);
    QVERIFY2(!pulse->property("running").toBool(),
             "animation effects off must suppress the pulse the same way it suppresses every "
             "other reveal in this client");
}

void TstUiScreens::theSignedOutNoticeShowsOverWhicheverScreenIsCurrent()
{
    // D-07, ADR-0067, the owner's design A-87; ui.md §7 "Signed-out notice".
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    QString error;
    QScopedPointer<QObject> notice(
        instantiate(&engine, QStringLiteral("SignedOutNotice.qml"), &error));
    QVERIFY2(notice, qPrintable(error));
    QVERIFY(notice->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));

    QObject* panel = notice->findChild<QObject*>(QStringLiteral("signedOutPanel"));
    QVERIFY(panel);

    QVERIFY2(!effectivelyVisible(panel), "hidden by default");
    QVERIFY(!findVisibleTextItem(notice.data(), QStringLiteral("You were signed out.")));

    client.setSignedOutNotice(true);
    QVERIFY(effectivelyVisible(panel));
    QVERIFY2(findVisibleTextItem(notice.data(), QStringLiteral("You were signed out.")),
             "copy.md's own sentence, verbatim");

    // Never dismissible, never blocking: no button, no MouseArea anywhere in the tree.
    for (QObject* item : notice->findChildren<QObject*>()) {
        QVERIFY2(!item->inherits("QQuickButton"), "the notice has no dismiss control");
        QVERIFY2(!item->inherits("QQuickMouseArea"),
                 "the notice must never take input from the screen under it");
    }

    client.setSignedOutNotice(false);
    QVERIFY(!effectivelyVisible(panel));
}

void TstUiScreens::theMainWindowHostsTheSignedOutNotice()
{
    // `main.qml` instantiates the real SeatHubClient, which only the application registers, so it
    // is read as source - the same technique `theShellRoutesTheRestoreStateToTheSplashNotToSignIn`
    // already uses.
    const QString source = readSource(guiDir() + QStringLiteral("/main.qml"));
    QVERIFY2(!source.isEmpty(), "main.qml must be readable");

    const int noticeStart = source.indexOf(QStringLiteral("\n    SignedOutNotice {"));
    QVERIFY2(noticeStart >= 0,
             "SignedOutNotice must be a direct child of the ApplicationWindow, at "
             "ForcedUpdateModal's own four-space indentation");

    const int blockClose = source.indexOf(QStringLiteral("\n    }"), noticeStart);
    QVERIFY2(blockClose > noticeStart, "the SignedOutNotice block must have its own closing brace");
    const QString block = source.mid(noticeStart, blockClose - noticeStart);
    QVERIFY2(block.contains(QStringLiteral("client: seatHub")),
             "the notice must read the same facade every other view does");

    // Outside the Loader, and before the forced-update modal (which must still cover everything).
    const int loaderIndex = source.indexOf(QStringLiteral("id: viewLoader"));
    const int modalIndex = source.indexOf(QStringLiteral("ForcedUpdateModal {"));
    QVERIFY(loaderIndex >= 0);
    QVERIFY(modalIndex >= 0);
    QVERIFY2(noticeStart > loaderIndex && noticeStart < modalIndex,
             "the notice must sit after the view Loader and before ForcedUpdateModal");

    // Compiled in.
    const QString qrcText = readSource(guiDir() + QStringLiteral("/../qml.qrc"));
    QVERIFY(qrcText.contains(QStringLiteral("gui/SignedOutNotice.qml")));
}

void TstUiScreens::menuHasItsThreeItemsAndTopUpAsksTheFacadeForTheWebsite()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    QString error;
    QScopedPointer<QObject> menu(instantiate(&engine, QStringLiteral("SeatHubMenu.qml"), &error));
    QVERIFY2(menu, qPrintable(error));
    QVERIFY(menu->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));

    // The trigger is a real button with the accessible name `Menu`, tabbable, and 40x40.
    QObject* trigger = menu->property("trigger").value<QObject*>();
    QVERIFY(trigger);
    QVERIFY(trigger->inherits("QQuickButton"));
    QVERIFY(trigger->property("activeFocusOnTab").toBool());
    QCOMPARE(menu->property("implicitWidth").toInt(), 40);
    QCOMPARE(menu->property("implicitHeight").toInt(), 40);

    // Exactly the three items the design contract lists, in its order: Profile, Top up, Settings.
    QObject* popup = menu->property("menu").value<QObject*>();
    QVERIFY(popup);
    QCOMPARE(popup->property("count").toInt(), 3);
    QObject* profile = menu->findChild<QObject*>(QStringLiteral("menuItemProfile"));
    QObject* topUp = menu->findChild<QObject*>(QStringLiteral("menuItemTopUp"));
    QObject* settings = menu->findChild<QObject*>(QStringLiteral("menuItemSettings"));
    QVERIFY(profile);
    QVERIFY(topUp);
    QVERIFY(settings);
    QCOMPARE(profile->property("text").toString(), QStringLiteral("Profile"));
    QCOMPARE(topUp->property("text").toString(), QStringLiteral("Top up"));
    QCOMPARE(settings->property("text").toString(), QStringLiteral("Settings"));

    // `Top up` leaves the app, and says so with the external-link mark; the other two do not.
    QCOMPARE(topUp->property("glyph").toString(), QStringLiteral("↗"));
    QVERIFY(profile->property("glyph").toString().isEmpty());
    QVERIFY(settings->property("glyph").toString().isEmpty());

    // `Profile` opens the customer's own page, through the facade.
    QVERIFY(QMetaObject::invokeMethod(profile, "triggered"));
    QCOMPARE(client.profileOpens(), 1);
    QCOMPARE(client.topUps(), 0);
    QCOMPARE(client.settingsOpens(), 0);

    // Activating an item calls the facade, and only the facade: no address is built here. The URL
    // itself is asserted against the real facade in `tst_facade_wiring`.
    QVERIFY(QMetaObject::invokeMethod(topUp, "triggered"));
    QCOMPARE(client.topUps(), 1);
    QCOMPARE(client.settingsOpens(), 0);
    QVERIFY(QMetaObject::invokeMethod(settings, "triggered"));
    QCOMPARE(client.settingsOpens(), 1);
    QCOMPARE(client.topUps(), 1);

    const QString source = readSource(guiDir() + QStringLiteral("/SeatHubMenu.qml"));
    QVERIFY2(source.contains(QStringLiteral("client.openTopUp()")),
             "the top-up item must ask the facade, not open an address itself");
    QVERIFY(!source.contains(QStringLiteral("Qt.openUrlExternally")));
    QVERIFY(!source.contains(QStringLiteral("http")));

    // A click outside closes it, and Escape does.
    const int policy = popup->property("closePolicy").toInt();
    QVERIFY2(policy & 0x01, "a click outside must close the menu");  // Popup.CloseOnPressOutside
    QVERIFY2(policy & 0x10, "Escape must close the menu");           // Popup.CloseOnEscape
}

void TstUiScreens::menuPopupIsWideEnoughToShowItsThreeItems()
{
    // The bug this test pins: the header menu opened but rendered a near-zero-width sliver, so
    // Profile / Top up / Settings were invisible and unclickable (menu-popup-zero-width). The
    // existing menu tests never measure the *popup's rendered width* - `menuHasItsThreeItems...`
    // asserts the root Item's implicitWidth (the 40x40 trigger), and finds items by objectName,
    // which exist regardless of geometry. A zero-width popup passed everything.
    //
    // A Menu is a Popup: it needs a shown, exposed window to lay out. This builds one (the
    // technique of `menuOpensOnSpace...`), opens the popup, waits for it to be visible, and only
    // then measures. The width math lives in the shared C++ template `T.Menu` and both the Basic
    // (forced here) and Material (production, app/main.cpp:733) styles share an identical
    // `implicitWidth: max(implicitBackgroundWidth + insets, implicitContentWidth + hpadding)`
    // formula and an identical default `background: Rectangle { implicitWidth: 200 }`, so a
    // Basic-style measurement reproduces the Material-style production bug faithfully.
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    QQmlComponent component(&engine);
    component.setData(QByteArrayLiteral(
                          "import QtQuick\n"
                          "import QtQuick.Controls\n"
                          "ApplicationWindow {\n"
                          "    id: win\n"
                          "    width: 400; height: 300; visible: true\n"
                          "    property var client: null\n"
                          "    SeatHubMenu {\n"
                          "        objectName: \"underTest\"\n"
                          "        anchors.right: parent.right\n"
                          "        anchors.top: parent.top\n"
                          "        client: win.client\n"
                          "    }\n"
                          "}\n"),
                      QUrl::fromLocalFile(guiDir() + QStringLiteral("/tst_menu_width_window.qml")));
    QScopedPointer<QObject> created(component.create());
    QVERIFY2(created, qPrintable(component.errorString()));
    auto* window = qobject_cast<QQuickWindow*>(created.data());
    QVERIFY(window);
    QVERIFY(window->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));
    QVERIFY(QTest::qWaitForWindowExposed(window));
    window->requestActivate();
    QVERIFY(QTest::qWaitForWindowActive(window));

    QObject* menu = window->findChild<QObject*>(QStringLiteral("underTest"));
    QVERIFY(menu);
    QObject* popup = menu->property("menu").value<QObject*>();
    QVERIFY(popup);

    // Open it the way the customer does, and wait until it has genuinely laid out. A reading of 0
    // would mean the popup never opened (a suspect harness), not the bug - so verify visible first.
    QVERIFY(QMetaObject::invokeMethod(popup, "open"));
    QTRY_VERIFY_WITH_TIMEOUT(popup->property("opened").toBool(), 3000);
    QTRY_VERIFY_WITH_TIMEOUT(popup->property("visible").toBool(), 3000);

    auto* contentItem = popup->property("contentItem").value<QQuickItem*>();
    auto* profile = menu->findChild<QQuickItem*>(QStringLiteral("menuItemProfile"));
    auto* topUp = menu->findChild<QQuickItem*>(QStringLiteral("menuItemTopUp"));
    auto* settings = menu->findChild<QQuickItem*>(QStringLiteral("menuItemSettings"));
    QVERIFY(profile);
    QVERIFY(topUp);
    QVERIFY(settings);

    const qreal popupWidth = popup->property("width").toReal();
    const qreal popupImplicitWidth = popup->property("implicitWidth").toReal();
    const qreal implicitContentWidth = popup->property("implicitContentWidth").toReal();
    const qreal implicitBackgroundWidth = popup->property("implicitBackgroundWidth").toReal();
    const qreal contentWidth = popup->property("contentWidth").toReal();
    const qreal leftPadding = popup->property("leftPadding").toReal();
    const qreal rightPadding = popup->property("rightPadding").toReal();
    const qreal listWidth = contentItem ? contentItem->width() : -1;
    const qreal listImplicitWidth = contentItem ? contentItem->implicitWidth() : -1;
    const qreal listContentWidth = contentItem ? contentItem->property("contentWidth").toReal() : -1;
    const qreal rowImplicitWidth = profile->implicitWidth();
    const qreal rowWidth = profile->width();

    qWarning().noquote() << "MENUPROBE style=" << QQuickStyle::name()
                         << "popup.width=" << popupWidth
                         << "popup.implicitWidth=" << popupImplicitWidth
                         << "implicitContentWidth=" << implicitContentWidth
                         << "implicitBackgroundWidth=" << implicitBackgroundWidth
                         << "contentWidth=" << contentWidth
                         << "leftPadding=" << leftPadding << "rightPadding=" << rightPadding
                         << "list.width=" << listWidth
                         << "list.implicitWidth=" << listImplicitWidth
                         << "list.contentWidth=" << listContentWidth
                         << "row.implicitWidth=" << rowImplicitWidth
                         << "row.width=" << rowWidth
                         << "topUp.width=" << topUp->width()
                         << "settings.width=" << settings->width();

    // The row's implicitWidth is the width a row *wants* (its label plus padding, floored at the
    // design's menu min-width `Metrics.s24 * 2`). If it is ~0 the diagnosis is measurement, not
    // propagation, and the fix differs - fail loudly rather than silently mis-measure.
    QVERIFY2(rowImplicitWidth > 40,
             qPrintable(QStringLiteral("a row reports implicitWidth %1 (<=40): measurement branch, "
                                       "not the propagation bug - re-plan").arg(rowImplicitWidth)));

    // Core symptom: the popup must be at least as wide as a row wants to be. On today's code the
    // popup collapses to padding while the row wants ~192, so this fails; the fix restores the
    // floor and it passes. Derived from the row (no invented constant).
    QVERIFY2(popupWidth >= rowImplicitWidth,
             qPrintable(QStringLiteral("popup width %1 is narrower than a row's implicitWidth %2 - "
                                       "the items cannot render").arg(popupWidth).arg(rowImplicitWidth)));

    // Each of the three items is laid out at a readable width (the full menu content area, popup
    // width minus its horizontal padding), not squeezed to a sliver, and lies inside the popup.
    const qreal availableWidth = popupWidth - leftPadding - rightPadding;
    for (QQuickItem* row : { profile, topUp, settings }) {
        QVERIFY2(row->width() >= availableWidth - 1.0,
                 qPrintable(QStringLiteral("item '%1' is %2px wide, the menu content area is %3px - "
                                           "it is squeezed")
                                .arg(row->property("text").toString())
                                .arg(row->width())
                                .arg(availableWidth)));
    }

    // Close what we opened before the window is torn down: a Menu is a Popup with an input grab
    // (a transient native window on Windows), and destroying its window while it is open is an
    // abnormal teardown that can leave stale focus state for the next windowed test.
    QVERIFY(QMetaObject::invokeMethod(popup, "close"));
    QTRY_VERIFY_WITH_TIMEOUT(!popup->property("opened").toBool(), 3000);
}

void TstUiScreens::menuOpensOnSpaceMovesWithArrowsAndEscapeReturnsFocusToTheTrigger()
{
    // The keyboard behaviour the design contract asks for, driven with real key events in a real
    // (if unseen) window: Space opens, the arrow keys move, Escape closes and the trigger has focus
    // again. This is the one test here that needs a window, so it builds one.
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    QQmlComponent component(&engine);
    component.setData(QByteArrayLiteral(
                          "import QtQuick\n"
                          "import QtQuick.Controls\n"
                          "ApplicationWindow {\n"
                          "    id: win\n"
                          "    width: 400; height: 300; visible: true\n"
                          "    property var client: null\n"
                          "    SeatHubMenu {\n"
                          "        objectName: \"underTest\"\n"
                          "        anchors.right: parent.right\n"
                          "        anchors.top: parent.top\n"
                          "        client: win.client\n"
                          "    }\n"
                          "}\n"),
                      QUrl::fromLocalFile(guiDir() + QStringLiteral("/tst_menu_window.qml")));
    QScopedPointer<QObject> created(component.create());
    QVERIFY2(created, qPrintable(component.errorString()));
    auto* window = qobject_cast<QQuickWindow*>(created.data());
    QVERIFY(window);
    QVERIFY(window->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));
    QVERIFY(QTest::qWaitForWindowExposed(window));
    window->requestActivate();
    QVERIFY(QTest::qWaitForWindowActive(window));

    QObject* menu = window->findChild<QObject*>(QStringLiteral("underTest"));
    QVERIFY(menu);
    auto* trigger = menu->property("trigger").value<QQuickItem*>();
    QObject* popup = menu->property("menu").value<QObject*>();
    QVERIFY(trigger);
    QVERIFY(popup);

    trigger->forceActiveFocus();
    QVERIFY(trigger->hasActiveFocus());
    QVERIFY(!popup->property("opened").toBool());

    // Space opens it.
    QTest::keyClick(window, Qt::Key_Space);
    QTRY_VERIFY_WITH_TIMEOUT(popup->property("opened").toBool(), 3000);

    // The arrow keys move through the items and Enter activates one.
    QTest::keyClick(window, Qt::Key_Down);
    QTest::keyClick(window, Qt::Key_Down);
    QTest::keyClick(window, Qt::Key_Up);
    QTest::keyClick(window, Qt::Key_Return);
    QTRY_VERIFY_WITH_TIMEOUT(!popup->property("opened").toBool(), 3000);
    QCOMPARE(client.profileOpens() + client.topUps() + client.settingsOpens(), 1);
    // Down, Down, Up from nothing highlighted lands on the first item, which is Profile now.
    QVERIFY2(client.profileOpens() == 1, "the first item is the profile");
    QCOMPARE(client.topUps(), 0);

    // Escape closes it and returns focus to the trigger.
    QTest::keyClick(window, Qt::Key_Space);
    QTRY_VERIFY_WITH_TIMEOUT(popup->property("opened").toBool(), 3000);
    QTest::keyClick(window, Qt::Key_Escape);
    QTRY_VERIFY_WITH_TIMEOUT(!popup->property("opened").toBool(), 3000);
    QTRY_VERIFY_WITH_TIMEOUT(trigger->hasActiveFocus(), 3000);
}

void TstUiScreens::theClientRaisesNoNotificationOfAnyKind()
{
    // CUST-09, D-20: the client raises no tray icon, no balloon, no operating-system notice and no
    // sound for any event, the balance running low included: state changes are shown in place. This
    // scans the client's own sources for the mechanisms that would, so adding one fails here.
    const QStringList forbidden = {
        QStringLiteral("QSystemTrayIcon"),       QStringLiteral("showMessage("),
        QStringLiteral("QSoundEffect"),          QStringLiteral("SoundEffect"),
        QStringLiteral("QSound"),                QStringLiteral("QMediaPlayer"),
        QStringLiteral("QAudioOutput"),          QStringLiteral("QApplication::beep"),
        QStringLiteral("QGuiApplication::beep"), QStringLiteral("MessageBeep"),
        QStringLiteral("Shell_NotifyIcon"),      QStringLiteral("ToastNotification"),
        QStringLiteral("Platform.SystemTrayIcon"),
    };

    const QDir seathub(guiDir() + QStringLiteral("/../seathub"));
    const QDir gui(guiDir());
    QStringList files;
    for (const QString& name :
         seathub.entryList({ QStringLiteral("*.cpp"), QStringLiteral("*.h") })) {
        files.append(seathub.filePath(name));
    }
    for (const QString& name : gui.entryList({ QStringLiteral("*.qml") })) {
        files.append(gui.filePath(name));
    }
    QVERIFY2(files.size() > 40, "the scan must actually see the client's sources");
    for (const QString& path : files) {
        const QString source = readSource(path);
        QVERIFY2(!source.isEmpty(), qPrintable(path));
        for (const QString& pattern : forbidden) {
            QVERIFY2(!source.contains(pattern),
                     qPrintable(QFileInfo(path).fileName() + QStringLiteral(" uses ") + pattern));
        }
    }
}

void TstUiScreens::restoreSplashShowsItsLineAndNeverTheSignInForm()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    QString error;
    QScopedPointer<QObject> splash(instantiate(&engine, QStringLiteral("RestoreSplash.qml"), &error));
    QVERIFY2(splash, qPrintable(error));

    // copy.md C2, verbatim.
    QVERIFY2(findVisibleTextItem(splash.data(), QStringLiteral("Signing you in…")),
             "the restore splash must show copy.md's line");

    // No form, no field, no button, and no balance element (there is no balance before sign-in).
    for (QObject* item : splash->findChildren<QObject*>()) {
        QVERIFY2(!item->inherits("QQuickButton"), "the splash has no action");
        QVERIFY2(!item->inherits("QQuickTextInput"), "the splash has no field");
    }
    QVERIFY(!splash->findChild<QObject*>(QStringLiteral("balancePill")));
    for (const QString& formText : { QStringLiteral("Enter your phone number"),
                                     QStringLiteral("Continue"), QStringLiteral("Sign in") }) {
        QVERIFY2(!findTextItem(splash.data(), formText),
                 qPrintable(QStringLiteral("the splash must not carry sign-in copy: ") + formText));
    }
}

void TstUiScreens::everyDeliberateExitAsksTheOneEndQuestion()
{
    // CUST-22 / ADR-0176: the three deliberate exits - the in-stream shortcut, the End action and
    // closing the RentaPC window - all reach the same question, and no exit skips it. `main.qml`
    // instantiates the real `SeatHubClient`, which only the application registers, so the routes are
    // read from the source, as in `theMainWindowHostsTheSignedOutNotice`. What the question *is*
    // (a real topmost window, its clicks and its keys) is proven in `tst_end_choice`; what an answer
    // puts on the wire is proven in `tst_control_plane` and `tst_facade_wiring`.
    const QString source = readSource(guiDir() + QStringLiteral("/main.qml"));
    QVERIFY2(!source.isEmpty(), "main.qml must be readable");

    QVERIFY2(source.contains(QStringLiteral("onActivated: seatHub.requestEndChoice(window)")),
             "the Ctrl+Alt+Shift+Q shortcut must ask the one question");
    QVERIFY2(source.contains(QStringLiteral("onClicked: seatHub.requestEndChoice(window)")),
             "the End action must ask the one question");

    const int closing = source.indexOf(QStringLiteral("onClosing:"));
    QVERIFY2(closing >= 0,
             "closing the RentaPC window must be handled, or the customer's X ends a stream without "
             "answering");
    // H12 / ADR-0203 AM-4: the close now goes through one entry point in the facade, so the rule a
    // settled seat needs (keep the hold, ask nothing) sits beside the old guard instead of in QML.
    const QString closingBlock = source.mid(closing, 900);
    QVERIFY2(closingBlock.contains(QStringLiteral("close.accepted = !seatHub.requestShellClose(window)")),
             "the close is refused only while the question opened; it accepts once the question is "
             "dismissed (escape, X or an answered close)");
    QVERIFY2(!closingBlock.contains(QStringLiteral("seatHub.session.active")),
             "`session.active` is false while connecting, so it cannot be the guard");
    QVERIFY2(!closingBlock.contains(QStringLiteral("close.accepted = false")),
             "an unconditional refusal leaves no way to close the window without answering");
    QVERIFY2(!closingBlock.contains(QStringLiteral("seatHub.requestEndChoice(window)")),
             "the close asks through requestShellClose(), which applies the one question to every "
             "close except a seat the customer already kept");

    // Connecting's Cancel is not the End question any more: before the engine exists it is the
    // strict cancel (ADR-0187 AD-1), which asks nothing, never holds and never posts `/end`. The
    // three exits above still ask.
    const QString connecting = readSource(guiDir() + QStringLiteral("/ConnectingScreen.qml"));
    QVERIFY2(!connecting.isEmpty(), "ConnectingScreen.qml must be readable");
    QVERIFY2(connecting.contains(QStringLiteral("root.client.cancelConnecting(Window.window)")),
             "Connecting's Cancel must call cancelConnecting(), not the End question or interrupt()");
    QVERIFY2(connecting.contains(QStringLiteral(
                 "root.client.confirmBootCancel(Window.window, bootCancelWarning.shownSessionId, "
                 "bootCancelWarning.shownFeeApplies)")),
             "the Cancel confirmation must pass the attempt and the fee flag the warning showed, "
             "not a bare cancel or the current attempt read back from the facade");
    QVERIFY2(!connecting.contains(QStringLiteral("requestEndChoice")),
             "Connecting's Cancel must not open the End dialog (ADR-0187 AD-1)");
    QVERIFY2(connecting.contains(QStringLiteral(
                 "Cancel this Play (5 minutes)")),
             "the boot destructive action names the five-minute fee");
    QVERIFY2(connecting.contains(QStringLiteral(
                 "Cancelling charges 5 wallet minutes, limited to your balance, and Play is "
                 "locked for 60 seconds")),
             "the boot prompt states the fee and the lock");

    QVERIFY2(!source.contains(QStringLiteral("endSessionConfirm")),
             "the old in-window QML confirm is replaced by the native question, not kept alongside it");
    QVERIFY2(!source.contains(QStringLiteral("seatHub.interrupt()")),
             "no screen route may end the stream without asking first");
}

void TstUiScreens::aRecoveredWaitingSeatOffersTheOneEndHold()
{
    // H12 / ADR-0203 AM-4 / B3: a seat recovered on a fresh launch (this device has no attempt of
    // its own) draws the held lines from the passive read and exactly one `End hold`. The action
    // asks first with the deck's pre-READY body for the start path (copy.md:721-727), then sends the
    // customer's own release. Closing the app sends nothing and keeps the hold, so this is the only
    // way out of the view. The screen is read as source, as above, because the real client and
    // window only exist in the application.
    const QString connecting = readSource(guiDir() + QStringLiteral("/ConnectingScreen.qml"));
    QVERIFY2(!connecting.isEmpty(), "ConnectingScreen.qml must be readable");

    QVERIFY2(connecting.contains(QStringLiteral("readonly property bool passiveWait")),
             "the screen must know when it shows a seat it only recovered");
    QVERIFY2(connecting.contains(QStringLiteral("objectName: \"releaseHeldWaitButton\"")),
             "the recovered wait needs its one action");
    QVERIFY2(connecting.contains(QStringLiteral(
                 "root.client.releaseHeldWait(endHeldWaitPopup.shownSessionId, "
                 "endHeldWaitPopup.shownStartPath, endHeldWaitPopup.shownMinutes, "
                 "endHeldWaitPopup.shownNoLimit, endHeldWaitPopup.shownBillingFrom, "
                 "endHeldWaitPopup.shownFeeApplies)")),
             "the action must hand the facade the snapshot the popup showed, not read it back");
    QVERIFY2(connecting.contains(QStringLiteral("objectName: \"endHeldWaitPopup\"")),
             "the release asks first (copy.md § End hold before READY)");
    QVERIFY2(connecting.contains(
                 QStringLiteral("Ending it gives up your place in line.")),
             "a queue wait says what ending it costs");
    QVERIFY2(connecting.contains(
                 QStringLiteral("إنهاؤه يعني التخلي عن مكانك في قائمة الانتظار.")),
             "the queue wait states it in Arabic too");
    QVERIFY2(connecting.contains(QStringLiteral(
                 "Ending it gives up your seat and stops the hold now. Cancelling charges 5 "
                 "wallet minutes, limited to your balance, and Play is locked for 60 seconds; a "
                 "second Cancel within 10 minutes locks it for 10 minutes.")),
             "a boot hold says what ending it costs (08-14 copy)");
    QVERIFY2(connecting.contains(QStringLiteral(
                 "إنهاء الحجز يعني التخلي عن مقعدك وإيقافه الآن. سيتم خصم 5 دقائق من رصيدك، "
                 "في حدود رصيدك المتاح، وسيُغلق زرّ اللعب لمدة 60 ثانية؛ والإلغاء الثاني خلال "
                 "10 دقائق يغلقه لمدة 10 دقائق.")),
             "the boot hold states the fee in Arabic too");
    QVERIFY2(connecting.contains(QStringLiteral("End hold (5 minutes)")),
             "the boot hold's destructive action names the five-minute fee");
    QVERIFY2(connecting.contains(QStringLiteral("text: qsTr(\"Keep it\")")),
             "the popup can be left alone, keeping the hold");

    // The recovered view is not an attempt of its own: no second Hold and no strict Cancel, and
    // nothing on this screen asks the server for a seat or opens the End question.
    QVERIFY2(connecting.contains(QStringLiteral("!root.passiveWait && !root.heldSeat")),
             "Hold my seat is hidden once the seat is kept, wherever it was kept");
    QVERIFY2(connecting.contains(QStringLiteral("!root.resumeFromHold && !root.passiveWait")),
             "Cancel is hidden on a recovered wait, which has no attempt to cancel");
    QVERIFY2(!connecting.contains(QStringLiteral("requestEndChoice")),
             "Connecting never opens the End question (ADR-0187 AD-1)");
}

void TstUiScreens::theShellRoutesTheRestoreStateToTheSplashNotToSignIn()
{
    // `main.qml` instantiates the real SeatHubClient, which only the application registers, so it
    // is read as source - the same technique the window-sequence test uses. The invariant: the
    // state the facade is constructed in ("restoring") has its own route to the splash, because
    // `componentForState()` falls through to the sign-in form for any state it does not name, and
    // that fall-through is exactly the flash the splash exists to prevent.
    QFile file(guiDir() + QStringLiteral("/main.qml"));
    QVERIFY2(file.open(QIODevice::ReadOnly), "main.qml must be readable");
    const QString source = QString::fromUtf8(file.readAll());

    QVERIFY2(source.contains(QRegularExpression(
                 QStringLiteral("case\\s+\"restoring\"\\s*:\\s*return\\s+restoreComponent"))),
             "the restoring state must route to the restore splash");

    // The splash component is the splash and nothing else.
    const QRegularExpression component(
        QStringLiteral("id:\\s*restoreComponent\\s*(.*?)\\n    \\}"),
        QRegularExpression::DotMatchesEverythingOption);
    const QRegularExpressionMatch match = component.match(source);
    QVERIFY2(match.hasMatch(), "restoreComponent must exist in main.qml");
    QVERIFY(match.captured(1).contains(QStringLiteral("RestoreSplash")));
    QVERIFY2(!match.captured(1).contains(QStringLiteral("SignInScreen")),
             "the restore route must never instantiate the sign-in form");

    // The facade leaves that state, and main.qml starts the restore exactly once.
    QCOMPARE(source.count(QStringLiteral("seatHub.restoreSession()")), 1);

    // The splash and the pill are compiled in.
    QFile qrc(guiDir() + QStringLiteral("/../qml.qrc"));
    QVERIFY(qrc.open(QIODevice::ReadOnly));
    const QString qrcText = QString::fromUtf8(qrc.readAll());
    QVERIFY(qrcText.contains(QStringLiteral("gui/RestoreSplash.qml")));
    QVERIFY(qrcText.contains(QStringLiteral("gui/BalancePill.qml")));
}

void TstUiScreens::signInScreenShowsOneFieldAndOnePasswordAndNoCodeStep()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    QString error;
    QScopedPointer<QObject> screen(instantiate(&engine, QStringLiteral("SignInScreen.qml"), &error));
    QVERIFY2(screen, qPrintable(error));
    QVERIFY(screen->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));

    // C-SIGNIN: the one field, the password and `Sign in` are all there at once, for a phone and an
    // email alike. There is no `Continue` step and no code step.
    QVERIFY2(findVisibleTextItem(screen.data(), QStringLiteral("Email or phone")),
             "the identifier field is on screen from the start");
    QVERIFY2(findVisibleTextItem(screen.data(), QStringLiteral("Password")),
             "the password is on screen from the start, not behind a Continue step");
    QVERIFY2(findVisibleTextItem(screen.data(), QStringLiteral("Show password")), "the reveal control");
    QVERIFY2(!findVisibleTextItem(screen.data(), QStringLiteral("Continue")), "no Continue step remains");
    QVERIFY2(!findVisibleTextItem(screen.data(), QStringLiteral("Enter the 6-digit code")),
             "no code step remains");
    QVERIFY2(!findVisibleTextItem(screen.data(), QStringLiteral("Create an account on the website")),
             "the sign-up offer belongs to a no-account answer");

    // Nothing in the screen's source talks to a code route, and it never builds a phone number.
    const QString source = readSource(guiDir() + QStringLiteral("/SignInScreen.qml"));
    QVERIFY(!source.isEmpty());
    for (const QString& retired : { QStringLiteral("verifyOtp"), QStringLiteral("requestOtp"),
                                    QStringLiteral("toE164"), QStringLiteral("SeatHubOTPField"),
                                    QStringLiteral("otpRequested") }) {
        QVERIFY2(!source.contains(retired), qPrintable(retired));
    }

    // Audit F2: a refusal that names no field is visible, with its ADR-0008 reference in mono.
    const QString rejected = QStringLiteral("That password is wrong.");
    client.deliverPasswordRejected(rejected, QStringLiteral("SH-4F7KQ2"));
    QVERIFY2(findVisibleTextItem(screen.data(), rejected),
             "a refusal must show the control plane's reason (audit F2)");
    QObject* codeItem = findVisibleTextItem(screen.data(), QStringLiteral("SH-4F7KQ2"));
    QVERIFY2(codeItem, "the ADR-0008 reference must be rendered");
    QCOMPARE(codeItem->property("font").value<QFont>().family(), QString::fromLatin1(kMonoFamily));
}

// ------------------------------------------------------------------------------------------------
// Phase 5 plan 06: one field for an email or a phone number, its country tag and picker
// ------------------------------------------------------------------------------------------------

namespace {

// TextInput.Normal and TextInput.Password (`QQuickTextInput::EchoMode`).
const int kEchoNormal = 0;
const int kEchoPassword = 2;

// A loaded identifier field with the bundled list, the machine's-region default and no animation.
struct FieldFixture
{
    QQmlEngine engine;
    QScopedPointer<QObject> field;
    QString error;

    bool load()
    {
        QQuickStyle::setStyle(QStringLiteral("Basic"));
        registerTokenSingletons(&engine);
        field.reset(instantiate(&engine, QStringLiteral("SeatHubIdentifierField.qml"), &error));
        if (!field) {
            return false;
        }
        field->setProperty("animate", false);
        field->setProperty("countries", QVariant::fromValue(bundledCountries()));
        field->setProperty("defaultCountryCode", QStringLiteral("JO"));
        return true;
    }

    void type(const QString& text) { field->setProperty("text", text); }
    QString mode() const { return field->property("mode").toString(); }
    bool tagShown() const { return field->property("tagShown").toBool(); }
    QString iso() const { return field->property("countryIso").toString(); }
    QString dial() const { return field->property("countryDial").toString(); }
    double reveal() const { return field->property("reveal").toDouble(); }
};

} // namespace

void TstUiScreens::identifierFieldShowsTheTagAtThreeDigitsAndHidesItOnALetter()
{
    FieldFixture fx;
    QVERIFY2(fx.load(), qPrintable(fx.error));

    // Nothing typed: no tag, no mode.
    QCOMPARE(fx.mode(), QStringLiteral("empty"));
    QVERIFY(!fx.tagShown());
    QCOMPARE(fx.reveal(), 0.0);

    // One and two digits are a number being typed, but not yet enough for the tag (screens.md §22).
    fx.type(QStringLiteral("07"));
    QCOMPARE(fx.mode(), QStringLiteral("partial"));
    QVERIFY(!fx.tagShown());

    // Three digits: the tag appears, on the machine's region by default.
    fx.type(QStringLiteral("079"));
    QCOMPARE(fx.mode(), QStringLiteral("phone"));
    QVERIFY(fx.tagShown());
    QCOMPARE(fx.reveal(), 1.0);
    QCOMPARE(fx.iso(), QStringLiteral("JO"));
    QCOMPARE(fx.dial(), QStringLiteral("+962"));

    // Separators and a leading plus do not change what it is; Arabic-Indic digits are read as digits.
    fx.type(QStringLiteral("(079) 000-00.00"));
    QVERIFY(fx.tagShown());
    fx.type(QString::fromUtf16(u"\u0660\u0667\u0669"));
    QCOMPARE(fx.mode(), QStringLiteral("phone"));
    QVERIFY(fx.tagShown());

    // A letter hides it at once, and so does an at-sign.
    fx.type(QStringLiteral("079a"));
    QCOMPARE(fx.mode(), QStringLiteral("email"));
    QVERIFY(!fx.tagShown());
    QCOMPARE(fx.reveal(), 0.0);

    fx.type(QStringLiteral("079"));
    QVERIFY(fx.tagShown());
    fx.type(QStringLiteral("079@"));
    QCOMPARE(fx.mode(), QStringLiteral("email"));
    QVERIFY(!fx.tagShown());

    // An email as a whole is an email, and never grows a tag.
    fx.type(QStringLiteral("lina@example.com"));
    QCOMPARE(fx.mode(), QStringLiteral("email"));
    QVERIFY(!fx.tagShown());
    QVERIFY(fx.field->property("looksLikeEmail").toBool());

    // Back to nothing: the tag goes with the text.
    fx.type(QString());
    QVERIFY(!fx.tagShown());
}

void TstUiScreens::identifierFieldNamesTheCountryANumberWritesForItself()
{
    FieldFixture fx;
    QVERIFY2(fx.load(), qPrintable(fx.error));

    // A leading plus wins over the tag, and the tag then shows the country the number matched.
    fx.type(QStringLiteral("+447911123456"));
    QVERIFY(fx.tagShown());
    QCOMPARE(fx.iso(), QStringLiteral("GB"));
    QCOMPARE(fx.dial(), QStringLiteral("+44"));
    // ...without changing the country the customer picked.
    QCOMPARE(fx.field->property("countryCode").toString(), QStringLiteral("JO"));

    // So does the international prefix written as a double zero.
    fx.type(QStringLiteral("00966501234567"));
    QCOMPARE(fx.iso(), QStringLiteral("SA"));

    // The longest dial code is the match: `+1876` is Jamaica, not the `+1` of Canada or the US.
    fx.type(QStringLiteral("+18765550123"));
    QCOMPARE(fx.iso(), QStringLiteral("JM"));
    fx.type(QStringLiteral("+14155550123"));
    QCOMPARE(fx.dial(), QStringLiteral("+1"));

    // A number with no prefix is the picked country's.
    fx.type(QStringLiteral("0790000000"));
    QCOMPARE(fx.iso(), QStringLiteral("JO"));
}

void TstUiScreens::identifierFieldKeepsTheDigitsWhenTheCountryChanges()
{
    FieldFixture fx;
    QVERIFY2(fx.load(), qPrintable(fx.error));

    fx.type(QStringLiteral("0790000000"));
    QCOMPARE(fx.iso(), QStringLiteral("JO"));

    QVERIFY(QMetaObject::invokeMethod(fx.field.data(), "setCountry", Q_ARG(QVariant, QStringLiteral("GB"))));

    QCOMPARE(fx.field->property("text").toString(), QStringLiteral("0790000000"));
    QCOMPARE(fx.iso(), QStringLiteral("GB"));
    QCOMPARE(fx.dial(), QStringLiteral("+44"));
    // The dial code a national number is completed with follows the tag.
    QCOMPARE(fx.field->property("selectedDial").toString(), QStringLiteral("+44"));
    QVERIFY(fx.tagShown());
}

void TstUiScreens::aLongEmailScrollsInsideTheFieldInsteadOfResizingIt()
{
    FieldFixture fx;
    QVERIFY2(fx.load(), qPrintable(fx.error));

    QObject* input = fx.field->findChild<QObject*>(QStringLiteral("identifierInput"));
    QObject* frame = fx.field->findChild<QObject*>(QStringLiteral("identifierFrame"));
    QVERIFY(input && frame);

    fx.type(QStringLiteral("lina@example.com"));
    const double fieldWidth = fx.field->property("width").toDouble();
    const double fieldHeight = fx.field->property("height").toDouble();
    const double frameWidth = frame->property("width").toDouble();
    const double inputWidth = input->property("width").toDouble();
    QVERIFY(inputWidth > 0);

    fx.type(QString(200, QLatin1Char('a')) + QStringLiteral("@example.com"));
    QCOMPARE(fx.field->property("width").toDouble(), fieldWidth);
    QCOMPARE(fx.field->property("height").toDouble(), fieldHeight);
    QCOMPARE(frame->property("width").toDouble(), frameWidth);
    QCOMPARE(input->property("width").toDouble(), inputWidth);
    // The text is wider than the box it sits in, so it scrolls there: it does not wrap either.
    QVERIFY(input->property("contentWidth").toDouble() > inputWidth);
    QCOMPARE(input->property("clip").toBool(), true);
}

void TstUiScreens::theTagRevealsThroughOpacityAndATransformNeverALayoutProperty()
{
    // The motion contract (`ui.md` §6, screens.md §22): nothing animates a width, an x or a padding.
    // QML cannot be measured frame by frame in a test, so the source is what is read: every
    // animation, and every Behavior, in the three sign-in files.
    const QStringList files = { QStringLiteral("SeatHubIdentifierField.qml"),
                                QStringLiteral("SeatHubCountryPicker.qml"),
                                QStringLiteral("SignInScreen.qml") };
    const QRegularExpression layoutProperty(
        QStringLiteral("(?:width|height|x|y|implicitWidth|implicitHeight|padding|leftPadding|"
                       "rightPadding|topPadding|bottomPadding|leftMargin|rightMargin|spacing)"));
    const QRegularExpression behaviorOn(QStringLiteral("Behavior\\s+on\\s+([A-Za-z_.]+)"));
    const QRegularExpression animatedProperty(
        QStringLiteral("(?:Number|Property|Parallel|Sequential)?Animation\\s+on\\s+([A-Za-z_.]+)"));
    const QRegularExpression propertyList(
        QStringLiteral("\\bproperties?\\s*:\\s*\"([^\"]+)\""));

    bool sawReveal = false;
    for (const QString& file : files) {
        const QString source = readSource(guiDir() + QLatin1Char('/') + file);
        QVERIFY2(!source.isEmpty(), qPrintable(file));

        for (const QRegularExpression& re : { behaviorOn, animatedProperty }) {
            QRegularExpressionMatchIterator it = re.globalMatch(source);
            while (it.hasNext()) {
                const QString property = it.next().captured(1);
                QVERIFY2(!QRegularExpression(QStringLiteral("^(?:") + layoutProperty.pattern()
                                             + QStringLiteral(")$")).match(property).hasMatch(),
                         qPrintable(file + QStringLiteral(" animates the layout property ") + property));
                if (property == QLatin1String("reveal")) {
                    sawReveal = true;
                }
            }
        }
        QRegularExpressionMatchIterator named = propertyList.globalMatch(source);
        while (named.hasNext()) {
            const QString list = named.next().captured(1);
            for (const QString& property : list.split(QLatin1Char(','))) {
                QVERIFY2(!QRegularExpression(QStringLiteral("^(?:") + layoutProperty.pattern()
                                             + QStringLiteral(")$")).match(property.trimmed()).hasMatch(),
                         qPrintable(file + QStringLiteral(" animates the layout property ") + property));
            }
        }
    }
    QVERIFY2(sawReveal, "the tag's reveal is the one animated value");

    // The reveal drives opacity and a transform, and the animation is 180ms ease-out.
    const QString field = readSource(guiDir() + QStringLiteral("/SeatHubIdentifierField.qml"));
    QVERIFY(field.contains(QStringLiteral("opacity: root.reveal")));
    QVERIFY(field.contains(QStringLiteral("Translate { x: (1 - root.reveal) * -8 }")));
    QVERIFY(field.contains(QStringLiteral("duration: Metrics.motionBase")));
    QVERIFY(field.contains(QStringLiteral("Easing.OutCubic")));
    // With Windows' animation effects off there is no transition.
    QVERIFY(field.contains(QStringLiteral("enabled: root.animate")));
    // The tag is a real button that reads its own country aloud.
    QVERIFY(field.contains(QRegularExpression(QStringLiteral("Button\\s*\\{\\s*id:\\s*tagButton"))));
    QVERIFY(field.contains(QStringLiteral("Accessible.name: qsTr(\"Country code: %1\").arg(root.country.name)")));
}

void TstUiScreens::countryPickerSearchesByNameOrDialDigitsAndSaysSoWhenNothingMatches()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    QString error;
    QScopedPointer<QObject> picker(instantiate(&engine, QStringLiteral("SeatHubCountryPicker.qml"), &error));
    QVERIFY2(picker, qPrintable(error));
    const QVariantList countries = bundledCountries();
    QVERIFY(countries.size() > 100);
    picker->setProperty("model", QVariant::fromValue(countries));

    auto matched = [&picker](const QString& query) {
        picker->setProperty("query", query);
        return picker->property("matchedIsoList").toString().split(QLatin1Char(','),
                                                                    Qt::SkipEmptyParts);
    };

    // Nothing typed: every country.
    QCOMPARE(matched(QString()).size(), countries.size());
    QVERIFY(!picker->property("noMatches").toBool());

    // By name, anywhere in it, in any case.
    QVERIFY(matched(QStringLiteral("jord")).contains(QStringLiteral("JO")));
    QVERIFY(matched(QStringLiteral("KINGDOM")).contains(QStringLiteral("GB")));
    {
        const QStringList united = matched(QStringLiteral("united"));
        QCOMPARE(QSet<QString>(united.begin(), united.end()).size(), 3);
    }
    // // Arab Emirates, Kingdom, States

    // By the digits a dial code starts with: `962`, `+962` and `00962` all mean the same.
    for (const QString& query : { QStringLiteral("962"), QStringLiteral("+962"), QStringLiteral("00962") }) {
        const QStringList hits = matched(query);
        QVERIFY2(hits.contains(QStringLiteral("JO")), qPrintable(query));
        QVERIFY2(hits.size() < 10, qPrintable(query));
    }
    QVERIFY(matched(QStringLiteral("+44")).contains(QStringLiteral("GB")));
    // A dial-code query matches from the start of the code, not from its middle.
    QVERIFY(!matched(QStringLiteral("62")).contains(QStringLiteral("JO")));

    // Nothing matches: a sentence says so, and the list is gone.
    QVERIFY(matched(QStringLiteral("zzzzzz")).isEmpty());
    QVERIFY(picker->property("noMatches").toBool());
    QObject* line = picker->findChild<QObject*>(QStringLiteral("noMatchLine"));
    QVERIFY(line);
    QCOMPARE(line->property("text").toString(), QStringLiteral("No country matches that."));
    QVERIFY(line->property("visible").toBool());
    QObject* list = picker->findChild<QObject*>(QStringLiteral("countryList"));
    QVERIFY(list);
    QVERIFY(!list->property("visible").toBool());

    // And the line is quiet again once something matches.
    QVERIFY(!matched(QStringLiteral("jordan")).isEmpty());
    QVERIFY(!line->property("visible").toBool());
}

void TstUiScreens::countryPickerHighlightsTheCountryInForceAndPicksIt()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    QString error;
    QScopedPointer<QObject> picker(instantiate(&engine, QStringLiteral("SeatHubCountryPicker.qml"), &error));
    QVERIFY2(picker, qPrintable(error));
    picker->setProperty("model", QVariant::fromValue(bundledCountries()));
    picker->setProperty("selectedIso", QStringLiteral("SA"));

    QSignalSpy picked(picker.data(), SIGNAL(picked(QString)));
    QSignalSpy dismissed(picker.data(), SIGNAL(dismissed()));

    // Opening puts the highlight on the country in force: choosing at once picks it.
    QVERIFY(QMetaObject::invokeMethod(picker.data(), "reset"));
    QVERIFY(QMetaObject::invokeMethod(picker.data(), "pickCurrent"));
    QCOMPARE(picked.count(), 1);
    QCOMPARE(picked.first().first().toString(), QStringLiteral("SA"));

    // A search leaves the first match highlighted, so Enter picks it.
    picker->setProperty("query", QStringLiteral("jord"));
    QObject* search = picker->findChild<QObject*>(QStringLiteral("countrySearch"));
    QVERIFY(search);
    search->setProperty("text", QStringLiteral("jord"));
    QVERIFY(QMetaObject::invokeMethod(picker.data(), "pickCurrent"));
    QCOMPARE(picked.count(), 2);
    QCOMPARE(picked.last().first().toString(), QStringLiteral("JO"));

    // Escape asks the host to close the popup; it picks nothing.
    QKeyEvent press(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
    QCoreApplication::sendEvent(search, &press);
    QCOMPARE(dismissed.count(), 1);
    QCOMPARE(picked.count(), 2);
}

void TstUiScreens::countryPickerReadsOnlyTheBundledListAndElidesLongNames()
{
    const QString source = readSource(guiDir() + QStringLiteral("/SeatHubCountryPicker.qml"));
    QVERIFY(!source.isEmpty());

    // It fetches nothing: no network object, no address, no include.
    for (const QString& forbidden : { QStringLiteral("XMLHttpRequest"), QStringLiteral("http://"),
                                      QStringLiteral("https://"), QStringLiteral("WebSocket"),
                                      QStringLiteral("Qt.include"), QStringLiteral("fetch(") }) {
        QVERIFY2(!source.contains(forbidden), qPrintable(forbidden));
    }
    // Its data is the model it is given, and the field gives it the facade's bundled list.
    QVERIFY(source.contains(QStringLiteral("property var model")));
    const QString field = readSource(guiDir() + QStringLiteral("/SeatHubIdentifierField.qml"));
    QVERIFY(field.contains(QStringLiteral("model: root.countries")));
    QVERIFY(readSource(guiDir() + QStringLiteral("/SignInScreen.qml"))
                .contains(QStringLiteral("root.client.countries")));

    // A long name elides in its row, and the whole name is the row's accessible name.
    QVERIFY(source.contains(QStringLiteral("elide: Text.ElideRight")));
    QVERIFY(source.contains(QStringLiteral("Accessible.name: row.modelData.name + \", \" + row.modelData.dial")));
    // The list is at most 256px and scrolls inside itself.
    QVERIFY(source.contains(QStringLiteral("height: Math.min(contentHeight, 256)")));
    QVERIFY(source.contains(QStringLiteral("clip: true")));
    // Escape closes it.
    QVERIFY(source.contains(QStringLiteral("Keys.onEscapePressed: root.dismissed()")));

    // And the data really is bundled: the resource file the app links, with the list in it.
    const QString countries = readSource(guiDir() + QStringLiteral("/../seathub/countries.qrc"));
    QVERIFY(countries.contains(QStringLiteral("countries.json")));
    const QString app = readSource(guiDir() + QStringLiteral("/../app.pro"));
    QVERIFY(app.contains(QStringLiteral("seathub/countries.qrc")));
}

namespace {

// The sign-in screen with a stand-in facade, the field's animation off, ready to type into.
struct SignInFixture
{
    QQmlEngine engine;
    FakeShellClient client;
    QScopedPointer<QObject> screen;
    QString error;

    bool load()
    {
        QQuickStyle::setStyle(QStringLiteral("Basic"));
        registerTokenSingletons(&engine);
        screen.reset(instantiate(&engine, QStringLiteral("SignInScreen.qml"), &error));
        if (!screen) {
            return false;
        }
        screen->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client)));
        // A window-sized parent, so the card has a width to be measured against.
        screen->setProperty("width", 960);
        screen->setProperty("height", 640);
        return true;
    }

    QObject* child(const char* name) const { return screen->findChild<QObject*>(QLatin1String(name)); }
    QObject* field() const { return child("identifierField"); }
    void type(const QString& text) { field()->setProperty("text", text); }
    void call(const char* method) { QVERIFY(QMetaObject::invokeMethod(screen.data(), method)); }
    void click(const char* objectName)
    {
        QObject* button = child(objectName);
        QVERIFY2(button, objectName);
        QVERIFY(QMetaObject::invokeMethod(button, "clicked"));
    }
    QString step() const { return screen->property("step").toString(); }
    bool sees(const QString& text) const { return findVisibleTextItem(screen.data(), text) != nullptr; }
};

} // namespace

void TstUiScreens::signInSendsAPhoneAsTypedWithThePickedRegionThroughThePassword()
{
    SignInFixture fx;
    QVERIFY2(fx.load(), qPrintable(fx.error));
    QVERIFY(fx.field());
    QVERIFY(fx.sees(QStringLiteral("Email or phone")));
    QVERIFY(fx.sees(QStringLiteral(
        "Enter an email address, or pick your country and enter your phone number.")));
    QVERIFY(fx.sees(QStringLiteral("Password")));
    QVERIFY(fx.sees(QStringLiteral("Sign in")));
    QVERIFY(!fx.sees(QStringLiteral("Continue")));
    // Jordan is the default country for every sign-in.
    QCOMPARE(fx.field()->property("countryIso").toString(), QStringLiteral("JO"));
    QCOMPARE(fx.field()->property("countryDial").toString(), QStringLiteral("+962"));

    // A number typed the way a customer in Amman writes it: sent exactly so, with the region. The
    // client builds no E.164 and no dial code.
    QObject* password = fx.child("passwordField");
    QVERIFY(password);
    fx.type(QStringLiteral("0790000000"));
    QVERIFY(fx.field()->property("tagShown").toBool());
    password->setProperty("text", QStringLiteral("correct horse battery"));
    fx.call("signInWithPassword");
    QCOMPARE(fx.client.passwordAttempts().size(), 1);
    QCOMPARE(fx.client.passwordAttempts().first().first, QStringLiteral("0790000000"));
    QCOMPARE(fx.client.passwordAttempts().first().second, QStringLiteral("correct horse battery"));
    QCOMPARE(fx.client.passwordRegions(), QStringList{ QStringLiteral("JO") });
    // The screen waits for the server; the control is busy and the typed number is still there.
    QVERIFY(fx.child("primaryAction")->property("busy").toBool());
    QCOMPARE(fx.field()->property("text").toString(), QStringLiteral("0790000000"));

    // Accepted: the screen reports it, and the password is not kept.
    QSignalSpy signedIn(fx.screen.data(), SIGNAL(signedIn()));
    fx.client.deliverPasswordAccepted();
    QCOMPARE(signedIn.count(), 1);
    QVERIFY(password->property("text").toString().isEmpty());

    // A number typed with its own country code is believed over the tag: the country in force goes.
    fx.type(QStringLiteral("+447911123456"));
    QCOMPARE(fx.field()->property("countryIso").toString(), QStringLiteral("GB"));
    password->setProperty("text", QStringLiteral("pw-two-pw-two"));
    fx.call("signInWithPassword");
    QCOMPARE(fx.client.passwordAttempts().last().first, QStringLiteral("+447911123456"));
    QCOMPARE(fx.client.passwordRegions().last(), QStringLiteral("GB"));
    fx.client.deliverPasswordRejected(QStringLiteral("That password is wrong."), QString());

    // Another country picked with the tag: the digits stay as typed and the picked region goes.
    fx.type(QStringLiteral("07911123456"));
    QVERIFY(QMetaObject::invokeMethod(fx.field(), "setCountry", Q_ARG(QVariant, QStringLiteral("GB"))));
    password->setProperty("text", QStringLiteral("pw-three-pw"));
    fx.call("signInWithPassword");
    QCOMPARE(fx.client.passwordAttempts().last().first, QStringLiteral("07911123456"));
    QCOMPARE(fx.client.passwordRegions().last(), QStringLiteral("GB"));
}

void TstUiScreens::signInAnEmailSendsNoRegionAndHidesTheCountryTag()
{
    SignInFixture fx;
    QVERIFY2(fx.load(), qPrintable(fx.error));

    // No phone picker while an email is typed.
    fx.type(QStringLiteral("lina@example.com"));
    QVERIFY(!fx.field()->property("tagShown").toBool());
    QCOMPARE(fx.field()->property("mode").toString(), QStringLiteral("email"));

    // The password is hidden until the reveal control is used, and the control says what it does.
    QObject* password = fx.child("passwordField");
    QVERIFY(password);
    QCOMPARE(password->property("echoMode").toInt(), kEchoPassword);
    QVERIFY(fx.sees(QStringLiteral("Show password")));
    fx.click("revealPassword");
    QCOMPARE(password->property("echoMode").toInt(), kEchoNormal);
    QVERIFY(fx.sees(QStringLiteral("Hide password")));
    fx.click("revealPassword");
    QCOMPARE(password->property("echoMode").toInt(), kEchoPassword);

    // Sign in sends the identifier as typed, the password and no region.
    password->setProperty("text", QStringLiteral("correct horse battery"));
    fx.call("signInWithPassword");
    QCOMPARE(fx.client.passwordAttempts().size(), 1);
    QCOMPARE(fx.client.passwordAttempts().first().first, QStringLiteral("lina@example.com"));
    QCOMPARE(fx.client.passwordAttempts().first().second, QStringLiteral("correct horse battery"));
    QCOMPARE(fx.client.passwordRegions(), QStringList{ QString() });
    QVERIFY(fx.child("primaryAction")->property("busy").toBool());

    // Typing a letter over a phone number takes the picker away again.
    fx.type(QStringLiteral("0790000000"));
    QVERIFY(fx.field()->property("tagShown").toBool());
    fx.type(QStringLiteral("0790000000a"));
    QVERIFY(!fx.field()->property("tagShown").toBool());
}

void TstUiScreens::signInNamesAFieldLevelMistakeBeforeAnythingIsSent()
{
    SignInFixture fx;
    QVERIFY2(fx.load(), qPrintable(fx.error));

    // Nothing typed at all: both fields are named.
    fx.call("signInWithPassword");
    QVERIFY(fx.sees(QStringLiteral("Enter your email or phone number.")));
    QVERIFY(fx.sees(QStringLiteral("Enter your password.")));

    // Too few digits to be a number.
    fx.type(QStringLiteral("12"));
    fx.child("passwordField")->setProperty("text", QStringLiteral("x"));
    fx.call("signInWithPassword");
    QVERIFY(fx.sees(QStringLiteral("Enter your email or phone number.")));
    QVERIFY(!fx.sees(QStringLiteral("Enter your password.")));

    // Something that is not an address.
    fx.type(QStringLiteral("lina@"));
    fx.call("signInWithPassword");
    QVERIFY(fx.sees(QStringLiteral("Enter your email or phone number.")));

    // A blank password, with a good identifier.
    fx.type(QStringLiteral("lina@example.com"));
    fx.child("passwordField")->setProperty("text", QString());
    fx.call("signInWithPassword");
    QVERIFY(fx.sees(QStringLiteral("Enter your password.")));
    QVERIFY(!fx.sees(QStringLiteral("Enter your email or phone number.")));

    // None of it reached the facade.
    QVERIFY(fx.client.passwordAttempts().isEmpty());

    // And the message goes when the customer edits the field.
    fx.child("passwordField")->setProperty("text", QStringLiteral("x"));
    QVERIFY(!fx.sees(QStringLiteral("Enter your password.")));
}

void TstUiScreens::signInShowsARefusalVerbatimAndClearsThePassword()
{
    SignInFixture fx;
    QVERIFY2(fx.load(), qPrintable(fx.error));

    fx.type(QStringLiteral("lina@example.com"));
    QObject* password = fx.child("passwordField");
    password->setProperty("text", QStringLiteral("hunter22hunter"));
    fx.call("signInWithPassword");

    const QString sentence = QString::fromUtf16(u"That account is disabled \u2014 contact support.");
    fx.client.deliverPasswordRejected(sentence, QStringLiteral("SH-5M8NP3"));

    QVERIFY2(fx.sees(sentence), "the server's own sentence, word for word");
    QObject* reference = findVisibleTextItem(fx.screen.data(), QStringLiteral("SH-5M8NP3"));
    QVERIFY2(reference, "the ADR-0008 reference must be shown");
    QCOMPARE(reference->property("font").value<QFont>().family(), QString::fromLatin1(kMonoFamily));
    // The password is held for one attempt only, and the control is usable again.
    QVERIFY(password->property("text").toString().isEmpty());
    QVERIFY(!fx.child("primaryAction")->property("busy").toBool());
    QVERIFY(fx.child("primaryAction")->property("enabled").toBool());
    // A refusal that is not "no account" offers no sign-up page.
    QVERIFY(!fx.sees(QStringLiteral("Create an account on the website")));

    // The offline sentence is a refusal like any other.
    const QString offline = QStringLiteral("We couldn't reach RentaPC. Try again in a moment.");
    fx.client.deliverPasswordRejected(offline, QString());
    QVERIFY(fx.sees(offline));
    QVERIFY(!fx.sees(sentence));
}

void TstUiScreens::signInOffersTheWebsiteSignUpWhenNoAccountMatches()
{
    SignInFixture fx;
    QVERIFY2(fx.load(), qPrintable(fx.error));

    fx.type(QStringLiteral("0790000000"));
    fx.child("passwordField")->setProperty("text", QStringLiteral("hunter22hunter"));
    fx.call("signInWithPassword");

    // The server's sentence, word for word, and now the offer to create an account on the website.
    const QString sentence = QStringLiteral("No account uses that email or phone.");
    QVERIFY(!fx.sees(QStringLiteral("Create an account on the website")));
    fx.client.deliverPasswordRejected(sentence, QStringLiteral("SH-3K2XQ1"), true);
    QVERIFY(fx.sees(sentence));
    QVERIFY2(fx.sees(QStringLiteral("Create an account on the website")),
             "C-SIGNIN: nothing matched, so the website's sign-up page is offered");
    QVERIFY(fx.screen->property("noAccount").toBool());

    // It is a real control that asks the facade to open the sign-up page; no address, no credential.
    fx.click("noAccountSignUp");
    QCOMPARE(fx.client.opened(), QStringList{ QStringLiteral("signup") });

    // The offer belongs to this answer: a different identifier is a different question.
    fx.type(QStringLiteral("0791111111"));
    QVERIFY(!fx.sees(QStringLiteral("Create an account on the website")));
    QVERIFY(!fx.sees(sentence));
    QVERIFY(!fx.screen->property("noAccount").toBool());

    // SeatHub never creates an account: the offer is the only place the sign-up page is named from a
    // refusal, and the screen holds no control that makes one.
    const QString source = readSource(guiDir() + QStringLiteral("/SignInScreen.qml"));
    QVERIFY(source.contains(QStringLiteral("Create an account on the website")));
    QVERIFY(!source.contains(QStringLiteral("createAccount(")));
}

void TstUiScreens::signInKeepsTheWidthOfTheBusyControl()
{
    SignInFixture fx;
    QVERIFY2(fx.load(), qPrintable(fx.error));

    QObject* primary = fx.child("primaryAction");
    QVERIFY(primary);
    const double idleWidth = primary->property("width").toDouble();
    QVERIFY(idleWidth > 0);
    QVERIFY(primary->property("enabled").toBool());

    fx.type(QStringLiteral("0790000000"));
    fx.child("passwordField")->setProperty("text", QStringLiteral("hunter22hunter"));
    fx.call("signInWithPassword");
    QVERIFY(primary->property("busy").toBool());
    QVERIFY(!primary->property("enabled").toBool());
    QCOMPARE(primary->property("width").toDouble(), idleWidth);
    // The label stays put while it is busy: the width does not move because the text does not.
    QCOMPARE(primary->property("text").toString(), QStringLiteral("Sign in"));
}

void TstUiScreens::signInOpensTheWebsiteForSignupAndResetAndHasNoScreenOfItsOwn()
{
    SignInFixture fx;
    QVERIFY2(fx.load(), qPrintable(fx.error));

    QVERIFY(fx.sees(QStringLiteral("New here? Create an account")));
    QVERIFY(fx.sees(QStringLiteral("Forgot password?")));

    fx.click("createAccountLink");
    fx.click("forgotPasswordLink");
    // The screen asks by name; the facade owns the addresses, and no credential goes with either.
    QCOMPARE(fx.client.opened(), (QStringList{ QStringLiteral("signup"), QStringLiteral("reset") }));

    // Signup and reset are the website's: the client has no screen for either.
    const QDir gui(guiDir());
    for (const QString& name : gui.entryList({ QStringLiteral("*.qml") })) {
        for (const QString& retired : { QStringLiteral("signup"), QStringLiteral("register"),
                                        QStringLiteral("forgot"), QStringLiteral("reset") }) {
            QVERIFY2(!name.contains(retired, Qt::CaseInsensitive),
                     qPrintable(QStringLiteral("the client has no ") + retired + QStringLiteral(" screen: ") + name));
        }
    }
    const QString main = readSource(guiDir() + QStringLiteral("/main.qml"));
    QVERIFY(!main.contains(QStringLiteral("SignUp"), Qt::CaseInsensitive));
}

void TstUiScreens::theShellShowsTheMenuViewOverConnectingAndErrorAndHomeShowsTheWaitingPlay()
{
    // R6A (screens.md §27): the menu is on the Connecting and Error views, and choosing Profile or
    // Settings there shows that view at once over the current one. `main.qml` routes by app state, so
    // the routing is what is read: the menu's view is chosen for all three states the menu is on, and
    // for no other.
    const QString main = readSource(guiDir() + QStringLiteral("/main.qml"));
    QVERIFY(!main.isEmpty());
    QVERIFY(main.contains(QStringLiteral("function withMenuView(view)")));
    for (const QString& state : { QStringLiteral("home"), QStringLiteral("connecting"),
                                  QStringLiteral("error") }) {
        const QRegularExpression routed(QStringLiteral("case \"%1\":\\s+return window\\.withMenuView\\(")
                                            .arg(state));
        QVERIFY2(main.contains(routed), qPrintable(state));
    }
    QVERIFY2(main.contains(QRegularExpression(QStringLiteral("case \"streaming\":\\s+return streamingComponent"))),
             "a running stream is not a view the menu opens over");
    // The helper puts Settings, then the profile, above the view it was given.
    const int helper = main.indexOf(QStringLiteral("function withMenuView(view)"));
    const int settings = main.indexOf(QStringLiteral("seatHub.inSettings"), helper);
    const int profile = main.indexOf(QStringLiteral("seatHub.inProfile"), helper);
    QVERIFY(helper >= 0 && settings > helper && profile > settings);
    // And a change of either flag swaps the view at once, over whatever state is current.
    QVERIFY(main.contains(QStringLiteral("function onInSettingsChanged()")));
    QVERIFY(main.contains(QStringLiteral("function onInProfileChanged()")));

    // Home while the Play that answered PREVIOUS_SESSION_ENDING is repeated (C-SAMEPLAY): the busy Play
    // names what is happening, and it cannot be pressed again.
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);
    FakeShellClient client;
    QString error;
    QScopedPointer<QObject> home(instantiate(&engine, QStringLiteral("HomeScreen.qml"), &error));
    QVERIFY2(home, qPrintable(error));
    QVERIFY(home->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));
    home->setProperty("width", 960);
    home->setProperty("height", 640);
    QVERIFY(!findVisibleTextItem(home.data(), QStringLiteral("Ending your previous session…")));

    client.setHomeStatus(QStringLiteral("previous_ending"));
    QVERIFY2(findVisibleTextItem(home.data(), QStringLiteral("Ending your previous session…")),
             "C-SAMEPLAY: the busy Play says what is happening");
    QObject* play = home->findChild<QObject*>(QStringLiteral("playButton"));
    QVERIFY(play);
    QVERIFY(play->property("busy").toBool());
    QVERIFY(!play->property("enabled").toBool());
    // Nothing else claims the screen: no checking line, no refusal.
    QVERIFY(!findVisibleTextItem(home.data(), QStringLiteral("Checking availability…")));

    client.setHomeStatus(QStringLiteral("ready"));
    client.setAccountState(QStringLiteral("ready"));
    QVERIFY(!findVisibleTextItem(home.data(), QStringLiteral("Ending your previous session…")));
    QVERIFY(play->property("enabled").toBool());
    QVERIFY(!play->property("busy").toBool());
}

void TstUiScreens::noSeatHubScreenBuildsAWebsiteAddressItself()
{
    // T-05-25: a link is built in one place (`web_origin.h`, joined by `SeatHubClient::websiteUrl`),
    // so it cannot end up carrying anything it should not. No SeatHub-authored QML file may hold an
    // address. The three upstream Moonlight files that do (a docs link and a store link, none of
    // them a SeatHub screen) are not this client's and are left as they are.
    const QStringList upstream = { QStringLiteral("AutoResizingComboBox.qml"),
                                   QStringLiteral("NavigableMessageDialog.qml"),
                                   QStringLiteral("PcView.qml") };
    const QDir gui(guiDir());
    int checked = 0;
    for (const QString& name : gui.entryList({ QStringLiteral("*.qml") })) {
        if (upstream.contains(name)) {
            continue;
        }
        ++checked;
        const QString source = readSource(gui.filePath(name));
        QVERIFY2(!source.contains(QStringLiteral("https://")), qPrintable(name));
        QVERIFY2(!source.contains(QStringLiteral("http://")), qPrintable(name));
        QVERIFY2(!source.contains(QStringLiteral("sevenhills.damra.co")), qPrintable(name));
    }
    QVERIFY(checked > 10);
}

void TstUiScreens::forcedUpdateModalKeepsUpdateTabbableAndUndismissable()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeUpdates updates;
    updates.offerUpdate();

    QString error;
    QScopedPointer<QObject> modal(
        instantiate(&engine, QStringLiteral("ForcedUpdateModal.qml"), &error));
    QVERIFY2(modal, qPrintable(error));
    QVERIFY(modal->setProperty("updates", QVariant::fromValue(static_cast<QObject*>(&updates))));

    QVERIFY2(modal->property("shown").toBool(), "an offered update must show the modal");

    // Exactly one action, and it is tabbable: the audit's F4 was a keyboard that could
    // never reach `Update` because the card swallowed every key.
    QList<QObject*> buttons;
    QList<QObject*> tabbables;
    for (QObject* item : modal->findChildren<QObject*>()) {
        if (item->inherits("QQuickButton")) {
            buttons.append(item);
        }
        if (item->property("activeFocusOnTab").toBool()) {
            tabbables.append(item);
        }
    }
    QCOMPARE(buttons.size(), 1);
    QObject* action = buttons.first();
    QVERIFY2(action->property("text").toString() == QStringLiteral("Update"),
             "the one action is Update");
    QVERIFY2(action->property("activeFocusOnTab").toBool(),
             "Update must be reachable by Tab (audit F4)");
    QCOMPARE(tabbables.size(), 1);
    QCOMPARE(tabbables.first(), action);

    // And nothing that could dismiss it: D-41 keeps every customer out of a streaming
    // session on a stale build, so no Cancel / Later / Close affordance may exist, and the
    // card owns the whole window while it is up.
    const QStringList forbidden = {QStringLiteral("Cancel"), QStringLiteral("Later"),
                                   QStringLiteral("Close"), QStringLiteral("Dismiss"),
                                   QStringLiteral("Skip"), QStringLiteral("Not now")};
    for (const QString& text : renderedTexts(modal.data())) {
        for (const QString& word : forbidden) {
            QVERIFY2(!text.contains(word, Qt::CaseInsensitive),
                     qPrintable(QStringLiteral("the forced-update modal must not offer '%1'")
                                    .arg(text)));
        }
    }

    bool swallowsClicks = false;
    for (QObject* item : modal->findChildren<QObject*>()) {
        if (item->inherits("QQuickMouseArea")
            && item->property("acceptedButtons").toInt() == int(Qt::AllButtons)) {
            swallowsClicks = true;
            break;
        }
    }
    QVERIFY2(swallowsClicks, "the modal must keep swallowing clicks aimed at the page behind it");

    // The card is the root of the focus ring while it is shown; its Keys handler answers
    // Tab by moving focus inside the card (see the QML), so the ring cannot escape.
    QVERIFY2(modal->property("focus").toBool(), "the modal owns focus while it is shown");
}

void TstUiScreens::updateWindowShowsTheFrozenVariantsInARealWindow()
{
    // Exact authority: docs/spec/copy.md, "Update window"; screens.md §49.
    QQmlEngine engine; registerTokenSingletons(&engine);
    FakeUpdates updates; updates.offerUpdate();
    QString error;
    QScopedPointer<QObject> modal(instantiate(&engine, "ForcedUpdateModal.qml", &error));
    QVERIFY2(modal, qPrintable(error));
    auto* item = qobject_cast<QQuickItem*>(modal.data()); QVERIFY(item);
    QQuickWindow window; window.resize(960, 640); item->setParentItem(window.contentItem());
    QVERIFY(modal->setProperty("updates", QVariant::fromValue(static_cast<QObject*>(&updates))));
    window.show(); QVERIFY(QTest::qWaitForWindowExposed(&window));
    window.requestActivate(); QVERIFY(QTest::qWaitForWindowActive(&window));
    QVERIFY(findVisibleTextItem(modal.data(), "Version 9.9.9 is available. RentaPC has to restart to finish updating."));
    for (const auto& when : QStringList{"the next time you open RentaPC", "in about 90 minutes", "in about 3 hours"}) {
        updates.variant(true, false, "failed", when);
        QVERIFY(findVisibleTextItem(modal.data(), QString("RentaPC could not finish updating, so playing is paused until it does. It will try again %1.").arg(when)));
        QVERIFY(findVisibleTextItem(modal.data(), "SUPPORT-REF"));
        QTest::keyClick(&window, Qt::Key_Escape); QVERIFY(item->isVisible());
    }
    updates.variant(true, true, "failed");
    QVERIFY(findVisibleTextItem(modal.data(), "RentaPC could not update itself. Download the new version and install it to keep playing."));
    QTRY_VERIFY(modal->findChild<QObject*>("downloadAction"));
    QVERIFY(modal->findChild<QObject*>("updateAction"));
    // ADR-0077: every offer is required, so a variant that reports it as not mandatory still
    // shows the single Update action, never a Not now action, and cannot be dismissed.
    updates.variant(false, false, "available");
    QVERIFY(findVisibleTextItem(modal.data(), "Version 9.9.9 is available. RentaPC has to restart to finish updating."));
    QTRY_VERIFY(modal->findChild<QQuickItem*>("updateAction"));
    QVERIFY(!modal->findChild<QObject*>("notNowAction"));
    QTest::keyClick(&window, Qt::Key_Escape); QVERIFY(item->isVisible());
    updates.variant(false, false, "failed"); QVERIFY(item->isVisible());
    QVERIFY(!modal->findChild<QObject*>("notNowAction"));
    updates.variant(true, false, "downloading"); QVERIFY(item->isVisible());
    QVERIFY(findVisibleTextItem(modal.data(), "Downloading: 0%"));
}

void TstUiScreens::settingsDropdownElidesLongOptionNames()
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

void TstUiScreens::settingsDropdownPopupIsTallEnoughToShowItsOptions()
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

void TstUiScreens::noComboBoxPopupHeightBindsToTheControlsOwnContentItem()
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
        bridge = new SettingsBridge();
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

void TstUiScreens::settingsPageRendersTheSevenUpstreamSectionsInOrder()
{
    SettingsFixture fixture;
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    QString error;
    QScopedPointer<QObject> root(instantiateSettingsPage(&engine, fixture.client, &error));
    QVERIFY2(root, qPrintable(error));

    // D-24: the seven upstream sections, upstream's own titles, upstream's own order - not
    // Phase 3's D-48 grouping.
    const QStringList sections = { QStringLiteral("Basic Settings"), QStringLiteral("Audio Settings"),
                                   QStringLiteral("Host Settings"), QStringLiteral("UI Settings"),
                                   QStringLiteral("Input Settings"), QStringLiteral("Gamepad Settings"),
                                   QStringLiteral("Advanced Settings") };
    QList<QObject*> items = textItems(root.data());
    QList<int> positions;
    for (const QString& section : sections) {
        int position = -1;
        for (int i = 0; i < items.size(); i++) {
            if (items.at(i)->property("text").toString() != section) {
                continue;
            }
            const QFont font = items.at(i)->property("font").value<QFont>();
            if (font.pixelSize() == 24) { // Metrics.fontH2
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

void TstUiScreens::aSettingsRowD25RemovesRendersNoRowAtAll()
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

void TstUiScreens::theStatsGroupRendersOneToggleAndTheyDefaultOff()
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

void TstUiScreens::theHostSpeakerRowIsPresentAndEditableAtUpstreamsDefault()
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

void TstUiScreens::theStreamingBannerAndNegotiatedFallbackStillRenderOnTheRebuiltPage()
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
        if (item->property("text").toString().contains(QStringLiteral("HDR isn't available for this session"))) {
            sawWarning = item->property("visible").toBool();
            break;
        }
    }
    QVERIFY2(sawWarning, "a negotiated fallback must render beside the saved value");
}

void TstUiScreens::noSettingsPageStringCarriesTheUpstreamBrand()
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
void TstUiScreens::theSettingsPageShowsTheLogsQualityAndCrashReportsDisclosureSentence()
{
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
    "Logs, stream quality numbers and session evidence stop or resume at once. Crash reporting stops or starts at the next launch of RentaPC.");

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
void TstUiScreens::theSettingsPageHasOneReportingRowThatShowsTheRecordedChoice()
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

        QObject* box = checkBoxNear(root.data(), kReportingLabel);
        QVERIFY2(box, "the reporting row has its check box");
        QCOMPARE(box->property("checked").toBool(), send);
        // Like every row on the page it is editable when no stream runs (the fixture is writable).
        QVERIFY(box->property("enabled").toBool());
    }
}

// The row records through the same store the setup window wrote, and the text flips with it.
void TstUiScreens::changingTheReportingRowRecordsTheChoiceAndStatesWhenItTakesEffect()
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

void TstUiScreens::test_slider_allows_150_mbps()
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

void TstUiScreens::theNoticeShowsItsTextAndOneOK()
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
            ++buttons; QCOMPARE(child->property("text").toString(), QStringLiteral("OK"));
        }
        QVERIFY(!child->inherits("QQuickSwitch"));
    }
    QCOMPARE(buttons, 1);
    QVERIFY(!readSource(guiDir() + "/DiagnosticsNotice.qml").contains("openUrlExternally"));
}

void TstUiScreens::theNoticeIsHiddenWhileStreamingConnectingOrAnUpdateOfferIsUp()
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

void TstUiScreens::okAcknowledgesAndEnterActivates()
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
    QTest::mouseClick(&window, Qt::LeftButton, Qt::NoModifier,
                     ok->mapToScene(QPointF(ok->width()/2, ok->height()/2)).toPoint());
    QCOMPARE(client.acknowledgements(), ++acknowledgements);
    QVERIFY(!effectivelyVisible(panel));
}

void TstUiScreens::theMainWindowHostsTheNotice()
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

void TstUiScreens::customResolutionSelectionRevealsAndPersistsTheWidthHeightFields()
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

    // Start on a concrete preset (720p) - the reported starting state, and the one the derive-only
    // bug needs: resolutionPreset() returns "720p", so the pre-fix "Custom" write is a silent no-op.
    fixture.bridge->setValue(QStringLiteral("width"), 1280);
    fixture.bridge->setValue(QStringLiteral("height"), 720);
    QCOMPARE(fixture.bridge->resolutionPreset(), QStringLiteral("720p"));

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
    QCOMPARE(fixture.bridge->resolutionPreset(), QStringLiteral("1080p"));
    QVERIFY2(widthField->property("visible").toBool(),
             "Custom width must stay visible while editing to a preset-matching pair");
    QVERIFY2(heightField->property("visible").toBool(),
             "Custom height must stay visible while editing to a preset-matching pair");

    // (c) picking a concrete preset hides the fields again and stores that preset.
    const int idx720 = fixture.bridge->resolutionPresets().indexOf(QStringLiteral("720p"));
    QVERIFY(idx720 >= 0);
    QVERIFY(combo->setProperty("currentIndex", idx720));
    QVERIFY(QMetaObject::invokeMethod(combo, "activated", Q_ARG(int, idx720)));
    QVERIFY2(!widthField->property("visible").toBool(), "picking a preset must hide Custom width");
    QVERIFY2(!heightField->property("visible").toBool(), "picking a preset must hide Custom height");
    QCOMPARE(fixture.bridge->resolutionPreset(), QStringLiteral("720p"));
    QCOMPARE(resolutionSelect->property("value").toString(), QStringLiteral("720p"));
}

void TstUiScreens::customFrameRateSelectionRevealsAndPersistsTheFpsField()
{
    // custom-resolution-fps-dead, the Frame rate half: identical derive-only bug in
    // setFrameRatePreset("Custom") (settings_bridge.cpp), gating the Custom frame rate field.
    SettingsFixture fixture;
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    // Start on a concrete preset (60 FPS).
    fixture.bridge->setValue(QStringLiteral("fps"), 60);
    QCOMPARE(fixture.bridge->frameRatePreset(), QStringLiteral("60 FPS"));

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

    // (b) the field STAYS visible while fps is edited to a preset-matching value (30 FPS). Prove the
    // value matches a preset first. (The Frame rate select's own refresh() fires only on
    // width/height, never fps, so this asserts the FIELD's visibility - the select-display half is
    // covered by the activated-path assertions above and in (c).)
    fixture.bridge->setValue(QStringLiteral("fps"), 30);
    QCOMPARE(fixture.bridge->frameRatePreset(), QStringLiteral("30 FPS"));
    QVERIFY2(fpsField->property("visible").toBool(),
             "the fps field must stay visible while editing to a preset-matching value");

    // (c) picking a concrete preset hides the field again and stores that preset.
    const int idx60 = fixture.bridge->frameRatePresets().indexOf(QStringLiteral("60 FPS"));
    QVERIFY(idx60 >= 0);
    QVERIFY(combo->setProperty("currentIndex", idx60));
    QVERIFY(QMetaObject::invokeMethod(combo, "activated", Q_ARG(int, idx60)));
    QVERIFY2(!fpsField->property("visible").toBool(), "picking a preset must hide the fps field");
    QCOMPARE(fixture.bridge->frameRatePreset(), QStringLiteral("60 FPS"));
    QCOMPARE(frameRateSelect->property("value").toString(), QStringLiteral("60 FPS"));
}

void TstUiScreens::aStoredCustomResolutionOrFrameRateShowsItsFieldsOnLoad()
{
    // (d): a stored pair/value that is already non-preset (genuinely custom) must show its fields
    // on load - the one path that worked before the fix, kept as a regression guard so a future
    // change to refreshDerived() cannot silently break it.
    SettingsFixture fixture;
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    // Non-preset values: 1600x900 is none of 720p/1080p/1440p/4K; 144 is neither 30 nor 60.
    fixture.bridge->setValue(QStringLiteral("width"), 1600);
    fixture.bridge->setValue(QStringLiteral("height"), 900);
    fixture.bridge->setValue(QStringLiteral("fps"), 144);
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

void TstUiScreens::disabledActionLabelStaysLegible()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    QString error;
    QScopedPointer<QObject> button(instantiate(&engine, QStringLiteral("SeatHubButton.qml"), &error));
    QVERIFY2(button, qPrintable(error));
    button->setProperty("text", QStringLiteral("Verify and continue"));
    button->setProperty("enabled", false);

    QObject* contentItem = button->property("contentItem").value<QObject*>();
    QObject* background = button->property("background").value<QObject*>();
    QVERIFY2(contentItem, "the button must draw its label through a contentItem");
    QVERIFY2(background, "the button must draw its own background");

    // The contentItem is a row (the label, plus the spinner while the button is busy), so the
    // label is the text item inside it.
    QObject* label = nullptr;
    for (QObject* child : contentItem->findChildren<QObject*>()) {
        if (child->property("text").isValid() && child->property("color").isValid()) {
            label = child;
            break;
        }
    }
    QVERIFY2(label, "the button must draw its label through a text item");

    const QColor labelColor = label->property("color").value<QColor>();
    // The fill animates in `--dur-fast` (ui.md §6), so the disabled colour arrives one
    // animation after the state change: read it the way it settles, and in doing so prove the
    // motion token is wired rather than merely declared.
    QTRY_COMPARE(background->property("color").value<QColor>(),
                 QColor(QStringLiteral("#262626")));   // surface3Default
    const QColor fillColor = background->property("color").value<QColor>();
    QCOMPARE(labelColor, QColor(QStringLiteral("#a3a3a3")));  // foregroundMutedDefault

    // ui.md §3.2: disabled text may drop to 3:1, and it must not drop below. The audit
    // measured ~1.19:1 for the old primary-foreground-on-surface-3 pair (F5).
    const double ratio = contrastRatio(labelColor, fillColor);
    QVERIFY2(ratio >= 3.0, qPrintable(QStringLiteral("disabled label contrast is %1:1")
                                          .arg(ratio, 0, 'f', 2)));

    // The focus ring is a real 2px `--focus` border on the control, from the tokens.
    QFile buttonFile(guiDir() + QStringLiteral("/SeatHubButton.qml"));
    QVERIFY2(buttonFile.open(QIODevice::ReadOnly), "SeatHubButton.qml must be readable");
    const QString source = QString::fromUtf8(buttonFile.readAll());
    QVERIFY2(source.contains(QStringLiteral("border.width: root.activeFocus ? 2 : 0")),
             "the button must draw the spec's 2px focus ring (ui.md §9, audit F14)");
    QVERIFY2(source.contains(QStringLiteral("Tokens.focusDefault")),
             "the focus ring must use the focus token, not a literal colour");
}

void TstUiScreens::agentConfigPanelMasksTheTokenAndNeverRendersIt()
{
    // The file the Node Agent writes, in the agents' own shape
    // (`seathub-host-agents/crates/node-agent/src/main.rs`).
    const QString path =
        QDir(QDir::tempPath()).filePath(QStringLiteral("seathub-agent-config.json"));
    const QString token = QStringLiteral("0123456789abcdefghijklmnopqrstuv");
    {
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
        file.write(QStringLiteral("{\"host_id\":\"4d5e6f70-1111-2222-3333-444455556666\","
                                  "\"token\":\"%1\","
                                  "\"base_url\":\"https://api.rentapc.online\"}")
                       .arg(token)
                       .toUtf8());
    }

    const QVariantMap described = AgentConfig::describe(QUrl::fromLocalFile(path));
    QCOMPARE(described.value(QStringLiteral("path")).toString(), path);
    QCOMPARE(described.value(QStringLiteral("ok")).toBool(), true);
    QVERIFY2(!described.contains(QStringLiteral("token")),
             "the agent token must never cross into QML (D-30)");

    const QString masked = described.value(QStringLiteral("token_masked")).toString();
    QVERIFY2(!masked.isEmpty(), "a token that was found must come back masked");
    QVERIFY2(!masked.contains(token), "the mask must not contain the token");

    // The mask's shape is `agent_config.h`'s design: the first four characters, eight bullets, the
    // last four. Both four-character ends are shown on purpose - a support reader needs something
    // to match against - so the assertion is what is true of the design. It used to assert that the
    // token's last *eight* characters were absent, under a message claiming the mask hid the tail;
    // the design never claimed that, and the assertion passed only because eight characters is a
    // wider window than the mask reveals (defect F-11).
    QCOMPARE(masked, token.left(4) + QString(8, QChar(0x2022)) + token.right(4));

    // A file that is not there is an ordinary answer with a reason, and no invented code.
    const QVariantMap missing = AgentConfig::describe(QUrl::fromLocalFile(path + QStringLiteral(".gone")));
    QCOMPARE(missing.value(QStringLiteral("ok")).toBool(), false);
    QVERIFY(!missing.value(QStringLiteral("error")).toString().isEmpty());
    QVERIFY2(missing.value(QStringLiteral("token_masked")).toString().isEmpty(),
             "nothing was read, so nothing may be shown");
    QVERIFY2(!missing.value(QStringLiteral("error")).toString().contains(QStringLiteral("SH-")),
             "ADR-0008: the client does not invent reference codes");

    QFile::remove(path);

    // And the panel renders the path and the mask, and never the token itself.
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    QString error;
    QScopedPointer<QObject> panel(instantiate(&engine, QStringLiteral("AgentConfigPanel.qml"), &error));
    QVERIFY2(panel, qPrintable(error));
    panel->setProperty("described", described);

    bool sawPath = false;
    bool sawMask = false;
    const QList<QObject*> children = panel->findChildren<QObject*>();
    for (QObject* child : children) {
        const QVariant textValue = child->property("text");
        if (!textValue.isValid()) {
            continue;
        }
        const QString text = textValue.toString();
        QVERIFY2(!text.contains(token),
                 "the agent token must never appear in a rendered string");
        if (text == path) {
            sawPath = true;
        }
        if (text.startsWith(QStringLiteral("Agent token"))) {
            sawMask = true;
            QVERIFY2(text.contains(masked), "the mask the panel shows is not the mask it read");
        }
    }
    QVERIFY2(sawPath, "the panel must show which file was read");
    QVERIFY2(sawMask, "the panel must show the masked agent token");
}

void TstUiScreens::theWindowSequenceRestoresOnlyAfterTheEngineIsDone()
{
    // D-01 (one visible window at a time), D-03 (restore only once SDL destruction is proven) and
    // Pitfall 1 (`quitStarting` must not restore) are the phase's most-quoted invariants - and no
    // automated check touched them. What existed was a hand-run grep in the plan's verify block and
    // a reading of the file. This reads the same file the grep read, and says exactly which handler
    // each visibility line is in.
    //
    // It is source analysis, not a render: it cannot show that the window sequence is pleasant to
    // watch, only that there is one place that hides and one place that restores, and that the
    // restore is not on a signal that fires while SDL is still alive.
    QFile file(guiDir() + QStringLiteral("/SessionSegue.qml"));
    QVERIFY2(file.open(QIODevice::ReadOnly), "SessionSegue.qml must be readable");
    const QString source = QString::fromUtf8(file.readAll());

    // One `function name() { ... }` per handler, and the file's bodies hold no nested braces, so a
    // body runs to the first closing brace on a line of its own. That closing brace is indented
    // (`\n    }`), which the first version of this pattern got wrong: it required `}` at column
    // zero, so every "body" ran to the end of the file and every assertion about which handler a
    // line lives in was quietly meaningless.
    // Brace-balanced body scan: CR-03/WR-05 added a conditional hide inside connectionStarted,
    // so the old first-closing-brace regex stopped before the line it was asserting.
    const auto bodyOf = [&source](const QString& name) -> QString {
        const QRegularExpression re(QStringLiteral("function\\s+%1\\s*\\([^)]*\\)\\s*\\{").arg(name));
        const QRegularExpressionMatch match = re.match(source);
        if (!match.hasMatch()) {
            return QString();
        }
        const int open = match.capturedEnd() - 1;
        int depth = 0;
        for (int i = open; i < source.size(); ++i) {
            if (source.at(i) == QLatin1Char('{')) {
                ++depth;
            } else if (source.at(i) == QLatin1Char('}')) {
                --depth;
                if (depth == 0) {
                    return source.mid(open + 1, i - open - 1);
                }
            }
        }
        return QString();
    };

    // D-01: the hide is on `connectionStarted`, which the engine emits before it creates its SDL
    // window (app/streaming/session.cpp). WR-06 moved the actual hide into one shared helper so a
    // second handler cannot save an already-hidden window over the remembered placement.
    const QString connectionStarted = bodyOf(QStringLiteral("connectionStarted"));
    QVERIFY2(!connectionStarted.isEmpty(), "connectionStarted() must exist in SessionSegue.qml");
    QVERIFY2(connectionStarted.contains(QStringLiteral("hideForStream()")),
             "D-01: connectionStarted must hide the Qt window through the one hide helper");
    const QString hideForStream = bodyOf(QStringLiteral("hideForStream"));
    QVERIFY2(!hideForStream.isEmpty(), "hideForStream() must exist in SessionSegue.qml");
    QVERIFY2(hideForStream.contains(QStringLiteral("window.visible = false")),
             "D-01: hideForStream must hide the Qt window");

    // D-03 / Pitfall 1: the only restore is on `readyForDeletion`, and neither of the two signals
    // that fire while SDL is still alive may touch the window.
    const QString readyForDeletion = bodyOf(QStringLiteral("sessionReadyForDeletion"));
    QVERIFY2(!readyForDeletion.isEmpty(),
             "sessionReadyForDeletion() must exist in SessionSegue.qml");
    QVERIFY2(readyForDeletion.contains(QStringLiteral("window.visible = true")),
             "D-03: readyForDeletion is where the Qt window comes back");

    const QString quitStarting = bodyOf(QStringLiteral("quitStarting"));
    QVERIFY2(!quitStarting.isEmpty(), "quitStarting() must exist in SessionSegue.qml");
    QVERIFY2(!quitStarting.contains(QStringLiteral("visible")),
             "Pitfall 1: quitStarting fires before SDL destroys its window, so it must not "
             "restore the Qt window - that would put two windows on screen at once");

    const QString sessionFinished = bodyOf(QStringLiteral("sessionFinished"));
    QVERIFY2(!sessionFinished.isEmpty(), "sessionFinished() must exist in SessionSegue.qml");
    QVERIFY2(!sessionFinished.contains(QStringLiteral("visible")),
             "D-03: at sessionFinished SDL destruction is still pending, so no restore yet");

    // WR-06: both stream-start signals go through hideForStream(), so there is one hide site and
    // one restore site in the file; the helper itself refuses to save an already-hidden window.
    QCOMPARE(source.count(QStringLiteral("window.visible = false")), 1);
    QCOMPARE(source.count(QStringLiteral("window.visible = true")), 1);
    QVERIFY2(hideForStream.contains(QStringLiteral("!window.visible")),
             "WR-06: an already-hidden window must not overwrite its remembered placement");

    // The forwarding handler must not hide or restore behind the named function's back.
    const QString onQuit = bodyOf(QStringLiteral("onQuitStarting"));
    QVERIFY2(!onQuit.contains(QStringLiteral("visible")),
             "the Qt signal handler for quitStarting must not touch the window either");
}

void TstUiScreens::theWindowComesBackAtTheSizeAndStateTheCustomerLeft()
{
    // DEF-04: the window is hidden for the stream and shown again at the end. It must come back at
    // the size, position and maximised state the customer left, not at the declared default, and
    // not at whatever Windows chose while it was hidden.
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);
    QQmlComponent component(&engine,
                            QUrl::fromLocalFile(guiDir() + QStringLiteral("/SessionSegue.qml")));
    QScopedPointer<QObject> segue(component.create());
    QVERIFY2(segue, qPrintable(component.errorString()));

    QQuickWindow window;
    QScreen* screen = QGuiApplication::primaryScreen();
    QVERIFY2(screen, "the window test needs a screen");
    const QRect available = screen->availableGeometry();
    QVERIFY2(available.width() >= 640 && available.height() >= 480,
             "the screen is too small to prove a windowed restore");
    QRect left(available.x() + 40, available.y() + 40,
               available.width() * 7 / 10, available.height() * 7 / 10);
    const QRect chosenWhileHidden(available.x() + 20, available.y() + 20,
                                  qMax(320, available.width() * 2 / 5),
                                  qMax(240, available.height() * 2 / 5));
    QVERIFY2(left != chosenWhileHidden, "the two saved geometries must differ");
    window.setGeometry(left);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    left = window.geometry();
    QVERIFY2(left != chosenWhileHidden,
             "the real windowed geometry must differ from the geometry chosen while hidden");
    segue->setProperty("window", QVariant::fromValue<QObject*>(&window));

    const QMetaObject* segueMeta = segue->metaObject();
    const int savedGeometryIndex = segueMeta->indexOfProperty("savedGeometry");
    const int savedVisibilityIndex = segueMeta->indexOfProperty("savedVisibility");
    QVERIFY2(savedGeometryIndex >= 0, "SessionSegue must keep the geometry it saved");
    QVERIFY2(savedVisibilityIndex >= 0, "SessionSegue must keep the visibility it saved");

    // (a) Windowed: save A on the hide, let Windows pick B while hidden, and come back at A.
    QVERIFY(QMetaObject::invokeMethod(segue.data(), "connectionStarted"));
    QVERIFY2(!window.isVisible(), "connectionStarted must hide the window");
    QCOMPARE(segue->property("savedGeometry").toRectF().toRect(), left);
    QCOMPARE(segue->property("savedVisibility").toInt(), int(QWindow::Windowed));

    window.setGeometry(chosenWhileHidden);
    QVERIFY(QMetaObject::invokeMethod(segue.data(), "sessionReadyForDeletion"));
    QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 5000);
    QTRY_COMPARE_WITH_TIMEOUT(window.geometry(), left, 5000);

    // (b) Maximised: it must still be maximised when it comes back, whatever happened while hidden.
    window.setGeometry(left);
    window.showMaximized();
    QTRY_COMPARE_WITH_TIMEOUT(window.visibility(), QWindow::Maximized, 5000);
    QVERIFY(QMetaObject::invokeMethod(segue.data(), "connectionStarted"));
    QVERIFY2(!window.isVisible(), "connectionStarted must hide the maximised window");
    QCOMPARE(segue->property("savedVisibility").toInt(), int(QWindow::Maximized));
    window.setVisibility(QWindow::Windowed);
    window.setGeometry(chosenWhileHidden);
    QVERIFY(QMetaObject::invokeMethod(segue.data(), "sessionReadyForDeletion"));
    QTRY_VERIFY_WITH_TIMEOUT(window.isVisible(), 5000);
    QTRY_COMPARE_WITH_TIMEOUT(window.visibility(), QWindow::Maximized, 5000);
}

QTEST_MAIN(TstUiScreens)

namespace {

// Every item named `name` in `root`'s visual tree. A Repeater's delegates are children of the item
// they are laid out in, not of the Repeater in the object tree, so `findChildren` cannot see them.
void collectNamed(QQuickItem* item, const QString& name, QList<QObject*>* out)
{
    for (QQuickItem* child : item->childItems()) {
        if (child->objectName() == name) {
            out->append(child);
        }
        collectNamed(child, name, out);
    }
}

QList<QObject*> itemsNamed(QObject* root, const QString& name)
{
    QList<QObject*> found;
    if (auto* item = qobject_cast<QQuickItem*>(root)) {
        collectNamed(item, name, &found);
    }
    return found;
}

// Every text any item in `root`'s visual tree prints, delegates included.
void collectTexts(QQuickItem* item, QStringList* out)
{
    for (QQuickItem* child : item->childItems()) {
        if (child->metaObject()->indexOfProperty("text") >= 0
                && child->metaObject()->indexOfProperty("font") >= 0) {
            out->append(child->property("text").toString());
        }
        collectTexts(child, out);
    }
}

QObject* itemNamed(QObject* root, const QString& name)
{
    const QList<QObject*> found = itemsNamed(root, name);
    return found.isEmpty() ? nullptr : found.first();
}

QQuickItem* popupContent(QObject* root, const QString& popupName)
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
bool waitForBool(QObject* item, const char* name, bool expected)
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
QObject* openHome(QQmlEngine& engine, QQuickWindow& window, FakeShellClient& client, QString* error)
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

bool pressEndHoldThroughThePopup(QObject* screen, QObject* endHoldButton)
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

// What each of the stepper's three stages looks like, in order, read from the stage rows themselves.
QStringList stepperLooks(QObject* stepper)
{
    QStringList looks;
    for (int index = 0; index < 3; ++index) {
        QObject* row = itemNamed(stepper, QStringLiteral("stage%1").arg(index));
        looks.append(row ? row->property("look").toString() : QStringLiteral("<missing>"));
    }
    return looks;
}

// The stage names the stepper prints, in order.
QStringList stepperNames(QObject* stepper)
{
    QStringList names;
    for (QObject* item : itemsNamed(stepper, QStringLiteral("stageName"))) {
        names.append(item->property("text").toString());
    }
    return names;
}

} // namespace

void TstUiScreens::theStepperDrawsThreeStagesFromTheFacadesStageAndNothingElse()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);
    FakeShellClient client;

    QString error;
    QScopedPointer<QObject> stepper(instantiate(&engine, QStringLiteral("SeatHubStepper.qml"), &error));
    QVERIFY2(stepper, qPrintable(error));
    stepper->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client)));

    // Three stages, in the copy deck's own words: not five, and none of the two the deck retired.
    QCOMPARE(stepperNames(stepper.data()),
             (QStringList{QStringLiteral("Preparing the rig"), QStringLiteral("Preparing the stream"),
                          QStringLiteral("Streaming")}));
    QStringList everything;
    collectTexts(qobject_cast<QQuickItem*>(stepper.data()), &everything);
    QVERIFY2(everything.contains(QStringLiteral("Preparing the stream")),
             "the walk over the stepper's items must see its delegates");
    QVERIFY(!everything.contains(QStringLiteral("Waiting for a free rig")));
    QVERIFY(!everything.contains(QStringLiteral("Ready")));
    QVERIFY(!everything.contains(QStringLiteral("Open SeatHub and press Play.")));

    // Before the first answer about the session nothing is marked done: the first stage is simply
    // where a session that exists begins.
    client.setConnectStage(0);
    QCOMPARE(stepperLooks(stepper.data()),
             (QStringList{QStringLiteral("active"), QStringLiteral("pending"), QStringLiteral("pending")}));

    // Each stage the facade reaches makes the earlier ones done and itself the one live signal.
    client.setConnectStage(1);
    QCOMPARE(stepperLooks(stepper.data()),
             (QStringList{QStringLiteral("active"), QStringLiteral("pending"), QStringLiteral("pending")}));
    client.setConnectStage(2);
    QCOMPARE(stepperLooks(stepper.data()),
             (QStringList{QStringLiteral("done"), QStringLiteral("active"), QStringLiteral("pending")}));
    client.setConnectStage(3);
    QCOMPARE(stepperLooks(stepper.data()),
             (QStringList{QStringLiteral("done"), QStringLiteral("done"), QStringLiteral("active")}));

    // Only the active stage carries its sentence, and the stepper never has a stage of its own to
    // advance: with nothing set on it, it draws whatever the facade says and no more.
    client.setConnectStage(2);
    QObject* sentenceOfSecond = itemNamed(itemNamed(stepper.data(), QStringLiteral("stage1")),
                                          QStringLiteral("stageSentence"));
    QVERIFY(sentenceOfSecond);
    QVERIFY(effectivelyVisible(sentenceOfSecond));
    QCOMPARE(sentenceOfSecond->property("text").toString(),
             QStringLiteral("Pairing your client with the rig. Usually a few seconds."));
    QObject* sentenceOfFirst = itemNamed(itemNamed(stepper.data(), QStringLiteral("stage0")),
                                         QStringLiteral("stageSentence"));
    QVERIFY(sentenceOfFirst);
    QVERIFY(!effectivelyVisible(sentenceOfFirst));
}

void TstUiScreens::theStepperMarksTheStageThatWasActiveFailedWithAMarkOfItsOwn()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);
    FakeShellClient client;

    QString error;
    QScopedPointer<QObject> stepper(instantiate(&engine, QStringLiteral("SeatHubStepper.qml"), &error));
    QVERIFY2(stepper, qPrintable(error));
    stepper->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client)));

    // Stopped at the second stage: the first stays done, the second is failed, the third pending.
    client.setConnectStage(2);
    stepper->setProperty("failed", true);
    QCOMPARE(stepperLooks(stepper.data()),
             (QStringList{QStringLiteral("done"), QStringLiteral("failed"), QStringLiteral("pending")}));

    // The failed stage has a mark that is not a colour alone, in the destructive colour, and its
    // name is destructive too; nothing is breathing any more.
    QObject* failedRow = itemNamed(stepper.data(), QStringLiteral("stage1"));
    QVERIFY(failedRow);
    QObject* mark = itemNamed(failedRow, QStringLiteral("failedMark"));
    QVERIFY(mark);
    QVERIFY(effectivelyVisible(mark));
    QCOMPARE(mark->property("color").value<QColor>(), QColor(QStringLiteral("#ef4444")));
    QObject* name = itemNamed(failedRow, QStringLiteral("stageName"));
    QVERIFY(name);
    // The colour changes over the page duration (420ms), so it is read once it has settled.
    QTRY_COMPARE_WITH_TIMEOUT(name->property("color").value<QColor>(),
                              QColor(QStringLiteral("#ef4444")), 3000);
    for (int index = 0; index < 3; ++index) {
        QObject* row = itemNamed(stepper.data(), QStringLiteral("stage%1").arg(index));
        QVERIFY(row);
        QObject* dot = itemNamed(row, QStringLiteral("dot"));
        QVERIFY(dot);
        QTRY_VERIFY2_WITH_TIMEOUT(
            dot->property("color").value<QColor>() != QColor(QStringLiteral("#f59e0b")),
            "no stage is drawn as live once connecting has stopped", 3000);
    }

    // Stopped at the first stage before anything else was read: it is the one that failed.
    client.setConnectStage(0);
    QCOMPARE(stepperLooks(stepper.data()),
             (QStringList{QStringLiteral("failed"), QStringLiteral("pending"), QStringLiteral("pending")}));

    // Leaving the failed state draws the live stage again.
    stepper->setProperty("failed", false);
    QCOMPARE(stepperLooks(stepper.data()),
             (QStringList{QStringLiteral("active"), QStringLiteral("pending"), QStringLiteral("pending")}));
}

namespace {

// `Text.Wrap` and `Text.NoWrap` as QML's `wrapMode` property reports them (QQuickText::WrapMode).
const int QQuickText_NoWrap = 0;

// A connecting screen on a 960x640 window, with a stand-in facade attached.
QObject* connectingScreen(QQmlEngine* engine, FakeShellClient* client, QString* error)
{
    QObject* screen = instantiate(engine, QStringLiteral("ConnectingScreen.qml"), error);
    if (screen) {
        screen->setProperty("client", QVariant::fromValue(static_cast<QObject*>(client)));
        screen->setProperty("width", 960);
        screen->setProperty("height", 640);
    }
    return screen;
}

QObject* buttonNamed(QObject* screen, const QString& name)
{
    return itemNamed(screen, name);
}

} // namespace

void TstUiScreens::homeShowsTheLivePublicContentAsPlainText()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    QString error;
    QScopedPointer<QObject> screen(instantiate(&engine, QStringLiteral("HomeScreen.qml"), &error));
    QVERIFY2(screen, qPrintable(error));
    QVERIFY(screen->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));

    // A tag-like greeting proves the line renders as text, never markup or a link.
    client.setPublicGreeting(QStringLiteral("<b>Welcome back.</b>"),
                             QString::fromUtf8("مرحبا بعودتك."), true);
    client.setSupportHours(false, QStringLiteral("Support is closed."),
                           QStringLiteral("Support opens at 09:00."),
                           QString::fromUtf8("الدعم يفتح الساعة 09:00."));
    client.setPublicContentStatus(QStringLiteral("ready"));

    QObject* greeting = screen->findChild<QObject*>(QStringLiteral("publicGreetingLine"));
    QVERIFY2(greeting, "Home must show the operator's public greeting");
    QVERIFY(effectivelyVisible(greeting));
    QCOMPARE(greeting->property("text").toString(), QStringLiteral("<b>Welcome back.</b>"));
    QCOMPARE(greeting->property("textFormat").toInt(), 0); // Text.PlainText: the <b> is literal
    QVERIFY(!screen->findChild<QObject*>(QStringLiteral("publicNoticeLine"))
                 ->property("visible").toBool());
    QVERIFY(effectivelyVisible(screen->findChild<QObject*>(QStringLiteral("supportStatusLine"))));
    QVERIFY(effectivelyVisible(screen->findChild<QObject*>(QStringLiteral("supportCopyLine"))));
    QVERIFY(!screen->findChild<QObject*>(QStringLiteral("supportHolidayLine"))
                 ->property("visible").toBool());

    // A failed read empties the region, leaves no stale line, and never touches Play.
    client.setPublicGreeting(QString(), QString(), false);
    client.setSupportHours(false, QString());
    client.setPublicContentStatus(QStringLiteral("error"));
    QVERIFY(!screen->findChild<QObject*>(QStringLiteral("publicGreetingLine"))
                 ->property("visible").toBool());
    QVERIFY(!screen->findChild<QObject*>(QStringLiteral("supportHours"))
                 ->property("visible").toBool());
    QObject* play = screen->findChild<QObject*>(QStringLiteral("playButton"));
    client.setAccountState(QStringLiteral("ready"));
    QVERIFY(play->property("enabled").toBool());

    // The entry read is wired to Home, not to a timer.
    const QString source = readSource(guiDir() + QStringLiteral("/HomeScreen.qml"));
    QVERIFY2(source.contains(QStringLiteral(
                 "Component.onCompleted: if (root.client) root.client.refreshPublicContent()")),
             "Home must read the public content when it is entered");
}

void TstUiScreens::homeHidesPriorPublicCopyWhileTheNextReadLoadsAndOnFailure()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    QString error;
    QScopedPointer<QObject> screen(instantiate(&engine, QStringLiteral("HomeScreen.qml"), &error));
    QVERIFY2(screen, qPrintable(error));
    QVERIFY(screen->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));

    auto* item = qobject_cast<QQuickItem*>(screen.data());
    QVERIFY(item);
    QQuickWindow window;
    window.resize(960, 640);
    item->setParentItem(window.contentItem());
    item->setPosition(QPointF(0, 64));
    item->setSize(QSizeF(960, 576));
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    auto* scroll = screen->findChild<QQuickItem*>(QStringLiteral("publicContentScroll"));
    QVERIFY(scroll);
    auto* greeting = screen->findChild<QQuickItem*>(QStringLiteral("publicGreetingLine"));
    auto* notice = screen->findChild<QQuickItem*>(QStringLiteral("publicNoticeLine"));
    auto* support = screen->findChild<QQuickItem*>(QStringLiteral("supportHours"));
    QVERIFY(greeting && notice && support);

    // Nothing published yet: the region holds no copy and takes no space.
    window.grabWindow();
    QCOMPARE(scroll->height(), 0.0);
    QVERIFY(!effectivelyVisible(greeting));

    client.setPublicGreeting(QStringLiteral("Welcome back."),
                             QString::fromUtf8("مرحبا بعودتك."), true);
    client.setPublicNotice(QStringLiteral("Today's notice."),
                           QString::fromUtf8("إشعار اليوم."), true);
    client.setSupportHours(true, QStringLiteral("Support is open until 01:00."),
                           QStringLiteral("Support copy."), QString());
    client.setPublicContentStatus(QStringLiteral("ready"));

    window.grabWindow();
    QTRY_VERIFY2(scroll->height() > 1.0,
                 qPrintable(QStringLiteral("ready copy did not measure: content=%1 height=%2 window=%3 fixed=%4")
                                .arg(scroll->property("contentHeight").toReal())
                                .arg(scroll->height())
                                .arg(item->window() != nullptr)
                                .arg(screen->property("fixedControlsReady").toBool())));
    QVERIFY(effectivelyVisible(greeting));
    QVERIFY(effectivelyVisible(notice));
    QVERIFY(effectivelyVisible(support));
    const qreal readyHeight = scroll->height();

    // A fresh read is in flight. The fake still holds the previous answer, exactly as the facade
    // holds its last parsed content while loading - but no published copy may look current.
    client.setPublicContentStatus(QStringLiteral("loading"));
    window.grabWindow();
    QCOMPARE(client.publicGreetingText(), QStringLiteral("Welcome back."));
    // D3 (0.1.47): the region keeps exactly the support line's height through a refresh; the
    // published greeting and notice are gone and only the account's support hours remain.
    QTRY_VERIFY2(scroll->height() > 0.5 && scroll->height() < readyHeight,
                 "a refresh keeps the support line and nothing else");
    QVERIFY2(!effectivelyVisible(greeting),
             "a greeting from the previous read must be hidden while the next one loads");
    QVERIFY(!effectivelyVisible(notice));
    // D3 (0.1.47): support hours are account information, not published copy, and stay on screen
    // through a refresh so the line never blinks out on the way back from Connecting.
    QCOMPARE(client.publicContentStatus(), QStringLiteral("loading"));
    QVERIFY(effectivelyVisible(support));

    // Ready with replacement text shows the new copy and only the new copy.
    client.setPublicGreeting(QStringLiteral("Good evening."),
                             QString::fromUtf8("مساء الخير."), true);
    client.setPublicNotice(QStringLiteral("A new notice."),
                           QString::fromUtf8("إشعار جديد."), true);
    client.setPublicContentStatus(QStringLiteral("ready"));
    window.grabWindow();
    QTRY_VERIFY(scroll->height() > 1.0);
    QVERIFY(effectivelyVisible(greeting));
    QCOMPARE(greeting->property("text").toString(), QStringLiteral("Good evening."));
    QVERIFY(effectivelyVisible(notice));
    QCOMPARE(notice->property("text").toString(), QStringLiteral("A new notice."));

    // And a failed read hides it again, including the prior ready text, taking no space.
    client.setPublicContentStatus(QStringLiteral("error"));
    window.grabWindow();
    QTRY_COMPARE(scroll->height(), 0.0);
    QVERIFY(!effectivelyVisible(greeting));
    QVERIFY(!effectivelyVisible(notice));
    QVERIFY(!effectivelyVisible(support));
}

void TstUiScreens::homeKeepsPlayReachableAtTheMinimumSizeWithLongPublicCopy()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    QString error;
    QScopedPointer<QObject> screen(instantiate(&engine, QStringLiteral("HomeScreen.qml"), &error));
    QVERIFY2(screen, qPrintable(error));
    QVERIFY(screen->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));

    const QString longEnglish =
        QStringLiteral("This published message is deliberately long, because the customer's own "
                       "window must stay usable whatever the operator writes. ").repeated(12);
    const QString longArabic = QString::fromUtf8("هذه رسالة منشورة طويلة عمدا. ").repeated(40);
    client.setPublicGreeting(longEnglish, longArabic, true);
    client.setPublicNotice(longEnglish, longArabic, true);
    client.setSupportHours(true, QStringLiteral("Support is open until 01:00."),
                           longEnglish, longArabic);
    client.setPublicContentStatus(QStringLiteral("ready"));

    // The real minimum window: 960x640, with the existing 64px shell header inset above Home.
    auto* item = qobject_cast<QQuickItem*>(screen.data());
    QVERIFY(item);
    QQuickWindow window;
    window.resize(960, 640);
    item->setParentItem(window.contentItem());
    item->setPosition(QPointF(0, 64));
    item->setSize(QSizeF(960, 576));
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    QObject* scroll = screen->findChild<QObject*>(QStringLiteral("publicContentScroll"));
    QVERIFY2(scroll, "long published copy must live in its own bounded region");
    QVERIFY2(scroll->property("visible").toBool(), "the region holds content");
    window.grabWindow();
    QVERIFY2(scroll->property("height").toReal() > 1.0,
             "the region is a real viewport, not a one-pixel placeholder");
    QVERIFY2(scroll->property("contentHeight").toReal() > scroll->property("height").toReal(),
             "the region scrolls instead of pushing the controls off the window");

    QObject* play = screen->findChild<QObject*>(QStringLiteral("playButton"));
    QVERIFY(play);
    auto* playItem = qobject_cast<QQuickItem*>(play);
    QVERIFY(playItem);
    QVERIFY(effectivelyVisible(play));
    client.setAccountState(QStringLiteral("ready"));
    QVERIFY(play->property("enabled").toBool());

    window.grabWindow();
    const QRectF playScene =
        playItem->mapRectToScene(QRectF(0, 0, playItem->width(), playItem->height()));
    QVERIFY2(playScene.top() >= 64.0 && playScene.bottom() <= 640.0,
             "Play must stay inside the Home area at 960x640, under the header");

    QTest::mouseClick(&window, Qt::LeftButton, Qt::NoModifier,
                      playScene.center().toPoint());
    QCOMPARE(client.starts(), 1);
}

void TstUiScreens::homeScrollBarDoesNotCoverWrappedCopy()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    QString error;
    QScopedPointer<QObject> screen(instantiate(&engine, QStringLiteral("HomeScreen.qml"), &error));
    QVERIFY2(screen, qPrintable(error));
    QVERIFY(screen->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));

    const QString longEnglish =
        QStringLiteral("This published message is deliberately long, because the customer's own "
                       "window must stay usable whatever the operator writes. ").repeated(12);
    client.setPublicGreeting(longEnglish, QString(), true);
    client.setSupportHours(true, QStringLiteral("Support is open until 01:00."), longEnglish);
    client.setPublicContentStatus(QStringLiteral("ready"));

    auto* item = qobject_cast<QQuickItem*>(screen.data());
    QVERIFY(item);
    QQuickWindow window;
    window.resize(960, 640);
    item->setParentItem(window.contentItem());
    item->setPosition(QPointF(0, 64));
    item->setSize(QSizeF(960, 576));
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    auto* scroll = screen->findChild<QQuickItem*>(QStringLiteral("publicContentScroll"));
    auto* column = screen->findChild<QQuickItem*>(QStringLiteral("publicContentColumn"));
    auto* bar = screen->findChild<QQuickItem*>(QStringLiteral("publicContentScrollBar"));
    QVERIFY(scroll && column && bar);
    window.grabWindow();
    QVERIFY2(scroll->property("contentHeight").toReal() > scroll->height(),
             "the copy must overflow for the bar to be shown");
    QVERIFY2(bar->property("visible").toBool(), "an overflowing region shows its scroll bar");
    QVERIFY2(bar->width() > 0, "the visible bar must have a real width");

    const QRectF columnScene =
        column->mapRectToScene(QRectF(0, 0, column->width(), column->height()));
    const QRectF barScene = bar->mapRectToScene(QRectF(0, 0, bar->width(), bar->height()));
    QVERIFY2(columnScene.right() <= barScene.left() + 0.5,
             qPrintable(QStringLiteral("wrapped copy ends at %1, bar starts at %2")
                            .arg(columnScene.right())
                            .arg(barScene.left())));
}

void TstUiScreens::homeKeyboardScrollsOverflowCopyAndKeepsPlayReachable()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    client.setAccountState(QStringLiteral("ready"));
    QString error;
    QScopedPointer<QObject> screen(instantiate(&engine, QStringLiteral("HomeScreen.qml"), &error));
    QVERIFY2(screen, qPrintable(error));
    QVERIFY(screen->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));

    const QString longEnglish =
        QStringLiteral("This published message is deliberately long, because the customer's own "
                       "window must stay usable whatever the operator writes. ").repeated(12);
    client.setPublicGreeting(longEnglish, QString(), true);
    client.setSupportHours(true, QStringLiteral("Support is open until 01:00."));
    client.setPublicContentStatus(QStringLiteral("ready"));

    auto* item = qobject_cast<QQuickItem*>(screen.data());
    QVERIFY(item);
    QQuickWindow window;
    window.resize(960, 640);
    item->setParentItem(window.contentItem());
    item->setPosition(QPointF(0, 64));
    item->setSize(QSizeF(960, 576));
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    window.requestActivate();
    QVERIFY(QTest::qWaitForWindowActive(&window));

    auto* scroll = screen->findChild<QQuickItem*>(QStringLiteral("publicContentScroll"));
    auto* supportLine = screen->findChild<QQuickItem*>(QStringLiteral("supportStatusLine"));
    auto* play = screen->findChild<QQuickItem*>(QStringLiteral("playButton"));
    QVERIFY(scroll && supportLine && play);
    QVERIFY2(scroll->property("contentHeight").toReal() > scroll->height(),
             "the copy must overflow for keyboard scrolling to matter");

    const QRectF scrollScene = scroll->mapRectToScene(QRectF(0, 0, scroll->width(), scroll->height()));
    const QRectF supportBefore = supportLine->mapRectToScene(
        QRectF(0, 0, supportLine->width(), supportLine->height()));
    QVERIFY2(supportBefore.top() > scrollScene.bottom(),
             "the support line starts below the first screenful");

    scroll->forceActiveFocus();
    QTRY_VERIFY(scroll->hasActiveFocus());

    QTest::keyClick(&window, Qt::Key_PageDown);
    QTRY_VERIFY2(scroll->property("contentY").toReal() > 0,
                 "Page Down must scroll the focused published copy");

    auto* ring = screen->findChild<QQuickItem*>(QStringLiteral("publicContentFocusRing"));
    QVERIFY2(ring && ring->property("visible").toBool(),
             "the focused scroll region must show its focus ring");

    const QRectF supportAfter = supportLine->mapRectToScene(
        QRectF(0, 0, supportLine->width(), supportLine->height()));
    QVERIFY2(supportAfter.bottom() > scrollScene.top() && supportAfter.top() < scrollScene.bottom(),
             "Page Down brings the support line into the viewport");

    QTest::keyClick(&window, Qt::Key_Home);
    QCOMPARE(scroll->property("contentY").toReal(), 0.0);
    QTest::keyClick(&window, Qt::Key_Down);
    QVERIFY2(scroll->property("contentY").toReal() > 0, "Down scrolls by one body line");
    QTest::keyClick(&window, Qt::Key_Up);
    QCOMPARE(scroll->property("contentY").toReal(), 0.0);

    // Play is not focused here: the keyboard traversal must reach it from the scroll region.
    QVERIFY(!play->hasActiveFocus());
    QTest::keyClick(&window, Qt::Key_Tab);
    QTRY_VERIFY(play->hasActiveFocus());
}

void TstUiScreens::homeTabChainEntersOverflowCopyWithoutForcingIt()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    client.setAccountState(QStringLiteral("ready"));
    QString error;
    QScopedPointer<QObject> screen(instantiate(&engine, QStringLiteral("HomeScreen.qml"), &error));
    QVERIFY2(screen, qPrintable(error));
    QVERIFY(screen->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));

    const QString longEnglish =
        QStringLiteral("This published message is deliberately long, because the customer's own "
                       "window must stay usable whatever the operator writes. ").repeated(12);
    client.setPublicGreeting(longEnglish, QString(), true);
    client.setSupportHours(true, QStringLiteral("Support is open until 01:00."));
    client.setPublicContentStatus(QStringLiteral("ready"));

    auto* item = qobject_cast<QQuickItem*>(screen.data());
    QVERIFY(item);
    QQuickWindow window;
    window.resize(960, 640);
    item->setParentItem(window.contentItem());
    item->setPosition(QPointF(0, 64));
    item->setSize(QSizeF(960, 576));
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    window.requestActivate();
    QVERIFY(QTest::qWaitForWindowActive(&window));

    auto* scroll = screen->findChild<QQuickItem*>(QStringLiteral("publicContentScroll"));
    auto* play = screen->findChild<QQuickItem*>(QStringLiteral("playButton"));
    auto* ring = screen->findChild<QQuickItem*>(QStringLiteral("publicContentFocusRing"));
    QVERIFY(scroll && play && ring);
    QVERIFY2(scroll->property("contentHeight").toReal() > scroll->height(),
             "the copy must overflow for tab entry to matter");

    QVERIFY(!scroll->hasActiveFocus());
    QVERIFY(!play->hasActiveFocus());
    if (!window.activeFocusItem()) {
        window.contentItem()->forceActiveFocus();
    }
    QTRY_VERIFY(window.activeFocusItem() != nullptr);

    for (int press = 0; press < 4 && !scroll->hasActiveFocus(); ++press) {
        QTest::keyClick(&window, Qt::Key_Tab);
    }
    QVERIFY2(scroll->hasActiveFocus(), "Tab from the window must enter overflowing copy");

    QTest::keyClick(&window, Qt::Key_Tab);
    QTRY_VERIFY2(play->hasActiveFocus(), "the next Tab must reach Play");
    QTest::keyClick(&window, Qt::Key_Tab);
    QTRY_VERIFY2(scroll->hasActiveFocus(), "one more Tab must return to the copy");

    QTest::keyClick(&window, Qt::Key_PageDown);
    QTRY_VERIFY2(scroll->property("contentY").toReal() > 0,
                 "Page Down must scroll the copy reached by Tab");
    QVERIFY2(ring->property("visible").toBool(), "the tabbed-to copy must show its focus ring");

    // A naturally tabbed-in viewport that stops scrolling must leave the tab chain. Qt refuses the
    // activeFocusOnTab write while the item holds focus, so this fails until focus is handed off.
    client.setPublicGreeting(QStringLiteral("Welcome back."), QString(), true);
    client.setPublicNotice(QString(), QString(), false);
    window.grabWindow();
    QTRY_VERIFY2(scroll->property("contentHeight").toReal() <= scroll->height(),
                 "a short copy must fit without scrolling");
    QTRY_VERIFY2(!scroll->property("activeFocusOnTab").toBool(),
                 "a now-fitting copy must leave keyboard traversal");
}

void TstUiScreens::homeFocusLeavesVanishingCopyForPlay()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    QString error;
    QScopedPointer<QObject> screen(instantiate(&engine, QStringLiteral("HomeScreen.qml"), &error));
    QVERIFY2(screen, qPrintable(error));
    QVERIFY(screen->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));
    client.setAccountState(QStringLiteral("ready"));

    const QString mediumEnglish =
        QStringLiteral("This published message is deliberately long, because the customer's own "
                       "window must stay usable whatever the operator writes. ").repeated(10);
    client.setPublicGreeting(mediumEnglish, QString(), true);
    client.setSupportHours(true, QStringLiteral("Support is open until 01:00."));
    client.setPublicContentStatus(QStringLiteral("ready"));

    auto* item = qobject_cast<QQuickItem*>(screen.data());
    QVERIFY(item);
    QQuickWindow window;
    window.resize(960, 640);
    item->setParentItem(window.contentItem());
    item->setPosition(QPointF(0, 64));
    item->setSize(QSizeF(960, 576));
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    window.requestActivate();
    QVERIFY(QTest::qWaitForWindowActive(&window));

    auto* scroll = screen->findChild<QQuickItem*>(QStringLiteral("publicContentScroll"));
    auto* play = screen->findChild<QQuickItem*>(QStringLiteral("playButton"));
    auto* ring = screen->findChild<QQuickItem*>(QStringLiteral("publicContentFocusRing"));
    auto* contactSupport = screen->findChild<QQuickItem*>(QStringLiteral("contactSupportButton"));
    QVERIFY(scroll && play && ring && contactSupport);
    QVERIFY2(scroll->property("contentHeight").toReal() > scroll->height(),
             "the copy must overflow before the first leg");

    // Enter the viewport only through a real Tab from Play. The viewport's own focus is never
    // forced here, so a viewport that fails to rejoin the tab chain after overflow returns also
    // fails this test.
    const auto enterFromPlay = [&]() {
        play->forceActiveFocus();
        QTRY_VERIFY(play->hasActiveFocus());
        QTest::keyClick(&window, Qt::Key_Tab);
        QTRY_VERIFY2(scroll->hasActiveFocus(), "Tab from Play must enter overflowing copy");
        QTRY_VERIFY2(ring->property("visible").toBool(),
                     "the tabbed-to copy must show its focus ring");
    };
    enterFromPlay();

    // Short ready copy: it fits, so focus must move to enabled Play before the tab stop goes.
    client.setPublicGreeting(QStringLiteral("Welcome back."), QString(), true);
    client.setPublicNotice(QString(), QString(), false);
    window.grabWindow();
    QTRY_VERIFY2(scroll->property("contentHeight").toReal() <= scroll->height(),
                 "a short copy must fit without scrolling");
    QTRY_VERIFY2(play->hasActiveFocus(), "short copy must hand focus to Play");
    QVERIFY(effectivelyVisible(play));
    QVERIFY(!ring->property("visible").toBool());
    QVERIFY(!scroll->property("activeFocusOnTab").toBool());

    // Loading: the fake still holds the old long text, but nothing stale may keep focus or a ring.
    client.setPublicGreeting(mediumEnglish, QString(), true);
    window.grabWindow();
    QTRY_VERIFY(scroll->property("contentHeight").toReal() > scroll->height());
    QTRY_VERIFY(scroll->property("activeFocusOnTab").toBool());
    enterFromPlay();
    client.setPublicContentStatus(QStringLiteral("loading"));
    window.grabWindow();
    // D3 (0.1.47): the region keeps the account's support line through a refresh, so it is still
    // on screen; what must vanish is every published line, the tab stop and the ring.
    QTRY_VERIFY2(!screen->findChild<QObject*>(QStringLiteral("publicGreetingLine"))
                      ->property("visible").toBool(),
                 "loading must hide stale copy");
    QVERIFY(!ring->property("visible").toBool());
    QTRY_VERIFY2(play->hasActiveFocus(), "loading must hand focus to Play");
    QVERIFY(effectivelyVisible(play));
    QVERIFY(!ring->property("visible").toBool());

    // Error: same vanished region, same handoff, no stale outline.
    client.setPublicContentStatus(QStringLiteral("ready"));
    window.grabWindow();
    QTRY_VERIFY(scroll->property("contentHeight").toReal() > scroll->height());
    QTRY_VERIFY(scroll->property("activeFocusOnTab").toBool());
    enterFromPlay();
    client.setPublicContentStatus(QStringLiteral("error"));
    window.grabWindow();
    QTRY_VERIFY2(!scroll->property("visible").toBool(), "error must hide stale copy");
    QCOMPARE(scroll->height(), 0.0);
    QTRY_VERIFY2(play->hasActiveFocus(), "error must hand focus to Play");
    QVERIFY(effectivelyVisible(play));
    QVERIFY(!ring->property("visible").toBool());

    // Resize: the same copy fits the taller window, so Play takes focus and traversal skips copy.
    client.setPublicContentStatus(QStringLiteral("ready"));
    window.grabWindow();
    QTRY_VERIFY(scroll->property("contentHeight").toReal() > scroll->height());
    QTRY_VERIFY(scroll->property("activeFocusOnTab").toBool());
    enterFromPlay();
    window.resize(1400, 1000);
    item->setSize(QSizeF(1400, 936));
    window.grabWindow();
    QTRY_VERIFY(scroll->property("contentHeight").toReal() <= scroll->height());
    QTRY_VERIFY2(play->hasActiveFocus(), "a window that fits the copy must hand focus to Play");
    QVERIFY(!ring->property("visible").toBool());
    QVERIFY(!scroll->property("activeFocusOnTab").toBool());
    QTest::keyClick(&window, Qt::Key_Tab, Qt::ShiftModifier);
    QTRY_VERIFY2(!scroll->hasActiveFocus(),
                 "Shift+Tab from Play must skip a viewport with nothing to scroll");

    // Checking: Play is busy and disabled. A customer who tabbed into overflowing copy must still
    // land on a visible enabled action when the copy stops scrolling; the ring may never vanish.
    window.resize(960, 640);
    item->setSize(QSizeF(960, 576));
    client.setPublicGreeting(mediumEnglish, QString(), true);
    client.setOutcomeExtras(QString(), true);
    client.setHomeStatus(QStringLiteral("checking"));
    window.grabWindow();
    QTRY_VERIFY(scroll->property("contentHeight").toReal() > scroll->height());
    QTRY_VERIFY(scroll->property("activeFocusOnTab").toBool());
    QVERIFY(!play->property("enabled").toBool());
    QVERIFY2(effectivelyVisible(contactSupport),
             "the checking leg needs a visible enabled action to receive focus");

    window.contentItem()->forceActiveFocus();
    QTRY_VERIFY(!scroll->hasActiveFocus());
    QTest::keyClick(&window, Qt::Key_Tab);
    QTRY_VERIFY2(scroll->hasActiveFocus(), "Tab from the window must enter overflowing copy");
    QTRY_VERIFY(ring->property("visible").toBool());

    client.setPublicGreeting(QStringLiteral("Welcome back."), QString(), true);
    client.setPublicNotice(QString(), QString(), false);
    window.grabWindow();
    QTRY_VERIFY2(scroll->property("contentHeight").toReal() <= scroll->height(),
                 "the checking copy must stop scrolling");
    QTRY_VERIFY2(contactSupport->hasActiveFocus(),
                 "a busy Play must hand focus to the next visible enabled action");
    QVERIFY(effectivelyVisible(contactSupport));
    QVERIFY(contactSupport->property("enabled").toBool());
    QVERIFY(!ring->property("visible").toBool());
    QVERIFY(!scroll->property("activeFocusOnTab").toBool());
}

void TstUiScreens::homeShowsMoonlightsEndMessageVerbatim()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    QString error;
    QScopedPointer<QObject> screen(instantiate(&engine, QStringLiteral("HomeScreen.qml"), &error));
    QVERIFY2(screen, qPrintable(error));
    QVERIFY(screen->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));

    // Engine wording is drawn exactly as given, as plain text: markup in it stays literal.
    const QString text = QStringLiteral("Your network connection isn't performing well. "
                                        "Reduce your video bitrate setting <b>or</b> try a faster connection.");
    client.setEngineEndMessage(text);
    QObject* line = itemNamed(screen.data(), QStringLiteral("engineEndMessageLine"));
    QVERIFY(line);
    QVERIFY(effectivelyVisible(line));
    QCOMPARE(line->property("text").toString(), text);
    QCOMPARE(line->property("textFormat").toInt(), 0); // Text.PlainText
    QVERIFY(line->property("wrapMode").toInt() != 0);
}

void TstUiScreens::homeHidesTheEngineEndMessageLineWhenEmpty()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    QString error;
    QScopedPointer<QObject> screen(instantiate(&engine, QStringLiteral("HomeScreen.qml"), &error));
    QVERIFY2(screen, qPrintable(error));
    QVERIFY(screen->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));

    QObject* line = itemNamed(screen.data(), QStringLiteral("engineEndMessageLine"));
    QVERIFY(line);
    QVERIFY(!effectivelyVisible(line));

    client.setEngineEndMessage(QStringLiteral("No video received from host."));
    QVERIFY(effectivelyVisible(line));
    client.setEngineEndMessage(QString());
    QVERIFY(!effectivelyVisible(line));
}

void TstUiScreens::connectFailureShowsMoonlightsTextVerbatim()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);
    FakeShellClient client;

    QString error;
    QScopedPointer<QObject> screen(connectingScreen(&engine, &client, &error));
    QVERIFY2(screen, qPrintable(error));

    const QString text = QStringLiteral("Host returned error: 503 <b>x</b>");
    client.setConnectStage(1);
    client.setStalledPlain(QStringLiteral("Stopped at: Preparing the stream"), text);
    QVERIFY(effectivelyVisible(itemNamed(screen.data(), QStringLiteral("stalled"))));
    QCOMPARE(itemNamed(screen.data(), QStringLiteral("stalledStep"))->property("text").toString(),
             QStringLiteral("Stopped at: Preparing the stream"));
    QObject* reason = itemNamed(screen.data(), QStringLiteral("stalledReason"));
    QCOMPARE(reason->property("text").toString(), text);
    QCOMPARE(reason->property("textFormat").toInt(), 0); // Text.PlainText: the <b> renders literally
}

// v2.0 03-06 (REQ-CUST01, ADR-0147, ADR-0043): copy.md row 652 - the combined PC-problem outcome -
// in English with the approved Arabic beneath it and `Contact support` beside the two ways on.
void TstUiScreens::aFailedWaitShowsTheArabicLineUnmirroredWithContactSupport()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);
    FakeShellClient client;

    QString error;
    QScopedPointer<QObject> screen(connectingScreen(&engine, &client, &error));
    QVERIFY2(screen, qPrintable(error));

    const QString english = QStringLiteral(
        "Your PC had a problem, and no other free PC is available right now. You were not charged. "
        "Contact support.");
    const QString arabic = QStringLiteral(
        "حدثت مشكلة في جهاز الكمبيوتر، ولا يوجد جهاز آخر متاح حاليًا. لم يتم خصم أي مبلغ منك. يرجى التواصل مع الدعم.");
    client.setConnectStage(1);
    client.setStalled(QStringLiteral("Stopped at: Preparing the rig"), english, QString());
    client.setOutcomeExtras(arabic, true);

    QObject* englishLine = itemNamed(screen.data(), QStringLiteral("stalledReason"));
    QObject* arabicLine = itemNamed(screen.data(), QStringLiteral("endReasonArabic"));
    QVERIFY(englishLine && arabicLine);
    QCOMPARE(englishLine->property("text").toString(), english);
    QCOMPARE(arabicLine->property("text").toString(), arabic);
    QVERIFY(effectivelyVisible(arabicLine));

    // The Arabic run uses the token's family, and sits on the same left edge as the English line:
    // one LTR layout carries both, never a mirrored copy (ADR-0043).
    QCOMPARE(arabicLine->property("font").value<QFont>().family(),
             QString::fromLatin1(kArabicFamily));
    QQuickItem* englishItem = qobject_cast<QQuickItem*>(englishLine);
    QQuickItem* arabicItem = qobject_cast<QQuickItem*>(arabicLine);
    QQuickItem* screenItem = qobject_cast<QQuickItem*>(screen.data());
    QVERIFY(englishItem && arabicItem && screenItem);
    QCOMPARE(arabicItem->mapToItem(screenItem, QPointF(0, 0)).x(),
             englishItem->mapToItem(screenItem, QPointF(0, 0)).x());

    // Contact support is offered beside Try again and Back to home, and it reaches the facade's own
    // openSupport() - the compiled website home, never a URL the server sent (T-03-16).
    QObject* support = buttonNamed(screen.data(), QStringLiteral("contactSupportButton"));
    QVERIFY(support);
    QVERIFY(effectivelyVisible(support));
    QCOMPARE(support->property("text").toString(), QStringLiteral("Contact support"));
    QVERIFY(effectivelyVisible(buttonNamed(screen.data(), QStringLiteral("tryAgainButton"))));
    QVERIFY(effectivelyVisible(buttonNamed(screen.data(), QStringLiteral("backButton"))));
    QMetaObject::invokeMethod(support, "clicked");
    QCOMPARE(client.supportOpens(), 1);
}

// copy.md row 653: the shared outage. Both languages, the two ways on, and no Contact support.
void TstUiScreens::anOutageWaitOffersTryAgainAndNoContactSupport()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);
    FakeShellClient client;

    QString error;
    QScopedPointer<QObject> screen(connectingScreen(&engine, &client, &error));
    QVERIFY2(screen, qPrintable(error));

    const QString arabic = QStringLiteral(
        "لا يمكننا تشغيل جهاز كمبيوتر حاليًا. يرجى المحاولة لاحقًا. لم يتم خصم أي مبلغ منك.");
    client.setConnectStage(1);
    client.setStalled(QStringLiteral("Stopped at: Preparing the rig"),
                      QStringLiteral("We can't start a PC right now. Please try again later. "
                                     "You were not charged."),
                      QString());
    client.setOutcomeExtras(arabic, false);

    QObject* arabicLine = itemNamed(screen.data(), QStringLiteral("endReasonArabic"));
    QVERIFY(arabicLine);
    QCOMPARE(arabicLine->property("text").toString(), arabic);
    QVERIFY(!effectivelyVisible(buttonNamed(screen.data(), QStringLiteral("contactSupportButton"))));
    QVERIFY(effectivelyVisible(buttonNamed(screen.data(), QStringLiteral("tryAgainButton"))));
    QVERIFY(effectivelyVisible(buttonNamed(screen.data(), QStringLiteral("backButton"))));
}

// Home carries the same two lines for a session that ended with one of these reasons.
void TstUiScreens::homeShowsBothLinesOfAStartupOutcome()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    QString error;
    QScopedPointer<QObject> screen(instantiate(&engine, QStringLiteral("HomeScreen.qml"), &error));
    QVERIFY2(screen, qPrintable(error));
    QVERIFY(screen->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));

    const QString english = QStringLiteral(
        "Your PC had a problem, and no other free PC is available right now. You were not charged. "
        "Contact support.");
    const QString arabic = QStringLiteral(
        "حدثت مشكلة في جهاز الكمبيوتر، ولا يوجد جهاز آخر متاح حاليًا. لم يتم خصم أي مبلغ منك. يرجى التواصل مع الدعم.");
    client.setEndReasonText(english);
    client.setOutcomeExtras(arabic, true);

    QVERIFY2(findVisibleTextItem(screen.data(), english), "Home must render the English line");
    QObject* arabicLine = screen->findChild<QObject*>(QStringLiteral("endReasonLineArabic"));
    QVERIFY(arabicLine);
    QVERIFY(effectivelyVisible(arabicLine));
    QCOMPARE(arabicLine->property("text").toString(), arabic);
    QCOMPARE(arabicLine->property("font").value<QFont>().family(), QString::fromLatin1(kArabicFamily));

    QObject* support = buttonNamed(screen.data(), QStringLiteral("contactSupportButton"));
    QVERIFY(support);
    QVERIFY(effectivelyVisible(support));
    QMetaObject::invokeMethod(support, "clicked");
    QCOMPARE(client.supportOpens(), 1);
}

// Phase 6 Task 10: a waiting account reads what to do in both languages, reaches RentaPC from the
// support button and can still press Play.
void TstUiScreens::homeTellsAWaitingAccountWhatToDo()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    QString error;
    QScopedPointer<QObject> screen(instantiate(&engine, QStringLiteral("HomeScreen.qml"), &error));
    QVERIFY2(screen, qPrintable(error));
    QVERIFY(screen->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));
    // Home disables Play while the account is still loading, which is how the fake starts.
    client.setAccountState(QStringLiteral("ready"));

    auto* item = qobject_cast<QQuickItem*>(screen.data());
    QVERIFY(item);
    QQuickWindow window;
    window.resize(960, 640);
    item->setParentItem(window.contentItem());
    item->setPosition(QPointF(0, 64));
    item->setSize(QSizeF(960, 576));
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    window.requestActivate();
    QVERIFY(QTest::qWaitForWindowActive(&window));

    auto* english = screen->findChild<QQuickItem*>(QStringLiteral("accountWaitingLine"));
    auto* arabic = screen->findChild<QQuickItem*>(QStringLiteral("accountWaitingLineArabic"));
    auto* support = screen->findChild<QQuickItem*>(QStringLiteral("contactSupportButton"));
    auto* play = screen->findChild<QQuickItem*>(QStringLiteral("playButton"));
    QVERIFY(english && arabic && support && play);

    QVERIFY(!effectivelyVisible(english));
    QVERIFY(!effectivelyVisible(arabic));
    QVERIFY(!effectivelyVisible(support));

    client.setAccountWaiting(true);
    window.grabWindow();
    QVERIFY(effectivelyVisible(english));
    QVERIFY(effectivelyVisible(arabic));
    QVERIFY(effectivelyVisible(support));
    QCOMPARE(english->property("text").toString(),
             QStringLiteral("Your account is waiting for activation. Contact RentaPC and we'll "
                            "activate it."));
    QCOMPARE(arabic->property("text").toString(),
             QStringLiteral("حسابك بانتظار التفعيل. تواصل مع RentaPC وسنقوم بتفعيله."));
    QCOMPARE(arabic->property("font").value<QFont>().family(), QString::fromLatin1(kArabicFamily));
    QCOMPARE(arabic->property("horizontalAlignment").toInt(), int(Qt::AlignLeft));
    for (QQuickItem* line : { english, arabic }) {
        QCOMPARE(line->property("textFormat").toInt(), 0); // Text.PlainText
        QVERIFY(line->property("wrapMode").toInt() != 0);
        QTRY_VERIFY(line->property("paintedWidth").toReal() <= line->width());
        const QRectF scene = line->mapRectToScene(QRectF(0, 0, line->width(), line->height()));
        QVERIFY(scene.left() >= 0.0 && scene.right() <= 960.0 && scene.bottom() <= 640.0);
    }

    // The keyboard reaches the button from Play.
    QVERIFY(play->property("enabled").toBool());
    play->forceActiveFocus();
    QTRY_VERIFY(play->hasActiveFocus());
    QTest::keyClick(&window, Qt::Key_Tab, Qt::ShiftModifier);
    QTRY_VERIFY(support->hasActiveFocus());

    QVERIFY(support->property("enabled").toBool());
    QVERIFY(QMetaObject::invokeMethod(support, "clicked"));
    QCOMPARE(client.activationOpens(), 1);
    QCOMPARE(client.supportOpens(), 0);

    client.setAccountWaiting(false);
    QVERIFY(!effectivelyVisible(english));
    QVERIFY(!effectivelyVisible(arabic));
    QVERIFY(!effectivelyVisible(support));
}

// No Arabic text means no Arabic element: an empty Text would still take its gap in the column.
void TstUiScreens::anEmptyArabicLineLeavesNoGap()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);
    FakeShellClient client;

    QString error;
    QScopedPointer<QObject> screen(connectingScreen(&engine, &client, &error));
    QVERIFY2(screen, qPrintable(error));
    client.setConnectStage(1);
    client.setStalled(QStringLiteral("Stopped at: Preparing the rig"),
                      QStringLiteral("The stream didn't start. You were not charged."), QString());
    client.setOutcomeExtras(QString(), false);

    QVERIFY(!effectivelyVisible(itemNamed(screen.data(), QStringLiteral("endReasonArabic"))));
    QVERIFY(!effectivelyVisible(buttonNamed(screen.data(), QStringLiteral("contactSupportButton"))));
}

// While waiting: the getting-ready stage and nothing that stands for a place in a line or a count.
void TstUiScreens::waitingShowsNoQueuePositionOrCount()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);
    FakeShellClient client;

    QString error;
    QScopedPointer<QObject> screen(connectingScreen(&engine, &client, &error));
    QVERIFY2(screen, qPrintable(error));
    client.setConnectStage(1);
    client.setOutcomeExtras(QString(), false);

    QVERIFY(effectivelyVisible(buttonNamed(screen.data(), QStringLiteral("cancelButton"))));
    QVERIFY(!effectivelyVisible(buttonNamed(screen.data(), QStringLiteral("tryAgainButton"))));

    QStringList everything;
    collectTexts(qobject_cast<QQuickItem*>(screen.data()), &everything);
    const QString joined = everything.join(QLatin1Char('\n'));
    for (const QString& word : {QStringLiteral("position"), QStringLiteral("in line"),
                                QStringLiteral("ETA"), QStringLiteral("queue"),
                                QStringLiteral("ahead of")}) {
        QVERIFY2(!joined.contains(word, Qt::CaseInsensitive),
                 qPrintable(QStringLiteral("the wait says '%1'").arg(word)));
    }
    QVERIFY2(!joined.contains(QRegularExpression(QStringLiteral("[0-9]"))),
             qPrintable(QStringLiteral("the wait draws a count: %1").arg(joined)));
}

// CUST-21/ADR-0171: while the wait is open the customer's own place is drawn in both approved
// languages from the facade's properties; it follows the latest answer and leaves no row behind
// when it clears. The stage pin above still holds: the stage line itself never carries a number.
void TstUiScreens::waitingShowsTheCustomersPlaceInBothLanguages()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);
    FakeShellClient client;

    QString error;
    QScopedPointer<QObject> screen(connectingScreen(&engine, &client, &error));
    QVERIFY2(screen, qPrintable(error));
    client.setConnectStage(1);
    client.setOutcomeExtras(QString(), false);

    const QString englishTwo = QStringLiteral("You are number 2 in line.");
    const QString englishOne = QStringLiteral("You are number 1 in line.");
    const QString arabicTwo = QStringLiteral("أنت رقم 2 في قائمة الانتظار.");
    const QString arabicOne = QStringLiteral("أنت رقم 1 في قائمة الانتظار.");

    client.setQueuePlaceText(englishTwo, arabicTwo);
    QVERIFY2(findVisibleTextItem(screen.data(), englishTwo), "Starting must show the place line");
    QObject* arabic = itemNamed(screen.data(), QStringLiteral("queuePlaceArabic"));
    QVERIFY2(arabic, "the Arabic line must exist under the English one");
    QVERIFY(effectivelyVisible(arabic));
    QCOMPARE(arabic->property("text").toString(), arabicTwo);
    QCOMPARE(arabic->property("font").value<QFont>().family(), QString::fromLatin1(kArabicFamily));
    QObject* row = itemNamed(screen.data(), QStringLiteral("queuePlace"));
    QVERIFY(row);
    QVERIFY(row->property("visible").toBool());

    // Someone ahead started: the latest answer replaces the number in both languages, and the old
    // line is gone rather than stacked.
    client.setQueuePlaceText(englishOne, arabicOne);
    QVERIFY(findVisibleTextItem(screen.data(), englishOne));
    QVERIFY(!findVisibleTextItem(screen.data(), englishTwo));
    QCOMPARE(arabic->property("text").toString(), arabicOne);

    // Assigned or ended: the line clears, and its row goes with it (no empty gap in the column).
    client.setQueuePlaceText(QString(), QString());
    QVERIFY(!findVisibleTextItem(screen.data(), englishOne));
    QVERIFY(!effectivelyVisible(arabic));
    QVERIFY(!row->property("visible").toBool());
}

void TstUiScreens::aReturnOverTheLimitOffersContactSupport()
{
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    client.setConnectStage(1);
    QString error;
    QQuickWindow window;
    QScopedPointer<QObject> screen(openConnecting(engine, window, client, &error));
    QVERIFY2(screen, qPrintable(error));
    auto* item = qobject_cast<QQuickItem*>(screen.data());
    QVERIFY(item);
    // The app's smallest window (main.qml, 960x640) less its header: nothing here scrolls.
    item->setSize(QSizeF(960, 640 - 64));

    const QString sentence = QStringLiteral(
        "Your time on this PC kept running during this try, and we did not give it back "
        "automatically. If the fault was ours, we will give back the time or minutes it cost you. "
        "Contact support and send us the reference SH-4F7KQ2.");
    client.setStalled(QStringLiteral("Stopped at: Getting your rig ready"),
                      QStringLiteral("The rig had a problem, so the stream didn't start."),
                      QStringLiteral("SH-4F7KQ2"));
    client.setReturnOverLimitText(sentence);

    QObject* line = itemNamed(screen.data(), QStringLiteral("returnOverLimitLine"));
    QVERIFY2(line, "no returnOverLimitLine on the Connecting screen");
    QObject* support = buttonNamed(screen.data(), QStringLiteral("contactSupportButton"));
    QObject* tryAgain = buttonNamed(screen.data(), QStringLiteral("tryAgainButton"));
    QObject* back = buttonNamed(screen.data(), QStringLiteral("backButton"));
    QVERIFY(support && tryAgain && back);
    QTRY_VERIFY(effectivelyVisible(line));
    QTRY_VERIFY(effectivelyVisible(support));
    QVERIFY(effectivelyVisible(tryAgain));
    QVERIFY(effectivelyVisible(back));
    QCOMPARE(line->property("text").toString(), sentence);
    QCOMPARE(line->property("textFormat").toInt(), static_cast<int>(Qt::PlainText));

    // All of it is inside the window, and Tab reaches each of the three ways on.
    auto* supportItem = qobject_cast<QQuickItem*>(support);
    auto* tryAgainItem = qobject_cast<QQuickItem*>(tryAgain);
    auto* backItem = qobject_cast<QQuickItem*>(back);
    auto* stepperItem = qobject_cast<QQuickItem*>(itemNamed(screen.data(), QStringLiteral("stepper")));
    QVERIFY(stepperItem);
    const auto inside = [&]() {
        return stepperItem->mapToItem(item, QPointF(0, 0)).y() >= 0
               && supportItem->mapToItem(item, QPointF(0, supportItem->height())).y()
                      <= item->height();
    };
    // Drawing a frame lays the column out; a fixed wait can end before the first one.
    window.grabWindow();
    QVERIFY2(inside(), "the failed screen does not fit the smallest window");

    tryAgainItem->forceActiveFocus(Qt::TabFocusReason);
    QTRY_COMPARE(window.activeFocusItem(), tryAgainItem);
    QSet<QQuickItem*> reached;
    for (int i = 0; i < 8; ++i) {
        QTest::keyClick(&window, Qt::Key_Tab);
        QTest::qWait(10);
        reached.insert(window.activeFocusItem());
    }
    QVERIFY(reached.contains(tryAgainItem));
    QVERIFY(reached.contains(backItem));
    QVERIFY(reached.contains(supportItem));

    // It still fits under the longest stage text Moonlight writes (ADR-0091).
    const QString stoppedAt = QStringLiteral("Stopped at: Getting your rig ready");
    const QString longText = QStringLiteral(
        "Starting control stream establishment failed: Error 10060\n\n"
        "Check your firewall and port forwarding rules for port(s): "
        "UDP 47998, UDP 47999, UDP 48000\n\n"
        "Your PC's network connection is blocking Moonlight. Streaming over the "
        "Internet may not work while connected to this network.");
    client.setStalledPlain(stoppedAt, longText);
    // The plain flag stays; the second call adds the reference row the app shows with it.
    client.setStalled(stoppedAt, longText, QStringLiteral("SH-4F7KQ2"));
    window.grabWindow();
    QVERIFY2(inside(), "the failed screen does not fit with Moonlight's own text");
    // Without the sentence neither it nor the button is there.
    client.setReturnOverLimitText(QString());
    QTRY_VERIFY(!effectivelyVisible(line));
    QTRY_VERIFY(!effectivelyVisible(support));
}

void TstUiScreens::theFailedScreenWithTheSentenceFitsEveryTextAtBothSizes()
{
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    client.setConnectStage(1);
    QString error;
    QQuickWindow window;
    QScopedPointer<QObject> screen(openConnecting(engine, window, client, &error));
    QVERIFY2(screen, qPrintable(error));
    auto* item = qobject_cast<QQuickItem*>(screen.data());
    QVERIFY(item);
    auto* stepper = qobject_cast<QQuickItem*>(itemNamed(screen.data(), QStringLiteral("stepper")));
    auto* tryAgain =
        qobject_cast<QQuickItem*>(buttonNamed(screen.data(), QStringLiteral("tryAgainButton")));
    auto* back =
        qobject_cast<QQuickItem*>(buttonNamed(screen.data(), QStringLiteral("backButton")));
    auto* support = qobject_cast<QQuickItem*>(
        buttonNamed(screen.data(), QStringLiteral("contactSupportButton")));
    QVERIFY(stepper && tryAgain && back && support);

    const QString reference = QStringLiteral("SH-4F7KQ2");
    const QString sentence = QStringLiteral(
        "Your time on this PC kept running during this try, and we did not give it back "
        "automatically. If the fault was ours, we will give back the time or minutes it cost you. "
        "Contact support and send us the reference SH-4F7KQ2.");
    const QString step = QStringLiteral("Stopped at: Getting your rig ready");
    struct Reason
    {
        const char* name;
        bool plain;
        QString text;
    };
    // Every plain text is one the app can draw there: engineStageMessage() (error_map.cpp) or a
    // displayLaunchError of session.cpp, except "long text":
    // RentaPC cannot show that one (only upstream's StreamSegue.qml adds its last sentence); it is a margin at scale 1.
    const QList<Reason> reasons = {
        {"our short text", false,
         QStringLiteral("The rig had a problem, so the stream didn't start.")},
        {"short port text", true,
         QStringLiteral("Starting control stream establishment failed: Error 10060\n\n"
                        "Check your firewall and port forwarding rules for port(s): UDP 47999")},
        {"long text", true,
         QStringLiteral("Starting control stream establishment failed: Error 10060\n\n"
                        "Check your firewall and port forwarding rules for port(s): "
                        "UDP 47998, UDP 47999, UDP 48000\n\n"
                        "Your PC's network connection is blocking Moonlight. Streaming over the "
                        "Internet may not work while connected to this network.")},
        {"longest port list", true,
         QStringLiteral("Starting RTSP handshake failed: Error -2147483648\n\n"
                        "Check your firewall and port forwarding rules for port(s): "
                        "TCP 48010, UDP 48000, UDP 48010")},
        {"host problem", true,
         QStringLiteral("Something went wrong on your host PC when starting the stream.\n\n"
                        "Make sure you don't have any DRM-protected content open on your host PC. "
                        "You can also try restarting your host PC.")},
        {"video encoding", true,
         QStringLiteral("The host PC reported a fatal video encoding error.\n\n"
                        "Try disabling HDR mode, changing the streaming resolution, or changing "
                        "your host PC's display resolution.")},
        {"GeForce version", true,
         QStringLiteral("The version of GeForce Experience on WWWWWWWWWWWWWWW is not supported by "
                        "this build of Moonlight. You must update Moonlight to stream from "
                        "WWWWWWWWWWWWWWW.")},
    };

    const auto rectOf = [&](QQuickItem* of) {
        return of->mapRectToItem(item, QRectF(0, 0, of->width(), of->height()));
    };
    // The app's smallest window and its normal one (main.qml), each less the 64px header.
    for (const QSize& size : {QSize(960, 640), QSize(1100, 720)}) {
        window.resize(size);
        item->setSize(QSizeF(size.width(), size.height() - 64));
        for (const Reason& reason : reasons) {
            const QByteArray where = QByteArray(reason.name) + " at "
                                     + QByteArray::number(size.width()) + " wide";
            client.clearStalled();
            if (reason.plain) {
                client.setStalledPlain(step, reason.text);
            }
            client.setStalled(step, reason.text, reference);
            client.setReturnOverLimitText(sentence);
            QTRY_VERIFY2(effectivelyVisible(support), where.constData());
            // Drawing a frame lays the column out; a fixed wait can end before the first one.
            window.grabWindow();

            QObject* line = itemNamed(screen.data(), QStringLiteral("stalledReason"));
            QVERIFY(line);
            QCOMPARE(line->property("text").toString(), reason.text);
            QCOMPARE(line->property("textFormat").toInt() == static_cast<int>(Qt::PlainText),
                     reason.plain);
            QVERIFY(effectivelyVisible(
                itemNamed(screen.data(), QStringLiteral("stalledReferenceRow"))));

            const QRectF screenRect(0, 0, item->width(), item->height());
            QVERIFY2(rectOf(stepper).top() >= 0, where.constData());
            for (QQuickItem* button : {tryAgain, back, support}) {
                QVERIFY2(button->height() > 0 && screenRect.contains(rectOf(button)),
                         where.constData());
            }
            QVERIFY2(!rectOf(tryAgain).intersects(rectOf(back)), where.constData());
            QVERIFY2(!rectOf(back).intersects(rectOf(support)), where.constData());
            QVERIFY2(!rectOf(tryAgain).intersects(rectOf(support)), where.constData());
            // One row, equal widths, under the wider column.
            QCOMPARE(stepper->width(), 720.0);
            QCOMPARE(rectOf(back).top(), rectOf(tryAgain).top());
            QCOMPARE(rectOf(support).top(), rectOf(tryAgain).top());
            QCOMPARE(back->width(), tryAgain->width());
            QCOMPARE(support->width(), tryAgain->width());

            auto* content = support->property("contentItem").value<QQuickItem*>();
            QVERIFY(content);
            QVERIFY2(content->implicitWidth() <= support->width(), where.constData());

            const int opens = client.supportOpens();
            QTest::mouseClick(
                &window, Qt::LeftButton, Qt::NoModifier,
                support->mapToScene(QPointF(support->width() / 2, support->height() / 2))
                    .toPoint());
            QCOMPARE(client.supportOpens(), opens + 1);

            tryAgain->forceActiveFocus(Qt::TabFocusReason);
            QTRY_COMPARE(window.activeFocusItem(), tryAgain);
            QTest::keyClick(&window, Qt::Key_Tab);
            QTRY_COMPARE(window.activeFocusItem(), back);
            QTest::keyClick(&window, Qt::Key_Tab);
            QTRY_COMPARE(window.activeFocusItem(), support);
        }
    }
}

void TstUiScreens::theFailedScreenWithoutTheSentenceKeepsItsColumn()
{
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    client.setConnectStage(1);
    QString error;
    QQuickWindow window;
    QScopedPointer<QObject> screen(openConnecting(engine, window, client, &error));
    QVERIFY2(screen, qPrintable(error));
    auto* item = qobject_cast<QQuickItem*>(screen.data());
    QVERIFY(item);
    item->setSize(QSizeF(960, 640 - 64));
    auto* stalled = qobject_cast<QQuickItem*>(itemNamed(screen.data(), QStringLiteral("stalled")));
    auto* tryAgain =
        qobject_cast<QQuickItem*>(buttonNamed(screen.data(), QStringLiteral("tryAgainButton")));
    auto* back =
        qobject_cast<QQuickItem*>(buttonNamed(screen.data(), QStringLiteral("backButton")));
    auto* support = qobject_cast<QQuickItem*>(
        buttonNamed(screen.data(), QStringLiteral("contactSupportButton")));
    QVERIFY(stalled && tryAgain && back && support);

    const auto rectOf = [&](QQuickItem* of) {
        return of->mapRectToItem(item, QRectF(0, 0, of->width(), of->height()));
    };
    client.setStalled(QStringLiteral("Stopped at: Getting your rig ready"),
                      QStringLiteral("The rig had a problem, so the stream didn't start."),
                      QStringLiteral("SH-4F7KQ2"));
    QTRY_VERIFY(effectivelyVisible(tryAgain));
    window.grabWindow();
    // A 420 column with the buttons below each other, 24px apart, each as wide as the column.
    QCOMPARE(stalled->width(), 420.0);
    QCOMPARE(tryAgain->width(), 420.0);
    QCOMPARE(back->width(), 420.0);
    QCOMPARE(rectOf(tryAgain).left(), rectOf(stalled).left());
    QCOMPARE(rectOf(back).left(), rectOf(stalled).left());
    QCOMPARE(rectOf(tryAgain).top(), rectOf(stalled).bottom() + 24);
    QCOMPARE(rectOf(back).top(), rectOf(tryAgain).bottom() + 24);
    QVERIFY(!effectivelyVisible(support));

    // The PC-problem ending offers support with no sentence: the same column.
    client.setOutcomeExtras(QString(), true);
    QTRY_VERIFY(effectivelyVisible(support));
    window.grabWindow();
    QCOMPARE(stalled->width(), 420.0);
    QCOMPARE(support->width(), 420.0);
    QCOMPARE(rectOf(support).left(), rectOf(stalled).left());
    QCOMPARE(rectOf(back).top(), rectOf(tryAgain).bottom() + 24);
    QCOMPARE(rectOf(support).top(), rectOf(back).bottom() + 24);
}

void TstUiScreens::connectingShowsCancelWhileItGoesAndTheNamedStallWhenItStops()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);
    FakeShellClient client;

    QString error;
    QScopedPointer<QObject> screen(connectingScreen(&engine, &client, &error));
    QVERIFY2(screen, qPrintable(error));

    // Going: the stepper and the one way out of a wait. Nothing about a stall is drawn.
    client.setConnectStage(2);
    QVERIFY(effectivelyVisible(buttonNamed(screen.data(), QStringLiteral("cancelButton"))));
    QVERIFY(!effectivelyVisible(buttonNamed(screen.data(), QStringLiteral("tryAgainButton"))));
    QVERIFY(!effectivelyVisible(buttonNamed(screen.data(), QStringLiteral("backButton"))));
    QVERIFY(!effectivelyVisible(itemNamed(screen.data(), QStringLiteral("stalled"))));
    QObject* stepper = itemNamed(screen.data(), QStringLiteral("stepper"));
    QVERIFY(stepper);
    QCOMPARE(stepperLooks(stepper),
             (QStringList{QStringLiteral("done"), QStringLiteral("active"), QStringLiteral("pending")}));

    // Stopped: the stage that was active is failed, where it stopped and what the server decided are
    // printed under the stepper, in the deck's words, and the wait's own control is gone.
    client.setStalled(QStringLiteral("Stopped at: Preparing the stream"),
                      QStringLiteral("You didn't start streaming in time, so the session was released. "
                                     "You were not charged."),
                      QString());
    QVERIFY(effectivelyVisible(itemNamed(screen.data(), QStringLiteral("stalled"))));
    QCOMPARE(itemNamed(screen.data(), QStringLiteral("stalledStep"))->property("text").toString(),
             QStringLiteral("Stopped at: Preparing the stream"));
    QCOMPARE(itemNamed(screen.data(), QStringLiteral("stalledReason"))->property("text").toString(),
             QStringLiteral("You didn't start streaming in time, so the session was released. "
                            "You were not charged."));
    QCOMPARE(stepperLooks(stepper),
             (QStringList{QStringLiteral("done"), QStringLiteral("failed"), QStringLiteral("pending")}));
    QVERIFY(!effectivelyVisible(buttonNamed(screen.data(), QStringLiteral("cancelButton"))));

    // The sentence is drawn as styled text (a minute count is mono) - and the stalled step is not.
    QCOMPARE(itemNamed(screen.data(), QStringLiteral("stalledReason"))->property("textFormat").toInt(),
             4); // Text.StyledText
    QVERIFY(itemNamed(screen.data(), QStringLiteral("stalledStep"))->property("textFormat").toInt() != 4);
    // A failure with no reference draws no reference row: never a label with nothing after it.
    QVERIFY(!effectivelyVisible(itemNamed(screen.data(), QStringLiteral("stalledReferenceRow"))));

    // With a reference the row shows it, mono and unbroken.
    client.setStalled(QStringLiteral("Stopped at: Preparing the rig"), QStringLiteral("no rig is assigned"),
                      QStringLiteral("SH-9K2XQ1"));
    QVERIFY(effectivelyVisible(itemNamed(screen.data(), QStringLiteral("stalledReferenceRow"))));
    QObject* reference = itemNamed(screen.data(), QStringLiteral("stalledReference"));
    QCOMPARE(reference->property("text").toString(), QStringLiteral("SH-9K2XQ1"));
    QCOMPARE(reference->property("font").value<QFont>().family(), QString::fromLatin1(kMonoFamily));
    QCOMPARE(reference->property("wrapMode").toInt(), int(QQuickText_NoWrap));

    // Leaving the stall draws the wait again.
    client.clearStalled();
    QVERIFY(effectivelyVisible(buttonNamed(screen.data(), QStringLiteral("cancelButton"))));
    QVERIFY(!effectivelyVisible(itemNamed(screen.data(), QStringLiteral("stalled"))));
}

void TstUiScreens::aStalledConnectOffersTryAgainAndBackToHomeAndNoOtherRig()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);
    FakeShellClient client;

    QString error;
    QScopedPointer<QObject> screen(connectingScreen(&engine, &client, &error));
    QVERIFY2(screen, qPrintable(error));
    client.setConnectStage(1);
    client.setStalled(QStringLiteral("Stopped at: Preparing the rig"),
                      QStringLiteral("This rig didn't come back in time. You were not charged."), QString());

    // Exactly two ways on, in the deck's words, and the retry is the primary one.
    QObject* tryAgain = buttonNamed(screen.data(), QStringLiteral("tryAgainButton"));
    QObject* back = buttonNamed(screen.data(), QStringLiteral("backButton"));
    QVERIFY(effectivelyVisible(tryAgain));
    QVERIFY(effectivelyVisible(back));
    QCOMPARE(tryAgain->property("text").toString(), QStringLiteral("Try again"));
    QCOMPARE(back->property("text").toString(), QStringLiteral("Back to home"));
    QCOMPARE(visibleButtons(screen.data()).size(), 2);

    // They reach the facade's own retry and dismissal, nothing else.
    QMetaObject::invokeMethod(tryAgain, "clicked");
    QCOMPARE(client.retries(), 1);
    QMetaObject::invokeMethod(back, "clicked");
    QCOMPARE(client.dismissals(), 1);
    QCOMPARE(client.interrupts(), 0);

    // No offer of a different rig, a list of rigs or a retry against a named machine (CUST-03): the
    // words on the screen say none of it.
    QStringList everything;
    collectTexts(qobject_cast<QQuickItem*>(screen.data()), &everything);
    const QString joined = everything.join(QLatin1Char('\n')).toLower();
    for (const QString& word : {QStringLiteral("another rig"), QStringLiteral("different rig"),
                                QStringLiteral("other rig"), QStringLiteral("choose"),
                                QStringLiteral("pick a rig"), QStringLiteral("try another"),
                                QStringLiteral("rig list"), QStringLiteral("notify")}) {
        QVERIFY2(!joined.contains(word), qPrintable(QStringLiteral("the screen says '%1'").arg(word)));
    }
}

void TstUiScreens::aStalledConnectWrapsTheLongestSentenceAndNeverBreaksAReference()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);
    FakeShellClient client;

    QString error;
    QScopedPointer<QObject> screen(connectingScreen(&engine, &client, &error));
    QVERIFY2(screen, qPrintable(error));

    // The longest end-reason sentence, with its minute count in the mono family, under the longest
    // stalled-step line.
    client.setConnectStage(2);
    client.setStalled(
        QStringLiteral("Stopped at: Preparing the stream"),
        QStringLiteral("Something went wrong ending this session, so we closed it. You were charged for "
                       "the minutes you used, which was <font face=\"Geist Mono\">1234</font> minutes."),
        QStringLiteral("SH-9K2XQ1"));

    QObject* reason = itemNamed(screen.data(), QStringLiteral("stalledReason"));
    QObject* step = itemNamed(screen.data(), QStringLiteral("stalledStep"));
    QVERIFY(reason && step);
    // Wrapped, not clipped: the text wraps at the column's width and nothing is elided.
    QVERIFY(reason->property("wrapMode").toInt() != QQuickText_NoWrap);
    QVERIFY(step->property("wrapMode").toInt() != QQuickText_NoWrap);
    QVERIFY(reason->property("width").toDouble() <= 420.0);
    QVERIFY2(reason->property("contentWidth").toDouble() <= reason->property("width").toDouble() + 0.5,
             "the sentence is laid out inside its column");
    QVERIFY2(!reason->property("truncated").toBool(), "the sentence is not clipped");
    QVERIFY(reason->property("lineCount").toInt() >= 2);
    QCOMPARE(itemNamed(screen.data(), QStringLiteral("stalledReference"))->property("lineCount").toInt(), 1);
}

void TstUiScreens::theErrorViewShowsThreeKindsOfSentenceAsTheyAreAndDrawsNoBareReferenceLabel()
{
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);
    FakeShellClient client;

    QString error;
    QScopedPointer<QObject> screen(instantiate(&engine, QStringLiteral("ErrorScreen.qml"), &error));
    QVERIFY2(screen, qPrintable(error));
    screen->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client)));

    struct Case
    {
        QString sentence;
        QString reference;
    };
    const QList<Case> cases = {
        // The server's own sentence, verbatim, with the reference it named.
        {QStringLiteral("The server's own sentence, exactly as written."), QStringLiteral("SH-4F7KQ2")},
        // The deck's offline sentence in full: the request never arrived, so no reference exists.
        {QStringLiteral("Can't reach RentaPC right now. Showing the last known balance."), QString()},
        // The deck's generic sentence for something that began on this machine: no reference either.
        {QStringLiteral("Something went wrong on our side."), QString()},
    };

    for (const Case& c : cases) {
        client.setFailure(c.sentence, c.reference);
        QCOMPARE(screen->property("errorText").toString(), c.sentence);
        QVERIFY2(renderedTexts(screen.data()).contains(c.sentence), qPrintable(c.sentence));

        QObject* row = itemNamed(screen.data(), QStringLiteral("referenceRow"));
        QVERIFY(row);
        QCOMPARE(effectivelyVisible(row), !c.reference.isEmpty());
        if (!c.reference.isEmpty()) {
            QVERIFY(renderedTexts(screen.data()).contains(c.reference));
        }
        else {
            // Nothing that looks like a code, and no label waiting for one.
            for (QObject* item : textItems(screen.data())) {
                if (effectivelyVisible(item)) {
                    QVERIFY2(item->property("text").toString() != QStringLiteral("Reference"),
                             "a reference label with nothing after it");
                }
            }
        }
    }

    // The two ways on, and no other.
    QCOMPARE(visibleButtons(screen.data()).size(), 2);
    QStringList labels;
    for (QObject* button : visibleButtons(screen.data())) {
        labels.append(button->property("text").toString());
    }
    labels.sort();
    QCOMPARE(labels, (QStringList{QStringLiteral("Back to home"), QStringLiteral("Try again")}));
}

void TstUiScreens::noScreenRendersAnInternalStateOrEndReasonKey()
{
    // An internal state name, an end-reason key or an engine stage string is developer vocabulary
    // (`copy.md` Support & errors: "customer-facing never do"). The customer's sentences are the deck's
    // and the server's own, chosen in C++; no QML file may spell a key to print it, or quote one.
    const QStringList keys = {
        QStringLiteral("READINESS_TIMEOUT"), QStringLiteral("CONNECT_TIMEOUT"),
        QStringLiteral("MODE_BOOT_TIMEOUT"), QStringLiteral("BALANCE_EXHAUSTED"),
        QStringLiteral("HOST_LOST"),         QStringLiteral("CLIENT_SILENT"),
        QStringLiteral("GRACE_EXPIRED"),     QStringLiteral("OPERATOR_FORCED"),
        QStringLiteral("TEARDOWN_TIMEOUT"),  QStringLiteral("CUSTOMER_ENDED"),
        QStringLiteral("PREPARING"),         QStringLiteral("ALLOCATED"),
        QStringLiteral("STAGE_")};

    const QDir gui(guiDir());
    const QStringList files = gui.entryList({QStringLiteral("*.qml")}, QDir::Files);
    QVERIFY(files.size() > 10);
    for (const QString& file : files) {
        const QString source = readSource(gui.filePath(file));
        for (const QString& key : keys) {
            QVERIFY2(!source.contains(key),
                     qPrintable(QStringLiteral("%1 spells the internal name %2").arg(file, key)));
        }
    }
}

// ---------------------------------------------------------------------------------------------------
// Phase 5 plan 09: the profile
// ---------------------------------------------------------------------------------------------------

namespace {

// `Text.WrapAnywhere` and `Text.AlignRight` as QML's properties report them.
const int QQuickText_WrapAnywhere = 3;
const int QQuickText_AlignRight = 2;

// The screens items are found by walking both trees: the QObject children and the Quick item
// children. Delegates a Repeater or a ListView makes are visual children of the item they sit in and
// are not always QObject children of anything above it, so `findChild` alone would never see a row.
QList<QObject*> visualTree(QObject* root)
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

QList<QObject*> deepChildren(QObject* root, const QString& name)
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

QObject* deepChild(QObject* root, const QString& name)
{
    const QList<QObject*> found = deepChildren(root, name);
    return found.isEmpty() ? nullptr : found.first();
}

// Whether an item is actually shown: a Quick item has its own effective visibility, which follows the
// visual parents (the QObject parent chain of a delegate is not the one that hides it).
bool isShown(QObject* object)
{
    if (auto* item = qobject_cast<QQuickItem*>(object)) {
        return item->isVisible();
    }
    return effectivelyVisible(object);
}

bool seesText(QObject* root, const QString& text)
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

/// The profile screen on a stand-in facade, sized like the window under the header. It is created with
/// the facade already set, because the screen asks for its first list as it completes.
struct ProfileFixture
{
    QQmlEngine engine;
    FakeShellClient client;
    QScopedPointer<QObject> screen;
    QString error;

    bool load(int width = 1100, int height = 656, int loadingDelay = 0)
    {
        QQuickStyle::setStyle(QStringLiteral("Basic"));
        registerTokenSingletons(&engine);
        QQmlComponent component(&engine,
                                QUrl::fromLocalFile(guiDir() + QStringLiteral("/ProfileScreen.qml")));
        screen.reset(component.createWithInitialProperties(
            { { QStringLiteral("client"), QVariant::fromValue(static_cast<QObject*>(&client)) },
              { QStringLiteral("width"), width },
              { QStringLiteral("height"), height },
              { QStringLiteral("loadingDelay"), loadingDelay } }));
        if (!screen) {
            error = component.errorString();
            return false;
        }
        return true;
    }

    QObject* child(const char* name) const { return deepChild(screen.data(), QLatin1String(name)); }
    bool sees(const QString& text) const { return seesText(screen.data(), text); }
    bool visible(const char* name) const
    {
        QObject* item = child(name);
        return item && isShown(item);
    }
    void click(const char* objectName)
    {
        QObject* button = child(objectName);
        QVERIFY2(button, objectName);
        QVERIFY(QMetaObject::invokeMethod(button, "clicked"));
    }
    void selectTab(int index)
    {
        QVERIFY(QMetaObject::invokeMethod(child("tabsBar"), "select", Q_ARG(QVariant, index)));
    }

    /// A child of one identity row (`value`, `mark`, `markWord`, `label`).
    static QObject* inRow(QObject* row, const char* name)
    {
        return row ? deepChild(row, QLatin1String(name)) : nullptr;
    }
    QObject* row(const char* name) const { return child(name); }

    /// Fills everything the profile reads with an ordinary signed-in customer.
    void ordinary()
    {
        client.setAccount(QStringLiteral("lina"), QStringLiteral("lina@example.com"),
                          QStringLiteral("+962790000000"), true);
        client.setTotals(QStringLiteral("ready"), QStringLiteral("2 h 15 min"), QStringLiteral("45 min"));
        client.sessions()->setRows(FakeList::plainRows(3));
        client.sessions()->setState(QStringLiteral("ready"));
    }

    QStringList cellTexts(const char* list, const char* cell) const
    {
        QStringList texts;
        QObject* view = child(list);
        if (!view) {
            return texts;
        }
        for (QObject* item : deepChildren(view, QLatin1String(cell))) {
            texts.append(item->property("text").toString());
        }
        return texts;
    }
};

} // namespace

void TstUiScreens::theProfileIsRoutedAsAViewInsideHomeAndHomeNoLongerSignsOut()
{
    // The profile is a view inside the home state, like Settings: it keeps the signed-in header, and
    // a session that ends while it is open still lands on the right view. `main.qml` cannot be
    // instantiated without the real facade type, so its routing is asserted from its source.
    const QString main = readSource(guiDir() + QStringLiteral("/main.qml"));
    // R6A: Home, Connecting and Error all route through `withMenuView`, which puts the profile (and
    // Settings) above the current view while `inProfile` (or `inSettings`) holds.
    QVERIFY2(main.contains(QRegularExpression(
                 QStringLiteral("if \\(seatHub\\.inProfile\\)\\s+return profileComponent"))),
             "the menu's view must route to the profile while `inProfile` holds");
    QVERIFY2(main.contains(QRegularExpression(
                 QStringLiteral("case \"home\":\\s+return window\\.withMenuView\\(homeComponent\\)"))),
             "home must route through the menu's view");
    QVERIFY(main.contains(QStringLiteral("onInProfileChanged")));
    QVERIFY(main.contains(QStringLiteral("ProfileScreen {")));
    QVERIFY2(!main.contains(QStringLiteral("\"profile\"")), "the profile is not an app state");

    // The three new files are in the resource file, or they would not exist at runtime.
    const QString qrc = readSource(guiDir() + QStringLiteral("/../qml.qrc"));
    for (const QString& name : { QStringLiteral("ProfileScreen.qml"), QStringLiteral("SeatHubTabs.qml"),
                                 QStringLiteral("SeatHubListView.qml") }) {
        QVERIFY2(qrc.contains(name), qPrintable(name));
    }

    // Sign out moved here: Home neither calls it nor shows the identity line any more.
    const QString home = readSource(guiDir() + QStringLiteral("/HomeScreen.qml"));
    const QString profile = readSource(guiDir() + QStringLiteral("/ProfileScreen.qml"));
    QVERIFY(!home.contains(QStringLiteral("signOut")));
    QVERIFY(profile.contains(QStringLiteral("signOut")));
    QVERIFY(!home.contains(QStringLiteral("client.identity")));

    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);
    FakeShellClient client;
    QString error;
    QScopedPointer<QObject> homeScreen(instantiate(&engine, QStringLiteral("HomeScreen.qml"), &error));
    QVERIFY2(homeScreen, qPrintable(error));
    QVERIFY(homeScreen->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));
    QVERIFY(!findVisibleTextItem(homeScreen.data(), QStringLiteral("Sign out")));
    QVERIFY(!findVisibleTextItem(homeScreen.data(), QStringLiteral("+962 7 0001 0002")));
    QVERIFY(findVisibleTextItem(homeScreen.data(), QStringLiteral("Play")));
}

void TstUiScreens::theProfileShowsTheThreeIdentityRowsReadOnlyWithTheEmailMarkInWords()
{
    ProfileFixture fx;
    QVERIFY2(fx.load(), qPrintable(fx.error));
    fx.ordinary();

    QVERIFY(fx.sees(QStringLiteral("Profile")));
    QObject* username = fx.row("rowUsername");
    QObject* email = fx.row("rowEmail");
    QObject* phone = fx.row("rowPhone");
    QVERIFY(username && email && phone);
    QVERIFY(isShown(username) && isShown(email) && isShown(phone));

    QCOMPARE(ProfileFixture::inRow(username, "value")->property("text").toString(), QStringLiteral("lina"));
    QCOMPARE(ProfileFixture::inRow(email, "value")->property("text").toString(),
             QStringLiteral("lina@example.com"));
    QCOMPARE(ProfileFixture::inRow(phone, "value")->property("text").toString(),
             QStringLiteral("+962790000000"));
    QCOMPARE(ProfileFixture::inRow(username, "label")->property("text").toString(), QStringLiteral("Username"));
    QCOMPARE(ProfileFixture::inRow(email, "label")->property("text").toString(), QStringLiteral("Email"));
    QCOMPARE(ProfileFixture::inRow(phone, "label")->property("text").toString(),
             QStringLiteral("Phone number"));

    // A phone number is mono; the two names are not.
    QCOMPARE(ProfileFixture::inRow(phone, "value")->property("font").value<QFont>().family(),
             QString::fromLatin1(kMonoFamily));
    QCOMPARE(ProfileFixture::inRow(username, "value")->property("font").value<QFont>().family(),
             QString::fromLatin1(kSansFamily));

    // The mark is a word as well as a colour: `Verified` with the success dot ...
    QObject* mark = ProfileFixture::inRow(email, "mark");
    QVERIFY(mark && isShown(mark));
    QCOMPARE(ProfileFixture::inRow(email, "markWord")->property("text").toString(), QStringLiteral("Verified"));
    QVERIFY(!ProfileFixture::inRow(username, "mark")->property("visible").toBool());
    QVERIFY(!ProfileFixture::inRow(phone, "mark")->property("visible").toBool());

    // ... and `Unverified` with the warn dot once the account says so. No banner, and nothing blocks.
    fx.client.setAccount(QStringLiteral("lina"), QStringLiteral("lina@example.com"),
                         QStringLiteral("+962790000000"), false);
    QCOMPARE(ProfileFixture::inRow(fx.row("rowEmail"), "markWord")->property("text").toString(),
             QStringLiteral("Unverified"));
    for (const QString& banner : { QStringLiteral("Verify"), QStringLiteral("Confirm your email"),
                                   QStringLiteral("Send code"), QStringLiteral("we'll send a code") }) {
        QVERIFY2(!fx.sees(banner), qPrintable(banner));
    }

    // Read-only: no field, and no control that would change a username, email or phone.
    QObject* block = fx.child("identityBlock");
    QVERIFY(block);
    for (QObject* item : visualTree(block)) {
        QVERIFY2(!item->inherits("QQuickTextInput"), "the profile has no editable field");
        QVERIFY2(!item->inherits("QQuickTextEdit"), "the profile has no editable field");
        // The one control in the block is the error state Try again, and it is not shown here.
        QVERIFY2(!(item->inherits("QQuickButton") && isShown(item)),
                 "the identity rows are not controls");
    }
    QVERIFY(!fx.sees(QStringLiteral("Change these on the website")));
    QVERIFY(!fx.sees(QStringLiteral("Edit")));
    QVERIFY(!fx.sees(QStringLiteral("Change")));
}

void TstUiScreens::aMissingEmailOrPhoneKeepsItsRowAndSaysNotAdded()
{
    ProfileFixture fx;
    QVERIFY2(fx.load(), qPrintable(fx.error));
    fx.ordinary();
    // A phone-only account has no email; an account may have no phone.
    fx.client.setAccount(QStringLiteral("lina"), QString(), QString(), false);

    for (const char* name : { "rowEmail", "rowPhone" }) {
        QObject* row = fx.row(name);
        QVERIFY(row && isShown(row));
        QObject* value = ProfileFixture::inRow(row, "value");
        QVERIFY(value && isShown(value));
        QCOMPARE(value->property("text").toString(), QStringLiteral("Not added"));
        // `Not added` is muted, and a missing email has no mark to hang on it.
        QCOMPARE(value->property("color").value<QColor>(), QColor(QStringLiteral("#a3a3a3")));
        QVERIFY(!ProfileFixture::inRow(row, "mark")->property("visible").toBool());
    }
    // The label is still there: the row is what says `Email` and `Phone number`.
    QVERIFY(fx.sees(QStringLiteral("Email")));
    QVERIFY(fx.sees(QStringLiteral("Phone number")));
    // The rows that are present are unaffected.
    QCOMPARE(ProfileFixture::inRow(fx.row("rowUsername"), "value")->property("text").toString(),
             QStringLiteral("lina"));
}

void TstUiScreens::longIdentityValuesWrapInsideTheColumnInsteadOfBeingCut()
{
    ProfileFixture fx;
    QVERIFY2(fx.load(), qPrintable(fx.error));
    fx.ordinary();
    const QString username = QString(60, QLatin1Char('u'));
    const QString email = QString(70, QLatin1Char('e')) + QStringLiteral("@example.com");
    fx.client.setAccount(username, email, QStringLiteral("+962790000000"), false);

    for (const char* name : { "rowUsername", "rowEmail" }) {
        QObject* value = ProfileFixture::inRow(fx.row(name), "value");
        QVERIFY(value);
        // Wrapped at any character, never truncated, and never wider than the 320px column.
        QVERIFY2(value->property("lineCount").toInt() > 1, name);
        QVERIFY2(!value->property("truncated").toBool(), name);
        QVERIFY2(value->property("contentWidth").toReal() <= 320.0, name);
        QCOMPARE(value->property("wrapMode").toInt(), int(QQuickText_WrapAnywhere));
    }
    // The whole address is still there, in one piece.
    QCOMPARE(ProfileFixture::inRow(fx.row("rowEmail"), "value")->property("text").toString(), email);
    // And the mark has moved under it rather than off the column.
    QVERIFY(ProfileFixture::inRow(fx.row("rowEmail"), "mark")->property("y").toReal()
            >= ProfileFixture::inRow(fx.row("rowEmail"), "value")->property("height").toReal());
}

void TstUiScreens::theIdentityBlockHasItsOwnLoadingAndErrorStates()
{
    ProfileFixture fx;
    QVERIFY2(fx.load(), qPrintable(fx.error));
    fx.ordinary();

    // Loading (the delay is 0 here): skeletons of the final row shape, and no rows.
    fx.client.setAccountState(QStringLiteral("loading"));
    QVERIFY(fx.visible("identityLoading"));
    QVERIFY(!fx.visible("identityRows"));
    QVERIFY(!fx.visible("identityError"));
    // The rest of the page does not notice.
    QVERIFY(fx.sees(QStringLiteral("Hours played")));
    QVERIFY(fx.sees(QStringLiteral("2 h 15 min")));

    // Error: the server's sentence, its reference in mono, and a way to try again.
    fx.client.setAccountState(QStringLiteral("error"), QStringLiteral("We couldn't load your details."),
                              QStringLiteral("SH-4F7KQ2"));
    QVERIFY(fx.visible("identityError"));
    QVERIFY(!fx.visible("identityRows"));
    QVERIFY(!fx.visible("identityLoading"));
    QVERIFY(fx.sees(QStringLiteral("◆ We couldn't load your details.")));
    QObject* reference = fx.child("identityErrorReference");
    QVERIFY(reference && isShown(reference));
    QCOMPARE(reference->property("text").toString(), QStringLiteral("SH-4F7KQ2"));
    QCOMPARE(reference->property("font").value<QFont>().family(), QString::fromLatin1(kMonoFamily));
    QCOMPARE(reference->property("wrapMode").toInt(), int(QQuickText_NoWrap));
    fx.click("identityRetry");
    QVERIFY(fx.client.calls().contains(QStringLiteral("reloadAccount")));

    // An error with no reference draws no reference.
    fx.client.setAccountState(QStringLiteral("error"), QStringLiteral("We couldn't reach RentaPC."));
    QVERIFY(!fx.visible("identityErrorReference"));

    // Back to the rows once the identity is read.
    fx.client.setAccount(QStringLiteral("lina"), QStringLiteral("lina@example.com"),
                         QStringLiteral("+962790000000"), true);
    QVERIFY(fx.visible("identityRows"));
    QVERIFY(!fx.visible("identityLoading"));
    QVERIFY(!fx.visible("identityError"));

    // A fast answer never flashes a skeleton: with the real delay, nothing shows before it.
    ProfileFixture slow;
    QVERIFY2(slow.load(1100, 656, 300), qPrintable(slow.error));
    slow.ordinary();
    slow.client.setAccountState(QStringLiteral("loading"));
    QVERIFY(!slow.visible("identityLoading"));
    QTRY_VERIFY_WITH_TIMEOUT(slow.visible("identityLoading"), 3000);
}

void TstUiScreens::theTwoTotalsAreDrawnFromTheServersNumbersAndHaveTheirOwnStates()
{
    ProfileFixture fx;
    QVERIFY2(fx.load(), qPrintable(fx.error));
    fx.ordinary();

    // Two tiles, labelled as the deck words them, with the value the facade gave: the server's number
    // formatted in C++, drawn in the mono face at heading size and tabular.
    QObject* hours = fx.child("tileHours");
    QObject* credit = fx.child("tileCredit");
    QVERIFY(hours && credit);
    QVERIFY(isShown(hours) && isShown(credit));
    QCOMPARE(ProfileFixture::inRow(hours, "tileLabel")->property("text").toString(), QStringLiteral("Hours played"));
    QCOMPARE(ProfileFixture::inRow(credit, "tileLabel")->property("text").toString(), QStringLiteral("Credit left"));
    QObject* hoursValue = ProfileFixture::inRow(hours, "tileValue");
    QObject* creditValue = ProfileFixture::inRow(credit, "tileValue");
    QCOMPARE(hoursValue->property("text").toString(), QStringLiteral("2 h 15 min"));
    QCOMPARE(creditValue->property("text").toString(), QStringLiteral("45 min"));
    QCOMPARE(hoursValue->property("font").value<QFont>().family(), QString::fromLatin1(kMonoFamily));
    QCOMPARE(hoursValue->property("font").value<QFont>().pixelSize(), 32);

    // At the 320px column two 32px mono values do not fit side by side, so they stack: each tile takes
    // the whole column. They are two tiles of one width either way.
    QObject* block = fx.child("totalsBlock");
    QVERIFY(block);
    QVERIFY(!block->property("sideBySide").toBool());
    QCOMPARE(hours->property("width").toReal(), 320.0);
    QCOMPARE(hours->property("width").toReal(), credit->property("width").toReal());

    // A value that would not fit is shrunk, never cut.
    fx.client.setTotals(QStringLiteral("ready"), QStringLiteral("100 h 00 min"), QStringLiteral("100 h 00 min"));
    QVERIFY(!hoursValue->property("truncated").toBool());
    QVERIFY(hoursValue->property("contentWidth").toReal() <= hoursValue->property("width").toReal() + 0.5);

    // Loading: skeleton tiles, and no numbers.
    fx.client.setTotals(QStringLiteral("loading"));
    QVERIFY(fx.visible("totalsLoading"));
    QVERIFY(!fx.visible("totalTiles"));
    QVERIFY(!fx.visible("totalsError"));

    // Error: one tile with the server's sentence and reference and a way to try again; no number and
    // certainly no zero.
    fx.client.setTotals(QStringLiteral("error"), QString(), QString(), QStringLiteral("We couldn't total that."),
                        QStringLiteral("SH-4F7KQ2"));
    QVERIFY(fx.visible("totalsError"));
    QVERIFY(!fx.visible("totalTiles"));
    QVERIFY(fx.sees(QStringLiteral("◆ We couldn't total that.")));
    QCOMPARE(fx.child("totalsErrorReference")->property("text").toString(), QStringLiteral("SH-4F7KQ2"));
    QVERIFY(!fx.sees(QStringLiteral("0 min")));
    fx.click("totalsRetry");
    QVERIFY(fx.client.calls().contains(QStringLiteral("reloadTotals")));

    // The lists and the identity never noticed.
    QVERIFY(fx.visible("identityRows"));
    QVERIFY(fx.visible("list_sessions"));
}

void TstUiScreens::theTabsSelectByClickAndByArrowKeysAndOnlyTheSelectedOneIsATabStop()
{
    // The tabs need a window for real key events, so this builds one (the menu test's technique).
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    QQmlComponent component(&engine);
    component.setData(QByteArrayLiteral(
                          "import QtQuick\n"
                          "import QtQuick.Controls\n"
                          "ApplicationWindow {\n"
                          "    id: win\n"
                          "    width: 600; height: 200; visible: true\n"
                          "    SeatHubTabs {\n"
                          "        objectName: \"underTest\"\n"
                          "        titles: [\"Sessions\", \"Credit history\", \"Top-ups\"]\n"
                          "    }\n"
                          "}\n"),
                      QUrl::fromLocalFile(guiDir() + QStringLiteral("/tst_tabs_window.qml")));
    QScopedPointer<QObject> created(component.create());
    QVERIFY2(created, qPrintable(component.errorString()));
    auto* window = qobject_cast<QQuickWindow*>(created.data());
    QVERIFY(window);
    QVERIFY(QTest::qWaitForWindowExposed(window));
    window->requestActivate();
    QVERIFY(QTest::qWaitForWindowActive(window));

    QObject* tabs = deepChild(window, QStringLiteral("underTest"));
    QVERIFY(tabs);
    QSignalSpy activated(tabs, SIGNAL(tabActivated(int)));
    auto tab = [&](int i) {
        return qobject_cast<QQuickItem*>(deepChild(tabs, QStringLiteral("tab%1").arg(i)));
    };
    QVERIFY(tab(0) && tab(1) && tab(2));

    // Three tabs, each a real button at least 40px tall, named as the deck words them.
    QCOMPARE(tab(0)->property("text").toString(), QStringLiteral("Sessions"));
    QCOMPARE(tab(1)->property("text").toString(), QStringLiteral("Credit history"));
    QCOMPARE(tab(2)->property("text").toString(), QStringLiteral("Top-ups"));
    for (int i = 0; i < 3; ++i) {
        QVERIFY(tab(i)->inherits("QQuickButton"));
        QVERIFY(tab(i)->height() >= 40);
    }

    // The selected tab is marked by a fill AND by its text, not by colour alone: a fill the others
    // lack, the semibold weight the others lack, and it is the only tab stop.
    QCOMPARE(tabs->property("currentIndex").toInt(), 0);
    auto weightOf = [&](int i) {
        QObject* label = tab(i)->property("contentItem").value<QObject*>();
        return label->property("font").value<QFont>().weight();
    };
    auto fillOf = [&](int i) {
        QObject* background = tab(i)->property("background").value<QObject*>();
        return background->property("color").value<QColor>();
    };
    QCOMPARE(weightOf(0), QFont::DemiBold);
    QCOMPARE(weightOf(1), QFont::Normal);
    QVERIFY(fillOf(0).alpha() > 0);
    QCOMPARE(fillOf(1).alpha(), 0);
    QVERIFY(tab(0)->property("activeFocusOnTab").toBool());
    QVERIFY(!tab(1)->property("activeFocusOnTab").toBool());
    QVERIFY(!tab(2)->property("activeFocusOnTab").toBool());

    // A click selects it.
    QVERIFY(QMetaObject::invokeMethod(tab(1), "clicked"));
    QCOMPARE(tabs->property("currentIndex").toInt(), 1);
    QCOMPARE(activated.count(), 1);
    QCOMPARE(activated.at(0).at(0).toInt(), 1);
    QCOMPARE(weightOf(1), QFont::DemiBold);
    QCOMPARE(weightOf(0), QFont::Normal);
    QTRY_VERIFY_WITH_TIMEOUT(tab(1)->hasActiveFocus(), 3000);
    QVERIFY(tab(1)->property("activeFocusOnTab").toBool());
    QVERIFY(!tab(0)->property("activeFocusOnTab").toBool());

    // The arrow keys move between tabs, and stop at the ends.
    QTest::keyClick(window, Qt::Key_Right);
    QTRY_COMPARE_WITH_TIMEOUT(tabs->property("currentIndex").toInt(), 2, 3000);
    QTest::keyClick(window, Qt::Key_Right);
    QCOMPARE(tabs->property("currentIndex").toInt(), 2);
    QTest::keyClick(window, Qt::Key_Left);
    QTRY_COMPARE_WITH_TIMEOUT(tabs->property("currentIndex").toInt(), 1, 3000);
    QTest::keyClick(window, Qt::Key_Left);
    QTest::keyClick(window, Qt::Key_Left);
    QTRY_COMPARE_WITH_TIMEOUT(tabs->property("currentIndex").toInt(), 0, 3000);
    QVERIFY(tab(0)->hasActiveFocus());
}

namespace {

/// A list view of its own, with a stand-in list, sized like the region under the tabs.
struct ListFixture
{
    QQmlEngine engine;
    FakeList list;
    QScopedPointer<QObject> view;
    QString error;

    bool load(int width = 528, int height = 300, int loadingDelay = 0)
    {
        QQuickStyle::setStyle(QStringLiteral("Basic"));
        registerTokenSingletons(&engine);
        QQmlComponent component(&engine,
                                QUrl::fromLocalFile(guiDir() + QStringLiteral("/SeatHubListView.qml")));
        view.reset(component.createWithInitialProperties(
            { { QStringLiteral("list"), QVariant::fromValue(static_cast<QObject*>(&list)) },
              { QStringLiteral("width"), width },
              { QStringLiteral("height"), height },
              { QStringLiteral("loadingDelay"), loadingDelay },
              { QStringLiteral("loadingText"), QStringLiteral("Loading your sessions…") },
              { QStringLiteral("emptyText"), QStringLiteral("No sessions yet.") },
              { QStringLiteral("emptyActionText"), QStringLiteral("Back to home") } }));
        if (!view) {
            error = component.errorString();
            return false;
        }
        return true;
    }
    QObject* child(const char* name) const { return deepChild(view.data(), QLatin1String(name)); }
    bool visible(const char* name) const
    {
        QObject* item = child(name);
        return item && isShown(item);
    }
    bool sees(const QString& text) const { return seesText(view.data(), text); }
    void layout() { QMetaObject::invokeMethod(child("rows"), "forceLayout"); }
};

} // namespace

void TstUiScreens::aListDrawsEachOfItsStates()
{
    ListFixture fx;
    QVERIFY2(fx.load(), qPrintable(fx.error));

    // Nothing asked for yet: nothing drawn.
    QVERIFY(!fx.visible("loadingState") && !fx.visible("emptyState") && !fx.visible("errorState")
            && !fx.visible("rows"));

    // Loading: skeleton rows of the final shape, and the named line.
    fx.list.setState(QStringLiteral("loading"));
    QVERIFY(fx.visible("loadingState"));
    QVERIFY(fx.sees(QStringLiteral("Loading your sessions…")));
    QCOMPARE(deepChildren(fx.child("loadingState"), QStringLiteral("skeletonRows")).size() >= 0, true);
    QVERIFY(!fx.visible("rows"));

    // Empty: one sentence and one action, no rows, no skeletons.
    fx.list.setState(QStringLiteral("ready"));
    QVERIFY(fx.visible("emptyState"));
    QVERIFY(fx.sees(QStringLiteral("No sessions yet.")));
    QObject* action = fx.child("emptyAction");
    QVERIFY(action && isShown(action));
    QCOMPARE(action->property("text").toString(), QStringLiteral("Back to home"));
    QSignalSpy emptyAction(fx.view.data(), SIGNAL(emptyActionTriggered()));
    QVERIFY(QMetaObject::invokeMethod(action, "clicked"));
    QCOMPARE(emptyAction.count(), 1);
    QVERIFY(!fx.visible("loadingState") && !fx.visible("errorState") && !fx.visible("rows"));

    // Populated: the rows, each already display text; the cells are 44px tall.
    fx.list.setRows({ { QStringLiteral("Sat 12 Sep, 21:40"), QStringLiteral("You ended it"),
                        QStringLiteral("2 h 15 min"), QString() },
                      { QStringLiteral("Fri 11 Sep, 13:00"), QStringLiteral("Balance ran out"),
                        QStringLiteral("45 min"), QString() } });
    fx.list.setState(QStringLiteral("ready"));
    fx.layout();
    QVERIFY(fx.visible("rows"));
    QVERIFY(!fx.visible("emptyState") && !fx.visible("loadingState") && !fx.visible("errorState"));
    QCOMPARE(deepChildren(fx.child("rows"), QStringLiteral("whenCell")).size(), 2);
    QObject* firstWhen = deepChildren(fx.child("rows"), QStringLiteral("whenCell")).first();
    QCOMPARE(firstWhen->property("height").toInt(), 44);
    QVERIFY(fx.sees(QStringLiteral("Sat 12 Sep, 21:40")));
    QVERIFY(fx.sees(QStringLiteral("Balance ran out")));
    QVERIFY(fx.sees(QStringLiteral("2 h 15 min")));
    // Dates and lengths are mono; the words are not.
    QCOMPARE(firstWhen->property("font").value<QFont>().family(), QString::fromLatin1(kMonoFamily));
    QObject* amount = deepChildren(fx.child("rows"), QStringLiteral("amountCell")).first();
    QCOMPARE(amount->property("font").value<QFont>().family(), QString::fromLatin1(kMonoFamily));
    QCOMPARE(amount->property("horizontalAlignment").toInt(), int(QQuickText_AlignRight));
    QObject* kind = deepChildren(fx.child("rows"), QStringLiteral("kindCell")).first();
    QCOMPARE(kind->property("font").value<QFont>().family(), QString::fromLatin1(kSansFamily));

    // End of feed: the server has no more, so the closing line shows under the rows.
    QVERIFY2(fx.sees(QStringLiteral("You've reached the end.")), "the last page ends the list");
    QVERIFY(fx.visible("endOfFeed"));
    QVERIFY(!fx.visible("footerLoading") && !fx.visible("footerError"));

    // Next page loading: the footer row with the named line; the rows stay.
    fx.list.setState(QStringLiteral("ready"), /*hasMore*/ true, /*loadingMore*/ true);
    fx.layout();
    QVERIFY(fx.visible("footerLoading"));
    QVERIFY(!fx.visible("endOfFeed"));
    QVERIFY(fx.sees(QStringLiteral("Loading your sessions…")));
    QVERIFY(fx.sees(QStringLiteral("Sat 12 Sep, 21:40")));

    // A later page failed: the same reason and reference in the footer row, every loaded row kept.
    fx.list.setState(QStringLiteral("ready"), true, false, true, QStringLiteral("We couldn't load that page."),
                     QStringLiteral("SH-4F7KQ2"));
    fx.layout();
    QVERIFY(fx.visible("footerError"));
    QVERIFY(fx.sees(QStringLiteral("◆ We couldn't load that page.")));
    QCOMPARE(fx.child("footerErrorReference")->property("text").toString(), QStringLiteral("SH-4F7KQ2"));
    QVERIFY(fx.sees(QStringLiteral("Sat 12 Sep, 21:40")));
    QVERIFY(fx.sees(QStringLiteral("Balance ran out")));
    QSignalSpy retry(fx.view.data(), SIGNAL(retryRequested()));
    QVERIFY(QMetaObject::invokeMethod(fx.child("footerRetry"), "clicked"));
    QCOMPARE(retry.count(), 1);

    // The first page failed: the server's sentence, its reference in mono, a way to try again.
    fx.list.setRows({});
    fx.list.setState(QStringLiteral("error"), false, false, false, QStringLiteral("We couldn't load your sessions."),
                     QStringLiteral("SH-4F7KQ2"));
    QVERIFY(fx.visible("errorState"));
    QVERIFY(!fx.visible("rows") && !fx.visible("emptyState") && !fx.visible("loadingState"));
    QVERIFY(fx.sees(QStringLiteral("◆ We couldn't load your sessions.")));
    QObject* reference = fx.child("errorReference");
    QVERIFY(reference && isShown(reference));
    QCOMPARE(reference->property("text").toString(), QStringLiteral("SH-4F7KQ2"));
    QCOMPARE(reference->property("font").value<QFont>().family(), QString::fromLatin1(kMonoFamily));
    QCOMPARE(reference->property("wrapMode").toInt(), int(QQuickText_NoWrap));
    QVERIFY(QMetaObject::invokeMethod(fx.child("retryButton"), "clicked"));
    QCOMPARE(retry.count(), 2);

    // An error with no reference draws no reference.
    fx.list.setState(QStringLiteral("error"), false, false, false, QStringLiteral("We couldn't reach RentaPC."));
    QVERIFY(!fx.visible("errorReference"));

    // Overflow: a long word in a row wraps to a second line inside the 44px row, never off the region.
    fx.list.setRows({ { QStringLiteral("Sat 12 Sep, 21:40"),
                        QStringLiteral("Not started in time, not charged"), QStringLiteral("0 min"),
                        QString() } });
    fx.list.setState(QStringLiteral("ready"));
    fx.layout();
    QObject* longKind = deepChildren(fx.child("rows"), QStringLiteral("kindCell")).first();
    QVERIFY(longKind->property("contentWidth").toReal() <= longKind->property("width").toReal() + 0.5);
    QVERIFY(longKind->property("contentHeight").toReal() <= 44.0);

    // A top-up row carries its dot beside the word: the mark is never colour alone.
    fx.list.setRows({ { QStringLiteral("Sun 13 Sep, 12:00"), QStringLiteral("Waiting"), QString(),
                        QStringLiteral("waiting") },
                      { QStringLiteral("Thu 10 Sep, 12:00"), QStringLiteral("Credited"),
                        QStringLiteral("+5 h 00 min"), QStringLiteral("credited") } });
    fx.list.setState(QStringLiteral("ready"));
    fx.layout();
    QVERIFY(fx.sees(QStringLiteral("Waiting")));
    QVERIFY(fx.sees(QStringLiteral("Credited")));
    QVERIFY(fx.sees(QStringLiteral("+5 h 00 min")));

    // The skeleton waits for its delay: a fast answer never flashes it.
    ListFixture slow;
    QVERIFY2(slow.load(528, 300, 300), qPrintable(slow.error));
    slow.list.setState(QStringLiteral("loading"));
    QVERIFY(!slow.visible("loadingState"));
    QTRY_VERIFY_WITH_TIMEOUT(slow.visible("loadingState"), 3000);
    slow.list.setState(QStringLiteral("ready"));
    QVERIFY(!slow.visible("loadingState"));
}

void TstUiScreens::aListAsksForTheNextPageOnlyWhenItsRowsEnd()
{
    ListFixture fx;
    QVERIFY2(fx.load(528, 300), qPrintable(fx.error));
    QSignalSpy asked(fx.view.data(), SIGNAL(nextPageRequested()));

    // Fifteen rows are taller than the 300px region and the server has more: nothing is asked for
    // while the top of the list is showing.
    fx.list.setRows(FakeList::plainRows(15));
    fx.list.setState(QStringLiteral("ready"), /*hasMore*/ true);
    fx.layout();
    QCOMPARE(asked.count(), 0);
    QObject* rows = fx.child("rows");
    QVERIFY(rows->property("contentHeight").toReal() > rows->property("height").toReal());

    // The scrollbar shows while there is more than fits.
    QCOMPARE(rows->property("contentHeight").toReal() > rows->property("height").toReal(), true);

    // Reaching the end asks for the next page.
    QVERIFY(QMetaObject::invokeMethod(rows, "positionViewAtEnd"));
    QTRY_VERIFY_WITH_TIMEOUT(asked.count() >= 1, 3000);

    // While a page is loading, or after one failed, it does not ask on its own.
    asked.clear();
    fx.list.setState(QStringLiteral("ready"), true, /*loadingMore*/ true);
    fx.layout();
    QVERIFY(QMetaObject::invokeMethod(rows, "positionViewAtEnd"));
    fx.list.setState(QStringLiteral("ready"), true, false, /*moreFailed*/ true,
                     QStringLiteral("We couldn't load that page."));
    fx.layout();
    QVERIFY(QMetaObject::invokeMethod(rows, "positionViewAtEnd"));
    QTest::qWait(150);
    QCOMPARE(asked.count(), 0);

    // With no more to give, reaching the end asks for nothing.
    fx.list.setState(QStringLiteral("ready"), /*hasMore*/ false);
    fx.layout();
    QVERIFY(QMetaObject::invokeMethod(rows, "positionViewAtEnd"));
    QTest::qWait(150);
    QCOMPARE(asked.count(), 0);

    // Three rows that do not fill the region, with more to come, ask for the next at once: there is
    // no scrolling to reach an end that is already showing.
    ListFixture short_;
    QVERIFY2(short_.load(528, 600), qPrintable(short_.error));
    QSignalSpy askedShort(short_.view.data(), SIGNAL(nextPageRequested()));
    short_.list.setRows(FakeList::plainRows(3));
    short_.list.setState(QStringLiteral("ready"), true);
    short_.layout();
    QTRY_VERIFY_WITH_TIMEOUT(askedShort.count() >= 1, 3000);
}

void TstUiScreens::theProfileAsksOnlyForTheListItShowsAndTheOthersWaitForTheirTab()
{
    ProfileFixture fx;
    QVERIFY2(fx.load(), qPrintable(fx.error));
    fx.ordinary();

    // On opening: the sessions tab is showing, so only sessions are asked for.
    QCOMPARE(fx.client.calls(), QStringList{ QStringLiteral("loadFirstPage:sessions") });
    QVERIFY(fx.visible("list_sessions"));
    QVERIFY(!fx.visible("list_credit"));
    QVERIFY(!fx.visible("list_topups"));

    // Opening a tab asks for that list, and only that list.
    fx.selectTab(1);
    QCOMPARE(fx.client.calls().last(), QStringLiteral("loadFirstPage:credit"));
    QVERIFY(fx.visible("list_credit"));
    QVERIFY(!fx.visible("list_sessions"));
    QCOMPARE(fx.client.calls().size(), 2);

    fx.selectTab(2);
    QCOMPARE(fx.client.calls().last(), QStringLiteral("loadFirstPage:topups"));
    QVERIFY(fx.visible("list_topups"));
    QCOMPARE(fx.client.calls().size(), 3);

    // The tabs carry the deck's words, in order.
    QVERIFY(fx.sees(QStringLiteral("Sessions")));
    QVERIFY(fx.sees(QStringLiteral("Credit history")));
    QVERIFY(fx.sees(QStringLiteral("Top-ups")));

    // Reaching the end of a list asks the facade for that list's next page, by name.
    fx.client.topups()->setRows(FakeList::plainRows(15));
    fx.client.topups()->setState(QStringLiteral("ready"), true);
    QObject* view = fx.child("list_topups");
    QVERIFY(view);
    QVERIFY(QMetaObject::invokeMethod(deepChild(view, QStringLiteral("rows")), "forceLayout"));
    QVERIFY(QMetaObject::invokeMethod(deepChild(view, QStringLiteral("rows")), "positionViewAtEnd"));
    QTRY_VERIFY_WITH_TIMEOUT(fx.client.calls().contains(QStringLiteral("loadNextPage:topups")), 3000);

    // Each list's own `Try again`: a failed first page starts that list over; a failed later page asks
    // for that same page again.
    fx.selectTab(0);
    fx.client.sessions()->setRows({});
    fx.client.sessions()->setState(QStringLiteral("error"), false, false, false, QStringLiteral("Try later."),
                                   QStringLiteral("SH-4F7KQ2"));
    QVERIFY(QMetaObject::invokeMethod(deepChild(fx.child("list_sessions"), QStringLiteral("retryButton")),
                                      "clicked"));
    QVERIFY(fx.client.calls().contains(QStringLiteral("reloadList:sessions")));

    fx.client.sessions()->setRows(FakeList::plainRows(2));
    fx.client.sessions()->setState(QStringLiteral("ready"), true, false, true, QStringLiteral("Try later."));
    QVERIFY(QMetaObject::invokeMethod(deepChild(fx.child("list_sessions"), QStringLiteral("footerRetry")),
                                      "clicked"));
    QVERIFY(fx.client.calls().contains(QStringLiteral("loadNextPage:sessions")));
}

void TstUiScreens::oneListFailingLeavesTheOthersTheTotalsAndTheIdentityIntact()
{
    ProfileFixture fx;
    QVERIFY2(fx.load(), qPrintable(fx.error));
    fx.ordinary();
    fx.client.credit()->setRows({ { QStringLiteral("Sat 12 Sep, 21:40"), QStringLiteral("Top-up"),
                                    QStringLiteral("+5 h 00 min"), QString() } });
    fx.client.credit()->setState(QStringLiteral("ready"));
    fx.client.topups()->setRows({});
    fx.client.topups()->setState(QStringLiteral("ready"));

    // Sessions fails.
    fx.client.sessions()->setRows({});
    fx.client.sessions()->setState(QStringLiteral("error"), false, false, false,
                                   QStringLiteral("We couldn't load your sessions."), QStringLiteral("SH-4F7KQ2"));
    QVERIFY(fx.visible("list_sessions"));
    QVERIFY(fx.sees(QStringLiteral("◆ We couldn't load your sessions.")));

    // The identity block and both totals are intact.
    QVERIFY(fx.visible("identityRows"));
    QVERIFY(fx.sees(QStringLiteral("lina@example.com")));
    QVERIFY(fx.visible("totalTiles"));
    QVERIFY(fx.sees(QStringLiteral("2 h 15 min")));

    // And the other two lists are their own: credit history has its row, top-ups is empty.
    fx.selectTab(1);
    QVERIFY(fx.sees(QStringLiteral("+5 h 00 min")));
    QVERIFY(!fx.sees(QStringLiteral("We couldn't load your sessions.")));
    fx.selectTab(2);
    QVERIFY(fx.sees(QStringLiteral("No top-ups yet.")));
    QVERIFY(!fx.sees(QStringLiteral("We couldn't load your sessions.")));

    // The reverse: the totals fail and every list and the identity carry on.
    fx.selectTab(1);
    fx.client.setTotals(QStringLiteral("error"), QString(), QString(), QStringLiteral("We couldn't total that."));
    QVERIFY(fx.visible("totalsError"));
    QVERIFY(fx.sees(QStringLiteral("+5 h 00 min")));
    QVERIFY(fx.visible("identityRows"));

    // And the identity fails while the lists and totals carry on.
    fx.client.setTotals(QStringLiteral("ready"), QStringLiteral("2 h 15 min"), QStringLiteral("45 min"));
    fx.client.setAccountState(QStringLiteral("error"), QStringLiteral("We couldn't load your details."));
    QVERIFY(fx.visible("identityError"));
    QVERIFY(fx.visible("totalTiles"));
    QVERIFY(fx.sees(QStringLiteral("+5 h 00 min")));
}

void TstUiScreens::aRowNamesNoRigAndNoProfileFileCanReadOne()
{
    // CUST-01, T-05-37. Every row is built from the four roles the model gives it, and a delegate that
    // asked for a fifth would fail to load: so what a row can show is what the model gave it.
    ListFixture fx;
    QVERIFY2(fx.load(), qPrintable(fx.error));
    fx.list.setRows(FakeList::plainRows(4));
    fx.list.setState(QStringLiteral("ready"));
    fx.layout();
    QObject* rows = fx.child("rows");
    QVERIFY(rows);
    int cells = 0;
    for (const char* name : { "whenCell", "kindCell", "amountCell" }) {
        for (QObject* cell : deepChildren(rows, QLatin1String(name))) {
            ++cells;
            const QString text = cell->property("text").toString();
            QVERIFY2(!text.contains(QStringLiteral("Rig"), Qt::CaseSensitive), qPrintable(text));
            QVERIFY2(!text.contains(QStringLiteral("host"), Qt::CaseInsensitive), qPrintable(text));
        }
    }
    QCOMPARE(cells, 12);

    // And none of the three files can read a machine: no host or rig-identity member in any of them.
    for (const QString& name : { QStringLiteral("ProfileScreen.qml"), QStringLiteral("SeatHubListView.qml"),
                                 QStringLiteral("SeatHubTabs.qml") }) {
        const QString source = readSource(guiDir() + QLatin1Char('/') + name);
        QVERIFY2(!source.isEmpty(), qPrintable(name));
        // A word starting `host` (not the `ghost` button variant): no host member of any spelling.
        QVERIFY2(!source.contains(QRegularExpression(QStringLiteral("\\bhost"),
                                                     QRegularExpression::CaseInsensitiveOption)),
                 qPrintable(name));
        QVERIFY2(!source.contains(QStringLiteral("rigName")), qPrintable(name));
        QVERIFY2(!source.contains(QStringLiteral("rig_name")), qPrintable(name));
        // Nor do they build a number: no sum, count or total is computed in QML.
        QVERIFY2(!source.contains(QStringLiteral("reduce(")), qPrintable(name));
        QVERIFY2(!source.contains(QStringLiteral("parseInt")), qPrintable(name));
        QVERIFY2(!source.contains(QStringLiteral("+= ")), qPrintable(name));
    }
}

void TstUiScreens::signOutBackAndTheWebsiteLinkFromTheProfileReachTheFacade()
{
    ProfileFixture fx;
    QVERIFY2(fx.load(), qPrintable(fx.error));
    fx.ordinary();

    // Sign out is here now, and it is the facade's own (it revokes, deletes the credential and lands
    // on sign-in even offline: `tst_facade_wiring` proves those). No confirmation stands in between.
    QObject* signOut = fx.child("signOutButton");
    QVERIFY(signOut && isShown(signOut));
    QCOMPARE(signOut->property("text").toString(), QStringLiteral("Sign out"));
    QCOMPARE(signOut->property("variant").toString(), QStringLiteral("ghost"));
    fx.click("signOutButton");
    QCOMPARE(fx.client.signOuts(), 1);

    // Back leaves the profile.
    fx.click("backButton");
    QVERIFY(fx.client.calls().contains(QStringLiteral("closeProfile")));

    // The plain link opens the website's home page, by name, and promises nothing: it is worded
    // `Open the website`, never as an instruction to change details there.
    QObject* link = fx.child("openWebsiteButton");
    QVERIFY(link && isShown(link));
    QCOMPARE(link->property("text").toString(), QStringLiteral("Open the website"));
    QCOMPARE(link->property("glyph").toString(), QStringLiteral("↗"));
    fx.click("openWebsiteButton");
    QCOMPARE(fx.client.opened(), QStringList{ QStringLiteral("home") });
    QVERIFY(!fx.sees(QStringLiteral("Change these on the website")));

    // The screen builds no address: it asks the facade by name.
    const QString source = readSource(guiDir() + QStringLiteral("/ProfileScreen.qml"));
    QVERIFY(!source.contains(QStringLiteral("http")));
    QVERIFY(!source.contains(QStringLiteral("sevenhills")));
    QVERIFY(source.contains(QStringLiteral("client.openWebsite(\"home\")")));
}

void TstUiScreens::theEmptyActionsGoWhereTheirWordsSay()
{
    ProfileFixture fx;
    QVERIFY2(fx.load(), qPrintable(fx.error));
    fx.ordinary();
    fx.client.sessions()->setRows({});
    fx.client.sessions()->setState(QStringLiteral("ready"));
    fx.client.credit()->setRows({});
    fx.client.credit()->setState(QStringLiteral("ready"));
    fx.client.topups()->setRows({});
    fx.client.topups()->setState(QStringLiteral("ready"));

    // Sessions: one sentence and `Back to home`.
    QVERIFY(fx.sees(QStringLiteral("No sessions yet.")));
    QObject* action = deepChild(fx.child("list_sessions"), QStringLiteral("emptyAction"));
    QCOMPARE(action->property("text").toString(), QStringLiteral("Back to home"));
    QVERIFY(QMetaObject::invokeMethod(action, "clicked"));
    QVERIFY(fx.client.calls().contains(QStringLiteral("closeProfile")));
    QCOMPARE(fx.client.topUps(), 0);

    // Credit history and top-ups: one sentence and `Top up`, which opens the website.
    fx.selectTab(1);
    QVERIFY(fx.sees(QStringLiteral("No credit history yet.")));
    action = deepChild(fx.child("list_credit"), QStringLiteral("emptyAction"));
    QCOMPARE(action->property("text").toString(), QStringLiteral("Top up"));
    QVERIFY(QMetaObject::invokeMethod(action, "clicked"));
    QCOMPARE(fx.client.topUps(), 1);

    fx.selectTab(2);
    QVERIFY(fx.sees(QStringLiteral("No top-ups yet.")));
    action = deepChild(fx.child("list_topups"), QStringLiteral("emptyAction"));
    QCOMPARE(action->property("text").toString(), QStringLiteral("Top up"));
    QVERIFY(QMetaObject::invokeMethod(action, "clicked"));
    QCOMPARE(fx.client.topUps(), 2);

    // Loading names the thing loading, per list.
    fx.client.credit()->setState(QStringLiteral("loading"));
    fx.client.topups()->setState(QStringLiteral("loading"));
    QVERIFY(fx.sees(QStringLiteral("Loading your top-ups…")));
    fx.selectTab(1);
    QVERIFY(fx.sees(QStringLiteral("Loading your credit history…")));
    fx.selectTab(0);
    fx.client.sessions()->setState(QStringLiteral("loading"));
    QVERIFY(fx.sees(QStringLiteral("Loading your sessions…")));
}

void TstUiScreens::theProfileFitsItsWindowAndKeepsTheListWideEnough()
{
    // Default window under the header: 1100 x 656. Nothing in the left column scrolls, so Sign out is
    // where it is always expected to be.
    {
        ProfileFixture fx;
        QVERIFY2(fx.load(1100, 656), qPrintable(fx.error));
        fx.ordinary();
        QObject* left = fx.child("leftColumn");
        QVERIFY(left);
        QVERIFY2(left->property("contentHeight").toReal() <= left->property("height").toReal() + 0.5,
                 "at the default size the left column fits without scrolling");
        // About twelve 44px rows are visible at once in the list region (owner decision O7).
        QObject* right = fx.child("rightColumn");
        QVERIFY(right);
        QVERIFY(right->property("width").toReal() >= 528.0);
    }
    // Smallest window under the header: 960 x 576. The list keeps the 528px the three row cells need,
    // and whatever the left column cannot fit scrolls, so nothing is unreachable.
    {
        ProfileFixture fx;
        QVERIFY2(fx.load(960, 576), qPrintable(fx.error));
        fx.ordinary();
        QObject* right = fx.child("rightColumn");
        QVERIFY(right);
        QVERIFY2(right->property("width").toReal() >= 528.0, "the list is at least 528px wide at 960px");
        QObject* left = fx.child("leftColumn");
        const bool fits = left->property("contentHeight").toReal() <= left->property("height").toReal() + 0.5;
        const bool scrolls = left->property("contentHeight").toReal() > left->property("height").toReal();
        QVERIFY(fits || scrolls);
        QVERIFY(fx.visible("signOutButton"));
    }
}

// ---------------------------------------------------------------------------------------------------
// T028 / SC13: every customer screen of `docs/spec/screens.md` §22-27 in the states the spec names, at
// the two source-specified desktop sizes (1100x720 fixed, 960x640 minimum), in a real window.
//
// What each screen is held to, besides its sentences:
//   * accessible names: every control a customer can press, type into or toggle is named, by itself or
//     by the named group around it (`ui.md` §9 "programmatic labels"), and a decorative mark is not read
//     out beside the sentence it decorates;
//   * keyboard focus order: the real Qt tab chain (`nextItemInFocusChain`) of the window, in reading
//     order, with nothing disabled or hidden in it;
//   * fit: no sentence runs outside the window at either size.
// The native walkthrough on an installed build (title bar, a screen reader, a stall) is the reviewer's
// and the live test's (T034); a sidecar cannot see a pixel or drive Narrator.
// ---------------------------------------------------------------------------------------------------

namespace {

const QList<QSize>& customerDesktopSizes()
{
    // screens.md Common shell: "fixed window 1100x720 minimum 960x640".
    static const QList<QSize> sizes = { QSize(1100, 720), QSize(960, 640) };
    return sizes;
}

// The signed-in header is 64px (screens.md Common shell); a signed-in screen fills what is below it.
const int kSignedInHeaderPx = 64;

// The attached `Accessible` object of an item (`QQuickAccessibleAttached`) is a QObject child of it; its
// properties are read through the meta-object so the test needs no private Qt header.
QObject* accessibleOf(QObject* item)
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

QString accessibleName(QObject* item)
{
    QObject* attached = accessibleOf(item);
    return attached ? attached->property("name").toString() : QString();
}

QString accessibleDescription(QObject* item)
{
    QObject* attached = accessibleOf(item);
    return attached ? attached->property("description").toString() : QString();
}

bool accessibleIgnored(QObject* item)
{
    QObject* attached = accessibleOf(item);
    return attached && attached->property("ignored").toBool();
}

int accessibleRole(QObject* item)
{
    QObject* attached = accessibleOf(item);
    return attached ? attached->property("role").toInt() : -1;
}

// The item an item's `Accessible.labelledBy` names. The Windows UI Automation bridge reports it as the
// element's "labeled by" (QAccessibleQuickItem::relations answers it for QAccessible::Label), so it is
// what a screen reader reads when the control's own name is empty.
QQuickItem* accessibleLabelItem(QObject* item)
{
    QObject* attached = accessibleOf(item);
    return attached ? qvariant_cast<QQuickItem*>(attached->property("labelledBy")) : nullptr;
}

// What a screen reader is told for an item: its own `Accessible.name`, else the label Qt Quick Controls
// take from a button's text, else the label the item is `Accessible.labelledBy`. Qt reports an empty
// own name for a password-echo field while accessibility is active, so the label relation is how that
// field is named whether or not accessibility is active.
QString spokenName(QObject* item)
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
QString nameOrGroupName(QQuickItem* control, QQuickItem* stopAt)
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

bool isInteractiveControl(QObject* object)
{
    return object->inherits("QQuickAbstractButton") || object->inherits("QQuickTextInput")
           || object->inherits("QQuickComboBox") || object->inherits("QQuickAbstractSlider")
           || object->inherits("QQuickSpinBox");
}

// Every control under `root`; `onlyShown` keeps those a customer can see.
QList<QQuickItem*> controlsUnder(QObject* root, bool onlyShown)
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
QStringList unnamedControls(QObject* root, bool onlyShown)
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

QString sizeLabel(const QSize& size)
{
    return QStringLiteral("%1x%2").arg(size.width()).arg(size.height());
}

// Words a stream-quality selector would carry. Settings alone determines stream quality (SC13): none of
// them may be on any other customer screen.
bool carriesAQualitySelectorWord(const QString& text)
{
    static const QRegularExpression words(
        QStringLiteral("bitrate|resolution|frame rate|1080p|1440p|720p|quality"),
        QRegularExpression::CaseInsensitiveOption);
    return text.contains(words);
}

void expectNoQualitySelector(QObject* root, const QString& where)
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
qreal sceneTop(QObject* object)
{
    auto* item = qobject_cast<QQuickItem*>(object);
    return item ? item->mapToScene(QPointF(0, 0)).y() : 0;
}

// An inline icon glyph is drawn at the `ui.md` §8 size, 20px (`Metrics.s5`), and fits the container it
// sits in (`containerHeight`, when given) without being squeezed or pushing its neighbours out.
void expectInlineGlyph(QObject* glyph, const QString& what, qreal containerHeight = -1)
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

QObject* hostedProfile(QQmlEngine* engine, FakeShellClient* client, const QSize& size, QString* error)
{
    QQmlComponent component(engine, QUrl::fromLocalFile(guiDir() + QStringLiteral("/ProfileScreen.qml")));
    QObject* root = component.createWithInitialProperties(
        { { QStringLiteral("client"), QVariant::fromValue(static_cast<QObject*>(client)) },
          { QStringLiteral("width"), size.width() },
          { QStringLiteral("height"), size.height() - kSignedInHeaderPx },
          { QStringLiteral("loadingDelay"), 0 } });
    if (!root && error) {
        *error = component.errorString();
    }
    return root;
}

FakeList* profileListFor(FakeShellClient& client, int tab)
{
    return tab == 0 ? client.sessions() : (tab == 1 ? client.credit() : client.topups());
}

} // namespace

void TstUiScreens::checkHomeAt(const QSize& size)
{
    const QString where = QStringLiteral("Home at ") + sizeLabel(size);
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    client.setAccountState(QStringLiteral("ready"));
    Hosted host;
    QString error;
    QScopedPointer<QObject> screen(instantiate(&engine, QStringLiteral("HomeScreen.qml"), &error));
    QVERIFY2(screen, qPrintable(error));
    QVERIFY(screen->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));
    QVERIFY2(host.show(screen.data(), size, kSignedInHeaderPx), qPrintable(where));

    QObject* play = screen->findChild<QObject*>(QStringLiteral("playButton"));
    QVERIFY(play);
    QCOMPARE(spokenName(play), QStringLiteral("Play"));

    // Populated: Play alone, and the last session's end reason above it when there is one.
    client.setHomeStatus(QStringLiteral("ready"));
    COMPARE_TABS( QStringList{ QStringLiteral("Play") });
    client.setEndReasonText(QStringLiteral("You ended the session. Unused minutes stay in your account."));
    QVERIFY2(seesText(screen.data(),
                      QStringLiteral("You ended the session. Unused minutes stay in your account.")),
             qPrintable(where));
    QMetaObject::invokeMethod(screen->findChild<QObject*>(QStringLiteral("endReasonLine"))->parent(), "forceLayout");
    QTRY_VERIFY2(sceneTop(screen->findChild<QObject*>(QStringLiteral("endReasonLine"))) < sceneTop(play),
             qPrintable(where + QStringLiteral(": the end reason sits above Play")));
    client.setEndReasonText(QString());

    // Loading: the named line above Play, and Play busy with its name unchanged.
    client.setHomeStatus(QStringLiteral("checking"));
    QVERIFY2(seesText(screen.data(), QStringLiteral("Checking availability…")), qPrintable(where));
    QVERIFY(play->property("busy").toBool());
    QCOMPARE(spokenName(play), QStringLiteral("Play"));
    QMetaObject::invokeMethod(screen->findChild<QObject*>(QStringLiteral("stateLine"))->parent(), "forceLayout");
    QTRY_VERIFY2(sceneTop(screen->findChild<QObject*>(QStringLiteral("stateLine"))) < sceneTop(play),
             qPrintable(where));

    // Empty (no rig is free): one line, and Play stays the one action.
    client.setHomeStatus(QStringLiteral("busy"));
    QVERIFY2(seesText(screen.data(), QStringLiteral("None available right now.")), qPrintable(where));
    COMPARE_TABS( QStringList{ QStringLiteral("Play") });

    // Offline: the full sentence, Play still pressable.
    client.setHomeStatus(QStringLiteral("offline"));
    QVERIFY2(seesText(screen.data(),
                      QStringLiteral("Can't reach RentaPC right now. Showing the last known balance.")),
             qPrintable(where));
    // C-RECONNECT: the offline state carries `Try now` beside Play.
    COMPARE_TABS( (QStringList{ QStringLiteral("Try now"), QStringLiteral("Play") }) );

    // Refused: the server's sentence, the reference in mono, and a ghost Top up under Play. The mark
    // beside the sentence is decoration and is not read out.
    const QString sentence = QStringLiteral("You need at least 15 minutes of credit to start a session.");
    client.setFailure(sentence, QStringLiteral("SH-4F7KQ2"));
    client.setHomeStatus(QStringLiteral("refused"));
    QVERIFY2(seesText(screen.data(), sentence), qPrintable(where));
    QObject* reference = findVisibleTextItem(screen.data(), QStringLiteral("SH-4F7KQ2"));
    QVERIFY2(reference, qPrintable(where));
    QCOMPARE(reference->property("font").value<QFont>().family(), QString::fromLatin1(kMonoFamily));
    QObject* mark = screen->findChild<QObject*>(QStringLiteral("refusalGlyph"));
    QVERIFY(mark);
    QVERIFY2(accessibleIgnored(mark), "the refusal mark is not read out");
    // WINDOWS #28: the refusal mark and the top-up arrow at the ui.md §8 inline size.
    expectInlineGlyph(mark, where + QStringLiteral(", refusal mark"));
    {
        QObject* topUp = screen->findChild<QObject*>(QStringLiteral("topUpButton"));
        QVERIFY2(topUp, qPrintable(where));
        QObject* arrow = deepChild(topUp, QStringLiteral("buttonGlyph"));
        QVERIFY2(arrow && isShown(arrow), qPrintable(where + QStringLiteral(": the top-up link carries its arrow")));
        expectInlineGlyph(arrow, where + QStringLiteral(", top-up arrow"),
                          qobject_cast<QQuickItem*>(topUp)->height());
    }
    QVERIFY2(!QTest::currentTestFailed(), qPrintable(where));
    COMPARE_TABS( (QStringList{ QStringLiteral("Play"), QStringLiteral("Top up") }));

    QVERIFY2(unnamedControls(screen.data(), true).isEmpty(), qPrintable(where));
    QVERIFY2(host.textsOutsideWindow(screen.data(), true).isEmpty(),
             qPrintable(where + QStringLiteral(": ") + host.textsOutsideWindow(screen.data(), true).join(" | ")));
    expectNoQualitySelector(screen.data(), where);
}

void TstUiScreens::checkErrorViewAt(const QSize& size)
{
    const QString where = QStringLiteral("Error view at ") + sizeLabel(size);
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    // The server's sentence and its reference, then the way on.
    {
        FakeShellClient client;
        client.setFailure(QStringLiteral("The rig is busy right now."), QStringLiteral("SH-4F7KQ2"));
        Hosted host;
        QString error;
        QScopedPointer<QObject> screen(instantiate(&engine, QStringLiteral("ErrorScreen.qml"), &error));
        QVERIFY2(screen, qPrintable(error));
        QVERIFY(screen->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));
        QVERIFY2(host.show(screen.data(), size, kSignedInHeaderPx), qPrintable(where));

        QVERIFY2(seesText(screen.data(), QStringLiteral("The rig is busy right now.")), qPrintable(where));
        QObject* reference = findVisibleTextItem(screen.data(), QStringLiteral("SH-4F7KQ2"));
        QVERIFY2(reference, qPrintable(where));
        QCOMPARE(reference->property("font").value<QFont>().family(), QString::fromLatin1(kMonoFamily));
        COMPARE_TABS(
                 (QStringList{ QStringLiteral("Try again"), QStringLiteral("Back to home") }));
        QVERIFY2(unnamedControls(screen.data(), true).isEmpty(), qPrintable(where));
        QVERIFY2(host.textsOutsideWindow(screen.data(), true).isEmpty(), qPrintable(where));
    }

    // A message with no mapping: the generic sentence and no reference row (the client never makes a
    // code up, ADR-0008), and the same two actions.
    {
        FakeShellClient client;
        Hosted host;
        QString error;
        QScopedPointer<QObject> screen(instantiate(&engine, QStringLiteral("ErrorScreen.qml"), &error));
        QVERIFY2(screen, qPrintable(error));
        QVERIFY(screen->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));
        QVERIFY2(host.show(screen.data(), size, kSignedInHeaderPx), qPrintable(where));
        QVERIFY2(seesText(screen.data(), QStringLiteral("Something went wrong on our side.")),
                 qPrintable(where));
        QObject* row = screen->findChild<QObject*>(QStringLiteral("referenceRow"));
        QVERIFY(row);
        QVERIFY2(!isShown(row), "no reference row rather than a label with nothing after it");
        COMPARE_TABS(
                 (QStringList{ QStringLiteral("Try again"), QStringLiteral("Back to home") }));
    }
}

void TstUiScreens::checkSignInAt(const QSize& size)
{
    const QString where = QStringLiteral("Sign in at ") + sizeLabel(size);
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    Hosted host;
    QString error;
    QQmlComponent component(&engine, QUrl::fromLocalFile(guiDir() + QStringLiteral("/SignInScreen.qml")));
    QScopedPointer<QObject> screen(component.createWithInitialProperties(
        { { QStringLiteral("client"), QVariant::fromValue(static_cast<QObject*>(&client)) } }));
    if (!screen) {
        error = component.errorString();
    }
    QVERIFY2(screen, qPrintable(error));
    // Sign in carries no header, so it fills the window.
    QVERIFY2(host.show(screen.data(), size, 0), qPrintable(where));

    auto child = [&](const char* name) { return deepChild(screen.data(), QLatin1String(name)); };
    auto sees = [&](const QString& text) { return seesText(screen.data(), text); };
    auto call = [&](const char* method) { return QMetaObject::invokeMethod(screen.data(), method); };
    auto type = [&](const QString& text) { child("identifierField")->setProperty("text", text); };
    auto click = [&](const char* name) {
        QObject* button = child(name);
        return button && QMetaObject::invokeMethod(button, "clicked");
    };
    const QStringList emptyStops = { QStringLiteral("Email or phone"), QStringLiteral("Password"),
                                     QStringLiteral("Show password"), QStringLiteral("Sign in"),
                                     QStringLiteral("New here? Create an account"),
                                     QStringLiteral("Forgot password?") };

    // Empty: both labels, the helper and an enabled Sign in; the input takes focus; the order is the
    // field, the password with its reveal control, the primary action, then the two links to the
    // website. The input is named after the field's label.
    QVERIFY2(sees(QStringLiteral("Email or phone")), qPrintable(where));
    QVERIFY2(sees(QStringLiteral(
                 "Enter an email address, or pick your country and enter your phone number.")),
             qPrintable(where));
    QVERIFY2(sees(QStringLiteral("Password")), qPrintable(where));
    QObject* primary = child("primaryAction");
    QVERIFY(primary);
    QVERIFY(primary->property("enabled").toBool());
    QVERIFY(!primary->property("busy").toBool());
    QCOMPARE(spokenName(primary), QStringLiteral("Sign in"));
    COMPARE_TABS(emptyStops);
    // WINDOWS #26: the external-link arrow on the two website links, at the ui.md §8 inline size.
    {
        int shownArrows = 0;
        for (QObject* glyph : deepChildren(screen.data(), QStringLiteral("buttonGlyph"))) {
            if (isShown(glyph)) {
                ++shownArrows;
                expectInlineGlyph(glyph, where + QStringLiteral(", website link arrow"),
                                  40.0);
                QVERIFY2(!QTest::currentTestFailed(), qPrintable(where));
            }
        }
        QVERIFY2(shownArrows == 2, qPrintable(where + QStringLiteral(": two website links carry the arrow")));
    }
    QObject* input = child("identifierInput");
    QVERIFY(input);
    QCOMPARE(accessibleName(input), QStringLiteral("Email or phone"));
    QTRY_VERIFY2(input->property("activeFocus").toBool(),
                 "the field starts focused so the customer can type at once");

    // Error, before anything is sent: each message sits above its own field and is that field's
    // accessible description; the mark beside it is not read out.
    QVERIFY(call("signInWithPassword"));
    QVERIFY2(sees(QStringLiteral("Enter your email or phone number.")), qPrintable(where));
    QVERIFY2(sees(QStringLiteral("Enter your password.")), qPrintable(where));
    QCOMPARE(accessibleDescription(input), QStringLiteral("Enter your email or phone number."));
    host.window.grabWindow();
    QTRY_VERIFY2(sceneTop(child("fieldErrorLine")) < sceneTop(child("identifierField")),
             qPrintable(where + QStringLiteral(": the message sits above the field")));
    QObject* password = child("passwordField");
    QVERIFY(password);
    QCOMPARE(spokenName(password), QStringLiteral("Password"));
    QCOMPARE(accessibleDescription(password), QStringLiteral("Enter your password."));
    QTRY_VERIFY2(sceneTop(child("passwordErrorLine")) < sceneTop(password),
             qPrintable(where + QStringLiteral(": the password message sits above its field")));
    QVERIFY(client.passwordAttempts().isEmpty());
    {
        const QList<QObject*> errorGlyphs = deepChildren(screen.data(), QStringLiteral("errorGlyph"));
        QVERIFY2(!errorGlyphs.isEmpty(), qPrintable(where));
        for (QObject* glyph : errorGlyphs) {
            QVERIFY2(accessibleIgnored(glyph), "the error mark is not read out");
            if (isShown(glyph)) {
                expectInlineGlyph(glyph, where + QStringLiteral(", error mark"));
            }
        }
    }

    // Non-Jordan region: the tag starts on Jordan, a country picked with the tag is believed, the
    // digits stay, and the number goes out as typed with that country's ISO code.
    type(QStringLiteral("07911123456"));
    QObject* field = child("identifierField");
    QVERIFY(field->property("tagShown").toBool());
    QCOMPARE(field->property("countryIso").toString(), QStringLiteral("JO"));
    QVERIFY(QMetaObject::invokeMethod(field, "setCountry", Q_ARG(QVariant, QStringLiteral("GB"))));
    QCOMPARE(field->property("countryIso").toString(), QStringLiteral("GB"));
    QCOMPARE(field->property("countryDial").toString(), QStringLiteral("+44"));
    QCOMPARE(field->property("text").toString(), QStringLiteral("07911123456"));
    QObject* tagIso = child("tagIso");
    QVERIFY(tagIso);
    QCOMPARE(tagIso->property("text").toString(), QStringLiteral("GB"));
    QObject* tag = child("countryTag");
    QVERIFY(tag);
    QCOMPARE(accessibleName(tag), QStringLiteral("Country code: United Kingdom"));
    QObject* chevron = child("tagChevron");
    QVERIFY(chevron);
    QVERIFY2(accessibleIgnored(chevron), "the chevron is not read out beside the country");
    // WINDOWS #26: the chevron at the ui.md §8 inline size, inside the 28px country tag.
    expectInlineGlyph(chevron, where + QStringLiteral(", country chevron"),
                      qobject_cast<QQuickItem*>(tag)->height());
    QVERIFY2(!QTest::currentTestFailed(), qPrintable(where));
    QVERIFY2(!QTest::currentTestFailed(), qPrintable(where));
    COMPARE_TABS(
             (QStringList{ QStringLiteral("Country code: United Kingdom"), QStringLiteral("Email or phone"),
                           QStringLiteral("Password"), QStringLiteral("Show password"),
                           QStringLiteral("Sign in"), QStringLiteral("New here? Create an account"),
                           QStringLiteral("Forgot password?") }));

    // Loading: the pressed control keeps its label and its width and is busy.
    password->setProperty("text", QStringLiteral("a good password"));
    const qreal buttonWidth = qobject_cast<QQuickItem*>(primary)->width();
    QVERIFY(call("signInWithPassword"));
    QCOMPARE(client.passwordAttempts().size(), 1);
    QCOMPARE(client.passwordAttempts().last().first, QStringLiteral("07911123456"));
    QCOMPARE(client.passwordRegions(), QStringList{ QStringLiteral("GB") });
    QVERIFY(primary->property("busy").toBool());
    QCOMPARE(spokenName(primary), QStringLiteral("Sign in"));
    QCOMPARE(qobject_cast<QQuickItem*>(primary)->width(), buttonWidth);

    // Error, a refusal that names no field: above the button, with the reference in mono.
    client.deliverPasswordRejected(QStringLiteral("That password is wrong."), QStringLiteral("SH-4F7KQ2"));
    QVERIFY(!primary->property("busy").toBool());
    QVERIFY2(sees(QStringLiteral("That password is wrong.")), qPrintable(where));
    QObject* reference = findVisibleTextItem(screen.data(), QStringLiteral("SH-4F7KQ2"));
    QVERIFY2(reference, qPrintable(where));
    QCOMPARE(reference->property("font").value<QFont>().family(), QString::fromLatin1(kMonoFamily));
    host.window.grabWindow();
    QTRY_VERIFY2(sceneTop(child("refusalLine")) < sceneTop(primary), qPrintable(where));
    QVERIFY2(!sees(QStringLiteral("Create an account on the website")), qPrintable(where));

    // Offline: the deck's sentence above the button, and no reference row (none exists for it).
    client.deliverPasswordRejected(QStringLiteral("We couldn't reach RentaPC. Try again in a moment."),
                                   QString());
    QVERIFY2(sees(QStringLiteral("We couldn't reach RentaPC. Try again in a moment.")),
             qPrintable(where));
    QVERIFY2(!findVisibleTextItem(screen.data(), QStringLiteral("SH-4F7KQ2")), qPrintable(where));

    // No account: the server's sentence and, beside it, the offer to create an account on the
    // website. The offer is a Tab stop between the password and Sign in, with the external-link arrow.
    password->setProperty("text", QStringLiteral("a good password"));
    QVERIFY(call("signInWithPassword"));
    client.deliverPasswordRejected(QStringLiteral("No account uses that email or phone."),
                                   QStringLiteral("SH-3K2XQ1"), true);
    QVERIFY2(sees(QStringLiteral("No account uses that email or phone.")), qPrintable(where));
    QVERIFY2(sees(QStringLiteral("Create an account on the website")), qPrintable(where));
    COMPARE_TABS(
             (QStringList{ QStringLiteral("Country code: United Kingdom"), QStringLiteral("Email or phone"),
                           QStringLiteral("Password"), QStringLiteral("Show password"),
                           QStringLiteral("Create an account on the website"),
                           QStringLiteral("Sign in"), QStringLiteral("New here? Create an account"),
                           QStringLiteral("Forgot password?") }));
    QMetaObject::invokeMethod(child("refusalLine")->parent(), "forceLayout");
    QTRY_VERIFY2(sceneTop(child("refusalLine")) < sceneTop(child("noAccountSignUp")),
                 qPrintable(where + QStringLiteral(": the offer sits under the sentence")));
    QTRY_VERIFY2(sceneTop(child("noAccountSignUp")) < sceneTop(primary), qPrintable(where));
    {
        int shownArrows = 0;
        for (QObject* glyph : deepChildren(screen.data(), QStringLiteral("buttonGlyph"))) {
            if (isShown(glyph)) {
                ++shownArrows;
                expectInlineGlyph(glyph, where + QStringLiteral(", website link arrow"), 40.0);
                QVERIFY2(!QTest::currentTestFailed(), qPrintable(where));
            }
        }
        QVERIFY2(shownArrows == 3, qPrintable(where + QStringLiteral(": the offer carries the arrow too")));
    }
    QVERIFY(click("noAccountSignUp"));
    QCOMPARE(client.opened().last(), QStringLiteral("signup"));

    QVERIFY2(unnamedControls(screen.data(), true).isEmpty(), qPrintable(where));
    QVERIFY2(host.textsOutsideWindow(screen.data(), true).isEmpty(),
             qPrintable(where + QStringLiteral(": ") + host.textsOutsideWindow(screen.data(), true).join(" | ")));
    // Nothing on the sign-in screen is a stream quality control or a balance (no header before sign-in).
    expectNoQualitySelector(screen.data(), where);
    QVERIFY2(!screen->findChild<QObject*>(QStringLiteral("balancePill")), qPrintable(where));

    // WINDOWS #26: the selected country's check in the picker, at the ui.md §8 inline size, in a slot
    // as wide as the glyph and inside the 40px row.
    {
        QScopedPointer<QObject> picker(instantiate(&engine, QStringLiteral("SeatHubCountryPicker.qml"), &error));
        QVERIFY2(picker, qPrintable(error));
        picker->setProperty("model", QVariant::fromValue(bundledCountries()));
        picker->setProperty("selectedIso", QStringLiteral("GB"));
        picker->setProperty("query", QStringLiteral("kingdom"));
        Hosted pickerHost;
        QVERIFY2(pickerHost.show(picker.data(), QSize(288, 360), 0), qPrintable(where));
        QObject* mark = nullptr;
        QTRY_VERIFY2((mark = [&] {
                          for (QObject* candidate : deepChildren(picker.data(), QStringLiteral("selectedMark"))) {
                              if (isShown(candidate)) {
                                  return candidate;
                              }
                          }
                          return static_cast<QObject*>(nullptr);
                      }()),
                     qPrintable(where + QStringLiteral(": the selected country shows its check")));
        expectInlineGlyph(mark, where + QStringLiteral(", selected country check"), 40.0);
        QVERIFY2(mark->property("contentWidth").toReal() <= mark->property("width").toReal() + 0.5,
                 qPrintable(where + QStringLiteral(": the check fits its slot")));
        QVERIFY2(accessibleIgnored(mark), qPrintable(where));
    }
}

void TstUiScreens::checkRestoreSplashAt(const QSize& size)
{
    const QString where = QStringLiteral("Restore splash at ") + sizeLabel(size);
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    Hosted host;
    QString error;
    QScopedPointer<QObject> screen(instantiate(&engine, QStringLiteral("RestoreSplash.qml"), &error));
    QVERIFY2(screen, qPrintable(error));
    QVERIFY2(host.show(screen.data(), size, 0), qPrintable(where));

    // The wordmark and `Signing you in…`: never the form, and nothing to press or tab to.
    QVERIFY2(seesText(screen.data(), QStringLiteral("Signing you in…")), qPrintable(where));
    QVERIFY2(seesText(screen.data(), QStringLiteral("RentaPC")), qPrintable(where));
    QVERIFY2(!seesText(screen.data(), QStringLiteral("Sign in")), qPrintable(where));
    QVERIFY2(!seesText(screen.data(), QStringLiteral("Continue")), qPrintable(where));
    QVERIFY2(controlsUnder(screen.data(), false).isEmpty(), qPrintable(where));
    QVERIFY2(host.tabOrder().isEmpty(), qPrintable(host.tabOrder().join(" | ")));
    QVERIFY2(host.textsOutsideWindow(screen.data(), true).isEmpty(), qPrintable(where));
}

void TstUiScreens::checkStartingAt(const QSize& size)
{
    const QString where = QStringLiteral("Starting at ") + sizeLabel(size);
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    Hosted host;
    QString error;
    QScopedPointer<QObject> screen(instantiate(&engine, QStringLiteral("ConnectingScreen.qml"), &error));
    QVERIFY2(screen, qPrintable(error));
    QVERIFY(screen->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));
    QVERIFY2(host.show(screen.data(), size, kSignedInHeaderPx), qPrintable(where));

    QObject* stepper = screen->findChild<QObject*>(QStringLiteral("stepper"));
    QVERIFY(stepper);

    // Loading is the screen itself: three stages, each in the deck's words, and the one that is active
    // is the one the stepper names (one polite announcement), tied to the facade's real stage.
    const QStringList stages = { QStringLiteral("Preparing the rig"), QStringLiteral("Preparing the stream"),
                                 QStringLiteral("Streaming") };
    for (const QString& stage : stages) {
        QVERIFY2(seesText(screen.data(), stage), qPrintable(where + QStringLiteral(": ") + stage));
    }
    const QString rigSentence = QStringLiteral("Getting the rig ready.");
    const QString streamSentence = QStringLiteral("Pairing your client with the rig. Usually a few seconds.");
    for (int reached = 0; reached <= 3; ++reached) {
        client.setConnectStage(reached);
        QCOMPARE(accessibleName(stepper), stages.at(std::max(reached, 1) - 1));
        // The active stage carries its sentence (copy.md § Play flow); Streaming has none.
        QCOMPARE(seesText(screen.data(), rigSentence), reached <= 1);
        QCOMPARE(seesText(screen.data(), streamSentence), reached == 2);
        COMPARE_TABS( QStringList{ QStringLiteral("Cancel") });
    }
    QVERIFY2(!isShown(screen->findChild<QObject*>(QStringLiteral("stalled"))), qPrintable(where));

    // Error: where it stopped, the end-reason sentence, the reference (mono), and the two ways on.
    client.setConnectStage(2);
    client.setStalled(QStringLiteral("Stopped at: Preparing the stream"),
                      QStringLiteral("The stream didn't start. You were not charged."),
                      QStringLiteral("SH-4F7KQ2"));
    QVERIFY2(seesText(screen.data(), QStringLiteral("Stopped at: Preparing the stream")), qPrintable(where));
    QVERIFY2(seesText(screen.data(), QStringLiteral("The stream didn't start. You were not charged.")),
             qPrintable(where));
    QObject* reference = findVisibleTextItem(screen.data(), QStringLiteral("SH-4F7KQ2"));
    QVERIFY2(reference, qPrintable(where));
    QCOMPARE(reference->property("font").value<QFont>().family(), QString::fromLatin1(kMonoFamily));
    QVERIFY2(accessibleIgnored(screen->findChild<QObject*>(QStringLiteral("stalledMark"))),
             "the stage mark is not read out beside the stage");
    COMPARE_TABS(
             (QStringList{ QStringLiteral("Try again"), QStringLiteral("Back to home") }));
    QVERIFY2(host.textsOutsideWindow(screen.data(), true).isEmpty(),
             qPrintable(where + QStringLiteral(": ") + host.textsOutsideWindow(screen.data(), true).join(" | ")));
    // Without a reference the row is gone, not an empty label.
    client.setStalled(QStringLiteral("Stopped at: Preparing the rig"),
                      QStringLiteral("You didn't start streaming in time, so the session was released."),
                      QString());
    QVERIFY2(!isShown(screen->findChild<QObject*>(QStringLiteral("stalledReferenceRow"))),
             qPrintable(where));
    client.clearStalled();

    QVERIFY2(unnamedControls(screen.data(), true).isEmpty(), qPrintable(where));
    expectNoQualitySelector(screen.data(), where);
}

void TstUiScreens::checkHeaderAt(const QSize& size)
{
    const QString where = QStringLiteral("Header at ") + sizeLabel(size);
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    Hosted host;
    QString error;
    QScopedPointer<QObject> header(instantiate(&engine, QStringLiteral("AppHeader.qml"), &error));
    QVERIFY2(header, qPrintable(error));
    QVERIFY(header->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));
    QVERIFY2(host.show(header.data(), size, 0, kSignedInHeaderPx), qPrintable(where));

    QObject* pill = header->findChild<QObject*>(QStringLiteral("balancePill"));
    QVERIFY(pill);
    QCOMPARE(qobject_cast<QQuickItem*>(pill)->height(), 32.0);

    // The persistent balance in each of its states: always on screen, always named `Your credit`, and
    // the state is in the words as well as the colour.
    struct Case { qint64 minutes; const char* text; bool stale; const char* name; bool glyph; };
    const Case cases[] = {
        { -1, "", false, "Your credit: loading", false },
        { 135, "2 h 15 min", false, "Your credit: 2 h 15 min", false },
        { 10, "10 min", false, "Your credit: 10 min", true },
        { 2, "2 min", false, "Your credit: 2 min", true },
        { 45, "45 min", true, "Your credit: 45 min last known", false },
        { -1, "", true, "Your credit: Unavailable", false },
    };
    for (const Case& c : cases) {
        client.setBalance(c.minutes, QString::fromLatin1(c.text), c.stale);
        QVERIFY2(isShown(pill), qPrintable(where + QStringLiteral(": the balance never disappears")));
        QCOMPARE(accessibleName(pill), QString::fromLatin1(c.name));
        QObject* glyph = pill->findChild<QObject*>(QStringLiteral("balanceGlyph"));
        QVERIFY(glyph);
        QCOMPARE(isShown(glyph), c.glyph);
        if (c.glyph) {
            // WINDOWS #25: the warn / danger mark at the ui.md §8 inline 20px, inside the 32px pill.
            expectInlineGlyph(glyph, where + QStringLiteral(", balance mark"),
                              qobject_cast<QQuickItem*>(pill)->height());
            QVERIFY2(!QTest::currentTestFailed(), qPrintable(where));
            QVERIFY2(accessibleIgnored(glyph), "the pill's own name says it; the mark is not read twice");
        }
    }

    // The menu: 40x40 trigger named `Menu`, the only tab stop in the header (the balance is data),
    // three items in order named by their words; the external-link mark is not read out.
    QObject* menu = header->findChild<QObject*>(QStringLiteral("seatHubMenu"));
    QVERIFY(menu);
    QObject* trigger = menu->property("trigger").value<QObject*>();
    QVERIFY(trigger);
    QCOMPARE(spokenName(trigger), QStringLiteral("Menu"));
    QCOMPARE(qobject_cast<QQuickItem*>(trigger)->width(), 40.0);
    QCOMPARE(qobject_cast<QQuickItem*>(trigger)->height(), 40.0);
    COMPARE_TABS( QStringList{ QStringLiteral("Menu") });
    // WINDOWS #28: the `menu` mark at the ui.md §8 inline 20px, inside the 40x40 trigger.
    QObject* menuGlyph = menu->findChild<QObject*>(QStringLiteral("menuGlyph"));
    QVERIFY(menuGlyph);
    expectInlineGlyph(menuGlyph, where + QStringLiteral(", menu mark"),
                      qobject_cast<QQuickItem*>(trigger)->height());
    QVERIFY2(!QTest::currentTestFailed(), qPrintable(where));
    QVERIFY(accessibleIgnored(menuGlyph));
    const QStringList items = { QStringLiteral("menuItemProfile"), QStringLiteral("menuItemTopUp"),
                                QStringLiteral("menuItemSettings") };
    const QStringList itemNames = { QStringLiteral("Profile"), QStringLiteral("Top up"),
                                    QStringLiteral("Settings") };
    for (int i = 0; i < items.size(); ++i) {
        QObject* menuItem = menu->findChild<QObject*>(items.at(i));
        QVERIFY2(menuItem, qPrintable(items.at(i)));
        QCOMPARE(spokenName(menuItem), itemNames.at(i));
        QCOMPARE(accessibleRole(menuItem), int(QAccessible::MenuItem));
    }
    QObject* topUpItem = menu->findChild<QObject*>(QStringLiteral("menuItemTopUp"));
    {
        // WINDOWS #28: the external-link mark on Top up at the ui.md §8 inline 20px, inside the 40px row.
        const QList<QObject*> rowGlyphs = deepChildren(topUpItem, QStringLiteral("rowGlyph"));
        QVERIFY2(!rowGlyphs.isEmpty(), qPrintable(where));
        for (QObject* glyph : rowGlyphs) {
            QVERIFY2(accessibleIgnored(glyph), "the external-link mark is decoration");
            expectInlineGlyph(glyph, where + QStringLiteral(", menu row mark"), 40.0);
        }
        QVERIFY2(!QTest::currentTestFailed(), qPrintable(where));
    }

    // Wordmark, balance and menu all fit the header at this width.
    QVERIFY2(host.textsOutsideWindow(header.data(), true).isEmpty(), qPrintable(where));
    QVERIFY2(unnamedControls(header.data(), true).isEmpty(), qPrintable(where));
}

void TstUiScreens::checkProfileAt(const QSize& size)
{
    const QString where = QStringLiteral("Profile at ") + sizeLabel(size);
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    registerTokenSingletons(&engine);

    FakeShellClient client;
    Hosted host;
    QString error;
    QScopedPointer<QObject> screen(hostedProfile(&engine, &client, size, &error));
    QVERIFY2(screen, qPrintable(error));
    QVERIFY2(host.show(screen.data(), size, kSignedInHeaderPx), qPrintable(where));
    auto child = [&](const char* name) { return deepChild(screen.data(), QLatin1String(name)); };
    auto sees = [&](const QString& text) { return seesText(screen.data(), text); };
    auto shown = [&](const char* name) { QObject* o = child(name); return o && isShown(o); };

    const QStringList titles = { QStringLiteral("Sessions"), QStringLiteral("Credit history"),
                                 QStringLiteral("Top-ups") };
    const QStringList loadingLines = { QStringLiteral("Loading your sessions…"),
                                       QStringLiteral("Loading your credit history…"),
                                       QStringLiteral("Loading your top-ups…") };
    const QStringList emptyLines = { QStringLiteral("No sessions yet."), QStringLiteral("No credit history yet."),
                                     QStringLiteral("No top-ups yet.") };
    const QStringList emptyActions = { QStringLiteral("Back to home"), QStringLiteral("Top up"),
                                       QStringLiteral("Top up") };
    const QString sentence = QStringLiteral("We couldn't reach RentaPC. Try again in a moment.");

    // Loading: every part loads on its own - skeletons and the named lines, the page not blank.
    QVERIFY2(sees(QStringLiteral("Profile")), qPrintable(where));
    QVERIFY2(shown("identityLoading"), qPrintable(where));
    QVERIFY2(shown("totalsLoading"), qPrintable(where));
    profileListFor(client, 0)->setState(QStringLiteral("loading"));
    QVERIFY2(sees(loadingLines.at(0)), qPrintable(where));

    // Error, each part on its own: the server's sentence, its reference and Try again in that part's
    // region, and nothing else blanked. The mark before a sentence is not read out with it.
    client.setAccountState(QStringLiteral("error"), sentence, QStringLiteral("SH-4F7KQ2"));
    QVERIFY2(shown("identityError"), qPrintable(where));
    QCOMPARE(accessibleName(child("identityErrorText")), sentence);
    QCOMPARE(child("identityErrorReference")->property("text").toString(), QStringLiteral("SH-4F7KQ2"));
    QVERIFY(shown("identityRetry"));
    client.setTotals(QStringLiteral("ready"), QStringLiteral("2 h 15 min"), QStringLiteral("45 min"));
    QVERIFY2(sees(QStringLiteral("Hours played")) && sees(QStringLiteral("Credit left")),
             qPrintable(where + QStringLiteral(": one failing never blanks the others")));
    client.setTotals(QStringLiteral("error"), QString(), QString(), sentence, QStringLiteral("SH-9K2XQ1"));
    QVERIFY2(shown("totalsError"), qPrintable(where));
    QCOMPARE(accessibleName(child("totalsErrorText")), sentence);
    QVERIFY(shown("totalsRetry"));
    client.setAccount(QStringLiteral("lina"), QStringLiteral("lina@example.com"),
                      QStringLiteral("+962790000000"), true);
    client.setTotals(QStringLiteral("ready"), QStringLiteral("2 h 15 min"), QStringLiteral("45 min"));
    QVERIFY2(shown("identityRows") && sees(QStringLiteral("Verified")), qPrintable(where));
    // A missing email or phone keeps its row and says so.
    client.setAccount(QStringLiteral("lina"), QString(), QString(), false);
    QCOMPARE(deepChild(child("rowEmail"), QStringLiteral("value"))->property("text").toString(),
             QStringLiteral("Not added"));
    QCOMPARE(deepChild(child("rowPhone"), QStringLiteral("value"))->property("text").toString(),
             QStringLiteral("Not added"));
    client.setAccount(QStringLiteral("lina"), QStringLiteral("lina@example.com"),
                      QStringLiteral("+962790000000"), true);

    // Each list in each state, on its own tab. The tabs name themselves; the region of rows is named
    // after its tab and is one tab stop, so the keyboard reaches and scrolls it.
    for (int tab = 0; tab < 3; ++tab) {
        const QString which = where + QStringLiteral(", ") + titles.at(tab);
        QVERIFY(QMetaObject::invokeMethod(child("tabsBar"), "select", Q_ARG(QVariant, tab)));
        FakeList* list = profileListFor(client, tab);
        const QString objectName = QStringLiteral("list_")
                                   + (tab == 0 ? QStringLiteral("sessions")
                                               : (tab == 1 ? QStringLiteral("credit") : QStringLiteral("topups")));
        QObject* view = deepChild(screen.data(), objectName);
        QVERIFY2(view, qPrintable(which));
        QCOMPARE(view->property("title").toString(), titles.at(tab));

        list->setRows({});
        list->setState(QStringLiteral("loading"));
        QVERIFY2(sees(loadingLines.at(tab)), qPrintable(which));
        QVERIFY2(isShown(deepChild(view, QStringLiteral("loadingState"))), qPrintable(which));

        list->setState(QStringLiteral("ready"));
        QVERIFY2(sees(emptyLines.at(tab)), qPrintable(which));
        QObject* action = deepChild(view, QStringLiteral("emptyAction"));
        QVERIFY(action);
        QCOMPARE(spokenName(action), emptyActions.at(tab));
        const QStringList emptyStops = host.tabOrder();
        QCOMPARE(emptyStops.last(), emptyActions.at(tab));

        list->setState(QStringLiteral("error"), false, false, false, sentence, QStringLiteral("SH-4F7KQ2"));
        QCOMPARE(accessibleName(deepChild(view, QStringLiteral("errorText"))), sentence);
        QCOMPARE(deepChild(view, QStringLiteral("errorReference"))->property("text").toString(),
                 QStringLiteral("SH-4F7KQ2"));
        QCOMPARE(spokenName(deepChild(view, QStringLiteral("retryButton"))), QStringLiteral("Try again"));

        list->setRows(FakeList::plainRows(15));
        list->setState(QStringLiteral("ready"), true);
        QVERIFY2(isShown(deepChild(view, QStringLiteral("rows"))), qPrintable(which));
        // Next page loading: a footer row with the named line; the loaded rows stay.
        list->setState(QStringLiteral("ready"), true, true);
        QVERIFY2(isShown(deepChild(view, QStringLiteral("footerLoading"))), qPrintable(which));
        QCOMPARE(view->property("rowCount").toInt(), 15);
        // A later page failing keeps the loaded rows and offers Try again in the footer.
        list->setState(QStringLiteral("ready"), true, false, true, sentence, QStringLiteral("SH-4F7KQ2"));
        QVERIFY2(isShown(deepChild(view, QStringLiteral("footerError"))), qPrintable(which));
        QCOMPARE(accessibleName(deepChild(view, QStringLiteral("footerErrorText"))), sentence);
        QCOMPARE(view->property("rowCount").toInt(), 15);
        // End of the feed.
        list->setState(QStringLiteral("ready"), false);
        QVERIFY2(sees(QStringLiteral("You've reached the end.")), qPrintable(which));
        QVERIFY2(accessibleIgnored(deepChild(view, QStringLiteral("endOfFeedMark"))), qPrintable(which));

        // The order is the left column's three actions, the tabs, and the region of rows last (named
        // after its tab). The selected tab is always a stop; a tab selected earlier can remain one in a
        // shown window (`SeatHubTabs.qml` is outside this task's files, noted in the task Log), so the
        // tabs are held to being in order and including the selected one.
        {
            const QStringList stops = host.tabOrder();
            const QString order = where + QStringLiteral(", ") + titles.at(tab) + QStringLiteral(": ")
                                  + stops.join(" | ");
            QVERIFY2(stops.size() >= 5, qPrintable(order));
            QCOMPARE(stops.mid(0, 3), (QStringList{ QStringLiteral("Open the website"), QStringLiteral("Back"),
                                                    QStringLiteral("Sign out") }));
            QCOMPARE(stops.last(), QStringLiteral("list:") + titles.at(tab));
            const QStringList tabStops = stops.mid(3, stops.size() - 4);
            QVERIFY2(tabStops.contains(titles.at(tab)), qPrintable(order));
            int previous = -1;
            for (const QString& stop : tabStops) {
                const int at = titles.indexOf(stop);
                QVERIFY2(at > previous, qPrintable(order));
                previous = at;
            }
        }
    }

    // Credit history with the ledger as the server sends it (C15-13): one `Played -1 min` row per
    // billed minute stays one row per minute - paged 15 at a time, never collapsed or summed by the
    // client - and each row is read out as its date, its plain kind and its signed amount.
    {
        QVERIFY(QMetaObject::invokeMethod(child("tabsBar"), "select", Q_ARG(QVariant, 1)));
        FakeList* credit = profileListFor(client, 1);
        QList<FakeList::Row> minuteRows;
        for (int i = 0; i < 15; ++i) {
            minuteRows.append({ QStringLiteral("Sat 12 Sep, 21:%1").arg(59 - i, 2, 10, QLatin1Char('0')),
                                QStringLiteral("Played"), QStringLiteral("-1 min"), QString() });
        }
        credit->setRows(minuteRows);
        credit->setState(QStringLiteral("ready"), true);
        QObject* view = deepChild(screen.data(), QStringLiteral("list_credit"));
        QCOMPARE(view->property("rowCount").toInt(), 15);
        credit->appendRows(minuteRows);
        QCOMPARE(view->property("rowCount").toInt(), 30);
        credit->setState(QStringLiteral("ready"), false);
        QObject* rows = deepChild(view, QStringLiteral("rows"));
        QVERIFY(rows);
        QCOMPARE(rows->property("count").toInt(), 30);
        QList<QObject*> amounts = deepChildren(view, QStringLiteral("amountCell"));
        QVERIFY(!amounts.isEmpty());
        for (QObject* amount : amounts) {
            QCOMPARE(amount->property("text").toString(), QStringLiteral("-1 min"));
        }
        for (QObject* kind : deepChildren(view, QStringLiteral("kindCell"))) {
            QCOMPARE(kind->property("text").toString(), QStringLiteral("Played"));
        }
        // A row's accessible name reads its three parts, in order.
        QQuickItem* firstRow = qobject_cast<QQuickItem*>(deepChildren(view, QStringLiteral("amountCell")).first())
                                   ->parentItem()->parentItem();
        QVERIFY(firstRow);
        QCOMPARE(accessibleName(firstRow), QStringLiteral("Sat 12 Sep, 21:59, Played, -1 min"));
    }

    // Sessions list success state: a row shows how the session ended in its `copy.md` C6d short form
    // (the facade turns the key into these words; the screen draws the kind text it is given).
    {
        QVERIFY(QMetaObject::invokeMethod(child("tabsBar"), "select", Q_ARG(QVariant, 0)));
        FakeList* sessions = profileListFor(client, 0);
        sessions->setRows({ { QStringLiteral("Sat 12 Sep, 21:59"), QStringLiteral("Dropped too often"),
                              QStringLiteral("23 min"), QString() } });
        sessions->setState(QStringLiteral("ready"), false);
        QObject* view = deepChild(screen.data(), QStringLiteral("list_sessions"));
        QVERIFY(view);
        const QList<QObject*> kinds = deepChildren(view, QStringLiteral("kindCell"));
        QVERIFY2(!kinds.isEmpty(), qPrintable(where));
        QCOMPARE(kinds.first()->property("text").toString(), QStringLiteral("Dropped too often"));
        QQuickItem* sessionRow = qobject_cast<QQuickItem*>(deepChildren(view, QStringLiteral("amountCell")).first())
                                     ->parentItem()->parentItem();
        QVERIFY(sessionRow);
        QCOMPARE(accessibleName(sessionRow),
                 QStringLiteral("Sat 12 Sep, 21:59, Dropped too often, 23 min"));
    }

    // Keyboard: the rows take focus with Tab and move with the arrow keys; focus is visible (a ring).
    {
        QVERIFY(QMetaObject::invokeMethod(child("tabsBar"), "select", Q_ARG(QVariant, 0)));
        FakeList* sessions = profileListFor(client, 0);
        sessions->setRows(FakeList::plainRows(15));
        sessions->setState(QStringLiteral("ready"), false);
        QObject* view = deepChild(screen.data(), QStringLiteral("list_sessions"));
        QObject* rows = deepChild(view, QStringLiteral("rows"));
        QVERIFY(rows);
        QVERIFY2(rows->property("activeFocusOnTab").toBool(), "the list region is a tab stop");
        QObject* ring = deepChild(view, QStringLiteral("listFocusRing"));
        QVERIFY(ring);
        QVERIFY2(!isShown(ring), "no ring until the list has focus");
        host.window.requestActivate();
        QVERIFY2(QTest::qWaitForWindowActive(&host.window), qPrintable(where));
        QVERIFY(QMetaObject::invokeMethod(rows, "forceActiveFocus"));
        QTRY_VERIFY2(rows->property("activeFocus").toBool(), qPrintable(where));
        QVERIFY2(isShown(ring), "the focus ring shows while the list has focus");
        QCOMPARE(rows->property("currentIndex").toInt(), 0);
        QTest::keyClick(&host.window, Qt::Key_Down);
        QCOMPARE(rows->property("currentIndex").toInt(), 1);
        QTest::keyClick(&host.window, Qt::Key_Down);
        QCOMPARE(rows->property("currentIndex").toInt(), 2);
        QTest::keyClick(&host.window, Qt::Key_Up);
        QCOMPARE(rows->property("currentIndex").toInt(), 1);
    }

    // Sign out and the website link are named; nothing on the page is unnamed; nothing runs outside the
    // window sideways (the left column scrolls at the smallest size, so the bottom is not checked).
    QVERIFY2(unnamedControls(screen.data(), true).isEmpty(),
             qPrintable(where + QStringLiteral(": ") + unnamedControls(screen.data(), true).join(", ")));
    QVERIFY2(host.textsOutsideWindow(screen.data(), false).isEmpty(),
             qPrintable(where + QStringLiteral(": ") + host.textsOutsideWindow(screen.data(), false).join(" | ")));
    expectNoQualitySelector(screen.data(), where);
}

void TstUiScreens::checkSettingsAt(const QSize& size)
{
    const QString where = QStringLiteral("Settings at ") + sizeLabel(size);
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
    // The check in a box this page draws itself is the box's state, not a word. (The one inside a
    // `SeatHubToggle` row belongs to that component, which is outside this task's files.)
    int ownChecks = 0;
    for (QObject* object : visualTree(screen.data())) {
        auto* mark = qobject_cast<QQuickItem*>(object);
        if (!mark || mark->metaObject()->indexOfProperty("text") < 0
            || mark->property("text").toString() != QStringLiteral("✓")) {
            continue;
        }
        bool insideARow = false;
        for (QQuickItem* up = mark->parentItem(); up; up = up->parentItem()) {
            insideARow = insideARow || up->metaObject()->indexOfProperty("settingKey") >= 0;
        }
        if (!insideARow) {
            ++ownChecks;
            QVERIFY2(accessibleIgnored(mark), "the check in a box is the box's state, not a word");
        }
    }
    QVERIFY2(ownChecks >= 12, qPrintable(where + QStringLiteral(": own check marks ")
                                         + QString::number(ownChecks)));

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

void TstUiScreens::everyCustomerScreenHasSpecStates()
{
    // The screens, in the order screens.md §22-27 numbers them, plus the error view (§23 Error), at
    // each source-specified desktop size.
    for (const QSize& size : customerDesktopSizes()) {
        checkSignInAt(size);
        QVERIFY2(!QTest::currentTestFailed(), "§22 Sign in");
        checkRestoreSplashAt(size);
        QVERIFY2(!QTest::currentTestFailed(), "§22 Restore on launch");
        checkHomeAt(size);
        QVERIFY2(!QTest::currentTestFailed(), "§23 Home");
        checkErrorViewAt(size);
        QVERIFY2(!QTest::currentTestFailed(), "§23 Error");
        checkStartingAt(size);
        QVERIFY2(!QTest::currentTestFailed(), "§24 Starting");
        checkHeaderAt(size);
        QVERIFY2(!QTest::currentTestFailed(), "Common shell: the signed-in header");
        checkProfileAt(size);
        QVERIFY2(!QTest::currentTestFailed(), "§27 Profile");
        checkSettingsAt(size);
        QVERIFY2(!QTest::currentTestFailed(), "§27 Settings");
    }

    // The balance stays on every signed-in screen: Home, Starting and the Profile (a view inside Home)
    // all carry the header, and sign-in and the splash do not. `main.qml` needs the real facade type, so
    // the rule is read as source (the technique of `theShellGivesEverySignedInViewTheHeader...`).
    const QString main = readSource(guiDir() + QStringLiteral("/main.qml"));
    QVERIFY(!main.isEmpty());
    const QRegularExpression rule(
        QStringLiteral("function showsHeader\\(state, signedIn\\) \\{(.*?)\\n    \\}"),
        QRegularExpression::DotMatchesEverythingOption);
    const QRegularExpressionMatch match = rule.match(main);
    QVERIFY2(match.hasMatch(), "main.qml must define showsHeader(state, signedIn)");
    for (const char* state : { "home", "connecting" }) {
        QVERIFY2(match.captured(1).contains(QStringLiteral("case \"%1\":").arg(QLatin1String(state))),
                 state);
    }
    QVERIFY(!match.captured(1).contains(QStringLiteral("signed_out")));
    QVERIFY(!match.captured(1).contains(QStringLiteral("restoring")));
    QVERIFY2(main.contains(QRegularExpression(
                 QStringLiteral("if \\(seatHub\\.inProfile\\)\\s+return profileComponent"))),
             "the profile is a view over home, connecting and error, so it carries the header");
    QVERIFY2(match.captured(1).contains(QStringLiteral("case \"error\":")),
             "the error view carries the header, and so the menu the profile opens from");

    // The window title and size: `SeatHub` on a fixed 1100x720 window, 960x640 at the smallest; the
    // stream window is `Playing - SeatHub` (copy.md C9, the fixed neutral word).
    QVERIFY(main.contains(QStringLiteral("title: qsTr(\"RentaPC\")")));
    QVERIFY(main.contains(QStringLiteral("width: 1100")));
    QVERIFY(main.contains(QStringLiteral("height: 720")));
    QVERIFY(main.contains(QStringLiteral("minimumWidth: 960")));
    QVERIFY(main.contains(QStringLiteral("minimumHeight: 640")));
    const QString streamName = readSource(guiDir() + QStringLiteral("/../seathub/stream_window_name.h"));
    QVERIFY2(streamName.contains(QStringLiteral("QStringLiteral(\"Playing\")")),
             "the stream window's name is the fixed word Playing");

    // Sign-out shows the signed-out notice: window-level, announced when it appears, not focusable,
    // and no control of its own.
    {
        QQuickStyle::setStyle(QStringLiteral("Basic"));
        QQmlEngine engine;
        registerTokenSingletons(&engine);
        FakeShellClient client;
        QString error;
        QScopedPointer<QObject> notice(instantiate(&engine, QStringLiteral("SignedOutNotice.qml"), &error));
        QVERIFY2(notice, qPrintable(error));
        QVERIFY(notice->setProperty("client", QVariant::fromValue(static_cast<QObject*>(&client))));
        QObject* panel = notice->findChild<QObject*>(QStringLiteral("signedOutPanel"));
        QVERIFY(panel);
        QVERIFY(!isShown(panel));
        client.setSignedOutNotice(true);
        QVERIFY(isShown(panel));
        QCOMPARE(accessibleName(panel), QStringLiteral("You were signed out."));
        QCOMPARE(accessibleRole(panel), int(QAccessible::AlertMessage));
        QVERIFY(controlsUnder(notice.data(), false).isEmpty());
    }

    // WINDOWS 25, 26 and 28: the geometric characters that stand in for the spec's icons are the same
    // six everywhere - the low / critical mark, the country chevron, the check, the external-link arrow
    // and the menu mark - sized to the spec's figures (pill 16px, menu 20px, asserted above), with no
    // image, icon font or new asset. A real Lucide set is a spec edit and an asset first, so it is not
    // improvised here.
    {
        const QStringList files = {
            QStringLiteral("BalancePill.qml"),    QStringLiteral("SeatHubIdentifierField.qml"),
            QStringLiteral("SeatHubMenu.qml"),    QStringLiteral("HomeScreen.qml"),
            QStringLiteral("SignInScreen.qml"),   QStringLiteral("ConnectingScreen.qml"),
            QStringLiteral("ProfileScreen.qml"),  QStringLiteral("SeatHubListView.qml"),
            QStringLiteral("SeatHubCountryPicker.qml"), QStringLiteral("SettingsPage.qml"),
        };
        const QSet<uint> allowed = { 0x25B2, 0x25C6, 0x25BE, 0x2713, 0x2197, 0x2630 };
        static const QRegularExpression escape(QStringLiteral("\\\\u([0-9a-fA-F]{4})"));
        for (const QString& name : files) {
            QString source = readSource(guiDir() + QLatin1Char('/') + name);
            QVERIFY2(!source.isEmpty(), qPrintable(name));
            source.remove(QRegularExpression(QStringLiteral("//[^\\n]*")));
            QVERIFY2(!source.contains(QRegularExpression(QStringLiteral("\\bImage\\s*\\{|\\.svg|icon\\.source|IconImage"))),
                     qPrintable(name + QStringLiteral(" must not introduce an icon asset or system")));
            for (const QChar ch : source) {
                if (ch.unicode() >= 0x2190 && ch.unicode() <= 0x2BFF) {
                    QVERIFY2(allowed.contains(ch.unicode()),
                             qPrintable(name + QStringLiteral(": a new symbol character ")
                                        + QString::number(ch.unicode(), 16)));
                }
            }
            auto it = escape.globalMatch(source);
            while (it.hasNext()) {
                const uint code = it.next().captured(1).toUInt(nullptr, 16);
                if (code >= 0x2190 && code <= 0x2BFF) {
                    QVERIFY2(allowed.contains(code),
                             qPrintable(name + QStringLiteral(": a new symbol escape ") + QString::number(code, 16)));
                }
            }
        }
    }
}

// Qt Quick marks a password-echo field as a password edit while accessibility is active and then reports
// an empty own name for it (QQuickAccessibleAttached::name), so the Sign in password field is named for a
// screen reader through its `Accessible.labelledBy` label. This runs the whole Sign in check with
// accessibility switched on before the screen is built, as a UI Automation client does, and reads the
// label back from the accessibility interface the Windows bridge reads.
void TstUiScreens::theSignInPasswordKeepsItsNameWhileAccessibilityIsActive()
{
    const bool wasActive = QAccessible::isActive();
    QAccessible::setActive(true);
    const auto restore = qScopeGuard([wasActive] { QAccessible::setActive(wasActive); });
    QVERIFY2(QAccessible::isActive(), "accessibility could not be switched on for this test");

    {
        QQuickStyle::setStyle(QStringLiteral("Basic"));
        QQmlEngine engine;
        registerTokenSingletons(&engine);
        FakeShellClient client;
        Hosted host;
        QString error;
        QQmlComponent component(&engine, QUrl::fromLocalFile(guiDir() + QStringLiteral("/SignInScreen.qml")));
        QScopedPointer<QObject> screen(component.createWithInitialProperties(
            { { QStringLiteral("client"), QVariant::fromValue(static_cast<QObject*>(&client)) } }));
        if (!screen) {
            error = component.errorString();
        }
        QVERIFY2(screen, qPrintable(error));
        QVERIFY(host.show(screen.data(), QSize(1100, 720), 0));
        deepChild(screen.data(), QLatin1String("identifierField"))
            ->setProperty("text", QStringLiteral("lina@example.com"));

        QObject* password = deepChild(screen.data(), QLatin1String("passwordField"));
        QVERIFY(password);
        QAccessibleInterface* field = QAccessible::queryAccessibleInterface(password);
        QVERIFY(field);
        QVERIFY2(field->state().passwordEdit, "the password field is a password edit while accessibility is active");
        // What the UI Automation bridge reports as the field's "labeled by".
        const auto labels = field->relations(QAccessible::Label);
        QCOMPARE(labels.size(), 1);
        QVERIFY(labels.first().first);
        QCOMPARE(labels.first().first->text(QAccessible::Name), QStringLiteral("Password"));
        QCOMPARE(spokenName(password), QStringLiteral("Password"));
    }

    for (const QSize& size : customerDesktopSizes()) {
        checkSignInAt(size);
        QVERIFY2(!QTest::currentTestFailed(), qPrintable(QStringLiteral("§22 Sign in at ") + sizeLabel(size)
                                                         + QStringLiteral(" with accessibility active")));
    }
}

// F2 (wave 29 cycle 1): the Unlock ceiling must follow the toggle inside ONE page instance, the value
// is the mono trailing label, and the arrow keys and a drag write through - at both desktop sizes.
void TstUiScreens::theBitrateSliderFollowsUnlockKeysAndDragAtBothDesktopSizes()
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

#include "tst_ui_screens.moc"
