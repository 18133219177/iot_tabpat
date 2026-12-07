package com.example.esp32prov.ui

import androidx.compose.animation.animateColorAsState
import androidx.compose.animation.core.tween
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Slider
import androidx.compose.material3.SliderDefaults
import androidx.compose.material3.Switch
import androidx.compose.material3.SwitchDefaults
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.material3.darkColorScheme
import androidx.compose.material3.lightColorScheme
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import kotlin.math.roundToInt
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.hapticfeedback.HapticFeedbackType
import androidx.compose.ui.platform.LocalHapticFeedback
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp

private data class MoodItem(
    val id: Int,
    val emoji: String,
    val label: String,
    val accent: Color
)

private val CYBER_MOODS = listOf(
    MoodItem(16, "⚡", "故障误差", Color(0xFF00F0FF)),
    MoodItem(17, "🎯", "义眼黑客", Color(0xFFFCEE0A)),
    MoodItem(18, "🌆", "不夜城 2077", Color(0xFFFF007F)),
    MoodItem(19, "🔥", "斯安威斯坦", Color(0xFFFF003C)),
    MoodItem(20, "💚", "赛博矩阵", Color(0xFF00FF66))
)

private val CUTE_MOODS = listOf(
    MoodItem(0, "😊", "正常", Color(0xFF9BE7FF)),
    MoodItem(1, "😄", "开心", Color(0xFF8CE8FF)),
    MoodItem(2, "🧐", "好奇", Color(0xFFA5F3FC)),
    MoodItem(3, "🐱", "卖萌", Color(0xFFFFB3D9)),
    MoodItem(4, "✨", "星星眼", Color(0xFFFFD54F)),
    MoodItem(5, "😎", "酷炫", Color(0xFF38BDF8)),
    MoodItem(6, "😴", "犯困", Color(0xFF7DD3FC)),
    MoodItem(7, "😢", "委屈", Color(0xFF60A5FA)),
    MoodItem(8, "😠", "生气", Color(0xFFFF4D3D)),
    MoodItem(9, "😵", "眩晕", Color(0xFFC084FC)),
    MoodItem(10, "❤️", "爱心", Color(0xFFFF2E63)),
    MoodItem(11, "🎧", "音乐", Color(0xFF38BDF8)),
    MoodItem(12, "💻", "写代码", Color(0xFF4ADE80)),
    MoodItem(13, "👻", "幽灵", Color(0xFFA5F3FC)),
    MoodItem(14, "🥶", "冻发抖", Color(0xFFBAE6FD)),
    MoodItem(15, "📡", "扫描", Color(0xFF06B6D4))
)

private val ALL_MOODS_BY_ID: Map<Int, MoodItem> = (CUTE_MOODS + CYBER_MOODS).associateBy { it.id }

fun moodDisplayName(id: Int): String = ALL_MOODS_BY_ID[id]?.let { "${it.emoji} ${it.label}" } ?: "默认"

private const val SAFE_VOLUME_MAX = 65

