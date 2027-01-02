package org.gimp.android

import android.app.ActivityManager
import android.content.Context
import android.util.Log
import java.io.BufferedInputStream
import java.io.File
import java.io.FileOutputStream
import java.util.zip.ZipInputStream

/**
 * Extracts bundled GIMP share/etc/fonts/themes data archive (assets/gimp-data.zip)
 * into the app's private filesDir once per app version, and writes tablet-optimized
 * Fontconfig, GTK 3 CSS, and GIMP default configuration files.
 */
object GimpAssetExtractor {
    private const val TAG = "GimpAssetExtractor"
    private const val STAMP_FILE = ".gimp_assets_version"
    private const val ASSET_ARCHIVE = "gimp-data.zip"

    fun ensureExtracted(context: Context, onProgress: (String) -> Unit): File {
        val rootDir = File(context.filesDir, "gimp-prefix")
        val stamp = File(rootDir, STAMP_FILE)
        val versionStamp = "${BuildConfig.VERSION_NAME}-${BuildConfig.VERSION_CODE}"

        val workspaceDir = File(context.filesDir, "workspace")
        workspaceDir.mkdirs()

        val configDir = File(context.filesDir, "config")
        val dataHomeDir = File(context.filesDir, "data")
        val gimpConfigDir = File(configDir, "GIMP/3.0")
        val gtkConfigDir = File(configDir, "gtk-3.0")
        val cacheDir = File(context.cacheDir, "gimp-cache")
        val tmpDir = File(context.cacheDir, "gimp-tmp")
        val runtimeDir = File(context.cacheDir, "r")

        configDir.mkdirs()
        dataHomeDir.mkdirs()
        gimpConfigDir.mkdirs()
        gtkConfigDir.mkdirs()
        cacheDir.mkdirs()
        tmpDir.mkdirs()
        File(rootDir, "lib/gio/modules").mkdirs()
        File(rootDir, "lib/gtk-3.0").mkdirs()
        File(rootDir, "share/locale").mkdirs()
        runtimeDir.mkdirs()
        runtimeDir.setReadable(false, false)
        runtimeDir.setWritable(false, false)
        runtimeDir.setExecutable(false, false)
        runtimeDir.setReadable(true, true)
        runtimeDir.setWritable(true, true)
        runtimeDir.setExecutable(true, true)

        val needsExtract = !stamp.exists() || stamp.readText().trim() != versionStamp
        if (needsExtract) {
            rootDir.mkdirs()
            val assetList = context.assets.list("")?.toSet() ?: emptySet()
            if (ASSET_ARCHIVE in assetList) {
                onProgress("Extracting GIMP resources (first launch)...")
                extractZipAsset(context, ASSET_ARCHIVE, rootDir)
            } else {
                Log.i(TAG, "No $ASSET_ARCHIVE bundled yet (Milestone 1/2 mode).")
            }
            // Clear cached pluginrc on APK upgrade so newly bundled plug-ins are queried cleanly
            File(gimpConfigDir, "pluginrc").delete()
            stamp.writeText(versionStamp)
        }

        writeFontconfig(rootDir, cacheDir)
        writePixbufLoadersCache(context, rootDir)
        writeScriptFuInterpreterConfig(context, rootDir, gimpConfigDir)
        writeTabletGtkCss(gtkConfigDir, configDir, workspaceDir, needsExtract)
        writeDefaultGimpRc(context, rootDir, gimpConfigDir, cacheDir)
        writeDefaultTabletSessionRc(gimpConfigDir, force = false)

        return rootDir
    }

