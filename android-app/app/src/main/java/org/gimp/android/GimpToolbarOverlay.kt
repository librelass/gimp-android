package org.gimp.android

import android.annotation.SuppressLint
import android.content.Context
import android.graphics.Color
import android.graphics.drawable.GradientDrawable
import android.os.SystemClock
import android.util.TypedValue
import android.view.Gravity
import android.view.KeyEvent
import android.view.MotionEvent
import android.view.View
import android.widget.LinearLayout
import android.widget.TextView
import kotlin.math.hypot

/**
 * Draggable, collapsible tablet quick bar (inspired by Krita's on-screen modifier bar).
 * Starts collapsed so GIMP's Tool Options stay unobstructed; drag the handle anywhere on screen,
 * or tap it to toggle one-tap Undo/Redo, sticky modifiers, Stylus-Only lock, Keyboard, and Open/Export.
 */
@SuppressLint("ClickableViewAccessibility")
class GimpToolbarOverlay(
    context: Context,
    private val onOpenFile: () -> Unit,
    private val onExportFile: () -> Unit,
    private val onShareFile: () -> Unit,
    private val onOpenSettings: () -> Unit,
    private val onToggleKeyboard: () -> Unit,
    private val onToggleStylusOnly: (Boolean) -> Unit
) : LinearLayout(context) {

    private val buttonsContainer: LinearLayout
    private val handleBtn: TextView
    private lateinit var penChip: TextView
    private var expanded = false
    private var stylusOnly = false

    fun syncStylusOnlyState(enabled: Boolean) {
        stylusOnly = enabled
        if (::penChip.isInitialized) {
            styleChip(penChip, enabled)
        }
    }

    private var ctrlLocked = false
    private var shiftLocked = false
    private var altLocked = false
    private var spaceLocked = false

    private var dragStartRawX = 0f
    private var dragStartRawY = 0f
    private var startTranslationX = 0f
    private var startTranslationY = 0f
    private var dragged = false
    private val prefs = context.getSharedPreferences("gimp_tablet_prefs", Context.MODE_PRIVATE)

    init {
        orientation = VERTICAL
        gravity = Gravity.CENTER_HORIZONTAL
        setPadding(dp(4), dp(4), dp(4), dp(4))
        background = roundedBg(Color.argb(210, 26, 28, 34), dp(14).toFloat(), Color.argb(120, 90, 96, 112))

        handleBtn = TextView(context).apply {
            text = "☰"
            setTextSize(TypedValue.COMPLEX_UNIT_SP, 14f)
            setTextColor(Color.WHITE)
            gravity = Gravity.CENTER
            minWidth = dp(44)
            minHeight = dp(36)
            setPadding(dp(6), dp(4), dp(6), dp(4))
            background = roundedBg(Color.argb(210, 56, 60, 74), dp(10).toFloat())
            setOnTouchListener { _, ev -> handleDragOrToggle(ev) }
        }
        addView(handleBtn)

        buttonsContainer = LinearLayout(context).apply {
            orientation = VERTICAL
            gravity = Gravity.CENTER_HORIZONTAL
            visibility = View.GONE
        }
        addView(buttonsContainer)

        buttonsContainer.addView(makeRow(
            makeChip("Undo") {
                GimpNativeBridge.nativeSendShortcut('z'.code, ctrl = true, shift = false, alt = false)
            },
            makeChip("Redo") {
                GimpNativeBridge.nativeSendShortcut('y'.code, ctrl = true, shift = false, alt = false)
            }
        ))
        buttonsContainer.addView(makeRow(
            makeChip("Ctrl") { v ->
                ctrlLocked = !ctrlLocked
                toggleModifier(KeyEvent.KEYCODE_CTRL_LEFT, ctrlLocked, v as TextView)
            },
            makeChip("Shift") { v ->
                shiftLocked = !shiftLocked
                toggleModifier(KeyEvent.KEYCODE_SHIFT_LEFT, shiftLocked, v as TextView)
            }
        ))
        buttonsContainer.addView(makeRow(
            makeChip("Alt") { v ->
                altLocked = !altLocked
                toggleModifier(KeyEvent.KEYCODE_ALT_LEFT, altLocked, v as TextView)
            },
            makeChip("Pan") { v ->
                spaceLocked = !spaceLocked
                toggleModifier(KeyEvent.KEYCODE_SPACE, spaceLocked, v as TextView)
            }
        ))
        penChip = makeChip("Pen") { v ->
            stylusOnly = !stylusOnly
            onToggleStylusOnly(stylusOnly)
            styleChip(v as TextView, stylusOnly)
        }
        buttonsContainer.addView(makeRow(
            penChip,
            makeChip("Canvas") {
                GimpNativeBridge.nativeSendShortcut('\t'.code, ctrl = false, shift = false, alt = false)
            }
        ))
        buttonsContainer.addView(makeRow(
            makeChip("Size -") {
                GimpNativeBridge.nativeSendShortcut('['.code, ctrl = false, shift = false, alt = false)
            },
            makeChip("Size +") {
                GimpNativeBridge.nativeSendShortcut(']'.code, ctrl = false, shift = false, alt = false)
            }
        ))
        buttonsContainer.addView(makeRow(
            makeChip("Fit") {
                GimpNativeBridge.nativeSendShortcut('j'.code, ctrl = true, shift = true, alt = false)
            },
            makeChip("Swap") {
                GimpNativeBridge.nativeSendShortcut('x'.code, ctrl = false, shift = false, alt = false)
            }
        ))
        buttonsContainer.addView(makeRow(
            makeChip("Keys") { onToggleKeyboard() },
            makeChip("Save") {
                GimpNativeBridge.nativeSendShortcut('s'.code, ctrl = true, shift = false, alt = false)
            }
        ))
        buttonsContainer.addView(makeRow(
            makeChip("Open") { onOpenFile() },
            makeChip("Export") { onExportFile() }
        ))
        buttonsContainer.addView(makeRow(
            makeChip("Share") { onShareFile() },
            makeChip("Settings") { onOpenSettings() }
        ))

        post {
            if (prefs.contains("quickbar_tx") && prefs.contains("quickbar_ty")) {
                val tx = prefs.getFloat("quickbar_tx", 0f)
                val ty = prefs.getFloat("quickbar_ty", 0f)
                val parentView = parent as? View
                if (parentView != null && parentView.width > 0 && parentView.height > 0) {
                    val minTx = -left.toFloat() + dp(6)
                    val maxTx = (parentView.width - right - dp(6)).toFloat()
                    val minTy = -top.toFloat() + dp(6)
                    val maxTy = (parentView.height - bottom - dp(6)).toFloat()
                    translationX = tx.coerceIn(minTx, maxTx.coerceAtLeast(minTx))
                    translationY = ty.coerceIn(minTy, maxTy.coerceAtLeast(minTy))
                }
            }
        }
    }

    private fun handleDragOrToggle(ev: MotionEvent): Boolean {
        when (ev.actionMasked) {
            MotionEvent.ACTION_DOWN -> {
                dragStartRawX = ev.rawX
                dragStartRawY = ev.rawY
                startTranslationX = translationX
                startTranslationY = translationY
                dragged = false
                return true
            }
            MotionEvent.ACTION_MOVE -> {
                val dx = ev.rawX - dragStartRawX
                val dy = ev.rawY - dragStartRawY
                if (!dragged && hypot(dx, dy) > dp(8)) {
                    dragged = true
                }
                if (dragged) {
                    val parentView = parent as? View
                    if (parentView != null) {
                        val minTx = -left.toFloat() + dp(6)
                        val maxTx = (parentView.width - right - dp(6)).toFloat()
                        val minTy = -top.toFloat() + dp(6)
                        val maxTy = (parentView.height - bottom - dp(6)).toFloat()
                        translationX = (startTranslationX + dx).coerceIn(minTx, maxTx.coerceAtLeast(minTx))
                        translationY = (startTranslationY + dy).coerceIn(minTy, maxTy.coerceAtLeast(minTy))
                    } else {
                        translationX = startTranslationX + dx
                        translationY = startTranslationY + dy
                    }
                }
                return true
            }
            MotionEvent.ACTION_UP -> {
                if (dragged) {
                    prefs.edit()
                        .putFloat("quickbar_tx", translationX)
                        .putFloat("quickbar_ty", translationY)
                        .apply()
                } else {
                    expanded = !expanded
                    buttonsContainer.visibility = if (expanded) View.VISIBLE else View.GONE
                    handleBtn.text = if (expanded) "✕" else "☰"
                }
                return true
            }
        }
        return false
    }

    private fun toggleModifier(keyCode: Int, active: Boolean, chip: TextView) {
        val now = SystemClock.uptimeMillis().toInt()
        GimpNativeBridge.nativeKeyEvent(keyCode, active, 0, 0, now)
        styleChip(chip, active)
    }

    private fun makeRow(left: View, right: View): LinearLayout {
        return LinearLayout(context).apply {
            orientation = HORIZONTAL
            gravity = Gravity.CENTER_HORIZONTAL
            val lp = LayoutParams(LayoutParams.WRAP_CONTENT, LayoutParams.WRAP_CONTENT)
            lp.topMargin = dp(4)
            layoutParams = lp
            addView(left)
            val rightLp = LayoutParams(LayoutParams.WRAP_CONTENT, LayoutParams.WRAP_CONTENT)
            rightLp.marginStart = dp(4)
            right.layoutParams = rightLp
            addView(right)
        }
    }

    private fun makeChip(label: String, onClick: (View) -> Unit): TextView {
        return TextView(context).apply {
            text = label
            setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f)
            setTextColor(Color.WHITE)
            gravity = Gravity.CENTER
            minWidth = dp(48)
            minHeight = dp(32)
            setPadding(dp(6), dp(4), dp(6), dp(4))
            background = roundedBg(Color.argb(190, 50, 53, 64), dp(8).toFloat())
            setOnClickListener(onClick)
        }
    }

    private fun styleChip(chip: TextView, active: Boolean) {
        chip.background = roundedBg(
            if (active) Color.argb(235, 38, 132, 255) else Color.argb(190, 50, 53, 64),
            dp(8).toFloat()
        )
    }

    private fun roundedBg(color: Int, radius: Float, strokeColor: Int = 0): GradientDrawable {
        return GradientDrawable().apply {
            setColor(color)
            cornerRadius = radius
            if (strokeColor != 0) setStroke(dp(1), strokeColor)
        }
    }

    private fun dp(value: Int): Int {
        return TypedValue.applyDimension(
            TypedValue.COMPLEX_UNIT_DIP,
            value.toFloat(),
            resources.displayMetrics
        ).toInt()
    }
}