/** 桌宠屏幕与赛博表情控制页：电源软开关 + 喇叭音量（>65% 危险告警）+ 页面切换 + 远程逗宠 + 自动气候 / 21 表情选择。 */
@Composable
fun PetScreen(
    online: Boolean,
    power: Boolean,
    volume: Int,
    page: Int,
    face: Int,
    activeFace: Int,
    syncing: Boolean,
    dark: Boolean,
    onPower: (Boolean) -> Unit,
    onVolume: (Int) -> Unit,
    onPage: (Int) -> Unit,
    onFace: (Int) -> Unit,
    onPoke: (String) -> Unit,
    onBack: () -> Unit
) {
    val palette = if (dark) NightPalette else DayPalette
    val bg by animateColorAsState(palette.bg, tween(420), label = "petBg")
    val surface by animateColorAsState(palette.surface, tween(420), label = "petSurface")
    val surface2 by animateColorAsState(palette.surface2, tween(420), label = "petSurface2")
    val textColor by animateColorAsState(palette.text, tween(420), label = "petText")
    val dimColor by animateColorAsState(palette.dim, tween(420), label = "petDim")
    val borderColor by animateColorAsState(palette.chipBorder, tween(420), label = "petBorder")
    val haptic = LocalHapticFeedback.current

    val activeAccent = if (!power) {
        dimColor
    } else if (page == 1) {
        Color(0xFF00F0FF)
    } else {
        ALL_MOODS_BY_ID[if (face >= 0) face else activeFace]?.accent ?: Color(0xFF00F0FF)
    }

    MaterialTheme(colorScheme = if (dark) darkColorScheme() else lightColorScheme()) {
        Column(
            Modifier
                .fillMaxSize()
                .background(bg)
        ) {
            // 顶部栏
            Row(
                Modifier
                    .fillMaxWidth()
                    .padding(horizontal = 16.dp, vertical = 8.dp),
                verticalAlignment = Alignment.CenterVertically
            ) {
                TextButton(onClick = onBack) {
                    Text("‹ 返回", color = dimColor, fontSize = 15.sp)
                }
                Spacer(Modifier.weight(1f))
                Text("屏幕表情", color = textColor, fontSize = 16.sp, fontWeight = FontWeight.SemiBold)
                Spacer(Modifier.weight(1f))
                Text(
                    when {
                        syncing -> "同步中…"
                        !online -> "离线"
                        !power -> "已息屏"
                        else -> "在线"
                    },
                    color = when {
                        syncing -> Color(0xFF0A84FF)
                        !online -> Color(0xFFFF3B30)
                        !power -> dimColor
                        else -> Color(0xFF34C759)
                    },
                    fontSize = 12.sp,
                    fontWeight = FontWeight.Medium,
                    modifier = Modifier.padding(end = 10.dp)
                )
            }

            Column(
                Modifier
                    .fillMaxSize()
                    .verticalScroll(rememberScrollState())
                    .padding(horizontal = 20.dp)
            ) {
                Spacer(Modifier.height(6.dp))

                // 1. 电源软开关卡片
                Row(
                    Modifier
                        .fillMaxWidth()
                        .background(surface, RoundedCornerShape(22.dp))
                        .border(1.dp, if (power) activeAccent.copy(alpha = 0.45f) else borderColor, RoundedCornerShape(22.dp))
                        .padding(horizontal = 18.dp, vertical = 14.dp),
                    verticalAlignment = Alignment.CenterVertically
                ) {
                    Box(
                        Modifier
                            .size(10.dp)
                            .clip(CircleShape)
                            .background(if (power) Color(0xFF34C759) else dimColor.copy(alpha = 0.4f))
                    )
                    Spacer(Modifier.width(12.dp))
                    Column(Modifier.weight(1f)) {
                        Text(
                            if (power) "屏幕与氛围灯运行中" else "已息屏待机",
                            color = textColor,
                            fontSize = 15.sp,
                            fontWeight = FontWeight.SemiBold
                        )
                        Spacer(Modifier.height(2.dp))
                        Text(
                            if (power) {
                                if (page == 1) "当前显示：赛博气候时钟"
                                else "当前显示：${moodDisplayName(if (face >= 0) face else activeFace)}"
                            } else {
                                "轻触设备触摸板或打开开关即可唤醒"
                            },
                            color = dimColor,
                            fontSize = 12.sp
                        )
                    }
                    Switch(
                        checked = power,
                        onCheckedChange = {
                            haptic.performHapticFeedback(HapticFeedbackType.TextHandleMove)
                            onPower(it)
                        },
                        colors = SwitchDefaults.colors(
                            checkedThumbColor = Color.White,
                            checkedTrackColor = Color(0xFF34C759)
                        )
                    )
                }

                Spacer(Modifier.height(14.dp))

                // 1.5 喇叭音量控制卡片（超过 65% 前强制弹出供电安全告警）
                VolumeControlCard(
                    volume = volume,
                    surface = surface,
                    surface2 = surface2,
                    borderColor = borderColor,
                    textColor = textColor,
                    dimColor = dimColor,
                    onVolume = onVolume
                )

                Spacer(Modifier.height(16.dp))

                // 2. 屏幕页面切换
                SectionTitle("显示页面", dimColor)
                Spacer(Modifier.height(8.dp))
                Row(
                    Modifier.fillMaxWidth(),
                    horizontalArrangement = Arrangement.spacedBy(10.dp)
                ) {
                    PageChip(
                        icon = "🤖",
                        title = "表情桌宠",
                        selected = power && page == 0,
                        accent = Color(0xFF0A84FF),
                        surface = surface,
                        borderColor = borderColor,
                        textColor = textColor,
                        dimColor = dimColor,
                        modifier = Modifier.weight(1f)
                    ) {
                        haptic.performHapticFeedback(HapticFeedbackType.TextHandleMove)
                        onPage(0)
                    }
                    PageChip(
                        icon = "⏱",
                        title = "赛博气候时钟",
                        selected = power && page == 1,
                        accent = Color(0xFF00F0FF),
                        surface = surface,
                        borderColor = borderColor,
                        textColor = textColor,
                        dimColor = dimColor,
                        modifier = Modifier.weight(1f)
                    ) {
                        haptic.performHapticFeedback(HapticFeedbackType.TextHandleMove)
                        onPage(1)
                    }
                }

                Spacer(Modifier.height(18.dp))

                // 3. 远程逗宠互动（一次性指令 K:xxx）
                SectionTitle("远程互动彩蛋", dimColor)
                Spacer(Modifier.height(8.dp))
                Row(
                    Modifier.fillMaxWidth(),
                    horizontalArrangement = Arrangement.spacedBy(8.dp)
                ) {
                    PokeChip("😲", "吓一跳", surface2, borderColor, textColor, Modifier.weight(1f)) {
                        haptic.performHapticFeedback(HapticFeedbackType.LongPress)
                        onPoke("whoa")
                    }
                    PokeChip("💫", "戳晕", surface2, borderColor, textColor, Modifier.weight(1f)) {
                        haptic.performHapticFeedback(HapticFeedbackType.LongPress)
                        onPoke("dizzy")
                    }
                    PokeChip("💕", "摸头", surface2, borderColor, textColor, Modifier.weight(1f)) {
                        haptic.performHapticFeedback(HapticFeedbackType.LongPress)
                        onPoke("love")
                    }
                    PokeChip("🎬", "巡演", surface2, borderColor, textColor, Modifier.weight(1f)) {
                        haptic.performHapticFeedback(HapticFeedbackType.TextHandleMove)
                        onPoke("auto")
                    }
                }

                Spacer(Modifier.height(18.dp))

                // 4. 自动气候联动模式（face = -1）
                val isAuto = (face == -1)
                Row(
                    Modifier
                        .fillMaxWidth()
                        .clip(RoundedCornerShape(20.dp))
                        .background(if (isAuto) Color(0xFF34C759).copy(alpha = if (dark) 0.18f else 0.12f) else surface)
                        .border(
                            1.5.dp,
                            if (isAuto) Color(0xFF34C759) else borderColor,
                            RoundedCornerShape(20.dp)
                        )
                        .clickable {
                            haptic.performHapticFeedback(HapticFeedbackType.TextHandleMove)
                            onFace(-1)
                        }
                        .padding(horizontal = 16.dp, vertical = 14.dp),
                    verticalAlignment = Alignment.CenterVertically
                ) {
                    Text("🌿", fontSize = 22.sp)
                    Spacer(Modifier.width(12.dp))
                    Column(Modifier.weight(1f)) {
                        Text(
                            "自动跟随环境气候",
                            color = textColor,
                            fontSize = 15.sp,
                            fontWeight = FontWeight.SemiBold
                        )
                        Spacer(Modifier.height(2.dp))
                        Text(
                            if (isAuto) "已开启 · 当前自动匹配 ${moodDisplayName(activeFace)}"
                            else "根据温度 / 湿度 / AQI 自动切换桌宠情绪",
                            color = dimColor,
                            fontSize = 12.sp
                        )
                    }
                    if (isAuto) {
                        Text("✓", color = Color(0xFF34C759), fontSize = 18.sp, fontWeight = FontWeight.Bold)
                    }
                }

                Spacer(Modifier.height(18.dp))

                // 5. 赛博朋克主题包（16..20）
                SectionTitle("赛博朋克主题包", dimColor)
                Spacer(Modifier.height(8.dp))
                MoodGrid(
                    items = CYBER_MOODS,
                    columns = 2,
                    selectedFace = if (power && page == 0) face else -99,
                    dark = dark,
                    surface = surface,
                    borderColor = borderColor,
                    textColor = textColor,
                    onSelect = { id ->
                        haptic.performHapticFeedback(HapticFeedbackType.TextHandleMove)
                        onFace(id)
                    }
                )

                Spacer(Modifier.height(18.dp))

                // 6. 萌宠 & 创意表情（0..15）
                SectionTitle("萌宠与创意表情", dimColor)
                Spacer(Modifier.height(8.dp))
                MoodGrid(
                    items = CUTE_MOODS,
                    columns = 3,
                    selectedFace = if (power && page == 0) face else -99,
                    dark = dark,
                    surface = surface,
                    borderColor = borderColor,
                    textColor = textColor,
                    onSelect = { id ->
                        haptic.performHapticFeedback(HapticFeedbackType.TextHandleMove)
                        onFace(id)
                    }
                )

                Spacer(Modifier.height(28.dp))
            }
        }
    }
}

