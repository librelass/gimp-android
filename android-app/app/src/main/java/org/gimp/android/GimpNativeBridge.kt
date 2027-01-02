package org.gimp.android

import android.view.Surface

object GimpNativeBridge {
    init {
        System.loadLibrary("gimp_compositor")
    }

    // Lifecycle & compositor initialization
    external fun nativeInit(
        runtimeDir: String,
        nativeLibDir: String,
        filesDir: String,
        cacheDir: String,
        workspaceDir: String,
        displayScale: Float
    ): Boolean

    external fun nativeShutdown()

    // Surface / EGL rendering lifecycle
    external fun nativeSetRefreshRate(refreshHz: Float)
    external fun nativeOnSurfaceCreated(surface: Surface, width: Int, height: Int, scale: Float)
    external fun nativeOnSurfaceChanged(surface: Surface, width: Int, height: Int, scale: Float)
    external fun nativeOnSurfaceDestroyed()

    // Launch GIMP 3.2.8 (or gtk3-demo / test client if GIMP binary not bundled yet)
    external fun nativeLaunchClient(openFilePath: String?): Boolean
    external fun nativeIsClientRunning(): Boolean
    external fun nativeRequestClientSaveAndPause()
    external fun nativeOpenFileInClient(filePath: String): Boolean

    // Pointer / mouse input
    external fun nativePointerMotion(x: Float, y: Float, timeMs: Int)
    external fun nativeMouseHoverMotion(x: Float, y: Float, timeMs: Int)
    external fun nativePointerButton(button: Int, pressed: Boolean, timeMs: Int)
    external fun nativePointerScroll(dx: Float, dy: Float, timeMs: Int)

    // Touch input
    external fun nativeTouchDown(id: Int, x: Float, y: Float, timeMs: Int)
    external fun nativeTouchMotion(id: Int, x: Float, y: Float, timeMs: Int)
    external fun nativeTouchUp(id: Int, timeMs: Int)
    external fun nativeTouchCancel()

    // Stylus (zwp_tablet_v2) input
    external fun nativeStylusProximityIn(isEraser: Boolean, x: Float, y: Float, timeMs: Int)
    external fun nativeStylusProximityOut(timeMs: Int)
    external fun nativeStylusDown(x: Float, y: Float, pressure: Float, tiltX: Float, tiltY: Float, timeMs: Int)
    external fun nativeStylusMotion(x: Float, y: Float, pressure: Float, tiltX: Float, tiltY: Float, timeMs: Int)
    external fun nativeStylusMotionBatch(packedSamples: FloatArray, timesMs: IntArray, count: Int)
    external fun nativeStylusUp(timeMs: Int)
    external fun nativeStylusButton(button: Int, pressed: Boolean, timeMs: Int)

    // Keyboard & modifiers
    external fun nativeKeyEvent(androidKeyCode: Int, pressed: Boolean, metaState: Int, unicodeChar: Int, timeMs: Int)
    external fun nativeCommitText(text: String)
    external fun nativeSendShortcut(keyChar: Int, ctrl: Boolean, shift: Boolean, alt: Boolean)

    // Clipboard & diagnostics bridge
    external fun nativeSetClipboardText(text: String)
    external fun nativePopOutgoingClipboardText(): String?
    external fun nativeGetStatusSummary(): String
    external fun nativeHasWaylandFrame(): Boolean
    external fun nativeHasOpenPopupOrDialog(): Boolean
    external fun nativeHasClientExited(): Boolean
    external fun nativeLastClientExitCode(): Int
    external fun nativeGetDiagnosticLogs(): String
}
