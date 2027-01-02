#include "customer_lists.h"

#include <QMetaObject>
#include <QPointer>
#include <QThread>

#include "duration_text.h"
#include "jordan_time.h"

namespace {

// The short words of 10-UI-SPEC.md S10 (`copy.md` § Session end reasons, C6d). Verbatim; the key is
// the server's and is never drawn. Every key has its own form.
struct EndReasonForm
{
    const char* key;
    const char* text;
};

const EndReasonForm kEndReasonForms[] = {
    { "CUSTOMER_ENDED", "Completed" },
    { "REPLACED_BY_PLAY", "Ended by your new Play" },
    { "SEAT_HELD", "Seat held" },
    { "CONNECT_FAILED", "Didn't start" },
    { "BALANCE_EXHAUSTED", "Balance ran out" },
    { "HOST_LOST", "Lost contact with the PC" },
    { "CLIENT_SILENT", "Lost contact with your device" },
    { "CONNECT_TIMEOUT", "Not started in time, not charged" },
    { "READINESS_TIMEOUT", "PC wasn't ready, not charged" },
    { "MODE_BOOT_TIMEOUT", "PC didn't come back, not charged" },
    { "GRACE_EXPIRED", "Couldn't reconnect" },
    { "RECONNECT_LIMIT", "Dropped too often" },
    { "CLIENT_ABSENT", "Lost contact before start, not charged" },
    { "OWNER_RESERVATION", "Owner reserved the PC" },
    { "TEARDOWN_TIMEOUT", "Closed after a problem" },
    { "OPERATOR_FORCED", "Ended by support" },
};

// `copy.md` § Menu and profile, the plain kind of each ledger entry (C6e). Verbatim.
const EndReasonForm kLedgerKinds[] = {
    { "topup_credit", "Top-up" },
    { "first_bonus", "First top-up bonus" },
    { "session_debit", "Session usage" },
    { "refund", "Refund" },
    { "adjustment", "Adjustment by support" },
    { "shortfall", "Unpaid minutes" },
    // C-SAMEPLAY / L11: the extra minutes a held rental returns when it ends, in one ledger entry.
    { "held_return", "Minutes returned" },
    // A charged hold's whole debit is its own row, never a streamed play or an adjustment.
    { "hold_debit", "Held the PC" },
    // ADR-0211 item 4b (copy.md, Menu and profile): the Cancel minimum is its own row, never play time.
    { "cancel_minimum_debit", "Cancel minimum" },
    { "rate_adjustment", "Off-peak discount" },
};

// The stored packs and the names a customer reads (10-UI-SPEC.md S10).
const EndReasonForm kPackNames[] = {
    { "starter", "Starter" },
    { "standard", "Regular" },
    { "extended", "Hardcore" },
};

const QString kDot = QStringLiteral(" \u00B7 ");

// `Starter \u00B7 10 hours`: the pack, and the hours the credit added once there is one.
QString topupTitle(const QString& package, qint64 creditedMinutes)
{
    QString name = QStringLiteral("Top-up");
    for (const EndReasonForm& form : kPackNames) {
        if (package == QLatin1String(form.key)) {
            name = QString::fromLatin1(form.text);
        }
    }
    if (creditedMinutes < 0) {
        return name;
    }
    if (creditedMinutes % 60 != 0) {
        return name + kDot + shortDurationText(creditedMinutes);
    }
    const qint64 hours = creditedMinutes / 60;
    return name + kDot
           + (hours == 1 ? QStringLiteral("1 hour") : QStringLiteral("%1 hours").arg(hours));
}

// Runs `fn` on `owner`'s thread: at once when this already is it, queued otherwise. The control
// plane client answers on its own thread once a stream has begun.
template <typename Fn>
void onOwnerThread(QObject* owner, Fn fn)
{
    if (QThread::currentThread() == owner->thread()) {
        fn();
        return;
    }
    QMetaObject::invokeMethod(owner, std::move(fn), Qt::QueuedConnection);
}

} // namespace

QString endReasonShortText(const QString& endReason)
{
    for (const EndReasonForm& form : kEndReasonForms) {
        if (endReason == QLatin1String(form.key)) {
            return QString::fromLatin1(form.text);
        }
    }
    // The deck's own catch-all: any other reason, and no reason at all.
    return QStringLiteral("Ended");
}

