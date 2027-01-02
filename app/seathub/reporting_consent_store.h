#pragma once

// The install-time reporting choice on disk (ADR-0107), in the one format the RentaPC setup window
// (installer/bootstrapper, plain Win32, no Qt) writes and the app reads. Header-only on purpose: the
// bootstrapper includes it directly and the unit suites that compile one of the gated senders need no
// extra source file.
//
// The choice lives in a subkey of the app's per-user settings key, OUTSIDE the Velopack `current`
// folder, so an update (which replaces that folder) never touches it. A real uninstall removes the key
// with the rest of the D-45 state (velopack_updater.cpp), so a reinstall starts with no choice.
//
// Two DWORD values, written in the order NoticeVersion then Choice so an interrupted write can only
// ever leave "no choice", never a half-recorded "on":
//   Choice         1 = send, 2 = do not send; absent or any other number = no choice recorded
//   NoticeVersion  the whole-number notice version the customer saw when they chose
//
// Nothing here is a Velopack hook and nothing here does network work.

#include <string>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#pragma comment(lib, "advapi32.lib")
#endif

namespace reporting_consent_store {

// The notice text version this package ships. A higher number than the one stored with the customer's
// choice makes the app ask again (ADR-0107 "Notice version"); the same number never does.
inline constexpr unsigned kCurrentNoticeVersion = 1;

inline constexpr unsigned long kChoiceSend = 1;
inline constexpr unsigned long kChoiceDoNotSend = 2;

struct Record
{
    bool recorded = false; // false: no choice exists yet
    bool send = false;     // meaningful only when recorded
    unsigned noticeVersion = 0;
};

// Overridable so the unit tests and the route proof never touch the real key.
inline std::wstring& keyPathStorage()
{
    static std::wstring path = L"Software\\Seven Hills\\SeatHub\\Reporting";
    return path;
}

inline void setKeyPathForTests(const std::wstring& path)
{
    keyPathStorage() = path;
}

#ifdef _WIN32

inline Record read()
{
    Record record;
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, keyPathStorage().c_str(), 0, KEY_QUERY_VALUE, &key)
        != ERROR_SUCCESS) {
        return record;
    }
    auto readDword = [key](const wchar_t* name, DWORD* out) {
        DWORD type = 0;
        DWORD size = sizeof(DWORD);
        DWORD value = 0;
        if (RegQueryValueExW(key, name, nullptr, &type, reinterpret_cast<LPBYTE>(&value), &size)
                != ERROR_SUCCESS
            || type != REG_DWORD) {
            return false;
        }
        *out = value;
        return true;
    };
    DWORD choice = 0;
    DWORD version = 0;
    if (readDword(L"Choice", &choice) && (choice == kChoiceSend || choice == kChoiceDoNotSend)) {
        record.recorded = true;
        record.send = choice == kChoiceSend;
        record.noticeVersion = readDword(L"NoticeVersion", &version) ? version : 0;
    }
    RegCloseKey(key);
    return record;
}

inline bool write(bool send, unsigned noticeVersion)
{
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, keyPathStorage().c_str(), 0, nullptr, 0,
                        KEY_SET_VALUE, nullptr, &key, nullptr)
        != ERROR_SUCCESS) {
        return false;
    }
    const DWORD version = noticeVersion;
    const DWORD choice = send ? kChoiceSend : kChoiceDoNotSend;
    const bool ok = RegSetValueExW(key, L"NoticeVersion", 0, REG_DWORD,
                                   reinterpret_cast<const BYTE*>(&version), sizeof(version))
            == ERROR_SUCCESS
        && RegSetValueExW(key, L"Choice", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&choice),
                          sizeof(choice))
            == ERROR_SUCCESS;
    RegCloseKey(key);
    return ok;
}

// Tests only: removes the whole subkey so the next read is "no choice".
inline void clear()
{
    RegDeleteTreeW(HKEY_CURRENT_USER, keyPathStorage().c_str());
}

#else // non-Windows builds keep the choice in memory: the app is Windows-only for reporting

inline Record& memoryRecord()
{
    static Record record;
    return record;
}
inline Record read() { return memoryRecord(); }
inline bool write(bool send, unsigned noticeVersion)
{
    memoryRecord() = Record{ true, send, noticeVersion };
    return true;
}
inline void clear() { memoryRecord() = Record{}; }

#endif

// A silent install (ADR-0107 "Default"): records "send" at the current notice version, but only when
// no choice exists yet. A recorded choice - on or off - and its notice version are kept exactly, so a
// silent reinstall or repair can never turn an unticked box back on. Returns true when it wrote.
inline bool recordSilentDefaultIfNoChoice()
{
    if (read().recorded) {
        return false;
    }
    return write(true, kCurrentNoticeVersion);
}

