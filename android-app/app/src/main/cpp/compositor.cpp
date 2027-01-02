#include "compositor.h"
#include "gimp_log.h"
#include "keymap.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <climits>
#include <cmath>
#include <csignal>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <sys/eventfd.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>
#include <unordered_map>

#ifdef HAVE_WAYLAND_SERVER
#include <wayland-server.h>
#include "xdg-shell-server-protocol.h"
#include "tablet-unstable-v2-server-protocol.h"
#endif

namespace gimp_android {

#ifdef HAVE_WAYLAND_SERVER

namespace {

constexpr uint32_t kModShift = 1u << 0;
constexpr uint32_t kModCaps  = 1u << 1;
constexpr uint32_t kModCtrl  = 1u << 2;
constexpr uint32_t kModAlt   = 1u << 3;
constexpr uint32_t kModSuper = 1u << 6;

struct WlSurfaceState;

struct WlFrameCallback {
    wl_resource *resource = nullptr;
};

struct XdgPositionerState {
    int32_t width = 100;
    int32_t height = 100;
    int32_t anchorX = 0;
    int32_t anchorY = 0;
    int32_t anchorW = 0;
    int32_t anchorH = 0;
    uint32_t anchor = 0;
    uint32_t gravity = 0;
    uint32_t constraintAdjustment = 0;
    int32_t offsetX = 0;
    int32_t offsetY = 0;
};

struct RegionOp {
    bool add = true;
    int32_t x = 0;
    int32_t y = 0;
    int32_t w = 0;
    int32_t h = 0;
};

struct WlRegionState {
    std::vector<RegionOp> ops;
};

struct WlSurfaceState {
    uint64_t id = 0;
    wl_resource *resource = nullptr;
    wl_client *client = nullptr;

    // Pending state (applied on commit)
    wl_resource *pendingBuffer = nullptr;
    bool hasPendingBuffer = false;
    int32_t pendingScale = 1;
    std::vector<wl_resource *> pendingFrameCallbacks;
    bool pendingInputRegionSet = false;
    bool pendingHasInputRegion = false;
    std::vector<RegionOp> pendingInputRegionOps;

    // Damage tracking (surface coords & buffer coords) for fast partial GPU uploads
    PixelRect pendingSurfDmg;
    PixelRect pendingBufDmg;

    // Committed state
    int32_t bufferScale = 1;
    int32_t texW = 0;
    int32_t texH = 0;
    bool isOpaque = false;
    bool mapped = false;
    bool hasInputRegion = false;
    std::vector<RegionOp> inputRegionOps;
    std::shared_ptr<SurfacePixelStore> store = std::make_shared<SurfacePixelStore>();
    std::vector<wl_resource *> activeFrameCallbacks;

    // Role: xdg_toplevel, xdg_popup, subsurface, or cursor
    enum class Role { None, Toplevel, Popup, Subsurface, Cursor };
    Role role = Role::None;

    wl_resource *xdgSurfaceRes = nullptr;
    wl_resource *xdgToplevelRes = nullptr;
    wl_resource *xdgPopupRes = nullptr;
    wl_resource *subsurfaceRes = nullptr;

    WlSurfaceState *parent = nullptr;
    bool initialConfigureSent = false;
    bool dialogClamped = false;
    bool isDialog = false;
    bool userMoved = false;
    bool hasPopupGrab = false;
    std::string title;

    // Logical screen position (relative to parent if subsurface, or absolute if toplevel)
    int32_t x = 0;
    int32_t y = 0;
    // For xdg_popup: configured offset relative to parent's window geometry (geomX, geomY)
    int32_t popupRelGeomX = 0;
    int32_t popupRelGeomY = 0;
    int32_t geomX = 0;
    int32_t geomY = 0;
    int32_t geomW = 0;
    int32_t geomH = 0;
    bool hasGeom = false;

    int32_t logicalWidth() const {
        if (hasGeom && geomW > 0) return geomW;
        return bufferScale > 0 ? (texW / bufferScale) : texW;
    }
    int32_t logicalHeight() const {
        if (hasGeom && geomH > 0) return geomH;
        return bufferScale > 0 ? (texH / bufferScale) : texH;
    }
    bool acceptsInputAt(float lx, float ly) const {
        if (!hasInputRegion) return true;
        bool inside = false;
        for (const auto &op : inputRegionOps) {
            if (lx >= static_cast<float>(op.x) &&
                lx < static_cast<float>(op.x) + static_cast<float>(op.w) &&
                ly >= static_cast<float>(op.y) &&
                ly < static_cast<float>(op.y) + static_cast<float>(op.h)) {
                inside = op.add;
            }
        }
        return inside;
    }
    void absolutePos(float &outX, float &outY) const {
        if (parent) {
            float px = 0.f, py = 0.f;
            parent->absolutePos(px, py);
            if (role == Role::Popup) {
                outX = px + static_cast<float>(parent->geomX + popupRelGeomX - geomX);
                outY = py + static_cast<float>(parent->geomY + popupRelGeomY - geomY);
            } else {
                outX = px + static_cast<float>(x);
                outY = py + static_cast<float>(y);
            }
        } else {
            outX = static_cast<float>(x);
            outY = static_cast<float>(y);
        }
    }
};

struct TabletSeatClient {
    wl_resource *tabletSeatRes = nullptr;
    wl_resource *tabletRes = nullptr;
    wl_resource *penToolRes = nullptr;
    wl_resource *eraserToolRes = nullptr;
    wl_client *client = nullptr;
};

struct DataSourceState {
    wl_resource *resource = nullptr;
    WaylandCompositor::WaylandState *ws = nullptr;
    std::vector<std::string> mimeTypes;
};

struct DataOfferState {
    std::string text;
};

void offer_accept(wl_client *, wl_resource *, uint32_t, const char *) {}
void offer_receive(wl_client *, wl_resource *res, const char *, int32_t fd) {
    auto *offer = static_cast<DataOfferState *>(wl_resource_get_user_data(res));
    if (!offer || fd < 0) {
        if (fd >= 0) close(fd);
        return;
    }
    std::string payload = offer->text;
    std::thread([fd, data = std::move(payload)]() {
        size_t written = 0;
        while (written < data.size()) {
            ssize_t n = write(fd, data.data() + written, data.size() - written);
            if (n <= 0) {
                if (n < 0 && errno == EINTR) continue;
                break;
            }
            written += static_cast<size_t>(n);
        }
        close(fd);
    }).detach();
}
void offer_destroy(wl_client *, wl_resource *res) { wl_resource_destroy(res); }
void offer_finish(wl_client *, wl_resource *) {}
void offer_set_actions(wl_client *, wl_resource *, uint32_t, uint32_t) {}
const struct wl_data_offer_interface kDataOfferIface = {
    offer_accept, offer_receive, offer_destroy, offer_finish, offer_set_actions
};
void offer_destroy_cb(wl_resource *res) {
    delete static_cast<DataOfferState *>(wl_resource_get_user_data(res));
}

} // namespace

struct WaylandCompositor::WaylandState {
    WaylandCompositor *owner = nullptr;
    wl_display *display = nullptr;
    uint64_t nextSurfaceId = 1;

    int logicalW = 1280;
    int logicalH = 800;
    int outputScale = 1;

    // Ordered bottom-to-top Z-order of surfaces
    std::vector<WlSurfaceState *> surfaces;
    std::vector<wl_resource *> outputs;
    std::vector<wl_resource *> pointers;
    std::vector<wl_resource *> keyboards;
    std::vector<wl_resource *> touches;
    std::vector<wl_resource *> dataDevices;
    std::vector<TabletSeatClient> tabletSeats;

    WlSurfaceState *pointerFocus = nullptr;
    WlSurfaceState *keyboardFocus = nullptr;
    WlSurfaceState *stylusFocus = nullptr;
    WlSurfaceState *cursorSurface = nullptr;
    WlSurfaceState *movingSurface = nullptr;
    float moveOffsetX = 0.f;
    float moveOffsetY = 0.f;
    int32_t cursorHotspotX = 0;
    int32_t cursorHotspotY = 0;
    bool cursorVisible = false;
    bool stylusEraserActive = false;
    bool stylusInProx = false;
    bool stylusDown = false;
    bool swallowPointerUntilUp = false;
    bool swallowStylusUntilUp = false;
    uint32_t pointerButtonsDownMask = 0;
    float pointerX = 0.f;
    float pointerY = 0.f;

    uint32_t modsDepressed = 0;
    uint32_t modsLatched = 0;
    uint32_t modsLocked = 0;
    uint32_t modsGroup = 0;

    std::string clipboardText;
    wl_resource *currentClientDataSource = nullptr;
    bool androidClipboardPending = false;
    bool renderSnapshotPending = false;
    bool forceFullReuploadPending = false;

    uint32_t nextSerial() { return wl_display_next_serial(display); }

    void requestRenderSnapshot(bool forceFull = false) {
        renderSnapshotPending = true;
        if (forceFull) forceFullReuploadPending = true;
    }

    void sendAndroidSelectionToClient(wl_client *client) {
        if (!client || clipboardText.empty()) return;
        for (auto *dd : dataDevices) {
            if (wl_resource_get_client(dd) != client) continue;
            wl_resource *offer = wl_resource_create(
                client, &wl_data_offer_interface, wl_resource_get_version(dd), 0);
            if (!offer) continue;
            wl_resource_set_implementation(
                offer, &kDataOfferIface, new DataOfferState{clipboardText}, offer_destroy_cb);
            wl_data_device_send_data_offer(dd, offer);
            wl_data_offer_send_offer(offer, "text/plain;charset=utf-8");
            wl_data_offer_send_offer(offer, "UTF8_STRING");
            wl_data_offer_send_offer(offer, "text/plain");
            wl_data_device_send_selection(dd, offer);
        }
    }

    void sendRenderSnapshot(bool forceFullReupload = false) {
        std::vector<RenderLayer> layers;
        layers.reserve(surfaces.size() + 1);

        auto emitSurface = [&](WlSurfaceState *s, float ax, float ay) {
            if (forceFullReupload && s->store) {
                std::lock_guard<std::mutex> lk(s->store->mutex);
                if (s->store->pixels && s->store->width > 0 && s->store->height > 0) {
                    s->store->fullUpload = true;
                }
            }
            RenderLayer layer;
            layer.surfaceId = s->id;
            layer.x = ax;
            layer.y = ay;
            layer.logicalW = static_cast<float>(s->texW) / static_cast<float>(std::max(1, s->bufferScale));
            layer.logicalH = static_cast<float>(s->texH) / static_cast<float>(std::max(1, s->bufferScale));
            layer.texWidth = s->texW;
            layer.texHeight = s->texH;
            layer.isOpaque = s->isOpaque;
            layer.store = s->store;
            layers.push_back(std::move(layer));
        };

        // Emit toplevels first, then subsurfaces, dialogs, popups, and hover cursor on top
        auto emitRole = [&](WlSurfaceState::Role role, bool dialogsOnly, bool nonDialogsOnly) {
            for (auto *s : surfaces) {
                if (!s->mapped || s->texW <= 0 || s->texH <= 0) continue;
                if (s->role != role) continue;
                if (dialogsOnly && !s->isDialog) continue;
                if (nonDialogsOnly && s->isDialog) continue;

                float ax = 0.f, ay = 0.f;
                s->absolutePos(ax, ay);
                emitSurface(s, ax, ay);
            }
        };

        emitRole(WlSurfaceState::Role::Toplevel, false, true);
        emitRole(WlSurfaceState::Role::Subsurface, false, false);
        emitRole(WlSurfaceState::Role::Toplevel, true, false);
        emitRole(WlSurfaceState::Role::Popup, false, false);
        emitRole(WlSurfaceState::Role::None, false, false);

        if (cursorVisible && cursorSurface && cursorSurface->mapped &&
            cursorSurface->texW > 0 && cursorSurface->texH > 0) {
            emitSurface(cursorSurface,
                        pointerX - static_cast<float>(cursorHotspotX),
                        pointerY - static_cast<float>(cursorHotspotY));
        }

        bool anyOverlay = false;
        for (auto *s : surfaces) {
            if (!s->mapped || s->texW <= 0 || s->texH <= 0) continue;
            if (s->role == WlSurfaceState::Role::Popup ||
                (s->role == WlSurfaceState::Role::Toplevel && s->isDialog)) {
                anyOverlay = true;
                break;
            }
        }
        owner->setHasOverlaySurface(anyOverlay);

        owner->pushRenderSnapshot(std::move(layers), !surfaces.empty());
    }

