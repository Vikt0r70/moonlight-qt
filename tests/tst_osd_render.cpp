// Task 1 (06.6-06, RESEARCH-FORK.md §2/§3/§4): the in-stream text overlay's pure renderer.
// `docs/spec/ui.md` §7 says the OSD is "SeatHub's own rasteriser" behind a hook into the engine's
// overlay slot - nothing here needs a host, Sunshine, a stream, or even a window. Every function
// under test is a pure `(sizes, colours, strings) -> QImage` transform.
//
// Build (nothing is on PATH machine-wide - Qt and MSVC are both absolute):
//   call "<VS BuildTools>\VC\Auxiliary\Build\vcvars64.bat"
//   set PATH=C:\Qt\6.11.2\msvc2022_64\bin;%PATH%
//   cd tests && qmake tst_osd_render.pro && jom && tst_osd_render.exe -o out.txt,txt
//
// Or, from anywhere: tests\run-all-suites.cmd tst_osd_render

#define SDL_MAIN_HANDLED
#include <QtTest>

#include <QDir>
#include <QFile>
#include <QFontDatabase>
#include <QFontInfo>
#include <QFontMetricsF>
#include <QImage>
#include <QList>
#include <QPainter>
#include <QPoint>
#include <QRandomGenerator>
#include <QRect>
#include <QRgb>
#include <QStringList>

#include <cmath>
#include <algorithm>

#include "seathub/osd_renderer.h"
#include "seathub/osd_compositor.h"

namespace {

// Every helper below tolerates anti-aliasing: a glyph's edge pixels are a blend, never the exact
// fill colour, so "is this colour present" is a nearness test, not an equality test.

bool regionIsFullyTransparent(const QImage& image, const QRect& region)
{
    for (int y = region.top(); y <= region.bottom(); ++y) {
        for (int x = region.left(); x <= region.right(); ++x) {
            if (qAlpha(image.pixel(x, y)) != 0) {
                return false;
            }
        }
    }
    return true;
}

bool regionHasPixelNear(const QImage& image, const QRect& region, QRgb target, int tolerance = 24)
{
    for (int y = region.top(); y <= region.bottom(); ++y) {
        for (int x = region.left(); x <= region.right(); ++x) {
            const QRgb pixel = image.pixel(x, y);
            if (qAlpha(pixel) == 0) {
                continue;
            }
            if (qAbs(qRed(pixel) - qRed(target)) <= tolerance
                && qAbs(qGreen(pixel) - qGreen(target)) <= tolerance
                && qAbs(qBlue(pixel) - qBlue(target)) <= tolerance) {
                return true;
            }
        }
    }
    return false;
}

// "Near-black": `kOsdOutline` is black at 0.85 alpha, blended over whatever sits behind it, so a
// low-brightness opaque-ish pixel is what the outline actually looks like on screen - not an
// exact colour match.
bool regionHasNearBlackPixel(const QImage& image, const QRect& region, int maxChannel = 60)
{
    for (int y = region.top(); y <= region.bottom(); ++y) {
        for (int x = region.left(); x <= region.right(); ++x) {
            const QRgb pixel = image.pixel(x, y);
            if (qAlpha(pixel) == 0) {
                continue;
            }
            if (qRed(pixel) <= maxChannel && qGreen(pixel) <= maxChannel
                && qBlue(pixel) <= maxChannel) {
                return true;
            }
        }
    }
    return false;
}

// The bounding box of every non-transparent pixel in `region`; a null rect when the region holds no
// ink. Used by the greeting-fit cases to measure where the drawn glyph run actually starts and ends.
QRect opaqueBounds(const QImage& image, const QRect& region)
{
    QRect bounds;
    for (int y = region.top(); y <= region.bottom(); ++y) {
        for (int x = region.left(); x <= region.right(); ++x) {
            if (qAlpha(image.pixel(x, y)) == 0) {
                continue;
            }
            const QRect pixel(x, y, 1, 1);
            bounds = bounds.isNull() ? pixel : bounds.united(pixel);
        }
    }
    return bounds;
}

// D-17's picture sheet: a plain white frame, a plain black frame, and a "busy" mid-grey noise
// frame from a FIXED seed (so a re-run overwrites the same pixels, not a different-looking one).
QImage makeBackground(int width, int height, const QString& kind)
{
    QImage image(width, height, QImage::Format_ARGB32);
    if (kind == QLatin1String("white")) {
        image.fill(Qt::white);
    }
    else if (kind == QLatin1String("black")) {
        image.fill(Qt::black);
    }
    else {
        QRandomGenerator rng(0xD17); // fixed seed - reproducible, not "true" randomness
        for (int y = 0; y < height; ++y) {
            for (int x = 0; x < width; ++x) {
                const int grey = 96 + rng.bounded(64); // mid-grey band, busy enough to be a real test
                image.setPixel(x, y, qRgb(grey, grey, grey));
            }
        }
    }
    return image;
}

// Composites `overlay` onto `background` at `origin`, then saves a 1:1 (never scaled) crop of the
// overlay's own bounding box plus 64px of background on every side that has room - the picture
// sheet's whole point is a close-up glance at the overlay, not a full frame nobody can read at
// thumbnail size.
void writeCrop(const QString& dir, int height, const QString& background, const QString& kind,
              const QImage& backgroundImage, const QImage& overlay, const QPoint& origin)
{
    QImage composed = backgroundImage.copy();
    QPainter painter(&composed);
    painter.drawImage(origin, overlay);
    painter.end();

    const QRect overlayRect(origin, overlay.size());
    const QRect cropRect = overlayRect.adjusted(-64, -64, 64, 64)
        .intersected(QRect(0, 0, composed.width(), composed.height()));

    const QString path = QStringLiteral("%1/%2p-%3-%4.png")
        .arg(dir, QString::number(height), background, kind);
    QVERIFY(composed.copy(cropRect).save(path, "PNG"));
}

} // namespace

