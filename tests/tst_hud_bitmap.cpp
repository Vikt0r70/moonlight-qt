// Proof (a) of Plan 03-05's overlay spike (ADR-0045): the pixel-format contract between a
// Qt-rendered ARGB bitmap and the D3D11 overlay texture the engine builds from it.
//
// The chain under test is the whole one the HUD depends on:
//
//   QImage::Format_ARGB32            (what QPainter produces)
//     -> SDL_Surface, SDL_PIXELFORMAT_ARGB8888   (what the OverlayManager publishes)
//     -> ID3D11Texture2D, DXGI_FORMAT_B8G8R8A8_UNORM, IMMUTABLE,
//        pSysMem = surface->pixels, SysMemPitch = surface->pitch  (what the renderer uploads)
//     -> STAGING texture + CopyResource + Map    (how this test reads the GPU's own bytes back)
//
// The upload half is transcribed from `D3D11VARenderer::notifyOverlayUpdated`
// (app/streaming/video/ffmpeg-renderers/d3d11va.cpp:894-1014) field for field. It cannot be
// linked here: the method is private to a renderer class the fork's D-28 boundary forbids
// modifying. Reproducing it exactly is the point - if the engine's upload contract ever
// changes shape, this transcription is what has to change with it, and the test fails until
// it does.
//
// No window, no swapchain, no GPU and no video stream are involved: `D3D_DRIVER_TYPE_WARP`
// is the software rasteriser, so this runs on any Windows machine, including one with no
// Sunshine host anywhere near it.
//
// Proof (c) of Plan 03-05's overlay spike (ADR-0045): the SeatHub HUD producer itself - the
// bitmap, its layout, its alpha and its lifecycle. It shares this project with proof (a) because
// both answer the same question from opposite ends: (a) says the engine's upload path consumes
// exactly what a `QImage::Format_ARGB32` produces, (c) says the bytes put on that path are the
// HUD the design system asks for.
//
// The producer is deliberately linkable with no engine in it (`SeatHubClient` injects the
// publisher that reaches `OverlayManager`), so nothing here needs an SDL window, a D3D11 device
// or a streaming session.
//
// Build (nothing is on PATH machine-wide - Qt and MSVC are both absolute):
//   call "<VS BuildTools>\VC\Auxiliary\Build\vcvars64.bat"
//   set PATH=C:\Qt\6.11.2\msvc2022_64\bin;%PATH%
//   cd tests && qmake tst_hud_bitmap.pro && jom && tst_hud_bitmap.exe -o out.txt,txt

#include <QtTest>

#include <QFile>
#include <QImage>
#include <QList>
#include <QMutex>
#include <QMutexLocker>
#include <QScopeGuard>

#include <atomic>

// Don't let SDL hook the main function Qt Test provides (see `app/main.cpp`), or `QTEST_MAIN`
// expands to `SDL_main` and the link fails with "unresolved external symbol main".
#define SDL_MAIN_HANDLED
#include <SDL.h>

#include "seathub/hud_overlay.h"

#ifdef Q_OS_WIN32
#include <d3d11.h>
#include <dxgi.h>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;
#endif

namespace {

// A small image whose channels and alpha are all distinguishable, so a swapped channel, a
// premultiplied alpha or a stride error cannot pass by coincidence.
QImage makeTestImage()
{
    QImage image(64, 32, QImage::Format_ARGB32);
    image.fill(QColor(0, 0, 0, 0).rgba());

    for (int y = 0; y < image.height(); y++) {
        for (int x = 0; x < image.width(); x++) {
            if (x < 32) {
                // Straight 25% white: if anything premultiplies, this becomes 0x40404040 and
                // the byte comparison below sees it.
                image.setPixel(x, y, qRgba(0xFF, 0xFF, 0xFF, 0x40));
            }
            else {
                // Fully transparent, but with colour information left in the low bytes -
                // alpha must be the only thing that hides it.
                image.setPixel(x, y, qRgba(0x00, 0xFF, 0x00, 0x00));
            }
        }
    }

    // An opaque marker with all three colour channels different from each other.
    for (int y = 4; y < 12; y++) {
        for (int x = 4; x < 12; x++) {
            image.setPixel(x, y, qRgba(0xFF, 0x00, 0x00, 0xFF));
        }
    }

    return image;
}

// The idiom `session.cpp` already uses for the window icon (session.cpp:1892-1897), and the
// one ADR-0045 records as the way a QImage becomes an overlay surface.
SDL_Surface* wrapQImage(const QImage& image)
{
    return SDL_CreateRGBSurfaceWithFormatFrom(const_cast<uchar*>(image.constBits()),
                                              image.width(),
                                              image.height(),
                                              32,
                                              image.bytesPerLine(),
                                              SDL_PIXELFORMAT_ARGB8888);
}

#ifdef Q_OS_WIN32

struct D3D11Fixture {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
};

bool createWarpDevice(D3D11Fixture& fixture)
{
    D3D_FEATURE_LEVEL level;
    const HRESULT hr = D3D11CreateDevice(nullptr,
                                         D3D_DRIVER_TYPE_WARP,
                                         nullptr,
                                         0,
                                         nullptr,
                                         0,
                                         D3D11_SDK_VERSION,
                                         &fixture.device,
                                         &level,
                                         &fixture.context);
    return SUCCEEDED(hr) && fixture.device && fixture.context;
}

// Transcribed from D3D11VARenderer::notifyOverlayUpdated (d3d11va.cpp:917-956).
HRESULT uploadOverlaySurface(ID3D11Device* device, SDL_Surface* surface,
                             ComPtr<ID3D11Texture2D>& texture,
                             ComPtr<ID3D11ShaderResourceView>& srv)
{
    D3D11_TEXTURE2D_DESC texDesc = {};
    texDesc.Width = surface->w;
    texDesc.Height = surface->h;
    texDesc.MipLevels = 1;
    texDesc.ArraySize = 1;
    texDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    texDesc.SampleDesc.Count = 1;
    texDesc.SampleDesc.Quality = 0;
    texDesc.Usage = D3D11_USAGE_IMMUTABLE;
    texDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    texDesc.CPUAccessFlags = 0;
    texDesc.MiscFlags = 0;

    D3D11_SUBRESOURCE_DATA texData = {};
    texData.pSysMem = surface->pixels;
    texData.SysMemPitch = surface->pitch;

    HRESULT hr = device->CreateTexture2D(&texDesc, &texData, &texture);
    if (FAILED(hr)) {
        return hr;
    }

    return device->CreateShaderResourceView(reinterpret_cast<ID3D11Resource*>(texture.Get()),
                                            nullptr, &srv);
}

// Reads the texture back through a STAGING copy, which is the only way to see what the GPU
// actually stored for a given input - the intermediate IMMUTABLE texture is not mappable.
bool readBackTexture(ID3D11Device* device, ID3D11DeviceContext* context,
                     ID3D11Texture2D* texture, QByteArray& bytes, UINT& rowPitch)
{
    D3D11_TEXTURE2D_DESC desc = {};
    texture->GetDesc(&desc);

    D3D11_TEXTURE2D_DESC stagingDesc = desc;
    stagingDesc.Usage = D3D11_USAGE_STAGING;
    stagingDesc.BindFlags = 0;
    stagingDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    stagingDesc.MiscFlags = 0;

    ComPtr<ID3D11Texture2D> staging;
    if (FAILED(device->CreateTexture2D(&stagingDesc, nullptr, &staging))) {
        return false;
    }

    context->CopyResource(reinterpret_cast<ID3D11Resource*>(staging.Get()),
                          reinterpret_cast<ID3D11Resource*>(texture));

    D3D11_MAPPED_SUBRESOURCE mapped = {};
    if (FAILED(context->Map(reinterpret_cast<ID3D11Resource*>(staging.Get()), 0,
                            D3D11_MAP_READ, 0, &mapped))) {
        return false;
    }

    rowPitch = mapped.RowPitch;
    bytes.resize(static_cast<int>(rowPitch) * desc.Height);
    for (UINT y = 0; y < desc.Height; y++) {
        memcpy(bytes.data() + y * rowPitch,
               static_cast<const Uint8*>(mapped.pData) + y * rowPitch,
               rowPitch);
    }

    context->Unmap(reinterpret_cast<ID3D11Resource*>(staging.Get()), 0);
    return true;
}

#endif // Q_OS_WIN32

// Drives a real `HudOverlay` with a clock the test owns and a publisher that captures what the
// production publisher would hand to `OverlayManager`.
//
// It copies the pixels out immediately rather than keeping the surface: that is what a renderer
// which consumes the bitmap right away does (`D3D11VARenderer::notifyOverlayUpdated()` uploads it
// inside the call), and the copy also lets assertions run after the publisher has returned. The
// surface it copies from owns its own pixels since CR-03 - `HudOverlay::publishStrip()` allocates
// and fills a real `SDL_Surface` rather than wrapping the `QImage` it just drew into - so the
// transfer below (free after copying) is the ownership hand-over `updateOverlaySurface()`
// documents. `hudSurfaceOutlivesThePublisherCall` covers the other consumer, `SdlRenderer`, which
// takes the surface at its next frame instead.
class HudHarness
{
public:
    HudHarness()
    {
        m_hud.setClock([this]() { return m_nowMs.load(); });
        m_hud.setPublisher([this](SDL_Surface* surface) {
            if (surface == nullptr) {
                QMutexLocker locker(&m_mutex);
                ++m_hides;
                return true;
            }

            QImage copy(surface->w, surface->h, QImage::Format_ARGB32);
            for (int y = 0; y < surface->h; y++) {
                memcpy(copy.scanLine(y),
                       static_cast<const uchar*>(surface->pixels) + y * surface->pitch,
                       size_t(surface->w) * 4);
            }

            // Locked, and the clock above is atomic, because `beginSession()` starts a real
            // SDL_AddTimer heartbeat as soon as SDL's event subsystem is up: on the timer
            // thread the publisher and the clock are reachable concurrently with the test
            // thread. The product does not care - it only ever reads the surface inside the
            // publisher call - but an unlocked harness would be a data race in the test.
            QMutexLocker locker(&m_mutex);
            m_formats.append(int(surface->format->format));
            m_mustLock.append(SDL_MUSTLOCK(surface) != 0);
            m_frames.append(copy);

            SDL_FreeSurface(surface);
            return true;
        });
    }

