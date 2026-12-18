package com.mirzadev.hihumodz

import android.animation.ValueAnimator
import android.app.Activity
import android.content.Intent
import android.graphics.Color
import android.graphics.Typeface
import android.os.Build
import android.os.Bundle
import android.view.Gravity
import android.view.WindowManager
import android.view.animation.AccelerateInterpolator
import android.view.animation.DecelerateInterpolator
import android.widget.FrameLayout
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.TextView
import kotlin.math.max

class SplashActivity : Activity() {
    private var loginStarted = false

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)

        window.statusBarColor = COLOR_BACKGROUND
        window.navigationBarColor = COLOR_BACKGROUND
        window.addFlags(WindowManager.LayoutParams.FLAG_DRAWS_SYSTEM_BAR_BACKGROUNDS)

        val root = FrameLayout(this).apply {
            setBackgroundColor(COLOR_BACKGROUND)
            clipChildren = true
            clipToPadding = true
        }

        val logoSize = dp(240)
        val logo = FrameLayout(this).apply {
            clipChildren = false
            clipToPadding = false
            alpha = 0f
        }

        val base = ImageView(this).apply {
            setImageResource(R.drawable.ic_splash_logo_base)
            scaleType = ImageView.ScaleType.FIT_XY
        }
        logo.addView(base, FrameLayout.LayoutParams(logoSize, logoSize))

        val modNode = ImageView(this).apply {
            setImageResource(R.drawable.ic_splash_mod_node)
            scaleType = ImageView.ScaleType.FIT_XY
        }
        logo.addView(modNode, FrameLayout.LayoutParams(logoSize, logoSize))

        val wordmark = TextView(this).apply {
            text = getString(R.string.app_name)
            setTextColor(Color.rgb(230, 253, 249))
            textSize = 15f
            letterSpacing = 0.18f
            typeface = Typeface.create("sans-serif-medium", Typeface.NORMAL)
            gravity = Gravity.CENTER
            alpha = 0f
            translationY = dp(8).toFloat()
        }

        val content = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            gravity = Gravity.CENTER_HORIZONTAL
            clipChildren = false
            clipToPadding = false
            addView(logo, LinearLayout.LayoutParams(logoSize, logoSize))
            addView(wordmark, LinearLayout.LayoutParams(logoSize, dp(36)).apply {
                topMargin = dp(18)
            })
        }
        root.addView(content, FrameLayout.LayoutParams(
            FrameLayout.LayoutParams.WRAP_CONTENT,
            FrameLayout.LayoutParams.WRAP_CONTENT,
            Gravity.CENTER
        ))
        setContentView(root)

        root.post {
            if (isFinishing || isDestroyed) return@post
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O && !ValueAnimator.areAnimatorsEnabled()) {
                openLogin()
                return@post
            }

            val pivotX = logoSize * NODE_CENTER_X
            val pivotY = logoSize * NODE_CENTER_Y
            modNode.pivotX = pivotX
            modNode.pivotY = pivotY

            val nodeCenterX = content.x + (content.width - logoSize) / 2f + pivotX
            val nodeCenterY = content.y + pivotY
            val travelX = root.width / 2f - nodeCenterX
            val travelY = root.height / 2f - nodeCenterY

            logo.scaleX = 0.88f
            logo.scaleY = 0.88f
            logo.animate()
                .alpha(1f)
                .scaleX(1f)
                .scaleY(1f)
                .setDuration(430L)
                .setInterpolator(DecelerateInterpolator(1.6f))
                .start()

            wordmark.animate()
                .alpha(1f)
                .translationY(0f)
                .setStartDelay(220L)
                .setDuration(360L)
                .setInterpolator(DecelerateInterpolator())
                .start()

            modNode.alpha = 0f
            modNode.animate()
                .alpha(1f)
                .setStartDelay(120L)
                .setDuration(220L)
                .withEndAction {
                    modNode.animate()
                        .translationX(travelX)
                        .translationY(travelY)
                        .rotationBy(540f)
                        .setDuration(760L)
                        .setInterpolator(DecelerateInterpolator(1.35f))
                        .withEndAction {
                            if (isFinishing || isDestroyed) return@withEndAction
                            wordmark.animate().alpha(0f).setDuration(120L).start()

                            val nodeSize = logoSize * NODE_SIZE_FRACTION
                            val fillScale = max(root.width / nodeSize, root.height / nodeSize) * 1.16f
                            ValueAnimator.ofArgb(COLOR_BACKGROUND, COLOR_TRANSITION).apply {
                                duration = 480L
                                interpolator = AccelerateInterpolator(1.5f)
                                addUpdateListener { animation ->
                                    root.setBackgroundColor(animation.animatedValue as Int)
                                }
                                start()
                            }

                            modNode.animate()
                                .scaleX(fillScale)
                                .scaleY(fillScale)
                                .setDuration(480L)
                                .setInterpolator(AccelerateInterpolator(1.5f))
                                .withEndAction { openLogin() }
                                .start()
                        }
                        .start()
                }
                .start()
        }
    }

    private fun openLogin() {
        if (loginStarted || isFinishing) return
        loginStarted = true
        startActivity(Intent(this, LoginActivity::class.java))
        overridePendingTransition(android.R.anim.fade_in, android.R.anim.fade_out)
        finish()
    }

    private fun dp(value: Int): Int = (value * resources.displayMetrics.density + 0.5f).toInt()

    companion object {
        private const val COLOR_BACKGROUND = 0xFF040D0E.toInt()
        private const val COLOR_TRANSITION = 0xFF10B981.toInt()
        private const val NODE_CENTER_X = 306.5f / 512f
        private const val NODE_CENTER_Y = 177.5f / 512f
        private const val NODE_SIZE_FRACTION = 70f / 512f
    }
}
