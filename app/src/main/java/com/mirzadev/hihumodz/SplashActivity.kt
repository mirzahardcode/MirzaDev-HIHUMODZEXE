package com.mirzadev.hihumodz

import android.animation.Animator
import android.animation.AnimatorListenerAdapter
import android.animation.ValueAnimator
import android.content.Context
import android.content.Intent
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.LinearGradient
import android.graphics.Paint
import android.graphics.Path
import android.graphics.RadialGradient
import android.graphics.RectF
import android.graphics.Shader
import android.graphics.Typeface
import android.os.Build
import android.os.Bundle
import android.text.SpannableString
import android.text.Spanned
import android.text.style.ForegroundColorSpan
import android.util.TypedValue
import android.view.Gravity
import android.view.View
import android.view.animation.AccelerateDecelerateInterpolator
import android.view.animation.DecelerateInterpolator
import android.view.animation.LinearInterpolator
import android.view.animation.OvershootInterpolator
import android.widget.FrameLayout
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.TextView
import androidx.appcompat.app.AppCompatActivity
import androidx.core.view.ViewCompat
import androidx.core.view.WindowInsetsCompat
import kotlin.math.PI
import kotlin.math.cos
import kotlin.math.max
import kotlin.math.min
import kotlin.math.sin

class SplashActivity : AppCompatActivity() {

    private var loginStarted = false
    private var timelineAnimator: ValueAnimator? = null
    private var ambientAnimator: ValueAnimator? = null

    private lateinit var backdropView: SplashBackdropView
    private lateinit var logoContainer: FrameLayout
    private lateinit var logoBase: ImageView
    private lateinit var modNode: ImageView
    private lateinit var shimmerView: LogoShimmerView
    private lateinit var wordmark: TextView
    private lateinit var tagline: TextView
    private lateinit var progressView: SplashProgressBar
    private lateinit var footerText: TextView

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        applyDarkSystemBars()

        val root = FrameLayout(this).apply {
            clipChildren = true
            clipToPadding = true
        }

