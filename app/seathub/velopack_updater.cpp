#include "velopack_updater.h"

#include "release_signature.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QDirListing>
#include <QFile>
#include <QFileInfo>
#include <QLoggingCategory>
#include <QStandardPaths>
#include <QUuid>

#include <string>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#ifdef SEATHUB_VELOPACK
// Velopack's C API (MIT), the pinned velopack_libc 1.2.161. The C++ wrapper header is deliberately
// not used: the C API is the documented surface (docs.velopack.io reference/cpp/c-api).
#include "Velopack.h"
#endif

Q_LOGGING_CATEGORY(seathubVelopack, "seathub.velopack")

namespace VelopackUpdater {

namespace {

// The identity `main()` gives QCoreApplication; the D-45 paths are derived from the same two names.
const char* const kOrganization = "Seven Hills";
const char* const kApplication = "SeatHub";
constexpr qint64 kStagingSweepMinAgeMs = 60 * 60 * 1000;

QString appFolder(const QString& root)
{
    if (root.trimmed().isEmpty())
        return {};
    return QDir::cleanPath(root + QLatin1Char('/') + QLatin1String(kOrganization)
                           + QLatin1Char('/') + QLatin1String(kApplication));
}

bool removeFolder(const QString& path)
{
    const QFileInfo info(path);
    if (!info.exists() && !info.isSymLink() && !info.isJunction())
        return true;
    // A link is removed as a link: never followed into whatever it points at.
    if (info.isSymLink() || info.isJunction())
        return QFile::remove(path) || QDir().rmdir(path);
    return QDir(path).removeRecursively();
}

bool stagingFolderIsStale(const QFileInfo& folder, const QDateTime& cutoff)
{
    if (folder.isSymLink() || folder.isJunction())
        return false;

    using Flag = QDirListing::IteratorFlag;
    bool hasFiles = false;
    for (const auto& entry : QDirListing(folder.filePath(),
                                        Flag::FilesOnly | Flag::Recursive | Flag::IncludeHidden)) {
        const QDateTime modified = entry.fileInfo().lastModified();
        if (!modified.isValid() || modified >= cutoff)
            return false;
        hasFiles = true;
    }
    // An interrupted attempt can leave an empty folder before it writes its first file.
    const QDateTime modified = folder.lastModified();
    return hasFiles || (modified.isValid() && modified < cutoff);
}

} // namespace

D45Roots d45RootsFromEnvironment()
{
    return {qEnvironmentVariable("APPDATA"), qEnvironmentVariable("LOCALAPPDATA")};
}

D45State d45State(const D45Roots& roots)
{
    D45State state;
    const QString roaming = appFolder(roots.roaming);
    const QString local = appFolder(roots.local);
    if (!roaming.isEmpty())
        state.directories.append(roaming);
    if (!local.isEmpty()) {
        for (const char* folder : {"crash-db", "log-spool", "update"})
            state.directories.append(local + QLatin1Char('/') + QLatin1String(folder));
    }
    state.registryKey = QStringLiteral("Software\\%1\\%2")
                            .arg(QLatin1String(kOrganization), QLatin1String(kApplication));
    return state;
}

bool removeCurrentUserKey(const QString& subKey)
{
#ifdef Q_OS_WIN
    const std::wstring key = subKey.toStdWString();
    const LONG result = RegDeleteTreeW(HKEY_CURRENT_USER, key.c_str());
    // An absent key is already gone.
    return result == ERROR_SUCCESS || result == ERROR_FILE_NOT_FOUND;
#else
    Q_UNUSED(subKey)
    return true;
#endif
}

bool removeD45State(const D45Roots& roots, const RegistryRemover& removeKey)
{
    const D45State state = d45State(roots);
    bool allGone = true;
    for (const QString& directory : state.directories) {
        if (!removeFolder(directory)) {
            qCWarning(seathubVelopack) << "D-45: could not remove" << directory;
            allGone = false;
        }
    }
    if (removeKey && !removeKey(state.registryKey)) {
        qCWarning(seathubVelopack) << "D-45: could not remove the HKCU key" << state.registryKey;
        allGone = false;
    }
    return allGone;
}

QUrl feedFolderOf(const QUrl& setupUrl)
{
    QUrl folder = setupUrl;
    folder.setQuery(QString());
    folder.setFragment(QString());
    return folder.adjusted(QUrl::RemoveFilename);
}

bool isTrustedFeedFolder(const QUrl& folder, const QString& controlPlaneHost)
{
    return folder.isValid() && folder.scheme() == QLatin1String("https")
        && folder.userInfo().isEmpty() && !controlPlaneHost.isEmpty()
        && folder.host().compare(controlPlaneHost, Qt::CaseInsensitive) == 0;
}

bool isPlainPackageFileName(const QString& fileName)
{
    const QString name = fileName.trimmed();
    return !name.isEmpty() && name == QFileInfo(name).fileName()
        && !name.contains(QLatin1Char('/')) && !name.contains(QLatin1Char('\\'))
        && !name.contains(QStringLiteral(".."))
        && name.endsWith(QStringLiteral(".nupkg"), Qt::CaseInsensitive);
}

bool packageMatchesSignedDigest(const QString& path, const QString& expectedSha256,
                                QString* actualSha256)
{
    if (actualSha256 != nullptr)
        actualSha256->clear();
    const QString expected = expectedSha256.trimmed();
    if (!ReleaseSignature::isSha256Hex(expected))
        return false;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return false;
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!hash.addData(&file))
        return false;
    const QString actual = QString::fromLatin1(hash.result().toHex());
    if (actualSha256 != nullptr)
        *actualSha256 = actual;
    return actual.compare(expected, Qt::CaseInsensitive) == 0;
}

