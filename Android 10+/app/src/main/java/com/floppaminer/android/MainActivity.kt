package com.floppaminer.android

import android.Manifest
import android.app.Activity
import android.app.AlertDialog
import android.app.NotificationManager
import android.content.Intent
import android.content.pm.PackageManager
import android.os.Build
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.text.Spanned
import android.text.TextUtils
import android.text.style.ForegroundColorSpan
import android.view.View
import android.view.ViewGroup
import android.widget.AdapterView
import android.widget.ArrayAdapter
import android.widget.Button
import android.widget.CheckBox
import android.widget.EditText
import android.widget.RadioButton
import android.widget.ScrollView
import android.widget.SeekBar
import android.widget.Spinner
import android.widget.TextView
import kotlin.math.max

class MainActivity : Activity() {
    private lateinit var settings: Settings
    private lateinit var monitor: DeviceMonitor
    private val handler = Handler(Looper.getMainLooper())
    private var cores = 1
    private var coins: List<Coin> = emptyList()
    private var pendingStart: MiningService.Request? = null
    private var startRequestedAt = 0L

    private val terminalLineEnds = ArrayDeque<Int>()
    private var lastLogSeq = 0L
    private val stats = NativeStats()
    private var engineText = ""
    private var engineTextPhase = -1

    private var overclock = false
    private var addressCoin: String? = null

    private lateinit var configView: View
    private lateinit var algoSpinner: Spinner
    private lateinit var coinSpinner: Spinner
    private lateinit var addressLabel: TextView
    private lateinit var addressInput: EditText
    private lateinit var scanButton: Button
    private lateinit var poolSpinner: Spinner
    private lateinit var customPoolInput: EditText
    private lateinit var poolNote: TextView
    private lateinit var workerInput: EditText
    private lateinit var threadsAuto: RadioButton
    private lateinit var threadsManual: RadioButton
    private lateinit var threadsSeek: SeekBar
    private lateinit var threadsValue: TextView
    private lateinit var modeEco: RadioButton
    private lateinit var modeBalanced: RadioButton
    private lateinit var modeMax: RadioButton
    private lateinit var modeHint: TextView
    private lateinit var overclockButton: Button
    private lateinit var overclockActive: TextView
    private lateinit var modeCurrent: TextView
    private lateinit var advancedPanel: View
    private lateinit var advancedToggle: TextView
    private lateinit var datasetLabel: View
    private lateinit var datasetGroup: View
    private lateinit var datasetHint: View
    private lateinit var datasetAuto: RadioButton
    private lateinit var datasetLight: RadioButton
    private lateinit var datasetFull: RadioButton
    private lateinit var jitCheck: CheckBox
    private lateinit var lowBatterySeek: SeekBar
    private lateinit var lowBatteryValue: TextView
    private lateinit var selfTestButton: Button
    private lateinit var selfTestResult: TextView
    private lateinit var configError: TextView
    private lateinit var lastEndText: TextView
    private lateinit var startButton: Button

    private lateinit var miningView: View
    private lateinit var miningTitle: TextView
    private lateinit var modeBanner: TextView
    private lateinit var terminalScroll: ScrollView
    private lateinit var terminalText: TextView
    private lateinit var cardHashrate: Card
    private lateinit var cardTemperature: Card
    private lateinit var cardBattery: Card
    private lateinit var cardShares: Card
    private lateinit var throttleText: TextView
    private lateinit var stopButton: Button

    private class Card(root: View, title: String) {
        val value: TextView = root.findViewById(R.id.statValue)
        val detail: TextView = root.findViewById(R.id.statDetail)
        init {
            root.findViewById<TextView>(R.id.statTitle).text = title
        }
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        setContentView(R.layout.activity_main)
        settings = Settings(this)
        monitor = DeviceMonitor(this)
        cores = max(1, NativeBridge.nativeCpuCount())
        overclock = savedInstanceState?.getBoolean(STATE_OVERCLOCK, false) ?: false
        addressCoin = savedInstanceState?.getString(STATE_ADDRESS_COIN)
        NativeBridge.nativeSetVerboseLogcat(!settings.ultraLight)
        bindViews()
        setupConfig()
        lastLogSeq = 0L
    }

