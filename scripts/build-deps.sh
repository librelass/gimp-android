#!/usr/bin/env bash
# Staged, resumable Android NDK (arm64-v8a, API 29, 16KB aligned, unversioned SONAME)
# cross-compilation pipeline for all GIMP 3.2.8 dependencies.
# Usage: build-deps.sh [stage1|stage2|stage3|all]
set -euo pipefail
source "$(dirname "$0")/env.sh"

STAGE="${1:-all}"
CROSS_FILE="$BUILD_DIR/android-arm64-cross.ini"
TARGET_BUILD="$BUILD_DIR/arm64"
mkdir -p "$TARGET_BUILD"

if [ -z "$ANDROID_NDK_HOME" ] || [ ! -d "$TOOLCHAIN" ]; then
    echo "ERROR: Android NDK not found at $ANDROID_NDK_HOME"
    exit 1
fi

"$PROJECT_ROOT/scripts/gen-meson-cross.sh"

extract_src() {
    local archive="$1"
    local dir="$2"
    rm -rf "$TARGET_BUILD/$dir"
    tar -xf "$DOWNLOADS_DIR/$archive" -C "$TARGET_BUILD"
}

meson_build() {
    local name="$1"
    local src_dir="$2"
    shift 2
    local bdir="$TARGET_BUILD/${name}-build"
    rm -rf "$bdir"
    meson setup "$bdir" "$TARGET_BUILD/$src_dir" \
        --cross-file="$CROSS_FILE" \
        --prefix="$SYSROOT" \
        --libdir=lib \
        --buildtype=release \
        --wrap-mode=nodownload \
        -Dbuild.pkg_config_path="$HOST_TOOLS/lib/pkgconfig" \
        "$@"
    ninja -C "$bdir" -j"$NPROC" install
}

cmake_build() {
    local name="$1"
    local src_dir="$2"
    shift 2
    local bdir="$TARGET_BUILD/${name}-build"
    rm -rf "$bdir"
    cmake -S "$TARGET_BUILD/$src_dir" -B "$bdir" -G Ninja \
        -DCMAKE_POLICY_VERSION_MINIMUM=3.5 \
        -DCMAKE_SYSTEM_NAME=Android \
        -DCMAKE_ANDROID_ARCH_ABI=arm64-v8a \
        -DCMAKE_ANDROID_NDK="$ANDROID_NDK_HOME" \
        -DANDROID_NDK="$ANDROID_NDK_HOME" \
        -DCMAKE_SYSTEM_VERSION="$ANDROID_API" \
        -DCMAKE_C_COMPILER="$CC" \
        -DCMAKE_CXX_COMPILER="$CXX" \
        -DCMAKE_INSTALL_PREFIX="$SYSROOT" \
        -DCMAKE_INSTALL_LIBDIR=lib \
        -DCMAKE_PREFIX_PATH="$SYSROOT" \
        -DCMAKE_FIND_ROOT_PATH="$SYSROOT" \
        -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_SHARED_LINKER_FLAGS="-L${SYSROOT}/lib -Wl,-z,max-page-size=16384" \
        -DCMAKE_EXE_LINKER_FLAGS="-L${SYSROOT}/lib -Wl,-z,max-page-size=16384" \
        "$@"
    ninja -C "$bdir" -j"$NPROC" install
}

autotools_build() {
    local name="$1"
    local src_dir="$2"
    shift 2
    (
        cd "$TARGET_BUILD/$src_dir"
        ./configure \
            --host="$TARGET_TRIPLE" \
            --prefix="$SYSROOT" \
            --libdir="$SYSROOT/lib" \
            --enable-shared --disable-static \
            "$@"
        make -j"$NPROC"
        make install
    )
}

