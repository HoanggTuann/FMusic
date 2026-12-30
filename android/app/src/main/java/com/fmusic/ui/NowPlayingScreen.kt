package com.fmusic.ui

import android.graphics.Bitmap
import androidx.compose.animation.Crossfade
import androidx.compose.animation.core.Animatable
import androidx.compose.animation.core.LinearEasing
import androidx.compose.animation.core.RepeatMode as AnimRepeatMode
import androidx.compose.animation.core.Spring
import androidx.compose.animation.core.animateFloat
import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.animation.core.infiniteRepeatable
import androidx.compose.animation.core.rememberInfiniteTransition
import androidx.compose.animation.core.spring
import androidx.compose.animation.core.tween
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.Image
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.itemsIndexed
import androidx.compose.foundation.lazy.rememberLazyListState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.draw.clip
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Rect
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.layout.ContentScale
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.min
import androidx.compose.ui.unit.sp
import com.fmusic.PlayerViewModel
import com.fmusic.RepeatMode
import kotlinx.coroutines.delay
import kotlin.math.PI
import kotlin.math.abs
import kotlin.math.cos
import kotlin.math.pow
import kotlin.math.roundToInt
import kotlin.math.sin

@Composable
fun AmbientBackground(
    backdrop: Bitmap?,
    token: Int,
    enabled: Boolean,
    modifier: Modifier = Modifier
) {
    val infinite = rememberInfiniteTransition(label = "ambientRot")
    val angle by infinite.animateFloat(
        initialValue = 0f,
        targetValue = 360f,
        animationSpec = infiniteRepeatable(
            animation = tween(durationMillis = 60_000, easing = LinearEasing),
            repeatMode = AnimRepeatMode.Restart
        ),
        label = "angle"
    )

    Box(modifier = modifier.background(Color(0xFF0A0A0E))) {
        if (enabled && backdrop != null) {
            Crossfade(
                targetState = token to backdrop,
                animationSpec = tween(durationMillis = 700),
                label = "backdropCrossfade"
            ) { (_, bmp) ->
                val img = remember(bmp) { bmp.asImageBitmap() }
                Box(modifier = Modifier.fillMaxSize()) {
                    Image(
                        bitmap = img,
                        contentDescription = null,
                        contentScale = ContentScale.Crop,
                        modifier = Modifier
                            .fillMaxSize()
                            .graphicsLayer {
                                scaleX = 1.65f
                                scaleY = 1.65f
                                rotationZ = angle
                            }
                    )
                    Image(
                        bitmap = img,
                        contentDescription = null,
                        contentScale = ContentScale.Crop,
                        alpha = 0.55f,
                        modifier = Modifier
                            .fillMaxSize()
                            .graphicsLayer {
                                scaleX = 1.95f
                                scaleY = 1.95f
                                rotationZ = -angle * 1.4f + 45f
                            }
                    )
                }
            }
        } else {
            Box(
                modifier = Modifier
                    .fillMaxSize()
                    .background(
                        Brush.linearGradient(
                            colors = listOf(Color(0xFF282438), Color(0xFF0E0E14))
                        )
                    )
            )
        }
        Box(
            modifier = Modifier
                .fillMaxSize()
                .background(
                    Brush.verticalGradient(
                        colors = listOf(
                            Color.Black.copy(alpha = 0.16f),
                            Color.Black.copy(alpha = 0.34f),
                            Color.Black.copy(alpha = 0.62f)
                        )
                    )
                )
        )
    }
}

