/*****************************************************************************
 * SeatHub fork - install-time reporting choice (ADR-0107, T021): the on-disk format the RentaPC
 * setup window writes and the app reads (`reporting_consent_store.h`), the one switch every covered
 * sender asks (`ReportingConsent::coveredUploadsAllowed()`), the silent-install rule, the
 * notice-version re-ask rule, and the proof that Sentry is never initialised without a recorded
 * "send". The senders that sit behind the switch have their own cases next to their own suites
 * (tst_log_shipper, tst_facade_wiring); this suite owns the store and the switch.
 *
 * Every test points the store at a private per-process registry key, never the real
 * `HKCU\Software\Seven Hills\SeatHub\Reporting`.
 *
 * Build recipe (nothing is on PATH machine-wide - Qt and MSVC are both absolute):
 *   call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
 *   set PATH=C:\Qt\6.11.2\msvc2022_64\bin;C:\Qt\Tools\Ninja;%PATH%
 *   cd tests && qmake tst_reporting_consent.pro && jom && tst_reporting_consent.exe -o tst_reporting_consent-out.txt,txt
 *****************************************************************************/

// T094: the notice-version change-list test opens the real native notice window, the same way
// reporting_consent.cpp does, so this translation unit needs its definitions too.
#define RENTAPC_CONSENT_WINDOW 1

#include <QtTest>

#include <QColor>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonObject>
#include <QMap>
#include <QRegularExpression>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QTemporaryDir>
#include <QVector>

#include <functional>

#define SDL_MAIN_HANDLED
#include <SDL.h>

#include "seathub/reporting_consent.h"
#include "seathub/telemetry.h"

#ifdef _WIN32
#include <windows.h>

// The same Common Controls 6 manifest the setup program carries (main.cpp), so the controls in the
// pictures are the ones the setup window draws.
#pragma comment(linker, "\"/manifestdependency:type='win32' name='Microsoft.Windows.Common-Controls' " \
                        "version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' " \
                        "language='*'\"")

#include "native_picture.h"
#endif

using reporting_consent_store::Record;

namespace {

std::wstring testKeyParent()
{
    return L"Software\\Seven Hills\\SeatHubConsentTest-"
        + std::to_wstring(static_cast<unsigned long long>(QCoreApplication::applicationPid()));
}

// ---- Bootstrapper visible-string audit (T083) -------------------------------------------------
// The setup file is a Win32 program that cannot link into this suite, so the audit reads its
// production sources as text. Source tests are not a readback of the built PE or of the installed
// window; docs/bootstrapper-visible-audit.md gives the T030 readback procedure for those.

struct AuditLiteral
{
    QString raw;       // spelling between the quotes, adjacent literals merged, escapes untouched
    bool wide = false;
};

struct AuditScan
{
    QString code;                  // comments and preprocessor lines removed, literals -> @LIT<n>@
    QVector<AuditLiteral> literals;
};

struct AuditRow
{
    QString id, kind, source, key, expected, authority;
};

bool isIdentChar(QChar c)
{
    return c.isLetterOrNumber() || c == QLatin1Char('_');
}

AuditScan scanCpp(const QString& src)
{
    AuditScan out;
    const int n = src.size();
    int i = 0;
    bool lineStart = true;

    const auto readString = [&](int& p) {
        QString raw;
        ++p; // opening quote
        while (p < n && src[p] != QLatin1Char('"')) {
            if (src[p] == QLatin1Char('\\') && p + 1 < n) {
                raw += src[p++];
            }
            raw += src[p++];
        }
        ++p; // closing quote
        return raw;
    };
    const auto skipSpace = [&](int p) {
        while (p < n && src[p].isSpace()) {
            ++p;
        }
        return p;
    };

    while (i < n) {
        const QChar c = src[i];
        if (c == QLatin1Char('\n')) {
            out.code += c;
            lineStart = true;
            ++i;
            continue;
        }
        if (lineStart && c.isSpace()) {
            out.code += c;
            ++i;
            continue;
        }
        if (lineStart && c == QLatin1Char('#')) {
            // Preprocessor line (with backslash continuations): never user-visible text.
            while (i < n && !(src[i] == QLatin1Char('\n') && src[i - 1] != QLatin1Char('\\'))) {
                ++i;
            }
            continue;
        }
        lineStart = false;
        if (c == QLatin1Char('/') && i + 1 < n && src[i + 1] == QLatin1Char('/')) {
            while (i < n && src[i] != QLatin1Char('\n')) {
                ++i;
            }
            continue;
        }
        if (c == QLatin1Char('/') && i + 1 < n && src[i + 1] == QLatin1Char('*')) {
            const int end = src.indexOf(QStringLiteral("*/"), i + 2);
            i = end < 0 ? n : end + 2;
            out.code += QLatin1Char(' ');
            continue;
        }
        if (c == QLatin1Char('\'')) {
            ++i;
            while (i < n && src[i] != QLatin1Char('\'')) {
                if (src[i] == QLatin1Char('\\')) {
                    ++i;
                }
                ++i;
            }
            ++i;
            out.code += QStringLiteral("''");
            continue;
        }
        const bool wide = c == QLatin1Char('L') && i + 1 < n && src[i + 1] == QLatin1Char('"')
            && (i == 0 || !isIdentChar(src[i - 1]));
        if (wide || c == QLatin1Char('"')) {
            AuditLiteral lit;
            lit.wide = wide;
            int p = wide ? i + 1 : i;
            lit.raw = readString(p);
            for (;;) {
                const int q = skipSpace(p);
                if (q + 1 < n && src[q] == QLatin1Char('L') && src[q + 1] == QLatin1Char('"')) {
                    p = q + 1;
                } else if (q < n && src[q] == QLatin1Char('"')) {
                    p = q;
                } else {
                    break;
                }
                lit.raw += readString(p);
            }
            out.code += QStringLiteral("@LIT%1@").arg(out.literals.size());
            out.literals.append(lit);
            i = p;
            continue;
        }
        out.code += c;
        ++i;
    }
    return out;
}

// A cell wrapped in backticks keeps its inner spaces (the separators are space-padded).
QString unwrapCell(const QString& cell)
{
    const QString t = cell.trimmed();
    if (t.size() >= 2 && t.startsWith(QLatin1Char('`')) && t.endsWith(QLatin1Char('`'))) {
        return t.mid(1, t.size() - 2);
    }
    return t;
}

QString forkRoot()
{
    QDir dir(QCoreApplication::applicationDirPath());
    for (int i = 0; i < 8; ++i) {
        if (QFile::exists(dir.filePath(QStringLiteral("installer/bootstrapper/bootstrapper.rc")))) {
            return dir.absolutePath();
        }
        if (!dir.cdUp()) {
            break;
        }
    }
    return {};
}

bool readText(const QString& root, const QString& rel, QString* text)
{
    QFile f(QDir(root).filePath(rel));
    if (!f.open(QIODevice::ReadOnly)) {
        return false;
    }
    *text = QString::fromUtf8(f.readAll());
    if (text->startsWith(QChar(0xFEFF))) {
        text->remove(0, 1);
    }
    text->replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    return true;
}

#ifdef _WIN32
// ---- Notice-window driver (T094) ----------------------------------------------------------------
// The notice window blocks in its own message loop, so the "customer" is a timer on that same
// thread: it fires inside the loop, reads what the real controls show, optionally flips the box,
// then presses OK or closes the window, exactly as the window's own handlers expect.

namespace window = reporting_consent_window;

struct NoticeDrive
{
    bool flipBox = false; // the customer clicks the box before answering
    bool close = false;   // the customer closes the window instead of pressing OK

