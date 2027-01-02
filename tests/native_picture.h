#pragma once

// Saves a picture of a native window for the look checks (10-08 setup window, 10-06 W1/W2). The
// tests always call it; it does nothing and returns true while SEATHUB_LOOK_DIR is empty, so an
// ordinary suite run writes no files. With SEATHUB_LOOK_DIR set, it draws the window with
// PrintWindow(..., PW_RENDERFULLCONTENT) into an image and writes <dir>/<state>.png. A picture of
// one colour means the window did not draw (some desktops and windows need the plain flag), so it
// draws once more with flag 0; it returns false when drawing or saving fails, or when the second
// picture is still one colour.

#include <QByteArray>
#include <QDir>
#include <QImage>
#include <QString>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#ifndef PW_RENDERFULLCONTENT
#define PW_RENDERFULLCONTENT 0x00000002
#endif

namespace native_picture_detail {

inline bool oneColour(const QImage& image)
{
    if (image.isNull() || image.width() <= 0 || image.height() <= 0) {
        return true;
    }
    const QRgb first = image.pixel(0, 0);
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
            if (image.pixel(x, y) != first) {
                return false;
            }
        }
    }
    return true;
}

inline QImage drawWindow(HWND window, UINT flags)
{
    RECT rect = {};
    if (!GetWindowRect(window, &rect)) {
        return {};
    }
    const int width = rect.right - rect.left;
    const int height = rect.bottom - rect.top;
    if (width <= 0 || height <= 0) {
        return {};
    }
    QImage image(width, height, QImage::Format_RGB32);
    image.fill(Qt::white); // a window that drew nothing is then one colour, not uninitialised memory
    HDC screen = GetDC(nullptr);
    if (!screen) {
        return {};
    }
    HDC memory = CreateCompatibleDC(screen);
    if (!memory) {
        ReleaseDC(nullptr, screen);
        return {};
    }
    HBITMAP bitmap = CreateCompatibleBitmap(screen, width, height);
    if (!bitmap) {
        DeleteDC(memory);
        ReleaseDC(nullptr, screen);
        return {};
    }
    const HGDIOBJ old = SelectObject(memory, bitmap);
    const BOOL drawn = PrintWindow(window, memory, flags);
    if (drawn) {
        BITMAPINFO info = {};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = width;
        info.bmiHeader.biHeight = -height; // top-down rows
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;
        GetDIBits(memory, bitmap, 0, static_cast<UINT>(height), image.bits(), &info, DIB_RGB_COLORS);
    }
    SelectObject(memory, old);
    DeleteObject(bitmap);
    DeleteDC(memory);
    ReleaseDC(nullptr, screen);
    return drawn ? image : QImage();
}

} // namespace native_picture_detail

inline bool saveNativePicture(HWND window, const QString& state)
{
    const QString dir = qEnvironmentVariable("SEATHUB_LOOK_DIR").trimmed();
    if (dir.isEmpty()) {
        return true;
    }
    if (!window || !IsWindow(window)) {
        return false;
    }
    QImage image = native_picture_detail::drawWindow(window, PW_RENDERFULLCONTENT);
    if (native_picture_detail::oneColour(image)) {
        image = native_picture_detail::drawWindow(window, 0);
    }
    if (native_picture_detail::oneColour(image)) {
        return false;
    }
    if (!QDir().mkpath(dir)) {
        return false;
    }
    return image.save(QDir(dir).filePath(state + QStringLiteral(".png")), "PNG");
}

#else

inline bool saveNativePicture(void* window, const QString& state)
{
    Q_UNUSED(window);
    Q_UNUSED(state);
    return true;
}

#endif
