// The website's TV wall in Qt (plan 10-03 Task 2).
//
// The geometry and layout numbers are the ones the website's own tv-wall.js gives.
// The item tests draw on the real
// worker thread and OpenGL context in a shown window on the hidden desktop.

#include <QtTest>
#include <QGuiApplication>
#include <QQuickWindow>
#include <QQuickItem>
#include <QQmlEngine>
#include <QQmlComponent>
#include <QImage>
#include <QSettings>
#include <QTemporaryDir>
#include <QElapsedTimer>
#include <QScopedPointer>
#include <QVector>
#include <QPointF>

#include "seathub/tv_wall_item.h"
#include "seathub/tv_wall_scene.h"
#include "seathub/seathub_version.h"

namespace {

const double kFirst16[16] = {
    -0.4819697, -0.3593028, 0.0, 0.0, 0.0, 0.0180304, 0.0209296, 0.0155425,
    -0.4414507, -0.3586318, 0.0, 0.0, 0.0, 0.0585493, 0.0218242, 0.2997887
};
const double kLast16[16] = {
    12.1489897, -6.6068659, -0.2792891, -1.0, 2.0, 0.0, 0.0, 0.810941,
    3.4241769, 0.9057356, 11.014307, -1.0, 2.0, 0.0, 0.0, 0.863718
};
const double kPos[9][3] = {
    {-1.4683755, 1.2384764, 0.0451998},
    {0.0832448, 1.1902106, -0.095352},
    {1.5936657, 1.2186859, 0.1550468},
    {-1.5217187, 0.0354018, 0.1433463},
    {-0.0809577, 0.0369351, -0.1013742},
    {1.5280342, -0.0316965, 0.0563937},
    {-1.5727775, -1.2339746, 0.1840237},
    {-0.0550489, -1.2375261, 0.1750362},
    {1.6286521, -1.1879328, -0.0216428}
};
const double kQuat[9][4] = {
    {-0.0076587, 0.0349277, 0.0016682, 0.9993591},
    {-0.0066745, -0.0286816, 0.0105968, 0.9995101},
    {-0.0026816, -0.0627855, 0.0172589, 0.9978742},
    {-0.0091545, 0.0836414, 0.0135047, 0.9963623},
    {-0.0016970, 0.0066693, 0.0101254, 0.9999251},
    {-0.0060436, -0.0338864, 0.0160564, 0.9992784},
    {0.0053034, 0.0533158, 0.0059786, 0.9985457},
    {0.0081656, 0.0108303, 0.0025707, 0.9999047},
    {-0.0095694, -0.0554324, -0.0083280, 0.9983819}
};
const double kScale[9] = {
    1.035943, 0.9678125, 0.9622169, 0.9359129, 1.0487396, 1.0276884, 1.0363967, 1.0071858, 0.9903042
};
const double kCamDist = 6.208411788023821;
const double kFormR = 2.325;

const double kTolerance = 0.0001;

QVariant savedMark()
{
    QSettings settings;
    return settings.value(QStringLiteral("seathub/wallopening"));
}

bool savedMarkIsEmpty()
{
    const QVariant mark = savedMark();
    return !mark.isValid() || mark.toString().isEmpty();
}

void setSavedMark(const QString& value)
{
    QSettings settings;
    settings.setValue(QStringLiteral("seathub/wallopening"), value);
    settings.sync();
}

void clearSavedMark()
{
    QSettings settings;
    settings.remove(QStringLiteral("seathub/wallopening"));
    settings.sync();
}

QImage asRgba(const QImage& image)
{
    if (image.format() == QImage::Format_RGBA8888_Premultiplied)
        return image;
    return image.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
}

bool isOneColour(const QImage& image)
{
    if (image.isNull() || image.width() < 2 || image.height() < 2)
        return true;
    const QImage img = asRgba(image);
    const uchar* first = img.constScanLine(0);
    const uchar p0[4] = {first[0], first[1], first[2], first[3]};
    for (int y = 0; y < img.height(); ++y) {
        const uchar* line = img.constScanLine(y);
        for (int x = 0; x < img.width(); ++x) {
            const uchar* p = line + x * 4;
            if (p[0] != p0[0] || p[1] != p0[1] || p[2] != p0[2] || p[3] != p0[3])
                return false;
        }
    }
    return true;
}

QString colourAboveAlphaAt(const QImage& image)
{
    const QImage img = asRgba(image);
    for (int y = 0; y < img.height(); ++y) {
        const uchar* line = img.constScanLine(y);
        for (int x = 0; x < img.width(); ++x) {
            const uchar* p = line + x * 4;
            if (p[0] > p[3] || p[1] > p[3] || p[2] > p[3]) {
                return QStringLiteral("pixel (%1,%2) rgba=%3,%4,%5,%6")
                    .arg(x).arg(y).arg(p[0]).arg(p[1]).arg(p[2]).arg(p[3]);
            }
        }
    }
    return QString();
}

int maxChannelDifference(const uchar* a, const uchar* b)
{
    int d = 0;
    for (int k = 0; k < 4; ++k)
        d = qMax(d, qAbs(int(a[k]) - int(b[k])));
    return d;
}

} // namespace

