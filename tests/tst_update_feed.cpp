// Release-feed and forced-update tests (Plan 03-04 Task 2).
//
// Two things are being proven here, and they are the two the threat register cares about:
//
//   * T-03-14 (tampering with the downloaded binary): a release row with no SHA-256 is refused before
//     anything is downloaded (D-43), and the digest helpers are verified against NIST's published
//     vectors, so a test that passed by comparing a hash against itself cannot happen. The package
//     itself is Velopack's to verify (ADR-0086).
//   * T-03-17 / Pitfall 8 (replacing the binary under a live stream): while a session is running
//     nothing is checked, nothing is downloaded, nothing is installed, and the modal renders
//     nothing.
//
// The feed's own HTTP path is exercised only against a closed local port - the release feed is a
// real service and a unit test has no business calling it. Download and apply go through the
// Velopack seam (`VelopackUpdater::UpdateApplier`); every test here drives a fake one, so no network,
// installed copy or updater runs, and no test needs the Velopack library.

#include <QtTest>
#include <QColor>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFont>
#include <QHostAddress>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QWindow>
#include <QMutex>
#include <QMutexLocker>
#include <QSemaphore>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QUrl>

#include <openssl/evp.h>

#include <atomic>
#include <functional>
#include <memory>

#include "seathub/release_signature.h"
#include "seathub/update_feed_client.h"
#include "seathub/update_retry_state.h"
#include "seathub/velopack_updater.h"

namespace {
QString guiDir()
{
#ifdef FORK_ROOT
    const QString fromRoot =
        QDir(QString::fromUtf8(FORK_ROOT) + QStringLiteral("/app/gui")).absolutePath();
    if (QDir(fromRoot).exists()) {
        return fromRoot;
    }
#endif
    return QDir(QCoreApplication::applicationDirPath() + QStringLiteral("/../app/gui"))
        .absolutePath();
}

// NIST's published SHA-256 vector for "abc". Every row in this suite names it unless a test says
// otherwise, so a test that compared a hash against itself cannot pass.
const char* const kAbcSha256 = "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";

// REL-06: the suite's own Ed25519 key, RFC 8032 section 7.1 test vector 1. The real private key
// exists only in Infisical and the owner's offline copy, so a unit suite cannot sign like the
// release pipeline does; it signs with this key and hands the client its public half through
// setReleasePublicKeyForTesting(). The refusal cases sign with vector 2 or change a field after
// signing, which is exactly what an attacker editing the feed would do.
const char* const kTestReleaseSeed = "9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60";
const char* const kOtherReleaseSeed = "4ccd089b28ff96da9db6c346ec114e0f5b8a319f35aba624da8cf6ed4fb8a6fb";

QByteArray testReleasePublicKey()
{
    return QByteArray::fromHex("d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a");
}

// One-shot Ed25519 signing (no digest, one call), exactly what the release pipeline does.
QString signRow(const QString& version, const QString& url, const QString& sha256,
                const QByteArray& seed = QByteArray::fromHex(kTestReleaseSeed))
{
    const QByteArray message = ReleaseSignature::payload(version, url, sha256);
    QByteArray signature;
    EVP_PKEY* key = EVP_PKEY_new_raw_private_key(
        EVP_PKEY_ED25519, nullptr, reinterpret_cast<const unsigned char*>(seed.constData()),
        size_t(seed.size()));
    EVP_MD_CTX* ctx = EVP_MD_CTX_new();
    if (key != nullptr && ctx != nullptr
        && EVP_DigestSignInit(ctx, nullptr, nullptr, nullptr, key) == 1) {
        size_t length = 0;
        if (EVP_DigestSign(ctx, nullptr, &length,
                           reinterpret_cast<const unsigned char*>(message.constData()),
                           size_t(message.size())) == 1
            && length == 64) {
            signature.resize(64);
            if (EVP_DigestSign(ctx, reinterpret_cast<unsigned char*>(signature.data()), &length,
                               reinterpret_cast<const unsigned char*>(message.constData()),
                               size_t(message.size())) != 1
                || length != 64)
                signature.clear();
        }
    }
    if (ctx != nullptr)
        EVP_MD_CTX_free(ctx);
    if (key != nullptr)
        EVP_PKEY_free(key);
    return QString::fromLatin1(signature.toBase64());
}

// A release row, signed like the pipeline signs it. `signatureJson` is the raw JSON value when a
// test wants the row refused: the literal `null`, `""`, or a quoted signature made by another key.
QByteArray feedRow(const QString& version, const QString& url = QStringLiteral("https://example.invalid/RentaPC-0.2.0.exe"),
                   const QString& notes = QString(),
                   const QString& sha256 = QString::fromLatin1(kAbcSha256),
                   const QString& signatureJson = QString())
{
    const QString signature = signatureJson.isNull()
        ? QStringLiteral("\"%1\"").arg(signRow(version, url, sha256))
        : signatureJson;
    return QStringLiteral("{\"app\":\"client\",\"platform\":\"windows-x86_64\",\"version\":\"%1\","
                          "\"url\":\"%2\",\"sha256\":\"%3\",\"signature\":%4,\"notes\":%5,"
                          "\"published_at\":\"2026-09-19T00:00:00Z\"}")
        .arg(version, url, sha256, signature,
             notes.isEmpty() ? QStringLiteral("null") : QStringLiteral("\"%1\"").arg(notes))
        .toUtf8();
}

// The static parse tests pass the suite's public key. The client's own path uses the compiled key,
// which those tests replace with setReleasePublicKeyForTesting().
QVariantMap parseRow(const QByteArray& row, const QString& installed)
{
    return UpdateFeedClient::parseRelease(row, installed, testReleasePublicKey());
}

// The modal is a full-window overlay and says `anchors.fill: parent`; in the product it is
// instantiated inside the application window's item tree. Created on its own it would have no
// parent to fill, so the tests give it a host item of the same size the window has.
QQuickItem* hostItem(QObject* modal)
{
    QQuickItem* item = qobject_cast<QQuickItem*>(modal);
    if (item == nullptr) {
        return nullptr;
    }
    QQuickItem* host = new QQuickItem;
    host->setWidth(960);
    host->setHeight(640);
    item->setParentItem(host);
    return item;
}

// The release row the tests publish: Setup.exe sits in a folder on the control plane's host, and the
// Velopack feed (releases.win.json and the full package) is the folder beside it.
const char* const kSetupUrl = "https://api.rentapc.online/releases/client/RentaPC-Setup-0.2.0.exe";
const char* const kSetupFolder = "https://api.rentapc.online/releases/client/";

// The Velopack seam, scripted. `download` runs on the client's worker thread exactly as the real one
// does; `hold` lets a test keep a download in flight.
class FakeApplier : public VelopackUpdater::UpdateApplier
{
public:
    bool downloadOk = true;
    bool applyOk = true;
    QString carries = QStringLiteral("0.2.0"); // the version the release folder actually carries
    // REL-06: the digest Velopack reports for the package it staged. Defaults to the digest the
    // fixture rows are signed with; a test changes it to prove a package that is not the row's is
    // never applied.
    QString packageSha256 = QString::fromLatin1(kAbcSha256);
    QString downloadError = QStringLiteral("the update folder could not be read");
    QSemaphore* hold = nullptr;
    // Released after the last progress report (100) and before download() returns: the applier
    // hashes the bytes in that gap, as the real one does.
    QSemaphore* holdAfterFull = nullptr;
    std::function<void()> onApply;
    std::atomic<int> downloads{0};
    std::atomic<int> applies{0};

    bool download(const QString& folder, const QString& expectedVersion, const QString& expectedSha256,
                  const std::function<void(int)>& progress, QString* version,
                  QString* resolvedPackageSha256, QString* error) override
    {
        ++downloads;
        {
            QMutexLocker lock(&m_mutex);
            m_folders.append(folder);
            m_expectedVersion = expectedVersion;
            m_expectedSha256 = expectedSha256;
        }
        if (hold != nullptr)
            hold->acquire();
        progress(40);
        if (!downloadOk) {
            *error = downloadError;
            return false;
        }
        progress(100);
        if (holdAfterFull != nullptr)
            holdAfterFull->acquire();
        *version = carries;
        if (resolvedPackageSha256 != nullptr)
            *resolvedPackageSha256 = packageSha256;
        return true;
    }

    bool applyAfterExit(QString* error) override
    {
        ++applies;
        if (onApply)
            onApply();
        if (!applyOk) {
            *error = QStringLiteral("the app folder is in use");
            return false;
        }
        return true;
    }

    QStringList seenFolders()
    {
        QMutexLocker lock(&m_mutex);
        return m_folders;
    }

    QString seenExpectedVersion()
    {
        QMutexLocker lock(&m_mutex);
        return m_expectedVersion;
    }

    QString seenExpectedSha256()
    {
        QMutexLocker lock(&m_mutex);
        return m_expectedSha256;
    }

private:
    QMutex m_mutex;
    QStringList m_folders;
    QString m_expectedVersion;
    QString m_expectedSha256;
};

// Puts a fake applier and a counting exit handler on `client`: the application quitting is what the
// real exit handler does, and a unit test must never do that.
std::shared_ptr<FakeApplier> useFake(UpdateFeedClient& client, int* exits)
{
    auto applier = std::make_shared<FakeApplier>();
    client.setUpdateApplier(applier);
    client.setExitHandler([exits]() {
        if (exits != nullptr)
            ++*exits;
    });
    return applier;
}

// Every piece of text the modal currently shows, for asserting what the customer reads.
QStringList visibleTexts(QObject* root)
{
    QStringList texts;
    for (QObject* node : root->findChildren<QObject*>()) {
        QQuickItem* item = qobject_cast<QQuickItem*>(node);
        if (item != nullptr && node->inherits("QQuickText") && item->isVisible()) {
            texts.append(node->property("text").toString());
        }
    }
    return texts;
}
}

// The forced-update modal reads the release client through these members only, so the QML tests
// can drive it without a feed, a socket or a download (D-35's duck-typed boundary).
class FakeUpdates : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QString state READ state WRITE setState NOTIFY stateChanged)
    Q_PROPERTY(QVariantMap availableUpdate READ availableUpdate WRITE setAvailableUpdate NOTIFY availableUpdateChanged)
    Q_PROPERTY(int progress READ progress WRITE setProgress NOTIFY progressChanged)
    Q_PROPERTY(QVariantMap failure READ failure WRITE setFailure NOTIFY failureChanged)
    Q_PROPERTY(bool blockedBySession READ blockedBySession WRITE setBlockedBySession NOTIFY blockedBySessionChanged)
    Q_PROPERTY(bool readyToInstall READ readyToInstall WRITE setReadyToInstall NOTIFY readyToInstallChanged)
    Q_PROPERTY(bool mandatory READ mandatory CONSTANT)
    Q_PROPERTY(bool optionalOffer READ optionalOffer CONSTANT)
    Q_PROPERTY(bool exhausted READ exhausted WRITE setExhausted NOTIFY exhaustedChanged)
    Q_PROPERTY(QString nextAttemptText READ nextAttemptText WRITE setNextAttemptText NOTIFY nextAttemptChanged)

public:
    QString state() const { return m_state; }
    void setState(const QString& state) { m_state = state; emit stateChanged(); }
    QVariantMap availableUpdate() const { return m_available; }
    void setAvailableUpdate(const QVariantMap& offer) { m_available = offer; emit availableUpdateChanged(); }
    int progress() const { return m_progress; }
    void setProgress(int progress) { m_progress = progress; emit progressChanged(); }
    QVariantMap failure() const { return m_failure; }
    void setFailure(const QVariantMap& failure) { m_failure = failure; emit failureChanged(); }
    bool blockedBySession() const { return m_blocked; }
    void setBlockedBySession(bool blocked) { m_blocked = blocked; emit blockedBySessionChanged(); }
    bool readyToInstall() const { return m_readyToInstall; }
    void setReadyToInstall(bool ready) { m_readyToInstall = ready; emit readyToInstallChanged(); }
    void setExhausted(bool exhausted) { m_exhausted = exhausted; emit exhaustedChanged(); }
    void setNextAttemptText(const QString& when) { m_nextAttempt = when; emit nextAttemptChanged(); }

    Q_INVOKABLE bool downloadUpdate() { ++m_downloads; return true; }
    Q_INVOKABLE bool installDownloaded() { ++m_installs; return true; }
    Q_INVOKABLE bool openManualDownload() { ++m_opens; return true; }

    int downloads() const { return m_downloads; }
    int installs() const { return m_installs; }
    int opens() const { return m_opens; }
    bool mandatory() const { return true; }
    bool optionalOffer() const { return false; }
    bool exhausted() const { return m_exhausted; }
    QString nextAttemptText() const { return m_nextAttempt; }
    Q_INVOKABLE bool tryAgain() { return m_readyToInstall ? installDownloaded() : downloadUpdate(); }

signals:
    void stateChanged();
    void availableUpdateChanged();
    void progressChanged();
    void failureChanged();
    void blockedBySessionChanged();
    void readyToInstallChanged();
    void exhaustedChanged();
    void nextAttemptChanged();

private:
    QString m_state = QStringLiteral("idle");
    QVariantMap m_available;
    QVariantMap m_failure;
    int m_progress = 0;
    bool m_blocked = false;
    bool m_readyToInstall = false;
    bool m_exhausted = false;
    QString m_nextAttempt = QStringLiteral("the next time you open it");
    int m_downloads = 0;
    int m_installs = 0;
    int m_opens = 0;
};

// Defined below, after the tests that use them.
QString writeLocalFeed(const QString& folder, const QString& url, const QString& floor,
                       const QString& digest = QString::fromLatin1(kAbcSha256));
bool writeRawFeed(const QString& folder, const QString& path, const QByteArray& body);

class TstUpdateFeed : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void init();
    void feedAddressesAreTheFrozenOnes();
    void versionComparisonIsSemantic();
    void checkForUpdatesOffersAnAvailableRelease();
    void checkForUpdatesStaysQuietWhenTheVersionMatches();
    void anUnsignedRowIsNotAnOffer();
    void aRowSignedByAnotherKeyIsNotAnOffer();
    void aRowChangedAfterSigningIsNotAnOffer();
    void aRowWithoutADigestIsNotAnOffer();
    void aNonHexDigestIsNotAnOffer();
    void aRowWithAMalformedSignatureIsNotAnOffer();
    void anUnsignedCachedOfferIsNotAvailable();
    void fileSha256HashesTheFilesBytes();
    void downloadUpdatePassesTheAuthenticatedIdentityToTheApplier();
    void downloadUpdateRefusesWithoutACachedOffer();
    void aTamperedFeedRowDoesNotHideAnAuthenticatedUpdate();
    void aTamperedFeedRowWithoutAnOfferStaysIdle();
    void aRefusedFeedRowDoesNotSpendTheRetryBudget();
    void stagedPackageMatchesOnlyTheSignedBytes();
    void onlyAPlainPackageFileNameIsAccepted();
    void removingAStagingFolderLeavesNothing();
    void aStagingCleanupNeverFollowsAJunction();
    void aSecondStagingAttemptDropsTheFirstStagingFolder();
    void aSecondStagingAttemptKeepsAFolderItCouldNotRemove();
    void aHandedOffStagingAttemptIsRefused();
    void aStagingFolderBeyondMaxPathIsRemoved();
    void anAbsentStagingFolderCountsAsRemoved();
    void aRecordedHandedOffStagingFolderIsRemovedOnTheNextStart();
    void aRecordedHandOffForANewerVersionIsKept();
    void aRecordedPathOutsideTheStagingRootIsClearedWithoutDeleting();
    void aRecordWithExtraCharactersAfterItsUuidIsRejected();
    void downloadUsesTheStagingGateAndRecordsTheHandOff();
    void updatesAreBlockedDuringAStream();
    void aCheckAskedForWhileBlockedRunsOnceWhenTheBlockEnds();
    void forcedUpdateModalBlocksInteraction();
    void forcedUpdateModalIsNotShownDuringAStream();
    void forcedUpdateModalOnlySaysStartingWhileTheInstallerIsLaunched();
    void latestReleaseIsMandatoryFloor();
    void aNewerInstalledBuildIsCurrentAndGetsNoOffer();
    void persistentFailureReReadsTheFeedForReinstall();
    void tryAgainDownloadsTheRowJustRead();
    void aCachedOfferNeverLaunchesAnInstaller();
    void aCachedOfferIsReReadBeforeUpdateDownloads();
    void theLastKnownOfferWorksOfflineAndFormatsTheRetryTime();
    // 10-08 Task 1: the redrawn window (10-UI-SPEC.md U1, copy.md "Update window").
    void theUpdateWindowSaysTheDrawnWords();
    void theWindowKeepsItsWordsWhileItChecks();
    // 10-08 Task 1: the update client's own sentences, the check state and the silent server.
    void checkingTheDownloadIsAStateOfItsOwn();
    void noUpdaterTextReachesTheCustomer();
    void theNextTryReadsAsPartOfTheSentence();
    void aSilentServerEndsInFailed();
    void anAvailableReleaseIsAppliedThroughVelopack();
    void aFailedApplyKeepsTheOldVersionAndTheRetryBudget();
    void aFolderThatCarriesAnotherVersionIsNotApplied();
    void aPackageWhoseDigestDiffersIsNotApplied();
    void aPackageWithoutADigestIsNotApplied();
    void aPackageDigestIsComparedCaseInsensitively();
    void aPendingHandOffThatLeftTheOldVersionIsOneFailedAttempt();
    void aManualPendingHandOffDoesNotSpendAutomaticBudget();
    void theReleaseFolderIsTheOneBesideSetupAndMustBeTrusted();
    void theUninstallHookRemovesExactlyTheD45State();