    void updateDialogMove(float gx, float gy) {
        if (!movingSurface) return;
        int32_t lw = movingSurface->logicalWidth();
        int32_t newX = static_cast<int32_t>(std::round(gx + moveOffsetX));
        int32_t newY = static_cast<int32_t>(std::round(gy + moveOffsetY));
        // Keep the visible window titlebar reachable on screen
        int32_t minX = 64 - lw - movingSurface->geomX;
        int32_t maxX = logicalW - 64 - movingSurface->geomX;
        int32_t minY = -movingSurface->geomY;
        int32_t maxY = std::max(minY, logicalH - 48 - movingSurface->geomY);
        movingSurface->x = std::clamp(newX, minX, std::max(minX, maxX));
        movingSurface->y = std::clamp(newY, minY, maxY);
        requestRenderSnapshot();
    }

    void raiseDialog(WlSurfaceState *s) {
        if (!s || s->role != WlSurfaceState::Role::Toplevel || !s->isDialog) return;
        auto it = std::find(surfaces.begin(), surfaces.end(), s);
        if (it != surfaces.end() && it + 1 != surfaces.end()) {
            surfaces.erase(it);
            surfaces.push_back(s);
            requestRenderSnapshot();
        }
    }

    WlSurfaceState *hitTest(float gx, float gy, float &localX, float &localY) {
        // Check popups top-down, then dialogs top-down, then subsurfaces, then main toplevel
        auto testRole = [&](WlSurfaceState::Role role, bool dialogsOnly, bool nonDialogsOnly) -> WlSurfaceState * {
            for (auto it = surfaces.rbegin(); it != surfaces.rend(); ++it) {
                auto *s = *it;
                if (!s->mapped || s->texW <= 0 || s->texH <= 0) continue;
                if (s->role != role) continue;
                if (dialogsOnly && !s->isDialog) continue;
                if (nonDialogsOnly && s->isDialog) continue;

                float ax = 0.f, ay = 0.f;
                s->absolutePos(ax, ay);
                float lw = static_cast<float>(s->texW) / static_cast<float>(std::max(1, s->bufferScale));
                float lh = static_cast<float>(s->texH) / static_cast<float>(std::max(1, s->bufferScale));
                if (gx >= ax && gx <= ax + lw && gy >= ay && gy <= ay + lh) {
                    float cx = gx - ax;
                    float cy = gy - ay;
                    if (!s->acceptsInputAt(cx, cy)) continue;
                    localX = cx;
                    localY = cy;
                    return s;
                }
            }
            return nullptr;
        };

        if (auto *s = testRole(WlSurfaceState::Role::Popup, false, false)) return s;
        if (auto *s = testRole(WlSurfaceState::Role::Toplevel, true, false)) return s;
        if (auto *s = testRole(WlSurfaceState::Role::Subsurface, false, false)) return s;
        if (auto *s = testRole(WlSurfaceState::Role::Toplevel, false, true)) return s;
        return testRole(WlSurfaceState::Role::None, false, false);
    }

    bool dismissPopupsIfOutside(WlSurfaceState *hit) {
        if (hit && hit->role == WlSurfaceState::Role::Popup) return false;
        std::vector<WlSurfaceState *> toDismiss;
        for (auto *s : surfaces) {
            if (s->role == WlSurfaceState::Role::Popup && s->xdgPopupRes && s->hasPopupGrab) {
                toDismiss.push_back(s);
            }
        }
        for (auto *p : toDismiss) {
            xdg_popup_send_popup_done(p->xdgPopupRes);
            p->hasPopupGrab = false;
        }
        return !toDismiss.empty();
    }

    void setKeyboardFocus(WlSurfaceState *target) {
        if (target && target->role != WlSurfaceState::Role::Toplevel) {
            // Focus parent toplevel if clicking a popup/subsurface
            WlSurfaceState *cur = target;
            while (cur && cur->role != WlSurfaceState::Role::Toplevel) cur = cur->parent;
            if (cur) target = cur;
        }
        if (keyboardFocus == target) return;

        uint32_t serial = nextSerial();
        if (keyboardFocus) {
            for (auto *kb : keyboards) {
                if (wl_resource_get_client(kb) == keyboardFocus->client) {
                    wl_keyboard_send_leave(kb, serial, keyboardFocus->resource);
                }
            }
        }
        keyboardFocus = target;
        if (keyboardFocus) {
            wl_array keys;
            wl_array_init(&keys);
            for (auto *kb : keyboards) {
                if (wl_resource_get_client(kb) == keyboardFocus->client) {
                    wl_keyboard_send_enter(kb, serial, keyboardFocus->resource, &keys);
                    wl_keyboard_send_modifiers(kb, serial, modsDepressed, modsLatched, modsLocked, modsGroup);
                }
            }
            wl_array_release(&keys);
            if (androidClipboardPending && !clipboardText.empty() && currentClientDataSource == nullptr) {
                sendAndroidSelectionToClient(keyboardFocus->client);
            }
        }
    }

    void setPointerFocus(WlSurfaceState *target, float lx, float ly) {
        if (pointerFocus == target) return;
        uint32_t serial = nextSerial();
        if (pointerFocus) {
            for (auto *p : pointers) {
                if (wl_resource_get_client(p) == pointerFocus->client) {
                    wl_pointer_send_leave(p, serial, pointerFocus->resource);
                    if (wl_resource_get_version(p) >= WL_POINTER_FRAME_SINCE_VERSION)
                        wl_pointer_send_frame(p);
                }
            }
        }
        pointerFocus = target;
        if (pointerFocus) {
            for (auto *p : pointers) {
                if (wl_resource_get_client(p) == pointerFocus->client) {
                    wl_pointer_send_enter(p, serial, pointerFocus->resource,
                                          wl_fixed_from_double(lx), wl_fixed_from_double(ly));
                    if (wl_resource_get_version(p) >= WL_POINTER_FRAME_SINCE_VERSION)
                        wl_pointer_send_frame(p);
                }
            }
        }
    }

    void configureToplevel(WlSurfaceState *s) {
        if (!s->xdgToplevelRes || !s->xdgSurfaceRes) return;
        wl_array states;
        wl_array_init(&states);
        auto addState = [&](uint32_t st) {
            auto *p = static_cast<uint32_t *>(wl_array_add(&states, sizeof(uint32_t)));
            *p = st;
        };

        int32_t targetW = 0;
        int32_t targetH = 0;
        if (!s->isDialog) {
            addState(XDG_TOPLEVEL_STATE_MAXIMIZED);
            addState(XDG_TOPLEVEL_STATE_ACTIVATED);
            targetW = logicalW;
            targetH = logicalH;
            s->x = 0;
            s->y = 0;
        } else {
            addState(XDG_TOPLEVEL_STATE_ACTIVATED);
            targetW = 0;
            targetH = 0;
        }

        xdg_toplevel_send_configure(s->xdgToplevelRes, targetW, targetH, &states);
        wl_array_release(&states);
        xdg_surface_send_configure(s->xdgSurfaceRes, nextSerial());
        s->initialConfigureSent = true;
    }

    void sendModifiers() {
        if (!keyboardFocus) return;
        uint32_t serial = nextSerial();
        for (auto *kb : keyboards) {
            if (wl_resource_get_client(kb) == keyboardFocus->client) {
                wl_keyboard_send_modifiers(kb, serial, modsDepressed, modsLatched, modsLocked, modsGroup);
            }
        }
    }

    void sendKeyEvdev(uint32_t evdev, bool pressed, uint32_t timeMs) {
        if (!keyboardFocus) {
            // Auto-focus top-most mapped toplevel
            for (auto it = surfaces.rbegin(); it != surfaces.rend(); ++it) {
                if ((*it)->mapped && (*it)->role == WlSurfaceState::Role::Toplevel) {
                    setKeyboardFocus(*it);
                    break;
                }
            }
        }
        if (!keyboardFocus || evdev == 0) return;

        // Track depressed modifier bitmask for XKB
        uint32_t modBit = 0;
        if (evdev == 42 || evdev == 54) modBit = kModShift;
        else if (evdev == 29 || evdev == 97) modBit = kModCtrl;
        else if (evdev == 56 || evdev == 100) modBit = kModAlt;
        else if (evdev == 125 || evdev == 126) modBit = kModSuper;
        else if (evdev == 58 && pressed) modsLocked ^= kModCaps;

        uint32_t serial = nextSerial();
        for (auto *kb : keyboards) {
            if (wl_resource_get_client(kb) == keyboardFocus->client) {
                wl_keyboard_send_key(kb, serial, timeMs, evdev,
                                     pressed ? WL_KEYBOARD_KEY_STATE_PRESSED : WL_KEYBOARD_KEY_STATE_RELEASED);
            }
        }
        if (modBit != 0) {
            if (pressed) modsDepressed |= modBit;
            else modsDepressed &= ~modBit;
            sendModifiers();
        } else if (evdev == 58 && pressed) {
            sendModifiers();
        }
    }

