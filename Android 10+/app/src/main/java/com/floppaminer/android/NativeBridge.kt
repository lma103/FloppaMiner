package com.floppaminer.android

object NativeBridge {
    init {
        System.loadLibrary("floppaminer")
    }

    @JvmStatic external fun nativeInit(): String
    @JvmStatic external fun nativeCpuCount(): Int
    @JvmStatic external fun nativeFastCpuCount(): Int

    @JvmStatic external fun nativeStartMining(
        algo: String,
        label: String,
        hosts: Array<String>,
        ports: IntArray,
        tls: BooleanArray,
        login: String,
        password: String,
        threads: Int,
        dataset: Int,
        memoryBudgetMb: Long,
        allowJit: Boolean,
        allowHardwareAes: Boolean,
        allowVerusHardware: Boolean,
        performance: Boolean,
    ): String?

    @JvmStatic external fun nativeStopMining()
    @JvmStatic external fun nativeSetThreads(threads: Int)
    @JvmStatic external fun nativeGetStats(): DoubleArray
    @JvmStatic external fun nativeReadStats(out: DoubleArray)
    @JvmStatic external fun nativeLogSeq(): Long
    @JvmStatic external fun nativeSetVerboseLogcat(verbose: Boolean)
    @JvmStatic external fun nativeGetText(): Array<String>
    @JvmStatic external fun nativeGetLogs(afterSeq: Long): Array<String>
    @JvmStatic external fun nativeLog(level: Int, text: String)
    @JvmStatic external fun nativeShutdown()
    @JvmStatic external fun nativeClearLog()
    @JvmStatic external fun nativeVerusHwcap(): Boolean

    @JvmStatic external fun nativeProbe(kind: Int): String
}

class NativeStats(private val v: DoubleArray = DoubleArray(SIZE)) {
    fun refresh(): NativeStats {
        NativeBridge.nativeReadStats(v)
        return this
    }

    val phase get() = v[0].toInt()
    val hashrate10s get() = v[1]
    val hashrateAvg get() = v[2]
    val totalHashes get() = v[3].toLong()
    val accepted get() = v[4].toLong()
    val rejected get() = v[5].toLong()
    val stale get() = v[6].toLong()
    val submitted get() = v[7].toLong()
    val connected get() = v[8] != 0.0
    val threadsActive get() = v[9].toInt()
    val threadsConfigured get() = v[10].toInt()
    val difficulty get() = v[11]
    val datasetMode get() = v[12].toInt()
    val uptimeSeconds get() = v[13]
    val running get() = v[14] != 0.0
    val exitCode get() = v[15].toInt()

    companion object {
        const val SIZE = 16
        const val PHASE_IDLE = 0
        const val PHASE_SELF_TEST = 1
        const val PHASE_CONNECTING = 2
        const val PHASE_PREPARING = 3
        const val PHASE_MINING = 4
        const val PHASE_STOPPING = 5
        const val PHASE_STOPPED = 6
        const val PHASE_FAILED = 7
    }
}
