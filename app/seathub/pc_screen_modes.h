// The sizes and rates of the rented PC's image r31 (2027-01-02, ADR-0246). A new image changes
// this file.

#pragma once

#include <QList>

namespace PcScreenModes {

struct Mode {
    int width;
    int height;
    int fps;
};

struct Size {
    int width;
    int height;
    const char* group;
    QList<int> rates; // ascending
};

// In the order the resolution list shows them. Too heavy to stream, so not offered: 3440x1440 at
// 240 and 244, 3840x1600 from 200, 3840x2160 from 144, 5120x1440 from 165.
inline const QList<Size>& sizes()
{
    static const char* const standard = "Standard screens (16:9)";
    static const char* const taller = "Taller screens (16:10)";
    static const char* const wide = "Wide screens";
    static const QList<Size> table = {
        { 1280, 720, standard, { 60, 75, 120, 144, 165, 200, 240 } },
        { 1600, 900, standard, { 60, 75 } },
        { 1920, 1080, standard, { 60, 75, 90, 100, 120, 144, 165, 200, 240, 244 } },
        { 2560, 1440, standard, { 60, 75, 90, 100, 120, 144, 165, 200, 240, 244 } },
        { 3840, 2160, standard, { 60, 75, 90, 120 } },
        { 1920, 1200, taller, { 60, 75, 120, 144, 165 } },
        { 2560, 1600, taller, { 60, 75, 90, 120, 144, 165, 200, 240 } },
        { 2560, 1080, wide, { 60, 75, 120, 144 } },
        { 3440, 1440, wide, { 60, 75, 120, 144, 165, 200 } },
        { 3840, 1600, wide, { 60, 75, 120, 144 } },
        { 5120, 1440, wide, { 60, 75, 120, 144 } },
    };
    return table;
}

// Empty for a size that is not in the table.
inline QList<int> ratesFor(int width, int height)
{
    for (const Size& size : sizes()) {
        if (size.width == width && size.height == height) {
            return size.rates;
        }
    }
    return {};
}

// H.264 cannot carry a picture larger than this on either side.
inline bool aboveH264Limit(int width, int height)
{
    return width > 4096 || height > 4096;
}

// The pair to ask for when `wanted` is chosen. The size itself when the table has it; else the
// largest one of the same shape that is not wider and not higher; else 1920x1080. Then the rate
// itself, else the highest offered below it, else 60.
inline Mode nearestMode(const Mode& wanted, bool h264)
{
    const Size* best = nullptr;
    for (const Size& size : sizes()) {
        if ((h264 && aboveH264Limit(size.width, size.height)) || size.width > wanted.width
            || size.height > wanted.height) {
            continue;
        }
        if (size.width == wanted.width && size.height == wanted.height) {
            best = &size;
            break;
        }
        const double difference = double(size.width) / size.height
            - double(wanted.width) / wanted.height;
        if (qAbs(difference) < 0.05
            && (!best || size.width * size.height > best->width * best->height)) {
            best = &size;
        }
    }

    Mode mode = { best ? best->width : 1920, best ? best->height : 1080, 60 };
    for (int rate : ratesFor(mode.width, mode.height)) {
        if (rate <= wanted.fps) {
            mode.fps = rate;
        }
    }
    return mode;
}

} // namespace PcScreenModes