    void flushFrameCallbacks() {
        auto nowMs = static_cast<uint32_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now().time_since_epoch()).count());
        for (auto *s : surfaces) {
            if (s->activeFrameCallbacks.empty()) continue;
            auto cbs = std::move(s->activeFrameCallbacks);
            s->activeFrameCallbacks.clear();
            for (auto *cb : cbs) {
                wl_callback_send_done(cb, nowMs);
                wl_resource_destroy(cb);
            }
        }
    }

    void removeSurface(WlSurfaceState *s) {
        if (pointerFocus == s) {
            pointerFocus = nullptr;
            pointerButtonsDownMask = 0;
        }
        if (keyboardFocus == s) keyboardFocus = nullptr;
        if (stylusFocus == s) stylusFocus = nullptr;
        if (cursorSurface == s) cursorSurface = nullptr;
        if (movingSurface == s) movingSurface = nullptr;
        for (auto *other : surfaces) {
            if (other->parent == s) other->parent = nullptr;
        }
        // Detach user_data on child resources so late client destroys never dereference freed s
        if (s->xdgSurfaceRes) wl_resource_set_user_data(s->xdgSurfaceRes, nullptr);
        if (s->xdgToplevelRes) wl_resource_set_user_data(s->xdgToplevelRes, nullptr);
        if (s->xdgPopupRes) wl_resource_set_user_data(s->xdgPopupRes, nullptr);
        if (s->subsurfaceRes) wl_resource_set_user_data(s->subsurfaceRes, nullptr);
        for (auto *cb : s->pendingFrameCallbacks) wl_resource_set_user_data(cb, nullptr);
        for (auto *cb : s->activeFrameCallbacks) wl_resource_set_user_data(cb, nullptr);

        surfaces.erase(std::remove(surfaces.begin(), surfaces.end(), s), surfaces.end());
        owner->queueTextureCleanup(s->id);
        delete s;
        requestRenderSnapshot();
    }

    void handleInput(const InputEvent &ev) {
        switch (ev.type) {
            case InputEvent::Type::ViewportResize: {
                logicalW = std::max(320, static_cast<int>(std::round(ev.x)));
                logicalH = std::max(240, static_cast<int>(std::round(ev.y)));
                outputScale = (ev.pressure >= 1.75f) ? 2 : 1;
                const int refreshMhz = owner->refreshRateMhz();
                for (auto *out : outputs) {
                    wl_output_send_mode(out, WL_OUTPUT_MODE_CURRENT | WL_OUTPUT_MODE_PREFERRED,
                                        logicalW * outputScale, logicalH * outputScale, refreshMhz);
                    if (wl_resource_get_version(out) >= WL_OUTPUT_SCALE_SINCE_VERSION)
                        wl_output_send_scale(out, outputScale);
                    if (wl_resource_get_version(out) >= WL_OUTPUT_DONE_SINCE_VERSION)
                        wl_output_send_done(out);
                }
                for (auto *s : surfaces) {
                    if (s->role == WlSurfaceState::Role::Toplevel && !s->isDialog) {
                        configureToplevel(s);
                    }
                }
                if (ev.flag) {
                    // New ANativeWindow attached (e.g. after returning from background or SAF picker)
                    requestRenderSnapshot(true);
                }
                break;
            }
            case InputEvent::Type::FrameDoneNotify:
                flushFrameCallbacks();
                break;

            case InputEvent::Type::PointerMotion: {
                pointerX = ev.x;
                pointerY = ev.y;
                if (movingSurface) {
                    updateDialogMove(ev.x, ev.y);
                    break;
                }
                if (swallowPointerUntilUp) {
                    break;
                }
                bool wantCursor = ev.flag; // true for hardware mouse hover, false for finger touch
                bool cursorChanged = (cursorVisible != wantCursor);
                cursorVisible = wantCursor;
                float lx = 0.f, ly = 0.f;
                // Standard Wayland implicit pointer grab while any pointer button is held down
                if (pointerButtonsDownMask != 0 && pointerFocus) {
                    float ax = 0.f, ay = 0.f;
                    pointerFocus->absolutePos(ax, ay);
                    lx = ev.x - ax;
                    ly = ev.y - ay;
                } else {
                    auto *hit = hitTest(ev.x, ev.y, lx, ly);
                    setPointerFocus(hit, lx, ly);
                }
                if (pointerFocus) {
                    for (auto *p : pointers) {
                        if (wl_resource_get_client(p) == pointerFocus->client) {
                            wl_pointer_send_motion(p, ev.timeMs, wl_fixed_from_double(lx), wl_fixed_from_double(ly));
                            if (wl_resource_get_version(p) >= WL_POINTER_FRAME_SINCE_VERSION)
                                wl_pointer_send_frame(p);
                        }
                    }
                }
                if ((cursorVisible || cursorChanged) && cursorSurface && cursorSurface->mapped) {
                    requestRenderSnapshot();
                }
                break;
            }
            case InputEvent::Type::PointerButton: {
                const uint32_t btnBit = 1u << (ev.buttonOrKey & 31u);
                if (!ev.flag) {
                    pointerButtonsDownMask &= ~btnBit;
                    if (movingSurface && pointerButtonsDownMask == 0) {
                        movingSurface = nullptr;
                    }
                    if (swallowPointerUntilUp) {
                        if (pointerButtonsDownMask == 0) swallowPointerUntilUp = false;
                        break;
                    }
                } else {
                    float lx = 0.f, ly = 0.f;
                    auto *hit = hitTest(pointerX, pointerY, lx, ly);
                    if (dismissPopupsIfOutside(hit)) {
                        // Consume the tap that dismissed a grabbing popup so it never paints a dot
                        swallowPointerUntilUp = true;
                        break;
                    }
                    pointerButtonsDownMask |= btnBit;
                    if (hit) {
                        raiseDialog(hit);
                        setKeyboardFocus(hit);
                    }
                    setPointerFocus(hit, lx, ly);
                }
                if (pointerFocus) {
                    uint32_t serial = nextSerial();
                    for (auto *p : pointers) {
                        if (wl_resource_get_client(p) == pointerFocus->client) {
                            wl_pointer_send_button(p, serial, ev.timeMs, ev.buttonOrKey,
                                                   ev.flag ? WL_POINTER_BUTTON_STATE_PRESSED : WL_POINTER_BUTTON_STATE_RELEASED);
                            if (wl_resource_get_version(p) >= WL_POINTER_FRAME_SINCE_VERSION)
                                wl_pointer_send_frame(p);
                        }
                    }
                }
                if (!ev.flag && pointerButtonsDownMask == 0) {
                    float lx = 0.f, ly = 0.f;
                    auto *hit = hitTest(pointerX, pointerY, lx, ly);
                    setPointerFocus(hit, lx, ly);
                }
                break;
            }
            case InputEvent::Type::PointerScroll: {
                if (pointerFocus) {
                    for (auto *p : pointers) {
                        if (wl_resource_get_client(p) == pointerFocus->client) {
                            if (std::abs(ev.y) > 0.01f) {
                                wl_pointer_send_axis(p, ev.timeMs, WL_POINTER_AXIS_VERTICAL_SCROLL, wl_fixed_from_double(ev.y));
                            }
                            if (std::abs(ev.x) > 0.01f) {
                                wl_pointer_send_axis(p, ev.timeMs, WL_POINTER_AXIS_HORIZONTAL_SCROLL, wl_fixed_from_double(ev.x));
                            }
                            if (wl_resource_get_version(p) >= WL_POINTER_FRAME_SINCE_VERSION)
                                wl_pointer_send_frame(p);
                        }
                    }
                }
                break;
            }

            // Native Wayland zwp_tablet_v2 stylus delivery (pressure + tilt + hover + eraser)
            case InputEvent::Type::StylusProximityIn: {
                pointerX = ev.x;
                pointerY = ev.y;
                cursorVisible = true;
                float lx = 0.f, ly = 0.f;
                auto *hit = hitTest(ev.x, ev.y, lx, ly);
                if (stylusFocus && (stylusFocus != hit || stylusEraserActive != ev.flag)) {
                    for (auto &ts : tabletSeats) {
                        if (ts.client == stylusFocus->client) {
                            wl_resource *tool = stylusEraserActive ? ts.eraserToolRes : ts.penToolRes;
                            if (tool) {
                                zwp_tablet_tool_v2_send_proximity_out(tool);
                                zwp_tablet_tool_v2_send_frame(tool, ev.timeMs);
                            }
                        }
                    }
                }
                stylusEraserActive = ev.flag;
                stylusFocus = hit;
                stylusInProx = (hit != nullptr);
                if (hit) {
                    uint32_t serial = nextSerial();
                    for (auto &ts : tabletSeats) {
                        if (ts.client == hit->client && ts.tabletRes) {
                            wl_resource *tool = stylusEraserActive ? ts.eraserToolRes : ts.penToolRes;
                            if (!tool) continue;
                            zwp_tablet_tool_v2_send_proximity_in(tool, serial, ts.tabletRes, hit->resource);
                            zwp_tablet_tool_v2_send_motion(tool, wl_fixed_from_double(lx), wl_fixed_from_double(ly));
                            zwp_tablet_tool_v2_send_frame(tool, ev.timeMs);
                        }
                    }
                }
                if (cursorSurface && cursorSurface->mapped) {
                    requestRenderSnapshot();
                }
                break;
            }
            case InputEvent::Type::StylusMotion: {
                pointerX = ev.x;
                pointerY = ev.y;
                if (movingSurface) {
                    updateDialogMove(ev.x, ev.y);
                    break;
                }
                if (swallowStylusUntilUp) {
                    break;
                }
                cursorVisible = true;
                float lx = 0.f, ly = 0.f;
                auto *hit = stylusDown && stylusFocus ? stylusFocus : hitTest(ev.x, ev.y, lx, ly);
                if (stylusDown && stylusFocus) {
                    float ax = 0.f, ay = 0.f;
                    stylusFocus->absolutePos(ax, ay);
                    lx = ev.x - ax;
                    ly = ev.y - ay;
                }
                if (!stylusDown && hit != stylusFocus) {
                    // Surface transition while hovering
                    if (stylusFocus) {
                        for (auto &ts : tabletSeats) {
                            if (ts.client == stylusFocus->client) {
                                wl_resource *tool = stylusEraserActive ? ts.eraserToolRes : ts.penToolRes;
                                if (tool) {
                                    zwp_tablet_tool_v2_send_proximity_out(tool);
                                    zwp_tablet_tool_v2_send_frame(tool, ev.timeMs);
                                }
                            }
                        }
                    }
                    stylusFocus = hit;
                    if (stylusFocus) {
                        uint32_t serial = nextSerial();
                        for (auto &ts : tabletSeats) {
                            if (ts.client == stylusFocus->client && ts.tabletRes) {
                                wl_resource *tool = stylusEraserActive ? ts.eraserToolRes : ts.penToolRes;
                                if (tool) {
                                    zwp_tablet_tool_v2_send_proximity_in(tool, serial, ts.tabletRes, stylusFocus->resource);
                                }
                            }
                        }
                    }
                }
                if (stylusFocus) {
                    uint32_t pressInt = static_cast<uint32_t>(std::clamp(ev.pressure, 0.0f, 1.0f) * 65535.0f);
                    for (auto &ts : tabletSeats) {
                        if (ts.client == stylusFocus->client) {
                            wl_resource *tool = stylusEraserActive ? ts.eraserToolRes : ts.penToolRes;
                            if (!tool) continue;
                            zwp_tablet_tool_v2_send_motion(tool, wl_fixed_from_double(lx), wl_fixed_from_double(ly));
                            zwp_tablet_tool_v2_send_pressure(tool, pressInt);
                            zwp_tablet_tool_v2_send_tilt(tool, wl_fixed_from_double(ev.tiltX), wl_fixed_from_double(ev.tiltY));
                            zwp_tablet_tool_v2_send_frame(tool, ev.timeMs);
                        }
                    }
                }
                // Only request a cursor-only redraw while hovering; during active strokes,
                // GIMP commits canvas frames directly so cursor-only swaps never steal VSync slots.
                if (!stylusDown && cursorSurface && cursorSurface->mapped) {
                    requestRenderSnapshot();
                }
                break;
            }
            case InputEvent::Type::StylusDown: {
                pointerX = ev.x;
                pointerY = ev.y;
                float lx = 0.f, ly = 0.f;
                auto *hit = hitTest(ev.x, ev.y, lx, ly);
                if (dismissPopupsIfOutside(hit)) {
                    // Consume the tap that dismissed a grabbing popup so stylus never leaves an accidental dot
                    swallowStylusUntilUp = true;
                    break;
                }
                if (hit) {
                    raiseDialog(hit);
                    setKeyboardFocus(hit);
                }
                if (hit && hit != stylusFocus) {
                    if (stylusFocus) {
                        for (auto &ts : tabletSeats) {
                            if (ts.client == stylusFocus->client) {
                                wl_resource *tool = stylusEraserActive ? ts.eraserToolRes : ts.penToolRes;
                                if (tool) {
                                    zwp_tablet_tool_v2_send_proximity_out(tool);
                                    zwp_tablet_tool_v2_send_frame(tool, ev.timeMs);
                                }
                            }
                        }
                    }
                    stylusFocus = hit;
                    uint32_t serial = nextSerial();
                    for (auto &ts : tabletSeats) {
                        if (ts.client == stylusFocus->client && ts.tabletRes) {
                            wl_resource *tool = stylusEraserActive ? ts.eraserToolRes : ts.penToolRes;
                            if (tool) zwp_tablet_tool_v2_send_proximity_in(tool, serial, ts.tabletRes, stylusFocus->resource);
                        }
                    }
                }
                stylusDown = (stylusFocus != nullptr);
                if (stylusFocus) {
                    uint32_t serial = nextSerial();
                    uint32_t pressInt = static_cast<uint32_t>(std::clamp(ev.pressure, 0.01f, 1.0f) * 65535.0f);
                    for (auto &ts : tabletSeats) {
                        if (ts.client == stylusFocus->client) {
                            wl_resource *tool = stylusEraserActive ? ts.eraserToolRes : ts.penToolRes;
                            if (!tool) continue;
                            zwp_tablet_tool_v2_send_motion(tool, wl_fixed_from_double(lx), wl_fixed_from_double(ly));
                            zwp_tablet_tool_v2_send_pressure(tool, pressInt);
                            zwp_tablet_tool_v2_send_tilt(tool, wl_fixed_from_double(ev.tiltX), wl_fixed_from_double(ev.tiltY));
                            zwp_tablet_tool_v2_send_down(tool, serial);
                            zwp_tablet_tool_v2_send_frame(tool, ev.timeMs);
                        }
                    }
                }
                break;
            }
            case InputEvent::Type::StylusUp: {
                stylusDown = false;
                if (movingSurface) {
                    movingSurface = nullptr;
                }
                if (swallowStylusUntilUp) {
                    swallowStylusUntilUp = false;
                    break;
                }
                if (stylusFocus) {
                    for (auto &ts : tabletSeats) {
                        if (ts.client == stylusFocus->client) {
                            wl_resource *tool = stylusEraserActive ? ts.eraserToolRes : ts.penToolRes;
                            if (!tool) continue;
                            zwp_tablet_tool_v2_send_pressure(tool, 0);
                            zwp_tablet_tool_v2_send_up(tool);
                            zwp_tablet_tool_v2_send_frame(tool, ev.timeMs);
                        }
                    }
                }
                break;
            }
            case InputEvent::Type::StylusProximityOut: {
                stylusInProx = false;
                stylusDown = false;
                swallowStylusUntilUp = false;
                if (movingSurface) movingSurface = nullptr;
                bool hadCursor = cursorVisible;
                cursorVisible = false;
                if (stylusFocus) {
                    for (auto &ts : tabletSeats) {
                        if (ts.client == stylusFocus->client) {
                            wl_resource *tool = stylusEraserActive ? ts.eraserToolRes : ts.penToolRes;
                            if (!tool) continue;
                            zwp_tablet_tool_v2_send_proximity_out(tool);
                            zwp_tablet_tool_v2_send_frame(tool, ev.timeMs);
                        }
                    }
                    stylusFocus = nullptr;
                }
                if (hadCursor && cursorSurface && cursorSurface->mapped) {
                    requestRenderSnapshot();
                }
                break;
            }
            case InputEvent::Type::StylusButton: {
                if (stylusFocus) {
                    uint32_t serial = nextSerial();
                    for (auto &ts : tabletSeats) {
                        if (ts.client == stylusFocus->client) {
                            wl_resource *tool = stylusEraserActive ? ts.eraserToolRes : ts.penToolRes;
                            if (!tool) continue;
                            zwp_tablet_tool_v2_send_button(
                                tool, serial, ev.buttonOrKey,
                                ev.flag ? ZWP_TABLET_TOOL_V2_BUTTON_STATE_PRESSED : ZWP_TABLET_TOOL_V2_BUTTON_STATE_RELEASED);
                            zwp_tablet_tool_v2_send_frame(tool, ev.timeMs);
                        }
                    }
                }
                break;
            }
            case InputEvent::Type::Key: {
                uint32_t evdev = androidKeyCodeToEvdev(static_cast<int>(ev.buttonOrKey));
                bool needSynthShift = false;
                if (evdev == 0 && ev.unicodeChar >= 32 && ev.unicodeChar < 127) {
                    asciiToEvdev(static_cast<char>(ev.unicodeChar), evdev, needSynthShift);
                }
                if (evdev != 0) {
                    if (needSynthShift && ev.flag && !(modsDepressed & kModShift)) {
                        sendKeyEvdev(42, true, ev.timeMs);
                        sendKeyEvdev(evdev, true, ev.timeMs);
                        sendKeyEvdev(evdev, false, ev.timeMs);
                        sendKeyEvdev(42, false, ev.timeMs);
                    } else if (!(needSynthShift && !ev.flag)) {
                        sendKeyEvdev(evdev, ev.flag, ev.timeMs);
                    }
                }
                break;
            }
            case InputEvent::Type::CommitText: {
                for (char c : ev.text) {
                    uint32_t code = 0;
                    bool shift = false;
                    if (asciiToEvdev(c, code, shift)) {
                        bool synthShift = shift && !(modsDepressed & kModShift);
                        if (synthShift) sendKeyEvdev(42, true, ev.timeMs);
                        sendKeyEvdev(code, true, ev.timeMs);
                        sendKeyEvdev(code, false, ev.timeMs);
                        if (synthShift) sendKeyEvdev(42, false, ev.timeMs);
                    }
                }
                break;
            }
            case InputEvent::Type::Shortcut: {
                uint32_t code = 0;
                bool dummyShift = false;
                if (asciiToEvdev(static_cast<char>(ev.buttonOrKey), code, dummyShift)) {
                    bool addCtrl  = ev.flag  && !(modsDepressed & kModCtrl);
                    bool addShift = ev.flag2 && !(modsDepressed & kModShift);
                    bool addAlt   = ev.flag3 && !(modsDepressed & kModAlt);
                    if (addCtrl)  sendKeyEvdev(29, true, ev.timeMs);
                    if (addShift) sendKeyEvdev(42, true, ev.timeMs);
                    if (addAlt)   sendKeyEvdev(56, true, ev.timeMs);
                    sendKeyEvdev(code, true, ev.timeMs);
                    sendKeyEvdev(code, false, ev.timeMs);
                    if (addAlt)   sendKeyEvdev(56, false, ev.timeMs);
                    if (addShift) sendKeyEvdev(42, false, ev.timeMs);
                    if (addCtrl)  sendKeyEvdev(29, false, ev.timeMs);
                }
                break;
            }
            case InputEvent::Type::ClipboardText:
                if (ev.text != clipboardText || currentClientDataSource != nullptr || !androidClipboardPending) {
                    clipboardText = ev.text;
                    androidClipboardPending = !clipboardText.empty();
                    if (currentClientDataSource) {
                        wl_data_source_send_cancelled(currentClientDataSource);
                        currentClientDataSource = nullptr;
                    }
                    if (keyboardFocus && androidClipboardPending) {
                        sendAndroidSelectionToClient(keyboardFocus->client);
                    }
                }
                break;
            default:
                break;
        }
    }
};

