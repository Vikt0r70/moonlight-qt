#pragma once

// The RentaPC TV wall as a Qt Quick item.
//
// Made by RentaPC's owner; this item draws the same wall as the website's tv-wall.js
// on a worker thread with its own OpenGL 3.3
// core context and an offscreen surface, and hands finished pictures to the scene graph as
// premultiplied RGBA images. No new Qt module: everything here is QtGui and QtQuick.

#include <QQuickItem>
#include <QImage>
#include <QMutex>
#include <QPointF>
#include <QVector>
#include <QElapsedTimer>

#include "seathub/tv_wall_scene.h"

class QThread;
class QOffscreenSurface;
class QTimer;
class QQuickWindow;

namespace seathub {

class TvWallItem : public QQuickItem
{
    Q_OBJECT
    Q_PROPERTY(bool animate READ animate WRITE setAnimate NOTIFY animateChanged)
    Q_PROPERTY(bool paused READ paused WRITE setPaused NOTIFY pausedChanged)
    Q_PROPERTY(bool available READ available NOTIFY availableChanged)
    Q_PROPERTY(bool running READ running NOTIFY runningChanged)
    Q_PROPERTY(int picturesDrawn READ picturesDrawn NOTIFY picturesDrawnChanged)

public:
    explicit TvWallItem(QQuickItem* parent = nullptr);
    ~TvWallItem() override;

    bool animate() const { return m_animate; }
    void setAnimate(bool animate);
    bool paused() const { return m_paused; }
    void setPaused(bool paused);
    bool available() const { return m_available; }
    bool running() const { return m_running; }
    int picturesDrawn() const { return m_picturesDrawn; }

    // Tests and probes (not for QML).
    static void setUnavailableForTests(bool unavailable = true);
    bool workerStarted() const { return m_workerStarted; }
    QImage lastPicture() const;
    QVector<int> channels() const;
    QVector<QPointF> setCenters() const;
    void resetStats();
    qint64 mainNanos() const { return m_mainNanos; }
    qint64 wallNanos() const { return m_wallNanos; }
    QVector<qint64> pictureTimesMs() const;

signals:
    void animateChanged();
    void pausedChanged();
    void availableChanged();
    void runningChanged();
    void picturesDrawnChanged();

protected:
    QSGNode* updatePaintNode(QSGNode* oldNode, UpdatePaintNodeData* data) override;
    void componentComplete() override;
    void geometryChange(const QRectF& newGeometry, const QRectF& oldGeometry) override;
    void hoverMoveEvent(QHoverEvent* event) override;
    void hoverLeaveEvent(QHoverEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseUngrabEvent() override;

private:
    class Worker;

    void onWindowChanged(QQuickWindow* window);
    void attachWindow(QQuickWindow* window);
    void ensureStarted();
    void stopWorker();
    void updateRunning();
    void maybeRequest();
    void requestNow();
    void handleReady();
    void handleFailed(const QString& reason);
    void handlePicture(int epoch, const QImage& image, const QVector<int>& channels,
                       const QVector<QPointF>& centers, qint64 wallNanos);
    void removeMarkIfOwned();
    void sendPointerMove(double x, double y);
    void sendPointerDown();
    void sendClick();
    void sendPointerCancel();

    static bool s_unavailableForTests;

    bool m_animate = true;
    bool m_paused = false;
    bool m_available = false;
    bool m_running = false;
    int m_picturesDrawn = 0;

    bool m_complete = false;
    QQuickWindow* m_window = nullptr;
    bool m_decided = false;
    bool m_wroteMark = false;
    bool m_workerStarted = false;
    bool m_inFlight = false;
    bool m_dirty = true;
    int m_epoch = 0;
    qint64 m_lastRequestMs = -1000;

    QThread* m_thread = nullptr;
    Worker* m_worker = nullptr;
    QOffscreenSurface* m_surface = nullptr;
    QTimer* m_stateTimer = nullptr;
    QTimer* m_requestTimer = nullptr;

    QElapsedTimer m_clock;
    QElapsedTimer m_statsClock;
    QVector<qint64> m_pictureTimesMs;
    qint64 m_mainNanos = 0;
    qint64 m_wallNanos = 0;

    mutable QMutex m_pictureMutex;
    QImage m_picture;
    QVector<int> m_channels;
    QVector<QPointF> m_centers;
    int m_pictureSerial = 0;
    int m_textureSerial = 0;

    bool m_pressed = false;
    bool m_dragMoved = false;
    QPointF m_pressPos;
    QElapsedTimer m_pressClock;
};

} // namespace seathub
