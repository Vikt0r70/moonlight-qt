#pragma once

#include <QString>
#include <QStringList>
#include <QUrl>

#include <functional>
#include <memory>

class QSettings;

// SeatHub's Velopack seam (ADR-0086, I-SEATHUB; update source `url-folder`, Velopack and vpk 1.2.161
// as docs/evidence/m001/velopack-proof.md recorded them).
//
// Velopack owns exactly two things here: downloading a release into a per-download staging folder
// outside the installation, and handing the verified package to `Update.exe`, which swaps the app
// folder after this process exits and relaunches SeatHub (a failed swap relaunches the old version).
// The applier hashes the staged bytes against the signed row's digest before the manager can be
// handed over. Everything else about an update stays in `UpdateFeedClient` (ADR-0077): the floor,
// the mandatory window, newer-is-current and the bounded retry (V34). Velopack has no
// minimum-version concept and is never asked about one.
//
// The Velopack C library (`Velopack.h`) is only compiled in when SEATHUB_VELOPACK is defined (the
// app build). The unit suites build without it and replace `UpdateApplier` with a fake, so no suite
// needs the library, a network or an installed copy of SeatHub.
namespace VelopackUpdater {

// ---- D-45: the state a real uninstall removes ---------------------------------------------------

// The two roots the state lives under: `%APPDATA%` and `%LOCALAPPDATA%`. The uninstall hook runs
// before any Qt application object exists, so it cannot ask QStandardPaths; the roots come from the
// environment and the organisation/application names are the ones `main()` sets.
struct D45Roots
{
    QString roaming;
    QString local;
};

// Exactly the D-45 state of I-SEATHUB and nothing else:
//   * `directories`  - `<roaming>\Seven Hills\SeatHub` (sign-in blobs, `telemetry.json`) and, under
//                      `<local>\Seven Hills\SeatHub`, the `crash-db`, `log-spool` and `update`
//                      folders. Never `<local>\Seven Hills\SeatHub` itself, never `Seven Hills`.
//   * `registryKey`  - `Software\Seven Hills\SeatHub` under HKEY_CURRENT_USER (the Settings and the
//                      pairing certificate and key).
struct D45State
{
    QStringList directories;
    QString registryKey;
};

D45Roots d45RootsFromEnvironment();
D45State d45State(const D45Roots& roots);

using RegistryRemover = std::function<bool(const QString& subKeyUnderCurrentUser)>;
// The default remover: `RegDeleteTreeW(HKEY_CURRENT_USER, key)` on Windows. A missing key counts as
// removed.
bool removeCurrentUserKey(const QString& subKey);

// Removes the D-45 state. Returns true when nothing of it is left. It never shows a window and never
// throws (Velopack gives the hook 30 s and no UI); a failure to remove one item does not stop the others.
bool removeD45State(const D45Roots& roots, const RegistryRemover& removeKey);

// ---- startup ---------------------------------------------------------------------------------

// The first statement of `main()` (the C-API equivalent of `VelopackApp::Build().Run()`): handles the
// install, update and uninstall hook invocations Velopack makes by relaunching this exe, and may not
// return. It also registers the before-uninstall hook above. Auto-apply on startup is switched off:
// whether and when an update is applied is decided by `UpdateFeedClient`, never by a leftover
// download. A no-op in a build without the Velopack library.
void runStartupHook();

// ---- download and apply (the seam) -----------------------------------------------------------------

class UpdateApplier
{
public:
    virtual ~UpdateApplier() = default;

    // Blocking; runs on a worker thread. Resolves the newest release in `feedFolderUrl`, downloads
    // it into a fresh per-download staging folder and reports progress 0..100 (from that same
    // thread). `expectedVersion` and `expectedSha256` are the values the authenticated feed row
    // named (REL-06): the applier refuses a folder that carries another version or a manifest that
    // names another package, and it hashes the actual staged file before returning, so only bytes
    // that equal the signed digest are ever handed to `applyAfterExit`. Velopack's own check
    // compares the bytes to its downloaded manifest, which a feed that was rewritten can change;
    // this check compares them to the signed row. Full packages only: deltas are disabled and a
    // cache hit is not trusted. `resolvedVersion` is the version the folder actually carries and
    // `resolvedPackageSha256` the digest of the staged bytes. False with `error` set on any
    // failure; nothing about the install changes and unverified bytes are removed.
    virtual bool download(const QString& feedFolderUrl, const QString& expectedVersion,
                          const QString& expectedSha256, const std::function<void(int)>& progress,
                          QString* resolvedVersion, QString* resolvedPackageSha256,
                          QString* error) = 0;

