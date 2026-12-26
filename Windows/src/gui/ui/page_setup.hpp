#pragma once

#include <FL/Fl_Choice.H>
#include <FL/Fl_Input.H>
#include <FL/Fl_Slider.H>
#include <FL/Fl_Text_Buffer.H>
#include <FL/Fl_Text_Display.H>

#include <array>
#include <functional>
#include <memory>

#include "core/catalog.hpp"
#include "ui/app.hpp"

namespace floppa::gui::ui {

class SetupPage : public ScrollPage {
public:
    SetupPage(App& app, UiHost& host);

    void load_from_config();
    void refresh_state();
    void refresh_live(const MiningData& data, const MiningStatus& status);
    void note_hardware_changed();
    void show_problems();
    void adopt_cpu_default();
    void apply_choice(const std::string& gpu_coin, const std::string& cpu_coin);
    bool ready(std::string* reason = nullptr) const;

private:
    using Handler = std::function<void(Fl_Widget*)>;

    struct Block {
        bool cpu_side = false;
        Card* card = nullptr;
        Fl_Choice* coin = nullptr;
        TextLabel* wallet_label = nullptr;
        Fl_Input* wallet = nullptr;
        TextLabel* wallet_status = nullptr;
        Fl_Choice* pool = nullptr;
        Fl_Input* pool_input = nullptr;
        Fl_Slider* intensity = nullptr;
        TextLabel* intensity_text = nullptr;
        size_t row_pool_input = 0;
        bool custom_pool = false;
        std::vector<const CoinInfo*> coins;
    };

    void on(Fl_Widget* widget, Handler handler, bool live = true);
    void build_block(Block& block, const std::string& tip_subject);
    void build_live();
    void edited();
    void relayout_all();

    SessionConfig& session_for(const Block& block);
    const SessionConfig& session_for(const Block& block) const;
    int& intensity_for(const Block& block);
    bool shows_block(const Block& block) const;
    bool coin_selectable(const CoinInfo& coin, bool cpu_side) const;
    std::string default_gpu_coin() const;
    void assign_coin(SessionConfig& session, const std::string& symbol);
    void fill_coin_choice(Block& block);
    void fill_pool_choice(Block& block);
    void load_block(Block& block);
    void update_block_notes(Block& block);
    void update_start();
    void sync_visibility();
    void on_mode_selected();
    void on_coin_selected(Block& block);
    void on_pool_selected(Block& block);
    void rebuild_log_text();

    App& app_;
    UiHost& host_;
    std::vector<std::unique_ptr<std::pair<SetupPage*, Handler>>> handlers_;
    bool loading_ = false;
    bool touched_ = false;

    Card* mode_card_ = nullptr;
    SegmentedToggle* mode_ = nullptr;
    TextLabel* custom_note_ = nullptr;
    size_t row_custom_note_ = 0;
    Block gpu_;
    Block cpu_;

    Card* start_card_ = nullptr;
    FlatButton* start_ = nullptr;
    TextLabel* reason_ = nullptr;

    Card* live_card_ = nullptr;
    TextLabel* live_state_ = nullptr;
    std::array<TextLabel*, 2> live_sessions_{};
    Fl_Text_Display* log_display_ = nullptr;
    Fl_Text_Buffer* log_buffer_ = nullptr;
    uint64_t log_seq_ = 0;
    size_t live_session_rows_[2] = {0, 0};
    bool live_visible_ = false;
    bool live_row_shown_[2] = {false, false};
    TextLabel* live_hw_[2] = {nullptr, nullptr};
    size_t live_hw_rows_[2] = {0, 0};
    bool live_hw_shown_[2] = {false, false};
};

}
