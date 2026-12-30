package com.fmusic

import android.app.Application
import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.graphics.Canvas
import android.graphics.ColorMatrix
import android.graphics.ColorMatrixColorFilter
import android.graphics.Paint
import android.media.AudioAttributes
import android.media.AudioFocusRequest
import android.media.AudioFormat
import android.media.AudioManager
import android.media.AudioTrack
import android.media.MediaMetadata
import android.media.session.MediaSession
import android.media.session.PlaybackState
import android.net.Uri
import android.os.Build
import android.provider.OpenableColumns
import androidx.lifecycle.AndroidViewModel
import androidx.lifecycle.viewModelScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import org.json.JSONArray
import org.json.JSONObject
import java.io.File
import java.io.FileOutputStream
import kotlin.math.abs

data class Track(
    val path: String,
    val title: String = "",
    val artist: String = "",
    val duration: Double = 0.0
)

data class LyricLine(val id: Int, val time: Double, val text: String, val translit: String = "")

data class UserEqPreset(val name: String, val gains: FloatArray) {
    override fun equals(other: Any?): Boolean {
        if (this === other) return true
        if (other !is UserEqPreset) return false
        return name == other.name && gains.contentEquals(other.gains)
    }

    override fun hashCode(): Int = 31 * name.hashCode() + gains.contentHashCode()
}

enum class RepeatMode(val value: Int) {
    OFF(0), ALL(1), ONE(2);

    companion object {
        fun fromInt(v: Int): RepeatMode = values().firstOrNull { it.value == v } ?: OFF
    }
}

private object BackdropHelper {
    fun decodeCover(bytes: ByteArray, maxSide: Int = 1024): Bitmap? {
        if (bytes.isEmpty()) return null
        val bounds = BitmapFactory.Options().apply { inJustDecodeBounds = true }
        BitmapFactory.decodeByteArray(bytes, 0, bytes.size, bounds)
        if (bounds.outWidth <= 0 || bounds.outHeight <= 0) return null

        var sample = 1
        val maxDim = maxOf(bounds.outWidth, bounds.outHeight)
        while (maxDim / sample > maxSide * 2) sample *= 2

        val opts = BitmapFactory.Options().apply { inSampleSize = sample }
        return BitmapFactory.decodeByteArray(bytes, 0, bytes.size, opts)
    }

    fun makeBackdrop(src: Bitmap): Bitmap {
        val target = 96
        val ratio = minOf(target.toFloat() / src.width, target.toFloat() / src.height)
        val w = maxOf(16, (src.width * ratio).toInt())
        val h = maxOf(16, (src.height * ratio).toInt())
        val small = Bitmap.createScaledBitmap(src, w, h, true)

        // Tang bao hoa & giam sang nhe giong iOS CoreImage Backdrop.make
        val adjusted = Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888)
        val canvas = Canvas(adjusted)
        val satMatrix = ColorMatrix().apply { setSaturation(1.48f) }
        val darkScale = 0.86f
        val darkMatrix = ColorMatrix(
            floatArrayOf(
                darkScale, 0f, 0f, 0f, 0f,
                0f, darkScale, 0f, 0f, 0f,
                0f, 0f, darkScale, 0f, 0f,
                0f, 0f, 0f, 1f, 0f
            )
        )
        satMatrix.postConcat(darkMatrix)
        val paint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            colorFilter = ColorMatrixColorFilter(satMatrix)
        }
        canvas.drawBitmap(small, 0f, 0f, paint)
        if (small != src) small.recycle()

        fastBoxBlur(adjusted, radius = 9, passes = 3)
        return adjusted
    }

    private fun fastBoxBlur(bmp: Bitmap, radius: Int, passes: Int) {
        val w = bmp.width
        val h = bmp.height
        val pix = IntArray(w * h)
        val tmp = IntArray(w * h)
        bmp.getPixels(pix, 0, w, 0, 0, w, h)
        val div = radius * 2 + 1

        repeat(passes) {
            // Horizontal pass
            for (y in 0 until h) {
                val rowOff = y * w
                var rSum = 0; var gSum = 0; var bSum = 0
                for (dx in -radius..radius) {
                    val x = dx.coerceIn(0, w - 1)
                    val c = pix[rowOff + x]
                    rSum += (c shr 16) and 0xFF
                    gSum += (c shr 8) and 0xFF
                    bSum += c and 0xFF
                }
                for (x in 0 until w) {
                    tmp[rowOff + x] = (0xFF shl 24) or ((rSum / div) shl 16) or ((gSum / div) shl 8) or (bSum / div)
                    val remX = (x - radius).coerceIn(0, w - 1)
                    val addX = (x + radius + 1).coerceIn(0, w - 1)
                    val cRem = pix[rowOff + remX]
                    val cAdd = pix[rowOff + addX]
                    rSum += ((cAdd shr 16) and 0xFF) - ((cRem shr 16) and 0xFF)
                    gSum += ((cAdd shr 8) and 0xFF) - ((cRem shr 8) and 0xFF)
                    bSum += (cAdd and 0xFF) - (cRem and 0xFF)
                }
            }
            // Vertical pass
            for (x in 0 until w) {
                var rSum = 0; var gSum = 0; var bSum = 0
                for (dy in -radius..radius) {
                    val y = dy.coerceIn(0, h - 1)
                    val c = tmp[y * w + x]
                    rSum += (c shr 16) and 0xFF
                    gSum += (c shr 8) and 0xFF
                    bSum += c and 0xFF
                }
                for (y in 0 until h) {
                    pix[y * w + x] = (0xFF shl 24) or ((rSum / div) shl 16) or ((gSum / div) shl 8) or (bSum / div)
                    val remY = (y - radius).coerceIn(0, h - 1)
                    val addY = (y + radius + 1).coerceIn(0, h - 1)
                    val cRem = tmp[remY * w + x]
                    val cAdd = tmp[addY * w + x]
                    rSum += ((cAdd shr 16) and 0xFF) - ((cRem shr 16) and 0xFF)
                    gSum += ((cAdd shr 8) and 0xFF) - ((cRem shr 8) and 0xFF)
                    bSum += (cAdd and 0xFF) - (cRem and 0xFF)
                }
            }
        }
        bmp.setPixels(pix, 0, w, 0, 0, w, h)
    }
}

class PlayerViewModel(app: Application) : AndroidViewModel(app) {
    private val prefs = app.getSharedPreferences("fmusic_prefs", Context.MODE_PRIVATE)
    private var shuffleOrder = mutableListOf<Int>()
    private var shuffleCursor = 0
    private val core = MusicPlayerCore()
    private var coreHandle: Long = 0L

    private val _isPlaying = MutableStateFlow(false)
    val isPlaying: StateFlow<Boolean> = _isPlaying.asStateFlow()

    private val _position = MutableStateFlow(0.0)
    val position: StateFlow<Double> = _position.asStateFlow()

    private val _duration = MutableStateFlow(0.0)
    val duration: StateFlow<Double> = _duration.asStateFlow()

    private val _title = MutableStateFlow("Chưa có bài hát")
    val title: StateFlow<String> = _title.asStateFlow()

    private val _artist = MutableStateFlow("Mở Danh sách phát để thêm nhạc")
    val artist: StateFlow<String> = _artist.asStateFlow()

    private val _tracks = MutableStateFlow<List<Track>>(emptyList())
    val tracks: StateFlow<List<Track>> = _tracks.asStateFlow()

    private val _currentIndex = MutableStateFlow(-1)
    val currentIndex: StateFlow<Int> = _currentIndex.asStateFlow()

    private val _bands = MutableStateFlow(FloatArray(64))
    val bands: StateFlow<FloatArray> = _bands.asStateFlow()

