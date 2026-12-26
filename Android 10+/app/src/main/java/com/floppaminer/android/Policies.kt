package com.floppaminer.android

import kotlin.math.abs
import kotlin.math.max
import kotlin.math.min

enum class MiningMode { ECO, BALANCED, MAX }

object ThreadPolicy {
    fun auto(mode: MiningMode, cores: Int): Int {
        val c = max(1, cores)
        return when (mode) {
            MiningMode.ECO -> max(1, c / 4)
            MiningMode.BALANCED -> max(1, c / 2)
            MiningMode.MAX -> max(1, c - 1)
        }
    }

    fun manual(requested: Int, cores: Int) = requested.coerceIn(1, max(1, cores))

    fun overclock(cores: Int) = max(1, cores)
}

object ThermalStatus {
    const val NONE = 0
    const val LIGHT = 1
    const val MODERATE = 2
    const val SEVERE = 3
    const val CRITICAL = 4
    const val EMERGENCY = 5
    const val SHUTDOWN = 6

    fun name(status: Int) = when (status) {
        NONE -> "NONE"
        LIGHT -> "LIGHT"
        MODERATE -> "MODERATE"
        SEVERE -> "SEVERE"
        CRITICAL -> "CRITICAL"
        EMERGENCY -> "EMERGENCY"
        SHUTDOWN -> "SHUTDOWN"
        else -> "N/A"
    }
}

sealed class SafetyDecision {
    data class Run(val threads: Int, val reason: String?, val thermalThrottling: Boolean = false) : SafetyDecision()
    data class Stop(val reason: String) : SafetyDecision()
}

class SafetyPolicy(
    lowBatteryPercent: Int = DEFAULT_LOW_BATTERY,
) {
    val lowBatteryPercent: Int = lowBatteryPercent.coerceIn(MIN_LOW_BATTERY, MAX_LOW_BATTERY)

    private var batteryThrottleUntilMs = 0L

    fun decide(
        configuredThreads: Int,
        thermalStatus: Int,
        batteryTempC: Double?,
        batteryPercent: Int?,
        charging: Boolean,
        powerSave: Boolean,
        ecoThreads: Int,
        nowMs: Long,
    ): SafetyDecision {
        val configured = max(1, configuredThreads)
        if (thermalStatus >= ThermalStatus.CRITICAL)
            return SafetyDecision.Stop("Thermal limit reached (system thermal status ${ThermalStatus.name(thermalStatus)})")
        if (batteryTempC != null && batteryTempC >= BATTERY_STOP_C)
            return SafetyDecision.Stop(BATTERY_STOP_MESSAGE)
        if (batteryPercent != null && batteryPercent in 1..HARD_FLOOR_PERCENT)
            return SafetyDecision.Stop("Battery too low ($batteryPercent% ≤ $HARD_FLOOR_PERCENT%, even while charging)")
        if (batteryPercent != null && !charging && batteryPercent <= lowBatteryPercent)
            return SafetyDecision.Stop("Battery too low ($batteryPercent% ≤ $lowBatteryPercent%, not charging)")

        var cap = configured
        var thermal = false
        val reasons = mutableListOf<String>()
        when (thermalStatus) {
            ThermalStatus.SEVERE -> {
                cap = min(cap, max(1, configured / 4)); thermal = true; reasons += "thermal status SEVERE"
            }
            ThermalStatus.MODERATE -> {
                cap = min(cap, max(1, configured * 3 / 4)); thermal = true; reasons += "thermal status MODERATE"
            }
        }
        if (batteryTempC != null && batteryTempC >= BATTERY_THROTTLE_C) batteryThrottleUntilMs = nowMs + THROTTLE_HOLD_MS
        else if (batteryThrottleUntilMs != 0L && nowMs >= batteryThrottleUntilMs) batteryThrottleUntilMs = 0L
        if (batteryThrottleUntilMs != 0L) {
            cap = 1
            thermal = true
            reasons += if (batteryTempC != null && batteryTempC >= BATTERY_THROTTLE_C)
                "battery ${"%.1f".format(batteryTempC)} °C ≥ ${"%.0f".format(BATTERY_THROTTLE_C)} °C"
            else "battery cooling down"
        }
        if (powerSave) {
            cap = min(cap, max(1, ecoThreads)); reasons += "battery saver on"
        }
        val reason = when {
            reasons.isEmpty() -> null
            thermal -> "Thermal throttling (${reasons.joinToString(", ")})"
            else -> reasons.joinToString(", ")
        }
        return SafetyDecision.Run(cap, reason, thermal)
    }

    companion object {
        const val DEFAULT_LOW_BATTERY = 15
        const val MIN_LOW_BATTERY = 5
        const val HARD_FLOOR_PERCENT = MIN_LOW_BATTERY
        const val MAX_LOW_BATTERY = 50
        const val BATTERY_THROTTLE_C = 40.0
        const val BATTERY_STOP_C = 45.0
        const val THROTTLE_HOLD_MS = 30_000L
        const val BATTERY_STOP_MESSAGE = "Mining stopped — battery temperature reached 45 °C"
    }
}

