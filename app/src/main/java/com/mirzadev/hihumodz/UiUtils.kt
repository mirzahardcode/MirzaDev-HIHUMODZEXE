package com.mirzadev.hihumodz

import android.animation.ObjectAnimator
import android.animation.ValueAnimator
import android.content.res.ColorStateList
import android.view.View
import android.view.animation.DecelerateInterpolator
import androidx.appcompat.app.AppCompatActivity
import androidx.core.content.ContextCompat
import androidx.core.view.ViewCompat
import androidx.core.view.WindowCompat

/** Samakan status bar & nav bar dengan background gradient, ikon dibuat terang. */
@Suppress("DEPRECATION")
fun AppCompatActivity.applyDarkSystemBars() {
    val color = ContextCompat.getColor(this, R.color.hm_bg_top)
    window.statusBarColor = color
    window.navigationBarColor = color
    WindowCompat.getInsetsController(window, window.decorView).apply {
        isAppearanceLightStatusBars = false
        isAppearanceLightNavigationBars = false
    }
}

/** Animasi masuk: fade + naik sedikit. */
fun View.fadeSlideIn(delayMs: Long = 0L, offsetDp: Float = 24f) {
    alpha = 0f
    translationY = offsetDp * resources.displayMetrics.density
    animate()
        .alpha(1f)
        .translationY(0f)
        .setStartDelay(delayMs)
        .setDuration(420)
        .setInterpolator(DecelerateInterpolator())
        .start()
}

/** Goyang kiri-kanan, buat feedback input salah. */
fun View.shake() {
    val d = resources.displayMetrics.density
    ObjectAnimator.ofFloat(
        this, View.TRANSLATION_X,
        0f, 10f * d, -10f * d, 7f * d, -7f * d, 3f * d, -3f * d, 0f
    ).setDuration(400).start()
}

/** Warnai dot status (background-nya harus bg_dot) + opsional berkedip. */
fun View.setDot(color: Int, pulse: Boolean) {
    ViewCompat.setBackgroundTintList(this, ColorStateList.valueOf(color))
    stopPulse()
    if (pulse) {
        tag = ObjectAnimator.ofFloat(this, View.ALPHA, 1f, 0.25f).apply {
            duration = 750
            repeatCount = ValueAnimator.INFINITE
            repeatMode = ValueAnimator.REVERSE
            start()
        }
    }
}

fun View.stopPulse() {
    (tag as? ObjectAnimator)?.cancel()
    tag = null
    alpha = 1f
}
