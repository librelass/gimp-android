#!/usr/bin/env bash
# Cross-compiles GIMP 3.2.8 for Android arm64-v8a (API 29+, Android 16 16KB aligned),
# stages binaries & libraries into android-app jniLibs/arm64-v8a, bundles share/etc
# assets into assets/gimp-data.zip, verifies ELF closure, and builds the APK.
set -euo pipefail
source "$(dirname "$0")/env.sh"

CROSS_FILE="$BUILD_DIR/android-arm64-cross.ini"
GIMP_BUILD="$BUILD_DIR/arm64/gimp-3.2.8-build"
GIMP_STAGE="$BUILD_DIR/arm64/gimp-stage"

if [ ! -d "$GIMP_SRC" ]; then
    if [ -f "$DOWNLOADS_DIR/gimp-3.2.8.tar.xz" ]; then
        echo "=== Extracting GIMP 3.2.8 source tarball into $GIMP_SRC ==="
        mkdir -p "$(dirname "$GIMP_SRC")"
        tar -xf "$DOWNLOADS_DIR/gimp-3.2.8.tar.xz" -C "$(dirname "$GIMP_SRC")"
    else
        echo "ERROR: GIMP 3.2.8 source not found at $GIMP_SRC. Run ./scripts/download-deps.sh gimp first."
        exit 1
    fi
fi

"$PROJECT_ROOT/scripts/patch-gimp.sh"
"$PROJECT_ROOT/scripts/gen-meson-cross.sh"

echo "=== Configuring GIMP 3.2.8 for Android arm64-v8a ==="
MESON_ARGS=(
    --cross-file="$CROSS_FILE"
    --prefix=/
    --libdir=lib
    --buildtype=release
    --wrap-mode=nodownload
    -Drelocatable-bundle=yes
    -Dshmem-type=none
    -Denable-console-bin=false
    -Denable-default-bin=disabled
    -Dcan-crosscompile-gir=false
    -Dcheck-update=no
    -Dprint=false
    -Dlibunwind=false
    -Dlibbacktrace=false
    -Daa=disabled
    -Dalsa=disabled
    -Dappdata-test=disabled
    -Dbash-completion=disabled
    -Dcairo-pdf=enabled
    -Dfits=disabled
    -Dghostscript=disabled
    -Dgudev=disabled
    -Dheif=disabled
    -Djpeg2000=disabled
    -Djpeg-xl=disabled
    -Dmng=disabled
    -Dopenexr=disabled
    -Dopenmp=disabled
    -Dwebp=enabled
    -Dwmf=disabled
    -Dxcursor=disabled
    -Dxpm=disabled
    -Dheadless-tests=disabled
    -Dgi-docgen=disabled
    -Dlinux-input=disabled
    -Dvala=disabled
    -Djavascript=disabled
    -Dlua=false
    -Dvector-icons=true
)
if [ -f "$GIMP_BUILD/build.ninja" ] && [ "${1:-}" != "--clean" ]; then
    meson setup --reconfigure "$GIMP_BUILD" "$GIMP_SRC" "${MESON_ARGS[@]}"
else
    rm -rf "$GIMP_BUILD"
    meson setup "$GIMP_BUILD" "$GIMP_SRC" "${MESON_ARGS[@]}"
fi

echo "=== Compiling GIMP 3.2.8 ==="
ninja -C "$GIMP_BUILD" -j"$NPROC"

echo "=== Installing GIMP 3.2.8 into staging prefix ==="
rm -rf "$GIMP_STAGE"
DESTDIR="$GIMP_STAGE" ninja -C "$GIMP_BUILD" install

