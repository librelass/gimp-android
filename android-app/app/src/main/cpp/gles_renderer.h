#pragma once

#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <android/native_window.h>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace gimp_android {

struct DirtyPatch {
    int x = 0;
    int y = 0;
    int w = 0;
    int h = 0;
    std::vector<uint8_t> bgraPixels; // tightly packed w * h * 4 premultiplied BGRA8888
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
    bool fullReset = false;   // reallocate / full texture replace
    std::vector<DirtyPatch> patches; // dirty sub-rects to upload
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

    bool initShaders();
    void destroyResources();
    void drawQuad(GLuint texId, float x, float y, float w, float h, bool opaque);
    void drawFallbackBootstrapCanvas(const std::vector<BootstrapStrokePoint> &strokes);

    ANativeWindow *window_ = nullptr;
    EGLDisplay eglDisplay_ = EGL_NO_DISPLAY;
    EGLConfig eglConfig_ = nullptr;
    EGLContext eglContext_ = EGL_NO_CONTEXT;
    EGLSurface eglSurface_ = EGL_NO_SURFACE;

    GLuint program_ = 0;
    GLuint solidProgram_ = 0;
    GLuint vao_ = 0;
    GLuint vbo_ = 0;

    int physWidth_ = 1280;
    int physHeight_ = 800;
    float displayScale_ = 1.5f;

    std::unordered_map<uint64_t, TextureEntry> textures_;
};

} // namespace gimp_android