    bool seen = false;
    bool headingDrawn = false;
    QString heading;
    QString items;
    bool boxBefore = false;
    bool boxAfter = false;
    bool warningAfter = false;
    int ticks = 0;
};

NoticeDrive* g_drive = nullptr;

BOOL CALLBACK findNotice(HWND hwnd, LPARAM out)
{
    wchar_t cls[64] = {};
    GetClassNameW(hwnd, cls, 64);
    if (wcscmp(cls, L"RentaPCReportingNotice") == 0) {
        *reinterpret_cast<HWND*>(out) = hwnd;
        return FALSE;
    }
    return TRUE;
}

QString childText(HWND parent, int id)
{
    HWND child = GetDlgItem(parent, id);
    wchar_t text[1024] = {};
    if (child) {
        GetWindowTextW(child, text, 1024);
    }
    return QString::fromWCharArray(text);
}

VOID CALLBACK driveTick(HWND, UINT, UINT_PTR, DWORD)
{
    NoticeDrive& d = *g_drive;
    if (d.seen) {
        return;
    }
    HWND notice = nullptr;
    EnumThreadWindows(GetCurrentThreadId(), findNotice, reinterpret_cast<LPARAM>(&notice));
    if (!notice) {
        if (++d.ticks > 250) {
            PostQuitMessage(0); // never opened: end the loop instead of hanging the suite
        }
        return;
    }
    d.seen = true;
    namespace ids = window::detail;
    d.headingDrawn = GetDlgItem(notice, ids::kIdChangesHead) != nullptr;
    d.heading = childText(notice, ids::kIdChangesHead);
    d.items = childText(notice, ids::kIdChanges);
    HWND box = GetDlgItem(notice, ids::kIdCheck);
    d.boxBefore = SendMessageW(box, BM_GETCHECK, 0, 0) == BST_CHECKED;
    if (d.flipBox) {
        SendMessageW(box, BM_CLICK, 0, 0);
    }
    d.boxAfter = SendMessageW(box, BM_GETCHECK, 0, 0) == BST_CHECKED;
    d.warningAfter = IsWindowVisible(GetDlgItem(notice, ids::kIdWarn)) != FALSE;
    if (d.close) {
        SendMessageW(notice, WM_CLOSE, 0, 0);
    } else {
        SendMessageW(notice, WM_COMMAND, MAKEWPARAM(IDOK, BN_CLICKED), 0);
    }
}

// Runs `show` (which opens the notice window on this thread) with the customer driver attached.
template <typename Show>
auto withCustomer(NoticeDrive* drive, Show show)
{
    g_drive = drive;
    const UINT_PTR timer = SetTimer(nullptr, 0, 20, driveTick);
    auto result = show();
    KillTimer(nullptr, timer);
    // show() can return before it reads the WM_QUIT its own WM_DESTROY posted; left in the queue it
    // would end the next window's loop at once, so each run drains it.
    MSG quit;
    while (PeekMessageW(&quit, nullptr, WM_QUIT, WM_QUIT, PM_REMOVE)) {
    }
    g_drive = nullptr;
    return result;
}

// ---- Step driver for the look tests (10-08) ------------------------------------------------------
// Tab, Enter and Esc must pass the window's own message loop, so the driver posts keys with
// PostMessageW and acts on later timer ticks (20 ms apart), one step per tick.

using TickFn = std::function<void(HWND, int)>;

TickFn* g_tickFn = nullptr;
int g_tickIndex = 0;
int g_tickWaits = 0;

VOID CALLBACK stepTick(HWND, UINT, UINT_PTR, DWORD)
{
    HWND notice = nullptr;
    EnumThreadWindows(GetCurrentThreadId(), findNotice, reinterpret_cast<LPARAM>(&notice));
    if (!notice) {
        if (++g_tickWaits > 250) {
            PostQuitMessage(0);
        }
        return;
    }
    if (g_tickFn) {
        (*g_tickFn)(notice, g_tickIndex++);
    }
}

template <typename Show>
auto withSteps(TickFn tick, Show show)
{
    g_tickFn = &tick;
    g_tickIndex = 0;
    g_tickWaits = 0;
    const UINT_PTR timer = SetTimer(nullptr, 0, 20, stepTick);
    auto result = show();
    KillTimer(nullptr, timer);
    MSG quit;
    while (PeekMessageW(&quit, nullptr, WM_QUIT, WM_QUIT, PM_REMOVE)) {
    }
    g_tickFn = nullptr;
    return result;
}

QString noticeTitle(HWND notice)
{
    wchar_t title[256] = {};
    GetWindowTextW(notice, title, 256);
    return QString::fromWCharArray(title);
}

// Works for the window text of every control here, including the RichEdit notice box.
QString controlText(HWND control)
{
    if (!control) {
        return {};
    }
    wchar_t text[8192] = {};
    SendMessageW(control, WM_GETTEXT, 8192, reinterpret_cast<LPARAM>(text));
    return QString::fromWCharArray(text);
}

int focusedId(HWND notice)
{
    HWND focused = GetFocus();
    return focused && IsChild(notice, focused) ? GetDlgCtrlID(focused) : 0;
}

bool hasArabic(const QString& text)
{
    for (const QChar c : text) {
        if (c.unicode() >= 0x0600 && c.unicode() <= 0x06FF) {
            return true;
        }
    }
    return false;
}

// The setup window as main.cpp builds it: ticked by default, Install and Cancel, the two notice
// paragraphs in the box.
window::Spec setupSpec(std::wstring* notice)
{
    *notice = std::wstring(window::strings::kNoticeEn) + L"\r\n\r\n" + window::strings::kNoticeAr;
    window::Spec spec = window::strings::baseSpec(true);
    spec.noticeText = notice->c_str();
    spec.primary = L"Install";
    spec.hasCancel = true;
    spec.cancel = L"Cancel";
    return spec;
}

// Test-local, clearly synthetic: the real package ships notice version one and no change list.
const wchar_t* const kSyntheticChanges[] = { L"Synthetic change one", L"Synthetic change two" };
constexpr int kSyntheticChangeCount = 2;

void checkRenderedChangeList(const NoticeDrive& drive)
{
    QVERIFY2(drive.seen, "the notice window never opened");
    QVERIFY2(drive.headingDrawn, "a nonempty change list must draw the What changed heading");
    QCOMPARE(drive.heading, QStringLiteral("What changed"));
    const QString bullet = QString(QChar(0x2022)) + QLatin1Char(' ');
    QCOMPARE(drive.items.split(QStringLiteral("\r\n"), Qt::SkipEmptyParts),
             (QStringList{ bullet + QStringLiteral("Synthetic change one"),
                           bullet + QStringLiteral("Synthetic change two") }));
}
#endif

} // namespace

namespace ids = reporting_consent_window::detail;

class TstReportingConsent : public QObject
{
    Q_OBJECT

private slots:
    void init()
    {
        reporting_consent_store::setKeyPathForTests(testKeyParent() + L"\\Reporting");
        reporting_consent_store::clear();
        ReportingConsent::setStateForTests(false, Record{});
    }

    void cleanupTestCase()
    {
        reporting_consent_store::clear();
#ifdef _WIN32
        RegDeleteTreeW(HKEY_CURRENT_USER, testKeyParent().c_str());
#endif
        ReportingConsent::setStateForTests(false, Record{});
    }

    // --- (g) the value in the format the setup window writes reads back exactly -----------------

    void aValueTheSetupWindowWritesReadsBackExactly()
    {
        QVERIFY(!reporting_consent_store::read().recorded);

        QVERIFY(reporting_consent_store::write(false, 7));
        Record record = reporting_consent_store::read();
        QVERIFY(record.recorded);
        QVERIFY(!record.send);
        QCOMPARE(record.noticeVersion, 7u);

        QVERIFY(reporting_consent_store::write(true, 1));
        record = reporting_consent_store::read();
        QVERIFY(record.recorded);
        QVERIFY(record.send);
        QCOMPARE(record.noticeVersion, 1u);
    }

