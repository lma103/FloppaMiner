#include "ui/page_mining.hpp"

#include <FL/Fl_Native_File_Chooser.H>
#include <FL/fl_draw.H>

#include <algorithm>

#include "core/catalog.hpp"
#include "core/paths.hpp"
#include "core/text.hpp"
#include "ui/form.hpp"

namespace floppa::gui::ui {
namespace {

bool parse_field_int(Fl_Input* input, int lo, int hi, int& out, bool allow_auto = false, bool allow_blank = false) {
    const std::string text = trim(input->value());
    bool ok = false;
    int value = 0;
    if (allow_auto && (to_lower(text) == "auto" || (allow_blank && text.empty()))) {
        ok = true;
        value = 0;
    } else if (allow_blank && (text.empty() || to_lower(text) == "recommended")) {
        ok = true;
        value = 0;
    } else {
        ok = parse_int(text, value) && value >= lo && value <= hi;
    }
    input->textcolor(ok ? pal().text : pal().bad);
    input->redraw();
    if (ok) out = value;
    return ok;
}

const CoinInfo* current_coin(const SessionConfig& session) { return find_coin(session.coin); }

}

PoolEditor::PoolEditor(std::function<std::vector<std::string>&()> accessor, std::function<void()> changed)
    : accessor_(std::move(accessor)), changed_(std::move(changed)) {
    const Palette& p = pal();
    list = make<Fl_Hold_Browser>(0, 0, 100, 110);
    list->color(p.input);
    list->textcolor(p.text);
    list->textfont(font_regular());
    list->textsize(kFontSize);
    list->selection_color(mix(p.input, p.accent, 0.45f));
    set_tip(list, "The first pool is used first. The others are backups: the miner switches to the next one after repeated connection failures.");
    input = new_input("Pool address, for example stratum+ssl://pool.example.com:3333");
    input->maximum_size(300);
    add = make<FlatButton>("Add", ButtonKind::Secondary);
    remove = make<FlatButton>("Remove", ButtonKind::Secondary);
    up = make<FlatButton>("Up", ButtonKind::Secondary);
    down = make<FlatButton>("Down", ButtonKind::Secondary);

    add->callback([](Fl_Widget*, void* data) {
        auto* self = static_cast<PoolEditor*>(data);
        const std::string url = trim(self->input->value());
        if (url.empty()) return;
        self->accessor_().push_back(url);
        self->input->value("");
        self->load();
        self->list->select(static_cast<int>(self->accessor_().size()));
        self->changed_();
    }, this);
    remove->callback([](Fl_Widget*, void* data) {
        auto* self = static_cast<PoolEditor*>(data);
        const int line = self->list->value();
        auto& pools = self->accessor_();
        if (line < 1 || line > static_cast<int>(pools.size())) return;
        pools.erase(pools.begin() + (line - 1));
        self->load();
        self->changed_();
    }, this);
    up->callback([](Fl_Widget*, void* data) {
        auto* self = static_cast<PoolEditor*>(data);
        const int line = self->list->value();
        auto& pools = self->accessor_();
        if (line < 2 || line > static_cast<int>(pools.size())) return;
        std::swap(pools[static_cast<size_t>(line - 1)], pools[static_cast<size_t>(line - 2)]);
        self->load();
        self->list->select(line - 1);
        self->changed_();
    }, this);
    down->callback([](Fl_Widget*, void* data) {
        auto* self = static_cast<PoolEditor*>(data);
        const int line = self->list->value();
        auto& pools = self->accessor_();
        if (line < 1 || line >= static_cast<int>(pools.size())) return;
        std::swap(pools[static_cast<size_t>(line - 1)], pools[static_cast<size_t>(line)]);
        self->load();
        self->list->select(line + 1);
        self->changed_();
    }, this);
    input->callback([](Fl_Widget*, void*) {}, this);
}

void PoolEditor::add_to(Card& card) {
    card.add_row({flex(list)}, 112);
    card.add_row({flex(input), fixed(add, 70), fixed(remove, 84), fixed(up, 54), fixed(down, 66)}, 30);
}

void PoolEditor::load() {
    const int selected = list->value();
    list->clear();
    const auto& pools = accessor_();
    for (size_t i = 0; i < pools.size(); ++i) {
        std::string line = std::to_string(i + 1) + ".  " + pools[i];
        if (i == 0) line += "   (primary)";
        std::string reason;
        if (!valid_pool_url(pools[i], &reason)) line += "   [invalid: " + reason + "]";
        else if (plaintext_pool(pools[i])) line += "   [unencrypted]";
        list->add(("@." + line).c_str());
    }
    if (selected > 0 && selected <= list->size()) list->select(selected);
}

void PoolEditor::set_enabled(bool enabled) {
    for (Fl_Widget* w : std::initializer_list<Fl_Widget*>{list, input, add, remove, up, down}) {
        if (enabled) w->activate();
        else w->deactivate();
    }
}

MiningPage::MiningPage(App& app, UiHost& host) : app_(app), host_(host) {
    build_header();
    build_advanced();
    build_command();
    load_from_config();
    apply_ui_mode();
}

void MiningPage::on(Fl_Widget* widget, Handler handler, bool live) {
    handlers_.push_back(std::make_unique<std::pair<MiningPage*, Handler>>(this, std::move(handler)));
    widget->callback([](Fl_Widget* w, void* data) {
        auto* pair = static_cast<std::pair<MiningPage*, Handler>*>(data);
        if (pair->first->loading_) return;
        pair->second(w);
    }, handlers_.back().get());
    if (live) widget->when(FL_WHEN_CHANGED);
}

void MiningPage::edited() {
    touched_ = true;
    host_.config_edited();
    update_validation();
    update_command_preview();
    update_wallet_notes();
    relayout_all();
}

void MiningPage::relayout_all() {
    relayout();
    redraw();
}

void MiningPage::build_header() {
    const Palette& p = pal();
    running_note_ = make<TextLabel>("Mining is running. Stop it to change these settings.", p.warn, kFontSize);
    add_item(running_note_);
    running_note_->hide();

    issues_card_ = make<Card>("Things to fix before you start");
    for (auto& label : issue_labels_) {
        label = make<TextLabel>("", p.bad, kFontSize);
        issues_card_->add_row({flex(label)}, 22);
    }
    add_item(issues_card_);
    issues_card_->hide();

}

void MiningPage::build_advanced() {
    const Palette& p = pal();

    a_devices_ = make<Card>("Algorithm and devices");
    a_mode_ = make<SegmentedToggle>(std::vector<std::string>{"GPU", "CPU", "CPU + GPU", "Dual (2 coins)"});
    on(a_mode_, [this](Fl_Widget*) {
        static const DeviceMode modes[] = {DeviceMode::Gpu, DeviceMode::Cpu, DeviceMode::Both, DeviceMode::Dual};
        MinerConfig& config = app_.config();
        config.mode = modes[a_mode_->selected()];
        if (config.mode == DeviceMode::Dual && config.cpu_session.algo.empty()) apply_coin(config.cpu_session, "XMR");
        load_from_config();
        edited();
    }, false);
    set_tip(a_mode_, "GPU or CPU alone. CPU + GPU: both devices work on the same coin. Dual (2 coins): a GPU coin and a CPU coin at the same time, in one process.");
    a_devices_->add_row({fixed(row_label("Mining mode"), 150), flex(a_mode_)}, 32);

    a_algo_ = new_choice("The mining algorithm. Only algorithms compiled into the miner are listed.");
    on(a_algo_, [this](Fl_Widget*) {
        const std::string text = a_algo_->text() ? a_algo_->text() : "";
        const auto sep = text.find("  ");
        const std::string id = to_lower(text.substr(0, sep));
        MinerConfig& config = app_.config();
        config.main.algo = id;
        const CoinInfo* coin = current_coin(config.main);
        if (coin && coin->algo != normalize_algo_id(id)) config.main.coin.clear();
        load_from_config();
        edited();
    }, false);
    a_devices_->add_row({fixed(row_label("Algorithm"), 150), flex(a_algo_)}, 30);

    a_preset_ = new_choice("Loads the verified pools and login style of a coin. Choose Custom to keep your own pools.");
    on(a_preset_, [this](Fl_Widget*) {
        const auto coins = coins_for_algo(app_.config().main.algo);
        const int idx = a_preset_->value() - 1;
        if (idx < 0 || idx >= static_cast<int>(coins.size())) {
            app_.config().main.coin.clear();
        } else {
            SessionConfig& main = app_.config().main;
            const std::string wallet = main.wallet;
            apply_coin(main, coins[static_cast<size_t>(idx)]->symbol);
            main.wallet = wallet;
        }
        load_from_config();
        edited();
    }, false);
    a_devices_->add_row({fixed(row_label("Coin preset"), 150), flex(a_preset_)}, 30);

    a_backend_ = new_choice("auto prefers CUDA for NVIDIA cards and OpenCL otherwise. An explicit choice never falls back silently.");
    choice_add(a_backend_, "auto");
    choice_add(a_backend_, "opencl");
    choice_add(a_backend_, "cuda");
    on(a_backend_, [this](Fl_Widget*) {
        app_.config().backend = a_backend_->text();
        edited();
    }, false);
    ar_backend_ = a_devices_->add_row({fixed(row_label("GPU backend"), 150), flex(a_backend_)}, 30);

    a_gpu_devices_ = new_input("all, or the device numbers shown on the Hardware page, separated by commas (for example 0,1).");
    on(a_gpu_devices_, [this](Fl_Widget*) {
        const std::string text = trim(a_gpu_devices_->value());
        app_.config().gpu_devices = text.empty() ? "all" : text;
        edited();
    });
    ar_gpu_devices_ = a_devices_->add_row({fixed(row_label("GPU devices"), 150), flex(a_gpu_devices_), fixed(note_label("all, or 0,1,..."), 120)}, 30);

    a_intensity_ = new_slider("GPU: how much of each batch is used (1-100). CPU: share of the usable CPU threads when threads are Auto.");
    a_intensity_text_ = make<TextLabel>("", p.text, kFontSize, true);
    on(a_intensity_, [this](Fl_Widget*) {
        app_.config().intensity = static_cast<int>(a_intensity_->value());
        update_intensity_label();
        edited();
    });
    ar_intensity_ = a_devices_->add_row({fixed(row_label("Intensity"), 150), flex(a_intensity_), fixed(a_intensity_text_, 150)}, 30);
    add_item(a_devices_);

    a_pools_ = make<Card>("Pools");
    pool_editor_ = std::make_unique<PoolEditor>([this]() -> std::vector<std::string>& { return app_.config().main.pools; }, [this] { edited(); });
    pool_editor_->add_to(*a_pools_);
    a_pool_defaults_ = make<FlatButton>("Use the recommended pools of the coin preset", ButtonKind::Ghost);
    a_pool_defaults_->callback([](Fl_Widget*, void* data) {
        auto* self = static_cast<MiningPage*>(data);
        SessionConfig& main = self->app_.config().main;
        const CoinInfo* coin = current_coin(main);
        if (!coin) {
            self->host_.notify(MessageBar::Kind::Info, "Choose a coin preset first: this button reloads the verified pools of that coin.");
            return;
        }
        const std::string wallet = main.wallet;
        apply_coin(main, coin->symbol);
        main.wallet = wallet;
        self->load_from_config();
        self->edited();
    }, this);
    a_pools_->add_row({fixed(a_pool_defaults_, 340)}, 30);
    add_item(a_pools_);

    a_account_ = make<Card>("Account");
    a_wallet_ = new_input("The public address that receives your rewards.");
    on(a_wallet_, [this](Fl_Widget*) {
        app_.config().main.wallet = trim(a_wallet_->value());
        const std::string& coin = app_.config().main.coin;
        if (!coin.empty()) app_.settings.wallets[coin] = app_.config().main.wallet;
        edited();
    });
    a_account_->add_row({fixed(row_label("Wallet address"), 150), flex(a_wallet_)}, 30);
    a_wallet_status_ = note_label();
    a_account_->add_row({fixed(row_label(""), 150), flex(a_wallet_status_)}, 20);
    a_worker_ = new_input("A name for this machine, shown on the pool's dashboard. Letters, digits, - and _ only.");
    on(a_worker_, [this](Fl_Widget*) {
        app_.config().main.worker = trim(a_worker_->value());
        edited();
    });
    a_account_->add_row({fixed(row_label("Worker name"), 150), flex(a_worker_)}, 30);
    a_password_ = make<Fl_Secret_Input>(0, 0, 100, 28);
    style_input(a_password_);
    a_password_->when(FL_WHEN_CHANGED);
    set_tip(a_password_, "The pool password. Most pools ignore it and expect x. It is only saved in a profile if you tick the box below.");
    on(a_password_, [this](Fl_Widget*) {
        app_.config().main.password = a_password_->value();
        edited();
    });
    a_account_->add_row({fixed(row_label("Pool password"), 150), flex(a_password_)}, 30);
    a_login_style_ = new_choice("How the wallet and worker are sent to the pool. Monero pools expect the worker name in the password field.");
    choice_add(a_login_style_, "wallet.worker as the user name");
    choice_add(a_login_style_, "wallet as the user name, worker name as the password");
    choice_add(a_login_style_, "wallet only (no worker name)");
    on(a_login_style_, [this](Fl_Widget*) {
        static const LoginStyle styles[] = {LoginStyle::WalletDotWorker, LoginStyle::WalletWithWorkerPassword, LoginStyle::WalletOnly};
        app_.config().main.login_style = styles[std::clamp(a_login_style_->value(), 0, 2)];
        edited();
    }, false);
    a_account_->add_row({fixed(row_label("Login format"), 150), flex(a_login_style_)}, 30);
    a_save_password_ = new_check("Save the pool password inside saved profiles", "Off by default so that secrets are not kept on disk.");
    on(a_save_password_, [this](Fl_Widget*) {
        app_.config().save_password = a_save_password_->value() != 0;
        edited();
    }, false);
    a_account_->add_row({fixed(row_label(""), 150), flex(a_save_password_)}, 28);
    add_item(a_account_);

    a_second_ = make<Card>("Second session: CPU");
    a2_algo_ = new_choice("The algorithm mined by the CPU session.");
    on(a2_algo_, [this](Fl_Widget*) {
        const std::string text = a2_algo_->text() ? a2_algo_->text() : "";
        const std::string id = to_lower(text.substr(0, text.find("  ")));
        SessionConfig& cpu = app_.config().cpu_session;
        cpu.algo = id;
        const CoinInfo* coin = current_coin(cpu);
        if (coin && coin->algo != normalize_algo_id(id)) cpu.coin.clear();
        load_from_config();
        edited();
    }, false);
    a_second_->add_row({fixed(row_label("Algorithm"), 150), flex(a2_algo_)}, 30);
    a2_preset_ = new_choice("Loads the verified pools and login style of a coin.");
    on(a2_preset_, [this](Fl_Widget*) {
        const auto coins = coins_for_algo(app_.config().cpu_session.algo);
        const int idx = a2_preset_->value() - 1;
        SessionConfig& cpu = app_.config().cpu_session;
        if (idx < 0 || idx >= static_cast<int>(coins.size())) {
            cpu.coin.clear();
        } else {
            const std::string wallet = cpu.wallet;
            apply_coin(cpu, coins[static_cast<size_t>(idx)]->symbol);
            cpu.wallet = wallet;
        }
        load_from_config();
        edited();
    }, false);
    a_second_->add_row({fixed(row_label("Coin preset"), 150), flex(a2_preset_)}, 30);
    pool_editor2_ = std::make_unique<PoolEditor>([this]() -> std::vector<std::string>& { return app_.config().cpu_session.pools; }, [this] { edited(); });
    pool_editor2_->add_to(*a_second_);
    a2_wallet_ = new_input("The public address that receives the rewards of the CPU session.");
    on(a2_wallet_, [this](Fl_Widget*) {
        app_.config().cpu_session.wallet = trim(a2_wallet_->value());
        edited();
    });
    a_second_->add_row({fixed(row_label("Wallet address"), 150), flex(a2_wallet_)}, 30);
    a2_wallet_status_ = note_label();
    a_second_->add_row({fixed(row_label(""), 150), flex(a2_wallet_status_)}, 20);
    a2_worker_ = new_input("A name for this machine, shown on the pool's dashboard.");
    on(a2_worker_, [this](Fl_Widget*) {
        app_.config().cpu_session.worker = trim(a2_worker_->value());
        edited();
    });
    a_second_->add_row({fixed(row_label("Worker name"), 150), flex(a2_worker_)}, 30);
    a2_password_ = make<Fl_Secret_Input>(0, 0, 100, 28);
    style_input(a2_password_);
    a2_password_->when(FL_WHEN_CHANGED);
    on(a2_password_, [this](Fl_Widget*) {
        app_.config().cpu_session.password = a2_password_->value();
        edited();
    });
    a_second_->add_row({fixed(row_label("Pool password"), 150), flex(a2_password_)}, 30);
    a2_login_style_ = new_choice("How the wallet and worker are sent to the pool.");
    choice_add(a2_login_style_, "wallet.worker as the user name");
    choice_add(a2_login_style_, "wallet as the user name, worker name as the password");
    choice_add(a2_login_style_, "wallet only (no worker name)");
    on(a2_login_style_, [this](Fl_Widget*) {
        static const LoginStyle styles[] = {LoginStyle::WalletDotWorker, LoginStyle::WalletWithWorkerPassword, LoginStyle::WalletOnly};
        app_.config().cpu_session.login_style = styles[std::clamp(a2_login_style_->value(), 0, 2)];
        edited();
    }, false);
    a_second_->add_row({fixed(row_label("Login format"), 150), flex(a2_login_style_)}, 30);
    add_item(a_second_);

    a_cpu_ = make<Card>("CPU settings");
    a_cpu_threads_ = new_input("auto, or a number of threads (1-1024). Auto follows the intensity and leaves the reserved threads free.");
    on(a_cpu_threads_, [this](Fl_Widget*) {
        int value = 0;
        if (parse_field_int(a_cpu_threads_, 1, 1024, value, true)) {
            app_.config().cpu_threads = value;
            edited();
        }
    });
    a_cpu_->add_row({fixed(row_label("Threads"), 150), flex(a_cpu_threads_), fixed(note_label("auto or 1-1024"), 120)}, 30);
    a_cpu_reserve_ = new_input("Threads left free for the system, the network and the GPU driver (0-1024).");
    on(a_cpu_reserve_, [this](Fl_Widget*) {
        int value = 0;
        if (parse_field_int(a_cpu_reserve_, 0, 1024, value)) {
            app_.config().cpu_reserve_threads = value;
            edited();
        }
    });
    a_cpu_->add_row({fixed(row_label("Reserved threads"), 150), flex(a_cpu_reserve_), fixed(note_label("0-1024"), 120)}, 30);
    a_cpu_mode_ = new_choice("Memory mode. Recommended uses the value verified for the coin. Full needs about 2.3 GiB for RandomX.");
    for (const char* item : {"recommended", "auto", "light", "full"}) choice_add(a_cpu_mode_, item);
    on(a_cpu_mode_, [this](Fl_Widget*) {
        app_.config().cpu_mode = a_cpu_mode_->text();
        edited();
    }, false);
    a_cpu_->add_row({fixed(row_label("Memory mode"), 150), flex(a_cpu_mode_)}, 30);
    a_cpu_memory_ = new_input("Hard limit for the dataset in MiB (64-1048576). Leave empty to use the recommended value.");
    on(a_cpu_memory_, [this](Fl_Widget*) {
        int value = 0;
        if (parse_field_int(a_cpu_memory_, 64, 1048576, value, false, true)) {
            app_.config().cpu_memory_limit = value;
            edited();
        }
    });
    a_cpu_->add_row({fixed(row_label("Memory limit (MiB)"), 150), flex(a_cpu_memory_), fixed(note_label("empty = recommended"), 150)}, 30);
    a_cpu_affinity_ = new_choice("Pin mining threads to CPU cores. none leaves scheduling to the operating system.");
    for (const char* item : {"none", "physical", "all"}) choice_add(a_cpu_affinity_, item);
    on(a_cpu_affinity_, [this](Fl_Widget*) {
        app_.config().cpu_affinity = a_cpu_affinity_->text();
        edited();
    }, false);
    a_cpu_->add_row({fixed(row_label("Core affinity"), 150), flex(a_cpu_affinity_)}, 30);
    a_cpu_tune_ = new_choice("RandomX only: measures thread counts once and remembers the best. Requires Auto threads and no affinity.");
    for (const char* item : {"off", "performance", "balanced", "efficiency"}) choice_add(a_cpu_tune_, item);
    on(a_cpu_tune_, [this](Fl_Widget*) {
        app_.config().cpu_tune = a_cpu_tune_->text();
        edited();
    }, false);
    a_cpu_->add_row({fixed(row_label("Auto-tuning"), 150), flex(a_cpu_tune_)}, 30);
    add_item(a_cpu_);

    a_thermal_ = make<Card>("GPU temperature limits");
    const auto temp_input = [this](Fl_Input*& field, int lo, int hi, int MinerConfig::*member, const std::string& tip) {
        field = new_input(tip);
        Fl_Input* captured = field;
        on(field, [this, captured, lo, hi, member](Fl_Widget*) {
            int value = 0;
            if (parse_field_int(captured, lo, hi, value)) {
                app_.config().*member = value;
                edited();
            }
        });
    };
    temp_input(a_temp_edge_, 30, 125, &MinerConfig::temp_limit, "Edge temperature limit in degrees Celsius (30-125). The card is throttled at this value.");
    temp_input(a_temp_hot_, 30, 125, &MinerConfig::temp_limit_hotspot, "Junction (hotspot) limit in degrees Celsius (30-125).");
    temp_input(a_temp_mem_, 30, 125, &MinerConfig::temp_limit_mem, "Memory junction limit in degrees Celsius (30-125).");
    temp_input(a_temp_margin_, 1, 40, &MinerConfig::temp_shutdown_margin, "Degrees past a limit at which the card is taken out of service (1-40).");
    a_thermal_->add_row({fixed(row_label("Edge limit (C)"), 150), flex(a_temp_edge_), fixed(row_label("Junction (C)"), 110), flex(a_temp_hot_)}, 30);
    a_thermal_->add_row({fixed(row_label("Memory (C)"), 150), flex(a_temp_mem_), fixed(row_label("Shutdown margin"), 110), flex(a_temp_margin_)}, 30);
    a_thermal_->add_row({flex(note_label("Applies to AMD GPUs, the only ones that report temperatures. Defaults: 85 / 100 / 105 C, margin 8."))}, 20);
    add_item(a_thermal_);

    a_tls_ = make<Card>("Encryption (TLS)");
    a_force_tls_ = new_check("Force TLS for every pool connection", "stratum+ssl:// pools already use TLS. This also forces it for stratum+tcp:// pools.");
    on(a_force_tls_, [this](Fl_Widget*) {
        app_.config().force_tls = a_force_tls_->value() != 0;
        edited();
    }, false);
    a_tls_->add_row({fixed(row_label(""), 150), flex(a_force_tls_)}, 28);
    a_cert_ = new_input("Optional client certificate (PEM) for private pools behind a proxy that requires one.");
    on(a_cert_, [this](Fl_Widget*) {
        app_.config().tls_client_cert = trim(a_cert_->value());
        edited();
    });
    auto* cert_browse = make<FlatButton>("Browse...", ButtonKind::Secondary);
    cert_browse->callback([](Fl_Widget*, void* data) {
        auto* self = static_cast<MiningPage*>(data);
        self->choose_file(self->a_cert_, "Choose the client certificate");
    }, this);
    a_tls_->add_row({fixed(row_label("Client certificate"), 150), flex(a_cert_), fixed(cert_browse, 100)}, 30);
    a_key_ = new_input("The private key that matches the client certificate.");
    on(a_key_, [this](Fl_Widget*) {
        app_.config().tls_client_key = trim(a_key_->value());
        edited();
    });
    auto* key_browse = make<FlatButton>("Browse...", ButtonKind::Secondary);
    key_browse->callback([](Fl_Widget*, void* data) {
        auto* self = static_cast<MiningPage*>(data);
        self->choose_file(self->a_key_, "Choose the client key");
    }, this);
    a_tls_->add_row({fixed(row_label("Client key"), 150), flex(a_key_), fixed(key_browse, 100)}, 30);
    add_item(a_tls_);

    a_solo_ = make<Card>("Solo mining (Etchash only)");
    a_solo_enable_ = new_check("Mine against my own node instead of a pool",
                               "No pool and no fee, but with one GPU a block can take months or years to find. The node must expose the eth RPC module and mine to your address.");
    a_solo_url_ = new_input("For example http://127.0.0.1:8545");
    on(a_solo_enable_, [this](Fl_Widget*) {
        MinerConfig& config = app_.config();
        if (a_solo_enable_->value()) {
            const std::string text = trim(a_solo_url_->value());
            config.solo_url = text.empty() ? "http://127.0.0.1:8545" : text;
            a_solo_url_->value(config.solo_url.c_str());
        } else {
            config.solo_url.clear();
        }
        edited();
    }, false);
    on(a_solo_url_, [this](Fl_Widget*) {
        if (a_solo_enable_->value()) app_.config().solo_url = trim(a_solo_url_->value());
        edited();
    });
    a_solo_->add_row({fixed(row_label(""), 150), flex(a_solo_enable_)}, 28);
    a_solo_->add_row({fixed(row_label("Node URL"), 150), flex(a_solo_url_)}, 30);
    add_item(a_solo_);

    a_alerts_ = make<Card>("Alerts");
    a_errorping_ = new_check("Play the Windows alert sound when a device reports an error", "Passes --errorping to the miner. Windows only.");
    on(a_errorping_, [this](Fl_Widget*) {
        app_.config().errorping = a_errorping_->value() != 0;
        edited();
    }, false);
    a_alerts_->add_row({fixed(row_label(""), 150), flex(a_errorping_)}, 28);
    add_item(a_alerts_);
    (void)p;
}

void MiningPage::build_command() {
    command_card_ = make<Card>("Command line preview");
    command_card_->set_collapsible(true);
    command_output_ = make<Fl_Multiline_Output>(0, 0, 100, 78);
    command_output_->color(pal().input);
    command_output_->textcolor(pal().text);
    command_output_->textfont(font_mono());
    command_output_->textsize(kFontSmall);
    command_output_->wrap(1);
    set_tip(command_output_, "Exactly what FloppaMiner will run. Arguments are passed to the miner one by one: nothing goes through a shell.");
    copy_masked_ = make<FlatButton>("Copy (wallet hidden)", ButtonKind::Secondary);
    copy_full_ = make<FlatButton>("Copy full command", ButtonKind::Secondary);
    copy_masked_->callback([](Fl_Widget*, void* data) {
        auto* self = static_cast<MiningPage*>(data);
        const std::string text = self->app_.command_text(true);
        if (!text.empty()) Fl::copy(text.c_str(), static_cast<int>(text.size()), 1);
    }, this);
    copy_full_->callback([](Fl_Widget*, void* data) {
        auto* self = static_cast<MiningPage*>(data);
        const std::string text = self->app_.command_text(false);
        if (text.empty()) return;
        Fl::copy(text.c_str(), static_cast<int>(text.size()), 1);
        self->host_.notify(MessageBar::Kind::Info, "The full command was copied. It contains your wallet address and pool password.");
    }, this);
    command_card_->add_row({flex(command_output_)}, 80);
    command_card_->add_row({fixed(copy_masked_, 190), fixed(copy_full_, 190), flex(note_label("The wallet and password are hidden in the preview."))}, 30);
    add_item(command_card_);
}

void MiningPage::choose_file(Fl_Input* target, const char* title) {
    Fl_Native_File_Chooser chooser;
    chooser.title(title);
    chooser.type(Fl_Native_File_Chooser::BROWSE_FILE);
    if (chooser.show() == 0 && chooser.filename()) {
        target->value(chooser.filename());
        target->do_callback();
    }
}

void MiningPage::set_choice_by_text(Fl_Choice* choice, const std::string& text) {
    for (int i = 0; i < choice->size() - 1; ++i) {
        const Fl_Menu_Item& item = choice->menu()[i];
        if (item.label() && text == item.label()) {
            choice->value(i);
            return;
        }
    }
    choice->value(0);
}

void MiningPage::fill_algo_choice(Fl_Choice* choice, bool cpu_side) {
    choice->clear();
    if (app_.engine.algorithms_ok) {
        for (const auto& algo : app_.engine.algorithms) {
            if (cpu_side && !algo.cpu) continue;
            std::string where = algo.cpu && algo.gpu ? "CPU and GPU" : (algo.cpu ? "CPU only" : "GPU only");
            choice_add(choice, algo.id + "  (" + algo_display_name(algo.id) + ", " + where + ")");
        }
    } else {
        for (const auto& algo : catalog_algorithms()) {
            if (cpu_side && !algo.cpu) continue;
            std::string where = algo.cpu && algo.gpu ? "CPU and GPU" : (algo.cpu ? "CPU only" : "GPU only");
            choice_add(choice, algo.id + "  (" + algo.name + ", " + where + ")");
        }
    }
}

void MiningPage::fill_preset_choice(Fl_Choice* choice, const std::string& algo) {
    choice->clear();
    choice_add(choice, "Custom (keep my pools and settings)");
    for (const auto* coin : coins_for_algo(algo)) choice_add(choice, coin->name + " (" + coin->symbol + ")");
}

void MiningPage::update_intensity_label() {
    a_intensity_text_->set(intensity_text(app_.config().intensity));
}

void MiningPage::show_problems() {
    touched_ = true;
    update_validation();
    relayout_all();
}

void MiningPage::note_hardware_changed() {
    loading_ = true;
    fill_algo_choice(a_algo_, false);
    fill_algo_choice(a2_algo_, true);
    loading_ = false;
    load_from_config();
    update_validation();
}

void MiningPage::load_from_config() {
    const bool was_loading = loading_;
    loading_ = true;
    const MinerConfig& config = app_.config();
    const Palette& p = pal();
    (void)p;

    a_mode_->selected(config.mode == DeviceMode::Gpu ? 0 : config.mode == DeviceMode::Cpu ? 1 : config.mode == DeviceMode::Both ? 2 : 3);
    fill_algo_choice(a_algo_, false);
    fill_algo_choice(a2_algo_, true);
    for (Fl_Choice* choice : {a_algo_, a2_algo_}) {
        const std::string& algo = choice == a_algo_ ? config.main.algo : config.cpu_session.algo;
        int index = 0;
        for (int i = 0; i < choice->size() - 1; ++i) {
            const char* label = choice->menu()[i].label();
            if (label && starts_with(label, normalize_algo_id(algo) + " ")) index = i;
        }
        choice->value(index);
    }
    fill_preset_choice(a_preset_, config.main.algo);
    {
        int index = 0;
        int i = 1;
        for (const auto* coin : coins_for_algo(config.main.algo)) {
            if (coin->symbol == config.main.coin) index = i;
            ++i;
        }
        a_preset_->value(index);
    }
    fill_preset_choice(a2_preset_, config.cpu_session.algo);
    {
        int index = 0;
        int i = 1;
        for (const auto* coin : coins_for_algo(config.cpu_session.algo)) {
            if (coin->symbol == config.cpu_session.coin) index = i;
            ++i;
        }
        a2_preset_->value(index);
    }
    set_choice_by_text(a_backend_, config.backend);
    a_gpu_devices_->value(config.gpu_devices.c_str());
    a_intensity_->value(config.intensity);
    pool_editor_->load();
    pool_editor2_->load();
    a_wallet_->value(config.main.wallet.c_str());
    a_worker_->value(config.main.worker.c_str());
    a_password_->value(config.main.password.c_str());
    a_login_style_->value(static_cast<int>(config.main.login_style));
    a_save_password_->value(config.save_password ? 1 : 0);
    a2_wallet_->value(config.cpu_session.wallet.c_str());
    a2_worker_->value(config.cpu_session.worker.c_str());
    a2_password_->value(config.cpu_session.password.c_str());
    a2_login_style_->value(static_cast<int>(config.cpu_session.login_style));
    a_cpu_threads_->value(config.cpu_threads == 0 ? "auto" : std::to_string(config.cpu_threads).c_str());
    a_cpu_reserve_->value(std::to_string(config.cpu_reserve_threads).c_str());
    set_choice_by_text(a_cpu_mode_, config.cpu_mode);
    a_cpu_memory_->value(config.cpu_memory_limit == 0 ? "" : std::to_string(config.cpu_memory_limit).c_str());
    set_choice_by_text(a_cpu_affinity_, config.cpu_affinity);
    set_choice_by_text(a_cpu_tune_, config.cpu_tune);
    a_temp_edge_->value(std::to_string(config.temp_limit).c_str());
    a_temp_hot_->value(std::to_string(config.temp_limit_hotspot).c_str());
    a_temp_mem_->value(std::to_string(config.temp_limit_mem).c_str());
    a_temp_margin_->value(std::to_string(config.temp_shutdown_margin).c_str());
    a_force_tls_->value(config.force_tls ? 1 : 0);
    a_cert_->value(config.tls_client_cert.c_str());
    a_key_->value(config.tls_client_key.c_str());
    a_solo_enable_->value(config.solo_url.empty() ? 0 : 1);
    if (!config.solo_url.empty()) a_solo_url_->value(config.solo_url.c_str());
    a_errorping_->value(config.errorping ? 1 : 0);

    for (Fl_Input* input : {a_cpu_threads_, a_cpu_reserve_, a_cpu_memory_, a_temp_edge_, a_temp_hot_, a_temp_mem_, a_temp_margin_}) input->textcolor(pal().text);

    update_intensity_label();
    loading_ = was_loading;
    update_validation();
    update_command_preview();
    update_wallet_notes();
    apply_ui_mode();
}

void MiningPage::update_wallet_notes() {
    const MinerConfig& config = app_.config();
    const Palette& p = pal();
    const auto wallet_text = [&](const SessionConfig& session, TextLabel* label) {
        if (session.wallet.empty()) {
            label->set(touched_ ? "Enter your wallet address." : "Your PUBLIC address, never a seed phrase or a private key.", touched_ ? p.warn : p.dim);
            return;
        }
        const auto issues = validate_wallet(session.coin, session.wallet);
        for (const auto& issue : issues)
            if (issue.severity == Severity::Error) {
                label->set(issue.message, p.bad);
                return;
            }
        for (const auto& issue : issues) {
            label->set(issue.message, p.warn);
            return;
        }
        static const char* checked[] = {"ETC", "RVN", "XMR"};
        bool known = false;
        for (const char* symbol : checked)
            if (session.coin == symbol) known = true;
        label->set(known ? "The address format looks valid." : "Address accepted (the format of this coin is not checked).", known ? p.good : p.dim);
    };
    wallet_text(config.main, a_wallet_status_);
    wallet_text(config.cpu_session, a2_wallet_status_);
}

void MiningPage::update_validation() {
    const Palette& p = pal();
    const auto issues = validate_config(app_.config(), app_.caps);
    bool any = false;
    size_t shown = 0;
    if (touched_) {
        for (const auto& issue : issues) {
            if (shown >= issue_labels_.size()) break;
            if (issue.severity == Severity::Warning && has_errors(issues)) continue;
            issue_labels_[shown]->set((issue.severity == Severity::Error ? "x  " : "!  ") + issue.message, issue.severity == Severity::Error ? p.bad : p.warn);
            ++shown;
            any = true;
        }
    }
    for (size_t i = shown; i < issue_labels_.size(); ++i) issue_labels_[i]->set("");
    for (size_t i = 0; i < issue_labels_.size(); ++i) issues_card_->set_row_visible(i, i < shown);
    if (any) issues_card_->show();
    else issues_card_->hide();
    update_wallet_notes();
}

void MiningPage::update_command_preview() {
    const BuildResult result = app_.build();
    std::string text;
    if (result.ok) text = app_.command_text(true);
    else text = "Fix the issues listed above to see the command.";
    command_output_->value(text.c_str());
}

void MiningPage::apply_ui_mode() {
    const bool advanced = app_.settings.ui_mode == "advanced";
    const MinerConfig& config = app_.config();
    const bool gpu = uses_gpu(config);
    const bool cpu = uses_cpu(config);
    for (Card* card : {a_devices_, a_pools_, a_account_, a_tls_, a_solo_}) {
        if (advanced) card->show();
        else card->hide();
    }
    a_second_->hide();
    a_cpu_->hide();
    a_thermal_->hide();
    a_alerts_->hide();
    if (advanced) {
        if (config.mode == DeviceMode::Dual) a_second_->show();
        if (cpu) a_cpu_->show();
        if (gpu) a_thermal_->show();
#if defined(_WIN32)
        a_alerts_->show();
#endif
        a_devices_->set_row_visible(ar_backend_, gpu);
        a_devices_->set_row_visible(ar_gpu_devices_, gpu);
        a_account_->set_title(config.mode == DeviceMode::Dual ? "Account: GPU session" : "Account");
        a_pools_->set_title(config.mode == DeviceMode::Dual ? "Pools: GPU session (first = primary, others = backups)" : "Pools (first = primary, others = backups)");
    }
    command_card_->set_collapsed(false);
    if (advanced) command_card_->show();
    else command_card_->hide();
    update_wallet_notes();
    relayout_all();
}

void MiningPage::refresh_state() {
    const bool active = app_.controller.active();
    for (Card* card : {a_devices_, a_pools_, a_account_, a_second_, a_cpu_, a_thermal_, a_tls_, a_solo_, a_alerts_}) {
        if (active) card->deactivate();
        else card->activate();
    }
    if (active) running_note_->show();
    else running_note_->hide();
    relayout_all();

}

}