    ~HudHarness()
    {
        // Stop the heartbeat before the capturing lambdas above go away.
        m_hud.endSession();
    }

    HudOverlay& hud() { return m_hud; }

    void advance(qint64 ms) { m_nowMs.store(m_nowMs.load() + ms); }

    int hides() const { QMutexLocker locker(&m_mutex); return m_hides; }
    const QList<QImage> frames() const { QMutexLocker locker(&m_mutex); return m_frames; }
    const QList<int> formats() const { QMutexLocker locker(&m_mutex); return m_formats; }
    const QList<bool> mustLock() const { QMutexLocker locker(&m_mutex); return m_mustLock; }

private:
    HudOverlay m_hud;
    std::atomic<qint64> m_nowMs{1000000};
    mutable QMutex m_mutex;
    int m_hides = 0;
    QList<QImage> m_frames;
    QList<int> m_formats;
    QList<bool> m_mustLock;
};

// Reads a file from the fork root (the path comes from the `FORK_ROOT` define in the .pro).
QString readForkFile(const QString& relativePath)
{
    QFile file(QStringLiteral(FORK_ROOT) + QLatin1Char('/') + relativePath);
    if (!file.open(QIODevice::ReadOnly)) {
        return QString();
    }
    return QString::fromUtf8(file.readAll());
}

// Pixels of `image` that are `rgb` to within `tolerance` per channel and fully opaque. Fully
// opaque, so a partly covered edge (which is straight alpha and keeps its colour, but is not the
// point of these checks) cannot be counted twice or miscounted.
int countColour(const QImage& image, QRgb rgb, int tolerance = 6)
{
    int count = 0;
    for (int y = 0; y < image.height(); y++) {
        for (int x = 0; x < image.width(); x++) {
            const QRgb pixel = image.pixel(x, y);
            if (qAlpha(pixel) == 255 && qAbs(qRed(pixel) - qRed(rgb)) <= tolerance
                && qAbs(qGreen(pixel) - qGreen(rgb)) <= tolerance
                && qAbs(qBlue(pixel) - qBlue(rgb)) <= tolerance) {
                count++;
            }
        }
    }
    return count;
}

// The runs of non-transparent pixels along one row, as [first, last] column pairs. The strip and
// the card are each an opaque filled panel, so the row through their middle is two runs when they
// are apart and one when they touch.
QList<QPair<int, int>> opaqueRuns(const QImage& image, int y)
{
    QList<QPair<int, int>> runs;
    int start = -1;
    for (int x = 0; x < image.width(); x++) {
        const bool opaque = qAlpha(image.pixel(x, y)) > 0;
        if (opaque && start < 0) {
            start = x;
        }
        else if (!opaque && start >= 0) {
            runs.append(qMakePair(start, x - 1));
            start = -1;
        }
    }
    if (start >= 0) {
        runs.append(qMakePair(start, image.width() - 1));
    }
    return runs;
}

} // namespace

class TestHudBitmap : public QObject
{
    Q_OBJECT

private slots:
    // The format assumption the whole path rests on, asserted without any GPU involvement:
    // SDL_PIXELFORMAT_ARGB8888 is BGRA in memory on a little-endian machine, which is exactly
    // what QImage::Format_ARGB32 is.
    void sdlArgb8888MatchesQImageArgb32InMemory()
    {
        QImage image(2, 1, QImage::Format_ARGB32);
        image.setPixel(0, 0, qRgba(0xFF, 0x00, 0x00, 0x80));
        image.setPixel(1, 0, qRgba(0x12, 0x34, 0x56, 0x78));

        SDL_Surface* surface = wrapQImage(image);
        QVERIFY(surface != nullptr);
        QCOMPARE(surface->format->format, SDL_PIXELFORMAT_ARGB8888);

        // SDL's own decoder agrees with the alpha/colour split we wrote.
        Uint8 r = 0, g = 0, b = 0, a = 0;
        SDL_GetRGBA(*static_cast<const Uint32*>(surface->pixels), surface->format, &r, &g, &b, &a);
        QCOMPARE(r, Uint8(0xFF));
        QCOMPARE(g, Uint8(0x00));
        QCOMPARE(b, Uint8(0x00));
        QCOMPARE(a, Uint8(0x80));

        SDL_GetRGBA(*(reinterpret_cast<const Uint32*>(surface->pixels) + 1),
                    surface->format, &r, &g, &b, &a);
        QCOMPARE(r, Uint8(0x12));
        QCOMPARE(g, Uint8(0x34));
        QCOMPARE(b, Uint8(0x56));
        QCOMPARE(a, Uint8(0x78));

        // And the raw byte order is the one the upload path assumes: B, G, R, A.
        const Uint8* bytes = static_cast<const Uint8*>(surface->pixels);
        QCOMPARE(bytes[0], Uint8(0x00));   // blue
        QCOMPARE(bytes[1], Uint8(0x00));   // green
        QCOMPARE(bytes[2], Uint8(0xFF));   // red
        QCOMPARE(bytes[3], Uint8(0x80));   // alpha

        SDL_FreeSurface(surface);
    }