@Composable
private fun VolumeControlCard(
    volume: Int,
    surface: Color,
    surface2: Color,
    borderColor: Color,
    textColor: Color,
    dimColor: Color,
    onVolume: (Int) -> Unit
) {
    val haptic = LocalHapticFeedback.current
    var sliderVal by remember(volume) { mutableStateOf(volume.toFloat()) }
    var lastNonZero by remember { mutableStateOf(if (volume > 0) volume else 35) }
    var highVolConfirmed by remember { mutableStateOf(volume > SAFE_VOLUME_MAX) }
    var pendingHighVol by remember { mutableStateOf<Int?>(null) }

    val displayVol = sliderVal.roundToInt().coerceIn(0, 100)
    val isHigh = displayVol > SAFE_VOLUME_MAX
    val accent = when {
        displayVol == 0 -> dimColor
        isHigh -> Color(0xFFFF453A)
        else -> Color(0xFF0A84FF)
    }

    pendingHighVol?.let { target ->
        AlertDialog(
            onDismissRequest = {
                sliderVal = SAFE_VOLUME_MAX.toFloat()
                pendingHighVol = null
                onVolume(SAFE_VOLUME_MAX)
            },
            title = {
                Text("⚠️ 高音量供电危险告警", fontWeight = FontWeight.Bold)
            },
            text = {
                Text(
                    "当前功放由 3.3V 供电，音量超过 ${SAFE_VOLUME_MAX}%（即将设为 ${target}%）时瞬态电流较大，可能引发喇叭破音或拉低 3.3V 导致 ESP32 重启。\n\n建议保持在 ${SAFE_VOLUME_MAX}% 以内以保证稳定运行；确认仅短时测试或已改接独立 5V 再继续。",
                    lineHeight = 20.sp
                )
            },
            confirmButton = {
                TextButton(onClick = {
                    highVolConfirmed = true
                    pendingHighVol = null
                    lastNonZero = target
                    onVolume(target)
                }) {
                    Text("仍要调至 ${target}%", color = Color(0xFFFF453A), fontWeight = FontWeight.SemiBold)
                }
            },
            dismissButton = {
                TextButton(onClick = {
                    sliderVal = SAFE_VOLUME_MAX.toFloat()
                    highVolConfirmed = false
                    pendingHighVol = null
                    lastNonZero = SAFE_VOLUME_MAX
                    onVolume(SAFE_VOLUME_MAX)
                }) {
                    Text("限制在 ${SAFE_VOLUME_MAX}%（推荐）", fontWeight = FontWeight.SemiBold)
                }
            }
        )
    }

    Column(
        Modifier
            .fillMaxWidth()
            .background(surface, RoundedCornerShape(22.dp))
            .border(
                if (isHigh) 1.5.dp else 1.dp,
                if (isHigh) Color(0xFFFF453A).copy(alpha = 0.7f) else borderColor,
                RoundedCornerShape(22.dp)
            )
            .padding(horizontal = 18.dp, vertical = 14.dp)
    ) {
        Row(
            Modifier.fillMaxWidth(),
            verticalAlignment = Alignment.CenterVertically
        ) {
            Text(if (displayVol == 0) "🔇" else "🔊", fontSize = 18.sp)
            Spacer(Modifier.width(8.dp))
            Text("喇叭音量", color = textColor, fontSize = 15.sp, fontWeight = FontWeight.SemiBold)
            Spacer(Modifier.weight(1f))
            Text(
                if (displayVol == 0) "已静音" else "${displayVol}%",
                color = accent,
                fontSize = 15.sp,
                fontWeight = FontWeight.Bold
            )
            Spacer(Modifier.width(10.dp))
            Text(
                if (displayVol == 0) "恢复" else "静音",
                color = textColor,
                fontSize = 12.sp,
                fontWeight = FontWeight.Medium,
                modifier = Modifier
                    .clip(RoundedCornerShape(12.dp))
                    .background(surface2)
                    .border(1.dp, borderColor, RoundedCornerShape(12.dp))
                    .clickable {
                        haptic.performHapticFeedback(HapticFeedbackType.TextHandleMove)
                        if (displayVol == 0) {
                            val restore = lastNonZero.coerceIn(10, SAFE_VOLUME_MAX)
                            sliderVal = restore.toFloat()
                            highVolConfirmed = false
                            onVolume(restore)
                        } else {
                            if (displayVol <= SAFE_VOLUME_MAX) lastNonZero = displayVol
                            sliderVal = 0f
                            highVolConfirmed = false
                            onVolume(0)
                        }
                    }
                    .padding(horizontal = 10.dp, vertical = 5.dp)
            )
        }

        Spacer(Modifier.height(4.dp))

        Slider(
            value = sliderVal,
            onValueChange = { v ->
                val prev = sliderVal.roundToInt()
                val next = v.roundToInt()
                if (prev <= SAFE_VOLUME_MAX && next > SAFE_VOLUME_MAX) {
                    haptic.performHapticFeedback(HapticFeedbackType.LongPress)
                }
                sliderVal = v
            },
            onValueChangeFinished = {
                val target = sliderVal.roundToInt().coerceIn(0, 100)
                if (target > SAFE_VOLUME_MAX && !highVolConfirmed) {
                    haptic.performHapticFeedback(HapticFeedbackType.LongPress)
                    pendingHighVol = target
                } else {
                    if (target <= SAFE_VOLUME_MAX) highVolConfirmed = false
                    if (target > 0) lastNonZero = target
                    onVolume(target)
                }
            },
            valueRange = 0f..100f,
            colors = SliderDefaults.colors(
                thumbColor = accent,
                activeTrackColor = accent,
                inactiveTrackColor = surface2
            )
        )

        Row(
            Modifier.fillMaxWidth(),
            horizontalArrangement = Arrangement.SpaceBetween,
            verticalAlignment = Alignment.CenterVertically
        ) {
            Text(
                if (isHigh) "⚠️ 高音量区（> ${SAFE_VOLUME_MAX}%），3.3V 供电有重启风险"
                else "安全音量区（推荐 ≤ ${SAFE_VOLUME_MAX}%，松手自动试音）",
                color = if (isHigh) Color(0xFFFF453A) else dimColor,
                fontSize = 11.sp
            )
            Text("安全线 ${SAFE_VOLUME_MAX}%", color = dimColor, fontSize = 11.sp)
        }
    }
}