    override fun onSaveInstanceState(outState: Bundle) {
        super.onSaveInstanceState(outState)
        outState.putBoolean(STATE_OVERCLOCK, overclock)
        outState.putString(STATE_ADDRESS_COIN, addressCoin)
    }

    override fun onStart() {
        super.onStart()
        handler.post(refresh)
    }

    override fun onStop() {
        handler.removeCallbacks(refresh)
        super.onStop()
    }

    private fun bindViews() {
        configView = findViewById(R.id.configView)
        algoSpinner = findViewById(R.id.algoSpinner)
        coinSpinner = findViewById(R.id.coinSpinner)
        addressLabel = findViewById(R.id.addressLabel)
        addressInput = findViewById(R.id.addressInput)
        scanButton = findViewById(R.id.scanButton)
        poolSpinner = findViewById(R.id.poolSpinner)
        customPoolInput = findViewById(R.id.customPoolInput)
        poolNote = findViewById(R.id.poolNote)
        workerInput = findViewById(R.id.workerInput)
        threadsAuto = findViewById(R.id.threadsAuto)
        threadsManual = findViewById(R.id.threadsManual)
        threadsSeek = findViewById(R.id.threadsSeek)
        threadsValue = findViewById(R.id.threadsValue)
        modeEco = findViewById(R.id.modeEco)
        modeBalanced = findViewById(R.id.modeBalanced)
        modeMax = findViewById(R.id.modeMax)
        modeHint = findViewById(R.id.modeHint)
        overclockButton = findViewById(R.id.overclockButton)
        overclockActive = findViewById(R.id.overclockActive)
        modeCurrent = findViewById(R.id.modeCurrent)
        advancedPanel = findViewById(R.id.advancedPanel)
        advancedToggle = findViewById(R.id.advancedToggle)
        datasetLabel = findViewById(R.id.datasetLabel)
        datasetGroup = findViewById(R.id.datasetGroup)
        datasetHint = findViewById(R.id.datasetHint)
        datasetAuto = findViewById(R.id.datasetAuto)
        datasetLight = findViewById(R.id.datasetLight)
        datasetFull = findViewById(R.id.datasetFull)
        jitCheck = findViewById(R.id.jitCheck)
        lowBatterySeek = findViewById(R.id.lowBatterySeek)
        lowBatteryValue = findViewById(R.id.lowBatteryValue)
        selfTestButton = findViewById(R.id.selfTestButton)
        selfTestResult = findViewById(R.id.selfTestResult)
        configError = findViewById(R.id.configError)
        lastEndText = findViewById(R.id.lastEndText)
        startButton = findViewById(R.id.startButton)

        miningView = findViewById(R.id.miningView)
        miningTitle = findViewById(R.id.miningTitle)
        modeBanner = findViewById(R.id.modeBanner)
        terminalScroll = findViewById(R.id.terminalScroll)
        terminalText = findViewById(R.id.terminalText)
        terminalText.setText("", TextView.BufferType.EDITABLE)
        cardHashrate = Card(findViewById(R.id.cardHashrate), "Hashrate")
        cardTemperature = Card(findViewById(R.id.cardTemperature), "Temperature")
        cardBattery = Card(findViewById(R.id.cardBattery), "Battery")
        cardShares = Card(findViewById(R.id.cardShares), "Shares")
        throttleText = findViewById(R.id.throttleText)
        stopButton = findViewById(R.id.stopButton)
    }

