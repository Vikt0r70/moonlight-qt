#pragma once

// The TV wall's geometry, layout and per-frame state.
//
// Made by RentaPC's owner. Ported from the website's tv-wall.js.
// Only what the wall uses is ported: the wall layout, the pixels render style, the
// broadcast palette, the steady motion, mixed channels (bars, hills, wave), no trails, glyphs,
// dragging or other layouts/styles/palettes. No Qt GUI types live here; the item and its worker
// draw what this class computes.

#include <array>
#include <cstdint>
#include <random>
#include <vector>

namespace seathub {

struct TvWallGeometry {
    std::vector<float> data; // STRIDE 8 floats per point: x y z | tv kind u v | rand
    int count = 0;           // number of points
    int gridWidth = 0;
    int gridHeight = 0;
};

struct TvWallLayout {
    std::vector<std::array<double, 3>> pos;
    std::vector<std::array<double, 4>> quat;
    std::vector<double> scale;
    double camDist = 12.0;
    double formR = 6.0;
    double restPitch = 0.0;
};

class TvWallScene
{
public:
    static constexpr int kStride = 8;

    TvWallScene();

    // The website's own geometry: count sets, gridWidth x gridHeight points on each screen.
    static TvWallGeometry buildGeometry(int count, int gridWidth, int gridHeight, int seed);

    // The website's own `wall` layout (the only layout the wall uses).
    static TvWallLayout computeLayout(int count, double aspect, int seed);

    // Configure once before the first frame. The wall has nine sets at seed 7.
    void initialize(bool animate, double logicalWidth, double logicalHeight);
    bool initialized() const { return m_initialized; }
    void setAnimate(bool animate);
    bool animate() const { return m_animate; }

    // Logical item size (aspect and pointer coordinates); triggers the quick layout tween when
    // the aspect changes, as the website's resize does.
    void setLogicalSize(double width, double height);

    // Pointer in logical item pixels (0,0 top left).
    void pointerMove(double x, double y);
    void pointerLeave();
    void pointerDown();
    void pointerUp();
    void click(); // a click on the set under the pointer (the channel choice of the site's onUp)

    // Advance by dt seconds (at most 0.05 is enforced by the caller; still mode passes 0).
    void update(double dt);
    void upload(); // fills textureData() for the current state

    // Snapshot for the renderer.
    int tvCount() const { return m_tvCount; }
    int pointCount() const { return m_vertCount; }
    int gridWidth() const { return m_gridWidth; }
    int gridHeight() const { return m_gridHeight; }
    const std::vector<float>& points() const { return m_points; }
    const std::vector<float>& textureData() const { return m_texData; }
    const std::array<double, 16>& viewMatrix() const { return m_view; }
    const std::array<double, 16>& projectionMatrix() const { return m_proj; }

    double time() const { return m_time; }
    double aspect() const { return m_aspect; }
    double camDist() const { return m_ctl.camD; }
    double nearPlane() const;
    double depth() const;
    double fadeMin() const { return 0.28; }
    double dotScreen() const { return m_dotScreen; }
    double snap() const { return m_snapCur; }
    double cellX() const { return m_cell[0]; }
    double cellY() const { return m_cell[1]; }
    double fieldAmount() const;
    double pointerAmount() const;
    double mouseX() const { return m_ctl.mouse[0]; }
    double mouseY() const { return m_ctl.mouse[1]; }

    // For tests and snapshots.
    int channel(int index) const { return m_tvs[size_t(index)].ch; }
    int hoveredSet() const { return m_ctl.hover; }
    std::vector<int> channels() const;
    // Set centres in logical item pixels (top-left origin), from the last computed view.
    std::vector<std::array<double, 2>> setCenters(double logicalWidth, double logicalHeight) const;

private:
    struct Tv {
        std::array<double, 3> pos = {{0.0, 0.0, 0.0}};
        std::array<double, 4> quat = {{0.0, 0.0, 0.0, 1.0}};
        double scale = 1.0;
        std::array<double, 3> fromPos = {{0.0, 0.0, 0.0}};
        std::array<double, 4> fromQuat = {{0.0, 0.0, 0.0, 1.0}};
        double fromScale = 1.0;
        std::array<double, 3> toPos = {{0.0, 0.0, 0.0}};
        std::array<double, 4> toQuat = {{0.0, 0.0, 0.0, 1.0}};
        double toScale = 1.0;
        double tStart = -1.0;
        double tDur = 1.0;
        bool isNew = false;
        int ch = 0;
        double seed = 0.0;
        double power = 0.0;
        double powerStart = -1.0;
        double tune = 0.0;
        double hover = 0.0;
        int pendingCh = -1;
        double pendingAt = 0.0;
    };

    struct Control {
        double yaw = 0.4;
        double pitch = 0.12;
        double vyaw = 0.0;
        double vpitch = 0.0;
        bool dragging = false;
        double camD = 14.0;
        double tiltX = 0.0;
        double tiltY = 0.0;
        double mouse[2] = {9.0, 9.0};
        double mouseT[2] = {9.0, 9.0};
        bool hasPointer = false;
        double fieldAmt = 0.0;
        int hover = -1;
    };

    void rebuild();
    void applyLayout(bool instant);
    void applyLayoutQuick();
    void assignChannels(bool staggered);
    int pickChannel(double& r);
    int pickHover() const;
    void buildView();
    void updateStill();
    double random01();

    bool m_initialized = false;
    bool m_firstSize = true;
    bool m_animate = true;
    int m_tvCount = 9;
    int m_vertCount = 0;
    int m_gridWidth = 28;
    int m_gridHeight = 21;
    double m_aspect = 1.0;
    double m_logicalWidth = 1.0;
    double m_logicalHeight = 1.0;
    double m_time = 0.0;
    double m_snapCur = 1.0;
    double m_cell[2] = {1.0 / 28.0, 1.0 / 21.0};
    double m_dotScreen = 0.92 / 28.0;
    std::vector<float> m_points;
    std::vector<float> m_texData;
    std::vector<Tv> m_tvs;
    std::vector<double> m_tvsPos;
    std::array<double, 16> m_proj = {{}};
    std::array<double, 16> m_view = {{}};
    TvWallLayout m_layout;
    Control m_ctl;
    std::mt19937 m_random;
};

} // namespace seathub
