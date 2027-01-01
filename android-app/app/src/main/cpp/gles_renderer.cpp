#include "gles_renderer.h"
#include "gimp_log.h"

#include <algorithm>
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
// We upload as GL_RGBA and swizzle .bgra in the fragment shader with zero CPU conversion overhead.
const char *kFragmentShader = R"GLSL(#version 300 es
precision mediump float;
in vec2 vUv;
uniform sampler2D uTex;
uniform float uForceOpaque;
out vec4 fragColor;
void main() {
    vec4 raw = texture(uTex, vUv);
    fragColor = vec4(raw.b, raw.g, raw.r, mix(raw.a, 1.0, uForceOpaque));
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

bool hasExtension(const char *exts, const char *needle) {
    if (!exts || !needle) return false;
    const size_t nlen = std::strlen(needle);
    const char *p = exts;
    while ((p = std::strstr(p, needle)) != nullptr) {
        const bool startOk = (p == exts || p[-1] == ' ');
        const bool endOk = (p[nlen] == '\0' || p[nlen] == ' ');
        if (startOk && endOk) return true;
        p += nlen;
    }
    return false;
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
    contextCurrent_ = true;
    hadFullSwap_ = false;
    prevLayout_.clear();
    eglSwapInterval(eglDisplay_, 1);

    const char *eglExts = eglQueryString(eglDisplay_, EGL_EXTENSIONS);
    swapWithDamageFn_ = nullptr;
    if (hasExtension(eglExts, "EGL_KHR_swap_buffers_with_damage")) {
        swapWithDamageFn_ = reinterpret_cast<SwapWithDamageFn>(
            eglGetProcAddress("eglSwapBuffersWithDamageKHR"));
    } else if (hasExtension(eglExts, "EGL_EXT_swap_buffers_with_damage")) {
        swapWithDamageFn_ = reinterpret_cast<SwapWithDamageFn>(
            eglGetProcAddress("eglSwapBuffersWithDamageEXT"));
    }

    if (!initShaders()) {
        return false;
    }

    LOGI("GLES 3.2 renderer ready: %dx%d (scale=%.2f, GPU=%s, swapDamage=%s)",
         physWidth_, physHeight_, displayScale_,
         reinterpret_cast<const char *>(glGetString(GL_RENDERER)),
         swapWithDamageFn_ ? "yes" : "no");
    return true;
}

void GlesRenderer::resize(int physWidth, int physHeight, float displayScale) {
    if (physWidth > 0) physWidth_ = physWidth;
    if (physHeight > 0) physHeight_ = physHeight;
    if (displayScale > 0.25f) displayScale_ = displayScale;
    hadFullSwap_ = false;
    prevLayout_.clear();
}

bool GlesRenderer::initShaders() {
    program_ = linkProgram(kVertexShader, kFragmentShader);
    solidProgram_ = linkProgram(kSolidVert, kSolidFrag);
    if (!program_ || !solidProgram_) return false;

    locRect_ = glGetUniformLocation(program_, "uRect");
    locViewport_ = glGetUniformLocation(program_, "uViewport");
    locForceOpaque_ = glGetUniformLocation(program_, "uForceOpaque");
    locTex_ = glGetUniformLocation(program_, "uTex");

    locSolidRect_ = glGetUniformLocation(solidProgram_, "uRect");
    locSolidViewport_ = glGetUniformLocation(solidProgram_, "uViewport");
    locSolidColor_ = glGetUniformLocation(solidProgram_, "uColor");

    glUseProgram(program_);
    glUniform1i(locTex_, 0);
    glActiveTexture(GL_TEXTURE0);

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
        if (!contextCurrent_) {
            eglMakeCurrent(eglDisplay_, eglSurface_, eglSurface_, eglContext_);
            contextCurrent_ = true;
        }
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
        contextCurrent_ = false;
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
    swapWithDamageFn_ = nullptr;
    hadFullSwap_ = false;
    prevLayout_.clear();
    if (window_) {
        ANativeWindow_release(window_);
        window_ = nullptr;
    }
}

void GlesRenderer::removeSurfaceTexture(uint64_t surfaceId) {
    auto it = textures_.find(surfaceId);
    if (it != textures_.end()) {
        if (eglDisplay_ != EGL_NO_DISPLAY && eglContext_ != EGL_NO_CONTEXT) {
            if (!contextCurrent_) {
                eglMakeCurrent(eglDisplay_, eglSurface_, eglSurface_, eglContext_);
                contextCurrent_ = true;
            }
            if (it->second.texId) glDeleteTextures(1, &it->second.texId);
        }
        textures_.erase(it);
        hadFullSwap_ = false;
    }
}

void GlesRenderer::renderLayers(const std::vector<RenderLayer> &layers,
                                const std::vector<BootstrapStrokePoint> &fallbackStrokes,
                                bool hasWaylandClients) {
    if (!isReady()) return;
    if (!contextCurrent_) {
        if (!eglMakeCurrent(eglDisplay_, eglSurface_, eglSurface_, eglContext_)) return;
        contextCurrent_ = true;
    }

    const float logicalVw = static_cast<float>(physWidth_) / displayScale_;
    const float logicalVh = static_cast<float>(physHeight_) / displayScale_;

    glViewport(0, 0, physWidth_, physHeight_);

    bool fullOpaqueBackdrop = false;
    if (hasWaylandClients && !layers.empty()) {
        const auto &base = layers[0];
        if (base.isOpaque &&
            base.x <= 0.5f && base.y <= 0.5f &&
            base.x + base.logicalW >= logicalVw - 0.5f &&
            base.y + base.logicalH >= logicalVh - 0.5f) {
            fullOpaqueBackdrop = true;
        }
    }
    if (!fullOpaqueBackdrop) {
        glClearColor(0.118f, 0.118f, 0.133f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
    }

    bool blendEnabled = false;
    glDisable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);

    bool frameHasFullDamage = !hadFullSwap_;
    PixelRect screenDamagePhys;
    std::vector<PrevLayerLayout> curLayout;
    curLayout.reserve(layers.size());

    if (hasWaylandClients && !layers.empty()) {
        glUseProgram(program_);
        glUniform2f(locViewport_, logicalVw, logicalVh);
        glActiveTexture(GL_TEXTURE0);
        glBindVertexArray(vao_);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 4);

        for (const auto &layer : layers) {
            if (layer.texWidth <= 0 || layer.texHeight <= 0) continue;

            curLayout.push_back({layer.surfaceId, layer.x, layer.y, layer.logicalW, layer.logicalH});

            auto &entry = textures_[layer.surfaceId];
            bool newlyAllocated = false;
            if (!entry.texId || entry.w != layer.texWidth || entry.h != layer.texHeight) {
                if (entry.texId) {
                    glDeleteTextures(1, &entry.texId);
                }
                glGenTextures(1, &entry.texId);
                glBindTexture(GL_TEXTURE_2D, entry.texId);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
                // Immutable GL_RGBA8 storage lets Mali skip per-draw mipmap/completeness validation
                glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, layer.texWidth, layer.texHeight);
                entry.w = layer.texWidth;
                entry.h = layer.texHeight;
                newlyAllocated = true;
                frameHasFullDamage = true;
            } else {
                glBindTexture(GL_TEXTURE_2D, entry.texId);
            }

            if (layer.store) {
                std::lock_guard<std::mutex> lk(layer.store->mutex);
                const auto *pix = layer.store->pixels.get();
                if (pix && layer.store->width == layer.texWidth && layer.store->height == layer.texHeight) {
                    if (newlyAllocated || layer.store->fullUpload) {
                        glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
                        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, layer.texWidth, layer.texHeight,
                                        GL_RGBA, GL_UNSIGNED_BYTE, pix);
                        layer.store->fullUpload = false;
                        layer.store->dirty.reset();
                        frameHasFullDamage = true;
                    } else if (!layer.store->dirty.empty) {
                        int32_t x0 = std::clamp(layer.store->dirty.x0, 0, layer.texWidth);
                        int32_t y0 = std::clamp(layer.store->dirty.y0, 0, layer.texHeight);
                        int32_t x1 = std::clamp(layer.store->dirty.x1, 0, layer.texWidth);
                        int32_t y1 = std::clamp(layer.store->dirty.y1, 0, layer.texHeight);
                        const int32_t pw = x1 - x0;
                        const int32_t ph = y1 - y0;
                        if (pw > 0 && ph > 0) {
                            // Direct strided GPU upload from persistent pixel store (zero packing copy)
                            glPixelStorei(GL_UNPACK_ROW_LENGTH, layer.texWidth);
                            const uint8_t *srcPtr =
                                pix + (static_cast<size_t>(y0) * static_cast<size_t>(layer.texWidth) +
                                       static_cast<size_t>(x0)) * 4u;
                            glTexSubImage2D(GL_TEXTURE_2D, 0, x0, y0, pw, ph,
                                            GL_RGBA, GL_UNSIGNED_BYTE, srcPtr);
                            glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);

                            // Project buffer damage to physical screen coords for eglSwapBuffersWithDamage
                            const float sx = (layer.logicalW / static_cast<float>(layer.texWidth)) * displayScale_;
                            const float sy = (layer.logicalH / static_cast<float>(layer.texHeight)) * displayScale_;
                            const int32_t px0 = std::max(0, static_cast<int32_t>(std::floor(layer.x * displayScale_ + x0 * sx)) - 2);
                            const int32_t py0 = std::max(0, static_cast<int32_t>(std::floor(layer.y * displayScale_ + y0 * sy)) - 2);
                            const int32_t px1 = std::min(physWidth_, static_cast<int32_t>(std::ceil(layer.x * displayScale_ + x1 * sx)) + 2);
                            const int32_t py1 = std::min(physHeight_, static_cast<int32_t>(std::ceil(layer.y * displayScale_ + y1 * sy)) + 2);
                            screenDamagePhys.add(px0, py0, px1 - px0, py1 - py0);
                        }
                        layer.store->dirty.reset();
                    }
                }
            }

            const bool wantBlend = !layer.isOpaque;
            if (wantBlend != blendEnabled) {
                if (wantBlend) glEnable(GL_BLEND);
                else glDisable(GL_BLEND);
                blendEnabled = wantBlend;
            }

            drawQuad(entry.texId, layer.x, layer.y, layer.logicalW, layer.logicalH,
                     layer.isOpaque, logicalVw, logicalVh);
        }
        glBindVertexArray(0);
    }
