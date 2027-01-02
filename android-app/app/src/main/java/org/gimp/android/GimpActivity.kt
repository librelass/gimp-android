package org.gimp.android

import android.content.ClipData
import android.content.ClipboardManager
import android.content.Context
import android.content.Intent
import android.content.pm.ActivityInfo
import android.graphics.Color
import android.graphics.Typeface
import android.graphics.drawable.GradientDrawable
import android.net.Uri
import android.os.Build
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.os.SystemClock
import android.util.Log
import android.view.Gravity
import android.view.KeyEvent
import android.view.View
import android.view.WindowManager
import android.view.inputmethod.InputMethodManager
import android.widget.Button
import android.widget.FrameLayout
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.TextView
import android.widget.Toast
import androidx.activity.OnBackPressedCallback
import androidx.activity.result.contract.ActivityResultContracts
import androidx.appcompat.app.AlertDialog
import androidx.appcompat.app.AppCompatActivity
import androidx.core.content.FileProvider
import androidx.core.view.ViewCompat
import androidx.core.view.WindowCompat
import androidx.core.view.WindowInsetsCompat
import androidx.core.view.WindowInsetsControllerCompat
import java.io.File
import java.util.concurrent.Executors

class GimpActivity : AppCompatActivity() {

    companion object {
        private const val TAG = "GimpActivity"
    }

    private lateinit var surfaceView: GimpSurfaceView
    private lateinit var quickBar: GimpToolbarOverlay
    private lateinit var tabletPrefs: GimpTabletPrefs
    private lateinit var statusContainer: LinearLayout
    private lateinit var statusTitle: TextView
    private lateinit var statusLogView: TextView
    private lateinit var statusLogScroll: ScrollView
    private lateinit var statusButtonRow: LinearLayout
    private lateinit var workspaceDir: File
    private val ioExecutor = Executors.newSingleThreadExecutor()
    private val uiHandler = Handler(Looper.getMainLooper())
    private var compositorInitialized = false
    private var pendingOpenPath: String? = null
    private var pendingExportFile: File? = null
    private var lastSyncedClipboard: String? = null
    private var launchStartedAtMs = 0L

    private val statusPoller = object : Runnable {
        override fun run() {
            if (!compositorInitialized || isFinishing) return
            val running = GimpNativeBridge.nativeIsClientRunning()
            val exited = GimpNativeBridge.nativeHasClientExited()
            val exitCode = GimpNativeBridge.nativeLastClientExitCode()
            val hasFrame = GimpNativeBridge.nativeHasWaylandFrame()

            if (!running && exited) {
                if (exitCode == 0) {
                    // User chose File -> Quit cleanly inside GIMP: close the Android app smoothly!
                    finishAndRemoveTask()
                    return
                }
                // Unexpected exit / crash: show logs with Restart, Copy Logs, and Close buttons
                statusTitle.text = if (hasFrame) {
                    "GIMP stopped unexpectedly (code $exitCode)"
                } else {
                    "GIMP stopped before opening a window"
                }
                statusLogView.text = GimpNativeBridge.nativeGetDiagnosticLogs()
                statusLogScroll.post { statusLogScroll.fullScroll(View.FOCUS_DOWN) }
                statusButtonRow.visibility = View.VISIBLE
                statusContainer.visibility = View.VISIBLE
                return
            }

            if (hasFrame) {
                statusContainer.visibility = View.GONE
                val outgoingClip = GimpNativeBridge.nativePopOutgoingClipboardText()
                if (!outgoingClip.isNullOrEmpty() && outgoingClip != lastSyncedClipboard) {
                    lastSyncedClipboard = outgoingClip
                    try {
                        val cm = getSystemService(Context.CLIPBOARD_SERVICE) as ClipboardManager
                        cm.setPrimaryClip(ClipData.newPlainText("GIMP", outgoingClip))
                    } catch (_: Exception) {
                    }
                }
                // Keep watching lightly so File -> Quit cleanly closes the Android activity
                uiHandler.postDelayed(this, 500L)
                return
            }

            val logs = GimpNativeBridge.nativeGetDiagnosticLogs()
            val elapsedSec = ((System.currentTimeMillis() - launchStartedAtMs) / 1000L).coerceAtLeast(0L)
            statusTitle.text = "Starting GIMP 3.2.8... (${elapsedSec}s)"
            statusLogView.text = logs
            statusLogScroll.post { statusLogScroll.fullScroll(View.FOCUS_DOWN) }
            statusButtonRow.visibility = if (elapsedSec >= 10L) View.VISIBLE else View.GONE
            statusContainer.visibility = View.VISIBLE

            uiHandler.postDelayed(this, 500L)
        }
    }