// ---------------- Wayland Protocol Interface Implementations ----------------

namespace {

using WS = WaylandCompositor::WaylandState;

// Helper to access WS cleanly from surface callbacks
WS *gActiveWs = nullptr;

void frame_cb_destroyed(wl_resource *cb) {
    auto *s = static_cast<WlSurfaceState *>(wl_resource_get_user_data(cb));
    if (!s) return;
    s->pendingFrameCallbacks.erase(
        std::remove(s->pendingFrameCallbacks.begin(), s->pendingFrameCallbacks.end(), cb),
        s->pendingFrameCallbacks.end());
    s->activeFrameCallbacks.erase(
        std::remove(s->activeFrameCallbacks.begin(), s->activeFrameCallbacks.end(), cb),
        s->activeFrameCallbacks.end());
}

// wl_surface
void surface_destroy(wl_client *, wl_resource *res) { wl_resource_destroy(res); }
void surface_attach(wl_client *, wl_resource *res, wl_resource *buf, int32_t, int32_t) {
    auto *s = static_cast<WlSurfaceState *>(wl_resource_get_user_data(res));
    if (!s) return;
    s->pendingBuffer = buf;
    s->hasPendingBuffer = true;
}
void surface_damage(wl_client *, wl_resource *res, int32_t x, int32_t y, int32_t w, int32_t h) {
    auto *s = static_cast<WlSurfaceState *>(wl_resource_get_user_data(res));
    if (s) s->pendingSurfDmg.add(x, y, w, h);
}
void surface_frame(wl_client *client, wl_resource *res, uint32_t cbId) {
    auto *s = static_cast<WlSurfaceState *>(wl_resource_get_user_data(res));
    if (!s) return;
    wl_resource *cb = wl_resource_create(client, &wl_callback_interface, 1, cbId);
    if (cb) {
        wl_resource_set_implementation(cb, nullptr, s, frame_cb_destroyed);
        s->pendingFrameCallbacks.push_back(cb);
    }
}
void surface_set_opaque_region(wl_client *, wl_resource *, wl_resource *) {}
void surface_set_input_region(wl_client *, wl_resource *res, wl_resource *regRes) {
    auto *s = static_cast<WlSurfaceState *>(wl_resource_get_user_data(res));
    if (!s) return;
    s->pendingInputRegionSet = true;
    if (regRes == nullptr) {
        // Wayland spec: NULL region resets input region to infinite (whole surface)
        s->pendingHasInputRegion = false;
        s->pendingInputRegionOps.clear();
    } else {
        auto *r = static_cast<WlRegionState *>(wl_resource_get_user_data(regRes));
        s->pendingHasInputRegion = true;
        s->pendingInputRegionOps = r ? r->ops : std::vector<RegionOp>{};
    }
}

void surface_commit_impl(wl_client *, wl_resource *res) {
    auto *s = static_cast<WlSurfaceState *>(wl_resource_get_user_data(res));
    WS *ws = gActiveWs;
    if (!s || !ws) return;

    s->bufferScale = std::max(1, s->pendingScale);
    if (s->pendingInputRegionSet) {
        s->hasInputRegion = s->pendingHasInputRegion;
        s->inputRegionOps = s->pendingInputRegionOps;
        s->pendingInputRegionSet = false;
    }
    for (auto *cb : s->pendingFrameCallbacks) s->activeFrameCallbacks.push_back(cb);
    s->pendingFrameCallbacks.clear();

    if (s->role == WlSurfaceState::Role::Toplevel && !s->initialConfigureSent) {
        ws->configureToplevel(s);
    }

    if (s->hasPendingBuffer) {
        s->hasPendingBuffer = false;
        if (s->pendingBuffer == nullptr) {
            s->mapped = false;
            ws->requestRenderSnapshot();
            return;
        }
        wl_shm_buffer *shm = wl_shm_buffer_get(s->pendingBuffer);
        if (shm) {
            wl_shm_buffer_begin_access(shm);
            int32_t w = wl_shm_buffer_get_width(shm);
            int32_t h = wl_shm_buffer_get_height(shm);
            int32_t stride = wl_shm_buffer_get_stride(shm);
            uint32_t fmt = wl_shm_buffer_get_format(shm);
            const auto *src = static_cast<const uint8_t *>(wl_shm_buffer_get_data(shm));

            PixelRect dmg = s->pendingBufDmg;
            if (!s->pendingSurfDmg.empty) {
                int32_t sc = std::max(1, s->bufferScale);
                int64_t sx0 = static_cast<int64_t>(s->pendingSurfDmg.x0) * sc;
                int64_t sy0 = static_cast<int64_t>(s->pendingSurfDmg.y0) * sc;
                int64_t sx1 = static_cast<int64_t>(s->pendingSurfDmg.x1) * sc;
                int64_t sy1 = static_cast<int64_t>(s->pendingSurfDmg.y1) * sc;
                int32_t cx0 = static_cast<int32_t>(std::clamp<int64_t>(sx0, 0, w));
                int32_t cy0 = static_cast<int32_t>(std::clamp<int64_t>(sy0, 0, h));
                int32_t cx1 = static_cast<int32_t>(std::clamp<int64_t>(sx1, 0, w));
                int32_t cy1 = static_cast<int32_t>(std::clamp<int64_t>(sy1, 0, h));
                dmg.add(cx0, cy0, cx1 - cx0, cy1 - cy0);
            }
            s->pendingSurfDmg.reset();
            s->pendingBufDmg.reset();

            const bool sizeChanged = (w != s->texW || h != s->texH ||
                                      !s->store || s->store->width != w || s->store->height != h);
            s->texW = w;
            s->texH = h;
            s->isOpaque = (fmt == WL_SHM_FORMAT_XRGB8888);

            bool isFull = sizeChanged || !s->mapped || dmg.empty;
            int32_t x0 = 0, y0 = 0, x1 = w, y1 = h;
            if (!isFull) {
                x0 = std::clamp(dmg.x0, 0, w);
                y0 = std::clamp(dmg.y0, 0, h);
                x1 = std::clamp(dmg.x1, 0, w);
                y1 = std::clamp(dmg.y1, 0, h);
                if (x0 == 0 && y0 == 0 && x1 == w && y1 == h) {
                    isFull = true;
                }
            }

            const int32_t pw = x1 - x0;
            const int32_t ph = y1 - y0;
            if (pw > 0 && ph > 0 && src && s->store) {
                std::lock_guard<std::mutex> lk(s->store->mutex);
                s->store->ensureSize(w, h);
                uint8_t *dstBase = s->store->pixels.get();
                const size_t dstStride = static_cast<size_t>(w) * 4u;
                if (x0 == 0 && pw == w && static_cast<size_t>(stride) == dstStride) {
                    // Fast path: single contiguous memcpy for full-width bands or full-screen frames
                    const uint8_t *srcBand = src + static_cast<size_t>(y0) * static_cast<size_t>(stride);
                    uint8_t *dstBand = dstBase + static_cast<size_t>(y0) * dstStride;
                    memcpy(dstBand, srcBand, static_cast<size_t>(ph) * dstStride);
                } else {
                    const size_t rowBytes = static_cast<size_t>(pw) * 4u;
                    for (int32_t row = 0; row < ph; ++row) {
                        const uint8_t *srcRow = src + static_cast<size_t>(y0 + row) * static_cast<size_t>(stride) +
                                                static_cast<size_t>(x0) * 4u;
                        uint8_t *dstRow = dstBase + static_cast<size_t>(y0 + row) * dstStride +
                                          static_cast<size_t>(x0) * 4u;
                        memcpy(dstRow, srcRow, rowBytes);
                    }
                }
                if (sizeChanged || !s->mapped || isFull) {
                    s->store->fullUpload = true;
                    s->store->dirty.reset();
                } else {
                    s->store->dirty.add(x0, y0, pw, ph);
                }
            }
            wl_shm_buffer_end_access(shm);

            // Center floating dialogs (accounting for CSD shadow geomX/geomY) and clamp oversized dialogs
            if (s->role == WlSurfaceState::Role::Toplevel && s->isDialog) {
                int lw = s->logicalWidth();
                int lh = s->logicalHeight();
                int maxW = std::max(320, ws->logicalW - 16);
                int maxH = std::max(240, ws->logicalH - 16);
                if (!s->dialogClamped && s->xdgToplevelRes && s->xdgSurfaceRes &&
                    (lw > maxW || lh > maxH)) {
                    s->dialogClamped = true;
                    wl_array states;
                    wl_array_init(&states);
                    auto *st = static_cast<uint32_t *>(wl_array_add(&states, sizeof(uint32_t)));
                    *st = XDG_TOPLEVEL_STATE_ACTIVATED;
                    xdg_toplevel_send_configure(s->xdgToplevelRes, std::min(lw, maxW), std::min(lh, maxH), &states);
                    wl_array_release(&states);
                    xdg_surface_send_configure(s->xdgSurfaceRes, ws->nextSerial());
                }
                if (!s->userMoved) {
                    s->x = (ws->logicalW - lw) / 2 - s->geomX;
                    s->y = (ws->logicalH - lh) / 2 - s->geomY;
                }
            }

            if (!s->mapped && s->role != WlSurfaceState::Role::Cursor) {
                LOGI("Wayland surface id=%llu mapped: %dx%d (scale=%d role=%d)",
                     static_cast<unsigned long long>(s->id), w, h, s->bufferScale, static_cast<int>(s->role));
                ws->owner->logDiagnostic("[Wayland] Surface mapped " + std::to_string(w) + "x" + std::to_string(h));
            }
            s->mapped = true;
            wl_buffer_send_release(s->pendingBuffer);
            s->pendingBuffer = nullptr;

            if (s->role == WlSurfaceState::Role::Toplevel && ws->keyboardFocus == nullptr) {
                ws->setKeyboardFocus(s);
            }
            if (s->role != WlSurfaceState::Role::Cursor || ws->cursorVisible) {
                ws->requestRenderSnapshot();
            }
        } else {
            s->pendingBuffer = nullptr;
        }
    } else if (!s->activeFrameCallbacks.empty()) {
        ws->flushFrameCallbacks();
    }
}
void surface_set_buffer_transform(wl_client *, wl_resource *, int32_t) {}
void surface_set_buffer_scale(wl_client *, wl_resource *res, int32_t scale) {
    auto *s = static_cast<WlSurfaceState *>(wl_resource_get_user_data(res));
    if (s && scale > 0) s->pendingScale = scale;
}
void surface_damage_buffer(wl_client *, wl_resource *res, int32_t x, int32_t y, int32_t w, int32_t h) {
    auto *s = static_cast<WlSurfaceState *>(wl_resource_get_user_data(res));
    if (s) s->pendingBufDmg.add(x, y, w, h);
}

const struct wl_surface_interface kSurfaceIface = {
    surface_destroy,
    surface_attach,
    surface_damage,
    surface_frame,
    surface_set_opaque_region,
    surface_set_input_region,
    surface_commit_impl,
    surface_set_buffer_transform,
    surface_set_buffer_scale,
    surface_damage_buffer
};

void surface_resource_destroy(wl_resource *res) {
    auto *s = static_cast<WlSurfaceState *>(wl_resource_get_user_data(res));
    if (s && gActiveWs) gActiveWs->removeSurface(s);
}

// wl_region
void region_destroy(wl_client *, wl_resource *res) { wl_resource_destroy(res); }
void region_add(wl_client *, wl_resource *res, int32_t x, int32_t y, int32_t w, int32_t h) {
    auto *r = static_cast<WlRegionState *>(wl_resource_get_user_data(res));
    if (r && w > 0 && h > 0) r->ops.push_back({true, x, y, w, h});
}
void region_subtract(wl_client *, wl_resource *res, int32_t x, int32_t y, int32_t w, int32_t h) {
    auto *r = static_cast<WlRegionState *>(wl_resource_get_user_data(res));
    if (r && w > 0 && h > 0) r->ops.push_back({false, x, y, w, h});
}
const struct wl_region_interface kRegionIface = { region_destroy, region_add, region_subtract };
void region_destroy_cb(wl_resource *res) {
    delete static_cast<WlRegionState *>(wl_resource_get_user_data(res));
}

// wl_compositor
void compositor_create_surface(wl_client *client, wl_resource *res, uint32_t id) {
    auto *ws = static_cast<WS *>(wl_resource_get_user_data(res));
    auto *s = new WlSurfaceState();
    s->id = ws->nextSurfaceId++;
    s->client = client;
    s->resource = wl_resource_create(client, &wl_surface_interface, wl_resource_get_version(res), id);
    wl_resource_set_implementation(s->resource, &kSurfaceIface, s, surface_resource_destroy);
    ws->surfaces.push_back(s);
    // Inform GTK 3 immediately which wl_output this surface is on so HiDPI scale & 90Hz clock engage
    for (auto *out : ws->outputs) {
        if (wl_resource_get_client(out) == client) {
            wl_surface_send_enter(s->resource, out);
        }
    }
}
void compositor_create_region(wl_client *client, wl_resource *res, uint32_t id) {
    wl_resource *reg = wl_resource_create(client, &wl_region_interface, wl_resource_get_version(res), id);
    wl_resource_set_implementation(reg, &kRegionIface, new WlRegionState(), region_destroy_cb);
}
const struct wl_compositor_interface kCompositorIface = { compositor_create_surface, compositor_create_region };
void bind_compositor(wl_client *client, void *data, uint32_t ver, uint32_t id) {
    wl_resource *res = wl_resource_create(client, &wl_compositor_interface, std::min(ver, 4u), id);
    wl_resource_set_implementation(res, &kCompositorIface, data, nullptr);
}

// wl_subcompositor / wl_subsurface
void subsurf_destroy(wl_client *, wl_resource *res) { wl_resource_destroy(res); }
void subsurf_set_position(wl_client *, wl_resource *res, int32_t x, int32_t y) {
    auto *s = static_cast<WlSurfaceState *>(wl_resource_get_user_data(res));
    if (s) { s->x = x; s->y = y; }
}
void subsurf_place_above(wl_client *, wl_resource *, wl_resource *) {}
void subsurf_place_below(wl_client *, wl_resource *, wl_resource *) {}
void subsurf_set_sync(wl_client *, wl_resource *) {}
void subsurf_set_desync(wl_client *, wl_resource *) {}
const struct wl_subsurface_interface kSubsurfaceIface = {
    subsurf_destroy, subsurf_set_position, subsurf_place_above, subsurf_place_below, subsurf_set_sync, subsurf_set_desync
};
void subcomp_destroy(wl_client *, wl_resource *res) { wl_resource_destroy(res); }
void subcomp_get_subsurface(wl_client *client, wl_resource *res, uint32_t id, wl_resource *surfRes, wl_resource *parentRes) {
    auto *s = static_cast<WlSurfaceState *>(wl_resource_get_user_data(surfRes));
    auto *p = static_cast<WlSurfaceState *>(wl_resource_get_user_data(parentRes));
    wl_resource *sub = wl_resource_create(client, &wl_subsurface_interface, wl_resource_get_version(res), id);
    if (s) {
        s->role = WlSurfaceState::Role::Subsurface;
        s->parent = p;
        s->subsurfaceRes = sub;
    }
    wl_resource_set_implementation(sub, &kSubsurfaceIface, s, nullptr);
}
const struct wl_subcompositor_interface kSubcompIface = { subcomp_destroy, subcomp_get_subsurface };
void bind_subcompositor(wl_client *client, void *data, uint32_t ver, uint32_t id) {
    wl_resource *res = wl_resource_create(client, &wl_subcompositor_interface, std::min(ver, 1u), id);
    wl_resource_set_implementation(res, &kSubcompIface, data, nullptr);
}

// wl_output
void output_release(wl_client *, wl_resource *res) { wl_resource_destroy(res); }
const struct wl_output_interface kOutputIface = { output_release };
void output_destroy_cb(wl_resource *res) {
    auto *ws = static_cast<WS *>(wl_resource_get_user_data(res));
    if (ws) ws->outputs.erase(std::remove(ws->outputs.begin(), ws->outputs.end(), res), ws->outputs.end());
}
void bind_output(wl_client *client, void *data, uint32_t ver, uint32_t id) {
    auto *ws = static_cast<WS *>(data);
    uint32_t v = std::min(ver, 3u);
    wl_resource *res = wl_resource_create(client, &wl_output_interface, v, id);
    wl_resource_set_implementation(res, &kOutputIface, ws, output_destroy_cb);
    ws->outputs.push_back(res);
    wl_output_send_geometry(res, 0, 0, 240, 150, WL_OUTPUT_SUBPIXEL_UNKNOWN,
                            "Android", "Tablet", WL_OUTPUT_TRANSFORM_NORMAL);
    wl_output_send_mode(res, WL_OUTPUT_MODE_CURRENT | WL_OUTPUT_MODE_PREFERRED,
                        ws->logicalW * ws->outputScale, ws->logicalH * ws->outputScale,
                        ws->owner->refreshRateMhz());
    if (v >= WL_OUTPUT_SCALE_SINCE_VERSION) wl_output_send_scale(res, ws->outputScale);
    if (v >= WL_OUTPUT_DONE_SINCE_VERSION) wl_output_send_done(res);
    // Attach any surfaces this client created before binding wl_output
    for (auto *s : ws->surfaces) {
        if (s->client == client && s->resource) {
            wl_surface_send_enter(s->resource, res);
        }
    }
}

// xdg_positioner
void pos_destroy(wl_client *, wl_resource *res) { wl_resource_destroy(res); }
void pos_set_size(wl_client *, wl_resource *res, int32_t w, int32_t h) {
    auto *p = static_cast<XdgPositionerState *>(wl_resource_get_user_data(res));
    p->width = w; p->height = h;
}
void pos_set_anchor_rect(wl_client *, wl_resource *res, int32_t x, int32_t y, int32_t w, int32_t h) {
    auto *p = static_cast<XdgPositionerState *>(wl_resource_get_user_data(res));
    p->anchorX = x; p->anchorY = y; p->anchorW = w; p->anchorH = h;
}
void pos_set_anchor(wl_client *, wl_resource *res, uint32_t anchor) {
    static_cast<XdgPositionerState *>(wl_resource_get_user_data(res))->anchor = anchor;
}
void pos_set_gravity(wl_client *, wl_resource *res, uint32_t gravity) {
    static_cast<XdgPositionerState *>(wl_resource_get_user_data(res))->gravity = gravity;
}
void pos_set_constraint_adj(wl_client *, wl_resource *res, uint32_t adj) {
    static_cast<XdgPositionerState *>(wl_resource_get_user_data(res))->constraintAdjustment = adj;
}
void pos_set_offset(wl_client *, wl_resource *res, int32_t x, int32_t y) {
    auto *p = static_cast<XdgPositionerState *>(wl_resource_get_user_data(res));
    p->offsetX = x; p->offsetY = y;
}
void pos_set_reactive(wl_client *, wl_resource *) {}
void pos_set_parent_size(wl_client *, wl_resource *, int32_t, int32_t) {}
void pos_set_parent_configure(wl_client *, wl_resource *, uint32_t) {}
const struct xdg_positioner_interface kPositionerIface = {
    pos_destroy, pos_set_size, pos_set_anchor_rect, pos_set_anchor,
    pos_set_gravity, pos_set_constraint_adj, pos_set_offset,
    pos_set_reactive, pos_set_parent_size, pos_set_parent_configure
};
void pos_destroy_cb(wl_resource *res) {
    delete static_cast<XdgPositionerState *>(wl_resource_get_user_data(res));
}

// xdg_toplevel
void toplevel_destroy(wl_client *, wl_resource *res) { wl_resource_destroy(res); }
void toplevel_set_parent(wl_client *, wl_resource *res, wl_resource *parentRes) {
    auto *s = static_cast<WlSurfaceState *>(wl_resource_get_user_data(res));
    if (s && parentRes) {
        s->isDialog = true;
        s->parent = static_cast<WlSurfaceState *>(wl_resource_get_user_data(parentRes));
    }
}
void toplevel_set_title(wl_client *, wl_resource *res, const char *title) {
    auto *s = static_cast<WlSurfaceState *>(wl_resource_get_user_data(res));
    if (s && title) s->title = title;
}
void toplevel_set_app_id(wl_client *, wl_resource *, const char *) {}
void toplevel_show_window_menu(wl_client *, wl_resource *, wl_resource *, uint32_t, int32_t, int32_t) {}
void toplevel_move(wl_client *, wl_resource *res, wl_resource *, uint32_t) {
    auto *s = static_cast<WlSurfaceState *>(wl_resource_get_user_data(res));
    if (!s || !gActiveWs) return;
    // Allow interactively dragging floating dialogs (Curves, Levels, Blur, G'MIC, etc.) off the canvas
    if (s->role == WlSurfaceState::Role::Toplevel && s->isDialog) {
        gActiveWs->raiseDialog(s);
        gActiveWs->movingSurface = s;
        s->userMoved = true;
        gActiveWs->moveOffsetX = static_cast<float>(s->x) - gActiveWs->pointerX;
        gActiveWs->moveOffsetY = static_cast<float>(s->y) - gActiveWs->pointerY;
    }
}
void toplevel_resize(wl_client *, wl_resource *, wl_resource *, uint32_t, uint32_t) {}
void toplevel_set_max_size(wl_client *, wl_resource *, int32_t, int32_t) {}
void toplevel_set_min_size(wl_client *, wl_resource *, int32_t, int32_t) {}
void toplevel_set_maximized(wl_client *, wl_resource *) {}
void toplevel_unset_maximized(wl_client *, wl_resource *) {}
void toplevel_set_fullscreen(wl_client *, wl_resource *, wl_resource *) {}
void toplevel_unset_fullscreen(wl_client *, wl_resource *) {}
void toplevel_set_minimized(wl_client *, wl_resource *) {}
const struct xdg_toplevel_interface kToplevelIface = {
    toplevel_destroy, toplevel_set_parent, toplevel_set_title, toplevel_set_app_id,
    toplevel_show_window_menu, toplevel_move, toplevel_resize, toplevel_set_max_size,
    toplevel_set_min_size, toplevel_set_maximized, toplevel_unset_maximized,
    toplevel_set_fullscreen, toplevel_unset_fullscreen, toplevel_set_minimized
};

// xdg_popup
void popup_destroy(wl_client *, wl_resource *res) { wl_resource_destroy(res); }
void popup_grab(wl_client *, wl_resource *res, wl_resource *, uint32_t) {
    auto *s = static_cast<WlSurfaceState *>(wl_resource_get_user_data(res));
    if (s) s->hasPopupGrab = true;
}
void popup_reposition(wl_client *, wl_resource *, wl_resource *, uint32_t) {}
const struct xdg_popup_interface kPopupIface = { popup_destroy, popup_grab, popup_reposition };

void toplevel_destroy_cb(wl_resource *res) {
    auto *s = static_cast<WlSurfaceState *>(wl_resource_get_user_data(res));
    if (s && s->xdgToplevelRes == res) s->xdgToplevelRes = nullptr;
}
void popup_destroy_cb(wl_resource *res) {
    auto *s = static_cast<WlSurfaceState *>(wl_resource_get_user_data(res));
    if (s && s->xdgPopupRes == res) {
        s->xdgPopupRes = nullptr;
        s->hasPopupGrab = false;
    }
}
void xdgsurf_destroy_cb(wl_resource *res) {
    auto *s = static_cast<WlSurfaceState *>(wl_resource_get_user_data(res));
    if (s && s->xdgSurfaceRes == res) s->xdgSurfaceRes = nullptr;
}

// xdg_surface
void xdgsurf_destroy(wl_client *, wl_resource *res) { wl_resource_destroy(res); }
void xdgsurf_get_toplevel(wl_client *client, wl_resource *res, uint32_t id) {
    auto *s = static_cast<WlSurfaceState *>(wl_resource_get_user_data(res));
    if (!s) return;
    wl_resource *tl = wl_resource_create(client, &xdg_toplevel_interface, wl_resource_get_version(res), id);
    s->role = WlSurfaceState::Role::Toplevel;
    s->xdgToplevelRes = tl;
    // If another main toplevel already exists, treat secondary windows as dialogs
    if (gActiveWs) {
        for (auto *other : gActiveWs->surfaces) {
            if (other != s && other->role == WlSurfaceState::Role::Toplevel && !other->isDialog) {
                s->isDialog = true;
                break;
            }
        }
    }
    wl_resource_set_implementation(tl, &kToplevelIface, s, toplevel_destroy_cb);
}
void xdgsurf_get_popup(wl_client *client, wl_resource *res, uint32_t id,
                       wl_resource *parentXdgRes, wl_resource *posRes) {
    auto *s = static_cast<WlSurfaceState *>(wl_resource_get_user_data(res));
    if (!s) return;
    auto *parentSurf = parentXdgRes ? static_cast<WlSurfaceState *>(wl_resource_get_user_data(parentXdgRes)) : nullptr;
    auto *pos = static_cast<XdgPositionerState *>(wl_resource_get_user_data(posRes));

    wl_resource *pop = wl_resource_create(client, &xdg_popup_interface, wl_resource_get_version(res), id);
    s->role = WlSurfaceState::Role::Popup;
    s->parent = parentSurf;
    s->xdgPopupRes = pop;
    wl_resource_set_implementation(pop, &kPopupIface, s, popup_destroy_cb);

    // Compute popup rect relative to parent's window geometry (geomX/geomY), clamped inside screen
    int32_t rx = pos->anchorX + pos->offsetX;
    int32_t ry = pos->anchorY + pos->offsetY;
    if (pos->anchor == XDG_POSITIONER_ANCHOR_RIGHT || pos->anchor == XDG_POSITIONER_ANCHOR_TOP_RIGHT ||
        pos->anchor == XDG_POSITIONER_ANCHOR_BOTTOM_RIGHT) {
        rx += pos->anchorW;
    }
    if (pos->anchor == XDG_POSITIONER_ANCHOR_BOTTOM || pos->anchor == XDG_POSITIONER_ANCHOR_BOTTOM_LEFT ||
        pos->anchor == XDG_POSITIONER_ANCHOR_BOTTOM_RIGHT) {
        ry += pos->anchorH;
    }
    if (pos->gravity == XDG_POSITIONER_GRAVITY_LEFT || pos->gravity == XDG_POSITIONER_GRAVITY_TOP_LEFT ||
        pos->gravity == XDG_POSITIONER_GRAVITY_BOTTOM_LEFT) {
        rx -= pos->width;
    }
    if (pos->gravity == XDG_POSITIONER_GRAVITY_TOP || pos->gravity == XDG_POSITIONER_GRAVITY_TOP_LEFT ||
        pos->gravity == XDG_POSITIONER_GRAVITY_TOP_RIGHT) {
        ry -= pos->height;
    }

    int32_t popW = pos->width;
    int32_t popH = pos->height;
    if (gActiveWs && parentSurf) {
        popW = std::min(popW, std::max(64, gActiveWs->logicalW - 8));
        popH = std::min(popH, std::max(64, gActiveWs->logicalH - 8));
        float px = 0.f, py = 0.f;
        parentSurf->absolutePos(px, py);
        const int32_t parentGeomAbsX = static_cast<int32_t>(std::round(px)) + parentSurf->geomX;
        const int32_t parentGeomAbsY = static_cast<int32_t>(std::round(py)) + parentSurf->geomY;
        int32_t absX = parentGeomAbsX + rx;
        int32_t absY = parentGeomAbsY + ry;
        if (absX + popW > gActiveWs->logicalW) absX = std::max(0, gActiveWs->logicalW - popW);
        if (absY + popH > gActiveWs->logicalH) absY = std::max(0, gActiveWs->logicalH - popH);
        if (absX < 0) absX = 0;
        if (absY < 0) absY = 0;
        rx = absX - parentGeomAbsX;
        ry = absY - parentGeomAbsY;
    }

    s->popupRelGeomX = rx;
    s->popupRelGeomY = ry;
    s->x = rx;
    s->y = ry;
    xdg_popup_send_configure(pop, rx, ry, popW, popH);
    xdg_surface_send_configure(res, gActiveWs ? gActiveWs->nextSerial() : 1);
    s->initialConfigureSent = true;
}
void xdgsurf_set_window_geometry(wl_client *, wl_resource *res, int32_t x, int32_t y, int32_t w, int32_t h) {
    auto *s = static_cast<WlSurfaceState *>(wl_resource_get_user_data(res));
    if (s) { s->geomX = x; s->geomY = y; s->geomW = w; s->geomH = h; s->hasGeom = true; }
}
void xdgsurf_ack_configure(wl_client *, wl_resource *, uint32_t) {}
const struct xdg_surface_interface kXdgSurfaceIface = {
    xdgsurf_destroy, xdgsurf_get_toplevel, xdgsurf_get_popup, xdgsurf_set_window_geometry, xdgsurf_ack_configure
};

// xdg_wm_base
void wmbase_destroy(wl_client *, wl_resource *res) { wl_resource_destroy(res); }
void wmbase_create_positioner(wl_client *client, wl_resource *res, uint32_t id) {
    wl_resource *p = wl_resource_create(client, &xdg_positioner_interface, wl_resource_get_version(res), id);
    wl_resource_set_implementation(p, &kPositionerIface, new XdgPositionerState(), pos_destroy_cb);
}
void wmbase_get_xdg_surface(wl_client *client, wl_resource *res, uint32_t id, wl_resource *surfRes) {
    auto *s = static_cast<WlSurfaceState *>(wl_resource_get_user_data(surfRes));
    if (!s) return;
    wl_resource *xs = wl_resource_create(client, &xdg_surface_interface, wl_resource_get_version(res), id);
    s->xdgSurfaceRes = xs;
    wl_resource_set_implementation(xs, &kXdgSurfaceIface, s, xdgsurf_destroy_cb);
}
void wmbase_pong(wl_client *, wl_resource *, uint32_t) {}
const struct xdg_wm_base_interface kWmBaseIface = {
    wmbase_destroy, wmbase_create_positioner, wmbase_get_xdg_surface, wmbase_pong
};
void bind_wm_base(wl_client *client, void *data, uint32_t ver, uint32_t id) {
    wl_resource *res = wl_resource_create(client, &xdg_wm_base_interface, std::min(ver, 3u), id);
    wl_resource_set_implementation(res, &kWmBaseIface, data, nullptr);
}

// wl_seat / wl_pointer / wl_keyboard / wl_touch
void apply_cursor_surface(WS *ws, wl_resource *surfRes, int32_t hx, int32_t hy) {
    if (!ws) return;
    if (surfRes) {
        auto *cs = static_cast<WlSurfaceState *>(wl_resource_get_user_data(surfRes));
        if (cs) {
            cs->role = WlSurfaceState::Role::Cursor;
            ws->cursorSurface = cs;
            ws->cursorHotspotX = hx;
            ws->cursorHotspotY = hy;
        }
    } else {
        ws->cursorSurface = nullptr;
    }
    if (ws->cursorVisible) {
        ws->requestRenderSnapshot();
    }
}

void pointer_set_cursor(wl_client *, wl_resource *res, uint32_t, wl_resource *surfRes, int32_t hx, int32_t hy) {
    auto *ws = static_cast<WS *>(wl_resource_get_user_data(res));
    apply_cursor_surface(ws, surfRes, hx, hy);
}
void pointer_release(wl_client *, wl_resource *res) { wl_resource_destroy(res); }
const struct wl_pointer_interface kPointerIface = { pointer_set_cursor, pointer_release };
void pointer_destroy_cb(wl_resource *res) {
    auto *ws = static_cast<WS *>(wl_resource_get_user_data(res));
    if (ws) ws->pointers.erase(std::remove(ws->pointers.begin(), ws->pointers.end(), res), ws->pointers.end());
}

void keyboard_release(wl_client *, wl_resource *res) { wl_resource_destroy(res); }
const struct wl_keyboard_interface kKeyboardIface = { keyboard_release };
void keyboard_destroy_cb(wl_resource *res) {
    auto *ws = static_cast<WS *>(wl_resource_get_user_data(res));
    if (ws) ws->keyboards.erase(std::remove(ws->keyboards.begin(), ws->keyboards.end(), res), ws->keyboards.end());
}

void touch_release(wl_client *, wl_resource *res) { wl_resource_destroy(res); }
const struct wl_touch_interface kTouchIface = { touch_release };
void touch_destroy_cb(wl_resource *res) {
    auto *ws = static_cast<WS *>(wl_resource_get_user_data(res));
    if (ws) ws->touches.erase(std::remove(ws->touches.begin(), ws->touches.end(), res), ws->touches.end());
}

void seat_get_pointer(wl_client *client, wl_resource *res, uint32_t id) {
    auto *ws = static_cast<WS *>(wl_resource_get_user_data(res));
    wl_resource *p = wl_resource_create(client, &wl_pointer_interface, wl_resource_get_version(res), id);
    wl_resource_set_implementation(p, &kPointerIface, ws, pointer_destroy_cb);
    ws->pointers.push_back(p);
}
void seat_get_keyboard(wl_client *client, wl_resource *res, uint32_t id) {
    auto *ws = static_cast<WS *>(wl_resource_get_user_data(res));
    uint32_t v = wl_resource_get_version(res);
    wl_resource *kb = wl_resource_create(client, &wl_keyboard_interface, v, id);
    wl_resource_set_implementation(kb, &kKeyboardIface, ws, keyboard_destroy_cb);
    ws->keyboards.push_back(kb);

    const std::string &km = getMinimalXkbKeymap();
    int fd = createAnonymousShmFd(km.c_str(), km.size() + 1, ws->owner->config().runtimeDir.c_str());
    if (fd >= 0) {
        wl_keyboard_send_keymap(kb, WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1, fd, static_cast<uint32_t>(km.size() + 1));
        close(fd);
    }
    if (v >= WL_KEYBOARD_REPEAT_INFO_SINCE_VERSION) {
        wl_keyboard_send_repeat_info(kb, 25, 400);
    }
}
void seat_get_touch(wl_client *client, wl_resource *res, uint32_t id) {
    auto *ws = static_cast<WS *>(wl_resource_get_user_data(res));
    wl_resource *t = wl_resource_create(client, &wl_touch_interface, wl_resource_get_version(res), id);
    wl_resource_set_implementation(t, &kTouchIface, ws, touch_destroy_cb);
    ws->touches.push_back(t);
}
void seat_release(wl_client *, wl_resource *res) { wl_resource_destroy(res); }
const struct wl_seat_interface kSeatIface = { seat_get_pointer, seat_get_keyboard, seat_get_touch, seat_release };
void bind_seat(wl_client *client, void *data, uint32_t ver, uint32_t id) {
    uint32_t v = std::min(ver, 5u);
    wl_resource *res = wl_resource_create(client, &wl_seat_interface, v, id);
    wl_resource_set_implementation(res, &kSeatIface, data, nullptr);
    wl_seat_send_capabilities(res, WL_SEAT_CAPABILITY_POINTER | WL_SEAT_CAPABILITY_KEYBOARD | WL_SEAT_CAPABILITY_TOUCH);
    if (v >= WL_SEAT_NAME_SINCE_VERSION) wl_seat_send_name(res, "seat0");
}

// zwp_tablet_manager_v2 (active stylus pressure, tilt, hover, eraser)
void tablet_destroy(wl_client *, wl_resource *res) { wl_resource_destroy(res); }
const struct zwp_tablet_v2_interface kTabletIface = { tablet_destroy };

void tablet_tool_set_cursor(wl_client *, wl_resource *res, uint32_t, wl_resource *surfRes, int32_t hx, int32_t hy) {
    auto *ws = static_cast<WS *>(wl_resource_get_user_data(res));
    apply_cursor_surface(ws, surfRes, hx, hy);
}
void tablet_tool_destroy(wl_client *, wl_resource *res) { wl_resource_destroy(res); }
const struct zwp_tablet_tool_v2_interface kTabletToolIface = { tablet_tool_set_cursor, tablet_tool_destroy };

void tablet_seat_destroy(wl_client *, wl_resource *res) { wl_resource_destroy(res); }
const struct zwp_tablet_seat_v2_interface kTabletSeatIface = { tablet_seat_destroy };
void tablet_seat_destroy_cb(wl_resource *res) {
    auto *ws = static_cast<WS *>(wl_resource_get_user_data(res));
    if (!ws) return;
    ws->tabletSeats.erase(
        std::remove_if(ws->tabletSeats.begin(), ws->tabletSeats.end(),
                       [res](const TabletSeatClient &c) { return c.tabletSeatRes == res; }),
        ws->tabletSeats.end());
}

void tablet_mgr_get_tablet_seat(wl_client *client, wl_resource *res, uint32_t id, wl_resource *) {
    auto *ws = static_cast<WS *>(wl_resource_get_user_data(res));
    uint32_t v = wl_resource_get_version(res);
    wl_resource *tseat = wl_resource_create(client, &zwp_tablet_seat_v2_interface, v, id);
    wl_resource_set_implementation(tseat, &kTabletSeatIface, ws, tablet_seat_destroy_cb);

    TabletSeatClient entry;
    entry.tabletSeatRes = tseat;
    entry.client = client;

    // Advertise Lenovo Idea Tab active stylus tablet device
    entry.tabletRes = wl_resource_create(client, &zwp_tablet_v2_interface, v, 0);
    wl_resource_set_implementation(entry.tabletRes, &kTabletIface, ws, nullptr);
    zwp_tablet_seat_v2_send_tablet_added(tseat, entry.tabletRes);
    zwp_tablet_v2_send_name(entry.tabletRes, "Android Active Stylus");
    zwp_tablet_v2_send_id(entry.tabletRes, 0x17ef, 0x6001);
    zwp_tablet_v2_send_path(entry.tabletRes, "/dev/input/android_stylus");
    zwp_tablet_v2_send_done(entry.tabletRes);

    // Advertise Pen tool
    entry.penToolRes = wl_resource_create(client, &zwp_tablet_tool_v2_interface, v, 0);
    wl_resource_set_implementation(entry.penToolRes, &kTabletToolIface, ws, nullptr);
    zwp_tablet_seat_v2_send_tool_added(tseat, entry.penToolRes);
    zwp_tablet_tool_v2_send_type(entry.penToolRes, ZWP_TABLET_TOOL_V2_TYPE_PEN);
    zwp_tablet_tool_v2_send_hardware_serial(entry.penToolRes, 0, 1);
    zwp_tablet_tool_v2_send_capability(entry.penToolRes, ZWP_TABLET_TOOL_V2_CAPABILITY_TILT);
    zwp_tablet_tool_v2_send_capability(entry.penToolRes, ZWP_TABLET_TOOL_V2_CAPABILITY_DISTANCE);
    zwp_tablet_tool_v2_send_done(entry.penToolRes);

    // Advertise Eraser tool
    entry.eraserToolRes = wl_resource_create(client, &zwp_tablet_tool_v2_interface, v, 0);
    wl_resource_set_implementation(entry.eraserToolRes, &kTabletToolIface, ws, nullptr);
    zwp_tablet_seat_v2_send_tool_added(tseat, entry.eraserToolRes);
    zwp_tablet_tool_v2_send_type(entry.eraserToolRes, ZWP_TABLET_TOOL_V2_TYPE_ERASER);
    zwp_tablet_tool_v2_send_hardware_serial(entry.eraserToolRes, 0, 2);
    zwp_tablet_tool_v2_send_capability(entry.eraserToolRes, ZWP_TABLET_TOOL_V2_CAPABILITY_TILT);
    zwp_tablet_tool_v2_send_done(entry.eraserToolRes);

    ws->tabletSeats.push_back(entry);
}
void tablet_mgr_destroy(wl_client *, wl_resource *res) { wl_resource_destroy(res); }
const struct zwp_tablet_manager_v2_interface kTabletMgrIface = {
    tablet_mgr_get_tablet_seat, tablet_mgr_destroy
};
void bind_tablet_manager(wl_client *client, void *data, uint32_t ver, uint32_t id) {
    wl_resource *res = wl_resource_create(client, &zwp_tablet_manager_v2_interface, std::min(ver, 1u), id);
    wl_resource_set_implementation(res, &kTabletMgrIface, data, nullptr);
}

// wl_data_device_manager (two-way Android <-> Wayland text clipboard sync)
void ds_offer(wl_client *, wl_resource *res, const char *mime) {
    auto *ds = static_cast<DataSourceState *>(wl_resource_get_user_data(res));
    if (ds && mime) ds->mimeTypes.emplace_back(mime);
}
void ds_destroy(wl_client *, wl_resource *res) { wl_resource_destroy(res); }
void ds_set_actions(wl_client *, wl_resource *, uint32_t) {}
const struct wl_data_source_interface kDataSourceIface = { ds_offer, ds_destroy, ds_set_actions };
void ds_destroy_cb(wl_resource *res) {
    auto *ds = static_cast<DataSourceState *>(wl_resource_get_user_data(res));
    if (ds) {
        if (ds->ws && ds->ws->currentClientDataSource == res) {
            ds->ws->currentClientDataSource = nullptr;
        }
        delete ds;
    }
}

void dd_start_drag(wl_client *, wl_resource *, wl_resource *, wl_resource *, wl_resource *, uint32_t) {}
void dd_set_selection(wl_client *, wl_resource *ddRes, wl_resource *sourceRes, uint32_t) {
    auto *ws = static_cast<WS *>(wl_resource_get_user_data(ddRes));
    if (!ws) return;
    if (ws->currentClientDataSource && ws->currentClientDataSource != sourceRes) {
        wl_data_source_send_cancelled(ws->currentClientDataSource);
    }
    ws->currentClientDataSource = sourceRes;
    if (!sourceRes) return;
    ws->androidClipboardPending = false;

    auto *ds = static_cast<DataSourceState *>(wl_resource_get_user_data(sourceRes));
    if (!ds) return;

    // Pick best UTF-8 text MIME type; leave non-text (e.g. image) copies untouched inside GIMP
    std::string chosenMime;
    const char *preferred[] = { "text/plain;charset=utf-8", "UTF8_STRING", "text/plain" };
    for (const char *pref : preferred) {
        for (const auto &m : ds->mimeTypes) {
            if (m == pref) {
                chosenMime = m;
                break;
            }
        }
        if (!chosenMime.empty()) break;
    }
    if (chosenMime.empty()) {
        for (const auto &m : ds->mimeTypes) {
            if (m.rfind("text/plain;", 0) == 0) {
                chosenMime = m;
                break;
            }
        }
    }
    if (chosenMime.empty()) return;

    int pipeFds[2];
    if (pipe2(pipeFds, O_CLOEXEC) != 0) return;

    wl_data_source_send_send(sourceRes, chosenMime.c_str(), pipeFds[1]);
    close(pipeFds[1]);
    wl_display_flush_clients(ws->display);

    auto outbox = ws->owner->clipboardOutbox();
    int readFd = pipeFds[0];
    std::thread([readFd, outbox]() {
        std::string result;
        char buf[4096];
        constexpr size_t kMaxBytes = 256 * 1024;
        while (result.size() < kMaxBytes) {
            struct pollfd pfd{};
            pfd.fd = readFd;
            pfd.events = POLLIN;
            int r = poll(&pfd, 1, 1500);
            if (r < 0 && errno == EINTR) continue;
            if (r <= 0) break;
            ssize_t n = read(readFd, buf, std::min(sizeof(buf), kMaxBytes - result.size()));
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) break;
            result.append(buf, static_cast<size_t>(n));
        }
        close(readFd);
        if (!result.empty()) {
            std::lock_guard<std::mutex> lk(outbox->mutex);
            outbox->text = std::move(result);
            outbox->hasNew = true;
        }
    }).detach();
}
void dd_release(wl_client *, wl_resource *res) { wl_resource_destroy(res); }
const struct wl_data_device_interface kDataDeviceIface = { dd_start_drag, dd_set_selection, dd_release };
void dd_destroy_cb(wl_resource *res) {
    auto *ws = static_cast<WS *>(wl_resource_get_user_data(res));
    if (ws) ws->dataDevices.erase(std::remove(ws->dataDevices.begin(), ws->dataDevices.end(), res), ws->dataDevices.end());
}

