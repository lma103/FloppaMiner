#pragma once

#include <FL/Fl_Check_Button.H>
#include <FL/Fl_Choice.H>
#include <FL/Fl_Hold_Browser.H>
#include <FL/Fl_Input.H>
#include <FL/Fl_Multiline_Output.H>
#include <FL/Fl_Secret_Input.H>
#include <FL/Fl_Slider.H>

#include <array>
#include <functional>
#include <memory>

#include "ui/app.hpp"

namespace floppa::gui::ui {

class PoolEditor {
public:
    PoolEditor(std::function<std::vector<std::string>&()> accessor, std::function<void()> changed);

    void add_to(Card& card);
    void load();
    void set_enabled(bool enabled);

    Fl_Hold_Browser* list = nullptr;
    Fl_Input* input = nullptr;
    FlatButton* add = nullptr;
    FlatButton* remove = nullptr;
    FlatButton* up = nullptr;
    FlatButton* down = nullptr;

private:
    std::function<std::vector<std::string>&()> accessor_;
    std::function<void()> changed_;
};

class MiningPage : public ScrollPage {
public:
    MiningPage(App& app, UiHost& host);

    void load_from_config();
    void refresh_state();
    void apply_ui_mode();
    void note_hardware_changed();
    void show_problems();

private:
    using Handler = std::function<void(Fl_Widget*)>;

    void on(Fl_Widget* widget, Handler handler, bool live = true);
    void edited();
    void relayout_all();

    void build_header();
    void build_advanced();
    void build_command();

    void fill_algo_choice(Fl_Choice* choice, bool cpu_side);
    void fill_preset_choice(Fl_Choice* choice, const std::string& algo);
    void update_wallet_notes();
    void update_validation();
    void update_intensity_label();
    void update_command_preview();
    void choose_file(Fl_Input* target, const char* title);
    static void set_choice_by_text(Fl_Choice* choice, const std::string& text);

    App& app_;
    UiHost& host_;
    std::vector<std::unique_ptr<std::pair<MiningPage*, Handler>>> handlers_;
    bool loading_ = false;
    bool touched_ = false;

    Card* issues_card_ = nullptr;
    std::array<TextLabel*, 4> issue_labels_{};
    TextLabel* running_note_ = nullptr;

    Card* a_devices_ = nullptr;
    SegmentedToggle* a_mode_ = nullptr;
    Fl_Choice* a_algo_ = nullptr;
    Fl_Choice* a_preset_ = nullptr;
    Fl_Choice* a_backend_ = nullptr;
    Fl_Input* a_gpu_devices_ = nullptr;
    Fl_Slider* a_intensity_ = nullptr;
    TextLabel* a_intensity_text_ = nullptr;
    size_t ar_backend_ = 0, ar_gpu_devices_ = 0, ar_intensity_ = 0;

    Card* a_pools_ = nullptr;
    std::unique_ptr<PoolEditor> pool_editor_;
    FlatButton* a_pool_defaults_ = nullptr;

    Card* a_account_ = nullptr;
    Fl_Input* a_wallet_ = nullptr;
    TextLabel* a_wallet_status_ = nullptr;
    Fl_Input* a_worker_ = nullptr;
    Fl_Secret_Input* a_password_ = nullptr;
    Fl_Choice* a_login_style_ = nullptr;
    Fl_Check_Button* a_save_password_ = nullptr;

    Card* a_second_ = nullptr;
    Fl_Choice* a2_algo_ = nullptr;
    Fl_Choice* a2_preset_ = nullptr;
    std::unique_ptr<PoolEditor> pool_editor2_;
    Fl_Input* a2_wallet_ = nullptr;
    TextLabel* a2_wallet_status_ = nullptr;
    Fl_Input* a2_worker_ = nullptr;
    Fl_Secret_Input* a2_password_ = nullptr;
    Fl_Choice* a2_login_style_ = nullptr;

    Card* a_cpu_ = nullptr;
    Fl_Input* a_cpu_threads_ = nullptr;
    Fl_Input* a_cpu_reserve_ = nullptr;
    Fl_Choice* a_cpu_mode_ = nullptr;
    Fl_Input* a_cpu_memory_ = nullptr;
    Fl_Choice* a_cpu_affinity_ = nullptr;
    Fl_Choice* a_cpu_tune_ = nullptr;

    Card* a_thermal_ = nullptr;
    Fl_Input* a_temp_edge_ = nullptr;
    Fl_Input* a_temp_hot_ = nullptr;
    Fl_Input* a_temp_mem_ = nullptr;
    Fl_Input* a_temp_margin_ = nullptr;

    Card* a_tls_ = nullptr;
    Fl_Check_Button* a_force_tls_ = nullptr;
    Fl_Input* a_cert_ = nullptr;
    Fl_Input* a_key_ = nullptr;

    Card* a_solo_ = nullptr;
    Fl_Check_Button* a_solo_enable_ = nullptr;
    Fl_Input* a_solo_url_ = nullptr;
    Fl_Check_Button* a_errorping_ = nullptr;
    Card* a_alerts_ = nullptr;

    Card* command_card_ = nullptr;
    Fl_Multiline_Output* command_output_ = nullptr;
    FlatButton* copy_masked_ = nullptr;
    FlatButton* copy_full_ = nullptr;
};

}
