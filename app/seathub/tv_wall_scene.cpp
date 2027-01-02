// The TV wall's geometry, layout and per-frame state.
//
// Made by RentaPC's owner. Ported from the website's tv-wall.js. Only what the wall uses is
// ported; the math, the random stream and the order of random draws follow the website so the
// points and the layout match it.

#include "seathub/tv_wall_scene.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace seathub {

namespace {

const double kPi = 3.14159265358979323846;
const double kTanHalf = 0.34432761328966521; // tan(38 deg / 2), as the site's TAN_HALF
const int kSeed = 7;
const int kCount = 9;
const int kGridWidth = 28;
const int kGridHeight = 21;

// The site's palette: broadcast.
const double kLo[3] = {0.30, 0.30, 0.34};
const double kMid[3] = {0.62, 0.60, 0.62};
const double kHi[3] = {1.00, 1.00, 1.00};
const double kTint[3] = {0.45, 0.35, 0.60};
const double kBg[3] = {0.009, 0.009, 0.011};
const double kSpill[3] = {0.7, 0.75, 1.0};

// The site's rng: 32-bit unsigned arithmetic as the original Math.imul stream.
struct Rng {
    uint32_t a;
    explicit Rng(uint32_t seed) : a(seed) {}
    double next()
    {
        a += 0x6D2B79F5u;
        uint32_t t = (a ^ (a >> 15)) * (a | 1u);
        t = (t + (t ^ (t >> 7)) * (t | 61u)) ^ t;
        return double(t ^ (t >> 14)) / 4294967296.0;
    }
};

typedef std::array<double, 3> V3;
typedef std::array<double, 4> V4;
typedef std::array<double, 16> M4;

V3 v3(double x, double y, double z)
{
    V3 v = {{x, y, z}};
    return v;
}

double len3(const V3& v)
{
    return std::hypot(std::hypot(v[0], v[1]), v[2]);
}

V3 norm3(const V3& v)
{
    double l = len3(v);
    if (l == 0.0)
        l = 1.0;
    return v3(v[0] / l, v[1] / l, v[2] / l);
}

V3 cross3(const V3& a, const V3& b)
{
    return v3(a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]);
}

V4 quatFromBasis(const V3& x, const V3& y, const V3& z)
{
    double m00 = x[0], m01 = y[0], m02 = z[0];
    double m10 = x[1], m11 = y[1], m12 = z[1];
    double m20 = x[2], m21 = y[2], m22 = z[2];
    double tr = m00 + m11 + m22;
    V4 q;
    if (tr > 0.0) {
        double s = std::sqrt(tr + 1.0) * 2.0;
        q = {{(m21 - m12) / s, (m02 - m20) / s, (m10 - m01) / s, 0.25 * s}};
    } else if (m00 > m11 && m00 > m22) {
        double s = std::sqrt(1.0 + m00 - m11 - m22) * 2.0;
        q = {{0.25 * s, (m01 + m10) / s, (m02 + m20) / s, (m21 - m12) / s}};
    } else if (m11 > m22) {
        double s = std::sqrt(1.0 + m11 - m00 - m22) * 2.0;
        q = {{(m01 + m10) / s, 0.25 * s, (m12 + m21) / s, (m02 - m20) / s}};
    } else {
        double s = std::sqrt(1.0 + m22 - m00 - m11) * 2.0;
        q = {{(m02 + m20) / s, (m12 + m21) / s, 0.25 * s, (m10 - m01) / s}};
    }
    return q;
}

V4 lookQuat(const V3& n, double roll)
{
    V3 up = std::fabs(n[1]) > 0.985 ? v3(0.0, 0.0, 1.0) : v3(0.0, 1.0, 0.0);
    V3 x = norm3(cross3(up, n));
    V3 y = cross3(n, x);
    double c = std::cos(roll), s = std::sin(roll);
    V3 x2 = v3(x[0] * c + y[0] * s, x[1] * c + y[1] * s, x[2] * c + y[2] * s);
    V3 y2 = v3(y[0] * c - x[0] * s, y[1] * c - x[1] * s, y[2] * c - x[2] * s);
    return quatFromBasis(x2, y2, n);
}

V3 qrot(const V4& q, const V3& v)
{
    double cx = q[1] * v[2] - q[2] * v[1] + q[3] * v[0];
    double cy = q[2] * v[0] - q[0] * v[2] + q[3] * v[1];
    double cz = q[0] * v[1] - q[1] * v[0] + q[3] * v[2];
    return v3(v[0] + 2.0 * (q[1] * cz - q[2] * cy),
              v[1] + 2.0 * (q[2] * cx - q[0] * cz),
              v[2] + 2.0 * (q[0] * cy - q[1] * cx));
}