void sweepStaleStagingFolders(const QString& tempRoot)
{
    const QString root = tempRoot.isEmpty()
        ? QStandardPaths::writableLocation(QStandardPaths::TempLocation)
        : tempRoot;
    if (root.isEmpty())
        return;
    const QDateTime cutoff = QDateTime::currentDateTimeUtc().addMSecs(-kStagingSweepMinAgeMs);
    const auto folders = QDir(root).entryInfoList({QStringLiteral("rentapc-update-*")},
                                                  QDir::Dirs | QDir::NoDotAndDotDot);
    for (const QFileInfo& folder : folders) {
        if (stagingFolderIsStale(folder, cutoff) && !removeFolder(folder.filePath())) {
            qCWarning(seathubVelopack) << "a stale update staging folder could not be removed";
        }
    }
}

bool removeStagingFolder(const QString& path)
{
    if (path.trimmed().isEmpty())
        return true;
    return removeFolder(path);
}

// ---------------------------------------------------------------------------------- startup and apply

#ifdef SEATHUB_VELOPACK

namespace {

// Runs inside Velopack's `--veloapp-uninstall` invocation of this exe: no window, 30 s, then the
// process exits and `Update.exe` removes the install folder and the one HKCU uninstall row.
void beforeUninstall(void*, const char*)
{
    removeD45State(d45RootsFromEnvironment(), &removeCurrentUserKey);
}

QString lastError()
{
    char buffer[1024] = {};
    const size_t needed = vpkc_get_last_error(buffer, sizeof(buffer));
    if (needed == 0)
        return QStringLiteral("Velopack reported no error text");
    return QString::fromUtf8(buffer);
}

void onProgress(void* userData, size_t percent)
{
    const auto* callback = static_cast<const std::function<void(int)>*>(userData);
    if (callback && *callback)
        (*callback)(int(percent > 100 ? 100 : percent));
}

class VelopackApplier : public UpdateApplier
{
public:
    explicit VelopackApplier(const QString& controlPlaneHost) : m_host(controlPlaneHost)
    {
        // Subcommands and starts without the instance lock can overlap an update. Leave recent
        // staging folders alone in case another process is still using them.
        sweepStaleStagingFolders();
    }
    ~VelopackApplier() override { release(); }

