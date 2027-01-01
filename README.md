# The Unofficial GIMP 3.2.8 for Android Tablets

A standalone native Android `.apk` port of **GIMP 3.2.8** for `arm64-v8a` tablets (Android 10-16, 16 KB ELF page-aligned). No Termux, no external X11/VNC app, and no root required.

Inspired by Krita's standalone Android APK, this project bundles genuine **GIMP 3.2.8**, **GTK 3 (Wayland)**, **GEGL**, **babl**, **MyPaint brushes**, **Adwaita symbolic icons**, **Script-Fu**, **G'MIC** (442 filters via `libgmic`), **Resynthesizer** (Heal Selection, Uncrop, Map Style, Texture Synthesis), **Fourier** (FFT Forward/Inverse via `libfftw3`), and 70+ native file, filter, animation & metadata plug-ins inside one installable Android app, backed by an in-app native Wayland compositor and OpenGL ES 3.2 renderer.

## Screenshots (Lenovo Idea Tab, Android 16)

| GIMP 3.2.8 Running Natively on Android 16 | Paintbrush with Active Stylus Pressure |
| :---: | :---: |
| ![GIMP 3.2.8 Welcome on Android 16 tablet](docs/screenshots/gimp-3.2.8-welcome-tablet.png) | ![GIMP 3.2.8 canvas with Lenovo Pen pressure stroke](docs/screenshots/gimp-3.2.8-canvas-stylus.png) |