@Composable
private fun SectionTitle(title: String, color: Color) {
    Text(
        title,
        color = color,
        fontSize = 12.sp,
        fontWeight = FontWeight.SemiBold,
        modifier = Modifier.padding(start = 4.dp)
    )
}

@Composable
private fun PageChip(
    icon: String,
    title: String,
    selected: Boolean,
    accent: Color,
    surface: Color,
    borderColor: Color,
    textColor: Color,
    dimColor: Color,
    modifier: Modifier = Modifier,
    onClick: () -> Unit
) {
    Row(
        modifier
            .height(50.dp)
            .clip(RoundedCornerShape(18.dp))
            .background(if (selected) accent.copy(alpha = 0.16f) else surface)
            .border(if (selected) 1.5.dp else 1.dp, if (selected) accent else borderColor, RoundedCornerShape(18.dp))
            .clickable(onClick = onClick)
            .padding(horizontal = 12.dp),
        horizontalArrangement = Arrangement.Center,
        verticalAlignment = Alignment.CenterVertically
    ) {
        Text(icon, fontSize = 16.sp)
        Spacer(Modifier.width(8.dp))
        Text(
            title,
            color = if (selected) textColor else dimColor,
            fontSize = 14.sp,
            fontWeight = if (selected) FontWeight.SemiBold else FontWeight.Medium,
            maxLines = 1,
            overflow = TextOverflow.Ellipsis
        )
    }
}