void slerp(V4& out, const V4& a, const V4& bIn, double t)
{
    double bx = bIn[0], by = bIn[1], bz = bIn[2], bw = bIn[3];
    double cs = a[0] * bx + a[1] * by + a[2] * bz + a[3] * bw;
    if (cs < 0.0) {
        cs = -cs;
        bx = -bx;
        by = -by;
        bz = -bz;
        bw = -bw;
    }
    double k0, k1;
    if (cs > 0.9995) {
        k0 = 1.0 - t;
        k1 = t;
    } else {
        double sn = std::sqrt(1.0 - cs * cs);
        double om = std::atan2(sn, cs);
        k0 = std::sin((1.0 - t) * om) / sn;
        k1 = std::sin(t * om) / sn;
    }
    out[0] = a[0] * k0 + bx * k1;
    out[1] = a[1] * k0 + by * k1;
    out[2] = a[2] * k0 + bz * k1;
    out[3] = a[3] * k0 + bw * k1;
    double l = std::hypot(std::hypot(out[0], out[1]), std::hypot(out[2], out[3]));
    if (l == 0.0)
        l = 1.0;
    for (int i = 0; i < 4; ++i)
        out[i] /= l;
}

double easeInOut(double t)
{
    return t < 0.5 ? 4.0 * t * t * t : 1.0 - std::pow(-2.0 * t + 2.0, 3.0) / 2.0;
}

double damp(double cur, double target, double rate, double dt)
{
    return cur + (target - cur) * (1.0 - std::exp(-rate * dt));
}

void ident(M4& o)
{
    for (int i = 0; i < 16; ++i)
        o[i] = 0.0;
    o[0] = o[5] = o[10] = o[15] = 1.0;
}

void persp(M4& o, double aspect, double nearP, double farP)
{
    for (int i = 0; i < 16; ++i)
        o[i] = 0.0;
    double f = 1.0 / kTanHalf;
    double nf = 1.0 / (nearP - farP);
    o[0] = f / aspect;
    o[5] = f;
    o[10] = (farP + nearP) * nf;
    o[11] = -1.0;
    o[14] = 2.0 * farP * nearP * nf;
}

void mul(M4& o, const M4& a, const M4& b)
{
    M4 t;
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 4; ++j) {
            double s = 0.0;
            for (int k = 0; k < 4; ++k)
                s += a[k * 4 + j] * b[i * 4 + k];
            t[i * 4 + j] = s;
        }
    }
    o = t;
}

void rotX(M4& o, double a)
{
    double c = std::cos(a), s = std::sin(a);
    ident(o);
    o[5] = c;
    o[6] = s;
    o[9] = -s;
    o[10] = c;
}

void rotY(M4& o, double a)
{
    double c = std::cos(a), s = std::sin(a);
    ident(o);
    o[0] = c;
    o[2] = -s;
    o[8] = s;
    o[10] = c;
}

void transZ(M4& o, double z)
{
    ident(o);
    o[14] = z;
}

template <typename F>
void roundRect(double w, double h, double r, double step, F cb)
{
    double hw = w / 2.0 - r, hh = h / 2.0 - r;
    struct Seg {
        bool arc;
        double x0, y0, x1, y1; // line ends, or arc centre (x0,y0) and angles (x1,y1)
    };
    const Seg segs[8] = {
        {false, -hw, h / 2.0, hw, h / 2.0},
        {true, hw, hh, kPi / 2.0, 0.0},
        {false, w / 2.0, hh, w / 2.0, -hh},
        {true, hw, -hh, 0.0, -kPi / 2.0},
        {false, hw, -h / 2.0, -hw, -h / 2.0},
        {true, -hw, -hh, -kPi / 2.0, -kPi},
        {false, -w / 2.0, -hh, -w / 2.0, hh},
        {true, -hw, hh, kPi, kPi / 2.0},
    };
    for (int s = 0; s < 8; ++s) {
        const Seg& g = segs[s];
        double len = g.arc ? std::fabs(g.y1 - g.x1) * r : std::hypot(g.x1 - g.x0, g.y1 - g.y0);
        int n = std::max(1, int(std::floor(len / step + 0.5)));
        for (int k = 0; k < n; ++k) {
            double f = double(k) / double(n);
            if (g.arc) {
                double an = g.x1 + (g.y1 - g.x1) * f;
                cb(g.x0 + std::cos(an) * r, g.y0 + std::sin(an) * r);
            } else {
                cb(g.x0 + (g.x1 - g.x0) * f, g.y0 + (g.y1 - g.y0) * f);
            }
        }
    }
}

} // namespace

TvWallScene::TvWallScene()
    : m_random(std::random_device{}())
{
    m_snapCur = 1.0;
}

