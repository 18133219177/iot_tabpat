package com.example.esp32prov.ui

import androidx.compose.animation.animateColorAsState
import androidx.compose.animation.core.tween
import androidx.compose.foundation.background
import androidx.compose.foundation.border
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
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Switch
import androidx.compose.material3.SwitchDefaults
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.material3.darkColorScheme
import androidx.compose.material3.lightColorScheme
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp

private data class EnvRule(val condition: String, val effect: String, val color: Color)

private val RULES = listOf(
    EnvRule("AQI ≥ 3（空气差）", "红色脉冲 · 通风提醒", Color(0xFFFF3B30)),
    EnvRule("湿度 > 75%", "紫色脉冲 · 过潮", Color(0xFFBF5AF2)),
    EnvRule("湿度 < 30%", "琥珀脉冲 · 过干", Color(0xFFFF9500)),
    EnvRule("温度 < 18℃", "冰蓝缓慢呼吸", Color(0xFF5AC8FA)),
    EnvRule("温度 > 28℃", "橙红渐变", Color(0xFFFF6B35)),
    EnvRule("20-26℃ 且 40-65%", "清新绿 · 舒适", Color(0xFF34C759)),
)

/** 环境联动设置页：开关 + 只读规则（阈值/颜色先写死在固件，范围 B 再做成可配置）。 */
@Composable
fun EnvLinkScreen(
    currentMode: Int,
    dark: Boolean,
    onSetMode: (Int) -> Unit,
    onBack: () -> Unit
) {
    val palette = if (dark) NightPalette else DayPalette
    val bg by animateColorAsState(palette.bg, tween(420), label = "bg")
    val surface by animateColorAsState(palette.surface, tween(420), label = "surface")
    val textColor by animateColorAsState(palette.text, tween(420), label = "text")
    val dimColor by animateColorAsState(palette.dim, tween(420), label = "dim")
    val borderColor by animateColorAsState(palette.chipBorder, tween(420), label = "border")

    val enabled = currentMode == 5

    MaterialTheme(colorScheme = if (dark) darkColorScheme() else lightColorScheme()) {
        Column(
            Modifier
                .fillMaxSize()
                .background(bg)
        ) {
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
                Text("环境联动", color = textColor, fontSize = 17.sp, fontWeight = FontWeight.Medium)
                Spacer(Modifier.width(56.dp))
            }

            Column(
                Modifier
                    .fillMaxSize()
                    .padding(horizontal = 20.dp)
            ) {
                // 开关卡片
                Row(
                    Modifier
                        .fillMaxWidth()
                        .background(surface, RoundedCornerShape(24.dp))
                        .border(1.dp, borderColor, RoundedCornerShape(24.dp))
                        .padding(18.dp),
                    verticalAlignment = Alignment.CenterVertically
                ) {
                    Column(Modifier.weight(1f)) {
                        Text("环境联动", color = textColor, fontSize = 17.sp, fontWeight = FontWeight.Medium)
                        Spacer(Modifier.height(4.dp))
                        Text(
                            if (enabled) "已开启：灯色随环境自动变化" else "关闭：手动控制灯色",
                            color = dimColor, fontSize = 13.sp
                        )
                    }
                    Switch(
                        checked = enabled,
                        onCheckedChange = { on -> onSetMode(if (on) 5 else 0) },
                        colors = SwitchDefaults.colors(
                            checkedThumbColor = Color.White,
                            checkedTrackColor = Color(0xFF34C759)
                        )
                    )
                }

                Spacer(Modifier.height(20.dp))

                // 只读规则
                Text("联动规则", color = dimColor, fontSize = 12.sp)
                Spacer(Modifier.height(10.dp))
                Column(
                    Modifier
                        .fillMaxWidth()
                        .background(surface, RoundedCornerShape(24.dp))
                        .border(1.dp, borderColor, RoundedCornerShape(24.dp))
                        .padding(18.dp)
                ) {
                    RULES.forEach { rule ->
                        Row(
                            Modifier.fillMaxWidth().padding(vertical = 7.dp),
                            verticalAlignment = Alignment.CenterVertically
                        ) {
                            Box(
                                Modifier
                                    .size(14.dp)
                                    .clip(CircleShape)
                                    .background(rule.color)
                            )
                            Spacer(Modifier.width(12.dp))
                            Text(rule.condition, color = textColor, fontSize = 14.sp, modifier = Modifier.weight(1f))
                            Text(rule.effect, color = dimColor, fontSize = 12.sp)
                        }
                    }
                }

                Spacer(Modifier.height(16.dp))
                Text(
                    "规则优先级：空气质量 > 湿度 > 温度。阈值与颜色当前由固件内置（可配置版在规划中）。",
                    color = dimColor, fontSize = 11.sp
                )
            }
        }
    }
}
