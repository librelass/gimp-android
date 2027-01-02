#pragma once

#include "gles_renderer.h"
#include "process_launcher.h"

#include <android/native_window.h>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace gimp_android {

struct InputEvent {
    enum class Type {
        PointerMotion,
        PointerButton,
        PointerScroll,
        TouchDown,
        TouchMotion,
        TouchUp,
        TouchCancel,
        StylusProximityIn,
        StylusProximityOut,
        StylusDown,
        StylusMotion,
        StylusUp,
        StylusButton,
        Key,
        CommitText,
        Shortcut,
        ClipboardText,
        ViewportResize,
        FrameDoneNotify
    };

    Type type;
    int32_t id = 0;
    float x = 0.0f;
    float y = 0.0f;
    float pressure = 0.0f;
    float tiltX = 0.0f;
    float tiltY = 0.0f;
    uint32_t buttonOrKey = 0;
    int32_t metaState = 0;
    int32_t unicodeChar = 0;
    uint32_t timeMs = 0;
    bool flag = false;      // pressed / isEraser / ctrl
    bool flag2 = false;     // shift
    bool flag3 = false;     // alt
    std::string text;
};

struct ClipboardOutbox {
    std::mutex mutex;
    std::string text;
    bool hasNew = false;
};

class WaylandCompositor {
public:
    WaylandCompositor();
    ~WaylandCompositor();

    bool initialize(const LaunchConfig &cfg);
    void shutdown();

    void onSurfaceCreated(ANativeWindow *window, int physW, int physH, float scale);
    void onSurfaceChanged(ANativeWindow *window, int physW, int physH, float scale);
    void onSurfaceDestroyed();

    bool launchClient(const std::string &openFilePath);
    bool isClientRunning() const;
    bool hasClientExited() const { return launcher_.hasExited(); }
    int lastClientExitCode() const { return launcher_.lastExitCode(); }
    bool hasWaylandFrame() const { return hasWaylandFrame_.load(); }
    bool hasOpenPopupOrDialog() const { return hasOverlaySurface_.load(); }
    void setHasOverlaySurface(bool v) { hasOverlaySurface_.store(v); }
    bool openFileInClient(const std::string &filePath);
    void requestSaveAndPause();

    void enqueueInput(InputEvent ev);
    void enqueueInputBatch(std::vector<InputEvent> &&events);
    void setRefreshRateHz(float hz);
    int refreshRateMhz() const { return refreshRateMhz_.load(); }
    bool popOutgoingClipboardText(std::string &outText);
    std::shared_ptr<ClipboardOutbox> clipboardOutbox() const { return clipboardOutbox_; }
    std::string getStatusSummary() const;
    std::string getDiagnosticLogs() const;
    const LaunchConfig &config() const { return config_; }
    void logDiagnostic(const std::string &line) { launcher_.appendLog(line); }

    struct WaylandState;

private:
    void renderLoop();
    void waylandLoop();
    void wakeWaylandLoop();
    void pushRenderSnapshot(std::vector<RenderLayer> &&layers, bool hasClients);

    LaunchConfig config_;
    ProcessLauncher launcher_;
    GlesRenderer renderer_;

    std::atomic<bool> running_{false};
    std::atomic<bool> waylandActive_{false};
    std::atomic<bool> hasWaylandClients_{false};
    std::atomic<bool> hasWaylandFrame_{false};
    std::atomic<bool> hasOverlaySurface_{false};
    std::atomic<int> refreshRateMhz_{60000};

    // Wayland startup readiness handshake (ensures socket w0 is bound before launching GIMP)
    std::mutex wlReadyMutex_;
    std::condition_variable wlReadyCv_;
    bool wlReady_ = false;
    bool wlStartOk_ = false;

    // Viewport state
    mutable std::mutex viewportMutex_;
    ANativeWindow *pendingWindow_ = nullptr;
    bool windowChanged_ = false;
    bool windowDestroyed_ = false;
    int physW_ = 1280;
    int physH_ = 800;
    float displayScale_ = 1.5f;

    // Input queue -> Wayland thread
    std::mutex inputMutex_;
    std::deque<InputEvent> inputQueue_;
    int wakeFd_ = -1;

    // Render snapshot -> GLES thread
    std::mutex renderMutex_;
    std::condition_variable renderCv_;
    std::vector<RenderLayer> latestLayers_;
    std::vector<uint64_t> staleTextures_;
    std::vector<BootstrapStrokePoint> bootstrapStrokes_;
    bool renderDirty_ = true;

    void queueTextureCleanup(uint64_t surfaceId);

    std::thread renderThread_;
    std::thread waylandThread_;

    std::shared_ptr<ClipboardOutbox> clipboardOutbox_ = std::make_shared<ClipboardOutbox>();

    WaylandState *wl_ = nullptr;
};

} // namespace gimp_android
