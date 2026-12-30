package com.fmusic

import java.io.ByteArrayOutputStream
import java.net.HttpURLConnection
import java.net.URL

class MusicPlayerCore {
    companion object {
        init { System.loadLibrary("fmusic_core") }
        @JvmStatic external fun probePath(path: String): TrackInfoData?
        @JvmStatic external fun parseLyrics(text: String): LyricsData
        @JvmStatic external fun getEqPresetNames(): Array<String>
        @JvmStatic external fun getEqBandLabel(band: Int, count: Int): String
        @JvmStatic external fun getBackendName(): String
        @JvmStatic external fun hasNonLatinScript(text: String): Boolean

        // ExtensionHost native bridge
        @JvmStatic external fun extInit(storageRoot: String)
        @JvmStatic external fun extList(): Array<ExtInfoData>
        @JvmStatic external fun extSetEnabled(extId: String, enabled: Boolean): Boolean
        @JvmStatic external fun extRemove(extId: String): Boolean
        @JvmStatic external fun extImportFile(filePath: String): ExtImportData
        @JvmStatic external fun extImportGitHub(repoOrUrl: String): ExtImportData
        @JvmStatic external fun extSearchAll(query: String): ExtSearchData
        @JvmStatic external fun extSearchYouTubeDirect(query: String): ExtSearchData
        @JvmStatic external fun extSetYouTubeCookie(cookie: String)
        @JvmStatic external fun extGetYouTubeCookie(): String
        @JvmStatic external fun extSearch(extId: String, query: String): ExtSearchData
        @JvmStatic external fun extResolveDownload(
            extId: String,
            trackId: String,
            title: String,
            artist: String,
            album: String,
            externalUrl: String
        ): ExtDownloadData
        @JvmStatic external fun extFetchLyrics(
            extId: String,
            title: String,
            artist: String,
            trackId: String
        ): ExtLyricsData

        @JvmStatic
        fun performHttp(
            method: String,
            urlStr: String,
            headerKeys: Array<String>,
            headerVals: Array<String>,
            body: String,
            timeoutMs: Int
        ): ExtHttpNativeResponse {
            var conn: HttpURLConnection? = null
            return try {
                val url = URL(urlStr)
                conn = (url.openConnection() as HttpURLConnection).apply {
                    requestMethod = method.ifBlank { "GET" }
                    connectTimeout = timeoutMs.coerceIn(3000, 120000)
                    readTimeout = timeoutMs.coerceIn(3000, 120000)
                    instanceFollowRedirects = true
                    setRequestProperty("User-Agent", "FMusic/1.3 (Android)")
                    for (i in headerKeys.indices) {
                        val k = headerKeys[i]
                        val v = headerVals.getOrNull(i) ?: ""
                        if (k.isNotBlank()) setRequestProperty(k, v)
                    }
                    if (body.isNotEmpty() && (requestMethod == "POST" || requestMethod == "PUT" || requestMethod == "PATCH")) {
                        doOutput = true
                        outputStream.use { it.write(body.toByteArray(Charsets.UTF_8)) }
                    }
                }
                val code = conn.responseCode
                val stream = if (code >= 400) conn.errorStream else conn.inputStream
                val bytes = if (stream != null) {
                    stream.use { input ->
                        val baos = ByteArrayOutputStream()
                        val buf = ByteArray(8192)
                        while (true) {
                            val r = input.read(buf)
                            if (r <= 0) break
                            baos.write(buf, 0, r)
                        }
                        baos.toByteArray()
                    }
                } else ByteArray(0)

                val respKeys = mutableListOf<String>()
                val respVals = mutableListOf<String>()
                conn.headerFields?.forEach { (k, vals) ->
                    if (!k.isNullOrBlank() && !vals.isNullOrEmpty()) {
                        respKeys.add(k)
                        respVals.add(vals.joinToString(", "))
                    }
                }
                ExtHttpNativeResponse(
                    status = code,
                    headerKeys = respKeys.toTypedArray(),
                    headerVals = respVals.toTypedArray(),
                    rawBytes = bytes,
                    error = ""
                )
            } catch (t: Throwable) {
                ExtHttpNativeResponse(
                    status = 0,
                    headerKeys = emptyArray(),
                    headerVals = emptyArray(),
                    rawBytes = ByteArray(0),
                    error = t.message ?: t.javaClass.simpleName
                )
            } finally {
                conn?.disconnect()
            }
        }
    }

    external fun create(): Long
    external fun destroy(handle: Long)
    external fun loadPath(handle: Long, path: String): Boolean
    external fun getTrackInfo(handle: Long): TrackInfoData?
    external fun play(handle: Long)
    external fun pause(handle: Long)
    external fun seekToSeconds(handle: Long, seconds: Double)
    external fun setSampleRate(handle: Long, rate: Int)
    external fun pullInterleaved(handle: Long, buf: FloatArray, frames: Int)
    external fun copySpectrum(handle: Long, bands: FloatArray): Float
    external fun copyFixedBands(handle: Long, out: FloatArray, maxFreq: Float)
    external fun copySpectrogram(handle: Long, out: FloatArray, maxFreq: Float)
    external fun copyScope(handle: Long, out: FloatArray)
    external fun getPosition(handle: Long): Double
    external fun getDuration(handle: Long): Double
    external fun isPlaying(handle: Long): Boolean
    external fun isEnded(handle: Long): Boolean
    external fun setEqEnabled(handle: Long, enabled: Boolean)
    external fun setEqGain(handle: Long, band: Int, db: Float)
    external fun applyEqPreset(handle: Long, idx: Int)
    external fun getEqGain(handle: Long, band: Int): Float
    external fun setEqBandCount(handle: Long, count: Int)
    external fun getEqBandCount(handle: Long): Int
}

data class TrackInfoData(
    val title: String,
    val artist: String,
    val album: String,
    val lyrics: String,
    val duration: Double,
    val sampleRate: Int,
    val coverArt: ByteArray?,
    val codecName: String = "",
    val bitsPerSample: Int = 0
)

data class LyricsData(val synced: Boolean, val lines: List<LyricLineData>)
data class LyricLineData(val time: Double, val text: String, val translit: String = "")

class ExtHttpNativeResponse(
    val status: Int,
    val headerKeys: Array<String>,
    val headerVals: Array<String>,
    val rawBytes: ByteArray,
    val error: String
)

data class ExtInfoData(
    val id: String,
    val displayName: String,
    val version: String,
    val description: String,
    val author: String,
    val iconPath: String,
    val sourceUrl: String,
    val enabled: Boolean,
    val hasSearch: Boolean,
    val hasDownload: Boolean,
    val hasLyrics: Boolean
)

data class ExtTrackData(
    val id: String,
    val title: String,
    val artist: String,
    val album: String,
    val durationSec: Int,
    val coverUrl: String,
    val sourceExtId: String,
    val externalUrl: String
)

data class ExtImportData(
    val ok: Boolean,
    val imported: Array<ExtInfoData>,
    val error: String
)

data class ExtSearchData(
    val tracks: Array<ExtTrackData>,
    val error: String
)

data class ExtDownloadData(
    val ok: Boolean,
    val url: String,
    val mimeType: String,
    val quality: String,
    val error: String
)

data class ExtLyricsData(
    val ok: Boolean,
    val syncedLrc: String,
    val plainText: String,
    val error: String
)