    private fun setupConfig() {
        val algorithms = Algorithm.values().toList()
        algoSpinner.adapter = textAdapter(algorithms.map { it.displayName })
        algoSpinner.setSelection(algorithms.indexOf(settings.algorithm))
        algoSpinner.onItemSelectedListener = onSelected { position ->
            val algorithm = algorithms[position]
            if (algorithm != settings.algorithm) settings.algorithm = algorithm
            loadCoins(algorithm)
        }
        loadCoins(settings.algorithm)

        threadsSeek.max = max(0, cores - 1)
        threadsSeek.progress = (settings.threadsManual - 1).coerceIn(0, threadsSeek.max)
        if (settings.threadsAuto) threadsAuto.isChecked = true else threadsManual.isChecked = true
        when (settings.mode) {
            MiningMode.ECO -> modeEco.isChecked = true
            MiningMode.BALANCED -> modeBalanced.isChecked = true
            MiningMode.MAX -> modeMax.isChecked = true
        }
        val threadsListener = View.OnClickListener { updateThreadsText() }
        threadsAuto.setOnClickListener(threadsListener)
        threadsManual.setOnClickListener(threadsListener)
        modeEco.setOnClickListener(threadsListener)
        modeBalanced.setOnClickListener(threadsListener)
        modeMax.setOnClickListener(threadsListener)
        threadsSeek.setOnSeekBarChangeListener(object : SeekBar.OnSeekBarChangeListener {
            override fun onProgressChanged(bar: SeekBar, progress: Int, fromUser: Boolean) {
                if (fromUser) threadsManual.isChecked = true
                updateThreadsText()
            }
            override fun onStartTrackingTouch(bar: SeekBar) {}
            override fun onStopTrackingTouch(bar: SeekBar) {}
        })
        updateThreadsText()

        datasetAuto.isChecked = true
        lowBatterySeek.max = SafetyPolicy.MAX_LOW_BATTERY - SafetyPolicy.MIN_LOW_BATTERY
        lowBatterySeek.progress = SafetyPolicy.DEFAULT_LOW_BATTERY - SafetyPolicy.MIN_LOW_BATTERY
        lowBatterySeek.setOnSeekBarChangeListener(object : SeekBar.OnSeekBarChangeListener {
            override fun onProgressChanged(bar: SeekBar, progress: Int, fromUser: Boolean) = updateLowBatteryText()
            override fun onStartTrackingTouch(bar: SeekBar) {}
            override fun onStopTrackingTouch(bar: SeekBar) {}
        })
        updateLowBatteryText()

        advancedToggle.setOnClickListener {
            val open = advancedPanel.visibility != View.VISIBLE
            advancedPanel.visibility = if (open) View.VISIBLE else View.GONE
            advancedToggle.text = if (open) "▾ Advanced settings" else "▸ Advanced settings"
        }
        findViewById<TextView>(R.id.cpuInfo).text = NativeBridge.nativeInit()
        scanButton.visibility = if (packageManager.hasSystemFeature(PackageManager.FEATURE_CAMERA_ANY)) View.VISIBLE else View.GONE
        scanButton.setOnClickListener { onScanPressed() }
        overclockButton.setOnClickListener { onOverclockPressed() }
        findViewById<View>(R.id.tabletButton).setOnClickListener {
            startActivity(Intent(this, TabletOptimizerActivity::class.java))
        }
        selfTestButton.setOnClickListener { runSelfTest() }
        startButton.setOnClickListener { onStartPressed() }
        stopButton.setOnClickListener { onStopPressed() }
    }

    private fun loadCoins(algorithm: Algorithm) {
        coins = Coins.forAlgorithm(algorithm)
        coinSpinner.adapter = CoinAdapter(coins)
        val saved = coins.indexOfFirst { it.ticker == settings.coinTicker }
        coinSpinner.setSelection(if (saved >= 0) saved else 0)
        coinSpinner.onItemSelectedListener = onSelected { position ->
            val coin = coins[position]
            if (coin.ticker != settings.coinTicker) {
                settings.coinTicker = coin.ticker
                settings.poolIndex = 0
            }
            loadPools(coin)
        }
        val randomx = algorithm == Algorithm.RANDOMX
        for (v in listOf(datasetLabel, datasetGroup, datasetHint, jitCheck)) v.visibility = if (randomx) View.VISIBLE else View.GONE
        loadPools(coins[coinSpinner.selectedItemPosition.coerceIn(0, coins.size - 1)])
    }

