#pragma once

#include <FL/Fl_Check_Button.H>

#include <array>
#include <atomic>
#include <mutex>
#include <thread>

#include "core/tester.hpp"
#include "ui/app.hpp"

namespace floppa::gui::ui {

class TesterPage : public ScrollPage {
public:
    TesterPage(App& app, UiHost& host);
    ~TesterPage() override;

    void refresh();
    void tick();
    void note_hardware_changed();
    bool running() const { return running_; }
    void start_for_demo() { start(); }

private:
    struct ResultRow {
        TextLabel* name = nullptr;
        TextLabel* speed = nullptr;
        TextLabel* earnings = nullptr;
        TextLabel* tag = nullptr;
        size_t row = 0;
    };

    void start();
    void cancel();
    void finish();
    void fetch_market_async();
    void update_controls();
    void update_progress(const BenchProgress& progress);
    void show_results();
    void relayout_all();
    BenchSettings chosen_settings() const;
    BenchScope chosen_scope() const;
    std::string unrated_note() const;

    App& app_;
    UiHost& host_;
    BenchRunner runner_;
    std::vector<BenchJob> plan_;
    std::vector<RankedResult> ranked_;
    bool running_ = false;
    bool cancelling_ = false;
    bool has_results_ = false;
    std::string market_note_;

    std::thread market_thread_;
    std::atomic<bool> market_done_{true};
    std::mutex market_mutex_;
    std::vector<MarketCoin> market_;
    std::string market_error_;
    double btc_usd_ = 0.0;
    bool market_requested_ = false;

    Card* intro_card_ = nullptr;
    SegmentedToggle* scope_ = nullptr;
    SegmentedToggle* mode_ = nullptr;
    TextLabel* mode_note_ = nullptr;
    Fl_Check_Button* market_check_ = nullptr;
    FlatButton* start_ = nullptr;
    TextLabel* status_ = nullptr;

    Card* progress_card_ = nullptr;
    TextLabel* current_ = nullptr;
    ProgressBar* bar_ = nullptr;
    TextLabel* eta_ = nullptr;

    Card* results_card_ = nullptr;
    std::array<ResultRow, 12> rows_{};

    Card* reco_card_ = nullptr;
    TextLabel* reco_gpu_ = nullptr;
    size_t reco_gpu_row_ = 0;
    size_t reco_cpu_row_ = 0;
    TextLabel* reco_cpu_ = nullptr;
    TextLabel* reco_note_ = nullptr;
    FlatButton* use_ = nullptr;
    std::string best_gpu_coin_;
    std::string best_cpu_coin_;
};

}
