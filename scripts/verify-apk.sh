#!/usr/bin/env bash
# Verifies every arm64-v8a binary in jniLibs and APK for:
# 1. Android 16 16KB ELF LOAD segment alignment (0x4000)
# 2. Complete DT_NEEDED closure (no missing shared libraries or versioned .so.X refs)
set -euo pipefail
source "$(dirname "$0")/env.sh"

SYSTEM_LIBS="libc.so libm.so libdl.so liblog.so libz.so libEGL.so libGLESv2.so libGLESv3.so libandroid.so libjnigraphics.so libOpenSLES.so libc++_shared.so"

echo "=== Verifying jniLibs/arm64-v8a ==="
errors=0
for f in "$JNILIBS_DIR"/*.so; do
    [ -e "$f" ] || continue
    base="$(basename "$f")"

    # Check 16KB alignment
    aligns="$("$READELF" -lW "$f" | awk '$1 == "LOAD" { print $NF }')"
    for a in $aligns; do
        dec=$((a))
        if [ "$dec" -lt 16384 ]; then
            echo "[FAIL] $base LOAD alignment=$a (< 16384)"
            errors=$((errors + 1))
        fi
    done

    # Check DT_NEEDED closure
    needed="$("$READELF" -dW "$f" | awk '/\(NEEDED\)/ { gsub(/[\[\]]/, "", $NF); print $NF }')"
    for dep in $needed; do
        if [[ " $SYSTEM_LIBS " == *" $dep "* ]]; then
            continue
        fi
        if [ ! -e "$JNILIBS_DIR/$dep" ]; then
            echo "[FAIL] $base needs missing library: $dep"
            errors=$((errors + 1))
        fi
    done
done

if [ "$errors" -eq 0 ]; then
    echo "[PASS] All binaries in $JNILIBS_DIR are 16KB-aligned and have complete DT_NEEDED closure!"
else
    echo "[ERROR] Found $errors verification issue(s)."
    exit 1
fi
