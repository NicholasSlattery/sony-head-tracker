// Replay a Windows Session CSV through two filter configurations.
// No device I/O and no outgoing data.
#include "sony_head_tracker/orientation.hpp"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <iostream>
#include <sstream>
using namespace sony;

struct Segment {
    double start{}, end{}, previous{}, yaw{}, max{};
    unsigned n{};
    void add(double t, double angle) {
        if (!n++)
            start = t;
        else
            yaw += std::remainder(angle - previous, 360.);
        previous = angle;
        end = t;
        max = std::max(max, std::abs(yaw));
    }
    void finish(const char *label) {
        if (end > start)
            std::cout << label << "," << start << "," << end - start << "," << n << ","
                      << yaw * 60 / (end - start) << "," << max << "\n";
        *this = {};
    }
};
int main(int argc, char **argv) {
    if (argc != 2 && argc != 3) {
        std::cerr << "Usage: replay trace.csv [--issue20]\n";
        return 1;
    }
    FilterConfig cfg;
    if (argc == 3) {
        if (std::string(argv[2]) != "--issue20")
            return 1;
        cfg.axes.sign = {1., -1., -1.};
        cfg.smoothing = .01;
    }
    OrientationFilter corrected(cfg);
    cfg.driftCorrectionPerSecond = 0;
    OrientationFilter baseline(cfg);
    std::ifstream input(argv[1]);
    std::string row;
    if (!std::getline(input, row) || !row.starts_with("seconds,x,y,z,gyroAvailable,"))
        return 2;
    unsigned lastReset = 0, lastCenters = 0, lastGap = 0;
    double previous = -1;
    Segment on, off;
    auto flush = [&] {
        on.finish("enabled");
        off.finish("disabled");
    };
    std::cout << "bias,start_seconds,duration_seconds,samples,yaw_degrees_per_minute,peak_degrees\n";
    while (std::getline(input, row)) {
        std::replace(row.begin(), row.end(), ',', ' ');
        std::istringstream fields(row);
        MotionSample sample;
        auto &v = sample.rotationVector;
        Vec3 g;
        std::string gyro;
        double t, a, b, c;
        unsigned reset, centers, gap;
        if (!(fields >> t >> v.x >> v.y >> v.z >> gyro >> g.x >> g.y >> g.z >> reset >> centers >> a >> b >>
              c >> gap) ||
            t < previous || t < 0 || t > 1e8 || reset > 255 || (gyro != "true" && gyro != "false"))
            return 2;
        if (reset != lastReset || centers != lastCenters || gap != lastGap || t - previous > .5)
            flush();
        if (centers != lastCenters) {
            corrected.recenter();
            baseline.recenter();
        }
        lastCenters = centers;
        lastReset = reset;
        lastGap = gap;
        previous = t;
        sample.receivedAt += std::chrono::duration_cast<std::chrono::steady_clock::duration>(
            std::chrono::duration<double>(t));
        if (gyro == "true")
            sample.angularVelocity = g;
        sample.resetCounter = static_cast<uint8_t>(reset);
        on.add(t, corrected.process(sample).euler.yaw);
        off.add(t, baseline.process(sample).euler.yaw);
    }
    flush();
    return previous < 0 ? 2 : 0;
}