class TestOsdRender : public QObject
{
    Q_OBJECT

private slots:
    void nothingIsDrawnWithNoRowsTickedEvenThoughSlotIsOn()
    {
        OsdCompositor compositor;
        compositor.setEnabledStatsLabels({});
        int samples = 0;
        compositor.setStatsTap([&](const VideoStats& stats) {
            ++samples;
            QCOMPARE(stats.renderedFps.value, 59.96);
        });
        auto* surface = OsdCompositor::rasterize(Overlay::OverlayDebug,
            "Rendering frame rate: 59.96 FPS\n", true, SDL_Color{255,255,255,255}, &compositor);
        QVERIFY(surface == nullptr);
        QCOMPARE(samples, 1);
        // WR-02: hiding the visible rows (or disabling the slot) must not silence the producer tap;
        // the launcher's return evidence cannot depend on whether the player shows the stat rows.
        OsdCompositor::rasterize(Overlay::OverlayDebug, "Rendering frame rate: 59.96 FPS\n",
                                false, SDL_Color{255,255,255,255}, &compositor);
        QCOMPARE(samples, 2);
    }
    // Deliberately does not assert `registerOsdFonts()` here: a failed fixture aborts every test
    // function that follows it (QtTest runs only `cleanupTestCase()` after a failed
    // `initTestCase()`), which would hide the individually-named RED failures below behind one
    // generic fixture failure. Each test that needs the font asserts registration for itself.
    void initTestCase()
    {
        QVERIFY(QFile::exists(QStringLiteral(":/seathub/fonts/OpenSans-SemiBold.ttf")));
        QVERIFY(QFile::exists(QStringLiteral(":/seathub/fonts/OFL.txt")));
    }

    // RESEARCH-FORK.md Pitfall 7: a hard-coded "Open Sans" family name silently falls back to
    // Segoe UI on Windows. `osdFont()` must use the family Qt itself reports for the bundled file
    // - checked here by registering the same file a second time (harmless - Qt allows more than
    // one application-font id for the same bytes) purely to read that family name back.
    void openSansResolves()
    {
        QVERIFY(registerOsdFonts());

        const int id = QFontDatabase::addApplicationFont(
            QStringLiteral(":/seathub/fonts/OpenSans-SemiBold.ttf"));
        QVERIFY(id >= 0);
        const QStringList families = QFontDatabase::applicationFontFamilies(id);
        QVERIFY(!families.isEmpty());

        const QFontInfo info(osdFont(15));
        QCOMPARE(info.family(), families.first());
    }

    // D-08/D-17, `ui.md` §7: no background box, ever - only the shadow, the outline and the fill.
    void timeLeftIsOutlinedWithNoBox()
    {
        const OsdTimeLeft timeLeft{true, 9, false};
        const QImage image = renderOsdBottom(1920, 1080, QString(), 0, timeLeft);
        QVERIFY(!image.isNull());
        QCOMPARE(image.format(), QImage::Format_ARGB32);

        // The image itself IS the bottom strip (research §6: `height = block height + inset`,
        // no extra headroom) - Time left's own bottom-right placement within it is `inset` from
        // the image's own right and bottom edges, so "bottom-right" is checked as the right half
        // of this already-short crop, not a further vertical quadrant of it.
        const QRect rightHalf(image.width() / 2, 0, image.width() - (image.width() / 2),
                              image.height());
        QVERIFY(regionHasPixelNear(image, rightHalf, qRgb(0xFF, 0xFF, 0xFF)));
        QVERIFY(regionHasNearBlackPixel(image, rightHalf));

        const QRect topLeftQuarter(0, 0, image.width() / 4, qMax(1, image.height() / 4));
        QVERIFY(regionIsFullyTransparent(image, topLeftQuarter));

        const QRect leftHalf(0, 0, image.width() / 2, image.height());
        QVERIFY(regionIsFullyTransparent(image, leftHalf));
    }

