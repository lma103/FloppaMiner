#include "ui/page_dashboard.hpp"

#include <algorithm>
#include <cmath>
#include <ctime>

#include "core/catalog.hpp"
#include "core/text.hpp"

namespace floppa::gui::ui {
namespace {

std::string si_count(double value) {
    if (value < 0) return "N/A";
    static const char* units[] = {"", " k", " M", " G", " T", " P"};
    size_t unit = 0;
    while (value >= 1000.0 && unit < 5) {
        value /= 1000.0;
        ++unit;
    }
    char buf[48];
    std::snprintf(buf, sizeof(buf), unit == 0 ? "%.0f%s" : "%.2f%s", value, units[unit]);
    return buf;
}

std::string device_mode_text(const MinerConfig& config) {
    switch (config.mode) {
        case DeviceMode::Gpu: return "GPU";
        case DeviceMode::Cpu: return "CPU";
        case DeviceMode::Both: return "CPU + GPU";
        case DeviceMode::Dual: return "GPU + CPU";
    }
    return "GPU";
}

std::string coin_name(const SessionConfig& session) {
    const CoinInfo* coin = find_coin(session.coin);
    if (coin) return coin->name;
    return session.algo.empty() ? "No algorithm" : algo_display_name(session.algo);
}

std::string coin_text(const SessionConfig& session) {
    const CoinInfo* coin = find_coin(session.coin);
    if (coin) return coin->name + " (" + coin->symbol + ")";
    return session.algo.empty() ? "No algorithm" : algo_display_name(session.algo);
}

std::string clock_text(long long wall) {
    std::tm tm_buf{};
    const std::time_t t = static_cast<std::time_t>(wall);
#if defined(_WIN32)
    localtime_s(&tm_buf, &t);
#else
    localtime_r(&t, &tm_buf);
#endif
    char buf[16];
    std::strftime(buf, sizeof(buf), "%H:%M:%S", &tm_buf);
    return buf;
}

std::string endpoint_text(const std::string& url) {
    const auto scheme = url.find("://");
    return scheme == std::string::npos ? url : url.substr(scheme + 3);
}

std::string capitalise(std::string text) {
    if (!text.empty()) text[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(text[0])));
    return text;
}

}

