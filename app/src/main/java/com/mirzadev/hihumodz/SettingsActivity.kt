package com.mirzadev.hihumodz

import android.content.Intent
import android.os.Bundle
import androidx.appcompat.app.AppCompatActivity
import androidx.appcompat.widget.SwitchCompat

class SettingsActivity : AppCompatActivity() {

    private lateinit var switchStreamMode: SwitchCompat

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        setContentView(R.layout.activity_settings)

        switchStreamMode = findViewById(R.id.switchStreamMode)

        val prefs = getSharedPreferences("hihu_modz_prefs", MODE_PRIVATE)
        // Default OFF (konsisten sama cleaning toggle): ESP kelihatan di recording
        switchStreamMode.isChecked = prefs.getBoolean("stream_mode", false)

        switchStreamMode.setOnCheckedChangeListener { _, isChecked ->
            prefs.edit().putBoolean("stream_mode", isChecked).apply()
            // Kasih tau OverlayService yang lagi jalan biar FLAG_SECURE-nya langsung berubah
            val intent = Intent(OverlayService.ACTION_STREAM_MODE_CHANGED).apply {
                setPackage(packageName)
                putExtra(OverlayService.EXTRA_STREAM_ENABLED, isChecked)
            }
            sendBroadcast(intent)
        }
    }
}
