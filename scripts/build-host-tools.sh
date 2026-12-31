#!/usr/bin/env bash
# Builds host-native codegen tools (gperf, bison, glib-compile-resources,
# glib-genmarshal, glib-mkenums, gdk-pixbuf-pixdata) strictly inside $HOST_TOOLS
# with zero root privileges or network access needed.
set -euo pipefail
source "$(dirname "$0")/env.sh"

unset CC CXX AR RANLIB STRIP NM READELF CFLAGS CXXFLAGS LDFLAGS PKG_CONFIG_LIBDIR PKG_CONFIG_PATH
export PATH="$HOST_TOOLS/bin:/usr/local/bin:/usr/bin:/bin"
export PKG_CONFIG_PATH="$HOST_TOOLS/lib/pkgconfig:$HOST_TOOLS/lib64/pkgconfig:/usr/lib64/pkgconfig:/usr/share/pkgconfig"
export LD_LIBRARY_PATH="$HOST_TOOLS/lib:$HOST_TOOLS/lib64:${LD_LIBRARY_PATH:-}"
export CPPFLAGS="-I$HOST_TOOLS/include"
export LDFLAGS="-L$HOST_TOOLS/lib -Wl,-rpath,$HOST_TOOLS/lib"

HOST_BUILD="$BUILD_DIR/host"
mkdir -p "$HOST_BUILD"

build_host_gperf() {
    [ -f "$STAMPS_DIR/host-gperf" ] && return 0
    rm -rf "$HOST_BUILD/gperf-3.1"
    tar -xf "$DOWNLOADS_DIR/gperf-3.1.tar.gz" -C "$HOST_BUILD"
    (cd "$HOST_BUILD/gperf-3.1" && ./configure --prefix="$HOST_TOOLS" && make -j"$NPROC" && make install)
    touch "$STAMPS_DIR/host-gperf"
}

build_host_bison() {
    [ -f "$STAMPS_DIR/host-bison" ] && return 0
    rm -rf "$HOST_BUILD/bison-3.8.2"
    tar -xf "$DOWNLOADS_DIR/bison-3.8.2.tar.xz" -C "$HOST_BUILD"
    (cd "$HOST_BUILD/bison-3.8.2" && ./configure --prefix="$HOST_TOOLS" && make -j"$NPROC" && make install)
    touch "$STAMPS_DIR/host-bison"
}

build_host_zlib() {
    [ -f "$STAMPS_DIR/host-zlib" ] && return 0
    echo "=== Building host zlib ==="
    rm -rf "$HOST_BUILD/zlib-1.3.1"
    tar -xf "$DOWNLOADS_DIR/zlib-1.3.1.tar.gz" -C "$HOST_BUILD"
    (cd "$HOST_BUILD/zlib-1.3.1" && ./configure --prefix="$HOST_TOOLS" && make -j"$NPROC" && make install)
    touch "$STAMPS_DIR/host-zlib"
}

build_host_libffi() {
    [ -f "$STAMPS_DIR/host-libffi" ] && return 0
    echo "=== Building host libffi ==="
    rm -rf "$HOST_BUILD/libffi-3.4.6"
    tar -xf "$DOWNLOADS_DIR/libffi-3.4.6.tar.gz" -C "$HOST_BUILD"
    (cd "$HOST_BUILD/libffi-3.4.6" && ./configure --prefix="$HOST_TOOLS" --libdir="$HOST_TOOLS/lib" --disable-docs && make -j"$NPROC" && make install)
    touch "$STAMPS_DIR/host-libffi"
}

build_host_pcre2() {
    [ -f "$STAMPS_DIR/host-pcre2" ] && return 0
    echo "=== Building host pcre2 ==="
    rm -rf "$HOST_BUILD/pcre2-10.44" "$HOST_BUILD/pcre2-build"
    tar -xf "$DOWNLOADS_DIR/pcre2-10.44.tar.bz2" -C "$HOST_BUILD"
    cmake -S "$HOST_BUILD/pcre2-10.44" -B "$HOST_BUILD/pcre2-build" -G Ninja \
        -DCMAKE_INSTALL_PREFIX="$HOST_TOOLS" -DCMAKE_INSTALL_LIBDIR=lib \
        -DBUILD_SHARED_LIBS=ON -DPCRE2_BUILD_PCRE2GREP=OFF -DPCRE2_BUILD_TESTS=OFF -DPCRE2_SUPPORT_UNICODE=ON
    ninja -C "$HOST_BUILD/pcre2-build" -j"$NPROC" install
    touch "$STAMPS_DIR/host-pcre2"
}

build_host_glib_tools() {
    [ -f "$STAMPS_DIR/host-glib" ] && return 0
    echo "=== Building host GLib codegen tools ==="
    rm -rf "$HOST_BUILD/glib-2.82.4" "$HOST_BUILD/glib-build"
    tar -xf "$DOWNLOADS_DIR/glib-2.82.4.tar.xz" -C "$HOST_BUILD"
    meson setup "$HOST_BUILD/glib-build" "$HOST_BUILD/glib-2.82.4" \
        --prefix="$HOST_TOOLS" --libdir=lib --wrap-mode=nodownload \
        -Dc_link_args="-Wl,-rpath,$HOST_TOOLS/lib" \
        -Dtests=false -Dintrospection=disabled -Dlibmount=disabled \
        -Dselinux=disabled -Dman-pages=disabled -Ddocumentation=false \
        -Dsysprof=disabled
    ninja -C "$HOST_BUILD/glib-build" -j"$NPROC" install
    touch "$STAMPS_DIR/host-glib"
}