// True when the stored choice was made against an older notice than this package ships, so the app
// must ask again. No choice at all is "ask" too, but that is a different question (read().recorded).
inline bool noticeVersionIsNewer(const Record& record, unsigned packageNoticeVersion)
{
    return record.recorded && record.noticeVersion < packageNoticeVersion;
}

} // namespace reporting_consent_store

// ---------------------------------------------------------------------------------------------------
// The notice window: ONE native Win32 implementation shared by the RentaPC setup window
// (installer/bootstrapper) and the app's in-app ask / re-ask, so the two never drift apart. It is
// compiled only by a translation unit that defines RENTAPC_CONSENT_WINDOW (the bootstrapper and
// reporting_consent.cpp); every other includer of this header sees none of it.
//
// The window shows the notice, a box that starts ticked (or at the previous choice for a re-ask), the
// warning only while the box is unticked, one link to the data-collection page and two buttons.
// Closing it, Escape or the second button answer nothing; the caller records nothing in that case.
// 10-08: the drawn window follows Look (colours below, Segoe UI, owner-drawn link and buttons with
// an accent ring on focus, a RichEdit notice whose Arabic paragraph is right to left, a dark title
// bar, the wordmark and Beta tag from setup_logo.h). Only the notice holds Arabic.
// ---------------------------------------------------------------------------------------------------
#if defined(_WIN32) && defined(RENTAPC_CONSENT_WINDOW)

#include <richedit.h>
#include <commdlg.h> // FR_DOWN
#include <shellapi.h>

#include <cwchar>

#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "shell32.lib")

#include "setup_logo.h"

