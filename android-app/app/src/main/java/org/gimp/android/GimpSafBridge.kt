package org.gimp.android

import android.content.Context
import android.net.Uri
import android.provider.OpenableColumns
import android.util.Log
import java.io.File
import java.io.FileInputStream
import java.io.FileOutputStream

/**
 * Bridges Android 16 Storage Access Framework (content:// URIs) to local POSIX
 * files inside the app workspace so GIMP and its plug-ins can load/export them.
 */
object GimpSafBridge {
    private const val TAG = "GimpSafBridge"

    fun importUriToWorkspace(context: Context, uri: Uri, workspaceDir: File): File? {
        return try {
            workspaceDir.mkdirs()
            val displayName = queryDisplayName(context, uri)
                ?.replace(Regex("[^a-zA-Z0-9._\\- ]"), "_")
                ?: "imported_${System.currentTimeMillis()}.png"
            val dest = File(workspaceDir, displayName)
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

    fun findLatestWorkspaceFile(workspaceDir: File): File? {
        return workspaceDir.listFiles()
            ?.filter { it.isFile && !it.name.startsWith(".") }
            ?.maxByOrNull { it.lastModified() }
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
