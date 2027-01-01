#include "gles_renderer.h"
#include "gimp_log.h"

#include <cmath>
#include <cstring>

namespace gimp_android {

namespace {

const char *kVertexShader = R"GLSL(#version 300 es
layout(location = 0) in vec2 aPos;
layout(location = 1) in vec2 aUv;
uniform vec4 uRect;      // x, y, w, h in logical pixels
uniform vec2 uViewport;  // logical viewport w, h
out vec2 vUv;
void main() {
    vec2 px = uRect.xy + aPos * uRect.zw;
    vec2 ndc = (px / uViewport) * 2.0 - 1.0;
    gl_Position = vec4(ndc.x, -ndc.y, 0.0, 1.0);
    vUv = aUv;
}
)GLSL";

// Wayland wl_shm ARGB8888 / XRGB8888 on little-endian ARM64 is stored in memory as B, G, R, A.
// We upload as GL_RGBA and swizzle .bgra in the fragment shader with zero CPU conversion overhead!
const char *kFragmentShader = R"GLSL(#version 300 es
precision mediump float;
in vec2 vUv;
uniform sampler2D uTex;
uniform float uForceOpaque;
out vec4 fragColor;
void main() {
    vec4 raw = texture(uTex, vUv);
    vec4 bgra = vec4(raw.b, raw.g, raw.r, mix(raw.a, 1.0, uForceOpaque));
    fragColor = bgra;
}
)GLSL";

const char *kSolidVert = R"GLSL(#version 300 es
layout(location = 0) in vec2 aPos;
uniform vec4 uRect;
uniform vec2 uViewport;
void main() {
    vec2 px = uRect.xy + aPos * uRect.zw;
    vec2 ndc = (px / uViewport) * 2.0 - 1.0;
    gl_Position = vec4(ndc.x, -ndc.y, 0.0, 1.0);
}
)GLSL";

const char *kSolidFrag = R"GLSL(#version 300 es
precision mediump float;
uniform vec4 uColor;
out vec4 fragColor;
void main() {
    fragColor = uColor;
}
)GLSL";

GLuint compileShader(GLenum type, const char *src) {
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, nullptr);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char buf[512];
        glGetShaderInfoLog(s, sizeof(buf), nullptr, buf);
        LOGE("Shader compile failed: %s", buf);
        glDeleteShader(s);
        return 0;
    }
    return s;
}

GLuint linkProgram(const char *vs, const char *fs) {
    GLuint v = compileShader(GL_VERTEX_SHADER, vs);
    GLuint f = compileShader(GL_FRAGMENT_SHADER, fs);
    if (!v || !f) return 0;
    GLuint p = glCreateProgram();
    glAttachShader(p, v);
    glAttachShader(p, f);
    glLinkProgram(p);
    glDeleteShader(v);
    glDeleteShader(f);
    GLint ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        char buf[512];
        glGetProgramInfoLog(p, sizeof(buf), nullptr, buf);
        LOGE("Program link failed: %s", buf);
        glDeleteProgram(p);
        return 0;
    }
    return p;
}

} // namespace

GlesRenderer::~GlesRenderer() {
    detachWindow();
}

bool GlesRenderer::attachWindow(ANativeWindow *window, int physWidth, int physHeight, float displayScale) {
    detachWindow();
    if (!window) return false;

    window_ = window;
    ANativeWindow_acquire(window_);
    physWidth_ = physWidth > 0 ? physWidth : ANativeWindow_getWidth(window_);
    physHeight_ = physHeight > 0 ? physHeight : ANativeWindow_getHeight(window_);
    displayScale_ = displayScale > 0.25f ? displayScale : 1.0f;

    eglDisplay_ = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (eglDisplay_ == EGL_NO_DISPLAY) {
        LOGE("eglGetDisplay failed");
        return false;
    }
    if (!eglInitialize(eglDisplay_, nullptr, nullptr)) {
        LOGE("eglInitialize failed");
        return false;
    }

    const EGLint configAttribs[] = {
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT,
        EGL_SURFACE_TYPE, EGL_WINDOW_BIT,
        EGL_RED_SIZE, 8,
        EGL_GREEN_SIZE, 8,
        EGL_BLUE_SIZE, 8,
        EGL_ALPHA_SIZE, 8,
        EGL_NONE
    };
    EGLint numConfigs = 0;
    if (!eglChooseConfig(eglDisplay_, configAttribs, &eglConfig_, 1, &numConfigs) || numConfigs == 0) {
        LOGE("eglChooseConfig failed");
        return false;
    }

    const EGLint ctxAttribs[] = {
        EGL_CONTEXT_CLIENT_VERSION, 3,
        EGL_NONE
    };
    eglContext_ = eglCreateContext(eglDisplay_, eglConfig_, EGL_NO_CONTEXT, ctxAttribs);
    if (eglContext_ == EGL_NO_CONTEXT) {
        LOGE("eglCreateContext failed");
        return false;
    }

    eglSurface_ = eglCreateWindowSurface(eglDisplay_, eglConfig_, window_, nullptr);
    if (eglSurface_ == EGL_NO_SURFACE) {
        LOGE("eglCreateWindowSurface failed");
        return false;
    }

    if (!eglMakeCurrent(eglDisplay_, eglSurface_, eglSurface_, eglContext_)) {
        LOGE("eglMakeCurrent failed");
        return false;
    }
    eglSwapInterval(eglDisplay_, 1);

    if (!initShaders()) {
        return false;
    }

    LOGI("GLES 3.2 renderer ready: %dx%d (scale=%.2f, GPU=%s)",
         physWidth_, physHeight_, displayScale_,
         reinterpret_cast<const char *>(glGetString(GL_RENDERER)));
    return true;
}