    /**
     * Writes a clean tablet-first single-window GIMP session layout with a wider left
     * Tool Options dock (300px) so dual spinbuttons (Position/Size) and slider labels
     * (Size, Aspect Ratio, Angle, Spacing, Hardness, Force) never clip on landscape tablets.
     */
    fun writeDefaultTabletSessionRc(gimpConfigDir: File, force: Boolean) {
        gimpConfigDir.mkdirs()
        val sessionRc = File(gimpConfigDir, "sessionrc")
        if (sessionRc.exists() && !force) return
        sessionRc.writeText(
            """
            # GIMP tablet-optimized default sessionrc
            (session-info "toplevel"
                (factory-entry "gimp-empty-image-window")
                (position 0 0)
                (size 1280 800))
            (session-info "toplevel"
                (factory-entry "gimp-single-image-window")
                (position 0 0)
                (size 1280 800)
                (open-on-exit)
                (aux-info
                    (left-docks-width "300")
                    (right-docks-width "270")
                    (maximized "yes"))
                (gimp-toolbox
                    (side left)
                    (book
                        (current-page 0)
                        (dockable "gimp-tool-options"
                            (tab-style automatic)
                            (aux-info
                                (show-button-bar "true")))))
                (gimp-dock
                    (side right)
                    (book
                        (current-page 0)
                        (dockable "gimp-brush-grid"
                            (tab-style automatic)
                            (aux-info
                                (show-button-bar "true")))
                        (dockable "gimp-pattern-grid"
                            (tab-style automatic)
                            (aux-info
                                (show-button-bar "true")))
                        (dockable "gimp-gradient-list"
                            (tab-style automatic)
                            (aux-info
                                (show-button-bar "true")))
                        (dockable "gimp-color-editor"
                            (tab-style automatic)))
                    (book
                        (position 300)
                        (current-page 0)
                        (dockable "gimp-layer-list"
                            (tab-style automatic)
                            (aux-info
                                (show-button-bar "true")))
                        (dockable "gimp-channel-list"
                            (tab-style automatic)
                            (aux-info
                                (show-button-bar "true")))
                        (dockable "gimp-path-list"
                            (tab-style automatic)
                            (aux-info
                                (show-button-bar "true")))
                        (dockable "gimp-undo-history"
                            (tab-style automatic)
                            (aux-info
                                (show-button-bar "true"))))))
            (hide-docks no)
            (single-window-mode yes)
            (show-tabs yes)
            (tabs-position 0)
            (last-tip-shown 0)
            """.trimIndent() + "\n"
        )
    }

    private fun writeScriptFuInterpreterConfig(
        context: Context,
        prefixDir: File,
        gimpConfigDir: File
    ) {
        val interpBin = File(context.applicationInfo.nativeLibraryDir, "libgimp_interp_scriptfu.so")
        val interpDir = File(gimpConfigDir, "interpreters").apply { mkdirs() }
        val interpFile = File(interpDir, "gimp-script-fu-interpreter.interp")
        if (interpBin.exists()) {
            val binPath = interpBin.absolutePath
            interpFile.writeText(
                listOf(
                    "gimp-script-fu-interpreter=$binPath",
                    "gimp-script-fu-interpreter-3.0=$binPath",
                    "/usr/bin/gimp-script-fu-interpreter=$binPath",
                    "/usr/bin/gimp-script-fu-interpreter-3.0=$binPath",
                    ",ScriptFu,E,,scm,,$binPath,"
                ).joinToString("\n") + "\n"
            )
        }

        // ZipInputStream does not preserve POSIX +x permissions, so mark bundled .scm plug-ins executable.
        val scmPluginDir = File(prefixDir, "share/gimp/3.0/script-fu-plugins")
        if (scmPluginDir.isDirectory) {
            scmPluginDir.walkTopDown().forEach { f ->
                if (f.isFile && f.name.endsWith(".scm")) {
                    f.setExecutable(true, false)
                }
            }
        }
    }

    private fun writePixbufLoadersCache(context: Context, prefixDir: File) {
        val etcDir = File(prefixDir, "etc").apply { mkdirs() }
        val svgLoader = File(context.applicationInfo.nativeLibraryDir, "libpixbufloader_svg.so")
        val cacheFile = File(etcDir, "loaders.cache")
        if (svgLoader.exists()) {
            // IMPORTANT: gdk-pixbuf's loaders.cache parser ONLY commits a module block when it
            // encounters a blank line after the block (EOF without a blank line drops the module!).
            val lines = listOf(
                "# GdkPixbuf Image Loader Modules file (Android 16)",
                "\"${svgLoader.absolutePath}\"",
                "\"svg\" 6 \"gdk-pixbuf\" \"Scalable Vector Graphics\" \"LGPL\"",
                "\"image/svg+xml\" \"image/svg\" \"image/svg-xml\" \"image/vnd.adobe.svg+xml\" \"text/xml-svg\" \"image/svg+xml-compressed\" \"\"",
                "\"svg\" \"svgz\" \"svg.gz\" \"\"",
                "\" <svg\" \"*    \" 100",
                "\" <!DOCTYPE svg\" \"*             \" 100",
                "",
                ""
            )
            cacheFile.writeText(lines.joinToString("\n"))
        } else {
            cacheFile.writeText("# Built-in GdkPixbuf loaders only\n")
        }
    }

