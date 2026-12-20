package com.mirzadev.hihumodz

import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.Service
import android.content.Intent
import android.content.pm.ServiceInfo
import android.graphics.PixelFormat
import android.graphics.PointF
import android.os.Build
import android.os.Handler
import android.os.IBinder
import android.os.Looper
import android.os.SystemClock
import android.util.Log
import android.view.ContextThemeWrapper
import android.view.Gravity
import android.view.LayoutInflater
import android.view.MotionEvent
import android.view.View
import android.view.ViewConfiguration
import android.view.WindowManager
import android.widget.Button
import android.widget.ImageButton
import android.widget.RadioGroup
import android.widget.TextView
import android.widget.SeekBar
import android.widget.Toast
import androidx.appcompat.widget.SwitchCompat
import androidx.core.app.NotificationCompat
import androidx.core.content.ContextCompat
import java.io.BufferedReader
import java.io.File
import java.io.InputStreamReader
import java.util.Locale
import java.util.zip.ZipFile
import java.util.concurrent.ExecutorService
import java.util.concurrent.Executors
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicBoolean
import java.util.concurrent.atomic.AtomicLong
import kotlin.math.hypot

data class EnemyData(
    val name: String,
    val hp: Int,
    val headX: Float,
    val headY: Float,
    val footX: Float,
    val footY: Float,
    val dist: Float
)

class OverlayService : Service() {

    companion object {
        const val CHANNEL_ID = "overlay_channel"
        const val NOTIFICATION_ID = 1001
        const val ACTION_STATUS_CHANGE = "com.mirzadev.hihumodz.OVERLAY_STATUS_CHANGED"
        const val ACTION_STREAM_MODE_CHANGED = "com.mirzadev.hihumodz.STREAM_MODE_CHANGED"
        const val EXTRA_STREAM_ENABLED = "stream_enabled"
        var isRunning = false
            private set
    }

    private lateinit var windowManager: WindowManager
    private lateinit var bubbleView: View
    private lateinit var panelView: View
    private lateinit var espOverlayView: EspOverlayView

    private lateinit var bubbleParams: WindowManager.LayoutParams
    private lateinit var panelParams: WindowManager.LayoutParams
    private lateinit var espParams: WindowManager.LayoutParams

    private var touchSlop: Int = 0
    private var isPanelOpen = false

    // Engine Lifecycle & IPC Fields
    private var engineProcess: Process? = null
    private var engineProcName: String = "" // nama acak binary engine per-start (footprint stealth)

    // Perintah kill engine yang aman & cepat. JANGAN pakai `pkill -f` dengan pola path engine:
    // shell `su -c` yang menjalankan copy/spawn memuat path /data/local/tmp/<6 huruf>
    // di cmdline-nya sendiri -> pkill -f membunuh shell itu (exit 137) sebelum cp jalan
    // (gejala: ERROR (Binary missing)).
    // Catatan perf: loop `readlink` per-PID di inline `su -c` makan ~12 dtk; satu pipeline
    // `ls -l /proc/*/exe | awk` cuma ~0.2 dtk dan tetap hanya menyasar exe /data/local/tmp/<6 huruf>.
    private fun engineKillShellCmd(): String {
        val sb = StringBuilder("pkill -9 -x hihu_engine 2>/dev/null; ")
        if (engineProcName.isNotBlank()) sb.append("pkill -9 -x $engineProcName 2>/dev/null; ")
        sb.append("ls -l /proc/[0-9]*/exe 2>/dev/null | awk '")
        sb.append("\$8 ~ /^\\/proc\\/[0-9]+\\/exe\$/ && \$9 == \"->\" && \$10 ~ /^\\/data\\/local\\/tmp\\/[a-z][a-z][a-z][a-z][a-z][a-z]\$/ ")
        sb.append("{ split(\$8,a,\"/\"); print a[3] }' | xargs -r kill -9 2>/dev/null")
        return sb.toString()
    }
    private val isEngineRunning = AtomicBoolean(false)
    private val engineGeneration = AtomicLong(0L)
    private var controlExecutor: ExecutorService? = null
    private var manualStop = false
    private var isDestroying = false
    private var lastDebugLogMs = 0L
    private var lastDebugSnapshot = ""
    // Branch zytron-anti-detection-analysis: target = game lab sendiri buat uji anti-cheat
    private var targetPackageName: String = "com.dts.freefiremax"

    private val uiHandler = Handler(Looper.getMainLooper())
    private val prefs by lazy { getSharedPreferences("hihu_modz_prefs", MODE_PRIVATE) }

    // Serial executor khusus tulis config engine: urutan FIFO terjamin (cegah race file)
    private val configWriteExecutor by lazy {
        Executors.newSingleThreadExecutor { r -> Thread(r, "config-write").also { it.isDaemon = true } }
    }

    // Stream Mode: ESP disembunyikan dari screenshot/recording pakai FLAG_SECURE di window ESP
    private var streamModeEnabled = false
    private val streamModeReceiver = object : android.content.BroadcastReceiver() {
        override fun onReceive(context: android.content.Context?, intent: android.content.Intent?) {
            val enabled = intent?.getBooleanExtra(EXTRA_STREAM_ENABLED, false) == true
            uiHandler.post { applyStreamMode(enabled) }
        }
    }

    private var skipScreenshotApplied = false

    // Jalur persis Zytron: set eSkipScreenshot (0x40) di SurfaceControl window ESP.
    // SurfaceControl diambil dari ViewRootImpl via reflection (hidden API) — di
    // Android 15 kemungkinan diblokir utk targetSdk baru; kalau gagal, pemanggil
    // fallback ke FLAG_SECURE. Hasilnya selalu ke-log tag StreamMode.
    private fun trySetSkipScreenshot(enabled: Boolean): Boolean {
        return try {
            if (!::espOverlayView.isInitialized) return false
            var attachInfo: Any? = null
            var cls: Class<*>? = espOverlayView.javaClass
            while (cls != null && attachInfo == null) {
                try {
                    val f = cls.getDeclaredField("mAttachInfo")
                    f.isAccessible = true
                    attachInfo = f.get(espOverlayView)
                } catch (_: Exception) {
                    cls = cls.superclass
                }
            }
            if (attachInfo == null) {
                Log.d("StreamMode", "skipScreenshot: attachInfo null (view belum attached?)")
                return false
            }
            var viewRootImpl: Any? = null
            var acls: Class<*>? = attachInfo.javaClass
            while (acls != null && viewRootImpl == null) {
                try {
                    val f = acls.getDeclaredField("mViewRootImpl")
                    f.isAccessible = true
                    viewRootImpl = f.get(attachInfo)
                } catch (_: Exception) {
                    acls = acls.superclass
                }
            }
            if (viewRootImpl == null) {
                Log.d("StreamMode", "skipScreenshot: mViewRootImpl tidak terbaca (hidden API diblokir?)")
                return false
            }
            var surfaceControl: Any? = null
            var vcls: Class<*>? = viewRootImpl.javaClass
            while (vcls != null && surfaceControl == null) {
                try {
                    val f = vcls.getDeclaredField("mSurfaceControl")
                    f.isAccessible = true
                    surfaceControl = f.get(viewRootImpl)
                } catch (_: Exception) {
                    vcls = vcls.superclass
                }
            }
            if (surfaceControl == null) {
                Log.d("StreamMode", "skipScreenshot: mSurfaceControl tidak terbaca (hidden API diblokir?)")
                return false
            }
            val txClass = Class.forName("android.view.SurfaceControl\$Transaction")
            val tx = txClass.getConstructor().newInstance()
            val scClass = Class.forName("android.view.SurfaceControl")
            val setSkip = txClass.getMethod(
                "setSkipScreenshot",
                scClass,
                Boolean::class.javaPrimitiveType
            )
            setSkip.isAccessible = true
            setSkip.invoke(tx, surfaceControl, enabled)
            txClass.getMethod("apply").invoke(tx)
            Log.d("StreamMode", "eSkipScreenshot applied = $enabled (jalur Zytron)")
            true
        } catch (e: Exception) {
            Log.w("StreamMode", "setSkipScreenshot via reflection gagal, fallback FLAG_SECURE: $e")
            false
        }
    }