    private val _bass = MutableStateFlow(0f)
    val bass: StateFlow<Float> = _bass.asStateFlow()

    private val _coverBitmap = MutableStateFlow<Bitmap?>(null)
    val coverBitmap: StateFlow<Bitmap?> = _coverBitmap.asStateFlow()

    private val _backdropBitmap = MutableStateFlow<Bitmap?>(null)
    val backdropBitmap: StateFlow<Bitmap?> = _backdropBitmap.asStateFlow()

    private val _coverToken = MutableStateFlow(0)
    val coverToken: StateFlow<Int> = _coverToken.asStateFlow()

    private val _lyrics = MutableStateFlow<List<LyricLine>>(emptyList())
    val lyrics: StateFlow<List<LyricLine>> = _lyrics.asStateFlow()

    private val _lyricsSynced = MutableStateFlow(false)
    val lyricsSynced: StateFlow<Boolean> = _lyricsSynced.asStateFlow()

    private val _currentLyric = MutableStateFlow(-1)
    val currentLyric: StateFlow<Int> = _currentLyric.asStateFlow()

    // EQ
    val backendName: String by lazy { MusicPlayerCore.getBackendName() }
    val eqPresetNames: List<String> by lazy { MusicPlayerCore.getEqPresetNames().toList() }

    private val _eqEnabled = MutableStateFlow(false)
    val eqEnabled: StateFlow<Boolean> = _eqEnabled.asStateFlow()

    private val _eqPreset = MutableStateFlow(0)
    val eqPreset: StateFlow<Int> = _eqPreset.asStateFlow()

    private val _eqBandCount = MutableStateFlow(10)
    val eqBandCount: StateFlow<Int> = _eqBandCount.asStateFlow()

    private val _eqGains = MutableStateFlow(FloatArray(10))
    val eqGains: StateFlow<FloatArray> = _eqGains.asStateFlow()

    private val _userPresets = MutableStateFlow<List<UserEqPreset>>(emptyList())
    val userPresets: StateFlow<List<UserEqPreset>> = _userPresets.asStateFlow()

    // Playback & Settings
    private val _audioFormatBadge = MutableStateFlow("")
    val audioFormatBadge: StateFlow<String> = _audioFormatBadge.asStateFlow()

    private val _sampleRate = MutableStateFlow(44100)
    val sampleRate: StateFlow<Int> = _sampleRate.asStateFlow()

    private val _shuffle = MutableStateFlow(false)
    val shuffle: StateFlow<Boolean> = _shuffle.asStateFlow()

    private val _repeatMode = MutableStateFlow(RepeatMode.OFF)
    val repeatMode: StateFlow<RepeatMode> = _repeatMode.asStateFlow()

    private val _ambientBackground = MutableStateFlow(true)
    val ambientBackground: StateFlow<Boolean> = _ambientBackground.asStateFlow()

    private val _showCoverArt = MutableStateFlow(true)
    val showCoverArt: StateFlow<Boolean> = _showCoverArt.asStateFlow()

    private val _spectrumRing = MutableStateFlow(true)
    val spectrumRing: StateFlow<Boolean> = _spectrumRing.asStateFlow()

    private val _coverZoomOnPlay = MutableStateFlow(true)
    val coverZoomOnPlay: StateFlow<Boolean> = _coverZoomOnPlay.asStateFlow()

    private val _showTranslit = MutableStateFlow(true)
    val showTranslit: StateFlow<Boolean> = _showTranslit.asStateFlow()

    private val _lightMode = MutableStateFlow(prefs.getBoolean("ui_light_mode", false))
    val lightMode: StateFlow<Boolean> = _lightMode.asStateFlow()

    private val _accentPalette = MutableStateFlow(prefs.getInt("ui_accent_palette", 0))
    val accentPalette: StateFlow<Int> = _accentPalette.asStateFlow()

    private val _autoCoverColor = MutableStateFlow(prefs.getBoolean("ui_auto_cover_color", true))
    val autoCoverColor: StateFlow<Boolean> = _autoCoverColor.asStateFlow()

    private val _coverAccentColor = MutableStateFlow<Int?>(null)
    val coverAccentColor: StateFlow<Int?> = _coverAccentColor.asStateFlow()

    fun setAutoCoverColor(enabled: Boolean) {
        _autoCoverColor.value = enabled
        prefs.edit().putBoolean("ui_auto_cover_color", enabled).apply()
    }

    private val _resumeOnLaunch = MutableStateFlow(prefs.getBoolean("playback_resume_on_launch", true))
    val resumeOnLaunch: StateFlow<Boolean> = _resumeOnLaunch.asStateFlow()

    private val _extSearchEnabled = MutableStateFlow(prefs.getBoolean("ext_search_enabled", true))
    val extSearchEnabled: StateFlow<Boolean> = _extSearchEnabled.asStateFlow()

    private val _ytMusicDirectEnabled = MutableStateFlow(prefs.getBoolean("ext_yt_direct_enabled", true))
    val ytMusicDirectEnabled: StateFlow<Boolean> = _ytMusicDirectEnabled.asStateFlow()

    private val _analyzerOpen = MutableStateFlow(false)
    val analyzerOpen: StateFlow<Boolean> = _analyzerOpen.asStateFlow()
    private val _analyzerMaxFreq = MutableStateFlow(20000f)
    val analyzerMaxFreq: StateFlow<Float> = _analyzerMaxFreq.asStateFlow()
    private val _analyzerBandCount = MutableStateFlow(20)
    val analyzerBandCount: StateFlow<Int> = _analyzerBandCount.asStateFlow()
    private val _fixedBands = MutableStateFlow(FloatArray(20))
    val fixedBands: StateFlow<FloatArray> = _fixedBands.asStateFlow()
    private val _scopeSamples = MutableStateFlow(FloatArray(192))
    val scopeSamples: StateFlow<FloatArray> = _scopeSamples.asStateFlow()
    private val _spectrogram = MutableStateFlow<List<FloatArray>>(emptyList())
    val spectrogram: StateFlow<List<FloatArray>> = _spectrogram.asStateFlow()

    fun setAnalyzerOpen(open: Boolean) { _analyzerOpen.value = open }
    fun toggleAnalyzerMaxFreq() { _analyzerMaxFreq.value = if (_analyzerMaxFreq.value > 20000f) 20000f else 48000f }
    fun toggleAnalyzerBandCount() { _analyzerBandCount.value = if (_analyzerBandCount.value == 20) 10 else 20 }

    private val _hasYouTubeAuth = MutableStateFlow(MusicPlayerCore.extGetYouTubeCookie().isNotBlank())
    val hasYouTubeAuth: StateFlow<Boolean> = _hasYouTubeAuth.asStateFlow()

    fun setYouTubeCookie(cookie: String) {
        val clean = cookie.trim()
        MusicPlayerCore.extSetYouTubeCookie(clean)
        _hasYouTubeAuth.value = clean.isNotBlank()
    }

    fun setLightMode(enabled: Boolean) {
        _lightMode.value = enabled
        prefs.edit().putBoolean("ui_light_mode", enabled).apply()
    }

    fun setAccentPalette(index: Int) {
        _accentPalette.value = index
        prefs.edit().putInt("ui_accent_palette", index).apply()
    }

    fun setResumeOnLaunch(enabled: Boolean) {
        _resumeOnLaunch.value = enabled
        prefs.edit().putBoolean("playback_resume_on_launch", enabled).apply()
    }

    fun setExtSearchEnabled(enabled: Boolean) {
        _extSearchEnabled.value = enabled
        prefs.edit().putBoolean("ext_search_enabled", enabled).apply()
    }

