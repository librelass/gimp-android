#!/usr/bin/env bash
# Downloads upstream source tarballs for GIMP 3.2.8 Android arm64-v8a port.
# Usage: download-deps.sh [stage0|stage1|stage2|stage3|gimp|all]
set -euo pipefail
source "$(dirname "$0")/env.sh"

STAGE="${1:-all}"

fetch() {
    local filename="$1"
    local url="$2"
    local dest="$DOWNLOADS_DIR/$filename"
    if [ -s "$dest" ]; then
        echo "[CACHED] $filename"
        return 0
    fi
    echo "[FETCH]  $filename <- $url"
    curl -fSL --retry 4 --retry-delay 2 --retry-all-errors -o "${dest}.part" "$url"
    mv "${dest}.part" "$dest"
}

if [ "$STAGE" = "stage0" ] || [ "$STAGE" = "all" ]; then
    fetch "gperf-3.1.tar.gz"            "https://ftpmirror.gnu.org/gnu/gperf/gperf-3.1.tar.gz"
    fetch "bison-3.8.2.tar.xz"          "https://ftpmirror.gnu.org/gnu/bison/bison-3.8.2.tar.xz"
fi

if [ "$STAGE" = "stage1" ] || [ "$STAGE" = "all" ]; then
    fetch "zlib-1.3.1.tar.gz"           "https://github.com/madler/zlib/releases/download/v1.3.1/zlib-1.3.1.tar.gz"
    fetch "bzip2-1.0.8.tar.gz"          "https://sourceware.org/pub/bzip2/bzip2-1.0.8.tar.gz"
    fetch "xz-5.6.3.tar.xz"             "https://github.com/tukaani-project/xz/releases/download/v5.6.3/xz-5.6.3.tar.xz"
    fetch "libffi-3.4.6.tar.gz"         "https://github.com/libffi/libffi/releases/download/v3.4.6/libffi-3.4.6.tar.gz"
    fetch "expat-2.6.4.tar.xz"          "https://github.com/libexpat/libexpat/releases/download/R_2_6_4/expat-2.6.4.tar.xz"
    fetch "pcre2-10.44.tar.bz2"         "https://github.com/PCRE2Project/pcre2/releases/download/pcre2-10.44/pcre2-10.44.tar.bz2"
    fetch "libiconv-1.17.tar.gz"        "https://ftpmirror.gnu.org/gnu/libiconv/libiconv-1.17.tar.gz"
    fetch "gettext-0.22.5.tar.xz"       "https://ftpmirror.gnu.org/gnu/gettext/gettext-0.22.5.tar.xz"
    fetch "wayland-1.23.1.tar.xz"       "https://gitlab.freedesktop.org/wayland/wayland/-/releases/1.23.1/downloads/wayland-1.23.1.tar.xz"
    fetch "wayland-protocols-1.38.tar.xz" "https://gitlab.freedesktop.org/wayland/wayland-protocols/-/releases/1.38/downloads/wayland-protocols-1.38.tar.xz"
    fetch "libxkbcommon-1.7.0.tar.xz"   "https://xkbcommon.org/download/libxkbcommon-1.7.0.tar.xz"
fi

