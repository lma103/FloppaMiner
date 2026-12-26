package com.floppaminer.android

import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.os.BatteryManager
import android.os.Build
import android.os.PowerManager
import android.os.SystemClock

data class DeviceReading(
    val batteryPercent: Int?,
    val charging: Boolean,
    val batteryTempC: Double?,
    val voltageMv: Int?,
    val currentUa: Long?,
    val powerWatts: Double?,
    val remaining: String,
    val remainingSource: String,
    val thermalStatus: Int,
    val powerSave: Boolean,
)

class DeviceMonitor(context: Context) {
    private val app = context.applicationContext
    private val batteryManager = app.getSystemService(BatteryManager::class.java)
    private val powerManager = app.getSystemService(PowerManager::class.java)
    private val estimator = DischargeEstimator()

    fun read(): DeviceReading {
        val sticky: Intent? = app.registerReceiver(null, IntentFilter(Intent.ACTION_BATTERY_CHANGED))
        val level = sticky?.getIntExtra(BatteryManager.EXTRA_LEVEL, -1) ?: -1
        val scale = sticky?.getIntExtra(BatteryManager.EXTRA_SCALE, -1) ?: -1
        val present = sticky?.getBooleanExtra(BatteryManager.EXTRA_PRESENT, true) ?: true
        val percent = if (present && level >= 0 && scale > 0) (level * 100 / scale).coerceIn(0, 100) else null
        val status = sticky?.getIntExtra(BatteryManager.EXTRA_STATUS, -1) ?: -1
        val charging = status == BatteryManager.BATTERY_STATUS_CHARGING ||
            status == BatteryManager.BATTERY_STATUS_FULL
        val tempTenths = sticky?.getIntExtra(BatteryManager.EXTRA_TEMPERATURE, Int.MIN_VALUE) ?: Int.MIN_VALUE
        val tempC = BatteryMath.batteryTempC(tempTenths)
        val voltageRaw = sticky?.getIntExtra(BatteryManager.EXTRA_VOLTAGE, -1) ?: -1
        val voltage = if (voltageRaw in 2_500..5_000) voltageRaw else null

        val currentRaw = batteryManager?.getLongProperty(BatteryManager.BATTERY_PROPERTY_CURRENT_NOW) ?: Long.MIN_VALUE
        val current = if (currentRaw == Long.MIN_VALUE || currentRaw == 0L) null else currentRaw
        val chargeRaw = batteryManager?.getIntProperty(BatteryManager.BATTERY_PROPERTY_CHARGE_COUNTER) ?: Int.MIN_VALUE
        val charge = if (chargeRaw == Int.MIN_VALUE || chargeRaw <= 0) null else chargeRaw.toLong()

        val now = SystemClock.elapsedRealtime()
        if (percent != null) estimator.add(now, percent, charging, current)

        val power = if (charging) null else BatteryMath.powerWatts(current, voltage)
        var source = ""
        val remaining = when {
            charging -> "Charging"
            percent == null -> "N/A"
            else -> {
                val platform = platformPrediction()
                val fromCharge = BatteryMath.hoursFromCharge(charge, estimator.averageCurrent(now))
                val fromLevel = estimator.hoursFromLevel(now, percent)
                when {
                    platform != null -> { source = "Android"; Format.duration(platform) }
                    fromCharge != null -> { source = "counter"; "~" + Format.duration(fromCharge) }
                    fromLevel != null -> { source = "trend"; "~" + Format.duration(fromLevel) }
                    estimator.hasHistory() -> "Calculating…"
                    else -> "N/A"
                }
            }
        }
        return DeviceReading(
            batteryPercent = percent,
            charging = charging,
            batteryTempC = tempC,
            voltageMv = voltage,
            currentUa = current,
            powerWatts = power,
            remaining = remaining,
            remainingSource = source,
            thermalStatus = powerManager?.currentThermalStatus ?: ThermalStatus.NONE,
            powerSave = powerManager?.isPowerSaveMode ?: false,
        )
    }

    private fun platformPrediction(): Double? {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.S) return null
        val duration = try {
            powerManager?.batteryDischargePrediction
        } catch (_: RuntimeException) {
            null
        } ?: return null
        val hours = duration.toMillis() / 3_600_000.0
        return if (hours > 0 && hours < 240) hours else null
    }

    fun resetHistory() = estimator.reset()
}