    fun setYtMusicDirectEnabled(enabled: Boolean) {
        _ytMusicDirectEnabled.value = enabled
        prefs.edit().putBoolean("ext_yt_direct_enabled", enabled).apply()
    }

    private val _lyricOffsetMs = MutableStateFlow(0f)
    val lyricOffsetMs: StateFlow<Float> = _lyricOffsetMs.asStateFlow()

    // Extensions (.spotiflac-ext / GitHub)
    private val _extensions = MutableStateFlow<List<ExtInfoData>>(emptyList())
    val extensions: StateFlow<List<ExtInfoData>> = _extensions.asStateFlow()

    private val _extSearchResults = MutableStateFlow<List<ExtTrackData>>(emptyList())
    val extSearchResults: StateFlow<List<ExtTrackData>> = _extSearchResults.asStateFlow()

    private val _extBusy = MutableStateFlow(false)
    val extBusy: StateFlow<Boolean> = _extBusy.asStateFlow()

    private val _extStatus = MutableStateFlow("")
    val extStatus: StateFlow<String> = _extStatus.asStateFlow()

    private var audioTrack: AudioTrack? = null
    private var audioJob: Job? = null
    private var tickJob: Job? = null
    private var backdropJob: Job? = null
    private val bandBuf = FloatArray(64)
    private var fixedBuf = FloatArray(20)
    private val scopeBuf = FloatArray(192)
    private val spectroBuf = FloatArray(48)
    private val spectroHistory = ArrayDeque<FloatArray>(72)
    private var lastMediaSyncSec = -10.0
    private var mediaReceiver: BroadcastReceiver? = null
    private var hasHandledEnd = false

    private val lrcByName = mutableMapOf<String, String>()
    private var embeddedLyricsCache: String = ""

    private val audioManager = app.getSystemService(Context.AUDIO_SERVICE) as AudioManager
    private var focusRequest: AudioFocusRequest? = null
    private var mediaSession: MediaSession? = null

    init {
        coreHandle = core.create()
        loadPersistedSettings()
        initMediaSession()
        initAudioTrack(_sampleRate.value)
        startTick()
        indexImportedLrc()
        loadUserPresets()
        initExtensions()
        restorePlaylist()
    }

    private fun loadPersistedSettings() {
        val sr = prefs.getInt("sample_rate", 44100).let {
            if (it == 48000 || it == 96000) it else 44100
        }
        _sampleRate.value = sr
        core.setSampleRate(coreHandle, sr)

        _shuffle.value = prefs.getBoolean("shuffle", false)
        _repeatMode.value = RepeatMode.fromInt(prefs.getInt("repeat_mode", 0))
        _ambientBackground.value = prefs.getBoolean("ambient_background", true)
        _showCoverArt.value = prefs.getBoolean("show_cover_art", true)
        _spectrumRing.value = prefs.getBoolean("spectrum_ring", true)
        _coverZoomOnPlay.value = prefs.getBoolean("cover_zoom", true)
        _showTranslit.value = prefs.getBoolean("show_translit", true)
        _lyricOffsetMs.value = prefs.getFloat("lyric_offset_ms", 0f)

        val bandCount = prefs.getInt("eq_band_count", 10).let { if (it == 20) 20 else 10 }
        _eqBandCount.value = bandCount
        core.setEqBandCount(coreHandle, bandCount)

        val eqOn = prefs.getBoolean("eq_enabled", false)
        val preset = prefs.getInt("eq_preset", 0)
        val savedGains = prefs.getString("eq_gains", null)
        if (!savedGains.isNullOrEmpty()) {
            runCatching {
                val arr = JSONArray(savedGains)
                if (arr.length() == bandCount) {
                    val g = FloatArray(bandCount) { i -> arr.getDouble(i).toFloat() }
                    g.forEachIndexed { b, db -> core.setEqGain(coreHandle, b, db) }
                    _eqGains.value = g
                } else {
                    _eqGains.value = FloatArray(bandCount)
                }
            }
        } else {
            _eqGains.value = FloatArray(bandCount)
        }
        _eqPreset.value = preset
        _eqEnabled.value = eqOn
        core.setEqEnabled(coreHandle, eqOn)
    }

    private fun savePlaylist() {
        val arr = JSONArray()
        _tracks.value.forEach { arr.put(it.path) }
        prefs.edit()
            .putString("playlist_paths", arr.toString())
            .putInt("playlist_index", _currentIndex.value)
            .putFloat("playlist_pos_sec", _position.value.toFloat())
            .putBoolean("playlist_was_playing", _isPlaying.value)
            .apply()
    }

    private fun restorePlaylist() {
        val raw = prefs.getString("playlist_paths", null) ?: return
        val savedIdx = prefs.getInt("playlist_index", -1)
        val savedPos = prefs.getFloat("playlist_pos_sec", 0f).toDouble()
        val wasPlaying = prefs.getBoolean("playlist_was_playing", false)
        val paths = mutableListOf<String>()
        runCatching {
            val arr = JSONArray(raw)
            for (i in 0 until arr.length()) {
                val p = arr.optString(i, "")
                if (p.isNotBlank() && File(p).exists()) paths.add(p)
            }
        }
        if (paths.isEmpty()) return
        val initial = paths.map { Track(path = it, title = File(it).nameWithoutExtension) }
        _tracks.value = initial
        probeTracks(initial)
        val target = savedIdx.coerceIn(0, initial.lastIndex)
        val shouldResume = _resumeOnLaunch.value
        loadTrack(target, autoplay = shouldResume && wasPlaying)
        if (shouldResume && savedPos > 0.5) {
            seek(savedPos)
        }
    }

    private fun indexImportedLrc() {
        val dir = File(getApplication<Application>().filesDir, "Imported")
        if (!dir.exists()) return
        dir.listFiles()?.forEach { f ->
            if (f.isFile && f.extension.equals("lrc", ignoreCase = true)) {
                lrcByName[f.nameWithoutExtension.lowercase()] = f.absolutePath
            }
        }
    }

    private fun initMediaSession() {
        val ctx = getApplication<Application>()
        if (Build.VERSION.SDK_INT >= 26) {
            val nm = ctx.getSystemService(Context.NOTIFICATION_SERVICE) as NotificationManager
            val ch = NotificationChannel("fmusic_playback", "Phát nhạc", NotificationManager.IMPORTANCE_LOW).apply {
                setShowBadge(false)
            }
            nm.createNotificationChannel(ch)
        }
        val receiver = object : BroadcastReceiver() {
            override fun onReceive(context: Context?, intent: Intent?) {
                when (intent?.action) {
                    "com.fmusic.ACTION_PLAY_PAUSE" -> togglePlay()
                    "com.fmusic.ACTION_NEXT" -> next(automatic = false)
                    "com.fmusic.ACTION_PREV" -> previous()
                }
            }
        }
        val filter = IntentFilter().apply {
            addAction("com.fmusic.ACTION_PLAY_PAUSE")
            addAction("com.fmusic.ACTION_NEXT")
            addAction("com.fmusic.ACTION_PREV")
        }
        if (Build.VERSION.SDK_INT >= 33) {
            ctx.registerReceiver(receiver, filter, Context.RECEIVER_NOT_EXPORTED)
        } else {
            ctx.registerReceiver(receiver, filter)
        }
        mediaReceiver = receiver

        mediaSession = MediaSession(ctx, "FMusicSession").apply {
            setCallback(object : MediaSession.Callback() {
                override fun onPlay() { if (!_isPlaying.value) togglePlay() }
                override fun onPause() { if (_isPlaying.value) togglePlay() }
                override fun onSkipToNext() { next(automatic = false) }
                override fun onSkipToPrevious() { previous() }
                override fun onSeekTo(pos: Long) { seek(pos / 1000.0) }
            })
            isActive = true
        }
    }