TvWallGeometry TvWallScene::buildGeometry(int count, int gridWidth, int gridHeight, int seed)
{
    TvWallGeometry geo;
    geo.gridWidth = gridWidth;
    geo.gridHeight = gridHeight;
    const int n = count;
    const int gw = gridWidth;
    const int gh = gridHeight;
    std::vector<float> out;
    out.reserve(80000);

    struct P {
        std::vector<float>& out;
        Rng& R;
        void operator()(double x, double y, double z, int tv, int kind, double u, double v)
        {
            out.push_back(float(x));
            out.push_back(float(y));
            out.push_back(float(z));
            out.push_back(float(tv));
            out.push_back(float(kind));
            out.push_back(float(u));
            out.push_back(float(v));
            out.push_back(float(R.next()));
        }
    };

    for (int t = 0; t < n; ++t) {
        Rng R(uint32_t(seed * 977 + 13 + t * 7919));
        P push = {out, R};
        double vr = R.next();
        int variant = vr < 0.5 ? 0 : (vr < 0.78 ? 1 : 2);
        double bw = 1.3, bh = 1.04, sx = 0.0, depth = 0.85;
        if (variant == 1) {
            bw = 1.64;
            bh = 1.05;
            sx = -0.25;
            depth = 0.8;
        } else if (variant == 2) {
            bw = 1.2;
            bh = 0.98;
            depth = 0.6;
        }

        for (int j = 0; j < gh; ++j) {
            for (int i = 0; i < gw; ++i) {
                double u = (i + 0.5 + (R.next() - 0.5) * 0.28) / gw;
                double v = (j + 0.5 + (R.next() - 0.5) * 0.28) / gh;
                push(sx + (u - 0.5) * 1.0, (v - 0.5) * 0.75, 0.0, t, 0, u, v);
            }
        }

        auto jt = [&R]() { return (R.next() - 0.5) * 0.008; };

        roundRect(bw, bh, 0.16, 0.034, [&](double x, double y) {
            double jx = jt();
            double jy = jt();
            push(x + jx, y + jy, 0.03, t, 1, 0.0, 0.0);
        });
        roundRect(1.08, 0.83, 0.1, 0.04, [&](double x, double y) {
            push(sx + x, y, 0.02, t, 1, 0.0, 0.0);
        });
        roundRect(bw, bh, 0.16, 0.07, [&](double x, double y) {
            double jx = jt();
            double jy = jt();
            push(x + jx, y + jy, -0.13, t, 1, 0.0, 1.0);
        });
        const double bkw = bw * 0.62, bkh = bh * 0.68;
        roundRect(bkw, bkh, 0.08, 0.06, [&](double x, double y) {
            push(x, y, -depth, t, 1, 0.0, 1.0);
        });
        const double csg[4][2] = {{1.0, 1.0}, {1.0, -1.0}, {-1.0, 1.0}, {-1.0, -1.0}};
        for (int ci = 0; ci < 4; ++ci) {
            double fx = csg[ci][0] * (bw / 2.0 - 0.05);
            double fy = csg[ci][1] * (bh / 2.0 - 0.05);
            double bx = csg[ci][0] * (bkw / 2.0 - 0.02);
            double by = csg[ci][1] * (bkh / 2.0 - 0.02);
            for (int e = 1; e < 11; ++e) {
                double f = double(e) / 11.0;
                push(fx + (bx - fx) * f, fy + (by - fy) * f, -0.13 + (-depth + 0.13) * f, t, 1, 0.0, 1.0);
            }
        }

        if (variant == 0) {
            if (R.next() < 0.7) {
                double ax = 0.42 + R.next() * 0.12;
                double ay = 0.5 + R.next() * 0.15;
                double az = -depth * 0.42;
                for (int a = 0; a < 2; ++a) {
                    double sgn = a == 0 ? -1.0 : 1.0;
                    double lean = sgn * ax * (a == 0 ? 1.0 : (0.75 + R.next() * 0.3));
                    for (int e2 = 0; e2 < 15; ++e2) {
                        double f2 = double(e2) / 14.0;
                        push(sgn * 0.04 + lean * f2, bh / 2.0 + 0.02 + ay * f2, az, t, 1, 0.0, 2.0);
                    }
                }
                for (int d2 = 0; d2 < 9; ++d2) {
                    double an = kPi * double(d2) / 8.0;
                    push(std::cos(an) * 0.11, bh / 2.0 + std::sin(an) * 0.06, az, t, 1, 0.0, 2.0);
                }
            }
        } else if (variant == 1) {
            const double knobs[2][3] = {{0.56, 0.22, 0.085}, {0.56, -0.02, 0.065}};
            for (int kk = 0; kk < 2; ++kk) {
                for (int s2 = 0; s2 < 16; ++s2) {
                    double a2 = double(s2) / 16.0 * 2.0 * kPi;
                    push(knobs[kk][0] + std::cos(a2) * knobs[kk][2],
                         knobs[kk][1] + std::sin(a2) * knobs[kk][2], 0.04, t, 1, 0.0, 0.0);
                }
            }
            for (int gl = 0; gl < 4; ++gl) {
                for (int s3 = 0; s3 < 8; ++s3) {
                    push(0.44 + s3 * 0.034, -0.2 - gl * 0.055, 0.035, t, 1, 0.0, 2.0);
                }
            }
        } else {
            for (int s4 = 0; s4 < 22; ++s4) {
                double a3 = kPi * double(s4) / 21.0;
                push(std::cos(a3) * 0.4, bh / 2.0 + 0.03 + std::sin(a3) * 0.2, -depth * 0.45, t, 1, 0.0, 2.0);
            }
        }
    }

    Rng RD(uint32_t(seed * 131 + 5));
    int dust = int(std::floor(900.0 + n * 14.0 + 0.5));
    for (int i = 0; i < dust; ++i) {
        double th = RD.next() * 2.0 * kPi;
        double ph = std::acos(2.0 * RD.next() - 1.0);
        double rr = 2.0 + std::pow(RD.next(), 0.6) * 11.0;
        double x = std::sin(ph) * std::cos(th) * rr * 1.4;
        double y = std::cos(ph) * rr * 0.75;
        double z = std::sin(ph) * std::sin(th) * rr;
        out.push_back(float(x));
        out.push_back(float(y));
        out.push_back(float(z));
        out.push_back(-1.0f);
        out.push_back(2.0f);
        out.push_back(0.0f);
        out.push_back(0.0f);
        out.push_back(float(RD.next()));
    }

    geo.data.swap(out);
    geo.count = int(geo.data.size() / kStride);
    return geo;
}