@Composable
fun NowPlayingScreen(
    vm: PlayerViewModel,
    onOpenQueue: () -> Unit = {},
    onOpenEq: () -> Unit = {}
) {
    val isPlaying by vm.isPlaying.collectAsState()
    val title by vm.title.collectAsState()
    val artist by vm.artist.collectAsState()
    val cover by vm.coverBitmap.collectAsState()
    val showCover by vm.showCoverArt.collectAsState()
    val showSpectrum by vm.spectrumRing.collectAsState()
    val coverZoom by vm.coverZoomOnPlay.collectAsState()
    val formatBadge by vm.audioFormatBadge.collectAsState()

    var inlineLyrics by remember { mutableStateOf(false) }

    Column(
        modifier = Modifier.fillMaxSize(),
        horizontalAlignment = Alignment.CenterHorizontally
    ) {
        // Phan tren: Anh bia tran vien + fade vao nen ambient HOAC Loi bai hat inline (nhu anh 2 & 3)
        Box(
            modifier = Modifier
                .fillMaxWidth()
                .weight(1f)
        ) {
            Crossfade(
                targetState = inlineLyrics,
                animationSpec = tween(durationMillis = 260),
                label = "topStageMode"
            ) { showLyricsMode ->
                if (showLyricsMode) {
                    InlineLyricsStage(vm = vm, modifier = Modifier.fillMaxSize())
                } else {
                    ArtworkStage(
                        cover = cover,
                        showCover = showCover,
                        showSpectrum = showSpectrum,
                        coverZoom = coverZoom,
                        isPlaying = isPlaying,
                        vm = vm,
                        modifier = Modifier.fillMaxSize()
                    )
                }
            }
        }

        // Phan thong tin bai hat (canh trai, dam net nhu anh 2 & 3) + thanh tua + cum nut pill lon
        Column(
            modifier = Modifier
                .fillMaxWidth()
                .padding(horizontal = 24.dp)
                .padding(top = 6.dp, bottom = 10.dp),
            verticalArrangement = Arrangement.spacedBy(14.dp)
        ) {
            Row(
                modifier = Modifier.fillMaxWidth(),
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.spacedBy(10.dp)
            ) {
                Column(
                    modifier = Modifier.weight(1f),
                    horizontalAlignment = Alignment.Start,
                    verticalArrangement = Arrangement.spacedBy(3.dp)
                ) {
                    Text(
                        text = title,
                        color = Color.White,
                        fontSize = 23.sp,
                        fontWeight = FontWeight.ExtraBold,
                        maxLines = 1,
                        overflow = TextOverflow.Ellipsis
                    )
                    Text(
                        text = artist,
                        color = Color.White.copy(alpha = 0.72f),
                        fontSize = 16.sp,
                        fontWeight = FontWeight.Medium,
                        maxLines = 1,
                        overflow = TextOverflow.Ellipsis
                    )
                }
                Box(
                    modifier = Modifier
                        .size(34.dp)
                        .clip(CircleShape)
                        .background(LocalFMusicTheme.current.accent.copy(alpha = 0.24f))
                        .clickable { vm.setAnalyzerOpen(true) },
                    contentAlignment = Alignment.Center
                ) {
                    Text(
                        text = "•••",
                        color = LocalFMusicTheme.current.accent,
                        fontSize = 12.sp,
                        fontWeight = FontWeight.ExtraBold
                    )
                }
            }

            PlayerProgressSection(vm = vm, formatBadge = formatBadge)

            PlayerControlsRow(
                vm = vm,
                isPlaying = isPlaying,
                inlineLyrics = inlineLyrics,
                onToggleLyrics = { inlineLyrics = !inlineLyrics },
                onOpenQueue = onOpenQueue,
                onOpenEq = onOpenEq
            )
        }
    }

    val analyzerOpen by vm.analyzerOpen.collectAsState()
    if (analyzerOpen) {
        AudioAnalyzerDialog(vm = vm, onDismiss = { vm.setAnalyzerOpen(false) })
    }
}

