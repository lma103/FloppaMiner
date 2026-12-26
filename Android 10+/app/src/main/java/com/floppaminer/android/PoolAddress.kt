package com.floppaminer.android

data class PoolAddress(val host: String, val port: Int, val tls: Boolean) {
    override fun toString(): String = (if (tls) "stratum+ssl://" else "stratum+tcp://") + "$host:$port"

    companion object {
        private val HOST_CHARS = Regex("^[A-Za-z0-9.-]{1,253}$")

        fun isValidHost(host: String): Boolean {
            if (isIpLiteral(host)) return true
            if (!HOST_CHARS.matches(host)) return false
            if (host.startsWith(".") || host.endsWith(".") || host.startsWith("-")) return false
            return host.split('.').all { it.isNotEmpty() && it.length <= 63 && !it.startsWith("-") && !it.endsWith("-") }
        }

        fun isIpLiteral(host: String): Boolean {
            val v4 = host.split('.')
            if (v4.size == 4 && v4.all { p -> p.isNotEmpty() && p.length <= 3 && p.all { it in '0'..'9' } && p.toInt() <= 255 })
                return true
            return isIpv6Literal(host)
        }

        private fun isIpv6Literal(host: String): Boolean {
            if (host.length !in 2..39) return false
            val halves = host.split("::")
            if (halves.size > 2) return false
            val groups = halves.map { half -> if (half.isEmpty()) emptyList() else half.split(':') }
            if (groups.flatten().any { g -> g.length !in 1..4 || !g.all { it in '0'..'9' || it in 'a'..'f' || it in 'A'..'F' } })
                return false
            val count = groups.sumOf { it.size }
            return if (halves.size == 2) count <= 7 else count == 8
        }

        fun parse(text: String): PoolAddress? {
            val trimmed = text.trim()
            if (trimmed.isEmpty() || trimmed.length > 300 || trimmed.any { it.isWhitespace() }) return null
            val tls: Boolean
            val rest: String
            when {
                trimmed.startsWith("stratum+tcp://", ignoreCase = true) -> { tls = false; rest = trimmed.substring(14) }
                trimmed.startsWith("stratum+ssl://", ignoreCase = true) -> { tls = true; rest = trimmed.substring(14) }
                trimmed.startsWith("stratum+tls://", ignoreCase = true) -> { tls = true; rest = trimmed.substring(14) }
                trimmed.contains("://") -> return null
                else -> { tls = false; rest = trimmed }
            }
            val colon = rest.lastIndexOf(':')
            if (colon <= 0 || colon == rest.length - 1) return null
            val host = rest.substring(0, colon).removePrefix("[").removeSuffix("]")
            val port = rest.substring(colon + 1).toIntOrNull() ?: return null
            if (port !in 1..65535 || !isValidHost(host)) return null
            return PoolAddress(host, port, tls)
        }
    }
}