class Wall
{
public:
    Wall()
    {
        window.resize(560, 485);
    }

    ~Wall()
    {
        destroy();
    }

    bool create(bool animate, const QSizeF& size, bool parentToWindow = true)
    {
        QQmlComponent component(&engine);
        component.setData("import QtQuick\n"
                          "import SeatHub.Look 1.0\n"
                          "TvWall { objectName: \"wall\" }\n",
                          QUrl(QStringLiteral("qrc:/tst_tv_wall_fixture.qml")));
        if (component.isError()) {
            m_error = component.errorString();
            return false;
        }
        QObject* object = component.create();
        if (!object) {
            m_error = component.errorString();
            return false;
        }
        item = qobject_cast<seathub::TvWallItem*>(object);
        if (!item) {
            m_error = QStringLiteral("the component did not make a TvWallItem");
            delete object;
            return false;
        }
        item->setAnimate(animate);
        item->setSize(size);
        if (parentToWindow) {
            item->setParentItem(window.contentItem());
            item->setPosition(QPointF(0, 0));
            window.resize(size.toSize());
        }
        return true;
    }

    void show()
    {
        window.show();
        QTest::qWaitForWindowExposed(&window);
    }

    void destroy()
    {
        if (item) {
            delete item;
            item = nullptr;
        }
    }

    QString error() const { return m_error; }

    QQmlEngine engine;
    QQuickWindow window;
    seathub::TvWallItem* item = nullptr;

private:
    QString m_error;
};

class TstTvWall : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void init();
    void cleanup();

    void theGeometryIsTheEnginesOwn();
    void theLayoutIsTheEnginesOwn();
    void theWallDrawsAPicture();
    void thePictureStandsUpright();
    void aWallThatCrashedIsNotTriedAgain();
    void theWallStopsWhenNobodySeesIt();
    void withoutAnimationsItIsOnePicture();
    void aClickChangesOneSet();
    void withoutOpenGlThereIsNoWall();
    void theWallCostsLittle();

private:
    bool waitAvailable(seathub::TvWallItem* item, int timeoutMs);
    QScopedPointer<QTemporaryDir> m_settingsDir;
};

void TstTvWall::initTestCase()
{
    m_settingsDir.reset(new QTemporaryDir);
    QVERIFY2(m_settingsDir->isValid(), "could not create the settings folder");
    QCoreApplication::setOrganizationName(QStringLiteral("RentaPC"));
    QCoreApplication::setApplicationName(QStringLiteral("RentaPCTvWallTest"));
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_settingsDir->path());
    QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, m_settingsDir->path());
    qmlRegisterType<seathub::TvWallItem>("SeatHub.Look", 1, 0, "TvWall");
}