#ifndef HAVE_WAYLAND_SERVER
    else {
        glEnable(GL_BLEND);
        drawFallbackBootstrapCanvas(fallbackStrokes);
        frameHasFullDamage = true;
    }
#endif

    bool layoutSame = (curLayout.size() == prevLayout_.size());
    if (layoutSame) {
        for (size_t i = 0; i < curLayout.size(); ++i) {
            if (curLayout[i].surfaceId != prevLayout_[i].surfaceId ||
                std::abs(curLayout[i].x - prevLayout_[i].x) > 0.5f ||
                std::abs(curLayout[i].y - prevLayout_[i].y) > 0.5f ||
                std::abs(curLayout[i].w - prevLayout_[i].w) > 0.5f ||
                std::abs(curLayout[i].h - prevLayout_[i].h) > 0.5f) {
                layoutSame = false;
                break;
            }
        }
    }

    bool swapped = false;
    if (swapWithDamageFn_ && hadFullSwap_ && !frameHasFullDamage && layoutSame && !screenDamagePhys.empty) {
        const int32_t dw = screenDamagePhys.x1 - screenDamagePhys.x0;
        const int32_t dh = screenDamagePhys.y1 - screenDamagePhys.y0;
        const int64_t dmgArea = static_cast<int64_t>(dw) * static_cast<int64_t>(dh);
        const int64_t fullArea = static_cast<int64_t>(physWidth_) * static_cast<int64_t>(physHeight_);
        if (dw > 0 && dh > 0 && dmgArea < (fullArea * 7) / 10) {
            // EGL damage rect uses bottom-left origin
            const EGLint eglRect[4] = {
                screenDamagePhys.x0,
                std::max(0, physHeight_ - screenDamagePhys.y1),
                dw,
                dh
            };
            swapped = (swapWithDamageFn_(eglDisplay_, eglSurface_, eglRect, 1) == EGL_TRUE);
        }
    }
    if (!swapped) {
        eglSwapBuffers(eglDisplay_, eglSurface_);
        hadFullSwap_ = true;
    }

    prevLayout_ = std::move(curLayout);
}

