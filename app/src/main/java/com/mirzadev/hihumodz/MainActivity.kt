package com.mirzadev.hihumodz

import android.Manifest
import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.content.pm.PackageManager
import android.net.Uri
import android.os.Build
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.provider.Settings
import android.view.View
import android.widget.Button
import android.widget.ImageButton
import android.widget.TextView
import android.widget.Toast
import androidx.annotation.ColorRes
import androidx.appcompat.app.AppCompatActivity
import androidx.core.app.ActivityCompat
import androidx.core.content.ContextCompat
import java.io.BufferedReader
import java.io.InputStreamReader
import java.util.concurrent.ExecutorService
import java.util.concurrent.Executors
import java.util.concurrent.TimeUnit

class MainActivity : AppCompatActivity() {

    private lateinit var tvRootStatus: TextView
    private lateinit var tvRootHint: TextView
    private lateinit var tvStatus: TextView
    private lateinit var viewRootDot: View
    private lateinit var viewStatusDot: View
    private lateinit var btnStartOverlay: Button
    private lateinit var btnCheckRoot: Button
    private lateinit var btnSettings: ImageButton

    private var isRootGranted = false
    private val rootExecutor: ExecutorService = Executors.newSingleThreadExecutor { r ->
        Thread(r, "root-checker").also { it.isDaemon = true }
    }
    private val uiHandler = Handler(Looper.getMainLooper())

    private val statusReceiver = object : BroadcastReceiver() {
        override fun onReceive(context: Context?, intent: Intent?) {
            updateStatusUI()
        }
    }

