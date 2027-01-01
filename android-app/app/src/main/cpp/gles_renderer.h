#pragma once

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>
#include <android/native_window.h>
#include <algorithm>
#include <cstdint>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace gimp_android {

struct PixelRect {
    int32_t x0 = 0;
    int32_t y0 = 0;
    int32_t x1 = 0;
    int32_t y1 = 0;
    bool empty = true;

    void add(int32_t x, int32_t y, int32_t w, int32_t h) {
        if (w <= 0 || h <= 0) return;
        int64_t nx1 = static_cast<int64_t>(x) + static_cast<int64_t>(w);
        int64_t ny1 = static_cast<int64_t>(y) + static_cast<int64_t>(h);
        int32_t cx1 = nx1 > 2147483647LL ? 2147483647 : static_cast<int32_t>(nx1);
        int32_t cy1 = ny1 > 2147483647LL ? 2147483647 : static_cast<int32_t>(ny1);
        if (empty) {
            x0 = x;
            y0 = y;
            x1 = cx1;
            y1 = cy1;
            empty = false;
        } else {
            x0 = std::min(x0, x);
            y0 = std::min(y0, y);
            x1 = std::max(x1, cx1);
            y1 = std::max(y1, cy1);
        }
    }

    void reset() {
        empty = true;
        x0 = y0 = x1 = y1 = 0;
    }
};

/**
 * Persistent per-surface pixel backing shared safely between the Wayland thread
 * (single memcpy from wl_shm) and the GLES render thread (direct glTexSubImage2D
 * with GL_UNPACK_ROW_LENGTH). Eliminates per-frame heap allocations, zero-init
 * bandwidth waste, and double-copying on pan/zoom/brush strokes.
 */
struct SurfacePixelStore {
    std::mutex mutex;
    std::unique_ptr<uint8_t[]> pixels;
    size_t capacityBytes = 0;
    int32_t width = 0;
    int32_t height = 0;
    PixelRect dirty;
    bool fullUpload = true;

    void ensureSize(int32_t w, int32_t h) {
        const size_t needed = static_cast<size_t>(w) * static_cast<size_t>(h) * 4u;
        if (needed > capacityBytes) {
            // Allocate without zero-initializing megabytes that will be overwritten immediately
            pixels.reset(new uint8_t[needed]);
            capacityBytes = needed;
        }
        width = w;
        height = h;
    }
};

struct RenderLayer {
    uint64_t surfaceId = 0;
    float x = 0.0f;           // logical X in compositor viewport
    float y = 0.0f;           // logical Y in compositor viewport
    float logicalW = 0.0f;    // logical width
    float logicalH = 0.0f;    // logical height
    int texWidth = 0;         // backing pixel width
    int texHeight = 0;        // backing pixel height
    bool isOpaque = false;    // XRGB8888 vs ARGB8888
    std::shared_ptr<SurfacePixelStore> store;
};

struct BootstrapStrokePoint {
    float x, y, pressure;
    bool isEraser;
};

class GlesRenderer {
public:
    GlesRenderer() = default;
    ~GlesRenderer();

    bool attachWindow(ANativeWindow *window, int physWidth, int physHeight, float displayScale);
    void resize(int physWidth, int physHeight, float displayScale);
    void detachWindow();
    bool isReady() const { return eglSurface_ != EGL_NO_SURFACE; }

    void renderLayers(const std::vector<RenderLayer> &layers,
                      const std::vector<BootstrapStrokePoint> &fallbackStrokes,
                      bool hasWaylandClients);

    void removeSurfaceTexture(uint64_t surfaceId);

    int physWidth() const { return physWidth_; }
    int physHeight() const { return physHeight_; }
    float displayScale() const { return displayScale_; }

private:
    struct TextureEntry {
        GLuint texId = 0;
        int w = 0;
        int h = 0;
    };

    struct PrevLayerLayout {
        uint64_t surfaceId = 0;
        float x = 0.f, y = 0.f, w = 0.f, h = 0.f;
    };

    using SwapWithDamageFn = EGLBoolean (EGLAPIENTRY *)(EGLDisplay, EGLSurface, const EGLint *, EGLint);

    bool initShaders();
    void destroyResources();
    void drawQuad(GLuint texId, float x, float y, float w, float h, bool opaque,
                  float logicalVw, float logicalVh);
    void drawFallbackBootstrapCanvas(const std::vector<BootstrapStrokePoint> &strokes);

    ANativeWindow *window_ = nullptr;
    EGLDisplay eglDisplay_ = EGL_NO_DISPLAY;
    EGLConfig eglConfig_ = nullptr;
    EGLContext eglContext_ = EGL_NO_CONTEXT;
    EGLSurface eglSurface_ = EGL_NO_SURFACE;
    SwapWithDamageFn swapWithDamageFn_ = nullptr;
    bool contextCurrent_ = false;
    bool hadFullSwap_ = false;

    GLuint program_ = 0;
    GLuint solidProgram_ = 0;
    GLuint vao_ = 0;
    GLuint vbo_ = 0;

    // Cached GL uniform locations (avoid per-frame glGetUniformLocation driver calls)
    GLint locRect_ = -1;
    GLint locViewport_ = -1;
    GLint locForceOpaque_ = -1;
    GLint locTex_ = -1;
    GLint locSolidRect_ = -1;
    GLint locSolidViewport_ = -1;
    GLint locSolidColor_ = -1;

    int physWidth_ = 1280;
    int physHeight_ = 800;
    float displayScale_ = 1.5f;

    std::unordered_map<uint64_t, TextureEntry> textures_;
    std::vector<PrevLayerLayout> prevLayout_;
};

} // namespace gimp_android
