#include "end_outbox.h"

#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLoggingCategory>
#include <QSaveFile>
#include <QStandardPaths>

Q_LOGGING_CATEGORY(seathubEndOutbox, "seathub.end_outbox")

namespace {

QString sanitiseForFile(const QString& sessionId)
{
    // The session id is opaque to this class: the real id travels inside the JSON, so the file
    // name only has to be unique and filesystem-safe. A uuid passes through unchanged; a test id
    // like `s-live` passes too; anything exotic is flattened.
    QString safe;
    safe.reserve(sessionId.size());
    for (const QChar c : sessionId) {
        safe.append(c.isLetterOrNumber() || c == QLatin1Char('-') || c == QLatin1Char('_')
                        || c == QLatin1Char('.')
                    ? c
                    : QLatin1Char('_'));
    }
    return safe;
}

QJsonObject reportToJson(const EndReport& report)
{
    QJsonObject object;
    if (!report.stage.isEmpty()) {
        object.insert(QStringLiteral("stage"), report.stage);
    }
    if (!report.engineStage.isEmpty()) {
        object.insert(QStringLiteral("engine_stage"), report.engineStage);
    }
    if (report.hasEngineError) {
        object.insert(QStringLiteral("has_engine_error"), true);
        object.insert(QStringLiteral("engine_error"), report.engineError);
    }
    if (!report.failingPorts.isEmpty()) {
        object.insert(QStringLiteral("failing_ports"), report.failingPorts);
    }
    if (!report.errorCode.isEmpty()) {
        object.insert(QStringLiteral("error_code"), report.errorCode);
    }
    if (!report.attemptStep.isEmpty()) {
        object.insert(QStringLiteral("attempt_step"), report.attemptStep);
    }
    // ADR-0104: a retried End (same run, or after a restart) posts the same `port_test` as its
    // first POST. Absent when none was recorded, so an entry from before this key reads back as none.
    if (!report.portTest.isEmpty()) {
        object.insert(QStringLiteral("port_test"), report.portTest);
    }
    object.insert(QStringLiteral("customer_quit"), report.customerQuit);
    // CUST-22: the dialog's answer, stored as a real boolean only when the customer gave one. An
    // entry written before this key existed has none, and reads back as "no answer" - never Hold.
    if (report.hasHold) {
        object.insert(QStringLiteral("hold"), report.hold);
    }
    // ADR-0203 (08-04): the chosen length so a retried End (same run, or after a restart) posts the
    // same `hold_minutes`. Absent when none was read, so an entry from before this key replays as
    // the plain 5-minute charged hold.
    if (report.hasHold && report.hold && report.holdMinutes >= 0) {
        object.insert(QStringLiteral("hold_minutes"),
                      report.holdMinutes > 0 ? QJsonValue(report.holdMinutes)
                                             : QJsonValue(QStringLiteral("no_limit")));
    }
    // 08-09 (H11, ADR-0203 AM-3): the disclosure, stored only on a true Hold that carried it, so a
    // replay after a restart sends the same chargeable intent. An entry written before this key has
    // none, and a generic answer never gains it.
    if (report.hasHold && report.hold && report.holdMinimumDisclosed) {
        object.insert(QStringLiteral("hold_minimum_disclosed"), true);
    }
    // 08-17 (contract 3.65.0, B7): the boot Cancel disclosure, stored only on a true Hold that
    // carried it, so a replay after a restart sends the same release intent. A legacy record has
    // no key and never gains one.
    if (report.hasHold && report.hold && report.bootCancelMinimumDisclosed) {
        object.insert(QStringLiteral("boot_cancel_minimum_disclosed"), true);
    }
    return object;
}

EndReport reportFromJson(const QJsonObject& object)
{
    EndReport report;
    report.stage = object.value(QStringLiteral("stage")).toString();
    report.engineStage = object.value(QStringLiteral("engine_stage")).toString();
    report.hasEngineError = object.value(QStringLiteral("has_engine_error")).toBool(false);
    report.engineError = object.value(QStringLiteral("engine_error")).toInt(0);
    report.failingPorts = object.value(QStringLiteral("failing_ports")).toString();
    report.errorCode = object.value(QStringLiteral("error_code")).toString();
    report.attemptStep = object.value(QStringLiteral("attempt_step")).toString();
    report.portTest = object.value(QStringLiteral("port_test")).toObject();
    report.customerQuit = object.value(QStringLiteral("customer_quit")).toBool(false);
    // CUST-22: an entry written before the answer existed has no `hold` key at all, which must stay
    // distinct from an explicit `false` - so the key's presence, and its type, decide `hasHold`.
    const QJsonValue hold = object.value(QStringLiteral("hold"));
    if (hold.isBool()) {
        report.hasHold = true;
        report.hold = hold.toBool();
    }
    // ADR-0203: `no_limit` reads back as 0, a whole number as itself, and an absent or unusable key
    // as -1 (no length), which posts only `hold: true`.
    const QJsonValue holdMinutes = object.value(QStringLiteral("hold_minutes"));
    if (holdMinutes.isDouble()) {
        report.holdMinutes = holdMinutes.toInt(-1);
    } else if (holdMinutes.isString() && holdMinutes.toString() == QLatin1String("no_limit")) {
        report.holdMinutes = 0;
    }
    // 08-09 (H11): only a JSON boolean `true` on a true Hold promotes a legacy entry into a disclosed
    // one. A string, a number, a missing key or any entry that is not a Hold reads back as not
    // disclosed, so an upgrade can never turn an old intent into a chargeable one.
    const QJsonValue disclosed = object.value(QStringLiteral("hold_minimum_disclosed"));
    report.holdMinimumDisclosed =
        report.hold && disclosed.isBool() && disclosed.toBool(false);
    // 08-17 (contract 3.65.0, B7): the same rule for the boot Cancel disclosure - only a JSON
    // boolean `true` beside a true Hold reads back as marked.
    const QJsonValue bootDisclosed = object.value(QStringLiteral("boot_cancel_minimum_disclosed"));
    report.bootCancelMinimumDisclosed =
        report.hold && bootDisclosed.isBool() && bootDisclosed.toBool(false);
    return report;
}

// 08-27 T1 (WR-02): sibling coalescing order for one session's files. A newer, stronger consent
// form wins: Active > WaitingRelease > Protected > Legacy.
int deliveryRank(EndDelivery delivery)
{
    switch (delivery) {
    case EndDelivery::Active:
        return 3;
    case EndDelivery::WaitingRelease:
        return 2;
    case EndDelivery::Protected:
        return 1;
    case EndDelivery::Legacy:
        return 0;
    }
    return 0;
}

} // namespace