# ==================== STAGE 1: Core Foundation & Wayland ====================
run_stage1() {
    if [ ! -f "$STAMPS_DIR/zlib" ]; then
        echo "=== [1/11] zlib ==="
        extract_src "zlib-1.3.1.tar.gz" "zlib-1.3.1"
        cmake_build "zlib" "zlib-1.3.1" -DZLIB_BUILD_EXAMPLES=OFF
        touch "$STAMPS_DIR/zlib"
    fi

    if [ ! -f "$STAMPS_DIR/bzip2" ]; then
        echo "=== [2/11] bzip2 ==="
        extract_src "bzip2-1.0.8.tar.gz" "bzip2-1.0.8"
        (
            cd "$TARGET_BUILD/bzip2-1.0.8"
            make -j"$NPROC" -f Makefile-libbz2_so CC="$CC" CFLAGS="$CFLAGS -D_FILE_OFFSET_BITS=64"
            cp -f libbz2.so.1.0.8 "$SYSROOT/lib/libbz2.so"
            cp -f bzlib.h "$SYSROOT/include/"
            cat > "$SYSROOT/lib/pkgconfig/bzip2.pc" <<PC
prefix=$SYSROOT
libdir=\${prefix}/lib
includedir=\${prefix}/include
Name: bzip2
Description: bzip2 compression library
Version: 1.0.8
Libs: -L\${libdir} -lbz2
Cflags: -I\${includedir}
PC
        )
        touch "$STAMPS_DIR/bzip2"
    fi

    if [ ! -f "$STAMPS_DIR/xz" ]; then
        echo "=== [3/11] xz (liblzma) ==="
        extract_src "xz-5.6.3.tar.xz" "xz-5.6.3"
        autotools_build "xz" "xz-5.6.3" --disable-xz --disable-xzdec --disable-lzmadec --disable-lzmainfo --disable-scripts --disable-doc
        touch "$STAMPS_DIR/xz"
    fi

    if [ ! -f "$STAMPS_DIR/libffi" ]; then
        echo "=== [4/11] libffi ==="
        extract_src "libffi-3.4.6.tar.gz" "libffi-3.4.6"
        autotools_build "libffi" "libffi-3.4.6" --disable-docs
        touch "$STAMPS_DIR/libffi"
    fi

    if [ ! -f "$STAMPS_DIR/expat" ]; then
        echo "=== [5/11] expat ==="
        extract_src "expat-2.6.4.tar.xz" "expat-2.6.4"
        cmake_build "expat" "expat-2.6.4" -DEXPAT_BUILD_TOOLS=OFF -DEXPAT_BUILD_EXAMPLES=OFF -DEXPAT_BUILD_TESTS=OFF -DEXPAT_BUILD_DOCS=OFF
        touch "$STAMPS_DIR/expat"
    fi

    if [ ! -f "$STAMPS_DIR/pcre2" ]; then
        echo "=== [6/11] pcre2 ==="
        extract_src "pcre2-10.44.tar.bz2" "pcre2-10.44"
        autotools_build "pcre2" "pcre2-10.44" --enable-unicode --enable-jit --disable-pcre2test --disable-pcre2grep-libz
        touch "$STAMPS_DIR/pcre2"
    fi

    if [ ! -f "$STAMPS_DIR/libiconv" ]; then
        echo "=== [7/11] libiconv ==="
        extract_src "libiconv-1.17.tar.gz" "libiconv-1.17"
        autotools_build "libiconv" "libiconv-1.17" --enable-extra-encodings
        touch "$STAMPS_DIR/libiconv"
    fi

    if [ ! -f "$STAMPS_DIR/gettext" ]; then
        echo "=== [8/11] gettext (libintl) ==="
        extract_src "gettext-0.22.5.tar.xz" "gettext-0.22.5"
        (
            cd "$TARGET_BUILD/gettext-0.22.5/gettext-runtime"
            ./configure --host="$TARGET_TRIPLE" --prefix="$SYSROOT" --libdir="$SYSROOT/lib" \
                --enable-shared --disable-static --disable-java --disable-csharp --disable-libasprintf \
                --with-libiconv-prefix="$SYSROOT" \
                ac_cv_func_strchrnul=no
            make -j"$NPROC" -C intl
            make -C intl install
        )
        touch "$STAMPS_DIR/gettext"
    fi

    if [ ! -f "$STAMPS_DIR/wayland" ]; then
        echo "=== [9/11] wayland (client + server) ==="
        extract_src "wayland-1.23.1.tar.xz" "wayland-1.23.1"
        meson_build "wayland" "wayland-1.23.1" \
            -Dscanner=false -Ddocumentation=false -Dtests=false -Ddtd_validation=false
        touch "$STAMPS_DIR/wayland"
    fi

    if [ ! -f "$STAMPS_DIR/wayland-protocols" ]; then
        echo "=== [10/11] wayland-protocols + compositor protocol codegen ==="
        extract_src "wayland-protocols-1.38.tar.xz" "wayland-protocols-1.38"
        meson_build "wayland-protocols" "wayland-protocols-1.38" -Dtests=false

        # Generate C server protocol bindings for our in-app Android Wayland compositor
        GEN_DIR="$ANDROID_APP_DIR/app/src/main/cpp/generated"
        mkdir -p "$GEN_DIR"
        wayland-scanner server-header \
            "$SYSROOT/share/wayland-protocols/stable/xdg-shell/xdg-shell.xml" \
            "$GEN_DIR/xdg-shell-server-protocol.h"
        wayland-scanner private-code \
            "$SYSROOT/share/wayland-protocols/stable/xdg-shell/xdg-shell.xml" \
            "$GEN_DIR/xdg-shell-protocol.c"
        wayland-scanner server-header \
            "$SYSROOT/share/wayland-protocols/unstable/tablet/tablet-unstable-v2.xml" \
            "$GEN_DIR/tablet-unstable-v2-server-protocol.h"
        wayland-scanner private-code \
            "$SYSROOT/share/wayland-protocols/unstable/tablet/tablet-unstable-v2.xml" \
            "$GEN_DIR/tablet-unstable-v2-protocol.c"
        touch "$STAMPS_DIR/wayland-protocols"
    fi

    if [ ! -f "$STAMPS_DIR/libxkbcommon" ]; then
        echo "=== [11/11] libxkbcommon ==="
        extract_src "libxkbcommon-1.7.0.tar.xz" "libxkbcommon-1.7.0"
        meson_build "libxkbcommon" "libxkbcommon-1.7.0" \
            -Denable-x11=false -Denable-wayland=false -Denable-docs=false \
            -Denable-xkbregistry=false -Denable-bash-completion=false
        touch "$STAMPS_DIR/libxkbcommon"
    fi

    echo "Stage 1 complete!"
}

