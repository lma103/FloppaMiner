package com.floppaminer.android

object MinerState {
    @Volatile var serviceActive = false
    @Volatile var coin: Coin? = null
    @Volatile var poolLabel: String = ""
    @Volatile var configuredThreads = 0
    @Volatile var throttleReason: String? = null
    @Volatile var lastReading: DeviceReading? = null
    @Volatile var endReason: String? = null
    @Volatile var endWasError = false
    @Volatile var networkAvailable = true
    @Volatile var probing = false
    @Volatile var modeLabel = ""
    @Volatile var overclock = false
    @Volatile var thermalThrottling = false
}