        // 1. Layered animated background + tactical HUD rings
        backdropView = SplashBackdropView(this)
        root.addView(
            backdropView,
            FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.MATCH_PARENT,
                FrameLayout.LayoutParams.MATCH_PARENT
            )
        )

        // 2. Centerpiece logo + wordmark
        val logoSize = dp(164)
        logoContainer = FrameLayout(this).apply {
            clipChildren = false
            clipToPadding = false
            alpha = 0f
        }

        logoBase = ImageView(this).apply {
            setImageResource(R.drawable.ic_splash_logo_base)
            scaleType = ImageView.ScaleType.FIT_CENTER
        }
        logoContainer.addView(logoBase, FrameLayout.LayoutParams(logoSize, logoSize))

        modNode = ImageView(this).apply {
            setImageResource(R.drawable.ic_splash_mod_node)
            scaleType = ImageView.ScaleType.FIT_CENTER
            alpha = 0f
        }
        logoContainer.addView(modNode, FrameLayout.LayoutParams(logoSize, logoSize))

        shimmerView = LogoShimmerView(this, logoSize.toFloat())
        logoContainer.addView(shimmerView, FrameLayout.LayoutParams(logoSize, logoSize))

        val appTitle = getString(R.string.app_name)
        val styledTitle = SpannableString(appTitle).apply {
            val hihuIndex = appTitle.indexOf("HIHU")
            if (hihuIndex >= 0) {
                setSpan(
                    ForegroundColorSpan(COLOR_ACCENT),
                    hihuIndex,
                    hihuIndex + 4,
                    Spanned.SPAN_EXCLUSIVE_EXCLUSIVE
                )
            }
        }

        wordmark = TextView(this).apply {
            text = styledTitle
            setTextColor(COLOR_TEXT_PRIMARY)
            setTextSize(TypedValue.COMPLEX_UNIT_SP, 25f)
            letterSpacing = 0.14f
            typeface = Typeface.create("sans-serif", Typeface.BOLD)
            gravity = Gravity.CENTER
            alpha = 0f
            translationY = dp(16).toFloat()
        }

        tagline = TextView(this).apply {
            text = "PERFORMANCE ENGINE"
            setTextColor(COLOR_TEXT_MUTED)
            setTextSize(TypedValue.COMPLEX_UNIT_SP, 10.5f)
            letterSpacing = 0.28f
            typeface = Typeface.create("sans-serif-medium", Typeface.NORMAL)
            gravity = Gravity.CENTER
            alpha = 0f
            translationY = dp(10).toFloat()
        }

        val centerStack = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            gravity = Gravity.CENTER_HORIZONTAL
            clipChildren = false
            clipToPadding = false
            addView(logoContainer, LinearLayout.LayoutParams(logoSize, logoSize))
            addView(
                wordmark,
                LinearLayout.LayoutParams(
                    LinearLayout.LayoutParams.WRAP_CONTENT,
                    LinearLayout.LayoutParams.WRAP_CONTENT
                ).apply { topMargin = dp(22) }
            )
            addView(
                tagline,
                LinearLayout.LayoutParams(
                    LinearLayout.LayoutParams.WRAP_CONTENT,
                    LinearLayout.LayoutParams.WRAP_CONTENT
                ).apply { topMargin = dp(6) }
            )
        }

        root.addView(
            centerStack,
            FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.WRAP_CONTENT,
                FrameLayout.LayoutParams.WRAP_CONTENT,
                Gravity.CENTER
            ).apply { bottomMargin = dp(28) }
        )

        // 3. Bottom anchor: slim gradient progress + version tag
        val versionName = try {
            packageManager.getPackageInfo(packageName, 0).versionName ?: "1.0.0"
        } catch (_: Exception) {
            "1.0.0"
        }

        progressView = SplashProgressBar(this)
        footerText = TextView(this).apply {
            text = "v$versionName  •  MIRZADEV"
            setTextColor(COLOR_TEXT_MUTED)
            setTextSize(TypedValue.COMPLEX_UNIT_SP, 10.5f)
            letterSpacing = 0.16f
            typeface = Typeface.create("sans-serif-medium", Typeface.NORMAL)
            gravity = Gravity.CENTER
            alpha = 0f
        }

        val bottomAnchor = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            gravity = Gravity.CENTER_HORIZONTAL
            addView(progressView, LinearLayout.LayoutParams(dp(148), dp(3)))
            addView(
                footerText,
                LinearLayout.LayoutParams(
                    LinearLayout.LayoutParams.WRAP_CONTENT,
                    LinearLayout.LayoutParams.WRAP_CONTENT
                ).apply { topMargin = dp(12) }
            )
        }

        val baseBottomMargin = dp(40)
        val bottomParams = FrameLayout.LayoutParams(
            FrameLayout.LayoutParams.WRAP_CONTENT,
            FrameLayout.LayoutParams.WRAP_CONTENT,
            Gravity.BOTTOM or Gravity.CENTER_HORIZONTAL
        ).apply { bottomMargin = baseBottomMargin }
        root.addView(bottomAnchor, bottomParams)

        ViewCompat.setOnApplyWindowInsetsListener(root) { _, insets ->
            val navBar = insets.getInsets(WindowInsetsCompat.Type.navigationBars())
            bottomParams.bottomMargin = baseBottomMargin + navBar.bottom
            bottomAnchor.layoutParams = bottomParams
            insets
        }

        setContentView(root)

        root.post {
            if (isFinishing || isDestroyed) return@post
            // Sync backdrop focal center to the actual logo center
            val centerX = logoContainer.x + centerStack.x + logoSize / 2f
            val centerY = logoContainer.y + centerStack.y + logoSize / 2f
            backdropView.setFocalPoint(centerX, centerY, logoSize.toFloat())

            // Exact pivot for modNode core
            modNode.pivotX = logoSize * NODE_CENTER_X
            modNode.pivotY = logoSize * NODE_CENTER_Y

            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O && !ValueAnimator.areAnimatorsEnabled()) {
                openLogin()
                return@post
            }

            startChoreography()
        }
    }

    private fun startChoreography() {
        val overshoot = OvershootInterpolator(1.35f)
        val decelerate = DecelerateInterpolator(2.0f)
        val easeInOut = AccelerateDecelerateInterpolator()

        // Continuous ambient spin for the subtle outer HUD arc
        ambientAnimator = ValueAnimator.ofFloat(0f, 360f).apply {
            duration = 6500L
            repeatCount = ValueAnimator.INFINITE
            interpolator = LinearInterpolator()
            addUpdateListener { anim ->
                backdropView.orbitAngle = anim.animatedValue as Float
                backdropView.invalidate()
            }
            start()
        }

        // Single normalized timeline drives every layer smoothly without nested callbacks
        timelineAnimator = ValueAnimator.ofFloat(0f, 1f).apply {
            duration = TOTAL_DURATION_MS
            interpolator = LinearInterpolator()
            addUpdateListener { anim ->
                val t = anim.animatedValue as Float

                // --- Phase 1: Logo base entrance (0.00 -> 0.30) ---
                val baseP = segment(t, 0.00f, 0.28f)
                val baseEase = overshoot.getInterpolation(baseP)
                logoContainer.alpha = decelerate.getInterpolation(segment(t, 0.00f, 0.16f))
                val baseScale = 0.78f + 0.22f * baseEase

                // --- Phase 2: Mod node precision snap-in (0.14 -> 0.44) ---
                val nodeP = segment(t, 0.14f, 0.42f)
                val nodeEase = overshoot.getInterpolation(nodeP)
                val nodeAlpha = decelerate.getInterpolation(segment(t, 0.14f, 0.28f))
                modNode.alpha = nodeAlpha
                modNode.scaleX = 0.55f + 0.45f * nodeEase
                modNode.scaleY = 0.55f + 0.45f * nodeEase
                modNode.rotation = -26f * (1f - nodeEase)
                modNode.translationX = dp(10) * (1f - nodeEase)
                modNode.translationY = -dp(10) * (1f - nodeEase)

                // --- Phase 3: Shimmer sweep across the badge (0.34 -> 0.68) ---
                val shimmerP = segment(t, 0.34f, 0.68f)
                shimmerView.progress = easeInOut.getInterpolation(shimmerP)
                shimmerView.invalidate()

                // --- Phase 4: Wordmark & tagline slide-up (0.22 -> 0.56) ---
                val titleP = decelerate.getInterpolation(segment(t, 0.22f, 0.48f))
                wordmark.alpha = titleP
                wordmark.translationY = dp(16) * (1f - titleP)

                val tagP = decelerate.getInterpolation(segment(t, 0.32f, 0.58f))
                tagline.alpha = tagP
                tagline.translationY = dp(10) * (1f - tagP)

                // --- Phase 5: Bottom progress bar & footer (0.18 -> 0.84) ---
                val footerAlpha = decelerate.getInterpolation(segment(t, 0.20f, 0.44f))
                footerText.alpha = footerAlpha
                progressView.alpha = footerAlpha
                val rawProgress = segment(t, 0.16f, 0.84f)
                progressView.progress = easeInOut.getInterpolation(rawProgress)
                progressView.invalidate()

                // --- Phase 6: Backdrop glow, HUD ring & lock-in pulse ---
                val glowIn = decelerate.getInterpolation(segment(t, 0.04f, 0.42f))
                val pulseP = segment(t, 0.30f, 0.72f)
                backdropView.glowAlpha = glowIn
                backdropView.ringAlpha = decelerate.getInterpolation(segment(t, 0.08f, 0.36f))
                backdropView.ringSweep = easeInOut.getInterpolation(segment(t, 0.10f, 0.78f))
                backdropView.pulseProgress = pulseP

                // --- Phase 7: Seamless calm exit dissolve (0.85 -> 1.00) ---
                val exitP = easeInOut.getInterpolation(segment(t, 0.85f, 1.00f))
                val contentFade = 1f - exitP
                val exitScale = 1f + 0.06f * exitP

                logoContainer.scaleX = baseScale * exitScale
                logoContainer.scaleY = baseScale * exitScale
                if (exitP > 0f) {
                    logoContainer.alpha = contentFade
                    wordmark.alpha = contentFade
                    wordmark.translationY = -dp(6) * exitP
                    tagline.alpha = contentFade
                    tagline.translationY = -dp(4) * exitP
                    progressView.alpha = contentFade
                    footerText.alpha = contentFade
                    backdropView.ringAlpha *= contentFade
                    backdropView.ringExpand = exitP
                    backdropView.glowAlpha = glowIn * (1f - 0.55f * exitP)
                }
            }
            addListener(object : AnimatorListenerAdapter() {
                override fun onAnimationEnd(animation: Animator) {
                    if (!isFinishing && !isDestroyed) {
                        openLogin()
                    }
                }
            })
            start()
        }
    }

    private fun openLogin() {
        if (loginStarted || isFinishing) return
        loginStarted = true
        val intent = Intent(this, LoginActivity::class.java)
        startActivity(intent)
        @Suppress("DEPRECATION")
        overridePendingTransition(android.R.anim.fade_in, android.R.anim.fade_out)
        finish()
    }

    override fun onDestroy() {
        timelineAnimator?.cancel()
        ambientAnimator?.cancel()
        timelineAnimator = null
        ambientAnimator = null
        super.onDestroy()
    }

    private fun segment(t: Float, start: Float, end: Float): Float {
        if (end <= start) return 1f
        return ((t - start) / (end - start)).coerceIn(0f, 1f)
    }

    private fun dp(value: Int): Int =
        (value * resources.displayMetrics.density + 0.5f).toInt()

    /**
     * Seamless dark-emerald backdrop with subtle vignette, radial aura,
     * faint tactical dot matrix, rotating HUD arc, and lock-in shockwave ring.
     */
    private class SplashBackdropView(context: Context) : View(context) {
        private val density = context.resources.displayMetrics.density
        private val bgPaint = Paint()
        private val vignettePaint = Paint()
        private val glowPaint = Paint(Paint.ANTI_ALIAS_FLAG)
        private val dotPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            color = COLOR_ACCENT
        }
        private val ringTrackPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            style = Paint.Style.STROKE
            strokeWidth = 1.2f * density
            color = COLOR_STROKE
        }
        private val ringArcPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            style = Paint.Style.STROKE
            strokeWidth = 2f * density
            strokeCap = Paint.Cap.ROUND
            color = COLOR_ACCENT
        }
        private val orbitArcPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            style = Paint.Style.STROKE
            strokeWidth = 1.4f * density
            strokeCap = Paint.Cap.ROUND
            color = COLOR_CYAN
        }
        private val pulsePaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            style = Paint.Style.STROKE
            strokeWidth = 2f * density
            color = COLOR_ACCENT_SOFT
        }
        private val arcBounds = RectF()
        private val orbitBounds = RectF()

        private var focalX = 0f
        private var focalY = 0f
        private var logoSize = 164f * density
        private var shadersReady = false

        var glowAlpha = 0f
        var ringAlpha = 0f
        var ringSweep = 0f
        var ringExpand = 0f
        var orbitAngle = 0f
        var pulseProgress = 0f

        fun setFocalPoint(x: Float, y: Float, size: Float) {
            focalX = x
            focalY = y
            logoSize = size
            rebuildGlowShader()
            invalidate()
        }

        override fun onSizeChanged(w: Int, h: Int, oldw: Int, oldh: Int) {
            super.onSizeChanged(w, h, oldw, oldh)
            if (focalX == 0f && focalY == 0f) {
                focalX = w / 2f
                focalY = h / 2f - 28f * density
            }
            bgPaint.shader = LinearGradient(
                0f, 0f, 0f, h.toFloat(),
                intArrayOf(COLOR_BG_TOP, COLOR_BG_MID, COLOR_BG_BOTTOM),
                floatArrayOf(0f, 0.55f, 1f),
                Shader.TileMode.CLAMP
            )
            vignettePaint.shader = RadialGradient(
                w / 2f, h / 2f, max(w, h) * 0.72f,
                intArrayOf(Color.TRANSPARENT, 0x88040A09.toInt()),
                floatArrayOf(0.45f, 1f),
                Shader.TileMode.CLAMP
            )
            rebuildGlowShader()
            shadersReady = true
        }

        private fun rebuildGlowShader() {
            if (width <= 0 || height <= 0) return
            val radius = logoSize * 1.45f
            glowPaint.shader = RadialGradient(
                focalX, focalY, radius,
                intArrayOf(0x4038D9A5, 0x1600F5D4, Color.TRANSPARENT),
                floatArrayOf(0f, 0.45f, 1f),
                Shader.TileMode.CLAMP
            )
        }

        override fun onDraw(canvas: Canvas) {
            if (!shadersReady) return
            val w = width.toFloat()
            val h = height.toFloat()

            // Base vertical gradient (matches LoginActivity bg_screen)
            canvas.drawRect(0f, 0f, w, h, bgPaint)

            // Faint tactical dot grid fading out from focal center
            val step = 28f * density
            val maxDist = logoSize * 2.1f
            val startCol = max(0, ((focalX - maxDist) / step).toInt())
            val endCol = min((w / step).toInt(), ((focalX + maxDist) / step).toInt() + 1)
            val startRow = max(0, ((focalY - maxDist) / step).toInt())
            val endRow = min((h / step).toInt(), ((focalY + maxDist) / step).toInt() + 1)
            val dotRadius = 1.0f * density
            val gridVisibility = 0.08f * (0.4f + 0.6f * glowAlpha)
            for (r in startRow..endRow) {
                val py = r * step
                val dy = py - focalY
                for (c in startCol..endCol) {
                    val px = c * step
                    val dx = px - focalX
                    val dist = kotlin.math.sqrt(dx * dx + dy * dy)
                    if (dist < maxDist) {
                        val falloff = 1f - dist / maxDist
                        dotPaint.alpha = (255 * gridVisibility * falloff * falloff).toInt()
                        canvas.drawCircle(px, py, dotRadius, dotPaint)
                    }
                }
            }

            // Soft radial emerald aura behind the logo
            if (glowAlpha > 0f) {
                glowPaint.alpha = (255 * glowAlpha).toInt()
                canvas.drawCircle(focalX, focalY, logoSize * 1.45f, glowPaint)
            }

            // Subtle vignette
            canvas.drawRect(0f, 0f, w, h, vignettePaint)

            // Lock-in shockwave ring
            if (pulseProgress > 0f && pulseProgress < 1f) {
                val eased = 1f - (1f - pulseProgress) * (1f - pulseProgress)
                val pulseRadius = logoSize * (0.52f + 0.56f * eased)
                pulsePaint.alpha = (130 * (1f - eased)).toInt()
                canvas.drawCircle(focalX, focalY, pulseRadius, pulsePaint)
            }

            // Precision HUD rings around logo
            if (ringAlpha > 0f) {
                val expandOffset = ringExpand * 36f * density
                val innerR = logoSize * 0.64f + expandOffset
                arcBounds.set(focalX - innerR, focalY - innerR, focalX + innerR, focalY + innerR)

                ringTrackPaint.alpha = (75 * ringAlpha).toInt()
                canvas.drawOval(arcBounds, ringTrackPaint)

                if (ringSweep > 0f) {
                    ringArcPaint.alpha = (210 * ringAlpha).toInt()
                    canvas.drawArc(arcBounds, -90f, 360f * ringSweep, false, ringArcPaint)
                }

                // Outer segmented rotating orbit arcs
                val outerR = logoSize * 0.74f + expandOffset * 1.25f
                orbitBounds.set(focalX - outerR, focalY - outerR, focalX + outerR, focalY + outerR)
                orbitArcPaint.alpha = (95 * ringAlpha).toInt()
                canvas.drawArc(orbitBounds, orbitAngle, 52f, false, orbitArcPaint)
                canvas.drawArc(orbitBounds, orbitAngle + 180f, 52f, false, orbitArcPaint)

                // Tiny orbiting accent bead
                val rad = (orbitAngle + 52f) * PI / 180.0
                val bx = focalX + (outerR * cos(rad)).toFloat()
                val by = focalY + (outerR * sin(rad)).toFloat()
                dotPaint.alpha = (200 * ringAlpha).toInt()
                canvas.drawCircle(bx, by, 2.2f * density, dotPaint)
            }
        }
    }

    /**
     * Diagonal glassy highlight sweep clipped inside the logo badge squircle.
     */
    private class LogoShimmerView(context: Context, private val sizePx: Float) : View(context) {
        private val clipPath = Path()
        private val shimmerPaint = Paint(Paint.ANTI_ALIAS_FLAG)
        var progress = 0f

        init {
            val pad = sizePx * (24f / 512f)
            val radius = sizePx * (108f / 512f)
            clipPath.addRoundRect(
                RectF(pad, pad, sizePx - pad, sizePx - pad),
                radius, radius, Path.Direction.CW
            )
        }

        override fun onDraw(canvas: Canvas) {
            if (progress <= 0f || progress >= 1f) return
            canvas.save()
            canvas.clipPath(clipPath)

            val travel = sizePx * 2.2f
            val x = -sizePx * 0.6f + travel * progress
            val band = sizePx * 0.42f
            shimmerPaint.shader = LinearGradient(
                x, 0f, x + band, band * 0.55f,
                intArrayOf(Color.TRANSPARENT, 0x38E6FDF9, Color.TRANSPARENT),
                floatArrayOf(0f, 0.5f, 1f),
                Shader.TileMode.CLAMP
            )
            canvas.drawRect(0f, 0f, sizePx, sizePx, shimmerPaint)
            canvas.restore()
        }
    }

    /**
     * Slim rounded pill progress bar with emerald→cyan gradient fill.
     */
    private class SplashProgressBar(context: Context) : View(context) {
        private val trackPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            color = COLOR_TRACK
        }
        private val fillPaint = Paint(Paint.ANTI_ALIAS_FLAG)
        private val rect = RectF()
        var progress = 0f

        override fun onSizeChanged(w: Int, h: Int, oldw: Int, oldh: Int) {
            super.onSizeChanged(w, h, oldw, oldh)
            fillPaint.shader = LinearGradient(
                0f, 0f, w.toFloat(), 0f,
                intArrayOf(COLOR_ACCENT, COLOR_CYAN),
                null,
                Shader.TileMode.CLAMP
            )
        }

        override fun onDraw(canvas: Canvas) {
            val w = width.toFloat()
            val h = height.toFloat()
            val r = h / 2f
            rect.set(0f, 0f, w, h)
            canvas.drawRoundRect(rect, r, r, trackPaint)

            if (progress > 0f) {
                val fillW = max(h, w * progress.coerceIn(0f, 1f))
                rect.set(0f, 0f, fillW, h)
                canvas.drawRoundRect(rect, r, r, fillPaint)
            }
        }
    }

    companion object {
        private const val TOTAL_DURATION_MS = 1850L

        private const val COLOR_BG_TOP = 0xFF0B100F.toInt()
        private const val COLOR_BG_MID = 0xFF101916.toInt()
        private const val COLOR_BG_BOTTOM = 0xFF17211D.toInt()
        private const val COLOR_STROKE = 0xFF284239.toInt()
        private const val COLOR_TRACK = 0xFF202B25.toInt()
        private const val COLOR_ACCENT = 0xFF38D9A5.toInt()
        private const val COLOR_ACCENT_SOFT = 0xFF96EAC0.toInt()
        private const val COLOR_CYAN = 0xFF00F5D4.toInt()
        private const val COLOR_TEXT_PRIMARY = 0xFFF2F7F4.toInt()
        private const val COLOR_TEXT_MUTED = 0xFF78877F.toInt()

        // Actual center of the rotated node in ic_splash_mod_node.xml (512x512 viewport)
        private const val NODE_CENTER_X = 306.67f / 512f
        private const val NODE_CENTER_Y = 177.50f / 512f
    }
}