## Features
- **Full genuine GIMP 3.2.8** in a single standalone `.apk` (~41 MB) with **zero-copy persistent pixel backing**, direct `GL_UNPACK_ROW_LENGTH` partial GPU uploads, `eglSwapBuffersWithDamage`, native **90 Hz / 120 Hz** display pacing, auto-tuned GEGL threads & tile cache, and a tablet-optimized default workspace layout.
- **Built-in creative add-ons & 70+ native GIMP plug-ins:**
  - **G'MIC (`Filters -> G'MIC...`):** Native GTK 3 interface powered by genuine upstream `libgmic` with 442 filters, live split preview, search, dynamic sliders/controls, and custom G'MIC command bar.
  - **Resynthesizer (`Filters -> Enhance -> Heal Selection...`, `Uncrop`, `Map Style`, `Render Texture`, `Heal Transparency`):** Full GIMP 3 Resynthesizer C engine + all 7 official Script-Fu plug-ins.
  - **Fourier (`Filters -> Generic -> FFT Forward / FFT Inverse`):** Frequency-domain editing powered by ARM64 NEON `libfftw3`.
  - **Script-Fu:** Built-in GIMP 3 Scheme interpreter + 42 classic GIMP Script-Fu filters.
  - **Expanded GIMP 3 filter & animation suite:** Lighting Effects, Map Object, Warp, Curve Bend, Page Curl, GIMPressionist, GFig, Fractal Explorer, IFS Compose, Flame, Retinex, Gradient Flare, Animation Optimize/Play, and EXIF/IPTC/XMP Metadata Viewer & Editor.
- **In-app Tablet Settings (`☰ -> Settings`):** Live UI scale (`Auto`, `1.0x`-`2.0x`), persisted Stylus-Only mode, tunable palm rejection cooldown (`150 ms`-`1000 ms`), configurable Lenovo Pen barrel button actions (Native Wayland, Pan Canvas, Context Menu, Color Picker, Undo, Eraser), gesture toggles, Landscape/Auto/Portrait orientation control, Keep Screen Awake, and workspace/plug-in recovery tools.
- **Active stylus & mouse support (Lenovo Pen / USI / MPP):** unbuffered low-latency Android stylus dispatch, batched historical per-sample pressure & tilt X/Y, real Wayland hover cursor, eraser end, configurable barrel button, and hardware palm rejection over native Wayland `zwp_tablet_v2`.
- **Krita-style tablet touch gestures:**
  - **2-finger pinch:** smooth canvas zoom
  - **2-finger drag:** canvas pan
  - **2-finger twist:** 1:1 interactive canvas rotation
  - **2-finger tap:** Undo (`Ctrl+Z`)
  - **3-finger tap:** Redo (`Ctrl+Y`)
  - **4-finger tap:** Canvas-Only Mode (`Tab` to hide/show all docks)
  - **65 ms finger disambiguation:** prevents stray brush dots when placing multiple fingers for gestures (while keeping 0 ms latency for active stylus strokes).
- **Draggable 2-column floating quick bar (`☰`):** starts collapsed and remembers its dragged position across launches; tap to expand **Undo / Redo**, sticky **Ctrl / Shift / Alt / Pan**, **Pen (Stylus-Only)** lock, **Canvas (`Tab`)**, **Size - / +**, **Fit**, **Swap Colors (`X`)**, **Soft Keyboard**, **Save**, **Open / Export**, **Share**, and **Settings**.
- **Android 16 ready:** 16 KB ELF page alignment across all bundled `arm64-v8a` binaries, official Wilber adaptive + themed launcher icon, two-way Android/GIMP text clipboard sync, **Share-to-GIMP** (`ACTION_SEND`) and **1-tap Share-from-GIMP** (`FileProvider`), and clean exit on **File -> Quit** and Android Back gesture (with GIMP's unsaved-changes prompt).
- **Supported image & document formats:** `XCF`, `PNG`, `JPEG`, `WebP`, `HEIC / HEIF / AVIF` (hardware-decoded on import via Android `ImageDecoder`), `PDF` (export via Cairo PDF), `TIFF`, `PSD`, `BMP`, `GIF`, `SVG`, `ICO`, `ICNS`, `FLI`, `SGI`, `DDS`, `TGA`, `PNM`, plus GIMP brushes/patterns.

## Tested Hardware
- **Lenovo Idea Tab (`TB336FU`):** MediaTek Dimensity 6300 (`arm64-v8a`), Mali-G57 MC2 (OpenGL ES 3.2), 6 GB RAM, Android 16 (API 36), active stylus.

## Install Prebuilt APK
1. Download the latest `GIMP-3.2.8-android-arm64-tablet.apk` from [**Releases**](https://github.com/librelass/gimp-android/releases).
2. Open the `.apk` on your Android `arm64-v8a` tablet (or install via `adb install -r GIMP-3.2.8-android-arm64-tablet.apk`).
3. First launch unpacks bundled themes, brushes, icons, and indexes plug-ins (~10–15 seconds once); subsequent launches are much faster.

### Opening, Exporting & Sharing Files on Android
- Tap **`☰ -> Open`** (or use Android **Open with** / **Share -> GIMP 3.2** from Gallery, Chrome, or Files) to import an image without overwriting existing workspace files and open it directly inside the running GIMP window. Modern **HEIC / HEIF / AVIF** photos are hardware-decoded automatically on import.
- Save (`File -> Save`) or export (`File -> Export As...`, including `.png`, `.jpg`, `.webp`, `.psd`, `.tiff`, and `.pdf`) into GIMP's default **`workspace/`** folder, then tap **`☰ -> Export`** to save to Android storage or **`☰ -> Share`** to send straight to another Android app.

## Architecture
- **`android-app/app/src/main/cpp/` (`libgimp_compositor.so`):**
  - Private in-app `libwayland-server` compositor implementing `wl_compositor`, `wl_subcompositor`, `wl_shm`, `wl_output`, `wl_seat`, `wl_data_device_manager`, `xdg_wm_base` (toplevels, clamped floating dialogs, popups, grabs), and `zwp_tablet_manager_v2`.
  - Hardware-accelerated EGL / OpenGL ES 3.2 renderer with immutable `GL_RGBA8` textures, direct `GL_UNPACK_ROW_LENGTH` dirty uploads, GPU BGRA swizzling, opaque blend skipping, and `eglSwapBuffersWithDamage`.
  - Child process launcher running `libgimp_main.so` and out-of-process plug-ins (`libgimp_plugin_*.so`) from `ApplicationInfo.nativeLibraryDir` for Android 10–16 W^X / SELinux compliance.
- **`android-app/app/src/main/java/org/gimp/android/`:**
  - `GimpActivity.kt`, `GimpSurfaceView.kt`, `GimpToolbarOverlay.kt`, `GimpTabletPrefs.kt`, `GimpSettingsDialog.kt`, `GimpSafBridge.kt`, `GimpAssetExtractor.kt`, `GimpNativeBridge.kt`.
- **`scripts/`:**
  - End-to-end cross-compilation toolchain targeting Android NDK r28c (`arm64-v8a`, API 29+, `-Wl,-z,max-page-size=16384`, unversioned SONAMEs), including Android-specific fixes for `babl` (`~~` tilde path handling on Android 11–16), `gegl`, `gtk+ 3`, and `gimp 3.2.8`.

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

## License
Licensed under the **GNU General Public License v3.0 (GPL-3.0)**. See [LICENSE](LICENSE), matching upstream [GIMP](https://www.gimp.org/).
