package com.example.esp32prov.ui

import androidx.compose.animation.AnimatedContent
import androidx.compose.animation.animateColorAsState
import androidx.compose.animation.core.Spring
import androidx.compose.ui.hapticfeedback.HapticFeedbackType
import androidx.compose.ui.platform.LocalHapticFeedback
import androidx.compose.animation.core.RepeatMode
import androidx.compose.animation.core.animateFloat
import androidx.compose.animation.core.infiniteRepeatable
import androidx.compose.animation.core.LinearEasing
import androidx.compose.animation.core.rememberInfiniteTransition
import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.animation.core.spring
import androidx.compose.animation.core.tween
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.togetherWith
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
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
import androidx.compose.foundation.lazy.LazyRow
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.darkColorScheme
import androidx.compose.material3.lightColorScheme
import androidx.compose.material3.Button
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.Slider
import androidx.compose.material3.SliderDefaults
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.scale
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.luminance
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.example.esp32prov.control.DeviceControlViewModel
import com.example.esp32prov.control.DeviceState
import kotlinx.coroutines.delay

private val MODE_NAMES = listOf("红", "绿", "黄", "呼吸", "自定义", "环境联动")

private val SWATCHES = listOf(
    "白" to "#FFFFFF",
    "暖白" to "#FFC48A",
    "红" to "#FF3B30",
    "橙" to "#FF9500",
    "黄" to "#FFCC00",
    "绿" to "#34C759",
    "青" to "#2FD3D3",
    "蓝" to "#0A84FF",
    "紫" to "#BF5AF2",
    "粉" to "#FF2D55"
)

private val RAINBOW = listOf(
    Color(0xFFFF3B30), Color(0xFFFF9500), Color(0xFFFFCC00),
    Color(0xFF34C759), Color(0xFF2FD3D3), Color(0xFF0A84FF),
    Color(0xFFBF5AF2), Color(0xFFFF3B30)
)

private const val STALE_AFTER_SEC = (DeviceControlViewModel.OFFLINE_AFTER_MS / 1000).toInt()

/**
 * 控制页：日间/夜间两套配色，主色卡片 + 亮度 + 色板 + 场景。
 * 交互上尽量用动画过渡（颜色、缩放、文字切换），避免"生硬跳变"。
 */