EndOutbox::Outcome EndOutbox::classify(const ControlPlaneResult& result)
{
    if (result.wasAborted) {
        return Aborted;
    }
    if (result.statusCode >= 200 && result.statusCode < 300) {
        return Delivered;
    }
    if (result.statusCode == 404) {
        // The session is already gone. That is a confirmation, not a failure to retry.
        return Refused;
    }
    if (result.statusCode == 401 || result.statusCode == 403) {
        return AuthFailed;
    }
    return Retryable;
}

QString EndOutbox::answerToken(const ControlPlaneResult& result)
{
    const int status = result.statusCode;
    if (status >= 200 && status < 300) {
        return QStringLiteral("2xx");
    }
    if (status >= 500 && status < 600) {
        return QStringLiteral("5xx");
    }
    if (status == 400 || status == 401 || status == 403 || status == 404 || status == 422) {
        return QString::number(status);
    }
    return status <= 0 ? QStringLiteral("transport") : QStringLiteral("none");
}

void EndOutbox::setObserver(Observer observer)
{
    m_observer = std::move(observer);
}

void EndOutbox::noteEvent(const QString& event, const QString& sessionId, const QString& answer,
                          int count) const
{
    qCInfo(seathubEndOutbox).noquote()
        << QStringLiteral("end_outbox event=%1 answer=%2 session=%3 count=%4")
               .arg(event, answer, sessionId.isEmpty() ? QStringLiteral("-") : sessionId,
                    QString::number(count));
    if (m_observer) {
        m_observer(event, answer, count);
    }
}

EndOutbox::EndOutbox(QString directory)
    : m_directory(directory.isEmpty() ? defaultDirectory() : std::move(directory))
{
}

void EndOutbox::setDirectory(const QString& directory)
{
    QMutexLocker locker(&m_mutex);
    m_directory = directory.isEmpty() ? defaultDirectory() : directory;
}

QString EndOutbox::directory() const
{
    QMutexLocker locker(&m_mutex);
    return m_directory;
}

QString EndOutbox::defaultDirectory()
{
    return QDir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation))
        .filePath(QStringLiteral("end-outbox"));
}