    private fun extractZipAsset(context: Context, assetName: String, targetDir: File) {
        val canonicalTarget = targetDir.canonicalPath
        context.assets.open(assetName).use { raw ->
            ZipInputStream(BufferedInputStream(raw, 65536)).use { zis ->
                val buffer = ByteArray(65536)
                var entry = zis.nextEntry
                while (entry != null) {
                    val outFile = File(targetDir, entry.name)
                    if (!outFile.canonicalPath.startsWith(canonicalTarget)) {
                        throw SecurityException("Zip entry escapes target dir: ${entry.name}")
                    }
                    if (entry.isDirectory) {
                        outFile.mkdirs()
                    } else {
                        outFile.parentFile?.mkdirs()
                        FileOutputStream(outFile).use { fos ->
                            var read = zis.read(buffer)
                            while (read > 0) {
                                fos.write(buffer, 0, read)
                                read = zis.read(buffer)
                            }
                        }
                    }
                    zis.closeEntry()
                    entry = zis.nextEntry
                }
            }
        }
    }

    private fun writeFontconfig(prefixDir: File, cacheDir: File) {
        val etcFonts = File(prefixDir, "etc/fonts")
        etcFonts.mkdirs()
        val fontsConf = File(etcFonts, "fonts.conf")
        val fontCacheDir = File(cacheDir, "fontconfig").apply { mkdirs() }

        // Android ships full system fonts in /system/fonts and /product/fonts
        fontsConf.writeText(
            """
            <?xml version="1.0"?>
            <!DOCTYPE fontconfig SYSTEM "urn:fontconfig:fonts.dtd">
            <fontconfig>
              <dir>/system/fonts</dir>
              <dir>/product/fonts</dir>
              <dir>${prefixDir.absolutePath}/share/fonts</dir>
              <cachedir>${fontCacheDir.absolutePath}</cachedir>
              <alias>
                <family>sans-serif</family>
                <prefer><family>Roboto</family><family>Noto Sans</family></prefer>
              </alias>
              <alias>
                <family>serif</family>
                <prefer><family>Noto Serif</family></prefer>
              </alias>
              <alias>
                <family>monospace</family>
                <prefer><family>Droid Sans Mono</family><family>Roboto Mono</family></prefer>
              </alias>
            </fontconfig>
            """.trimIndent()
        )
    }

    private fun writeTabletGtkCss(
        gtkConfigDir: File,
        configDir: File,
        workspaceDir: File,
        refreshDefaults: Boolean
    ) {
        val settingsIni = File(gtkConfigDir, "settings.ini")
        if (!settingsIni.exists() || refreshDefaults) {
            settingsIni.writeText(
                """
                [Settings]
                gtk-application-prefer-dark-theme=1
                gtk-font-name=Roboto 9.5
                gtk-icon-theme-name=Default
                gtk-fallback-icon-theme=Adwaita
                gtk-cursor-theme-size=28
                gtk-enable-animations=0
                gtk-dialogs-use-header=1
                gtk-decoration-layout=:
                """.trimIndent() + "\n"
            )
        }

        // Keep GTK FileChooser bookmarks & XDG user dirs pointing cleanly into writable workspace/
        val userDirs = File(configDir, "user-dirs.dirs")
        userDirs.writeText(
            """
            XDG_DESKTOP_DIR="${'$'}HOME"
            XDG_DOWNLOAD_DIR="${'$'}HOME"
            XDG_DOCUMENTS_DIR="${'$'}HOME"
            XDG_PICTURES_DIR="${'$'}HOME"
            """.trimIndent() + "\n"
        )
        val bookmarks = File(gtkConfigDir, "bookmarks")
        bookmarks.writeText("file://${workspaceDir.absolutePath} GIMP Workspace\n")

        // Tablet touch-friendly overrides (crisp hit targets without crowding Tool Options sliders)
        val gtkCss = File(gtkConfigDir, "gtk.css")
        if (!gtkCss.exists() || refreshDefaults) {
            gtkCss.writeText(
                """
                /* GIMP Android Tablet Touch Ergonomics */
                button, toolbutton > button {
                    min-height: 26px;
                    min-width: 26px;
                    padding: 2px 6px;
                }
                headerbar button, dialog actionbar button {
                    min-height: 32px;
                    padding: 4px 10px;
                }
                menuitem, modelbutton {
                    min-height: 32px;
                    padding: 4px 12px;
                }
                scrollbar slider {
                    min-width: 12px;
                    min-height: 12px;
                    border-radius: 6px;
                }
                scale slider {
                    min-width: 20px;
                    min-height: 20px;
                }
                GimpSpinScale, spinbutton {
                    min-height: 24px;
                }
                spinbutton button {
                    min-width: 22px;
                    min-height: 22px;
                    padding: 1px 4px;
                }
                GimpSpinScale entry {
                    padding: 1px 4px;
                }
                notebook > header tab {
                    min-height: 28px;
                    padding: 3px 8px;
                }
                treeview.view {
                    padding: 3px 5px;
                }
                """.trimIndent() + "\n"
            )
        }
    }