    private fun applyStreamMode(enabled: Boolean) {
        streamModeEnabled = enabled
        if (!::espParams.isInitialized) return
        var usedSkip = false
        if (enabled) {
            usedSkip = trySetSkipScreenshot(true)
            skipScreenshotApplied = usedSkip
        } else if (skipScreenshotApplied) {
            usedSkip = trySetSkipScreenshot(false)
            skipScreenshotApplied = false
        }
        // Fallback publik: FLAG_SECURE hanya kalau jalur skip tidak berhasil
        espParams.flags = if (enabled && !usedSkip) {
            espParams.flags or WindowManager.LayoutParams.FLAG_SECURE
        } else {
            espParams.flags and WindowManager.LayoutParams.FLAG_SECURE.inv()
        }
        if (::espOverlayView.isInitialized && espOverlayView.parent != null) {
            windowManager.updateViewLayout(espOverlayView, espParams)
        }
        Log.d("StreamMode", "StreamMode=$enabled skipScreenshot=$usedSkip FLAG_SECURE=${enabled && !usedSkip}")
    }

    private fun saveToggle(key: String, value: Boolean) {
        prefs.edit().putBoolean(key, value).apply()
    }

    // Toggle state panel: AimLine (terdekat), ESP Line, ESP Box, ESP Health Bar, ESP Name (default OFF semua)
    var isAimLineEnabled = false
        private set
    var isEspLineEnabled = false
        private set
    var isEspBoxEnabled = false
        private set
    var isEspHealthEnabled = false
        private set
    var isEspNameEnabled = false
        private set

    // Batch 2: daftar musuh per tick. Reader thread menambah, UI thread memakai snapshot.
    private val enemyLock = Any()
    private val currentEnemies = mutableListOf<EnemyData>()

    // Anti-kedip: tunggu beberapa tick kosong/WAITING sebelum membersihkan garis lama.
    private var waitingStreak = 0
    private var emptyFrameStreak = 0
    private var hasValidAimThisTick = false

    // Panel UI View References
    private lateinit var tvEngineStatus: TextView
    private lateinit var tvDataState: TextView
    private lateinit var tvTargetName: TextView
    private lateinit var tvTargetHp: TextView
    private lateinit var tvTargetXY: TextView
    private lateinit var tvTargetDist: TextView
    private lateinit var switchEngine: SwitchCompat
    private lateinit var switchAimLine: SwitchCompat
    private lateinit var switchEspLine: SwitchCompat
    private lateinit var switchEspBox: SwitchCompat
    private lateinit var switchEspHealth: SwitchCompat
    private lateinit var switchEspName: SwitchCompat
    private lateinit var switchEspSkeleton: SwitchCompat
    private lateinit var switchAimbot: SwitchCompat
    private lateinit var switchAimSilent: SwitchCompat