QString EndOutbox::pathFor(const QString& sessionId) const
{
    return QDir(m_directory).filePath(sanitiseForFile(sessionId) + QStringLiteral(".json"));
}

QString EndOutbox::protectedPathFor(const QString& sessionId) const
{
    // Contract 3.60.2: a new guarded record is its own file, so an old client's root `*.json`
    // scan enumerates zero of them. New clients read both forms and prefer the guarded one.
    return QDir(m_directory).filePath(sanitiseForFile(sessionId) + QStringLiteral(".protected"));
}

QString EndOutbox::waitingReleasePathFor(const QString& sessionId) const
{
    // 08-27 T1 (WR-02): a recovered waiting seat's confirmed End hold is its own sibling, so the
    // old `*.json`/`*.protected` scan never mistakes it for another delivery mode.
    return QDir(m_directory).filePath(sanitiseForFile(sessionId)
                                       + QStringLiteral(".waiting-release"));
}

QString EndOutbox::cancelDirectory(const QString& accountId) const
{
    // ADR-0187 AD-1: the subdirectory is the compatibility boundary. 0.1.43's drain lists the
    // root for `*.json` non-recursively, so it can never read - or mistake - a strict Cancel.
    return QDir(m_directory)
        .filePath(QStringLiteral("cancel/") + sanitiseForFile(accountId));
}

QString EndOutbox::cancelPathFor(const QString& sessionId, const QString& accountId) const
{
    return QDir(cancelDirectory(accountId))
        .filePath(sanitiseForFile(sessionId) + QStringLiteral(".json"));
}

bool EndOutbox::putCancel(const QString& sessionId, const QString& accountId,
                          bool bootCancelMinimumDisclosed)
{
    if (sessionId.isEmpty() || accountId.isEmpty()) {
        return false;
    }

    bool written = false;
    {
        QMutexLocker locker(&m_mutex);
        QDir().mkpath(cancelDirectory(accountId));

        QJsonObject object;
        object.insert(QStringLiteral("account_id"), accountId);
        object.insert(QStringLiteral("session_id"), sessionId);
        // Contract 3.65.0 (08-17, B7): an unmarked Cancel keeps the exact old two-key shape; the
        // marker is written only on a matched boot confirmation.
        if (bootCancelMinimumDisclosed) {
            object.insert(QStringLiteral("boot_cancel_minimum_disclosed"), true);
        }

        QSaveFile file(cancelPathFor(sessionId, accountId));
        if (file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            file.write(QJsonDocument(object).toJson(QJsonDocument::Compact));
            written = file.commit();
        }
    }
    noteEvent(written ? QStringLiteral("put") : QStringLiteral("dropped"), sessionId,
              QStringLiteral("none"), 1);
    return written;
}

void EndOutbox::removeCancel(const QString& sessionId, const QString& accountId)
{
    if (sessionId.isEmpty() || accountId.isEmpty()) {
        return;
    }
    QMutexLocker locker(&m_mutex);
    QFile::remove(cancelPathFor(sessionId, accountId));
}

bool EndOutbox::hasQueuedCancel(const QString& sessionId, const QString& accountId) const
{
    if (sessionId.isEmpty() || accountId.isEmpty()) {
        return false;
    }
    QMutexLocker locker(&m_mutex);
    return QFile::exists(cancelPathFor(sessionId, accountId));
}

QList<EndOutbox::CancelEntry> EndOutbox::cancelEntriesForAccount(const QString& accountId) const
{
    QList<CancelEntry> entries;
    if (accountId.isEmpty()) {
        return entries;
    }

    int unreadable = 0;
    QMutexLocker locker(&m_mutex);
    QDir dir(cancelDirectory(accountId));
    const QStringList names =
        dir.entryList({QStringLiteral("*.json")}, QDir::Files, QDir::Name);
    for (const QString& name : names) {
        QFile file(dir.filePath(name));
        if (!file.open(QIODevice::ReadOnly)) {
            ++unreadable;
            continue;
        }
        const QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
        if (!doc.isObject()) {
            ++unreadable;
            continue;
        }
        const QJsonObject object = doc.object();
        if (object.value(QStringLiteral("account_id")).toString() != accountId) {
            continue;
        }
        const QString sessionId = object.value(QStringLiteral("session_id")).toString();
        if (sessionId.isEmpty()) {
            continue;
        }
        CancelEntry entry;
        entry.sessionId = sessionId;
        // Contract 3.65.0 (08-17, B7): only the JSON literal `true` is consent; a missing key or
        // any string, number, null or false keeps the replay unmarked.
        const QJsonValue boot = object.value(QStringLiteral("boot_cancel_minimum_disclosed"));
        entry.bootCancelMinimumDisclosed = boot.isBool() && boot.toBool(false);
        entries.append(entry);
    }
    locker.unlock();
    if (unreadable > 0) {
        noteEvent(QStringLiteral("unreadable"), QString(), QStringLiteral("none"), unreadable);
    }
    return entries;
}