    // D-20: red from 5 minutes to the end, and never mixed with the white reminder colour.
    void timeLeftIsRedWhenCritical()
    {
        const OsdTimeLeft timeLeft{true, 9, true};
        const QImage image = renderOsdBottom(1920, 1080, QString(), 0, timeLeft);
        QVERIFY(!image.isNull());

        const QRect fullImage(0, 0, image.width(), image.height());
        QVERIFY(regionHasPixelNear(image, fullImage, qRgb(0xEF, 0x44, 0x44)));
        QVERIFY(!regionHasPixelNear(image, fullImage, qRgb(0xFF, 0xFF, 0xFF), /*tolerance=*/10));
    }

    // Nothing to show, nothing drawn (D-11: Time left never shows before a session starts; a
    // hidden Time left with no engine message to compose with is simply nothing at all).
    void nothingIsDrawnWhenTimeLeftIsHiddenAndNoEngineText()
    {
        const OsdTimeLeft timeLeft{false, 9, false};
        const QImage image = renderOsdBottom(1920, 1080, QString(), 0, timeLeft);
        QVERIFY(image.isNull());
    }

    // D-14: `13, 15, 20 and 30 px at 720, 1080, 1440 and 2160`; the outline and status-line floors
    // (`06.6-RESEARCH-FORK.md` §2).
    void sizesScaleWithWindowHeight()
    {
        QCOMPARE(osdSizesFor(720).valuePx, 13);
        QCOMPARE(osdSizesFor(1080).valuePx, 15);
        QCOMPARE(osdSizesFor(1440).valuePx, 20);
        QCOMPARE(osdSizesFor(2160).valuePx, 30);

        QCOMPARE(osdSizesFor(1080).outlinePx, 1.5);
        QVERIFY(osdSizesFor(1).outlinePx >= 1.0);
        QVERIFY(osdSizesFor(2160).outlinePx > 1.5);

        QCOMPARE(osdSizesFor(1080).statusPx, 36);
        QVERIFY(osdSizesFor(1).statusPx >= 13);
    }

    void unitIsSmallerThanValue()
    {
        for (const int height : {720, 1080, 1440, 2160}) {
            const OsdSizes sizes = osdSizesFor(height);
            QVERIFY(sizes.unitPx < sizes.valuePx);
        }
    }

    // `ui.md` §7: stats labels in `--osd-label`, the resolution row's label in
    // `--osd-label-media`, values and units in `--osd-value`.
    void statsLabelsAreOrangeValuesWhite()
    {
        const QList<OsdStatsRow> rows{
            OsdStatsRow{QStringLiteral("FPS"), false,
                       {OsdValuePart{QString(), QStringLiteral("59.9"), QStringLiteral("fps")}}},
            OsdStatsRow{QStringLiteral("RES"), true,
                       {OsdValuePart{QString(), QStringLiteral("1920x1080"), QString()}}},
        };
        const QImage image = renderOsdStats(rows, 1080);
        QVERIFY(!image.isNull());

        const OsdSizes sizes = osdSizesFor(1080);
        // A-73: the label column is derived (`osdLabelColumn`), not `sizes.labelColumn` - that
        // field is gone (`06.6-DECISION-OSD-LABEL-COLUMN.md`). This follows the rule change; the
        // test is not bent to pass.
        const int labelColumn = osdLabelColumn(rows, 1080);
        const QRect row1(0, 0, sizes.statsMargin + labelColumn, sizes.statsMargin + sizes.rowHeight);
        const QRect row1Value(sizes.statsMargin + labelColumn, 0,
                              image.width() - (sizes.statsMargin + labelColumn),
                              sizes.statsMargin + sizes.rowHeight);
        const QRect row2(0, sizes.statsMargin + sizes.rowHeight, sizes.statsMargin + labelColumn,
                         sizes.rowHeight + sizes.statsMargin);

        QVERIFY(regionHasPixelNear(image, row1, qRgb(0xFF, 0x9A, 0x2E)));
        QVERIFY(regionHasPixelNear(image, row1Value, qRgb(0xFF, 0xFF, 0xFF)));
        QVERIFY(regionHasPixelNear(image, row2, qRgb(0x2D, 0xD4, 0xBF)));
    }

    // A grouped row (LATENCY's `NET`/`TOTAL`) draws every part, so it is wider than a row with
    // just one.
    void latencyRowCarriesTwoParts()
    {
        const OsdStatsRow singlePart{
            QStringLiteral("LATENCY"), false,
            {OsdValuePart{QString(), QStringLiteral("31"), QStringLiteral("ms")}}};
        const OsdStatsRow twoParts{
            QStringLiteral("LATENCY"), false,
            {OsdValuePart{QStringLiteral("NET"), QStringLiteral("12"), QStringLiteral("ms")},
             OsdValuePart{QStringLiteral("TOTAL"), QStringLiteral("31"), QStringLiteral("ms")}}};

        const QImage singleImage = renderOsdStats({singlePart}, 1080);
        const QImage twoImage = renderOsdStats({twoParts}, 1080);
        QVERIFY(!singleImage.isNull());
        QVERIFY(!twoImage.isNull());
        QVERIFY(twoImage.width() > singleImage.width());
    }