DashboardPage::DashboardPage(App& app, UiHost& host) : app_(app), host_(host) {
    const Palette& p = pal();

    hero_ = make<Card>();
    hero_title_ = make<TextLabel>("", p.text, kFontTitle, true);
    hero_sub_ = make<TextLabel>("", p.dim, kFontSize);
    details_button_ = make<FlatButton>("Show details", ButtonKind::Secondary);
    details_button_->callback([](Fl_Widget*, void* data) {
        auto* self = static_cast<DashboardPage*>(data);
        self->details_shown_ = !self->details_shown_;
        self->apply_details();
    }, this);
    hero_->add_row({flex(hero_title_), fixed(details_button_, 150)}, 34);
    hero_->add_row({flex(hero_sub_)}, 22);
    add_item(hero_);

    auto* row_main = make<CardRow>(200);
    rate_card_ = make<StatCard>("Hashrate");
    accepted_card_ = make<StatCard>("Shares accepted");
    uptime_card_ = make<StatCard>("Uptime");
    conn_card_ = make<StatCard>("Pool connection");
    for (auto* card : {rate_card_, accepted_card_, uptime_card_, conn_card_}) row_main->add_item(card);
    add_item(row_main);

    sensors_card_ = make<Card>("Sensors");
    sensors_note_ = make<TextLabel>("Sensors appear while mining.", p.dim, kFontSize);
    sensors_gpu_ = make<TextLabel>("", p.text, kFontSmall + 1);
    sensors_cpu_ = make<TextLabel>("", p.text, kFontSmall + 1);
    for (TextLabel* label : {sensors_gpu_, sensors_cpu_}) {
        label->labelfont(font_mono());
        label->ellipsis(Ellipsis::End);
    }
    sensors_note_row_ = sensors_card_->add_row({flex(sensors_note_)}, 22);
    sensors_gpu_row_ = sensors_card_->add_row({flex(sensors_gpu_)}, 22);
    sensors_cpu_row_ = sensors_card_->add_row({flex(sensors_cpu_)}, 22);
    sensors_card_->set_row_visible(sensors_gpu_row_, false);
    sensors_card_->set_row_visible(sensors_cpu_row_, false);
    add_item(sensors_card_);

    chart_card_ = make<Card>("Hashrate history");
    chart_a_ = make<LineChart>();
    chart_b_ = make<LineChart>();
    chart_card_->add_row({flex(chart_a_)}, 170);
    chart_b_row_ = chart_card_->add_row({flex(chart_b_)}, 170);
    chart_card_->set_row_visible(chart_b_row_, false);
    chart_card_->set_collapsible(true);
    add_item(chart_card_);

    auto* row_details = make<CardRow>(200);
    avg_card_ = make<StatCard>("Average hashrate");
    peak_card_ = make<StatCard>("Peak hashrate");
    rejected_card_ = make<StatCard>("Shares rejected");
    stale_card_ = make<StatCard>("Stale shares");
    last_share_card_ = make<StatCard>("Last accepted share");
    submitted_card_ = make<StatCard>("Shares submitted");
    for (auto* card : {avg_card_, peak_card_, rejected_card_, stale_card_, last_share_card_, submitted_card_}) row_details->add_item(card);
    add_item(row_details);
    detail_items_.push_back(row_details);
    set_tip(stale_card_, "The mining engine does not report stale shares separately, so FloppaMiner cannot show them.");

    panel_row_ = make<CardRow>(420);
    for (size_t i = 0; i < panels_.size(); ++i) {
        SessionPanel& panel = panels_[i];
        panel.card = make<Card>(i == 0 ? "Pool and network" : "Second session: pool and network");
        panel.card->set_collapsible(true);
        panel.pool = kv_row(panel.card, "Current pool", "The pool this session is connected to, as reported by the miner's log.");
        panel.connection = kv_row(panel.card, "Connection", "Derived from the miner's log lines (login accepted, disconnected, backup pool).");
        panel.latency = kv_row(panel.card, "Network latency", "Time to open a TCP connection to the pool, measured by this window every 10 minutes while mining.");
        panel.difficulty = kv_row(panel.card, "Share difficulty", "Average number of hashes needed per share, as reported by the miner.");
        panel.job = kv_row(panel.card, "Current job", "The latest job id (and block height when the pool sends it).");
        panel.reconnects = kv_row(panel.card, "Reconnection attempts", "Counted from the miner's log since this run started.");
        panel.last_share = kv_row(panel.card, "Last accepted share", "Measured by this window when the miner logs an accepted share.");
        panel.worker = kv_row(panel.card, "Worker status", "Preparing while the dataset or DAG is built, Mining once hashing is reported.");
        panel_row_->add_item(panel.card);
    }
    add_item(panel_row_);
    detail_items_.push_back(panel_row_);

    hardware_card_ = make<Card>("System and hardware");
    hardware_card_->set_collapsible(true);
    hw_cpu_ = kv_row(hardware_card_, "CPU usage (whole system)", "Measured by this window from the operating system.");
    hw_miner_cpu_ = kv_row(hardware_card_, "Miner CPU usage", "CPU time used by the mining engine process, as a share of all logical CPUs.");
    hw_miner_ram_ = kv_row(hardware_card_, "Miner memory", "Working set of the mining engine process.");
    hw_gpu_use_ = kv_row(hardware_card_, "GPU usage", "The mining engine does not report GPU load, so it is not shown.");
    hw_gpu_mem_ = kv_row(hardware_card_, "GPU memory usage", "The mining engine does not report GPU memory use, so it is not shown.");
    hw_cpu_temp_ = kv_row(hardware_card_, "CPU temperature", "Read from the operating system (Linux: k10temp or coretemp). Windows gives a normal program no CPU temperature without a hardware driver, so it shows N/A there. The engine has no CPU thermal protection.");
    hw_gpu_temp_ = kv_row(hardware_card_, "GPU temperature", "Reported by the miner for AMD GPUs only (ADL on Windows, hwmon on Linux).");
    hw_power_ = kv_row(hardware_card_, "Power consumption", "GPU board power as reported by the AMD driver; not available for other hardware.");
    hw_fan_ = kv_row(hardware_card_, "Fan speed", "Reported by the miner for AMD GPUs only.");
    hw_gpu_clock_ = kv_row(hardware_card_, "GPU clocks", "Core and memory clock reported by the AMD driver through the miner's status table.");
    hw_cpu_threads_ = kv_row(hardware_card_, "CPU threads used", "The number of worker threads the engine announces when it starts.");
    hw_cpu_power_ = kv_row(hardware_card_, "CPU power", "Read from the RAPL energy counters on Linux (may need root). Windows gives no CPU power reading without a hardware driver.");
    add_item(hardware_card_);
    detail_items_.push_back(hardware_card_);

    devices_card_ = make<Card>("Mining devices");
    devices_card_->set_collapsible(true);
    {
        auto* h_name = make<TextLabel>("Device", p.dim, kFontSmall, true);
        auto* h_state = make<TextLabel>("State", p.dim, kFontSmall, true);
        auto* h_rate = make<TextLabel>("Hashrate", p.dim, kFontSmall, true);
        auto* h_temp = make<TextLabel>("Temperature", p.dim, kFontSmall, true);
        auto* h_power = make<TextLabel>("Power", p.dim, kFontSmall, true);
        auto* h_fan = make<TextLabel>("Fan", p.dim, kFontSmall, true);
        devices_card_->add_row({flex(h_name, 3.0f), flex(h_state, 1.3f), flex(h_rate, 1.5f), flex(h_temp, 2.4f), flex(h_power, 1.0f), flex(h_fan, 1.0f)}, 20);
    }
    for (auto& row : device_rows_) {
        row.name = make<TextLabel>("", p.text, kFontSize);
        row.state = make<TextLabel>("", p.text, kFontSize);
        row.rate = make<TextLabel>("", p.text, kFontSize);
        row.temp = make<TextLabel>("", p.text, kFontSize);
        row.power = make<TextLabel>("", p.text, kFontSize);
        row.fan = make<TextLabel>("", p.text, kFontSize);
        row.row = devices_card_->add_row({flex(row.name, 3.0f), flex(row.state, 1.3f), flex(row.rate, 1.5f), flex(row.temp, 2.4f), flex(row.power, 1.0f), flex(row.fan, 1.0f)}, 22);
        devices_card_->set_row_visible(row.row, false);
    }
    add_item(devices_card_);
    detail_items_.push_back(devices_card_);

    problems_card_ = make<Card>("Recent warnings and errors");
    problems_card_->set_collapsible(true);
    for (auto& label : problem_labels_) {
        label = make<TextLabel>("", p.dim, kFontSmall + 1);
        problems_card_->add_row({flex(label)}, 20);
    }
    add_item(problems_card_);
    detail_items_.push_back(problems_card_);

    const auto on_card_resized = [this] {
        relayout();
        redraw();
    };
    for (Card* card : {chart_card_, hardware_card_, devices_card_, problems_card_, panels_[0].card, panels_[1].card}) card->set_on_resize(on_card_resized);
    panels_[1].card->hide();
    apply_mode();
}

