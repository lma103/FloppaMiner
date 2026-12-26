package com.floppaminer.android

import android.content.Context

class Settings(context: Context) {
    private val prefs = context.getSharedPreferences("floppaminer", Context.MODE_PRIVATE)

    var algorithm: Algorithm
        get() = Algorithm.values().firstOrNull { it.id == prefs.getString(KEY_ALGO, null) } ?: Algorithm.RANDOMX
        set(value) = prefs.edit().putString(KEY_ALGO, value.id).apply()

    var coinTicker: String?
        get() = prefs.getString(KEY_COIN, null)
        set(value) = prefs.edit().putString(KEY_COIN, value).apply()

    var poolIndex: Int
        get() = prefs.getInt(KEY_POOL_INDEX, 0)
        set(value) = prefs.edit().putInt(KEY_POOL_INDEX, value).apply()

    var customPool: String
        get() = prefs.getString(KEY_POOL_CUSTOM, "") ?: ""
        set(value) = prefs.edit().putString(KEY_POOL_CUSTOM, value.take(300)).apply()

    var threadsAuto: Boolean
        get() = prefs.getBoolean(KEY_THREADS_AUTO, true)
        set(value) = prefs.edit().putBoolean(KEY_THREADS_AUTO, value).apply()

    var threadsManual: Int
        get() = prefs.getInt(KEY_THREADS, 1)
        set(value) = prefs.edit().putInt(KEY_THREADS, value).apply()

    var mode: MiningMode
        get() = MiningMode.values().firstOrNull { it.name == prefs.getString(KEY_MODE, null) } ?: MiningMode.BALANCED
        set(value) = prefs.edit().putString(KEY_MODE, value.name).apply()

    fun address(coin: Coin): String = prefs.getString(KEY_ADDRESS_PREFIX + coin.ticker, "") ?: ""

    fun saveAddress(coin: Coin, address: String) {
        if (AddressCheck.check(coin, address) != AddressCheck.Result.Ok) return
        prefs.edit().putString(KEY_ADDRESS_PREFIX + coin.ticker, address.trim()).apply()
    }

    var ultraLight: Boolean
        get() = prefs.getBoolean(KEY_ULTRA_LIGHT, false)
        set(value) = prefs.edit().putBoolean(KEY_ULTRA_LIGHT, value).apply()

    private companion object {
        const val KEY_ALGO = "algo"
        const val KEY_COIN = "coin"
        const val KEY_POOL_INDEX = "pool_index"
        const val KEY_POOL_CUSTOM = "pool_custom"
        const val KEY_THREADS_AUTO = "threads_auto"
        const val KEY_THREADS = "threads"
        const val KEY_MODE = "mode"
        const val KEY_ADDRESS_PREFIX = "address_"
        const val KEY_ULTRA_LIGHT = "ultra_light"
    }
}
