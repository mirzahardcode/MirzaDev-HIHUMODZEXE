package com.mirzadev.hihumodz

import android.content.Context
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.graphics.PointF
import android.util.AttributeSet
import android.util.Log
import android.view.View
import java.util.Locale

class EspOverlayView @JvmOverloads constructor(
    context: Context,
    attrs: AttributeSet? = null,
    defStyleAttr: Int = 0
) : View(context, attrs, defStyleAttr) {

    // AimLine: garis hijau ke musuh terdekat (cikal bakal aimbot, tanpa dot)
    private val aimPaint = Paint().apply {
        color = Color.GREEN
        strokeWidth = 5f
        style = Paint.Style.STROKE
        isAntiAlias = true
    }

    // ESP Line: garis putih 2.0 ke semua musuh, dari atas tengah layar
    private val espPaint = Paint().apply {
        color = Color.WHITE
        strokeWidth = 2.0f
        style = Paint.Style.STROKE
        isAntiAlias = true
    }

    // ESP Box: kotak putih, stroke 2.0
    private val boxPaint = Paint().apply {
        color = Color.WHITE
        strokeWidth = 2.0f
        style = Paint.Style.STROKE
        isAntiAlias = true
    }

    // Health Bar: background abu gelap + fill hijau/merah (diisi penuh)
    private val healthBgPaint = Paint().apply {
        color = Color.DKGRAY
        style = Paint.Style.FILL
        isAntiAlias = true
    }
    private val healthFillPaint = Paint().apply {
        color = Color.GREEN
        style = Paint.Style.FILL
        isAntiAlias = true
    }

    // Label jarak di bawah kotak
    private val labelPaint = Paint().apply {
        color = Color.WHITE
        textSize = 10f
        isAntiAlias = true
    }

    // ESP Name: nama pemain kuning di atas kepala/kotak, pakai shadow biar kebaca di latar terang
    private val namePaint = Paint().apply {
        color = Color.YELLOW
        textSize = 11f
        isAntiAlias = true
        textAlign = Paint.Align.CENTER
        isFakeBoldText = true
        setShadowLayer(4f, 0f, 2f, Color.BLACK)
    }

    // ESP Skeleton / Bone Paint (CYAN, 1.5f stroke)
    private val bonePaint = Paint().apply {
        color = Color.CYAN
        strokeWidth = 1.5f
        style = Paint.Style.STROKE
        isAntiAlias = true
    }

    // Joint dot paint untuk menggambar titik tulang
    private val boneJointPaint = Paint().apply {
        color = Color.CYAN
        style = Paint.Style.FILL
        isAntiAlias = true
    }

    private val enemyLock = Any()
    private val enemies = mutableListOf<EnemyData>()

    private val boneLock = Any()
    val playerBones = mutableMapOf<String, MutableMap<Int, PointF>>()

    private var espEnabled = false
    private var espBoxEnabled = false
    private var espHealthEnabled = false
    private var espNameEnabled = false
    private var espSkeletonEnabled = true

    // Koneksi pasangan indeks tulang terverifikasi dari log scanner game
    private val connections = arrayOf(
        intArrayOf(26, 30),   // Kepala -> Leher Bawah
        intArrayOf(30, 35),   // Leher -> Tenggorokan/Dada Atas
        intArrayOf(35, 16),   // Dada Atas -> Pusat Dada
        intArrayOf(16, 17),   // Dada -> Perut Atas
        intArrayOf(17, 19),   // Perut -> Pinggang Atas
        intArrayOf(19, 21),   // Pinggang -> Panggul

        intArrayOf(35, 28),   // Dada -> Bahu Kiri
        intArrayOf(28, 29),   // Bahu Kiri -> Siku Kiri
        intArrayOf(29, 31),   // Siku Kiri -> Tangan Kiri

        intArrayOf(35, 34),   // Dada -> Bahu Kanan
        intArrayOf(34, 36),   // Bahu Kanan -> Siku Kanan
        intArrayOf(36, 38),   // Siku Kanan -> Tangan Kanan

        intArrayOf(21, 37),   // Panggul -> Paha Kiri
        intArrayOf(37, 40),   // Paha Kiri -> Betis/Lutut Kiri
        intArrayOf(40, 41),   // Betis Kiri -> Kaki Kiri

        intArrayOf(21, 39),   // Panggul -> Paha Kanan
        intArrayOf(39, 42),   // Paha Kanan -> Betis/Lutut Kanan
        intArrayOf(42, 43)    // Betis Kanan -> Kaki Kanan
    )

    // --- AimLine state (musuh terdekat, 1 target) ---
    private var aimX = -1f
    private var aimY = -1f
    private var aimValid = false

    fun updateAimTarget(x: Float, y: Float, isValid: Boolean) {
        aimX = x
        aimY = y
        aimValid = isValid
        postInvalidate()
    }

    fun clearAimTarget() {
        if (aimValid) {
            aimValid = false
            postInvalidate()
        }
    }

    fun updateEnemies(list: List<EnemyData>, enabled: Boolean) {
        synchronized(enemyLock) {
            enemies.clear()
            enemies.addAll(list)
        }
        espEnabled = enabled

        // Log koordinat kepala/kaki buat cek stabilitas & proporsi (persiapan ESP Box)
        for (e in list) {
            Log.d(
                "ESP_BOX_DEBUG",
                "Head: ${e.headX}, ${e.headY} | Foot: ${e.footX}, ${e.footY} | HP: ${e.hp} | ${e.name} | ${e.dist}m"
            )
        }

        postInvalidate()
    }

    fun updateBones(bonesMap: Map<String, Map<Int, PointF>>) {
        synchronized(boneLock) {
            playerBones.clear()
            for ((name, map) in bonesMap) {
                playerBones[name] = map.toMutableMap()
            }
        }
        postInvalidate()
    }

    fun clearBones() {
        synchronized(boneLock) {
            playerBones.clear()
        }
        postInvalidate()
    }

    fun clearEnemies() {
        synchronized(enemyLock) { enemies.clear() }
        synchronized(boneLock) { playerBones.clear() }
        postInvalidate()
    }

    fun clearTarget() {
        aimValid = false
        synchronized(enemyLock) { enemies.clear() }
        synchronized(boneLock) { playerBones.clear() }
        postInvalidate()
    }

    fun setEspLineEnabled(enabled: Boolean) {
        espEnabled = enabled
        postInvalidate()
    }

    fun setEspBoxEnabled(enabled: Boolean) {
        espBoxEnabled = enabled
        postInvalidate()
    }

    fun setEspHealthEnabled(enabled: Boolean) {
        espHealthEnabled = enabled
        postInvalidate()
    }

    fun setEspNameEnabled(enabled: Boolean) {
        espNameEnabled = enabled
        postInvalidate()
    }

    fun setEspSkeletonEnabled(enabled: Boolean) {
        espSkeletonEnabled = enabled
        postInvalidate()
    }

    override fun onDraw(canvas: Canvas) {
        super.onDraw(canvas)

        val screenWidth = width.toFloat()
        val screenHeight = height.toFloat()

        // Basis koordinat engine 1920x1080; diskalakan ke ukuran layar HP
        val scaleX = if (screenWidth > 0f) screenWidth / 1920.0f else 1f
        val scaleY = if (screenHeight > 0f) screenHeight / 1080.0f else 1f

        // 1) ESP Line: semua musuh, putih 2.0, asal dari atas tengah (960, 0) basis 1920x1080
        if (espEnabled) {
            val snapshot = synchronized(enemyLock) { enemies.toList() }
            if (snapshot.isNotEmpty()) {
                val originX = 960.0f * scaleX
                val originY = 0.0f
                espPaint.color = Color.WHITE
                espPaint.strokeWidth = 2.0f

                for (enemy in snapshot) {
                    val targetX = enemy.headX * scaleX
                    val targetY = enemy.headY * scaleY
                    canvas.drawLine(originX, originY, targetX, targetY, espPaint)
                }
            }
        }

        // 2) ESP Skeleton (Garis Cyan & Sendi Tulang)
        if (espSkeletonEnabled) {
            val bonesSnapshot = synchronized(boneLock) {
                playerBones.mapValues { it.value.toMap() }
            }

            for ((_, bonesMap) in bonesSnapshot) {
                // Tarik garis antar sambungan indeks tulang jika kedua indeks ada
                for (pair in connections) {
                    val idxA = pair[0]
                    val idxB = pair[1]
                    val pA = bonesMap[idxA]
                    val pB = bonesMap[idxB]
                    if (pA != null && pB != null) {
                        canvas.drawLine(
                            pA.x * scaleX, pA.y * scaleY,
                            pB.x * scaleX, pB.y * scaleY,
                            bonePaint
                        )
                    }
                }

                // Gambar titik (joint dot) untuk setiap tulang yang aktif
                for ((_, pt) in bonesMap) {
                    val sx = pt.x * scaleX
                    val sy = pt.y * scaleY
                    canvas.drawCircle(sx, sy, 3f, boneJointPaint)
                }
            }
        }

        // 3) Per-musuh: dimensi box dihitung dulu, lalu Health Fill -> ESP Box -> Teks Jarak
        val snapshot = synchronized(enemyLock) { enemies.toList() }
        for (enemy in snapshot) {
            val scaledHeadX = enemy.headX * scaleX
            val scaledHeadY = enemy.headY * scaleY
            val scaledFootY = enemy.footY * scaleY

            val boxHeight = scaledFootY - scaledHeadY
            if (boxHeight <= 0f) continue // frame tidak valid (intro kamera dsb.)

            val boxWidth = boxHeight * 0.45f // proporsi lebar badan
            val left = scaledHeadX - boxWidth / 2f
            val top = scaledHeadY
            val right = scaledHeadX + boxWidth / 2f
            val bottom = scaledFootY

            // 3a) Health Bar: background abu-abu gelap dulu, lalu fill sesuai HP
            if (espHealthEnabled) {
                val barLeft = left - 15f
                val barRight = barLeft + 6f
                canvas.drawRect(barLeft, top, barRight, bottom, healthBgPaint)

                val hpPercent = (enemy.hp / 200.0f).coerceIn(0f, 1f)
                val currentHealthHeight = boxHeight * hpPercent
                val healthTop = bottom - currentHealthHeight
                healthFillPaint.color = if (enemy.hp > 75) Color.GREEN else Color.RED
                canvas.drawRect(barLeft, healthTop, barRight, bottom, healthFillPaint)
            }

            // 3b) ESP Box putih
            if (espBoxEnabled) {
                boxPaint.color = Color.WHITE
                boxPaint.strokeWidth = 2.0f
                canvas.drawRect(left, top, right, bottom, boxPaint)
            }

            // 3b2) ESP Name: nama pemain (kuning) tepat di atas kotak/kepala
            if (espNameEnabled && enemy.name.isNotBlank()) {
                val nameY = (scaledHeadY - 8f).coerceAtLeast(10f)
                canvas.drawText(enemy.name, scaledHeadX, nameY, namePaint)
            }

            // 3c) Teks jarak di bawah kotak
            val label = String.format(Locale.US, "%.1fm", enemy.dist)
            val labelX = scaledHeadX - labelPaint.measureText(label) / 2f
            val labelY = bottom + 12f
            canvas.drawText(label, labelX, labelY, labelPaint)
        }

        // 4) AimLine: musuh terdekat, garis hijau dari crosshair tengah layar
        if (aimValid && aimX != -1f && aimY != -1f) {
            val finalX = aimX * scaleX
            val finalY = aimY * scaleY
            val centerX = screenWidth / 2f
            val centerY = screenHeight / 2f

            aimPaint.color = Color.GREEN
            aimPaint.strokeWidth = 5f
            canvas.drawLine(centerX, centerY, finalX, finalY, aimPaint)
        }
    }
}