TvWallLayout TvWallScene::computeLayout(int count, double aspect, int seed)
{
    TvWallLayout layout;
    Rng R(uint32_t(seed * 31 + 4 * 101)); // "wall".length is 4
    const int n = count;
    const double rc = 13.0;
    int cols = std::max(2, int(std::floor(std::sqrt(n * aspect * 1.22 / 1.55) + 0.5)));
    int rows = (n + cols - 1) / cols;
    for (int i = 0; i < n; ++i) {
        int r = i / cols;
        int c = i % cols;
        int inRow = (r == rows - 1) ? (n - r * cols) : cols;
        double x = (c - (inRow - 1) / 2.0) * 1.55 + (R.next() - 0.5) * 0.18;
        double y = ((rows - 1) / 2.0 - r) * 1.22 + (R.next() - 0.5) * 0.08;
        double a = x / rc;
        double z = (1.0 - std::cos(a)) * rc + (R.next() - 0.5) * 0.35;
        layout.pos.push_back(v3(std::sin(a) * rc, y, z));
        double nx = -std::sin(a) + (R.next() - 0.5) * 0.12;
        double ny = (R.next() - 0.5) * 0.06;
        double nz = std::cos(a);
        V3 nn = norm3(v3(nx, ny, nz));
        double roll = (R.next() - 0.5) * 0.07;
        layout.quat.push_back(lookQuat(nn, roll));
        layout.scale.push_back(0.84 + R.next() * 0.24);
    }
    double hw = cols * 1.55 / 2.0;
    double hh = rows * 1.22 / 2.0;
    layout.camDist = std::min(hh / kTanHalf, hw / (kTanHalf * aspect)) * 0.98 + 1.0;
    layout.formR = std::max(hw, hh);
    layout.restPitch = 0.0;
    return layout;
}

double TvWallScene::random01()
{
    std::uniform_real_distribution<double> d(0.0, 1.0);
    return d(m_random);
}

int TvWallScene::pickChannel(double& r)
{
    static const int poolCh[3] = {1, 3, 4};
    static const double poolW[3] = {0.17, 0.19, 0.13};
    double total = poolW[0] + poolW[1] + poolW[2];
    double x = r * total;
    double acc = 0.0;
    for (int i = 0; i < 3; ++i) {
        acc += poolW[i];
        if (x <= acc)
            return poolCh[i];
    }
    return poolCh[0];
}

void TvWallScene::rebuild()
{
    std::vector<Tv> prev = m_tvs;
    m_tvs.assign(size_t(m_tvCount), Tv());
    for (int i = 0; i < m_tvCount; ++i) {
        if (i < int(prev.size())) {
            m_tvs[size_t(i)] = prev[size_t(i)];
            continue;
        }
        Tv& t = m_tvs[size_t(i)];
        Rng R(uint32_t(kSeed * 7 + 3 + i * 104729));
        double rv = R.next();
        t.ch = pickChannel(rv);
        t.seed = R.next();
        t.power = 0.0;
        t.powerStart = m_time + 0.15 + R.next() * (prev.empty() ? 1.3 : 0.5);
        t.tune = 0.0;
        t.hover = 0.0;
        t.pendingCh = -1;
        t.pendingAt = 0.0;
        t.isNew = !prev.empty();
    }
    m_texData.assign(size_t(m_tvCount) * 16, 0.0f);
    applyLayout(prev.empty());
}

