package org.gimp.android

import android.content.ClipData
import android.content.ClipboardManager
import android.content.Context
import android.graphics.Color
import android.graphics.Typeface
import android.util.TypedValue
import android.view.View
import android.widget.AdapterView
import android.widget.ArrayAdapter
import android.widget.Button
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.Spinner
import android.widget.TextView
import android.widget.Toast
import androidx.appcompat.app.AlertDialog
import androidx.appcompat.widget.SwitchCompat

/**
 * In-app Tablet Settings dialog for display scale, active stylus, palm rejection,
 * touch gestures, orientation, and workspace recovery.
 */
object GimpSettingsDialog {

    fun show(
        context: Context,
        prefs: GimpTabletPrefs,
        onSettingsChanged: () -> Unit,
        onResetWorkspaceLayout: () -> Unit,
        onReindexPlugins: () -> Unit
    ) {
        fun dp(v: Int): Int = TypedValue.applyDimension(
            TypedValue.COMPLEX_UNIT_DIP, v.toFloat(), context.resources.displayMetrics
        ).toInt()

        val root = LinearLayout(context).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(dp(20), dp(12), dp(20), dp(12))
        }

        fun addSectionHeader(title: String) {
            val tv = TextView(context).apply {
                text = title
                setTextColor(Color.parseColor("#7AB8FF"))
                textSize = 13f
                setTypeface(Typeface.DEFAULT_BOLD)
                setPadding(0, dp(12), 0, dp(4))
            }
            root.addView(tv)
        }

        fun addSwitch(label: String, checked: Boolean, onChanged: (Boolean) -> Unit) {
            val sw = SwitchCompat(context).apply {
                text = label
                isChecked = checked
                setTextColor(Color.WHITE)
                textSize = 14f
                setPadding(0, dp(6), 0, dp(6))
                setOnCheckedChangeListener { _, isChecked ->
                    onChanged(isChecked)
                    onSettingsChanged()
                }
            }
            root.addView(sw)
        }

        fun addSpinner(label: String, options: List<String>, selectedIndex: Int, onSelected: (Int) -> Unit) {
            val row = LinearLayout(context).apply {
                orientation = LinearLayout.VERTICAL
                setPadding(0, dp(6), 0, dp(4))
            }
            val tv = TextView(context).apply {
                text = label
                setTextColor(Color.parseColor("#D8DEE9"))
                textSize = 13f
            }
            val spinner = Spinner(context).apply {
                adapter = ArrayAdapter(context, android.R.layout.simple_spinner_dropdown_item, options)
                setSelection(selectedIndex.coerceIn(0, options.lastIndex), false)
                onItemSelectedListener = object : AdapterView.OnItemSelectedListener {
                    private var initialized = false
                    override fun onItemSelected(parent: AdapterView<*>?, view: View?, pos: Int, id: Long) {
                        if (!initialized) {
                            initialized = true
                            return
                        }
                        onSelected(pos)
                        onSettingsChanged()
                    }
                    override fun onNothingSelected(parent: AdapterView<*>?) {}
                }
            }
            row.addView(tv)
            row.addView(spinner)
            root.addView(row)
        }

        // --- Display & Workspace ---
        addSectionHeader("Display & Workspace")

        val scaleValues = listOf(0f, 1.0f, 1.25f, 1.5f, 1.75f, 2.0f)
        val scaleLabels = listOf(
            "Auto (Recommended)",
            "1.0x (Compact / Desktop)",
            "1.25x (Crisp)",
            "1.5x (Balanced Tablet)",
            "1.75x (Large Touch)",
            "2.0x (Extra Large)"
        )
        val curScaleIdx = scaleValues.indexOfFirst { kotlin.math.abs(it - prefs.uiScale) < 0.05f }.coerceAtLeast(0)
        addSpinner("UI Scale", scaleLabels, curScaleIdx) { idx ->
            prefs.uiScale = scaleValues[idx]
        }

        val orientLabels = listOf(
            "Lock Landscape (Default)",
            "Auto (Landscape & Portrait)",
            "Lock Portrait"
        )
        addSpinner("Screen Orientation", orientLabels, prefs.orientationMode) { idx ->
            prefs.orientationMode = idx
        }