    // The guards `D3D11VARenderer::notifyOverlayUpdated` asserts before it touches a surface.
    void wrappedImageSatisfiesTheRenderersSurfaceGuards()
    {
        QImage image = makeTestImage();
        SDL_Surface* surface = wrapQImage(image);
        QVERIFY(surface != nullptr);

        QCOMPARE(surface->format->format, SDL_PIXELFORMAT_ARGB8888);
        QVERIFY(!SDL_MUSTLOCK(surface));
        QCOMPARE(surface->w, 64);
        QCOMPARE(surface->h, 32);
        QCOMPARE(surface->pitch, image.bytesPerLine());

        SDL_FreeSurface(surface);
    }

#ifdef Q_OS_WIN32
    void exactUploadPathRoundTripsChannelsAndStraightAlpha()
    {
        D3D11Fixture fixture;
        if (!createWarpDevice(fixture)) {
            QSKIP("No D3D11 device is available in this environment, not even WARP");
        }

        const QImage image = makeTestImage();
        SDL_Surface* surface = wrapQImage(image);
        QVERIFY(surface != nullptr);

        ComPtr<ID3D11Texture2D> texture;
        ComPtr<ID3D11ShaderResourceView> srv;
        const HRESULT hr = uploadOverlaySurface(fixture.device.Get(), surface, texture, srv);
        QVERIFY2(SUCCEEDED(hr), "the engine's exact CreateTexture2D/CreateShaderResourceView path failed");
        QVERIFY(texture && srv);

        D3D11_TEXTURE2D_DESC desc = {};
        texture->GetDesc(&desc);
        QCOMPARE(desc.Width, UINT(64));
        QCOMPARE(desc.Height, UINT(32));
        QCOMPARE(int(desc.Format), int(DXGI_FORMAT_B8G8R8A8_UNORM));
        QCOMPARE(int(desc.Usage), int(D3D11_USAGE_IMMUTABLE));
        QCOMPARE(int(desc.BindFlags), int(D3D11_BIND_SHADER_RESOURCE));

        QByteArray gpuBytes;
        UINT rowPitch = 0;
        QVERIFY(readBackTexture(fixture.device.Get(), fixture.context.Get(), texture.Get(),
                                gpuBytes, rowPitch));
        QVERIFY(rowPitch >= UINT(image.width() * 4));

        // Byte-for-byte: every channel, every row, and the row stride the engine passes.
        const int rowBytes = image.width() * 4;
        for (int y = 0; y < image.height(); y++) {
            QCOMPARE(memcmp(gpuBytes.constData() + y * rowPitch,
                            image.constScanLine(y),
                            rowBytes),
                     0);
        }

        SDL_FreeSurface(surface);
    }

    void premultipliedInputWouldBeDetectable()
    {
        // Guards the previous test's value: the 25%-white half is stored straight, so a
        // premultiplied input really would differ. This asserts the *expectation* the byte
        // comparison above relies on, so a future change that made both sides premultiplied
        // could not make the round trip pass vacuously.
        const QImage image = makeTestImage();
        SDL_Surface* surface = wrapQImage(image);
        QVERIFY(surface != nullptr);

        Uint8 r = 0, g = 0, b = 0, a = 0;
        SDL_GetRGBA(static_cast<const Uint32*>(surface->pixels)[0], surface->format, &r, &g, &b, &a);
        QCOMPARE(a, Uint8(0x40));
        QCOMPARE(r, Uint8(0xFF));
        QCOMPARE(g, Uint8(0xFF));
        QCOMPARE(b, Uint8(0xFF));
        QVERIFY2(!(r == 0x40 && g == 0x40 && b == 0x40),
                 "the fixture must not already be premultiplied");

        SDL_FreeSurface(surface);
    }
#endif // Q_OS_WIN32

    // ---------------------------------------------------------------------------------------
    // Proof (c): the HUD producer.
    // ---------------------------------------------------------------------------------------

    // D-20: Time left's red is `Tokens.destructiveDefault`, pinned mechanically so a change to
    // the generated token file cannot drift silently from `osd_renderer.cpp`'s own
    // `kOsdDestructive` constant (its own comment names this exact property).
    void hudUsesTheGeneratedDesignTokens()
    {
        const QString tokens = readForkFile(QStringLiteral("app/gui/Tokens.qml"));
        QVERIFY2(!tokens.isEmpty(), "app/gui/Tokens.qml could not be read - is FORK_ROOT right?");

        QVERIFY2(tokens.contains(QStringLiteral("destructiveDefault: \"#ef4444\"")),
                 "Tokens.qml no longer declares destructiveDefault: \"#ef4444\"");
    }

    // Plan 06.6-20 (D-17/D-20): every OSD colour token the generated Tokens.qml declares matches
    // the constant `osd_renderer.h` compiles in - so a design-token regen (or a hand-edit of the
    // generated file, which must never happen) cannot drift silently from what the renderer
    // actually draws. `hudUsesTheGeneratedDesignTokens` above already pins `destructiveDefault`;
    // this pins the other four osd-prefixed tokens the renderer also reads.
    void osdColoursAreTheGeneratedTokens()
    {
        const QString tokens = readForkFile(QStringLiteral("app/gui/Tokens.qml"));
        QVERIFY2(!tokens.isEmpty(), "app/gui/Tokens.qml could not be read - is FORK_ROOT right?");

        auto hex = [](QRgb rgb) {
            return QStringLiteral("#%1").arg(rgb & 0xFFFFFFu, 6, 16, QLatin1Char('0'));
        };

        QVERIFY2(tokens.contains(QStringLiteral("osdLabelDefault: \"%1\"").arg(hex(kOsdLabel))),
                 qPrintable(QStringLiteral("Tokens.qml's osdLabelDefault must be %1 (kOsdLabel)")
                                .arg(hex(kOsdLabel))));
        QVERIFY2(tokens.contains(
                     QStringLiteral("osdLabelMediaDefault: \"%1\"").arg(hex(kOsdLabelMedia))),
                 qPrintable(QStringLiteral("Tokens.qml's osdLabelMediaDefault must be %1 (kOsdLabelMedia)")
                                .arg(hex(kOsdLabelMedia))));
        QVERIFY2(tokens.contains(QStringLiteral("osdValueDefault: \"%1\"").arg(hex(kOsdValue))),
                 qPrintable(QStringLiteral("Tokens.qml's osdValueDefault must be %1 (kOsdValue)")
                                .arg(hex(kOsdValue))));
        QVERIFY2(tokens.contains(QStringLiteral("osdOutlineDefault: Qt.rgba(0, 0, 0, 0.85)")),
                 "Tokens.qml's osdOutlineDefault must be the generator's Qt.rgba(0, 0, 0, 0.85) "
                 "form (kOsdOutline: black, 0.85 alpha)");
        QVERIFY2(tokens.contains(QStringLiteral("destructiveDefault: \"%1\"").arg(hex(kOsdDestructive))),
                 qPrintable(QStringLiteral("Tokens.qml's destructiveDefault must be %1 (kOsdDestructive)")
                                .arg(hex(kOsdDestructive))));
    }

