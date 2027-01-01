package org.gimp.android

import android.content.Context

/**
 * Persisted Android tablet preferences (modeled after Krita Android's tablet configuration).
 */
class GimpTabletPrefs(context: Context) {

    companion object {
        private const val PREFS_NAME = "gimp_tablet_prefs"

        const val BARREL_NATIVE = 0
        const val BARREL_PAN_MIDDLE = 1
        const val BARREL_RIGHT_CLICK = 2
        const val BARREL_COLOR_PICKER = 3
        const val BARREL_UNDO = 4
        const val BARREL_ERASER = 5

        const val ORIENT_LANDSCAPE = 0
        const val ORIENT_AUTO = 1
        const val ORIENT_PORTRAIT = 2
    }

    private val sp = context.getSharedPreferences(PREFS_NAME, Context.MODE_PRIVATE)

    /** 0f = Auto based on display density; otherwise explicit logical scale (1.0f..2.0f). */
    var uiScale: Float
        get() = sp.getFloat("ui_scale", 0f)
        set(v) = sp.edit().putFloat("ui_scale", v).apply()

    var stylusOnlyMode: Boolean
        get() = sp.getBoolean("stylus_only", false)
        set(v) = sp.edit().putBoolean("stylus_only", v).apply()

    var palmCooldownMs: Long
        get() = sp.getLong("palm_cooldown_ms", 350L)
        set(v) = sp.edit().putLong("palm_cooldown_ms", v).apply()

    var barrelButtonAction: Int
        get() = sp.getInt("barrel_action", BARREL_NATIVE)
        set(v) = sp.edit().putInt("barrel_action", v).apply()

    var gesturePanZoom: Boolean
        get() = sp.getBoolean("gesture_pan_zoom", true)
        set(v) = sp.edit().putBoolean("gesture_pan_zoom", v).apply()

    var gestureRotate: Boolean
        get() = sp.getBoolean("gesture_rotate", true)
        set(v) = sp.edit().putBoolean("gesture_rotate", v).apply()

    var gestureTapUndoRedo: Boolean
        get() = sp.getBoolean("gesture_tap_undo_redo", true)
        set(v) = sp.edit().putBoolean("gesture_tap_undo_redo", v).apply()

    var gestureFourFingerCanvas: Boolean
        get() = sp.getBoolean("gesture_four_finger_canvas", true)
        set(v) = sp.edit().putBoolean("gesture_four_finger_canvas", v).apply()

    var orientationMode: Int
        get() = sp.getInt("orientation_mode", ORIENT_LANDSCAPE)
        set(v) = sp.edit().putInt("orientation_mode", v).apply()

    var keepScreenAwake: Boolean
        get() = sp.getBoolean("keep_screen_awake", true)
        set(v) = sp.edit().putBoolean("keep_screen_awake", v).apply()

    fun resolveDisplayScale(density: Float): Float {
        val explicit = uiScale
        if (explicit >= 0.75f && explicit <= 2.5f) return explicit
        return when {
            density >= 2.25f -> 2.0f
            density >= 1.4f -> 1.5f
            else -> 1.0f
        }
    }
}