void DashboardPage::apply_mode() {
    const bool advanced = app_.settings.ui_mode == "advanced";
    hero_->set_widget_hidden(details_button_, advanced);
    apply_details();
}

void DashboardPage::apply_details() {
    const bool advanced = app_.settings.ui_mode == "advanced";
    const bool show = advanced || details_shown_;
    for (Fl_Widget* item : detail_items_) {
        if (show) item->show();
        else item->hide();
    }
    if (last_session_count_ <= 1) panels_[1].card->hide();
    details_button_->copy_label(details_shown_ ? "Hide details" : "Show details");
    relayout();
    redraw();
}

TextLabel* DashboardPage::kv_row(Card* card, const std::string& key, const std::string& tip) {
    auto* key_label = make<TextLabel>(key, pal().dim, kFontSize);
    auto* value_label = make<TextLabel>("N/A", pal().text, kFontSize);
    set_tip(key_label, tip);
    set_tip(value_label, tip);
    card->add_row({fixed(key_label, 190), flex(value_label)}, 22);
    return value_label;
}

void DashboardPage::update_panel(SessionPanel& panel, const SessionStat* session, const std::string& title, bool first) {
    const Palette& p = pal();
    panel.card->set_title(title);
    if (!session) {
        const MinerConfig& config = app_.config();
        const SessionConfig& cfg = first ? config.main : config.cpu_session;
        std::string pool = cfg.pools.empty() ? "N/A" : endpoint_text(cfg.pools.front());
        panel.pool->set(pool, p.dim);
        panel.connection->set("Not connected", p.dim);
        panel.latency->set("N/A", p.dim);
        panel.difficulty->set("N/A", p.dim);
        panel.job->set("N/A", p.dim);
        panel.reconnects->set("N/A", p.dim);
        panel.last_share->set("N/A", p.dim);
        panel.worker->set("Idle", p.dim);
        return;
    }
    const MinerConfig& config = app_.config();
    const SessionConfig& cfg = (session->key == "cpu" && config.mode == DeviceMode::Dual) ? config.cpu_session : config.main;
    panel.pool->set(session->pool.empty() ? (cfg.pools.empty() ? "N/A" : endpoint_text(cfg.pools.front()) + " (from your settings)") : session->pool, p.text);
    Fl_Color conn_color = p.dim;
    switch (session->conn) {
        case ConnState::Authorized:
        case ConnState::Connected: conn_color = p.good; break;
        case ConnState::Backup: conn_color = p.warn; break;
        case ConnState::Reconnecting:
        case ConnState::Paused: conn_color = p.bad; break;
        case ConnState::Connecting: conn_color = p.warn; break;
        case ConnState::Unknown: conn_color = p.dim; break;
    }
    panel.connection->set(session->conn == ConnState::Unknown ? "Waiting for the pool" : conn_state_name(session->conn), conn_color);
    const double latency = app_.latency_ms.load();
    if (first && latency >= 0) panel.latency->set(format_fixed(latency, 0) + " ms (TCP connect)", p.text);
    else if (!app_.settings.measure_latency) panel.latency->set("N/A (turned off in Settings)", p.dim);
    else panel.latency->set(first ? "N/A (not measured yet)" : "N/A (first session only)", p.dim);
    if (session->hashes_per_share > 0) panel.difficulty->set("~" + si_count(session->hashes_per_share) + " hashes/share", p.text);
    else panel.difficulty->set("N/A", p.dim);
    if (!session->job_id.empty()) {
        std::string job = session->job_id.size() > 18 ? session->job_id.substr(0, 18) + "..." : session->job_id;
        if (session->height >= 0) job += "  (height " + std::to_string(session->height) + ")";
        panel.job->set(job, p.text);
    } else {
        panel.job->set("N/A", p.dim);
    }
    panel.reconnects->set(std::to_string(session->reconnects) + (session->failovers ? ", " + std::to_string(session->failovers) + " switch(es) to a backup pool" : std::string()),
                          session->reconnects ? p.warn : p.text);
    if (session->has_last_accept) {
        const double ago = std::chrono::duration<double>(Clock::now() - session->last_accept_time).count();
        panel.last_share->set(seconds_ago_text(ago), p.text);
    } else {
        panel.last_share->set("None yet", p.dim);
    }
    Fl_Color worker_color = p.dim;
    switch (session->worker) {
        case WorkerState::Mining: worker_color = p.good; break;
        case WorkerState::Preparing: worker_color = p.warn; break;
        case WorkerState::Paused: worker_color = p.warn; break;
        case WorkerState::Failed: worker_color = p.bad; break;
        case WorkerState::Idle: worker_color = p.dim; break;
    }
    std::string worker = worker_state_name(session->worker);
    if (session->worker == WorkerState::Preparing && !session->phase.empty()) worker += ": " + session->phase;
    if (session->throttled) worker += " (thermal throttle active)";
    panel.worker->set(worker, worker_color);
}