void TvWallScene::applyLayout(bool instant)
{
    m_layout = computeLayout(m_tvCount, m_aspect, kSeed);
    Rng R(uint32_t(kSeed + 99));
    for (int i = 0; i < m_tvCount; ++i) {
        Tv& t = m_tvs[size_t(i)];
        t.toPos = m_layout.pos[size_t(i)];
        t.toQuat = m_layout.quat[size_t(i)];
        t.toScale = m_layout.scale[size_t(i)];
        if (instant || t.isNew) {
            t.pos = t.toPos;
            t.quat = t.toQuat;
            t.scale = t.toScale;
            t.tStart = -1.0;
            t.isNew = false;
        } else {
            t.fromPos = t.pos;
            t.fromQuat = t.quat;
            t.fromScale = t.scale;
            t.tStart = m_time + R.next() * 0.45;
            t.tDur = 1.25;
        }
    }
    m_ctl.vyaw = 0.0;
}

void TvWallScene::applyLayoutQuick()
{
    m_layout = computeLayout(m_tvCount, m_aspect, kSeed);
    for (int i = 0; i < m_tvCount; ++i) {
        Tv& t = m_tvs[size_t(i)];
        t.toPos = m_layout.pos[size_t(i)];
        t.toQuat = m_layout.quat[size_t(i)];
        t.toScale = m_layout.scale[size_t(i)];
        if (!m_animate) {
            t.pos = t.toPos;
            t.quat = t.toQuat;
            t.scale = t.toScale;
            t.tStart = -1.0;
        } else {
            t.fromPos = t.pos;
            t.fromQuat = t.quat;
            t.fromScale = t.scale;
            t.tStart = m_time;
            t.tDur = 0.5;
        }
    }
    m_ctl.vyaw = 0.0;
}

void TvWallScene::assignChannels(bool staggered)
{
    Rng R(uint32_t(std::floor(random01() * 1e9)));
    for (int i = 0; i < m_tvCount; ++i) {
        Tv& t = m_tvs[size_t(i)];
        double rv = R.next();
        t.pendingCh = pickChannel(rv);
        t.pendingAt = m_time + (staggered ? R.next() * 0.7 : 0.0);
    }
}

void TvWallScene::initialize(bool animate, double logicalWidth, double logicalHeight)
{
    m_animate = animate;
    m_logicalWidth = logicalWidth;
    m_logicalHeight = logicalHeight;
    m_aspect = logicalWidth / logicalHeight;
    m_time = 0.0;
    m_snapCur = 1.0;
    m_ctl = Control();

    TvWallGeometry geo = buildGeometry(kCount, kGridWidth, kGridHeight, kSeed);
    m_points = geo.data;
    m_vertCount = geo.count;
    m_gridWidth = geo.gridWidth;
    m_gridHeight = geo.gridHeight;
    m_cell[0] = 1.0 / m_gridWidth;
    m_cell[1] = 1.0 / m_gridHeight;
    m_dotScreen = 0.92 / m_gridWidth;

    rebuild();
    m_ctl.camD = m_layout.camDist * 1.25;
    m_ctl.pitch = m_layout.restPitch;
    persp(m_proj, m_aspect, 0.1, 200.0);
    m_initialized = true;
    m_firstSize = true;
    update(0.0);
}

void TvWallScene::setAnimate(bool animate)
{
    if (m_animate == animate)
        return;
    m_animate = animate;
    if (!m_initialized)
        return;
    if (!m_animate) {
        for (int i = 0; i < m_tvCount; ++i) {
            Tv& t = m_tvs[size_t(i)];
            t.pos = t.toPos;
            t.quat = t.toQuat;
            t.scale = t.toScale;
            t.tStart = -1.0;
            t.power = 1.0;
            t.powerStart = -1.0;
            t.tune = 0.0;
            t.hover = 0.0;
        }
    }
    update(0.0);
}

void TvWallScene::setLogicalSize(double width, double height)
{
    if (!m_initialized) {
        initialize(m_animate, width, height);
        return;
    }
    if (width <= 0.0 || height <= 0.0)
        return;
    double aspect = width / height;
    double oldAspect = m_aspect;
    m_logicalWidth = width;
    m_logicalHeight = height;
    m_aspect = aspect;
    persp(m_proj, aspect, 0.1, 200.0);
    if (m_firstSize) {
        m_firstSize = false;
        applyLayout(true);
        m_ctl.camD = m_layout.camDist * 1.25;
        m_ctl.pitch = m_layout.restPitch;
        return;
    }
    if (std::fabs(oldAspect - aspect) > 0.02) {
        applyLayoutQuick();
    } else {
        m_layout.camDist = computeLayout(m_tvCount, aspect, kSeed).camDist;
    }
}

