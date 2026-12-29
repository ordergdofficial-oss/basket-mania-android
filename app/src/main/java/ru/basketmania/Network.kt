package ru.basketmania

import android.content.Context
import android.net.wifi.WifiManager
import android.os.Build
import org.json.JSONArray
import org.json.JSONObject

/** Поиск и соединение двух телефонов. Протокол поверх этого канала ведёт android.js. */
class Network(context: Context, private val js: (String) -> Unit) {
    @Volatile private var generation = 0
    private val wifi = context.applicationContext.getSystemService(Context.WIFI_SERVICE) as WifiManager
    private val multicast = wifi.createMulticastLock("basket").apply { setReferenceCounted(false) }
    private val wifiLock = wifi.createWifiLock(
        if (Build.VERSION.SDK_INT >= 29) WifiManager.WIFI_MODE_FULL_LOW_LATENCY else WifiManager.WIFI_MODE_FULL_HIGH_PERF,
        "basket"
    ).apply { setReferenceCounted(false) }

    val name: String = Build.MODEL.replace('|', ' ').replace('\t', ' ')

    private fun reset(): Int {
        close()
        multicast.acquire()
        wifiLock.acquire()
        return generation
    }

    fun close() {
        generation++
        Native.lanClose()
        if (multicast.isHeld) multicast.release()
        if (wifiLock.isHeld) wifiLock.release()
    }

    private fun read(g: Int) {
        while (g == generation) {
            val line = Native.lanRecv()?.text() ?: break
            if (g == generation) js("__bm.line(${JSONObject.quote(line)})")
        }
        if (g == generation) js("__bm.closed()")
    }

    fun host(code: String): Boolean {
        val g = reset()
        if (!Native.lanHost(name.utf8(), code.utf8())) return false
        Thread { if (Native.lanAccept() && g == generation) read(g) }.start()
        return true
    }

    fun find() {
        val g = reset()
        Thread {
            val found = JSONArray()
            for (row in Native.lanDiscover(2000).text().lines()) {
                val f = row.split('|', limit = 4)
                if (f.size == 4) {
                    found.put(JSONObject().put("ip", f[0]).put("port", f[1].toIntOrNull() ?: 0).put("code", f[2]).put("name", f[3]))
                }
            }
            if (g == generation) js("__bm.found($found)")
        }.start()
    }

    fun join(ip: String, port: Int) {
        val g = reset()
        Thread {
            if (Native.lanConnect(ip.utf8(), port) && g == generation) {
                Native.lanSend("hello\t$name".utf8())
                read(g)
            } else if (g == generation) js("__bm.closed()")
        }.start()
    }
}