void DashboardPage::update_hardware(const MiningData& data, const MiningStatus& status) {
    const Palette& p = pal();
    const bool running = status.state == MiningState::Running || status.state == MiningState::Stopping;
    const SystemSample& sys = app_.system_sample;
    hw_cpu_->set(sys.cpu_percent >= 0 ? format_fixed(sys.cpu_percent, 0) + " %" : "N/A", sys.cpu_percent >= 0 ? p.text : p.dim);
    const ProcessSample& miner = app_.miner_sample;
    if (running && miner.valid && miner.cpu_percent >= 0) hw_miner_cpu_->set(format_fixed(miner.cpu_percent, 0) + " % of all logical CPUs", p.text);
    else hw_miner_cpu_->set(running ? "Measuring..." : "N/A (not mining)", p.dim);
    if (running && miner.valid && miner.working_set) hw_miner_ram_->set(format_bytes(miner.working_set), p.text);
    else hw_miner_ram_->set("N/A (not mining)", p.dim);
    hw_gpu_use_->set("N/A (not reported by the engine)", p.dim);
    hw_gpu_mem_->set("N/A (not reported by the engine)", p.dim);
    const CpuSensors& cpu = app_.cpu_sensors;
    if (running && cpu.temp_ok) hw_cpu_temp_->set(format_fixed(cpu.temp_c, 0) + " C", p.text);
    else hw_cpu_temp_->set(running ? "N/A (no sensor available to this program)" : "N/A", p.dim);
    if (running && cpu.power_ok) hw_cpu_power_->set(format_fixed(cpu.power_w, 0) + " W (CPU package)", p.text);
    else hw_cpu_power_->set(running ? "N/A (no sensor available to this program)" : "N/A", p.dim);
    int threads = -1;
    for (const auto& session : data.sessions)
        if (session.key == "cpu" || threads < 0) threads = std::max(threads, session.threads);
    if (running && threads > 0) hw_cpu_threads_->set(std::to_string(threads) + (app_.sys_monitor.logical_cpus() ? " of " + std::to_string(app_.sys_monitor.logical_cpus()) + " logical CPUs" : std::string()), p.text);
    else hw_cpu_threads_->set(running ? "N/A (not announced by the engine)" : "N/A", p.dim);

    int edge = -1, hot = -1, mem = -1, power = 0, rpm = -1, core_clock = -1, mem_clock = -1;
    double fan = -1.0;
    bool has_power = false;
    for (const auto& session : data.sessions) {
        for (const auto& device : session.devices) {
            if (!device.hw.present) continue;
            edge = std::max(edge, device.hw.temp_edge);
            hot = std::max(hot, device.hw.temp_hotspot);
            mem = std::max(mem, device.hw.temp_mem);
            if (device.hw.power_w >= 0) {
                power += device.hw.power_w;
                has_power = true;
            }
            fan = std::max(fan, device.hw.fan_pct);
            core_clock = std::max(core_clock, device.hw.core_mhz);
            mem_clock = std::max(mem_clock, device.hw.mem_mhz);
            rpm = std::max(rpm, device.hw.fan_rpm);
        }
    }
    if (edge >= 0 || hot >= 0 || mem >= 0) {
        Fl_Color color = p.good;
        if (edge >= app_.config().temp_limit - 8 || hot >= app_.config().temp_limit_hotspot - 8) color = p.warn;
        if (edge >= app_.config().temp_limit || hot >= app_.config().temp_limit_hotspot) color = p.bad;
        hw_gpu_temp_->set(std::to_string(edge) + " C edge, " + std::to_string(hot) + " C junction, " + std::to_string(mem) + " C memory", color);
    } else {
        hw_gpu_temp_->set(running ? "N/A (only AMD GPUs report temperature)" : "N/A", p.dim);
    }
    hw_power_->set(has_power ? std::to_string(power) + " W (reported by the GPU driver)" : (running ? "N/A (only AMD GPUs report power)" : "N/A"), has_power ? p.text : p.dim);
    if (core_clock >= 0 || mem_clock >= 0)
        hw_gpu_clock_->set("core " + (core_clock >= 0 ? std::to_string(core_clock) + " MHz" : std::string("N/A")) + ", memory " + (mem_clock >= 0 ? std::to_string(mem_clock) + " MHz" : std::string("N/A")), p.text);
    else hw_gpu_clock_->set(running ? "N/A (only AMD GPUs report clocks)" : "N/A", p.dim);
    if (fan >= 0) hw_fan_->set(format_fixed(fan, 0) + " %" + (rpm > 0 ? ", " + std::to_string(rpm) + " RPM" : std::string()), p.text);
    else hw_fan_->set(running ? "N/A (only AMD GPUs report fan speed)" : "N/A", p.dim);

    const SessionStat* gpu_session = nullptr;
    const SessionStat* cpu_session = nullptr;
    if (running) {
        for (const auto& item : data.sessions) {
            if (item.key == "cpu") cpu_session = &item;
            else if (!gpu_session) gpu_session = &item;
        }
    }
    const int sensor_state = (gpu_session ? 1 : 0) | (cpu_session ? 2 : 0);
    if (sensor_state != sensors_state_) {
        sensors_state_ = sensor_state;
        sensors_card_->set_row_visible(sensors_note_row_, sensor_state == 0);
        sensors_card_->set_row_visible(sensors_gpu_row_, (sensor_state & 1) != 0);
        sensors_card_->set_row_visible(sensors_cpu_row_, (sensor_state & 2) != 0);
        relayout();
    }
    if (gpu_session) sensors_gpu_->set("GPU   " + format_gpu_line(aggregate_gpu(*gpu_session)));
    if (cpu_session)
        sensors_cpu_->set("CPU   " + format_cpu_line(cpu_session->threads, app_.sys_monitor.logical_cpus(), miner.valid ? miner.cpu_percent : -1.0, cpu));
}