void GlesRenderer::drawQuad(GLuint, float x, float y, float w, float h, bool opaque,
                            float, float) {
    glUniform4f(locRect_, x, y, w, h);
    glUniform1f(locForceOpaque_, opaque ? 1.0f : 0.0f);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}

void GlesRenderer::drawFallbackBootstrapCanvas(const std::vector<BootstrapStrokePoint> &strokes) {
    const float logicalVw = static_cast<float>(physWidth_) / displayScale_;
    const float logicalVh = static_cast<float>(physHeight_) / displayScale_;

    glUseProgram(solidProgram_);
    glUniform2f(locSolidViewport_, logicalVw, logicalVh);
    glBindVertexArray(vao_);

    const float padX = logicalVw * 0.08f;
    const float padY = logicalVh * 0.08f;
    glUniform4f(locSolidRect_, padX, padY, logicalVw - padX * 2.f, logicalVh - padY * 2.f);
    glUniform4f(locSolidColor_, 0.17f, 0.17f, 0.19f, 1.0f);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);

    for (const auto &pt : strokes) {
        const float r = 2.0f + pt.pressure * 18.0f;
        glUniform4f(locSolidRect_, pt.x - r, pt.y - r, r * 2.f, r * 2.f);
        if (pt.isEraser) {
            glUniform4f(locSolidColor_, 0.17f, 0.17f, 0.19f, 1.0f);
        } else {
            glUniform4f(locSolidColor_, 0.95f, 0.65f + 0.3f * pt.pressure, 0.15f, 0.9f);
        }
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    }
    glBindVertexArray(0);
}

} // namespace gimp_android