    // Plan 06.6-20 (D-17/D-20): Time left's own two colours - the white reminder and the red final
    // state - are exactly the tokens `osdColoursAreTheGeneratedTokens` just pinned above, not some
    // other white or red the renderer might drift to independently.
    void timeLeftColoursAreTheTokens()
    {
        HudHarness harness;
        harness.hud().beginSession();

        harness.hud().noteCreditMinutes(10);
        harness.hud().tick();
        const QImage reminder = harness.frames().last();
        QVERIFY2(countColour(reminder, kOsdValue, 0) > 0,
                 "the ten-minute reminder's fill must be osdValueDefault");
        QCOMPARE(countColour(reminder, kOsdDestructive, 0), 0);

        harness.hud().noteCreditMinutes(5);
        harness.hud().tick();
        const QImage redFrame = harness.frames().last();
        QVERIFY2(countColour(redFrame, kOsdDestructive, 0) > 0,
                 "the five-minute final state's fill must be destructiveDefault");
        QCOMPARE(countColour(redFrame, kOsdValue, 0), 0);

        harness.hud().endSession();
    }

    // The published surface is what `OverlayManager::updateOverlaySurface()` accepts and what
    // `notifyOverlayUpdated()` uploads without asserting - the same three guards proof (a)
    // asserts on a synthetic image, now asserted on Time left's real output.
    void hudPublishesASurfaceTheRendererAccepts()
    {
        HudHarness harness;
        harness.hud().beginSession();
        harness.hud().noteCreditMinutes(9);
        harness.hud().tick();

        QVERIFY(harness.frames().size() >= 1);
        QCOMPARE(harness.formats().last(), int(SDL_PIXELFORMAT_ARGB8888));
        QVERIFY2(!harness.mustLock().last(), "the renderer asserts a surface that needs no locking");

        const QImage expected = harness.hud().compositor().composedBottom();
        const QImage published = harness.frames().last();
        QCOMPARE(published.size(), expected.size());
        for (int y = 0; y < expected.height(); y++) {
            QCOMPARE(memcmp(published.constScanLine(y), expected.constScanLine(y),
                            size_t(expected.width()) * 4),
                     0);
        }

        harness.hud().endSession();
    }

    // CR-03: the surface has to stay valid until whatever consumes it has consumed it.
    //
    // `D3D11VARenderer` uploads inside `notifyOverlayUpdated()`, but `SdlRenderer` declares no
    // `notifyOverlayUpdated()` at all - it inherits the base class's no-op - and takes the bitmap
    // in `renderOverlay()` on its next frame. This test is that renderer: it keeps the surface the
    // publisher returns, reads it afterwards, and only then frees it.
    void hudSurfaceOutlivesThePublisherCall()
    {
        SDL_Surface* handedOver = nullptr;
        int publishes = 0;

        HudOverlay hud;
        hud.setClock([]() { return qint64(1000000); });
        hud.setPublisher([&handedOver, &publishes](SDL_Surface* surface) {
            if (surface == nullptr) {
                return true;   // "hide": nothing to read later
            }
            if (handedOver != nullptr) {
                SDL_FreeSurface(handedOver);   // a republish replaces what this fake renderer holds
            }
            handedOver = surface;
            ++publishes;
            return true;
        });

        hud.beginSession();
        hud.noteCreditMinutes(9);
        hud.tick();
        QVERIFY(publishes >= 1);
        QVERIFY(handedOver != nullptr);

        // The structural half of the guarantee: a real allocation, not a view onto a buffer this
        // class owns (SDL_PREALLOC is exactly "surface->pixels is not owned by this surface").
        QVERIFY2((handedOver->flags & SDL_PREALLOC) == 0,
                 "the surface must own its pixels");

        // And the observable half: the pixels are still Time left's, read after the publisher
        // call returned and with the `QImage` it drew into long gone.
        const QImage expected = hud.compositor().composedBottom();
        QCOMPARE(handedOver->w, expected.width());
        QCOMPARE(handedOver->h, expected.height());
        QCOMPARE(handedOver->format->format, SDL_PIXELFORMAT_ARGB8888);
        QVERIFY2(!SDL_MUSTLOCK(handedOver), "the renderer asserts a surface that needs no locking");
        for (int y = 0; y < expected.height(); y++) {
            QCOMPARE(memcmp(static_cast<const uchar*>(handedOver->pixels) + y * handedOver->pitch,
                            expected.constScanLine(y), size_t(expected.width()) * 4),
                     0);
        }

        SDL_FreeSurface(handedOver);   // the late consumer's job, once it has consumed it
        handedOver = nullptr;
        hud.endSession();
    }

    // ---------------------------------------------------------------------------------------
    // Plan 22 (D-11/D-16/D-20/D-21): the owner's Time-left rule, in full - the one-minute white
    // reminder, red from five to the end, the top-up re-run, and whole minutes only. Replaces the
    // CUST-15 low-balance warning cards this section used to pin (`hud_overlay.cpp`'s own comment
    // on Plan 14's separate D-11 thresholds already said as much: "Plan 22 retires" them).
    // ---------------------------------------------------------------------------------------

    // D-11/D-16: the first fresh read at or below ten minutes shows white for exactly one minute
    // on the injected (monotonic) clock, then hides on the very next tick.
    void reminderShowsOneMinuteThenGoes()
    {
        HudHarness harness;
        harness.hud().beginSession();

        harness.hud().noteCreditMinutes(10);
        harness.hud().tick();
        QVERIFY2(!harness.hud().compositor().composedBottom().isNull(),
                 "a ten-minute fresh read must show the reminder");
        QImage frame = harness.frames().last();
        QVERIFY2(countColour(frame, kOsdValue, 0) > 0, "the reminder is white");
        QCOMPARE(countColour(frame, kOsdDestructive, 0), 0);

        // One second short of the minute, on the clock the test owns: still up.
        harness.advance(HudOverlay::kReminderMs - 1000);
        harness.hud().tick();
        QVERIFY2(!harness.hud().compositor().composedBottom().isNull(),
                 "the reminder must still be up one second before its minute is up");

        // The minute is up: gone on the very next tick.
        harness.advance(1000);
        harness.hud().tick();
        QVERIFY2(harness.hud().compositor().composedBottom().isNull(),
                 "the reminder must hide once its one-minute window has passed");

        harness.hud().endSession();
    }