void ddm_create_data_source(wl_client *client, wl_resource *res, uint32_t id) {
    auto *ws = static_cast<WS *>(wl_resource_get_user_data(res));
    wl_resource *ds = wl_resource_create(client, &wl_data_source_interface, wl_resource_get_version(res), id);
    auto *state = new DataSourceState();
    state->resource = ds;
    state->ws = ws;
    wl_resource_set_implementation(ds, &kDataSourceIface, state, ds_destroy_cb);
}
void ddm_get_data_device(wl_client *client, wl_resource *res, uint32_t id, wl_resource *) {
    auto *ws = static_cast<WS *>(wl_resource_get_user_data(res));
    wl_resource *dd = wl_resource_create(client, &wl_data_device_interface, wl_resource_get_version(res), id);
    wl_resource_set_implementation(dd, &kDataDeviceIface, ws, dd_destroy_cb);
    if (ws) {
        ws->dataDevices.push_back(dd);
        if (ws->keyboardFocus && ws->keyboardFocus->client == client &&
            ws->androidClipboardPending && !ws->clipboardText.empty() &&
            ws->currentClientDataSource == nullptr) {
            ws->sendAndroidSelectionToClient(client);
        }
    }
}
const struct wl_data_device_manager_interface kDdmIface = { ddm_create_data_source, ddm_get_data_device };
void bind_ddm(wl_client *client, void *data, uint32_t ver, uint32_t id) {
    wl_resource *res = wl_resource_create(client, &wl_data_device_manager_interface, std::min(ver, 3u), id);
    wl_resource_set_implementation(res, &kDdmIface, data, nullptr);
}

} // namespace
#endif // HAVE_WAYLAND_SERVER