    // Hands the downloaded release to `Update.exe`, which waits for this process to exit, replaces the
    // app folder and relaunches SeatHub. True when the hand-off started: the caller must then exit
    // promptly. False leaves the running version exactly as it was.
    virtual bool applyAfterExit(QString* error) = 0;
};

// The real applier (the app build) or one that refuses every call (a build without the library).
// The real one only ever downloads from a folder that is https on `controlPlaneHost`.
std::shared_ptr<UpdateApplier> createApplier(const QString& controlPlaneHost);

// The release folder is the folder that holds the release row's `Setup.exe` (the feed serves
// Velopack's `releases.win.json` and the full package beside it).
QUrl feedFolderOf(const QUrl& setupUrl);
// The folder is only used when it is https on the control plane's own host - the same check the
// manual download address passes (client.md § Website links). A hostile feed row never points the
// updater anywhere else, and never at a local path.
bool isTrustedFeedFolder(const QUrl& folder, const QString& controlPlaneHost);

// The manifest's package file name must be a plain file name: no directory part, no `..`, no drive
// or UNC prefix. The applier joins it to its own staging folder, so anything else is refused.
bool isPlainPackageFileName(const QString& fileName);

// The actual bytes of the staged package against the digest the signed row named (REL-06). This is
// the check that does not depend on Velopack's manifest: `actualSha256` receives the hash of what is
// on disk, or is empty when the file cannot be read.
bool packageMatchesSignedDigest(const QString& path, const QString& expectedSha256,
                                QString* actualSha256);

// Removes one staging folder and everything in it, never following a link. A reparse point
// (junction, symlink, mount point) found at the folder or at any level below it is removed as the
// link itself; its target is never entered or touched. On Windows a junction is not a symlink to
// Qt, so the walk asks the file system for FILE_ATTRIBUTE_REPARSE_POINT instead of trusting Qt's
// directory checks. An empty path or an absent folder is nothing to remove and reports success.
bool removeStagingFolder(const QString& path);

// Starts the staging attempt of one download. `current` is the applier's own stage and `pending`
// the stages a previous attempt failed to remove. A hand-off that already started is refused with
// `error` set and nothing removed (Update.exe may be reading that package). Otherwise both are
// cleared and each recorded folder is removed: a successful removal is forgotten, a failed one is
// kept in `pending` so a later attempt can retry. Only paths the applier recorded are ever touched.
bool startStagingAttempt(bool handedOff, QString* current, QStringList* pending, QString* error);

// The QSettings key (inside the app's own settings group) that records the staging folder a
// successful hand-off left for Update.exe, so the next app start can remove it.
QString handedOffStagingPathKey();

// The QSettings key beside it that records the version being applied. The folder is only removed
// once that version is the one running: until then Update.exe may still be waiting to read the
// package, and a launch of the old version (the subcommands skip the instance guard) must keep it.
QString handedOffStagingVersionKey();

// Removes the recorded hand-off stage and clears the record only when the folder is gone and the
// version the record names is the one running. A failure keeps the record so the next start
// retries. A record that is not an absolute direct child of `stagingRoot` named
// `rentapc-update-<uuid>` is forgotten without deleting anything. `settings` is the app's settings;
// tests pass an isolated INI file. An empty `stagingRoot` means the user's temp folder; an empty
// `runningVersion` means this build's SeatHub version.
bool cleanHandedOffStaging(QSettings* settings, const QString& stagingRoot = QString(),
                           const QString& runningVersion = QString());

} // namespace VelopackUpdater