bool EndOutbox::hasAnyRecord() const
{
    QMutexLocker locker(&m_mutex);
    const QDir root(m_directory);
    if (!root.entryList({QStringLiteral("*.json"), QStringLiteral("*.protected"),
                         QStringLiteral("*.waiting-release")},
                        QDir::Files).isEmpty()) {
        return true;
    }
    const QDir cancels(root.filePath(QStringLiteral("cancel")));
    const QStringList accounts = cancels.entryList(QDir::Dirs | QDir::NoDotAndDotDot);
    for (const QString& account : accounts) {
        if (!QDir(cancels.filePath(account))
                 .entryList({QStringLiteral("*.json")}, QDir::Files).isEmpty()) {
            return true;
        }
    }
    return false;
}

bool EndOutbox::put(const QString& sessionId, const QString& accountId, bool failed,
                    const EndReport& report, EndDelivery delivery, Entry* written)
{
    if (sessionId.isEmpty() || accountId.isEmpty()) {
        return false;
    }

    bool ok = false;
    Entry captured;
    {
        QMutexLocker locker(&m_mutex);
        QDir().mkpath(m_directory);

        QJsonObject object;
        object.insert(QStringLiteral("account_id"), accountId);
        object.insert(QStringLiteral("session_id"), sessionId);
        object.insert(QStringLiteral("failed"), failed);
        object.insert(QStringLiteral("report"), reportToJson(report));
        // Contract 3.60.2: the delivery mode is immutable and travels with the intent. Only the
        // guarded forms add keys; a Legacy record keeps the exact old shape an older client reads.
        if (delivery != EndDelivery::Legacy) {
            object.insert(QStringLiteral("delivery"),
                          delivery == EndDelivery::Active
                              ? QStringLiteral("active")
                              : delivery == EndDelivery::WaitingRelease
                                    ? QStringLiteral("waiting_release")
                                    : QStringLiteral("protected"));
        }
        if (delivery == EndDelivery::Active) {
            object.insert(QStringLiteral("active_end_confirmed"), true);
        }

        // QSaveFile: a crash mid-write leaves the previous copy (or nothing) rather than a
        // truncated record, so a restart never reads a half-written End.
        const QByteArray bytes = QJsonDocument(object).toJson(QJsonDocument::Compact);
        const QString path = delivery == EndDelivery::Legacy
                                 ? pathFor(sessionId)
                                 : delivery == EndDelivery::WaitingRelease
                                       ? waitingReleasePathFor(sessionId)
                                       : protectedPathFor(sessionId);
        QSaveFile file(path);
        if (file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            file.write(bytes);
            ok = file.commit();
        }
        if (ok && written) {
            // Capture the exact record just written (its bytes and path), plus the sibling records
            // the reader would merge with it, so an acceptance retires exactly this intent and
            // never rescans by mode.
            captured.sessionId = sessionId;
            captured.failed = failed;
            captured.report = report;
            captured.delivery = delivery;
            captured.path = path;
            captured.fingerprint = bytes;
            if (delivery != EndDelivery::Legacy) {
                QStringList siblingPaths = { pathFor(sessionId) };
                if (delivery == EndDelivery::WaitingRelease) {
                    siblingPaths.append(protectedPathFor(sessionId));
                }
                for (const QString& siblingPath : siblingPaths) {
                    QFile sibling(siblingPath);
                    if (sibling.open(QIODevice::ReadOnly)) {
                        captured.supersededPaths.append(siblingPath);
                        captured.supersededFingerprints.append(sibling.readAll());
                        sibling.close();
                    }
                }
            }
        }
    }
    noteEvent(ok ? QStringLiteral("put") : QStringLiteral("dropped"), sessionId,
              QStringLiteral("none"), 1);
    if (ok && written) {
        *written = captured;
    }
    return ok;
}