void TvWallScene::pointerMove(double x, double y)
{
    if (m_logicalWidth <= 0.0 || m_logicalHeight <= 0.0)
        return;
    double nx = (x / m_logicalWidth) * 2.0 - 1.0;
    double ny = -((y / m_logicalHeight) * 2.0 - 1.0);
    m_ctl.mouseT[0] = nx;
    m_ctl.mouseT[1] = ny;
    if (!m_ctl.hasPointer) {
        m_ctl.mouse[0] = nx;
        m_ctl.mouse[1] = ny;
    }
    m_ctl.hasPointer = true;
    m_ctl.hover = pickHover();
}

void TvWallScene::pointerLeave()
{
    m_ctl.hasPointer = false;
    m_ctl.hover = -1;
}

void TvWallScene::pointerDown()
{
    m_ctl.dragging = true;
    m_ctl.vyaw = 0.0;
    m_ctl.vpitch = 0.0;
}

void TvWallScene::pointerUp()
{
    m_ctl.dragging = false;
}

void TvWallScene::click()
{
    m_ctl.dragging = false;
    if (m_ctl.hover < 0 || m_ctl.hover >= m_tvCount)
        return;
    Tv& t = m_tvs[size_t(m_ctl.hover)];
    int next = (t.ch + 1 + int(std::floor(random01() * 5.0))) % 6;
    if (next == t.ch)
        next = (next + 1) % 6;
    t.pendingCh = next;
    t.pendingAt = m_time + 0.12;
    t.tune = 1.0;
    m_ctl.vyaw = 0.0;
    m_ctl.vpitch = 0.0;
    if (!m_animate) {
        t.ch = next;
        t.pendingCh = -1;
        t.tune = 0.0;
    }
}

void TvWallScene::buildView()
{
    M4 tmp;
    transZ(m_view, -m_ctl.camD);
    rotX(tmp, m_ctl.tiltX);
    mul(m_view, m_view, tmp);
    rotY(tmp, m_ctl.tiltY);
    mul(m_view, m_view, tmp);
    rotX(tmp, m_ctl.pitch);
    mul(m_view, m_view, tmp);
    rotY(tmp, m_ctl.yaw);
    mul(m_view, m_view, tmp);
}

int TvWallScene::pickHover() const
{
    if (!m_ctl.hasPointer || m_ctl.dragging)
        return -1;
    double f = 1.0 / kTanHalf;
    double aspect = m_aspect;
    int best = -1;
    double bestZ = 1e9;
    const M4& view = m_view;
    for (int i = 0; i < m_tvCount; ++i) {
        double bx = m_tvsPos[size_t(i) * 3];
        double by = m_tvsPos[size_t(i) * 3 + 1];
        double bz = m_tvsPos[size_t(i) * 3 + 2];
        double vx = view[0] * bx + view[4] * by + view[8] * bz + view[12];
        double vy = view[1] * bx + view[5] * by + view[9] * bz + view[13];
        double vz = -(view[2] * bx + view[6] * by + view[10] * bz + view[14]);
        if (vz <= 0.5)
            continue;
        V3 n = qrot(m_tvs[size_t(i)].quat, v3(0.0, 0.0, 1.0));
        double nx = view[0] * n[0] + view[4] * n[1] + view[8] * n[2];
        double ny = view[1] * n[0] + view[5] * n[1] + view[9] * n[2];
        double nz = view[2] * n[0] + view[6] * n[1] + view[10] * n[2];
        double facing = (-vx * nx - vy * ny + vz * nz) / std::hypot(vx, vy, vz);
        if (facing <= 0.25)
            continue;
        double sx = (f / aspect) * vx / vz;
        double sy = f * vy / vz;
        double rad = 0.5 * m_tvs[size_t(i)].scale * f / vz;
        double ddx = (sx - m_ctl.mouseT[0]) * aspect;
        double ddy = sy - m_ctl.mouseT[1];
        if (std::fabs(ddx) < rad * 1.15 && std::fabs(ddy) < rad * 0.9 && vz < bestZ) {
            bestZ = vz;
            best = i;
        }
    }
    return best;
}