    override fun onBind(intent: Intent?): IBinder? = null

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        intent?.getStringExtra("TARGET_PACKAGE")?.let { pkg ->
            if (pkg.isNotBlank()) {
                targetPackageName = pkg
                Log.d("EngineService", "Configured target package via Intent: $targetPackageName")
            }
        }
        return START_STICKY
    }

    override fun onCreate() {
        super.onCreate()
        Log.d("Overlay", "App theme resource: ${applicationInfo.theme}")
        Log.d("Overlay", "Service context theme: $theme")

        startMyForeground()

        isRunning = true
        notifyStatusChange()

        windowManager = getSystemService(WINDOW_SERVICE) as WindowManager
        touchSlop = ViewConfiguration.get(this).scaledTouchSlop

        initEspOverlay()
        applyStreamMode(prefs.getBoolean("stream_mode", false))
        val streamFilter = android.content.IntentFilter(ACTION_STREAM_MODE_CHANGED)
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
            registerReceiver(streamModeReceiver, streamFilter, RECEIVER_NOT_EXPORTED)
        } else {
            registerReceiver(streamModeReceiver, streamFilter)
        }
        initBubbleView()
        initPanelView()

        showBubble()
    }

    private fun initEspOverlay() {
        espOverlayView = EspOverlayView(this)

        val type = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
            WindowManager.LayoutParams.TYPE_APPLICATION_OVERLAY
        } else {
            @Suppress("DEPRECATION")
            WindowManager.LayoutParams.TYPE_PHONE
        }

        espParams = WindowManager.LayoutParams(
            WindowManager.LayoutParams.MATCH_PARENT,
            WindowManager.LayoutParams.MATCH_PARENT,
            type,
            WindowManager.LayoutParams.FLAG_NOT_TOUCHABLE or
                    WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE or
                    WindowManager.LayoutParams.FLAG_LAYOUT_IN_SCREEN or
                    WindowManager.LayoutParams.FLAG_LAYOUT_NO_LIMITS,
            PixelFormat.TRANSLUCENT
        )

        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.P) {
            espParams.layoutInDisplayCutoutMode =
                WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES
        }
    }

    private fun addEspOverlayView() {
        try {
            if (::espOverlayView.isInitialized && espOverlayView.parent == null) {
                windowManager.addView(espOverlayView, espParams)
                // View baru attached: kalau Stream Mode nyala, coba lagi jalur skip-nya
                if (streamModeEnabled && !skipScreenshotApplied) {
                    espOverlayView.post { applyStreamMode(true) }
                }
            }
        } catch (e: Exception) {
            e.printStackTrace()
        }
    }

    private fun removeEspOverlayView() {
        try {
            if (::espOverlayView.isInitialized && espOverlayView.parent != null) {
                windowManager.removeView(espOverlayView)
            }
        } catch (e: Exception) {
            e.printStackTrace()
        }
    }

    private fun themedInflater(): LayoutInflater {
        val wrapped = ContextThemeWrapper(this, R.style.Theme_HIHUMODZEXE)
        return LayoutInflater.from(wrapped)
    }

    private fun startMyForeground() {
        val manager = getSystemService(NOTIFICATION_SERVICE) as NotificationManager
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
            val channel = NotificationChannel(
                CHANNEL_ID,
                "Overlay Running Channel",
                NotificationManager.IMPORTANCE_LOW
            )
            manager.createNotificationChannel(channel)
        }

        val notificationIntent = Intent(this, MainActivity::class.java)
        val pendingIntent = PendingIntent.getActivity(
            this,
            0,
            notificationIntent,
            PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT
        )

        val notification = NotificationCompat.Builder(this, CHANNEL_ID)
            .setContentTitle("Overlay Running")
            .setContentText("HIHU MODZ Overlay Service is active")
            .setSmallIcon(R.mipmap.ic_launcher)
            .setContentIntent(pendingIntent)
            .setOngoing(true)
            .build()

        if (Build.VERSION.SDK_INT >= 34) {
            startForeground(
                NOTIFICATION_ID,
                notification,
                ServiceInfo.FOREGROUND_SERVICE_TYPE_SPECIAL_USE
            )
        } else {
            startForeground(NOTIFICATION_ID, notification)
        }
    }

    private fun createBaseLayoutParams(): WindowManager.LayoutParams {
        val type = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
            WindowManager.LayoutParams.TYPE_APPLICATION_OVERLAY
        } else {
            @Suppress("DEPRECATION")
            WindowManager.LayoutParams.TYPE_PHONE
        }

        val params = WindowManager.LayoutParams(
            WindowManager.LayoutParams.WRAP_CONTENT,
            WindowManager.LayoutParams.WRAP_CONTENT,
            type,
            WindowManager.LayoutParams.FLAG_NOT_TOUCH_MODAL or
                    WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE or
                    WindowManager.LayoutParams.FLAG_LAYOUT_IN_SCREEN,
            PixelFormat.TRANSLUCENT
        )

        params.gravity = Gravity.TOP or Gravity.START
        params.x = 100
        params.y = 100

        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.P) {
            params.layoutInDisplayCutoutMode =
                WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES
        }

        return params
    }

    private fun initBubbleView() {
        bubbleView = themedInflater().inflate(R.layout.overlay_bubble, null)
        bubbleParams = createBaseLayoutParams()

        setupDragAndClick(bubbleView, bubbleParams) {
            openPanel()
        }
    }

    private fun initPanelView() {
        panelView = themedInflater().inflate(R.layout.overlay_panel, null)
        panelParams = createBaseLayoutParams()

        val headerView = panelView.findViewById<View>(R.id.panelHeader)
        val btnClose = panelView.findViewById<ImageButton>(R.id.btnClosePanel)

        // Tab containers & navigation buttons
        val layoutTabEsp = panelView.findViewById<View>(R.id.layoutTabEsp)
        val layoutTabAim = panelView.findViewById<View>(R.id.layoutTabAim)
        val layoutTabCustom = panelView.findViewById<View>(R.id.layoutTabCustom)
        val layoutTabInfo = panelView.findViewById<View>(R.id.layoutTabInfo)

        val tabEsp = panelView.findViewById<ImageButton>(R.id.tabEsp)
        val tabAim = panelView.findViewById<ImageButton>(R.id.tabAim)
        val tabCustom = panelView.findViewById<ImageButton>(R.id.tabCustom)
        val tabInfo = panelView.findViewById<ImageButton>(R.id.tabInfo)

        val tabs = listOf(
            tabEsp to layoutTabEsp,
            tabAim to layoutTabAim,
            tabCustom to layoutTabCustom,
            tabInfo to layoutTabInfo
        )
        val activeColor = ContextCompat.getColor(this, R.color.hm_accent)
        val inactiveColor = 0xFF666E6A.toInt()

        fun selectTab(selectedButton: ImageButton) {
            for ((button, content) in tabs) {
                val isSelected = button == selectedButton
                content.visibility = if (isSelected) View.VISIBLE else View.GONE
                button.imageTintList = android.content.res.ColorStateList.valueOf(
                    if (isSelected) activeColor else inactiveColor
                )
            }
        }

        // Default tab saat pertama kali jalan: ESP Tab
        selectTab(tabEsp)

        tabEsp.setOnClickListener { selectTab(tabEsp) }
        tabAim.setOnClickListener { selectTab(tabAim) }
        tabCustom.setOnClickListener { selectTab(tabCustom) }
        tabInfo.setOnClickListener { selectTab(tabInfo) }

        // Populate Device Info in INFO Tab
        panelView.findViewById<TextView>(R.id.tvDeviceModel).text =
            "${Build.MANUFACTURER.uppercase(Locale.US)} ${Build.MODEL}"
        panelView.findViewById<TextView>(R.id.tvKernelVersion).text =
            System.getProperty("os.version") ?: "Unknown"
        panelView.findViewById<TextView>(R.id.tvAndroidVersion).text =
            "Android ${Build.VERSION.RELEASE} (API ${Build.VERSION.SDK_INT})"

        // Kill Overlay Button in INFO Tab
        panelView.findViewById<Button>(R.id.btnKillOverlay).setOnClickListener {
            stopEngine()
            stopSelf()
        }

        tvEngineStatus = panelView.findViewById(R.id.tvEngineStatus)
        tvDataState = panelView.findViewById(R.id.tvDataState)
        tvTargetName = panelView.findViewById(R.id.tvTargetName)
        tvTargetHp = panelView.findViewById(R.id.tvTargetHp)
        tvTargetXY = panelView.findViewById(R.id.tvTargetXY)
        tvTargetDist = panelView.findViewById(R.id.tvTargetDist)

        switchEngine = panelView.findViewById(R.id.switchEnableEngine)
        switchAimLine = panelView.findViewById(R.id.switchAimLine)
        switchEspLine = panelView.findViewById(R.id.switchEspLine)
        switchEspBox = panelView.findViewById(R.id.switchEspBox)
        switchEspHealth = panelView.findViewById(R.id.switchEspHealth)
        switchEspName = panelView.findViewById(R.id.switchEspName)
        switchEspSkeleton = panelView.findViewById(R.id.switchEspSkeleton)
        switchAimbot = panelView.findViewById(R.id.switchAimbot)
        switchAimSilent = panelView.findViewById(R.id.switchAimSilent)

        // Cleaning buat test: default OFF semua toggle, abaikan prefs lama
        switchAimbot.isChecked = false
        switchAimSilent.isChecked = false

        switchAimbot.setOnCheckedChangeListener { _, isChecked ->
            saveToggle("aimbot_normal", isChecked)
            logToggles()
        }

        switchAimSilent.setOnCheckedChangeListener { _, isChecked ->
            saveToggle("aimbot_silent", isChecked)
            writeAimSilentEnabled(isChecked)
            logToggles()
        }
        writeAimSilentEnabled(switchAimSilent.isChecked)

        val seekHeadPct = panelView.findViewById<SeekBar>(R.id.seekHeadPct)
        val tvHeadPctValue = panelView.findViewById<TextView>(R.id.tvHeadPctValue)
        var headPct = (try { File("/data/local/tmp/hihu_headpct.txt").readText().trim().toIntOrNull() } catch (e: Exception) { null } ?: 50).coerceIn(0, 100)
        fun refreshHeadPctLabel() {
            tvHeadPctValue?.text = "Body ${100 - headPct}% · Head $headPct%"
        }

        val rgAimTarget = panelView.findViewById<RadioGroup>(R.id.rgAimTarget)
        rgAimTarget?.setOnCheckedChangeListener { _, checkedId ->
            val mode = when (checkedId) {
                R.id.rbTargetHead -> "0"
                R.id.rbTargetSafe -> "1"
                R.id.rbTargetBody -> "2"
                else -> "1"
            }
            writeAimMode(mode)
            // Sinkron slider: Head=100, Body=0, Safe=persen terakhir.
            val pctForMode = when (checkedId) {
                R.id.rbTargetHead -> 100
                R.id.rbTargetBody -> 0
                else -> headPct
            }
            seekHeadPct?.progress = pctForMode
            if (checkedId == R.id.rbTargetSafe) writeHeadPct(pctForMode)
        }
        writeAimMode("1")

        val headPctWriteTask = Runnable { writeHeadPct(headPct) }
        seekHeadPct?.setOnSeekBarChangeListener(object : SeekBar.OnSeekBarChangeListener {
            override fun onProgressChanged(seekBar: SeekBar, progress: Int, fromUser: Boolean) {
                headPct = progress
                refreshHeadPctLabel()
                if (fromUser) {
                    // Debounce: tulis config maks ~8x/detik selama drag; final di onStop.
                    uiHandler.removeCallbacks(headPctWriteTask)
                    uiHandler.postDelayed(headPctWriteTask, 120)
                    // Ujung slider = mode paksa: 100 -> Headshot (mode 0),
                    // 0 -> Bodyshot (mode 2), tengah -> Safe mix (mode 1, pakai persen).
                    val targetId = when {
                        progress >= 100 -> R.id.rbTargetHead
                        progress <= 0 -> R.id.rbTargetBody
                        else -> R.id.rbTargetSafe
                    }
                    if (rgAimTarget?.checkedRadioButtonId != targetId) {
                        rgAimTarget?.check(targetId)
                    }
                }
            }
            override fun onStartTrackingTouch(seekBar: SeekBar) {}
            override fun onStopTrackingTouch(seekBar: SeekBar) {
                uiHandler.removeCallbacks(headPctWriteTask)
                writeHeadPct(headPct)
                // Jaga-jaga sinkronisasi mode di akhir drag.
                val targetId = when {
                    headPct >= 100 -> R.id.rbTargetHead
                    headPct <= 0 -> R.id.rbTargetBody
                    else -> R.id.rbTargetSafe
                }
                if (rgAimTarget?.checkedRadioButtonId != targetId) {
                    rgAimTarget?.check(targetId)
                }
            }
        })
        seekHeadPct?.progress = headPct
        refreshHeadPctLabel()

        clearTargetDisplay("IDLE", 0xFFAAAAAA.toInt())

        setupDragAndClick(headerView, panelParams, isHeader = true) {}

        btnClose.setOnClickListener {
            closePanel()
        }

        setupEngineSwitchListener()

        // Default OFF semua toggle (jangan restore dari SharedPreferences, biar test bersih tiap start)
        switchAimLine.isChecked = false
        switchEspLine.isChecked = false
        switchEspBox.isChecked = false
        switchEspHealth.isChecked = false
        switchEspName.isChecked = false
        switchEspSkeleton.isChecked = false

        isAimLineEnabled = switchAimLine.isChecked
        switchAimLine.setOnCheckedChangeListener { _, isChecked ->
            isAimLineEnabled = isChecked
            saveToggle("aim_line", isChecked)
            logToggles()
            if (!isChecked && ::espOverlayView.isInitialized) {
                espOverlayView.clearAimTarget()
            }
        }

        isEspLineEnabled = switchEspLine.isChecked
        if (::espOverlayView.isInitialized) {
            espOverlayView.setEspLineEnabled(isEspLineEnabled)
        }
        switchEspLine.setOnCheckedChangeListener { _, isChecked ->
            isEspLineEnabled = isChecked
            saveToggle("esp_line", isChecked)
            logToggles()
            if (::espOverlayView.isInitialized) {
                espOverlayView.setEspLineEnabled(isChecked)
            }
        }

        isEspBoxEnabled = switchEspBox.isChecked
        if (::espOverlayView.isInitialized) {
            espOverlayView.setEspBoxEnabled(isEspBoxEnabled)
        }
        switchEspBox.setOnCheckedChangeListener { _, isChecked ->
            isEspBoxEnabled = isChecked
            saveToggle("esp_box", isChecked)
            logToggles()
            if (::espOverlayView.isInitialized) {
                espOverlayView.setEspBoxEnabled(isChecked)
            }
        }

        isEspHealthEnabled = switchEspHealth.isChecked
        if (::espOverlayView.isInitialized) {
            espOverlayView.setEspHealthEnabled(isEspHealthEnabled)
        }
        switchEspHealth.setOnCheckedChangeListener { _, isChecked ->
            isEspHealthEnabled = isChecked
            saveToggle("esp_health", isChecked)
            logToggles()
            if (::espOverlayView.isInitialized) {
                espOverlayView.setEspHealthEnabled(isChecked)
            }
        }

        isEspNameEnabled = switchEspName.isChecked
        if (::espOverlayView.isInitialized) {
            espOverlayView.setEspNameEnabled(isEspNameEnabled)
        }
        switchEspName.setOnCheckedChangeListener { _, isChecked ->
            isEspNameEnabled = isChecked
            saveToggle("esp_name", isChecked)
            logToggles()
            if (::espOverlayView.isInitialized) {
                espOverlayView.setEspNameEnabled(isChecked)
            }
        }

        if (::espOverlayView.isInitialized) {
            espOverlayView.setEspSkeletonEnabled(switchEspSkeleton.isChecked)
        }
        switchEspSkeleton.setOnCheckedChangeListener { _, isChecked ->
            saveToggle("esp_skeleton", isChecked)
            logToggles()
            if (::espOverlayView.isInitialized) {
                espOverlayView.setEspSkeletonEnabled(isChecked)
            }
        }
    }

    private fun writeAimSilentEnabled(enabled: Boolean) {
        val v = if (enabled) "1" else "0"
        configWriteExecutor.execute {
            try {
                val file = File("/data/local/tmp/hihu_aimsilent.txt")
                file.writeText(v)
                ProcessBuilder("su", "-c", "chmod 666 /data/local/tmp/hihu_aimsilent.txt").start().waitFor()
            } catch (e: Exception) {
                try {
                    ProcessBuilder("su", "-c", "echo $v > /data/local/tmp/hihu_aimsilent.txt && chmod 666 /data/local/tmp/hihu_aimsilent.txt").start().waitFor()
                } catch (e2: Exception) {
                    Log.e("AimSilentToggle", "Failed to write aimsilent toggle", e2)
                }
            }
        }
    }

    private fun writeAimMode(mode: String) {
        configWriteExecutor.execute {
            try {
                val file = File("/data/local/tmp/hihu_aim_mode.txt")
                file.writeText(mode)
                ProcessBuilder("su", "-c", "chmod 666 /data/local/tmp/hihu_aim_mode.txt").start().waitFor()
                Log.d("AimMode", "Wrote aim mode '$mode' to /data/local/tmp/hihu_aim_mode.txt")
            } catch (e: Exception) {
                try {
                    val cmd = "echo $mode > /data/local/tmp/hihu_aim_mode.txt && chmod 666 /data/local/tmp/hihu_aim_mode.txt"
                    ProcessBuilder("su", "-c", cmd).start().waitFor()
                } catch (e2: Exception) {
                    Log.e("AimMode", "Failed to write aim mode", e2)
                }
            }
        }
    }

    private fun writeHeadPct(pct: Int) {
        configWriteExecutor.execute {
            try {
                val file = File("/data/local/tmp/hihu_headpct.txt")
                file.writeText(pct.toString())
                ProcessBuilder("su", "-c", "chmod 666 /data/local/tmp/hihu_headpct.txt").start().waitFor()
                Log.d("AimMode", "Wrote head pct '$pct' to /data/local/tmp/hihu_headpct.txt")
            } catch (e: Exception) {
                try {
                    val cmd = "echo $pct > /data/local/tmp/hihu_headpct.txt && chmod 666 /data/local/tmp/hihu_headpct.txt"
                    ProcessBuilder("su", "-c", cmd).start().waitFor()
                } catch (e2: Exception) {
                    Log.e("AimMode", "Failed to write head pct", e2)
                }
            }
        }
    }

    private fun setupEngineSwitchListener() {
        switchEngine.setOnCheckedChangeListener { _, isChecked ->
            if (isDestroying) return@setOnCheckedChangeListener
            logToggles()
            if (isChecked) {
                startEngine()
            } else {
                stopEngine()
            }
        }
    }

    private fun logToggles() {
        Log.d(
            "OverlayToggles",
            "engine=${switchEngine.isChecked}, aim=$isAimLineEnabled, esp=$isEspLineEnabled, box=$isEspBoxEnabled, hp=$isEspHealthEnabled, name=$isEspNameEnabled"
        )
    }

    private fun detectRunningGamePackage(): String {
        val candidates = listOf(
            targetPackageName,
            "com.dts.freefiremax",
        ).distinct()

        for (pkg in candidates) {
            if (pkg.isBlank()) continue
            try {
                val proc = ProcessBuilder("su", "-c", "pidof $pkg").start()
                val reader = BufferedReader(InputStreamReader(proc.inputStream))
                val pidLine = reader.readLine()
                proc.waitFor()
                if (!pidLine.isNullOrBlank() && pidLine.trim().split(Regex("\\s+")).any { it.all { c -> c.isDigit() } }) {
                    val foundPkg = pkg.trim()
                    Log.d("EngineService", "EngineService: detected running target package '$foundPkg'")
                    return foundPkg
                }
            } catch (e: Exception) {
                Log.w("EngineService", "Error checking pidof for $pkg", e)
            }
        }
        Log.d("EngineService", "EngineService: using fallback target package '$targetPackageName'")
        return targetPackageName
    }

    private fun ensureControlExecutor(): ExecutorService {
        val current = controlExecutor
        if (current != null && !current.isShutdown) return current
        return Executors.newSingleThreadExecutor { r ->
            Thread(r, "engine-control").also { it.isDaemon = true }
        }.also { controlExecutor = it }
    }

    private fun startEngine() {
        if (isEngineRunning.get()) return

        manualStop = false
        isEngineRunning.set(true)
        val myGen = engineGeneration.incrementAndGet()

        updateEngineStatus("STARTING...", 0xFFFFC107.toInt())
        updateDataState("STARTING", 0xFFFFC107.toInt())

        ensureControlExecutor().execute {
            if (myGen != engineGeneration.get() || !isEngineRunning.get() || isDestroying) {
                return@execute
            }
            Log.d("EngineService", "EngineService: extracting & spawning native engine (gen=$myGen)...")
            try {
                val appEngineFile = File(filesDir, "hihu_engine")
                var extracted = false

                val sourceFile = File(applicationInfo.nativeLibraryDir, "libhihu_engine.so")
                if (sourceFile.exists()) {
                    try {
                        sourceFile.copyTo(appEngineFile, overwrite = true)
                        Log.d("EngineService", "EngineService: copied ${sourceFile.length()} bytes from nativeLibraryDir to app filesDir")
                        extracted = true
                    } catch (e: Exception) {
                        Log.e("EngineService", "Failed to copy libhihu_engine.so from nativeLibraryDir", e)
                    }
                }

                if (!extracted) {
                    val apkFile = File(applicationInfo.sourceDir)
                    if (apkFile.exists()) {
                        try {
                            ZipFile(apkFile).use { zip ->
                                val entries = zip.entries()
                                while (entries.hasMoreElements()) {
                                    val entry = entries.nextElement()
                                    if (entry.name.endsWith("libhihu_engine.so")) {
                                        zip.getInputStream(entry).use { input ->
                                            appEngineFile.outputStream().use { output ->
                                                input.copyTo(output)
                                            }
                                        }
                                        Log.d("EngineService", "EngineService: extracted ${entry.name} (${appEngineFile.length()} bytes) from APK sourceDir to app filesDir")
                                        extracted = true
                                        break
                                    }
                                }
                            }
                        } catch (e: Exception) {
                            Log.e("EngineService", "Failed to extract libhihu_engine.so from APK zip to app filesDir", e)
                        }
                    }
                }

                if (!extracted) {
                    val testFile = File("/data/local/tmp/test")
                    if (testFile.exists() && testFile.canRead()) {
                        try {
                            testFile.copyTo(appEngineFile, overwrite = true)
                            Log.d("EngineService", "EngineService: copied /data/local/tmp/test to app filesDir")
                            extracted = true
                        } catch (e: Exception) {
                            Log.e("EngineService", "Failed to copy /data/local/tmp/test to app filesDir", e)
                        }
                    }
                }

                if (!extracted && !appEngineFile.exists()) {
                    Log.e("EngineService", "EngineService: native library libhihu_engine.so not found anywhere!")
                }

                // Footprint stealth: nama acak 6 huruf (pola /data/<acak> (deleted) Zytron),
                // tidak ada string "hihu"/package di path maupun cmdline engine.
                val randName = buildString(6) { val letters = ('a'..'z'); repeat(6) { append(letters.random()) } }
                // Bersihkan engine lama/sisa sesi sebelumnya dengan cara aman (bukan pkill -f).
                try {
                    val tKill0 = System.currentTimeMillis()
                    ProcessBuilder("su", "-c", engineKillShellCmd()).start().waitFor()
                    Log.d("EngineService", "EngineService: stale killer done in ${System.currentTimeMillis() - tKill0}ms")
                } catch (_: Exception) {
                }
                engineProcName = randName
                val enginePath = "/data/local/tmp/$randName"
                val copyCmd = "cp -f ${appEngineFile.absolutePath} $enginePath && chmod 755 $enginePath; rm -f /data/local/tmp/hihu_engine"
                val cpProc = ProcessBuilder("su", "-c", copyCmd).start()
                val cpExit = cpProc.waitFor()
                Log.d("EngineService", "EngineService: root copy & chmod exit code=$cpExit")

                if (myGen != engineGeneration.get() || !isEngineRunning.get() || isDestroying) {
                    return@execute
                }

                val testProc = ProcessBuilder("su", "-c", "test -x $enginePath").start()
                val testExit = testProc.waitFor()
                if (testExit != 0) {
                    Log.e("EngineService", "Root denied or $enginePath missing/not executable (exit=$testExit)")
                    if (myGen == engineGeneration.get()) {
                        isEngineRunning.set(false)
                        uiHandler.post {
                            if (myGen != engineGeneration.get()) return@post
                            updateEngineStatus("ERROR (Binary missing)", 0xFFFF5252.toInt())
                            updateDataState("ERROR", 0xFFFF5252.toInt())
                            Toast.makeText(
                                this@OverlayService,
                                "Gagal mengekstrak atau mengeksekusi engine native dari APK",
                                Toast.LENGTH_LONG
                            ).show()
                            uncheckEngineSwitch()
                        }
                    }
                    return@execute
                }

                val targetPkg = detectRunningGamePackage()
                if (myGen != engineGeneration.get() || !isEngineRunning.get() || isDestroying) {
                    return@execute
                }

                // Tanpa argv: package via env HIHU_PKG (tak terlihat di cmdline);
                // file di-unlink 1 dtk setelah exec -> exe tampil (deleted).
                val spawnCmd = "HIHU_PKG=$targetPkg $enginePath & pid=\$!; sleep 1; rm -f $enginePath; wait \$pid"
                val pb = ProcessBuilder("su", "-c", spawnCmd)
                pb.redirectErrorStream(true)
                val proc = pb.start()

                if (myGen != engineGeneration.get() || !isEngineRunning.get() || isDestroying) {
                    try {
                        ProcessBuilder("su", "-c", engineKillShellCmd()).start().waitFor()
                    } catch (_: Exception) {
                    }
                    try {
                        proc.destroyForcibly()
                    } catch (_: Exception) {
                    }
                    return@execute
                }

                engineProcess = proc
                val pidString = getProcessPid(proc)
                Log.d("EngineService", "EngineService: process started PID=$pidString gen=$myGen cmd='$enginePath (env HIHU_PKG)'")

                uiHandler.post {
                    if (myGen != engineGeneration.get() || !isEngineRunning.get()) return@post
                    updateEngineStatus("RUNNING", 0xFF4CAF50.toInt())
                    clearTargetDisplay("WAITING", 0xFFFFD54F.toInt())
                    addEspOverlayView()
                }

                Thread({ runReadLoop(proc, myGen) }, "engine-reader-$myGen").apply {
                    isDaemon = true
                    start()
                }
            } catch (e: Exception) {
                Log.e("EngineService", "EngineService: start failed", e)
                if (myGen == engineGeneration.get()) {
                    isEngineRunning.set(false)
                    uiHandler.post {
                        if (myGen != engineGeneration.get()) return@post
                        updateEngineStatus("ERROR", 0xFFFF5252.toInt())
                        updateDataState("ERROR", 0xFFFF5252.toInt())
                        Toast.makeText(
                            this@OverlayService,
                            "Engine error: ${e.message}",
                            Toast.LENGTH_LONG
                        ).show()
                        uncheckEngineSwitch()
                    }
                }
            }
        }
    }

    private fun runReadLoop(process: Process, myGen: Long) {
        try {
            val reader = BufferedReader(InputStreamReader(process.inputStream, Charsets.UTF_8))
            Log.d("EngineService", "EngineService: starting stdout read loop (gen=$myGen)...")
            while (isEngineRunning.get() && engineGeneration.get() == myGen) {
                val line = reader.readLine()
                if (line == null) {
                    Log.w("EngineService", "EngineService: EOF reached on stdout (gen=$myGen)")
                    break
                }
                if (engineGeneration.get() != myGen) break
                // Parse di reader thread (bukan main): main thread bebas buat sentuh/draw.
                // Mutasi TextView dibungkus post di dalam parseAndDisplay/dispatchEnemies.
                if (isEngineRunning.get()) {
                    parseAndDisplay(line, myGen)
                }
            }
        } catch (e: Exception) {
            if (!manualStop && engineGeneration.get() == myGen) {
                Log.e("EngineService", "EngineService: read error", e)
            }
        } finally {
            if (manualStop || engineGeneration.get() != myGen) {
                try {
                    process.destroyForcibly()
                } catch (_: Exception) {
                }
            } else {
                val exitCode = try {
                    process.waitFor()
                } catch (e: Exception) {
                    -1
                }
                Log.d("EngineService", "EngineService: process exited code=$exitCode (gen=$myGen)")
                uiHandler.post {
                    onEngineTerminated(exitCode, myGen)
                }
            }
        }
    }

    private val boneLock = Any()
    private val currentBones = mutableMapOf<String, MutableMap<Int, PointF>>()

    private fun parseAndDisplay(line: String, myGen: Long) {
        if (line.isBlank()) return
        if (engineGeneration.get() != myGen) return

        // Abaikan semua baris diagnostik engine ([TEAM_DBG], [BONE_ALT], [UMA_DICT], [BONE_SCAN], dll.)
        val ignoredPrefixes = arrayOf("DBG|", "CAND|", "CTRL|", "CONST", "CHG-")
        if (line.startsWith("[") || ignoredPrefixes.any { line.startsWith(it) }) return

        // Baris BONE|Nama|Index|X|Y
        if (line.startsWith("BONE|")) {
            waitingStreak = 0
            handleBoneLine(line)
            return
        }
        // Batch 2: baris multi-target ENEMY|Nama|HP|HeadX|HeadY|FootX|FootY|Jarak
        if (line.startsWith("ENEMY|")) {
            waitingStreak = 0
            handleEnemyLine(line)
            return
        }
        // Penanda akhir tick dari engine: kirim snapshot musuh ke view lalu bersihkan list
        if (line.startsWith("FRAME_END")) {
            dispatchEnemies(myGen)
            return
        }
        // Radius FOV silent aim dari engine (basis 1920x1080) buat buletan di overlay
        if (line.startsWith("FOV|")) {
            val radius = line.removePrefix("FOV|").trim().toFloatOrNull()
            if (radius != null) {
                uiHandler.post {
                    if (engineGeneration.get() == myGen && ::espOverlayView.isInitialized) {
                        espOverlayView.setFovRadius(radius)
                    }
                }
            }
            return
        }

        val fields = line.split("|")
        if (fields.size < 6) {
            Log.w("EngineData", "Ignoring non-data engine line (${fields.size} fields): '$line'")
            return
        }

        val rawName = fields[0].trim()
        val hpStr = fields[1].trim()
        val sxStr = fields[2].trim()
        val syStr = fields[3].trim()
        val zStr = fields[4].trim()
        val distStr = fields[5].trim()

        if (rawName == "WAITING" || rawName.startsWith("WAITING")) {
            waitingStreak++
            if (waitingStreak >= 3) {
                uiHandler.post {
                    if (engineGeneration.get() == myGen) clearTargetDisplay("WAITING", 0xFFFFD54F.toInt())
                }
                logDebugThrottled("state=WAITING")
            }
            return
        }
        waitingStreak = 0

        val sanitizedName = rawName.replace(Regex("[\\p{C}]"), "").take(32)
        val displayName = if (sanitizedName.isEmpty()) "UNKNOWN" else sanitizedName
        val hpInt = hpStr.toIntOrNull()
        val distVal = distStr.toFloatOrNull()

        hasValidAimThisTick = true
        // Mutasi TextView wajib main thread; parsing sisanya tetap di reader thread.
        uiHandler.post {
            if (engineGeneration.get() != myGen) return@post
            tvTargetName.text = displayName
            tvTargetHp.text = hpInt?.toString() ?: if (hpStr.isNotEmpty()) hpStr else "-"
            tvTargetDist.text = if (distVal != null) String.format(Locale.US, "%.1fm", distVal) else if (distStr.isNotEmpty() && distStr != "0.00") "${distStr}m" else "-"

            if (sxStr == "NO_CAM" || syStr == "NO_CAM") {
                tvTargetXY.text = "NO_CAM"
                updateDataState("NO_CAM", 0xFFFFB74D.toInt())
                if (::espOverlayView.isInitialized) {
                    espOverlayView.clearAimTarget()
                }
            } else {
                val sx = sxStr.toFloatOrNull()
                val sy = syStr.toFloatOrNull()
                if (sx != null && sy != null && sx >= 0f && sy >= 0f) {
                    tvTargetXY.text = String.format(Locale.US, "%.1f, %.1f", sx, sy)
                    updateDataState("VALID", 0xFF4CAF50.toInt())

                    if (isAimLineEnabled && ::espOverlayView.isInitialized) {
                        espOverlayView.updateAimTarget(sx, sy, true)
                    } else if (::espOverlayView.isInitialized) {
                        espOverlayView.clearAimTarget()
                    }
                } else {
                    tvTargetXY.text = "-"
                    updateDataState("VALID", 0xFF4CAF50.toInt())
                    if (::espOverlayView.isInitialized) {
                        espOverlayView.clearAimTarget()
                    }
                }
            }
        }
        logDebugThrottled("name=$displayName hp=$hpStr sx=$sxStr sy=$syStr z=$zStr dist=$distStr")
    }

    private fun handleBoneLine(line: String) {
        val f = line.split("|")
        // BONE|Nama|Index|X|Y
        if (f.size < 5) return
        val name = f[1].trim()
        val index = f[2].trim().toIntOrNull() ?: return
        val x = f[3].trim().toFloatOrNull() ?: return
        val y = f[4].trim().toFloatOrNull() ?: return

        synchronized(boneLock) {
            currentBones.getOrPut(name) { mutableMapOf() }[index] = PointF(x, y)
        }
    }

    private fun handleEnemyLine(line: String) {
        val f = line.split("|")
        // ENEMY|Nama|HP|HeadX|HeadY|FootX|FootY|Jarak
        if (f.size < 7) return
        val name = f[1].trim()
        val hp = f[2].trim().toIntOrNull() ?: 0
        val headX = f[3].trim().toFloatOrNull() ?: return
        val headY = f[4].trim().toFloatOrNull() ?: return
        val footX = f[5].trim().toFloatOrNull() ?: return
        val footY = f[6].trim().toFloatOrNull() ?: return
        val dist = if (f.size >= 8) f[7].trim().toFloatOrNull() ?: 0f else 0f

        synchronized(enemyLock) {
            currentEnemies.add(EnemyData(name, hp, headX, headY, footX, footY, dist))
        }
    }

    private fun dispatchEnemies(myGen: Long) {
        // Snapshot + clear di reader thread (parse sudah di sini); update view di-post ke main.
        val snapshot = synchronized(enemyLock) {
            val s = currentEnemies.toList()
            currentEnemies.clear()
            s
        }
        val bonesSnapshot = synchronized(boneLock) {
            val b = currentBones.mapValues { it.value.toMap() }
            currentBones.clear()
            b
        }
        if (snapshot.isEmpty()) {
            // Beberapa tick kosong berturut-turut baru hapus garis (anti-kedip)
            emptyFrameStreak++
        } else {
            emptyFrameStreak = 0
            waitingStreak = 0
        }
        // Info panel pakai musuh terdekat yang dikirim frame ini
        val first = snapshot.minByOrNull { it.dist }
        val hadValidAim = hasValidAimThisTick
        val emptyStreakNow = emptyFrameStreak
        uiHandler.post {
            if (engineGeneration.get() != myGen) return@post
            if (snapshot.isEmpty()) {
                if (emptyStreakNow >= 3 && ::espOverlayView.isInitialized) {
                    espOverlayView.updateEnemies(emptyList(), isEspLineEnabled)
                    espOverlayView.updateBones(emptyMap())
                }
            } else if (::espOverlayView.isInitialized) {
                espOverlayView.updateEnemies(snapshot, isEspLineEnabled)
                espOverlayView.updateBones(bonesSnapshot)
            }
            if (first != null) {
                if (::tvTargetName.isInitialized) {
                    tvTargetName.text = first.name
                    tvTargetHp.text = first.hp.toString()
                    tvTargetXY.text = String.format(Locale.US, "H:%.1f, %.1f", first.headX, first.headY)
                    tvTargetDist.text = String.format(Locale.US, "%.1fm", first.dist)
                }
                updateDataState("ENEMY x${snapshot.size}", 0xFF4CAF50.toInt())
            } else if (!hadValidAim && emptyStreakNow >= 3) {
                updateDataState("WAITING", 0xFFFFD54F.toInt())
            }
        }
        hasValidAimThisTick = false
    }

    private fun logDebugThrottled(snapshot: String) {
        val now = SystemClock.elapsedRealtime()
        if (snapshot != lastDebugSnapshot || now - lastDebugLogMs >= 500L) {
            lastDebugSnapshot = snapshot
            lastDebugLogMs = now
            Log.d("EngineDebug", snapshot)
        }
    }

    private fun clearTargetDisplay(stateLabel: String = "WAITING", stateColor: Int = 0xFFFFD54F.toInt()) {
        waitingStreak = 0
        emptyFrameStreak = 0
        hasValidAimThisTick = false
        synchronized(enemyLock) { currentEnemies.clear() }
        synchronized(boneLock) { currentBones.clear() }
        if (::tvTargetName.isInitialized) {
            tvTargetName.text = "-"
            tvTargetHp.text = "-"
            tvTargetXY.text = "-"
            tvTargetDist.text = "-"
            updateDataState(stateLabel, stateColor)
        }
        if (::espOverlayView.isInitialized) {
            espOverlayView.clearTarget()
        }
    }

    private fun updateDataState(label: String, color: Int) {
        if (::tvDataState.isInitialized) {
            tvDataState.text = label
            tvDataState.setTextColor(color)
        }
    }

    private fun onEngineTerminated(exitCode: Int, myGen: Long) {
        if (myGen != engineGeneration.get()) return
        uiHandler.post {
            removeEspOverlayView()
        }
        if (manualStop) {
            updateEngineStatus("STOPPED", 0xFFAAAAAA.toInt())
            clearTargetDisplay("STOPPED", 0xFFAAAAAA.toInt())
        } else {
            Log.e("EngineService", "Engine process terminated unexpectedly with code $exitCode")
            isEngineRunning.set(false)
            updateEngineStatus("ERROR (exit=$exitCode)", 0xFFFF5252.toInt())
            clearTargetDisplay("ERROR", 0xFFFF5252.toInt())
            uncheckEngineSwitch()
        }
    }

    private fun stopEngine() {
        val wasRunning = isEngineRunning.getAndSet(false)
        val proc = engineProcess
        engineProcess = null

        if (!wasRunning && proc == null) return

        manualStop = true
        engineGeneration.incrementAndGet()

        try {
            proc?.destroyForcibly()
        } catch (e: Exception) {
            e.printStackTrace()
        }

        ensureControlExecutor().execute {
            try {
                // Bunuh binary native di dalam shell su dulu (proc.destroy() hanya menghentikan shell-nya)
                val killCmd = engineKillShellCmd()
                val killProc = ProcessBuilder("su", "-c", killCmd).start()
                killProc.waitFor()
            } catch (e: Exception) {
                e.printStackTrace()
            }
            if (proc != null) {
                try {
                    if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
                        if (!proc.waitFor(1000, TimeUnit.MILLISECONDS)) {
                            proc.destroyForcibly()
                        }
                    } else {
                        proc.destroy()
                    }
                } catch (e: Exception) {
                    e.printStackTrace()
                }
            }
            Log.d("EngineService", "EngineService: stopped")
        }

        uiHandler.post {
            removeEspOverlayView()
            updateEngineStatus("STOPPED", 0xFFAAAAAA.toInt())
            clearTargetDisplay("IDLE", 0xFFAAAAAA.toInt())
        }
    }

    private fun uncheckEngineSwitch() {
        if (!isDestroying && ::switchEngine.isInitialized) {
            switchEngine.setOnCheckedChangeListener(null)
            switchEngine.isChecked = false
            setupEngineSwitchListener()
        }
    }

    private fun updateEngineStatus(statusText: String, color: Int) {
        if (::tvEngineStatus.isInitialized) {
            tvEngineStatus.text = "Engine: $statusText"
            tvEngineStatus.setTextColor(color)
        }
    }

    private fun getProcessPid(proc: Process): String {
        return try {
            val field = proc.javaClass.getDeclaredField("pid")
            field.isAccessible = true
            val pidVal = field.get(proc)
            pidVal?.toString() ?: "unknown"
        } catch (e: Exception) {
            "unknown"
        }
    }

    private fun setupDragAndClick(
        targetTouchView: View,
        params: WindowManager.LayoutParams,
        isHeader: Boolean = false,
        onClickAction: () -> Unit
    ) {
        try {
            targetTouchView.setOnTouchListener(object : View.OnTouchListener {
                private var initialX = 0
                private var initialY = 0
                private var initialTouchX = 0f
                private var initialTouchY = 0f
                private var isDragging = false

                override fun onTouch(v: View, event: MotionEvent): Boolean {
                    when (event.action) {
                        MotionEvent.ACTION_DOWN -> {
                            initialX = params.x
                            initialY = params.y
                            initialTouchX = event.rawX
                            initialTouchY = event.rawY
                            isDragging = false
                            return true
                        }
                        MotionEvent.ACTION_MOVE -> {
                            val dx = (event.rawX - initialTouchX).toInt()
                            val dy = (event.rawY - initialTouchY).toInt()

                            if (hypot(dx.toDouble(), dy.toDouble()) > touchSlop) {
                                isDragging = true
                            }

                            if (isDragging) {
                                params.x = initialX + dx
                                params.y = initialY + dy
                                val targetView = if (isPanelOpen) panelView else bubbleView
                                try {
                                    if (targetView.parent != null) {
                                        windowManager.updateViewLayout(targetView, params)
                                    }
                                } catch (e: Exception) {
                                    e.printStackTrace()
                                }
                            }
                            return true
                        }
                        MotionEvent.ACTION_UP -> {
                            if (!isDragging) {
                                if (!isHeader) {
                                    v.performClick()
                                }
                                onClickAction()
                            }
                            return true
                        }
                    }
                    return false
                }
            })
        } catch (e: Exception) {
            e.printStackTrace()
        }
    }

    private fun showBubble() {
        isPanelOpen = false
        try {
            if (panelView.parent != null) {
                windowManager.removeView(panelView)
            }
        } catch (e: Exception) {
            e.printStackTrace()
        }

        try {
            if (bubbleView.parent == null) {
                windowManager.addView(bubbleView, bubbleParams)
            } else {
                windowManager.updateViewLayout(bubbleView, bubbleParams)
            }
        } catch (e: Exception) {
            e.printStackTrace()
        }
    }

    private fun openPanel() {
        isPanelOpen = true
        panelParams.x = bubbleParams.x
        panelParams.y = bubbleParams.y

        switchEngine = panelView.findViewById(R.id.switchEnableEngine)
        switchAimLine = panelView.findViewById(R.id.switchAimLine)
        switchEspLine = panelView.findViewById(R.id.switchEspLine)
        switchEspBox = panelView.findViewById(R.id.switchEspBox)
        switchEspHealth = panelView.findViewById(R.id.switchEspHealth)
        switchEspName = panelView.findViewById(R.id.switchEspName)
        switchEspSkeleton = panelView.findViewById(R.id.switchEspSkeleton)

        try {
            if (bubbleView.parent != null) {
                windowManager.removeView(bubbleView)
            }
        } catch (e: Exception) {
            e.printStackTrace()
        }

        try {
            if (panelView.parent == null) {
                windowManager.addView(panelView, panelParams)
            } else {
                windowManager.updateViewLayout(panelView, panelParams)
            }
        } catch (e: Exception) {
            e.printStackTrace()
        }
    }

    private fun closePanel() {
        isPanelOpen = false
        bubbleParams.x = panelParams.x
        bubbleParams.y = panelParams.y

        try {
            if (panelView.parent != null) {
                windowManager.removeView(panelView)
            }
        } catch (e: Exception) {
            e.printStackTrace()
        }

        try {
            if (bubbleView.parent == null) {
                windowManager.addView(bubbleView, bubbleParams)
            } else {
                windowManager.updateViewLayout(bubbleView, bubbleParams)
            }
        } catch (e: Exception) {
            e.printStackTrace()
        }
    }

    private fun notifyStatusChange() {
        val intent = Intent(ACTION_STATUS_CHANGE)
        sendBroadcast(intent)
    }

    override fun onDestroy() {
        isDestroying = true
        isRunning = false
        try { unregisterReceiver(streamModeReceiver) } catch (e: Exception) { e.printStackTrace() }
        notifyStatusChange()

        if (::switchEngine.isInitialized) {
            switchEngine.setOnCheckedChangeListener(null)
        }

        stopEngine()

        try {
            controlExecutor?.shutdownNow()
            controlExecutor?.awaitTermination(500, TimeUnit.MILLISECONDS)
        } catch (e: Exception) {
            e.printStackTrace()
        }

        uiHandler.removeCallbacksAndMessages(null)

        super.onDestroy()

        removeEspOverlayView()

        try {
            if (bubbleView.parent != null) {
                windowManager.removeView(bubbleView)
            }
        } catch (e: Exception) {
            e.printStackTrace()
        }

        try {
            if (panelView.parent != null) {
                windowManager.removeView(panelView)
            }
        } catch (e: Exception) {
            e.printStackTrace()
        }
    }
}