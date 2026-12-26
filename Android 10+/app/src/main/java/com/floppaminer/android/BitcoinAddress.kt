package com.floppaminer.android

import java.math.BigInteger
import java.security.MessageDigest

object BitcoinAddress {
    private const val BASE58 = "123456789ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz"
    private const val BECH32 = "qpzry9x8gf2tvdw0s3jn54khce6mua7l"
    private const val BECH32_CONST = 1
    private const val BECH32M_CONST = 0x2bc830a3
    private val GENERATORS = intArrayOf(0x3b6a57b2, 0x26508e6d, 0x1ea119fa, 0x3d4233dd, 0x2a1462b3)

    fun normalize(address: String): String =
        if (address.length > 3 && address.startsWith("BC1") && address == address.uppercase()) address.lowercase() else address

    fun isValid(address: String): Boolean =
        if (address.startsWith("bc1")) isValidSegwit(address) else isValidBase58(address)

    private fun isValidBase58(address: String): Boolean {
        if (address.length !in 26..35 || (address[0] != '1' && address[0] != '3')) return false
        var value = BigInteger.ZERO
        val base = BigInteger.valueOf(58)
        for (c in address) {
            val digit = BASE58.indexOf(c)
            if (digit < 0) return false
            value = value.multiply(base).add(BigInteger.valueOf(digit.toLong()))
        }
        val decoded = value.toByteArray().let { bytes -> if (bytes.size > 1 && bytes[0] == 0.toByte()) bytes.copyOfRange(1, bytes.size) else bytes }
        val leadingOnes = address.takeWhile { it == '1' }.length
        val raw = ByteArray(leadingOnes) + decoded
        if (raw.size != 25) return false
        val version = raw[0].toInt() and 0xff
        if (version != 0x00 && version != 0x05) return false
        if ((version == 0x00) != (address[0] == '1')) return false
        val digest = MessageDigest.getInstance("SHA-256")
        val checksum = digest.digest(digest.digest(raw.copyOfRange(0, 21))).copyOfRange(0, 4)
        return checksum.contentEquals(raw.copyOfRange(21, 25))
    }

    private fun isValidSegwit(address: String): Boolean {
        if (address.length !in 14..90 || address != address.lowercase()) return false
        val separator = address.lastIndexOf('1')
        if (separator != 2) return false
        val data = ArrayList<Int>()
        for (c in address.substring(separator + 1)) {
            val digit = BECH32.indexOf(c)
            if (digit < 0) return false
            data.add(digit)
        }
        if (data.size < 7) return false
        val expanded = ArrayList<Int>()
        for (c in "bc") expanded.add(c.code shr 5)
        expanded.add(0)
        for (c in "bc") expanded.add(c.code and 31)
        expanded.addAll(data)
        val version = data[0]
        val constant = polymod(expanded)
        if (version == 0 && constant != BECH32_CONST) return false
        if (version == 1 && constant != BECH32M_CONST) return false
        if (version > 1) return false
        val program = convertBits(data.subList(1, data.size - 6)) ?: return false
        return if (version == 0) program.size == 20 || program.size == 32 else program.size == 32
    }

    private fun polymod(values: List<Int>): Int {
        var checksum = 1
        for (value in values) {
            val top = checksum ushr 25
            checksum = ((checksum and 0x1ffffff) shl 5) xor value
            for (i in 0 until 5) if ((top shr i) and 1 == 1) checksum = checksum xor GENERATORS[i]
        }
        return checksum
    }

    private fun convertBits(data: List<Int>): List<Int>? {
        var accumulator = 0
        var bits = 0
        val out = ArrayList<Int>()
        for (value in data) {
            accumulator = (accumulator shl 5) or value
            bits += 5
            while (bits >= 8) {
                bits -= 8
                out.add((accumulator shr bits) and 0xff)
            }
            accumulator = accumulator and ((1 shl bits) - 1)
        }
        return if (bits < 5 && accumulator == 0) out else null
    }
}