    private fun loadPools(coin: Coin) {
        addressLabel.text = "3 · ${coin.addressLabel}"
        if (addressCoin != coin.ticker) {
            addressCoin = coin.ticker
            val saved = settings.address(coin)
            addressInput.setText(saved)
            addressInput.setSelection(saved.length)
        }
        val entries = coin.pools.map { it.toString() } + "Custom URL…"
        poolSpinner.adapter = textAdapter(entries)
        val index = settings.poolIndex
        poolSpinner.setSelection(if (index in coin.pools.indices) index else if (index == -1) entries.size - 1 else 0)
        customPoolInput.setText(settings.customPool)
        poolSpinner.onItemSelectedListener = onSelected { position ->
            val custom = position == coin.pools.size
            settings.poolIndex = if (custom) -1 else position
            customPoolInput.visibility = if (custom) View.VISIBLE else View.GONE
            poolNote.text = if (custom) "Pool not verified by the project: check the algorithm, port and TLS in the pool's official guide." else coin.poolNote
        }
    }

    private fun currentMode() = when {
        modeEco.isChecked -> MiningMode.ECO
        modeMax.isChecked -> MiningMode.MAX
        else -> MiningMode.BALANCED
    }

    private fun chosenThreads(): Int = when {
        overclock -> ThreadPolicy.overclock(cores)
        threadsAuto.isChecked -> ThreadPolicy.auto(currentMode(), cores)
        else -> ThreadPolicy.manual(threadsSeek.progress + 1, cores)
    }

    private fun modeLabel() = if (overclock) "OVERCLOCKING" else currentMode().name

    private fun updateThreadsText() {
        val threads = chosenThreads()
        threadsValue.text = when {
            overclock -> "$threads thread(s) of $cores cores (OVERCLOCKING: every core, normal priority)"
            threadsAuto.isChecked -> "$threads thread(s) of $cores cores (auto, ${currentMode().name.lowercase()} mode)"
            else -> "$threads thread(s) of $cores cores"
        }
        modeHint.text = when (currentMode()) {
            MiningMode.ECO -> "Eco: fewer threads, battery life and temperature first."
            MiningMode.BALANCED -> "Balanced: half of the cores."
            MiningMode.MAX -> "Max: every core but one. Thermal and battery protections stay on."
        }
        for (v in listOf<View>(threadsAuto, threadsManual, threadsSeek, modeEco, modeBalanced, modeMax)) v.isEnabled = !overclock
        overclockButton.text = if (overclock) "OVERCLOCKING: ON (tap to turn off)" else "OVERCLOCKING"
        overclockActive.visibility = if (overclock) View.VISIBLE else View.GONE
        modeCurrent.text = "Current mode: ${modeLabel()}"
        modeCurrent.setTextColor(getColor(if (overclock) R.color.error else R.color.text_secondary))
    }

    private fun onOverclockPressed() {
        if (overclock) {
            overclock = false
            updateThreadsText()
            return
        }
        AlertDialog.Builder(this)
            .setTitle("Are you sure?")
            .setMessage("OVERCLOCKING uses every core at normal priority: the tablet will run hotter, " +
                "draw more power and drain its battery faster.\n\nFloppaMiner does not touch voltage, " +
                "frequencies or the kernel: Android keeps the last word. Protections stay on: " +
                "thermal throttling from a 40 °C battery, stop at 45 °C.")
            .setPositiveButton("YES") { _, _ ->
                overclock = true
                updateThreadsText()
            }
            .setNegativeButton("NO", null)
            .show()
    }

    private fun updateLowBatteryText() {
        lowBatteryValue.text = "Stop at ${lowBatterySeek.progress + SafetyPolicy.MIN_LOW_BATTERY}% when not charging"
    }