    private fun updateMediaSessionState() {
        val session = mediaSession ?: return
        val state = if (_isPlaying.value) PlaybackState.STATE_PLAYING else PlaybackState.STATE_PAUSED
        val pb = PlaybackState.Builder()
            .setActions(
                PlaybackState.ACTION_PLAY or PlaybackState.ACTION_PAUSE or
                    PlaybackState.ACTION_PLAY_PAUSE or PlaybackState.ACTION_SKIP_TO_NEXT or
                    PlaybackState.ACTION_SKIP_TO_PREVIOUS or PlaybackState.ACTION_SEEK_TO
            )
            .setState(state, (_position.value * 1000).toLong(), if (_isPlaying.value) 1.0f else 0f)
            .build()
        session.setPlaybackState(pb)

        val meta = MediaMetadata.Builder()
            .putString(MediaMetadata.METADATA_KEY_TITLE, _title.value)
            .putString(MediaMetadata.METADATA_KEY_ARTIST, _artist.value)
            .putLong(MediaMetadata.METADATA_KEY_DURATION, (_duration.value * 1000).toLong())
        _coverBitmap.value?.let { meta.putBitmap(MediaMetadata.METADATA_KEY_ALBUM_ART, it) }
        session.setMetadata(meta.build())

        if (_tracks.value.isNotEmpty()) {
            val ctx = getApplication<Application>()
            val flags = PendingIntent.FLAG_UPDATE_CURRENT or PendingIntent.FLAG_IMMUTABLE
            val prevPi = PendingIntent.getBroadcast(ctx, 1, Intent("com.fmusic.ACTION_PREV").setPackage(ctx.packageName), flags)
            val togglePi = PendingIntent.getBroadcast(ctx, 2, Intent("com.fmusic.ACTION_PLAY_PAUSE").setPackage(ctx.packageName), flags)
            val nextPi = PendingIntent.getBroadcast(ctx, 3, Intent("com.fmusic.ACTION_NEXT").setPackage(ctx.packageName), flags)
            val launchIntent = ctx.packageManager.getLaunchIntentForPackage(ctx.packageName)
            val contentPi = if (launchIntent != null) PendingIntent.getActivity(ctx, 0, launchIntent, flags) else null

            val nb = if (Build.VERSION.SDK_INT >= 26) {
                Notification.Builder(ctx, "fmusic_playback")
            } else {
                @Suppress("DEPRECATION")
                Notification.Builder(ctx)
            }
            nb.setSmallIcon(android.R.drawable.ic_media_play)
                .setContentTitle(_title.value)
                .setContentText(_artist.value)
                .setOnlyAlertOnce(true)
                .setOngoing(_isPlaying.value)
                .setVisibility(Notification.VISIBILITY_PUBLIC)
                .addAction(Notification.Action.Builder(android.R.drawable.ic_media_previous, "Trước", prevPi).build())
                .addAction(
                    Notification.Action.Builder(
                        if (_isPlaying.value) android.R.drawable.ic_media_pause else android.R.drawable.ic_media_play,
                        if (_isPlaying.value) "Tạm dừng" else "Phát",
                        togglePi
                    ).build()
                )
                .addAction(Notification.Action.Builder(android.R.drawable.ic_media_next, "Tiếp", nextPi).build())
                .setStyle(Notification.MediaStyle().setMediaSession(session.sessionToken).setShowActionsInCompactView(0, 1, 2))
            if (contentPi != null) nb.setContentIntent(contentPi)
            _coverBitmap.value?.let { nb.setLargeIcon(it) }
            runCatching {
                val nm = ctx.getSystemService(Context.NOTIFICATION_SERVICE) as NotificationManager
                nm.notify(1001, nb.build())
            }
        }
    }

    private fun requestAudioFocus() {
        if (focusRequest == null) {
            focusRequest = AudioFocusRequest.Builder(AudioManager.AUDIOFOCUS_GAIN)
                .setAudioAttributes(
                    AudioAttributes.Builder()
                        .setUsage(AudioAttributes.USAGE_MEDIA)
                        .setContentType(AudioAttributes.CONTENT_TYPE_MUSIC)
                        .build()
                )
                .setOnAudioFocusChangeListener { change ->
                    if (change == AudioManager.AUDIOFOCUS_LOSS || change == AudioManager.AUDIOFOCUS_LOSS_TRANSIENT) {
                        if (_isPlaying.value) pause()
                    }
                }
                .build()
        }
        focusRequest?.let { audioManager.requestAudioFocus(it) }
    }

    private fun initAudioTrack(sr: Int) {
        audioJob?.cancel()
        audioTrack?.let {
            runCatching { it.stop() }
            runCatching { it.release() }
        }
        val minBuf = AudioTrack.getMinBufferSize(sr, AudioFormat.CHANNEL_OUT_STEREO, AudioFormat.ENCODING_PCM_FLOAT)
        val safeMin = if (minBuf > 0) minBuf else sr / 10 * 8
        val bufSize = maxOf(safeMin, (sr / 15) * 8)

        val track = AudioTrack.Builder()
            .setAudioAttributes(
                AudioAttributes.Builder()
                    .setUsage(AudioAttributes.USAGE_MEDIA)
                    .setContentType(AudioAttributes.CONTENT_TYPE_MUSIC)
                    .build()
            )
            .setAudioFormat(
                AudioFormat.Builder()
                    .setSampleRate(sr)
                    .setChannelMask(AudioFormat.CHANNEL_OUT_STEREO)
                    .setEncoding(AudioFormat.ENCODING_PCM_FLOAT)
                    .build()
            )
            .setBufferSizeInBytes(bufSize)
            .setTransferMode(AudioTrack.MODE_STREAM)
            .build()
        audioTrack = track
        track.play()

        val actualSr = track.sampleRate
        if (actualSr > 0 && actualSr != _sampleRate.value) {
            core.setSampleRate(coreHandle, actualSr)
        }

        val framesPerChunk = maxOf(512, sr / 50)
        val pullBuf = FloatArray(framesPerChunk * 2)
        audioJob = viewModelScope.launch(Dispatchers.IO) {
            while (isActive) {
                core.pullInterleaved(coreHandle, pullBuf, framesPerChunk)
                val written = track.write(pullBuf, 0, pullBuf.size, AudioTrack.WRITE_BLOCKING)
                if (written < 0) delay(20)
            }
        }
    }

    private fun startTick() {
        tickJob = viewModelScope.launch {
            while (isActive) {
                val bassVal = core.copySpectrum(coreHandle, bandBuf)
                _bands.value = bandBuf.copyOf()
                _bass.value = bassVal

                if (_analyzerOpen.value) {
                    val maxF = if (_analyzerMaxFreq.value > 20000f && _sampleRate.value >= 96000) 48000f else 20000f
                    val cnt = if (_analyzerBandCount.value == 10) 10 else 20
                    if (fixedBuf.size != cnt) fixedBuf = FloatArray(cnt)
                    core.copyFixedBands(coreHandle, fixedBuf, maxF)
                    core.copyScope(coreHandle, scopeBuf)
                    core.copySpectrogram(coreHandle, spectroBuf, maxF)
                    _fixedBands.value = fixedBuf.copyOf()
                    _scopeSamples.value = scopeBuf.copyOf()
                    if (_isPlaying.value) {
                        if (spectroHistory.size >= 72) spectroHistory.removeFirst()
                        spectroHistory.addLast(spectroBuf.copyOf())
                        _spectrogram.value = spectroHistory.toList()
                    }
                }

                val pos = core.getPosition(coreHandle)
                if (abs(pos - _position.value) > 0.03) {
                    _position.value = pos
                }
                if (abs(pos - lastMediaSyncSec) >= 2.0) {
                    lastMediaSyncSec = pos
                    updateMediaSessionState()
                }

                if (_isPlaying.value && core.isEnded(coreHandle) && !hasHandledEnd) {
                    hasHandledEnd = true
                    next(automatic = true)
                }

                if (_lyricsSynced.value && _lyrics.value.isNotEmpty()) {
                    val offsetSec = _lyricOffsetMs.value / 1000.0
                    val target = pos + 0.05 + offsetSec
                    val list = _lyrics.value
                    var lo = 0
                    var hi = list.lastIndex
                    var ans = -1
                    while (lo <= hi) {
                        val mid = (lo + hi) ushr 1
                        if (list[mid].time <= target) {
                            ans = mid
                            lo = mid + 1
                        } else {
                            hi = mid - 1
                        }
                    }
                    if (ans != _currentLyric.value) _currentLyric.value = ans
                }
                delay(16)
            }
        }
    }