void GlesRenderer::resize(int physWidth, int physHeight, float displayScale) {
    if (physWidth > 0) physWidth_ = physWidth;
    if (physHeight > 0) physHeight_ = physHeight;
    if (displayScale > 0.25f) displayScale_ = displayScale;
}

bool GlesRenderer::initShaders() {
    program_ = linkProgram(kVertexShader, kFragmentShader);
    solidProgram_ = linkProgram(kSolidVert, kSolidFrag);
    if (!program_ || !solidProgram_) return false;

    const float quadVerts[] = {
        // pos     uv
        0.f, 0.f,  0.f, 0.f,
        1.f, 0.f,  1.f, 0.f,
        0.f, 1.f,  0.f, 1.f,
        1.f, 1.f,  1.f, 1.f,
    };
    glGenVertexArrays(1, &vao_);
    glGenBuffers(1, &vbo_);
    glBindVertexArray(vao_);
    glBindBuffer(GL_ARRAY_BUFFER, vbo_);
    glBufferData(GL_ARRAY_BUFFER, sizeof(quadVerts), quadVerts, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), reinterpret_cast<void *>(0));
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), reinterpret_cast<void *>(2 * sizeof(float)));
    glBindVertexArray(0);
    return true;
}

void GlesRenderer::destroyResources() {
    if (eglDisplay_ != EGL_NO_DISPLAY && eglContext_ != EGL_NO_CONTEXT) {
        eglMakeCurrent(eglDisplay_, eglSurface_, eglSurface_, eglContext_);
        for (auto &kv : textures_) {
            if (kv.second.texId) glDeleteTextures(1, &kv.second.texId);
        }
        textures_.clear();
        if (vbo_) { glDeleteBuffers(1, &vbo_); vbo_ = 0; }
        if (vao_) { glDeleteVertexArrays(1, &vao_); vao_ = 0; }
        if (program_) { glDeleteProgram(program_); program_ = 0; }
        if (solidProgram_) { glDeleteProgram(solidProgram_); solidProgram_ = 0; }
    }
}

