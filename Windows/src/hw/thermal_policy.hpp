#pragma once

#include <cstddef>

namespace floppa {

struct ThermalReadings {
    int temp_edge_c = 0;
    int temp_hotspot_c = 0;
    int temp_mem_c = 0;
};

struct ThermalLimits {
    int edge_c = 85;
    int hotspot_c = 100;
    int mem_c = 105;
    int shutdown_margin_c = 8;
};

enum class ThermalAction {
    Continue,
    Throttle,
    Shutdown,
};

struct ThermalVerdict {
    ThermalAction action = ThermalAction::Continue;
    const char* sensor = "";
    int value_c = 0;
    int limit_c = 0;
};

inline ThermalVerdict evaluate_thermal(const ThermalReadings& t, const ThermalLimits& limits,
                                       bool already_throttling = false) {
    constexpr int kHysteresisC = 3;
    const int relax = already_throttling ? kHysteresisC : 0;

    struct Reading {
        int value;
        int limit;
        const char* name;
    };
    const Reading readings[] = {
        {t.temp_hotspot_c, limits.hotspot_c, "hotspot"},
        {t.temp_edge_c, limits.edge_c, "edge"},
        {t.temp_mem_c, limits.mem_c, "memory"},
    };

    for (const Reading& r : readings) {
        if (r.value > 0 && r.value >= r.limit + limits.shutdown_margin_c)
            return {ThermalAction::Shutdown, r.name, r.value, r.limit};
    }
    for (const Reading& r : readings) {
        if (r.value > 0 && r.value >= r.limit - relax)
            return {ThermalAction::Throttle, r.name, r.value, r.limit};
    }
    return {ThermalAction::Continue, "", 0, 0};
}

inline int throttled_intensity(int current_intensity, const ThermalVerdict& verdict) {
    if (verdict.action != ThermalAction::Throttle) return current_intensity;
    const int over = verdict.value_c - verdict.limit_c;
    const int reduction = over <= 0 ? 5 : 5 + over * 10;
    const int reduced = current_intensity - reduction;
    const int floor = current_intensity < 10 ? current_intensity : 10;
    return reduced < floor ? floor : reduced;
}

}
