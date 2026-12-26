package com.floppaminer.android

object AppAdvisor {
    enum class Category(val label: String) {
        ESSENTIAL("ESSENTIAL SYSTEM"),
        MINING("USEFUL FOR MINING"),
        OPTIONAL("OPTIONAL"),
        BLOAT("BLOAT / NON-ESSENTIAL"),
        UNKNOWN("UNKNOWN"),
    }

    enum class Suggestion(val label: String) {
        NONE(""),
        RESTRICT("Close it or restrict its background activity (Settings › Battery › Restricted)"),
        UNINSTALL("Uninstall it if you no longer use it"),
        DISABLE("Disable it in its Android settings (reversible: \"Enable\" brings it back)"),
    }

    data class AppFacts(
        val packageName: String,
        val label: String,
        val system: Boolean,
        val enabled: Boolean,
        val stopped: Boolean,
        val batteryUnrestricted: Boolean,
        val foregroundMs24h: Long? = null,
        val serviceMs24h: Long? = null,
        val lastUsedMs: Long? = null,
    )

    data class Advice(
        val facts: AppFacts,
        val category: Category,
        val reason: String,
        val impact: String,
        val suggestion: Suggestion,
        val heavyScore: Long,
    ) {
        val status: String get() = listOfNotNull(
            when {
                !facts.enabled -> "disabled"
                facts.stopped -> "stopped"
                else -> "active"
            },
            if (facts.batteryUnrestricted) "unrestricted battery" else null,
        ).joinToString(" · ")
    }

    private data class Optional(val reason: String, val impact: String, val bloat: Boolean = false)

    val PROTECTED_EXACT: Set<String> = setOf(
        "android",
        "com.android.systemui", "com.android.settings", "com.android.shell",
        "com.android.permissioncontroller", "com.google.android.permissioncontroller",
        "com.android.packageinstaller", "com.google.android.packageinstaller",
        "com.android.phone", "com.android.server.telecom", "com.android.stk", "com.android.simappdialog",
        "com.android.carrierconfig", "com.android.emergency", "com.android.se", "com.android.nfc",
        "com.android.keychain", "com.android.certinstaller", "com.android.vpndialogs",
        "com.android.externalstorage", "com.android.mtp", "com.android.storagemanager",
        "com.android.documentsui", "com.google.android.documentsui", "com.android.intentresolver",
        "com.android.location.fused", "com.android.companiondevicemanager", "com.android.localtransport",
        "com.android.backupconfirm", "com.android.sharedstoragebackup", "com.android.statementservice",
        "com.android.dynsystem", "com.android.proxyhandler", "com.android.pacprocessor",
        "com.android.inputdevices", "com.android.wallpaperbackup", "com.android.managedprovisioning",
        "com.android.provision", "com.google.android.setupwizard", "com.android.devicelockcontroller",
        "com.android.webview", "com.google.android.webview", "com.google.android.trichromelibrary",
        "com.google.android.gms", "com.google.android.gsf", "com.android.vending",
        "com.android.ext.services", "com.google.android.ext.services", "com.google.android.modulemetadata",
        "com.android.htmlviewer", "com.google.android.deskclock", "com.android.deskclock",
    )

    val PROTECTED_PREFIXES: List<String> = listOf(
        "com.android.providers.", "com.google.android.providers.",
        "com.android.networkstack", "com.google.android.networkstack",
        "com.android.connectivity", "com.google.android.connectivity",
        "com.android.tethering", "com.google.android.tethering",
        "com.android.wifi", "com.google.android.wifi",
        "com.android.bluetooth", "com.google.android.bluetooth",
        "com.android.cellbroadcast", "com.google.android.cellbroadcast",
        "com.android.inputmethod", "com.google.android.inputmethod",
        "com.android.permission", "com.google.android.permission",
        "com.android.adservices", "com.google.android.adservices",
        "com.android.ondevicepersonalization", "com.google.android.ondevicepersonalization",
        "com.android.healthconnect", "com.google.android.healthconnect",
        "com.android.rkpdapp", "com.google.android.rkpdapp",
        "com.android.sdksandbox", "com.google.android.sdksandbox",
        "com.android.uwb", "com.google.android.uwb",
        "com.android.systemui.", "com.android.server.",
    )