@Composable
fun DeviceScreen(
    deviceId: String,
    online: Boolean,
    mqttConnected: Boolean,
    mode: Int,
    brightness: Int,
    rgbHex: String,
    rssi: Int,
    lastUpdateAt: Long,
    syncing: Boolean,
    dark: Boolean,
    stateHistory: List<DeviceState>,
    onCommand: (String) -> Unit,
    onBrightness: (Int) -> Unit,
    onToggleTheme: () -> Unit,
    onApplyColor: (String) -> Unit,
    onBack: () -> Unit
) {
    val palette = if (dark) NightPalette else DayPalette

    // 主题切换时整页颜色平滑过渡
    val bg by animateColorAsState(palette.bg, tween(420), label = "bg")
    val surface by animateColorAsState(palette.surface, tween(420), label = "surface")
    val surface2 by animateColorAsState(palette.surface2, tween(420), label = "surface2")
    val textColor by animateColorAsState(palette.text, tween(420), label = "text")
    val dimColor by animateColorAsState(palette.dim, tween(420), label = "dim")
    val borderColor by animateColorAsState(palette.chipBorder, tween(420), label = "border")
    val heroEdge by animateColorAsState(palette.heroEdge, tween(420), label = "heroEdge")

    // 灯色变化（切场景/取色）时渐变
    val accentTarget = parseHexColor(rgbHex) ?: Color(0xFFFF3B30)
    val accent by animateColorAsState(accentTarget, tween(500), label = "accent")
    // 主色卡片上的文字：浅色灯用深色字，深色灯用白字
    val onAccent = if (accent.luminance() > 0.55f) Color(0xFF1A1C22) else Color.White

    var now by remember { mutableStateOf(System.currentTimeMillis()) }
    LaunchedEffect(Unit) {
        while (true) {
            now = System.currentTimeMillis()
            delay(1000)
        }
    }
    val ageSec = if (lastUpdateAt == 0L) -1 else ((now - lastUpdateAt) / 1000).toInt()
    val stale = ageSec > STALE_AFTER_SEC
    val shownOnline = online && !stale

    var showSheet by remember { mutableStateOf(false) }
    val haptics = LocalHapticFeedback.current

    // 主色卡片光晕：用静态值而非无限动画——无限动画会让 uiautomator/Espresso
    // 等 UI 永远"忙"，导致自动化测试拿不到空闲状态。
    val glowAlpha = 0.12f

    MaterialTheme(colorScheme = if (dark) darkColorScheme() else lightColorScheme()) {
        Column(
            Modifier
                .fillMaxSize()
                .background(bg)
                .verticalScroll(rememberScrollState())
        ) {
            // ---------- 顶部 ----------
            Row(
                Modifier
                    .fillMaxWidth()
                    .padding(start = 8.dp, end = 16.dp, top = 12.dp),
                verticalAlignment = Alignment.CenterVertically
            ) {
                TextButton(onClick = onBack) {
                    Text("‹", fontSize = 26.sp, color = textColor)
                }
                Column(Modifier.weight(1f)) {
                    Text("设备控制", fontSize = 20.sp, fontWeight = FontWeight.SemiBold, color = textColor)
                    Text("iotlab/$deviceId", fontSize = 11.sp, color = dimColor)
                }
                StatusChip(
                    text = when {
                        shownOnline -> "在线"
                        !mqttConnected -> "连接中"
                        stale -> "${ageSec}s 无响应"
                        else -> "离线"
                    },
                    color = when {
                        shownOnline -> Color(0xFF2ECC71)
                        !mqttConnected -> Color(0xFFFFB300)
                        else -> Color(0xFFFF6B6B)
                    }
                )
                Spacer(Modifier.width(8.dp))
                ThemeToggle(dark = dark, palette = palette, onClick = onToggleTheme)
            }

            // ---------- 主色大卡片 ----------
            Box(
                Modifier
                    .padding(horizontal = 20.dp, vertical = 16.dp)
                    .fillMaxWidth()
                    .height(230.dp)
                    .clip(RoundedCornerShape(32.dp))
                    .background(
                        Brush.radialGradient(
                            colors = listOf(
                                accent.copy(alpha = 0.95f),
                                accent.copy(alpha = 0.45f),
                                heroEdge
                            ),
                            center = Offset(320f, 180f),
                            radius = 1150f
                        )
                    )
                    .border(1.dp, borderColor, RoundedCornerShape(32.dp)),
                contentAlignment = Alignment.Center
            ) {
                // 呼吸光晕：一层很淡的白色径向渐变，缓慢明暗起伏
                Box(
                    Modifier
                        .matchParentSize()
                        .background(
                            Brush.radialGradient(
                                colors = listOf(
                                    Color.White.copy(alpha = glowAlpha),
                                    Color.Transparent
                                ),
                                radius = 700f
                            )
                        )
                )
                Column(horizontalAlignment = Alignment.CenterHorizontally) {
                    AnimatedContent(
                        targetState = MODE_NAMES.getOrElse(mode) { "未知" },
                        transitionSpec = { fadeIn(tween(220)) togetherWith fadeOut(tween(180)) },
                        label = "modeName"
                    ) { name ->
                        Text(name, fontSize = 44.sp, fontWeight = FontWeight.Bold, color = onAccent)
                    }
                    Spacer(Modifier.height(4.dp))
                    AnimatedContent(
                        targetState = when {
                            syncing && shownOnline -> "同步中…"
                            syncing -> "待同步（设备离线）"
                            shownOnline -> "已连接到设备"
                            else -> "设备未响应"
                        },
                        transitionSpec = { fadeIn(tween(200)) togetherWith fadeOut(tween(160)) },
                        label = "status"
                    ) { t ->
                        Text(t, fontSize = 12.sp, color = onAccent.copy(alpha = 0.78f))
                    }
                    if (shownOnline) {
                        Spacer(Modifier.height(6.dp))
                        Text("RSSI $rssi dBm", fontSize = 11.sp, color = onAccent.copy(alpha = 0.55f))
                    }
                }
            }

            // ---------- 亮度 ----------
            Column(
                Modifier
                    .padding(horizontal = 20.dp)
                    .fillMaxWidth()
                    .clip(RoundedCornerShape(24.dp))
                    .background(surface)
                    .border(1.dp, borderColor, RoundedCornerShape(24.dp))
                    .padding(horizontal = 18.dp, vertical = 14.dp)
            ) {
                Row(verticalAlignment = Alignment.CenterVertically) {
                    Text("亮度", fontSize = 14.sp, color = textColor)
                    Spacer(Modifier.weight(1f))
                    Text("$brightness%", fontSize = 14.sp, color = dimColor)
                }
                BrightnessSlider(brightness, accent, surface2, onBrightness)
            }

            // ---------- 色板 ----------
            Spacer(Modifier.height(18.dp))
            Text("颜色", fontSize = 13.sp, color = dimColor,
                modifier = Modifier.padding(start = 24.dp, bottom = 10.dp))
            LazyRow(
                contentPadding = PaddingValues(horizontal = 20.dp),
                horizontalArrangement = Arrangement.spacedBy(14.dp)
            ) {
                items(SWATCHES.size) { index ->
                    val (name, hex) = SWATCHES[index]
                    val selected = rgbHex.equals(hex.removePrefix("#"), ignoreCase = true)
                    SwatchItem(
                        name = name,
                        color = parseHexColor(hex) ?: Color.White,
                        selected = selected,
                        labelColor = if (selected) textColor else dimColor,
                        ringColor = textColor,
                        onClick = { onCommand("#" + hex.removePrefix("#")) }
                    )
                }
                item {
                    Column(horizontalAlignment = Alignment.CenterHorizontally) {
                        Box(
                            Modifier
                                .size(52.dp)
                                .clip(CircleShape)
                                .background(Brush.sweepGradient(RAINBOW))
                                .border(1.dp, borderColor, CircleShape)
                                .clickable {
                                    haptics.performHapticFeedback(HapticFeedbackType.LongPress)
                                    showSheet = true
                                },
                            contentAlignment = Alignment.Center
                        ) {
                            Box(
                                Modifier
                                    .size(34.dp)
                                    .clip(CircleShape)
                                    .background(surface)
                            ) {
                                Text(
                                    "＋",
                                    fontSize = 18.sp,
                                    color = dimColor,
                                    modifier = Modifier.align(Alignment.Center)
                                )
                            }
                        }
                        Spacer(Modifier.height(6.dp))
                        Text("自定义", fontSize = 10.sp, color = dimColor)
                    }
                }
            }

            // ---------- 场景 ----------
            Spacer(Modifier.height(22.dp))
            Text("场景", fontSize = 13.sp, color = dimColor,
                modifier = Modifier.padding(start = 24.dp, bottom = 10.dp))
            Row(
                Modifier.padding(horizontal = 20.dp).fillMaxWidth(),
                horizontalArrangement = Arrangement.spacedBy(10.dp)
            ) {
                listOf("0" to "红", "1" to "绿", "2" to "黄", "3" to "呼吸").forEach { (cmd, label) ->
                    val selected = mode == cmd.toInt()
                    val fill by animateColorAsState(
                        if (selected) accent.copy(alpha = if (dark) 0.22f else 0.16f) else surface,
                        tween(300), label = "chipFill"
                    )
                    val stroke by animateColorAsState(
                        if (selected) accent.copy(alpha = 0.85f) else borderColor,
                        tween(300), label = "chipStroke"
                    )
                    val labelColor by animateColorAsState(
                        if (selected) textColor else dimColor,
                        tween(300), label = "chipText"
                    )
                    Box(
                        Modifier
                            .weight(1f)
                            .height(46.dp)
                            .clip(RoundedCornerShape(16.dp))
                            .background(fill)
                            .border(1.dp, stroke, RoundedCornerShape(16.dp))
                            .clickable {
                                haptics.performHapticFeedback(HapticFeedbackType.LongPress)
                                onCommand(cmd)
                            },
                        contentAlignment = Alignment.Center
                    ) {
                        Text(
                            label,
                            fontSize = 13.sp,
                            color = labelColor,
                            fontWeight = if (selected) FontWeight.SemiBold else FontWeight.Normal
                        )
                    }
                }
            }

            // ---------- 数据看板 ----------
            if (stateHistory.isNotEmpty()) {
                Spacer(Modifier.height(22.dp))
                Text("数据看板", fontSize = 13.sp, color = dimColor,
                    modifier = Modifier.padding(start = 24.dp, bottom = 10.dp))
                Column(
                    Modifier
                        .padding(horizontal = 20.dp)
                        .fillMaxWidth()
                        .clip(RoundedCornerShape(24.dp))
                        .background(surface)
                        .border(1.dp, borderColor, RoundedCornerShape(24.dp))
                        .padding(18.dp)
                ) {
                    val fmt = java.text.SimpleDateFormat("HH:mm:ss", java.util.Locale.US)
                    stateHistory.takeLast(10).reversed().forEach { s ->
                        val t = if (s.time > 0) fmt.format(java.util.Date(s.time * 1000)) else "--:--:--"
                        Row(Modifier.fillMaxWidth().padding(vertical = 3.dp)) {
                            Text(t, fontSize = 11.sp, color = dimColor, modifier = Modifier.weight(1f))
                            Text("亮度 ${s.brightness}%", fontSize = 11.sp, color = textColor)
                            Spacer(Modifier.width(12.dp))
                            Text("RSSI ${s.rssi} dBm", fontSize = 11.sp, color = dimColor)
                        }
                    }
                }
            }

            // ---------- 底部 ----------
            Spacer(Modifier.height(26.dp))
            Text(
                when {
                    ageSec < 0 -> "还没有收到设备状态"
                    ageSec <= 3 -> "刚刚更新 · iotlab/$deviceId/state"
                    else -> "${ageSec} 秒前更新 · iotlab/$deviceId/state"
                },
                fontSize = 10.sp,
                color = dimColor.copy(alpha = 0.75f),
                modifier = Modifier.padding(horizontal = 24.dp)
            )
            Spacer(Modifier.height(24.dp))
        }

        if (showSheet) {
            CustomColorSheet(
                initialHex = rgbHex,
                palette = palette,
                onDismiss = { showSheet = false },
                onApply = { hex ->
                    showSheet = false
                    onApplyColor(hex)
                }
            )
        }
    }
}