@Composable
private fun AudioAnalyzerDialog(vm: PlayerViewModel, onDismiss: () -> Unit) {
    val theme = LocalFMusicTheme.current
    val maxFreqPref by vm.analyzerMaxFreq.collectAsState()
    val sampleRate by vm.sampleRate.collectAsState()
    val bandCount by vm.analyzerBandCount.collectAsState()
    val fixedBands by vm.fixedBands.collectAsState()
    val scopeSamples by vm.scopeSamples.collectAsState()
    val spectro by vm.spectrogram.collectAsState()
    var mode by remember { mutableStateOf(0) } // 0=Spectrum, 1=Spectrogram, 2=Scope
    val effectiveMax = if (maxFreqPref > 20000f && sampleRate >= 96000) 48000 else 20000

    androidx.compose.ui.window.Dialog(onDismissRequest = onDismiss) {
        Column(
            modifier = Modifier
                .fillMaxWidth()
                .height(420.dp)
                .clip(RoundedCornerShape(22.dp))
                .background(Color(0xFF14161D))
                .padding(16.dp),
            verticalArrangement = Arrangement.spacedBy(12.dp)
        ) {
            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.SpaceBetween,
                verticalAlignment = Alignment.CenterVertically
            ) {
                Text("Phân tích âm thanh", color = Color.White, fontSize = 17.sp, fontWeight = FontWeight.Bold)
                Text(
                    "Đóng",
                    color = theme.accent,
                    fontSize = 14.sp,
                    fontWeight = FontWeight.Bold,
                    modifier = Modifier.clickable { onDismiss() }
                )
            }

            Row(horizontalArrangement = Arrangement.spacedBy(6.dp), modifier = Modifier.fillMaxWidth()) {
                listOf("Spectrum", "Spectrogram", "Scope").forEachIndexed { idx, label ->
                    Box(
                        modifier = Modifier
                            .weight(1f)
                            .clip(RoundedCornerShape(10.dp))
                            .background(if (mode == idx) theme.accent else Color.White.copy(alpha = 0.12f))
                            .clickable { mode = idx }
                            .padding(vertical = 7.dp),
                        contentAlignment = Alignment.Center
                    ) {
                        Text(label, color = Color.White, fontSize = 12.sp, fontWeight = FontWeight.SemiBold)
                    }
                }
            }

            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.SpaceBetween,
                verticalAlignment = Alignment.CenterVertically
            ) {
                Text("Dải: 20 Hz - ${if (effectiveMax >= 48000) "48 kHz" else "20 kHz"}", color = Color.White.copy(alpha = 0.72f), fontSize = 12.sp)
                Row(horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                    if (mode == 0) {
                        Text(
                            "${bandCount} dải",
                            color = Color.White,
                            fontSize = 11.sp,
                            fontWeight = FontWeight.Bold,
                            modifier = Modifier
                                .clip(CircleShape)
                                .background(theme.accent.copy(alpha = 0.3f))
                                .clickable { vm.toggleAnalyzerBandCount() }
                                .padding(horizontal = 10.dp, vertical = 4.dp)
                        )
                    }
                    Text(
                        if (maxFreqPref > 20000f) "48 kHz" else "20 kHz",
                        color = Color.White,
                        fontSize = 11.sp,
                        fontWeight = FontWeight.Bold,
                        modifier = Modifier
                            .clip(CircleShape)
                            .background(if (maxFreqPref > 20000f) theme.accent else Color.White.copy(alpha = 0.16f))
                            .clickable { vm.toggleAnalyzerMaxFreq() }
                            .padding(horizontal = 10.dp, vertical = 4.dp)
                    )
                }
            }

            Canvas(
                modifier = Modifier
                    .fillMaxWidth()
                    .weight(1f)
                    .clip(RoundedCornerShape(16.dp))
                    .background(Color.Black.copy(alpha = 0.85f))
                    .padding(10.dp)
            ) {
                when (mode) {
                    0 -> {
                        val cnt = fixedBands.size.coerceAtLeast(1)
                        val step = size.width / cnt
                        val barW = (step - 4f).coerceAtLeast(4f)
                        for (i in 0 until cnt) {
                            val v = fixedBands[i].coerceIn(0f, 1f)
                            val h = (v * size.height).coerceAtLeast(4f)
                            drawRoundRect(
                                color = theme.accent,
                                topLeft = Offset(i * step + 2f, size.height - h),
                                size = androidx.compose.ui.geometry.Size(barW, h),
                                cornerRadius = androidx.compose.ui.geometry.CornerRadius(4f, 4f)
                            )
                        }
                    }
                    1 -> {
                        if (spectro.isNotEmpty()) {
                            val cols = spectro.size
                            val bins = spectro[0].size.coerceAtLeast(1)
                            val colW = size.width / 72f.coerceAtLeast(cols.toFloat())
                            val rowH = size.height / bins
                            for (xIdx in spectro.indices) {
                                val col = spectro[xIdx]
                                for (bIdx in col.indices) {
                                    val v = col[bIdx].coerceIn(0f, 1f)
                                    if (v > 0.02f) {
                                        val hue = ((0.68f - v * 0.65f).coerceAtLeast(0f)) * 360f
                                        drawRect(
                                            color = Color.hsv(hue, 0.9f, 0.25f + v * 0.75f),
                                            topLeft = Offset(xIdx * colW, size.height - (bIdx + 1) * rowH),
                                            size = androidx.compose.ui.geometry.Size(colW + 1f, rowH + 1f)
                                        )
                                    }
                                }
                            }
                        }
                    }
                    else -> {
                        val midY = size.height / 2f
                        drawLine(Color.White.copy(alpha = 0.2f), Offset(0f, midY), Offset(size.width, midY), strokeWidth = 1.5f)
                        if (scopeSamples.size > 1) {
                            val path = androidx.compose.ui.graphics.Path()
                            for (i in scopeSamples.indices) {
                                val x = i.toFloat() / (scopeSamples.size - 1) * size.width
                                val y = midY - scopeSamples[i].coerceIn(-1f, 1f) * (size.height * 0.42f)
                                if (i == 0) path.moveTo(x, y) else path.lineTo(x, y)
                            }
                            drawPath(path, color = theme.accent, style = androidx.compose.ui.graphics.drawscope.Stroke(width = 3f, cap = StrokeCap.Round))
                        }
                    }
                }
            }
        }
    }
}

