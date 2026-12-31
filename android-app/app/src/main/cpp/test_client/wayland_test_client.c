// Minimal native Wayland client (xdg-shell + wl_shm + tablet-v2) for verifying
// our in-app Android Wayland compositor end-to-end before GTK 3 / GIMP are staged.
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <wayland-client.h>

#include "xdg-shell-client-protocol.h"

struct App {
    struct wl_display *display;
    struct wl_compositor *compositor;
    struct wl_shm *shm;
    struct xdg_wm_base *wm_base;
    struct wl_surface *surface;
    struct xdg_surface *xdg_surface;
    struct xdg_toplevel *toplevel;
    int width;
    int height;
    int configured;
    int running;
};

static int make_shm_file(size_t size) {
    int fd = -1;
#ifdef __NR_memfd_create
    fd = (int)syscall(__NR_memfd_create, "wl_test_buf", MFD_CLOEXEC);
#endif
    if (fd < 0) {
        const char *rt = getenv("XDG_RUNTIME_DIR");
        char path[256];
        snprintf(path, sizeof(path), "%s/wlbufXXXXXX", rt ? rt : "/tmp");
        fd = mkstemp(path);
        if (fd >= 0) unlink(path);
    }
    if (fd >= 0 && ftruncate(fd, (off_t)size) < 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static void draw_frame(struct App *app) {
    int w = app->width > 0 ? app->width : 1280;
    int h = app->height > 0 ? app->height : 800;
    int stride = w * 4;
    size_t size = (size_t)stride * (size_t)h;

    int fd = make_shm_file(size);
    if (fd < 0) return;

    uint32_t *pixels = (uint32_t *)mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (pixels == MAP_FAILED) {
        close(fd);
        return;
    }

    // Crisp GIMP dark workspace grid + accent banner
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            int check = ((x / 32) + (y / 32)) & 1;
            uint8_t bg = check ? 0x2A : 0x22;
            uint32_t col = 0xFF000000u | ((uint32_t)bg << 16) | ((uint32_t)bg << 8) | bg;
            if (y < 48) col = 0xFF2E3440u;
            else if (x < 64) col = 0xFF242830u;
            else if (x > w - 220) col = 0xFF242830u;
            pixels[y * w + x] = col;
        }
    }
    munmap(pixels, size);

    struct wl_shm_pool *pool = wl_shm_create_pool(app->shm, fd, (int32_t)size);
    struct wl_buffer *buf = wl_shm_pool_create_buffer(pool, 0, w, h, stride, WL_SHM_FORMAT_XRGB8888);
    wl_shm_pool_destroy(pool);
    close(fd);

    wl_surface_attach(app->surface, buf, 0, 0);
    wl_surface_damage(app->surface, 0, 0, w, h);
    wl_surface_commit(app->surface);
}

static void xdg_wm_base_ping(void *data, struct xdg_wm_base *wm, uint32_t serial) {
    (void)data;
    xdg_wm_base_pong(wm, serial);
}
static const struct xdg_wm_base_listener wm_base_listener = { .ping = xdg_wm_base_ping };

static void xdg_toplevel_configure(void *data, struct xdg_toplevel *tl,
                                   int32_t w, int32_t h, struct wl_array *states) {
    (void)tl; (void)states;
    struct App *app = (struct App *)data;
    if (w > 0) app->width = w;
    if (h > 0) app->height = h;
}
static void xdg_toplevel_close(void *data, struct xdg_toplevel *tl) {
    (void)tl;
    ((struct App *)data)->running = 0;
}
static const struct xdg_toplevel_listener toplevel_listener = {
    .configure = xdg_toplevel_configure,
    .close = xdg_toplevel_close,
};

static void xdg_surface_configure(void *data, struct xdg_surface *xs, uint32_t serial) {
    struct App *app = (struct App *)data;
    xdg_surface_ack_configure(xs, serial);
    app->configured = 1;
    draw_frame(app);
}
static const struct xdg_surface_listener xdg_surface_listener = { .configure = xdg_surface_configure };

static void registry_global(void *data, struct wl_registry *reg, uint32_t name,
                            const char *iface, uint32_t version) {
    struct App *app = (struct App *)data;
    if (strcmp(iface, wl_compositor_interface.name) == 0) {
        app->compositor = (struct wl_compositor *)wl_registry_bind(reg, name, &wl_compositor_interface, version < 4 ? version : 4);
    } else if (strcmp(iface, wl_shm_interface.name) == 0) {
        app->shm = (struct wl_shm *)wl_registry_bind(reg, name, &wl_shm_interface, 1);
    } else if (strcmp(iface, xdg_wm_base_interface.name) == 0) {
        app->wm_base = (struct xdg_wm_base *)wl_registry_bind(reg, name, &xdg_wm_base_interface, 1);
        xdg_wm_base_add_listener(app->wm_base, &wm_base_listener, app);
    }
}
static void registry_remove(void *data, struct wl_registry *reg, uint32_t name) {
    (void)data; (void)reg; (void)name;
}
static const struct wl_registry_listener registry_listener = {
    .global = registry_global,
    .global_remove = registry_remove,
};

int main(void) {
    struct App app = {0};
    app.width = 1280;
    app.height = 800;
    app.running = 1;

    app.display = wl_display_connect(NULL);
    if (!app.display) {
        fprintf(stderr, "wayland_test_client: failed to connect to Wayland display\n");
        return 1;
    }

    struct wl_registry *reg = wl_display_get_registry(app.display);
    wl_registry_add_listener(reg, &registry_listener, &app);
    wl_display_roundtrip(app.display);

    if (!app.compositor || !app.shm || !app.wm_base) {
        fprintf(stderr, "wayland_test_client: missing required globals\n");
        return 1;
    }

    app.surface = wl_compositor_create_surface(app.compositor);
    app.xdg_surface = xdg_wm_base_get_xdg_surface(app.wm_base, app.surface);
    xdg_surface_add_listener(app.xdg_surface, &xdg_surface_listener, &app);
    app.toplevel = xdg_surface_get_toplevel(app.xdg_surface);
    xdg_toplevel_add_listener(app.toplevel, &toplevel_listener, &app);
    xdg_toplevel_set_title(app.toplevel, "GIMP Android Wayland Verification");
    wl_surface_commit(app.surface);

    while (app.running && wl_display_dispatch(app.display) != -1) {
    }
    wl_display_disconnect(app.display);
    return 0;
}
