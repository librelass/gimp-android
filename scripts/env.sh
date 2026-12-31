#!/usr/bin/env bash
set -euo pipefail

_ENV_SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
export PROJECT_ROOT="${PROJECT_ROOT:-$(cd "$_ENV_SCRIPT_DIR/.." && pwd)}"
export ANDROID_SDK_ROOT="${ANDROID_SDK_ROOT:-${ANDROID_HOME:-$HOME/Android/Sdk}}"
export ANDROID_HOME="$ANDROID_SDK_ROOT"
if [ -z "${JAVA_HOME:-}" ]; then
    if [ -d "$HOME/.Portable_Packages/android-studio/jbr" ]; then
        export JAVA_HOME="$HOME/.Portable_Packages/android-studio/jbr"
    elif [ -d "/usr/lib/jvm/java-21-openjdk" ]; then
        export JAVA_HOME="/usr/lib/jvm/java-21-openjdk"
    elif command -v javac >/dev/null 2>&1; then
        export JAVA_HOME="$(dirname "$(dirname "$(readlink -f "$(command -v javac)")")")"
    fi
fi

# Locate installed NDK (prefer 28.x, fallback to newest installed)
if [ -d "$ANDROID_SDK_ROOT/ndk/28.2.13676358" ]; then
    export ANDROID_NDK_HOME="$ANDROID_SDK_ROOT/ndk/28.2.13676358"
elif [ -d "$ANDROID_SDK_ROOT/ndk" ]; then
    export ANDROID_NDK_HOME="$(ls -d "$ANDROID_SDK_ROOT/ndk"/* 2>/dev/null | sort -V | tail -n 1)"
else
    export ANDROID_NDK_HOME=""
fi

export ANDROID_API=29
export TARGET_TRIPLE="aarch64-linux-android"
export CLANG_TARGET="${TARGET_TRIPLE}${ANDROID_API}"
export TOOLCHAIN="${ANDROID_NDK_HOME}/toolchains/llvm/prebuilt/linux-x86_64"

export DOWNLOADS_DIR="$PROJECT_ROOT/downloads"
export BUILD_DIR="$PROJECT_ROOT/build"
export HOST_TOOLS="$PROJECT_ROOT/host-tools"
export SYSROOT="$PROJECT_ROOT/sysroot"
export GIMP_SRC="$PROJECT_ROOT/third_party/gimp-3.2.8"
export ANDROID_APP_DIR="$PROJECT_ROOT/android-app"
export JNILIBS_DIR="$ANDROID_APP_DIR/app/src/main/jniLibs/arm64-v8a"
export STAMPS_DIR="$BUILD_DIR/.stamps"

mkdir -p "$DOWNLOADS_DIR" "$BUILD_DIR" "$HOST_TOOLS/bin" "$SYSROOT/lib/pkgconfig" \
         "$SYSROOT/include" "$SYSROOT/share" "$JNILIBS_DIR" "$STAMPS_DIR"

export PATH="$HOST_TOOLS/bin:$TOOLCHAIN/bin:$JAVA_HOME/bin:$ANDROID_SDK_ROOT/platform-tools:$PATH"
export NPROC="$(nproc)"

# Cross-compile wrappers that enforce unversioned SONAMEs (Android jniLibs requirement)
# and 16 KB ELF page alignment (Android 15/16 requirement).
export CC="$PROJECT_ROOT/scripts/android-cc"
export CXX="$PROJECT_ROOT/scripts/android-cxx"
export AR="$TOOLCHAIN/bin/llvm-ar"
export RANLIB="$TOOLCHAIN/bin/llvm-ranlib"
export STRIP="$TOOLCHAIN/bin/llvm-strip"
export NM="$TOOLCHAIN/bin/llvm-nm"
export READELF="$TOOLCHAIN/bin/llvm-readelf"

export PKG_CONFIG_LIBDIR="$SYSROOT/lib/pkgconfig:$SYSROOT/share/pkgconfig"
export PKG_CONFIG_PATH=""
export PKG_CONFIG_SYSROOT_DIR=""

export COMMON_FLAGS="-O2 -fPIC -I${SYSROOT}/include"
export CFLAGS="$COMMON_FLAGS"
export CXXFLAGS="$COMMON_FLAGS"
export LDFLAGS="-L${SYSROOT}/lib -Wl,-z,max-page-size=16384 -Wl,--build-id=sha1"
