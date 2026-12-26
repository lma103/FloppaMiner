package com.floppaminer.android

import android.app.Activity
import android.app.ActivityManager
import android.app.AlertDialog
import android.app.AppOpsManager
import android.app.usage.UsageStatsManager
import android.content.Intent
import android.content.pm.ApplicationInfo
import android.content.pm.PackageManager
import android.content.pm.ResolveInfo
import android.net.Uri
import android.os.Build
import android.os.Bundle
import android.os.PowerManager
import android.os.Process
import android.provider.Settings as AndroidSettings
import android.view.View
import android.view.inputmethod.InputMethodManager
import android.widget.Button
import android.widget.LinearLayout
import android.widget.RadioButton
import android.widget.TextView

class TabletOptimizerActivity : Activity() {
    private lateinit var settings: Settings
    private lateinit var stats: TextView
    private lateinit var modeHint: TextView
    private lateinit var safe: RadioButton
    private lateinit var aggressive: RadioButton
    private lateinit var optimizeButton: Button
    private lateinit var optimizeResult: TextView
    private lateinit var usageRow: View
    private lateinit var scanStatus: TextView
    private lateinit var heavyLabel: View
    private lateinit var heavyList: LinearLayout
    private lateinit var optionalLabel: View
    private lateinit var optionalList: LinearLayout
    private lateinit var protectedLabel: View
    private lateinit var protectedList: TextView

    private var facts: List<AppAdvisor.AppFacts>? = null
    private var dynamicProtected: Set<String> = emptySet()
    private var scanning = false

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        setContentView(R.layout.activity_tablet)
        settings = Settings(this)
        stats = findViewById(R.id.tabletStats)
        modeHint = findViewById(R.id.tabletModeHint)
        safe = findViewById(R.id.tabletSafe)
        aggressive = findViewById(R.id.tabletAggressive)
        optimizeButton = findViewById(R.id.optimizeSelfButton)
        optimizeResult = findViewById(R.id.optimizeSelfResult)
        usageRow = findViewById(R.id.usageRow)
        scanStatus = findViewById(R.id.scanStatusText)
        heavyLabel = findViewById(R.id.heavyLabel)
        heavyList = findViewById(R.id.heavyList)
        optionalLabel = findViewById(R.id.optionalLabel)
        optionalList = findViewById(R.id.optionalList)
        protectedLabel = findViewById(R.id.protectedLabel)
        protectedList = findViewById(R.id.protectedList)