    // A-73 (`docs/spec/ui.md` §7, `06.6-DECISION-OSD-LABEL-COLUMN.md`): the label column has no
    // base of its own - it is as wide as the widest label actually drawn, so LATENCY (the widest
    // of the default block) never reaches into the value column at any window height, unlike the
    // old fixed 56px-at-1080 base the 06.6-06 picture sheet caught overflowing.
    void labelNeverReachesItsValue()
    {
        QVERIFY(registerOsdFonts());

        const QList<OsdStatsRow> rows{
            OsdStatsRow{QStringLiteral("RES"), true,
                       {OsdValuePart{QString(), QStringLiteral("1920x1080"), QString()}}},
            OsdStatsRow{QStringLiteral("FPS"), false,
                       {OsdValuePart{QString(), QStringLiteral("59.9"), QStringLiteral("fps")}}},
            OsdStatsRow{QStringLiteral("LATENCY"), false,
                       {OsdValuePart{QStringLiteral("NET"), QStringLiteral("12"), QStringLiteral("ms")},
                        OsdValuePart{QStringLiteral("TOTAL"), QStringLiteral("31"), QStringLiteral("ms")}}},
        };

        for (const int height : {720, 1080, 1440, 2160}) {
            const QImage image = renderOsdStats(rows, height);
            QVERIFY(!image.isNull());

            const OsdSizes sizes = osdSizesFor(height);
            const QFontMetricsF labelMetrics(osdFont(sizes.labelPx));
            const int latencyAdvance = static_cast<int>(
                std::ceil(labelMetrics.horizontalAdvance(QStringLiteral("LATENCY"))));
            const int labelColumn = osdLabelColumn(rows, height);

            // Arithmetic: the derived column is always at least as wide as the widest label plus
            // the gap - no new pixel value, just the measured text.
            QVERIFY(labelColumn >= latencyAdvance + sizes.gap);

            // Pixel: at least one fully transparent 1px-wide column lies strictly between the
            // widest label's own right edge and where the value column starts, i.e. no label
            // glyph reaches into the value column.
            const int labelRightEdge = sizes.statsMargin + latencyAdvance;
            const int valueX = sizes.statsMargin + labelColumn;
            bool foundGap = false;
            for (int x = labelRightEdge; x < valueX; ++x) {
                const QRect column(x, 0, 1, image.height());
                if (regionIsFullyTransparent(image, column)) {
                    foundGap = true;
                    break;
                }
            }
            QVERIFY(foundGap);
        }
    }

    // A-73 (same decision, the row-height half): the row height is tied to the drawn label size
    // (`round(labelPx * 18 / 15)`), not scaled independently, so a 13px text floor at 720p never
    // sits inside a shorter row than the text itself - the 06.6-06 picture sheet's other observed
    // overlap (rows touching, not just LATENCY/NET).
    void rowsNeverOverlapAt720()
    {
        QVERIFY(registerOsdFonts());

        const QList<OsdStatsRow> rows{
            OsdStatsRow{QStringLiteral("RES"), true,
                       {OsdValuePart{QString(), QStringLiteral("1920x1080"), QString()}}},
            OsdStatsRow{QStringLiteral("FPS"), false,
                       {OsdValuePart{QString(), QStringLiteral("59.9"), QStringLiteral("fps")}}},
            OsdStatsRow{QStringLiteral("LATENCY"), false,
                       {OsdValuePart{QStringLiteral("NET"), QStringLiteral("12"), QStringLiteral("ms")},
                        OsdValuePart{QStringLiteral("TOTAL"), QStringLiteral("31"), QStringLiteral("ms")}}},
        };

        const QImage image = renderOsdStats(rows, 720);
        QVERIFY(!image.isNull());

        // A scanline is "occupied" if any pixel on it is not fully transparent. Each row's own
        // glyphs should form one contiguous run of occupied scanlines; if two consecutive rows'
        // pixels touch (share a scanline), they collapse into a single run and the run count
        // drops below the row count - exactly the visual overlap this test exists to catch.
        QList<bool> occupied;
        occupied.reserve(image.height());
        for (int y = 0; y < image.height(); ++y) {
            bool anyOpaque = false;
            for (int x = 0; x < image.width(); ++x) {
                if (qAlpha(image.pixel(x, y)) != 0) {
                    anyOpaque = true;
                    break;
                }
            }
            occupied.append(anyOpaque);
        }

        int runs = 0;
        bool wasOccupied = false;
        for (const bool isOccupied : occupied) {
            if (isOccupied && !wasOccupied) {
                ++runs;
            }
            wasOccupied = isOccupied;
        }

        QCOMPARE(runs, rows.size());
    }