void TstTvWall::init()
{
    clearSavedMark();
}

void TstTvWall::cleanup()
{
    seathub::TvWallItem::setUnavailableForTests(false);
    clearSavedMark();
}

bool TstTvWall::waitAvailable(seathub::TvWallItem* item, int timeoutMs)
{
    QElapsedTimer timer;
    timer.start();
    while (!item->available() && timer.elapsed() < timeoutMs)
        QTest::qWait(20);
    return item->available();
}

void TstTvWall::theGeometryIsTheEnginesOwn()
{
    const seathub::TvWallGeometry geometry = seathub::TvWallScene::buildGeometry(9, 28, 21, 7);
    QVERIFY2(geometry.count == 9947,
             qPrintable(QStringLiteral("point count %1, expected 9947").arg(geometry.count)));
    QVERIFY2(int(geometry.data.size()) == 9947 * 8,
             qPrintable(QStringLiteral("data size %1, expected %2").arg(geometry.data.size()).arg(9947 * 8)));
    QVERIFY2(geometry.gridWidth == 28, qPrintable(QStringLiteral("gridWidth %1").arg(geometry.gridWidth)));
    QVERIFY2(geometry.gridHeight == 21, qPrintable(QStringLiteral("gridHeight %1").arg(geometry.gridHeight)));

    for (int i = 0; i < 16; ++i) {
        const double actual = double(geometry.data[size_t(i)]);
        QVERIFY2(qAbs(actual - kFirst16[i]) <= kTolerance,
                 qPrintable(QStringLiteral("first[%1] = %2, expected %3")
                                .arg(i).arg(actual, 0, 'g', 12).arg(kFirst16[i], 0, 'g', 12)));
    }
    const size_t n = geometry.data.size();
    for (int i = 0; i < 16; ++i) {
        const double actual = double(geometry.data[n - 16 + size_t(i)]);
        QVERIFY2(qAbs(actual - kLast16[i]) <= kTolerance,
                 qPrintable(QStringLiteral("last[%1] = %2, expected %3")
                                .arg(i).arg(actual, 0, 'g', 12).arg(kLast16[i], 0, 'g', 12)));
    }
}

void TstTvWall::theLayoutIsTheEnginesOwn()
{
    const seathub::TvWallLayout layout = seathub::TvWallScene::computeLayout(9, 600.0 / 520.0, 7);
    QVERIFY2(int(layout.pos.size()) == 9,
             qPrintable(QStringLiteral("places %1, expected 9").arg(layout.pos.size())));
    QCOMPARE(int(layout.quat.size()), 9);
    QCOMPARE(int(layout.scale.size()), 9);

    for (int i = 0; i < 9; ++i) {
        for (int k = 0; k < 3; ++k) {
            QVERIFY2(qAbs(layout.pos[size_t(i)][size_t(k)] - kPos[i][k]) <= kTolerance,
                     qPrintable(QStringLiteral("pos[%1][%2] = %3, expected %4")
                                    .arg(i).arg(k)
                                    .arg(layout.pos[size_t(i)][size_t(k)], 0, 'g', 12)
                                    .arg(kPos[i][k], 0, 'g', 12)));
        }
        for (int k = 0; k < 4; ++k) {
            QVERIFY2(qAbs(layout.quat[size_t(i)][size_t(k)] - kQuat[i][k]) <= kTolerance,
                     qPrintable(QStringLiteral("quat[%1][%2] = %3, expected %4")
                                    .arg(i).arg(k)
                                    .arg(layout.quat[size_t(i)][size_t(k)], 0, 'g', 12)
                                    .arg(kQuat[i][k], 0, 'g', 12)));
        }
        QVERIFY2(qAbs(layout.scale[size_t(i)] - kScale[i]) <= kTolerance,
                 qPrintable(QStringLiteral("scale[%1] = %2, expected %3")
                                .arg(i).arg(layout.scale[size_t(i)], 0, 'g', 12).arg(kScale[i], 0, 'g', 12)));
    }
    QVERIFY2(qAbs(layout.camDist - kCamDist) <= kTolerance,
             qPrintable(QStringLiteral("camDist %1, expected %2").arg(layout.camDist, 0, 'g', 12).arg(kCamDist, 0, 'g', 12)));
    QVERIFY2(qAbs(layout.formR - kFormR) <= kTolerance,
             qPrintable(QStringLiteral("formR %1, expected %2").arg(layout.formR, 0, 'g', 12).arg(kFormR, 0, 'g', 12)));
    QVERIFY2(qAbs(layout.restPitch) <= kTolerance,
             qPrintable(QStringLiteral("restPitch %1, expected 0").arg(layout.restPitch, 0, 'g', 12)));
}