    private val openDocumentLauncher = registerForActivityResult(
        ActivityResultContracts.OpenDocument()
    ) { uri: Uri? ->
        if (uri != null) {
            ioExecutor.execute {
                val imported = GimpSafBridge.importUriToWorkspace(this, uri, workspaceDir)
                if (imported != null) {
                    val openedDirectly = GimpNativeBridge.nativeOpenFileInClient(imported.absolutePath)
                    runOnUiThread {
                        val msg = if (openedDirectly) {
                            "Opening ${imported.name} in GIMP"
                        } else {
                            "Imported ${imported.name} to workspace/ (use File -> Open)"
                        }
                        Toast.makeText(this, msg, Toast.LENGTH_SHORT).show()
                    }
                } else {
                    runOnUiThread {
                        Toast.makeText(this, "Could not import selected file", Toast.LENGTH_SHORT).show()
                    }
                }
            }
        }
    }

    private val exportDocumentLauncher = registerForActivityResult(
        ActivityResultContracts.CreateDocument("*/*")
    ) { uri: Uri? ->
        val sourceFile = pendingExportFile
        pendingExportFile = null
        if (uri != null) {
            ioExecutor.execute {
                val target = sourceFile ?: GimpSafBridge.findLatestWorkspaceFile(workspaceDir)
                val ok = target != null && GimpSafBridge.exportFileToUri(this, target, uri)
                runOnUiThread {
                    if (ok) {
                        Toast.makeText(this, "Exported ${target!!.name}", Toast.LENGTH_SHORT).show()
                    } else {
                        Toast.makeText(
                            this,
                            "Save or export your image inside GIMP to workspace/ first",
                            Toast.LENGTH_LONG
                        ).show()
                    }
                }
            }
        }
    }

    private fun showExportFilePicker() {
        val files = GimpSafBridge.listWorkspaceFiles(workspaceDir)
        if (files.isEmpty()) {
            Toast.makeText(
                this,
                "Save or export your image inside GIMP to workspace/ first",
                Toast.LENGTH_LONG
            ).show()
            return
        }
        if (files.size == 1) {
            pendingExportFile = files[0]
            exportDocumentLauncher.launch(files[0].name)
            return
        }
        val labels = files.map { file ->
            "${file.name} (${GimpSafBridge.formatFileSize(file.length())})"
        }.toTypedArray()
        AlertDialog.Builder(this)
            .setTitle("Export file from workspace")
            .setItems(labels) { _, which ->
                val chosen = files[which]
                pendingExportFile = chosen
                exportDocumentLauncher.launch(chosen.name)
            }
            .setNegativeButton("Cancel", null)
            .show()
    }

    private fun showShareFilePicker() {
        val files = GimpSafBridge.listWorkspaceFiles(workspaceDir)
        if (files.isEmpty()) {
            Toast.makeText(
                this,
                "Save or export your image inside GIMP to workspace/ first",
                Toast.LENGTH_LONG
            ).show()
            return
        }
        if (files.size == 1) {
            shareWorkspaceFile(files[0])
            return
        }
        val labels = files.map { file ->
            "${file.name} (${GimpSafBridge.formatFileSize(file.length())})"
        }.toTypedArray()
        AlertDialog.Builder(this)
            .setTitle("Share file from workspace")
            .setItems(labels) { _, which ->
                shareWorkspaceFile(files[which])
            }
            .setNegativeButton("Cancel", null)
            .show()
    }

    private fun shareWorkspaceFile(file: File) {
        try {
            val uri = FileProvider.getUriForFile(this, "${packageName}.fileprovider", file)
            val mime = GimpSafBridge.guessMimeType(file.name)
            val intent = Intent(Intent.ACTION_SEND).apply {
                type = mime
                putExtra(Intent.EXTRA_STREAM, uri)
                addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
            }
            startActivity(Intent.createChooser(intent, "Share ${file.name}"))
        } catch (e: Exception) {
            Log.e(TAG, "Failed to share ${file.name}", e)
            Toast.makeText(this, "Could not share ${file.name}", Toast.LENGTH_SHORT).show()
        }
    }