    // Nhap tep tu SAF Uri vao sandbox filesDir/Imported giong iOS de FFmpeg mo an toan & ben vung
    fun importUris(uris: List<Uri>, append: Boolean = true) {
        if (uris.isEmpty()) return
        val app = getApplication<Application>()
        viewModelScope.launch {
            val imported = withContext(Dispatchers.IO) {
                val dir = File(app.filesDir, "Imported").apply { mkdirs() }
                uris.mapNotNull { uri -> copyUriToImported(app, uri, dir) }
            }
            if (imported.isEmpty()) return@launch

            // Kiem tra file .feq
            val feq = imported.firstOrNull { it.extension.equals("feq", ignoreCase = true) }
            if (feq != null) {
                loadEqPreset(feq.absolutePath)
                return@launch
            }

            // Kiem tra file .fpl
            val fpl = imported.firstOrNull { it.extension.equals("fpl", ignoreCase = true) }
            if (fpl != null) {
                loadPlaylist(fpl.absolutePath)
                return@launch
            }

            // Dang ky .lrc
            var hasLrcOnly = true
            val audioPaths = mutableListOf<String>()
            imported.forEach { file ->
                if (file.extension.equals("lrc", ignoreCase = true)) {
                    lrcByName[file.nameWithoutExtension.lowercase()] = file.absolutePath
                } else {
                    hasLrcOnly = false
                    audioPaths.add(file.absolutePath)
                }
            }

            if (audioPaths.isEmpty()) {
                if (hasLrcOnly && _currentIndex.value in _tracks.value.indices) {
                    loadLyrics(_tracks.value[_currentIndex.value].path, embeddedLyricsCache)
                }
                return@launch
            }

            if (append) addFiles(audioPaths) else openFiles(audioPaths)
        }
    }

    private fun copyUriToImported(context: Context, uri: Uri, dir: File): File? {
        if (uri.scheme == "file" && uri.path != null) {
            val f = File(uri.path!!)
            if (f.exists() && f.canRead()) return f
        }
        var name: String? = null
        var srcSize = -1L
        runCatching {
            context.contentResolver.query(uri, arrayOf(OpenableColumns.DISPLAY_NAME, OpenableColumns.SIZE), null, null, null)?.use { c ->
                if (c.moveToFirst()) {
                    val nameIdx = c.getColumnIndex(OpenableColumns.DISPLAY_NAME)
                    val sizeIdx = c.getColumnIndex(OpenableColumns.SIZE)
                    if (nameIdx >= 0) name = c.getString(nameIdx)
                    if (sizeIdx >= 0 && !c.isNull(sizeIdx)) srcSize = c.getLong(sizeIdx)
                }
            }
        }
        val cleanName = (name ?: "track_${System.currentTimeMillis()}.mp3").replace(Regex("[/\\\\]"), "_")
        val dest = File(dir, cleanName)
        if (dest.exists() && srcSize > 0 && dest.length() == srcSize) {
            return dest
        }
        return runCatching {
            context.contentResolver.openInputStream(uri)?.use { input ->
                FileOutputStream(dest).use { output ->
                    input.copyTo(output, bufferSize = 65536)
                }
            }
            if (dest.exists() && dest.length() > 0) dest else null
        }.getOrNull()
    }

    fun openFiles(paths: List<String>) {
        if (paths.isEmpty()) {
            clearPlaylist()
            return
        }
        _tracks.value = emptyList()
        _currentIndex.value = -1
        addFiles(paths)
    }

    fun addFiles(paths: List<String>) {
        if (paths.isEmpty()) return
        val existing = _tracks.value.map { it.path }.toSet()
        val unique = paths.filter { it !in existing && File(it).exists() }
        val toAdd = unique.ifEmpty { paths.filter { File(it).exists() } }
        if (toAdd.isEmpty()) return

        val wasEmpty = _tracks.value.isEmpty()
        val newTracks = toAdd.map { Track(path = it, title = File(it).nameWithoutExtension) }
        _tracks.value = _tracks.value + newTracks
        savePlaylist()
        probeTracks(newTracks)
        if (_currentIndex.value < 0 || wasEmpty) {
            loadTrack(0, autoplay = true)
        }
    }

    private fun probeTracks(items: List<Track>) {
        viewModelScope.launch(Dispatchers.IO) {
            items.forEach { track ->
                val info = MusicPlayerCore.probePath(track.path) ?: return@forEach
                withContext(Dispatchers.Main) {
                    _tracks.value = _tracks.value.map {
                        if (it.path == track.path) {
                            it.copy(
                                title = info.title.ifBlank { it.title },
                                artist = info.artist,
                                duration = info.duration
                            )
                        } else it
                    }
                }
            }
        }
    }

    fun removeTrack(index: Int) {
        val list = _tracks.value.toMutableList()
        if (index !in list.indices) return
        if (list.size == 1) {
            clearPlaylist()
            return
        }
        val wasPlaying = _isPlaying.value
        val cur = _currentIndex.value
        list.removeAt(index)
        _tracks.value = list
        when {
            index < cur -> {
                _currentIndex.value = cur - 1
                savePlaylist()
            }
            index == cur -> {
                val nextIdx = minOf(index, list.lastIndex)
                loadTrack(nextIdx, autoplay = wasPlaying)
            }
            else -> savePlaylist()
        }
    }

    fun clearPlaylist() {
        core.pause(coreHandle)
        _isPlaying.value = false
        _tracks.value = emptyList()
        _currentIndex.value = -1
        _lyrics.value = emptyList()
        _lyricsSynced.value = false
        _currentLyric.value = -1
        embeddedLyricsCache = ""
        _title.value = "Chưa có bài hát"
        _artist.value = "Mở Danh sách phát để thêm nhạc"
        _duration.value = 0.0
        _position.value = 0.0
        _coverBitmap.value = null
        _backdropBitmap.value = null
        _coverAccentColor.value = null
        _coverToken.value += 1
        savePlaylist()
        updateMediaSessionState()
    }