QString ledgerKindText(const QString& kind)
{
    for (const EndReasonForm& form : kLedgerKinds) {
        if (kind == QLatin1String(form.key)) {
            return QString::fromLatin1(form.text);
        }
    }
    // A kind this app does not know yet still needs a name.
    return QStringLiteral("Minutes");
}

// ---------------------------------------------------------------- the shared paging behaviour

CustomerListModel::CustomerListModel(ControlPlaneClient* plane, QObject* parent)
    : QAbstractListModel(parent),
      m_plane(plane)
{
}

QString CustomerListModel::status() const
{
    if (!m_asked) {
        return QStringLiteral("idle");
    }
    if (m_loadingFirst) {
        return QStringLiteral("loading");
    }
    if (m_firstFailed) {
        return QStringLiteral("error");
    }
    return QStringLiteral("ready");
}

int CustomerListModel::rowCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : m_rows.size();
}

QVariant CustomerListModel::data(const QModelIndex& index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_rows.size()) {
        return QVariant();
    }
    const Row& row = m_rows.at(index.row());
    switch (role) {
    case TitleRole:
        return row.title;
    case StatusRole:
        return row.status;
    case ToneRole:
        return row.tone;
    case AmountRole:
        return row.amount;
    case AmountToneRole:
        return row.amountTone;
    case DateRole:
        return row.date;
    default:
        return QVariant();
    }
}

QHash<int, QByteArray> CustomerListModel::roleNames() const
{
    return {
        { TitleRole, "titleText" },
        { StatusRole, "statusText" },
        { ToneRole, "tone" },
        { AmountRole, "amountText" },
        { AmountToneRole, "amountTone" },
        { DateRole, "dateText" },
    };
}

void CustomerListModel::loadFirstPage()
{
    if (m_asked) {
        return;
    }
    begin(true, QString());
}

void CustomerListModel::loadNextPage()
{
    // Nothing to ask for: not loaded yet, still loading, a request already out, or the last page.
    // Each of these is a plain no-op, so a view that asks every time it reaches the end can never
    // double-fetch a page.
    if (!m_asked || m_loadingFirst || m_firstFailed || m_loadingMore || m_nextCursor.isEmpty()) {
        return;
    }
    begin(false, m_nextCursor);
}

void CustomerListModel::reload()
{
    reset();
    begin(true, QString());
}

void CustomerListModel::reset()
{
    ++m_generation;

    const bool hadRows = !m_rows.isEmpty();
    if (hadRows) {
        beginResetModel();
        m_rows.clear();
        endResetModel();
    }
    m_nextCursor.clear();
    m_errorText.clear();
    m_errorReference.clear();
    m_asked = false;
    m_firstFailed = false;
    m_loadingFirst = false;
    m_loadingMore = false;
    m_moreFailed = false;

    emit stateChanged();
    if (hadRows) {
        emit countChanged();
    }
}

void CustomerListModel::begin(bool firstPage, const QString& cursor)
{
    if (firstPage) {
        m_asked = true;
        m_loadingFirst = true;
        m_firstFailed = false;
    }
    else {
        m_loadingMore = true;
        m_moreFailed = false;
    }
    m_errorText.clear();
    m_errorReference.clear();
    emit stateChanged();

    const quint64 generation = m_generation;
    QPointer<CustomerListModel> self(this);
    fetch(cursor, [self, generation, firstPage](const ControlPlaneResult& result) {
        if (!self) {
            return;
        }
        onOwnerThread(self.data(), [self, generation, firstPage, result]() {
            if (self) {
                self->apply(generation, firstPage, result);
            }
        });
    });
}

void CustomerListModel::apply(quint64 generation, bool firstPage, const ControlPlaneResult& result)
{
    // Asked for before the list was reset: it belongs to a list that no longer exists.
    if (generation != m_generation) {
        return;
    }

    QString failure;
    QString reference;

    if (result.ok) {
        QVector<Row> rows;
        QString next;
        if (parsePage(result.body, &rows, &next)) {
            if (!rows.isEmpty()) {
                const int first = m_rows.size();
                beginInsertRows(QModelIndex(), first, first + static_cast<int>(rows.size()) - 1);
                for (const Row& row : rows) {
                    m_rows.append(row);
                }
                endInsertRows();
                emit countChanged();
            }
            m_nextCursor = next;
            m_loadingFirst = false;
            m_loadingMore = false;
            m_firstFailed = false;
            m_moreFailed = false;
            m_errorText.clear();
            m_errorReference.clear();
            emit stateChanged();
            return;
        }
        // A 2xx that is not a page: the deck's generic sentence, and no reference (the client never
        // makes one up).
        const SeatHubFailure generic = SeatHubFailure::generic();
        failure = generic.error;
    }
    else {
        const SeatHubFailure fail = result.toFailure();
        failure = fail.error;
        reference = fail.reference;
    }

    if (firstPage) {
        m_loadingFirst = false;
        m_firstFailed = true;
    }
    else {
        m_loadingMore = false;
        m_moreFailed = true;
    }
    m_errorText = failure;
    m_errorReference = reference;
    emit stateChanged();

    if (!result.ok && result.statusCode == 401) {
        emit credentialRefused();
    }
}

