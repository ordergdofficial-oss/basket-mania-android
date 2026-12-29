package ru.basketmania

import android.annotation.SuppressLint
import android.app.Activity
import android.content.Intent
import android.graphics.Color
import android.net.Uri
import android.os.Build
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.util.Base64
import android.util.Log
import android.view.View
import android.view.WindowInsets
import android.view.WindowInsetsController
import android.view.WindowManager
import android.webkit.ConsoleMessage
import android.webkit.JavascriptInterface
import android.webkit.ValueCallback
import android.webkit.WebChromeClient
import android.webkit.WebResourceRequest
import android.webkit.WebResourceResponse
import android.webkit.WebSettings
import android.webkit.WebView
import android.webkit.WebViewClient
import android.widget.FrameLayout
import android.widget.Toast
import org.json.JSONArray
import org.json.JSONObject
import java.io.ByteArrayInputStream
import java.io.File
import java.io.FileOutputStream
import java.net.Inet4Address
import java.net.NetworkInterface

private const val HOST = "app.basket"
private const val PICK = 1
private const val SAVE = 2

/** Оболочка: страница HTML-игры, поверх неё на время матча нативное окно. */
class MainActivity : Activity() {
    private lateinit var root: FrameLayout
    private lateinit var web: WebView
    private lateinit var network: Network
    private var game: GameView? = null
    private val main = Handler(Looper.getMainLooper())
    private var picker: ValueCallback<Array<Uri>>? = null
    private var duel = false
    private var multi = true
    private var resumed = false

    private fun js(code: String) = web.evaluateJavascript(code, null)

    private val poll: Runnable = object : Runnable {
        override fun run() {
            if (game == null) return
            if (Native.phase() == 2 || Native.phase() == 3) {
                val result = Native.result().text()
                removeGame()
                Native.stopGame()
                js("__bm.done($result)")
                return
            }
            if (duel) js("__bm.tick(${Native.score()})")
            main.postDelayed(this, 100)
        }
    }

    private fun addGame() {
        if (game != null) return
        val view = GameView(this, multi) { js("__bm.back()") }
        game = view
        root.addView(view)
        main.post(poll)
    }

    private fun removeGame() {
        main.removeCallbacks(poll)
        game?.let { root.removeView(it) }  // останавливает нативные потоки
        game = null
    }

    @SuppressLint("SetJavaScriptEnabled")
    override fun onCreate(state: Bundle?) {
        super.onCreate(state)
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        requestMaxRefreshRate()
        Media.font()
        network = Network(this) { code -> main.post { js(code) } }
        web = WebView(this)
        web.setBackgroundColor(Color.BLACK)
        web.settings.apply {
            javaScriptEnabled = true
            domStorageEnabled = true
            mediaPlaybackRequiresUserGesture = false
            textZoom = 100
            allowFileAccess = false
            mixedContentMode = WebSettings.MIXED_CONTENT_ALWAYS_ALLOW  // игра по IP: ws:// из https
        }
        web.addJavascriptInterface(Bridge(), "AndroidApp")
        web.webViewClient = object : WebViewClient() {
            override fun shouldInterceptRequest(view: WebView, request: WebResourceRequest): WebResourceResponse? {
                if (request.url.host != HOST) return null
                return when (request.url.path) {
                    "/index.html" -> {
                        // Исходный HTML без изменений, в конце подключается мост.
                        val html = assets.open("basket-mania.html").use { it.readBytes() }.text()
                        val page = html.replace("</body>", "<script src=\"android.js\"></script>\n</body>")
                        WebResourceResponse("text/html", "utf-8", ByteArrayInputStream(page.utf8()))
                    }
                    "/android.js" -> WebResourceResponse("text/javascript", "utf-8", assets.open("android.js"))
                    else -> WebResourceResponse("text/plain", "utf-8", ByteArrayInputStream(ByteArray(0)))
                }
            }

            override fun shouldOverrideUrlLoading(view: WebView, request: WebResourceRequest): Boolean {
                if (request.url.host == HOST) return false
                runCatching { startActivity(Intent(Intent.ACTION_VIEW, request.url)) }
                return true
            }
        }
        web.webChromeClient = object : WebChromeClient() {
            override fun onShowFileChooser(view: WebView, callback: ValueCallback<Array<Uri>>, params: WebChromeClient.FileChooserParams): Boolean {
                picker?.onReceiveValue(null)
                picker = callback
                val intent = Intent(Intent.ACTION_OPEN_DOCUMENT).apply {
                    addCategory(Intent.CATEGORY_OPENABLE)
                    type = "*/*"
                    putExtra(Intent.EXTRA_ALLOW_MULTIPLE, params.mode == WebChromeClient.FileChooserParams.MODE_OPEN_MULTIPLE)
                }
                startActivityForResult(intent, PICK)
                return true
            }

            override fun onConsoleMessage(message: ConsoleMessage): Boolean {
                Log.d("basket", "${message.message()} @${message.lineNumber()}")
                return true
            }
        }
        root = FrameLayout(this)
        root.setBackgroundColor(Color.BLACK)
        root.addView(web)
        // Вырез камеры и клавиатура не должны перекрывать меню.
        root.setOnApplyWindowInsetsListener { v, insets ->
            if (Build.VERSION.SDK_INT >= 30) {
                val i = insets.getInsets(WindowInsets.Type.displayCutout() or WindowInsets.Type.ime())
                v.setPadding(i.left, i.top, i.right, i.bottom)
            }
            insets
        }
        setContentView(root)
        web.loadUrl("https://$HOST/index.html")
    }