    fun loadTrack(index: Int, autoplay: Boolean) {
        val list = _tracks.value
        if (index !in list.indices) return
        hasHandledEnd = false
        _currentIndex.value = index
        val track = list[index]

        if (!core.loadPath(coreHandle, track.path)) {
            _title.value = "Không thể mở tệp"
            _artist.value = File(track.path).name
            _coverBitmap.value = null
            _backdropBitmap.value = null
            _coverToken.value += 1
            _isPlaying.value = false
            hasHandledEnd = true
            core.pause(coreHandle)
            updateMediaSessionState()
            savePlaylist()
            return
        }

        val info = core.getTrackInfo(coreHandle)
        val resolvedTitle = info?.title?.takeIf { it.isNotBlank() } ?: track.title.ifBlank { File(track.path).nameWithoutExtension }
        val resolvedArtist = info?.artist ?: track.artist
        val resolvedDuration = info?.duration?.takeIf { it > 0 } ?: core.getDuration(coreHandle)
        embeddedLyricsCache = info?.lyrics ?: ""

        _title.value = resolvedTitle
        _artist.value = resolvedArtist
        _duration.value = resolvedDuration
        _position.value = 0.0
        _audioFormatBadge.value = buildList {
            val codec = info?.codecName.orEmpty()
            if (codec.isNotBlank()) add(codec)
            val bits = info?.bitsPerSample ?: 0
            if (bits > 0) add("${bits}-bit")
            val sr = info?.sampleRate ?: 0
            if (sr > 0) {
                val khz = sr / 1000.0
                add(if (abs(khz - kotlin.math.round(khz)) < 0.05) "${kotlin.math.round(khz).toInt()} kHz" else String.format("%.1f kHz", khz))
            }
        }.joinToString(" · ")

        _tracks.value = list.mapIndexed { i, t ->
            if (i == index) t.copy(title = resolvedTitle, artist = resolvedArtist, duration = resolvedDuration) else t
        }

        val rawCover = info?.coverArt
        backdropJob?.cancel()
        if (rawCover != null && rawCover.isNotEmpty()) {
            val bmp = BackdropHelper.decodeCover(rawCover)
            _coverBitmap.value = bmp
            if (bmp != null) {
                backdropJob = viewModelScope.launch {
                    val bd = withContext(Dispatchers.Default) { BackdropHelper.makeBackdrop(bmp) }
                    val accent = withContext(Dispatchers.Default) { extractVibrantColor(bmp) }
                    _backdropBitmap.value = bd
                    _coverAccentColor.value = accent
                    _coverToken.value += 1
                }
            } else {
                _backdropBitmap.value = null
                _coverAccentColor.value = null
                _coverToken.value += 1
            }
        } else {
            _coverBitmap.value = null
            _backdropBitmap.value = null
            _coverAccentColor.value = null
            _coverToken.value += 1
        }

        loadLyrics(track.path, embeddedLyricsCache)

        if (autoplay) {
            requestAudioFocus()
            core.play(coreHandle)
            _isPlaying.value = true
        } else {
            core.pause(coreHandle)
            _isPlaying.value = false
        }
        savePlaylist()
        updateMediaSessionState()
    }

    private fun loadLyrics(audioPath: String, embedded: String) {
        val audioFile = File(audioPath)
        val baseLower = audioFile.nameWithoutExtension.lowercase()
        val siblingLrc = audioFile.parentFile?.let { File(it, audioFile.nameWithoutExtension + ".lrc") }
        val mappedLrc = lrcByName[baseLower]?.let { File(it) }

        val text = when {
            siblingLrc != null && siblingLrc.exists() -> runCatching { siblingLrc.readText() }.getOrDefault("")
            mappedLrc != null && mappedLrc.exists() -> runCatching { mappedLrc.readText() }.getOrDefault("")
            else -> ""
        }.ifBlank { embedded }

        val parsed = MusicPlayerCore.parseLyrics(text)
        _lyricsSynced.value = parsed.synced
        _lyrics.value = parsed.lines.mapIndexed { i, l ->
            var tr = l.translit
            if (android.os.Build.VERSION.SDK_INT >= 29 &&
                MusicPlayerCore.hasNonLatinScript(l.text) &&
                (tr.isBlank() || MusicPlayerCore.hasNonLatinScript(tr))) {
                val icu = runCatching {
                    android.icu.text.Transliterator.getInstance("Any-Latin; Latin-ASCII")
                        .transliterate(l.text)
                        .trim()
                }.getOrNull()
                if (!icu.isNullOrBlank()) tr = icu
            }
            LyricLine(i, l.time, l.text, tr)
        }
        _currentLyric.value = -1
    }

    fun togglePlay() {
        if (_tracks.value.isEmpty()) return
        if (_isPlaying.value) {
            pause()
        } else {
            play()
        }
    }

    fun play() {
        if (_tracks.value.isEmpty()) return
        if (core.isEnded(coreHandle)) {
            core.seekToSeconds(coreHandle, 0.0)
            _position.value = 0.0
        }
        requestAudioFocus()
        hasHandledEnd = false
        core.play(coreHandle)
        _isPlaying.value = true
        updateMediaSessionState()
    }

    fun pause() {
        core.pause(coreHandle)
        _isPlaying.value = false
        savePlaylist()
        updateMediaSessionState()
    }

    private fun rebuildShuffleOrder(anchor: Int?) {
        val count = _tracks.value.size
        shuffleOrder.clear()
        shuffleCursor = 0
        if (count <= 0) return
        val rest = (0 until count).toMutableList()
        if (anchor != null && anchor in 0 until count) {
            rest.remove(anchor)
            rest.shuffle()
            shuffleOrder.add(anchor)
            shuffleOrder.addAll(rest)
        } else {
            rest.shuffle()
            shuffleOrder.addAll(rest)
        }
    }

    fun next(automatic: Boolean = false) {
        val list = _tracks.value
        if (list.isEmpty()) return
        if (automatic && _repeatMode.value == RepeatMode.ONE) {
            hasHandledEnd = false
            core.seekToSeconds(coreHandle, 0.0)
            _position.value = 0.0
            core.play(coreHandle)
            _isPlaying.value = true
            updateMediaSessionState()
            return
        }
        val cur = _currentIndex.value
        var nextIdx: Int? = null
        if (_shuffle.value) {
            if (list.size == 1) {
                if (!automatic || _repeatMode.value == RepeatMode.ALL) nextIdx = 0
            } else {
                if (shuffleOrder.size != list.size) {
                    rebuildShuffleOrder(if (cur in list.indices) cur else null)
                }
                if (shuffleCursor + 1 < shuffleOrder.size) {
                    shuffleCursor += 1
                    nextIdx = shuffleOrder[shuffleCursor]
                } else if (!automatic || _repeatMode.value == RepeatMode.ALL) {
                    rebuildShuffleOrder(null)
                    if (shuffleOrder.size > 1 && shuffleOrder[0] == cur) {
                        val tmp = shuffleOrder[0]
                        shuffleOrder[0] = shuffleOrder[1]
                        shuffleOrder[1] = tmp
                    }
                    shuffleCursor = 0
                    nextIdx = shuffleOrder[0]
                }
            }
        } else if (cur + 1 < list.size) {
            nextIdx = cur + 1
        } else if (_repeatMode.value == RepeatMode.ALL) {
            nextIdx = 0
        }
        if (nextIdx != null) {
            loadTrack(nextIdx, autoplay = true)
        } else {
            core.pause(coreHandle)
            core.seekToSeconds(coreHandle, 0.0)
            _isPlaying.value = false
            _position.value = 0.0
            hasHandledEnd = true
            updateMediaSessionState()
        }
    }

    fun previous() {
        val pos = core.getPosition(coreHandle)
        if (pos > 3.0) {
            seek(0.0)
        } else if (_shuffle.value && shuffleCursor > 0 && (shuffleCursor - 1) in shuffleOrder.indices) {
            shuffleCursor -= 1
            loadTrack(shuffleOrder[shuffleCursor], autoplay = true)
        } else if (_currentIndex.value > 0) {
            loadTrack(_currentIndex.value - 1, autoplay = true)
        } else {
            seek(0.0)
        }
    }

