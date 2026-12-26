#include "ui/page_tester.hpp"

#include <algorithm>

#include "core/catalog.hpp"
#include "core/paths.hpp"
#include "core/text.hpp"
#include "core/updater.hpp"
#include "ui/form.hpp"

namespace floppa::gui::ui {
namespace {

std::string job_name(const BenchJob& job) { return bench_device_name(job.device) + "  " + algo_display_name(job.algo); }

std::string coin_line(const std::string& label, const RankedResult* best) {
    if (!best) return label + ": not rated, there is no earnings data for it.";
    const CoinInfo* coin = find_coin(best->coin);
    const std::string name = coin ? coin->name + " (" + coin->symbol + ")" : best->coin;
    const std::string money = best->usd_per_day >= 0.0 ? format_usd(best->usd_per_day) + " per day (" + format_sats(best->sats_per_day) + ")"
                                                       : format_sats(best->sats_per_day) + " per day";
    return label + ": " + name + " with " + algo_display_name(best->outcome.job.algo) + ", about " + money + " at " + format_hashrate(best->outcome.hashrate);
}

}

TesterPage::TesterPage(App& app, UiHost& host) : app_(app), host_(host) {
    const Palette& p = pal();

    intro_card_ = make<Card>("Hardware test");
    auto* intro = make<TextLabel>("Measures how fast this PC runs each algorithm, then ranks them by estimated earnings in US dollars instead of raw speed. "
                                  "Test the graphics card, the processor, or both. No pool and no wallet are involved.", p.text, kFontSize);
    intro->enable_wrap();
    intro_card_->add_row({flex(intro)}, 44);

    scope_ = make<SegmentedToggle>(std::vector<std::string>{"GPU + CPU", "GPU only", "CPU only"});
    scope_->callback([](Fl_Widget*, void* data) {
        auto* self = static_cast<TesterPage*>(data);
        const int index = self->scope_->selected();
        self->app_.settings.tester_scope = bench_scope_name(index == 0 ? BenchScope::Both : index == 1 ? BenchScope::Gpu : BenchScope::Cpu);
        self->host_.settings_changed();
        self->refresh();
    }, this);
    set_tip(scope_, "Test the graphics card and the processor one after the other, or only one of them.");
    intro_card_->add_row({fixed(row_label("What to test"), 120), fixed(scope_, 360), flex(note_label())}, 32);

    mode_ = make<SegmentedToggle>(std::vector<std::string>{"Quick", "Thorough"});
    mode_->selected(app_.settings.tester_thorough ? 1 : 0);
    mode_->callback([](Fl_Widget*, void* data) {
        auto* self = static_cast<TesterPage*>(data);
        self->app_.settings.tester_thorough = self->mode_->selected() == 1;
        self->host_.settings_changed();
        self->refresh();
    }, this);
    set_tip(mode_, "Quick measures each algorithm for a few seconds. Thorough measures longer and is more precise.");
    mode_note_ = note_label();
    intro_card_->add_row({fixed(mode_, 220), flex(mode_note_)}, 32);

    market_check_ = new_check("Show earnings in US dollars (downloads public data from whattomine.com, coingecko.com and moneroblocks.info)",
                              "Only public coin and price lists are downloaded. Nothing about you or your computer is sent, but those three sites see your IP address like any website you visit. Without it, speeds are shown but cannot be ranked by earnings.");
    market_check_->value(app_.settings.tester_market_data ? 1 : 0);
    market_check_->callback([](Fl_Widget*, void* data) {
        auto* self = static_cast<TesterPage*>(data);
        self->app_.settings.tester_market_data = self->market_check_->value() != 0;
        self->host_.settings_changed();
    }, this);
    intro_card_->add_row({flex(market_check_)}, 28);

    start_ = make<FlatButton>("Start test", ButtonKind::Primary);
    start_->callback([](Fl_Widget*, void* data) {
        auto* self = static_cast<TesterPage*>(data);
        if (self->running_) self->cancel();
        else self->start();
    }, this);
    status_ = note_label();
    intro_card_->add_row({fixed(start_, 200), flex(status_)}, 40);
    add_item(intro_card_);

    progress_card_ = make<Card>("Progress");
    current_ = make<TextLabel>("", p.text, kFontSize, true);
    bar_ = make<ProgressBar>();
    eta_ = make<TextLabel>("", p.dim, kFontSize);
    progress_card_->add_row({flex(current_)}, 24);
    progress_card_->add_row({flex(bar_)}, 16);
    progress_card_->add_row({flex(eta_)}, 22);
    progress_card_->add_row({flex(note_label("The estimate can grow: some algorithms spend extra time preparing memory before they measure."))}, 20);
    add_item(progress_card_);
    progress_card_->hide();

    results_card_ = make<Card>("Results");
    results_card_->add_row({flex(make<TextLabel>("Test", p.dim, kFontSmall, true), 2.4f), flex(make<TextLabel>("Speed", p.dim, kFontSmall, true), 1.4f),
                            flex(make<TextLabel>("Estimated earnings per day", p.dim, kFontSmall, true), 2.6f), flex(make<TextLabel>("", p.dim, kFontSmall), 1.4f)}, 20);
    for (auto& row : rows_) {
        row.name = make<TextLabel>("", p.text, kFontSize, true);
        row.speed = make<TextLabel>("", p.text, kFontSize);
        row.speed->labelfont(font_mono());
        row.earnings = make<TextLabel>("", p.text, kFontSize);
        row.earnings->labelfont(font_mono());
        row.tag = make<TextLabel>("", p.good, kFontSmall + 1, true);
        row.row = results_card_->add_row({flex(row.name, 2.4f), flex(row.speed, 1.4f), flex(row.earnings, 2.6f), flex(row.tag, 1.4f)}, 24);
        results_card_->set_row_visible(row.row, false);
    }
    add_item(results_card_);
    results_card_->hide();

    reco_card_ = make<Card>("Recommendation");
    reco_gpu_ = make<TextLabel>("", p.text, kFontSize);
    reco_cpu_ = make<TextLabel>("", p.text, kFontSize);
    reco_note_ = make<TextLabel>("", p.dim, kFontSmall + 1);
    reco_note_->enable_wrap();
    use_ = make<FlatButton>("Use this setup", ButtonKind::Primary);
    use_->callback([](Fl_Widget*, void* data) {
        auto* self = static_cast<TesterPage*>(data);
        self->host_.apply_tester_choice(self->best_gpu_coin_, self->best_cpu_coin_);
    }, this);
    reco_gpu_row_ = reco_card_->add_row({flex(reco_gpu_)}, 24);
    reco_cpu_row_ = reco_card_->add_row({flex(reco_cpu_)}, 24);
    reco_card_->add_row({flex(reco_note_)}, 52);
    reco_card_->add_row({fixed(use_, 200)}, 36);
    add_item(reco_card_);
    reco_card_->hide();

    refresh();
}

TesterPage::~TesterPage() {
    runner_.cancel();
    runner_.wait(8000);
    if (market_thread_.joinable()) market_thread_.join();
}

BenchSettings TesterPage::chosen_settings() const { return app_.settings.tester_thorough ? thorough_bench_settings() : quick_bench_settings(); }

BenchScope TesterPage::chosen_scope() const {
    BenchScope scope = BenchScope::Both;
    parse_bench_scope(app_.settings.tester_scope, scope);
    return scope;
}

void TesterPage::relayout_all() {
    relayout();
    redraw();
}

void TesterPage::note_hardware_changed() { refresh(); }

void TesterPage::refresh() {
    const BenchScope scope = chosen_scope();
    if (!running_) plan_ = plan_bench_jobs(app_.engine, scope);
    scope_->selected(scope == BenchScope::Both ? 0 : scope == BenchScope::Gpu ? 1 : 2);
    mode_->selected(app_.settings.tester_thorough ? 1 : 0);
    market_check_->value(app_.settings.tester_market_data ? 1 : 0);
    if (plan_.empty()) mode_note_->set("");
    else mode_note_->set("Takes " + format_eta(estimated_total_seconds(plan_, chosen_settings())) + " (" + std::to_string(plan_.size()) + " tests)");
    update_controls();
}

void TesterPage::update_controls() {
    const Palette& p = pal();
    std::string status;
    bool can_start = true;
    if (running_) {
        start_->kind(ButtonKind::Danger);
        start_->copy_label(cancelling_ ? "Cancelling..." : "Cancel test");
        if (cancelling_) start_->deactivate();
        else start_->activate();
        status_->set("The test is running. Stopping it early keeps the results measured so far.", p.dim);
        mode_->deactivate();
        scope_->deactivate();
        market_check_->deactivate();
        return;
    }
    start_->kind(ButtonKind::Primary);
    start_->copy_label("Start test");
    mode_->activate();
    scope_->activate();
    market_check_->activate();
    if (app_.controller.active()) {
        status = "Stop mining first: the test needs the whole CPU and GPU.";
        can_start = false;
    } else if (app_.engine_probing || !app_.engine_probed) {
        status = "Detecting hardware...";
        can_start = false;
    } else if (!app_.engine.engine_found || !app_.engine.algorithms_ok) {
        status = "The mining engine was not found or could not report its algorithms. See Settings.";
        can_start = false;
    } else if (plan_.empty()) {
        const BenchScope scope = chosen_scope();
        if (scope == BenchScope::Gpu) status = "Nothing to test: no usable GPU was detected.";
        else if (scope == BenchScope::Cpu) status = "Nothing to test: no CPU algorithm is available in this miner build.";
        else status = "Nothing to test: no usable GPU or CPU algorithm was detected.";
        can_start = false;
    } else if (chosen_scope() == BenchScope::Gpu) {
        status = "Ready: the graphics card will be tested.";
    } else if (chosen_scope() == BenchScope::Cpu) {
        status = "Ready: the processor will be tested.";
    } else if (!app_.engine.gpus.empty()) {
        status = "Ready: " + std::to_string(app_.engine.gpus.size()) + " GPU and the CPU will be tested one after the other.";
    } else {
        status = "Ready: only the CPU will be tested, no usable GPU was detected.";
    }
    if (can_start) start_->activate();
    else start_->deactivate();
    status_->set(status, can_start ? p.dim : p.warn);
}

void TesterPage::fetch_market_async() {
    if (market_thread_.joinable()) market_thread_.join();
    market_done_.store(false);
    market_requested_ = true;
    {
        std::lock_guard<std::mutex> lock(market_mutex_);
        market_.clear();
        market_error_.clear();
        btc_usd_ = 0.0;
    }
    const BenchScope scope = chosen_scope();
    market_thread_ = std::thread([this, scope] {
        std::vector<MarketCoin> coins;
        std::vector<std::string> problems;
        double btc_usd = 0.0;
        std::string body;
        std::string error;
        if (scope != BenchScope::Cpu) {
            std::vector<MarketCoin> listed;
            if (http_get(kMarketDataUrl, body, error) && parse_market_json(body, listed, error)) coins = listed;
            else problems.push_back("GPU coins: " + error);
        }
        SpotPrices prices;
        body.clear();
        error.clear();
        const bool prices_ok = http_get(kSpotPriceUrl, body, error) && parse_spot_prices(body, prices, error);
        if (prices_ok) btc_usd = prices.btc_usd;
        else problems.push_back("prices: " + error);
        if (scope != BenchScope::Gpu && prices_ok) {
            MarketCoin monero;
            body.clear();
            error.clear();
            if (http_get(kMoneroStatsUrl, body, error) && parse_monero_stats(body, prices.xmr_btc, monero, error)) coins.push_back(monero);
            else problems.push_back("Monero network: " + error);
        }
        {
            std::lock_guard<std::mutex> lock(market_mutex_);
            market_ = coins;
            btc_usd_ = btc_usd;
            market_error_ = join(problems, "; ");
        }
        market_done_.store(true);
    });
}

void TesterPage::start() {
    if (running_ || app_.controller.active()) return;
    plan_ = plan_bench_jobs(app_.engine, chosen_scope());
    std::string error;
    std::string config_path;
    if (ensure_miner_defaults_file(error)) config_path = path_to_utf8(miner_defaults_path());
    error.clear();
    const BenchSettings settings = chosen_settings();
    if (!runner_.start(app_.miner_path(), plan_, settings, app_.config().backend, config_path, error, bench_safety_from(app_.config()))) {
        host_.notify(MessageBar::Kind::Error, "The test could not start: " + error);
        return;
    }
    running_ = true;
    cancelling_ = false;
    has_results_ = false;
    ranked_.clear();
    market_requested_ = false;
    app_.tester_busy = true;
    if (app_.settings.tester_market_data) fetch_market_async();
    results_card_->hide();
    reco_card_->hide();
    progress_card_->show();
    current_->set("Starting...");
    eta_->set("Estimating the duration...");
    bar_->fraction(0.0);
    update_controls();
    relayout_all();
}

void TesterPage::cancel() {
    if (!running_ || cancelling_) return;
    cancelling_ = true;
    runner_.cancel();
    current_->set("Cancelling...");
    update_controls();
}

void TesterPage::update_progress(const BenchProgress& progress) {
    if (progress.total == 0 || plan_.empty()) return;
    const size_t done = progress.done.size();
    current_->set("Test " + std::to_string(std::min(done + 1, progress.total)) + " of " + std::to_string(progress.total) + ":  " + progress.current);
    const BenchJob& job = plan_[std::min(progress.index, plan_.size() - 1)];
    const double planned = estimated_job_seconds(job, chosen_settings(), default_overhead_seconds(job));
    const double within = planned > 0.0 ? std::min(0.95, progress.job_elapsed / planned) : 0.0;
    bar_->fraction((static_cast<double>(done) + within) / static_cast<double>(progress.total));
    eta_->set(progress.eta_seconds >= 0.0 ? format_eta(progress.eta_seconds) + " left (estimate)" : "Estimating the duration...");
    if (done != ranked_.size()) {
        ranked_ = rank_outcomes(progress.done, {});
        show_results();
    }
}

void TesterPage::tick() {
    if (!running_) return;
    const BenchProgress progress = runner_.progress();
    if (runner_.active()) {
        update_progress(progress);
        return;
    }
    if (!market_done_.load() && market_requested_) return;
    finish();
}

void TesterPage::finish() {
    const BenchProgress progress = runner_.progress();
    if (market_thread_.joinable()) market_thread_.join();
    std::vector<MarketCoin> market;
    std::string market_error;
    double btc_usd = 0.0;
    {
        std::lock_guard<std::mutex> lock(market_mutex_);
        market = market_;
        market_error = market_error_;
        btc_usd = btc_usd_;
    }
    ranked_ = rank_outcomes(progress.done, market, btc_usd);
    if (!app_.settings.tester_market_data) {
        market_note_ = "Earnings were not estimated because live data is turned off for this test. Speeds of different algorithms cannot be compared.";
    } else if (!market_error.empty()) {
        market_note_ = "Some live data could not be loaded (" + market_error + "), so the coins that depend on it are not rated" +
                       std::string(btc_usd > 0.0 ? "." : " and amounts are shown in satoshi, not dollars.");
    } else {
        market_note_ = "Estimates use the current network difficulty, block reward and prices. They leave out pool fees and electricity and change constantly. "
                       "The fastest algorithm is not always the most profitable. Data: WhatToMine, moneroblocks.info, CoinGecko.";
    }
    const bool cancelled = progress.cancelled;
    running_ = false;
    cancelling_ = false;
    app_.tester_busy = false;
    has_results_ = !ranked_.empty();
    progress_card_->hide();
    show_results();
    update_controls();
    relayout_all();
    if (cancelled) host_.notify(MessageBar::Kind::Warning, has_results_ ? "The test was cancelled. The results measured so far are shown." : "The test was cancelled.");
    else host_.notify(MessageBar::Kind::Good, "The hardware test is finished.");
}

std::string TesterPage::unrated_note() const {
    std::string names;
    for (const auto& item : ranked_)
        if (item.outcome.ok && item.sats_per_day < 0.0) names += (names.empty() ? "" : ", ") + job_name(item.outcome.job);
    return names.empty() ? std::string() : "  Not rated, no earnings data: " + names + ".";
}

void TesterPage::show_results() {
    const Palette& p = pal();
    const RankedResult* best_gpu = best_for_device(ranked_, BenchDevice::Gpu);
    const RankedResult* best_cpu = best_for_device(ranked_, BenchDevice::Cpu);
    for (size_t i = 0; i < rows_.size(); ++i) {
        const bool has = i < ranked_.size();
        results_card_->set_row_visible(rows_[i].row, has);
        if (!has) continue;
        const RankedResult& item = ranked_[i];
        rows_[i].name->set(job_name(item.outcome.job));
        if (!item.outcome.ok) {
            rows_[i].speed->set("failed", p.bad);
            rows_[i].earnings->set(item.outcome.message, p.bad);
            rows_[i].tag->set("");
            continue;
        }
        rows_[i].speed->set(format_hashrate(item.outcome.hashrate), p.text);
        if (item.usd_per_day >= 0.0) rows_[i].earnings->set(format_usd(item.usd_per_day) + "/day  (" + item.coin + ", " + format_sats(item.sats_per_day) + ")", p.text);
        else if (item.sats_per_day >= 0.0) rows_[i].earnings->set(format_sats(item.sats_per_day) + "/day  (" + item.coin + ")", p.text);
        else rows_[i].earnings->set(running_ ? "waiting for the end of the test" : "no earnings data", p.dim);
        const bool is_best = &item == best_gpu || &item == best_cpu;
        rows_[i].tag->set(is_best ? (item.outcome.job.device == BenchDevice::Gpu ? "best for GPU" : "best for CPU") : "");
    }
    if (ranked_.empty()) results_card_->hide();
    else results_card_->show();
    if (running_ || !has_results_) {
        reco_card_->hide();
        relayout_all();
        return;
    }
    best_gpu_coin_ = best_gpu ? best_gpu->coin : std::string();
    best_cpu_coin_ = best_cpu ? best_cpu->coin : std::string();
    const auto tested = [this](BenchDevice device) {
        return std::any_of(ranked_.begin(), ranked_.end(), [device](const RankedResult& item) { return item.outcome.job.device == device; });
    };
    reco_card_->set_row_visible(reco_gpu_row_, tested(BenchDevice::Gpu));
    reco_card_->set_row_visible(reco_cpu_row_, tested(BenchDevice::Cpu));
    reco_gpu_->set(coin_line("GPU", best_gpu));
    reco_cpu_->set(coin_line("CPU", best_cpu));
    reco_note_->set(market_note_ + unrated_note());
    if (best_gpu || best_cpu) use_->activate();
    else use_->deactivate();
    reco_card_->show();
    relayout_all();
}

}