echo "=== Staging arm64-v8a shared libraries, GIMP main binary & plug-ins ==="
mkdir -p "$JNILIBS_DIR"
rm -f "$JNILIBS_DIR"/*.so

# 1. Copy all sysroot shared libraries (unversioned *.so only, dereferencing symlinks)
for so in "$SYSROOT/lib"/*.so; do
    [ -e "$so" ] || continue
    cp -L "$so" "$JNILIBS_DIR/$(basename "$so")"
done

# 1b. Copy gdk-pixbuf SVG loader (for crisp scalable GIMP 3.2.8 vector icons on 2.5K HiDPI)
SVG_LOADER="$(find "$SYSROOT/lib/gdk-pixbuf-2.0" -name 'libpixbufloader-svg.so' 2>/dev/null | head -n 1 || true)"
if [ -n "$SVG_LOADER" ] && [ -e "$SVG_LOADER" ]; then
    cp -L "$SVG_LOADER" "$JNILIBS_DIR/libpixbufloader_svg.so"
fi

# 2. Copy babl extensions as libbabl_ext_*.so
if [ -d "$SYSROOT/lib/babl-0.1" ]; then
    for mod in "$SYSROOT/lib/babl-0.1"/*.so; do
        [ -e "$mod" ] || continue
        base="$(basename "$mod")"
        cp -L "$mod" "$JNILIBS_DIR/libbabl_ext_${base}"
    done
fi

# 3. Copy gegl modules as libgegl_op_*.so
if [ -d "$SYSROOT/lib/gegl-0.4" ]; then
    for mod in "$SYSROOT/lib/gegl-0.4"/*.so; do
        [ -e "$mod" ] || continue
        base="$(basename "$mod")"
        cp -L "$mod" "$JNILIBS_DIR/libgegl_op_${base}"
    done
fi

# 4. Copy GIMP shared libraries (libgimp*-3.0.so)
for so in "$GIMP_STAGE/lib"/*.so; do
    [ -e "$so" ] || continue
    cp -L "$so" "$JNILIBS_DIR/$(basename "$so")"
done

# 5. Copy GIMP main executable as libgimp_main.so (Android 16 nativeLibraryDir exec rule)
cp -L "$GIMP_STAGE/bin/gimp-3.2" "$JNILIBS_DIR/libgimp_main.so"

# 6. Copy core GIMP file, animation, metadata & creative filter plug-ins as libgimp_plugin_<name>.so
CORE_PLUGINS=(
    # Image & document formats
    file-png file-jpeg file-webp file-tiff file-psd file-bmp file-gif-load file-gif-export
    file-svg file-pdf-export file-tga file-ico file-icns file-dds file-pnm file-fli file-sgi
    file-cel file-csource file-compressor file-gbr file-gih file-pat file-raw-data
    # Metadata, tools, animation & scripting
    metadata-editor metadata-viewer selection-to-path compose decompose align-layers crop-zealous
    animation-optimize animation-play plugin-browser procedure-browser unit-editor script-fu
    # Built-in creative & photo filters
    gradient-map wavelet-decompose contrast-retinex sample-colorize colormap-remap smooth-palette
    border-average despeckle destripe nl-filter hot depth-merge curve-bend warp lighting
    map-object pagecurl sparkle sphere-designer van-gogh-lic flame fractal-explorer gfig
    gimpressionist gradient-flare ifs-compose jigsaw blinds checkerboard tile tile-small
    qbist cml-explorer
)
for p in "${CORE_PLUGINS[@]}"; do
    bin="$GIMP_STAGE/lib/gimp/3.0/plug-ins/$p/$p"
    if [ -x "$bin" ]; then
        cp -L "$bin" "$JNILIBS_DIR/libgimp_plugin_${p}.so"
    fi
done

# 6b. Copy GIMP 3 Script-Fu interpreter binary (referenced via .interp, not queried as a plug-in)
if [ -x "$GIMP_STAGE/bin/gimp-script-fu-interpreter-3.0" ]; then
    cp -L "$GIMP_STAGE/bin/gimp-script-fu-interpreter-3.0" "$JNILIBS_DIR/libgimp_interp_scriptfu.so"
fi

# 6c. Copy built third-party add-ons if present (Resynthesizer, Fourier, G'MIC-GTK)
if [ -x "$BUILD_DIR/arm64/resynthesizer-stage/lib/gimp/3.0/plug-ins/resynthesizer/resynthesizer" ]; then
    cp -L "$BUILD_DIR/arm64/resynthesizer-stage/lib/gimp/3.0/plug-ins/resynthesizer/resynthesizer" \
        "$JNILIBS_DIR/libgimp_plugin_resynthesizer.so"
fi
if [ -x "$BUILD_DIR/arm64/fourier-build/fourier" ]; then
    cp -L "$BUILD_DIR/arm64/fourier-build/fourier" "$JNILIBS_DIR/libgimp_plugin_fourier.so"
fi
if [ -x "$BUILD_DIR/arm64/gmic-build/gmic-gtk" ]; then
    cp -L "$BUILD_DIR/arm64/gmic-build/gmic-gtk" "$JNILIBS_DIR/libgimp_plugin_gmic-gtk.so"
fi

# 7. Copy GIMP UI/color modules as libgimp_mod_*.so (filtered cleanly in gimpmoduledb.c)
if [ -d "$GIMP_STAGE/lib/gimp/3.0/modules" ]; then
    for mod in "$GIMP_STAGE/lib/gimp/3.0/modules"/*.so; do
        [ -e "$mod" ] || continue
        base="$(basename "$mod")"
        base_no_lib="${base#lib}"
        cp -L "$mod" "$JNILIBS_DIR/libgimp_mod_${base_no_lib}"
    done
fi

# 8. Copy NDK libc++_shared.so
cp -L "$TOOLCHAIN/sysroot/usr/lib/aarch64-linux-android/libc++_shared.so" "$JNILIBS_DIR/libc++_shared.so"

# Strip debug info to keep APK size sleek
"$STRIP" --strip-unneeded "$JNILIBS_DIR"/*.so || true

echo "=== Packaging GIMP runtime assets (assets/gimp-data.zip) ==="
ASSETS_STAGE="$BUILD_DIR/arm64/assets-stage"
rm -rf "$ASSETS_STAGE"
mkdir -p "$ASSETS_STAGE/share" "$ASSETS_STAGE/etc"
cp -a "$GIMP_STAGE/share/gimp" "$ASSETS_STAGE/share/"
cp -a "$GIMP_STAGE/etc/gimp" "$ASSETS_STAGE/etc/"
if [ -d "$BUILD_DIR/arm64/resynthesizer-stage/lib/gimp/3.0/plug-ins" ]; then
    mkdir -p "$ASSETS_STAGE/share/gimp/3.0/script-fu-plugins"
    for d in "$BUILD_DIR/arm64/resynthesizer-stage/lib/gimp/3.0/plug-ins"/plug-in-*; do
        [ -d "$d" ] || continue
        cp -a "$d" "$ASSETS_STAGE/share/gimp/3.0/script-fu-plugins/"
    done
fi
if [ -d "$SYSROOT/share/mypaint-data" ]; then
    cp -a "$SYSROOT/share/mypaint-data" "$ASSETS_STAGE/share/"
fi
if [ -d "$SYSROOT/share/icons" ]; then
    cp -a "$SYSROOT/share/icons" "$ASSETS_STAGE/share/"
fi
if [ -f /usr/share/icons/hicolor/index.theme ]; then
    mkdir -p "$ASSETS_STAGE/share/icons/hicolor"
    cp -L /usr/share/icons/hicolor/index.theme "$ASSETS_STAGE/share/icons/hicolor/index.theme"
fi
if [ -d /usr/share/icons/Adwaita/symbolic ]; then
    mkdir -p "$ASSETS_STAGE/share/icons/Adwaita"
    cp -RL /usr/share/icons/Adwaita/symbolic "$ASSETS_STAGE/share/icons/Adwaita/symbolic"
    cp -L /usr/share/icons/Adwaita/index.theme "$ASSETS_STAGE/share/icons/Adwaita/index.theme"
fi
if [ -f "$ASSETS_STAGE/share/gimp/3.0/icons/Default/index.theme" ] && ! grep -q "Inherits=" "$ASSETS_STAGE/share/gimp/3.0/icons/Default/index.theme"; then
    sed -i 's/^\[Icon Theme\]$/[Icon Theme]\nInherits=Adwaita,hicolor/' "$ASSETS_STAGE/share/gimp/3.0/icons/Default/index.theme"
fi
for sz in 16x16 24x24 32x32 48x48; do
    src="$BUILD_DIR/arm64/gtk+-3.24.43/gtk/icons/$sz/status/image-missing.png"
    if [ -f "$src" ]; then
        mkdir -p "$ASSETS_STAGE/share/icons/hicolor/$sz/status" "$ASSETS_STAGE/share/gimp/3.0/icons/Default/$sz/status"
        cp "$src" "$ASSETS_STAGE/share/icons/hicolor/$sz/status/image-missing.png"
        cp "$src" "$ASSETS_STAGE/share/gimp/3.0/icons/Default/$sz/status/image-missing.png"
    fi
done
mkdir -p "$ASSETS_STAGE/share/locale"
if [ -d "$SYSROOT/share/glib-2.0/schemas" ]; then
    mkdir -p "$ASSETS_STAGE/share/glib-2.0"
    cp -a "$SYSROOT/share/glib-2.0/schemas" "$ASSETS_STAGE/share/glib-2.0/"
    "$HOST_TOOLS/bin/glib-compile-schemas" "$ASSETS_STAGE/share/glib-2.0/schemas"
fi
if [ -d /usr/share/X11/xkb ]; then
    mkdir -p "$ASSETS_STAGE/share/X11/locale/en_US.UTF-8"
    cp -RL /usr/share/X11/xkb "$ASSETS_STAGE/share/X11/xkb"
    cp -L /usr/share/X11/locale/compose.dir /usr/share/X11/locale/locale.alias "$ASSETS_STAGE/share/X11/locale/" 2>/dev/null || true
    cp -L /usr/share/X11/locale/en_US.UTF-8/Compose "$ASSETS_STAGE/share/X11/locale/en_US.UTF-8/" 2>/dev/null || true
fi

ASSETS_DIR="$ANDROID_APP_DIR/app/src/main/assets"
mkdir -p "$ASSETS_DIR"
rm -f "$ASSETS_DIR/gimp-data.zip"
(cd "$ASSETS_STAGE" && zip -q -r -6 "$ASSETS_DIR/gimp-data.zip" .)

"$PROJECT_ROOT/scripts/verify-apk.sh"
echo "=== GIMP 3.2.8 Android staging complete! Ready for Gradle APK build ==="
