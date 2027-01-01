#pragma once

// The durable End outbox (V-OUTBOX, row L06, ADR-0083 decision 2).
//
// An End the customer presses is written to disk *before* the first `POST
// /api/sessions/{id}/end`, tagged with the account it belongs to, and re-sent until the server
// confirms it (2xx). It survives a crash or a restart, is dropped on 404 (the session is already
// gone - that is a confirmation), and is kept on status 0, 5xx or 401. While an entry is queued
// for the signed-in account, Home shows the ending state and Play stays disabled.
//
// It is deliberately the same shape as `QualityOutbox` (`quality_outbox.{h,cpp}`): one JSON file
// per session under a per-user directory, written with `QSaveFile` (atomic - a half-written file
// is never left behind for the next launch to read), and drained by the facade, which owns the
// retry cadence. This class does no I/O on a timer and posts nothing itself: the facade asks it
// what is queued and tells it what the server answered.
//
// It never carries a credential: the account id is the only thing stored beside the End body, and
// the POST that drains it uses the facade's own access manager.

#include <functional>

#include <QByteArray>
#include <QMutex>
#include <QString>
#include <QStringList>

#include "control_plane_client.h"

class EndOutbox
{
public:
    /// The classification of one End POST's answer, the same vocabulary `QualityOutbox` uses.
    /// `Delivered` (2xx) and `Refused` (404) both mean the entry is done with and is removed;
    /// `AuthFailed` (401/403) and `Retryable` (status 0, 5xx, anything else) keep it.
    enum Outcome { Delivered, Refused, AuthFailed, Retryable, Aborted };

    static Outcome classify(const ControlPlaneResult& result);

    /// The closed answer token for one End POST's answer: `2xx`, `400`, `401`, `403`, `404`, `422`,
    /// `5xx`, `transport` (status 0) or `none`. The same vocabulary `EvidenceJournal::outbox` takes.
    static QString answerToken(const ControlPlaneResult& result);

    /// One log line per outbox event (ADR-0105): `event` is `put`, `drain`, `delivered`, `kept`,
    /// `dropped` or `unreadable`; `answer` is `answerToken()` or `none`; `count` is how many
    /// entries the event covers. The line carries the session id and these closed values only -
    /// never a path, a token or a body. Also calls the observer, if one is set.
    void noteEvent(const QString& event, const QString& sessionId, const QString& answer,
                   int count) const;

    /// Called after every `noteEvent()` (outside the lock), so the facade can record the event in
    /// the evidence journal. Set once, before the outbox is used from another thread.
    using Observer = std::function<void(const QString& event, const QString& answer, int count)>;
    void setObserver(Observer observer);

    explicit EndOutbox(QString directory = QString());

    void setDirectory(const QString& directory);
    QString directory() const;

    /// `<AppDataLocation>/end-outbox`.
    static QString defaultDirectory();

    /// One queued End, as read back from disk.
    struct Entry {
        QString sessionId;
        bool failed = false;
        EndReport report;
        /// The frozen delivery mode saved with this intent (contract 3.60.2). An old record with
        /// no mode reads as Protected for a Stop/Hold and Legacy for a failure report.
        EndDelivery delivery = EndDelivery::Legacy;
        /// The exact file this entry was read from.
        QString path;
        /// The exact bytes read from `path`, so an acceptance reply retires the record it actually
        /// saw and never a newer replacement written while the reply was in flight.
        QByteArray fingerprint;
        /// Other files holding the same intent (a `.json` sibling superseded by `.protected`).
        /// Acceptance retires these too; conflict retires only this intent.
        QStringList supersededPaths;
        /// The bytes read from each `supersededPaths` entry, in the same order.
        QList<QByteArray> supersededFingerprints;
    };