void TstTvWall::theWallDrawsAPicture()
{
    Wall wall;
    QVERIFY2(wall.create(true, QSizeF(560, 485)), qPrintable(wall.error()));
    wall.show();
    if (!waitAvailable(wall.item, 5000))
        QSKIP("the TV wall is not available on this machine");
    QTRY_VERIFY_WITH_TIMEOUT(wall.item->picturesDrawn() > 0, 5000);
    const QImage picture = wall.item->lastPicture();
    QVERIFY2(!picture.isNull(), "picturesDrawn is above 0 but there is no picture");
    QVERIFY2(!isOneColour(picture), "the wall's picture is one colour");
}

void TstTvWall::thePictureStandsUpright()
{
    Wall wall;
    QVERIFY2(wall.create(false, QSizeF(560, 485)), qPrintable(wall.error()));
    wall.show();
    if (!waitAvailable(wall.item, 5000))
        QSKIP("the TV wall is not available on this machine");
    QTRY_VERIFY_WITH_TIMEOUT(wall.item->picturesDrawn() == 1, 5000);

    const QImage before = wall.item->lastPicture();
    QVERIFY2(!before.isNull(), "no first picture");
    const QImage beforeRgba = asRgba(before);
    const QString above = colourAboveAlphaAt(beforeRgba);
    QVERIFY2(above.isEmpty(), qPrintable(QStringLiteral("a colour value is above its alpha: %1").arg(above)));

    const int w = beforeRgba.width();
    const int h = beforeRgba.height();
    const int middleAlpha = qAlpha(beforeRgba.pixel(w / 2, h / 2));
    QVERIFY2(middleAlpha == 255, qPrintable(QStringLiteral("alpha in the middle is %1, expected 255").arg(middleAlpha)));
    const QPoint corners[4] = {QPoint(0, 0), QPoint(w - 1, 0), QPoint(0, h - 1), QPoint(w - 1, h - 1)};
    for (int i = 0; i < 4; ++i) {
        const int a = qAlpha(beforeRgba.pixel(corners[i]));
        QVERIFY2(a >= 45 && a <= 55,
                 qPrintable(QStringLiteral("corner %1 alpha is %2, expected 45 to 55").arg(i).arg(a)));
    }

    const QVector<QPointF> centers = wall.item->setCenters();
    QVERIFY2(centers.size() == 9, qPrintable(QStringLiteral("set centres %1, expected 9").arg(centers.size())));
    int top = 0;
    for (int i = 1; i < centers.size(); ++i) {
        if (centers[i].y() < centers[top].y())
            top = i;
    }
    const QPoint clickPoint = centers[top].toPoint();
    QTest::mouseClick(&wall.window, Qt::LeftButton, Qt::NoModifier, clickPoint);
    QTRY_VERIFY_WITH_TIMEOUT(wall.item->picturesDrawn() == 2, 5000);
    const QImage after = wall.item->lastPicture();
    QVERIFY2(!after.isNull(), "no second picture");
    const QImage afterRgba = asRgba(after);
    QVERIFY2(beforeRgba.size() == afterRgba.size(),
             qPrintable(QStringLiteral("picture size changed: %1x%2 to %3x%4")
                            .arg(beforeRgba.width()).arg(beforeRgba.height())
                            .arg(afterRgba.width()).arg(afterRgba.height())));

    int changedUpper = 0;
    int changedLower = 0;
    int worstLower = 0;
    QPoint worstLowerAt;
    for (int y = 0; y < h; ++y) {
        const uchar* rowA = beforeRgba.constScanLine(y);
        const uchar* rowB = afterRgba.constScanLine(y);
        for (int x = 0; x < w; ++x) {
            const int d = maxChannelDifference(rowA + x * 4, rowB + x * 4);
            if (d <= 4)
                continue;
            if (y < h / 2) {
                ++changedUpper;
            } else {
                ++changedLower;
                if (d > worstLower) {
                    worstLower = d;
                    worstLowerAt = QPoint(x, y);
                }
            }
        }
    }
    QVERIFY2(changedUpper > 0, "the click on the topmost set changed nothing in the upper half");
    QVERIFY2(changedLower == 0,
             qPrintable(QStringLiteral("%1 pixels changed by more than 4 in the lower half; worst %2 at (%3,%4)")
                            .arg(changedLower).arg(worstLower).arg(worstLowerAt.x()).arg(worstLowerAt.y())));
}