namespace reporting_consent_window {

// The Look colours this native window uses, named as in app/gui/Look.qml (10-02). They stay in this
// header because the setup program includes nothing else of the app. A native window has no opacity,
// so lineStrong is white at 0.22 over card, each part rounded: 14 + 0.22 * (255 - 14) = 67, and so on.
namespace colours {
inline constexpr COLORREF card = RGB(0x0e, 0x0f, 0x12);
inline constexpr COLORREF input = RGB(0x11, 0x12, 0x15);
inline constexpr COLORREF text = RGB(0xe9, 0xeb, 0xee);
inline constexpr COLORREF muted = RGB(0x9b, 0xa1, 0xab);
inline constexpr COLORREF danger = RGB(0xea, 0x4f, 0x4f);
inline constexpr COLORREF primary = RGB(0xe9, 0xeb, 0xee);
inline constexpr COLORREF onPrimary = RGB(0x08, 0x09, 0x0b);
inline constexpr COLORREF lineStrong = RGB(67, 68, 70);
inline constexpr COLORREF accent = RGB(0xe9, 0xd5, 0x42);
inline constexpr COLORREF onAccent = RGB(0x08, 0x09, 0x0b);
} // namespace colours

// One user-facing string per field. ADR-0043: one non-mirrored LTR layout carries both languages,
// and the notice box alone carries Arabic (its Arabic paragraph reads right to left).
struct Spec
{
    const wchar_t* title = L"";
    const wchar_t* noticeText = L"";         // shown in a read-only scrolling box
    const wchar_t* changesHeading = L"";     // "What changed"; only drawn when changeCount > 0
    const wchar_t* const* changes = nullptr; // one line each, above the box
    int changeCount = 0;
    bool initialSend = true;                 // the box starts ticked
    const wchar_t* checkbox = L"";
    const wchar_t* warning = L"";            // danger colour, only while the box is unticked
    const wchar_t* linkLabel = L"";
    const wchar_t* linkUrl = L"";
    const wchar_t* primary = L"";            // Install / Continue
    bool hasCancel = false;
    const wchar_t* cancel = L"";
};

struct Result
{
    bool answered = false; // false: window closed / Cancel / Escape
    bool send = false;
};

namespace detail {

enum : int
{
    kIdNotice = 100,
    kIdCheck = 101,
    kIdWarn = 102,
    kIdLink = 103,
    kIdChangesHead = 104,
    kIdChanges = 105,
};

// Layout: top to bottom with margin 16 and gap 12. Sizes stay unscaled like today.
constexpr int kMargin = 16;
constexpr int kGap = 12;
constexpr int kClientWidth = 540;
constexpr int kContentWidth = kClientWidth - 2 * kMargin;
constexpr int kNoticeHeight = 220;
constexpr int kCheckHeight = 22;
constexpr int kWarnHeight = 18;
constexpr int kLinkHeight = 24;
constexpr int kButtonWidth = 140;
constexpr int kButtonHeight = 36;
constexpr int kChangesHeadingHeight = 20;
constexpr int kChangeLineHeight = 18;

constexpr const wchar_t* kBetaTag = L"Beta";

// GetProcAddress takes a narrow name; char arrays keep these names out of the wide-string census
// (and out of the program's own visible text).
inline constexpr char kDwmSetWindowAttributeName[]
    = { 'D', 'w', 'm', 'S', 'e', 't', 'W', 'i', 'n', 'd', 'o', 'w', 'A', 't', 't', 'r', 'i', 'b',
        'u', 't', 'e', 0 };
inline constexpr char kSetWindowThemeName[]
    = { 'S', 'e', 't', 'W', 'i', 'n', 'd', 'o', 'w', 'T', 'h', 'e', 'm', 'e', 0 };

using DwmSetWindowAttributeFn = HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD);
using SetWindowThemeFn = HRESULT(WINAPI*)(HWND, LPCWSTR, LPCWSTR);

struct State
{
    const Spec* spec = nullptr;
    Result result;
    bool done = false;
    HFONT font = nullptr;      // Segoe UI 14
    HFONT smallFont = nullptr; // Segoe UI 13 (the warning)
    HFONT monoFont = nullptr;  // Consolas bold, the Beta tag
    HBRUSH cardBrush = nullptr;
    HBRUSH inputBrush = nullptr;
    HBRUSH lineBrush = nullptr;
    HWND notice = nullptr;
    HWND check = nullptr;
    HWND warn = nullptr;
    HWND link = nullptr;
    HWND ok = nullptr;
    HWND cancel = nullptr;
    bool noticeRich = false;
    RECT noticeRect = {};
    HMODULE msftedit = nullptr;
    HMODULE uxtheme = nullptr;
    HMODULE dwmapi = nullptr;
    HICON bigIcon = nullptr;
    HICON smallIcon = nullptr;
};

// Every outside library is loaded from System32 only, so a DLL beside the setup file can never be
// picked up and the program's import table does not change (pack-seathub.ps1 checks it).
inline HMODULE loadSystemLibrary(const wchar_t* name)
{
    return LoadLibraryExW(name, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
}

inline int contentHeight(const Spec& spec)
{
    int height = kMargin;
    height += reporting_consent_logo::kLogoHeight + kGap;
    if (spec.changeCount > 0) {
        height += kChangesHeadingHeight + kChangeLineHeight * spec.changeCount + 4 + kGap;
    }
    height += kNoticeHeight + kGap;
    height += kCheckHeight + kGap;
    height += kWarnHeight + kGap;
    height += kLinkHeight + kGap;
    height += kButtonHeight;
    height += kMargin;
    return height;
}

inline HFONT makeFont(const wchar_t* face, int height, int weight)
{
    return CreateFontW(-height, 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                       OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                       DEFAULT_PITCH | FF_DONTCARE, face);
}

inline int textWidth(HFONT font, const wchar_t* text)
{
    if (!text) {
        return 0;
    }
    HDC dc = GetDC(nullptr);
    if (!dc) {
        return 0;
    }
    const HGDIOBJ old = SelectObject(dc, font);
    SIZE size = {};
    GetTextExtentPoint32W(dc, text, static_cast<int>(std::wcslen(text)), &size);
    SelectObject(dc, old);
    ReleaseDC(nullptr, dc);
    return size.cx;
}

inline HWND makeChild(HWND parent, const wchar_t* cls, const wchar_t* text, DWORD style, int x, int y,
                      int w, int h, int id, HFONT font)
{
    HWND child = CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style, x, y, w, h, parent,
                                 reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                                 GetModuleHandleW(nullptr), nullptr);
    if (child && font) {
        SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    }
    return child;
}

inline void fillRectColour(HDC dc, const RECT& rect, COLORREF colour)
{
    HBRUSH brush = CreateSolidBrush(colour);
    FillRect(dc, &rect, brush);
    DeleteObject(brush);
}

inline void drawRing(HDC dc, const RECT& rect, COLORREF colour, int thickness)
{
    HBRUSH brush = CreateSolidBrush(colour);
    RECT strip = { rect.left, rect.top, rect.right, rect.top + thickness };
    FillRect(dc, &strip, brush);
    strip = { rect.left, rect.bottom - thickness, rect.right, rect.bottom };
    FillRect(dc, &strip, brush);
    strip = { rect.left, rect.top, rect.left + thickness, rect.bottom };
    FillRect(dc, &strip, brush);
    strip = { rect.right - thickness, rect.top, rect.right, rect.bottom };
    FillRect(dc, &strip, brush);
    DeleteObject(brush);
}

// Owner-drawn link and buttons: an accent ring, 2 px, while focused. The primary button is the light
// Look.primary ground with onPrimary text; Cancel is a quiet card ground with a lineStrong edge; the
// link is accent text on card.
inline void drawOwnerButton(State* state, const DRAWITEMSTRUCT& item)
{
    if (item.CtlType != ODT_BUTTON || !state) {
        return;
    }
    const HDC dc = item.hDC;
    RECT rect = item.rcItem;
    wchar_t text[256] = {};
    GetWindowTextW(item.hwndItem, text, 256);
    const int id = static_cast<int>(item.CtlID);
    const bool focused = (item.itemState & ODS_FOCUS) != 0;
    const bool disabled = (item.itemState & ODS_DISABLED) != 0;
    const HGDIOBJ oldFont = SelectObject(dc, state->font);
    SetBkMode(dc, TRANSPARENT);
    if (id == kIdLink) {
        fillRectColour(dc, rect, colours::card);
        SetTextColor(dc, disabled ? colours::muted : colours::accent);
        RECT textRect = rect;
        textRect.left += 4;
        DrawTextW(dc, text, -1, &textRect, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        if (focused) {
            drawRing(dc, rect, colours::accent, 2);
        }
    } else if (id == IDOK) {
        fillRectColour(dc, rect, colours::primary);
        SetTextColor(dc, disabled ? colours::muted : colours::onPrimary);
        DrawTextW(dc, text, -1, &rect, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        if (focused) {
            drawRing(dc, rect, colours::accent, 2);
        }
    } else {
        fillRectColour(dc, rect, colours::card);
        HBRUSH edge = CreateSolidBrush(colours::lineStrong);
        FrameRect(dc, &rect, edge);
        DeleteObject(edge);
        SetTextColor(dc, disabled ? colours::muted : colours::text);
        DrawTextW(dc, text, -1, &rect, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        if (focused) {
            drawRing(dc, rect, colours::accent, 2);
        }
    }
    SelectObject(dc, oldFont);
}

// The white wordmark through kLogoOpacity over the card colour, then the Beta tag beside it.
inline void drawLogo(HDC dc, int x, int y)
{
    constexpr int kWidth = reporting_consent_logo::kLogoWidth;
    constexpr int kHeight = reporting_consent_logo::kLogoHeight;
    unsigned char pixels[kWidth * kHeight * 4] = {};
    const int cardR = GetRValue(colours::card);
    const int cardG = GetGValue(colours::card);
    const int cardB = GetBValue(colours::card);
    for (int i = 0; i < kWidth * kHeight; ++i) {
        const int opacity = reporting_consent_logo::kLogoOpacity[i];
        pixels[i * 4 + 0] = static_cast<unsigned char>((cardB * (255 - opacity) + 255 * opacity + 127) / 255);
        pixels[i * 4 + 1] = static_cast<unsigned char>((cardG * (255 - opacity) + 255 * opacity + 127) / 255);
        pixels[i * 4 + 2] = static_cast<unsigned char>((cardR * (255 - opacity) + 255 * opacity + 127) / 255);
        pixels[i * 4 + 3] = 255;
    }
    BITMAPINFO info = {};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = kWidth;
    info.bmiHeader.biHeight = -kHeight;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    SetDIBitsToDevice(dc, x, y, kWidth, kHeight, 0, 0, 0, kHeight, pixels, &info, DIB_RGB_COLORS);
}

inline void drawBetaTag(HDC dc, State* state, int x, int logoTop)
{
    if (!state || !state->monoFont) {
        return;
    }
    const HGDIOBJ oldFont = SelectObject(dc, state->monoFont);
    SIZE size = {};
    GetTextExtentPoint32W(dc, kBetaTag, static_cast<int>(std::wcslen(kBetaTag)), &size);
    const int tagWidth = size.cx + 10;
    const int tagHeight = size.cy + 4;
    const int tagX = x;
    const int tagY = logoTop + (reporting_consent_logo::kLogoHeight - tagHeight) / 2;
    HBRUSH accentBrush = CreateSolidBrush(colours::accent);
    const HGDIOBJ oldBrush = SelectObject(dc, accentBrush);
    const HGDIOBJ oldPen = SelectObject(dc, GetStockObject(NULL_PEN));
    RoundRect(dc, tagX, tagY, tagX + tagWidth, tagY + tagHeight, 4, 4);
    SelectObject(dc, oldPen);
    SelectObject(dc, oldBrush);
    DeleteObject(accentBrush);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, colours::onAccent);
    RECT tagRect = { tagX, tagY, tagX + tagWidth, tagY + tagHeight };
    DrawTextW(dc, kBetaTag, -1, &tagRect, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(dc, oldFont);
}

inline void paintWindow(HWND hwnd, HDC dc, State* state)
{
    if (!dc || !state) {
        return;
    }
    RECT client = {};
    GetClientRect(hwnd, &client);
    FillRect(dc, &client, state->cardBrush);
    drawLogo(dc, kMargin, kMargin);
    drawBetaTag(dc, state, kMargin + reporting_consent_logo::kLogoWidth + 6, kMargin);
    if (state->notice) {
        RECT frame = state->noticeRect;
        InflateRect(&frame, 1, 1);
        FrameRect(dc, &frame, state->lineBrush);
    }
}

inline void syncWarning(State* state)
{
    const bool unticked = SendMessageW(state->check, BM_GETCHECK, 0, 0) != BST_CHECKED;
    ShowWindow(state->warn, unticked ? SW_SHOW : SW_HIDE);
}

// Every paragraph whose first letter is Arabic (U+0600..U+06FF) gets PFE_RTLPARA. The paragraph is
// located inside the control with EM_FINDTEXTEXW, so the position is the RichEdit's own.
inline void applyArabicParagraphs(HWND box, const wchar_t* text)
{
    if (!box || !text) {
        return;
    }
    std::wstring normalized;
    for (const wchar_t* p = text; *p; ++p) {
        if (*p == L'\r') {
            normalized += L'\r';
            if (p[1] == L'\n') {
                ++p;
            }
        } else if (*p == L'\n') {
            normalized += L'\r';
        } else {
            normalized += *p;
        }
    }
    LONG searchFrom = 0;
    size_t start = 0;
    while (start < normalized.size()) {
        size_t end = normalized.find(L'\r', start);
        if (end == std::wstring::npos) {
            end = normalized.size();
        }
        size_t first = start;
        while (first < end && normalized[first] == L' ') {
            ++first;
        }
        if (first < end && normalized[first] >= 0x0600 && normalized[first] <= 0x06FF) {
            size_t needleEnd = first;
            while (needleEnd < end && needleEnd - first < 8 && normalized[needleEnd] != L' ') {
                ++needleEnd;
            }
            const std::wstring needle = normalized.substr(first, needleEnd - first);
            FINDTEXTEXW find = {};
            find.chrg.cpMin = searchFrom;
            find.chrg.cpMax = -1;
            find.lpstrText = needle.c_str();
            const LRESULT at
                = SendMessageW(box, EM_FINDTEXTEXW, FR_DOWN, reinterpret_cast<LPARAM>(&find));
            if (at >= 0) {
                searchFrom = find.chrgText.cpMax;
                CHARRANGE range = { find.chrgText.cpMin, find.chrgText.cpMin + 1 };
                SendMessageW(box, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&range));
                PARAFORMAT format = {};
                format.cbSize = sizeof(format);
                format.dwMask = PFM_RTLPARA;
                format.wEffects = PFE_RTLPARA;
                SendMessageW(box, EM_SETPARAFORMAT, 0, reinterpret_cast<LPARAM>(&format));
            }
        }
        start = end + 1;
    }
    CHARRANGE top = { 0, 0 };
    SendMessageW(box, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&top));
    SendMessageW(box, EM_SCROLLCARET, 0, 0);
}

inline void setIcons(HWND hwnd, State* state)
{
    const HINSTANCE instance = GetModuleHandleW(nullptr);
    const int bigX = GetSystemMetrics(SM_CXICON);
    const int bigY = GetSystemMetrics(SM_CYICON);
    const int smallX = GetSystemMetrics(SM_CXSMICON);
    const int smallY = GetSystemMetrics(SM_CYSMICON);
    HICON big = static_cast<HICON>(
        LoadImageW(instance, MAKEINTRESOURCEW(1), IMAGE_ICON, bigX, bigY, LR_DEFAULTCOLOR));
    if (!big) {
        big = static_cast<HICON>(LoadImageW(instance, L"IDI_ICON1", IMAGE_ICON, bigX, bigY, LR_DEFAULTCOLOR));
    }
    HICON littleIcon = static_cast<HICON>(
        LoadImageW(instance, MAKEINTRESOURCEW(1), IMAGE_ICON, smallX, smallY, LR_DEFAULTCOLOR));
    if (!littleIcon) {
        littleIcon = static_cast<HICON>(
            LoadImageW(instance, L"IDI_ICON1", IMAGE_ICON, smallX, smallY, LR_DEFAULTCOLOR));
    }
    if (big) {
        state->bigIcon = big;
        SendMessageW(hwnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(big));
    }
    if (littleIcon) {
        state->smallIcon = littleIcon;
        SendMessageW(hwnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(littleIcon));
    }
}

inline void clickOnEnter(State* state, HWND focused)
{
    // Windows does not treat an owner-drawn button as the default one, so IsDialogMessageW would
    // turn Enter on Cancel into IDOK and install. Enter clicks the focused control only when it is
    // the link, Cancel or Install/Continue; anywhere else, the tick box and the notice included, it
    // clicks Install/Continue.
    const int id = focused ? GetDlgCtrlID(focused) : 0;
    HWND target = state->ok;
    if (focused && (id == kIdLink || id == IDCANCEL || id == IDOK)) {
        target = focused;
    }
    if (target) {
        SendMessageW(target, BM_CLICK, 0, 0);
    }
}

inline LRESULT CALLBACK wndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    State* state = reinterpret_cast<State*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (message) {
    case WM_CREATE: {
        auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
        state = static_cast<State*>(create->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(state));
        const Spec& spec = *state->spec;

        state->cardBrush = CreateSolidBrush(colours::card);
        state->inputBrush = CreateSolidBrush(colours::input);
        state->lineBrush = CreateSolidBrush(colours::lineStrong);
        state->font = makeFont(L"Segoe UI", 14, FW_NORMAL);
        state->smallFont = makeFont(L"Segoe UI", 13, FW_NORMAL);
        state->monoFont = makeFont(L"Consolas", 12, FW_BOLD);

        state->dwmapi = loadSystemLibrary(L"dwmapi.dll");
        if (state->dwmapi) {
            auto setAttribute = reinterpret_cast<DwmSetWindowAttributeFn>(
                reinterpret_cast<void*>(GetProcAddress(state->dwmapi, kDwmSetWindowAttributeName)));
            if (setAttribute) {
                const BOOL dark = TRUE;
                setAttribute(hwnd, 20, &dark, sizeof(dark)); // DWMWA_USE_IMMERSIVE_DARK_MODE
            }
        }
        state->uxtheme = loadSystemLibrary(L"uxtheme.dll");

        int y = kMargin;
        y += reporting_consent_logo::kLogoHeight + kGap;

        if (spec.changeCount > 0) {
            makeChild(hwnd, L"STATIC", spec.changesHeading, SS_LEFT, kMargin, y, kContentWidth,
                      kChangesHeadingHeight, kIdChangesHead, state->font);
            y += kChangesHeadingHeight;
            std::wstring lines;
            for (int i = 0; i < spec.changeCount; ++i) {
                lines += L"• ";
                lines += spec.changes[i];
                lines += L"\r\n";
            }
            const int listHeight = kChangeLineHeight * spec.changeCount + 4;
            makeChild(hwnd, L"STATIC", lines.c_str(), SS_LEFT, kMargin, y, kContentWidth, listHeight,
                      kIdChanges, state->font);
            y += listHeight + kGap;
        }

        state->noticeRect = { kMargin, y, kMargin + kContentWidth, y + kNoticeHeight };
        state->msftedit = loadSystemLibrary(L"Msftedit.dll");
        if (state->msftedit) {
            state->notice = makeChild(hwnd, L"RICHEDIT50W", spec.noticeText,
                                      ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | WS_VSCROLL,
                                      kMargin, y, kContentWidth, kNoticeHeight, kIdNotice, state->font);
            if (state->notice) {
                state->noticeRich = true;
                SendMessageW(state->notice, EM_SETBKGNDCOLOR, 0, static_cast<LPARAM>(colours::input));
                CHARFORMAT2W format = {};
                format.cbSize = sizeof(format);
                format.dwMask = CFM_COLOR;
                format.crTextColor = colours::text;
                SendMessageW(state->notice, EM_SETCHARFORMAT, SCF_ALL,
                             reinterpret_cast<LPARAM>(&format));
                SendMessageW(state->notice, EM_SETCHARFORMAT, SCF_DEFAULT,
                             reinterpret_cast<LPARAM>(&format));
                applyArabicParagraphs(state->notice, spec.noticeText);
            }
        }
        if (!state->notice) {
            state->notice = makeChild(hwnd, L"EDIT", spec.noticeText,
                                      ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | WS_VSCROLL,
                                      kMargin, y, kContentWidth, kNoticeHeight, kIdNotice, state->font);
        }
        y += kNoticeHeight + kGap;

        state->check = makeChild(hwnd, L"BUTTON", spec.checkbox, BS_AUTOCHECKBOX | WS_TABSTOP, kMargin,
                                 y, kContentWidth, kCheckHeight, kIdCheck, state->font);
        SendMessageW(state->check, BM_SETCHECK, spec.initialSend ? BST_CHECKED : BST_UNCHECKED, 0);
        if (state->uxtheme) {
            auto setTheme = reinterpret_cast<SetWindowThemeFn>(
                reinterpret_cast<void*>(GetProcAddress(state->uxtheme, kSetWindowThemeName)));
            if (setTheme) {
                setTheme(state->check, L"", L"");
            }
        }
        y += kCheckHeight + kGap;

        state->warn = makeChild(hwnd, L"STATIC", spec.warning, SS_LEFT, kMargin, y, kContentWidth,
                                kWarnHeight, kIdWarn, state->smallFont);
        y += kWarnHeight + kGap;

        const int linkWidth = textWidth(state->font, spec.linkLabel) + 8;
        state->link = makeChild(hwnd, L"BUTTON", spec.linkLabel, BS_OWNERDRAW | WS_TABSTOP, kMargin,
                                y, linkWidth, kLinkHeight, kIdLink, state->font);
        y += kLinkHeight + kGap;

        // Tab order is the order the controls are created: box, link, Cancel, Install/Continue.
        const int okX = kMargin + kContentWidth - kButtonWidth;
        if (spec.hasCancel) {
            state->cancel = makeChild(hwnd, L"BUTTON", spec.cancel, BS_OWNERDRAW | WS_TABSTOP,
                                      okX - 8 - kButtonWidth, y, kButtonWidth, kButtonHeight,
                                      IDCANCEL, state->font);
        }
        state->ok = makeChild(hwnd, L"BUTTON", spec.primary, BS_OWNERDRAW | WS_TABSTOP, okX, y,
                              kButtonWidth, kButtonHeight, IDOK, state->font);

        syncWarning(state);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT paint;
        HDC dc = BeginPaint(hwnd, &paint);
        paintWindow(hwnd, dc, state);
        EndPaint(hwnd, &paint);
        return 0;
    }
    case WM_PRINTCLIENT: {
        paintWindow(hwnd, reinterpret_cast<HDC>(wParam), state);
        return 0;
    }
    case WM_CTLCOLORSTATIC: {
        if (!state) {
            break;
        }
        HDC dc = reinterpret_cast<HDC>(wParam);
        const int id = GetDlgCtrlID(reinterpret_cast<HWND>(lParam));
        if (id == kIdWarn) {
            SetTextColor(dc, colours::danger);
        } else if (id == kIdChanges) {
            SetTextColor(dc, colours::muted);
        } else {
            SetTextColor(dc, colours::text);
        }
        SetBkMode(dc, TRANSPARENT);
        return reinterpret_cast<LRESULT>(state->cardBrush);
    }
    case WM_CTLCOLOREDIT: {
        if (!state) {
            break;
        }
        HDC dc = reinterpret_cast<HDC>(wParam);
        SetTextColor(dc, colours::text);
        SetBkColor(dc, colours::input);
        return reinterpret_cast<LRESULT>(state->inputBrush);
    }
    case WM_CTLCOLORBTN: {
        if (!state) {
            break;
        }
        HDC dc = reinterpret_cast<HDC>(wParam);
        SetTextColor(dc, colours::text);
        SetBkColor(dc, colours::card);
        return reinterpret_cast<LRESULT>(state->cardBrush);
    }
    case WM_DRAWITEM: {
        drawOwnerButton(state, *reinterpret_cast<const DRAWITEMSTRUCT*>(lParam));
        return TRUE;
    }
    case WM_COMMAND: {
        if (!state) {
            break;
        }
        const int id = LOWORD(wParam);
        const int code = HIWORD(wParam);
        if (id == kIdCheck && code == BN_CLICKED) {
            syncWarning(state);
            InvalidateRect(hwnd, nullptr, FALSE);
        } else if (id == kIdLink && code == BN_CLICKED) {
            ShellExecuteW(hwnd, L"open", state->spec->linkUrl, nullptr, nullptr, SW_SHOWNORMAL);
        } else if (id == IDOK) {
            state->result.answered = true;
            state->result.send = SendMessageW(state->check, BM_GETCHECK, 0, 0) == BST_CHECKED;
            state->done = true;
            DestroyWindow(hwnd);
        } else if (id == IDCANCEL) {
            state->done = true;
            DestroyWindow(hwnd);
        }
        return 0;
    }
    case WM_CLOSE:
        state->done = true;
        DestroyWindow(hwnd);
        return 0;
    case WM_SETCURSOR: {
        POINT point;
        GetCursorPos(&point);
        HWND over = WindowFromPoint(point);
        if (over && GetDlgCtrlID(over) == kIdLink) {
            SetCursor(LoadCursorW(nullptr, IDC_HAND));
            return TRUE;
        }
        break;
    }
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

} // namespace detail

// Shows the window and blocks until it is answered or closed. Safe before any Qt object exists.
inline Result show(const Spec& spec)
{
    detail::State state;
    state.spec = &spec;

    WNDCLASSEXW cls = {};
    cls.cbSize = sizeof(cls);
    cls.lpfnWndProc = detail::wndProc;
    cls.hInstance = GetModuleHandleW(nullptr);
    cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    cls.hbrBackground = nullptr;
    cls.lpszClassName = L"RentaPCReportingNotice";
    RegisterClassExW(&cls); // a second registration (re-ask after the first) fails harmlessly

    const int clientW = detail::kClientWidth;
    const int clientH = detail::contentHeight(spec);
    RECT frame = { 0, 0, clientW, clientH };
    const DWORD style = WS_CAPTION | WS_SYSMENU;
    AdjustWindowRect(&frame, style, FALSE);
    const int outerW = frame.right - frame.left;
    const int outerH = frame.bottom - frame.top;
    const int left = (GetSystemMetrics(SM_CXSCREEN) - outerW) / 2;
    const int top = (GetSystemMetrics(SM_CYSCREEN) - outerH) / 2;

    HWND hwnd = CreateWindowExW(WS_EX_APPWINDOW, cls.lpszClassName, spec.title, style, left, top, outerW,
                                outerH, nullptr, nullptr, cls.hInstance, &state);
    if (!hwnd) {
        return Result{};
    }
    detail::setIcons(hwnd, &state);
    ShowWindow(hwnd, SW_SHOW);
    SetForegroundWindow(hwnd);
    if (state.ok) {
        SetFocus(state.ok);
    }

    // WM_DESTROY posts WM_QUIT, so this loop ends after DestroyWindow has returned; keeping
    // GetMessageW as the condition also takes that WM_QUIT out of the queue for the next show().
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_RETURN) {
            detail::clickOnEnter(&state, msg.hwnd);
            continue;
        }
        if (!IsDialogMessageW(hwnd, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    if (state.font) {
        DeleteObject(state.font);
    }
    if (state.smallFont) {
        DeleteObject(state.smallFont);
    }
    if (state.monoFont) {
        DeleteObject(state.monoFont);
    }
    if (state.cardBrush) {
        DeleteObject(state.cardBrush);
    }
    if (state.inputBrush) {
        DeleteObject(state.inputBrush);
    }
    if (state.lineBrush) {
        DeleteObject(state.lineBrush);
    }
    if (state.bigIcon) {
        DestroyIcon(state.bigIcon);
    }
    if (state.smallIcon) {
        DestroyIcon(state.smallIcon);
    }
    if (state.msftedit) {
        FreeLibrary(state.msftedit);
    }
    if (state.uxtheme) {
        FreeLibrary(state.uxtheme);
    }
    if (state.dwmapi) {
        FreeLibrary(state.dwmapi);
    }
    return state.result;
}

// The words, from docs/spec/copy.md "Setup window". The notice below is the short notice;
// installer/PRIVACY-NOTICE.txt carries it verbatim as its first paragraph (tst_reporting_consent pins
// that), so the setup window (which shows the whole file) and the in-app ask never say different things.
namespace strings {

inline constexpr const wchar_t* kNoticeEn
    = L"To fix problems, RentaPC sends crash reports and logs to Sentry, a third-party service we use "
      L"to receive them, and sends stream quality numbers and session evidence to RentaPC. They never "
      L"include your PIN, password, email or phone number. You can change this any time in RentaPC "
      L"Settings.";
inline constexpr const wchar_t* kNoticeAr
    = L"لنتمكن من إصلاح المشكلات، يرسل RentaPC تقارير الأعطال والسجلات إلى Sentry، وهي خدمة خارجية "
      L"نستخدمها لاستلامها، ويرسل أرقام جودة البث وأدلة الجلسات إلى RentaPC. لا تتضمن أبدًا رمز PIN أو "
      L"كلمة المرور أو البريد الإلكتروني أو رقم الهاتف. يمكنك تغيير ذلك في أي وقت من إعدادات RentaPC.";

inline constexpr const wchar_t* kUrl = L"https://rentapc.online/data-collection";

inline Spec baseSpec(bool initialSend)
{
    Spec spec;
    spec.title = L"RentaPC setup";
    spec.initialSend = initialSend;
    spec.checkbox = L"send crash reports, logs and session evidence";
    spec.warning = L"We can't give proper support for errors with this turned off.";
    spec.linkLabel = L"What we collect \u2197";
    spec.linkUrl = kUrl;
    spec.changesHeading = L"What changed";
    return spec;
}

} // namespace strings

} // namespace reporting_consent_window

#endif // _WIN32 && RENTAPC_CONSENT_WINDOW
