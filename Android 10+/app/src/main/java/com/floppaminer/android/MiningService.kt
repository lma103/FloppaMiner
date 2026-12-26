package com.floppaminer.android

import android.app.ActivityManager
import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.Service
import android.content.Context
import android.content.Intent
import android.content.pm.ServiceInfo
import android.graphics.drawable.Icon
import android.net.ConnectivityManager
import android.net.Network
import android.os.Build
import android.os.Handler
import android.os.IBinder
import android.os.Looper
import android.os.PowerManager
import android.os.SystemClock
import android.util.Log
import java.util.concurrent.Executors
import java.util.concurrent.atomic.AtomicBoolean
import kotlin.math.max

class MiningService : Service() {

    data class Request(
        val coinTicker: String,
        val pools: List<PoolAddress>,
        val login: String,
        val password: String,
        val threads: Int,
        val ecoThreads: Int,
        val dataset: Int,
        val allowJit: Boolean,
        val lowBatteryPercent: Int,
        val modeLabel: String,
        val overclock: Boolean,
    ) {
        fun toIntent(context: Context) = Intent(context, MiningService::class.java).apply {
            action = ACTION_START
            putExtra("coin", coinTicker)
            putExtra("pools", pools.map { it.toString() }.toTypedArray())
            putExtra("login", login)
            putExtra("password", password)
            putExtra("threads", threads)
            putExtra("eco", ecoThreads)
            putExtra("dataset", dataset)
            putExtra("jit", allowJit)
            putExtra("lowBattery", lowBatteryPercent)
            putExtra("mode", modeLabel)
            putExtra("overclock", overclock)
        }

        companion object {
            fun from(intent: Intent): Request? {
                val coin = intent.getStringExtra("coin") ?: return null
                val pools = intent.getStringArrayExtra("pools")?.mapNotNull { PoolAddress.parse(it) } ?: return null
                if (pools.isEmpty()) return null
                return Request(
                    coinTicker = coin,
                    pools = pools,
                    login = intent.getStringExtra("login") ?: return null,
                    password = intent.getStringExtra("password") ?: "x",
                    threads = intent.getIntExtra("threads", 1),
                    ecoThreads = intent.getIntExtra("eco", 1),
                    dataset = intent.getIntExtra("dataset", 0),
                    allowJit = intent.getBooleanExtra("jit", true),
                    lowBatteryPercent = intent.getIntExtra("lowBattery", SafetyPolicy.DEFAULT_LOW_BATTERY),
                    modeLabel = intent.getStringExtra("mode") ?: "",
                    overclock = intent.getBooleanExtra("overclock", false),
                )
            }
        }
    }

    private val handler = Handler(Looper.getMainLooper())
    private val stopper = Executors.newSingleThreadExecutor()
    private val prober = Executors.newSingleThreadExecutor()
    @Volatile private var nativeStarted = false
    private val stopping = AtomicBoolean(false)
    private lateinit var monitor: DeviceMonitor
    private var request: Request? = null
    private var coin: Coin? = null
    private var safety = SafetyPolicy()
    private var wakeLock: PowerManager.WakeLock? = null
    private var appliedCap = 0
    private var lastNotificationMs = 0L
    private var networkCallback: ConnectivityManager.NetworkCallback? = null
    private var thermalListener: PowerManager.OnThermalStatusChangedListener? = null
    private var hadNetwork = true
    private var currentNetwork: Network? = null
    private var poolWaitSinceMs = 0L
    private var wakeLockParked = false
    private val stats = NativeStats()

    override fun onBind(intent: Intent?): IBinder? = null

