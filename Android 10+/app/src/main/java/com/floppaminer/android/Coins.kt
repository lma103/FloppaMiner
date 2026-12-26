package com.floppaminer.android

enum class Algorithm(val id: String, val displayName: String) {
    RANDOMX("randomx", "RandomX (rx/0)"),
    VERUSHASH("verushash", "VerusHash 2.2"),
    SHA256D("sha256", "SHA-256d (Bitcoin)"),
}

enum class LoginStyle {
    ADDRESS_THEN_WORKER_AS_PASSWORD,
    ADDRESS_DOT_WORKER,
}

data class Coin(
    val ticker: String,
    val name: String,
    val algorithm: Algorithm,
    val badgeColor: Int,
    val pools: List<PoolAddress>,
    val loginStyle: LoginStyle,
    val addressLabel: String,
    val poolNote: String,
) {
    val displayName: String get() = "$name ($ticker)"
}

object Coins {
    val XMR = Coin(
        ticker = "XMR",
        name = "Monero",
        algorithm = Algorithm.RANDOMX,
        badgeColor = 0xFFF26822.toInt(),
        pools = listOf(
            PoolAddress("pool.supportxmr.com", 3333, false),
            PoolAddress("gulf.moneroocean.stream", 10004, false),
            PoolAddress("mine.c3pool.com", 13333, false),
        ),
        loginStyle = LoginStyle.ADDRESS_THEN_WORKER_AS_PASSWORD,
        addressLabel = "XMR address",
        poolNote = "Plain TCP: these pools' TLS ports presented self-signed certificates (checked 2026-09-14), " +
            "which a verifying TLS client refuses.",
    )

    val ZEPH = Coin(
        ticker = "ZEPH",
        name = "Zephyr",
        algorithm = Algorithm.RANDOMX,
        badgeColor = 0xFF7B61FF.toInt(),
        pools = listOf(
            PoolAddress("zeph.2miners.com", 12222, true),
            PoolAddress("us-zeph.2miners.com", 12222, true),
            PoolAddress("asia-zeph.2miners.com", 12222, true),
        ),
        loginStyle = LoginStyle.ADDRESS_DOT_WORKER,
        addressLabel = "ZEPH address",
        poolNote = "Verified TLS (2Miners, three regions of one operator). No Zephyr share has been accepted " +
            "by a pool with this miner yet: not pool-validated.",
    )

    val VRSC = Coin(
        ticker = "VRSC",
        name = "VerusCoin",
        algorithm = Algorithm.VERUSHASH,
        badgeColor = 0xFF3165D4.toInt(),
        pools = listOf(
            PoolAddress("eu.luckpool.net", 3956, false),
            PoolAddress("na.luckpool.net", 3956, false),
            PoolAddress("ap.luckpool.net", 3956, false),
        ),
        loginStyle = LoginStyle.ADDRESS_DOT_WORKER,
        addressLabel = "VRSC address (R…, i… or zs1…)",
        poolNote = "Plain TCP: LuckPool's TLS port 3958 presented an expired certificate (checked 2026-09-14).",
    )

    val BTC = Coin(
        ticker = "BTC",
        name = "Bitcoin",
        algorithm = Algorithm.SHA256D,
        badgeColor = 0xFFF7931A.toInt(),
        pools = listOf(
            PoolAddress("sha256.mine.zpool.ca", 3333, false),
        ),
        loginStyle = LoginStyle.ADDRESS_DOT_WORKER,
        addressLabel = "BTC address (1…, 3… or bc1…)",
        poolNote = "Plain TCP: no TLS port of zpool's SHA-256 stratum was tried, so the address and jobs travel in clear. " +
            "A phone earns shares next to Bitcoin ASICs, not blocks. No share has been accepted by a pool " +
            "from Android yet: not pool-validated.",
    )

    val ALL = listOf(XMR, ZEPH, VRSC, BTC)

    fun forAlgorithm(algorithm: Algorithm) = ALL.filter { it.algorithm == algorithm }
    fun byTicker(ticker: String?) = ALL.firstOrNull { it.ticker == ticker }
}

object AddressCheck {
    private const val BASE58 = "123456789ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz"
    private const val BECH32 = "qpzry9x8gf2tvdw0s3jn54khce6mua7l"
    private val HEX_64 = Regex("^[0-9a-fA-F]{64}$")

    sealed class Result {
        object Ok : Result()
        data class Invalid(val reason: String) : Result()
    }

    fun check(coin: Coin, raw: String): Result {
        val address = raw.trim()
        if (address.isEmpty()) return Result.Invalid("Invalid wallet address: the address is empty")
        if (address.any { it.isWhitespace() })
            return Result.Invalid("Invalid wallet address: an address has no spaces (a recovery phrase is never asked for)")
        if (address.startsWith("YOUR_", ignoreCase = true)) return Result.Invalid("Invalid wallet address: replace the example with your address")
        if (HEX_64.matches(address))
            return Result.Invalid("This looks like a private key. Never enter a private key: only your public receiving address.")
        val ok = when (coin.ticker) {
            "XMR" -> address.all { it in BASE58 } && (
                (address.length == 95 && (address[0] == '4' || address[0] == '8')) ||
                    (address.length == 106 && address[0] == '4'))
            "ZEPH" -> address.startsWith("ZEPH") && address.length in 90..120 && address.all { it in BASE58 }
            "BTC" -> BitcoinAddress.isValid(address)
            "VRSC" -> (address.length == 34 && (address[0] == 'R' || address[0] == 'i') && address.all { it in BASE58 }) ||
                (address.startsWith("zs1") && address.length == 78 && address.substring(3).all { it in BECH32 })
            else -> false
        }
        return if (ok) Result.Ok else Result.Invalid("Invalid wallet address: not a valid ${coin.ticker} address")
    }
}

object WorkerName {
    private val VALID = Regex("^[A-Za-z0-9_-]{1,32}$")
    fun isValid(name: String) = name.isEmpty() || VALID.matches(name)
}

fun poolCredentials(coin: Coin, address: String, worker: String): Pair<String, String> {
    val w = worker.ifEmpty { "android" }
    return when (coin.loginStyle) {
        LoginStyle.ADDRESS_THEN_WORKER_AS_PASSWORD -> address to w
        LoginStyle.ADDRESS_DOT_WORKER -> "$address.$w" to "x"
    }
}
