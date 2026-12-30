package com.fmusic.ui

import android.webkit.CookieManager
import android.webkit.WebView
import android.webkit.WebViewClient
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.ui.viewinterop.AndroidView
import androidx.compose.ui.window.Dialog
import androidx.compose.animation.animateColorAsState
import androidx.compose.animation.core.tween
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.DropdownMenu
import androidx.compose.material3.DropdownMenuItem
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.OutlinedTextField
import androidx.compose.material3.Slider
import androidx.compose.material3.SliderDefaults
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.fmusic.PlayerViewModel
import kotlin.math.roundToInt

@Composable
fun SettingsScreen(vm: PlayerViewModel) {
    val ambient by vm.ambientBackground.collectAsState()
    val showCover by vm.showCoverArt.collectAsState()
    val spectrum by vm.spectrumRing.collectAsState()
    val coverZoom by vm.coverZoomOnPlay.collectAsState()
    val showTranslit by vm.showTranslit.collectAsState()
    val lyricOffsetMs by vm.lyricOffsetMs.collectAsState()
    val extensions by vm.extensions.collectAsState()
    val extStatus by vm.extStatus.collectAsState()
    val lightMode by vm.lightMode.collectAsState()
    val accentPalette by vm.accentPalette.collectAsState()
    val autoCoverColor by vm.autoCoverColor.collectAsState()
    val resumeOnLaunch by vm.resumeOnLaunch.collectAsState()
    val extSearchEnabled by vm.extSearchEnabled.collectAsState()
    val ytDirectEnabled by vm.ytMusicDirectEnabled.collectAsState()
    val hasYtAuth by vm.hasYouTubeAuth.collectAsState()
    val theme = LocalFMusicTheme.current

    var showAddMenu by remember { mutableStateOf(false) }
    var showGitHubDialog by remember { mutableStateOf(false) }
    var showYtAuthDialog by remember { mutableStateOf(false) }
    var repoInput by remember { mutableStateOf("") }

    val extFileLauncher = rememberLauncherForActivityResult(
        contract = ActivityResultContracts.OpenDocument()
    ) { uri ->
        if (uri != null) vm.importExtensionUri(uri)
    }

    Column(
        modifier = Modifier
            .fillMaxSize()
            .verticalScroll(rememberScrollState())
            .navigationBarsPadding()
            .padding(horizontal = 20.dp)
            .padding(top = 6.dp, bottom = 200.dp),
        verticalArrangement = Arrangement.spacedBy(14.dp)
    ) {
        Text(
            text = "Cài đặt",
            color = theme.textPrimary,
            fontSize = 24.sp,
            fontWeight = FontWeight.Bold
        )

        // Card 0: Giao dien, phoi mau, phat tiep & tim kiem
        GlassCard {
            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.SpaceBetween,
                verticalAlignment = Alignment.CenterVertically
            ) {
                Text("Giao diện sáng", color = theme.textPrimary, fontSize = 15.sp)
                IosSwitch(checked = lightMode, onCheckedChange = { vm.setLightMode(it) })
            }

            HorizontalDivider(color = theme.border.copy(alpha = 0.14f), thickness = 0.5.dp)

            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.SpaceBetween,
                verticalAlignment = Alignment.CenterVertically
            ) {
                Text("Màu tự động theo ảnh bìa", color = theme.textPrimary, fontSize = 15.sp)
                IosSwitch(checked = autoCoverColor, onCheckedChange = { vm.setAutoCoverColor(it) })
            }

            HorizontalDivider(color = theme.border.copy(alpha = 0.14f), thickness = 0.5.dp)

            Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                Text("Phối màu giao diện", color = theme.textPrimary, fontSize = 15.sp)
                FMusicPalettes.chunked(5).forEachIndexed { rowIdx, rowColors ->
                    Row(horizontalArrangement = Arrangement.spacedBy(12.dp)) {
                        rowColors.forEachIndexed { colIdx, col ->
                            val idx = rowIdx * 5 + colIdx
                            Box(
                                modifier = Modifier
                                    .size(28.dp)
                                    .clip(CircleShape)
                                    .background(col)
                                    .clickable { vm.setAccentPalette(idx) },
                                contentAlignment = Alignment.Center
                            ) {
                                if (accentPalette == idx) {
                                    Box(
                                        modifier = Modifier
                                            .size(10.dp)
                                            .clip(CircleShape)
                                            .background(Color.White)
                                    )
                                }
                            }
                        }
                    }
                }
            }

            HorizontalDivider(color = theme.border.copy(alpha = 0.14f), thickness = 0.5.dp)

            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.SpaceBetween,
                verticalAlignment = Alignment.CenterVertically
            ) {
                Text("Phát tiếp từ lúc đóng app", color = theme.textPrimary, fontSize = 15.sp)
                IosSwitch(checked = resumeOnLaunch, onCheckedChange = { vm.setResumeOnLaunch(it) })
            }

            HorizontalDivider(color = theme.border.copy(alpha = 0.14f), thickness = 0.5.dp)

            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.SpaceBetween,
                verticalAlignment = Alignment.CenterVertically
            ) {
                Text("Nghe trực tiếp YouTube Music (kbps cao nhất)", color = theme.textPrimary, fontSize = 14.sp, modifier = Modifier.weight(1f))
                IosSwitch(checked = ytDirectEnabled, onCheckedChange = { vm.setYtMusicDirectEnabled(it) })
            }

            HorizontalDivider(color = theme.border.copy(alpha = 0.14f), thickness = 0.5.dp)

            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.SpaceBetween,
                verticalAlignment = Alignment.CenterVertically
            ) {
                Column(modifier = Modifier.weight(1f)) {
                    Text("Xác thực YouTube Music", color = theme.textPrimary, fontSize = 15.sp)
                    Text(
                        if (hasYtAuth) "Đã lưu phiên xác thực" else "Xác minh không phải bot / đăng nhập",
                        color = theme.textSecondary,
                        fontSize = 12.sp
                    )
                }
                Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                    if (hasYtAuth) {
                        Text(
                            "Xoá",
                            color = IosRed,
                            fontSize = 13.sp,
                            fontWeight = FontWeight.SemiBold,
                            modifier = Modifier
                                .clip(CircleShape)
                                .clickable { vm.setYouTubeCookie("") }
                                .padding(horizontal = 8.dp, vertical = 6.dp)
                        )
                    }
                    Box(
                        modifier = Modifier
                            .clip(CircleShape)
                            .background(theme.accent.copy(alpha = 0.24f))
                            .clickable { showYtAuthDialog = true }
                            .padding(horizontal = 12.dp, vertical = 6.dp)
                    ) {
                        Text(
                            if (hasYtAuth) "Cập nhật" else "Xác thực",
                            color = theme.textPrimary,
                            fontSize = 13.sp,
                            fontWeight = FontWeight.Bold
                        )
                    }
                }
            }

            HorizontalDivider(color = theme.border.copy(alpha = 0.14f), thickness = 0.5.dp)

            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.SpaceBetween,
                verticalAlignment = Alignment.CenterVertically
            ) {
                Text("Tìm kiếm bằng Tiện ích (Extension)", color = theme.textPrimary, fontSize = 15.sp)
                IosSwitch(checked = extSearchEnabled, onCheckedChange = { vm.setExtSearchEnabled(it) })
            }
        }

        // Card 1: Hieu ung giao dien
        GlassCard {
            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.SpaceBetween,
                verticalAlignment = Alignment.CenterVertically
            ) {
                Text("Nền ambient động", color = Color.White, fontSize = 15.sp)
                IosSwitch(checked = ambient, onCheckedChange = { vm.setAmbientBackground(it) })
            }

            HorizontalDivider(color = Color.White.copy(alpha = 0.14f), thickness = 0.5.dp)

            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.SpaceBetween,
                verticalAlignment = Alignment.CenterVertically
            ) {
                Text("Hiển thị ảnh bìa bài hát", color = Color.White, fontSize = 15.sp)
                IosSwitch(checked = showCover, onCheckedChange = { vm.setShowCoverArt(it) })
            }

            HorizontalDivider(color = Color.White.copy(alpha = 0.14f), thickness = 0.5.dp)

            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.SpaceBetween,
                verticalAlignment = Alignment.CenterVertically
            ) {
                Text("Sóng âm (độc lập ảnh bìa)", color = Color.White, fontSize = 15.sp)
                IosSwitch(checked = spectrum, onCheckedChange = { vm.setSpectrumRing(it) })
            }

            HorizontalDivider(color = Color.White.copy(alpha = 0.14f), thickness = 0.5.dp)

            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.SpaceBetween,
                verticalAlignment = Alignment.CenterVertically
            ) {
                Text("Zoom ảnh bìa khi phát/dừng", color = Color.White, fontSize = 15.sp)
                IosSwitch(checked = coverZoom, onCheckedChange = { vm.setCoverZoomOnPlay(it) })
            }

            HorizontalDivider(color = Color.White.copy(alpha = 0.14f), thickness = 0.5.dp)

            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.SpaceBetween,
                verticalAlignment = Alignment.CenterVertically
            ) {
                Text("Phiên âm lời bài hát (không phải Latin)", color = Color.White, fontSize = 15.sp)
                IosSwitch(checked = showTranslit, onCheckedChange = { vm.setShowTranslit(it) })
            }
        }

        // Card 2: Thu muc Tien ich (Extensions) voi nut "+" bo tron o tren cung
        GlassCard {
            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.SpaceBetween,
                verticalAlignment = Alignment.CenterVertically
            ) {
                Text("Tiện ích", color = Color.White, fontSize = 16.sp, fontWeight = FontWeight.Bold)
                Box {
                    Box(
                        modifier = Modifier
                            .size(32.dp)
                            .clip(CircleShape)
                            .background(Color(0xFF34C759))
                            .clickable { showAddMenu = true },
                        contentAlignment = Alignment.Center
                    ) {
                        Text("+", color = Color.White, fontSize = 20.sp, fontWeight = FontWeight.Bold)
                    }
                    DropdownMenu(
                        expanded = showAddMenu,
                        onDismissRequest = { showAddMenu = false }
                    ) {
                        DropdownMenuItem(
                            text = { Text("Chọn tệp .spotiflac-ext / .sflx") },
                            onClick = {
                                showAddMenu = false
                                extFileLauncher.launch(arrayOf("*/*"))
                            }
                        )
                        DropdownMenuItem(
                            text = { Text("Import từ GitHub Repo") },
                            onClick = {
                                showAddMenu = false
                                showGitHubDialog = true
                            }
                        )
                    }
                }
            }

            if (extStatus.isNotBlank()) {
                Text(extStatus, color = Color(0xFFB4EBFF), fontSize = 12.sp)
            }

            if (extensions.isEmpty()) {
                Text(
                    text = "Chưa có tiện ích nào. Nhấn \"+\" để thêm từ tệp hoặc GitHub Repo.",
                    color = Color.White.copy(alpha = 0.6f),
                    fontSize = 13.sp
                )
            } else {
                extensions.forEach { ext ->
                    HorizontalDivider(color = Color.White.copy(alpha = 0.12f), thickness = 0.5.dp)
                    Row(
                        modifier = Modifier.fillMaxWidth(),
                        horizontalArrangement = Arrangement.SpaceBetween,
                        verticalAlignment = Alignment.CenterVertically
                    ) {
                        Column(modifier = Modifier.weight(1f).padding(end = 8.dp)) {
                            Text(
                                text = "${ext.displayName} v${ext.version}",
                                color = Color.White,
                                fontSize = 14.sp,
                                fontWeight = FontWeight.SemiBold,
                                maxLines = 1,
                                overflow = TextOverflow.Ellipsis
                            )
                            Text(
                                text = ext.description.ifBlank { ext.id },
                                color = Color.White.copy(alpha = 0.58f),
                                fontSize = 11.5.sp,
                                maxLines = 1,
                                overflow = TextOverflow.Ellipsis
                            )
                        }
                        Row(
                            horizontalArrangement = Arrangement.spacedBy(8.dp),
                            verticalAlignment = Alignment.CenterVertically
                        ) {
                            IosSwitch(
                                checked = ext.enabled,
                                onCheckedChange = { vm.toggleExtensionEnabled(ext.id, it) }
                            )
                            Text(
                                text = "Xoá",
                                color = IosRed,
                                fontSize = 12.sp,
                                modifier = Modifier
                                    .clip(RoundedCornerShape(8.dp))
                                    .background(Color.White.copy(alpha = 0.1f))
                                    .clickable { vm.removeExtension(ext.id) }
                                    .padding(horizontal = 8.dp, vertical = 4.dp)
                            )
                        }
                    }
                }
            }
        }

        // Card 3: Lech thoi gian loi
        GlassCard {
            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.SpaceBetween,
                verticalAlignment = Alignment.CenterVertically
            ) {
                Text("Lệch thời gian lời", color = Color.White, fontSize = 15.sp)
                val ms = lyricOffsetMs.roundToInt()
                Text(
                    text = "${if (ms > 0) "+" else ""}$ms ms",
                    color = Color.White.copy(alpha = 0.6f),
                    style = TextStyle(fontSize = 14.sp, fontFeatureSettings = "tnum")
                )
            }
            Slider(
                value = lyricOffsetMs,
                onValueChange = { raw ->
                    val snapped = ((raw / 50f).roundToInt() * 50f).coerceIn(-2000f, 2000f)
                    vm.setLyricOffsetMs(snapped)
                },
                valueRange = -2000f..2000f,
                colors = SliderDefaults.colors(
                    thumbColor = Color.White,
                    activeTrackColor = Color.White,
                    inactiveTrackColor = Color.White.copy(alpha = 0.25f)
                )
            )
            Text(
                text = "Dương: lời hiện sớm hơn · Âm: lời hiện muộn hơn",
                color = Color.White.copy(alpha = 0.5f),
                fontSize = 12.sp
            )
        }

        // Card 4: Xoa danh sach phat
        GlassCard {
            Text(
                text = "Xoá danh sách phát",
                color = IosRed,
                fontSize = 15.sp,
                fontWeight = FontWeight.Medium,
                modifier = Modifier
                    .fillMaxWidth()
                    .clickable(
                        interactionSource = remember { MutableInteractionSource() },
                        indication = null
                    ) { vm.clearPlaylist() }
                    .padding(vertical = 2.dp)
            )
        }

        // Card 5: Thong tin ung dung theo mau chuan
        GlassCard {
            Text(
                text = "Phiên bản: 1.5.0",
                color = theme.textPrimary,
                fontSize = 16.sp,
                fontWeight = FontWeight.Bold
            )
            Text(
                text = "Trình giải mã: ${vm.backendName}",
                color = theme.textPrimary.copy(alpha = 0.88f),
                fontSize = 14.sp,
                fontWeight = FontWeight.SemiBold
            )
            Text(
                text = "GitHub: https://github.com/HoanggTuann/FMusic\nMã nguồn mở đa nền tảng (Windows · Android · iOS)",
                color = theme.textSecondary,
                fontSize = 12.5.sp,
                lineHeight = 18.sp
            )
            Text(
                text = "Cập nhật v1.5.0: Giao diện Mornye tự động trích xuất màu theo ảnh bìa, đồ thị đường cong EQ, và sửa xác thực YouTube Music (SAPISIDHASH).",
                color = theme.textSecondary,
                fontSize = 12.5.sp,
                lineHeight = 18.sp
            )
        }
    }

    if (showGitHubDialog) {
        AlertDialog(
            onDismissRequest = { showGitHubDialog = false },
            title = { Text("Import từ GitHub") },
            text = {
                OutlinedTextField(
                    value = repoInput,
                    onValueChange = { repoInput = it },
                    placeholder = { Text("owner/repo hoặc URL registry.json") },
                    singleLine = true
                )
            },
            confirmButton = {
                TextButton(
                    onClick = {
                        if (repoInput.isNotBlank()) {
                            vm.importExtensionGitHub(repoInput)
                            repoInput = ""
                            showGitHubDialog = false
                        }
                    }
                ) { Text("Import") }
            },
            dismissButton = {
                TextButton(onClick = { showGitHubDialog = false }) { Text("Huỷ") }
            }
        )
    }

    if (showYtAuthDialog) {
        Dialog(onDismissRequest = { showYtAuthDialog = false }) {
            Column(
                modifier = Modifier
                    .fillMaxWidth()
                    .height(520.dp)
                    .clip(RoundedCornerShape(20.dp))
                    .background(Color(0xFF181A20))
                    .padding(12.dp),
                verticalArrangement = Arrangement.spacedBy(8.dp)
            ) {
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    horizontalArrangement = Arrangement.SpaceBetween,
                    verticalAlignment = Alignment.CenterVertically
                ) {
                    Text("Xác thực YouTube Music", color = Color.White, fontSize = 15.sp, fontWeight = FontWeight.Bold)
                    Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                        TextButton(onClick = { showYtAuthDialog = false }) { Text("Đóng") }
                        TextButton(onClick = {
                            val cm = CookieManager.getInstance()
                            cm.flush()
                            val ck = listOfNotNull(
                                cm.getCookie("https://music.youtube.com"),
                                cm.getCookie("https://www.youtube.com")
                            ).filter { it.isNotBlank() }.joinToString("; ")
                            if (ck.isNotBlank()) vm.setYouTubeCookie(ck)
                            showYtAuthDialog = false
                        }) { Text("Lưu phiên") }
                    }
                }
                AndroidView(
                    factory = { ctx ->
                        WebView(ctx).apply {
                            settings.javaScriptEnabled = true
                            settings.domStorageEnabled = true
                            settings.userAgentString = "Mozilla/5.0 (Linux; Android 14; Pixel 8) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/125.0.0.0 Mobile Safari/537.36"
                            CookieManager.getInstance().setAcceptCookie(true)
                            CookieManager.getInstance().setAcceptThirdPartyCookies(this, true)
                            webViewClient = WebViewClient()
                            loadUrl("https://music.youtube.com")
                        }
                    },
                    modifier = Modifier
                        .fillMaxWidth()
                        .weight(1f)
                        .clip(RoundedCornerShape(12.dp))
                )
            }
        }
    }
}