    // D-11/D-20: the first fresh read at or below five minutes shows red and stays red through
    // every later read down to and including `0 min` - it never reverts to hidden or white on its
    // own, only a top-up above it can move it (`topUpResetsAndReruns`).
    void redFromFiveToTheEnd()
    {
        HudHarness harness;
        harness.hud().beginSession();

        harness.hud().noteCreditMinutes(5);
        harness.hud().tick();
        QVERIFY2(countColour(harness.frames().last(), kOsdDestructive, 0) > 0,
                 "five minutes shows red");

        for (const qint64 minutes : {qint64(4), qint64(3), qint64(0)}) {
            harness.hud().noteCreditMinutes(minutes);
            harness.hud().tick();
            QVERIFY2(!harness.hud().compositor().composedBottom().isNull(),
                     qPrintable(QStringLiteral("%1 min must still be shown").arg(minutes)));
            QVERIFY2(countColour(harness.frames().last(), kOsdDestructive, 0) > 0,
                     qPrintable(QStringLiteral("%1 min must stay red").arg(minutes)));
        }

        harness.hud().endSession();
    }

    // D-11: a jump straight past the reminder band (eleven to four) shows red at once - Critical
    // wins from any state, and the one-minute white reminder is never shown retroactively.
    void jumpElevenToFourGoesRed()
    {
        HudHarness harness;
        harness.hud().beginSession();

        harness.hud().noteCreditMinutes(11);
        harness.hud().tick();
        QVERIFY2(harness.hud().compositor().composedBottom().isNull(),
                 "eleven minutes shows nothing");

        harness.hud().noteCreditMinutes(4);
        harness.hud().tick();
        const QImage frame = harness.frames().last();
        QVERIFY2(!frame.isNull(), "four minutes must be drawn");
        QVERIFY2(countColour(frame, kOsdDestructive, 0) > 0, "four minutes is red");
        QCOMPARE(countColour(frame, kOsdValue, 0), 0);

        harness.hud().endSession();
    }

    // T057 / ADR-0080: a warm-return session may start below the 15-minute Play floor. A new
    // session whose first fresh read is 8 shows the white reminder at once, hides it after
    // `kReminderMs` on the injected clock (no real minute is waited), does not re-fire on a read
    // that is still above five, and shows red from the first read at or below five to the end.
    void aSessionThatBeginsBetweenSixAndTenShowsTheReminderThenRed()
    {
        HudHarness harness;
        harness.hud().beginSession();

        harness.hud().noteCreditMinutes(8);
        harness.hud().tick();
        QVERIFY2(!harness.hud().compositor().composedBottom().isNull(),
                 "an eight-minute first read must show the reminder");
        const QImage reminder = harness.frames().last();
        QVERIFY2(countColour(reminder, kOsdValue, 0) > 0, "the reminder is white");
        QCOMPARE(countColour(reminder, kOsdDestructive, 0), 0);

        harness.advance(HudOverlay::kReminderMs - 1000);
        harness.hud().tick();
        QVERIFY2(!harness.hud().compositor().composedBottom().isNull(),
                 "the reminder is still up one second before its minute is up");

        harness.advance(1000);
        harness.hud().tick();
        QVERIFY2(harness.hud().compositor().composedBottom().isNull(),
                 "the reminder hides once its one-minute window has passed");

        // A later read that is still above five (a plain descent, no top-up) does not re-fire it.
        harness.hud().noteCreditMinutes(7);
        harness.hud().tick();
        QVERIFY2(harness.hud().compositor().composedBottom().isNull(),
                 "a read still above five stays hidden after the reminder was spent");

        // The first read at five shows red and keeps it red until the session ends.
        harness.hud().noteCreditMinutes(5);
        harness.hud().tick();
        QVERIFY2(countColour(harness.frames().last(), kOsdDestructive, 0) > 0,
                 "five minutes shows red");
        QCOMPARE(countColour(harness.frames().last(), kOsdValue, 0), 0);
        harness.advance(HudOverlay::kReminderMs * 5);
        harness.hud().tick();
        QVERIFY2(countColour(harness.frames().last(), kOsdDestructive, 0) > 0,
                 "red stays until the session ends, however much time passes");

        harness.hud().endSession();
    }

    // T057 / ADR-0080: a session whose first fresh read is already below five shows red at once,
    // never the white reminder first.
    void aSessionThatBeginsBelowFiveShowsRedAtOnce()
    {
        HudHarness harness;
        harness.hud().beginSession();

        harness.hud().noteCreditMinutes(4);
        harness.hud().tick();
        const QImage frame = harness.frames().last();
        QVERIFY2(!frame.isNull(), "a four-minute first read must be drawn");
        QVERIFY2(countColour(frame, kOsdDestructive, 0) > 0, "a four-minute first read is red");
        QCOMPARE(countColour(frame, kOsdValue, 0), 0);

        harness.hud().endSession();
    }

    // T057 / ADR-0080: the pre-stream balance alone never shows Time left, however low it is and
    // however long the session runs - only a fresh in-stream read does (D-16).
    void aLowPreStreamSeedAloneNeverShows()
    {
        HudHarness harness;
        harness.hud().beginSession();

        harness.hud().seedCreditMinutes(4);
        harness.hud().tick();
        harness.advance(HudOverlay::kReminderMs * 2);
        harness.hud().tick();
        QVERIFY2(harness.hud().compositor().composedBottom().isNull(),
                 "a low pre-stream seed alone must not show Time left");
        QCOMPARE(harness.frames().size(), 0);

        harness.hud().endSession();
    }

    // D-21: a fresh read above the previous one is a top-up. Time left goes away and the rule
    // above runs again on the new balance: a genuine descent to ten still shows the reminder, a
    // top-up into 6-10 shows it again, and a top-up that itself lands at or below five shows red
    // at once rather than the reminder.
    void topUpResetsAndReruns()
    {
        HudHarness harness;
        harness.hud().beginSession();

        // Red at four.
        harness.hud().noteCreditMinutes(4);
        harness.hud().tick();
        QVERIFY(countColour(harness.frames().last(), kOsdDestructive, 0) > 0);

        // A rise to thirty is a top-up: Time left goes away.
        harness.hud().noteCreditMinutes(30);
        harness.hud().tick();
        QVERIFY2(harness.hud().compositor().composedBottom().isNull(),
                 "a top-up above the reminder band must hide Time left");

        // A genuine descent (not a top-up) back to ten shows the white reminder again.
        harness.hud().noteCreditMinutes(10);
        harness.hud().tick();
        QVERIFY2(countColour(harness.frames().last(), kOsdValue, 0) > 0,
                 "a descent to ten shows the reminder");

        // Let that reminder's minute run out, then descend further with no top-up: it must not
        // re-fire on its own (armed once per top-up-or-session, not once per read).
        harness.advance(HudOverlay::kReminderMs);
        harness.hud().tick();
        QVERIFY2(harness.hud().compositor().composedBottom().isNull(), "the reminder expired");
        harness.hud().noteCreditMinutes(7);
        harness.hud().tick();
        QVERIFY2(harness.hud().compositor().composedBottom().isNull(),
                 "a further descent alone must not re-fire the reminder");

        // A top-up into 6-10 shows the reminder again.
        harness.hud().noteCreditMinutes(8);
        harness.hud().tick();
        QVERIFY2(countColour(harness.frames().last(), kOsdValue, 0) > 0,
                 "a top-up into the 6-10 range shows the reminder again");

        // A top-up that still lands at or below five (e.g. a small refund from a deeper balance)
        // shows red at once, never the white reminder first: rules 1 and 2 both apply to the same
        // read (the literal re-run).
        harness.hud().noteCreditMinutes(2);
        harness.hud().tick();
        harness.hud().noteCreditMinutes(4);   // a rise from 2 - still a top-up, still critical
        harness.hud().tick();
        const QImage frame = harness.frames().last();
        QVERIFY2(countColour(frame, kOsdDestructive, 0) > 0,
                 "a top-up landing at or below five shows red at once");
        QCOMPARE(countColour(frame, kOsdValue, 0), 0);

        harness.hud().endSession();
    }

