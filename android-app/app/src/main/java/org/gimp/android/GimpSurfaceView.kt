package org.gimp.android

import android.content.Context
import android.os.Build
import android.os.Handler
import android.os.Looper
import android.os.SystemClock
import android.text.InputType
import android.util.AttributeSet
import android.view.InputDevice
import android.view.KeyEvent
import android.view.MotionEvent
import android.view.Surface
import android.view.SurfaceHolder
import android.view.SurfaceView
import android.view.inputmethod.BaseInputConnection
import android.view.inputmethod.EditorInfo
import android.view.inputmethod.InputConnection
import kotlin.math.abs
import kotlin.math.atan2
import kotlin.math.cos
import kotlin.math.hypot
import kotlin.math.sin

/**
 * Full-screen tablet drawing surface backed by our in-app native Wayland + GLES 3.2 compositor.
 *
 * Input architecture (modeled after Krita on Android):
 * - Lenovo Tab Pen / Active Stylus -> native Wayland zwp_tablet_v2 (subpixel x/y, pressure, tilt, hover, eraser, barrel buttons)
 * - Hardware Palm Rejection -> suppresses stray finger touches while stylus is hovering/drawing (+ 350ms cooldown)
 * - 2-finger pinch -> smooth canvas zoom (Ctrl + Wheel at focal point)
 * - 2-finger drag -> smooth canvas pan (Middle-mouse drag)
 * - 2-finger quick tap -> Undo (Ctrl+Z), 3-finger quick tap -> Redo (Ctrl+Y)
 * - Physical mouse / Lenovo Keyboard Cover -> direct wl_pointer + wl_keyboard passthrough
 */