// ---------------------------------------------------------------- the three lists

SessionListModel::SessionListModel(ControlPlaneClient* plane, QObject* parent)
    : CustomerListModel(plane, parent)
{
}

void SessionListModel::fetch(const QString& cursor, ControlPlaneClient::Callback callback)
{
    plane()->fetchSessionList(cursor, kPageSize, callback);
}

bool SessionListModel::parsePage(const QJsonObject& body, QVector<Row>* rows,
                                 QString* nextCursor) const
{
    CustomerSessionPage page;
    if (!CustomerSessionPage::parse(body, &page)) {
        return false;
    }
    for (const CustomerSessionRow& row : page.rows) {
        // The length is the server's own billed-minutes count for the session.
        const bool completed = row.endReason == QLatin1String("CUSTOMER_ENDED");
        rows->append({ QStringLiteral("Cloud PC session"), endReasonShortText(row.endReason),
                       completed ? QStringLiteral("good") : QStringLiteral("faint"),
                       shortDurationText(row.minutesBilled), QString(),
                       jordanDayText(row.requestedAt, true) });
    }
    *nextCursor = page.nextCursor;
    return true;
}

CreditHistoryModel::CreditHistoryModel(ControlPlaneClient* plane, QObject* parent)
    : CustomerListModel(plane, parent)
{
}

void CreditHistoryModel::fetch(const QString& cursor, ControlPlaneClient::Callback callback)
{
    plane()->fetchWalletHistory(cursor, kPageSize, callback);
}

bool CreditHistoryModel::parsePage(const QJsonObject& body, QVector<Row>* rows,
                                   QString* nextCursor) const
{
    LedgerPage page;
    if (!LedgerPage::parse(body, &page)) {
        return false;
    }
    for (const LedgerRow& row : page.rows) {
        // The amount is the server's own signed number; its sign is the whole meaning of the row.
        rows->append({ ledgerKindText(row.kind), QString(), QString(),
                       signedShortDurationText(row.amountMinutes),
                       row.amountMinutes > 0 ? QStringLiteral("good") : QString(),
                       jordanDayText(row.createdAt, false) });
    }
    *nextCursor = page.nextCursor;
    return true;
}

TopupListModel::TopupListModel(ControlPlaneClient* plane, QObject* parent)
    : CustomerListModel(plane, parent)
{
}

void TopupListModel::fetch(const QString& cursor, ControlPlaneClient::Callback callback)
{
    plane()->fetchTopupNotices(cursor, kPageSize, callback);
}

bool TopupListModel::parsePage(const QJsonObject& body, QVector<Row>* rows,
                               QString* nextCursor) const
{
    TopupNoticePage page;
    if (!TopupNoticePage::parse(body, &page)) {
        return false;
    }
    for (const TopupNoticeRow& row : page.rows) {
        // Closed by an operator's credit, which stamps `credited_at`; the minutes are the ones that
        // credit added, exactly as the operator granted them, and are blank while the notice is open.
        // Every entry is a CliQ transfer.
        const bool credited = !row.creditedAt.isEmpty();
        const qint64 minutes = credited ? row.creditedMinutes : -1;
        const QString day = jordanDayText(row.sentAt, false);
        rows->append({ topupTitle(row.package, minutes),
                       credited ? QStringLiteral("Hours added") : QStringLiteral("Waiting"),
                       credited ? QStringLiteral("good") : QStringLiteral("faint"),
                       minutes >= 0 ? signedShortDurationText(minutes) : QStringLiteral("-"),
                       minutes >= 0 ? QStringLiteral("good") : QString(),
                       day.isEmpty() ? day : day + kDot + QStringLiteral("CliQ") });
    }
    *nextCursor = page.nextCursor;
    return true;
}