# ==================== STAGE 2: GLib, Graphics & GTK 3 ====================
run_stage2() {
    if [ ! -f "$STAMPS_DIR/glib" ]; then
        echo "=== [1/18] glib ==="
        extract_src "glib-2.82.4.tar.xz" "glib-2.82.4"
        meson_build "glib" "glib-2.82.4" \
            -Dtests=false -Dintrospection=disabled -Dlibmount=disabled \
            -Dselinux=disabled -Dxattr=false -Dman-pages=disabled \
            -Ddocumentation=false -Dsysprof=disabled -Dlibelf=disabled
        touch "$STAMPS_DIR/glib"
    fi

    if [ ! -f "$STAMPS_DIR/libxml2" ]; then
        echo "=== [2/18] libxml2 ==="
        extract_src "libxml2-2.13.5.tar.xz" "libxml2-2.13.5"
        cmake_build "libxml2" "libxml2-2.13.5" \
            -DBUILD_SHARED_LIBS=ON -DLIBXML2_WITH_PYTHON=OFF -DLIBXML2_WITH_TESTS=OFF \
            -DLIBXML2_WITH_PROGRAMS=OFF -DLIBXML2_WITH_LZMA=ON -DLIBXML2_WITH_ZLIB=ON \
            -DLIBXML2_WITH_ICONV=ON
        touch "$STAMPS_DIR/libxml2"
    fi

    if [ ! -f "$STAMPS_DIR/libyaml" ]; then
        echo "=== [3/18] libyaml ==="
        extract_src "yaml-0.2.5.tar.gz" "yaml-0.2.5"
        autotools_build "libyaml" "yaml-0.2.5"
        [ -f "$SYSROOT/lib/libyaml-0.so" ] && [ ! -e "$SYSROOT/lib/libyaml.so" ] && ln -sf libyaml-0.so "$SYSROOT/lib/libyaml.so"
        touch "$STAMPS_DIR/libyaml"
    fi

    if [ ! -f "$STAMPS_DIR/libpng" ]; then
        echo "=== [4/18] libpng ==="
        extract_src "libpng-1.6.44.tar.xz" "libpng-1.6.44"
        cmake_build "libpng" "libpng-1.6.44" -DPNG_SHARED=ON -DPNG_STATIC=OFF -DPNG_TESTS=OFF -DPNG_EXECUTABLES=OFF
        touch "$STAMPS_DIR/libpng"
    fi

    if [ ! -f "$STAMPS_DIR/libjpeg-turbo" ]; then
        echo "=== [5/18] libjpeg-turbo ==="
        extract_src "libjpeg-turbo-3.0.4.tar.gz" "libjpeg-turbo-3.0.4"
        cmake_build "libjpeg-turbo" "libjpeg-turbo-3.0.4" -DENABLE_SHARED=ON -DENABLE_STATIC=OFF -DWITH_TURBOJPEG=ON
        touch "$STAMPS_DIR/libjpeg-turbo"
    fi

    if [ ! -f "$STAMPS_DIR/libtiff" ]; then
        echo "=== [6/18] libtiff ==="
        extract_src "tiff-4.7.0.tar.gz" "tiff-4.7.0"
        cmake_build "libtiff" "tiff-4.7.0" \
            -DBUILD_SHARED_LIBS=ON -Dtiff-tools=OFF -Dtiff-tests=OFF -Dtiff-contrib=OFF -Dtiff-docs=OFF
        touch "$STAMPS_DIR/libtiff"
    fi

    if [ ! -f "$STAMPS_DIR/libwebp" ]; then
        echo "=== [7/18] libwebp ==="
        extract_src "libwebp-1.4.0.tar.gz" "libwebp-1.4.0"
        cmake_build "libwebp" "libwebp-1.4.0" \
            -DBUILD_SHARED_LIBS=ON -DWEBP_BUILD_ANIM_UTILS=OFF -DWEBP_BUILD_CWEBP=OFF \
            -DWEBP_BUILD_DWEBP=OFF -DWEBP_BUILD_GIF2WEBP=OFF -DWEBP_BUILD_IMG2WEBP=OFF \
            -DWEBP_BUILD_VWEBP=OFF -DWEBP_BUILD_WEBPINFO=OFF -DWEBP_BUILD_WEBPMUX=OFF \
            -DWEBP_BUILD_EXTRAS=OFF -DWEBP_BUILD_LIBWEBPMUX=ON
        touch "$STAMPS_DIR/libwebp"
    fi

    if [ ! -f "$STAMPS_DIR/freetype-bootstrap" ]; then
        echo "=== [8/18] freetype (pass 1) ==="
        extract_src "freetype-2.13.3.tar.xz" "freetype-2.13.3"
        meson_build "freetype1" "freetype-2.13.3" \
            -Dharfbuzz=disabled -Dpng=enabled -Dzlib=enabled -Dbzip2=enabled -Dbrotli=disabled -Dtests=disabled
        touch "$STAMPS_DIR/freetype-bootstrap"
    fi

    if [ ! -f "$STAMPS_DIR/fribidi" ]; then
        echo "=== [9/18] fribidi ==="
        extract_src "fribidi-1.0.16.tar.xz" "fribidi-1.0.16"
        meson_build "fribidi" "fribidi-1.0.16" -Ddocs=false -Dtests=false -Dbin=false
        touch "$STAMPS_DIR/fribidi"
    fi

    if [ ! -f "$STAMPS_DIR/harfbuzz" ]; then
        echo "=== [10/18] harfbuzz ==="
        extract_src "harfbuzz-10.1.0.tar.xz" "harfbuzz-10.1.0"
        meson_build "harfbuzz" "harfbuzz-10.1.0" \
            -Dglib=enabled -Dfreetype=enabled -Dcairo=disabled -Dicu=disabled \
            -Dtests=disabled -Ddocs=disabled -Dbenchmark=disabled -Dutilities=disabled -Dintrospection=disabled
        touch "$STAMPS_DIR/harfbuzz"
    fi

    if [ ! -f "$STAMPS_DIR/freetype" ]; then
        echo "=== [11/18] freetype (pass 2 with harfbuzz) ==="
        meson_build "freetype2" "freetype-2.13.3" \
            -Dharfbuzz=enabled -Dpng=enabled -Dzlib=enabled -Dbzip2=enabled -Dbrotli=disabled -Dtests=disabled
        touch "$STAMPS_DIR/freetype"
    fi

    if [ ! -f "$STAMPS_DIR/fontconfig" ]; then
        echo "=== [12/18] fontconfig ==="
        extract_src "fontconfig-2.15.0.tar.xz" "fontconfig-2.15.0"
        meson_build "fontconfig" "fontconfig-2.15.0" \
            -Ddoc=disabled -Dtests=disabled -Dtools=disabled -Dnls=disabled
        touch "$STAMPS_DIR/fontconfig"
    fi

    if [ ! -f "$STAMPS_DIR/pixman" ]; then
        echo "=== [13/18] pixman ==="
        extract_src "pixman-0.44.0.tar.gz" "pixman-0.44.0"
        meson_build "pixman" "pixman-0.44.0" -Dtests=disabled -Ddemos=disabled -Dlibpng=enabled
        touch "$STAMPS_DIR/pixman"
    fi

    if [ ! -f "$STAMPS_DIR/cairo" ]; then
        echo "=== [14/18] cairo ==="
        extract_src "cairo-1.18.2.tar.bz2" "cairo-1.18.2"
        meson_build "cairo" "cairo-1.18.2" \
            -Dtests=disabled -Dxcb=disabled -Dxlib=disabled -Dxlib-xcb=disabled \
            -Dquartz=disabled -Dspectre=disabled -Dsymbol-lookup=disabled \
            -Dfreetype=enabled -Dfontconfig=enabled -Dglib=enabled -Dpng=enabled -Dzlib=enabled
        touch "$STAMPS_DIR/cairo"
    fi

    if [ ! -f "$STAMPS_DIR/pango" ]; then
        echo "=== [15/18] pango ==="
        extract_src "pango-1.54.0.tar.xz" "pango-1.54.0"
        meson_build "pango" "pango-1.54.0" \
            -Dintrospection=disabled -Dgtk_doc=false -Dbuild-testsuite=false \
            -Dbuild-examples=false -Dfontconfig=enabled -Dfreetype=enabled -Dcairo=enabled -Dlibthai=disabled
        touch "$STAMPS_DIR/pango"
    fi

    if [ ! -f "$STAMPS_DIR/gdk-pixbuf" ]; then
        echo "=== [16/18] gdk-pixbuf ==="
        extract_src "gdk-pixbuf-2.42.12.tar.xz" "gdk-pixbuf-2.42.12"
        meson_build "gdk-pixbuf" "gdk-pixbuf-2.42.12" \
            -Dintrospection=disabled -Dtests=false -Dinstalled_tests=false -Dman=false \
            -Dgtk_doc=false -Dpng=enabled -Djpeg=enabled -Dtiff=enabled \
            -Dbuiltin_loaders=all -Drelocatable=false -Dothers=enabled
        touch "$STAMPS_DIR/gdk-pixbuf"
    fi

    if [ ! -f "$STAMPS_DIR/atk" ]; then
        echo "=== [17a/18] atk ==="
        extract_src "atk-2.38.0.tar.xz" "atk-2.38.0"
        meson_build "atk" "atk-2.38.0" -Dintrospection=false -Ddocs=false
        touch "$STAMPS_DIR/atk"
    fi

    if [ ! -f "$STAMPS_DIR/libepoxy" ]; then
        echo "=== [17b/18] libepoxy ==="
        extract_src "libepoxy-1.5.10.tar.xz" "libepoxy-1.5.10"
        meson_build "libepoxy" "libepoxy-1.5.10" -Dglx=no -Dx11=false -Degl=yes -Ddocs=false -Dtests=false
        touch "$STAMPS_DIR/libepoxy"
    fi

    if [ ! -f "$STAMPS_DIR/libcroco" ]; then
        echo "=== [17c/18] libcroco ==="
        extract_src "libcroco-0.6.13.tar.xz" "libcroco-0.6.13"
        autotools_build "libcroco" "libcroco-0.6.13" --disable-Bsymbolic
        touch "$STAMPS_DIR/libcroco"
    fi

    if [ ! -f "$STAMPS_DIR/librsvg" ]; then
        echo "=== [17d/18] librsvg 2.40.21 ==="
        extract_src "librsvg-2.40.21.tar.xz" "librsvg-2.40.21"
        (
            export CFLAGS="$CFLAGS -Wno-incompatible-function-pointer-types"
            autotools_build "librsvg" "librsvg-2.40.21" \
                --disable-introspection --enable-pixbuf-loader --disable-tools --disable-gtk-doc \
                --disable-Bsymbolic
        )
        touch "$STAMPS_DIR/librsvg"
    fi

    if [ ! -f "$STAMPS_DIR/gtk3" ]; then
        echo "=== [18/18] GTK 3.24 (Wayland-only) ==="
        extract_src "gtk+-3.24.43.tar.xz" "gtk+-3.24.43"
        # Android Bionic does not declare shm_open/shm_unlink; GTK already prefers memfd_create,
        # and on Android we provide an XDG_RUNTIME_DIR mkstemp+unlink fallback.
        python3 - "$TARGET_BUILD/gtk+-3.24.43/gdk/wayland/gdkdisplay-wayland.c" <<'PYEOF'
import pathlib, sys
p = pathlib.Path(sys.argv[1])
t = p.read_text()
old = """#if defined (__FreeBSD__)
          ret = shm_open (SHM_ANON, O_CREAT | O_EXCL | O_RDWR | O_CLOEXEC, 0600);
#else"""
new = """#if defined (__FreeBSD__)
          ret = shm_open (SHM_ANON, O_CREAT | O_EXCL | O_RDWR | O_CLOEXEC, 0600);
#elif defined (__ANDROID__)
          {
            const char *rt = getenv ("XDG_RUNTIME_DIR");
            char tmpl[256];
            snprintf (tmpl, sizeof (tmpl), "%s/gdk-wl-XXXXXX", rt ? rt : "/data/local/tmp");
            ret = mkstemp (tmpl);
            if (ret >= 0) { unlink (tmpl); fcntl (ret, F_SETFD, FD_CLOEXEC); }
          }
#else"""
old_fallback = "if (ret < 0 && errno == ENOSYS)\n            force_shm_open = TRUE;"
new_fallback = "if (ret < 0)\n            force_shm_open = TRUE;"
if old_fallback in t:
    t = t.replace(old_fallback, new_fallback, 1)
if old in t and "defined (__ANDROID__)" not in t:
    t = t.replace(old, new, 1)
p.write_text(t)
PYEOF
        meson_build "gtk3" "gtk+-3.24.43" \
            -Dx11_backend=false -Dwayland_backend=true -Dbroadway_backend=false \
            -Dintrospection=false -Ddemos=true -Dexamples=false -Dtests=false \
            -Dinstalled_tests=false -Dgtk_doc=false -Dprint_backends=file \
            -Dcolord=no -Dcloudproviders=false -Dprofiler=false -Dtracker3=false
        touch "$STAMPS_DIR/gtk3"
    fi

    echo "Stage 2 complete!"
}