        addSwitch("Keep screen awake while drawing", prefs.keepScreenAwake) { v ->
            prefs.keepScreenAwake = v
        }

        // --- Stylus & Palm Rejection ---
        addSectionHeader("Stylus & Palm Rejection")

        addSwitch("Stylus-only canvas painting (ignore finger drags)", prefs.stylusOnlyMode) { v ->
            prefs.stylusOnlyMode = v
        }

        val palmValues = listOf(150L, 350L, 600L, 1000L)
        val palmLabels = listOf("150 ms (Fast)", "350 ms (Balanced)", "600 ms (Strong)", "1000 ms (Maximum)")
        val curPalmIdx = palmValues.indexOf(prefs.palmCooldownMs).let { if (it >= 0) it else 1 }
        addSpinner("Palm Rejection Cooldown", palmLabels, curPalmIdx) { idx ->
            prefs.palmCooldownMs = palmValues[idx]
        }

        val barrelLabels = listOf(
            "Native Wayland (Default)",
            "Pan Canvas (Hold Middle Click)",
            "Context Menu (Right Click)",
            "Color Picker (Hold Ctrl)",
            "Undo (Ctrl+Z)",
            "Eraser Tool (Shift+E)"
        )
        addSpinner("Stylus Barrel Button Action", barrelLabels, prefs.barrelButtonAction) { idx ->
            prefs.barrelButtonAction = idx
        }

        // --- Touch Gestures ---
        addSectionHeader("Touch Gestures")

        addSwitch("2-finger pan & pinch zoom", prefs.gesturePanZoom) { v ->
            prefs.gesturePanZoom = v
        }
        addSwitch("2-finger twist canvas rotation", prefs.gestureRotate) { v ->
            prefs.gestureRotate = v
        }
        addSwitch("2-finger tap Undo / 3-finger tap Redo", prefs.gestureTapUndoRedo) { v ->
            prefs.gestureTapUndoRedo = v
        }
        addSwitch("4-finger tap Canvas-Only Mode (Tab)", prefs.gestureFourFingerCanvas) { v ->
            prefs.gestureFourFingerCanvas = v
        }

        // --- Maintenance & Diagnostics ---
        addSectionHeader("Maintenance & Diagnostics")

        val btnRow = LinearLayout(context).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(0, dp(4), 0, dp(4))
        }
        fun addActionBtn(label: String, onClick: () -> Unit) {
            val b = Button(context).apply {
                text = label
                isAllCaps = false
                setOnClickListener { onClick() }
            }
            val lp = LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT,
                LinearLayout.LayoutParams.WRAP_CONTENT
            ).apply { topMargin = dp(4) }
            btnRow.addView(b, lp)
        }
        addActionBtn("Reset GIMP Workspace Layout") {
            onResetWorkspaceLayout()
            Toast.makeText(
                context,
                "Default tablet layout restored. Quit and reopen GIMP to apply.",
                Toast.LENGTH_LONG
            ).show()
        }
        addActionBtn("Re-index GIMP Plug-ins on Next Launch") {
            onReindexPlugins()
            Toast.makeText(
                context,
                "Plug-in cache cleared. Quit and reopen GIMP to re-scan plug-ins.",
                Toast.LENGTH_LONG
            ).show()
        }
        addActionBtn("Copy Diagnostic Logs") {
            val cm = context.getSystemService(Context.CLIPBOARD_SERVICE) as ClipboardManager
            cm.setPrimaryClip(
                ClipData.newPlainText("GIMP Android Logs", GimpNativeBridge.nativeGetDiagnosticLogs())
            )
            Toast.makeText(context, "Diagnostic logs copied to clipboard", Toast.LENGTH_SHORT).show()
        }
        root.addView(btnRow)

        root.addView(TextView(context).apply {
            text = "GIMP Android ${BuildConfig.VERSION_NAME} (build ${BuildConfig.VERSION_CODE})"
            setTextColor(Color.parseColor("#8A94A6"))
            textSize = 11f
            setPadding(0, dp(10), 0, dp(2))
        })

        val scroll = ScrollView(context).apply {
            addView(root)
        }

        AlertDialog.Builder(context)
            .setTitle("GIMP Tablet Settings")
            .setView(scroll)
            .setPositiveButton("Done", null)
            .show()
    }
}