    void aChoiceWithoutAKnownValueIsNoChoice()
    {
#ifdef _WIN32
        HKEY key = nullptr;
        QCOMPARE(RegCreateKeyExW(HKEY_CURRENT_USER, (testKeyParent() + L"\\Reporting").c_str(), 0,
                                 nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr),
                 static_cast<LONG>(ERROR_SUCCESS));
        const DWORD bogus = 9;
        RegSetValueExW(key, L"Choice", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&bogus),
                       sizeof(bogus));
        RegCloseKey(key);
        QVERIFY(!reporting_consent_store::read().recorded);
        ReportingConsent::loadFromStore();
        QVERIFY(!ReportingConsent::coveredUploadsAllowed());
#endif
    }

    // --- (h) a silent run never overwrites a recorded choice -----------------------------------

    void silentRunKeepsRecordedChoice()
    {
        // Recorded "do not send" at an older notice version: a silent install over it changes nothing.
        QVERIFY(reporting_consent_store::write(false, 3));
        QVERIFY(!reporting_consent_store::recordSilentDefaultIfNoChoice());
        Record record = reporting_consent_store::read();
        QVERIFY(record.recorded);
        QVERIFY(!record.send);
        QCOMPARE(record.noticeVersion, 3u);

        // Recorded "send" at an older notice version: its version is kept too, so the app still asks.
        QVERIFY(reporting_consent_store::write(true, 0));
        QVERIFY(!reporting_consent_store::recordSilentDefaultIfNoChoice());
        record = reporting_consent_store::read();
        QVERIFY(record.send);
        QCOMPARE(record.noticeVersion, 0u);

        // Only an empty store takes the silent default: send, at the current notice version.
        reporting_consent_store::clear();
        QVERIFY(reporting_consent_store::recordSilentDefaultIfNoChoice());
        record = reporting_consent_store::read();
        QVERIFY(record.recorded);
        QVERIFY(record.send);
        QCOMPARE(record.noticeVersion, reporting_consent_store::kCurrentNoticeVersion);
    }

    // --- (f) no recorded choice: nothing covered, and the app asks ------------------------------

    void noRecordedChoiceSendsNothingCoveredAndAsks()
    {
        ReportingConsent::loadFromStore();
        QVERIFY(!ReportingConsent::choiceRecorded());
        QVERIFY(!ReportingConsent::coveredUploadsAllowed());
        QVERIFY(ReportingConsent::needsAsk());
    }

    void aRecordedSendAllowsCoveredUploads()
    {
        QVERIFY(reporting_consent_store::write(true, reporting_consent_store::kCurrentNoticeVersion));
        ReportingConsent::loadFromStore();
        QVERIFY(ReportingConsent::coveredUploadsAllowed());
        QVERIFY(!ReportingConsent::needsAsk());
    }

    void aRecordedDoNotSendBlocksCoveredUploads()
    {
        QVERIFY(reporting_consent_store::write(false, reporting_consent_store::kCurrentNoticeVersion));
        ReportingConsent::loadFromStore();
        QVERIFY(!ReportingConsent::coveredUploadsAllowed());
        QVERIFY(!ReportingConsent::needsAsk());
    }

    // Suites that exercise a sender without main() never load; they keep behaving as before.
    void beforeTheStateIsLoadedTheSwitchDoesNotBlockLegacySuites()
    {
        QVERIFY(ReportingConsent::coveredUploadsAllowed());
        QVERIFY(!ReportingConsent::needsAsk());
    }

    // --- (b) an update keeps an unticked choice -------------------------------------------------

    void aNewProcessOverTheKeptValueKeepsOff()
    {
        QVERIFY(reporting_consent_store::write(false, reporting_consent_store::kCurrentNoticeVersion));
        ReportingConsent::loadFromStore();
        QVERIFY(!ReportingConsent::coveredUploadsAllowed());

        // "Update": the app folder is replaced and a new process starts; the per-user value stays.
        ReportingConsent::setStateForTests(false, Record{});
        ReportingConsent::loadFromStore();
        QVERIFY(!ReportingConsent::coveredUploadsAllowed());
        QVERIFY(!reporting_consent_store::read().send);
    }

    // --- (e) the notice version -----------------------------------------------------------------

    void aHigherNoticeVersionAsksAgainWithThePreviousChoiceInForce()
    {
        const unsigned stored = 1;
        const unsigned package = stored + 1;

        QVERIFY(reporting_consent_store::write(false, stored));
        ReportingConsent::loadFromStore();
        QVERIFY(ReportingConsent::needsAsk(package));
        QVERIFY(!ReportingConsent::coveredUploadsAllowed()); // unticked stays unticked until answered

        QVERIFY(reporting_consent_store::write(true, stored));
        ReportingConsent::loadFromStore();
        QVERIFY(ReportingConsent::needsAsk(package));
        QVERIFY(ReportingConsent::coveredUploadsAllowed()); // ticked stays ticked until answered

        // Answering records the answer against the new version; the same version never asks again.
        QVERIFY(ReportingConsent::recordChoice(false, package));
        QVERIFY(!ReportingConsent::needsAsk(package));
        QVERIFY(!ReportingConsent::coveredUploadsAllowed());
        QCOMPARE(reporting_consent_store::read().noticeVersion, package);
    }

    void theSameNoticeVersionNeverAsks()
    {
        QVERIFY(reporting_consent_store::write(true, 4));
        ReportingConsent::loadFromStore();
        QVERIFY(!ReportingConsent::needsAsk(4));
        QVERIFY(!ReportingConsent::needsAsk(3));
    }

    void aNoticeVersionAboveThePackageNeverAsks()
    {
        // A downgraded package (older notice) must not turn a recorded choice into "ask".
        QVERIFY(reporting_consent_store::write(false, 9));
        ReportingConsent::loadFromStore();
        QVERIFY(!ReportingConsent::needsAsk(8));
        QVERIFY(!ReportingConsent::coveredUploadsAllowed());
    }

    // T094: a nonempty "What changed" list really renders in the native window. The package only
    // ships notice version one, so version two and its change items are synthetic and test-local.
    void noticeVersionTwoRendersChangeListAndPreservesPriorChoice_data()
    {
        QTest::addColumn<bool>("priorSend");
        QTest::addColumn<bool>("flipBox");
        QTest::addColumn<bool>("close");
        QTest::addColumn<bool>("expectAnswered");
        QTest::addColumn<bool>("expectSend");
        QTest::newRow("off, left unticked, OK") << false << false << false << true << false;
        QTest::newRow("on, left ticked, OK") << true << false << false << true << true;
        QTest::newRow("off, ticked, OK") << false << true << false << true << true;
        QTest::newRow("on, unticked, OK") << true << true << false << true << false;
        QTest::newRow("off, window closed") << false << false << true << false << false;
        QTest::newRow("on, window closed") << true << false << true << false << true;
    }

    void noticeVersionTwoRendersChangeListAndPreservesPriorChoice()
    {
#ifdef _WIN32
        QFETCH(bool, priorSend);
        QFETCH(bool, flipBox);
        QFETCH(bool, close);
        QFETCH(bool, expectAnswered);
        QFETCH(bool, expectSend);

        const unsigned stored = reporting_consent_store::kCurrentNoticeVersion;
        const unsigned versionTwo = stored + 1;

        QVERIFY(reporting_consent_store::write(priorSend, stored));
        ReportingConsent::loadFromStore();
        QVERIFY(ReportingConsent::needsAsk(versionTwo));
        QCOMPARE(ReportingConsent::coveredUploadsAllowed(), priorSend); // in force until answered

        // The same spec the app's re-ask builds (reporting_consent.cpp), with the synthetic list.
        const Record previous = reporting_consent_store::read();
        const std::wstring notice = std::wstring(window::strings::kNoticeEn) + L"\r\n\r\n"
            + window::strings::kNoticeAr;
        window::Spec spec = window::strings::baseSpec(previous.recorded ? previous.send : true);
        spec.noticeText = notice.c_str();
        spec.changes = kSyntheticChanges;
        spec.changeCount = kSyntheticChangeCount;
        spec.primary = L"Continue";

        NoticeDrive drive;
        drive.flipBox = flipBox;
        drive.close = close;
        const window::Result result = withCustomer(&drive, [&] { return window::show(spec); });

        checkRenderedChangeList(drive);
        if (QTest::currentTestFailed()) {
            return;
        }
        QCOMPARE(drive.boxBefore, priorSend);          // the previous choice is pre-selected
        QCOMPARE(drive.boxAfter, expectSend);
        QCOMPARE(drive.warningAfter, !drive.boxAfter); // the red warning follows the box
        QCOMPARE(result.answered, expectAnswered);

        if (!expectAnswered) {
            // Closing answers nothing: nothing is recorded, the old choice stays, the app asks again.
            const Record kept = reporting_consent_store::read();
            QCOMPARE(kept.send, priorSend);
            QCOMPARE(kept.noticeVersion, stored);
            ReportingConsent::loadFromStore();
            QVERIFY(ReportingConsent::needsAsk(versionTwo));
            QCOMPARE(ReportingConsent::coveredUploadsAllowed(), priorSend);
            return;
        }

        QCOMPARE(result.send, expectSend);
        QVERIFY(ReportingConsent::recordChoice(result.send, versionTwo));
        QVERIFY(!ReportingConsent::needsAsk(versionTwo));
        QCOMPARE(ReportingConsent::coveredUploadsAllowed(), expectSend);

        const Record saved = reporting_consent_store::read();
        QVERIFY(saved.recorded);
        QCOMPARE(saved.send, expectSend);
        QCOMPARE(saved.noticeVersion, versionTwo);

        // A new process over the saved value does not ask a second time.
        ReportingConsent::setStateForTests(false, Record{});
        ReportingConsent::loadFromStore();
        QVERIFY(!ReportingConsent::needsAsk(versionTwo));
        QCOMPARE(ReportingConsent::coveredUploadsAllowed(), expectSend);
#else
        QSKIP("the notice window is Windows-only");
#endif
    }

    // The app's own re-ask entry point hands the change list to that same window.
    void askAtStartupRendersTheChangeListItIsGiven()
    {
#ifdef _WIN32
        QVERIFY(reporting_consent_store::write(false, 0));
        ReportingConsent::loadFromStore();

        NoticeDrive drive;
        const bool answered = withCustomer(
            &drive, [] { return ReportingConsent::askAtStartup(kSyntheticChanges, kSyntheticChangeCount); });

        checkRenderedChangeList(drive);
        if (QTest::currentTestFailed()) {
            return;
        }
        QVERIFY(!drive.boxBefore); // the previous "do not send" is what the box starts at
        QVERIFY(answered);
        const Record saved = reporting_consent_store::read();
        QVERIFY(saved.recorded);
        QVERIFY(!saved.send);
        QCOMPARE(saved.noticeVersion, reporting_consent_store::kCurrentNoticeVersion);
#else
        QSKIP("the notice window is Windows-only");
#endif
    }

    // ---- 10-08: the native setup window in the new look -----------------------------------------

    // The window the setup file opens: 540 wide inside, title RentaPC setup, the notice box 220
    // high, the words English only, the icon set, focus on Install and the Tab order box, link,
    // Cancel, Install. It saves i1-first (ticked) and i1-unticked (box unticked, warning shown).
    void theSetupWindowIsTheDrawnOne()
    {
#ifdef _WIN32
        std::wstring notice;
        const window::Spec spec = setupSpec(&notice);

        int clientWidth = 0;
        int noticeHeight = 0;
        QString title;
        QString checkLabel, linkLabel, installLabel, cancelLabel;
        int focusFirst = 0;
        bool iconBig = false;
        bool iconSmall = false;
        bool pictureFirst = false;
        bool pictureUnticked = false;
        bool warningWhileTicked = true;
        bool warningWhileUnticked = false;
        bool boxUnticked = false;
        QStringList tabOrder;

        const window::Result result = withSteps([&](HWND w, int tick) {
            if (tick == 0) {
                RECT client = {};
                GetClientRect(w, &client);
                clientWidth = client.right - client.left;
                title = noticeTitle(w);
                HWND box = GetDlgItem(w, ids::kIdNotice);
                RECT boxRect = {};
                GetWindowRect(box, &boxRect);
                noticeHeight = boxRect.bottom - boxRect.top;
                checkLabel = controlText(GetDlgItem(w, ids::kIdCheck));
                linkLabel = controlText(GetDlgItem(w, ids::kIdLink));
                installLabel = controlText(GetDlgItem(w, IDOK));
                cancelLabel = controlText(GetDlgItem(w, IDCANCEL));
                iconBig = SendMessageW(w, WM_GETICON, ICON_BIG, 0) != 0;
                iconSmall = SendMessageW(w, WM_GETICON, ICON_SMALL, 0) != 0;
                focusFirst = focusedId(w);
                warningWhileTicked = IsWindowVisible(GetDlgItem(w, ids::kIdWarn)) != FALSE;
                pictureFirst = saveNativePicture(w, QStringLiteral("i1-first"));
                SendMessageW(GetDlgItem(w, ids::kIdCheck), BM_CLICK, 0, 0); // untick for the second picture
            } else if (tick == 1) {
                boxUnticked = SendMessageW(GetDlgItem(w, ids::kIdCheck), BM_GETCHECK, 0, 0) == BST_UNCHECKED;
                warningWhileUnticked = IsWindowVisible(GetDlgItem(w, ids::kIdWarn)) != FALSE;
                pictureUnticked = saveNativePicture(w, QStringLiteral("i1-unticked"));
                SendMessageW(GetDlgItem(w, ids::kIdCheck), BM_CLICK, 0, 0); // tick it back
                HWND focused = GetFocus();
                PostMessageW(focused ? focused : w, WM_KEYDOWN, VK_TAB, 0);
            } else if (tick >= 2 && tick <= 5) {
                tabOrder.append(QString::number(focusedId(w)));
                if (tick < 5) {
                    HWND focused = GetFocus();
                    PostMessageW(focused ? focused : w, WM_KEYDOWN, VK_TAB, 0);
                } else {
                    SendMessageW(w, WM_CLOSE, 0, 0);
                }
            }
        }, [&] { return window::show(spec); });

        QVERIFY(!result.answered);
        QCOMPARE(clientWidth, 540);
        QCOMPARE(title, QStringLiteral("RentaPC setup"));
        QCOMPARE(noticeHeight, 220);
        QCOMPARE(checkLabel, QStringLiteral("send crash reports, logs and session evidence"));
        QCOMPARE(linkLabel, QStringLiteral("What we collect ") + QChar(0x2197));
        QCOMPARE(installLabel, QStringLiteral("Install"));
        QCOMPARE(cancelLabel, QStringLiteral("Cancel"));
        QCOMPARE(focusFirst, static_cast<int>(IDOK));
        QVERIFY2(iconBig, "the window has no large icon (bootstrapper.rc 1 ICON, or RC_ICONS)");
        QVERIFY2(iconSmall, "the window has no small icon");
        QVERIFY2(pictureFirst, "the first setup picture was not saved");
        QVERIFY2(pictureUnticked, "the unticked setup picture was not saved");
        QVERIFY2(!warningWhileTicked, "the warning must not show while the box is ticked");
        QVERIFY2(boxUnticked, "clicking the box must untick it");
        QVERIFY2(warningWhileUnticked, "the warning must show while the box is unticked");
        QCOMPARE(tabOrder.join(QLatin1Char(',')),
                 QStringLiteral("%1,%2,%3,%4")
                     .arg(ids::kIdCheck)
                     .arg(ids::kIdLink)
                     .arg(IDCANCEL)
                     .arg(IDOK));
#else
        QSKIP("the notice window is Windows-only");
#endif
    }

    // Arabic letters appear in the notice box only, and the notice's Arabic paragraph is right to
    // left (PFE_RTLPARA).
    void onlyTheNoticeHasArabic()
    {
#ifdef _WIN32
        std::wstring notice;
        const window::Spec spec = setupSpec(&notice);

        bool checked = false;
        QString title;
        QStringList arabicOutside;
        bool noticeHasArabic = false;
        bool arabicFound = false;
        bool arabicRtl = false;
        bool englishFound = false;
        bool englishRtl = true;

        const auto paragraphRtl = [](HWND box, const std::wstring& needle, bool* found) {
            FINDTEXTEXW find = {};
            find.chrg.cpMin = 0;
            find.chrg.cpMax = -1;
            find.lpstrText = needle.c_str();
            const LRESULT at = SendMessageW(box, EM_FINDTEXTEXW, FR_DOWN, reinterpret_cast<LPARAM>(&find));
            *found = at >= 0;
            if (at < 0) {
                return false;
            }
            CHARRANGE range = { find.chrgText.cpMin, find.chrgText.cpMin + 1 };
            SendMessageW(box, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&range));
            PARAFORMAT format = {};
            format.cbSize = sizeof(format);
            SendMessageW(box, EM_GETPARAFORMAT, 0, reinterpret_cast<LPARAM>(&format));
            return (format.dwMask & PFM_RTLPARA) != 0 && (format.wEffects & PFE_RTLPARA) != 0;
        };

        const window::Result result = withSteps([&](HWND w, int tick) {
            if (tick != 0) {
                return;
            }
            checked = true;
            title = noticeTitle(w);
            HWND box = GetDlgItem(w, ids::kIdNotice);
            for (HWND child = GetWindow(w, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT)) {
                if (child == box) {
                    continue;
                }
                const QString text = controlText(child);
                if (hasArabic(text)) {
                    arabicOutside.append(text);
                }
            }
            const QString boxText = controlText(box);
            noticeHasArabic = hasArabic(boxText);

            std::wstring arabicNeedle;
            for (const wchar_t c : notice) {
                if (c >= 0x0600 && c <= 0x06FF) {
                    arabicNeedle.push_back(c);
                    if (arabicNeedle.size() == 4) {
                        break;
                    }
                }
            }
            arabicRtl = paragraphRtl(box, arabicNeedle, &arabicFound);
            englishRtl = paragraphRtl(box, L"To fix", &englishFound);
            SendMessageW(w, WM_CLOSE, 0, 0);
        }, [&] { return window::show(spec); });

        QVERIFY(checked);
        QVERIFY(!result.answered);
        QVERIFY2(!hasArabic(title), "the window title must not hold Arabic");
        QVERIFY2(arabicOutside.isEmpty(),
                 qPrintable(QStringLiteral("Arabic outside the notice box: ") + arabicOutside.join(QStringLiteral(" | "))));
        QVERIFY2(noticeHasArabic, "the notice box must hold the Arabic notice");
        QVERIFY2(arabicFound, "the Arabic paragraph was not found in the notice box");
        QVERIFY2(arabicRtl, "the Arabic paragraph of the notice must be right to left (PFE_RTLPARA)");
        QVERIFY2(englishFound, "the English paragraph was not found in the notice box");
        QVERIFY2(!englishRtl, "the English paragraph of the notice must not be right to left");