@Composable
private fun InlineLyricsStage(vm: PlayerViewModel, modifier: Modifier = Modifier) {
    val lyrics by vm.lyrics.collectAsState()
    val synced by vm.lyricsSynced.collectAsState()
    val currentLyric by vm.currentLyric.collectAsState()
    val lyricOffsetMs by vm.lyricOffsetMs.collectAsState()
    val showTranslit by vm.showTranslit.collectAsState()
    val listState = rememberLazyListState()

    LaunchedEffect(currentLyric, synced) {
        if (synced && currentLyric in lyrics.indices) {
            listState.animateScrollToItem(index = currentLyric, scrollOffset = -180)
        }
    }

    Box(modifier = modifier) {
        if (lyrics.isEmpty()) {
            Box(modifier = Modifier.fillMaxSize().padding(32.dp), contentAlignment = Alignment.Center) {
                Text(
                    text = "Không có lời bài hát",
                    color = Color.White.copy(alpha = 0.65f),
                    fontSize = 17.sp,
                    fontWeight = FontWeight.Bold
                )
            }
        } else {
            LazyColumn(
                state = listState,
                modifier = Modifier.fillMaxSize(),
                contentPadding = PaddingValues(horizontal = 24.dp, vertical = 32.dp),
                verticalArrangement = Arrangement.spacedBy(18.dp)
            ) {
                itemsIndexed(lyrics, key = { _, line -> line.id }) { idx, line ->
                    val isCurrent = idx == currentLyric
                    val alpha by animateFloatAsState(
                        targetValue = if (!synced || isCurrent) 1.0f else 0.36f,
                        animationSpec = tween(260),
                        label = "inlineLyricAlpha"
                    )
                    Column(
                        modifier = Modifier
                            .fillMaxWidth()
                            .alpha(alpha)
                            .clickable(
                                interactionSource = remember { MutableInteractionSource() },
                                indication = null,
                                enabled = synced && line.time >= 0.0
                            ) {
                                vm.seek(maxOf(0.0, line.time - lyricOffsetMs / 1000.0))
                            },
                        verticalArrangement = Arrangement.spacedBy(4.dp)
                    ) {
                        Text(
                            text = line.text.ifBlank { "♪" },
                            color = Color.White,
                            fontSize = if (isCurrent || !synced) 25.sp else 22.sp,
                            lineHeight = 31.sp,
                            fontWeight = if (isCurrent || !synced) FontWeight.ExtraBold else FontWeight.Bold
                        )
                        if (showTranslit && line.translit.isNotBlank()) {
                            Text(
                                text = line.translit,
                                color = Color.White.copy(alpha = if (isCurrent) 0.88f else 0.72f),
                                fontSize = 14.5.sp,
                                lineHeight = 19.sp,
                                fontWeight = FontWeight.Bold
                            )
                        }
                    }
                }
            }
        }

        // Nut [文A] bat/tat phien am o goc duoi ben trai vung loi giong anh 3
        Box(
            modifier = Modifier
                .align(Alignment.BottomStart)
                .padding(start = 24.dp, bottom = 10.dp)
                .clip(CircleShape)
                .background(if (showTranslit) Color.White else Color.White.copy(alpha = 0.22f))
                .clickable { vm.setShowTranslit(!showTranslit) }
                .padding(horizontal = 12.dp, vertical = 7.dp)
        ) {
            Text(
                text = "文A",
                color = if (showTranslit) Color.Black else Color.White,
                fontSize = 13.sp,
                fontWeight = FontWeight.Bold
            )
        }
    }
}