        safe.setOnClickListener { setMode(false) }
        aggressive.setOnClickListener {
            safe.isChecked = true
            AlertDialog.Builder(this)
                .setMessage("Aggressive mode: some tablet features may become unavailable. " +
                    "Critical system components are protected.")
                .setPositiveButton("CONTINUE") { _, _ -> setMode(true) }
                .setNegativeButton("CANCEL", null)
                .show()
        }
        optimizeButton.setOnClickListener { toggleUltraLight() }
        findViewById<View>(R.id.scanAppsButton).setOnClickListener { scanApps() }
        findViewById<View>(R.id.usageButton).setOnClickListener {
            startSettings(Intent(AndroidSettings.ACTION_USAGE_ACCESS_SETTINGS))
        }
        setMode(false)
        showUltraLight()
    }

    override fun onResume() {
        super.onResume()
        showStats()
        if (facts != null) scanApps()
    }

    private fun setMode(isAggressive: Boolean) {
        aggressive.isChecked = isAggressive
        safe.isChecked = !isAggressive
        modeHint.text = if (isAggressive)
            "AGGRESSIVE: also suggests disabling known optional preinstalled apps, from their Android settings (reversible). Critical components and unknown packages are never suggested."
        else "SAFE: only suggests closing, restricting in the background or uninstalling non-essential apps."
        render()
    }

    private fun showStats() {
        val am = getSystemService(ActivityManager::class.java)
        val mem = ActivityManager.MemoryInfo().also { am?.getMemoryInfo(it) }
        val usedMb = (mem.totalMem - mem.availMem) shr 20
        val totalMb = mem.totalMem shr 20
        val r = DeviceMonitor(this).read()
        stats.text = buildString {
            append("RAM used    : ").append(usedMb).append(" / ").append(totalMb).append(" MiB\n")
            append("Battery     : ").append(r.batteryPercent?.let { "$it%" + if (r.charging) " (charging)" else "" } ?: "N/A").append('\n')
            append("Temperature : ").append(r.batteryTempC?.let { "%.1f °C (battery)".format(it) } ?: "N/A").append('\n')
            append("Mode        : ").append(if (aggressive.isChecked) "AGGRESSIVE" else "SAFE")
        }
    }

    private fun toggleUltraLight() {
        settings.ultraLight = !settings.ultraLight
        NativeBridge.nativeSetVerboseLogcat(!settings.ultraLight)
        showUltraLight()
    }

    private fun showUltraLight() {
        val on = settings.ultraLight
        optimizeButton.text = if (on) "FLOPPAMINER OPTIMIZED — back to normal mode" else "OPTIMIZE FLOPPAMINER"
        optimizeResult.text = (if (on) "Ultra-light profile on: mining screen refreshed every 2 s, terminal limited to 200 lines, " +
            "system log reduced to warnings and errors.\n" else "Normal profile: mining screen refreshed every second, 500-line terminal.\n") +
            "Always on: no service besides mining, no periodic task, test process closed after use, " +
            "no refresh with the screen off or the app in the background, notification every 10 s (60 s with the screen off)."
        showStats()
    }

    @Suppress("DEPRECATION")
    private fun usageAccessGranted(): Boolean {
        val ops = getSystemService(AppOpsManager::class.java) ?: return false
        return ops.unsafeCheckOpNoThrow(AppOpsManager.OPSTR_GET_USAGE_STATS, Process.myUid(), packageName) ==
            AppOpsManager.MODE_ALLOWED
    }

    private fun scanApps() {
        if (scanning) return
        scanning = true
        scanStatus.text = "Analyzing visible apps…"
        val usage = usageAccessGranted()
        usageRow.visibility = if (usage) View.GONE else View.VISIBLE
        Thread {
            val result = try {
                collectFacts(usage)
            } catch (e: RuntimeException) {
                null
            }
            runOnUiThread {
                scanning = false
                if (isFinishing || isDestroyed) return@runOnUiThread
                if (result == null) {
                    scanStatus.text = "Analysis not possible on this device."
                    return@runOnUiThread
                }
                facts = result
                scanStatus.text = "${result.size} apps analyzed (those Android makes visible to a normal app). " +
                    (if (usage) "Background time: last 24 hours, measured by Android."
                    else "Without usage access, only the battery status helps spot background activity.") +
                    " Each app's CPU/RAM use is not accessible without root."
                render()
            }
        }.apply { name = "floppa-app-scan" }.start()
    }

    private fun collectFacts(usage: Boolean): List<AppAdvisor.AppFacts> {
        val pm = packageManager
        val power = getSystemService(PowerManager::class.java)
        val launcherIntent = Intent(Intent.ACTION_MAIN).addCategory(Intent.CATEGORY_LAUNCHER)
        val names = linkedSetOf<String>()
        for (ri in queryActivities(pm, launcherIntent)) names += ri.activityInfo.packageName
        names += AppAdvisor.OPTIONAL_PACKAGES
        names += KNOWN_PROTECTED

        val dynamic = mutableSetOf<String>()
        resolveHome(pm)?.activityInfo?.packageName?.let { dynamic += it }
        getSystemService(InputMethodManager::class.java)?.enabledInputMethodList?.forEach { dynamic += it.packageName }
        dynamicProtected = dynamic

        val now = System.currentTimeMillis()
        var day: Map<String, android.app.usage.UsageStats> = emptyMap()
        var month: Map<String, android.app.usage.UsageStats> = emptyMap()
        if (usage) {
            val usm = getSystemService(UsageStatsManager::class.java)
            if (usm != null) {
                day = usm.queryAndAggregateUsageStats(now - DAY_MS, now) ?: emptyMap()
                month = usm.queryAndAggregateUsageStats(now - 30 * DAY_MS, now) ?: emptyMap()
            }
        }
        val out = ArrayList<AppAdvisor.AppFacts>()
        for (name in names) {
            val info = try {
                applicationInfo(pm, name)
            } catch (e: PackageManager.NameNotFoundException) {
                null
            } ?: continue
            val d = day[name]
            val m = month[name]
            out += AppAdvisor.AppFacts(
                packageName = name,
                label = pm.getApplicationLabel(info).toString(),
                system = info.flags and ApplicationInfo.FLAG_SYSTEM != 0,
                enabled = info.enabled,
                stopped = info.flags and ApplicationInfo.FLAG_STOPPED != 0,
                batteryUnrestricted = power?.isIgnoringBatteryOptimizations(name) ?: false,
                foregroundMs24h = if (usage) d?.totalTimeInForeground ?: 0L else null,
                serviceMs24h = if (usage) d?.totalTimeForegroundServiceUsed ?: 0L else null,
                lastUsedMs = if (usage) m?.lastTimeUsed ?: 0L else null,
            )
        }
        return out
    }

    @Suppress("DEPRECATION")
    private fun queryActivities(pm: PackageManager, intent: Intent): List<ResolveInfo> =
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) pm.queryIntentActivities(intent, PackageManager.ResolveInfoFlags.of(0))
        else pm.queryIntentActivities(intent, 0)

    @Suppress("DEPRECATION")
    private fun resolveHome(pm: PackageManager): ResolveInfo? {
        val home = Intent(Intent.ACTION_MAIN).addCategory(Intent.CATEGORY_HOME)
        return if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU)
            pm.resolveActivity(home, PackageManager.ResolveInfoFlags.of(PackageManager.MATCH_DEFAULT_ONLY.toLong()))
        else pm.resolveActivity(home, PackageManager.MATCH_DEFAULT_ONLY)
    }

    @Suppress("DEPRECATION")
    private fun applicationInfo(pm: PackageManager, name: String): ApplicationInfo =
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU)
            pm.getApplicationInfo(name, PackageManager.ApplicationInfoFlags.of(PackageManager.MATCH_DISABLED_COMPONENTS.toLong()))
        else pm.getApplicationInfo(name, PackageManager.MATCH_DISABLED_COMPONENTS)

    private fun render() {
        showStats()
        val all = facts ?: return
        val now = System.currentTimeMillis()
        val advice = all.map { AppAdvisor.classify(it, packageName, dynamicProtected, aggressive.isChecked, now) }

        heavyList.removeAllViews()
        val heavy = AppAdvisor.heavy(advice)
        heavyLabel.visibility = View.VISIBLE
        if (heavy.isEmpty()) heavyList.addView(hint("No non-essential app with background activity found."))
        for (a in heavy) heavyList.addView(row(heavyList, a, showUsage = true))

        optionalList.removeAllViews()
        val suggestions = AppAdvisor.suggestions(advice)
        optionalLabel.visibility = View.VISIBLE
        if (suggestions.isEmpty()) optionalList.addView(hint("Nothing to suggest in this mode."))
        for (a in suggestions) optionalList.addView(row(optionalList, a, showUsage = false))

        protectedLabel.visibility = View.VISIBLE
        val protected = advice.filter { it.category == AppAdvisor.Category.ESSENTIAL }.map { it.facts.label }.sorted()
        val unknown = advice.count { it.category == AppAdvisor.Category.UNKNOWN }
        protectedList.text = (if (protected.isEmpty()) "" else protected.joinToString(", ") + ".\n") +
            "Plus the system UI, settings, installer, permissions, network, telephony, " +
            "Bluetooth, the active keyboard, the active launcher, Play Services, WebView, storage and security, " +
            "even when not listed. $unknown preinstalled app(s) with an unverified role: never suggested."
    }

    private fun hint(text: String) = TextView(this).apply {
        this.text = text
        setTextColor(getColor(R.color.text_dim))
        textSize = 12f
    }

    private fun row(parent: LinearLayout, a: AppAdvisor.Advice, showUsage: Boolean): View {
        val v = layoutInflater.inflate(R.layout.item_app, parent, false)
        v.findViewById<TextView>(R.id.appName).text = a.facts.label
        v.findViewById<TextView>(R.id.appPackage).text = a.facts.packageName
        val usage = if (showUsage && a.facts.serviceMs24h != null)
            "\nBackground (24 h): ${Format.duration((a.facts.serviceMs24h) / 3_600_000.0)} in a foreground service" else ""
        v.findViewById<TextView>(R.id.appDetails).text =
            "Category: ${a.category.label}\nStatus: ${a.status}\nReason: ${a.reason}\nLikely impact: ${a.impact}" +
                usage + if (a.suggestion != AppAdvisor.Suggestion.NONE) "\nAdvice: ${a.suggestion.label}" else ""
        v.findViewById<View>(R.id.appSettings).setOnClickListener {
            startSettings(Intent(AndroidSettings.ACTION_APPLICATION_DETAILS_SETTINGS, Uri.fromParts("package", a.facts.packageName, null)))
        }
        return v
    }

    private fun startSettings(intent: Intent) {
        try {
            startActivity(intent)
        } catch (e: RuntimeException) {
            scanStatus.text = "This settings page is not available on this device."
        }
    }

    private companion object {
        const val DAY_MS = 24 * 3_600_000L

        val KNOWN_PROTECTED = listOf(
            "com.android.systemui", "com.android.settings", "com.google.android.gms", "com.android.vending",
            "com.google.android.webview", "com.google.android.permissioncontroller", "com.google.android.packageinstaller",
            "com.google.android.networkstack", "com.android.phone", "com.android.bluetooth",
        )
    }
}
