package com.floppaminer.android

object WalletQr {
    sealed class Result {
        data class Address(val address: String) : Result()
        data class Refused(val reason: String) : Result()
    }

    private val SCHEMES = mapOf(
        "monero" to "XMR",
        "zephyr" to "ZEPH",
        "verus" to "VRSC",
        "vrsc" to "VRSC",
        "bitcoin" to "BTC",
    )

    private val SECRET_MARKERS = listOf(
        "spend", "view_key", "viewkey", "private", "priv", "secret",
        "seed", "mnemonic", "wif", "xprv",
    )
    private val HEX_64 = Regex("^[0-9a-fA-F]{64}$")
    private val WORD = Regex("^[a-z]+$")

    private const val SECRET_REFUSED =
        "This QR code holds a private key or a recovery phrase. FloppaMiner never uses one: " +
            "scan the QR code of your receiving address."

    fun parse(coin: Coin, raw: String): Result {
        val text = raw.trim()
        if (text.isEmpty()) return Result.Refused("Empty QR code")
        val paramNames = text.substringAfter('?', "").split('&').map { it.substringBefore('=').lowercase() }
        val secretParam = paramNames.any { name -> SECRET_MARKERS.any { name.contains(it) } }
        if (secretParam || HEX_64.matches(text) || looksLikePhrase(text))
            return Result.Refused(SECRET_REFUSED)

        var body = text
        val colon = body.indexOf(':')
        if (colon > 0) {
            val scheme = body.substring(0, colon).lowercase()
            val ticker = SCHEMES[scheme]
                ?: return Result.Refused("Unrecognized QR code (\"$scheme:\"), not a ${coin.ticker} address")
            if (ticker != coin.ticker)
                return Result.Refused("This QR code is a $ticker address, the chosen coin is ${coin.ticker}")
            body = body.substring(colon + 1).removePrefix("//")
        }
        body = body.substringBefore('?').substringBefore('#').trim()
        if (coin.ticker == "BTC") body = BitcoinAddress.normalize(body)

        return when (val check = AddressCheck.check(coin, body)) {
            AddressCheck.Result.Ok -> Result.Address(body)
            is AddressCheck.Result.Invalid -> Result.Refused("QR code read, but ${check.reason.replaceFirstChar { it.lowercase() }}")
        }
    }

    private fun looksLikePhrase(text: String): Boolean {
        val words = text.split(Regex("\\s+"))
        return words.size >= 12 && words.all { WORD.matches(it) }
    }
}