@Composable
private fun ArtworkStage(
    cover: Bitmap?,
    showCover: Boolean,
    showSpectrum: Boolean,
    coverZoom: Boolean,
    isPlaying: Boolean,
    vm: PlayerViewModel,
    modifier: Modifier = Modifier
) {
    val targetZoom = if (coverZoom) (if (isPlaying) 1.0f else 0.88f) else 1.0f
    val playScale by animateFloatAsState(
        targetValue = targetZoom,
        animationSpec = spring(dampingRatio = 0.76f, stiffness = Spring.StiffnessMediumLow),
        label = "playScale"
    )
    val bassState = vm.bass.collectAsState()

    BoxWithConstraints(
        modifier = modifier,
        contentAlignment = Alignment.Center
    ) {
        val full = min(maxWidth, maxHeight)
        val artDp = if (showSpectrum) full * 0.78f else maxWidth
        val cornerDp = if (showSpectrum) (artDp * 0.10f) else 0.dp

        Box(
            modifier = Modifier
                .fillMaxSize()
                .graphicsLayer {
                    val pulse = 1f + 0.018f * bassState.value
                    val s = playScale * pulse
                    scaleX = s
                    scaleY = s
                },
            contentAlignment = Alignment.Center
        ) {
            if (showCover) {
                if (showSpectrum) {
                    val img = remember(cover) { cover?.asImageBitmap() }
                    Box(
                        modifier = Modifier
                            .size(artDp)
                            .clip(RoundedCornerShape(cornerDp))
                            .border(0.75.dp, Color.White.copy(alpha = 0.16f), RoundedCornerShape(cornerDp)),
                        contentAlignment = Alignment.Center
                    ) {
                        if (img != null) {
                            Image(
                                bitmap = img,
                                contentDescription = null,
                                contentScale = ContentScale.Crop,
                                modifier = Modifier.fillMaxSize()
                            )
                        } else {
                            DefaultCoverPlaceholder()
                        }
                    }
                } else {
                    // Phong cach anh 2: anh bia tran man hinh phia tren, hoa dan vao nen ambient phia duoi
                    val img = remember(cover) { cover?.asImageBitmap() }
                    Box(modifier = Modifier.fillMaxSize()) {
                        if (img != null) {
                            Image(
                                bitmap = img,
                                contentDescription = null,
                                contentScale = ContentScale.Crop,
                                modifier = Modifier.fillMaxSize()
                            )
                        } else {
                            DefaultCoverPlaceholder()
                        }
                        Box(
                            modifier = Modifier
                                .fillMaxWidth()
                                .height(110.dp)
                                .align(Alignment.BottomCenter)
                                .background(
                                    Brush.verticalGradient(
                                        colors = listOf(Color.Transparent, Color.Black.copy(alpha = 0.55f))
                                    )
                                )
                        )
                    }
                }
            } else if (showSpectrum) {
                Box(
                    modifier = Modifier
                        .size(artDp)
                        .clip(RoundedCornerShape(cornerDp))
                        .background(Color.White.copy(alpha = 0.06f))
                        .border(0.75.dp, Color.White.copy(alpha = 0.18f), RoundedCornerShape(cornerDp))
                )
            }

            if (showSpectrum) {
                SpectrumRingCanvas(
                    vm = vm,
                    modifier = Modifier.size(full)
                )
            }
        }
    }
}

@Composable
private fun DefaultCoverPlaceholder() {
    Box(
        modifier = Modifier
            .fillMaxSize()
            .background(Brush.linearGradient(colors = listOf(Color(0xFF444460), Color(0xFF181822)))),
        contentAlignment = Alignment.Center
    ) {
        MusicNoteIcon(tint = Color.White.copy(alpha = 0.45f), size = 96.dp)
    }
}

