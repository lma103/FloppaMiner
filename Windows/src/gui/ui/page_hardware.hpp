#pragma once

#include <array>

#include "ui/app.hpp"

namespace floppa::gui::ui {

class HardwarePage : public ScrollPage {
public:
    HardwarePage(App& app, UiHost& host);
    void refresh();

private:
    TextLabel* kv(Card* card, const std::string& key, const std::string& tip = {});

    App& app_;
    UiHost& host_;

    Card* engine_card_ = nullptr;
    TextLabel* engine_path_ = nullptr;
    TextLabel* engine_status_ = nullptr;
    TextLabel* engine_build_ = nullptr;
    FlatButton* redetect_ = nullptr;

    Card* cpu_card_ = nullptr;
    TextLabel* cpu_brand_ = nullptr;
    TextLabel* cpu_cores_ = nullptr;
    TextLabel* cpu_features_ = nullptr;
    TextLabel* cpu_cache_ = nullptr;

    Card* gpu_card_ = nullptr;
    std::array<TextLabel*, 8> gpu_rows_{};
    TextLabel* gpu_empty_ = nullptr;
    size_t gpu_empty_row_ = 0;
    std::array<size_t, 8> gpu_row_index_{};

    Card* algo_card_ = nullptr;
    std::array<TextLabel*, 10> algo_rows_{};
    std::array<size_t, 10> algo_row_index_{};

    Card* notes_card_ = nullptr;
    std::array<TextLabel*, 4> note_rows_{};
    std::array<size_t, 4> note_row_index_{};
};

}