void TvWallScene::updateStill()
{
    m_time = 0.0;
    m_ctl.yaw = 0.0;
    m_ctl.pitch = m_layout.restPitch;
    m_ctl.vyaw = 0.0;
    m_ctl.vpitch = 0.0;
    m_ctl.camD = m_layout.camDist;
    m_ctl.fieldAmt = 0.0;
    m_ctl.tiltX = 0.0;
    m_ctl.tiltY = 0.0;
    m_ctl.mouse[0] = 0.0;
    m_ctl.mouse[1] = 0.0;
    m_tvsPos.resize(size_t(m_tvCount) * 3);
    for (int i = 0; i < m_tvCount; ++i) {
        Tv& t = m_tvs[size_t(i)];
        t.pos = t.toPos;
        t.quat = t.toQuat;
        t.scale = t.toScale;
        t.tStart = -1.0;
        t.power = 1.0;
        t.powerStart = -1.0;
        t.tune = 0.0;
        t.hover = 0.0;
        if (t.pendingCh >= 0) {
            t.ch = t.pendingCh;
            t.pendingCh = -1;
        }
        m_tvsPos[size_t(i) * 3] = t.pos[0];
        m_tvsPos[size_t(i) * 3 + 1] = t.pos[1];
        m_tvsPos[size_t(i) * 3 + 2] = t.pos[2];
    }
    buildView();
    m_ctl.hover = m_ctl.hasPointer ? pickHover() : -1;
}

void TvWallScene::update(double dt)
{
    if (!m_initialized)
        return;
    if (!m_animate) {
        updateStill();
        return;
    }
    if (dt < 0.0)
        dt = 0.0;
    m_time += dt;
    m_snapCur = damp(m_snapCur, 1.0, 7.0, dt);
    const double spin = 0.04;
    if (!m_ctl.dragging) {
        m_ctl.yaw += m_ctl.vyaw * dt;
        m_ctl.pitch += m_ctl.vpitch * dt;
        m_ctl.vyaw *= std::exp(-dt * 2.6);
        m_ctl.vpitch *= std::exp(-dt * 4.0);
        m_ctl.yaw = damp(m_ctl.yaw, std::sin(m_time * 0.12) * 0.07 * spin, 2.2, dt);
        m_ctl.pitch = damp(m_ctl.pitch,
                           m_layout.restPitch + std::sin(m_time * 0.09 + 1.0) * 0.025 * spin, 2.2, dt);
    }
    m_ctl.pitch = std::max(-1.1, std::min(1.1, m_ctl.pitch));
    m_ctl.camD = damp(m_ctl.camD, m_layout.camDist, 2.6, dt);
    m_ctl.fieldAmt = damp(m_ctl.fieldAmt, m_ctl.hasPointer ? 1.0 : 0.0, m_ctl.hasPointer ? 4.0 : 2.0, dt);
    m_ctl.mouse[0] = damp(m_ctl.mouse[0], m_ctl.mouseT[0], 14.0, dt);
    m_ctl.mouse[1] = damp(m_ctl.mouse[1], m_ctl.mouseT[1], 14.0, dt);
    double px = m_ctl.hasPointer ? m_ctl.mouseT[0] : 0.0;
    double py = m_ctl.hasPointer ? m_ctl.mouseT[1] : 0.0;
    m_ctl.tiltY = damp(m_ctl.tiltY, px * 0.045, 3.0, dt);
    m_ctl.tiltX = damp(m_ctl.tiltX, -py * 0.03, 3.0, dt);

    buildView();

    double f = 1.0 / kTanHalf;
    int best = -1;
    double bestZ = 1e9;
    const M4& view = m_view;
    m_tvsPos.resize(size_t(m_tvCount) * 3);
    for (int i = 0; i < m_tvCount; ++i) {
        Tv& t = m_tvs[size_t(i)];
        if (t.tStart >= 0.0) {
            double e = (m_time - t.tStart) / t.tDur;
            if (e >= 0.0) {
                double ee = easeInOut(std::min(1.0, e));
                for (int a = 0; a < 3; ++a)
                    t.pos[a] = t.fromPos[a] + (t.toPos[a] - t.fromPos[a]) * ee;
                slerp(t.quat, t.fromQuat, t.toQuat, ee);
                t.scale = t.fromScale + (t.toScale - t.fromScale) * ee;
                if (e >= 1.0)
                    t.tStart = -1.0;
            }
        }
        if (t.powerStart >= 0.0 && m_time >= t.powerStart) {
            t.power = std::min(1.0, (m_time - t.powerStart) / 0.6);
            if (t.power >= 1.0)
                t.powerStart = -1.0;
        }
        if (t.pendingCh >= 0 && m_time >= t.pendingAt) {
            t.ch = t.pendingCh;
            t.pendingCh = -1;
            t.tune = std::max(t.tune, 0.9);
        }
        t.tune = std::max(0.0, t.tune - dt * 2.4);
        double bx = t.pos[0], by = t.pos[1], bz = t.pos[2];
        m_tvsPos[size_t(i) * 3] = bx;
        m_tvsPos[size_t(i) * 3 + 1] = by;
        m_tvsPos[size_t(i) * 3 + 2] = bz;

        if (m_ctl.hasPointer && !m_ctl.dragging) {
            double vx = view[0] * bx + view[4] * by + view[8] * bz + view[12];
            double vy = view[1] * bx + view[5] * by + view[9] * bz + view[13];
            double vz = -(view[2] * bx + view[6] * by + view[10] * bz + view[14]);
            if (vz > 0.5) {
                V3 n = qrot(t.quat, v3(0.0, 0.0, 1.0));
                double nx = view[0] * n[0] + view[4] * n[1] + view[8] * n[2];
                double ny = view[1] * n[0] + view[5] * n[1] + view[9] * n[2];
                double nz = view[2] * n[0] + view[6] * n[1] + view[10] * n[2];
                double facing = (-vx * nx - vy * ny + vz * nz) / std::hypot(vx, vy, vz);
                if (facing > 0.25) {
                    double sx = (f / m_aspect) * vx / vz;
                    double sy = f * vy / vz;
                    double rad = 0.5 * t.scale * f / vz;
                    double ddx = (sx - m_ctl.mouseT[0]) * m_aspect;
                    double ddy = sy - m_ctl.mouseT[1];
                    if (std::fabs(ddx) < rad * 1.15 && std::fabs(ddy) < rad * 0.9 && vz < bestZ) {
                        bestZ = vz;
                        best = i;
                    }
                }
            }
        }
    }
    if (!m_ctl.dragging)
        m_ctl.hover = best;
    for (int j = 0; j < m_tvCount; ++j) {
        Tv& t = m_tvs[size_t(j)];
        t.hover = damp(t.hover, j == m_ctl.hover ? 1.0 : 0.0, j == m_ctl.hover ? 9.0 : 5.0, dt);
    }
}