void GlesRenderer::detachWindow() {
    destroyResources();
    if (eglDisplay_ != EGL_NO_DISPLAY) {
        eglMakeCurrent(eglDisplay_, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        if (eglSurface_ != EGL_NO_SURFACE) {
            eglDestroySurface(eglDisplay_, eglSurface_);
            eglSurface_ = EGL_NO_SURFACE;
        }
        if (eglContext_ != EGL_NO_CONTEXT) {
            eglDestroyContext(eglDisplay_, eglContext_);
            eglContext_ = EGL_NO_CONTEXT;
        }
        eglTerminate(eglDisplay_);
        eglDisplay_ = EGL_NO_DISPLAY;
    }
    if (window_) {
        ANativeWindow_release(window_);
        window_ = nullptr;
    }
}

void GlesRenderer::removeSurfaceTexture(uint64_t surfaceId) {
    auto it = textures_.find(surfaceId);
    if (it != textures_.end()) {
        if (eglDisplay_ != EGL_NO_DISPLAY && eglContext_ != EGL_NO_CONTEXT) {
            eglMakeCurrent(eglDisplay_, eglSurface_, eglSurface_, eglContext_);
            if (it->second.texId) glDeleteTextures(1, &it->second.texId);
        }
        textures_.erase(it);
    }
}

void GlesRenderer::renderLayers(const std::vector<RenderLayer> &layers,
                                const std::vector<BootstrapStrokePoint> &fallbackStrokes,
                                bool hasWaylandClients) {
    if (!isReady()) return;
    if (!eglMakeCurrent(eglDisplay_, eglSurface_, eglSurface_, eglContext_)) return;

    glViewport(0, 0, physWidth_, physHeight_);
    glClearColor(0.118f, 0.118f, 0.133f, 1.0f); // GIMP Dark theme backdrop
    glClear(GL_COLOR_BUFFER_BIT);

    glEnable(GL_BLEND);
    // Wayland surfaces are premultiplied alpha
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);

    if (hasWaylandClients && !layers.empty()) {
        for (const auto &layer : layers) {
            if (layer.texWidth <= 0 || layer.texHeight <= 0) continue;

            auto &entry = textures_[layer.surfaceId];
            if (!entry.texId) {
                glGenTextures(1, &entry.texId);
                glBindTexture(GL_TEXTURE_2D, entry.texId);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            } else {
                glBindTexture(GL_TEXTURE_2D, entry.texId);
            }

            if (!layer.patches.empty()) {
                glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
                bool needAlloc = (entry.w != layer.texWidth || entry.h != layer.texHeight || layer.fullReset);
                for (const auto &patch : layer.patches) {
                    if (patch.w <= 0 || patch.h <= 0 || patch.bgraPixels.empty()) continue;
                    if (needAlloc && patch.x == 0 && patch.y == 0 &&
                        patch.w == layer.texWidth && patch.h == layer.texHeight) {
                        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, layer.texWidth, layer.texHeight, 0,
                                     GL_RGBA, GL_UNSIGNED_BYTE, patch.bgraPixels.data());
                        entry.w = layer.texWidth;
                        entry.h = layer.texHeight;
                        needAlloc = false;
                    } else {
                        if (entry.w != layer.texWidth || entry.h != layer.texHeight) {
                            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, layer.texWidth, layer.texHeight, 0,
                                         GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
                            entry.w = layer.texWidth;
                            entry.h = layer.texHeight;
                        }
                        glTexSubImage2D(GL_TEXTURE_2D, 0, patch.x, patch.y, patch.w, patch.h,
                                        GL_RGBA, GL_UNSIGNED_BYTE, patch.bgraPixels.data());
                        needAlloc = false;
                    }
                }
            }

            drawQuad(entry.texId, layer.x, layer.y, layer.logicalW, layer.logicalH, layer.isOpaque);
        }
    }
#ifndef HAVE_WAYLAND_SERVER
    else {
        drawFallbackBootstrapCanvas(fallbackStrokes);
    }
#endif

    eglSwapBuffers(eglDisplay_, eglSurface_);
}

void GlesRenderer::drawQuad(GLuint texId, float x, float y, float w, float h, bool opaque) {
    const float logicalVw = static_cast<float>(physWidth_) / displayScale_;
    const float logicalVh = static_cast<float>(physHeight_) / displayScale_;

    glUseProgram(program_);
    glUniform4f(glGetUniformLocation(program_, "uRect"), x, y, w, h);
    glUniform2f(glGetUniformLocation(program_, "uViewport"), logicalVw, logicalVh);
    glUniform1f(glGetUniformLocation(program_, "uForceOpaque"), opaque ? 1.0f : 0.0f);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, texId);
    glUniform1i(glGetUniformLocation(program_, "uTex"), 0);

    glBindVertexArray(vao_);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glBindVertexArray(0);
}

void GlesRenderer::drawFallbackBootstrapCanvas(const std::vector<BootstrapStrokePoint> &strokes) {
    // Interactive hardware-accelerated stylus pressure verification canvas shown
    // while waiting for Wayland client or in Milestone 1 smoke-test mode.
    const float logicalVw = static_cast<float>(physWidth_) / displayScale_;
    const float logicalVh = static_cast<float>(physHeight_) / displayScale_;

    glUseProgram(solidProgram_);
    glUniform2f(glGetUniformLocation(solidProgram_, "uViewport"), logicalVw, logicalVh);
    glBindVertexArray(vao_);

    // Subtle canvas sheet in center
    const float padX = logicalVw * 0.08f;
    const float padY = logicalVh * 0.08f;
    glUniform4f(glGetUniformLocation(solidProgram_, "uRect"),
                padX, padY, logicalVw - padX * 2.f, logicalVh - padY * 2.f);
    glUniform4f(glGetUniformLocation(solidProgram_, "uColor"), 0.17f, 0.17f, 0.19f, 1.0f);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);

    for (const auto &pt : strokes) {
        const float r = 2.0f + pt.pressure * 18.0f;
        glUniform4f(glGetUniformLocation(solidProgram_, "uRect"),
                    pt.x - r, pt.y - r, r * 2.f, r * 2.f);
        if (pt.isEraser) {
            glUniform4f(glGetUniformLocation(solidProgram_, "uColor"), 0.17f, 0.17f, 0.19f, 1.0f);
        } else {
            glUniform4f(glGetUniformLocation(solidProgram_, "uColor"),
                        0.95f, 0.65f + 0.3f * pt.pressure, 0.15f, 0.9f);
        }
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    }
    glBindVertexArray(0);
}

} // namespace gimp_android
