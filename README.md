# The Unofficial GIMP 3.2.8 for Android Tablets

A standalone native Android `.apk` port of **GIMP 3.2.8** for `arm64-v8a` tablets (Android 10-16, 16 KB ELF page-aligned). No Termux, no external X11/VNC app, and no root required.

> **Disclaimer:** This is an independent, unofficial community port and is not affiliated with or endorsed by the official GIMP project.

**[Download Latest APK (`v3.2.8-android-beta6`)](https://github.com/librelass/gimp-android/releases/latest)** | **[All Releases](https://github.com/librelass/gimp-android/releases)**

Inspired by Krita's standalone Android APK, this project bundles genuine **GIMP 3.2.8**, **GTK 3 (Wayland)**, **GEGL**, **babl**, **MyPaint brushes**, **Adwaita symbolic icons**, **Script-Fu**, **G'MIC** (442 filters via `libgmic`), **Resynthesizer 3.0.2** (Heal Selection, Uncrop, Map Style, Render Texture), **Fourier** (FFT Forward/Inverse via `libfftw3`), and **73 native `arm64-v8a` plug-ins** inside one ~41 MB Android app, backed by an in-app native Wayland compositor and OpenGL ES 3.2 renderer.

## Screenshots (Lenovo Idea Tab, Android 16)

| GIMP 3.2.8 Running Natively on Android 16 | Paintbrush with Active Stylus Pressure |
| :---: | :---: |
| ![GIMP 3.2.8 Welcome on Android 16 tablet](docs/screenshots/gimp-3.2.8-welcome-tablet.png) | ![GIMP 3.2.8 canvas with Lenovo Pen pressure stroke](docs/screenshots/gimp-3.2.8-canvas-stylus.png) |

## Features

### Native Performance & Tablet Smoothness
- **Zero-copy persistent Wayland pixel backing:** Single-copy `wl_shm` updates with a contiguous `memcpy` fast path eliminate per-frame heap allocations, zero-initialization overhead, and double-copying during canvas pans, zooms, and brush strokes.
- **Optimized OpenGL ES 3.2 renderer:** Immutable `GL_RGBA8` texture storage (`glTexStorage2D`), direct strided dirty-rect uploads (`GL_UNPACK_ROW_LENGTH`), GPU BGRA swizzling, opaque layer blend skipping, and `eglSwapBuffersWithDamage` for partial SurfaceFlinger composition.
- **Unbuffered low-latency active stylus & 90 Hz / 120 Hz pacing:** Uses Android `requestUnbufferedDispatch` for active stylus (`SOURCE_STYLUS`) and multi-touch gestures, zero-GC batched JNI stylus delivery, and native display refresh-rate pacing (`Surface.setFrameRate` + Wayland `wl_output`).
- **Cool & responsive under load:** Event-driven Wayland and render loops with zero idle CPU wakeups, elevated compositor thread priority (`nice -6`), fast `babl` ARM64 color paths (`BABL_TOLERANCE=0.0002`), fast swap compression, and automatic `gimprc` scaling of GEGL `tile-cache-size` and `num-processors` to your tablet's actual RAM and CPU cores.

### Built-In Creative Add-Ons & 73 Native Plug-ins
- **G'MIC (`Filters -> G'MIC...`):** Native GTK 3 dialog powered by upstream `libgmic` 4.1.2 with 442 built-in filters, live split before/after preview, filter search, dynamic sliders/controls, and custom G'MIC command bar.
- **Resynthesizer 3.0.2 (`Filters -> Enhance -> Heal Selection...`, `Heal Transparency`, `Uncrop`, `Map Style`, `Render Texture`, `Fill with Pattern`, `Resynthesizer Controls`):** Native C engine + all 7 official GIMP 3 Script-Fu plug-ins.
- **Fourier (`Filters -> Generic -> FFT Forward / FFT Inverse`):** Frequency-domain filtering powered by ARM64 NEON `libfftw3`.
- **Script-Fu:** Built-in GIMP 3 Scheme interpreter (`gimp-script-fu-interpreter-3.0`) + 42 classic GIMP Script-Fu filters.
- **Expanded GIMP 3 filter, animation & metadata suite:** Cairo PDF Export (`file-pdf-export`), EXIF/IPTC/XMP Metadata Viewer & Editor, Animation Optimize/Play, Lighting Effects, Map Object, Warp, Curve Bend, Page Curl, GIMPressionist, GFig, Fractal Explorer, IFS Compose, Flame, Retinex, Gradient Flare, Sample Colorize, Jigsaw, Sphere Designer, Plug-in Browser, and Procedure Browser.

### Tablet Controls, Stylus & Android Integration
- **In-app Tablet Settings (`☰ -> Settings`):**
  - Live **UI Scale** switcher (`Auto`, `1.0x`, `1.25x`, `1.5x`, `1.75x`, `2.0x`)
  - Persisted **Stylus-Only painting** lock (synced with the quick bar `Pen` toggle)
  - Tunable **Palm Rejection Cooldown** (`150 ms`, `350 ms`, `600 ms`, `1000 ms`)
  - Configurable **Stylus Barrel Button Action** (`Native Wayland`, `Pan Canvas`, `Right Click`, `Color Picker (Ctrl)`, `Undo`, or `Eraser Tool`)
  - Individual touch gesture toggles, **Screen Orientation** (`Landscape`, `Auto`, `Portrait`), **Keep Screen Awake**, **Reset GIMP Workspace Layout**, **Re-index Plug-ins**, and **Copy Diagnostic Logs**
- **Active stylus & mouse support (Lenovo Pen / USI / MPP):** Pressure sensitivity, historical per-sample tilt X/Y, real Wayland hover cursor, eraser end, configurable barrel button, and hardware palm rejection over native Wayland `zwp_tablet_v2`.
- **Krita-style tablet touch gestures:**
  - **2-finger pinch:** Smooth canvas zoom
  - **2-finger drag:** Canvas pan
  - **2-finger twist:** 1:1 interactive canvas rotation
  - **2-finger tap:** Undo (`Ctrl+Z`)
  - **3-finger tap:** Redo (`Ctrl+Y`)
  - **4-finger tap:** Canvas-Only Mode (`Tab` to hide/show all docks)
  - **65 ms finger disambiguation:** Prevents stray brush dots when placing multiple fingers for gestures while keeping 0 ms delay for active stylus strokes.
- **Draggable 2-column floating quick bar (`☰`):** Starts collapsed, remembers its dragged position across launches, and expands to **Undo / Redo**, sticky **Ctrl / Shift / Alt / Pan**, **Pen (Stylus-Only)**, **Canvas (`Tab`)**, **Size - / +**, **Fit**, **Swap Colors (`X`)**, **Soft Keyboard**, **Save**, **Open / Export**, **Share**, and **Settings**.
- **Android 16 ready:** 16 KB ELF page alignment across all 231 bundled `arm64-v8a` shared libraries, official GIMP 3.2 macOS-style white-card adaptive + Material You monochrome launcher icon, two-way Android/GIMP text clipboard sync, **Share-to-GIMP** (`ACTION_SEND`) and **1-tap Share-from-GIMP** (`FileProvider`), wider `260px` default tablet Tool Options layout, and clean exit on **File -> Quit** or Android Back gesture (with GIMP's unsaved-changes prompt).
- **Supported image & document formats:** `XCF`, `PNG`, `JPEG`, `WebP`, `HEIC / HEIF / AVIF` (hardware-decoded on import via Android `ImageDecoder`), `PDF` (export via Cairo PDF), `TIFF`, `PSD`, `BMP`, `GIF`, `SVG`, `ICO`, `ICNS`, `FLI`, `SGI`, `DDS`, `TGA`, `PNM`, plus GIMP brushes and patterns.

## Tested Hardware
- **Lenovo Idea Tab (`TB336FU`):** MediaTek Dimensity 6300 (`arm64-v8a`), Mali-G57 MC2 (OpenGL ES 3.2), 6 GB RAM, 90 Hz display, Android 16 (API 36), active Lenovo Pen.

## Install Prebuilt APK
1. Download `GIMP-3.2.8-android-arm64-tablet.apk` from [**Latest Release**](https://github.com/librelass/gimp-android/releases/latest).
2. Install the `.apk` on your Android `arm64-v8a` tablet (or run `adb install -r GIMP-3.2.8-android-arm64-tablet.apk`).
3. First launch unpacks bundled themes, brushes, icons, and indexes plug-ins (~10-15 seconds once); subsequent launches are much faster.
4. If upgrading from an early beta (`beta2`-`beta4`), open **`☰ -> Settings -> Reset GIMP Workspace Layout`** once (then quit and reopen GIMP) to apply the wider `260px` tablet Tool Options dock.

### Opening, Exporting & Sharing Files on Android
- Tap **`☰ -> Open`** (or use Android **Open with** / **Share -> GIMP 3.2** from Gallery, Chrome, or Files) to import a file into `workspace/` without overwriting existing files and open it directly inside the running GIMP window. Modern **HEIC / HEIF / AVIF** photos are hardware-decoded automatically on import.
- Save (`File -> Save`) or export (`File -> Export As...`, including `.png`, `.jpg`, `.webp`, `.psd`, `.tiff`, and `.pdf`) into GIMP's default **`workspace/`** folder, then tap **`☰ -> Export`** to save to Android storage or **`☰ -> Share`** to send directly to another Android app.

## Why is the APK Only ~41 MB?
Uncompressed, the APK contains **76.7 MB** of genuine GIMP 3.2.8 code and assets, compressed down to **40.5 MB**:
- **Single ABI (`arm64-v8a` only):** No duplicated 32-bit ARM or x86 binaries.
- **Stripped native libraries:** All 231 `.so` binaries are stripped of debug symbols and ZIP-compressed inside the APK.
- **No heavy desktop extras:** Omits an embedded Python 3 runtime, 80+ locale translation packs, Ghostscript, Poppler, OpenEXR, Qt/KDE frameworks, and offline HTML manuals.
- **Uses Android built-ins:** System fonts come from `/system/fonts`, HEIC/AVIF decoding uses Android's hardware `ImageDecoder`, and G'MIC runs through a compact native GTK 3 plug-in backed by `libgmic.so` (~2.7 MB compressed in the APK).

## Architecture
- **`android-app/app/src/main/cpp/` (`libgimp_compositor.so`, `-O3`):**
  - Private in-app `libwayland-server` compositor implementing `wl_compositor`, `wl_subcompositor`, `wl_shm`, `wl_output`, `wl_seat`, `wl_data_device_manager`, `xdg_wm_base` (toplevels, clamped floating dialogs, popups, grabs), and `zwp_tablet_manager_v2`, with persistent single-copy pixel backing.
  - Hardware-accelerated EGL / OpenGL ES 3.2 renderer with immutable `GL_RGBA8` textures, direct `GL_UNPACK_ROW_LENGTH` dirty uploads, GPU BGRA swizzling, opaque blend skipping, and `eglSwapBuffersWithDamage`.
  - Child process launcher running `libgimp_main.so` and out-of-process plug-ins (`libgimp_plugin_*.so`) from `ApplicationInfo.nativeLibraryDir` for Android 10-16 W^X / SELinux compliance.
- **`android-app/app/src/main/java/org/gimp/android/`:**
  - `GimpActivity.kt`, `GimpSurfaceView.kt`, `GimpToolbarOverlay.kt`, `GimpTabletPrefs.kt`, `GimpSettingsDialog.kt`, `GimpSafBridge.kt`, `GimpAssetExtractor.kt`, `GimpNativeBridge.kt`.
- **`plugins/gmic-gtk/`:**
  - Native GTK 3 GIMP 3 plug-in frontend (`gmic-gtk.cpp`) linked directly against upstream `libgmic.so`.
- **`scripts/`:**
  - End-to-end cross-compilation toolchain targeting Android NDK r28c (`arm64-v8a`, API 29+, `-Wl,-z,max-page-size=16384`, unversioned SONAMEs), including Android-specific fixes for `babl` (`~~` tilde path handling on Android 11-16), `gegl`, `gtk+ 3`, `gimp 3.2.8`, and third-party add-ons (`build-addons.sh`).

## Building from Source (Linux x86_64 Host)
Prerequisites: Android SDK (API 36), Android NDK r28c, CMake 3.22+, JDK 17+, Meson, Ninja, Python 3 (`python3-gobject`, `python3-cairo`, `librsvg2`), `pkg-config`, `wayland-scanner`, `xkeyboard-config`, `adwaita-icon-theme`, and `hicolor-icon-theme`.

```bash
# 1. Download all upstream dependency tarballs + official GIMP 3.2.8 source
./scripts/download-deps.sh all

# 2. Build host-native code-generation tools (gperf, bison, glib, gdk-pixbuf, colorsvg2png, wayland-scanner.pc)
./scripts/build-host-tools.sh

# 3. Cross-compile arm64-v8a sysroot (Stages 1-3)
./scripts/build-deps.sh all

# 4. Extract, patch, cross-compile, and stage GIMP 3.2.8 + Script-Fu + core plug-ins
./scripts/build-gimp.sh

# 5. (Optional) Cross-compile built-in add-ons (FFTW3, Resynthesizer, Fourier, G'MIC) and re-stage
./scripts/build-addons.sh && ./scripts/build-gimp.sh

# 6. Verify 16 KB ELF alignment and shared library closure
./scripts/verify-apk.sh

# 7. Build the APK
cd android-app && ./gradlew assembleRelease
```

## License & Credits
Licensed under the **GNU General Public License v3.0 (GPL-3.0)**. See [LICENSE](LICENSE).

Built on upstream open-source projects: [GIMP](https://www.gimp.org/), [GEGL & babl](https://gegl.org/), [GTK 3](https://www.gtk.org/), [G'MIC](https://gmic.eu/), [Resynthesizer](https://github.com/bootchk/resynthesizer), [Fourier GIMP Plug-in](https://github.com/rpeyron/plugin-gimp-fourier), and [FFTW](https://www.fftw.org/).