    // D-16: Time left is drawn in whole minutes, with no internal seconds countdown - the frame
    // stays byte-identical across ticks unless a new fresh read arrives.
    void wholeMinutesOnly()
    {
        HudHarness harness;
        harness.hud().beginSession();

        harness.hud().noteCreditMinutes(9);
        harness.hud().tick();
        const QImage first = harness.frames().last();
        QVERIFY(!first.isNull());

        for (int i = 0; i < 5; ++i) {
            harness.advance(1000);
            harness.hud().tick();
            QCOMPARE(harness.frames().last(), first);
        }

        harness.hud().endSession();
    }

    // ---------------------------------------------------------------------------------------
    // Plan 14 (D-09/D-11/D-13): the compositor Time left path. [Decided by executor, owner to
    // review]: `OverlayManager` holds one surface per slot, so the compositor owns it outright
    // once it has anything to draw - see `hud_overlay.h`'s own class comment for the full rule
    // these two tests are the RED/GREEN proof of.
    // ---------------------------------------------------------------------------------------

    // A fresh wallet read at or below ten minutes reaches the compositor and shows up through the
    // same publisher the legacy strip uses - on the next tick, not immediately
    // (`noteCreditMinutes()` only records the state; `tick()` decides the slot's frame each
    // cycle).
    void nineMinutesReadShowsTimeLeft()
    {
        HudHarness harness;
        harness.hud().beginSession();
        harness.hud().noteCreditMinutes(9);
        harness.hud().tick();

        QVERIFY2(!harness.hud().compositor().composedBottom().isNull(),
                 "a nine-minute fresh read must make the compositor visible");

        const QImage frame = harness.frames().last();
        // The compositor's own default window size (1920x1080, D-14) - not the legacy strip's
        // content-sized width - is what proves this frame came from `composedBottom()`, not the
        // superseded `renderFrame()`.
        QCOMPARE(frame.width(), 1920);

        // Tolerance 0, not `countColour()`'s default of 6: the legacy card's own sentence colour
        // (Tokens.foregroundDefault, 0xFAFAFA) is within a tolerance of 6 of pure white and would
        // pass this check vacuously if it accidentally matched the superseded card instead of the
        // compositor's own `kOsdValue` (0xFFFFFFFF exactly).
        const QImage rightHalf = frame.copy(frame.width() / 2, 0, frame.width() / 2, frame.height());
        QVERIFY2(countColour(rightHalf, qRgb(0xFF, 0xFF, 0xFF), 0) > 0,
                 "Time left's white value pixels must be on the right, drawn through the compositor");

        harness.hud().endSession();
    }

    // The pre-stream seed never shows Time left (D-16): `seedCreditMinutes()` never touches the
    // compositor - only a fresh read (`noteCreditMinutes()`) does.
    void seedNeverShows()
    {
        HudHarness harness;
        harness.hud().beginSession();
        harness.hud().seedCreditMinutes(9);
        harness.hud().tick();

        QVERIFY2(harness.hud().compositor().composedBottom().isNull(),
                 "the seed alone must not make the compositor visible");

        harness.hud().endSession();
    }

    // ---------------------------------------------------------------------------------------
    // Plan 14 Task 2 (D-14, D-13, ADR-0045 risk 3): sized to the window, republished every
    // second, and never wiping Moonlight's own message.
    // ---------------------------------------------------------------------------------------

    // D-14: the compositor learns the stream window's real size from SDL's window events, through
    // `HudOverlay`'s own event watch - never a direct call into the compositor from anywhere but
    // `HudOverlay` itself.
    void sizesFollowTheWindow()
    {
        if (SDL_InitSubSystem(SDL_INIT_EVENTS) != 0) {
            QSKIP("SDL's events subsystem is unavailable, so the window-size watch cannot be installed");
        }

        HudHarness harness;
        harness.hud().beginSession();
        harness.hud().noteCreditMinutes(9);
        harness.hud().tick();
        const int heightAt1080 = harness.frames().last().height();
        QVERIFY(heightAt1080 > 0);

        // The real production path is a window-size event, not a direct call into the compositor -
        // `SeatHubClient` never calls `OsdCompositor::setWindowSize()` itself.
        SDL_Event resize;
        SDL_zero(resize);
        resize.type = SDL_WINDOWEVENT;
        resize.window.event = SDL_WINDOWEVENT_SIZE_CHANGED;
        resize.window.data1 = 2560;
        resize.window.data2 = 1440;
        QVERIFY(SDL_PushEvent(&resize) >= 0);

        harness.hud().tick();
        const int heightAt1440 = harness.frames().last().height();

        QVERIFY2(heightAt1440 > heightAt1080,
                 "Time left's glyphs must be taller at 1440p than at 1080p (D-14's size table)");

        harness.hud().endSession();
        SDL_QuitSubSystem(SDL_INIT_EVENTS);
    }

    // The first size, before any resize. The heartbeat runs on SDL's timer thread and may not ask
    // a window anything (the stream thread can be destroying it), so the size has to come with the
    // window's "shown" event and be kept. The dummy video driver gives a shown window both focuses
    // and no size event; hiding it again takes the focus away, so nothing but the "shown" event
    // can have said its size.
    void theFirstSizeComesFromTheShownWindow()
    {
        SDL_SetHintWithPriority(SDL_HINT_VIDEODRIVER, "dummy", SDL_HINT_OVERRIDE);
        const bool video = SDL_InitSubSystem(SDL_INIT_VIDEO) == 0;
        // Declared before the harness, so the event watch is removed before video goes away.
        const auto restore = qScopeGuard([video]() {
            if (video) {
                SDL_QuitSubSystem(SDL_INIT_VIDEO);
            }
            SDL_ResetHint(SDL_HINT_VIDEODRIVER);
        });
        QVERIFY2(video, SDL_GetError());
        QCOMPARE(QByteArray(SDL_GetCurrentVideoDriver()), QByteArray("dummy"));

        HudHarness harness;
        harness.hud().beginSession();
        harness.hud().noteCreditMinutes(9);
        harness.hud().tick();
        const QImage before = harness.frames().last();
        QCOMPARE(before.width(), 1920); // nothing has said a size yet: the compositor's default

        SDL_Window* window = SDL_CreateWindow("", SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED,
                                              2560, 1440, SDL_WINDOW_SHOWN);
        QVERIFY2(window != nullptr, SDL_GetError());
        SDL_HideWindow(window);
        QVERIFY(SDL_GetKeyboardFocus() == nullptr && SDL_GetMouseFocus() == nullptr);

        harness.hud().tick();
        QCOMPARE(harness.frames().last().width(), 2560);
        QVERIFY(harness.frames().last().height() > before.height());

        // The size is kept, not asked for again: it outlives the window.
        SDL_DestroyWindow(window);
        harness.hud().tick();
        QCOMPARE(harness.frames().last().width(), 2560);

        harness.hud().endSession();
    }