    // OD-04: with every toggle off, the caller passes an empty row list and nothing is drawn, even
    // if the stats hotkey shows the slot.
    void nothingDrawnWithEveryRowOff()
    {
        const QImage image = renderOsdStats({}, 1080);
        QVERIFY(image.isNull());
    }

    // D-13: Moonlight's own status lines keep the engine's wording and colour, with no outline.
    void engineLineInSlotColour()
    {
        const OsdTimeLeft none{false, 0, false};
        const QImage image = renderOsdBottom(1920, 1080, QStringLiteral("Poor connection to PC"),
                                             0xFFCC0000, none);
        QVERIFY(!image.isNull());

        const QRect leftHalf(0, 0, image.width() / 2, image.height());
        QVERIFY(regionHasPixelNear(image, leftHalf, qRgb(0xCC, 0x00, 0x00)));
        QVERIFY(!regionHasNearBlackPixel(image, leftHalf));
    }

    // D-13/§6: when both are present they compose into one bitmap - the engine's line stays
    // bottom-left, Time left stays bottom-right.
    void engineLineAndTimeLeftCompose()
    {
        const OsdTimeLeft timeLeft{true, 4, true};
        const QImage image = renderOsdBottom(1920, 1080, QStringLiteral("Poor connection to PC"),
                                             0xFFCC0000, timeLeft);
        QVERIFY(!image.isNull());

        const QRect leftHalf(0, 0, image.width() / 2, image.height());
        const QRect rightHalf(image.width() / 2, 0, image.width() - (image.width() / 2), image.height());
        QVERIFY(regionHasPixelNear(image, leftHalf, qRgb(0xCC, 0x00, 0x00)));
        QVERIFY(regionHasPixelNear(image, rightHalf, qRgb(0xEF, 0x44, 0x44)));
    }

    void test_osd_renders_start_hint()
    {
        QVERIFY(registerOsdFonts());
        OsdCompositor compositor;
        compositor.setWindowSize(1920, 1080);
        compositor.showStartHint(true);
        QVERIFY(compositor.isStartHintActive());

        const QImage image = compositor.composedBottom();
        QVERIFY(!image.isNull());

        // The hint text renders in the Time left slot (bottom-right)
        const QRect rightHalf(image.width() / 2, 0, image.width() - (image.width() / 2), image.height());
        QVERIFY(regionHasPixelNear(image, rightHalf, qRgb(0xFF, 0xFF, 0xFF)));
        QVERIFY(regionHasNearBlackPixel(image, rightHalf));

        // It appears beside Moonlight's status text without hiding it
        auto* surface = OsdCompositor::rasterize(Overlay::OverlayStatusUpdate,
            "Poor connection to PC", true, SDL_Color{0xCC, 0, 0, 0xFF}, &compositor);
        QVERIFY(surface != nullptr);
        SDL_FreeSurface(surface);

        const QImage composed = compositor.composedBottom();
        QVERIFY(!composed.isNull());
        const QRect leftHalf(0, 0, composed.width() / 2, composed.height());
        QVERIFY(regionHasPixelNear(composed, leftHalf, qRgb(0xCC, 0x00, 0x00)));
        QVERIFY(regionHasPixelNear(composed, rightHalf, qRgb(0xFF, 0xFF, 0xFF)));

        // Disarming the hint with no timeLeft and no engine text yields a null image
        compositor.showStartHint(false);
        QVERIFY(!compositor.isStartHintActive());
        OsdCompositor::rasterize(Overlay::OverlayStatusUpdate, "", false, SDL_Color{0, 0, 0, 0}, &compositor);
        QVERIFY(compositor.composedBottom().isNull());
    }

    void start_hint_expires_ten_seconds_after_it_was_shown_on_the_injected_clock()
    {
        OsdCompositor compositor;
        qint64 now = 5000;
        compositor.setClock([&now]() { return now; });
        compositor.showStartHint(true);
        QVERIFY(compositor.isStartHintActive());
        now += 9999;
        QVERIFY(compositor.isStartHintActive());
        now += 1;
        QVERIFY(!compositor.isStartHintActive());

        // Shown again, it gets a fresh ten seconds.
        compositor.showStartHint(true);
        QVERIFY(compositor.isStartHintActive());
    }

