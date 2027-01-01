package org.gimp.android

import android.content.Context
import android.graphics.Bitmap
import android.graphics.ImageDecoder
import android.net.Uri
import android.provider.OpenableColumns
import android.util.Log
import java.io.File
import java.io.FileInputStream
import java.io.FileOutputStream
import java.util.Locale

/**
 * Bridges Android 16 Storage Access Framework (content:// URIs) to local POSIX
 * files inside the app workspace so GIMP and its plug-ins can load/export them.
 */
object GimpSafBridge {
    private const val TAG = "GimpSafBridge"

    fun importUriToWorkspace(context: Context, uri: Uri, workspaceDir: File): File? {
        return try {
            workspaceDir.mkdirs()
            val rawName = queryDisplayName(context, uri)
                ?.replace(Regex("[^a-zA-Z0-9._\\- ]"), "_")
                ?.trim()
                ?.takeIf { it.isNotEmpty() }
                ?: "imported_${System.currentTimeMillis()}.png"

            // Transparent hardware HEIC / HEIF / AVIF decoding via Android ImageDecoder -> lossless PNG
            val mime = context.contentResolver.getType(uri)?.lowercase(Locale.US) ?: ""
            val lower = rawName.lowercase(Locale.US)
            val isHeifOrAvif = lower.endsWith(".heic") || lower.endsWith(".heif") || lower.endsWith(".avif") ||
                mime.contains("heic") || mime.contains("heif") || mime.contains("avif")
            if (isHeifOrAvif) {
                val decoded = transcodeViaImageDecoder(context, uri, workspaceDir, rawName)
                if (decoded != null) return decoded
            }

            val dest = resolveUniqueDestFile(workspaceDir, rawName)
            context.contentResolver.openInputStream(uri)?.use { input ->
                FileOutputStream(dest).use { output ->
                    input.copyTo(output, bufferSize = 65536)
                }
            } ?: return null
            Log.i(TAG, "Imported SAF URI to ${dest.absolutePath} (${dest.length()} bytes)")
            dest
        } catch (e: Exception) {
            Log.e(TAG, "Failed to import URI $uri", e)
            null
        }
    }

    private fun transcodeViaImageDecoder(
        context: Context,
        uri: Uri,
        workspaceDir: File,
        rawName: String
    ): File? {
        return try {
            val dot = rawName.lastIndexOf('.')
            val stem = if (dot > 0) rawName.substring(0, dot) else rawName
            val dest = resolveUniqueDestFile(workspaceDir, "${stem}.png")
            val source = ImageDecoder.createSource(context.contentResolver, uri)
            val bitmap = ImageDecoder.decodeBitmap(source) { decoder, _, _ ->
                decoder.allocator = ImageDecoder.ALLOCATOR_SOFTWARE
                decoder.isMutableRequired = false
            }
            FileOutputStream(dest).use { out ->
                bitmap.compress(Bitmap.CompressFormat.PNG, 100, out)
            }
            bitmap.recycle()
            Log.i(TAG, "Hardware-decoded HEIC/AVIF to ${dest.absolutePath} (${dest.length()} bytes)")
            dest
        } catch (e: Exception) {
            Log.w(TAG, "ImageDecoder transcode failed for $rawName, falling back to raw copy", e)
            null
        }
    }

    fun guessMimeType(fileName: String): String {
        return when (fileName.substringAfterLast('.', "").lowercase(Locale.US)) {
            "png" -> "image/png"
            "jpg", "jpeg" -> "image/jpeg"
            "webp" -> "image/webp"
            "gif" -> "image/gif"
            "bmp" -> "image/bmp"
            "tif", "tiff" -> "image/tiff"
            "svg" -> "image/svg+xml"
            "pdf" -> "application/pdf"
            else -> "application/octet-stream"
        }
    }

    private fun resolveUniqueDestFile(dir: File, fileName: String): File {
        var candidate = File(dir, fileName)
        if (!candidate.exists()) return candidate
        val dot = fileName.lastIndexOf('.')
        val stem = if (dot > 0) fileName.substring(0, dot) else fileName
        val ext = if (dot > 0) fileName.substring(dot) else ""
        var index = 2
        while (candidate.exists() && index < 10000) {
            candidate = File(dir, "${stem}_${index}${ext}")
            index++
        }
        return candidate
    }

    fun exportFileToUri(context: Context, sourceFile: File, destUri: Uri): Boolean {
        return try {
            if (!sourceFile.exists()) return false
            context.contentResolver.openOutputStream(destUri, "wt")?.use { output ->
                FileInputStream(sourceFile).use { input ->
                    input.copyTo(output, bufferSize = 65536)
                }
            } ?: return false
            Log.i(TAG, "Exported ${sourceFile.name} to $destUri")
            true
        } catch (e: Exception) {
            Log.e(TAG, "Failed to export ${sourceFile.absolutePath} to $destUri", e)
            false
        }
    }

    fun listWorkspaceFiles(workspaceDir: File): List<File> {
        return workspaceDir.listFiles()
            ?.filter { it.isFile && !it.name.startsWith(".") }
            ?.sortedByDescending { it.lastModified() }
            ?: emptyList()
    }

    fun findLatestWorkspaceFile(workspaceDir: File): File? {
        return listWorkspaceFiles(workspaceDir).firstOrNull()
    }

    fun formatFileSize(bytes: Long): String {
        return when {
            bytes < 1024L -> "$bytes B"
            bytes < 1024L * 1024L -> String.format("%.1f KB", bytes / 1024.0)
            else -> String.format("%.1f MB", bytes / (1024.0 * 1024.0))
        }
    }

    private fun queryDisplayName(context: Context, uri: Uri): String? {
        context.contentResolver.query(uri, arrayOf(OpenableColumns.DISPLAY_NAME), null, null, null)
            ?.use { cursor ->
                if (cursor.moveToFirst()) {
                    val idx = cursor.getColumnIndex(OpenableColumns.DISPLAY_NAME)
                    if (idx >= 0) return cursor.getString(idx)
                }
            }
        return uri.lastPathSegment?.substringAfterLast('/')
    }
}
