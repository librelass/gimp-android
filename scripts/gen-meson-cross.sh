#!/usr/bin/env bash
set -euo pipefail
source "$(dirname "$0")/env.sh"

CROSS_FILE="$BUILD_DIR/android-arm64-cross.ini"

cat > "$CROSS_FILE" <<EOF
[binaries]
c = '${PROJECT_ROOT}/scripts/android-cc'
cpp = '${PROJECT_ROOT}/scripts/android-cxx'
ar = '${TOOLCHAIN}/bin/llvm-ar'
strip = '${TOOLCHAIN}/bin/llvm-strip'
ranlib = '${TOOLCHAIN}/bin/llvm-ranlib'
pkg-config = '${PROJECT_ROOT}/scripts/android-pkg-config'
glib-compile-resources = '${HOST_TOOLS}/bin/glib-compile-resources'
glib-compile-schemas = '${HOST_TOOLS}/bin/glib-compile-schemas'
glib-genmarshal = '${HOST_TOOLS}/bin/glib-genmarshal'
glib-mkenums = '${HOST_TOOLS}/bin/glib-mkenums'
gdbus-codegen = '${HOST_TOOLS}/bin/gdbus-codegen'
gdk-pixbuf-pixdata = '${HOST_TOOLS}/bin/gdk-pixbuf-pixdata'
gdk-pixbuf-csource = '${HOST_TOOLS}/bin/gdk-pixbuf-csource'
wayland-scanner = '/usr/bin/wayland-scanner'

[built-in options]
c_args = ['-O2', '-fPIC', '-I${SYSROOT}/include']
cpp_args = ['-O2', '-fPIC', '-I${SYSROOT}/include']
c_link_args = ['-L${SYSROOT}/lib', '-Wl,-z,max-page-size=16384']
cpp_link_args = ['-L${SYSROOT}/lib', '-Wl,-z,max-page-size=16384']

[properties]
needs_exe_wrapper = true
pkg_config_libdir = '${SYSROOT}/lib/pkgconfig:${SYSROOT}/share/pkgconfig'
growing_stack = false
have_c99_vsnprintf = true
have_c99_snprintf = true
have_unix98_printf = true
va_val_copy = true
have_strlcpy = true

[host_machine]
system = 'android'
cpu_family = 'aarch64'
cpu = 'aarch64'
endian = 'little'
EOF

cat > "${PROJECT_ROOT}/scripts/android-pkg-config" <<EOF
#!/usr/bin/env bash
export PKG_CONFIG_LIBDIR="${SYSROOT}/lib/pkgconfig:${SYSROOT}/share/pkgconfig"
export PKG_CONFIG_PATH=""
exec /usr/bin/pkg-config "\$@"
EOF
chmod +x "${PROJECT_ROOT}/scripts/android-pkg-config" "${PROJECT_ROOT}/scripts/android-cc" "${PROJECT_ROOT}/scripts/android-cxx"

echo "Generated Meson cross-file at $CROSS_FILE"