    fun seek(seconds: Double) {
        hasHandledEnd = false
        core.seekToSeconds(coreHandle, seconds)
        _position.value = seconds
        updateMediaSessionState()
    }

    fun toggleShuffle() {
        val next = !_shuffle.value
        _shuffle.value = next
        if (next) {
            rebuildShuffleOrder(if (_currentIndex.value in _tracks.value.indices) _currentIndex.value else null)
        }
        prefs.edit().putBoolean("shuffle", next).apply()
    }

    fun cycleRepeat() {
        val next = when (_repeatMode.value) {
            RepeatMode.OFF -> RepeatMode.ALL
            RepeatMode.ALL -> RepeatMode.ONE
            RepeatMode.ONE -> RepeatMode.OFF
        }
        _repeatMode.value = next
        prefs.edit().putInt("repeat_mode", next.value).apply()
    }

    // Settings
    fun setAmbientBackground(on: Boolean) {
        _ambientBackground.value = on
        prefs.edit().putBoolean("ambient_background", on).apply()
    }

    fun setShowCoverArt(on: Boolean) {
        _showCoverArt.value = on
        prefs.edit().putBoolean("show_cover_art", on).apply()
    }

    fun setSpectrumRing(on: Boolean) {
        _spectrumRing.value = on
        prefs.edit().putBoolean("spectrum_ring", on).apply()
    }

    fun setCoverZoomOnPlay(on: Boolean) {
        _coverZoomOnPlay.value = on
        prefs.edit().putBoolean("cover_zoom", on).apply()
    }

    fun setShowTranslit(on: Boolean) {
        _showTranslit.value = on
        prefs.edit().putBoolean("show_translit", on).apply()
    }

    fun setLyricOffsetMs(ms: Float) {
        _lyricOffsetMs.value = ms
        prefs.edit().putFloat("lyric_offset_ms", ms).apply()
    }

    fun setSampleRate(sr: Int) {
        _sampleRate.value = sr
        core.setSampleRate(coreHandle, sr)
        initAudioTrack(sr)
        prefs.edit().putInt("sample_rate", sr).apply()
    }

    // EQ
    private fun saveEq() {
        val arr = JSONArray()
        _eqGains.value.forEach { arr.put(it.toDouble()) }
        prefs.edit()
            .putBoolean("eq_enabled", _eqEnabled.value)
            .putInt("eq_preset", _eqPreset.value)
            .putInt("eq_band_count", _eqBandCount.value)
            .putString("eq_gains", arr.toString())
            .apply()
    }

    fun setEqBandCount(count: Int) {
        val c = if (count == 20) 20 else 10
        if (c == _eqBandCount.value) return
        core.setEqBandCount(coreHandle, c)
        _eqBandCount.value = c
        _eqGains.value = FloatArray(c) { core.getEqGain(coreHandle, it) }
        saveEq()
    }

    fun eqBandLabel(band: Int): String = MusicPlayerCore.getEqBandLabel(band, _eqBandCount.value)

    fun setEqEnabled(on: Boolean) {
        _eqEnabled.value = on
        core.setEqEnabled(coreHandle, on)
        saveEq()
    }

    fun setEqGain(band: Int, db: Float) {
        val gains = _eqGains.value.copyOf()
        gains[band] = db
        _eqGains.value = gains
        core.setEqGain(coreHandle, band, db)
        _eqPreset.value = -1
        if (!_eqEnabled.value) {
            _eqEnabled.value = true
            core.setEqEnabled(coreHandle, true)
        }
        saveEq()
    }

    fun applyPreset(idx: Int) {
        val n = _eqBandCount.value
        core.applyEqPreset(coreHandle, idx)
        _eqGains.value = FloatArray(n) { core.getEqGain(coreHandle, it) }
        _eqPreset.value = idx
        _eqEnabled.value = true
        core.setEqEnabled(coreHandle, true)
        saveEq()
    }

    private fun eqPresetsDir(): File {
        return File(getApplication<Application>().filesDir, "eq_presets").apply { mkdirs() }
    }

    fun loadUserPresets() {
        val files = eqPresetsDir().listFiles()?.filter { it.extension.equals("feq", ignoreCase = true) }.orEmpty()
        val loaded = files.mapNotNull { file ->
            runCatching {
                val json = JSONObject(file.readText())
                val arr = json.getJSONArray("gains")
                if (arr.length() != 10 && arr.length() != 20) return@runCatching null
                val gains = FloatArray(arr.length()) { arr.getDouble(it).toFloat() }
                val name = json.optString("name", file.nameWithoutExtension)
                UserEqPreset(name, gains)
            }.getOrNull()
        }.sortedBy { it.name.lowercase() }
        _userPresets.value = loaded
    }

    fun saveEqPreset(name: String) {
        val clean = name.trim().replace(Regex("[/\\\\]"), "_")
        if (clean.isEmpty()) return
        val json = JSONObject().apply {
            put("version", 1)
            put("name", clean)
            put("enabled", _eqEnabled.value)
            put("bandCount", _eqBandCount.value)
            put("gains", JSONArray(_eqGains.value.map { it.toDouble() }))
        }
        File(eqPresetsDir(), "$clean.feq").writeText(json.toString(2))
        loadUserPresets()
    }

    fun applyUserPreset(preset: UserEqPreset) {
        val c = if (preset.gains.size >= 20) 20 else 10
        if (c != _eqBandCount.value) {
            core.setEqBandCount(coreHandle, c)
            _eqBandCount.value = c
        }
        preset.gains.forEachIndexed { b, db -> core.setEqGain(coreHandle, b, db) }
        _eqGains.value = preset.gains.copyOf()
        _eqPreset.value = -1
        _eqEnabled.value = true
        core.setEqEnabled(coreHandle, true)
        saveEq()
    }

    fun deleteUserPreset(name: String) {
        File(eqPresetsDir(), "$name.feq").delete()
        loadUserPresets()
    }

    fun exportPresetFile(name: String = "FMusic_Preset"): File {
        val dir = File(getApplication<Application>().cacheDir, "share").apply { mkdirs() }
        val file = File(dir, "$name.feq")
        val json = JSONObject().apply {
            put("version", 1)
            put("name", name)
            put("bandCount", _eqBandCount.value)
            put("gains", JSONArray(_eqGains.value.map { it.toDouble() }))
        }
        file.writeText(json.toString(2))
        return file
    }

    fun loadEqPreset(path: String) {
        runCatching {
            val text = File(path).readText()
            val json = JSONObject(text)
            val arr = json.getJSONArray("gains")
            if (arr.length() != 10 && arr.length() != 20) return
            val gains = FloatArray(arr.length()) { arr.getDouble(it).toFloat() }
            val rawName = json.optString("name", File(path).nameWithoutExtension).trim()
            val name = rawName.ifBlank { File(path).nameWithoutExtension }.replace(Regex("[/\\\\]"), "_")
            File(eqPresetsDir(), "$name.feq").writeText(text)
            loadUserPresets()
            val c = if (gains.size >= 20) 20 else 10
            if (c != _eqBandCount.value) {
                core.setEqBandCount(coreHandle, c)
                _eqBandCount.value = c
            }
            gains.forEachIndexed { i, g -> core.setEqGain(coreHandle, i, g) }
            _eqGains.value = gains
            _eqPreset.value = -1
            setEqEnabled(json.optBoolean("enabled", true))
            saveEq()
        }
    }

