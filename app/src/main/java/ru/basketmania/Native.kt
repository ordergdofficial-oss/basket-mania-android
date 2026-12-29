package ru.basketmania

import android.view.Surface
import java.nio.ByteBuffer

object Native {
    init { System.loadLibrary("basket") }

    external fun audioOpen(): Boolean
    external fun audioClose()

    external fun matchBegin()
    external fun sampleAdd(pcm: ByteArray, rate: Int): Int
    external fun sampleGain(hv: Double)
    external fun chart(notes: DoubleArray, sv: DoubleArray, od: Double, end: Double)
    external fun musicBuiltin(index: Int)
    external fun musicAppend(buf: ByteBuffer, offset: Int, size: Int, rate: Int, channels: Int, isFloat: Boolean): Boolean
    external fun matchCommit(rate: Double, hv: Double): Boolean

    external fun start(startNs: Long, offsetMs: Double, nofail: Boolean, classic: Boolean, duel: Boolean, view: FloatArray, keys: ByteArray)
    external fun pauseGame()
    external fun resumeGame()
    external fun stopGame()
    external fun armExit()
    external fun songTime(): Double

    external fun surfaceStart(surface: Surface, multi: Boolean, density: Float)
    external fun surfaceStop()
    external fun pointerDown(id: Int, x: Float, width: Float, height: Float, ns: Long)
    external fun pointerUp(id: Int, ns: Long)
    external fun pointerCancel(id: Int)
    external fun cancelAll()

    external fun phase(): Int
    external fun score(): Int
    external fun setOpponent(score: Int)
    external fun result(): ByteArray

    external fun imageClear()
    external fun image(slot: Int, buf: ByteBuffer, width: Int, height: Int)
    external fun glyphs(codes: IntArray, advances: FloatArray)

    external fun lanHost(name: ByteArray, code: ByteArray): Boolean
    external fun lanAccept(): Boolean
    external fun lanDiscover(ms: Int): ByteArray
    external fun lanConnect(ip: ByteArray, port: Int): Boolean
    external fun lanRecv(): ByteArray?
    external fun lanSend(line: ByteArray): Boolean
    external fun lanPing()
    external fun lanOffset(): Long
    external fun lanClose()
}

fun String.utf8(): ByteArray = toByteArray(Charsets.UTF_8)
fun ByteArray.text(): String = String(this, Charsets.UTF_8)
