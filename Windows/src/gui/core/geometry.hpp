#pragma once

namespace floppa::gui {

struct WindowSize {
    int w = 0;
    int h = 0;
};

struct WindowFit {
    WindowSize size;
    WindowSize minimum;
};

WindowFit fit_window(WindowSize wanted, WindowSize work_area, WindowSize preferred_minimum);

}