if [ "$STAGE" = "stage2" ] || [ "$STAGE" = "all" ]; then
    fetch "glib-2.82.4.tar.xz"          "https://download.gnome.org/sources/glib/2.82/glib-2.82.4.tar.xz"
    fetch "libxml2-2.13.5.tar.xz"       "https://download.gnome.org/sources/libxml2/2.13/libxml2-2.13.5.tar.xz"
    fetch "yaml-0.2.5.tar.gz"           "https://github.com/yaml/libyaml/releases/download/0.2.5/yaml-0.2.5.tar.gz"
    fetch "libpng-1.6.44.tar.xz"        "https://downloads.sourceforge.net/project/libpng/libpng16/1.6.44/libpng-1.6.44.tar.xz"
    fetch "libjpeg-turbo-3.0.4.tar.gz"  "https://github.com/libjpeg-turbo/libjpeg-turbo/releases/download/3.0.4/libjpeg-turbo-3.0.4.tar.gz"
    fetch "tiff-4.7.0.tar.gz"           "https://download.osgeo.org/libtiff/tiff-4.7.0.tar.gz"
    fetch "libwebp-1.4.0.tar.gz"        "https://storage.googleapis.com/downloads.webmproject.org/releases/webp/libwebp-1.4.0.tar.gz"
    fetch "freetype-2.13.3.tar.xz"      "https://downloads.sourceforge.net/project/freetype/freetype2/2.13.3/freetype-2.13.3.tar.xz"
    fetch "fontconfig-2.15.0.tar.xz"    "https://www.freedesktop.org/software/fontconfig/release/fontconfig-2.15.0.tar.xz"
    fetch "fribidi-1.0.16.tar.xz"       "https://github.com/fribidi/fribidi/releases/download/v1.0.16/fribidi-1.0.16.tar.xz"
    fetch "harfbuzz-10.1.0.tar.xz"      "https://github.com/harfbuzz/harfbuzz/releases/download/10.1.0/harfbuzz-10.1.0.tar.xz"
    fetch "pixman-0.44.0.tar.gz"        "https://cairographics.org/releases/pixman-0.44.0.tar.gz"
    fetch "cairo-1.18.2.tar.bz2"        "https://gitlab.freedesktop.org/cairo/cairo/-/archive/1.18.2/cairo-1.18.2.tar.bz2"
    fetch "pango-1.54.0.tar.xz"         "https://download.gnome.org/sources/pango/1.54/pango-1.54.0.tar.xz"
    fetch "gdk-pixbuf-2.42.12.tar.xz"   "https://download.gnome.org/sources/gdk-pixbuf/2.42/gdk-pixbuf-2.42.12.tar.xz"
    fetch "atk-2.38.0.tar.xz"           "https://download.gnome.org/sources/atk/2.38/atk-2.38.0.tar.xz"
    fetch "libepoxy-1.5.10.tar.xz"      "https://download.gnome.org/sources/libepoxy/1.5/libepoxy-1.5.10.tar.xz"
    fetch "libcroco-0.6.13.tar.xz"      "https://download.gnome.org/sources/libcroco/0.6/libcroco-0.6.13.tar.xz"
    fetch "librsvg-2.40.21.tar.xz"      "https://download.gnome.org/sources/librsvg/2.40/librsvg-2.40.21.tar.xz"
    fetch "gtk+-3.24.43.tar.xz"         "https://download.gnome.org/sources/gtk+/3.24/gtk+-3.24.43.tar.xz"
fi

if [ "$STAGE" = "stage3" ] || [ "$STAGE" = "all" ]; then
    fetch "lcms2-2.16.tar.gz"           "https://downloads.sourceforge.net/project/lcms/lcms/2.16/lcms2-2.16.tar.gz"
    fetch "json-glib-1.10.0.tar.xz"     "https://download.gnome.org/sources/json-glib/1.10/json-glib-1.10.0.tar.xz"
    fetch "json-c-0.18.tar.gz"          "https://s3.amazonaws.com/json-c_releases/releases/json-c-0.18.tar.gz"
    fetch "libmypaint-1.6.1.tar.xz"     "https://github.com/mypaint/libmypaint/releases/download/v1.6.1/libmypaint-1.6.1.tar.xz"
    fetch "mypaint-brushes-2.0.2.tar.xz" "https://github.com/mypaint/mypaint-brushes/releases/download/v2.0.2/mypaint-brushes-2.0.2.tar.xz"
    fetch "babl-0.1.118.tar.xz"         "https://download.gimp.org/pub/babl/0.1/babl-0.1.118.tar.xz"
    fetch "gegl-0.4.66.tar.xz"          "https://download.gimp.org/pub/gegl/0.4/gegl-0.4.66.tar.xz"
    fetch "exiv2-0.28.3.tar.gz"         "https://github.com/Exiv2/exiv2/archive/refs/tags/v0.28.3.tar.gz"
    fetch "gexiv2-0.14.3.tar.xz"        "https://download.gnome.org/sources/gexiv2/0.14/gexiv2-0.14.3.tar.xz"
    fetch "libarchive-3.7.7.tar.xz"     "https://www.libarchive.org/downloads/libarchive-3.7.7.tar.xz"
    fetch "curl-8.11.0.tar.xz"          "https://curl.se/download/curl-8.11.0.tar.xz"
    fetch "libxmlb-0.3.21.tar.xz"       "https://github.com/hughsie/libxmlb/releases/download/0.3.21/libxmlb-0.3.21.tar.xz"
    fetch "appstream-1.0.4.tar.gz"      "https://github.com/ximion/appstream/archive/refs/tags/v1.0.4.tar.gz"
fi

if [ "$STAGE" = "gimp" ] || [ "$STAGE" = "all" ]; then
    fetch "gimp-3.2.8.tar.xz"           "https://download.gimp.org/gimp/v3.2/gimp-3.2.8.tar.xz"
fi

echo "Done fetching stage: $STAGE"