@Composable
fun GlassCard(content: @Composable ColumnScope.() -> Unit) {
    val shape = RoundedCornerShape(22.dp)
    Column(
        modifier = Modifier
            .fillMaxWidth()
            .iosGlass(shape, fillAlpha = 0.46f, borderAlpha = 0.14f)
            .padding(16.dp),
        verticalArrangement = Arrangement.spacedBy(12.dp),
        content = content
    )
}

@Composable
fun IosSegmentedSampleRate(
    selected: Int,
    onSelect: (Int) -> Unit
) {
    val options = listOf(44100 to "44,100 Hz", 48000 to "48,000 Hz", 96000 to "96,000 Hz")
    Row(
        modifier = Modifier
            .fillMaxWidth()
            .clip(RoundedCornerShape(10.dp))
            .background(Color.Black.copy(alpha = 0.28f))
            .padding(3.dp),
        horizontalArrangement = Arrangement.spacedBy(2.dp)
    ) {
        options.forEach { (rate, label) ->
            val isSelected = selected == rate
            val bg by animateColorAsState(
                targetValue = if (isSelected) Color.White.copy(alpha = 0.24f) else Color.Transparent,
                animationSpec = tween(180),
                label = "segBg"
            )
            Box(
                modifier = Modifier
                    .weight(1f)
                    .height(32.dp)
                    .clip(RoundedCornerShape(8.dp))
                    .background(bg)
                    .clickable(
                        interactionSource = remember { MutableInteractionSource() },
                        indication = null
                    ) { onSelect(rate) },
                contentAlignment = Alignment.Center
            ) {
                Text(
                    text = label,
                    color = if (isSelected) Color.White else Color.White.copy(alpha = 0.72f),
                    fontSize = 13.sp,
                    fontWeight = if (isSelected) FontWeight.SemiBold else FontWeight.Normal,
                    textAlign = TextAlign.Center
                )
            }
        }
    }
}
