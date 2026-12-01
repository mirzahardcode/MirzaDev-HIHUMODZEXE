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
import android.widget.Button
import android.widget.TextView
import android.widget.Toast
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
    private lateinit var tvStatus: TextView
    private lateinit var btnStartOverlay: Button
    private lateinit var btnCheckRoot: Button
    private lateinit var btnStopOverlay: Button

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

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        setContentView(R.layout.activity_main)

        tvRootStatus = findViewById(R.id.tvRootStatus)
        tvStatus = findViewById(R.id.tvStatus)
        btnStartOverlay = findViewById(R.id.btnStartOverlay)
        btnCheckRoot = findViewById(R.id.btnCheckRoot)
        btnStopOverlay = findViewById(R.id.btnStopOverlay)

        btnStartOverlay.setOnClickListener {
            startOverlayService()
        }

        btnCheckRoot.setOnClickListener {
            checkRootAccess()
        }

        btnStopOverlay.setOnClickListener {
            stopOverlayService()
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
        super.onDestroy()
    }

    private fun checkRootAccess() {
        tvRootStatus.text = "Root Status: Checking..."
        tvRootStatus.setTextColor(ContextCompat.getColor(this, android.R.color.holo_orange_light))
        btnStartOverlay.isEnabled = false
        btnStartOverlay.alpha = 0.5f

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
        if (isRootGranted) {
            tvRootStatus.text = "Root Status: GRANTED (uid=0)"
            tvRootStatus.setTextColor(ContextCompat.getColor(this, android.R.color.holo_green_light))
            btnStartOverlay.isEnabled = true
            btnStartOverlay.alpha = 1.0f
        } else {
            tvRootStatus.text = "Root Status: NOT GRANTED (Grant in APatch!)"
            tvRootStatus.setTextColor(ContextCompat.getColor(this, android.R.color.holo_red_light))
            btnStartOverlay.isEnabled = false
            btnStartOverlay.alpha = 0.5f
            Toast.makeText(
                this,
                "Akses root (APatch) belum diberikan. Silakan grant root di APatch lalu tekan RE-CHECK ROOT.",
                Toast.LENGTH_LONG
            ).show()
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
        ContextCompat.startForegroundService(this, serviceIntent)

        // Immediate UI synchronization
        tvStatus.text = "Status: OVERLAY ACTIVE"
        tvStatus.setTextColor(ContextCompat.getColor(this, android.R.color.holo_green_light))

        // Delay 3 seconds then launch game com.mirzadev.gameil2cpp via root su (bypassing SELinux / package visibility)
        uiHandler.postDelayed({
            rootExecutor.execute {
                try {
                    // Try monkey command via root su (bypasses Android 11+ package queries and SELinux app restrictions)
                    val process = ProcessBuilder("su", "-c", "monkey -p com.dts.freefiremax 1").start()
                    val exitCode = process.waitFor()
                    if (exitCode != 0) {
                        // Fallback to am start
                        ProcessBuilder("su", "-c", "am start com.dts.freefiremax").start()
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
        tvStatus.text = "Status: OVERLAY INACTIVE"
        tvStatus.setTextColor(ContextCompat.getColor(this, android.R.color.holo_red_light))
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
        if (OverlayService.isRunning) {
            tvStatus.text = "Status: OVERLAY ACTIVE"
            tvStatus.setTextColor(ContextCompat.getColor(this, android.R.color.holo_green_light))
        } else {
            tvStatus.text = "Status: OVERLAY INACTIVE"
            tvStatus.setTextColor(ContextCompat.getColor(this, android.R.color.holo_red_light))
        }
    }
}