// ---------------- WaylandCompositor Public Methods ----------------

WaylandCompositor::WaylandCompositor() = default;

WaylandCompositor::~WaylandCompositor() {
    shutdown();
}

bool WaylandCompositor::initialize(const LaunchConfig &cfg) {
    if (running_.load()) return true;
    signal(SIGPIPE, SIG_IGN);
    config_ = cfg;
    config_.waylandDisplay = "w0";
    displayScale_ = cfg.displayScale > 0.25f ? cfg.displayScale : 1.5f;

    mkdir(config_.runtimeDir.c_str(), 0700);
    chmod(config_.runtimeDir.c_str(), 0700);
    setenv("XDG_RUNTIME_DIR", config_.runtimeDir.c_str(), 1);

    wakeFd_ = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    running_.store(true);

    renderThread_ = std::thread(&WaylandCompositor::renderLoop, this);
#ifdef HAVE_WAYLAND_SERVER
    {
        std::lock_guard<std::mutex> lk(wlReadyMutex_);
        wlReady_ = false;
        wlStartOk_ = false;
    }
    waylandThread_ = std::thread(&WaylandCompositor::waylandLoop, this);
    {
        std::unique_lock<std::mutex> lk(wlReadyMutex_);
        wlReadyCv_.wait_for(lk, std::chrono::seconds(5), [&]() { return wlReady_; });
    }
    if (!wlStartOk_) {
        LOGE("Wayland server failed to bind socket %s/%s",
             config_.runtimeDir.c_str(), config_.waylandDisplay.c_str());
        launcher_.appendLog("[Wayland] Failed to bind socket " + config_.runtimeDir + "/" + config_.waylandDisplay);
        return false;
    }
    waylandActive_.store(true);
    LOGI("Wayland compositor initialized on %s/%s",
         config_.runtimeDir.c_str(), config_.waylandDisplay.c_str());
    launcher_.appendLog("[Wayland] Listening at " + config_.runtimeDir + "/" + config_.waylandDisplay);
#else
    LOGI("Compositor initialized in GLES3 bootstrap mode (waiting for libwayland-server)");
#endif
    return true;
}