    private fun writeDefaultGimpRc(
        context: Context,
        prefixDir: File,
        gimpConfigDir: File,
        cacheDir: File
    ) {
        val tmpDir = File(context.cacheDir, "gimp-tmp").apply { mkdirs() }
        val nativeLibDir = context.applicationInfo.nativeLibraryDir
        val dataDir = File(prefixDir, "share/gimp/3.0").absolutePath
        val scmPluginDir = File(prefixDir, "share/gimp/3.0/script-fu-plugins").absolutePath
        val interpDir = File(gimpConfigDir, "interpreters").absolutePath
        val mypaintDir = File(prefixDir, "share/mypaint-data/2.0/brushes").absolutePath
        val pluginPathValue = "$nativeLibDir:$scmPluginDir"

        // Auto-tune GIMP GEGL threads & tile cache to actual tablet CPU/RAM
        val am = context.getSystemService(Context.ACTIVITY_SERVICE) as? ActivityManager
        val memInfo = ActivityManager.MemoryInfo()
        val totalRamMb = if (am != null) {
            am.getMemoryInfo(memInfo)
            (memInfo.totalMem / (1024L * 1024L)).toInt()
        } else {
            6144
        }
        val tileCacheMb = (totalRamMb / 3).coerceIn(768, 2560)
        val workerThreads = (Runtime.getRuntime().availableProcessors() - 2).coerceIn(2, 6)

        // Verified GIMP 3.2.8 gimprc keys tuned for Android 10-16 tablets
        val gimprc = File(gimpConfigDir, "gimprc")
        if (!gimprc.exists()) {
            gimprc.writeText(
                """
                # GIMP 3.2.8 Android Tablet Configuration
                (temp-path "${tmpDir.absolutePath}")
                (swap-path "${cacheDir.absolutePath}")
                (swap-compression "fast")
                (plug-in-path "$pluginPathValue")
                (interpreter-path "$interpDir")
                (module-path "${nativeLibDir}")
                (mypaint-brush-path "${mypaintDir}")
                (theme-path "${gimpConfigDir.absolutePath}/themes:${dataDir}/themes")
                (icon-theme-path "${gimpConfigDir.absolutePath}/icons:${dataDir}/icons")
                (theme "Default")
                (prefer-dark-theme yes)
                (icon-theme "Default")
                (undo-levels 25)
                (tile-cache-size ${tileCacheMb}M)
                (num-processors ${workerThreads})
                (marching-ants-speed 250)
                (use-opencl no)
                (check-updates no)
                """.trimIndent()
            )
        } else {
            // Android 11-16 randomizes the /data/app/~~HASH==/ folder on every APK update,
            // so always keep plug-in-path, interpreter-path, module-path, and fast swap synced.
            var text = gimprc.readText()
            val pluginRegex = Regex("""\(plug-in-path\s+"[^"]*"\)""")
            val interpRegex = Regex("""\(interpreter-path\s+"[^"]*"\)""")
            val moduleRegex = Regex("""\(module-path\s+"[^"]*"\)""")
            val newPluginLine = """(plug-in-path "$pluginPathValue")"""
            val newInterpLine = """(interpreter-path "$interpDir")"""
            val newModuleLine = """(module-path "$nativeLibDir")"""
            text = if (pluginRegex.containsMatchIn(text)) {
                pluginRegex.replace(text, Regex.escapeReplacement(newPluginLine))
            } else {
                "$text\n$newPluginLine"
            }
            text = if (interpRegex.containsMatchIn(text)) {
                interpRegex.replace(text, Regex.escapeReplacement(newInterpLine))
            } else {
                "$text\n$newInterpLine"
            }
            text = if (moduleRegex.containsMatchIn(text)) {
                moduleRegex.replace(text, Regex.escapeReplacement(newModuleLine))
            } else {
                "$text\n$newModuleLine"
            }
            if (!text.contains("(swap-compression ")) {
                text = "$text\n(swap-compression \"fast\")"
            }
            gimprc.writeText(text)
        }
    }
}