    /// Write (or overwrite) the entry for `sessionId`. Called before the first End POST. Returns
    /// false when the file could not be written, or when `accountId` is blank: no drain could ever
    /// send a record that names no account. The caller still sends, but has no durable
    /// record, so it must keep Home unconfirmed and must not report the End as saved: a failure of
    /// the send then reaches the customer through the ordinary failure screen, never a ready Home.
    ///
    /// `Protected` and `Active` write `<session>.protected` beside the old `<session>.json`;
    /// `WaitingRelease` (08-27, WR-02) writes `<session>.waiting-release` beside both, with
    /// `"delivery": "waiting_release"` and never `active_end_confirmed`. The old reader only lists
    /// `*.json`, so it enumerates zero new guarded files. `Legacy` keeps the old path and shape
    /// exactly.
    bool put(const QString& sessionId, const QString& accountId, bool failed,
             const EndReport& report, EndDelivery delivery = EndDelivery::Legacy,
             Entry* written = nullptr);

    /// Remove every record for `sessionId`: the old `.json`, the guarded `.protected` and the
    /// `.waiting-release` sibling.
    void remove(const QString& sessionId);

    /// Remove exactly the files this entry was read from: its own path and any superseded
    /// sibling. Acceptance uses it to retire one intent without touching another session.
    void removeEntry(const Entry& entry);

    /// Remove the sent intent only while the file still holds the exact bytes this entry read.
    /// Returns true when the target was absent or matched; false when a newer replacement is on
    /// disk. Used by acceptance and by a conflict, so a delayed answer never deletes a newer
    /// confirmed record (contract 3.60.2).
    bool removeIfMatches(const Entry& entry);

    /// True when an entry for `sessionId` is on disk (`.json`, `.protected` or `.waiting-release`).
    bool hasQueued(const QString& sessionId) const;

    /// True when any entry is queued for `accountId`. Entries for other accounts are left alone:
    /// an account switch must not send the previous account's End with the new account's token,
    /// and must not lose the previous account's record either.
    bool hasQueuedForAccount(const QString& accountId) const;

    /// Every entry queued for `accountId`, oldest filename first.
    QList<Entry> entriesForAccount(const QString& accountId) const;

    /// Hide one session's records from every read above while this run is still trying to get its
    /// stream back, so nothing resends the End meanwhile. In memory only: a restarted app sees the
    /// record and sends it. An empty id releases it.
    void holdBack(const QString& sessionId);

    /// One queued strict Cancel (3.53.0, ADR-0187 AD-1). It deliberately carries no answer: the
    /// Cancel asks nothing, so there is nothing to remember beyond "this session was cancelled".
    struct CancelEntry {
        QString sessionId;
        /// Contract 3.65.0 (08-17, B7): true only when the record was written from a matched boot
        /// Cancel confirmation and stored the JSON literal `true`. A legacy record, a queue Cancel
        /// and any non-boolean stored value read back false, so a replay can never invent consent.
        bool bootCancelMinimumDisclosed = false;
    };

    /// Write (or overwrite) the strict-Cancel record for `sessionId` under
    /// `cancel/<account>/<session>.json`. The subdirectory is what keeps an older app from
    /// mistaking a Cancel for an End: 0.1.43's drain scans the root for `*.json` and never
    /// recurses. Same `QSaveFile` write as `put()`. Returns false only when the file could not be
    /// written; the caller still sends, and reports the unconfirmed cancel it now cannot prove.
    bool putCancel(const QString& sessionId, const QString& accountId,
                   bool bootCancelMinimumDisclosed = false);

    /// Remove the strict-Cancel record for `sessionId` under `accountId`.
    void removeCancel(const QString& sessionId, const QString& accountId);

    /// True when a strict-Cancel record for `sessionId` is on disk for `accountId`.
    bool hasQueuedCancel(const QString& sessionId, const QString& accountId) const;

    /// Every strict-Cancel record queued for `accountId`, oldest filename first.
    QList<CancelEntry> cancelEntriesForAccount(const QString& accountId) const;

    /// True when any End or strict-Cancel record is on disk, whichever account it belongs to. For
    /// the moment before the signed-in account is known, when nobody can say whose record it is.
    bool hasAnyRecord() const;

private:
    QString pathFor(const QString& sessionId) const;
    QString protectedPathFor(const QString& sessionId) const;
    QString waitingReleasePathFor(const QString& sessionId) const;
    QString cancelDirectory(const QString& accountId) const;
    QString cancelPathFor(const QString& sessionId, const QString& accountId) const;

    mutable QMutex m_mutex;
    QString m_directory;
    Observer m_observer;
    QString m_heldBack;
};