void TstTvWall::aWallThatCrashedIsNotTriedAgain()
{
    // A saved mark of this version: the wall stays off and no thread is made.
    setSavedMark(QStringLiteral(SEATHUB_VERSION));
    {
        Wall wall;
        QVERIFY2(wall.create(false, QSizeF(560, 485)), qPrintable(wall.error()));
        wall.show();
        QTest::qWait(400);
        QVERIFY2(!wall.item->available(), "available must be false when this version's mark is saved");
        QVERIFY2(!wall.item->workerStarted(), "no worker thread may run when this version's mark is saved");
        QVERIFY2(wall.item->picturesDrawn() == 0, "no picture may be drawn when this version's mark is saved");
        wall.destroy();
        QVERIFY2(savedMark().toString() == QStringLiteral(SEATHUB_VERSION),
                 "the item that found the mark must leave it in place");
    }

    // A saved mark of another version: the wall draws, and the mark goes after the first picture.
    setSavedMark(QStringLiteral("0.0.1"));
    {
        Wall wall;
        QVERIFY2(wall.create(true, QSizeF(560, 485)), qPrintable(wall.error()));
        wall.show();
        if (!waitAvailable(wall.item, 5000))
            QSKIP("the TV wall is not available on this machine");
        QTRY_VERIFY_WITH_TIMEOUT(wall.item->picturesDrawn() > 0, 5000);
        QVERIFY2(savedMarkIsEmpty(), "the mark must be gone after the first picture");
        wall.destroy();
        QVERIFY2(savedMarkIsEmpty(), "the mark must stay gone after a normal close");
    }

    // A normal close before the first picture also removes the mark the item wrote.
    setSavedMark(QStringLiteral("0.0.1"));
    {
        Wall wall;
        QVERIFY2(wall.create(false, QSizeF(560, 485), false), qPrintable(wall.error()));
        QVERIFY2(wall.item->workerStarted(), "the item should have started its worker");
        QTest::qWait(150);
        QVERIFY2(savedMark().toString() == QStringLiteral(SEATHUB_VERSION),
                 "the item should hold this version's mark while it is opening");
        wall.destroy();
        QVERIFY2(savedMarkIsEmpty(), "a normal close before the first picture must remove the mark");
    }

    // An item that found this version's mark leaves it also when it is destroyed.
    setSavedMark(QStringLiteral(SEATHUB_VERSION));
    {
        Wall wall;
        QVERIFY2(wall.create(false, QSizeF(560, 485), false), qPrintable(wall.error()));
        QTest::qWait(150);
        wall.destroy();
        QVERIFY2(savedMark().toString() == QStringLiteral(SEATHUB_VERSION),
                 "destroying an item that found the mark must leave the mark");
    }
}

