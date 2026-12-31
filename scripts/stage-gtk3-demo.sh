#!/usr/bin/env bash
# Stages gtk3-demo + all Stage 1-2 shared libs into android-app/app/src/main/jniLibs/arm64-v8a
# for Milestone 5 verification before compiling GIMP 3.2.8.
set -euo pipefail
source "$(dirname "$0")/env.sh"

mkdir -p "$JNILIBS_DIR"
rm -f "$JNILIBS_DIR"/*.so

for so in "$SYSROOT/lib"/*.so; do
    [ -e "$so" ] || continue
    cp -L "$so" "$JNILIBS_DIR/$(basename "$so")"
done

if [ -x "$SYSROOT/bin/gtk3-demo" ]; then
    cp -L "$SYSROOT/bin/gtk3-demo" "$JNILIBS_DIR/libgtk3_demo.so"
fi

cp -L "$TOOLCHAIN/sysroot/usr/lib/aarch64-linux-android/libc++_shared.so" "$JNILIBS_DIR/libc++_shared.so"
"$STRIP" --strip-unneeded "$JNILIBS_DIR"/*.so || true
"$PROJECT_ROOT/scripts/verify-apk.sh"
echo "Staged gtk3-demo into $JNILIBS_DIR"