build_host_libpng() {
    [ -f "$STAMPS_DIR/host-libpng" ] && return 0
    echo "=== Building host libpng ==="
    rm -rf "$HOST_BUILD/libpng-1.6.44" "$HOST_BUILD/libpng-build"
    tar -xf "$DOWNLOADS_DIR/libpng-1.6.44.tar.xz" -C "$HOST_BUILD"
    cmake -S "$HOST_BUILD/libpng-1.6.44" -B "$HOST_BUILD/libpng-build" -G Ninja \
        -DCMAKE_INSTALL_PREFIX="$HOST_TOOLS" -DCMAKE_INSTALL_LIBDIR=lib \
        -DCMAKE_PREFIX_PATH="$HOST_TOOLS" \
        -DPNG_SHARED=ON -DPNG_STATIC=OFF -DPNG_TESTS=OFF -DPNG_EXECUTABLES=OFF
    ninja -C "$HOST_BUILD/libpng-build" -j"$NPROC" install
    touch "$STAMPS_DIR/host-libpng"
}

build_host_gdk_pixbuf_tools() {
    [ -f "$STAMPS_DIR/host-gdk-pixbuf" ] && return 0
    echo "=== Building host gdk-pixbuf-pixdata (with PNG) ==="
    rm -rf "$HOST_BUILD/gdk-pixbuf-2.42.12" "$HOST_BUILD/gdk-pixbuf-build"
    tar -xf "$DOWNLOADS_DIR/gdk-pixbuf-2.42.12.tar.xz" -C "$HOST_BUILD"
    meson setup "$HOST_BUILD/gdk-pixbuf-build" "$HOST_BUILD/gdk-pixbuf-2.42.12" \
        --prefix="$HOST_TOOLS" --libdir=lib --wrap-mode=nodownload \
        -Dc_link_args="-Wl,-rpath,$HOST_TOOLS/lib" \
        -Dtests=false -Dinstalled_tests=false -Dman=false -Dgtk_doc=false \
        -Dintrospection=disabled -Dpng=enabled -Dtiff=disabled -Djpeg=disabled \
        -Dbuiltin_loaders=png -Drelocatable=false
    ninja -C "$HOST_BUILD/gdk-pixbuf-build" -j"$NPROC" install
    touch "$STAMPS_DIR/host-gdk-pixbuf"
}

install_host_helpers() {
    mkdir -p "$HOST_TOOLS/bin" "$HOST_TOOLS/lib/pkgconfig"

    # Host wayland-scanner pkg-config entry for Meson cross-builds (wayland 1.23+)
    local ws_bin
    ws_bin="$(command -v wayland-scanner || true)"
    if [ -z "$ws_bin" ]; then
        echo "ERROR: wayland-scanner not found in PATH. Install your distro's wayland-devel / libwayland-dev package."
        exit 1
    fi
    local ws_ver
    ws_ver="$("$ws_bin" --version 2>&1 | awk '{print $NF}' | head -n 1)"
    ws_ver="${ws_ver:-1.23.1}"
    cat > "$HOST_TOOLS/lib/pkgconfig/wayland-scanner.pc" <<EOF
prefix=/usr
exec_prefix=\${prefix}
datarootdir=\${prefix}/share
pkgdatadir=\${datarootdir}/wayland
wayland_scanner=${ws_bin}

Name: Wayland Scanner
Description: Wayland scanner
Version: ${ws_ver}
EOF

    # Host drop-in replacement for GIMP's colorsvg2png build helper using host Rsvg + Cairo
    cat > "$HOST_TOOLS/bin/colorsvg2png" <<'PYEOF'
#!/usr/bin/env python3
"""Host drop-in replacement for GIMP's colorsvg2png build helper using host Rsvg + Cairo."""
import sys
import gi
gi.require_version("Rsvg", "2.0")
import cairo
from gi.repository import Rsvg

if len(sys.argv) != 4:
    sys.stderr.write("Usage: colorsvg2png svg-image png-output size\n")
    sys.exit(1)

svg_path, png_path, size_str = sys.argv[1], sys.argv[2], sys.argv[3]
size = int(size_str)

handle = Rsvg.Handle.new_from_file(svg_path)
surface = cairo.ImageSurface(cairo.FORMAT_ARGB32, size, size)
ctx = cairo.Context(surface)
viewport = Rsvg.Rectangle()
viewport.x = 0.0
viewport.y = 0.0
viewport.width = float(size)
viewport.height = float(size)
handle.render_document(ctx, viewport)
surface.write_to_png(png_path)
PYEOF
    chmod +x "$HOST_TOOLS/bin/colorsvg2png"
}

build_host_gperf
build_host_bison
build_host_zlib
build_host_libffi
build_host_pcre2
build_host_glib_tools
build_host_libpng
build_host_gdk_pixbuf_tools
install_host_helpers

echo "Host build tools ready in $HOST_TOOLS/bin:"
ls -la "$HOST_TOOLS/bin"