    // CUST-25 / ADR-0172: the greeting names the four shortcuts the engine already binds, passive
    // in the Time left slot. Q opens the end dialog rather than ending at once (D-03, ADR-0169).
    // The balance is not seeded here, so the first line carries no minutes at all - never a
    // fabricated zero.
    void startHintNamesTheFourShortcuts()
    {
        OsdCompositor compositor;
        compositor.showStartHint(true);

        const QStringList lines = compositor.startHintLines();
        QCOMPARE(lines.size(), 5);
        QCOMPARE(lines.at(0), QStringLiteral("Welcome."));
        QCOMPARE(lines.at(1), QStringLiteral("Ctrl+Alt+Shift+Q opens the end dialog."));
        QCOMPARE(lines.at(2), QStringLiteral("Ctrl+Alt+Shift+S shows stats."));
        QCOMPARE(lines.at(3), QStringLiteral("Ctrl+Alt+Shift+X toggles full screen."));
        QCOMPARE(lines.at(4), QStringLiteral("Ctrl+Alt+Shift+V pastes into the rig."));
        QVERIFY2(!lines.join(QLatin1Char('\n')).contains(QStringLiteral("ends the session")),
                 "the greeting must not tell the customer that Q ends the session");
    }

    // A resize only changes the geometry the hint is laid out in; it must never restart the
    // ten seconds the hint was given when the stream began.
    void aResizeDoesNotRestartTheStartHint()
    {
        OsdCompositor compositor;
        qint64 now = 5000;
        compositor.setClock([&now]() { return now; });
        compositor.setWindowSize(1920, 1080);
        compositor.showStartHint(true);
        QVERIFY(compositor.isStartHintActive());

        now += 9000;
        compositor.setWindowSize(2560, 1440);
        QVERIFY(compositor.isStartHintActive());

        now += 1001;
        QVERIFY(!compositor.isStartHintActive());
    }

    // 04-18 T2 (Sol W5, CR-07): at a width where the 15px block no longer fits between the two
    // Time left insets, the whole greeting drops to the largest size that does fit and every line
    // is right-aligned by its own advance. The composed and status-only bitmaps are bottom-aligned
    // so the engine's own line is proved untouched.
    void a_narrow_window_shrinks_the_greeting_before_it_clips()
    {
        QVERIFY(registerOsdFonts());
        OsdCompositor compositor;
        compositor.showStartHint(true);
        QVERIFY(compositor.isStartHintActive());

        const OsdSizes sizes = osdSizesFor(1080);
        const QStringList lines = compositor.startHintLines();
        QCOMPARE(lines.size(), 5);
        const QFontMetricsF wideMetrics(osdFont(sizes.valuePx));
        const QFontMetricsF floorMetrics(osdFont(13));
        qreal wideAdvance = 0.0;
        qreal floorAdvance = 0.0;
        for (const QString& line : lines) {
            wideAdvance = std::max(wideAdvance, wideMetrics.horizontalAdvance(line));
            floorAdvance = std::max(floorAdvance, floorMetrics.horizontalAdvance(line));
        }
        QVERIFY2(wideAdvance > floorAdvance + 8.0,
                 "the 15px and 13px blocks must differ enough for the fit to be observable");

        const qreal outline = std::ceil(sizes.outlinePx);
        const int inset = sizes.timeLeftInset;
        // Below the 15px fit by a wide margin, above the 13px fit by one pixel: only the 13px
        // block fits, and the 15px layout would start its widest line left of the inset.
        const int width = static_cast<int>(
            std::ceil((2.0 * inset) + (2.0 * outline) + floorAdvance + 1.0));
        QVERIFY(width > 0);
        QVERIFY(static_cast<qreal>(width - (2 * inset)) < wideAdvance);
        compositor.setWindowSize(width, 1080);

        const QString status = QStringLiteral("Poor connection to PC\nCheck your network");
        auto* surface = OsdCompositor::rasterize(Overlay::OverlayStatusUpdate,
                                                 status.toUtf8().constData(), true,
                                                 SDL_Color{0xCC, 0, 0, 0xFF}, &compositor);
        QVERIFY(surface != nullptr);
        SDL_FreeSurface(surface);

        const QImage composed = compositor.composedBottom();
        QVERIFY(!composed.isNull());
        const QImage statusOnly = renderOsdBottom(width, 1080, status, 0xFFCC0000,
                                                  OsdTimeLeft{false, 0, false});
        QVERIFY(!statusOnly.isNull());
        QVERIFY(composed.height() >= statusOnly.height());

        // Bottom-aligned: the engine's own bottom-left line is pixel-for-pixel the status-only one.
        const QRect bottomBand(0, composed.height() - statusOnly.height(), composed.width(),
                               statusOnly.height());
        QCOMPARE(composed.copy(bottomBand).convertToFormat(QImage::Format_ARGB32),
                 statusOnly.convertToFormat(QImage::Format_ARGB32));
        QVERIFY(regionHasPixelNear(composed, QRect(0, bottomBand.top(), composed.width() / 2,
                                                   bottomBand.height()),
                                   qRgb(0xCC, 0, 0)));

        const QRect hintRegion(0, 0, composed.width(), composed.height() - statusOnly.height());
        QVERIFY(!hintRegion.isEmpty());
        const QRect bounds = opaqueBounds(composed, hintRegion);
        QVERIFY(!bounds.isNull());
        // Every glyph lies between the two insets (the outline may smear a pixel past either).
        QVERIFY2(bounds.left() >= inset - static_cast<int>(outline) - 1,
                 qPrintable(QStringLiteral("hint starts at %1, left inset is %2")
                                .arg(bounds.left()).arg(inset)));
        QVERIFY(bounds.right() <= width - inset + static_cast<int>(outline) + 2);
        QVERIFY2(bounds.right() >= width - inset - 10,
                 "the trailing glyph of the longest line must reach the right inset");
        // The widest line starts where the 13px advance puts it; a clipped 15px run would start
        // a full (wideAdvance - floorAdvance) pixels further left.
        const int expectedOrigin = width - inset - static_cast<int>(std::ceil(floorAdvance));
        QVERIFY2(qAbs(bounds.left() - (expectedOrigin - static_cast<int>(outline))) <= 3,
                 qPrintable(QStringLiteral("hint starts at %1, expected %2 for a complete 13px line")
                                .arg(bounds.left()).arg(expectedOrigin - static_cast<int>(outline))));

        // Each of the five lines shares the same right edge: right-aligned by its own advance.
        QList<QPair<int, int>> bands;
        bool inBand = false;
        int bandTop = 0;
        for (int y = 0; y < hintRegion.height(); ++y) {
            bool hasInk = false;
            for (int x = 0; x < composed.width() && !hasInk; ++x) {
                hasInk = qAlpha(composed.pixel(x, y)) != 0;
            }
            if (hasInk && !inBand) {
                inBand = true;
                bandTop = y;
            }
            else if (!hasInk && inBand) {
                inBand = false;
                bands.append(qMakePair(bandTop, y - 1));
            }
        }
        if (inBand) {
            bands.append(qMakePair(bandTop, hintRegion.height() - 1));
        }
        QVERIFY2(bands.size() == 5,
                 qPrintable(QStringLiteral("expected five hint lines, found %1").arg(bands.size())));
        int leftmostRightEdge = composed.width();
        int rightmostRightEdge = 0;
        for (const QPair<int, int>& band : bands) {
            const QRect lineBounds =
                opaqueBounds(composed, QRect(0, band.first, composed.width(),
                                             band.second - band.first + 1));
            QVERIFY(!lineBounds.isNull());
            leftmostRightEdge = std::min(leftmostRightEdge, lineBounds.right());
            rightmostRightEdge = std::max(rightmostRightEdge, lineBounds.right());
        }
        QVERIFY2(rightmostRightEdge - leftmostRightEdge <= 8,
                 qPrintable(QStringLiteral("line right edges differ by %1 px")
                                .arg(rightmostRightEdge - leftmostRightEdge)));
    }