void WaylandCompositor::shutdown() {
    if (!running_.exchange(false)) return;
    launcher_.stop();
    wakeWaylandLoop();
    renderCv_.notify_all();
    if (waylandThread_.joinable()) waylandThread_.join();
    if (renderThread_.joinable()) renderThread_.join();
    if (wakeFd_ >= 0) { close(wakeFd_); wakeFd_ = -1; }
}

void WaylandCompositor::onSurfaceCreated(ANativeWindow *window, int physW, int physH, float scale) {
    {
        std::lock_guard<std::mutex> lk(viewportMutex_);
        if (pendingWindow_) ANativeWindow_release(pendingWindow_);
        pendingWindow_ = window;
        if (pendingWindow_) ANativeWindow_acquire(pendingWindow_);
        physW_ = physW > 0 ? physW : 1280;
        physH_ = physH > 0 ? physH : 800;
        displayScale_ = scale > 0.25f ? scale : 1.5f;
        windowChanged_ = true;
        windowDestroyed_ = false;
    }
    InputEvent resizeEv;
    resizeEv.type = InputEvent::Type::ViewportResize;
    resizeEv.x = static_cast<float>(physW_) / displayScale_;
    resizeEv.y = static_cast<float>(physH_) / displayScale_;
    resizeEv.pressure = displayScale_;
    resizeEv.flag = true; // trigger full texture re-upload on new EGL context
    enqueueInput(std::move(resizeEv));
    renderCv_.notify_all();
}

