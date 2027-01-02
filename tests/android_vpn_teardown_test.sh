#!/bin/sh
# From the repo root: sh tests/android_vpn_teardown_test.sh /path/to/kotlinx-coroutines-core-jvm.jar
# Compile the service's real command handlers with a fake tunnel and deterministic IO.
set -eu
coroutines=${1:?Pass the path to kotlinx-coroutines-core-jvm.jar}
service=client/android/src/org/amnezia/vpn/AmneziaVpnService.kt
tmp=$(mktemp -d)
trap 'rm -f "$tmp/Test.kt" "$tmp/test.jar"; rmdir "$tmp"' EXIT

cat > "$tmp/Test.kt" <<'KOTLIN'
import kotlinx.coroutines.*
import kotlinx.coroutines.flow.*
import kotlin.coroutines.CoroutineContext
import org.amnezia.vpn.protocol.ProtocolState
import org.amnezia.vpn.protocol.ProtocolState.*

class Queue : CoroutineDispatcher() {
    private val tasks = ArrayDeque<Runnable>()
    override fun dispatch(context: CoroutineContext, block: Runnable) { tasks.addLast(block) }
    fun drain() { while (tasks.isNotEmpty()) tasks.removeFirst().run() }
}

val events = mutableListOf<String>()
class Protocol(val name: String) {
    lateinit var state: MutableStateFlow<ProtocolState>
    fun initialize(c: Unit, s: MutableStateFlow<ProtocolState>, e: (String) -> Unit) { state = s }
    fun startVpn(c: Config, b: Unit, p: () -> Unit) { events += "+$name"; state.value = CONNECTED }
    fun stopVpn() { events += "-$name"; state.value = DISCONNECTED }
    fun reconnectVpn(b: Unit, p: () -> Unit) { events += "~$name"; state.value = CONNECTED }
}
class VpnProto(val protocol: Protocol) {
    companion object { fun get(name: String) = VpnProto(Protocol(name)) }
}
class Config(val name: String) { fun getString(key: String) = name }
object Log { fun d(t: String, s: String) {}; fun w(t: String, s: String) {} }
annotation class MainThread
class Service {
    val io = Queue()
    val main = Queue()
    val mainScope = CoroutineScope(main)
    val connectionScope = CoroutineScope(io)
    val applicationContext = Unit
    val isServiceBound = true
    val TAG = ""
    val DISCONNECT_TIMEOUT = 5000L
    fun Builder() {}
    fun protect() {}
    fun saveServerData(c: Config?) {}
    fun parseConfigToJson(s: String): Config? = Config(s)
    fun checkPermission() = true
    fun onError(s: String): Unit = error(s)
    fun stopService(): Unit = error("Unexpected service shutdown")
KOTLIN

sed -n '/private var vpnProto:/,/private var disconnectionJob:/p
        /private var pendingVpnConfig:/p
        /private fun connectToVpn(/,/private fun reconnect()/p
        /private fun reconnect()/,/^    }/ { /private fun reconnect()/!p; }' "$service" >> "$tmp/Test.kt"

cat >> "$tmp/Test.kt" <<'KOTLIN'
    fun test(commands: String, expected: String) {
        events.clear()
        for (cmd in commands) when (cmd) {
            '.' -> { io.drain(); main.drain(); io.drain() }
            ':' -> io.drain() // stop finished, Main has not yet consumed the queued config
            '-' -> disconnect() // same path as onRevoke
            '~' -> reconnect()
            else -> connectToVpn(cmd.toString())
        }
        io.drain()
        main.drain()
        io.drain()
        check(events.joinToString(" ") == expected) { "$commands produced $events" }
        check(protocolState.value == if (commands.last() == '-') DISCONNECTED else CONNECTED)
        check(disconnectionJob == null && pendingVpnConfig == null)
    }
}
fun main() {
    Service().test("A.-B", "+A -A +B")
    Service().test("A.BC", "+A -A +C")
    Service().test("A.B-", "+A -A")
    Service().test("A.~B", "+A -A +B")
    Service().test("A-", "")
    Service().test("AB", "+B")
    Service().test("A.B-C", "+A -A +C")
    Service().test("A.--", "+A -A")
    Service().test("A.B:-", "+A -A")
    Service().test("A.B:C", "+A -A +C")
}
KOTLIN

kotlinc -nowarn -cp "$coroutines" "$tmp/Test.kt" client/android/protocolApi/src/main/kotlin/ProtocolState.kt -d "$tmp/test.jar"
kotlin -cp "$tmp/test.jar:$coroutines" TestKt
