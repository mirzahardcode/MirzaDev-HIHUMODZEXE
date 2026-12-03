package com.mirzadev.hihumodz

import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.Service
import android.content.Intent
import android.content.pm.ServiceInfo
import android.graphics.PixelFormat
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
import android.widget.TextView
import android.widget.Toast
import androidx.appcompat.widget.SwitchCompat
import androidx.core.app.NotificationCompat
import java.io.BufferedReader
import java.io.File
import java.io.InputStreamReader
import java.util.Locale
import java.util.zip.ZipFile
import java.util.concurrent.ExecutorService
import java.util.concurrent.Executors
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicBoolean
import kotlin.math.hypot

class OverlayService : Service() {

    companion object {
        const val CHANNEL_ID = "overlay_channel"
        const val NOTIFICATION_ID = 1001
        const val ACTION_STATUS_CHANGE = "com.mirzadev.hihumodz.OVERLAY_STATUS_CHANGED"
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
    private val isEngineRunning = AtomicBoolean(false)
    private var readExecutor: ExecutorService? = null
    private var manualStop = false
    private var isDestroying = false
    private var lastDebugLogMs = 0L
    private var lastDebugSnapshot = ""
    private var targetPackageName: String = "com.dts.freefiremax"

    private val uiHandler = Handler(Looper.getMainLooper())

    // Active ESP Line Switch State
    var enableLine = true
        private set

    // Panel UI View References
    private lateinit var tvEngineStatus: TextView
    private lateinit var tvDataState: TextView
    private lateinit var tvTargetName: TextView
    private lateinit var tvTargetHp: TextView
    private lateinit var tvTargetXY: TextView
    private lateinit var tvTargetDist: TextView
    private lateinit var switchEngine: SwitchCompat
    private lateinit var switchLine: SwitchCompat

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
        val btnClose = panelView.findViewById<TextView>(R.id.btnClosePanel)

        tvEngineStatus = panelView.findViewById(R.id.tvEngineStatus)
        tvDataState = panelView.findViewById(R.id.tvDataState)
        tvTargetName = panelView.findViewById(R.id.tvTargetName)
        tvTargetHp = panelView.findViewById(R.id.tvTargetHp)
        tvTargetXY = panelView.findViewById(R.id.tvTargetXY)
        tvTargetDist = panelView.findViewById(R.id.tvTargetDist)

        switchEngine = panelView.findViewById(R.id.switchEnableEngine)
        switchLine = panelView.findViewById(R.id.switchEspLine)

        clearTargetDisplay("IDLE", 0xFFAAAAAA.toInt())

        setupDragAndClick(headerView, panelParams, isHeader = true) {}

        btnClose.setOnClickListener {
            closePanel()
        }

        setupEngineSwitchListener()

        enableLine = switchLine.isChecked
        switchLine.setOnCheckedChangeListener { _, isChecked ->
            enableLine = isChecked
            logToggles()
            if (!isChecked && ::espOverlayView.isInitialized) {
                espOverlayView.clearTarget()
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
            "engine=${switchEngine.isChecked}, line=$enableLine"
        )
    }

    private fun detectRunningGamePackage(): String {
        val candidates = listOf(
            targetPackageName,
            "com.dts.freefiremax",
            "com.dts.freefireth",
            "com.mirzadev.gameil2cpp"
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

    private fun startEngine() {
        if (isEngineRunning.get()) return

        updateEngineStatus("STARTING...", 0xFFFFC107.toInt())
        updateDataState("STARTING", 0xFFFFC107.toInt())

        if (readExecutor == null || readExecutor!!.isShutdown) {
            readExecutor = Executors.newSingleThreadExecutor { r ->
                Thread(r, "engine-reader").also { it.isDaemon = true }
            }
        }

        readExecutor?.execute {
            Log.d("EngineService", "EngineService: extracting & spawning native engine...")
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

                val copyCmd = "pkill -9 hihu_engine; cp -f ${appEngineFile.absolutePath} /data/local/tmp/hihu_engine && chmod 755 /data/local/tmp/hihu_engine"
                val cpProc = ProcessBuilder("su", "-c", copyCmd).start()
                val cpExit = cpProc.waitFor()
                Log.d("EngineService", "EngineService: root copy & chmod exit code=$cpExit")

                val enginePath = "/data/local/tmp/hihu_engine"
                val testProc = ProcessBuilder("su", "-c", "test -x $enginePath").start()
                val testExit = testProc.waitFor()
                if (testExit != 0) {
                    Log.e("EngineService", "Root denied or $enginePath missing/not executable (exit=$testExit)")
                    uiHandler.post {
                        updateEngineStatus("ERROR (Binary missing)", 0xFFFF5252.toInt())
                        updateDataState("ERROR", 0xFFFF5252.toInt())
                        Toast.makeText(
                            this@OverlayService,
                            "Gagal mengekstrak atau mengeksekusi engine native dari APK",
                            Toast.LENGTH_LONG
                        ).show()
                        uncheckEngineSwitch()
                    }
                    return@execute
                }

                val targetPkg = detectRunningGamePackage()
                val pb = ProcessBuilder("su", "-c", "$enginePath $targetPkg")
                pb.redirectErrorStream(true)
                val proc = pb.start()
                engineProcess = proc
                isEngineRunning.set(true)
                manualStop = false

                val pidString = getProcessPid(proc)
                Log.d("EngineService", "EngineService: process started PID=$pidString cmd='$enginePath $targetPkg'")

                uiHandler.post {
                    updateEngineStatus("RUNNING", 0xFF4CAF50.toInt())
                    clearTargetDisplay("WAITING", 0xFFFFD54F.toInt())
                    addEspOverlayView()
                }

                runReadLoop(proc)
            } catch (e: Exception) {
                Log.e("EngineService", "EngineService: start failed", e)
                isEngineRunning.set(false)
                uiHandler.post {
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

    private fun runReadLoop(process: Process) {
        try {
            val reader = BufferedReader(InputStreamReader(process.inputStream, Charsets.UTF_8))
            Log.d("EngineService", "EngineService: starting stdout read loop...")
            while (isEngineRunning.get()) {
                val line = reader.readLine()
                if (line == null) {
                    Log.w("EngineService", "EngineService: EOF reached on stdout")
                    break
                }
                Log.d("EngineData", "RAW STDOUT: $line")
                uiHandler.post {
                    parseAndDisplay(line)
                }
            }
        } catch (e: Exception) {
            if (!manualStop) {
                Log.e("EngineService", "EngineService: read error", e)
            }
        } finally {
            val exitCode = try {
                process.waitFor()
            } catch (e: Exception) {
                -1
            }
            Log.d("EngineService", "EngineService: process exited code=$exitCode")
            uiHandler.post {
                onEngineTerminated(exitCode)
            }
        }
    }

    private fun parseAndDisplay(line: String) {
        if (line.isBlank()) {
            clearTargetDisplay("WAITING", 0xFFFFD54F.toInt())
            return
        }

        val fields = line.split("|")
        if (fields.size < 6) {
            Log.w("EngineData", "Invalid engine line fields size: ${fields.size} | raw='$line'")
            clearTargetDisplay("WAITING", 0xFFFFD54F.toInt())
            return
        }

        val rawName = fields[0].trim()
        val hpStr = fields[1].trim()
        val sxStr = fields[2].trim()
        val syStr = fields[3].trim()
        val zStr = fields[4].trim()
        val distStr = fields[5].trim()

        if (rawName == "WAITING" || rawName.startsWith("WAITING")) {
            clearTargetDisplay("WAITING", 0xFFFFD54F.toInt())
            logDebugThrottled("state=WAITING")
            return
        }

        val sanitizedName = rawName.replace(Regex("[\\p{C}]"), "").take(32)
        val displayName = if (sanitizedName.isEmpty()) "UNKNOWN" else sanitizedName
        val hpInt = hpStr.toIntOrNull()
        val distVal = distStr.toFloatOrNull()

        tvTargetName.text = displayName
        tvTargetHp.text = hpInt?.toString() ?: if (hpStr.isNotEmpty()) hpStr else "-"
        tvTargetDist.text = if (distVal != null) String.format(Locale.US, "%.1fm", distVal) else if (distStr.isNotEmpty() && distStr != "0.00") "${distStr}m" else "-"

        if (sxStr == "NO_CAM" || syStr == "NO_CAM") {
            tvTargetXY.text = "NO_CAM"
            updateDataState("NO_CAM", 0xFFFFB74D.toInt())
            if (::espOverlayView.isInitialized) {
                espOverlayView.clearTarget()
            }
        } else {
            val sx = sxStr.toFloatOrNull()
            val sy = syStr.toFloatOrNull()
            if (sx != null && sy != null && sx >= 0f && sy >= 0f) {
                tvTargetXY.text = String.format(Locale.US, "%.1f, %.1f", sx, sy)
                updateDataState("VALID", 0xFF4CAF50.toInt())

                if (enableLine && ::espOverlayView.isInitialized) {
                    espOverlayView.updateTarget(sx, sy, true)
                } else if (::espOverlayView.isInitialized) {
                    espOverlayView.clearTarget()
                }
            } else {
                tvTargetXY.text = "-"
                updateDataState("VALID", 0xFF4CAF50.toInt())
                if (::espOverlayView.isInitialized) {
                    espOverlayView.clearTarget()
                }
            }
        }

        Log.d(
            "EngineData",
            "PARSED TARGET -> Name: $displayName | HP: ${tvTargetHp.text} | XY: ${tvTargetXY.text} | Dist: ${tvTargetDist.text}"
        )
        logDebugThrottled("name=$displayName hp=$hpStr sx=$sxStr sy=$syStr z=$zStr dist=$distStr")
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

    private fun onEngineTerminated(exitCode: Int) {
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
        if (!isEngineRunning.get()) return

        manualStop = true
        isEngineRunning.set(false)

        val proc = engineProcess
        engineProcess = null

        readExecutor?.execute {
            if (proc != null) {
                try {
                    proc.destroy()
                    if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
                        if (!proc.waitFor(1500, TimeUnit.MILLISECONDS)) {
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
        switchLine = panelView.findViewById(R.id.switchEspLine)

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
        notifyStatusChange()

        if (::switchEngine.isInitialized) {
            switchEngine.setOnCheckedChangeListener(null)
        }

        stopEngine()

        try {
            readExecutor?.shutdownNow()
            readExecutor?.awaitTermination(500, TimeUnit.MILLISECONDS)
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