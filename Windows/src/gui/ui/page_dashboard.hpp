#pragma once

#include <array>
#include <vector>

#include "ui/app.hpp"

namespace floppa::gui::ui {

class DashboardPage : public ScrollPage {
public:
    DashboardPage(App& app, UiHost& host);
    void refresh(const MiningData& data, const MiningStatus& status);
    void apply_mode();

private:
    struct SessionPanel {
        Card* card = nullptr;
        TextLabel* pool = nullptr;
        TextLabel* connection = nullptr;
        TextLabel* latency = nullptr;
        TextLabel* difficulty = nullptr;
        TextLabel* job = nullptr;
        TextLabel* reconnects = nullptr;
        TextLabel* last_share = nullptr;
        TextLabel* worker = nullptr;
    };
    struct DeviceRow {
        size_t row = 0;
        TextLabel* name = nullptr;
        TextLabel* state = nullptr;
        TextLabel* rate = nullptr;
        TextLabel* temp = nullptr;
        TextLabel* power = nullptr;
        TextLabel* fan = nullptr;
    };

    TextLabel* kv_row(Card* card, const std::string& key, const std::string& tip);
    void update_panel(SessionPanel& panel, const SessionStat* session, const std::string& title, bool first);
    void update_hardware(const MiningData& data, const MiningStatus& status);
    void update_devices(const MiningData& data);
    void update_problems(const MiningData& data);
    void apply_details();

    App& app_;
    UiHost& host_;

    Card* hero_ = nullptr;
    TextLabel* hero_title_ = nullptr;
    TextLabel* hero_sub_ = nullptr;
    FlatButton* details_button_ = nullptr;
    bool details_shown_ = false;
    std::vector<Fl_Widget*> detail_items_;
    StatCard* conn_card_ = nullptr;
    StatCard* submitted_card_ = nullptr;

    StatCard* rate_card_ = nullptr;
    StatCard* avg_card_ = nullptr;
    StatCard* peak_card_ = nullptr;
    StatCard* uptime_card_ = nullptr;
    StatCard* accepted_card_ = nullptr;
    StatCard* rejected_card_ = nullptr;
    StatCard* stale_card_ = nullptr;
    StatCard* last_share_card_ = nullptr;

    Card* chart_card_ = nullptr;
    LineChart* chart_a_ = nullptr;
    LineChart* chart_b_ = nullptr;
    size_t chart_b_row_ = 0;

    std::array<SessionPanel, 2> panels_;
    CardRow* panel_row_ = nullptr;

    Card* hardware_card_ = nullptr;
    TextLabel* hw_cpu_ = nullptr;
    TextLabel* hw_miner_cpu_ = nullptr;
    TextLabel* hw_miner_ram_ = nullptr;
    TextLabel* hw_gpu_use_ = nullptr;
    TextLabel* hw_gpu_mem_ = nullptr;
    TextLabel* hw_cpu_temp_ = nullptr;
    TextLabel* hw_gpu_temp_ = nullptr;
    TextLabel* hw_power_ = nullptr;
    TextLabel* hw_fan_ = nullptr;
    TextLabel* hw_gpu_clock_ = nullptr;
    TextLabel* hw_cpu_threads_ = nullptr;
    TextLabel* hw_cpu_power_ = nullptr;
    Card* sensors_card_ = nullptr;
    TextLabel* sensors_note_ = nullptr;
    TextLabel* sensors_gpu_ = nullptr;
    TextLabel* sensors_cpu_ = nullptr;
    size_t sensors_note_row_ = 0;
    size_t sensors_gpu_row_ = 0;
    size_t sensors_cpu_row_ = 0;
    int sensors_state_ = -1;

    Card* devices_card_ = nullptr;
    std::array<DeviceRow, 6> device_rows_;

    Card* problems_card_ = nullptr;
    std::array<TextLabel*, 5> problem_labels_{};

    bool last_running_ = false;
    int last_session_count_ = -1;
    int last_device_count_ = -1;
};

}