class GimpSurfaceView @JvmOverloads constructor(
    context: Context,
    attrs: AttributeSet? = null
) : SurfaceView(context, attrs), SurfaceHolder.Callback {

    companion object {
        private const val BTN_LEFT = 0x110
        private const val BTN_RIGHT = 0x111
        private const val BTN_MIDDLE = 0x112
        private const val BTN_STYLUS = 0x14b
        private const val BTN_STYLUS2 = 0x14c

        private const val PALM_COOLDOWN_MS = 350L
        private const val TAP_MAX_DURATION_MS = 260L
        private const val TAP_MAX_SLOP_PX = 36f
        private const val FINGER_DISAMBIG_DELAY_MS = 65L
        private const val FINGER_DRAG_SLOP_PX = 16f
        private const val ZOOM_STEP_PX = 24f
        private const val ROTATE_ACTIVATION_DEG = 14f
    }

    var displayScale: Float = computeOptimalDisplayScale()
    var stylusOnlyMode: Boolean = false
    var palmCooldownMs: Long = PALM_COOLDOWN_MS
    var barrelButtonAction: Int = GimpTabletPrefs.BARREL_NATIVE
    var gesturePanZoomEnabled: Boolean = true
    var gestureRotateEnabled: Boolean = true
    var gestureTapUndoRedoEnabled: Boolean = true
    var gestureFourFingerCanvasEnabled: Boolean = true

    private var surfaceReady = false
    private var lastStylusX = 0f
    private var lastStylusY = 0f

    // Reusable zero-GC buffers for batched high-frequency stylus motion delivery
    private var stylusBatchFloats = FloatArray(64 * 5)
    private var stylusBatchTimes = IntArray(64)

    fun applyPrefs(prefs: GimpTabletPrefs) {
        stylusOnlyMode = prefs.stylusOnlyMode
        palmCooldownMs = prefs.palmCooldownMs
        barrelButtonAction = prefs.barrelButtonAction
        gesturePanZoomEnabled = prefs.gesturePanZoom
        gestureRotateEnabled = prefs.gestureRotate
        gestureTapUndoRedoEnabled = prefs.gestureTapUndoRedo
        gestureFourFingerCanvasEnabled = prefs.gestureFourFingerCanvas

        val newScale = prefs.resolveDisplayScale(resources.displayMetrics.density)
        if (abs(newScale - displayScale) > 0.01f) {
            displayScale = newScale
            if (surfaceReady && width > 0 && height > 0) {
                GimpNativeBridge.nativeOnSurfaceChanged(holder.surface, width, height, displayScale)
            }
        }
    }

    private var stylusInProximity = false
    private var stylusIsDown = false
    private var lastStylusEventTimeMs = 0L
    private var lastStylusButtons = 0

    // Multi-touch gesture state (2-finger pan/zoom & 2/3-finger tap undo/redo)
    private var multiTouchActive = false
    private var maxFingerCount = 0
    private var gestureStartTimeMs = 0L
    private var gestureStartMidX = 0f
    private var gestureStartMidY = 0f
    private var gestureStartSpan = 0f
    private var gestureStartAngle = 0f
    private var prevMidX = 0f
    private var prevMidY = 0f
    private var prevSpan = 0f
    private var gestureMoved = false
    private var middlePanPressed = false
    private var rotateActive = false
    private var zoomActive = false
    private var zoomAccumulator = 0f

    // Track single-finger pointer emulation with short multi-touch disambiguation window
    // so 2-finger pan/zoom/undo and 3-finger redo NEVER paint stray dots on the canvas.
    private val uiHandler = Handler(Looper.getMainLooper())
    private var singleTouchPointerActive = false
    private var pendingSingleDown = false
    private var pendingDownLogicalX = 0f
    private var pendingDownLogicalY = 0f
    private var pendingDownRawX = 0f
    private var pendingDownRawY = 0f
    private var pendingDownTimeMs = 0

    private val commitSingleDownRunnable = Runnable {
        if (pendingSingleDown && !multiTouchActive && !stylusIsDown && !stylusInProximity) {
            pendingSingleDown = false
            singleTouchPointerActive = true
            GimpNativeBridge.nativePointerMotion(pendingDownLogicalX, pendingDownLogicalY, pendingDownTimeMs)
            GimpNativeBridge.nativePointerButton(BTN_LEFT, true, pendingDownTimeMs)
        }
    }

    private fun cancelPendingSingleDown() {
        if (pendingSingleDown) {
            pendingSingleDown = false
            uiHandler.removeCallbacks(commitSingleDownRunnable)
        }
    }

    init {
        holder.addCallback(this)
        isFocusable = true
        isFocusableInTouchMode = true
    }

    private fun computeOptimalDisplayScale(): Float {
        // Lenovo Idea Tab (~240-280 dpi): 1.5x or 2.0x integer/logical scaling keeps GTK 3 crisp
        val density = resources.displayMetrics.density
        return when {
            density >= 2.25f -> 2.0f
            density >= 1.4f -> 1.5f
            else -> 1.0f
        }
    }

    override fun onAttachedToWindow() {
        super.onAttachedToWindow()
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            // Deliver active stylus events immediately without Android's ~11-16ms VSync input batching
            requestUnbufferedDispatch(InputDevice.SOURCE_STYLUS)
        }
    }

    private fun applyDisplayRefreshRate(surface: Surface) {
        val hz = display?.refreshRate?.takeIf { it >= 30f && it <= 240f } ?: 60f
        GimpNativeBridge.nativeSetRefreshRate(hz)
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            try {
                surface.setFrameRate(hz, Surface.FRAME_RATE_COMPATIBILITY_FIXED_SOURCE)
            } catch (_: Exception) {
            }
        }
    }

    override fun surfaceCreated(holder: SurfaceHolder) {
        surfaceReady = true
        applyDisplayRefreshRate(holder.surface)
        val frame = holder.surfaceFrame
        GimpNativeBridge.nativeOnSurfaceCreated(holder.surface, frame.width(), frame.height(), displayScale)
    }

    override fun surfaceChanged(holder: SurfaceHolder, format: Int, width: Int, height: Int) {
        surfaceReady = true
        applyDisplayRefreshRate(holder.surface)
        GimpNativeBridge.nativeOnSurfaceChanged(holder.surface, width, height, displayScale)
    }

    override fun surfaceDestroyed(holder: SurfaceHolder) {
        surfaceReady = false
        GimpNativeBridge.nativeOnSurfaceDestroyed()
    }

    override fun onCheckIsTextEditor(): Boolean = true

    override fun onCreateInputConnection(outAttrs: EditorInfo): InputConnection {
        outAttrs.inputType = InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS
        outAttrs.imeOptions = EditorInfo.IME_FLAG_NO_FULLSCREEN or EditorInfo.IME_ACTION_DONE
        return object : BaseInputConnection(this, false) {
            override fun commitText(text: CharSequence?, newCursorPosition: Int): Boolean {
                if (!text.isNullOrEmpty()) {
                    GimpNativeBridge.nativeCommitText(text.toString())
                }
                return true
            }

            override fun deleteSurroundingText(beforeLength: Int, afterLength: Int): Boolean {
                val now = SystemClock.uptimeMillis().toInt()
                repeat(beforeLength.coerceAtMost(16)) {
                    GimpNativeBridge.nativeKeyEvent(KeyEvent.KEYCODE_DEL, true, 0, 0, now)
                    GimpNativeBridge.nativeKeyEvent(KeyEvent.KEYCODE_DEL, false, 0, 0, now)
                }
                return true
            }
        }
    }

    override fun onHoverEvent(event: MotionEvent): Boolean {
        val toolType = event.getToolType(0)
        val timeMs = event.eventTime.toInt()
        val x = event.x / displayScale
        val y = event.y / displayScale

        if (toolType == MotionEvent.TOOL_TYPE_STYLUS || toolType == MotionEvent.TOOL_TYPE_ERASER) {
            lastStylusEventTimeMs = SystemClock.uptimeMillis()
            lastStylusX = x
            lastStylusY = y
            val isEraser = (toolType == MotionEvent.TOOL_TYPE_ERASER)
            when (event.actionMasked) {
                MotionEvent.ACTION_HOVER_ENTER -> {
                    stylusInProximity = true
                    GimpNativeBridge.nativeStylusProximityIn(isEraser, x, y, timeMs)
                    syncStylusButtons(event.buttonState, timeMs)
                }
                MotionEvent.ACTION_HOVER_MOVE -> {
                    if (!stylusInProximity) {
                        stylusInProximity = true
                        GimpNativeBridge.nativeStylusProximityIn(isEraser, x, y, timeMs)
                    }
                    val (tx, ty) = extractTiltDegrees(event, 0)
                    GimpNativeBridge.nativeStylusMotion(x, y, 0f, tx, ty, timeMs)
                    if (barrelButtonAction == GimpTabletPrefs.BARREL_PAN_MIDDLE &&
                        (lastStylusButtons and MotionEvent.BUTTON_STYLUS_PRIMARY) != 0) {
                        GimpNativeBridge.nativePointerMotion(x, y, timeMs)
                    }
                    syncStylusButtons(event.buttonState, timeMs)
                }
                MotionEvent.ACTION_HOVER_EXIT -> {
                    if (!stylusIsDown) {
                        // Release any held barrel button action (Pan / Right-Click / Ctrl) on lift-off
                        syncStylusButtons(0, timeMs)
                        stylusInProximity = false
                        GimpNativeBridge.nativeStylusProximityOut(timeMs)
                    }
                }
            }
            return true
        }

        if (toolType == MotionEvent.TOOL_TYPE_MOUSE) {
            GimpNativeBridge.nativeMouseHoverMotion(x, y, timeMs)
            return true
        }

        return super.onHoverEvent(event)
    }

    override fun onGenericMotionEvent(event: MotionEvent): Boolean {
        val timeMs = event.eventTime.toInt()
        if (event.actionMasked == MotionEvent.ACTION_SCROLL) {
            val vScroll = event.getAxisValue(MotionEvent.AXIS_VSCROLL)
            val hScroll = event.getAxisValue(MotionEvent.AXIS_HSCROLL)
            GimpNativeBridge.nativePointerMotion(event.x / displayScale, event.y / displayScale, timeMs)
            GimpNativeBridge.nativePointerScroll(-hScroll * 15f, -vScroll * 15f, timeMs)
            return true
        }
        return super.onGenericMotionEvent(event)
    }

    override fun onTouchEvent(event: MotionEvent): Boolean {
        val action = event.actionMasked
        val timeMs = event.eventTime.toInt()

        // 1. Scan ALL pointers for Active Stylus (Lenovo Pen / USI / MPP) so resting a palm
        //    on screen first (pointer 0) before touching down with the pen (pointer 1) still draws!
        var stylusIdx = -1
        for (i in 0 until event.pointerCount) {
            val tt = event.getToolType(i)
            if (tt == MotionEvent.TOOL_TYPE_STYLUS || tt == MotionEvent.TOOL_TYPE_ERASER) {
                stylusIdx = i
                break
            }
        }
        if (stylusIdx >= 0) {
            cancelActiveMultiTouch(timeMs)
            handleStylusEvent(event, stylusIdx, event.getToolType(stylusIdx) == MotionEvent.TOOL_TYPE_ERASER)
            return true
        }

        val toolType0 = event.getToolType(0)

        // 2. Hardware Mouse / Trackpad (Lenovo Keyboard Cover)
        if (toolType0 == MotionEvent.TOOL_TYPE_MOUSE) {
            handleMouseTouchEvent(event)
            return true
        }

        // 3. Hardware Palm Rejection: suppress stray touches while pen is active or just lifted
        val now = SystemClock.uptimeMillis()
        if (stylusInProximity || stylusIsDown || (now - lastStylusEventTimeMs) < palmCooldownMs) {
            cancelPendingSingleDown()
            if (singleTouchPointerActive) {
                GimpNativeBridge.nativePointerButton(BTN_LEFT, false, timeMs)
                singleTouchPointerActive = false
            }
            return true
        }

        // 4. Multi-touch tablet gestures (2-finger pan/zoom, 2/3-finger tap undo/redo)
        val count = event.pointerCount
        if (count >= 2 || multiTouchActive) {
            cancelPendingSingleDown()
            handleMultiTouchGesture(event)
            return true
        }

        // 5. Single-finger touch (65ms defer prevents stray dots before a 2nd finger lands)
        val x = event.x / displayScale
        val y = event.y / displayScale
        when (action) {
            MotionEvent.ACTION_DOWN -> {
                requestFocus()
                cancelPendingSingleDown()
                pendingSingleDown = true
                pendingDownLogicalX = x
                pendingDownLogicalY = y
                pendingDownRawX = event.x
                pendingDownRawY = event.y
                pendingDownTimeMs = timeMs
                if (!stylusOnlyMode) {
                    uiHandler.postDelayed(commitSingleDownRunnable, FINGER_DISAMBIG_DELAY_MS)
                }
            }
            MotionEvent.ACTION_MOVE -> {
                if (pendingSingleDown) {
                    val movedPx = hypot(event.x - pendingDownRawX, event.y - pendingDownRawY)
                    if (stylusOnlyMode) {
                        // In Stylus-Only mode, cancel finger drags so resting/dragging a finger never paints
                        if (movedPx > FINGER_DRAG_SLOP_PX) {
                            cancelPendingSingleDown()
                        }
                    } else if (movedPx > FINGER_DRAG_SLOP_PX) {
                        // Clear single-finger drag: commit immediately and track motion
                        cancelPendingSingleDown()
                        singleTouchPointerActive = true
                        GimpNativeBridge.nativePointerMotion(pendingDownLogicalX, pendingDownLogicalY, pendingDownTimeMs)
                        GimpNativeBridge.nativePointerButton(BTN_LEFT, true, pendingDownTimeMs)
                        GimpNativeBridge.nativePointerMotion(x, y, timeMs)
                    }
                } else if (singleTouchPointerActive && !stylusOnlyMode) {
                    GimpNativeBridge.nativePointerMotion(x, y, timeMs)
                }
            }
            MotionEvent.ACTION_UP -> {
                if (pendingSingleDown) {
                    // Snappy single-finger tap on buttons/menus/tools (even in Stylus-Only mode!)
                    cancelPendingSingleDown()
                    GimpNativeBridge.nativePointerMotion(x, y, timeMs)
                    GimpNativeBridge.nativePointerButton(BTN_LEFT, true, timeMs)
                    GimpNativeBridge.nativePointerButton(BTN_LEFT, false, timeMs + 1)
                } else if (singleTouchPointerActive) {
                    GimpNativeBridge.nativePointerMotion(x, y, timeMs)
                    GimpNativeBridge.nativePointerButton(BTN_LEFT, false, timeMs)
                    singleTouchPointerActive = false
                }
            }
            MotionEvent.ACTION_CANCEL -> {
                cancelPendingSingleDown()
                if (singleTouchPointerActive) {
                    GimpNativeBridge.nativePointerButton(BTN_LEFT, false, timeMs)
                    singleTouchPointerActive = false
                }
            }
        }
        return true
    }

    private fun cancelActiveMultiTouch(timeMs: Int) {
        if (!multiTouchActive) return
        endActiveRotate(timeMs)
        if (middlePanPressed) {
            GimpNativeBridge.nativePointerButton(BTN_MIDDLE, false, timeMs)
            middlePanPressed = false
        }
        multiTouchActive = false
        zoomActive = false
        maxFingerCount = 0
    }

    private fun handleStylusEvent(event: MotionEvent, stylusIdx: Int, isEraser: Boolean) {
        val action = event.actionMasked
        val timeMs = event.eventTime.toInt()
        lastStylusEventTimeMs = SystemClock.uptimeMillis()

        // Cancel any in-flight finger touch cleanly
        cancelPendingSingleDown()
        if (singleTouchPointerActive) {
            GimpNativeBridge.nativePointerButton(BTN_LEFT, false, timeMs)
            singleTouchPointerActive = false
        }

        val x = event.getX(stylusIdx) / displayScale
        val y = event.getY(stylusIdx) / displayScale
        lastStylusX = x
        lastStylusY = y
        val pressure = event.getPressure(stylusIdx).coerceIn(0.01f, 1.0f)
        val (tx, ty) = extractTiltDegrees(event, stylusIdx)

        syncStylusButtons(event.buttonState, timeMs)

        if (barrelButtonAction == GimpTabletPrefs.BARREL_PAN_MIDDLE &&
            (lastStylusButtons and MotionEvent.BUTTON_STYLUS_PRIMARY) != 0) {
            GimpNativeBridge.nativePointerMotion(x, y, timeMs)
            return
        }

        val isStylusPointerAction = (action == MotionEvent.ACTION_DOWN ||
            action == MotionEvent.ACTION_UP ||
            action == MotionEvent.ACTION_CANCEL ||
            event.actionIndex == stylusIdx)

        when {
            (action == MotionEvent.ACTION_DOWN || action == MotionEvent.ACTION_POINTER_DOWN) && isStylusPointerAction -> {
                requestFocus()
                requestUnbufferedDispatch(event)
                if (!stylusInProximity) {
                    stylusInProximity = true
                    GimpNativeBridge.nativeStylusProximityIn(isEraser, x, y, timeMs)
                }
                stylusIsDown = true
                GimpNativeBridge.nativeStylusDown(x, y, pressure, tx, ty, timeMs)
            }
            action == MotionEvent.ACTION_MOVE -> {
                if (!stylusIsDown) {
                    // Edge case: stylus entered mid-gesture while palm was already touching
                    if (!stylusInProximity) {
                        stylusInProximity = true
                        GimpNativeBridge.nativeStylusProximityIn(isEraser, x, y, timeMs)
                    }
                    stylusIsDown = true
                    GimpNativeBridge.nativeStylusDown(x, y, pressure, tx, ty, timeMs)
                }
                // Deliver all historical + current stylus samples in ONE JNI call & ONE wakeup
                val historySize = event.historySize
                val total = historySize + 1
                if (total == 1) {
                    GimpNativeBridge.nativeStylusMotion(x, y, pressure, tx, ty, timeMs)
                } else {
                    if (total > stylusBatchTimes.size) {
                        stylusBatchFloats = FloatArray(total * 5)
                        stylusBatchTimes = IntArray(total)
                    }
                    val invScale = 1f / displayScale
                    for (h in 0 until historySize) {
                        val base = h * 5
                        val (htx, hty) = extractHistoricalTiltDegrees(event, stylusIdx, h)
                        stylusBatchFloats[base] = event.getHistoricalX(stylusIdx, h) * invScale
                        stylusBatchFloats[base + 1] = event.getHistoricalY(stylusIdx, h) * invScale
                        stylusBatchFloats[base + 2] = event.getHistoricalPressure(stylusIdx, h).coerceIn(0.01f, 1.0f)
                        stylusBatchFloats[base + 3] = htx
                        stylusBatchFloats[base + 4] = hty
                        stylusBatchTimes[h] = event.getHistoricalEventTime(h).toInt()
                    }
                    val curBase = historySize * 5
                    stylusBatchFloats[curBase] = x
                    stylusBatchFloats[curBase + 1] = y
                    stylusBatchFloats[curBase + 2] = pressure
                    stylusBatchFloats[curBase + 3] = tx
                    stylusBatchFloats[curBase + 4] = ty
                    stylusBatchTimes[historySize] = timeMs
                    GimpNativeBridge.nativeStylusMotionBatch(stylusBatchFloats, stylusBatchTimes, total)
                }
            }
            (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_POINTER_UP || action == MotionEvent.ACTION_CANCEL) && isStylusPointerAction -> {
                GimpNativeBridge.nativeStylusMotion(x, y, 0f, tx, ty, timeMs)
                GimpNativeBridge.nativeStylusUp(timeMs)
                stylusIsDown = false
                if (action == MotionEvent.ACTION_CANCEL) {
                    syncStylusButtons(0, timeMs)
                }
            }
        }
    }

    private fun syncStylusButtons(buttonState: Int, timeMs: Int) {
        val primaryNow = (buttonState and MotionEvent.BUTTON_STYLUS_PRIMARY) != 0
        val primaryPrev = (lastStylusButtons and MotionEvent.BUTTON_STYLUS_PRIMARY) != 0
        if (primaryNow != primaryPrev) {
            when (barrelButtonAction) {
                GimpTabletPrefs.BARREL_PAN_MIDDLE -> {
                    GimpNativeBridge.nativePointerMotion(lastStylusX, lastStylusY, timeMs)
                    GimpNativeBridge.nativePointerButton(BTN_MIDDLE, primaryNow, timeMs)
                }
                GimpTabletPrefs.BARREL_RIGHT_CLICK -> {
                    GimpNativeBridge.nativePointerMotion(lastStylusX, lastStylusY, timeMs)
                    GimpNativeBridge.nativePointerButton(BTN_RIGHT, primaryNow, timeMs)
                }
                GimpTabletPrefs.BARREL_COLOR_PICKER -> {
                    GimpNativeBridge.nativeKeyEvent(
                        KeyEvent.KEYCODE_CTRL_LEFT,
                        primaryNow,
                        if (primaryNow) KeyEvent.META_CTRL_ON else 0,
                        0,
                        timeMs
                    )
                }
                GimpTabletPrefs.BARREL_UNDO -> {
                    if (primaryNow) {
                        GimpNativeBridge.nativeSendShortcut('z'.code, ctrl = true, shift = false, alt = false)
                    }
                }
                GimpTabletPrefs.BARREL_ERASER -> {
                    if (primaryNow) {
                        GimpNativeBridge.nativeSendShortcut('e'.code, ctrl = false, shift = true, alt = false)
                    }
                }
                else -> {
                    GimpNativeBridge.nativeStylusButton(BTN_STYLUS, primaryNow, timeMs)
                }
            }
        }
        val secondaryNow = (buttonState and MotionEvent.BUTTON_STYLUS_SECONDARY) != 0
        val secondaryPrev = (lastStylusButtons and MotionEvent.BUTTON_STYLUS_SECONDARY) != 0
        if (secondaryNow != secondaryPrev) {
            GimpNativeBridge.nativeStylusButton(BTN_STYLUS2, secondaryNow, timeMs)
        }
        lastStylusButtons = buttonState
    }

    private fun extractTiltDegrees(event: MotionEvent, pointerIndex: Int): Pair<Float, Float> {
        val tiltRad = event.getAxisValue(MotionEvent.AXIS_TILT, pointerIndex).toDouble()
        val orientRad = event.getAxisValue(MotionEvent.AXIS_ORIENTATION, pointerIndex).toDouble()
        return tiltOrientationToXY(tiltRad, orientRad)
    }

    private fun extractHistoricalTiltDegrees(event: MotionEvent, pointerIndex: Int, pos: Int): Pair<Float, Float> {
        val tiltRad = event.getHistoricalAxisValue(MotionEvent.AXIS_TILT, pointerIndex, pos).toDouble()
        val orientRad = event.getHistoricalAxisValue(MotionEvent.AXIS_ORIENTATION, pointerIndex, pos).toDouble()
        return tiltOrientationToXY(tiltRad, orientRad)
    }

    private fun tiltOrientationToXY(tiltRad: Double, orientRad: Double): Pair<Float, Float> {
        val tiltDeg = Math.toDegrees(tiltRad)
        val tiltX = (sin(orientRad) * tiltDeg).toFloat().coerceIn(-90f, 90f)
        val tiltY = (-cos(orientRad) * tiltDeg).toFloat().coerceIn(-90f, 90f)
        return Pair(tiltX, tiltY)
    }

    private fun normalizeAngleDeltaDeg(deltaRad: Float): Float {
        var deg = Math.toDegrees(deltaRad.toDouble()).toFloat()
        while (deg > 180f) deg -= 360f
        while (deg < -180f) deg += 360f
        return deg
    }

    private fun endActiveRotate(timeMs: Int) {
        if (rotateActive) {
            GimpNativeBridge.nativePointerButton(BTN_MIDDLE, false, timeMs)
            GimpNativeBridge.nativeKeyEvent(KeyEvent.KEYCODE_SHIFT_LEFT, false, 0, 0, timeMs)
            rotateActive = false
        }
    }

    private fun handleMouseTouchEvent(event: MotionEvent) {
        val timeMs = event.eventTime.toInt()
        val x = event.x / displayScale
        val y = event.y / displayScale
        GimpNativeBridge.nativePointerMotion(x, y, timeMs)
        when (event.actionMasked) {
            MotionEvent.ACTION_DOWN -> {
                requestFocus()
                val btn = when {
                    (event.buttonState and MotionEvent.BUTTON_SECONDARY) != 0 -> BTN_RIGHT
                    (event.buttonState and MotionEvent.BUTTON_TERTIARY) != 0 -> BTN_MIDDLE
                    else -> BTN_LEFT
                }
                GimpNativeBridge.nativePointerButton(btn, true, timeMs)
            }
            MotionEvent.ACTION_UP, MotionEvent.ACTION_CANCEL -> {
                GimpNativeBridge.nativePointerButton(BTN_LEFT, false, timeMs)
                GimpNativeBridge.nativePointerButton(BTN_RIGHT, false, timeMs)
                GimpNativeBridge.nativePointerButton(BTN_MIDDLE, false, timeMs)
            }
        }
    }

    private fun handleMultiTouchGesture(event: MotionEvent) {
        val action = event.actionMasked
        val timeMs = event.eventTime.toInt()
        val count = event.pointerCount

        // Release any active single-finger button immediately on 2nd finger down
        if (singleTouchPointerActive) {
            GimpNativeBridge.nativePointerButton(BTN_LEFT, false, timeMs)
            singleTouchPointerActive = false
        }

        if (!multiTouchActive && count >= 2) {
            requestUnbufferedDispatch(event)
            multiTouchActive = true
            maxFingerCount = count
            gestureStartTimeMs = SystemClock.uptimeMillis()
            gestureMoved = false
            middlePanPressed = false
            rotateActive = false
            zoomActive = false
            zoomAccumulator = 0f

            val midX = (event.getX(0) + event.getX(1)) * 0.5f
            val midY = (event.getY(0) + event.getY(1)) * 0.5f
            gestureStartMidX = midX
            gestureStartMidY = midY
            prevMidX = midX
            prevMidY = midY
            prevSpan = hypot(event.getX(1) - event.getX(0), event.getY(1) - event.getY(0))
            gestureStartSpan = prevSpan.coerceAtLeast(1f)
            gestureStartAngle = atan2(event.getY(1) - event.getY(0), event.getX(1) - event.getX(0))
            return
        }

        if (count > maxFingerCount) {
            maxFingerCount = count
        }

        when (action) {
            MotionEvent.ACTION_MOVE -> {
                if (count >= 2) {
                    val midX = (event.getX(0) + event.getX(1)) * 0.5f
                    val midY = (event.getY(0) + event.getY(1)) * 0.5f
                    val dx = event.getX(1) - event.getX(0)
                    val dy = event.getY(1) - event.getY(0)
                    val span = hypot(dx, dy)
                    val curAngle = atan2(dy, dx)

                    val totalMove = hypot(midX - gestureStartMidX, midY - gestureStartMidY)
                    val spanDelta = span - prevSpan
                    val totalSpanDelta = abs(span - gestureStartSpan)
                    val angleDiffDeg = normalizeAngleDeltaDeg(curAngle - gestureStartAngle)
                    val scaleRatioDelta = abs(span / gestureStartSpan - 1f)

                    if (!gestureMoved && (totalMove > TAP_MAX_SLOP_PX || totalSpanDelta > 20f || abs(angleDiffDeg) > ROTATE_ACTIVATION_DEG)) {
                        gestureMoved = true
                    }

                    if (gestureMoved) {
                        // Engage smooth 1:1 canvas rotation (Shift + Middle-drag around viewport center)
                        // when two fingers clearly twist without actively pinching/zooming.
                        if (gestureRotateEnabled && !rotateActive && !zoomActive &&
                            abs(angleDiffDeg) > ROTATE_ACTIVATION_DEG && scaleRatioDelta < 0.18f) {
                            if (middlePanPressed) {
                                GimpNativeBridge.nativePointerButton(BTN_MIDDLE, false, timeMs)
                                middlePanPressed = false
                            }
                            val cx = (width / displayScale) * 0.5f
                            val cy = (height / displayScale) * 0.5f
                            val r = 160f
                            val sx = cx + r * cos(curAngle.toDouble()).toFloat()
                            val sy = cy + r * sin(curAngle.toDouble()).toFloat()
                            GimpNativeBridge.nativePointerMotion(sx, sy, timeMs)
                            GimpNativeBridge.nativeKeyEvent(KeyEvent.KEYCODE_SHIFT_LEFT, true, KeyEvent.META_SHIFT_ON, 0, timeMs)
                            GimpNativeBridge.nativePointerButton(BTN_MIDDLE, true, timeMs)
                            rotateActive = true
                        }

                        if (rotateActive) {
                            val cx = (width / displayScale) * 0.5f
                            val cy = (height / displayScale) * 0.5f
                            val r = 160f
                            val rx = cx + r * cos(curAngle.toDouble()).toFloat()
                            val ry = cy + r * sin(curAngle.toDouble()).toFloat()
                            GimpNativeBridge.nativePointerMotion(rx, ry, timeMs)
                        } else if (gesturePanZoomEnabled) {
                            val logicalX = midX / displayScale
                            val logicalY = midY / displayScale

                            // Pinch-to-zoom -> Ctrl + vertical scroll at midpoint
                            zoomAccumulator += spanDelta
                            if (abs(zoomAccumulator) > ZOOM_STEP_PX) {
                                zoomActive = true
                                if (middlePanPressed) {
                                    GimpNativeBridge.nativePointerButton(BTN_MIDDLE, false, timeMs)
                                    middlePanPressed = false
                                }
                                GimpNativeBridge.nativePointerMotion(logicalX, logicalY, timeMs)
                                GimpNativeBridge.nativeKeyEvent(KeyEvent.KEYCODE_CTRL_LEFT, true, KeyEvent.META_CTRL_ON, 0, timeMs)
                                val scrollStep = if (zoomAccumulator > 0f) -15f else 15f
                                GimpNativeBridge.nativePointerScroll(0f, scrollStep, timeMs)
                                GimpNativeBridge.nativeKeyEvent(KeyEvent.KEYCODE_CTRL_LEFT, false, 0, 0, timeMs)
                                zoomAccumulator = 0f
                            } else {
                                // Two-finger pan -> Middle-mouse drag on GIMP canvas
                                if (!middlePanPressed) {
                                    GimpNativeBridge.nativePointerMotion(prevMidX / displayScale, prevMidY / displayScale, timeMs)
                                    GimpNativeBridge.nativePointerButton(BTN_MIDDLE, true, timeMs)
                                    middlePanPressed = true
                                }
                                GimpNativeBridge.nativePointerMotion(logicalX, logicalY, timeMs)
                            }
                        }
                    }

                    prevMidX = midX
                    prevMidY = midY
                    prevSpan = span
                }
            }
            MotionEvent.ACTION_POINTER_UP -> {
                if (count <= 2) {
                    endActiveRotate(timeMs)
                    if (middlePanPressed) {
                        GimpNativeBridge.nativePointerButton(BTN_MIDDLE, false, timeMs)
                        middlePanPressed = false
                    }
                }
            }
            MotionEvent.ACTION_UP, MotionEvent.ACTION_CANCEL -> {
                endActiveRotate(timeMs)
                if (middlePanPressed) {
                    GimpNativeBridge.nativePointerButton(BTN_MIDDLE, false, timeMs)
                    middlePanPressed = false
                }
                val duration = SystemClock.uptimeMillis() - gestureStartTimeMs
                if (!gestureMoved && duration <= TAP_MAX_DURATION_MS) {
                    when (maxFingerCount) {
                        2 -> if (gestureTapUndoRedoEnabled) {
                            GimpNativeBridge.nativeSendShortcut('z'.code, ctrl = true, shift = false, alt = false)
                        }
                        3 -> if (gestureTapUndoRedoEnabled) {
                            GimpNativeBridge.nativeSendShortcut('y'.code, ctrl = true, shift = false, alt = false)
                        }
                        4 -> if (gestureFourFingerCanvasEnabled) {
                            GimpNativeBridge.nativeSendShortcut('\t'.code, ctrl = false, shift = false, alt = false)
                        }
                    }
                }
                multiTouchActive = false
                zoomActive = false
                maxFingerCount = 0
            }
        }
    }

    override fun onKeyDown(keyCode: Int, event: KeyEvent): Boolean {
        if (keyCode == KeyEvent.KEYCODE_VOLUME_UP || keyCode == KeyEvent.KEYCODE_VOLUME_DOWN) {
            return super.onKeyDown(keyCode, event)
        }
        GimpNativeBridge.nativeKeyEvent(
            keyCode,
            true,
            event.metaState,
            event.unicodeChar,
            event.eventTime.toInt()
        )
        return true
    }

    override fun onKeyUp(keyCode: Int, event: KeyEvent): Boolean {
        if (keyCode == KeyEvent.KEYCODE_VOLUME_UP || keyCode == KeyEvent.KEYCODE_VOLUME_DOWN) {
            return super.onKeyUp(keyCode, event)
        }
        GimpNativeBridge.nativeKeyEvent(
            keyCode,
            false,
            event.metaState,
            event.unicodeChar,
            event.eventTime.toInt()
        )
        return true
    }
}