@Composable
private fun ThemeToggle(dark: Boolean, palette: Palette, onClick: () -> Unit) {
    val bg by animateColorAsState(palette.surface2, tween(400), label = "toggleBg")
    val haptics = LocalHapticFeedback.current
    Box(
        Modifier
            .size(36.dp)
            .clip(CircleShape)
            .background(bg)
            .clickable {
                haptics.performHapticFeedback(HapticFeedbackType.LongPress)
                onClick()
            },
        contentAlignment = Alignment.Center
    ) {
        AnimatedContent(
            targetState = dark,
            transitionSpec = { fadeIn(tween(200)) togetherWith fadeOut(tween(150)) },
            label = "themeIcon"
        ) { isDark ->
            Text(if (isDark) "☀" else "☾", fontSize = 16.sp, color = palette.text)
        }
    }
}

@Composable
private fun StatusChip(text: String, color: Color) {
    Row(
        Modifier
            .clip(RoundedCornerShape(50))
            .background(color.copy(alpha = 0.14f))
            .padding(horizontal = 10.dp, vertical = 6.dp),
        verticalAlignment = Alignment.CenterVertically
    ) {
        Box(Modifier.size(7.dp).clip(CircleShape).background(color))
        Spacer(Modifier.width(6.dp))
        Text(text, fontSize = 11.sp, color = color)
    }
}

