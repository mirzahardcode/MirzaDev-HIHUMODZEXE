package com.mirzadev.hihumodz

import android.content.Context
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.util.AttributeSet
import android.util.Log
import android.view.View

class EspOverlayView @JvmOverloads constructor(
    context: Context,
    attrs: AttributeSet? = null,
    defStyleAttr: Int = 0
) : View(context, attrs, defStyleAttr) {

    private val linePaint = Paint().apply {
        color = Color.GREEN
        strokeWidth = 5f
        style = Paint.Style.STROKE
        isAntiAlias = true
    }

    private val dotPaint = Paint().apply {
        color = Color.RED
        style = Paint.Style.FILL
        isAntiAlias = true
    }

    private var targetX = -1f
    private var targetY = -1f
    private var isTargetValid = false

    fun updateTarget(x: Float, y: Float, isValid: Boolean) {
        targetX = x
        targetY = y
        isTargetValid = isValid
        postInvalidate()
    }

    fun clearTarget() {
        if (isTargetValid) {
            isTargetValid = false
            postInvalidate()
        }
    }

    override fun onDraw(canvas: Canvas) {
        super.onDraw(canvas)

        Log.d("HIHU_OVERLAY", "Canvas Width: $width | Canvas Height: $height")

        if (isTargetValid && targetX != -1f && targetY != -1f) {
            Log.d("HIHU_OVERLAY", "Target X: $targetX | Target Y: $targetY")

            // 1. Get actual screen dimensions
            val screenWidth = width.toFloat()
            val screenHeight = height.toFloat()

            // 2. C++ calculates based on 1920x1080 base
            val scaleX = if (screenWidth > 0f) screenWidth / 1920.0f else 1f
            val scaleY = if (screenHeight > 0f) screenHeight / 1080.0f else 1f

            // 3. Final coordinates on phone screen
            val finalX = targetX * scaleX
            val finalY = targetY * scaleY

            // 4. Center of screen (Crosshair)
            val centerX = screenWidth / 2f
            val centerY = screenHeight / 2f

            // 5. Draw Aim Line from center to enemy
            linePaint.color = Color.GREEN
            linePaint.strokeWidth = 5f
            canvas.drawLine(centerX, centerY, finalX, finalY, linePaint)

            // 6. Draw Red Dot at enemy position
            dotPaint.color = Color.RED
            canvas.drawCircle(finalX, finalY, 15f, dotPaint)
        }
    }
}