@Composable
private fun SpectrumRingCanvas(vm: PlayerViewModel, modifier: Modifier = Modifier) {
    val bandsState = vm.bands.collectAsState()
    Canvas(modifier = modifier) {
        val bands = bandsState.value
        val n = 96
        val minDim = minOf(size.width, size.height)
        val artSide = minDim * 0.78f
        val gap = artSide * 0.028f
        val ringSide = artSide + gap * 2f
        val r = (artSide * 0.10f + gap).coerceAtMost(ringSide / 2f)
        val left = (size.width - ringSide) / 2f
        val top = (size.height - ringSide) / 2f
        val rect = Rect(left, top, left + ringSide, top + ringSide)

        val straightW = ringSide - 2f * r
        val straightH = ringSide - 2f * r
        val perim = 2f * straightW + 2f * straightH + 2f * PI.toFloat() * r
        val maxLen = artSide * 0.105f
        val bw = (perim / n * 0.52f).coerceAtLeast(2.2f)

        for (k in 0 until n) {
            val f = (k + 0.5f) / n
            val g = abs(f - 0.5f) * 2f
            val idxF = g * (bands.size - 1)
            val i0 = idxF.toInt().coerceIn(0, bands.size - 1)
            val i1 = (i0 + 1).coerceAtMost(bands.size - 1)
            val v = (bands[i0] * (1f - (idxF - i0)) + bands[i1] * (idxF - i0)).coerceIn(0f, 1f)
            val len = 3f + v.pow(1.2f) * maxLen
            val (pt, norm) = perimeterPoint(rect, r, perim * f)
            val end = Offset(pt.x + norm.x * len, pt.y + norm.y * len)
            if (v > 0.04f) {
                drawLine(Color.White.copy(alpha = 0.14f * v), pt, end, strokeWidth = bw * 2.2f, cap = StrokeCap.Round)
            }
            drawLine(Color.White.copy(alpha = 0.28f + 0.65f * v), pt, end, strokeWidth = bw, cap = StrokeCap.Round)
        }
    }
}

private fun perimeterPoint(rect: Rect, r: Float, sIn: Float): Pair<Offset, Offset> {
    val w = (rect.width - 2f * r).coerceAtLeast(0f)
    val h = (rect.height - 2f * r).coerceAtLeast(0f)
    val arc = (PI.toFloat() / 2f) * r
    val total = 2f * w + 2f * h + 4f * arc
    var d = ((sIn % total) + total) % total

    if (d < w / 2f) return Offset(rect.center.x + d, rect.top) to Offset(0f, -1f)
    d -= w / 2f
    if (d < arc) {
        val a = -PI.toFloat() / 2f + d / r
        val c = cos(a); val s = sin(a)
        return Offset(rect.right - r + c * r, rect.top + r + s * r) to Offset(c, s)
    }
    d -= arc
    if (d < h) return Offset(rect.right, rect.top + r + d) to Offset(1f, 0f)
    d -= h
    if (d < arc) {
        val a = d / r
        val c = cos(a); val s = sin(a)
        return Offset(rect.right - r + c * r, rect.bottom - r + s * r) to Offset(c, s)
    }
    d -= arc
    if (d < w) return Offset(rect.right - r - d, rect.bottom) to Offset(0f, 1f)
    d -= w
    if (d < arc) {
        val a = PI.toFloat() / 2f + d / r
        val c = cos(a); val s = sin(a)
        return Offset(rect.left + r + c * r, rect.bottom - r + s * r) to Offset(c, s)
    }
    d -= arc
    if (d < h) return Offset(rect.left, rect.bottom - r - d) to Offset(-1f, 0f)
    d -= h
    if (d < arc) {
        val a = PI.toFloat() + d / r
        val c = cos(a); val s = sin(a)
        return Offset(rect.left + r + c * r, rect.top + r + s * r) to Offset(c, s)
    }
    d -= arc
    return Offset(rect.left + r + d, rect.top) to Offset(0f, -1f)
}