    override fun onCreate() {
        super.onCreate()
        monitor = DeviceMonitor(this)
        createChannel()
    }

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        when (intent?.action) {
            ACTION_STOP -> {
                requestStop("Stopped by the user", error = false)
                return START_NOT_STICKY
            }
            ACTION_START -> {
                val req = Request.from(intent)
                val c = Coins.byTicker(req?.coinTicker)
                startInForeground(c)
                if (req == null || c == null) {
                    requestStop("Invalid configuration", error = true)
                } else if (!MinerState.serviceActive) {
                    begin(req, c)
                }
            }
            else -> stopSelf()
        }
        return START_NOT_STICKY
    }

    private fun begin(req: Request, c: Coin) {
        request = req
        coin = c
        safety = SafetyPolicy(req.lowBatteryPercent)
        appliedCap = req.threads
        stopping.set(false)
        poolWaitSinceMs = 0L
        wakeLockParked = false
        MinerState.serviceActive = true
        MinerState.coin = c
        MinerState.poolLabel = req.pools.first().toString()
        MinerState.configuredThreads = req.threads
        MinerState.throttleReason = null
        MinerState.thermalThrottling = false
        MinerState.modeLabel = req.modeLabel
        MinerState.overclock = req.overclock
        MinerState.endReason = null
        MinerState.endWasError = false
        monitor.resetHistory()

        wakeLock = getSystemService(PowerManager::class.java)
            ?.newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "FloppaMiner:mining")
            ?.apply { setReferenceCounted(false); acquire(WAKE_LOCK_MS) }
        registerWatchers()

        NativeBridge.nativeClearLog()
        NativeBridge.nativeLog(0, "checking the engines in a separate process…")
        MinerState.probing = true
        nativeStarted = false
        handler.post(tick)
        prober.execute {
            val log: (Int, String) -> Unit = { level, text -> NativeBridge.nativeLog(level, text) }
            var caps = CapabilityProbe.RandomxCaps(jit = false, hardwareAes = false)
            var verusHardware = false
            var failure: String? = null
            if (c.algorithm == Algorithm.RANDOMX) {
                val found = CapabilityProbe.randomxCaps(this, req.allowJit, log)
                if (found == null) failure = "Unsupported CPU: RandomX passes no self-test on this device"
                else caps = found
            } else if (c.algorithm == Algorithm.VERUSHASH) {
                verusHardware = CapabilityProbe.verusHardware(this, log)
            }
            handler.post { startNative(req, c, caps, verusHardware, failure) }
        }
    }

    private fun startNative(req: Request, c: Coin, caps: CapabilityProbe.RandomxCaps, verusHardware: Boolean, failure: String?) {
        MinerState.probing = false
        if (stopping.get()) return
        if (failure != null) {
            requestStop(failure, error = true)
            return
        }
        val budgetMb = randomxMemoryBudgetMb()
        val error = NativeBridge.nativeStartMining(
            c.algorithm.id, c.ticker,
            req.pools.map { it.host }.toTypedArray(),
            req.pools.map { it.port }.toIntArray(),
            req.pools.map { it.tls }.toBooleanArray(),
            req.login, req.password, req.threads, req.dataset, budgetMb,
            caps.jit, caps.hardwareAes, verusHardware, req.overclock,
        )
        if (error != null) {
            requestStop(error, error = true)
            return
        }
        nativeStarted = true
        if (appliedCap != req.threads) NativeBridge.nativeSetThreads(appliedCap)
        if (c.algorithm == Algorithm.RANDOMX)
            NativeBridge.nativeLog(0, "memory available to RandomX: $budgetMb MiB (the rest is left to the system)")
        if (req.overclock)
            NativeBridge.nativeLog(1, "OVERCLOCKING ACTIVE: ${req.threads} threads at normal priority. Temperature and power draw " +
                "may increase; the thermal protections (40 °C / 45 °C) and Android's stay on.")
    }

    private fun randomxMemoryBudgetMb(): Long {
        val am = getSystemService(ActivityManager::class.java) ?: return 0
        val info = ActivityManager.MemoryInfo()
        am.getMemoryInfo(info)
        if (info.lowMemory) return 0
        val reserve = max(768L shl 20, info.totalMem / 5) + info.threshold
        return max(0L, info.availMem - reserve) shr 20
    }

    private val tick = object : Runnable {
        override fun run() {
            if (stopping.get() || !MinerState.serviceActive) return
            val req = request ?: return
            val reading = monitor.read()
            MinerState.lastReading = reading
            val now = SystemClock.elapsedRealtime()
            when (val decision = safety.decide(req.threads, reading.thermalStatus, reading.batteryTempC,
                reading.batteryPercent, reading.charging, reading.powerSave, req.ecoThreads, now)) {
                is SafetyDecision.Stop -> {
                    requestStop(decision.reason, error = true)
                    return
                }
                is SafetyDecision.Run -> {
                    if (decision.threads != appliedCap) {
                        appliedCap = decision.threads
                        NativeBridge.nativeSetThreads(decision.threads)
                        NativeBridge.nativeLog(1, if (decision.reason != null)
                            "protection: ${decision.threads} thread(s) of ${req.threads} (${decision.reason})"
                        else "protection lifted: ${decision.threads} thread(s)")
                    }
                    MinerState.throttleReason = decision.reason
                    MinerState.thermalThrottling = decision.thermalThrottling
                }
            }
            stats.refresh()
            if (nativeStarted && !stats.running &&
                (stats.phase == NativeStats.PHASE_FAILED || stats.phase == NativeStats.PHASE_STOPPED)) {
                val text = NativeBridge.nativeGetText()
                requestStop(text.getOrNull(2)?.ifEmpty { null } ?: "The session stopped", error = true)
                return
            }
            updateWakeLock(stats)
            val interactive = getSystemService(PowerManager::class.java)?.isInteractive ?: true
            val period = if (interactive) NOTIFY_MS else NOTIFY_SCREEN_OFF_MS
            if (now - lastNotificationMs >= period) {
                lastNotificationMs = now
                getSystemService(NotificationManager::class.java)?.notify(NOTIFICATION_ID, buildNotification(stats, reading))
            }
            handler.postDelayed(this, if (interactive) TICK_MS else TICK_SCREEN_OFF_MS)
        }
    }

    private fun updateWakeLock(stats: NativeStats) {
        val now = SystemClock.elapsedRealtime()
        if (!poolUnreachable(stats)) poolWaitSinceMs = 0L
        else if (poolWaitSinceMs == 0L) poolWaitSinceMs = now
        if (poolWaitSinceMs != 0L && now - poolWaitSinceMs >= POOL_WAIT_MS) {
            if (!wakeLockParked) {
                wakeLockParked = true
                wakeLock?.let { if (it.isHeld) it.release() }
                NativeBridge.nativeLog(1, "no pool reachable for ${POOL_WAIT_MS / 60_000} min: wake lock released, " +
                    "the device may sleep. Mining resumes on its own once the pool answers.")
            }
        } else {
            wakeLock?.acquire(WAKE_LOCK_MS)
            if (wakeLockParked) {
                wakeLockParked = false
                NativeBridge.nativeLog(0, "pool or network back: wake lock taken again")
            }
        }
    }

    private fun poolUnreachable(stats: NativeStats) = nativeStarted && !stats.connected &&
        (stats.phase == NativeStats.PHASE_CONNECTING || stats.phase == NativeStats.PHASE_MINING)

    private fun registerWatchers() {
        val pm = getSystemService(PowerManager::class.java)
        thermalListener = PowerManager.OnThermalStatusChangedListener {
            handler.removeCallbacks(tick)
            handler.post(tick)
        }.also { pm?.addThermalStatusListener(mainExecutor, it) }

        val cm = getSystemService(ConnectivityManager::class.java) ?: return
        currentNetwork = null
        hadNetwork = cm.activeNetwork != null
        MinerState.networkAvailable = hadNetwork
        if (!hadNetwork) NativeBridge.nativeLog(2, "Network unavailable: waiting for a network")
        val callback = object : ConnectivityManager.NetworkCallback() {
            override fun onAvailable(network: Network) {
                handler.post {
                    val previous = currentNetwork
                    currentNetwork = network
                    Log.i(TAG, "default network available: $network (previous $previous)")
                    when {
                        !hadNetwork -> {
                            NativeBridge.nativeLog(0, "network available: reconnecting to the pool")
                            dropConnectionsInBackground()
                        }
                        previous != null && previous != network -> {
                            NativeBridge.nativeLog(0, "network changed: reconnecting to the pool")
                            dropConnectionsInBackground()
                        }
                    }
                    hadNetwork = true
                    MinerState.networkAvailable = true
                    if (poolWaitSinceMs != 0L) poolWaitSinceMs = SystemClock.elapsedRealtime()
                    if (wakeLockParked && !stopping.get()) {
                        wakeLockParked = false
                        wakeLock?.acquire(WAKE_LOCK_MS)
                        NativeBridge.nativeLog(0, "network back: wake lock taken again for the reconnection")
                    }
                }
            }

            override fun onLost(network: Network) {
                handler.post {
                    Log.i(TAG, "default network lost: $network (current $currentNetwork)")
                    if (network != currentNetwork) return@post
                    currentNetwork = null
                    hadNetwork = false
                    MinerState.networkAvailable = false
                    NativeBridge.nativeLog(2, "Network unavailable: the miner reconnects as soon as a network is back")
                }
            }
        }
        cm.registerDefaultNetworkCallback(callback)
        networkCallback = callback
    }

    private fun unregisterWatchers() {
        thermalListener?.let { getSystemService(PowerManager::class.java)?.removeThermalStatusListener(it) }
        thermalListener = null
        networkCallback?.let {
            try {
                getSystemService(ConnectivityManager::class.java)?.unregisterNetworkCallback(it)
            } catch (_: IllegalArgumentException) {
            }
        }
        networkCallback = null
    }

    private fun dropConnectionsInBackground() {
        Thread({ PoolTransport.dropAll() }, "pool-drop").start()
    }

    private fun requestStop(reason: String, error: Boolean) {
        if (!stopping.compareAndSet(false, true)) return
        handler.removeCallbacks(tick)
        MinerState.endReason = reason
        MinerState.endWasError = error
        NativeBridge.nativeLog(if (error) 2 else 0, "stop: $reason")
        stopper.execute {
            PoolTransport.abortAll()
            NativeBridge.nativeStopMining()
            handler.post { finishStop() }
        }
    }

    private fun finishStop() {
        wakeLock?.let { if (it.isHeld) it.release() }
        wakeLock = null
        unregisterWatchers()
        MinerState.serviceActive = false
        MinerState.probing = false
        MinerState.throttleReason = null
        stopForeground(STOP_FOREGROUND_REMOVE)
        val reason = MinerState.endReason
        if (reason != null && MinerState.endWasError && SAFETY_STOPS.any { reason.startsWith(it) })
            getSystemService(NotificationManager::class.java)?.notify(ALERT_NOTIFICATION_ID, alertNotification(reason))
        stopSelf()
    }

    override fun onDestroy() {
        if (MinerState.serviceActive) requestStop("Service stopped by the system", error = true)
        handler.removeCallbacks(tick)
        wakeLock?.let { if (it.isHeld) it.release() }
        stopper.shutdown()
        prober.shutdown()
        super.onDestroy()
    }

    private fun createChannel() {
        val channel = NotificationChannel(CHANNEL_ID, "Mining", NotificationManager.IMPORTANCE_LOW).apply {
            description = "Persistent notification while mining, with the STOP button"
            setShowBadge(false)
        }
        getSystemService(NotificationManager::class.java)?.createNotificationChannel(channel)
    }

    private fun startInForeground(c: Coin?) {
        val notification = baseNotification(c, "Starting…", null)
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.UPSIDE_DOWN_CAKE) {
            startForeground(NOTIFICATION_ID, notification, ServiceInfo.FOREGROUND_SERVICE_TYPE_SPECIAL_USE)
        } else {
            startForeground(NOTIFICATION_ID, notification)
        }
    }

    private fun buildNotification(stats: NativeStats, reading: DeviceReading): Notification {
        val line1 = when {
            !nativeStarted -> "Checking the engines…"
            poolUnreachable(stats) -> "Pool unreachable, mining paused • ${stats.accepted} accepted"
            else -> "${Format.hashrate(stats.hashrate10s)} • ${stats.accepted} accepted"
        }
        val battery = reading.batteryPercent?.let { "Battery $it%" + if (reading.charging) " (charging)" else "" } ?: "Battery N/A"
        val extra = listOfNotNull(
            if (MinerState.overclock) "OVERCLOCKING ACTIVE" else null,
            if (MinerState.thermalThrottling) "Thermal throttling" else null,
        )
        return baseNotification(coin, line1, (listOf(battery) + extra).joinToString(" • "))
    }

    private fun alertNotification(reason: String): Notification {
        val open = PendingIntent.getActivity(this, 0, Intent(this, MainActivity::class.java)
            .addFlags(Intent.FLAG_ACTIVITY_SINGLE_TOP), PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT)
        return Notification.Builder(this, CHANNEL_ID)
            .setSmallIcon(R.drawable.ic_notification)
            .setContentTitle("FloppaMiner — mining stopped")
            .setContentText(reason)
            .setStyle(Notification.BigTextStyle().bigText(reason))
            .setAutoCancel(true)
            .setCategory(Notification.CATEGORY_STATUS)
            .setVisibility(Notification.VISIBILITY_PUBLIC)
            .setContentIntent(open)
            .build()
    }

    private fun baseNotification(c: Coin?, line1: String, line2: String?): Notification {
        val open = PendingIntent.getActivity(this, 0, Intent(this, MainActivity::class.java)
            .addFlags(Intent.FLAG_ACTIVITY_SINGLE_TOP), PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT)
        val stop = PendingIntent.getService(this, 1, Intent(this, MiningService::class.java).setAction(ACTION_STOP),
            PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT)
        val text = if (line2 != null) "$line1\n$line2" else line1
        val builder = Notification.Builder(this, CHANNEL_ID)
            .setSmallIcon(R.drawable.ic_notification)
            .setContentTitle("FloppaMiner — ${c?.ticker ?: "…"}")
            .setContentText(line1)
            .setStyle(Notification.BigTextStyle().bigText(text))
            .setOngoing(true)
            .setOnlyAlertOnce(true)
            .setShowWhen(false)
            .setCategory(Notification.CATEGORY_SERVICE)
            .setVisibility(Notification.VISIBILITY_PUBLIC)
            .setContentIntent(open)
            .addAction(Notification.Action.Builder(Icon.createWithResource(this, R.drawable.ic_stop), "STOP", stop).build())
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S)
            builder.setForegroundServiceBehavior(Notification.FOREGROUND_SERVICE_IMMEDIATE)
        return builder.build()
    }

    companion object {
        const val ACTION_START = "com.floppaminer.android.action.START"
        const val ACTION_STOP = "com.floppaminer.android.action.STOP"
        private const val TAG = "FloppaMinerService"
        private const val CHANNEL_ID = "mining"
        private const val NOTIFICATION_ID = 1
        private const val TICK_MS = 2_000L
        private const val TICK_SCREEN_OFF_MS = 5_000L
        private const val ALERT_NOTIFICATION_ID = 2
        private val SAFETY_STOPS = listOf("Mining stopped", "Thermal limit reached", "Battery too low")
        private const val NOTIFY_MS = 10_000L
        private const val NOTIFY_SCREEN_OFF_MS = 60_000L
        private const val WAKE_LOCK_MS = 10 * 60_000L
        private const val POOL_WAIT_MS = 2 * 60_000L
    }
}
