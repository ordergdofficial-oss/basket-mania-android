package ru.basketmania

import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.graphics.Typeface
import android.media.AudioFormat
import android.media.MediaCodec
import android.media.MediaExtractor
import android.media.MediaFormat
import java.io.File
import java.nio.ByteBuffer

object Media {
    private const val FONT_SLOT = 26

    private fun upload(slot: Int, bitmap: Bitmap) {
        val buf = ByteBuffer.allocateDirect(bitmap.width * bitmap.height * 4)
        bitmap.copyPixelsToBuffer(buf)  // ARGB_8888: байты RGBA, альфа предумножена
        Native.image(slot, buf, bitmap.width, bitmap.height)
    }

    fun image(slot: Int, png: ByteArray) {
        val options = BitmapFactory.Options().apply { inPreferredConfig = Bitmap.Config.ARGB_8888 }
        val bitmap = BitmapFactory.decodeByteArray(png, 0, png.size, options) ?: return
        upload(slot, bitmap)
        bitmap.recycle()
    }

    /** Атлас букв системного шрифта: латиница, кириллица, знаки. Ячейка 80x80, кегль 64. */
    fun font() {
        val codes = ((32..126) + (0x410..0x44F) + listOf(0x401, 0x451, 0x2605, 0x2026, 0x2013)).toIntArray()
        val rows = (codes.size + 15) / 16
        val bitmap = Bitmap.createBitmap(16 * 80, rows * 80, Bitmap.Config.ARGB_8888)
        val canvas = Canvas(bitmap)
        val paint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            textSize = 64f
            typeface = Typeface.create("sans-serif", Typeface.BOLD)
            color = Color.WHITE
        }
        val advances = FloatArray(codes.size)
        codes.forEachIndexed { i, code ->
            val s = String(Character.toChars(code))
            canvas.drawText(s, (i % 16) * 80f + 8, (i / 16) * 80f + 62, paint)
            advances[i] = paint.measureText(s)
        }
        upload(FONT_SLOT, bitmap)
        Native.glyphs(codes, advances)
        bitmap.recycle()
    }

    /** Декодирует музыку карты прямо в ядро. */
    fun decode(file: File): Boolean {
        val extractor = MediaExtractor()
        var codec: MediaCodec? = null
        try {
            extractor.setDataSource(file.path)
            val track = (0 until extractor.trackCount).firstOrNull {
                extractor.getTrackFormat(it).getString(MediaFormat.KEY_MIME)?.startsWith("audio/") == true
            } ?: return false
            extractor.selectTrack(track)
            val format = extractor.getTrackFormat(track)
            val decoder = MediaCodec.createDecoderByType(format.getString(MediaFormat.KEY_MIME)!!)
            codec = decoder
            decoder.configure(format, null, null, 0)
            decoder.start()
            val info = MediaCodec.BufferInfo()
            var inputDone = false
            var stall = 0
            while (true) {
                if (!inputDone) {
                    val i = decoder.dequeueInputBuffer(10_000)
                    if (i >= 0) {
                        val n = extractor.readSampleData(decoder.getInputBuffer(i)!!, 0)
                        if (n < 0) {
                            decoder.queueInputBuffer(i, 0, 0, 0, MediaCodec.BUFFER_FLAG_END_OF_STREAM)
                            inputDone = true
                        } else {
                            decoder.queueInputBuffer(i, 0, n, extractor.sampleTime, 0)
                            extractor.advance()
                        }
                    }
                }
                val o = decoder.dequeueOutputBuffer(info, 10_000)
                if (o >= 0) {
                    stall = 0
                    if (info.size > 0) {
                        val out = decoder.getOutputFormat(o)
                        val isFloat = out.containsKey(MediaFormat.KEY_PCM_ENCODING) &&
                            out.getInteger(MediaFormat.KEY_PCM_ENCODING) == AudioFormat.ENCODING_PCM_FLOAT
                        val ok = Native.musicAppend(
                            decoder.getOutputBuffer(o)!!, info.offset, info.size,
                            out.getInteger(MediaFormat.KEY_SAMPLE_RATE), out.getInteger(MediaFormat.KEY_CHANNEL_COUNT), isFloat
                        )
                        if (!ok) return false
                    }
                    decoder.releaseOutputBuffer(o, false)
                    if (info.flags and MediaCodec.BUFFER_FLAG_END_OF_STREAM != 0) return true
                } else if (inputDone && ++stall > 300) return false
            }
        } catch (e: Exception) {
            return false
        } finally {
            runCatching { codec?.stop() }
            codec?.release()
            extractor.release()
        }
    }
}
