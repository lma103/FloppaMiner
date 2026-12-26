package com.floppaminer.android

import android.app.ActivityManager
import android.app.Service
import android.content.ComponentName
import android.content.Context
import android.content.Intent
import android.content.ServiceConnection
import android.os.Build
import android.os.Bundle
import android.os.Handler
import android.os.HandlerThread
import android.os.IBinder
import android.os.Looper
import android.os.Message
import android.os.Messenger
import android.os.Process
import android.os.RemoteException
import java.util.concurrent.CountDownLatch
import java.util.concurrent.Executors
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicBoolean
import java.util.concurrent.atomic.AtomicReference

class ProbeService : Service() {
    private val worker = Executors.newSingleThreadExecutor()
    private val messenger = Messenger(Handler(Looper.getMainLooper()) { msg ->
        if (msg.what == MSG_PROBE) {
            val kind = msg.arg1
            val reply = msg.replyTo
            worker.execute {
                val text = try {
                    NativeBridge.nativeProbe(kind)
                } catch (t: Throwable) {
                    "FAIL ${t.javaClass.simpleName}"
                }
                val out = Message.obtain(null, MSG_RESULT, kind, 0).apply { data = Bundle().apply { putString(KEY_RESULT, text) } }
                try {
                    reply?.send(out)
                } catch (_: RemoteException) {
                }
            }
        }
        true
    })

    override fun onBind(intent: Intent?): IBinder = messenger.binder

    override fun onUnbind(intent: Intent?): Boolean {
        worker.shutdownNow()
        stopSelf()
        Process.killProcess(Process.myPid())
        return false
    }

    companion object {
        const val MSG_PROBE = 1
        const val MSG_RESULT = 2
        const val KEY_RESULT = "result"

        const val RANDOMX_JIT = 0
        const val RANDOMX_INTERPRETER_HW_AES = 1
        const val RANDOMX_INTERPRETER_SOFT_AES = 2
        const val VERUS_HARDWARE = 3
        const val VERUS_PORTABLE = 4
    }
}

object CapabilityProbe {
    data class Outcome(
        val passed: Boolean,
        val detail: String,
        val conclusive: Boolean = true,
        val died: Boolean = false,
        val startedAtMs: Long = 0L,
    )

    data class RandomxCaps(val jit: Boolean, val hardwareAes: Boolean)

    enum class DeathClass { DETERMINISTIC, INTERRUPTED, UNKNOWN }

    private const val EXIT_REASON_CRASH_NATIVE = 5
    private val deterministicSignals = setOf(4, 5, 6, 7, 11)

    internal fun classifyExit(reason: Int, status: Int): DeathClass =
        if (reason == EXIT_REASON_CRASH_NATIVE && status in deterministicSignals) DeathClass.DETERMINISTIC else DeathClass.INTERRUPTED

    internal fun resolveDeath(first: Outcome, classify: () -> DeathClass, rerun: () -> Outcome): Outcome {
        if (!first.died) return first
        return when (classify()) {
            DeathClass.DETERMINISTIC -> first.copy(conclusive = true, detail = "the test process crashed on a native signal (an instruction this device cannot execute?)")
            DeathClass.INTERRUPTED -> first.copy(conclusive = false, detail = "the test process was stopped by the system, so this result is not final")
            DeathClass.UNKNOWN -> {
                val second = rerun()
                if (second.died) second.copy(conclusive = true, detail = "the test process died twice (an instruction this device cannot execute?)") else second
            }
        }
    }

    private fun classifyDeath(context: Context, since: Long): DeathClass {
        if (Build.VERSION.SDK_INT < 30) return DeathClass.UNKNOWN
        return try {
            val manager = context.getSystemService(Context.ACTIVITY_SERVICE) as ActivityManager
            val probeName = context.packageName + ":probe"
            val latest = manager.getHistoricalProcessExitReasons(context.packageName, 0, 8)
                .filter { it.processName == probeName && it.timestamp >= since }
                .maxByOrNull { it.timestamp }
            if (latest == null) DeathClass.UNKNOWN else classifyExit(latest.reason, latest.status)
        } catch (_: Exception) {
            DeathClass.UNKNOWN
        }
    }

    private fun runConfirmed(context: Context, kind: Int): Outcome {
        val first = run(context, kind)
        return resolveDeath(first, { classifyDeath(context, first.startedAtMs) }, { run(context, kind) })
    }

    internal fun resetCache() {
        randomxWithJit = null
        randomxWithoutJit = null
        verusHardware = null
    }