void EndOutbox::removeEntry(const Entry& entry)
{
    (void)removeIfMatches(entry);
}

bool EndOutbox::removeIfMatches(const Entry& entry)
{
    if (entry.sessionId.isEmpty() && entry.path.isEmpty()) {
        return false;
    }
    QMutexLocker locker(&m_mutex);
    // A stale answer must not touch either file if its winner was replaced or cannot be read.
    bool winnerPresent = false;
    if (!entry.path.isEmpty()) {
        QFile file(entry.path);
        if (file.open(QIODevice::ReadOnly)) {
            winnerPresent = true;
            if (file.readAll() != entry.fingerprint || file.error() != QFileDevice::NoError) {
                return false;
            }
        } else if (QFile::exists(entry.path)) {
            return false;
        }
    }

    // WR-01: retire matched superseded siblings BEFORE the winner. A crash between the two removals
    // must never leave only the obsolete sibling on disk. A present sibling whose removal fails (or
    // cannot be verified) is reported by returning false, and the winner is retained.
    bool siblingFailure = false;
    for (int i = 0; i < entry.supersededPaths.size(); ++i) {
        const QString path = entry.supersededPaths.at(i);
        if (path.isEmpty() || path == entry.path || i >= entry.supersededFingerprints.size()) {
            continue;
        }
        QFile sibling(path);
        if (!sibling.open(QIODevice::ReadOnly)) {
            // Absent is already retired; a present but unreadable sibling is a failed cleanup.
            if (QFile::exists(path)) {
                siblingFailure = true;
            }
            continue;
        }
        const QByteArray current = sibling.readAll();
        sibling.close();
        if (current != entry.supersededFingerprints.at(i)) {
            // Replaced: never delete a newer sibling.
            continue;
        }
        if (!QFile::remove(path) && QFile::exists(path)) {
            siblingFailure = true;
        }
    }
    if (siblingFailure) {
        return false;
    }
    if (winnerPresent && !QFile::remove(entry.path) && QFile::exists(entry.path)) {
        return false;
    }
    return true;
}

void EndOutbox::remove(const QString& sessionId)
{
    if (sessionId.isEmpty()) {
        return;
    }
    QMutexLocker locker(&m_mutex);
    QFile::remove(pathFor(sessionId));
    QFile::remove(protectedPathFor(sessionId));
    QFile::remove(waitingReleasePathFor(sessionId));
}

bool EndOutbox::hasQueued(const QString& sessionId) const
{
    if (sessionId.isEmpty()) {
        return false;
    }
    QMutexLocker locker(&m_mutex);
    if (sessionId == m_heldBack) {
        return false;
    }
    return QFile::exists(pathFor(sessionId)) || QFile::exists(protectedPathFor(sessionId))
           || QFile::exists(waitingReleasePathFor(sessionId));
}

void EndOutbox::holdBack(const QString& sessionId)
{
    QMutexLocker locker(&m_mutex);
    m_heldBack = sessionId;
}

bool EndOutbox::hasQueuedForAccount(const QString& accountId) const
{
    return !entriesForAccount(accountId).isEmpty();
}