    bool download(const QString& feedFolderUrl, const QString& expectedVersion,
                  const QString& expectedSha256, const std::function<void(int)>& progress,
                  QString* resolvedVersion, QString* resolvedPackageSha256, QString* error) override
    {
        *resolvedVersion = QString();
        *resolvedPackageSha256 = QString();
        *error = QString();
        release();
        removeStagingFolder(m_stagingDir);
        m_stagingDir.clear();
        const QUrl folder(feedFolderUrl, QUrl::StrictMode);
        if (!isTrustedFeedFolder(folder, m_host)) {
            *error = QStringLiteral("The update folder is not on the RentaPC host.");
            return false;
        }
        const QString version = expectedVersion.trimmed();
        if (version.isEmpty() || !ReleaseSignature::isSha256Hex(expectedSha256)) {
            // WR-01: the only identity that reaches this method is the authenticated row's.
            *error = QStringLiteral("The update row does not name a version and a digest.");
            return false;
        }

        // REL-06 / CR-01: the package is staged outside the installation, in a folder made for this
        // download, so a cache hit can never substitute bytes and nothing unverified is left where
        // Update.exe would find it. The locator requires an existing Update.exe next to the staging
        // packages folder; it is a copy of the installed one (Velopack replaces it from the bundle
        // during download, which is why it must not be the installation's own file).
        const QString currentDir = QCoreApplication::applicationDirPath();
        const QString rootDir = QFileInfo(currentDir).absolutePath();
        const QString manifestPath = QDir(currentDir).filePath(QStringLiteral("sq.version"));
        const QString realUpdate = QDir(rootDir).filePath(QStringLiteral("Update.exe"));
        if (!QFileInfo::exists(manifestPath) || !QFileInfo::exists(realUpdate)) {
            *error = QStringLiteral("This copy of RentaPC is not a Velopack install.");
            return false;
        }
        const QString stagingDir =
            QDir(QStandardPaths::writableLocation(QStandardPaths::TempLocation))
                .filePath(QStringLiteral("rentapc-update-%1")
                              .arg(QUuid::createUuid().toString(QUuid::WithoutBraces)));
        m_stagingDir = stagingDir;
        const QString packagesDir = QDir(stagingDir).filePath(QStringLiteral("packages"));
        const QString stagedUpdate = QDir(stagingDir).filePath(QStringLiteral("Update.exe"));
        if (!QDir().mkpath(packagesDir) || !QFile::copy(realUpdate, stagedUpdate)) {
            removeStagingFolder(m_stagingDir);
            m_stagingDir.clear();
            *error = QStringLiteral("The update could not be staged.");
            return false;
        }
        const auto fail = [&](const QString& message, bool cleanup) {
            release();
            if (cleanup) {
                removeStagingFolder(m_stagingDir);
                m_stagingDir.clear();
            }
            *error = message;
            return false;
        };

        const QByteArray rootBytes = QDir::toNativeSeparators(rootDir).toUtf8();
        const QByteArray updateBytes = QDir::toNativeSeparators(stagedUpdate).toUtf8();
        const QByteArray packagesBytes = QDir::toNativeSeparators(packagesDir).toUtf8();
        const QByteArray manifestBytes = QDir::toNativeSeparators(manifestPath).toUtf8();
        const QByteArray currentBytes = QDir::toNativeSeparators(currentDir).toUtf8();
        vpkc_locator_config_t locator = {};
        locator.RootAppDir = const_cast<char*>(rootBytes.constData());
        locator.UpdateExePath = const_cast<char*>(updateBytes.constData());
        locator.PackagesDir = const_cast<char*>(packagesBytes.constData());
        locator.ManifestPath = const_cast<char*>(manifestBytes.constData());
        locator.CurrentBinaryDir = const_cast<char*>(currentBytes.constData());
        locator.IsPortable = false;

        // Deltas cannot be selected on this path, but not because of this field: the staging
        // packages folder is empty, so Velopack finds no base package and always produces a full
        // update. At the pin (1.2.161) `manager.rs:220-221` only normalises 0 to the default and
        // never reads the value. `-1` is kept as the documented intent and as a belt-and-braces
        // setting documented by the header ("set to a negative number to disable deltas").
        vpkc_update_options_t options = {};
        options.AllowVersionDowngrade = false;
        options.ExplicitChannel = nullptr;
        options.MaximumDeltasBeforeFallback = -1;

        const std::string url = folder.toString(QUrl::StripTrailingSlash).toStdString();
        vpkc_update_source_t* source = vpkc_new_source_http_url(url.c_str());
        if (source == nullptr)
            return fail(lastError(), true);
        const bool created =
            vpkc_new_update_manager_with_source(source, &options, &locator, &m_manager);
        // The manager keeps its own reference to the source.
        vpkc_free_source(source);
        if (!created || m_manager == nullptr) {
            m_manager = nullptr;
            return fail(lastError(), true);
        }

        const vpkc_update_check_t check = vpkc_check_for_updates(m_manager, &m_info);
        if (check != UPDATE_AVAILABLE || m_info == nullptr || m_info->TargetFullRelease == nullptr) {
            return fail(check == UPDATE_ERROR
                            ? lastError()
                            : QStringLiteral("The update folder has no newer release."),
                        true);
        }
        const vpkc_asset_t* target = m_info->TargetFullRelease;
        const QString carriedVersion =
            QString::fromUtf8(target->Version != nullptr ? target->Version : "");
        const QString fileName =
            QString::fromUtf8(target->FileName != nullptr ? target->FileName : "");
        const QString manifestSha256 =
            target->SHA256 != nullptr ? QString::fromUtf8(target->SHA256) : QString();
        if (carriedVersion.compare(version, Qt::CaseInsensitive) != 0) {
            return fail(QStringLiteral("The update folder carries another release."), true);
        }
        if (!isPlainPackageFileName(fileName)) {
            return fail(QStringLiteral("The update folder names an unusable package."), true);
        }
        if (!ReleaseSignature::isSha256Hex(manifestSha256)
            || manifestSha256.compare(expectedSha256.trimmed(), Qt::CaseInsensitive) != 0) {
            // The manifest that drives Update.exe names a package other than the signed one.
            qCWarning(seathubVelopack) << "the update folder's manifest names another package for"
                                       << version;
            return fail(QStringLiteral("The update folder does not carry the signed release."), true);
        }

        std::function<void(int)> callback = progress;
        if (!vpkc_download_updates(m_manager, m_info, &onProgress, &callback))
            return fail(lastError(), true);

        // CR-01/CR-02: the bytes actually staged, not the manifest that described them. A package
        // that does not hash to the signed digest is removed with its staging folder, so it can never
        // be applied even if a later step tried.
        const QString packagePath = QDir(packagesDir).filePath(fileName);
        QString actualSha256;
        if (!packageMatchesSignedDigest(packagePath, expectedSha256, &actualSha256)) {
            qCWarning(seathubVelopack) << "the downloaded package did not match the signed digest for"
                                       << version;
            QFile::remove(packagePath);
            return fail(QStringLiteral("The downloaded update did not match the signed release."),
                        true);
        }
        *resolvedVersion = carriedVersion;
        *resolvedPackageSha256 = actualSha256;
        return true;
    }

