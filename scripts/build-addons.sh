#!/usr/bin/env bash
# Cross-compiles built-in third-party GIMP 3 add-ons for Android arm64-v8a (16KB ELF aligned):
#   1. FFTW 3.3.10 (ARM64 NEON + pthreads)
#   2. Resynthesizer 3 (engine + 7 Script-Fu .scm plug-ins: Heal Selection, Uncrop, Map Style, etc.)
#   3. Fourier (FFT Forward / Inverse plug-in)
#   4. G'MIC (libgmic + native GTK 3 GIMP 3 plug-in with 440+ built-in filters & live split preview)
set -euo pipefail
source "$(dirname "$0")/env.sh"

GIMP_STAGE="$BUILD_DIR/arm64/gimp-stage"
if [ ! -d "$GIMP_STAGE/include" ]; then
    echo "ERROR: Run ./scripts/build-gimp.sh first so GIMP 3.0 headers and libraries exist in $GIMP_STAGE."
    exit 1
fi

echo "=== Syncing GIMP 3.0 dev headers & pkg-config files into $SYSROOT ==="
cp -a "$GIMP_STAGE/include"/* "$SYSROOT/include/"
cp -a "$GIMP_STAGE/lib"/libgimp*.so* "$SYSROOT/lib/"
for pc in "$GIMP_STAGE/lib/pkgconfig"/gimp*.pc; do
    base="$(basename "$pc")"
    sed "s|^prefix=/$|prefix=$SYSROOT|; s|^exec_prefix=/$|exec_prefix=$SYSROOT|" "$pc" > "$SYSROOT/lib/pkgconfig/$base"
done

# 1. FFTW 3.3.10
if [ ! -f "$SYSROOT/lib/libfftw3.so" ]; then
    echo "=== Building FFTW 3.3.10 ==="
    if [ ! -f "$DOWNLOADS_DIR/fftw-3.3.10.tar.gz" ]; then
        curl -fL --retry 3 -o "$DOWNLOADS_DIR/fftw-3.3.10.tar.gz" https://www.fftw.org/fftw-3.3.10.tar.gz
    fi
    rm -rf "$BUILD_DIR/arm64/fftw-3.3.10"
    tar -xf "$DOWNLOADS_DIR/fftw-3.3.10.tar.gz" -C "$BUILD_DIR/arm64"
    (
        cd "$BUILD_DIR/arm64/fftw-3.3.10"
        ./configure \
            --host="$TARGET_TRIPLE" \
            --prefix="$SYSROOT" \
            --libdir="$SYSROOT/lib" \
            --enable-shared --disable-static \
            --enable-neon --enable-threads \
            --disable-fortran --disable-doc \
            lt_cv_deplibs_check_method=pass_all
        make -j"$NPROC"
        make install
    )
fi

# 2. Resynthesizer (GIMP 3 branch)
echo "=== Building Resynthesizer (GIMP 3) ==="
if [ ! -d "$PROJECT_ROOT/third_party/resynthesizer" ]; then
    git clone --branch resynthesizer3 --depth 1 https://github.com/bootchk/resynthesizer.git "$PROJECT_ROOT/third_party/resynthesizer"
fi
RESYNTH_BUILD="$BUILD_DIR/arm64/resynthesizer-build"
RESYNTH_STAGE="$BUILD_DIR/arm64/resynthesizer-stage"
rm -rf "$RESYNTH_BUILD" "$RESYNTH_STAGE"
meson setup "$RESYNTH_BUILD" "$PROJECT_ROOT/third_party/resynthesizer" \
    --cross-file="$BUILD_DIR/android-arm64-cross.ini" \
    --prefix=/ --libdir=lib --buildtype=release \
    -Dinstall-translations=false -Dinstall-test=false \
    -Dc_link_args="-lm"
ninja -C "$RESYNTH_BUILD" -j"$NPROC"
DESTDIR="$RESYNTH_STAGE" ninja -C "$RESYNTH_BUILD" install

# 3. Fourier (GIMP 3)
echo "=== Building Fourier (GIMP 3) ==="
if [ ! -d "$PROJECT_ROOT/third_party/plugin-gimp-fourier" ]; then
    git clone --depth 1 https://github.com/rpeyron/plugin-gimp-fourier.git "$PROJECT_ROOT/third_party/plugin-gimp-fourier"
fi
mkdir -p "$BUILD_DIR/arm64/fourier-build"
"$CC" -O2 -fPIC \
    $("$PROJECT_ROOT/scripts/android-pkg-config" --cflags gimpui-3.0 fftw3) \
    "$PROJECT_ROOT/third_party/plugin-gimp-fourier/fourier.c" \
    -o "$BUILD_DIR/arm64/fourier-build/fourier" \
    $("$PROJECT_ROOT/scripts/android-pkg-config" --libs gimpui-3.0 fftw3) -lm \
    -Wl,-z,max-page-size=16384 -Wl,--build-id=sha1

# 4. G'MIC (libgmic + native GTK 3 GIMP 3 plug-in)
echo "=== Building G'MIC (libgmic + gmic-gtk) ==="
if [ ! -d "$PROJECT_ROOT/third_party/gmic" ]; then
    git clone --depth 1 https://github.com/GreycLab/gmic.git "$PROJECT_ROOT/third_party/gmic"
fi
if [ ! -d "$PROJECT_ROOT/third_party/CImg" ]; then
    git clone --depth 1 https://github.com/GreycLab/CImg.git "$PROJECT_ROOT/third_party/CImg"
fi
GMIC_BUILD="$BUILD_DIR/arm64/gmic-build"
mkdir -p "$GMIC_BUILD"
cp "$PROJECT_ROOT/third_party/CImg/CImg.h" "$GMIC_BUILD/CImg.h"
cp "$PROJECT_ROOT/third_party/gmic/src/gmic.h" "$GMIC_BUILD/gmic.h"
cp "$PROJECT_ROOT/third_party/gmic/src/gmic.cpp" "$GMIC_BUILD/gmic.cpp"

if [ ! -f "$GMIC_BUILD/gmic_stdlib_community.h" ]; then
    cat > "$GMIC_BUILD/gen_stdlib_hdr.cpp" <<'EOF'
#define cimg_display 0
#define cimg_use_zlib 1
#include "CImg.h"
#include <cstdio>
#include <fstream>
#include <string>
using namespace cimg_library;
int main(int argc, char **argv) {
    if (argc < 3) return 1;
    std::string combined;
    for (int i = 2; i < argc; ++i) {
        std::ifstream in(argv[i], std::ios::binary);
        if (!in) continue;
        combined.append((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        combined.push_back('\n');
    }
    combined.push_back('\0');
    CImg<char> txt(combined.data(), 1, static_cast<unsigned int>(combined.size()), 1, 1, false);
    CImg<unsigned char> ser = CImgList<char>(txt).get_serialize(true);
    std::FILE *fp = std::fopen(argv[1], "wb");
    if (!fp) return 2;
    std::fprintf(fp, "const unsigned char data_gmic[] = {\n");
    for (unsigned long i = 0; i < (unsigned long)ser.size(); ++i) {
        if ((i % 24) == 0) std::fputs("  ", fp);
        std::fprintf(fp, "%u%s", (unsigned int)ser[i], (i + 1 < (unsigned long)ser.size()) ? "," : "");
        if ((i % 24) == 23 || i + 1 == (unsigned long)ser.size()) std::fputc('\n', fp);
    }
    std::fprintf(fp, "};\nconst unsigned long size_data_gmic = (unsigned long)sizeof(data_gmic);\n");
    std::fclose(fp);
    return 0;
}
EOF
    c++ -O2 -I"$GMIC_BUILD" "$GMIC_BUILD/gen_stdlib_hdr.cpp" -lz -o "$GMIC_BUILD/gen_stdlib_hdr"
    "$GMIC_BUILD/gen_stdlib_hdr" "$GMIC_BUILD/gmic_stdlib_community.h" "$PROJECT_ROOT/third_party/gmic/src/gmic_stdlib.gmic"
fi

if [ ! -f "$SYSROOT/lib/libgmic.so" ]; then
    "$CXX" -shared -std=c++17 -O2 -fPIC \
        -I"$GMIC_BUILD" -I"$SYSROOT/include" \
        -Dgmic_core -Dgmic_build -Dgmic_is_parallel \
        -Dcimg_display=0 -Dcimg_verbosity=0 -Dcimg_use_pthread \
        -Dcimg_use_zlib -Dcimg_use_fftw3 -Dcimg_use_png -Dcimg_use_jpeg -Dcimg_use_tiff \
        -Wno-deprecated-declarations -Wno-unused-local-typedef -Wno-unused-result \
        "$GMIC_BUILD/gmic.cpp" \
        -L"$SYSROOT/lib" -lfftw3 -lfftw3_threads -lpng16 -ljpeg -ltiff -lz -lm \
        -Wl,-soname,libgmic.so -Wl,-z,max-page-size=16384 -Wl,--build-id=sha1 \
        -o "$SYSROOT/lib/libgmic.so"
    cp "$GMIC_BUILD/gmic.h" "$SYSROOT/include/gmic.h"
fi

"$CXX" -std=c++17 -O2 -fPIC \
    -I"$SYSROOT/include" \
    $("$PROJECT_ROOT/scripts/android-pkg-config" --cflags gimpui-3.0) \
    "$PROJECT_ROOT/plugins/gmic-gtk/gmic-gtk.cpp" \
    -o "$GMIC_BUILD/gmic-gtk" \
    -L"$SYSROOT/lib" -lgmic \
    $("$PROJECT_ROOT/scripts/android-pkg-config" --libs gimpui-3.0) -lm \
    -Wl,-z,max-page-size=16384 -Wl,--build-id=sha1

echo "=== All add-ons built cleanly! Run ./scripts/build-gimp.sh to stage them into android-app ==="