private:
    QTemporaryDir m_dir;
};

void TstUpdateFeed::initTestCase()
{
    // Each client defaults to the retry state under the user's app-data folder. A suite must not
    // read or write the state of an installed RentaPC (or of an earlier run of this suite): a
    // leftover offer with a failed class would make the next client retry by itself. Qt's test
    // mode redirects every standard location to a throwaway folder, and the stale file is removed
    // so each run starts from a clean state.
    QStandardPaths::setTestModeEnabled(true);
    QFile::remove(UpdateRetryState::defaultPath());
}

void TstUpdateFeed::init()
{
    // One test's persisted offer must never be the next test's starting state.
    QFile::remove(UpdateRetryState::defaultPath());
}

void TstUpdateFeed::feedAddressesAreTheFrozenOnes()
{
    // ADR-0015/ADR-0018: the control plane's public API host, and ADR-0026's one route.
    QCOMPARE(UpdateFeedClient::defaultBaseUrl(), QStringLiteral("https://api.rentapc.online"));
    QCOMPARE(UpdateFeedClient::feedPath(QStringLiteral("client")),
             QStringLiteral("/api/releases/client"));
    QCOMPARE(UpdateFeedClient::appName(), QStringLiteral("client"));
}

void TstUpdateFeed::versionComparisonIsSemantic()
{
    QVERIFY(UpdateFeedClient::isNewerVersion(QStringLiteral("0.2.0"), QStringLiteral("0.1.0")));
    QVERIFY(UpdateFeedClient::isNewerVersion(QStringLiteral("0.1.1"), QStringLiteral("0.1.0")));
    QVERIFY(UpdateFeedClient::isNewerVersion(QStringLiteral("1.0.0"), QStringLiteral("0.9.9")));
    QVERIFY(UpdateFeedClient::isNewerVersion(QStringLiteral("v0.2.0"), QStringLiteral("0.1.0")));
    // A build suffix names the release it belongs to; the feed publishes one current row per app.
    QVERIFY(UpdateFeedClient::isNewerVersion(QStringLiteral("0.2.0+12"), QStringLiteral("0.1.0")));

    QVERIFY(!UpdateFeedClient::isNewerVersion(QStringLiteral("0.1.0"), QStringLiteral("0.1.0")));
    QVERIFY(!UpdateFeedClient::isNewerVersion(QStringLiteral("0.1.0"), QStringLiteral("0.2.0")));
    // An unparseable version is never "newer": refusing an offer is recoverable, offering a
    // downgrade nobody asked for is not.
    QVERIFY(!UpdateFeedClient::isNewerVersion(QStringLiteral("latest"), QStringLiteral("0.1.0")));
    QVERIFY(!UpdateFeedClient::isNewerVersion(QString(), QStringLiteral("0.1.0")));
    QVERIFY(!UpdateFeedClient::isNewerVersion(QStringLiteral("0.2.0"), QStringLiteral("not-a-version")));

    // ADR-0077 Amendment R5: an install is current when it is equal to or newer than the release.
    QVERIFY(UpdateFeedClient::isCurrentVersion(QStringLiteral("0.2.0"), QStringLiteral("0.2.0")));
    QVERIFY(UpdateFeedClient::isCurrentVersion(QStringLiteral("0.1.28"), QStringLiteral("0.1.27")));
    QVERIFY(UpdateFeedClient::isCurrentVersion(QStringLiteral("v0.10"), QStringLiteral("0.10.0")));
    QVERIFY(!UpdateFeedClient::isCurrentVersion(QStringLiteral("0.1.26"), QStringLiteral("0.1.27")));
    QVERIFY(!UpdateFeedClient::isCurrentVersion(QStringLiteral("0.9.9"), QStringLiteral("0.10.0")));
    // Unparseable is never proven current.
    QVERIFY(!UpdateFeedClient::isCurrentVersion(QStringLiteral("not-a-version"), QStringLiteral("0.1.0")));
    QVERIFY(!UpdateFeedClient::isCurrentVersion(QStringLiteral("0.1.0"), QString()));
}

