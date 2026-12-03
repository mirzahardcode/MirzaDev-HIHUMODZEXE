package com.mirzadev.hihumodz

import android.content.ClipboardManager
import android.content.Context
import android.content.Intent
import android.os.Bundle
import android.text.Editable
import android.text.TextWatcher
import android.view.HapticFeedbackConstants
import android.view.View
import android.view.inputmethod.EditorInfo
import android.widget.Button
import android.widget.EditText
import android.widget.TextView
import android.widget.Toast
import androidx.appcompat.app.AppCompatActivity

object AppSession {
    var isLoggedIn = false
}

class LoginActivity : AppCompatActivity() {

    private lateinit var etLicenseKey: EditText
    private lateinit var btnLogin: Button
    private lateinit var btnPaste: TextView
    private lateinit var tvError: TextView
    private lateinit var layoutLicense: View

    companion object {
        private const val VALID_LICENSE = "MIRZADEV-HIHUMODZZ"
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)

        // If process is still alive and already logged in during this session, skip login
        if (AppSession.isLoggedIn) {
            startActivity(Intent(this, MainActivity::class.java))
            finish()
            return
        }

        setContentView(R.layout.activity_login)
        applyDarkSystemBars()

        etLicenseKey = findViewById(R.id.etLicenseKey)
        btnLogin = findViewById(R.id.btnLogin)
        btnPaste = findViewById(R.id.btnPaste)
        tvError = findViewById(R.id.tvError)
        layoutLicense = findViewById(R.id.layoutLicense)

        // Hapus pesan error begitu user mulai ngetik lagi
        etLicenseKey.addTextChangedListener(object : TextWatcher {
            override fun beforeTextChanged(s: CharSequence?, start: Int, count: Int, after: Int) {}
            override fun onTextChanged(s: CharSequence?, start: Int, before: Int, count: Int) {
                clearError()
            }
            override fun afterTextChanged(s: Editable?) {}
        })

        // Tombol "Done" di keyboard = login
        etLicenseKey.setOnEditorActionListener { _, actionId, _ ->
            if (actionId == EditorInfo.IME_ACTION_DONE) {
                attemptLogin()
                true
            } else {
                false
            }
        }

        btnLogin.setOnClickListener { attemptLogin() }
        btnPaste.setOnClickListener { pasteFromClipboard() }

        // Animasi masuk (nggak diulang saat rotate)
        if (savedInstanceState == null) {
            findViewById<View>(R.id.logoBadge).fadeSlideIn(0)
            findViewById<View>(R.id.tvLoginTitle).fadeSlideIn(80)
            findViewById<View>(R.id.cardLogin).fadeSlideIn(160)
        }
    }

    private fun attemptLogin() {
        val inputKey = etLicenseKey.text.toString().trim()
        when {
            inputKey.isEmpty() -> showError("Please enter your license key")
            inputKey == VALID_LICENSE -> {
                AppSession.isLoggedIn = true
                startActivity(Intent(this, MainActivity::class.java))
                finish()
            }
            else -> showError("Invalid license key. Please check and try again.")
        }
    }

    private fun showError(message: String) {
        tvError.text = message
        tvError.visibility = View.VISIBLE
        layoutLicense.isActivated = true
        layoutLicense.shake()
        layoutLicense.performHapticFeedback(HapticFeedbackConstants.LONG_PRESS)
    }

    private fun clearError() {
        if (tvError.visibility == View.VISIBLE) {
            tvError.visibility = View.GONE
            layoutLicense.isActivated = false
        }
    }

    private fun pasteFromClipboard() {
        val cm = getSystemService(Context.CLIPBOARD_SERVICE) as ClipboardManager
        val text = cm.primaryClip
            ?.takeIf { it.itemCount > 0 }
            ?.getItemAt(0)
            ?.coerceToText(this)
            ?.toString()
            ?.trim()

        if (text.isNullOrEmpty()) {
            Toast.makeText(this, "Clipboard is empty", Toast.LENGTH_SHORT).show()
        } else {
            etLicenseKey.setText(text)
            etLicenseKey.setSelection(text.length)
        }
    }
}
