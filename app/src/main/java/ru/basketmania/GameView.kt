package ru.basketmania

import android.content.Context
import android.graphics.PixelFormat
import android.graphics.Rect
import android.os.Build
import android.view.MotionEvent
import android.view.Surface
import android.view.SurfaceHolder
import android.view.SurfaceView

/** Прозрачное окно матча поверх страницы и касания. Рисует нативный поток. */
class GameView(context: Context, private val multi: Boolean, private val onPauseTap: () -> Unit) :
    SurfaceView(context), SurfaceHolder.Callback {

    private val density = resources.displayMetrics.density

    init {
        holder.addCallback(this)
        holder.setFormat(PixelFormat.TRANSLUCENT)
        setZOrderOnTop(true)
        isFocusable = false  // фокус остаётся у страницы, иначе она решит, что игру свернули
    }

    override fun surfaceCreated(holder: SurfaceHolder) {
        if (Build.VERSION.SDK_INT >= 30) {
            val best = display?.supportedModes?.maxOfOrNull { it.refreshRate } ?: 60f
            holder.surface.setFrameRate(best, Surface.FRAME_RATE_COMPATIBILITY_DEFAULT)
        }
        Native.surfaceStart(holder.surface, multi, density)
    }

    override fun surfaceChanged(holder: SurfaceHolder, format: Int, width: Int, height: Int) {}

    override fun surfaceDestroyed(holder: SurfaceHolder) = Native.surfaceStop()

    override fun onLayout(changed: Boolean, left: Int, top: Int, right: Int, bottom: Int) {
        super.onLayout(changed, left, top, right, bottom)
        if (Build.VERSION.SDK_INT >= 29) systemGestureExclusionRects = listOf(Rect(0, height / 2, width, height))
    }

    override fun onTouchEvent(e: MotionEvent): Boolean {
        // Время самого касания (CLOCK_MONOTONIC), а не время кадра.
        val ns = if (Build.VERSION.SDK_INT >= 34) e.eventTimeNanos else e.eventTime * 1_000_000L
        val i = e.actionIndex
        when (e.actionMasked) {
            MotionEvent.ACTION_DOWN, MotionEvent.ACTION_POINTER_DOWN -> {
                if (e.actionMasked == MotionEvent.ACTION_DOWN) requestUnbufferedDispatch(e)
                if (e.getX(i) < 90 * density && e.getY(i) < 60 * density) onPauseTap()
                else Native.pointerDown(e.getPointerId(i), e.getX(i) / density, width / density, height / density, ns)
            }
            MotionEvent.ACTION_UP, MotionEvent.ACTION_POINTER_UP ->
                // Защита от ладони помечает отпускание как отменённое: игрок палец не поднимал.
                if (Build.VERSION.SDK_INT >= 33 && (e.flags and MotionEvent.FLAG_CANCELED) != 0) Native.pointerCancel(e.getPointerId(i))
                else Native.pointerUp(e.getPointerId(i), ns)
            MotionEvent.ACTION_CANCEL -> Native.cancelAll()
        }
        return true
    }
}