QList<EndOutbox::Entry> EndOutbox::entriesForAccount(const QString& accountId) const
{
    QList<Entry> entries;
    if (accountId.isEmpty()) {
        return entries;
    }

    int unreadable = 0;
    QMutexLocker locker(&m_mutex);
    QDir dir(m_directory);
    // Both guarded forms plus the older root `.json`. The old client lists only `*.json`; this
    // client reads the guarded siblings too and resolves the set to one intent before it is sent
    // (contract 3.60.2; 08-27 adds `.waiting-release`).
    const QStringList names =
        dir.entryList({QStringLiteral("*.json"), QStringLiteral("*.protected"),
                       QStringLiteral("*.waiting-release")},
                      QDir::Files, QDir::Name);
    for (const QString& name : names) {
        const QString path = dir.filePath(name);
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) {
            ++unreadable;
            continue;
        }
        const QByteArray raw = file.readAll();
        const QJsonDocument doc = QJsonDocument::fromJson(raw);
        if (!doc.isObject()) {
            ++unreadable;
            continue;
        }
        const QJsonObject object = doc.object();
        // Another account's End stays on disk: it is not this drain's to send, and dropping it
        // would lose the previous account's record (V-OUTBOX).
        if (object.value(QStringLiteral("account_id")).toString() != accountId) {
            continue;
        }
        const QString sessionId = object.value(QStringLiteral("session_id")).toString();
        if (sessionId.isEmpty() || sessionId == m_heldBack) {
            continue;
        }
        Entry entry;
        entry.sessionId = sessionId;
        entry.path = path;
        entry.fingerprint = raw;
        entry.failed = object.value(QStringLiteral("failed")).toBool(false);
        entry.report = reportFromJson(object.value(QStringLiteral("report")).toObject());
        const bool guarded = path.endsWith(QLatin1String(".protected"));
        const bool waitingFile = path.endsWith(QLatin1String(".waiting-release"));
        const bool active = guarded && entry.report.hasHold
                            && object.value(QStringLiteral("delivery")).toString() == QLatin1String("active")
                            && object.value(QStringLiteral("active_end_confirmed")).toBool(false);
        if (waitingFile) {
            // 08-27 T1 (WR-02): strict decode. A `.waiting-release` file is that mode only when it
            // carries the exact waiting_release marker, is not a failure report, is a true Hold with
            // no chosen length (`hold_minutes < 0`), and carries no ACTIVE consent. Anything else
            // is malformed: counted unreadable and skipped, never downgraded or upgraded.
            const QJsonValue activeMarker = object.value(QStringLiteral("active_end_confirmed"));
            const bool hasActiveMarker =
                !(activeMarker.isUndefined() || activeMarker == QJsonValue(false));
            const bool wellFormed =
                object.value(QStringLiteral("delivery")).toString() == QLatin1String("waiting_release")
                && !entry.failed && entry.report.hasHold && entry.report.hold
                && entry.report.holdMinutes < 0 && !hasActiveMarker;
            if (!wellFormed) {
                ++unreadable;
                continue;
            }
            entry.delivery = EndDelivery::WaitingRelease;
        } else if (active) {
            entry.delivery = EndDelivery::Active;
            entry.report.activeTerms = true;
        } else if (guarded) {
            // Missing or malformed mode is never Active; it stays a guarded, non-chargeable End.
            entry.delivery = EndDelivery::Protected;
        } else {
            // ADR-0203 / Slice 3: an unmarked historical root `.json` is classified by its Hold
            // answer, never by `failed`. A no-choice End (failure report or not) stays Legacy; an
            // explicit Stop or Hold (`hasHold`, including a real `hold:false`) stays guarded.
            entry.delivery = entry.report.hasHold ? EndDelivery::Protected : EndDelivery::Legacy;
        }

        int existingIndex = -1;
        for (int i = 0; i < entries.size(); ++i) {
            if (entries.at(i).sessionId == sessionId) {
                existingIndex = i;
                break;
            }
        }
        if (existingIndex < 0) {
            entries.append(entry);
            continue;
        }

        Entry& existing = entries[existingIndex];
        const bool incomingGuarded = path.endsWith(QLatin1String(".protected"));
        const int incomingRank = deliveryRank(entry.delivery);
        const int existingRank = deliveryRank(existing.delivery);
        // 08-27 T1: Active > WaitingRelease > Protected > Legacy. A `.protected` sibling still wins
        // a tie against an ambiguous historical `.json` (ADR-0203), as before.
        const bool supersedes =
            incomingRank > existingRank
            || (incomingRank == existingRank && incomingGuarded
                && !existing.path.endsWith(QLatin1String(".protected")));
        if (supersedes) {
            Entry replacement = entry;
            replacement.supersededPaths = existing.supersededPaths;
            replacement.supersededFingerprints = existing.supersededFingerprints;
            if (!existing.path.isEmpty() && existing.path != replacement.path) {
                replacement.supersededPaths.append(existing.path);
                replacement.supersededFingerprints.append(existing.fingerprint);
            }
            existing = replacement;
        } else if (!existing.path.isEmpty() && existing.path != path
                   && !existing.supersededPaths.contains(path)) {
            // A weaker or same-strength sibling is retired with the winner on acceptance, but is
            // never a second intent this drain may send.
            existing.supersededPaths.append(path);
            existing.supersededFingerprints.append(entry.fingerprint);
        }
    }
    locker.unlock();
    // An unreadable file stays on disk (it is not this drain's to delete); it is counted and logged
    // instead of skipped without a trace. The "drain" line is the facade's, once per real drain.
    if (unreadable > 0) {
        noteEvent(QStringLiteral("unreadable"), QString(), QStringLiteral("none"), unreadable);
    }
    return entries;
}