@Composable
private fun PokeChip(
    icon: String,
    label: String,
    bg: Color,
    borderColor: Color,
    textColor: Color,
    modifier: Modifier = Modifier,
    onClick: () -> Unit
) {
    Column(
        modifier
            .clip(RoundedCornerShape(16.dp))
            .background(bg)
            .border(1.dp, borderColor, RoundedCornerShape(16.dp))
            .clickable(onClick = onClick)
            .padding(vertical = 10.dp),
        horizontalAlignment = Alignment.CenterHorizontally
    ) {
        Text(icon, fontSize = 18.sp)
        Spacer(Modifier.height(3.dp))
        Text(label, color = textColor, fontSize = 12.sp, fontWeight = FontWeight.Medium)
    }
}

@Composable
private fun MoodGrid(
    items: List<MoodItem>,
    columns: Int,
    selectedFace: Int,
    dark: Boolean,
    surface: Color,
    borderColor: Color,
    textColor: Color,
    onSelect: (Int) -> Unit
) {
    val rows = items.chunked(columns)
    Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
        rows.forEach { row ->
            Row(
                Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.spacedBy(8.dp)
            ) {
                row.forEach { item ->
                    val selected = (selectedFace == item.id)
                    Row(
                        Modifier
                            .weight(1f)
                            .height(48.dp)
                            .clip(RoundedCornerShape(16.dp))
                            .background(
                                if (selected) item.accent.copy(alpha = if (dark) 0.24f else 0.16f)
                                else surface
                            )
                            .border(
                                if (selected) 1.5.dp else 1.dp,
                                if (selected) item.accent else borderColor,
                                RoundedCornerShape(16.dp)
                            )
                            .clickable { onSelect(item.id) }
                            .padding(horizontal = 10.dp),
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.Center
                    ) {
                        Text(item.emoji, fontSize = 16.sp)
                        Spacer(Modifier.width(6.dp))
                        Text(
                            item.label,
                            color = textColor,
                            fontSize = 13.sp,
                            fontWeight = if (selected) FontWeight.SemiBold else FontWeight.Normal,
                            maxLines = 1,
                            overflow = TextOverflow.Ellipsis
                        )
                    }
                }
                repeat(columns - row.size) {
                    Spacer(Modifier.weight(1f))
                }
            }
        }
    }
}
