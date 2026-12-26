#include "core/geometry.hpp"

#include <algorithm>

namespace floppa::gui {
namespace {

constexpr int kMargin = 32;
constexpr int kFloorWidth = 560;
constexpr int kFloorHeight = 420;

}

WindowFit fit_window(WindowSize wanted, WindowSize work_area, WindowSize preferred_minimum) {
    WindowFit fit;
    const int usable_w = std::max(kFloorWidth, work_area.w - kMargin);
    const int usable_h = std::max(kFloorHeight, work_area.h - kMargin);
    fit.minimum.w = std::clamp(preferred_minimum.w, kFloorWidth, usable_w);
    fit.minimum.h = std::clamp(preferred_minimum.h, kFloorHeight, usable_h);
    fit.size.w = std::clamp(wanted.w, fit.minimum.w, usable_w);
    fit.size.h = std::clamp(wanted.h, fit.minimum.h, usable_h);
    return fit;
}

}