#else
        QSKIP("the notice window is Windows-only");
#endif
    }

    // Enter on Cancel answers nothing, and so do Esc and the close cross: nothing is installed.
    void enterOnCancelInstallsNothing()
    {
#ifdef _WIN32
        std::wstring notice;
        const window::Spec spec = setupSpec(&notice);

        bool sentEnter = false;
        const window::Result enterResult = withSteps([&](HWND w, int tick) {
            if (tick == 0) {
                HWND cancel = GetDlgItem(w, IDCANCEL);
                SetFocus(cancel);
                PostMessageW(cancel, WM_KEYDOWN, VK_RETURN, 0);
                sentEnter = true;
            }
        }, [&] { return window::show(spec); });
        QVERIFY(sentEnter);
        QVERIFY2(!enterResult.answered, "Enter on Cancel must not answer");

        bool sentEscape = false;
        const window::Result escapeResult = withSteps([&](HWND w, int tick) {
            if (tick == 0) {
                SetFocus(GetDlgItem(w, IDOK));
                PostMessageW(w, WM_KEYDOWN, VK_ESCAPE, 0);
                sentEscape = true;
            }
        }, [&] { return window::show(spec); });
        QVERIFY(sentEscape);
        QVERIFY2(!escapeResult.answered, "Esc must not answer");

        bool sentClose = false;
        const window::Result closeResult = withSteps([&](HWND w, int tick) {
            if (tick == 0) {
                SendMessageW(w, WM_CLOSE, 0, 0);
                sentClose = true;
            }
        }, [&] { return window::show(spec); });
        QVERIFY(sentClose);
        QVERIFY2(!closeResult.answered, "the close cross must not answer");
#else
        QSKIP("the notice window is Windows-only");
#endif
    }

    // Enter on the tick box, or on the notice, installs with the box as it stands; the tick box is
    // not toggled by Enter.
    void enterOnTheTickBoxInstalls()
    {
#ifdef _WIN32
        std::wstring notice;
        const window::Spec spec = setupSpec(&notice);

        bool sentBox = false;
        const window::Result boxResult = withSteps([&](HWND w, int tick) {
            if (tick == 0) {
                HWND box = GetDlgItem(w, ids::kIdCheck);
                SetFocus(box);
                PostMessageW(box, WM_KEYDOWN, VK_RETURN, 0);
                sentBox = true;
            }
        }, [&] { return window::show(spec); });
        QVERIFY(sentBox);
        QVERIFY2(boxResult.answered, "Enter on the tick box must answer");
        QVERIFY2(boxResult.send, "Enter on the tick box must leave the box ticked");

        bool sentNotice = false;
        const window::Result noticeResult = withSteps([&](HWND w, int tick) {
            if (tick == 0) {
                HWND box = GetDlgItem(w, ids::kIdNotice);
                SetFocus(box);
                PostMessageW(box, WM_KEYDOWN, VK_RETURN, 0);
                sentNotice = true;
            }
        }, [&] { return window::show(spec); });
        QVERIFY(sentNotice);
        QVERIFY2(noticeResult.answered, "Enter on the notice must answer");
        QVERIFY2(noticeResult.send, "Enter on the notice must keep the box ticked");
#else
        QSKIP("the notice window is Windows-only");
#endif
    }

    // The in-app repeat notice: What changed, the list, one button Continue, focused. Saves i1-again.
    void theRepeatNoticeContinues()
    {
#ifdef _WIN32
        QVERIFY(reporting_consent_store::write(false, 0));
        ReportingConsent::loadFromStore();

        bool seen = false;
        bool headingDrawn = false;
        QString heading, items, okText;
        bool hasCancel = true;
        int focusId = 0;
        bool picture = false;

        const bool answered = withSteps([&](HWND w, int tick) {
            if (tick != 0) {
                return;
            }
            seen = true;
            headingDrawn = GetDlgItem(w, ids::kIdChangesHead) != nullptr;
            heading = childText(w, ids::kIdChangesHead);
            items = childText(w, ids::kIdChanges);
            okText = childText(w, IDOK);
            hasCancel = GetDlgItem(w, IDCANCEL) != nullptr;
            focusId = focusedId(w);
            picture = saveNativePicture(w, QStringLiteral("i1-again"));
            SendMessageW(w, WM_COMMAND, MAKEWPARAM(IDOK, BN_CLICKED), 0);
        }, [&] { return ReportingConsent::askAtStartup(kSyntheticChanges, kSyntheticChangeCount); });

        QVERIFY(seen);
        QVERIFY2(headingDrawn, "the repeat notice must draw the What changed heading");
        QCOMPARE(heading, QStringLiteral("What changed"));
        const QString bullet = QString(QChar(0x2022)) + QLatin1Char(' ');
        QCOMPARE(items.split(QStringLiteral("\r\n"), Qt::SkipEmptyParts),
                 (QStringList{ bullet + QStringLiteral("Synthetic change one"),
                               bullet + QStringLiteral("Synthetic change two") }));
        QCOMPARE(okText, QStringLiteral("Continue"));
        QVERIFY2(!hasCancel, "the repeat notice has one button, Continue");
        QCOMPARE(focusId, static_cast<int>(IDOK));
        QVERIFY2(picture, "the repeat notice picture was not saved");
        QVERIFY(answered);
        const Record saved = reporting_consent_store::read();
        QVERIFY(saved.recorded);
        QVERIFY(!saved.send);
#else
        QSKIP("the notice window is Windows-only");
#endif
    }

    // 10-08 Task 2: the native setup window paints the look's colours. Every colour named in the
    // window (`reporting_consent_window::colours`, app/seathub/reporting_consent_store.h) equals
    // the one of its name in app/gui/Look.qml. Both files are read as text, so the check needs no
    // Qt in the Win32 setup program. `lineStrong` is not a hex value there: it is white at 0.22
    // over `card`, each part rounded.
    void theSetupColoursAreTheLooks()
    {
        const QString root = forkRoot();
        QVERIFY2(!root.isEmpty(), "installer/bootstrapper/bootstrapper.rc not found above the test exe");
        QString look, store;
        QVERIFY2(readText(root, QStringLiteral("app/gui/Look.qml"), &look), "cannot read app/gui/Look.qml");
        QVERIFY2(readText(root, QStringLiteral("app/seathub/reporting_consent_store.h"), &store),
                 "cannot read app/seathub/reporting_consent_store.h");

        const QRegularExpression inkDark(QStringLiteral(
            "readonly property color dark:\\s*\"#([0-9a-fA-F]{6})\""));
        const QRegularExpressionMatch inkMatch = inkDark.match(look);
        QVERIFY2(inkMatch.hasMatch(), "Look.qml must define ink.dark");
        const auto lookColour = [&](const QString& name) -> QColor {
            const QRegularExpression hex(QStringLiteral(
                "readonly property color %1:\\s*\"#([0-9a-fA-F]{6})\"").arg(name));
            const QRegularExpressionMatch m = hex.match(look);
            if (m.hasMatch()) {
                return QColor(QStringLiteral("#") + m.captured(1));
            }
            // onPrimary and onAccent are aliases of inks.dark (Look.qml: a property starting `on`
            // would be read as a signal handler).
            const QRegularExpression alias(QStringLiteral(
                "readonly property alias %1:\\s*inks\\.dark").arg(name));
            if (alias.match(look).hasMatch()) {
                return QColor(QStringLiteral("#") + inkMatch.captured(1));
            }
            return QColor();
        };

        const QColor card = lookColour(QStringLiteral("card"));
        QVERIFY2(card.isValid(), "Look.qml must define card");
        QVERIFY2(QRegularExpression(QStringLiteral(
                     "readonly property color lineStrong:\\s*Qt\\.rgba\\(\\s*1\\s*,\\s*1\\s*,\\s*1\\s*,\\s*0\\.22\\s*\\)"))
                     .match(look).hasMatch(),
                 "Look.qml must define lineStrong as white at 0.22");
        const auto over = [](int part, double alpha) {
            return qRound(part * (1.0 - alpha) + 255.0 * alpha);
        };
        const QColor lineStrong(over(card.red(), 0.22), over(card.green(), 0.22), over(card.blue(), 0.22));

        struct Expected { const char* name; QColor colour; };
        const QVector<Expected> expected = {
            {"card", card},
            {"input", lookColour(QStringLiteral("input"))},
            {"text", lookColour(QStringLiteral("text"))},
            {"muted", lookColour(QStringLiteral("muted"))},
            {"danger", lookColour(QStringLiteral("danger"))},
            {"primary", lookColour(QStringLiteral("primary"))},
            {"onPrimary", lookColour(QStringLiteral("onPrimary"))},
            {"lineStrong", lineStrong},
            {"accent", lookColour(QStringLiteral("accent"))},
            {"onAccent", lookColour(QStringLiteral("onAccent"))},
        };
        for (const Expected& e : expected) {
            QVERIFY2(e.colour.isValid(), qPrintable(QStringLiteral("Look.qml has no colour named %1").arg(QString::fromLatin1(e.name))));
        }

        // The window's colours: `inline constexpr COLORREF <name> = RGB(r, g, b);` inside
        // `namespace colours { ... }` of the setup header. RGB() is 0x00BBGGRR; compare the parts.
        const int blockStart = store.indexOf(QStringLiteral("namespace colours"));
        QVERIFY2(blockStart >= 0, "reporting_consent_store.h must define namespace colours");
        const int blockEnd = store.indexOf(QStringLiteral("} // namespace colours"), blockStart);
        QVERIFY2(blockEnd > blockStart, "namespace colours must be closed");
        const QString block = store.mid(blockStart, blockEnd - blockStart);
        for (const Expected& e : expected) {
            const QRegularExpression rule(QStringLiteral(
                "COLORREF\\s+%1\\s*=\\s*RGB\\(\\s*([^,()]+?)\\s*,\\s*([^,()]+?)\\s*,\\s*([^,()]+?)\\s*\\)")
                .arg(QString::fromLatin1(e.name)));
            const QRegularExpressionMatch m = rule.match(block);
            QVERIFY2(m.hasMatch(), qPrintable(QStringLiteral("reporting_consent_store.h has no colour named %1").arg(QString::fromLatin1(e.name))));
            bool okR = false, okG = false, okB = false;
            const int r = m.captured(1).trimmed().toInt(&okR, 0);
            const int g = m.captured(2).trimmed().toInt(&okG, 0);
            const int b = m.captured(3).trimmed().toInt(&okB, 0);
            QVERIFY2(okR && okG && okB, qPrintable(QStringLiteral("colour %1 is not three numbers").arg(QString::fromLatin1(e.name))));
            QVERIFY2(r == e.colour.red() && g == e.colour.green() && b == e.colour.blue(),
                     qPrintable(QStringLiteral("%1: the setup window paints RGB(%2, %3, %4) but Look.qml says %5")
                                    .arg(QString::fromLatin1(e.name)).arg(r).arg(g).arg(b)
                                    .arg(e.colour.name())));
        }
    }

    // --- the customer's own choice is the only thing that changes the switch ----------------------

    void onlyAnExplicitChoiceChangesTheSwitch()
    {
        QVERIFY(reporting_consent_store::write(false, reporting_consent_store::kCurrentNoticeVersion));
        ReportingConsent::loadFromStore();
        QVERIFY(!ReportingConsent::coveredUploadsAllowed());

        // A later load (sign-in, account change, update, reinstall all end here) cannot flip it.
        for (int i = 0; i < 3; ++i) {
            ReportingConsent::loadFromStore();
            QVERIFY(!ReportingConsent::coveredUploadsAllowed());
        }

        QVERIFY(ReportingConsent::recordChoice(true));
        QVERIFY(ReportingConsent::coveredUploadsAllowed());
        QVERIFY(reporting_consent_store::read().send);

        QVERIFY(ReportingConsent::recordChoice(false));
        QVERIFY(!ReportingConsent::coveredUploadsAllowed());
        QVERIFY(!reporting_consent_store::read().send);
    }

    // --- (d) Sentry is never initialised without a recorded "send" ------------------------------

    void sentryIsNotInitialisedWithoutARecordedSend_data()
    {
        QTest::addColumn<bool>("recorded");
        QTest::addColumn<bool>("send");
        QTest::newRow("no choice") << false << false;
        QTest::newRow("recorded off") << true << false;
    }

    void sentryIsNotInitialisedWithoutARecordedSend()
    {
        QFETCH(bool, recorded);
        QFETCH(bool, send);
        if (recorded) {
            QVERIFY(reporting_consent_store::write(send, reporting_consent_store::kCurrentNoticeVersion));
        }
        ReportingConsent::loadFromStore();
        QVERIFY(!ReportingConsent::coveredUploadsAllowed());

        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        SeatHubTelemetry::Options options;
        options.databaseDir = dir.filePath(QStringLiteral("crash-db"));
        options.handlerPath = QCoreApplication::applicationFilePath(); // never launched: no init happens
        options.dsn = QStringLiteral("http://key@127.0.0.1:1/1");
        options.environment = QStringLiteral("test");
        options.release = QStringLiteral("seathub@test");

        const int initsBefore = SeatHubTelemetry::initCallCount();
        QVERIFY(!SeatHubTelemetry::startWith(options));
        QVERIFY(!SeatHubTelemetry::started());
        QCOMPARE(SeatHubTelemetry::initCallCount(), initsBefore);

        // A DSN handout arriving later (sign-in) must not start the SDK either, and the named
        // installer event is dropped rather than captured.
        SeatHubTelemetry::Handout handout;
        handout.dsn = QStringLiteral("http://key@127.0.0.1:1/1");
        handout.environment = QStringLiteral("test");
        handout.logs = true;
        SeatHubTelemetry::applyHandout(handout);
        QCOMPARE(SeatHubTelemetry::initCallCount(), initsBefore);
        QVERIFY(!SeatHubTelemetry::started());
        SeatHubTelemetry::deleteCache();
    }

    // 10-08 Task 3: the written offer shipped in licenses\ names the exact commit the build came
    // from. WRITTEN-OFFER.txt carries the placeholder @COMMIT@ and no branch or pins.yaml, and
    // build-seathub.ps1 fills the placeholder with `git rev-parse HEAD` and refuses a bad result.
    void theSourceOfferNamesTheBuiltCommit()
    {
        const QString root = forkRoot();
        QVERIFY2(!root.isEmpty(), "installer/bootstrapper/bootstrapper.rc not found above the test exe");
        const QString offerRel = QStringLiteral("installer/WRITTEN-OFFER.txt");
        const QString buildRel = QStringLiteral("scripts/build-seathub.ps1");

        QString offer, build;
        QVERIFY2(readText(root, offerRel, &offer), "cannot read installer/WRITTEN-OFFER.txt");
        QVERIFY2(readText(root, buildRel, &build), "cannot read scripts/build-seathub.ps1");

        QVERIFY2(offer.contains(QStringLiteral("https://github.com/Vikt0r70/moonlight-qt/tree/@COMMIT@")),
                 "WRITTEN-OFFER.txt must give the source address with @COMMIT@ in place of the commit");
        QVERIFY2(!offer.contains(QStringLiteral("seathub/main")),
                 "WRITTEN-OFFER.txt must not name the branch seathub/main");
        QVERIFY2(!offer.contains(QStringLiteral("pins.yaml")),
                 "WRITTEN-OFFER.txt must not point at pins.yaml");
        QVERIFY2(offer.contains(QStringLiteral(
                     "The address above names the exact revision this program was built from.")),
                 "WRITTEN-OFFER.txt must say the address names the revision the program was built from");

        QVERIFY2(build.contains(QStringLiteral("installer\\WRITTEN-OFFER.txt")),
                 "build-seathub.ps1 must read the written offer");
        QVERIFY2(build.contains(QStringLiteral("rev-parse HEAD")),
                 "build-seathub.ps1 must read the built commit with git rev-parse HEAD");
        QVERIFY2(build.contains(QStringLiteral("'^[0-9a-f]{40}$'")),
                 "build-seathub.ps1 must refuse a commit that is not 40 hex digits");
        QVERIFY2(build.contains(QStringLiteral(".Replace('@COMMIT@', $builtCommit)")),
                 "build-seathub.ps1 must replace @COMMIT@ with the built commit");
        QVERIFY2(build.contains(QStringLiteral("Contains('@COMMIT@')")) && build.contains(QStringLiteral("throw")),
                 "build-seathub.ps1 must refuse an offer that still holds @COMMIT@");
        QVERIFY2(build.contains(QStringLiteral("WriteAllText((Join-Path $licensesDir 'WRITTEN-OFFER.txt')")),
                 "build-seathub.ps1 must write the filled offer into licenses\\");
    }

    // T083: every user-visible string of the RentaPC setup file (version-resource fields, window
    // copy, error dialogs) matches the approved copy, and docs/bootstrapper-visible-audit.md lists
    // each one. A new or edited literal that the matrix does not know fails here.
    void bootstrapperVisibleStringsMatchApprovedInventoryAndCopy()
    {
        const QString root = forkRoot();
        QVERIFY2(!root.isEmpty(), "installer/bootstrapper/bootstrapper.rc not found above the test exe");

        const QString rcRel = QStringLiteral("installer/bootstrapper/bootstrapper.rc");
        const QString mainRel = QStringLiteral("installer/bootstrapper/main.cpp");
        const QString storeRel = QStringLiteral("app/seathub/reporting_consent_store.h");
        const QString noticeRel = QStringLiteral("installer/PRIVACY-NOTICE.txt");
        const QString packRel = QStringLiteral("scripts/pack-seathub.ps1");
        const QString matrixRel = QStringLiteral("docs/bootstrapper-visible-audit.md");

        QString rc, mainCpp, storeH, notice, versionTxt, versionH, packPs1, matrixDoc;
        QVERIFY2(readText(root, rcRel, &rc), "cannot read bootstrapper.rc");
        QVERIFY2(readText(root, mainRel, &mainCpp), "cannot read bootstrapper main.cpp");
        QVERIFY2(readText(root, storeRel, &storeH), "cannot read reporting_consent_store.h");
        QVERIFY2(readText(root, noticeRel, &notice), "cannot read PRIVACY-NOTICE.txt");
        QVERIFY2(readText(root, QStringLiteral("app/version.txt"), &versionTxt), "cannot read app/version.txt");
        QVERIFY2(readText(root, QStringLiteral("app/seathub/seathub_version.h"), &versionH),
                 "cannot read seathub_version.h");
        QVERIFY2(readText(root, packRel, &packPs1), "cannot read pack-seathub.ps1");
        QVERIFY2(readText(root, matrixRel, &matrixDoc), "docs/bootstrapper-visible-audit.md is missing");

        // ---- Parse the matrix: rows are table lines whose first cell is B<digits>. ----
        QVector<AuditRow> rows;
        QSet<QString> ids;
        static const QRegularExpression idPattern(QStringLiteral("^B\\d{2,}$"));
        for (const QString& line : matrixDoc.split(QLatin1Char('\n'))) {
            const QString t = line.trimmed();
            if (!t.startsWith(QStringLiteral("| B"))) {
                continue;
            }
            const QStringList cells = t.split(QLatin1Char('|'));
            QVERIFY2(cells.size() == 8, qPrintable(QStringLiteral("malformed matrix row: ") + t));
            AuditRow r;
            r.id = unwrapCell(cells[1]);
            r.kind = unwrapCell(cells[2]);
            r.source = unwrapCell(cells[3]);
            r.key = unwrapCell(cells[4]);
            r.expected = unwrapCell(cells[5]);
            r.authority = unwrapCell(cells[6]);
            QVERIFY2(idPattern.match(r.id).hasMatch(), qPrintable(QStringLiteral("bad matrix row id: ") + r.id));
            QVERIFY2(!ids.contains(r.id), qPrintable(QStringLiteral("duplicate matrix row id: ") + r.id));
            ids.insert(r.id);
            QVERIFY2(!r.authority.isEmpty(), qPrintable(QStringLiteral("matrix row has no authority: ") + r.id));
            QVERIFY2(!r.expected.isEmpty() || r.kind == QLatin1String("vendor"),
                     qPrintable(QStringLiteral("matrix row has no expected value: ") + r.id));
            rows.append(r);
        }
        QVERIFY2(!rows.isEmpty(), "the audit matrix has no B<nn> rows");
        QVERIFY2(matrixDoc.contains(QStringLiteral("T030")) && matrixDoc.contains(QStringLiteral("FileVersionInfo")),
                 "the audit must carry the T030 published-file readback procedure");

        const auto hasRow = [&](const char* kind, const QString& source, const QString& expected) {
            for (const AuditRow& r : rows) {
                if (r.kind == QLatin1String(kind) && r.source == source && r.expected == expected) {
                    return true;
                }
            }
            return false;
        };

        // ---- Version resource: every field, pinned here and listed in the matrix. ----
        const QStringList approvedRc = {
            QStringLiteral("1 ICON \"../../app/seathub.ico\""),
            QStringLiteral("101 RCDATA \"../PRIVACY-NOTICE.txt\""),
            QStringLiteral("102 RCDATA \"inner-setup.bin\""),
            QStringLiteral("FILEVERSION RENTAPC_VER_NUMBERS"),
            QStringLiteral("PRODUCTVERSION RENTAPC_VER_NUMBERS"),
            QStringLiteral("BLOCK \"StringFileInfo\""),
            QStringLiteral("BLOCK \"040904b0\""),
            QStringLiteral("VALUE \"CompanyName\", \"RentaPC\""),
            QStringLiteral("VALUE \"FileDescription\", \"RentaPC\""),
            QStringLiteral("VALUE \"FileVersion\", RENTAPC_VER_TEXT"),
            QStringLiteral("VALUE \"InternalName\", \"RentaPC-Setup\""),
            QStringLiteral("VALUE \"OriginalFilename\", \"RentaPC-Setup.exe\""),
            QStringLiteral("VALUE \"ProductName\", \"RentaPC\""),
            QStringLiteral("VALUE \"ProductVersion\", RENTAPC_VER_TEXT"),
            QStringLiteral("BLOCK \"VarFileInfo\""),
            QStringLiteral("VALUE \"Translation\", 0x409, 1200"),
        };
        QStringList rcLines;
        for (const QString& line : rc.split(QLatin1Char('\n'))) {
            rcLines.append(line.trimmed());
        }
        for (const QString& approved : approvedRc) {
            QVERIFY2(rcLines.contains(approved), qPrintable(QStringLiteral("bootstrapper.rc lacks approved line: ") + approved));
            QVERIFY2(hasRow("line", rcRel, approved), qPrintable(QStringLiteral("matrix lacks rc line: ") + approved));
        }
        static const QRegularExpression rcVisible(
            QStringLiteral("^(VALUE |BLOCK |FILEVERSION|PRODUCTVERSION|\\d+ RCDATA|\\d+ ICON)"));
        for (const QString& line : rcLines) {
            if (rcVisible.match(line).hasMatch()) {
                QVERIFY2(hasRow("line", rcRel, line), qPrintable(QStringLiteral("rc line not in the matrix: ") + line));
            }
        }
        for (const AuditRow& r : rows) {
            if (r.kind == QLatin1String("line")) {
                QVERIFY2(r.source == rcRel && rcLines.contains(r.expected),
                         qPrintable(QStringLiteral("matrix line row not in bootstrapper.rc: ") + r.id));
            }
        }

        // ---- Numeric and text version macros come from the packer, from the single version file. ----
        const QString version = versionTxt.trimmed();
        static const QRegularExpression versionPattern(QStringLiteral("^(\\d+)\\.(\\d+)\\.(\\d+)$"));
        QVERIFY2(versionPattern.match(version).hasMatch(), "app/version.txt must be maj.min.patch");
        static const QRegularExpression headerVersion(QStringLiteral("#define\\s+SEATHUB_VERSION\\s+\"([^\"]+)\""));
        QCOMPARE(headerVersion.match(versionH).captured(1), version);
        const QStringList packPins = {
            QStringLiteral("$versionNumbers = \"$($Matches[1]),$($Matches[2]),$($Matches[3]),0\""),
            QStringLiteral("#define RENTAPC_VER_NUMBERS $versionNumbers"),
            QStringLiteral("#define RENTAPC_VER_TEXT \"\"$Version\"\"\""),
        };
        for (const QString& pin : packPins) {
            QVERIFY2(packPs1.contains(pin), qPrintable(QStringLiteral("pack-seathub.ps1 lacks: ") + pin));
            QVERIFY2(hasRow("text", packRel, pin), qPrintable(QStringLiteral("matrix lacks packer rule: ") + pin));
        }
        for (const AuditRow& r : rows) {
            if (r.kind == QLatin1String("text")) {
                QString body;
                QVERIFY2(readText(root, r.source, &body), qPrintable(QStringLiteral("cannot read ") + r.source));
                QVERIFY2(body.contains(r.expected), qPrintable(QStringLiteral("matrix text row not in source: ") + r.id));
            }
        }

        // ---- Census of every string literal in the two window sources. ----
        const AuditScan mainScan = scanCpp(mainCpp);
        const AuditScan storeScan = scanCpp(storeH);
        const QMap<QString, const AuditScan*> scans{ { mainRel, &mainScan }, { storeRel, &storeScan } };

        // Every MessageBoxW call: literal title and body, one matrix row each.
        static const QRegularExpression messageBox(
            QStringLiteral("MessageBoxW\\(\\s*nullptr\\s*,\\s*@LIT(\\d+)@\\s*,\\s*@LIT(\\d+)@\\s*,"));
        QStringList calls;
        auto it = messageBox.globalMatch(mainScan.code);
        while (it.hasNext()) {
            const auto m = it.next();
            calls.append(mainScan.literals[m.captured(2).toInt()].raw + QChar(0x1f)
                         + mainScan.literals[m.captured(1).toInt()].raw);
        }
        QCOMPARE(calls.size(), static_cast<int>(mainScan.code.count(QStringLiteral("MessageBoxW("))));
        QStringList boxRows;
        for (const AuditRow& r : rows) {
            if (r.kind == QLatin1String("messagebox")) {
                QCOMPARE(r.source, mainRel);
                boxRows.append(r.key + QChar(0x1f) + r.expected);
            }
        }
        calls.sort();
        boxRows.sort();
        QCOMPARE(boxRows, calls);
        const QStringList approvedBoxes = {
            QStringLiteral("RentaPC setup") + QChar(0x1f)
                + QStringLiteral("Setup couldn't unpack its files, so free some disk space and run it again."),
            QStringLiteral("RentaPC setup") + QChar(0x1f)
                + QStringLiteral("Setup couldn't start its installer, so run it again."),
            QStringLiteral("RentaPC setup") + QChar(0x1f)
                + QStringLiteral("Setup couldn't save your choice and installed nothing, so run it again."),
        };
        for (const QString& box : approvedBoxes) {
            QVERIFY2(calls.contains(box), qPrintable(QStringLiteral("approved error dialog missing from main.cpp: ") + box));
        }

        const QString classifiedKinds = QStringLiteral("literal classified");
        for (auto s = scans.constBegin(); s != scans.constEnd(); ++s) {
            QSet<QString> have;
            for (const AuditLiteral& lit : s.value()->literals) {
                QVERIFY2(lit.wide, qPrintable(s.key() + QStringLiteral(": narrow string literal: ") + lit.raw));
                if (!lit.raw.isEmpty()) { // empty defaults draw nothing
                    have.insert(lit.raw);
                }
            }
            QSet<QString> covered;
            for (const AuditRow& r : rows) {
                if (r.source != s.key()) {
                    continue;
                }
                if (classifiedKinds.split(QLatin1Char(' ')).contains(r.kind)) {
                    covered.insert(r.expected);
                    QVERIFY2(have.contains(r.expected),
                             qPrintable(QStringLiteral("matrix row ") + r.id + QStringLiteral(" is not a literal of ") + s.key()));
                } else if (r.kind == QLatin1String("messagebox")) {
                    covered.insert(r.key);
                    covered.insert(r.expected);
                }
            }
            for (const QString& literal : have) {
                QVERIFY2(covered.contains(literal),
                         qPrintable(s.key() + QStringLiteral(": literal missing from the audit matrix: ") + literal));
            }
        }

        // ---- Every library load in the two window sources names System32 only (10-08). ----
        for (auto s = scans.constBegin(); s != scans.constEnd(); ++s) {
            const QString& code = s.value()->code;
            static const QRegularExpression loadCall(QStringLiteral("\\bLoadLibrary[A-Za-z]*\\s*\\("));
            auto m = loadCall.globalMatch(code);
            int loads = 0;
            while (m.hasNext()) {
                const auto hit = m.next();
                int depth = 0;
                int end = hit.capturedEnd() - 1;
                for (; end < code.size(); ++end) {
                    if (code[end] == QLatin1Char('(')) {
                        ++depth;
                    } else if (code[end] == QLatin1Char(')')) {
                        --depth;
                        if (depth == 0) {
                            ++end;
                            break;
                        }
                    }
                }
                const QString call = code.mid(hit.capturedStart(), end - hit.capturedStart());
                QVERIFY2(call.contains(QStringLiteral("LOAD_LIBRARY_SEARCH_SYSTEM32")),
                         qPrintable(s.key()
                                    + QStringLiteral(": library load without LOAD_LIBRARY_SEARCH_SYSTEM32: ")
                                    + call));
                ++loads;
            }
            if (s.key() == storeRel) {
                QVERIFY2(loads > 0, "the store header must load its system libraries itself");
            }
        }

        // ---- Approved ASCII window copy, pinned here so the matrix is never the only authority. ----
        const QStringList approvedWindow = {
            QStringLiteral("send crash reports, logs and session evidence"),
            QStringLiteral("We can't give proper support for errors with this turned off."),
            QStringLiteral("What we collect \\u2197"),
            QStringLiteral("What changed"),
            QStringLiteral("https://rentapc.online/data-collection"),
            QStringLiteral("Beta"),
        };
        QSet<QString> storeHave;
        for (const AuditLiteral& lit : storeScan.literals) {
            storeHave.insert(lit.raw);
        }
        for (const QString& copy : approvedWindow) {
            QVERIFY2(storeHave.contains(copy), qPrintable(QStringLiteral("window copy missing from the store header: ") + copy));
            QVERIFY2(hasRow("literal", storeRel, copy), qPrintable(QStringLiteral("matrix lacks window copy: ") + copy));
        }
        bool titleFound = false;
        for (const QString& raw : storeHave) {
            titleFound = titleFound || raw == QStringLiteral("RentaPC setup");
        }
        QVERIFY2(titleFound, "window title must be \"RentaPC setup\" (copy.md P-192)");
        QSet<QString> mainHave;
        for (const AuditLiteral& lit : mainScan.literals) {
            mainHave.insert(lit.raw);
        }
        for (const QString& button : { QStringLiteral("Install"), QStringLiteral("Cancel") }) {
            QVERIFY2(mainHave.contains(button), qPrintable(QStringLiteral("main.cpp lacks the button: ") + button));
            QVERIFY2(hasRow("literal", mainRel, button), qPrintable(QStringLiteral("matrix lacks the button: ") + button));
        }

        // ---- The notice in the window is the first two paragraphs of PRIVACY-NOTICE.txt. ----
        const QStringList paragraphs = notice.split(QRegularExpression(QStringLiteral("\n\\s*\n")));
        QVERIFY2(paragraphs.size() >= 2, "PRIVACY-NOTICE.txt must have an English and an Arabic paragraph");
        const QString noticeEn = paragraphs[0].simplified();
        const QString noticeAr = paragraphs[1].simplified();
        bool enFound = false;
        bool arFound = false;
        for (const AuditLiteral& lit : storeScan.literals) {
            enFound = enFound || lit.raw.simplified() == noticeEn;
            arFound = arFound || lit.raw.simplified() == noticeAr;
        }
        QVERIFY2(enFound, "the English window notice differs from PRIVACY-NOTICE.txt paragraph 1");
        QVERIFY2(arFound, "the Arabic window notice differs from PRIVACY-NOTICE.txt paragraph 2");
        QVERIFY2(hasRow("literal", storeRel, noticeEn), "matrix lacks the English notice");
        QVERIFY2(notice.contains(QStringLiteral("https://rentapc.online/data-collection")),
                 "PRIVACY-NOTICE.txt lost the data-collection URL");
    }
};

int main(int argc, char* argv[])
{
    QCoreApplication app(argc, argv);
    QCoreApplication::setOrganizationName(QStringLiteral("Seven Hills Consent Test"));
    QCoreApplication::setApplicationName(QStringLiteral("tst_reporting_consent"));
    TstReportingConsent test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_reporting_consent.moc"