    // Every tick republishes while Time left is shown, not only when a value changes - the
    // renderer keeps the last texture it was handed, and this is also what repairs a texture lost
    // to a swapchain recreation (ADR-0045 risk 3).
    void republishesEveryTickWhileVisible()
    {
        HudHarness harness;
        harness.hud().beginSession();
        harness.hud().noteCreditMinutes(9);
        harness.hud().tick();
        const int countAfterFirstTick = harness.frames().size();
        QVERIFY(countAfterFirstTick > 0);

        for (int i = 0; i < 3; ++i) {
            harness.advance(1000);
            harness.hud().tick();
        }

        QCOMPARE(harness.frames().size(), countAfterFirstTick + 3);

        harness.hud().endSession();
    }

    // Moonlight's own `CONN_STATUS_OKAY` disables the whole slot
    // (`session.cpp`/`overlaymanager.cpp`'s `setOverlayState(type, false)`); `HudOverlay` never
    // learns this happened, and does not need to - its own next tick republishes unconditionally,
    // and `publishOverlaySurface()` re-enables the slot before every publish
    // (`moonlight_engine_session.cpp`'s own `setOverlayState(..., true)` ahead of
    // `updateOverlaySurface()`), so Time left returns within the second regardless.
    void timeLeftReturnsAfterTheEngineDisablesTheSlot()
    {
        HudHarness harness;
        harness.hud().beginSession();
        harness.hud().noteCreditMinutes(9);
        harness.hud().tick();
        QVERIFY(harness.frames().size() > 0);

        // Simulate the engine's own disable path reaching the compositor's rasteriser directly -
        // the same call `OverlayManager::notifyOverlayUpdated()` makes when a rasteriser is
        // registered (Plan 10's own hook). This does not touch `HudOverlay`'s Time-left state at
        // all; it only proves the disable cannot reach `HudOverlay`'s own tick.
        SDL_Color engineColor = {0xCC, 0x00, 0x00, 0xFF};
        SDL_Surface* disabled = OsdCompositor::rasterize(Overlay::OverlayStatusUpdate, "",
                                                         /*enabled=*/false, engineColor,
                                                         &harness.hud().compositor());
        QVERIFY2(disabled == nullptr, "a disabled rasterise call must return nothing to publish");

        harness.advance(1000);
        harness.hud().tick();

        const QImage frame = harness.frames().last();
        QVERIFY2(!frame.isNull(), "Time left must return on the very next tick");
        const QImage rightHalf = frame.copy(frame.width() / 2, 0, frame.width() / 2, frame.height());
        QVERIFY2(countColour(rightHalf, qRgb(0xFF, 0xFF, 0xFF), 0) > 0,
                 "Time left's white value pixels must still be there after the simulated disable");

        harness.hud().endSession();
    }

    // The `publishOverlaySurface(nullptr)` pitfall (RESEARCH-FORK.md §6): hiding Time left must
    // not wipe a status line the engine wrote while it was up. With an engine line recorded, the
    // slot stays enabled and showing that line - never the clear-and-disable path; with none, the
    // existing clear-and-disable path runs exactly as it always did.
    void hidingTimeLeftKeepsTheEngineLine()
    {
        HudHarness harness;
        harness.hud().beginSession();

        // Nothing shown yet: no credit read at all, and Time left starts hidden every session.
        harness.hud().tick();
        QVERIFY2(harness.hud().compositor().composedBottom().isNull(), "nothing is shown yet");
        const int hidesBeforeEngineLine = harness.hides();

        // Simulate the engine writing "Poor connection to PC" - the compositor's own recorded
        // state (Plan 10), reached the same way the real hook reaches it.
        SDL_Color engineColor = {0xCC, 0x00, 0x00, 0xFF};
        SDL_Surface* published = OsdCompositor::rasterize(Overlay::OverlayStatusUpdate,
                                                          "Poor connection to PC", /*enabled=*/true,
                                                          engineColor, &harness.hud().compositor());
        QVERIFY2(published != nullptr, "the engine line alone must render something");
        SDL_FreeSurface(published);

        const int framesBefore = harness.frames().size();
        harness.hud().tick();

        QVERIFY2(harness.frames().size() > framesBefore,
                 "the engine line must reach a fresh publish on the very next tick");
        QVERIFY2(harness.hides() == hidesBeforeEngineLine,
                 "an engine line must keep the slot enabled, never the clear-and-disable path");
        QVERIFY2(!harness.frames().last().isNull(), "the engine line must still be published");

        // With no engine line and nothing else to show, the existing clear path runs.
        SDL_Surface* cleared = OsdCompositor::rasterize(Overlay::OverlayStatusUpdate, "",
                                                        /*enabled=*/false, engineColor,
                                                        &harness.hud().compositor());
        QVERIFY2(cleared == nullptr, "a disabled, textless rasterise call must return nothing");
        QVERIFY2(harness.hud().compositor().composedBottom().isNull(),
                 "with no engine line and no Time left, the compositor has nothing to draw");
        harness.hud().tick();
        QVERIFY2(harness.hides() > hidesBeforeEngineLine,
                 "with nothing left to show, the existing clear-and-disable path must run");

        harness.hud().endSession();
    }

    // ---------------------------------------------------------------------------------------
    // Plan 22 Task 2 (D-12): the old HUD removed - strip, auto-hide, cards, the End-session hint
    // and the reconnect line all gone; only Time left and the engine's own status line remain.
    // ---------------------------------------------------------------------------------------