    @Suppress("DEPRECATION")
    private fun requestMaxRefreshRate() {
        val d = windowManager.defaultDisplay
        val now = d.mode
        val best = d.supportedModes
            .filter { it.physicalWidth == now.physicalWidth && it.physicalHeight == now.physicalHeight }
            .maxByOrNull { it.refreshRate } ?: return
        window.attributes = window.attributes.apply { preferredDisplayModeId = best.modeId }
    }

    @Suppress("DEPRECATION")
    override fun onWindowFocusChanged(hasFocus: Boolean) {
        super.onWindowFocusChanged(hasFocus)
        if (!hasFocus) return
        if (Build.VERSION.SDK_INT >= 30) {
            val c = window.insetsController ?: return
            c.systemBarsBehavior = WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
            c.hide(WindowInsets.Type.systemBars())
        } else {
            window.decorView.systemUiVisibility =
                View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY or View.SYSTEM_UI_FLAG_FULLSCREEN or View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
        }
    }

    override fun onResume() {
        super.onResume()
        resumed = true
        Native.audioOpen()
    }

    override fun onPause() {
        resumed = false
        // Соло встаёт на паузу; из дуэли выходим.
        if (game != null) {
            if (duel) js("__bm.leftByApp()") else js("__bm.pause()")
        }
        Native.pauseGame()
        Native.audioClose()
        super.onPause()
    }

    override fun onDestroy() {
        network.close()
        removeGame()
        web.destroy()
        super.onDestroy()
    }

    @Deprecated("Deprecated in Java")
    override fun onBackPressed() {
        web.evaluateJavascript("window.__bm ? __bm.back() : false") { handled -> if (handled != "true") finish() }
    }

    @Deprecated("Deprecated in Java")
    override fun onActivityResult(request: Int, result: Int, data: Intent?) {
        if (request == PICK) {
            val clip = data?.clipData
            val single = data?.data
            val uris: Array<Uri>? = when {
                result != RESULT_OK -> null
                clip != null -> Array(clip.itemCount) { clip.getItemAt(it).uri }
                single != null -> arrayOf(single)
                else -> null
            }
            picker?.onReceiveValue(uris)
            picker = null
        }
        if (request == SAVE) {
            // Данные лежат в файле, а не в памяти: переживают пересоздание окна, пока открыт выбор папки.
            val source = File(cacheDir, "save.tmp")
            val uri = data?.data
            if (result == RESULT_OK && uri != null && source.length() > 0) {
                val ok = runCatching {
                    contentResolver.openOutputStream(uri, "wt")!!.use { out -> source.inputStream().use { it.copyTo(out) } }
                }.isSuccess
                Toast.makeText(this, if (ok) "Файл сохранён" else "Не удалось сохранить файл", Toast.LENGTH_SHORT).show()
            }
        }
    }

    private fun JSONArray.doubles() = DoubleArray(length()) { getDouble(it) }