@Composable
private fun PlayerProgressSection(
    vm: PlayerViewModel,
    formatBadge: String
) {
    val position by vm.position.collectAsState()
    val duration by vm.duration.collectAsState()

    var dragging by remember { mutableStateOf(false) }
    var dragFrac by remember { mutableStateOf(0f) }

    val shownPos = if (dragging) dragFrac * duration else position
    val frac = if (duration > 0) (shownPos / duration).toFloat().coerceIn(0f, 1f) else 0f

    Column(modifier = Modifier.fillMaxWidth()) {
        Box(
            modifier = Modifier
                .fillMaxWidth()
                .height(28.dp)
                .pointerInput(duration) {
                    if (duration <= 0) return@pointerInput
                    awaitEachGesture {
                        val down = awaitFirstDown(requireUnconsumed = false)
                        dragging = true
                        dragFrac = (down.position.x / size.width.toFloat()).coerceIn(0f, 1f)
                        while (true) {
                            val event = awaitPointerEvent()
                            val change = event.changes.firstOrNull { it.id == down.id } ?: break
                            if (!change.pressed) {
                                vm.seek(dragFrac * duration)
                                dragging = false
                                break
                            }
                            dragFrac = (change.position.x / size.width.toFloat()).coerceIn(0f, 1f)
                            change.consume()
                        }
                    }
                },
            contentAlignment = Alignment.Center
        ) {
            Canvas(modifier = Modifier.fillMaxWidth().height(20.dp)) {
                val cy = size.height / 2f
                val trackH = if (dragging) 5.dp.toPx() else 3.5.dp.toPx()
                val fillW = (size.width * frac).coerceIn(0f, size.width)
                drawLine(
                    color = Color.White.copy(alpha = 0.25f),
                    start = Offset(0f, cy),
                    end = Offset(size.width, cy),
                    strokeWidth = trackH,
                    cap = StrokeCap.Round
                )
                drawLine(
                    color = Color.White.copy(alpha = 0.92f),
                    start = Offset(0f, cy),
                    end = Offset(fillW, cy),
                    strokeWidth = trackH,
                    cap = StrokeCap.Round
                )
                // Thanh doc nho tai vi tri tua giong anh 2 & 3
                val thumbH = if (dragging) 18.dp.toPx() else 14.dp.toPx()
                drawLine(
                    color = Color.White,
                    start = Offset(fillW, cy - thumbH / 2f),
                    end = Offset(fillW, cy + thumbH / 2f),
                    strokeWidth = 3.2.dp.toPx(),
                    cap = StrokeCap.Round
                )
            }
        }

        Row(
            modifier = Modifier.fillMaxWidth(),
            horizontalArrangement = Arrangement.SpaceBetween,
            verticalAlignment = Alignment.CenterVertically
        ) {
            Text(
                text = formatTime(shownPos),
                color = Color.White.copy(alpha = 0.72f),
                style = TextStyle(fontSize = 12.sp, fontWeight = FontWeight.Medium, fontFeatureSettings = "tnum")
            )
            if (formatBadge.isNotBlank()) {
                Box(
                    modifier = Modifier
                        .clip(CircleShape)
                        .background(Color.White.copy(alpha = 0.14f))
                        .padding(horizontal = 10.dp, vertical = 4.dp)
                ) {
                    Text(
                        text = formatBadge,
                        color = Color.White.copy(alpha = 0.88f),
                        fontSize = 11.sp,
                        fontWeight = FontWeight.SemiBold,
                        maxLines = 1
                    )
                }
            }
            Text(
                text = if (duration > 0) formatTime(duration) else "-:--",
                color = Color.White.copy(alpha = 0.72f),
                style = TextStyle(fontSize = 12.sp, fontWeight = FontWeight.Medium, fontFeatureSettings = "tnum")
            )
        }
    }
}