void DashboardPage::update_devices(const MiningData& data) {
    const Palette& p = pal();
    size_t used = 0;
    for (const auto& session : data.sessions) {
        for (const auto& device : session.devices) {
            if (used >= device_rows_.size()) break;
            DeviceRow& row = device_rows_[used++];
            std::string name = device.name.empty() ? device.id : device.name;
            if (data.sessions.size() > 1) name += session.key == "cpu" ? "  [CPU session]" : "  [GPU session]";
            row.name->set(name, p.text);
            Fl_Color state_color = p.dim;
            if (device.state == "mining") state_color = p.good;
            else if (device.state == "preparing") state_color = p.warn;
            else if (device.state == "failed") state_color = p.bad;
            row.state->set(capitalise(device.state), state_color);
            row.rate->set(device.hps >= 0 ? format_hashrate(device.hps) : "N/A", device.hps >= 0 ? p.text : p.dim);
            if (device.hw.present && device.hw.temp_edge >= 0)
                row.temp->set(std::to_string(device.hw.temp_edge) + " / " + std::to_string(device.hw.temp_hotspot) + " / " + std::to_string(device.hw.temp_mem) + " C", p.text);
            else row.temp->set("N/A", p.dim);
            row.power->set(device.hw.present && device.hw.power_w >= 0 ? std::to_string(device.hw.power_w) + " W" : "N/A", device.hw.present ? p.text : p.dim);
            row.fan->set(device.hw.present && device.hw.fan_pct >= 0 ? format_fixed(device.hw.fan_pct, 0) + " %" : "N/A", device.hw.present ? p.text : p.dim);
        }
    }
    for (size_t i = 0; i < device_rows_.size(); ++i) devices_card_->set_row_visible(device_rows_[i].row, i < used);
    if (static_cast<int>(used) != last_device_count_) {
        last_device_count_ = static_cast<int>(used);
        relayout();
        redraw();
    }
}