# ==================== STAGE 3: Imaging, GEGL, Brushes, Metadata ====================
run_stage3() {
    if [ ! -f "$STAMPS_DIR/lcms2" ]; then
        echo "=== [1/10] lcms2 ==="
        extract_src "lcms2-2.16.tar.gz" "lcms2-2.16"
        meson_build "lcms2" "lcms2-2.16" -Dutils=false -Dsamples=false
        touch "$STAMPS_DIR/lcms2"
    fi

    if [ ! -f "$STAMPS_DIR/json-glib" ]; then
        echo "=== [2/10] json-glib ==="
        extract_src "json-glib-1.10.0.tar.xz" "json-glib-1.10.0"
        meson_build "json-glib" "json-glib-1.10.0" \
            -Dintrospection=disabled -Ddocumentation=disabled -Dman=false -Dtests=false -Dnls=disabled
        touch "$STAMPS_DIR/json-glib"
    fi

    if [ ! -f "$STAMPS_DIR/json-c" ]; then
        echo "=== [3/10] json-c ==="
        extract_src "json-c-0.18.tar.gz" "json-c-0.18"
        cmake_build "json-c" "json-c-0.18" -DBUILD_SHARED_LIBS=ON -DBUILD_STATIC_LIBS=OFF -DBUILD_TESTING=OFF -DBUILD_APPS=OFF
        touch "$STAMPS_DIR/json-c"
    fi

    if [ ! -f "$STAMPS_DIR/libmypaint" ]; then
        echo "=== [4/10] libmypaint + mypaint-brushes ==="
        extract_src "libmypaint-1.6.1.tar.xz" "libmypaint-1.6.1"
        autotools_build "libmypaint" "libmypaint-1.6.1" --disable-introspection --disable-docs --disable-gegl --disable-i18n

        extract_src "mypaint-brushes-2.0.2.tar.xz" "mypaint-brushes-2.0.2"
        (cd "$TARGET_BUILD/mypaint-brushes-2.0.2" && ./configure --prefix="$SYSROOT" && make install)
        touch "$STAMPS_DIR/libmypaint"
    fi

    if [ ! -f "$STAMPS_DIR/babl" ]; then
        echo "=== [5/10] babl 0.1.118 ==="
        extract_src "babl-0.1.118.tar.xz" "babl-0.1.118"
        # Android 16:
        # 1) Filter BABL_PATH scanning to libbabl_ext_*.so inside nativeLibraryDir
        # 2) Only expand leading '~/' in expand_path() so Android's /data/app/~~HASH==/ paths aren't mangled
        # 3) Mirror babl_log/babl_fatal to stderr on Android and skip /tmp/babl.gdb shellout
        python3 - "$TARGET_BUILD/babl-0.1.118/babl" <<'PYEOF'
import pathlib, sys
d = pathlib.Path(sys.argv[1])
p = d / "babl-extension.c"
t = p.read_text()
old = '      if ((extension = strrchr (entry, \'.\')) != NULL &&\n          !strcmp (extension, SHREXT))'
new = '      if ((extension = strrchr (entry, \'.\')) != NULL &&\n          !strcmp (extension, SHREXT) &&\n          (!getenv ("GIMP3_ANDROID_PLUGINDIR") || strncmp (entry, "libbabl_ext_", 12) == 0))'
if old in t and "libbabl_ext_" not in t:
    t = t.replace(old, new, 1)
old_tilde = """      switch (*src)
        {
          case '~':
#ifndef _WIN64
            home = getenv ("HOME");
#else
            _dupenv_s (&home, NULL, "HOME");
#endif
            if (NULL != home)
              dst = babl_strcat (dst, home);
            break;

          default:
          {
            char tmp[2] = "?";
            tmp[0] = *src;
            dst    = babl_strcat (dst, tmp);
          }
        }"""
new_tilde = """      if (*src == '~' && src == path && (src[1] == '/' || src[1] == '\\0'))
        {
#ifndef _WIN64
          home = getenv ("HOME");
#else
          _dupenv_s (&home, NULL, "HOME");
#endif
          if (NULL != home)
            dst = babl_strcat (dst, home);
        }
      else
        {
          char tmp[2] = "?";
          tmp[0] = *src;
          dst    = babl_strcat (dst, tmp);
        }"""
if old_tilde in t:
    t = t.replace(old_tilde, new_tilde, 1)
p.write_text(t)

ic = d / "babl-internal.c"
ict = ic.read_text()
if "#ifdef __ANDROID__" not in ict:
    ict = ict.replace(
        "babl_backtrack (void)\n{\n",
        "babl_backtrack (void)\n{\n#ifdef __ANDROID__\n  return 0;\n#endif\n",
        1
    )
    ic.write_text(ict)

ih = d / "babl-internal.h"
iht = ih.read_text()
old_log = """#ifdef __ANDROID_API__
  __android_log_vprint (ANDROID_LOG_DEBUG, "BABL",
                        fmt, varg);
#else
  vfprintf (stderr, fmt, varg);
  fprintf (stderr, "\\n");
  fflush (NULL);
#endif"""
new_log = """#ifdef __ANDROID_API__
  {
    va_list varg_copy;
    va_copy (varg_copy, varg);
    __android_log_vprint (ANDROID_LOG_DEBUG, "BABL", fmt, varg_copy);
    va_end (varg_copy);
  }
#endif
  vfprintf (stderr, fmt, varg);
  fprintf (stderr, "\\n");
  fflush (stderr);"""
if old_log in iht:
    iht = iht.replace(old_log, new_log, 1)
    ih.write_text(iht)
PYEOF
        meson_build "babl" "babl-0.1.118" \
            -Denable-gir=false -Denable-vapi=false -Dwith-docs=false -Dgi-docgen=disabled -Dwith-lcms=enabled -Denable-sse=false -Denable-mmx=false
        touch "$STAMPS_DIR/babl"
    fi

    if [ ! -f "$STAMPS_DIR/gegl" ]; then
        echo "=== [6/10] gegl 0.4.66 ==="
        extract_src "gegl-0.4.66.tar.xz" "gegl-0.4.66"
        # Android 16: filter GEGL_PATH scanning to libgegl_op_*.so inside nativeLibraryDir
        # and fix 2-arg pthread_setname_np on Android (Bionic matches Linux, not macOS 1-arg).
        python3 - "$TARGET_BUILD/gegl-0.4.66" <<'PYEOF'
import pathlib, sys
root = pathlib.Path(sys.argv[1])
p = root / "gegl/module/geglmoduledb.c"
t = p.read_text()
old = '  gchar *basename = g_path_get_basename (filename);'
new = '  gchar *basename = g_path_get_basename (filename);\n\n  if (g_getenv ("GIMP3_ANDROID_PLUGINDIR") && ! g_str_has_prefix (basename, "libgegl_op_"))\n    {\n      g_free (basename);\n      return FALSE;\n    }'
assert old in t or "libgegl_op_" in t, "geglmoduledb.c patch target not found"
if old in t and "libgegl_op_" not in t:
    p.write_text(t.replace(old, new, 1))
for rel in ["gegl/buffer/gegl-tile-backend-file-async.c", "gegl/buffer/gegl-tile-backend-swap.c"]:
    fp = root / rel
    ft = fp.read_text()
    ft = ft.replace('pthread_setname_np ("tile-swap");', 'pthread_setname_np (pthread_self (), "tile-swap");')
    fp.write_text(ft)
PYEOF
        meson_build "gegl" "gegl-0.4.66" \
            -Dintrospection=false -Ddocs=false -Dgi-docgen=disabled -Dvapigen=disabled -Dpygobject=disabled \
            -Dopenexr=disabled -Djasper=disabled -Dlibraw=disabled -Dlibspiro=disabled \
            -Dlibav=disabled -Dlibrsvg=enabled \
            -Dlibtiff=enabled -Dwebp=enabled -Dcairo=enabled -Dpango=enabled -Dpangocairo=enabled \
            -Dgdk-pixbuf=enabled -Dlcms=enabled -Dsdl2=disabled -Dumfpack=disabled \
            -Dlensfun=disabled -Dpoppler=disabled -Dmaxflow=disabled -Dlua=disabled -Dmrg=disabled \
            -Dopenmp=disabled -Dgraphviz=disabled -Dlibv4l=disabled -Dlibv4l2=disabled -Dgexiv2=disabled \
            -Dworkshop=false
        touch "$STAMPS_DIR/gegl"
    fi

    if [ ! -f "$STAMPS_DIR/exiv2" ]; then
        echo "=== [7/10] exiv2 ==="
        extract_src "exiv2-0.28.3.tar.gz" "exiv2-0.28.3"
        cmake_build "exiv2" "exiv2-0.28.3" \
            -DBUILD_SHARED_LIBS=ON -DEXIV2_BUILD_EXIV2_COMMAND=OFF -DEXIV2_BUILD_SAMPLES=OFF \
            -DEXIV2_BUILD_UNIT_TESTS=OFF -DEXIV2_BUILD_DOC=OFF -DEXIV2_ENABLE_NLS=OFF \
            -DEXIV2_ENABLE_INIH=OFF -DEXIV2_ENABLE_BROTLI=OFF -DEXIV2_ENABLE_BMFF=ON
        touch "$STAMPS_DIR/exiv2"
    fi

    if [ ! -f "$STAMPS_DIR/gexiv2" ]; then
        echo "=== [8/10] gexiv2 0.14.3 ==="
        extract_src "gexiv2-0.14.3.tar.xz" "gexiv2-0.14.3"
        meson_build "gexiv2" "gexiv2-0.14.3" \
            -Dintrospection=false -Dvapi=false -Dgtk_doc=false -Dtests=false -Dtools=false -Dpython3=false
        touch "$STAMPS_DIR/gexiv2"
    fi

    if [ ! -f "$STAMPS_DIR/libarchive" ]; then
        echo "=== [9/10] libarchive ==="
        extract_src "libarchive-3.7.7.tar.xz" "libarchive-3.7.7"
        cmake_build "libarchive" "libarchive-3.7.7" \
            -DBUILD_SHARED_LIBS=ON -DENABLE_TEST=OFF -DENABLE_TAR=OFF -DENABLE_CPIO=OFF \
            -DENABLE_CAT=OFF -DENABLE_UNZIP=OFF -DENABLE_OPENSSL=OFF -DENABLE_CNG=OFF \
            -DENABLE_ACL=OFF -DENABLE_XATTR=OFF -DENABLE_ZSTD=OFF -DENABLE_LZ4=OFF
        touch "$STAMPS_DIR/libarchive"
    fi

    if [ ! -f "$STAMPS_DIR/curl" ]; then
        echo "=== [9b/10] libcurl ==="
        extract_src "curl-8.11.0.tar.xz" "curl-8.11.0"
        cmake_build "curl" "curl-8.11.0" \
            -DBUILD_SHARED_LIBS=ON -DBUILD_CURL_EXE=OFF -DBUILD_TESTING=OFF \
            -DCURL_USE_OPENSSL=OFF -DCURL_ENABLE_SSL=OFF -DCURL_DISABLE_LDAP=ON \
            -DCURL_ZLIB=ON -DUSE_LIBIDN2=OFF -DCURL_USE_LIBPSL=OFF -DENABLE_ARES=OFF
        touch "$STAMPS_DIR/curl"
    fi

    if [ ! -f "$STAMPS_DIR/libxmlb" ]; then
        echo "=== [9c/10] libxmlb ==="
        extract_src "libxmlb-0.3.21.tar.xz" "libxmlb-0.3.21"
        meson_build "libxmlb" "libxmlb-0.3.21" \
            -Dgtkdoc=false -Dintrospection=false -Dtests=false -Dcli=false -Dstemmer=false -Dzstd=disabled
        touch "$STAMPS_DIR/libxmlb"
    fi

    if [ ! -f "$STAMPS_DIR/appstream" ]; then
        echo "=== [10/10] appstream ==="
        extract_src "appstream-1.0.4.tar.gz" "appstream-1.0.4"
        python3 - "$TARGET_BUILD/appstream-1.0.4/meson.build" <<'PYEOF'
import pathlib, sys
p = pathlib.Path(sys.argv[1])
t = p.read_text()
for d in ["subdir('tools/')", "subdir('po/')", "subdir('data/')", "subdir('contrib/')", "subdir('docs/')", "subdir('tests/')"]:
    t = t.replace(d, "# " + d)
p.write_text(t)
PYEOF
        meson_build "appstream" "appstream-1.0.4" \
            -Dgir=false -Ddocs=false -Dapidocs=false -Dinstall-docs=false \
            -Dstemming=false -Dsystemd=false -Dvapi=false -Dcompose=false \
            -Dqt=false -Dzstd-support=false -Dsvg-support=false
        touch "$STAMPS_DIR/appstream"
    fi

    echo "Stage 3 complete!"
}

case "$STAGE" in
    stage1) run_stage1 ;;
    stage2) run_stage2 ;;
    stage3) run_stage3 ;;
    all)    run_stage1; run_stage2; run_stage3 ;;
    *)      echo "Usage: $0 [stage1|stage2|stage3|all]"; exit 1 ;;
esac