object Temperature {
    fun toFahrenheit(celsius: Double) = celsius * 9.0 / 5.0 + 32.0
}

object BatteryMath {
    private const val MIN_UA = 1_000L
    private const val MAX_UA = 10_000_000L

    fun batteryTempC(tenths: Int): Double? = if (tenths == Int.MIN_VALUE || tenths < -200) null else tenths / 10.0

    fun powerWatts(currentMicroAmps: Long?, voltageMilliVolts: Int?): Double? {
        if (currentMicroAmps == null || voltageMilliVolts == null) return null
        if (currentMicroAmps == Long.MIN_VALUE || currentMicroAmps == Long.MAX_VALUE) return null
        val ua = abs(currentMicroAmps)
        if (ua < MIN_UA || ua > MAX_UA) return null
        if (voltageMilliVolts !in 2_500..5_000) return null
        return ua / 1_000_000.0 * (voltageMilliVolts / 1000.0)
    }

    fun hoursFromCharge(chargeMicroAmpHours: Long?, averageCurrentMicroAmps: Double?): Double? {
        if (chargeMicroAmpHours == null || averageCurrentMicroAmps == null) return null
        if (chargeMicroAmpHours <= 0 || chargeMicroAmpHours > 50_000_000L) return null
        val ua = abs(averageCurrentMicroAmps)
        if (ua < MIN_UA || ua > MAX_UA) return null
        return chargeMicroAmpHours / ua
    }
}

class DischargeEstimator(
    private val minWindowMs: Long = 10 * 60_000L,
    private val minDropPercent: Int = 2,
    private val maxSamples: Int = 240,
) {
    private val samples = ArrayDeque<Pair<Long, Int>>()
    private val currents = ArrayDeque<Pair<Long, Double>>()

    fun reset() {
        samples.clear()
        currents.clear()
    }

    fun add(timeMs: Long, levelPercent: Int, charging: Boolean, currentMicroAmps: Long?) {
        if (charging) {
            reset(); return
        }
        if (samples.isEmpty() || samples.last().second != levelPercent) samples.addLast(timeMs to levelPercent)
        while (samples.size > maxSamples) samples.removeFirst()
        if (currentMicroAmps != null && currentMicroAmps != Long.MIN_VALUE && currentMicroAmps != Long.MAX_VALUE) {
            currents.addLast(timeMs to abs(currentMicroAmps).toDouble())
            while (currents.isNotEmpty() && timeMs - currents.first().first > 5 * 60_000L) currents.removeFirst()
        }
    }

    fun averageCurrent(nowMs: Long): Double? {
        if (currents.size < 3 || nowMs - currents.first().first < 60_000L) return null
        return currents.sumOf { it.second } / currents.size
    }

    fun hoursFromLevel(nowMs: Long, levelPercent: Int): Double? {
        if (samples.size < 2) return null
        val first = samples.first()
        val elapsed = nowMs - first.first
        val drop = first.second - levelPercent
        if (elapsed < minWindowMs || drop < minDropPercent) return null
        val percentPerHour = drop / (elapsed / 3_600_000.0)
        return if (percentPerHour > 0) levelPercent / percentPerHour else null
    }

    fun hasHistory() = samples.isNotEmpty()
}

object Format {
    fun hashrate(hps: Double): String {
        if (hps.isNaN() || hps < 0) return "N/A"
        return when {
            hps >= 1e9 -> "%.2f GH/s".format(hps / 1e9)
            hps >= 1e6 -> "%.2f MH/s".format(hps / 1e6)
            hps >= 1e3 -> "%.2f kH/s".format(hps / 1e3)
            else -> "%.1f H/s".format(hps)
        }
    }

    fun duration(hours: Double): String {
        if (hours.isNaN() || hours < 0 || hours > 240) return "N/A"
        val totalMinutes = (hours * 60).toLong()
        return "${totalMinutes / 60} h ${"%02d".format(totalMinutes % 60)} min"
    }

    fun uptime(seconds: Double): String {
        val s = max(0L, seconds.toLong())
        return "%d:%02d:%02d".format(s / 3600, (s / 60) % 60, s % 60)
    }
}