    private fun runSelfTest() {
        if (MinerState.serviceActive) return
        if (!CapabilityProbe.selfTestBusy.compareAndSet(false, true)) {
            selfTestButton.isEnabled = false
            selfTestResult.text = SELF_TEST_RUNNING
            return
        }
        selfTestButton.isEnabled = false
        selfTestResult.text = SELF_TEST_RUNNING
        Thread {
            val probes = listOf(
                ProbeService.RANDOMX_JIT to "RandomX JIT",
                ProbeService.RANDOMX_INTERPRETER_HW_AES to "RandomX interpreter, hardware AES",
                ProbeService.RANDOMX_INTERPRETER_SOFT_AES to "RandomX interpreter, software AES",
                ProbeService.VERUS_HARDWARE to "VerusHash ARMv8 AES/PMULL",
                ProbeService.VERUS_PORTABLE to "VerusHash portable",
            )
            val report = try {
                probes.joinToString("\n") { (kind, label) ->
                    val r = CapabilityProbe.run(this, kind)
                    (if (r.passed) "PASS " else "FAIL ") + "$label: ${r.detail}"
                }.also { CapabilityProbe.lastSelfTestReport = it }
            } finally {
                CapabilityProbe.selfTestBusy.set(false)
            }
            runOnUiThread {
                if (!isDestroyed) {
                    selfTestButton.isEnabled = true
                    selfTestResult.text = report
                }
            }
        }.apply { name = "floppa-selftest" }.start()
    }

    private fun showError(text: String?) {
        configError.text = text ?: ""
        configError.visibility = if (text.isNullOrEmpty()) View.GONE else View.VISIBLE
    }