    /** Методы, которые зовёт android.js. Выполняются в потоке моста WebView. */
    inner class Bridge {
        private val audioFile = File(cacheDir, "audio.tmp")
        private var audio: FileOutputStream? = null

        @JavascriptInterface fun matchBegin() {
            audio?.close()
            audio = null
            audioFile.delete()
            Native.matchBegin()
        }

        @JavascriptInterface fun imageClear() = Native.imageClear()
        @JavascriptInterface fun image(slot: Int, png: String) = Media.image(slot, Base64.decode(png, Base64.DEFAULT))
        @JavascriptInterface fun sampleAdd(pcm: String, rate: Int): Int = Native.sampleAdd(Base64.decode(pcm, Base64.DEFAULT), rate)
        @JavascriptInterface fun sampleGain(hv: Double) = Native.sampleGain(hv)
        @JavascriptInterface fun builtinMusic(index: Int) = Native.musicBuiltin(index)

        @JavascriptInterface fun audioChunk(data: String) {
            val out = audio ?: FileOutputStream(audioFile).also { audio = it }
            out.write(Base64.decode(data, Base64.DEFAULT))
        }

        @JavascriptInterface fun audioDecode(): Boolean {
            audio?.close()
            audio = null
            return Media.decode(audioFile)
        }

        @JavascriptInterface fun chart(json: String): Boolean {
            val o = JSONObject(json)
            Native.chart(o.getJSONArray("notes").doubles(), o.getJSONArray("sv").doubles(), o.getDouble("od"), o.getDouble("end"))
            return Native.matchCommit(o.getDouble("rate"), o.getDouble("hv"))
        }

        @JavascriptInterface fun launch(json: String) {
            main.post {
                val o = JSONObject(json)
                fun f(key: String) = o.getDouble(key).toFloat()
                duel = o.getBoolean("duel")
                multi = o.getBoolean("mt")
                val view = floatArrayOf(
                    f("lw"), f("fx"), f("hp"), f("nh"), f("cy"), f("jy"), f("speed"),
                    if (o.getBoolean("full")) 1f else 0f, if (o.getBoolean("particles")) 1f else 0f,
                    if (o.getBoolean("cover")) 1f else 0f, if (o.getBoolean("fps")) 1f else 0f, f("vol"), f("mv")
                )
                removeGame()
                Native.start(
                    o.getString("start").toLongOrNull() ?: 0L, o.getDouble("off"), o.getBoolean("nofail"),
                    o.getBoolean("classic"), duel, view, o.getString("keys").utf8()
                )
                addGame()
                // Приложение свернули, пока грузился трек.
                if (!resumed) { Native.pauseGame(); js(if (duel) "__bm.leftByApp()" else "__bm.pause()") }
            }
        }

        @JavascriptInterface fun pauseGame() { main.post { Native.pauseGame(); removeGame() } }
        @JavascriptInterface fun resumeGame() { main.post { Native.resumeGame(); addGame() } }
        @JavascriptInterface fun stopGame() {
            Native.stopGame()
            main.post { removeGame() }
        }
        @JavascriptInterface fun armExit() = Native.armExit()
        @JavascriptInterface fun songTime(): Double = Native.songTime()
        @JavascriptInterface fun nowNs(): String = System.nanoTime().toString()
        @JavascriptInterface fun setOpponent(score: Int) = Native.setOpponent(score)

        @JavascriptInterface fun deviceName(): String = network.name
        @JavascriptInterface fun addresses(): String = runCatching {
            NetworkInterface.getNetworkInterfaces().toList().filter { it.isUp && !it.isLoopback }
                .flatMap { it.inetAddresses.toList() }.filterIsInstance<Inet4Address>().joinToString { it.hostAddress ?: "" }
        }.getOrDefault("")
        @JavascriptInterface fun lanHost(code: String): Boolean = network.host(code)
        @JavascriptInterface fun lanFind() = network.find()
        @JavascriptInterface fun lanJoin(ip: String, port: Int) = network.join(ip, port)
        @JavascriptInterface fun lanSend(line: String) { Native.lanSend(line.utf8()) }
        @JavascriptInterface fun lanPing() = Native.lanPing()
        @JavascriptInterface fun lanOffset(): String = Native.lanOffset().toString()
        @JavascriptInterface fun lanClose() = network.close()

        @JavascriptInterface fun saveBegin() = File(cacheDir, "save.tmp").writeBytes(ByteArray(0))
        @JavascriptInterface fun saveChunk(data: String) = File(cacheDir, "save.tmp").appendBytes(Base64.decode(data, Base64.DEFAULT))
        @JavascriptInterface fun saveFile(name: String) {
            main.post {
                val intent = Intent(Intent.ACTION_CREATE_DOCUMENT).apply {
                    addCategory(Intent.CATEGORY_OPENABLE)
                    type = "application/octet-stream"
                    putExtra(Intent.EXTRA_TITLE, name)
                }
                startActivityForResult(intent, SAVE)
            }
        }
    }
}