void TvWallScene::upload()
{
    if (m_texData.size() != size_t(m_tvCount) * 16)
        m_texData.assign(size_t(m_tvCount) * 16, 0.0f);
    const int row = m_tvCount * 4;
    float* d = m_texData.data();
    for (int i = 0; i < m_tvCount; ++i) {
        const Tv& t = m_tvs[size_t(i)];
        int o = i * 4;
        d[o] = float(m_tvsPos[size_t(i) * 3]);
        d[o + 1] = float(m_tvsPos[size_t(i) * 3 + 1]);
        d[o + 2] = float(m_tvsPos[size_t(i) * 3 + 2]);
        d[o + 3] = float(t.scale);
        d[row + o] = float(t.quat[0]);
        d[row + o + 1] = float(t.quat[1]);
        d[row + o + 2] = float(t.quat[2]);
        d[row + o + 3] = float(t.quat[3]);
        d[row * 2 + o] = float(t.ch);
        d[row * 2 + o + 1] = float(t.hover);
        d[row * 2 + o + 2] = float(t.seed);
        d[row * 2 + o + 3] = float(t.power);
        d[row * 3 + o] = float(t.tune);
    }
}

double TvWallScene::nearPlane() const
{
    return std::max(0.5, m_ctl.camD - m_layout.formR);
}

double TvWallScene::depth() const
{
    return m_layout.formR * 2.2 + 2.0;
}

double TvWallScene::fieldAmount() const
{
    return 0.12 * m_ctl.fieldAmt;
}

double TvWallScene::pointerAmount() const
{
    return m_ctl.fieldAmt;
}

std::vector<int> TvWallScene::channels() const
{
    std::vector<int> out;
    out.reserve(size_t(m_tvCount));
    for (int i = 0; i < m_tvCount; ++i)
        out.push_back(m_tvs[size_t(i)].ch);
    return out;
}

std::vector<std::array<double, 2>> TvWallScene::setCenters(double logicalWidth, double logicalHeight) const
{
    std::vector<std::array<double, 2>> out;
    out.reserve(size_t(m_tvCount));
    double f = 1.0 / kTanHalf;
    const M4& view = m_view;
    for (int i = 0; i < m_tvCount; ++i) {
        double bx, by, bz;
        if (m_tvsPos.size() >= size_t(i + 1) * 3) {
            bx = m_tvsPos[size_t(i) * 3];
            by = m_tvsPos[size_t(i) * 3 + 1];
            bz = m_tvsPos[size_t(i) * 3 + 2];
        } else {
            bx = m_tvs[size_t(i)].pos[0];
            by = m_tvs[size_t(i)].pos[1];
            bz = m_tvs[size_t(i)].pos[2];
        }
        double vx = view[0] * bx + view[4] * by + view[8] * bz + view[12];
        double vy = view[1] * bx + view[5] * by + view[9] * bz + view[13];
        double vz = -(view[2] * bx + view[6] * by + view[10] * bz + view[14]);
        if (vz <= 0.0001) {
            std::array<double, 2> c = {{0.0, 0.0}};
            out.push_back(c);
            continue;
        }
        double sx = (f / m_aspect) * vx / vz;
        double sy = f * vy / vz;
        std::array<double, 2> c = {{(sx * 0.5 + 0.5) * logicalWidth, (1.0 - (sy * 0.5 + 0.5)) * logicalHeight}};
        out.push_back(c);
    }
    return out;
}

} // namespace seathub
