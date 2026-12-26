package com.floppaminer.android

import android.content.Context
import android.graphics.Canvas
import android.graphics.Paint
import android.graphics.Typeface
import android.util.AttributeSet
import android.view.View
import kotlin.math.min

class CoinBadgeView @JvmOverloads constructor(context: Context, attrs: AttributeSet? = null) : View(context, attrs) {
    private val disc = Paint(Paint.ANTI_ALIAS_FLAG)
    private val label = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        color = 0xFFFFFFFF.toInt()
        typeface = Typeface.DEFAULT_BOLD
        textAlign = Paint.Align.CENTER
    }
    private var ticker = ""

    fun setCoin(coin: Coin) {
        disc.color = coin.badgeColor
        ticker = coin.ticker
        contentDescription = coin.displayName
        invalidate()
    }

    override fun onDraw(canvas: Canvas) {
        val size = min(width, height).toFloat()
        val cx = width / 2f
        val cy = height / 2f
        canvas.drawCircle(cx, cy, size / 2f, disc)
        label.textSize = size * (if (ticker.length <= 3) 0.34f else 0.27f)
        val baseline = cy - (label.descent() + label.ascent()) / 2f
        canvas.drawText(ticker, cx, baseline, label)
    }
}