void WaylandCompositor::onSurfaceChanged(ANativeWindow *window, int physW, int physH, float scale) {
    onSurfaceCreated(window, physW, physH, scale);
}

void WaylandCompositor::onSurfaceDestroyed() {
    {
        std::lock_guard<std::mutex> lk(viewportMutex_);
        if (pendingWindow_) {
            ANativeWindow_release(pendingWindow_);
            pendingWindow_ = nullptr;
        }
        windowDestroyed_ = true;
    }
    renderCv_.notify_all();
}

bool WaylandCompositor::launchClient(const std::string &openFilePath) {
    hasWaylandFrame_.store(false);
    return launcher_.launch(config_, openFilePath);
}

bool WaylandCompositor::isClientRunning() const {
    return launcher_.isRunning();
}

bool WaylandCompositor::openFileInClient(const std::string &filePath) {
    return launcher_.openFileInRunningInstance(config_, filePath);
}

bool WaylandCompositor::popOutgoingClipboardText(std::string &outText) {
    std::lock_guard<std::mutex> lk(clipboardOutbox_->mutex);
    if (!clipboardOutbox_->hasNew) return false;
    outText = std::move(clipboardOutbox_->text);
    clipboardOutbox_->text.clear();
    clipboardOutbox_->hasNew = false;
    return true;
}

void WaylandCompositor::requestSaveAndPause() {
    // No-op: avoid popping up modal Save dialogs on Android onPause (e.g. when opening
    // the SAF picker or switching apps). GIMP keeps its own backup/recovery state.
}

void WaylandCompositor::enqueueInput(InputEvent ev) {
    // In bootstrap mode (no Wayland client connected yet), record strokes so user can verify stylus pressure
    if (!hasWaylandClients_.load() &&
        (ev.type == InputEvent::Type::StylusDown || ev.type == InputEvent::Type::StylusMotion ||
         ev.type == InputEvent::Type::PointerMotion)) {
        if (ev.type != InputEvent::Type::PointerMotion || ev.pressure > 0.f) {
            std::lock_guard<std::mutex> lk(renderMutex_);
            if (bootstrapStrokes_.size() > 6000) bootstrapStrokes_.erase(bootstrapStrokes_.begin(), bootstrapStrokes_.begin() + 1000);
            bootstrapStrokes_.push_back({ev.x, ev.y, ev.pressure > 0.f ? ev.pressure : 0.4f, ev.flag});
            renderDirty_ = true;
            renderCv_.notify_one();
        }
    }

    {
        std::lock_guard<std::mutex> lk(inputMutex_);
        inputQueue_.push_back(std::move(ev));
    }
    wakeWaylandLoop();
}

void WaylandCompositor::enqueueInputBatch(std::vector<InputEvent> &&events) {
    if (events.empty()) return;
    {
        std::lock_guard<std::mutex> lk(inputMutex_);
        for (auto &ev : events) {
            inputQueue_.push_back(std::move(ev));
        }
    }
    wakeWaylandLoop();
}

void WaylandCompositor::setRefreshRateHz(float hz) {
    int mhz = static_cast<int>(std::round(std::clamp(hz, 30.0f, 240.0f) * 1000.0f));
    refreshRateMhz_.store(mhz);
}

void WaylandCompositor::wakeWaylandLoop() {
    if (wakeFd_ >= 0) {
        uint64_t one = 1;
        ssize_t r = write(wakeFd_, &one, sizeof(one));
        (void)r;
    }
}

void WaylandCompositor::queueTextureCleanup(uint64_t surfaceId) {
    std::lock_guard<std::mutex> lk(renderMutex_);
    staleTextures_.push_back(surfaceId);
    renderDirty_ = true;
    renderCv_.notify_one();
}

void WaylandCompositor::pushRenderSnapshot(std::vector<RenderLayer> &&layers, bool hasClients) {
    bool anyMapped = !layers.empty();
    hasWaylandClients_.store(hasClients);
    if (anyMapped) {
        hasWaylandFrame_.store(true);
    }
    {
        std::lock_guard<std::mutex> lk(renderMutex_);
        latestLayers_ = std::move(layers);
        renderDirty_ = true;
    }
    renderCv_.notify_one();
}

void WaylandCompositor::renderLoop() {
    // Keep compositor rendering responsive on fast CPU cores even while GEGL runs filters
    setpriority(PRIO_PROCESS, 0, -6);

    while (running_.load()) {
        ANativeWindow *newWin = nullptr;
        int pw = 0, ph = 0;
        float sc = 1.5f;
        bool doAttach = false;
        bool doDetach = false;

        {
            std::lock_guard<std::mutex> lk(viewportMutex_);
            if (windowDestroyed_) {
                doDetach = true;
                windowDestroyed_ = false;
            } else if (windowChanged_ && pendingWindow_) {
                newWin = pendingWindow_;
                ANativeWindow_acquire(newWin);
                pw = physW_;
                ph = physH_;
                sc = displayScale_;
                doAttach = true;
                windowChanged_ = false;
            }
        }

        if (doDetach) {
            renderer_.detachWindow();
        } else if (doAttach && newWin) {
            renderer_.attachWindow(newWin, pw, ph, sc);
            ANativeWindow_release(newWin);
            std::lock_guard<std::mutex> lk(renderMutex_);
            renderDirty_ = true;
        }

        std::vector<RenderLayer> snapshot;
        std::vector<uint64_t> cleanupIds;
        std::vector<BootstrapStrokePoint> strokes;
        bool hasClients = hasWaylandClients_.load();
        bool shouldDraw = false;

        {
            std::unique_lock<std::mutex> lk(renderMutex_);
            renderCv_.wait(lk, [&]() {
                return !running_.load() || renderDirty_ || windowChanged_ || windowDestroyed_ || !staleTextures_.empty();
            });
            cleanupIds.swap(staleTextures_);
            if (renderDirty_ && renderer_.isReady()) {
                snapshot = latestLayers_; // lightweight shared_ptr copy (zero pixel copying)
                if (!hasClients) strokes = bootstrapStrokes_;
                renderDirty_ = false;
                shouldDraw = true;
            }
        }

        for (uint64_t id : cleanupIds) {
            renderer_.removeSurfaceTexture(id);
        }

        if (shouldDraw) {
            renderer_.renderLayers(snapshot, strokes, hasClients);
            if (waylandActive_.load()) {
                InputEvent doneEv;
                doneEv.type = InputEvent::Type::FrameDoneNotify;
                {
                    std::lock_guard<std::mutex> lk(inputMutex_);
                    inputQueue_.push_back(std::move(doneEv));
                }
                wakeWaylandLoop();
            }
        }
    }
    renderer_.detachWindow();
}

void WaylandCompositor::waylandLoop() {
#ifdef HAVE_WAYLAND_SERVER
    setpriority(PRIO_PROCESS, 0, -6);
    WaylandState state;
    state.owner = this;
    {
        std::lock_guard<std::mutex> lk(viewportMutex_);
        state.logicalW = std::max(320, static_cast<int>(std::round(physW_ / displayScale_)));
        state.logicalH = std::max(240, static_cast<int>(std::round(physH_ / displayScale_)));
        state.outputScale = (displayScale_ >= 1.75f) ? 2 : 1;
    }
    wl_ = &state;
    gActiveWs = &state;

    state.display = wl_display_create();
    if (!state.display) {
        LOGE("wl_display_create() failed");
        {
            std::lock_guard<std::mutex> lk(wlReadyMutex_);
            wlReady_ = true;
            wlStartOk_ = false;
        }
        wlReadyCv_.notify_all();
        return;
    }

    wl_display_init_shm(state.display);
    wl_display_add_shm_format(state.display, WL_SHM_FORMAT_ARGB8888);
    wl_display_add_shm_format(state.display, WL_SHM_FORMAT_XRGB8888);

    wl_global_create(state.display, &wl_compositor_interface, 4, &state, bind_compositor);
    wl_global_create(state.display, &wl_subcompositor_interface, 1, &state, bind_subcompositor);
    wl_global_create(state.display, &wl_output_interface, 3, &state, bind_output);
    wl_global_create(state.display, &wl_seat_interface, 5, &state, bind_seat);
    wl_global_create(state.display, &wl_data_device_manager_interface, 3, &state, bind_ddm);
    wl_global_create(state.display, &xdg_wm_base_interface, 3, &state, bind_wm_base);
    wl_global_create(state.display, &zwp_tablet_manager_v2_interface, 1, &state, bind_tablet_manager);

    // Remove any stale socket from previous crash
    std::string sockPath = config_.runtimeDir + "/" + config_.waylandDisplay;
    unlink(sockPath.c_str());

    if (wl_display_add_socket(state.display, config_.waylandDisplay.c_str()) != 0) {
        LOGE("wl_display_add_socket(%s) failed: %s", sockPath.c_str(), strerror(errno));
        wl_display_destroy(state.display);
        wl_ = nullptr;
        gActiveWs = nullptr;
        {
            std::lock_guard<std::mutex> lk(wlReadyMutex_);
            wlReady_ = true;
            wlStartOk_ = false;
        }
        wlReadyCv_.notify_all();
        return;
    }

    {
        std::lock_guard<std::mutex> lk(wlReadyMutex_);
        wlReady_ = true;
        wlStartOk_ = true;
    }
    wlReadyCv_.notify_all();
    LOGI("Wayland server listening at %s", sockPath.c_str());

    wl_event_loop *loop = wl_display_get_event_loop(state.display);
    int wlFd = wl_event_loop_get_fd(loop);

    while (running_.load()) {
        wl_display_flush_clients(state.display);

        struct pollfd fds[2];
        fds[0].fd = wlFd;
        fds[0].events = POLLIN;
        fds[1].fd = wakeFd_;
        fds[1].events = POLLIN;

        // Sleep cleanly with zero idle wakeups until Wayland client traffic or Android input/wakeup
        int ret = poll(fds, 2, -1);
        if (ret < 0 && errno == EINTR) continue;

        if (fds[1].revents & POLLIN) {
            uint64_t val = 0;
            ssize_t r = read(wakeFd_, &val, sizeof(val));
            (void)r;

            std::deque<InputEvent> local;
            {
                std::lock_guard<std::mutex> lk(inputMutex_);
                local.swap(inputQueue_);
            }
            for (const auto &ev : local) {
                state.handleInput(ev);
            }
            // Flush input immediately so GIMP starts painting on another core without delay
            wl_display_flush_clients(state.display);
        }

        if (fds[0].revents & POLLIN) {
            wl_event_loop_dispatch(loop, 0);
        }

        if (state.renderSnapshotPending) {
            bool forceFull = state.forceFullReuploadPending;
            state.renderSnapshotPending = false;
            state.forceFullReuploadPending = false;
            state.sendRenderSnapshot(forceFull);
        }
    }

    wl_display_destroy(state.display);
    unlink(sockPath.c_str());
    wl_ = nullptr;
    gActiveWs = nullptr;
#endif
}

std::string WaylandCompositor::getStatusSummary() const {
#ifdef HAVE_WAYLAND_SERVER
    if (launcher_.isRunning()) {
        return "Running " + launcher_.launchedBinaryName() + " via Wayland + GLES 3.2";
    }
    return "Wayland compositor ready (waiting for GIMP binary in jniLibs)";
#else
    return "GLES 3.2 stylus test canvas active (Milestone 1 bootstrap, draw with Lenovo Pen!)";
#endif
}

std::string WaylandCompositor::getDiagnosticLogs() const {
    return launcher_.getRecentLogs();
}

} // namespace gimp_android