    // No published frame ever carries anything beyond what `OsdCompositor::composedBottom()`
    // itself draws (Time left, an engine status line, or both), and the source defines none of
    // the removed pieces at all, by name - not merely unreachable.
    void noShortcutHintNoStripNoReconnectLine()
    {
        const QString cpp = readForkFile(QStringLiteral("app/seathub/hud_overlay.cpp"));
        const QString header = readForkFile(QStringLiteral("app/seathub/hud_overlay.h"));
        QVERIFY2(!cpp.isEmpty(), "hud_overlay.cpp could not be read - is FORK_ROOT right?");
        QVERIFY2(!header.isEmpty(), "hud_overlay.h could not be read - is FORK_ROOT right?");
        const QString source = cpp + header;

        for (const QString& literal : {
                 QStringLiteral("\"Credit left\""),
                 QStringLiteral("find a save point"),
                 QStringLiteral("Connection lost"),
                 QStringLiteral("\"End session\""),
                 QStringLiteral("Ctrl+Alt+Shift+Q"),
                 QStringLiteral("\"LIVE\""),
                 QStringLiteral("\"Elapsed\""),
             }) {
            QVERIFY2(!source.contains(literal),
                     qPrintable(QStringLiteral("hud_overlay still contains the removed literal %1")
                                    .arg(literal)));
        }
        for (const QString& symbol : {
                 QStringLiteral("enum class Card"), QStringLiteral("activeCard"),
                 QStringLiteral("warningsFired"), QStringLiteral("isCardShown"),
                 QStringLiteral("renderStripAt"), QStringLiteral("setReconnecting"),
                 QStringLiteral("noteActivity"), QStringLiteral("autoHideMs"),
                 QStringLiteral("stripHeight"), QStringLiteral("isVisible"),
                 QStringLiteral("kAutoHideMs"), QStringLiteral("m_reconnecting"),
                 QStringLiteral("displayWidth"),
             }) {
            QVERIFY2(!source.contains(symbol),
                     qPrintable(QStringLiteral("hud_overlay still defines %1").arg(symbol)));
        }

        // The runtime half: a whole simulated session (reads descending from 30 to 0, a top-up,
        // and a reconnect-shaped engine status write) - every actual publish is exactly what the
        // compositor itself drew, never anything more.
        HudHarness harness;
        harness.hud().beginSession();

        for (int minutes = 30; minutes >= 0; --minutes) {
            const int framesBefore = harness.frames().size();
            harness.hud().noteCreditMinutes(minutes);
            harness.hud().tick();
            const QImage expected = harness.hud().compositor().composedBottom();
            if (!expected.isNull()) {
                QVERIFY(harness.frames().size() > framesBefore);
                QCOMPARE(harness.frames().last(), expected);
            }
        }

        // A top-up (D-21): still nothing beyond the compositor's own output.
        harness.hud().noteCreditMinutes(20);
        harness.hud().tick();
        QVERIFY2(harness.hud().compositor().composedBottom().isNull(),
                 "a top-up above ten hides Time left");

        // A reconnect-shaped engine status write (D-13's own path, never `HudOverlay`'s removed
        // reconnect line).
        SDL_Color engineColor = {0xCC, 0x00, 0x00, 0xFF};
        SDL_Surface* engineFrame = OsdCompositor::rasterize(Overlay::OverlayStatusUpdate,
                                                            "Poor connection to PC", /*enabled=*/true,
                                                            engineColor, &harness.hud().compositor());
        QVERIFY(engineFrame != nullptr);
        SDL_FreeSurface(engineFrame);
        harness.hud().tick();
        QCOMPARE(harness.frames().last(), harness.hud().compositor().composedBottom());

        harness.hud().endSession();
    }

    // CUST-22 (ADR-0176): the shortcut binding itself is untouched by the hint's removal from the
    // HUD - `main.qml`'s own `Shortcut` still owns `Ctrl+Alt+Shift+Q` and now routes it to the one
    // end choice, never to a direct interrupt (D-03/ADR-0169). The greeting only documents it.
    void theEngineQuitBindingRoutesToTheEndChoice()
    {
        const QString mainQml = readForkFile(QStringLiteral("app/gui/main.qml"));
        QVERIFY2(!mainQml.isEmpty(), "app/gui/main.qml could not be read - is FORK_ROOT right?");
        QVERIFY2(mainQml.contains(QStringLiteral("\"Ctrl+Alt+Shift+Q\"")),
                 "main.qml no longer binds the in-stream quit sequence");
        QVERIFY2(mainQml.contains(QStringLiteral("seatHub.requestEndChoice(window)")),
                 "the quit shortcut no longer opens the end choice");
        QVERIFY2(!mainQml.contains(QStringLiteral("seatHub.interrupt()")),
                 "the quit shortcut must not end the session directly");
    }

    // CUST-25 / ADR-0172 (D-07): the greeting carries the customer's known balance, a genuine zero
    // as "0 min left", and nothing at all while the balance is unknown - never a fabricated zero,
    // and never a value derived from the clock or fetched here.
    void theGreetingShowsKnownMinutesAndNeverInventsAZero()
    {
        HudHarness harness;
        harness.hud().beginSession();
        OsdCompositor& compositor = harness.hud().compositor();
        qint64 now = 5000;
        compositor.setClock([&now]() { return now; });
        compositor.showStartHint(true);

        // Unknown - the state every session begins in: no minutes fragment at all.
        QCOMPARE(compositor.startHintLines().at(0), QStringLiteral("Welcome."));
        QVERIFY2(!compositor.startHintLines().join(QLatin1Char('\n')).contains(QStringLiteral("min")),
                 "an unknown balance must not read as a number of minutes");

        // A genuine zero is a known value and does show.
        compositor.setStartHintMinutes(0);
        QCOMPARE(compositor.startHintLines().at(0), QStringLiteral("Welcome. 0 min left."));

        // A known positive balance from the session's own server read.
        compositor.setStartHintMinutes(35);
        QCOMPARE(compositor.startHintLines().at(0), QStringLiteral("Welcome. 35 min left."));

        // Seeding the minutes is presentation only: the hint keeps the ten seconds it was given.
        QVERIFY(compositor.isStartHintActive());
        now += 9999;
        QVERIFY(compositor.isStartHintActive());
        now += 1;
        QVERIFY(!compositor.isStartHintActive());

        harness.hud().endSession();
    }

    // A reused HUD and a different sign-in must never carry the previous account's minutes into a
    // new session: the greeting starts unknown at every session begin and is cleared at its end.
    void aNewSessionClearsThePreviousGreetingMinutes()
    {
        HudHarness harness;
        harness.hud().beginSession();
        OsdCompositor& compositor = harness.hud().compositor();
        compositor.showStartHint(true);
        compositor.setStartHintMinutes(35);
        QCOMPARE(compositor.startHintLines().at(0), QStringLiteral("Welcome. 35 min left."));

        harness.hud().endSession();
        QCOMPARE(compositor.startHintLines().at(0), QStringLiteral("Welcome."));

        compositor.setStartHintMinutes(35);
        harness.hud().beginSession();
        QCOMPARE(compositor.startHintLines().at(0), QStringLiteral("Welcome."));

        harness.hud().endSession();
    }

    // The drawn block still carries the four shortcut lines and the minutes line, and the engine's
    // own status pixel stays in the same frame (nothing is hidden by the greeting).
    void theGreetingBlockDrawsTheMinutesAndStillLeavesTheEngineLineVisible()
    {
        QVERIFY(registerOsdFonts());
        OsdCompositor compositor;
        compositor.setWindowSize(1920, 1080);
        compositor.setStartHintMinutes(35);
        compositor.showStartHint(true);

        auto* surface = OsdCompositor::rasterize(Overlay::OverlayStatusUpdate,
            "Poor connection to PC", true, SDL_Color{0xCC, 0, 0, 0xFF}, &compositor);
        QVERIFY(surface != nullptr);
        SDL_FreeSurface(surface);

        const QImage composed = compositor.composedBottom();
        QVERIFY(!composed.isNull());
        // Five lines of 15 px text and their line spacing are taller than one line + the inset.
        QVERIFY2(composed.height() > 5 * 15, "the greeting's five lines must be laid out in full");
        QVERIFY2(countColour(composed, kOsdValue, 0) > 0, "the greeting text is drawn");
        QVERIFY2(countColour(composed, qRgb(0xCC, 0x00, 0x00), 6) > 0,
                 "Moonlight's own status line stays in the same frame");
    }
};

QTEST_MAIN(TestHudBitmap)

#include "tst_hud_bitmap.moc"