    private fun onStartPressed() {
        showError(null)
        if (MinerState.serviceActive) return
        if (CapabilityProbe.selfTestBusy.get()) return showError("The self-test is running: START works again when its result appears.")
        val coin = coins.getOrNull(coinSpinner.selectedItemPosition) ?: return showError("Choose a coin")
        val address = addressInput.text.toString().trim()
        when (val check = AddressCheck.check(coin, address)) {
            is AddressCheck.Result.Invalid -> return showError(check.reason)
            AddressCheck.Result.Ok -> {}
        }
        val worker = workerInput.text.toString().trim()
        if (!WorkerName.isValid(worker)) return showError("Worker: letters, digits, - and _ only (32 max)")
        val pools = if (poolSpinner.selectedItemPosition == coin.pools.size) {
            val parsed = PoolAddress.parse(customPoolInput.text.toString())
                ?: return showError("Pool connection failed: invalid URL (stratum+tcp://host:port or stratum+ssl://host:port)")
            settings.customPool = customPoolInput.text.toString().trim()
            listOf(parsed)
        } else {
            val first = poolSpinner.selectedItemPosition.coerceIn(0, coin.pools.size - 1)
            listOf(coin.pools[first]) + coin.pools.filterIndexed { i, _ -> i != first }
        }
        val reading = monitor.read()
        val lowBattery = lowBatterySeek.progress + SafetyPolicy.MIN_LOW_BATTERY
        if (reading.thermalStatus >= ThermalStatus.CRITICAL)
            return showError("Thermal limit reached: thermal status ${ThermalStatus.name(reading.thermalStatus)}")
        if (reading.batteryTempC != null && reading.batteryTempC >= SafetyPolicy.BATTERY_STOP_C)
            return showError(SafetyPolicy.BATTERY_STOP_MESSAGE + " (battery at ${"%.1f".format(reading.batteryTempC)} °C)")
        if (reading.batteryPercent != null && reading.batteryPercent in 1..SafetyPolicy.HARD_FLOOR_PERCENT)
            return showError("Battery too low: ${reading.batteryPercent}% (minimum ${SafetyPolicy.HARD_FLOOR_PERCENT}% even on a charger)")
        if (reading.batteryPercent != null && !reading.charging && reading.batteryPercent <= lowBattery)
            return showError("Battery too low: ${reading.batteryPercent}% (threshold $lowBattery%)")

        settings.threadsAuto = threadsAuto.isChecked
        settings.threadsManual = threadsSeek.progress + 1
        settings.mode = currentMode()
        settings.saveAddress(coin, address)
        val (login, password) = poolCredentials(coin, address, worker)
        val request = MiningService.Request(
            coinTicker = coin.ticker,
            pools = pools,
            login = login,
            password = password,
            threads = chosenThreads(),
            ecoThreads = ThreadPolicy.auto(MiningMode.ECO, cores),
            dataset = when {
                datasetFull.isChecked -> 1
                datasetLight.isChecked -> 2
                else -> 0
            },
            allowJit = jitCheck.isChecked,
            lowBatteryPercent = lowBattery,
            modeLabel = modeLabel(),
            overclock = overclock,
        )
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU &&
            checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) != PackageManager.PERMISSION_GRANTED
        ) {
            pendingStart = request
            requestPermissions(arrayOf(Manifest.permission.POST_NOTIFICATIONS), REQUEST_NOTIFICATIONS)
            return
        }
        launch(request)
    }

    private fun onScanPressed() {
        showError(null)
        if (checkSelfPermission(Manifest.permission.CAMERA) == PackageManager.PERMISSION_GRANTED) {
            startActivityForResult(Intent(this, ScanActivity::class.java), REQUEST_SCAN)
        } else {
            requestPermissions(arrayOf(Manifest.permission.CAMERA), REQUEST_CAMERA)
        }
    }

    override fun onActivityResult(requestCode: Int, resultCode: Int, data: Intent?) {
        super.onActivityResult(requestCode, resultCode, data)
        if (requestCode != REQUEST_SCAN || resultCode != RESULT_OK) return
        val coin = coins.getOrNull(coinSpinner.selectedItemPosition) ?: return
        val text = data?.getStringExtra(ScanActivity.EXTRA_TEXT) ?: return
        when (val result = WalletQr.parse(coin, text)) {
            is WalletQr.Result.Address -> {
                addressInput.setText(result.address)
                addressInput.setSelection(result.address.length)
            }
            is WalletQr.Result.Refused -> showError(result.reason)
        }
    }

    override fun onRequestPermissionsResult(requestCode: Int, permissions: Array<out String>, grantResults: IntArray) {
        super.onRequestPermissionsResult(requestCode, permissions, grantResults)
        if (requestCode == REQUEST_CAMERA) {
            if (grantResults.firstOrNull() == PackageManager.PERMISSION_GRANTED)
                startActivityForResult(Intent(this, ScanActivity::class.java), REQUEST_SCAN)
            else showError("Camera denied: type or paste the address instead. " +
                "To scan later, allow FloppaMiner's camera access in Android settings.")
            return
        }
        if (requestCode != REQUEST_NOTIFICATIONS) return
        val request = pendingStart
        pendingStart = null
        if (grantResults.firstOrNull() == PackageManager.PERMISSION_GRANTED) {
            if (request != null) launch(request) else onStartPressed()
        } else showError("The notification is mandatory: it is what keeps mining visible and stoppable. " +
            "Allow FloppaMiner's notifications in Android settings to start.")
    }

    private fun launch(request: MiningService.Request) {
        val nm = getSystemService(NotificationManager::class.java)
        if (nm != null && !nm.areNotificationsEnabled())
            return showError("FloppaMiner's notifications are turned off: mining does not start without a visible notification.")
        clearTerminal()
        lastLogSeq = 0L
        MinerState.endReason = null
        startRequestedAt = System.currentTimeMillis()
        startForegroundService(request.toIntent(this))
        handler.removeCallbacks(refresh)
        handler.post(refresh)
    }

    private fun onStopPressed() {
        stopButton.isEnabled = false
        stopButton.text = "STOPPING…"
        startService(Intent(this, MiningService::class.java).setAction(MiningService.ACTION_STOP))
    }

    private val refresh = object : Runnable {
        override fun run() {
            val starting = System.currentTimeMillis() - startRequestedAt < 3_000
            val mining = MinerState.serviceActive || starting
            configView.visibility = if (mining) View.GONE else View.VISIBLE
            miningView.visibility = if (mining) View.VISIBLE else View.GONE
            if (mining) updateMining() else updateConfigStatus()
            handler.postDelayed(this, if (mining && !settings.ultraLight) 1_000 else 2_000)
        }
    }

    private fun updateConfigStatus() {
        stopButton.isEnabled = true
        stopButton.show("STOP")
        val reason = MinerState.endReason
        lastEndText.visibility = if (reason == null) View.GONE else View.VISIBLE
        if (reason != null) {
            lastEndText.show("Last session: $reason")
            lastEndText.setTextColor(getColor(if (MinerState.endWasError) R.color.error else R.color.text_secondary))
        }
        startButton.isEnabled = !MinerState.serviceActive
        val selfTesting = CapabilityProbe.selfTestBusy.get()
        selfTestButton.isEnabled = !selfTesting
        val lastReport = CapabilityProbe.lastSelfTestReport
        if (selfTesting) selfTestResult.show(SELF_TEST_RUNNING)
        else if (lastReport != null) selfTestResult.show(lastReport)
    }

    private fun updateMining() {
        stats.refresh()
        if (stats.phase != engineTextPhase) {
            engineTextPhase = stats.phase
            engineText = NativeBridge.nativeGetText().getOrNull(0) ?: ""
        }
        val coin = MinerState.coin
        val link = if (stats.connected) "connected" else if (MinerState.networkAvailable) "not connected" else "no network"
        miningTitle.show("${coin?.displayName ?: ""} · ${MinerState.poolLabel} · $link\n$engineText")

        if (MinerState.overclock) {
            modeBanner.show("OVERCLOCKING ACTIVE — Temperature and power draw may increase.")
            modeBanner.setBackgroundResource(R.drawable.bg_alert)
            modeBanner.setTextColor(getColor(R.color.text))
        } else {
            modeBanner.show("Mode: ${MinerState.modeLabel}")
            modeBanner.background = null
            modeBanner.setTextColor(getColor(R.color.text_secondary))
        }

        cardHashrate.value.show(when {
            MinerState.probing -> "Checking…"
            stats.phase == NativeStats.PHASE_MINING && !stats.connected -> "Paused"
            stats.phase == NativeStats.PHASE_MINING -> Format.hashrate(stats.hashrate10s)
            else -> phaseText(stats.phase)
        })
        cardHashrate.detail.show("avg ${Format.hashrate(stats.hashrateAvg)} · ${stats.threadsActive}/${stats.threadsConfigured} threads · ${Format.uptime(stats.uptimeSeconds)}")

        val r = MinerState.lastReading
        val t = r?.batteryTempC
        cardTemperature.value.show(if (t != null) "%.1f °C".format(t) else "N/A")
        cardTemperature.value.setTextColor(getColor(when {
            t == null -> R.color.text
            t >= SafetyPolicy.BATTERY_THROTTLE_C -> R.color.error
            else -> R.color.text
        }))
        cardTemperature.detail.show((if (t != null) "%.1f °F · ".format(Temperature.toFahrenheit(t)) else "") +
            "battery · thermal ${ThermalStatus.name(r?.thermalStatus ?: -1)}")

        cardBattery.value.show(r?.batteryPercent?.let { "$it%" + if (r.charging) " ⚡" else "" } ?: "N/A")
        val power = when {
            r == null -> "N/A"
            r.charging -> "charging"
            r.powerWatts != null -> "%.2f W".format(r.powerWatts)
            else -> "power N/A"
        }
        val left = when {
            r == null -> "left N/A"
            r.charging -> null
            else -> "left ${r.remaining}" + if (r.remainingSource.isNotEmpty()) " (${r.remainingSource})" else ""
        }
        cardBattery.detail.show(listOfNotNull(power, left, if (r?.powerSave == true) "battery saver on" else null).joinToString(" · "))

        cardShares.value.show("${stats.accepted}")
        cardShares.value.setTextColor(getColor(if (stats.accepted > 0) R.color.good else R.color.text))
        cardShares.detail.show("accepted · ${stats.rejected} rejected · ${stats.stale} stale · ${stats.submitted} sent")

        val throttle = MinerState.throttleReason
        throttleText.visibility = if (throttle == null) View.GONE else View.VISIBLE
        if (throttle != null) {
            throttleText.show(if (MinerState.thermalThrottling) throttle else "Protection active: $throttle")
            throttleText.setTextColor(getColor(if (MinerState.thermalThrottling) R.color.error else R.color.warn))
        }
        if (MinerState.serviceActive) {
            if (stopButton.text != "STOPPING…") stopButton.isEnabled = true
        }
        appendLogs()
    }

    private fun phaseText(phase: Int) = when (phase) {
        NativeStats.PHASE_SELF_TEST -> "Self-test…"
        NativeStats.PHASE_CONNECTING -> "Connecting…"
        NativeStats.PHASE_PREPARING -> "Dataset…"
        NativeStats.PHASE_STOPPING -> "Stopping…"
        NativeStats.PHASE_FAILED -> "Error"
        else -> "—"
    }

    private fun terminalLimit() = if (settings.ultraLight) TERMINAL_LINES_LIGHT else TERMINAL_LINES

    private fun clearTerminal() {
        terminalText.editableText?.clear()
        terminalLineEnds.clear()
    }

    private fun appendLogs() {
        if (NativeBridge.nativeLogSeq() == lastLogSeq) return
        val batch = NativeBridge.nativeGetLogs(lastLogSeq)
        if (batch.isEmpty()) return
        lastLogSeq = batch[0].toLongOrNull() ?: lastLogSeq
        if (batch.size == 1) return
        val text = terminalText.editableText ?: return
        val atBottom = terminalScroll.scrollY + terminalScroll.height >= terminalText.height - 48
        for (i in 1 until batch.size) {
            val line = batch[i]
            if (line.isEmpty()) continue
            val color = when (line[0]) {
                'E' -> R.color.error
                'W' -> R.color.warn
                'G' -> R.color.good
                'S' -> R.color.stat
                else -> R.color.info
            }
            val start = text.length
            text.append(line, 1, line.length).append('\n')
            text.setSpan(ForegroundColorSpan(getColor(color)), start, text.length, Spanned.SPAN_EXCLUSIVE_EXCLUSIVE)
            terminalLineEnds.addLast(text.length - start)
        }
        var drop = 0
        while (terminalLineEnds.size > terminalLimit()) drop += terminalLineEnds.removeFirst()
        if (drop > 0) text.delete(0, drop)
        if (atBottom) terminalScroll.post { terminalScroll.fullScroll(View.FOCUS_DOWN) }
    }

    private fun TextView.show(value: CharSequence) {
        if (!TextUtils.equals(text, value)) text = value
    }

    private fun textAdapter(items: List<String>) = ArrayAdapter(this, R.layout.item_text, items)

    private inner class CoinAdapter(private val items: List<Coin>) : ArrayAdapter<Coin>(this@MainActivity, R.layout.item_coin, items) {
        override fun getView(position: Int, convertView: View?, parent: ViewGroup) = row(position, convertView, parent)
        override fun getDropDownView(position: Int, convertView: View?, parent: ViewGroup) = row(position, convertView, parent)
        private fun row(position: Int, convertView: View?, parent: ViewGroup): View {
            val view = convertView ?: layoutInflater.inflate(R.layout.item_coin, parent, false)
            val coin = items[position]
            view.findViewById<CoinBadgeView>(R.id.coinBadge).setCoin(coin)
            view.findViewById<TextView>(R.id.coinName).text = coin.displayName
            return view
        }
    }

    private fun onSelected(action: (Int) -> Unit) = object : AdapterView.OnItemSelectedListener {
        override fun onItemSelected(parent: AdapterView<*>, view: View?, position: Int, id: Long) = action(position)
        override fun onNothingSelected(parent: AdapterView<*>) {}
    }

    private companion object {
        const val STATE_OVERCLOCK = "overclock"
        const val SELF_TEST_RUNNING = "Self-test running in a separate process (a few seconds, 256 MiB per test)…"
        const val STATE_ADDRESS_COIN = "address_coin"
        const val TERMINAL_LINES_LIGHT = 200
        const val REQUEST_NOTIFICATIONS = 1
        const val REQUEST_CAMERA = 2
        const val REQUEST_SCAN = 3
        const val TERMINAL_LINES = 500
    }
}