    private fun applyTabletPrefs() {
        surfaceView.applyPrefs(tabletPrefs)
        if (::quickBar.isInitialized) {
            quickBar.syncStylusOnlyState(tabletPrefs.stylusOnlyMode)
        }
        if (tabletPrefs.keepScreenAwake) {
            window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        } else {
            window.clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        }
        val desiredOrient = when (tabletPrefs.orientationMode) {
            GimpTabletPrefs.ORIENT_AUTO -> ActivityInfo.SCREEN_ORIENTATION_FULL_USER
            GimpTabletPrefs.ORIENT_PORTRAIT -> ActivityInfo.SCREEN_ORIENTATION_SENSOR_PORTRAIT
            else -> ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE
        }
        if (requestedOrientation != desiredOrient) {
            requestedOrientation = desiredOrient
        }
    }

    private fun openTabletSettings() {
        val gimpConfigDir = File(filesDir, "config/GIMP/3.0")
        GimpSettingsDialog.show(
            context = this,
            prefs = tabletPrefs,
            onSettingsChanged = { applyTabletPrefs() },
            onResetWorkspaceLayout = {
                File(gimpConfigDir, "sessionrc").delete()
                File(gimpConfigDir, "dockrc").delete()
                GimpAssetExtractor.writeDefaultTabletSessionRc(gimpConfigDir, force = true)
            },
            onReindexPlugins = {
                File(gimpConfigDir, "pluginrc").delete()
            }
        )
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        tabletPrefs = GimpTabletPrefs(this)
        enableImmersiveMode()

        workspaceDir = File(filesDir, "workspace").apply { mkdirs() }

        val root = FrameLayout(this).apply {
            setBackgroundColor(Color.parseColor("#1E1E1E"))
        }

        surfaceView = GimpSurfaceView(this)
        root.addView(
            surfaceView,
            FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.MATCH_PARENT,
                FrameLayout.LayoutParams.MATCH_PARENT
            )
        )