    bool applyAfterExit(QString* error) override
    {
        if (m_manager == nullptr || m_info == nullptr || m_info->TargetFullRelease == nullptr) {
            *error = QStringLiteral("No downloaded release is waiting to be applied.");
            return false;
        }
        // Not silent: Velopack's own small window with its progress bar is the update experience
        // (ADR-0086). Restart: the updater relaunches SeatHub - the new version, or the old one when
        // the swap could not be made. The updater waits at most 60 s for this process to exit.
        if (!vpkc_wait_exit_then_apply_updates(m_manager, m_info->TargetFullRelease, false, true,
                                               nullptr, 0)) {
            *error = lastError();
            // WR-01 (delta review): the hand-off did not start, so the full package in %TEMP% is
            // dead weight. Remove it now; a successful hand-off keeps it, because Update.exe reads
            // it after this process exits.
            removeStagingFolder(m_stagingDir);
            m_stagingDir.clear();
            return false;
        }
        return true;
    }

private:
    void release()
    {
        if (m_info != nullptr) {
            vpkc_free_update_info(m_info);
            m_info = nullptr;
        }
        if (m_manager != nullptr) {
            vpkc_free_update_manager(m_manager);
            m_manager = nullptr;
        }
    }

    QString m_host;
    // WR-01 (delta review): the staging folder of the download this applier is carrying. Cleared
    // when the folder is removed (failed download or failed hand-off); a successful hand-off keeps
    // both, because Update.exe reads the package after this process exits.
    QString m_stagingDir;
    vpkc_update_manager_t* m_manager = nullptr;
    vpkc_update_info_t* m_info = nullptr;
};

} // namespace

void runStartupHook()
{
    vpkc_app_set_auto_apply_on_startup(false);
    vpkc_app_set_hook_before_uninstall(&beforeUninstall);
    vpkc_app_run(nullptr);
}

std::shared_ptr<UpdateApplier> createApplier(const QString& controlPlaneHost)
{
    return std::make_shared<VelopackApplier>(controlPlaneHost);
}

#else // no Velopack library in this build (the unit suites)

namespace {

class UnavailableApplier : public UpdateApplier
{
public:
    bool download(const QString&, const QString&, const QString&, const std::function<void(int)>&,
                  QString* resolvedVersion, QString* resolvedPackageSha256, QString* error) override
    {
        if (resolvedVersion != nullptr) *resolvedVersion = QString();
        if (resolvedPackageSha256 != nullptr) *resolvedPackageSha256 = QString();
        *error = QStringLiteral("This build has no Velopack updater.");
        return false;
    }
    bool applyAfterExit(QString* error) override
    {
        *error = QStringLiteral("This build has no Velopack updater.");
        return false;
    }
};

} // namespace

void runStartupHook() {}

std::shared_ptr<UpdateApplier> createApplier(const QString&)
{
    return std::make_shared<UnavailableApplier>();
}

#endif

} // namespace VelopackUpdater