void DashboardPage::update_problems(const MiningData& data) {
    const Palette& p = pal();
    size_t shown = 0;
    for (auto it = data.events.rbegin(); it != data.events.rend() && shown < problem_labels_.size(); ++it, ++shown) {
        const Fl_Color color = it->level == LineLevel::Error ? p.bad : p.warn;
        std::string text = it->text.size() > 150 ? it->text.substr(0, 147) + "..." : it->text;
        problem_labels_[shown]->set(clock_text(it->wall_time) + "   " + text, color);
    }
    if (shown == 0) problem_labels_[0]->set("No warnings or errors in this run.", p.dim);
    for (size_t i = (shown == 0 ? 1 : shown); i < problem_labels_.size(); ++i) problem_labels_[i]->set("", p.dim);
}

void DashboardPage::refresh(const MiningData& data, const MiningStatus& status) {
    const Palette& p = pal();
    const MinerConfig& config = app_.config();

    std::vector<const SessionStat*> sessions;
    for (const auto& s : data.sessions)
        if (s.key != "cpu") sessions.push_back(&s);
    for (const auto& s : data.sessions)
        if (s.key == "cpu") sessions.push_back(&s);

    std::string title = coin_text(config.main) + " on " + device_mode_text(config);
    if (config.mode == DeviceMode::Dual) title = coin_name(config.main) + " on GPU + " + coin_name(config.cpu_session) + " on CPU";
    hero_title_->set(title);
    std::string sub;
    if (status.state == MiningState::Running || status.state == MiningState::Starting) sub = status.message;
    else if (status.state == MiningState::Failed || status.state == MiningState::Stopped) sub = status.message;
    else sub = "Set up your wallet and pool on the Mining page, then press Start.";
    hero_sub_->set(sub, status.state == MiningState::Failed ? p.bad : p.dim);
    const bool active = status.state == MiningState::Starting || status.state == MiningState::Running || status.state == MiningState::Stopping;

    const bool live = active && !sessions.empty() && sessions[0]->has_status;
    const SessionStat* first = sessions.empty() ? nullptr : sessions[0];
    const SessionStat* second = sessions.size() > 1 ? sessions[1] : nullptr;
    if (live) {
        rate_card_->set(format_hashrate(first->hps), second && second->hps >= 0 ? "+ " + format_hashrate(second->hps) + " (CPU)" : "last 10 seconds", p.text);
        avg_card_->set(format_hashrate(first->avg_hps), second && second->avg_hps >= 0 ? "+ " + format_hashrate(second->avg_hps) + " (CPU)" : "since start");
        peak_card_->set(format_hashrate(first->peak_hps), second && second->peak_hps > 0 ? "+ " + format_hashrate(second->peak_hps) + " (CPU)" : "best 10 s sample");
        const uint64_t accepted = std::max(first->accepted, first->events_accepted);
        const uint64_t rejected = std::max(first->rejected, first->events_rejected);
        const double total = static_cast<double>(accepted + rejected);
        std::string acc_sub = rejected ? std::to_string(rejected) + " rejected" : "none rejected";
        if (second) acc_sub = "CPU: " + std::to_string(std::max(second->accepted, second->events_accepted));
        accepted_card_->set(std::to_string(accepted), acc_sub, p.good);
        std::string rej_sub = total > 0 ? format_fixed(100.0 * static_cast<double>(rejected) / total, 1) + " % of answered" : "none answered yet";
        if (second) rej_sub = "CPU: " + std::to_string(std::max(second->rejected, second->events_rejected));
        rejected_card_->set(std::to_string(rejected), rej_sub, rejected ? p.bad : p.text);
        submitted_card_->set(std::to_string(first->submitted), second ? "CPU: " + std::to_string(second->submitted) : "sent to the pool");
        stale_card_->set("N/A", "not reported by the engine", p.dim);
        if (first->has_last_accept) {
            const double ago = std::chrono::duration<double>(Clock::now() - first->last_accept_time).count();
            last_share_card_->set(seconds_ago_text(ago), "from the miner log");
        } else {
            last_share_card_->set("None yet", "waiting for a share", p.dim);
        }
        Fl_Color conn_color = p.dim;
        switch (first->conn) {
            case ConnState::Authorized:
            case ConnState::Connected: conn_color = p.good; break;
            case ConnState::Backup:
            case ConnState::Connecting: conn_color = p.warn; break;
            case ConnState::Reconnecting:
            case ConnState::Paused: conn_color = p.bad; break;
            case ConnState::Unknown: conn_color = p.dim; break;
        }
        conn_card_->set(first->conn == ConnState::Unknown ? "Waiting" : conn_state_name(first->conn), first->pool.empty() ? "" : first->pool, conn_color);
    } else {
        const char* idle_sub = active ? "waiting for the first report" : "not mining";
        const bool preparing = active && first && first->worker == WorkerState::Preparing;
        rate_card_->set(preparing ? "Preparing" : "-", idle_sub, p.dim);
        avg_card_->set("-", idle_sub, p.dim);
        peak_card_->set(first && first->peak_hps > 0 ? format_hashrate(first->peak_hps) : "-", active ? "best 10 s sample" : "last run", first && first->peak_hps > 0 ? p.text : p.dim);
        accepted_card_->set(first ? std::to_string(std::max(first->accepted, first->events_accepted)) : "-", active ? "" : "last run", first ? p.good : p.dim);
        rejected_card_->set(first ? std::to_string(std::max(first->rejected, first->events_rejected)) : "-", active ? "" : "last run", p.text);
        submitted_card_->set(first ? std::to_string(first->submitted) : "-", active ? "" : "last run", p.dim);
        stale_card_->set("N/A", "not reported by the engine", p.dim);
        last_share_card_->set("-", "", p.dim);
        conn_card_->set(active ? "Connecting" : "-", active ? "" : "not mining", active ? p.warn : p.dim);
    }
    if (status.state == MiningState::Running || status.state == MiningState::Stopping) {
        const auto seconds = std::chrono::duration_cast<std::chrono::seconds>(Clock::now() - status.started);
        uptime_card_->set(format_duration(seconds), "since the engine started");
    } else {
        uptime_card_->set("-", "not mining", p.dim);
    }

    const size_t shown_sessions = std::max<size_t>(1, sessions.size());
    chart_a_->clear();
    chart_b_->clear();
    for (size_t i = 0; i < std::min<size_t>(2, sessions.size()); ++i) {
        const auto it = data.history.find(sessions[i]->key);
        std::vector<HistoryPoint> points;
        if (it != data.history.end()) points.assign(it->second.begin(), it->second.end());
        LineChart* chart = i == 0 ? chart_a_ : chart_b_;
        const bool is_cpu = sessions[i]->key == "cpu";
        const Fl_Color color = is_cpu ? p.good : p.accent;
        const std::string label = (shown_sessions > 1 ? (is_cpu ? "CPU session" : "GPU session") : std::string("Hashrate")) +
                                  (sessions[i]->algo.empty() ? std::string() : "  -  " + algo_display_name(sessions[i]->algo)) +
                                  (sessions[i]->hps >= 0 ? "  -  now " + format_hashrate(sessions[i]->hps) : std::string());
        chart->set_title(label);
        chart->set_series(points, color);
    }
    if (sessions.empty()) chart_a_->set_title("Hashrate (no data yet)");
    const bool two = sessions.size() > 1;
    const int sessions_now = static_cast<int>(sessions.size());
    if (sessions_now != last_session_count_) {
        last_session_count_ = sessions_now;
        chart_card_->set_row_visible(chart_b_row_, two);
        const bool details_open = app_.settings.ui_mode == "advanced" || details_shown_;
        if (two && details_open) panels_[1].card->show();
        else panels_[1].card->hide();
        relayout();
        redraw();
    }

    update_panel(panels_[0], first, first ? (second ? "GPU session: pool and network" : "Pool and network") : "Pool and network", true);
    if (second) update_panel(panels_[1], second, "CPU session: pool and network", false);

    update_hardware(data, status);
    update_devices(data);
    update_problems(data);
    last_running_ = active;
}

}