    // 04-18 T2 (Sol W5): below the 13px fit, the floor still starts each line at the left inset so
    // the leading chord stays readable - only the tail clips - and the greeting is lifted above
    // the engine's status band without moving that band's pixels.
    void at_the_floor_the_chord_stays_visible_and_the_status_is_untouched()
    {
        QVERIFY(registerOsdFonts());
        OsdCompositor compositor;
        compositor.showStartHint(true);
        QVERIFY(compositor.isStartHintActive());

        const OsdSizes sizes = osdSizesFor(1080);
        const QStringList lines = compositor.startHintLines();
        QCOMPARE(lines.size(), 5);
        const QFontMetricsF floorMetrics(osdFont(13));
        qreal floorAdvance = 0.0;
        for (const QString& line : lines) {
            floorAdvance = std::max(floorAdvance, floorMetrics.horizontalAdvance(line));
        }
        const qreal chordAdvance = floorMetrics.horizontalAdvance(QStringLiteral("Ctrl+Alt+Shift+Q"));
        const int inset = sizes.timeLeftInset;
        const int width = inset + static_cast<int>(std::ceil(chordAdvance)) + 12;
        // Below the 13px fit (the tail must clip) yet wide enough to show a shortcut's chord.
        QVERIFY2(static_cast<qreal>(width - (2 * inset)) < floorAdvance - 4.0,
                 "the width must be below the 13px fit");
        QVERIFY2(width > inset + chordAdvance + 4.0,
                 "the width must still leave room for a shortcut's chord");

        compositor.setWindowSize(width, 1080);
        const QString status = QStringLiteral("Poor connection to PC");
        auto* surface = OsdCompositor::rasterize(Overlay::OverlayStatusUpdate,
                                                 status.toUtf8().constData(), true,
                                                 SDL_Color{0xCC, 0, 0, 0xFF}, &compositor);
        QVERIFY(surface != nullptr);
        SDL_FreeSurface(surface);

        const QImage composed = compositor.composedBottom();
        QVERIFY(!composed.isNull());
        const QImage statusOnly = renderOsdBottom(width, 1080, status, 0xFFCC0000,
                                                  OsdTimeLeft{false, 0, false});
        QVERIFY(!statusOnly.isNull());
        QVERIFY(composed.height() >= statusOnly.height());

        const QRect bottomBand(0, composed.height() - statusOnly.height(), composed.width(),
                               statusOnly.height());
        QCOMPARE(composed.copy(bottomBand).convertToFormat(QImage::Format_ARGB32),
                 statusOnly.convertToFormat(QImage::Format_ARGB32));
        QVERIFY(regionHasPixelNear(composed, QRect(0, bottomBand.top(), composed.width() / 2,
                                                   bottomBand.height()),
                                   qRgb(0xCC, 0, 0)));

        const QRect hintRegion(0, 0, composed.width(), composed.height() - statusOnly.height());
        QVERIFY(!hintRegion.isEmpty());
        const QRect bounds = opaqueBounds(composed, hintRegion);
        QVERIFY(!bounds.isNull());
        QVERIFY2(qAbs(bounds.left() - inset) <= 3,
                 qPrintable(QStringLiteral("the floor starts at %1, left inset is %2")
                                .arg(bounds.left()).arg(inset)));
        QVERIFY2(bounds.right() >= width - 3,
                 qPrintable(QStringLiteral("the clipped tail ends at %1, window is %2 wide")
                                .arg(bounds.right()).arg(width)));
    }

