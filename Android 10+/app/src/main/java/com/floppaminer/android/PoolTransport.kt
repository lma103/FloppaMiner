package com.floppaminer.android

import java.io.IOException
import java.io.InputStream
import java.io.OutputStream
import java.net.InetAddress
import java.net.InetSocketAddress
import java.net.Socket
import java.net.SocketTimeoutException
import java.net.UnknownHostException
import java.util.concurrent.ConcurrentHashMap
import java.util.concurrent.Executors
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicLong
import javax.net.ssl.HttpsURLConnection
import javax.net.ssl.SNIHostName
import javax.net.ssl.SSLException
import javax.net.ssl.SSLSocket
import javax.net.ssl.SSLSocketFactory

object PoolTransport {
    private class Connection {
        @Volatile var socket: Socket? = null
        @Volatile var aborted = false
        @Volatile var input: InputStream? = null
        @Volatile var output: OutputStream? = null
    }

    private const val WRITE_TIMEOUT_MS = 20_000L
    private val nextId = AtomicLong(1)
    private val connections = ConcurrentHashMap<Long, Connection>()
    private val writeDeadlines = Executors.newSingleThreadScheduledExecutor { task ->
        Thread(task, "pool-write-deadline").apply { isDaemon = true }
    }

    @JvmStatic
    fun reserve(): Long {
        val id = nextId.getAndIncrement()
        connections[id] = Connection()
        return id
    }

    @JvmStatic
    fun open(id: Long, host: String, port: Int, tls: Boolean, timeoutMs: Int): String? {
        val conn = connections[id] ?: return "connection released before it opened"
        if (!PoolAddress.isValidHost(host) || port !in 1..65535) return "invalid pool address"
        val addresses = try {
            InetAddress.getAllByName(host)
        } catch (e: UnknownHostException) {
            return "DNS resolution failed for $host (network unavailable or unknown host)"
        } catch (e: SecurityException) {
            return "network access denied"
        }
        var lastError = "no address found for $host"
        for (address in addresses) {
            if (conn.aborted) return "aborted"
            val plain = Socket()
            conn.socket = plain
            if (conn.aborted) {
                closeQuietly(plain)
                return "aborted"
            }
            try {
                plain.tcpNoDelay = true
                plain.keepAlive = true
                plain.connect(InetSocketAddress(address, port), timeoutMs)
                var stream: Socket = plain
                if (tls) {
                    val factory = SSLSocketFactory.getDefault() as SSLSocketFactory
                    val ssl = factory.createSocket(plain, host, port, true) as SSLSocket
                    conn.socket = ssl
                    val params = ssl.sslParameters
                    params.endpointIdentificationAlgorithm = "HTTPS"
                    if (!PoolAddress.isIpLiteral(host)) params.serverNames = listOf(SNIHostName(host))
                    ssl.sslParameters = params
                    ssl.soTimeout = timeoutMs
                    ssl.startHandshake()
                    if (!HttpsURLConnection.getDefaultHostnameVerifier().verify(host, ssl.session)) {
                        closeQuietly(ssl)
                        return "TLS certificate is not valid for $host"
                    }
                    stream = ssl
                }
                if (conn.aborted) {
                    closeQuietly(stream)
                    return "aborted"
                }
                conn.input = stream.getInputStream()
                conn.output = stream.getOutputStream()
                return null
            } catch (e: SSLException) {
                closeQuietly(conn.socket)
                return "TLS handshake with $host failed: ${e.message ?: e.javaClass.simpleName}"
            } catch (e: SocketTimeoutException) {
                closeQuietly(conn.socket)
                lastError = "connection to $host:$port timed out"
            } catch (e: IOException) {
                closeQuietly(conn.socket)
                lastError = "connection to $host:$port failed (${e.javaClass.simpleName})"
            } catch (e: IllegalArgumentException) {
                closeQuietly(conn.socket)
                return "invalid pool address"
            }
        }
        return lastError
    }

    @JvmStatic
    fun read(id: Long, buffer: ByteArray, timeoutMs: Int): Int {
        val conn = connections[id] ?: return -1
        val socket = conn.socket ?: return -1
        val input = conn.input ?: return -1
        if (conn.aborted) return -1
        return try {
            socket.soTimeout = timeoutMs.coerceIn(1, 60_000)
            val n = input.read(buffer)
            if (n < 0) -1 else n
        } catch (e: SocketTimeoutException) {
            0
        } catch (e: IOException) {
            -1
        }
    }

    @JvmStatic
    fun write(id: Long, data: ByteArray): String? {
        val conn = connections[id] ?: return "not connected"
        val output = conn.output ?: return "not connected"
        if (conn.aborted) return "connection aborted"
        val deadline = writeDeadlines.schedule(Runnable { abort(id) }, WRITE_TIMEOUT_MS, TimeUnit.MILLISECONDS)
        return try {
            output.write(data)
            output.flush()
            null
        } catch (e: IOException) {
            e.javaClass.simpleName
        } finally {
            deadline.cancel(false)
        }
    }

    @JvmStatic
    fun abort(id: Long) {
        val conn = connections[id] ?: return
        conn.aborted = true
        closeQuietly(conn.socket)
    }

    @JvmStatic
    fun release(id: Long) {
        val conn = connections.remove(id) ?: return
        conn.aborted = true
        closeQuietly(conn.socket)
    }

    fun dropAll() {
        for (conn in connections.values) closeQuietly(conn.socket)
    }

    fun abortAll() {
        for (conn in connections.values) {
            conn.aborted = true
            closeQuietly(conn.socket)
        }
    }

    private fun closeQuietly(socket: Socket?) {
        try {
            socket?.close()
        } catch (_: Exception) {
        }
    }
}