    private val OPTIONAL: Map<String, Optional> = mapOf(
        "com.google.android.youtube" to Optional("Video streaming", "YouTube unavailable"),
        "com.google.android.apps.youtube.music" to Optional("Music streaming", "YouTube Music unavailable"),
        "com.google.android.apps.youtube.kids" to Optional("Video for kids", "YouTube Kids unavailable"),
        "com.google.android.videos" to Optional("Movies and shows", "Google TV / Play Movies unavailable"),
        "com.google.android.apps.photos" to Optional("Gallery and photo backup", "No more automatic photo backup"),
        "com.google.android.apps.docs" to Optional("Cloud storage", "Google Drive sync stopped"),
        "com.google.android.apps.maps" to Optional("Maps and navigation", "Google Maps unavailable"),
        "com.google.android.gm" to Optional("E-mail", "No more Gmail notifications"),
        "com.google.android.apps.tachyon" to Optional("Video calls", "Google Meet unavailable"),
        "com.google.android.apps.magazines" to Optional("News", "Google News unavailable"),
        "com.google.android.apps.podcasts" to Optional("Podcasts", "Google Podcasts unavailable"),
        "com.google.android.apps.books" to Optional("Books", "Play Books unavailable"),
        "com.google.android.keep" to Optional("Notes", "Google Keep unavailable"),
        "com.google.android.calendar" to Optional("Calendar", "No more Google Calendar reminders"),
        "com.google.android.apps.subscriptions.red" to Optional("Google One subscription", "Google One backup stopped"),
        "com.google.android.apps.chromecast.app" to Optional("Smart home", "Google Home unavailable"),
        "com.google.android.projection.gearhead" to Optional("Car", "Android Auto unavailable"),
        "com.google.ar.core" to Optional("Augmented reality", "Augmented reality apps unavailable"),
        "com.google.android.apps.kids.home" to Optional("Kids space", "Google Kids Space unavailable"),
        "com.google.android.apps.googleassistant" to Optional("Assistant", "Google Assistant unavailable"),
        "com.google.android.googlequicksearchbox" to Optional("Google Search, Assistant, Discover",
            "Google Search and Assistant unavailable, sometimes the launcher's search bar too"),
        "com.android.chrome" to Optional("Browser", "Chrome unavailable: install another browser first"),
        "com.google.android.apps.messaging" to Optional("SMS / RCS", "Messages unavailable"),
        "com.google.android.apps.wellbeing" to Optional("Digital Wellbeing", "App timers and bedtime mode unavailable"),
        "com.google.android.apps.nbu.files" to Optional("File manager", "Files by Google unavailable (Android's file picker remains)"),
        "com.google.android.apps.walletnfcrel" to Optional("Contactless payment", "Google Wallet unavailable"),
        "com.google.android.apps.fitness" to Optional("Activity tracking", "Google Fit unavailable"),
        "com.google.android.apps.translate" to Optional("Translation", "Google Translate unavailable"),
        "com.facebook.katana" to Optional("Social network", "Facebook unavailable", bloat = true),
        "com.facebook.appmanager" to Optional("Preinstalled Facebook update manager", "None for everyday use", bloat = true),
        "com.facebook.services" to Optional("Preinstalled Facebook services", "None for everyday use", bloat = true),
        "com.facebook.system" to Optional("Preinstalled Facebook installer", "None for everyday use", bloat = true),
        "com.netflix.partner.activation" to Optional("Preinstalled Netflix activation", "None for everyday use", bloat = true),
        "com.netflix.mediaclient" to Optional("Video streaming", "Netflix unavailable"),
        "com.microsoft.office.officehubrow" to Optional("Office suite", "Microsoft 365 unavailable"),
        "com.microsoft.skydrive" to Optional("Cloud storage", "OneDrive sync stopped"),
        "com.microsoft.office.outlook" to Optional("E-mail", "No more Outlook notifications"),
        "com.linkedin.android" to Optional("Professional network", "LinkedIn unavailable", bloat = true),
        "com.spotify.music" to Optional("Music streaming", "Spotify unavailable"),
        "com.amazon.mShop.android.shopping" to Optional("Shopping", "Amazon Shopping unavailable", bloat = true),
        "com.amazon.avod.thirdpartyclient" to Optional("Video streaming", "Prime Video unavailable"),
        "com.booking" to Optional("Bookings", "Booking.com unavailable", bloat = true),
        "com.king.candycrushsaga" to Optional("Preinstalled game", "The game is unavailable", bloat = true),
        "com.dropbox.android" to Optional("Cloud storage", "Dropbox sync stopped"),
    )