void TstTvWall::theWallStopsWhenNobodySeesIt()
{
    Wall wall;
    QVERIFY2(wall.create(true, QSizeF(560, 485)), qPrintable(wall.error()));
    wall.show();
    if (!waitAvailable(wall.item, 5000))
        QSKIP("the TV wall is not available on this machine");
    QTRY_VERIFY_WITH_TIMEOUT(wall.item->running(), 200);
    QTRY_VERIFY_WITH_TIMEOUT(wall.item->picturesDrawn() > 0, 5000);
    seathub::TvWallItem* item = wall.item;

    // Hidden.
    wall.window.hide();
    QTRY_VERIFY_WITH_TIMEOUT(!item->running(), 200);
    if (QTest::currentTestFailed()) return;
    {
        const int n = item->picturesDrawn();
        QVERIFY2(!item->lastPicture().isNull(), "the last picture must stay while hidden");
        QTest::qWait(500);
        QVERIFY2(item->picturesDrawn() == n,
                 qPrintable(QStringLiteral("picturesDrawn grew from %1 to %2 while hidden").arg(n).arg(item->picturesDrawn())));
    }

    // Shown again.
    wall.window.show();
    QTRY_VERIFY_WITH_TIMEOUT(item->running(), 200);
    if (QTest::currentTestFailed()) return;
    {
        const int n = item->picturesDrawn();
        QTRY_VERIFY_WITH_TIMEOUT(item->picturesDrawn() > n, 2000);
    }

    // Minimised.
    wall.window.showMinimized();
    QTRY_VERIFY_WITH_TIMEOUT(!item->running(), 200);
    if (QTest::currentTestFailed()) return;
    {
        const int n = item->picturesDrawn();
        QTest::qWait(500);
        QVERIFY2(item->picturesDrawn() == n,
                 qPrintable(QStringLiteral("picturesDrawn grew from %1 to %2 while minimised").arg(n).arg(item->picturesDrawn())));
    }

    // Restored.
    wall.window.showNormal();
    QTRY_VERIFY_WITH_TIMEOUT(item->running(), 200);
    if (QTest::currentTestFailed()) return;
    {
        const int n = item->picturesDrawn();
        QTRY_VERIFY_WITH_TIMEOUT(item->picturesDrawn() > n, 2000);
    }

    // Paused while the stream runs.
    item->setPaused(true);
    QTRY_VERIFY_WITH_TIMEOUT(!item->running(), 200);
    if (QTest::currentTestFailed()) return;
    {
        const int n = item->picturesDrawn();
        QTest::qWait(500);
        QVERIFY2(item->picturesDrawn() == n,
                 qPrintable(QStringLiteral("picturesDrawn grew from %1 to %2 while paused").arg(n).arg(item->picturesDrawn())));
    }

    // Unpaused.
    item->setPaused(false);
    QTRY_VERIFY_WITH_TIMEOUT(item->running(), 200);
    if (QTest::currentTestFailed()) return;
    {
        const int n = item->picturesDrawn();
        QTRY_VERIFY_WITH_TIMEOUT(item->picturesDrawn() > n, 2000);
    }
}

