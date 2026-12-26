#include "ui/page_hardware.hpp"

#include "core/catalog.hpp"
#include "core/paths.hpp"
#include "core/text.hpp"

namespace floppa::gui::ui {

namespace {

std::string compact_features(const std::string& raw) {
    std::string present;
    std::string missing;
    size_t pos = 0;
    while (pos < raw.size()) {
        while (pos < raw.size() && raw[pos] == ' ') ++pos;
        size_t end = pos;
        while (end < raw.size() && raw[end] != ' ') ++end;
        const std::string token = raw.substr(pos, end - pos);
        pos = end;
        if (token.empty()) continue;
        const size_t eq = token.find('=');
        if (eq == std::string::npos) {
            present += (present.empty() ? "" : " ") + token;
        } else if (token.compare(eq, std::string::npos, "=1") == 0) {
            present += (present.empty() ? "" : " ") + token.substr(0, eq);
        } else if (token.compare(eq, std::string::npos, "=0") == 0) {
            missing += (missing.empty() ? "" : " ") + token.substr(0, eq);
        } else {
            present += (present.empty() ? "" : " ") + token;
        }
    }
    if (!missing.empty()) present += (present.empty() ? "" : "   ") + std::string("not available: ") + missing;
    return present.empty() ? raw : present;
}

}

TextLabel* HardwarePage::kv(Card* card, const std::string& key, const std::string& tip) {
    auto* key_label = make<TextLabel>(key, pal().dim, kFontSize);
    auto* value_label = make<TextLabel>("N/A", pal().text, kFontSize);
    if (!tip.empty()) {
        set_tip(key_label, tip);
        set_tip(value_label, tip);
    }
    card->add_row({fixed(key_label, 170), flex(value_label)}, 22);
    return value_label;
}

HardwarePage::HardwarePage(App& app, UiHost& host) : app_(app), host_(host) {
    const Palette& p = pal();

    engine_card_ = make<Card>("Mining engine");
    engine_path_ = kv(engine_card_, "Location", "Change the location in Settings.");
    engine_path_->ellipsis(Ellipsis::Middle);
    engine_status_ = kv(engine_card_, "Status");
    engine_build_ = kv(engine_card_, "Compiled features", "Read from BUILD-INFO.txt next to the engine, when the file exists.");
    redetect_ = make<FlatButton>("Detect hardware again", ButtonKind::Secondary);
    redetect_->callback([](Fl_Widget*, void* data) { static_cast<HardwarePage*>(data)->host_.redetect_hardware(); }, this);
    engine_card_->add_row({fixed(redetect_, 220), flex(make<TextLabel>("Asks the engine which processor, graphics cards and algorithms it can really use.", p.dim, kFontSmall + 1))}, 32);
    add_item(engine_card_);

    cpu_card_ = make<Card>("Processor");
    cpu_brand_ = kv(cpu_card_, "Model");
    cpu_cores_ = kv(cpu_card_, "Cores and threads");
    cpu_features_ = kv(cpu_card_, "Instruction sets", "Features the operating system enables. RandomX uses AES and AVX2 when present.");
    cpu_cache_ = kv(cpu_card_, "Caches");
    add_item(cpu_card_);

    gpu_card_ = make<Card>("Graphics cards");
    for (size_t i = 0; i < gpu_rows_.size(); ++i) {
        gpu_rows_[i] = make<TextLabel>("", p.text, kFontSize);
        gpu_row_index_[i] = gpu_card_->add_row({flex(gpu_rows_[i])}, 22);
        gpu_card_->set_row_visible(gpu_row_index_[i], false);
    }
    gpu_empty_ = make<TextLabel>("", p.warn, kFontSize);
    gpu_empty_row_ = gpu_card_->add_row({flex(gpu_empty_)}, 22);
    add_item(gpu_card_);

    algo_card_ = make<Card>("Algorithms in this miner build");
    for (size_t i = 0; i < algo_rows_.size(); ++i) {
        algo_rows_[i] = make<TextLabel>("", p.text, kFontSize);
        algo_row_index_[i] = algo_card_->add_row({flex(algo_rows_[i])}, 22);
        algo_card_->set_row_visible(algo_row_index_[i], false);
    }
    add_item(algo_card_);

    notes_card_ = make<Card>("Notes from the engine");
    for (size_t i = 0; i < note_rows_.size(); ++i) {
        note_rows_[i] = make<TextLabel>("", p.warn, kFontSmall + 1);
        note_row_index_[i] = notes_card_->add_row({flex(note_rows_[i])}, 22);
        notes_card_->set_row_visible(note_row_index_[i], false);
    }
    add_item(notes_card_);
    refresh();
}

void HardwarePage::refresh() {
    const Palette& p = pal();
    const EngineInfo& info = app_.engine;
    engine_path_->set(path_to_utf8(app_.miner_path()), p.text);
    redetect_->copy_label(app_.engine_probing ? "Detecting..." : "Detect hardware again");
    if (app_.engine_probing) redetect_->deactivate();
    else redetect_->activate();
    if (app_.engine_probing) engine_status_->set("Detecting...", p.warn);
    else if (!app_.engine_probed) engine_status_->set("Not checked yet", p.dim);
    else if (!info.engine_found) engine_status_->set(info.error.empty() ? "Engine not found" : info.error, p.bad);
    else if (!info.algorithms_ok) engine_status_->set(info.error.empty() ? "The engine did not answer" : info.error, p.bad);
    else engine_status_->set("Found and working (" + std::to_string(info.algorithms.size()) + " algorithms)", p.good);
    if (info.build.known) {
        engine_build_->set(std::string("TLS: ") + (info.build.tls ? "yes" : "NO") + "   OpenCL: " + (info.build.opencl ? "yes" : "no") + "   CUDA: " + (info.build.cuda ? "yes" : "no"), info.build.tls ? p.text : p.warn);
    } else {
        engine_build_->set("N/A (no BUILD-INFO.txt next to the engine)", p.dim);
    }

    cpu_brand_->set(info.cpu.brand.empty() ? "N/A" : info.cpu.brand + (info.cpu.vendor_line.empty() ? "" : "  (" + info.cpu.vendor_line + ")"), info.cpu.brand.empty() ? p.dim : p.text);
    cpu_cores_->set(info.cpu.known ? std::to_string(info.cpu.physical_cores) + " cores, " + std::to_string(info.cpu.logical_cores) + " usable threads" +
                                         (info.cpu.numa_nodes ? ", " + std::to_string(info.cpu.numa_nodes) + " NUMA node(s)" : std::string())
                                   : "N/A",
                    info.cpu.known ? p.text : p.dim);
    cpu_features_->set(info.cpu.features.empty() ? "N/A" : compact_features(info.cpu.features), info.cpu.features.empty() ? p.dim : p.text);
    cpu_cache_->set(info.cpu.caches.empty() ? "N/A" : join(info.cpu.caches, ", "), info.cpu.caches.empty() ? p.dim : p.text);

    for (size_t i = 0; i < gpu_rows_.size(); ++i) {
        const bool used = i < info.gpus.size();
        gpu_card_->set_row_visible(gpu_row_index_[i], used);
        if (used) gpu_rows_[i]->set("GPU " + std::to_string(info.gpus[i].index) + "   " + info.gpus[i].name + "   via " + info.gpus[i].platform, p.text);
    }
    const bool no_gpu = info.devices_ok && info.gpus.empty();
    gpu_card_->set_row_visible(gpu_empty_row_, no_gpu || !info.devices_ok);
    if (!info.devices_ok) gpu_empty_->set(app_.engine_probing ? "Detecting..." : "Graphics cards unknown: the engine could not be queried.", p.dim);
    else if (no_gpu) gpu_empty_->set("No usable graphics card was found. CPU coins can still be mined; GPU coins need a working OpenCL or CUDA driver.", p.warn);

    for (size_t i = 0; i < algo_rows_.size(); ++i) {
        const bool used = i < info.algorithms.size();
        algo_card_->set_row_visible(algo_row_index_[i], used);
        if (!used) continue;
        const auto& algo = info.algorithms[i];
        std::string where;
        if (algo.cpu) where += "CPU";
        if (algo.gpu) where += std::string(where.empty() ? "" : " and ") + "GPU" + (algo.gpu_backends.empty() ? "" : " (" + algo.gpu_backends + ")");
        std::string coins;
        if (const AlgoInfo* known = find_algo(algo.id)) coins = known->coins.empty() ? "" : "   -   " + join(known->coins, ", ");
        const bool gpu_blocked = algo.gpu && !algo.cpu && info.devices_ok && info.gpus.empty();
        algo_rows_[i]->set(algo_display_name(algo.id) + "   -   " + where + coins + (gpu_blocked ? "   (no GPU detected)" : ""), gpu_blocked ? p.dim : p.text);
    }
    if (app_.engine_probed && !info.algorithms_ok) {
        algo_card_->set_row_visible(algo_row_index_[0], true);
        algo_rows_[0]->set("Unknown: the engine did not report its algorithms. The built-in list of FloppaMiner is used.", p.warn);
    }

    for (size_t i = 0; i < note_rows_.size(); ++i) {
        const bool used = i < info.notes.size();
        notes_card_->set_row_visible(note_row_index_[i], used);
        if (used) note_rows_[i]->set(info.notes[i], p.warn);
    }
    if (info.notes.empty()) notes_card_->hide();
    else notes_card_->show();
    relayout();
    redraw();
}

}
