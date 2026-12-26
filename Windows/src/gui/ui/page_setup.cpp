#include "ui/page_setup.hpp"

#include <algorithm>

#include "core/catalog.hpp"
#include "core/text.hpp"
#include "ui/form.hpp"

namespace floppa::gui::ui {
namespace {

constexpr int kLabelWidth = 130;

const CoinInfo* coin_of(const SessionConfig& session) { return find_coin(session.coin); }

std::string intensity_label(int value, bool cpu_side, int logical_cores) {
    std::string text = intensity_text(value);
    if (cpu_side && logical_cores > 0) text += "   about " + std::to_string(threads_for_intensity(logical_cores, value)) + " of " + std::to_string(logical_cores) + " threads";
    return text;
}

}

SetupPage::SetupPage(App& app, UiHost& host) : app_(app), host_(host) {
    const Palette& p = pal();

    mode_card_ = make<Card>("1 · Mine with");
    mode_ = make<SegmentedToggle>(std::vector<std::string>{"GPU", "CPU", "GPU + CPU (2 coins)"});
    on(mode_, [this](Fl_Widget*) { on_mode_selected(); }, false);
    set_tip(mode_, "GPU or CPU alone, or both at the same time with a different coin on each.");
    mode_card_->add_row({fixed(mode_, 500), flex(note_label())}, 32);
    custom_note_ = make<TextLabel>("This setup mines one coin on CPU and GPU together (made in Advanced mode). Pick a mode above to replace it.", p.warn, kFontSmall + 1);
    row_custom_note_ = mode_card_->add_row({flex(custom_note_)}, 22);
    add_item(mode_card_);

    gpu_.cpu_side = false;
    cpu_.cpu_side = true;
    build_block(gpu_, "GPU");
    build_block(cpu_, "CPU");

    start_card_ = make<Card>();
    start_ = make<FlatButton>("Start mining", ButtonKind::Primary);
    start_->callback([](Fl_Widget*, void* data) {
        auto* self = static_cast<SetupPage*>(data);
        if (self->app_.controller.active()) self->host_.stop_mining();
        else self->host_.start_mining();
    }, this);
    reason_ = note_label("Nothing is mined until you press Start.");
    start_card_->add_row({fixed(start_, 220), flex(reason_)}, 44);
    add_item(start_card_);

    build_live();
    load_from_config();
}

void SetupPage::on(Fl_Widget* widget, Handler handler, bool live) {
    handlers_.push_back(std::make_unique<std::pair<SetupPage*, Handler>>(this, std::move(handler)));
    widget->callback([](Fl_Widget* w, void* data) {
        auto* pair = static_cast<std::pair<SetupPage*, Handler>*>(data);
        if (pair->first->loading_) return;
        pair->second(w);
    }, handlers_.back().get());
    if (live) widget->when(FL_WHEN_CHANGED);
}

void SetupPage::build_block(Block& block, const std::string& tip_subject) {
    const Palette& p = pal();
    block.card = make<Card>(block.cpu_side ? "3 · CPU coin" : "2 · GPU coin");

    block.coin = new_choice("The coin mined on the " + tip_subject + ". Coins this computer or this miner build cannot mine are greyed out.");
    on(block.coin, [this, &block](Fl_Widget*) { on_coin_selected(block); }, false);
    block.card->add_row({fixed(row_label("Coin"), kLabelWidth), flex(block.coin)}, 32);

    block.wallet_label = make<TextLabel>("Wallet", p.dim, kFontSize);
    block.wallet = new_input("The address that receives your mining rewards. This is your PUBLIC address, never a seed phrase or a private key.");
    on(block.wallet, [this, &block](Fl_Widget*) {
        SessionConfig& session = session_for(block);
        session.wallet = trim(block.wallet->value());
        if (!session.coin.empty()) app_.settings.wallets[session.coin] = session.wallet;
        edited();
    });
    block.card->add_row({fixed(block.wallet_label, kLabelWidth), flex(block.wallet)}, 32);
    block.wallet_status = note_label();
    block.card->add_row({fixed(row_label(""), kLabelWidth), flex(block.wallet_status)}, 20);

    block.pool = new_choice("A pool combines the power of many miners and shares the rewards. The other pools of the list are kept as backups.");
    on(block.pool, [this, &block](Fl_Widget*) { on_pool_selected(block); }, false);
    block.card->add_row({fixed(row_label("Pool"), kLabelWidth), flex(block.pool)}, 32);
    block.pool_input = new_input("For example stratum+ssl://pool.example.com:3333");
    on(block.pool_input, [this, &block](Fl_Widget*) {
        session_for(block).pools = {trim(block.pool_input->value())};
        edited();
    });
    block.row_pool_input = block.card->add_row({fixed(row_label("Pool address"), kLabelWidth), flex(block.pool_input)}, 32);

    block.intensity = new_slider(block.cpu_side ? "How many CPU threads FloppaMiner uses. Lower values keep the PC cooler and quieter."
                                                : "How much of the graphics card FloppaMiner uses. Lower values keep it cooler and quieter.");
    block.intensity_text = make<TextLabel>("", p.text, kFontSize, true);
    on(block.intensity, [this, &block](Fl_Widget*) {
        intensity_for(block) = static_cast<int>(block.intensity->value());
        block.intensity_text->set(intensity_label(intensity_for(block), block.cpu_side, app_.caps.logical_cores));
        edited();
    });
    block.card->add_row({fixed(row_label("Intensity"), kLabelWidth), flex(block.intensity), fixed(block.intensity_text, 280)}, 32);
    add_item(block.card);
}

void SetupPage::build_live() {
    const Palette& p = pal();
    live_card_ = make<Card>("Live");
    live_state_ = make<TextLabel>("", p.text, kFontSize, true);
    live_card_->add_row({flex(live_state_)}, 24);
    for (size_t i = 0; i < live_sessions_.size(); ++i) {
        live_sessions_[i] = make<TextLabel>("", p.text, kFontSize);
        live_sessions_[i]->labelfont(font_mono());
        live_sessions_[i]->ellipsis(Ellipsis::End);
        live_session_rows_[i] = live_card_->add_row({flex(live_sessions_[i])}, 24);
        live_card_->set_row_visible(live_session_rows_[i], false);
    }
    for (size_t i = 0; i < 2; ++i) {
        live_hw_[i] = make<TextLabel>("", p.dim, kFontSmall + 1);
        live_hw_[i]->labelfont(font_mono());
        live_hw_[i]->ellipsis(Ellipsis::End);
        live_hw_rows_[i] = live_card_->add_row({flex(live_hw_[i])}, 20);
        live_card_->set_row_visible(live_hw_rows_[i], false);
    }
    log_buffer_ = new Fl_Text_Buffer();
    log_display_ = make<Fl_Text_Display>(0, 0, 400, 200);
    log_display_->buffer(log_buffer_);
    log_display_->color(p.input);
    log_display_->textcolor(p.text);
    log_display_->textfont(font_mono());
    log_display_->textsize(kFontSmall + 1);
    log_display_->wrap_mode(Fl_Text_Display::WRAP_AT_BOUNDS, 0);
    log_display_->scrollbar_width(12);
    live_card_->add_row({flex(log_display_)}, 210);
    add_item(live_card_);
    live_card_->hide();
}

void SetupPage::relayout_all() {
    relayout();
    redraw();
}

SessionConfig& SetupPage::session_for(const Block& block) {
    MinerConfig& config = app_.config();
    return (block.cpu_side && config.mode == DeviceMode::Dual) ? config.cpu_session : config.main;
}

const SessionConfig& SetupPage::session_for(const Block& block) const {
    const MinerConfig& config = app_.working.config;
    return (block.cpu_side && config.mode == DeviceMode::Dual) ? config.cpu_session : config.main;
}

int& SetupPage::intensity_for(const Block& block) {
    MinerConfig& config = app_.config();
    return (block.cpu_side && config.mode == DeviceMode::Dual) ? config.cpu_intensity : config.intensity;
}

bool SetupPage::shows_block(const Block& block) const {
    const DeviceMode mode = app_.working.config.mode;
    if (block.cpu_side) return mode == DeviceMode::Cpu || mode == DeviceMode::Dual;
    return mode == DeviceMode::Gpu || mode == DeviceMode::Dual || mode == DeviceMode::Both;
}

bool SetupPage::coin_selectable(const CoinInfo& coin, bool cpu_side) const {
    if (cpu_side) return !app_.caps.known || app_.caps.cpu_algos.count(coin.algo) != 0;
    const bool gpu_ok = app_.gpu_present() || app_.gpu_unknown();
    return gpu_ok && (!app_.caps.known || app_.caps.gpu_algos.count(coin.algo) != 0);
}

std::string SetupPage::default_gpu_coin() const {
    const CoinInfo* rvn = find_coin("RVN");
    if (rvn && coin_selectable(*rvn, false)) return "RVN";
    for (const auto& coin : catalog_coins())
        if (coin.gpu && coin_selectable(coin, false)) return coin.symbol;
    return "RVN";
}

void SetupPage::assign_coin(SessionConfig& session, const std::string& symbol) {
    if (!session.coin.empty()) app_.settings.wallets[session.coin] = session.wallet;
    apply_coin(session, symbol);
    const auto it = app_.settings.wallets.find(session.coin);
    session.wallet = it == app_.settings.wallets.end() ? std::string() : it->second;
}

void SetupPage::fill_coin_choice(Block& block) {
    block.coin->clear();
    block.coins.clear();
    for (const auto& coin : catalog_coins()) {
        if (block.cpu_side ? !coin.cpu_primary : !coin.gpu) continue;
        const bool ok = coin_selectable(coin, block.cpu_side);
        std::string label = coin.name + " (" + coin.symbol + ")   -   " + algo_display_name(coin.algo);
        if (!ok) {
            const bool missing_gpu = !block.cpu_side && !(app_.gpu_present() || app_.gpu_unknown());
            label += missing_gpu ? "   [no GPU detected]" : "   [not in this miner build]";
        }
        choice_add(block.coin, label, !ok);
        block.coins.push_back(&coin);
    }
}

void SetupPage::fill_pool_choice(Block& block) {
    block.pool->clear();
    const CoinInfo* coin = coin_of(session_for(block));
    if (coin) {
        for (const auto& pool : coin->pools) {
            const std::string security = plaintext_pool(pool.url) ? "unencrypted" : "encrypted";
            choice_add(block.pool, pool.name + "   -   " + host_of(pool.url) + "   (" + security + ")");
        }
    }
    choice_add(block.pool, "Custom pool...");
}

void SetupPage::load_block(Block& block) {
    const SessionConfig& session = session_for(block);
    fill_coin_choice(block);
    int coin_index = -1;
    for (size_t i = 0; i < block.coins.size(); ++i)
        if (block.coins[i]->symbol == session.coin) coin_index = static_cast<int>(i);
    block.coin->value(coin_index);

    fill_pool_choice(block);
    const CoinInfo* coin = coin_of(session);
    int pool_index = coin ? static_cast<int>(coin->pools.size()) : 0;
    block.custom_pool = true;
    if (coin && !session.pools.empty()) {
        for (size_t i = 0; i < coin->pools.size(); ++i)
            if (coin->pools[i].url == session.pools.front()) {
                pool_index = static_cast<int>(i);
                block.custom_pool = false;
                break;
            }
    }
    block.pool->value(pool_index);
    block.pool_input->value(session.pools.empty() ? "" : session.pools.front().c_str());

    block.wallet->value(session.wallet.c_str());
    block.wallet_label->set(session.coin.empty() ? "Wallet" : "Wallet (" + session.coin + ")");
    const int value = intensity_for(block);
    block.intensity->value(value);
    block.intensity_text->set(intensity_label(value, block.cpu_side, app_.caps.logical_cores));
}

void SetupPage::update_block_notes(Block& block) {
    const Palette& p = pal();
    const SessionConfig& session = session_for(block);
    if (session.wallet.empty()) {
        block.wallet_status->set(touched_ ? "Enter your wallet address." : "Your PUBLIC address, never a seed phrase or a private key.", touched_ ? p.warn : p.dim);
        return;
    }
    const auto issues = validate_wallet(session.coin, session.wallet);
    for (const auto& issue : issues)
        if (issue.severity == Severity::Error) {
            block.wallet_status->set(issue.message, p.bad);
            return;
        }
    for (const auto& issue : issues) {
        block.wallet_status->set(issue.message, p.warn);
        return;
    }
    static const char* checked[] = {"ETC", "RVN", "XMR"};
    bool known = false;
    for (const char* symbol : checked)
        if (session.coin == symbol) known = true;
    block.wallet_status->set(known ? "The address format looks valid." : "Address accepted (the format of this coin is not checked).", known ? p.good : p.dim);
}

void SetupPage::sync_visibility() {
    const MinerConfig& config = app_.config();
    const bool editing = !app_.controller.active();
    const bool gpu = shows_block(gpu_);
    const bool cpu = shows_block(cpu_);
    if (editing) mode_card_->show();
    else mode_card_->hide();
    if (gpu && editing) gpu_.card->show();
    else gpu_.card->hide();
    if (cpu && editing) cpu_.card->show();
    else cpu_.card->hide();
    cpu_.card->set_title(gpu ? "3 · CPU coin" : "2 · CPU coin");
    gpu_.card->set_title("2 · GPU coin");
    mode_card_->set_row_visible(row_custom_note_, config.mode == DeviceMode::Both);
    gpu_.card->set_row_visible(gpu_.row_pool_input, gpu_.custom_pool);
    cpu_.card->set_row_visible(cpu_.row_pool_input, cpu_.custom_pool);
}

void SetupPage::load_from_config() {
    const bool was_loading = loading_;
    loading_ = true;
    const MinerConfig& config = app_.config();
    mode_->selected(config.mode == DeviceMode::Cpu ? 1 : config.mode == DeviceMode::Dual ? 2 : 0);
    load_block(gpu_);
    load_block(cpu_);
    update_block_notes(gpu_);
    update_block_notes(cpu_);
    sync_visibility();
    loading_ = was_loading;
    update_start();
    relayout_all();
}

void SetupPage::edited() {
    touched_ = true;
    host_.config_edited();
    update_block_notes(gpu_);
    update_block_notes(cpu_);
    sync_visibility();
    update_start();
    relayout_all();
}

void SetupPage::on_mode_selected() {
    MinerConfig& config = app_.config();
    const int index = mode_->selected();
    const DeviceMode target = index == 0 ? DeviceMode::Gpu : index == 1 ? DeviceMode::Cpu : DeviceMode::Dual;
    if (target == config.mode) return;
    const CoinInfo* main_coin = coin_of(config.main);
    const bool main_is_cpu_coin = main_coin && main_coin->cpu_primary;
    const bool main_is_gpu_coin = main_coin && main_coin->gpu;
    const CoinInfo* second = coin_of(config.cpu_session);
    const bool second_is_cpu_coin = second && second->cpu_primary;
    if (target == DeviceMode::Cpu) {
        if (config.mode == DeviceMode::Dual && second_is_cpu_coin) config.main = config.cpu_session;
        else if (!main_is_cpu_coin) assign_coin(config.main, "XMR");
    } else if (target == DeviceMode::Gpu) {
        if (!main_is_gpu_coin) assign_coin(config.main, default_gpu_coin());
    } else {
        if (config.mode == DeviceMode::Cpu && main_is_cpu_coin) config.cpu_session = config.main;
        else if (!second_is_cpu_coin) assign_coin(config.cpu_session, "XMR");
        if (config.mode == DeviceMode::Cpu || !main_is_gpu_coin) assign_coin(config.main, default_gpu_coin());
    }
    config.mode = target;
    host_.settings_changed();
    load_from_config();
    edited();
}

void SetupPage::on_coin_selected(Block& block) {
    const int index = block.coin->value();
    if (index < 0 || index >= static_cast<int>(block.coins.size())) return;
    assign_coin(session_for(block), block.coins[static_cast<size_t>(index)]->symbol);
    host_.settings_changed();
    load_from_config();
    edited();
}

void SetupPage::on_pool_selected(Block& block) {
    SessionConfig& session = session_for(block);
    const CoinInfo* coin = coin_of(session);
    if (!coin) return;
    const int index = block.pool->value();
    if (index >= static_cast<int>(coin->pools.size())) {
        block.custom_pool = true;
        session.pools = {trim(block.pool_input->value())};
    } else {
        block.custom_pool = false;
        apply_coin(session, coin->symbol, static_cast<size_t>(index));
    }
    load_from_config();
    edited();
}

bool SetupPage::ready(std::string* reason) const {
    const auto fail = [&](const std::string& text) {
        if (reason) *reason = text;
        return false;
    };
    if (app_.tester_busy) return fail("A hardware test is running. Wait for it to finish or cancel it first.");
    const MinerConfig& config = app_.working.config;
    const auto wallet_missing = [](const SessionConfig& session) { return trim(session.wallet).empty(); };
    const auto missing_text = [](const SessionConfig& session) {
        return session.coin.empty() ? std::string("Enter your wallet address to start.") : "Enter your " + session.coin + " wallet address to start.";
    };
    if (wallet_missing(config.main)) return fail(missing_text(config.main));
    if (config.mode == DeviceMode::Dual && wallet_missing(config.cpu_session)) return fail(missing_text(config.cpu_session));
    const auto issues = validate_config(config, app_.caps);
    if (has_errors(issues)) return fail(first_error(issues));
    if (reason) reason->clear();
    return true;
}

void SetupPage::update_start() {
    const bool active = app_.controller.active();
    const MiningStatus status = app_.controller.status();
    std::string reason;
    const bool ok = ready(&reason);
    if (active) {
        start_->kind(ButtonKind::Danger);
        start_->copy_label(status.state == MiningState::Stopping ? "Stopping..." : "Stop mining");
        if (status.state == MiningState::Stopping) start_->deactivate();
        else start_->activate();
        reason_->set("Stop mining to change the settings.", pal().dim);
    } else {
        start_->kind(ButtonKind::Primary);
        start_->copy_label("Start mining");
        if (ok) start_->activate();
        else start_->deactivate();
        reason_->set(ok ? "Nothing is mined until you press Start." : reason, ok ? pal().dim : pal().warn);
    }
}

void SetupPage::refresh_state() {
    sync_visibility();
    update_start();
    relayout_all();
}

void SetupPage::refresh_live(const MiningData& data, const MiningStatus& status) {
    const bool active = app_.controller.active();
    const bool show = active || !data.sessions.empty();
    if (show != live_visible_) {
        live_visible_ = show;
        if (show) live_card_->show();
        else live_card_->hide();
        relayout_all();
    }
    if (!show) return;
    std::string state;
    switch (status.state) {
        case MiningState::Starting: state = "Starting..."; break;
        case MiningState::Running: {
            const auto seconds = std::chrono::duration_cast<std::chrono::seconds>(Clock::now() - status.started);
            state = describe_state(data, status).text + "  -  " + format_duration(seconds);
            break;
        }
        case MiningState::Stopping: state = "Stopping..."; break;
        case MiningState::Stopped: state = "Last run ended"; break;
        case MiningState::Failed: state = status.message.empty() ? "Mining stopped because of an error" : status.message; break;
        case MiningState::Idle: break;
    }
    live_state_->set(state);
    bool layout_changed = false;
    for (size_t i = 0; i < live_sessions_.size(); ++i) {
        const bool has = i < data.sessions.size();
        if (has != live_row_shown_[i]) {
            live_row_shown_[i] = has;
            live_card_->set_row_visible(live_session_rows_[i], has);
            layout_changed = true;
        }
        if (!has) continue;
        const SessionStat& session = data.sessions[i];
        const MinerConfig& config = app_.working.config;
        const bool cpu_session = session.key == "cpu";
        const SessionConfig& shown = (cpu_session && config.mode == DeviceMode::Dual) ? config.cpu_session : config.main;
        std::string line = std::string(cpu_session ? "CPU  " : "GPU  ") + shown.coin + "  ";
        if (!session.algo.empty()) line += algo_display_name(session.algo) + "  ";
        line += "  ";
        line += session.hps >= 0.0 ? format_hashrate(session.hps) : std::string("waiting for the first report");
        line += "   accepted " + std::to_string(session.accepted) + "   rejected " + std::to_string(session.rejected) + "   " + conn_state_name(session.conn);
        live_sessions_[i]->set(line);
    }
    const SessionStat* gpu_session = nullptr;
    const SessionStat* cpu_session = nullptr;
    for (const auto& item : data.sessions) {
        if (item.key == "cpu") cpu_session = &item;
        else if (!gpu_session) gpu_session = &item;
    }
    const bool want_hw[2] = {gpu_session != nullptr, cpu_session != nullptr};
    for (size_t i = 0; i < 2; ++i) {
        if (want_hw[i] == live_hw_shown_[i]) continue;
        live_hw_shown_[i] = want_hw[i];
        live_card_->set_row_visible(live_hw_rows_[i], want_hw[i]);
        layout_changed = true;
    }
    if (gpu_session) live_hw_[0]->set("GPU   " + format_gpu_line(aggregate_gpu(*gpu_session)));
    if (cpu_session) {
        const double load = app_.miner_sample.valid ? app_.miner_sample.cpu_percent : -1.0;
        live_hw_[1]->set("CPU   " + format_cpu_line(cpu_session->threads, app_.sys_monitor.logical_cpus(), load, app_.cpu_sensors));
    }
    if (app_.log.latest_seq() != log_seq_) rebuild_log_text();
    if (layout_changed) relayout_all();
}

void SetupPage::rebuild_log_text() {
    const std::vector<LogLine> lines = app_.log.all();
    const size_t first = lines.size() > 80 ? lines.size() - 80 : 0;
    std::string text;
    for (size_t i = first; i < lines.size(); ++i) text += LogBuffer::format_line(lines[i]) + "\n";
    log_buffer_->text(text.c_str());
    log_display_->insert_position(log_buffer_->length());
    log_display_->show_insert_position();
    log_seq_ = app_.log.latest_seq();
}

void SetupPage::note_hardware_changed() { load_from_config(); }

void SetupPage::show_problems() {
    touched_ = true;
    update_block_notes(gpu_);
    update_block_notes(cpu_);
    update_start();
    relayout_all();
}

void SetupPage::adopt_cpu_default() {
    MinerConfig& config = app_.config();
    assign_coin(config.main, "XMR");
    config.mode = DeviceMode::Cpu;
    load_from_config();
    host_.config_edited();
}

void SetupPage::apply_choice(const std::string& gpu_coin, const std::string& cpu_coin) {
    MinerConfig& config = app_.config();
    if (!gpu_coin.empty() && !cpu_coin.empty()) {
        assign_coin(config.main, gpu_coin);
        assign_coin(config.cpu_session, cpu_coin);
        config.mode = DeviceMode::Dual;
    } else if (!gpu_coin.empty()) {
        assign_coin(config.main, gpu_coin);
        config.mode = DeviceMode::Gpu;
    } else if (!cpu_coin.empty()) {
        assign_coin(config.main, cpu_coin);
        config.mode = DeviceMode::Cpu;
    } else {
        return;
    }
    host_.settings_changed();
    load_from_config();
    host_.config_edited();
}

}
