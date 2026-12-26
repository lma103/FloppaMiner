#pragma once

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <vector>

namespace floppa {
struct BenchmarkSummary { double median = 0, mean = 0, variance = 0; size_t samples = 0; };
inline BenchmarkSummary summarize_benchmark(std::vector<double> samples) {
    if (samples.empty()) throw std::invalid_argument("benchmark has no samples");
    BenchmarkSummary result;
    result.samples = samples.size();
    for (double x : samples) {
        if (!std::isfinite(x) || x < 0) throw std::invalid_argument("invalid benchmark sample");
        result.mean += x;
    }
    result.mean /= static_cast<double>(samples.size());
    for (double x : samples) result.variance += (x - result.mean) * (x - result.mean);
    result.variance /= static_cast<double>(samples.size());
    std::sort(samples.begin(), samples.end());
    const size_t middle = samples.size() / 2;
    result.median = (samples.size() % 2 != 0) ? samples[middle] : (samples[middle - 1] / 2 + samples[middle] / 2);
    return result;
}
inline std::string format_hashrate(double hashes_per_second) {
    if (!std::isfinite(hashes_per_second) || hashes_per_second < 0) return "unavailable";
    const char* units[] = {"H/s", "kH/s", "MH/s", "GH/s", "TH/s"};
    size_t unit = 0;
    while (hashes_per_second >= 1000 && unit < 4) { hashes_per_second /= 1000; ++unit; }
    char text[80];
    std::snprintf(text, sizeof(text), "%.2f %s", hashes_per_second, units[unit]);
    return text;
}
}