@Composable
private fun PlayerControlsRow(
    vm: PlayerViewModel,
    isPlaying: Boolean,
    inlineLyrics: Boolean,
    onToggleLyrics: () -> Unit,
    onOpenQueue: () -> Unit,
    onOpenEq: () -> Unit
) {
    val shuffle by vm.shuffle.collectAsState()
    val repeatMode by vm.repeatMode.collectAsState()

    Column(verticalArrangement = Arrangement.spacedBy(12.dp)) {
        // Hang nut pill lon Prev / Play-Pause / Next giong anh 2 & 3
        Row(
            modifier = Modifier.fillMaxWidth(),
            horizontalArrangement = Arrangement.spacedBy(12.dp),
            verticalAlignment = Alignment.CenterVertically
        ) {
            Box(
                modifier = Modifier
                    .weight(1f)
                    .height(60.dp)
                    .clip(CircleShape)
                    .background(Color.White.copy(alpha = 0.18f))
                    .clickable { vm.previous() },
                contentAlignment = Alignment.Center
            ) {
                BackwardIcon(tint = Color.White, size = 24.dp)
            }

            Box(
                modifier = Modifier
                    .weight(1.45f)
                    .height(64.dp)
                    .clip(CircleShape)
                    .background(Color.White.copy(alpha = 0.92f))
                    .clickable { vm.togglePlay() },
                contentAlignment = Alignment.Center
            ) {
                if (isPlaying) {
                    PauseIcon(tint = Color(0xFF1A1622), size = 28.dp)
                } else {
                    PlayIcon(tint = Color(0xFF1A1622), size = 28.dp)
                }
            }

            Box(
                modifier = Modifier
                    .weight(1f)
                    .height(60.dp)
                    .clip(CircleShape)
                    .background(Color.White.copy(alpha = 0.18f))
                    .clickable { vm.next(false) },
                contentAlignment = Alignment.Center
            ) {
                ForwardIcon(tint = Color.White, size = 24.dp)
            }
        }

        // Hang tien ich duoi: [Lyrics inline]  [Shuffle | Repeat]  [EQ]
        Row(
            modifier = Modifier.fillMaxWidth(),
            horizontalArrangement = Arrangement.SpaceBetween,
            verticalAlignment = Alignment.CenterVertically
        ) {
            Box(
                modifier = Modifier
                    .size(44.dp)
                    .clip(CircleShape)
                    .background(if (inlineLyrics) Color.White else Color.White.copy(alpha = 0.16f))
                    .clickable(onClick = onToggleLyrics),
                contentAlignment = Alignment.Center
            ) {
                QuoteBubbleIcon(tint = if (inlineLyrics) Color.Black else Color.White, size = 19.dp)
            }

            Row(
                modifier = Modifier
                    .clip(CircleShape)
                    .background(Color.White.copy(alpha = 0.14f))
                    .padding(horizontal = 6.dp, vertical = 4.dp),
                horizontalArrangement = Arrangement.spacedBy(4.dp),
                verticalAlignment = Alignment.CenterVertically
            ) {
                Box(
                    modifier = Modifier
                        .size(width = 44.dp, height = 36.dp)
                        .clip(CircleShape)
                        .background(if (shuffle) Color.White.copy(alpha = 0.25f) else Color.Transparent)
                        .clickable { vm.toggleShuffle() },
                    contentAlignment = Alignment.Center
                ) {
                    ShuffleIcon(tint = if (shuffle) Color.White else Color.White.copy(alpha = 0.65f), size = 19.dp)
                }
                Box(
                    modifier = Modifier
                        .size(width = 44.dp, height = 36.dp)
                        .clip(CircleShape)
                        .background(if (repeatMode != RepeatMode.OFF) Color.White.copy(alpha = 0.25f) else Color.Transparent)
                        .clickable { vm.cycleRepeat() },
                    contentAlignment = Alignment.Center
                ) {
                    RepeatIcon(
                        one = repeatMode == RepeatMode.ONE,
                        tint = if (repeatMode != RepeatMode.OFF) Color.White else Color.White.copy(alpha = 0.65f),
                        size = 19.dp
                    )
                }
            }

            Box(
                modifier = Modifier
                    .size(44.dp)
                    .clip(CircleShape)
                    .background(Color.White.copy(alpha = 0.16f))
                    .clickable(onClick = onOpenEq),
                contentAlignment = Alignment.Center
            ) {
                SlidersIcon(tint = Color.White, size = 19.dp)
            }
        }
    }
}

fun formatTime(sec: Double): String {
    if (!sec.isFinite() || sec < 0) return "0:00"
    val t = sec.roundToInt()
    return "${t / 60}:${(t % 60).toString().padStart(2, '0')}"
}