@Composable
private fun SwatchItem(
    name: String,
    color: Color,
    selected: Boolean,
    labelColor: Color,
    ringColor: Color,
    onClick: () -> Unit
) {
    val scale by animateFloatAsState(
        targetValue = if (selected) 1.12f else 1f,
        animationSpec = spring(dampingRatio = Spring.DampingRatioMediumBouncy, stiffness = Spring.StiffnessMedium),
        label = "swatchScale"
    )
    val haptics = LocalHapticFeedback.current
    val ring by animateColorAsState(
        targetValue = if (selected) ringColor else Color.Transparent,
        tween(220),
        label = "swatchRing"
    )
    Column(horizontalAlignment = Alignment.CenterHorizontally) {
        Box(
            Modifier
                .size(52.dp)
                .scale(scale)
                .clip(CircleShape)
                .background(color)
                .border(if (selected) 3.dp else 1.dp, if (selected) ring else Color.White.copy(alpha = 0.14f), CircleShape)
                .clickable {
                    haptics.performHapticFeedback(HapticFeedbackType.LongPress)
                    onClick()
                }
        )
        Spacer(Modifier.height(6.dp))
        Text(name, fontSize = 10.sp, color = labelColor)
    }
}

@Composable
private fun BrightnessSlider(brightness: Int, accent: Color, track: Color, onCommit: (Int) -> Unit) {
    var drag by remember { mutableStateOf<Float?>(null) }
    val shown = drag ?: brightness.toFloat()

    Slider(
        value = shown,
        onValueChange = { drag = it },
        onValueChangeFinished = {
            drag?.let { onCommit(it.toInt()) }
            drag = null
        },
        valueRange = 5f..100f,
        colors = SliderDefaults.colors(
            thumbColor = Color.White,
            activeTrackColor = accent,
            inactiveTrackColor = track
        ),
        modifier = Modifier.fillMaxWidth().padding(top = 4.dp)
    )
}