void TstUpdateFeed::checkForUpdatesOffersAnAvailableRelease()
{
    const QVariantMap offer = parseRow(
        feedRow(QStringLiteral("0.2.0"), QStringLiteral("https://example.invalid/a.exe"),
                QStringLiteral("Fixes the settings page.")),
        QStringLiteral("0.1.0"));

    QCOMPARE(offer.value(QStringLiteral("version")).toString(), QStringLiteral("0.2.0"));
    QCOMPARE(offer.value(QStringLiteral("url")).toString(), QStringLiteral("https://example.invalid/a.exe"));
    QCOMPARE(offer.value(QStringLiteral("sha256")).toString(),
             QStringLiteral("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
    QCOMPARE(offer.value(QStringLiteral("notes")).toString(),
             QStringLiteral("Fixes the settings page."));
    QVERIFY(!offer.contains(QStringLiteral("rollback")));

    // An earlier row is no offer: a newer install is never moved down (ADR-0077 Amendment R5).
    QVERIFY(parseRow(feedRow(QStringLiteral("0.0.9")),
                                           QStringLiteral("0.1.0")).isEmpty());
}

void TstUpdateFeed::aNewerInstalledBuildIsCurrentAndGetsNoOffer()
{
    // F-LIVE-1: installed 0.1.28 against a current release of 0.1.27 gets no offer and no window.
    QVERIFY(parseRow(feedRow("0.1.27"), "0.1.28").isEmpty());
    QVERIFY(parseRow(feedRow("0.10.0"), "0.10.1").isEmpty());
    QVERIFY(parseRow(feedRow("0.10.0"), "5.0.0").isEmpty());
    // An older install still gets the mandatory window, targeting the current release.
    const auto older = parseRow(feedRow("0.1.27"), "0.1.26");
    QCOMPARE(older.value("version").toString(), QString("0.1.27"));
    QVERIFY(older.value("mandatory").toBool());
    QVERIFY(!older.contains("rollback"));

    // The cached offer is judged the same way, in either order of loading it.
    QTemporaryDir dir; QVERIFY(dir.isValid());
    UpdateRetryState cached; cached.target = "0.1.27"; cached.lastClass = "installer.locked_file";
    cached.lastOffer = QJsonDocument::fromJson(feedRow("0.1.27")).object().toVariantMap();
    const auto path = dir.filePath("retry-state.json"); QVERIFY(cached.save(path));

    UpdateFeedClient newer; newer.setReleasePublicKeyForTesting(testReleasePublicKey());
    newer.setInstalledVersion("0.1.28"); newer.setRetryStatePath(path);
    QVERIFY(!newer.mandatory()); QVERIFY(newer.availableUpdate().isEmpty());
    QCOMPARE(newer.state(), QString("idle"));

    UpdateFeedClient upgraded; upgraded.setReleasePublicKeyForTesting(testReleasePublicKey());
    upgraded.setInstalledVersion("0.1.26"); upgraded.setRetryStatePath(path);
    QVERIFY(upgraded.mandatory()); QCOMPARE(upgraded.state(), QString("failed"));
    upgraded.setInstalledVersion("0.1.28");
    QVERIFY(!upgraded.mandatory()); QVERIFY(upgraded.availableUpdate().isEmpty());

    UpdateFeedClient older2; older2.setReleasePublicKeyForTesting(testReleasePublicKey());
    older2.setInstalledVersion("0.1.26"); older2.setRetryStatePath(path);
    QVERIFY(older2.mandatory());
}

void TstUpdateFeed::checkForUpdatesStaysQuietWhenTheVersionMatches()
{
    // Test 2: the installed version is the published one, so there is nothing to do.
    QVERIFY(parseRow(feedRow(QStringLiteral("0.1.0")),
                                           QStringLiteral("0.1.0")).isEmpty());
    // The feed answers 404 with an error body when nothing has been published yet; that is the
    // ordinary state of a fresh environment and must not become an offer or a failure.
    QVERIFY(parseRow(QByteArray("{\"status_code\":404}"),
                                           QStringLiteral("0.1.0")).isEmpty());
    QVERIFY(parseRow(QByteArray("not json at all"),
                                           QStringLiteral("0.1.0")).isEmpty());
    // A row missing its download address cannot be acted on.
    QVERIFY(parseRow(QByteArray("{\"version\":\"0.2.0\",\"url\":\"\"}"),
                                           QStringLiteral("0.1.0")).isEmpty());
}

void TstUpdateFeed::anUnsignedRowIsNotAnOffer()
{
    // REL-06 / T-08-03: an unsigned row is refused before anything is read from it. A feed an
    // attacker can rewrite still cannot name a package: without a signature there is no offer.
    const QString url = QStringLiteral("https://example.invalid/a.exe");
    QVERIFY(parseRow(feedRow("0.2.0", url, QString(), QString::fromLatin1(kAbcSha256),
                             QStringLiteral("null")), "0.1.0").isEmpty());
    // No `signature` field at all, and an empty one, are the same refusal.
    const QByteArray missingSignature =
        QStringLiteral("{\"version\":\"0.2.0\",\"url\":\"%1\",\"sha256\":\"%2\"}")
            .arg(url).toUtf8();
    QVERIFY(parseRow(missingSignature, "0.1.0").isEmpty());
    QVERIFY(parseRow(feedRow("0.2.0", url, QString(), QString::fromLatin1(kAbcSha256),
                             QStringLiteral("\"\"")), "0.1.0").isEmpty());
}

void TstUpdateFeed::aRowSignedByAnotherKeyIsNotAnOffer()
{
    // A valid signature over the right payload, made by a key that is not the compiled one.
    const QString url = QStringLiteral("https://example.invalid/a.exe");
    const QString foreign = signRow("0.2.0", url, QString::fromLatin1(kAbcSha256),
                                    QByteArray::fromHex(kOtherReleaseSeed));
    QVERIFY(!foreign.isEmpty());
    QVERIFY(parseRow(feedRow("0.2.0", url, QString(), QString::fromLatin1(kAbcSha256),
                             QStringLiteral("\"%1\"").arg(foreign)), "0.1.0").isEmpty());
}

void TstUpdateFeed::aRowChangedAfterSigningIsNotAnOffer()
{
    // The signature covers the version, the URL and the digest. Changing any one of them after the
    // signature was made leaves a row that must not be acted on, even though every field is
    // individually well-formed.
    const QString url = QStringLiteral("https://example.invalid/a.exe");
    const QString quoted =
        QStringLiteral("\"%1\"").arg(signRow("0.2.0", url, QString::fromLatin1(kAbcSha256)));

    QVERIFY(parseRow(feedRow("0.2.1", url, QString(), QString::fromLatin1(kAbcSha256), quoted),
                     "0.1.0").isEmpty());
    QVERIFY(parseRow(feedRow("0.2.0", QStringLiteral("https://evil.invalid/a.exe"), QString(),
                             QString::fromLatin1(kAbcSha256), quoted), "0.1.0").isEmpty());
    QVERIFY(parseRow(feedRow("0.2.0", url, QString(),
                             QStringLiteral("e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"),
                             quoted), "0.1.0").isEmpty());
    // The unchanged row with the same signature is an offer: the refusals above are not the suite
    // refusing everything.
    QVERIFY(!parseRow(feedRow("0.2.0", url, QString(), QString::fromLatin1(kAbcSha256), quoted),
                      "0.1.0").isEmpty());
}

void TstUpdateFeed::aRowWithoutADigestIsNotAnOffer()
{
    // D-43 is now carried by the signature: the digest is a signed field, so a row without one can
    // never verify and is refused; the old pinned-digest fallback is gone.
    const QString url = QStringLiteral("https://example.invalid/a.exe");
    QVERIFY(parseRow(feedRow("0.2.0", url, QString(), QString(), QStringLiteral("\"\"")),
                     "0.1.0").isEmpty());
    const QByteArray missingDigest =
        QStringLiteral("{\"version\":\"0.2.0\",\"url\":\"%1\",\"signature\":\"%2\"}")
            .arg(url, signRow("0.2.0", url, QString())).toUtf8();
    QVERIFY(parseRow(missingDigest, "0.1.0").isEmpty());
}

void TstUpdateFeed::anUnsignedCachedOfferIsNotAvailable()
{
    // The retry path re-reads its cached offer through parseRelease too. A cache written while its
    // row was unsigned (or edited on disk) is not an offer, even though the retry state names it.
    QTemporaryDir dir; QVERIFY(dir.isValid());
    UpdateRetryState state; state.target = "0.2.0"; state.attemptsFailed = 1;
    state.lastClass = "installer.locked_file";
    state.lastOffer = QJsonDocument::fromJson(
        feedRow("0.2.0", QString::fromLatin1(kSetupUrl), QString(), QString::fromLatin1(kAbcSha256),
                QStringLiteral("null"))).object().toVariantMap();
    const auto path = dir.filePath("retry-state.json"); QVERIFY(state.save(path));
    UpdateFeedClient client; client.setReleasePublicKeyForTesting(testReleasePublicKey());
    client.setRetryStatePath(path); client.setInstalledVersion("0.1.0");
    QVERIFY(client.availableUpdate().isEmpty());
    QVERIFY(!client.mandatory());
    QCOMPARE(client.state(), QStringLiteral("idle"));
}

void TstUpdateFeed::aNonHexDigestIsNotAnOffer()
{
    // Signed and well-formed, but the digest is not 64 hex characters: a value that can never
    // equal a package's SHA-256 cannot be an offer, whatever the signature says (CR-05).
    const QString url = QStringLiteral("https://example.invalid/a.exe");
    QVERIFY(parseRow(feedRow("0.2.0", url, QString(), QString(64, QLatin1Char('z'))), "0.1.0").isEmpty());
    QVERIFY(parseRow(feedRow("0.2.0", url, QString(), QString(63, QLatin1Char('a'))), "0.1.0").isEmpty());
}

void TstUpdateFeed::aRowWithAMalformedSignatureIsNotAnOffer()
{
    // CR-05: Qt's default base64 decoder skips characters it does not know, so a signature with
    // junk inserted still decodes to the real 64 bytes. The client must refuse it: strict base64
    // or nothing.
    const QString url = QStringLiteral("https://example.invalid/a.exe");
    const QString signature = signRow("0.2.0", url, QString::fromLatin1(kAbcSha256));
    const QString withJunk = signature.left(4) + QStringLiteral("!") + signature.mid(4);
    // What the lenient decoder does: the junk is skipped and the signed bytes remain.
    QCOMPARE(QByteArray::fromBase64(withJunk.toLatin1()), QByteArray::fromBase64(signature.toLatin1()));
    QVERIFY(parseRow(feedRow("0.2.0", url, QString(), QString::fromLatin1(kAbcSha256),
                             QStringLiteral("\"%1\"").arg(withJunk)), "0.1.0").isEmpty());
}

void TstUpdateFeed::fileSha256HashesTheFilesBytes()
{
    QVERIFY(m_dir.isValid());
    const QString path = m_dir.path() + QStringLiteral("/payload.bin");
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write(QByteArrayLiteral("abc"));
    file.close();
    QCOMPARE(UpdateFeedClient::fileSha256(path), QString::fromLatin1(kAbcSha256));
    QVERIFY(UpdateFeedClient::fileSha256(m_dir.path() + QStringLiteral("/absent")).isEmpty());
}

void TstUpdateFeed::downloadUpdatePassesTheAuthenticatedIdentityToTheApplier()
{
    // WR-01: there is one way to download, and the version and digest it uses are the ones the
    // authenticated offer carries - not arguments a caller could substitute.
    QTemporaryDir dir; QVERIFY(dir.isValid());
    const QString base = writeLocalFeed(dir.path(), QString::fromLatin1(kSetupUrl), "0.1.0");
    UpdateFeedClient client; client.setReleasePublicKeyForTesting(testReleasePublicKey());
    client.setBaseUrl(base); client.setInstalledVersion("0.1.0");
    int exits = 0;
    const auto applier = useFake(client, &exits);

    client.checkForUpdates();
    QTRY_COMPARE(client.state(), QStringLiteral("available"));
    QVERIFY(client.downloadUpdate());
    QTRY_COMPARE(client.state(), QStringLiteral("installing"));
    QCOMPARE(applier->seenFolders().last(), QString::fromLatin1(kSetupFolder));
    QCOMPARE(applier->seenExpectedVersion(), QStringLiteral("0.2.0"));
    QCOMPARE(applier->seenExpectedSha256(), QString::fromLatin1(kAbcSha256));
}

void TstUpdateFeed::downloadUpdateRefusesWithoutACachedOffer()
{
    UpdateFeedClient client; client.setReleasePublicKeyForTesting(testReleasePublicKey());
    client.setBaseUrl(QStringLiteral("http://127.0.0.1:1"));
    int exits = 0;
    const auto applier = useFake(client, &exits);

    QCOMPARE(client.state(), QStringLiteral("idle"));
    QVERIFY(!client.downloadUpdate());
    // Nothing to download is not a failure the person must be told about, and it never reaches
    // Velopack.
    QCOMPARE(client.state(), QStringLiteral("idle"));
    QCOMPARE(applier->downloads.load(), 0);
    QVERIFY(client.availableUpdate().isEmpty());
}

void TstUpdateFeed::aTamperedFeedRowDoesNotHideAnAuthenticatedUpdate()
{
    // CR-03 / docs/spec/client.md: a failed update never hides the mandatory window and never
    // unblocks Play. A later feed response that does not verify leaves the authenticated offer in
    // place instead of clearing it and going idle.
    QTemporaryDir dir; QVERIFY(dir.isValid());
    const QString base = writeLocalFeed(dir.path(), QString::fromLatin1(kSetupUrl), "0.1.0");
    UpdateFeedClient client; client.setReleasePublicKeyForTesting(testReleasePublicKey());
    client.setBaseUrl(base); client.setInstalledVersion("0.1.0");
    int exits = 0;
    useFake(client, &exits);

    QSignalSpy finished(&client, &UpdateFeedClient::checkFinished);
    client.checkForUpdates();
    QVERIFY(finished.wait(5000));
    QCOMPARE(client.state(), QStringLiteral("available"));
    QVERIFY(client.mandatory());
    const QVariantMap authenticated = client.availableUpdate();
    QCOMPARE(authenticated.value("version").toString(), QStringLiteral("0.2.0"));

    // The feed now serves the same row unsigned.
    QVERIFY(writeRawFeed(dir.path(), QStringLiteral("/api/releases/client"),
                         feedRow("0.2.0", QString::fromLatin1(kSetupUrl), QString(),
                                 QString::fromLatin1(kAbcSha256), QStringLiteral("null"))));
    finished.clear();
    client.checkForUpdates();
    QVERIFY(finished.wait(5000));

    QCOMPARE(client.state(), QStringLiteral("failed"));
    QCOMPARE(client.availableUpdate(), authenticated);
    QVERIFY(client.mandatory());
    QVERIFY(!client.readyToInstall());
}

void TstUpdateFeed::aTamperedFeedRowWithoutAnOfferStaysIdle()
{
    QTemporaryDir dir; QVERIFY(dir.isValid());
    QVERIFY(writeRawFeed(dir.path(), QStringLiteral("/api/releases/client"),
                         feedRow("0.2.0", QString::fromLatin1(kSetupUrl), QString(),
                                 QString::fromLatin1(kAbcSha256), QStringLiteral("null"))));
    UpdateFeedClient client; client.setReleasePublicKeyForTesting(testReleasePublicKey());
    client.setBaseUrl(QUrl::fromLocalFile(dir.path()).toString());
    client.setInstalledVersion("0.1.0");
    QSignalSpy finished(&client, &UpdateFeedClient::checkFinished);
    client.checkForUpdates();
    QVERIFY(finished.wait(5000));
    QCOMPARE(client.state(), QStringLiteral("idle"));
    QVERIFY(client.availableUpdate().isEmpty());
    QVERIFY(!client.mandatory());
}

void TstUpdateFeed::aRefusedFeedRowDoesNotSpendTheRetryBudget()
{
    QTemporaryDir dir; QVERIFY(dir.isValid());
    const QString base = writeLocalFeed(dir.path(), QString::fromLatin1(kSetupUrl), "0.1.0");
    UpdateFeedClient client; client.setReleasePublicKeyForTesting(testReleasePublicKey());
    client.setBaseUrl(base); client.setInstalledVersion("0.1.0");
    int exits = 0;
    useFake(client, &exits);
    QSignalSpy finished(&client, &UpdateFeedClient::checkFinished);
    client.checkForUpdates();
    QVERIFY(finished.wait(5000));
    QCOMPARE(client.state(), QStringLiteral("available"));
    QCOMPARE(client.retryState().attemptsFailed, 0);

    QVERIFY(writeRawFeed(dir.path(), QStringLiteral("/api/releases/client"),
                         feedRow("0.2.0", QString::fromLatin1(kSetupUrl), QString(),
                                 QString::fromLatin1(kAbcSha256), QStringLiteral("null"))));
    finished.clear();
    client.checkForUpdates();
    QVERIFY(finished.wait(5000));
    QCOMPARE(client.state(), QStringLiteral("failed"));
    // ADR-0077 item 3: a feed that cannot be verified is not an install failure; the automatic
    // budget is spent by installs, not by reads.
    QCOMPARE(client.retryState().attemptsFailed, 0);
    QVERIFY(client.retryState().lastClass.isEmpty());
}

void TstUpdateFeed::stagedPackageMatchesOnlyTheSignedBytes()
{
    QTemporaryDir dir; QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("RentaPC-0.2.0-full.nupkg"));
    QFile file(path); QVERIFY(file.open(QIODevice::WriteOnly));
    file.write("abc"); file.close();

    QString actual;
    QVERIFY(VelopackUpdater::packageMatchesSignedDigest(path, QString::fromLatin1(kAbcSha256), &actual));
    QCOMPARE(actual.toLower(), QString::fromLatin1(kAbcSha256));

    // One changed byte is a different package.
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
    file.write("abd"); file.close();
    actual.clear();
    QVERIFY(!VelopackUpdater::packageMatchesSignedDigest(path, QString::fromLatin1(kAbcSha256), &actual));
    QVERIFY(!actual.isEmpty());
    QVERIFY(actual.compare(QString::fromLatin1(kAbcSha256), Qt::CaseInsensitive) != 0);

    QVERIFY(!VelopackUpdater::packageMatchesSignedDigest(dir.filePath(QStringLiteral("missing.nupkg")),
                                                         QString::fromLatin1(kAbcSha256), nullptr));
}

void TstUpdateFeed::onlyAPlainPackageFileNameIsAccepted()
{
    QVERIFY(VelopackUpdater::isPlainPackageFileName(QStringLiteral("RentaPC-0.2.0-full.nupkg")));
    QVERIFY(!VelopackUpdater::isPlainPackageFileName(QString()));
    QVERIFY(!VelopackUpdater::isPlainPackageFileName(QStringLiteral("../RentaPC-0.2.0-full.nupkg")));
    QVERIFY(!VelopackUpdater::isPlainPackageFileName(QStringLiteral("sub/RentaPC-0.2.0-full.nupkg")));
    QVERIFY(!VelopackUpdater::isPlainPackageFileName(QStringLiteral("C:\\RentaPC-0.2.0-full.nupkg")));
    QVERIFY(!VelopackUpdater::isPlainPackageFileName(QStringLiteral("RentaPC-0.2.0-full.exe")));
}

void TstUpdateFeed::aStagingCleanupNeverFollowsAJunction()
{
#ifdef Q_OS_WIN
    // CR-01 (round 3): a junction is a directory to Qt, so removeRecursively would walk into its
    // target. The cleanup must remove the link itself and never touch what it points at.
    QTemporaryDir outside; QVERIFY(outside.isValid());
    QFile sentinel(outside.filePath(QStringLiteral("sentinel.txt")));
    QVERIFY(sentinel.open(QIODevice::WriteOnly));
    QCOMPARE(sentinel.write("keep"), qint64(4));
    sentinel.close();

    QTemporaryDir dir; QVERIFY(dir.isValid());
    const QString staging =
        dir.filePath(QStringLiteral("rentapc-update-33333333-3333-4333-8333-333333333333"));
    QVERIFY(QDir().mkpath(staging + QStringLiteral("/packages")));
    QFile payload(staging + QStringLiteral("/packages/RentaPC-0.2.0-full.nupkg"));
    QVERIFY(payload.open(QIODevice::WriteOnly));
    payload.write("abc");
    payload.close();
    const QString link = staging + QStringLiteral("/packages/outside");
    QProcess mklink;
    mklink.start(QStringLiteral("cmd"),
                 {QStringLiteral("/c"), QStringLiteral("mklink"), QStringLiteral("/J"),
                  QDir::toNativeSeparators(link), QDir::toNativeSeparators(outside.path())});
    QVERIFY(mklink.waitForFinished(10000));
    QCOMPARE(mklink.exitCode(), 0);
    QVERIFY(QFileInfo(link).isJunction());

    QVERIFY(VelopackUpdater::removeStagingFolder(staging));

    QVERIFY(!QFileInfo::exists(staging));
    QVERIFY(QFile::exists(outside.filePath(QStringLiteral("sentinel.txt"))));
    QVERIFY(QDir(outside.path()).exists());
#endif
}

void TstUpdateFeed::removingAStagingFolderLeavesNothing()
{
    QTemporaryDir dir; QVERIFY(dir.isValid());
    const QString staging = dir.filePath(QStringLiteral("rentapc-update-22222222-2222-4222-8222-222222222222"));
    QVERIFY(QDir().mkpath(staging + QStringLiteral("/packages")));
    QFile payload(staging + QStringLiteral("/packages/RentaPC-0.2.0-full.nupkg"));
    QVERIFY(payload.open(QIODevice::WriteOnly));
    payload.write("abc");
    payload.close();

    QVERIFY(VelopackUpdater::removeStagingFolder(staging));
    QVERIFY(!QFileInfo::exists(staging));
    // Absent and empty paths are nothing left to remove, not a failure.
    QVERIFY(VelopackUpdater::removeStagingFolder(staging));
    QVERIFY(VelopackUpdater::removeStagingFolder(QString()));
}

void TstUpdateFeed::aSecondStagingAttemptDropsTheFirstStagingFolder()
{
    // WR-01 (round 3): the cleanup a second download runs must be exercised through the function
    // the applier calls, not through a copy of the idea.
    QTemporaryDir dir; QVERIFY(dir.isValid());
    const QString first =
        dir.filePath(QStringLiteral("rentapc-update-44444444-4444-4444-8444-444444444444"));
    QVERIFY(QDir().mkpath(first + QStringLiteral("/packages")));
    QFile payload(first + QStringLiteral("/packages/RentaPC-0.2.0-full.nupkg"));
    QVERIFY(payload.open(QIODevice::WriteOnly));
    payload.write("abc");
    payload.close();
    QString current = first;
    QStringList pending;
    QString error;

    QVERIFY(VelopackUpdater::startStagingAttempt(false, &current, &pending, &error));
    QVERIFY(error.isEmpty());
    QVERIFY(current.isEmpty());
    QVERIFY(pending.isEmpty());
    QVERIFY(!QFileInfo::exists(first));
}

void TstUpdateFeed::aSecondStagingAttemptKeepsAFolderItCouldNotRemove()
{
    // WR-02 (round 3): a failed removal keeps the path so a later attempt can retry; the path is
    // cleared only when the folder is actually gone.
    QTemporaryDir dir; QVERIFY(dir.isValid());
    const QString first =
        dir.filePath(QStringLiteral("rentapc-update-55555555-5555-4555-8555-555555555555"));
    QVERIFY(QDir().mkpath(first + QStringLiteral("/packages")));
    QFile locked(first + QStringLiteral("/packages/RentaPC-0.2.0-full.nupkg"));
    QVERIFY(locked.open(QIODevice::WriteOnly));
    QCOMPARE(locked.write("abc"), qint64(3));
    // An open handle without FILE_SHARE_DELETE keeps the file, and therefore the folder, from being
    // removed.
    QString current = first;
    QStringList pending;
    QString error;

    QVERIFY(VelopackUpdater::startStagingAttempt(false, &current, &pending, &error));
    QVERIFY(current.isEmpty());
    QCOMPARE(pending.size(), 1);
    QCOMPARE(pending.first(), first);
    QVERIFY(QFileInfo::exists(first));

    locked.close();
    QVERIFY(VelopackUpdater::startStagingAttempt(false, &current, &pending, &error));
    QVERIFY(pending.isEmpty());
    QVERIFY(!QFileInfo::exists(first));
}

void TstUpdateFeed::aHandedOffStagingAttemptIsRefused()
{
    // CR-02 (round 3): once Update.exe has been handed the package, no later attempt may remove
    // the folder under it.
    QTemporaryDir dir; QVERIFY(dir.isValid());
    const QString first =
        dir.filePath(QStringLiteral("rentapc-update-66666666-6666-4666-8666-666666666666"));
    QVERIFY(QDir().mkpath(first + QStringLiteral("/packages")));
    QFile payload(first + QStringLiteral("/packages/RentaPC-0.2.0-full.nupkg"));
    QVERIFY(payload.open(QIODevice::WriteOnly));
    payload.write("abc");
    payload.close();
    QString current = first;
    QStringList pending;
    QString error;

    QVERIFY(!VelopackUpdater::startStagingAttempt(true, &current, &pending, &error));
    QVERIFY(!error.isEmpty());
    QCOMPARE(current, first);
    QVERIFY(pending.isEmpty());
    QVERIFY(QFileInfo::exists(first));
}

void TstUpdateFeed::aStagingFolderBeyondMaxPathIsRemoved()
{
#ifdef Q_OS_WIN
    // WR-03 (round 4): Qt creates the staging tree with extended-length support, so the native
    // remover must use the same \\?\ form or a deep stage can never be removed and every retry
    // keeps it.
    QTemporaryDir dir; QVERIFY(dir.isValid());
    QString deep = dir.path();
    for (int i = 0; i < 10; ++i)
        deep += QStringLiteral("/staged-package-segment-%1").arg(i);
    QVERIFY2(deep.length() > 260, "the fixture must be longer than MAX_PATH");
    QVERIFY(QDir().mkpath(deep));
    QFile payload(deep + QStringLiteral("/RentaPC-0.2.0-full.nupkg"));
    QVERIFY(payload.open(QIODevice::WriteOnly));
    payload.write("abc");
    payload.close();

    QVERIFY(VelopackUpdater::removeStagingFolder(deep));
    QVERIFY(!QFileInfo::exists(deep));
#endif
}

void TstUpdateFeed::anAbsentStagingFolderCountsAsRemoved()
{
    // WR-03 (round 4): an absent path is nothing to remove and must report success from that
    // failing call's own error, before any later call can replace it. A real failure keeps the
    // path for retry; aSecondStagingAttemptKeepsAFolderItCouldNotRemove pins that row.
    QTemporaryDir dir; QVERIFY(dir.isValid());
    const QString absent =
        dir.filePath(QStringLiteral("rentapc-update-77777777-7777-4777-8777-777777777777"));
    QString current = absent;
    QStringList pending;
    QString error;

    QVERIFY(VelopackUpdater::startStagingAttempt(false, &current, &pending, &error));
    QVERIFY(error.isEmpty());
    QVERIFY(current.isEmpty());
    QVERIFY(pending.isEmpty());
    QVERIFY(VelopackUpdater::removeStagingFolder(absent));
}

void TstUpdateFeed::aRecordedHandedOffStagingFolderIsRemovedOnTheNextStart()
{
    // WR-02 (round 4) and CR-01 (round 6): the hand-off record is one value, "<uuid>|<version>",
    // and the next start removes exactly that staging folder once the recorded version runs. The
    // record clears only when the folder is gone, so a folder the updater still holds is retried.
    QTemporaryDir dir; QVERIFY(dir.isValid());
    QSettings settings(dir.filePath(QStringLiteral("handoff.ini")), QSettings::IniFormat);

    const QString firstUuid = QStringLiteral("88888888-8888-4888-8888-888888888888");
    const QString first = dir.filePath(QStringLiteral("rentapc-update-") + firstUuid);
    QVERIFY(QDir().mkpath(first + QStringLiteral("/packages")));
    QFile payload(first + QStringLiteral("/packages/RentaPC-0.2.0-full.nupkg"));
    QVERIFY(payload.open(QIODevice::WriteOnly));
    payload.write("abc");
    payload.close();
    settings.setValue(VelopackUpdater::handedOffStagingRecordKey(),
                      firstUuid + QStringLiteral("|0.1.40"));
    settings.sync();

    QVERIFY(VelopackUpdater::cleanHandedOffStaging(&settings, dir.path(),
                                                   QStringLiteral("0.1.40")));
    QVERIFY(!QFileInfo::exists(first));
    QVERIFY(!settings.contains(VelopackUpdater::handedOffStagingRecordKey()));

    const QString secondUuid = QStringLiteral("99999999-9999-4999-8999-999999999999");
    const QString second = dir.filePath(QStringLiteral("rentapc-update-") + secondUuid);
    QVERIFY(QDir().mkpath(second + QStringLiteral("/packages")));
    QFile locked(second + QStringLiteral("/packages/RentaPC-0.2.0-full.nupkg"));
    QVERIFY(locked.open(QIODevice::WriteOnly));
    QCOMPARE(locked.write("abc"), qint64(3));
    settings.setValue(VelopackUpdater::handedOffStagingRecordKey(),
                      secondUuid + QStringLiteral("|0.1.40"));
    settings.sync();

    // A handle without delete sharing stands in for an updater still using the package.
    QVERIFY(!VelopackUpdater::cleanHandedOffStaging(&settings, dir.path(),
                                                    QStringLiteral("0.1.40")));
    QCOMPARE(settings.value(VelopackUpdater::handedOffStagingRecordKey()).toString(),
             secondUuid + QStringLiteral("|0.1.40"));
    QVERIFY(QFileInfo::exists(second));

    locked.close();
    QVERIFY(VelopackUpdater::cleanHandedOffStaging(&settings, dir.path(),
                                                   QStringLiteral("0.1.40")));
    QVERIFY(!QFileInfo::exists(second));
    QVERIFY(!settings.contains(VelopackUpdater::handedOffStagingRecordKey()));

    // Nothing recorded is nothing to remove.
    QVERIFY(VelopackUpdater::cleanHandedOffStaging(&settings, dir.path(),
                                                   QStringLiteral("0.1.40")));
}

void TstUpdateFeed::aRecordedHandOffForANewerVersionIsKept()
{
    // CR-01 (round 6): the record can belong to an update that has not applied yet. A launch of the
    // old version (the stream, pair and quit subcommands skip the instance guard) must not delete
    // the package Update.exe is still waiting to read.
    QTemporaryDir dir; QVERIFY(dir.isValid());
    QSettings settings(dir.filePath(QStringLiteral("handoff.ini")), QSettings::IniFormat);
    const QString uuid = QStringLiteral("aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa");
    const QString folder = dir.filePath(QStringLiteral("rentapc-update-") + uuid);
    QVERIFY(QDir().mkpath(folder + QStringLiteral("/packages")));
    settings.setValue(VelopackUpdater::handedOffStagingRecordKey(),
                      uuid + QStringLiteral("|9.9.9"));
    settings.sync();

    QVERIFY(VelopackUpdater::cleanHandedOffStaging(&settings, dir.path(),
                                                   QStringLiteral("0.1.40")));
    QVERIFY2(QFileInfo::exists(folder), "a stage for a version that has not applied must be kept");
    QVERIFY(settings.contains(VelopackUpdater::handedOffStagingRecordKey()));

    VelopackUpdater::removeStagingFolder(folder);
}

void TstUpdateFeed::aRecordedPathOutsideTheStagingRootIsClearedWithoutDeleting()
{
    // CR-02 (round 6): the record is only ever a UUID; the delete target is built under the
    // staging root. An identically named folder outside the root is never touched.
    QTemporaryDir staging; QVERIFY(staging.isValid());
    QTemporaryDir outside; QVERIFY(outside.isValid());
    const QString uuid = QStringLiteral("bbbbbbbb-bbbb-4bbb-8bbb-bbbbbbbbbbbb");
    const QString outsideFolder = outside.filePath(QStringLiteral("rentapc-update-") + uuid);
    QVERIFY(QDir().mkpath(outsideFolder));
    const QString sentinel = outsideFolder + QStringLiteral("/sentinel.txt");
    QFile file(sentinel);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write("keep");
    file.close();

    QSettings settings(staging.filePath(QStringLiteral("handoff.ini")), QSettings::IniFormat);
    settings.setValue(VelopackUpdater::handedOffStagingRecordKey(),
                      uuid + QStringLiteral("|0.1.40"));
    settings.sync();

    QVERIFY(VelopackUpdater::cleanHandedOffStaging(&settings, staging.path(),
                                                   QStringLiteral("0.1.40")));
    QVERIFY2(QFile::exists(sentinel),
             "a staging-shaped folder outside the staging root must not be deleted");
    QVERIFY(QFileInfo::exists(outsideFolder));
    QVERIFY(!settings.contains(VelopackUpdater::handedOffStagingRecordKey()));

    VelopackUpdater::removeStagingFolder(outside.path());
}

void TstUpdateFeed::aRecordWithExtraCharactersAfterItsUuidIsRejected()
{
    // CR-02 (round 6): QUuid::fromString accepts a valid prefix with trailing characters, so the
    // record must be an exact full UUID. A malformed record is cleared and deletes nothing.
    QTemporaryDir dir; QVERIFY(dir.isValid());
    QSettings settings(dir.filePath(QStringLiteral("handoff.ini")), QSettings::IniFormat);
    const QString uuid = QStringLiteral("cccccccc-cccc-4ccc-8ccc-cccccccccccc");
    const QString folder = dir.filePath(QStringLiteral("rentapc-update-") + uuid);
    QVERIFY(QDir().mkpath(folder));
    const QString sentinel = folder + QStringLiteral("/sentinel.txt");
    QFile file(sentinel);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write("keep");
    file.close();
    settings.setValue(VelopackUpdater::handedOffStagingRecordKey(),
                      uuid + QStringLiteral("-extra|0.1.40"));
    settings.sync();

    QVERIFY(VelopackUpdater::cleanHandedOffStaging(&settings, dir.path(),
                                                   QStringLiteral("0.1.40")));
    QVERIFY2(QFile::exists(sentinel), "a record with extra characters must delete nothing");
    QVERIFY(QFileInfo::exists(folder));
    QVERIFY(!settings.contains(VelopackUpdater::handedOffStagingRecordKey()));

    VelopackUpdater::removeStagingFolder(folder);
}

void TstUpdateFeed::downloadUsesTheStagingGateAndRecordsTheHandOff()
{
#ifdef FORK_ROOT
    // WR-01/IN-02 (round 4): the suite builds without SEATHUB_VELOPACK, so the real applier is
    // not in this binary. This pin is deliberately narrow: it guards the two production lines a
    // future edit could drop with every other test still green.
    QFile source(QStringLiteral(FORK_ROOT "/app/seathub/velopack_updater.cpp"));
    QVERIFY2(source.open(QIODevice::ReadOnly), "the applier source must be readable");
    const QString text = QString::fromUtf8(source.readAll());

    const int download = text.indexOf(QStringLiteral("bool download("));
    QVERIFY(download >= 0);
    const int gate = text.indexOf(QStringLiteral("startStagingAttempt(m_handedOff"), download);
    const int release = text.indexOf(QStringLiteral("release();"), download);
    const int trusted = text.indexOf(QStringLiteral("isTrustedFeedFolder(folder, m_host)"), download);
    QVERIFY2(gate > download, "download() must begin with the staging-attempt gate");
    QVERIFY(release > gate);
    QVERIFY(trusted > gate);

    const int apply = text.indexOf(QStringLiteral("bool applyAfterExit"), download);
    QVERIFY(apply >= 0);
    const int handedOff = text.indexOf(QStringLiteral("m_handedOff = true;"), apply);
    const int recorded = text.indexOf(QStringLiteral("handedOffStagingRecordKey()"), apply);
    QVERIFY2(handedOff > apply, "a successful hand-off must set m_handedOff");
    QVERIFY2(recorded > handedOff,
             "a successful hand-off must write one staging record after m_handedOff");
    QVERIFY2(!text.contains(QStringLiteral("handedOffStagingPathKey")),
             "the two-key hand-off record must not return");
    QVERIFY2(!text.contains(QStringLiteral("handedOffStagingVersionKey")),
             "the two-key hand-off record must not return");
    QVERIFY2(text.contains(QStringLiteral("QSettings::NativeFormat")),
             "the hand-off record must use native per-user settings");
    QVERIFY2(text.contains(QStringLiteral("setFallbacksEnabled(false)")),
             "the hand-off record must not read portable settings fallbacks");
#endif
}

void TstUpdateFeed::updatesAreBlockedDuringAStream()
{
    UpdateFeedClient client; client.setReleasePublicKeyForTesting(testReleasePublicKey());
    client.setBaseUrl(QStringLiteral("http://127.0.0.1:1"));
    int exits = 0;
    const auto applier = useFake(client, &exits);
    QVERIFY(!client.blockedBySession());

    // Pitfall 8 / T-03-17: no check, no download, no install while a session is running.
    client.setStreamingActive(true);
    QVERIFY(client.blockedBySession());
    QCOMPARE(client.checkForUpdates(), false);

    // Refused while the session runs, before any offer or download is looked at.
    QVERIFY(!client.downloadUpdate());
    QVERIFY(!client.installDownloaded());
    QCOMPARE(applier->downloads.load(), 0); QCOMPARE(applier->applies.load(), 0); QCOMPARE(exits, 0);

    // D-41: when the session ends the offer is looked for again. The address here is a closed
    // local port, so this exercises the failure path through the one error shape (D-51) without
    // calling the real feed.
    client.setStreamingActive(false);
    client.sessionFinished();
    QTRY_VERIFY(client.state() == QStringLiteral("failed"));
    QVERIFY2(client.failure().value(QStringLiteral("reference")).toString().isEmpty(),
             "an unreachable feed is the client's own observation, so there is no code to show");
    QVERIFY(!client.readyToInstall());
}

void TstUpdateFeed::forcedUpdateModalBlocksInteraction()
{
    const QString qmlPath = guiDir() + QStringLiteral("/ForcedUpdateModal.qml");
    QVERIFY2(QFile::exists(qmlPath), qPrintable(QStringLiteral("missing ") + qmlPath));

    QQuickStyle::setStyle(QStringLiteral("Basic"));

    QQmlEngine engine;
    qmlRegisterSingletonType(QUrl::fromLocalFile(guiDir() + QStringLiteral("/Tokens.qml")),
                             "SeatHub.Tokens", 1, 0, "Tokens");
    qmlRegisterSingletonType(QUrl::fromLocalFile(guiDir() + QStringLiteral("/Metrics.qml")),
                             "SeatHub.Tokens", 1, 0, "Metrics");
    qmlRegisterSingletonType(QUrl::fromLocalFile(guiDir() + QStringLiteral("/Look.qml")),
                             "SeatHub.Tokens", 1, 0, "Look");

    QQmlComponent component(&engine, QUrl::fromLocalFile(qmlPath));
    QScopedPointer<QObject> root(component.create());
    if (!root) {
        QFAIL(qPrintable(component.errorString()));
    }
    QVERIFY(hostItem(root.data()) != nullptr);

    FakeUpdates updates;
    QVariantMap offer;
    offer.insert(QStringLiteral("version"), QStringLiteral("0.2.0"));
    offer.insert(QStringLiteral("url"), QStringLiteral("https://example.invalid/a.exe"));
    offer.insert(QStringLiteral("sha256"), QStringLiteral("ba7816bf"));
    offer.insert(QStringLiteral("notes"), QStringLiteral("Fixes the settings page."));
    offer.insert(QStringLiteral("rollback"), false);
    updates.setAvailableUpdate(offer);
    updates.setState(QStringLiteral("available"));

    QVERIFY(root->setProperty("updates", QVariant::fromValue(static_cast<QObject*>(&updates))));

    // Test 4: visible, and blocking.
    QVERIFY2(root->property("visible").toBool(), qPrintable(
        QStringLiteral("the modal must be up when the feed offers a build: hasOffer=")
        + root->property("hasOffer").toString()
        + QStringLiteral(" offeredVersion=") + root->property("offeredVersion").toString()
        + QStringLiteral(" shown=") + root->property("shown").toString()
        + QStringLiteral(" busy=") + root->property("busy").toString()
        + QStringLiteral(" cppBlocked=") + (updates.blockedBySession() ? QStringLiteral("true") : QStringLiteral("false"))
        + QStringLiteral(" cppState=") + updates.state()
        + QStringLiteral(" w=") + root->property("width").toString()
        + QStringLiteral(" h=") + root->property("height").toString()));

    // Something covers the whole page and swallows every pointer event aimed at it.
    bool sawBlocker = false;
    for (QObject* child : root->children()) {
        if (child->inherits("QQuickMouseArea")
            && child->property("acceptedButtons").toInt() == static_cast<int>(Qt::AllButtons)) {
            sawBlocker = true;
            break;
        }
    }
    QVERIFY2(sawBlocker, "the modal must swallow pointer input aimed at the page behind it");

    // Exactly one action, and it is the update (D-41): no second way out.
    QList<QObject*> buttons;
    const std::function<void(QObject*)> collect = [&](QObject* node) {
        for (QObject* child : node->children()) {
            if (child->inherits("QQuickButton")) {
                buttons.append(child);
            }
            collect(child);
        }
    };
    collect(root.data());
    QCOMPARE(buttons.size(), 1);
    // 10-08: the one button of the available state is copy.md P-180's `Download and install`
    // (was `Update`).
    QCOMPARE(buttons.first()->property("text").toString(), QStringLiteral("Download and install"));

    const int downloadsBefore = updates.downloads();
    QMetaObject::invokeMethod(buttons.first(), "clicked");
    QCOMPARE(updates.downloads(), downloadsBefore + 1);
}

void TstUpdateFeed::forcedUpdateModalIsNotShownDuringAStream()
{
    QQmlEngine engine;
    qmlRegisterSingletonType(QUrl::fromLocalFile(guiDir() + QStringLiteral("/Tokens.qml")),
                             "SeatHub.Tokens", 1, 0, "Tokens");
    qmlRegisterSingletonType(QUrl::fromLocalFile(guiDir() + QStringLiteral("/Metrics.qml")),
                             "SeatHub.Tokens", 1, 0, "Metrics");
    qmlRegisterSingletonType(QUrl::fromLocalFile(guiDir() + QStringLiteral("/Look.qml")),
                             "SeatHub.Tokens", 1, 0, "Look");

    QQmlComponent component(&engine, QUrl::fromLocalFile(guiDir() + QStringLiteral("/ForcedUpdateModal.qml")));
    QScopedPointer<QObject> root(component.create());
    if (!root) {
        QFAIL(qPrintable(component.errorString()));
    }
    QVERIFY(hostItem(root.data()) != nullptr);

    FakeUpdates updates;
    QVariantMap offer;
    offer.insert(QStringLiteral("version"), QStringLiteral("0.2.0"));
    offer.insert(QStringLiteral("url"), QStringLiteral("https://example.invalid/a.exe"));
    offer.insert(QStringLiteral("sha256"), QStringLiteral("ba7816bf"));
    updates.setAvailableUpdate(offer);
    updates.setState(QStringLiteral("available"));

    QVERIFY(root->setProperty("updates", QVariant::fromValue(static_cast<QObject*>(&updates))));
    QVERIFY2(root->property("visible").toBool(), qPrintable(
        QStringLiteral("the modal must be up when the feed offers a build: hasOffer=")
        + root->property("hasOffer").toString()
        + QStringLiteral(" offeredVersion=") + root->property("offeredVersion").toString()));

    // Test 5: a release that arrives mid-session is not shown mid-session (Pitfall 8).
    updates.setBlockedBySession(true);
    QCOMPARE(root->property("visible").toBool(), false);

    // Once the session ends the offer comes back.
    updates.setBlockedBySession(false);
    QCOMPARE(root->property("visible").toBool(), true);

    // Nothing to offer means nothing on screen, whatever the state says.
    updates.setAvailableUpdate(QVariantMap());
    QCOMPARE(root->property("visible").toBool(), false);
}



void TstUpdateFeed::forcedUpdateModalOnlySaysStartingWhileTheInstallerIsLaunched()
{
    QQmlEngine engine;
    qmlRegisterSingletonType(QUrl::fromLocalFile(guiDir() + QStringLiteral("/Tokens.qml")),
                             "SeatHub.Tokens", 1, 0, "Tokens");
    qmlRegisterSingletonType(QUrl::fromLocalFile(guiDir() + QStringLiteral("/Metrics.qml")),
                             "SeatHub.Tokens", 1, 0, "Metrics");
    qmlRegisterSingletonType(QUrl::fromLocalFile(guiDir() + QStringLiteral("/Look.qml")),
                             "SeatHub.Tokens", 1, 0, "Look");

    QQmlComponent component(&engine, QUrl::fromLocalFile(guiDir() + QStringLiteral("/ForcedUpdateModal.qml")));
    QScopedPointer<QObject> root(component.create());
    if (!root) {
        QFAIL(qPrintable(component.errorString()));
    }
    QVERIFY(hostItem(root.data()) != nullptr);

    FakeUpdates updates;
    QVariantMap offer;
    offer.insert(QStringLiteral("version"), QStringLiteral("0.2.0"));
    offer.insert(QStringLiteral("url"), QStringLiteral("https://example.invalid/a.exe"));
    offer.insert(QStringLiteral("sha256"), QString::fromLatin1(kAbcSha256));
    updates.setAvailableUpdate(offer);
    updates.setState(QStringLiteral("downloading"));
    QVERIFY(root->setProperty("updates", QVariant::fromValue(static_cast<QObject*>(&updates))));
    QVERIFY(root->property("visible").toBool());

    // 10-08: while downloading, verifying, ready or installing the window shows no button at
    // all (10-UI-SPEC.md U1): the one press was already given and the client carries the
    // download on by itself (D-41).
    const auto buttonCount = [&]() {
        int count = 0;
        for (QObject* node : root->findChildren<QObject*>()) {
            QQuickItem* button = qobject_cast<QQuickItem*>(node);
            if (node->inherits("QQuickButton") && button != nullptr && button->isVisible()) {
                ++count;
            }
        }
        return count;
    };
    QCOMPARE(buttonCount(), 0);

    const QString starting = QStringLiteral("Starting the installer") + QChar(0x2026);
    // 10-08: the installer failure sentence is copy.md P-186.
    const QString launchFailed = QStringLiteral("The installer couldn't start, so try again.");

    // Verified, not yet launched: the copy may not claim a launch that has not been attempted.
    updates.setProgress(100);
    updates.setState(QStringLiteral("ready"));
    QVERIFY2(!visibleTexts(root.data()).contains(starting),
             qPrintable(QStringLiteral("state ready shows: ") + visibleTexts(root.data()).join(QStringLiteral(" | "))));
    QCOMPARE(buttonCount(), 0);

    // The launch is under way: now, and only now, the copy says so, and there is nothing to press.
    updates.setState(QStringLiteral("installing"));
    QVERIFY2(visibleTexts(root.data()).contains(starting),
             qPrintable(QStringLiteral("state installing shows: ") + visibleTexts(root.data()).join(QStringLiteral(" | "))));
    QCOMPARE(root->property("busy").toBool(), true);
    QCOMPARE(buttonCount(), 0);

    // The launch failed (a declined UAC prompt): the reason is on screen, the false "starting"
    // line is gone, and Try again retries the launch of the package already verified on disk.
    QVariantMap failure;
    failure.insert(QStringLiteral("kind"), QStringLiteral("local"));
    failure.insert(QStringLiteral("error"), launchFailed);
    failure.insert(QStringLiteral("reference"), QString());
    updates.setFailure(failure);
    updates.setReadyToInstall(true);
    updates.setState(QStringLiteral("failed"));
    QVERIFY(!visibleTexts(root.data()).contains(starting));
    QVERIFY(visibleTexts(root.data()).contains(launchFailed));
    QCOMPARE(root->property("busy").toBool(), false);
    QTRY_VERIFY(root->findChild<QObject*>("downloadAction") != nullptr);
    QObject* action = root->findChild<QObject*>("updateAction");
    QVERIFY(action);
    QCOMPARE(action->property("enabled").toBool(), true);
    QCOMPARE(action->property("text").toString(), QStringLiteral("Try again"));

    const int downloadsBefore = updates.downloads();
    const int installsBefore = updates.installs();
    QMetaObject::invokeMethod(action, "clicked");
    QCOMPARE(updates.installs(), installsBefore + 1);
    QCOMPARE(updates.downloads(), downloadsBefore);

    // With no verified package on disk (a failed download or checksum), Try again downloads again.
    updates.setReadyToInstall(false);
    QMetaObject::invokeMethod(action, "clicked");
    QCOMPARE(updates.downloads(), downloadsBefore + 1);
    QCOMPARE(updates.installs(), installsBefore + 1);
}

void TstUpdateFeed::theUpdateWindowSaysTheDrawnWords()
{
    // Exact authority: docs/spec/copy.md "Update window" (P-173..P-180), 10-UI-SPEC.md U1.
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    qmlRegisterSingletonType(QUrl::fromLocalFile(guiDir() + QStringLiteral("/Tokens.qml")),
                             "SeatHub.Tokens", 1, 0, "Tokens");
    qmlRegisterSingletonType(QUrl::fromLocalFile(guiDir() + QStringLiteral("/Metrics.qml")),
                             "SeatHub.Tokens", 1, 0, "Metrics");
    qmlRegisterSingletonType(QUrl::fromLocalFile(guiDir() + QStringLiteral("/Look.qml")),
                             "SeatHub.Tokens", 1, 0, "Look");

    QQmlComponent component(&engine, QUrl::fromLocalFile(guiDir() + QStringLiteral("/ForcedUpdateModal.qml")));
    QScopedPointer<QObject> root(component.create());
    if (!root) {
        QFAIL(qPrintable(component.errorString()));
    }
    QVERIFY(hostItem(root.data()) != nullptr);

    FakeUpdates updates;
    QVariantMap offer;
    offer.insert(QStringLiteral("version"), QStringLiteral("0.2.0"));
    offer.insert(QStringLiteral("url"), QStringLiteral("https://example.invalid/a.exe"));
    offer.insert(QStringLiteral("sha256"), QString::fromLatin1(kAbcSha256));
    updates.setAvailableUpdate(offer);
    updates.setState(QStringLiteral("available"));
    QVERIFY(root->setProperty("updates", QVariant::fromValue(static_cast<QObject*>(&updates))));

    const auto shows = [&](const QString& text) { return visibleTexts(root.data()).contains(text); };
    const auto buttonTexts = [&]() {
        QStringList texts;
        for (QObject* node : root->findChildren<QObject*>()) {
            QQuickItem* button = qobject_cast<QQuickItem*>(node);
            if (node->inherits("QQuickButton") && button != nullptr && button->isVisible()) {
                texts.append(node->property("text").toString());
            }
        }
        return texts;
    };
    QObject* title = root->findChild<QObject*>("updateTitle");
    QVERIFY(title);
    QObject* badge = root->findChild<QObject*>("updateBadgeText");
    QVERIFY(badge);
    QObject* bar = root->findChild<QObject*>("updateBar");
    QVERIFY(bar);

    // Badge P-173 and title P-174 in every state.
    QCOMPARE(badge->property("text").toString(), QStringLiteral("Update required"));
    QCOMPARE(title->property("text").toString(), QStringLiteral("Update RentaPC to continue"));

    // available: P-175 and the one button Download and install.
    QVERIFY(shows(QStringLiteral("Version 0.2.0 is required before starting a new session. RentaPC will close while the installer runs.")));
    QCOMPARE(buttonTexts(), QStringList{"Download and install"});
    QObject* updateAction = root->findChild<QObject*>("updateAction");
    QVERIFY(updateAction);
    QCOMPARE(updateAction->property("text").toString(), QStringLiteral("Download and install"));
    QVERIFY(!root->findChild<QObject*>("downloadAction"));
    QVERIFY(!bar->property("visible").toBool());

    // downloading at 40: P-179, the 6 px bar, no buttons.
    updates.setProgress(40);
    updates.setState(QStringLiteral("downloading"));
    QVERIFY(shows(QStringLiteral("Downloading: 40%")));
    QCOMPARE(buttonTexts(), QStringList{});
    QVERIFY(bar->property("visible").toBool());
    QCOMPARE(bar->property("height").toDouble(), 6.0);

    // verifying at 100 and ready: the checking sentence and the bar, no buttons.
    for (const char* state : {"verifying", "ready"}) {
        updates.setState(QString::fromLatin1(state));
        QVERIFY(shows(QStringLiteral("Checking the download: 100%")));
        QCOMPARE(buttonTexts(), QStringList{});
        QVERIFY(bar->property("visible").toBool());
    }

    // installing: P-179, no bar, no buttons.
    updates.setState(QStringLiteral("installing"));
    QVERIFY(shows(QStringLiteral("Starting the installer") + QChar(0x2026)));
    QCOMPARE(buttonTexts(), QStringList{});
    QVERIFY(!bar->property("visible").toBool());

    // failed: P-176 with the retry time, failure.error in Look.danger, the reference as a plain
    // line, primary Try again and ghost Download.
    updates.setNextAttemptText(QStringLiteral("in about 90 minutes"));
    const QString failureSentence = QStringLiteral("The update couldn't be installed, so download the new version from the RentaPC website.");
    QVariantMap failure;
    failure.insert(QStringLiteral("kind"), QStringLiteral("local"));
    failure.insert(QStringLiteral("error"), failureSentence);
    failure.insert(QStringLiteral("reference"), QStringLiteral("SUPPORT-REF"));
    updates.setFailure(failure);
    updates.setState(QStringLiteral("failed"));
    QVERIFY(shows(QStringLiteral("The update didn't finish, so try again. RentaPC will also try in about 90 minutes.")));
    QObject* errorText = root->findChild<QObject*>("updateFailure");
    QVERIFY(errorText);
    QCOMPARE(errorText->property("text").toString(), failureSentence);
    QCOMPARE(errorText->property("color").value<QColor>(), QColor(QStringLiteral("#ea4f4f")));
    QVERIFY(shows(QStringLiteral("SUPPORT-REF")));
    QTRY_VERIFY(root->findChild<QObject*>("downloadAction") != nullptr);
    QCOMPARE(buttonTexts(), (QStringList{QStringLiteral("Try again"), QStringLiteral("Download \u2197")}));
    QCOMPARE(root->findChild<QObject*>("updateAction")->property("text").toString(), QStringLiteral("Try again"));
    QCOMPARE(root->findChild<QObject*>("downloadAction")->property("text").toString(), QStringLiteral("Download \u2197"));
    QVERIFY(!bar->property("visible").toBool());

    // exhausted: P-177, primary Download (opens the page), ghost Try again; the failure stays
    // under its words while the state is failed.
    updates.setExhausted(true);
    QVERIFY(shows(QStringLiteral("RentaPC couldn't update itself, so download the new version and install it.")));
    QCOMPARE(buttonTexts(), (QStringList{QStringLiteral("Download \u2197"), QStringLiteral("Try again")}));
    QCOMPARE(root->findChild<QObject*>("downloadAction")->property("text").toString(), QStringLiteral("Download \u2197"));
    QCOMPARE(root->findChild<QObject*>("updateAction")->property("text").toString(), QStringLiteral("Try again"));
    QVERIFY(shows(failureSentence));
    QVERIFY(!bar->property("visible").toBool());

    const int opensBefore = updates.opens();
    QMetaObject::invokeMethod(root->findChild<QObject*>("downloadAction"), "clicked");
    QCOMPARE(updates.opens(), opensBefore + 1);
    const int downloadsBefore = updates.downloads();
    QMetaObject::invokeMethod(root->findChild<QObject*>("updateAction"), "clicked");
    QCOMPARE(updates.downloads(), downloadsBefore + 1);
}

void TstUpdateFeed::theWindowKeepsItsWordsWhileItChecks()
{
    // 10-08 Task 1: `checking` shows the words and buttons of the state it is in (exhausted wins
    // over available), with the buttons disabled and no bar; when the check ends the top button
    // takes the focus, and the root keeps it while no button can be pressed.
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    QQmlEngine engine;
    qmlRegisterSingletonType(QUrl::fromLocalFile(guiDir() + QStringLiteral("/Tokens.qml")),
                             "SeatHub.Tokens", 1, 0, "Tokens");
    qmlRegisterSingletonType(QUrl::fromLocalFile(guiDir() + QStringLiteral("/Metrics.qml")),
                             "SeatHub.Tokens", 1, 0, "Metrics");
    qmlRegisterSingletonType(QUrl::fromLocalFile(guiDir() + QStringLiteral("/Look.qml")),
                             "SeatHub.Tokens", 1, 0, "Look");

    QQmlComponent component(&engine, QUrl::fromLocalFile(guiDir() + QStringLiteral("/ForcedUpdateModal.qml")));
    QScopedPointer<QObject> modal(component.create());
    if (!modal) {
        QFAIL(qPrintable(component.errorString()));
    }
    auto* item = qobject_cast<QQuickItem*>(modal.data());
    QVERIFY(item);

    FakeUpdates updates;
    QVariantMap offer;
    offer.insert(QStringLiteral("version"), QStringLiteral("0.2.0"));
    offer.insert(QStringLiteral("url"), QStringLiteral("https://example.invalid/a.exe"));
    offer.insert(QStringLiteral("sha256"), QString::fromLatin1(kAbcSha256));
    updates.setAvailableUpdate(offer);
    updates.setState(QStringLiteral("checking"));

    QQuickWindow window;
    window.resize(960, 640);
    item->setParentItem(window.contentItem());
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    window.requestActivate();
    QVERIFY(QTest::qWaitForWindowActive(&window));
    QVERIFY(modal->setProperty("updates", QVariant::fromValue(static_cast<QObject*>(&updates))));

    const auto shows = [&](const QString& text) { return visibleTexts(modal.data()).contains(text); };
    const auto buttonTexts = [&]() {
        QStringList texts;
        for (QObject* node : modal->findChildren<QObject*>()) {
            QQuickItem* button = qobject_cast<QQuickItem*>(node);
            if (node->inherits("QQuickButton") && button != nullptr && button->isVisible()) {
                texts.append(node->property("text").toString());
            }
        }
        return texts;
    };
    QObject* bar = modal->findChild<QObject*>("updateBar");
    QVERIFY(bar);

    // checking with an offer: the words and the button of available, the button disabled, no bar.
    QVERIFY(shows(QStringLiteral("Version 0.2.0 is required before starting a new session. RentaPC will close while the installer runs.")));
    QCOMPARE(buttonTexts(), QStringList{"Download and install"});
    QObject* action = modal->findChild<QObject*>("updateAction");
    QVERIFY(action);
    QCOMPARE(action->property("enabled").toBool(), false);
    QVERIFY(!bar->property("visible").toBool());
    QTRY_VERIFY(window.activeFocusItem() == item);

    // checking with retries used up: its words and both buttons, disabled.
    updates.setExhausted(true);
    QVERIFY(shows(QStringLiteral("RentaPC couldn't update itself, so download the new version and install it.")));
    QCOMPARE(buttonTexts(), (QStringList{QStringLiteral("Download \u2197"), QStringLiteral("Try again")}));
    QCOMPARE(modal->findChild<QObject*>("downloadAction")->property("enabled").toBool(), false);
    QCOMPARE(modal->findChild<QObject*>("updateAction")->property("enabled").toBool(), false);

    // The check ends in failed with retries used up: its words, failure.error under them, and
    // the top button (Download) takes the focus.
    const QString failureSentence = QStringLiteral("The installer couldn't start, so try again.");
    QVariantMap failure;
    failure.insert(QStringLiteral("kind"), QStringLiteral("local"));
    failure.insert(QStringLiteral("error"), failureSentence);
    failure.insert(QStringLiteral("reference"), QString());
    updates.setFailure(failure);
    updates.setState(QStringLiteral("failed"));
    QVERIFY(shows(QStringLiteral("RentaPC couldn't update itself, so download the new version and install it.")));
    QVERIFY(shows(failureSentence));
    QObject* top = modal->findChild<QObject*>("downloadAction");
    QVERIFY(top);
    QCOMPARE(top->property("text").toString(), QStringLiteral("Download \u2197"));
    QTRY_VERIFY(top->property("activeFocus").toBool());

    // And in failed without exhaustion the top button is Try again, with the focus.
    updates.setExhausted(false);
    QObject* retry = modal->findChild<QObject*>("updateAction");
    QVERIFY(retry);
    QCOMPARE(retry->property("text").toString(), QStringLiteral("Try again"));
    QTRY_VERIFY(retry->property("activeFocus").toBool());
}

void TstUpdateFeed::latestReleaseIsMandatoryFloor()
{
    // ADR-0077 / INTENT SC10: the newest published release is the floor. Whatever min_version a row
    // carries (or does not), an installed version that is not the release's version is required.
    auto row = QJsonDocument::fromJson(feedRow("0.10.0")).object();
    const QList<QJsonValue> floors{QJsonValue(QStringLiteral("0.9.0")), QJsonValue(QStringLiteral("0.1.0")),
                                   QJsonValue(QStringLiteral("99.0.0")), QJsonValue(QJsonValue::Null)};
    for (const QJsonValue& floor : floors) {
        row.insert("min_version", floor);
        for (const char* installed : {"0.1.0", "0.9.0", "0.9.9"}) {
            const auto offer = parseRow(QJsonDocument(row).toJson(), installed);
            QVERIFY2(offer.value("mandatory").toBool(), installed);
            QVERIFY2(!offer.contains("min_version"), "no independent floor is carried");
        }
        // A newer install is current whatever the row's floor says (ADR-0077 Amendment R5).
        for (const char* installed : {"0.10.1", "5.0.0"})
            QVERIFY2(parseRow(QJsonDocument(row).toJson(), installed).isEmpty(), installed);
        // Equal means current, however the version is spelled: no window.
        QVERIFY(parseRow(QJsonDocument(row).toJson(), "0.10.0").isEmpty());
        QVERIFY(parseRow(QJsonDocument(row).toJson(), "v0.10").isEmpty());
    }
    row.remove("min_version");
    QVERIFY(parseRow(QJsonDocument(row).toJson(), "0.9.9").value("mandatory").toBool());
    // The operator re-pinned the current row to an older release: the newer build stays (roll forward).
    QVERIFY(parseRow(QJsonDocument(row).toJson(), "0.11.0").isEmpty());
    QVERIFY(UpdateFeedClient::isSameVersion("0.10.0", "0.10"));
    QVERIFY(!UpdateFeedClient::isSameVersion("0.10.0", "0.10.1"));

    // The client has no optional path left at all.
    UpdateFeedClient client; client.setReleasePublicKeyForTesting(testReleasePublicKey());
    QCOMPARE(client.metaObject()->indexOfProperty("optionalOffer"), -1);
    QCOMPARE(client.metaObject()->indexOfMethod("dismissOptional()"), -1);

    // An offer an older build cached with a low floor is required now.
    QTemporaryDir dir; QVERIFY(dir.isValid());
    UpdateRetryState cached; cached.target = "0.10.0"; cached.lastClass = "installer.locked_file";
    cached.lastOffer = QJsonDocument::fromJson(feedRow("0.10.0")).object().toVariantMap();
    cached.lastOffer.insert("min_version", "0.1.0");
    const auto path = dir.filePath("retry-state.json"); QVERIFY(cached.save(path));
    UpdateFeedClient older; older.setReleasePublicKeyForTesting(testReleasePublicKey());
    older.setRetryStatePath(path); older.setInstalledVersion("0.5.0");
    QVERIFY(older.mandatory()); QCOMPARE(older.state(), QString("failed"));
}
QString writeLocalFeed(const QString& folder, const QString& url, const QString& floor,
                       const QString& digest)
{
    QDir().mkpath(folder + "/api/releases");
    QFile file(folder + "/api/releases/client");
    if (!file.open(QIODevice::WriteOnly)) return {};
    const QJsonObject row{{"version", "0.2.0"}, {"url", url}, {"min_version", floor}, {"sha256", digest},
                          {"signature", signRow("0.2.0", url, digest)}};
    if (file.write(QJsonDocument(row).toJson()) <= 0) return {};
    return QUrl::fromLocalFile(folder).toString();
}

// Writes exactly the body a test wants at the feed's one route, so a test can serve a row a real
// feed would never produce (unsigned, edited, not JSON at all).
bool writeRawFeed(const QString& folder, const QString& path, const QByteArray& body)
{
    QDir().mkpath(folder + QStringLiteral("/api/releases"));
    QFile file(folder + path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) return false;
    return file.write(body) == body.size();
}
namespace {
const char* const kTrustedOld = "https://api.rentapc.online/releases/client/RentaPC-Setup-OLD.exe";
const char* const kTrustedNew = "https://api.rentapc.online/releases/client/new/RentaPC-Setup-NEW.exe";
// A client whose four automatic attempts are spent on 0.2.0, with a stale cached address.
void exhaustedState(const QString& path)
{
    UpdateRetryState state; state.target = "0.2.0"; state.attemptsFailed = 4;
    state.lastClass = "installer.locked_file"; state.exhaustedReported = true;
    state.lastOffer = parseRow(feedRow("0.2.0", QString::fromLatin1(kTrustedOld)), "0.1.0");
    QVERIFY(state.save(path));
}
}
void TstUpdateFeed::persistentFailureReReadsTheFeedForReinstall()
{
    QTemporaryDir dir; QVERIFY(dir.isValid());
    const auto path = dir.filePath("retry-state.json");
    exhaustedState(path);
    UpdateFeedClient client; client.setReleasePublicKeyForTesting(testReleasePublicKey()); client.setRetryStatePath(path); client.setInstalledVersion("0.1.0");
    // Blocked, with the in-house reinstall available: the window is up and the budget is spent.
    QVERIFY(client.mandatory()); QVERIFY(client.exhausted());
    QCOMPARE(client.manualDownloadUrl(), QString::fromLatin1(kTrustedOld));
    QVERIFY(!client.retryState().automaticAttemptAllowed(client.retryState().now().addDays(30), false));

    // Download re-reads the current release and opens THAT address, never the cached one.
    QStringList opened;
    client.setUrlOpener([&](const QUrl& url){ opened.append(url.toString()); return true; });
    client.setBaseUrl(writeLocalFeed(dir.path(), QString::fromLatin1(kTrustedNew), "0.1.0"));
    QVERIFY(client.openManualDownload());
    QTRY_COMPARE(opened.size(), 1);
    QCOMPARE(opened.first(), QString::fromLatin1(kTrustedNew));
    QCOMPARE(client.retryState().attemptsFailed, 4); // opening a page spends nothing

    // The address is still checked after the read: hostile rows open nothing.
    for (const auto& hostile : QStringList{"http://api.rentapc.online/a", "file:///C:/private",
                                         "https://evil.invalid/a", "https://api.rentapc.online.evil.invalid/a"}) {
        client.setBaseUrl(writeLocalFeed(dir.path(), hostile, "0.1.0"));
        QVERIFY(client.openManualDownload()); QTRY_VERIFY(client.state() != "checking");
        QVERIFY(client.manualDownloadUrl().isEmpty());
    }
    QCOMPARE(opened.size(), 1);

    // An unreachable feed opens nothing, says so, and still spends no attempt.
    client.setBaseUrl("http://127.0.0.1:1");
    QVERIFY(client.openManualDownload());
    QTRY_COMPARE(client.state(), QString("failed"));
    QCOMPARE(opened.size(), 1);
    // 10-08: copy.md P-182 sentence for an unreachable feed.
    QCOMPARE(client.failure().value("error").toString(),
             QString("We couldn't reach RentaPC. Check your internet, then try again."));
    QCOMPARE(client.retryState().attemptsFailed, 4);
    QVERIFY(client.mandatory()); // the window stays: a failed update never unblocks Play
}
void TstUpdateFeed::tryAgainDownloadsTheRowJustRead()
{
    QTemporaryDir dir; QVERIFY(dir.isValid());
    const auto path = dir.filePath("retry-state.json");
    exhaustedState(path);
    UpdateFeedClient client; client.setReleasePublicKeyForTesting(testReleasePublicKey()); client.setRetryStatePath(path); client.setInstalledVersion("0.1.0");
    int exits = 0;
    const auto applier = useFake(client, &exits);
    client.setBaseUrl("http://127.0.0.1:1");
    // Unreachable feed: nothing is downloaded or applied and the budget is untouched.
    QVERIFY(client.tryAgain());
    QTRY_COMPARE(client.state(), QString("failed"));
    QCOMPARE(applier->downloads.load(), 0); QCOMPARE(applier->applies.load(), 0);
    QCOMPARE(client.retryState().attemptsFailed, 4);
    // Reachable feed: the release of the row just read is downloaded and applied - the folder beside the
    // NEW row's Setup.exe, never the folder of the cached (old) row.
    client.setBaseUrl(writeLocalFeed(dir.path(), QString::fromLatin1(kTrustedNew), "0.1.0"));
    QVERIFY(client.tryAgain());
    QTRY_COMPARE(applier->applies.load(), 1);
    QCOMPARE(applier->seenFolders(), QStringList{QStringLiteral("https://api.rentapc.online/releases/client/new/")});
    QCOMPARE(client.retryState().attemptsFailed, 4); // a manual Try again is free
    QTRY_COMPARE(exits, 1);
}
void TstUpdateFeed::aCachedOfferNeverLaunchesAnInstaller()
{
    QTemporaryDir dir; QVERIFY(dir.isValid());
    UpdateRetryState state; state.target = "0.2.0"; state.attemptsFailed = 1; state.lastClass = "installer.locked_file";
    state.lastOffer = parseRow(feedRow("0.2.0"), "0.1.0");
    const auto path = dir.filePath("retry-state.json"); QVERIFY(state.save(path));
    UpdateFeedClient client; client.setReleasePublicKeyForTesting(testReleasePublicKey()); client.setRetryStatePath(path); client.setInstalledVersion("0.1.0");
    int exits = 0;
    const auto applier = useFake(client, &exits);
    int downloads = 0;
    QObject::connect(&client, &UpdateFeedClient::stateChanged, [&]{ if (client.state() == "downloading") ++downloads; });
    client.setBaseUrl("http://127.0.0.1:1"); // the feed cannot be read
    QVERIFY(client.checkForUpdates()); QTRY_COMPARE(client.state(), QString("failed"));
    QTest::qWait(100);
    QCOMPARE(applier->applies.load(), 0); QCOMPARE(applier->downloads.load(), 0); QCOMPARE(downloads, 0);
    QCOMPARE(exits, 0);
    QVERIFY(client.mandatory()); // the last known offer still keeps the window up
    QCOMPARE(client.retryState().attemptsFailed, 1); // an unreachable feed is not an install failure
}
void TstUpdateFeed::aCachedOfferIsReReadBeforeUpdateDownloads()
{
    // No earlier failure: the restored offer is `available` and the window offers Update. Pressing it
    // downloads the row read NOW, never the cached address (ADR-0077 items 3 and 5).
    QTemporaryDir dir; QVERIFY(dir.isValid());
    const auto path = dir.filePath("retry-state.json");
    UpdateRetryState state; state.target = "0.2.0";
    state.lastOffer = parseRow(feedRow("0.2.0", "https://example.invalid/CACHED-OLD.exe"),
                                                     "0.1.0");
    QVERIFY(state.save(path));
    UpdateFeedClient client; client.setReleasePublicKeyForTesting(testReleasePublicKey()); client.setRetryStatePath(path); client.setInstalledVersion("0.1.0");
    QCOMPARE(client.state(), QString("available"));
    int exits = 0;
    const auto applier = useFake(client, &exits);
    // Offline: the press starts a read, finds nothing reachable, downloads and applies nothing.
    client.setBaseUrl("http://127.0.0.1:1");
    QVERIFY(client.downloadUpdate());
    QTRY_COMPARE(client.state(), QString("failed"));
    QTest::qWait(100);
    QCOMPARE(applier->downloads.load(), 0); QVERIFY(!client.readyToInstall());
    // 10-08: copy.md P-182 sentence for an unreachable feed.
    QCOMPARE(client.failure().value("error").toString(),
             QString("We couldn't reach RentaPC. Check your internet, then try again."));
    QCOMPARE(client.retryState().attemptsFailed, 0);
    // Online: the same press downloads what the feed says now, whatever the cache said.
    client.setBaseUrl(writeLocalFeed(dir.path(), QString::fromLatin1(kSetupUrl), "0.1.0"));
    QVERIFY(client.downloadUpdate());
    QTRY_COMPARE(applier->applies.load(), 1);
    QCOMPARE(applier->seenFolders(), QStringList{QString::fromLatin1(kSetupFolder)});
    QTRY_COMPARE(exits, 1);
}

void TstUpdateFeed::theLastKnownOfferWorksOfflineAndFormatsTheRetryTime()
{
    QTemporaryDir dir; QVERIFY(dir.isValid());
    const auto at = QDateTime::fromString("2026-09-30T12:00:00Z", Qt::ISODate);
    UpdateRetryState state; state.target = "0.2.0"; state.attemptsFailed = 2;
    state.lastClass = "installer.locked_file"; state.nextAllowedAt = at.addSecs(5400);
    state.lastOffer = parseRow(feedRow("0.2.0"), "0.1.0");
    const auto path = dir.filePath("retry-state.json"); QVERIFY(state.save(path));
    UpdateFeedClient client; client.setReleasePublicKeyForTesting(testReleasePublicKey()); client.setRetryStatePath(path); client.setInstalledVersion("0.1.0");
    client.setRetryClock([at]{ return at; }); client.setBaseUrl("http://127.0.0.1:1");
    QVERIFY(client.mandatory()); QCOMPARE(client.nextAttemptText(), QString("in about 90 minutes"));
    QVERIFY(client.checkForUpdates()); QTRY_COMPARE(client.state(), QString("failed"));
    QVERIFY(client.mandatory()); QCOMPARE(client.availableUpdate().value("version").toString(), QString("0.2.0"));
    state.nextAllowedAt = at.addSecs(10800); QVERIFY(state.save(path)); client.setRetryStatePath(path);
    client.setRetryClock([at]{ return at; }); QCOMPARE(client.nextAttemptText(), QString("in about 3 hours"));
    state.lastOffer.insert("min_version", "0.1.0"); QVERIFY(state.save(path));
    UpdateFeedClient older; older.setReleasePublicKeyForTesting(testReleasePublicKey());
    older.setRetryStatePath(path); older.setInstalledVersion("0.1.5");
    QVERIFY(older.mandatory()); QCOMPARE(older.state(), QString("failed")); // the cached floor is ignored (ADR-0077)
    older.setInstalledVersion("0.2.0"); QVERIFY(!older.retryState().exhausted()); // equal to the target: done
}

void TstUpdateFeed::checkingTheDownloadIsAStateOfItsOwn()
{
    // copy.md P-179 / 10-08: the applier hashes the bytes after its last progress report, and the
    // hash reports no steps. At 100 percent the wait is the check, so it is a state of its own with
    // the bar standing at 100. RED: the state stays "downloading".
    QTemporaryDir dir; QVERIFY(dir.isValid());
    UpdateFeedClient client; client.setReleasePublicKeyForTesting(testReleasePublicKey());
    client.setRetryStatePath(dir.filePath("retry-state.json")); client.setInstalledVersion("0.1.0");
    int exits = 0;
    const auto applier = useFake(client, &exits);
    QSemaphore full;
    applier->holdAfterFull = &full;
    client.setBaseUrl(writeLocalFeed(dir.path(), QString::fromLatin1(kSetupUrl), "0.1.0"));
    QVERIFY(client.checkForUpdates());
    QTRY_COMPARE(client.state(), QStringLiteral("available"));
    QVERIFY(client.downloadUpdate());
    QTRY_COMPARE(client.state(), QStringLiteral("verifying"));
    QCOMPARE(client.progress(), 100);
    QVERIFY2(client.state() != QStringLiteral("downloading"), "a full bar must not stay in downloading");
    QCOMPARE(applier->applies.load(), 0);
    QCOMPARE(exits, 0);
    full.release();
    QTRY_COMPARE(client.state(), QStringLiteral("installing"));
    QCOMPARE(applier->applies.load(), 1);
    QTRY_COMPARE(exits, 1);
}

void TstUpdateFeed::noUpdaterTextReachesTheCustomer()
{
    // copy.md P-187 / 10-08: the downloader's own error text goes to the log only; the customer
    // reads the one approved sentence. RED: the updater's own text.
    QTemporaryDir dir; QVERIFY(dir.isValid());
    UpdateFeedClient client; client.setReleasePublicKeyForTesting(testReleasePublicKey());
    client.setRetryStatePath(dir.filePath("retry-state.json")); client.setInstalledVersion("0.1.0");
    int exits = 0;
    const auto applier = useFake(client, &exits);
    applier->downloadOk = false;
    applier->downloadError = QStringLiteral("The update folder names an unusable package.");
    client.setBaseUrl(writeLocalFeed(dir.path(), QString::fromLatin1(kSetupUrl), "0.1.0"));
    QVERIFY(client.checkForUpdates());
    QTRY_COMPARE(client.state(), QStringLiteral("available"));
    QVERIFY(client.downloadUpdate());
    QTRY_COMPARE(client.state(), QStringLiteral("failed"));
    const QString error = client.failure().value(QStringLiteral("error")).toString();
    QCOMPARE(error,
             QStringLiteral("The update couldn't be installed, so download the new version from the RentaPC website."));
    QVERIFY2(!error.contains(QStringLiteral("folder")), "the downloader's own text must not reach the customer");
    QVERIFY2(!error.contains(QStringLiteral("package")), "the downloader's own text must not reach the customer");
    QCOMPARE(applier->applies.load(), 0);
    QCOMPARE(exits, 0);
}

void TstUpdateFeed::theNextTryReadsAsPartOfTheSentence()
{
    // copy.md P-176 / P-178: the retry text is the tail of "RentaPC will also try {when}." - lower
    // case, no product name of its own. RED: "the next time you open RentaPC".
    QTemporaryDir dir; QVERIFY(dir.isValid());
    const auto at = QDateTime::fromString("2026-09-30T12:00:00Z", Qt::ISODate);
    const auto path = dir.filePath("retry-state.json");
    UpdateRetryState state; state.target = "0.2.0"; state.attemptsFailed = 1;
    state.lastClass = "installer.locked_file"; state.nextAllowedAt = at.addSecs(600);
    state.lastOffer = parseRow(feedRow("0.2.0"), "0.1.0");
    QVERIFY(state.save(path));
    UpdateFeedClient client; client.setReleasePublicKeyForTesting(testReleasePublicKey());
    client.setRetryStatePath(path); client.setInstalledVersion("0.1.0");
    client.setRetryClock([at] { return at; });

    const QString prefix = QStringLiteral("The update didn't finish, so try again. RentaPC will also try ");
    QCOMPARE(client.nextAttemptText(), QStringLiteral("the next time you open it"));
    QCOMPARE(prefix + client.nextAttemptText() + QStringLiteral("."),
             QStringLiteral("The update didn't finish, so try again. RentaPC will also try the next time you open it."));

    state.attemptsFailed = 2; state.nextAllowedAt = at.addSecs(5400); QVERIFY(state.save(path));
    client.setRetryStatePath(path); client.setRetryClock([at] { return at; });
    QCOMPARE(client.nextAttemptText(), QStringLiteral("in about 90 minutes"));

    state.nextAllowedAt = at.addSecs(10800); QVERIFY(state.save(path));
    client.setRetryStatePath(path); client.setRetryClock([at] { return at; });
    QCOMPARE(client.nextAttemptText(), QStringLiteral("in about 3 hours"));
}

void TstUpdateFeed::aSilentServerEndsInFailed()
{
    // copy.md P-182 / 10-08: a local server takes the request and never answers. Try again must end
    // in "failed" with kUnreachable within the 8 s transfer timeout (the test allows 12 s), not stay
    // in "checking" forever. RED: the state stays "checking".
    QTcpServer silent;
    QVERIFY(silent.listen(QHostAddress::LocalHost, 0));
    QList<QTcpSocket*> accepted;
    QObject::connect(&silent, &QTcpServer::newConnection, [&] {
        while (QTcpSocket* socket = silent.nextPendingConnection()) {
            accepted.append(socket); // read nothing, answer nothing
        }
    });
    UpdateFeedClient client; client.setReleasePublicKeyForTesting(testReleasePublicKey());
    client.setBaseUrl(QStringLiteral("http://127.0.0.1:%1").arg(silent.serverPort()));
    client.setInstalledVersion("0.1.0");
    QElapsedTimer clock; clock.start();
    QVERIFY(client.tryAgain());
    QCOMPARE(client.state(), QStringLiteral("checking"));
    QTRY_COMPARE_WITH_TIMEOUT(client.state(), QStringLiteral("failed"), 12000);
    QCOMPARE(client.failure().value(QStringLiteral("error")).toString(),
             QStringLiteral("We couldn't reach RentaPC. Check your internet, then try again."));
    QVERIFY2(clock.elapsed() >= 7000, "the request must wait for the transfer timeout, not fail at once");
    QVERIFY2(client.state() != QStringLiteral("checking"), "Try again is enabled once the check has ended");
    qDeleteAll(accepted);
}

void TstUpdateFeed::anAvailableReleaseIsAppliedThroughVelopack()
{
    // SC8: an available release chosen by the feed client is downloaded with progress and applied
    // through Velopack, the application is asked to quit so the updater can swap the app folder, and the
    // person pressed Update once.
    QTemporaryDir dir; QVERIFY(dir.isValid());
    const auto path = dir.filePath("retry-state.json");
    UpdateFeedClient client; client.setReleasePublicKeyForTesting(testReleasePublicKey()); client.setRetryStatePath(path); client.setInstalledVersion("0.1.0");
    int exits = 0;
    const auto applier = useFake(client, &exits);
    bool markerDurableAtApply = false;
    QString stateAtApply;
    applier->onApply = [&]() {
        markerDurableAtApply = UpdateRetryState::load(path).launched;
        stateAtApply = client.state();
    };
    const QString base = writeLocalFeed(dir.path(), QString::fromLatin1(kSetupUrl), "0.1.0");
    QVERIFY(!base.isEmpty());
    client.setBaseUrl(base);
    QSignalSpy downloaded(&client, &UpdateFeedClient::downloaded);
    QSignalSpy requested(&client, &UpdateFeedClient::installRequested);
    QList<int> progress;
    QObject::connect(&client, &UpdateFeedClient::progressChanged, [&]() { progress.append(client.progress()); });

    QVERIFY(client.checkForUpdates());
    QTRY_COMPARE(client.state(), QStringLiteral("available"));
    QVERIFY(client.mandatory());
    QCOMPARE(applier->downloads.load(), 0); // an offer alone starts nothing

    QVERIFY(client.downloadUpdate());
    QTRY_COMPARE(requested.count(), 1);
    QCOMPARE(downloaded.count(), 1);
    QCOMPARE(downloaded.first().first().toString(), QStringLiteral("0.2.0"));
    // The updater is pointed at the folder beside the row's Setup.exe, and nowhere else.
    QCOMPARE(applier->seenFolders(), QStringList{QString::fromLatin1(kSetupFolder)});
    QCOMPARE(applier->applies.load(), 1);
    QCOMPARE(stateAtApply, QStringLiteral("installing"));
    QVERIFY2(markerDurableAtApply, "the pending hand-off marker must be on disk before Velopack is asked");
    QVERIFY(progress.contains(40));
    QCOMPARE(client.progress(), 100);
    QTRY_COMPARE(exits, 1);
    QCOMPARE(client.state(), QStringLiteral("installing"));
    QVERIFY(client.failure().isEmpty());
    QCOMPARE(client.installedVersion(), QStringLiteral("0.1.0")); // the swap happens after this process exits
    QCOMPARE(client.retryState().attemptsFailed, 0);

    // Exactly one hand-off: nothing queued behind it asks the updater a second time.
    QTest::qWait(100);
    QCOMPARE(applier->applies.load(), 1);
    QCOMPARE(requested.count(), 1);
    QCOMPARE(exits, 1);
}

void TstUpdateFeed::aFailedApplyKeepsTheOldVersionAndTheRetryBudget()
{
    // SC8 + ADR-0077/V34: when the updater does not take the release, nothing changes - the old version
    // keeps running, Play stays blocked behind the window, and the failure is one attempt under the
    // bounded retry: four in total, the first retry at the next launch with no wait, then 1 to 2 h and 2 to
    // 4 h, a manual Try again free, one report on exhaustion.
    QTemporaryDir dir; QVERIFY(dir.isValid());
    const auto path = dir.filePath("retry-state.json");
    const QString base = writeLocalFeed(dir.path(), QString::fromLatin1(kSetupUrl), "0.1.0");
    QVERIFY(!base.isEmpty());
    QDateTime clock = QDateTime::fromString("2026-10-09T09:00:00Z", Qt::ISODate);
    QStringList reported;
    const auto reporter = [&](const InstallJournalRecord& record) { reported.append(record.failureClass); return true; };
    const auto launch = [&](UpdateFeedClient& client, int* exits) {
        client.setRetryStatePath(path); client.setInstalledVersion("0.1.0");
        client.setBaseUrl(base);
        client.setRetryClock([&clock]() { return clock; });
        client.setInstallerReporter(reporter);
        const auto applier = useFake(client, exits);
        applier->applyOk = false;
        return applier;
    };

    // Launch 1: the person presses Update and the updater refuses.
    {
        UpdateFeedClient client; client.setReleasePublicKeyForTesting(testReleasePublicKey()); int exits = 0;
        const auto applier = launch(client, &exits);
        QVERIFY(client.checkForUpdates());
        QTRY_COMPARE(client.state(), QStringLiteral("available"));
        QVERIFY(client.downloadUpdate());
        QTRY_COMPARE(applier->applies.load(), 1);
        QCOMPARE(client.state(), QStringLiteral("failed"));
        QCOMPARE(exits, 0);                                              // the app did not quit
        QCOMPARE(client.installedVersion(), QStringLiteral("0.1.0"));    // the old version keeps running
        QCOMPARE(client.failure().value("kind").toString(), QStringLiteral("local"));
        // 10-08: copy.md P-186 sentence.
        QCOMPARE(client.failure().value("error").toString(), QStringLiteral("The installer couldn't start, so try again."));
        QVERIFY2(client.failure().value("reference").toString().isEmpty(), "the client invents no reference");
        QVERIFY(client.mandatory());                                     // a failed update never unblocks Play
        QVERIFY(client.readyToInstall());
        QCOMPARE(client.retryState().attemptsFailed, 1);
        QVERIFY(!UpdateRetryState::load(path).launched);

        // A manual Try again re-reads the feed, downloads again, and is free.
        QVERIFY(client.tryAgain());
        QTRY_COMPARE(applier->applies.load(), 2);
        QCOMPARE(client.state(), QStringLiteral("failed"));
        QCOMPARE(applier->downloads.load(), 2);
        QCOMPARE(client.retryState().attemptsFailed, 1);
        // The first retry is the NEXT launch, not this one.
        QVERIFY(!client.retryState().automaticAttemptAllowed(clock, false));
    }

    // Launch 2 (no wait): the first automatic retry runs at once and fails.
    {
        UpdateFeedClient client; client.setReleasePublicKeyForTesting(testReleasePublicKey()); int exits = 0;
        const auto applier = launch(client, &exits);
        QVERIFY(client.checkForUpdates());
        QTRY_COMPARE(applier->applies.load(), 1);
        QCOMPARE(client.state(), QStringLiteral("failed"));
        QCOMPARE(exits, 0);
        QCOMPARE(client.retryState().attemptsFailed, 2);
        QVERIFY(client.retryState().nextAllowedAt >= clock.addSecs(3600));
        QVERIFY(client.retryState().nextAllowedAt <= clock.addSecs(7200));
    }

    // Launch 3, too early: nothing is downloaded or applied, and nothing is spent.
    {
        clock = clock.addSecs(60);
        UpdateFeedClient client; client.setReleasePublicKeyForTesting(testReleasePublicKey()); int exits = 0;
        const auto applier = launch(client, &exits);
        QSignalSpy checked(&client, &UpdateFeedClient::checkFinished);
        QVERIFY(client.checkForUpdates());
        QTRY_VERIFY(!checked.isEmpty());
        QTest::qWait(100);
        QCOMPARE(applier->downloads.load(), 0);
        QCOMPARE(client.retryState().attemptsFailed, 2);
    }

    // Launch 3, after the wait: the second retry runs and fails.
    {
        clock = clock.addSecs(7200);
        UpdateFeedClient client; client.setReleasePublicKeyForTesting(testReleasePublicKey()); int exits = 0;
        const auto applier = launch(client, &exits);
        QVERIFY(client.checkForUpdates());
        QTRY_COMPARE(applier->applies.load(), 1);
        QCOMPARE(client.retryState().attemptsFailed, 3);
        QVERIFY(client.retryState().nextAllowedAt >= clock.addSecs(7200));
        QVERIFY(client.retryState().nextAllowedAt <= clock.addSecs(14400));
        QVERIFY(reported.isEmpty()); // nothing is reported before the budget is spent
    }

    // Launch 4: the last attempt fails, the budget is spent, one report is sent, and the window stays.
    {
        clock = clock.addSecs(14400);
        UpdateFeedClient client; client.setReleasePublicKeyForTesting(testReleasePublicKey()); int exits = 0;
        const auto applier = launch(client, &exits);
        QVERIFY(client.checkForUpdates());
        QTRY_COMPARE(applier->applies.load(), 1);
        QCOMPARE(client.retryState().attemptsFailed, 4);
        QVERIFY(client.exhausted());
        QVERIFY(client.mandatory());
        QCOMPARE(reported, QStringList{QStringLiteral("installer.retries_exhausted")});
        QCOMPARE(exits, 0);
    }

    // Launch 5, a year later: no automatic attempt and no second report - only the target changing resets it.
    {
        clock = clock.addDays(365);
        UpdateFeedClient client; client.setReleasePublicKeyForTesting(testReleasePublicKey()); int exits = 0;
        const auto applier = launch(client, &exits);
        QSignalSpy checked(&client, &UpdateFeedClient::checkFinished);
        QVERIFY(client.checkForUpdates());
        QTRY_VERIFY(!checked.isEmpty());
        QTest::qWait(100);
        QCOMPARE(applier->downloads.load(), 0);
        QVERIFY(client.exhausted());
        QVERIFY(client.mandatory());
        QCOMPARE(reported.size(), 1);
    }
}

void TstUpdateFeed::aFolderThatCarriesAnotherVersionIsNotApplied()
{
    // The row names 0.2.0 but the release folder carries 0.3.0 (for example the row was updated before the
    // folder was): nothing is applied, the old version keeps running, and it is an ordinary failed attempt.
    QTemporaryDir dir; QVERIFY(dir.isValid());
    UpdateFeedClient client; client.setReleasePublicKeyForTesting(testReleasePublicKey()); client.setRetryStatePath(dir.filePath("retry-state.json"));
    client.setInstalledVersion("0.1.0");
    int exits = 0;
    const auto applier = useFake(client, &exits);
    applier->carries = QStringLiteral("0.3.0");
    client.setBaseUrl(writeLocalFeed(dir.path(), QString::fromLatin1(kSetupUrl), "0.1.0"));
    QVERIFY(client.checkForUpdates());
    QTRY_COMPARE(client.state(), QStringLiteral("available"));
    QVERIFY(client.downloadUpdate());
    QTRY_COMPARE(client.state(), QStringLiteral("failed"));
    QCOMPARE(applier->downloads.load(), 1);
    QCOMPARE(applier->applies.load(), 0);
    QCOMPARE(exits, 0);
    QVERIFY(!client.readyToInstall());
    QVERIFY(client.mandatory());
    QCOMPARE(client.retryState().attemptsFailed, 1);
}

void TstUpdateFeed::aPackageWhoseDigestDiffersIsNotApplied()
{
    // REL-06: the signed row names the full package Velopack applies. A package that is not the one
    // the row names stays out of "ready", is never handed to the updater, and is an ordinary failed
    // attempt - the same refusal as a folder carrying another version.
    QTemporaryDir dir; QVERIFY(dir.isValid());
    UpdateFeedClient client; client.setReleasePublicKeyForTesting(testReleasePublicKey());
    client.setRetryStatePath(dir.filePath("retry-state.json")); client.setInstalledVersion("0.1.0");
    int exits = 0;
    const auto applier = useFake(client, &exits);
    applier->packageSha256 =
        QStringLiteral("e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    client.setBaseUrl(writeLocalFeed(dir.path(), QString::fromLatin1(kSetupUrl), "0.1.0"));
    QVERIFY(client.checkForUpdates());
    QTRY_COMPARE(client.state(), QStringLiteral("available"));
    QVERIFY(client.downloadUpdate());
    QTRY_COMPARE(client.state(), QStringLiteral("failed"));
    QCOMPARE(applier->downloads.load(), 1);
    QCOMPARE(applier->applies.load(), 0);
    QCOMPARE(exits, 0);
    QVERIFY(!client.readyToInstall());
    // 10-08: copy.md P-185 sentence.
    QCOMPARE(client.failure().value("error").toString(),
             QStringLiteral("The update on the server isn't the release it listed, so try again in a moment."));
    QCOMPARE(client.retryState().attemptsFailed, 1);
    QCOMPARE(client.retryState().lastClass, QStringLiteral("installer.unknown"));
}

void TstUpdateFeed::aPackageWithoutADigestIsNotApplied()
{
    // The applier could not tell what it staged (no SHA256 on the release), so the row cannot be
    // proven to name it. Refused exactly like a different package.
    QTemporaryDir dir; QVERIFY(dir.isValid());
    UpdateFeedClient client; client.setReleasePublicKeyForTesting(testReleasePublicKey());
    client.setRetryStatePath(dir.filePath("retry-state.json")); client.setInstalledVersion("0.1.0");
    int exits = 0;
    const auto applier = useFake(client, &exits);
    applier->packageSha256.clear();
    client.setBaseUrl(writeLocalFeed(dir.path(), QString::fromLatin1(kSetupUrl), "0.1.0"));
    QVERIFY(client.checkForUpdates());
    QTRY_COMPARE(client.state(), QStringLiteral("available"));
    QVERIFY(client.downloadUpdate());
    QTRY_COMPARE(client.state(), QStringLiteral("failed"));
    QCOMPARE(applier->downloads.load(), 1);
    QCOMPARE(applier->applies.load(), 0);
    QCOMPARE(exits, 0);
    QVERIFY(!client.readyToInstall());
    // 10-08: copy.md P-185 sentence.
    QCOMPARE(client.failure().value("error").toString(),
             QStringLiteral("The update on the server isn't the release it listed, so try again in a moment."));
    QCOMPARE(client.retryState().attemptsFailed, 1);
    QCOMPARE(client.retryState().lastClass, QStringLiteral("installer.unknown"));
}

void TstUpdateFeed::aPackageDigestIsComparedCaseInsensitively()
{
    // SHA-256 hex has two spellings; the feed may publish either, so the comparison folds case.
    QTemporaryDir dir; QVERIFY(dir.isValid());
    UpdateFeedClient client; client.setReleasePublicKeyForTesting(testReleasePublicKey());
    client.setRetryStatePath(dir.filePath("retry-state.json")); client.setInstalledVersion("0.1.0");
    int exits = 0;
    const auto applier = useFake(client, &exits);
    applier->packageSha256 = QString::fromLatin1(kAbcSha256).toUpper();
    client.setBaseUrl(writeLocalFeed(dir.path(), QString::fromLatin1(kSetupUrl), "0.1.0"));
    QVERIFY(client.checkForUpdates());
    QTRY_COMPARE(client.state(), QStringLiteral("available"));
    QVERIFY(client.downloadUpdate());
    QTRY_COMPARE(client.state(), QStringLiteral("installing"));
    // "installing" is set before the hand-off and the exit is a queued call, so wait for both.
    QTRY_COMPARE(applier->applies.load(), 1);
    QTRY_COMPARE(exits, 1);
}

void TstUpdateFeed::aPendingHandOffThatLeftTheOldVersionIsOneFailedAttempt()
{
    // ADR-0086: a release was handed to the updater (the marker was durable) and this start is still the
    // OLD version, so the swap did not happen and the old version relaunched. That is one failed attempt,
    // reported once, and the first retry runs at this launch with no wait.
    QTemporaryDir dir; QVERIFY(dir.isValid());
    const auto path = dir.filePath("retry-state.json");
    UpdateRetryState pending; pending.target = "0.2.0"; pending.launched = true; QVERIFY(pending.save(path));
    UpdateFeedClient client; client.setReleasePublicKeyForTesting(testReleasePublicKey()); client.setRetryStatePath(path); client.setInstalledVersion("0.1.0");
    int exits = 0;
    const auto applier = useFake(client, &exits);
    QSemaphore gate;
    applier->hold = &gate;       // keep the retry's download in flight so the first failure stands alone
    applier->downloadOk = false;
    client.setBaseUrl(writeLocalFeed(dir.path(), QString::fromLatin1(kSetupUrl), "0.1.0"));
    int reports = 0;
    client.setInstallerReporter([&](const InstallJournalRecord& r) {
        if (r.failureClass == "installer.unknown") ++reports;
        return true;
    });
    QVERIFY(client.checkForUpdates());
    QTRY_COMPARE(applier->downloads.load(), 1);                 // the first retry runs at this launch
    QCOMPARE(reports, 1);
    QCOMPARE(client.retryState().attemptsFailed, 1);
    QVERIFY(!client.retryState().launched);
    QVERIFY(!UpdateRetryState::load(path).launched);
    QCOMPARE(client.state(), QStringLiteral("downloading"));
    gate.release();
    QTRY_COMPARE(client.state(), QStringLiteral("failed"));
    QCOMPARE(client.retryState().attemptsFailed, 2);
    QCOMPARE(reports, 1);                                       // one failure, one report
    QCOMPARE(exits, 0);
}

void TstUpdateFeed::aManualPendingHandOffDoesNotSpendAutomaticBudget()
{
    QTemporaryDir dir; QVERIFY(dir.isValid());
    const auto path = dir.filePath("retry-state.json");
    UpdateRetryState state; state.target = "0.2.0"; state.launched = state.launchedManual = true;
    QVERIFY(state.save(path));
    UpdateFeedClient client; client.setReleasePublicKeyForTesting(testReleasePublicKey()); client.setRetryStatePath(path); client.setInstalledVersion("0.1.0");
    int exits = 0;
    const auto applier = useFake(client, &exits);
    QSemaphore gate;
    applier->hold = &gate;
    applier->downloadOk = false;
    client.setBaseUrl(writeLocalFeed(dir.path(), QString::fromLatin1(kSetupUrl), "0.1.0"));
    QVERIFY(client.checkForUpdates());
    QTRY_COMPARE(applier->downloads.load(), 1);
    QCOMPARE(client.retryState().attemptsFailed, 0); // the pending hand-off was a manual press: free
    QVERIFY(!client.retryState().launchedManual);
    QVERIFY(!client.retryState().launched);
    gate.release();
    QTRY_COMPARE(client.state(), QStringLiteral("failed"));
}

void TstUpdateFeed::theReleaseFolderIsTheOneBesideSetupAndMustBeTrusted()
{
    using namespace VelopackUpdater;
    const QString host = QUrl(UpdateFeedClient::defaultBaseUrl()).host();
    QCOMPARE(feedFolderOf(QUrl(QString::fromLatin1(kSetupUrl))).toString(), QString::fromLatin1(kSetupFolder));
    QCOMPARE(feedFolderOf(QUrl(QStringLiteral("https://api.rentapc.online/downloads/Setup.exe?x=1#frag"))).toString(),
             QStringLiteral("https://api.rentapc.online/downloads/"));
    QVERIFY(isTrustedFeedFolder(QUrl(QString::fromLatin1(kSetupFolder)), host));
    // Only https on the control plane's own host: a hostile feed row points the updater nowhere else.
    for (const QString& hostile : {QStringLiteral("http://api.rentapc.online/releases/"),
                                   QStringLiteral("https://evil.invalid/releases/"),
                                   QStringLiteral("https://api.rentapc.online.evil.invalid/releases/"),
                                   QStringLiteral("https://user:pass@api.rentapc.online/releases/"),
                                   QStringLiteral("file:///C:/private/"), QStringLiteral("C:/private/"), QString()})
        QVERIFY2(!isTrustedFeedFolder(QUrl(hostile), host), qPrintable(hostile));
    QVERIFY(!isTrustedFeedFolder(QUrl(QString::fromLatin1(kSetupFolder)), QString()));
}

namespace {
void touch(const QString& path)
{
    QVERIFY(QDir().mkpath(QFileInfo(path).absolutePath()));
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write("x");
}
}

void TstUpdateFeed::theUninstallHookRemovesExactlyTheD45State()
{
    // I-SEATHUB / client.md: the before-uninstall hook removes the sign-in and telemetry folder under
    // %APPDATA%, the crash-db, log-spool and update folders under %LOCALAPPDATA%\Seven Hills\SeatHub, and the
    // HKCU Settings key - and nothing else: not the install folder, not the rest of the local folder, not a
    // neighbouring app, not the retired client's own folder.
    QTemporaryDir dir; QVERIFY(dir.isValid());
    const QString roaming = dir.filePath("Roaming");
    const QString local = dir.filePath("Local");
    const QString localApp = local + "/Seven Hills/SeatHub";
    const QStringList removed{
        roaming + "/Seven Hills/SeatHub/access.dpapi", roaming + "/Seven Hills/SeatHub/telemetry.json",
        roaming + "/Seven Hills/SeatHub/end-outbox/pending.json",
        localApp + "/crash-db/reports/a.dmp", localApp + "/log-spool/spool-1.jsonl",
        localApp + "/update/retry-state.json"};
    const QStringList kept{
        roaming + "/Seven Hills/HostHub/keep.txt", roaming + "/Other/keep.txt",
        localApp + "/qmlcache/keep.bin", localApp + "/keep.log",
        local + "/Seven Hills/HostHub/keep.txt", local + "/SeatHub/keep.txt",
        local + "/RentaPC/current/SeatHub.exe", local + "/RentaPC/Update.exe"};
    for (const QString& file : removed + kept) { touch(file); QVERIFY(!QTest::currentTestFailed()); }

    const VelopackUpdater::D45Roots roots{roaming, local};
    const auto state = VelopackUpdater::d45State(roots);
    QStringList expectedDirs{roaming + "/Seven Hills/SeatHub", localApp + "/crash-db", localApp + "/log-spool",
                             localApp + "/update"};
    QStringList actualDirs = state.directories;
    expectedDirs.sort(); actualDirs.sort();
    QCOMPARE(actualDirs, expectedDirs);
    QCOMPARE(state.registryKey, QStringLiteral("Software\\Seven Hills\\SeatHub"));

    QStringList keys;
    QVERIFY(VelopackUpdater::removeD45State(roots, [&](const QString& key) { keys.append(key); return true; }));
    QCOMPARE(keys, QStringList{QStringLiteral("Software\\Seven Hills\\SeatHub")}); // exactly one key
    for (const QString& file : removed) QVERIFY2(!QFileInfo::exists(file), qPrintable(file));
    for (const QString& folder : expectedDirs) QVERIFY2(!QFileInfo::exists(folder), qPrintable(folder));
    for (const QString& file : kept) QVERIFY2(QFileInfo::exists(file), qPrintable(file));

    // Running it again (an uninstall retried) finds nothing and still reports success.
    QVERIFY(VelopackUpdater::removeD45State(roots, [](const QString&) { return true; }));
    for (const QString& file : kept) QVERIFY2(QFileInfo::exists(file), qPrintable(file));

    // A key that will not delete is reported, and does not stop the folders from being removed.
    touch(roaming + "/Seven Hills/SeatHub/access.dpapi");
    QVERIFY(!VelopackUpdater::removeD45State(roots, [](const QString&) { return false; }));
    QVERIFY(!QFileInfo::exists(roaming + "/Seven Hills/SeatHub"));

    // With no roots (the environment gave none) nothing is derived, so nothing relative can be removed.
    QVERIFY(VelopackUpdater::d45State({}).directories.isEmpty());
}

void TstUpdateFeed::aCheckAskedForWhileBlockedRunsOnceWhenTheBlockEnds()
{
    UpdateFeedClient client;
    client.setReleasePublicKeyForTesting(testReleasePublicKey());
    client.setBaseUrl(QStringLiteral("http://127.0.0.1:1"));
    int exits = 0;
    useFake(client, &exits);
    QSignalSpy finished(&client, &UpdateFeedClient::checkFinished);

    client.setStreamingActive(true);
    QVERIFY(client.blockedBySession());
    client.sessionFinished();
    QTest::qWait(200);
    QCOMPARE(finished.count(), 0);

    client.setStreamingActive(false);
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 15000);
    QTRY_COMPARE_WITH_TIMEOUT(client.state(), QStringLiteral("failed"), 15000);
    QTest::qWait(200);
    QCOMPARE(finished.count(), 1);
    QCOMPARE(exits, 0);
}

QTEST_MAIN(TstUpdateFeed)

#include "tst_update_feed.moc"
