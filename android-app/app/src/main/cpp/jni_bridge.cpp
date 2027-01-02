#include "compositor.h"
#include "gimp_log.h"

#include <algorithm>
#include <android/native_window_jni.h>
#include <jni.h>
#include <memory>
#include <string>
#include <vector>

using namespace gimp_android;

namespace {
std::unique_ptr<WaylandCompositor> gCompositor;

std::string toStdString(JNIEnv *env, jstring s) {
    if (!s) return {};
    const char *utf = env->GetStringUTFChars(s, nullptr);
    std::string out(utf ? utf : "");
    if (utf) env->ReleaseStringUTFChars(s, utf);
    return out;
}
} // namespace

extern "C" {

JNIEXPORT jboolean JNICALL
Java_org_gimp_android_GimpNativeBridge_nativeInit(
    JNIEnv *env, jobject,
    jstring runtimeDir, jstring nativeLibDir,
    jstring filesDir, jstring cacheDir,
    jstring workspaceDir, jfloat displayScale) {
    if (!gCompositor) {
        gCompositor = std::make_unique<WaylandCompositor>();
    }
    LaunchConfig cfg;
    cfg.runtimeDir = toStdString(env, runtimeDir);
    cfg.nativeLibDir = toStdString(env, nativeLibDir);
    cfg.prefixDir = toStdString(env, filesDir);
    cfg.cacheDir = toStdString(env, cacheDir);
    cfg.workspaceDir = toStdString(env, workspaceDir);
    cfg.displayScale = displayScale;
    return gCompositor->initialize(cfg) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT void JNICALL
Java_org_gimp_android_GimpNativeBridge_nativeShutdown(JNIEnv *, jobject) {
    if (gCompositor) {
        gCompositor->shutdown();
        gCompositor.reset();
    }
}

JNIEXPORT void JNICALL
Java_org_gimp_android_GimpNativeBridge_nativeSetRefreshRate(JNIEnv *, jobject, jfloat refreshHz) {
    if (!gCompositor) gCompositor = std::make_unique<WaylandCompositor>();
    gCompositor->setRefreshRateHz(refreshHz);
}

JNIEXPORT void JNICALL
Java_org_gimp_android_GimpNativeBridge_nativeOnSurfaceCreated(
    JNIEnv *env, jobject, jobject surface, jint width, jint height, jfloat scale) {
    if (!gCompositor) gCompositor = std::make_unique<WaylandCompositor>();
    ANativeWindow *win = ANativeWindow_fromSurface(env, surface);
    if (win) {
        gCompositor->onSurfaceCreated(win, width, height, scale);
        ANativeWindow_release(win);
    }
}

JNIEXPORT void JNICALL
Java_org_gimp_android_GimpNativeBridge_nativeOnSurfaceChanged(
    JNIEnv *env, jobject, jobject surface, jint width, jint height, jfloat scale) {
    if (!gCompositor) return;
    ANativeWindow *win = ANativeWindow_fromSurface(env, surface);
    if (win) {
        gCompositor->onSurfaceChanged(win, width, height, scale);
        ANativeWindow_release(win);
    }
}

JNIEXPORT void JNICALL
Java_org_gimp_android_GimpNativeBridge_nativeOnSurfaceDestroyed(JNIEnv *, jobject) {
    if (gCompositor) gCompositor->onSurfaceDestroyed();
}

JNIEXPORT jboolean JNICALL
Java_org_gimp_android_GimpNativeBridge_nativeLaunchClient(JNIEnv *env, jobject, jstring openFilePath) {
    if (!gCompositor) return JNI_FALSE;
    return gCompositor->launchClient(toStdString(env, openFilePath)) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL
Java_org_gimp_android_GimpNativeBridge_nativeIsClientRunning(JNIEnv *, jobject) {
    return (gCompositor && gCompositor->isClientRunning()) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT void JNICALL
Java_org_gimp_android_GimpNativeBridge_nativeRequestClientSaveAndPause(JNIEnv *, jobject) {
    if (gCompositor) gCompositor->requestSaveAndPause();
}

JNIEXPORT jboolean JNICALL
Java_org_gimp_android_GimpNativeBridge_nativeOpenFileInClient(JNIEnv *env, jobject, jstring filePath) {
    if (!gCompositor) return JNI_FALSE;
    return gCompositor->openFileInClient(toStdString(env, filePath)) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT void JNICALL
Java_org_gimp_android_GimpNativeBridge_nativePointerMotion(JNIEnv *, jobject, jfloat x, jfloat y, jint timeMs) {
    if (!gCompositor) return;
    InputEvent ev{InputEvent::Type::PointerMotion};
    ev.x = x; ev.y = y; ev.timeMs = static_cast<uint32_t>(timeMs);
    ev.flag = false;
    gCompositor->enqueueInput(std::move(ev));
}

JNIEXPORT void JNICALL
Java_org_gimp_android_GimpNativeBridge_nativeMouseHoverMotion(JNIEnv *, jobject, jfloat x, jfloat y, jint timeMs) {
    if (!gCompositor) return;
    InputEvent ev{InputEvent::Type::PointerMotion};
    ev.x = x; ev.y = y; ev.timeMs = static_cast<uint32_t>(timeMs);
    ev.flag = true;
    gCompositor->enqueueInput(std::move(ev));
}

JNIEXPORT void JNICALL
Java_org_gimp_android_GimpNativeBridge_nativePointerButton(JNIEnv *, jobject, jint button, jboolean pressed, jint timeMs) {
    if (!gCompositor) return;
    InputEvent ev{InputEvent::Type::PointerButton};
    ev.buttonOrKey = static_cast<uint32_t>(button);
    ev.flag = (pressed == JNI_TRUE);
    ev.timeMs = static_cast<uint32_t>(timeMs);
    gCompositor->enqueueInput(std::move(ev));
}

JNIEXPORT void JNICALL
Java_org_gimp_android_GimpNativeBridge_nativePointerScroll(JNIEnv *, jobject, jfloat dx, jfloat dy, jint timeMs) {
    if (!gCompositor) return;
    InputEvent ev{InputEvent::Type::PointerScroll};
    ev.x = dx; ev.y = dy; ev.timeMs = static_cast<uint32_t>(timeMs);
    gCompositor->enqueueInput(std::move(ev));
}

JNIEXPORT void JNICALL
Java_org_gimp_android_GimpNativeBridge_nativeTouchDown(JNIEnv *, jobject, jint id, jfloat x, jfloat y, jint timeMs) {
    if (!gCompositor) return;
    InputEvent ev{InputEvent::Type::TouchDown};
    ev.id = id; ev.x = x; ev.y = y; ev.timeMs = static_cast<uint32_t>(timeMs);
    gCompositor->enqueueInput(std::move(ev));
}

JNIEXPORT void JNICALL
Java_org_gimp_android_GimpNativeBridge_nativeTouchMotion(JNIEnv *, jobject, jint id, jfloat x, jfloat y, jint timeMs) {
    if (!gCompositor) return;
    InputEvent ev{InputEvent::Type::TouchMotion};
    ev.id = id; ev.x = x; ev.y = y; ev.timeMs = static_cast<uint32_t>(timeMs);
    gCompositor->enqueueInput(std::move(ev));
}

JNIEXPORT void JNICALL
Java_org_gimp_android_GimpNativeBridge_nativeTouchUp(JNIEnv *, jobject, jint id, jint timeMs) {
    if (!gCompositor) return;
    InputEvent ev{InputEvent::Type::TouchUp};
    ev.id = id; ev.timeMs = static_cast<uint32_t>(timeMs);
    gCompositor->enqueueInput(std::move(ev));
}

JNIEXPORT void JNICALL
Java_org_gimp_android_GimpNativeBridge_nativeTouchCancel(JNIEnv *, jobject) {
    if (!gCompositor) return;
    gCompositor->enqueueInput(InputEvent{InputEvent::Type::TouchCancel});
}

JNIEXPORT void JNICALL
Java_org_gimp_android_GimpNativeBridge_nativeStylusProximityIn(
    JNIEnv *, jobject, jboolean isEraser, jfloat x, jfloat y, jint timeMs) {
    if (!gCompositor) return;
    InputEvent ev{InputEvent::Type::StylusProximityIn};
    ev.flag = (isEraser == JNI_TRUE);
    ev.x = x; ev.y = y; ev.timeMs = static_cast<uint32_t>(timeMs);
    gCompositor->enqueueInput(std::move(ev));
}

JNIEXPORT void JNICALL
Java_org_gimp_android_GimpNativeBridge_nativeStylusProximityOut(JNIEnv *, jobject, jint timeMs) {
    if (!gCompositor) return;
    InputEvent ev{InputEvent::Type::StylusProximityOut};
    ev.timeMs = static_cast<uint32_t>(timeMs);
    gCompositor->enqueueInput(std::move(ev));
}

JNIEXPORT void JNICALL
Java_org_gimp_android_GimpNativeBridge_nativeStylusDown(
    JNIEnv *, jobject, jfloat x, jfloat y, jfloat pressure, jfloat tiltX, jfloat tiltY, jint timeMs) {
    if (!gCompositor) return;
    InputEvent ev{InputEvent::Type::StylusDown};
    ev.x = x; ev.y = y; ev.pressure = pressure; ev.tiltX = tiltX; ev.tiltY = tiltY;
    ev.timeMs = static_cast<uint32_t>(timeMs);
    gCompositor->enqueueInput(std::move(ev));
}

JNIEXPORT void JNICALL
Java_org_gimp_android_GimpNativeBridge_nativeStylusMotion(
    JNIEnv *, jobject, jfloat x, jfloat y, jfloat pressure, jfloat tiltX, jfloat tiltY, jint timeMs) {
    if (!gCompositor) return;
    InputEvent ev{InputEvent::Type::StylusMotion};
    ev.x = x; ev.y = y; ev.pressure = pressure; ev.tiltX = tiltX; ev.tiltY = tiltY;
    ev.timeMs = static_cast<uint32_t>(timeMs);
    gCompositor->enqueueInput(std::move(ev));
}

JNIEXPORT void JNICALL
Java_org_gimp_android_GimpNativeBridge_nativeStylusMotionBatch(
    JNIEnv *env, jobject, jfloatArray packedSamples, jintArray timesMs, jint count) {
    if (!gCompositor || !packedSamples || !timesMs || count <= 0) return;
    const jsize fLen = env->GetArrayLength(packedSamples);
    const jsize tLen = env->GetArrayLength(timesMs);
    const jint n = std::min(count, std::min(fLen / 5, tLen));
    if (n <= 0) return;

    jfloat *fPtr = env->GetFloatArrayElements(packedSamples, nullptr);
    jint *tPtr = env->GetIntArrayElements(timesMs, nullptr);
    if (fPtr && tPtr) {
        std::vector<InputEvent> batch;
        batch.reserve(static_cast<size_t>(n));
        for (jint i = 0; i < n; ++i) {
            const jint base = i * 5;
            InputEvent ev{InputEvent::Type::StylusMotion};
            ev.x = fPtr[base];
            ev.y = fPtr[base + 1];
            ev.pressure = fPtr[base + 2];
            ev.tiltX = fPtr[base + 3];
            ev.tiltY = fPtr[base + 4];
            ev.timeMs = static_cast<uint32_t>(tPtr[i]);
            batch.push_back(std::move(ev));
        }
        gCompositor->enqueueInputBatch(std::move(batch));
    }
    if (fPtr) env->ReleaseFloatArrayElements(packedSamples, fPtr, JNI_ABORT);
    if (tPtr) env->ReleaseIntArrayElements(timesMs, tPtr, JNI_ABORT);
}

JNIEXPORT void JNICALL
Java_org_gimp_android_GimpNativeBridge_nativeStylusUp(JNIEnv *, jobject, jint timeMs) {
    if (!gCompositor) return;
    InputEvent ev{InputEvent::Type::StylusUp};
    ev.timeMs = static_cast<uint32_t>(timeMs);
    gCompositor->enqueueInput(std::move(ev));
}

JNIEXPORT void JNICALL
Java_org_gimp_android_GimpNativeBridge_nativeStylusButton(
    JNIEnv *, jobject, jint button, jboolean pressed, jint timeMs) {
    if (!gCompositor) return;
    InputEvent ev{InputEvent::Type::StylusButton};
    ev.buttonOrKey = static_cast<uint32_t>(button);
    ev.flag = (pressed == JNI_TRUE);
    ev.timeMs = static_cast<uint32_t>(timeMs);
    gCompositor->enqueueInput(std::move(ev));
}

JNIEXPORT void JNICALL
Java_org_gimp_android_GimpNativeBridge_nativeKeyEvent(
    JNIEnv *, jobject, jint keyCode, jboolean pressed, jint metaState, jint unicodeChar, jint timeMs) {
    if (!gCompositor) return;
    InputEvent ev{InputEvent::Type::Key};
    ev.buttonOrKey = static_cast<uint32_t>(keyCode);
    ev.flag = (pressed == JNI_TRUE);
    ev.metaState = metaState;
    ev.unicodeChar = unicodeChar;
    ev.timeMs = static_cast<uint32_t>(timeMs);
    gCompositor->enqueueInput(std::move(ev));
}

JNIEXPORT void JNICALL
Java_org_gimp_android_GimpNativeBridge_nativeCommitText(JNIEnv *env, jobject, jstring text) {
    if (!gCompositor) return;
    InputEvent ev{InputEvent::Type::CommitText};
    ev.text = toStdString(env, text);
    gCompositor->enqueueInput(std::move(ev));
}

JNIEXPORT void JNICALL
Java_org_gimp_android_GimpNativeBridge_nativeSendShortcut(
    JNIEnv *, jobject, jint keyChar, jboolean ctrl, jboolean shift, jboolean alt) {
    if (!gCompositor) return;
    InputEvent ev{InputEvent::Type::Shortcut};
    ev.buttonOrKey = static_cast<uint32_t>(keyChar);
    ev.flag = (ctrl == JNI_TRUE);
    ev.flag2 = (shift == JNI_TRUE);
    ev.flag3 = (alt == JNI_TRUE);
    gCompositor->enqueueInput(std::move(ev));
}

JNIEXPORT void JNICALL
Java_org_gimp_android_GimpNativeBridge_nativeSetClipboardText(JNIEnv *env, jobject, jstring text) {
    if (!gCompositor) return;
    InputEvent ev{InputEvent::Type::ClipboardText};
    ev.text = toStdString(env, text);
    gCompositor->enqueueInput(std::move(ev));
}

JNIEXPORT jstring JNICALL
Java_org_gimp_android_GimpNativeBridge_nativePopOutgoingClipboardText(JNIEnv *env, jobject) {
    if (!gCompositor) return nullptr;
    std::string text;
    if (!gCompositor->popOutgoingClipboardText(text)) return nullptr;
    return env->NewStringUTF(text.c_str());
}

JNIEXPORT jstring JNICALL
Java_org_gimp_android_GimpNativeBridge_nativeGetStatusSummary(JNIEnv *env, jobject) {
    std::string summary = gCompositor ? gCompositor->getStatusSummary() : "Not initialized";
    return env->NewStringUTF(summary.c_str());
}

JNIEXPORT jboolean JNICALL
Java_org_gimp_android_GimpNativeBridge_nativeHasWaylandFrame(JNIEnv *, jobject) {
    return (gCompositor && gCompositor->hasWaylandFrame()) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL
Java_org_gimp_android_GimpNativeBridge_nativeHasOpenPopupOrDialog(JNIEnv *, jobject) {
    return (gCompositor && gCompositor->hasOpenPopupOrDialog()) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL
Java_org_gimp_android_GimpNativeBridge_nativeHasClientExited(JNIEnv *, jobject) {
    return (gCompositor && gCompositor->hasClientExited()) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jint JNICALL
Java_org_gimp_android_GimpNativeBridge_nativeLastClientExitCode(JNIEnv *, jobject) {
    return gCompositor ? gCompositor->lastClientExitCode() : -1;
}

JNIEXPORT jstring JNICALL
Java_org_gimp_android_GimpNativeBridge_nativeGetDiagnosticLogs(JNIEnv *env, jobject) {
    std::string logs = gCompositor ? gCompositor->getDiagnosticLogs() : "Not initialized";
    return env->NewStringUTF(logs.c_str());
}

} // extern "C"