void TstTvWall::withoutAnimationsItIsOnePicture()
{
    Wall wall;
    QVERIFY2(wall.create(false, QSizeF(560, 485)), qPrintable(wall.error()));
    wall.show();
    if (!waitAvailable(wall.item, 5000))
        QSKIP("the TV wall is not available on this machine");
    QTRY_VERIFY_WITH_TIMEOUT(wall.item->running(), 200);
    QTRY_VERIFY_WITH_TIMEOUT(wall.item->picturesDrawn() == 1, 5000);
    QTest::qWait(500);
    QVERIFY2(wall.item->picturesDrawn() == 1,
             qPrintable(QStringLiteral("with animations off there were %1 pictures, expected 1").arg(wall.item->picturesDrawn())));

    const QVector<QPointF> centers = wall.item->setCenters();
    QVERIFY2(centers.size() == 9, qPrintable(QStringLiteral("set centres %1, expected 9").arg(centers.size())));
    QTest::mouseClick(&wall.window, Qt::LeftButton, Qt::NoModifier, centers[4].toPoint());
    QTRY_VERIFY_WITH_TIMEOUT(wall.item->picturesDrawn() == 2, 2000);
    QTest::qWait(500);
    QVERIFY2(wall.item->picturesDrawn() == 2,
             qPrintable(QStringLiteral("after the click there were %1 pictures, expected 2").arg(wall.item->picturesDrawn())));
}

void TstTvWall::aClickChangesOneSet()
{
    Wall wall;
    QVERIFY2(wall.create(false, QSizeF(560, 485)), qPrintable(wall.error()));
    wall.show();
    if (!waitAvailable(wall.item, 5000))
        QSKIP("the TV wall is not available on this machine");
    QTRY_VERIFY_WITH_TIMEOUT(wall.item->running(), 200);
    QTRY_VERIFY_WITH_TIMEOUT(wall.item->picturesDrawn() == 1, 5000);

    const QVector<int> before = wall.item->channels();
    QVERIFY2(before.size() == 9, qPrintable(QStringLiteral("channels %1, expected 9").arg(before.size())));
    const QVector<QPointF> centers = wall.item->setCenters();
    QVERIFY2(centers.size() == 9, qPrintable(QStringLiteral("set centres %1, expected 9").arg(centers.size())));

    const int middle = 4;
    QTest::mouseClick(&wall.window, Qt::LeftButton, Qt::NoModifier, centers[middle].toPoint());
    QTRY_VERIFY_WITH_TIMEOUT(wall.item->picturesDrawn() == 2, 2000);
    const QVector<int> after = wall.item->channels();
    QVERIFY2(after.size() == 9, qPrintable(QStringLiteral("channels after click %1, expected 9").arg(after.size())));
    int changed = -1;
    int changedCount = 0;
    for (int i = 0; i < 9; ++i) {
        if (after[i] != before[i]) {
            ++changedCount;
            changed = i;
        }
    }
    QVERIFY2(changedCount == 1,
             qPrintable(QStringLiteral("%1 sets changed channels, expected only the middle one").arg(changedCount)));
    QVERIFY2(changed == middle,
             qPrintable(QStringLiteral("set %1 changed, expected the middle set %2").arg(changed).arg(middle)));
    QVERIFY2(after[middle] >= 0 && after[middle] <= 5,
             qPrintable(QStringLiteral("new channel %1 is outside 0 to 5").arg(after[middle])));
    QVERIFY2(after[middle] != before[middle], "the middle set kept its channel");

    // A press, a move of 20 pixels and a release changes nothing.
    const int drawn = wall.item->picturesDrawn();
    const QPoint press = centers[0].toPoint();
    QTest::mousePress(&wall.window, Qt::LeftButton, Qt::NoModifier, press);
    QTest::mouseMove(&wall.window, press + QPoint(20, 0));
    QTest::mouseRelease(&wall.window, Qt::LeftButton, Qt::NoModifier, press + QPoint(20, 0));
    QTest::qWait(300);
    QVERIFY2(wall.item->picturesDrawn() == drawn,
             qPrintable(QStringLiteral("a drag asked for a picture: %1 to %2").arg(drawn).arg(wall.item->picturesDrawn())));
    const QVector<int> afterDrag = wall.item->channels();
    for (int i = 0; i < 9; ++i) {
        QVERIFY2(afterDrag[i] == after[i],
                 qPrintable(QStringLiteral("set %1 changed channel on a drag: %2 to %3").arg(i).arg(after[i]).arg(afterDrag[i])));
    }
}