    fun importEqPresetUri(uri: Uri) {
        val app = getApplication<Application>()
        viewModelScope.launch(Dispatchers.IO) {
            val text = runCatching {
                app.contentResolver.openInputStream(uri)?.use { it.bufferedReader().readText() }
            }.getOrNull() ?: return@launch
            runCatching {
                val json = JSONObject(text)
                val arr = json.getJSONArray("gains")
                if (arr.length() != 10 && arr.length() != 20) return@launch
                val gains = FloatArray(arr.length()) { arr.getDouble(it).toFloat() }
                val rawName = json.optString("name", "Imported_Preset").trim()
                val name = rawName.ifBlank { "Imported_Preset" }.replace(Regex("[/\\\\]"), "_")

                File(eqPresetsDir(), "$name.feq").writeText(text)
                withContext(Dispatchers.Main) {
                    loadUserPresets()
                    val c = if (gains.size >= 20) 20 else 10
                    if (c != _eqBandCount.value) {
                        core.setEqBandCount(coreHandle, c)
                        _eqBandCount.value = c
                    }
                    gains.forEachIndexed { i, g -> core.setEqGain(coreHandle, i, g) }
                    _eqGains.value = gains
                    _eqPreset.value = -1
                    setEqEnabled(json.optBoolean("enabled", true))
                    saveEq()
                }
            }
        }
    }

    // ─── Extensions (.spotiflac-ext / GitHub) ────────────────────────────────────
    private fun initExtensions() {
        val dir = File(getApplication<Application>().filesDir, "extensions").apply { mkdirs() }
        MusicPlayerCore.extInit(dir.absolutePath)
        refreshExtensions()
    }

    fun refreshExtensions() {
        _extensions.value = MusicPlayerCore.extList().toList()
    }

    fun toggleExtensionEnabled(extId: String, enabled: Boolean) {
        MusicPlayerCore.extSetEnabled(extId, enabled)
        refreshExtensions()
    }

    fun removeExtension(extId: String) {
        MusicPlayerCore.extRemove(extId)
        refreshExtensions()
    }

    fun importExtensionUri(uri: Uri) {
        val app = getApplication<Application>()
        _extBusy.value = true
        _extStatus.value = "Đang cài đặt extension..."
        viewModelScope.launch(Dispatchers.IO) {
            val tmpFile = File(app.cacheDir, "import_ext_${System.currentTimeMillis()}.spotiflac-ext")
            val copied = runCatching {
                app.contentResolver.openInputStream(uri)?.use { input ->
                    FileOutputStream(tmpFile).use { output -> input.copyTo(output) }
                } != null
            }.getOrDefault(false)
            val res = if (copied) MusicPlayerCore.extImportFile(tmpFile.absolutePath)
                      else ExtImportData(false, emptyArray(), "Không đọc được tệp đã chọn")
            tmpFile.delete()
            withContext(Dispatchers.Main) {
                _extBusy.value = false
                _extStatus.value = if (res.ok) "Đã cài ${res.imported.size} extension" else res.error
                refreshExtensions()
            }
        }
    }

    fun importExtensionGitHub(repoOrUrl: String) {
        val clean = repoOrUrl.trim()
        if (clean.isEmpty()) return
        _extBusy.value = true
        _extStatus.value = "Đang tải từ GitHub..."
        viewModelScope.launch(Dispatchers.IO) {
            val res = MusicPlayerCore.extImportGitHub(clean)
            withContext(Dispatchers.Main) {
                _extBusy.value = false
                _extStatus.value = if (res.ok) "Đã import ${res.imported.size} extension" else res.error
                refreshExtensions()
            }
        }
    }

    fun searchExtensions(query: String) {
        val q = query.trim()
        if (q.isEmpty()) return
        val useYt = _ytMusicDirectEnabled.value
        val useExt = _extSearchEnabled.value
        if (!useYt && !useExt) {
            _extSearchResults.value = emptyList()
            _extStatus.value = "Tìm kiếm trực tuyến đang tắt trong Cài đặt"
            return
        }
        _extBusy.value = true
        _extStatus.value = "Đang tìm \"$q\"..."
        viewModelScope.launch(Dispatchers.IO) {
            val combined = mutableListOf<ExtTrackData>()
            var lastErr = ""
            if (useYt) {
                val ytRes = MusicPlayerCore.extSearchYouTubeDirect(q)
                combined.addAll(ytRes.tracks)
                if (ytRes.error.isNotBlank()) lastErr = ytRes.error
            }
            if (useExt) {
                val res = MusicPlayerCore.extSearchAll(q)
                combined.addAll(res.tracks)
                if (res.error.isNotBlank()) lastErr = res.error
            }
            withContext(Dispatchers.Main) {
                _extBusy.value = false
                _extSearchResults.value = combined
                _extStatus.value = if (combined.isEmpty()) {
                    lastErr.ifBlank { "Không tìm thấy kết quả" }
                } else {
                    "Tìm thấy ${combined.size} bài"
                }
            }
        }
    }

    fun playExtensionTrack(track: ExtTrackData) {
        _extBusy.value = true
        _extStatus.value = "Đang lấy link phát: ${track.title}"
        viewModelScope.launch(Dispatchers.IO) {
            val dl = MusicPlayerCore.extResolveDownload(
                track.sourceExtId, track.id, track.title, track.artist, track.album, track.externalUrl
            )
            withContext(Dispatchers.Main) {
                _extBusy.value = false
                if (!dl.ok || dl.url.isBlank()) {
                    _extStatus.value = dl.error.ifBlank { "Không lấy được link phát" }
                    return@withContext
                }
                val item = Track(
                    path = dl.url,
                    title = track.title,
                    artist = track.artist,
                    duration = track.durationSec.toDouble()
                )
                val updated = _tracks.value.toMutableList().apply { add(item) }
                _tracks.value = updated
                loadTrack(updated.size - 1, autoplay = true)
                _extStatus.value = "Đang phát: ${track.title}"
            }
        }
    }

    fun savePlaylist(path: String) {
        File(path).printWriter().use { out ->
            out.println("#FMUSIC PLAYLIST 1.1")
            _tracks.value.forEach { out.println(it.path) }
        }
    }

    fun loadPlaylist(path: String) {
        val lines = File(path).readLines().filter { !it.startsWith('#') && it.isNotBlank() }
        openFiles(lines)
    }

    override fun onCleared() {
        savePlaylist()
        super.onCleared()
        backdropJob?.cancel()
        audioJob?.cancel()
        tickJob?.cancel()
        focusRequest?.let { audioManager.abandonAudioFocusRequest(it) }
        mediaReceiver?.let { runCatching { getApplication<Application>().unregisterReceiver(it) } }
        runCatching { mediaSession?.release() }
        runCatching { audioTrack?.stop() }
        runCatching { audioTrack?.release() }
        if (coreHandle != 0L) {
            core.destroy(coreHandle)
            coreHandle = 0L
        }
    }

    private fun extractVibrantColor(bmp: Bitmap): Int? {
        val scaled = Bitmap.createScaledBitmap(bmp, 24, 24, true)
        var bestScore = -1.0
        var bestColor: Int? = null
        for (y in 0 until 24) {
            for (x in 0 until 24) {
                val px = scaled.getPixel(x, y)
                val r = ((px shr 16) and 0xFF) / 255.0
                val g = ((px shr 8) and 0xFF) / 255.0
                val b = (px and 0xFF) / 255.0
                val mx = maxOf(r, g, b)
                val mn = minOf(r, g, b)
                val sat = if (mx > 0) (mx - mn) / mx else 0.0
                val lum = 0.299 * r + 0.587 * g + 0.114 * b
                if (lum < 0.15 || lum > 0.88) continue
                val score = sat * 2.2 + (1.0 - abs(lum - 0.52))
                if (score > bestScore) {
                    bestScore = score
                    bestColor = px or (0xFF shl 24)
                }
            }
        }
        return bestColor
    }
}