    // `ui.md` §4: digits never jitter - every one of them has the same horizontal advance.
    void digitsAreTabular()
    {
        const QFontMetricsF metrics(osdFont(15));
        const qreal zeroAdvance = metrics.horizontalAdvance(QStringLiteral("0"));
        const QString digits = QStringLiteral("123456789");
        for (const QChar digit : digits) {
            QCOMPARE(metrics.horizontalAdvance(QString(digit)), zeroAdvance);
        }
    }

    // D-17: a picture sheet of both overlays at four resolutions on three backgrounds, for the
    // owner to glance at - not a blocking question, so it is produced on request, never on every
    // run. `SEATHUB_PICTURE_SHEET_DIR` is set by `06.6-06-PLAN.md`'s Task 3 verify command to the
    // phase's own `06.6-picture-sheet` folder.
    void pictureSheet()
    {
        const QString dir = qEnvironmentVariable("SEATHUB_PICTURE_SHEET_DIR");
        if (dir.isEmpty()) {
            QSKIP("SEATHUB_PICTURE_SHEET_DIR not set - the picture sheet is produced on request");
        }

        QVERIFY(QDir().mkpath(dir));
        QVERIFY(registerOsdFonts());

        struct Resolution
        {
            int width;
            int height;
        };
        const QList<Resolution> resolutions{{1280, 720}, {1920, 1080}, {2560, 1440}, {3840, 2160}};
        const QStringList backgrounds{QStringLiteral("white"), QStringLiteral("black"),
                                      QStringLiteral("noise")};

        // The default stats block (`RES`, `FPS`, `LATENCY`) every picture sheet crop shows.
        const QList<OsdStatsRow> statsRows{
            OsdStatsRow{QStringLiteral("RES"), true,
                       {OsdValuePart{QString(), QStringLiteral("1920x1080"), QString()}}},
            OsdStatsRow{QStringLiteral("FPS"), false,
                       {OsdValuePart{QString(), QStringLiteral("59.9"), QStringLiteral("fps")}}},
            OsdStatsRow{QStringLiteral("LATENCY"), false,
                       {OsdValuePart{QStringLiteral("NET"), QStringLiteral("12"), QStringLiteral("ms")},
                        OsdValuePart{QStringLiteral("TOTAL"), QStringLiteral("31"), QStringLiteral("ms")}}},
        };

        for (const Resolution& resolution : resolutions) {
            const QImage stats = renderOsdStats(statsRows, resolution.height);
            const QImage bottomWhite = renderOsdBottom(resolution.width, resolution.height,
                                                       QString(), 0,
                                                       OsdTimeLeft{true, 9, false});
            const QImage bottomRed = renderOsdBottom(
                resolution.width, resolution.height, QStringLiteral("Poor connection to PC"),
                0xFFCC0000, OsdTimeLeft{true, 4, true});
            QVERIFY(!stats.isNull());
            QVERIFY(!bottomWhite.isNull());
            QVERIFY(!bottomRed.isNull());

            for (const QString& background : backgrounds) {
                const QImage backgroundImage =
                    makeBackground(resolution.width, resolution.height, background);

                writeCrop(dir, resolution.height, background, QStringLiteral("stats"),
                         backgroundImage, stats, QPoint(0, 0));
                writeCrop(dir, resolution.height, background, QStringLiteral("bottom-white"),
                         backgroundImage, bottomWhite,
                         QPoint(0, resolution.height - bottomWhite.height()));
                writeCrop(dir, resolution.height, background, QStringLiteral("bottom-red"),
                         backgroundImage, bottomRed,
                         QPoint(0, resolution.height - bottomRed.height()));
            }
        }
    }
};

QTEST_MAIN(TestOsdRender)

#include "tst_osd_render.moc"
