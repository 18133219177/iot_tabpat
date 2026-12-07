package com.example.esp32prov.ui

import androidx.compose.animation.animateColorAsState
import androidx.compose.animation.core.animateFloatAsState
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
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.material3.darkColorScheme
import androidx.compose.material3.lightColorScheme
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.luminance
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp

/** 环境状态：由温湿度 + 空气质量判断，与固件联动映射一致。 */
private fun envStatus(temp: Float, humidity: Float, aqi: Int): Pair<String, Color> = when {
    aqi >= 3 -> "空气差 · 建议通风" to Color(0xFFFF3B30)
    humidity > 75f -> "过潮" to Color(0xFFBF5AF2)
    humidity < 30f -> "过干" to Color(0xFFFF9500)
    temp < 18f -> "偏冷" to Color(0xFF5AC8FA)
    temp > 28f -> "偏热" to Color(0xFFFF6B35)
    else -> "舒适" to Color(0xFF34C759)
}

private fun aqiLabel(aqi: Int): String = when (aqi) {
    1 -> "优"
    2 -> "良"
    3 -> "一般"
    4 -> "差"
    5 -> "很差"
    else -> "--"
}

private fun aqiColor(aqi: Int): Color = when (aqi) {
    1 -> Color(0xFF34C759)
    2 -> Color(0xFFFFCC00)
    3 -> Color(0xFFFF9500)
    4 -> Color(0xFFFF6B35)
    5 -> Color(0xFFFF3B30)
    else -> Color(0xFF9BA1AB)
}

/** 概览页：连接成功后默认进入。大色块内展示温度 + 状态，环境数据用图标卡片。 */
@Composable
fun OverviewScreen(
    deviceId: String,
    online: Boolean,
    power: Boolean,
    rgbHex: String,
    temp: Float,
    humidity: Float,
    tvoc: Int,
    eco2: Int,
    aqi: Int,
    dark: Boolean,
    onTogglePower: () -> Unit,
    onOpenAi: () -> Unit,
    onOpenPet: () -> Unit,
    onOpenControl: () -> Unit,
    onOpenEnvLink: () -> Unit,
    onOpenSettings: () -> Unit,
    onBack: () -> Unit
) {
    val palette = if (dark) NightPalette else DayPalette
    val bg by animateColorAsState(palette.bg, tween(420), label = "bg")
    val surface by animateColorAsState(palette.surface, tween(420), label = "surface")
    val textColor by animateColorAsState(palette.text, tween(420), label = "text")
    val dimColor by animateColorAsState(palette.dim, tween(420), label = "dim")
    val borderColor by animateColorAsState(palette.chipBorder, tween(420), label = "border")

    val accentTarget = parseHexColor(rgbHex) ?: Color(0xFFFF3B30)
    val accent by animateColorAsState(accentTarget, tween(500), label = "accent")
    val onAccent = if (accent.luminance() > 0.55f) Color(0xFF1A1C22) else Color.White
    val animatedTemp by animateFloatAsState(targetValue = temp, animationSpec = tween(800), label = "temp")

    val (statusLabel, statusColor) = envStatus(temp, humidity, aqi)

    MaterialTheme(colorScheme = if (dark) darkColorScheme() else lightColorScheme()) {
        Column(
            Modifier
                .fillMaxSize()
                .background(bg)
        ) {
            // 顶部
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
                Text("iotlab/$deviceId", color = dimColor, fontSize = 13.sp)
                Spacer(Modifier.weight(0.2f))
                Text(
                    if (online) "在线" else "离线",
                    color = if (online) Color(0xFF34C759) else Color(0xFFFF3B30),
                    fontSize = 13.sp,
                    fontWeight = FontWeight.Medium
                )
                TextButton(onClick = onOpenSettings) {
                    Text("⚙", color = dimColor, fontSize = 16.sp)
                }
            }

            Column(
                Modifier
                    .fillMaxSize()
                    .padding(horizontal = 20.dp)
            ) {
                // 主卡片：颜色渐变背景 + 大温度 + 状态标签
                Box(
                    Modifier
                        .fillMaxWidth()
                        .height(200.dp)
                        .background(
                            Brush.verticalGradient(listOf(accent, accent.copy(alpha = 0.55f))),
                            RoundedCornerShape(28.dp)
                        )
                ) {
                    Column(
                        Modifier.align(Alignment.Center),
                        horizontalAlignment = Alignment.CenterHorizontally
                    ) {
                        Text(
                            String.format("%.1f°", animatedTemp),
                            color = onAccent,
                            fontSize = 56.sp,
                            fontWeight = FontWeight.Bold
                        )
                        Spacer(Modifier.height(4.dp))
                        Text(
                            statusLabel,
                            color = onAccent.copy(alpha = 0.85f),
                            fontSize = 15.sp,
                            fontWeight = FontWeight.Medium
                        )
                    }
                    // 右上角电源软开关（一键息屏待机 / 唤醒）
                    Row(
                        Modifier
                            .align(Alignment.TopEnd)
                            .padding(14.dp)
                            .background(
                                if (power) Color.Black.copy(alpha = 0.22f) else Color.Black.copy(alpha = 0.45f),
                                RoundedCornerShape(16.dp)
                            )
                            .clickable(onClick = onTogglePower)
                            .padding(horizontal = 12.dp, vertical = 6.dp),
                        verticalAlignment = Alignment.CenterVertically
                    ) {
                        Text(
                            if (power) "⏻ 运行中" else "⏻ 已息屏",
                            color = Color.White,
                            fontSize = 12.sp,
                            fontWeight = FontWeight.Medium
                        )
                    }
                }

                Spacer(Modifier.height(18.dp))

                // 环境数据：横排图标卡片
                Row(
                    Modifier.fillMaxWidth(),
                    horizontalArrangement = Arrangement.spacedBy(10.dp)
                ) {
                    EnvCard("💧", String.format("%.1f%%", humidity), "湿度", textColor, dimColor, surface, borderColor, Modifier.weight(1f))
                    EnvCard("🍃", "$tvoc", "TVOC", textColor, dimColor, surface, borderColor, Modifier.weight(1f))
                    EnvCard("🌫", "$eco2", "eCO₂", textColor, dimColor, surface, borderColor, Modifier.weight(1f))
                    EnvCard("🌬", aqiLabel(aqi), "AQI", aqiColor(aqi), dimColor, surface, borderColor, Modifier.weight(1f))
                }

                Spacer(Modifier.weight(1f))

                // AI 伴侣与屏幕表情入口
                Row(
                    Modifier.fillMaxWidth(),
                    horizontalArrangement = Arrangement.spacedBy(12.dp)
                ) {
                    EntryCard("✨", "AI 对话", surface, borderColor, textColor, Modifier.weight(1f)) { onOpenAi() }
                    EntryCard("🤖", "屏幕表情", surface, borderColor, textColor, Modifier.weight(1f)) { onOpenPet() }
                }
                Spacer(Modifier.height(12.dp))

                // 灯光与环境联动入口
                Row(
                    Modifier.fillMaxWidth(),
                    horizontalArrangement = Arrangement.spacedBy(12.dp)
                ) {
                    EntryCard("💡", "灯光控制", surface, borderColor, textColor, Modifier.weight(1f)) { onOpenControl() }
                    EntryCard("🔗", "环境联动", surface, borderColor, textColor, Modifier.weight(1f)) { onOpenEnvLink() }
                }

                Spacer(Modifier.height(20.dp))
            }
        }
    }
}