    val OPTIONAL_PACKAGES: Set<String> get() = OPTIONAL.keys

    private const val DAY_MS = 24 * 3_600_000L
    private const val UNUSED_MS = 30 * DAY_MS

    fun isProtected(packageName: String, dynamicProtected: Set<String> = emptySet()): Boolean =
        packageName in PROTECTED_EXACT || packageName in dynamicProtected ||
            PROTECTED_PREFIXES.any { packageName.startsWith(it) }

    fun classify(
        f: AppFacts,
        selfPackage: String,
        dynamicProtected: Set<String>,
        aggressive: Boolean,
        nowMs: Long,
    ): Advice {
        val heavy = heavyScore(f)
        if (f.packageName == selfPackage)
            return Advice(f, Category.MINING, "FloppaMiner itself", "—", Suggestion.NONE, 0)
        if (isProtected(f.packageName, dynamicProtected))
            return Advice(f, Category.ESSENTIAL, "Protected system component (UI, network, security, storage, keyboard or launcher)",
                "Turning it off would make the tablet unstable or unusable", Suggestion.NONE, 0)
        val optional = OPTIONAL[f.packageName]
        if (optional != null) {
            val suggestion = when {
                !f.system -> Suggestion.UNINSTALL
                aggressive -> Suggestion.DISABLE
                else -> Suggestion.RESTRICT
            }
            return Advice(f, if (optional.bloat) Category.BLOAT else Category.OPTIONAL, optional.reason, optional.impact, suggestion, heavy)
        }
        if (!f.system) {
            val unused = f.lastUsedMs != null && (f.lastUsedMs == 0L || nowMs - f.lastUsedMs > UNUSED_MS)
            return if (unused) Advice(f, Category.BLOAT, "Installed app, no use recorded in 30 days",
                "None if you no longer use it", Suggestion.UNINSTALL, heavy)
            else Advice(f, Category.OPTIONAL, "App installed by the user", "The app no longer runs in the background",
                if (heavy > 0) Suggestion.RESTRICT else Suggestion.NONE, heavy)
        }
        return Advice(f, Category.UNKNOWN, "Preinstalled, role not verified by FloppaMiner",
            "Unknown: never suggested for disabling", Suggestion.NONE, 0)
    }

    fun heavyScore(f: AppFacts): Long =
        (f.serviceMs24h ?: 0L) + if (f.batteryUnrestricted) 3_600_000L else 0L

    fun heavy(advice: List<Advice>, limit: Int = 8): List<Advice> =
        advice.filter { it.heavyScore > 0 && (it.category == Category.OPTIONAL || it.category == Category.BLOAT) }
            .sortedByDescending { it.heavyScore }
            .take(limit)

    fun suggestions(advice: List<Advice>): List<Advice> =
        advice.filter { it.suggestion != Suggestion.NONE }
            .sortedWith(compareBy<Advice>({ it.category != Category.BLOAT }, { -it.heavyScore }, { it.facts.label.lowercase() }))
}