    private fun color(@ColorRes id: Int) = ContextCompat.getColor(this, id)

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)

        if (!AppSession.isLoggedIn) {
            val intent = Intent(this, LoginActivity::class.java)
            intent.flags = Intent.FLAG_ACTIVITY_NEW_TASK or Intent.FLAG_ACTIVITY_CLEAR_TASK
            startActivity(intent)
            finish()
            return
        }

        setContentView(R.layout.activity_main)
        applyDarkSystemBars()

        tvRootStatus = findViewById(R.id.tvRootStatus)
        tvRootHint = findViewById(R.id.tvRootHint)
        tvStatus = findViewById(R.id.tvStatus)
        viewRootDot = findViewById(R.id.viewRootDot)
        viewStatusDot = findViewById(R.id.viewStatusDot)
        btnStartOverlay = findViewById(R.id.btnStartOverlay)
        btnCheckRoot = findViewById(R.id.btnCheckRoot)
        btnSettings = findViewById(R.id.btnSettings)

        btnSettings.setOnClickListener {
            startActivity(Intent(this, SettingsActivity::class.java))
        }

        btnStartOverlay.setOnClickListener {
            if (OverlayService.isRunning) {
                stopOverlayService()
            } else {
                startOverlayService()
            }
        }

        btnCheckRoot.setOnClickListener {
            checkRootAccess()
        }

        // Animasi masuk bertahap (nggak diulang saat rotate)
        if (savedInstanceState == null) {
            findViewById<View>(R.id.headerRow).fadeSlideIn(0)
            findViewById<View>(R.id.cardStatus).fadeSlideIn(80)
            btnStartOverlay.fadeSlideIn(160)
            btnCheckRoot.fadeSlideIn(220)
        }

        checkNotificationPermission()
        checkRootAccess()
    }

    override fun onResume() {
        super.onResume()
        updateStatusUI()
        val filter = IntentFilter(OverlayService.ACTION_STATUS_CHANGE)
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
            registerReceiver(statusReceiver, filter, RECEIVER_NOT_EXPORTED)
        } else {
            registerReceiver(statusReceiver, filter)
        }
    }

    override fun onPause() {
        super.onPause()
        try {
            unregisterReceiver(statusReceiver)
        } catch (e: Exception) {
            e.printStackTrace()
        }
    }

    override fun onDestroy() {
        try {
            rootExecutor.shutdownNow()
            rootExecutor.awaitTermination(500, TimeUnit.MILLISECONDS)
        } catch (e: Exception) {
            e.printStackTrace()
        }
        uiHandler.removeCallbacksAndMessages(null)
        // Hentikan animasi dot yang berkedip (guard: view belum ada kalau redirect ke login)
        if (::viewRootDot.isInitialized) viewRootDot.stopPulse()
        if (::viewStatusDot.isInitialized) viewStatusDot.stopPulse()
        super.onDestroy()
    }

    private fun checkRootAccess() {
        tvRootStatus.text = "Checking…"
        tvRootStatus.setTextColor(color(R.color.hm_warning))
        viewRootDot.setDot(color(R.color.hm_warning), pulse = true)
        tvRootHint.visibility = View.GONE
        btnStartOverlay.isEnabled = false
        btnCheckRoot.isEnabled = false
        btnCheckRoot.text = "CHECKING…"

        rootExecutor.execute {
            var granted = false
            try {
                val process = ProcessBuilder("su", "-c", "id").start()
                val reader = BufferedReader(InputStreamReader(process.inputStream))
                val output = StringBuilder()
                var line: String?
                while (reader.readLine().also { line = it } != null) {
                    output.append(line)
                }
                val exitCode = process.waitFor()
                val resultStr = output.toString()
                if (exitCode == 0 && resultStr.contains("uid=0")) {
                    granted = true
                }
            } catch (e: Exception) {
                e.printStackTrace()
            }

            uiHandler.post {
                isRootGranted = granted
                updateRootStatusUI()
            }
        }
    }

    private fun updateRootStatusUI() {
        btnCheckRoot.isEnabled = true
        btnCheckRoot.text = "RE-CHECK ROOT"

        if (isRootGranted) {
            tvRootStatus.text = "Granted (uid=0)"
            tvRootStatus.setTextColor(color(R.color.hm_success))
            viewRootDot.setDot(color(R.color.hm_success), pulse = false)
            tvRootHint.visibility = View.GONE
            btnStartOverlay.isEnabled = true
        } else {
            tvRootStatus.text = "Not granted"
            tvRootStatus.setTextColor(color(R.color.hm_error))
            viewRootDot.setDot(color(R.color.hm_error), pulse = false)
            tvRootHint.visibility = View.VISIBLE
            btnStartOverlay.isEnabled = false
        }
    }

    private fun startOverlayService() {
        if (!isRootGranted) {
            Toast.makeText(
                this,
                "Akses root (APatch) belum diverifikasi!",
                Toast.LENGTH_SHORT
            ).show()
            return
        }

        if (!Settings.canDrawOverlays(this)) {
            Toast.makeText(
                this,
                "Overlay permission required! Please enable Display over other apps.",
                Toast.LENGTH_LONG
            ).show()
            val intent = Intent(
                Settings.ACTION_MANAGE_OVERLAY_PERMISSION,
                Uri.parse("package:$packageName")
            )
            startActivity(intent)
            return
        }

        val serviceIntent = Intent(this, OverlayService::class.java)
        // Branch lab: target game sendiri (anti-cheat testing), bukan Free Fire
        serviceIntent.putExtra("TARGET_PACKAGE", "com.mirzadev.gameil2cpp")
        ContextCompat.startForegroundService(this, serviceIntent)

        // Immediate UI synchronization
        renderOverlayState(active = true)

        // Show countdown Toasts during the 3-second delay
        val totalCountdownSeconds = 3
        for (sec in totalCountdownSeconds downTo 1) {
            val delayMs = (totalCountdownSeconds - sec) * 1000L
            uiHandler.postDelayed({
                Toast.makeText(
                    this@MainActivity,
                    "GAME AKAN DIMULAI $sec detik",
                    Toast.LENGTH_SHORT
                ).show()
            }, delayMs)
        }

        // Delay 3 seconds then launch game lab com.mirzadev.gameil2cpp via root su (bypassing SELinux / package visibility)
        uiHandler.postDelayed({
            rootExecutor.execute {
                try {
                    // Try monkey command via root su (bypasses Android 11+ package queries and SELinux app restrictions)
                    val process = ProcessBuilder("su", "-c", "monkey -p com.mirzadev.gameil2cpp 1").start()
                    val exitCode = process.waitFor()
                    if (exitCode != 0) {
                        // Fallback to am start
                        ProcessBuilder("su", "-c", "am start com.mirzadev.gameil2cpp").start()
                    }
                } catch (e: Exception) {
                    e.printStackTrace()
                    uiHandler.post {
                        Toast.makeText(
                            this@MainActivity,
                            "Gagal meluncurkan game via root: ${e.message}",
                            Toast.LENGTH_SHORT
                        ).show()
                    }
                }
            }
        }, 3000)
    }

    private fun stopOverlayService() {
        val serviceIntent = Intent(this, OverlayService::class.java)
        stopService(serviceIntent)

        // Immediate UI synchronization
        renderOverlayState(active = false)
    }

    private fun checkNotificationPermission() {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
            if (ContextCompat.checkSelfPermission(
                    this,
                    Manifest.permission.POST_NOTIFICATIONS
                ) != PackageManager.PERMISSION_GRANTED
            ) {
                ActivityCompat.requestPermissions(
                    this,
                    arrayOf(Manifest.permission.POST_NOTIFICATIONS),
                    102
                )
            }
        }
    }

    private fun updateStatusUI() {
        renderOverlayState(OverlayService.isRunning)
    }

    private fun renderOverlayState(active: Boolean) {
        if (active) {
            tvStatus.text = "Active"
            tvStatus.setTextColor(color(R.color.hm_success))
            viewStatusDot.setDot(color(R.color.hm_success), pulse = true)
            btnStartOverlay.text = "STOP OVERLAY"
            btnStartOverlay.setBackgroundResource(R.drawable.bg_btn_danger)
        } else {
            tvStatus.text = "Inactive"
            tvStatus.setTextColor(color(R.color.hm_text_secondary))
            viewStatusDot.setDot(color(R.color.hm_idle), pulse = false)
            btnStartOverlay.text = "START OVERLAY"
            btnStartOverlay.setBackgroundResource(R.drawable.bg_btn_primary)
        }
    }
}