void TstTvWall::withoutOpenGlThereIsNoWall()
{
    seathub::TvWallItem::setUnavailableForTests(true);
    Wall wall;
    QVERIFY2(wall.create(true, QSizeF(560, 485)), qPrintable(wall.error()));
    wall.show();
    QTest::qWait(400);
    QVERIFY2(!wall.item->available(), "available must be false when the wall is unavailable");
    QVERIFY2(!wall.item->workerStarted(), "no thread may run when the wall is unavailable");
    QVERIFY2(!wall.item->running(), "running must be false when the wall is unavailable");
    QVERIFY2(wall.item->picturesDrawn() == 0, "no picture may be drawn when the wall is unavailable");
    QVERIFY2(wall.item->lastPicture().isNull(), "no picture may exist when the wall is unavailable");
    int otherVisibleWindows = 0;
    const QList<QWindow*> windows = QGuiApplication::topLevelWindows();
    for (QWindow* w : windows) {
        if (w != &wall.window && w->isVisible())
            ++otherVisibleWindows;
    }
    QVERIFY2(otherVisibleWindows == 0,
             qPrintable(QStringLiteral("%1 other visible windows (a warning dialog?) were shown").arg(otherVisibleWindows)));
}

void TstTvWall::theWallCostsLittle()
{
    Wall wall;
    QVERIFY2(wall.create(true, QSizeF(560, 485)), qPrintable(wall.error()));
    wall.show();
    if (!waitAvailable(wall.item, 5000))
        QSKIP("the TV wall is not available on this machine");
    QTRY_VERIFY_WITH_TIMEOUT(wall.item->running(), 200);
    QTRY_VERIFY_WITH_TIMEOUT(wall.item->picturesDrawn() > 0, 5000);

    wall.item->resetStats();
    QElapsedTimer wait;
    wait.start();
    while (wall.item->picturesDrawn() < 90 && wait.elapsed() < 12000)
        QTest::qWait(5);
    const int count = wall.item->picturesDrawn();
    QVERIFY2(count >= 90, qPrintable(QStringLiteral("only %1 pictures in 12 s").arg(count)));

    const QVector<qint64> times = wall.item->pictureTimesMs();
    QVERIFY2(times.size() == count, qPrintable(QStringLiteral("%1 picture times for %2 pictures").arg(times.size()).arg(count)));
    int maxPerSecond = 0;
    for (int i = 0; i < times.size(); ++i) {
        int inWindow = 0;
        for (int j = i; j < times.size(); ++j) {
            if (times[j] - times[i] < 1000)
                ++inWindow;
            else
                break;
        }
        maxPerSecond = qMax(maxPerSecond, inWindow);
    }
    const double averageMainMs = double(wall.item->mainNanos()) / double(count) / 1e6;
    const double averageWallMs = double(wall.item->wallNanos()) / double(count) / 1e6;
    qInfo().noquote() << QStringLiteral("TV wall cost: %1 pictures at 560x485, at most %2 in any second, "
                                        "average %3 ms main thread, average %4 ms wall thread")
                             .arg(count)
                             .arg(maxPerSecond)
                             .arg(averageMainMs, 0, 'f', 3)
                             .arg(averageWallMs, 0, 'f', 3);
    QVERIFY2(maxPerSecond <= 31,
             qPrintable(QStringLiteral("%1 pictures in one second, expected at most 31").arg(maxPerSecond)));
    QVERIFY2(averageMainMs <= 2.0,
             qPrintable(QStringLiteral("average main thread time %1 ms, expected at most 2").arg(averageMainMs, 0, 'f', 3)));
    QVERIFY2(averageWallMs <= 8.0,
             qPrintable(QStringLiteral("average wall thread time %1 ms, expected at most 8").arg(averageWallMs, 0, 'f', 3)));
}

QTEST_MAIN(TstTvWall)

#include "tst_tv_wall.moc"