        quickBar = GimpToolbarOverlay(
            context = this,
            onOpenFile = { openDocumentLauncher.launch(arrayOf("image/*", "application/octet-stream", "*/*")) },
            onExportFile = { showExportFilePicker() },
            onShareFile = { showShareFilePicker() },
            onOpenSettings = { openTabletSettings() },
            onToggleKeyboard = { toggleSoftKeyboard() },
            onToggleStylusOnly = { enabled ->
                tabletPrefs.stylusOnlyMode = enabled
                surfaceView.stylusOnlyMode = enabled
                Toast.makeText(
                    this,
                    if (enabled) "Stylus-only painting ON" else "Finger + Stylus painting ON",
                    Toast.LENGTH_SHORT
                ).show()
            }
        )
        applyTabletPrefs()
        root.addView(
            quickBar,
            FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.WRAP_CONTENT,
                FrameLayout.LayoutParams.WRAP_CONTENT,
                Gravity.BOTTOM or Gravity.START
            ).apply {
                marginStart = (12 * resources.displayMetrics.density).toInt()
                bottomMargin = (46 * resources.displayMetrics.density).toInt()
            }
        )

        statusContainer = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            background = GradientDrawable().apply {
                setColor(Color.argb(225, 22, 22, 28))
                cornerRadius = 18f
                setStroke(2, Color.parseColor("#444857"))
            }
            setPadding(24, 18, 24, 18)
        }
        statusTitle = TextView(this).apply {
            setTextColor(Color.parseColor("#FFFFFF"))
            textSize = 14f
            setTypeface(Typeface.DEFAULT_BOLD)
            text = "Initializing GIMP 3.2.8 for Android..."
        }
        val density = resources.displayMetrics.density
        statusLogView = TextView(this).apply {
            setTextColor(Color.parseColor("#C8D0DC"))
            textSize = 11f
            typeface = Typeface.MONOSPACE
            setPadding(0, (6 * density).toInt(), 0, (6 * density).toInt())
            text = "Preparing resources..."
        }
        statusLogScroll = ScrollView(this).apply {
            addView(statusLogView)
        }
        statusButtonRow = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            visibility = View.GONE
            val restartBtn = Button(this@GimpActivity).apply {
                text = "Restart GIMP"
                isAllCaps = false
                setOnClickListener {
                    ioExecutor.execute {
                        launchStartedAtMs = System.currentTimeMillis()
                        GimpNativeBridge.nativeLaunchClient(null)
                    }
                    uiHandler.removeCallbacks(statusPoller)
                    uiHandler.postDelayed(statusPoller, 300L)
                }
            }
            val copyBtn = Button(this@GimpActivity).apply {
                text = "Copy Logs"
                isAllCaps = false
                setOnClickListener {
                    val cm = getSystemService(Context.CLIPBOARD_SERVICE) as ClipboardManager
                    cm.setPrimaryClip(ClipData.newPlainText("GIMP Android Logs", statusLogView.text))
                    Toast.makeText(this@GimpActivity, "Diagnostic logs copied", Toast.LENGTH_SHORT).show()
                }
            }
            val closeBtn = Button(this@GimpActivity).apply {
                text = "Close App"
                isAllCaps = false
                setOnClickListener { finishAndRemoveTask() }
            }
            addView(restartBtn)
            addView(copyBtn)
            addView(closeBtn)
        }
        statusContainer.addView(statusTitle)
        statusContainer.addView(
            statusLogScroll,
            LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, (180 * density).toInt())
        )
        statusContainer.addView(statusButtonRow)

        root.addView(
            statusContainer,
            FrameLayout.LayoutParams(
                (560 * density).toInt(),
                FrameLayout.LayoutParams.WRAP_CONTENT,
                Gravity.BOTTOM or Gravity.CENTER_HORIZONTAL
            ).apply { bottomMargin = (18 * density).toInt() }
        )

        setContentView(root)
        onBackPressedDispatcher.addCallback(this, object : OnBackPressedCallback(true) {
            override fun handleOnBackPressed() {
                if (compositorInitialized &&
                    GimpNativeBridge.nativeIsClientRunning() &&
                    GimpNativeBridge.nativeHasWaylandFrame()
                ) {
                    if (GimpNativeBridge.nativeHasOpenPopupOrDialog()) {
                        // Close open menus or modal dialogs first (Escape), just like native Android Back
                        val now = SystemClock.uptimeMillis().toInt()
                        GimpNativeBridge.nativeKeyEvent(KeyEvent.KEYCODE_ESCAPE, true, 0, 0, now)
                        GimpNativeBridge.nativeKeyEvent(KeyEvent.KEYCODE_ESCAPE, false, 0, 0, now + 1)
                    } else {
                        // On main GIMP window: forward Ctrl+Q so GIMP prompts to save unsaved changes or exits cleanly
                        GimpNativeBridge.nativeSendShortcut('q'.code, ctrl = true, shift = false, alt = false)
                    }
                } else {
                    finishAndRemoveTask()
                }
            }
        })
        handleIncomingIntent(intent)
        bootstrapGimpRuntime()
    }

    override fun onNewIntent(intent: Intent) {
        super.onNewIntent(intent)
        handleIncomingIntent(intent)
    }

    private fun handleIncomingIntent(intent: Intent?) {
        if (intent == null) return
        val uri: Uri? = when (intent.action) {
            Intent.ACTION_SEND -> {
                val extraUri = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
                    intent.getParcelableExtra(Intent.EXTRA_STREAM, Uri::class.java)
                } else {
                    @Suppress("DEPRECATION")
                    intent.getParcelableExtra(Intent.EXTRA_STREAM)
                }
                extraUri ?: intent.clipData?.takeIf { it.itemCount > 0 }?.getItemAt(0)?.uri
            }
            else -> intent.data
        }
        if (uri == null) return
        ioExecutor.execute {
            val file = GimpSafBridge.importUriToWorkspace(this, uri, workspaceDir)
            if (file != null) {
                if (compositorInitialized && GimpNativeBridge.nativeIsClientRunning()) {
                    val opened = GimpNativeBridge.nativeOpenFileInClient(file.absolutePath)
                    runOnUiThread {
                        val msg = if (opened) {
                            "Opening ${file.name} in GIMP"
                        } else {
                            "Imported ${file.name} to workspace/"
                        }
                        Toast.makeText(this, msg, Toast.LENGTH_SHORT).show()
                    }
                } else {
                    pendingOpenPath = file.absolutePath
                }
            }
        }
    }

    private fun bootstrapGimpRuntime() {
        ioExecutor.execute {
            try {
                val prefixDir = GimpAssetExtractor.ensureExtracted(this) { msg ->
                    runOnUiThread { statusTitle.text = msg }
                }
                val runtimeDir = File(cacheDir, "r").apply { mkdirs() }
                val ok = GimpNativeBridge.nativeInit(
                    runtimeDir = runtimeDir.absolutePath,
                    nativeLibDir = applicationInfo.nativeLibraryDir,
                    filesDir = prefixDir.absolutePath,
                    cacheDir = cacheDir.absolutePath,
                    workspaceDir = workspaceDir.absolutePath,
                    displayScale = surfaceView.displayScale
                )
                compositorInitialized = ok
                if (!ok) {
                    runOnUiThread {
                        statusTitle.text = "Failed to start native Wayland compositor"
                        statusLogView.text = GimpNativeBridge.nativeGetDiagnosticLogs()
                        statusButtonRow.visibility = View.VISIBLE
                    }
                    return@execute
                }

                syncAndroidClipboardToNative()

                runOnUiThread { statusTitle.text = "Launching GIMP 3.2.8..." }
                launchStartedAtMs = System.currentTimeMillis()
                val launched = GimpNativeBridge.nativeLaunchClient(pendingOpenPath)
                pendingOpenPath = null

                runOnUiThread {
                    if (launched) {
                        uiHandler.removeCallbacks(statusPoller)
                        uiHandler.postDelayed(statusPoller, 400L)
                    } else {
                        statusTitle.text = GimpNativeBridge.nativeGetStatusSummary()
                        statusLogView.text = GimpNativeBridge.nativeGetDiagnosticLogs()
                        statusButtonRow.visibility = View.VISIBLE
                    }
                }
            } catch (t: Throwable) {
                Log.e(TAG, "Bootstrap error", t)
                runOnUiThread {
                    statusTitle.text = "Startup error: ${t.message}"
                    statusLogView.text = Log.getStackTraceString(t)
                    statusButtonRow.visibility = View.VISIBLE
                }
            }
        }
    }

    private fun syncAndroidClipboardToNative() {
        runOnUiThread {
            try {
                val cm = getSystemService(Context.CLIPBOARD_SERVICE) as ClipboardManager
                val clip = cm.primaryClip
                if (clip != null && clip.itemCount > 0) {
                    val txt = clip.getItemAt(0).coerceToText(this)?.toString()
                    if (!txt.isNullOrEmpty() && txt != lastSyncedClipboard) {
                        lastSyncedClipboard = txt
                        GimpNativeBridge.nativeSetClipboardText(txt)
                    }
                }
            } catch (_: Exception) {
            }
        }
    }

    private fun toggleSoftKeyboard() {
        surfaceView.requestFocus()
        val imm = getSystemService(Context.INPUT_METHOD_SERVICE) as InputMethodManager
        val isVisible = ViewCompat.getRootWindowInsets(surfaceView)
            ?.isVisible(WindowInsetsCompat.Type.ime()) == true
        if (isVisible) {
            imm.hideSoftInputFromWindow(surfaceView.windowToken, 0)
        } else {
            imm.showSoftInput(surfaceView, InputMethodManager.SHOW_IMPLICIT)
        }
    }

    private fun enableImmersiveMode() {
        WindowCompat.setDecorFitsSystemWindows(window, false)
        val controller = WindowInsetsControllerCompat(window, window.decorView)
        controller.systemBarsBehavior =
            WindowInsetsControllerCompat.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
        controller.hide(WindowInsetsCompat.Type.systemBars())
    }

    override fun onWindowFocusChanged(hasFocus: Boolean) {
        super.onWindowFocusChanged(hasFocus)
        if (hasFocus) {
            enableImmersiveMode()
            syncAndroidClipboardToNative()
        }
    }

    override fun onPause() {
        super.onPause()
        if (compositorInitialized) {
            GimpNativeBridge.nativeRequestClientSaveAndPause()
        }
    }

    override fun onDestroy() {
        uiHandler.removeCallbacks(statusPoller)
        if (isFinishing && compositorInitialized) {
            GimpNativeBridge.nativeShutdown()
            compositorInitialized = false
        }
        ioExecutor.shutdown()
        super.onDestroy()
    }
}