    @Volatile private var randomxWithJit: RandomxCaps? = null
    @Volatile private var randomxWithoutJit: RandomxCaps? = null
    @Volatile private var verusHardware: Boolean? = null

    val selfTestBusy = AtomicBoolean(false)
    @Volatile var lastSelfTestReport: String? = null
    private val runLock = Any()

    fun run(context: Context, kind: Int, timeoutMs: Long = 180_000): Outcome =
        synchronized(runLock) { runLocked(context, kind, timeoutMs) }

    private fun runLocked(context: Context, kind: Int, timeoutMs: Long): Outcome {
        val latch = CountDownLatch(1)
        val outcome = AtomicReference<Outcome?>()
        val crashed = Outcome(false, "the test process died", conclusive = false, died = true, startedAtMs = System.currentTimeMillis())
        val replies = HandlerThread("floppa-probe-reply").apply { start() }
        val replyHandler = Handler(replies.looper) { msg ->
            if (msg.what == ProbeService.MSG_RESULT) {
                val text = msg.data.getString(ProbeService.KEY_RESULT) ?: "FAIL"
                outcome.compareAndSet(null, Outcome(text.startsWith("PASS"), text.substringAfter(' ', text)))
                latch.countDown()
            }
            true
        }
        val connection = object : ServiceConnection {
            override fun onServiceConnected(name: ComponentName, binder: IBinder) {
                try {
                    binder.linkToDeath({
                        outcome.compareAndSet(null, crashed)
                        latch.countDown()
                    }, 0)
                    Messenger(binder).send(Message.obtain(null, ProbeService.MSG_PROBE, kind, 0).apply {
                        replyTo = Messenger(replyHandler)
                    })
                } catch (_: RemoteException) {
                    outcome.compareAndSet(null, crashed)
                    latch.countDown()
                }
            }

            override fun onServiceDisconnected(name: ComponentName) {
                outcome.compareAndSet(null, crashed)
                latch.countDown()
            }
        }
        val app = context.applicationContext
        if (!app.bindService(Intent(app, ProbeService::class.java), connection, Context.BIND_AUTO_CREATE)) {
            replies.quitSafely()
            return Outcome(false, "test service unavailable", conclusive = false)
        }
        latch.await(timeoutMs, TimeUnit.MILLISECONDS)
        try {
            app.unbindService(connection)
        } catch (_: IllegalArgumentException) {
        }
        replies.quitSafely()
        return outcome.get() ?: Outcome(false, "the test did not answer in time", conclusive = false)
    }

    fun randomxCaps(context: Context, allowJit: Boolean, log: (Int, String) -> Unit): RandomxCaps? =
        randomxCapsWith(allowJit, log) { kind -> runConfirmed(context, kind) }

    internal fun randomxCapsWith(allowJit: Boolean, log: (Int, String) -> Unit, runner: (Int) -> Outcome): RandomxCaps? {
        (if (allowJit) randomxWithJit else randomxWithoutJit)?.let { return it }
        val candidates = listOfNotNull(
            if (allowJit) ProbeService.RANDOMX_JIT to RandomxCaps(jit = true, hardwareAes = true) else null,
            ProbeService.RANDOMX_INTERPRETER_HW_AES to RandomxCaps(jit = false, hardwareAes = true),
            ProbeService.RANDOMX_INTERPRETER_SOFT_AES to RandomxCaps(jit = false, hardwareAes = false),
        )
        var conclusive = true
        for ((kind, caps) in candidates) {
            val label = if (caps.jit) "JIT" else if (caps.hardwareAes) "interpreter + hardware AES" else "interpreter + software AES"
            val result = runner(kind)
            if (result.passed) {
                log(3, "RandomX $label: reference vectors OK (separate process)")
                if (conclusive) {
                    if (allowJit) randomxWithJit = caps else randomxWithoutJit = caps
                }
                return caps
            }
            if (!result.conclusive) conclusive = false
            log(1, "RandomX $label ruled out: ${result.detail}")
        }
        return null
    }

    fun verusHardware(context: Context, log: (Int, String) -> Unit): Boolean {
        verusHardware?.let { return it }
        if (!NativeBridge.nativeVerusHwcap()) {
            verusHardware = false
            return false
        }
        val result = runConfirmed(context, ProbeService.VERUS_HARDWARE)
        log(if (result.passed) 3 else 1, if (result.passed) "VerusHash ARMv8 AES/PMULL: OK (separate process)"
        else "VerusHash ARMv8 ruled out, portable code used: ${result.detail}")
        if (result.conclusive) verusHardware = result.passed
        return result.passed
    }
}