@Composable
private fun EnvCard(
    icon: String,
    value: String,
    label: String,
    valueColor: Color,
    dimColor: Color,
    surface: Color,
    borderColor: Color,
    modifier: Modifier = Modifier
) {
    Column(
        modifier
            .background(surface, RoundedCornerShape(20.dp))
            .border(1.dp, borderColor, RoundedCornerShape(20.dp))
            .padding(vertical = 14.dp),
        horizontalAlignment = Alignment.CenterHorizontally
    ) {
        Text(icon, fontSize = 18.sp)
        Spacer(Modifier.height(6.dp))
        Text(value, color = valueColor, fontSize = 16.sp, fontWeight = FontWeight.SemiBold)

        
        Spacer(Modifier.height(2.dp))
        Text(label, color = dimColor, fontSize = 10.sp)
    }
}

@Composable
private fun EntryCard(
    icon: String,
    label: String,
    surface: Color,
    borderColor: Color,
    textColor: Color,
    modifier: Modifier = Modifier,
    onClick: () -> Unit
) {
    Row(
        modifier
            .height(56.dp)
            .background(surface, RoundedCornerShape(20.dp))
            .border(1.dp, borderColor, RoundedCornerShape(20.dp))
            .clickable(onClick = onClick),
        horizontalArrangement = Arrangement.Center,
        verticalAlignment = Alignment.CenterVertically
    ) {
        Text(icon, fontSize = 18.sp)
        Spacer(Modifier.width(10.dp))
        Text(label, color = textColor, fontSize = 15.sp, fontWeight = FontWeight.Medium)
    }
}
